"""Shared configuration for the PC port build scripts."""
import glob, os, shutil

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BUILD = os.path.join(ROOT, "build_pc")
KATANA_SRC = os.path.join(ROOT, "include/recvx-decomp-katana/KATANA/Include")
KATANA_DST = os.path.join(BUILD, "katana_inc")
# Dreamcast libc headers that must not shadow the host CRT
LIBC = {"assert.h", "ctype.h", "errno.h", "float.h", "limits.h", "math.h", "setjmp.h",
        "stdarg.h", "stddef.h", "stdio.h", "stdlib.h", "string.h"}

INCLUDES = [
    "pc/include",
    "build_pc/katana_inc",
    "include/ps2/veronica/prog",
    "include/recvx-decomp-cri/cri/mwlib/include",
    "include/recvx-decomp-cri/cri/mwlib/ee/include",
    "src/cri/mwlib/ee/lib/libadxe",
    "src/ps2/veronica/prog",
]

CFLAGS = ["/nologo", "/TC", "/std:c17", "/W3", "/wd4244", "/wd4305", "/wd4996", "/wd4828",
          "/wd4005", "/wd4068", "/we4716", "/wd4307", "/Zc:preprocessor", "/wd5105", "/DTARGET_PC", "/FIpc_prefix.h"]

# Upstream sources replaced by the PC platform layer (pc/src) are deleted from the tree, so nothing is excluded any more.
# Left as a hook in case a future upstream merge brings one back.
EXCLUDE = set()


def sync_katana():
    os.makedirs(KATANA_DST, exist_ok=True)
    for f in os.listdir(KATANA_SRC):
        src = os.path.join(KATANA_SRC, f)
        if f.lower() in LIBC or not os.path.isfile(src):
            continue
        dst = os.path.join(KATANA_DST, f)
        if not os.path.exists(dst) or os.path.getmtime(dst) < os.path.getmtime(src):
            shutil.copyfile(src, dst)


def include_flags():
    flags = ["/I" + os.path.join(ROOT, i) for i in INCLUDES]
    return flags


def game_sources():
    """All upstream C sources that make up the US executable."""
    files = sorted(glob.glob(os.path.join(ROOT, "src/ps2/veronica/prog/*.c")))
    files += sorted(glob.glob(os.path.join(ROOT, "src/cri/mwlib/ee/lib/libadxe/*.c")))
    # ps2_Vu1Scissor2.c is #included by another file
    files = [f for f in files if os.path.basename(f) != "ps2_Vu1Scissor2.c"]
    return [f for f in files if rel(f) not in EXCLUDE]


# Graphics backends: one folder per API under pc/src/gfx/. Only the chosen one is compiled and linked (one exe per backend), so a backend's
# files are never in the plain pc/src glob. All of them implement pc/include/pc_gfx.h.
BACKENDS = ("gl", "sdlgpu")
DEFAULT_BACKEND = "gl"


def check_backend(backend):
    if backend not in BACKENDS:
        raise SystemExit("unknown backend '%s' (available: %s)" % (backend, ", ".join(BACKENDS)))
    return backend


def pc_sources(backend=DEFAULT_BACKEND):
    check_backend(backend)
    return sorted(glob.glob(os.path.join(ROOT, "pc/src/*.c")) + glob.glob(os.path.join(ROOT, "pc/src/vu/*.c")) +
                  glob.glob(os.path.join(ROOT, "pc/src/gfx", backend, "*.c")))


# PC platform files that never include game headers: they talk to Windows/SDL and keep the
# host's 32-bit "long" (game code is compiled with the EE's 64-bit one, see pc_prefix.h).
NATIVE_LONG = {
    "pc/src/pc_os_win32.c", "pc/src/pc_platform.c", "pc/src/pc_audio.c", "pc/src/pc_kernel.c", "pc/src/pc_jobs.c",
    "pc/src/pc_cdvd.c", "pc/src/pc_adx_cache.c", "pc/src/pc_iop.c", "pc/src/pc_iop_tsnddrv.c", "pc/src/pc_sce_misc.c", "pc/src/pc_mpeg.c",
    "pc/src/pc_mc.c", "pc/src/pc_overlay.c",
    "pc/src/pc_os_posix.c", "pc/src/pc_overlay_posix.c",   # empty on Windows; listed so this stays the same set as PC_NATIVE_LONG_SOURCES in the Makefile
    "pc/src/pc_renderer.c", "pc/src/pc_texture.c", "pc/src/pc_uvtable.c", "pc/src/pc_texreplace.c", "pc/src/pc_hdtex.c",
}


def extra_flags(path):
    r = rel(path)
    # backend files talk to a graphics API and never include game headers, so they keep the host's "long" too
    if r in NATIVE_LONG or r.startswith("pc/src/gs/") or r.startswith("pc/src/gfx/"):
        return ["/DPC_NATIVE_LONG"]
    return []


def rel(path):
    return os.path.relpath(path, ROOT).replace("\\", "/")
