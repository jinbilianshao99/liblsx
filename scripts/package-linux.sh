#!/usr/bin/env bash
# Native release, not a cross builder. The first directory is a scratch parent:
# never load its CMakeCache.txt, existing artifacts, or install destinations.
# Usage: ./scripts/package-linux.sh [scratch-parent] [output-directory]
set -euo pipefail
export LC_ALL=C
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
scratch="$(realpath -m "${1:-$root/build/package-linux}")"
out="$(realpath -m "${2:-$root/dist}")"
jobs="${JOBS:-2}"
[[ "$jobs" =~ ^[1-9][0-9]*$ ]] || { echo 'JOBS must be a positive integer.' >&2; exit 2; }
[[ "$(uname -s)" == Linux ]] || { echo 'Native Linux required.' >&2; exit 2; }
case "$(uname -m)" in
    x86_64) machine=x86_64; label=x86 ;;
    aarch64) machine=aarch64; label=arm64 ;;
    *) echo 'Supported package hosts: x86_64, aarch64.' >&2; exit 2 ;;
esac
[[ -z "${CMAKE_TOOLCHAIN_FILE:-}" ]] || { echo 'Unset CMAKE_TOOLCHAIN_FILE for native packaging.' >&2; exit 2; }
unset DESTDIR
mkdir -p -- "$scratch" "$out"
work="$(mktemp -d "$scratch/lsx.XXXXXXXX")"
trap 'rm -rf -- "$work"' EXIT
# A checked-in allowlist also works in source archives without .git.
# Isolate build inputs before any CMake globbing, not just before copying docs.
files=()
payload=()
expected="$work/expected"
while IFS=' ' read -r kind rel; do
    rel="${rel%$'\r'}"
    [[ -n "$rel" && -f "$root/$rel" && "$(realpath -e -- "$root/$rel")" == "$root/$rel" ]] ||
        { echo "Missing or non-canonical SDK input: $rel" >&2; exit 2; }
    files+=("$rel")
    case "$kind" in
        build) continue ;;
        copy) payload+=("$rel"); dest="$rel" ;;
        public) dest="include/lsx/${rel#Include/}" ;;
        notice) dest="share/licenses/lsx/${rel##*/}" ;;
        *) echo "Unknown manifest action: $kind" >&2; exit 2 ;;
    esac
    printf '%s\n' "$dest" >> "$expected"
done < "$root/scripts/sdk-files.txt"
mkdir -p "$work/source"
(cd "$root" && cp --parents -- "${files[@]}" "$work/source")
root="$work/source"
build="$work/build"
args=(
    -DCMAKE_BUILD_TYPE=Release -DTARGET_TYPE=both "-DCOMPILER_TARGET=$label"
    -DENABLE_OPENMP=OFF -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
    -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_DATADIR=share
    -DCMAKE_INSTALL_BINDIR=bin -DCMAKE_INSTALL_INCLUDEDIR=include
    "-DCMAKE_INSTALL_PREFIX=$work/stage"
)
cmake -S "$root" -B "$build" "${args[@]}"
for key in LIBDIR:lib BINDIR:bin INCLUDEDIR:include DATADIR:share; do
    grep -Eq "^CMAKE_INSTALL_${key%:*}:[^=]+=${key#*:}$" "$build/CMakeCache.txt" ||
        { echo "Non-relative install destination: $key" >&2; exit 2; }
done
version="$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Cannot resolve project version.' >&2; exit 2; }
abi="$(sed -n 's/^LSX_SOVERSION:INTERNAL=//p' "$build/CMakeCache.txt")"
[[ "$abi" =~ ^[0-9]+$ ]] || { echo 'Cannot resolve library ABI.' >&2; exit 2; }
name="liblsx-v$version-unified-linux-$machine"
pkg="$work/stage/$name"
cmake --build "$build" --config Release --parallel "$jobs" --target \
    lsx_static lsx_shared lsx_tests example_websocket

# Older CTest versions can succeed on empty selections. An absent or skipped
# required smoke test must not be described as having passed.
require_tests() {
    local where="$1" expected="$2" log="$3"
    shift 3
    (cd "$where" && ctest -C Release --output-on-failure "$@") | tee "$log"
    [[ "$(grep -Ec 'Test +#[0-9]+: .* +Passed +' "$log")" == "$expected" ]] ||
        { echo "Expected $expected passing tests in $where" >&2; exit 1; }
}
require_tests "$build" 2 "$work/ctest.log" -R '^(lsx_websocket_tests|example_websocket)$'
cmake --install "$build" --config Release --prefix "$pkg"
cmake --install "$build" --config Release --prefix "$pkg" --component Examples
(cd "$root" && cp --parents -- "${payload[@]}" "$pkg")
cp -- "$root/Include/Http/httplib用法.md" "$pkg/include/lsx/Http/"
find "$pkg/docs" "$pkg/example" -type f -name '*.md' -exec sed -i 's|\.\./Include/|../include/lsx/|g' {} +
test -s "$pkg/lib/liblsx.a"
test -s "$pkg/lib/liblsx.so.$version"
test -e "$pkg/lib/liblsx.so.$abi"
# Refuse extra libraries or stale plug-ins instead of packaging a mixed SDK.
for f in "$pkg"/lib/lib*.a "$pkg"/lib/lib*.so*; do
    case "${f##*/}" in
        liblsx.a|liblsx.so|liblsx.so.$abi|"liblsx.so.$version") ;;
        *) echo "Unexpected library in unified SDK: $f" >&2; exit 1 ;;
    esac
done
if command -v readelf >/dev/null 2>&1; then
    readelf -d "$pkg/lib/liblsx.so.$version" | grep -F "[liblsx.so.$abi]" >/dev/null
fi
test -s "$pkg/include/lsx/DataTransfer/WebSocket.h"
test -s "$pkg/include/lsx/WebSocket/WebSocket.h"
"$pkg/bin/example_websocket"

# Consume only the staged SDK as an unrelated C++17 application; in particular
# no source include paths or fallback to another SDK.
cmake -S "$root/cmake/verify-install" -B "$work/consumer" -DCMAKE_BUILD_TYPE=Release \
    "-DSDK_ROOT=$pkg" "-Dlsx_DIR=$pkg/lib/cmake/lsx"
cmake --build "$work/consumer" --config Release --parallel "$jobs"
require_tests "$work/consumer" 4 "$work/consumer.log"
{
    echo "Version: $version"
    echo "Platform: Linux $machine"
    echo "Build: Release; WebSocket included in liblsx (native sockets)"
    echo "Validation: WebSocket suite, echo; installed static/shared liblsx consumers (Crypto and WebSocket)"
    if command -v readelf >/dev/null 2>&1; then
        for f in "$pkg/lib/liblsx.so.$version" "$pkg/bin/example_websocket"; do
            printf '\n%s\n' "$(basename "$f")"
            readelf -W --version-info "$f" | awk '/Name: (GLIBC_|GLIBCXX_)/ {for(i=1;i<NF;i++) if ($i=="Name:") print $(i+1)}' | sort -uV
        done
    fi
} > "$pkg/BUILD-INFO.txt"
# Compare the actual archive (not just its source tree) against the manifest
# plus a small, explicit set of generated outputs before publishing either file.
printf '%s\n' BUILD-INFO.txt bin/example_websocket lib/liblsx.a lib/liblsx.so \
    "lib/liblsx.so.$abi" "lib/liblsx.so.$version" \
    lib/cmake/lsx/lsx{Config,ConfigVersion,Targets,Targets-release}.cmake >> "$expected"
sort -o "$expected" "$expected"
tar -C "$work/stage" -czf "$work/$name.tar.gz" "$name"
tar --quoting-style=literal -tzf "$work/$name.tar.gz" |
    sed -e '/\/$/d' -e 's|^[^/]*/||' | sort > "$work/actual"
diff -u "$expected" "$work/actual"
mv -- "$work/$name.tar.gz" "$out/$name.tar.gz"
(cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
printf 'Packaged %s\n' "$out/$name.tar.gz"
