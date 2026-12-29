# Adding a New Sample (Experiment)

Each rendering experiment in Gfxbox lives in its own directory under `src/samples/<sample_id>/` and implements `gfxbox::ISample`.

## 1. Create the Sample Files

Create `src/samples/<sample_id>/`:

```text
src/samples/my_experiment/
├── my_experiment_sample.h
├── my_experiment_sample.cpp
└── my_experiment.hlsl        # optional; keep sample-specific shaders here
```

### `ISample` Contract

Implement `gfxbox::ISample` (`src/core/sample.h`):

- `OnInit(GfxContext& gfx)`: Compile shaders via `ShaderCompiler`, create your own root signatures, PSOs, heaps, and GPU buffers using `gfx.Device()`. Use `gfx.ExecuteImmediate(...)` for one-off initial resource uploads.
- `OnShutdown(GfxContext& gfx)`: Release all D3D12 resources (`ComPtr::Reset()`). `App` calls `gfx.WaitForGpuIdle()` before calling `OnShutdown`, so resources are safe to destroy immediately.
- `OnResize(GfxContext& gfx, uint32_t width, uint32_t height)`: Recreate any resolution-dependent render targets or buffers.
- `OnUpdate(const FrameContext& frame)`: Advance simulation/animation state using `frame.deltaSeconds` / `frame.elapsedSeconds`.
- `OnRender(GfxContext& gfx, const FrameContext& frame)`:
  - **Backbuffer state contract**: `frame.backBuffer` enters `OnRender` in `D3D12_RESOURCE_STATE_RENDER_TARGET` and **must be left in `D3D12_RESOURCE_STATE_RENDER_TARGET`** before returning.
  - Beyond that contract, you have full control over command list state, descriptor heaps, render targets, depth buffers, compute passes, and root signatures.
- `OnGui(GfxContext& gfx)`: Optional ImGui controls for your experiment.

## 2. Register in CMake and C++

1. Add your `.h` / `.cpp` files to `gfxbox_core` in `CMakeLists.txt`.
2. If your sample uses HLSL shaders, register each shader entry point in `CMakeLists.txt` so builds validate them via `dxc.exe` and stage them next to the executable:

   ```cmake
   gfxbox_register_shader(
       SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/my_experiment/my_experiment.hlsl"
       DEST_REL "my_experiment/my_experiment.hlsl"
       ENTRY "VSMain"
       PROFILE "vs_6_0"
   )
   ```

   Also add the entry point to `RunShaderTests()` in `tests/test_main.cpp`.

3. Add a `MakeMyExperimentSample()` factory and register it with 1 line in `src/samples/register_samples.cpp`:

   ```cpp
   registry.Register(MakeMyExperimentSample());
   ```

4. Register an automated D3D12 strict smoke test + PNG sanity check in `CMakeLists.txt`:

   ```cmake
   gfxbox_add_sample_smoke_test(ID my_experiment EXPECT_NON_UNIFORM ON)
   ```

## 3. Verify Everything Passes

Run the full verification suite before committing:

```powershell
pwsh -File .\scripts\verify.ps1
```
