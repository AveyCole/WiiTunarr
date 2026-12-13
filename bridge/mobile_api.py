"""Authenticated phone controls. Image payloads stay on this bridge."""
import time,math
import base64,hmac,io,json,os,secrets,threading,queue,ipaddress
from pathlib import Path
from PIL import Image,ImageOps
import bulletin,relay,broadcast_audio

class AnnouncementControl:
 def __init__(self,path=None):
  self.path=Path(path) if path else Path(os.environ['LOCALAPPDATA'])/'WiiTunarr/mobile-pairing.json'
  self.path.parent.mkdir(parents=True,exist_ok=True)
  if self.path.exists():self.token=json.loads(self.path.read_text())['token']
  else:
   self.token=secrets.token_hex(16);self.path.write_text(json.dumps({'token':self.token}))
  self.started_at=None;self.deadline=None;self.ends_at=None;self.duration=0;self.last_broadcast=None;self.animation=None;self.lock=threading.RLock();self.events=queue.SimpleQueue();self.remote_active=False;self.mode='regular';self.scope_all=False;self.message='';self.closed=threading.Event()
  bulletin.remote_control=self
  self.worker=threading.Thread(target=self.pulse,daemon=True);self.worker.start()
 def authorized(self,header):
  token=header[7:].strip() if header.startswith('Bearer ') else ''
  return hmac.compare_digest(token.encode('utf-8'),self.token.encode('utf-8'))
 def render(self,data):
  mode=data.get('mode','bulletin');scope=data.get('scope','all');fit=data.get('fit','Fit');message=data.get('message','')
  if mode not in ('bulletin','image') or scope not in ('all','bridge') or fit not in ('Fit','Fill'):raise ValueError('Invalid broadcast options.')
  if not isinstance(message,str) or len(message)>2000:raise ValueError('Message is too long.')
  picture=None;encoded=data.get('image')
  if encoded:
   if not isinstance(encoded,str) or len(encoded)>8*1024*1024:raise ValueError('Image is too large.')
   try:
    raw=base64.b64decode(encoded,validate=True)
    with Image.open(io.BytesIO(raw)) as source:
     if source.width*source.height>20000000:raise ValueError('Use an image smaller than 20 megapixels.')
     picture=ImageOps.exif_transpose(source).convert('RGBA').copy()
   except (OSError,base64.binascii.Error) as e:raise ValueError('Choose a valid image.') from e
  if mode=='image' and picture is None:raise ValueError('Choose an image.')
  im=bulletin.render_image(picture,fit) if mode=='image' else bulletin.render(message,picture)
  return bulletin.png(im)
 def render_animation(self,data):
  spec=data.get('animation')
  if not spec:return None
  if data.get('mode')!='image' or not isinstance(spec,dict):raise ValueError('Animation requires image-only mode.')
  frames=spec.get('frames');fps=spec.get('fps',10)
  if not isinstance(frames,list) or not 2<=len(frames)<=80 or not isinstance(fps,(int,float)) or not 1<=fps<=10:raise ValueError('Use 2–80 frames at 1–10 fps.')
  if sum(len(f) if isinstance(f,str) else 99999999 for f in frames)>18*1024*1024:raise ValueError('Animation is too large.')
  result=[]
  for frame in frames:
   if not isinstance(frame,str):raise ValueError('Invalid animation frame.')
   try:
    raw=base64.b64decode(frame,validate=True)
    with Image.open(io.BytesIO(raw)) as source:
     if source.width>896 or source.height>672:raise ValueError('Animation frames must be at most 896 by 672.')
    result.append(base64.b64encode(self.render({'mode':'image','image':frame,'fit':data.get('fit','Fit')})).decode())
   except (OSError,base64.binascii.Error) as e:raise ValueError('Invalid animation frame.') from e
  return {'frames':result,'fps':fps,'start':__import__('time').time()}
 def apply(self,data):
  duration=data.get('durationSeconds',0)
  if type(duration) not in (int,float) or not math.isfinite(duration) or duration!=int(duration) or not 0<=duration<=3600:raise ValueError('Choose a duration from 1 to 3600 seconds, or 0 for manual restore.')
  picture=self.render(data)
  animation=self.render_animation(data)
  sound=broadcast_audio.prepare(data.get("sound",{}))
  with self.lock:
   scope_all=data.get('scope','all')=='all'
   previous=broadcast_audio.current
   broadcast_audio.set_current(sound)
   try:relay.publish(picture if scope_all else None,animation if scope_all else None)
   except Exception:
    broadcast_audio.set_current(previous);raise
   self.animation=animation;bulletin.animation=animation;self.scope_all=scope_all;self.mode=data.get('mode','bulletin');self.message=data.get('message','');bulletin.active=picture;self.remote_active=True
   self.started_at=time.time();self.duration=int(duration);self.deadline=time.monotonic()+duration if duration else None;self.ends_at=self.started_at+duration if duration else None
   self.events.put('active')
  return self.status()
 def clear(self,notify=True,reason='manual'):
  with self.lock:
   if self.remote_active and self.started_at is not None:self.last_broadcast={'startedAt':self.started_at,'endedAt':time.time(),'durationSeconds':self.duration,'reason':reason}
   self.deadline=None;self.ends_at=None;self.started_at=None;self.duration=0
   bulletin.active=None;bulletin.animation=None;self.animation=None;self.remote_active=False;self.mode='regular';self.message='';relay.publish(None)
   if notify:self.events.put('restore')
  return self.status()
 def status(self):
  with self.lock:
   if self.remote_active and self.deadline is not None and time.monotonic()>=self.deadline:self.clear(reason='elapsed')
   return {'active':bool(bulletin.active),'mode':self.mode if self.remote_active else ('desktop' if bulletin.active else 'regular'),'scope':'all' if self.scope_all else 'bridge','message':self.message if self.remote_active else '', 'animation':bool(self.animation),'serverTime':time.time(),'durationSeconds':self.duration,'startedAt':self.started_at,'endsAt':self.ends_at,'remainingSeconds':max(0,self.deadline-time.monotonic()) if self.deadline is not None else None,'lastBroadcast':self.last_broadcast,'capabilities':{'timedBroadcast':True,'activeFrameMonitor':True,'animatedBroadcast':True,'broadcastSound':True,'viewingStatus':True}}
 def pulse(self):
  last_publish=0
  while not self.closed.wait(.05):
   with self.lock:
    if self.remote_active and self.deadline is not None and time.monotonic()>=self.deadline:self.clear(reason='elapsed')
    if self.remote_active:
     if not bulletin.active:self.remote_active=False
     elif self.scope_all and time.monotonic()-last_publish>=(.2 if self.animation else 1.5):
      last_publish=time.monotonic()
      try:relay.publish(bulletin.current_frame(),self.animation)
      except OSError:pass
 def close(self):
  self.closed.set();self.worker.join(2)
  if self.remote_active:self.clear(False)
  if bulletin.remote_control is self:bulletin.remote_control=None


def handle(handler,path):
 control=handler.server.announcements
 peer=ipaddress.ip_address(handler.client_address[0])
 if not (peer.is_private or peer.is_loopback or peer in ipaddress.ip_network('100.64.0.0/10')):
  handler._send_bytes(403,'application/json',b'{"error":"Connect through home Wi-Fi or Tailscale."}');return
 try:
  if handler.command=='GET':
   if path=='/api/announcement/status':
    result=control.status();result['viewers']=[]
    streams=getattr(handler.server,'streams',None)
    if hasattr(streams,'_lock'):
     with streams._lock:
      result['viewers']=[{'channelId':getattr(proc,'channel_id',''),'client':ip,'type':'Wii'} for ip,proc in streams._active_by_client.items() if proc.poll() is None]
   elif path=='/api/announcement/image':
    control.status()
    with control.lock:frame=bulletin.current_frame()
    handler._send_bytes(200 if frame else 204,'image/png',frame or b'');return
   else:handler._send_bytes(404,'application/json',b'{"error":"Not found"}');return
  else:
   handler.connection.settimeout(10);length=int(handler.headers.get('Content-Length','0'))
   if length<0 or length>22*1024*1024:handler._send_bytes(413,'application/json',b'{"error":"Image request is too large."}');return
   if handler.headers.get_content_type()!='application/json':raise ValueError('Use JSON.')
   data=json.loads(handler.rfile.read(length))
   if not isinstance(data,dict):raise ValueError('Use a JSON object.')
   if path=='/api/announcement/preview':handler._send_bytes(200,'image/png',control.render(data));return
   elif path=='/api/announcement':result=control.apply(data)
   elif path=='/api/announcement/restore':result=control.clear()
   else:handler._send_bytes(404,'application/json',b'{"error":"Not found"}');return
  handler._send_bytes(200,'application/json',json.dumps(result).encode())
 except (ValueError,OSError,Image.DecompressionBombError) as e:
  handler._send_bytes(400,'application/json',json.dumps({'error':str(e)}).encode())
