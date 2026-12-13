"""Authenticated phone controls. Image payloads stay on this bridge."""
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
  self.lock=threading.RLock();self.events=queue.SimpleQueue();self.remote_active=False;self.mode='regular';self.scope_all=False;self.message='';self.closed=threading.Event()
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
 def apply(self,data):
  picture=self.render(data)
  sound=broadcast_audio.prepare(data.get("sound",{}))
  with self.lock:
   scope_all=data.get('scope','all')=='all'
   previous=broadcast_audio.current
   broadcast_audio.set_current(sound)
   try:relay.publish(picture if scope_all else None)
   except Exception:
    broadcast_audio.set_current(previous);raise
   self.scope_all=scope_all;self.mode=data.get('mode','bulletin');self.message=data.get('message','');bulletin.active=picture;self.remote_active=True
   self.events.put('active')
  return self.status()
 def clear(self,notify=True):
  with self.lock:
   bulletin.active=None;self.remote_active=False;self.mode='regular';self.message='';relay.publish(None)
   if notify:self.events.put('restore')
  return self.status()
 def status(self):
  with self.lock:return {'active':bool(bulletin.active),'mode':self.mode if self.remote_active else ('desktop' if bulletin.active else 'regular'),'scope':'all' if self.scope_all else 'bridge','message':self.message if self.remote_active else '', 'capabilities':{'broadcastSound':True,'viewingStatus':True}}
 def pulse(self):
  while not self.closed.wait(1.5):
   with self.lock:
    if self.remote_active:
     if not bulletin.active:self.remote_active=False
     elif self.scope_all:
      try:relay.publish(bulletin.active)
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
   elif path=='/api/announcement/image':handler._send_bytes(200 if bulletin.active else 204,'image/png',bulletin.active or b'');return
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
