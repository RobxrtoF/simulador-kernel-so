/**
 * @file page_table.hpp
 * @brief Tabla de páginas de un proceso: correspondencia página lógica → marco físico.
 *
 * Cada proceso tiene su propia tabla, con una entrada por página lógica. La
 * tabla NO vive en el PCB: la guarda la MMU (MemoryManager) en un diccionario
 * indexado por PID. El PCB sigue dedicado a la planificación.
 */
#ifndef SIM_PAGE_TABLE_HPP
#define SIM_PAGE_TABLE_HPP

#include <vector>

#include "memory_config.hpp"

namespace sim {

/**
 * @brief Entrada de la tabla de páginas (una por página lógica).
 *
 * Los dos ticks son los metadatos que usan los algoritmos de reemplazo:
 * FIFO compara `loadTick` y LRU compara `lastUseTick`.
 */
struct PageTableEntry {
    bool present = false;        ///< Bit de presencia (P): true si la página está en RAM.
    int frame = kNoFrame;        ///< Marco físico que la contiene (kNoFrame si P = 0).
    long loadTick = kNoTick;     ///< Tick en que se cargó en RAM (criterio de FIFO).
    long lastUseTick = kNoTick;  ///< Tick de su último acceso (criterio de LRU).
};

/**
 * @brief Tabla de páginas de un proceso.
 *
 * Solo lleva la cuenta de qué páginas están en RAM y en qué marco; no decide
 * qué marco usar ni a quién expulsar (eso es trabajo de la MMU). Las
 * operaciones validan sus precondiciones y lanzan una excepción si se violan,
 * para que un error de programación no corrompa la tabla en silencio.
 */
class PageTable {
public:
    /// Crea la tabla con `pageCount` páginas, todas con el bit de presencia en 0.
    explicit PageTable(int pageCount);

    /// Cantidad de páginas lógicas del proceso.
    int pageCount() const { return static_cast<int>(entries_.size()); }
    /// true si `page` es un número de página válido (0 .. pageCount − 1).
    bool hasPage(int page) const { return page >= 0 && page < pageCount(); }

    /// Entrada de la página `page`. Lanza std::out_of_range si no existe.
    const PageTableEntry& entry(int page) const;
    /// Todas las entradas, en orden de página.
    const std::vector<PageTableEntry>& entries() const { return entries_; }

    /// Páginas con el bit de presencia en 1 (marcos que ocupa el proceso).
    int residentCount() const { return residentCount_; }
    /// Números de las páginas residentes, en orden ascendente.
    std::vector<int> residentPages() const;

    /// Carga `page` en `frame` durante `tick`: P pasa a 1 y se anotan carga y último uso.
    void load(int page, int frame, long tick);
    /// Registra un acceso a una página residente: actualiza su último uso.
    void touch(int page, long tick);
    /// Saca `page` de RAM: P pasa a 0. Devuelve el marco que ocupaba.
    int unload(int page);

private:
    /// Lanza std::out_of_range si `page` no pertenece a la tabla.
    void requirePage(int page) const;
    PageTableEntry& at(int page);

    std::vector<PageTableEntry> entries_;  ///< Una entrada por página lógica.
    int residentCount_ = 0;                ///< Entradas con P = 1.
};

}  // namespace sim

#endif  // SIM_PAGE_TABLE_HPP
