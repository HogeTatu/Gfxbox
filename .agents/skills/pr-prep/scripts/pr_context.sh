#!/usr/bin/env bash
set -euo pipefail

BASE_BRANCH="${1:-origin/main}"
MAX_LINES="${MAX_PR_DIFF_LINES:-250}"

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

BRANCH="$(git rev-parse --abbrev-ref HEAD)"
COMMIT_COUNT="$(git rev-list --count "${BASE_BRANCH}..HEAD" 2>/dev/null || echo 0)"

echo "=== META ==="
echo "Branch: ${BRANCH} -> ${BASE_BRANCH} (${COMMIT_COUNT} commits)"

echo "=== COMMITS ==="
git log --oneline "${BASE_BRANCH}..HEAD"

echo "=== STAT ==="
git diff --stat "${BASE_BRANCH}...HEAD" -- . "${EXCLUDES[@]}"

echo "=== DIFF (max ${MAX_LINES} lines) ==="
git diff --unified=1 "${BASE_BRANCH}...HEAD" -- . "${EXCLUDES[@]}" | awk -v max="$MAX_LINES" '
  NR <= max { print }
  END {
    if (NR > max) {
      printf "\n... (truncated: %d more lines omitted)\n", (NR - max)
    }
  }
'
