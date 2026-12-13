import importlib.util,json,tempfile,threading,unittest,urllib.request,urllib.error
from pathlib import Path

spec=importlib.util.spec_from_file_location('console',Path(__file__).with_name('server.py'));console=importlib.util.module_from_spec(spec);spec.loader.exec_module(console)
class ConsoleTests(unittest.TestCase):
 def setUp(self):
  self.temp=tempfile.TemporaryDirectory();console.DATA=Path(self.temp.name);console.CONFIG=console.DATA/'config.json';self.original=console.fetch;self.requests=[]
  def fetch(url,payload=None):
   self.requests.append((url,payload))
   if url.endswith('/api/channels'):
    return 200,'application/json',json.dumps([{'name':'Test','number':1,'sessions':[{'type':'hls','connections':[{'userAgent':'WiiTunarrBridge/1.0','ip':'hidden'},{'userAgent':'Plex','ip':'viewer'}]}]}]).encode()
   return 200,'application/json',b'{"active":false}'
  console.fetch=fetch;self.server=console.ThreadingHTTPServer(('127.0.0.1',0),console.Handler);self.thread=threading.Thread(target=self.server.serve_forever);self.thread.start();self.base='http://127.0.0.1:'+str(self.server.server_port)
 def tearDown(self):self.server.shutdown();self.server.server_close();self.thread.join();console.fetch=self.original;self.temp.cleanup()
 def call(self,path,payload=None):
  request=urllib.request.Request(self.base+path,data=json.dumps(payload).encode() if payload is not None else None,headers={'Content-Type':'application/json'})
  return urllib.request.urlopen(request)
 def test_controls_and_preview_proxied(self):
  with self.call('/api/announcement/preview',{'message':'Private'}) as response:self.assertEqual(response.status,200)
  self.assertTrue(self.requests[-1][0].endswith('/preview'));self.assertEqual(json.loads(self.requests[-1][1]),{'message':'Private'})
 def test_status_and_watching_filter(self):
  with self.call('/api/announcement/status') as response:self.assertFalse(json.load(response)['active'])
  with self.call('/watching') as response:rows=json.load(response)['viewers']
  self.assertEqual(len(rows),1);self.assertEqual(rows[0]['client'],'viewer')
 def test_presets_persist_and_delete(self):
  with self.call('/presets',{'name':'Test','payload':{'message':'draft'}}) as response:self.assertIn('Test',json.load(response))
  with self.call('/presets') as response:self.assertEqual(json.load(response)['Test']['message'],'draft')
  with self.call('/presets',{'name':'Test','delete':True}) as response:self.assertEqual(json.load(response),{})
 def test_page_and_restricted_paths(self):
  with self.call('/') as response:self.assertIn(b'Broadcast console',response.read())
  with self.assertRaises(urllib.error.HTTPError):self.call('/../../etc/passwd')
if __name__=='__main__':unittest.main()
