static int px,py,pointing,flick,aiming;
static int anchorx,anchory,suspended;
static void release_aim(void){
 if(pointing){anchorx=px;anchory=py;suspended=1;aiming=0;}
}
static void aim_read(InputState *in){
 ir_t ir={0};gforce_t g={0};
 WPAD_IR(0,&ir);WPAD_GForce(0,&g);
 static int cooldown,neutral;
 pointing=ir.valid&&ir.x>=0&&ir.x<640&&ir.y>=0&&ir.y<480;
 if(pointing){
  px=(int)ir.x;py=(int)ir.y;
  if(in->left||in->right||in->up||in->down||in->ch_up||in->ch_down){
   anchorx=px;anchory=py;suspended=1;
  }else if(abs(px-anchorx)>18||abs(py-anchory)>18)suspended=0;
 }else suspended=0;
 aiming=pointing&&!suspended;
 flick=0;
 if(cooldown)cooldown--;
 if(g.x>-.50f&&g.x<.50f){if(neutral<12)neutral++;}
 else if((g.x>1.55f||g.x< -1.55f)&&neutral>=8&&!cooldown&&!in->ok&&!in->back){
  flick=g.x>0?1:-1;cooldown=42;neutral=0;
 }
}
static int hit(int x,int y,int w,int h){
 return aiming&&px>=x&&py>=y&&px<x+w&&py<y+h;
}
static void draw_cursor(void){
 if(!aiming)return;
 for(int j=0;j<19;j++){
  int width=j<14?j*4/5+2:5;
  int pos=j<14?0:(j-14)/2+5;
  gfx_fill_rect(px+pos,py+j,width+2,1,RGBA(7,12,20,255));
  if(j>0&&j<18)gfx_fill_rect(px+pos+1,py+j,width,1,COL_WHITE);
 }
 gfx_fill_rect(px+2,py+6,3,5,COL_GOLD);
}
static void guide_pointer(AppState *app,InputState *in){
 if(!app->guide.loaded||!app->guide.channel_count)return;
 if(in->ok&&hit(34,224,132,24)){
  flick=px<100?-1:1;in->ok=false;
 }
 if(flick){
  int top=app->scroll_ch+flick*GRID_VISIBLE_ROWS;
  int last=app->guide.channel_count-GRID_VISIBLE_ROWS;
  if(top>last)top=last;
  if(top<0)top=0;
  app->sel_ch=app->scroll_ch=top;
 }
 if(hit(398,60,208,156)&&in->ok){
  in->ok=false;in->back=true;return;
 }
 if(hit(34,250,572,175)){
  int row=app->scroll_ch+(py-250)/35;
  if(row<app->guide.channel_count){
   app->sel_ch=row;
   following_now=px<168;
   app->sel_time=following_now?guide_current_unix_time(&app->guide):app->grid_start_time+(px-168)*GRID_WINDOW_SECS/438;
   return;
  }
 }
 if(aiming&&in->ok)in->ok=false;
}
