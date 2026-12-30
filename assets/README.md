# Gfxbox Assets

Third-party 3D models and large assets are **not committed** to this repository for licensing and repository-size reasons.

## Local External Assets Directory

Place local `.glb`, `.gltf`, or `.obj` files under:

```text
assets/external/
```

(`assets/external/` is ignored by `.gitignore`.)

Any `.glb`, `.gltf`, or `.obj` files placed in `assets/external/` are automatically discovered by the `meshlet`, `meshlet_lod`, and `impostor` samples' **Model Source** dropdown (you can also click **Rescan** or enter an arbitrary file path in the UI).

If no external model is present, samples fall back to procedural geometry so interactive exploration and automated CTest runs always work out of the box.

## Recommended Test & Research Models

- **Stanford Bunny / Stanford Dragon / Happy Buddha** (`.obj` / converted `.glb`):
  - Stanford 3D Scanning Repository: https://graphics.stanford.edu/data/3Dscanrep/
  - McGuire Computer Graphics Archive: https://casual-effects.com/data/
- **DamagedHelmet / DragonAttenuation / Stanford Bunny (glTF)** (`.glb` / `.gltf`):
  - KhronosGroup glTF-Sample-Assets: https://github.com/KhronosGroup/glTF-Sample-Assets
- **Production CC0 Foliage / Trees** (`.gltf` + `.bin` + `textures/`, e.g. for `impostor`):
  - Poly Haven (CC0): https://polyhaven.com/models/nature
  - Local recommended paths (auto-discovered by `impostor` quick-load buttons when present):
    - `assets/external/trees/quiver_tree_01/quiver_tree_01_1k.gltf` (`Quiver Tree 01`, CC0, ~150K tris)
    - `assets/external/trees/quiver_tree_02/quiver_tree_02_1k.gltf` (`Quiver Tree 02`, CC0, ~154K tris)

Please check and respect each dataset's license terms before redistributing derived media.

Example local layout:

```text
assets/external/
├── bunny.obj
├── dragon.obj
├── DamagedHelmet.glb
└── trees/
    ├── quiver_tree_01/
    │   ├── quiver_tree_01_1k.gltf
    │   ├── quiver_tree_01.bin
    │   └── textures/
    └── quiver_tree_02/
        ├── quiver_tree_02_1k.gltf
        ├── quiver_tree_02.bin
        └── textures/
```
