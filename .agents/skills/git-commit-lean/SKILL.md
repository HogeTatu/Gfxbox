---
name: git-commit-lean
description: ロックファイル等を除外した軽量DiffからConventional Commits形式でコミットを作成する。コミット作成を依頼された時のみ使用する。
---
# Git Commit Lean

1. まず以下のスクリプトを1回だけ実行し、変更概要を取得する。
   `bash .agents/skills/git-commit-lean/scripts/lean_diff.sh`
2. 出力された差分だけを基に、Conventional Commits 形式（`feat:`, `fix:`, `refactor:`, `chore:` 等）の簡潔なコミットメッセージを作成する。
3. ステージ済みの変更があればそのまま `git commit -m "..."` を実行する。未ステージのみの場合は、ユーザー意図に沿うファイルを `git add` してからコミットする。
4. 完了後はコミットハッシュ（短縮）とメッセージを1行で報告して終了する。
