// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef HENGE_WIN_TPM_TIS_H
#define HENGE_WIN_TPM_TIS_H
#include <stddef.h>
#include <stdint.h>
#define WIN_TPM_BUFFER 4096
typedef int (*WinTpmProcess)(void *opaque,unsigned locality,const uint8_t *command,size_t command_len,uint8_t *response,size_t *response_len);
typedef struct {
    WinTpmProcess process;
    void *opaque;
    int active,ready,expect;
    uint8_t pending,seized;
    uint8_t cmd[WIN_TPM_BUFFER],resp[WIN_TPM_BUFFER];
    size_t cmd_len,cmd_expected,resp_len,resp_pos;
} WinTpmTis;
void win_tpm_tis_init(WinTpmTis*t,WinTpmProcess process,void*opaque);
uint64_t win_tpm_tis_read(void*opaque,uint64_t off,unsigned size);
void win_tpm_tis_write(void*opaque,uint64_t off,uint64_t value,unsigned size);
#endif
