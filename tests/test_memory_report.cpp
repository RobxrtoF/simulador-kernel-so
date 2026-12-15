/**
 * @file test_memory_report.cpp
 * @brief Formato de `mem`, `pagetable` y `pagefaults`: las salidas de ejemplo del enunciado, carácter por carácter.
 *
 * El enunciado de la Fase II (sección 6) muestra la salida de los tres comandos
 * para un proceso P1 de 32 KB con la secuencia [0, 1, 2, 0, 3]. Estas pruebas
 * reproducen ese mismo caso con la MMU real y comparan el texto completo.
 */
#include <string>
#include <vector>

#include "memory_manager.hpp"
#include "memory_report.hpp"
#include "test_framework.hpp"

using namespace sim;

namespace {

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

/// PCB de P1 (ráfaga 5) después de ejecutar `executed` ticks.
PCB pcbAfter(int pid, const std::string& name, long burst, long executed) {
    PCB pcb(pid, name, burst, kDefaultPriority, 0);
    pcb.burstRemaining = burst - executed;
    pcb.state = executed == burst ? ProcessState::Terminated : ProcessState::Running;
    return pcb;
}

/// La MMU del ejemplo del enunciado: P1 (PID 1, 32 KB) tras resolver sus primeras `ticks` referencias.
MemoryManager statementExample(ReplacementKind kind, long ticks) {
    MemoryManager mmu(1);
    mmu.setPolicy(kind);
    mmu.registerProcess(1, 32, std::vector<int>{0, 1, 2, 0, 3});
    for (long tick = 1; tick <= ticks; ++tick) mmu.access(1, tick - 1, tick);
    return mmu;
}

MemorySnapshot snapshotOf(const MemoryManager& mmu, const std::map<int, std::string>& names) {
    MemorySnapshot snap;
    snap.replacement = mmu.policy();
    snap.frames = mmu.frames();
    snap.stats = mmu.stats();
    snap.events.assign(mmu.events().begin(), mmu.events().end());
    snap.names = names;
    return snap;
}

}  // namespace

TEST_CASE("mem: reproduce la salida de ejemplo del enunciado") {
    FrameTable frames{};
    frames[0] = Frame{1, 0};
    frames[1] = Frame{1, 1};
    frames[2] = Frame{1, 2};
    frames[3] = Frame{2, 0};
    frames[4] = Frame{2, 1};
    CHECK_EQ(renderMemoryMap(frames, ReplacementKind::FIFO),
             "==================================================\n"
             "       MAPA DE MEMORIA PRINCIPAL (64 KB / 8 Marcos de 8 KB)\n"
             "       Política de Reemplazo: FIFO | Conjunto Residente: 3 marcos\n"
             "==================================================\n"
             "Marco 00 : [PID 1 - Pág 0]    Marco 04 : [PID 2 - Pág 1]\n"
             "Marco 01 : [PID 1 - Pág 1]    Marco 05 : [FREE]\n"
             "Marco 02 : [PID 1 - Pág 2]    Marco 06 : [FREE]\n"
             "Marco 03 : [PID 2 - Pág 0]    Marco 07 : [FREE]\n"
             "==================================================\n"
             "Marcos Ocupados: 5 / 8 (62.50%)\n");
}

TEST_CASE("mem: RAM vacía, RAM llena y columnas alineadas aunque las celdas midan distinto") {
    const FrameTable empty{};
    CHECK_EQ(renderMemoryMap(empty, ReplacementKind::LRU),
             "==================================================\n"
             "       MAPA DE MEMORIA PRINCIPAL (64 KB / 8 Marcos de 8 KB)\n"
             "       Política de Reemplazo: LRU | Conjunto Residente: 3 marcos\n"
             "==================================================\n"
             "Marco 00 : [FREE]    Marco 04 : [FREE]\n"
             "Marco 01 : [FREE]    Marco 05 : [FREE]\n"
             "Marco 02 : [FREE]    Marco 06 : [FREE]\n"
             "Marco 03 : [FREE]    Marco 07 : [FREE]\n"
             "==================================================\n"
             "Marcos Ocupados: 0 / 8 (0.00%)\n");

    FrameTable full{};
    for (int i = 0; i < kFrameCount; ++i) full[static_cast<std::size_t>(i)] = Frame{i / 3 + 1, i % 3};
    CHECK(contains(renderMemoryMap(full, ReplacementKind::FIFO), "Marcos Ocupados: 8 / 8 (100.00%)\n"));

    // PID de dos cifras y página de tres: la columna derecha sigue empezando en el mismo lugar.
    FrameTable mixed{};
    mixed[1] = Frame{12, 127};
    mixed[6] = Frame{3, 4};
    const std::string map = renderMemoryMap(mixed, ReplacementKind::FIFO);
    const std::string gap(16, ' ');  // 12 de diferencia entre las celdas + los 4 de separación
    CHECK(contains(map, "Marco 00 : [FREE]" + gap + "Marco 04 : [FREE]\n"));
    CHECK(contains(map, "Marco 01 : [PID 12 - Pág 127]    Marco 05 : [FREE]\n"));
    CHECK(contains(map, "Marco 02 : [FREE]" + gap + "Marco 06 : [PID 3 - Pág 4]\n"));
    CHECK(contains(map, "Marcos Ocupados: 2 / 8 (25.00%)\n"));
    CHECK_EQ(frameUsageText(mixed), "2 / 8 (25.00%)");
}

TEST_CASE("pagetable: reproduce la salida de ejemplo del enunciado (FIFO)") {
    // Tras el tick 4 de [0, 1, 2, 0, 3]: páginas 0, 1 y 2 en los marcos 0, 1 y 2; la 3 sin cargar.
    const MemoryManager mmu = statementExample(ReplacementKind::FIFO, 4);
    const ProcessMemoryView view{pcbAfter(1, "P1", 5, 4), *mmu.find(1), mmu.policy()};
    CHECK_EQ(renderPageTable(view),
             "==================================================\n"
             "     TABLA DE PÁGINAS - Proceso: P1 (PID: 1)\n"
             "     Tamaño: 32 KB | Total Páginas: 4 | Marcos: 3/3\n"
             "     Secuencia Generada (5 ticks): [0, 1, 2, 0, 3]\n"
             "==================================================\n"
             "Pág. Lógica | Marco Físico | Bit Presencia (P) | Info (Carga/Uso)\n"
             "-----------------------------------------------------------------\n"
             "     0      |      0       |         1         | Tick carga: 1\n"
             "     1      |      1       |         1         | Tick carga: 2\n"
             "     2      |      2       |         1         | Tick carga: 3\n"
             "     3      |      -       |         0         | No cargada\n"
             "==================================================\n"
             "Referencias resueltas: 4 de 5 | Hits: 1 | Faults: 3 | Próxima: Pág 3\n");
}

TEST_CASE("pagetable: antes de start todas las páginas tienen el bit de presencia en 0") {
    const MemoryManager mmu = statementExample(ReplacementKind::FIFO, 0);
    const ProcessMemoryView view{pcbAfter(1, "Proc_A", 5, 0), *mmu.find(1), mmu.policy()};
    const std::string table = renderPageTable(view);
    CHECK(contains(table, "     TABLA DE PÁGINAS - Proceso: Proc_A (PID: 1)\n"));
    CHECK(contains(table, "     Tamaño: 32 KB | Total Páginas: 4 | Marcos: 0/3\n"));
    for (int page = 0; page < 4; ++page) {
        CHECK(contains(table,
                       "     " + std::to_string(page) + "      |      -       |         0         | No cargada\n"));
    }
    CHECK(!contains(table, "|         1         |"));
    CHECK(contains(table, "Referencias resueltas: 0 de 5 | Hits: 0 | Faults: 0 | Próxima: Pág 0\n"));
}

TEST_CASE("pagetable: con LRU la columna Info muestra el último uso, que es lo que decide la víctima") {
    const MemoryManager mmu = statementExample(ReplacementKind::LRU, 4);
    const ProcessMemoryView view{pcbAfter(1, "P1", 5, 4), *mmu.find(1), mmu.policy()};
    const std::string table = renderPageTable(view);
    // La página 0 se volvió a usar en el tick 4; la 1 es la de uso más antiguo.
    CHECK(contains(table, "     0      |      0       |         1         | Último uso: 4 (carga: 1)\n"));
    CHECK(contains(table, "     1      |      1       |         1         | Último uso: 2 (carga: 2)\n"));
    CHECK(contains(table, "     2      |      2       |         1         | Último uso: 3 (carga: 3)\n"));
    CHECK(contains(table, "     3      |      -       |         0         | No cargada\n"));
}

TEST_CASE("pagetable: tras el reemplazo la página nueva hereda el marco de la víctima") {
    // Tick 5 con FIFO: sale la página 0 (marco 0) y entra la 3 en ese mismo marco.
    const MemoryManager mmu = statementExample(ReplacementKind::FIFO, 5);
    const ProcessMemoryView view{pcbAfter(1, "P1", 5, 5), *mmu.find(1), mmu.policy()};
    const std::string table = renderPageTable(view);
    CHECK(contains(table, "     0      |      -       |         0         | No cargada\n"));
    CHECK(contains(table, "     3      |      0       |         1         | Tick carga: 5\n"));
    CHECK(contains(table, "| Marcos: 3/3\n"));
    // Las cinco referencias ya se resolvieron: no hay «próxima».
    CHECK(contains(table,
                   "Referencias resueltas: 5 de 5 | Hits: 1 | Faults: 4 | Proceso TERMINATED: marcos liberados\n"));
}

TEST_CASE("pagetable: una secuencia muy larga se resume y una tabla grande conserva la alineación") {
    MemoryManager mmu(5);
    mmu.registerProcess(7, 1024, 500L);  // 128 páginas, 500 referencias
    const ProcessMemoryView view{pcbAfter(7, "Enorme", 500, 0), *mmu.find(7), mmu.policy()};
    const std::string table = renderPageTable(view);
    CHECK(contains(table, "     Tamaño: 1024 KB | Total Páginas: 128 | Marcos: 0/3\n"));
    CHECK(contains(table, "     Secuencia Generada (500 ticks): ["));
    CHECK(contains(table, ", ... (+440 más)]\n"));  // se escriben las 60 primeras
    CHECK(contains(table, "     9      |      -       |         0         | No cargada\n"));
    CHECK(contains(table, "     10     |      -       |         0         | No cargada\n"));
    CHECK(contains(table, "    127     |      -       |         0         | No cargada\n"));

    // Exactamente 60 referencias: se escriben todas, sin resumen.
    MemoryManager exact(5);
    exact.registerProcess(1, 16, 60L);
    const ProcessMemoryView exactView{pcbAfter(1, "P", 60, 0), *exact.find(1), exact.policy()};
    CHECK(!contains(renderPageTable(exactView), "más)"));
}

TEST_CASE("pagefaults: reproduce la salida de ejemplo del enunciado (FIFO)") {
    const MemoryManager mmu = statementExample(ReplacementKind::FIFO, 5);
    CHECK_EQ(renderPageFaults(snapshotOf(mmu, {{1, "P1"}})),
             "HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:\n"
             "[Tick 1] PID 1 (P1) -> Ref Pág 0 : PAGE FAULT -> Asignado Marco 0\n"
             "[Tick 2] PID 1 (P1) -> Ref Pág 1 : PAGE FAULT -> Asignado Marco 1\n"
             "[Tick 3] PID 1 (P1) -> Ref Pág 2 : PAGE FAULT -> Asignado Marco 2\n"
             "[Tick 4] PID 1 (P1) -> Ref Pág 0 : PAGE HIT   -> En Marco 0\n"
             "[Tick 5] PID 1 (P1) -> Ref Pág 3 : PAGE FAULT (Cuota llena) -> REEMPLAZO FIFO: Sale Pág 0 (Marco 0), "
             "Entra Pág 3\n"
             "\n"
             "RESUMEN DE MEMORIA:\n"
             "- Total Referencias : 5\n"
             "- Page Hits         : 1 (20.0%)\n"
             "- Page Faults       : 4 (80.0%)\n"
             "- Total Reemplazos  : 1\n");
}

TEST_CASE("pagefaults: la misma secuencia con LRU expulsa la página 1, la de uso más antiguo") {
    const MemoryManager mmu = statementExample(ReplacementKind::LRU, 5);
    const std::string log = renderPageFaults(snapshotOf(mmu, {{1, "P1"}}));
    // La página 0 se cargó primero pero se volvió a usar en el tick 4: LRU la conserva.
    CHECK(contains(log, "[Tick 5] PID 1 (P1) -> Ref Pág 3 : PAGE FAULT (Cuota llena) -> REEMPLAZO LRU: Sale Pág 1 "
                        "(Marco 1), Entra Pág 3\n"));
    CHECK(contains(log, "- Total Reemplazos  : 1\n"));
}

TEST_CASE("pagefaults: sin referencias todavía muestra el resumen en cero") {
    const MemoryManager mmu = statementExample(ReplacementKind::FIFO, 0);
    CHECK_EQ(renderPageFaults(snapshotOf(mmu, {{1, "P1"}})),
             "HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:\n"
             "(sin referencias todavía: ningún proceso ha usado la CPU)\n"
             "\n"
             "RESUMEN DE MEMORIA:\n"
             "- Total Referencias : 0\n"
             "- Page Hits         : 0 (0.0%)\n"
             "- Page Faults       : 0 (0.0%)\n"
             "- Total Reemplazos  : 0\n");
}

TEST_CASE("pagefaults: con la RAM llena distingue el reemplazo local del global") {
    // Tres procesos llenan los 8 marcos: PID 1 y PID 2 con 3 páginas, PID 3 con 2.
    MemoryManager mmu(1);
    mmu.registerProcess(1, 32, std::vector<int>{0, 1, 2});
    mmu.registerProcess(2, 32, std::vector<int>{0, 1, 2});
    mmu.registerProcess(3, 32, std::vector<int>{0, 1, 2});
    mmu.registerProcess(4, 16, std::vector<int>{1});
    long tick = 0;
    for (int pid = 1; pid <= 2; ++pid) {
        for (long index = 0; index < 3; ++index) mmu.access(pid, index, ++tick);
    }
    mmu.access(3, 0, ++tick);
    mmu.access(3, 1, ++tick);
    CHECK_EQ(mmu.usedFrames(), kFrameCount);

    // PID 3 tiene 2 marcos (cuota libre) pero no queda ninguno FREE: cede una página propia.
    const MemoryEvent local = mmu.access(3, 2, ++tick);
    CHECK_EQ(renderMemoryEvent(local, "P3"),
             "[Tick 9] PID 3 (P3) -> Ref Pág 2 : PAGE FAULT (RAM llena) -> REEMPLAZO FIFO: Sale Pág 0 (Marco 6), "
             "Entra Pág 2");

    // PID 4 no tiene ninguna página en RAM: el algoritmo mira todos los marcos y la víctima es de otro.
    const MemoryEvent global = mmu.access(4, 0, ++tick);
    CHECK_EQ(renderMemoryEvent(global, "P4"),
             "[Tick 10] PID 4 (P4) -> Ref Pág 1 : PAGE FAULT (RAM llena) -> REEMPLAZO GLOBAL FIFO: "
             "Sale Pág 0 del PID 1 (Marco 0), Entra Pág 1");
}

TEST_CASE("pagefaults: avisa cuántas referencias antiguas se omiten y usa ? si falta el nombre") {
    const MemoryManager mmu = statementExample(ReplacementKind::FIFO, 5);
    MemorySnapshot snap = snapshotOf(mmu, {});
    snap.events.erase(snap.events.begin(), snap.events.begin() + 3);  // solo llegan las 2 últimas
    snap.omittedEvents = 3;
    const std::string log = renderPageFaults(snap);
    CHECK(contains(log, "(se omiten las 3 referencias más antiguas; el resumen las cuenta todas)\n"));
    CHECK(!contains(log, "[Tick 3]"));
    CHECK(contains(log, "[Tick 4] PID 1 (?) -> Ref Pág 0 : PAGE HIT   -> En Marco 0\n"));
    CHECK(contains(log, "- Total Referencias : 5\n"));
}

TEST_CASE("pagefaults: los porcentajes del resumen llevan un decimal y suman 100") {
    MemoryManager mmu(1);
    mmu.registerProcess(1, 8, std::vector<int>{0, 0, 0});  // 1 fallo y 2 aciertos
    for (long tick = 1; tick <= 3; ++tick) mmu.access(1, tick - 1, tick);
    const std::string log = renderPageFaults(snapshotOf(mmu, {{1, "Uno"}}));
    CHECK(contains(log, "- Page Hits         : 2 (66.7%)\n"));
    CHECK(contains(log, "- Page Faults       : 1 (33.3%)\n"));
    CHECK(contains(log, "- Total Reemplazos  : 0\n"));
}
