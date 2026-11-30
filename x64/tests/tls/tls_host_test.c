/* Runs the TLS client against a real server on the host:
 *   openssl s_server -accept PORT -tls1_3 -ciphersuites TLS_AES_128_GCM_SHA256 -cert c -key k -WWW
 *   tls_host_test PORT file-in-served-dir  [expected-file]                                         */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "tls.h"

void tls_random(uint8_t *buf, size_t n) { FILE *f = fopen("/dev/urandom", "rb"); if (!f || fread(buf, 1, n, f) != n) abort(); fclose(f); }
void *tls_alloc(size_t n) { return calloc(1, n); }
void tls_free(void *p) { free(p); }

static int sock_send(void *ctx, const uint8_t *d, size_t n) {
    int fd = *(int *)ctx;
    while (n) { ssize_t r = write(fd, d, n); if (r <= 0) return -1; d += r; n -= (size_t)r; }
    return 0;
}
static int sock_recv(void *ctx, uint8_t *buf, size_t max, uint32_t ticks) {
    int fd = *(int *)ctx;
    struct pollfd p = { fd, POLLIN, 0 };
    int r = poll(&p, 1, (int)ticks * 10);
    if (r == 0) return -2;
    if (r < 0) return -1;
    ssize_t n = read(fd, buf, max);
    return n < 0 ? -1 : (int)n;
}

/* ---- fuzzing: the "server" is a block of bytes we hand out in small pieces ---- */
static uint8_t fz[40000]; static size_t fz_len, fz_pos;
static int fz_send(void *c, const uint8_t *d, size_t n) { (void)c; (void)d; (void)n; return 0; }
static int fz_recv(void *c, uint8_t *buf, size_t max, uint32_t t) {
    (void)c; (void)t;
    if (fz_pos >= fz_len) return 0;
    size_t n = 1 + (size_t)(rand() % 700);
    if (n > max) n = max;
    if (n > fz_len - fz_pos) n = fz_len - fz_pos;
    memcpy(buf, fz + fz_pos, n);
    fz_pos += n;
    return (int)n;
}
static int fuzz(void) {
    srand(12345);
    int accepted = 0;
    for (int iter = 0; iter < 30000; iter++) {
        fz_len = 0; fz_pos = 0;
        int kind = iter % 3;
        int records = 1 + rand() % 6;
        for (int r = 0; r < records && fz_len < 30000; r++) {
            size_t blen = kind == 0 ? (size_t)(rand() % 3000) : (size_t)(rand() % 200);
            uint8_t type = kind == 2 ? (uint8_t)(22 + rand() % 2) : (uint8_t)(rand() % 40);
            if (rand() % 4 == 0) blen = 16384 + (size_t)(rand() % 600);
            fz[fz_len++] = type; fz[fz_len++] = 3; fz[fz_len++] = 3;
            fz[fz_len++] = (uint8_t)(blen >> 8); fz[fz_len++] = (uint8_t)blen;
            for (size_t i = 0; i < blen && fz_len < sizeof(fz); i++) fz[fz_len++] = (uint8_t)rand();
            if (kind == 2 && r == 0 && blen > 8) { fz[fz_len - blen] = 2; fz[fz_len - blen + 1] = 0; fz[fz_len - blen + 2] = (uint8_t)(blen >> 8); fz[fz_len - blen + 3] = (uint8_t)(blen - 4); }
        }
        tls_io_t io = { fz_send, fz_recv, 0 };
        tls_t *t = tls_connect(&io, "fuzz.example");
        if (t) { accepted++; tls_close(t); }
    }
    printf("fuzz: 30000 malformed servers, %d accepted (expect 0), no crashes\n", accepted);
    return accepted != 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "fuzz")) return fuzz();
    if (argc < 3) return 2;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)atoi(argv[1])) };
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a))) { perror("connect"); return 1; }
    tls_io_t io = { sock_send, sock_recv, &fd };
    tls_t *t = tls_connect(&io, "localhost");
    if (!t) { printf("handshake failed: %s\n", tls_error()); return 1; }
    char req[256];
    snprintf(req, sizeof(req), "GET /%s HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n", argv[2]);
    if (tls_send(t, req, strlen(req)) < 0) { printf("send failed: %s\n", tls_error()); return 1; }
    static uint8_t body[1 << 20];
    size_t n = 0;
    for (;;) {
        int r = tls_recv(t, body + n, sizeof(body) - n, 500);
        if (r == 0) break;
        if (r < 0) { printf("recv failed (%d): %s\n", r, tls_error()); return 1; }
        n += (size_t)r;
    }
    tls_close(t);
    close(fd);
    /* strip the HTTP header */
    uint8_t *sep = memmem(body, n, "\r\n\r\n", 4);
    size_t off = sep ? (size_t)(sep - body) + 4 : 0;
    printf("received %zu bytes, body %zu bytes\n", n, n - off);
    if (argc > 3) {
        FILE *f = fopen(argv[3], "rb");
        static uint8_t want[1 << 20];
        size_t wn = fread(want, 1, sizeof(want), f);
        fclose(f);
        if (wn == n - off && !memcmp(want, body + off, wn)) printf("body matches %s\n", argv[3]);
        else { printf("BODY DIFFERS (want %zu bytes)\n", wn); return 1; }
    }
    return 0;
}
