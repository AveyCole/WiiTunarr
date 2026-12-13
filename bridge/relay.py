import base64
import os,sys,subprocess,time,threading,ctypes,re,json
import broadcast_audio
from pathlib import Path
import shutil
_runtime=Path(sys.executable).resolve().parent if getattr(sys,'frozen',False) else Path(__file__).resolve().parent
REAL=os.environ.get('WIITUNARR_FFMPEG') or (r'C:\Program Files\Jellyfin\Server\ffmpeg.exe' if Path(r'C:\Program Files\Jellyfin\Server\ffmpeg.exe').exists() else str(_runtime/'ffmpeg.exe') if (_runtime/'ffmpeg.exe').exists() else shutil.which('ffmpeg') or 'ffmpeg')
STATE=Path(os.environ['LOCALAPPDATA'])/'WiiTunarr'/'bulletin.png'

_publish_lock=threading.RLock()

def publish(data,animation=None):
    with _publish_lock:_publish(data,animation)

def _publish(data,animation=None):
    if data:STATE.parent.mkdir(exist_ok=True,parents=True)
    animation_path=STATE.with_suffix('.animation.json')
    if data and animation:
        # A heartbeat only renews the image lease; write the loop once per broadcast.
        marker=animation.get('start')
        if getattr(_publish,'animation_marker',None)!=marker or not animation_path.exists():
            tmp_animation=animation_path.with_suffix('.tmp')
            tmp_animation.write_text(json.dumps(animation));os.replace(tmp_animation,animation_path)
            _publish.animation_marker=marker
    else:animation_path.unlink(missing_ok=True)
    if data:
        STATE.parent.mkdir(exist_ok=True,parents=True)
        tmp=STATE.with_suffix('.tmp')
        tmp.write_bytes(data)
        os.replace(tmp,STATE)
        sound=STATE.with_suffix(".audio.json")
        payload=json.dumps(broadcast_audio.current)
        if not sound.exists() or sound.read_text()!=payload:
            temp=sound.with_suffix(".tmp");temp.write_text(payload);os.replace(temp,sound)
    else:
        STATE.unlink(missing_ok=True)
        STATE.with_suffix(".audio.json").unlink(missing_ok=True)

def current():
    try:
        if time.time()-STATE.stat().st_mtime<6:
            p=STATE.with_suffix('.animation.json')
            try:
                stamp=p.stat().st_mtime_ns
                if getattr(current,'stamp',None)!=stamp:
                    spec=json.loads(p.read_text());current.frames=[base64.b64decode(f) for f in spec['frames']];current.fps=spec['fps'];current.start=spec['start'];current.stamp=stamp
                return current.frames[int(max(0,time.time()-current.start)*current.fps)%len(current.frames)]
            except (OSError,ValueError,KeyError,IndexError):pass
            return STATE.read_bytes()
    except OSError:pass
    return None

_audio_stamp=None
_audio_options=None
def current_audio():
    global _audio_stamp,_audio_options
    try:
        p=STATE.with_suffix('.audio.json');stamp=p.stat().st_mtime_ns
        if stamp!=_audio_stamp:_audio_options=json.loads(p.read_text());_audio_stamp=stamp
        return _audio_options
    except (OSError,ValueError):return None


def no_upscale(args):
    a=args.copy()
    for opt in ['-filter_complex','-vf']:
        if opt not in a:continue
        i=a.index(opt)+1
        graph=a[i]
        # Clamp only numeric software video scaling. Keep subtitle processing
        # and all stream maps intact. Square pixels retain the source aspect.
        def clamp(m):
            w,h,flags=m.group(1),m.group(2),m.group(3) or ''
            return "scale=w='trunc(min(iw,"+w+")/2)*2':h='trunc(min(ih,"+h+")/2)*2'"+flags+":force_original_aspect_ratio=decrease:force_divisible_by=2"
        graph=re.sub(r"scale=(\d+):(\d+)(:flags=[a-zA-Z0-9_]+)?(?::force_original_aspect_ratio=decrease)?(?::force_divisible_by=2)?",clamp,graph)
        # Avoid expanding the canvas after clamping the decoded picture.
        graph=re.sub(r"pad=\d+:\d+:[^,;\[]+", "pad=iw:ih:0:0",graph)
        a[i]=graph
    return a

def modify(args):
    a=args.copy()
    if '-hls_segment_filename' not in a or 'libx264' not in a or '-filter_complex' not in a or 'pipe:0' in a or '-' in a:return
    if not a[-1].endswith('.m3u8') or a.count('-map')!=2:return
    maps=[i+1 for i,t in enumerate(a) if t=='-map']
    def label(s):return s if s.startswith('[') else '['+s+']'
    v,s=map(lambda i:label(a[i]),maps)
    n=a.count('-i')
    k=a.index('-filter_complex')
    if any(i>k for i,x in enumerate(a) if x=='-i'):return
    a[maps[0]],a[maps[1]]='[bv]','[ba]'
    a[k+1]+=(
      f';{v}split[base][ref];[{n}:v][ref]scale=w=rw:h=rh,format=yuva420p[card];'
      f'[base][card]overlay=eof_action=pass:repeatlast=0[bv];'
      f'{s}aresample=48000,aformat=sample_fmts=fltp:channel_layouts=stereo[pg];'
      f'[{n}:a]aformat=sample_fmts=fltp,pan=stereo|c0=c0|c1=c0[gain];[pg][gain]amultiply[muted];'
      f'[{n}:a:1]aformat=sample_fmts=fltp,pan=stereo|c0=c0|c1=c0[alert];[muted][alert]amix=inputs=2:normalize=0[ba]')
    if '-readrate_initial_burst' in a:a[a.index('-readrate_initial_burst')+1]='12'
    a[k:k]=['-thread_queue_size','2','-f','nut','-analyzeduration','1','-probesize','32','-i','pipe:0']
    return a

def run(args):
    # Ensure cancellation of a Tunarr process also stops its encoder.
    if os.name=='nt':
        k=ctypes.WinDLL('kernel32',use_last_error=True)
        k.CreateJobObjectW.restype=ctypes.c_void_p
        job=ctypes.c_void_p(k.CreateJobObjectW(None,None))
        limits=ctypes.create_string_buffer(144)
        ctypes.c_ulong.from_buffer(limits,16).value=0x2000
        if job and k.SetInformationJobObject(job,9,limits,144):
            k.AssignProcessToJobObject(job,ctypes.c_void_p(-1))
    args=no_upscale(args)
    altered=modify(args)
    if not altered:return subprocess.call([REAL]+args)
    import bulletin
    p=subprocess.Popen([REAL]+altered,stdin=subprocess.PIPE,bufsize=0)
    threading.Thread(target=bulletin.feed,args=(p,current),daemon=True).start()
    return p.wait()

if __name__=='__main__':sys.exit(run(sys.argv[1:]))
