#!/usr/bin/env bash
# Robustez de los comandos de memoria con el motor EN MARCHA.
#   1) RAM saturada: seis procesos de 4 a 8 páginas piden hasta 18 marcos y solo
#      hay 8. Mientras el motor ejecuta, la shell recibe consultas de memoria y
#      una ráfaga de comandos mal formados. Nada debe colgarse ni caerse, y la
#      traza completa debe coincidir con el verificador independiente (incluido
#      el caso «RAM llena», que el enunciado no define).
#   2) set_repl en caliente: los reemplazos anteriores al cambio quedan anotados
#      como FIFO y los posteriores como LRU.
# Bajo ThreadSanitizer (make tsan) este escenario comprueba que la CLI lee la
# MMU sin carreras de datos mientras el Hilo Motor la modifica.
set -u
BIN=$1
source "$(dirname "$0")/lib.sh"
VERIFICAR="$(dirname "$0")/verificar_memoria.py"

SATURADA=$(SIM_SEED=7 run_session "$BIN" <<'EOF'
set_repl LRU
set_sched RR 1
set_speed 50
create P1 12 64 1
create P2 11 56 2
create P3 10 48 3
create P4 9 40 4
create P5 8 64 5
create P6 7 32 1
start
mem
pagetable 1
pagefaults
set_repl
set_repl OPT
set_repl lru
set_repl FIFO LRU
set_repl RR
mem ahora
pagetable
pagetable abc
pagetable 0
pagetable -3
pagetable 99
pagetable 1 2
pagetable 99999999999999999999
pagefaults todo
ps
mem
pagetable 6
@sleep 1.2
mem
pagefaults
pagetable 2
@sleep 2.6
gantt
pagetable 1
pagetable 2
pagetable 3
pagetable 4
pagetable 5
pagetable 6
pagefaults
mem
exit
EOF
)
STATUS=$?

CALIENTE=$(SIM_SEED=5 run_session "$BIN" <<'EOF'
set_speed 50
create Largo 40 64
start
@sleep 1.0
pause
pagefaults
set_repl LRU
pagetable 1
start
@sleep 1.4
pagefaults
mem
exit
EOF
)

echo "Escenario 9b: comandos de memoria con el motor en marcha y la RAM saturada"
expect_text "$SATURADA" "[ERROR DE SINTAXIS]: Parámetros insuficientes."
expect_line "$SATURADA" "Uso correcto: set_repl <FIFO|LRU>"
expect_line "$SATURADA" "[ERROR DE PARAMETRO]: Algoritmo de reemplazo no reconocido. Algoritmos válidos: FIFO, LRU."
expect_line "$SATURADA" "Sugerencia: el nombre distingue mayúsculas; escriba 'LRU'."
expect_line "$SATURADA" "Sugerencia: RR es una política de planificación; use 'set_sched RR'."
expect_line "$SATURADA" "[ERROR DE SINTAXIS]: El comando 'mem' no recibe parámetros."
expect_line "$SATURADA" "Uso correcto: pagetable <PID>"
expect_line "$SATURADA" "[ERROR DE TIPO]: El PID debe ser un número entero positivo."
expect_line "$SATURADA" "[ERROR DE PARAMETRO]: El PID debe ser un número entero positivo."
expect_line "$SATURADA" "[ERROR DE PARAMETRO]: No existe un proceso con PID 99."
expect_line "$SATURADA" "[ERROR DE SINTAXIS]: El comando 'pagefaults' no recibe parámetros."
expect_text "$SATURADA" "Memoria: "
# La RAM se llena en el tick 8 y sigue llena hasta el 41: el `mem` intermedio
# (hacia el tick 24) la encuentra con sus 8 marcos ocupados.
expect_line "$SATURADA" "Marcos Ocupados: 8 / 8 (100.00%)"
expect_text "$SATURADA" "PAGE FAULT (RAM llena) -> REEMPLAZO LRU: Sale Pág "
expect_text "$SATURADA" "PAGE FAULT (Cuota llena) -> REEMPLAZO LRU: Sale Pág "
expect_line "$SATURADA" "- Total Referencias : 57"
# Al terminar todos, la RAM queda vacía y la shell cierra con normalidad.
expect_line "$SATURADA" "Marcos Ocupados: 0 / 8 (0.00%)"
expect_line "$SATURADA" "[OK]: Hilos detenidos y memoria liberada (6 PCB). Hasta luego."
reject_text "$SATURADA" "Segmentation fault"
reject_text "$SATURADA" "terminate called"
reject_text "$SATURADA" "Error inesperado"
reject_text "$SATURADA" "REEMPLAZO FIFO"
[[ $STATUS -eq 0 ]] || { echo "  [X]  código de salida $STATUS"; FAILURES=$((FAILURES + 1)); }
if RESULTADO=$(python3 "$VERIFICAR" --politica LRU --min-reemplazos 10 <<<"$SATURADA"); then
    echo "  [ok] verificador independiente (RAM saturada): $RESULTADO"
else
    echo "  [X]  verificador independiente (RAM saturada):"
    echo "$RESULTADO"
    FAILURES=$((FAILURES + 1))
fi

# set_repl en caliente: primero solo FIFO; después del cambio aparecen los de LRU
# y ningún reemplazo FIFO queda por debajo del primero de LRU.
ANTES=${CALIENTE%%"> set_repl LRU"*}
DESPUES=${CALIENTE#*"> set_repl LRU"}
expect_text "$ANTES" "REEMPLAZO FIFO: Sale Pág "
reject_text "$ANTES" "REEMPLAZO LRU"
expect_text "$DESPUES" "| Último uso: "
expect_text "$DESPUES" "REEMPLAZO LRU: Sale Pág "
expect_line "$DESPUES" "- Total Referencias : 40"
expect_line "$DESPUES" "Marcos Ocupados: 0 / 8 (0.00%)"
ULTIMO_FIFO=$(grep -n "REEMPLAZO FIFO" <<<"$DESPUES" | tail -1 | cut -d: -f1)
PRIMER_LRU=$(grep -n "REEMPLAZO LRU" <<<"$DESPUES" | head -1 | cut -d: -f1)
if [[ -n $ULTIMO_FIFO && -n $PRIMER_LRU && $ULTIMO_FIFO -lt $PRIMER_LRU ]]; then
    echo "  [ok] el historial conserva los reemplazos FIFO anteriores al cambio y sigue con LRU"
else
    echo "  [X]  orden inesperado de los reemplazos FIFO/LRU (FIFO: ${ULTIMO_FIFO:-ninguno}, LRU: ${PRIMER_LRU:-ninguno})"
    FAILURES=$((FAILURES + 1))
fi

finish "$SATURADA

===== set_repl en caliente =====
$CALIENTE"
