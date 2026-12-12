/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HENGE_WINDOWS_H
#define HENGE_WINDOWS_H
#include <stddef.h>
#include <stdint.h>
#include "../../../windows/framebuffer.h"
/* Experimental multi-vCPU ARM64 firmware board. Only use from the Windows
 * fork's exclusive UI; shares the process-wide Henge JIT cache. */
int henge_windows_start(const char *firmware, const char *media, const char *target, const char *cache_dir, const char *vars_path, const char *vars_template, unsigned ram_mb, int ram_mode, unsigned cpus, const char *tpm_path, char *err, size_t err_size);
/* Configure before start; reports an error if a session is already active. */
int henge_windows_configure_graphics(int enabled,const char *frameworks);
void henge_windows_stop(void);
void henge_windows_key(uint8_t usage,int down);
void henge_windows_mouse(int dx,int dy,unsigned buttons);
void henge_windows_mouse_wheel(int wheel,unsigned buttons);
/* Query/copy a frame into caller-owned reusable storage. A mode change between
 * calls returns 0; query again rather than drawing bytes with the wrong format.
 * These calls never expose guest memory beyond the board's lifetime. */
int henge_windows_frame_info(WinRamfb *frame);
int henge_windows_frame_blit(const WinRamfb *expected,void *dst,size_t capacity,size_t row_bytes);
void henge_windows_memory_pressure(void);
/* Retained MTLTexture, or NULL for the GOP/CPU fallback. Swift takes ownership. */
void *henge_windows_copy_metal_texture(const WinRamfb *expected);
int henge_windows_copy_cursor(void *bgra,size_t capacity,int32_t position[4]);
/* Snapshot packed XRGB/XBGR 8-bit framebuffer; caller owns returned bytes. */
uint8_t *henge_windows_frame_copy(uint32_t *w,uint32_t *h,uint32_t *fourcc);
void henge_windows_free_frame(void *frame);
size_t henge_windows_serial_input(const char *data,size_t length);
/* 0 idle, 1 running, 2 finished, 3 stopping, 4 preparing. Nonblocking. */
int henge_windows_state(void);
size_t henge_windows_log(char *out,size_t capacity);
#ifdef HENGE_WINDOWS_HOST_TEST
void henge_windows_test_input_info(uint64_t info[4]);
#endif
#endif
