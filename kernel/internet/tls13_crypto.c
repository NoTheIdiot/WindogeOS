#include "tls13_crypto.h"
#include <string.h>

#define ROTR32(x, n) (((x) >> (n)) | ((x) << (32u - (n))))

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
    p[0]=(uint8_t)(v>>24); p[1]=(uint8_t)(v>>16); p[2]=(uint8_t)(v>>8); p[3]=(uint8_t)v;
}

static void sha256_transform(sha256_ctx_t *ctx, const uint8_t block[64]) {
    uint32_t w[64], a,b,c,d,e,f,g,h;
    for (int i=0;i<16;i++) w[i]=load_be32(block+i*4);
    for (int i=16;i<64;i++) {
        uint32_t s0=ROTR32(w[i-15],7)^ROTR32(w[i-15],18)^(w[i-15]>>3);
        uint32_t s1=ROTR32(w[i-2],17)^ROTR32(w[i-2],19)^(w[i-2]>>10);
        w[i]=w[i-16]+s0+w[i-7]+s1;
    }
    a=ctx->state[0]; b=ctx->state[1]; c=ctx->state[2]; d=ctx->state[3];
    e=ctx->state[4]; f=ctx->state[5]; g=ctx->state[6]; h=ctx->state[7];
    for (int i=0;i<64;i++) {
        uint32_t s1=ROTR32(e,6)^ROTR32(e,11)^ROTR32(e,25);
        uint32_t ch=(e&f)^((~e)&g);
        uint32_t t1=h+s1+ch+sha256_k[i]+w[i];
        uint32_t s0=ROTR32(a,2)^ROTR32(a,13)^ROTR32(a,22);
        uint32_t maj=(a&b)^(a&c)^(b&c);
        uint32_t t2=s0+maj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    ctx->state[0]+=a; ctx->state[1]+=b; ctx->state[2]+=c; ctx->state[3]+=d;
    ctx->state[4]+=e; ctx->state[5]+=f; ctx->state[6]+=g; ctx->state[7]+=h;
}

void sha256_init(sha256_ctx_t *ctx) {
    static const uint32_t init[8]={0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    memcpy(ctx->state,init,sizeof(init));
    ctx->bit_length=0; ctx->buffer_len=0;
}

void sha256_update(sha256_ctx_t *ctx, const void *data, size_t len) {
    const uint8_t *p=(const uint8_t *)data;
    ctx->bit_length += (uint64_t)len*8;
    while (len) {
        size_t take=64-ctx->buffer_len;
        if (take>len) take=len;
        memcpy(ctx->buffer+ctx->buffer_len,p,take);
        ctx->buffer_len+=take; p+=take; len-=take;
        if (ctx->buffer_len==64) {
            sha256_transform(ctx,ctx->buffer);
            ctx->buffer_len=0;
        }
    }
}

void sha256_final(sha256_ctx_t *ctx, uint8_t out[32]) {
    uint64_t bits=ctx->bit_length;
    ctx->buffer[ctx->buffer_len++]=0x80;
    if (ctx->buffer_len>56) {
        while (ctx->buffer_len<64) ctx->buffer[ctx->buffer_len++]=0;
        sha256_transform(ctx,ctx->buffer);
        ctx->buffer_len=0;
    }
    while (ctx->buffer_len<56) ctx->buffer[ctx->buffer_len++]=0;
    for (int i=7;i>=0;i--) ctx->buffer[63-(7-i)]=(uint8_t)(bits>>(i*8));
    sha256_transform(ctx,ctx->buffer);
    for (int i=0;i<8;i++) store_be32(out+i*4,ctx->state[i]);
}

void hmac_sha256(const uint8_t *key, size_t key_len,
                 const void *data, size_t data_len,
                 uint8_t out[32]) {
    uint8_t key_pad[64], inner[64], digest[32];
    memset(key_pad,0,sizeof(key_pad));
    if (key_len>64) {
        sha256_ctx_t ctx; sha256_init(&ctx); sha256_update(&ctx,key,key_len); sha256_final(&ctx,key_pad);
        key_len=32;
    } else if (key_len) memcpy(key_pad,key,key_len);
    for (int i=0;i<64;i++) inner[i]=key_pad[i]^0x36u;
    sha256_ctx_t ctx; sha256_init(&ctx); sha256_update(&ctx,inner,64); sha256_update(&ctx,data,data_len); sha256_final(&ctx,digest);
    for (int i=0;i<64;i++) key_pad[i]^=0x5cu;
    sha256_init(&ctx); sha256_update(&ctx,key_pad,64); sha256_update(&ctx,digest,32); sha256_final(&ctx,out);
}

void hkdf_extract_sha256(const uint8_t salt[32], const uint8_t ikm[32], uint8_t out[32]) {
    hmac_sha256(salt,32,ikm,32,out);
}

void hkdf_expand_label_sha256(const uint8_t secret[32],
                              const char *label,
                              const uint8_t *context, size_t context_len,
                              uint8_t *out, size_t out_len) {
    uint8_t hkdf[1024];
    size_t label_len=strlen(label);
    uint8_t info[512];
    size_t pos=0;
    info[pos++]=(uint8_t)(out_len>>8); info[pos++]=(uint8_t)out_len;
    info[pos++]=(uint8_t)(6+label_len);
    memcpy(info+pos,"tls13 ",6); pos+=6;
    memcpy(info+pos,label,label_len); pos+=label_len;
    info[pos++]=(uint8_t)context_len;
    if (context_len) memcpy(info+pos,context,context_len);
    pos+=context_len;
    size_t info_len=pos;
    size_t blocks=(out_len+31)/32;
    uint8_t prev[32]={0};
    size_t produced=0;
    for (size_t i=1;i<=blocks;i++) {
        sha256_ctx_t ctx;
        uint8_t input[512];
        size_t input_len=0;
        if (i>1) { memcpy(input,prev,32); input_len=32; }
        memcpy(input+input_len,info,info_len); input_len+=info_len;
        input[input_len++]=(uint8_t)i;
        hmac_sha256(secret,32,input,input_len,hkdf+produced);
        memcpy(prev,hkdf+produced,32);
        size_t take=32;
        if (take>out_len-produced) take=out_len-produced;
        memcpy(out+produced,hkdf+produced,take);
        produced+=take;
    }
}
