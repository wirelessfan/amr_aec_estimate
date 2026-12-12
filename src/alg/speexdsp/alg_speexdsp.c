#include "../alg_3a.h"

#include <stdlib.h>
#include <string.h>

#ifdef ALG_SPEEX_AEC
#include "speex/speex_echo.h"
#endif

#if defined(ALG_SPEEX_NS) || defined(ALG_SPEEX_AGC)
#include "speex/speex_preprocess.h"
#endif

#ifdef ALG_SPEEX_AEC
typedef struct {
    SpeexEchoState *echo;
    int frame_samples;
} speex_aec_ctx_t;

void *alg_aec_create(const alg_3a_config_t *cfg) {
    int frame_samples = cfg->sample_rate / 100; /* 10 ms */
    int filter_len = (cfg->sample_rate * cfg->aec_tail_ms) / 1000;
    if (filter_len < frame_samples * 2) filter_len = frame_samples * 2;

    speex_aec_ctx_t *ctx = (speex_aec_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;

    ctx->frame_samples = frame_samples;
    ctx->echo = speex_echo_state_init(frame_samples, filter_len);
    if (!ctx->echo) {
        free(ctx);
        return NULL;
    }
    int sr = cfg->sample_rate;
    speex_echo_ctl(ctx->echo, SPEEX_ECHO_SET_SAMPLING_RATE, &sr);
    return ctx;
}

void alg_aec_destroy(void *st) {
    speex_aec_ctx_t *ctx = (speex_aec_ctx_t *)st;
    if (!ctx) return;
    if (ctx->echo) speex_echo_state_destroy(ctx->echo);
    free(ctx);
}

int alg_aec_process(void *st, const int16_t *far_ref, const int16_t *mic_in,
                    int16_t *out, int samples, int delay_ms) {
    speex_aec_ctx_t *ctx = (speex_aec_ctx_t *)st;
    (void)delay_ms;
    if (!ctx || !ctx->echo || samples != ctx->frame_samples) return -1;
    speex_echo_cancellation(ctx->echo, mic_in, far_ref, out);
    return 0;
}

void *alg_aec_get_native_handle(void *st) {
    speex_aec_ctx_t *ctx = (speex_aec_ctx_t *)st;
    return ctx ? (void *)ctx->echo : NULL;
}

const char *alg_aec_name(void) {
#ifdef FIXED_POINT
    return "speexdsp(fixed)";
#else
    return "speexdsp(float)";
#endif
}
#endif /* ALG_SPEEX_AEC */

#if defined(ALG_SPEEX_NS) || defined(ALG_SPEEX_AGC)
typedef struct {
    SpeexPreprocessState *prep;
    int frame_samples;
    int shared;
} speex_prep_ctx_t;
#endif

#ifdef ALG_SPEEX_NS
void *alg_ns_create(const alg_3a_config_t *cfg, void *aec_native_handle) {
    int frame_samples = cfg->sample_rate / 100;
    speex_prep_ctx_t *ctx = (speex_prep_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;

    ctx->frame_samples = frame_samples;
    ctx->prep = speex_preprocess_state_init(frame_samples, cfg->sample_rate);
    if (!ctx->prep) {
        free(ctx);
        return NULL;
    }

    int denoise = 1;
    int noise_suppress = -15 - cfg->ns_level * 5; /* -15, -20, -25, -30 dB */
    speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_DENOISE, &denoise);
    speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_NOISE_SUPPRESS, &noise_suppress);

#ifndef FIXED_POINT
    int agc_off = 0;
    speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_AGC, &agc_off);
#endif

#ifdef ALG_SPEEX_AEC
    if (aec_native_handle) {
        int echo_suppress = -40;
        int echo_suppress_active = -15;
        speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_ECHO_STATE, aec_native_handle);
        speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS, &echo_suppress);
        speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS_ACTIVE, &echo_suppress_active);
    }
#else
    (void)aec_native_handle;
#endif
    return ctx;
}

void alg_ns_destroy(void *st) {
    speex_prep_ctx_t *ctx = (speex_prep_ctx_t *)st;
    if (!ctx) return;
    if (ctx->prep) speex_preprocess_state_destroy(ctx->prep);
    free(ctx);
}

int alg_ns_process(void *st, const int16_t *in, int16_t *out, int samples) {
    speex_prep_ctx_t *ctx = (speex_prep_ctx_t *)st;
    if (!ctx || !ctx->prep || samples != ctx->frame_samples) return -1;
    if (out != in) memcpy(out, in, (size_t)samples * sizeof(int16_t));
    speex_preprocess_run(ctx->prep, out);
    return 0;
}

const char *alg_ns_name(void) {
#ifdef FIXED_POINT
    return "speexdsp(fixed)";
#else
    return "speexdsp(float)";
#endif
}
#endif /* ALG_SPEEX_NS */

#ifdef ALG_SPEEX_AGC
void *alg_agc_create(const alg_3a_config_t *cfg, void *ns_state) {
    int agc_on = 1;
    int agc_max_gain = cfg->agc_gain_db > 0 ? cfg->agc_gain_db : 15;
    int agc_target = 16000; /* SpeexDSP AGC target level (~ -6 dBFS RMS) */

#ifdef ALG_SPEEX_NS
    if (ns_state) {
        /* Share the SpeexPreprocessState already owned by NS so preprocess_run runs once */
        speex_prep_ctx_t *ns_ctx = (speex_prep_ctx_t *)ns_state;
        speex_preprocess_ctl(ns_ctx->prep, SPEEX_PREPROCESS_SET_AGC, &agc_on);
        speex_preprocess_ctl(ns_ctx->prep, SPEEX_PREPROCESS_SET_AGC_TARGET, &agc_target);
        speex_preprocess_ctl(ns_ctx->prep, SPEEX_PREPROCESS_SET_AGC_MAX_GAIN, &agc_max_gain);

        speex_prep_ctx_t *ctx = (speex_prep_ctx_t *)calloc(1, sizeof(*ctx));
        if (!ctx) return NULL;
        ctx->prep = ns_ctx->prep;
        ctx->frame_samples = ns_ctx->frame_samples;
        ctx->shared = 1;
        return ctx;
    }
#else
    (void)ns_state;
#endif

    int frame_samples = cfg->sample_rate / 100;
    speex_prep_ctx_t *ctx = (speex_prep_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    ctx->frame_samples = frame_samples;
    ctx->shared = 0;
    ctx->prep = speex_preprocess_state_init(frame_samples, cfg->sample_rate);
    if (!ctx->prep) {
        free(ctx);
        return NULL;
    }
    int denoise_off = 0;
    speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_DENOISE, &denoise_off);
    speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_AGC, &agc_on);
    speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_AGC_TARGET, &agc_target);
    speex_preprocess_ctl(ctx->prep, SPEEX_PREPROCESS_SET_AGC_MAX_GAIN, &agc_max_gain);
    return ctx;
}

void alg_agc_destroy(void *st) {
    speex_prep_ctx_t *ctx = (speex_prep_ctx_t *)st;
    if (!ctx) return;
    if (!ctx->shared && ctx->prep) {
        speex_preprocess_state_destroy(ctx->prep);
    }
    free(ctx);
}

int alg_agc_process(void *st, const int16_t *in, int16_t *out, int samples) {
    speex_prep_ctx_t *ctx = (speex_prep_ctx_t *)st;
    if (!ctx || !ctx->prep || samples != ctx->frame_samples) return -1;
    if (out != in) memcpy(out, in, (size_t)samples * sizeof(int16_t));
    if (!ctx->shared) {
        speex_preprocess_run(ctx->prep, out);
    }
    return 0;
}

const char *alg_agc_name(void) {
#ifdef FIXED_POINT
    return "speexdsp(fixed)";
#else
    return "speexdsp(float)";
#endif
}
#endif /* ALG_SPEEX_AGC */
