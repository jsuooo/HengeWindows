/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HENGE_WINDOWS_H
#define HENGE_WINDOWS_H
#include <stddef.h>
#include <stdint.h>
/* Experimental single-vCPU ARM64 firmware board. Only use from the Windows
 * fork's exclusive UI; shares the process-wide Henge JIT cache. */
int henge_windows_start(const char *firmware, const char *media, const char *target, unsigned ram_mb, char *err, size_t err_size);
void henge_windows_stop(void);
size_t henge_windows_serial_input(const char *data,size_t length);
/* 0 idle, 1 running, 2 finished; 3 stopping. */
int henge_windows_state(void);
size_t henge_windows_log(char *out,size_t capacity);
#endif
