/**
 * @file page_table.cpp
 * @brief Implementación de la tabla de páginas.
 */
#include "page_table.hpp"

#include <stdexcept>
#include <string>

namespace sim {

PageTable::PageTable(int pageCount) {
    if (pageCount <= 0) throw std::invalid_argument("Una tabla de páginas necesita al menos una página.");
    entries_.resize(static_cast<std::size_t>(pageCount));  // todas con P = 0
}

void PageTable::requirePage(int page) const {
    if (!hasPage(page)) {
        throw std::out_of_range("Página " + std::to_string(page) + " fuera de la tabla (0.." +
                                std::to_string(pageCount() - 1) + ").");
    }
}

PageTableEntry& PageTable::at(int page) {
    requirePage(page);
    return entries_[static_cast<std::size_t>(page)];
}

const PageTableEntry& PageTable::entry(int page) const {
    requirePage(page);
    return entries_[static_cast<std::size_t>(page)];
}

std::vector<int> PageTable::residentPages() const {
    std::vector<int> pages;
    for (int page = 0; page < pageCount(); ++page) {
        if (entries_[static_cast<std::size_t>(page)].present) pages.push_back(page);
    }
    return pages;
}

void PageTable::load(int page, int frame, long tick) {
    PageTableEntry& target = at(page);
    if (target.present) throw std::logic_error("La página " + std::to_string(page) + " ya está en RAM.");
    target.present = true;
    target.frame = frame;
    target.loadTick = tick;     // FIFO ordena por este instante
    target.lastUseTick = tick;  // cargarla es también su primer acceso
    ++residentCount_;
}

void PageTable::touch(int page, long tick) {
    PageTableEntry& target = at(page);
    if (!target.present) throw std::logic_error("La página " + std::to_string(page) + " no está en RAM.");
    target.lastUseTick = tick;  // LRU ordena por este instante
}

int PageTable::unload(int page) {
    PageTableEntry& target = at(page);
    if (!target.present) throw std::logic_error("La página " + std::to_string(page) + " no está en RAM.");
    const int frame = target.frame;
    target = PageTableEntry{};  // P = 0, sin marco y sin marcas de tiempo
    --residentCount_;
    return frame;
}

}  // namespace sim
