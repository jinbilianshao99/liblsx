#!/usr/bin/env bash
# Maintainers only: emit a candidate list from version-controlled files.
# Review the diff before committing; package-linux.sh never runs this script.
set -euo pipefail
export LC_ALL=C
cd "$(dirname "${BASH_SOURCE[0]}")/.."
git ls-files -z -- . | while IFS= read -r -d '' path; do
    case "$path" in
        Include/SQL/SQLite3/sqlite3-*) continue ;;
        Include/third_party/miniz/LICENSE|Include/third_party/README.md) kind=notice ;;
        Include/third_party/*.h) kind=build ;;
        Include/*.h|Include/*.hpp|Include/Http/httplib用法.md) kind=public ;;
        README.md|RELEASE.md|LICENSE|scripts/README.md|docs/*.md|docs/validation-0.9.0/*.tsv|example/*.md|src/DataTransfer/TcpSend.h|src/DataTransfer/SocketSession.h|src/DataTransfer/SocketTimeout.h|src/DataTransfer/WakeSignal.h|\
        src/Bus/Transaction.h|src/IPC/ListenerWait.h|src/MemoryManagement/SharedMemoryCleanup.h|\
        examples/README.md|examples/TEST_CASES.md|examples/*.cpp|examples/*.h|\
        examples/quickstart/CMakeLists.txt|examples/quickstart/README.md|\
        tests/README.md|tests/optional/README.md|tests/*.cpp|tests/*.h|benchmarks/README.md|benchmarks/bench_frameparser.cpp|benchmarks/bench_embedded.cpp|benchmarks/results/*.csv)
            kind=copy ;;
        CMakeLists.txt|toolchains/*.cmake|cmake/*.cmake|cmake/*.in|cmake/*/CMakeLists.txt|\
        examples/CMakeLists.txt|tests/CMakeLists.txt|src/*.c|src/*.cpp|src/*.h|src/*.hpp)
            kind=build ;;
        *) continue ;;
    esac
    printf '%s %s\n' "$kind" "$path"
done
