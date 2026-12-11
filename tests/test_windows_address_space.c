/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "../ios/Henge/Native/henge-address-reservations.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct { unsigned calls; uintptr_t refuse; } Release;
static int release_range(void *cookie, uintptr_t at, size_t bytes) {
    Release *r = cookie;
    r->calls++;
    if (at == r->refuse) { errno = EBUSY; return -1; }
    return munmap((void *)at, bytes);
}
static HengeAddressReservation reserve(size_t bytes) {
    void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    assert(p != MAP_FAILED);
    return (HengeAddressReservation){(uintptr_t)p, bytes};
}
int main(void) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    HengeAddressReservation jit = reserve(page);
    unsigned char *code = (unsigned char *)jit.at;
    code[0] = 0x37; code[page - 1] = 0x91;
    HengeAddressReservation ranges[] = {reserve(page * 2), reserve(page * 3), reserve(page * 4)};
    Release r = {0};
    /* A runtime that claimed the ranges owns them, even if Windows asks for
     * room. The allocator must never unmap that runtime's memory. */
    assert(henge_release_address_reservations(ranges, 3, true, release_range, &r) == 0);
    assert(r.calls == 0);
    for (unsigned i = 0; i < 3; i++) ((unsigned char *)ranges[i].at)[0] = (unsigned char)(i + 1);

    /* A failed kernel deallocation remains tracked. Other unused reservations
     * can still be released, and the live JIT mapping must remain writable. */
    uintptr_t retained = ranges[1].at;
    r.refuse = retained;
    assert(henge_release_address_reservations(ranges, 3, false, release_range, &r) == page * 6);
    assert(r.calls == 3 && !ranges[0].at && ranges[1].at == retained && !ranges[2].at);
    assert(((unsigned char *)retained)[0] == 2);
    assert(code[0] == 0x37 && code[page - 1] == 0x91);
    code[1] = 0x55;
    r.refuse = 0;
    assert(henge_release_address_reservations(ranges, 3, false, release_range, &r) == page * 3);
    assert(r.calls == 4 && !ranges[1].at);
    assert(henge_release_address_reservations(ranges, 3, false, release_range, &r) == 0 && r.calls == 4);
    assert(code[1] == 0x55);
    assert(munmap(code, page) == 0);
    puts("PASS: unused address reservations released; live JIT and claimed ranges retained; failed releases retry safely");
    return 0;
}
