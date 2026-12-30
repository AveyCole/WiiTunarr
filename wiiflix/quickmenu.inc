/* Modal controls. Focus is owned by the menu until an action or cancel. */
enum QuickAction {Q_SORT,Q_FIND,Q_REFRESH,Q_INPUT,Q_SETUP,Q_GUIDE,Q_INFO,
 Q_MUTE,Q_ASPECT,Q_PLAY,Q_AUDIO,Q_KEEP,Q_STOP,Q_SYNC,Q_COVER,Q_OPTION,
 Q_SORT_VALUE=32,Q_SOURCE=48};
static struct {int panel,row,parent,count;const char *title,*label[8];int action[8];} qm;
static int quick_source=-1;
static void quick_add(const char *label,int action){
 if(qm.count<8){qm.label[qm.count]=label;qm.action[qm.count++]=action;}
}
static void quick_list(AppState *app){
 qm.count=0;
 if(qm.panel==2){
  qm.title="SORT BY";
  for(int i=0;i<6;i++)quick_add(sort_names[i],Q_SORT_VALUE+i);
 }else if(qm.panel==3){
  qm.title="CHOOSE INPUT";
  quick_add("Live TV",Q_SOURCE);quick_add("On Demand",Q_SOURCE+3);
 }else if(qm.panel==4){
  qm.title="AUDIO TIMING";
  quick_add("Earlier by 50 ms",Q_SYNC);quick_add("Later by 50 ms",Q_SYNC+64);
 }else if(video1==3&&watching){
  qm.title="NOW PLAYING";
  quick_add(paused?"Resume":"Play / pause",Q_PLAY);
  quick_add("Audio tracks",Q_AUDIO);
  if(!strcmp(card[trail[depth].pos].type,"EPISODE"))
   quick_add(app->cfg.keep_playing?"Keep playing     On":"Keep playing     Off",Q_KEEP);
  quick_add("Show playback details",Q_INFO);
  quick_add("Stop and return",Q_STOP);
 }else if(video1==3){
  qm.title="ON DEMAND";
  unsigned key=(unsigned)strtoul(trail[depth].id,NULL,16);
  if(connected&&(key==1||key==2))quick_add("Sort by",Q_SORT);
  if(connected)quick_add("Search library",Q_FIND);
  quick_add("Refresh library",Q_REFRESH);
 }else if(!video1){
  qm.title="LIVE TV";
  if(app->view==VIEW_FULLSCREEN){
   quick_add("Channel guide",Q_GUIDE);quick_add("Program details",Q_INFO);
   quick_add("Audio timing",Q_SYNC+32);
  }else if(app->tuned_ch>=0)quick_add("Return to channel",Q_GUIDE);
  quick_add(player_is_muted()?"Unmute":"Mute",Q_MUTE);
  quick_add("Picture mode",Q_ASPECT);
  quick_add("Settings",Q_SETUP);
 }else{
  qm.title=video1==1?"GAMECUBE":"WII";
  quick_add("Scan discs",Q_REFRESH);quick_add("Download cover",Q_COVER);
  quick_add(video1==1?"Rotate cover":"Change loader",Q_OPTION);
 }
 if(qm.panel==1)quick_add("Switch input",Q_INPUT);
 if(qm.row>=qm.count)qm.row=0;
}
static int quick_top(void){return (480-(92+qm.count*40))/2;}
static int quick_handle(AppState *app,InputState *in){
 if(in->input){qm.panel=0;return 0;}
 if(!qm.panel){
  if((!video1&&app->view==VIEW_SETTINGS)||(video1==3&&(searching||audio_menu)))return 0;
  if(!in->settings&&!(video1==3&&!watching&&in->ok&&hit(381,21,105,40)))return 0;
  qm.panel=1;qm.row=0;quick_list(app);release_aim();next_at=0;return 1;
 }
 quick_list(app);
 if(in->settings||in->back){
  if(in->back&&qm.panel!=1){qm.panel=1;qm.row=qm.parent;quick_list(app);}
  else qm.panel=0;
  release_aim();return 1;
 }
 if(in->up||in->down)qm.row=(qm.row+qm.count+in->down-in->up)%qm.count;
 if(aiming){
  int y=quick_top()+48;
  if(hit(150,y,340,qm.count*40))qm.row=(py-y)/40;
  else if(in->ok){qm.panel=0;release_aim();return 1;}
 }
 if(!in->ok)return 1;
 int a=qm.action[qm.row];
 release_aim();flick=0;
 if(a==Q_SORT||a==Q_INPUT||a==Q_SYNC+32){
  qm.parent=qm.row;qm.panel=a==Q_SORT?2:a==Q_INPUT?3:4;
  qm.row=a==Q_SORT?sort_mode:0;quick_list(app);return 1;
 }
 qm.panel=0;memset(in,0,sizeof *in);
 if(a>=Q_SORT_VALUE&&a<Q_SORT_VALUE+6){
  sort_mode=a-Q_SORT_VALUE;trail[depth].pos=trail[depth].page=0;browse(0);return 1;
 }
 if(a==Q_SOURCE||a==Q_SOURCE+3){
  if(a-Q_SOURCE==video1)return 1;
  quick_source=a-Q_SOURCE;in->input=true;return 0;
 }
 switch(a){
 case Q_FIND:case Q_SETUP:in->settings=true;break;
 case Q_AUDIO:case Q_COVER:in->down=true;break;
 case Q_KEEP:case Q_OPTION:in->up=true;break;
 case Q_REFRESH:case Q_ASPECT:in->aspect=true;break;
 case Q_PLAY:in->ok=true;break;
 case Q_INFO:if(video1)in->aspect=true;else {app->osd_frames=300;return 1;}break;
 case Q_STOP:case Q_GUIDE:in->back=true;break;
 case Q_MUTE:in->mute=true;break;
 case Q_SYNC:in->left=true;break;
 case Q_SYNC+64:in->right=true;break;
 default:return 1;
 }
 return 0;
}
static void quick_box(int x,int y,int w,int h,int r,GXColor c){
 gfx_fill_rect(x,y+r,w,h-2*r,c);
 for(int j=0;j<r;j++){
  int dx=0,dy=r-j-1;
  while((r-dx)*(r-dx)+dy*dy>r*r)dx++;
  gfx_fill_rect(x+dx,y+j,w-2*dx,1,c);
  gfx_fill_rect(x+dx,y+h-1-j,w-2*dx,1,c);
 }
}
static void quick_draw(void){
 int y=quick_top(),h=92+qm.count*40;
 GXColor ink=RGBA(17,26,40,255),accent=RGBA(255,196,76,248);
 quick_box(137,y+5,366,h,20,RGBA(0,0,0,72));
 quick_box(137,y,366,h,20,RGBA(15,26,44,218));
 gfx_text(161,y+19,1.32,accent,qm.title);
 gfx_fill_rect(160,y+40,320,1,RGBA(177,207,235,80));
 for(int i=0;i<qm.count;i++){
  int top=y+48+i*40,a=qm.action[i],focus=i==qm.row;
  if(focus)quick_box(150,top,340,36,10,accent);
  GXColor fg=focus?ink:COL_WHITE;
  gfx_text_clipped(165,top+11,278,1.32,fg,qm.label[i]);
  if(a==Q_SORT||a==Q_INPUT||a==Q_SYNC+32)gfx_text(463,top+10,1.4,fg,">");
  if(a==Q_SORT_VALUE+sort_mode||a==Q_SOURCE+video1)quick_box(463,top+13,10,10,5,focus?ink:accent);
 }
 gfx_text(162,y+h-29,1.04,COL_SOFT,qm.panel==1?"A  Select          B  Close":"A  Select          B  Back");
}
