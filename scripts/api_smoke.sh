#!/usr/bin/env bash
# api_smoke.sh — build (if needed), start the contact service on ephemeral
# ports, run the stdlib Python contract smoke, then stop the service.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SVC="$ROOT/build/membrane-service"
PORT_A="${SMOKE_PORT_A:-18080}"
PORT_B="${SMOKE_PORT_B:-18000}"
BASE="http://127.0.0.1:${PORT_A}"

if [[ ! -x "$SVC" ]]; then
  make -C "$ROOT" service >/dev/null
fi

# Pick ports that are free-ish; the service tolerates one bind failure.
MEMBRANE_DATA_DIR="$ROOT/data" "$SVC" --ports "${PORT_A},${PORT_B}" \
    >"$ROOT/build/api_smoke.log" 2>&1 &
SVC_PID=$!
cleanup() {
  kill "$SVC_PID" 2>/dev/null || true
  wait "$SVC_PID" 2>/dev/null || true
}
trap cleanup EXIT

# Wait for /healthz (up to ~20 s).
for i in $(seq 1 100); do
  if curl -fsS "$BASE/healthz" >/dev/null 2>&1; then break; fi
  if ! kill -0 "$SVC_PID" 2>/dev/null; then
    echo "service exited early; log:" >&2
    cat "$ROOT/build/api_smoke.log" >&2
    exit 1
  fi
  sleep 0.2
done

python3 -I "$ROOT/tests/api_smoke.py" "$BASE"
RC=$?
if [[ $RC -ne 0 ]]; then
  echo "--- service log ---" >&2
  cat "$ROOT/build/api_smoke.log" >&2
fi
exit $RC
