"""Reproduce a Tunarr-style HLS resolution change without touching live TV."""
import array,json,math,subprocess,threading,sys,shutil,tempfile,os
from pathlib import Path
from http.server import ThreadingHTTPServer,SimpleHTTPRequestHandler
import bulletin,wiitunarr_bridge as bridge

folder=Path(tempfile.mkdtemp(prefix='wiitunarr-audio-transition-'))
ff=os.environ.get('WIITUNARR_FFMPEG') or shutil.which('ffmpeg')
assert ff,'Install FFmpeg or set WIITUNARR_FFMPEG'
for name,size,offset in [('first','640x480',0),('second','1280x720',4)]:
 path=folder/(name+'.ts')
 subprocess.run([ff,'-nostdin','-v','error','-y','-f','lavfi','-i','color=blue:size='+size+':rate=24','-f','lavfi','-i','sine=frequency=440:sample_rate=48000','-t','4','-threads','1','-c:v','libx264','-preset','ultrafast','-g','24','-pix_fmt','yuv420p','-c:a','aac','-ac','2','-ar','48000','-output_ts_offset',str(offset),'-f','mpegts',str(path)],check=True,timeout=25)
(folder/'test.m3u8').write_text('#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:0\n#EXTINF:4,\nfirst.ts\n#EXT-X-DISCONTINUITY\n#EXTINF:4,\nsecond.ts\n#EXT-X-ENDLIST\n')
class Handler(SimpleHTTPRequestHandler):
 def __init__(self,*a,**kw):super().__init__(*a,directory=str(folder),**kw)
 def log_message(self,*a):pass
server=ThreadingHTTPServer(('127.0.0.1',0),Handler);threading.Thread(target=server.serve_forever,daemon=True).start()
manager=bridge.StreamManager(ff,448,336,'29.97','1400k','128k')
cmd=manager.build_ffmpeg_cmd('url',{'url':'http://127.0.0.1:'+str(server.server_port)+'/test.m3u8'})
if '--separate-audio' in sys.argv:
 index=cmd.index('-filter_complex');graph=cmd[index+1];video,audio=graph.split('[0:a]',1);video=video.rstrip(';');audio='[0:a]'+audio
 cmd[index:index+2]=['-filter_complex',video,'-filter_complex',audio]
if '--no-first-pts' in sys.argv:cmd=[item.replace(':first_pts=0','') for item in cmd]
name='separate' if '--separate-audio' in sys.argv else 'no-first-pts' if '--no-first-pts' in sys.argv else 'baseline'
out=folder/(name+'.mpg');cmd=cmd[:-1]+['-t','8','-y',str(out)]
process=subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,creationflags=subprocess.CREATE_NO_WINDOW)
threading.Thread(target=bulletin.feed,args=(process,),daemon=True).start()
try:
 code=process.wait(timeout=30);error=process.stderr.read();assert code==0,error.decode(errors='replace')
finally:
 if process.poll() is None:process.kill();process.wait()
 server.shutdown();server.server_close()
(folder/(name+'-errors.log')).write_bytes(error)
raw=subprocess.check_output([ff,'-v','error','-i',str(out),'-ar','8000','-ac','1','-f','s16le','-']);audio=array.array('h',raw)
levels=[]
for second in range(len(audio)//8000):
 samples=audio[second*8000:(second+1)*8000];rms=math.sqrt(sum(x*x for x in samples)/len(samples));levels.append(round(20*math.log10(max(1,rms)/32768),1))
print(json.dumps({'variant':name,'audioDbPerSecond':levels,'passes':len(levels)>=7 and all(x>-55 for x in levels[1:7])}))
(folder/(name+'-result.json')).write_text(json.dumps({'variant':name,'levels':levels}))

if not all(x>-55 for x in levels[1:7]):raise AssertionError("Audio disappeared across resolution transition")
