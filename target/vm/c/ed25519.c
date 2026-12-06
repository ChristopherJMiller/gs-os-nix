/* ed25519.c -- an Ed25519 signature checked as libsodium 1.0.22's
 * crypto_sign_verify_detached checks it (docs/ED25519.md), on the 65816.
 *
 * Its rules, in its order: S canonical, R not of small order, A canonical, A
 * not of small order -- byte compares, here whether or not there is a card --
 * then A decoded and the encoding of [S]B - [k]A compared with R, k =
 * SHA-512(R || A || M) mod L.
 *
 * Every table is a string literal, which stays with this segment's code, and
 * nothing here is static data: bank 0 (the main segment) pays nothing.
 */
#pragma noroot
#pragma optimize 15

#include "prims.h"
#include "ed25519.h"

segment "ed25519";

/* L, the group order, little-endian (ED25519.md) */
#define ED_L \
    "\xed\xd3\xf5\x5c\x1a\x63\x12\x58\xd6\x9c\xf7\xa2\xde\xf9\xde\x14" \
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x10"

/* ge25519_has_small_order's list, byte 0 first: y = 0, y = 1, the two of
 * order 8, y = p - 1, p and p + 1 (ED25519.md "The small-order list") */
#define ED_SMALL \
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00" \
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00" \
    "\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00" \
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00" \
    "\x26\xe8\x95\x8f\xc2\xb2\x27\xb0\x45\xc3\xf4\x89\xf2\xef\x98\xf0" \
    "\xd5\xdf\xac\x05\xd3\xc6\x33\x39\xb1\x38\x02\x88\x6d\x53\xfc\x05" \
    "\xc7\x17\x6a\x70\x3d\x4d\xd8\x4f\xba\x3c\x0b\x76\x0d\x10\x67\x0f" \
    "\x2a\x20\x53\xfa\x2c\x39\xcc\xc6\x4e\xc7\xfd\x77\x92\xac\x03\x7a" \
    "\xec\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff" \
    "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\x7f" \
    "\xed\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff" \
    "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\x7f" \
    "\xee\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff" \
    "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\x7f"

/* --- the byte rules ------------------------------------------------------------------ */
/* sc25519_is_canonical: S < L, compared from byte 31 down */
static int s_canonical(const uint8_t *s)
{
    const uint8_t *l = (const uint8_t *)ED_L;
    uint16_t i = 32;
    while (i--) {
        if (s[i] != l[i]) return s[i] < l[i];
    }
    return 0;                                   /* S = L */
}

/* ge25519_has_small_order: bytes 0-30 an entry's, and byte 31 too but for
 * its top bit, the sign of x */
static int small_order(const uint8_t *e)
{
    const uint8_t *t = (const uint8_t *)ED_SMALL;
    uint16_t i, j;
    for (i = 0; i < 7; ++i, t += 32) {
        for (j = 0; j < 31 && e[j] == t[j]; ++j) ;
        if (j == 31 && (e[31] & 0x7F) == t[31]) return 1;
    }
    return 0;
}

/* ge25519_is_canonical: y < p, the sign bit ignored. Only y = p + t, 0 <= t
 * <= 18, is not: bytes 1-30 all $FF, byte 31 $7F or $FF, byte 0 $ED or more */
static int a_canonical(const uint8_t *a)
{
    uint16_t i;
    if ((a[31] & 0x7F) != 0x7F || a[0] < 0xED) return 1;
    for (i = 1; i < 31; ++i)
        if (a[i] != 0xFF) return 1;
    return 0;
}

/* --- k = SHA-512(R || A || M) mod L --------------------------------------------------- */
/* L's limbs, as sc25519 compares them */
#define ED_L16 ((const uint16_t *)ED_L)

/* r >= L, from the top limb down */
static int sc_ge_l(const uint16_t *r)
{
    uint16_t j = 16;
    while (j--)
        if (r[j] != ED_L16[j]) return r[j] > ED_L16[j];
    return 1;
}

/* k = h mod L, h 64 bytes little-endian (sc25519_reduce): bit by bit from the
 * top, r = 2r + the bit, less L when that reaches L -- r < L < 2^253 throughout,
 * so 16 limbs hold 2r + 1. No divide (~UDIV8) and no multiply. */
static void sc_reduce(uint8_t *k, const uint8_t *h)
{
    uint16_t r[16], i, j, c, x, m;
    uint32_t s;
    memset(r, 0, 32);
    for (i = 64; i-- > 0; )
        for (m = 0x80; m; m >>= 1) {
            c = (h[i] & m) ? 1 : 0;
            for (j = 0; j < 16; ++j) {
                x = r[j];
                r[j] = (uint16_t)(x << 1) | c;
                c = x >> 15;
            }
            if (sc_ge_l(r))
                for (j = 0, c = 0; j < 16; ++j) {
                    s = (uint32_t)r[j] - ED_L16[j] - c;
                    r[j] = (uint16_t)s;
                    c = HI16(s) ? 1 : 0;
                }
        }
    memcpy(k, r, 32);
}

static void ed_k(const uint8_t *R, const uint8_t *A, const uint8_t *msg, uint32_t mlen, uint8_t *k)
{
    struct sha512 s;
    uint8_t h[64];
    sha512_begin(&s);
    sha512_add(&s, R, 32);
    sha512_add(&s, A, 32);
    sha512_add(&s, msg, mlen);
    sha512_end(&s, h);
    sc_reduce(k, h);
}

/* --- the field: integers mod p = 2^255 - 19 ------------------------------------------------- */
/* An element is 16 limbs of 16 bits, little-endian -- the 65816's order, so an
 * encoding's bytes are its limbs -- and stands for its value mod p: any value
 * below 2^256, not only below p. What a sum or a product carries out of the
 * top is folded back in, 2^256 = 38 (mod p); only fe_bytes reduces fully. */
typedef uint16_t fe[16];
#define FE(lit) ((const uint16_t *)(lit))

/* RFC 8032 5.1: d = -121665/121666, 2d, sqrt(-1) = 2^((p-1)/4), and the base
 * point B, y = 4/5 and x even; little-endian */
#define ED_D \
    "\xa3\x78\x59\x13\xca\x4d\xeb\x75\xab\xd8\x41\x41\x4d\x0a\x70\x00" \
    "\x98\xe8\x79\x77\x79\x40\xc7\x8c\x73\xfe\x6f\x2b\xee\x6c\x03\x52"
#define ED_D2 \
    "\x59\xf1\xb2\x26\x94\x9b\xd6\xeb\x56\xb1\x83\x82\x9a\x14\xe0\x00" \
    "\x30\xd1\xf3\xee\xf2\x80\x8e\x19\xe7\xfc\xdf\x56\xdc\xd9\x06\x24"
#define ED_SQRTM1 \
    "\xb0\xa0\x0e\x4a\x27\x1b\xee\xc4\x78\xe4\x2f\xad\x06\x18\x43\x2f" \
    "\xa7\xd7\xfb\x3d\x99\x00\x4d\x2b\x0b\xdf\xc1\x4f\x80\x24\x83\x2b"
#define ED_BX \
    "\x1a\xd5\x25\x8f\x60\x2d\x56\xc9\xb2\xa7\x25\x95\x60\xc7\x2c\x69" \
    "\x5c\xdc\xd6\xfd\x31\xe2\xa4\xc0\xfe\x53\x6e\xcd\xd3\x36\x69\x21"
#define ED_BY \
    "\x58\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66" \
    "\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66\x66"

/* t += c, and 38 for each carry out of the top. A second carry cannot follow
 * the first: what is left then is below c. */
static void fold(uint16_t *t, uint16_t c)
{
    uint16_t k;
    while (c) {
        for (k = 0; c && k < 16; ++k) {
            t[k] += c;
            c = t[k] < c;
        }
        if (c) c = 38;
    }
}

/* t -= c, and 38 more for each borrow out of the top */
static void unfold(uint16_t *t, uint16_t c)
{
    uint16_t k, x;
    while (c) {
        for (k = 0; c && k < 16; ++k) {
            x = t[k];
            t[k] = x - c;
            c = x < c;
        }
        if (c) c = 38;
    }
}

static void fe_add(uint16_t *h, const uint16_t *f, const uint16_t *g)
{
    uint32_t s;
    uint16_t i, c = 0;
    for (i = 0; i < 16; ++i) {
        s = (uint32_t)f[i] + g[i] + c;
        h[i] = (uint16_t)s;
        c = HI16(s);
    }
    fold(h, c ? 38 : 0);
}

static void fe_sub(uint16_t *h, const uint16_t *f, const uint16_t *g)
{
    uint32_t s;
    uint16_t i, c = 0;
    for (i = 0; i < 16; ++i) {
        s = (uint32_t)f[i] - g[i] - c;
        h[i] = (uint16_t)s;
        c = HI16(s) ? 1 : 0;
    }
    unfold(h, c ? 38 : 0);
}

/* t[0..15] += m g[0..15], the carry to t[16]: 16 products of 16 x 16 bits.
 * The 65816 has no multiply, and ORCA/C's (~UMUL4) would be bank 0's: each
 * product is 16 shift-and-adds, (A:b) = m b, then t[j] + c + m b, at most
 * 2^32 - 1. The loop is longer than a branch reaches -- and ORCA/C's
 * assembler truncates a branch out of range without a word -- so it closes
 * with BRL. */
static void mac(uint16_t *t, uint16_t m, const uint16_t *g)
{
    uint16_t b, c, hi;
    asm {
        stz c
        ldy #0
    lp: lda [g],y
        sta b
        lda #0
        lsr b
        bcc s1
        clc
        adc m
    s1: ror a
        ror b
        bcc s2
        clc
        adc m
    s2: ror a
        ror b
        bcc s3
        clc
        adc m
    s3: ror a
        ror b
        bcc s4
        clc
        adc m
    s4: ror a
        ror b
        bcc s5
        clc
        adc m
    s5: ror a
        ror b
        bcc s6
        clc
        adc m
    s6: ror a
        ror b
        bcc s7
        clc
        adc m
    s7: ror a
        ror b
        bcc s8
        clc
        adc m
    s8: ror a
        ror b
        bcc s9
        clc
        adc m
    s9: ror a
        ror b
        bcc s10
        clc
        adc m
    s10: ror a
        ror b
        bcc s11
        clc
        adc m
    s11: ror a
        ror b
        bcc s12
        clc
        adc m
    s12: ror a
        ror b
        bcc s13
        clc
        adc m
    s13: ror a
        ror b
        bcc s14
        clc
        adc m
    s14: ror a
        ror b
        bcc s15
        clc
        adc m
    s15: ror a
        ror b
        bcc s16
        clc
        adc m
    s16: ror a
        ror b
        sta hi
        lda b
        clc
        adc c
        bcc a1
        inc hi
        clc
    a1: adc [t],y
        sta [t],y
        lda hi
        adc #0
        sta c
        iny
        iny
        cpy #32
        beq dn
        brl lp
    dn: lda c
        sta [t],y
    }
}

/* h = f g (h may be f or g): the 32 limbs of the product, a row of f's limb
 * at a time; then the top 16 times 38 into the bottom; then what that
 * carries, at most 38, times 38 once more */
static void fe_mul(uint16_t *h, const uint16_t *f, const uint16_t *g)
{
    uint16_t t[32], i, c;
    memset(t, 0, sizeof t);
    for (i = 0; i < 16; ++i)
        if (f[i]) mac(t + i, f[i], g);
    mac(t, 38, t + 16);
    c = t[16];
    fold(t, (uint16_t)((c << 5) + (c << 2) + (c << 1)));
    memcpy(h, t, 32);
}

/* h = f^(2^n), n >= 1 */
static void fe_sqn(uint16_t *h, const uint16_t *f, uint16_t n)
{
    fe_mul(h, f, f);
    while (--n) fe_mul(h, h, h);
}

/* f's canonical bytes: below p. Bit 255 is 2^255 = 19; then t >= p exactly
 * when t + 19 reaches 2^255, and t - p is that less 2^255. */
static void fe_bytes(uint8_t *s, const uint16_t *f)
{
    uint16_t t[16], u[16];
    memcpy(t, f, 32);
    if (t[15] & 0x8000U) {
        t[15] &= 0x7FFF;
        fold(t, 19);
    }
    memcpy(u, t, 32);
    fold(u, 19);
    if (u[15] & 0x8000U) {
        u[15] &= 0x7FFF;
        memcpy(t, u, 32);
    }
    memcpy(s, t, 32);
}

static int fe_iszero(const uint16_t *f)
{
    uint8_t s[32];
    uint16_t i;
    fe_bytes(s, f);
    for (i = 0; i < 32; ++i)
        if (s[i]) return 0;
    return 1;
}

/* the low bit of f's canonical bytes: x's sign */
static int fe_isneg(const uint16_t *f)
{
    uint8_t s[32];
    fe_bytes(s, f);
    return s[0] & 1;
}

/* z^(2^250 - 1), and z^11 on the way (ref10's chain, which invert and
 * pow22523 share) */
static void fe_pow250(uint16_t *h, uint16_t *z11, const uint16_t *z)
{
    fe t0, t1, t2;
    fe_mul(t0, z, z);                           /* 2 */
    fe_sqn(t1, t0, 2);                          /* 8 */
    fe_mul(t1, z, t1);                          /* 9 */
    fe_mul(z11, t0, t1);                        /* 11 */
    fe_mul(t0, z11, z11);                       /* 22 */
    fe_mul(t0, t1, t0);                         /* 2^5 - 1 */
    fe_sqn(t1, t0, 5);
    fe_mul(t0, t1, t0);                         /* 2^10 - 1 */
    fe_sqn(t1, t0, 10);
    fe_mul(t1, t1, t0);                         /* 2^20 - 1 */
    fe_sqn(t2, t1, 20);
    fe_mul(t1, t2, t1);                         /* 2^40 - 1 */
    fe_sqn(t1, t1, 10);
    fe_mul(t0, t1, t0);                         /* 2^50 - 1 */
    fe_sqn(t1, t0, 50);
    fe_mul(t1, t1, t0);                         /* 2^100 - 1 */
    fe_sqn(t2, t1, 100);
    fe_mul(t1, t2, t1);                         /* 2^200 - 1 */
    fe_sqn(t1, t1, 50);
    fe_mul(h, t1, t0);                          /* 2^250 - 1 */
}

/* --- the curve: -x^2 + y^2 = 1 + d x^2 y^2 ----------------------------------------------- */
/* A point extended, x = X/Z, y = Y/Z, xy = T/Z; or completed, as a sum or a
 * doubling leaves it, x = X/Z and y = Y/T (ref10's p3 and p1p1); or cached
 * for adding, Y + X, Y - X, Z and 2dT. The formulas (Hisil et al.'s, ref10's)
 * are complete: they hold for every pair of points, small order or not. */
struct ge { fe X, Y, Z, T; };
struct gc { fe ypx, ymx, Z, t2d; };

static void ge_cache(struct gc *c, const struct ge *p)
{
    fe_add(c->ypx, p->Y, p->X);
    fe_sub(c->ymx, p->Y, p->X);
    memcpy(c->Z, p->Z, 32);
    fe_mul(c->t2d, p->T, FE(ED_D2));
}

/* r = p + q, completed; r is not p */
static void ge_add(struct ge *r, const struct ge *p, const struct gc *q)
{
    fe t0;
    fe_add(r->X, p->Y, p->X);
    fe_sub(r->Y, p->Y, p->X);
    fe_mul(r->Z, r->X, q->ypx);
    fe_mul(r->Y, r->Y, q->ymx);
    fe_mul(r->T, q->t2d, p->T);
    fe_mul(r->X, p->Z, q->Z);
    fe_add(t0, r->X, r->X);
    fe_sub(r->X, r->Z, r->Y);
    fe_add(r->Y, r->Z, r->Y);
    fe_add(r->Z, t0, r->T);
    fe_sub(r->T, t0, r->T);
}

/* r = 2p, completed, from p's X, Y and Z; r is not p */
static void ge_dbl(struct ge *r, const struct ge *p)
{
    fe t0;
    fe_mul(r->X, p->X, p->X);
    fe_mul(r->Z, p->Y, p->Y);
    fe_mul(r->T, p->Z, p->Z);
    fe_add(r->T, r->T, r->T);
    fe_add(r->Y, p->X, p->Y);
    fe_mul(t0, r->Y, r->Y);
    fe_add(r->Y, r->Z, r->X);
    fe_sub(r->Z, r->Z, r->X);
    fe_sub(r->X, t0, r->Y);
    fe_sub(r->T, r->T, r->Z);
}

/* r = p, completed to extended; with no T when only a doubling follows */
static void ge_ext(struct ge *r, const struct ge *p, int with_t)
{
    fe_mul(r->X, p->X, p->T);
    fe_mul(r->Y, p->Y, p->Z);
    fe_mul(r->Z, p->Z, p->T);
    if (with_t) fe_mul(r->T, p->X, p->Y);
}

/* -A from its encoding (ge25519_frombytes_negate_vartime, rule 5): y, then
 * x = u v^3 (u v^7)^((p-5)/8) with u = y^2 - 1, v = d y^2 + 1; if v x^2 is
 * not u but -u, x times sqrt(-1); if neither, no point. Then x negated when
 * its parity EQUALS the sign bit -- libsodium decodes -A, for the
 * subtraction. 0: A does not decode. */
static int ge_neg_decode(struct ge *h, const uint8_t *s)
{
    fe u, v, v3, vxx, chk;
    memcpy(h->Y, s, 32);
    h->Y[15] &= 0x7FFF;                         /* the sign bit is not y's */
    memset(h->Z, 0, 32);
    h->Z[0] = 1;
    fe_mul(u, h->Y, h->Y);
    fe_mul(v, u, FE(ED_D));
    fe_sub(u, u, h->Z);                         /* y^2 - 1 */
    fe_add(v, v, h->Z);                         /* d y^2 + 1 */
    fe_mul(v3, v, v);
    fe_mul(v3, v3, v);                          /* v^3 */
    fe_mul(h->X, v3, v3);
    fe_mul(h->X, h->X, v);
    fe_mul(h->X, h->X, u);                      /* u v^7 */
    fe_pow250(chk, vxx, h->X);
    fe_sqn(chk, chk, 2);
    fe_mul(h->X, chk, h->X);                    /* (u v^7)^(2^252 - 3) */
    fe_mul(h->X, h->X, v3);
    fe_mul(h->X, h->X, u);
    fe_mul(vxx, h->X, h->X);
    fe_mul(vxx, vxx, v);                        /* v x^2 */
    fe_sub(chk, vxx, u);
    if (!fe_iszero(chk)) {
        fe_add(chk, vxx, u);
        if (!fe_iszero(chk)) return 0;
        fe_mul(h->X, h->X, FE(ED_SQRTM1));
    }
    if (fe_isneg(h->X) == (s[31] >> 7)) {
        memset(chk, 0, 32);
        fe_sub(h->X, chk, h->X);
    }
    fe_mul(h->T, h->X, h->Y);
    return 1;
}

/* Rules 5 and 6: -A decoded, then [S]B + [k](-A), the two scalars' bits
 * together from the top -- a doubling a bit, and an addition of -A, B or
 * B - A where either is set (Straus) -- encoded, y reduced and x's parity in
 * bit 255 (ge25519_tobytes), and compared with R byte for byte. */
struct ed_work { struct ge a, r, t; struct gc c[3]; fe zi; uint8_t e[32]; };

static int ed_arith(const uint8_t *A, const uint8_t *R, const uint8_t *S, const uint8_t *k)
{
    struct ed_work ww, *w = &ww;
    uint16_t i, m, j, started = 0;
    if (!ge_neg_decode(&w->a, A)) return ED_A_INVALID;
    ge_cache(&w->c[0], &w->a);                  /* -A, for k's bits */
    memcpy(w->a.X, ED_BX, 32);                  /* B, for S's */
    memcpy(w->a.Y, ED_BY, 32);
    memset(w->a.Z, 0, 32);
    w->a.Z[0] = 1;
    fe_mul(w->a.T, w->a.X, w->a.Y);
    ge_cache(&w->c[1], &w->a);
    ge_add(&w->t, &w->a, &w->c[0]);             /* B - A, for both */
    ge_ext(&w->a, &w->t, 1);
    ge_cache(&w->c[2], &w->a);
    memset(&w->r, 0, sizeof w->r);              /* the neutral point, 0 and 1 */
    w->r.Y[0] = w->r.Z[0] = 1;
    for (i = 32; i-- > 0; )
        for (m = 0x80; m; m >>= 1) {
            j = (k[i] & m ? 1 : 0) | (S[i] & m ? 2 : 0);
            if (started) {
                ge_dbl(&w->t, &w->r);
                if (!j) {
                    ge_ext(&w->r, &w->t, 0);
                    continue;
                }
                ge_ext(&w->r, &w->t, 1);
            } else if (!j) continue;
            started = 1;
            ge_add(&w->t, &w->r, &w->c[j - 1]);
            ge_ext(&w->r, &w->t, 0);
        }
    fe_pow250(w->t.X, w->t.Y, w->r.Z);          /* 1/Z = Z^(p-2) = Z^(2^255 - 21) */
    fe_sqn(w->t.X, w->t.X, 5);
    fe_mul(w->zi, w->t.X, w->t.Y);
    fe_mul(w->t.X, w->r.X, w->zi);
    fe_mul(w->t.Y, w->r.Y, w->zi);
    fe_bytes(w->e, w->t.Y);
    w->e[31] |= (uint8_t)(fe_isneg(w->t.X) << 7);
    return memcmp(w->e, R, 32) ? ED_MISMATCH : ED_OK;
}

/* The C stack the check takes below ed25519_verify's own frame, from the
 * prologues in cvm.omf (VM.md "The C stack"): its deepest path is ed_arith
 * (854 bytes of frame), ge_neg_decode (170), fe_pow250 (96), fe_sqn, fe_mul
 * (72) and mac, 1,296 bytes with the arguments and return addresses; ed_k's
 * through sha512_block is 600 or so. (a2min --sig: 1,582 bytes under the
 * stack's top for a check, the front mode's own frames included.) */
#define ED_STACK    1400U

int ed25519_verify(const uint8_t *A, const uint8_t *sig, const uint8_t *msg, uint32_t mlen)
{
    uint8_t k[32];
    if (!s_canonical(sig + 32)) return ED_S_NONCANONICAL;
    if (small_order(sig)) return ED_R_SMALL;
    if (!a_canonical(A)) return ED_A_NONCANONICAL;
    if (small_order(A)) return ED_A_SMALL;
    stack_need(ED_STACK);
    ed_k(sig, A, msg, mlen, k);
    return ed_arith(A, sig, sig + 32, k);
}

const char *ed25519_reason(int code)
{
    switch (code) {
    case ED_OK:             return "ok";
    case ED_S_NONCANONICAL: return "s-noncanonical";
    case ED_R_SMALL:        return "r-small-order";
    case ED_A_NONCANONICAL: return "a-noncanonical";
    case ED_A_SMALL:        return "a-small-order";
    case ED_A_INVALID:      return "a-invalid";
    case ED_MISMATCH:       return "mismatch";
    case ED_CARD_ERROR:     return "card-error";
    }
    return "?";
}

/* --- a2min --sig: the vectors --------------------------------------------------------- */
/* A line of a .vec file (ED25519.md "Formats"): `<label> <A> <R||S> <M>`, hex,
 * M `-` when empty; a line starting with # is a comment. Read from standard
 * input a byte at a time, as repl.c reads a line, into the source bank (free:
 * nothing is compiled), where the message is decoded in place. */
#define LINE_MAX    0xFF00U

struct gs_io  { uint16_t pcount, ref; void *buf; uint32_t req, got; };

static uint16_t rw(uint16_t num, uint16_t ref, void *buf, uint16_t n)
{
    struct gs_io io;
    io.pcount = 4;
    io.ref = ref;
    io.buf = buf;
    io.req = n;
    io.got = 0;
    if (gsos_call(num, &io)) return 0;
    return (uint16_t)io.got;
}

static void out(const char *s)
{
    uint16_t n = 0;
    while (s[n]) ++n;
    rw(0x2013, con_out, (void *)s, n);          /* Write */
}

/* The next field of s[*at..n): its start, and its length (0: none) */
static uint16_t field(const uint8_t *s, uint16_t n, uint16_t *at, uint16_t *len)
{
    uint16_t i = *at, start;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
    start = i;
    while (i < n && s[i] != ' ' && s[i] != '\t') ++i;
    *at = i;
    *len = i - start;
    return start;
}

static int nibble(uint8_t c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* n bytes from 2n hex digits; dst may be src (each byte lands behind the
 * digits still to be read). 0 if a digit is not one. */
static int unhex(uint8_t *dst, const uint8_t *src, uint16_t n)
{
    uint16_t i;
    int hi, lo;
    for (i = 0; i < n; ++i) {
        hi = nibble(src[2 * i]);
        lo = nibble(src[2 * i + 1]);
        if (hi < 0 || lo < 0) return 0;
        dst[i] = (uint8_t)((hi << 4) | lo);
    }
    return 1;
}

/* " " and 32 bytes in hex, in their order */
static void out_hex(const uint8_t *b)
{
    const char *hex = "0123456789abcdef";
    char x[66];
    uint16_t i;
    x[0] = ' ';
    for (i = 0; i < 32; ++i) {
        x[1 + 2 * i] = hex[b[i] >> 4];
        x[2 + 2 * i] = hex[b[i] & 15];
    }
    x[65] = 0;
    out(x);
}

/* A line: its verdict, `<label> ok` or `<label> fail <reason>`; before it,
 * with A2MIN_SIG_TRACE, `in <label> <A> <R> <S> <k>` if it reached the
 * arithmetic -- what the card is given (ED25519.md "Who computes what") */
static void sig_line(uint8_t *s, uint16_t n)
{
    uint8_t a[32], sig[64], k[32];
    uint16_t at = 0, lab, labn, fa, fan, fs, fsn, fm, fmn, xn;
    int code;
    lab = field(s, n, &at, &labn);
    fa = field(s, n, &at, &fan);
    fs = field(s, n, &at, &fsn);
    fm = field(s, n, &at, &fmn);
    field(s, n, &at, &xn);                     /* nothing after the message */
    if (labn == 0 || fan != 64 || fsn != 128 || fmn == 0 || xn != 0 ||
        !unhex(a, s + fa, 32) || !unhex(sig, s + fs, 64) ||
        (!(fmn == 1 && s[fm] == '-') && ((fmn & 1) || !unhex(s + fm, s + fm, fmn / 2)))) {
        out("error: a line that is not a vector\n");
        return;
    }
    if (fmn == 1) fmn = 0;                      /* "-": no message */
    s[lab + labn] = 0;                          /* the label, a string: a space was there */
    code = ed25519_verify(a, sig, s + fm, fmn / 2);
    if (*(volatile uint8_t *)SIG_TRACE_ADDR && (code == ED_OK || code >= ED_A_INVALID)) {
        stack_need(ED_STACK);
        ed_k(sig, a, s + fm, fmn / 2, k);
        out("in ");
        out((const char *)s + lab);
        out_hex(a);
        out_hex(sig);
        out_hex(sig + 32);
        out_hex(k);
        out("\n");
    }
    out((const char *)s + lab);
    out(code == ED_OK ? " ok" : " fail ");
    if (code != ED_OK) out(ed25519_reason(code));
    out("\n");
}

void sig_front(void)
{
    uint8_t *s = (uint8_t *)SRC_BASE, c;
    uint16_t n;
    int more = 1;
    con_open();
    while (more) {
        n = 0;
        for (;;) {                              /* a byte at a time, to a CR or LF */
            if (rw(0x2012, con_in, &c, 1) == 0) { more = 0; break; }   /* Read */
            if (c == '\r' || c == '\n') break;
            if (n < LINE_MAX) s[n] = c;
            if (n <= LINE_MAX) ++n;
        }
        if (n == 0 || s[0] == '#') continue;
        if (n > LINE_MAX) out("error: a line longer than the source bank\n");
        else sig_line(s, n);
    }
}
