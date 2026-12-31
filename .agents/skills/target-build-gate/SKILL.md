---
name: target-build-gate
description: Debugビルド後の確認待ちと、確認完了後のReleaseビルドを最小ログで実行する。Debug/Releaseビルドや動作確認フェーズの切り替え時に使用する。
---
# Target Build Gate

ビルド設定ファイル（CMakeLists.txt等）を読み直さず、必ず専用スクリプトを1回だけ実行する。

## 1. Debugフェーズ（実装・修正後の確認）
- 実行コマンド: `bash .agents/skills/target-build-gate/scripts/target_build_gate.sh debug`
- **終了コード 0**: 出力された成果物パスと要約を1〜2行で伝え、**必ずここで停止してユーザーの確認を待つ**（勝手にReleaseビルドへ進まない）。
- **終了コード 0以外**: 抽出されたエラー箇所だけを対象に修正する。ログ全文の読み込みは禁止。

## 2. Releaseフェーズ（ユーザーの確認OK後）
- ユーザーから確認OK・Releaseビルドの指示があったら、以下を1回だけ実行する。
  `bash .agents/skills/target-build-gate/scripts/target_build_gate.sh release`
- **終了コード 0**: 出力された1行を報告して終了する（追加の検証コマンドは実行しない）。
- **終了コード 0以外**: Debugとの差分（最適化・NDEBUG・警告の厳格化など）に起因する抽出エラーのみを修正し、再度Debug確認が必要かユーザーへ簡潔に確認する。
