#!/usr/bin/env python3
"""Genera las capturas del informe técnico y del README (docs/img/).

Capturas de consola
    Ejecuta el simulador real con los comandos de los Escenarios 1 y 2 de la
    Fase II, guarda la transcripción y dibuja los tramos elegidos como imágenes
    PNG. El texto de cada imagen es, línea por línea, la salida del programa.

Capturas de la interfaz gráfica
    Si el ejecutable se compiló con la interfaz (`make gui`), abre la ventana,
    lleva la simulación al instante de interés, la pausa y le pide a la propia
    ventana que guarde su imagen (SIM_GUI_SCREENSHOT).

Las secuencias de referencias a memoria son aleatorias. Para que las figuras
coincidan con las cifras que cita el informe se fija la semilla con SIM_SEED
(3 en el Escenario 1 y 114 en el Escenario 2), igual que en tests/e2e/.

Uso:
    make gui && python3 docs/generar_capturas.py [ruta_al_simulador]

Requiere Pillow (`pip install pillow`).
"""

import os
import subprocess
import sys
import time
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

RAIZ = Path(__file__).resolve().parent.parent
IMAGENES = RAIZ / "docs" / "img"

FUENTES = [
    ("/System/Library/Fonts/Menlo.ttc", 0, 1),  # macOS: (archivo, índice normal, índice negrita)
    ("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 0, 0),
]
FUENTES_NEGRITA = ["/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf"]

FONDO = (13, 17, 23)
BARRA = (22, 27, 34)
BORDE = (48, 54, 61)
TEXTO = (201, 209, 217)
TENUE = (110, 118, 129)
BLANCO = (240, 246, 252)
VERDE = (63, 185, 80)
AZUL = (88, 166, 255)
AMBAR = (227, 179, 65)
ROJO = (248, 81, 73)


# ------------------------------------------------------------------ sesiones

def sesion(binario, pasos, entorno=None):
    """Ejecuta el simulador y devuelve su transcripción.

    Cada paso es un comando (texto) o una espera en segundos (número). Como la
    entrada no es una terminal, la shell repite cada comando en la salida.
    """
    variables = dict(os.environ)
    variables.update(entorno or {})
    proceso = subprocess.Popen([str(binario)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, cwd=RAIZ, env=variables)
    time.sleep(0.8)  # el programa ya está leyendo: las esperas cuentan desde cada comando
    for paso in pasos:
        if isinstance(paso, (int, float)):
            time.sleep(paso)
        elif callable(paso):
            paso()
        else:
            proceso.stdin.write(paso + "\n")
            proceso.stdin.flush()
    proceso.stdin.close()
    salida = proceso.stdout.read()
    proceso.wait()
    if proceso.returncode != 0:
        sys.exit(f"El simulador terminó con código {proceso.returncode}:\n{salida}")
    return salida


def exigir(transcripcion, linea):
    """Detiene el guion si la corrida no llegó al estado que la figura describe."""
    if linea not in transcripcion:
        sys.exit(f"No se encontró «{linea}» en la transcripción:\n{transcripcion}")


def tramo(transcripcion, desde, hasta=None, ocurrencia=1):
    """Líneas desde la n-ésima aparición de `desde` hasta justo antes de `hasta`."""
    lineas = transcripcion.splitlines()
    vistas = 0
    inicio = None
    for indice, linea in enumerate(lineas):
        if linea == desde:
            vistas += 1
            if vistas == ocurrencia:
                inicio = indice
                break
    if inicio is None:
        sys.exit(f"No se encontró la línea «{desde}» (aparición {ocurrencia}).")
    fin = len(lineas)
    if hasta is not None:
        for indice in range(inicio + 1, len(lineas)):
            if lineas[indice] == hasta:
                fin = indice
                break
        else:
            sys.exit(f"No se encontró la línea «{hasta}» después de «{desde}».")
    return lineas[inicio:fin]


# -------------------------------------------------------------------- dibujo

def cargar_fuentes(tamano):
    for ruta, normal, negrita in FUENTES:
        if not Path(ruta).exists():
            continue
        fuente = ImageFont.truetype(ruta, tamano, index=normal)
        fuerte = fuente
        if negrita != normal:
            fuerte = ImageFont.truetype(ruta, tamano, index=negrita)
        else:
            for candidata in FUENTES_NEGRITA:
                if Path(candidata).exists():
                    fuerte = ImageFont.truetype(candidata, tamano)
        return fuente, fuerte
    sys.exit("No se encontró una fuente monoespaciada (Menlo o DejaVu Sans Mono).")


def trozos(linea):
    """Divide una línea en (texto, color, negrita) según lo que significa."""
    if linea.startswith("> "):
        return [("> ", VERDE, True), (linea[2:], BLANCO, True)]
    for prefijo, color in (("[OK]", VERDE), ("[INFO]", AZUL), ("[ERROR", ROJO)):
        if linea.startswith(prefijo):
            corte = linea.index("]") + 1
            return [(linea[:corte], color, True), (linea[corte:], TEXTO, False)]
    if linea and set(linea) <= set("=-"):
        return [(linea, TENUE, False)]
    if "REEMPLAZO" in linea and "->" in linea:
        corte = linea.index(": PAGE")
        return [(linea[:corte], TEXTO, False), (linea[corte:], AMBAR, False)]
    if "PAGE HIT" in linea:
        corte = linea.index(": PAGE")
        return [(linea[:corte], TEXTO, False), (linea[corte:], VERDE, False)]
    if "PAGE FAULT" in linea:
        corte = linea.index(": PAGE")
        return [(linea[:corte], TEXTO, False), (linea[corte:], AZUL, False)]
    return [(linea, TEXTO, False)]


def dibujar(lineas, destino, titulo, columnas_minimas=120):
    """Dibuja las líneas de una transcripción sobre un panel oscuro.

    Todas las figuras comparten el ancho (120 columnas, lo que ocupa la línea
    más larga de `pagefaults`) para que el texto se vea del mismo tamaño.
    """
    escala = 2
    tamano = 13 * escala
    fuente, fuerte = cargar_fuentes(tamano)
    ancho_caracter = fuente.getlength("M")
    alto_linea = int(tamano * 1.42)
    margen = 18 * escala
    barra = 30 * escala
    columnas = max(columnas_minimas, max(len(linea) for linea in lineas))
    ancho = int(margen * 2 + columnas * ancho_caracter)
    alto = barra + margen * 2 + alto_linea * len(lineas) - int(alto_linea * 0.25)

    imagen = Image.new("RGB", (ancho, alto), (255, 255, 255))
    lienzo = ImageDraw.Draw(imagen)
    radio = 10 * escala
    lienzo.rounded_rectangle((0, 0, ancho - 1, alto - 1), radius=radio, fill=FONDO, outline=BORDE, width=escala)
    lienzo.rounded_rectangle((0, 0, ancho - 1, barra + radio), radius=radio, fill=BARRA, outline=BORDE, width=escala)
    lienzo.rectangle((escala, barra, ancho - 1 - escala, barra + radio + escala), fill=FONDO)
    lienzo.line((0, barra, ancho - 1, barra), fill=BORDE, width=escala)
    rotulo, _ = cargar_fuentes(int(tamano * 0.88))
    lienzo.text((margen, barra // 2), titulo, font=rotulo, fill=TENUE, anchor="lm")

    y = barra + margen
    for linea in lineas:
        x = margen
        for texto, color, negrita in trozos(linea):
            lienzo.text((x, y), texto, font=fuerte if negrita else fuente, fill=color)
            x += ancho_caracter * len(texto)
        y += alto_linea
    destino.parent.mkdir(parents=True, exist_ok=True)
    imagen.save(destino, optimize=True)
    print(f"  {destino.relative_to(RAIZ)}  ({len(lineas)} líneas)")


# ------------------------------------------------------- capturas de consola

def consola_escenario_1(binario):
    """Escenario 1: creación manual, Round Robin (q = 2) y reemplazo FIFO."""
    transcripcion = sesion(binario, [
        "set_sched RR 2", "set_speed 500",
        "create Proc_A 5 32 1", "create Proc_B 3 16 2",
        "pagetable 1", "pagetable 2",
        "start", 1.25, "pause",          # los ticks 1, 2 y 3 ocurren en 0, 500 y 1000 ms
        "mem", "pagetable 1",
        "set_speed 50", "start", 1.0,
        "gantt", "mem", "pagefaults", "exit",
    ], {"SIM_SEED": "3"})
    exigir(transcripcion, "[OK]: Reloj de CPU en pausa en t=3. Use 'start' para reanudar.")
    exigir(transcripcion, "Marcos Ocupados: 0 / 8 (0.00%)")
    titulo = "./simulador  ·  Escenario 1 (SIM_SEED=3)"
    dibujar(tramo(transcripcion, "> create Proc_A 5 32 1", "> start"),
            IMAGENES / "consola_esc1_tablas.png", titulo)
    dibujar(tramo(transcripcion, "> pause", "> set_speed 50"),
            IMAGENES / "consola_esc1_tick3.png", titulo)
    dibujar(tramo(transcripcion, "> gantt", "> exit"),
            IMAGENES / "consola_esc1_final.png", titulo)
    return transcripcion


def consola_escenario_2(binario):
    """Escenario 2: carga por lotes, SRTF y reemplazo LRU."""
    transcripcion = sesion(binario, [
        "set_repl LRU", "set_sched SRTF", "set_speed 50",
        "load prueba_mem.txt", "pagetable 1", "pagetable 3",
        "start", 1.6,
        "gantt", "pagefaults", "mem", "exit",
    ], {"SIM_SEED": "114"})
    exigir(transcripcion, "[0-1s: Job_Alpha] -> [1-5s: Job_Beta] -> [5-10s: Job_Alpha] -> [10-15s: Job_Gamma]")
    exigir(transcripcion, "REEMPLAZO LRU: Sale Pág 4 (Marco 1), Entra Pág 2")
    titulo = "./simulador  ·  Escenario 2 (SIM_SEED=114)"
    dibujar(tramo(transcripcion, "> set_repl LRU", "> pagetable 3"),
            IMAGENES / "consola_esc2_carga.png", titulo)
    dibujar(tramo(transcripcion, "> gantt", "> exit"),
            IMAGENES / "consola_esc2_final.png", titulo)
    return transcripcion


# ----------------------------------------------- capturas de la interfaz gráfica

def captura_gui(binario, destino, preparacion, ticks, ms_por_tick, pausa_esperada, vista=None, semilla=None):
    """Abre la ventana, deja correr `ticks` ticks, pausa y guarda la imagen."""
    provisional = destino.with_name(destino.stem + ".nueva.png")  # la anterior se conserva si algo falla
    provisional.unlink(missing_ok=True)
    arranque = 3.0                              # margen para que la ventana termine de abrir
    recorrido = (ticks - 0.5) * ms_por_tick / 1000.0   # el tick N ocurre a los (N - 1) retardos
    asentado = ms_por_tick / 1000.0 + 1.0       # la animación del último tick llega a su fin
    entorno = {"SIM_GUI_SCREENSHOT": str(provisional),
               "SIM_GUI_SCREENSHOT_DELAY": f"{arranque + recorrido + asentado:.2f}"}
    if vista:
        entorno["SIM_GUI_VIEW"] = vista
    if semilla is not None:
        entorno["SIM_SEED"] = str(semilla)

    def esperar_imagen():
        for _ in range(200):
            if provisional.exists() and provisional.stat().st_size > 0:
                break
            time.sleep(0.2)
        time.sleep(0.5)

    transcripcion = sesion(binario, [f"set_speed {ms_por_tick}", *preparacion, "gui", arranque,
                                     "start", recorrido, "pause", esperar_imagen, "exit"], entorno)
    if "[OK]: Abriendo la interfaz gráfica." not in transcripcion:
        return False                            # ejecutable sin interfaz (o sin entorno gráfico)
    exigir(transcripcion, pausa_esperada)
    if not provisional.exists():
        sys.exit(f"La ventana no guardó {destino}:\n{transcripcion}")
    provisional.replace(destino)
    print(f"  {destino.relative_to(RAIZ)}")
    return True


def capturas_gui(binario):
    """Capturas de la ventana; se omiten si el ejecutable no tiene la interfaz."""
    sin_interfaz = "  (sin interfaz gráfica: compile con `make gui` para regenerar las capturas de la ventana)"
    # Fase II, Escenario 2: el primer reemplazo LRU de Job_Alpha ocurre en el tick 9.
    if not captura_gui(binario, IMAGENES / "gui_memoria_lru.png",
                       ["set_repl LRU", "set_sched SRTF", "load prueba_mem.txt"],
                       ticks=9, ms_por_tick=600, pausa_esperada="en pausa en t=9.", vista="memoria",
                       semilla=114):
        print(sin_interfaz)
        return
    # Fase II, Escenario 1: el reemplazo FIFO de Proc_A ocurre en el tick 6.
    captura_gui(binario, IMAGENES / "gui_memoria_fifo.png",
                ["set_sched RR 2", "create Proc_A 5 32 1", "create Proc_B 3 16 2"],
                ticks=6, ms_por_tick=600, pausa_esperada="en pausa en t=6.", vista="memoria", semilla=3)
    # Vista de planificación (Fase I) con la cabecera actual.
    captura_gui(binario, IMAGENES / "gui_round_robin.png",
                ["set_sched RR 2", "load carga_mixta.txt", "create Antivirus 5 16 2"],
                ticks=15, ms_por_tick=250, pausa_esperada="en pausa en t=15.", semilla=7)
    captura_gui(binario, IMAGENES / "gui_srtf_envejecimiento.png",
                ["set_aging 2", "set_sched SRTF", "load inanicion_srtf.txt",
                 "create Respaldo_Nocturno 3 24 4", "block 10"],
                ticks=16, ms_por_tick=300, pausa_esperada="en pausa en t=16.", semilla=7)


def main():
    binario = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else RAIZ / "simulador"
    if not binario.exists():
        sys.exit(f"No existe {binario}: compile con `make` o `make gui`.")
    print("Capturas de consola:")
    consola_escenario_1(binario)
    consola_escenario_2(binario)
    print("Capturas de la interfaz gráfica:")
    capturas_gui(binario)


if __name__ == "__main__":
    main()
