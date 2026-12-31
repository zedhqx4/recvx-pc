#!/usr/bin/env python3
"""Propone correcciones de UV de piezas 2D mirando el CONTENIDO del atlas (requiere Pillow: pip install pillow).

Una pieza muestrea los texels de su rectangulo UV. Si la columna/fila del borde es relleno negro del atlas (casi negro) y la de al lado, dentro, es
arte (no negro), el rectangulo se pasa de largo: al ampliar el borde se ve como una linea negra. La herramienta mueve ese borde un texel hacia dentro
(hasta 4 texels) y recorta a [0, tamano de la textura] los UV que se salen del atlas. Escribe la tabla (mismo formato que uiuv_obj_to_table.py), un informe
y imagenes de superposicion (rojo = rectangulo actual de las piezas cambiadas, cian = propuesto, verde = sin cambios).

Uso: uiuv_autofix.py volcado1.tsv [volcado2.tsv ...] --atlas-dir CARPETA --out-dir SALIDA [--dark 12] [--light 28]
  --atlas-dir  carpeta con los volcados de textura recvx_tex_NN_g<Gindex>_f<fmt>.jpg/png/bmp
  Salida: SALIDA/ui_uv_table.auto.txt, SALIDA/uiuv_autofix_report.txt, SALIDA/overlay_g<Gindex>.png"""
import argparse
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import uiuv_common as uc

try:
    from PIL import Image, ImageDraw
except ImportError:
    sys.exit('Falta Pillow: py -m pip install pillow')


def line_mean(px, w, h, vertical, idx, lo, hi):
    """Luma media de la columna idx (vertical=True, filas lo..hi-1) o de la fila idx (columnas lo..hi-1)."""
    lo, hi = max(lo, 0), min(hi, w if not vertical else h)
    if hi <= lo or idx < 0 or idx >= (w if vertical else h):
        return None
    s = 0
    for k in range(lo, hi):
        s += px[idx, k] if vertical else px[k, idx]
    return s / float(hi - lo)


def solid_fraction(px, w, h, vertical, idx, lo, hi, thr=16):
    """Fraccion de pixeles de la columna/fila por encima de thr (no negros): una foto o un panel dan ~1, el trazo de una letra da poco."""
    lo, hi = max(lo, 0), min(hi, w if not vertical else h)
    if hi <= lo or idx < 0 or idx >= (w if vertical else h):
        return 0.0
    n = 0
    for k in range(lo, hi):
        if (px[idx, k] if vertical else px[k, idx]) > thr:
            n += 1
    return n / float(hi - lo)


def pad_count(px, w, h, vertical, start, step, lo, hi, dark, light, limit=4):
    """Texels de relleno negro desde el borde (start) hacia dentro (step = +1/-1). Solo cuenta si (1) lo oscuro tambien continua FUERA de la pieza
    (relleno del atlas, no un marco que sea arte), (2) justo despues viene arte solido (media > light y casi sin pixeles negros: una foto o un panel,
    no el margen de una letra de una fuente) y (3) lo quitado es poco (<= 8% de la pieza en ese eje). 0 = no tocar."""
    extent = hi - lo
    k = 0
    while k < limit:
        m = line_mean(px, w, h, vertical, start + step * k, lo, hi)
        if m is None or m >= dark:
            break
        k += 1
    if k == 0 or k >= limit or extent < 8:
        return 0
    nxt = line_mean(px, w, h, vertical, start + step * k, lo, hi)
    out = line_mean(px, w, h, vertical, start - step, lo, hi)
    if nxt is None or nxt <= light or out is None or out >= dark:
        return 0
    if solid_fraction(px, w, h, vertical, start + step * k, lo, hi) < 0.85:
        return 0
    return k


def refine(px, w, h, rect, dark, light):
    u0, u1, v0, v1 = rect
    why = []
    if u0 < 0 or v0 < 0 or u1 > w or v1 > h:
        why.append('fuera del atlas')
    u0, v0, u1, v1 = max(u0, 0.0), max(v0, 0.0), min(u1, float(w)), min(v1, float(h))
    cl, cr = int(math.floor(u0 + 1e-6)), int(math.ceil(u1 - 1e-6)) - 1
    rt, rb = int(math.floor(v0 + 1e-6)), int(math.ceil(v1 - 1e-6)) - 1
    if cr - cl < 3 or rb - rt < 3:
        return (u0, u1, v0, v1), why
    wd, ht = cr - cl + 1, rb - rt + 1
    k = pad_count(px, w, h, True, cl, 1, rt, rb + 1, dark, light)
    if k and k <= 0.08 * wd: u0 = float(cl + k); why.append('izq%d' % k)
    k = pad_count(px, w, h, True, cr, -1, rt, rb + 1, dark, light)
    if k and k <= 0.08 * wd: u1 = float(cr + 1 - k); why.append('der%d' % k)
    k = pad_count(px, w, h, False, rt, 1, cl, cr + 1, dark, light)
    if k and k <= 0.08 * ht: v0 = float(rt + k); why.append('arr%d' % k)
    k = pad_count(px, w, h, False, rb, -1, cl, cr + 1, dark, light)
    if k and k <= 0.08 * ht: v1 = float(rb + 1 - k); why.append('aba%d' % k)
    return (u0, u1, v0, v1), why


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dumps', nargs='+')
    ap.add_argument('--atlas-dir', required=True)
    ap.add_argument('--out-dir', required=True)
    ap.add_argument('--dark', type=float, default=12.0)
    ap.add_argument('--light', type=float, default=28.0)
    a = ap.parse_args()
    os.makedirs(a.out_dir, exist_ok=True)

    pieces, seen = [], set()
    for d in a.dumps:
        for p in uc.read_dump(d):
            if p.hash not in seen:
                seen.add(p.hash); pieces.append(p)
    atlas = {}
    rows, report, stats = [], [], {'total': 0, 'sin_atlas': 0, 'cambiadas': 0}
    marks = {}
    for p in pieces:
        stats['total'] += 1
        key = (p.gindex, p.tex_w, p.tex_h)
        if key not in atlas:
            path = uc.find_atlas(a.atlas_dir, p.gindex, p.tex_w, p.tex_h)
            im = Image.open(path) if path else None
            if im is not None and im.size != (p.tex_w, p.tex_h):
                im = None   # otra version de la textura: no se fia
            atlas[key] = (path, im, im.convert('L').load() if im else None)
        path, im, px = atlas[key]
        us = [q[0] for q in p.default_uv]; vs = [q[1] for q in p.default_uv]
        rect = (min(us), max(us), min(vs), max(vs))
        if px is None:
            stats['sin_atlas'] += 1
            continue
        new, why = refine(px, p.tex_w, p.tex_h, rect, a.dark, a.light)
        marks.setdefault(key, []).append((rect, new, bool(why)))
        if not why:
            continue
        def remap(val, lo, hi, nlo, nhi):
            if abs(val - lo) < 1e-3: return nlo
            if abs(val - hi) < 1e-3: return nhi
            return val
        final = [(remap(u, rect[0], rect[1], new[0], new[1]), remap(v, rect[2], rect[3], new[2], new[3])) for u, v in p.default_uv]
        stats['cambiadas'] += 1
        (x0, y0), (x1, y1) = p.xy(0), p.xy(p.n - 1)
        rows.append('P %016x %d %s   # g%d %dx%d (%.1f,%.1f)-(%.1f,%.1f) %s' % (
            p.hash, p.n, ' '.join('%.4f %.4f' % f for f in final), p.gindex, p.tex_w, p.tex_h, x0, y0, x1, y1, '+'.join(why)))
        report.append('g%d pieza %016x pantalla (%.0f,%.0f)-(%.0f,%.0f)  UV %.1f..%.1f x %.1f..%.1f -> %.1f..%.1f x %.1f..%.1f  [%s]' % (
            p.gindex, p.hash, x0, y0, x1, y1, rect[0], rect[1], rect[2], rect[3], new[0], new[1], new[2], new[3], ', '.join(why)))

    with open(os.path.join(a.out_dir, 'ui_uv_table.auto.txt'), 'w') as f:
        f.write('# ui_uv_table v1 propuesto por uiuv_autofix.py (borde de relleno negro del atlas movido un texel hacia dentro)\n')
        f.write('\n'.join(rows) + ('\n' if rows else ''))
    with open(os.path.join(a.out_dir, 'uiuv_autofix_report.txt'), 'w') as f:
        f.write('\n'.join(report) + '\n')
    for (g, w, h), lst in marks.items():
        im = atlas[(g, w, h)][1].convert('RGB').resize((w * 2, h * 2), Image.NEAREST)
        dr = ImageDraw.Draw(im)
        def box(r, col):
            x0, y0, x1, y1 = r[0] * 2, r[2] * 2, max(r[1] * 2 - 1, r[0] * 2), max(r[3] * 2 - 1, r[2] * 2)
            dr.rectangle([x0, y0, x1, y1], outline=col)
        for rect, new, changed in lst:
            if changed:
                box(rect, (255, 60, 60)); box(new, (60, 255, 255))
            else:
                box(rect, (60, 160, 60))
        im.save(os.path.join(a.out_dir, 'overlay_g%d.png' % g))
    print('piezas %(total)d, sin atlas utilizable %(sin_atlas)d, con borde corregido %(cambiadas)d' % stats)
    print('tabla: %s' % os.path.join(a.out_dir, 'ui_uv_table.auto.txt'))


if __name__ == '__main__':
    main()
