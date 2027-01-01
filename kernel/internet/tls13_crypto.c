#include "tls13_crypto.h"
#include <string.h>

#define ROTR32(x, n) (((x) >> (n)) | ((x) << (32u - (n))))
#define ROTR32(x, n) (((x) >> (n)) | ((x) << (32u - (n))))
#define CHACHA_ROTL(x, n) (((x) << (n)) | ((x) >> (32u - (n))))

static const uint32_t sha256_k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t load_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void store_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void sha256_transform(sha256_ctx_t *ctx, const uint8_t block[64]) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = load_be32(block + i * 4);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROTR32(w[i - 15], 7) ^ ROTR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROTR32(w[i - 2], 17) ^ ROTR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = ctx->state[0]; b = ctx->state[1]; c = ctx->state[2]; d = ctx->state[3];
    e = ctx->state[4]; f = ctx->state[5]; g = ctx->state[6]; h = ctx->state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = ROTR32(e, 6) ^ ROTR32(e, 11) ^ ROTR32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + s1 + ch + sha256_k[i] + w[i];
        uint32_t s0 = ROTR32(a, 2) ^ ROTR32(a, 13) ^ ROTR32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

void sha256_init(sha256_ctx_t *ctx) {
    static const uint32_t init[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    memcpy(ctx->state, init, sizeof(init));
    ctx->bit_length = 0;
    ctx->buffer_len = 0;
}

void sha256_update(sha256_ctx_t *ctx, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    ctx->bit_length += (uint64_t)len * 8;
    while (len) {
        size_t take = 64 - ctx->buffer_len;
        if (take > len) take = len;
        memcpy(ctx->buffer + ctx->buffer_len, p, take);
        ctx->buffer_len += take;
        p += take;
        len -= take;
        if (ctx->buffer_len == 64) {
            sha256_transform(ctx, ctx->buffer);
            ctx->buffer_len = 0;
        }
    }
}

void sha256_final(sha256_ctx_t *ctx, uint8_t out[32]) {
    uint64_t bits = ctx->bit_length;
    ctx->buffer[ctx->buffer_len++] = 0x80;
    if (ctx->buffer_len > 56) {
        while (ctx->buffer_len < 64) ctx->buffer[ctx->buffer_len++] = 0;
        sha256_transform(ctx, ctx->buffer);
        ctx->buffer_len = 0;
    }
    while (ctx->buffer_len < 56) ctx->buffer[ctx->buffer_len++] = 0;
    for (int i = 0; i < 8; i++) {
        ctx->buffer[56 + i] = (uint8_t)(bits >> ((7 - i) * 8));
    }
    sha256_transform(ctx, ctx->buffer);
    for (int i = 0; i < 8; i++) store_be32(out + i * 4, ctx->state[i]);
}

void hmac_sha256(const uint8_t *key, size_t key_len,
                 const void *data, size_t data_len,
                 uint8_t out[32]) {
    uint8_t key_pad[64], inner[64], digest[32];
    memset(key_pad, 0, sizeof(key_pad));
    if (key_len > 64) {
        sha256_ctx_t ctx;
        sha256_init(&ctx);
        sha256_update(&ctx, key, key_len);
        sha256_final(&ctx, key_pad);
    } else if (key_len) {
        memcpy(key_pad, key, key_len);
    }
    for (int i = 0; i < 64; i++) inner[i] = key_pad[i] ^ 0x36u;
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, inner, 64);
    sha256_update(&ctx, data, data_len);
    sha256_final(&ctx, digest);
    for (int i = 0; i < 64; i++) key_pad[i] ^= 0x5cu;
    sha256_init(&ctx);
    sha256_update(&ctx, key_pad, 64);
    sha256_update(&ctx, digest, 32);
    sha256_final(&ctx, out);
}

void hkdf_extract_sha256(const uint8_t salt[32], const uint8_t ikm[32], uint8_t out[32]) {
    hmac_sha256(salt, 32, ikm, 32, out);
}

void hkdf_expand_label_sha256(const uint8_t secret[32],
                              const char *label,
                              const uint8_t *context, size_t context_len,
                              uint8_t *out, size_t out_len) {
    size_t label_len = strlen(label);
    if (label_len > 249 || context_len > 255 || out_len > 255 * 32) return;

    uint8_t info[520];
    size_t pos = 0;
    info[pos++] = (uint8_t)(out_len >> 8);
    info[pos++] = (uint8_t)out_len;
    info[pos++] = (uint8_t)(6 + label_len);
    memcpy(info + pos, "tls13 ", 6);
    pos += 6;
    memcpy(info + pos, label, label_len);
    pos += label_len;
    info[pos++] = (uint8_t)context_len;
    if (context_len) memcpy(info + pos, context, context_len);
    pos += context_len;

    size_t blocks = (out_len + 31) / 32;
    uint8_t prev[32];
    size_t produced = 0;
    for (size_t i = 1; i <= blocks; i++) {
        uint8_t input[32 + 520 + 1];
        size_t input_len = 0;
        if (i > 1) {
            memcpy(input, prev, 32);
            input_len = 32;
        }
        memcpy(input + input_len, info, pos);
        input_len += pos;
        input[input_len++] = (uint8_t)i;
        hmac_sha256(secret, 32, input, input_len, prev);
        size_t take = out_len - produced;
        if (take > 32) take = 32;
        memcpy(out + produced, prev, take);
        produced += take;
    }
}

typedef int64_t fe25519[16];

static void fe_copy(fe25519 r, const fe25519 a) {
    for (int i = 0; i < 16; i++) r[i] = a[i];
}

static void fe_set(fe25519 r, int64_t v) {
    r[0] = v;
    for (int i = 1; i < 16; i++) r[i] = 0;
}

static void fe_carry(fe25519 h) {
    for (int i = 0; i < 16; i++) {
        h[i] += (1LL << 16);
        int64_t c = h[i] >> 16;
        h[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        h[i] -= c << 16;
    }
}

static void fe_add(fe25519 r, const fe25519 a, const fe25519 b) {
    for (int i = 0; i < 16; i++) r[i] = a[i] + b[i];
}

static void fe_sub(fe25519 r, const fe25519 a, const fe25519 b) {
    for (int i = 0; i < 16; i++) r[i] = a[i] - b[i];
}

static void fe_mul(fe25519 r, const fe25519 a, const fe25519 b) {
    int64_t t[31] = {0};
    for (int i = 0; i < 16; i++) {
        for (int j = 0; j < 16; j++) {
            t[i + j] += a[i] * b[j];
        }
    }
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) r[i] = t[i];
    fe_carry(r);
    fe_carry(r);
}

static void fe_from_bytes(fe25519 r, const uint8_t a[32]) {
    for (int i = 0; i < 16; i++) {
        r[i] = (int64_t)a[2 * i] + ((int64_t)a[2 * i + 1] << 8);
    }
    r[15] &= 0x7fff;
}

static void fe_to_bytes(uint8_t r[32], const fe25519 a) {
    fe25519 t, m;
    fe_copy(t, a);
    fe_carry(t);
    fe_carry(t);
    fe_carry(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int64_t b = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        int64_t mask = -(1 - b);
        for (int i = 0; i < 16; i++) t[i] ^= mask & (t[i] ^ m[i]);
    }
    for (int i = 0; i < 16; i++) {
        r[2 * i] = (uint8_t)(t[i] & 0xff);
        r[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void fe_inv(fe25519 r, const fe25519 a) {
    fe25519 c;
    fe_copy(c, a);
    for (int i = 253; i >= 0; i--) {
        fe_mul(c, c, c);
        if (i != 2 && i != 4) fe_mul(c, c, a);
    }
    fe_copy(r, c);
}

static void fe_cswap(fe25519 x, fe25519 z, uint32_t swap) {
    int64_t mask = -(int64_t)swap;
    for (int i = 0; i < 16; i++) {
        int64_t t = mask & (x[i] ^ z[i]);
        x[i] ^= t;
        z[i] ^= t;
    }
}

int x25519(uint8_t out[32], const uint8_t secret[32], const uint8_t basepoint[32]) {
    uint8_t scalar[32];
    memcpy(scalar, secret, 32);
    scalar[0] &= 248;
    scalar[31] &= 127;
    scalar[31] |= 64;

    fe25519 x1, x2, z2, x3, z3, a, b, c, d, e, aa, bb, da, cb, a24;
    fe_from_bytes(x1, basepoint);
    fe_set(x2, 1);
    fe_set(z2, 0);
    fe_copy(x3, x1);
    fe_set(z3, 1);
    fe_set(a24, 121665);

    uint32_t swap = 0;
    for (int i = 254; i >= 0; i--) {
        uint32_t bit = (scalar[i >> 3] >> (i & 7)) & 1;
        swap ^= bit;
        fe_cswap(x2, x3, swap);
        fe_cswap(z2, z3, swap);
        swap = bit;

        fe_add(a, x2, z2);
        fe_sub(b, x2, z2);
        fe_add(c, x3, z3);
        fe_sub(d, x3, z3);
        fe_mul(da, d, a);
        fe_mul(cb, c, b);
        fe_add(e, da, cb);
        fe_sub(d, da, cb);
        fe_mul(x3, e, e);
        fe_mul(z3, d, d);
        fe_mul(z3, z3, x1);
        fe_mul(aa, a, a);
        fe_mul(bb, b, b);
        fe_mul(x2, aa, bb);
        fe_sub(e, aa, bb);
        fe_mul(d, a24, e);
        fe_add(z2, bb, d);
        fe_mul(z2, z2, e);
    }
    fe_cswap(x2, x3, swap);
    fe_cswap(z2, z3, swap);

    fe_inv(z2, z2);
    fe_mul(x2, x2, z2);
    fe_to_bytes(out, x2);

    uint8_t zero_check = 0;
    for (int i = 0; i < 32; i++) zero_check |= out[i];
    return zero_check ? 0 : -1;
}

static void chacha_quarter(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    *a += *b; *d ^= *a; *d = CHACHA_ROTL(*d, 16);
    *c += *d; *b ^= *c; *b = CHACHA_ROTL(*b, 12);
    *a += *b; *d ^= *a; *d = CHACHA_ROTL(*d, 8);
    *c += *d; *b ^= *c; *b = CHACHA_ROTL(*b, 7);
}

static void chacha20_block(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, uint8_t out[64]) {
    uint32_t x[16], o[16];
    x[0] = 0x61707865u; x[1] = 0x3320646eu; x[2] = 0x79622d32u; x[3] = 0x6b206574u;
    for (int i = 0; i < 8; i++) x[4 + i] = load_le32(key + i * 4);
    x[12] = counter;
    x[13] = load_le32(nonce);
    x[14] = load_le32(nonce + 4);
    x[15] = load_le32(nonce + 8);
    memcpy(o, x, sizeof(o));
    for (int i = 0; i < 10; i++) {
        chacha_quarter(&x[0], &x[4], &x[8], &x[12]);
        chacha_quarter(&x[1], &x[5], &x[9], &x[13]);
        chacha_quarter(&x[2], &x[6], &x[10], &x[14]);
        chacha_quarter(&x[3], &x[7], &x[11], &x[15]);
        chacha_quarter(&x[0], &x[5], &x[10], &x[15]);
        chacha_quarter(&x[1], &x[6], &x[11], &x[12]);
        chacha_quarter(&x[2], &x[7], &x[8], &x[13]);
        chacha_quarter(&x[3], &x[4], &x[9], &x[14]);
    }
    for (int i = 0; i < 16; i++) store_le32(out + i * 4, x[i] + o[i]);
}

static void chacha20_xor(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter,
                         const uint8_t *in, size_t len, uint8_t *out) {
    uint8_t block[64];
    while (len) {
        chacha20_block(key, nonce, counter++, block);
        size_t take = len > 64 ? 64 : len;
        for (size_t i = 0; i < take; i++) out[i] = in[i] ^ block[i];
        in += take;
        out += take;
        len -= take;
    }
}

typedef struct {
    uint32_t r[5];
    uint32_t h[5];
    uint32_t pad[4];
    size_t leftover;
    uint8_t buffer[16];
} poly1305_ctx_t;

static void poly1305_init(poly1305_ctx_t *st, const uint8_t key[32]) {
    st->r[0] = (load_le32(key + 0)) & 0x3ffffffu;
    st->r[1] = (load_le32(key + 3) >> 2) & 0x3ffff03u;
    st->r[2] = (load_le32(key + 6) >> 4) & 0x3ffc0ffu;
    st->r[3] = (load_le32(key + 9) >> 6) & 0x3f03fffu;
    st->r[4] = (load_le32(key + 12) >> 8) & 0x00fffffu;

    st->h[0] = st->h[1] = st->h[2] = st->h[3] = st->h[4] = 0;

    st->pad[0] = load_le32(key + 16);
    st->pad[1] = load_le32(key + 20);
    st->pad[2] = load_le32(key + 24);
    st->pad[3] = load_le32(key + 28);
    st->leftover = 0;
}

static void poly1305_blocks(poly1305_ctx_t *st, const uint8_t *m, size_t bytes, uint32_t hibit) {
    uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];

    while (bytes >= 16) {
        h0 += (load_le32(m + 0)) & 0x3ffffffu;
        h1 += (load_le32(m + 3) >> 2) & 0x3ffffffu;
        h2 += (load_le32(m + 6) >> 4) & 0x3ffffffu;
        h3 += (load_le32(m + 9) >> 6) & 0x3ffffffu;
        h4 += (load_le32(m + 12) >> 8) | hibit;

        uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

        uint32_t c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffffu;
        d1 += c; c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffffu;
        d2 += c; c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffffu;
        d3 += c; c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffffu;
        d4 += c; c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffffu;
        h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffffu;
        h1 += c;

        m += 16;
        bytes -= 16;
    }

    st->h[0] = h0; st->h[1] = h1; st->h[2] = h2; st->h[3] = h3; st->h[4] = h4;
}

static void poly1305_update(poly1305_ctx_t *st, const uint8_t *m, size_t bytes) {
    if (st->leftover) {
        size_t want = 16 - st->leftover;
        if (want > bytes) want = bytes;
        memcpy(st->buffer + st->leftover, m, want);
        bytes -= want;
        m += want;
        st->leftover += want;
        if (st->leftover < 16) return;
        poly1305_blocks(st, st->buffer, 16, 1u << 24);
        st->leftover = 0;
    }
    if (bytes >= 16) {
        size_t want = bytes & ~(size_t)15;
        poly1305_blocks(st, m, want, 1u << 24);
        m += want;
        bytes -= want;
    }
    if (bytes) {
        memcpy(st->buffer, m, bytes);
        st->leftover = bytes;
    }
}

static void poly1305_pad16(poly1305_ctx_t *st) {
    if (st->leftover) {
        uint8_t zeros[16] = {0};
        poly1305_update(st, zeros, 16 - st->leftover);
    }
}

static void poly1305_final(poly1305_ctx_t *st, uint8_t mac[16]) {
    if (st->leftover) {
        size_t i = st->leftover;
        st->buffer[i++] = 1;
        while (i < 16) st->buffer[i++] = 0;
        poly1305_blocks(st, st->buffer, 16, 0);
    }

    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
    uint32_t c = h1 >> 26; h1 &= 0x3ffffffu;
    h2 += c; c = h2 >> 26; h2 &= 0x3ffffffu;
    h3 += c; c = h3 >> 26; h3 &= 0x3ffffffu;
    h4 += c; c = h4 >> 26; h4 &= 0x3ffffffu;
    h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffffu;
    h1 += c;

    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffffu;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffffu;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffffu;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffffu;
    uint32_t g4 = h4 + c - (1u << 26);

    uint32_t mask = (g4 >> 31) - 1;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0;
    h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3;
    h4 = (h4 & mask) | g4;

    h0 = ((h0) | (h1 << 26)) & 0xffffffffu;
    h1 = ((h1 >> 6) | (h2 << 20)) & 0xffffffffu;
    h2 = ((h2 >> 12) | (h3 << 14)) & 0xffffffffu;
    h3 = ((h3 >> 18) | (h4 << 8)) & 0xffffffffu;

    uint64_t f = (uint64_t)h0 + st->pad[0]; h0 = (uint32_t)f;
    f = (uint64_t)h1 + st->pad[1] + (f >> 32); h1 = (uint32_t)f;
    f = (uint64_t)h2 + st->pad[2] + (f >> 32); h2 = (uint32_t)f;
    f = (uint64_t)h3 + st->pad[3] + (f >> 32); h3 = (uint32_t)f;

    store_le32(mac + 0, h0);
    store_le32(mac + 4, h1);
    store_le32(mac + 8, h2);
    store_le32(mac + 12, h3);
}

static void poly1305_aead_tag(const uint8_t poly_key[32],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *cipher, size_t cipher_len,
                              uint8_t tag[16]) {
    poly1305_ctx_t st;
    poly1305_init(&st, poly_key);
    if (aad_len) {
        poly1305_update(&st, aad, aad_len);
        poly1305_pad16(&st);
    }
    if (cipher_len) {
        poly1305_update(&st, cipher, cipher_len);
        poly1305_pad16(&st);
    }
    uint8_t lens[16];
    for (int i = 0; i < 8; i++) lens[i] = (uint8_t)((uint64_t)aad_len >> (i * 8));
    for (int i = 0; i < 8; i++) lens[8 + i] = (uint8_t)((uint64_t)cipher_len >> (i * 8));
    poly1305_update(&st, lens, 16);
    poly1305_final(&st, tag);
}

int chacha20_poly1305_encrypt(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *plain, size_t plain_len,
                              uint8_t *cipher, uint8_t tag[16]) {
    uint8_t poly_key[64];
    chacha20_block(key, nonce, 0, poly_key);
    chacha20_xor(key, nonce, 1, plain, plain_len, cipher);
    poly1305_aead_tag(poly_key, aad, aad_len, cipher, plain_len, tag);
    return 0;
}

int chacha20_poly1305_decrypt(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *cipher, size_t cipher_len,
                              const uint8_t tag[16],
                              uint8_t *plain) {
    uint8_t poly_key[64], check[16];
    chacha20_block(key, nonce, 0, poly_key);
    poly1305_aead_tag(poly_key, aad, aad_len, cipher, cipher_len, check);

    uint8_t diff = 0;
    for (int i = 0; i < 16; i++) diff |= check[i] ^ tag[i];
    if (diff != 0) return -1;

    chacha20_xor(key, nonce, 1, cipher, cipher_len, plain);
    return 0;
}
