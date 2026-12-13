from pathlib import Path
from PyInstaller.utils.hooks import collect_all
import av
collected=collect_all('av')
shared_binaries=collected[1]+[(str(p),'av.libs') for p in (Path(av.__file__).resolve().parent.parent/'av.libs').glob('*.dll')]
shared_datas=collected[0]+[('wiitunarr.ico','.')]
common=dict(pathex=[],binaries=shared_binaries,datas=shared_datas,hiddenimports=collected[2]+['pystray._win32','six'],hookspath=[],runtime_hooks=[],excludes=[],noarchive=False)
a=Analysis(['wiitunarr_bridge.py'],**common)
b=Analysis(['relay.py'],**common)
bridge=EXE(PYZ(a.pure),a.scripts,[],exclude_binaries=True,name='WiiTunarrTray',console=False,icon='wiitunarr.ico')
relay=EXE(PYZ(b.pure),b.scripts,[],exclude_binaries=True,name='TunarrRelaySound',console=True,icon='wiitunarr.ico')
# Dependency metadata caches are unnecessary and can contain builder paths.
a.datas=[item for item in a.datas if '__pycache__' not in item[0] and '__pycache__' not in item[1]]
b.datas=[item for item in b.datas if '__pycache__' not in item[0] and '__pycache__' not in item[1]]
coll=COLLECT(bridge,relay,a.binaries,a.datas,b.binaries,b.datas,name='WiiTunarr')
