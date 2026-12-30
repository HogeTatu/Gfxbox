#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -eq 0 ]; then
  echo "Usage: run_quiet.sh <command...>"
  exit 2
fi

TAIL_LINES="${TAIL_LINES:-40}"
LOG="$(mktemp -t lean_ops_XXXXXX.log)"
SECONDS=0

set +e
"$@" > "$LOG" 2>&1
STATUS=$?
set -e

if [ "$STATUS" -eq 0 ]; then
  rm -f "$LOG"
  echo "OK (${SECONDS}s): $*"
  exit 0
fi

echo "FAILED (exit=${STATUS}, ${SECONDS}s): $*"
echo "Full log: ${LOG}"
echo "=== LAST ${TAIL_LINES} LINES ==="
tail -n "$TAIL_LINES" "$LOG"
exit "$STATUS"
