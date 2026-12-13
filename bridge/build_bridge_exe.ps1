$ErrorActionPreference='Stop'
Set-Location $PSScriptRoot
python -m pip install -r requirements-build.txt
python -m PyInstaller --noconfirm desktop.spec
exit $LASTEXITCODE
