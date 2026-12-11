/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "acpi.h"
#include "virt_platform.h"
#include <string.h>
static const char tables[]="etc/acpi/tables",rsdp[]="etc/acpi/rsdp";
static void le16(uint8_t*p,uint16_t v){p[0]=v;p[1]=v>>8;}
static void le32(uint8_t*p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=v>>(8*i);}
static void le64(uint8_t*p,uint64_t v){for(unsigned i=0;i<8;i++)p[i]=v>>(8*i);}
static uint8_t *table(WinAcpi*a,const char*sig,unsigned len,unsigned rev){
    size_t off=(a->tables_len+7)&~(size_t)7;
    if(len>sizeof a->tables-off)return NULL;
    uint8_t*p=a->tables+off;a->tables_len=off+len;
    memcpy(p,sig,4);le32(p+4,len);p[8]=rev;memcpy(p+10,"HENGE ",6);memcpy(p+16,"WINARM64",8);
    le32(p+24,1);memcpy(p+28,"HENG",4);le32(p+32,1);return p;
}
static uint8_t*cmd(WinAcpi*a,unsigned op){
    if(a->loader_len+128>sizeof a->loader)return NULL;
    uint8_t*p=a->loader+a->loader_len;a->loader_len+=128;le32(p,op);return p;
}
static void alloc(WinAcpi*a,const char*f){uint8_t*p=cmd(a,1);if(!p)return;strcpy((char*)p+4,f);le32(p+60,16);p[64]=1;}
static void pointer(WinAcpi*a,const char*d,const char*s,unsigned offset,unsigned size){
    uint8_t*p=cmd(a,2);if(!p)return;strcpy((char*)p+4,d);strcpy((char*)p+60,s);le32(p+116,offset);p[120]=size;
}
static void checksum(WinAcpi*a,const char*f,unsigned at,unsigned start,unsigned len){
    uint8_t*p=cmd(a,3);if(!p)return;strcpy((char*)p+4,f);le32(p+60,at);le32(p+64,start);le32(p+68,len);
}
static unsigned offset(WinAcpi*a,uint8_t*p){return (unsigned)(p-a->tables);}
static void check_table(WinAcpi*a,uint8_t*p,unsigned len){unsigned o=offset(a,p);checksum(a,tables,o+9,o,len);}

/* Minimal AML for PCI host enumeration and interrupt routing. Two-byte
 * PkgLength is used for reproducible bounds-checked package construction. */
typedef struct{uint8_t b[2048];size_t n;int bad;} Aml;
static void raw(Aml*a,const void*p,size_t n){if(n>sizeof a->b-a->n){a->bad=1;return;}memcpy(a->b+a->n,p,n);a->n+=n;}
static void byte(Aml*a,uint8_t b){raw(a,&b,1);}
static void name(Aml*a,const char*s){raw(a,s,4);}
static size_t pack(Aml*a,uint8_t op){byte(a,op);size_t pos=a->n;byte(a,0);byte(a,0);return pos;}
static void endpack(Aml*a,size_t pos){size_t n=a->n-pos;if(n>4095||pos+2>a->n){a->bad=1;return;}a->b[pos]=0x40|(n&15);a->b[pos+1]=n>>4;}
static void integer(Aml*a,uint32_t v){if(v==0||v==1){byte(a,v);return;}if(v<=255){byte(a,0x0a);byte(a,v);return;}byte(a,0x0c);uint8_t b[4];le32(b,v);raw(a,b,4);}
static void named(Aml*a,const char*s){byte(a,8);name(a,s);}
static void str(Aml*a,const char*s,const char*v){named(a,s);byte(a,0x0d);raw(a,v,strlen(v)+1);}
static void num(Aml*a,const char*s,uint32_t v){named(a,s);integer(a,v);}
static void buffer(Aml*a,const char*s,const uint8_t*b,size_t n){named(a,s);size_t p=pack(a,0x11);integer(a,(uint32_t)n);raw(a,b,n);endpack(a,p);}
static size_t device(Aml*a,const char*s){byte(a,0x5b);size_t p=pack(a,0x82);name(a,s);return p;}
static void pci(Aml*a){
    size_t p=device(a,"PCI0");str(a,"_HID","PNP0A08");str(a,"_CID","PNP0A03");num(a,"_SEG",0);num(a,"_BBN",0);num(a,"_UID",0);num(a,"_CCA",1);
    uint8_t r[90]={0};
    r[0]=0x88;le16(r+1,13);r[3]=2;r[4]=0x0c;le16(r+14,1); /* bus 0 */
    r[16]=0x87;le16(r+17,23);r[19]=0;r[20]=0x0c;r[21]=1;
    le32(r+26,(uint32_t)WIN_PCI_MMIO);le32(r+30,(uint32_t)(WIN_PCI_MMIO+WIN_PCI_MMIO_SIZE-1));
    le32(r+38,(uint32_t)WIN_PCI_MMIO_SIZE);
    /* 64-bit prefetchable window for the VirtIO GPU host-visible BAR. */
    r[42]=0x8a;le16(r+43,43);r[45]=0;r[46]=0x0c;r[47]=0x07;
    le64(r+56,WIN_PCI64_MMIO);le64(r+64,WIN_PCI64_MMIO+WIN_PCI64_MMIO_SIZE-1);
    le64(r+80,WIN_PCI64_MMIO_SIZE);r[88]=0x79;
    buffer(a,"_CRS",r,sizeof r);
    named(a,"_PRT");size_t routes=pack(a,0x12);byte(a,8);
    for(unsigned slot=0;slot<8;slot++){size_t e=pack(a,0x12);byte(a,4);
        integer(a,slot<<16|0xffff);integer(a,0);integer(a,0);integer(a,WIN_PCI_IRQ+slot);endpack(a,e);}
    endpack(a,routes);endpack(a,p);
}
static void uart(Aml*a){
    size_t p=device(a,"COM0");str(a,"_HID","ARMH0011");num(a,"_UID",0);
    uint8_t r[23]={0x86,9,0,1};le32(r+4,(uint32_t)WIN_UART);le32(r+8,0x1000);
    r[12]=0x89;le16(r+13,6);r[15]=1;r[16]=1;le32(r+17,WIN_UART_IRQ);r[21]=0x79;
    buffer(a,"_CRS",r,sizeof r);endpack(a,p);
}
static size_t dsdt(Aml*a,unsigned cpus,int tpm){
    size_t p=pack(a,0x10);byte(a,0x5c);name(a,"_SB_");pci(a);uart(a);
    for(unsigned i=0;i<cpus;i++){char id[4]={'C','P','U',(char)('0'+i)};size_t c=device(a,id);str(a,"_HID","ACPI0007");num(a,"_UID",i);endpack(a,c);}
    if(tpm){size_t d=device(a,"TPM0");str(a,"_HID","MSFT0101");num(a,"_UID",0);num(a,"_STA",15);
        uint8_t r[14]={0x86,9,0,1};le32(r+4,(uint32_t)WIN_TPM_BASE);le32(r+8,(uint32_t)WIN_TPM_SIZE);r[12]=0x79;
        buffer(a,"_CRS",r,sizeof r);endpack(a,d);}
    endpack(a,p);
    return a->bad?0:a->n;
}
int win_acpi_build_config(WinAcpi*a,unsigned cpus,int tpm){
    if(!cpus||cpus>WIN_MAX_CPUS)return -1;
    memset(a,0,sizeof *a);
    Aml aml={0};size_t aml_len=dsdt(&aml,cpus,tpm);if(!aml_len)return -1;
    uint8_t*d=table(a,"DSDT",(unsigned)(36+aml_len),2);if(!d)return -1;memcpy(d+36,aml.b,aml_len);
    uint8_t*f=table(a,"FACP",276,6);
    unsigned madt_len=44+80*cpus+24+16;
    uint8_t*m=table(a,"APIC",madt_len,5);
    uint8_t*g=table(a,"GTDT",104,3);
    uint8_t*c=table(a,"MCFG",60,1);
    /* TPM2 table Start Method 6 = memory-mapped TIS/FIFO. No CRB area. */
    uint8_t*t=tpm?table(a,"TPM2",52,4):NULL;
    unsigned refs_count=tpm?5:4;
    uint8_t*x=table(a,"XSDT",36+refs_count*8,1);
    if(tpm&&!t)return -1;
    if(t)le32(t+48,6);
    if(!f||!m||!g||!c||!x)return -1;
    /* HW-reduced FADT, PSCI via HVC, 64-bit DSDT reference. */
    le32(f+112,1u<<20);le16(f+129,3);f[131]=3;le64(f+140,offset(a,d));
    /* MADT: GICC (one per CPU), GICv3 distributor, redistributor range. */
    uint8_t*i=m+44;
    for(unsigned j=0;j<cpus;j++,i+=80){i[0]=11;i[1]=80;le32(i+8,j);le32(i+12,1);le64(i+68,j);}
    i[0]=12;i[1]=24;le64(i+8,WIN_GICD);i[20]=3;
    i+=24;i[0]=14;i[1]=16;le64(i+4,WIN_GICR);le32(i+12,0x20000*cpus);
    le64(g+36,UINT64_MAX);le32(g+48,29);le32(g+52,4);le32(g+56,30);le32(g+60,4);
    le32(g+64,27);le32(g+68,4);le32(g+72,26);le32(g+76,4);le64(g+80,UINT64_MAX);
    le64(c+44,WIN_PCI_ECAM); /* segment 0, buses 0..0 */
    uint8_t *refs[]={f,m,g,c,t};for(unsigned j=0;j<refs_count;j++)le64(x+36+j*8,offset(a,refs[j]));
    memcpy(a->rsdp,"RSD PTR ",8);memcpy(a->rsdp+9,"HENGE ",6);a->rsdp[15]=2;
    le32(a->rsdp+20,36);le64(a->rsdp+24,offset(a,x));
    alloc(a,tables);alloc(a,rsdp);
    pointer(a,tables,tables,offset(a,f)+140,8);
    for(unsigned j=0;j<refs_count;j++)pointer(a,tables,tables,offset(a,x)+36+j*8,8);
    pointer(a,rsdp,tables,24,8);
    check_table(a,d,(unsigned)(36+aml_len));check_table(a,f,276);check_table(a,m,madt_len);
    check_table(a,g,104);check_table(a,c,60);if(t)check_table(a,t,52);check_table(a,x,36+refs_count*8);
    checksum(a,rsdp,8,0,20);checksum(a,rsdp,32,0,36);
    return 0;
}
int win_acpi_build(WinAcpi*a){return win_acpi_build_config(a,1,0);}
int win_acpi_register(WinAcpi*a,WinFwCfg*fw){
    return win_fwcfg_add_file(fw,tables,a->tables,(uint32_t)a->tables_len)||
           win_fwcfg_add_file(fw,rsdp,a->rsdp,sizeof a->rsdp)||
           win_fwcfg_add_file(fw,"etc/table-loader",a->loader,(uint32_t)a->loader_len)?-1:0;
}
