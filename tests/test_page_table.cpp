/**
 * @file test_page_table.cpp
 * @brief Pruebas de los parámetros de la arquitectura de memoria y de la tabla de páginas.
 */
#include <stdexcept>
#include <vector>

#include "memory_config.hpp"
#include "page_table.hpp"
#include "test_framework.hpp"

using namespace sim;

// La arquitectura es fija: si alguien cambia una constante, la compilación lo delata.
static_assert(kRamSizeKb == 64, "La RAM del enunciado es de 64 KB");
static_assert(kPageSizeKb == 8, "Las páginas y los marcos son de 8 KB");
static_assert(kFrameCount == 8, "64 KB / 8 KB = 8 marcos");
static_assert(kResidentSetLimit == 3, "El conjunto residente es de 3 marcos");

namespace {

/// true si `action` lanza una excepción del tipo `Error`.
template <class Error, class Action>
bool throws(Action action) {
    try {
        action();
    } catch (const Error&) {
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE("Memoria: total_paginas = ceil(tam_kb / 8.0)") {
    CHECK_EQ(pagesForSize(32), 4);   // ejemplo del enunciado: 32 KB -> páginas 0..3
    CHECK_EQ(pagesForSize(16), 2);   // Proc_B del Escenario 1
    CHECK_EQ(pagesForSize(40), 5);   // Job_Alpha del Escenario 2
    CHECK_EQ(pagesForSize(24), 3);   // Job_Beta
    CHECK_EQ(pagesForSize(8), 1);    // exactamente una página
    CHECK_EQ(pagesForSize(1), 1);    // menos de una página: se redondea hacia arriba
    CHECK_EQ(pagesForSize(9), 2);    // un KB de más ya necesita otra página
    CHECK_EQ(pagesForSize(33), 5);
    CHECK_EQ(pagesForSize(64), 8);   // un proceso del tamaño de la RAM
    CHECK_EQ(pagesForSize(kMaxProcessSizeKb), 128);
}

TEST_CASE("Tabla de páginas: nace con todas las páginas fuera de RAM (P = 0)") {
    const PageTable table(4);
    CHECK_EQ(table.pageCount(), 4);
    CHECK_EQ(table.residentCount(), 0);
    CHECK(table.residentPages().empty());
    for (int page = 0; page < 4; ++page) {
        const PageTableEntry& entry = table.entry(page);
        CHECK(!entry.present);
        CHECK_EQ(entry.frame, kNoFrame);
        CHECK_EQ(entry.loadTick, kNoTick);
        CHECK_EQ(entry.lastUseTick, kNoTick);
    }
}

TEST_CASE("Tabla de páginas: cargar una página pone P = 1 y anota marco, carga y último uso") {
    PageTable table(4);
    table.load(2, 5, 7);
    const PageTableEntry& entry = table.entry(2);
    CHECK(entry.present);
    CHECK_EQ(entry.frame, 5);
    CHECK_EQ(entry.loadTick, 7L);
    CHECK_EQ(entry.lastUseTick, 7L);  // la carga cuenta como su primer acceso
    CHECK_EQ(table.residentCount(), 1);
    CHECK(!table.entry(0).present);   // las demás no cambian
}

TEST_CASE("Tabla de páginas: un acceso solo actualiza el último uso, no el tick de carga") {
    PageTable table(3);
    table.load(1, 0, 2);
    table.touch(1, 9);
    CHECK_EQ(table.entry(1).loadTick, 2L);     // FIFO sigue viendo la carga original
    CHECK_EQ(table.entry(1).lastUseTick, 9L);  // LRU ve el acceso nuevo
    CHECK_EQ(table.entry(1).frame, 0);
}

TEST_CASE("Tabla de páginas: sacar una página devuelve su marco y deja P = 0") {
    PageTable table(3);
    table.load(0, 4, 1);
    table.load(2, 6, 2);
    CHECK_EQ(table.unload(0), 4);
    CHECK(!table.entry(0).present);
    CHECK_EQ(table.entry(0).frame, kNoFrame);
    CHECK_EQ(table.entry(0).loadTick, kNoTick);
    CHECK_EQ(table.residentCount(), 1);
    CHECK(table.residentPages() == std::vector<int>{2});
}

TEST_CASE("Tabla de páginas: las páginas residentes se listan en orden ascendente") {
    PageTable table(5);
    table.load(4, 0, 1);
    table.load(1, 1, 2);
    table.load(3, 2, 3);
    CHECK(table.residentPages() == (std::vector<int>{1, 3, 4}));
    CHECK_EQ(table.residentCount(), 3);
}

TEST_CASE("Tabla de páginas: las operaciones inválidas se rechazan con una excepción") {
    PageTable table(2);
    CHECK(!table.hasPage(-1));
    CHECK(table.hasPage(0));
    CHECK(table.hasPage(1));
    CHECK(!table.hasPage(2));
    CHECK(throws<std::out_of_range>([&] { table.entry(2); }));
    CHECK(throws<std::out_of_range>([&] { table.load(-1, 0, 1); }));
    CHECK(throws<std::logic_error>([&] { table.touch(0, 1); }));    // no está en RAM
    CHECK(throws<std::logic_error>([&] { table.unload(1); }));      // no está en RAM
    table.load(0, 3, 1);
    CHECK(throws<std::logic_error>([&] { table.load(0, 4, 2); }));  // ya está en RAM
    CHECK_EQ(table.entry(0).frame, 3);                              // la tabla no se corrompió
    CHECK_EQ(table.residentCount(), 1);
    CHECK(throws<std::invalid_argument>([] { PageTable empty(0); }));
}
