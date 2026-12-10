/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ram_backing.h"
#include <sys/mman.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HEADROOM (UINT64_C(768)*1048576)
#define MAX_RAM (UINT64_C(16)<<30)
static int failure(char *e,size_t n,const char *why){if(e&&n)snprintf(e,n,"%s",why);return -1;}
static int sys_failure(char *e,size_t n,const char *why,int code){
    if(e&&n)snprintf(e,n,"%s: %s (errno %d).",why,strerror(code),code);
    return -1;
}
/* Keep one contiguous virtual address range for the existing JIT/MMU, but
 * create smaller file mappings inside it. Darwin may reject a single very
 * large mmap even when a contiguous PROT_NONE reservation is possible. */
#define RAM_MAP_CHUNK (256ull<<20)
static void *map_file(int fd,size_t size){
    if(size<=RAM_MAP_CHUNK)return mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    void *base=mmap(NULL,size,PROT_NONE,MAP_PRIVATE|MAP_ANON,-1,0);
    if(base==MAP_FAILED)return MAP_FAILED;
    for(size_t off=0;off<size;){
        size_t len=size-off;
        if(len>RAM_MAP_CHUNK)len=RAM_MAP_CHUNK;
        void *p=mmap((char*)base+off,len,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_FIXED,fd,(off_t)off);
        if(p==MAP_FAILED){
            int code=errno;munmap(base,size);errno=code;return MAP_FAILED;
        }
        off+=len;
    }
    return base;
}
void win_ram_close(WinRam *r){
    if(r->data && r->data!=MAP_FAILED)munmap(r->data,r->size);
    if(r->fd>=0)close(r->fd);
    *r=(WinRam){.fd=-1};
}
int win_ram_open(WinRam *r,uint64_t bytes,uint64_t available,int mode,const char *dir,char *err,size_t cap){
    *r=(WinRam){.fd=-1};
    if(bytes<128ull*1048576 || bytes>MAX_RAM || bytes%16384 || bytes>SIZE_MAX || mode<0||mode>2)
        return failure(err,cap,"Invalid guest RAM size or backing mode.");
    int file=mode==WIN_RAM_FILE || (mode==WIN_RAM_AUTO && (available<HEADROOM || bytes>available-HEADROOM));
    if(!file && (available<HEADROOM || bytes>available-HEADROOM))
        return failure(err,cap,"Not enough physical memory. Choose Auto or Disk-backed RAM.");
    /* File mapping still needs anonymous JIT metadata, CPU state and UI memory. */
    if(file && available<HEADROOM)return failure(err,cap,"Not enough host memory even with disk backing.");
    r->size=(size_t)bytes;
    if(!file){
        r->data=mmap(NULL,r->size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
        if(r->data!=MAP_FAILED)return 0;
        r->data=NULL;
        if(mode!=WIN_RAM_AUTO)return sys_failure(err,cap,"Physical guest memory mapping failed",errno);
    }
    if(!dir||!*dir)return failure(err,cap,"A writable RAM cache directory is required.");
    struct statvfs fs;
    if(statvfs(dir,&fs))return sys_failure(err,cap,"Cannot check RAM cache storage",errno);
    uint64_t blocks=fs.f_bavail, unit=fs.f_frsize;
    uint64_t freebytes=unit&&blocks>UINT64_MAX/unit?UINT64_MAX:blocks*unit;
    /* Sparse pages are committed as written. Keep room for worst-case dirty RAM
       plus a GiB for the app/OS; never silently risk a full disk. */
    if(freebytes<bytes+(1ull<<30))return failure(err,cap,"Insufficient free storage for disk-backed RAM and 1 GiB reserve.");
    char path[4096];
    int written=snprintf(path,sizeof path,"%s/henge-win-ram-XXXXXX",dir);
    if(written<0||(size_t)written>=sizeof path)return failure(err,cap,"RAM cache path too long.");
    int fd=mkstemp(path);
    if(fd<0)return sys_failure(err,cap,"Cannot create the RAM cache file",errno);
    /* Keep a named vnode until the mapping exists: some iOS/APFS paths
       reject mapping a file which has already been unlinked. */
    if(ftruncate(fd,(off_t)bytes)){
        int code=errno;close(fd);unlink(path);
        return sys_failure(err,cap,"Cannot size the temporary RAM file",code);
    }
    void *map=map_file(fd,r->size);
    if(map==MAP_FAILED){
        int code=errno;close(fd);unlink(path);
        return sys_failure(err,cap,"Cannot map disk-backed RAM; try less guest RAM",code);
    }
    /* As before, the open mapped file disappears when the VM exits. */
    if(unlink(path)){
        int code=errno;munmap(map,r->size);close(fd);
        return sys_failure(err,cap,"Cannot unlink the mapped RAM cache file",code);
    }
    r->fd=fd;r->data=map;r->file_backed=1;
    return 0;
}
