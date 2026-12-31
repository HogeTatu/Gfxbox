# Gfxbox

A lightweight DirectX 12 graphics research sandbox for prototyping rendering algorithms, custom render passes, and HLSL shaders without the overhead of a full game engine.

## Design Philosophy

- **Not a game engine**: No scene graph, generic material system, or heavy asset framework.
- **Thin Core (`src/core/`)**: Handles only Win32 window creation (`1920x1080` default), D3D12 device/queue/swapchain setup, frame synchronization, Dear ImGui integration, DXC HLSL compilation, diagnostics (`ID3D12InfoQueue` / Live Object checks), and PNG screenshot readback.
- **Full GPU freedom per experiment**: Each sample receives raw `ID3D12Device*`, `ID3D12GraphicsCommandList*`, and backbuffer handles/RTVs, and can freely build non-standard pipelines (e.g., Visibility Buffer, Compute-driven passes, custom descriptor heaps).

## Prerequisites

- Windows 11 (x64)
- Visual Studio 2026 (platform toolset `v145`, CMake integration)
- Windows 11 SDK (`10.0.26100.0` or newer, including `dxc.exe` / `dxcompiler.dll` / `dxil.dll`)
- C++20 compiler

## Build & Verification

### Automated One-Command Verification

Runs CMake configure (`vs2026-x64`), Debug build, shader validation, unit tests, CLI checks, D3D12 strict smoke tests (`--strict-d3d12`), and PNG output sanity checks:

```powershell
pwsh -File .\scripts\verify.ps1
```

(Or from Windows PowerShell 5.1: `powershell -ExecutionPolicy Bypass -File .\scripts\verify.ps1`.)

### Using CMake Presets Directly (Developer PowerShell for VS 2026 / IDE)

```powershell
cmake --preset vs2026-x64
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

You can also open the repository folder directly in Visual Studio 2026 (or open `build/vs2026-x64/Gfxbox.sln` / `.slnx`).

## Running `gfxbox.exe`

```powershell
# Launch interactive Boot Menu (1920x1080)
.\build\vs2026-x64\bin\Debug\gfxbox.exe

# List registered samples
.\build\vs2026-x64\bin\Debug\gfxbox.exe --list

# Show CLI help
.\build\vs2026-x64\bin\Debug\gfxbox.exe --help

# Launch a sample directly
.\build\vs2026-x64\bin\Debug\gfxbox.exe --sample clear_color
.\build\vs2026-x64\bin\Debug\gfxbox.exe -s hello_triangle

# Run 5 frames with strict D3D12 validation on WARP and save a screenshot
.\build\vs2026-x64\bin\Debug\gfxbox.exe --sample hello_triangle --frames 5 --strict-d3d12 --warp --screenshot .\artifacts\hello_triangle.png
```

### CLI Options

- `-s, --sample <id>`: Launch a sample directly, bypassing the boot menu.
- `--list`: Print all registered samples and exit.
- `-h, --help`: Print CLI usage and exit.
- `--frames <N>`: Render `N` frames and exit cleanly.
- `--screenshot <path>`: Capture the final frame backbuffer as a PNG image.
- `--strict-d3d12`: Enable D3D12 Debug Layer and exit with code `3` if any Error/Corruption, Device Removed, or Live Object leak occurs.
- `--warp`: Force the D3D12 WARP software adapter.
- `--no-ui`: Suppress ImGui overlay rendering.

## Adding New Samples

See [docs/ADDING_SAMPLE.md](docs/ADDING_SAMPLE.md).

## Documentation

- Requirements & design philosophy: [docs/REQUIREMENTS.md](docs/REQUIREMENTS.md)
- Current project status & baseline: [docs/STATUS.md](docs/STATUS.md)

## Note
This repository is a personal graphics research sandbox.
Breaking changes, refactoring, and experimental code are pushed without notice.
Issues and Pull Requests are generally not monitored or accepted.
