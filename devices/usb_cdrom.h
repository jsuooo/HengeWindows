// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef HENGE_USB_CDROM_H
#define HENGE_USB_CDROM_H
#include "disk.h"
#include <stdint.h>
typedef struct {
    HvDisk *disk;
    uint32_t tag, residue, left, pos;
    uint64_t offset;
    uint8_t reply[256], cbw[31], status, sense, asc;
    unsigned cbw_len, phase, from_disk;
} HvUsbCdrom;
void hv_cdrom_reset(HvUsbCdrom *c);
int hv_cdrom_out(HvUsbCdrom *c,const void *p,unsigned n);
int hv_cdrom_in(HvUsbCdrom *c,void *p,unsigned n);
#endif
