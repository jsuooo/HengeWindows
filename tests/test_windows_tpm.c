// SPDX-License-Identifier: GPL-2.0-or-later
#include "tpm_backend.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
static uint32_t be32(const uint8_t*p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static size_t command(WinTpmTis*t,const uint8_t*c,size_t n,uint8_t*r){
    win_tpm_tis_write(t,0,2,1);assert((win_tpm_tis_read(t,0,1)&0xa0)==0xa0);
    win_tpm_tis_write(t,0x18,0x40,1);
    assert((win_tpm_tis_read(t,0x18,1)&0x48)==0x48);
    for(size_t i=0;i<n;i++)win_tpm_tis_write(t,0x24,c[i],1);
    assert(!(win_tpm_tis_read(t,0x18,1)&8));
    win_tpm_tis_write(t,0x18,0x20,1);
    assert(win_tpm_tis_read(t,0x18,1)&0x10);
    for(size_t i=0;i<10;i++)r[i]=win_tpm_tis_read(t,0x24,1);
    size_t len=be32(r+2);assert(len>=10&&len<=WIN_TPM_BUFFER);
    for(size_t i=10;i<len;i++)r[i]=win_tpm_tis_read(t,0x24,1);
    assert(!(win_tpm_tis_read(t,0x18,1)&0x10));
    win_tpm_tis_write(t,0x18,2,1);assert(win_tpm_tis_read(t,0x24,1)==r[0]);
    win_tpm_tis_write(t,0,0x20,1);
    if(be32(r+6))fprintf(stderr,"TPM error 0x%x for command 0x%x\n",be32(r+6),be32(c+6));
    assert(be32(r+6)==0);return len;
}
static void boot(WinTpm*t){
    uint8_t r[WIN_TPM_BUFFER];
    const uint8_t startup[]={0x80,1,0,0,0,12,0,0,1,0x44,0,0};
    const uint8_t caps[]={0x80,1,0,0,0,22,0,0,1,0x7a,0,0,0,6,0,0,1,0,0,0,0,1};
    const uint8_t random[]={0x80,1,0,0,0,12,0,0,1,0x7b,0,32};
    const uint8_t shutdown[]={0x80,1,0,0,0,12,0,0,1,0x45,0,0};
    assert(command(&t->tis,startup,sizeof startup,r)==10);
    assert(command(&t->tis,caps,sizeof caps,r)>=27&&be32(r+19)==0x100&&be32(r+23)==0x322e3000);
    assert(command(&t->tis,random,sizeof random,r)>12&&r[11]>0);
    assert(command(&t->tis,shutdown,sizeof shutdown,r)==10);
}
int main(void){
    char dir[]="/tmp/henge-tpm-XXXXXX";assert(mkdtemp(dir));
    WinTpm t={0};assert(!win_tpm_open(&t,dir));boot(&t);win_tpm_close(&t);
    char state[256];snprintf(state,sizeof state,"%s/permall",dir);struct stat st;
    assert(!stat(state,&st)&&st.st_size>0);
    assert(!win_tpm_open(&t,dir));boot(&t);win_tpm_close(&t);
    unlink(state);snprintf(state,sizeof state,"%s/volatilestate",dir);unlink(state);
    snprintf(state,sizeof state,"%s/savestate",dir);unlink(state);rmdir(dir);
    puts("PASS: real TPM 2.0 Startup, GetCapability, GetRandom, Shutdown and persistent state reopening via TIS");
}
