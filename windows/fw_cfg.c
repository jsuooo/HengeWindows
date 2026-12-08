/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "fw_cfg.h"
/* QEMU-compatible legacy fw_cfg reads; do NOT advertise DMA or ACPI files
 * until those backends exist. Selector is big-endian on the MMIO bus. */
static uint8_t data(WinFwCfg *c, uint32_t i){
    switch(c->selector){
    case 0: return i<4 ? (uint8_t)"QEMU"[i] : 0;
    case 1: return i==0 ? 1 : 0; /* revision, no DMA */
    case 3: return i<8 ? (uint8_t)(c->ram_bytes>>(8*i)) : 0;
    case 5: case 0x0f: return i==0 ? 1 : 0; /* one CPU/max CPU */
    case 0x19: return 0; /* big-endian empty file directory */
    default: return 0;
    }
}
uint64_t win_fwcfg_read(void *opaque,uint64_t off,unsigned size){
    WinFwCfg *c=opaque;
    if(off!=0 || (size!=1 && size!=2 && size!=4 && size!=8))return 0;
    uint64_t value=0;
    for(unsigned i=0;i<size;i++)value|=(uint64_t)data(c,c->offset++)<<(8*i);
    return value;
}
void win_fwcfg_write(void *opaque,uint64_t off,uint64_t v,unsigned size){
    WinFwCfg *c=opaque;
    if(off==8 && size==2){c->selector=(uint16_t)((v&255)<<8 | ((v>>8)&255));c->offset=0;}
}
