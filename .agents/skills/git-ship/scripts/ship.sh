#!/usr/bin/env bash
set -euo pipefail

BASE_BRANCH="${1:-main}"
TEST_CMD="${SHIP_TEST_CMD:-}"

# 未コミット変更の確認
if [ -n "$(git status --porcelain)" ]; then
  echo "ERROR: 未コミットの変更があります。"
  git status -s
  exit 1
fi

# テストコマンドが指定されている場合のみ静音実行
if [ -n "$TEST_CMD" ]; then
  LOG="$(mktemp)"
  set +e
  bash -c "$TEST_CMD" > "$LOG" 2>&1
  STATUS=$?
  set -e
  if [ "$STATUS" -ne 0 ]; then
    echo "ERROR: テスト失敗 (exit=$STATUS / 末尾30行)"
    tail -n 30 "$LOG"
    rm -f "$LOG"
    exit "$STATUS"
  fi
  rm -f "$LOG"
fi

BRANCH="$(git rev-parse --abbrev-ref HEAD)"
if [ "$BRANCH" = "HEAD" ]; then
  echo "ERROR: detached HEAD 状態のためプッシュできません。"
  exit 1
fi

git fetch origin "$BASE_BRANCH" --quiet

if ! git merge "origin/$BASE_BRANCH" --no-edit --quiet; then
  echo "ERROR: マージコンフリクトが発生しました。対象ファイル:"
  git diff --name-only --diff-filter=U
  exit 1
fi

git push origin "$BRANCH" --quiet
echo "OK: origin/${BASE_BRANCH} をマージし、${BRANCH} をプッシュしました。"
