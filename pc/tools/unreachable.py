"""Mide el codigo inalcanzable (aviso MSVC C4702) en las fuentes del port PC. Solo lee: no modifica el arbol.

uso: python pc/tools/unreachable.py [-o informe.txt] [archivos...]   (por defecto: todas las fuentes del juego y de pc/src)
C4702 lo emite el generador de codigo (no sale con /Zs), asi que se compila de verdad (/O2) a una carpeta temporal.
Informe: por archivo, lineas con aviso (sin duplicados: un mismo .h puede aparecer en varios .c) y total.
Cada linea marcada es el INICIO de un tramo inalcanzable; ver G4 s.7 y coord/PLAN_G5_CAPAS.md antes de borrar nada.
"""
import argparse, os, re, sys, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(__file__))
import common, fetch_deps, msvc

WARN = re.compile(r"^(.*)\((\d+)\)\s*:\s*warning C4702")


def compile_one(args):
    src, flags, outdir = args
    obj = os.path.join(outdir, common.rel(src).replace("/", "_")[:-2] + ".obj")
    r = msvc.run(["cl"] + flags + common.extra_flags(src) + ["/c", "/Fo" + obj, src], capture_output=True, text=True,
                 errors="replace", cwd=common.ROOT)
    hits = []
    for l in (r.stdout + r.stderr).splitlines():
        m = WARN.match(l)
        if m:
            p = m.group(1).strip()
            p = os.path.relpath(p, common.ROOT).replace("\\", "/") if os.path.isabs(p) else p.replace("\\", "/")
            hits.append((p, int(m.group(2))))
    failed = r.returncode != 0
    return src, hits, failed


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--out", default=os.path.join(common.ROOT, "build_pc", "unreachable_c4702.txt"))
    ap.add_argument("files", nargs="*")
    a = ap.parse_args()
    common.sync_katana()
    fetch_deps.fetch()
    sdl = fetch_deps.sdl3_dir()
    flags = common.CFLAGS + ["/arch:SSE2", "/w34702", "/O2", "/GF-", "/MD"] + common.include_flags() + \
        ["/I" + os.path.join(sdl, "include")]
    sources = [os.path.abspath(f) for f in a.files] or (common.game_sources() + common.pc_sources())
    tmp = tempfile.mkdtemp(prefix="c4702_")
    allhits, failed = {}, []
    try:
        with ThreadPoolExecutor(os.cpu_count()) as ex:
            for src, hits, bad in ex.map(compile_one, [(s, flags, tmp) for s in sources]):
                if bad:
                    failed.append(common.rel(src))
                for p, ln in hits:
                    allhits.setdefault(p, set()).add(ln)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    total = sum(len(v) for v in allhits.values())
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("# C4702 (codigo inalcanzable). %d lineas en %d archivos; %d fuentes no compilaron\n" %
                (total, len(allhits), len(failed)))
        for p in sorted(allhits, key=lambda k: -len(allhits[k])):
            f.write("%5d  %s\n" % (len(allhits[p]), p))
        f.write("\n# detalle: archivo: lineas\n")
        for p in sorted(allhits):
            f.write("%s: %s\n" % (p, " ".join(str(x) for x in sorted(allhits[p]))))
        for p in failed:
            f.write("# NO COMPILO: %s\n" % p)
    print("C4702: %d lineas en %d archivos -> %s" % (total, len(allhits), a.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
