$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
$download=Join-Path $PSScriptRoot 'FFmpeg-download'
New-Item -ItemType Directory -Path $download -Force | Out-Null
$url='https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip'
$checksum=(Invoke-WebRequest -Uri ($url+'.sha256') -UseBasicParsing).Content
if($checksum -is [byte[]]) { $checksum=[Text.Encoding]::UTF8.GetString($checksum) }
$match=[regex]::Match([string]$checksum,'[a-fA-F0-9]{64}')
if(-not $match.Success) { throw 'No valid SHA256 was returned by the FFmpeg distributor.' }
$zip=Join-Path $download 'ffmpeg.zip'
Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
if((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $match.Value) { throw 'FFmpeg checksum verification failed.' }
$expanded=Join-Path $download 'package'
Expand-Archive -LiteralPath $zip -DestinationPath $expanded -Force
$package=Get-ChildItem -LiteralPath $expanded -Directory | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'bin\ffmpeg.exe') } | Select-Object -First 1
if(-not $package) { throw 'The downloaded archive did not contain the expected FFmpeg package.' }
foreach($name in 'ffmpeg.exe','ffprobe.exe') { Copy-Item -LiteralPath (Join-Path $package.FullName ('bin\'+$name)) -Destination (Join-Path $PSScriptRoot $name) -Force }
Write-Host 'FFmpeg and FFprobe are ready beside the bridge.'
Write-Host 'The original archive, license, notices and build details remain in FFmpeg-download.'
