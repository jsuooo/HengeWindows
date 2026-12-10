// SPDX-License-Identifier: GPL-2.0-or-later
#include "tpm_tis.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static int calls;
static int echo(void*o,unsigned l,const uint8_t*c,size_t n,uint8_t*r,size_t*out){
    (void)o;assert(l==2&&n==10&&*out>=n);memcpy(r,c,n);*out=n;calls++;return 0;
}
int main(void){
    WinTpmTis t;win_tpm_tis_init(&t,echo,NULL);
    assert(win_tpm_tis_read(&t,0xf00,4)==0x00011014);
    win_tpm_tis_write(&t,0,2,1);win_tpm_tis_write(&t,0x2000,2,1);
    assert(win_tpm_tis_read(&t,0,1)&4);
    win_tpm_tis_write(&t,0,0x20,1);assert(win_tpm_tis_read(&t,0x2000,1)&0x20);
    win_tpm_tis_write(&t,0x2018,0x40,1);
    const uint8_t cmd[]={0x80,1,0,0,0,10,0,0,0,0};
    for(unsigned i=0;i<sizeof cmd;i++)win_tpm_tis_write(&t,0x2024,cmd[i],1);
    assert(!(win_tpm_tis_read(&t,0x2018,1)&8));
    win_tpm_tis_write(&t,0x2018,0x20,1);assert(calls==1);
    assert((win_tpm_tis_read(&t,0x2018,1)&0x10));
    for(unsigned i=0;i<sizeof cmd;i++)assert(win_tpm_tis_read(&t,0x2024,1)==cmd[i]);
    assert(!(win_tpm_tis_read(&t,0x2018,1)&0x10));
    win_tpm_tis_write(&t,0x2018,2,1);assert(win_tpm_tis_read(&t,0x2024,1)==0x80);
    win_tpm_tis_write(&t,0x4000,8,1);assert(win_tpm_tis_read(&t,0x2000,1)&0x10);
    assert(win_tpm_tis_read(&t,0x4000,1)&0x20);
    puts("PASS: TPM TIS polling FIFO, locality arbitration, response retry");
}
