/**
 * @file memory_manager.cpp
 * @brief Implementación de la MMU: registro de procesos, paginación bajo demanda y reemplazo.
 */
#include "memory_manager.hpp"

#include <stdexcept>
#include <string>
#include <utility>

namespace sim {

const char* replacementName(ReplacementKind kind) {
    switch (kind) {
        case ReplacementKind::FIFO: return "FIFO";
        case ReplacementKind::LRU:  return "LRU";
    }
    return "?";
}

MemoryManager::MemoryManager() : MemoryManager(std::random_device{}()) {}

MemoryManager::MemoryManager(std::uint32_t seedValue) : rng_(seedValue) {}

void MemoryManager::seed(std::uint32_t seedValue) { rng_.seed(seedValue); }

// ------------------------------------------------------------------- procesos

namespace {

void requireValidSize(int sizeKb) {
    if (!isValidProcessSize(sizeKb)) {
        throw std::invalid_argument("El tamaño del proceso debe estar entre 1 y " +
                                    std::to_string(kMaxProcessSizeKb) + " KB.");
    }
}

}  // namespace

std::vector<int> MemoryManager::generateReferences(int pageCount, long length) {
    std::vector<int> references(static_cast<std::size_t>(length));
    // rng_() entrega 32 bits uniformes; el resto de dividir por la cantidad de
    // páginas deja un número de página válido: 0 .. pageCount − 1. Se usa el
    // resto y no std::uniform_int_distribution porque esta última da resultados
    // distintos según la biblioteca estándar, y con una misma semilla la
    // secuencia debe ser igual en Linux y en macOS.
    const auto pages = static_cast<std::uint32_t>(pageCount);
    for (int& reference : references) reference = static_cast<int>(rng_() % pages);
    return references;
}

const ProcessMemory& MemoryManager::registerProcess(int pid, int sizeKb, long burst) {
    requireValidSize(sizeKb);
    if (!isValidBurst(burst)) {
        throw std::invalid_argument("La ráfaga debe estar entre 1 y " + std::to_string(kMaxBurstTicks) + " ticks.");
    }
    return insert(pid, sizeKb, generateReferences(pagesForSize(sizeKb), burst));
}

const ProcessMemory& MemoryManager::registerProcess(int pid, int sizeKb, std::vector<int> references) {
    requireValidSize(sizeKb);
    if (references.empty()) throw std::invalid_argument("La secuencia de referencias no puede estar vacía.");
    const int pageCount = pagesForSize(sizeKb);
    for (int page : references) {
        if (page < 0 || page >= pageCount) {
            throw std::invalid_argument("La secuencia referencia la página " + std::to_string(page) +
                                        ", que no existe (0.." + std::to_string(pageCount - 1) + ").");
        }
    }
    return insert(pid, sizeKb, std::move(references));
}

const ProcessMemory& MemoryManager::insert(int pid, int sizeKb, std::vector<int> references) {
    if (pid <= kNoOwner) throw std::invalid_argument("El PID debe ser un entero positivo.");
    if (processes_.count(pid) != 0) {
        throw std::invalid_argument("El PID " + std::to_string(pid) + " ya está registrado en la MMU.");
    }
    // PID → ProcessMemory: este diccionario es el único vínculo entre el proceso y su memoria.
    const auto inserted = processes_.emplace(pid, ProcessMemory(sizeKb, std::move(references)));
    return inserted.first->second;
}

const ProcessMemory* MemoryManager::find(int pid) const {
    const auto it = processes_.find(pid);
    return it == processes_.end() ? nullptr : &it->second;
}

ProcessMemory* MemoryManager::findMutable(int pid) {
    const auto it = processes_.find(pid);
    return it == processes_.end() ? nullptr : &it->second;
}

// --------------------------------------------------------------------- acceso

MemoryEvent MemoryManager::access(int pid, long referenceIndex, long tick) {
    ProcessMemory* process = findMutable(pid);
    if (process == nullptr) {
        throw std::out_of_range("El PID " + std::to_string(pid) + " no está registrado en la MMU.");
    }
    if (referenceIndex < 0 || referenceIndex >= static_cast<long>(process->references.size())) {
        throw std::out_of_range("El proceso PID " + std::to_string(pid) + " no tiene la referencia número " +
                                std::to_string(referenceIndex) + ".");
    }
    PageTable& table = process->pageTable;

    // 1) Página que el proceso pide en este tick.
    MemoryEvent event;
    event.tick = tick;
    event.pid = pid;
    event.page = process->references[static_cast<std::size_t>(referenceIndex)];
    ++stats_.references;

    // 2) Consulta de la tabla de páginas: bit de presencia.
    const PageTableEntry& entry = table.entry(event.page);
    if (entry.present) {
        // PAGE HIT: la página ya reside en RAM. Solo se anota su último uso (lo necesita LRU).
        table.touch(event.page, tick);
        event.outcome = AccessOutcome::Hit;
        event.frame = entry.frame;
        ++stats_.hits;
        ++process->hits;
    } else {
        // PAGE FAULT: hay que traer la página a un marco.
        ++stats_.faults;
        ++process->faults;
        const bool belowQuota = table.residentCount() < kResidentSetLimit;
        const int freeFrame = belowQuota ? findFreeFrame() : kNoFrame;
        if (freeFrame != kNoFrame) {
            event.outcome = AccessOutcome::Loaded;  // todavía hay sitio: marco FREE
            event.frame = freeFrame;
        } else {
            replacePage(*process, event);           // cuota (o RAM) llena: reemplazo
            ++stats_.replacements;
        }
        table.load(event.page, event.frame, tick);  // bit de presencia a 1
        frames_[static_cast<std::size_t>(event.frame)] = Frame{pid, event.page};
    }

    record(event);
    return event;
}

void MemoryManager::replacePage(const ProcessMemory& process, MemoryEvent& event) {
    // Reemplazo LOCAL: los candidatos son solo los marcos del propio proceso.
    std::vector<int> candidates = framesOf(event.pid);
    if (process.pageTable.residentCount() >= kResidentSetLimit) {
        event.cause = ReplacementCause::QuotaFull;
    } else if (!candidates.empty()) {
        event.cause = ReplacementCause::RamFull;
    } else {
        // Sin páginas propias no hay reemplazo local posible: el algoritmo mira toda la RAM.
        event.cause = ReplacementCause::RamFullGlobal;
        for (int frame = 0; frame < kFrameCount; ++frame) candidates.push_back(frame);
    }

    const int victimFrame = selectVictimFrame(candidates);
    const Frame victim = frames_[static_cast<std::size_t>(victimFrame)];
    findMutable(victim.pid)->pageTable.unload(victim.page);  // la víctima pasa a P = 0

    event.outcome = AccessOutcome::Replaced;
    event.algorithm = policy_;
    event.frame = victimFrame;  // la página nueva hereda el marco de la víctima
    event.victimPid = victim.pid;
    event.victimPage = victim.page;
}

int MemoryManager::selectVictimFrame(const std::vector<int>& candidates) const {
    int victimFrame = kNoFrame;
    long victimKey = 0;
    for (int frameIndex : candidates) {
        const Frame& frame = frames_[static_cast<std::size_t>(frameIndex)];
        const PageTableEntry& entry = processes_.at(frame.pid).pageTable.entry(frame.page);
        // FIFO mira cuándo ENTRÓ la página; LRU, cuándo se USÓ por última vez.
        const long key = policy_ == ReplacementKind::FIFO ? entry.loadTick : entry.lastUseTick;
        if (victimFrame == kNoFrame || key < victimKey) {  // el tick más antiguo pierde
            victimFrame = frameIndex;
            victimKey = key;
        }
    }
    return victimFrame;
}

int MemoryManager::findFreeFrame() const {
    for (int frame = 0; frame < kFrameCount; ++frame) {
        if (frames_[static_cast<std::size_t>(frame)].isFree()) return frame;
    }
    return kNoFrame;
}

std::vector<int> MemoryManager::framesOf(int pid) const {
    std::vector<int> owned;
    for (int frame = 0; frame < kFrameCount; ++frame) {
        if (frames_[static_cast<std::size_t>(frame)].pid == pid) owned.push_back(frame);
    }
    return owned;
}

void MemoryManager::record(const MemoryEvent& event) {
    events_.push_back(event);
    if (events_.size() > kEventLogCapacity) {
        events_.pop_front();
        ++droppedEvents_;
    }
}

int MemoryManager::release(int pid) {
    ProcessMemory* process = findMutable(pid);
    if (process == nullptr) return 0;
    int released = 0;
    for (int page : process->pageTable.residentPages()) {
        const int frame = process->pageTable.unload(page);  // bit de presencia a 0
        frames_[static_cast<std::size_t>(frame)] = Frame{};  // el marco vuelve a FREE
        ++released;
    }
    return released;
}

// ------------------------------------------------------------------ consultas

FrameTimesTable MemoryManager::frameTimes() const {
    FrameTimesTable times{};
    for (std::size_t index = 0; index < frames_.size(); ++index) {
        const Frame& frame = frames_[index];
        if (frame.isFree()) continue;
        const PageTableEntry& entry = processes_.at(frame.pid).pageTable.entry(frame.page);
        times[index] = FrameTimes{entry.loadTick, entry.lastUseTick};
    }
    return times;
}

int MemoryManager::usedFrames() const {
    int used = 0;
    for (const Frame& frame : frames_) {
        if (!frame.isFree()) ++used;
    }
    return used;
}

void MemoryManager::clear() {
    frames_ = FrameTable{};
    processes_.clear();
    stats_ = MemoryStats{};
    events_.clear();
    droppedEvents_ = 0;
}

}  // namespace sim
