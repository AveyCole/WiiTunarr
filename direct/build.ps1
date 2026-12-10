$ErrorActionPreference = "Stop"

$devkitPro = if ($env:DEVKITPRO_WIN) { $env:DEVKITPRO_WIN } else { "C:\devkitPro" }
$gcc     = Join-Path $devkitPro "devkitPPC\bin\powerpc-eabi-gcc.exe"
$elf2dol = Join-Path $devkitPro "tools\bin\elf2dol.exe"
$incDir  = Join-Path $devkitPro "libogc\include"
$libDir  = Join-Path $devkitPro "libogc\lib\wii"

$rootDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcDir   = Join-Path $rootDir "source"
$mpegDir  = Join-Path $srcDir "libmpeg2"
$buildDir = Join-Path $rootDir "build"
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

$commonFlags = @(
    "-O3", "-DGEKKO", "-mrvl", "-mcpu=750", "-meabi", "-mhard-float",
    "-I$srcDir", "-I$mpegDir", "-I$incDir"
)

$appFlags = $commonFlags + @("-Wall", "-Wextra", "-Wno-unused-parameter")
$mpegFlags = $commonFlags + @("-Wno-unused-variable", "-Wno-unused-but-set-variable", "-Wno-implicit-fallthrough", "-Wno-maybe-uninitialized", "-Wno-shift-negative-value")

$objs = @()
foreach ($f in (Get-ChildItem $srcDir -Filter "*.c" | Sort-Object Name)) {
    $obj = Join-Path $buildDir ($f.BaseName + ".o")
    Write-Host "[CC] $($f.Name)"
    & $gcc @appFlags -c $f.FullName -o $obj
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $objs += $obj
}

foreach ($f in (Get-ChildItem $mpegDir -Filter "*.c" | Sort-Object Name)) {
    $obj = Join-Path $buildDir ("mpeg2_" + $f.BaseName + ".o")
    Write-Host "[CC] libmpeg2/$($f.Name)"
    & $gcc @mpegFlags -c $f.FullName -o $obj
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $objs += $obj
}

$elfPath = Join-Path $rootDir "boot.elf"
$dolPath = Join-Path $rootDir "boot.dol"

Write-Host "[LD] boot.elf"
& $gcc -DGEKKO -mrvl -mcpu=750 -meabi -mhard-float @objs "-L$libDir" -lwiiuse -lbte -lmad -laesnd -lfat -logc -lm -o $elfPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[DOL] boot.dol"
& $elf2dol $elfPath $dolPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$info = Get-Item $dolPath
Write-Host "Build succeeded: $($info.FullName) ($($info.Length) bytes)"
