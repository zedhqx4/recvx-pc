#!/usr/bin/env bash
# Compara las llamadas OpenGL del renderer de una rama contra una referencia, sin ventana ni juego (GL falso que las registra).
# Uso:   SDL3_INCLUDE=<carpeta que contiene SDL3/SDL.h> pc/tools/gfx_trace/run.sh [referencia-git]   (por defecto origin/milestone/0.9.327, la ultima version con el renderer en un solo archivo: optimizacion ya es la version separada)
# Salida: una linea por configuracion; todas deben decir GL-igual y logs-igual. Se usa al mover codigo de pc_renderer.c a un backend
# (ver coord/PLAN_BACKENDS.md): si una rebanada cambia aunque sea una llamada GL, aqui se ve.
set -euo pipefail
REF="${1:-origin/milestone/0.9.327}"
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"; HERE="$ROOT/pc/tools/gfx_trace"
: "${SDL3_INCLUDE:?define SDL3_INCLUDE con la carpeta que contiene SDL3/SDL.h}"
W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
CF="-w -include stdint.h -include stddef.h -I$SDL3_INCLUDE -I$ROOT/pc/include -I$ROOT/pc/src -I$ROOT/pc/src/gfx/gl -I$ROOT/src -I$ROOT -DPC_NATIVE_LONG"
cd "$ROOT"
python3 "$HERE/gen_fake.py" pc/src/gfx/gl/pc_gl.h "$W/fakegl.c"
git show "$REF:pc/src/pc_renderer.c" > "$W/old_renderer.c"
for f in fakegl:"$W/fakegl.c" stubs:"$HERE/stubs.c" driver:"$HERE/driver.c" old:"$W/old_renderer.c"; do gcc $CF -c "${f#*:}" -o "$W/${f%%:*}.o"; done
gcc $CF -c pc/src/pc_renderer.c -o "$W/new.o"
BACKEND=""; for b in pc/src/gfx/gl/pc_gfx_gl.c; do [ -f "$b" ] && { gcc $CF -c "$b" -o "$W/gfx.o"; BACKEND="$W/gfx.o"; }; done
cp "$W/old.o" "$W/old.o.keep"; gcc "$W/driver.o" "$W/old.o" "$W/stubs.o" "$W/fakegl.o" -lm -o "$W/run_old"
gcc "$W/driver.o" "$W/new.o" $BACKEND "$W/stubs.o" "$W/fakegl.o" -lm -o "$W/run_new"
bad=0
for pair in "" "FAKE_FBO_FAIL=1" "FAKE_FBO_FAIL=3" "FAKE_SHADER_FAIL=1" "FAKE_LINK_FAIL=1" "FAKE_FBO_FAIL=4" "FAKE_FBO_FAIL=5" "FAKE_FBO_AT=3" "FAKE_FBO_AT=4" "FAKE_FBO_AT=6" "FAKE_FBO_AT=7" "FAKE_FBO_AT=14" "FAKE_FBO_AT=15" "FAKE_LINK_AFTER=1" "FAKE_LINK_AFTER=2" "FAKE_LINK_AFTER=3" "FAKE_LINK_AFTER=4" "FAKE_PERF=1" "FAKE_PERF=1 FAKE_PROFILE=1"; do
  for ini in "" "color_buffer_bits=8,z_float=1" "z_quant=1,model_precise=1" "z_quant_local=1,tex_verify=1,present_ntsc=1" "gs_int_mod=1,gs_int_fog=1,line_quads=1" "render_texture_scale=1,burst_log_frames=1" "render_texture_scale=4,render=512x448" "motion_blur=1" "motion_blur=1,motion_blur_strength=70,present_ntsc=1,present_ntsc_pct=60,present_dither=0" "RGBRange=2,image_brightness=0.1,image_contrast=1.1,image_gamma=1.2,present_dither_amp=50"; do
    (cd "$W" && env $pair TESTINI="$ini" ./run_old "$W/o.txt" 2>/dev/null; env $pair TESTINI="$ini" ./run_new "$W/n.txt" 2>/dev/null)
    # glGetString se ignora: pcRendererPerfInfo las pedia como argumentos de un snprintf (orden sin definir en C, distinto segun el compilador).
    grep -v '^# ' "$W/o.txt" | grep -v '^glGetString' > "$W/og"; grep -v '^# ' "$W/n.txt" | grep -v '^glGetString' > "$W/ng"
    grep '^# ' "$W/o.txt" | sort > "$W/ol"; grep '^# ' "$W/n.txt" | sort > "$W/nl"
    g=GL-igual; cmp -s "$W/og" "$W/ng" || { g=GL-DIFIERE; bad=1; }
    l=logs-igual; cmp -s "$W/ol" "$W/nl" || { l=LOGS-DIFIEREN; bad=1; }
    echo "$g($(wc -l < "$W/ng")) $l | ${pair:-normal} | ${ini:-defecto}"
  done
done
[ $bad = 0 ] && echo "TODO IGUAL contra $REF" || { echo "HAY DIFERENCIAS contra $REF"; exit 1; }
