from pathlib import Path
from PyInstaller.utils.hooks import collect_all
import av
datas=[('wiitunarr.ico','.')]
binaries=[(str(p),'av.libs') for p in (Path(av.__file__).resolve().parent.parent/'av.libs').glob('*.dll')]
collected=collect_all('av');datas+=collected[0];binaries+=collected[1]
a=Analysis(['relay.py'],pathex=[],binaries=binaries,datas=datas,hiddenimports=collected[2]+['pystray._win32','six'],hookspath=[],runtime_hooks=[],excludes=[],noarchive=False)
pyz=PYZ(a.pure)
exe=EXE(pyz,a.scripts,a.binaries,a.datas,[],name='TunarrRelaySound',console=True,icon='wiitunarr.ico')
