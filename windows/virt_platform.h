/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HENGE_WIN_VIRT_PLATFORM_H
#define HENGE_WIN_VIRT_PLATFORM_H
#include <stddef.h>
#include <stdint.h>
#define WIN_FLASH_BASE UINT64_C(0)
#define WIN_FLASH_SIZE UINT64_C(0x04000000)
#define WIN_GICD UINT64_C(0x08000000)
#define WIN_GICR UINT64_C(0x080a0000)
#define WIN_UART UINT64_C(0x09000000)
#define WIN_RTC UINT64_C(0x09010000)
#define WIN_FWCFG UINT64_C(0x09020000)
#define WIN_PCI_MMIO UINT64_C(0x10000000)
#define WIN_PCI_MMIO_SIZE UINT64_C(0x2eff0000)
#define WIN_PCI64_MMIO UINT64_C(0x1000000000)
#define WIN_PCI64_MMIO_SIZE UINT64_C(0x400000000)
#define WIN_PCI_ECAM UINT64_C(0x3f000000)
#define WIN_PCI_ECAM_SIZE UINT64_C(0x01000000)
#define WIN_RAM_BASE UINT64_C(0x40000000)
#define WIN_FDT_CAP 65536
#define WIN_MAX_CPUS 8
#define WIN_TPM_BASE UINT64_C(0x0c000000)
#define WIN_TPM_SIZE UINT64_C(0x5000)
#define WIN_UART_IRQ 33
#define WIN_RTC_IRQ 34
#define WIN_PCI_IRQ 35
/* Return the encoded FDT length, or zero if arguments are invalid. */
size_t win_build_fdt(void *buffer, size_t capacity, uint64_t ram_bytes);
size_t win_build_fdt_config(void *buffer, size_t capacity, uint64_t ram_bytes, unsigned cpus, int tpm);
/* Raw ARM64 reset payload (not a PE executable, VHDX, ISO or QCOW2). */
int win_firmware_valid(const void *prefix, size_t prefix_len, uint64_t size);
size_t win_build_probe(void *buffer, size_t capacity);
#endif
