/*
 * CMSIS-DSP accelerated 320-pt & 160-pt complex FFT for SpeexDSP on Cortex-M4
 * Uses official ARM CMSIS-DSP arm_cfft_f32 (len64 / len32) + Cooley-Tukey radix-5 combine
 * so SpeexDSP's native 20 ms framing (640-pt @ 16 kHz, 320-pt @ 8 kHz) gets full CMSIS-DSP
 * acceleration with zero framing changes.
 */
#if defined(USE_CMSIS_DSP) && !defined(FIXED_POINT)

#include "_kiss_fft_guts.h"
#include "arm_math.h"
#include "arm_const_structs.h"

/* Scratch buffer for 5 x 64-pt complex sub-FFTs (2560 B BSS, avoids stack bloat on MCU) */
static float s_cmsis_subbuf[5][64 * 2];

int kiss_fft_cmsis_run(const kiss_fft_cfg st, const kiss_fft_cpx *fin, kiss_fft_cpx *fout)
{
    const int nfft = st->nfft;
    const arm_cfft_instance_f32 *cfft;
    int M;

    if (nfft == 320) {
        M = 64;
        cfft = &arm_cfft_sR_f32_len64;
    } else if (nfft == 160) {
        M = 32;
        cfft = &arm_cfft_sR_f32_len32;
    } else {
        return 0;
    }

    /* 1. Deinterleave fin[5*r + p] -> s_cmsis_subbuf[p][2*r .. 2*r+1] */
    float *b0 = s_cmsis_subbuf[0];
    float *b1 = s_cmsis_subbuf[1];
    float *b2 = s_cmsis_subbuf[2];
    float *b3 = s_cmsis_subbuf[3];
    float *b4 = s_cmsis_subbuf[4];
    const kiss_fft_cpx *src = fin;

    for (int r = 0; r < M; r++) {
        b0[2 * r]     = src[0].r;  b0[2 * r + 1] = src[0].i;
        b1[2 * r]     = src[1].r;  b1[2 * r + 1] = src[1].i;
        b2[2 * r]     = src[2].r;  b2[2 * r + 1] = src[2].i;
        b3[2 * r]     = src[3].r;  b3[2 * r + 1] = src[3].i;
        b4[2 * r]     = src[4].r;  b4[2 * r + 1] = src[4].i;
        src += 5;
    }

    /* 2. Run 5 x M-pt CMSIS-DSP radix-8/4 CFFT */
    const uint8_t inv = (uint8_t)(st->inverse ? 1u : 0u);
    arm_cfft_f32(cfft, b0, inv, 1u);
    arm_cfft_f32(cfft, b1, inv, 1u);
    arm_cfft_f32(cfft, b2, inv, 1u);
    arm_cfft_f32(cfft, b3, inv, 1u);
    arm_cfft_f32(cfft, b4, inv, 1u);

    /* 3. Twiddle multiply + radix-5 butterfly combine.
     * Note: CMSIS-DSP inverse CFFT scales by 1/M, whereas kiss_fft inverse is unscaled. */
    const float scale = inv ? (float)M : 1.0f;
    const kiss_fft_cpx *tw = st->twiddles;
    const float yar = tw[M].r;
    const float yai = tw[M].i;
    const float ybr = tw[2 * M].r;
    const float ybi = tw[2 * M].i;

    kiss_fft_cpx *o0 = fout;
    kiss_fft_cpx *o1 = fout + M;
    kiss_fft_cpx *o2 = fout + 2 * M;
    kiss_fft_cpx *o3 = fout + 3 * M;
    kiss_fft_cpx *o4 = fout + 4 * M;

    for (int k = 0; k < M; k++) {
        float x0r = b0[2 * k] * scale;
        float x0i = b0[2 * k + 1] * scale;

        /* Multiply sub-FFT p=1..4 by W_N^{p*k} * scale */
        float w1r = tw[k].r * scale,     w1i = tw[k].i * scale;
        float r1  = b1[2 * k],           i1  = b1[2 * k + 1];
        float x1r = r1 * w1r - i1 * w1i;
        float x1i = r1 * w1i + i1 * w1r;

        float w2r = tw[2 * k].r * scale, w2i = tw[2 * k].i * scale;
        float r2  = b2[2 * k],           i2  = b2[2 * k + 1];
        float x2r = r2 * w2r - i2 * w2i;
        float x2i = r2 * w2i + i2 * w2r;

        float w3r = tw[3 * k].r * scale, w3i = tw[3 * k].i * scale;
        float r3  = b3[2 * k],           i3  = b3[2 * k + 1];
        float x3r = r3 * w3r - i3 * w3i;
        float x3i = r3 * w3i + i3 * w3r;

        float w4r = tw[4 * k].r * scale, w4i = tw[4 * k].i * scale;
        float r4  = b4[2 * k],           i4  = b4[2 * k + 1];
        float x4r = r4 * w4r - i4 * w4i;
        float x4i = r4 * w4i + i4 * w4r;

        /* Radix-5 butterfly */
        float t1r = x1r + x4r, t1i = x1i + x4i;
        float t4r = x1r - x4r, t4i = x1i - x4i;
        float t2r = x2r + x3r, t2i = x2i + x3i;
        float t3r = x2r - x3r, t3i = x2i - x3i;

        o0[k].r = x0r + t1r + t2r;
        o0[k].i = x0i + t1i + t2i;

        float m1r = x0r + t1r * yar + t2r * ybr;
        float m1i = x0i + t1i * yar + t2i * ybr;
        float n1r = -(t4i * yai + t3i * ybi);
        float n1i =   t4r * yai + t3r * ybi;
        o1[k].r = m1r + n1r;
        o1[k].i = m1i + n1i;
        o4[k].r = m1r - n1r;
        o4[k].i = m1i - n1i;

        float m2r = x0r + t1r * ybr + t2r * yar;
        float m2i = x0i + t1i * ybr + t2i * yar;
        float n2r = t3i * yai - t4i * ybi;
        float n2i = t4r * ybi - t3r * yai;
        o2[k].r = m2r + n2r;
        o2[k].i = m2i + n2i;
        o3[k].r = m2r - n2r;
        o3[k].i = m2i - n2i;
    }

    return 1;
}

#endif /* USE_CMSIS_DSP && !FIXED_POINT */
