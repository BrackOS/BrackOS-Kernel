#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "crypto.h"

static int fails;
static void hex(const uint8_t *p, size_t n, char *out) { for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", p[i]); }
static void unhex(const char *s, uint8_t *out) { for (; s[0] && s[1]; s += 2) { unsigned v; sscanf(s, "%2x", &v); *out++ = (uint8_t)v; } }
static void check(const char *name, const uint8_t *got, size_t n, const char *want) {
    char h[512]; hex(got, n, h);
    if (strcmp(h, want)) { printf("FAIL %s\n  got  %s\n  want %s\n", name, h, want); fails++; } else printf("ok   %s\n", name);
}

int main(void) {
    uint8_t out[64];
    sha256("abc", 3, out);
    check("sha256 abc", out, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha256("", 0, out);
    check("sha256 empty", out, 32, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, out);
    check("sha256 two blocks", out, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    { uint8_t big[1000]; memset(big, 'a', sizeof big); sha256_t c; sha256_init(&c); for (int i = 0; i < 1000; i++) sha256_update(&c, big, 1000); sha256_final(&c, out);
      check("sha256 million a", out, 32, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"); }

    { uint8_t key[20]; memset(key, 0x0b, 20); hmac_sha256(key, 20, "Hi There", 8, out);
      check("hmac rfc4231 #1", out, 32, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"); }
    { uint8_t ikm[22], salt[13], info[10], prk[32], okm[42];
      memset(ikm, 0x0b, 22); for (int i = 0; i < 13; i++) salt[i] = (uint8_t)i; for (int i = 0; i < 10; i++) info[i] = (uint8_t)(0xf0 + i);
      hkdf_extract(salt, 13, ikm, 22, prk);
      check("hkdf extract rfc5869 #1", prk, 32, "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5");
      hkdf_expand(prk, info, 10, okm, 42);
      check("hkdf expand rfc5869 #1", okm, 42, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865"); }

    { uint8_t key[16], pt[16]; unhex("000102030405060708090a0b0c0d0e0f", key); unhex("00112233445566778899aabbccddeeff", pt);
      aes128_t a; aes128_init(&a, key); aes128_encrypt(&a, pt, out);
      check("aes128 fips197", out, 16, "69c4e0d86a7b0430d8cdb78070b4c55a"); }

    { uint8_t key[16] = {0}, iv[12] = {0}, ct[64], tag[16], pt[64] = {0};
      aes128_gcm_encrypt(key, iv, 0, 0, 0, 0, ct, tag);
      check("gcm case 1 tag", tag, 16, "58e2fccefa7e3061367f1d57a4e7455a");
      aes128_gcm_encrypt(key, iv, 0, 0, pt, 16, ct, tag);
      check("gcm case 2 ct", ct, 16, "0388dace60b6a392f328c2b971b2fe78");
      check("gcm case 2 tag", tag, 16, "ab6e47d42cec13bdf53a67b21257bddf"); }
    { /* NIST GCM test case 4 (with AAD, partial block) */
      uint8_t key[16], iv[12], pt[60], aad[20], ct[60], tag[16], back[60];
      unhex("feffe9928665731c6d6a8f9467308308", key); unhex("cafebabefacedbaddecaf888", iv);
      unhex("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39", pt);
      unhex("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad);
      aes128_gcm_encrypt(key, iv, aad, 20, pt, 60, ct, tag);
      check("gcm case 4 ct", ct, 60, "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091");
      check("gcm case 4 tag", tag, 16, "5bc94fbc3221a5db94fae95ae7121a47");
      if (aes128_gcm_decrypt(key, iv, aad, 20, ct, 60, tag, back) != 0 || memcmp(back, pt, 60)) { printf("FAIL gcm decrypt\n"); fails++; } else printf("ok   gcm decrypt\n");
      tag[3] ^= 1;
      if (aes128_gcm_decrypt(key, iv, aad, 20, ct, 60, tag, back) == 0) { printf("FAIL gcm accepted a bad tag\n"); fails++; } else printf("ok   gcm rejects bad tag\n"); }

    { uint8_t k[32], u[32]; unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", k);
      unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", u);
      x25519(out, k, u); check("x25519 rfc7748 #1", out, 32, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"); }
    { uint8_t a[32], b[32], A[32], B[32], s1[32], s2[32];
      unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a);
      unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b);
      x25519_base(A, a); x25519_base(B, b);
      check("x25519 alice public", A, 32, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
      check("x25519 bob public", B, 32, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
      x25519(s1, a, B); x25519(s2, b, A);
      check("x25519 shared (alice)", s1, 32, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
      check("x25519 shared (bob)", s2, 32, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"); }

    printf(fails ? "FAILED (%d)\n" : "all crypto tests passed\n", fails);
    return fails != 0;
}
