import os, uuid, zmq
from collections import deque


import json, time, re, urllib.request, urllib.parse

def closing_minutes(item, now_ms):
    """Freeze additional zoom during the final three minutes of long content."""
    duration=item.get('duration',0)
    stop=item.get('stop',0)
    return duration>=300000 and 0<=stop-now_ms<=min(180000,duration//3)

def initial_native(item, elapsed):
    # Allow only initial framing on confirmed square-pixel 4:3 sources.
    if elapsed>12 or item.get("type")!="content":return False
    with open(os.path.join(os.path.dirname(__file__),"native43.json")) as f:
        return item.get("id") in json.load(f)

class CreditsGuard:
    def __init__(self,cmd):
        self.started=time.monotonic();self.url=None;self.checked=0.;self.block=True
        for arg in cmd:
            m=re.search(r'/stream/channels/([^/?]+)',arg)
            if m:
                u=urllib.parse.urlsplit(arg)
                self.url=urllib.parse.urlunsplit((u.scheme,u.netloc,'/api/channels/'+m.group(1)+'/now_playing','',''));break
    def confirmed_native(self):
        return initial_native(getattr(self,'item',{}),0)
    def blocks_zoom(self):
        if self.url is None:return False
        now=time.monotonic()
        if now-self.checked>=5:
            self.checked=now
            try:
                with urllib.request.urlopen(self.url,timeout=.4) as response:item=json.load(response)
                self.item=item
                self.block=closing_minutes(item,int(time.time()*1000)) and not initial_native(item,now-self.started)
            except Exception:
                self.item={}
                self.block=True  # Uncertain timing must not cause a new zoom.
        return self.block

def filters(w,h,aspect='fit'):
    # Legacy labels are preferences on the handheld. Every label gets safe 4:3.
    path='/tmp/wii-auto-'+uuid.uuid4().hex+'.sock'
    return ("scale=w='max(2,trunc(min(640,480*dar)/2)*2)':h='max(2,trunc(min(480,640/dar)/2)*2)',"
            "setsar=1,pad=640:480:(ow-iw)/2:(oh-ih)/2,format=yuv420p,"
            "bbox=min_val=26,metadata=mode=print:file='pipe\\:2':direct=1,"
            f"zmq=b='ipc\\://{path}',split=2[whole][center];"
            f"[whole]scale={w}:{h},setsar=1[wide4];"
            f"[center]crop=480:360:80:60,scale={w}:{h},setsar=1[native4];"
            "[wide4][native4]streamselect@tv=inputs=2:map=0,format=yuv420p")

class Detect:
    def __init__(self):
        self.count=0
        self.current=0
        self.wait=0
        self.inset=0
    def decide(self,box):
        x,y,r,b=box
        # 640x360 inside 640x480, then pillarboxed by Tunarr.
        # Require stable side edges and symmetric letterbox boundaries.
        if 77<=x<=85 and 554<=r<=562 and 98<=y<=111 and 367<=b<=380:
            self.inset+=1
        else:
            self.inset=0
        if self.wait:self.wait-=1
        # A single frame of real edge content cancels any inset crop.
        if x<77 or r>562 or y<57 or b>422:
            self.count=0
            if self.current:self.wait=30
            return 0
        # Insist on both sides AND the top and bottom matching the exact
        # pillarbox boundary. Titles and dark, uninformative scenes cannot vote.
        if x<=85 and r>=554 and y<=66 and b>=413:
            self.count+=1
        else:
            self.count=0
        return int(self.current or ((self.count>=8 or self.inset>=15) and not self.wait))

def monitor(cmd,stream,*,local_container=False):
    graph=cmd[cmd.index('-filter_complex' if '-filter_complex' in cmd else '-vf')+1]
    if 'streamselect@tv' not in graph:
        yield from stream
        return
    path=graph.split('://',1)[1].split("'",1)[0]
    guard=CreditsGuard(cmd)
    decision=Detect()
    info={}
    try:
        for line in stream:
            if line.startswith(b'frame:'):
                info.clear()
                continue
            if not line.startswith(b'lavfi.bbox.'):
                yield line
                continue
            if not re.fullmatch(rb'lavfi[.]bbox[.](?:[xy][12]|[wh])=[0-9]{1,5}',line.strip()):continue
            key,value=line.strip().split(b'=',1)
            info[key.split(b'.')[-1]]=int(value)
            if key!=b'lavfi.bbox.h' or not all(k in info for k in (b'x1',b'y1',b'x2',b'y2')):continue
            target=decision.decide(tuple(info[k] for k in (b'x1',b'y1',b'x2',b'y2')))
            if target==decision.current:continue
            if target and guard.url and guard.blocks_zoom():continue
            if target and decision.inset>=15 and not (local_container if not guard.url else guard.confirmed_native()):
                decision.inset=0
                continue
            try:
                with zmq.Context.instance().socket(zmq.REQ) as sock:
                    sock.linger=0
                    sock.rcvtimeo=350
                    sock.sndtimeo=150
                    sock.connect('ipc://'+path)
                    sock.send_string('streamselect@tv map '+str(target))
                    if sock.recv_string().startswith('0 '):
                        decision.current=target
                        print('[4:3] auto','pillarbox removed' if target else 'full frame',flush=True)
            except zmq.ZMQError as e:print('[4:3] auto retry',e,flush=True)
    finally:
        try:os.unlink(path)
        except OSError:pass
