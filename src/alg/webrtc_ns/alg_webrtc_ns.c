#include "../alg_3a.h"
#include "noise_suppression.h"

#include <stdlib.h>

typedef struct {
    NsHandle *inst;
    int frame_samples;
} webrtc_ns_ctx_t;

void *alg_ns_create(const alg_3a_config_t *cfg, void *aec_native_handle) {
    (void)aec_native_handle;
    webrtc_ns_ctx_t *ctx = (webrtc_ns_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;

    ctx->frame_samples = cfg->sample_rate / 100;
    ctx->inst = WebRtcNs_Create();
    if (!ctx->inst) {
        free(ctx);
        return NULL;
    }
    if (WebRtcNs_Init(ctx->inst, (uint32_t)cfg->sample_rate) != 0) {
        WebRtcNs_Free(ctx->inst);
        free(ctx);
        return NULL;
    }
    int level = cfg->ns_level;
    if (level < 0) level = 0;
    if (level > 3) level = 3;
    WebRtcNs_set_policy(ctx->inst, level);
    return ctx;
}

void alg_ns_destroy(void *st) {
    webrtc_ns_ctx_t *ctx = (webrtc_ns_ctx_t *)st;
    if (!ctx) return;
    if (ctx->inst) WebRtcNs_Free(ctx->inst);
    free(ctx);
}

int alg_ns_process(void *st, const int16_t *in, int16_t *out, int samples) {
    webrtc_ns_ctx_t *ctx = (webrtc_ns_ctx_t *)st;
    if (!ctx || !ctx->inst || samples != ctx->frame_samples) return -1;

    const int16_t *in_bands[1] = { in };
    int16_t *out_bands[1] = { out };
    WebRtcNs_Analyze(ctx->inst, in);
    WebRtcNs_Process(ctx->inst, in_bands, 1, out_bands);
    return 0;
}

const char *alg_ns_name(void) {
    return "webrtc_ns(float)";
}
