#include <ctype.h>
typedef struct {u32 record,slot;char title[92];} SearchItem;
static SearchItem *names;
static u32 *hits,search_version;
static int searching,name_count,found,first,keyfocus,resultfocus,choice,prepare;
static char query[32];
static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
static void search_release(void){
 free(names);free(hits);names=NULL;hits=NULL;search_version=0;
 searching=prepare=name_count=found=0;
}
static void normalize(const char *in,char *out){
 while(*in){
  unsigned char ch=*in++;
  if(isalnum(ch))*out++=toupper(ch);
 }
 *out=0;
}
static void find_matches(void){
 char q[32],s[96];normalize(query,q);found=first=choice=0;
 for(int i=0;i<name_count;i++){
  normalize(names[i].title,s);
  if(!q[0]||strstr(s,q))hits[found++]=i;
 }
}
static int prepare_search(void){
 if(names&&name_count&&search_version==idx.version)return 1;
 free(names);free(hits);name_count=0;
 names=calloc(idx.entries*4,sizeof(SearchItem));
 hits=malloc(idx.entries*4*sizeof(u32));
 if(!names||!hits){free(names);free(hits);names=NULL;hits=NULL;return 0;}
 FILE *f=fopen(CACHE "/search.bin","rb");
 u32 h[2];
 if(f){
  if(fread(h,8,1,f)==1&&h[0]==idx.version&&h[1]<=4*idx.entries&&fread(names,100,h[1],f)==h[1]){
   name_count=h[1];
   for(int i=0;i<name_count;i++){
    names[i].title[91]=0;
    if(names[i].record>=idx.entries||names[i].slot>3){name_count=0;break;}
   }
  }
  fclose(f);
 }
 if(!name_count){
  f=fopen(INDEX,"rb");
  if(!f)return 0;
  fseek(f,16+20*idx.entries,SEEK_SET);
  for(u32 i=0;i<idx.entries;i++){
   Record *r=table+i;
   if(r->length>=sizeof textpage||fread(textpage,1,r->length,f)!=r->length){fclose(f);return 0;}
   if(r->parent>=0x70000000)continue;
   textpage[r->length]=0;
   char *line=strchr(textpage,'\n');
   for(int j=0;j<4&&line&&line[1];j++){
    char *type=strchr(line+1,'\t');if(!type)break;
    char *title=strchr(type+1,'\t');if(!title)break;
    char *end=strchr(title+1,'\t');if(!end)break;
    line=strchr(end+1,'\n');
    *title++=0;*end=0;
    if(!strcmp(type+1,"LIBRARY")||!strcmp(type+1,"SEASON"))continue;
    SearchItem *item=&names[name_count++];
    item->record=i;item->slot=j;
    snprintf(item->title,92,"%.91s",title);
   }
  }
  fclose(f);
 }
 search_version=idx.version;
 return name_count>0;
}
static void select_result(int row){
 if(row<0||first+row>=found)return;
 SearchItem *item=&names[hits[first+row]];
 Record *r=table+item->record;
 depth=1;
 snprintf(trail[1].id,sizeof trail[1].id,"%020x",(unsigned)r->parent);
 trail[1].page=r->page;trail[1].pos=item->slot;
 release_aim();browse(0);searching=0;
}
static void search_input(InputState in){
 if(in.back||in.settings){searching=0;return;}
 if(prepare<0)return;
 if(prepare||search_version!=idx.version){
  prepare=0;
  if(!prepare_search()){prepare=-1;return;}
  find_matches();
 }
 if(in.ch_up||flick>0){if(first+7<found)first+=7;choice=0;}
 if(in.ch_down||flick<0){first=first>=7?first-7:0;choice=0;}
 if(hit(34,104,252,294)){
  int col=(px-34)/42,row=(py-104)/42;
  keyfocus=row==6?36+col/2:6*row+col;resultfocus=0;
 }else if(hit(298,104,308,294)){
  int r=(py-104)/42;
  if(first+r<found){choice=r;resultfocus=1;}
  else in.ok=false;
 }else if(aiming&&in.ok){
  if(hit(512,30,96,48))searching=0;
  return;
 }
 if(resultfocus){
  if(in.left){resultfocus=0;return;}
  if(in.up){if(choice)choice--;else if(first)first--;}
  if(in.down&&first+choice+1<found){if(choice<6)choice++;else first++;}
  if(in.ok)select_result(choice);
  return;
 }
 int row=keyfocus<36?keyfocus/6:6;
 int col=keyfocus<36?keyfocus%6:(keyfocus-36)*2;
 if(in.right){
  if(col+(row==6?2:1)>=6){if(found)resultfocus=1;return;}
  keyfocus++;
 }
 if(in.left&&col)keyfocus--;
 if(in.up)keyfocus=row?6*(row-1)+col:36+col/2;
 if(in.down)keyfocus=row==6?col:row==5?36+col/2:keyfocus+6;
 if(!in.ok)return;
 int n=strlen(query);
 if(keyfocus==38)query[0]=0;
 else if(keyfocus==37){if(n)query[n-1]=0;}
 else if(n<30){query[n]=keyfocus==36?' ':alphabet[keyfocus];query[n+1]=0;}
 find_matches();
}
static void search_draw(void){
 GXColor panel=RGBA(37,51,70,255),ink=RGBA(12,18,26,255);
 gfx_text(35,32,1.55,COL_GOLD,"SEARCH");
 gfx_text(532,36,1.25,COL_WHITE,"B Close");
 gfx_fill_rect(34,58,572,34,panel);
 gfx_text(46,68,1.45,COL_WHITE,query[0]?query:"Type a title...");
 if(prepare){
  gfx_text(40,160,1.3,COL_WHITE,prepare<0?"Index unavailable. B to close.":"Reading search index...");
  return;
 }
 char buf[64];
 for(int i=0;i<39;i++){
  int x=i<36?34+i%6*42:34+(i-36)*84;
  int y=i<36?104+i/6*42:356;
  int active=!resultfocus&&keyfocus==i;
  gfx_fill_rect(x,y,i<36?38:80,38,active?COL_GOLD:panel);
  char letter[2]={i<36?alphabet[i]:0,0};
  gfx_text(x+(i<36?13:9),y+12,i<36?1.7:1.15,active?ink:COL_WHITE,i<36?letter:i==36?"Space":i==37?"Delete":"Clear");
 }
 if(!found)gfx_text(318,135,1.25,COL_WHITE,"No matching titles");
 for(int i=0;i<7&&first+i<found;i++){
  SearchItem *item=&names[hits[first+i]];
  u32 k=table[item->record].parent;
  int active=resultfocus&&choice==i,y=104+i*42;
  gfx_fill_rect(298,y,308,38,active?COL_GOLD:panel);
  gfx_text(306,y+4,.93,active?ink:COL_GOLD,k==1?"MOVIE":k==2?"SERIES":"EPISODE");
  gfx_text_clipped(306,y+19,292,1.13,active?ink:COL_WHITE,item->title);
 }
 snprintf(buf,sizeof buf,"%d matches    +/- Page    A Select    B Back",found);
 gfx_text(36,428,1.16,COL_WHITE,buf);
}
