#!/bin/sh
# Runs the SANITIZE=1 build and keeps every UBSan report in ubsan_report.<pid> files in the current directory.
#   make SANITIZE=1 BACKEND=gl        (or BACKEND=sdlgpu)
#   cd <folder with recvx.ini and data/>
#   /path/to/pc/tools/run_ubsan.sh /path/to/build_pc/linux/recvx-ubsan
# Play for a while (menus, a few rooms, a movie, the map). Then: python3 pc/tools/ubsan_summary.py ubsan_report.*
# UBSan prints each source location once per run, so the files stay small. The game keeps running after a report.
exe="${1:-build_pc/linux/recvx-ubsan}"
[ -x "$exe" ] || { echo "run_ubsan.sh: '$exe' not found or not executable (build it with make SANITIZE=1)" >&2; exit 1; }
shift
UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=0:log_path=$PWD/ubsan_report${UBSAN_OPTIONS:+:$UBSAN_OPTIONS}" \
    exec "$exe" "$@"
