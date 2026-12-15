/**
 * @file test_memory_manager.cpp
 * @brief Pruebas de la MMU: registro de procesos por PID, secuencias de referencias y marcos.
 */
#include "memory_manager.hpp"

// Desacoplamiento PCB / MMU: las cabeceras de memoria no deben arrastrar al PCB.
// Si alguien incluyera pcb.hpp desde la MMU, esta prueba dejaría de compilar.
#ifdef SIM_PCB_HPP
#error "La MMU no debe depender del PCB: memory_manager.hpp incluye pcb.hpp"
#endif

#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "test_framework.hpp"

using namespace sim;

namespace {

template <class Action>
bool rejects(Action action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE("MMU: la RAM arranca con los 8 marcos en FREE y la política FIFO") {
    const MemoryManager mmu(1);
    CHECK_EQ(mmu.frames().size(), static_cast<std::size_t>(8));
    for (const Frame& frame : mmu.frames()) {
        CHECK(frame.isFree());
        CHECK_EQ(frame.pid, kNoOwner);
        CHECK_EQ(frame.page, kNoPage);
    }
    CHECK_EQ(mmu.usedFrames(), 0);
    CHECK(mmu.policy() == ReplacementKind::FIFO);
    CHECK_EQ(std::string(replacementName(ReplacementKind::FIFO)), "FIFO");
    CHECK_EQ(std::string(replacementName(ReplacementKind::LRU)), "LRU");
}

TEST_CASE("MMU: registrar un proceso crea su tabla de páginas con P = 0 (Escenario 1)") {
    MemoryManager mmu(7);
    const ProcessMemory& procA = mmu.registerProcess(1, 32, 5);  // create Proc_A 5 32 1
    const ProcessMemory& procB = mmu.registerProcess(2, 16, 3);  // create Proc_B 3 16 2

    CHECK_EQ(procA.sizeKb, 32);
    CHECK_EQ(procA.pageTable.pageCount(), 4);  // páginas 0..3
    CHECK_EQ(procA.references.size(), static_cast<std::size_t>(5));
    CHECK_EQ(procB.pageTable.pageCount(), 2);  // páginas 0..1
    CHECK_EQ(procB.references.size(), static_cast<std::size_t>(3));

    for (const PageTableEntry& entry : procA.pageTable.entries()) CHECK(!entry.present);
    for (const PageTableEntry& entry : procB.pageTable.entries()) CHECK(!entry.present);
    CHECK_EQ(mmu.usedFrames(), 0);  // paginación bajo demanda: registrar no ocupa marcos
    CHECK_EQ(mmu.processCount(), static_cast<std::size_t>(2));
}

TEST_CASE("MMU: la secuencia de referencias tiene una página válida por cada tick de ráfaga") {
    MemoryManager mmu(2026);
    const int sizes[] = {1, 8, 16, 24, 32, 40, 64, 100, kMaxProcessSizeKb};
    int pid = 1;
    for (int sizeKb : sizes) {
        const long burst = 50 + pid;
        const ProcessMemory& process = mmu.registerProcess(pid, sizeKb, burst);
        CHECK_EQ(static_cast<long>(process.references.size()), burst);
        const int pages = pagesForSize(sizeKb);
        for (int page : process.references) {
            CHECK(page >= 0);
            CHECK(page < pages);  // nunca referencia una página que el proceso no tiene
        }
        ++pid;
    }
}

TEST_CASE("MMU: la secuencia es aleatoria y recorre todas las páginas del proceso") {
    MemoryManager mmu(99);
    const ProcessMemory& process = mmu.registerProcess(1, 32, 400);
    std::set<int> seen(process.references.begin(), process.references.end());
    CHECK_EQ(seen.size(), static_cast<std::size_t>(4));  // en 400 referencias aparecen las 4 páginas

    // Un proceso de una sola página solo puede referenciar la página 0.
    const ProcessMemory& single = mmu.registerProcess(2, 8, 20);
    for (int page : single.references) CHECK_EQ(page, 0);
}

TEST_CASE("MMU: con la misma semilla las secuencias se repiten; con otra, cambian") {
    MemoryManager first(1234);
    MemoryManager second(1234);
    MemoryManager other(4321);
    const std::vector<int> a = first.registerProcess(1, 40, 60).references;
    const std::vector<int> b = second.registerProcess(1, 40, 60).references;
    const std::vector<int> c = other.registerProcess(1, 40, 60).references;
    CHECK(a == b);
    CHECK(a != c);

    // seed() reinicia el generador: el siguiente proceso repite la primera secuencia.
    first.seed(1234);
    CHECK(first.registerProcess(2, 40, 60).references == a);
}

TEST_CASE("MMU: el vínculo con el proceso es el PID (diccionario PID -> entrada)") {
    MemoryManager mmu(5);
    mmu.registerProcess(3, 24, 4);
    mmu.registerProcess(9, 8, 2);
    CHECK(mmu.find(3) != nullptr);
    CHECK(mmu.find(9) != nullptr);
    CHECK(mmu.find(1) == nullptr);  // PID sin registrar
    CHECK_EQ(mmu.find(3)->sizeKb, 24);
    CHECK_EQ(mmu.find(9)->pageTable.pageCount(), 1);
}

TEST_CASE("MMU: una secuencia dada se guarda tal cual (ejemplo del enunciado)") {
    MemoryManager mmu(1);
    const ProcessMemory& process = mmu.registerProcess(1, 32, std::vector<int>{0, 1, 2, 0, 3});
    CHECK(process.references == (std::vector<int>{0, 1, 2, 0, 3}));
    CHECK_EQ(process.pageTable.pageCount(), 4);
}

TEST_CASE("MMU: rechaza registros inválidos sin alterar su estado") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 32, 5);
    CHECK(rejects([&] { mmu.registerProcess(1, 16, 3); }));                      // PID repetido
    CHECK(rejects([&] { mmu.registerProcess(0, 16, 3); }));                      // PID 0 = marco libre
    CHECK(rejects([&] { mmu.registerProcess(-4, 16, 3); }));
    CHECK(rejects([&] { mmu.registerProcess(2, 0, 3); }));                       // tamaño 0
    CHECK(rejects([&] { mmu.registerProcess(2, -8, 3); }));
    CHECK(rejects([&] { mmu.registerProcess(2, kMaxProcessSizeKb + 1, 3); }));   // demasiado grande
    CHECK(rejects([&] { mmu.registerProcess(2, 16, 0L); }));                     // ráfaga 0
    CHECK(rejects([&] { mmu.registerProcess(2, 16, kMaxBurstTicks + 1); }));     // ráfaga gigantesca
    CHECK(rejects([&] { mmu.registerProcess(2, 16, std::vector<int>{}); }));     // secuencia vacía
    CHECK(rejects([&] { mmu.registerProcess(2, 16, std::vector<int>{0, 2}); })); // la página 2 no existe
    CHECK(rejects([&] { mmu.registerProcess(2, 16, std::vector<int>{-1}); }));
    CHECK_EQ(mmu.processCount(), static_cast<std::size_t>(1));
    CHECK_EQ(mmu.find(1)->sizeKb, 32);  // el registro válido sigue intacto
    CHECK(mmu.find(2) == nullptr);
}

TEST_CASE("MMU: acepta los valores límite de tamaño y de ráfaga") {
    MemoryManager mmu(1);
    const ProcessMemory& big = mmu.registerProcess(1, kMaxProcessSizeKb, kMaxBurstTicks);
    CHECK_EQ(big.pageTable.pageCount(), 128);
    CHECK_EQ(static_cast<long>(big.references.size()), kMaxBurstTicks);
    const ProcessMemory& tiny = mmu.registerProcess(2, 1, 1L);
    CHECK_EQ(tiny.pageTable.pageCount(), 1);
    CHECK_EQ(tiny.references.size(), static_cast<std::size_t>(1));
}

TEST_CASE("MMU: cambiar la política y vaciar la memoria") {
    MemoryManager mmu(1);
    mmu.setPolicy(ReplacementKind::LRU);
    CHECK(mmu.policy() == ReplacementKind::LRU);
    mmu.registerProcess(1, 16, 3);
    CHECK_EQ(mmu.release(1), 0);   // todavía no cargó ninguna página
    CHECK_EQ(mmu.release(42), 0);  // liberar un PID desconocido no hace nada
    mmu.clear();
    CHECK_EQ(mmu.processCount(), static_cast<std::size_t>(0));
    CHECK(mmu.find(1) == nullptr);
    CHECK(mmu.policy() == ReplacementKind::LRU);  // la política es configuración, no se borra
}
