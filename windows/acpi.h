/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef WIN_ACPI_H
#define WIN_ACPI_H
#include <stdint.h>
#include <stddef.h>
#include "fw_cfg.h"
typedef struct {
    uint8_t tables[4096],rsdp[36],loader[4096];
    size_t tables_len,loader_len;
} WinAcpi;
/* Build relocatable ACPI tables and standard QEMU table-loader commands. */
int win_acpi_build(WinAcpi *a);
int win_acpi_build_config(WinAcpi *a,unsigned cpus,int tpm);
int win_acpi_register(WinAcpi *a,WinFwCfg *fw);
#endif
