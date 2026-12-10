// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef HENGE_NVME_H
#define HENGE_NVME_H
#include "pcie.h"
#include "disk.h"
typedef struct HvNvme HvNvme;
HvNvme *hv_nvme_create(HvMachine*m,HvPcie*p,HvDisk*d);
#endif
