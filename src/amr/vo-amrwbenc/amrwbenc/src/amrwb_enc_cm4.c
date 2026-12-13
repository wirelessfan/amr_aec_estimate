/*
 * Bit-exact dual-16x16->32 MAC + saturating-add kernels for vo-amrwbenc:
 *   - Cortex-M4 (AMR_CM4_DSP): CMSIS-DSP __SMLAD / __QADD
 *   - RISC-V RV32 + Andes ACE (AMR_RV32_ACE): ace.kmada / ace.kaddw
 * 100% 3GPP TS 26.174 bit-exact.
 */
#if (defined(AMR_CM4_DSP) && defined(__ARM_FEATURE_DSP)) || \
    (defined(AMR_RV32_ACE) && defined(__riscv) && defined(RV32_ACE))

#include <stdint.h>
#include <string.h>
#if defined(AMR_RV32_ACE) && defined(__riscv) && defined(RV32_ACE)
#include "rv32_ace.h"
#else
#include "cmsis_compiler.h"
#endif
#include "typedef.h"
#include "basic_op.h"
#include "cnst.h"

static inline int32_t dsp_smlad(uint32_t a, uint32_t b, int32_t acc)
{
#if defined(AMR_RV32_ACE) && defined(__riscv) && defined(RV32_ACE)
#if defined(AMR_RV32_ACE_INSN) && (AMR_RV32_ACE_INSN == 0)
    int16_t a0 = (int16_t)(a & 0xFFFFu), a1 = (int16_t)(a >> 16);
    int16_t b0 = (int16_t)(b & 0xFFFFu), b1 = (int16_t)(b >> 16);
    return acc + (int32_t)a0 * (int32_t)b0 + (int32_t)a1 * (int32_t)b1;
#else
    return ace_kmada(acc, a, b);
#endif
#else
    return (int32_t)__SMLAD(a, b, acc);
#endif
}

static inline int32_t dsp_qadd(int32_t a, int32_t b)
{
#if defined(AMR_RV32_ACE) && defined(__riscv) && defined(RV32_ACE)
#if defined(AMR_RV32_ACE_INSN) && (AMR_RV32_ACE_INSN == 0)
    int64_t sum = (int64_t)a + (int64_t)b;
    if (sum > 0x7FFFFFFFLL) return 0x7FFFFFFF;
    if (sum < -0x80000000LL) return (int32_t)0x80000000;
    return (int32_t)sum;
#else
    return ace_kaddw(a, b);
#endif
#else
    return (int32_t)__QADD(a, b);
#endif
}

static inline uint32_t load_s16x2(const Word16 *p)
{
#if defined(AMR_RV32_ACE) && defined(__riscv) && defined(RV32_ACE)
    return ace_load_s16x2(p);
#else
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
#endif
}

static inline Word32 amrwb_dot_s16_inline(const Word16 *a, const Word16 *b, int len)
{
    int32_t acc = 0;
    int n = len >> 2;
    while (n--) {
        acc = dsp_smlad(load_s16x2(a),     load_s16x2(b),     acc);
        acc = dsp_smlad(load_s16x2(a + 2), load_s16x2(b + 2), acc);
        a += 4;
        b += 4;
    }
    if (len & 2) {
        acc = dsp_smlad(load_s16x2(a), load_s16x2(b), acc);
        a += 2;
        b += 2;
    }
    if (len & 1) {
        acc += (int32_t)(*a) * (int32_t)(*b);
    }
    return acc;
}

Word32 amrwb_dot_s16_cm4(const Word16 *a, const Word16 *b, int len)
{
    return amrwb_dot_s16_inline(a, b, len);
}

void Convolve_cm4(Word16 x[], Word16 h[], Word16 y[], Word16 L)
{
    Word16 h_rev[L_SUBFR];
    for (int i = 0; i < L; i++) {
        h_rev[i] = h[L - 1 - i];
    }

    for (int n = 0; n < L; n++) {
        int cnt = n + 1;
        const Word16 *px = x;
        const Word16 *ph = &h_rev[L - 1 - n];
        int32_t s = 0;
        int quads = cnt >> 2;
        while (quads--) {
            s = dsp_smlad(load_s16x2(px),     load_s16x2(ph),     s);
            s = dsp_smlad(load_s16x2(px + 2), load_s16x2(ph + 2), s);
            px += 4;
            ph += 4;
        }
        if (cnt & 2) {
            s = dsp_smlad(load_s16x2(px), load_s16x2(ph), s);
            px += 2;
            ph += 2;
        }
        if (cnt & 1) {
            s += (int32_t)(*px) * (int32_t)(*ph);
        }
        s = (s << 1);
        y[n] = (Word16)((s + 0x8000) >> 16);
    }
}

void Residu_cm4(Word16 a[], Word16 x[], Word16 y[], Word16 lg)
{
    /* Reverse a[1..16] so x[i-16..i-1] aligns contiguously for dual 16x16 MAC */
    Word16 a_rev[16];
    for (int j = 0; j < 16; j++) {
        a_rev[j] = a[16 - j];
    }
    const uint32_t a0 = load_s16x2(&a_rev[0]);
    const uint32_t a1 = load_s16x2(&a_rev[2]);
    const uint32_t a2 = load_s16x2(&a_rev[4]);
    const uint32_t a3 = load_s16x2(&a_rev[6]);
    const uint32_t a4 = load_s16x2(&a_rev[8]);
    const uint32_t a5 = load_s16x2(&a_rev[10]);
    const uint32_t a6 = load_s16x2(&a_rev[12]);
    const uint32_t a7 = load_s16x2(&a_rev[14]);
    const int32_t  a_0 = a[0];

    for (int i = 0; i < lg; i++) {
        const Word16 *px = &x[i - 16];
        int32_t s = a_0 * (int32_t)x[i];
        s = dsp_smlad(load_s16x2(px +  0), a0, s);
        s = dsp_smlad(load_s16x2(px +  2), a1, s);
        s = dsp_smlad(load_s16x2(px +  4), a2, s);
        s = dsp_smlad(load_s16x2(px +  6), a3, s);
        s = dsp_smlad(load_s16x2(px +  8), a4, s);
        s = dsp_smlad(load_s16x2(px + 10), a5, s);
        s = dsp_smlad(load_s16x2(px + 12), a6, s);
        s = dsp_smlad(load_s16x2(px + 14), a7, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, 0x8000);
        y[i] = (Word16)(s >> 16);
    }
}

void Syn_filt_cm4(Word16 a[], Word16 x[], Word16 y[], Word16 lg, Word16 mem[], Word16 update)
{
    Word16 y_buf[L_SUBFR16k + M16k];
    Word16 a_rev[16];
    for (int i = 0; i < 16; i++) {
        y_buf[i] = mem[i];
        a_rev[i] = a[16 - i];
    }
    const uint32_t a0 = load_s16x2(&a_rev[0]);
    const uint32_t a1 = load_s16x2(&a_rev[2]);
    const uint32_t a2 = load_s16x2(&a_rev[4]);
    const uint32_t a3 = load_s16x2(&a_rev[6]);
    const uint32_t a4 = load_s16x2(&a_rev[8]);
    const uint32_t a5 = load_s16x2(&a_rev[10]);
    const uint32_t a6 = load_s16x2(&a_rev[12]);
    const uint32_t a7 = load_s16x2(&a_rev[14]);
    const int32_t  c0 = (int32_t)(a[0] >> 1);
    Word16 *yy = &y_buf[16];

    for (int i = 0; i < lg; i++) {
        const Word16 *py = &yy[i - 16];
        int32_t dot = 0;
        dot = dsp_smlad(load_s16x2(py +  0), a0, dot);
        dot = dsp_smlad(load_s16x2(py +  2), a1, dot);
        dot = dsp_smlad(load_s16x2(py +  4), a2, dot);
        dot = dsp_smlad(load_s16x2(py +  6), a3, dot);
        dot = dsp_smlad(load_s16x2(py +  8), a4, dot);
        dot = dsp_smlad(load_s16x2(py + 10), a5, dot);
        dot = dsp_smlad(load_s16x2(py + 12), a6, dot);
        dot = dsp_smlad(load_s16x2(py + 14), a7, dot);
        int32_t s = c0 * (int32_t)x[i] - dot;
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, 0x8000);
        Word16 out = (Word16)(s >> 16);
        y[i] = yy[i] = out;
    }

    if (update) {
        memcpy(mem, &yy[lg - 16], 16 * sizeof(Word16));
    }
}

void cor_h_vec_012_cm4(Word16 h[], Word16 vec[], Word16 track,
                       Word16 sign[], Word16 rrixix[][16],
                       Word16 cor_1[], Word16 cor_2[])
{
    Word16 *p0 = rrixix[track];
    Word16 *p3 = rrixix[(track + 1) & 0x03];
    int pos = track;

    for (int i = 0; i < 16; i++) {
        int len2 = 63 - pos;
        const Word16 *ph = h;
        const Word16 *pv = &vec[pos];
        int32_t s1 = 0, s2 = 0;
        int quads = len2 >> 2;
        while (quads--) {
            uint32_t h0 = load_s16x2(ph);
            uint32_t h1 = load_s16x2(ph + 2);
            s1 = dsp_smlad(h0, load_s16x2(pv),     s1);
            s2 = dsp_smlad(h0, load_s16x2(pv + 1), s2);
            s1 = dsp_smlad(h1, load_s16x2(pv + 2), s1);
            s2 = dsp_smlad(h1, load_s16x2(pv + 3), s2);
            ph += 4;
            pv += 4;
        }
        if (len2 & 2) {
            uint32_t h0 = load_s16x2(ph);
            s1 = dsp_smlad(h0, load_s16x2(pv),     s1);
            s2 = dsp_smlad(h0, load_s16x2(pv + 1), s2);
            ph += 2;
            pv += 2;
        }
        if (len2 & 1) {
            int32_t h0 = (int32_t)(*ph++);
            s1 += h0 * (int32_t)pv[0];
            s2 += h0 * (int32_t)pv[1];
            pv += 1;
        }
        /* Final tap for s1 (len1 = len2 + 1) */
        s1 += (int32_t)(*ph) * (int32_t)(*pv);
        s1 <<= 2;
        s2 <<= 2;
        Word16 c1 = (Word16)((s1 + 0x8000) >> 16);
        Word16 c2 = (Word16)((s2 + 0x8000) >> 16);
        cor_1[i] = (Word16)(((int32_t)c1 * (int32_t)sign[pos]) >> 15) + (*p0++);
        cor_2[i] = (Word16)(((int32_t)c2 * (int32_t)sign[pos + 1]) >> 15) + (*p3++);
        pos += 4;
    }
}

void cor_h_vec_30_cm4(Word16 h[], Word16 vec[], Word16 track,
                      Word16 sign[], Word16 rrixix[][16],
                      Word16 cor_1[], Word16 cor_2[])
{
    Word16 *p0 = rrixix[track];
    Word16 *p3 = rrixix[0];
    int pos = 0;

    for (int i = 0; i < 16; i++) {
        int len1 = 61 - pos; /* len2 = len1 + 3 */
        const Word16 *ph = h;
        const Word16 *pv = &vec[pos];
        int32_t s1 = 0, s2 = 0;
        int quads = len1 >> 2;
        while (quads--) {
            uint32_t h0 = load_s16x2(ph);
            uint32_t h1 = load_s16x2(ph + 2);
            s2 = dsp_smlad(h0, load_s16x2(pv),     s2);
            s1 = dsp_smlad(h0, load_s16x2(pv + 3), s1);
            s2 = dsp_smlad(h1, load_s16x2(pv + 2), s2);
            s1 = dsp_smlad(h1, load_s16x2(pv + 5), s1);
            ph += 4;
            pv += 4;
        }
        if (len1 & 2) {
            uint32_t h0 = load_s16x2(ph);
            s2 = dsp_smlad(h0, load_s16x2(pv),     s2);
            s1 = dsp_smlad(h0, load_s16x2(pv + 3), s1);
            ph += 2;
            pv += 2;
        }
        if (len1 & 1) {
            int32_t h0 = (int32_t)(*ph++);
            s2 += h0 * (int32_t)pv[0];
            s1 += h0 * (int32_t)pv[3];
            pv += 1;
        }
        /* Final 3 taps for s2 (len2 = len1 + 3) */
        s2 = dsp_smlad(load_s16x2(ph), load_s16x2(pv), s2);
        s2 += (int32_t)ph[2] * (int32_t)pv[2];
        s1 <<= 2;
        s2 <<= 2;
        Word16 c1 = (Word16)((s1 + 0x8000) >> 16);
        Word16 c2 = (Word16)((s2 + 0x8000) >> 16);
        cor_1[i] = (Word16)(((int32_t)c1 * (int32_t)sign[pos + 3]) >> 15) + (*p0++);
        cor_2[i] = (Word16)(((int32_t)c2 * (int32_t)sign[pos]) >> 15) + (*p3++);
        pos += 4;
    }
}

void down_samp_cm4(const Word16 *sig, Word16 *sig_d, Word32 L_frame_d, const Word16 fir_down1[4][30])
{
    Word32 pos = 0;
    for (Word32 j = 0; j < L_frame_d; j++) {
        Word32 i = (pos >> 2);
        Word32 frac = pos & 3;
        const Word16 *px = sig + i - 14; /* NB_COEF_DOWN - 1 = 14 */
        const Word16 *py = fir_down1[frac];
        int32_t s = 0;
        s = dsp_smlad(load_s16x2(px +  0), load_s16x2(py +  0), s);
        s = dsp_smlad(load_s16x2(px +  2), load_s16x2(py +  2), s);
        s = dsp_smlad(load_s16x2(px +  4), load_s16x2(py +  4), s);
        s = dsp_smlad(load_s16x2(px +  6), load_s16x2(py +  6), s);
        s = dsp_smlad(load_s16x2(px +  8), load_s16x2(py +  8), s);
        s = dsp_smlad(load_s16x2(px + 10), load_s16x2(py + 10), s);
        s = dsp_smlad(load_s16x2(px + 12), load_s16x2(py + 12), s);
        s = dsp_smlad(load_s16x2(px + 14), load_s16x2(py + 14), s);
        s = dsp_smlad(load_s16x2(px + 16), load_s16x2(py + 16), s);
        s = dsp_smlad(load_s16x2(px + 18), load_s16x2(py + 18), s);
        s = dsp_smlad(load_s16x2(px + 20), load_s16x2(py + 20), s);
        s = dsp_smlad(load_s16x2(px + 22), load_s16x2(py + 22), s);
        s = dsp_smlad(load_s16x2(px + 24), load_s16x2(py + 24), s);
        s = dsp_smlad(load_s16x2(px + 26), load_s16x2(py + 26), s);
        s = dsp_smlad(load_s16x2(px + 28), load_s16x2(py + 28), s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, 0x8000);
        sig_d[j] = (Word16)(s >> 16);
        pos += 5; /* FAC5 */
    }
}

void pred_lt4_fir32_cm4(Word16 *dst, const Word16 *x, const Word16 *c, Word32 L_subfr)
{
    const uint32_t c0  = load_s16x2(c +  0);
    const uint32_t c1  = load_s16x2(c +  2);
    const uint32_t c2  = load_s16x2(c +  4);
    const uint32_t c3  = load_s16x2(c +  6);
    const uint32_t c4  = load_s16x2(c +  8);
    const uint32_t c5  = load_s16x2(c + 10);
    const uint32_t c6  = load_s16x2(c + 12);
    const uint32_t c7  = load_s16x2(c + 14);
    const uint32_t c8  = load_s16x2(c + 16);
    const uint32_t c9  = load_s16x2(c + 18);
    const uint32_t c10 = load_s16x2(c + 20);
    const uint32_t c11 = load_s16x2(c + 22);
    const uint32_t c12 = load_s16x2(c + 24);
    const uint32_t c13 = load_s16x2(c + 26);
    const uint32_t c14 = load_s16x2(c + 28);
    const uint32_t c15 = load_s16x2(c + 30);

    for (Word32 j = 0; j < L_subfr; j++) {
        const Word16 *px = x + j;
        int32_t s = 0;
        s = dsp_smlad(load_s16x2(px +  0), c0,  s);
        s = dsp_smlad(load_s16x2(px +  2), c1,  s);
        s = dsp_smlad(load_s16x2(px +  4), c2,  s);
        s = dsp_smlad(load_s16x2(px +  6), c3,  s);
        s = dsp_smlad(load_s16x2(px +  8), c4,  s);
        s = dsp_smlad(load_s16x2(px + 10), c5,  s);
        s = dsp_smlad(load_s16x2(px + 12), c6,  s);
        s = dsp_smlad(load_s16x2(px + 14), c7,  s);
        s = dsp_smlad(load_s16x2(px + 16), c8,  s);
        s = dsp_smlad(load_s16x2(px + 18), c9,  s);
        s = dsp_smlad(load_s16x2(px + 20), c10, s);
        s = dsp_smlad(load_s16x2(px + 22), c11, s);
        s = dsp_smlad(load_s16x2(px + 24), c12, s);
        s = dsp_smlad(load_s16x2(px + 26), c13, s);
        s = dsp_smlad(load_s16x2(px + 28), c14, s);
        s = dsp_smlad(load_s16x2(px + 30), c15, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, s);
        s = dsp_qadd(s, 0x8000);
        dst[j] = (Word16)(s >> 16);
    }
}

void Syn_filt_32_cm4(Word16 a[], Word16 m, Word16 exc[], Word16 Qnew,
                     Word16 sig_hi[], Word16 sig_lo[], Word16 lg)
{
    (void)m;
    Word16 a_rev[16];
    for (int k = 0; k < 16; k++) {
        a_rev[k] = a[15 - k];
    }
    const uint32_t a0 = load_s16x2(&a_rev[0]);
    const uint32_t a1 = load_s16x2(&a_rev[2]);
    const uint32_t a2 = load_s16x2(&a_rev[4]);
    const uint32_t a3 = load_s16x2(&a_rev[6]);
    const uint32_t a4 = load_s16x2(&a_rev[8]);
    const uint32_t a5 = load_s16x2(&a_rev[10]);
    const uint32_t a6 = load_s16x2(&a_rev[12]);
    const uint32_t a7 = load_s16x2(&a_rev[14]);
    const Word32 c0 = a[0] >> (4 + Qnew);

    for (int i = 0; i < lg; i++) {
        const Word16 *plo = &sig_lo[i - 16];
        const Word16 *phi = &sig_hi[i - 16];
        int32_t dlo = 0, dhi = 0;
        dlo = dsp_smlad(load_s16x2(plo +  0), a0, dlo);
        dhi = dsp_smlad(load_s16x2(phi +  0), a0, dhi);
        dlo = dsp_smlad(load_s16x2(plo +  2), a1, dlo);
        dhi = dsp_smlad(load_s16x2(phi +  2), a1, dhi);
        dlo = dsp_smlad(load_s16x2(plo +  4), a2, dlo);
        dhi = dsp_smlad(load_s16x2(phi +  4), a2, dhi);
        dlo = dsp_smlad(load_s16x2(plo +  6), a3, dlo);
        dhi = dsp_smlad(load_s16x2(phi +  6), a3, dhi);
        dlo = dsp_smlad(load_s16x2(plo +  8), a4, dlo);
        dhi = dsp_smlad(load_s16x2(phi +  8), a4, dhi);
        dlo = dsp_smlad(load_s16x2(plo + 10), a5, dlo);
        dhi = dsp_smlad(load_s16x2(phi + 10), a5, dhi);
        dlo = dsp_smlad(load_s16x2(plo + 12), a6, dlo);
        dhi = dsp_smlad(load_s16x2(phi + 12), a6, dhi);
        dlo = dsp_smlad(load_s16x2(plo + 14), a7, dlo);
        dhi = dsp_smlad(load_s16x2(phi + 14), a7, dhi);

        Word32 L_tmp = ((-dlo) >> 11) + (((Word32)exc[i] * c0) << 1) + (dhi << 1);
        L_tmp >>= 3;
        Word16 hi = (Word16)(L_tmp >> 16);
        sig_hi[i] = hi;
        L_tmp >>= 4;
        sig_lo[i] = (Word16)(L_tmp - ((Word32)hi << 13));
    }
}


void norm_corr_dots64_cm4(const Word16 *xn, const Word16 *excf, Word32 *out_xy, Word32 *out_yy)
{
    int32_t sxy = 0, syy = 0;
    for (int i = 0; i < 64; i += 8) {
        uint32_t e0 = load_s16x2(excf + i + 0);
        uint32_t e1 = load_s16x2(excf + i + 2);
        uint32_t e2 = load_s16x2(excf + i + 4);
        uint32_t e3 = load_s16x2(excf + i + 6);
        sxy = dsp_smlad(load_s16x2(xn + i + 0), e0, sxy);
        syy = dsp_smlad(e0, e0, syy);
        sxy = dsp_smlad(load_s16x2(xn + i + 2), e1, sxy);
        syy = dsp_smlad(e1, e1, syy);
        sxy = dsp_smlad(load_s16x2(xn + i + 4), e2, sxy);
        syy = dsp_smlad(e2, e2, syy);
        sxy = dsp_smlad(load_s16x2(xn + i + 6), e3, sxy);
        syy = dsp_smlad(e3, e3, syy);
    }
    *out_xy = sxy;
    *out_yy = syy;
}

void norm_corr_update64_cm4(Word16 *excf, const Word16 *h, Word16 tmp)
{
    if (tmp == (Word16)-32768) {
        for (int i = 63; i > 0; i--) {
            excf[i] = add1(vo_mult(tmp, h[i]), excf[i - 1]);
        }
        excf[0] = vo_mult(tmp, h[0]);
        return;
    }
    const int32_t t32 = (int32_t)tmp;
    for (int i = 63; i >= 4; i -= 4) {
        int32_t a3 = ((t32 * (int32_t)h[i])     >> 15) + (int32_t)excf[i - 1];
        int32_t a2 = ((t32 * (int32_t)h[i - 1]) >> 15) + (int32_t)excf[i - 2];
        int32_t a1 = ((t32 * (int32_t)h[i - 2]) >> 15) + (int32_t)excf[i - 3];
        int32_t a0 = ((t32 * (int32_t)h[i - 3]) >> 15) + (int32_t)excf[i - 4];
        if (a3 > 32767) a3 = 32767; else if (a3 < -32768) a3 = -32768;
        if (a2 > 32767) a2 = 32767; else if (a2 < -32768) a2 = -32768;
        if (a1 > 32767) a1 = 32767; else if (a1 < -32768) a1 = -32768;
        if (a0 > 32767) a0 = 32767; else if (a0 < -32768) a0 = -32768;
        excf[i]     = (Word16)a3;
        excf[i - 1] = (Word16)a2;
        excf[i - 2] = (Word16)a1;
        excf[i - 3] = (Word16)a0;
    }
    for (int i = 3; i > 0; i--) {
        int32_t a = ((t32 * (int32_t)h[i]) >> 15) + (int32_t)excf[i - 1];
        if (a > 32767) a = 32767; else if (a < -32768) a = -32768;
        excf[i] = (Word16)a;
    }
    excf[0] = (Word16)((t32 * (int32_t)h[0]) >> 15);
}

#endif /* (AMR_CM4_DSP && __ARM_FEATURE_DSP) || (AMR_RV32_ACE && __riscv && RV32_ACE) */


