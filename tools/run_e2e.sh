#!/bin/sh
# End-to-end run: MQTT broker + backend + simulated hardware + tracker firmware.
#   tools/run_e2e.sh [output dir] [time scale]
# One run covers about 63 minutes of tracker time; with scale 30 that is about
# two minutes of real time. Results: <out>/sim_log.jsonl, reports.jsonl,
# tracker.log, then tools/check_run.py checks them.
set -e
OUT=${1:-e2e_out}
SCALE=${2:-30}
BUILD=${BUILD:-build}
PORT=${MQTT_PORT:-18830}
mkdir -p "$OUT"
rm -f "$OUT"/*.jsonl "$OUT"/*.log "$OUT"/ports.json

mosquitto -p "$PORT" > "$OUT/mosquitto.log" 2>&1 &
BROKER=$!
trap 'kill $BROKER $SERVER $SIM $TRK 2>/dev/null || true' EXIT
sleep 0.5

python3 host/server.py --port "$PORT" --out "$OUT/reports.jsonl" > "$OUT/server.log" 2>&1 &
SERVER=$!
python3 sim/modem_sim.py --scale "$SCALE" --port "$PORT" --ports "$OUT/ports.json" --log "$OUT/sim_log.jsonl" &
SIM=$!
while [ ! -s "$OUT/ports.json" ]; do sleep 0.1; done

P=$(python3 -c "import json,sys; p=json.load(open(sys.argv[1])); print(p['modem'], p['gnss'], p['ctrl'])" "$OUT/ports.json")
# shellcheck disable=SC2086
"$BUILD/tracker_posix" $P "$SCALE" localhost "$PORT" > "$OUT/tracker.log" 2>&1 &
TRK=$!

wait $SIM
kill -TERM $TRK 2>/dev/null || true
wait $TRK || true
sleep 0.5
kill -TERM $SERVER 2>/dev/null || true
wait $SERVER || true
tail -n 1 "$OUT/tracker.log"
python3 tools/check_run.py "$OUT" --json "$OUT/results.json"
