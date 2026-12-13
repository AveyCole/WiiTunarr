import relay
import broadcast_audio
import io,os,threading,time,sys,json,urllib.request
from fractions import Fraction
import av
from PIL import Image,ImageDraw,ImageFont,ImageTk,ImageOps
import tkinter as tk
from tkinter import ttk,messagebox,filedialog

SIZE=(896,672)
def png(im):
    buf=io.BytesIO()
    im.save(buf,'PNG')
    return buf.getvalue()
clear=png(Image.new('RGBA',SIZE))
active=None
animation=None
remote_control=None

IMAGE_PANEL=(560,238,840,510)

def load_image(path):
    with Image.open(path) as source:
        return ImageOps.exif_transpose(source).convert('RGBA').copy()

def image_card(picture,size,fit='Fit'):
    if fit not in ('Fit','Fill'):
        raise ValueError('Choose Fit or Fill.')
    background=Image.new('RGBA',size,'#080c17')
    if fit=='Fill':
        resized=ImageOps.fit(picture.convert('RGBA'),size,method=Image.Resampling.LANCZOS)
    else:
        resized=ImageOps.contain(picture.convert('RGBA'),size,method=Image.Resampling.LANCZOS)
    background.alpha_composite(resized,((size[0]-resized.width)//2,(size[1]-resized.height)//2))
    return background

def render_image(picture,fit='Fit'):
    return image_card(picture,SIZE,fit)

def render(text,picture=None):
    if not text.strip():
        raise ValueError('Enter a message.')
    im=Image.new('RGBA',SIZE,'#080c17')
    d=ImageDraw.Draw(im)
    def font(n):
        return ImageFont.truetype(os.path.join(os.environ['WINDIR'],'Fonts','arialbd.ttf'),n)
    def label(y,s,n,color='white',x=448):
        d.text((x,y),s,font=font(n),fill=color,anchor='mm')
    d.rectangle((0,0,896,148),'#b31826')
    label(90,'EMERGENCY BULLETIN',54)
    d.rectangle((0,148,896,155),'white')
    label(194,'LOCAL NETWORK   /   STATION MESSAGE',28,'#ffcd70')
    left,top,right,bottom=(56,238,532,510) if picture is not None else (81,225,815,523)
    width=right-left
    for n in range(56,29,-2):
        lines=[]
        f=font(n)
        for para in text.splitlines():
            row=''
            for word in para.split():
                if f.getlength(word)>width:break
                candidate=(row+' '+word).strip()
                if f.getlength(candidate)>width and row:
                    lines.append(row)
                    row=word
                else:row=candidate
            else:
                lines.append(row)
                continue
            break
        else:
            if len(lines)*(n+9)<=bottom-top:break
    else:raise ValueError('Shorten the message or split long words to fit the TV screen.')
    center=(top+bottom)/2
    for i,line in enumerate(lines):
        label(center+(i-(len(lines)-1)/2)*(n+9),line,n,x=(left+right)/2)
    if picture is not None:
        x,y,r,b=IMAGE_PANEL
        d.rectangle(IMAGE_PANEL,fill='white')
        fitted=image_card(picture,(r-x-12,b-y-12))
        im.alpha_composite(fitted,(x+6,y+6))
    d.rectangle((0,540,896,546),'#de2639')
    label(589,'REGULAR PROGRAMMING INTERRUPTED',30)
    return im

def current_frame():
    picture=active;loop=animation
    if picture and loop:
        return __import__('base64').b64decode(loop['frames'][int(max(0,time.time()-loop['start'])*loop['fps'])%len(loop['frames'])])
    return picture

def feed(proc,read=None):
    # One private, timestamped control stream per tuner. Video carries alpha,
    # mono PCM carries the program audio gain. Neither uses a network port.
    try:
        with proc.stdin as pipe, av.open(pipe,'w',format='nut',options={'flush_packets':'1'}) as mux:
            video=mux.add_stream('png',rate=10)
            video.width,video.height=SIZE
            video.pix_fmt='rgba'
            audio=mux.add_stream('pcm_s16le',rate=48000)
            audio.layout='mono'
            announcement=mux.add_stream('pcm_s16le',rate=48000)
            announcement.layout='mono'
            player=broadcast_audio.Player()
            i=0
            while proc.poll() is None:
                picture=read() if read else current_frame()
                sound=player.chunk((relay.current_audio() if read else broadcast_audio.current) if picture else None,count=4800)
                for stream,data,scale in ((video,picture or clear,10),(audio,(b'\0\0' if picture else b'\xff\x7f')*4800,48000),(announcement,sound,48000)):
                    packet=av.Packet(data)
                    packet.stream=stream
                    packet.time_base=Fraction(1,scale)
                    packet.duration=scale//10
                    packet.pts=packet.dts=i*(scale//10)
                    mux.mux(packet)
                i+=1
    except Exception as e:
        try:proc.wait(timeout=1)
        except Exception:pass
        if proc.poll() is None:
            print('Control stream stopped',e)
            proc.terminate()

def attach(cmd,w,h,demo):
    split=cmd.index('-vf') if demo else cmd.index('-ss')
    end=cmd.index('-r')
    vf=cmd[cmd.index('-vf')+1]
    idx=2 if demo else 1
    audio='1:a' if demo else '0:a'
    graph=(f'[0:v]{vf}[base];[{idx}:v]scale={w}:{h},format=yuva420p[card];'
           f'[base][card]overlay=shortest=1[out];'
           f'[{audio}]aresample=48000:async=1000,aformat=sample_fmts=fltp:channel_layouts=stereo[a];'
           f'[{idx}:a]aformat=sample_fmts=fltp,pan=stereo|c0=c0|c1=c0[g];[a][g]amultiply[muted];'
           f'[{idx}:a:1]aformat=sample_fmts=fltp,pan=stereo|c0=c0|c1=c0[alert];[muted][alert]amix=inputs=2:normalize=0[sound]')
    head=cmd[:split]
    if not demo:
        head[head.index('+genpts+discardcorrupt+nobuffer')]='+genpts+discardcorrupt'
        head[head.index('-i'):head.index('-i')]=['-rw_timeout','15000000']
    return head+['-thread_queue_size','2']+['-f','nut','-analyzeduration','1','-probesize','32','-i','pipe:0']+([] if demo else ['-ss','0.5'])+['-filter_complex',graph,'-map','[out]','-map','[sound]','-fps_mode','cfr']+cmd[end:]

def panel(manager,tunarr,host,port):
    root=tk.Tk()
    root.title('WiiTunarr  |  PC Bridge')
    root.iconbitmap(os.path.join(os.path.dirname(__file__),'wiitunarr.ico'))
    root.minsize(820,760)
    ttk.Style().configure('TButton',padding=7)
    state=tk.Label(root,bg='#143046',fg='white',font=('Segoe UI',12,'bold'),pady=10)
    state.pack(fill='x')
    tabs=ttk.Notebook(root)
    tabs.pack(fill='both',expand=True,padx=12,pady=12)
    watch=ttk.Frame(tabs,padding=12)
    studio=ttk.Frame(tabs,padding=10)
    tabs.add(watch,text='  Now watching  ')
    tabs.add(studio,text='  Broadcast  ')
    ttk.Label(watch,text=f'Wii connection    {host}   /   Port {port}',font=('Segoe UI',13,'bold')).pack(anchor='w')
    ttk.Label(watch,text=f'Wii video    {manager.width} x {manager.height}  /  {manager.fps} fps  /  {manager.vbitrate}').pack(anchor='w',pady=5)
    status=ttk.Label(watch)
    status.pack(anchor='w',pady=10)
    table=ttk.Treeview(watch,columns=('Channel','Connection','Client'),show='headings')
    for col,width in zip(table['columns'],[245,150,275]):
        table.heading(col,text=col)
        table.column(col,width=width)
    table.pack(fill='both',expand=True)
    ttk.Label(watch,text='Shows viewers connected to WiiTunarr, Tunarr and Plex Live TV.').pack(pady=9)
    pictures=ttk.Frame(tabs,padding=10)
    tabs.add(pictures,text='  Image broadcast  ')
    now=ttk.Label(studio)
    now.pack()
    preview=ttk.Label(studio)
    preview.pack(pady=4)
    box=tk.Text(studio,height=3,width=58,font=('Segoe UI',12),wrap='word',undo=True)
    box.insert('1.0','This is a test of the local broadcast system.')
    box.pack(fill='x')
    bulletin_picture=None
    full_picture=None
    use_picture=tk.BooleanVar(value=False)
    picture_fit=tk.StringVar(value='Fit')
    image_options=ttk.Frame(studio)
    image_options.pack(fill='x',pady=5)
    enable_picture=ttk.Checkbutton(image_options,variable=use_picture,text='Include image on the right',command=lambda:refresh())
    enable_picture.pack(side='left')
    bulletin_path=ttk.Label(image_options,text='No image selected')
    bulletin_path.pack(side='left',padx=8)
    def choose_bulletin_picture():
        nonlocal bulletin_picture
        result=pick_picture()
        if result is None:return
        path,picture=result
        bulletin_picture=picture
        bulletin_path.config(text=os.path.basename(path))
        use_picture.set(True)
        refresh()
    browse_bulletin=ttk.Button(image_options,text='Choose image...',command=choose_bulletin_picture)
    browse_bulletin.pack(side='right')
    note=ttk.Label(studio)
    note.pack(pady=3)
    controls=ttk.Frame(studio)
    controls.pack()
    scope=tk.BooleanVar(value=True)
    option=ttk.Checkbutton(root,variable=scope,text='Include local Tunarr and Plex Live TV (requires Tunarr relay)')
    option.pack(pady=(0,8))
    ttk.Label(pictures,text='Interrupt programming with a still image',font=('Segoe UI',13,'bold')).pack(pady=5)
    full_preview=ttk.Label(pictures)
    full_preview.pack(pady=8)
    full_path=ttk.Label(pictures,text='Choose an image to preview it. Nothing is broadcast until you click Broadcast image.')
    full_path.pack(pady=5)
    full_controls=ttk.Frame(pictures)
    full_controls.pack(pady=5)
    def pick_picture():
        path=filedialog.askopenfilename(parent=root,title='Choose a broadcast image',filetypes=[('Images','*.png *.jpg *.jpeg *.webp *.bmp *.gif *.tif *.tiff'),('All files','*.*')])
        if not path:return None
        try:return path,load_image(path)
        except (OSError,ValueError,Image.DecompressionBombError) as exc:
            messagebox.showerror('Cannot open image',str(exc),parent=root)
            return None
    def choose_full_picture():
        nonlocal full_picture
        result=pick_picture()
        if result is None:return
        path,full_picture=result
        full_path.config(text=os.path.basename(path))
        refresh_full()
    browse_full=ttk.Button(full_controls,text='Choose image...',command=choose_full_picture)
    browse_full.pack(side='left',padx=8)
    fit=ttk.Combobox(full_controls,textvariable=picture_fit,values=('Fit','Fill'),state='readonly',width=8)
    fit.pack(side='left',padx=8)
    fit.bind('<<ComboboxSelected>>',lambda event:refresh_full())
    ttk.Label(pictures,text='Fit keeps the whole image. Fill crops the edges to cover the screen.').pack(pady=4)
    full_note=ttk.Label(pictures)
    full_note.pack(pady=5)
    full_buttons=ttk.Frame(pictures)
    full_buttons.pack(pady=7)
    mobile=ttk.Frame(tabs,padding=18)
    tabs.add(mobile,text='  Mobile  ')
    ttk.Label(mobile,text='Android announcement connection',font=('Segoe UI',15,'bold')).pack(anchor='w',pady=10)
    ttk.Label(mobile,text=f'Bridge address: http://{host}:{port}').pack(anchor='w',pady=8)
    ttk.Label(mobile,text='Use this PC\'s Tailscale address instead when you are away from home.').pack(anchor='w')
    ttk.Label(mobile,text='No pairing code is needed on your home network or Tailscale.\nEnter the bridge address in the Android app.\nThe PC bridge must stay running. Preview does not interrupt programming.\nBroadcast sends the announcement; Restore programming ends it.',wraplength=680,justify='left').pack(anchor='w',pady=20)
    sound_tab=ttk.Frame(tabs,padding=18)
    tabs.add(sound_tab,text='  Broadcast sound  ')
    sound_mode=tk.StringVar(value='Silent')
    sound_level=tk.IntVar(value=20)
    sound_repeat=tk.BooleanVar(value=False)
    custom_sound=None
    ttk.Label(sound_tab,text='Optional announcement audio',font=('Segoe UI',15,'bold')).pack(anchor='w',pady=10)
    ttk.Label(sound_tab,text='Program audio stays muted. These options apply to the next text or image broadcast.').pack(anchor='w',pady=8)
    ttk.Combobox(sound_tab,textvariable=sound_mode,values=('Silent','Quiet tone','Custom sound'),state='readonly',width=24).pack(anchor='w',pady=8)
    ttk.Label(sound_tab,text='Volume (default 20%)').pack(anchor='w',pady=8)
    tk.Scale(sound_tab,from_=0,to=100,orient='horizontal',variable=sound_level,length=360).pack(anchor='w')
    ttk.Checkbutton(sound_tab,text='Repeat until programming is restored',variable=sound_repeat).pack(anchor='w',pady=12)
    sound_name=ttk.Label(sound_tab,text='No custom sound selected. Maximum 60 seconds / 8 MB.')
    sound_name.pack(anchor='w',pady=8)
    def choose_sound():
        nonlocal custom_sound
        path=filedialog.askopenfilename(parent=root,title='Choose a broadcast sound',filetypes=[('Audio','*.wav *.mp3 *.m4a *.aac *.flac *.ogg *.aiff')])
        if not path:return
        try:
            if os.path.getsize(path)>8*1024*1024:raise ValueError('Choose a sound smaller than 8 MB.')
            import base64
            with open(path,'rb') as source:custom_sound=base64.b64encode(source.read()).decode()
            sound_mode.set('Custom sound');sound_name.config(text=os.path.basename(path))
        except (OSError,ValueError) as exc:messagebox.showerror('Cannot use sound',str(exc),parent=root)
    ttk.Button(sound_tab,text='Choose custom sound...',command=choose_sound).pack(anchor='w',pady=8)
    def selected_sound():
        mode={'Silent':'silent','Quiet tone':'tone','Custom sound':'custom'}[sound_mode.get()]
        return broadcast_audio.prepare({'mode':mode,'volume':sound_level.get(),'loop':sound_repeat.get(),'data':custom_sound or ''})
    def pulse():
        if active and scope.get():
            try:relay.publish(current_frame(),animation) if animation else relay.publish(active)
            except OSError:state.config(text='Relay unavailable    /    Wii bridge only')
        root.after(1500,pulse)
    root.after(1500,pulse)
    def restore():
        global active
        active=None
        if remote_control is not None:remote_control.clear(notify=False)
        option.config(state='normal')
        try:relay.publish(None)
        except OSError:pass
        state.config(text='WiiTunarr    /    Regular programming',bg='#143046')
        for widget in (box,enable_picture,browse_bulletin,browse_full):widget.config(state='normal')
        fit.config(state='readonly')
        stop.config(state='disabled')
        full_stop.config(state='disabled')
        refresh()
        refresh_full()
    def broadcast(img,kind):
        global active,animation
        target='Wii bridge + Tunarr / Plex Live TV' if scope.get() else 'Wii bridge only'
        if messagebox.askyesno('Interrupt programming?',f'Display this {kind} and mute program audio until restored?\n'+target,default='no',parent=root):
            try:sound=selected_sound()
            except ValueError as exc:
                messagebox.showerror('Cannot use sound',str(exc),parent=root);return
            broadcast_audio.set_current(sound)
            animation=None
            if remote_control:remote_control.animation=None;remote_control.remote_active=False
            active=png(img)
            for widget in (option,box,enable_picture,browse_bulletin,browse_full,fit,go,full_go):widget.config(state='disabled')
            # Publish immediately; the existing heartbeat keeps the relay alive.
            if scope.get():
                try:relay.publish(active)
                except OSError:target='Wii bridge only (relay unavailable)'
            state.config(text='ON AIR    /    '+kind.upper()+'    /    '+target,bg='#b31826')
            stop.config(state='normal')
            full_stop.config(state='normal')
    def start():
        try:
            if use_picture.get() and bulletin_picture is None:raise ValueError('Choose an image or turn off the image panel.')
            broadcast(render(box.get('1.0','end').strip(),bulletin_picture if use_picture.get() else None),'bulletin')
        except ValueError as exc:messagebox.showerror('Cannot broadcast',str(exc),parent=root)
    def start_full():
        if full_picture is None:return
        broadcast(render_image(full_picture,picture_fit.get()),'image')
    go=ttk.Button(controls,text='Broadcast message',command=start)
    go.pack(side='left',padx=12)
    stop=ttk.Button(controls,text='Restore programming',command=restore)
    stop.pack(side='left',padx=12)
    full_go=ttk.Button(full_buttons,text='Broadcast image',command=start_full,state='disabled')
    full_go.pack(side='left',padx=12)
    full_stop=ttk.Button(full_buttons,text='Restore programming',command=restore,state='disabled')
    full_stop.pack(side='left',padx=12)
    for frame in (studio,pictures):ttk.Label(frame,text='Optional alert audio is set in Broadcast sound. Direct Plex library playback is unaffected.').pack(pady=5)
    def refresh(event=None):
        if event and not box.edit_modified():return
        box.edit_modified(False)
        if active:return
        try:
            if use_picture.get() and bulletin_picture is None:raise ValueError('Choose an image or turn off the image panel.')
            img=render(box.get('1.0','end').strip(),bulletin_picture if use_picture.get() else None)
            preview.photo=ImageTk.PhotoImage(img.resize((320,240),Image.Resampling.LANCZOS))
            preview.config(image=preview.photo)
            go.config(state='normal')
            note.config(text='Preview only   /   Program audio will be muted')
        except ValueError as exc:
            go.config(state='disabled')
            preview.config(image='')
            note.config(text=str(exc))
    def refresh_full():
        if active:return
        if full_picture is None:
            full_preview.config(image='')
            full_go.config(state='disabled')
            full_note.config(text='Select an image before broadcasting.')
            return
        img=render_image(full_picture,picture_fit.get())
        full_preview.photo=ImageTk.PhotoImage(img.resize((400,300),Image.Resampling.LANCZOS))
        full_preview.config(image=full_preview.photo)
        full_go.config(state='normal')
        full_note.config(text='Preview only   /   No bulletin text or banner')
    box.bind('<<Modified>>',refresh)
    restore()
    def poll():
        ready=False
        try:
            if tunarr.demo:channels=[]
            else:
                with urllib.request.urlopen(tunarr.base_url.rstrip('/')+'/api/channels',timeout=3) as response:
                    channels=json.load(response)
            names={c['id']:f"{c['number']}   {c['name']}" for c in channels}
            rows=[]
            for c in channels:
                for session in c.get('sessions',[]):
                    for link in session.get('connections',[]):
                        if str(link.get('userAgent','')).startswith('WiiTunarrBridge/'):continue
                        rows.append((names[c['id']],'Tunarr / '+session['type'],str(link.get('ip',''))+'  '+str(link.get('userAgent',''))[:48]))
            if not tunarr.demo:
                try:
                    with urllib.request.urlopen('http://127.0.0.1:8000/api/ffmpeg-settings',timeout=2) as settings:
                        ready=json.load(settings)['ffmpegExecutablePath'].lower().endswith(('tunarrrelay.exe','tunarrrelaynative.exe','tunarrrelaysound.exe','tunarrrelayanimated.exe'))
                except Exception:pass
            msg='Demo mode' if tunarr.demo else 'Tunarr connected'
        except Exception:
            names,rows,msg={},[],'Tunarr readout unavailable'
        with manager._lock:
            local=[(getattr(p,'channel_id','Tuning...'),ip) for ip,p in manager._active_by_client.items() if p.poll() is None]
        rows=[(names.get(key,key),'Wii',ip) for key,ip in local]+rows
        def display():
            if not active:
                option.config(text="Include local Tunarr + Plex Live TV   /   "+("Relay configured" if ready else "Relay unavailable"))
                option.config(state="normal" if ready else "disabled")
                if not ready:scope.set(False)
            status.config(text=f'{msg}    /    {len(local)} bridge clients    /    Updated '+time.strftime('%H:%M:%S'))
            now.config(text='Bridge   /   '+(', '.join(names.get(key,key) for key,_ in local)[:75] or 'No active viewers'))
            if rows!=getattr(table,'previous',None):
                table.delete(*table.get_children())
                for row in rows:table.insert('','end',values=row)
                table.previous=rows
            root.after(3000,launch)
        root.after(0,display)
    def launch():threading.Thread(target=poll,daemon=True).start()
    import pystray,queue
    events=queue.SimpleQueue()
    def show():
        root.deiconify()
        root.state('normal')
        root.lift()
        root.focus_force()
    def quit_bridge():
        show()
        if messagebox.askyesno('Exit WiiTunarr?', 'Exit the bridge and stop playback, active bulletins and the marathon scheduler?',default='no'):
            root.destroy()
    def hide():
        if icon.visible and worker.is_alive():
            root.withdraw()
        else:
            root.iconify()
    def minimized(event):
        if event.widget is root and root.state()=='iconic' and icon.visible:
            root.after_idle(lambda: hide() if root.state()=='iconic' else None)
    def pump():
        if remote_control is not None:
            event=None
            while not remote_control.events.empty():event=remote_control.events.get()
            if event=='restore':restore()
            elif event=='active':
                scope.set(remote_control.scope_all)
                for widget in (option,box,enable_picture,browse_bulletin,browse_full,fit,go,full_go):widget.config(state='disabled')
                stop.config(state='normal')
                full_stop.config(state='normal')
                state.config(text='ON AIR    /    MOBILE '+remote_control.mode.upper(),bg='#b31826')
                if active:
                    with Image.open(io.BytesIO(active)) as remote_image:
                        target_preview=full_preview if remote_control.mode=='image' else preview
                        target_size=(400,300) if remote_control.mode=='image' else (320,240)
                        target_preview.photo=ImageTk.PhotoImage(remote_image.resize(target_size,Image.Resampling.LANCZOS))
                        target_preview.config(image=target_preview.photo)
        if not worker.is_alive() and root.state()=='withdrawn':
            show()
        while not events.empty():
            action=events.get()
            if action=='exit':
                quit_bridge()
                if not root.winfo_exists():return
            else:show()
        if icon.visible:
            title='WiiTunarr | '+('ON AIR' if active else 'Bridge running')
            if icon.title!=title:icon.title=title
        root.after(200,pump)
    icon=pystray.Icon('WiiTunarrBridge',load_image(os.path.join(os.path.dirname(__file__),'wiitunarr.ico')),
        'WiiTunarr | Bridge running',pystray.Menu(
        pystray.MenuItem('Open WiiTunarr',lambda:events.put('show'),default=True),
        pystray.Menu.SEPARATOR,
        pystray.MenuItem('Exit bridge',lambda:events.put('exit'))))
    worker=threading.Thread(target=icon.run,daemon=True)
    worker.start()
    root.bind('<Unmap>',minimized)
    root.protocol('WM_DELETE_WINDOW',hide)
    menu=tk.Menu(root)
    filemenu=tk.Menu(menu,tearoff=False)
    filemenu.add_command(label='Minimize to tray',command=hide)
    filemenu.add_command(label='Exit bridge',command=quit_bridge)
    menu.add_cascade(label='Bridge',menu=filemenu)
    root.config(menu=menu)
    root.after(200,pump)
    root.after(10,launch)
    try:root.mainloop()
    finally:
        icon.stop()
        worker.join(2)
        if active and scope.get():relay.publish(None)

