#!/usr/bin/env bash
# tools/prove.sh against a prover that is not one: a report with every law passes, and a prover that
# is killed, says nothing, leaves its count out, counts wrong or leaves out a law is a failure.
#   tests/prover.sh src/FILE.clvr DIR     (a file with laws, a directory for what it writes)
set -uo pipefail
cd "$(dirname "$0")/.."
src=$1
d=$PWD/$2
rm -rf "$d"
mkdir -p "$d"
cat > "$d/clever" << 'EOF'
#!/usr/bin/env bash
laws=$(sed -nE 's/^ *((private|internal|public) +)*law +([A-Za-z0-9_]+).*/\3/p' "$2")
n=$(printf '%s\n' "$laws" | grep -c '')
case $FAKE in
  killed) kill -9 $$ ;;
  silent) exit 0 ;;
  short) laws=$(printf '%s\n' "$laws" | sed 1d); n=$((n - 1)) ;;
  miscounted) n=$((n - 1)) ;;
esac
printf '%s\n' "$laws" | sed 's/^/proven (clever kernel)  /'
[[ $FAKE == uncounted ]] || echo "$n laws; no prover ran"
EOF
chmod +x "$d/clever"
bad=0
for k in whole killed silent short miscounted uncounted; do
  FAKE=$k CLEVER_BIN=$d/clever tools/prove.sh "$src" "$d/p.json" > "$d/$k.log" 2>&1
  r=$?
  if [[ $k == whole ]]; then [[ $r == 0 ]]; else [[ $r != 0 ]]; fi \
    || { echo "   WRONG: prover: $k: tools/prove.sh ended with $r"; bad=1; }
done
[[ $bad == 0 ]] && echo "   prover: a whole report passes, five broken ones are failures"
exit $bad
