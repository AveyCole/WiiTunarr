param([string]$Python = "python")
$ErrorActionPreference = "Stop"

$bridgeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$workDir   = Join-Path $bridgeDir "_pyinstaller_build"
$distDir   = $bridgeDir
$script    = Join-Path $bridgeDir "wiitunarr_bridge.py"

Write-Host "Building WiiTunarrBridge.exe via PyInstaller..."
& $Python -m PyInstaller --noconfirm --onefile --console --name WiiTunarrBridge `
    --icon (Join-Path $bridgeDir "wiitunarr.ico") `
    --distpath $distDir `
    --workpath $workDir `
    --specpath $workDir `
    $script

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$resolvedBuild = [IO.Path]::GetFullPath($workDir)
$expectedBuild = [IO.Path]::GetFullPath((Join-Path $bridgeDir "_pyinstaller_build"))
if ($resolvedBuild -ne $expectedBuild -or (Split-Path -Parent $resolvedBuild) -ne $bridgeDir) {
    throw "Refusing to clean an unexpected build directory: $resolvedBuild"
}
Remove-Item -LiteralPath $resolvedBuild -Recurse -Force -ErrorAction SilentlyContinue
$exe = Get-Item (Join-Path $distDir "WiiTunarrBridge.exe")
Write-Host "Built: $($exe.FullName) ($($exe.Length) bytes)"
