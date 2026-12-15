#!/usr/bin/env bash
# Prueba de la interfaz gráfica contra el ejecutable real (compilado con la GUI).
# Abre la ventana con el comando `gui`, deja correr la simulación, guarda una
# captura y verifica que la shell sigue respondiendo y que `exit` cierra todo.
# Después repite la sesión abriendo la vista de memoria (Fase II): los 8 marcos
# coloreados por proceso y los eventos de reemplazo en vivo.
#
# Uso: tests/gui/prueba_ventana.sh [ruta_al_simulador] [captura.png] [captura_memoria.png]
# En un servidor sin pantalla (la CI) se ejecuta dentro de una pantalla virtual:
#   xvfb-run -a -s "-screen 0 1400x900x24" tests/gui/prueba_ventana.sh build-gui/simulador
set -u
BIN=${1:-./simulador}
CAPTURA=${2:-tests/gui/out/captura.png}
CAPTURA_MEM=${3:-tests/gui/out/captura_memoria.png}
mkdir -p "$(dirname "$CAPTURA")" "$(dirname "$CAPTURA_MEM")"
rm -f "$CAPTURA" "$CAPTURA_MEM"

SALIDA=$({
    sleep 0.5
    printf 'set_speed 100\nload workloads/carga_mixta.txt\nstart\ngui\n'
    # Espera a que la ventana guarde la captura en vez de un tiempo fijo: el
    # primer arranque de una aplicación gráfica puede tardar varios segundos
    # (hasta 40 s de margen; lo normal son 2 o 3).
    for _ in $(seq 1 200); do
        [[ -s $CAPTURA ]] && break
        sleep 0.2
    done
    sleep 1
    printf 'gui\nps\n'      # con la ventana abierta: no se abre otra y la shell responde
    sleep 1
    printf 'exit\n'
} | SIM_GUI_SCREENSHOT="$CAPTURA" SIM_GUI_SCREENSHOT_DELAY=2 "$BIN" 2>&1)
ESTADO=$?

# Segunda sesión: la ventana se abre en la vista de memoria (SIM_GUI_VIEW=memoria)
# con la RAM llena, y la shell atiende los comandos de la MMU mientras se dibuja.
SALIDA_MEM=$({
    sleep 0.5
    # A 300 ms por tick la captura llega con varios procesos compartiendo la RAM.
    printf 'set_speed 300\nset_repl LRU\nset_sched RR 2\nload workloads/carga_mixta.txt\nstart\ngui\n'
    for _ in $(seq 1 200); do
        [[ -s $CAPTURA_MEM ]] && break
        sleep 0.2
    done
    sleep 1
    printf 'mem\npagetable 1\nset_repl FIFO\n'
    sleep 1
    printf 'exit\n'
} | SIM_SEED=7 SIM_GUI_VIEW=memoria SIM_GUI_SCREENSHOT="$CAPTURA_MEM" SIM_GUI_SCREENSHOT_DELAY=2 "$BIN" 2>&1)
ESTADO_MEM=$?

FALLOS=0
verificar() {  # verificar <descripción> <condición...>
    local descripcion=$1
    shift
    if "$@"; then
        echo "  [ok] $descripcion"
    else
        echo "  [X]  $descripcion"
        FALLOS=$((FALLOS + 1))
    fi
}
contiene() { grep -Fq -- "$1" <<<"$SALIDA"; }
contiene_mem() { grep -Fq -- "$1" <<<"$SALIDA_MEM"; }
captura_valida() { [[ -s $1 ]] && [[ $(wc -c <"$1") -gt 20000 ]]; }

echo "Interfaz gráfica: ventana, captura y cierre"
verificar "el comando gui abre la ventana" contiene "[OK]: Abriendo la interfaz gráfica."
verificar "un segundo gui no abre otra ventana" contiene "[INFO]: La interfaz gráfica ya está abierta."
verificar "la shell responde con la ventana abierta (ps)" contiene "Cola de LISTOS:"
verificar "la ventana dibujó y guardó la captura ($CAPTURA)" captura_valida "$CAPTURA"
verificar "exit cierra la ventana y los hilos" contiene "[OK]: Hilos detenidos y memoria liberada (5 PCB). Hasta luego."
verificar "código de salida 0" test "$ESTADO" -eq 0

echo "Interfaz gráfica: vista de memoria (Fase II)"
verificar "el comando gui abre la ventana en la vista de memoria" contiene_mem "[OK]: Abriendo la interfaz gráfica."
verificar "la vista de memoria dibujó y guardó la captura ($CAPTURA_MEM)" captura_valida "$CAPTURA_MEM"
verificar "mem responde con la ventana abierta" contiene_mem "Marcos Ocupados:"
verificar "pagetable responde con la ventana abierta" contiene_mem "TABLA DE PÁGINAS - Proceso: Editor (PID: 1)"
verificar "set_repl desde la shell convive con la ventana" contiene_mem "[OK]: Política de reemplazo de páginas: FIFO"
verificar "exit cierra la ventana y los hilos" \
    contiene_mem "[OK]: Hilos detenidos y memoria liberada (5 PCB). Hasta luego."
verificar "código de salida 0" test "$ESTADO_MEM" -eq 0

if [[ $FALLOS -ne 0 ]]; then
    echo
    echo "----- transcripción (planificación) -----"
    echo "$SALIDA"
    echo
    echo "----- transcripción (memoria) -----"
    echo "$SALIDA_MEM"
    exit 1
fi
