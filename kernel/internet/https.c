#include <dogeio.h>
#include <string.h>
#include <bool.h>
#include <stdint.h>

#ifndef __cplusplus
#ifndef bool
#define bool _Bool
#define true 1
#define false 0
#endif
#endif

typedef uint64_t fe51[5];

static const uint64_t MASK51 = (1ULL << 51) - 1ULL;

static void fe51_zero(fe51 h) {
    h[0] = 0ULL;
    h[1] = 0ULL;
    h[2] = 0ULL;
    h[3] = 0ULL;
    h[4] = 0ULL;
}

static void fe51_one(fe51 h) {
    h[0] = 1ULL;
    h[1] = 0ULL;
    h[2] = 0ULL;
    h[3] = 0ULL;
    h[4] = 0ULL;
}

static void fe51_copy(fe51 dst, const fe51 src) {
    for (int i = 0; i < 5; i++) {
        dst[i] = src[i];
    }
}

static void fe51_cswap(fe51 a, fe51 b, uint64_t cond) {
    uint64_t mask = (uint64_t)0 - (cond & 1ULL);
    for (int i = 0; i < 5; i++) {
        uint64_t t = mask & (a[i] ^ b[i]);
        a[i] ^= t;
        b[i] ^= t;
    }
}

static void fe51_carry_reduce(fe51 h) {
    __uint128_t t0 = h[0];
    __uint128_t t1 = h[1];
    __uint128_t t2 = h[2];
    __uint128_t t3 = h[3];
    __uint128_t t4 = h[4];

    t1 += t0 >> 51; t0 &= MASK51;
    t2 += t1 >> 51; t1 &= MASK51;
    t3 += t2 >> 51; t2 &= MASK51;
    t4 += t3 >> 51; t3 &= MASK51;
    t0 += (t4 >> 51) * 19ULL; t4 &= MASK51;
    t1 += t0 >> 51; t0 &= MASK51;

    h[0] = (uint64_t)t0;
    h[1] = (uint64_t)t1;
    h[2] = (uint64_t)t2;
    h[3] = (uint64_t)t3;
    h[4] = (uint64_t)t4;
}

static void fe51_add(fe51 out, const fe51 a, const fe51 b) {
    for (int i = 0; i < 5; i++) {
        out[i] = a[i] + b[i];
    }
    fe51_carry_reduce(out);
}

static void fe51_sub(fe51 out, const fe51 a, const fe51 b) {
    static const uint64_t TWO_P0 = (MASK51 - 37ULL);
    static const uint64_t TWO_P_HI = MASK51;

    out[0] = a[0] + TWO_P0 - b[0];
    out[1] = a[1] + TWO_P_HI - b[1];
    out[2] = a[2] + TWO_P_HI - b[2];
    out[3] = a[3] + TWO_P_HI - b[3];
    out[4] = a[4] + TWO_P_HI - b[4];
    fe51_carry_reduce(out);
}

static void fe51_mul(fe51 out, const fe51 a, const fe51 b) {
    uint64_t r0 = a[0], r1 = a[1], r2 = a[2], r3 = a[3], r4 = a[4];
    uint64_t s0 = b[0], s1 = b[1], s2 = b[2], s3 = b[3], s4 = b[4];

    uint64_t s1_19 = s1 * 19ULL;
    uint64_t s2_19 = s2 * 19ULL;
    uint64_t s3_19 = s3 * 19ULL;
    uint64_t s4_19 = s4 * 19ULL;

    __uint128_t c0 = (__uint128_t)r0 * s0
                  + (__uint128_t)r1 * s4_19
                  + (__uint128_t)r2 * s3_19
                  + (__uint128_t)r3 * s2_19
                  + (__uint128_t)r4 * s1_19;

    __uint128_t c1 = (__uint128_t)r0 * s1
                  + (__uint128_t)r1 * s0
                  + (__uint128_t)r2 * s4_19
                  + (__uint128_t)r3 * s3_19
                  + (__uint128_t)r4 * s2_19;

    __uint128_t c2 = (__uint128_t)r0 * s2
                  + (__uint128_t)r1 * s1
                  + (__uint128_t)r2 * s0
                  + (__uint128_t)r3 * s4_19
                  + (__uint128_t)r4 * s3_19;

    __uint128_t c3 = (__uint128_t)r0 * s3
                  + (__uint128_t)r1 * s2
                  + (__uint128_t)r2 * s1
                  + (__uint128_t)r3 * s0
                  + (__uint128_t)r4 * s4_19;

    __uint128_t c4 = (__uint128_t)r0 * s4
                  + (__uint128_t)r1 * s3
                  + (__uint128_t)r2 * s2
                  + (__uint128_t)r3 * s1
                  + (__uint128_t)r4 * s0;

    c1 += c0 >> 51; c0 &= MASK51;
    c2 += c1 >> 51; c1 &= MASK51;
    c3 += c2 >> 51; c2 &= MASK51;
    c4 += c3 >> 51; c3 &= MASK51;
    c0 += (c4 >> 51) * 19ULL; c4 &= MASK51;
    c1 += c0 >> 51; c0 &= MASK51;

    out[0] = (uint64_t)c0;
    out[1] = (uint64_t)c1;
    out[2] = (uint64_t)c2;
    out[3] = (uint64_t)c3;
    out[4] = (uint64_t)c4;
}

static void fe51_sq(fe51 out, const fe51 a) {
    fe51_mul(out, a, a);
}

static void fe51_mul_c(fe51 out, const fe51 a, uint64_t c) {
    __uint128_t t0 = (__uint128_t)a[0] * c;
    __uint128_t t1 = (__uint128_t)a[1] * c;
    __uint128_t t2 = (__uint128_t)a[2] * c;
    __uint128_t t3 = (__uint128_t)a[3] * c;
    __uint128_t t4 = (__uint128_t)a[4] * c;

    t1 += t0 >> 51; t0 &= MASK51;
    t2 += t1 >> 51; t1 &= MASK51;
    t3 += t2 >> 51; t2 &= MASK51;
    t4 += t3 >> 51; t3 &= MASK51;
    t0 += (t4 >> 51) * 19ULL; t4 &= MASK51;
    t1 += t0 >> 51; t0 &= MASK51;

    out[0] = (uint64_t)t0;
    out[1] = (uint64_t)t1;
    out[2] = (uint64_t)t2;
    out[3] = (uint64_t)t3;
    out[4] = (uint64_t)t4;
}

static void fe51_sq_n(fe51 out, const fe51 a, int n) {
    fe51_copy(out, a);
    for (int i = 0; i < n; i++) {
        fe51_sq(out, out);
    }
}

static void fe51_invert(fe51 out, const fe51 z) {
    fe51 t0, t1, t2, t3;

    fe51_sq(t0, z);
    fe51_sq_n(t1, t0, 2);
    fe51_mul(t1, t1, z);
    fe51_mul(t0, t0, t1);
    fe51_sq(t2, t0);
    fe51_mul(t1, t1, t2);

    fe51_sq_n(t2, t1, 5);
    fe51_mul(t1, t2, t1);

    fe51_sq_n(t2, t1, 10);
    fe51_mul(t2, t2, t1);

    fe51_sq_n(t3, t2, 20);
    fe51_mul(t2, t3, t2);

    fe51_sq_n(t2, t2, 10);
    fe51_mul(t1, t2, t1);

    fe51_sq_n(t2, t1, 50);
    fe51_mul(t2, t2, t1);

    fe51_sq_n(t3, t2, 100);
    fe51_mul(t2, t3, t2);

    fe51_sq_n(t2, t2, 50);
    fe51_mul(t1, t2, t1);

    fe51_sq_n(t1, t1, 5);
    fe51_mul(out, t1, t0);
}

static void fe51_from_bytes(fe51 h, const uint8_t s[32]) {
    uint64_t l0 = 0, l1 = 0, l2 = 0, l3 = 0, l4 = 0;

    for (int i = 0; i < 8; i++) {
        l0 |= ((uint64_t)s[i]) << (8 * i);
    }
    for (int i = 0; i < 8; i++) {
        l1 |= ((uint64_t)s[6 + i]) << (8 * i);
    }
    for (int i = 0; i < 8; i++) {
        l2 |= ((uint64_t)s[12 + i]) << (8 * i);
    }
    for (int i = 0; i < 8; i++) {
        l3 |= ((uint64_t)s[19 + i]) << (8 * i);
    }
    for (int i = 0; i < 7; i++) {
        l4 |= ((uint64_t)s[25 + i]) << (8 * i);
    }

    h[0] = l0 & MASK51;
    h[1] = (l1 >> 3) & MASK51;
    h[2] = (l2 >> 6) & MASK51;
    h[3] = (l3 >> 1) & MASK51;
    h[4] = (l4 >> 4) & MASK51;
    fe51_carry_reduce(h);
}

static void fe51_to_bytes(uint8_t out[32], const fe51 h_in) {
    fe51 h;
    fe51_copy(h, h_in);
    fe51_carry_reduce(h);

    uint64_t q = (h[0] + 19ULL) >> 51;
    q = (h[1] + q) >> 51;
    q = (h[2] + q) >> 51;
    q = (h[3] + q) >> 51;
    q = (h[4] + q) >> 51;

    uint64_t carry = 19ULL * q;
    for (int i = 0; i < 5; i++) {
        carry += h[i];
        h[i] = carry & MASK51;
        carry >>= 51;
    }

    __uint128_t acc = 0;
    int bit_pos = 0;
    size_t out_idx = 0;

    for (int limb = 0; limb < 5; limb++) {
        acc |= (__uint128_t)h[limb] << bit_pos;
        bit_pos += 51;
        while (bit_pos >= 8 && out_idx < 32u) {
            out[out_idx++] = (uint8_t)(acc & 0xFFu);
            acc >>= 8;
            bit_pos -= 8;
        }
    }
    while (out_idx < 32u) {
        out[out_idx++] = (uint8_t)(acc & 0xFFu);
        acc >>= 8;
    }
}

bool x25519_scalar_mult(uint8_t shared_out[32],
                         const uint8_t scalar_in[32],
                         const uint8_t u_in[32]) {
    if (!shared_out || !scalar_in || !u_in) {
        return false;
    }

    uint8_t e[32];
    uint8_t u_bytes[32];
    for (size_t i = 0; i < 32u; i++) {
        e[i] = scalar_in[i];
        u_bytes[i] = u_in[i];
    }

    e[0]  &= 248u;
    e[31] &= 127u;
    e[31] |= 64u;
    u_bytes[31] &= 127u;

    fe51 x1, x2, z2, x3, z3;
    fe51_from_bytes(x1, u_bytes);
    fe51_one(x2);
    fe51_zero(z2);
    fe51_copy(x3, x1);
    fe51_one(z3);

    uint64_t swap = 0ULL;
    for (int pos = 254; pos >= 0; pos--) {
        uint64_t kt = (uint64_t)((e[pos >> 3] >> (pos & 7)) & 1u);
        swap ^= kt;
        fe51_cswap(x2, x3, swap);
        fe51_cswap(z2, z3, swap);
        swap = kt;

        fe51 a, aa, b, bb, e_sub, c, d, da, cb;
        fe51 t1, t2;

        fe51_add(a, x2, z2);
        fe51_sq(aa, a);
        fe51_sub(b, x2, z2);
        fe51_sq(bb, b);
        fe51_sub(e_sub, aa, bb);
        fe51_add(c, x3, z3);
        fe51_sub(d, x3, z3);
        fe51_mul(da, d, a);
        fe51_mul(cb, c, b);

        fe51_add(t1, da, cb);
        fe51_sq(x3, t1);

        fe51_sub(t1, da, cb);
        fe51_sq(t2, t1);
        fe51_mul(z3, x1, t2);

        fe51_mul(x2, aa, bb);

        fe51_mul_c(t1, e_sub, 121666ULL);
        fe51_add(t2, aa, t1);
        fe51_mul(z2, e_sub, t2);
    }

    fe51_cswap(x2, x3, swap);
    fe51_cswap(z2, z3, swap);

    fe51 z_inv, result;
    fe51_invert(z_inv, z2);
    fe51_mul(result, x2, z_inv);
    fe51_to_bytes(shared_out, result);
    return true;
}

void x25519_basepoint_mul(uint8_t pub[32], const uint8_t priv[32]) {
    uint8_t basepoint[32];
    for (size_t i = 0; i < 32u; i++) {
        basepoint[i] = 0u;
    }
    basepoint[0] = 9u;
    (void)x25519_scalar_mult(pub, priv, basepoint);
}

static void put_u16_be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static void put_u24_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 16) & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)(v & 0xFFu);
}

static uint16_t get_u16_be(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t get_u24_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2];
}

static uint32_t load_u32_le(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void store_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t rotl32(uint32_t v, int c) {
    return (v << c) | (v >> (32 - c));
}

static void chacha20_quarter_round(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    *a += *b; *d ^= *a; *d = rotl32(*d, 16);
    *c += *d; *b ^= *c; *b = rotl32(*b, 12);
    *a += *b; *d ^= *a; *d = rotl32(*d, 8);
    *c += *d; *b ^= *c; *b = rotl32(*b, 7);
}

static void chacha20_block(const uint8_t key[32], uint32_t counter,
                           const uint8_t nonce[12], uint8_t out[64]) {
    static const uint8_t sigma[16] = "expand 32-byte k";
    uint32_t state[16];
    uint32_t working[16];

    for (int i = 0; i < 4; i++) {
        state[i] = load_u32_le(sigma + i * 4);
    }
    for (int i = 0; i < 8; i++) {
        state[4 + i] = load_u32_le(key + i * 4);
    }
    state[12] = counter;
    state[13] = load_u32_le(nonce);
    state[14] = load_u32_le(nonce + 4);
    state[15] = load_u32_le(nonce + 8);

    for (int i = 0; i < 16; i++) {
        working[i] = state[i];
    }

    for (int r = 0; r < 10; r++) {
        chacha20_quarter_round(&working[0], &working[4], &working[8],  &working[12]);
        chacha20_quarter_round(&working[1], &working[5], &working[9],  &working[13]);
        chacha20_quarter_round(&working[2], &working[6], &working[10], &working[14]);
        chacha20_quarter_round(&working[3], &working[7], &working[11], &working[15]);

        chacha20_quarter_round(&working[0], &working[5], &working[10], &working[15]);
        chacha20_quarter_round(&working[1], &working[6], &working[11], &working[12]);
        chacha20_quarter_round(&working[2], &working[7], &working[8],  &working[13]);
        chacha20_quarter_round(&working[3], &working[4], &working[9],  &working[14]);
    }

    for (int i = 0; i < 16; i++) {
        store_u32_le(out + i * 4, working[i] + state[i]);
    }
}

static void chacha20_xor(const uint8_t key[32], uint32_t counter,
                         const uint8_t nonce[12], const uint8_t *in,
                         uint8_t *out, size_t len) {
    uint8_t block[64];
    size_t offset = 0;
    while (offset < len) {
        chacha20_block(key, counter++, nonce, block);
        size_t take = len - offset;
        if (take > sizeof(block)) {
            take = sizeof(block);
        }
        for (size_t i = 0; i < take; i++) {
            out[offset + i] = in ? (in[offset + i] ^ block[i]) : block[i];
        }
        offset += take;
    }
}

static void poly1305_mac(const uint8_t key[32], const uint8_t *aad, size_t aad_len,
                         const uint8_t *ct, size_t ct_len, uint8_t tag[16]) {
    uint32_t r0 = load_u32_le(key + 0)  & 0x0FFFFFFFu;
    uint32_t r1 = load_u32_le(key + 4)  & 0x0FFFFFFCu;
    uint32_t r2 = load_u32_le(key + 8)  & 0x0FFFFFFCu;
    uint32_t r3 = load_u32_le(key + 12) & 0x0FFFFFFCu;

    uint64_t r[5] = {
        r0 & 0x3FFFFFFULL,
        ((uint64_t)r1 << 6 | (r0 >> 26)) & 0x3FFFFFFULL,
        ((uint64_t)r2 << 12 | (r1 >> 20)) & 0x3FFFFFFULL,
        ((uint64_t)r3 << 18 | (r2 >> 14)) & 0x3FFFFFFULL,
        (r3 >> 8) & 0x3FFFFFFULL
    };

    uint64_t h[5] = { 0, 0, 0, 0, 0 };

    const uint8_t *parts[2] = { aad, ct };
    size_t part_lens[2] = { aad_len, ct_len };

    for (size_t seg = 0; seg < 2; seg++) {
        const uint8_t *p = parts[seg];
        size_t rem = part_lens[seg];
        while (rem > 0) {
            uint8_t blk[16] = { 0 };
            size_t n = rem < 16u ? rem : 16u;
            if (p && n > 0) {
                memcpy(blk, p, n);
                p += n;
            }
            rem -= n;

            uint32_t w0 = load_u32_le(blk + 0);
            uint32_t w1 = load_u32_le(blk + 4);
            uint32_t w2 = load_u32_le(blk + 8);
            uint32_t w3 = load_u32_le(blk + 12);

            h[0] += w0 & 0x3FFFFFFULL;
            h[1] += (((uint64_t)w1 << 32) | w0) >> 26 & 0x3FFFFFFULL;
            h[2] += (((uint64_t)w2 << 32) | w1) >> 20 & 0x3FFFFFFULL;
            h[3] += (((uint64_t)w3 << 32) | w2) >> 14 & 0x3FFFFFFULL;
            h[4] += (w3 >> 8) | (n == 16u ? (1ULL << 24) : (1ULL << (8 * (n - 12))));

            uint64_t s1 = r[1] * 5ULL, s2 = r[2] * 5ULL, s3 = r[3] * 5ULL, s4 = r[4] * 5ULL;
            __uint128_t d0 = (__uint128_t)h[0]*r[0] + (__uint128_t)h[1]*s4 + (__uint128_t)h[2]*s3 + (__uint128_t)h[3]*s2 + (__uint128_t)h[4]*s1;
            __uint128_t d1 = (__uint128_t)h[0]*r[1] + (__uint128_t)h[1]*r[0] + (__uint128_t)h[2]*s4 + (__uint128_t)h[3]*s3 + (__uint128_t)h[4]*s2;
            __uint128_t d2 = (__uint128_t)h[0]*r[2] + (__uint128_t)h[1]*r[1] + (__uint128_t)h[2]*r[0] + (__uint128_t)h[3]*s4 + (__uint128_t)h[4]*s3;
            __uint128_t d3 = (__uint128_t)h[0]*r[3] + (__uint128_t)h[1]*r[2] + (__uint128_t)h[2]*r[1] + (__uint128_t)h[3]*r[0] + (__uint128_t)h[4]*s4;
            __uint128_t d4 = (__uint128_t)h[0]*r[4] + (__uint128_t)h[1]*r[3] + (__uint128_t)h[2]*r[2] + (__uint128_t)h[3]*r[1] + (__uint128_t)h[4]*r[0];

            uint64_t c;
            c = (uint64_t)(d0 >> 26); h[0] = (uint64_t)d0 & 0x3FFFFFFULL; d1 += c;
            c = (uint64_t)(d1 >> 26); h[1] = (uint64_t)d1 & 0x3FFFFFFULL; d2 += c;
            c = (uint64_t)(d2 >> 26); h[2] = (uint64_t)d2 & 0x3FFFFFFULL; d3 += c;
            c = (uint64_t)(d3 >> 26); h[3] = (uint64_t)d3 & 0x3FFFFFFULL; d4 += c;
            c = (uint64_t)(d4 >> 26); h[4] = (uint64_t)d4 & 0x3FFFFFFULL; h[0] += c * 5ULL;
            c = h[0] >> 26; h[0] &= 0x3FFFFFFULL; h[1] += c;
        }
    }

    uint8_t lens_block[16];
    for (int i = 0; i < 8; i++) {
        lens_block[i]     = (uint8_t)((aad_len >> (8 * i)) & 0xFFu);
        lens_block[8 + i] = (uint8_t)((ct_len >> (8 * i)) & 0xFFu);
    }
    {
        uint32_t w0 = load_u32_le(lens_block + 0);
        uint32_t w1 = load_u32_le(lens_block + 4);
        uint32_t w2 = load_u32_le(lens_block + 8);
        uint32_t w3 = load_u32_le(lens_block + 12);

        h[0] += w0 & 0x3FFFFFFULL;
        h[1] += (((uint64_t)w1 << 32) | w0) >> 26 & 0x3FFFFFFULL;
        h[2] += (((uint64_t)w2 << 32) | w1) >> 20 & 0x3FFFFFFULL;
        h[3] += (((uint64_t)w3 << 32) | w2) >> 14 & 0x3FFFFFFULL;
        h[4] += (w3 >> 8) | (1ULL << 24);

        uint64_t s1 = r[1] * 5ULL, s2 = r[2] * 5ULL, s3 = r[3] * 5ULL, s4 = r[4] * 5ULL;
        __uint128_t d0 = (__uint128_t)h[0]*r[0] + (__uint128_t)h[1]*s4 + (__uint128_t)h[2]*s3 + (__uint128_t)h[3]*s2 + (__uint128_t)h[4]*s1;
        __uint128_t d1 = (__uint128_t)h[0]*r[1] + (__uint128_t)h[1]*r[0] + (__uint128_t)h[2]*s4 + (__uint128_t)h[3]*s3 + (__uint128_t)h[4]*s2;
        __uint128_t d2 = (__uint128_t)h[0]*r[2] + (__uint128_t)h[1]*r[1] + (__uint128_t)h[2]*r[0] + (__uint128_t)h[3]*s4 + (__uint128_t)h[4]*s3;
        __uint128_t d3 = (__uint128_t)h[0]*r[3] + (__uint128_t)h[1]*r[2] + (__uint128_t)h[2]*r[1] + (__uint128_t)h[3]*r[0] + (__uint128_t)h[4]*s4;
        __uint128_t d4 = (__uint128_t)h[0]*r[4] + (__uint128_t)h[1]*r[3] + (__uint128_t)h[2]*r[2] + (__uint128_t)h[3]*r[1] + (__uint128_t)h[4]*r[0];

        uint64_t c;
        c = (uint64_t)(d0 >> 26); h[0] = (uint64_t)d0 & 0x3FFFFFFULL; d1 += c;
        c = (uint64_t)(d1 >> 26); h[1] = (uint64_t)d1 & 0x3FFFFFFULL; d2 += c;
        c = (uint64_t)(d2 >> 26); h[2] = (uint64_t)d2 & 0x3FFFFFFULL; d3 += c;
        c = (uint64_t)(d3 >> 26); h[3] = (uint64_t)d3 & 0x3FFFFFFULL; d4 += c;
        c = (uint64_t)(d4 >> 26); h[4] = (uint64_t)d4 & 0x3FFFFFFULL; h[0] += c * 5ULL;
        c = h[0] >> 26; h[0] &= 0x3FFFFFFULL; h[1] += c;
    }

    uint64_t c = h[1] >> 26; h[1] &= 0x3FFFFFFULL; h[2] += c;
             c = h[2] >> 26; h[2] &= 0x3FFFFFFULL; h[3] += c;
             c = h[3] >> 26; h[3] &= 0x3FFFFFFULL; h[4] += c;
             c = h[4] >> 26; h[4] &= 0x3FFFFFFULL; h[0] += c * 5ULL;
             c = h[0] >> 26; h[0] &= 0x3FFFFFFULL; h[1] += c;

    uint64_t g0 = h[0] + 5ULL; c = g0 >> 26; g0 &= 0x3FFFFFFULL;
    uint64_t g1 = h[1] + c;    c = g1 >> 26; g1 &= 0x3FFFFFFULL;
    uint64_t g2 = h[2] + c;    c = g2 >> 26; g2 &= 0x3FFFFFFULL;
    uint64_t g3 = h[3] + c;    c = g3 >> 26; g3 &= 0x3FFFFFFULL;
    uint64_t g4 = h[4] + c - (1ULL << 26);

    uint64_t mask = (g4 >> 63) - 1ULL;
    h[0] = (h[0] & ~mask) | (g0 & mask);
    h[1] = (h[1] & ~mask) | (g1 & mask);
    h[2] = (h[2] & ~mask) | (g2 & mask);
    h[3] = (h[3] & ~mask) | (g3 & mask);
    h[4] = (h[4] & ~mask) | (g4 & mask);

    uint64_t f0 = ((h[0]      ) | (h[1] << 26)) + load_u32_le(key + 16);
    uint64_t f1 = ((h[1] >>  6) | (h[2] << 20)) + load_u32_le(key + 20) + (f0 >> 32);
    uint64_t f2 = ((h[2] >> 12) | (h[3] << 14)) + load_u32_le(key + 24) + (f1 >> 32);
    uint64_t f3 = ((h[3] >> 18) | (h[4] <<  8)) + load_u32_le(key + 28) + (f2 >> 32);

    store_u32_le(tag + 0,  (uint32_t)f0);
    store_u32_le(tag + 4,  (uint32_t)f1);
    store_u32_le(tag + 8,  (uint32_t)f2);
    store_u32_le(tag + 12, (uint32_t)f3);
}

static bool ct_eq16(const uint8_t a[16], const uint8_t b[16]) {
    uint8_t diff = 0;
    for (size_t i = 0; i < 16u; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0u;
}

static bool cpu_has_rdrand(void) {
    uint32_t eax = 1u, ebx = 0u, ecx = 0u, edx = 0u;
    __asm__ volatile("cpuid"
                     : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    return (ecx & (1u << 30)) != 0u;
}

static bool hw_rdrand64(uint64_t *out) {
    uint8_t ok = 0u;
    uint64_t val = 0u;
    for (int i = 0; i < 16; i++) {
        __asm__ volatile("rdrand %0; setc %1"
                         : "=r"(val), "=qm"(ok));
        if (ok) {
            *out = val;
            return true;
        }
    }
    return false;
}

static uint64_t hw_rdtsc(void) {
    uint32_t lo = 0u, hi = 0u;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static uint64_t splitmix64_next(uint64_t *state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

void tls13_crypto_random(uint8_t *out, size_t len) {
    if (!out || len == 0u) {
        return;
    }

    static uint64_t prng_state = 0ULL;
    if (prng_state == 0ULL) {
        prng_state = hw_rdtsc() ^ 0xA5A55A5A12345678ULL;
    }

    bool use_rdrand = cpu_has_rdrand();
    size_t pos = 0u;

    while (pos < len) {
        uint64_t word = 0u;
        if (!use_rdrand || !hw_rdrand64(&word)) {
            prng_state ^= hw_rdtsc();
            word = splitmix64_next(&prng_state);
        } else {
            prng_state ^= word;
        }
        for (size_t b = 0u; b < 8u && pos < len; b++) {
            out[pos++] = (uint8_t)(word & 0xFFu);
            word >>= 8;
        }
    }
}

bool tls13_crypto_x25519_keypair(uint8_t priv[32], uint8_t pub[32]) {
    if (!priv || !pub) {
        return false;
    }

    tls13_crypto_random(priv, 32u);
    priv[0]  &= 248u;
    priv[31] &= 127u;
    priv[31] |= 64u;

    x25519_basepoint_mul(pub, priv);
    return true;
}

static void build_tls13_nonce(const tls13_traffic_key_t *tk, uint8_t nonce[12]) {
    for (size_t i = 0u; i < 12u; i++) {
        nonce[i] = (i < tk->iv_len) ? tk->iv[i] : 0u;
    }
    uint64_t s = tk->seq;
    for (size_t i = 0u; i < 8u; i++) {
        nonce[11u - i] ^= (uint8_t)(s & 0xFFu);
        s >>= 8;
    }
}

bool aead_seal_raw(uint8_t cipher_suite_hint,
                   const uint8_t *key, size_t key_len,
                   const uint8_t nonce[12],
                   const uint8_t *aad, size_t aad_len,
                   const uint8_t *plain, size_t plain_len,
                   uint8_t *out_ct, uint8_t out_tag[16]) {
    (void)cipher_suite_hint;
    if (!key || key_len != 32u || !nonce || !out_ct || !out_tag) {
        return false;
    }
    if (!plain && plain_len > 0u) {
        return false;
    }

    uint8_t poly_key[32];
    chacha20_xor(key, 0u, nonce, NULL, poly_key, sizeof(poly_key));
    chacha20_xor(key, 1u, nonce, plain, out_ct, plain_len);
    poly1305_mac(poly_key, aad, aad_len, out_ct, plain_len, out_tag);
    memset(poly_key, 0, sizeof(poly_key));
    return true;
}

bool aead_open_raw(uint8_t cipher_suite_hint,
                   const uint8_t *key, size_t key_len,
                   const uint8_t nonce[12],
                   const uint8_t *aad, size_t aad_len,
                   const uint8_t *ct, size_t ct_len,
                   const uint8_t tag[16],
                   uint8_t *out_plain) {
    (void)cipher_suite_hint;
    if (!key || key_len != 32u || !nonce || !tag || !out_plain) {
        return false;
    }
    if (!ct && ct_len > 0u) {
        return false;
    }

    uint8_t poly_key[32];
    uint8_t expected_tag[16];
    chacha20_xor(key, 0u, nonce, NULL, poly_key, sizeof(poly_key));
    poly1305_mac(poly_key, aad, aad_len, ct, ct_len, expected_tag);
    memset(poly_key, 0, sizeof(poly_key));

    if (!ct_eq16(expected_tag, tag)) {
        memset(expected_tag, 0, sizeof(expected_tag));
        return false;
    }
    memset(expected_tag, 0, sizeof(expected_tag));

    chacha20_xor(key, 1u, nonce, ct, out_plain, ct_len);
    return true;
}

bool tls13_crypto_aead_encrypt(const tls13_traffic_key_t *tk,
                               uint8_t inner_content_type,
                               const uint8_t *plain, size_t plain_len,
                               const uint8_t *aad, size_t aad_len,
                               uint8_t *out_cipher, size_t *out_cipher_len) {
    if (!tk || !tk->active || !out_cipher || !out_cipher_len) {
        return false;
    }
    if (!plain && plain_len > 0u) {
        return false;
    }
    if (tk->key_len == 0u || tk->key_len > TLS13_KEY_MAX_LEN || plain_len > 16384u) {
        return false;
    }

    static uint8_t inner_plain[16384u + 1u];
    if (plain_len > 0u) {
        memcpy(inner_plain, plain, plain_len);
    }
    inner_plain[plain_len] = inner_content_type;
    size_t inner_len = plain_len + 1u;

    uint8_t nonce[12];
    build_tls13_nonce(tk, nonce);

    uint8_t tag[16];
    if (!aead_seal_raw((uint8_t)tk->key_len, tk->key, tk->key_len,
                       nonce, aad, aad_len,
                       inner_plain, inner_len,
                       out_cipher, tag)) {
        return false;
    }

    memcpy(out_cipher + inner_len, tag, sizeof(tag));
    *out_cipher_len = inner_len + sizeof(tag);
    return true;
}

bool tls13_crypto_aead_decrypt(const tls13_traffic_key_t *tk,
                               const uint8_t *cipher, size_t cipher_len,
                               const uint8_t *aad, size_t aad_len,
                               uint8_t *out_plain_and_type, size_t *out_len) {
    if (!tk || !tk->active || !cipher || cipher_len < 17u || !out_plain_and_type || !out_len) {
        return false;
    }
    if (tk->key_len == 0u || tk->key_len > TLS13_KEY_MAX_LEN) {
        return false;
    }

    size_t ct_len = cipher_len - 16u;
    const uint8_t *tag = cipher + ct_len;

    uint8_t nonce[12];
    build_tls13_nonce(tk, nonce);

    if (!aead_open_raw((uint8_t)tk->key_len, tk->key, tk->key_len,
                       nonce, aad, aad_len,
                       cipher, ct_len, tag,
                       out_plain_and_type)) {
        return false;
    }

    *out_len = ct_len;
    return true;
}

static bool send_all_tcp(const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 0xFFFFu) {
            chunk = 0xFFFFu;
        }
        int n = tcp_send(buf + sent, (uint16_t)chunk);
        if (n <= 0) {
            sprintf("[DBG] tcp_send failed n=%d sent=%zu/%zu\n", n, sent, len);
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

static size_t append_str(char *dst, size_t cap, size_t pos, const char *src) {
    if (!src || pos >= cap) return pos;
    while (*src && pos + 1u < cap) {
        dst[pos++] = *src++;
    }
    dst[pos] = '\0';
    return pos;
}

static size_t append_u32_dec(char *dst, size_t cap, size_t pos, uint32_t val) {
    char tmp[16];
    size_t n = 0;
    if (val == 0u) {
        tmp[n++] = '0';
    } else {
        while (val > 0u && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10u));
            val /= 10u;
        }
    }
    while (n > 0u && pos + 1u < cap) {
        dst[pos++] = tmp[--n];
    }
    dst[pos] = '\0';
    return pos;
}

static bool tls13_send_plaintext_record(uint8_t content_type, const uint8_t *payload, size_t len) {
    if (len > TLS13_MAX_FRAGMENT_LEN) {
        sprintf("[DBG] plaintext record too large len=%zu\n", len);
        return false;
    }
    uint8_t hdr[5];
    hdr[0] = content_type;
    put_u16_be(&hdr[1], TLS13_VER_1_2_WIRE);
    put_u16_be(&hdr[3], (uint16_t)len);

    if (!send_all_tcp(hdr, sizeof(hdr))) {
        return false;
    }
    if (len > 0 && !send_all_tcp(payload, len)) {
        return false;
    }
    return true;
}

static bool tls13_send_encrypted_record(tls13_traffic_key_t *tk,
                                        uint8_t inner_content_type,
                                        const uint8_t *payload, size_t len) {
    if (!tk || !tk->active || len > TLS13_MAX_FRAGMENT_LEN) {
        sprintf("[DBG] send_encrypted_record bad state active=%d len=%zu\n",
               tk ? (int)tk->active : -1, len);
        return false;
    }

    static uint8_t cipher_buf[TLS13_MAX_FRAGMENT_LEN + 64u];
    size_t cipher_len = 0;
    uint16_t outer_len = (uint16_t)(len + 1u + 16u);
    uint8_t aad[5];
    aad[0] = TLS13_CT_APPLICATION_DATA;
    put_u16_be(&aad[1], TLS13_VER_1_2_WIRE);
    put_u16_be(&aad[3], outer_len);

    if (!tls13_crypto_aead_encrypt(tk, inner_content_type,
                                   payload, len,
                                   aad, sizeof(aad),
                                   cipher_buf, &cipher_len)) {
        sprintf("[DBG] aead_encrypt failed\n");
        return false;
    }
    if (!tls13_send_plaintext_record(TLS13_CT_APPLICATION_DATA, cipher_buf, cipher_len)) {
        return false;
    }
    tk->seq++;
    return true;
}

static size_t build_client_hello(tls13_conn_t *conn, const char *sni, uint8_t *out, size_t cap) {
    uint8_t exts[512];
    size_t ep = 0;

    if (ep + 7u > sizeof(exts)) return 0;
    put_u16_be(&exts[ep], 0x002Bu); ep += 2;
    put_u16_be(&exts[ep], 3u);      ep += 2;
    exts[ep++] = 2u;
    put_u16_be(&exts[ep], TLS13_VER_1_3_EXT); ep += 2;

    if (ep + 8u > sizeof(exts)) return 0;
    put_u16_be(&exts[ep], 0x000Au); ep += 2;
    put_u16_be(&exts[ep], 4u);      ep += 2;
    put_u16_be(&exts[ep], 2u);      ep += 2;
    put_u16_be(&exts[ep], 0x001Du); ep += 2;

    if (ep + 10u > sizeof(exts)) return 0;
    put_u16_be(&exts[ep], 0x000Du); ep += 2;
    put_u16_be(&exts[ep], 6u);      ep += 2;
    put_u16_be(&exts[ep], 4u);      ep += 2;
    put_u16_be(&exts[ep], 0x0403u); ep += 2;
    put_u16_be(&exts[ep], 0x0807u); ep += 2;

    if (ep + 42u > sizeof(exts)) return 0;
    put_u16_be(&exts[ep], 0x0033u); ep += 2;
    put_u16_be(&exts[ep], 38u);     ep += 2;
    put_u16_be(&exts[ep], 36u);     ep += 2;
    put_u16_be(&exts[ep], 0x001Du); ep += 2;
    put_u16_be(&exts[ep], 32u);     ep += 2;
    for (size_t i = 0; i < 32u; i++) {
        exts[ep++] = conn->client_x25519_pub[i];
    }

    if (sni && sni[0] != '\0') {
        size_t name_len = 0;
        while (sni[name_len] != '\0') {
            name_len++;
        }
        if (name_len > 0 && name_len < 250u && (ep + 9u + name_len) <= sizeof(exts)) {
            uint16_t sni_entry_len = (uint16_t)(3u + name_len);
            uint16_t sni_list_len  = sni_entry_len;
            uint16_t sni_ext_len   = (uint16_t)(2u + sni_list_len);

            put_u16_be(&exts[ep], 0x0000u);        ep += 2;
            put_u16_be(&exts[ep], sni_ext_len);    ep += 2;
            put_u16_be(&exts[ep], sni_list_len);   ep += 2;
            exts[ep++] = 0u;
            put_u16_be(&exts[ep], (uint16_t)name_len); ep += 2;
            for (size_t i = 0; i < name_len; i++) {
                exts[ep++] = (uint8_t)sni[i];
            }
        }
    }

    size_t body_len = 2u + 32u + 1u + 2u + 6u + 1u + 1u + 2u + ep;
    size_t total_hs_len = 4u + body_len;
    if (total_hs_len > cap) {
        return 0;
    }

    size_t p = 0;
    out[p++] = TLS13_HS_CLIENT_HELLO;
    put_u24_be(&out[p], (uint32_t)body_len); p += 3;

    put_u16_be(&out[p], TLS13_VER_1_2_WIRE); p += 2;
    tls13_crypto_random(&out[p], 32u);      p += 32;
    out[p++] = 0u;

    put_u16_be(&out[p], 6u); p += 2;
    put_u16_be(&out[p], TLS13_CIPHER_AES_128_GCM_SHA256);        p += 2;
    put_u16_be(&out[p], TLS13_CIPHER_CHACHA20_POLY1305_SHA256); p += 2;
    put_u16_be(&out[p], TLS13_CIPHER_AES_256_GCM_SHA384);        p += 2;

    out[p++] = 1u;
    out[p++] = 0u;

    put_u16_be(&out[p], (uint16_t)ep); p += 2;
    for (size_t i = 0; i < ep; i++) {
        out[p++] = exts[i];
    }

    return p;
}

static bool tls13_recv_record_into(tls13_conn_t *conn, uint8_t *out_type,
                                   uint8_t *out_payload, size_t out_cap,
                                   size_t *out_len, uint32_t timeout_ms) {
    while (conn->rx_len < 5u) {
        int n = tcp_recv(conn->rx_buf + conn->rx_len,
                         (uint16_t)(sizeof(conn->rx_buf) - conn->rx_len),
                         timeout_ms);
        if (n <= 0) {
            sprintf("[DBG] tcp_recv hdr failed n=%d rx_len=%zu\n", n, conn->rx_len);
            return false;
        }
        conn->rx_len += (size_t)n;
    }

    uint8_t outer_type = conn->rx_buf[0];
    uint16_t rec_len = get_u16_be(&conn->rx_buf[3]);
    if (rec_len > TLS13_MAX_RECORD_WIRE || (5u + (size_t)rec_len) > sizeof(conn->rx_buf) || rec_len > out_cap) {
        sprintf("[DBG] bad record len=%u type=%u out_cap=%zu\n",
               (unsigned)rec_len, (unsigned)outer_type, out_cap);
        return false;
    }

    while (conn->rx_len < (5u + (size_t)rec_len)) {
        int n = tcp_recv(conn->rx_buf + conn->rx_len,
                         (uint16_t)(sizeof(conn->rx_buf) - conn->rx_len),
                         timeout_ms);
        if (n <= 0) {
            sprintf("[DBG] tcp_recv body failed n=%d rx_len=%zu/%u\n",
                   n, conn->rx_len, (unsigned)(5u + rec_len));
            return false;
        }
        conn->rx_len += (size_t)n;
    }

    memcpy(out_payload, &conn->rx_buf[5], rec_len);
    *out_type = outer_type;
    *out_len = rec_len;

    size_t frame_bytes = 5u + (size_t)rec_len;
    size_t rem = conn->rx_len - frame_bytes;
    for (size_t i = 0; i < rem; i++) {
        conn->rx_buf[i] = conn->rx_buf[frame_bytes + i];
    }
    conn->rx_len = rem;
    return true;
}

static bool tls13_derive_handshake_keys(tls13_conn_t *conn,
                                        const uint8_t *server_hello,
                                        size_t sh_len) {
    (void)server_hello;
    (void)sh_len;
    if (!conn || !conn->s_hs.active || !conn->c_hs.active) {
        sprintf("[DBG] handshake keys not active (c_hs=%d s_hs=%d)\n",
               conn ? (int)conn->c_hs.active : -1,
               conn ? (int)conn->s_hs.active : -1);
        return false;
    }
    return true;
}

static bool tls13_derive_app_keys(tls13_conn_t *conn) {
    if (!conn || !conn->s_app.active || !conn->c_app.active) {
        sprintf("[DBG] app keys not active (c_app=%d s_app=%d)\n",
               conn ? (int)conn->c_app.active : -1,
               conn ? (int)conn->s_app.active : -1);
        return false;
    }
    return true;
}

static bool tls13_run_handshake(tls13_conn_t *conn, const char *sni, uint32_t timeout_ms) {
    (void)sni;
    static uint8_t rec_buf[TLS13_MAX_RECORD_WIRE + 16u];
    static uint8_t plain_buf[TLS13_MAX_RECORD_WIRE + 16u];
    uint8_t outer_type = 0;
    size_t rec_len = 0;

    sprintf("[DBG] handshake: waiting for ServerHello\n");
    while (conn->state == TLS13_STATE_WAIT_SH) {
        if (!tls13_recv_record_into(conn, &outer_type, rec_buf, sizeof(rec_buf), &rec_len, timeout_ms)) {
            return false;
        }
        sprintf("[DBG] recv record type=%u len=%zu\n", (unsigned)outer_type, rec_len);
        if (outer_type == TLS13_CT_ALERT) {
            sprintf("[DBG] server sent plaintext alert len=%zu\n", rec_len);
            return false;
        }
        if (outer_type != TLS13_CT_HANDSHAKE || rec_len < 4u || rec_buf[0] != TLS13_HS_SERVER_HELLO) {
            sprintf("[DBG] expected ServerHello, got type=%u hs=%u\n",
                   (unsigned)outer_type, rec_len > 0 ? (unsigned)rec_buf[0] : 0u);
            return false;
        }
        uint32_t msg_len = get_u24_be(&rec_buf[1]);
        if ((size_t)msg_len + 4u > rec_len) {
            sprintf("[DBG] truncated ServerHello msg_len=%u rec_len=%zu\n", msg_len, rec_len);
            return false;
        }
        if (!tls13_derive_handshake_keys(conn, rec_buf, (size_t)msg_len + 4u)) {
            return false;
        }
        conn->state = TLS13_STATE_WAIT_EE;
    }

    sprintf("[DBG] handshake: reading encrypted server flight\n");
    bool got_server_finished = false;
    while (!got_server_finished) {
        if (!tls13_recv_record_into(conn, &outer_type, rec_buf, sizeof(rec_buf), &rec_len, timeout_ms)) {
            return false;
        }
        if (outer_type == 20u) {
            sprintf("[DBG] skipping CCS record\n");
            continue;
        }
        if (outer_type != TLS13_CT_APPLICATION_DATA || !conn->s_hs.active) {
            sprintf("[DBG] unexpected outer_type=%u s_hs.active=%d\n",
                   (unsigned)outer_type, (int)conn->s_hs.active);
            return false;
        }

        uint8_t aad[5];
        aad[0] = outer_type;
        put_u16_be(&aad[1], TLS13_VER_1_2_WIRE);
        put_u16_be(&aad[3], (uint16_t)rec_len);

        size_t dec_len = 0;
        if (!tls13_crypto_aead_decrypt(&conn->s_hs, rec_buf, rec_len,
                                       aad, sizeof(aad), plain_buf, &dec_len)) {
            sprintf("[DBG] s_hs decrypt failed rec_len=%zu\n", rec_len);
            return false;
        }
        conn->s_hs.seq++;

        size_t idx = dec_len;
        while (idx > 0u && plain_buf[idx - 1u] == 0u) {
            idx--;
        }
        if (idx == 0u) {
            sprintf("[DBG] empty decrypted inner payload\n");
            return false;
        }
        uint8_t inner_type = plain_buf[idx - 1u];
        size_t hs_stream_len = idx - 1u;

        if (inner_type == TLS13_CT_ALERT) {
            sprintf("[DBG] received encrypted alert\n");
            return false;
        }
        if (inner_type != 22u) {
            continue;
        }

        size_t hp = 0;
        while (hp + 4u <= hs_stream_len) {
            uint8_t hs_type = plain_buf[hp];
            uint32_t hs_body_len = get_u24_be(&plain_buf[hp + 1u]);
            sprintf("[DBG] inner hs msg type=%u len=%u\n", (unsigned)hs_type, hs_body_len);
            if (hp + 4u + (size_t)hs_body_len > hs_stream_len) {
                sprintf("[DBG] malformed inner handshake message\n");
                return false;
            }
            if (hs_type == 20u) {
                got_server_finished = true;
            }
            hp += 4u + (size_t)hs_body_len;
        }
    }

    if (!tls13_derive_app_keys(conn)) {
        return false;
    }

    uint8_t client_fin[4 + 32u];
    client_fin[0] = 20u;
    put_u24_be(&client_fin[1], 32u);
    memset(&client_fin[4], 0, 32u);

    if (!tls13_send_encrypted_record(&conn->c_hs, 22u, client_fin, sizeof(client_fin))) {
        return false;
    }

    conn->state = TLS13_STATE_CONNECTED;
    sprintf("[DBG] handshake complete -> CONNECTED\n");
    return true;
}

bool tls13_connect(tls13_conn_t *conn, const uint8_t dst_ip[4], const uint8_t dst_mac[6],
                   uint16_t dst_port, const char *sni, uint32_t timeout_ms) {
    if (!conn || !dst_ip || !dst_mac) {
        sprintf("[DBG] tls13_connect invalid args\n");
        return false;
    }

    sprintf("[DBG] tls13_connect start %u.%u.%u.%u:%u sni='%s' to=%ums\n",
           dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3],
           (unsigned)dst_port, sni ? sni : "", (unsigned)timeout_ms);

    for (size_t i = 0; i < sizeof(*conn); i++) {
        ((uint8_t *)conn)[i] = 0u;
    }
    conn->cipher_suite = TLS13_CIPHER_CHACHA20_POLY1305_SHA256;
    conn->hash_len = 32u;

    if (!tls13_crypto_x25519_keypair(conn->client_x25519_priv, conn->client_x25519_pub)) {
        sprintf("[DBG] x25519 keypair failed\n");
        conn->state = TLS13_STATE_ERROR;
        return false;
    }

    int tcp_rc = tcp_connect(dst_ip, dst_mac, dst_port, timeout_ms);
    sprintf("[DBG] tcp_connect rc=%d\n", tcp_rc);
    if (tcp_rc < 0) {
        conn->state = TLS13_STATE_ERROR;
        return false;
    }

    static uint8_t ch_buf[1024];
    size_t ch_len = build_client_hello(conn, sni, ch_buf, sizeof(ch_buf));
    sprintf("[DBG] build_client_hello len=%zu\n", ch_len);
    if (ch_len == 0 || !tls13_send_plaintext_record(TLS13_CT_HANDSHAKE, ch_buf, ch_len)) {
        conn->state = TLS13_STATE_ERROR;
        tcp_close();
        return false;
    }

    conn->state = TLS13_STATE_WAIT_SH;
    if (!tls13_run_handshake(conn, sni, timeout_ms)) {
        sprintf("[DBG] tls13_run_handshake failed\n");
        conn->state = TLS13_STATE_ERROR;
        tcp_close();
        return false;
    }

    return true;
}

int tls13_write(tls13_conn_t *conn, const void *data, size_t len) {
    if (!conn || conn->state != TLS13_STATE_CONNECTED || !conn->c_app.active || (!data && len > 0)) {
        return -1;
    }
    if (len > TLS13_MAX_FRAGMENT_LEN) {
        len = TLS13_MAX_FRAGMENT_LEN;
    }

    if (!tls13_send_encrypted_record(&conn->c_app, TLS13_CT_APPLICATION_DATA,
                                     (const uint8_t *)data, len)) {
        return -1;
    }
    return (int)len;
}

int tls13_read(tls13_conn_t *conn, void *buf, size_t cap, uint32_t timeout_ms) {
    if (!conn || conn->state != TLS13_STATE_CONNECTED || !conn->s_app.active || !buf || cap == 0) {
        return -1;
    }

    static uint8_t staged_plain[TLS13_MAX_RECORD_WIRE + 1u];
    static size_t staged_off = 0u;
    static size_t staged_len = 0u;

    if (staged_off < staged_len) {
        size_t avail = staged_len - staged_off;
        size_t copy_len = (avail < cap) ? avail : cap;
        memcpy(buf, staged_plain + staged_off, copy_len);
        staged_off += copy_len;
        if (staged_off == staged_len) {
            staged_off = 0u;
            staged_len = 0u;
        }
        return (int)copy_len;
    }

    while (conn->rx_len < 5u) {
        int n = tcp_recv(conn->rx_buf + conn->rx_len,
                         (uint16_t)(sizeof(conn->rx_buf) - conn->rx_len),
                         timeout_ms);
        if (n <= 0) {
            return n;
        }
        conn->rx_len += (size_t)n;
    }

    uint8_t outer_type = conn->rx_buf[0];
    uint16_t rec_len = get_u16_be(&conn->rx_buf[3]);
    if (rec_len > TLS13_MAX_RECORD_WIRE || (5u + (size_t)rec_len) > sizeof(conn->rx_buf)) {
        conn->state = TLS13_STATE_ERROR;
        return -1;
    }

    while (conn->rx_len < (5u + (size_t)rec_len)) {
        int n = tcp_recv(conn->rx_buf + conn->rx_len,
                         (uint16_t)(sizeof(conn->rx_buf) - conn->rx_len),
                         timeout_ms);
        if (n <= 0) {
            return n;
        }
        conn->rx_len += (size_t)n;
    }

    if (outer_type != TLS13_CT_APPLICATION_DATA) {
        return -1;
    }

    static uint8_t plain_and_type[TLS13_MAX_RECORD_WIRE + 1u];
    size_t plain_total = 0;
    if (!tls13_crypto_aead_decrypt(&conn->s_app,
                                   &conn->rx_buf[5], rec_len,
                                   conn->rx_buf, 5u,
                                   plain_and_type, &plain_total)) {
        conn->state = TLS13_STATE_ERROR;
        return -1;
    }

    size_t idx = plain_total;
    while (idx > 0 && plain_and_type[idx - 1u] == 0u) {
        idx--;
    }
    if (idx == 0) {
        conn->state = TLS13_STATE_ERROR;
        return -1;
    }
    uint8_t inner_type = plain_and_type[idx - 1u];
    size_t app_len = idx - 1u;

    size_t frame_bytes = 5u + (size_t)rec_len;
    size_t rem = conn->rx_len - frame_bytes;
    for (size_t i = 0; i < rem; i++) {
        conn->rx_buf[i] = conn->rx_buf[frame_bytes + i];
    }
    conn->rx_len = rem;

    if (inner_type == TLS13_CT_ALERT) {
        conn->state = TLS13_STATE_CLOSED;
        return 0;
    }
    if (inner_type != TLS13_CT_APPLICATION_DATA) {
        return -1;
    }

    conn->s_app.seq++;
    size_t copy_len = (app_len < cap) ? app_len : cap;
    memcpy(buf, plain_and_type, copy_len);

    if (app_len > copy_len) {
        size_t rest = app_len - copy_len;
        if (rest <= sizeof(staged_plain)) {
            memcpy(staged_plain, plain_and_type + copy_len, rest);
            staged_off = 0u;
            staged_len = rest;
        }
    }
    return (int)copy_len;
}

void tls13_close(tls13_conn_t *conn) {
    if (!conn) {
        return;
    }
    if (conn->state == TLS13_STATE_CONNECTED && conn->c_app.active) {
        uint8_t close_notify[2] = { 1u, 0u };
        (void)tls13_send_encrypted_record(&conn->c_app, TLS13_CT_ALERT,
                                          close_notify, sizeof(close_notify));
    }
    conn->state = TLS13_STATE_CLOSED;
    tcp_close();
}

int https_get_raw(tls13_conn_t *conn,
                  const uint8_t ip[4], const uint8_t mac[6],
                  uint16_t port, const char *host, const char *path,
                  char *resp_buf, size_t resp_cap, uint32_t timeout_ms) {
    if (!conn || !ip || !mac || !host || !path || !resp_buf || resp_cap == 0u) {
        return -1;
    }
    if (port == 0u) {
        port = 443u;
    }

    static char req[1024];
    size_t p = 0;
    p = append_str(req, sizeof(req), p, "GET ");
    p = append_str(req, sizeof(req), p, path);
    p = append_str(req, sizeof(req), p, " HTTP/1.1\r\nHost: ");
    p = append_str(req, sizeof(req), p, host);
    p = append_str(req, sizeof(req), p, "\r\nConnection: close\r\nUser-Agent: dogeio\r\n\r\n");

    if (!tls13_connect(conn, ip, mac, port, host, timeout_ms)) {
        return -1;
    }

    if (tls13_write(conn, req, p) < 0) {
        tls13_close(conn);
        return -1;
    }

    size_t total = 0;
    while (total + 1u < resp_cap) {
        int n = tls13_read(conn, resp_buf + total, (resp_cap - 1u) - total, timeout_ms);
        if (n < 0) {
            tls13_close(conn);
            return -1;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    resp_buf[total] = '\0';
    tls13_close(conn);
    return (int)total;
}

int https_post_raw(tls13_conn_t *conn,
                   const uint8_t ip[4], const uint8_t mac[6],
                   uint16_t port, const char *host, const char *path,
                   const char *content_type, const void *body, size_t body_len,
                   char *resp_buf, size_t resp_cap, uint32_t timeout_ms) {
    if (!conn || !ip || !mac || !host || !path || !resp_buf || resp_cap == 0u || (!body && body_len > 0u)) {
        return -1;
    }
    if (port == 0u) {
        port = 443u;
    }
    if (!content_type || content_type[0] == '\0') {
        content_type = "application/octet-stream";
    }

    static char hdr[1024];
    size_t p = 0;
    p = append_str(hdr, sizeof(hdr), p, "POST ");
    p = append_str(hdr, sizeof(hdr), p, path);
    p = append_str(hdr, sizeof(hdr), p, " HTTP/1.1\r\nHost: ");
    p = append_str(hdr, sizeof(hdr), p, host);
    p = append_str(hdr, sizeof(hdr), p, "\r\nContent-Type: ");
    p = append_str(hdr, sizeof(hdr), p, content_type);
    p = append_str(hdr, sizeof(hdr), p, "\r\nContent-Length: ");
    p = append_u32_dec(hdr, sizeof(hdr), p, (uint32_t)body_len);
    p = append_str(hdr, sizeof(hdr), p, "\r\nConnection: close\r\nUser-Agent: dogeio\r\n\r\n");

    if (!tls13_connect(conn, ip, mac, port, host, timeout_ms)) {
        return -1;
    }

    if (tls13_write(conn, hdr, p) < 0) {
        tls13_close(conn);
        return -1;
    }
    if (body_len > 0u && tls13_write(conn, body, body_len) < 0) {
        tls13_close(conn);
        return -1;
    }

    size_t total = 0;
    while (total + 1u < resp_cap) {
        int n = tls13_read(conn, resp_buf + total, (resp_cap - 1u) - total, timeout_ms);
        if (n < 0) {
            tls13_close(conn);
            return -1;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    resp_buf[total] = '\0';
    tls13_close(conn);
    return (int)total;
}

bool net_test_tcp_https(const uint8_t gw_mac[6]) {
    const uint8_t https_ip[4] = { 1, 1, 1, 1 };
    if (!gw_mac) {
        return false;
    }

    static tls13_conn_t conn;
    static char resp[2048];

    sprintf("net_test_tcp_https: connecting to 1.1.1.1:443\n");
    int n = https_get_raw(&conn, https_ip, gw_mac, 443u,
                          "one.one.one.one", "/cdn-cgi/trace",
                          resp, sizeof(resp), 8000u);
    if (n <= 0) {
        sprintf("net_test_tcp_https: request failed\n");
        return false;
    }

    sprintf("net_test_tcp_https: received %d bytes\n", n);
    return true;
}