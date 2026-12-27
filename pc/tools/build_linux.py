#!/usr/bin/env python3
"""Compile the PC port on Linux with gcc or clang in 32 bits (build_pc/linux/).

usage: python3 pc/tools/build_linux.py [--check] [--debug] [--clean] [--backend gl] [--game-only|--pc-only]
                                       [--sdl-include DIR] [--cc gcc] [--link --sdl-lib DIR] [-j N]

The port is 32-bit on purpose (the asset loaders patch file offsets into pointer fields in place), so this needs a compiler with 32-bit
support (Debian/Ubuntu: gcc-multilib) and, to link, an i386 build of SDL3 and the i386 OpenGL libraries.

--check   only parse the sources (-fsyntax-only): quick, needs no SDL or 32-bit libraries beyond the C headers.
--link    also link build_pc/linux/recvx (needs --sdl-lib pointing at the folder with the i386 libSDL3.so).

This is the Linux counterpart of build.py (MSVC). Two things MSVC does for free have to be done here:
  * Windows paths are case-insensitive, so `#include "SG_MWPLY.H"` finds `sg_mwply.h`. A folder of symlinks (build_pc/linux/ci_inc) maps every
    spelling used by the sources to the real file. Names that the system already provides (<sys/types.h> ...) are never shadowed.
  * pc_prefix.h redefines `long` and `__attribute__` after the C library headers. gcc's SSE intrinsics headers use both, so they are
    included first (`-include emmintrin.h`); MSVC's intrinsics do not care.
"""
import argparse, os, re, shutil, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(__file__))
import common

OUT = os.path.join(common.BUILD, "linux")
CI_INC = os.path.join(OUT, "ci_inc")

# What MSVC's CFLAGS give implicitly: signed overflow wraps and there is no type-based aliasing (the game relies on both), uninitialised
# tentative definitions in headers are merged by the linker (-fcommon), SSE2 maths (/arch:SSE2). Warnings are off like the /W3 /wd list.
BASE_FLAGS = ["-m32", "-std=gnu17", "-fno-strict-aliasing", "-fwrapv", "-fcommon", "-msse2", "-mfpmath=sse", "-w", "-DTARGET_PC", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0", "-D_FILE_OFFSET_BITS=64",
              "-include", "emmintrin.h", "-include", "xmmintrin.h", "-include", "mmintrin.h", "-include", "pc_prefix.h"]


def system_include_dirs(cc):
    """Directories the compiler searches for <...> headers (parsed from `cc -v`)."""
    r = subprocess.run([cc, "-m32", "-E", "-Wp,-v", "-xc", "/dev/null"], capture_output=True, text=True,
                         env=dict(os.environ, LC_ALL="C"))
    dirs, on = [], False
    for line in r.stderr.splitlines():
        if line.startswith("#include <...>"):
            on = True
        elif line.startswith("End of search list"):
            on = False
        elif on:
            dirs.append(line.strip().split(" (")[0])
    return dirs


def legacy_diagnostic_flags(cc):
    """Keep the decompilation's legacy C diagnostics non-fatal on modern GCC/Clang.

    The Windows build historically accepted these constructs. Real unresolved
    symbols are still caught at link time; only the compiler's stricter default
    treatment of old C declarations and pointer conversions is relaxed.
    """
    flags = [
        "-Wno-error=implicit-function-declaration",
        "-Wno-error=incompatible-pointer-types",
        "-Wno-error=int-conversion",
    ]
    if "clang" in os.path.basename(cc).lower():
        flags.append("-Wno-error=return-type")
    else:
        flags.append("-Wno-error=return-mismatch")
    return flags


def scan_includes():
    """Every header name spelled in an #include of the project sources."""
    rx = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.M)
    names = set()
    for top in ("src", "include", "pc"):
        for dirpath, _, files in os.walk(os.path.join(common.ROOT, top)):
            if os.sep + "third_party" in dirpath:
                continue
            for f in files:
                if f.endswith((".c", ".h")):
                    try:
                        text = open(os.path.join(dirpath, f), encoding="utf-8", errors="replace").read()
                    except OSError:
                        continue
                    names.update(m.replace("\\", "/") for m in rx.findall(text))
    return names


def make_include_shim(cc):
    """Symlink every include spelling that does not exist as written to the real file (matched ignoring case)."""
    dirs = [os.path.join(common.ROOT, i) for i in common.INCLUDES]
    system = system_include_dirs(cc)
    index = {}
    for d in dirs:
        for dirpath, _, files in os.walk(d):
            for f in files:
                p = os.path.join(dirpath, f)
                index.setdefault(os.path.relpath(p, d).lower().replace("\\", "/"), p)
                index.setdefault(f.lower(), p)
    shutil.rmtree(CI_INC, ignore_errors=True)
    os.makedirs(CI_INC)
    made = unresolved = 0
    for name in sorted(scan_includes()):
        if any(os.path.exists(os.path.join(d, name)) for d in dirs + system):
            continue
        target = index.get(name.lower()) or index.get(os.path.basename(name).lower())
        if not target:
            unresolved += 1
            continue
        dst = os.path.join(CI_INC, name)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if not os.path.lexists(dst):
            os.symlink(target, dst)
            made += 1
    return made, unresolved


def obj_path(src):
    return os.path.join(OUT, "obj", common.rel(src).replace("/", "_")[:-2] + ".o")


def header_mtime():
    newest = 0
    for inc in ("include", "pc/include", "pc/src", "src"):
        for dirpath, _, files in os.walk(os.path.join(common.ROOT, inc)):
            for f in files:
                if f.endswith(".h"):
                    newest = max(newest, os.path.getmtime(os.path.join(dirpath, f)))
    return newest


def source_mtime(src):
    """mtime of a source and of any .c it #includes (ps2_Vu1Strip.c includes ps2_Vu1Scissor2.c)."""
    t = os.path.getmtime(src)
    for name in re.findall(r'^\s*#\s*include\s+"([^"]+\.c)"', open(src, encoding="utf-8", errors="replace").read(), re.M):
        inc = os.path.join(os.path.dirname(src), name)
        if os.path.exists(inc):
            t = max(t, os.path.getmtime(inc))
    return t


def compile_one(job):
    cc, flags, src, check = job
    native = ["-DPC_NATIVE_LONG"] if "/DPC_NATIVE_LONG" in common.extra_flags(src) else []
    out = ["-fsyntax-only"] if check else ["-c", "-o", obj_path(src)]
    # LC_ALL=C: gcc's messages in English whatever the user's language, so a pasted log is easy to search
    r = subprocess.run([cc] + flags + native + out + [src], capture_output=True, text=True, errors="replace", cwd=common.ROOT,
                       env=dict(os.environ, LC_ALL="C"))
    lines = (r.stdout + r.stderr).splitlines()
    errs = []
    for i, l in enumerate(lines):
        if re.search(r"\b(error|fatal error):", l):
            if not errs:   # before the first error, the chain of #includes that led to it ("In file included from ..."): who pulled the header in
                j = i
                while j > 0 and re.match(r"^(In file included from|\s+from )", lines[j - 1]):
                    j -= 1
                errs.extend(lines[j:i])
            errs.append(l)
    return src, r.returncode == 0, errs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true", help="only parse the sources (-fsyntax-only)")
    ap.add_argument("--debug", action="store_true")
    ap.add_argument("--clean", action="store_true")
    ap.add_argument("--backend", default=common.DEFAULT_BACKEND, help="graphics backend: " + ", ".join(common.BACKENDS))
    ap.add_argument("--game-only", action="store_true", help="only the decompiled game sources")
    ap.add_argument("--pc-only", action="store_true", help="only pc/src (the platform layer)")
    ap.add_argument("--sdl-include", default=os.environ.get("SDL3_INCLUDE", ""), help="folder that contains SDL3/SDL.h")
    ap.add_argument("--sdl-lib", default=os.environ.get("SDL3_LIB", ""), help="folder with the i386 libSDL3.so (for --link)")
    ap.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    ap.add_argument("--link", action="store_true")
    ap.add_argument("-j", type=int, default=os.cpu_count() or 4)
    opts = ap.parse_args()
    common.check_backend(opts.backend)

    if opts.clean:
        shutil.rmtree(os.path.join(OUT, "obj"), ignore_errors=True)
    os.makedirs(os.path.join(OUT, "obj"), exist_ok=True)
    common.sync_katana()
    made, unresolved = make_include_shim(opts.cc)
    print(f"include shim: {made} links ({unresolved} spellings without a project file: system or optional headers)")

    flags = list(BASE_FLAGS) + ["-O0", "-g"] if opts.debug else list(BASE_FLAGS) + ["-O2"]
    flags += ["-I" + CI_INC] + ["-I" + os.path.join(common.ROOT, i) for i in common.INCLUDES]
    flags += ["-I" + os.path.join(common.ROOT, "pc/src/gfx", opts.backend)]
    if opts.sdl_include:
        flags += ["-I" + opts.sdl_include]
    flags += legacy_diagnostic_flags(opts.cc)

    game = [] if opts.pc_only else common.game_sources()
    pc = [] if opts.game_only else common.pc_sources(opts.backend)
    sources = game + pc
    hdr = header_mtime()
    if opts.check:
        todo = sources
    else:
        todo = [s for s in sources if not os.path.exists(obj_path(s)) or os.path.getmtime(obj_path(s)) < max(source_mtime(s), hdr)]
    print(f"{'checking' if opts.check else 'compiling'} {len(todo)}/{len(sources)} files with {opts.cc} -m32 ({subprocess.run([opts.cc, '--version'], capture_output=True, text=True).stdout.splitlines()[0]})")
    t0 = time.time()
    failed = []
    groups = {}   # first error -> [files, the lines to show]: 226 files that all die on the same line are one problem, not 226
    with ThreadPoolExecutor(opts.j) as ex:
        for src, ok, errs in ex.map(compile_one, [(opts.cc, flags, s, opts.check) for s in todo]):
            if not ok:
                failed.append(src)
                key = next((e for e in errs if re.search(r"\b(error|fatal error):", e)), "(no error line)")
                groups.setdefault(key, [[], errs])[0].append(src)
    for key, (files, errs) in groups.items():
        print(f"FAILED {len(files)} file(s), first one {common.rel(files[0])}:")
        for e in errs[:10]:
            print("    " + e.replace(common.ROOT + "/", ""))
    print(f"{len(todo) - len(failed)} ok, {len(failed)} failed in {time.time() - t0:.0f} s")
    if failed or opts.check:
        return 1 if failed else 0

    if opts.link:
        exe = os.path.join(OUT, "recvx")
        cmd = [opts.cc, "-m32", "-o", exe] + [obj_path(s) for s in sources]
        if opts.sdl_lib:
            cmd += ["-L" + opts.sdl_lib, "-Wl,-rpath,$ORIGIN"]
        cmd += ["-lSDL3", "-lm", "-ldl", "-lpthread"]
        r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
        out = r.stdout + r.stderr
        open(os.path.join(OUT, "link.log"), "w").write(out)
        missing = sorted(set(re.findall(r"undefined reference to [`']([\w@.]+)'", out)))
        if r.returncode != 0:
            print(f"link failed: {len(missing)} undefined symbols (build_pc/linux/link.log)")
            open(os.path.join(OUT, "unresolved.txt"), "w").write("\n".join(missing) + "\n")
            return 1
        print("built " + exe)
    return 0


if __name__ == "__main__":
    sys.exit(main())
