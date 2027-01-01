# Project Status

## Current Phase
- `virtual_shadow_map` Phase 2 完了（`exp/virtual_shadow_map` ブランチ: 完全 GPU-Driven 永続物理ページキャッシュ（Toroidal Addressing + LRU Eviction）、動的キャスター部分 Dirty 無効化、`0/1/4/8` 体切替、`CacheStatus` 可視化、`Cached vs Uncached` A/B ベンチマーク）

## Implemented Architecture & Key Files
- Core (`src/core/`), App (`src/app/`), Optional Utils (`src/utils/`), 既存 6 サンプル: 無変更（Thin Core 原則厳守）。
- `src/samples/virtual_shadow_map/`（全シェーダー SM 6.0）:
  - `vsm_math.{h,cpp}`: `kVsmMaxDynamicCasters = 8`, `VsmVizMode::CacheStatus`, `VsmPhysicalPageMetaGpu` (32B), `VsmObjectGpu` (160B, `prevAabbMin/Max` + `isActive`/`movedFlag`), `VsmWrapPageCoord`, `IsVsmPageInvalidatedByScroll`, `VsmDynamicCasterInfo`, `UpdateVsmDynamicCasters`（軌道・半径・高さ・角速度の異なる 8 体）
  - `vsm_common.hlsli`: `DIRTY` / `NEWLY_ALLOCATED` / `DIRTY_REDRAWN` / `OVERFLOW` ビットフラグ、`VsmPhysicalPageMetaGpu`、Toroidal 座標変換（`LightNdcToUv` の Y 反転に整合した `VsmLocalToWorldPage` / `VsmLocalToWrappedPage` / `VsmWrappedToLocalPage` / `IsVsmPageInvalidatedByScroll`）、`VsmSceneCB` (880B)
  - `vsm_page_manage.hlsl` (`cs_6_0`, 7 段レースフリー Compute パイプライン): `CSBeginFrameCache` / `CSInvalidateDynamicPages` / `CSMarkPages` / `CSProcessCacheHits` / `CSGatherAvailableSlots` / `CSAllocateNewPages` / `CSBuildShadowDraws`（`gPagesToRender` 0 件時は Clear / Shadow とも 0 Draw）
  - `vsm_main.hlsl`: Toroidal Page Table 参照、ワールド座標安定 `VirtualPageGrid` ハッシュ、`CacheStatus` 可視化（緑=Hit / 赤=Dirty / 黄=New / マゼンタ=Overflow）
  - `vsm_overlay.hlsl`: `PhysicalPoolPreview` を `gPhysicalMeta` 駆動化し、タイル上帯・枠色で Hit(緑) / Dirty(赤) / New(黄) / Idle(青) / Free(暗灰) を識別
  - `vsm_shadow_raster.hlsl`: 既存通り `gPagesToRender` を `SV_ClipDistance[4]` + Pancaking でラスタ化
  - `vsm_sample.{h,cpp}`: 10 UAV 永続キャッシュバッファ、Full Invalidate トリガー、16 uint Stats Readback、UI 拡張（`Enable Page Cache`, `Invalidate Cache`, `Dynamic Casters 0/1/4/8`, `Cache Status`, キャッシュ統計）、`GpuAbBenchmark` による `VSM Cached vs VSM Uncached` 同一カメラ A/B 比較（終了後自動復帰）
- `CMakeLists.txt` / `tests/test_main.cpp`:
  - `vsm_page_manage.hlsl` 全 7 エントリポイントを登録・同期検証
  - `--suite unit`: `VsmWrapPageCoord`（正負・32周期）、`IsVsmPageInvalidatedByScroll`、`UpdateVsmDynamicCasters`（`0/1/4/8`・静止時 `moved==0`）
  - `--suite d3d12`: 静的 100% ヒット & 0 Draw、Uncached 0% ヒット、`InvalidateCache`、動的 `1/4/8`、`CacheStatus` PNG、512 プール Overflow 経路を D3D12 Error 0 / Live Object 0 で検証

## Design Decisions & Deviations
- 単一物理プール上の永続キャッシュ＋部分 Dirty 再描画に絞り、Static/Dynamic 二層プール分離・SMRT はスコープ外。
- `CSBeginFrameCache` では各 `mapped` スロットが固有の `physSlot` を所有するため、スクロール押し出し解放とフラグ整理がレースフリーで完結。
- `CSAllocateNewPages` で Eviction 時は `lastUsedFrame < currentFrame` の未使用スロットのみを再利用し、旧オーナーの Page Table エントリをクリアしてから再割当。
- `VsmObjectGpu` の `aabbMax.w` (`isActive`) / `prevAabbMax.w` (`movedFlag`) を使い、非アクティブおよび一時停止中の不要な描画・Dirty 化を抑制。

## Measurements & Next TODO
- Verification (2027-01-01, Debug / `vs2026-x64`):
  - `pwsh -File .\scripts\verify.ps1`: ビルド警告 0 / エラー 0、CTest `21/21 passed` (`100%`, 17.48 sec)
  - `gfxbox.exe --sample virtual_shadow_map --frames 10 --strict-d3d12 --warp --no-ui`: 終了コード 0
  - `gfxbox_tests.exe --suite d3d12` 実測キャッシュ統計 (2048x2048 プール / 256p):
    - Static Cached (`Dynamic=0`): `req=193, hit=193 (100.0%), dirty=0, new=0, draws=0, poolUsed=193`
    - Static Uncached (`Dynamic=0`): `req=193, hit=0 (0.0%), new=193, draws=386`
    - Dynamic Cached: `1体 hit=187/193 (dirty=6, draws=34)` / `4体 hit=182/193 (dirty=11, draws=66)` / `8体 hit=171/192 (dirty=21, draws=99)`
    - Pool 512 (16p): `requested=189, poolUsed=16, evicted=0, overflow=173, draws=22`（クラッシュなし・Coarse フォールバック確認）
  - スクリーンショット目視確認済み: `artifacts/test_vsm_cache_status.png`, `artifacts/test_vsm_pool_preview.png`, `build/vs2026-x64/artifacts/test_virtual_shadow_map.png`
- 既知の制約: 外部 3D モデルは `assets/external/` へローカル配置（`.gitignore` 除外）。
- Next TODO (Phase 3 候補):
  - Static / Dynamic 2 レイヤー物理ページ分離（動的オブジェクト移動時の静的影再ラスタ回避）
  - SMRT ソフトシャドウ / Clipmap 境界ブレンド、および `exp/virtual_shadow_map` の `main` 統合判断
