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
if "dwm_refresh" in rows[0]:
    dr = collections.Counter(int(r["dwm_refresh"]) for r in rows)
    print("vblanks REALES del monitor entre presentaciones (2 = ritmo correcto, 3 = un frame se mostro un vblank tarde, 1 = adelantado):", dict(sorted(dr.items())))
    print("DWM: frames tarde=%d perdidos=%d fallados=%d (suma de deltas)" % (sum(int(r["dwm_late"]) for r in rows), sum(int(r["dwm_dropped"]) for r in rows), sum(int(r["dwm_missed"]) for r in rows)))
    sv = sorted(float(r["since_vblank_ms"]) for r in rows if float(r["since_vblank_ms"]) >= 0)
    if sv: print("ms desde el ultimo vblank al presentar: p5 %.2f p50 %.2f p95 %.2f (cerca de 0 o de 16.7 = riesgo de saltar de vblank)" % (sv[len(sv)//20], sv[len(sv)//2], sv[len(sv)*19//20]))
    odd = [r for r in rows if int(r["dwm_refresh"]) != 2]
    print("frames con dwm_refresh != 2:", len(odd), [(r["frame"], r["dwm_refresh"]) for r in odd[:40]])
marks=[(i,r) for i,r in enumerate(rows) if r.get("mark")=="1"]
for i,r in marks:
    print(f"\nMARCA F7 en frame {r['frame']}: intervalos alrededor:", [rows[j]["interval_ms"] for j in range(max(0,i-6),min(len(rows),i+3))], " vblanks:", [rows[j]["vblanks"] for j in range(max(0,i-6),min(len(rows),i+3))])
print("\npeores 15 frames:")
print("frame  interval  fuera_present  present  swap  tex_up  tex_kb  render   [pump misc flush rpresent]  [cpu_mcyc sleep over work faults ws_mb dry]")
for r in sorted(rows, key=lambda r: -float(r["interval_ms"]))[:15]:
    print(f'{r["frame"]:>6} {float(r["interval_ms"]):8.1f} {float(r["outside_present_ms"]):13.1f} {float(r["present_ms"]):8.1f} {float(r["swap_ms"]):5.1f} {r["tex_uploads"]:>7} {r["tex_kb"]:>7}  {r["render_w"]}x{r["render_h"]}   [{r.get("pump_ms","-")} {r.get("misc_ms","-")} {r.get("flush_ms","-")} {r.get("rpresent_ms","-")}]  [{r.get("cpu_mcyc","-")} {r.get("sleep_ms","-")} {r.get("sleep_over_ms","-")} {r.get("work_ms","-")} {r.get("faults","-")} {r.get("ws_mb","-")} {r.get("audio_dry","-")}]')

print("""
Como leerlo: en un frame lento, cpu_mcyc ~ 0 = el hilo principal estaba BLOQUEADO (espera de driver/disco/lock); cpu_mcyc alto
(en un FX-8350 a ~4 GHz: 1 ms = ~4 Mcyc, 33 ms = ~130 Mcyc) = estaba TRABAJANDO. sleep_over = cuanto se paso el temporizador de pcOsSleep.
work_ms = tiempo de juego sin la espera de ritmo. Pilas de los congelamientos, lecturas de disco, texturas, eventos de ventana,
audio y marcas F7: perf_events.txt. GPU/driver/INI: perf_env.txt.""")
