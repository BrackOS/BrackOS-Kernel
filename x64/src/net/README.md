# Networking

The network stack (UDP, TCP, DHCP, DNS, HTTP, TLS), shared packet definitions, cryptographic and entropy helpers, and the Ethernet drivers.

| File | Purpose |
| --- | --- |
| `nic.h`, `nic.c` | The driver interface (`nic_driver_t`) and the probe order. The first card whose `init` succeeds is used |
| `e1000.c` | Intel PRO/1000, interrupt-assisted (tested in QEMU) |
| `rtl8139.c` | Realtek RTL8139, I/O-port, polled (tested in QEMU) |
| `rtl8168.c` | Realtek RTL8168/8111 family, memory-mapped descriptor rings, polled. **Experimental**: tested only against a software model (`make test-nic`, `tools/test_rtl8168.c`), never on real silicon |

To add a driver: implement the functions in `nic_driver_t`, return non-zero from `init` when the card is not present, and add one line to the table in `nic.c`.
