#!/usr/bin/env bash
set -euo pipefail

MAX_LINES="${MAX_DIFF_LINES:-200}"

EXCLUDES=(
  ':!package-lock.json'
  ':!pnpm-lock.yaml'
  ':!yarn.lock'
  ':!Cargo.lock'
  ':!poetry.lock'
  ':!uv.lock'
  ':!*.min.*'
  ':!*.map'
  ':!*.svg'
)

echo "=== STATUS ==="
git status -s

if ! git diff --cached --quiet; then
  MODE="--cached"
  echo "=== MODE: STAGED ==="
else
  MODE=""
  echo "=== MODE: UNSTAGED ==="
fi

echo "=== STAT ==="
git diff $MODE --stat -- . "${EXCLUDES[@]}"

echo "=== DIFF (max ${MAX_LINES} lines) ==="
git diff $MODE --unified=2 -- . "${EXCLUDES[@]}" | awk -v max="$MAX_LINES" '
  NR <= max { print }
  END {
    if (NR > max) {
      printf "\n... (truncated: %d more lines omitted)\n", (NR - max)
    }
  }
'
