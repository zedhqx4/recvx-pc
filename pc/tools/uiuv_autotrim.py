#!/usr/bin/env python3
"""Detecta y corrige UV de piezas 2D que se pasan del arte del atlas y muestrean franjas negras (relleno) en su borde.

Para cada pieza con rectangulo UV alineado a los ejes, mira las lineas de texels de sus 4 bordes en el volcado del atlas: si la linea del borde es
(casi) negra y la siguiente no, recorta el rectangulo UV una linea (hasta --max-trim por lado). Texels fuera de la textura cuentan como negros.
La posicion en pantalla NO cambia: solo se ajustan las UV de los vertices (el arte se estira <1%).

Requiere Pillow (pip install pillow). Uso:
  uiuv_autotrim.py recvx_uiuv.tsv [mas.tsv ...] --atlas-dir CARPETA --out ui_uv_table.txt [--report informe.txt]
Opciones: --black 4 (brillo medio 0..255 por debajo del cual una linea es negra)  --max-trim 2  --min-size 16 (texels minimos del eje a recortar)"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import uiuv_common as uc


class Atlas:
    def __init__(self, path):
        from PIL import Image
        im = Image.open(path).convert('L')
        self.w, self.h = im.size
        self.px = im.load()

    def col(self, c, v0, v1):
        if c < 0 or c >= self.w:
            return 0.0
        v0, v1 = max(v0, 0), min(v1, self.h)
        return sum(self.px[c, r] for r in range(v0, v1)) / max(v1 - v0, 1)

    def row(self, r, u0, u1):
        if r < 0 or r >= self.h:
            return 0.0
        u0, u1 = max(u0, 0), min(u1, self.w)
        return sum(self.px[c, r] for c in range(u0, u1)) / max(u1 - u0, 1)


def trim_axis(line, a, b, black, max_trim, min_size):
    """line(i): brillo medio de la linea i. Rectangulo [a, b) en texels. Devuelve (a2, b2)."""
    if b - a < min_size:
        return a, b
    for _ in range(max_trim):
        m, nxt = line(a), line(a + 1)
        if m < black and nxt > m * 3 + 4 and b - a > 2:
            a += 1
        else:
            break
    for _ in range(max_trim):
        m, nxt = line(b - 1), line(b - 2)
        if m < black and nxt > m * 3 + 4 and b - a > 2:
            b -= 1
        else:
            break
    return a, b


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dumps', nargs='+')
    ap.add_argument('--atlas-dir', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--report')
    ap.add_argument('--black', type=float, default=4.0)
    ap.add_argument('--max-trim', type=int, default=2)
    ap.add_argument('--min-size', type=int, default=16)
    a = ap.parse_args()

    pieces = {}
    for d in a.dumps:
        for p in uc.read_dump(d):
            pieces[p.hash] = p
    atlases, rows, rep = {}, [], []
    stats = {'piezas': len(pieces), 'sin atlas': 0, 'no alineada/entera': 0, 'recortadas': 0}
    side = {'izq': 0, 'der': 0, 'arriba': 0, 'abajo': 0}
    for p in sorted(pieces.values(), key=lambda q: (q.gindex, q.verts[0][1], q.verts[0][0])):
        key = (p.gindex, p.tex_w, p.tex_h)
        if key not in atlases:
            path = uc.find_atlas(a.atlas_dir, p.gindex, p.tex_w, p.tex_h)
            atlases[key] = Atlas(path) if path else None
        at = atlases[key]
        if at is None:
            stats['sin atlas'] += 1
            continue
        us = [u for u, _ in p.default_uv]
        vs = [v for _, v in p.default_uv]
        umin, umax, vmin, vmax = min(us), max(us), min(vs), max(vs)
        corner = all((abs(u - umin) < 0.02 or abs(u - umax) < 0.02) and (abs(v - vmin) < 0.02 or abs(v - vmax) < 0.02) for u, v in p.default_uv)
        integral = all(abs(x - round(x)) < 0.02 for x in (umin, umax, vmin, vmax))
        if not (corner and integral) or umax - umin < 1 or vmax - vmin < 1:
            stats['no alineada/entera'] += 1
            continue
        u0, u1, v0, v1 = int(round(umin)), int(round(umax)), int(round(vmin)), int(round(vmax))
        nu0, nu1 = trim_axis(lambda c: at.col(c, v0, v1), u0, u1, a.black, a.max_trim, a.min_size)
        nv0, nv1 = trim_axis(lambda r: at.row(r, u0, u1), v0, v1, a.black, a.max_trim, a.min_size)
        if (nu0, nu1, nv0, nv1) == (u0, u1, v0, v1):
            continue
        stats['recortadas'] += 1
        side['izq'] += nu0 - u0 > 0
        side['der'] += u1 - nu1 > 0
        side['arriba'] += nv0 - v0 > 0
        side['abajo'] += v1 - nv1 > 0
        final = [(float(nu0 if abs(u - umin) < abs(u - umax) else nu1), float(nv0 if abs(v - vmin) < abs(v - vmax) else nv1))
                 for u, v in p.default_uv]
        (x0, y0), (x1, y1) = p.xy(0), p.xy(p.n - 1)
        rows.append('P %016x %d %s   # g%d %dx%d (%.0f,%.0f)-(%.0f,%.0f) u %d-%d->%d-%d v %d-%d->%d-%d' % (
            p.hash, p.n, ' '.join('%.4f %.4f' % f for f in final), p.gindex, p.tex_w, p.tex_h, x0, y0, x1, y1,
            u0, u1, nu0, nu1, v0, v1, nv0, nv1))
        rep.append('g%d pieza (%.0f,%.0f)-(%.0f,%.0f): u %d..%d -> %d..%d, v %d..%d -> %d..%d' % (
            p.gindex, x0, y0, x1, y1, u0, u1, nu0, nu1, v0, v1, nv0, nv1))
    with open(a.out, 'w') as f:
        f.write('# ui_uv_table v1 (generada por uiuv_autotrim.py: recorta franjas negras de borde en UV)\n')
        f.write('\n'.join(rows) + ('\n' if rows else ''))
    summary = '%d piezas: %d recortadas (lados: %s), %d sin atlas, %d no alineadas/enteras -> %s' % (
        stats['piezas'], stats['recortadas'], side, stats['sin atlas'], stats['no alineada/entera'], a.out)
    print(summary)
    if a.report:
        with open(a.report, 'w') as f:
            f.write(summary + '\n' + '\n'.join(rep) + '\n')


if __name__ == '__main__':
    main()
