# Project Status

## Current Phase
- `shadow_csm` Phase 1 完了（`exp/shadow_csm` ブランチ: CSM + Hard / PCF / PCSS + プロシージャル検証シーン + 外部モデル差し替え + GPU A/B 計測）

## Implemented Architecture & Key Files
- Core (`src/core/`):
  - `Window` (`window.*`), `GfxContext` (`gfx_context.*`), `ImGuiLayer` (`imgui_layer.*`), `ShaderCompiler` (`shader_compiler.*`), `D3D12Diagnostics` (`d3d12_diagnostics.*`), `ScreenCapture` (`screen_capture.*`), `FrameTimer` (`frame_timer.h`), `ISample` (`sample.h`)
- App (`src/app/`):
  - `App` (`app.*`), `BootMenu` (`boot_menu.*`), `cli_options.*`, `SampleRegistry` (`sample_registry.*`)
- Optional Utils (`src/utils/`):
  - `OrbitFlyCamera` (`camera.*`), `MeshLoader` (`mesh_loader.*`), `GpuPassProfiler` / `GpuAbBenchmark` (`gpu_profiler.*`), `GpuTimer` (`gpu_timer.*`), `BuildGridInstances` (`grid_instances.*`), `shaders/traditional_mesh.hlsl`
- Samples (`src/samples/`, `register_samples.cpp` で 6 件登録):
  - `clear_color`: スワップチェーンの動的クリア色変更
  - `hello_triangle`: DXC コンパイル HLSL（VS/PS）による RGB 三角形描画
  - `meshlet`: Amplification + Mesh Shader、meshoptimizer クラスタリング、GPU カリング、Traditional 比較
  - `meshlet_lod`: Nanite 風 Cluster LOD DAG（キャッシュ v2）、GPU Compute カット/カリング、`ExecuteIndirect` Mesh Shader 描画
  - `impostor`: GPU ベイク Impostor（Billboard / Cylindrical / Hemi-Oct / Full-Oct）、3 フレームブレンド、Depth Parallax、8-Strip 最適化・Overdraw 比較
  - `shadow_csm` (`src/samples/shadow_csm/`):
    - `shadow_csm_math.{h,cpp}`: PSSM Practical Split CSM、Texel Snapping、Pancaking 用ライト正射影、プロシージャル検証シーン（地面・接地柱・アーチ・階段/斜面・縦柵・浮遊キャスター）、ヒーロー正規化/接地
    - `shadow_csm_sample.{h,cpp}`: `Texture2DArray` (`R32_TYPELESS`, 4 slices, 512/1024/2048)、`Hard` / `PCF` (Poisson 16/32 + IGN) / `PCSS` (Blocker Search 8/16 + 可変半径 PCF)、独立バイアス制御、カスケード境界ブレンド、`ShadowVizMode` 5 種（2x2 Preview 含む）、外部モデル差し替え（`assets/external/` + Rescan + パス指定）、`GpuPassProfiler` (2 pass) & `GpuAbBenchmark` (`PCSS vs PCF`, `PCF vs Hard`)
    - `shadow_csm_common.hlsli` / `shadow_csm_depth.hlsl` / `shadow_csm_main.hlsl` / `shadow_csm_overlay.hlsl`: SM 6.0 (`vs_6_0` / `ps_6_0`) 標準ラスタ構成（WARP 互換）
- Verification (`scripts/verify.ps1`, `tests/test_main.cpp`):
  - `gfxbox_tests`: `--suite unit` (CSM 分割単調性・`lambda=0/1`・Texel Snapping 位相不変性・シーン検証追加), `--suite shaders` (35 エントリポイント + 異常系), `--suite d3d12` (`ShadowCsmSample` 手法/プレビュー/解像度/リサイズ回帰追加)

## Design Decisions & Deviations
- `src/core/`・`src/app/`・`src/utils/camera.h`・既存 5 サンプルは一切変更せず、Thin Core 原則と実験ディレクトリ完結を維持。
- `shadow_csm` Phase 1 は SM 6.0 標準ラスタ構成に絞り、EVSM4（モーメント配列・Compute 分離ブラー）は Phase 2 スコープとして分離。
- ヒーロー枠はデフォルトで `MeshLoader::GenerateIcosphere(4)` を正規化・接地配置（台座 `y=0.02`）。外部モデル未配置環境でも自動テストは非依存で通過。
- Pass 0 Shadow Depth Pass は `DepthClipEnable = FALSE` で pancaking クリップを防止し、静的サンプラは Comparison Linear Clamp (`LESS_EQUAL`) と Point Clamp を使用。

## Measurements & Next TODO
- Verification (2026-12-31, Debug / `vs2026-x64`):
  - `pwsh -File .\scripts\verify.ps1`: ビルド警告 0 / エラー 0、CTest `19/19 passed` (`100%`, 13.72 sec)
  - `gfxbox.exe --sample shadow_csm --frames 5 --strict-d3d12 --warp --no-ui`: 終了コード 0（D3D12 Error / Live Object なし）
  - スクリーンショット目視確認済み: `build/vs2026-x64/artifacts/test_shadow_csm.png`, `test_shadow_csm_preview.png`（4 カスケード深度・PCSS 接地硬化・縦柵・アーチ・浮遊キャスター正常描画）
- 既知の制約・前提: 外部 3D モデルは `assets/external/` へローカル配置（`.gitignore` 除外・非コミット）。
- Next TODO: `shadow_csm` Phase 2 — EVSM4（モーメント配列生成＋Compute 分離ブラー）の追加、`ShadowFilterMethod` および A/B 比較プリセットの拡張。
