#include "alg_3a.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ALG_MAX_10MS_SAMPLES 160  /* 16 kHz * 10 ms */

struct alg_3a_ctx {
    alg_3a_config_t cfg;
    int sub_samples;    /* 10 ms sub-frame size: 80 (8kHz) or 160 (16kHz) */
    int num_subframes;  /* 1 (10 ms) or 2 (20 ms) */
    int owns_self;      /* 1 if heap-allocated via calloc, 0 if caller static buffer */
    size_t backend_heap_bytes;
    void *aec;
    void *ns;
    void *agc;
    int16_t tmp_a[ALG_MAX_10MS_SAMPLES];
    int16_t tmp_b[ALG_MAX_10MS_SAMPLES];
};

/* ---- Default null stubs when a module is set to "none" ---- */
#ifndef ALG_HAS_AEC
void *alg_aec_create(const alg_3a_config_t *cfg) { (void)cfg; return NULL; }
void  alg_aec_destroy(void *st) { (void)st; }
int   alg_aec_process(void *st, const int16_t *far_ref, const int16_t *mic_in,
                      int16_t *out, int samples, int delay_ms) {
    (void)st; (void)far_ref; (void)delay_ms;
    if (out != mic_in) memcpy(out, mic_in, (size_t)samples * sizeof(int16_t));
    return 0;
}
void *alg_aec_get_native_handle(void *st) { (void)st; return NULL; }
const char *alg_aec_name(void) { return "none"; }
#endif

#ifndef ALG_HAS_NS
void *alg_ns_create(const alg_3a_config_t *cfg, void *aec_native_handle) {
    (void)cfg; (void)aec_native_handle; return NULL;
}
void  alg_ns_destroy(void *st) { (void)st; }
int   alg_ns_process(void *st, const int16_t *in, int16_t *out, int samples) {
    (void)st;
    if (out != in) memcpy(out, in, (size_t)samples * sizeof(int16_t));
    return 0;
}
const char *alg_ns_name(void) { return "none"; }
#endif

#ifndef ALG_HAS_AGC
void *alg_agc_create(const alg_3a_config_t *cfg, void *ns_state) {
    (void)cfg; (void)ns_state; return NULL;
}
void  alg_agc_destroy(void *st) { (void)st; }
int   alg_agc_process(void *st, const int16_t *in, int16_t *out, int samples) {
    (void)st;
    if (out != in) memcpy(out, in, (size_t)samples * sizeof(int16_t));
    return 0;
}
const char *alg_agc_name(void) { return "none"; }
#endif

void alg_3a_default_config(alg_3a_config_t *cfg, int sample_rate) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->sample_rate     = (sample_rate == 8000) ? 8000 : 16000;
    cfg->frame_ms        = 20;
    cfg->aec_tail_ms     = 64;
    cfg->aec_delay_ms    = 20;
    cfg->enable_aec      = 1;
    cfg->enable_ns       = 1;
    cfg->enable_agc      = 1;
    cfg->ns_level        = 2;   /* Moderate/Aggressive */
    cfg->agc_target_dbfs = 3;   /* -3 dBFS */
    cfg->agc_gain_db     = 15;  /* +15 dB max compression gain */
}

size_t alg_3a_get_mem_size(const alg_3a_config_t *cfg) {
    (void)cfg;
    return (sizeof(struct alg_3a_ctx) + 7u) & ~(size_t)7u;
}

alg_3a_ctx_t *alg_3a_init(const alg_3a_config_t *cfg, void *mem_buf, size_t mem_bytes) {
    if (!cfg) return NULL;
    if (cfg->sample_rate != 8000 && cfg->sample_rate != 16000) return NULL;
    if (cfg->frame_ms != 10 && cfg->frame_ms != 20) return NULL;

    size_t need = alg_3a_get_mem_size(cfg);
    alg_3a_ctx_t *ctx = NULL;
    int owns_self = 0;

    if (mem_buf != NULL) {
        if (mem_bytes < need) return NULL;
        ctx = (alg_3a_ctx_t *)mem_buf;
        memset(ctx, 0, need);
    } else {
        ctx = (alg_3a_ctx_t *)calloc(1, need);
        if (!ctx) return NULL;
        owns_self = 1;
    }

    ctx->cfg = *cfg;
    ctx->sub_samples = cfg->sample_rate / 100;
    ctx->num_subframes = cfg->frame_ms / 10;
    ctx->owns_self = owns_self;

    struct mallinfo mi_before = mallinfo();
    void *aec_native = NULL;
    if (cfg->enable_aec) {
        ctx->aec = alg_aec_create(cfg);
        aec_native = alg_aec_get_native_handle(ctx->aec);
    }
    if (cfg->enable_ns) {
        ctx->ns = alg_ns_create(cfg, aec_native);
    }
    if (cfg->enable_agc) {
        ctx->agc = alg_agc_create(cfg, ctx->ns);
    }
    struct mallinfo mi_after = mallinfo();
    if (mi_after.uordblks >= mi_before.uordblks) {
        ctx->backend_heap_bytes = (size_t)(mi_after.uordblks - mi_before.uordblks);
    }
    return ctx;
}

void alg_3a_deinit(alg_3a_ctx_t *ctx) {
    if (!ctx) return;
    if (ctx->agc) alg_agc_destroy(ctx->agc);
    if (ctx->ns)  alg_ns_destroy(ctx->ns);
    if (ctx->aec) alg_aec_destroy(ctx->aec);
    ctx->agc = NULL;
    ctx->ns  = NULL;
    ctx->aec = NULL;
    if (ctx->owns_self) {
        free(ctx);
    }
}

size_t alg_3a_backend_heap_bytes(const alg_3a_ctx_t *ctx) {
    return ctx ? ctx->backend_heap_bytes : 0u;
}

alg_3a_ctx_t *alg_3a_create(const alg_3a_config_t *cfg) {
    return alg_3a_init(cfg, NULL, 0);
}

void alg_3a_destroy(alg_3a_ctx_t *ctx) {
    alg_3a_deinit(ctx);
}

int alg_3a_process(alg_3a_ctx_t *ctx,
                   const int16_t *far_ref,
                   const int16_t *mic_in,
                   int16_t *out) {
    if (!ctx || !mic_in || !out) return -1;

    int n = ctx->sub_samples;
    for (int sf = 0; sf < ctx->num_subframes; ++sf) {
        const int16_t *ref_p = far_ref ? (far_ref + sf * n) : NULL;
        const int16_t *mic_p = mic_in + sf * n;
        int16_t *out_p = out + sf * n;
        const int16_t *cur = mic_p;

        if (ctx->aec && ref_p) {
            if (alg_aec_process(ctx->aec, ref_p, cur, ctx->tmp_a, n,
                                ctx->cfg.aec_delay_ms) != 0) {
                return -2;
            }
            cur = ctx->tmp_a;
        }
        if (ctx->ns) {
            if (alg_ns_process(ctx->ns, cur, ctx->tmp_b, n) != 0) {
                return -3;
            }
            cur = ctx->tmp_b;
        }
        if (ctx->agc) {
            if (alg_agc_process(ctx->agc, cur, out_p, n) != 0) {
                return -4;
            }
        } else if (cur != out_p) {
            memcpy(out_p, cur, (size_t)n * sizeof(int16_t));
        }
    }
    return 0;
}

const char *alg_3a_backend_info(void) {
    static char buf[96];
    snprintf(buf, sizeof(buf), "aec=%s ns=%s agc=%s",
             alg_aec_name(), alg_ns_name(), alg_agc_name());
    return buf;
}
