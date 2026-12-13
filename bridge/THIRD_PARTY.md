# Third-party components

- PyAV17.1.0 (FFmpeg bindings): https://github.com/PyAV-Org/PyAV
- Pillow12.3.0: https://github.com/python-pillow/Pillow
- pystray0.19.5: https://github.com/moses-palmer/pystray
- six1.17.0: https://github.com/benjaminp/six
- PyInstaller6.22.3 bootloader/build tools: https://github.com/pyinstaller/pyinstaller

Their upstream licenses and source remain available from these projects.
The external FFmpeg encoder is not redistributed in this ZIP. Get-FFmpeg.ps1
retrieves the upstream Gyan package and verifies its published SHA256; its GPLv3
license, notices and source links are retained in the downloaded package.
The console fonts are unmodified Google Fonts files under their bundled OFL.txt
licenses, pinned by catalog.json to the source commit and per-file Git blob hash.
