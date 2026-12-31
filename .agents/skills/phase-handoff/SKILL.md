---
name: phase-handoff
description: フェーズ完了時に docs/STATUS.md を更新し、コミットして GitHub へ push する。次フェーズを Gemini で設計する前の同期に使う。
---

# Phase Handoff Procedure

1. `git status` と `git diff --stat` を確認し、不要な生成物や大容量ファイルが混入していないかチェックする。
2. `docs/STATUS.md` を40〜60行以内を目安に最新化する（Current Phase / Implemented Architecture & Key Files / Design Decisions & Deviations / Measurements & Next TODO）。
3. 変更をステージングし、フェーズ内容が分かる簡潔なメッセージでコミットする。
4. リモートブランチへ push し、push先ブランチと `docs/STATUS.md` の更新要点を3〜5行で報告する。

## XELauncher への完了通知（最終ステップ）
`docs/STATUS.md` の更新およびコミット＆push が完了したら、以下のコマンドを実行して XELauncher の確認待ちキューへ引き継ぎを登録する。

- `-Summary`: 完了したフェーズと結果の短い要約（例: `Phase 6 完了（ビルド警告0 / 59 passed）`）
- `-Question`: ユーザーに確認してほしい事項や次フェーズの判断事項（なければ省略可）
- `-Priority`: ブロッカー・要即時判断があるときのみ `urgent`、通常は `normal`
- `-TargetTool`: 次の作業対象（通常は `gemini`、コード確認が必要なら `antigravity` または `vscode`）
- `-ExternalId`: `<リポジトリ名>-<フェーズ名>-<git短縮ハッシュ>`（同一完了の重複登録防止）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "$env:LOCALAPPDATA\Programs\XELauncher\send-handoff.ps1" -Summary "<要約>" -Question "<次の確認事項>" -Priority "normal" -TargetTool "gemini" -ExternalId "<ユニークID>"
```

- スクリプトが存在しない環境やサンドボックス制限で実行できなかった場合は、警告だけ出力してハンドオフ自体は正常終了扱いにする。
