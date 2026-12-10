/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HENGE_WIN_FW_CFG_H
#define HENGE_WIN_FW_CFG_H
#include <stdint.h>
#include <stddef.h>
#define WIN_FW_MAX_FILES 8
#define WIN_RAMFB_XRGB UINT32_C(0x34325258)
#define WIN_RAMFB_XBGR UINT32_C(0x34324258)
typedef struct { uint64_t addr; uint32_t fourcc,width,height,stride; } WinRamfb;
typedef int (*WinGuestRead)(void *,uint64_t,void *,size_t);
typedef int (*WinGuestWrite)(void *,uint64_t,const void *,size_t);
typedef struct { char name[56]; const uint8_t *data; uint32_t size; } WinFwFile;
typedef struct {
    uint16_t selector,cpus;
    uint32_t offset;
    uint64_t ram_bytes,dma_addr,ram_base;
    void *opaque;
    WinGuestRead read;
    WinGuestWrite write;
    WinFwFile files[WIN_FW_MAX_FILES];
    unsigned file_count;
    uint8_t ramfb_config[28];
    WinRamfb frame;
} WinFwCfg;
void win_fwcfg_init(WinFwCfg *c,uint64_t ram_base,uint64_t ram_bytes,
                    void *opaque,WinGuestRead read,WinGuestWrite write);
int win_fwcfg_add_file(WinFwCfg *c,const char *name,const void *data,uint32_t size);
uint64_t win_fwcfg_read(void *opaque, uint64_t off, unsigned size);
void win_fwcfg_write(void *opaque,uint64_t off,uint64_t value,unsigned size);
#endif
