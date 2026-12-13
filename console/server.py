#!/usr/bin/env python3
"""Small local controller service; no third-party Python dependencies."""
import json,os,socket,sys,subprocess,re,urllib.request,urllib.error,urllib.parse
from pathlib import Path
from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer

ROOT=Path(__file__).resolve().parent
DATA=Path.home()/'.local/share/wiitunarr-controller';DATA.mkdir(parents=True,exist_ok=True)
CONFIG=DATA/'config.json'
settings={'bridge':'http://YOUR-PC:8099','tunarr':'http://YOUR-PC:8000'}
if CONFIG.exists():settings.update(json.loads(CONFIG.read_text()))
def fetch(url,payload=None):
 request=urllib.request.Request(url,data=payload,headers={'Content-Type':'application/json','User-Agent':'WiiTunarrController/1.0'})
 with urllib.request.urlopen(request,timeout=15) as response:return response.status,response.headers.get_content_type(),response.read(24*1024*1024)
class Handler(BaseHTTPRequestHandler):
 def reply(self,status,kind,data):
  if not isinstance(data,bytes):data=json.dumps(data).encode()
  self.send_response(status);self.send_header('Content-Type',kind);self.send_header('Content-Length',str(len(data)));self.send_header('Cache-Control','no-store');self.end_headers();self.wfile.write(data)
 def do_GET(self):self.handle_request()
 def do_POST(self):self.handle_request()
 def handle_request(self):
  path=urllib.parse.urlparse(self.path).path
  try:
   body=None
   if self.command=='POST':
    length=int(self.headers.get('Content-Length','0'))
    if length>22*1024*1024:raise ValueError('Upload is too large.')
    if self.headers.get_content_type()!='application/json':raise ValueError('Use JSON.')
    origin=self.headers.get('Origin')
    if origin and origin not in ('http://127.0.0.1:'+str(self.server.server_port),'http://localhost:'+str(self.server.server_port)):raise ValueError('Use the local controller window.')
    body=self.rfile.read(length)
   if path in ('/','/icon.png') and self.command=='GET':
    name='index.html' if path=='/' else 'icon.png';return self.reply(200,'text/html; charset=utf-8' if path=='/' else 'image/png',(ROOT/name).read_bytes())
   if path in ('/editor.js', '/scheduling.js', '/broadcast-monitor.js', '/console-fx.js', '/loom-variants.js', '/loom-extra.js', '/loom-rack.js', '/loom-organic.js', '/loom-transitions.js', '/loom-editor.js') and self.command=='GET':return self.reply(200,'application/javascript; charset=utf-8',(ROOT/path[1:]).read_bytes())
   if path.startswith('/fonts/') and self.command=='GET':
    folder=(ROOT/'fonts').resolve();file=(folder/path[len('/fonts/'):]).resolve()
    if not file.is_relative_to(folder) or not file.is_file():return self.reply(404,'application/json',{'error':'Font not found'})
    kind='application/json' if file.suffix=='.json' else 'font/ttf' if file.suffix=='.ttf' else 'text/plain; charset=utf-8'
    return self.reply(200,kind,file.read_bytes())
   if path=='/editor/project':
    file=DATA/'editor-project.json'
    if body:
     project=json.loads(body)
     if not isinstance(project,dict) or len(project.get('layers',[]))>30 or not 256<=project.get('width',896)<=2048 or not 192<=project.get('height',672)<=2048:raise ValueError('Invalid editor project.')
     tmp=file.with_suffix('.tmp');tmp.write_text(json.dumps(project));tmp.replace(file)
    return self.reply(200,'application/json',json.loads(file.read_text()) if file.exists() else None)
   if path=='/device/status' and self.command=='GET':
    batteries=[]
    for supply in Path('/sys/class/power_supply').glob('*'):
     try:
      if (supply/'type').read_text().strip()!='Battery':continue
      batteries.append({'percent':max(0,min(100,int((supply/'capacity').read_text().strip()))),'status':(supply/'status').read_text().strip()})
     except (OSError,ValueError):continue
    if not batteries and sys.platform=='darwin':
     try:
      state=subprocess.check_output(['/usr/bin/pmset','-g','batt'],text=True,timeout=3);match=re.search(r'(\d+)%;\s*([^;]+)',state)
      if match:batteries.append({'percent':int(match.group(1)),'status':'Charging' if 'charging'==match.group(2).strip() else 'Full' if 'charged'==match.group(2).strip() else 'Discharging'})
     except (OSError,subprocess.SubprocessError):pass
    return self.reply(200,'application/json',{'battery':batteries[0] if batteries else None})
   if path=='/settings':
    if body:
     new=json.loads(body)
     for key in ('bridge','tunarr'):
      u=urllib.parse.urlparse(new.get(key,''))
      if u.scheme not in ('http','https') or not u.hostname or u.username or u.query or u.fragment:raise ValueError('Enter a valid address.')
     settings.update({k:new[k].rstrip('/') for k in ('bridge','tunarr')});CONFIG.write_text(json.dumps(settings))
    return self.reply(200,'application/json',settings)
   if path.startswith('/marathon/'):
    suffix=path[len('/marathon'):]
    if suffix not in ('/status','/channels','/shows','/episodes','/jobs','/preview','/cancel'):raise ValueError('Unknown scheduling command.')
    target=settings['bridge']+'/api/marathon'+suffix
    if urllib.parse.urlparse(self.path).query:target+='?'+urllib.parse.urlparse(self.path).query
    status,kind,data=fetch(target,body);return self.reply(status,kind,data)
   if path.startswith('/api/announcement'):
    if path not in ('/api/announcement','/api/announcement/status','/api/announcement/image','/api/announcement/restore','/api/announcement/preview'):raise ValueError('Unknown command.')
    status,kind,data=fetch(settings['bridge']+path,body);return self.reply(status,kind,data)
   if path=='/watching' and self.command=='GET':
    _,_,raw=fetch(settings['tunarr']+'/api/channels');channels=json.loads(raw);rows=[]
    for c in channels:
     for session in c.get('sessions',[]):
      for connection in session.get('connections',[]):
       agent=str(connection.get('userAgent',''))
       if agent.startswith('WiiTunarrBridge/'):continue
       rows.append({'channel':str(c.get('number',''))+' '+c['name'],'type':session.get('type',''),'client':str(connection.get('ip',''))})
    wii_available=False
    try:
     _,_,raw=fetch(settings['bridge']+'/api/announcement/status');state=json.loads(raw);wii_available='viewers' in state
     names={c['id']:str(c.get('number',''))+' '+c['name'] for c in channels}
     rows+=[{'channel':names.get(v.get('channelId'),'Wii channel'),'type':'Wii','client':v['client']} for v in state.get('viewers',[])]
    except Exception:pass
    return self.reply(200,'application/json',{'viewers':rows,'channels':len(channels),'wiiAvailable':wii_available})
   if path=='/presets':
    file=DATA/'presets.json';presets=json.loads(file.read_text()) if file.exists() else {}
    if body:
     entry=json.loads(body);name=entry.get('name','').strip()[:60]
     if not name:raise ValueError('Give the preset a name.')
     if entry.get('delete'):presets.pop(name,None)
     else:presets[name]=entry['payload']
     text=json.dumps(presets)
     if len(presets)>25 or len(text)>100*1024*1024:raise ValueError('Preset storage is full.')
     tmp=file.with_suffix('.tmp');tmp.write_text(text);tmp.replace(file)
    return self.reply(200,'application/json',presets)
   self.reply(404,'application/json',{'error':'Not found'})
  except urllib.error.HTTPError as error:self.reply(error.code,'application/json',error.read())
  except Exception as error:self.reply(502,'application/json',{'error':str(error)})
 def log_message(self,*args):pass

if __name__=='__main__':ThreadingHTTPServer(('127.0.0.1',8766),Handler).serve_forever()
