#ifndef TLS_H
#define TLS_H

#include <stddef.h>
#include <stdint.h>

/* A TLS 1.3 client (TLS_AES_128_GCM_SHA256, X25519), written for BrackOS.
 *
 * QUICK AND DIRTY: the server's certificate is NOT checked. The handshake and every record are
 * authenticated against whoever answered, so a man in the middle can read and change what is
 * transferred. Anything that matters has to be protected another way (hashes or signatures in
 * the data itself). Also missing: session resumption, key updates, client certificates and
 * HelloRetryRequest. */

typedef struct tls tls_t;

typedef struct {
    int (*send)(void *ctx, const uint8_t *data, size_t len);                  /* 0 = ok, -1 = error */
    int (*recv)(void *ctx, uint8_t *buf, size_t max, uint32_t timeout_ticks); /* >0 bytes, 0 = closed, <0 = error or timeout */
    void *ctx;
} tls_io_t;

/* Supplied by the platform (entropy.c in the kernel) */
void tls_random(uint8_t *buf, size_t n);
void *tls_alloc(size_t n);
void tls_free(void *p);

tls_t *tls_connect(const tls_io_t *io, const char *host);   /* NULL on failure, see tls_error() */
int  tls_send(tls_t *t, const void *data, size_t len);      /* len, or -1 */
int  tls_recv(tls_t *t, void *buf, size_t max, uint32_t timeout_ticks);   /* >0 bytes, 0 = closed by peer, -1 error, -2 timeout */
void tls_close(tls_t *t);                                   /* sends close_notify and frees t */
const char *tls_error(void);                                /* why the last call failed */

#endif
