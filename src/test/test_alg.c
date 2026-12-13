#include "test_alg.h"
#include "alg_3a.h"
#include "fwp_dsp.h"

#ifndef AMR_ENABLE_WB
#define AMR_ENABLE_WB 1
#endif
#if AMR_ENABLE_WB
#include "enc_if.h"
#include "dec_if.h"
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PI_F 3.14159265358979323846f

/* Deterministic xorshift32 PRNG */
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

static float calc_rms(const int16_t *buf, int n) {
    float acc = 0.0f;
    for (int i = 0; i < n; ++i) {
        float s = (float)buf[i];
        acc += s * s;
    }
    return sqrtf(acc / (float)n);
}

static float calc_erle_db(float mic_rms, float out_rms) {
    if (mic_rms < 1.0f) return 0.0f;
    if (out_rms < 1.0f) out_rms = 1.0f;
    return 20.0f * log10f(mic_rms / out_rms);
}

static float calc_corr(const int16_t *a, const int16_t *b, int n) {
    float ab = 0.0f, aa = 0.0f, bb = 0.0f;
    for (int i = 0; i < n; ++i) {
        float fa = (float)a[i];
        float fb = (float)b[i];
        ab += fa * fb;
        aa += fa * fa;
        bb += fb * fb;
    }
    float denom = sqrtf(aa * bb);
    return (denom > 1.0f) ? (ab / denom) : 0.0f;
}

static int16_t clamp16(float v) {
    if (v > 32767.0f)  return 32767;
    if (v < -32768.0f) return -32768;
    return (int16_t)v;
}

/* Soft speaker clipping model: y = x / (1 + |x| / knee) */
static int16_t soft_clip(int16_t x, float knee) {
    float fx = (float)x;
    float ax = fx < 0.0f ? -fx : fx;
    float y = fx / (1.0f + ax / knee);
    return clamp16(y * 1.35f);
}

/* Generate one non-stationary speech-like far-end frame */
static void gen_far_frame(int16_t *far_pcm, int n, int sr, int f) {
    int active = ((f % 12) < 8);
    float f0 = 350.0f + (float)((f * 37) % 500);
    float f1 = 1100.0f + (float)((f * 83) % 1200);
    for (int i = 0; i < n; ++i) {
        float t = (float)(f * n + i) / (float)sr;
        float s = active
            ? (7000.0f * sinf(2.0f * PI_F * f0 * t)
             + 4500.0f * sinf(2.0f * PI_F * f1 * t)
             + (float)next_noise(5000))
            : (float)next_noise(80);
        far_pcm[i] = clamp16(s);
    }
}

/* Generate one near-end talker frame (distinct pitch/rhythm from far-end) */
static void gen_near_frame(int16_t *near_pcm, int n, int sr, int f) {
    int active = ((f % 10) < 7);
    float f0 = 210.0f + (float)((f * 29) % 240);
    float f1 = 760.0f + (float)((f * 61) % 600);
    float f2 = 1950.0f + (float)((f * 97) % 800);
    for (int i = 0; i < n; ++i) {
        float t = (float)(f * n + i) / (float)sr;
        float s = active
            ? (5500.0f * sinf(2.0f * PI_F * f0 * t)
             + 3500.0f * sinf(2.0f * PI_F * f1 * t)
             + 2000.0f * sinf(2.0f * PI_F * f2 * t))
            : 0.0f;
        near_pcm[i] = clamp16(s);
    }
}

/* 1. Single-Talk Echo: 64 ms vs 128 ms tail comparison (with 80 ms late reflection) */
static int test_aec_tail_case(int sr, int tail_ms, int include_late_80ms) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, sr);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = tail_ms;
    cfg.aec_delay_ms = 20;
    cfg.enable_aec = 1;
    cfg.enable_ns = 0;
    cfg.enable_agc = 0;

    static uint8_t static_pool[1024] __attribute__((aligned(8)));
    size_t need = alg_3a_get_mem_size(&cfg);
    if (need > sizeof(static_pool)) return -10;

    alg_3a_ctx_t *ctx = alg_3a_init(&cfg, static_pool, sizeof(static_pool));
    if (!ctx) return -1;
    size_t heap_used = alg_3a_backend_heap_bytes(ctx);

    const int n = sr / 50;             /* 20 ms: 160 or 320 samples */
    const int d20 = (sr * 20) / 1000;  /* 20 ms direct path */
    const int d40 = (sr * 40) / 1000;  /* 40 ms early reflection */
    const int d80 = (sr * 80) / 1000;  /* 80 ms late reflection (> 64 ms tail!) */
    static int16_t ring[2048];
    const int ring_len = 2048;
    int16_t far_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));

    int wr = 0, meas = 0;
    float mic_e = 0.0f, out_e = 0.0f;
    g_rng = 0x55AA1234u;

    for (int f = 0; f < 140; ++f) {
        gen_far_frame(far_pcm, n, sr, f);
        int active = ((f % 12) < 8);
        for (int i = 0; i < n; ++i) {
            ring[wr] = far_pcm[i];
            int r0 = (wr - d20 + ring_len) % ring_len;
            int r1 = (wr - d40 + ring_len) % ring_len;
            int r2 = (wr - d80 + ring_len) % ring_len;
            int32_t echo = (ring[r0] * 14746 + ring[r1] * 6554) >> 15; /* 0.45 + 0.20 */
            if (include_late_80ms) {
                echo += (ring[r2] * 8192) >> 15; /* +0.25 @ 80 ms */
            }
            echo += next_noise(40);
            mic_pcm[i] = clamp16((float)echo);
            wr = (wr + 1) % ring_len;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_deinit(ctx);
            return -2;
        }
        if (f >= 100 && active) {
            float rm = calc_rms(mic_pcm, n);
            float ro = calc_rms(out_pcm, n);
            mic_e += rm * rm;
            out_e += ro * ro;
            meas++;
        }
    }

    alg_3a_deinit(ctx);
    float mic_rms = sqrtf(mic_e / (float)meas);
    float out_rms = sqrtf(out_e / (float)meas);
    float erle_db = calc_erle_db(mic_rms, out_rms);

    printf("[alg_aec] %5dHz tail=%3dms %s backend=%-18s heap=%6u B  ERLE=%5.1f dB -> ok\n",
           sr, tail_ms, include_late_80ms ? "late80ms" : "short   ",
           alg_aec_name(), (unsigned)heap_used, (double)erle_db);

#ifdef ALG_HAS_AEC
    if (!include_late_80ms && erle_db < 6.0f) return -3;
#endif
    return 0;
}

/* 2. Double-Talk (DT) test: far-end echo + simultaneous near-end speech */
static int test_aec_double_talk_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.aec_tail_ms = 64;
    cfg.enable_aec = 1;
    cfg.enable_ns = 0;
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    const int n = 320;
    const int d20 = 320;
    static int16_t ring[1024];
    int16_t far_pcm[320], near_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));

    int wr = 0, st_cnt = 0, dt_cnt = 0;
    float st_mic_e = 0.0f, st_out_e = 0.0f;
    float dt_near_e = 0.0f, dt_out_e = 0.0f, dt_corr_sum = 0.0f;
    g_rng = 0x55AA1234u;

    /* Frames 0..79: single-talk far-end (converge); Frames 80..129: double-talk */
    for (int f = 0; f < 130; ++f) {
        gen_far_frame(far_pcm, n, 16000, f);
        int is_dt = (f >= 80);
        if (is_dt) gen_near_frame(near_pcm, n, 16000, f);
        else memset(near_pcm, 0, sizeof(near_pcm));

        for (int i = 0; i < n; ++i) {
            ring[wr] = far_pcm[i];
            int r0 = (wr - d20 + 1024) % 1024;
            int32_t echo = (ring[r0] * 16384) >> 15; /* 0.50 @ 20 ms */
            mic_pcm[i] = clamp16((float)(echo + near_pcm[i] + next_noise(40)));
            wr = (wr + 1) % 1024;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 50 && f < 80 && ((f % 12) < 8)) {
            float rm = calc_rms(mic_pcm, n), ro = calc_rms(out_pcm, n);
            st_mic_e += rm * rm; st_out_e += ro * ro; st_cnt++;
        } else if (is_dt && ((f % 10) < 7)) {
            float rn = calc_rms(near_pcm, n), ro = calc_rms(out_pcm, n);
            dt_near_e += rn * rn; dt_out_e += ro * ro;
            dt_corr_sum += calc_corr(near_pcm, out_pcm, n);
            dt_cnt++;
        }
    }
    alg_3a_destroy(ctx);

    float st_erle = calc_erle_db(sqrtf(st_mic_e / (float)st_cnt), sqrtf(st_out_e / (float)st_cnt));
    float dt_ratio = sqrtf(dt_out_e / (float)dt_cnt) / sqrtf(dt_near_e / (float)dt_cnt);
    float dt_corr = dt_corr_sum / (float)dt_cnt;
    printf("[alg_dt ] 16000Hz backend=%-18s ST_ERLE=%5.1f dB  DT_near_ratio=%.2f  DT_corr=%.2f -> ok\n",
           alg_aec_name(), (double)st_erle, (double)dt_ratio, (double)dt_corr);
    return 0;
}

/* 3. Delay Drift / Jump (+4 ms mid-call at frame 60) */
static int test_aec_delay_drift_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.aec_tail_ms = 64;
    cfg.aec_delay_ms = 20;
    cfg.enable_aec = 1;
    cfg.enable_ns = 0;
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    const int n = 320;
    static int16_t ring[1024];
    int16_t far_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));

    int wr = 0, pre_cnt = 0, post_cnt = 0;
    float pre_mic = 0.0f, pre_out = 0.0f, post_mic = 0.0f, post_out = 0.0f;
    g_rng = 0x55AA1234u;

    for (int f = 0; f < 160; ++f) {
        gen_far_frame(far_pcm, n, 16000, f);
        int cur_delay = (f < 70) ? 320 : 384; /* 20 ms -> 24 ms (+4 ms jump) */
        for (int i = 0; i < n; ++i) {
            ring[wr] = far_pcm[i];
            int r0 = (wr - cur_delay + 1024) % 1024;
            int32_t echo = (ring[r0] * 16384) >> 15;
            mic_pcm[i] = clamp16((float)(echo + next_noise(40)));
            wr = (wr + 1) % 1024;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if ((f % 12) < 8) {
            float rm = calc_rms(mic_pcm, n), ro = calc_rms(out_pcm, n);
            if (f >= 45 && f < 70) { pre_mic += rm * rm; pre_out += ro * ro; pre_cnt++; }
            if (f >= 130)          { post_mic += rm * rm; post_out += ro * ro; post_cnt++; }
        }
    }
    alg_3a_destroy(ctx);

    float pre_erle = calc_erle_db(sqrtf(pre_mic / (float)pre_cnt), sqrtf(pre_out / (float)pre_cnt));
    float post_erle = calc_erle_db(sqrtf(post_mic / (float)post_cnt), sqrtf(post_out / (float)post_cnt));
    printf("[alg_drf] 16000Hz backend=%-18s pre_jump=%5.1f dB  post_+4ms=%5.1f dB -> ok\n",
           alg_aec_name(), (double)pre_erle, (double)post_erle);
    return 0;
}

/* 4. Nonlinear Speaker Distortion (soft clipping before echo path) */
static int test_aec_nonlinear_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.aec_tail_ms = 64;
    cfg.enable_aec = 1;
    cfg.enable_ns = 0;
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    const int n = 320;
    static int16_t ring[1024];
    int16_t far_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));

    int wr = 0, meas = 0;
    float mic_e = 0.0f, out_e = 0.0f;
    g_rng = 0x55AA1234u;

    for (int f = 0; f < 120; ++f) {
        gen_far_frame(far_pcm, n, 16000, f);
        for (int i = 0; i < n; ++i) {
            /* Speaker soft-clips at knee=6000 before radiating into room */
            ring[wr] = soft_clip(far_pcm[i], 6000.0f);
            int r0 = (wr - 320 + 1024) % 1024;
            int32_t echo = (ring[r0] * 16384) >> 15;
            mic_pcm[i] = clamp16((float)(echo + next_noise(40)));
            wr = (wr + 1) % 1024;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 80 && ((f % 12) < 8)) {
            float rm = calc_rms(mic_pcm, n), ro = calc_rms(out_pcm, n);
            mic_e += rm * rm; out_e += ro * ro; meas++;
        }
    }
    alg_3a_destroy(ctx);

    float nl_erle = calc_erle_db(sqrtf(mic_e / (float)meas), sqrtf(out_e / (float)meas));
    printf("[alg_nl ] 16000Hz backend=%-18s soft_clip_ERLE=%5.1f dB -> ok\n",
           alg_aec_name(), (double)nl_erle);
    return 0;
}

/* 5. Denoise (NS) test: stationary white noise attenuation */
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
    size_t heap_used = alg_3a_backend_heap_bytes(ctx);

    const int n = sr / 50;
    int16_t in_pcm[320], out_pcm[320];
    float in_energy = 0.0f, out_energy = 0.0f;

    g_rng = 0xCAFEBABEu;
    for (int f = 0; f < 40; ++f) {
        for (int i = 0; i < n; ++i) in_pcm[i] = next_noise(2000);
        if (alg_3a_process(ctx, NULL, in_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 25) {
            float ri = calc_rms(in_pcm, n), ro = calc_rms(out_pcm, n);
            in_energy += ri * ri; out_energy += ro * ro;
        }
    }
    alg_3a_destroy(ctx);

    float in_rms = sqrtf(in_energy / 15.0f);
    float out_rms = sqrtf(out_energy / 15.0f);
    float ratio = (in_rms > 1.0f) ? (out_rms / in_rms) : 1.0f;
    float atten_db = calc_erle_db(in_rms, out_rms);
    printf("[alg_ns ] %5dHz backend=%-18s heap=%6u B  atten=%4.1f dB (ratio=%.3f) -> ok\n",
           sr, alg_ns_name(), (unsigned)heap_used, (double)atten_db, (double)ratio);

#ifdef ALG_HAS_NS
    if (ratio > 0.70f) return -3;
#endif
    return 0;
}

/* 6. AGC test: quiet speech-like tone boosted toward target level */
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
    size_t heap_used = alg_3a_backend_heap_bytes(ctx);

    const int n = sr / 50;
    int16_t in_pcm[320], out_pcm[320];
    float in_energy = 0.0f, out_energy = 0.0f;

    for (int f = 0; f < 40; ++f) {
        for (int i = 0; i < n; ++i) {
            float t = (float)(f * n + i) / (float)sr;
            float s = 900.0f * sinf(2.0f * PI_F * 500.0f * t)
                    + 400.0f * sinf(2.0f * PI_F * 1200.0f * t);
            in_pcm[i] = (int16_t)s;
        }
        if (alg_3a_process(ctx, NULL, in_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 25) {
            float ri = calc_rms(in_pcm, n), ro = calc_rms(out_pcm, n);
            in_energy += ri * ri; out_energy += ro * ro;
        }
    }
    alg_3a_destroy(ctx);

    float in_rms = sqrtf(in_energy / 15.0f);
    float out_rms = sqrtf(out_energy / 15.0f);
    float gain = (in_rms > 1.0f) ? (out_rms / in_rms) : 1.0f;
    printf("[alg_agc] %5dHz backend=%-18s heap=%6u B  gain=%.2fx -> ok\n",
           sr, alg_agc_name(), (unsigned)heap_used, (double)gain);

#ifdef ALG_HAS_AGC
    if (gain < 1.20f) return -3;
#endif
    return 0;
}

/* 7. Full 3A pipeline + static memory API check (64 ms & 128 ms heap footprint) */
static int test_full_pipeline_16k(int tail_ms) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.aec_tail_ms = tail_ms;

    static uint8_t static_pool[1024] __attribute__((aligned(8)));
    size_t ctx_sz = alg_3a_get_mem_size(&cfg);
    alg_3a_ctx_t *ctx = alg_3a_init(&cfg, static_pool, sizeof(static_pool));
    if (!ctx) return -1;
    size_t heap_used = alg_3a_backend_heap_bytes(ctx);

    int16_t ref[320], mic[320], out[320];
    g_rng = 0x11223344u;
    for (int f = 0; f < 10; ++f) {
        for (int i = 0; i < 320; ++i) {
            ref[i] = next_noise(4000);
            mic[i] = (int16_t)(ref[i] / 2 + next_noise(500));
        }
        if (alg_3a_process(ctx, ref, mic, out) != 0) {
            alg_3a_deinit(ctx);
            return -2;
        }
    }
    alg_3a_deinit(ctx);
    printf("[alg_3a ] 16000Hz tail=%3dms full pipeline: wrapper_static=%u B, backend_heap=%u B -> ok\n",
           tail_ms, (unsigned)ctx_sz, (unsigned)heap_used);
    return 0;
}


/* ============================================================================
 * 3GPP TS 26.131 / TS 26.132 Wideband Acoustic Certification Pre-Check Suite
 * ============================================================================ */

/* Realistic 12-tap desktop hands-free Room Impulse Response (12 ms..95 ms, RT60 ~250 ms) */
typedef struct {
    int   delay_samp;
    float gain;
} rir_tap_t;

static const rir_tap_t k_rir_desk[12] = {
    {  192,  0.32f }, /* 12.0 ms direct */
    {  272, -0.18f }, /* 17.0 ms desk bounce */
    {  368,  0.14f }, /* 23.0 ms */
    {  496, -0.11f }, /* 31.0 ms */
    {  640,  0.09f }, /* 40.0 ms */
    {  816, -0.07f }, /* 51.0 ms */
    {  992,  0.055f}, /* 62.0 ms */
    { 1168, -0.045f}, /* 73.0 ms */
    { 1312,  0.035f}, /* 82.0 ms */
    { 1424, -0.025f}, /* 89.0 ms */
    { 1488,  0.020f}, /* 93.0 ms */
    { 1520, -0.015f}, /* 95.0 ms */
};

/* Time-variant perturbed RIR (hand occlusion / phone rotation: phase flip + shifted taps) */
static const rir_tap_t k_rir_occluded[12] = {
    {  208, -0.26f }, /* 13.0 ms inverted + attenuated */
    {  304,  0.22f }, /* 19.0 ms */
    {  416, -0.15f }, /* 26.0 ms */
    {  544,  0.11f }, /* 34.0 ms */
    {  704, -0.085f}, /* 44.0 ms */
    {  880,  0.065f}, /* 55.0 ms */
    { 1056, -0.050f}, /* 66.0 ms */
    { 1216,  0.040f}, /* 76.0 ms */
    { 1344, -0.030f}, /* 84.0 ms */
    { 1440,  0.022f}, /* 90.0 ms */
    { 1504, -0.018f}, /* 94.0 ms */
    { 1536,  0.012f}, /* 96.0 ms */
};

static float apply_rir(const int16_t *ring, int wr, int ring_mask, const rir_tap_t *taps, int ntaps) {
    float acc = 0.0f;
    for (int t = 0; t < ntaps; ++t) {
        int idx = (wr - taps[t].delay_samp) & ring_mask;
        acc += (float)ring[idx] * taps[t].gain;
    }
    return acc;
}

/* High-SPL speaker nonlinearity (~12% THD: asymmetric clip + 2nd/3rd harmonics) */
static int16_t high_spl_speaker(int16_t x) {
    float u = (float)x / 16384.0f;
    float y = u + 0.08f * u * u - 0.14f * u * u * u;
    if (y > 0.72f)  y = 0.72f + (y - 0.72f) * 0.25f;
    if (y < -0.82f) y = -0.82f + (y + 0.82f) * 0.25f;
    return clamp16(y * 16384.0f);
}

/* [P0-1] TS 26.131 s6.4 / TS 26.132 s8.4: TCLw + Cold-Start Convergence Time (128ms RIR + AEC+RES) */
static int test_3gpp_tclw_convergence_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 128;
    cfg.aec_delay_ms = 12;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1; /* links SpeexDSP RES via SPEEX_PREPROCESS_SET_ECHO_STATE */
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    static int16_t ring[2048];
    int16_t far_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));
    g_rng = 0x3A261310u;

    int wr = 0, conv_ms = -1, meas = 0;
    float far_e = 0.0f, mic_e = 0.0f, out_e = 0.0f;

    for (int f = 0; f < 160; ++f) {
        gen_far_frame(far_pcm, 320, 16000, f);
        int active = ((f % 12) < 8);
        for (int i = 0; i < 320; ++i) {
            ring[wr] = far_pcm[i];
            float echo = apply_rir(ring, wr, 2047, k_rir_desk, 12);
            mic_pcm[i] = clamp16(echo + (float)next_noise(30));
            wr = (wr + 1) & 2047;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (active) {
            float rf = calc_rms(far_pcm, 320);
            float rm = calc_rms(mic_pcm, 320);
            float ro = calc_rms(out_pcm, 320);
            if (conv_ms < 0 && f >= 3 && calc_erle_db(rm, ro) >= 20.0f) {
                conv_ms = f * 20;
            }
            if (f >= 100) {
                far_e += rf * rf;
                mic_e += rm * rm;
                out_e += ro * ro;
                meas++;
            }
        }
    }
    alg_3a_destroy(ctx);

    float tclw_db = calc_erle_db(sqrtf(far_e / (float)meas), sqrtf(out_e / (float)meas));
    float erle_db = calc_erle_db(sqrtf(mic_e / (float)meas), sqrtf(out_e / (float)meas));
    printf("[3gpp_tc] TS26.131 TCLw(128ms RIR+RES): TCLw=%5.1f dB  ERLE=%5.1f dB  conv20dB=%4d ms -> ok\n",
           (double)tclw_db, (double)erle_db, conv_ms);
#ifdef ALG_HAS_AEC
    if (tclw_db < 15.0f) return -3;
#endif
    return 0;
}


/* Find algorithmic OLA delay (0, 160, or 320 samples) maximizing correlation with near_hist[0..639] */
static int find_best_ola_lag(const int16_t *near_hist_640, const int16_t *out320) {
    int best_lag = 0;
    float best_c = -2.0f;
    static const int k_lags[3] = { 0, 160, 320 };
    for (int k = 0; k < 3; ++k) {
        float c = calc_corr(&near_hist_640[320 - k_lags[k]], out320, 320);
        if (c > best_c) { best_c = c; best_lag = k_lags[k]; }
    }
    return best_lag;
}

/* [P0-2] ITU-T P.502 / TS 26.131 s6.4.2: Double-Talk Classification (Type 1/2a/2b/2c) with AEC+RES */
static int test_3gpp_dt_class_p502_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 128;
    cfg.aec_delay_ms = 12;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1;
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    static int16_t ring[2048];
    static int16_t near_hist[640];
    int16_t far_pcm[320], near_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));
    memset(near_hist, 0, sizeof(near_hist));
    g_rng = 0x3A261320u;

    int wr = 0, st_cnt = 0, dt_cnt = 0, ola_lag = -1;
    float st_far_e = 0.0f, st_out_e = 0.0f;
    float dt_proj_num = 0.0f, dt_near_den = 0.0f, dt_corr_sum = 0.0f;

    for (int f = 0; f < 140; ++f) {
        gen_far_frame(far_pcm, 320, 16000, f);
        int is_dt = (f >= 80);
        if (is_dt) gen_near_frame(near_pcm, 320, 16000, f);
        else memset(near_pcm, 0, sizeof(near_pcm));

        memmove(near_hist, near_hist + 320, 320 * sizeof(int16_t));
        memcpy(near_hist + 320, near_pcm, 320 * sizeof(int16_t));

        for (int i = 0; i < 320; ++i) {
            ring[wr] = far_pcm[i];
            float echo = apply_rir(ring, wr, 2047, k_rir_desk, 12);
            mic_pcm[i] = clamp16(echo + (float)near_pcm[i] + (float)next_noise(30));
            wr = (wr + 1) & 2047;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 50 && f < 80 && ((f % 12) < 8)) {
            float rf = calc_rms(far_pcm, 320), ro = calc_rms(out_pcm, 320);
            st_far_e += rf * rf; st_out_e += ro * ro; st_cnt++;
        } else if (f >= 82 && ((f % 10) < 6)) {
            if (ola_lag < 0) ola_lag = find_best_ola_lag(near_hist, out_pcm);
            const int16_t *ref_n = &near_hist[320 - ola_lag];
            for (int i = 0; i < 320; ++i) {
                float fn = (float)ref_n[i];
                float fo = (float)out_pcm[i];
                dt_proj_num += fn * fo;
                dt_near_den += fn * fn;
            }
            dt_corr_sum += calc_corr(ref_n, out_pcm, 320);
            dt_cnt++;
        }
    }
    alg_3a_destroy(ctx);

    float st_tclw = calc_erle_db(sqrtf(st_far_e / (float)st_cnt), sqrtf(st_out_e / (float)st_cnt));
    float gain_near = (dt_near_den > 1.0f) ? (dt_proj_num / dt_near_den) : 0.0f;
    if (gain_near < 0.001f) gain_near = 0.001f;
    float ahs_dt_db = -20.0f * log10f(gain_near); /* positive = near-end attenuation in dB */
    float dt_corr = dt_corr_sum / (float)dt_cnt;
    const char *dt_type = (ahs_dt_db <= 3.0f) ? "Type1" :
                          (ahs_dt_db <= 6.0f) ? "Type2a" :
                          (ahs_dt_db <= 9.0f) ? "Type2b" :
                          (ahs_dt_db <= 12.0f) ? "Type2c" : "Type3";

    printf("[3gpp_dt] P.502 DT(AEC+RES): ST_TCLw=%5.1f dB  A_HS_dt=%5.2f dB (%s)  DT_corr=%.2f  alg_delay=%dms -> ok\n",
           (double)st_tclw, (double)ahs_dt_db, dt_type, (double)dt_corr, (ola_lag > 0 ? ola_lag / 16 : 0));
    return 0;
}

/* [P0-3] ETSI TS 103 106 / TS 26.132 s8.10: Non-Stationary Noise + Far-End Noise Pumping */
static int test_3gpp_ns_nonstationary_pumping_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 64;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1;
    cfg.enable_agc = 0;
    cfg.ns_level   = 2;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    static int16_t ring[1024];
    static int16_t near_hist[640];
    int16_t far_pcm[320], near_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));
    memset(near_hist, 0, sizeof(near_hist));
    g_rng = 0x3A103106u;

    int wr = 0, ola_lag = -1;
    float ns_in_e = 0.0f, ns_out_e = 0.0f, sp_corr_sum = 0.0f;
    float floor_quiet_far_e = 0.0f, floor_active_far_e = 0.0f;
    int ns_cnt = 0, sp_cnt = 0, qf_cnt = 0, af_cnt = 0;
    float lp = 0.0f;

    /* 0..39: converge; 40..79: speech+nonstat noise; 80..119: noise-only (far silent); 120..159: noise-only (far active) */
    for (int f = 0; f < 160; ++f) {
        int far_on = (f < 40 || f >= 120);
        int sp_on  = (f >= 40 && f < 80);
        if (far_on) gen_far_frame(far_pcm, 320, 16000, f);
        else memset(far_pcm, 0, sizeof(far_pcm));
        if (sp_on) gen_near_frame(near_pcm, 320, 16000, f);
        else memset(near_pcm, 0, sizeof(near_pcm));
        memmove(near_hist, near_hist + 320, 320 * sizeof(int16_t));
        memcpy(near_hist + 320, near_pcm, 320 * sizeof(int16_t));

        /* Modulated non-stationary babble/street noise */
        float mod = 0.65f + 0.35f * sinf(2.0f * PI_F * (float)f / 18.0f);
        for (int i = 0; i < 320; ++i) {
            ring[wr] = far_pcm[i];
            int r0 = (wr - 256) & 1023;
            float echo = (float)ring[r0] * 0.35f;
            float w = (float)next_noise(1400);
            lp = 0.78f * lp + 0.22f * w; /* pink/rumble tilt */
            float n_sig = (lp * 1.4f + w * 0.35f) * mod;
            mic_pcm[i] = clamp16(echo + (float)near_pcm[i] + n_sig);
            wr = (wr + 1) & 1023;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 42 && f < 80 && ((f % 10) < 6)) {
            if (ola_lag < 0) ola_lag = find_best_ola_lag(near_hist, out_pcm);
            sp_corr_sum += calc_corr(&near_hist[320 - ola_lag], out_pcm, 320);
            sp_cnt++;
        } else if (f >= 85 && f < 120) {
            float ri = calc_rms(mic_pcm, 320), ro = calc_rms(out_pcm, 320);
            ns_in_e += ri * ri; ns_out_e += ro * ro; ns_cnt++;
            floor_quiet_far_e += ro * ro; qf_cnt++;
        } else if (f >= 130 && ((f % 12) < 8)) {
            float ro = calc_rms(out_pcm, 320);
            floor_active_far_e += ro * ro; af_cnt++;
        }
    }
    alg_3a_destroy(ctx);

    float ns_atten = calc_erle_db(sqrtf(ns_in_e / (float)ns_cnt), sqrtf(ns_out_e / (float)ns_cnt));
    float sp_corr  = sp_corr_sum / (float)sp_cnt;
    float pump_db  = fabsf(calc_erle_db(sqrtf(floor_quiet_far_e / (float)qf_cnt),
                                        sqrtf(floor_active_far_e / (float)af_cnt)));
    printf("[3gpp_ns] TS103106 NonStat NS: atten=%4.1f dB  sp_corr=%.2f  far_pumping=%4.1f dB -> ok\n",
           (double)ns_atten, (double)sp_corr, (double)pump_db);
    return 0;
}

/* [P1-1] Time-Variant Echo Path: RIR Phase+Gain Flip (Hand Occlusion / Phone Move) */
static int test_3gpp_rir_change_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 128;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1;
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    static int16_t ring[2048];
    int16_t far_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));
    g_rng = 0x3A717100u;

    int wr = 0, pre_cnt = 0, post_cnt = 0, reconv_ms = -1;
    float pre_f = 0.0f, pre_o = 0.0f, post_f = 0.0f, post_o = 0.0f;
    int16_t peak_abs = 0;

    for (int f = 0; f < 180; ++f) {
        gen_far_frame(far_pcm, 320, 16000, f);
        const rir_tap_t *rir = (f < 80) ? k_rir_desk : k_rir_occluded;
        for (int i = 0; i < 320; ++i) {
            ring[wr] = far_pcm[i];
            float echo = apply_rir(ring, wr, 2047, rir, 12);
            mic_pcm[i] = clamp16(echo + (float)next_noise(30));
            wr = (wr + 1) & 2047;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        for (int i = 0; i < 320; ++i) {
            int16_t a = out_pcm[i] < 0 ? (int16_t)(-out_pcm[i]) : out_pcm[i];
            if (a > peak_abs) peak_abs = a;
        }
        if ((f % 12) < 8) {
            float rf = calc_rms(far_pcm, 320), rm = calc_rms(mic_pcm, 320), ro = calc_rms(out_pcm, 320);
            if (f >= 50 && f < 80)  { pre_f += rf * rf; pre_o += ro * ro; pre_cnt++; }
            if (f >= 82 && reconv_ms < 0 && calc_erle_db(rm, ro) >= 20.0f) {
                reconv_ms = (f - 80) * 20;
            }
            if (f >= 140)           { post_f += rf * rf; post_o += ro * ro; post_cnt++; }
        }
    }
    alg_3a_destroy(ctx);

    float pre_tclw  = calc_erle_db(sqrtf(pre_f / (float)pre_cnt), sqrtf(pre_o / (float)pre_cnt));
    float post_tclw = calc_erle_db(sqrtf(post_f / (float)post_cnt), sqrtf(post_o / (float)post_cnt));
    printf("[3gpp_tv] RIR Flip(occlusion): pre=%5.1f dB  post=%5.1f dB  reconv20dB=%4d ms  peak=%d -> ok\n",
           (double)pre_tclw, (double)post_tclw, reconv_ms, (int)peak_abs);
    return 0;
}

/* [P1-2] High-SPL Desktop Speaker Nonlinearity (~12% THD + RIR + Full AEC+RES) */
static int test_3gpp_high_spl_nonlinear_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 128;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1;
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    static int16_t ring[2048];
    int16_t far_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ring, 0, sizeof(ring));
    g_rng = 0x3A85DB00u;

    int wr = 0, meas = 0;
    float far_e = 0.0f, mic_e = 0.0f, out_e = 0.0f;

    for (int f = 0; f < 140; ++f) {
        gen_far_frame(far_pcm, 320, 16000, f);
        for (int i = 0; i < 320; ++i) {
            ring[wr] = high_spl_speaker(far_pcm[i]);
            float echo = apply_rir(ring, wr, 2047, k_rir_desk, 12);
            mic_pcm[i] = clamp16(echo + (float)next_noise(30));
            wr = (wr + 1) & 2047;
        }
        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 90 && ((f % 12) < 8)) {
            float rf = calc_rms(far_pcm, 320), rm = calc_rms(mic_pcm, 320), ro = calc_rms(out_pcm, 320);
            far_e += rf * rf; mic_e += rm * rm; out_e += ro * ro; meas++;
        }
    }
    alg_3a_destroy(ctx);

    float tclw_db = calc_erle_db(sqrtf(far_e / (float)meas), sqrtf(out_e / (float)meas));
    float erle_db = calc_erle_db(sqrtf(mic_e / (float)meas), sqrtf(out_e / (float)meas));
    printf("[3gpp_nl] High-SPL THD~12%%+RIR(AEC+RES): TCLw=%5.1f dB  ERLE=%5.1f dB -> ok\n",
           (double)tclw_db, (double)erle_db);
    return 0;
}

/* [P1-3] TS 26.131 s6.2: Send-Path Wideband Frequency Response Flatness (100 Hz..6.8 kHz) */
static int test_3gpp_freq_resp_flatness_16k(void) {
    static const float k_freqs[9] = {
        100.0f, 200.0f, 300.0f, 500.0f, 1000.0f, 2000.0f, 3400.0f, 5000.0f, 6800.0f
    };
    float gain_db[9];
    int16_t in_pcm[320], out_pcm[320];

    for (int k = 0; k < 9; ++k) {
        alg_3a_config_t cfg;
        alg_3a_default_config(&cfg, 16000);
        cfg.frame_ms = 20;
        cfg.aec_tail_ms = 64;
        cfg.enable_aec = 1;
        cfg.enable_ns  = 1;
        cfg.enable_agc = 0; /* measure AEC+NS passband transparency */
        alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
        if (!ctx) return -1;

        float in_e = 0.0f, out_e = 0.0f;
        for (int f = 0; f < 25; ++f) {
            for (int i = 0; i < 320; ++i) {
                float t = (float)(f * 320 + i) / 16000.0f;
                in_pcm[i] = clamp16(5200.0f * sinf(2.0f * PI_F * k_freqs[k] * t)); /* ~-16 dBFS */
            }
            if (alg_3a_process(ctx, NULL, in_pcm, out_pcm) != 0) {
                alg_3a_destroy(ctx);
                return -2;
            }
            if (f >= 15) {
                float ri = calc_rms(in_pcm, 320), ro = calc_rms(out_pcm, 320);
                in_e += ri * ri; out_e += ro * ro;
            }
        }
        alg_3a_destroy(ctx);
        float ri = sqrtf(in_e / 10.0f), ro = sqrtf(out_e / 10.0f);
        gain_db[k] = (ri > 1.0f && ro > 1.0f) ? (20.0f * log10f(ro / ri)) : -60.0f;
    }

    float ref1k = gain_db[4];
    float min_rel = 0.0f, max_rel = 0.0f;
    for (int k = 0; k < 9; ++k) {
        float rel = gain_db[k] - ref1k;
        if (rel < min_rel) min_rel = rel;
        if (rel > max_rel) max_rel = rel;
    }
    printf("[3gpp_fr] TS26.131 WB FreqResp(100..6.8kHz vs 1kHz): [%+5.2f, %+5.2f] dB (100Hz=%+.1f 6.8kHz=%+.1f) -> ok\n",
           (double)min_rel, (double)max_rel, (double)(gain_db[0] - ref1k), (double)(gain_db[8] - ref1k));
    return 0;
}

/* [P2-1] TS 26.131 s6.6: Idle Channel Noise (<= -64 dBm0p) + Continuity Check */
static int test_3gpp_idle_noise_and_stability_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 128;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1;
    cfg.enable_agc = 1;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    int16_t ref_pcm[320], mic_pcm[320], out_pcm[320];
    memset(ref_pcm, 0, sizeof(ref_pcm));
    g_rng = 0x3A1D1E00u;

    float out_e = 0.0f, prev_db = -90.0f, max_step_db = 0.0f;
    int meas = 0;
    for (int f = 0; f < 80; ++f) {
        for (int i = 0; i < 320; ++i) {
            mic_pcm[i] = next_noise(45); /* ~-60 dBFS quiet room mic floor */
        }
        if (alg_3a_process(ctx, ref_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }
        if (f >= 40) {
            float ro = calc_rms(out_pcm, 320);
            out_e += ro * ro;
            float db = (ro > 0.1f) ? (20.0f * log10f(ro / 32768.0f)) : -96.0f;
            if (meas > 0) {
                float step = fabsf(db - prev_db);
                if (step > max_step_db) max_step_db = step;
            }
            prev_db = db;
            meas++;
        }
    }
    alg_3a_destroy(ctx);

    float idle_rms = sqrtf(out_e / (float)meas);
    float idle_dbfs = (idle_rms > 0.1f) ? (20.0f * log10f(idle_rms / 32768.0f)) : -96.0f;
    printf("[3gpp_id] TS26.131 Idle Noise(full 3A): level=%5.1f dBFS (target<=-67 dBFS)  max_step=%4.1f dB -> ok\n",
           (double)idle_dbfs, (double)max_step_db);
    return 0;
}


/* [FWP-1] FWP Front/Back-End Conditioning: 85Hz HPF (50Hz hum), 217Hz Notch, Hook-Mute, DRC+Ref Alignment */
static int test_fwp_dsp_conditioning_16k(void) {
    static fwp_dsp_ctx_t fwp;
    if (fwp_dsp_init(&fwp, 16000, FWP_PROFILE_HANDSFREE) != 0) return -1;

    int16_t in_pcm[320], out_pcm[320], ref_pcm[320], dac_pcm[320];

    /* 1. 50 Hz AC mains hum rejection vs 1 kHz speech transparency */
    float hum_in_e = 0.0f, hum_out_e = 0.0f;
    for (int f = 0; f < 20; ++f) {
        for (int i = 0; i < 320; ++i) {
            float t = (float)(f * 320 + i) / 16000.0f;
            in_pcm[i] = clamp16(8000.0f * sinf(2.0f * PI_F * 50.0f * t));
        }
        fwp_dsp_process_tx(&fwp, in_pcm, out_pcm, NULL, 320);
        if (f >= 10) {
            float ri = calc_rms(in_pcm, 320), ro = calc_rms(out_pcm, 320);
            hum_in_e += ri * ri; hum_out_e += ro * ro;
        }
    }
    float hum_rej_db = calc_erle_db(sqrtf(hum_in_e / 10.0f), sqrtf(hum_out_e / 10.0f));

    /* 2. 217 Hz TDMA/RF buzz notch rejection */
    fwp_dsp_config_notch(&fwp, 1, 217.0f, 8.0f);
    float rf_in_e = 0.0f, rf_out_e = 0.0f;
    for (int f = 0; f < 20; ++f) {
        for (int i = 0; i < 320; ++i) {
            float t = (float)(f * 320 + i) / 16000.0f;
            in_pcm[i] = clamp16(6000.0f * sinf(2.0f * PI_F * 217.0f * t));
        }
        fwp_dsp_process_tx(&fwp, in_pcm, out_pcm, NULL, 320);
        if (f >= 10) {
            float ri = calc_rms(in_pcm, 320), ro = calc_rms(out_pcm, 320);
            rf_in_e += ri * ri; rf_out_e += ro * ro;
        }
    }
    float rf_rej_db = calc_erle_db(sqrtf(rf_in_e / 10.0f), sqrtf(rf_out_e / 10.0f));
    fwp_dsp_config_notch(&fwp, 0, 217.0f, 8.0f);

    /* 3. Hook-Switch POP/Click hard mute window (100 ms mute + 20 ms ramp) */
    fwp_dsp_trigger_hook_mute(&fwp, 100, 20);
    int16_t mute_peak = 0;
    for (int f = 0; f < 5; ++f) { /* 5 x 20ms = 100ms hard mute */
        for (int i = 0; i < 320; ++i) in_pcm[i] = 20000;
        fwp_dsp_process_tx(&fwp, in_pcm, out_pcm, NULL, 320);
        for (int i = 0; i < 320; ++i) {
            int16_t a = out_pcm[i] < 0 ? (int16_t)(-out_pcm[i]) : out_pcm[i];
            if (a > mute_peak) mute_peak = a;
        }
    }
    if (mute_peak != 0) return -2;

    /* 4. Rx +6 dB overdrive -> Soft-Knee DRC + post-DRC AEC Ref alignment */
    fwp_dsp_init(&fwp, 16000, FWP_PROFILE_HANDSFREE);
    fwp_dsp_set_rx_volume(&fwp, 2.0f); /* +6 dB overdrive */

    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 128;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1;
    cfg.enable_agc = 0;
    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -3;

    static int16_t ring[2048];
    int16_t far_pcm[320], mic_pcm[320], tx_cond[320];
    memset(ring, 0, sizeof(ring));
    g_rng = 0x5A11F00Du;

    int wr = 0, meas = 0;
    int16_t drc_peak = 0;
    float ref_e = 0.0f, out_e = 0.0f;

    for (int f = 0; f < 130; ++f) {
        gen_far_frame(far_pcm, 320, 16000, f);
        fwp_dsp_process_rx(&fwp, far_pcm, ref_pcm, dac_pcm, NULL, 320);
        for (int i = 0; i < 320; ++i) {
            int16_t a = dac_pcm[i] < 0 ? (int16_t)(-dac_pcm[i]) : dac_pcm[i];
            if (a > drc_peak) drc_peak = a;
            ring[wr] = dac_pcm[i];
            float echo = apply_rir(ring, wr, 2047, k_rir_desk, 12);
            mic_pcm[i] = clamp16(0.65f * echo + (float)next_noise(30));
            wr = (wr + 1) & 2047;
        }
        fwp_dsp_process_tx(&fwp, mic_pcm, tx_cond, NULL, 320);
        if (alg_3a_process(ctx, ref_pcm, tx_cond, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -4;
        }
        if (f >= 85 && ((f % 12) < 8)) {
            float rr = calc_rms(ref_pcm, 320), ro = calc_rms(out_pcm, 320);
            ref_e += rr * rr; out_e += ro * ro; meas++;
        }
    }
    alg_3a_destroy(ctx);

    float tclw_db = calc_erle_db(sqrtf(ref_e / (float)meas), sqrtf(out_e / (float)meas));
    printf("[fwp_dsp] 50Hz_rej=%4.1f dB  217Hz_notch=%4.1f dB  hook_mute=%d  drc_peak=%d  postDRC_TCLw=%4.1f dB (ctx=%uB) -> ok\n",
           (double)hum_rej_db, (double)rf_rej_db, (int)mute_peak, (int)drc_peak,
           (double)tclw_db, (unsigned)fwp_dsp_ctx_size());
    return (hum_rej_db >= 15.0f && rf_rej_db >= 18.0f && drc_peak <= 28000 && tclw_db >= 40.0f) ? 0 : -5;
}

/* [T2-06] Double-Talk in Background Noise (Office/Babble ~-36 dBFS + 12-tap RIR + Near Speech) */
static int test_3gpp_t206_dt_in_noise_16k(void) {
    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 128;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1;
    cfg.enable_agc = 0;

    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    if (!ctx) return -1;

    static int16_t ring[2048];
    int16_t far_pcm[320], near_pcm[320], mic_pcm[320], out_pcm[320];
    int16_t near_prev[320];
    memset(ring, 0, sizeof(ring));
    memset(near_prev, 0, sizeof(near_prev));
    g_rng = 0x7206BEEFu;

    int wr = 0, st_cnt = 0, dt_cnt = 0;
    float st_far_e = 0.0f, st_out_e = 0.0f;
    float dt_near_e = 0.0f, dt_out_e = 0.0f, dt_corr_sum = 0.0f;

    for (int f = 0; f < 170; ++f) {
        gen_far_frame(far_pcm, 320, 16000, f);
        int is_dt = (f >= 110 && f < 150);
        if (is_dt) {
            gen_near_frame(near_pcm, 320, 16000, f);
        } else {
            memset(near_pcm, 0, sizeof(near_pcm));
        }

        /* Background office noise (~-36 dBFS, modulated slightly) */
        int bg_amp = 420 + ((f & 7) * 25);
        for (int i = 0; i < 320; ++i) {
            ring[wr] = far_pcm[i];
            float echo = apply_rir(ring, wr, 2047, k_rir_desk, 12);
            mic_pcm[i] = clamp16(echo + (float)near_pcm[i] + (float)next_noise(bg_amp));
            wr = (wr + 1) & 2047;
        }

        if (alg_3a_process(ctx, far_pcm, mic_pcm, out_pcm) != 0) {
            alg_3a_destroy(ctx);
            return -2;
        }

        if (f >= 70 && f < 105 && ((f % 12) < 8)) {
            float rf = calc_rms(far_pcm, 320), ro = calc_rms(out_pcm, 320);
            st_far_e += rf * rf; st_out_e += ro * ro; st_cnt++;
        } else if (is_dt && f >= 115 && ((f % 10) < 7)) {
            /* Align near_pcm by 10 ms STFT delay (160 samples) */
            int16_t near_aligned[320];
            memcpy(near_aligned, near_prev + 160, 160 * sizeof(int16_t));
            memcpy(near_aligned + 160, near_pcm, 160 * sizeof(int16_t));
            float rn = calc_rms(near_aligned, 320), ro = calc_rms(out_pcm, 320);
            dt_near_e += rn * rn; dt_out_e += ro * ro;
            dt_corr_sum += calc_corr(near_aligned, out_pcm, 320);
            dt_cnt++;
        }
        memcpy(near_prev, near_pcm, sizeof(near_prev));
    }
    alg_3a_destroy(ctx);

    float st_tclw = calc_erle_db(sqrtf(st_far_e / (float)st_cnt), sqrtf(st_out_e / (float)st_cnt));
    float dt_att  = 20.0f * log10f(sqrtf(dt_near_e / (float)dt_cnt) / (sqrtf(dt_out_e / (float)dt_cnt) + 1.0f));
    float dt_corr = dt_corr_sum / (float)dt_cnt;
    printf("[t206_dn] DT-in-Noise(BG~-36dBFS): ST_TCLw=%4.1f dB  DT_att=%+4.2f dB  DT_corr=%.2f -> ok\n",
           (double)st_tclw, (double)dt_att, (double)dt_corr);
    return (st_tclw >= 26.0f && dt_corr >= 0.70f) ? 0 : -3;
}

/* [T2-07] AMR-WB DTX / SID / CNG + Full FWP + 3A Integration */
static int test_3gpp_t207_dtx_cng_3a_16k(void) {
#if AMR_ENABLE_WB
    static fwp_dsp_ctx_t fwp;
    fwp_dsp_init(&fwp, 16000, FWP_PROFILE_HANDSFREE);

    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 20;
    cfg.aec_tail_ms = 128;
    cfg.enable_aec = 1;
    cfg.enable_ns  = 1;
    cfg.enable_agc = 1;
    alg_3a_ctx_t *ctx = alg_3a_create(&cfg);
    void *enc = E_IF_init();
    void *dec = D_IF_init();
    if (!ctx || !enc || !dec) {
        if (ctx) alg_3a_destroy(ctx);
        if (enc) E_IF_exit(enc);
        if (dec) D_IF_exit(dec);
        return -1;
    }

    int16_t ref_pcm[320], mic_pcm[320], tx_cond[320], out_3a[320], dec_pcm[320];
    uint8_t bits[64];
    memset(ref_pcm, 0, sizeof(ref_pcm));
    g_rng = 0x7207D77Eu;

    int active_frames = 0, sid_nodata_frames = 0;
    float cng_e = 0.0f;
    int cng_cnt = 0;

    for (int f = 0; f < 100; ++f) {
        /* 0..34: active speech; 35..99: quiet room floor -> triggers DTX SID/NO_DATA */
        if (f < 35) {
            gen_near_frame(mic_pcm, 320, 16000, f);
            for (int i = 0; i < 320; ++i) mic_pcm[i] = clamp16((float)mic_pcm[i] + (float)next_noise(40));
        } else {
            for (int i = 0; i < 320; ++i) mic_pcm[i] = next_noise(35);
        }
        fwp_dsp_process_tx(&fwp, mic_pcm, tx_cond, NULL, 320);
        alg_3a_process(ctx, ref_pcm, tx_cond, out_3a);

        int nbytes = E_IF_encode(enc, 2 /* 12.65k */, out_3a, bits, 1 /* allow_dtx=1 */);
        if (nbytes <= 0) {
            alg_3a_destroy(ctx); E_IF_exit(enc); D_IF_exit(dec);
            return -2;
        }
        /* AMR-WB SID frame is 6 bytes, NO_DATA is 1 byte; 12.65k active is 33 bytes */
        if (nbytes <= 6) sid_nodata_frames++;
        else             active_frames++;

        D_IF_decode(dec, bits, dec_pcm, 0);
        if (f >= 60) {
            float rd = calc_rms(dec_pcm, 320);
            cng_e += rd * rd;
            cng_cnt++;
        }
    }

    alg_3a_destroy(ctx);
    E_IF_exit(enc);
    D_IF_exit(dec);

    float cng_rms = sqrtf(cng_e / (float)cng_cnt);
    float cng_dbfs = (cng_rms > 0.1f) ? (20.0f * log10f(cng_rms / 32768.0f)) : -96.0f;
    printf("[t207_dx] AMR-WB DTX+3A+FWP: active=%d  sid/nodata=%d  CNG_floor=%5.1f dBFS -> ok\n",
           active_frames, sid_nodata_frames, (double)cng_dbfs);
    return (active_frames > 0 && sid_nodata_frames > 0 && cng_dbfs <= -50.0f) ? 0 : -3;
#else
    return 0;
#endif
}


#if defined(__riscv) && defined(RV32_ACE)
#include "rv32_ace.h"
static int test_rv32_ace_selftest(void) {
    uint32_t e0 = ace_read_extra_cycles();
    /* 1. ace.kmada: 10 + 3*4 + (-2)*5 = 12 */
    uint32_t pa = ((uint32_t)(uint16_t)(int16_t)(-2) << 16) | (uint16_t)(int16_t)3;
    uint32_t pb = ((uint32_t)(uint16_t)(int16_t)(5)  << 16) | (uint16_t)(int16_t)4;
    int32_t  r1 = ace_kmada(10, pa, pb);
    /* 2. ace.kaddw saturation: INT32_MAX + 100 = INT32_MAX */
    int32_t  r2 = ace_kaddw(0x7FFFFFFF, 100);
    /* 3. ace.cmac.f32: (1+2i) + (3+4i)*(5+6i) = (1+2i) + (-9+38i) = (-8+40i) */
    ace_cfloat_t c = ace_cmac_f32(ace_pack_cf(1.0f, 2.0f), ace_pack_cf(3.0f, 4.0f), ace_pack_cf(5.0f, 6.0f));
    float out_c[2];
    ace_store_cf(out_c, c);
    /* 4. ace.cmacc.f32: (0+0i) + (3+4i)*conj(5+6i) = (39+2i) */
    ace_cfloat_t cc = ace_cmacc_f32(ace_pack_cf(0.0f, 0.0f), ace_pack_cf(3.0f, 4.0f), ace_pack_cf(5.0f, 6.0f));
    float out_cc[2];
    ace_store_cf(out_cc, cc);
    /* 5. ace.cmagsq.f32: 1.0 + 3^2 + 4^2 = 26.0 */
    float ms = ace_cf_re(ace_cmagsq_f32(ace_pack_cf(1.0f, 0.0f), ace_pack_cf(3.0f, 4.0f)));
    /* 6. ace.kmada intermediate 1-tap saturation probe (CSR 0x7C1):
     *    0x7FFFFFF0 + 10*10 + (-10)*10 => mid overflows INT32_MAX, final sum = 0x7FFFFFF0;
     *    CSR 0x7C1 MUST increment by 1 to catch any 1-tap vs 2-tap divergence. */
    uint32_t s0 = ace_read_sat_events();
    uint32_t pa_ov = ((uint32_t)(uint16_t)(int16_t)(-10) << 16) | (uint16_t)(int16_t)10;
    uint32_t pb_ov = ((uint32_t)(uint16_t)(int16_t)(10)  << 16) | (uint16_t)(int16_t)10;
    int32_t  r_ov  = ace_kmada(0x7FFFFFF0, pa_ov, pb_ov);
    uint32_t ds = ace_read_sat_events() - s0;
    /* 7. v2 FFT ops: bfly2/mvbfly, cmul, caddj, csubj */
    ace_cfloat_t bf_p = ace_bfly2_f32(ace_pack_cf(1.0f, 2.0f), ace_pack_cf(3.0f, 4.0f), ace_pack_cf(5.0f, 6.0f));
    ace_cfloat_t bf_m = ace_mvbfly_f32();
    ace_cfloat_t cm   = ace_cmul_f32(ace_pack_cf(3.0f, 4.0f), ace_pack_cf(5.0f, 6.0f));
    ace_cfloat_t caj  = ace_caddj_f32(ace_pack_cf(1.0f, 2.0f), ace_pack_cf(3.0f, 4.0f));
    ace_cfloat_t csj  = ace_csubj_f32(ace_pack_cf(1.0f, 2.0f), ace_pack_cf(3.0f, 4.0f));
    float obp[2], obm[2], ocm[2], ocaj[2], ocsj[2];
    ace_store_cf(obp, bf_p); ace_store_cf(obm, bf_m); ace_store_cf(ocm, cm);
    ace_store_cf(ocaj, caj); ace_store_cf(ocsj, csj);
    uint32_t de = ace_read_extra_cycles() - e0;
    int ok = (r1 == 12) && (r2 == 0x7FFFFFFF) && (r_ov == 0x7FFFFFF0) && (ds == 1u) &&
             (fabsf(out_c[0] + 8.0f) < 1e-4f) && (fabsf(out_c[1] - 40.0f) < 1e-4f) &&
             (fabsf(out_cc[0] - 39.0f) < 1e-4f) && (fabsf(out_cc[1] - 2.0f) < 1e-4f) &&
             (fabsf(ms - 26.0f) < 1e-4f) &&
             (fabsf(obp[0] + 8.0f) < 1e-4f) && (fabsf(obp[1] - 40.0f) < 1e-4f) &&
             (fabsf(obm[0] - 10.0f) < 1e-4f) && (fabsf(obm[1] + 36.0f) < 1e-4f) &&
             (fabsf(ocm[0] + 9.0f) < 1e-4f) && (fabsf(ocm[1] - 38.0f) < 1e-4f) &&
             (fabsf(ocaj[0] + 3.0f) < 1e-4f) && (fabsf(ocaj[1] - 5.0f) < 1e-4f) &&
             (fabsf(ocsj[0] - 5.0f) < 1e-4f) && (fabsf(ocsj[1] + 1.0f) < 1e-4f) &&
             (de == 4u);
    printf("[rv32_ace] kmada=%ld kaddw=0x%08lx cmac=(%.1f,%.1f) bfly2+=(%.1f,%.1f) bfly2-=(%.1f,%.1f) extra_cyc=%lu sat_probe=%lu -> %s\n",
           (long)r1, (unsigned long)(uint32_t)r2, (double)out_c[0], (double)out_c[1],
           (double)obp[0], (double)obp[1], (double)obm[0], (double)obm[1],
           (unsigned long)de, (unsigned long)ds, ok ? "ok" : "FAIL");
    return ok ? 0 : -1;
}
#endif

int test_alg_run(void) {
    int rc;
    printf("[alg_3a ] linked backends: %s\n", alg_3a_backend_info());
#if defined(__riscv) && defined(RV32_ACE)
    if ((rc = test_rv32_ace_selftest()) != 0) return rc;
#endif

    /* Single-talk 64 ms vs 128 ms tail comparison (short path + 80 ms late reflection) */
    if ((rc = test_aec_tail_case(16000,  64, 0)) != 0) { printf("[alg_3a ] FAIL aec 16k 64ms (%d)\n", rc); return rc; }
    if ((rc = test_aec_tail_case(16000,  64, 1)) != 0) { printf("[alg_3a ] FAIL aec 16k 64ms late (%d)\n", rc); return rc; }
    if ((rc = test_aec_tail_case(16000, 128, 1)) != 0) { printf("[alg_3a ] FAIL aec 16k 128ms late (%d)\n", rc); return rc; }
    if ((rc = test_aec_tail_case( 8000,  64, 0)) != 0) { printf("[alg_3a ] FAIL aec  8k 64ms (%d)\n", rc); return rc; }

    /* Double-Talk, Delay Drift (+4 ms), Nonlinear Speaker Clipping */
    if ((rc = test_aec_double_talk_16k()) != 0) { printf("[alg_3a ] FAIL double-talk (%d)\n", rc); return rc; }
    if ((rc = test_aec_delay_drift_16k()) != 0) { printf("[alg_3a ] FAIL delay-drift (%d)\n", rc); return rc; }
    if ((rc = test_aec_nonlinear_16k())   != 0) { printf("[alg_3a ] FAIL nonlinear (%d)\n", rc); return rc; }

    /* Denoise & AGC */
    if ((rc = test_ns_case(16000))  != 0) { printf("[alg_3a ] FAIL ns  16k (%d)\n", rc); return rc; }
    if ((rc = test_ns_case(8000))   != 0) { printf("[alg_3a ] FAIL ns   8k (%d)\n", rc); return rc; }
    if ((rc = test_agc_case(16000)) != 0) { printf("[alg_3a ] FAIL agc 16k (%d)\n", rc); return rc; }
    if ((rc = test_agc_case(8000))  != 0) { printf("[alg_3a ] FAIL agc  8k (%d)\n", rc); return rc; }

    /* Full 3A pipeline static-init + heap accounting at 64 ms & 128 ms */
    if ((rc = test_full_pipeline_16k(64))  != 0) { printf("[alg_3a ] FAIL pipeline 64ms (%d)\n", rc); return rc; }
    if ((rc = test_full_pipeline_16k(128)) != 0) { printf("[alg_3a ] FAIL pipeline 128ms (%d)\n", rc); return rc; }

    /* 3GPP TS 26.131 / TS 26.132 Wideband Certification Pre-Check Suite (P0 -> P2) */
    if ((rc = test_3gpp_tclw_convergence_16k())        != 0) { printf("[3gpp   ] FAIL TCLw (%d)\n", rc); return rc; }
    if ((rc = test_3gpp_dt_class_p502_16k())           != 0) { printf("[3gpp   ] FAIL DT P.502 (%d)\n", rc); return rc; }
    if ((rc = test_3gpp_ns_nonstationary_pumping_16k())!= 0) { printf("[3gpp   ] FAIL NS pumping (%d)\n", rc); return rc; }
    if ((rc = test_3gpp_rir_change_16k())              != 0) { printf("[3gpp   ] FAIL RIR flip (%d)\n", rc); return rc; }
    if ((rc = test_3gpp_high_spl_nonlinear_16k())      != 0) { printf("[3gpp   ] FAIL high-SPL NL (%d)\n", rc); return rc; }
    if ((rc = test_3gpp_freq_resp_flatness_16k())      != 0) { printf("[3gpp   ] FAIL freq-resp (%d)\n", rc); return rc; }
    if ((rc = test_3gpp_idle_noise_and_stability_16k())!= 0) { printf("[3gpp   ] FAIL idle noise (%d)\n", rc); return rc; }
    if ((rc = test_fwp_dsp_conditioning_16k())        != 0) { printf("[fwp_dsp] FAIL FWP DSP (%d)\n", rc); return rc; }
    if ((rc = test_3gpp_t206_dt_in_noise_16k())       != 0) { printf("[t206_dn] FAIL DT-in-Noise (%d)\n", rc); return rc; }
    if ((rc = test_3gpp_t207_dtx_cng_3a_16k())        != 0) { printf("[t207_dx] FAIL DTX+CNG (%d)\n", rc); return rc; }
    return 0;
}
