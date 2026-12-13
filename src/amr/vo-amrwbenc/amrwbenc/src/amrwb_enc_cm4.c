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

Word32 amrwb_dot_s16_cm4(const Word16 *a, const Word16 *b, int len)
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
        int pairs = cnt >> 1;
        while (pairs--) {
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
        int len1 = 64 - pos;
        int len2 = 63 - pos;
        int32_t s1 = amrwb_dot_s16_cm4(h, &vec[pos], len1) << 2;
        int32_t s2 = amrwb_dot_s16_cm4(h, &vec[pos + 1], len2) << 2;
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
        int len2 = 64 - pos;
        int len1 = 61 - pos;
        int32_t s2 = amrwb_dot_s16_cm4(h, &vec[pos], len2) << 2;
        int32_t s1 = amrwb_dot_s16_cm4(h, &vec[pos + 3], len1) << 2;
        Word16 c1 = (Word16)((s1 + 0x8000) >> 16);
        Word16 c2 = (Word16)((s2 + 0x8000) >> 16);
        cor_1[i] = (Word16)(((int32_t)c1 * (int32_t)sign[pos + 3]) >> 15) + (*p0++);
        cor_2[i] = (Word16)(((int32_t)c2 * (int32_t)sign[pos]) >> 15) + (*p3++);
        pos += 4;
    }
}

#endif /* (AMR_CM4_DSP && __ARM_FEATURE_DSP) || (AMR_RV32_ACE && __riscv && RV32_ACE) */
