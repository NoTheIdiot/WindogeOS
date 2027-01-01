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
    ctx->buffer[56]=(uint8_t)(bits>>56);
    ctx->buffer[57]=(uint8_t)(bits>>48);
    ctx->buffer[58]=(uint8_t)(bits>>40);
    ctx->buffer[59]=(uint8_t)(bits>>32);
    ctx->buffer[60]=(uint8_t)(bits>>24);
    ctx->buffer[61]=(uint8_t)(bits>>16);
    ctx->buffer[62]=(uint8_t)(bits>>8);
    ctx->buffer[63]=(uint8_t)bits;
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

typedef uint64_t fe25519[4];
static const uint64_t FE_MASK63 = (1ULL<<63)-1;

static void fe_set(fe25519 r, uint64_t v) {
    r[0]=v; r[1]=r[2]=r[3]=0;
}

static void fe_copy(fe25519 r, const fe25519 a) {
    r[0]=a[0]; r[1]=a[1]; r[2]=a[2]; r[3]=a[3];
}

static void fe_from_bytes(fe25519 r, const uint8_t a[32]) {
    r[0]=r[1]=r[2]=r[3]=0;
    for (int i=0;i<32;i++) {
        int limb=i/8;
        r[limb]|=(uint64_t)a[i]<<((i%8)*8);
    }
    r[3]&=FE_MASK63;
}

static void fe_to_bytes(uint8_t r[32], const fe25519 a) {
    fe25519 t;
    fe_copy(t,a);
    for (int i=0;i<4;i++) {
        if (i<3) t[i+1]+=t[i]>>63;
        t[i]&=FE_MASK63;
    }
    for (int i=0;i<32;i++) r[i]=(uint8_t)(t[i/8]>>((i%8)*8));
}

static void fe_add(fe25519 r, const fe25519 a, const fe25519 b) {
    uint64_t c0=(uint64_t)a[0]+b[0];
    r[0]=c0&FE_MASK63;
    uint64_t c1=(uint64_t)a[1]+b[1]+(c0>>63);
    r[1]=c1&FE_MASK63;
    uint64_t c2=(uint64_t)a[2]+b[2]+(c1>>63);
    r[2]=c2&FE_MASK63;
    uint64_t c3=(uint64_t)a[3]+b[3]+(c2>>63);
    r[3]=c3&FE_MASK63;
    uint64_t extra=c3>>63;
    r[0]+=extra*38;
    r[1]+=r[0]>>63;
    r[0]&=FE_MASK63;
    r[2]+=r[1]>>63;
    r[1]&=FE_MASK63;
    r[3]+=r[2]>>63;
    r[2]&=FE_MASK63;
}

static void fe_sub(fe25519 r, const fe25519 a, const fe25519 b) {
    uint64_t borrow=0;
    for (int i=0;i<4;i++) {
        uint64_t av=a[i];
        uint64_t sub=b[i]+borrow;
        if (av>=sub) { r[i]=av-sub; borrow=0; }
        else { r[i]=(uint64_t)((__uint128_t)(1ULL<<63)+av-sub); borrow=1; }
    }
    if (borrow) {
        fe25519 p={0};
        p[0]=19;
        p[3]=(1ULL<<63)-1;
        fe_add(r,p,r);
    }
}

static void mul512(const fe25519 a, const fe25519 b, uint64_t p[8]) {
    uint64_t t[8]={0};
    for (int i=0;i<4;i++) {
        for (int j=0;j<4;j++) {
            __uint128_t prod=(__uint128_t)a[i]*b[j];
            int k=i+j;
            __uint128_t cur=(__uint128_t)t[k]+(uint64_t)prod;
            t[k]=(uint64_t)cur;
            cur=(__uint128_t)t[k+1]+(uint64_t)(prod>>64)+((uint64_t)(cur>>64));
            t[k+1]=(uint64_t)cur;
        }
    }
    memcpy(p,t,sizeof(t));
}

static void fe_mul(fe25519 r, const fe25519 a, const fe25519 b) {
    uint64_t p[8];
    mul512(a,b,p);
    fe25519 lo={p[0],p[1],p[2],p[3]&FE_MASK63};
    uint64_t hi4[5]={0};
    hi4[0]=(p[3]>>63)|((p[4]&1)<<63);
    hi4[1]=(p[4]>>63)|((p[5]&1)<<63);
    hi4[2]=(p[5]>>63)|((p[6]&1)<<63);
    hi4[3]=(p[6]>>63)|((p[7]&1)<<63);
    hi4[4]=(p[7]>>63);
    for (int i=0;i<5;i++) hi4[i]*=38;
    fe25519 hi={hi4[0],hi4[1],hi4[2],hi4[3]};
    fe_add(r,lo,hi);
}

static void fe_inv(fe25519 r, const fe25519 a) {
    fe25519 t0,t1,t2,t3;
    fe_copy(t0,a);
    fe_mul(t1,t0,t0); fe_mul(t1,t1,t1); fe_mul(t2,t1,t1);
    fe_mul(t2,t2,t0); fe_mul(t1,t2,t1);
    fe_mul(t1,t1,t1); fe_mul(t1,t1,t1); fe_mul(t1,t1,t1); fe_mul(t1,t1,t1); fe_mul(t1,t1,t1);
    fe_mul(t1,t1,t2);
    fe_mul(t3,t1,t1);
    for (int i=0;i<4;i++) fe_mul(t3,t3,t3);
    fe_mul(t3,t3,t1);
    fe_copy(r,t3);
    for (int i=0;i<10;i++) fe_mul(r,r,r);
    fe_mul(r,r,t1);
}

static void fe_cswap(fe25519 x, fe25519 z, uint32_t swap) {
    uint64_t mask=0-(uint64_t)swap;
    for (int i=0;i<4;i++) {
        uint64_t t=mask&(x[i]^z[i]);
        x[i]^=t; z[i]^=t;
    }
}

int x25519(uint8_t out[32], const uint8_t secret[32], const uint8_t basepoint[32]) {
    uint8_t scalar[32];
    memcpy(scalar,secret,32);
    scalar[0]&=248; scalar[31]&=127; scalar[31]|=64;
    fe25519 x1,z1,x2,z2,x3,z3,a,b,c,d,e,aa,bb,da,cb;
    fe_from_bytes(x1,basepoint); fe_set(z1,1);
    fe_set(x2,1); fe_set(z2,0); fe_set(x3,1); fe_set(z3,0);
    for (int i=254;i>=0;i--) {
        uint32_t bit=(scalar[i>>3]>>(i&7))&1;
        fe_cswap(x2,x3,bit);
        fe_cswap(z2,z3,bit);
        fe_add(a,x2,z2); fe_sub(b,x2,z2);
        fe_add(c,x1,z1); fe_sub(d,x1,z1);
        fe_mul(da,d,a); fe_mul(cb,c,b);
        fe_add(e,da,cb); fe_sub(d,da,cb);
        fe_mul(x3,e,e); fe_mul(z3,d,d); fe_mul(z3,z3,x1);
        fe_mul(aa,a,a); fe_mul(bb,b,b);
        fe_mul(x2,aa,bb);
        fe_sub(e,aa,bb);
        fe25519 a24;
        fe_set(a24,121665);
        fe_mul(d,a24,e); fe_add(z2,e,d);
        fe_mul(z2,z2,x2);
        fe_cswap(x2,x3,bit);
        fe_cswap(z2,z3,bit);
    }
    fe_inv(z2,z2);
    fe_mul(x2,x2,z2);
    fe_to_bytes(out,x2);
    return 0;
}

static uint32_t load_le32(const uint8_t *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}

static void store_le32(uint8_t *p,uint32_t v) {
    p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);
}

#define CHACHA_ROTL(x,n) (((x)<<((n)))|((x)>> (32-(n))))

static void chacha_quarter(uint32_t *a,uint32_t *b,uint32_t *c,uint32_t *d) {
    *a+=*b; *d^=*a; *d=CHACHA_ROTL(*d,16);
    *c+=*d; *b^=*c; *b=CHACHA_ROTL(*b,12);
    *a+=*b; *d^=*a; *d=CHACHA_ROTL(*d,8);
    *c+=*d; *b^=*c; *b=CHACHA_ROTL(*b,7);
}

static void chacha20_block(const uint8_t key[32],const uint8_t nonce[12],uint32_t counter,uint8_t out[64]) {
    uint32_t x[16],o[16];
    x[0]=0x61707865u;x[1]=0x3320646eu;x[2]=0x79622d32u;x[3]=0x6b206574u;
    for(int i=0;i<8;i++) x[4+i]=load_le32(key+i*4);
    x[12]=counter;x[13]=load_le32(nonce);x[14]=load_le32(nonce+4);x[15]=load_le32(nonce+8);
    memcpy(o,x,sizeof(o));
    for(int i=0;i<10;i++) {
        chacha_quarter(&x[0],&x[4],&x[8],&x[12]);
        chacha_quarter(&x[1],&x[5],&x[9],&x[13]);
        chacha_quarter(&x[2],&x[6],&x[10],&x[14]);
        chacha_quarter(&x[3],&x[7],&x[11],&x[15]);
        chacha_quarter(&x[0],&x[5],&x[10],&x[15]);
        chacha_quarter(&x[1],&x[6],&x[11],&x[12]);
        chacha_quarter(&x[2],&x[7],&x[8],&x[13]);
        chacha_quarter(&x[3],&x[4],&x[9],&x[14]);
    }
    for(int i=0;i<16;i++) store_le32(out+i*4,x[i]+o[i]);
}

static void poly1305_mac(const uint8_t *data,size_t len,const uint8_t key[32],uint8_t tag[16]) {
    uint64_t r0=(uint64_t)load_le32(key)&0x0ffffffcu;
    uint64_t r1=(uint64_t)(load_le32(key+4)>>2)&0x0ffffffcu;
    uint64_t r2=(uint64_t)(load_le32(key+8)>>4)&0x0ffffffcu;
    uint64_t r3=(uint64_t)(load_le32(key+12)>>6)&0x0ffffffcu;
    uint64_t r4=(uint64_t)(load_le32(key+16)>>8)&0x0ffffffcu;
    uint64_t s0=load_le32(key+16),s1=load_le32(key+20),s2=load_le32(key+24),s3=load_le32(key+28);
    uint64_t a0=0,a1=0,a2=0,a3=0,a4=0;
    while(len>=16) {
        uint64_t n0=load_le32(data)&0xffffffffu;
        uint64_t n1=load_le32(data+4)&0xffffffffu;
        uint64_t n2=load_le32(data+8)&0xffffffffu;
        uint64_t n3=load_le32(data+12)&0xffffffffu;
        uint64_t n4=1;
        a0+=n0;a1+=n1;a2+=n2;a3+=n3;a4+=n4;
        uint64_t d0=a0*r0+a1*r4+a2*r3+a3*r2+a4*r1;
        uint64_t d1=a0*r1+a1*r0+a2*r4+a3*r3+a4*r2;
        uint64_t d2=a0*r2+a1*r1+a2*r0+a3*r4+a4*r3;
        uint64_t d3=a0*r3+a1*r2+a2*r1+a3*r0+a4*r4;
        uint64_t d4=a0*r4+a1*r3+a2*r2+a3*r1+a4*r0;
        uint64_t carry=d0>>32;a0=d0&0xffffffffu;
        d1+=carry;carry=d1>>32;a1=d1&0xffffffffu;
        d2+=carry;carry=d2>>32;a2=d2&0xffffffffu;
        d3+=carry;carry=d3>>32;a3=d3&0xffffffffu;
        d4+=carry;a4=d4&0xffffffffu;
        if(a4>=4) { a4-=4; }
        data+=16;len-=16;
    }
    if(len) {
        uint8_t block[16]={0}; memcpy(block,data,len); block[len]=1;
        uint64_t n0=load_le32(block)&0xffffffffu;
        uint64_t n1=load_le32(block+4)&0xffffffffu;
        uint64_t n2=load_le32(block+8)&0xffffffffu;
        uint64_t n3=load_le32(block+12)&0xffffffffu;
        a0+=n0;a1+=n1;a2+=n2;a3+=n3;
    }
    uint64_t h0=a0,h1=a1,h2=a2,h3=a3;
    h0+=s0;h1+=s1;h2+=s2;h3+=s3;
    store_le32(tag,h0);
    store_le32(tag+4,h1);
    store_le32(tag+8,h2);
    store_le32(tag+12,h3);
}

static void chacha20_xor(const uint8_t key[32],const uint8_t nonce[12],uint32_t counter,
                         const uint8_t *in,size_t len,uint8_t *out) {
    uint8_t block[64];
    while(len) {
        chacha20_block(key,nonce,counter++,block);
        size_t take=len>64?64:len;
        for(size_t i=0;i<take;i++) out[i]=in[i]^block[i];
        in+=take;out+=take;len-=take;
    }
}

int chacha20_poly1305_encrypt(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *plain, size_t plain_len,
                              uint8_t *cipher, uint8_t tag[16]) {
    uint8_t poly_key[32]; chacha20_block(key,nonce,0,poly_key);
    chacha20_xor(key,nonce,1,plain,plain_len,cipher);
    size_t cipher_len=plain_len;
    size_t mac_len=aad_len+((16-aad_len%16)%16)+cipher_len+((16-cipher_len%16)%16)+16;
    uint8_t *mac=(uint8_t *)__builtin_alloca(mac_len);
    size_t pos=0;
    memcpy(mac+pos,aad,aad_len);pos+=aad_len;
    while(pos%16) mac[pos++]=0;
    memcpy(mac+pos,cipher,cipher_len);pos+=cipher_len;
    while(pos%16) mac[pos++]=0;
    mac[pos++]=(uint8_t)aad_len;mac[pos++]=(uint8_t)(aad_len>>8);
    mac[pos++]=(uint8_t)(aad_len>>16);mac[pos++]=(uint8_t)(aad_len>>24);
    mac[pos++]=(uint8_t)0;mac[pos++]=(uint8_t)0;mac[pos++]=(uint8_t)0;mac[pos++]=(uint8_t)0;
    mac[pos++]=(uint8_t)cipher_len;mac[pos++]=(uint8_t)(cipher_len>>8);
    mac[pos++]=(uint8_t)(cipher_len>>16);mac[pos++]=(uint8_t)(cipher_len>>24);
    mac[pos++]=(uint8_t)0;mac[pos++]=(uint8_t)0;mac[pos++]=(uint8_t)0;mac[pos++]=(uint8_t)0;
    poly1305_mac(mac,pos,poly_key,tag);
    return 0;
}

int chacha20_poly1305_decrypt(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *cipher, size_t cipher_len,
                              const uint8_t tag[16],
                              uint8_t *plain) {
    uint8_t poly_key[32],check[16];
    chacha20_block(key,nonce,0,poly_key);
    size_t mac_len=aad_len+16+cipher_len+16;
    uint8_t *mac=(uint8_t *)__builtin_alloca(mac_len);
    size_t pos=0;
    memcpy(mac+pos,aad,aad_len);pos+=aad_len;
    while(pos%16) mac[pos++]=0;
    memcpy(mac+pos,cipher,cipher_len);pos+=cipher_len;
    while(pos%16) mac[pos++]=0;
    for(int i=0;i<8;i++) mac[pos++]=(uint8_t)((uint64_t)aad_len>>(i*8));
    for(int i=0;i<8;i++) mac[pos++]=(uint8_t)((uint64_t)cipher_len>>(i*8));
    poly1305_mac(mac,pos,poly_key,check);
    for(int i=0;i<16;i++) if(check[i]!=tag[i]) return -1;
    chacha20_xor(key,nonce,1,cipher,cipher_len,plain);
    return 0;
}
