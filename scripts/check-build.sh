#!/usr/bin/env bash
# Linux host build/SDK regression. No LAN tests. --sdk adds loopback smoke tests.
set -euo pipefail
export LC_ALL=C
cd "$(dirname "${BASH_SOURCE[0]}")/.."
if (( $# > 1 )) || [[ "${1:-}" != "" && "${1:-}" != --sdk ]]; then
    echo 'Usage: scripts/check-build.sh [--sdk]' >&2
    exit 2
fi
tmp="$(mktemp -d)"
trap 'rm -rf -- "$tmp"' EXIT
fail() { echo "FAIL: $*" >&2; exit 1; }
if [[ -e .git ]] && command -v git >/dev/null; then
    scripts/sdk-manifest.sh > "$tmp/proposed"
    diff -u scripts/sdk-files.txt "$tmp/proposed" || fail 'Review SDK inventory before packaging'
fi

# Invalid platforms must fail before any build starts, including when another
# entry in the list is valid. A marker detects even an attempted CMake call.
mkdir -p "$tmp/shim" "$tmp/build/x86"
: > "$tmp/build/x86/CMakeCache.txt"
cp build_all.sh "$tmp/"
printf '%s\n' '#!/bin/sh' 'touch "$MARKER"' > "$tmp/shim/cmake"
chmod +x "$tmp/shim/cmake"
(
    export PATH="$tmp/shim:$PATH" MARKER="$tmp/started"
    export ARM64_TOOLCHAIN_PREFIX="$tmp/absent"
    for platforms in x86,arn64 x86,,arm64 x86, '' ',x86'; do
        bash "$tmp/build_all.sh" -p "$platforms" >"$tmp/invalid" 2>&1 && fail "Accepted: $platforms"
    done
    bash "$tmp/build_all.sh" --strict -p x86,arm64 >"$tmp/strict" 2>&1 && fail 'Ignored --strict'
    [[ ! -e "$MARKER" ]] || fail 'Ran CMake before validating all platforms'
    bash "$tmp/build_all.sh" -p ' x86 , arm64 ' >"$tmp/optional"
    [[ -f "$MARKER" ]] || fail 'Optional missing ARM compiler suppressed native build'
)
echo 'PASS BLD-04: rejected invalid platforms and missing strict toolchain before CMake'

# Register, disable, then re-enable in one directory. CTest -N enumerates only.
configure() {
    cmake -S . -B "$tmp/reuse" -DENABLE_TESTS="$1" -DBUILD_EXAMPLES="$1" >"$tmp/configure"
    (cd "$tmp/reuse" && ctest -N -C Release) >"$tmp/list"
}
configure ON
grep -q ': example_channel$' "$tmp/list"
configure OFF
grep -q '^Total Tests: 0$' "$tmp/list"
configure ON
grep -q ': example_channel$' "$tmp/list"
echo 'PASS BLD-01: ON/ON -> OFF/OFF (0 registered) -> ON/ON'
if [[ "${1:-}" != --sdk ]]; then exit 0; fi

# Prepare an archive-style tree with no Git metadata, plus local-only scratch
# files, including source/header names which would match recursive globs.
mkdir -p "$tmp/src/scripts"
cp scripts/{package-linux.sh,sdk-files.txt} "$tmp/src/scripts/"
mapfile -t inputs < <(cut -d' ' -f2- scripts/sdk-files.txt)
cp --parents -- "${inputs[@]}" "$tmp/src"
for path in docs/marker.log example/Thread/marker.txt examples/example_marker.cpp src/marker.cpp Include/marker.h; do
    echo 'local marker' > "$tmp/src/$path"
done
bash "$tmp/src/scripts/package-linux.sh" "$tmp/scratch" "$tmp/dist"
(cd "$tmp/dist" && sha256sum -c ./*.sha256)
tar -tzf "$tmp"/dist/*.tar.gz > "$tmp/members"
if grep -E '/(example_)?marker[.]|/include/lsx/third_party/' "$tmp/members"; then
    fail 'Unapproved file or private vendor header in SDK'
fi
mkdir "$tmp/sdk"
tar -xzf "$tmp"/dist/*.tar.gz --strip-components=1 -C "$tmp/sdk"
sdk="$tmp/sdk"
cmake -S "$sdk/examples/quickstart" -B "$tmp/consumer" -DLSX_USE_INSTALLED=ON "-Dlsx_DIR=$sdk/lib/cmake/lsx"
cmake --build "$tmp/consumer" --config Release
(cd "$tmp/consumer" && ctest -C Release --output-on-failure -V -R '^quickstart$') | tee "$tmp/quickstart"
grep -Eq 'Test +#[0-9]+: quickstart .*Passed' "$tmp/quickstart"
echo 'PASS BLD-03: no-Git SDK, local markers excluded, installed quickstart passed'

# Test the static and shared symbol tables separately. Link and run in both
# orders with an independent copy of the bundled C code (no private defines).
lib="$sdk/lib/liblsx.a"
nm -g --defined-only "$lib" > "$tmp/static"
nm -D --defined-only "$sdk/lib/liblsx.so" > "$tmp/shared"
if grep -E ' (miniz_|mz_|tdefl_|tinfl_|AES_)' "$tmp/static" "$tmp/shared" ||
   grep -F ' lsx_private_' "$tmp/shared"; then
    fail 'Vendor symbols leaked'
fi
objects=()
for name in miniz miniz_tdef miniz_tinfl; do
    "${CC:-cc}" -IInclude/third_party/miniz -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_STDIO \
        -c "src/third_party/miniz/$name.c" -o "$tmp/$name.o"
    objects+=("$tmp/$name.o")
done
"${CXX:-c++}" -std=c++17 -I"$sdk/include/lsx" -c "$sdk/examples/example_compress.cpp" -o "$tmp/app.o"
"${CXX:-c++}" "$tmp/app.o" "$lib" "${objects[@]}" -pthread -o "$tmp/first"
"${CXX:-c++}" "$tmp/app.o" "${objects[@]}" "$lib" -pthread -o "$tmp/last"
"$tmp/first"
"$tmp/last"
echo 'PASS BLD-02: no raw C exports, independent miniz linked and ran in both orders'
