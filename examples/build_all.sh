#!/usr/bin/env bash
# Build the Linux examples against one static liblsx archive.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
bin="$root/examples/bin"
inc="$root/Include"
mkdir -p -- "$bin"
tmp="$(mktemp -d "$bin/objects.XXXXXXXX")"
trap 'rm -rf -- "$tmp"' EXIT
includes=("-I$inc" "-I$inc/third_party/miniz" "-I$inc/third_party/tiny-AES")
for d in "$inc"/*/; do includes+=("-I$d"); done
flags=(-O2 -Wall -Wextra -pthread)
objects=()
# Null-delimited paths support spaces. Keep the .c vendor sources as C.
while IFS= read -r -d '' src; do
    case "$src" in
        */miniz_zip.c) continue ;;
        *.c) compiler=("${CC:-gcc}" -std=c11) ;;
        *.cpp) compiler=("${CXX:-g++}" -std=c++17) ;;
    esac
    obj="$tmp/${#objects[@]}.o"
    "${compiler[@]}" "${flags[@]}" "${includes[@]}" -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_STDIO \
        -c "$src" -o "$obj"
    objects+=("$obj")
done < <(find "$root/src" -type f \( -name '*.cpp' -o -name '*.c' \) -print0 | sort -z)
ar rcs "$tmp/liblsx.a" "${objects[@]}"
mv -- "$tmp/liblsx.a" "$root/examples/liblsx.a"
for src in "$root"/examples/example_*.cpp; do
    name="$(basename "$src" .cpp)"
    "${CXX:-g++}" -std=c++17 "${flags[@]}" "${includes[@]}" "$src" "$root/examples/liblsx.a" -o "$bin/$name"
    echo "Built: bin/$name"
done
