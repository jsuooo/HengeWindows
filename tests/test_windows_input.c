// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise the real HID control requests and report queues without a VM.
 * Including the device also exposes its private endpoint-0 request handler. */
#include "../devices/xhci.c"
#include <assert.h>

static unsigned wakes;
void hv_machine_wake(HvMachine *m) { (void)m; wakes++; }
void *hv_phys_ptr(HvMachine *m, uint64_t a, uint64_t n) { (void)m; (void)a; (void)n; return NULL; }
HvRam *hv_ram_lookup(HvMachine *m, uint64_t a) { (void)m; (void)a; return NULL; }
int hv_phys_read(HvMachine *m, uint64_t a, void *b, unsigned n) { (void)m; (void)a; (void)b; (void)n; return -1; }
int hv_phys_write(HvMachine *m, uint64_t a, const void *b, unsigned n) { (void)m; (void)a; (void)b; (void)n; return -1; }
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

static void port_speeds(HvXhci *x) {
    /* PORTSC speed IDs are xHCI IDs, not EFI_USB_SPEED_* values.
     * ID 2 is low speed: it cannot enumerate our 64-byte EP0/512-byte bulk DVD. */
    hv_xhci_attach_cdrom(x, (HvDisk *)1);
    for (int stage = 0; stage < 3; stage++) {
        assert(((bar_read(&x->pci, 0, PORTREGS, 4) >> 10) & 15) == 1);
        assert(((bar_read(&x->pci, 0, PORTREGS + 16, 4) >> 10) & 15) == 3);
        assert(((bar_read(&x->pci, 0, PORTREGS + 32, 4) >> 10) & 15) == 3);
        if (stage == 0) reset(x);
        else if (stage == 1) port_connect(x);
    }
    port_write(x, 1, PORT_PP | PORT_PR);
    assert((x->portsc[1] & PORT_PED) != 0);
    assert(((x->portsc[1] >> 10) & 15) == 3);
}

static void mouse(HvXhci *x) {
    uint8_t out[128];
    x->generic_mouse = 1;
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

int main(void) {
    HvXhci *x = hv_xhci_create(NULL, NULL);
    assert(x);
    port_speeds(x);
    mouse(x);
    keyboard(x);
    pthread_mutex_destroy(&x->mu);
    free(x);
    puts("PASS: Windows HID wheel/buttons/motion, boot/report protocol, queue overflow release and keyboard chords");
    return 0;
}

