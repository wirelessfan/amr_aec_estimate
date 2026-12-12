#include "../alg_3a.h"
#include "echo_control_mobile.h"

#include <stdlib.h>

typedef struct {
    void *inst;
    int frame_samples;
} webrtc_aecm_ctx_t;

void *alg_aec_create(const alg_3a_config_t *cfg) {
    webrtc_aecm_ctx_t *ctx = (webrtc_aecm_ctx_t *)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;

    ctx->frame_samples = cfg->sample_rate / 100; /* 80 or 160 */
    ctx->inst = WebRtcAecm_Create();
    if (!ctx->inst) {
        free(ctx);
        return NULL;
    }
    if (WebRtcAecm_Init(ctx->inst, cfg->sample_rate) != 0) {
        WebRtcAecm_Free(ctx->inst);
        free(ctx);
        return NULL;
    }

    AecmConfig aecm_cfg;
    aecm_cfg.cngMode = AecmTrue;
    aecm_cfg.echoMode = 3; /* Default speakerphone mode (0..4) */
    WebRtcAecm_set_config(ctx->inst, aecm_cfg);
    return ctx;
}

void alg_aec_destroy(void *st) {
    webrtc_aecm_ctx_t *ctx = (webrtc_aecm_ctx_t *)st;
    if (!ctx) return;
    if (ctx->inst) WebRtcAecm_Free(ctx->inst);
    free(ctx);
}

int alg_aec_process(void *st, const int16_t *far_ref, const int16_t *mic_in,
                    int16_t *out, int samples, int delay_ms) {
    webrtc_aecm_ctx_t *ctx = (webrtc_aecm_ctx_t *)st;
    if (!ctx || !ctx->inst || samples != ctx->frame_samples) return -1;

    if (WebRtcAecm_BufferFarend(ctx->inst, far_ref, (size_t)samples) != 0) {
        return -2;
    }
    if (WebRtcAecm_Process(ctx->inst, mic_in, NULL, out,
                           (size_t)samples, (int16_t)delay_ms) != 0) {
        return -3;
    }
    return 0;
}

void *alg_aec_get_native_handle(void *st) {
    (void)st;
    return NULL;
}

const char *alg_aec_name(void) {
#ifdef WEBRTC_HAS_NEON
    return "webrtc_aecm(neon)";
#else
    return "webrtc_aecm(c)";
#endif
}
