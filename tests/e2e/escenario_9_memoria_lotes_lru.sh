#!/usr/bin/env bash
# Fase II, Escenario 2 del enunciado: carga por lotes con SRTF y reemplazo LRU.
#   set_repl LRU, set_sched SRTF, load prueba_mem.txt, start. Job_Alpha (40 KB,
#   5 páginas, 6 ticks) y Job_Gamma (32 KB, 4 páginas, 5 ticks) superan sus 3
#   marcos: pagefaults debe registrar cada reemplazo expulsando la página cuyo
#   último uso tenga el menor número de tick.
#
# Con SIM_SEED=114 las secuencias son [1, 4, 0, 1, 2, 4], [2, 2, 1, 1] y
# [2, 3, 1, 2, 0], un caso en que LRU y FIFO eligen víctimas distintas:
#   - Tick 9, Job_Alpha pide la página 2 con {1, 4, 0} en RAM. Últimos usos:
#     página 1 en el tick 8, página 4 en el 6, página 0 en el 7. LRU expulsa
#     la 4. FIFO expulsaría la 1, la primera que se cargó (tick 1).
#   - Tick 15, Job_Gamma pide la página 0 con {2, 3, 1}. La 2 se cargó primero
#     pero se volvió a usar en el tick 14: LRU expulsa la 3 (último uso: 12).
# Además se repite sin semilla y un programa independiente verifica la traza.
set -u
BIN=$1
source "$(dirname "$0")/lib.sh"
VERIFICAR="$(dirname "$0")/verificar_memoria.py"

guion() {  # $1 = algoritmo de reemplazo
    cat <<EOF
set_repl $1
set_sched SRTF
set_speed 50
load prueba_mem.txt
pagetable 1
pagetable 3
start
@sleep 1.4
gantt
pagetable 1
pagetable 2
pagetable 3
pagefaults
mem
stats
exit
EOF
}

LRU=$(SIM_SEED=114 run_session "$BIN" < <(guion LRU))
STATUS=$?
FIFO=$(SIM_SEED=114 run_session "$BIN" < <(guion FIFO))
AZAR=$(unset SIM_SEED; run_session "$BIN" < <(guion LRU))

echo "Escenario 9 (Fase II, Escenario 2): lotes + SRTF + reemplazo LRU"
expect_line "$LRU" "[OK]: Política de reemplazo de páginas: LRU (sale la página con el uso más antiguo)."
expect_line "$LRU" "[INFO]: 'prueba_mem.txt' no está en el directorio actual; se usa 'workloads/prueba_mem.txt'."
expect_text "$LRU" "[OK]: 3 proceso(s) cargado(s) desde 'workloads/prueba_mem.txt'"
expect_line "$LRU" "  PID 1   Job_Alpha  ráfaga=6  prioridad=1  llegada=t0  tamaño=40 KB (5 páginas)  -> READY"
expect_line "$LRU" "  PID 2   Job_Beta   ráfaga=4  prioridad=2  llegada=t1  tamaño=24 KB (3 páginas)  -> NEW"
expect_line "$LRU" "  PID 3   Job_Gamma  ráfaga=5  prioridad=1  llegada=t2  tamaño=32 KB (4 páginas)  -> NEW"
expect_line "$LRU" "     Tamaño: 40 KB | Total Páginas: 5 | Marcos: 0/3"
expect_line "$LRU" "     Secuencia Generada (6 ticks): [1, 4, 0, 1, 2, 4]"
expect_line "$LRU" "     Tamaño: 32 KB | Total Páginas: 4 | Marcos: 0/3"
expect_line "$LRU" "     Secuencia Generada (5 ticks): [2, 3, 1, 2, 0]"
expect_line "$LRU" "[0-1s: Job_Alpha] -> [1-5s: Job_Beta] -> [5-10s: Job_Alpha] -> [10-15s: Job_Gamma]"
# Job_Beta terminó en t=5 y liberó los marcos 1 y 2: Job_Alpha los reutiliza.
expect_line "$LRU" "[Tick 5] PID 2 (Job_Beta) -> Ref Pág 1 : PAGE HIT   -> En Marco 2"
expect_line "$LRU" "[Tick 6] PID 1 (Job_Alpha) -> Ref Pág 4 : PAGE FAULT -> Asignado Marco 1"
expect_line "$LRU" "[Tick 8] PID 1 (Job_Alpha) -> Ref Pág 1 : PAGE HIT   -> En Marco 0"
# Los tres reemplazos, con la víctima que elige LRU.
expect_line "$LRU" "[Tick 9] PID 1 (Job_Alpha) -> Ref Pág 2 : PAGE FAULT (Cuota llena) -> REEMPLAZO LRU: Sale Pág 4 (Marco 1), Entra Pág 2"
expect_line "$LRU" "[Tick 10] PID 1 (Job_Alpha) -> Ref Pág 4 : PAGE FAULT (Cuota llena) -> REEMPLAZO LRU: Sale Pág 0 (Marco 2), Entra Pág 4"
expect_line "$LRU" "[Tick 15] PID 3 (Job_Gamma) -> Ref Pág 0 : PAGE FAULT (Cuota llena) -> REEMPLAZO LRU: Sale Pág 3 (Marco 1), Entra Pág 0"
expect_line "$LRU" "- Total Referencias : 15"
expect_line "$LRU" "- Page Hits         : 4 (26.7%)"
expect_line "$LRU" "- Page Faults       : 11 (73.3%)"
expect_line "$LRU" "- Total Reemplazos  : 3"
expect_line "$LRU" "Marcos Ocupados: 0 / 8 (0.00%)"
expect_line "$LRU" "- Procesos Finalizados        : 3 / 3"
reject_text "$LRU" "REEMPLAZO FIFO"
[[ $STATUS -eq 0 ]] || { echo "  [X]  código de salida $STATUS"; FAILURES=$((FAILURES + 1)); }

# Con las mismas secuencias, FIFO expulsa otras páginas: set_repl sí cambia el resultado.
expect_line "$FIFO" "[Tick 9] PID 1 (Job_Alpha) -> Ref Pág 2 : PAGE FAULT (Cuota llena) -> REEMPLAZO FIFO: Sale Pág 1 (Marco 0), Entra Pág 2"
expect_line "$FIFO" "[Tick 10] PID 1 (Job_Alpha) -> Ref Pág 4 : PAGE HIT   -> En Marco 1"
expect_line "$FIFO" "[Tick 15] PID 3 (Job_Gamma) -> Ref Pág 0 : PAGE FAULT (Cuota llena) -> REEMPLAZO FIFO: Sale Pág 2 (Marco 0), Entra Pág 0"
expect_line "$FIFO" "- Total Reemplazos  : 2"
reject_text "$FIFO" "REEMPLAZO LRU"

verificar() {  # $1 = etiqueta, $2 = política, $3 = transcripción, $4 = «falla» si se espera un rechazo
    local resultado estado
    resultado=$(python3 "$VERIFICAR" --politica "$2" <<<"$3")
    estado=$?
    if [[ ${4:-} == falla ]]; then
        if [[ $estado -ne 0 ]]; then
            echo "  [ok] verificador independiente ($1): rechaza la traza, como debe"
        else
            echo "  [X]  verificador independiente ($1): aceptó una traza que no corresponde"
            FAILURES=$((FAILURES + 1))
        fi
    elif [[ $estado -eq 0 ]]; then
        echo "  [ok] verificador independiente ($1): $resultado"
    else
        echo "  [X]  verificador independiente ($1):"
        echo "$resultado"
        FAILURES=$((FAILURES + 1))
    fi
}
verificar "LRU, semilla 114" LRU "$LRU"
verificar "FIFO, semilla 114" FIFO "$FIFO"
verificar "LRU, sin semilla" LRU "$AZAR"
# El verificador no es complaciente: la traza de LRU no pasa como si fuera de FIFO.
verificar "traza LRU revisada como FIFO" FIFO "$LRU" falla
expect_line "$AZAR" "[0-1s: Job_Alpha] -> [1-5s: Job_Beta] -> [5-10s: Job_Alpha] -> [10-15s: Job_Gamma]"
expect_line "$AZAR" "- Total Referencias : 15"

finish "$LRU

===== mismas secuencias con FIFO =====
$FIFO"
