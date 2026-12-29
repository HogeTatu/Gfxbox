# Gfxbox Assets

Third-party 3D models and large assets are **not committed** to this repository for licensing and repository-size reasons.

## Local External Assets Directory

Place local `.glb`, `.gltf`, or `.obj` files under:

```text
assets/external/
```

(`assets/external/` is ignored by `.gitignore`.)

Any `.glb`, `.gltf`, or `.obj` files placed in `assets/external/` are automatically discovered by the `meshlet` sample's **Model Source** dropdown (you can also click **Rescan** or enter an arbitrary file path in the UI).

If no external model is present, the `meshlet` sample falls back to a procedural high-poly Icosphere so interactive exploration and automated CTest runs always work out of the box.

## Recommended Test & Research Models

- **Stanford Bunny / Stanford Dragon / Happy Buddha** (`.obj` / converted `.glb`):
  - Stanford 3D Scanning Repository: https://graphics.stanford.edu/data/3Dscanrep/
  - McGuire Computer Graphics Archive: https://casual-effects.com/data/
- **DamagedHelmet / DragonAttenuation / Stanford Bunny (glTF)** (`.glb` / `.gltf`):
  - KhronosGroup glTF-Sample-Assets: https://github.com/KhronosGroup/glTF-Sample-Assets

Please check and respect each dataset's license terms before redistributing derived media.

Example local layout:

```text
assets/external/
├── bunny.obj
├── dragon.obj
└── DamagedHelmet.glb
```
