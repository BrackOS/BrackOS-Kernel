#ifndef CRYPTO_H
#define CRYPTO_H

#include <stddef.h>
#include <stdint.h>

/* Cryptographic primitives written for BrackOS: SHA-256, HMAC, HKDF, AES-128, GCM, X25519.
 * Clear and compact rather than fast or hardened: table-driven AES and variable-time GHASH leak
 * timing information, which does not matter for a single-user machine fetching public files. */

typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t n; } sha256_t;
void sha256_init(sha256_t *c);
void sha256_update(sha256_t *c, const void *data, size_t len);
void sha256_final(sha256_t *c, uint8_t out[32]);          /* the context can be copied before this to snapshot a running hash */
void sha256(const void *data, size_t len, uint8_t out[32]);

void hmac_sha256(const uint8_t *key, size_t klen, const void *data, size_t len, uint8_t out[32]);
void hkdf_extract(const uint8_t *salt, size_t slen, const uint8_t *ikm, size_t ilen, uint8_t prk[32]);
void hkdf_expand(const uint8_t prk[32], const uint8_t *info, size_t ilen, uint8_t *out, size_t olen);   /* olen <= 255*32 */

typedef struct { uint8_t rk[176]; } aes128_t;
void aes128_init(aes128_t *a, const uint8_t key[16]);
void aes128_encrypt(const aes128_t *a, const uint8_t in[16], uint8_t out[16]);

/* AES-128-GCM with a 12-byte nonce and a 16-byte tag */
void aes128_gcm_encrypt(const uint8_t key[16], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                        const uint8_t *pt, size_t len, uint8_t *ct, uint8_t tag[16]);
int  aes128_gcm_decrypt(const uint8_t key[16], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                        const uint8_t *ct, size_t len, const uint8_t tag[16], uint8_t *pt);   /* 0 = ok, -1 = bad tag */

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
void x25519_base(uint8_t out[32], const uint8_t scalar[32]);

#endif
