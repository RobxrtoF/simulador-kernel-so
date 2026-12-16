# Pruebas manuales de la Fase II

**Quién:** Samantha Castro · **Cuándo:** 15/12/2026 · **Dónde:** macOS (MacBook Pro)

Estas pruebas reproducen a mano los escenarios de validación del enunciado de la Fase II, con una semilla distinta a las que usan las pruebas automáticas (3, 7 y 114). Cada referencia a memoria se calculó a mano y se comparó con la salida de `pagefaults`. Las sesiones también pasaron por el verificador independiente `tests/e2e/verificar_memoria.py`.

## Escenario 1: creación manual, Round Robin (quantum 2) y FIFO

**Semilla:** `SIM_SEED=802`

**Comandos:** `set_sched RR 2`, `create Proc_A 5 32 1`, `create Proc_B 3 16 2`, `start`, pausa en el Tick 3 con `mem` y `pagetable 1`, y al terminar `gantt`, `pagefaults` y `mem`.

**Secuencias generadas**

- Proc_A (4 páginas): `[0, 1, 1, 0, 2]`
- Proc_B (2 páginas): `[1, 0, 0]`

![Tablas de páginas recién creadas: todos los bits de presencia en 0.](img/manual/esc1_tablas.png)

**Pausa en el Tick 3.** En la pausa en `t=3` había 3 marcos ocupados de 8: el Marco 00 tenía la Página 0 de `Proc_A` (PID 1), el Marco 01 tenía la Página 1 de `Proc_A` (PID 1) y el Marco 02 tenía la Página 1 de `Proc_B` (PID 2).

![Pausa en el Tick 3: `mem` y `pagetable 1`.](img/manual/esc1_tick3.png)

**Diagrama de Gantt:** `[0-2s: Proc_A] -> [2-4s: Proc_B] -> [4-6s: Proc_A] -> [6-7s: Proc_B] -> [7-8s: Proc_A]`

**Cálculo a mano**

| Tick | En CPU | Página pedida | Resultado | Páginas del proceso en RAM (página:marco) |
|:----:|--------|:-------------:|-----------|-------------------------------------------|
| 1 | Proc_A | 0 | Fault (marco 0) | 0:0 |
| 2 | Proc_A | 1 | Fault (marco 1) | 0:0, 1:1 |
| 3 | Proc_B | 1 | Fault (marco 2) | 1:2 |
| 4 | Proc_B | 0 | Fault (marco 3) | 1:2, 0:3 |
| 5 | Proc_A | 1 | Hit (marco 1) | 0:0, 1:1 |
| 6 | Proc_A | 0 | Hit (marco 0) | 0:0, 1:1 |
| 7 | Proc_B | 0 | Hit (marco 3); Proc_B termina y libera marcos 2 y 3 | ninguna |
| 8 | Proc_A | 2 | Fault (marco 2); Proc_A termina y libera marcos 0, 1 y 2 | ninguna |

**Totales a mano:** 8 referencias, 3 hits, 5 faults y 0 reemplazos.

**Comparación con el simulador.** Cada línea de `pagefaults` coincide exactamente con el cálculo a mano y el resumen final del simulador arroja las mismas cantidades (8 referencias, 3 hits o 37.5%, 5 faults o 62.5% y 0 reemplazos), dejando los 8 marcos libres al finalizar ambos procesos.

**Verificador independiente:** `VERIFICACIÓN CORRECTA (FIFO): 8 referencias, 3 hits, 5 faults, 0 reemplazos, 2 procesos`

![Final del Escenario 1: Gantt, `pagefaults` y los 8 marcos en FREE.](img/manual/esc1_final_mem.png)

## Escenario 2: carga por lotes, SRTF y LRU

**Semilla:** `SIM_SEED=802`

**Comandos:** `set_repl LRU`, `set_sched SRTF`, `load prueba_mem.txt`, `start`, y al terminar `gantt`, `pagefaults` y `mem`.

**Secuencias generadas**

- Job_Alpha (5 páginas): `[0, 1, 1, 1, 2, 4]`
- Job_Beta (3 páginas): `[1, 2, 2, 0]`
- Job_Gamma (4 páginas): `[0, 0, 2, 0, 1]`

![Carga del lote: tamaño y páginas de cada proceso.](img/manual/esc2_carga.png)

**Diagrama de Gantt:** `[0-1s: Job_Alpha] -> [1-5s: Job_Beta] -> [5-10s: Job_Alpha] -> [10-15s: Job_Gamma]`

**Cálculo a mano**

| Tick | En CPU | Página pedida | Resultado | Páginas del proceso en RAM (página:marco) |
|:----:|--------|:-------------:|-----------|-------------------------------------------|
| 1 | Job_Alpha | 0 | Fault (marco 0) | 0:0 (último uso: tick 1) |
| 2 | Job_Beta | 1 | Fault (marco 1) | 1:1 (último uso: tick 2) |
| 3 | Job_Beta | 2 | Fault (marco 2) | 1:1 (u=2), 2:2 (u=3) |
| 4 | Job_Beta | 2 | Hit (marco 2) | 1:1 (u=2), 2:2 (u=4) |
| 5 | Job_Beta | 0 | Fault (marco 3); Job_Beta termina y libera marcos 1, 2 y 3 | ninguna |
| 6 | Job_Alpha | 1 | Fault (marco 1) | 0:0 (u=1), 1:1 (u=6) |
| 7 | Job_Alpha | 1 | Hit (marco 1) | 0:0 (u=1), 1:1 (u=7) |
| 8 | Job_Alpha | 1 | Hit (marco 1) | 0:0 (u=1), 1:1 (u=8) |
| 9 | Job_Alpha | 2 | Fault (marco 2) | 0:0 (u=1), 1:1 (u=8), 2:2 (u=9) |
| 10 | Job_Alpha | 4 | Fault con reemplazo LRU (marco 0); Job_Alpha termina y libera marcos 0, 1 y 2 | ninguna |
| 11 | Job_Gamma | 0 | Fault (marco 0) | 0:0 (u=11) |
| 12 | Job_Gamma | 0 | Hit (marco 0) | 0:0 (u=12) |
| 13 | Job_Gamma | 2 | Fault (marco 1) | 0:0 (u=12), 2:1 (u=13) |
| 14 | Job_Gamma | 0 | Hit (marco 0) | 0:0 (u=14), 2:1 (u=13) |
| 15 | Job_Gamma | 1 | Fault (marco 2); Job_Gamma termina y libera marcos 0, 1 y 2 | ninguna |

**Reemplazos.** Una fila por cada reemplazo que hubo:

| Tick | Proceso | Páginas en RAM (último uso) | Sale con LRU | ¿Qué habría sacado FIFO? |
|:----:|---------|-----------------------------|:------------:|--------------------------|
| 10 | Job_Alpha | Pág 0 (u=1), Pág 1 (u=8), Pág 2 (u=9) | Pág 0 | Pág 0 (también entró primero en el tick 1) |

**Totales a mano:** 15 referencias, 5 hits, 10 faults y 1 reemplazo.

**Comparación con el simulador.** Cada línea de `pagefaults` coincide con la tabla tick a tick (15 referencias, 5 hits o 33.3%, 10 faults o 66.7% y 1 reemplazo en el Tick 10 sobre `Job_Alpha`). En este único reemplazo, tanto LRU como FIFO habrían sacado la Página 0 porque fue tanto la de uso más antiguo (tick 1) como la primera en cargarse para ese proceso.

**Verificador independiente:** `VERIFICACIÓN CORRECTA (LRU): 15 referencias, 5 hits, 10 faults, 1 reemplazos, 3 procesos`

![Final del Escenario 2: Gantt y `pagefaults` con los reemplazos LRU.](img/manual/esc2_final_3.png)

## Escenario 3: memoria llena

**Semilla:** `SIM_SEED=802`

**Traza:** `workloads/memoria_llena.txt`, con cuatro procesos de 32 KB (4 páginas) y ráfaga 6 que llegan en t = 0. Entre los cuatro pueden pedir hasta 12 marcos (3 cada uno) y la RAM solo tiene 8.

**Comandos:** `set_sched RR 2`, `load memoria_llena.txt`, `start`, y al terminar `gantt` y `pagefaults`.

**Qué pasó.** La RAM se llenó por completo (los 8 marcos ocupados del 0 al 7) en el **Tick 11**, cuando `Proc_2` (PID 2) cargó su Página 3 en el Marco 7. En el siguiente ciclo (**Tick 12**), `Proc_2` pidió la Página 0 y falló con la RAM llena: en ese momento tenía **2 páginas** cargadas en memoria (la Página 2 en el Marco 2 y la Página 3 en el Marco 7, así que aún le quedaba 1 marco libre de su cuota de 3) y cedió su **Página 2** (ubicada en el Marco 2) por ser la primera que había cargado bajo FIFO. La etiqueta **«(RAM llena)»** indica que los 8 marcos físicos de la memoria principal están ocupados y el proceso debe expulsar una de sus propias páginas aunque no haya alcanzado su límite individual de 3 marcos; en cambio, **«(Cuota llena)»** (como ocurre en el Tick 24 con `Proc_4`) significa que el proceso ya tiene sus 3 marcos asignados y reemplaza una página suya por alcanzar su límite local.

**Verificador independiente:** `VERIFICACIÓN CORRECTA (FIFO): 24 referencias, 10 hits, 14 faults, 4 reemplazos, 4 procesos`

![Escenario 3: fallos marcados como «(RAM llena)» en `pagefaults`.](img/manual/esc3_ram_llena.png)

## Conclusión

En los Escenarios 1 y 2 el simulador coincidió exactamente con los cálculos manuales y con los verificadores independientes. Con la semilla 802 el Escenario 1 no requirió reemplazos por el patrón de páginas generadas, mientras que el Escenario 2 mostró un reemplazo en el Tick 10 al completar la cuota residente de 3 marcos de `Job_Alpha`. Resulta muy claro cómo al terminar cada proceso se liberan todos sus marcos de memoria.
