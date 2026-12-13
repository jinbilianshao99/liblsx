#!/usr/bin/env bash
# Native release, not a cross builder. The first directory is a scratch parent:
# never load its CMakeCache.txt, existing artifacts, or install destinations.
# Usage: ./scripts/package-linux.sh [scratch-parent] [output-directory]
set -euo pipefail
export LC_ALL=C
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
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
build="$work/build"
args=(
    -DCMAKE_BUILD_TYPE=Release -DTARGET_TYPE=both "-DCOMPILER_TARGET=$label"
    -DENABLE_OPENMP=OFF -DENABLE_WEBSOCKET=ON -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
    -DLSX_INSTALL_WEBSOCKET_EXAMPLE=ON -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_INSTALL_BINDIR=bin -DCMAKE_INSTALL_INCLUDEDIR=include
    "-DCMAKE_INSTALL_PREFIX=$work/stage"
)
if [[ -n "${LSX_WEBSOCKET_BOOST_INCLUDE_DIR:-}" ]]; then
    args+=("-DLSX_WEBSOCKET_BOOST_INCLUDE_DIR=$LSX_WEBSOCKET_BOOST_INCLUDE_DIR")
fi
cmake -S "$root" -B "$build" "${args[@]}"
for key in LIBDIR:lib BINDIR:bin INCLUDEDIR:include; do
    grep -Eq "^CMAKE_INSTALL_${key%:*}:[^=]+=${key#*:}$" "$build/CMakeCache.txt" ||
        { echo "Non-relative install destination: $key" >&2; exit 2; }
done
version="$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Cannot resolve project version.' >&2; exit 2; }
name="liblsx-v$version-linux-$machine-websocket"
pkg="$work/stage/$name"
cmake --build "$build" --config Release --parallel "$jobs" --target \
    lsx_static lsx_shared lsx_websocket_static lsx_websocket_shared lsx_websocket_tests example_websocket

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
cp -- "$root/README.md" "$root/LICENSE" "$root/RELEASE.md" "$pkg/"
cp -R -- "$root/docs" "$root/example" "$pkg/"
mkdir -p "$pkg/examples" "$pkg/tests"
cp -- "$root/examples/README.md" "$root/examples/"*.cpp "$root/examples/"*.h "$pkg/examples/"
mkdir -p "$pkg/examples/quickstart"
cp -- "$root/examples/quickstart/"{CMakeLists.txt,main.cpp,README.md} "$pkg/examples/quickstart/"
mkdir -p "$pkg/benchmarks"
cp -- "$root/benchmarks/"{README.md,bench_frameparser.cpp} "$pkg/benchmarks/"
# test_bus.cpp references this implementation detail by relative path.
mkdir -p "$pkg/src/Bus"
cp -- "$root/src/Bus/Transaction.h" "$pkg/src/Bus/"
cp -- "$root/tests/README.md" "$root/tests/"*.cpp "$root/tests/"*.h "$pkg/tests/"
cp -- "$root/Include/Http/httplib用法.md" "$pkg/include/lsx/Http/"
find "$pkg/docs" -type f -name '*.md' -exec sed -i 's|\.\./Include/|../include/lsx/|g' {} +
for lib in liblsx liblsx_websocket; do
    test -s "$pkg/lib/$lib.a"
    test -s "$pkg/lib/$lib.so.$version"
done
test -e "$pkg/lib/liblsx.so.2"
test ! -e "$pkg/lib/liblsx.so.1"
test ! -e "$pkg/lib/liblsx.so.0"
test -e "$pkg/lib/liblsx_websocket.so.1"
test ! -e "$pkg/lib/liblsx_websocket.so.0"
if command -v readelf >/dev/null 2>&1; then
    readelf -d "$pkg/lib/liblsx.so.$version" | grep -F '[liblsx.so.2]' >/dev/null
    readelf -d "$pkg/lib/liblsx_websocket.so.$version" | grep -F '[liblsx_websocket.so.1]' >/dev/null
fi
test -s "$pkg/include/lsx/DataTransfer/WebSocket.h"
test -s "$pkg/include/lsx/WebSocket/WebSocket.h"
"$pkg/bin/example_websocket"

# Consume only the staged SDK as an unrelated C++17 application; in particular
# no private Boost include path, source includes, or fallback to another SDK.
cmake -S "$root/cmake/verify-install" -B "$work/consumer" -DCMAKE_BUILD_TYPE=Release \
    "-DSDK_ROOT=$pkg" "-Dlsx_DIR=$pkg/lib/cmake/lsx"
cmake --build "$work/consumer" --config Release --parallel "$jobs"
require_tests "$work/consumer" 4 "$work/consumer.log"
{
    echo "Version: $version"
    echo "Platform: Linux $machine"
    echo "Build: Release; WebSocket in separate liblsx_websocket; native"
    echo "Validation: WebSocket suite, echo; installed core + WebSocket static/shared consumers"
    if command -v readelf >/dev/null 2>&1; then
        for f in "$pkg/lib/liblsx.so.$version" "$pkg/lib/liblsx_websocket.so.$version" "$pkg/bin/example_websocket"; do
            printf '\n%s\n' "$(basename "$f")"
            readelf -W --version-info "$f" | awk '/Name: (GLIBC_|GLIBCXX_)/ {for(i=1;i<NF;i++) if ($i=="Name:") print $(i+1)}' | sort -uV
        done
    fi
} > "$pkg/BUILD-INFO.txt"
tar -C "$work/stage" -czf "$out/$name.tar.gz" "$name"
(cd "$out" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
printf 'Packaged %s\n' "$out/$name.tar.gz"
