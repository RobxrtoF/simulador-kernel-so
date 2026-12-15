#!/usr/bin/env bash
# Fase II, Escenario 1 del enunciado: ejecución manual y tablas de páginas (FIFO por defecto).
#   set_sched RR 2, create Proc_A 5 32 1 y Proc_B 3 16 2, pagetable 1 y 2 antes
#   de iniciar (todo con P = 0), start, pause en el Tick 3 con mem y pagetable 1,
#   reanudar hasta el final, mem con los 8 marcos FREE y la traza de pagefaults.
#
# Las secuencias de referencias son aleatorias, así que el escenario corre tres veces:
#   A) con SIM_SEED=3 (secuencias [2, 0, 1, 3, 0] y [0, 0, 1]): se comparan las
#      salidas exactas, calculadas a mano;
#   B) otra vez con la misma semilla: la corrida debe repetirse idéntica;
#   C) sin semilla: lo que salga se verifica con el programa independiente
#      verificar_memoria.py, que recalcula la paginación desde cero.
set -u
BIN=$1
source "$(dirname "$0")/lib.sh"
VERIFICAR="$(dirname "$0")/verificar_memoria.py"

IFS= read -r -d '' GUION <<'EOF'
set_sched RR 2
set_speed 500
create Proc_A 5 32 1
create Proc_B 3 16 2
pagetable 1
pagetable 2
mem
start
@sleep 1.25
pause
mem
pagetable 1
set_speed 50
start
@sleep 0.9
mem
gantt
pagefaults
pagetable 1
pagetable 2
exit
EOF

FIJA=$(SIM_SEED=3 run_session "$BIN" <<<"$GUION")
STATUS=$?
REPETIDA=$(SIM_SEED=3 run_session "$BIN" <<<"$GUION")
AZAR=$(unset SIM_SEED; run_session "$BIN" <<<"$GUION")

echo "Escenario 8 (Fase II, Escenario 1): RR q=2 con FIFO, tablas de páginas y mapa de memoria"
# Antes de iniciar: secuencias del largo de la ráfaga y todas las páginas con P = 0.
expect_line "$FIJA" "[OK]: Proceso 'Proc_A' creado con PID 1 (ráfaga: 5, tamaño: 32 KB = 4 páginas, prioridad: 1, llegada: t=0) -> READY."
expect_line "$FIJA" "     TABLA DE PÁGINAS - Proceso: Proc_A (PID: 1)"
expect_line "$FIJA" "     Tamaño: 32 KB | Total Páginas: 4 | Marcos: 0/3"
expect_line "$FIJA" "     Secuencia Generada (5 ticks): [2, 0, 1, 3, 0]"
expect_line "$FIJA" "     TABLA DE PÁGINAS - Proceso: Proc_B (PID: 2)"
expect_line "$FIJA" "     Tamaño: 16 KB | Total Páginas: 2 | Marcos: 0/3"
expect_line "$FIJA" "     Secuencia Generada (3 ticks): [0, 0, 1]"
expect_line "$FIJA" "Pág. Lógica | Marco Físico | Bit Presencia (P) | Info (Carga/Uso)"
expect_line "$FIJA" "     3      |      -       |         0         | No cargada"
expect_line "$FIJA" "Referencias resueltas: 0 de 5 | Hits: 0 | Faults: 0 | Próxima: Pág 2"
expect_line "$FIJA" "       Política de Reemplazo: FIFO | Conjunto Residente: 3 marcos"
# Pausa en el Tick 3: Proc_A cargó las páginas 2 y 0; Proc_B, la 0.
expect_line "$FIJA" "[OK]: Reloj de CPU en pausa en t=3. Use 'start' para reanudar."
expect_line "$FIJA" "Marco 00 : [PID 1 - Pág 2]    Marco 04 : [FREE]"
expect_line "$FIJA" "Marco 01 : [PID 1 - Pág 0]    Marco 05 : [FREE]"
expect_line "$FIJA" "Marco 02 : [PID 2 - Pág 0]    Marco 06 : [FREE]"
expect_line "$FIJA" "Marco 03 : [FREE]             Marco 07 : [FREE]"
expect_line "$FIJA" "Marcos Ocupados: 3 / 8 (37.50%)"
expect_line "$FIJA" "     Tamaño: 32 KB | Total Páginas: 4 | Marcos: 2/3"
expect_line "$FIJA" "     0      |      1       |         1         | Tick carga: 2"
expect_line "$FIJA" "     1      |      -       |         0         | No cargada"
expect_line "$FIJA" "     2      |      0       |         1         | Tick carga: 1"
expect_line "$FIJA" "Referencias resueltas: 2 de 5 | Hits: 0 | Faults: 2 | Próxima: Pág 1"
# Al terminar: los 8 marcos FREE y la traza completa.
expect_line "$FIJA" "[0-2s: Proc_A] -> [2-4s: Proc_B] -> [4-6s: Proc_A] -> [6-7s: Proc_B] -> [7-8s: Proc_A]"
expect_line "$FIJA" "Marco 00 : [FREE]    Marco 04 : [FREE]"
expect_line "$FIJA" "Marco 03 : [FREE]    Marco 07 : [FREE]"
expect_line "$FIJA" "Marcos Ocupados: 0 / 8 (0.00%)"
expect_line "$FIJA" "HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:"
expect_line "$FIJA" "[Tick 1] PID 1 (Proc_A) -> Ref Pág 2 : PAGE FAULT -> Asignado Marco 0"
expect_line "$FIJA" "[Tick 2] PID 1 (Proc_A) -> Ref Pág 0 : PAGE FAULT -> Asignado Marco 1"
expect_line "$FIJA" "[Tick 3] PID 2 (Proc_B) -> Ref Pág 0 : PAGE FAULT -> Asignado Marco 2"
expect_line "$FIJA" "[Tick 4] PID 2 (Proc_B) -> Ref Pág 0 : PAGE HIT   -> En Marco 2"
expect_line "$FIJA" "[Tick 5] PID 1 (Proc_A) -> Ref Pág 1 : PAGE FAULT -> Asignado Marco 3"
expect_line "$FIJA" "[Tick 6] PID 1 (Proc_A) -> Ref Pág 3 : PAGE FAULT (Cuota llena) -> REEMPLAZO FIFO: Sale Pág 2 (Marco 0), Entra Pág 3"
expect_line "$FIJA" "[Tick 7] PID 2 (Proc_B) -> Ref Pág 1 : PAGE FAULT -> Asignado Marco 4"
expect_line "$FIJA" "[Tick 8] PID 1 (Proc_A) -> Ref Pág 0 : PAGE HIT   -> En Marco 1"
expect_line "$FIJA" "RESUMEN DE MEMORIA:"
expect_line "$FIJA" "- Total Referencias : 8"
expect_line "$FIJA" "- Page Hits         : 2 (25.0%)"
expect_line "$FIJA" "- Page Faults       : 6 (75.0%)"
expect_line "$FIJA" "- Total Reemplazos  : 1"
expect_line "$FIJA" "Referencias resueltas: 5 de 5 | Hits: 1 | Faults: 4 | Proceso TERMINATED: marcos liberados"
expect_line "$FIJA" "[OK]: Hilos detenidos y memoria liberada (2 PCB). Hasta luego."
[[ $STATUS -eq 0 ]] || { echo "  [X]  código de salida $STATUS"; FAILURES=$((FAILURES + 1)); }

# B) Misma semilla, misma corrida.
if [[ "$FIJA" == "$REPETIDA" ]]; then
    echo "  [ok] con la misma SIM_SEED la corrida se repite idéntica"
else
    echo "  [X]  dos corridas con SIM_SEED=3 dieron salidas distintas"
    FAILURES=$((FAILURES + 1))
fi

# C) El verificador independiente aprueba la corrida fija y la aleatoria.
for caso in FIJA AZAR; do
    if RESULTADO=$(python3 "$VERIFICAR" --politica FIFO <<<"${!caso}"); then
        echo "  [ok] verificador independiente ($caso): $RESULTADO"
    else
        echo "  [X]  verificador independiente ($caso):"
        echo "$RESULTADO"
        FAILURES=$((FAILURES + 1))
    fi
done
expect_line "$AZAR" "[0-2s: Proc_A] -> [2-4s: Proc_B] -> [4-6s: Proc_A] -> [6-7s: Proc_B] -> [7-8s: Proc_A]"
expect_line "$AZAR" "- Total Referencias : 8"
expect_line "$AZAR" "Marcos Ocupados: 0 / 8 (0.00%)"

finish "$FIJA

===== corrida sin semilla =====
$AZAR"
