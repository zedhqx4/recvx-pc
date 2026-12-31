#!/usr/bin/env python3
"""Busca en archivos palabras de 32 bits (little-endian, alineadas a 4) entre 0x70000000 y 0x70003FFF, el rango del scratchpad del EE.

Sirve para comprobar que los datos del juego no apuntan al scratchpad (ver coord/ANALISIS_PURGA_PS2.md).
Uso:  python scan_spr.py <carpeta o archivo> [...] [--max-por-archivo 20] [--solo-resumen]

Limitaciones: no descomprime nada (salas .rdx, datos empaquetados dentro de .AFS) y en datos binarios hay coincidencias por casualidad.
Una coincidencia marcada TAG es la mitad alta de un par de palabras de 64 bits cuyo identificador (bits 28-30 de la palabra anterior) es
un tipo de etiqueta DMA valido: la que mas importa revisar.
"""
import argparse, mmap, os, re, struct, sys

PATRON = re.compile(rb"(?=([\x00-\xff][\x00-\x3f]\x00\x70))")


def escanear(ruta, maximo, solo_resumen):
    tam = os.path.getsize(ruta)
    if tam < 4:
        return 0, 0
    total = tags = mostradas = 0
    with open(ruta, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        for mt in PATRON.finditer(m):
            pos = mt.start(1)
            if pos % 4:
                continue
            total += 1
            valor = struct.unpack_from("<I", m, pos)[0]
            es_tag = False
            if pos % 8 == 4 and pos >= 4:
                previa = struct.unpack_from("<I", m, pos - 4)[0]
                es_tag = ((previa >> 28) & 7) in (0, 1, 2, 3, 4, 5, 6, 7) and (previa & 0xFFFF) != 0 and (previa & 0x0FFF0000) == 0
                if es_tag:
                    tags += 1
            if not solo_resumen and mostradas < maximo:
                ctx = bytes(m[max(0, pos - 8):pos + 12]).hex(" ")
                print(f"  {ruta} +0x{pos:X}: 0x{valor:08X}{'  TAG' if es_tag else ''}  [{ctx}]")
                mostradas += 1
    return total, tags


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("rutas", nargs="+")
    ap.add_argument("--max-por-archivo", type=int, default=20)
    ap.add_argument("--solo-resumen", action="store_true")
    a = ap.parse_args()
    archivos = []
    for r in a.rutas:
        if os.path.isdir(r):
            for raiz, _, nombres in os.walk(r):
                archivos += [os.path.join(raiz, n) for n in sorted(nombres)]
        else:
            archivos.append(r)
    resumen = []
    for ruta in archivos:
        try:
            total, tags = escanear(ruta, a.max_por_archivo, a.solo_resumen)
        except (OSError, ValueError) as e:
            print(f"no se pudo leer {ruta}: {e}", file=sys.stderr)
            continue
        if total:
            resumen.append((ruta, total, tags))
    print(f"\n{len(archivos)} archivos revisados, {len(resumen)} con coincidencias")
    for ruta, total, tags in sorted(resumen, key=lambda t: (-t[2], -t[1])):
        print(f"  {total:8d} coincidencias, {tags:6d} tipo TAG  {ruta}")


if __name__ == "__main__":
    main()
