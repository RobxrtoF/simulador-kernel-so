/**
 * @file test_mmu_motor.cpp
 * @brief La MMU dentro del tick del motor: orden de los pasos, desalojos y liberación de marcos.
 *
 * Las secuencias de referencias son aleatorias, así que estas pruebas no
 * comparan contra valores escritos a mano: leen la secuencia que se generó y
 * calculan lo que debe pasar con un oráculo independiente (ReferenceModel),
 * que resuelve FIFO y LRU con listas ordenadas en vez de marcas de tiempo.
 */
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "gantt.hpp"
#include "memory_manager.hpp"
#include "simulation.hpp"
#include "test_framework.hpp"

using namespace sim;

namespace {

void runToCompletion(Simulation& sim, int maxTicks = 5000) {
    while (sim.hasUnfinishedWork() && maxTicks-- > 0) sim.step();
}

/// Segunda línea de `gantt` (la secuencia de tramos), sin la cabecera.
std::string ganttLine(const Simulation& sim) {
    const std::string text = renderGantt(sim.gantt().segments(), sim.clock(), false);
    const std::size_t start = text.find('\n') + 1;
    return text.substr(start, text.size() - start - 1);
}

/// Marcos de la RAM que ocupa `pid`.
int framesOwnedBy(const Simulation& sim, int pid) {
    int owned = 0;
    for (const Frame& frame : sim.memory().frames()) {
        if (frame.pid == pid) ++owned;
    }
    return owned;
}

/// Lo que el oráculo espera de una referencia.
struct Expected {
    bool fault = false;
    bool replacement = false;
    int victimPage = kNoPage;
};

/**
 * @brief Oráculo de reemplazo local con cuota fija, independiente de la MMU.
 *
 * Por cada proceso guarda una lista de páginas residentes ordenada de la más
 * «vieja» a la más «nueva». Con FIFO un acierto no cambia el orden; con LRU
 * mueve la página al final. La víctima siempre es el frente de la lista.
 * Solo vale mientras la RAM no se llene (los escenarios del enunciado).
 */
class ReferenceModel {
public:
    Expected access(int pid, int page, ReplacementKind kind) {
        std::list<int>& resident = resident_[pid];
        Expected expected;
        const auto found = std::find(resident.begin(), resident.end(), page);
        if (found != resident.end()) {
            if (kind == ReplacementKind::LRU) resident.splice(resident.end(), resident, found);
            return expected;  // acierto
        }
        expected.fault = true;
        if (static_cast<int>(resident.size()) == kResidentSetLimit) {
            expected.replacement = true;
            expected.victimPage = resident.front();
            resident.pop_front();
        }
        resident.push_back(page);
        return expected;
    }

    void release(int pid) { resident_.erase(pid); }

private:
    std::map<int, std::list<int>> resident_;
};

/**
 * @brief Avanza la simulación hasta el final comparando cada referencia con el oráculo.
 * @return Cantidad de reemplazos que hubo (para exigir que el escenario los ejercite).
 */
long runAgainstModel(Simulation& sim, ReplacementKind kind) {
    ReferenceModel model;
    long replacements = 0;
    int guard = 5000;
    while (sim.hasUnfinishedWork() && guard-- > 0) {
        const std::size_t before = sim.memory().events().size();
        const long tick = sim.nextTickNumber();
        sim.step();
        const int ranPid = sim.gantt().segments().empty() ? kNoPid : sim.gantt().segments().back().pid;
        if (sim.memory().events().size() == before) continue;  // CPU ociosa: sin referencia

        const MemoryEvent& event = sim.memory().events().back();
        const PCB* pcb = sim.table().find(event.pid);
        const ProcessMemory* memory = sim.memory().find(event.pid);
        CHECK(pcb != nullptr && memory != nullptr);
        if (pcb == nullptr || memory == nullptr) return replacements;

        // La referencia es la del proceso que tuvo la CPU, en el tick que tocaba y
        // con el índice de su avance ANTES de consumir la ráfaga de este tick.
        CHECK_EQ(event.pid, ranPid);
        CHECK_EQ(event.tick, tick);
        const long index = pcb->executedTime() - 1;
        CHECK_EQ(event.page, memory->references[static_cast<std::size_t>(index)]);

        const Expected expected = model.access(event.pid, event.page, kind);
        CHECK_EQ(event.isFault(), expected.fault);
        CHECK_EQ(event.isReplacement(), expected.replacement);
        CHECK_EQ(event.victimPage, expected.victimPage);
        if (expected.replacement) {
            CHECK_EQ(event.victimPid, event.pid);  // reemplazo local
            CHECK(event.cause == ReplacementCause::QuotaFull);
            CHECK(event.algorithm == kind);
            ++replacements;
        }
        if (pcb->isFinished()) {
            model.release(event.pid);
            CHECK_EQ(framesOwnedBy(sim, event.pid), 0);  // TERMINATED: marcos liberados en el acto
        }
    }
    return replacements;
}

/// Verifica que el mapa de marcos y las tablas de páginas cuenten la misma historia.
void checkMemoryInvariants(const Simulation& sim) {
    const MemoryManager& mmu = sim.memory();
    std::map<int, int> ownedFrames;
    for (int index = 0; index < kFrameCount; ++index) {
        const Frame& frame = mmu.frames()[static_cast<std::size_t>(index)];
        if (frame.isFree()) continue;
        ++ownedFrames[frame.pid];
        const ProcessMemory* memory = mmu.find(frame.pid);
        CHECK(memory != nullptr);
        if (memory == nullptr) continue;
        const PageTableEntry& entry = memory->pageTable.entry(frame.page);
        CHECK(entry.present);
        CHECK_EQ(entry.frame, index);
    }
    int used = 0;
    for (const PCB* pcb : sim.table().all()) {
        const ProcessMemory* memory = mmu.find(pcb->pid);
        CHECK(memory != nullptr);
        if (memory == nullptr) continue;
        const int resident = memory->pageTable.residentCount();
        CHECK(resident <= kResidentSetLimit);
        CHECK_EQ(resident, ownedFrames[pcb->pid]);
        if (pcb->isFinished()) CHECK_EQ(resident, 0);
        CHECK_EQ(memory->hits + memory->faults, pcb->executedTime());
        used += resident;
    }
    CHECK_EQ(mmu.usedFrames(), used);
    CHECK(used <= kFrameCount);
    CHECK_EQ(mmu.stats().references, sim.busyTicks());
    CHECK_EQ(mmu.stats().hits + mmu.stats().faults, mmu.stats().references);
    CHECK(mmu.stats().replacements <= mmu.stats().faults);
}

}  // namespace

TEST_CASE("MMU en el motor: create registra la memoria del proceso por su PID sin ocupar marcos") {
    Simulation sim;
    sim.createProcess("Proc_A", 5, 1, 32);  // create Proc_A 5 32 1
    sim.createProcess("Proc_B", 3, 2, 16);  // create Proc_B 3 16 2

    const ProcessMemory* procA = sim.memory().find(1);
    const ProcessMemory* procB = sim.memory().find(2);
    CHECK(procA != nullptr);
    CHECK(procB != nullptr);
    CHECK(sim.memory().find(3) == nullptr);
    if (procA == nullptr || procB == nullptr) return;

    CHECK_EQ(procA->sizeKb, 32);
    CHECK_EQ(procA->pageTable.pageCount(), 4);
    CHECK_EQ(procA->references.size(), static_cast<std::size_t>(5));  // una referencia por tick de ráfaga
    for (int page : procA->references) CHECK(page >= 0 && page <= 3);
    CHECK_EQ(procB->sizeKb, 16);
    CHECK_EQ(procB->pageTable.pageCount(), 2);
    CHECK_EQ(procB->references.size(), static_cast<std::size_t>(3));
    for (int page : procB->references) CHECK(page >= 0 && page <= 1);

    // Paginación bajo demanda: antes de `start` nada está en RAM.
    CHECK_EQ(procA->pageTable.residentCount(), 0);
    CHECK_EQ(procB->pageTable.residentCount(), 0);
    CHECK_EQ(sim.memory().usedFrames(), 0);
    CHECK_EQ(sim.memory().stats().references, 0L);
    CHECK(sim.memory().events().empty());
    CHECK(sim.memory().policy() == ReplacementKind::FIFO);  // política por defecto
}

TEST_CASE("MMU en el motor: load registra cada proceso con su TAM_KB aunque todavía no haya llegado") {
    Simulation sim;
    sim.addProcess("Job_Alpha", 6, 1, 0, 40);
    sim.addProcess("Job_Beta", 4, 2, 1, 24);
    sim.addProcess("Job_Gamma", 5, 1, 2, 32);
    sim.admitArrivals();
    CHECK_EQ(sim.memory().processCount(), static_cast<std::size_t>(3));
    CHECK_EQ(sim.memory().find(1)->pageTable.pageCount(), 5);
    CHECK_EQ(sim.memory().find(2)->pageTable.pageCount(), 3);
    CHECK_EQ(sim.memory().find(3)->pageTable.pageCount(), 4);
    CHECK_EQ(sim.memory().find(1)->references.size(), static_cast<std::size_t>(6));
    CHECK_EQ(sim.memory().find(2)->references.size(), static_cast<std::size_t>(4));
    CHECK_EQ(sim.memory().find(3)->references.size(), static_cast<std::size_t>(5));
    CHECK(sim.table().find(3)->state == ProcessState::New);  // aún no llega, pero ya tiene tabla de páginas
}

TEST_CASE("MMU en el motor: cada tick referencia ref[burst_inicial - burst_restante] antes de consumir la ráfaga") {
    Simulation sim;
    sim.createProcess("Solo", 6, 3, 40);
    const std::vector<int> references = sim.memory().find(1)->references;

    for (long k = 0; k < 6; ++k) {
        const PCB* pcb = sim.table().find(1);
        CHECK_EQ(pcb->burstTotal - pcb->burstRemaining, k);  // índice que debe usar la MMU
        CHECK_EQ(sim.nextTickNumber(), k + 1);
        sim.step();
        CHECK_EQ(sim.memory().events().size(), static_cast<std::size_t>(k + 1));
        const MemoryEvent& event = sim.memory().events().back();
        CHECK_EQ(event.pid, 1);
        CHECK_EQ(event.tick, k + 1);  // el tick N es el intervalo [N − 1, N) del Gantt
        CHECK_EQ(event.page, references[static_cast<std::size_t>(k)]);
        CHECK_EQ(pcb->burstRemaining, 6 - (k + 1));  // después se consumió la ráfaga
        CHECK_EQ(sim.clock(), k + 1);                // y avanzó el reloj
    }
    // Si la MMU leyera el índice después de consumir la ráfaga, el último tick
    // pediría la referencia número 6, que no existe, y step() lanzaría una excepción.
    CHECK(sim.table().find(1)->isFinished());
    CHECK_EQ(sim.memory().stats().references, 6L);
    CHECK_EQ(sim.memory().usedFrames(), 0);
}

TEST_CASE("MMU en el motor: la primera referencia de un proceso siempre es un fallo que toma un marco FREE") {
    Simulation sim;
    sim.createProcess("P1", 3, 3, 32);
    sim.step();
    const MemoryEvent& event = sim.memory().events().back();
    CHECK(event.outcome == AccessOutcome::Loaded);
    CHECK_EQ(event.frame, 0);  // el marco FREE de número más bajo
    const PageTableEntry& entry = sim.memory().find(1)->pageTable.entry(event.page);
    CHECK(entry.present);
    CHECK_EQ(entry.frame, 0);
    CHECK_EQ(entry.loadTick, 1L);
    CHECK_EQ(entry.lastUseTick, 1L);
    CHECK_EQ(sim.memory().frames()[0].pid, 1);
    CHECK_EQ(sim.memory().frames()[0].page, event.page);
    CHECK_EQ(sim.memory().usedFrames(), 1);
}

TEST_CASE("MMU en el motor: Escenario 1 de la Fase II (RR q=2) contra el oráculo FIFO") {
    Simulation sim;
    sim.seedReferences(2026);
    sim.setPolicy(PolicyKind::RoundRobin, 2);
    sim.createProcess("Proc_A", 5, 1, 32);
    sim.createProcess("Proc_B", 3, 2, 16);
    const std::vector<int> refsA = sim.memory().find(1)->references;
    const std::vector<int> refsB = sim.memory().find(2)->references;

    // «pause» en el Tick 3: Proc_A hizo 2 referencias y Proc_B 1.
    for (int i = 0; i < 3; ++i) sim.step();
    CHECK_EQ(sim.clock(), 3L);
    const std::deque<MemoryEvent>& events = sim.memory().events();
    CHECK_EQ(events.size(), static_cast<std::size_t>(3));
    if (events.size() == 3) {
        CHECK_EQ(events[0].pid, 1);
        CHECK_EQ(events[0].page, refsA[0]);
        CHECK_EQ(events[1].pid, 1);
        CHECK_EQ(events[1].page, refsA[1]);
        CHECK_EQ(events[2].pid, 2);
        CHECK_EQ(events[2].page, refsB[0]);
        CHECK_EQ(events[2].tick, 3L);
    }
    // Proc_A fue desalojado al agotar su quantum y conserva sus marcos.
    CHECK(sim.table().find(1)->state == ProcessState::Ready);
    const int distinctA = refsA[0] == refsA[1] ? 1 : 2;
    CHECK_EQ(framesOwnedBy(sim, 1), distinctA);
    CHECK_EQ(sim.memory().find(1)->pageTable.residentCount(), distinctA);
    CHECK_EQ(framesOwnedBy(sim, 2), 1);
    CHECK_EQ(sim.memory().usedFrames(), distinctA + 1);
    checkMemoryInvariants(sim);

    runToCompletion(sim);
    CHECK_EQ(ganttLine(sim),
             "[0-2s: Proc_A] -> [2-4s: Proc_B] -> [4-6s: Proc_A] -> [6-7s: Proc_B] -> [7-8s: Proc_A]");

    // Quién referenció qué en cada tick: lo dicta el Gantt.
    const int pids[] = {1, 1, 2, 2, 1, 1, 2, 1};
    const int indices[] = {0, 1, 0, 1, 2, 3, 2, 4};
    CHECK_EQ(events.size(), static_cast<std::size_t>(8));
    for (std::size_t i = 0; i < events.size() && i < 8; ++i) {
        const std::vector<int>& refs = pids[i] == 1 ? refsA : refsB;
        CHECK_EQ(events[i].tick, static_cast<long>(i + 1));
        CHECK_EQ(events[i].pid, pids[i]);
        CHECK_EQ(events[i].page, refs[static_cast<std::size_t>(indices[i])]);
    }

    // Al terminar ambos, la RAM vuelve a tener sus 8 marcos FREE.
    CHECK_EQ(sim.memory().usedFrames(), 0);
    for (const Frame& frame : sim.memory().frames()) CHECK(frame.isFree());
    CHECK_EQ(sim.memory().stats().references, 8L);
    CHECK_EQ(sim.memory().stats().hits + sim.memory().stats().faults, 8L);
    // La tabla de páginas del proceso terminado se conserva para consultarla (todo P = 0).
    CHECK(sim.memory().find(1) != nullptr);
    CHECK_EQ(sim.memory().find(1)->pageTable.residentCount(), 0);
    checkMemoryInvariants(sim);
}

TEST_CASE("MMU en el motor: RR con varias semillas coincide tick a tick con el oráculo FIFO") {
    long replacements = 0;
    for (std::uint32_t seed = 1; seed <= 25; ++seed) {
        Simulation sim;
        sim.seedReferences(seed);
        sim.setPolicy(PolicyKind::RoundRobin, 2);
        sim.createProcess("Proc_A", 12, 1, 48);  // 6 páginas: la cuota de 3 se llena seguro
        sim.createProcess("Proc_B", 9, 2, 40);   // 5 páginas
        replacements += runAgainstModel(sim, ReplacementKind::FIFO);
        CHECK_EQ(sim.memory().usedFrames(), 0);
        checkMemoryInvariants(sim);
    }
    CHECK(replacements > 50);  // el caso «cuota llena» se ejercitó de verdad
}

TEST_CASE("MMU en el motor: Escenario 2 de la Fase II (SRTF + LRU) contra el oráculo LRU") {
    long replacements = 0;
    for (std::uint32_t seed = 1; seed <= 25; ++seed) {
        Simulation sim;
        sim.seedReferences(seed);
        sim.setReplacement(ReplacementKind::LRU);
        sim.setPolicy(PolicyKind::SRTF);
        sim.addProcess("Job_Alpha", 6, 1, 0, 40);
        sim.addProcess("Job_Beta", 4, 2, 1, 24);
        sim.addProcess("Job_Gamma", 5, 1, 2, 32);
        sim.admitArrivals();
        replacements += runAgainstModel(sim, ReplacementKind::LRU);
        CHECK_EQ(ganttLine(sim),
                 "[0-1s: Job_Alpha] -> [1-5s: Job_Beta] -> [5-10s: Job_Alpha] -> [10-15s: Job_Gamma]");
        CHECK_EQ(sim.memory().stats().references, 15L);
        CHECK_EQ(sim.memory().usedFrames(), 0);
        checkMemoryInvariants(sim);
    }
    CHECK(replacements > 10);
}

TEST_CASE("MMU en el motor: un proceso desalojado por SRTF conserva sus marcos y su tabla de páginas") {
    Simulation sim;
    sim.setPolicy(PolicyKind::SRTF);
    sim.createProcess("Largo", 6, 3, 24);
    sim.step();
    sim.step();
    const std::vector<PageTableEntry> before = sim.memory().find(1)->pageTable.entries();
    const int framesBefore = framesOwnedBy(sim, 1);
    CHECK(framesBefore >= 1);

    sim.createProcess("Corto", 2, 3, 16);  // ráfaga 2 < 4 restantes: desaloja a Largo
    sim.step();
    CHECK(sim.table().find(1)->state == ProcessState::Ready);
    CHECK_EQ(sim.memory().events().back().pid, 2);

    // Mientras Corto ejecuta, nada de Largo cambia: mismos marcos, mismos ticks.
    const std::vector<PageTableEntry>& during = sim.memory().find(1)->pageTable.entries();
    CHECK_EQ(during.size(), before.size());
    for (std::size_t page = 0; page < before.size() && page < during.size(); ++page) {
        CHECK_EQ(during[page].present, before[page].present);
        CHECK_EQ(during[page].frame, before[page].frame);
        CHECK_EQ(during[page].loadTick, before[page].loadTick);
        CHECK_EQ(during[page].lastUseTick, before[page].lastUseTick);
    }
    CHECK_EQ(framesOwnedBy(sim, 1), framesBefore);

    sim.step();  // Corto termina
    CHECK(sim.table().find(2)->isFinished());
    CHECK_EQ(framesOwnedBy(sim, 2), 0);
    CHECK_EQ(framesOwnedBy(sim, 1), framesBefore);

    // Largo retoma donde quedó: su tercera referencia (índice 2), no la primera.
    sim.step();
    const MemoryEvent& resumed = sim.memory().events().back();
    CHECK_EQ(resumed.pid, 1);
    CHECK_EQ(resumed.page, sim.memory().find(1)->references[2]);
    CHECK_EQ(resumed.tick, 5L);
}

TEST_CASE("MMU en el motor: bloquear un proceso no libera sus marcos; terminarlo sí") {
    Simulation sim;
    sim.createProcess("P1", 4, 3, 24);
    sim.createProcess("P2", 2, 3, 16);
    sim.step();
    sim.step();  // P1 agotó su quantum (RR q=2) con 1 o 2 páginas cargadas
    const int framesP1 = framesOwnedBy(sim, 1);
    CHECK(framesP1 >= 1);

    std::string error;
    CHECK(sim.blockProcess(1, error));
    sim.step();
    sim.step();  // P2 ejecuta y termina mientras P1 sigue bloqueado
    CHECK(sim.table().find(2)->isFinished());
    CHECK(sim.table().find(1)->state == ProcessState::Blocked);
    CHECK_EQ(framesOwnedBy(sim, 1), framesP1);  // BLOCKED conserva su memoria
    CHECK_EQ(framesOwnedBy(sim, 2), 0);         // TERMINATED la libera
    const std::size_t eventsWhileBlocked = sim.memory().events().size();

    sim.step();  // CPU ociosa: nadie referencia memoria
    CHECK_EQ(sim.memory().events().size(), eventsWhileBlocked);
    CHECK_EQ(sim.memory().stats().references, sim.busyTicks());

    CHECK(sim.unblockProcess(1, error));
    sim.step();
    CHECK_EQ(sim.memory().events().back().pid, 1);
    CHECK_EQ(sim.memory().events().back().page, sim.memory().find(1)->references[2]);
    runToCompletion(sim);
    CHECK_EQ(sim.memory().usedFrames(), 0);
    checkMemoryInvariants(sim);
}

TEST_CASE("MMU en el motor: la CPU ociosa no genera referencias a memoria") {
    Simulation sim;
    sim.addProcess("Tarde", 2, 3, 3, 16);  // llega en t=3
    sim.admitArrivals();
    for (int i = 0; i < 3; ++i) sim.step();
    CHECK_EQ(sim.clock(), 3L);
    CHECK(sim.memory().events().empty());
    CHECK_EQ(sim.memory().stats().references, 0L);
    sim.step();
    CHECK_EQ(sim.memory().events().size(), static_cast<std::size_t>(1));
    CHECK_EQ(sim.memory().events().back().tick, 4L);  // ejecutó en [3, 4): Tick 4
    runToCompletion(sim);
    CHECK_EQ(sim.memory().stats().references, 2L);
    CHECK_EQ(sim.memory().stats().references, sim.busyTicks());
}

TEST_CASE("MMU en el motor: set_repl en caliente se aplica desde el siguiente fallo") {
    for (std::uint32_t seed = 1; seed <= 10; ++seed) {
        Simulation sim;
        sim.seedReferences(seed);
        sim.createProcess("P1", 40, 3, 64);  // 8 páginas, una sola cola: ejecuta sin interrupciones
        for (int i = 0; i < 20; ++i) sim.step();
        sim.setReplacement(ReplacementKind::LRU);
        CHECK(sim.memory().policy() == ReplacementKind::LRU);
        const std::size_t switchAt = sim.memory().events().size();
        runToCompletion(sim);
        const std::deque<MemoryEvent>& events = sim.memory().events();
        for (std::size_t i = 0; i < events.size(); ++i) {
            if (!events[i].isReplacement()) continue;
            CHECK(events[i].algorithm == (i < switchAt ? ReplacementKind::FIFO : ReplacementKind::LRU));
        }
        checkMemoryInvariants(sim);
    }
}

TEST_CASE("MMU en el motor: ráfaga o tamaño inválidos se rechazan sin crear el PCB ni gastar el PID") {
    Simulation sim;
    bool threw = false;
    try { sim.createProcess("X", 0, 3, 16); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { sim.createProcess("X", kMaxBurstTicks + 1, 3, 16); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { sim.createProcess("X", 5, 3, 0); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { sim.addProcess("X", 5, 3, 0, kMaxProcessSizeKb + 1); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);

    CHECK_EQ(sim.table().size(), static_cast<std::size_t>(0));
    CHECK_EQ(sim.memory().processCount(), static_cast<std::size_t>(0));
    CHECK(!sim.hasUnfinishedWork());
    CHECK_EQ(sim.createProcess("Valido", 5, 3, 16).pid, 1);  // el primer PID sigue siendo el 1
    CHECK_EQ(sim.memory().processCount(), static_cast<std::size_t>(1));
}

TEST_CASE("MMU en el motor: la misma semilla repite las secuencias y otra distinta las cambia") {
    const auto build = [](std::uint32_t seed) {
        Simulation sim;
        sim.seedReferences(seed);
        sim.createProcess("P1", 200, 3, 64);
        sim.createProcess("P2", 200, 3, 40);
        std::vector<int> all = sim.memory().find(1)->references;
        const std::vector<int>& second = sim.memory().find(2)->references;
        all.insert(all.end(), second.begin(), second.end());
        return all;
    };
    CHECK(build(42) == build(42));
    CHECK(build(42) != build(43));

    // Cada proceso recibe una secuencia propia y con variedad: no es una constante.
    const std::vector<int> sample = build(7);
    const std::set<int> distinct(sample.begin(), sample.begin() + 200);
    CHECK_EQ(distinct.size(), static_cast<std::size_t>(8));  // en 200 referencias salen las 8 páginas
    CHECK(std::vector<int>(sample.begin(), sample.begin() + 200) !=
          std::vector<int>(sample.begin() + 200, sample.end()));
}

TEST_CASE("MMU en el motor: sin semilla fija, cada simulación genera secuencias distintas") {
    Simulation first;
    Simulation second;
    first.createProcess("P1", 300, 3, 64);
    second.createProcess("P1", 300, 3, 64);
    // 8^300 combinaciones: que coincidan por azar es imposible en la práctica.
    CHECK(first.memory().find(1)->references != second.memory().find(1)->references);
}

TEST_CASE("MMU en el motor: con más demanda que RAM el sistema sigue consistente (RR y SRTF, FIFO y LRU)") {
    long ramFullEvents = 0;
    for (std::uint32_t seed = 1; seed <= 12; ++seed) {
        for (ReplacementKind kind : {ReplacementKind::FIFO, ReplacementKind::LRU}) {
            for (PolicyKind policy : {PolicyKind::RoundRobin, PolicyKind::SRTF}) {
                Simulation sim;
                sim.seedReferences(seed);
                sim.setReplacement(kind);
                sim.setPolicy(policy, 1);
                // Seis procesos de 4 a 8 páginas: piden hasta 18 marcos y solo hay 8.
                const int sizes[] = {32, 40, 48, 56, 64, 64};
                for (int i = 0; i < 6; ++i) {
                    sim.addProcess("P" + std::to_string(i + 1), 10 + i, 1 + (i % 5), i % 3, sizes[i]);
                }
                sim.admitArrivals();
                int guard = 1000;
                while (sim.hasUnfinishedWork() && guard-- > 0) {
                    sim.step();
                    checkMemoryInvariants(sim);
                }
                CHECK(!sim.hasUnfinishedWork());
                CHECK_EQ(sim.memory().usedFrames(), 0);
                CHECK_EQ(sim.memory().stats().references, 10L + 11 + 12 + 13 + 14 + 15);
                for (const MemoryEvent& event : sim.memory().events()) {
                    if (event.cause == ReplacementCause::RamFull || event.cause == ReplacementCause::RamFullGlobal) {
                        ++ramFullEvents;
                    }
                }
            }
        }
    }
    CHECK(ramFullEvents > 0);  // la RAM se llenó de verdad en alguna combinación
}

TEST_CASE("MMU en el motor: releaseAll vacía también la MMU") {
    Simulation sim;
    sim.createProcess("P1", 3, 3, 32);
    sim.createProcess("P2", 3, 3, 32);
    sim.step();
    sim.step();
    CHECK(sim.memory().usedFrames() > 0);
    CHECK_EQ(sim.releaseAll(), static_cast<std::size_t>(2));
    CHECK_EQ(sim.memory().usedFrames(), 0);
    CHECK_EQ(sim.memory().processCount(), static_cast<std::size_t>(0));
    CHECK(sim.memory().events().empty());
    CHECK_EQ(sim.memory().stats().references, 0L);
}
