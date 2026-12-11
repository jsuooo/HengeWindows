/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "virt_platform.h"
#include "fw_cfg.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint32_t be(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static uint32_t le(const unsigned char *p){return (uint32_t)p[3]<<24|(uint32_t)p[2]<<16|(uint32_t)p[1]<<8|p[0];}
static void fdt_test(uint64_t ram,unsigned cpus,int tpm){
    unsigned char dt[WIN_FDT_CAP];size_t n=win_build_fdt_config(dt,sizeof dt,ram,cpus,tpm);
    assert(n>56 && be(dt)==0xd00dfeed && be(dt+4)==n);
    uint32_t start=be(dt+8),s=be(dt+12),ss=be(dt+32),structure=be(dt+36);
    assert(start==56 && start+structure==s && s+ss==n);
    char node[64]=""; int depth=0, ended=0,found_memory=0,found_psci=0,found_psci_compat=0,found_pci=0,found_uart=0,found_cpus=0,found_tpm=0;
    size_t i=start;
    while(i<s){
        uint32_t token=be(dt+i);i+=4;
        if(token==1){size_t len=strnlen((char*)dt+i,s-i);assert(len<s-i && len<sizeof node);memcpy(node,dt+i,len+1);i+=(len+4)&~3u;depth++;}
        else if(token==2){assert(depth>0);depth--;}
        else if(token==3){
            assert(i+8<=s);
            uint32_t l=be(dt+i),o=be(dt+i+4);i+=8;assert(o<ss && i+l<=s);
            const char *key=(char*)dt+s+o;
            assert(memchr(key,0,ss-o));
            if(!strncmp(node,"cpu@",4)&&!strcmp(key,"reg")){assert(l==4&&be(dt+i)<cpus);found_cpus++;}
            if(!strcmp(node,"tpm@c000000")&&!strcmp(key,"reg")){assert(l==16&&be(dt+i+4)==WIN_TPM_BASE&&be(dt+i+12)==WIN_TPM_SIZE);found_tpm++;}
            if(!strcmp(node,"memory@40000000") && !strcmp(key,"reg")){
                assert(l==16 && be(dt+i)==0 && be(dt+i+4)==WIN_RAM_BASE);
                assert(((uint64_t)be(dt+i+8)<<32|be(dt+i+12))==ram);found_memory++;
            }
            if(!strcmp(node,"psci") && !strcmp(key,"compatible")){
                static const char expected[]="arm,psci-1.0\0arm,psci-0.2\0arm,psci";
                assert(l==sizeof expected&&!memcmp(dt+i,expected,l));found_psci_compat++;
            }
            if(!strcmp(node,"psci") && !strcmp(key,"method")){assert(l==4&&!memcmp(dt+i,"hvc",4));found_psci++;}
            if(!strcmp(node,"pcie@3f000000")&&!strcmp(key,"reg")){assert(l==16&&be(dt+i+4)==WIN_PCI_ECAM);found_pci++;}
            if(!strcmp(node,"pcie@3f000000")&&!strcmp(key,"ranges")){
                assert(l==56&&be(dt+i+28)==0x43000000);
                assert(((uint64_t)be(dt+i+32)<<32|be(dt+i+36))==WIN_PCI64_MMIO);
                assert(((uint64_t)be(dt+i+40)<<32|be(dt+i+44))==WIN_PCI64_MMIO);
                assert(((uint64_t)be(dt+i+48)<<32|be(dt+i+52))==WIN_PCI64_MMIO_SIZE);
            }
            if(!strcmp(node,"pcie@3f000000")&&!strcmp(key,"interrupt-map")){
                assert(l==8*4*8*4);
                for(unsigned slot=0;slot<8;slot++)for(unsigned pin=1;pin<=4;pin++){
                    const unsigned char*entry=dt+i+((slot*4+pin-1)*8)*4;
                    assert(be(entry)==slot<<11&&be(entry+12)==pin&&be(entry+24)==WIN_PCI_IRQ-32+slot);
                }
            }
            if(!strcmp(node,"pl011@9000000")&&!strcmp(key,"reg")){assert(l==16&&be(dt+i+4)==WIN_UART);found_uart++;}
            i+=(l+3)&~3u;
        } else if(token==9){assert(depth==0 && i==s);ended=1;break;} else assert(0);
    }
    assert(ended&&found_memory==1&&found_psci==1&&found_psci_compat==1&&found_pci==1&&found_uart==1&&(unsigned)found_cpus==cpus&&found_tpm==tpm);
}
int main(void){
    fdt_test(128ull<<20,1,0);fdt_test(4ull<<30,4,1);fdt_test(4ull<<30,8,1);
    unsigned char b[WIN_FDT_CAP]={0};
    assert(!win_build_fdt(b,16,128ull<<20));assert(!win_build_fdt(b,sizeof b,1));assert(!win_build_fdt(b,sizeof b,129ull));
    assert(!win_firmware_valid("MZxx",4,4));assert(!win_firmware_valid("vhdx",4,4));assert(!win_firmware_valid("QFI\xfb",4,4));
    memcpy(b+32769,"CD001",5);assert(!win_firmware_valid(b,sizeof b,sizeof b));
    assert(!win_firmware_valid(b,4,WIN_FLASH_SIZE+4));
    size_t n=win_build_probe(b,sizeof b);assert(n>16&&n%4==0&&win_firmware_valid(b,n,n));
    assert(le(b)==0xd2a12001);assert(le(b+n-8)==0xd4000002);assert(le(b+n-4)==0x14000000);
    char serial[100];size_t j=0;
    for(size_t i=4;i<n-16;i+=8){
        uint32_t mov=le(b+i),store=le(b+i+4);assert((mov&0xffe0001f)==0x52800000&&store==0xb9000020);
        assert(j<sizeof serial-1);serial[j++]=(char)((mov>>5)&0xffff);
    }
    serial[j]=0;assert(strstr(serial,"UART OK")&&strstr(serial,"PSCI shutdown"));
    assert(!win_build_probe(b,4));
    WinFwCfg fw={.ram_bytes=4ull<<30};
    assert(win_fwcfg_read(&fw,0,4)==0x554d4551); /* QEMU */
    win_fwcfg_write(&fw,8,0x0100,2);assert(win_fwcfg_read(&fw,0,4)==1); /* no DMA */
    win_fwcfg_write(&fw,8,0x0300,2);assert(win_fwcfg_read(&fw,0,8)==fw.ram_bytes);
    win_fwcfg_write(&fw,8,0x1900,2);assert(win_fwcfg_read(&fw,0,4)==0); /* empty directory */
    puts("PASS: ARM64 probe instruction encoding, FDT layout, firmware validation, legacy fw_cfg");
    return 0;
}
