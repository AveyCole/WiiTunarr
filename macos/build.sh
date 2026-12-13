#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
python -m pip install -r macos/requirements.txt
python console/build_fonts.py
python - <<'PY'
from PIL import Image
Image.open('console/icon.png').resize((1024,1024)).save('macos/console.icns')
PY
python -m PyInstaller --noconfirm --windowed --name 'WiiTunarr Console' --icon macos/console.icns --osx-bundle-identifier org.wiitunarr.console --add-data 'console:console' --hidden-import server --paths console macos/console_mac.py
codesign --force --deep --sign - 'dist/WiiTunarr Console.app'
'dist/WiiTunarr Console.app/Contents/MacOS/WiiTunarr Console' --self-test
codesign --verify --deep --strict 'dist/WiiTunarr Console.app'
ditto -c -k --sequesterRsrc --keepParent 'dist/WiiTunarr Console.app' "dist/WiiTunarr-Console-macOS-$(uname -m).zip"
