#!/usr/bin/env bash
# End-to-end verification of YAML support and xml2yaml converter.
# Usage: tests/test_yaml.sh [path/to/build/bin]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN_DIR="${1:-$ROOT/build/bin}"
SEAGULL="$BIN_DIR/seagull"
XML2YAML="$BIN_DIR/xml2yaml"
PORT="${YAML_TEST_PORT:-13870}"
HTTP_PORT="${YAML_HTTP_PORT:-18888}"

if [ ! -x "$SEAGULL" ] || [ ! -x "$XML2YAML" ]; then
  echo "test_yaml: missing $SEAGULL or $XML2YAML (build with -DSEAGULL_WITH_YAML=ON)" >&2
  exit 1
fi

TMP="$(mktemp -d)"
PIDS=()
cleanup() {
  for p in "${PIDS[@]}"; do
    if [ -n "$p" ] && kill -0 "$p" 2>/dev/null; then
      kill -TERM "$p" 2>/dev/null || true
    fi
  done
  rm -rf "$TMP"
}
trap cleanup EXIT

export LD_LIBRARY_PATH="$BIN_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

# ---------------------------------------------------------------------------
# 1. Round-trip verify EVERY bundled XML file (exe-env + remote-ctrl + docker)
# ---------------------------------------------------------------------------
count=0
while IFS= read -r xml; do
  if ! "$XML2YAML" --verify "$xml"; then
    echo "test_yaml: round-trip FAILED on $xml" >&2
    exit 1
  fi
  count=$((count + 1))
done < <(find "$ROOT/exe-env" "$ROOT/docker" "$ROOT/generator-control" -name '*.xml' | sort)
echo "test_yaml: round-trip verified $count bundled XML files"

# ---------------------------------------------------------------------------
# Helpers for background Seagull runs
# ---------------------------------------------------------------------------
read_pid() {
  local log="$1" i p
  for i in $(seq 1 40); do
    if [ -f "$log" ]; then
      p="$(sed -n 's/^|A|PID \[\([0-9]*\)\].*/\1/p' "$log" | head -n 1)"
      if [ -n "$p" ]; then
        echo "$p"
        return 0
      fi
    fi
    sleep 0.1
  done
  echo "test_yaml: no PID in $log:" >&2
  cat "$log" >&2 || true
  return 1
}

wait_stop() {
  local log="$1" pid="$2" i
  for i in $(seq 1 100); do
    if grep -q '^|A|STOP  log' "$log" 2>/dev/null || ! kill -0 "$pid" 2>/dev/null; then
      return 0
    fi
    sleep 0.1
  done
  return 1
}

check_csv() {
  local label="$1" csv="$2" calls="$3" log="$4" ok
  ok="$(awk -F';' -v calls="$calls" '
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
      else printf "FAIL succ=%d fail=%d unex=%d\n", s, f, u
    }
  ' "$csv")"
  if [ "$ok" != "OK" ]; then
    echo "test_yaml: $label failed ($ok)" >&2
    cat "$log" >&2 || true
    exit 1
  fi
}

# ---------------------------------------------------------------------------
# 2. Pure-YAML Diameter run (YAML conf + YAML dico + YAML branch scenario)
# ---------------------------------------------------------------------------
"$XML2YAML" "$ROOT/exe-env/diameter-env/config/base_cx.xml" "$TMP/base_cx.yaml"
"$XML2YAML" "$ROOT/exe-env/diameter-env/scenario/branch.server.xml" "$TMP/branch.server.yaml"
"$XML2YAML" "$ROOT/exe-env/diameter-env/scenario/branch.client.xml" "$TMP/branch.client.yaml"

cat >"$TMP/server.yaml" <<EOF
configuration:
  name: YAML Diameter Server
  body:
    - define:
        entity: transport
        name: trans-1
        file: libtrans_ip.so
        create_function: create_cipio_instance
        delete_function: delete_cipio_instance
        init-args: type=tcp
    - define:
        entity: channel
        name: channel-1
        protocol: diameter-v1
        transport: trans-1
        open-args: mode=server;source=127.0.0.1:${PORT}
    - define: { entity: traffic-param, name: call-timeout-ms, value: "3000" }
    - define: { entity: traffic-param, name: max-send, value: "200" }
    - define: { entity: traffic-param, name: max-receive, value: "200" }
    - define: { entity: traffic-param, name: max-simultaneous-calls, value: "50" }
    - define: { entity: traffic-param, name: select-timeout-ms, value: "50" }
    - define: { entity: traffic-param, name: log-stat-period, value: "1" }
    - define: { entity: traffic-param, name: log-stat-file, value: "$TMP/srv-stat.csv" }
    - define: { entity: traffic-param, name: files-no-timestamp, value: "true" }
EOF

cat >"$TMP/client.yaml" <<EOF
configuration:
  name: YAML Diameter Client
  body:
    - define:
        entity: transport
        name: trans-1
        file: libtrans_ip.so
        create_function: create_cipio_instance
        delete_function: delete_cipio_instance
        init-args: type=tcp
    - define:
        entity: channel
        name: channel-1
        protocol: diameter-v1
        transport: trans-1
        open-args: mode=client;dest=127.0.0.1:${PORT}
    - define: { entity: traffic-param, name: call-rate, value: "10" }
    - define: { entity: traffic-param, name: number-calls, value: "3" }
    - define: { entity: traffic-param, name: call-timeout-ms, value: "3000" }
    - define: { entity: traffic-param, name: max-send, value: "200" }
    - define: { entity: traffic-param, name: max-receive, value: "200" }
    - define: { entity: traffic-param, name: max-simultaneous-calls, value: "50" }
    - define: { entity: traffic-param, name: select-timeout-ms, value: "50" }
    - define: { entity: traffic-param, name: log-stat-period, value: "1" }
    - define: { entity: traffic-param, name: log-stat-file, value: "$TMP/cli-stat.csv" }
    - define: { entity: traffic-param, name: files-no-timestamp, value: "true" }
EOF

"$SEAGULL" -bg -conf "$TMP/server.yaml" -dico "$TMP/base_cx.yaml" \
  -scen "$TMP/branch.server.yaml" \
  -log "$TMP/srv.log" -llevel ET -notimelog || { cat "$TMP/srv.log" >&2 || true; exit 1; }
SRV_PID="$(read_pid "$TMP/srv.log")"
PIDS+=("$SRV_PID")
sleep 0.3

"$SEAGULL" -bg -conf "$TMP/client.yaml" -dico "$TMP/base_cx.yaml" \
  -scen "$TMP/branch.client.yaml" \
  -log "$TMP/cli.log" -llevel ET -notimelog || { cat "$TMP/cli.log" >&2 || true; exit 1; }
CLI_PID="$(read_pid "$TMP/cli.log")"
PIDS+=("$CLI_PID")
wait_stop "$TMP/cli.log" "$CLI_PID"

sleep 1.2
kill -INT "$SRV_PID" 2>/dev/null || true
wait_stop "$TMP/srv.log" "$SRV_PID" || true

check_csv "pure-yaml client" "$TMP/cli-stat.csv" 3 "$TMP/cli.log"
check_csv "pure-yaml server" "$TMP/srv-stat.csv" 3 "$TMP/srv.log"

# ---------------------------------------------------------------------------
# 3. Mixed XML + YAML run (YAML conf + XML dico + YAML scenario)
# ---------------------------------------------------------------------------
sed "s|srv-stat.csv|msrv-stat.csv|" "$TMP/server.yaml" > "$TMP/server-mix.yaml"
sed "s|cli-stat.csv|mix-stat.csv|" "$TMP/client.yaml" > "$TMP/client-mix.yaml"
"$SEAGULL" -bg -conf "$TMP/server-mix.yaml" \
  -dico "$ROOT/exe-env/diameter-env/config/base_cx.xml" \
  -scen "$TMP/branch.server.yaml" \
  -log "$TMP/msrv.log" -llevel ET -notimelog >/dev/null || { cat "$TMP/msrv.log" >&2 || true; exit 1; }
MSRV_PID="$(read_pid "$TMP/msrv.log")"
PIDS+=("$MSRV_PID")
sleep 0.3

"$SEAGULL" -bg -conf "$TMP/client-mix.yaml" \
  -dico "$ROOT/exe-env/diameter-env/config/base_cx.xml" \
  -scen "$TMP/branch.client.yaml" \
  -log "$TMP/mix.log" -llevel ET -notimelog >/dev/null || { cat "$TMP/mix.log" >&2 || true; exit 1; }
MIX_PID="$(read_pid "$TMP/mix.log")"
PIDS+=("$MIX_PID")
wait_stop "$TMP/mix.log" "$MIX_PID"

sleep 1.2
kill -INT "$MSRV_PID" 2>/dev/null || true
wait_stop "$TMP/msrv.log" "$MSRV_PID" || true

check_csv "mixed xml+yaml client" "$TMP/mix-stat.csv" 3 "$TMP/mix.log"
check_csv "mixed xml+yaml server" "$TMP/msrv-stat.csv" 3 "$TMP/msrv.log"
echo "test_yaml: pure-YAML and mixed XML+YAML Diameter runs OK"

# ---------------------------------------------------------------------------
# 4. Text-protocol with CDATA (HTTP) converted to YAML and run E2E
# ---------------------------------------------------------------------------
"$XML2YAML" "$ROOT/exe-env/http-env/config/http-dictionary.xml" "$TMP/http-dico.yaml"
"$XML2YAML" "$ROOT/exe-env/http-env/scenario/server.xml" "$TMP/http-srv-scen.yaml"
"$XML2YAML" "$ROOT/exe-env/http-env/scenario/client.xml" "$TMP/http-cli-scen.yaml"
sed -i "s|127.0.0.1:8888|127.0.0.1:${HTTP_PORT}|g" "$TMP/http-cli-scen.yaml"

cat >"$TMP/http-srv.yaml" <<EOF
configuration:
  name: YAML HTTP Server
  body:
    - define:
        entity: transport
        name: trans-ip-v4
        file: libtrans_ip.so
        create_function: create_cipio_instance
        delete_function: delete_cipio_instance
        init-args: type=tcp
    - define:
        entity: channel
        name: channel-1
        protocol: http-protocol
        transport: trans-ip-v4
        open-args: mode=server;source=127.0.0.1:${HTTP_PORT}
    - define: { entity: traffic-param, name: call-timeout-ms, value: "3000" }
    - define: { entity: traffic-param, name: max-send, value: "200" }
    - define: { entity: traffic-param, name: max-receive, value: "200" }
    - define: { entity: traffic-param, name: max-simultaneous-calls, value: "50" }
    - define: { entity: traffic-param, name: select-timeout-ms, value: "50" }
    - define: { entity: traffic-param, name: log-stat-period, value: "1" }
    - define: { entity: traffic-param, name: log-stat-file, value: "$TMP/http-srv-stat.csv" }
    - define: { entity: traffic-param, name: files-no-timestamp, value: "true" }
EOF

cat >"$TMP/http-cli.yaml" <<EOF
configuration:
  name: YAML HTTP Client
  body:
    - define:
        entity: transport
        name: trans-ip-v4
        file: libtrans_ip.so
        create_function: create_cipio_instance
        delete_function: delete_cipio_instance
        init-args: type=tcp
    - define:
        entity: channel
        name: channel-1
        protocol: http-protocol
        transport: trans-ip-v4
        global: no
        open-args: mode=client;dest=127.0.0.1:${HTTP_PORT}
    - define: { entity: traffic-param, name: call-rate, value: "5" }
    - define: { entity: traffic-param, name: number-calls, value: "2" }
    - define: { entity: traffic-param, name: call-timeout-ms, value: "3000" }
    - define: { entity: traffic-param, name: max-send, value: "200" }
    - define: { entity: traffic-param, name: max-receive, value: "200" }
    - define: { entity: traffic-param, name: max-simultaneous-calls, value: "50" }
    - define: { entity: traffic-param, name: select-timeout-ms, value: "50" }
    - define: { entity: traffic-param, name: log-stat-period, value: "1" }
    - define: { entity: traffic-param, name: log-stat-file, value: "$TMP/http-cli-stat.csv" }
    - define: { entity: traffic-param, name: files-no-timestamp, value: "true" }
EOF

"$SEAGULL" -bg -conf "$TMP/http-srv.yaml" -dico "$TMP/http-dico.yaml" \
  -scen "$TMP/http-srv-scen.yaml" \
  -log "$TMP/http-srv.log" -llevel ET -notimelog || { cat "$TMP/http-srv.log" >&2 || true; exit 1; }
HSRV_PID="$(read_pid "$TMP/http-srv.log")"
PIDS+=("$HSRV_PID")
sleep 0.3

"$SEAGULL" -bg -conf "$TMP/http-cli.yaml" -dico "$TMP/http-dico.yaml" \
  -scen "$TMP/http-cli-scen.yaml" \
  -log "$TMP/http-cli.log" -llevel ET -notimelog || { cat "$TMP/http-cli.log" >&2 || true; exit 1; }
HCLI_PID="$(read_pid "$TMP/http-cli.log")"
PIDS+=("$HCLI_PID")
wait_stop "$TMP/http-cli.log" "$HCLI_PID"

sleep 1.2
kill -INT "$HSRV_PID" 2>/dev/null || true
wait_stop "$TMP/http-srv.log" "$HSRV_PID" || true

check_csv "yaml HTTP/CDATA client" "$TMP/http-cli-stat.csv" 2 "$TMP/http-cli.log"
check_csv "yaml HTTP/CDATA server" "$TMP/http-srv-stat.csv" 2 "$TMP/http-srv.log"
echo "test_yaml: YAML HTTP (CDATA) run OK"

# ---------------------------------------------------------------------------
# 5. Negative tests: malformed / schema-invalid YAML rejected cleanly
# ---------------------------------------------------------------------------
cat >"$TMP/bad-syntax.yaml" <<EOF
scenario: [unclosed
EOF
cat >"$TMP/bad-multikey.yaml" <<EOF
scenario:
  - send: { channel: c1 }
    receive: { channel: c1 }
EOF
cat >"$TMP/bad-body.yaml" <<EOF
configuration:
  name: x
  body:
    define: { name: not-a-sequence }
EOF

for bad in "$TMP/bad-syntax.yaml" "$TMP/bad-multikey.yaml" "$TMP/bad-body.yaml"; do
  if "$SEAGULL" -conf "$bad" -dico "$TMP/base_cx.yaml" -scen "$TMP/branch.client.yaml" \
       -log "$TMP/bad.log" -llevel E -notimelog </dev/null >/dev/null 2>&1; then
    echo "test_yaml: expected failure on $bad" >&2
    exit 1
  fi
done
echo "test_yaml: negative schema/syntax checks OK"
echo "test_yaml: ALL PASSED"
