/**
 * @file kernel.cpp
 * @brief Implementación del estado compartido y de su sincronización.
 *
 * Cada método público abre una sección crítica con MutexGuard
 * (pthread_mutex_lock al entrar, pthread_mutex_unlock al salir).
 */
#include "kernel.hpp"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <string>

#include "sync.hpp"

namespace sim {

Kernel::Kernel() {
    int rc = pthread_mutex_init(&mutex_, nullptr);
    if (rc != 0) throw std::runtime_error(std::string("pthread_mutex_init: ") + std::strerror(rc));
    rc = pthread_cond_init(&wakeEngine_, nullptr);
    if (rc != 0) {
        pthread_mutex_destroy(&mutex_);
        throw std::runtime_error(std::string("pthread_cond_init: ") + std::strerror(rc));
    }
    rc = pthread_cond_init(&wakeMain_, nullptr);
    if (rc != 0) {
        pthread_cond_destroy(&wakeEngine_);
        pthread_mutex_destroy(&mutex_);
        throw std::runtime_error(std::string("pthread_cond_init: ") + std::strerror(rc));
    }
}

Kernel::~Kernel() {
    pthread_cond_destroy(&wakeMain_);
    pthread_cond_destroy(&wakeEngine_);
    pthread_mutex_destroy(&mutex_);
}

// ============================ API del Hilo CLI ============================

PCB Kernel::createProcess(const std::string& name, long burst, int priority, int sizeKb) {
    MutexGuard lock(mutex_);
    const PCB created = sim_.createProcess(name, burst, priority, sizeKb);
    pthread_cond_signal(&wakeEngine_);  // si el motor esperaba trabajo, ya lo hay
    return created;
}

std::vector<PCB> Kernel::loadProcesses(const std::vector<ProcessSpec>& specs, long& baseTick) {
    MutexGuard lock(mutex_);
    baseTick = sim_.clock();
    std::vector<int> pids;
    pids.reserve(specs.size());
    for (const ProcessSpec& spec : specs) {
        pids.push_back(
            sim_.addProcess(spec.name, spec.burst, spec.priority, baseTick + spec.arrival, spec.sizeKb).pid);
    }
    sim_.admitArrivals();  // los que llegan "ahora" pasan a LISTO de inmediato

    std::vector<PCB> created;
    created.reserve(pids.size());
    for (int pid : pids) created.push_back(*sim_.table().find(pid));
    pthread_cond_signal(&wakeEngine_);
    return created;
}

bool Kernel::blockProcess(int pid, std::string& error) {
    MutexGuard lock(mutex_);
    return sim_.blockProcess(pid, error);
}

bool Kernel::unblockProcess(int pid, std::string& error) {
    MutexGuard lock(mutex_);
    const bool ok = sim_.unblockProcess(pid, error);
    if (ok) pthread_cond_signal(&wakeEngine_);
    return ok;
}

void Kernel::setPolicy(PolicyKind kind, int quantum) {
    MutexGuard lock(mutex_);
    sim_.setPolicy(kind, quantum);
}

void Kernel::setAging(int ticks) {
    MutexGuard lock(mutex_);
    sim_.setAging(ticks);
}

void Kernel::setSpeed(int msPerTick) {
    MutexGuard lock(mutex_);
    msPerTick_ = std::max(1, msPerTick);
}

void Kernel::setReplacement(ReplacementKind kind) {
    MutexGuard lock(mutex_);
    sim_.setReplacement(kind);  // rige desde el siguiente fallo de página
}

void Kernel::seedReferences(std::uint32_t seed) {
    MutexGuard lock(mutex_);
    sim_.seedReferences(seed);
}

bool Kernel::start() {
    MutexGuard lock(mutex_);
    if (running_) return false;
    running_ = true;
    pthread_cond_signal(&wakeEngine_);  // el motor puede estar dormido en pthread_cond_wait
    return true;
}

bool Kernel::pause() {
    MutexGuard lock(mutex_);
    if (!running_) return false;
    running_ = false;  // el motor lo verá antes de su próximo tick
    return true;
}

void Kernel::requestShutdown() {
    MutexGuard lock(mutex_);
    shutdown_ = true;
    running_ = false;
    pthread_cond_broadcast(&wakeEngine_);
    pthread_cond_broadcast(&wakeMain_);  // el hilo principal deja de esperar la ventana
}

bool Kernel::requestGui() {
    MutexGuard lock(mutex_);
    if (shutdown_ || guiRequested_ || guiOpen_) return false;
    guiRequested_ = true;
    pthread_cond_signal(&wakeMain_);  // el hilo principal duerme en waitForGuiRequest()
    return true;
}

bool Kernel::findProcess(int pid, PCB& out) const {
    MutexGuard lock(mutex_);
    const PCB* pcb = sim_.table().find(pid);
    if (pcb == nullptr) return false;
    out = *pcb;
    return true;
}

SystemSnapshot Kernel::snapshot() const {
    MutexGuard lock(mutex_);
    SystemSnapshot snap;
    snap.clock = sim_.clock();
    snap.engineRunning = running_;
    snap.msPerTick = msPerTick_;
    snap.policy = sim_.policy().describe();
    snap.policyKind = sim_.policy().kind();
    snap.agingInterval = sim_.agingInterval();
    snap.quantum = sim_.quantum();
    snap.runningPid = sim_.runningPid();
    snap.cpuIdleWithPendingWork = sim_.cpuIdleWithPendingWork();
    snap.processes = sim_.table().snapshot();
    snap.readyQueue.assign(sim_.readyQueue().begin(), sim_.readyQueue().end());
    snap.gantt = sim_.gantt().segments();
    snap.stats = sim_.stats();
    snap.replacement = sim_.memory().policy();
    snap.frames = sim_.memory().frames();
    snap.memoryStats = sim_.memory().stats();
    return snap;
}

MemorySnapshot Kernel::memorySnapshot(std::size_t maxEvents) const {
    MutexGuard lock(mutex_);
    const MemoryManager& mmu = sim_.memory();
    MemorySnapshot snap;
    snap.replacement = mmu.policy();
    snap.frames = mmu.frames();
    snap.frameTimes = mmu.frameTimes();
    snap.stats = mmu.stats();
    // Solo se copian las referencias pedidas, empezando por la más reciente.
    const std::deque<MemoryEvent>& events = mmu.events();
    const std::size_t count = std::min(maxEvents, events.size());
    snap.events.assign(events.end() - static_cast<std::ptrdiff_t>(count), events.end());
    snap.omittedEvents = mmu.stats().references - static_cast<long>(count);
    for (const PCB* pcb : sim_.table().all()) {
        snap.names.emplace(pcb->pid, pcb->name);
        if (const ProcessMemory* memory = mmu.find(pcb->pid)) {
            snap.pageCounts.emplace(pcb->pid, memory->pageTable.pageCount());
        }
    }
    return snap;
}

std::optional<ProcessMemoryView> Kernel::processMemory(int pid) const {
    MutexGuard lock(mutex_);
    const PCB* pcb = sim_.table().find(pid);
    const ProcessMemory* memory = sim_.memory().find(pid);
    if (pcb == nullptr || memory == nullptr) return std::nullopt;
    return ProcessMemoryView{*pcb, *memory, sim_.memory().policy()};
}

// ============================ API del Hilo Motor ============================

bool Kernel::runNextTick() {
    MutexGuard lock(mutex_);
    // Mientras esté en pausa o sin trabajo, el motor duerme (pthread_cond_wait libera
    // el mutex mientras espera y lo vuelve a tomar al despertar).
    while (!shutdown_ && (!running_ || !sim_.hasUnfinishedWork())) {
        pthread_cond_wait(&wakeEngine_, &mutex_);
    }
    if (shutdown_) return false;
    sim_.step();  // un tick completo de CPU, de forma atómica respecto a la CLI
    return true;
}

void Kernel::sleepOneTick() {
    // El tiempo transcurrido se mide con un reloj monótono en vez de sumar los
    // tramos pedidos a usleep: el sistema puede alargar cada espera (por ejemplo,
    // macOS con la ventana gráfica en segundo plano) y el tick duraría de más.
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        long targetMs;
        {
            MutexGuard lock(mutex_);
            if (shutdown_ || !running_) return;  // pausa o apagado: no seguir esperando
            targetMs = msPerTick_;               // set_speed se aplica de inmediato
        }
        const long elapsedMs = static_cast<long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
        if (elapsedMs >= targetMs) return;
        const long sliceMs = std::min<long>(kSleepSliceMs, targetMs - elapsedMs);
        usleep(static_cast<useconds_t>(sliceMs * 1000));  // retardo real SIN el mutex
    }
}

// ====================== API del hilo principal (ventana) ======================

bool Kernel::waitForGuiRequest() {
    MutexGuard lock(mutex_);
    while (!shutdown_ && !guiRequested_) {
        pthread_cond_wait(&wakeMain_, &mutex_);  // libera el mutex mientras duerme
    }
    if (shutdown_) return false;
    guiRequested_ = false;
    guiOpen_ = true;
    return true;
}

void Kernel::notifyGuiClosed() {
    MutexGuard lock(mutex_);
    guiOpen_ = false;
}

bool Kernel::shutdownRequested() const {
    MutexGuard lock(mutex_);
    return shutdown_;
}

// ================================== Cierre ==================================

std::size_t Kernel::releaseAll() {
    MutexGuard lock(mutex_);
    return sim_.releaseAll();
}

}  // namespace sim
