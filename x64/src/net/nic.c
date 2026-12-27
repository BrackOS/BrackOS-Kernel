#include "nic.h"
#include "e1000.h"
#include "rtl8139.h"
#include "rtl8168.h"
#include "pci.h"
#include "vga.h"
#include "serial.h"

static const nic_driver_t drivers[] = {
    { "Intel e1000",       e1000_init,   e1000_mac,   e1000_link_up,   e1000_send,   e1000_poll,
      e1000_get_stats,   e1000_irq_line, e1000_irq_count, e1000_location },
    { "Realtek RTL8139",   rtl8139_init, rtl8139_mac, rtl8139_link_up, rtl8139_send, rtl8139_poll,
      rtl8139_get_stats, rtl8139_irq_line, rtl8139_irq_count, rtl8139_location },
    { "Realtek RTL8168/8111 family", rtl8168_init, rtl8168_mac, rtl8168_link_up, rtl8168_send, rtl8168_poll,
      rtl8168_get_stats, rtl8168_irq_line, rtl8168_irq_count, rtl8168_location },
};
#define NDRV ((int)(sizeof(drivers) / sizeof(drivers[0])))

static const nic_driver_t *active = 0;

static void hex4(uint16_t v) {
    static const char h[] = "0123456789abcdef";
    char s[5] = { h[v >> 12], h[(v >> 8) & 15], h[(v >> 4) & 15], h[v & 15], 0 };
    vga_print(s);
}

int nic_init(void) {
    active = 0;
    for (int i = 0; i < NDRV; i++) {
        if (drivers[i].init() == 0) { active = &drivers[i]; break; }
    }
    if (active) {
        vga_print("Network: "); vga_print(active->name);
        vga_print(active->link_up() ? ", link up\n" : ", no link yet\n");
        return 0;
    }

    /* Nothing we can drive: say what is there, so a driver can be added */
    int any = 0;
    for (int i = 0; i < pci_count(); i++) {
        const pci_dev_t *p = pci_get(i);
        if (p->class_code != 0x02) continue;                 /* network controllers */
        if (!any) vga_print("Network: no supported card. Found:\n");
        any = 1;
        vga_print("  "); hex4(p->vendor); vga_print(":"); hex4(p->device);
        vga_print(p->subclass == 0x00 ? " (Ethernet)\n" : p->subclass == 0x80 ? " (other, usually Wi-Fi)\n" : " (network)\n");
    }
    if (!any) serial_print("Network: no network controller on the PCI bus\n");
    return -1;
}

int nic_present(void)              { return active != 0; }
const char *nic_name(void)         { return active ? active->name : "none"; }
const uint8_t *nic_mac(void)       { return active->mac(); }
int nic_link_up(void)              { return active && active->link_up(); }
int nic_send(const void *f, uint16_t n) { return active ? active->send(f, n) : -1; }
void nic_poll(void (*h)(uint8_t *, uint16_t)) { if (active) active->poll(h); }
void nic_get_stats(nic_stats_t *o) { if (active) active->get_stats(o); else { o->rx_frames = o->tx_frames = o->rx_dropped = o->tx_dropped = 0; } }
int nic_irq_line(void)             { return active ? active->irq_line() : 0; }
uint32_t nic_irq_count(void)       { return active ? active->irq_count() : 0; }
void nic_location(uint8_t *b, uint8_t *d, uint8_t *f) { if (active) active->location(b, d, f); else *b = *d = *f = 0; }
