/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "virt_platform.h"
#include <string.h>
#include <stdio.h>

typedef struct { unsigned char data[8192], strings[1024]; size_t n, ns; int error; } Dtb;
static void be32(unsigned char *p, uint32_t x) { p[0]=x>>24; p[1]=x>>16; p[2]=x>>8; p[3]=x; }
static void bytes(Dtb *d, const void *p, size_t n) {
    if (d->error || n > sizeof(d->data)-d->n) { d->error=1; return; }
    memcpy(d->data+d->n,p,n); d->n+=n;
}
static void word(Dtb *d, uint32_t x) { unsigned char b[4]; be32(b,x); bytes(d,b,4); }
static void align4(Dtb *d) { unsigned char z[3]={0}; bytes(d,z,(4-d->n%4)%4); }
static uint32_t name(Dtb *d,const char *s) {
    for(size_t i=0;i<d->ns;i+=strlen((char*)d->strings+i)+1)
        if(!strcmp((char*)d->strings+i,s)) return (uint32_t)i;
    size_t n=strlen(s)+1; uint32_t off=(uint32_t)d->ns;
    if(n>sizeof(d->strings)-d->ns) {d->error=1;return 0;}
    memcpy(d->strings+d->ns,s,n);d->ns+=n;return off;
}
static void begin(Dtb *d,const char *s){word(d,1);bytes(d,s,strlen(s)+1);align4(d);}
static void end(Dtb *d){word(d,2);}
static void prop(Dtb *d,const char *s,const void *p,size_t n){word(d,3);word(d,(uint32_t)n);word(d,name(d,s));bytes(d,p,n);align4(d);}
static void str(Dtb *d,const char *s,const char *v){prop(d,s,v,strlen(v)+1);}
static void cells(Dtb *d,const char *s,const uint32_t *v,size_t n){
    if(n>256){d->error=1;return;} unsigned char b[1024];for(size_t i=0;i<n;i++)be32(b+4*i,v[i]);prop(d,s,b,n*4);
}
#define C(d,s,...) cells(d,s,(uint32_t[]){__VA_ARGS__},sizeof((uint32_t[]){__VA_ARGS__})/4)
#define REG(d,b,n) C(d,"reg",(uint32_t)((b)>>32),(uint32_t)(b),(uint32_t)((n)>>32),(uint32_t)(n))
size_t win_build_fdt_config(void *buffer,size_t capacity,uint64_t ram_bytes,unsigned cpus,int tpm){
    if(!buffer || !cpus || cpus>WIN_MAX_CPUS || ram_bytes < (64ull<<20) || ram_bytes > (16ull<<30) || ram_bytes%16384) return 0;
    Dtb d={0}; Dtb *p=&d;
    begin(p,""); C(p,"#address-cells",2); C(p,"#size-cells",2); C(p,"interrupt-parent",1);
    str(p,"compatible","linux,dummy-virt");str(p,"model","Henge Windows ARM64 experimental virt");
    begin(p,"chosen");str(p,"stdout-path","/pl011@9000000");end(p);
    begin(p,"memory@40000000");str(p,"device_type","memory");REG(p,WIN_RAM_BASE,ram_bytes);end(p);
    begin(p,"cpus");C(p,"#address-cells",1);C(p,"#size-cells",0);
    for(unsigned i=0;i<cpus;i++){
        char node[24];snprintf(node,sizeof node,"cpu@%x",i);
        begin(p,node);str(p,"device_type","cpu");str(p,"compatible","arm,armv8");C(p,"reg",i);str(p,"enable-method","psci");end(p);
    }end(p);
    /* EDK2 ArmVirtQemuMonitorLib explicitly looks for arm,psci-0.2,
       even when the underlying PSCI implementation is version 1.0. */
    static const char psci_compat[]="arm,psci-1.0\0arm,psci-0.2\0arm,psci";
    begin(p,"psci");prop(p,"compatible",psci_compat,sizeof psci_compat);str(p,"method","hvc");end(p);
    begin(p,"intc@8000000");str(p,"compatible","arm,gic-v3");C(p,"#interrupt-cells",3);C(p,"#address-cells",0);C(p,"phandle",1);prop(p,"interrupt-controller","",0);
    C(p,"reg",0,(uint32_t)WIN_GICD,0,0x10000,0,(uint32_t)WIN_GICR,0,0x20000*cpus);end(p);
    begin(p,"timer");str(p,"compatible","arm,armv8-timer");C(p,"interrupts",1,13,4,1,14,4,1,11,4,1,10,4);prop(p,"always-on","",0);end(p);
    begin(p,"apb-clock");str(p,"compatible","fixed-clock");C(p,"#clock-cells",0);C(p,"clock-frequency",24000000);C(p,"phandle",2);end(p);
    begin(p,"pl011@9000000");static const char uart[]="arm,pl011\0arm,primecell";prop(p,"compatible",uart,sizeof uart);
    REG(p,WIN_UART,UINT64_C(0x1000));C(p,"interrupts",0,WIN_UART_IRQ-32,4);C(p,"clocks",2,2);
    static const char clock_names[]="uartclk\0apb_pclk";prop(p,"clock-names",clock_names,sizeof clock_names);end(p);
    begin(p,"pl031@9010000");static const char rtc[]="arm,pl031\0arm,primecell";prop(p,"compatible",rtc,sizeof rtc);
    REG(p,WIN_RTC,UINT64_C(0x1000));C(p,"interrupts",0,WIN_RTC_IRQ-32,4);C(p,"clocks",2);str(p,"clock-names","apb_pclk");end(p);
    begin(p,"flash@0");str(p,"compatible","cfi-flash");C(p,"reg",0,0,0,0x04000000,0,0x04000000,0,0x04000000);C(p,"bank-width",4);end(p);
    begin(p,"fw-cfg@9020000");str(p,"compatible","qemu,fw-cfg-mmio");REG(p,WIN_FWCFG,UINT64_C(0x18));end(p);
    if(tpm){begin(p,"tpm@c000000");str(p,"compatible","tcg,tpm-tis-mmio");REG(p,WIN_TPM_BASE,WIN_TPM_SIZE);end(p);}
    begin(p,"pcie@3f000000");str(p,"compatible","pci-host-ecam-generic");str(p,"device_type","pci");
    C(p,"#address-cells",3);C(p,"#size-cells",2);C(p,"#interrupt-cells",1);C(p,"bus-range",0,0);
    REG(p,WIN_PCI_ECAM,WIN_PCI_ECAM_SIZE);
    C(p,"ranges",0x02000000,0,(uint32_t)WIN_PCI_MMIO,0,(uint32_t)WIN_PCI_MMIO,0,(uint32_t)WIN_PCI_MMIO_SIZE,
      0x43000000,(uint32_t)(WIN_PCI64_MMIO>>32),0,(uint32_t)(WIN_PCI64_MMIO>>32),0,(uint32_t)(WIN_PCI64_MMIO_SIZE>>32),0);
    C(p,"interrupt-map-mask",0xf800,0,0,7);
    uint32_t map[8*4*8];size_t k=0;
    for(uint32_t dev=0;dev<8;dev++)for(uint32_t pin=1;pin<=4;pin++){
        uint32_t entry[]={dev<<11,0,0,pin,1,0,WIN_PCI_IRQ-32+dev,4};
        memcpy(map+k,entry,sizeof entry);k+=8;
    }
    cells(p,"interrupt-map",map,8*4*8);prop(p,"dma-coherent","",0);end(p);
    end(p);word(p,9);
    size_t total=56+d.n+d.ns;if(d.error||capacity<total)return 0;
    unsigned char *b=buffer;memset(b,0,total);
    uint32_t header[]={0xd00dfeed,(uint32_t)total,56,(uint32_t)(56+d.n),40,17,16,0,(uint32_t)d.ns,(uint32_t)d.n};
    for(size_t i=0;i<10;i++)be32(b+4*i,header[i]);
    memcpy(b+56,d.data,d.n);memcpy(b+56+d.n,d.strings,d.ns);return total;
}
size_t win_build_fdt(void *buffer,size_t capacity,uint64_t ram_bytes){return win_build_fdt_config(buffer,capacity,ram_bytes,1,0);}
int win_firmware_valid(const void *prefix,size_t prefix_len,uint64_t size){
    if(!prefix || prefix_len<4 || size<4 || size>WIN_FLASH_SIZE || size%4)return 0;
    const unsigned char *p=prefix;
    if(!memcmp(p,"MZ",2) || !memcmp(p,"QFI\xfb",4) || !memcmp(p,"vhdx",4))return 0;
    /* ISO9660 has its primary descriptor at byte 32768. */
    if(prefix_len>=32774 && !memcmp(p+32769,"CD001",5))return 0;
    return 1;
}
size_t win_build_probe(void *buffer,size_t capacity){
    const char msg[]="Henge ARM64 board: UART OK; PSCI shutdown\r\n";
    size_t words=1+2*(sizeof(msg)-1)+4;
    if(!buffer||capacity<words*4)return 0;
    unsigned char *p=buffer;size_t n=0;
#define EMIT(x) do{uint32_t w=(x);p[n++]=w;p[n++]=w>>8;p[n++]=w>>16;p[n++]=w>>24;}while(0)
    EMIT(0xd2a12001u); /* movz x1,#0x900,lsl #16: PL011 MMIO */
    for(size_t i=0;i<sizeof(msg)-1;i++){EMIT(0x52800000u|((uint32_t)(unsigned char)msg[i]<<5));EMIT(0xb9000020u);} /* mov w0; str w0,[x1] */
    EMIT(0x52800100u); /* movz w0,#8 */
    EMIT(0x72b08000u); /* movk w0,#0x8400,lsl #16: PSCI SYSTEM_OFF */
    EMIT(0xd4000002u); /* hvc #0 */
    EMIT(0x14000000u); /* b . */
#undef EMIT
    return n;
}
