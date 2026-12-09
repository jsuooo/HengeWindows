/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef WIN_PFLASH_H
#define WIN_PFLASH_H
#include <stddef.h>
#include <stdint.h>
#define WIN_VAR_BASE UINT64_C(0x04000000)
#define WIN_VAR_SIZE UINT64_C(0x04000000)
#define WIN_FLASH_SECTOR 0x40000u
typedef struct {
    uint8_t *data;size_t size;int fd;
    unsigned mode,remaining;uint64_t erase_at;
    uint8_t status;
} WinPflash;
int win_pflash_open(WinPflash *f,const char *path,const char *initial);
void win_pflash_close(WinPflash *f);
uint64_t win_pflash_read(void *opaque,uint64_t off,unsigned size);
void win_pflash_write(void *opaque,uint64_t off,uint64_t value,unsigned size);
#endif
