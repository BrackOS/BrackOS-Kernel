#ifndef TCP_H
#define TCP_H

#include <stddef.h>
#include <stdint.h>

/* TCP client. Up to 4 connections, 16 KB receive and send buffers each.
 * Limits: no listening sockets, out-of-order segments are dropped (the peer retransmits),
 * fixed 8-segment send window, no RTT estimation or congestion control. Normal context only. */

typedef struct tcp_conn tcp_conn_t;

tcp_conn_t *tcp_connect(const uint8_t ip[4], uint16_t port, uint32_t timeout_ticks);   /* NULL on failure */
int  tcp_send(tcp_conn_t *c, const void *data, size_t len);     /* len, or -1; returns once the data is queued */
int  tcp_recv(tcp_conn_t *c, void *buf, size_t max, uint32_t timeout_ticks);
                                                                /* >0 bytes, 0 = peer closed, -1 error, -2 timeout, -3 Ctrl-C */
void tcp_close(tcp_conn_t *c);                                  /* graceful; the handle is invalid afterwards */

#endif
