#!/usr/bin/env python3
"""Verificador independiente de la paginación bajo demanda (Fase II).

Lee la transcripción de una sesión del simulador y recalcula, sin usar nada
del código en C++, qué debió imprimir `pagefaults`. Compara línea por línea.

Datos que toma de la transcripción:
  - `pagetable <PID>`: nombre, cantidad de páginas y secuencia de referencias
    de cada proceso (la secuencia es aleatoria; por eso se lee de la salida).
  - `gantt`: qué proceso usó la CPU en cada tick.
  - `pagefaults`: el historial y el resumen que se van a verificar.

Reglas que aplica (enunciado, secciones 2 y 4.3):
  - RAM de 8 marcos; un proceso ocupa como máximo 3 (conjunto residente).
  - En el tick N el proceso referencia la página secuencia[i], donde i es la
    cantidad de ticks que ya ejecutó.
  - Acierto si la página está en RAM. Si no, fallo de página: con menos de 3
    marcos toma el marco libre de número más bajo; con 3, expulsa una página
    propia: FIFO la que se cargó antes, LRU la que se usó hace más tiempo.
  - Al ejecutar su último tick el proceso termina y libera sus marcos.
  - RAM llena (caso que el enunciado no define): si el proceso tiene páginas
    en RAM cede una propia; si no tiene ninguna, el algoritmo se aplica sobre
    todos los marcos.

Uso:  verificar_memoria.py --politica FIFO|LRU [--min-reemplazos N] < transcripcion
Sale con código 0 si todo coincide y 1 si hay alguna diferencia.
"""
import argparse
import re
import sys

MARCOS = 8
CUOTA = 3


def leer_procesos(texto):
    """PID -> (nombre, páginas, secuencia), a partir de las salidas de pagetable."""
    procesos = {}
    patron = re.compile(
        r"TABLA DE PÁGINAS - Proceso: (\S+) \(PID: (\d+)\)\n"
        r"\s+Tamaño: (\d+) KB \| Total Páginas: (\d+) \| Marcos: \d+/3\n"
        r"\s+Secuencia Generada \((\d+) ticks\): \[([^\]]*)\]"
    )
    for nombre, pid, tam, paginas, ticks, secuencia in patron.findall(texto):
        if "más)" in secuencia:
            sys.exit(f"ERROR: la secuencia del PID {pid} está resumida; use ráfagas de hasta 60 ticks")
        referencias = [int(x) for x in secuencia.split(",")]
        if len(referencias) != int(ticks):
            sys.exit(f"ERROR: PID {pid}: la secuencia tiene {len(referencias)} elementos y anuncia {ticks}")
        esperadas = -(-int(tam) // 8)  # ceil(tam_kb / 8)
        if int(paginas) != esperadas:
            sys.exit(f"ERROR: PID {pid}: {tam} KB son {esperadas} páginas y pagetable dice {paginas}")
        if any(r < 0 or r >= int(paginas) for r in referencias):
            sys.exit(f"ERROR: PID {pid}: la secuencia referencia páginas fuera de 0..{int(paginas) - 1}")
        procesos[int(pid)] = (nombre, int(paginas), referencias)
    return procesos


def leer_gantt(texto):
    """Nombre del proceso que ejecutó en cada tick (None si la CPU estuvo ociosa)."""
    bloques = re.findall(r"DIAGRAMA DE GANTT \(0 - (\d+) ticks\):\n(.*)", texto)
    if not bloques:
        sys.exit("ERROR: la transcripción no contiene la salida de 'gantt'")
    total, linea = bloques[-1]
    por_tick = [None] * int(total)
    for inicio, fin, nombre in re.findall(r"\[(\d+)-(\d+)s: ([^\]]+)\]", linea):
        for t in range(int(inicio), int(fin)):
            por_tick[t] = None if nombre == "IDLE" else nombre
    return por_tick


def leer_pagefaults(texto):
    """Líneas del último historial impreso y su resumen."""
    posicion = texto.rfind("HISTORIAL DE FALLOS DE PÁGINA Y REEMPLAZOS:")
    if posicion < 0:
        sys.exit("ERROR: la transcripción no contiene la salida de 'pagefaults'")
    bloque = texto[posicion:].split("\n")
    historial = [linea for linea in bloque[1:] if linea.startswith("[Tick ")]
    resumen = {}
    for linea in bloque:
        campo = re.match(r"- (Total Referencias|Page Hits|Page Faults|Total Reemplazos)\s*: (.*)", linea)
        if campo and campo.group(1) not in resumen:
            resumen[campo.group(1)] = campo.group(2).strip()
    return historial, resumen


def simular(procesos, por_tick, politica):
    """Devuelve las líneas esperadas del historial y los contadores."""
    pid_de = {nombre: pid for pid, (nombre, _, _) in procesos.items()}
    marcos = [None] * MARCOS                  # marco -> (pid, página)
    residentes = {pid: {} for pid in procesos}  # pid -> {página: [marco, tick_carga, tick_uso]}
    avance = {pid: 0 for pid in procesos}
    hits = faults = reemplazos = 0
    lineas = []

    def clave(pid, pagina):
        _, carga, uso = residentes[pid][pagina]
        return carga if politica == "FIFO" else uso

    for t, nombre in enumerate(por_tick):
        if nombre is None:
            continue
        if nombre not in pid_de:
            sys.exit(f"ERROR: el Gantt nombra a '{nombre}' y no hay un pagetable de ese proceso")
        pid = pid_de[nombre]
        tick = t + 1
        _, _, referencias = procesos[pid]
        if avance[pid] >= len(referencias):
            sys.exit(f"ERROR: {nombre} ejecuta más ticks que referencias tiene su secuencia")
        pagina = referencias[avance[pid]]
        avance[pid] += 1
        propias = residentes[pid]
        prefijo = f"[Tick {tick}] PID {pid} ({nombre}) -> Ref Pág {pagina} : "

        if pagina in propias:
            hits += 1
            propias[pagina][2] = tick
            lineas.append(prefijo + f"PAGE HIT   -> En Marco {propias[pagina][0]}")
        else:
            faults += 1
            libre = next((i for i, m in enumerate(marcos) if m is None), None)
            if len(propias) < CUOTA and libre is not None:
                marcos[libre] = (pid, pagina)
                propias[pagina] = [libre, tick, tick]
                lineas.append(prefijo + f"PAGE FAULT -> Asignado Marco {libre}")
            else:
                reemplazos += 1
                if len(propias) >= CUOTA:
                    motivo, candidatos, es_global = "Cuota llena", sorted(m for m, _, _ in propias.values()), False
                elif propias:
                    motivo, candidatos, es_global = "RAM llena", sorted(m for m, _, _ in propias.values()), False
                else:
                    motivo, candidatos, es_global = "RAM llena", list(range(MARCOS)), True
                victima = min(candidatos, key=lambda m: (clave(*marcos[m]), m))
                pid_victima, pagina_victima = marcos[victima]
                del residentes[pid_victima][pagina_victima]
                marcos[victima] = (pid, pagina)
                propias[pagina] = [victima, tick, tick]
                sale = f"Sale Pág {pagina_victima}" + (f" del PID {pid_victima}" if es_global else "")
                lineas.append(
                    prefijo + f"PAGE FAULT ({motivo}) -> REEMPLAZO {'GLOBAL ' if es_global else ''}{politica}: "
                    f"{sale} (Marco {victima}), Entra Pág {pagina}"
                )

        if avance[pid] == len(referencias):  # último tick: TERMINATED, libera sus marcos
            for marco, _, _ in propias.values():
                marcos[marco] = None
            propias.clear()

    return lineas, hits, faults, reemplazos


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--politica", required=True, choices=["FIFO", "LRU"])
    parser.add_argument("--min-reemplazos", type=int, default=0,
                        help="exige al menos esta cantidad de reemplazos (para no verificar un caso trivial)")
    args = parser.parse_args()

    texto = sys.stdin.read()
    procesos = leer_procesos(texto)
    if not procesos:
        sys.exit("ERROR: la transcripción no contiene ninguna salida de 'pagetable'")
    por_tick = leer_gantt(texto)
    historial, resumen = leer_pagefaults(texto)
    esperadas, hits, faults, reemplazos = simular(procesos, por_tick, args.politica)

    errores = 0
    for i in range(max(len(esperadas), len(historial))):
        esperada = esperadas[i] if i < len(esperadas) else "(nada)"
        obtenida = historial[i] if i < len(historial) else "(nada)"
        if esperada != obtenida:
            errores += 1
            print(f"DIFERENCIA en la referencia {i + 1}:\n  esperado: {esperada}\n  obtenido: {obtenida}")

    total = hits + faults
    porcentaje = lambda parte: f"{100.0 * parte / total:.1f}%" if total else "0.0%"
    resumen_esperado = {
        "Total Referencias": str(total),
        "Page Hits": f"{hits} ({porcentaje(hits)})",
        "Page Faults": f"{faults} ({porcentaje(faults)})",
        "Total Reemplazos": str(reemplazos),
    }
    for campo, valor in resumen_esperado.items():
        if resumen.get(campo) != valor:
            errores += 1
            print(f"DIFERENCIA en el resumen, {campo}: esperado '{valor}', obtenido '{resumen.get(campo)}'")

    if reemplazos < args.min_reemplazos:
        errores += 1
        print(f"El caso tiene {reemplazos} reemplazos y se exigían al menos {args.min_reemplazos}")

    if errores:
        print(f"VERIFICACIÓN FALLIDA ({args.politica}): {errores} diferencia(s)")
        return 1
    print(f"VERIFICACIÓN CORRECTA ({args.politica}): {total} referencias, {hits} hits, {faults} faults, "
          f"{reemplazos} reemplazos, {len(procesos)} procesos")
    return 0


if __name__ == "__main__":
    sys.exit(main())
