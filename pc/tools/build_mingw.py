"""Cross-build recvx-pc for 32-bit Windows with MinGW-w64 GCC.

The default CPU profile targets AMD Piledriver (FX-8350): -march=bdver2.
This is a separate build path; the existing MSVC and native Linux builds are unchanged.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import common
import fetch_deps_mingw

ROOT = Path(common.ROOT)
BUILD_ROOT = Path(common.BUILD)

CPU_FLAGS = {
    "bdver2": ["-march=bdver2", "-mtune=bdver2", "-mfpmath=sse", "-msse2"],
    "generic": ["-march=i686", "-mtune=generic", "-mfpmath=sse", "-msse2"],
}
BASE_FLAGS = [
    "-std=gnu17",
    "-O2",
    "-w",
    "-fno-strict-aliasing",
    "-fwrapv",
    "-fcommon",
    "-fms-extensions",
    "-DTARGET_PC",
    "-D_GNU_SOURCE",
    "-U_FORTIFY_SOURCE",
    "-D_FORTIFY_SOURCE=0",
    "-D_FILE_OFFSET_BITS=64",
]


def run(command, cwd=ROOT, capture=False):
    print("+ " + " ".join(str(x) for x in command), flush=True)
    return subprocess.run(
        [str(x) for x in command],
        cwd=cwd,
        text=True,
        errors="replace",
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.STDOUT if capture else None,
    )


def require_tool(name):
    path = shutil.which(name)
    if not path:
        raise SystemExit(f"Required tool not found: {name}")
    return path


def source_mtime(path):
    stamp = path.stat().st_mtime
    try:
        content = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return stamp
    for name in re.findall(r'^\s*#\s*include\s+"([^"]+\.c)"', content, re.M):
        included = path.parent / name
        if included.is_file():
            stamp = max(stamp, included.stat().st_mtime)
    return stamp


def include_flags():
    return [f"-I{ROOT / item}" for item in common.INCLUDES]


def native_long(path):
    rel = common.rel(str(path))
    return (
        rel in common.NATIVE_LONG
        or rel.startswith("pc/src/gs/")
        or rel.startswith("pc/src/gfx/")
    )


def compile_one(args):
    src, obj, flags = args
    command = [CC, *flags]
    if native_long(src):
        command.append("-DPC_NATIVE_LONG")
    command += [
        "-include", "emmintrin.h",
        "-include", "xmmintrin.h",
        "-include", "mmintrin.h",
        # pc_prefix.h neutralizes GCC attributes for the decompiled game ABI.
        # x86intrin.h loads AVX and XOP typedefs before that macro, keeping
        # GCC's __vector_size__ declarations intact on the bdver2 target.
        "-include", "x86intrin.h",
        "-include", ROOT / "pc" / "include" / "pc_prefix.h",
        "-MMD", "-MP", "-MF", obj.with_suffix(".d"),
        "-c", src, "-o", obj,
    ]
    result = subprocess.run(
        [str(x) for x in command],
        cwd=ROOT,
        text=True,
        errors="replace",
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    return src, obj, result.returncode, result.stdout


def compile_resource(windres, source, output):
    result = run(
        [windres, "-I", ROOT / "pc" / "res", "-O", "coff", source, "-o", output],
        cwd=ROOT / "pc" / "res",
        capture=True,
    )
    if result.returncode:
        print(result.stdout or "", file=sys.stderr)
        raise RuntimeError(f"windres failed for {source}")
    return output


def check_command(command, message):
    result = run(command, capture=True)
    if result.returncode:
        print(result.stdout or "", file=sys.stderr)
        raise SystemExit(message)
    return result.stdout or ""


def patch_mingw_i686_cri_types():
    """Keep CRI's legacy 128-bit aliases compatible with the existing 32-bit PC ABI.

    GCC's i686 target cannot represent TImode. The MSVC PC build already strips
    these CRI mode attributes through pc_prefix.h; limit this equivalent fallback
    to 32-bit MinGW so all other GCC attributes (including XOP vector attributes)
    remain enabled.
    """
    header = ROOT / "include" / "recvx-decomp-cri" / "cri" / "mwlib" / "include" / "cri_xpts.h"
    if not header.is_file():
        raise SystemExit(f"CRI type header not found: {header}")

    text = header.read_text(encoding="utf-8", errors="replace")
    marker = "RECVX_MINGW_I686_COMPAT"
    if marker in text:
        print("CRI i686 compatibility already applied.", flush=True)
        return

    lines = text.splitlines(keepends=True)
    for type_name, base_type in (("Uint128", "unsigned int"), ("Sint128", "int")):
        matches = [
            index for index, line in enumerate(lines)
            if type_name in line and "__attribute__" in line and "mode (TI)" in line
        ]
        if len(matches) != 1:
            raise SystemExit(
                f"CRI header layout changed: expected one {type_name} TImode typedef; "
                "refusing an unsafe MinGW compatibility patch."
            )

        index = matches[0]
        original = lines[index]
        newline = chr(10)
        lines[index:index + 1] = [
            "#if defined(__MINGW32__) && defined(__i386__)" + newline,
            f"typedef {base_type} {type_name}; /* {marker} */" + newline,
            "#else" + newline,
            original,
            "#endif" + newline,
        ]

    header.write_text("".join(lines), encoding="utf-8")
    print("Applied i686 MinGW compatibility to CRI Uint128/Sint128 only.", flush=True)


def verify_entrypoint(objdump, binary, expected_symbol):
    """Verify the PE entry RVA resolves to the expected MinGW CRT startup symbol."""
    headers = check_command([objdump, "-p", binary], f"Could not inspect headers for {binary.name}.")
    symbols = check_command([objdump, "-t", binary], f"Could not inspect symbols for {binary.name}.")
    sections = check_command([objdump, "-h", binary], f"Could not inspect sections for {binary.name}.")

    entry_match = re.search(r"(?m)^AddressOfEntryPoint\\s+([0-9a-fA-F]+)", headers)
    image_match = re.search(r"(?m)^ImageBase\\s+([0-9a-fA-F]+)", headers)
    text_match = re.search(
        r"(?m)^\\s*(\\d+)\\s+\\.text\\s+[0-9a-fA-F]+\\s+([0-9a-fA-F]+)\\s+",
        sections,
    )
    symbol_match = re.search(
        rf"(?m)^\\[.*?\\]\\(sec\\s+(\\d+)\\).*?0x([0-9a-fA-F]+)\\s+{re.escape(expected_symbol)}\\s*$",
        symbols,
    )
    if not all((entry_match, image_match, text_match, symbol_match)):
        raise SystemExit(
            f"Could not resolve {expected_symbol} as the CRT entry point in {binary.name}."
        )

    entry_rva = int(entry_match.group(1), 16)
    image_base = int(image_match.group(1), 16)
    text_index = int(text_match.group(1))
    text_vma = int(text_match.group(2), 16)
    symbol_section = int(symbol_match.group(1))
    symbol_offset = int(symbol_match.group(2), 16)

    if symbol_section != text_index + 1:
        raise SystemExit(f"{expected_symbol} is not in .text in {binary.name}.")

    expected_rva = (text_vma - image_base) + symbol_offset
    if entry_rva != expected_rva:
        raise SystemExit(
            f"Wrong PE entry point in {binary.name}: RVA=0x{entry_rva:x}, "
            f"but {expected_symbol} is at RVA=0x{expected_rva:x}."
        )

    print(
        f"CRT entry point OK: {binary.name} -> {expected_symbol} "
        f"(RVA 0x{entry_rva:x}).",
        flush=True,
    )


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cpu", choices=sorted(CPU_FLAGS), default="bdver2")
    ap.add_argument("--backend", choices=common.BACKENDS, default="gl")
    ap.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 1))
    ap.add_argument("--clean", action="store_true")
    opts = ap.parse_args()

    global CC
    CC = require_tool("i686-w64-mingw32-gcc")
    windres = require_tool("i686-w64-mingw32-windres")
    objdump = require_tool("i686-w64-mingw32-objdump")
    require_tool("git")

    target = check_command([CC, "-dumpmachine"], "Could not query the MinGW target.")
    if "mingw" not in target.lower():
        raise SystemExit(f"Expected a MinGW compiler, got: {target.strip()}")
    check_command(
        [CC, *CPU_FLAGS[opts.cpu], "-x", "c", "-fsyntax-only", "-"],
        f"The selected GCC CPU profile is not supported: {opts.cpu}",
    )

    target_options = check_command(
        [CC, *CPU_FLAGS[opts.cpu], "-Q", "--help=target"],
        "Could not inspect the selected GCC CPU feature set.",
    )
    for option in ("-mavx2", "-mbmi2"):
        match = re.search(r"^\s*" + re.escape(option) + r"\s+\[(enabled|disabled)\]", target_options, re.M)
        if match is None or match.group(1) != "disabled":
            raise SystemExit(f"Unsafe CPU profile: {option} is not explicitly disabled.")
    print("CPU feature check: AVX2 and BMI2 disabled.", flush=True)
    print("Target x86 intrinsic headers are preloaded before pc_prefix.h.", flush=True)

    submodules = run([
        "git", "submodule", "update", "--init", "--recursive",
        "include/recvx-decomp-cri",
        "include/recvx-decomp-katana",
        "include/recvx-decomp-mwcc",
    ])
    if submodules.returncode:
        raise SystemExit("Fetching the required decompilation submodules failed.")
    common.sync_katana()
    patch_mingw_i686_cri_types()

    out_dir = BUILD_ROOT / f"mingw-{opts.cpu}" / opts.backend
    obj_dir = out_dir / "obj"
    include_shim = out_dir / "include-shim"
    if opts.clean:
        shutil.rmtree(out_dir, ignore_errors=True)
    obj_dir.mkdir(parents=True, exist_ok=True)
    out_dir.mkdir(parents=True, exist_ok=True)

    # Mirror the native Linux Makefile: build case-insensitive aliases for the
    # Katana/CRI headers as Windows filesystems resolve include spelling.
    shim = run([
        "bash",
        ROOT / "pc" / "tools" / "make_include_shim.sh",
        ROOT,
        CC,
        include_shim,
    ])
    if shim.returncode:
        raise SystemExit("Building the Windows include-case shim failed.")

    deps = fetch_deps_mingw.fetch(CPU_FLAGS[opts.cpu], opts.cpu)
    sdl_include = deps / "include"
    sdl_lib = deps / "lib"
    sdl_bin = deps / "bin"

    flags = [
        *BASE_FLAGS,
        *CPU_FLAGS[opts.cpu],
        f"-I{include_shim}",
        *include_flags(),
        f"-I{sdl_include}",
    ]

    sources = [Path(p) for p in common.game_sources() + common.pc_sources(opts.backend)]
    newest_header = 0.0
    for include_root in ("include", "pc/include", "pc/src", "src"):
        base = ROOT / include_root
        if base.is_dir():
            for header in base.rglob("*.h"):
                newest_header = max(newest_header, header.stat().st_mtime)

    jobs = []
    objects = []
    for src in sources:
        rel = common.rel(str(src)).replace("/", "_")[:-2]
        obj = obj_dir / f"{rel}.o"
        objects.append(obj)
        stale = (
            not obj.is_file()
            or obj.stat().st_mtime < max(source_mtime(src), newest_header)
        )
        if stale:
            jobs.append((src, obj, flags))

    print(
        f"MinGW build: CPU={opts.cpu} ({' '.join(CPU_FLAGS[opts.cpu])}), "
        f"backend={opts.backend}, compiling {len(jobs)}/{len(sources)} files",
        flush=True,
    )

    failed = []
    with ThreadPoolExecutor(max_workers=max(1, opts.jobs)) as pool:
        for src, obj, code, output in pool.map(compile_one, jobs):
            if code:
                failed.append(src)
                print(f"FAILED {common.rel(str(src))}", file=sys.stderr)
                if output:
                    print(output[-6000:], file=sys.stderr)
    if failed:
        raise SystemExit(f"{len(failed)} source file(s) failed to compile.")

    recvx_res = compile_resource(
        windres, ROOT / "pc" / "res" / "recvx.rc", obj_dir / "recvx-res.o"
    )
    exe = out_dir / "recvx.exe"
    game_libs = [
        f"-L{sdl_lib}", "-lSDL3",
        "-lwinmm", "-luser32", "-ldbghelp", "-lpsapi", "-lgdi32",
        "-static-libgcc",
    ]
    link = [
        CC,
        "-Wl,--subsystem,windows",
        "-Wl,-e,_mainCRTStartup",
        "-o", exe,
        *objects,
        recvx_res,
        *game_libs,
    ]
    output = check_command(link, "Linking recvx.exe failed.")
    if output:
        print(output)

    config_sources = [
        ROOT / "pc" / "config" / "recvx_config.c",
        ROOT / "pc" / "config" / "setup_game.c",
    ]
    config_objects = []
    for src in config_sources:
        obj = obj_dir / (src.stem + "-config.o")
        command = [
            CC, "-std=gnu17", "-O2", "-w", "-fno-strict-aliasing",
            f"-I{ROOT / 'pc' / 'include'}",
            f"-I{sdl_include}",
            "-c", src, "-o", obj,
        ]
        check_command(command, f"Compiling {src.name} failed.")
        config_objects.append(obj)

    config_res = compile_resource(
        windres, ROOT / "pc" / "res" / "recvx-config.rc", obj_dir / "recvx-config-res.o"
    )
    config_exe = out_dir / "recvx-config.exe"
    config_link = [
        CC, "-mwindows", "-o", config_exe,
        *config_objects, config_res,
        f"-L{sdl_lib}", "-lSDL3",
        "-lcomctl32", "-lshell32", "-lole32", "-lcomdlg32", "-lwininet",
        "-luser32", "-lgdi32", "-static-libgcc",
    ]
    check_command(config_link, "Linking recvx-config.exe failed.")

    # Ship SDL3 and the runtime DLLs supplied by the x86 MinGW libusb package.
    for dll in sdl_bin.glob("*.dll"):
        shutil.copy2(dll, out_dir / dll.name)

    # Copy compiler runtimes only when GCC reports an external DLL dependency.
    for runtime in ("libgcc_s_dw2-1.dll", "libwinpthread-1.dll"):
        located = run([CC, f"-print-file-name={runtime}"], capture=True)
        if located.returncode == 0:
            candidate = Path((located.stdout or "").strip())
            if candidate.is_file():
                shutil.copy2(candidate, out_dir / runtime)

    # Fail early if the resulting files are not 32-bit PE Windows executables.
    for binary, entry_symbol in (
        (exe, "_mainCRTStartup"),
        (config_exe, "_WinMainCRTStartup"),
    ):
        check = check_command([objdump, "-f", binary], f"Could not inspect {binary.name}.")
        if "pei-i386" not in check.lower():
            raise SystemExit(f"Unexpected executable format for {binary}: {check}")
        verify_entrypoint(objdump, binary, entry_symbol)
        print(f"Built {binary} ({opts.cpu}, 32-bit Windows PE).", flush=True)

    print(f"Runtime files: {out_dir}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
