// SPDX-License-Identifier: GPL-2.0-or-later
#include "nvme.h"
#include "usb_cdrom.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint8_t ram[1<<20],storage[1<<20];
static HvPciDev *dev;
static int level;
static HvRam region;
void *hv_phys_ptr(HvMachine*m,uint64_t a,uint64_t len){(void)m;return a<=sizeof ram&&len<=sizeof ram-a?ram+a:NULL;}
HvRam *hv_ram_lookup(HvMachine*m,uint64_t a){(void)m;return a<sizeof ram?&region:NULL;}
int hv_phys_read(HvMachine*m,uint64_t a,void*b,unsigned l){(void)m;if(a>sizeof ram||l>sizeof ram-a)return -1;memcpy(b,ram+a,l);return 0;}
int hv_phys_write(HvMachine*m,uint64_t a,const void*b,unsigned l){(void)m;if(a>sizeof ram||l>sizeof ram-a)return -1;memcpy(ram+a,b,l);return 0;}
int hv_disk_read(HvDisk*d,uint64_t a,void*b,uint64_t l){if(a>d->size||l>d->size-a)return -1;memcpy(b,storage+a,l);return 0;}
int hv_disk_write(HvDisk*d,uint64_t a,const void*b,uint64_t l){if(d->readonly||a>d->size||l>d->size-a)return -1;memcpy(storage+a,b,l);return 0;}
int hv_disk_flush(HvDisk*d){(void)d;return 0;}
void hv_pci_init(HvPciDev*d,uint16_t v,uint16_t id,uint32_t c,uint16_t sv,uint16_t si){(void)d;(void)v;(void)id;(void)c;(void)sv;(void)si;}
void hv_pci_add_bar(HvPciDev*d,int bar,uint64_t s,int is64){(void)d;(void)bar;(void)s;(void)is64;}
int hv_pcie_attach(HvPcie*p,HvPciDev*d){(void)p;dev=d;return 1;}
void hv_pci_set_intx(HvPciDev*d,int l){(void)d;level=l;}
static void w32(void*p,uint32_t v){memcpy(p,&v,4);}
static void w64(void*p,uint64_t v){memcpy(p,&v,8);}
static void wr(unsigned reg,uint64_t v,unsigned len){dev->bar_write(dev,0,reg,v,len);}
static uint64_t rd(unsigned reg,unsigned len){return dev->bar_read(dev,0,reg,len);}
static unsigned command(unsigned q,unsigned tail,uint8_t op,uint64_t ptr,uint32_t ns,uint32_t d10,uint32_t d11,uint32_t d12){
    unsigned sq=q?0x4000:0x1000,cq=q?0x5000:0x2000;
    uint8_t*c=ram+sq+(tail%4)*64;memset(c,0,64);c[0]=op;c[2]=0x5a;w32(c+4,ns);w64(c+24,ptr);w32(c+40,d10);w32(c+44,d11);w32(c+48,d12);
    wr(0x1000+q*8,(tail+1)%4,4);assert(level);
    unsigned status=(ram[cq+(tail%4)*16+14]|(unsigned)ram[cq+(tail%4)*16+15]<<8)>>1;
    assert(ram[cq+(tail%4)*16+12]==0x5a);
    wr(0x1004+q*8,(tail+1)%4,4);assert(!level);return status;
}
static void usb(HvDisk*d){
    HvUsbCdrom c={.disk=d};uint8_t cbw[31]={0},b[4096];
    memcpy(cbw,"USBC",4);w32(cbw+4,42);w32(cbw+8,4096);cbw[12]=0x80;cbw[14]=10;cbw[15]=0x28;cbw[23]=2;
    memset(storage,0x5c,4096);
    assert(hv_cdrom_out(&c,cbw,16)==16);assert(hv_cdrom_out(&c,cbw+16,15)==15);
    assert(hv_cdrom_in(&c,b,2048)==2048);assert(b[0]==0x5c);
    assert(hv_cdrom_in(&c,b,2048)==2048);assert(b[2047]==0x5c);
    assert(hv_cdrom_in(&c,b,13)==13);assert(!memcmp(b,"USBS",4)&&b[4]==42&&b[12]==0);
    w32(cbw+8,36);cbw[15]=0x12;cbw[19]=36;cbw[14]=6;
    assert(hv_cdrom_out(&c,cbw,31)==31);assert(hv_cdrom_in(&c,b,36)==36);assert(b[0]==5&&b[1]==0x80);
    assert(hv_cdrom_in(&c,b,13)==13);
    w32(cbw+8,2048);cbw[14]=10;cbw[15]=0x28;cbw[17]=0xff;cbw[19]=0;cbw[23]=1;
    assert(hv_cdrom_out(&c,cbw,31)==31);assert(hv_cdrom_in(&c,b,2048)==0);assert(hv_cdrom_in(&c,b,13)==13&&b[12]==1);
}
int main(void){
    HvDisk d={.size=sizeof storage};usb(&d);
    HvNvme*n=hv_nvme_create(NULL,NULL,&d);assert(n);
    assert((rd(0,8)&0xffff)==1023);
    wr(0x24,0x00030003,4);wr(0x28,0x1000,8);wr(0x30,0x2000,8);wr(0x14,0x00460001,4);assert(rd(0x1c,4)==1);
    assert(!command(0,0,6,0x3000,0,1,0,0));assert(!memcmp(ram+0x3000+24,"Henge Virtual NVMe",18));
    assert(!command(0,1,5,0x5000,0,0x30001,3,0));
    assert(!command(0,2,1,0x4000,0,0x30001,0x10001,0));
    memset(ram+0x6000,0xb5,512);
    assert(!command(1,0,1,0x6000,1,17,0,0));assert(storage[17*512]==0xb5);
    assert(!command(1,1,2,0x7000,1,17,0,0));assert(ram[0x7000]==0xb5&&ram[0x71ff]==0xb5);
    assert(!command(1,2,0,0,1,0,0,0));
    assert(command(1,3,2,0x7000,1,0xffff,0,0)==0x80);
    assert(!command(1,4,2,0x7000,1,17,0,0));
    free(n);puts("PASS: USB DVD-ROM BOT/READ/INQUIRY and NVMe identify, queue creation, write/read/flush, bounds and phase wrap");return 0;
}
