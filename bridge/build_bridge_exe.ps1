$ErrorActionPreference = "Stop"

$bridgeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$workDir   = Join-Path $bridgeDir "_pyinstaller_build"
$distDir   = $bridgeDir
$script    = Join-Path $bridgeDir "wiitunarr_bridge.py"

Write-Host "Building WiiTunarrBridge.exe via PyInstaller..."
python -m PyInstaller --noconfirm --onefile --console --name WiiTunarrBridge `
    --distpath $distDir `
    --workpath $workDir `
    --specpath $workDir `
    $script

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Remove-Item -Recurse -Force $workDir -ErrorAction SilentlyContinue
$exe = Get-Item (Join-Path $distDir "WiiTunarrBridge.exe")
Write-Host "Built: $($exe.FullName) ($($exe.Length) bytes)"
