#!/usr/bin/env bash
# Build case-insensitive include aliases that the original Windows compiler
# resolved automatically. System headers always take precedence.
set -euo pipefail

ROOT=${1:?repository root required}
CC=${2:-gcc}
OUT=${3:?include-shim output path required}
cd "$ROOT"

KATANA_SRC="include/recvx-decomp-katana/KATANA/Include"
KATANA_DST="build_pc/katana_inc"
mkdir -p "$KATANA_DST" "$OUT"

# Katana ships C-library headers that must not replace glibc's CRT.
if [[ -d "$KATANA_SRC" ]]; then
    while IFS= read -r -d '' file; do
        base=${file##*/}
        case "${base,,}" in
            assert.h|ctype.h|errno.h|float.h|limits.h|math.h|setjmp.h|stdarg.h|stddef.h|stdio.h|stdlib.h|string.h)
                continue ;;
        esac
        cp -u "$file" "$KATANA_DST/$base"
    done < <(find "$KATANA_SRC" -maxdepth 1 -type f -print0)
fi

include_roots=(
    pc/include
    build_pc/katana_inc
    include/ps2/veronica/prog
    include/recvx-decomp-cri/cri/mwlib/include
    include/recvx-decomp-cri/cri/mwlib/ee/include
    src/cri/mwlib/ee/lib/libadxe
    src/ps2/veronica/prog
)

read -r -a cc_cmd <<< "$CC"
mapfile -t system_dirs < <(
    LC_ALL=C "${cc_cmd[@]}" -m32 -E -Wp,-v -xc /dev/null 2>&1 |
        awk '
            /#include <\.\.\.> search starts here:/ { searching=1; next }
            /End of search list/ { searching=0 }
            searching {
                sub(/^[[:space:]]+/, "")
                sub(/[[:space:]]+\(framework directory\)$/, "")
                print
            }
        '
)

declare -A by_rel=()
declare -A by_base=()
for root in "${include_roots[@]}"; do
    [[ -d "$root" ]] || continue
    while IFS= read -r -d '' file; do
        relative=${file#"$root"/}
        relative_key=${relative,,}
        base=${file##*/}
        base_key=${base,,}
        [[ -n ${by_rel[$relative_key]+x} ]] || by_rel["$relative_key"]="$file"
        [[ -n ${by_base[$base_key]+x} ]] || by_base["$base_key"]="$file"
    done < <(find "$root" -type f -print0)
done

mapfile -t include_names < <(
    find src include pc -type f \( -name '*.c' -o -name '*.h' \) \
        ! -path 'pc/third_party/*' -print0 |
        xargs -0 grep -hE '^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"][^>"]+[>"]' 2>/dev/null |
        sed -E 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]([^>"]+)[>"].*/\1/' |
        sed 's#\\#/#g' | sort -u
)

made=0
unresolved=0
for name in "${include_names[@]}"; do
    [[ -n "$name" ]] || continue
    [[ "$name" != /* ]] || continue

    found=0
    for dir in "${include_roots[@]}" "${system_dirs[@]}"; do
        if [[ -f "$dir/$name" ]]; then
            found=1
            break
        fi
    done
    [[ "$found" -eq 0 ]] || continue

    # Relative quoted includes resolve against their own source file. Never
    # construct ../ symlinks that would escape the generated include directory.
    case "$name" in ../*|*/../*) continue ;; esac

    key=${name,,}
    target=${by_rel[$key]-}
    if [[ -z "$target" ]]; then
        base=${name##*/}
        target=${by_base[${base,,}]-}
    fi
    if [[ -z "$target" ]]; then
        unresolved=$((unresolved + 1))
        continue
    fi

    destination="$OUT/$name"
    mkdir -p "$(dirname "$destination")"
    absolute_target=$(realpath "$target")
    ln -sfn "$absolute_target" "$destination"
    made=$((made + 1))
done

printf 'Linux include aliases: %d created; %d unresolved optional/system spellings.\n' "$made" "$unresolved"
