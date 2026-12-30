#include <sys/stat.h>
#define CACHE "sd:/apps/wiitunarr/wiiflix"
#define INDEX CACHE "/titles.idx"
#define TEMPFILE CACHE "/new.tmp"
#define BACKUP CACHE "/prior.idx"
typedef struct {u32 magic,version,entries,size;} Header;
typedef struct {u32 parent,page,offset,length,tag;} Record;
static Header idx;
static Record *table;
static char textpage[4096];
static u32 current_tag;
static int attempted,preloaded;
static int visible,refresh,progress;
static lwp_t worker;
static u8 stack_cache[49152] __attribute__((aligned(32)));
static int busy,done,abort_job,job,success,artbytes;
static u32 job_tag,job_version;
static char *payload;
static int fetch(const char *path,int expected){
 AppConfig remote={0};char ip[32];
 int len=shelf_get(&remote,path,response,sizeof response,ip);
 if(len<=0||strncmp(response,"HTTP/1.0 200 ",13))return 0;
 char *body=strstr(response,"\r\n\r\n");
 if(!body||response+len-(body+4)!=expected)return 0;
 payload=body+4;return 1;
}
static int sane(Header h){
 return h.magic==0x57465831 && h.entries>0 && h.entries<=40000 && h.size>16+20*h.entries && h.size<64000000;
}
static int load_index(void){
 FILE *f=fopen(INDEX,"rb");
 if(!f)f=fopen(BACKUP,"rb");
 if(!f)return 0;
 Header h;
 int ok=fread(&h,16,1,f)==1 && sane(h);
 Record *newtab=ok?malloc(20*h.entries):NULL;
 ok=newtab && fread(newtab,20,h.entries,f)==h.entries && fseek(f,0,SEEK_END)==0 && ftell(f)==(long)h.size;
 fclose(f);
 if(!ok){free(newtab);return 0;}
 free(table);table=newtab;idx=h;return 1;
}
static Record *lookup(int page){
 u32 key=(u32)strtoul(trail[depth].id,NULL,16);
 if(key==1||key==2)key=0x70000000+key*16+sort_mode;
 u32 a=0,b=idx.entries;
 while(a<b){
  u32 m=(a+b)/2;Record *r=table+m;
  if(r->parent<key||(r->parent==key&&r->page<(u32)page))a=m+1;
  else b=m;
 }
 return a<idx.entries&&table[a].parent==key&&table[a].page==(u32)page?table+a:NULL;
}
static void art_path(char *name,u32 tag){
 snprintf(name,96,CACHE "/%02x/%08x.bin",(unsigned)(tag>>24),(unsigned)tag);
}
static int cached(u32 tag,int bytes,int show){
 char path[96];art_path(path,tag);
 FILE *f=fopen(path,"rb");if(!f)return 0;
 int ok=show?fread(covers,1,bytes,f)==(size_t)bytes:!fseek(f,0,SEEK_END)&&ftell(f)==bytes;
 fclose(f);
 if(ok&&show){DCFlushRange(covers,sizeof covers);GX_InvalidateTexAll();}
 return ok;
}
static int sync_index(void){
 Header h;
 if(!fetch("version",16))return 0;
 memcpy(&h,payload,16);
 if(!sane(h))return 0;
 if(job_version==h.version)return 1;
 FILE *f=fopen(TEMPFILE,"wb");
 if(!f)return 0;
 u32 pos=0,crc=~0U;
 while(pos<h.size&&!__atomic_load_n(&abort_job,__ATOMIC_ACQUIRE)){
  char path[80];snprintf(path,sizeof path,"data/%08x/%u",(unsigned)h.version,(unsigned)pos);
  int bytes=h.size-pos>131072?131072:h.size-pos;
  if(!fetch(path,bytes)||fwrite(payload,1,bytes,f)!=(size_t)bytes)break;
  for(int i=pos?0:16;i<bytes;i++){
   crc^=(unsigned char)payload[i];
   for(int j=0;j<8;j++)crc=(crc>>1)^((crc&1)?0xedb88320U:0);
  }
  pos+=bytes;
  __atomic_store_n(&progress,(int)(pos*100ULL/h.size),__ATOMIC_RELEASE);
 }
 int ok=!fclose(f)&&pos==h.size&&~crc==h.version;
 if(!ok)remove(TEMPFILE);
 return ok?2:0;
}
#include "autoart.inc"
static void schedule(int type,u32 tag,int bytes){
 job=type;job_tag=tag;artbytes=bytes;job_version=idx.version;
 done=abort_job=progress=success=0;
 busy=LWP_CreateThread(&worker,cache_task,NULL,stack_cache,sizeof stack_cache,42)>=0;
 if(!busy)snprintf(failure,sizeof failure,"Cannot start cache worker");
}
void library_finish(void){
 if(busy){
  __atomic_store_n(&abort_job,1,__ATOMIC_RELEASE);
  LWP_JoinThread(worker,NULL);busy=0;
 }
 free(table);table=NULL;memset(&idx,0,sizeof idx);
}
static void browse(int find){
 connected=ncards=visible=0;attempted=preloaded=0;page_since=gettime();

 if(find){
  mkdir(CACHE,0777);refresh=1;
  if(!table)load_index();
  net_ensure_initialized(localip,sizeof localip,NULL,0);
 }
 snprintf(failure,sizeof failure,"Check SD card and bridge");
 if(!table)return;
 Record *r=lookup(trail[depth].page);
 if(!r||r->length>=sizeof textpage)return;
 FILE *f=fopen(INDEX,"rb");if(!f)f=fopen(BACKUP,"rb");
 if(!f)return;
 int ok=!fseek(f,16+20*idx.entries+r->offset,SEEK_SET)&&fread(textpage,1,r->length,f)==r->length;
 fclose(f);if(!ok)return;
 textpage[r->length]=0;char *p=textpage;
 char digits[16];
 if(!field(&p,'\t',digits,sizeof digits)||!field(&p,'\n',heading,sizeof heading))return;
 total=atoi(digits);
 if(total<0||total>10000000)return;
 int count=total-trail[depth].page*4;
 if(count<0)return;
 if(count>4)count=4;
 for(int i=0;i<count;i++){
  if(!field(&p,'\t',card[i].id,sizeof card[i].id)||
     !field(&p,'\t',card[i].type,sizeof card[i].type)||
     !field(&p,'\t',card[i].title,sizeof card[i].title)||
     !field(&p,'\n',card[i].desc,sizeof card[i].desc))return;
 }
 current_tag=r->tag;ncards=count;
 if(trail[depth].pos>=count)trail[depth].pos=0;
 visible=count&&cached(current_tag,count*ART,1);
 connected=1;
}
static void cache_tick(void){
 if(busy){
  if(!__atomic_load_n(&done,__ATOMIC_ACQUIRE))return;
  LWP_JoinThread(worker,NULL);busy=0;
  if(job==1){
   check_at=gettime()+millisecs_to_ticks(success?300000:60000);
  }
  if(job==1&&success==2){
   remove(BACKUP);
   int saved=rename(INDEX,BACKUP)==0;
   if(!rename(TEMPFILE,INDEX)&&load_index()){
    remove(BACKUP);
    browse(0);
    if(!connected){depth=0;trail[0].pos=trail[0].page=0;browse(0);}
   }else if(saved){remove(INDEX);rename(BACKUP,INDEX);}
  }else if((job==2||job==3)&&success==1&&job_version==idx.version&&current_tag==job_tag&&connected&&artbytes==ART*ncards){
   memcpy(covers,payload,artbytes);DCFlushRange(covers,sizeof covers);GX_InvalidateTexAll();visible=1;
  }
 }
 if(watching)return;
 // Keep navigation independent of the worker. Only fetch a settled page.
 u64 age=gettime()-page_since;
 if(connected&&ncards&&!visible&&!attempted){
  if(age<millisecs_to_ticks(120))return;
  attempted=1;schedule(2,current_tag,ncards*ART);return;
 }
 if(refresh||(check_at&&gettime()>=check_at)){refresh=0;schedule(1,0,0);return;}
 if(!connected)return;
 if(!preloaded&&visible&&age>=millisecs_to_ticks(550)){
  preloaded=1;
  int next=trail[depth].page+1;
  Record *r=lookup(next);
  if(r&&total>next*4){
   int n=total-next*4;if(n>4)n=4;
   if(!cached(r->tag,n*ART,0)){schedule(3,r->tag,n*ART);return;}
  }
 }
}
