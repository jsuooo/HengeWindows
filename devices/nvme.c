// SPDX-License-Identifier: GPL-2.0-or-later
#include "nvme.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#define NQ 9
#define MQ 1024
#define PAGE 4096
#define MAX_XFER (128*1024)
typedef struct {uint64_t base;uint16_t size,head,tail,cqid;uint8_t phase,irq;} Queue;
struct HvNvme {
    HvPciDev pci;
    HvMachine *m;HvDisk *disk;
    uint32_t cc,csts,aqa,mask;
    uint64_t asq,acq;
    Queue sq[NQ],cq[NQ];
};
static uint32_t get32(const void*p){uint32_t v;memcpy(&v,p,4);return v;}
static uint64_t get64(const void*p){uint64_t v;memcpy(&v,p,8);return v;}
static void put16(void*p,uint16_t v){memcpy(p,&v,2);}
static void put32(void*p,uint32_t v){memcpy(p,&v,4);}
static void put64(void*p,uint64_t v){memcpy(p,&v,8);}
static void strfield(uint8_t*p,unsigned n,const char*s){memset(p,' ',n);size_t l=strlen(s);memcpy(p,s,l<n?l:n);}
static void irq(HvNvme*n){
    int level=0;for(unsigned i=0;i<NQ;i++)if(n->cq[i].irq&&n->cq[i].head!=n->cq[i].tail)level=1;
    hv_pci_set_intx(&n->pci,level&&!(n->mask&1));
}
static int mem_read(HvNvme*n,uint64_t pa,void*buf,unsigned len){
    if(!len||!hv_phys_ptr(n->m,pa,len))return -1;
    return hv_phys_read(n->m,pa,buf,len);
}
static int mem_write(HvNvme*n,uint64_t pa,const void*buf,unsigned len){
    HvRam*r=hv_ram_lookup(n->m,pa);
    if(!len||!r||r->readonly||!hv_phys_ptr(n->m,pa,len))return -1;
    return hv_phys_write(n->m,pa,buf,len);
}
static int dma(HvNvme*n,const uint8_t*cmd,uint8_t*buf,unsigned len,int to_guest){
    uint64_t p1=get64(cmd+24),p2=get64(cmd+32);unsigned pos=0,first=PAGE-(p1&(PAGE-1));
    if(!p1||(p1&3)||len>MAX_XFER)return -1;
    while(pos<len){
        unsigned chunk;uint64_t pa;
        if(!pos){pa=p1;chunk=first;}
        else if(len-first<=PAGE){pa=p2;chunk=PAGE;if(pa&(PAGE-1))return -1;}
        else {unsigned index=(pos-first)/PAGE;
            if(!p2||(p2&(PAGE-1))||mem_read(n,p2+8ull*index,&pa,8)||!pa||(pa&(PAGE-1)))return -1;
            chunk=PAGE;}
        if(!pa)return -1;
        if(chunk>len-pos)chunk=len-pos;
        if(to_guest?mem_write(n,pa,buf+pos,chunk):mem_read(n,pa,buf+pos,chunk))return -1;
        pos+=chunk;
    }return 0;
}
static unsigned identify(HvNvme*n,const uint8_t*c){
    uint8_t b[4096]={0};uint32_t ns=get32(c+4);uint8_t cns=c[40];
    uint64_t blocks=n->disk->size/512;
    switch(cns){
    case 0:if(ns!=1)return 0x0b;put64(b,blocks);put64(b+8,blocks);put64(b+16,blocks);b[128+2]=9;break;
    case 1:
        put16(b,0x1b36);put16(b+2,0x1b36);strfield(b+4,20,"HENGE000000000000001");strfield(b+24,40,"Henge Virtual NVMe");strfield(b+64,8,"1.0");
        b[77]=5;put16(b+78,1);put32(b+80,0x00010300);
        b[258]=3;b[259]=3;b[261]=0;b[262]=0;b[263]=0;
        b[512]=0x66;b[513]=0x44;put16(b+514,MQ);put32(b+516,1);
        put16(b+520,8); // Write Zeroes
        break;
    case 2:if(ns==0)put32(b,1);break;
    case 3:if(ns!=1)return 0x0b;b[0]=3;b[1]=16;memcpy(b+4,"Henge-NVMe-Disk1",16);break;
    default:return 2;
    }return dma(n,c,b,sizeof b,1)?4:0;
}
static unsigned admin(HvNvme*n,const uint8_t*c,uint32_t*result){
    uint32_t v=get32(c+40),w=get32(c+44);unsigned id=v&0xffff,size=(v>>16)+1;
    uint64_t pa=get64(c+24);
    switch(c[0]){
    case 0x06:return identify(n,c);
    case 0x05: // create CQ, physically contiguous, legacy vector 0
        if(!id||id>=NQ||size>MQ||size<2||!(w&1)||(w>>16)||!pa||(pa&(PAGE-1))||n->cq[id].size)return 2;
        n->cq[id]=(Queue){.base=pa,.size=size,.phase=1,.irq=(w>>1)&1};return 0;
    case 0x01: // create SQ
        if(!id||id>=NQ||size>MQ||size<2||!(w&1)||!(w>>16)||(w>>16)>=NQ||!n->cq[w>>16].size||!pa||(pa&(PAGE-1))||n->sq[id].size)return 2;
        n->sq[id]=(Queue){.base=pa,.size=size,.cqid=w>>16};return 0;
    case 0x00:if(!id||id>=NQ||!n->sq[id].size)return 2;n->sq[id]=(Queue){0};return 0;
    case 0x04:if(!id||id>=NQ||!n->cq[id].size)return 2;for(unsigned i=1;i<NQ;i++)if(n->sq[i].size&&n->sq[i].cqid==id)return 2;n->cq[id]=(Queue){0};return 0;
    case 0x09:case 0x0a:
        switch(v&255){
        case 7:*result=(NQ-2)|((NQ-2)<<16);if(c[0]==9){unsigned a=w&65535,b=w>>16;if(a>NQ-2)a=NQ-2;if(b>NQ-2)b=NQ-2;*result=a|b<<16;}return 0;
        case 1:case 2:case 4:case 5:case 6:case 8:case 9:case 0xb:return 0;
        default:return 2;}
    case 0x02:{
        uint32_t dwords=((w&65535)<<16)|(v>>16);if(dwords>=MAX_XFER/4)return 2;
        unsigned bytes=(dwords+1)*4;uint8_t*b=calloc(1,bytes);if(!b)return 6;
        if((v&255)==2&&bytes>=8){put16(b+1,300);b[3]=100;b[4]=10;}
        else if((v&255)!=1&&(v&255)!=2&&(v&255)!=3){free(b);return 2;}
        unsigned rc=dma(n,c,b,bytes,1)?4:0;free(b);return rc;}
    case 0x08:*result=1;return 0;
    case 0x18:return 0;
    default:return 1;
    }
}
static unsigned io(HvNvme*n,const uint8_t*c){
    if(get32(c+4)!=1&&!(c[0]==0&&get32(c+4)==UINT32_MAX))return 0x0b;
    if(c[0]==0)return hv_disk_flush(n->disk)?6:0;
    if(c[0]!=1&&c[0]!=2&&c[0]!=8)return 1;
    uint64_t lba=get64(c+40),blocks=(get32(c+48)&65535)+1,total=n->disk->size/512;
    if(lba>total||blocks>total-lba)return 0x80;
    unsigned len=(unsigned)blocks*512;if(len>MAX_XFER)return 2;
    uint8_t*b=malloc(len);if(!b)return 6;
    unsigned rc=0;
    if(c[0]==2){if(hv_disk_read(n->disk,lba*512,b,len)||dma(n,c,b,len,1))rc=4;}
    else if(c[0]==1){if(dma(n,c,b,len,0)||hv_disk_write(n->disk,lba*512,b,len))rc=4;}
    else{memset(b,0,len);if(hv_disk_write(n->disk,lba*512,b,len))rc=4;}
    if(!rc&&c[0]!=2&&(get32(c+48)&(1u<<30))&&hv_disk_flush(n->disk))rc=6;
    free(b);return rc;
}
static void process(HvNvme*n,unsigned id){
    Queue*s=&n->sq[id];if(!s->size||s->cqid>=NQ)return;Queue*q=&n->cq[s->cqid];
    if(!q->size)return;
    while(s->head!=s->tail){
        unsigned next=(q->tail+1)%q->size;if(next==q->head)break;
        uint8_t cmd[64],entry[16]={0};uint32_t result=0;
        if(mem_read(n,s->base+64ull*s->head,cmd,64)){n->csts|=2;break;}
        s->head=(s->head+1)%s->size;
        // AER stays pending: no namespace changes, no asynchronous events.
        if(!id&&cmd[0]==0x0c)continue;
        unsigned rc=id?io(n,cmd):admin(n,cmd,&result);
        put32(entry,result);put16(entry+8,s->head);put16(entry+10,id);memcpy(entry+12,cmd+2,2);
        put16(entry+14,(uint16_t)((rc<<1)|q->phase));
        if(mem_write(n,q->base+16ull*q->tail,entry,16)){n->csts|=2;break;}
        q->tail=next;if(!next)q->phase^=1;
    }irq(n);
}
static uint64_t rd(HvPciDev*d,int bar,uint64_t off,unsigned size){
    HvNvme*n=d->opaque;if(bar)return 0;
    uint64_t v=0;switch(off&~3ull){
    case 0:v=0x000000200a0103ffull;break; // MQES 1023, CQR, timeout 5s, NVM CSS
    case 4:v=0x20;break;
    case 8:v=0x00010300;break;
    case 0xc:case 0x10:v=n->mask;break;
    case 0x14:v=n->cc;break;case 0x1c:v=n->csts;break;case 0x24:v=n->aqa;break;
    case 0x28:v=n->asq;break;case 0x2c:v=n->asq>>32;break;
    case 0x30:v=n->acq;break;case 0x34:v=n->acq>>32;break;
    }v>>=8*(off&3);return size==8?v:v&((1ull<<(8*size))-1);
}
static void wr(HvPciDev*d,int bar,uint64_t off,uint64_t v,unsigned size){
    HvNvme*n=d->opaque;if(bar)return;
    switch(off){
    case 0xc:n->mask|=(uint32_t)v;irq(n);break;
    case 0x10:n->mask&=~(uint32_t)v;irq(n);break;
    case 0x14:{
        uint32_t old=n->cc;n->cc=v;
        if(!(v&1)){n->csts=0;memset(n->sq,0,sizeof n->sq);memset(n->cq,0,sizeof n->cq);irq(n);}
        else if(!(old&1)){
            unsigned as=(n->aqa&4095)+1,ac=((n->aqa>>16)&4095)+1;
            if(as>MQ||ac>MQ||as<2||ac<2||!n->asq||!n->acq||(n->asq&(PAGE-1))||(n->acq&(PAGE-1))||((v>>7)&15)||((v>>16)&15)!=6||((v>>20)&15)!=4){n->csts=2;break;}
            n->sq[0]=(Queue){.base=n->asq,.size=as};n->cq[0]=(Queue){.base=n->acq,.size=ac,.phase=1,.irq=1};n->csts=1;
        }
        if(v&(3u<<14)){hv_disk_flush(n->disk);n->csts=(n->csts&3)|8;}break;}
    case 0x24:n->aqa=v;break;
    case 0x28:n->asq=size==8?v:(n->asq&0xffffffff00000000ull)|(uint32_t)v;break;
    case 0x2c:n->asq=(n->asq&0xffffffffull)|((uint64_t)(uint32_t)v<<32);break;
    case 0x30:n->acq=size==8?v:(n->acq&0xffffffff00000000ull)|(uint32_t)v;break;
    case 0x34:n->acq=(n->acq&0xffffffffull)|((uint64_t)(uint32_t)v<<32);break;
    default:
        if(!(n->csts&1)||off<0x1000||off>=0x1000+8*NQ||(off&3))return;
        unsigned id=(unsigned)(off-0x1000)/8;
        if(off&4){Queue*q=&n->cq[id];if(v<q->size){q->head=v;for(unsigned i=0;i<NQ;i++)if(n->sq[i].size&&n->sq[i].cqid==id)process(n,i);}}
        else if(v<n->sq[id].size){n->sq[id].tail=v;process(n,id);}
        irq(n);break;
    }
}
HvNvme *hv_nvme_create(HvMachine*m,HvPcie*p,HvDisk*d){
    HvNvme*n=calloc(1,sizeof *n);if(!n)return NULL;n->m=m;n->disk=d;
    hv_pci_init(&n->pci,0x1b36,0x0010,0x01080202,0x1b36,0x0010);
    n->pci.opaque=n;n->pci.bar_read=rd;n->pci.bar_write=wr;hv_pci_add_bar(&n->pci,0,0x4000,1);
    if(hv_pcie_attach(p,&n->pci)<0){free(n);return NULL;}return n;
}
