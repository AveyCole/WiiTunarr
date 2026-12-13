"""Download a curated, redistribution-permitted OFL font collection."""
import concurrent.futures,hashlib,json,requests
from pathlib import Path
from PIL import ImageFont
ROOT=Path(__file__).resolve().parent
cache=ROOT/'font-tree.json'
if cache.exists():tree=json.loads(cache.read_text())
else:
 catalog=ROOT/'fonts/catalog.json';ref=json.loads(catalog.read_text()).get('sourceCommit','main') if catalog.exists() else 'main'
 response=requests.get('https://api.github.com/repos/google/fonts/git/trees/'+ref+'?recursive=1',timeout=40);response.raise_for_status();tree=response.json();cache.write_text(json.dumps(tree))
commit=tree['sha'];entries=tree['tree'];bydir={}
for entry in entries:
 if entry['path'].startswith('ofl/'):
  bydir.setdefault('/'.join(entry['path'].split('/')[:2]),[]).append(entry)
families='''abel abrilfatface aclonica acme actor adamina adventpro aladin aldrich alegreya alegreyasans alexbrush alfaSlabOne alice alike allerta allertastencil allura amarante amaticSC amethysta amiko amiri amita anton arbutus arbutusslab architectsDaughter archivo archivoblack archivonarrow arimo arsenal artifika arvo asap assistant astloch asul audiowide average averiasanslibre b612 baloo2 bangers barlow barriecito barriobold bebasneue bellota berkshireswash bethEllen bigshouldersdisplay bitter blackandwhitepicture blackhanSans bobsburGers bonbon boogaloo bowlbyonesc breeserif bubblegumsans bungee butcherman cabin cabinsketch caesarDressing calistoga calligraffitti cantarell cardo carterone caveat chakraPetch changa charmonman chelseamarket cherrycreamSoda chelaone cinzel clickerscript codystar comfortaa concertone cookie courgette courierprime coveredbyyourgrace creepster creteround crimsontext dancingScript danfo diplomatadot dmmono dmsans domine dosis eczar electrolize emilyscandy ewert exo2 firaSans fjallaone fondamento fontdinerSwanky forum freckleface frederickathegreat fugazone galada gelasio germaniaone graduate grandhotel gravitasone greatvibes grenzegotisch guy hanson heebo hennyPenny homemadeapple ibmplexmono ibmplexsans iceland inconsolata indieflower irishgrover italiana italianno jacquard12 jersey10 jollylodger josefinsans jost kablammo kalam kanit kavoon kdamthmorpro kellyslab kendal khand kiranghaerang kranky kumarone laconic lato lemon lobster londrinaoutline londrinashadow londrinasolid luckiestguy lustria macondo marckscript merriweather metalmania michroma monoton montserrat mysteryquest nosifer nunito oldstandardtt oleoScript orbitron oswald overpass pacifico paprikA permanentmarker philosopher playfairdisplay poetsenone poppins pressstart2p ptmono quantico racingSansOne rajdhani raleway righteous roboto robotomono rubik rubikburned rubikglitch russoone sacramento satisfy shadowsintolight silkscreen sixcaps slackey smokum spacegrotesk spacemono specialelite stalinistone staatliches syncope teko titanone tradeWinds ubuntu ultrA unifrakturcook unifrakturmaguntica vastshadow vt323 wallpoet yellowtail yesevaone yesteryear zeyada'''.lower().split()
FONTDIR=ROOT/'fonts';FONTDIR.mkdir(exist_ok=True)
def download(slug):
 directory='ofl/'+slug;items=bydir.get(directory,[]);ttfs=[e for e in items if e['path'].endswith('.ttf') and e.get('size',0)<2500000]
 license=next((e for e in items if e['path'].endswith('/OFL.txt')),None)
 if not ttfs or not license:return None
 ttfs.sort(key=lambda e:('Italic' in e['path'],'Regular' not in e['path'],len(e['path'])))
 entry=ttfs[0];folder=FONTDIR/slug;folder.mkdir(exist_ok=True)
 for item,name in [(entry,'font.ttf'),(license,'OFL.txt')]:
  p=folder/name
  if not p.exists():
   r=requests.get('https://raw.githubusercontent.com/google/fonts/'+commit+'/'+requests.utils.quote(item['path'],safe='/'),timeout=25);r.raise_for_status();raw=r.content
   assert hashlib.sha1(b'blob '+str(len(raw)).encode()+b'\0'+raw).hexdigest()==item['sha']
   p.write_bytes(raw)
 font=ImageFont.truetype(str(folder/'font.ttf'),18);name=font.getname()[0]
 return {'id':slug,'name':name,'file':slug+'/font.ttf','variable':'wght' in entry['path'],'source':entry['path'],'gitBlobSha':entry['sha'],'license':slug+'/OFL.txt'}
rows=[];errors=[]
with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
 futures={pool.submit(download,slug):slug for slug in dict.fromkeys(families)}
 for future in concurrent.futures.as_completed(futures):
  try:
   row=future.result()
   if row:rows.append(row)
  except Exception as error:errors.append({'font':futures[future],'error':str(error)})
rows.sort(key=lambda row:row['name'].lower())
(FONTDIR/'catalog.json').write_text(json.dumps({'sourceCommit':commit,'fonts':rows,'errors':errors},indent=2))
print('Bundled font families:',len(rows),'Total MB:',round(sum(p.stat().st_size for p in FONTDIR.rglob('*') if p.is_file())/1e6,1),'errors:',len(errors))
