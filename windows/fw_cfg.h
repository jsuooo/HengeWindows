/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HENGE_WIN_FW_CFG_H
#define HENGE_WIN_FW_CFG_H
#include <stdint.h>
typedef struct { uint16_t selector; uint32_t offset; uint64_t ram_bytes; } WinFwCfg;
uint64_t win_fwcfg_read(void *opaque, uint64_t off, unsigned size);
void win_fwcfg_write(void *opaque,uint64_t off,uint64_t value,unsigned size);
#endif
