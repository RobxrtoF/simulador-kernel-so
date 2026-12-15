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
 * Paginación bajo demanda con reemplazo local. Registrar un proceso no ocupa
 * ningún marco: las páginas se cargan cuando se referencian (access()). Un
 * proceso ocupa como máximo kResidentSetLimit marcos; al llenarse esa cuota,
 * cada fallo de página expulsa una de SUS PROPIAS páginas, elegida con FIFO o
 * con LRU. Las páginas de los demás procesos no se tocan.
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
#include <deque>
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

/// Marcas de tiempo de la página que ocupa un marco (kNoTick si el marco está FREE).
struct FrameTimes {
    long loadTick = kNoTick;     ///< Tick en que la página entró al marco: lo que mira FIFO.
    long lastUseTick = kNoTick;  ///< Tick de su última referencia: lo que mira LRU.
};

/// Las marcas de tiempo de los kFrameCount marcos, en el mismo orden que FrameTable.
using FrameTimesTable = std::array<FrameTimes, kFrameCount>;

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
    long hits = 0;                ///< Aciertos de este proceso.
    long faults = 0;              ///< Fallos de página de este proceso.

    ProcessMemory(int sizeKbValue, std::vector<int> referenceString)
        : sizeKb(sizeKbValue), pageTable(pagesForSize(sizeKbValue)), references(std::move(referenceString)) {}
};

/// Cómo se resolvió una referencia a memoria.
enum class AccessOutcome {
    Hit,      ///< Page hit: la página ya estaba en RAM (P = 1).
    Loaded,   ///< Page fault resuelto con un marco FREE.
    Replaced  ///< Page fault resuelto expulsando una página (reemplazo).
};

/// Por qué un fallo de página terminó en reemplazo.
enum class ReplacementCause {
    None,          ///< No hubo reemplazo.
    QuotaFull,     ///< El proceso ya ocupaba sus 3 marcos: es el caso que define el enunciado.
    RamFull,       ///< No quedaban marcos FREE; el proceso cedió una de sus propias páginas.
    RamFullGlobal  ///< No quedaban marcos FREE y el proceso no tenía ninguna página en RAM.
};

/**
 * @brief Una referencia a memoria ya resuelta: una línea del comando `pagefaults`.
 *
 * `tick` es el número del ciclo de CPU en que ocurrió, contado desde 1: el
 * tick N es el intervalo [N − 1, N) del diagrama de Gantt.
 */
struct MemoryEvent {
    long tick = 0;                                     ///< Ciclo de CPU (1, 2, 3...).
    int pid = kNoOwner;                                ///< Proceso que hizo la referencia.
    int page = kNoPage;                                ///< Página solicitada.
    AccessOutcome outcome = AccessOutcome::Hit;        ///< Acierto, carga o reemplazo.
    int frame = kNoFrame;                              ///< Marco donde está (o quedó) la página.
    ReplacementCause cause = ReplacementCause::None;   ///< Motivo del reemplazo, si lo hubo.
    ReplacementKind algorithm = kDefaultReplacement;   ///< Algoritmo que eligió a la víctima.
    int victimPid = kNoOwner;                          ///< Dueño de la página expulsada.
    int victimPage = kNoPage;                          ///< Página expulsada.

    bool isFault() const { return outcome != AccessOutcome::Hit; }
    bool isReplacement() const { return outcome == AccessOutcome::Replaced; }
};

/// Contadores globales de la memoria (resumen del comando `pagefaults`).
struct MemoryStats {
    long references = 0;    ///< Referencias resueltas = ticks de CPU ejecutados.
    long hits = 0;          ///< Aciertos.
    long faults = 0;        ///< Fallos de página.
    long replacements = 0;  ///< Fallos que necesitaron expulsar una página.

    /// Porcentaje de aciertos sobre el total de referencias (0 si no hay ninguna).
    double hitRate() const { return references > 0 ? 100.0 * static_cast<double>(hits) / references : 0.0; }
    /// Porcentaje de fallos sobre el total de referencias (0 si no hay ninguna).
    double faultRate() const { return references > 0 ? 100.0 * static_cast<double>(faults) / references : 0.0; }
};

/// Referencias que conserva el historial; las más antiguas se descartan al superar el tope.
constexpr std::size_t kEventLogCapacity = 5000;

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

    // ------------------------------------------------------------------ acceso
    /**
     * @brief Resuelve la referencia a memoria de un tick de CPU del proceso `pid`.
     *
     * Es el paso que el motor ejecuta antes de consumir la ráfaga:
     *   1. Página solicitada = references[referenceIndex], donde el índice es el
     *      avance del proceso (ráfaga inicial − ráfaga restante, tomado del PCB).
     *   2. Si su bit de presencia es 1 hay un acierto (page hit): se anota el
     *      último uso de la página.
     *   3. Si es 0 hay un fallo de página (page fault):
     *        - con menos de 3 marcos, la página entra en el primer marco FREE;
     *        - con la cuota llena, se expulsa una página del propio proceso:
     *          FIFO elige la que lleva más tiempo cargada y LRU la que lleva más
     *          tiempo sin usarse. La nueva ocupa el marco de la víctima.
     *
     * RAM llena (caso que el enunciado no define): si el proceso tiene menos de
     * 3 marcos pero no queda ninguno FREE, cede una de sus propias páginas con
     * el mismo algoritmo. Solo si no tiene ninguna página en RAM, el algoritmo
     * se aplica sobre todos los marcos, porque no hay reemplazo local posible.
     *
     * @param referenceIndex Posición en la secuencia de referencias (desde 0).
     * @param tick Número del ciclo de CPU (desde 1); se guarda como carga y último uso.
     * @return El evento ya registrado en el historial.
     * @throws std::out_of_range si el PID no está registrado o el índice no existe.
     */
    MemoryEvent access(int pid, long referenceIndex, long tick);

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
    /// Tick de carga y de último uso de la página de cada marco (para mostrarlos junto al mapa).
    FrameTimesTable frameTimes() const;
    /// Marcos ocupados en este instante.
    int usedFrames() const;
    /// Cantidad de procesos registrados.
    std::size_t processCount() const { return processes_.size(); }
    /// Contadores de referencias, aciertos, fallos y reemplazos.
    const MemoryStats& stats() const { return stats_; }
    /// Historial cronológico de referencias (como mucho kEventLogCapacity).
    const std::deque<MemoryEvent>& events() const { return events_; }
    /// Referencias antiguas que ya no están en el historial por haber superado el tope.
    long droppedEvents() const { return droppedEvents_; }

    /// Vacía la RAM, el historial y los contadores, y olvida todos los procesos (cierre del simulador).
    void clear();

private:
    /// Genera `length` referencias aleatorias a páginas en [0, pageCount − 1].
    std::vector<int> generateReferences(int pageCount, long length);
    /// Inserta la entrada del proceso tras validar el PID y el tamaño.
    const ProcessMemory& insert(int pid, int sizeKb, std::vector<int> references);
    ProcessMemory* findMutable(int pid);

    /// Primer marco FREE de la RAM (el de número más bajo), o kNoFrame si no queda ninguno.
    int findFreeFrame() const;
    /// Marcos que ocupa `pid`, en orden ascendente.
    std::vector<int> framesOf(int pid) const;
    /**
     * @brief Elige la víctima entre los marcos `candidates` con la política activa.
     *
     * FIFO: el marco cuya página tiene el tick de carga más antiguo.
     * LRU: el marco cuya página tiene el último uso más antiguo.
     * A igualdad (no ocurre en el simulador, donde hay una referencia por tick)
     * gana el marco de número más bajo.
     */
    int selectVictimFrame(const std::vector<int>& candidates) const;
    /// Resuelve un fallo sin marco disponible: expulsa a la víctima y completa `event`.
    void replacePage(const ProcessMemory& process, MemoryEvent& event);
    /// Agrega el evento al historial, descartando el más antiguo si se superó el tope.
    void record(const MemoryEvent& event);

    FrameTable frames_{};                         ///< Memoria principal (todos FREE al inicio).
    std::map<int, ProcessMemory> processes_;      ///< PID → entrada de la MMU.
    ReplacementKind policy_ = kDefaultReplacement;
    MemoryStats stats_;                           ///< Contadores globales.
    std::deque<MemoryEvent> events_;              ///< Historial de referencias (acotado).
    long droppedEvents_ = 0;                      ///< Referencias descartadas del historial.
    std::mt19937 rng_;                            ///< Generador de las secuencias de referencias.
};

}  // namespace sim

#endif  // SIM_MEMORY_MANAGER_HPP
