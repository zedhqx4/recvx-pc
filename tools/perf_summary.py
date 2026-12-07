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
if "vwaits" in rows[0]:
    big = [r for r in rows if float(r["interval_ms"]) > 45.0]
    print("\nframes de > 45 ms (3+ vblanks): %d. Columnas: cpu_mcyc, vwait_ms (tiempo esperando el vblank real), catchup_ticks (vblanks recuperados tarde), late_max_ms, tick_to_present_ms (ms desde el ultimo vblank virtual hasta presentar)" % len(big))
    for r in big[:25]:
        print("  frame %s t=%.1fs interval=%s cpu=%s vwaits=%s vwait_ms=%s catchup=%s late_max=%s tick_to_present=%s tex=%s" % (r["frame"], float(r["t_ms"]) / 1000.0, r["interval_ms"], r["cpu_mcyc"], r["vwaits"], r["vwait_ms"], r["catchup_ticks"], r["late_max_ms"], r["tick_to_present_ms"], r["tex_uploads"]))
    if len(big) > 1:
        gaps = [int(b["frame"]) - int(a["frame"]) for a, b in zip(big, big[1:])]
        print("  separacion entre ellos en frames (multiplos de 120 = 4 s sugieren un evento periodico del juego):", gaps[:40])
    tp = sorted(float(r["tick_to_present_ms"]) for r in rows if float(r["tick_to_present_ms"]) >= 0)
    if tp: print("  tick_to_present_ms: p5 %.2f p50 %.2f p95 %.2f p99 %.2f max %.2f" % (tp[len(tp)//20], tp[len(tp)//2], tp[len(tp)*19//20], tp[len(tp)*99//100], tp[-1]))
marks=[(i,r) for i,r in enumerate(rows) if r.get("mark")=="1"]
for i,r in marks:
    print(f"\nMARCA F7 en frame {r['frame']}: intervalos alrededor:", [rows[j]["interval_ms"] for j in range(max(0,i-6),min(len(rows),i+3))], " vblanks:", [rows[j]["vblanks"] for j in range(max(0,i-6),min(len(rows),i+3))])
print("\npeores 15 frames:")
print("frame  interval  fuera_present  present  swap  tex_up  tex_kb  render   [pump misc flush rpresent]  [cpu_mcyc sleep over work faults ws_mb dry]")
for r in sorted(rows, key=lambda r: -float(r["interval_ms"]))[:15]:
    print(f'{r["frame"]:>6} {float(r["interval_ms"]):8.1f} {float(r["outside_present_ms"]):13.1f} {float(r["present_ms"]):8.1f} {float(r["swap_ms"]):5.1f} {r["tex_uploads"]:>7} {r["tex_kb"]:>7}  {r["render_w"]}x{r["render_h"]}   [{r.get("pump_ms","-")} {r.get("misc_ms","-")} {r.get("flush_ms","-")} {r.get("rpresent_ms","-")}]  [{r.get("cpu_mcyc","-")} {r.get("sleep_ms","-")} {r.get("sleep_over_ms","-")} {r.get("work_ms","-")} {r.get("faults","-")} {r.get("ws_mb","-")} {r.get("audio_dry","-")}]')

print("""
Los eventos "gpu_slow"/"gpu_stats" de perf_events.txt dan el tiempo de GPU por frame (>16 ms) y un resumen cada 600 frames.\nComo leerlo: en un frame lento, cpu_mcyc ~ 0 = el hilo principal estaba BLOQUEADO (espera de driver/disco/lock); cpu_mcyc alto
(en un FX-8350 a ~4 GHz: 1 ms = ~4 Mcyc, 33 ms = ~130 Mcyc) = estaba TRABAJANDO. sleep_over = cuanto se paso el temporizador de pcOsSleep.
work_ms = tiempo de juego sin la espera de ritmo. Pilas de los congelamientos, lecturas de disco, texturas, eventos de ventana,
audio y marcas F7: perf_events.txt. GPU/driver/INI: perf_env.txt.""")
