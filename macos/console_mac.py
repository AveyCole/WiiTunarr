"""Native macOS remote console. Processing and broadcast timers stay on the PC."""
import base64, io, json, os, sys, threading, time, urllib.parse, urllib.request
from pathlib import Path
import objc
from AppKit import (NSApplication, NSWindow, NSTabView, NSTabViewItem, NSView,
    NSButton, NSTextField, NSMenu, NSMenuItem, NSAlert, NSOpenPanel,
    NSApplicationActivationPolicyRegular, NSWindowStyleMaskTitled,
    NSWindowStyleMaskClosable, NSWindowStyleMaskMiniaturizable,
    NSWindowStyleMaskResizable, NSBackingStoreBuffered, NSViewWidthSizable,
    NSViewHeightSizable, NSModalResponseOK)
from Foundation import NSObject, NSURL, NSTimer
from WebKit import WKWebView, WKWebViewConfiguration, WKUserScript, WKWebsiteDataStore
from PyObjCTools import AppHelper
from PIL import Image, ImageOps

ROOT=Path(getattr(sys,'_MEIPASS',Path(__file__).resolve().parent.parent))
sys.path.insert(0,str(ROOT/'console'))
import server
DATA=Path.home()/'Library/Application Support/WiiTunarr Console'
DATA.mkdir(parents=True,exist_ok=True)
server.ROOT=ROOT/'console'
server.DATA=DATA;server.CONFIG=DATA/'config.json'
server.settings={'bridge':'http://YOUR-PC:8099','tunarr':'http://YOUR-PC:8000'}
if server.CONFIG.exists():server.settings.update(json.loads(server.CONFIG.read_text()))
if '--self-test' in sys.argv:server.fetch=lambda url,payload=None:(200,'application/json',json.dumps({'active':False,'capabilities':{'timedBroadcast':True,'animatedBroadcast':True}}).encode())

class ConsoleApp(NSObject):
    def applicationDidFinishLaunching_(self,notification):
        self.http=server.ThreadingHTTPServer(('127.0.0.1',0),server.Handler)
        threading.Thread(target=self.http.serve_forever,daemon=True).start()
        self.base='http://127.0.0.1:'+str(self.http.server_port)
        style=NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable
        self.window=NSWindow.alloc().initWithContentRect_styleMask_backing_defer_(((0,0),(1280,800)),style,NSBackingStoreBuffered,False)
        self.window.setTitle_('Broadcast Console');self.window.setMinSize_((850,620))
        self.tabs=NSTabView.alloc().initWithFrame_(((0,0),(1280,800)))
        self.tabs.setAutoresizingMask_(NSViewWidthSizable|NSViewHeightSizable)
        self.window.setContentView_(self.tabs)
        self.dashboard=self.webview(((0,0),(1260,760)),True)
        item=NSTabViewItem.alloc().initWithIdentifier_('console');item.setLabel_('Broadcast Console');item.setView_(self.dashboard);self.tabs.addTabViewItem_(item)
        self.browserPage=NSView.alloc().initWithFrame_(((0,0),(1260,760)))
        self.browser=self.webview(((0,0),(1260,708)),False)
        self.browserPage.addSubview_(self.browser)
        self.toolbar=NSView.alloc().initWithFrame_(((0,708),(1260,52)))
        self.toolbar.setAutoresizingMask_(NSViewWidthSizable|8)
        self.browserPage.addSubview_(self.toolbar)
        for title,x,width,action in [('Back',8,55,'back:'),('Forward',65,70,'forward:'),('Reload',137,65,'reload:'),('Images',204,65,'images:')]:
            self.button(title,x,width,action)
        self.address=NSTextField.alloc().initWithFrame_(((278,13),(700,26)))
        self.address.setPlaceholderString_('Search images or enter a website');self.address.setTarget_(self);self.address.setAction_('navigate:');self.address.setAutoresizingMask_(NSViewWidthSizable)
        self.toolbar.addSubview_(self.address)
        self.button('Go',985,45,'navigate:',True)
        self.button('Use selected image',1035,210,'useImage:',True)
        item=NSTabViewItem.alloc().initWithIdentifier_('browser');item.setLabel_('Internet / image browser');item.setView_(self.browserPage);self.tabs.addTabViewItem_(item)
        self.dashboard.loadRequest_(self.request(self.base))
        self.browser.loadRequest_(self.request('https://www.bing.com/images'))
        self.window.center();self.window.makeKeyAndOrderFront_(None);NSApplication.sharedApplication().activateIgnoringOtherApps_(True)
        self.makeMenu()
        if '--self-test' in sys.argv:self.timer=NSTimer.scheduledTimerWithTimeInterval_target_selector_userInfo_repeats_(5,self,'selfTest:',None,False)
    @objc.python_method
    def request(self,url):
        from Foundation import NSURLRequest
        return NSURLRequest.requestWithURL_(NSURL.URLWithString_(url))
    @objc.python_method
    def webview(self,frame,dashboard):
        config=WKWebViewConfiguration.alloc().init();config.setMediaTypesRequiringUserActionForPlayback_(3)
        config.setWebsiteDataStore_(WKWebsiteDataStore.defaultDataStore())
        if dashboard:config.userContentController().addScriptMessageHandler_name_(self,'console')
        else:
            code="document.addEventListener('contextmenu',e=>{let i=e.target.closest('img');if(i)window.__broadcastSelectedImage=i.currentSrc||i.src;},true);"
            config.userContentController().addUserScript_(WKUserScript.alloc().initWithSource_injectionTime_forMainFrameOnly_(code,1,False))
        view=WKWebView.alloc().initWithFrame_configuration_(frame,config)
        view.setAutoresizingMask_(NSViewWidthSizable|NSViewHeightSizable);view.setUIDelegate_(self);view.setNavigationDelegate_(self)
        return view
    @objc.python_method
    def button(self,title,x,width,selector,right=False):
        b=NSButton.alloc().initWithFrame_(((x,10),(width,32)));b.setTitle_(title);b.setBezelStyle_(1);b.setTarget_(self);b.setAction_(selector)
        if right:b.setAutoresizingMask_(1)
        self.toolbar.addSubview_(b)
    @objc.python_method
    def makeMenu(self):
        menu=NSMenu.alloc().init();root=NSMenuItem.alloc().init();menu.addItem_(root)
        appmenu=NSMenu.alloc().init();appmenu.addItemWithTitle_action_keyEquivalent_('Quit Broadcast Console','terminate:','q');root.setSubmenu_(appmenu)
        edit=NSMenuItem.alloc().initWithTitle_action_keyEquivalent_('Edit',None,'');menu.addItem_(edit);em=NSMenu.alloc().initWithTitle_('Edit')
        for name,action,key in [('Undo','undo:','z'),('Cut','cut:','x'),('Copy','copy:','c'),('Paste','paste:','v'),('Select All','selectAll:','a')]:em.addItemWithTitle_action_keyEquivalent_(name,action,key)
        edit.setSubmenu_(em);NSApplication.sharedApplication().setMainMenu_(menu)
    def userContentController_didReceiveScriptMessage_(self,controller,message):
        if message.body()=='browser':self.tabs.selectTabViewItemAtIndex_(1)
    def webView_didFinishNavigation_(self,view,navigation):
        if view is self.browser:self.address.setStringValue_(str(view.URL().absoluteString()))
        elif 'YOUR-PC' in server.settings.get('bridge',''):
            view.evaluateJavaScript_completionHandler_("tab('settings',document.querySelector('nav button[onclick*=settings]'))",None)
    def webView_createWebViewWithConfiguration_forNavigationAction_windowFeatures_(self,view,config,action,features):
        view.loadRequest_(action.request());return None
    def navigate_(self,sender):
        text=self.address.stringValue().strip()
        url=text if text.startswith(('http://','https://')) else 'https://'+text if ' ' not in text and '.' in text else 'https://www.bing.com/images/search?q='+urllib.parse.quote(text)
        self.browser.loadRequest_(self.request(url))
    def back_(self,sender):self.browser.goBack()
    def forward_(self,sender):self.browser.goForward()
    def reload_(self,sender):self.browser.reload()
    def images_(self,sender):self.browser.loadRequest_(self.request('https://www.bing.com/images'))
    def useImage_(self,sender):
        self.browser.evaluateJavaScript_completionHandler_("window.__broadcastSelectedImage || (document.images.length===1?document.images[0].src:null)",self.selectedImage)
    @objc.python_method
    def selectedImage(self,url,error):
        if error or not url:self.alert('Choose an image','Right-click an image in the browser, then click Use selected image.');return
        url=str(url)
        def cookiesReady(cookies):
            host=urllib.parse.urlparse(url).hostname or '';secure=url.startswith('https://')
            cookie='; '.join(str(c.name())+'='+str(c.value()) for c in cookies if (host==str(c.domain()).lstrip('.') or host.endswith('.'+str(c.domain()).lstrip('.'))) and (not c.isSecure() or secure) and (urllib.parse.urlparse(url).path or '/').startswith(str(c.path())))
            def download():
                try:
                    if url.startswith('data:image/'):
                        data=base64.b64decode(url.split(',',1)[1],validate=True)
                    else:
                        if urllib.parse.urlparse(url).scheme not in ('http','https'):raise ValueError('Choose an HTTP image or an image file.')
                        # Session cookies are sent only to this image host, never to a redirect host.
                        class NoRedirect(urllib.request.HTTPRedirectHandler):
                            def redirect_request(self,*args):raise ValueError('Image redirected. Open the final image address and select it again.')
                        req=urllib.request.Request(url,headers={'Cookie':cookie,'User-Agent':'WiiTunarrConsole/1.7'})
                        with urllib.request.build_opener(NoRedirect).open(req,timeout=20) as response:data=response.read(12*1024*1024+1)
                    if len(data)>12*1024*1024:raise ValueError('Choose an image smaller than 12 MB.')
                    with Image.open(io.BytesIO(data)) as im:
                        if im.width*im.height>20000000:raise ValueError('Choose an image smaller than 20 megapixels.')
                        image=ImageOps.exif_transpose(im).convert('RGBA');image.thumbnail((1024,1024));out=io.BytesIO();image.save(out,'PNG')
                    encoded=base64.b64encode(out.getvalue()).decode()
                    AppHelper.callAfter(self.importImage,encoded)
                except Exception as exc:AppHelper.callAfter(self.alert,'Could not import image',str(exc))
            threading.Thread(target=download,daemon=True).start()
        self.browser.configuration().websiteDataStore().httpCookieStore().getAllCookies_(cookiesReady)
    @objc.python_method
    def importImage(self,data):
        self.dashboard.evaluateJavaScript_completionHandler_('receiveBrowserImage('+json.dumps(data)+',"Browser image")',None);self.tabs.selectTabViewItemAtIndex_(0)
    @objc.python_method
    def alert(self,title,message):
        a=NSAlert.alloc().init();a.setMessageText_(title);a.setInformativeText_(message);a.addButtonWithTitle_('OK');a.runModal()
    def webView_runOpenPanelWithParameters_initiatedByFrame_completionHandler_(self,view,params,frame,done):
        panel=NSOpenPanel.openPanel();panel.setCanChooseDirectories_(False);panel.setAllowsMultipleSelection_(params.allowsMultipleSelection());done(panel.URLs() if panel.runModal()==NSModalResponseOK else None)
    def webView_runJavaScriptAlertPanelWithMessage_initiatedByFrame_completionHandler_(self,view,message,frame,done):self.alert('Broadcast Console',message);done()
    def webView_runJavaScriptConfirmPanelWithMessage_initiatedByFrame_completionHandler_(self,view,message,frame,done):
        a=NSAlert.alloc().init();a.setMessageText_(message);a.addButtonWithTitle_('OK');a.addButtonWithTitle_('Cancel');done(a.runModal()==1000)
    def webView_runJavaScriptTextInputPanelWithPrompt_defaultText_initiatedByFrame_completionHandler_(self,view,prompt,text,frame,done):
        a=NSAlert.alloc().init();a.setMessageText_(prompt);field=NSTextField.alloc().initWithFrame_(((0,0),(320,26)));field.setStringValue_(text or '');a.setAccessoryView_(field);a.addButtonWithTitle_('OK');a.addButtonWithTitle_('Cancel');done(field.stringValue() if a.runModal()==1000 else None)
    def selfTest_(self,timer):
        self.testDeadline=time.monotonic()+90
        script="""(async()=>{try{
         await openEditor(document.querySelector('nav button[onclick*=openEditor]'));
         await addText();editor.layers[0].text='Broadcast Console';motionStarter();editor.loopSeconds=4;
         await applyEditor();let distinct=new Set(animationData.frames).size;
         if(distinct<10)throw Error('Animation is static');
         let png=await exportEdited();if(atob(png).slice(1,4)!=='PNG')throw Error('Image export failed');
         window.macCheck={passed:true,duration:!!document.getElementById('broadcastDuration'),monitor:!!document.getElementById('onAirFrame'),fontFamilies:editor.fonts.length,animationFrames:animationData.frames.length,distinctFrames:distinct};
        }catch(e){window.macCheck={passed:false,error:e.message}}})();"""
        self.dashboard.evaluateJavaScript_completionHandler_(script,None)
        self.timer=NSTimer.scheduledTimerWithTimeInterval_target_selector_userInfo_repeats_(1,self,'pollSelfTest:',None,True)
    def pollSelfTest_(self,timer):
        def done(value,error):
            if not value or str(value)=='null':
                if time.monotonic()<self.testDeadline:return
                result={'passed':False,'error':'Native editor smoke test timed out'}
            else:result=json.loads(str(value)) if not error else {'passed':False,'error':str(error)}
            print(json.dumps(result),flush=True);self.http.shutdown();os._exit(0 if result.get('passed') else 1)
        self.dashboard.evaluateJavaScript_completionHandler_('JSON.stringify(window.macCheck||null)',done)
    def applicationShouldTerminateAfterLastWindowClosed_(self,app):return True
    def applicationWillTerminate_(self,notification):self.http.shutdown()

if __name__=='__main__':
    app=NSApplication.sharedApplication();app.setActivationPolicy_(NSApplicationActivationPolicyRegular)
    delegate=ConsoleApp.alloc().init();app.setDelegate_(delegate);AppHelper.runEventLoop()
