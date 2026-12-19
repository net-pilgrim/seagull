#!/usr/bin/env bash
# End-to-end check for check-value look_ahead / look_back branching.
# Usage: tests/test_branch.sh [path/to/build/bin]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN_DIR="${1:-$ROOT/build/bin}"
SEAGULL="$BIN_DIR/seagull"
DICO="$ROOT/exe-env/diameter-env/config/base_cx.xml"
SCEN_DIR="$ROOT/exe-env/diameter-env/scenario"
PORT="${BRANCH_TEST_PORT:-13868}"
CALLS=3

if [ ! -x "$SEAGULL" ]; then
  echo "test_branch: missing executable $SEAGULL" >&2
  exit 1
fi

TMP="$(mktemp -d)"
SRV_PID=""
CLI_PID=""
cleanup() {
  for p in "$CLI_PID" "$SRV_PID"; do
    if [ -n "$p" ] && kill -0 "$p" 2>/dev/null; then
      kill -TERM "$p" 2>/dev/null || true
    fi
  done
  rm -rf "$TMP"
}
trap cleanup EXIT

cat >"$TMP/server.xml" <<EOF
<?xml version="1.0" encoding="ISO-8859-1"?>
<configuration name="Branch Test Server">
  <define entity="transport" name="trans-1" file="libtrans_ip.so"
    create_function="create_cipio_instance"
    delete_function="delete_cipio_instance"
    init-args="type=tcp"></define>
  <define entity="channel" name="channel-1" protocol="diameter-v1"
    transport="trans-1" open-args="mode=server;source=127.0.0.1:${PORT}"></define>
  <define entity="traffic-param" name="call-timeout-ms" value="3000"></define>
  <define entity="traffic-param" name="max-send" value="200"></define>
  <define entity="traffic-param" name="max-receive" value="200"></define>
  <define entity="traffic-param" name="max-simultaneous-calls" value="50"></define>
  <define entity="traffic-param" name="select-timeout-ms" value="50"></define>
  <define entity="traffic-param" name="log-stat-period" value="1"></define>
  <define entity="traffic-param" name="log-stat-file" value="$TMP/server-stat.csv"></define>
  <define entity="traffic-param" name="files-no-timestamp" value="true"></define>
</configuration>
EOF

cat >"$TMP/client.xml" <<EOF
<?xml version="1.0" encoding="ISO-8859-1"?>
<configuration name="Branch Test Client">
  <define entity="transport" name="trans-1" file="libtrans_ip.so"
    create_function="create_cipio_instance"
    delete_function="delete_cipio_instance"
    init-args="type=tcp"></define>
  <define entity="channel" name="channel-1" protocol="diameter-v1"
    transport="trans-1" open-args="mode=client;dest=127.0.0.1:${PORT}"></define>
  <define entity="traffic-param" name="call-rate" value="10"></define>
  <define entity="traffic-param" name="number-calls" value="${CALLS}"></define>
  <define entity="traffic-param" name="call-timeout-ms" value="3000"></define>
  <define entity="traffic-param" name="max-send" value="200"></define>
  <define entity="traffic-param" name="max-receive" value="200"></define>
  <define entity="traffic-param" name="max-simultaneous-calls" value="50"></define>
  <define entity="traffic-param" name="select-timeout-ms" value="50"></define>
  <define entity="traffic-param" name="log-stat-period" value="1"></define>
  <define entity="traffic-param" name="log-stat-file" value="$TMP/client-stat.csv"></define>
  <define entity="traffic-param" name="files-no-timestamp" value="true"></define>
</configuration>
EOF

read_pid() {
  local log="$1" i
  for i in $(seq 1 40); do
    if [ -f "$log" ]; then
      local p
      p="$(sed -n 's/^|A|PID \[\([0-9]*\)\].*/\1/p' "$log" | head -n 1)"
      if [ -n "$p" ]; then
        echo "$p"
        return 0
      fi
    fi
    sleep 0.1
  done
  return 1
}

export LD_LIBRARY_PATH="$BIN_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

"$SEAGULL" -bg -conf "$TMP/server.xml" -dico "$DICO" \
  -scen "$SCEN_DIR/branch.server.xml" \
  -log "$TMP/server.log" -llevel ET -notimelog >/dev/null 2>&1
SRV_PID="$(read_pid "$TMP/server.log")" || { echo "test_branch: server failed to start" >&2; cat "$TMP/server.log" >&2 || true; exit 1; }
sleep 0.3

"$SEAGULL" -bg -conf "$TMP/client.xml" -dico "$DICO" \
  -scen "$SCEN_DIR/branch.client.xml" \
  -log "$TMP/client.log" -llevel ET -notimelog >/dev/null 2>&1
CLI_PID="$(read_pid "$TMP/client.log")" || { echo "test_branch: client failed to start" >&2; cat "$TMP/client.log" >&2 || true; exit 1; }

# Wait up to 10s for client to finish all calls and log STOP
for _ in $(seq 1 100); do
  if grep -q '^|A|STOP  log' "$TMP/client.log" 2>/dev/null || ! kill -0 "$CLI_PID" 2>/dev/null; then
    break
  fi
  sleep 0.1
done
CLI_PID=""

# Let server flush its final stat row, then stop it cleanly
sleep 1.2
kill -INT "$SRV_PID" 2>/dev/null || true
for _ in $(seq 1 30); do
  kill -0 "$SRV_PID" 2>/dev/null || break
  sleep 0.1
done
SRV_PID=""

check_stats() {
  local role="$1" csv="$2" log="$3"
  if [ ! -f "$csv" ]; then
    echo "test_branch: missing $role stat csv ($csv)" >&2
    cat "$log" >&2 || true
    exit 1
  fi
  local ok
  ok="$(awk -F';' -v calls="$CALLS" '
    NR == 1 {
      for (i = 1; i <= NF; i++) {
        gsub(/^ +| +$/, "", $i)
        if ($i == "TrafficSuccessfulCall(C)") succ = i
        if ($i == "FailedCall(C)")            fail = i
        if ($i == "UnexpectedMsg(C)")         unex = i
      }
    }
    NR > 1 && NF > 1 && succ && fail && unex {
      s = $succ + 0; f = $fail + 0; u = $unex + 0
    }
    END {
      if (succ && s == calls && f == 0 && u == 0) print "OK"
      else printf "FAIL succ=%d fail=%d unex=%d (cols=%d,%d,%d)\n", s, f, u, succ, fail, unex
    }
  ' "$csv")"
  if [ "$ok" != "OK" ]; then
    echo "test_branch: $role failed ($ok)" >&2
    head -n 5 "$csv" >&2 || true
    echo "--- $role log ---" >&2
    cat "$log" >&2 || true
    exit 1
  fi
}

check_stats client "$TMP/client-stat.csv" "$TMP/client.log"
check_stats server "$TMP/server-stat.csv" "$TMP/server.log"
echo "test_branch: OK ($CALLS calls, look_ahead + look_back verified)"
