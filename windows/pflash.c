/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "pflash.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
enum { ARRAY, QUERY, STATUS, ID, PROGRAM, ERASE, BUFFER_COUNT, BUFFER_DATA, BUFFER_CONFIRM };
int win_pflash_open(WinPflash *f,const char *path,const char *initial){
    *f=(WinPflash){.fd=-1,.size=WIN_VAR_SIZE,.status=0x80};
    int fresh=0,fd=-1;
    if(path&&*path){
        fd=open(path,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
        if(fd>=0)fresh=1;
        else if(errno==EEXIST)fd=open(path,O_RDWR|O_NOFOLLOW);
        if(fd<0)return -1;
        struct stat st;
        if(fstat(fd,&st)||!S_ISREG(st.st_mode)||(!fresh&&(uint64_t)st.st_size!=WIN_VAR_SIZE)||
            (fresh&&ftruncate(fd,WIN_VAR_SIZE)))goto fail;
        f->fd=fd;
    }else fresh=1;
    void *p=mmap(NULL,f->size,PROT_READ|PROT_WRITE,fd>=0?MAP_SHARED:(MAP_PRIVATE|MAP_ANON),fd,0);
    if(p==MAP_FAILED)goto fail;
    f->data=p;
    if(fresh){
        memset(p,0xff,f->size);
        if(initial&&*initial){
            int src=open(initial,O_RDONLY|O_NOFOLLOW);struct stat st;
            if(src<0)goto data_fail;
            if(fstat(src,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||(uint64_t)st.st_size>f->size){close(src);goto data_fail;}
            for(size_t pos=0;pos<(size_t)st.st_size;){
                ssize_t n=read(src,f->data+pos,(size_t)st.st_size-pos);
                if(n<=0){close(src);goto data_fail;}pos+=(size_t)n;
            }
            close(src);
        }
        if(fd>=0&&msync(p,f->size,MS_SYNC))goto data_fail;
    }
    return 0;
data_fail:
    munmap(f->data,f->size);f->data=NULL;
fail:
    if(fd>=0)close(fd);
    if(fresh&&path&&*path)unlink(path);
    f->fd=-1;return -1;
}
void win_pflash_close(WinPflash*f){
    if(f->data){if(f->fd>=0)msync(f->data,f->size,MS_SYNC);munmap(f->data,f->size);}
    if(f->fd>=0)close(f->fd);
    *f=(WinPflash){.fd=-1};
}
static unsigned query(unsigned index){
    /* Two x16 32 MiB chips, combined bank width 4; each chip exposes 256
       128 KiB sectors, so the bank has 256 256 KiB erase blocks. */
    switch(index){
    case 0x10:return 'Q';case 0x11:return 'R';case 0x12:return 'Y';
    case 0x13:return 1;case 0x15:return 0x31;
    case 0x1f:return 7;case 0x20:return 7;case 0x21:return 10;case 0x23:return 4;case 0x24:return 4;case 0x25:return 4;
    case 0x27:return 25;case 0x28:return 2;case 0x2a:return 8;
    case 0x2c:return 1;case 0x2d:return 0xff;case 0x2e:return 0;case 0x2f:return 0;case 0x30:return 2;
    case 0x31:return 'P';case 0x32:return 'R';case 0x33:return 'I';case 0x34:return '1';case 0x35:return '0';
    default:return 0;
    }
}
uint64_t win_pflash_read(void *opaque,uint64_t off,unsigned size){
    WinPflash*f=opaque;if(!f->data||size>8||off>f->size||size>f->size-off)return 0;
    uint64_t out=0;
    for(unsigned i=0;i<size;i++){
        uint64_t a=off+i;unsigned c=0;
        if(f->mode==ARRAY)c=f->data[a];
        else if(f->mode==QUERY)c=(a&1)?0:query((unsigned)(a/4));
        else if(f->mode==ID)c=(a&1)?0:(a/4==0?0x89:a/4==1?0x18:0);
        else c=(a&1)?0:f->status;
        out|=(uint64_t)c<<(8*i);
    }return out;
}
static void program(WinPflash*f,uint64_t off,uint64_t v,unsigned size){
    for(unsigned i=0;i<size;i++)f->data[off+i]&=(uint8_t)(v>>(8*i));
    f->status=0x80;
}
void win_pflash_write(void *opaque,uint64_t off,uint64_t v,unsigned size){
    WinPflash*f=opaque;if(!f->data||!size||size>8||off>f->size||size>f->size-off)return;
    unsigned c=v&255;
    if(f->mode==PROGRAM){program(f,off,v,size);f->mode=STATUS;return;}
    if(f->mode==BUFFER_COUNT){f->remaining=(unsigned)(v&0xffff)+1;if(f->remaining>256){f->status=0x90;f->mode=STATUS;}else f->mode=BUFFER_DATA;return;}
    if(f->mode==BUFFER_DATA){program(f,off,v,size);if(--f->remaining==0)f->mode=BUFFER_CONFIRM;return;}
    if(f->mode==BUFFER_CONFIRM){f->status=c==0xd0?0x80:0x90;f->mode=STATUS;return;}
    if(f->mode==ERASE){
        if(c==0xd0){memset(f->data+f->erase_at,0xff,WIN_FLASH_SECTOR);f->status=0x80;}
        else f->status=0xa0;
        f->mode=STATUS;return;
    }
    switch(c){
    case 0xff:case 0xf0:f->mode=ARRAY;break;
    case 0x98:f->mode=QUERY;break;
    case 0x90:f->mode=ID;break;
    case 0x70:f->mode=STATUS;break;
    case 0x50:f->status=0x80;f->mode=STATUS;break;
    case 0x40:case 0x10:f->mode=PROGRAM;break;
    case 0x20:f->erase_at=off&~(uint64_t)(WIN_FLASH_SECTOR-1);f->mode=ERASE;break;
    case 0xe8:f->mode=BUFFER_COUNT;f->status=0x80;break;
    /* Lock/unlock commands are acknowledged for the private variable store. */
    case 0x60:case 0xd0:case 0x01:f->mode=STATUS;f->status=0x80;break;
    default:f->mode=ARRAY;break;
    }
}
