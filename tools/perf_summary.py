#!/usr/bin/env python3
"""Resumen de perf_frames.csv (INI perf_log=1): porcentaje de frames en 33.3 ms, histograma de intervalos y los peores frames."""
import csv, sys, collections
rows = list(csv.DictReader(open(sys.argv[1] if len(sys.argv) > 1 else "perf_frames.csv")))
rows = rows[30:]   # descarta el arranque
iv = [float(r["interval_ms"]) for r in rows]
n = len(iv)
if not n: sys.exit("sin datos")
tgt = 1000.0 / 30.0
ok = sum(1 for x in iv if abs(x - tgt) <= 1.0)
print(f"frames: {n}  media: {sum(iv)/n:.2f} ms  en {tgt:.1f}+-1 ms: {100*ok/n:.1f}%")
s = sorted(iv)
print("p50 %.1f  p95 %.1f  p99 %.1f  max %.1f" % (s[n//2], s[int(n*.95)], s[int(n*.99)], s[-1]))
h = collections.Counter(round(x / (1000.0/60.0)) for x in iv)
print("histograma (en vsyncs de 16.7 ms):", dict(sorted(h.items())))
vb = collections.Counter(int(r["vblanks"]) for r in rows if "vblanks" in r)
if vb: print("vblanks de juego por frame presentado:", dict(sorted(vb.items())))
marks=[(i,r) for i,r in enumerate(rows) if r.get("mark")=="1"]
for i,r in marks:
    print(f"\nMARCA F7 en frame {r['frame']}: intervalos alrededor:", [rows[j]["interval_ms"] for j in range(max(0,i-6),min(len(rows),i+3))], " vblanks:", [rows[j]["vblanks"] for j in range(max(0,i-6),min(len(rows),i+3))])
print("\npeores 15 frames:")
print("frame  interval  fuera_present  present  swap  tex_up  tex_kb  render   [pump misc flush rpresent]")
for r in sorted(rows, key=lambda r: -float(r["interval_ms"]))[:15]:
    print(f'{r["frame"]:>6} {float(r["interval_ms"]):8.1f} {float(r["outside_present_ms"]):13.1f} {float(r["present_ms"]):8.1f} {float(r["swap_ms"]):5.1f} {r["tex_uploads"]:>7} {r["tex_kb"]:>7}  {r["render_w"]}x{r["render_h"]}   [{r.get("pump_ms","-")} {r.get("misc_ms","-")} {r.get("flush_ms","-")} {r.get("rpresent_ms","-")}]')
