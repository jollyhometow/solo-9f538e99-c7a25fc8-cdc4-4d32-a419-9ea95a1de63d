#!/usr/bin/env bash
# check_rss.sh — verify the solver process peak RSS stays inside the 24 MiB
# reserved on the industrial PC.  The CLI reports getrusage(RUSAGE_SELF)
# ru_maxrss (KiB, Linux high-water mark) in solver_diagnostics.peak_rss_kb.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CLI="${CLI:-$ROOT/build/membrane-cli}"
REQUEST="${1:-$ROOT/data/sample_request.json}"
LIMIT_KIB=$((24 * 1024))

if [[ ! -x "$CLI" ]]; then
  echo "building $CLI ..." >&2
  make -C "$ROOT" cli >/dev/null
fi

OUT="$(mktemp)"
trap 'rm -f "$OUT"' EXIT
"$CLI" solve "$REQUEST" > "$OUT"

OK="$(grep -o '"ok":true' "$OUT" | head -1 || true)"
if [[ -z "$OK" ]]; then
  echo "FAIL: solver did not return ok:true" >&2
  cat "$OUT" >&2
  exit 1
fi

RSS_KB="$(grep -o '"peak_rss_kb":[0-9.]*' "$OUT" | head -1 | cut -d: -f2 | cut -d. -f1)"
MAXW="$(grep -o '"max_deflection_m":[0-9.eE+-]*' "$OUT" | head -1 | cut -d: -f2)"

echo "solver process peak RSS = ${RSS_KB} KiB  (limit ${LIMIT_KIB} KiB = 24 MiB)"
echo "max_deflection_m = $MAXW"

# Independent cross-check with /usr/bin/time if available (measures the same
# process high-water RSS via wait4).
if command -v /usr/bin/time >/dev/null 2>&1; then
  TIME_OUT="$(mktemp)"
  /usr/bin/time -v "$CLI" solve "$REQUEST" >/dev/null 2>"$TIME_OUT" || true
  TIME_RSS="$(grep -o 'Maximum resident set size (kbytes): [0-9]*' "$TIME_OUT" | awk '{print $NF}')"
  rm -f "$TIME_OUT"
  if [[ -n "${TIME_RSS:-}" ]]; then
    echo "/usr/bin/time cross-check RSS = ${TIME_RSS} KiB"
    if [[ "$TIME_RSS" -gt "$LIMIT_KIB" ]]; then
      echo "FAIL: /usr/bin/time RSS ${TIME_RSS} > ${LIMIT_KIB}" >&2
      exit 1
    fi
  fi
fi

if [[ -z "$RSS_KB" || "$RSS_KB" -gt "$LIMIT_KIB" ]]; then
  echo "FAIL: peak RSS ${RSS_KB:-unknown} KiB exceeds 24 MiB" >&2
  exit 1
fi
echo "PASS: RSS within 24 MiB"
