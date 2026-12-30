#define ART (112*168*2)
extern void shelf_cover(u8*,int,int);
extern int shelf_get(AppConfig*,const char*,char*,int,char*);
static struct {char id[24];int page,pos;} trail[5]={{"root",0,0}};
static struct {char id[24],type[16],title[330],desc[330];} card[4];
static AppConfig server;
static u8 covers[4][ART] __attribute__((aligned(32)));
static char response[160000],heading[330],localip[32],stream[64];
static int depth,total,ncards,connected,watching,paused,offset,overlay;
static char failure[80];
static int field(char **p,char delim,char *dest,size_t cap){
 char *q=strchr(*p,delim);
 if(!q||q-*p>=(int)cap)return 0;
 memcpy(dest,*p,q-*p);dest[q-*p]=0;*p=q+1;return 1;
}
static int sort_mode;
static const char *sort_names[]={"Name A-Z","Name Z-A","Newest added","Oldest added","Release newest","Release oldest"};
#include "cache.inc"
#include "search.inc"
static u64 next_at;
static int audio_selected=-1,audio_menu,audio_count,audio_cursor;
static int audio_ids[25];
static char audio_labels[25][90],audio_error[80];
static int keep_on,save_failed,next_failed;
static void start_movie(void){
 next_at=0;next_failed=0;
 if(audio_selected<0)snprintf(stream,sizeof stream,"%s-%d",card[trail[depth].pos].id,offset);
 else snprintf(stream,sizeof stream,"%s-%d-a%d",card[trail[depth].pos].id,offset,audio_selected);
 player_tune(&server,stream,-1);
 overlay=125;
}
static int position(PlayerStatus *s){
 return offset+(!paused&&!strcmp(s->channel_id,stream)?s->frames_decoded/25:0);
}
static int play_next(const char *link){
 char show[21],season[21],episode[21];
 unsigned si,ei;
 if(sscanf(link,"%20[0-9a-f] %u %20[0-9a-f] %u %20[0-9a-f]",show,&si,season,&ei,episode)!=5
    ||si>160000||ei>160000||!strcmp(episode,card[trail[depth].pos].id))return 0;
 // Keep a valid Back destination, even if playback began via search.
 typeof(trail) prior;memcpy(prior,trail,sizeof trail);
 int olddepth=depth;
 int cross=strcmp(trail[depth].id,season)!=0;
 if(cross && depth>1 && !strcmp(trail[depth-1].id,show)){
  trail[depth-1].page=si/4;trail[depth-1].pos=si%4;
 }
 strcpy(trail[depth].id,season);trail[depth].page=ei/4;trail[depth].pos=ei%4;
 browse(0);
 if(!connected||ei%4>=(unsigned)ncards||strcmp(card[ei%4].id,episode)||strcmp(card[ei%4].type,"EPISODE")){
  memcpy(trail,prior,sizeof trail);depth=olddepth;browse(0);return 0;
 }
 offset=paused=0;audio_selected=-1;start_movie();return 1;
}
static void open_audio(void){
 audio_menu=1;audio_count=audio_cursor=0;audio_error[0]=0;
 char path[64],reply[4096],ip[32];AppConfig remote={0};
 snprintf(path,sizeof path,"audio/%s",card[trail[depth].pos].id);
 int n=shelf_get(&remote,path,reply,sizeof reply,ip);
 char *body=n>0?strstr(reply,"\r\n\r\n"):NULL;
 if(!body||strncmp(reply,"HTTP/1.0 200 ",13)){snprintf(audio_error,sizeof audio_error,"Audio list unavailable - B Back");return;}
 char *line=body+4;
 while(audio_count<25&&*line){char *tab=strchr(line,'\t'),*end=strchr(line,'\n');if(!tab||!end||tab>end)break;
  *tab=0;*end=0;audio_ids[audio_count]=atoi(line);
  snprintf(audio_labels[audio_count],90,"%.89s",tab+1);
  if(audio_ids[audio_count]==audio_selected)audio_cursor=audio_count;
  audio_count++;line=end+1;
 }
}
static void library_input(InputState in,AppConfig *cfg){
 keep_on=cfg->keep_playing;
 int *pos=&trail[depth].pos,*page=&trail[depth].page;
 if(watching){
  if(audio_menu){
   if(in.back){audio_menu=0;return;}
   if(in.up&&audio_cursor>0)audio_cursor--;
   if(in.down&&audio_cursor+1<audio_count)audio_cursor++;
   if(in.ok&&aiming){int first=audio_cursor/7*7;int row=(py-123)/35;if(py>=123&&row>=0&&row<7&&first+row<audio_count)audio_cursor=first+row;else in.ok=false;}
   if(in.ok&&audio_count){PlayerStatus st;player_get_status(&st);offset=position(&st);audio_selected=audio_ids[audio_cursor];audio_menu=0;if(!paused)start_movie();}
   return;
  }
  if(in.down){open_audio();return;}
  if(in.back){player_stop();watching=paused=0;next_at=0;return;}
  int episode=!strcmp(card[*pos].type,"EPISODE");
  if(in.up&&episode){
   cfg->keep_playing=!cfg->keep_playing;
   keep_on=cfg->keep_playing;save_failed=!config_save(cfg);
   next_at=0;overlay=180;return;
  }
  PlayerStatus end;player_get_status(&end);
  if(!paused&&end.state==PLAYER_FINISHED&&!strcmp(end.channel_id,stream)){
   if(episode&&keep_on&&end.next_item[0]&&!next_failed){
    if(!next_at)next_at=gettime()+millisecs_to_ticks(5000);
    if(in.ok||gettime()>=next_at){
     next_at=0;
     if(!play_next(end.next_item))next_failed=1;
    }
   }else if(in.ok){offset=0;start_movie();}
   return;
  }
  if(in.aspect)overlay=180;
  if(in.ok||in.left||in.right||in.ch_up||in.ch_down){
   PlayerStatus st;player_get_status(&st);
   offset=position(&st)+30*(in.right-in.left)+300*(in.ch_up-in.ch_down);
   if(offset<0)offset=0;
   if(in.ok)paused=!paused;
   if(paused)player_stop();else start_movie();
  }
  return;
 }
 unsigned section=(unsigned)strtoul(trail[depth].id,NULL,16);
 if(connected&&(section==1||section==2)&&(in.up||(in.ok&&hit(36,392,410,22)))){
  sort_mode=(sort_mode+1)%6;*pos=*page=0;browse(0);return;
 }
 if(connected&&(in.settings||(in.ok&&hit(381,21,105,40)))){
  searching=prepare=1;keyfocus=resultfocus=first=choice=0;query[0]=0;return;
 }
 if(connected&&in.ok&&hit(480,284,128,24)){
  if(px<544)in.ch_down=true;else in.ch_up=true;
  in.ok=false;
 }
 if(connected&&aiming){
  int target=-1;
  for(int i=0;i<ncards;i++)if(hit((640-ncards*144)/2+i*144,65,144,216))target=i;
  if(target>=0)*pos=target;else in.ok=false;
 }
 if(flick>0)in.ch_up=true;
 if(flick<0)in.ch_down=true;
 if(!connected||in.aspect){
  if(in.ok||in.aspect){depth=0;trail[0].pos=trail[0].page=0;browse(1);}
 }else if(in.back&&depth){depth--;browse(0);}
 else if(ncards){
  if(in.ok){
   if(!strcmp(card[*pos].type,"MOVIE")||!strcmp(card[*pos].type,"EPISODE")){
    watching=1;offset=paused=0;audio_selected=-1;audio_menu=0;start_movie();
   }else if(depth<4){
    strcpy(trail[depth+1].id,card[*pos].id);
    depth++;trail[depth].pos=trail[depth].page=0;browse(0);
   }
  }else if((in.ch_up||in.down||(in.right&&*pos==ncards-1))&&(*page+1)*4<total){
   (*page)++;*pos=0;browse(0);
  }else if((in.ch_down||in.up||(in.left&&!*pos))&&*page){
   (*page)--;*pos=in.left?3:0;browse(0);
  }else if(in.left&&*pos)(*pos)--;
  else if(in.right&&*pos+1<ncards)(*pos)++;
 }
}
static void library_draw(void){
 int sel=trail[depth].pos;
 char msg[96];
 GXColor gold=RGBA(255,183,45,255),soft=RGBA(191,204,218,255);
 gfx_grad_rect(0,0,640,480,RGBA(36,43,55,255),RGBA(10,14,21,255));
 if(searching){search_draw();return;}
 if(watching){
  if(audio_menu){
   gfx_text(38,65,1.8,gold,"AUDIO TRACK");
   gfx_text(38,95,1.08,soft,"Up/Down select    A Apply    B Cancel");
   if(audio_error[0])gfx_text(38,150,1.1,COL_WHITE,audio_error);
   int first=audio_cursor/7*7;
   for(int i=first;i<audio_count&&i<first+7;i++){
    int y=123+(i-first)*35;
    if(i==audio_cursor)gfx_fill_rect(32,y-5,576,31,RGBA(52,65,84,255));
    gfx_text_clipped(40,y,556,1.15,i==audio_cursor?gold:COL_WHITE,audio_labels[i]);
   }
   return;
  }
  PlayerStatus st;player_get_status(&st);
  int t=position(&st);
  int video=!paused&&player_draw_video(0,0,640,480);
  if(!video||overlay){
   if(overlay)overlay--;
   gfx_fill_rect(0,348,640,132,RGBA(9,14,21,234));
   gfx_text_clipped(38,369,564,1.65,gold,card[sel].title);
   snprintf(msg,sizeof msg,"%02d:%02d  %.48s",t/60,t%60,paused?"Paused":video?"Playing":st.state==PLAYER_ERROR?st.status_text:"Starting video...");
   if(!paused&&st.state==PLAYER_FINISHED&&!strcmp(st.channel_id,stream)){
    if(next_at){
     u64 now=gettime();int left=now<next_at?(int)((ticks_to_millisecs(next_at-now)+999)/1000):0;
     snprintf(msg,sizeof msg,"Next episode in %ds    A Play now    B Stop",left);
    }else snprintf(msg,sizeof msg,"%s",next_failed?"Refresh library to continue   B Back":"Finished    A Replay    B Back");
   }
   gfx_text(38,398,1.22,COL_WHITE,msg);
   if(!strcmp(card[sel].type,"EPISODE")){
    snprintf(msg,sizeof msg,"Keep Playing %s%s",keep_on?"ON":"OFF",save_failed?" (unsaved)":"");
    gfx_text(38,419,1.12,keep_on?gold:COL_WHITE,msg);
   }
   if(!next_at)gfx_text(38,439,1.04,soft,"A Pause     B Back     L/R Seek     1 Menu");
  }
  return;
 }
 gfx_text(36,32,1.7,gold,"ON DEMAND");
 gfx_text_clipped(176,34,200,1.38,COL_WHITE,connected?heading:"WiiFlix");
 if(!connected){
  if(refresh||(busy&&job==1)){
   snprintf(msg,sizeof msg,"Saving titles to SD   %d%%",__atomic_load_n(&progress,__ATOMIC_ACQUIRE));
   gfx_text(44,215,1.45,gold,msg);return;
  }
  gfx_text(40,162,1.5,COL_WHITE,failure);
  gfx_text(40,202,1.3,soft,"On Demand uses your configured bridge");
  gfx_text(40,235,1.5,gold,localip);
  gfx_text(40,427,1.25,soft,"A Reconnect     B Live TV     1 Menu");
  return;
 }
 gfx_fill_rect(381,22,105,35,hit(381,21,105,40)?gold:RGBA(52,65,84,255));
 gfx_text(391,34,1.15,hit(381,21,105,40)?RGBA(12,18,26,255):COL_WHITE,"1 Menu");
 snprintf(msg,sizeof msg,"%d / %d",ncards?trail[depth].page*4+sel+1:0,total);
 gfx_text(495,35,1.12,soft,msg);
 for(int i=0;i<ncards;i++){
  int x=(640-ncards*144)/2+16+i*144;
  gfx_fill_rect(x+3,83,114,170,RGBA(0,0,0,160));
  if(visible)shelf_cover(covers[i],x,76);
  else{
   gfx_grad_rect(x,76,112,168,RGBA(55,72,95,255),RGBA(21,32,49,255));
   gfx_text_wrapped(x+8,117,96,6,1.11,COL_WHITE,card[i].title);
  }
  if(i==sel)gfx_outline_rect(x-6,70,124,180,4,gold);
  gfx_text_clipped(x,260,118,1.05,i==sel?gold:soft,card[i].title);
 }
 if(ncards){
  gfx_text(38,291,1.1,gold,card[sel].type);
  if(busy&&job==1&&__atomic_load_n(&progress,__ATOMIC_ACQUIRE)>0){
   snprintf(msg,sizeof msg,"Library %d%%",__atomic_load_n(&progress,__ATOMIC_ACQUIRE));
   gfx_text(162,291,1.04,soft,msg);
  }else if(!visible){
   gfx_text(162,291,1.04,soft,attempted&&!busy?"Covers unavailable":"Loading covers...");
  }
  if(total>4){
   for(int d=0;d<2;d++){
    int x=480+d*64;
    gfx_fill_rect(x,284,58,24,hit(x,284,58,24)?gold:RGBA(52,65,84,255));
    gfx_text(x+9,291,1.03,hit(x,284,58,24)?RGBA(10,17,24,255):COL_WHITE,d?"Next":"Prev");
   }
  }
  gfx_text_clipped(38,312,562,1.7,COL_WHITE,card[sel].title);
  gfx_text_wrapped(38,341,560,3,1.18,soft,card[sel].desc);
 }else gfx_text(40,200,1.25,soft,"No Plex titles here. Press 2 to refresh.");
 unsigned section=(unsigned)strtoul(trail[depth].id,NULL,16);
 if(section==1||section==2){snprintf(msg,sizeof msg,"Up Sort: %s",sort_names[sort_mode]);gfx_fill_rect(36,392,410,22,RGBA(52,65,84,255));gfx_text(42,397,1.02,gold,msg);}
 gfx_fill_rect(36,413,568,1,RGBA(90,101,114,255));
 gfx_text(38,432,1.08,soft,depth?"A Open     B Back     +/- Page     1 Menu":"A Open     B Live TV     1 Menu");
}
