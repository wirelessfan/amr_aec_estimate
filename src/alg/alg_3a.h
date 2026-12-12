#ifndef ALG_3A_H
#define ALG_3A_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int sample_rate;       /* 8000 (AMR-NB) or 16000 (AMR-WB) */
    int frame_ms;          /* 10 or 20 ms (internally chunked to 10 ms) */
    int aec_tail_ms;       /* Echo tail length in ms, e.g. 64 or 128 */
    int aec_delay_ms;      /* Estimated speaker->mic delay in ms (for AECM) */
    int enable_aec;        /* 1 = enable AEC */
    int enable_ns;         /* 1 = enable Denoise / NS */
    int enable_agc;        /* 1 = enable AGC */
    int ns_level;          /* 0=Mild, 1=Medium, 2=Aggressive, 3=VeryAggressive */
    int agc_target_dbfs;   /* Target level in dBOv (positive, e.g. 3 => -3 dBFS) */
    int agc_gain_db;       /* Max digital compression gain in dB (e.g. 12..18) */
} alg_3a_config_t;

typedef struct alg_3a_ctx alg_3a_ctx_t;

/* Default recommended config for 8kHz / 16kHz voice */
void alg_3a_default_config(alg_3a_config_t *cfg, int sample_rate);

/*
 * Static memory interface (compatible with FreeRTOS static pools & commercial 3A SDKs):
 *   1. alg_3a_get_mem_size() returns bytes needed for the 3A wrapper context (8-byte aligned).
 *   2. alg_3a_init() initializes the context inside caller-supplied mem_buf (or heap if NULL).
 *   3. alg_3a_deinit() releases backend resources (and frees ctx only if heap-allocated).
 *   4. alg_3a_backend_heap_bytes() reports exact internal heap bytes allocated by the linked
 *      open-source backend(s) during init (measured via newlib mallinfo).
 */
size_t        alg_3a_get_mem_size(const alg_3a_config_t *cfg);
alg_3a_ctx_t *alg_3a_init(const alg_3a_config_t *cfg, void *mem_buf, size_t mem_bytes);
void          alg_3a_deinit(alg_3a_ctx_t *ctx);
size_t        alg_3a_backend_heap_bytes(const alg_3a_ctx_t *ctx);

/* Convenience heap-allocated wrappers */
alg_3a_ctx_t *alg_3a_create(const alg_3a_config_t *cfg);
void          alg_3a_destroy(alg_3a_ctx_t *ctx);

/*
 * Process one frame (frame_ms = 10 or 20 ms).
 *   far_ref : speaker reference PCM (may be NULL if AEC disabled)
 *   mic_in  : microphone capture PCM
 *   out     : processed uplink PCM (may alias mic_in)
 * Returns 0 on success, <0 on error.
 */
int alg_3a_process(alg_3a_ctx_t *ctx,
                   const int16_t *far_ref,
                   const int16_t *mic_in,
                   int16_t *out);

/* Human-readable summary of linked backends (e.g. "aec=speexdsp ns=webrtc_ns agc=webrtc_agc") */
const char *alg_3a_backend_info(void);

/* ---- Internal per-module backend hooks (linked selectively by mk/alg.mk) ---- */
void *alg_aec_create(const alg_3a_config_t *cfg);
void  alg_aec_destroy(void *st);
int   alg_aec_process(void *st, const int16_t *far_ref, const int16_t *mic_in,
                      int16_t *out, int samples, int delay_ms);
void *alg_aec_get_native_handle(void *st);
const char *alg_aec_name(void);

void *alg_ns_create(const alg_3a_config_t *cfg, void *aec_native_handle);
void  alg_ns_destroy(void *st);
int   alg_ns_process(void *st, const int16_t *in, int16_t *out, int samples);
const char *alg_ns_name(void);

void *alg_agc_create(const alg_3a_config_t *cfg, void *ns_state);
void  alg_agc_destroy(void *st);
int   alg_agc_process(void *st, const int16_t *in, int16_t *out, int samples);
const char *alg_agc_name(void);

#ifdef __cplusplus
}
#endif

#endif /* ALG_3A_H */
