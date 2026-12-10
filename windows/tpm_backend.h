// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef HENGE_WIN_TPM_BACKEND_H
#define HENGE_WIN_TPM_BACKEND_H
#include "tpm_tis.h"
/* libtpms has a process-global instance. The exclusive Windows VM owns it. */
typedef struct {WinTpmTis tis;int fd,initialized;unsigned locality;} WinTpm;
int win_tpm_open(WinTpm*t,const char*directory);
void win_tpm_close(WinTpm*t);
#endif
