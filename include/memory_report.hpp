/**
 * @file memory_report.hpp
 * @brief Formato de salida de los comandos `mem`, `pagetable` y `pagefaults`.
 *
 * Sigue el formato sugerido en la sección 6 del enunciado de la Fase II. Las
 * funciones reciben COPIAS del estado (MemorySnapshot, ProcessMemoryView), así
 * que se ejecutan sin tener tomado el mutex del Kernel.
 */
#ifndef SIM_MEMORY_REPORT_HPP
#define SIM_MEMORY_REPORT_HPP

#include <cstddef>
#include <string>

#include "kernel.hpp"

namespace sim {

/// Referencias que `pagetable` escribe de la secuencia antes de resumir el resto.
constexpr std::size_t kMaxShownReferences = 60;

/**
 * @brief Mapa físico de la RAM (comando `mem`):
 * @code
 *   ==================================================
 *          MAPA DE MEMORIA PRINCIPAL (64 KB / 8 Marcos de 8 KB)
 *          Política de Reemplazo: FIFO | Conjunto Residente: 3 marcos
 *   ==================================================
 *   Marco 00 : [PID 1 - Pág 0]    Marco 04 : [PID 2 - Pág 1]
 *   Marco 01 : [PID 1 - Pág 1]    Marco 05 : [FREE]
 *   ...
 *   ==================================================
 *   Marcos Ocupados: 5 / 8 (62.50%)
 * @endcode
 */
std::string renderMemoryMap(const FrameTable& frames, ReplacementKind replacement);

/**
 * @brief Tabla de páginas de un proceso (comando `pagetable <PID>`):
 * @code
 *   ==================================================
 *        TABLA DE PÁGINAS - Proceso: P1 (PID: 1)
 *        Tamaño: 32 KB | Total Páginas: 4 | Marcos: 3/3
 *        Secuencia Generada (5 ticks): [0, 1, 2, 0, 3]
 *   ==================================================
 *   Pág. Lógica | Marco Físico | Bit Presencia (P) | Info (Carga/Uso)
 *   -----------------------------------------------------------------
 *        0      |      0       |         1         | Tick carga: 1
 *        3      |      -       |         0         | No cargada
 *   ==================================================
 * @endcode
 * La columna Info muestra el tick de carga con FIFO y el de último uso con
 * LRU: la marca de tiempo con la que cada algoritmo elige a su víctima. Al
 * final agrega una línea con el avance del proceso sobre su secuencia.
 */
std::string renderPageTable(const ProcessMemoryView& view);

/**
 * @brief Historial de referencias y resumen (comando `pagefaults`):
 * @code
 *   HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:
 *   [Tick 1] PID 1 (P1) -> Ref Pág 0 : PAGE FAULT -> Asignado Marco 0
 *   [Tick 4] PID 1 (P1) -> Ref Pág 0 : PAGE HIT   -> En Marco 0
 *   [Tick 5] PID 1 (P1) -> Ref Pág 3 : PAGE FAULT (Cuota llena) -> REEMPLAZO FIFO: Sale Pág 0 (Marco 0), Entra Pág 3
 *
 *   RESUMEN DE MEMORIA:
 *   - Total Referencias : 5
 *   - Page Hits         : 1 (20.0%)
 *   - Page Faults       : 4 (80.0%)
 *   - Total Reemplazos  : 1
 * @endcode
 */
std::string renderPageFaults(const MemorySnapshot& snapshot);

/// Una línea del historial, sin el salto de línea final. `name` es el nombre del proceso.
std::string renderMemoryEvent(const MemoryEvent& event, const std::string& name);

/// "5 / 8 (62.50%)": marcos ocupados sobre el total y su porcentaje.
std::string frameUsageText(const FrameTable& frames);

}  // namespace sim

#endif  // SIM_MEMORY_REPORT_HPP
