// SPDX-License-Identifier: GPL-2.0-or-later
#include "tpm_backend.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#ifdef HENGE_WITH_LIBTPMS
#include <libtpms/tpm_library.h>
#include <libtpms/tpm_error.h>
#include <libtpms/tpm_memory.h>
static WinTpm*owner;
#define NV_LIMIT (512*1024)
static int allowed(const char*n){return n&&(!strcmp(n,"permall")||!strcmp(n,"volatilestate")||!strcmp(n,"savestate"));}
static TPM_RESULT init(void){return owner&&owner->fd>=0?TPM_SUCCESS:TPM_FAIL;}
static TPM_RESULT load(unsigned char**data,uint32_t*len,uint32_t number,const char*name){
    *data=NULL;*len=0;if(number||!allowed(name)||!owner)return TPM_FAIL;
    int fd=openat(owner->fd,name,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?TPM_RETRY:TPM_FAIL;
    struct stat st;TPM_RESULT r=TPM_FAIL;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||st.st_size>NV_LIMIT)goto done;
    if(TPM_Malloc(data,(uint32_t)st.st_size)!=TPM_SUCCESS)goto done;
    size_t pos=0;while(pos<(size_t)st.st_size){ssize_t n=read(fd,*data+pos,(size_t)st.st_size-pos);if(n<0&&errno==EINTR)continue;if(n<=0)goto done;pos+=(size_t)n;}
    *len=(uint32_t)pos;r=TPM_SUCCESS;
done:
    close(fd);if(r!=TPM_SUCCESS&&*data){TPM_Free(*data);*data=NULL;}return r;
}
static TPM_RESULT store(const unsigned char*data,uint32_t len,uint32_t number,const char*name){
    if(number||!allowed(name)||!owner||!data||!len||len>NV_LIMIT)return TPM_FAIL;
    const char*tmp=".state-new";
    int fd=openat(owner->fd,tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd<0)return TPM_FAIL;
    TPM_RESULT result=TPM_FAIL;size_t pos=0;
    while(pos<len){ssize_t n=write(fd,data+pos,len-pos);if(n<0&&errno==EINTR)continue;if(n<=0)goto done;pos+=(size_t)n;}
    if(fsync(fd))goto done;
    if(renameat(owner->fd,tmp,owner->fd,name))goto done;
    result=TPM_SUCCESS;
done:
    close(fd);if(result!=TPM_SUCCESS)unlinkat(owner->fd,tmp,0);return result;
}
static TPM_RESULT del(uint32_t number,const char*name,TPM_BOOL must_exist){
    if(number||!allowed(name)||!owner)return TPM_FAIL;
    if(!unlinkat(owner->fd,name,0)||(!must_exist&&errno==ENOENT))return TPM_SUCCESS;
    return TPM_FAIL;
}
static TPM_RESULT locality(TPM_MODIFIER_INDICATOR*l,uint32_t n){if(n||!owner)return TPM_FAIL;*l=owner->locality;return TPM_SUCCESS;}
static TPM_RESULT presence(TPM_BOOL*p,uint32_t n){if(n)return TPM_FAIL;*p=0;return TPM_SUCCESS;}
static struct libtpms_callbacks callbacks={.sizeOfStruct=sizeof callbacks,.tpm_nvram_init=init,.tpm_nvram_loaddata=load,.tpm_nvram_storedata=store,.tpm_nvram_deletename=del,.tpm_io_init=init,.tpm_io_getlocality=locality,.tpm_io_getphysicalpresence=presence};
static int process(void*opaque,unsigned loc,const uint8_t*command,size_t len,uint8_t*response,size_t*out){
    WinTpm*t=opaque;t->locality=loc;unsigned char*buf=NULL;uint32_t n=0,capacity=0;
    TPM_RESULT rc=TPMLIB_Process(&buf,&n,&capacity,(unsigned char*)command,(uint32_t)len);
    int ok=rc==TPM_SUCCESS&&buf&&n<=*out;
    if(ok){memcpy(response,buf,n);*out=n;}
    if(buf)TPM_Free(buf);
    return ok?0:-1;
}
int win_tpm_open(WinTpm*t,const char*dir){
    t->fd=-1;if(owner||!dir||!*dir)return -1;
    if(mkdir(dir,0700)&&errno!=EEXIST)return -1;
    t->fd=open(dir,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(t->fd<0)return -1;
    // A crash may leave an uncommitted temporary file, never replace live state.
    unlinkat(t->fd,".state-new",0);
    owner=t;
    if(TPMLIB_ChooseTPMVersion(TPMLIB_TPM_VERSION_2)||TPMLIB_RegisterCallbacks(&callbacks)||TPMLIB_MainInit()){
        TPMLIB_Terminate();owner=NULL;close(t->fd);t->fd=-1;return -1;
    }
    t->initialized=1;
    TPMLIB_SetBufferSize(WIN_TPM_BUFFER,NULL,NULL);
    win_tpm_tis_init(&t->tis,process,t);
    return 0;
}
void win_tpm_close(WinTpm*t){if(t->initialized){TPMLIB_Terminate();t->initialized=0;owner=NULL;}if(t->fd>=0){close(t->fd);t->fd=-1;}}
#else
int win_tpm_open(WinTpm*t,const char*dir){(void)dir;t->fd=-1;return -1;}
void win_tpm_close(WinTpm*t){(void)t;}
#endif
