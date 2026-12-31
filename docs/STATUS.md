# Project Status

## Current Phase
- Baseline Sync 完了（既存実装を `docs/REQUIREMENTS.md` / `docs/STATUS.md` 管理体制へ移行）

## Implemented Architecture & Key Files
- Core (`src/core/`):
  - `Window` (`window.*`): Win32 ウィンドウ生成・イベント処理
  - `GfxContext` (`gfx_context.*`): D3D12 デバイス・キュー・スワップチェーン・フレーム同期
  - `ImGuiLayer` (`imgui_layer.*`): Dear ImGui 統合
  - `ShaderCompiler` (`shader_compiler.*`): DXC による HLSL コンパイル
  - `D3D12Diagnostics` (`d3d12_diagnostics.*`): InfoQueue / Live Object 検証
  - `ScreenCapture` (`screen_capture.*`): PNG バックバッファ保存・一様性解析
  - `FrameTimer` (`frame_timer.h`), `ISample` (`sample.h`)
- App (`src/app/`):
  - `App` (`app.*`): ライフサイクル・サンプル切替・オーバーレイ・VSync 制御
  - `BootMenu` (`boot_menu.*`): 検索・タグフィルタ付きサンプル選択 UI
  - `cli_options.*`: `-s/--sample`, `--list`, `-h/--help`, `--frames`, `--screenshot`, `--strict-d3d12`, `--warp`, `--no-ui`
  - `SampleRegistry` (`sample_registry.*`): サンプル登録・生成管理
- Optional Utils (`src/utils/`):
  - `OrbitFlyCamera` (`camera.*`): Orbit / Fly 操作・フラスタム抽出
  - `MeshLoader` (`mesh_loader.*`): Icosphere 生成・glTF/GLB/OBJ 読込・`assets/external/` 走査
  - `GpuPassProfiler` / `GpuAbBenchmark` (`gpu_profiler.*`): タイムスタンプ・パイプライン統計・A/B 比較
  - `GpuTimer` (`gpu_timer.*`), `BuildGridInstances` (`grid_instances.*`: N×N XZ 配置), `shaders/traditional_mesh.hlsl`
- Samples (`src/samples/`, `register_samples.cpp` で 5 件登録):
  - `clear_color`: スワップチェーンの動的クリア色変更（最小構成）
  - `hello_triangle`: DXC コンパイル HLSL（VS/PS）による RGB 三角形描画と ImGui 制御
  - `meshlet`: Amplification + Mesh Shader、meshoptimizer クラスタリング、GPU カリング、固定フラスタム可視化、Traditional 比較
  - `meshlet_lod`: Nanite 風 Cluster LOD DAG（meshoptimizer 階層・ディスクキャッシュ v2）、GPU Compute カット/カリング、`ExecuteIndirect` Mesh Shader 描画
  - `impostor`: GPU ベイク Impostor（Billboard / Cylindrical / Hemi-Oct / Full-Oct）、3 フレームブレンド、Depth Parallax、8-Strip シルエット最適化・Overdraw 比較
- Verification (`scripts/verify.ps1`, `tests/test_main.cpp`):
  - `verify.ps1` が CMake 構成 (`vs2026-x64`)・ビルド・CTest を一括実行
  - `gfxbox_tests` は `--suite unit`, `--suite shaders` (30 エントリポイント + 異常系), `--suite d3d12` (動的リビルド・リサイズ・Meshlet/LOD/Impostor 回帰・InfoQueue/LiveObject), `--verify-png` を提供

## Design Decisions & Deviations
- `REQUIREMENTS.md` を `docs/REQUIREMENTS.md` へ一本化し、Phase 1 完了済みマイルストーンを除去して進捗管理を `docs/STATUS.md` へ集約。
- `src/app/cli_options.cpp` に実装済みの `--no-ui` および `-h`（`--help` 短縮形）を `docs/REQUIREMENTS.md` へ追記して仕様と実コードを整合。
- Phase 1 基盤に加え、Phase 2 相当の 3 サンプル（`meshlet`, `meshlet_lod`, `impostor`）および任意ユーティリティ群（`src/utils/`）が実装済み。

## Measurements & Next TODO
- 検証メモ: 今回はドキュメント移行のみのため、ビルドおよび `scripts/verify.ps1` 実行は省略（実コード・ビルド定義の差分なし）。
- 既知の制約・前提: 外部 3D モデルは `assets/external/` へローカル配置（`.gitignore` 除外・非コミット）。未配置環境でもプロシージャルジオメトリ（Icosphere・プロシージャル樹木）へフォールバックし、CTest が外部アセット非依存で通過する前提（取得先は `assets/README.md` 参照）。
- Next TODO: 次フェーズ（新規サンプルまたは既存サンプル改修）の設計着手。
