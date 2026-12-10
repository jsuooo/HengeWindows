// SPDX-License-Identifier: GPL-2.0-or-later
/* TCG TPM Interface Specification: 5 localities, polling FIFO interface.
 * Commands are passed verbatim to a real TPM backend, not emulated here. */
#include "tpm_tis.h"
#include <string.h>
enum { ACCESS=0,INT_ENABLE=8,INT_VECTOR=12,INT_STATUS=16,CAP=20,STS=24,FIFO=36,IF_ID=48,DID_VID=0xf00,RID=0xf04 };
enum { VALID=0x80,ACTIVE=0x20,BEEN_SEIZED=0x10,SEIZE=8,PENDING=4,REQUEST=2 };
enum { STS_VALID=0x80,READY=0x40,GO=0x20,DATA=0x10,EXPECT=8,RETRY=2 };
static uint32_t be32(const uint8_t*p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static void clear(WinTpmTis*t){t->ready=t->expect=0;t->cmd_len=t->cmd_expected=t->resp_len=t->resp_pos=0;}
void win_tpm_tis_init(WinTpmTis*t,WinTpmProcess p,void*o){memset(t,0,sizeof *t);t->active=-1;t->process=p;t->opaque=o;}
static int highest(uint8_t mask){for(int i=4;i>=0;i--)if(mask&(1u<<i))return i;return -1;}
static void change(WinTpmTis*t,int loc){clear(t);t->active=loc;if(loc>=0)t->pending&=~(1u<<loc);}
static int is_fifo(unsigned r){return (r>=FIFO&&r<FIFO+4)||(r>=0x80&&r<=0xbf);}
static uint32_t reg(WinTpmTis*t,int loc,unsigned r){
    switch(r){
    case ACCESS:return VALID|1|(loc==t->active?ACTIVE:0)|((t->seized&(1u<<loc))?BEEN_SEIZED:0)|((t->pending&~(1u<<loc))?PENDING:0);
    case INT_ENABLE:return 0; // polling only; no advertised interrupts
    case INT_VECTOR:case INT_STATUS:return 0;
    case CAP:return 0x30000600; // TIS interface 2.0, no interrupt capabilities
    case IF_ID:return 0x00002100; // FIFO interface, version 1
    case STS:{
        uint32_t v=1u<<26;
        if(loc!=t->active)return v;
        size_t burst=0;
        if(t->resp_pos<t->resp_len){v|=STS_VALID|DATA;burst=t->resp_len-t->resp_pos;}
        else if(t->ready){v|=STS_VALID|READY;if(t->expect){v|=EXPECT;burst=sizeof t->cmd-t->cmd_len;}}
        else v|=STS_VALID;
        if(burst>64)burst=64;
        return v|(uint32_t)burst<<8;}
    case DID_VID:return 0x00011014; // emulated TPM, not Apple's Secure Enclave
    case RID:return 1;
    default:return 0;
    }
}
uint64_t win_tpm_tis_read(void*opaque,uint64_t off,unsigned size){
    WinTpmTis*t=opaque;int loc=(int)(off>>12);unsigned r=off&4095;
    if(loc<0||loc>=5||!size||size>4||r+size>4096)return 0xffffffff;
    uint64_t v=0;
    if(is_fifo(r)){
        for(unsigned i=0;i<size;i++){uint8_t x=0xff;if(loc==t->active&&t->resp_pos<t->resp_len)x=t->resp[t->resp_pos++];v|=(uint64_t)x<<(8*i);}
    }else{
        uint32_t n=reg(t,loc,r&~3u);
        v=n>>(8*(r&3));
        if(size<4)v&=(1ull<<(8*size))-1;
    }return v;
}
static void execute(WinTpmTis*t,int loc){
    t->resp_len=t->resp_pos=0;
    if(t->ready&&!t->expect&&t->cmd_len>=10&&t->cmd_len==t->cmd_expected&&t->process){
        size_t n=sizeof t->resp;
        if(!t->process(t->opaque,(unsigned)loc,t->cmd,t->cmd_len,t->resp,&n)&&n>=10&&n<=sizeof t->resp&&be32(t->resp+2)==n)t->resp_len=n;
    }
    if(!t->resp_len){ // genuine transport/backend failure, not a successful TPM response
        static const uint8_t fail[10]={0x80,1,0,0,0,10,0,0,1,1}; // TPM_RC_FAILURE
        memcpy(t->resp,fail,sizeof fail);t->resp_len=sizeof fail;
    }
    t->ready=t->expect=0;
}
void win_tpm_tis_write(void*opaque,uint64_t off,uint64_t v,unsigned size){
    WinTpmTis*t=opaque;int loc=(int)(off>>12);unsigned r=off&4095;
    if(loc<0||loc>=5||!size||size>4||r+size>4096)return;
    if(r==ACCESS){
        if(v&BEEN_SEIZED)t->seized&=~(1u<<loc);
        if(v&SEIZE&&loc>t->active){if(t->active>=0)t->seized|=1u<<t->active;change(t,loc);}
        else if(v&ACTIVE){if(t->active==loc)change(t,highest(t->pending));else t->pending&=~(1u<<loc);}
        else if(v&REQUEST){if(t->active<0)change(t,loc);else if(t->active!=loc)t->pending|=1u<<loc;}
        return;
    }
    if(loc!=t->active)return;
    if(r==STS){
        if(v&READY){clear(t);t->ready=t->expect=1;}
        else if(v&GO)execute(t,loc);
        else if(v&RETRY&&t->resp_len)t->resp_pos=0;
    }else if(is_fifo(r)&&t->ready&&t->expect){
        for(unsigned i=0;i<size&&t->expect;i++){
            if(t->cmd_len>=sizeof t->cmd){t->expect=0;break;}
            t->cmd[t->cmd_len++]=(uint8_t)(v>>(8*i));
            if(t->cmd_len==6){t->cmd_expected=be32(t->cmd+2);if(t->cmd_expected<10||t->cmd_expected>sizeof t->cmd){t->expect=0;break;}}
            if(t->cmd_expected&&t->cmd_len==t->cmd_expected)t->expect=0;
        }
    }
}
