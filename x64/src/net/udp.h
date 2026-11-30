#ifndef UDP_H
#define UDP_H

#include <stdint.h>

/* Handlers run from net_poll() in normal context (heap use is fine). */
typedef void (*udp_handler_t)(const uint8_t src_ip[4], uint16_t src_port,
                              const uint8_t *data, uint16_t len, void *ctx);

int  udp_bind(uint16_t port, udp_handler_t handler, void *ctx);    /* 0 = ok, -1 = port busy / table full */
void udp_unbind(uint16_t port);
int  udp_send(const uint8_t dst_ip[4], uint16_t sport, uint16_t dport, const void *data, uint16_t len);
uint16_t udp_ephemeral_port(void);

#endif
