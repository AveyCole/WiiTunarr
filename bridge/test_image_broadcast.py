import os,sys,unittest,tempfile,threading,types
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent.parent/'deps'))
import bulletin as b
from PIL import Image,ImageChops

class RenderTests(unittest.TestCase):
 def test_bulletin_layout_and_border(self):
  art=Image.new('RGBA',(500,900),'#27d86b')
  first=b.render('Please remain indoors.',art);second=b.render('Please remain calm.',art)
  self.assertEqual(first.size,b.SIZE)
  self.assertEqual(first.getpixel((560,238)),(255,255,255,255))
  self.assertEqual(first.getpixel((563,500)),(255,255,255,255))
  box=ImageChops.difference(first.convert('RGB'),second.convert('RGB')).getbbox()
  self.assertGreaterEqual(box[0],56);self.assertLessEqual(box[2],532)
  self.assertGreaterEqual(box[1],238);self.assertLessEqual(box[3],510)
  self.assertEqual(first.crop((560,238,841,511)).tobytes(),second.crop((560,238,841,511)).tobytes())
 def test_fit_and_fill(self):
  art=Image.new('RGBA',(200,50),'#27d86b')
  fit=b.render_image(art);fill=b.render_image(art,'Fill')
  self.assertEqual(fit.getpixel((0,0)),(8,12,23,255))
  self.assertEqual(fill.getpixel((0,0)),(39,216,107,255))
  self.assertEqual(fit.getpixel((448,336)),(39,216,107,255))
  self.assertEqual(fill.getextrema()[3],(255,255))
 def test_transparency_is_flattened(self):
  self.assertEqual(b.render_image(Image.new('RGBA',(30,30),(255,0,0,0))).getextrema()[3],(255,255))
 def test_invalid_message(self):
  for text in ['', 'W'*160, '\n'.join(['Test']*40)]:
   with self.assertRaises(ValueError):b.render(text,Image.new('RGBA',(20,20),'red'))
 def test_file_validation(self):
  with tempfile.TemporaryDirectory() as folder:
   p=Path(folder)/'image.png';Image.new('RGB',(60,40),'blue').save(p)
   self.assertEqual(b.load_image(p).size,(60,40))
   p.write_text('not an image')
   with self.assertRaises(OSError):b.load_image(p)
 def test_live_input_is_not_throttled(self):
  import wiitunarr_bridge as bridge
  m=bridge.StreamManager('ffmpeg',448,336,'29.97','1400k','128k')
  self.assertNotIn('-re',m.build_ffmpeg_cmd('url',{'url':'http://127.0.0.1/test.m3u8'}))

class UITests(unittest.TestCase):
 def test_modes_confirmation_restore_and_invalid_file(self):
  import pystray
  original=b.tk.Tk;original_icon=pystray.Icon;original_publish=b.relay.publish;original_question=b.messagebox.askyesno;original_dialog=b.filedialog.askopenfilename;original_error=b.messagebox.showerror
  errors=[];publishes=[];results=[]
  class Icon:
   def __init__(self,*a,**kw):self.visible=True;self.title='';self.stop_event=threading.Event()
   def run(self):self.stop_event.wait()
   def stop(self):self.stop_event.set()
  pystray.Icon=Icon;b.relay.publish=lambda data:publishes.append(data)
  folder=Path('image-broadcast-test-output');folder.mkdir(exist_ok=True);fixture=folder/'fixture.png';Image.new('RGBA',(500,200),'#27d86b').save(fixture)
  b.filedialog.askopenfilename=lambda **kw:str(fixture.resolve());b.messagebox.showerror=lambda *a,**kw:errors.append(a);b.messagebox.askyesno=lambda *a,**kw:True
  def create():
   root=original();root.withdraw()
   def walk(w):
    yield w
    for child in w.winfo_children():yield from walk(child)
   def verify():
    try:
     widgets=list(walk(root));buttons=[w for w in widgets if isinstance(w,b.ttk.Button)]
     find=lambda text:next(w for w in buttons if w.cget('text')==text)
     pickers=[w for w in buttons if w.cget('text')=='Choose image...'];restores=[w for w in buttons if w.cget('text')=='Restore programming']
     for w in widgets:
      if isinstance(w,b.ttk.Checkbutton) and str(w.cget('text')).startswith('Include local Tunarr') and w.instate(['selected']):w.invoke()
     go=find('Broadcast message');full=find('Broadcast image')
     self.assertTrue(full.instate(['disabled']))
     go.invoke();self.assertTrue(b.active);self.assertTrue(full.instate(['disabled']));restores[0].invoke();self.assertIsNone(b.active)
     pickers[0].invoke();go.invoke();self.assertTrue(b.active);self.assertTrue(pickers[1].instate(['disabled']));restores[1].invoke();self.assertIsNone(b.active)
     pickers[1].invoke();self.assertFalse(full.instate(['disabled']));full.invoke();self.assertTrue(b.active);self.assertTrue(go.instate(['disabled']));restores[1].invoke();self.assertIsNone(b.active)
     b.messagebox.askyesno=lambda *a,**kw:False;full.invoke();self.assertIsNone(b.active)
     b.filedialog.askopenfilename=lambda **kw:str((folder/'missing.png').resolve());pickers[1].invoke();self.assertEqual(len(errors),1)
     self.assertFalse(any(p for p in publishes),'Test must never publish a live relay image')
     results.append(True)
    except BaseException as e:results.append(e)
    finally:root.destroy()
   root.after(300,verify);return root
  b.tk.Tk=create
  try:
   manager=types.SimpleNamespace(width=448,height=336,fps='29.97',vbitrate='1400k',_lock=threading.Lock(),_active_by_client={})
   b.panel(manager,types.SimpleNamespace(demo=True),'127.0.0.1',18127)
   self.assertEqual(len(results),1)
   if isinstance(results[0],BaseException):raise results[0]
  finally:
   b.tk.Tk=original;pystray.Icon=original_icon;b.relay.publish=original_publish;b.messagebox.askyesno=original_question;b.filedialog.askopenfilename=original_dialog;b.messagebox.showerror=original_error;b.active=None

if __name__=='__main__':unittest.main(verbosity=2)
