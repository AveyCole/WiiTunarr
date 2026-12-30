static u64 check_at,page_since;
#define ART_TEMP CACHE "/poster.tmp"
static int store_art(u32 tag,const char *data,int bytes){
 char dir[96],path[96];
 snprintf(dir,sizeof dir,CACHE "/%02x",(unsigned)(tag>>24));mkdir(dir,0777);
 art_path(path,tag);
 FILE *f=fopen(ART_TEMP,"wb");
 if(!f)return 0;
 size_t n=fwrite(data,1,bytes,f);
 if(fclose(f)||n!=(size_t)bytes){remove(ART_TEMP);return 0;}
 if(rename(ART_TEMP,path)==0)return 1;
 if(cached(tag,bytes,0)){remove(ART_TEMP);return 1;}
 if(remove(path)==0&&rename(ART_TEMP,path)==0)return 1;
 remove(ART_TEMP);return 0;
}
static int download_art(void){
 char path[64];snprintf(path,sizeof path,"art/%08x",(unsigned)job_tag);
 if(!fetch(path,artbytes))return 0;
 store_art(job_tag,payload,artbytes);
 return 1;
}
static void *cache_task(void *arg){
 if(job==1)success=sync_index();
 else success=download_art();
 __atomic_store_n(&done,1,__ATOMIC_RELEASE);return NULL;
}
