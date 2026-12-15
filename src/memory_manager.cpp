/**
 * @file memory_manager.cpp
 * @brief Implementación de la MMU: registro de procesos, marcos y liberación.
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
    if (sizeKb <= 0 || sizeKb > kMaxProcessSizeKb) {
        throw std::invalid_argument("El tamaño del proceso debe estar entre 1 y " +
                                    std::to_string(kMaxProcessSizeKb) + " KB.");
    }
    if (burst <= 0 || burst > kMaxBurstTicks) {
        throw std::invalid_argument("La ráfaga debe estar entre 1 y " + std::to_string(kMaxBurstTicks) + " ticks.");
    }
    return insert(pid, sizeKb, generateReferences(pagesForSize(sizeKb), burst));
}

const ProcessMemory& MemoryManager::registerProcess(int pid, int sizeKb, std::vector<int> references) {
    if (sizeKb <= 0 || sizeKb > kMaxProcessSizeKb) {
        throw std::invalid_argument("El tamaño del proceso debe estar entre 1 y " +
                                    std::to_string(kMaxProcessSizeKb) + " KB.");
    }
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
}

}  // namespace sim
