#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define MAX_RUNS 16000
typedef struct { uint32_t logical,physical,count; } Extent;
typedef struct {
    uint32_t length,used,capacity;
    Extent run[MAX_RUNS];
} SectorMap;
typedef struct {
    char marker[16];
    char id[8];
    uint32_t device,back;
    SectorMap map;
} LaunchRequest;
static inline bool append_extent(SectorMap *m,uint32_t l,uint32_t p,uint32_t n) {
    if(!n || !p || l+n<l || p+n<p) return false;
    if(m->used) {
        Extent *e=m->run+m->used-1;
        if(e->logical+e->count>l) return false;
        if(e->logical+e->count==l && e->physical+e->count==p) {
            e->count+=n;m->length=l+n;return true;
        }
    }
    if(m->used>=MAX_RUNS) return false;
    m->run[m->used++]=(Extent){l,p,n};m->length=l+n;
    return true;
}
// Resolve a WBFS block across FAT cluster runs, including split files.
static inline bool translate(SectorMap *out,const SectorMap *file,uint32_t start,uint32_t block,uint32_t len) {
    uint32_t lo=0,hi=file->used;
    while(lo<hi) {
        uint32_t mid=(lo+hi)/2;
        if(file->run[mid].logical+file->run[mid].count<=block) lo=mid+1;
        else hi=mid;
    }
    while(len && lo<file->used) {
        const Extent *r=&file->run[lo++];
        if(block<r->logical) return false;
        uint32_t delta=block-r->logical;
        if(delta>=r->count) return false;
        uint32_t n=r->count-delta;
        if(n>len)n=len;
        if(!append_extent(out,start,r->physical+delta,n))return false;
        start+=n;block+=n;len-=n;
    }
    return len==0;
}
const char *prepare_disc(LaunchRequest *,const char *,const char *);
