#!/usr/bin/env bash
# Usage: bash scripts/check-crypto.sh [<fresh-install>/include/lsx]
set -euo pipefail
if (( $# > 1 )); then echo "Usage: $0 [SDK_INCLUDE_ROOT]" >&2; exit 2; fi
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/aes.h"; rmdir -- "$tmp"' EXIT

# 模拟扁平的 aes.h 先于 tiny-AES 命中。三个变体及其包含的 aes.c 都不能走扁平路径。
printf '#error Unexpected flat AES header lookup\n' > "$tmp/aes.h"
"${CXX:-c++}" -std=c++17 -fsyntax-only -I"$tmp" -I"$root/Include" \
    -I"$root/Include/Crypto" -I"$root/Include/third_party/tiny-AES" \
    "$root/src/third_party/tiny-AES/aes_variants.cpp"
echo "PASS: AES-128/192/256 header resolution and context layout"

if (( $# == 1 )); then
    sdk=$1
    if [[ ! -f "$sdk/Crypto/lsx_crypto.h" || -e "$sdk/third_party/tiny-AES/aes.h" ]]; then
        echo "Expected public Crypto headers and no private tiny-AES header in $sdk" >&2
        exit 1
    fi
    "${CXX:-c++}" -std=c++17 -fsyntax-only -I"$sdk" -x c++ - <<'CPP'
#include <Crypto/lsx_crypto.h>
using LSX_LIB::Crypto::AesMode;
constexpr AesMode modes[] = {AesMode::ECB, AesMode::CBC, AesMode::CTR};
CPP
    echo "PASS: SDK Crypto public header and private-header exclusion"
fi
