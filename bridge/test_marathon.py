import copy,tempfile,unittest,uuid
from marathon import Marathon,fingerprint

CHANNEL=str(uuid.uuid4());SHOW=str(uuid.uuid4());E1=str(uuid.uuid4());E2=str(uuid.uuid4())
class Fake(Marathon):
 def __init__(self,folder,clock):
  super().__init__(folder,clock=lambda:clock[0]);self.original=[{'type':'content','id':'regular','duration':90000}];self.current=copy.deepcopy(self.original);self.anchor=500000;self.writes=[];self.auto=None;self.fail_anchor=False
 def episodes(self,show):return [{'id':E1,'title':'First','season':1,'episode':1,'duration':30000},{'id':E2,'title':'Second','season':1,'episode':2,'duration':45000}]
 def api(self,path,data=None,method=None):
  if path.endswith('/schedule'):return self.auto
  if path.endswith('/programming'):
   if data:
    self.writes.append(('lineup',data));self.current=copy.deepcopy(data['lineup'])
    if self.fail_anchor:self.fail_anchor=False;raise OSError('temporary failure after lineup save')
   return {'lineup':copy.deepcopy(self.current)}
  if data:
   if self.fail_anchor:self.fail_anchor=False;raise OSError('temporary failure')
   self.writes.append(('anchor',data));self.anchor=data['startTime']
  return {'id':CHANNEL,'name':'Test channel','startTime':self.anchor,'onDemand':{'enabled':False}}
class Tests(unittest.TestCase):
 def setUp(self):self.temp=tempfile.TemporaryDirectory();self.now=[1000];self.m=Fake(self.temp.name,self.now);self.request={'channelId':CHANNEL,'showId':SHOW,'start':1100,'episodes':[E2,E1],'title':'Test marathon'}
 def tearDown(self):self.temp.cleanup()
 def test_preview_order_runtime_and_no_writes(self):
  p=self.m.preview(self.request);self.assertEqual([e['id'] for e in p['timeline']],[E1,E2]);self.assertEqual(p['end'],1175);self.assertFalse(self.m.writes)
 def test_due_event_and_restore_original_clock(self):
  j=self.m.create(self.request);self.m.tick();self.assertFalse(self.m.writes);self.now[0]=1100;self.m.tick();self.assertEqual(self.m.jobs[0]['status'],'active');self.assertEqual(self.m.anchor,500000);self.assertEqual(len(self.m.current),3);self.assertEqual(self.m.current[0]['duration'],600000)
  self.now[0]=1175;self.m.tick();self.assertEqual(self.m.jobs[0]['status'],'completed');self.assertEqual(self.m.current,self.m.original);self.assertEqual(self.m.anchor,500000);self.assertTrue(all(write[0]=='lineup' for write in self.m.writes))
 def test_overlap_and_adjacent_events(self):
  self.m.create(self.request)
  with self.assertRaises(ValueError):self.m.create(self.request)
  self.m.create({**self.request,'start':1175});self.assertEqual(len(self.m.jobs),2)
 def test_cancel_pending_does_not_change_channel(self):
  j=self.m.create(self.request);self.m.cancel(j['id']);self.now[0]=1100;self.m.tick();self.assertEqual(self.m.jobs[0]['status'],'cancelled');self.assertFalse(self.m.writes)
 def test_cancel_active_restores(self):
  j=self.m.create(self.request);self.now[0]=1100;self.m.tick();self.m.cancel(j['id']);self.assertEqual(self.m.jobs[0]['status'],'cancelled');self.assertEqual(self.m.current,self.m.original)
 def test_late_boot_does_not_air_stale_event(self):
  self.m.create(self.request);self.now[0]=1230;self.m.tick();self.assertEqual(self.m.jobs[0]['status'],'missed');self.assertFalse(self.m.writes)
 def test_restart_recovers_active_event(self):
  self.m.create(self.request);self.now[0]=1100;self.m.tick();other=Fake(self.temp.name,self.now);other.current=copy.deepcopy(self.m.current);other.anchor=self.m.anchor;self.now[0]=1200;other.tick();self.assertEqual(other.jobs[0]['status'],'completed');self.assertEqual(other.current,other.original)
 def test_external_edit_is_preserved(self):
  self.m.create(self.request);self.now[0]=1100;self.m.tick();outside=[{'type':'flex','duration':123000}];self.m.current=outside;self.now[0]=1175;self.m.tick();self.assertEqual(self.m.jobs[0]['status'],'restore_conflict');self.assertEqual(self.m.current,outside)
 def test_partial_start_recovers(self):
  self.m.create(self.request);self.m.fail_anchor=True;self.now[0]=1100;self.m.tick();self.assertEqual(self.m.jobs[0]['status'],'restore_pending');self.now[0]=1120;self.m.tick();self.assertEqual(self.m.current,self.m.original);self.assertEqual(self.m.jobs[0]['status'],'failed')
 def test_invalid_episodes_and_time(self):
  for data in ({**self.request,'episodes':['missing']},{**self.request,'start':900},{**self.request,'episodes':[E1,E1]}):
   with self.assertRaises(ValueError):self.m.create(data)
 def test_auto_schedule_not_overwritten(self):
  self.m.auto={'schedule':{'type':'time'}}
  with self.assertRaises(ValueError):self.m.create(self.request)
 def test_different_episode_order_changes_fingerprint(self):self.assertNotEqual(fingerprint([{'type':'content','id':E1,'duration':3},{'type':'content','id':E2,'duration':4}]),fingerprint([{'type':'content','id':E2,'duration':4},{'type':'content','id':E1,'duration':3}]))

if __name__=='__main__':unittest.main()
