#ifndef NIC_H
#define NIC_H

#include <stdint.h>

/* Network card drivers. Each one implements this small interface; nic_init()
 * probes them in order and the first card that comes up is used by the stack.
 * Frames are raw Ethernet without the CRC. All drivers are polled. */

typedef struct {
    uint32_t rx_frames, tx_frames, rx_dropped, tx_dropped;
} nic_stats_t;

typedef struct {
    const char *name;
    int  (*init)(void);                                        /* 0 = ready, else no usable card */
    const uint8_t *(*mac)(void);
    int  (*link_up)(void);
    int  (*send)(const void *frame, uint16_t len);             /* 0 = queued, -1 = ring full / bad size */
    void (*poll)(void (*handler)(uint8_t *frame, uint16_t len));
    void (*get_stats)(nic_stats_t *out);
    int  (*irq_line)(void);                                    /* 0 = polled */
    uint32_t (*irq_count)(void);
    void (*location)(uint8_t *bus, uint8_t *dev, uint8_t *fn);
} nic_driver_t;

int  nic_init(void);                    /* probe all drivers; 0 = a card is ready */
int  nic_present(void);
const char *nic_name(void);

const uint8_t *nic_mac(void);
int  nic_link_up(void);
int  nic_send(const void *frame, uint16_t len);
void nic_poll(void (*handler)(uint8_t *frame, uint16_t len));
void nic_get_stats(nic_stats_t *out);
int  nic_irq_line(void);
uint32_t nic_irq_count(void);
void nic_location(uint8_t *bus, uint8_t *dev, uint8_t *fn);

#endif
