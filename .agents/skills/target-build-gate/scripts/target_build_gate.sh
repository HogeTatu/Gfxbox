#!/usr/bin/env bash
set -euo pipefail

MODE="${1:-debug}"
MAX_ERR_LINES="${MAX_ERR_LINES:-35}"

# --- プロジェクトに合わせてここだけ変更 ---
# 例: CMake マルチコンフィグ（Visual Studio / Ninja Multi-Config）
DEBUG_CMD="${BUILD_DEBUG_CMD:-cmake --build build --config Debug --parallel}"
RELEASE_CMD="${BUILD_RELEASE_CMD:-cmake --build build --config Release --parallel}"
DEBUG_ARTIFACT="${BUILD_DEBUG_ARTIFACT:-build/Debug}"
RELEASE_ARTIFACT="${BUILD_RELEASE_ARTIFACT:-build/Release}"
# Cargo の場合: DEBUG_CMD="cargo build" / RELEASE_CMD="cargo build --release"
# MSBuild の場合: DEBUG_CMD="msbuild App.sln /p:Configuration=Debug /m /v:minimal"
# ------------------------------------------

case "$MODE" in
  debug)
    CMD="$DEBUG_CMD"
    ARTIFACT="$DEBUG_ARTIFACT"
    ;;
  release)
    CMD="$RELEASE_CMD"
    ARTIFACT="$RELEASE_ARTIFACT"
    ;;
  *)
    echo "Usage: target_build_gate.sh [debug|release]"
    exit 2
    ;;
esac

LOG="$(mktemp -t target_build_gate_${MODE}_XXXXXX.log)"
SECONDS=0

set +e
bash -c "$CMD" > "$LOG" 2>&1
STATUS=$?
set -e

if [ "$STATUS" -eq 0 ]; then
  # 警告件数だけ軽く集計（ログ本文は出さない）
  WARN_COUNT="$(grep -Eic '(^|[^a-z])warning( [A-Z0-9]+)?:' "$LOG" || true)"
  rm -f "$LOG"

  # Release成功時は現在のHEADハッシュを記録（後段のship等で二重ビルドを防止）
  if [ "$MODE" = "release" ] && git rev-parse --git-dir >/dev/null 2>&1; then
    GIT_DIR="$(git rev-parse --git-dir)"
    git rev-parse HEAD > "${GIT_DIR}/last_release_ok_rev" 2>/dev/null || true
  fi

  if [ "$MODE" = "debug" ]; then
    echo "OK [DEBUG] (${SECONDS}s, warnings=${WARN_COUNT}) -> 確認対象: ${ARTIFACT}"
    echo "STATUS: WAITING_USER_CONFIRMATION"
  else
    echo "OK [RELEASE] (${SECONDS}s, warnings=${WARN_COUNT}) -> 成果物: ${ARTIFACT}"
  fi
  exit 0
fi

echo "FAILED [${MODE^^}] (exit=${STATUS}, ${SECONDS}s)"
echo "Full log: ${LOG}"

# 並列ビルドでも原因を逃さないようエラー行を優先抽出（なければ末尾を返す）
ERR_OUT="$(grep -Ein '(error( [A-Z0-9]+)?[: ]|fatal error|LNK[0-9]{4}|FAILED:|undefined reference)' "$LOG" | awk -v max="$MAX_ERR_LINES" '
  NR <= max { print }
  END { if (NR > max) printf "... (%d more error lines omitted)\n", (NR - max) }
' || true)"

if [ -n "$ERR_OUT" ]; then
  echo "=== EXTRACTED ERRORS ==="
  echo "$ERR_OUT"
else
  echo "=== LAST ${MAX_ERR_LINES} LINES ==="
  tail -n "$MAX_ERR_LINES" "$LOG"
fi

exit "$STATUS"
