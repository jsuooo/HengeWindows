/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HENGE_ADDRESS_RESERVATIONS_H
#define HENGE_ADDRESS_RESERVATIONS_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct { uintptr_t at; size_t bytes; } HengeAddressReservation;
typedef int (*HengeReleaseAddress)(void *cookie, uintptr_t at, size_t bytes);

/* Only unclaimed reservations belong to this allocator. A failed release
 * remains recorded so a later attempt cannot mistake it for free space. */
static inline size_t henge_release_address_reservations(HengeAddressReservation *ranges,
        size_t count, bool claimed, HengeReleaseAddress release, void *cookie) {
    if (claimed || !release) return 0;
    size_t released = 0;
    for (size_t i = 0; i < count; i++) {
        if (ranges[i].at && release(cookie, ranges[i].at, ranges[i].bytes) == 0) {
            released += ranges[i].bytes;
            ranges[i].at = 0;
        }
    }
    return released;
}
#endif
