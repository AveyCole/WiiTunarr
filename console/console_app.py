#!/usr/bin/env python3
"""Fullscreen broadcast console with a real, separate Internet browser tab."""
import base64,json,time,urllib.parse,uuid
from pathlib import Path
import gi
gi.require_version('Gtk','3.0');gi.require_version('WebKit2','4.1')
from gi.repository import Gtk,WebKit2,Gio,GLib,GdkPixbuf

ROOT=Path(__file__).resolve().parent
DATA=Path.home()/'.local/share/wiitunarr-controller';DATA.mkdir(parents=True,exist_ok=True)
class Console(Gtk.Window):
 def __init__(self):
  super().__init__(title='WiiTunarr Broadcast Console');self.set_icon_from_file(str(ROOT/'icon.png'));self.set_default_size(1366,768)
  Gtk.Settings.get_default().set_property('gtk-application-prefer-dark-theme',True)
  self.connect('destroy',Gtk.main_quit);self.resources={};self.browser_loaded=False
  self.tabs=Gtk.Notebook();self.add(self.tabs)
  dashboard_data=WebKit2.WebsiteDataManager(base_data_directory=str(DATA/'dashboard'),base_cache_directory=str(DATA/'dashboard-cache'))
  self.dashboard=WebKit2.WebView.new_with_context(WebKit2.WebContext.new_with_website_data_manager(dashboard_data))
  self.tabs.append_page(self.dashboard,Gtk.Label(label='Broadcast console'))
  manager=self.dashboard.get_user_content_manager();manager.register_script_message_handler('console')
  manager.connect('script-message-received::console',lambda manager,value:self.tabs.set_current_page(1) if value.get_js_value().to_string()=='browser' else None)
  self.dashboard.load_uri('http://127.0.0.1:8766')
  browser_data=WebKit2.WebsiteDataManager(base_data_directory=str(DATA/'browser'),base_cache_directory=str(DATA/'browser-cache'))
  self.browser=WebKit2.WebView.new_with_context(WebKit2.WebContext.new_with_website_data_manager(browser_data))
  settings=self.browser.get_settings();settings.set_enable_media_stream(False)
  self.browser.set_is_muted(True)
  self.browser.connect('context-menu',self.context_menu)
  self.browser.connect('resource-load-started',self.resource_started)
  self.browser.connect('notify::uri',lambda *args:self.address.set_text(self.browser.get_uri() or ''))
  self.browser.connect('create',self.popup)
  self.browser.connect('load-failed',self.load_failed)
  self.browser.get_context().connect('download-started',self.download_started)
  page=Gtk.Box(orientation=Gtk.Orientation.VERTICAL,spacing=6);toolbar=Gtk.Box(spacing=6);toolbar.set_border_width(8)
  for title,callback in [('Back',lambda *_:self.browser.go_back()),('Forward',lambda *_:self.browser.go_forward()),('Reload',lambda *_:self.browser.reload()),('Image search',lambda *_:self.browser.load_uri('https://www.bing.com/images'))]:
   button=Gtk.Button(label=title);button.connect('clicked',callback);toolbar.pack_start(button,False,False,0)
  self.address=Gtk.Entry();self.address.set_placeholder_text('Search the web or enter a website address');self.address.connect('activate',self.navigate);toolbar.pack_start(self.address,True,True,0)
  go=Gtk.Button(label='Go');go.connect('clicked',self.navigate);toolbar.pack_start(go,False,False,0)
  use=Gtk.Button(label='Use displayed image');use.connect('clicked',self.use_displayed);toolbar.pack_start(use,False,False,0)
  page.pack_start(toolbar,False,False,0)
  self.browser_status=Gtk.Label(label='Search or browse normally. Right-click an image → Use image in announcement.');self.browser_status.set_xalign(0);self.browser_status.set_margin_start(10);page.pack_start(self.browser_status,False,False,0)
  page.pack_start(self.browser,True,True,0);self.tabs.append_page(page,Gtk.Label(label='Internet / image browser'))
  self.tabs.connect('switch-page',self.switched)
  self.show_all();self.fullscreen()
 def switched(self,tabs,page,index):
  if index==1 and not self.browser_loaded:self.browser_loaded=True;self.browser.load_uri('https://www.bing.com/images')
 def navigate(self,*args):
  text=self.address.get_text().strip()
  if not text:return
  if text.startswith(('https://','http://')):url=text
  elif ' ' not in text and '.' in text:url='https://'+text
  else:url='https://www.bing.com/images/search?q='+urllib.parse.quote(text)
  self.browser.load_uri(url)
 def popup(self,view,action):
  self.browser.load_uri(action.get_request().get_uri());return None
 def load_failed(self,view,event,uri,error):
  if 'cancelled' not in str(error).lower():self.browser_status.set_text('Could not load page: '+str(error))
  return False
 def resource_started(self,view,resource,request):
  if len(self.resources)>400:self.resources.clear()
  self.resources[request.get_uri()]=resource
  resource.connect('notify::uri',lambda r,*_:self.resources.update({r.get_uri():r}))
 def context_menu(self,view,menu,event,hit):
  if hit.context_is_image():
   uri=hit.get_image_uri();action=Gio.SimpleAction.new('use-image',None);action.connect('activate',lambda *_:self.select_image(uri))
   menu.prepend(WebKit2.ContextMenuItem.new_from_gaction(action,'Use image in announcement',None))
  return False
 def use_displayed(self,*args):
  resource=self.browser.get_main_resource();response=resource.get_response() if resource else None
  if response and (response.get_mime_type() or '').startswith('image/'):self.read_image(resource)
  else:self.browser_status.set_text('Right-click the image you want and choose “Use image in announcement”.')
 def select_image(self,uri):
  resource=self.resources.get(uri)
  if resource:self.read_image(resource)
  elif uri.startswith('data:image/'):
   try:self.accept_image(base64.b64decode(uri.split(',',1)[1]))
   except Exception as error:self.browser_status.set_text(str(error))
  else:
   download=self.browser.download_uri(uri);download._use_for_broadcast=True
 def read_image(self,resource):
  self.browser_status.set_text('Preparing selected image…')
  def received(r,result,*args):
   try:self.accept_image(bytes(r.get_data_finish(result)))
   except Exception as error:self.browser_status.set_text('Cannot use this image: '+str(error))
  resource.get_data(None,received,None)
 def accept_image(self,raw):
  if len(raw)>20*1024*1024:raise ValueError('Choose an image smaller than 20 MB.')
  loader=GdkPixbuf.PixbufLoader.new()
  def sized(loader,w,h):
   ratio=min(1,1024/max(w,h));loader.set_size(max(1,int(w*ratio)),max(1,int(h*ratio)))
  loader.connect('size-prepared',sized);loader.write(raw);loader.close();pixbuf=loader.get_pixbuf()
  if pixbuf is None:raise ValueError('This is not a supported image.')
  ok,png=pixbuf.save_to_bufferv('png',[],[])
  if not ok:raise ValueError('Cannot prepare image.')
  png=bytes(png)
  folder=Path.home()/'Pictures/BroadcastImages';folder.mkdir(parents=True,exist_ok=True);name='broadcast-'+uuid.uuid4().hex[:10]+'.png';(folder/name).write_bytes(png)
  script='window.receiveBrowserImage('+json.dumps(base64.b64encode(png).decode())+','+json.dumps(name)+');'
  self.dashboard.evaluate_javascript(script,-1,None,None,None,None,None)
  self.tabs.set_current_page(0);self.browser_status.set_text('Image selected and saved in Pictures / BroadcastImages.')
 def download_started(self,context,download):
  folder=Path.home()/'Downloads';folder.mkdir(exist_ok=True)
  def destination(d,suggested):
   name=Path(suggested).name or 'download';path=folder/name
   if path.exists():path=folder/(uuid.uuid4().hex[:6]+'-'+name)
   d.set_destination(path.as_uri());d._saved_path=path;return True
  def finished(d):
   path=getattr(d,'_saved_path',None)
   if path and getattr(d,'_use_for_broadcast',False):
    try:self.accept_image(path.read_bytes())
    except Exception as error:self.browser_status.set_text('Cannot use download: '+str(error))
   elif path:self.browser_status.set_text('Saved to Downloads / '+path.name)
  download.connect('decide-destination',destination);download.connect('finished',finished)
  download.connect('failed',lambda d,e:self.browser_status.set_text('Download failed: '+str(e)))

if __name__=='__main__':
 Console();Gtk.main()
