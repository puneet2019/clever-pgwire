#!/usr/bin/env bash
# Decides the log of `clever laws FILE --vacuity`, whose exit status cannot be used: it exits 4
# when sampling never makes a law's guard false, also for a correct law whose guard is false
# only on inputs the sampler seldom draws, and 0 when a law could not be sampled at all
# (docs/DESIGN.md, "Tests"). It fails on a malformed line of LIST, on a law never sampled
# (`untested`), on a guard the solver shows true on every input (`bv VACUOUS`), and on a
# sampled `VACUOUS` law unless LIST gives it evidence that holds in this run:
#   LAW bv (reason)          the log has `bv ok law LAW: the guard is false at ...`
#   LAW witness=W (reason)   LAW is in PROVEN, and W is in HELD
# LOG: the output of `clever laws FILE --vacuity`; LIST: tests/vacuity_ok.txt; PROVEN: the laws
# proven in this run; HELD: the laws proven or passing `clever test` in this run, one per line.
# Prints one line per decision; exit 1 on a failure, 2 on a usage error.
#   tools/vacuity.sh LOG LIST PROVEN HELD
set -euo pipefail
[[ $# == 4 ]] || { echo "usage: $0 LOG LIST PROVEN HELD" >&2; exit 2; }
log=$1 list=$2 proven=$3 held=$4
bad=0
no() { echo "   vacuity FAIL $*"; bad=1; }
ok() { echo "   vacuity ok   $*"; }
line_re='^[A-Za-z0-9_]+ (bv|witness=[A-Za-z0-9_]+) \(.+\)$'
while read -r line; do
  [[ $line =~ $line_re ]] || no "malformed line in $list: $line"
done < <(grep -vE '^(#|$)' "$list")
for law in $(sed -n 's/^law \([A-Za-z0-9_]*\): untested:.*/\1/p' "$log"); do
  no "$law: never sampled (\`untested\`), so its guard was never evaluated"
done
for law in $(sed -n 's/^bv VACUOUS law \([A-Za-z0-9_]*\):.*/\1/p' "$log"); do
  no "$law: the solver shows its guard true on every input"
done
for law in $(sed -n 's/^VACUOUS law \([A-Za-z0-9_]*\):.*/\1/p' "$log"); do
  evidence=$(awk -v l="$law" '$1 == l { print $2; exit }' "$list")
  case $evidence in
    bv)
      if grep -q "^bv ok law $law: the guard is false at " "$log"; then
        ok "$law: sampled only; the solver finds the guard false"
      else
        no "$law: listed as bv, but the solver did not find the guard false"
      fi ;;
    witness=*)
      if ! grep -qxF "$law" "$proven"; then
        no "$law: not proven here; a witness vouches only for a proven law"
      elif grep -qxF "${evidence#witness=}" "$held"; then
        ok "$law: sampled only; proven, and its witness ${evidence#witness=} holds"
      else
        no "$law: its witness ${evidence#witness=} is not proven or tested in this run"
      fi ;;
    *) no "$law: sampling never made its guard false, and $list gives no evidence for it" ;;
  esac
done
exit $bad
