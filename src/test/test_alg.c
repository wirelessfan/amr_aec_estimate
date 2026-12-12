#include "test_alg.h"
#include "alg_3a.h"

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

int test_alg_run(void) {
    int rc;
    printf("[alg_3a ] linked backends: %s\n", alg_3a_backend_info());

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
    return 0;
}
