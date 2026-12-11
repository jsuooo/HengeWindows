/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef WIN_FRAMEBUFFER_H
#define WIN_FRAMEBUFFER_H
#include "fw_cfg.h"

/* Revalidate guest-controlled dimensions, stride and RAM range at capture. */
int win_frame_valid(const WinRamfb *frame,uint64_t ram_base,uint64_t ram_size);
/* Copy directly into a reusable, possibly padded Metal shared buffer.
 * Returns 1 on success, 0 on invalid input, without writing on failure. */
int win_frame_blit(const WinRamfb *frame,const void *ram,uint64_t ram_base,
                   uint64_t ram_size,void *dst,size_t capacity,size_t row_bytes);
#endif
