param(
    [string]$OutputPath = "artifacts/repo_context.txt",
    [int]$MaxFileSizeKB = 200
)

$ErrorActionPreference = "Stop"

$prevEap = $ErrorActionPreference
$ErrorActionPreference = "Continue"
$repoRoot = (git rev-parse --show-toplevel 2>$null)
$gitOk = ($LASTEXITCODE -eq 0)
$ErrorActionPreference = $prevEap

if (-not $gitOk -or -not $repoRoot) {
    throw "Run this script inside a Git repository (run 'git init' first if not initialized)."
}

Push-Location $repoRoot
try {
    $outFullPath = Join-Path $repoRoot $OutputPath
    $outDir = Split-Path -Parent $outFullPath
    if (-not (Test-Path -LiteralPath $outDir)) {
        New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    }

    $priorityFiles = @(
        "AGENTS.md",
        "docs/REQUIREMENTS.md",
        "docs/STATUS.md",
        "README.md"
    )

    $includeExts = @(
        ".md", ".txt", ".h", ".hpp", ".hh", ".c", ".cc", ".cpp", ".cxx", ".inl",
        ".hlsl", ".hlsli", ".glsl", ".wgsl",
        ".rs", ".ts", ".tsx", ".js", ".jsx", ".mjs", ".cjs", ".css", ".html", ".svelte", ".vue",
        ".py", ".cs", ".go", ".java", ".kt", ".swift",
        ".json", ".toml", ".yaml", ".yml", ".xml", ".ini", ".cfg", ".editorconfig",
        ".cmake", ".ps1", ".sh", ".bat", ".cmd"
    )
    $includeNames = @("CMakeLists.txt", "Makefile", "Dockerfile", ".gitignore")
    $excludeNames = @("package-lock.json", "pnpm-lock.yaml", "yarn.lock", "Cargo.lock")
    $excludePrefixes = @(".agents/", "artifacts/", "assets/external/")

    $rawFiles = @(git -c core.quotepath=false ls-files --cached --others --exclude-standard)
    $targetFiles = New-Object System.Collections.Generic.List[string]

    foreach ($rel in $rawFiles) {
        $norm = $rel -replace "\\", "/"
        if (-not (Test-Path -LiteralPath $norm -PathType Leaf)) { continue }

        $skipPrefix = $false
        foreach ($p in $excludePrefixes) {
            if ($norm.StartsWith($p, [System.StringComparison]::OrdinalIgnoreCase)) {
                $skipPrefix = $true
                break
            }
        }
        if ($skipPrefix) { continue }

        $fileName = [System.IO.Path]::GetFileName($norm)
        if ($excludeNames -contains $fileName) { continue }

        $ext = [System.IO.Path]::GetExtension($norm).ToLowerInvariant()
        if (($includeExts -contains $ext) -or ($includeNames -contains $fileName)) {
            $targetFiles.Add($norm)
        }
    }

    # Put key docs first, then sort the remaining files by path
    $ordered = New-Object System.Collections.Generic.List[string]
    foreach ($pf in $priorityFiles) {
        if ($targetFiles -contains $pf) { $ordered.Add($pf) }
    }
    foreach ($f in ($targetFiles | Sort-Object)) {
        if (-not ($ordered -contains $f)) { $ordered.Add($f) }
    }

    $sb = New-Object System.Text.StringBuilder
    $repoName = Split-Path -Leaf $repoRoot

    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $branch = (git rev-parse --abbrev-ref HEAD 2>$null)
    if ($LASTEXITCODE -ne 0 -or -not $branch) { $branch = "(unborn)" }
    $commit = (git rev-parse --short HEAD 2>$null)
    if ($LASTEXITCODE -ne 0 -or -not $commit) { $commit = "(no-commit)" }
    $ErrorActionPreference = $prevEap

    [void]$sb.AppendLine("# Repository Context Snapshot")
    [void]$sb.AppendLine("- Repository: $repoName")
    [void]$sb.AppendLine("- Branch / Commit: $branch / $commit")
    [void]$sb.AppendLine("- Generated: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')")
    [void]$sb.AppendLine("")
    [void]$sb.AppendLine("## File Index ($($ordered.Count) files)")
    foreach ($f in $ordered) {
        $sizeKB = [Math]::Round((Get-Item -LiteralPath $f).Length / 1KB, 1)
        [void]$sb.AppendLine("- $f (${sizeKB} KB)")
    }
    [void]$sb.AppendLine("")

    $maxBytes = $MaxFileSizeKB * 1024
    foreach ($f in $ordered) {
        $item = Get-Item -LiteralPath $f
        [void]$sb.AppendLine("===== FILE: $f =====")
        if ($item.Length -gt $maxBytes) {
            [void]$sb.AppendLine("[SKIPPED: file size $([Math]::Round($item.Length / 1KB, 1)) KB exceeds ${MaxFileSizeKB} KB limit]")
        } else {
            $content = [System.IO.File]::ReadAllText($item.FullName, [System.Text.Encoding]::UTF8)
            [void]$sb.AppendLine($content.TrimEnd())
        }
        [void]$sb.AppendLine("")
    }

    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($outFullPath, $sb.ToString(), $utf8NoBom)

    $finalSizeKB = [Math]::Round((Get-Item -LiteralPath $outFullPath).Length / 1KB, 1)
    Write-Output "Generated $OutputPath ($($ordered.Count) files, ${finalSizeKB} KB)"
}
finally {
    Pop-Location
}
