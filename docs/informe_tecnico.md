---
title: "Simulador de Kernel y Gestor de Procesos en Consola"
subtitle: "Shell, Scheduling Engine & MMU — Informe Técnico de Arquitectura (Fases I y II)"
author:
  - "Integrantes: Mario Sánchez · Roberto Ferrer · Samantha Castro"
  - "Cátedra Sistemas Operativos — Prof. Marcel J. Castro G."
date: "Universidad Católica Andrés Bello · Facultad de Ingeniería · Escuela de Ingeniería Informática — Diciembre de 2026"
lang: es
---

# 1. Introducción

Este informe describe la arquitectura del simulador desarrollado para la Fase I del proyecto: el núcleo ejecutor de un sistema operativo de bajo consumo, formado por una **shell interactiva de gestión** y un **motor de planificación de CPU** que se ejecutan de forma concurrente con hilos POSIX. El sistema simula la creación de procesos, su ciclo de vida, el mantenimiento del *Process Control Block* (PCB), la planificación con **Round Robin** y **SRTF apropiativo**, la carga por lotes de trazas y el cálculo de métricas de rendimiento.

La **Fase II** agrega la **Unidad de Gestión de Memoria (MMU)**: una memoria principal de 64 KB dividida en 8 marcos de 8 KB, **paginación bajo demanda** con un conjunto residente de 3 marcos por proceso y los algoritmos de reemplazo **FIFO** y **LRU**, intercambiables en caliente. Cada proceso recibe al crearse un tamaño en KB y una secuencia aleatoria de referencias a páginas, una por tick de ráfaga; en cada tick de CPU la MMU resuelve una referencia antes de que el proceso consuma su unidad de ráfaga.

Las secciones 2 a 5 describen la base de la Fase I, actualizada donde la Fase II la toca; la sección 6 (gestión de memoria) es nueva; las secciones 7 a 9 cubren ambas fases, y la sección 8 incluye las capturas de los escenarios de prueba de la Fase II.

El código está escrito en C++17, se compila con `g++ -pthread` (o `clang++`) mediante `Makefile` o `CMakeLists.txt`, y se ejecuta en Linux, WSL o macOS.

# 2. Estructura modular del código

El proyecto separa la **lógica de planificación** (determinista, sin hilos) de la **capa de concurrencia** y de la **interfaz**. Cada módulo tiene su cabecera documentada en `include/` y su implementación en `src/`.

| Módulo | Responsabilidad principal | Capa |
|----------------------|-------------------------------------------------------------|------------|
| `pcb` | Estructura `PCB`, enum `ProcessState`, constantes de prioridad | Modelo |
| `process_table` | Dueña de los PCB (memoria dinámica con `std::unique_ptr`), PID autoincremental | Modelo |
| `scheduling_policy` | Interfaz `SchedulingPolicy` (patrón *Strategy*), `RoundRobinPolicy`, `SrtfPolicy`, despacho y desalojo | Planificación |
| `simulation` | Reloj discreto, cola de LISTOS, admisión de llegadas, `step()` de un tick (referencia a memoria y ráfaga), bloqueo | Planificación |
| `memory_config` | Parámetros fijos de la memoria (64 KB, páginas de 8 KB, 8 marcos, conjunto residente de 3) y `pagesForSize()` | Memoria |
| `page_table` | `PageTableEntry` (bit de presencia, marco, tick de carga y de último uso) y la `PageTable` de un proceso | Memoria |
| `memory_manager` | `MemoryManager` (la MMU): tabla de marcos, entrada por PID, secuencias de referencias, acceso por tick, reemplazo FIFO/LRU, historial y contadores | Memoria |
| `gantt` / `metrics` | Historial de ejecución por tramos; promedios de espera, retorno, respuesta y uso de CPU | Métricas |
| `sync` | `MutexGuard`: cerrojo RAII sobre `pthread_mutex_lock` / `pthread_mutex_unlock` | Concurrencia |
| `kernel` | Estado compartido: `Simulation` + `pthread_mutex_t` + `pthread_cond_t` + banderas del motor | Concurrencia |
| `engine` | Función del Hilo Motor (`engineThreadMain`) | Concurrencia |
| `cli` / `report` | Hilo CLI: tabla de comandos, validación estricta, mensajes de error; formato de `ps` y `pcb` | Interfaz |
| `memory_report` | Formato de `mem`, `pagetable` y `pagefaults` a partir de copias del estado | Interfaz |
| `parser` / `batch_loader` | Tokenizador, enteros estrictos, nombres; lectura y validación de trazas | Utilidades |
| `gui` / `gui_model` | Bonus: ventana en tiempo real con raylib (dibujo) y cálculos de la vista sin dependencias gráficas (probados) | Interfaz |
| `main.cpp` | Crea el `Kernel` y los dos hilos; atiende la ventana gráfica; cierre ordenado y liberación de memoria | Arranque |

![Dependencias entre módulos: la interfaz y el motor solo acceden al estado a través del Kernel.](img/modulos.png){width=72%}

La clase `Simulation` no usa hilos ni temporizadores: avanza exactamente un tick por llamada a `step()`. Esto permite verificar los algoritmos con pruebas unitarias deterministas. La clase `Kernel` envuelve a `Simulation` y agrega la sincronización; el resto del programa nunca toca el estado sin pasar por ella.

La MMU sigue la misma regla: `MemoryManager` no usa hilos, no incluye `pcb.hpp` y conoce a cada proceso solo por su PID. `Simulation` es la única que habla con ella.

# 3. Arquitectura concurrente y sincronización

![Hilos POSIX y mecanismos de sincronización.](img/hilos_sincronizacion.png){width=92%}

**Hilos.** El hilo principal crea el `Kernel` y lanza dos hilos con `pthread_create`: el **Hilo CLI** (`cliThreadMain`), que lee y valida comandos, y el **Hilo Motor de Scheduling** (`engineThreadMain`), que simula el reloj de CPU. Al terminar la CLI (`exit` o fin de la entrada), `main` pide el apagado del motor, lo espera con `pthread_join` y libera la memoria dinámica de los PCB.

**Exclusión mutua.** Un único `pthread_mutex_t` protege **todo** el estado compartido: tabla de procesos, cola de LISTOS, reloj, historial de Gantt, banderas de control y, desde la Fase II, los marcos de RAM, las tablas de páginas y el historial de referencias. Cada método público del `Kernel` abre una sección crítica con `MutexGuard`, que llama a `pthread_mutex_lock` en su constructor y a `pthread_mutex_unlock` en su destructor, de modo que el cerrojo se libera en todos los caminos de salida. Al existir un solo cerrojo, que nunca se toma de forma anidada, no puede haber espera circular y, por tanto, tampoco interbloqueos.

**Variable de condición.** Cuando el reloj está en pausa o no quedan procesos sin terminar, el motor espera en `pthread_cond_wait`, que libera el mutex mientras duerme. La espera está dentro de un `while` que vuelve a comprobar la condición, lo que cubre los despertares espurios. La CLI despierta al motor con `pthread_cond_signal` en `start`, `create`, `load` y `unblock`, y con `pthread_cond_broadcast` en `exit`.

**Retardo real fuera de la sección crítica.** Cada tick se ejecuta completo con el mutex tomado (`runNextTick` → `step`), lo que dura microsegundos. El retardo de `set_speed` se hace después y **sin** el mutex, con `usleep` en tramos de 10 ms; entre tramos se consultan las banderas, de modo que `pause`, `exit` y los cambios de velocidad surten efecto en menos de 10 ms aunque el tick dure 5000 ms. La duración del tick se mide con un reloj monótono, no sumando los tramos pedidos, así que dura lo configurado aunque el sistema alargue cada `usleep`. Así la CLI nunca queda bloqueada por el motor.

**Consultas por copia.** `ps`, `pcb`, `gantt` y `stats` obtienen una copia consistente del estado (`SystemSnapshot`) en una sola sección crítica y le dan formato fuera de ella. Solo el Hilo CLI escribe en la consola, por lo que las salidas no se mezclan.

**La MMU dentro del tick (Fase II).** No hay un tercer hilo para la memoria. La referencia a memoria se resuelve dentro de `Simulation::step()`, es decir, en el Hilo Motor y en la misma sección crítica del tick: ningún otro hilo puede ver un tick a medias, con la referencia resuelta y la ráfaga sin descontar. `mem`, `pagetable` y `pagefaults` siguen el patrón de las demás consultas: `Kernel::memorySnapshot()` y `Kernel::processMemory(pid)` copian bajo el mutex los marcos, los contadores, el historial y la tabla de páginas, y `memory_report` les da formato fuera de la sección crítica. `set_repl` cambia el algoritmo bajo el mismo mutex.

**Ventana gráfica (bonus).** El comando `gui` abre una ventana hecha con raylib que muestra en tiempo real la tabla de procesos, la CPU, las colas, las métricas y el diagrama de Gantt, y permite iniciar o pausar el reloj y cambiar la política, el quantum, el envejecimiento y la velocidad. La ventana vive en el **hilo principal**, que antes solo esperaba en `pthread_join` (en macOS es obligatorio crearla y atenderla allí). El Hilo CLI no la abre: la pide con `Kernel::requestGui()`, que hace `pthread_cond_signal` sobre una segunda variable de condición; el hilo principal dormía en `pthread_cond_wait` (`waitForGuiRequest`) y despierta para abrirla, igual que con `exit`. En cada cuadro la ventana toma una copia con `Kernel::snapshot()`, bajo el mutex, y dibuja esa copia; sus botones llaman a los mismos métodos que la CLI. No hay estado compartido nuevo fuera del `Kernel`. La interfaz es opcional (`make gui` o `cmake -DSIM_GUI=ON`): sin ella el proyecto no depende de raylib. Cómo instalar la librería está en el Anexo B.

![Interfaz gráfica del comando `gui` (bonus): Round Robin con quantum 2 a mitad de la ejecución.](img/gui_round_robin.png){width=88%}

**Vista de memoria (bonus de la Fase II).** La ventana tiene una segunda vista, **Memoria** (pestaña de la cabecera o tecla `M`), con los 8 marcos de RAM coloreados por proceso, la tabla de páginas y la secuencia de referencias del proceso en CPU, y los eventos de memoria en vivo: acierto, fallo o reemplazo, con su víctima. Un selector (o las teclas `F` y `L`) cambia entre FIFO y LRU, igual que `set_repl`. La vista lee las mismas copias que la consola, `memorySnapshot()` y `processMemory()`, así que tampoco agrega estado compartido. Las figuras de la sección 8 la muestran en los dos escenarios de prueba.

La ausencia de condiciones de carrera se verificó con **ThreadSanitizer** (`make tsan`), que ejecuta las pruebas unitarias —incluida una prueba de estrés con consultas, creaciones y cambios de política concurrentes— y los escenarios completos sin reportar ningún acceso conflictivo. En la Fase II esa batería incluye un escenario en el que la shell pide `mem`, `pagetable` y `pagefaults` mientras el motor modifica la MMU a 50 ms por tick.

# 4. Modelo de procesos (PCB)

| Campo del PCB | Significado |
|------------------------------|--------------------------------------------------------|
| `pid`, `name`, `priority` | Identidad (PID autoincremental desde 1), nombre sin espacios y prioridad 1 (más alta) a 5 |
| `state` | NEW, READY, RUNNING, BLOCKED o TERMINATED |
| `arrivalTime` | Tick de llegada al sistema |
| `burstTotal`, `burstRemaining` | Ráfaga inicial y ráfaga restante |
| `startTime`, `finishTime` | Primer uso de CPU y finalización (−1 mientras no ocurren) |
| `waitingTime` | Ticks acumulados en la cola de LISTOS |
| `quantumUsed` | Ticks consumidos en la porción actual (Round Robin) |

![Ciclo de vida del proceso y eventos que producen cada transición.](img/estados_proceso.png){width=60%}

Un proceso creado con `create` llega en el instante actual y pasa de NEW a READY de inmediato. Uno cargado con `load` permanece en NEW hasta que el reloj alcanza su tiempo de llegada. Los comandos `block` y `unblock` implementan el estado PAUSADO/BLOQUEADO: un proceso bloqueado sale de la CPU o de la cola y, al desbloquearse, vuelve al final de la cola de LISTOS.

**El PCB no cambia en la Fase II.** El tamaño del proceso, su tabla de páginas y su secuencia de referencias no se agregaron al PCB: están en la MMU, en una entrada aparte que se localiza con el mismo PID (sección 6.2).

# 5. Planificación y manejo del tiempo

**Reloj discreto.** El tiempo del sistema es el entero `clock_ticks`; el tick *t* representa el intervalo [*t*, *t*+1). Cada llamada a `Simulation::step()`:

1. admite las llegadas del instante *t* y deja que la política decida quién usa la CPU;
2. resuelve la referencia a memoria del proceso en ejecución (sección 6.4), le descuenta una unidad de ráfaga y registra el tick en el Gantt (o un tick ocioso);
3. suma un tick de espera a cada proceso de la cola de LISTOS;
4. avanza el reloj a *t*+1 y, si la ráfaga llegó a cero, marca el proceso como TERMINATED en *t*+1 y libera sus marcos de RAM;
5. vuelve a decidir para *t*+1, de modo que `ps` y `pcb` muestren quién tiene la CPU en el instante actual.

La política es idempotente: repetir la decisión en el mismo instante no la altera, salvo que la CLI haya cambiado algo entre ticks (un proceso nuevo, un cambio de política), en cuyo caso se aplica antes de ejecutar el siguiente tick. El reloj no avanza en pausa ni cuando todos los procesos terminaron.

**Round Robin.** La cola de LISTOS es FIFO. El proceso en ejecución conserva la CPU hasta agotar su quantum; entonces vuelve al final de la cola, detrás de los procesos que llegaron en ese mismo instante. Si nadie espera, continúa con un quantum nuevo. Las llegadas no desalojan al proceso en ejecución.

**SRTF apropiativo.** Siempre ejecuta el proceso con menor ráfaga restante. Si llega o se desbloquea un proceso con ráfaga restante estrictamente menor que la del proceso en ejecución, este es desalojado de inmediato. Los empates se resuelven por prioridad (criterio de prioridades apropiativo), luego por llegada y por PID; con igual ráfaga e igual prioridad no se desaloja, para evitar cambios de contexto inútiles.

**Inanición y envejecimiento (opcional).** SRTF es un caso particular de la planificación por prioridades en el que la prioridad es la ráfaga restante (Silberschatz, §5.3.3), así que un proceso largo puede postergarse indefinidamente mientras sigan llegando procesos cortos. El comando `set_aging N`, desactivado por defecto, aplica a esa clave la técnica de envejecimiento del libro: la política compara la *ráfaga efectiva* = ráfaga restante − (espera en LISTOS / N), con división entera, tanto al elegir candidato como al decidir un desalojo. Subir la prioridad (1–5) no serviría, porque en SRTF solo desempata a igual ráfaga. La espera acumulada no se pierde al obtener la CPU, de modo que el proceso envejecido no es desalojado en cadena. La ráfaga restante real no se modifica: solo cambia el orden de selección y, con él, el Gantt y las métricas. Con la traza `workloads/inanicion_srtf.txt` (un proceso de ráfaga 6 frente a ocho de ráfaga 2 que llegan cada 2 ticks), SRTF puro posterga al proceso largo 16 ticks y `set_aging 2` lo atiende en *t* = 8: la espera máxima baja de 16 a 8 ticks, a cambio de que la espera media suba de 1,78 a 3,56. Se mantiene desactivado por defecto porque con N = 1 el Escenario 2 ya no da el Gantt exigido.

**Cambio en caliente.** `set_sched` reemplaza el objeto de política bajo el mutex; el proceso en ejecución inicia una porción nueva y la siguiente decisión ya usa el algoritmo nuevo.

**Métricas.** Para cada proceso finalizado: retorno TAT = instante de fin − llegada; espera WT = ticks en la cola de LISTOS (igual a TAT − ráfaga si nunca se bloqueó); respuesta RT = primer uso de CPU − llegada. `stats` muestra sus promedios sobre los procesos finalizados y el uso de CPU = ticks ocupados / ticks simulados × 100.

**Escenario 2 (SRTF, carga por lotes).** En *t* = 1 llega Job_B (ráfaga 2) y desaloja a Job_A, al que le quedan 3. El Gantt obtenido es exactamente el exigido por el enunciado: `[0-1s: Job_A] -> [1-3s: Job_B] -> [3-4s: Job_C] -> [4-7s: Job_A]`.

| Proceso | Llegada | Ráfaga | Prioridad | Fin | TAT | WT | RT |
|:--------|:-------:|:------:|:---------:|:---:|:---:|:--:|:--:|
| Job_A | 0 | 4 | 2 | 7 | 7 | 3 | 0 |
| Job_B | 1 | 2 | 1 | 3 | 2 | 0 | 0 |
| Job_C | 3 | 1 | 3 | 4 | 1 | 0 | 0 |
| **Promedio** | | | | | **3,33** | **1,00** | **0,00** |

<!-- salto de página -->

**Escenario 1 (Round Robin, quantum 2).** Sin interrupciones el Gantt es `[0-2s: P1] -> [2-4s: P2] -> [4-6s: P3] -> [6-8s: P1] -> [8-9s: P2] -> [9-10s: P1]`. Si se pausa en *t* = 3 y se cambia a SRTF, el resultado es `[0-2s: P1] -> [2-5s: P2] -> [5-7s: P3] -> [7-10s: P1]`; ambos casos están cubiertos por pruebas automáticas.

| Proceso | Llegada | Ráfaga | Prioridad | Fin | TAT | WT | RT |
|:--------|:-------:|:------:|:---------:|:---:|:---:|:--:|:--:|
| P1 | 0 | 5 | 2 | 10 | 10 | 5 | 0 |
| P2 | 0 | 3 | 1 | 9 | 9 | 6 | 2 |
| P3 | 0 | 2 | 3 | 6 | 6 | 4 | 4 |
| **Promedio** | | | | | **8,33** | **5,00** | **2,00** |

# 6. Gestión de memoria: MMU con paginación bajo demanda

## 6.1 Parámetros de la memoria

| Parámetro | Valor | Constante (`memory_config.hpp`) |
|-------------------------------------|-----------------|----------------------------|
| Capacidad de la memoria principal | 64 KB | `kRamSizeKb` |
| Tamaño de página y de marco | 8 KB | `kPageSizeKb` |
| Marcos físicos | 8 (del 0 al 7) | `kFrameCount` = 64 / 8 |
| Conjunto residente por proceso | 3 marcos | `kResidentSetLimit` |
| Algoritmo de reemplazo inicial | FIFO | `kDefaultReplacement` |

Ningún otro archivo repite estos números. Las páginas lógicas de un proceso se calculan con la fórmula del enunciado, `total_paginas = ceil(tam_kb / 8.0)`, escrita con enteros en `pagesForSize()`: `(tam_kb + 7) / 8`. Así, 32 KB son 4 páginas, 40 KB son 5 y 33 KB también son 5.

## 6.2 Estructuras de datos y vínculo con el PCB

![Estructuras de la MMU en el Escenario 1, con el reloj en pausa en el Tick 3. El PCB y la entrada de la MMU se encuentran por el mismo PID; cada página presente apunta a su marco y cada marco ocupado guarda a qué proceso y a qué página pertenece.](img/estructuras_memoria.png){width=100%}

**Memoria principal.** La RAM es un arreglo fijo, `FrameTable = std::array<Frame, 8>`. Cada `Frame` guarda dos enteros: `pid`, el proceso dueño de la página cargada, y `page`, la página lógica de ese proceso. Un marco está FREE cuando `pid` vale `kNoOwner` (0); no hace falta un tercer campo porque los PID empiezan en 1.

**Tabla de páginas.** `PageTable` es un `std::vector<PageTableEntry>` con una entrada por página lógica. Cada entrada tiene:

| Campo de `PageTableEntry` | Significado |
|-----------------------------|----------------------------------------------------------|
| `present` | Bit de presencia (P): 1 si la página está en RAM |
| `frame` | Marco físico que la contiene (−1 si P = 0) |
| `loadTick` | Tick en que se cargó: lo que compara FIFO |
| `lastUseTick` | Tick de su última referencia: lo que compara LRU |

La tabla solo cambia con tres operaciones: `load` (carga la página en un marco), `touch` (anota un uso) y `unload` (la saca de RAM). Cada una comprueba sus precondiciones, de modo que no puede quedar una página presente sin marco ni un contador de páginas residentes desfasado.

**Entrada de la MMU por proceso.** `ProcessMemory` reúne lo que la MMU sabe de un proceso: `sizeKb`, su `pageTable`, la secuencia `references` (una página por tick de ráfaga) y sus contadores `hits` y `faults`. El `MemoryManager` las guarda en `std::map<int, ProcessMemory> processes_`, cuya clave es el **PID**.

**Vínculo con el PCB.** El PCB no tiene campos de memoria ni punteros a la MMU, y la MMU no incluye `pcb.hpp`. Lo único que comparten es el PID:

- Al crear un proceso, `Simulation::registerProcess` pide el PCB a `ProcessTable` (que asigna el PID) y de inmediato llama a `mmu_.registerProcess(pid, tam_kb, burst)`.
- Para consultar, `Kernel::processMemory(pid)` busca con el mismo PID en las dos estructuras: `table().find(pid)` y `memory().find(pid)`.
- La MMU no guarda por dónde va cada proceso en su secuencia. Ese dato ya está en el PCB: el índice de la referencia que toca es `executedTime()` = ráfaga inicial − ráfaga restante, y `Simulation` se lo pasa en cada tick. No hay un cursor duplicado que pueda desincronizarse.

La relación entre páginas y marcos se guarda en los dos sentidos: de la página al marco (`PageTableEntry::frame`) y del marco a la página (`Frame::pid` y `Frame::page`). El segundo sentido permite imprimir `mem` y recorrer los candidatos a víctima sin leer todas las tablas.

## 6.3 Secuencia de referencias

Al registrar un proceso, la MMU genera `burst` números enteros entre 0 y `total_paginas − 1`. Usa `std::mt19937` y toma `rng() % total_paginas`. No se usó `std::uniform_int_distribution` porque su resultado depende de la biblioteca estándar: con la misma semilla daría secuencias distintas en Linux (libstdc++) y en macOS (libc++), mientras que la salida de `mt19937` está fijada por el estándar de C++.

Por defecto la semilla sale de `std::random_device`, así que cada ejecución produce secuencias distintas. La variable de entorno `SIM_SEED=<n>` la fija, lo que permite repetir una corrida exacta en las pruebas, en la defensa y en las figuras de este informe.

## 6.4 El acceso a memoria dentro del tick

En `Simulation::step()`, el proceso que tiene la CPU primero referencia su página y después consume la ráfaga:

```cpp
// 2) MMU, antes de consumir la ráfaga. La MMU solo recibe el PID.
mmu_.access(current->pid, current->executedTime(), nextTickNumber());
// 3) El proceso en ejecución consume una unidad de ráfaga.
--current->burstRemaining;
```

Los ticks de memoria se numeran desde 1, como en el enunciado: el **Tick N** es el intervalo [N−1, N) del diagrama de Gantt (`nextTickNumber()` devuelve `clock_ + 1`). Por eso, al pausar en *t* = 3 ya se resolvieron las referencias de los Ticks 1, 2 y 3.

`MemoryManager::access(pid, índice, tick)` hace lo siguiente:

1. Toma la página que toca: `references[índice]`.
2. Consulta el bit de presencia en la tabla de páginas del proceso.
3. **Page hit** (P = 1): anota el tick como último uso (`touch`).
4. **Page fault** (P = 0), con tres casos:
    - el proceso ocupa menos de 3 marcos y hay alguno FREE: se le asigna el marco FREE de menor número;
    - el proceso ya ocupa sus 3 marcos (**cuota llena**): el algoritmo activo elige una víctima entre sus propias páginas y la página nueva hereda el marco de la víctima;
    - no queda ningún marco FREE aunque el proceso tenga cuota (**RAM llena**): sección 6.6.
5. Registra un `MemoryEvent` en el historial y actualiza los contadores globales y los del proceso.

Un tick ocioso no genera referencias. Un proceso desalojado o bloqueado conserva sus marcos y su tabla. Cuando la ráfaga llega a cero, `mmu_.release(pid)` devuelve sus marcos a FREE en ese mismo tick; la entrada del proceso se conserva, con todas sus páginas en P = 0, para que `pagetable` siga mostrando su secuencia y sus contadores.

## 6.5 Algoritmos de reemplazo: FIFO y LRU

El reemplazo es **local**: los candidatos son las páginas del proceso que falla. Los dos algoritmos comparten una sola función, `selectVictimFrame`, y solo se diferencian en la marca de tiempo que comparan:

```cpp
// FIFO mira cuándo ENTRÓ la página; LRU, cuándo se USÓ por última vez.
const long key = policy_ == ReplacementKind::FIFO ? entry.loadTick : entry.lastUseTick;
if (victimFrame == kNoFrame || key < victimKey) {  // el tick más antiguo pierde
    victimFrame = frameIndex;
    victimKey = key;
}
```

- **FIFO** expulsa la página con el `loadTick` más antiguo: la que lleva más tiempo en RAM, se haya usado o no.
- **LRU** expulsa la página con el `lastUseTick` más antiguo: la que lleva más tiempo sin ser referenciada.

No hay empates, porque en cada tick se resuelve una sola referencia y dos páginas nunca comparten tick de carga ni de uso. Las dos marcas se mantienen siempre, cualquiera sea el algoritmo activo; por eso `set_repl` puede cambiarlo en caliente y el siguiente fallo ya decide con información exacta, sin reiniciar nada.

**Ejemplo.** En el Escenario 2 con `SIM_SEED=114`, la secuencia de Job_Alpha es `[1, 4, 0, 1, 2, 4]`. Al llegar al Tick 9 pide la página 2 y sus tres marcos están ocupados:

| Página en RAM | Marco | Tick de carga | Último uso |
|:-------------:|:-----:|:-------------:|:----------:|
| 1 | 0 | 1 | 8 |
| 4 | 1 | 6 | 6 |
| 0 | 2 | 7 | 7 |

FIFO expulsa la página 1, la más antigua en RAM, aunque se acaba de usar en el Tick 8. LRU expulsa la página 4, la que lleva más tiempo sin usarse. El simulador hace exactamente eso: con LRU imprime `Sale Pág 4 (Marco 1), Entra Pág 2` y, repitiendo la corrida con la misma semilla y FIFO, `Sale Pág 1 (Marco 0), Entra Pág 2`.

En esta secuencia concreta LRU termina con un fallo más que FIFO (11 frente a 10): en el Tick 10 Job_Alpha pide la página 4, que LRU acababa de expulsar. LRU acierta cuando el pasado reciente predice el futuro, y una secuencia aleatoria no tiene localidad de referencia; con secuencias al azar ninguno de los dos algoritmos es mejor de forma sistemática.

## 6.6 Memoria llena: un caso que el enunciado no define

Con 8 marcos y hasta 3 por proceso, tres procesos con el conjunto residente completo necesitarían 9 marcos. Puede pasar, entonces, que un proceso falle con cuota disponible y no quede ningún marco FREE. El enunciado solo define el reemplazo por cuota llena, así que se tomó esta decisión:

| Situación del proceso que falla | Qué hace la MMU | Texto en `pagefaults` |
|-----------------------------------|-----------------------------------|--------------------------------|
| Tiene al menos una página en RAM | Reemplazo local: cede una de sus propias páginas, elegida por el algoritmo activo | `PAGE FAULT (RAM llena) -> REEMPLAZO FIFO: Sale Pág X (Marco M), Entra Pág Y` |
| No tiene ninguna página en RAM | El algoritmo activo elige la víctima entre los 8 marcos | `PAGE FAULT (RAM llena) -> REEMPLAZO GLOBAL FIFO: Sale Pág X del PID P (Marco M), Entra Pág Y` |

La alternativa era bloquear al proceso hasta que se liberara un marco. Se descartó porque cambiaría el diagrama de Gantt y las métricas de la Fase I y porque varios procesos podrían quedar esperándose entre sí. Con la regla elegida se mantiene que cada tick de CPU resuelve exactamente una referencia.

## 6.7 Límites e interpretaciones del enunciado

- **Tamaño del proceso.** `tam_kb` debe estar entre 1 y 1024 KB (128 páginas). Con paginación bajo demanda un proceso puede ser mayor que la RAM; el tope solo evita tablas de páginas absurdas ante un valor como 2147483647.
- **Ráfaga.** Como máximo 100 000 ticks, porque la secuencia de referencias guarda un entero por tick.
- **Historial.** `pagefaults` conserva las últimas 5000 referencias. Si hubo más, lo avisa; el resumen cuenta todas.
- **Páginas al crear.** La tabla de comandos del enunciado dice que `create` registra «8 páginas con bit de presencia en 0», pero su propia fórmula y su ejemplo (32 KB, 4 páginas) indican `ceil(tam_kb / 8)`. Se siguió la fórmula.
- **`tam_kb` obligatorio.** `create` y `load` exigen el tamaño: una traza de cuatro columnas de la Fase I se rechaza con un error que indica el formato de cinco columnas.
- **Columna «Info» de `pagetable`.** Con FIFO muestra `Tick carga: N`; con LRU, `Último uso: N (carga: M)`.

# 7. Shell interactiva y validación de entradas

El Hilo CLI separa cada línea en palabras (admite comillas dobles para rutas con espacios), busca el comando en una tabla que define cuántos parámetros acepta y su sintaxis de uso, y valida cada valor antes de tocar el `Kernel`. Los enteros se interpretan de forma estricta: se rechazan `"abc"`, `"2.5"`, `"5x"` o valores que no caben en un `int`. Ningún error detiene la simulación; además, cada comando se ejecuta dentro de un `try/catch` como red de seguridad. `help` se genera desde la misma tabla: muestra la sintaxis de cada comando y, en los que llevan parámetros, un ejemplo listo para copiar (una prueba verifica que todos los ejemplos se ejecutan sin errores de sintaxis ni de tipo).

| Categoría | Cuándo se produce | Ejemplo |
|-----------------------|----------------------------------------------|---------------------------|
| `[ERROR DE SINTAXIS]` | Faltan o sobran parámetros; comillas sin cerrar | `create Proceso_A`, `ps extra` |
| `[ERROR DE TIPO]` | Se esperaba un entero | `pcb abc`, `create P1 cinco` |
| `[ERROR DE PARAMETRO]` | Valor fuera de rango, algoritmo desconocido, PID inexistente | `set_sched FIFO`, `set_speed 10`, `pcb 99` |
| `[ERROR DE ARCHIVO]` / `[ERROR DE FORMATO]` | La traza no existe o tiene líneas inválidas (se informan todas con su número de línea y no se carga nada) | `load no_existe.txt` |
| `[ERROR]` | Comando no reconocido (sugiere el correcto si solo difiere en mayúsculas) | `fork`, `PS` |

**Comandos de la Fase II.** `create <nombre> <burst_time> <tam_kb> [prioridad]` y las trazas de `load` (`NOMBRE, BURST_TIME, PRIORIDAD, ARRIVAL_TIME, TAM_KB`) reciben el tamaño del proceso. Se agregan cuatro comandos:

| Comando | Qué hace |
|----------------------|--------------------------------------------------------------------|
| `set_repl <algoritmo>` | Cambia el algoritmo de reemplazo (`FIFO` o `LRU`), también con el motor en marcha |
| `mem` | Mapa de la RAM: qué PID y qué página ocupa cada uno de los 8 marcos, y el porcentaje de ocupación |
| `pagetable <PID>` | Tabla de páginas del proceso (marco, bit de presencia, ticks), su secuencia de referencias y sus contadores |
| `pagefaults` | Historial de referencias (hit, fault o reemplazo con su víctima) y el resumen de hits y faults |

Se validan igual que los de la Fase I. Algunos ejemplos reales:

| Entrada | Respuesta |
|----------------------|--------------------------------------------------------------------|
| `create P1 5` | `[ERROR DE SINTAXIS]: Parámetros insuficientes.` y la sintaxis correcta |
| `create P1 5 abc` | `[ERROR DE TIPO]: El tam_kb debe ser un número entero de KB.` |
| `create P1 5 0` | `[ERROR DE PARAMETRO]: El tam_kb debe ser un entero mayor que 0.` |
| `pagetable 99` | `[ERROR DE PARAMETRO]: No existe un proceso con PID 99.` |
| `set_repl lru` | `[ERROR DE PARAMETRO]: Algoritmo de reemplazo no reconocido.` y la sugerencia de escribir `LRU` |
| `set_repl RR`, `set_sched FIFO` | Error de parámetro y la sugerencia del comando correcto (`set_sched RR`, `set_repl FIFO`) |

`workloads/workload_errores.txt` tiene diez líneas inválidas a propósito, entre ellas una traza de cuatro columnas, un `TAM_KB` de 0, uno no numérico y uno de 99999: `load` informa las diez con su número de línea y no carga ningún proceso.

`load` acepta la ruta tal como la escribe el enunciado: si `load workload_test.txt` no encuentra el archivo en el directorio actual, lo busca en `workloads/` y lo informa con una línea `[INFO]`. Las rutas explícitas y los errores de archivo no cambian.

Al copiar y pegar desde un PDF o un procesador de texto se cuelan caracteres invisibles (el propio enunciado trae U+200B al final de las líneas de `workload_test.txt`); la shell y `load` los limpian antes de validar. Ctrl+C (SIGINT) no cierra la simulación: un manejador instalado con `sigaction` y `SA_RESTART` avisa que se sale con `exit`, y la lectura de la consola continúa. Además de la red de seguridad de cada comando, el hilo motor y la ventana gráfica atrapan cualquier excepción, de modo que un fallo inesperado se informa sin terminar el proceso.

Si la entrada estándar no es una terminal, la shell repite cada comando en la salida, de modo que una sesión guionizada produce una transcripción legible. Al llegar al fin de la entrada sin `exit`, el sistema se cierra igual de forma ordenada.

# 8. Pruebas y verificación

| Verificación | Cómo se ejecuta | Resultado |
|---------------------------------------------|------------------------------|--------------------|
| 185 pruebas unitarias. Fase I: PCB, parser, RR —incluidos sus casos borde de quantum—, SRTF —incluidos los ejemplos de Silberschatz, p. 145, y Stallings, fig. 8.5—, envejecimiento, Gantt, métricas, Kernel con hilos, CLI y sus ejemplos de `help`, lotes, bloqueo, interfaz gráfica, entradas hostiles. Fase II: tabla de páginas, tabla de marcos, secuencias, FIFO, LRU, memoria llena, MMU dentro del tick, formato de `mem`, `pagetable` y `pagefaults`, comandos de memoria y vista de memoria | `make test` | 185/185 |
| 13 escenarios contra el ejecutable real. Fase I: Escenarios 1 y 2, robustez de la CLI, bloqueo y cierre, carga mixta, inanición y envejecimiento, entradas extremas y Ctrl+C. Fase II: Escenario 1 (RR y FIFO), Escenario 2 (SRTF y LRU), robustez con la RAM saturada y un proceso bloqueado que conserva sus marcos de RAM (escenario 10, de Roberto Ferrer) | `make e2e` | 13/13 |
| Pruebas manuales de la Fase II, de Samantha Castro: Escenarios 1 y 2 ejecutados en su equipo con la semilla 802 y calculados a mano tick a tick, y un tercer escenario con la RAM llena (`docs/pruebas_manuales_fase2.md`) | Sesión interactiva, cálculo a mano y `verificar_memoria.py` | Coinciden |
| Condiciones de carrera | `make tsan` (ThreadSanitizer, unitarias + escenarios), en la integración continua | Sin reportes |
| Fugas de memoria | Valgrind en Linux sobre el Escenario 2 de cada fase (en la Fase II, con cambio de algoritmo en caliente y un proceso de 1024 KB) | 0 bytes en uso al salir, 0 errores |
| Portabilidad y advertencias | g++ 13 y clang++ con `-Wall -Wextra -Wpedantic -Wshadow`; Makefile y CMake; `make e2e` en Linux y en macOS (bash 3.2) | Sin advertencias |
| Interfaz gráfica (bonus) | `make gui-check`: abre la ventana real en la vista de planificación y en la de memoria, guarda una captura de cada una y cierra con `exit`; en la CI, sobre Linux con una pantalla virtual | Ventana, capturas y cierre correctos |
| Integración continua | GitHub Actions en cada pull request y en cada push a `dev` y `main` | Compila, prueba, TSan, escenarios e interfaz gráfica |


## 8.1 Cómo se verifica una secuencia aleatoria

Las secuencias de referencias son aleatorias, así que no basta comparar la salida con un texto fijo. La paginación se comprueba con tres implementaciones que no comparten código:

1. **La MMU** (`memory_manager.cpp`), que decide con marcas de tiempo.
2. **Un oráculo dentro de las pruebas unitarias** (`tests/test_mmu_motor.cpp`), que modela cada conjunto residente con listas ordenadas y se compara con la MMU referencia por referencia, con varias semillas y con RR y SRTF.
3. **Un verificador en Python** (`tests/e2e/verificar_memoria.py`), que solo lee la transcripción de una sesión: toma las secuencias de `pagetable` y el Gantt, recalcula desde cero hits, faults, marcos y víctimas, y compara línea por línea con `pagefaults`. Los escenarios lo ejecutan sobre corridas sin semilla, y uno comprueba además que rechaza una traza de LRU presentada como FIFO.

Con `SIM_SEED` las secuencias quedan fijas y los escenarios comparan también las líneas exactas, calculadas a mano en las tablas que siguen. El texto de las figuras de consola es la salida del ejecutable; las genera `docs/generar_capturas.py`, que ejecuta el simulador con los comandos de cada escenario.

## 8.2 Escenario 1 de la Fase II: creación manual, Round Robin y FIFO

Comandos: `set_sched RR 2`, `create Proc_A 5 32 1`, `create Proc_B 3 16 2`, `pagetable 1`, `pagetable 2`, `start`, `pause` en el Tick 3, `mem`, `pagetable 1`, `start` y, al terminar, `mem` y `pagefaults`. Con `SIM_SEED=3` las secuencias son `[2, 0, 1, 3, 0]` para Proc_A y `[0, 0, 1]` para Proc_B.

![Escenario 1: al crear los procesos, sus tablas de páginas tienen todas las entradas con bit de presencia 0 y ya muestran la secuencia generada.](img/consola_esc1_tablas.png){width=100%}

<!-- salto de página -->

El Gantt es `[0-2s: Proc_A] -> [2-4s: Proc_B] -> [4-6s: Proc_A] -> [6-7s: Proc_B] -> [7-8s: Proc_A]`. Cálculo a mano, tick a tick:

| Tick | En CPU | Pide | Resultado | Proc_A (página:marco) | Proc_B (página:marco) |
|:----:|:------:|:----:|-----------------------------------|----------------------|----------------------|
| 1 | Proc_A | 2 | Fault: marco 0 | 2:0 | — |
| 2 | Proc_A | 0 | Fault: marco 1 | 2:0, 0:1 | — |
| 3 | Proc_B | 0 | Fault: marco 2 | 2:0, 0:1 | 0:2 |
| 4 | Proc_B | 0 | Hit en el marco 2 | 2:0, 0:1 | 0:2 |
| 5 | Proc_A | 1 | Fault: marco 3 | 2:0, 0:1, 1:3 | 0:2 |
| 6 | Proc_A | 3 | Fault con cuota llena: FIFO saca la página 2 (cargada en el Tick 1) | 3:0, 0:1, 1:3 | 0:2 |
| 7 | Proc_B | 1 | Fault: marco 4. Proc_B termina y libera los marcos 2 y 4 | 3:0, 0:1, 1:3 | — |
| 8 | Proc_A | 0 | Hit en el marco 1. Proc_A termina y libera sus marcos | — | — |

Total: 8 referencias, 2 hits (25,0 %), 6 faults (75,0 %) y 1 reemplazo. Coincide con la salida del simulador.

![Escenario 1: con el reloj en pausa en el Tick 3, `mem` muestra tres marcos ocupados y `pagetable 1` las dos páginas de Proc_A ya cargadas, con su marco y su tick de carga.](img/consola_esc1_tick3.png){width=100%}

![Escenario 1: al terminar, los 8 marcos vuelven a FREE y `pagefaults` lista las 8 referencias, con el reemplazo FIFO del Tick 6.](img/consola_esc1_final.png){width=100%}

![Escenario 1 en la vista de memoria de la interfaz gráfica, en pausa tras el Tick 6: el marco 0 acaba de recibir la página 3 por reemplazo FIFO y la próxima víctima de Proc_A sería la página 0, la más antigua en RAM.](img/gui_memoria_fifo.png){width=92%}

## 8.3 Escenario 2 de la Fase II: carga por lotes, SRTF y LRU

Comandos: `set_repl LRU`, `set_sched SRTF`, `load prueba_mem.txt`, `start`. La traza es la del enunciado: Job_Alpha (ráfaga 6, prioridad 1, llegada 0, 40 KB), Job_Beta (4, 2, 1, 24 KB) y Job_Gamma (5, 1, 2, 32 KB). Con `SIM_SEED=114` las secuencias son `[1, 4, 0, 1, 2, 4]`, `[2, 2, 1, 1]` y `[2, 3, 1, 2, 0]`.

![Escenario 2: `load` informa el tamaño y las páginas de cada proceso; la tabla de Job_Alpha tiene 5 páginas (40 KB).](img/consola_esc2_carga.png){width=100%}

El Gantt es `[0-1s: Job_Alpha] -> [1-5s: Job_Beta] -> [5-10s: Job_Alpha] -> [10-15s: Job_Gamma]`: Job_Beta desaloja a Job_Alpha en *t* = 1 y, en *t* = 5, Job_Alpha y Job_Gamma empatan en ráfaga restante y prioridad, y gana Job_Alpha por haber llegado antes. Hay tres reemplazos; en cada uno LRU expulsa la página de último uso más antiguo:

| Tick | Proceso | Pide | Páginas en RAM (último uso) | Víctima LRU | FIFO habría expulsado |
|:----:|:---------:|:----:|------------------------------|:-----------:|:---------------------:|
| 9 | Job_Alpha | 2 | 1 (Tick 8), 4 (Tick 6), 0 (Tick 7) | Página 4 | Página 1 (cargada en el Tick 1) |
| 10 | Job_Alpha | 4 | 1 (Tick 8), 2 (Tick 9), 0 (Tick 7) | Página 0 | — (con FIFO es un hit) |
| 15 | Job_Gamma | 0 | 2 (Tick 14), 3 (Tick 12), 1 (Tick 13) | Página 3 | Página 2 (cargada en el Tick 11) |

En el Tick 15 se ve bien la diferencia: FIFO habría expulsado la página 2 solo por ser la más antigua, aunque se acababa de usar en el Tick 14; LRU la conserva. Total con LRU: 15 referencias, 4 hits (26,7 %), 11 faults (73,3 %) y 3 reemplazos. El escenario automático repite la corrida con FIFO y comprueba que las víctimas de los Ticks 9 y 15 cambian.

![Escenario 2: Gantt, historial completo con los tres reemplazos LRU, resumen y mapa de memoria con los 8 marcos FREE al terminar.](img/consola_esc2_final.png){width=100%}

![Escenario 2 en la vista de memoria, en pausa tras el Tick 9: LRU acaba de expulsar la página 4 del marco 1 y marca como próxima víctima la página 0 (último uso en el Tick 7), que es la que sale en el Tick 10.](img/gui_memoria_lru.png){width=92%}

# 9. Gestión del proyecto

El repositorio usa la rama `main` para la versión de entrega, la rama `dev` para la integración y una rama `feature/*` por issue. Cada módulo se integró a `dev` mediante un pull request que cierra su issue y pasa la integración continua; `main` recibió `dev` con el PR #46, una vez aprobada la versión, y está publicada como `v1.0-fase1`. Los issues están etiquetados por módulo y por responsable, agrupados en el hito *Fase 1*, y el tablero Kanban de GitHub Projects los organiza en las columnas **Por hacer**, **Haciendo** y **Hecho**.

| Responsable | Issues |
|------------------|---------------------------------------------------------------------------|
| Roberto Ferrer | Estructura y compilación con CI · Arquitectura concurrente (hilos y mutex) · Motor de scheduling con Round Robin · Bloqueo de procesos · Aporte individual: casos borde de Round Robin (#29) |
| Mario Sánchez | PCB y tabla de procesos · SRTF apropiativo y cambio en caliente · Diagrama de Gantt y métricas · Carga por lotes · Aporte individual: inanición y envejecimiento en SRTF (#30), `make e2e` en macOS (#32), `load` como en el enunciado (#35), formato exacto de `ps` (#37), interfaz gráfica (bonus, #14) |
| Samantha Castro | Parser y validación estricta · Comandos de la CLI · Pruebas de los escenarios · Documentación e informe · Aporte individual: escenario de carga mixta, ejemplos en `help` y cierre de la documentación (#31) |

**Fase II.** Se trabajó con el mismo flujo: un issue por módulo, una rama por issue y un pull request hacia `dev` que pasa la integración continua antes de fusionarse. Los ocho issues están en el hito *Fase 2 — Entrega 16/12/2026*, etiquetados por módulo (`módulo: memoria`, `pruebas`, `documentación`) y asignados a Mario Sánchez.

| Issue | Módulo | Rama | PR |
|:-----:|--------------------------------------------------|---------------------------------|:---:|
| #52 | Memoria física paginada, tablas de páginas y secuencia de referencias | `feature/mmu-estructuras` | #60 |
| #53 | Paginación bajo demanda y reemplazo local (FIFO y LRU) | `feature/mmu-reemplazo-fifo-lru` | #61 |
| #54 | La MMU en cada tick del motor; `create` y `load` con `tam_kb` | `feature/mmu-motor-create-load` | #62 |
| #55 | Comandos `set_repl`, `mem`, `pagetable` y `pagefaults` | `feature/cli-comandos-memoria` | #63 |
| #56 | Escenarios de prueba de la Fase II y verificador independiente | `feature/e2e-fase2` | #64 |
| #57 | Bonus: vista de memoria en la interfaz gráfica | `feature/gui-memoria` | #65 |
| #58 | Informe técnico y README de la Fase II | `docs/informe-fase2` | #66 |
| #59 | Entrega: integrar `dev` en `main` | — | — |

**Aportes de Roberto Ferrer y Samantha Castro.** Después de la versión `v2.0-fase2` se abrieron cuatro issues más en el mismo hito. Cada integrante trabajó en su rama, con su cuenta, y abrió un pull request hacia `dev`:

| Issue | Aporte | Responsable | PR |
|:-----:|--------------------------------------------------------------|------------------|:---:|
| #68 | Anexo B al día con la Fase II: instalación de la interfaz gráfica probada en Linux Mint, con su captura | Roberto Ferrer | #73 |
| #69 | Escenario automático: un proceso bloqueado conserva sus marcos de RAM | Roberto Ferrer | #73 |
| #70 | Prueba manual de los Escenarios 1 y 2, con capturas reales y cálculo a mano | Samantha Castro | #72 |
| #71 | Traza `workloads/memoria_llena.txt` y su prueba manual | Samantha Castro | #72 |

# 10. Referencias bibliográficas

1. Silberschatz, A., Galvin, P. B. y Gagne, G. (2006). *Fundamentos de sistemas operativos* (7.ª ed.). McGraw-Hill. Capítulos 3 a 7 (gestión de procesos: procesos, hebras, planificación de la CPU, sincronización e interbloqueos); §5.3.2–5.3.3, pp. 145–146 (SRTF, prioridades, inanición y envejecimiento). Capítulos 8 y 9 (memoria principal y memoria virtual: paginación, paginación bajo demanda y sustitución de páginas FIFO y LRU).
2. Tanenbaum, A. S. (2009). *Sistemas operativos modernos* (3.ª ed.). Pearson Educación. Capítulo 2 (procesos e hilos); §2.4 (planificación), p. 154 (menor tiempo restante a continuación). Capítulo 3 (administración de memoria: memoria virtual, paginación y algoritmos de reemplazo de páginas).
3. Stallings, W. (1997). *Sistemas operativos* (2.ª ed.). Prentice Hall. Capítulos 3 (descripción y control de procesos), 4–5 (concurrencia: exclusión mutua, sincronización, interbloqueo e inanición) y 8 (planificación de monoprocesadores; figura 8.5, p. 354; SRT, p. 360). Capítulos 6 y 7 (gestión de memoria y memoria virtual: paginación, conjunto residente y políticas de reemplazo).
4. Arpaci-Dusseau, R. H. y Arpaci-Dusseau, A. C. (2018). *Operating Systems: Three Easy Pieces*. Arpaci-Dusseau Books. Capítulos 7–8 (planificación), 18–22 (paginación, memoria virtual y políticas de reemplazo) y 26–30 (concurrencia, cerrojos y variables de condición).
5. Butenhof, D. R. (1997). *Programming with POSIX Threads*. Addison-Wesley.
6. Kerrisk, M. (2010). *The Linux Programming Interface*. No Starch Press. Capítulos 29–33 (hilos POSIX).
7. IEEE y The Open Group (2018). *IEEE Std 1003.1-2017 (POSIX.1-2017)*: `pthread_create`, `pthread_join`, `pthread_mutex_lock`, `pthread_cond_wait`, `usleep`.

Las referencias 1 a 3 son las ediciones de la bibliografía del curso (aula virtual, módulo 7).

# Anexo A. Declaración del uso de Inteligencia Artificial

**Herramienta utilizada.** Claude (Anthropic), modelo Claude Opus 5.5, usado desde claude.ai en modo agente, con acceso a una terminal Linux y al repositorio de GitHub del equipo.

**Forma de uso.** La herramienta actuó como asistente de desarrollo e implementación. A partir del enunciado (PDF adjunto) y de las instrucciones del equipo, generó el código fuente, las pruebas automatizadas, este informe y la organización del repositorio: ramas, issues, pull requests y tablero. El equipo indicó sus integrantes y el flujo de trabajo en GitHub (rama `main`, rama `dev` y ramas `feature/*` integradas mediante pull requests); la herramienta propuso la división en módulos y la asignación de issues.

**Prompt principal** (redactado de forma ordenada a partir del mensaje original, con el mismo contenido; acompañado del enunciado en PDF):

> Crea el repositorio en GitHub, desarrolla el proyecto descrito en el enunciado adjunto y súbelo. En GitHub Projects, arma un tablero con las columnas «Por hacer», «Haciendo» y «Completado». Crea los issues necesarios y asígnalos entre Mario Sánchez, Roberto Ferrer y Samantha Castro. Todo el código debe entrar mediante pull requests. Trabaja con tres tipos de ramas: `main`, `dev` y ramas `feature/*`, donde se desarrolla el código. Los pull requests van hacia `dev`; por ahora no se integra nada en `main`.

**Validación realizada durante el desarrollo.** Los resultados se contrastaron con cálculos manuales y con las salidas esperadas del enunciado mediante pruebas unitarias deterministas y escenarios ejecutados contra el binario real (66 y 5 en la primera versión; 93 y 8 al cierre de la Fase I, ver §8); se verificó la ausencia de condiciones de carrera con ThreadSanitizer y la ausencia de fugas con Valgrind, y se compiló sin advertencias con g++ y clang++.
Cada pull request ejecuta esta batería en GitHub Actions.

**Uso en el aporte individual de Mario Sánchez** (issues #30, #32, #35, #37 y el bonus #14). La misma herramienta, en modo agente desde Visual Studio Code (Claude Code), con acceso al repositorio local, a GitHub, al enunciado y a la bibliografía del curso. Prompt principal (resumen): analizar el issue asignado a Mario; auditar el repositorio y GitHub frente al enunciado y a la metodología de los libros del módulo 7; e implementar el aporte con el flujo de ramas y pull requests hacia `dev`. La herramienta propuso e implementó el envejecimiento, la traza de inanición, las pruebas y la documentación, y detectó los problemas que dieron origen a #32, #35 y #37. En un segundo prompt se le pidió la interfaz gráfica del bonus: la diseñó e implementó con raylib y la validó con capturas de la ventana real, pruebas unitarias de los cálculos de la vista y una prueba automática de la ventana en macOS y en Linux. Los commits se registraron con la cuenta de Mario Sánchez; el uso de la herramienta se declara en este anexo. Validación: los dos diagramas de Gantt de la traza se calcularon a mano (tabla tick a tick en el README) y se contrastaron con el simulador; las pruebas reproducen los ejemplos de Silberschatz (p. 145) y de Stallings (figura 8.5); `make test`, `make e2e` y la integración continua (ThreadSanitizer y CMake) quedaron en verde.

**Uso en el aporte individual de Roberto Ferrer** (issue #29, PR #42). La misma herramienta, desde la aplicación de escritorio de Claude, con acceso a una copia local del repositorio y a GitHub. Prompt principal (resumen): preparar en la rama `feature/rr-casos-borde` las pruebas de casos borde de Round Robin —quantum 1 y quantum mayor que todas las ráfagas—, explicarlas para la defensa y dejarlas listas para revisión. La herramienta escribió las dos pruebas en `tests/test_round_robin.cpp`, comprobó en una copia aparte que fallan si se altera el quantum, registró el commit con la cuenta de Roberto Ferrer (con la línea `Co-Authored-By: Claude`) y abrió el PR #42; Roberto revisó el resultado y autorizó su fusión. En la misma sesión, la herramienta compiló y probó los PR #33 a #41 y redactó las revisiones que Roberto publicó con su cuenta después de leerlas. Validación: `make test` y `make e2e` en verde y la integración continua del PR #42. Su segundo commit, la insignia de la integración continua en el README (PR #44), también lo preparó la herramienta a su pedido, con la misma línea `Co-Authored-By`.

**Uso en el aporte individual de Samantha Castro** (issue #31). La misma herramienta y la misma conversación de claude.ai del prompt principal. Prompt principal (resumen): preparar en local, sin subir nada al repositorio, todo lo pendiente del issue #31 para que Samantha lo suba con su cuenta. La herramienta calculó a mano el Gantt y las métricas de `workloads/carga_mixta.txt` con RR y SRTF, escribió el escenario `tests/e2e/escenario_5_carga_mixta.sh`, agregó a `help` un ejemplo por cada comando con parámetros —con dos pruebas: que los ejemplos aparezcan y que se ejecuten sin errores de sintaxis ni de tipo; se comprobó que fallan si un ejemplo se rompe— y redactó esta actualización final del README y del informe, incluida la declaración del aporte de Roberto. Los commits se registraron con la cuenta de Samantha Castro; el uso de la herramienta se declara en este anexo. Validación: los resultados del escenario coinciden con el cálculo a mano (tabla en el README); `make test` (93/93), `make e2e` (8/8), `make tsan` y CMake en verde.

**Uso en la Fase II** (issues #52 a #59, a cargo de Mario Sánchez).

*Herramienta.* Claude Code (Anthropic), modelo Claude Fable 5.2, en modo agente desde Visual Studio Code, con acceso al repositorio local, a la terminal y a GitHub mediante la CLI `gh` con la cuenta de Mario Sánchez.

*Forma de uso.* La herramienta actuó como asistente de desarrollo e implementación, no solo como tutor o depurador. A partir del enunciado de la Fase II analizó los requisitos, propuso la división en issues y escribió el código de la MMU, las pruebas, los escenarios, la vista de memoria de la interfaz gráfica y esta ampliación del informe. También creó las ramas, los issues y los pull requests, y los fusionó cuando la integración continua quedó en verde. Los commits se registraron con la cuenta de Mario Sánchez, sin línea de coautoría; el uso de la herramienta se declara en este anexo.

*Prompt principal* (redactado de forma ordenada a partir del mensaje original, con el mismo contenido; acompañado del enunciado en PDF):

> La Fase I ya está completa. Analiza todo el proyecto y el enunciado de la Fase II, e implementa la Fase II completa. Trabaja con GitHub: crea las ramas y las tarjetas del tablero, actualízalas a medida que avances y fusiona cada parte cuando la termines. Todo queda a mi nombre; la herramienta se declara en el anexo de uso de inteligencia artificial que pide el profesor.

*Cómo se validaron los resultados.*

- **Cálculo a mano.** Los dos escenarios del enunciado se resolvieron tick a tick (tablas de las secciones 8.2 y 8.3) y se compararon con la salida del simulador.
- **Tres implementaciones independientes** de la paginación (sección 8.1): la MMU, un oráculo dentro de las pruebas unitarias y un verificador en Python que solo lee la transcripción.
- **Pruebas que deben fallar.** Se alteró el código a propósito para confirmar que las pruebas lo detectan: resolver la referencia después de consumir la ráfaga (37 pruebas fallaron), no liberar los marcos al terminar (8) y numerar los ticks desde 0 (5). Después se restauró el código.
- **Integración continua.** Cada pull request compila con g++ en Linux y ejecuta las pruebas unitarias, los escenarios, ThreadSanitizer y la prueba de la ventana gráfica.
- **Fugas de memoria.** Valgrind, en un contenedor Linux, sobre el Escenario 2 de la Fase II: 0 bytes en uso al salir y 0 errores.
- **Revisión visual.** La vista de memoria se revisó con capturas de la ventana real, en el tamaño por defecto y en el mínimo.

*Qué hubo que corregir o decidir.* El enunciado se contradice sobre cuántas páginas registra `create` y no define qué pasa cuando la RAM se llena; las dos decisiones están explicadas en las secciones 6.6 y 6.7. Las primeras pruebas que escribió la herramienta suponían un comportamiento del lector de trazas que no era el real, y se corrigieron contra el programa. En la vista de memoria se solapaban dos etiquetas y se indicaba una «próxima víctima» en procesos que ya no podían fallar; se detectó al revisar las capturas. ThreadSanitizer no funciona en el equipo de desarrollo (macOS con Apple clang 15), así que la ausencia de condiciones de carrera de la Fase II se comprobó solo en la integración continua, en Linux.

**Uso en los aportes de Roberto Ferrer y Samantha Castro a la Fase II** (issues #68 a #71). La misma herramienta, en la sesión de Mario Sánchez, propuso las cuatro tareas, creó los issues y preparó para cada integrante una guía paso a paso, el esqueleto del escenario 10 (la sesión de comandos y una comprobación de ejemplo) y las plantillas del documento de pruebas manuales.

Lo que hizo cada integrante, en su equipo y con su cuenta:

- **Samantha Castro** (PR #72): ejecutó los tres escenarios en macOS con la semilla 802, tomó las capturas, llenó las tablas del cálculo a mano a partir de la plantilla, redactó las observaciones y creó la traza `memoria_llena.txt`.
- **Roberto Ferrer** (PR #73): compiló y probó la interfaz gráfica de la Fase II en Linux Mint, tomó la captura, escribió el párrafo «Probado con la Fase II» del Anexo B y completó el escenario 10 a partir del esqueleto y de la guía (la descripción y las comprobaciones).

La herramienta revisó los dos pull requests: repitió la semilla 802 y comparó cada fila de las tablas de Samantha con el simulador, ejecutó el escenario de Roberto varias veces y comprobó que falla si se altera una comprobación. Las observaciones de esa revisión se publicaron en GitHub con la cuenta de Mario Sánchez. Dos correcciones las hizo la herramienta, también con la cuenta de Mario Sánchez: al traer `dev` a la rama de Roberto el informe había quedado con la versión de la Fase I y se restauró, y en el documento de Samantha se corrigieron los enlaces de tres capturas y un dato del Tick 8 del Escenario 1.

**Validación y apropiación por parte del equipo** (completar antes de la entrega):

- [ ] Cada integrante revisó el código de sus issues y puede explicarlo en la defensa individual.
- [ ] Se reprodujeron manualmente los Escenarios 1 y 2 y se compararon con el cálculo a mano del Gantt y las métricas.
- [x] Fase II: Samantha Castro reprodujo manualmente los Escenarios 1 y 2 y comparó el Gantt y cada referencia a memoria con su cálculo a mano (`docs/pruebas_manuales_fase2.md`).
- [x] Se registraron aquí los prompts adicionales usados durante la revisión, si los hubo.
- [x] Observaciones del equipo sobre los resultados aportados por la herramienta: el código generado compiló y pasó sus pruebas desde la primera versión, pero la revisión posterior contra el enunciado y en otra plataforma encontró detalles que esas pruebas no cubrían: `ps` usaba columnas de 8/16/14 caracteres y 65 guiones en lugar de 7/15/13 y 62 (corregido en el PR #38); `load workload_test.txt`, escrito tal cual como en el Escenario 2, fallaba porque la traza está en `workloads/` (PR #36); `make e2e` fallaba en macOS con bash 3.2 (PR #33); y la documentación afirmaba que el envejecimiento no altera el Gantt ni las métricas, cuando sí los altera (lo detectó la revisión de los PR y se corrigió en el #43). Conclusión: que las pruebas pasen no basta; hay que comparar cada salida con el enunciado y probar en más de una plataforma.

# Anexo B. Cómo instalar la librería de la interfaz gráfica

La interfaz gráfica usa la librería **raylib**. Para descargarla usamos **Homebrew**, un instalador de paquetes: con el comando `brew` se pueden instalar varias herramientas y librerías desde la terminal. Así lo hizo el equipo en macOS:

```bash
brew install raylib pkgconf      # descarga la librería raylib
make gui                         # compila el simulador con la interfaz
./simulador                      # y dentro de la shell: gui
```

Si Homebrew no está instalado, se instala una sola vez con el comando que aparece en su página, [brew.sh](https://brew.sh).

**En Windows** Homebrew no está disponible. El proyecto corre dentro de WSL, el Linux que viene con Windows (`wsl --install` en PowerShell como administrador). Allí el instalador que cumple el papel de `brew` es `apt`, y CMake descarga raylib por su cuenta:

```bash
sudo apt install build-essential cmake git libgl1-mesa-dev libgl1-mesa-dri \
    libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
git clone https://github.com/RobxrtoF/simulador-kernel-so.git && cd simulador-kernel-so
cmake -S . -B build-gui -DSIM_GUI=ON && cmake --build build-gui
./build-gui/simulador            # y dentro de la shell: gui
```

Para que la ventana se vea en Windows hace falta Windows 11 o Windows 10 actualizado.

**Probado con la Fase II.** El 16 de diciembre se siguieron estos pasos en Linux Mint 22.3 con la versión de la Fase II, y la ventana abrió sin problemas. La vista de memoria se abre con la pestaña **Memoria** o con la tecla `M`; con `F` y `L` se cambia entre FIFO y LRU.

![Vista de memoria de la interfaz gráfica en Linux Mint, con el Escenario 1 en pausa.](img/gui_memoria_prueba_instalacion.png){width=88%}
