/**
 * @file kernel.hpp
 * @brief Estado compartido entre el Hilo CLI y el Hilo Motor, protegido con pthread_mutex_t.
 *
 * El Kernel envuelve a Simulation (procesos, cola de LISTOS, reloj, Gantt) y a
 * las banderas de control del motor (en ejecución, apagado, velocidad).
 * Todo acceso a ese estado pasa por métodos del Kernel que toman `mutex_` con
 * pthread_mutex_lock / pthread_mutex_unlock (mediante MutexGuard), así que
 * ningún hilo lee o modifica los procesos sin exclusión mutua.
 *
 * Además usa una variable de condición (pthread_cond_t) para que el motor
 * duerma sin consumir CPU mientras está en pausa o no hay procesos pendientes,
 * y otra para que el hilo principal espere la orden de abrir la ventana
 * gráfica (comando `gui`). La ventana lee el estado con snapshot() y actúa
 * con los mismos métodos que la CLI, siempre bajo el mutex.
 *
 * Reglas de diseño:
 *  - El retardo real de cada tick (usleep) se hace SIN el mutex tomado, para
 *    que la CLI responda de inmediato aunque el reloj sea lento.
 *  - Las consultas devuelven COPIAS (SystemSnapshot, PCB) para formatear la
 *    salida sin retener el mutex.
 */
#ifndef SIM_KERNEL_HPP
#define SIM_KERNEL_HPP

#include <pthread.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "batch_loader.hpp"
#include "gantt.hpp"
#include "metrics.hpp"
#include "pcb.hpp"
#include "scheduling_policy.hpp"
#include "simulation.hpp"

namespace sim {

/// Copia consistente del estado del sistema, tomada en una sola sección crítica.
struct SystemSnapshot {
    long clock = 0;                       ///< Instante actual (ticks).
    bool engineRunning = false;           ///< true si el reloj de CPU está corriendo.
    int msPerTick = 0;                    ///< Duración real de cada tick.
    std::string policy;                   ///< Descripción de la política activa.
    PolicyKind policyKind = PolicyKind::RoundRobin;  ///< Algoritmo activo.
    int agingInterval = kAgingOff;        ///< Envejecimiento de SRTF configurado (ticks).
    int quantum = kDefaultQuantum;        ///< Quantum de Round Robin configurado (ticks).
    int runningPid = kNoPid;              ///< Proceso en EJECUCIÓN.
    bool cpuIdleWithPendingWork = false;  ///< CPU libre con procesos sin terminar.
    std::vector<PCB> processes;           ///< Todos los PCB, ordenados por PID.
    std::vector<int> readyQueue;          ///< Cola de LISTOS (PIDs, en orden).
    std::vector<GanttSegment> gantt;      ///< Historial de ejecución.
    SystemStats stats;                    ///< Métricas globales.
    ReplacementKind replacement = kDefaultReplacement;  ///< Algoritmo de reemplazo de páginas activo.
    FrameTable frames{};                  ///< Mapa de la RAM: qué página de qué proceso hay en cada marco.
    MemoryStats memoryStats;              ///< Referencias, aciertos, fallos y reemplazos acumulados.
};

/**
 * @brief Copia del estado de la memoria principal (comandos `mem` y `pagefaults`).
 *
 * Trae el historial de referencias, que puede ser largo; por eso va aparte de
 * SystemSnapshot, que la ventana gráfica pide en cada cuadro.
 */
struct MemorySnapshot {
    ReplacementKind replacement = kDefaultReplacement;  ///< Algoritmo de reemplazo activo.
    FrameTable frames{};                 ///< Los 8 marcos de la RAM.
    FrameTimesTable frameTimes{};        ///< Tick de carga y de último uso de la página de cada marco.
    MemoryStats stats;                   ///< Contadores globales.
    std::vector<MemoryEvent> events;     ///< Referencias más recientes, en orden cronológico.
    long omittedEvents = 0;              ///< Referencias anteriores que no vienen en `events`.
    std::map<int, std::string> names;    ///< PID → nombre del proceso (para mostrar el historial).
    std::map<int, int> pageCounts;       ///< PID → páginas lógicas del proceso.
};

/**
 * @brief Todo lo que la MMU sabe de un proceso, junto a su PCB (comando `pagetable`).
 *
 * El PCB y la entrada de la MMU son estructuras separadas que solo comparten
 * el PID; aquí viajan juntas únicamente para mostrarlas.
 */
struct ProcessMemoryView {
    PCB pcb;                      ///< Copia del PCB: nombre, estado y avance de la ráfaga.
    ProcessMemory memory;         ///< Copia de la entrada de la MMU: tabla de páginas y referencias.
    ReplacementKind replacement;  ///< Algoritmo activo: decide qué marca de tiempo interesa mostrar.
};

class Kernel {
public:
    static constexpr int kDefaultMsPerTick = 1000;  ///< Velocidad por defecto (1 s por tick).

    Kernel();
    ~Kernel();
    Kernel(const Kernel&) = delete;
    Kernel& operator=(const Kernel&) = delete;

    // ===================== API usada por el Hilo CLI =====================

    /**
     * @brief Crea un proceso que llega en el instante actual (NUEVO -> LISTO).
     *
     * Además del PCB, registra en la MMU la tabla de páginas del proceso y su
     * secuencia de referencias. Devuelve una copia del PCB.
     * @param sizeKb Tamaño del proceso en KB (tam_kb).
     */
    PCB createProcess(const std::string& name, long burst, int priority, int sizeKb = kDefaultProcessSizeKb);
    /**
     * @brief Inserta en bloque los procesos de un archivo de traza.
     *
     * Las llegadas son relativas al instante de la carga: un proceso con
     * ARRIVAL_TIME = a llega en baseTick + a. Cada proceso queda registrado en
     * la MMU con su TAM_KB. Devuelve copias de los PCB creados.
     */
    std::vector<PCB> loadProcesses(const std::vector<ProcessSpec>& specs, long& baseTick);
    /// Pasa un proceso LISTO o en EJECUCIÓN a BLOQUEADO.
    bool blockProcess(int pid, std::string& error);
    /// Devuelve un proceso BLOQUEADO a la cola de LISTOS.
    bool unblockProcess(int pid, std::string& error);
    /// Cambia la política de planificación en caliente.
    void setPolicy(PolicyKind kind, int quantum);
    /// Activa (ticks > 0) o desactiva (kAgingOff) el envejecimiento de SRTF, en caliente.
    void setAging(int ticks);
    /// Cambia la duración real de cada tick (la CLI valida el rango 50-5000 ms).
    void setSpeed(int msPerTick);
    /// Cambia el algoritmo de reemplazo de páginas en caliente (comando `set_repl`).
    void setReplacement(ReplacementKind kind);
    /**
     * @brief Fija la semilla de las secuencias de referencias de los próximos procesos.
     *
     * Por defecto la semilla es aleatoria. Con una semilla fija (variable de
     * entorno SIM_SEED) dos corridas generan las mismas secuencias.
     */
    void seedReferences(std::uint32_t seed);
    /// Inicia o reanuda el reloj de CPU. false si ya estaba en ejecución.
    bool start();
    /// Pausa el reloj de CPU. false si ya estaba en pausa.
    bool pause();
    /// Pide al motor que termine (lo despierta si está esperando).
    void requestShutdown();
    /**
     * @brief Pide al hilo principal que abra la ventana gráfica (comando `gui`).
     * @return false si la ventana ya está abierta o pedida, o si el sistema se está cerrando.
     */
    bool requestGui();
    /// Copia del PCB de `pid`. false si no existe.
    bool findProcess(int pid, PCB& out) const;
    /// Copia consistente de todo el estado (para ps, gantt, stats).
    SystemSnapshot snapshot() const;
    /**
     * @brief Copia consistente de la memoria: marcos, contadores e historial de referencias.
     * @param maxEvents Cuántas referencias traer como mucho, contando desde la más reciente.
     */
    MemorySnapshot memorySnapshot(std::size_t maxEvents = kEventLogCapacity) const;
    /// Copia del PCB y de la entrada en la MMU del proceso `pid`; vacío si no existe.
    std::optional<ProcessMemoryView> processMemory(int pid) const;

    // ==================== API usada por el Hilo Motor ====================

    /**
     * @brief Espera hasta que haya que ejecutar un tick y lo ejecuta.
     *
     * Bloquea al hilo en pthread_cond_wait mientras el reloj esté en pausa o no
     * haya procesos pendientes. Devuelve false cuando se pidió el apagado.
     */
    bool runNextTick();

    /**
     * @brief Retardo real de un tick (usleep por tramos cortos, sin el mutex).
     *
     * Termina antes si se pausa o se apaga el sistema, y aplica de inmediato
     * un cambio de velocidad hecho con set_speed. La duración se mide con un
     * reloj monótono, así que el tick dura lo configurado aunque usleep se
     * alargue.
     */
    void sleepOneTick();

    // ============ API usada por el hilo principal (ventana gráfica) ============

    /**
     * @brief Espera a que la CLI pida la ventana gráfica o el apagado.
     *
     * El hilo principal duerme en pthread_cond_wait (no consume CPU) mientras
     * no haya nada que hacer. Devuelve true si debe abrir la ventana y false
     * si se pidió terminar la simulación.
     */
    bool waitForGuiRequest();
    /// El hilo principal avisa que la ventana se cerró: `gui` puede volver a abrirla.
    void notifyGuiClosed();
    /// true si ya se pidió terminar la simulación (la ventana debe cerrarse).
    bool shutdownRequested() const;

    // ================= Cierre (tras pthread_join de ambos hilos) =================

    /// Libera la memoria dinámica de todos los PCB. Devuelve cuántos se liberaron.
    std::size_t releaseAll();

private:
    static constexpr int kSleepSliceMs = 10;  ///< Tramo máximo de cada usleep.

    mutable pthread_mutex_t mutex_;  ///< Protege TODO el estado que sigue.
    pthread_cond_t wakeEngine_;      ///< Despierta al motor (start, create, load, exit...).
    pthread_cond_t wakeMain_;        ///< Despierta al hilo principal (gui, exit).
    Simulation sim_;                 ///< Procesos, colas, reloj y Gantt.
    bool running_ = false;           ///< Reloj de CPU en marcha (start/pause).
    bool shutdown_ = false;          ///< Se pidió terminar la simulación (exit).
    bool guiRequested_ = false;      ///< La CLI pidió abrir la ventana gráfica.
    bool guiOpen_ = false;           ///< El hilo principal tiene la ventana abierta.
    int msPerTick_ = kDefaultMsPerTick;
};

}  // namespace sim

#endif  // SIM_KERNEL_HPP
