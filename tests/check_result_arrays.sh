#!/bin/sh
# Standalone C++17 negative tests: expect our diagnostic, not an unrelated error.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for source in 'item' 'R(std::in_place)'; do
    for mapper in '&Packet::bytes' 'asArray'; do
        cat >"$tmp/map.cpp" <<CPP
#include "Result/Result.h"
struct Packet { unsigned char bytes[2]; };
using R = LSX_LIB::Result::Result<Packet>;
int main() {
    R item(std::in_place);
    auto asArray = [](const Packet& p) -> decltype(auto) { return (p.bytes); };
    auto result = $source.map($mapper);
}
CPP
        if "${CXX:-c++}" -std=c++17 -IInclude -fsyntax-only "$tmp/map.cpp" >"$tmp/log" 2>&1; then
            echo "Unexpectedly accepted: $source.map($mapper)" >&2
            exit 1
        fi
        grep -Fq 'Result::map cannot implicitly decay an array' "$tmp/log" || {
            cat "$tmp/log" >&2
            exit 1
        }
        echo "Rejected: $source.map($mapper)"
    done
done
