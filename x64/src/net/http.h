#ifndef HTTP_H
#define HTTP_H

#include <stddef.h>
#include <stdint.h>

/* HTTP/1.1 GET client for http:// and https:// (TLS 1.3, certificate NOT checked - see tls.h).
 * Follows up to 5 redirects.
 * Handles Content-Length, chunked and read-until-close bodies. Normal context only. */

#define HTTP_E_URL       -1     /* malformed URL */
#define HTTP_E_TLS       -2     /* TLS handshake failed; tls_error() says why */
#define HTTP_E_DNS       -3
#define HTTP_E_CONNECT   -4
#define HTTP_E_IO        -5     /* send/receive failed, timed out, or the body was cut short */
#define HTTP_E_PROTO     -6     /* response did not parse */
#define HTTP_E_ABORT     -7     /* the sink asked to stop */
#define HTTP_E_REDIRECTS -8

typedef struct {
    int status;                  /* HTTP status code of the final response */
    int64_t content_length;      /* -1 when unknown or chunked */
    uint32_t body_bytes;         /* bytes handed to the sink */
    int redirects;
    char location[200];          /* last Location header seen */
} http_info_t;

/* Receives body bytes in order; return non-zero to stop the download. */
typedef int (*http_sink_t)(void *ctx, const uint8_t *data, size_t len);

/* 0 = got a response (look at info->status), negative HTTP_E_* otherwise */
int http_get(const char *url, http_sink_t sink, void *ctx, http_info_t *info);

#endif
