#include "../alg_3a.h"
#include "agc.h"

#include <stdlib.h>

typedef struct {
    void *inst;
    int frame_samples;
    int32_t mic_level;
} webrtc_agc_ctx_t;

void *alg_agc_create(const alg_3a_config_t *cfg, void *ns_state) {
    (void)ns_state;
    webrtc_agc_ctx_t *ctx = (webrtc_agc_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;

    ctx->frame_samples = cfg->sample_rate / 100;
    ctx->mic_level = 128;
    ctx->inst = WebRtcAgc_Create();
    if (!ctx->inst) {
        free(ctx);
        return NULL;
    }
    if (WebRtcAgc_Init(ctx->inst, 0, 255, kAgcModeFixedDigital,
                       (uint32_t)cfg->sample_rate) != 0) {
        WebRtcAgc_Free(ctx->inst);
        free(ctx);
        return NULL;
    }

    WebRtcAgcConfig agc_cfg;
    agc_cfg.targetLevelDbfs = (int16_t)(cfg->agc_target_dbfs > 0 ? cfg->agc_target_dbfs : 3);
    agc_cfg.compressionGaindB = (int16_t)(cfg->agc_gain_db > 0 ? cfg->agc_gain_db : 15);
    agc_cfg.limiterEnable = kAgcTrue;
    WebRtcAgc_set_config(ctx->inst, agc_cfg);
    return ctx;
}

void alg_agc_destroy(void *st) {
    webrtc_agc_ctx_t *ctx = (webrtc_agc_ctx_t *)st;
    if (!ctx) return;
    if (ctx->inst) WebRtcAgc_Free(ctx->inst);
    free(ctx);
}

int alg_agc_process(void *st, const int16_t *in, int16_t *out, int samples) {
    webrtc_agc_ctx_t *ctx = (webrtc_agc_ctx_t *)st;
    if (!ctx || !ctx->inst || samples != ctx->frame_samples) return -1;

    const int16_t *in_bands[1] = { in };
    int16_t *out_bands[1] = { out };
    int32_t out_mic_level = 0;
    uint8_t sat_warn = 0;
    if (WebRtcAgc_Process(ctx->inst, in_bands, 1, (size_t)samples,
                          out_bands, ctx->mic_level, &out_mic_level,
                          0, &sat_warn) != 0) {
        return -2;
    }
    ctx->mic_level = out_mic_level;
    return 0;
}

const char *alg_agc_name(void) {
    return "webrtc_agc(fixed)";
}
