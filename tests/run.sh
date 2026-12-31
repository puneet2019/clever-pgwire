#!/usr/bin/env bash
# The gate: everything that must hold before a commit (README.md, "Build and verify").
#
#   tests/run.sh            the fast tier (a minute once proofs are cached)
#   tests/run.sh --full     the same, with the larger case counts of the steps that have them
#
#  1. obligations: `clever check`; `clever fmt --check` of every source; `clever prove` of
#     every module (each law proven, or listed in tests/tested_laws.txt and passing
#     `clever test`; tests/prover.sh: a prover that dies or reports too little is a
#     failure); `clever laws --vacuity` of src/laws.clvr, its log decided by
#     tools/vacuity.sh; every export `@noabort(strict)`, exactly the lines of
#     tests/noabort.expect; `clever c --require-noabort`; no `unsafe` in src/
#  2. the CleverLang tests, each a program with its own clever.toml: tests/vectors/ (every
#     message against bytes assembled from the documentation, every refusal),
#     tests/pipeline/ (the reply queue against a model of the server, then changed bytes;
#     2,000 rounds, --full 20,000) and tests/rows/ (pgwire_rows against a loop on pgwire_next:
#     random connections, streams, widths and spans; 10,000 rounds, --full 100,000)
#  3. tests/live/ against the PostgreSQL 17 server tests/live.sh starts on the loopback
#     interface (initdb and postgres on PATH)
#  4. dist/ regenerates byte for byte, a C program compiles with it and sees the greatest
#     Query, Parse, Bind and CopyData taken and one byte more refused, and pgwire_rows stop where a U32
#     offset ends (tests/limits.c), and
#     tests/unit/clever.lock (the trust surface of the pgwire package) is current
#
# Heavy steps take the host lock (tools/heavy.sh). CLEVER_TV=strict: a function the translation validator rejects is an
# error. Expected outputs never come from the code under test: they are bytes and rules taken
# from the PostgreSQL 17 documentation, and what the server answers.
set -euo pipefail
cd "$(dirname "$0")/.."
export CLEVER_TV=strict
C=tools/clever.sh
OUT=out/test
mkdir -p "$OUT"
full=0; [[ ${1:-} == --full ]] && full=1
fail() { echo "FAIL: $*"; exit 1; }
step() { echo "== $*"; }

step "obligations"
$C check src/api.clvr > /dev/null
$C fmt --check src/*.clvr tests/*/*.clvr bench/*/*.clvr || fail "clever fmt --check: run clever fmt on the files above"
tests/prover.sh src/laws.clvr "$OUT/prover" || fail "tests/prover.sh: tools/prove.sh takes a broken report for a proof"
: > "$OUT/held.txt"     # laws of src/laws.clvr proven or tested in this run (witnesses)
for f in src/*.clvr; do
  tools/heavy.sh tools/prove.sh "$f" "$OUT/$(basename "$f" .clvr).proofs.json" > "$OUT/prove.log" 2>&1 \
    || { cat "$OUT/prove.log"; fail "clever prove $f"; }
  if grep -Eq '^(FAILED|failed)|^prove: killed' "$OUT/prove.log"; then cat "$OUT/prove.log"; fail "a proof of $f fails"; fi
  for law in $(grep -E '^unproven' "$OUT/prove.log" | awk '{print $2}'); do
    grep -q "^$f $law\( \|$\)" tests/tested_laws.txt || fail "$f: law $law is neither proven nor in tests/tested_laws.txt"
    $C test "$f" --law "$law" --n 20000 > "$OUT/test.log" 2>&1 || { cat "$OUT/test.log"; fail "$f: law $law fails its test"; }
    echo "$law" >> "$OUT/held.txt"
  done
  [[ $f == src/laws.clvr ]] && sed -nE 's/^proven( \([^)]*\))? +([A-Za-z0-9_]+).*/\2/p' "$OUT/prove.log" \
    | tee -a "$OUT/held.txt" > "$OUT/proven.txt"
  laws=$(grep -c '^proven' "$OUT/prove.log" || true)
  tested=$(grep -c '^unproven' "$OUT/prove.log" || true)
  [[ $f == src/api.clvr ]] && grep '^noabort' "$OUT/prove.log" | sed -E 's/ +/ /g' > "$OUT/noabort.txt"
  echo "   $f: $laws laws proven$([[ $tested != 0 ]] && echo ", $tested tested")"
done
vs=0; $C laws src/laws.clvr --vacuity -n 100 --seed 1 > "$OUT/vacuity.log" 2>&1 || vs=$?
[[ $vs == 0 || $vs == 4 ]] || { cat "$OUT/vacuity.log"; fail "clever laws --vacuity src/laws.clvr: exit $vs"; }
tools/vacuity.sh "$OUT/vacuity.log" tests/vacuity_ok.txt "$OUT/proven.txt" "$OUT/held.txt" \
  || fail "a vacuous law of src/laws.clvr (tests/vacuity_ok.txt, tools/vacuity.sh)"
diff -u tests/noabort.expect "$OUT/noabort.txt" || fail "the @noabort obligations differ from tests/noabort.expect"
[[ $(grep -c '^@noabort(strict)$' src/api.clvr) == $(grep -c '^export fun' src/api.clvr) ]] || fail "an export is not @noabort(strict)"
$C c src/api.clvr --require-noabort -o "$OUT/pgwire.c" > "$OUT/noabort.log" 2>&1 || { cat "$OUT/noabort.log"; fail "--require-noabort"; }
if grep -nE '\bunsafe\b' src/*.clvr | grep -vE '^[^:]+:[0-9]+:\s*//'; then fail "unsafe in src/"; fi
echo "   $(wc -l < tests/noabort.expect | tr -d ' ') exports @noabort(strict), proven; no unsafe"

step "CleverLang tests"
rounds=2000; [[ $full == 1 ]] && rounds=20000
# prog NAME: builds tests/NAME into out/test/NAME (never a binary of an earlier run)
prog() {
  rm -rf "${OUT:?}/$1"
  (cd "tests/$1" && "../../$C" build --release --no-lock -o "../../$OUT/$1") > "$OUT/$1.build.log" 2>&1 \
    || { cat "$OUT/$1.build.log"; fail "clever build tests/$1"; }
}
# ran NAME STATUS: shows its last line, or everything that is not ok
ran() {
  [[ $2 == 0 ]] || { grep -v '^ok' "$OUT/$1.log"; fail "tests/$1"; }
  tail -1 "$OUT/$1.log" | sed "s/^/   $1: /"
}
for d in vectors pipeline rows live; do prog $d; done
s=0; "$OUT/vectors/vectorstest" > "$OUT/vectors.log" 2>&1 || s=$?; ran vectors $s
s=0; "$OUT/pipeline/pipelinetest" $rounds 1 > "$OUT/pipeline.log" 2>&1 || s=$?; ran pipeline $s
s=0; "$OUT/rows/rowstest" $((rounds * 5)) 1 > "$OUT/rows.log" 2>&1 || s=$?; ran rows $s

step "against PostgreSQL"
postgres --version | sed 's/^/   /'
s=0; tests/live.sh "$OUT/live/livetest" > "$OUT/live.log" 2>&1 || s=$?; ran live $s

step "dist/ and clever.lock are current"
[[ -d dist ]] || fail "dist/ is missing: run tools/dist.sh"
tools/dist.sh "$OUT/dist" > /dev/null
for f in clever_pgwire.c clever_pgwire.h clever_pgwire.wasm; do
  cmp -s "$OUT/dist/$f" "dist/$f" || fail "dist/$f differs from what the sources and this compiler give: run tools/dist.sh"
done
printf '#include "clever_pgwire.h"\nint main(void) { return CLEVER_PGWIRE_IS_ERR(CLEVER_PGWIRE_E_ARG) ? 0 : 1; }\n' > "$OUT/abi.c"
cc -std=c11 -Wall -Wextra -Werror -I dist -o "$OUT/abi" "$OUT/abi.c" dist/clever_pgwire.c > "$OUT/abi.log" 2>&1 \
  || { cat "$OUT/abi.log"; fail "cc dist/clever_pgwire.c, clever_pgwire.h"; }
"$OUT/abi" || fail "the constants of dist/clever_pgwire.h"
cc -std=c11 -O2 -Wall -Wextra -Werror -I dist -o "$OUT/limits" tests/limits.c dist/clever_pgwire.c > "$OUT/limits.log" 2>&1 \
  || { cat "$OUT/limits.log"; fail "cc tests/limits.c"; }
"$OUT/limits" > "$OUT/limits.log" 2>&1 || { cat "$OUT/limits.log"; fail "tests/limits.c"; }
sed 's/^/   limits: /' "$OUT/limits.log"
[[ -f tests/unit/clever.lock ]] || fail "tests/unit/clever.lock is missing: review, then clever lock tests/unit --accept"
if ! $C lock tests/unit > "$OUT/lock.log" 2>&1; then
  grep -qv '^toolchain:' "$OUT/lock.log" && { cat "$OUT/lock.log"; fail "clever.lock differs from the pgwire package: review, then clever lock tests/unit --accept"; }
  echo "   note: the compiler differs from the one clever.lock was accepted with"
fi
echo "   dist/ regenerates byte for byte; tests/unit/clever.lock's pgwire surface matches"
echo "== ok"
