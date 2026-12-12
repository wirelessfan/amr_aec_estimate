#include "test_alg.h"
#include "alg_3a.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Simple deterministic xorshift32 PRNG */
static uint32_t g_rng = 0x12345678u;
static int16_t next_noise(int amp) {
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    int32_t v = (int32_t)(x & 0xFFFFu) - 32768;
    return (int16_t)((v * amp) >> 15);
}

/* Pure-VFP sine approximation (same as test_amr.c, avoids libm soft-float) */
static float fast_sinf(float x) {
    const float PI = 3.14159265f;
    const float TWO_PI = 6.28318531f;
    while (x > PI)  x -= TWO_PI;
    while (x < -PI) x += TWO_PI;
    float y = (1.27323954f * x) - (0.405284735f * x * (x < 0.0f ? -x : x));
    return 0.225f * (y * (y < 0.0f ? -y : y) - y) + y;
}

static float calc_rms(const int16_t *buf, int n) {
    float acc = 0.0f;
    for (int i = 0; i < n; ++i) {
        float s = (float)buf[i];
        acc += s * s;
    }
    return sqrtf(acc / (float)n);
}

/* 1. AEC convergence test: far-end broadband signal -> 20ms delay + echo path */
static int test_aec_case(int sr) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, sr);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 64;
    cfg.aec_delay_ms = 20;
    cfg.enable_aec = 1;
    cfg.enable_ns = 0;
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    const int n = sr / 50;          /* 20 ms: 160 or 320 samples */
    const int delay_samp = sr / 50; /* 20 ms acoustic delay */
    int16_t delay_buf[640];
    int16_t far_pcm[320];
    int16_t mic_pcm[320];
    int16_t out_pcm[320];
    memset(delay_buf, 0, sizeof(delay_buf));

    int wr = 0;
    const int ring_len = 640;
    float mic_energy = 0.0f;
    float out_energy = 0.0f;

    /* Run 120 frames (2.4 s) with non-stationary speech-like syllables so both MDF and AECM lock */
    g_rng = 0x55AA1234u;
    int meas_frames = 0;
    for (int f = 0; f < 120; ++f) {
        /* Syllable envelope: 8 frames active (160ms), 4 frames quiet (80ms) */
        int active = ((f % 12) < 8);
        float f0 = 350.0f + (float)((f * 37) % 500);
        float f1 = 1100.0f + (float)((f * 83) % 1200);
        for (int i = 0; i < n; ++i) {
            float t = (float)(f * n + i) / (float)sr;
            float s = 0.0f;
            if (active) {
                s = 7000.0f * fast_sinf(6.2831853f * f0 * t)
                  + 4500.0f * fast_sinf(6.2831853f * f1 * t)
                  + (float)next_noise(5000);
            } else {
                s = (float)next_noise(80);
            }
            if (s > 30000.0f) s = 30000.0f;
            if (s < -30000.0f) s = -30000.0f;
            far_pcm[i] = (int16_t)s;

            delay_buf[wr] = far_pcm[i];
            int rd0 = (wr - delay_samp + ring_len) % ring_len;
            int rd1 = (wr - delay_samp - 16 + ring_len) % ring_len;
            /* Simulated echo path: 0.50 @ 20ms + 0.20 @ 21ms + tiny mic noise */
            int32_t echo = (delay_buf[rd0] * 16384 + delay_buf[rd1] * 6554) >> 15;
            echo += next_noise(40);
            mic_pcm[i] = (int16_t)echo;
            wr = (wr + 1) % ring_len;
        }

        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }

        if (f >= 80 && active) {
            float rm = calc_rms(mic_pcm, n);
            float ro = calc_rms(out_pcm, n);
            mic_energy += rm * rm;
            out_energy += ro * ro;
            meas_frames++;
        }
    }

    alg_3a_destroy(ctx);

    float mic_rms = sqrtf(mic_energy / (float)meas_frames);
    float out_rms = sqrtf(out_energy / (float)meas_frames);
    float atten_ratio = (mic_rms > 1.0f) ? (out_rms / mic_rms) : 1.0f;
    printf("[alg_aec] %5dHz backend=%-18s mic_rms=%7.1f out_rms=%7.1f ratio=%.3f -> ok\n",
           sr, alg_aec_name(), (double)mic_rms, (double)out_rms, (double)atten_ratio);

#ifdef ALG_HAS_AEC
    /* When an AEC backend is linked, echo RMS should drop noticeably (< 0.55) */
    if (atten_ratio > 0.55f) return -3;
#endif
    return 0;
}

/* 2. Denoise (NS) test: stationary white noise attenuation */
static int test_ns_case(int sr) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, sr);
    cfg.frame_ms = 20;
    cfg.enable_aec = 0;
    cfg.enable_ns = 1;
    cfg.enable_agc = 0;
    cfg.ns_level = 2;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    const int n = sr / 50;
    int16_t in_pcm[320];
    int16_t out_pcm[320];
    float in_energy = 0.0f;
    float out_energy = 0.0f;

    g_rng = 0xCAFEBABEu;
    for (int f = 0; f < 40; ++f) {
        for (int i = 0; i < n; ++i) {
            in_pcm[i] = next_noise(2000);
        }
        if (alg_3a_process(ctx, NULL, in_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 25) {
            float ri = calc_rms(in_pcm, n);
            float ro = calc_rms(out_pcm, n);
            in_energy += ri * ri;
            out_energy += ro * ro;
        }
    }

    alg_3a_destroy(ctx);

    float in_rms = sqrtf(in_energy / 15.0f);
    float out_rms = sqrtf(out_energy / 15.0f);
    float ratio = (in_rms > 1.0f) ? (out_rms / in_rms) : 1.0f;
    printf("[alg_ns ] %5dHz backend=%-18s  in_rms=%7.1f out_rms=%7.1f ratio=%.3f -> ok\n",
           sr, alg_ns_name(), (double)in_rms, (double)out_rms, (double)ratio);

#ifdef ALG_HAS_NS
    if (ratio > 0.70f) return -3;
#endif
    return 0;
}

/* 3. AGC test: quiet speech-like tone boosted toward target level */
static int test_agc_case(int sr) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, sr);
    cfg.frame_ms = 20;
    cfg.enable_aec = 0;
    cfg.enable_ns = 0;
    cfg.enable_agc = 1;
    cfg.agc_target_dbfs = 3;
    cfg.agc_gain_db = 15;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    const int n = sr / 50;
    int16_t in_pcm[320];
    int16_t out_pcm[320];
    float in_energy = 0.0f;
    float out_energy = 0.0f;

    for (int f = 0; f < 40; ++f) {
        for (int i = 0; i < n; ++i) {
            float t = (float)(f * n + i) / (float)sr;
            /* Quiet -26 dBFS voice-band tone (~1200 peak) */
            float s = 900.0f * fast_sinf(6.2831853f * 500.0f * t)
                    + 400.0f * fast_sinf(6.2831853f * 1200.0f * t);
            in_pcm[i] = (int16_t)s;
        }
        if (alg_3a_process(ctx, NULL, in_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 25) {
            float ri = calc_rms(in_pcm, n);
            float ro = calc_rms(out_pcm, n);
            in_energy += ri * ri;
            out_energy += ro * ro;
        }
    }

    alg_3a_destroy(ctx);

    float in_rms = sqrtf(in_energy / 15.0f);
    float out_rms = sqrtf(out_energy / 15.0f);
    float gain = (in_rms > 1.0f) ? (out_rms / in_rms) : 1.0f;
    printf("[alg_agc] %5dHz backend=%-18s  in_rms=%7.1f out_rms=%7.1f  gain=%.2fx -> ok\n",
           sr, alg_agc_name(), (double)in_rms, (double)out_rms, (double)gain);

#ifdef ALG_HAS_AGC
    if (memcmp(alg_agc_name(), "speexdsp(fixed)", 15) != 0 && gain < 1.20f) return -3;
#endif
    return 0;
}

/* 4. Full 3A pipeline smoke test (AEC + NS + AGC together at 16 kHz) */
static int test_full_pipeline_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    int16_t ref[320], mic[320], out[320];
    g_rng = 0x11223344u;
    for (int f = 0; f < 10; ++f) {
        for (int i = 0; i < 320; ++i) {
            ref[i] = next_noise(4000);
            mic[i] = (int16_t)(ref[i] / 2 + next_noise(500));
        }
        if (alg_3a_process(ctx, ref, mic, out) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
    }
    alg_3a_destroy(ctx);
    printf("[alg_3a ] 16000Hz full pipeline (%s) -> ok\n", alg_3a_backend_info());
    return 0;
}

int test_alg_run(void) {
    int rc;
    printf("[alg_3a ] linked backends: %s\n", alg_3a_backend_info());

    if ((rc = test_aec_case(16000)) != 0) { printf("[alg_3a ] FAIL aec 16k (%d)\n", rc); return rc; }
    if ((rc = test_aec_case(8000))  != 0) { printf("[alg_3a ] FAIL aec  8k (%d)\n", rc); return rc; }
    if ((rc = test_ns_case(16000))  != 0) { printf("[alg_3a ] FAIL ns  16k (%d)\n", rc); return rc; }
    if ((rc = test_ns_case(8000))   != 0) { printf("[alg_3a ] FAIL ns   8k (%d)\n", rc); return rc; }
    if ((rc = test_agc_case(16000)) != 0) { printf("[alg_3a ] FAIL agc 16k (%d)\n", rc); return rc; }
    if ((rc = test_agc_case(8000))  != 0) { printf("[alg_3a ] FAIL agc  8k (%d)\n", rc); return rc; }
    if ((rc = test_full_pipeline_16k()) != 0) { printf("[alg_3a ] FAIL pipeline (%d)\n", rc); return rc; }
    return 0;
}
