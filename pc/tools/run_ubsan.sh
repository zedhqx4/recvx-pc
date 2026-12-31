#!/bin/sh
# Runs the SANITIZE=1 build and keeps every UBSan report in ubsan_stderr.txt in the current directory (stderr).
#   make SANITIZE=1 BACKEND=gl        (or BACKEND=sdlgpu)
#   cd <folder with recvx.ini and data/>
#   /path/to/pc/tools/run_ubsan.sh /path/to/build_pc/linux/recvx-ubsan
# Play for a while (menus, a few rooms, a movie, the map). Then: python3 pc/tools/ubsan_summary.py ubsan_stderr.txt
# UBSan prints each source location once per run, so the file stays small. The game keeps running after a report.
# (UBSan's own log_path option wrote nothing with gcc 16, so stderr is redirected instead.)
# Without an argument: the sanitized build that sits next to this script's repo (sdlgpu first, then gl)
here="$(cd "$(dirname "$0")" && pwd)"
build="$here/../../build_pc/linux"
if [ $# -ge 1 ]; then
    exe="$1"
    shift
else
    exe=""
    for c in "$build/recvx_sdlgpu-ubsan" "$build/recvx-ubsan"; do
        [ -x "$c" ] && { exe="$c"; break; }
    done
fi
if [ -z "$exe" ] || [ ! -x "$exe" ]; then
    echo "run_ubsan.sh: no sanitized executable found${exe:+ ('$exe')}." >&2
    echo "  Build one from the repo folder:  make BACKEND=sdlgpu SANITIZE=1 -j8   (or BACKEND=gl)" >&2
    echo "  It ends up in: $build/" >&2
    exit 1
fi
echo "run_ubsan.sh: running $exe from $PWD (reports: $PWD/ubsan_stderr.txt)"
UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=0${UBSAN_OPTIONS:+:$UBSAN_OPTIONS}" \
    "$exe" "$@" 2> "$PWD/ubsan_stderr.txt"
