/* fd_crypt.c - see fd_crypt.h. MD5 (RFC 1321), SHA-1/2 (FIPS 180-4), AES (FIPS 197),
 * RC4. tests/test_work.c holds them against the published examples.
 * ponytail: plain and not constant-time; it opens files, it guards nothing. */
#include "fd_crypt.h"

#include <math.h>
#include <string.h>

#include "fd_sha256.h"

static uint32_t rol(uint32_t v, unsigned k) { return v << k | v >> (32 - k); }
static uint64_t ror(uint64_t v, unsigned k) { return v >> k | v << (64 - k); }

typedef struct { uint32_t h[5]; uint64_t w[8]; uint8_t b[128]; size_t have; uint64_t all; } Ctx;

static void md5_block(Ctx *c) {
    static const uint8_t S[] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
    uint32_t a = c->h[0], b = c->h[1], d = c->h[3], e = c->h[2];
    for (unsigned i = 0; i < 64; i++) {
        const unsigned g = i < 16 ? i : i < 32 ? 5 * i + 1 : i < 48 ? 3 * i + 5 : 7 * i;
        const uint8_t *const p = c->b + 4 * (g & 15);
        const uint32_t x = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        const uint32_t f = i < 16 ? (b & e) | (~b & d) : i < 32 ? (d & b) | (~d & e) : i < 48 ? b ^ e ^ d : e ^ (b | ~d);
        const uint32_t t = a + f + x + (uint32_t)(fabs(sin(i + 1.0)) * 4294967296.0);
        a = d;
        d = e;
        e = b;
        b += rol(t, S[i / 16 * 4 + i % 4]);
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += e; c->h[3] += d;
}

static void sha1_block(Ctx *c) {
    uint32_t w[80], v[5];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)c->b[4 * i] << 24 | (uint32_t)c->b[4 * i + 1] << 16 | (uint32_t)c->b[4 * i + 2] << 8 | c->b[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    memcpy(v, c->h, sizeof(v));
    for (int i = 0; i < 80; i++) {
        const uint32_t f = i < 20 ? ((v[1] & v[2]) | (~v[1] & v[3])) + 0x5A827999 : i < 40 ? (v[1] ^ v[2] ^ v[3]) + 0x6ED9EBA1
                           : i < 60 ? ((v[1] & v[2]) | (v[1] & v[3]) | (v[2] & v[3])) + 0x8F1BBCDC : (v[1] ^ v[2] ^ v[3]) + 0xCA62C1D6;
        const uint32_t t = rol(v[0], 5) + f + v[4] + w[i];
        v[4] = v[3];
        v[3] = v[2];
        v[2] = rol(v[1], 30);
        v[1] = v[0];
        v[0] = t;
    }
    for (int i = 0; i < 5; i++) c->h[i] += v[i];
}

static void sha512_block(Ctx *c) {
    static const uint64_t K[80] = {
        0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc, 0x3956c25bf348b538, 0x59f111f1b605d019,
        0x923f82a4af194f9b, 0xab1c5ed5da6d8118, 0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2,
        0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694, 0xe49b69c19ef14ad2, 0xefbe4786384f25e3,
        0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65, 0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5,
        0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4, 0xc6e00bf33da88fc2, 0xd5a79147930aa725,
        0x06ca6351e003826f, 0x142929670a0e6e70, 0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df,
        0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b, 0xa2bfe8a14cf10364, 0xa81a664bbc423001,
        0xc24b8b70d0f89791, 0xc76c51a30654be30, 0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8,
        0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8, 0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb,
        0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3, 0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
        0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b, 0xca273eceea26619c, 0xd186b8c721c0c207,
        0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178, 0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b,
        0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c, 0x4cc5d4becb3e42b6, 0x597f299cfc657e2a,
        0x5fcb6fab3ad6faec, 0x6c44198c4a475817 };
    uint64_t w[80], v[8];
    for (int i = 0; i < 16; i++) {
        w[i] = 0;
        for (int k = 0; k < 8; k++) w[i] = w[i] << 8 | c->b[8 * i + k];
    }
    for (int i = 16; i < 80; i++)
        w[i] = w[i - 16] + (ror(w[i - 15], 1) ^ ror(w[i - 15], 8) ^ w[i - 15] >> 7) + w[i - 7] +
               (ror(w[i - 2], 19) ^ ror(w[i - 2], 61) ^ w[i - 2] >> 6);
    memcpy(v, c->w, sizeof(v));
    for (int i = 0; i < 80; i++) {
        const uint64_t t = v[7] + (ror(v[4], 14) ^ ror(v[4], 18) ^ ror(v[4], 41)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        const uint64_t u = (ror(v[0], 28) ^ ror(v[0], 34) ^ ror(v[0], 39)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof(v[0]));
        v[4] += t;
        v[0] = t + u;
    }
    for (int i = 0; i < 8; i++) c->w[i] += v[i];
}

static void feed(Ctx *c, FdHash how, const uint8_t *p, size_t n) {
    const size_t block = how > FD_SHA256 ? 128 : 64;
    for (c->all += n; n--;) {
        c->b[c->have++] = *p++;
        if (c->have < block) continue;
        if (how == FD_MD5) md5_block(c); else if (how == FD_SHA1) sha1_block(c); else sha512_block(c);
        c->have = 0;
    }
}

void fd_hash(FdHash how, const void *a, size_t na, const void *b, size_t nb, const void *c, size_t nc, uint8_t *out) {
    if (how == FD_SHA256) {
        FdSha256 s;
        fd_sha256_init(&s);
        if (na) fd_sha256_update(&s, a, na);
        if (nb) fd_sha256_update(&s, b, nb);
        if (nc) fd_sha256_update(&s, c, nc);
        fd_sha256_final(&s, out);
        return;
    }
    Ctx x = { .h = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 },
              .w = { 0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1, 0x510e527fade682d1,
                     0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179 } };
    if (how == FD_SHA384)
        memcpy(x.w, (const uint64_t[]){ 0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17, 0x152fecd8f70e5939,
               0x67332667ffc00b31, 0x8eb44a8768581511, 0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4 }, sizeof(x.w));
    feed(&x, how, (const uint8_t *)a, na);
    feed(&x, how, (const uint8_t *)b, nb);
    feed(&x, how, (const uint8_t *)c, nc);
    const uint64_t bits = x.all * 8;
    const size_t room = how > FD_SHA256 ? 112 : 56;
    feed(&x, how, (const uint8_t[]){ 0x80 }, 1);
    while (x.have != room) feed(&x, how, (const uint8_t[]){ 0 }, 1);
    uint8_t end[16] = { 0 };
    const size_t n = how > FD_SHA256 ? 16 : 8;
    for (size_t i = 0; i < 8; i++) end[how == FD_MD5 ? i : n - 1 - i] = (uint8_t)(bits >> 8 * i);
    feed(&x, how, end, n);
    for (size_t i = 0; i < (size_t)how; i++)
        out[i] = how > FD_SHA256 ? (uint8_t)(x.w[i / 8] >> (56 - 8 * (i % 8)))
                 : (uint8_t)(x.h[i / 4] >> (how == FD_MD5 ? 8 * (i % 4) : 24 - 8 * (i % 4)));
}

void fd_rc4(const uint8_t *key, size_t nkey, uint8_t *data, size_t n) {
    uint8_t s[256], i = 0, j = 0;
    if (!nkey) return;
    for (int k = 0; k < 256; k++) s[k] = (uint8_t)k;
    for (int k = 0; k < 256; k++) {
        const uint8_t t = s[k];
        j = (uint8_t)(j + t + key[(size_t)k % nkey]);
        s[k] = s[j];
        s[j] = t;
    }
    for (j = 0; n--; data++) {
        const uint8_t t = s[++i];
        j = (uint8_t)(j + t);
        s[i] = s[j];
        s[j] = t;
        *data ^= s[(uint8_t)(s[i] + t)];
    }
}

static uint8_t mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (; b; b >>= 1, a = (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1B : 0))) if (b & 1) r ^= a;
    return r;
}

typedef struct { uint8_t s[256], back[256], m9[256], m11[256], m13[256], m14[256], key[240]; int rounds; } Aes;

static void aes_key(Aes *a, const uint8_t *key, size_t nk) {
    uint8_t p = 1, q = 1, rc = 1;
    do { /* the S-box: p runs through all numbers but 0, q is 1/p */
        p = (uint8_t)(p ^ p << 1 ^ (p & 0x80 ? 0x1B : 0));
        q ^= (uint8_t)(q << 1);
        q ^= (uint8_t)(q << 2);
        q ^= (uint8_t)(q << 4);
        if (q & 0x80) q ^= 0x09;
        a->s[p] = (uint8_t)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4) ^ 0x63);
    } while (p != 1);
    a->s[0] = 0x63;
    for (int i = 0; i < 256; i++) {
        const uint8_t b = (uint8_t)i;
        a->back[a->s[i]] = b;
        a->m9[i] = mul(b, 9); a->m11[i] = mul(b, 11); a->m13[i] = mul(b, 13); a->m14[i] = mul(b, 14);
    }
    a->rounds = (int)nk / 4 + 6;
    memcpy(a->key, key, nk);
    for (size_t i = nk; i < 16 * ((size_t)a->rounds + 1); i += 4) {
        uint8_t t[4];
        memcpy(t, a->key + i - 4, 4);
        if (i % nk == 0) {
            const uint8_t first = t[0];
            t[0] = a->s[t[1]] ^ rc; t[1] = a->s[t[2]]; t[2] = a->s[t[3]]; t[3] = a->s[first];
            rc = mul(rc, 2);
        } else if (nk == 32 && i % nk == 16) for (int k = 0; k < 4; k++) t[k] = a->s[t[k]];
        for (size_t k = 0; k < 4; k++) a->key[i + k] = a->key[i + k - nk] ^ t[k];
    }
}

static void add_key(const Aes *a, int round, uint8_t b[16]) { for (int i = 0; i < 16; i++) b[i] ^= a->key[16 * round + i]; }

static void aes_out(const Aes *a, uint8_t b[16]) { /* encrypt */
    add_key(a, 0, b);
    for (int r = 1; r <= a->rounds; r++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = a->s[b[(i + 4 * (i % 4)) % 16]];
        for (int c = 0; c < 16; c += 4) {
            const uint8_t all = t[c] ^ t[c + 1] ^ t[c + 2] ^ t[c + 3];
            for (int k = 0; k < 4; k++)
                b[c + k] = r == a->rounds ? t[c + k] : (uint8_t)(t[c + k] ^ all ^ mul(t[c + k] ^ t[c + (k + 1) % 4], 2));
        }
        add_key(a, r, b);
    }
}

static void aes_in(const Aes *a, uint8_t b[16]) { /* decrypt */
    add_key(a, a->rounds, b);
    for (int r = a->rounds - 1; r >= 0; r--) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = a->back[b[i]];
        add_key(a, r, t);
        for (int c = 0; c < 16; c += 4)
            for (int k = 0; k < 4; k++)
                b[c + k] = !r ? t[c + k] : a->m14[t[c + k]] ^ a->m11[t[c + (k + 1) % 4]] ^ a->m13[t[c + (k + 2) % 4]] ^ a->m9[t[c + (k + 3) % 4]];
    }
}

void fd_aes(const uint8_t *key, size_t nkey, const uint8_t iv[16], uint8_t *data, size_t n, int encrypt) {
    Aes a;
    uint8_t last[16] = { 0 }, now[16];
    if (nkey != 16 && nkey != 24 && nkey != 32) return;
    aes_key(&a, key, nkey);
    if (iv) memcpy(last, iv, 16);
    for (uint8_t *b = data; n >= 16; b += 16, n -= 16) {
        if (encrypt) {
            for (int i = 0; iv && i < 16; i++) b[i] ^= last[i];
            aes_out(&a, b);
            memcpy(last, b, 16);
            continue;
        }
        memcpy(now, b, 16);
        aes_in(&a, b);
        for (int i = 0; iv && i < 16; i++) b[i] ^= last[i];
        memcpy(last, now, 16);
    }
}
