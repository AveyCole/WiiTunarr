import os,io,subprocess,socket,threading,re,unicodedata,struct,http.client
import xml.etree.ElementTree as ET
from pathlib import Path
from functools import lru_cache
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer
from PIL import Image,ImageOps,ImageDraw,ImageFont

PORT=int(os.environ.get('WIIFLIX_LIBRARY_PORT','8117'))
allowed={'127.0.0.1'}
token=(Path(os.environ['WIIFLIX_PLEX_TOKEN_FILE'])).read_text().strip()
pool=ThreadPoolExecutor(4)
slots=threading.BoundedSemaphore(2)
ff='/usr/bin/ffmpeg'
media_root=Path(os.environ['WIIFLIX_MEDIA_ROOT']).resolve()
plex_root=Path(os.environ.get('WIIFLIX_PLEX_MEDIA_PREFIX','/media'))
roots=[media_root]
def plex(url):
    c=http.client.HTTPConnection(os.environ.get('WIIFLIX_PLEX_HOST','127.0.0.1'),int(os.environ.get('WIIFLIX_PLEX_PORT','32400')),timeout=5)
    try:
        c.request('GET',url,headers={'X-Plex-Token':token})
        res=c.getresponse()
        if res.status!=200:raise ValueError('Plex HTTP '+str(res.status))
        return res.read(16000000)
    finally:c.close()
def ascii_text(t):
    t=unicodedata.normalize('NFKD',t or '').encode('ascii','ignore').decode()
    return ' '.join(t.split())[:320] or '-'
def number(n):
    return f'{int(n):020x}'
def page(k,n):
    if k=='root':
        rows=[]
        if n:return 2,'On demand',[]
        for key,name in [(1,'Movies'),(2,'TV Shows')]:
            total,_,preview=page(number(key),0)
            rows.append((number(key),'LIBRARY',name,f'{total} titles',preview[0][-1] if preview else ''))
        return 2,'On demand',rows
    ident=int(k,16)
    if ident in (1,2):
        path=f'/library/sections/{ident}/all'
        name='Movies' if ident==1 else 'TV Shows'
    else:
        path=f'/library/metadata/{ident-10}/children'
        name='Library'
    xml=ET.fromstring(plex(path+f'?X-Plex-Container-Start={4*n}&X-Plex-Container-Size=4'))
    rows=[]
    for row in xml:
        a=row.attrib
        if not a.get("ratingKey"):continue
        kind={'movie':'MOVIE','show':'SERIES','season':'SEASON','episode':'EPISODE'}[a['type']]
        title=a['title']
        if kind=='EPISODE':title='S%02dE%02d  %s'%(int(a.get('parentIndex',0)),int(a.get('index',0)),title)
        elif kind=='MOVIE' and a.get('year'):title+=' ('+a['year']+')'
        info=a.get('summary') or a.get('parentSummary') or xml.get('summary') or ''
        if not info and a.get('leafCount'):info=a['leafCount']+' episodes'
        if not info:info='  /  '.join(filter(None,[a.get('year'),a.get('studio'),a.get('contentRating')]))
        art=a.get('thumb') or a.get('parentThumb') or a.get('grandparentThumb') or ''
        rows.append((number(int(a['ratingKey'])+10),kind,title,info,art))
    return int(xml.get('totalSize',len(rows))),xml.get('title2') or xml.get('parentTitle') or name,rows
@lru_cache(maxsize=400)
def poster(art,title):
    try:
        if not re.fullmatch(r'/library/metadata/\d+/thumb(?:/\d+)?',art):raise ValueError()
        im=Image.open(io.BytesIO(plex(art)))
        im.thumbnail((640,640))
        im=ImageOps.fit(im.convert('RGB'),(112,168))
    except Exception:
        im=Image.new('RGB',(112,168),'#28405a')
        ImageDraw.Draw(im).text((8,58),ascii_text(title)[:2].upper(),font=ImageFont.truetype('DejaVuSans-Bold.ttf',42),fill='#ffbc42')
    pixels=im.load()
    data=bytearray()
    for y in range(0,168,4):
        for x in range(0,112,4):
            for j in range(y,y+4):
                for i in range(x,x+4):
                    r,g,b=pixels[i,j]
                    data+=struct.pack('>H',(r>>3)<<11|(g>>2)<<5|(b>>3))
    return data
def listing(key,n):
    total,title,rows=page(key,n)
    lines=[str(total)+'\t'+ascii_text(title)]
    for row in rows:lines.append('\t'.join(map(ascii_text,row[:4])))
    return ('\n'.join(lines)+'\n').encode()+b''.join(pool.map(lambda x:poster(x[-1],x[2]),rows))
def source(key):
    xml=ET.fromstring(plex('/library/metadata/'+str(int(key,16)-10)))
    for video in xml.findall('Video'):
        if video.get('type') not in ('movie','episode'):continue
        for part in video.findall('Media/Part'):
            f=Path(part.get('file',''))
            if f.is_relative_to('/media'):
                p=(media_root/f.relative_to(plex_root)).resolve()
                if any(p.is_relative_to(d) for d in roots) and p.is_file():return p
    raise ValueError('no media')
import runpy
framing=runpy.run_path(str(Path(__file__).with_name('autoframe.py')))
def drain_video(proc,local_container):
    for _ in framing['monitor'](proc.args,proc.stderr,local_container=local_container):pass
@lru_cache(maxsize=128)
def cadence(path,stamp):
    # Preserve the supported film, PAL and NTSC rates on the Wii.
    import json
    from fractions import Fraction
    try:
        raw=subprocess.check_output(['/usr/bin/ffprobe','-v','error','-protocol_whitelist','file','-format_whitelist','mov,matroska,webm,avi,mpeg,mpegts,asf,flv,ogg,mov,mp4,m4a,3gp,3g2,mj2,matroska,webm','-select_streams','V:0','-show_entries','stream=avg_frame_rate,r_frame_rate,width,height,display_aspect_ratio,sample_aspect_ratio','-of','json',str(path)],timeout=2,stderr=subprocess.DEVNULL)
        row=json.loads(raw)['streams'][0]
        rate=float(Fraction(row.get('avg_frame_rate','0/1') if row.get('avg_frame_rate') not in (None,'0/0','0/1') else row['r_frame_rate']))
        if rate>=48:rate/=2
        # Only conventional 4:3 or 16:9 containers can qualify. The monitor
        # still requires 15 matching frames with black borders on all sides.
        try:
            dar=row.get('display_aspect_ratio','')
            sar=row.get('sample_aspect_ratio','')
            aspect=float(Fraction(dar.replace(':','/'))) if dar not in ('','N/A','0:1') else row['width']/row['height']*float(Fraction(sar.replace(':','/')))
            eligible=min(abs(aspect-4/3),abs(aspect-16/9))<0.02
        except (ValueError,KeyError,ZeroDivisionError,TypeError):
            eligible=False
        return min(('24000/1001','24','25','30000/1001','30'),key=lambda r:abs(float(Fraction(r))-rate)),eligible
    except Exception:return '25',False
def command(p,offset,audio=-1):
    rate,eligible=cadence(p,p.stat().st_mtime_ns)
    return eligible,[ff,'-nostdin','-threads','2','-filter_threads','2','-v','error','-protocol_whitelist','file','-format_whitelist','mov,matroska,webm,avi,mpeg,mpegts,asf,flv,ogg,mov,mp4,m4a,3gp,3g2,mj2,matroska,webm','-re','-ss',str(offset),'-i',str(p),'-map','0:V:0','-map',audio_mapping(p,audio),'-vf',framing['filters'](384,288)+',fps='+rate+':start_time=0','-af','aresample=48000:async=1000:min_hard_comp=0.04:first_pts=0','-fps_mode','cfr','-r',rate,'-c:v','mpeg1video','-b:v','950k','-maxrate','1300k','-bufsize','800k','-bf','0','-g','25','-c:a','mp2','-ar','48000','-ac','2','-b:a','128k','-f','mpeg','-muxpreload','0.18','-muxdelay','0.22','-packetsize','1024','-flush_packets','1','pipe:1']


SORT_NAMES=('Name A-Z','Name Z-A','Newest added','Oldest added','Release newest','Release oldest')
def sorted_rows(rows,mode):
    tie=lambda row:(row[6].casefold(),row[0])
    if mode==0:return sorted(rows,key=tie)
    if mode==1:return sorted(rows,key=tie,reverse=True)
    field=7 if mode<4 else 8
    # Missing dates always remain last, regardless of direction.
    known=[r for r in rows if r[field]];unknown=[r for r in rows if not r[field]]
    known.sort(key=tie);known.sort(key=lambda r:r[field],reverse=mode in (2,4))
    return known+sorted(unknown,key=tie)

@lru_cache(maxsize=128)
def audio_tracks(path,stamp):
    import json
    raw=subprocess.check_output(['/usr/bin/ffprobe','-v','error','-protocol_whitelist','file','-select_streams','a','-show_entries','stream=index,codec_name,channels:stream_tags=language,title:stream_disposition=default','-of','json',str(path)],timeout=8,stderr=subprocess.DEVNULL)
    rows=json.loads(raw).get('streams',[])
    return tuple((int(r['index']),ascii_text(' / '.join(filter(None,[r.get('tags',{}).get('language','und'),r.get('tags',{}).get('title',''),r.get('codec_name',''),str(r.get('channels',0))+' ch']))),r.get('tags',{}).get('language','').lower(),bool(r.get('disposition',{}).get('default'))) for r in rows[:24])
def audio_mapping(path,selection=-1):
    rows=audio_tracks(path,path.stat().st_mtime_ns)
    if selection>=0:
        if selection not in [r[0] for r in rows]:raise ValueError('invalid audio track')
        return '0:'+str(selection)
    chosen=next((r for r in rows if r[2] in ('eng','en') and r[3]),None) or next((r for r in rows if r[2] in ('eng','en')),None) or next((r for r in rows if r[3]),None) or (rows[0] if rows else None)
    return '0:'+str(chosen[0]) if chosen else '0:a:0?'
def audio_listing(key):
    path=source(key)
    rows=audio_tracks(path,path.stat().st_mtime_ns)
    return ('-1\tAuto (English preferred)\n'+''.join(str(r[0])+'\t'+r[1]+'\n' for r in rows)).encode('ascii')

import time,zlib,collections
snapshot=(b'',{},0,{})
def episode_order(groups):
    # Work from the same sorted catalog that was sent to the SD card.
    links={}
    for show in groups.get(2,[]):
        prev=None
        for i,season in enumerate(groups.get(int(show[0],16),[])):
            if season[1]!='SEASON' or season[5]<=0:continue
            last=0
            for j,episode in enumerate(groups.get(int(season[0],16),[])):
                if episode[1]!='EPISODE' or episode[5]<=last:continue
                last=episode[5]
                if prev and prev!=episode[0]:
                    links[prev]=f'{show[0]} {i} {season[0]} {j} {episode[0]}'
                prev=episode[0]
    return links
def build_index():
    groups=collections.defaultdict(list)
    headings={0:'On demand',1:'Movies',2:'TV Shows'}
    sections=ET.fromstring(plex('/library/sections')).findall('Directory')
    jobs=[(int(s.get('key')),1 if s.get('type')=='movie' else 2,typ) for s in sections if s.get('type') in ('movie','show') for typ in ((1,) if s.get('type')=='movie' else (2,3,4))]
    for section,shelf,typ in jobs:
        start=0
        while True:
            xml=ET.fromstring(plex(f'/library/sections/{section}/all?type={typ}&X-Plex-Container-Start={start}&X-Plex-Container-Size=300'))
            for row in xml:
                a=row.attrib
                if not a.get('ratingKey'):continue
                ident=int(a['ratingKey'])+10
                parent=shelf if typ<3 else int(a['parentRatingKey'])+10
                title=a.get('title') or 'Untitled'
                if typ==1 and a.get('year'):title+=' ('+a['year']+')'
                if typ==4:title='S%02dE%02d  %s'%(int(a.get('parentIndex') or 0),int(a.get('index') or 0),title)
                if typ in (2,3):headings[ident]=title
                info=a.get('summary') or a.get('parentSummary') or ''
                if not info and a.get('leafCount'):info=a['leafCount']+' episodes'
                if not info:info=' / '.join(filter(None,[a.get('year'),a.get('studio'),a.get('contentRating')]))
                art=a.get('thumb') or a.get('parentThumb') or a.get('grandparentThumb') or ''
                kind=['','MOVIE','SERIES','SEASON','EPISODE'][typ]
                groups[parent].append((number(ident),kind,title,info,art,int(a.get('index') or 0),a.get('titleSort') or a.get('title') or '',int(a.get('addedAt') or 0),int(a.get('year') or 0)))
            start+=len(xml)
            if start>=int(xml.get('totalSize',start)):break
            if not len(xml):raise ValueError('incomplete Plex page')
    for k in (1,2):
        rows=groups[k]
        groups[0].append((number(k),'LIBRARY',headings[k],f'{len(rows)} titles',rows[0][4] if rows else '',k))
    for section in (1,2):
        for mode in range(6):
            key=0x70000000+section*16+mode
            groups[key]=sorted_rows(groups[section],mode)
            headings[key]=headings[section]+' / '+SORT_NAMES[mode]
    entries=[];body=bytearray();tiles={}
    for k in sorted(headings):
        rows=groups[k]
        if 2<k<0x70000000:rows.sort(key=lambda row:row[5])
        for i in range(0,max(1,len(rows)),4):
            batch=rows[i:i+4]
            lines=[str(len(rows))+'\t'+ascii_text(headings[k])]
            for row in batch:lines.append('\t'.join(map(ascii_text,row[:4])))
            data=('\n'.join(lines)+'\n').encode()
            tile=tuple((row[4],row[2]) for row in batch)
            tag=zlib.crc32(repr(tile).encode())
            while tag in tiles and tiles[tag]!=tile:tag=(tag+1)&0xffffffff
            tiles[tag]=tile
            entries.append(struct.pack('>IIIII',k,i//4,len(body),len(data),tag))
            body.extend(data)
    raw=b''.join(entries)+body
    version=zlib.crc32(raw)
    return struct.pack('>4sIII',b'WFX1',version,len(entries),len(raw)+16)+raw,tiles,version,episode_order(groups)
def refresh_loop():
    global snapshot
    while True:
        try:
            snapshot=build_index()
            print('WiiFlix catalog ready',len(snapshot[0]),len(snapshot[1]),flush=True)
            time.sleep(1800)
        except Exception as exc:
            print('Catalog retry',type(exc).__name__,str(exc)[:60] if isinstance(exc,KeyError) else '',flush=True)
            time.sleep(45)
def cache_request(path):
    audio=re.fullmatch(r'/wfx/audio/([0-9a-f]{20})',path)
    if audio:return audio_listing(audio[1])
    blob,tiles,ver,_=snapshot
    if not blob:raise ValueError()
    if path=='/wfx/version':return blob[:16]
    m=re.fullmatch(r'/wfx/data/([0-9a-f]{8})/(\d{1,9})',path)
    if m and int(m[1],16)==ver:
        pos=int(m[2])
        return blob[pos:pos+131072]
    m=re.fullmatch(r'/wfx/art/([0-9a-f]{8})',path)
    if m:
        return b''.join(pool.map(lambda t:poster(*t),tiles[int(m[1],16)]))
    raise ValueError()

class Handler(BaseHTTPRequestHandler):
    def log_message(self,*args):pass
    def do_GET(self):
        try:
            if self.path.startswith("/wfx/"):
                data=cache_request(self.path)
                self.send_response(200)
                self.send_header('Content-Length',str(len(data)))
                self.end_headers()
                self.wfile.write(data)
                return
            m=re.fullmatch(r'/stream/([a-f0-9]{20})-(\d{1,6})(?:-a(\d{1,3}))?\.mpg',self.path.partition('?')[0])
            if not m:return self.send_error(404)
            p=source(m[1])
            audio=int(m[3]) if m[3] is not None else -1
            audio_mapping(p,audio)
        except (ValueError,OSError,KeyError,ET.ParseError,http.client.HTTPException) as e:
            print('Request failed',type(e).__name__,flush=True)
            return self.send_error(503)
        if not slots.acquire(False):return self.send_error(503)
        try:
            eligible,cmd=command(p,int(m[2]),audio)
            with subprocess.Popen(cmd,stdout=subprocess.PIPE,stderr=subprocess.PIPE,stdin=subprocess.DEVNULL,env={'PATH':'/usr/bin:/bin'}) as proc:
                try:
                    threading.Thread(target=drain_video,args=(proc,eligible),daemon=True).start()
                    self.send_response(200)
                    self.send_header('Content-Type','video/mpeg')
                    follow=self.headers.get('X-Wii-Continue')=='1'
                    next_item=snapshot[3].get(m[1])
                    if follow and next_item:self.send_header('X-Wii-Next',next_item)
                    self.end_headers()
                    while data:=proc.stdout.read1(32768):self.wfile.write(data)
                    if follow and proc.wait()==0:
                        self.wfile.write(bytes.fromhex('000001be0008')+b'WFXDONE1')
                finally:proc.kill()
        except OSError:pass
        finally:slots.release()
class Server(ThreadingHTTPServer):
    def verify_request(self,request,addr):
        request.settimeout(15)
        return addr[0] in allowed
if __name__=='__main__':
    threading.Thread(target=refresh_loop,daemon=True).start()
    Server(('127.0.0.1',PORT),Handler).serve_forever()
