// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise the real HID control requests and report queues without a VM.
 * Including the device also exposes its private endpoint-0 request handler. */
#include "../devices/xhci.c"
#include <assert.h>

static unsigned wakes;
static _Alignas(uint32_t) uint8_t guest[4096];
void hv_machine_wake(HvMachine *m) { (void)m; wakes++; }
void *hv_phys_ptr(HvMachine *m, uint64_t a, uint64_t n) {
    (void)m;
    return a <= sizeof guest && n <= sizeof guest - a ? guest + a : NULL;
}
HvRam *hv_ram_lookup(HvMachine *m, uint64_t a) { (void)m; (void)a; return NULL; }
int hv_phys_read(HvMachine *m, uint64_t a, void *b, unsigned n) {
    const void *p = hv_phys_ptr(m, a, n);
    if (!p) return -1;
    memcpy(b, p, n);
    return 0;
}
int hv_phys_write(HvMachine *m, uint64_t a, const void *b, unsigned n) {
    void *p = hv_phys_ptr(m, a, n);
    if (!p) return -1;
    memcpy(p, b, n);
    return 0;
}
int hv_disk_read(HvDisk *d, uint64_t a, void *b, uint64_t n) { (void)d; (void)a; (void)b; (void)n; return -1; }
void hv_pci_init(HvPciDev *d, uint16_t v, uint16_t id, uint32_t c, uint16_t sv, uint16_t si) {
    (void)d; (void)v; (void)id; (void)c; (void)sv; (void)si;
}
void hv_pci_add_bar(HvPciDev *d, int b, uint64_t n, int is64) { (void)d; (void)b; (void)n; (void)is64; }
int hv_pcie_attach(HvPcie *p, HvPciDev *d) { (void)p; (void)d; return 0; }
void hv_pci_set_intx(HvPciDev *d, int level) { (void)d; (void)level; }

static int request(HvXhci *x, uint8_t type, uint8_t req, uint16_t value, uint8_t *out) {
    const uint8_t setup[8] = {type, req, value & 255, value >> 8, 0, 0, 128, 0};
    return control(x, 1, setup, out, 128);
}

static void mouse(HvXhci *x) {
    uint8_t out[128];
    hv_xhci_attach_mouse(x);
    x->slots[1].dev = 1;
    x->tp_reqs = 80; // Keep request logging quiet.
    assert(request(x, 0xa1, 3, 0, out) == 1 && out[0] == 1);
    int n = request(x, 0x81, 6, 0x2200, out);
    assert(n == (int)sizeof mouse_report_desc);
    const uint8_t wheel_usage[] = {0x09, 0x38, 0x95, 1, 0x81, 6};
    assert(!memcmp(out + n - 8, wheel_usage, sizeof wheel_usage));
    assert(request(x, 0x81, 6, 0x2100, out) == 9);
    assert((out[7] | out[8] << 8) == n); // HID length matches the new descriptor.

    hv_xhci_mouse_wheel(x, 300, -280, -130, 7);
    assert(wakes == 1 && x->tp_rtail - x->tp_rhead == 3);
    int dx = 0, dy = 0, wheel = 0;
    while (x->tp_rhead != x->tp_rtail) {
        unsigned i = x->tp_rhead++ % HV_TP_REPORTS;
        const uint8_t *r = x->tp_reports[i];
        assert(x->tp_rlen[i] == 4 && r[0] == 7);
        dx += (int8_t)r[1]; dy += (int8_t)r[2]; wheel += (int8_t)r[3];
    }
    assert(dx == 300 && dy == -280 && wheel == -130);
    assert(request(x, 0xa1, 1, 0x100, out) == 4 && out[0] == 7);
    assert(!out[1] && !out[2] && !out[3]);
    hv_xhci_mouse(x, 0, 0, 0);
    assert(x->tp_reports[(x->tp_rtail - 1) % HV_TP_REPORTS][0] == 0);

    assert(request(x, 0x21, 11, 0, out) == 0); // UEFI boot mouse protocol.
    assert(x->tp_rhead == x->tp_rtail); // Old report format cannot leak through.
    assert(request(x, 0xa1, 3, 0, out) == 1 && out[0] == 0);
    hv_xhci_mouse_wheel(x, -3, 5, 9, 2);
    unsigned i = (x->tp_rtail - 1) % HV_TP_REPORTS;
    assert(x->tp_rlen[i] == 3 && x->tp_reports[i][0] == 2);
    assert((int8_t)x->tp_reports[i][1] == -3 && x->tp_reports[i][2] == 5);
    assert(request(x, 0xa1, 1, 0x100, out) == 3);
    assert(request(x, 0x21, 11, 2, out) == -1 && x->mouse_protocol == 0);
    assert(request(x, 0x21, 11, 1, out) == 0); // Windows report protocol restores wheel.
    assert(x->tp_rhead == x->tp_rtail);
    for (unsigned k = 0; k <= HV_TP_REPORTS; k++) hv_xhci_mouse(x, 1, 1, 1);
    hv_xhci_mouse(x, 0, 0, 0); // Even a full queue must retain the latest release.
    assert(x->tp_rtail - x->tp_rhead == HV_TP_REPORTS);
    i = (x->tp_rtail - 1) % HV_TP_REPORTS;
    assert(x->tp_rlen[i] == 4 && !x->tp_reports[i][0]);
}

static void keyboard(HvXhci *x) {
    hv_xhci_key(x, 0xe0, 1); // Ctrl
    hv_xhci_key(x, 0xe2, 1); // Alt
    hv_xhci_key(x, 0x4c, 1); // Delete
    assert(x->state[0] == 5 && x->state[2] == 0x4c);
    hv_xhci_key(x, 0x4c, 1); // Duplicate down must not occupy another key slot.
    assert(!x->state[3]);
    hv_xhci_key(x, 0x4c, 0);
    hv_xhci_key(x, 0xe2, 0);
    hv_xhci_key(x, 0xe0, 0);
    const uint8_t released[8] = {0};
    assert(!memcmp(x->state, released, 8));
    assert(!memcmp(x->reports[(x->rtail - 1) % HV_XHCI_REPORTS], released, 8));
    for (unsigned k = 0; k <= HV_XHCI_REPORTS; k++) hv_xhci_key(x, 4, 1);
    hv_xhci_key(x, 4, 0);
    assert(x->rtail - x->rhead == HV_XHCI_REPORTS);
    assert(!memcmp(x->reports[(x->rtail - 1) % HV_XHCI_REPORTS], released, 8));
}

static void post(HvXhci *x, uint64_t addr, uint64_t param, uint32_t status, uint32_t control) {
    const uint32_t trb[] = {(uint32_t)param, (uint32_t)(param >> 32), status, control};
    wr(x, addr, trb, sizeof trb);
}

static void check_event(HvXhci *x, uint64_t addr, uint64_t param, unsigned code,
                        uint32_t len, int endpoint, int ed) {
    uint32_t trb[4];
    rd(x, addr, trb, sizeof trb);
    assert(((uint64_t)trb[1] << 32 | trb[0]) == param);
    assert(trb[2] == (code << 24 | len));
    assert(trb[3] == (1u << 24 | (uint32_t)endpoint << 16 | TRB_TRANSFER_EVENT << 10 | (ed ? 4u : 0) | 1u));
}

static void guest_transfers(HvXhci *x) {
    enum { ring = 0x100, first = 0x200, second = 0x220, events = 0x400, other_events = 0x600 };
    enum { cycle = 1, isp = 4, chain = 16, ioc = 32, target = 1u << 22 };
    const uint64_t cookie = 0x123456789abcdef3;
    HvDisk dvd = {0};
    hv_xhci_attach_cdrom(x, &dvd);
    reset(x);
    assert(((x->portsc[0] >> PORT_SPEED_SHIFT) & 15) == 1);
    assert(((x->portsc[1] >> PORT_SPEED_SHIFT) & 15) == 1);
    assert(((x->portsc[2] >> PORT_SPEED_SHIFT) & 15) == 3);
    x->intr[0] = (struct HvXhciIntr){.erstsz = 1, .seg_base = events, .seg_size = 16, .pcs = 1};
    x->intr[1] = (struct HvXhciIntr){.erstsz = 1, .seg_base = other_events, .seg_size = 16, .pcs = 1};
    x->slots[1].dev = 0;
    x->slots[1].ep[3] = (HvXhciRing){.dequeue = ring, .ccs = 1};
    x->slots[1].ep_running[3] = 1;
    hv_xhci_key(x, 4, 1);
    post(x, ring, first, 2, TRB_NORMAL << 10 | chain | cycle);
    post(x, ring + 16, second, 6, TRB_NORMAL << 10 | chain | cycle);
    hv_xhci_poll(x);
    assert(x->rhead == 0 && x->slots[1].ep[3].dequeue == ring);
    assert(x->intr[0].index == 0 && x->intr[1].index == 0);
    post(x, ring + 32, cookie, target, TRB_EVENT_DATA << 10 | ioc | cycle);
    hv_xhci_poll(x);
    assert(x->rhead == 1 && guest[second] == 4);
    assert(x->intr[0].index == 0 && x->intr[1].index == 1);
    check_event(x, other_events, cookie, CC_SUCCESS, 8, 3, 1);

    x->slots[1].dev = 1;
    hv_xhci_mouse_wheel(x, 17, -3, 2, 1);
    post(x, ring + 48, first, 8, TRB_NORMAL << 10 | isp | ioc | cycle);
    hv_xhci_poll(x);
    const uint8_t mouse_data[] = {1, 17, (uint8_t)-3, 2};
    assert(x->tp_rhead == 1 && !memcmp(guest + first, mouse_data, sizeof mouse_data));
    check_event(x, events, ring + 48, CC_SHORT_PACKET, 4, 3, 0);
    hv_xhci_poll(x);
    assert(x->intr[0].index == 1 && x->intr[1].index == 1);

    // Descriptor transfer via an Event Data completion on endpoint zero.
    x->slots[1].ep[1] = (HvXhciRing){.dequeue = ring + 64, .ccs = 1};
    post(x, ring + 64, 0x0012000001000680ULL, 8, TRB_SETUP << 10 | cycle);
    post(x, ring + 80, first, 18, TRB_DATA << 10 | 1u << 16 | cycle);
    post(x, ring + 96, 0, 0, TRB_STATUS << 10 | chain | cycle);
    post(x, ring + 112, cookie, target, TRB_EVENT_DATA << 10 | ioc | cycle);
    x->tp_reqs = 80;
    run_ep0(x, 1);
    assert(!memcmp(guest + first, mouse_device_desc, sizeof mouse_device_desc));
    check_event(x, other_events + 16, cookie, CC_SUCCESS, 18, 1, 1);
    assert(x->intr[0].index == 1 && x->intr[1].index == 2);
    x->cdrom.disk = NULL;
}

int main(void) {
    HvXhci *x = hv_xhci_create(NULL, NULL);
    assert(x);
    mouse(x);
    keyboard(x);
    guest_transfers(x);
    pthread_mutex_destroy(&x->mu);
    free(x);
    puts("PASS: Windows HID wheel/buttons/motion, boot/report protocol, queue overflow release, keyboard chords and guest xHCI completions");
    return 0;
}
