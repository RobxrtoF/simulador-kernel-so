# Simulador de Kernel y Gestor de Procesos en Consola

[![CI](https://github.com/RobxrtoF/simulador-kernel-so/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/RobxrtoF/simulador-kernel-so/actions/workflows/ci.yml)

**Shell, Scheduling Engine & MMU** — Proyecto de Sistemas Operativos, Fases I y II · Universidad Católica Andrés Bello, Escuela de Ingeniería Informática · Cátedra Sistemas Operativos (Prof. Marcel J. Castro G.)

Simulador, en C++17, del núcleo ejecutor de un sistema operativo de bajo consumo. Dos hilos POSIX trabajan en paralelo sobre un estado compartido protegido con `pthread_mutex_t`:

- **Hilo CLI**: una shell interactiva que valida estrictamente cada comando y nunca se cae ante entradas inválidas.
- **Hilo Motor de Scheduling**: un reloj de CPU discreto (*clock ticks*) que planifica los procesos con **Round Robin** o **SRTF apropiativo**, intercambiables en caliente.

Incluye el ciclo de vida completo del proceso con su **PCB** (NEW → READY → RUNNING → BLOCKED → TERMINATED), **carga por lotes** de archivos de traza, **diagrama de Gantt** y **métricas reales** (espera, retorno, respuesta y uso de CPU).

La **Fase II** agrega la **gestión de memoria (MMU)**: 64 KB de RAM en 8 marcos de 8 KB, **paginación bajo demanda** con un conjunto residente de 3 marcos por proceso y reemplazo de páginas **FIFO** o **LRU**, también intercambiables en caliente. En cada tick, el proceso que tiene la CPU referencia una página de su secuencia antes de consumir la ráfaga. Ver [Gestión de memoria](#gestión-de-memoria-fase-ii).

Como bonus, el comando `gui` abre una **[interfaz gráfica](#interfaz-gráfica-bonus)** que muestra todo eso en tiempo real, con una vista para la planificación y otra para la memoria:

![Interfaz gráfica: procesos, CPU, cola de LISTOS, métricas y diagrama de Gantt en tiempo real](docs/img/gui_round_robin.png)

![Vista de memoria: los 8 marcos de RAM coloreados por proceso, la tabla de páginas y los reemplazos en vivo](docs/img/gui_memoria_lru.png)

## Requisitos

- Linux, WSL (Windows) o macOS.
- `g++` o `clang++` con soporte C++17 e hilos POSIX (`-pthread`).
- `make` (o CMake ≥ 3.16 como alternativa).

## Compilación y ejecución

```bash
make            # compila ./simulador
./simulador     # abre la shell interactiva
```

Otros objetivos:

```bash
make test       # 185 pruebas unitarias
make e2e        # 13 escenarios contra el ejecutable real (incluye los del enunciado de las dos fases)
make tsan       # todo lo anterior bajo ThreadSanitizer (detecta condiciones de carrera)
make gui        # ./simulador con la interfaz gráfica (bonus; requiere raylib, ver más abajo)
make clean
```

Con CMake:

```bash
cmake -S . -B build-cmake && cmake --build build-cmake
ctest --test-dir build-cmake --output-on-failure
./build-cmake/simulador
```

## Comandos de la shell

| Comando | Descripción |
|---------|-------------|
| `create <nombre> <burst_time> <tam_kb> [prioridad]` | Crea un proceso de `tam_kb` KB (prioridad 1–5, defecto 3), le asigna un PID autoincremental y lo ingresa a la cola de LISTOS. La MMU le crea su tabla de páginas (`ceil(tam_kb / 8)` páginas, todas con bit de presencia 0) y su secuencia de referencias. |
| `load <archivo>` | Carga por lotes un archivo de traza de cinco columnas respetando los tiempos de llegada. Valida el archivo completo antes de crear procesos. Si se escribe solo el nombre y no está en el directorio actual, lo busca en `workloads/` (así `load workload_test.txt` funciona tal como lo escribe el enunciado). |
| `ps` | Tabla con PID, nombre, estado, ráfaga restante y prioridad, más el reloj, la política y la cola de LISTOS. |
| `pcb <PID>` | Detalle del Process Control Block: llegada, ráfaga inicial y restante, espera, retorno y respuesta. |
| `mem` | Mapa de la memoria principal: qué PID y qué página ocupa cada uno de los 8 marcos, y el porcentaje de ocupación. |
| `pagetable <PID>` | Tabla de páginas del proceso: marco, bit de presencia y tick de carga o de último uso de cada página, más su secuencia de referencias y sus contadores. |
| `pagefaults` | Historial de referencias a memoria (hit, fault o reemplazo con su víctima) y resumen de hits, faults y reemplazos. |
| `set_repl <FIFO\|LRU>` | Cambia el algoritmo de reemplazo de páginas (defecto FIFO), incluso con el motor en marcha. |
| `set_sched <RR\|SRTF> [quantum]` | Cambia la política de planificación, incluso con el motor en marcha. Para `RR` el quantum es opcional (defecto 2). |
| `set_aging <ticks>` | Envejecimiento opcional de SRTF contra la inanición: por cada `<ticks>` de espera, la ráfaga efectiva del proceso baja 1. `0` lo desactiva (defecto). Ver [Inanición en SRTF](#inanición-en-srtf-y-envejecimiento-opcional). |
| `set_speed <ms_por_tick>` | Duración real de cada tick de CPU, entre 50 y 5000 ms (defecto 1000). |
| `start` / `pause` | Inicia o reanuda / detiene el reloj de CPU. |
| `block <PID>` / `unblock <PID>` | Lleva un proceso a PAUSADO/BLOQUEADO y lo devuelve a LISTOS. |
| `gantt` | Diagrama de Gantt acumulado hasta el instante actual. |
| `stats` | Procesos finalizados, promedios de espera, retorno y respuesta, uso de CPU. |
| `gui` | Abre la interfaz gráfica en tiempo real (bonus), con las vistas de planificación y de memoria. Requiere compilar con `make gui`; si no, explica cómo hacerlo. La shell sigue activa. |
| `help` | Manual rápido: la sintaxis de cada comando y un ejemplo listo para copiar en los que llevan parámetros. |
| `exit` | Detiene los hilos de forma limpia, libera la memoria y sale. |

Errores de sintaxis, de tipo o de rango se informan con el formato del enunciado (`[ERROR DE SINTAXIS]`, `[ERROR DE TIPO]`, `[ERROR DE PARAMETRO]`, …) y la shell solicita la siguiente entrada.

**Robustez.** La shell está probada contra entradas hostiles: basura binaria, números gigantes, líneas de 200 000 caracteres, archivos que no son de texto (`load /dev/zero`), y texto pegado desde un PDF o Word, cuyos caracteres invisibles (como el U+200B que trae el propio enunciado en `workload_test.txt`) se limpian solos. Ctrl+C no cierra la simulación: avisa que se sale con `exit`. Cada comando, el hilo motor y la ventana gráfica tienen su red de seguridad contra excepciones, así que un fallo inesperado se informa sin tumbar el programa.

## Ejemplos

**Escenario 2 de la Fase I** (carga por lotes con SRTF):

```text
> set_sched SRTF
[OK]: Política de planificación: SRTF (apropiativo).
> load workloads/workload_test.txt
[OK]: 3 proceso(s) cargado(s) desde 'workloads/workload_test.txt' (llegadas relativas a t=0):
  PID 1   Job_A  ráfaga=4  prioridad=2  llegada=t0  tamaño=32 KB (4 páginas)  -> READY
  PID 2   Job_B  ráfaga=2  prioridad=1  llegada=t1  tamaño=16 KB (2 páginas)  -> NEW
  PID 3   Job_C  ráfaga=1  prioridad=3  llegada=t3  tamaño=8 KB (1 página)  -> NEW
> start
...
> gantt
DIAGRAMA DE GANTT (0 - 7 ticks):
[0-1s: Job_A] -> [1-3s: Job_B] -> [3-4s: Job_C] -> [4-7s: Job_A]
> stats
ESTADÍSTICAS DEL SISTEMA:
- Procesos Finalizados        : 3 / 3
- Tiempo Promedio de Espera   : 1.00 ticks
- Tiempo Promedio de Retorno  : 3.33 ticks
- Tiempo Promedio de Respuesta: 0.00 ticks
- Uso de CPU                  : 100.0%
- Tiempo Total Simulado       : 7 ticks
```

**Escenario 1 de la Fase I** (Round Robin, quantum 2) con `create P1 5 16 2`, `create P2 3 16 1`, `create P3 2 16 3` y `start` (el tamaño no cambia la planificación):

```text
DIAGRAMA DE GANTT (0 - 10 ticks):
[0-2s: P1] -> [2-4s: P2] -> [4-6s: P3] -> [6-8s: P1] -> [8-9s: P2] -> [9-10s: P1]
```

**Escenario 1 de la Fase II** (creación manual, Round Robin y FIFO), con el reloj en pausa en el Tick 3. Las secuencias son aleatorias; estas salen con `SIM_SEED=3`:

```text
> set_sched RR 2
[OK]: Política de planificación: RR (quantum = 2).
> create Proc_A 5 32 1
[OK]: Proceso 'Proc_A' creado con PID 1 (ráfaga: 5, tamaño: 32 KB = 4 páginas, prioridad: 1, llegada: t=0) -> READY.
> create Proc_B 3 16 2
[OK]: Proceso 'Proc_B' creado con PID 2 (ráfaga: 3, tamaño: 16 KB = 2 páginas, prioridad: 2, llegada: t=0) -> READY.
> start
[OK]: Motor de scheduling en ejecución desde t=0 | Política: RR (quantum = 2) | 1000 ms/tick.
> pause
[OK]: Reloj de CPU en pausa en t=3. Use 'start' para reanudar.
> mem
==================================================
       MAPA DE MEMORIA PRINCIPAL (64 KB / 8 Marcos de 8 KB)
       Política de Reemplazo: FIFO | Conjunto Residente: 3 marcos
==================================================
Marco 00 : [PID 1 - Pág 2]    Marco 04 : [FREE]
Marco 01 : [PID 1 - Pág 0]    Marco 05 : [FREE]
Marco 02 : [PID 2 - Pág 0]    Marco 06 : [FREE]
Marco 03 : [FREE]             Marco 07 : [FREE]
==================================================
Marcos Ocupados: 3 / 8 (37.50%)
> pagetable 1
==================================================
     TABLA DE PÁGINAS - Proceso: Proc_A (PID: 1)
     Tamaño: 32 KB | Total Páginas: 4 | Marcos: 2/3
     Secuencia Generada (5 ticks): [2, 0, 1, 3, 0]
==================================================
Pág. Lógica | Marco Físico | Bit Presencia (P) | Info (Carga/Uso)
-----------------------------------------------------------------
     0      |      1       |         1         | Tick carga: 2
     1      |      -       |         0         | No cargada
     2      |      0       |         1         | Tick carga: 1
     3      |      -       |         0         | No cargada
==================================================
Referencias resueltas: 2 de 5 | Hits: 0 | Faults: 2 | Próxima: Pág 1
```

**Escenario 2 de la Fase II** (carga por lotes, SRTF y LRU), con `SIM_SEED=114`:

```text
> set_repl LRU
[OK]: Política de reemplazo de páginas: LRU (sale la página con el uso más antiguo).
> set_sched SRTF
[OK]: Política de planificación: SRTF (apropiativo).
> load workloads/prueba_mem.txt
[OK]: 3 proceso(s) cargado(s) desde 'workloads/prueba_mem.txt' (llegadas relativas a t=0):
  PID 1   Job_Alpha  ráfaga=6  prioridad=1  llegada=t0  tamaño=40 KB (5 páginas)  -> READY
  PID 2   Job_Beta   ráfaga=4  prioridad=2  llegada=t1  tamaño=24 KB (3 páginas)  -> NEW
  PID 3   Job_Gamma  ráfaga=5  prioridad=1  llegada=t2  tamaño=32 KB (4 páginas)  -> NEW
> start
...
> pagefaults
HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:
[Tick 1] PID 1 (Job_Alpha) -> Ref Pág 1 : PAGE FAULT -> Asignado Marco 0
[Tick 2] PID 2 (Job_Beta) -> Ref Pág 2 : PAGE FAULT -> Asignado Marco 1
[Tick 3] PID 2 (Job_Beta) -> Ref Pág 2 : PAGE HIT   -> En Marco 1
...
[Tick 8] PID 1 (Job_Alpha) -> Ref Pág 1 : PAGE HIT   -> En Marco 0
[Tick 9] PID 1 (Job_Alpha) -> Ref Pág 2 : PAGE FAULT (Cuota llena) -> REEMPLAZO LRU: Sale Pág 4 (Marco 1), Entra Pág 2
[Tick 10] PID 1 (Job_Alpha) -> Ref Pág 4 : PAGE FAULT (Cuota llena) -> REEMPLAZO LRU: Sale Pág 0 (Marco 2), Entra Pág 4
...
[Tick 15] PID 3 (Job_Gamma) -> Ref Pág 0 : PAGE FAULT (Cuota llena) -> REEMPLAZO LRU: Sale Pág 3 (Marco 1), Entra Pág 0

RESUMEN DE MEMORIA:
- Total Referencias : 15
- Page Hits         : 4 (26.7%)
- Page Faults       : 11 (73.3%)
- Total Reemplazos  : 3
```

Los guiones de `tests/e2e/` reproducen los escenarios completos de las dos fases (incluidas las pausas, el `pcb 1`, el cambio en caliente a SRTF y la comparación entre FIFO y LRU) y guardan su transcripción en `tests/e2e/out/`.

## Archivo de traza (`load`)

Una línea por proceso, campos separados por coma. Las líneas vacías y las que empiezan con `#` se ignoran.

```text
# NOMBRE, BURST_TIME, PRIORIDAD, ARRIVAL_TIME, TAM_KB
Job_Alpha, 6, 1, 0, 40
Job_Beta, 4, 2, 1, 24
Job_Gamma, 5, 1, 2, 32
```

Los cinco campos son obligatorios: una traza de cuatro columnas de la Fase I se rechaza indicando el formato esperado. `TAM_KB` va de 1 a 1024.

Los tiempos de llegada son **relativos al instante de la carga** (si se carga en t=0, coinciden con los del archivo). En `workloads/` hay seis trazas: las de los enunciados de la Fase I (`workload_test.txt`) y de la Fase II (`prueba_mem.txt`), una carga mixta con un periodo ocioso, una que provoca inanición en SRTF (`inanicion_srtf.txt`, explicada más abajo) un archivo con errores a propósito para demostrar la validación y `memoria_llena.txt`, cuatro procesos que entre todos piden más marcos de los que tiene la RAM.

### Carga mixta: periodo ocioso y desempate por prioridad

`carga_mixta.txt` combina llegadas escalonadas, prioridades distintas y un periodo ocioso: Respaldo llega en *t* = 20, cuando la CPU ya terminó lo demás. Resultados calculados a mano y comprobados por `tests/e2e/escenario_5_carga_mixta.sh`:

| Política | Diagrama de Gantt | Espera / Retorno / Respuesta (promedios) | Uso de CPU |
|----------|-------------------|------------------------------------------|------------|
| RR, quantum 2 | `[0-2s: Editor] -> [2-4s: Compilador] -> [4-6s: Editor] -> [6-8s: Navegador] -> [8-9s: Compilador] -> [9-11s: Reproductor] -> [11-13s: Editor] -> [13-15s: Navegador] -> [15-20s: IDLE] -> [20-22s: Respaldo]` | 4.40 / 7.80 / 1.20 ticks | 77.3 % |
| SRTF | `[0-2s: Editor] -> [2-5s: Compilador] -> [5-7s: Reproductor] -> [7-11s: Editor] -> [11-15s: Navegador] -> [15-20s: IDLE] -> [20-22s: Respaldo]` | 2.40 / 5.80 / 1.40 ticks | 77.3 % |

- En RR, al agotar su quantum el proceso vuelve a la cola *detrás* de los que llegaron en ese mismo instante: en *t* = 2 Compilador pasa antes que Editor, y en *t* = 4 Navegador antes que Compilador.
- En SRTF, en *t* = 7 Editor y Navegador empatan con 4 ticks restantes y gana Editor por tener mayor prioridad (2 frente a 3).
- En ambos casos la CPU queda ociosa entre *t* = 15 y *t* = 20; esos 5 ticks cuentan en el tiempo simulado, por eso el uso de CPU es 17 / 22 = 77.3 %.

## Gestión de memoria (Fase II)

| Parámetro | Valor |
|-----------|-------|
| Memoria principal | 64 KB |
| Tamaño de página y de marco | 8 KB, es decir, 8 marcos (del 0 al 7) |
| Conjunto residente | 3 marcos por proceso como máximo |
| Páginas de un proceso | `ceil(tam_kb / 8)`: 32 KB son 4 páginas y 40 KB son 5 |
| Algoritmo de reemplazo | FIFO por defecto; `set_repl LRU` lo cambia en caliente |

**Cómo funciona**

- Al crear un proceso, la MMU registra su tabla de páginas, con todos los bits de presencia en 0, y genera su **secuencia de referencias**: una página al azar por cada tick de ráfaga.
- En cada tick, y **antes** de consumir la ráfaga, el proceso que tiene la CPU pide la página que le toca. Si está en RAM es un **page hit**. Si no, es un **page fault**: se carga en un marco FREE mientras el proceso ocupe menos de 3.
- Con los 3 marcos ocupados, el fallo expulsa una página **del mismo proceso** (reemplazo local): **FIFO** saca la que se cargó antes y **LRU** la que lleva más tiempo sin usarse.
- Un proceso desalojado o bloqueado conserva sus marcos. Al terminar, los libera en ese mismo tick.
- El **PCB no cambia**: la MMU guarda su información aparte y la encuentra por el PID.
- Los ticks de memoria se numeran desde 1: el Tick N es el intervalo `[N-1, N)` del diagrama de Gantt.

**FIFO frente a LRU.** En el Escenario 2 con `SIM_SEED=114`, Job_Alpha llega al Tick 9 con tres páginas en RAM y pide la página 2:

| Página en RAM | Tick de carga | Último uso |
|:-------------:|:-------------:|:----------:|
| 1 | 1 | 8 |
| 4 | 6 | 6 |
| 0 | 7 | 7 |

FIFO expulsa la página 1, la más antigua en RAM, aunque se acaba de usar. LRU expulsa la página 4, la que lleva más tiempo sin usarse. `tests/e2e/escenario_9_memoria_lotes_lru.sh` ejecuta la misma corrida con los dos algoritmos y comprueba ambas víctimas.

**Memoria llena.** Con 8 marcos y 3 por proceso, la RAM puede llenarse aunque un proceso todavía tenga cuota. El enunciado no define ese caso; el simulador hace esto:

- Si el proceso que falla tiene alguna página en RAM, cede una de las suyas (`PAGE FAULT (RAM llena) -> REEMPLAZO FIFO: ...`).
- Si no tiene ninguna, el algoritmo activo elige la víctima entre los 8 marcos (`REEMPLAZO GLOBAL FIFO: Sale Pág X del PID P ...`).

**Secuencias repetibles.** Las secuencias cambian en cada ejecución. Para repetir una corrida exacta, fije la semilla con la variable de entorno `SIM_SEED`:

```bash
SIM_SEED=3 ./simulador      # Escenario 1: Proc_A [2, 0, 1, 3, 0] y Proc_B [0, 0, 1]
SIM_SEED=114 ./simulador    # Escenario 2: [1, 4, 0, 1, 2, 4], [2, 2, 1, 1] y [2, 3, 1, 2, 0]
```

**Cómo se comprueba.** Como las secuencias son aleatorias, `tests/e2e/verificar_memoria.py` lee la transcripción de cualquier sesión (las secuencias de `pagetable`, el Gantt y `pagefaults`), recalcula por su cuenta cada hit, fault y víctima, y avisa si algo no coincide. No comparte código con el simulador:

```bash
./simulador | tee sesion.txt                               # cualquier sesión que termine con gantt, pagetable y pagefaults
python3 tests/e2e/verificar_memoria.py --politica FIFO < sesion.txt
```

El detalle de las estructuras de datos y las capturas de los dos escenarios están en el [informe técnico](docs/informe_tecnico.pdf), secciones 6 y 8.

## Interfaz gráfica (bonus)

El comando `gui` abre una ventana auxiliar, hecha en C++ con [raylib](https://www.raylib.com), que muestra el estado del sistema mientras el Hilo Motor ejecuta. La shell no se bloquea: ventana y consola controlan el mismo `Kernel`.

![SRTF con envejecimiento sobre la traza de inanición: Largo obtiene la CPU en t=8](docs/img/gui_srtf_envejecimiento.png)

**Qué muestra**

- **Procesos**: PID, nombre, estado, progreso de la ráfaga, ráfaga restante, prioridad, espera y llegada. La fila del proceso en ejecución va resaltada.
- **CPU**: el proceso en ejecución con su avance, la porción de quantum consumida (Round Robin) o la ráfaga efectiva (SRTF con envejecimiento).
- **Colas**: la cola de LISTOS en orden, los procesos que aún no llegan y los bloqueados.
- **Indicadores**: reloj, procesos finalizados, promedios de espera, retorno y respuesta, y uso de CPU.
- **Diagrama de Gantt** que crece tick a tick, con eje de tiempo, leyenda y detalle de cada tramo al pasar el cursor. Los tramos ociosos aparecen rayados.

**Vista de memoria (bonus de la Fase II).** La pestaña **Memoria** de la cabecera (o la tecla `M`) cambia a la vista de la MMU:

![Vista de memoria en el Escenario 1: reemplazo FIFO de Proc_A en el Tick 6](docs/img/gui_memoria_fifo.png)

- **Memoria principal**: los 8 marcos coloreados por proceso, con la página que contienen, sus ticks de carga y de último uso, y la **próxima víctima** de cada proceso según el algoritmo activo. El marco que tocó la última referencia se resalta como `HIT`, `FAULT` o `REEMPLAZO`.
- **Tabla de páginas** del proceso en CPU, o del que se fije con un clic: su secuencia de referencias con un cursor en la próxima, y el bit de presencia, el marco y el tick de cada página.
- **Eventos de memoria** en vivo: una fila por tick de CPU, con la víctima y el motivo de cada reemplazo.
- **Indicadores**: marcos ocupados, referencias, page hits, page faults y reemplazos.

**Qué permite hacer**

| Control | Acción | Equivale a |
|---------|--------|------------|
| Botón Iniciar / Pausar (o `Espacio`) | Inicia, pausa o reanuda el reloj de CPU | `start` / `pause` |
| Selector RR / SRTF (o `R` / `S`) | Cambia la política en caliente | `set_sched` |
| Quantum − / + | Ajusta el quantum de Round Robin | `set_sched RR <q>` |
| Envejecimiento − / + | Activa o ajusta el envejecimiento de SRTF | `set_aging` |
| Deslizador de velocidad | Entre 50 y 5000 ms por tick | `set_speed` |
| Pestañas Planificación / Memoria (o `M`) | Cambia de vista | — |
| Selector FIFO / LRU de la vista de memoria (o `F` / `L`) | Cambia el algoritmo de reemplazo en caliente | `set_repl` |
| Clic en un proceso de la tabla de páginas | Fija ese proceso; otro clic vuelve a seguir a la CPU | `pagetable <PID>` |
| Rueda, arrastre o `←` `→` sobre el Gantt | Recorre el historial; «Seguir en vivo» vuelve al final | — |

**Cómo compilarla.** La interfaz es opcional: `make` no depende de raylib.

```bash
# macOS
brew install raylib pkgconf
make gui && ./simulador          # y dentro de la shell: gui

# Linux / WSL (CMake descarga y compila raylib 5.5 si no está instalada)
sudo apt install build-essential cmake git libgl1-mesa-dev libgl1-mesa-dri \
    libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
cmake -S . -B build-gui -DSIM_GUI=ON && cmake --build build-gui
./build-gui/simulador            # y dentro de la shell: gui
```

En Windows el proyecto corre dentro de WSL 2; para ver la ventana hace falta Windows 11 o Windows 10 compilación 19044 o posterior (WSLg). El paso a paso, desde instalar WSL, está en el Anexo B del informe técnico. Si raylib ya está instalada y `pkg-config` la encuentra, `make gui` también funciona en Linux. Sin la interfaz compilada, `gui` lo explica y la shell sigue.

**Cómo funciona con los hilos**

- La ventana vive en el **hilo principal**, que antes solo esperaba en `pthread_join`. En macOS es obligatorio que la ventana se cree y se atienda allí.
- El Hilo CLI no abre la ventana: la pide con `Kernel::requestGui()`. El hilo principal duerme en `pthread_cond_wait` (`Kernel::waitForGuiRequest()`) y despierta para abrirla; `exit` también lo despierta.
- En cada cuadro la ventana toma una copia con `Kernel::snapshot()` (y, en la vista de memoria, con `Kernel::memorySnapshot()` y `Kernel::processMemory()`), **bajo el mutex**, y dibuja esa copia. Los botones llaman a los mismos métodos que la CLI (`start`, `pause`, `setPolicy`, `setAging`, `setSpeed`, `setReplacement`).
- El Gantt se anima sin inventar datos: cada tick ya ejecutado se revela durante el retardo real de ese tick, y nunca se dibuja por delante del reloj del simulador.
- La tipografía es [Inter](https://rsms.me/inter/) (licencia SIL OFL, incluida en `assets/fonts/`).

`make gui-check` compila con la interfaz y prueba la ventana real en las dos vistas (abre, captura y cierra). La CI hace lo mismo en Linux dentro de una pantalla virtual.

## Arquitectura

![Hilos y sincronización](docs/img/hilos_sincronizacion.png)

- `main` crea el `Kernel` (estado compartido) y lanza los dos hilos con `pthread_create`; al recibir `exit` los espera con `pthread_join` y libera la memoria. Mientras tanto atiende la ventana gráfica si se pide con `gui`.
- **Un único `pthread_mutex_t`** protege todo el estado (tabla de procesos, cola de LISTOS, reloj, Gantt, banderas y, desde la Fase II, los marcos de RAM y las tablas de páginas). Cada operación lo toma y lo suelta mediante `MutexGuard` (RAII sobre `pthread_mutex_lock`/`pthread_mutex_unlock`).
- El motor duerme en un `pthread_cond_t` cuando está en pausa o no hay procesos, y hace el retardo real de cada tick (`usleep`) **sin** el mutex, así la CLI responde de inmediato.
- Las consultas (`ps`, `pcb`, `gantt`, `stats`, `mem`, `pagetable`, `pagefaults`) trabajan sobre copias tomadas en una sola sección crítica.
- No hay un tercer hilo para la memoria: la MMU (`MemoryManager`) se ejecuta dentro del tick del motor, en la misma sección crítica.
- La lógica de planificación (`Simulation` + `SchedulingPolicy`) no conoce los hilos: se prueba de forma determinista avanzando tick a tick.

El detalle (estructura modular, modelo de procesos, planificación, gestión de memoria, pruebas, capturas de los escenarios y anexo de uso de IA) está en el **[Informe Técnico](docs/informe_tecnico.pdf)** ([fuente en Markdown](docs/informe_tecnico.md)).

### Convenciones de planificación

- El tick *t* representa el intervalo `[t, t+1)`. En cada tick se admiten las llegadas, decide la política, el proceso en ejecución consume una unidad de ráfaga y los procesos LISTOS acumulan espera.
- **Round Robin**: al agotar el quantum, el proceso vuelve al final de la cola, *después* de los que llegaron en ese mismo instante. Si nadie espera, continúa con un quantum nuevo.
- **SRTF**: ejecuta el proceso con menor ráfaga restante y desaloja de inmediato al actual si llega uno estrictamente menor. Desempates: prioridad (1 es la más alta), llegada y PID.
- El tiempo de espera cuenta solo los ticks en la cola de LISTOS (no los bloqueados).
- **Envejecimiento** (opcional, desactivado por defecto): con `set_aging N`, SRTF compara la *ráfaga efectiva* = ráfaga restante − ⌊espera / N⌋ en lugar de la ráfaga restante. La ráfaga restante real no se modifica: solo cambia el orden de selección y, con él, el Gantt y las métricas.

### Inanición en SRTF y envejecimiento (opcional)

SRTF minimiza la espera media, pero un proceso largo puede quedar postergado indefinidamente si siguen llegando procesos cortos: es la **inanición** (Silberschatz, §5.3.3; Stallings: «existiendo el riesgo de inanición para procesos largos»). La traza `workloads/inanicion_srtf.txt` la provoca:

| Proceso | Ráfaga | Prioridad | Llegada |
|---------|:------:|:---------:|:-------:|
| Largo | 6 | 3 | 0 |
| Corto_1 … Corto_8 | 2 | 3 | 0, 2, 4, 6, 8, 10, 12, 14 |

**SRTF puro** (`set_sched SRTF`). Cada vez que la CPU queda libre llega un corto con ráfaga 2, que le gana a Largo (6). Largo solo obtiene la CPU cuando el flujo termina; si no terminara, no se ejecutaría nunca:

```text
[0-2s: Corto_1] -> [2-4s: Corto_2] -> [4-6s: Corto_3] -> [6-8s: Corto_4] -> [8-10s: Corto_5] -> [10-12s: Corto_6] -> [12-14s: Corto_7] -> [14-16s: Corto_8] -> [16-22s: Largo]
```

**Con envejecimiento** (`set_aging 2` y luego `set_sched SRTF`). Silberschatz resuelve la inanición con envejecimiento: «aumentar gradualmente la prioridad de los procesos que estén esperando en el sistema durante mucho tiempo». Como SRTF es una planificación por prioridades en la que la prioridad es la ráfaga, el simulador aplica esa idea a la ráfaga con la que compite cada proceso: `ráfaga efectiva = ráfaga restante − ⌊ticks en LISTOS / 2⌋`. Cálculo a mano en los instantes de decisión:

| t | Espera de Largo | Ráfaga efectiva de Largo | Llega | Decisión |
|:-:|:---------------:|:------------------------:|:-----:|----------|
| 0 | 0 | 6 − 0 = 6 | Corto_1 (2) | Corto_1 |
| 2 | 2 | 6 − 1 = 5 | Corto_2 (2) | Corto_2 |
| 4 | 4 | 6 − 2 = 4 | Corto_3 (2) | Corto_3 |
| 6 | 6 | 6 − 3 = 3 | Corto_4 (2) | Corto_4 |
| 8 | 8 | 6 − 4 = **2** | Corto_5 (2) | Empate en 2 e igual prioridad: gana **Largo** por llegada (t=0) |

Desde t=8 Largo ejecuta sus 6 ticks seguidos. Su espera acumulada no se pierde al obtener la CPU, así que su ráfaga efectiva sigue bajando (2, 1, 0, …, −3) más rápido que la de los cortos en espera, y nadie lo desaloja. Después se atienden Corto_5 … Corto_8, el más envejecido primero, y cada uno espera 6 ticks:

```text
[0-2s: Corto_1] -> [2-4s: Corto_2] -> [4-6s: Corto_3] -> [6-8s: Corto_4] -> [8-14s: Largo] -> [14-16s: Corto_5] -> [16-18s: Corto_6] -> [18-20s: Corto_7] -> [20-22s: Corto_8]
```

| Métrica | SRTF puro | SRTF + `set_aging 2` |
|---------|:---------:|:--------------------:|
| Espera (y respuesta) de Largo | 16 | 8 |
| Tiempo promedio de espera | 1,78 | 3,56 |
| Tiempo promedio de retorno | 4,22 | 6,00 |
| Uso de CPU | 100 % | 100 % |

El envejecimiento cambia optimalidad por equidad. SRTF puro da la menor espera media, pero no acota la espera de un proceso largo. Con envejecimiento esa espera queda acotada aunque los cortos no dejen de llegar: aquí N·(ráfaga de Largo − ráfaga de un corto) = 2·(6 − 2) = 8 ticks. Va **desactivado por defecto** porque es otra política: con `set_aging 1`, el Escenario 2 ya no da el Gantt exacto del enunciado (en t=3, Job_A empata con Job_C y gana por prioridad).

Para reproducirlo, abra el simulador y escriba:

```text
> set_sched SRTF
> load workloads/inanicion_srtf.txt
> start
> gantt
> stats
```

Para comparar, cierre con `exit`, vuelva a abrirlo y repita los mismos comandos empezando por `set_aging 2`.

Lo verifican `tests/test_srtf.cpp` (SRTF puro, más los ejemplos de Silberschatz, p. 145, y de la figura 8.5 de Stallings, p. 354), `tests/test_envejecimiento.cpp` y `tests/e2e/escenario_6_inanicion_srtf.sh`.

Bibliografía del curso: Silberschatz, Galvin y Gagne, *Fundamentos de Sistemas Operativos*, 7.ª ed., McGraw-Hill, §5.3.2–5.3.3, pp. 145–146 · Stallings, *Sistemas Operativos*, 2.ª ed., Prentice Hall, pp. 350 (prioridades e inanición), 360 (SRT) y 362 (HRRN: el envejecimiento hace que los largos «pasen finalmente primero») · Tanenbaum, *Sistemas Operativos Modernos*, 3.ª ed., Pearson, §2.4.2, p. 154 (SRTN).

## Estructura del repositorio

```text
include/   cabeceras (.hpp) documentadas
src/       implementación (.cpp)
tests/     pruebas unitarias (mini framework propio), escenarios e2e en Bash y prueba de la ventana
workloads/ archivos de traza para `load`
assets/    tipografía de la interfaz gráfica (Inter, licencia OFL)
docs/      informe técnico (PDF y Markdown), diagramas, capturas y los guiones que los generan
Makefile, CMakeLists.txt, .github/workflows/ci.yml
```

## Flujo de trabajo en GitHub

- `main`: versión estable de entrega (solo recibe `dev` cuando el equipo lo aprueba).
- `dev`: rama de integración; cada módulo llega por pull request desde su rama `feature/*`.
- Cada pull request cierra su issue, ejecuta la integración continua (compilación, pruebas, ThreadSanitizer, escenarios e interfaz gráfica) y se mueve en el tablero Kanban **Por hacer → Haciendo → Hecho**.
- Los issues de cada fase están agrupados en su hito: *Fase 1 — Entrega 11/11/2026* y *Fase 2 — Entrega 16/12/2026*.

## Equipo y responsables por módulo

| Integrante | Módulos (issues asignados) |
|------------|----------------------------|
| Roberto Ferrer | Estructura y compilación · Concurrencia (hilos y mutex) · Motor de scheduling con Round Robin · Bloqueo de procesos · Aporte individual: casos borde de Round Robin (#29) |
| Mario Sánchez | PCB y tabla de procesos · SRTF apropiativo · Diagrama de Gantt y métricas · Carga por lotes · Aporte individual: inanición y envejecimiento en SRTF (#30), `make e2e` en macOS (#32), `load` como en el enunciado (#35), formato exacto de `ps` (#37), interfaz gráfica (bonus, #14) |
| Samantha Castro | Parser y validación · Comandos de la CLI · Pruebas de escenarios · Documentación · Aporte individual: escenario de carga mixta, ejemplos en `help` y cierre de la documentación (#31) |

**Fase II** (issues #52 a #59, a cargo de Mario Sánchez): estructuras de la MMU (#52) · paginación bajo demanda con FIFO y LRU (#53) · la MMU en el tick del motor y `tam_kb` en `create` y `load` (#54) · comandos `mem`, `pagetable`, `pagefaults` y `set_repl` (#55) · escenarios y verificador independiente (#56) · vista de memoria de la interfaz gráfica (bonus, #57) · informe y README (#58) · entrega (#59).

Aportes de la Fase II de los otros integrantes: **Samantha Castro** reprodujo a mano los escenarios del enunciado en su equipo, con capturas reales y el cálculo tick a tick, y aportó la traza `memoria_llena.txt` (#70 y #71; ver [pruebas manuales de la Fase II](docs/pruebas_manuales_fase2.md)). **Roberto Ferrer** probó la instalación de la interfaz gráfica con la Fase II en Linux Mint (Anexo B del informe, #68) y escribió el escenario automático del proceso bloqueado que conserva sus marcos de RAM (#69).

## Uso de Inteligencia Artificial

Este proyecto se desarrolló con asistencia de Claude (Anthropic). La declaración completa —herramienta, prompts principales y forma de validación— está en el Anexo A del [informe técnico](docs/informe_tecnico.md#anexo-a-declaración-del-uso-de-inteligencia-artificial).
