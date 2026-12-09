#!/usr/bin/env bash
# verify.sh — full local acceptance gate for the membrane contact solver:
#   1. build library / service / CLI / tests / tooling example
#   2. numerical + contact + ABI + trial unit suite (vs spectral reference)
#   3. tooling linkage example
#   4. 24 MiB peak-RSS check on the solver process
#   5. HTTP service contract smoke (start server, exercise API + trial)
#   6. fully static build (the form used by the scratch Docker image)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

echo "== [1/6] build =="
make all

echo "== [2/6] unit / accuracy / ABI / trial suite =="
./build/membrane-tests

echo "== [3/6] C++ tooling linkage example + C ABI/ctypes =="
./build/tooling-link-example | sed -n '1,12p'
make ctypes

echo "== [3b] bundled crushable-shim trial (CLI dataset gate) =="
./build/membrane-cli crush data/trial_crush_shims.json \
  | grep -q '"all_checks_passed":true'

echo "== [4/6] RSS budget (24 MiB) =="
scripts/check_rss.sh data/sample_request.json

echo "== [5/6] HTTP API smoke =="
scripts/api_smoke.sh

echo "== [6/6] fully static build =="
make static
./build/membrane-cli.static --version
echo '{"pressure_pa":1000,"posts":[{"id":"S","i":64,"j":64,"allowable_deflection_m":0.02}]}' \
  | ./build/membrane-cli.static solve - \
  | grep -o '"peak_rss_kb":[0-9.]*'

echo
echo "ALL VERIFICATION STAGES PASSED"
