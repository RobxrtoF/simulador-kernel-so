/**
 * @file memory_manager.hpp
 * @brief Unidad de Gestión de Memoria (MMU): memoria física paginada bajo demanda.
 *
 * El MemoryManager es dueño de las dos estructuras del subsistema de memoria:
 *
 *   1. La memoria principal: un arreglo de kFrameCount marcos (Frame). Cada
 *      marco está FREE o contiene una página de un proceso.
 *   2. El diccionario PID → ProcessMemory: la tabla de páginas del proceso, su
 *      tamaño y su secuencia de referencias.
 *
 * Desacoplamiento (responsabilidad única). El PCB no sabe nada de memoria y
 * este módulo no sabe nada del PCB: ni siquiera incluye pcb.hpp. Lo único que
 * los une es el PID, un entero. El planificador consulta el PCB para decidir
 * quién usa la CPU; la MMU consulta sus propias estructuras con el PID del
 * proceso en ejecución.
 *
 * Hilos: la clase NO es thread-safe por sí sola. Vive dentro de Simulation y,
 * como el resto del estado, queda protegida por el mutex del Kernel. La usa
 * el Hilo Motor de forma síncrona dentro de cada tick; no hay un hilo de memoria.
 */
#ifndef SIM_MEMORY_MANAGER_HPP
#define SIM_MEMORY_MANAGER_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <utility>
#include <vector>

#include "memory_config.hpp"
#include "page_table.hpp"

namespace sim {

/// Algoritmos de reemplazo de páginas disponibles (comando `set_repl`).
enum class ReplacementKind { FIFO, LRU };

/// Política de reemplazo con la que arranca el simulador.
constexpr ReplacementKind kDefaultReplacement = ReplacementKind::FIFO;

/// Nombre del algoritmo tal como lo escribe el usuario: "FIFO" o "LRU".
const char* replacementName(ReplacementKind kind);

/// Un marco físico de la RAM.
struct Frame {
    int pid = kNoOwner;  ///< Proceso dueño de la página cargada (kNoOwner si está FREE).
    int page = kNoPage;  ///< Página lógica de ese proceso que contiene.

    bool isFree() const { return pid == kNoOwner; }
};

/// La memoria principal: kFrameCount marcos, numerados desde 0.
using FrameTable = std::array<Frame, kFrameCount>;

/**
 * @brief Entrada de la MMU para un proceso, vinculada a él por su PID.
 *
 * Es todo lo que el sistema sabe de la memoria de un proceso. Se crea al nacer
 * el proceso (`create` o `load`) y se conserva después de que termina, con
 * todas sus páginas fuera de RAM, para poder consultarla con `pagetable`.
 */
struct ProcessMemory {
    int sizeKb;                   ///< Tamaño del proceso (tam_kb).
    PageTable pageTable;          ///< Una entrada por página lógica: ceil(tam_kb / 8).
    std::vector<int> references;  ///< Secuencia de referencias: una página por tick de ráfaga.

    ProcessMemory(int sizeKbValue, std::vector<int> referenceString)
        : sizeKb(sizeKbValue), pageTable(pagesForSize(sizeKbValue)), references(std::move(referenceString)) {}
};

class MemoryManager {
public:
    /// Crea la RAM vacía (todos los marcos FREE) con la política FIFO. La semilla es aleatoria.
    MemoryManager();
    /// Igual, con una semilla fija: las secuencias de referencias son reproducibles.
    explicit MemoryManager(std::uint32_t seed);

    /// Reinicia el generador de las secuencias de referencias con `seed`.
    void seed(std::uint32_t seed);

    // --------------------------------------------------------------- procesos
    /**
     * @brief Registra un proceso recién creado.
     *
     * Crea su tabla de páginas (todas con el bit de presencia en 0) y genera su
     * secuencia de referencias: `burst` números aleatorios en
     * [0, total_paginas − 1], uno por cada tick que pasará en la CPU.
     *
     * @throws std::invalid_argument si el PID ya está registrado o algún valor es inválido.
     */
    const ProcessMemory& registerProcess(int pid, int sizeKb, long burst);

    /// Igual, pero con la secuencia de referencias dada (casos calculados a mano en las pruebas).
    const ProcessMemory& registerProcess(int pid, int sizeKb, std::vector<int> references);

    /// Entrada de la MMU del proceso `pid`, o nullptr si no está registrado.
    const ProcessMemory* find(int pid) const;

    /**
     * @brief Libera todos los marcos del proceso `pid` (lo llama el motor al pasar a TERMINATED).
     * @return Cantidad de marcos que volvieron a FREE.
     */
    int release(int pid);

    // ---------------------------------------------------------------- política
    /// Cambia el algoritmo de reemplazo; se aplica desde el siguiente fallo de página.
    void setPolicy(ReplacementKind kind) { policy_ = kind; }
    ReplacementKind policy() const { return policy_; }

    // --------------------------------------------------------------- consultas
    /// Mapa físico de la RAM (comando `mem`).
    const FrameTable& frames() const { return frames_; }
    /// Marcos ocupados en este instante.
    int usedFrames() const;
    /// Cantidad de procesos registrados.
    std::size_t processCount() const { return processes_.size(); }

    /// Vacía la RAM y olvida todos los procesos (cierre del simulador).
    void clear();

private:
    /// Genera `length` referencias aleatorias a páginas en [0, pageCount − 1].
    std::vector<int> generateReferences(int pageCount, long length);
    /// Inserta la entrada del proceso tras validar el PID y el tamaño.
    const ProcessMemory& insert(int pid, int sizeKb, std::vector<int> references);
    ProcessMemory* findMutable(int pid);

    FrameTable frames_{};                         ///< Memoria principal (todos FREE al inicio).
    std::map<int, ProcessMemory> processes_;      ///< PID → entrada de la MMU.
    ReplacementKind policy_ = kDefaultReplacement;
    std::mt19937 rng_;                            ///< Generador de las secuencias de referencias.
};

}  // namespace sim

#endif  // SIM_MEMORY_MANAGER_HPP
