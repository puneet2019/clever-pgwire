#!/usr/bin/env bash
# Runs a program against a PostgreSQL 17 server of its own on the loopback interface, one that
# is gone afterwards: tests/live.sh BINARY [ARGS] runs `BINARY PORT ARGS`. alice logs in with
# SCRAM, carol with the password in clear, everybody else without one. Needs initdb and postgres on PATH.
set -euo pipefail
bin=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
shift
port=5533
D=$(mktemp -d)
P=
trap '[[ -z $P ]] || kill -9 "$P" 2> /dev/null; rm -rf "$D"' EXIT
initdb -D "$D/pg" -U postgres -A trust -E UTF8 --locale=C --no-sync > "$D/initdb.log" 2>&1 \
  || { cat "$D/initdb.log"; exit 1; }
{ echo 'host all alice 127.0.0.1/32 scram-sha-256'; echo 'host all carol 127.0.0.1/32 password'; cat "$D/pg/pg_hba.conf"; } > "$D/hba"
cp "$D/hba" "$D/pg/pg_hba.conf"
postgres -D "$D/pg" -p $port -h 127.0.0.1 -k "$D" > "$D/pg.log" 2>&1 &
P=$!; disown
for _ in $(seq 100); do pg_isready -q -U postgres -h 127.0.0.1 -p $port && break; sleep 0.1; done
"$bin" $port "$@" || { s=$?; tail -20 "$D/pg.log"; exit $s; }
