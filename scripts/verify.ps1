param(
    [ValidateSet("Debug", "RelWithDebInfo", "Release")]
    [string]$Configuration = "Debug"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Resolve-CMakeTool {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ExeName
    )

    $cmd = Get-Command $ExeName -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }

    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $vsInstall = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.CMake.Project -property installationPath 2>$null
        if ($vsInstall) {
            $candidate = Join-Path $vsInstall "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\$ExeName"
            if (Test-Path $candidate) {
                return $candidate
            }
        }
    }

    $fallback = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\$ExeName"
    if (Test-Path $fallback) {
        return $fallback
    }

    throw "Could not locate '$ExeName'. Run from Developer PowerShell for VS 2026 or ensure CMake is in PATH."
}

$repoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $repoRoot
try {
    $cmake = Resolve-CMakeTool -ExeName "cmake.exe"
    $ctest = Resolve-CMakeTool -ExeName "ctest.exe"
    $presetName = $Configuration.ToLowerInvariant()

    Write-Host "==> Configuring CMake preset: vs2026-x64" -ForegroundColor Cyan
    & $cmake --preset vs2026-x64
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    Write-Host "==> Building preset: $presetName" -ForegroundColor Cyan
    & $cmake --build --preset $presetName
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    Write-Host "==> Running CTest suite ($Configuration)" -ForegroundColor Cyan
    & $ctest --test-dir "build/vs2026-x64" -C $Configuration --output-on-failure
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }

    Write-Host "==> All Gfxbox verification checks PASSED ($Configuration)." -ForegroundColor Green
}
finally {
    Pop-Location
}
