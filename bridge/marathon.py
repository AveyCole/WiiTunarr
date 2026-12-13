"""Persistent, one-off show marathons. Runs on the PC, independent of the console."""
import copy,datetime,hashlib,ipaddress,json,os,threading,time,urllib.request,urllib.error,uuid
from pathlib import Path

def fingerprint(lineup):
 return hashlib.sha256(json.dumps([{'type':p['type'],'id':p.get('id'),'duration':round(float(p['duration']),1),'channel':p.get('channel')} for p in lineup],sort_keys=True).encode()).hexdigest()
class Marathon:
 def __init__(self,folder=None,base='http://127.0.0.1:8000',clock=time.time):
  self.folder=Path(folder or Path(os.environ['LOCALAPPDATA'])/'WiiTunarr/Marathons');self.folder.mkdir(parents=True,exist_ok=True);self.file=self.folder/'jobs.json';self.base=base.rstrip('/');self.clock=clock;self.lock=threading.RLock()
  self.jobs=json.loads(self.file.read_text()) if self.file.exists() else []
 def api(self,path,data=None,method=None):
  req=urllib.request.Request(self.base+'/api'+path,data=json.dumps(data).encode() if data is not None else None,headers={'Content-Type':'application/json'},method=method)
  with urllib.request.urlopen(req,timeout=12) as response:raw=response.read()
  return json.loads(raw) if raw.strip() else None
 def save(self):
  tmp=self.file.with_suffix('.tmp');tmp.write_text(json.dumps(self.jobs,indent=2));tmp.replace(self.file)
 def public(self):return [{k:v for k,v in j.items() if k not in ('backup','lineup')} for j in self.jobs]
 def channels(self):return [{'id':c['id'],'name':c['name'],'number':c['number']} for c in self.api('/channels') if not c.get('stealth')]
 def search(self,text):
  data=self.api('/programs/search',{'query':{'query':str(text)[:100],'filter':{'type':'value','fieldSpec':{'key':'type','type':'string','op':'=','value':['show']}}},'page':1})
  return [{'id':s['uuid'],'title':s['title'],'year':s.get('year'),'source':s.get('sourceType')} for s in data['results']]
 def episodes(self,show):
  str(uuid.UUID(show));rows=[];seen=set()
  for row in self.api('/programs/'+show+'/descendants'):
   p=row.get('program',{});season=p.get('season',{}).get('index',0);episode=p.get('episodeNumber',0)
   if p.get('type')!='episode' or p.get('state') not in (None,'ok') or not season or not episode or row.get('duration',0)<=0:continue
   code=(season,episode)
   if code in seen:continue
   seen.add(code);rows.append({'id':row['id'],'title':p['title'],'season':season,'episode':episode,'duration':row['duration']})
  return sorted(rows,key=lambda e:(e['season'],e['episode']))
 def preview(self,data):
  channel=str(uuid.UUID(data['channelId']));show=str(uuid.UUID(data['showId']));start=float(data['start'])
  if not self.clock()+25<=start<=self.clock()+366*86400:raise ValueError('Choose a start at least 30 seconds in the future, within one year.')
  c=self.api('/channels/'+channel)
  if c.get('onDemand',{}).get('enabled'):raise ValueError('Choose a live channel rather than an on-demand channel.')
  if (self.api('/channels/'+channel+'/schedule') or {}).get('schedule'):raise ValueError('This channel uses automatic slot programming. Select a manually programmed channel for this marathon.')
  selected=data.get('episodes',[])
  if not selected or len(selected)>1000 or len(selected)!=len(set(selected)):raise ValueError('Select between 1 and 1,000 different episodes.')
  available={e['id']:e for e in self.episodes(show)}
  if any(e not in available for e in selected):raise ValueError('Some selected episodes are no longer available. Refresh the show.')
  episodes=[available[e] for e in selected]
  if data.get('order','aired')=='aired':episodes.sort(key=lambda e:(e['season'],e['episode']))
  elif data['order']=='reverse':episodes.sort(key=lambda e:(e['season'],e['episode']),reverse=True)
  else:raise ValueError('Choose aired or reverse order.')
  total=sum(e['duration'] for e in episodes)/1000;end=start+total
  if total>7*86400:raise ValueError('A marathon may last up to seven days.')
  for job in self.jobs:
   if job['channelId']==channel and job['status'] in ('queued','starting','active','restore_pending') and start<job['end'] and end>job['start']:raise ValueError('This overlaps another marathon on the same channel.')
  at=start;timeline=[]
  for episode in episodes:timeline.append({**episode,'start':at,'end':at+episode['duration']/1000});at+=episode['duration']/1000
  return {'channelId':channel,'channelName':c['name'],'showId':show,'title':str(data.get('title') or 'Show marathon')[:100],'start':start,'end':end,'duration':total,'timeline':timeline,'lineup':[{'type':'content','id':e['id'],'duration':e['duration']} for e in episodes]}
 def create(self,data):
  with self.lock:
   job=self.preview(data);job.update(id=str(uuid.uuid4()),status='queued',created=self.clock());self.jobs.append(job);self.save();return {k:v for k,v in job.items() if k!='lineup'}
 def restore(self,job):
  current=self.api('/channels/'+job['channelId']+'/programming')['lineup'];fp=fingerprint(current)
  anchor=self.api('/channels/'+job['channelId'])['startTime']
  if anchor!=job['backup']['startTime'] or fp not in (job.get('appliedFingerprint'),fingerprint(job['backup']['lineup'])):
   job.update(status='restore_conflict',error='The channel lineup was edited elsewhere. Saved regular programming was preserved in the backup.');self.save();return
  job['status']='restore_pending';self.save()
  self.api('/channels/'+job['channelId']+'/programming',{'type':'manual','append':False,'lineup':job['backup']['lineup']})
  job.update(status='cancelled' if job.get('cancelRequested') else job.get('outcomeAfterRestore','completed'),finished=self.clock())
  if job.get('failureReason'):job['error']=job['failureReason']
  else:job.pop('error',None)
  self.save()
 def cancel(self,ident):
  with self.lock:
   job=next(j for j in self.jobs if j['id']==ident)
   if job['status']=='queued':job.update(status='cancelled',finished=self.clock());self.save()
   elif job['status'] in ('active','starting','restore_pending'):job['cancelRequested']=True;self.restore(job)
   return self.public()
 def tick(self):
  with self.lock:
   for job in self.jobs:
    now=self.clock()
    if now<job.get('retryAt',0):continue
    try:
     if job['status']=='queued' and now>=job['start']:
      if now-job['start']>120:job.update(status='missed',error='The PC scheduler was unavailable at the scheduled start.');self.save();continue
      channel=job['channelId'];c=self.api('/channels/'+channel)
      if (self.api('/channels/'+channel+'/schedule') or {}).get('schedule'):raise ValueError('Channel changed to automatic slot programming; marathon was not started.')
      original=self.api('/channels/'+channel+'/programming')['lineup']
      if not original:raise ValueError('Channel has no regular lineup to restore.')
      prefix=job['start']*1000-c['startTime']
      if prefix<0:raise ValueError('The channel clock starts after this marathon.')
      applied=([{'type':'flex','duration':prefix}] if prefix else [])+job['lineup']
      job['backup']={'lineup':original,'startTime':c['startTime']};job['appliedFingerprint']=fingerprint(applied);job['status']='starting';self.save()
      self.api('/channels/'+channel+'/programming',{'type':'manual','append':False,'lineup':applied})
      if self.api('/channels/'+channel)['startTime']!=c['startTime']:raise ValueError('Tunarr unexpectedly changed the channel clock.')
      job['status']='active';job.pop('error',None);self.save()
     elif job['status']=='starting':
      job.update(outcomeAfterRestore='failed',failureReason='Startup was interrupted; regular programming restored.');self.restore(job)
     elif job['status']=='restore_pending' or (job['status']=='active' and now>=job['end']):self.restore(job)
    except Exception as error:
     if job['status']=='starting':job.update(status='restore_pending',outcomeAfterRestore='failed',failureReason=str(error))
     if isinstance(error,ValueError) and job['status']=='queued':job['status']='failed'
     job.update(error=str(error),retryAt=now+15);self.save()

def handle(handler,manager,prefix='/api/marathon'):
 def reply(status,data):
  handler._send_bytes(status,'application/json',json.dumps(data).encode())
 import urllib.parse
 peer=ipaddress.ip_address(handler.client_address[0])
 if not (peer.is_private or peer.is_loopback or peer in ipaddress.ip_network('100.64.0.0/10')):return reply(403,{'error':'Use home Wi-Fi or Tailscale.'})
 p=urllib.parse.urlparse(handler.path[len(prefix):]);q=urllib.parse.parse_qs(p.query)
 try:
  data=None
  if handler.command=='POST':
   length=int(handler.headers.get('Content-Length',0))
   if length>1024*1024:raise ValueError('Request too large.')
   if handler.headers.get_content_type()!='application/json':raise ValueError('Use JSON.')
   data=json.loads(handler.rfile.read(length))
  with manager.lock:
   if p.path=='/status':result={'ok':True,'service':'WiiTunarrMarathons','version':1}
   elif p.path=='/channels':result=manager.channels()
   elif p.path=='/shows':result=manager.search(q.get('q',[''])[0])
   elif p.path=='/episodes':result=manager.episodes(q['show'][0])
   elif p.path=='/jobs' and data is None:result=manager.public()
   elif p.path=='/preview' and data is not None:result=manager.preview(data)
   elif p.path=='/jobs' and data is not None:result=manager.create(data)
   elif p.path=='/cancel' and data is not None:result=manager.cancel(data['id'])
   else:return reply(404,{'error':'Unknown scheduling command.'})
  reply(200,result)
 except Exception as error:reply(400,{'error':str(error)})

def work(manager,stop):
 while not stop.wait(2):
  try:manager.tick()
  except Exception:pass
