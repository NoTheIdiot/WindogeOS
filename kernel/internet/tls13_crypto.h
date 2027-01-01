#ifndef TLS13_CRYPTO_H
#define TLS13_CRYPTO_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t state[8];
    uint64_t bit_length;
    uint8_t buffer[64];
    size_t buffer_len;
} sha256_ctx_t;

void sha256_init(sha256_ctx_t *ctx);
void sha256_update(sha256_ctx_t *ctx, const void *data, size_t len);
void sha256_final(sha256_ctx_t *ctx, uint8_t out[32]);
void hmac_sha256(const uint8_t *key, size_t key_len,
                 const void *data, size_t data_len,
                 uint8_t out[32]);
void hkdf_extract_sha256(const uint8_t salt[32], const uint8_t ikm[32],
                         uint8_t out[32]);
void hkdf_expand_label_sha256(const uint8_t secret[32],
                              const char *label,
                              const uint8_t *context, size_t context_len,
                              uint8_t *out, size_t out_len);
int x25519(uint8_t out[32], const uint8_t secret[32],
           const uint8_t basepoint[32]);
int chacha20_poly1305_encrypt(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *plain, size_t plain_len,
                              uint8_t *cipher, uint8_t tag[16]);
int chacha20_poly1305_decrypt(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *cipher, size_t cipher_len,
                              const uint8_t tag[16],
                              uint8_t *plain);

#endif
