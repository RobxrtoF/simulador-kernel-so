/**
 * @file test_cli.cpp
 * @brief Pruebas de la shell: validación estricta, mensajes de error y formato de salida.
 */
#include <pthread.h>
#include <unistd.h>

#include <chrono>
#include <sstream>
#include <string>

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

/// Ejecuta el motor en un hilo real hasta que todos los procesos terminen.
void runEngineToCompletion(Kernel& kernel) {
    kernel.setSpeed(1);
    pthread_t engine;
    pthread_create(&engine, nullptr, engineThreadMain, &kernel);
    kernel.start();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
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

}  // namespace

TEST_CASE("CLI: mensajes de error exactos del enunciado") {
    TestShell shell;
    CHECK_EQ(shell.run("create Proceso_A"),
             "[ERROR DE SINTAXIS]: Parámetros insuficientes.\n"
             "Uso correcto: create <nombre> <burst_time> <tam_kb> [prioridad]\n");
    CHECK_EQ(shell.run("pcb abc"), "[ERROR DE TIPO]: El PID debe ser un número entero positivo.\n");
    // La primera línea es la del enunciado de la Fase I. Desde la Fase II, FIFO es un
    // algoritmo de reemplazo de páginas, así que además se sugiere el comando correcto.
    CHECK_EQ(shell.run("set_sched FIFO"),
             "[ERROR DE PARAMETRO]: Algoritmo no reconocido. Algoritmos válidos: RR, SRTF.\n"
             "Sugerencia: FIFO es un algoritmo de reemplazo de páginas; use 'set_repl FIFO'.\n");
    CHECK_EQ(shell.run("set_sched PRIORIDAD"),
             "[ERROR DE PARAMETRO]: Algoritmo no reconocido. Algoritmos válidos: RR, SRTF.\n");
}

TEST_CASE("CLI: validación de create (tipos, rangos y cantidad de parámetros)") {
    TestShell shell;
    CHECK(contains(shell.run("create BadProcess"), "[ERROR DE SINTAXIS]: Parámetros insuficientes."));
    CHECK(contains(shell.run("create P1 abc 32"), "[ERROR DE TIPO]: El burst_time debe ser un número entero."));
    CHECK(contains(shell.run("create P1 2.5 32"), "[ERROR DE TIPO]"));
    CHECK(contains(shell.run("create P1 0 32"), "[ERROR DE PARAMETRO]: El burst_time debe ser un entero mayor que 0."));
    CHECK(contains(shell.run("create P1 -3 32"), "[ERROR DE PARAMETRO]"));
    CHECK(contains(shell.run("create P1 5 32 x"), "[ERROR DE TIPO]: La prioridad debe ser un número entero."));
    CHECK(contains(shell.run("create P1 5 32 0"), "[ERROR DE PARAMETRO]: La prioridad debe estar entre 1 y 5."));
    CHECK(contains(shell.run("create P1 5 32 6"), "[ERROR DE PARAMETRO]: La prioridad debe estar entre 1 y 5."));
    CHECK(contains(shell.run("create P1 5 32 2 9"), "[ERROR DE SINTAXIS]: Demasiados parámetros."));
    CHECK(contains(shell.run("create \"con espacio\" 5 32"), "El nombre no puede contener espacios."));
    CHECK(contains(shell.run("create P1 99999999999 32"), "fuera de rango"));
    CHECK(shell.kernel.snapshot().processes.empty());  // ningún intento inválido creó procesos
}

TEST_CASE("CLI: create exige tam_kb y lo valida (Fase II)") {
    TestShell shell;
    // Con la sintaxis de la Fase I (sin tam_kb) faltan parámetros: tam_kb es obligatorio.
    CHECK_EQ(shell.run("create P1 5"),
             "[ERROR DE SINTAXIS]: Parámetros insuficientes.\n"
             "Uso correcto: create <nombre> <burst_time> <tam_kb> [prioridad]\n");
    CHECK_EQ(shell.run("create P1 5 abc"), "[ERROR DE TIPO]: El tam_kb debe ser un número entero de KB.\n");
    CHECK_EQ(shell.run("create P1 5 12.5"), "[ERROR DE TIPO]: El tam_kb debe ser un número entero de KB.\n");
    CHECK_EQ(shell.run("create P1 5 0"), "[ERROR DE PARAMETRO]: El tam_kb debe ser un entero mayor que 0.\n");
    CHECK_EQ(shell.run("create P1 5 -8"), "[ERROR DE PARAMETRO]: El tam_kb debe ser un entero mayor que 0.\n");
    CHECK_EQ(shell.run("create P1 5 1025"), "[ERROR DE PARAMETRO]: El tam_kb no puede superar 1024 KB.\n");
    CHECK(contains(shell.run("create P1 5 99999999999"), "fuera de rango"));
    CHECK_EQ(shell.run("create P1 100001 32"),
             "[ERROR DE PARAMETRO]: El burst_time no puede superar 100000 ticks.\n");
    CHECK(shell.kernel.snapshot().processes.empty());

    // Los límites exactos sí se aceptan.
    CHECK(contains(shell.run("create Minimo 1 1"), "tamaño: 1 KB = 1 página"));
    CHECK(contains(shell.run("create Maximo 100000 1024"), "ráfaga: 100000, tamaño: 1024 KB = 128 páginas"));
    CHECK_EQ(shell.kernel.snapshot().processes.size(), static_cast<std::size_t>(2));
}

TEST_CASE("CLI: create calcula las páginas como ceil(tam_kb / 8)") {
    TestShell shell;
    CHECK(contains(shell.run("create A 2 8"), "tamaño: 8 KB = 1 página,"));
    CHECK(contains(shell.run("create B 2 9"), "tamaño: 9 KB = 2 páginas,"));
    CHECK(contains(shell.run("create C 2 16"), "tamaño: 16 KB = 2 páginas,"));
    CHECK(contains(shell.run("create D 2 17"), "tamaño: 17 KB = 3 páginas,"));
    CHECK(contains(shell.run("create E 2 64"), "tamaño: 64 KB = 8 páginas,"));
    CHECK(contains(shell.run("create F 2 100"), "tamaño: 100 KB = 13 páginas,"));
}

TEST_CASE("CLI: create válido asigna PID autoincremental y prioridad por defecto 3") {
    TestShell shell;
    CHECK_EQ(shell.run("create P1 5 32 2"),
             "[OK]: Proceso 'P1' creado con PID 1 (ráfaga: 5, tamaño: 32 KB = 4 páginas, prioridad: 2, "
             "llegada: t=0) -> READY.\n");
    CHECK(contains(shell.run("create P2 3 16"), "PID 2 (ráfaga: 3, tamaño: 16 KB = 2 páginas, prioridad: 3"));
}

TEST_CASE("CLI: comandos sin parámetros rechazan argumentos adicionales") {
    TestShell shell;
    CHECK_EQ(shell.run("ps extra"),
             "[ERROR DE SINTAXIS]: El comando 'ps' no recibe parámetros.\nUso correcto: ps\n");
    CHECK(contains(shell.run("start ya"), "El comando 'start' no recibe parámetros."));
    CHECK(contains(shell.run("gantt 1"), "[ERROR DE SINTAXIS]"));
    CHECK(contains(shell.run("stats x"), "[ERROR DE SINTAXIS]"));
    CHECK(contains(shell.run("exit now"), "[ERROR DE SINTAXIS]"));
}

TEST_CASE("CLI: pcb valida el PID y su existencia") {
    TestShell shell;
    CHECK_EQ(shell.run("pcb 0"), "[ERROR DE PARAMETRO]: El PID debe ser un número entero positivo.\n");
    CHECK_EQ(shell.run("pcb -2"), "[ERROR DE PARAMETRO]: El PID debe ser un número entero positivo.\n");
    CHECK_EQ(shell.run("pcb 99"), "[ERROR DE PARAMETRO]: No existe un proceso con PID 99.\n");
    CHECK(contains(shell.run("pcb"), "[ERROR DE SINTAXIS]: Parámetros insuficientes."));
    CHECK(contains(shell.run("pcb 1 2"), "[ERROR DE SINTAXIS]: Demasiados parámetros."));
}

TEST_CASE("CLI: set_sched y set_speed validan algoritmo, quantum y rango de velocidad") {
    TestShell shell;
    CHECK_EQ(shell.run("set_sched RR"), "[OK]: Política de planificación: RR (quantum = 2).\n");
    CHECK_EQ(shell.run("set_sched RR 4"), "[OK]: Política de planificación: RR (quantum = 4).\n");
    CHECK_EQ(shell.run("set_sched SRTF"), "[OK]: Política de planificación: SRTF (apropiativo).\n");
    CHECK(contains(shell.run("set_sched RR 0"), "El quantum debe ser un entero mayor que 0."));
    CHECK(contains(shell.run("set_sched RR dos"), "[ERROR DE TIPO]: El quantum debe ser un número entero."));
    CHECK(contains(shell.run("set_sched SRTF 3"), "SRTF no utiliza quantum."));
    CHECK(contains(shell.run("set_sched rr"), "Sugerencia: el nombre distingue mayúsculas; escriba 'RR'."));
    CHECK(contains(shell.run("set_sched"), "[ERROR DE SINTAXIS]: Parámetros insuficientes."));
    CHECK_EQ(shell.run("set_speed 500"), "[OK]: Velocidad del reloj: 500 ms por tick.\n");
    CHECK(contains(shell.run("set_speed 10"), "ms_por_tick debe estar entre 50 y 5000 ms."));
    CHECK(contains(shell.run("set_speed 9000"), "[ERROR DE PARAMETRO]"));
    CHECK(contains(shell.run("set_speed rapido"), "[ERROR DE TIPO]"));
    CHECK_EQ(shell.kernel.snapshot().msPerTick, 500);
}

TEST_CASE("CLI: comandos desconocidos, comillas sin cerrar y líneas vacías") {
    TestShell shell;
    CHECK(contains(shell.run("fork 3"), "[ERROR]: Comando no reconocido: 'fork'."));
    CHECK(contains(shell.run("PS"), "¿Quiso decir 'ps'?"));
    CHECK_EQ(shell.run("load \"sin cerrar"), "[ERROR DE SINTAXIS]: Comillas sin cerrar.\n");
    CHECK_EQ(shell.run("   "), "");
    CHECK_EQ(shell.run("# comentario de un guion"), "");
}

TEST_CASE("CLI: formato de ps y pcb antes de iniciar el motor") {
    TestShell shell;
    shell.run("create Proceso_A 5 32 2");
    shell.run("create Proceso_B 3 16 1");
    const std::string ps = shell.run("ps");
    // Líneas exactas del formato de la sección 5 del enunciado (62 columnas).
    CHECK(contains(ps, "PID    NOMBRE         ESTADO       BURST RESTANTE    PRIORIDAD\n"
                       "--------------------------------------------------------------\n"));
    CHECK(contains(ps, "1      Proceso_A      READY        5s                2\n"));
    CHECK(contains(ps, "2      Proceso_B      READY        3s                1\n"));
    CHECK(contains(ps, "Cola de LISTOS: Proceso_A -> Proceso_B"));
    CHECK(contains(ps, "Motor: EN PAUSA"));
    CHECK_EQ(shell.run("pcb 1"),
             "==================================================\n"
             "        CONTROL BLOCK DE PROCESO (PCB) - PID: 1\n"
             "==================================================\n"
             "Nombre del Proceso : Proceso_A\n"
             "Estado Actual      : READY\n"
             "Prioridad          : 2\n"
             "Tiempo de Llegada  : 0 ticks\n"
             "Ráfaga Inicial     : 5 ticks\n"
             "Ráfaga Restante    : 5 ticks\n"
             "Tiempo de Espera   : 0 ticks\n"
             "Tiempo de Retorno  : N/A (En cola de listos)\n"
             "Tiempo de Respuesta: N/A (Aún no ha usado la CPU)\n"
             "==================================================\n");
}

TEST_CASE("CLI: en ps la columna NOMBRE crece con nombres largos sin perder la alineación") {
    TestShell shell;
    shell.run("create Compilador_Principal 4 32 1");  // 20 caracteres: la columna pasa de 15 a 22
    shell.run("create P2 2 16");
    const std::string ps = shell.run("ps");
    CHECK(contains(ps, "PID    NOMBRE                ESTADO       BURST RESTANTE    PRIORIDAD\n"));
    CHECK(contains(ps, "1      Compilador_Principal  READY        4s                1\n"));
    CHECK(contains(ps, "2      P2                    READY        2s                3\n"));
}

TEST_CASE("CLI: start, pause y exit") {
    TestShell shell;
    CHECK(contains(shell.run("start"), "Esperando procesos..."));
    CHECK_EQ(shell.run("start"), "[INFO]: El motor de scheduling ya está en ejecución.\n");
    CHECK(contains(shell.run("pause"), "[OK]: Reloj de CPU en pausa en t=0."));
    CHECK_EQ(shell.run("pause"), "[INFO]: El motor de scheduling ya está en pausa.\n");
    CHECK(shell.cli.execute("help"));
    CHECK(!shell.cli.execute("exit"));  // exit indica que la shell debe terminar
}

TEST_CASE("CLI + Hilo Motor: Escenario 1 completo y salida de gantt, stats y pcb") {
    TestShell shell;
    shell.run("set_sched RR 2");
    shell.run("create P1 5 32 2");
    shell.run("create P2 3 16 1");
    shell.run("create P3 2 8 3");
    runEngineToCompletion(shell.kernel);
    CHECK_EQ(shell.run("gantt"),
             "DIAGRAMA DE GANTT (0 - 10 ticks):\n"
             "[0-2s: P1] -> [2-4s: P2] -> [4-6s: P3] -> [6-8s: P1] -> [8-9s: P2] -> [9-10s: P1]\n");
    CHECK_EQ(shell.run("stats"),
             "ESTADÍSTICAS DEL SISTEMA:\n"
             "- Procesos Finalizados        : 3 / 3\n"
             "- Tiempo Promedio de Espera   : 5.00 ticks\n"
             "- Tiempo Promedio de Retorno  : 8.33 ticks\n"
             "- Tiempo Promedio de Respuesta: 2.00 ticks\n"
             "- Uso de CPU                  : 100.0%\n"
             "- Tiempo Total Simulado       : 10 ticks\n");
    const std::string pcb = shell.run("pcb 2");
    CHECK(contains(pcb, "Estado Actual      : TERMINATED\n"));
    CHECK(contains(pcb, "Tiempo de Espera   : 6 ticks\n"));
    CHECK(contains(pcb, "Tiempo de Retorno  : 9 ticks\n"));
    CHECK(contains(pcb, "Tiempo de Respuesta: 2 ticks\n"));
}

TEST_CASE("CLI: help muestra un ejemplo de uso para cada comando con parámetros") {
    TestShell shell;
    const std::string help = shell.run("help");
    const char* const examples[] = {"Ej.: create P1 5 32 2",
                                    "Ej.: load prueba_mem.txt",
                                    "Ej.: pcb 1",
                                    "Ej.: pagetable 1",
                                    "Ej.: set_sched RR 2  o  set_sched SRTF",
                                    "Ej.: set_repl LRU",
                                    "Ej.: set_aging 2",
                                    "Ej.: set_speed 500",
                                    "Ej.: block 1",
                                    "Ej.: unblock 1"};
    for (const char* example : examples) CHECK(contains(help, example));

    // Solo los 10 comandos con parámetros llevan ejemplo; ps, mem, start, gantt, etc. no lo necesitan.
    std::size_t count = 0;
    for (std::size_t pos = help.find("Ej.: "); pos != std::string::npos; pos = help.find("Ej.: ", pos + 1)) ++count;
    CHECK_EQ(count, static_cast<std::size_t>(10));
}

TEST_CASE("CLI: los ejemplos de help se pueden copiar tal cual (sin errores de sintaxis ni de tipo)") {
    TestShell shell;
    std::istringstream lines(shell.run("help"));
    std::string line;
    std::size_t executed = 0;
    while (std::getline(lines, line)) {
        const std::size_t pos = line.find("Ej.: ");
        if (pos == std::string::npos) continue;
        std::string rest = line.substr(pos + 5);
        for (;;) {  // una línea puede traer dos ejemplos separados por «  o  »
            const std::size_t sep = rest.find("  o  ");
            const std::string out = shell.run(rest.substr(0, sep));
            CHECK(!contains(out, "[ERROR DE SINTAXIS]"));
            CHECK(!contains(out, "[ERROR DE TIPO]"));
            CHECK(!contains(out, "[ERROR]:"));  // comando no reconocido
            ++executed;
            if (sep == std::string::npos) break;
            rest = rest.substr(sep + 5);
        }
    }
    // Se ejecutan en orden: create P1 5 32 2 crea el PID 1 que usan pcb, pagetable, block y unblock.
    CHECK_EQ(executed, static_cast<std::size_t>(11));
}
