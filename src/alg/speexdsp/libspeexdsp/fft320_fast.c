/*
 * Hand-crafted zero-recursion 320-point real FFT / IFFT (160 = 5 * 2 * 4 * 4 DIT)
 * for SpeexDSP 16 kHz / 10 ms 3A pipeline.
 *
 * Cross-core fast algorithm (benefits ARM Cortex-A7, Cortex-M4, and RISC-V D25F):
 *   - Eliminates kiss_fft recursive kf_work() calls and separate bit-reversal copy
 *     by fusing the 32-entry base-index permutation directly into Stage 1 (Radix-5, zero twiddles).
 *   - Eliminates trivial twiddle multiplies (k == 0 in Radix-2 / Radix-4 stages).
 *   - Fuses the 1/320 forward scaling pass directly into the real-FFT unpack loop.
 *   - On RV32 + Andes ACE (RV32_ACE=1), maps all butterflies onto packed 64-bit FP
 *     complex instructions (ace.bfly2/mvbfly/cmul/cadd/csub/caddj/csubj.f32).
 */
#if !defined(FIXED_POINT)

#include <stdint.h>
#include <math.h>
#include "kiss_fftr.h"

#if defined(__riscv) && defined(RV32_ACE)
#include "rv32_ace.h"
#endif

typedef struct { float r, i; } cf32_t;

/* 32 base indices for mixed-radix (4, 4, 2, 5) DIT:
 * g = d2 + 2*(d1 + 4*d0)  =>  base32[g] = d0 + 4*d1 + 16*d2
 * Stage 1 reads in[base + 0, +32, +64, +96, +128] -> writes buf[5*g + 0..4]. */
static const uint8_t s_base32[32] = {
     0, 16,  4, 20,  8, 24, 12, 28,
     1, 17,  5, 21,  9, 25, 13, 29,
     2, 18,  6, 22, 10, 26, 14, 30,
     3, 19,  7, 23, 11, 27, 15, 31
};

/* Precomputed twiddle tables for 160-point complex FFT (initialized once lazily) */
static int s_tw_init = 0;
static cf32_t s_tw10_fwd[5],   s_tw10_inv[5];
static cf32_t s_tw40_fwd[30],  s_tw40_inv[30];  /* 10 * 3 (k, 2k, 3k) */
static cf32_t s_tw160_fwd[120], s_tw160_inv[120]; /* 40 * 3 (k, 2k, 3k) */
static cf32_t s_super_fwd[81], s_super_inv[81];

static void fft320_init_tables(void)
{
    if (s_tw_init) return;
    const double TWO_PI = 6.283185307179586476925286766559;
    const double PI     = 3.1415926535897932384626433832795;

    for (int k = 0; k < 5; k++) {
        double a = TWO_PI * k / 10.0;
        s_tw10_fwd[k].r = (float)cos(a);  s_tw10_fwd[k].i = (float)(-sin(a));
        s_tw10_inv[k].r = (float)cos(a);  s_tw10_inv[k].i = (float)( sin(a));
    }
    for (int k = 0; k < 10; k++) {
        for (int p = 1; p <= 3; p++) {
            double a = TWO_PI * (k * p) / 40.0;
            s_tw40_fwd[k * 3 + (p - 1)].r = (float)cos(a);
            s_tw40_fwd[k * 3 + (p - 1)].i = (float)(-sin(a));
            s_tw40_inv[k * 3 + (p - 1)].r = (float)cos(a);
            s_tw40_inv[k * 3 + (p - 1)].i = (float)( sin(a));
        }
    }
    for (int k = 0; k < 40; k++) {
        for (int p = 1; p <= 3; p++) {
            double a = TWO_PI * (k * p) / 160.0;
            s_tw160_fwd[k * 3 + (p - 1)].r = (float)cos(a);
            s_tw160_fwd[k * 3 + (p - 1)].i = (float)(-sin(a));
            s_tw160_inv[k * 3 + (p - 1)].r = (float)cos(a);
            s_tw160_inv[k * 3 + (p - 1)].i = (float)( sin(a));
        }
    }
    for (int k = 0; k <= 80; k++) {
        double a = PI * (((double)k) / 160.0 + 0.5);
        s_super_fwd[k].r = (float)(cos(a) * (0.5 / 320.0));  s_super_fwd[k].i = (float)(-sin(a) * (0.5 / 320.0));
        s_super_inv[k].r = (float)cos(a);  s_super_inv[k].i = (float)( sin(a));
    }
    s_tw_init = 1;
}

/* Radix-5 constants: cos/sin(2*pi/5) and cos/sin(4*pi/5) */
#define C5_1   0.30901699437494742410f  /*  cos(2*pi/5) */
#define S5_1   0.95105651629515357212f  /*  sin(2*pi/5) */
#define C5_2  (-0.80901699437494742410f)/*  cos(4*pi/5) */
#define S5_2   0.58778525229247312917f  /*  sin(4*pi/5) */

#if defined(__riscv) && defined(RV32_ACE)

static void cfft160_ace(const cf32_t *in, cf32_t *out, int inverse)
{
    /* Stage 1: 32 x Radix-5 (zero twiddles, fused input permutation) */
    const float s1 = inverse ? S5_1 : -S5_1;
    const float s2 = inverse ? S5_2 : -S5_2;
    const ace_cfloat_t c_yar  = ace_pack_cf(C5_1, 0.0f);
    const ace_cfloat_t c_ybr  = ace_pack_cf(C5_2, 0.0f);
    const ace_cfloat_t c_nyai = ace_pack_cf(0.0f, -s1);
    const ace_cfloat_t c_nybi = ace_pack_cf(0.0f, -s2);
    const ace_cfloat_t c_pybi = ace_pack_cf(0.0f,  s2);

    for (int g = 0; g < 32; g++) {
        const cf32_t *src = in + s_base32[g];
        cf32_t *dst = out + g * 5;
        ace_cfloat_t x0 = ace_load_cf(&src[0].r);
        ace_cfloat_t p1 = ace_load_cf(&src[32].r);
        ace_cfloat_t p2 = ace_load_cf(&src[64].r);
        ace_cfloat_t p3 = ace_load_cf(&src[96].r);
        ace_cfloat_t p4 = ace_load_cf(&src[128].r);

        ace_cfloat_t t7  = ace_cadd_f32(p1, p4);
        ace_cfloat_t t10 = ace_csub_f32(p1, p4);
        ace_cfloat_t t8  = ace_cadd_f32(p2, p3);
        ace_cfloat_t t9  = ace_csub_f32(p2, p3);

        ace_store_cf(&dst[0].r, ace_cadd_f32(x0, ace_cadd_f32(t7, t8)));

        ace_cfloat_t t5  = ace_cmac_f32(ace_cmac_f32(x0, t7, c_yar), t8, c_ybr);
        ace_cfloat_t t6  = ace_cmac_f32(ace_cmul_f32(t10, c_nyai), t9, c_nybi);
        ace_store_cf(&dst[1].r, ace_csub_f32(t5, t6));
        ace_store_cf(&dst[4].r, ace_cadd_f32(t5, t6));

        ace_cfloat_t t11 = ace_cmac_f32(ace_cmac_f32(x0, t7, c_ybr), t8, c_yar);
        ace_cfloat_t t12 = ace_cmac_f32(ace_cmul_f32(t10, c_pybi), t9, c_nyai);
        ace_store_cf(&dst[2].r, ace_cadd_f32(t11, t12));
        ace_store_cf(&dst[3].r, ace_csub_f32(t11, t12));
    }

    /* Stage 2: 16 x Radix-2 (m = 5, stride = 10) */
    const cf32_t *tw10 = inverse ? s_tw10_inv : s_tw10_fwd;
    const ace_cfloat_t w1 = ace_load_cf(&tw10[1].r);
    const ace_cfloat_t w2 = ace_load_cf(&tw10[2].r);
    const ace_cfloat_t w3 = ace_load_cf(&tw10[3].r);
    const ace_cfloat_t w4 = ace_load_cf(&tw10[4].r);
    for (int g = 0; g < 16; g++) {
        cf32_t *p = out + g * 10;
        /* k = 0: tw = (1, 0) */
        {
            ace_cfloat_t a = ace_load_cf(&p[0].r);
            ace_cfloat_t b = ace_load_cf(&p[5].r);
            ace_store_cf(&p[0].r, ace_cadd_f32(a, b));
            ace_store_cf(&p[5].r, ace_csub_f32(a, b));
        }
        /* k = 1..4 */
        ace_cfloat_t o0, o1;
        o0 = ace_bfly2_f32(ace_load_cf(&p[1].r), ace_load_cf(&p[6].r), w1); o1 = ace_mvbfly_f32();
        ace_store_cf(&p[1].r, o0); ace_store_cf(&p[6].r, o1);
        o0 = ace_bfly2_f32(ace_load_cf(&p[2].r), ace_load_cf(&p[7].r), w2); o1 = ace_mvbfly_f32();
        ace_store_cf(&p[2].r, o0); ace_store_cf(&p[7].r, o1);
        o0 = ace_bfly2_f32(ace_load_cf(&p[3].r), ace_load_cf(&p[8].r), w3); o1 = ace_mvbfly_f32();
        ace_store_cf(&p[3].r, o0); ace_store_cf(&p[8].r, o1);
        o0 = ace_bfly2_f32(ace_load_cf(&p[4].r), ace_load_cf(&p[9].r), w4); o1 = ace_mvbfly_f32();
        ace_store_cf(&p[4].r, o0); ace_store_cf(&p[9].r, o1);
    }

    /* Stage 3: 4 x Radix-4 (m = 10, stride = 40) */
    const cf32_t *tw40 = inverse ? s_tw40_inv : s_tw40_fwd;
    for (int g = 0; g < 4; g++) {
        cf32_t *p = out + g * 40;
        /* k = 0: tw1=tw2=tw3=(1,0) */
        {
            ace_cfloat_t x0 = ace_load_cf(&p[0].r);
            ace_cfloat_t s0 = ace_load_cf(&p[10].r);
            ace_cfloat_t s1 = ace_load_cf(&p[20].r);
            ace_cfloat_t s2 = ace_load_cf(&p[30].r);
            ace_cfloat_t s5 = ace_csub_f32(x0, s1);
            ace_cfloat_t a0 = ace_cadd_f32(x0, s1);
            ace_cfloat_t s3 = ace_cadd_f32(s0, s2);
            ace_cfloat_t s4 = ace_csub_f32(s0, s2);
            ace_store_cf(&p[0].r,  ace_cadd_f32(a0, s3));
            ace_store_cf(&p[20].r, ace_csub_f32(a0, s3));
            if (inverse) {
                ace_store_cf(&p[10].r, ace_caddj_f32(s5, s4));
                ace_store_cf(&p[30].r, ace_csubj_f32(s5, s4));
            } else {
                ace_store_cf(&p[10].r, ace_csubj_f32(s5, s4));
                ace_store_cf(&p[30].r, ace_caddj_f32(s5, s4));
            }
        }
        const cf32_t *tw = tw40 + 3;
        for (int k = 1; k < 10; k++, tw += 3) {
            ace_cfloat_t x0 = ace_load_cf(&p[k].r);
            ace_cfloat_t s0 = ace_cmul_f32(ace_load_cf(&p[k + 10].r), ace_load_cf(&tw[0].r));
            ace_cfloat_t s1 = ace_cmul_f32(ace_load_cf(&p[k + 20].r), ace_load_cf(&tw[1].r));
            ace_cfloat_t s2 = ace_cmul_f32(ace_load_cf(&p[k + 30].r), ace_load_cf(&tw[2].r));
            ace_cfloat_t s5 = ace_csub_f32(x0, s1);
            ace_cfloat_t a0 = ace_cadd_f32(x0, s1);
            ace_cfloat_t s3 = ace_cadd_f32(s0, s2);
            ace_cfloat_t s4 = ace_csub_f32(s0, s2);
            ace_store_cf(&p[k].r,      ace_cadd_f32(a0, s3));
            ace_store_cf(&p[k + 20].r, ace_csub_f32(a0, s3));
            if (inverse) {
                ace_store_cf(&p[k + 10].r, ace_caddj_f32(s5, s4));
                ace_store_cf(&p[k + 30].r, ace_csubj_f32(s5, s4));
            } else {
                ace_store_cf(&p[k + 10].r, ace_csubj_f32(s5, s4));
                ace_store_cf(&p[k + 30].r, ace_caddj_f32(s5, s4));
            }
        }
    }

    /* Stage 4: 1 x Radix-4 (m = 40, stride = 160) */
    const cf32_t *tw160 = inverse ? s_tw160_inv : s_tw160_fwd;
    {
        ace_cfloat_t x0 = ace_load_cf(&out[0].r);
        ace_cfloat_t s0 = ace_load_cf(&out[40].r);
        ace_cfloat_t s1 = ace_load_cf(&out[80].r);
        ace_cfloat_t s2 = ace_load_cf(&out[120].r);
        ace_cfloat_t s5 = ace_csub_f32(x0, s1);
        ace_cfloat_t a0 = ace_cadd_f32(x0, s1);
        ace_cfloat_t s3 = ace_cadd_f32(s0, s2);
        ace_cfloat_t s4 = ace_csub_f32(s0, s2);
        ace_store_cf(&out[0].r,  ace_cadd_f32(a0, s3));
        ace_store_cf(&out[80].r, ace_csub_f32(a0, s3));
        if (inverse) {
            ace_store_cf(&out[40].r,  ace_caddj_f32(s5, s4));
            ace_store_cf(&out[120].r, ace_csubj_f32(s5, s4));
        } else {
            ace_store_cf(&out[40].r,  ace_csubj_f32(s5, s4));
            ace_store_cf(&out[120].r, ace_caddj_f32(s5, s4));
        }
    }
    const cf32_t *tw = tw160 + 3;
    if (inverse) {
        for (int k = 1; k < 40; k++, tw += 3) {
            ace_cfloat_t x0 = ace_load_cf(&out[k].r);
            ace_cfloat_t s0 = ace_cmul_f32(ace_load_cf(&out[k + 40].r),  ace_load_cf(&tw[0].r));
            ace_cfloat_t s1 = ace_cmul_f32(ace_load_cf(&out[k + 80].r),  ace_load_cf(&tw[1].r));
            ace_cfloat_t s2 = ace_cmul_f32(ace_load_cf(&out[k + 120].r), ace_load_cf(&tw[2].r));
            ace_cfloat_t s5 = ace_csub_f32(x0, s1);
            ace_cfloat_t a0 = ace_cadd_f32(x0, s1);
            ace_cfloat_t s3 = ace_cadd_f32(s0, s2);
            ace_cfloat_t s4 = ace_csub_f32(s0, s2);
            ace_store_cf(&out[k].r,       ace_cadd_f32(a0, s3));
            ace_store_cf(&out[k + 80].r,  ace_csub_f32(a0, s3));
            ace_store_cf(&out[k + 40].r,  ace_caddj_f32(s5, s4));
            ace_store_cf(&out[k + 120].r, ace_csubj_f32(s5, s4));
        }
    } else {
        for (int k = 1; k < 40; k++, tw += 3) {
            ace_cfloat_t x0 = ace_load_cf(&out[k].r);
            ace_cfloat_t s0 = ace_cmul_f32(ace_load_cf(&out[k + 40].r),  ace_load_cf(&tw[0].r));
            ace_cfloat_t s1 = ace_cmul_f32(ace_load_cf(&out[k + 80].r),  ace_load_cf(&tw[1].r));
            ace_cfloat_t s2 = ace_cmul_f32(ace_load_cf(&out[k + 120].r), ace_load_cf(&tw[2].r));
            ace_cfloat_t s5 = ace_csub_f32(x0, s1);
            ace_cfloat_t a0 = ace_cadd_f32(x0, s1);
            ace_cfloat_t s3 = ace_cadd_f32(s0, s2);
            ace_cfloat_t s4 = ace_csub_f32(s0, s2);
            ace_store_cf(&out[k].r,       ace_cadd_f32(a0, s3));
            ace_store_cf(&out[k + 80].r,  ace_csub_f32(a0, s3));
            ace_store_cf(&out[k + 40].r,  ace_csubj_f32(s5, s4));
            ace_store_cf(&out[k + 120].r, ace_caddj_f32(s5, s4));
        }
    }
}

#else /* Portable scalar float (Cortex-A7 / Cortex-M4 / RV32-base) */

static void cfft160_scalar(const cf32_t *in, cf32_t *out, int inverse)
{
    const float s1 = inverse ? S5_1 : -S5_1;
    const float s2 = inverse ? S5_2 : -S5_2;

    /* Stage 1: 32 x Radix-5 */
    for (int g = 0; g < 32; g++) {
        const cf32_t *src = in + s_base32[g];
        cf32_t *dst = out + g * 5;
        float x0r = src[0].r,   x0i = src[0].i;
        float p1r = src[32].r,  p1i = src[32].i;
        float p2r = src[64].r,  p2i = src[64].i;
        float p3r = src[96].r,  p3i = src[96].i;
        float p4r = src[128].r, p4i = src[128].i;

        float t7r  = p1r + p4r, t7i  = p1i + p4i;
        float t10r = p1r - p4r, t10i = p1i - p4i;
        float t8r  = p2r + p3r, t8i  = p2i + p3i;
        float t9r  = p2r - p3r, t9i  = p2i - p3i;

        dst[0].r = x0r + t7r + t8r;
        dst[0].i = x0i + t7i + t8i;

        float t5r = x0r + t7r * C5_1 + t8r * C5_2;
        float t5i = x0i + t7i * C5_1 + t8i * C5_2;
        float t6r =  t10i * s1 + t9i * s2;
        float t6i = -t10r * s1 - t9r * s2;
        dst[1].r = t5r - t6r; dst[1].i = t5i - t6i;
        dst[4].r = t5r + t6r; dst[4].i = t5i + t6i;

        float t11r = x0r + t7r * C5_2 + t8r * C5_1;
        float t11i = x0i + t7i * C5_2 + t8i * C5_1;
        float t12r = -t10i * s2 + t9i * s1;
        float t12i =  t10r * s2 - t9r * s1;
        dst[2].r = t11r + t12r; dst[2].i = t11i + t12i;
        dst[3].r = t11r - t12r; dst[3].i = t11i - t12i;
    }

    /* Stage 2: 16 x Radix-2 (m = 5) — fully unrolled k = 0..4 */
    const cf32_t *tw10 = inverse ? s_tw10_inv : s_tw10_fwd;
    const float w1r = tw10[1].r, w1i = tw10[1].i;
    const float w2r = tw10[2].r, w2i = tw10[2].i;
    const float w3r = tw10[3].r, w3i = tw10[3].i;
    const float w4r = tw10[4].r, w4i = tw10[4].i;
    for (int g = 0; g < 16; g++) {
        cf32_t *p = out + g * 10;
        float ar = p[0].r, ai = p[0].i, br = p[5].r, bi = p[5].i;
        p[0].r = ar + br; p[0].i = ai + bi;
        p[5].r = ar - br; p[5].i = ai - bi;
        { float xr = p[6].r, xi = p[6].i, ur = p[1].r, ui = p[1].i;
          float tr = xr * w1r - xi * w1i, ti = xr * w1i + xi * w1r;
          p[1].r = ur + tr; p[1].i = ui + ti; p[6].r = ur - tr; p[6].i = ui - ti; }
        { float xr = p[7].r, xi = p[7].i, ur = p[2].r, ui = p[2].i;
          float tr = xr * w2r - xi * w2i, ti = xr * w2i + xi * w2r;
          p[2].r = ur + tr; p[2].i = ui + ti; p[7].r = ur - tr; p[7].i = ui - ti; }
        { float xr = p[8].r, xi = p[8].i, ur = p[3].r, ui = p[3].i;
          float tr = xr * w3r - xi * w3i, ti = xr * w3i + xi * w3r;
          p[3].r = ur + tr; p[3].i = ui + ti; p[8].r = ur - tr; p[8].i = ui - ti; }
        { float xr = p[9].r, xi = p[9].i, ur = p[4].r, ui = p[4].i;
          float tr = xr * w4r - xi * w4i, ti = xr * w4i + xi * w4r;
          p[4].r = ur + tr; p[4].i = ui + ti; p[9].r = ur - tr; p[9].i = ui - ti; }
    }

    /* Stage 3: 4 x Radix-4 (m = 10) — branch-free inner loops */
    const cf32_t *tw40 = inverse ? s_tw40_inv : s_tw40_fwd;
    for (int g = 0; g < 4; g++) {
        cf32_t *p = out + g * 40;
        {
            float x0r = p[0].r,  x0i = p[0].i;
            float s0r = p[10].r, s0i = p[10].i;
            float s1r = p[20].r, s1i = p[20].i;
            float s2r = p[30].r, s2i = p[30].i;
            float s5r = x0r - s1r, s5i = x0i - s1i;
            float a0r = x0r + s1r, a0i = x0i + s1i;
            float s3r = s0r + s2r, s3i = s0i + s2i;
            float s4r = s0r - s2r, s4i = s0i - s2i;
            p[0].r  = a0r + s3r; p[0].i  = a0i + s3i;
            p[20].r = a0r - s3r; p[20].i = a0i - s3i;
            if (inverse) {
                p[10].r = s5r - s4i; p[10].i = s5i + s4r;
                p[30].r = s5r + s4i; p[30].i = s5i - s4r;
            } else {
                p[10].r = s5r + s4i; p[10].i = s5i - s4r;
                p[30].r = s5r - s4i; p[30].i = s5i + s4r;
            }
        }
        const cf32_t *tw = tw40 + 3;
        if (inverse) {
            for (int k = 1; k < 10; k++, tw += 3) {
                float x0r = p[k].r,      x0i = p[k].i;
                float a1r = p[k + 10].r, a1i = p[k + 10].i;
                float a2r = p[k + 20].r, a2i = p[k + 20].i;
                float a3r = p[k + 30].r, a3i = p[k + 30].i;
                float s0r = a1r * tw[0].r - a1i * tw[0].i, s0i = a1r * tw[0].i + a1i * tw[0].r;
                float s1r = a2r * tw[1].r - a2i * tw[1].i, s1i = a2r * tw[1].i + a2i * tw[1].r;
                float s2r = a3r * tw[2].r - a3i * tw[2].i, s2i = a3r * tw[2].i + a3i * tw[2].r;
                float s5r = x0r - s1r, s5i = x0i - s1i;
                float a0r = x0r + s1r, a0i = x0i + s1i;
                float s3r = s0r + s2r, s3i = s0i + s2i;
                float s4r = s0r - s2r, s4i = s0i - s2i;
                p[k].r      = a0r + s3r; p[k].i      = a0i + s3i;
                p[k + 20].r = a0r - s3r; p[k + 20].i = a0i - s3i;
                p[k + 10].r = s5r - s4i; p[k + 10].i = s5i + s4r;
                p[k + 30].r = s5r + s4i; p[k + 30].i = s5i - s4r;
            }
        } else {
            for (int k = 1; k < 10; k++, tw += 3) {
                float x0r = p[k].r,      x0i = p[k].i;
                float a1r = p[k + 10].r, a1i = p[k + 10].i;
                float a2r = p[k + 20].r, a2i = p[k + 20].i;
                float a3r = p[k + 30].r, a3i = p[k + 30].i;
                float s0r = a1r * tw[0].r - a1i * tw[0].i, s0i = a1r * tw[0].i + a1i * tw[0].r;
                float s1r = a2r * tw[1].r - a2i * tw[1].i, s1i = a2r * tw[1].i + a2i * tw[1].r;
                float s2r = a3r * tw[2].r - a3i * tw[2].i, s2i = a3r * tw[2].i + a3i * tw[2].r;
                float s5r = x0r - s1r, s5i = x0i - s1i;
                float a0r = x0r + s1r, a0i = x0i + s1i;
                float s3r = s0r + s2r, s3i = s0i + s2i;
                float s4r = s0r - s2r, s4i = s0i - s2i;
                p[k].r      = a0r + s3r; p[k].i      = a0i + s3i;
                p[k + 20].r = a0r - s3r; p[k + 20].i = a0i - s3i;
                p[k + 10].r = s5r + s4i; p[k + 10].i = s5i - s4r;
                p[k + 30].r = s5r - s4i; p[k + 30].i = s5i + s4r;
            }
        }
    }

    /* Stage 4: 1 x Radix-4 (m = 40) — branch-free inner loops */
    const cf32_t *tw160 = inverse ? s_tw160_inv : s_tw160_fwd;
    {
        float x0r = out[0].r,   x0i = out[0].i;
        float s0r = out[40].r,  s0i = out[40].i;
        float s1r = out[80].r,  s1i = out[80].i;
        float s2r = out[120].r, s2i = out[120].i;
        float s5r = x0r - s1r, s5i = x0i - s1i;
        float a0r = x0r + s1r, a0i = x0i + s1i;
        float s3r = s0r + s2r, s3i = s0i + s2i;
        float s4r = s0r - s2r, s4i = s0i - s2i;
        out[0].r  = a0r + s3r; out[0].i  = a0i + s3i;
        out[80].r = a0r - s3r; out[80].i = a0i - s3i;
        if (inverse) {
            out[40].r  = s5r - s4i; out[40].i  = s5i + s4r;
            out[120].r = s5r + s4i; out[120].i = s5i - s4r;
        } else {
            out[40].r  = s5r + s4i; out[40].i  = s5i - s4r;
            out[120].r = s5r - s4i; out[120].i = s5i + s4r;
        }
    }
    const cf32_t *tw = tw160 + 3;
    if (inverse) {
        for (int k = 1; k < 40; k++, tw += 3) {
            float x0r = out[k].r,       x0i = out[k].i;
            float a1r = out[k + 40].r,  a1i = out[k + 40].i;
            float a2r = out[k + 80].r,  a2i = out[k + 80].i;
            float a3r = out[k + 120].r, a3i = out[k + 120].i;
            float s0r = a1r * tw[0].r - a1i * tw[0].i, s0i = a1r * tw[0].i + a1i * tw[0].r;
            float s1r = a2r * tw[1].r - a2i * tw[1].i, s1i = a2r * tw[1].i + a2i * tw[1].r;
            float s2r = a3r * tw[2].r - a3i * tw[2].i, s2i = a3r * tw[2].i + a3i * tw[2].r;
            float s5r = x0r - s1r, s5i = x0i - s1i;
            float a0r = x0r + s1r, a0i = x0i + s1i;
            float s3r = s0r + s2r, s3i = s0i + s2i;
            float s4r = s0r - s2r, s4i = s0i - s2i;
            out[k].r       = a0r + s3r; out[k].i       = a0i + s3i;
            out[k + 80].r  = a0r - s3r; out[k + 80].i  = a0i - s3i;
            out[k + 40].r  = s5r - s4i; out[k + 40].i  = s5i + s4r;
            out[k + 120].r = s5r + s4i; out[k + 120].i = s5i - s4r;
        }
    } else {
        for (int k = 1; k < 40; k++, tw += 3) {
            float x0r = out[k].r,       x0i = out[k].i;
            float a1r = out[k + 40].r,  a1i = out[k + 40].i;
            float a2r = out[k + 80].r,  a2i = out[k + 80].i;
            float a3r = out[k + 120].r, a3i = out[k + 120].i;
            float s0r = a1r * tw[0].r - a1i * tw[0].i, s0i = a1r * tw[0].i + a1i * tw[0].r;
            float s1r = a2r * tw[1].r - a2i * tw[1].i, s1i = a2r * tw[1].i + a2i * tw[1].r;
            float s2r = a3r * tw[2].r - a3i * tw[2].i, s2i = a3r * tw[2].i + a3i * tw[2].r;
            float s5r = x0r - s1r, s5i = x0i - s1i;
            float a0r = x0r + s1r, a0i = x0i + s1i;
            float s3r = s0r + s2r, s3i = s0i + s2i;
            float s4r = s0r - s2r, s4i = s0i - s2i;
            out[k].r       = a0r + s3r; out[k].i       = a0i + s3i;
            out[k + 80].r  = a0r - s3r; out[k + 80].i  = a0i - s3i;
            out[k + 40].r  = s5r + s4i; out[k + 40].i  = s5i - s4r;
            out[k + 120].r = s5r - s4i; out[k + 120].i = s5i + s4r;
        }
    }
}

#endif /* RV32_ACE */

void spx_fft320_fast(const float *in, float *out)
{
    cf32_t tmp[160];
    if (!s_tw_init) fft320_init_tables();

#if defined(__riscv) && defined(RV32_ACE)
    cfft160_ace((const cf32_t *)in, tmp, 0);
#else
    cfft160_scalar((const cf32_t *)in, tmp, 0);
#endif

    /* Fused real-FFT unpack + 1/320 scaling (matches kiss_fftr2 + out[i] *= 1/320) */
    const float invN  = 1.0f / 320.0f;
    const float hinvN = 0.5f / 320.0f;
    out[0]   = (tmp[0].r + tmp[0].i) * invN;
    out[319] = (tmp[0].r - tmp[0].i) * invN;

    {
        const cf32_t * restrict pa = tmp + 1;
        const cf32_t * restrict pb = tmp + 159;
        const cf32_t * restrict tw = s_super_fwd + 1;
        float * restrict oa = out + 1;
        float * restrict ob = out + 317;
        for (int k = 79; k > 0; k--, pa++, pb--, tw++, oa += 2, ob -= 2) {
            float ar = pa->r, ai = pa->i;
            float br = pb->r, bi = pb->i;
            float f1r = (ar + br) * hinvN, f1i = (ai - bi) * hinvN;
            float f2r = ar - br, f2i = ai + bi;
            float wr = tw->r, wi = tw->i;
            float twr = f2r * wr - f2i * wi;
            float twi = f2r * wi + f2i * wr;
            oa[0] = f1r + twr; oa[1] = f1i + twi;
            ob[0] = f1r - twr; ob[1] = twi - f1i;
        }
    }
    /* k = 80 (self-conjugate bin, super_twiddles[80] = -1) */
    out[159] =  tmp[80].r * invN;
    out[160] = -tmp[80].i * invN;
}

void spx_ifft320_fast(const float *in, float *out)
{
    cf32_t tmp[160];
    if (!s_tw_init) fft320_init_tables();

    tmp[0].r = in[0] + in[319];
    tmp[0].i = in[0] - in[319];

    {
        const float * restrict ia = in + 1;
        const float * restrict ib = in + 317;
        const cf32_t * restrict tw = s_super_inv + 1;
        cf32_t * restrict pa = tmp + 1;
        cf32_t * restrict pb = tmp + 159;
        for (int k = 79; k > 0; k--, ia += 2, ib -= 2, tw++, pa++, pb--) {
            float ar = ia[0], ai = ia[1];
            float br = ib[0], bi = -ib[1];
            float fekr = ar + br, feki = ai + bi;
            float f2r  = ar - br, f2i  = ai - bi;
            float wr = tw->r, wi = tw->i;
            float fokr = f2r * wr - f2i * wi;
            float foki = f2r * wi + f2i * wr;
            pa->r = fekr + fokr; pa->i = feki + foki;
            pb->r = fekr - fokr; pb->i = foki - feki;
        }
    }
    /* k = 80 */
    tmp[80].r =  2.0f * in[159];
    tmp[80].i = -2.0f * in[160];

#if defined(__riscv) && defined(RV32_ACE)
    cfft160_ace(tmp, (cf32_t *)out, 1);
#else
    cfft160_scalar(tmp, (cf32_t *)out, 1);
#endif
}

#endif /* !FIXED_POINT */
