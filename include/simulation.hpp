/**
 * @file simulation.hpp
 * @brief Núcleo lógico del simulador: procesos, cola de LISTOS, reloj y planificación.
 *
 * Esta clase NO usa hilos ni es thread-safe: el Kernel la envuelve y protege
 * cada acceso con un pthread_mutex_t. Mantenerla separada permite probar los
 * algoritmos de forma determinista, avanzando tick a tick, sin depender del
 * tiempo real.
 *
 * Modelo de tiempo: el reloj es un entero (clock) que avanza +1 por cada tick.
 * El tick t representa el intervalo [t, t+1). En cada step():
 *   1. Se admiten las llegadas del instante t y la política decide quién usa la CPU.
 *   2. La MMU resuelve la referencia a memoria del proceso en ejecución
 *      (acierto o fallo de página, con reemplazo si hace falta).
 *   3. El proceso en ejecución consume 1 unidad de ráfaga; los LISTOS acumulan espera.
 *   4. El reloj pasa a t+1; si la ráfaga llegó a 0 el proceso FINALIZA en t+1
 *      y la MMU libera sus marcos.
 *   5. Se vuelve a decidir para t+1, de modo que las consultas muestren quién
 *      tiene la CPU en el instante actual.
 *
 * PCB y memoria (Fase II). Simulation es el único punto donde se encuentran la
 * tabla de procesos (PCB) y la MMU, y los relaciona solo por el PID: al crear
 * un proceso registra su PID en la MMU, en cada tick le pasa a la MMU el PID y
 * el avance del proceso en ejecución, y al terminar le pide liberar ese PID.
 * El PCB no guarda nada de memoria y la política de planificación no ve la MMU.
 */
#ifndef SIM_SIMULATION_HPP
#define SIM_SIMULATION_HPP

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "gantt.hpp"
#include "memory_manager.hpp"
#include "metrics.hpp"
#include "pcb.hpp"
#include "process_table.hpp"
#include "scheduling_policy.hpp"

namespace sim {

class Simulation {
public:
    /// Arranca con el reloj en 0 y la política Round Robin (quantum 2).
    Simulation();

    // ----------------------------------------------------------------- procesos
    /**
     * @brief Crea un proceso que llega en el instante actual.
     *
     * Se construye su PCB en estado NUEVO, se registra en la MMU su tabla de
     * páginas y su secuencia de referencias (vinculadas por el PID) y se admite
     * de inmediato a la cola de LISTOS (comando `create`).
     *
     * @param sizeKb Tamaño del proceso en KB (tam_kb).
     * @throws std::invalid_argument si la ráfaga o el tamaño están fuera de sus límites.
     */
    const PCB& createProcess(const std::string& name, long burst, int priority,
                             int sizeKb = kDefaultProcessSizeKb);

    /**
     * @brief Registra un proceso que llegará en el instante `arrival`.
     *
     * Queda en estado NUEVO hasta que el reloj alcance su llegada (carga por
     * lotes). Su entrada en la MMU se crea ya, igual que con createProcess.
     */
    const PCB& addProcess(const std::string& name, long burst, int priority, long arrival,
                          int sizeKb = kDefaultProcessSizeKb);

    /// Admite a LISTOS (en orden de llegada y PID) los procesos NUEVOS cuya llegada ya ocurrió.
    void admitArrivals();

    /// Bloquea un proceso LISTO o en EJECUCIÓN. Devuelve false (y el motivo) si no es posible.
    bool blockProcess(int pid, std::string& error);
    /// Devuelve un proceso BLOQUEADO al final de la cola de LISTOS.
    bool unblockProcess(int pid, std::string& error);

    // ------------------------------------------------------------ planificación
    /// Cambia la política activa (en caliente). El proceso en ejecución inicia una porción nueva.
    void setPolicy(PolicyKind kind, int quantum = kDefaultQuantum);
    const SchedulingPolicy& policy() const { return *policy_; }

    /**
     * @brief Activa (ticks > 0) o desactiva (kAgingOff) el envejecimiento de SRTF.
     *
     * El valor se conserva aunque se cambie de política: si la política activa
     * es SRTF se aplica de inmediato; si es Round Robin, al volver a SRTF.
     */
    void setAging(int ticks);
    /// Intervalo de envejecimiento configurado (kAgingOff = SRTF puro).
    int agingInterval() const { return agingInterval_; }
    /// Último quantum configurado para Round Robin (se conserva mientras la política es SRTF).
    int quantum() const { return quantum_; }

    // ------------------------------------------------------------------ memoria
    /// Cambia el algoritmo de reemplazo de páginas (en caliente).
    void setReplacement(ReplacementKind kind) { mmu_.setPolicy(kind); }
    /// La MMU, solo para consultas: marcos, tablas de páginas, historial y contadores.
    const MemoryManager& memory() const { return mmu_; }
    /// Fija la semilla de las secuencias de referencias de los próximos procesos.
    void seedReferences(std::uint32_t seed) { mmu_.seed(seed); }
    /**
     * @brief Número del ciclo de CPU que se ejecutará en el próximo step(), contado desde 1.
     *
     * Es la marca de tiempo que la MMU anota como carga y último uso, y la que
     * muestra `pagefaults`: el tick N es el intervalo [N − 1, N) del Gantt.
     */
    long nextTickNumber() const { return clock_ + 1; }

    // -------------------------------------------------------- avance del tiempo
    /// true si existe algún proceso sin terminar (hay trabajo pendiente).
    bool hasUnfinishedWork() const { return table_.hasUnfinished(); }
    /// Ejecuta exactamente un tick de CPU.
    void step();

    // ---------------------------------------------------------------- consultas
    long clock() const { return clock_; }
    int runningPid() const { return runningPid_; }
    const std::deque<int>& readyQueue() const { return ready_; }
    const ProcessTable& table() const { return table_; }
    /// Ticks en los que la CPU estuvo ocupada.
    long busyTicks() const { return busyTicks_; }
    /// Historial de ejecución (diagrama de Gantt).
    const GanttChart& gantt() const { return gantt_; }
    /// Métricas globales calculadas a partir de los PCB.
    SystemStats stats() const;
    /// true si la CPU está libre pero quedan procesos sin terminar.
    bool cpuIdleWithPendingWork() const { return runningPid_ == kNoPid && hasUnfinishedWork(); }

    /// Libera la memoria dinámica de todos los PCB y vacía la MMU. Devuelve cuántos PCB se liberaron.
    std::size_t releaseAll();

private:
    /// Crea el PCB y su entrada en la MMU (mismo PID) tras validar ráfaga y tamaño.
    PCB& registerProcess(const std::string& name, long burst, int priority, long arrival, int sizeKb);
    /// Admite llegadas y deja que la política decida para el instante actual.
    void decide();

    ProcessTable table_;                        ///< Dueña de los PCB.
    MemoryManager mmu_;                         ///< MMU: marcos de RAM y tablas de páginas (por PID).
    std::deque<int> ready_;                     ///< Cola de LISTOS (PIDs).
    std::unique_ptr<SchedulingPolicy> policy_;  ///< Política activa (Strategy).
    GanttChart gantt_;                          ///< Historial de ejecución.
    long busyTicks_ = 0;                        ///< Ticks con CPU ocupada.
    long clock_ = 0;                            ///< Reloj simulado (ticks).
    int runningPid_ = kNoPid;                   ///< Proceso en EJECUCIÓN.
    int agingInterval_ = kAgingOff;             ///< Envejecimiento de SRTF (desactivado por defecto).
    int quantum_ = kDefaultQuantum;             ///< Último quantum de Round Robin.
};

}  // namespace sim

#endif  // SIM_SIMULATION_HPP
