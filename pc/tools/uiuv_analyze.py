#!/usr/bin/env python3
"""Informe de las piezas 2D de uno o varios volcados (recvx_uiuv.tsv): que tipos hay, cuales no tienen escala 1:1, cuales solapan con otras,
y (con las imagenes de los atlas, recvx_tex_NN_g<Gindex>_f<fmt>.jpg) cuales tienen un borde de su rectangulo UV sobre texels negros/de relleno
o fuera de la textura. Con --overlay-dir dibuja los rectangulos UV sobre cada atlas (verde = bien, rojo = sospechosa).
Uso: uiuv_analyze.py volcado.tsv [mas.tsv ...] [--atlas-dir DIR] [--overlay-dir DIR]     (PIL es opcional: sin el, se omite lo de imagen)"""
import argparse
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import uiuv_common as uc

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = None


def uv_rect(p):
    us = [u for u, v in p.default_uv]
    vs = [v for u, v in p.default_uv]
    return min(us), min(vs), max(us), max(vs)


def scr_rect(p):
    xs = [x / 16.0 for x, y, u, v in p.verts]
    ys = [y / 16.0 for x, y, u, v in p.verts]
    return min(xs), min(ys), max(xs), max(ys)


def find_atlas(adir, g):
    if not adir:
        return None
    rx = re.compile(r'_g%d_f\d+\.(jpg|jpeg|png|bmp)$' % g, re.I)
    for n in sorted(os.listdir(adir)):
        if rx.search(n):
            return os.path.join(adir, n)
    return None


def line_mean(img, axis, idx, a, b):
    """brillo medio de una fila (axis=0) o columna (axis=1) del atlas entre a y b (texels, enteros)"""
    w, h = img.size
    px = img.load()
    vals = []
    if axis == 0:
        y = min(max(idx, 0), h - 1)
        for x in range(max(a, 0), min(b, w)):
            r, g, bl = px[x, y][:3]
            vals.append((r + g + bl) / 3.0)
    else:
        x = min(max(idx, 0), w - 1)
        for y in range(max(a, 0), min(b, h)):
            r, g, bl = px[x, y][:3]
            vals.append((r + g + bl) / 3.0)
    return sum(vals) / len(vals) if vals else 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dumps', nargs='+')
    ap.add_argument('--atlas-dir')
    ap.add_argument('--overlay-dir')
    a = ap.parse_args()
    for path in a.dumps:
        pieces = uc.read_dump(path)
        print('=' * 78)
        print('%s: %d piezas' % (os.path.basename(path), len(pieces)))
        by_g = collections.defaultdict(list)
        for p in pieces:
            by_g[p.gindex].append(p)
        for g, lst in sorted(by_g.items(), key=lambda kv: -len(kv[1])):
            kinds = collections.Counter('topo%d %s n%d' % (p.topology, 'FST' if p.fst else 'ST', p.n) for p in lst)
            atlas = find_atlas(a.atlas_dir, g)
            print('\n-- Gindex %d (%dx%d): %d piezas  [%s]  atlas: %s' % (
                g, lst[0].tex_w, lst[0].tex_h, len(lst), ', '.join('%s x%d' % kv for kv in kinds.items()),
                os.path.basename(atlas) if atlas else 'NO ENCONTRADO'))
            img = Image.open(atlas).convert('RGB') if (atlas and Image) else None
            if img and img.size != (lst[0].tex_w, lst[0].tex_h):
                print('   aviso: la imagen del atlas mide %dx%d y la textura %dx%d (se reescalan los rectangulos)' % (
                    img.size + (lst[0].tex_w, lst[0].tex_h)))
            sx = img.size[0] / float(lst[0].tex_w) if img else 1.0
            sy = img.size[1] / float(lst[0].tex_h) if img else 1.0
            flagged = []
            for i, p in enumerate(lst):
                u0, v0, u1, v1 = uv_rect(p)
                x0, y0, x1, y1 = scr_rect(p)
                why = []
                sw, sh, uw, uh = x1 - x0, y1 - y0, u1 - u0, v1 - v0
                if sw > 0.5 and uw > 0.5 and abs(uw / sw - 1.0) > 0.01:
                    why.append('escala u %.3f' % (uw / sw))
                if sh > 0.5 and uh > 0.5 and abs(uh / sh - 1.0) > 0.01:
                    why.append('escala v %.3f' % (uh / sh))
                if u0 < -0.01 or v0 < -0.01 or u1 > p.tex_w + 0.01 or v1 > p.tex_h + 0.01:
                    why.append('UV fuera de la textura')
                if img and uw >= 3 and uh >= 3:
                    iu0, iv0, iu1, iv1 = int(u0 * sx), int(v0 * sy), int(u1 * sx), int(v1 * sy)
                    for name, axis, idx, inner, lo, hi in (('izq', 1, iu0, iu0 + 1, iv0, iv1), ('der', 1, iu1 - 1, iu1 - 2, iv0, iv1),
                                                           ('arr', 0, iv0, iv0 + 1, iu0, iu1), ('aba', 0, iv1 - 1, iv1 - 2, iu0, iu1)):
                        edge = line_mean(img, axis, idx, lo, hi)
                        nxt = line_mean(img, axis, inner, lo, hi)
                        if edge < 12 and nxt > 40:
                            why.append('borde %s negro' % name)
                if why:
                    flagged.append((i, p, why))
            print('   sospechosas: %d de %d' % (len(flagged), len(lst)))
            for i, p, why in flagged[:25]:
                x0, y0, x1, y1 = scr_rect(p)
                u0, v0, u1, v1 = uv_rect(p)
                print('     #%d pantalla (%.1f,%.1f)-(%.1f,%.1f) UV (%.1f,%.1f)-(%.1f,%.1f): %s' % (i, x0, y0, x1, y1, u0, v0, u1, v1, '; '.join(why)))
            if len(flagged) > 25:
                print('     ... %d mas' % (len(flagged) - 25))
            if img and a.overlay_dir:
                os.makedirs(a.overlay_dir, exist_ok=True)
                ov = img.copy()
                dr = ImageDraw.Draw(ov)
                bad = set(i for i, _, _ in flagged)
                for i, p in enumerate(lst):
                    u0, v0, u1, v1 = uv_rect(p)
                    dr.rectangle([u0 * sx, v0 * sy, u1 * sx, v1 * sy], outline=(255, 40, 40) if i in bad else (40, 255, 40))
                out = os.path.join(a.overlay_dir, '%s_g%d.png' % (os.path.splitext(os.path.basename(path))[0], g))
                ov.save(out)
                print('   overlay: ' + out)
        # solapes finos entre piezas de la misma pantalla (p. ej. mitades que se pisan 1 px)
        thin = []
        P = pieces
        for i in range(len(P)):
            ax0, ay0, ax1, ay1 = scr_rect(P[i])
            if ax1 - ax0 < 16 or ay1 - ay0 < 16:
                continue
            for j in range(i + 1, len(P)):
                bx0, by0, bx1, by1 = scr_rect(P[j])
                if bx1 - bx0 < 16 or by1 - by0 < 16:
                    continue
                ow, oh = min(ax1, bx1) - max(ax0, bx0), min(ay1, by1) - max(ay0, by0)
                if ow > 0 and oh > 0 and (ow <= 2 or oh <= 2) and min(ow, oh) > 0:
                    thin.append((i, j, ow, oh))
        print('\nsolapes finos (<=2 px) entre piezas grandes: %d' % len(thin))
        for i, j, ow, oh in thin[:12]:
            print('   #%d (%s) y #%d (%s): solape %.1f x %.1f px' % (i, scr_rect(P[i]), j, scr_rect(P[j]), ow, oh))


if __name__ == '__main__':
    main()
