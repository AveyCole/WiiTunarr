param([string]$OutputDirectory = (Join-Path $PSScriptRoot "build"))
$ErrorActionPreference = "Stop"

$devkitPro = if ($env:DEVKITPRO_WIN) { $env:DEVKITPRO_WIN } else { "C:\devkitPro" }
$gcc     = Join-Path $devkitPro "devkitPPC\bin\powerpc-eabi-gcc.exe"
$elf2dol = Join-Path $devkitPro "tools\bin\elf2dol.exe"
$incDir  = Join-Path $devkitPro "libogc\include"
$libDir  = Join-Path $devkitPro "libogc\lib\wii"

$rootDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcDir   = $rootDir
$buildDir = Join-Path $OutputDirectory "obj"
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

$flags = @(
    "-O3", "-Wall", "-Wextra", "-Wno-unused-parameter",
    "-DGEKKO", "-mrvl", "-mcpu=750", "-meabi", "-mhard-float",
    "-I$srcDir", "-I$incDir"
)

$objs = @()
foreach ($f in (Get-ChildItem $srcDir -Filter "*.c" | Sort-Object Name)) {
    $obj = Join-Path $buildDir ($f.BaseName + ".o")
    Write-Host "[CC] $($f.Name)"
    & $gcc @flags -c $f.FullName -o $obj
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $objs += $obj
}

$elfPath = Join-Path $OutputDirectory "boot.elf"
$dolPath = Join-Path $OutputDirectory "boot.dol"

Write-Host "[LD] boot.elf"
& $gcc -DGEKKO -mrvl -mcpu=750 -meabi -mhard-float @objs "-L$libDir" -lwiiuse -lbte -lfat -logc -lm -o $elfPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[DOL] boot.dol"
& $elf2dol $elfPath $dolPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$info = Get-Item $dolPath
Write-Host "Build succeeded: $($info.FullName) ($($info.Length) bytes)"
