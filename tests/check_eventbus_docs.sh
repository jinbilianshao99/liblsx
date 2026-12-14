#!/bin/sh
# Compile the actual guide snippets, not separately maintained copies.
set -eu
cd "$(dirname "$0")/.."
guide='example/EventBus/LIBLSX 工具库 EventBus 模块使用说明.md'
tmp=$(mktemp -d)
trap 'rm -f "$tmp/main.cpp" "$tmp/demo" "$tmp/output"; rmdir "$tmp"' EXIT

check() {
    awk -v heading="## $1" '
        { sub(/\r$/, "") }
        /^## / { section = ($0 == heading) }
        section && /^```cpp$/ { code = 1; next }
        code && /^```$/ { done = 1; exit }
        code { print }
        END { if (!done) exit 1 }
    ' "$guide" > "$tmp/main.cpp"
    "${CXX:-c++}" -std=c++17 -pthread -IInclude "$tmp/main.cpp" -o "$tmp/demo"
    "$tmp/demo" > "$tmp/output"
    printf '%s\n' "$2" | diff -u - "$tmp/output"
    printf 'PASS: %s\n' "$1"
}

check '快速上手' '传感器 1 数值 3.14'
check 'Subscription 句柄语义' '点击 1'
