import sys,os,unittest,tempfile,threading,base64,io,json
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent.parent/'deps'))
import requests,bulletin,relay,wiitunarr_bridge as bridge
from PIL import Image
from types import SimpleNamespace

class MobileAPITests(unittest.TestCase):
 def setUp(self):
  self.temp=tempfile.TemporaryDirectory();self.saved=os.environ.get('LOCALAPPDATA');os.environ['LOCALAPPDATA']=self.temp.name;self.saved_state=relay.STATE;relay.STATE=Path(self.temp.name)/'relay.png';bulletin.active=None
  tunarr=SimpleNamespace(demo=True,base_url='http://127.0.0.1:8000',get_guide=lambda:{'mode':'demo','server_time':'test','tz_offset':0,'channels':[]});streams=SimpleNamespace(width=448,height=336)
  self.server=bridge.BridgeHTTPServer(('127.0.0.1',0),bridge.BridgeHandler,tunarr,streams);self.thread=threading.Thread(target=self.server.serve_forever,daemon=True);self.thread.start();self.url='http://127.0.0.1:'+str(self.server.server_port);self.headers={}
 def tearDown(self):
  self.server.shutdown();self.server.server_close();self.thread.join(2);relay.STATE=self.saved_state;bulletin.active=None
  if self.saved is None:os.environ.pop('LOCALAPPDATA',None)
  else:os.environ['LOCALAPPDATA']=self.saved
  self.temp.cleanup()
 def test_home_network_requires_no_pairing(self):
  self.assertEqual(requests.get(self.url+'/api/announcement/status').status_code,200)
  self.assertEqual(requests.post(self.url+'/api/announcement/preview',json={'message':'No code'}).status_code,200)
  self.assertIsNone(bulletin.active)
 def test_public_network_is_rejected(self):
  import mobile_api
  replies=[]
  handler=SimpleNamespace(server=self.server,client_address=('8.8.8.8',1234),_send_bytes=lambda *args:replies.append(args))
  mobile_api.handle(handler,'/api/announcement/status')
  self.assertEqual(replies[0][0],403)
 def test_preview_never_goes_on_air(self):
  r=requests.post(self.url+'/api/announcement/preview',headers=self.headers,json={'message':'Private preview'});self.assertEqual(r.status_code,200);self.assertEqual(Image.open(io.BytesIO(r.content)).size,bulletin.SIZE);self.assertIsNone(bulletin.active);self.assertFalse(relay.STATE.exists())
 def test_modes_and_restore(self):
  im=Image.new('RGB',(50,40),'green');buf=io.BytesIO();im.save(buf,'PNG');encoded=base64.b64encode(buf.getvalue()).decode()
  for mode in ['bulletin','image']:
   r=requests.post(self.url+'/api/announcement',headers=self.headers,json={'mode':mode,'message':'Private test','image':encoded,'scope':'all'});self.assertEqual(r.status_code,200);self.assertTrue(r.json()['active']);self.assertTrue(relay.STATE.exists());self.assertTrue(bulletin.active)
   requests.post(self.url+'/api/announcement/restore',headers=self.headers,json={}).raise_for_status();self.assertIsNone(bulletin.active);self.assertFalse(relay.STATE.exists())
 def test_bridge_only_does_not_publish_relay(self):
  requests.post(self.url+'/api/announcement',headers=self.headers,json={'message':'Wii only','scope':'bridge'}).raise_for_status();self.assertTrue(bulletin.active);self.assertFalse(relay.STATE.exists())
 def test_rejects_bad_images_options_and_oversize(self):
  for data in [{'mode':'image'}, {'message':'Test','image':'not-base64'}, {'message':'Test','scope':'invalid'}, {'message':'Test','mode':'other'}, {'message':'W'*2500}]:
   self.assertEqual(requests.post(self.url+'/api/announcement',headers=self.headers,json=data).status_code,400)
  self.assertIsNone(bulletin.active)
 def test_header_and_request_size_limits(self):
  bad={'Authorization':'Bearer '+chr(233)}
  self.assertEqual(requests.get(self.url+'/api/announcement/status',headers=bad).status_code,200)
  import http.client
  conn=http.client.HTTPConnection('127.0.0.1',self.server.server_port)
  conn.putrequest('POST','/api/announcement');conn.putheader('Content-Type','application/json');conn.putheader('Content-Length',str(23*1024*1024));conn.endheaders()
  try:self.assertEqual(conn.getresponse().status,413)
  finally:conn.close()
 def test_failed_publish_does_not_activate_broadcast(self):
  original=relay.publish
  def fail(data):raise OSError('Private test failure')
  relay.publish=fail
  try:
   r=requests.post(self.url+'/api/announcement',headers=self.headers,json={'message':'Test','scope':'all'});self.assertEqual(r.status_code,400);self.assertIsNone(bulletin.active)
  finally:relay.publish=original
 def test_sound_published_and_cleared_with_broadcast(self):
  import broadcast_audio
  before=broadcast_audio.current
  try:
   r=requests.post(self.url+'/api/announcement',json={'message':'Audio test','sound':{'mode':'tone','volume':20,'loop':False}})
   self.assertEqual(r.status_code,200)
   state=json.loads(relay.STATE.with_suffix('.audio.json').read_text())
   self.assertEqual(state['mode'],'tone');self.assertEqual(state['volume'],20);self.assertFalse(state['loop'])
   requests.post(self.url+'/api/announcement/restore',json={}).raise_for_status()
   self.assertFalse(relay.STATE.with_suffix('.audio.json').exists())
  finally:broadcast_audio.set_current(before)
 def test_pairing_survives_restart(self):
  token=self.server.announcements.token;from mobile_api import AnnouncementControl
  other=AnnouncementControl(self.server.announcements.path)
  try:self.assertEqual(token,other.token)
  finally:other.close();bulletin.remote_control=self.server.announcements

if __name__=='__main__':unittest.main(verbosity=2)
