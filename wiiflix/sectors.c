#include "reader/prefix.h"
#include "sectors.h"
#include <gccore.h>
#include <sdcard/wiisd_io.h>
#include <ogc/usbstorage.h>
#include "reader/ff_utf8.h"
#include "reader/diskio.h"
#include <strings.h>
#include <stdio.h>
static FATFS media;
static FIL part;
static SectorMap files;
static DWORD links[MAX_RUNS*2+2];
static const DISC_INTERFACE *device;
static BYTE sector_buf[4096] ATTRIBUTE_ALIGN(32);
DSTATUS disk_initialize(BYTE drive){return device && device->isInserted()?0:STA_NOINIT;}
DSTATUS disk_status(BYTE drive){return disk_initialize(drive);}
DRESULT disk_ioctl(BYTE drive,BYTE cmd,void *arg){return RES_PARERR;}
DRESULT disk_read(BYTE drive,BYTE *buf,DWORD sector,UINT count){
    while(count) {
        UINT take=count>8?8:count;
        if(!device->readSectors(sector,take,sector_buf))return RES_ERROR;
        memcpy(buf,sector_buf,take*512);buf+=take*512;sector+=take;count-=take;
    }
    return RES_OK;
}
static bool add_part(void) {
    uint64_t bytes=f_size(&part);
    if(!bytes || (bytes&511) || bytes>0x240000000ULL) return false;
    uint32_t remain=bytes/512;
    links[0]=sizeof links/sizeof *links;
    part.cltbl=links;
    if(f_lseek(&part,CREATE_LINKMAP)!=FR_OK)return false;
    for(unsigned i=1;i+1<links[0] && links[i] && remain;i+=2) {
        if(links[i+1]<2 || links[i+1]>=media.n_fatent)return false;
        uint64_t physical=media.database+(uint64_t)(links[i+1]-2)*media.csize;
        uint64_t n=(uint64_t)links[i]*media.csize;
        if(n>remain)n=remain;
        if(physical+n>0xffffffffULL || !append_extent(&files,files.length,physical,n))return false;
        remain-=n;
    }
    return remain==0;
}
static bool read_exact(void *data,unsigned bytes) {
    UINT got;
    return f_read(&part,data,bytes,&got)==FR_OK && got==bytes;
}
const char *prepare_disc(LaunchRequest *r,const char *path,const char *id) {
    bool usb=!strncmp(path,"usb:",4);
    if(usb && __io_usbstorage_sector_size!=512)return "Native Wii needs 512-byte USB sectors";
    device=usb?&__io_usbstorage:&__io_wiisd;
    const char *root=usb?"USB:":"SD:";
    if(f_mount_char(&media,root,1)!=FR_OK || media.fs_type!=FS_FAT32)
        return "Native Wii needs first FAT32 volume";
    char name[260];
    snprintf(name,sizeof name,"%s%s",root,strchr(path,':')+1);
    if(f_open_char(&part,name,FA_READ)!=FR_OK)return "Cannot map file on first FAT32 volume";
    unsigned char header[96];
    static unsigned char table[32768];
    if(!read_exact(header,96))return "Disc header unreadable";
    bool wbfs=!memcmp(header,"WBFS",4);
    unsigned shift=0,blocks=0;
    if(wbfs) {
        unsigned hd=header[8],ws=header[9];
        if(hd!=9 || ws<20 || ws>26 || !header[12])return "Unsupported WBFS geometry";
        shift=ws-9;
        blocks=(143432u*2)>>(ws-15);
        if(2*blocks>sizeof table || f_lseek(&part,512)!=FR_OK || !read_exact(header,96) ||
           f_lseek(&part,768)!=FR_OK || !read_exact(table,2*blocks))return "WBFS block table unreadable";
    }
    if(memcmp(header,id,6) || memcmp(header+24,"\x5d\x1c\x9e\xa3",4))return "Wii disc ID changed. Rescan first";
    files=(SectorMap){.capacity=MAX_RUNS};
    for(unsigned i=0;i<10;i++){
        if(i) {
            name[strlen(name)-1]='0'+i;
            if(f_open_char(&part,name,FA_READ)!=FR_OK)break;
        }
        if(!add_part())return "Cannot map fragments. Try compatibility mode";
        f_close(&part);
        if(!wbfs)break;
    }
    if(!wbfs) r->map=files;
    else {
        r->map.used=0;r->map.capacity=MAX_RUNS;
        for(unsigned i=0;i<blocks;i++){
            unsigned block=table[i*2]*256u+table[i*2+1];
            if(!block)continue;
            if(block>(UINT32_MAX>>shift) || !translate(&r->map,&files,i<<shift,block<<shift,1u<<shift))
                return "WBFS incomplete or missing split files";
        }
        if(!r->map.used || r->map.run[0].logical)return "WBFS missing first block";
        r->map.length=blocks<<shift;
    }
    r->device=usb?1:2;
    memcpy(r->id,id,7);
    return NULL;
}
