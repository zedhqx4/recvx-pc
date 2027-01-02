"""Build the Windows SDL3/libusb runtime with the i686 MinGW cross toolchain."""
import os
import shutil
import subprocess
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build_pc"
DEPS = Path(os.environ.get("RECVX_MINGW_DEPS", BUILD / "mingw-deps"))
SDL_VERSION = "3.4.18"
SDL_URL = (
    f"https://github.com/libsdl-org/SDL/releases/download/release-{SDL_VERSION}/"
    f"SDL3-{SDL_VERSION}.zip"
)
TRIPLET = "x86-mingw-dynamic"


def run(command, cwd=None, env=None):
    print("+ " + " ".join(str(x) for x in command), flush=True)
    subprocess.run([str(x) for x in command], cwd=cwd, env=env, check=True)


def require_tool(name):
    path = shutil.which(name)
    if not path:
        raise SystemExit(f"Required tool not found: {name}")
    return path


def source_dir():
    root = DEPS / f"SDL3-source-{SDL_VERSION}"
    if root.exists():
        for candidate in root.rglob("CMakeLists.txt"):
            if (candidate.parent / "include" / "SDL3").is_dir() and (candidate.parent / "src").is_dir():
                return candidate.parent

    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True, exist_ok=True)
    archive = DEPS / f"SDL3-{SDL_VERSION}.zip"
    if not archive.is_file():
        print(f"Downloading SDL {SDL_VERSION}: {SDL_URL}", flush=True)
        urllib.request.urlretrieve(SDL_URL, archive)

    with zipfile.ZipFile(archive) as zf:
        zf.extractall(root)

    for candidate in root.rglob("CMakeLists.txt"):
        if (candidate.parent / "include" / "SDL3").is_dir() and (candidate.parent / "src").is_dir():
            return candidate.parent
    raise RuntimeError(f"Could not locate SDL source in {root}")


def vcpkg_root():
    configured = os.environ.get("VCPKG_ROOT")
    if configured:
        root = Path(configured).expanduser().resolve()
        if not (root / "vcpkg").is_file():
            raise RuntimeError(f"VCPKG_ROOT does not contain vcpkg: {root}")
        return root

    root = DEPS / "vcpkg"
    if not (root / "vcpkg").is_file():
        if not (root / ".git").is_dir():
            require_tool("git")
            root.parent.mkdir(parents=True, exist_ok=True)
            run(["git", "clone", "--depth", "1", "https://github.com/microsoft/vcpkg.git", root])
        run(["bash", root / "bootstrap-vcpkg.sh", "-disableMetrics"], cwd=root)
    return root


def find_libusb(installed):
    lib_dir = installed / "lib"
    candidates = [
        lib_dir / "libusb-1.0.dll.a",
        lib_dir / "libusb-1.0.a",
        lib_dir / "libusb-1.0.lib",
    ]
    library = next((p for p in candidates if p.is_file()), None)
    include = installed / "include" / "libusb-1.0"
    dll = installed / "bin" / "libusb-1.0.dll"
    if library is None or not (include / "libusb.h").is_file() or not dll.is_file():
        raise RuntimeError(
            "vcpkg did not produce the expected x86 MinGW libusb files "
            f"(library={library}, include={include}, dll={dll})."
        )
    return include, library, dll


def fetch(cpu_flags, cpu_name):
    for tool in (
        "i686-w64-mingw32-gcc",
        "i686-w64-mingw32-g++",
        "i686-w64-mingw32-windres",
        "cmake",
        "ninja",
        "git",
    ):
        require_tool(tool)

    DEPS.mkdir(parents=True, exist_ok=True)
    vcpkg = vcpkg_root()
    overlay_triplets = vcpkg / "triplets" / "community"
    if not (overlay_triplets / f"{TRIPLET}.cmake").is_file():
        raise RuntimeError(f"vcpkg community triplet not found: {TRIPLET}")

    env = os.environ.copy()
    env["VCPKG_DISABLE_METRICS"] = "1"
    env["VCPKG_ROOT"] = str(vcpkg)
    run(
        [
            vcpkg / "vcpkg",
            "install",
            f"libusb:{TRIPLET}",
            f"--overlay-triplets={overlay_triplets}",
            "--disable-metrics",
        ],
        cwd=vcpkg,
        env=env,
    )

    installed = vcpkg / "installed" / TRIPLET
    usb_include, usb_library, usb_dll = find_libusb(installed)
    src = source_dir()
    build = DEPS / f"SDL3-build-{cpu_name}-{TRIPLET}"
    package = DEPS / f"SDL3-{cpu_name}-{TRIPLET}"
    toolchain = ROOT / "pc" / "tools" / "mingw-toolchain.cmake"

    # The environment value is consumed by mingw-toolchain.cmake for SDL itself.
    env["RECVX_MINGW_CFLAGS"] = " ".join(cpu_flags)
    configure = [
        "cmake",
        "-S", src,
        "-B", build,
        "-G", "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={vcpkg / 'scripts' / 'buildsystems' / 'vcpkg.cmake'}",
        f"-DVCPKG_TARGET_TRIPLET={TRIPLET}",
        f"-DVCPKG_OVERLAY_TRIPLETS={overlay_triplets}",
        f"-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE={toolchain}",
        f"-DCMAKE_PREFIX_PATH={installed}",
        f"-DLibUSB_INCLUDE_PATH={usb_include}",
        f"-DLibUSB_LIBRARY={usb_library}",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DSDL_SHARED=ON",
        "-DSDL_STATIC=OFF",
        "-DSDL_JOYSTICK=ON",
        "-DSDL_HIDAPI=ON",
        "-DSDL_HIDAPI_JOYSTICK=ON",
        "-DSDL_HIDAPI_LIBUSB=ON",
        "-DSDL_HIDAPI_LIBUSB_SHARED=OFF",
        "-DSDL_AVX=ON",
        "-DSDL_AVX2=OFF",
        "-DSDL_AVX512F=OFF",
        "-DSDL_TEST_LIBRARY=OFF",
        "-DSDL_TESTS=OFF",
        "-DSDL_EXAMPLES=OFF",
        "-DSDL_INSTALL=OFF",
    ]
    run(configure, cwd=ROOT, env=env)
    run(
        ["cmake", "--build", build, "--config", "Release", "--target", "SDL3-shared", "--parallel"],
        cwd=ROOT,
        env=env,
    )

    def find_output(name):
        matches = list(build.rglob(name))
        if not matches:
            raise RuntimeError(f"SDL build did not produce {name} under {build}")
        matches.sort(key=lambda p: (0 if "release" in str(p).lower() else 1, len(str(p))))
        return matches[0]

    dll = find_output("SDL3.dll")
    import_lib = find_output("libSDL3.dll.a")
    shutil.rmtree(package, ignore_errors=True)
    (package / "include").mkdir(parents=True)
    (package / "lib").mkdir(parents=True)
    (package / "bin").mkdir(parents=True)
    shutil.copytree(src / "include" / "SDL3", package / "include" / "SDL3")
    shutil.copy2(dll, package / "bin" / "SDL3.dll")
    shutil.copy2(import_lib, package / "lib" / "libSDL3.dll.a")
    shutil.copy2(usb_dll, package / "bin" / "libusb-1.0.dll")
    print(f"SDL3 package ready: {package}", flush=True)
    return package
