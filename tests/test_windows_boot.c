/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "virt_platform.h"
#include "fw_cfg.h"
#include "acpi.h"
#include "pflash.h"
#include "ram_backing.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
static uint8_t ram[65536];
static uint32_t be32(const uint8_t*p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static uint32_t le32(const uint8_t*p){return (uint32_t)p[3]<<24|(uint32_t)p[2]<<16|(uint32_t)p[1]<<8|p[0];}
static uint64_t le64(const uint8_t*p){return le32(p)|(uint64_t)le32(p+4)<<32;}
static void putbe32(uint8_t*p,uint32_t x){for(unsigned i=0;i<4;i++)p[3-i]=x>>(8*i);}
static void putbe64(uint8_t*p,uint64_t x){putbe32(p,x>>32);putbe32(p+4,x);}
static void putle64(uint8_t*p,uint64_t x){for(unsigned i=0;i<8;i++)p[i]=x>>(8*i);}
static uint64_t swap(uint64_t x){uint64_t v=0;for(int i=0;i<8;i++){v=(v<<8)|(x&255);x>>=8;}return v;}
static int read_ram(void *unused,uint64_t pa,void*dst,size_t n){
    (void)unused;if(pa<WIN_RAM_BASE||pa-WIN_RAM_BASE>sizeof ram||n>sizeof ram-(pa-WIN_RAM_BASE))return -1;
    memcpy(dst,ram+pa-WIN_RAM_BASE,n);return 0;
}
static int write_ram(void *unused,uint64_t pa,const void*src,size_t n){
    (void)unused;if(pa<WIN_RAM_BASE||pa-WIN_RAM_BASE>sizeof ram||n>sizeof ram-(pa-WIN_RAM_BASE))return -1;
    memcpy(ram+pa-WIN_RAM_BASE,src,n);return 0;
}
static unsigned dma(WinFwCfg*fw,uint32_t select_op,uint32_t len,uint64_t address,int split){
    putbe32(ram,select_op);putbe32(ram+4,len);putbe64(ram+8,address);
    if(split){win_fwcfg_write(fw,16,0,4);win_fwcfg_write(fw,20,(uint32_t)(swap(WIN_RAM_BASE)>>32),4);}
    else win_fwcfg_write(fw,16,swap(WIN_RAM_BASE),8);
    return be32(ram);
}
static unsigned sum(const uint8_t*p,size_t n){unsigned k=0;for(size_t i=0;i<n;i++)k+=p[i];return k&255;}
static void test_acpi(WinAcpi*a,unsigned cpus,int tpm){
    assert(win_acpi_build_config(a,cpus,tpm)==0);assert(a->tables_len<sizeof a->tables);
    assert(a->loader_len%128==0);assert(!memcmp(a->rsdp,"RSD PTR ",8));
    /* Simulate EDK2 table-loader relocation and checksum commands. */
    const uint64_t base=UINT64_C(0x123400000);
    for(size_t n=0;n<a->loader_len;n+=128){
        uint8_t *p=a->loader+n;unsigned op=le32(p);
        if(op==1){assert(le32(p+60)==16&&p[64]==1);}
        else if(op==2){
            uint8_t*dest=!strcmp((char*)p+4,"etc/acpi/tables")?a->tables:a->rsdp;
            uint32_t offset=le32(p+116);assert(p[120]==8);assert(!strcmp((char*)p+60,"etc/acpi/tables"));
            size_t size=dest==a->tables?a->tables_len:sizeof a->rsdp;assert(offset<=size&&8<=size-offset);
            putle64(dest+offset,le64(dest+offset)+base);
        }else if(op==3){
            uint8_t*d=!strcmp((char*)p+4,"etc/acpi/tables")?a->tables:a->rsdp;
            size_t size=d==a->tables?a->tables_len:sizeof a->rsdp;
            uint32_t off=le32(p+60),start=le32(p+64),len=le32(p+68);
            assert(off<size&&start<=size&&len<=size-start);
            d[off]-=sum(d+start,len);assert(sum(d+start,len)==0);
        }else assert(0);
    }
    assert(sum(a->rsdp,20)==0&&sum(a->rsdp,36)==0);
    uint64_t xsdt=le64(a->rsdp+24)-base;assert(xsdt<a->tables_len);
    const uint8_t*x=a->tables+xsdt;assert(!memcmp(x,"XSDT",4)&&le32(x+4)==68+8*(unsigned)tpm&&sum(x,68+8*tpm)==0);
    const char*sig[]={"FACP","APIC","GTDT","MCFG","TPM2"};
    for(unsigned i=0;i<4u+(unsigned)tpm;i++){
        uint64_t off=le64(x+36+i*8)-base;assert(off<a->tables_len);
        const uint8_t*t=a->tables+off;assert(!memcmp(t,sig[i],4)&&sum(t,le32(t+4))==0);
        if(i==1){assert(le32(t+4)==44+80*cpus+24+16);for(unsigned j=0;j<cpus;j++){const uint8_t*g=t+44+80*j;assert(g[0]==11&&g[1]==80&&le32(g+8)==j&&le64(g+68)==j);}}
        if(i==4){assert(le32(t+4)==52&&le32(t+48)==6);}
        if(i==0){
            uint64_t dsdt=le64(t+140)-base;assert(dsdt<a->tables_len);assert(!memcmp(a->tables+dsdt,"DSDT",4));
            const uint8_t*d=a->tables+dsdt;size_t bytes=le32(d+4);int high_window=0;
            for(size_t k=36;k+46<=bytes;k++)if(d[k]==0x8a&&d[k+1]==43&&d[k+2]==0&&le64(d+k+14)==WIN_PCI64_MMIO){
                assert(d[k+4]==0x0c&&d[k+5]==7);
                assert(le64(d+k+22)==WIN_PCI64_MMIO+WIN_PCI64_MMIO_SIZE-1&&le64(d+k+38)==WIN_PCI64_MMIO_SIZE);
                high_window++;
            }
            assert(high_window==1);
        }
    }
    /* Fresh unrelocated tables are what the actual guest receives. */
    assert(win_acpi_build_config(a,cpus,tpm)==0);
}
static void test_dma(void){
    WinAcpi a;test_acpi(&a,4,1);test_acpi(&a,1,0);
    WinFwCfg fw;win_fwcfg_init(&fw,WIN_RAM_BASE,sizeof ram,NULL,read_ram,write_ram);
    assert(win_acpi_register(&a,&fw)==0);
    win_fwcfg_write(&fw,8,0x0100,2);assert(win_fwcfg_read(&fw,0,4)==3);
    assert(dma(&fw,0x190000|8|2,4,WIN_RAM_BASE+256,1)==0);
    assert(be32(ram+256)==4);
    assert(dma(&fw,0x190000|8|2,68,WIN_RAM_BASE+256,0)==0);
    assert(!strcmp((char*)ram+256+4+8,"etc/ramfb"));
    uint8_t *fb=ram+512;putbe64(fb,WIN_RAM_BASE+4096);putbe32(fb+8,WIN_RAMFB_XRGB);
    putbe32(fb+12,0);putbe32(fb+16,64);putbe32(fb+20,64);putbe32(fb+24,256);
    assert(dma(&fw,0x200000|8|16,28,WIN_RAM_BASE+512,0)==0);
    assert(fw.frame.addr==WIN_RAM_BASE+4096&&fw.frame.width==64&&fw.frame.stride==256);
    putbe32(fb+24,1);assert(dma(&fw,0x200000|8|16,28,WIN_RAM_BASE+512,0)==1);
    assert(fw.frame.stride==256);
    assert(dma(&fw,0x190000|8|2,64,UINT64_MAX-7,0)==1);
    assert(dma(&fw,0x210000|8|16,28,WIN_RAM_BASE+512,0)==1);
}
static void test_flash(void){
    char directory[]="/tmp/henge-vars-XXXXXX";assert(mkdtemp(directory));
    char path[256];snprintf(path,sizeof path,"%s/vars.fd",directory);
    WinPflash f;assert(win_pflash_open(&f,path,NULL)==0);
    assert(win_pflash_read(&f,0,4)==UINT32_MAX);
    win_pflash_write(&f,0,0x00980098,4);
    assert(win_pflash_read(&f,0x10*4,4)==0x00510051);
    win_pflash_write(&f,0,0x00ff00ff,4);
    win_pflash_write(&f,4,0x00400040,4);win_pflash_write(&f,4,0x12345678,4);
    win_pflash_write(&f,0,0xff,4);assert(win_pflash_read(&f,4,4)==0x12345678);
    win_pflash_close(&f);assert(win_pflash_open(&f,path,NULL)==0);
    assert(win_pflash_read(&f,4,4)==0x12345678);
    win_pflash_write(&f,0,0x20,4);win_pflash_write(&f,0,0xd0,4);win_pflash_write(&f,0,0xff,4);
    assert(win_pflash_read(&f,4,4)==UINT32_MAX);win_pflash_close(&f);unlink(path);rmdir(directory);
}
static void test_ram(void){
    WinRam r;char error[256];
    assert(win_ram_open(&r,128ull<<20,2ull<<30,WIN_RAM_PHYSICAL,"/tmp",error,sizeof error)==0);
    assert(!r.file_backed);((volatile uint8_t*)r.data)[4096]=0xaa;assert(((uint8_t*)r.data)[4096]==0xaa);win_ram_close(&r);
    assert(win_ram_open(&r,128ull<<20,768ull<<20,WIN_RAM_PHYSICAL,"/tmp",error,sizeof error)==-1);
    assert(win_ram_open(&r,128ull<<20,800ull<<20,WIN_RAM_AUTO,"/tmp",error,sizeof error)==0);
    assert(r.file_backed&&r.fd>=0);((uint8_t*)r.data)[4096]=0x5a;
    struct stat st;assert(!fstat(r.fd,&st)&&st.st_size==(128ll<<20));
    assert(fcntl(r.fd,F_GETFD)&FD_CLOEXEC);
    assert(win_ram_writeback(&r,64u<<20)==0);
    uint8_t b=0;assert(pread(r.fd,&b,1,4096)==1&&b==0x5a);
    win_ram_close(&r);
    /* A large mapping (or chunked fallback) must keep the correct file offset
       and contiguous guest address space across a 256 MiB boundary. */
    int opened=win_ram_open(&r,384ull<<20,2ull<<30,WIN_RAM_FILE,"/tmp",error,sizeof error);
    if(opened)fprintf(stderr,"Large RAM mapping failed: %s\n",error);
    assert(opened==0);
    uint8_t *data=r.data; data[(256ull<<20)-1]=0x37;data[256ull<<20]=0x91;
    uint8_t pair[2]={0};assert(pread(r.fd,pair,2,(256ull<<20)-1)==2);
    assert(pair[0]==0x37 && pair[1]==0x91);
    errno=0;assert(win_ram_writeback(&r,1)==-1&&errno==EINVAL&&r.writeback_offset==0);
    /* Six bounded requests cover the mapping, including the chunk boundary,
       then wrap around. Writeback must preserve guest bytes. */
    for(unsigned i=0;i<6;i++)assert(win_ram_writeback(&r,64u<<20)==0);
    assert(r.writeback_offset==0);
    assert(data[(256ull<<20)-1]==0x37 && data[256ull<<20]==0x91);
    assert(pread(r.fd,pair,2,(256ull<<20)-1)==2&&pair[0]==0x37&&pair[1]==0x91);
    win_ram_close(&r);
    assert(r.data==NULL&&r.fd==-1&&r.size==0);
    assert(win_ram_writeback(&r,64u<<20)==-1);
    assert(win_ram_open(&r,128ull<<20,512ull<<20,WIN_RAM_FILE,"/tmp",error,sizeof error)==-1);
    assert(win_ram_open(&r,128ull<<20,2ull<<30,WIN_RAM_FILE,"/no/such/path",error,sizeof error)==-1);
    assert(strstr(error,"errno")!=NULL);
}
int main(void){
    test_dma();test_flash();test_ram();
    puts("PASS: ACPI relocation/checksums, fw_cfg DMA, RAMFB validation, persistent CFI flash, reserved disk-backed RAM and bounded writeback");
}
