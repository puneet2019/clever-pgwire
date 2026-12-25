#!/usr/bin/env bash
# dist/: the drop-in files, regenerated from src/ by the compiler tools/clever.sh runs:
#   clever_pgwire.c      `clever c --require-noabort` (one translation unit, no dependencies)
#   clever_pgwire.h      `clever header` (the exports' prototypes and host obligations), then
#                        src/abi.h (the words of st, ev and f, the codes and limits)
#   clever_pgwire.wasm   `clever wasm --direct` (Clever's verified Wasm 2.0 emitter)
# Strict translation validation throughout. tests/run.sh checks they are current.
#   tools/dist.sh [DIR]
set -euo pipefail
cd "$(dirname "$0")/.."
d=${1:-dist}
mkdir -p "$d"
CLEVER_TV=strict tools/clever.sh c src/api.clvr --require-noabort -o "$d/clever_pgwire.c" > /dev/null
CLEVER_TV=strict tools/clever.sh header src/api.clvr -o "$d/clever_pgwire.h.tmp"
cat "$d/clever_pgwire.h.tmp" src/abi.h > "$d/clever_pgwire.h"
rm -f "$d/clever_pgwire.h.tmp"
CLEVER_TV=strict tools/clever.sh wasm src/api.clvr --direct --require-noabort -o "$d/clever_pgwire.wasm"
echo "dist: $(wc -c < "$d/clever_pgwire.c" | tr -d ' ') bytes of C, $(wc -c < "$d/clever_pgwire.wasm" | tr -d ' ') bytes of wasm"
