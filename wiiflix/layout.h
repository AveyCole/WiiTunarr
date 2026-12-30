#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
static uint32_t field(const unsigned char *d,int index) {
    const unsigned char *p=d+4*index;
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|(p[2]<<8)|p[3];
}
static bool supported_layout(const unsigned char *d,size_t size) {
    if(size<0x120 || field(d,0)!=256 || field(d,56)!=field(d,18) ||
       field(d,36)<32 || memcmp(d+0x104,"_arg",4)) return false;
    for(int i=0;i<18;i++) {
        uint32_t off=field(d,i),addr=field(d,18+i),len=field(d,36+i);
        if(i!=0 && i!=7) { if(len) return false;continue; }
        if(off<256 || off>size || !len || len>size-off || (off&3) || (len&3) ||
           (addr&31) || addr<0x80003f00 || addr>=0x81800000 || len>0x81800000-addr) return false;
    }
    return field(d,18)+field(d,36)<=field(d,25);
}
