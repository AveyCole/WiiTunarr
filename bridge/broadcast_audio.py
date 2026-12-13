"""Quiet, optional broadcast audio, independent of program sound."""
import array,base64,io,json,math,sys,time
import av

RATE=48000
current={'mode':'silent','volume':20,'loop':False,'started':0,'pcm':''}

def prepare(data):
    mode=data.get('mode','silent');volume=data.get('volume',20)
    if mode not in ('silent','tone','custom'):raise ValueError('Choose Silent, Quiet tone or Custom sound.')
    if isinstance(volume,bool) or not isinstance(volume,(int,float)) or not 0<=volume<=100:raise ValueError('Sound volume must be 0–100%.')
    samples=array.array('h')
    if mode=='tone':
        for i in range(5*RATE):
            fade=min(1,i/(RATE*.03),(5*RATE-i)/(RATE*.06))
            samples.append(int(8000*fade*(math.sin(2*math.pi*853*i/RATE)+math.sin(2*math.pi*960*i/RATE))/2))
    elif mode=='custom':
        encoded=data.get('data','')
        if not isinstance(encoded,str) or len(encoded)>12*1024*1024:raise ValueError('Choose a sound file smaller than 8 MB.')
        try:
            raw=base64.b64decode(encoded,validate=True)
            with av.open(io.BytesIO(raw)) as source:
                if source.format.name not in ('wav','mp3','flac','ogg','aac','mov,mp4,m4a,3gp,3g2,mj2','aiff'):raise ValueError('Use WAV, MP3, M4A, AAC, FLAC or OGG.')
                resampler=av.AudioResampler(format='s16',layout='mono',rate=RATE)
                for frame in source.decode(audio=0):
                    for out in resampler.resample(frame):
                        chunk=array.array('h');chunk.frombytes(bytes(out.planes[0])[:out.samples*2]);samples.extend(chunk)
                    if len(samples)>60*RATE:raise ValueError('Choose a sound no longer than 60 seconds.')
        except ValueError:raise
        except Exception as exc:raise ValueError('Cannot decode this sound file.') from exc
        if not samples:raise ValueError('This file has no audio.')
        peak=max(abs(x) for x in samples) or 1
        samples=array.array('h',(int(x*16000/peak) for x in samples))
    gain=volume/100
    samples=array.array('h',(int(x*gain) for x in samples))
    return {'mode':mode,'volume':volume,'loop':bool(data.get('loop',False)),'started':time.time(),'pcm':base64.b64encode(samples.tobytes()).decode()}

def set_current(options):
    global current
    current=options

class Player:
    def __init__(self):self.started=None;self.cursor=0;self.raw=b''
    def chunk(self,options,count=9600):
        if not options or options.get('mode')=='silent':return b'\0\0'*count
        if options['started']!=self.started:
            self.started=options['started'];self.raw=base64.b64decode(options['pcm']);self.cursor=max(0,int((time.time()-self.started)*RATE))
        total=len(self.raw)//2;result=bytearray()
        for _ in range(count):
            pos=self.cursor%total if total and options.get('loop') else self.cursor
            result.extend(self.raw[pos*2:pos*2+2] if pos<total else b'\0\0');self.cursor+=1
        return bytes(result)
