#!/usr/bin/env python3
"""Genera filas `E <hash16> <mascara>` para ui_uv_table.txt a partir de volcados recvx_uiuv.tsv (F8).

Problema: ui_uv_clamp acota cada pieza a sus propios texels (inset de 0.5 texel). A escala > 1x eso deja un escalon duro en la costura
entre dos piezas contiguas del MISMO arte (marcos y botones de 9 piezas), porque el filtro bilineal no puede mezclar con el texel vecino.
Si en la costura la pieza vecina muestra exactamente el texel que hay al otro lado en el atlas (UV continuas), ese borde se puede dejar
abierto (sin inset) y el resultado es el mismo que ampliar la imagen 1x. Los bordes cuya vecina usa otro arte siguen cerrados.

Mascara (en espacio UV de la pieza, no de pantalla): 1 = borde u minimo, 2 = borde v minimo, 4 = borde u maximo, 8 = borde v maximo.
Solo piezas rectangulares alineadas a los ejes (sprite de 2 vertices o quad de 4). Cada volcado se analiza por separado (vecinas = piezas
del mismo volcado y la misma textura); las mascaras de un mismo hash se combinan con OR.

Uso: uiuv_edges.py volcado1.tsv [volcado2.tsv ...] -o ui_uv_table.edges.txt [--base ui_uv_table.validated.txt] [--stats]
"""
import argparse
import sys


def parse(path):
    pieces = []
    for line in open(path, encoding="utf-8", errors="replace"):
        if not line.startswith("P\t"):
            continue
        t = line.rstrip("\n").split("\t")
        n = int(t[7])
        v = [int(x) for x in t[8:8 + 4 * n]]
        X, Y, U, V = v[0::4], v[1::4], v[2::4], v[3::4]
        pieces.append(dict(hash=t[1], g=t[2], n=n, X=X, Y=Y, U=U, V=V))
    return pieces


def rect(p):
    """(x0,y0,x1,y1, u(x0), u(x1), v(y0), v(y1)) en unidades 1/16 o None si no es un rectangulo alineado."""
    X, Y, U, V = p["X"], p["Y"], p["U"], p["V"]
    if p["n"] not in (2, 4):
        return None
    x0, x1, y0, y1 = min(X), max(X), min(Y), max(Y)
    if x0 == x1 or y0 == y1:
        return None
    if any(x not in (x0, x1) or y not in (y0, y1) for x, y in zip(X, Y)):
        return None

    def at(xv, yv, arr):
        vals = {arr[i] for i in range(p["n"]) if X[i] == xv and (yv is None or Y[i] == yv)}
        return vals

    # sprite de 2 vertices: esquinas opuestas
    if p["n"] == 2:
        if X[0] == X[1] or Y[0] == Y[1]:
            return None
        ua = U[0] if X[0] == x0 else U[1]
        ub = U[0] if X[0] == x1 else U[1]
        va = V[0] if Y[0] == y0 else V[1]
        vb = V[0] if Y[0] == y1 else V[1]
        return (x0, y0, x1, y1, ua, ub, va, vb)
    ua = at(x0, None, U)
    ub = at(x1, None, U)
    va = at(None, y0, V) if False else {V[i] for i in range(4) if Y[i] == y0}
    vb = {V[i] for i in range(4) if Y[i] == y1}
    if len(ua) != 1 or len(ub) != 1 or len(va) != 1 or len(vb) != 1:
        return None   # UV no alineadas con los ejes (rotada o cizallada)
    return (x0, y0, x1, y1, ua.pop(), ub.pop(), va.pop(), vb.pop())


def covers(intervals, lo, hi):
    intervals = sorted(i for i in intervals if i[1] > i[0])
    pos = lo
    for a, b in intervals:
        if a > pos:
            return False
        pos = max(pos, b)
        if pos >= hi:
            return True
    return pos >= hi


def analyse(pieces):
    rs = []
    for p in pieces:
        r = rect(p)
        rs.append((p, r))
    masks = {}
    for ia, (pa, ra) in enumerate(rs):
        if ra is None:
            continue
        x0, y0, x1, y1, ua, ub, va, vb = ra
        dux = (ub - ua) / (x1 - x0)
        dvy = (vb - va) / (y1 - y0)
        # cuatro bordes de pantalla: (lado, pantalla fija, eje, rango)
        sides = {
            "L": [], "R": [], "T": [], "B": [],
        }
        for ib, (pb, rb) in enumerate(rs):
            if ia == ib or rb is None or pb["g"] != pa["g"]:
                continue
            bx0, by0, bx1, by1, bua, bub, bva, bvb = rb
            bdu = (bub - bua) / (bx1 - bx0)
            bdv = (bvb - bva) / (by1 - by0)
            if abs(bdu - dux) > 1e-9 or abs(bdv - dvy) > 1e-9:
                continue
            ya, yb = max(y0, by0), min(y1, by1)
            xa, xb = max(x0, bx0), min(x1, bx1)
            # vecina a la izquierda: su borde derecho toca nuestro borde izquierdo y su u alli = nuestro u alli
            if bx1 == x0 and yb > ya and bub == ua and abs((bva + (ya - by0) * bdv) - (va + (ya - y0) * dvy)) < 1e-6:
                sides["L"].append((ya, yb))
            if bx0 == x1 and yb > ya and bua == ub and abs((bva + (ya - by0) * bdv) - (va + (ya - y0) * dvy)) < 1e-6:
                sides["R"].append((ya, yb))
            if by1 == y0 and xb > xa and bvb == va and abs((bua + (xa - bx0) * bdu) - (ua + (xa - x0) * dux)) < 1e-6:
                sides["T"].append((xa, xb))
            if by0 == y1 and xb > xa and bva == vb and abs((bua + (xa - bx0) * bdu) - (ua + (xa - x0) * dux)) < 1e-6:
                sides["B"].append((xa, xb))
        open_side = {
            "L": covers(sides["L"], y0, y1), "R": covers(sides["R"], y0, y1),
            "T": covers(sides["T"], x0, x1), "B": covers(sides["B"], x0, x1),
        }
        m = 0
        # pantalla -> UV: du>0 => izquierda = u minimo; du<0 => izquierda = u maximo (espejo); idem en v
        if open_side["L"]: m |= 1 if dux > 0 else 4
        if open_side["R"]: m |= 4 if dux > 0 else 1
        if open_side["T"]: m |= 2 if dvy > 0 else 8
        if open_side["B"]: m |= 8 if dvy > 0 else 2
        if m:
            masks[pa["hash"]] = masks.get(pa["hash"], 0) | m
    return masks


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dumps", nargs="+")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--base", help="tabla existente cuyas filas P se copian al principio")
    ap.add_argument("--stats", action="store_true")
    a = ap.parse_args()

    allm = {}
    for path in a.dumps:
        pcs = parse(path)
        m = analyse(pcs)
        for h, v in m.items():
            allm[h] = allm.get(h, 0) | v
        if a.stats:
            print("%s: %d piezas, %d con algun borde abierto" % (path, len(pcs), len(m)), file=sys.stderr)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("# ui_uv_table.txt - filas P (UV corregidas) y E (bordes abiertos). E <hash16> <mascara: 1 umin, 2 vmin, 4 umax, 8 vmax>\n")
        if a.base:
            for line in open(a.base, encoding="utf-8"):
                if line.startswith("P "):
                    f.write(line if line.endswith("\n") else line + "\n")
        for h in sorted(allm):
            f.write("E %s %d\n" % (h, allm[h]))
    print("escrito %s: %d filas E" % (a.out, len(allm)), file=sys.stderr)


if __name__ == "__main__":
    main()
