/**
 * @file test_cli_memoria.cpp
 * @brief Comandos de memoria de la shell: set_repl, mem, pagetable y pagefaults, con el motor real.
 *
 * Las secuencias de referencias son aleatorias. Los escenarios del enunciado
 * se verifican leyendo la secuencia que se generó y calculando, con un oráculo
 * independiente de la MMU, las líneas exactas que `pagefaults` debe imprimir.
 */
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <list>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "cli.hpp"
#include "engine.hpp"
#include "kernel.hpp"
#include "test_framework.hpp"

using namespace sim;

namespace {

/// Shell de prueba: ejecuta una línea y devuelve exactamente lo que imprimió.
struct TestShell {
    Kernel kernel;
    std::ostringstream out;
    Cli cli{kernel, out};

    std::string run(const std::string& line) {
        out.str("");
        out.clear();
        cli.execute(line);
        return out.str();
    }
};

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::size_t countOf(const std::string& text, const std::string& part) {
    std::size_t count = 0;
    for (std::size_t pos = text.find(part); pos != std::string::npos; pos = text.find(part, pos + 1)) ++count;
    return count;
}

/// Ejecuta el motor en un hilo real hasta que todos los procesos terminen.
void runEngineToCompletion(Kernel& kernel) {
    kernel.setSpeed(1);
    pthread_t engine;
    pthread_create(&engine, nullptr, engineThreadMain, &kernel);
    kernel.start();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        const SystemSnapshot snap = kernel.snapshot();
        bool done = !snap.processes.empty();
        for (const PCB& pcb : snap.processes) done = done && pcb.isFinished();
        if (done) break;
        usleep(1000);
    }
    kernel.requestShutdown();
    pthread_join(engine, nullptr);
}

/**
 * @brief Calcula el texto que debe imprimir `pagefaults` a partir del Gantt y de las secuencias.
 *
 * Oráculo independiente de la MMU: mantiene por proceso una lista de páginas
 * residentes de la más vieja a la más nueva (con LRU, un acierto la mueve al
 * final) y su propio mapa de marcos. Vale mientras la RAM no se llene.
 */
std::string expectedPageFaults(const Kernel& kernel, ReplacementKind kind) {
    const SystemSnapshot snap = kernel.snapshot();
    std::map<int, std::vector<int>> references;
    std::map<int, std::string> names;
    for (const PCB& pcb : snap.processes) {
        references[pcb.pid] = kernel.processMemory(pcb.pid)->memory.references;
        names[pcb.pid] = pcb.name;
    }

    struct Resident { int page; int frame; };
    std::map<int, std::list<Resident>> resident;
    std::map<int, std::size_t> progress;
    std::vector<int> frameOwner(kFrameCount, 0);
    long hits = 0, faults = 0, replacements = 0;
    std::ostringstream out;
    out << "HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:\n";

    for (const GanttSegment& segment : snap.gantt) {
        if (segment.pid == kNoPid) continue;  // CPU ociosa
        for (long t = segment.start; t < segment.end; ++t) {
            const int pid = segment.pid;
            const int page = references[pid][progress[pid]++];
            std::list<Resident>& pages = resident[pid];
            out << "[Tick " << (t + 1) << "] PID " << pid << " (" << names[pid] << ") -> Ref Pág " << page << " : ";
            const auto found =
                std::find_if(pages.begin(), pages.end(), [page](const Resident& r) { return r.page == page; });
            if (found != pages.end()) {
                ++hits;
                out << "PAGE HIT   -> En Marco " << found->frame << '\n';
                if (kind == ReplacementKind::LRU) pages.splice(pages.end(), pages, found);
            } else if (static_cast<int>(pages.size()) < kResidentSetLimit) {
                ++faults;
                int frame = 0;
                while (frameOwner[static_cast<std::size_t>(frame)] != 0) ++frame;  // primer marco FREE
                frameOwner[static_cast<std::size_t>(frame)] = pid;
                pages.push_back({page, frame});
                out << "PAGE FAULT -> Asignado Marco " << frame << '\n';
            } else {
                ++faults;
                ++replacements;
                const Resident victim = pages.front();
                pages.pop_front();
                pages.push_back({page, victim.frame});
                out << "PAGE FAULT (Cuota llena) -> REEMPLAZO " << replacementName(kind) << ": Sale Pág " << victim.page
                    << " (Marco " << victim.frame << "), Entra Pág " << page << '\n';
            }
            if (progress[pid] == references[pid].size()) {  // terminó: libera sus marcos
                for (const Resident& r : pages) frameOwner[static_cast<std::size_t>(r.frame)] = 0;
                pages.clear();
            }
        }
    }

    const long total = hits + faults;
    char hitRate[16], faultRate[16];
    std::snprintf(hitRate, sizeof hitRate, "%.1f", total > 0 ? 100.0 * hits / total : 0.0);
    std::snprintf(faultRate, sizeof faultRate, "%.1f", total > 0 ? 100.0 * faults / total : 0.0);
    out << "\nRESUMEN DE MEMORIA:\n"
        << "- Total Referencias : " << total << '\n'
        << "- Page Hits         : " << hits << " (" << hitRate << "%)\n"
        << "- Page Faults       : " << faults << " (" << faultRate << "%)\n"
        << "- Total Reemplazos  : " << replacements << '\n';
    return out.str();
}

const char* const kEmptyMap =
    "==================================================\n"
    "       MAPA DE MEMORIA PRINCIPAL (64 KB / 8 Marcos de 8 KB)\n"
    "       Política de Reemplazo: FIFO | Conjunto Residente: 3 marcos\n"
    "==================================================\n"
    "Marco 00 : [FREE]    Marco 04 : [FREE]\n"
    "Marco 01 : [FREE]    Marco 05 : [FREE]\n"
    "Marco 02 : [FREE]    Marco 06 : [FREE]\n"
    "Marco 03 : [FREE]    Marco 07 : [FREE]\n"
    "==================================================\n"
    "Marcos Ocupados: 0 / 8 (0.00%)\n";

}  // namespace

TEST_CASE("CLI set_repl: FIFO por defecto, cambio a LRU y validación del algoritmo") {
    TestShell shell;
    CHECK(shell.kernel.snapshot().replacement == ReplacementKind::FIFO);  // por defecto al iniciar
    CHECK_EQ(shell.run("set_repl LRU"),
             "[OK]: Política de reemplazo de páginas: LRU (sale la página con el uso más antiguo).\n");
    CHECK(shell.kernel.snapshot().replacement == ReplacementKind::LRU);
    CHECK_EQ(shell.run("set_repl FIFO"),
             "[OK]: Política de reemplazo de páginas: FIFO (sale la página cargada hace más tiempo).\n");
    CHECK(shell.kernel.snapshot().replacement == ReplacementKind::FIFO);

    // Debe ser exactamente FIFO o LRU.
    CHECK_EQ(shell.run("set_repl OPT"),
             "[ERROR DE PARAMETRO]: Algoritmo de reemplazo no reconocido. Algoritmos válidos: FIFO, LRU.\n");
    CHECK_EQ(shell.run("set_repl lru"),
             "[ERROR DE PARAMETRO]: Algoritmo de reemplazo no reconocido. Algoritmos válidos: FIFO, LRU.\n"
             "Sugerencia: el nombre distingue mayúsculas; escriba 'LRU'.\n");
    CHECK_EQ(shell.run("set_repl SRTF"),
             "[ERROR DE PARAMETRO]: Algoritmo de reemplazo no reconocido. Algoritmos válidos: FIFO, LRU.\n"
             "Sugerencia: SRTF es una política de planificación; use 'set_sched SRTF'.\n");
    CHECK(contains(shell.run("set_repl 3"), "[ERROR DE PARAMETRO]: Algoritmo de reemplazo no reconocido."));
    CHECK_EQ(shell.run("set_repl"),
             "[ERROR DE SINTAXIS]: Parámetros insuficientes.\nUso correcto: set_repl <FIFO|LRU>\n");
    CHECK_EQ(shell.run("set_repl LRU 2"),
             "[ERROR DE SINTAXIS]: Demasiados parámetros.\nUso correcto: set_repl <FIFO|LRU>\n");
    CHECK(shell.kernel.snapshot().replacement == ReplacementKind::FIFO);  // los intentos inválidos no cambian nada
}

TEST_CASE("CLI set_sched: si se escribe un algoritmo de reemplazo, sugiere set_repl") {
    TestShell shell;
    CHECK_EQ(shell.run("set_sched LRU"),
             "[ERROR DE PARAMETRO]: Algoritmo no reconocido. Algoritmos válidos: RR, SRTF.\n"
             "Sugerencia: LRU es un algoritmo de reemplazo de páginas; use 'set_repl LRU'.\n");
    CHECK(contains(shell.run("set_sched fifo"), "use 'set_repl FIFO'."));
}

TEST_CASE("CLI mem: al iniciar los 8 marcos están FREE; no acepta parámetros") {
    TestShell shell;
    CHECK_EQ(shell.run("mem"), kEmptyMap);
    shell.run("create P1 5 32");
    CHECK_EQ(shell.run("mem"), kEmptyMap);  // crear un proceso no ocupa marcos: paginación bajo demanda
    shell.run("set_repl LRU");
    CHECK(contains(shell.run("mem"), "       Política de Reemplazo: LRU | Conjunto Residente: 3 marcos\n"));
    CHECK_EQ(shell.run("mem 3"), "[ERROR DE SINTAXIS]: El comando 'mem' no recibe parámetros.\nUso correcto: mem\n");
}

TEST_CASE("CLI pagetable: valida el PID y muestra la tabla recién creada con P = 0") {
    TestShell shell;
    CHECK_EQ(shell.run("pagetable"),
             "[ERROR DE SINTAXIS]: Parámetros insuficientes.\nUso correcto: pagetable <PID>\n");
    CHECK_EQ(shell.run("pagetable 1 2"),
             "[ERROR DE SINTAXIS]: Demasiados parámetros.\nUso correcto: pagetable <PID>\n");
    CHECK_EQ(shell.run("pagetable abc"), "[ERROR DE TIPO]: El PID debe ser un número entero positivo.\n");
    CHECK_EQ(shell.run("pagetable 1.5"), "[ERROR DE TIPO]: El PID debe ser un número entero positivo.\n");
    CHECK_EQ(shell.run("pagetable 0"), "[ERROR DE PARAMETRO]: El PID debe ser un número entero positivo.\n");
    CHECK_EQ(shell.run("pagetable -1"), "[ERROR DE PARAMETRO]: El PID debe ser un número entero positivo.\n");
    CHECK_EQ(shell.run("pagetable 99999999999"), "[ERROR DE PARAMETRO]: El PID debe ser un número entero positivo.\n");
    CHECK_EQ(shell.run("pagetable 1"), "[ERROR DE PARAMETRO]: No existe un proceso con PID 1.\n");

    shell.run("create Proc_A 5 32 1");
    shell.run("create Proc_B 3 16 2");
    const std::string tableA = shell.run("pagetable 1");
    CHECK(contains(tableA, "     TABLA DE PÁGINAS - Proceso: Proc_A (PID: 1)\n"));
    CHECK(contains(tableA, "     Tamaño: 32 KB | Total Páginas: 4 | Marcos: 0/3\n"));
    CHECK(contains(tableA, "     Secuencia Generada (5 ticks): ["));
    CHECK_EQ(countOf(tableA, "|      -       |         0         | No cargada\n"), static_cast<std::size_t>(4));
    const std::string tableB = shell.run("pagetable 2");
    CHECK(contains(tableB, "     TABLA DE PÁGINAS - Proceso: Proc_B (PID: 2)\n"));
    CHECK(contains(tableB, "     Tamaño: 16 KB | Total Páginas: 2 | Marcos: 0/3\n"));
    CHECK(contains(tableB, "     Secuencia Generada (3 ticks): ["));
    CHECK_EQ(countOf(tableB, "|      -       |         0         | No cargada\n"), static_cast<std::size_t>(2));
    CHECK_EQ(shell.run("pagetable 3"), "[ERROR DE PARAMETRO]: No existe un proceso con PID 3.\n");

    // La secuencia impresa es la que la MMU generó para ese PID.
    const std::vector<int> refs = shell.kernel.processMemory(1)->memory.references;
    std::string sequence = "[";
    for (std::size_t i = 0; i < refs.size(); ++i) sequence += (i > 0 ? ", " : "") + std::to_string(refs[i]);
    CHECK(contains(tableA, "(5 ticks): " + sequence + "]\n"));
}

TEST_CASE("CLI pagefaults: sin ejecución muestra el historial vacío; no acepta parámetros") {
    TestShell shell;
    shell.run("create P1 5 32");
    const std::string log = shell.run("pagefaults");
    CHECK(contains(log, "HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:\n"));
    CHECK(contains(log, "- Total Referencias : 0\n"));
    CHECK(contains(log, "- Page Hits         : 0 (0.0%)\n"));
    CHECK_EQ(shell.run("pagefaults todo"),
             "[ERROR DE SINTAXIS]: El comando 'pagefaults' no recibe parámetros.\nUso correcto: pagefaults\n");
}

TEST_CASE("CLI + Hilo Motor: Escenario 1 de la Fase II completo (RR q=2, FIFO por defecto)") {
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        TestShell shell;
        shell.kernel.seedReferences(seed);
        shell.run("set_sched RR 2");
        shell.run("create Proc_A 5 32 1");
        shell.run("create Proc_B 3 16 2");
        runEngineToCompletion(shell.kernel);

        CHECK_EQ(shell.run("gantt"),
                 "DIAGRAMA DE GANTT (0 - 8 ticks):\n"
                 "[0-2s: Proc_A] -> [2-4s: Proc_B] -> [4-6s: Proc_A] -> [6-7s: Proc_B] -> [7-8s: Proc_A]\n");
        // Al concluir ambos procesos, los 8 marcos vuelven a FREE.
        CHECK_EQ(shell.run("mem"), kEmptyMap);
        // La traza completa coincide, línea por línea, con la que calcula el oráculo.
        const std::string log = shell.run("pagefaults");
        CHECK_EQ(log, expectedPageFaults(shell.kernel, ReplacementKind::FIFO));
        CHECK(contains(log, "- Total Referencias : 8\n"));
        CHECK(contains(log, "[Tick 1] PID 1 (Proc_A) -> Ref Pág "));
        CHECK(contains(log, "[Tick 3] PID 2 (Proc_B) -> Ref Pág "));
        CHECK(contains(log, "[Tick 8] PID 1 (Proc_A) -> Ref Pág "));

        const std::string table = shell.run("pagetable 1");
        CHECK(contains(table, "| Marcos: 0/3\n"));
        CHECK(contains(table, "Referencias resueltas: 5 de 5 | "));
        CHECK(contains(table, "Proceso TERMINATED: marcos liberados\n"));
    }
}

TEST_CASE("CLI + Hilo Motor: Escenario 2 de la Fase II completo (prueba_mem.txt, SRTF y LRU)") {
    std::size_t replacements = 0;
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        TestShell shell;
        shell.kernel.seedReferences(seed);
        CHECK(contains(shell.run("set_repl LRU"), "[OK]"));
        CHECK(contains(shell.run("set_sched SRTF"), "[OK]"));
        const std::string loaded = shell.run("load prueba_mem.txt");  // tal como lo escribe el enunciado
        CHECK(contains(loaded, "[OK]: 3 proceso(s) cargado(s) desde 'workloads/prueba_mem.txt'"));
        CHECK(contains(loaded, "Job_Alpha  ráfaga=6  prioridad=1  llegada=t0  tamaño=40 KB (5 páginas)  -> READY"));
        CHECK(contains(loaded, "Job_Gamma  ráfaga=5  prioridad=1  llegada=t2  tamaño=32 KB (4 páginas)  -> NEW"));
        CHECK(contains(shell.run("pagetable 1"), "     Tamaño: 40 KB | Total Páginas: 5 | Marcos: 0/3\n"));
        CHECK(contains(shell.run("pagetable 3"), "     Tamaño: 32 KB | Total Páginas: 4 | Marcos: 0/3\n"));
        runEngineToCompletion(shell.kernel);

        CHECK_EQ(shell.run("gantt"),
                 "DIAGRAMA DE GANTT (0 - 15 ticks):\n"
                 "[0-1s: Job_Alpha] -> [1-5s: Job_Beta] -> [5-10s: Job_Alpha] -> [10-15s: Job_Gamma]\n");
        const std::string log = shell.run("pagefaults");
        CHECK_EQ(log, expectedPageFaults(shell.kernel, ReplacementKind::LRU));
        CHECK(contains(log, "- Total Referencias : 15\n"));
        CHECK(!contains(log, "REEMPLAZO FIFO"));  // todos los reemplazos los decidió LRU
        replacements += countOf(log, "(Cuota llena) -> REEMPLAZO LRU: Sale Pág ");
        CHECK(contains(shell.run("mem"), "Marcos Ocupados: 0 / 8 (0.00%)\n"));
    }
    CHECK(replacements > 0);  // en alguna semilla Job_Alpha o Job_Gamma superó sus 3 marcos
}

TEST_CASE("CLI + Hilo Motor: pause a mitad del Escenario 1 muestra las páginas cargadas bajo demanda") {
    TestShell shell;
    shell.kernel.seedReferences(11);
    shell.run("set_sched RR 2");
    shell.run("create Proc_A 5 32 1");
    shell.run("create Proc_B 3 16 2");
    // Sin hilo: tres ticks exactos, como «pause en el Tick 3».
    for (int i = 0; i < 3; ++i) {
        shell.kernel.start();
        shell.kernel.runNextTick();
        shell.kernel.pause();
    }
    CHECK_EQ(shell.kernel.snapshot().clock, 3L);

    const ProcessMemory procA = shell.kernel.processMemory(1)->memory;
    const ProcessMemory procB = shell.kernel.processMemory(2)->memory;
    const int distinctA = procA.references[0] == procA.references[1] ? 1 : 2;
    const std::string map = shell.run("mem");
    CHECK(contains(map, "Marco 00 : [PID 1 - Pág " + std::to_string(procA.references[0]) + "]"));
    CHECK(contains(map, "[PID 2 - Pág " + std::to_string(procB.references[0]) + "]"));
    CHECK(contains(map, "Marcos Ocupados: " + std::to_string(distinctA + 1) + " / 8 ("));

    const std::string table = shell.run("pagetable 1");
    CHECK(contains(table, "| Marcos: " + std::to_string(distinctA) + "/3\n"));
    CHECK(contains(table, "|      0       |         1         | Tick carga: 1\n"));  // primera referencia: marco 0
    CHECK(contains(table, "Referencias resueltas: 2 de 5 | "));
    CHECK(contains(table, "Próxima: Pág " + std::to_string(procA.references[2]) + "\n"));

    const std::string ps = shell.run("ps");
    CHECK(contains(ps, "Memoria: " + std::to_string(distinctA + 1) + " / 8 marcos ocupados | Reemplazo: FIFO | "
                       "Fallos de página: " + std::to_string(shell.kernel.snapshot().memoryStats.faults) + "\n"));
    const std::string log = shell.run("pagefaults");
    CHECK_EQ(countOf(log, "[Tick "), static_cast<std::size_t>(3));
    CHECK(contains(log, "- Total Referencias : 3\n"));
}

TEST_CASE("CLI + Hilo Motor: set_repl en caliente cambia el algoritmo de los reemplazos siguientes") {
    TestShell shell;
    shell.kernel.seedReferences(5);
    shell.run("create Largo 60 64");  // 8 páginas: reemplazos casi en cada tick
    for (int i = 0; i < 30; ++i) {
        shell.kernel.start();
        shell.kernel.runNextTick();
        shell.kernel.pause();
    }
    const std::string before = shell.run("pagefaults");
    CHECK(contains(before, "REEMPLAZO FIFO"));
    CHECK(!contains(before, "REEMPLAZO LRU"));
    CHECK(contains(shell.run("pagetable 1"), "| Tick carga: "));

    CHECK(contains(shell.run("set_repl LRU"), "[OK]"));
    CHECK(contains(shell.run("pagetable 1"), "| Último uso: "));  // la columna Info sigue a la política activa
    runEngineToCompletion(shell.kernel);
    const std::string after = shell.run("pagefaults");
    CHECK(contains(after, "REEMPLAZO LRU"));
    // Los reemplazos anteriores al cambio siguen anotados como FIFO: el historial no se reescribe.
    CHECK_EQ(countOf(after, "REEMPLAZO FIFO"), countOf(before, "REEMPLAZO FIFO"));
    CHECK(contains(after, "- Total Referencias : 60\n"));
}

TEST_CASE("CLI: ps resume la memoria en una línea y help documenta los comandos nuevos") {
    TestShell shell;
    shell.run("create P1 5 32");
    CHECK(contains(shell.run("ps"), "Memoria: 0 / 8 marcos ocupados | Reemplazo: FIFO | Fallos de página: 0\n"));

    const std::string help = shell.run("help");
    CHECK(contains(help, "  set_repl <FIFO|LRU>"));
    CHECK(contains(help, "Ej.: set_repl LRU"));
    CHECK(contains(help, "  mem  "));
    CHECK(contains(help, "  pagetable <PID>"));
    CHECK(contains(help, "Ej.: pagetable 1"));
    CHECK(contains(help, "  pagefaults  "));
    CHECK(contains(help, "  create <nombre> <burst_time> <tam_kb> [prioridad]"));
    CHECK(contains(help, "cada proceso usa como máximo 3 marcos a la vez."));
}

TEST_CASE("CLI: los comandos de memoria distinguen mayúsculas y sugieren el nombre correcto") {
    TestShell shell;
    CHECK(contains(shell.run("MEM"), "¿Quiso decir 'mem'?"));
    CHECK(contains(shell.run("PageTable 1"), "¿Quiso decir 'pagetable'?"));
    CHECK(contains(shell.run("PAGEFAULTS"), "¿Quiso decir 'pagefaults'?"));
    CHECK(contains(shell.run("SET_REPL LRU"), "¿Quiso decir 'set_repl'?"));
    CHECK(shell.kernel.snapshot().replacement == ReplacementKind::FIFO);
}

TEST_CASE("Kernel: memorySnapshot limita el historial y processMemory devuelve copias por PID") {
    Kernel kernel;
    kernel.createProcess("P1", 6, 3, 40);
    kernel.createProcess("P2", 4, 3, 24);
    CHECK(!kernel.processMemory(3).has_value());
    CHECK(kernel.processMemory(2).has_value());
    CHECK_EQ(kernel.processMemory(2)->pcb.name, "P2");
    CHECK_EQ(kernel.processMemory(2)->memory.sizeKb, 24);
    CHECK_EQ(kernel.processMemory(2)->memory.pageTable.pageCount(), 3);
    runEngineToCompletion(kernel);

    const MemorySnapshot all = kernel.memorySnapshot();
    CHECK_EQ(all.events.size(), static_cast<std::size_t>(10));
    CHECK_EQ(all.omittedEvents, 0L);
    CHECK_EQ(all.stats.references, 10L);
    CHECK_EQ(all.names.at(1), "P1");
    CHECK_EQ(all.names.at(2), "P2");

    const MemorySnapshot last = kernel.memorySnapshot(4);
    CHECK_EQ(last.events.size(), static_cast<std::size_t>(4));
    CHECK_EQ(last.omittedEvents, 6L);
    CHECK_EQ(last.events.back().tick, 10L);   // las más recientes, en orden cronológico
    CHECK_EQ(last.events.front().tick, 7L);

    const MemorySnapshot none = kernel.memorySnapshot(0);
    CHECK(none.events.empty());
    CHECK_EQ(none.stats.references, 10L);
}
