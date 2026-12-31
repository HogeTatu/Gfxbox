# Project Status

## Current Phase
- `virtual_shadow_map` Phase 1 完了（`exp/virtual_shadow_map` ブランチ: 完全 GPU-Driven Clipmap VSM オンデマンド仮想ページング基盤、SM 6.0 標準ラスタ + Compute + `ExecuteIndirect` + `SV_ClipDistance[4]`）

## Implemented Architecture & Key Files
- Core (`src/core/`), App (`src/app/`), Optional Utils (`src/utils/`): 既存実装のまま無変更（Thin Core 原則厳守）。
- Samples (`src/samples/`, `register_samples.cpp` で 7 件登録):
  - `clear_color`, `hello_triangle`, `meshlet`, `meshlet_lod`, `impostor`, `shadow_csm`（既存 6 サンプルは未変更）
  - `virtual_shadow_map` (`src/samples/virtual_shadow_map/`):
    - `vsm_math.{h,cpp}`: `VsmClipmapLevel` / `ComputeVsmClipmaps`（ページ単位スナップ・2倍単調拡大）、`ComputeVsmPageLocalNdc` / `RemapVsmPageLocalToPoolNdc`、`VsmObjectGpu`（128B）、`BuildVsmValidationScene`（100m×100m・柱/アーチ/階段/細い縦柵/中遠景ブロック/動的浮遊キャスター・外部モデル差し替え対応ヒーロー枠）、`UpdateVsmDynamicObjectTransform`
    - `vsm_common.hlsli`: 仮想 `4096×4096`（`32×32` ページ × `128×128`）、最大 6 Clipmap レベル、ビットパック Page Table、`SelectVsmClipmapLevel`（距離/FoV/解像度ベース + 範囲外昇格）、可視化カラー関数
    - `vsm_prepass.hlsl` (`vs_6_0`): メインカメラ深度プリパス（`R32_TYPELESS` / DSV `D32_FLOAT` / SRV `R32_FLOAT`）
    - `vsm_page_manage.hlsl` (`cs_6_0`): `CSClearPageTable` / `CSMarkPages` / `CSAllocatePages` / `CSBuildShadowDraws`（オブジェクト×割当ページ AABB 交差判定、上限クランプ、Clear/Shadow 間接コマンド＆統計生成）
    - `vsm_shadow_raster.hlsl` (`vs_6_0`): `VSClearTile`（割当済み物理タイルのみ `z=1.0` クリア）、`VSShadow`（`gJobIndex` ルート定数 + `SV_ClipDistance0` 4 辺クリップ + Pancaking `DepthClipEnable=FALSE`）
    - `vsm_main.hlsl` (`vs_6_0` / `ps_6_0`): Forward ライティング＋Coarse レベルフォールバック付き VSM 評価、`Hard` / `PCF 3x3`（タイル内 0.5 texel クランプ）、`Shaded` / `ShadowFactorOnly` / `ClipmapLevel` / `VirtualPageGrid` 可視化
    - `vsm_overlay.hlsl` (`vs_6_0` / `ps_6_0`): `PhysicalPoolPreview`（物理プール深度・タイル境界・割当/空き・Overflow 枠表示）
    - `vsm_sample.{h,cpp}`: 6 パス GPU-Driven 実行、`GpuPassProfiler` 4 パス計測（Prepass / Mark & Alloc CS / Clear & Raster / Main Shading）、Stats Readback、物理プール動的切替（`512/1024/2048/4096`）、外部モデルブラウザ
- Verification (`scripts/verify.ps1`, `tests/test_main.cpp`):
  - `gfxbox_tests`: `--suite unit`（VSM Clipmap 2倍単調性・ページスナップ不変性・4隅 NDC リマップ・シーン/AABB 検証追加）、`--suite shaders`（SM 6.0 11 エントリポイント追加、計 48 エントリ + 異常系）、`--suite d3d12`（`VirtualShadowMapSample` ページング・Hard/PCF3x3・全 VizMode・512/1024/2048 プール切替・リサイズ・D3D12 Error 0 / Live Object 0）
  - `CMakeLists.txt`: `cli.list_virtual_shadow_map`、`smoke.virtual_shadow_map`（非単色 PNG 検証）追加

## Design Decisions & Deviations
- Phase 1 は毎フレームのオンデマンド割当・クリア・描画に絞り、永続ページキャッシュ（Toroidal Shift 再利用）や部分 Dirty 無効化は Phase 2 へ分離。
- 物理プール（`R32_TYPELESS`）は作成・リサイズ時に一度全クリアし、未割当タイルが `PhysicalPoolPreview` で不定値にならないよう保護。
- `ShadowFactorOnly` / `ClipmapLevel` / `VirtualPageGrid` で Overflow 時はマゼンタ表示および Coarse レベルへの自動フォールバックを実施。
- 目視確認で見つかった地面/球面のシャドウアクネ（モアレ）を解消するため、`vsm_main.hlsl` の深度バイアス係数を `texelWorld / orthoDepth` ベースに調整（`constantBias=0.003`, `slopeScaledBias=0.008`）し、`OnGui` に `ImGuiCond_FirstUseEver` で初期配置を追加。
- `vsm_sample.cpp` の未使用引数 `gfx` 警告（C4100）を解消しビルド警告 0 を達成。

## Measurements & Next TODO
- Verification (2026-12-31, Debug / `vs2026-x64`):
  - `pwsh -File .\scripts\verify.ps1`: ビルド警告 0 / エラー 0、CTest `21/21 passed` (`100%`, 14.30 sec)
  - `gfxbox.exe --sample virtual_shadow_map --frames 5 --strict-d3d12 --warp --no-ui`: 終了コード 0
  - スクリーンショット目視確認済み: `build/vs2026-x64/artifacts/test_virtual_shadow_map.png`（バイアス調整後、ヒーロー球・地面・柱・アーチ・階段・細い縦柵・遠景タワーともアクネ/Z-fighting なしで良好）
- 既知の制約・前提: 外部 3D モデルは `assets/external/` へローカル配置（`.gitignore` 除外・非コミット）。
- Next TODO (Phase 2):
  - 永続物理ページキャッシュ（Toroidal Wrapping によるカメラ移動時の既存ページ再利用）
  - 動的キャスターおよびライト変更時の部分 Dirty 無効化
  - `Cached vs Uncached` A/B ベンチマーク統合と `exp/virtual_shadow_map` ブランチのマージ検討
