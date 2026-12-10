/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HENGE_WINDOWS_H
#define HENGE_WINDOWS_H
#include <stddef.h>
#include <stdint.h>
/* Experimental multi-vCPU ARM64 firmware board. Only use from the Windows
 * fork's exclusive UI; shares the process-wide Henge JIT cache. */
int henge_windows_start(const char *firmware, const char *media, const char *target, const char *cache_dir, const char *vars_path, const char *vars_template, unsigned ram_mb, int ram_mode, unsigned cpus, const char *tpm_path, char *err, size_t err_size);
void henge_windows_stop(void);
void henge_windows_key(uint8_t usage,int down);
void henge_windows_mouse(int dx,int dy,unsigned buttons);
/* Snapshot packed XRGB/XBGR 8-bit framebuffer; caller owns returned bytes. */
uint8_t *henge_windows_frame_copy(uint32_t *w,uint32_t *h,uint32_t *fourcc);
void henge_windows_free_frame(void *frame);
size_t henge_windows_serial_input(const char *data,size_t length);
/* 0 idle, 1 running, 2 finished; 3 stopping. */
int henge_windows_state(void);
size_t henge_windows_log(char *out,size_t capacity);
#endif
