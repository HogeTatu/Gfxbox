# Project Status

## Current Phase
- `shadow_csm` Phase 2 完了（`exp/shadow_csm` ブランチ: EVSM4 モーメント変換＋`cs_6_0` 分離ガウスブラー + FP32/FP16 切替 + 3 パス GPU プロファイラ & A/B 比較拡張 + 遠距離地面 Z-fighting 修正）

## Implemented Architecture & Key Files
- Core (`src/core/`):
  - `Window` (`window.*`), `GfxContext` (`gfx_context.*`), `ImGuiLayer` (`imgui_layer.*`), `ShaderCompiler` (`shader_compiler.*`), `D3D12Diagnostics` (`d3d12_diagnostics.*`), `ScreenCapture` (`screen_capture.*`), `FrameTimer` (`frame_timer.h`), `ISample` (`sample.h`)
- App (`src/app/`):
  - `App` (`app.*`), `BootMenu` (`boot_menu.*`), `cli_options.*`, `SampleRegistry` (`sample_registry.*`)
- Optional Utils (`src/utils/`):
  - `OrbitFlyCamera` (`camera.*`), `MeshLoader` (`mesh_loader.*`), `GpuPassProfiler` / `GpuAbBenchmark` (`gpu_profiler.*`), `GpuTimer` (`gpu_timer.*`), `BuildGridInstances` (`grid_instances.*`), `shaders/traditional_mesh.hlsl`
- Samples (`src/samples/`, `register_samples.cpp` で 6 件登録):
  - `clear_color`, `hello_triangle`, `meshlet`, `meshlet_lod`, `impostor`（既存 5 サンプルは未変更）
  - `shadow_csm` (`src/samples/shadow_csm/`):
    - `shadow_csm_math.{h,cpp}`: PSSM CSM、Texel Snapping、Pancaking、検証シーン生成、ヒーロー正規化/接地 + EVSM4 (`ShadowFilterMethod::Evsm4`, `EvsmFormat`, `ShadowPreviewChannel`, `EvsmExponents`, `ClampEvsmExponents`, `ComputeEvsm4Moments`, `EvaluateEvsm4Shadow`)
    - `shadow_csm_evsm.hlsl` (`cs_6_0`): `CSConvertAndBlurH` / `CSBlurV`（`[numthreads(8,8,1)]`, `blurRadius` 0..8 スライス内クランプ、分離 1D ガウスブラー）
    - `shadow_csm_common.hlsli` / `shadow_csm_depth.hlsl` / `shadow_csm_main.hlsl` / `shadow_csm_overlay.hlsl`: SM 6.0 標準構成。`main` に EVSM4 1-tap Linear Clamp + Chebyshev + Light Bleed Reduction、`overlay` に `Depth` / `EVSM Positive Moment` / `EVSM Variance` プレビュー切替
    - `shadow_csm_sample.{h,cpp}`: Ping-Pong `Texture2DArray` (`evsmTempMoments_` / `evsmMoments_`, ArraySize=4, 512/1024/2048, FP32/FP16 動的切替 + VRAM 表示)、`srvHeap_` 5 スロット管理、`GpuPassProfiler` 3 パス分離（Pass 0 `Shadow Depth` / Pass 1 `EVSM Prefilter` / Pass 2 `Main Shading`）、`GpuAbBenchmark` 5 プリセット（`PCSS vs PCF`, `PCF vs Hard`, `EVSM4 vs PCSS`, `EVSM4 vs PCF`, `EVSM4 FP32 vs FP16`）
- Verification (`scripts/verify.ps1`, `tests/test_main.cpp`):
  - `gfxbox_tests`: `--suite unit` (EVSM4 指数クランプ・モーメント有限性/$m_2=m_1^2$・Chebyshev 境界・LBR 単調性追加), `--suite shaders` (37 エントリポイント + 異常系), `--suite d3d12` (`ShadowCsmSample` EVSM4 FP32/FP16・Blur 0/4・3 パス計測・Preview 3 チャンネル・解像度切替追加)

## Design Decisions & Deviations
- `src/core/`・`src/app/`・`src/utils/`・既存 5 サンプルは一切変更せず、Thin Core 原則と実験ディレクトリ完結を維持。
- `EvsmFormat::Float16` 時はオーバーフロー防止のため有効指数を最大 `5.54`、`Float32` 時は `42.0` へ自動クランプ（UI にも警告表示）。
- EVSM Prefilter Pass は `filterMethod_ == Evsm4` または（`ShadowMapPreview` かつ `previewChannel_ != Depth`）の時のみ実行し、Hard/PCF/PCSS 通常描画時は余分な GPU コストをかけない（`lastFrameEvsmRan_` で 0.0 ms 扱い）。
- `shadowMapArray_` は EVSM Compute SRV と共有するため `PIXEL_SHADER_RESOURCE | NON_PIXEL_SHADER_RESOURCE` へ遷移。Mipmap/異方性フィルタ最適化はスコープ外。
- 遠距離での地面クワッド（`y=0.0f`）とベーススラブ上面（`y=-0.002f`）間の Z-fighting を解消するため、`GenerateShadowTestScene()` の地面を単一の閉じた直方体（`[-24,24] x [-0.5,0.0]`、上面 `y=0.0f` のみ `materialFlags=1u`）へ統合（`6fc1db6`）。

## Measurements & Next TODO
- Verification (2026-12-31, Debug / `vs2026-x64`):
  - `pwsh -File .\scripts\verify.ps1`: ビルド警告 0 / エラー 0、CTest `19/19 passed` (`100%`, 10.47 sec)
  - `gfxbox.exe --sample shadow_csm --frames 5 --strict-d3d12 --warp --no-ui`: 終了コード 0（D3D12 Error / Live Object なし）
  - スクリーンショット目視確認済み: `build/vs2026-x64/artifacts/test_shadow_csm_evsm_fp32.png`, `test_shadow_csm_evsm_fp16.png`, `test_shadow_csm_preview_evsm_pos.png`, `test_shadow_csm_preview_evsm_var.png`（FP16 分散プレビューでは仮数精度に由来する微細な水平バンドが確認でき、FP32/FP16 トレードオフを可視化）
- 既知の制約・前提: 外部 3D モデルは `assets/external/` へローカル配置（`.gitignore` 除外・非コミット）。
- Next TODO: `exp/shadow_csm` ブランチのマージ検討、または次実験（EVSM mipmap/SAT 最適化、もしくは別レンダリング技法の検証）の設計。
