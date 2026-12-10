/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "fw_cfg.h"
#include <string.h>
#define FW_FILE_FIRST 0x20u
static uint32_t getbe32(const uint8_t *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static uint64_t getbe64(const uint8_t *p){return (uint64_t)getbe32(p)<<32|getbe32(p+4);}
static uint64_t swap(uint64_t v,unsigned n){uint64_t o=0;while(n--){o=(o<<8)|(v&255);v>>=8;}return o;}
void win_fwcfg_init(WinFwCfg *c,uint64_t base,uint64_t size,void *opaque,WinGuestRead read,WinGuestWrite write){
    memset(c,0,sizeof *c);c->cpus=1;c->ram_base=base;c->ram_bytes=size;c->opaque=opaque;c->read=read;c->write=write;
    if(read&&write)win_fwcfg_add_file(c,"etc/ramfb",c->ramfb_config,sizeof c->ramfb_config);
}
int win_fwcfg_add_file(WinFwCfg *c,const char *name,const void *data,uint32_t size){
    if(!name||strlen(name)>=56||!data||!size||c->file_count>=WIN_FW_MAX_FILES)return -1;
    for(unsigned i=0;i<c->file_count;i++)if(!strcmp(c->files[i].name,name))return -1;
    WinFwFile *f=&c->files[c->file_count++];memset(f,0,sizeof *f);
    strcpy(f->name,name);f->data=data;f->size=size;return 0;
}
static uint8_t directory(WinFwCfg *c,uint32_t i){
    if(i<4)return (uint8_t)(c->file_count>>((3-i)*8));
    i-=4;unsigned idx=i/64;unsigned off=i%64;
    if(idx>=c->file_count)return 0;
    WinFwFile *f=&c->files[idx];uint16_t key=FW_FILE_FIRST+idx;
    if(off<4)return (uint8_t)(f->size>>((3-off)*8));
    if(off<6)return (uint8_t)(key>>((5-off)*8));
    if(off<8)return 0;
    return (uint8_t)f->name[off-8];
}
static uint8_t data(WinFwCfg *c,uint32_t i){
    switch(c->selector){
    case 0:return i<4?(uint8_t)"QEMU"[i]:0;
    case 1:return i==0?(c->read&&c->write?3:1):0;
    case 3:return i<8?(uint8_t)(c->ram_bytes>>(8*i)):0;
    case 5:case 0x0f:return i<2?(uint8_t)((c->cpus?c->cpus:1)>>(8*i)):0;
    case 0x19:return directory(c,i);
    default:if(c->selector>=FW_FILE_FIRST && c->selector-FW_FILE_FIRST<c->file_count){
        WinFwFile *f=&c->files[c->selector-FW_FILE_FIRST];return i<f->size?f->data[i]:0;
    }return 0;
    }
}
static int ram_range(WinFwCfg *c,uint64_t a,uint64_t n){
    return a>=c->ram_base && a-c->ram_base<=c->ram_bytes && n<=c->ram_bytes-(a-c->ram_base);
}
static int configure_frame(WinFwCfg *c,const uint8_t *p){
    WinRamfb f={.addr=getbe64(p),.fourcc=getbe32(p+8),.width=getbe32(p+16),.height=getbe32(p+20),.stride=getbe32(p+24)};
    if(!f.width||!f.height||f.width>4096||f.height>4096||getbe32(p+12)||
        (f.fourcc!=WIN_RAMFB_XRGB&&f.fourcc!=WIN_RAMFB_XBGR))return -1;
    if(!f.stride)f.stride=f.width*4;
    if(f.stride<f.width*4||f.stride>65536||!ram_range(c,f.addr,(uint64_t)f.stride*f.height))return -1;
    memcpy(c->ramfb_config,p,28);c->frame=f;return 0;
}
static void dma(WinFwCfg *c,uint64_t descriptor){
    uint8_t d[16],status[4]={0};c->dma_addr=0;
    if(!c->read||!c->write||!ram_range(c,descriptor,sizeof d)||c->read(c->opaque,descriptor,d,sizeof d))return;
    uint32_t control=getbe32(d),len=getbe32(d+4),op=control&0xffff;
    uint64_t addr=getbe64(d+8);int error=0;
    if(op&8){c->selector=(uint16_t)(control>>16);c->offset=0;}
    unsigned transfer=op&(2|4|16);
    if((op&~30u)||(transfer&&(transfer&(transfer-1)))||len>16u*1024*1024||len>UINT32_MAX-c->offset)error=1;
    else if(transfer==2){
        if(!ram_range(c,addr,len))error=1;
        else for(uint32_t i=0;i<len;){
            uint8_t tmp[4096];uint32_t chunk=len-i;if(chunk>sizeof tmp)chunk=sizeof tmp;
            for(uint32_t j=0;j<chunk;j++)tmp[j]=data(c,c->offset+j);
            if(c->write(c->opaque,addr+i,tmp,chunk)){error=1;break;}
            c->offset+=chunk;i+=chunk;
        }
    }else if(transfer==4)c->offset+=len;
    else if(transfer==16){
        uint8_t cfg[28];
        if(c->selector!=FW_FILE_FIRST||c->offset||len!=sizeof cfg||!ram_range(c,addr,len)||
           c->read(c->opaque,addr,cfg,len)||configure_frame(c,cfg))error=1;
        else c->offset+=len;
    }else if(len)error=1;
    status[3]=error?1:0;
    (void)c->write(c->opaque,descriptor,status,sizeof status);
}
uint64_t win_fwcfg_read(void *opaque,uint64_t off,unsigned size){
    WinFwCfg *c=opaque;
    if(size!=1&&size!=2&&size!=4&&size!=8)return 0;
    if(off>=16&&off+size<=24&&c->read&&c->write){
        const uint8_t sig[]="QEMU CFG";uint64_t v=0;
        for(unsigned i=0;i<size;i++)v|=(uint64_t)sig[off-16+i]<<(8*i);
        return v;
    }
    if(off)return 0;
    uint64_t v=0;for(unsigned i=0;i<size;i++)v|=(uint64_t)data(c,c->offset++)<<(8*i);return v;
}
void win_fwcfg_write(void *opaque,uint64_t off,uint64_t v,unsigned size){
    WinFwCfg *c=opaque;
    if(off==8&&size==2){c->selector=(uint16_t)swap(v,2);c->offset=0;}
    else if(off==16&&size==8)dma(c,swap(v,8));
    else if(off==16&&size==4)c->dma_addr=swap(v,4)<<32;
    else if(off==20&&size==4)dma(c,c->dma_addr|swap(v,4));
}
