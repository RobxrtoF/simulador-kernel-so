#!/usr/bin/env bash
# Escenario 10: un proceso bloqueado conserva sus marcos de RAM.
# Verifica que al bloquear P1 sus páginas permanecen en memoria mientras
# P2 ejecuta y termina, y que P1 solo libera sus marcos al finalizar.
set -u
BIN=$1
source "$(dirname "$0")/lib.sh"

# La semilla fija hace que las secuencias de páginas sean siempre las mismas:
# P1 pide [1, 2, 1, 0] y P2 pide [0, 0].
OUTPUT=$(SIM_SEED=3 run_session "$BIN" <<'EOF'
set_sched RR 2
set_speed 400
create P1 4 24 3
create P2 2 16 3
start
@sleep 0.2
pause
block 1
mem
set_speed 50
start
@sleep 0.4
ps
unblock 1
@sleep 0.8
mem
pagefaults
EOF
)
STATUS=$?

echo "Escenario 10: un proceso bloqueado conserva sus marcos de RAM"

# 1. Con P1 bloqueado, su página sigue en el marco 0
expect_text "$OUTPUT" "Marco 00 : [PID 1 - Pág 1]"

# 2. P1 sigue BLOCKED mientras P2 corre
expect_line "$OUTPUT" "1      P1             BLOCKED      3s                3"

# 3. P2 terminó y solo queda ocupado el marco de P1
expect_line "$OUTPUT" "2      P2             TERMINATED   0s                3"
expect_text "$OUTPUT" "Memoria: 1 / 8 marcos ocupados"

# 4. Tras unblock, la página 1 de P1 da un page hit en el marco 0
expect_text "$OUTPUT" "PID 1 (P1) -> Ref Pág 1 : PAGE HIT   -> En Marco 0"

# 5. Al final no queda nada en la RAM
expect_line "$OUTPUT" "Marcos Ocupados: 0 / 8 (0.00%)"

[[ $STATUS -eq 0 ]] || { echo "  [X]  código de salida $STATUS"; FAILURES=$((FAILURES + 1)); }

finish "$OUTPUT"
