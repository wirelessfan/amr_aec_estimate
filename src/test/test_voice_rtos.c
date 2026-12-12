#include "test_voice_rtos.h"

#if FREERTOS_ENABLE

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "alg_3a.h"

#ifndef AMR_ENABLE_WB
#define AMR_ENABLE_WB 1
#endif
#ifndef AMR_ENABLE_NB
#define AMR_ENABLE_NB 1
#endif

#if AMR_ENABLE_WB
#include "dec_if.h"
#include "enc_if.h"
#elif AMR_ENABLE_NB
#include "interf_dec.h"
#include "interf_enc.h"
#endif

#if AMR_ENABLE_WB || AMR_ENABLE_NB

#define VOICE_STACK_WORDS   (16 * 1024 / 4) /* 16 KB dedicated voice task stack */
#define VOICE_PRIORITY      3               /* Same as fp0/fp1 so time-slicing & preemption occur */
#define VOICE_TICKS_10MS    30              /* 30 x 10ms = 300ms (15 x 20ms codec frames) */
#define VOICE_CODEC_FRAMES  (VOICE_TICKS_10MS / 2)
#define VOICE_MAX_BITSTREAM 64
#define VOICE_MAX_FRAME_20M 320
#define VOICE_MAX_FRAME_10M 160
#define VOICE_DELAY_RING    512             /* Power-of-2 ring for 15 ms echo delay */

typedef struct {
    uint16_t seq;
    uint16_t len;
    uint8_t  data[VOICE_MAX_BITSTREAM];
} voice_pkt_t;

typedef struct {
    QueueHandle_t rx_q;      /* Modem -> Voice task (downlink 20ms AMR packets) */
    QueueHandle_t tx_q;      /* Voice task -> Modem (uplink 20ms AMR packets) */
    QueueHandle_t done_q;    /* Completion summary back to app task */
    int           sample_rate;
    int           frame_10ms;
    int           frame_20ms;
} voice_ctx_t;

typedef struct {
    int      rc;
    int      fp_ok;
    uint32_t stack_unused_words;
    uint32_t ticks_elapsed;
    float    rx_rms;
    float    mic_rms;
    float    tx_rms;
} voice_report_t;

static float voice_rms(const int16_t *x, int n) {
    double acc = 0.0;
    for (int i = 0; i < n; i++) {
        double v = (double)x[i];
        acc += v * v;
    }
    return (n > 0) ? (float)sqrt(acc / (double)n) : 0.0f;
}

static void gen_tone_frame(int16_t *dst, int n, int sr, int frame_idx, float f1, float f2, float amp) {
    const float two_pi = 6.28318530718f;
    int base = frame_idx * n;
    for (int i = 0; i < n; i++) {
        float t = (float)(base + i) / (float)sr;
        float s = 0.6f * sinf(two_pi * f1 * t) + 0.4f * sinf(two_pi * f2 * t);
        dst[i] = (int16_t)(amp * s);
    }
}

static __attribute__((noinline)) int voice_fp_guard(const uint32_t pat[16],
                                                    int (*fn)(voice_ctx_t *, voice_report_t *),
                                                    voice_ctx_t *ctx,
                                                    voice_report_t *rep) {
    uint32_t now[16];
    int rc;
    __asm__ volatile ("vldm %0, {d8-d15}" : : "r"(pat)
                     : "d8", "d9", "d10", "d11", "d12", "d13", "d14", "d15", "memory");
    rc = fn(ctx, rep);
    __asm__ volatile ("vstm %0, {d8-d15}" : : "r"(now)
                     : "d8", "d9", "d10", "d11", "d12", "d13", "d14", "d15", "memory");
    rep->fp_ok = (memcmp(now, pat, sizeof(now)) == 0) ? 1 : 0;
    return rc;
}

static int voice_pipeline_body(voice_ctx_t *ctx, voice_report_t *rep) {
    static uint8_t s_3a_mem[1024] __attribute__((aligned(8)));
    static int16_t s_rx_20ms[VOICE_MAX_FRAME_20M];
    static int16_t s_tx_20ms[VOICE_MAX_FRAME_20M];
    static int16_t s_mic_10ms[VOICE_MAX_FRAME_10M];
    static int16_t s_out_10ms[VOICE_MAX_FRAME_10M];
    static int16_t s_near_10ms[VOICE_MAX_FRAME_10M];
    static int16_t s_delay_ring[VOICE_DELAY_RING];

    memset(s_delay_ring, 0, sizeof(s_delay_ring));

    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, ctx->sample_rate);
    cfg.frame_ms = 10;
    cfg.aec_tail_ms = 64;
    cfg.aec_delay_ms = 15;
    cfg.enable_aec = 1;
    cfg.enable_ns = 1;
    cfg.enable_agc = 1;

    size_t need = alg_3a_get_mem_size(&cfg);
    if (need > sizeof(s_3a_mem)) return -1;
    alg_3a_ctx_t *st_3a = alg_3a_init(&cfg, s_3a_mem, sizeof(s_3a_mem));
    if (!st_3a) return -2;

#if AMR_ENABLE_WB
    void *dec = D_IF_init();
    void *enc = E_IF_init();
#else
    void *dec = Decoder_Interface_init();
    void *enc = Encoder_Interface_init(0);
#endif
    if (!dec || !enc) {
        alg_3a_deinit(st_3a);
        return -3;
    }

    const int delay_samples = (ctx->sample_rate * 15) / 1000; /* 15 ms echo path */
    int wr = 0;
    double rx_e = 0.0, mic_e = 0.0, tx_e = 0.0;
    int n_eval = 0;

    TickType_t t0 = xTaskGetTickCount();
    TickType_t last = t0;

    for (int t = 0; t < VOICE_TICKS_10MS; t++) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(10));

        /* Every 20ms (even ticks): pop downlink AMR packet and decode to 20ms PCM */
        if ((t & 1) == 0) {
            voice_pkt_t rx_pkt;
            if (xQueueReceive(ctx->rx_q, &rx_pkt, pdMS_TO_TICKS(200)) != pdPASS) {
                rep->rc = -4;
                goto cleanup;
            }
#if AMR_ENABLE_WB
            D_IF_decode(dec, rx_pkt.data, s_rx_20ms, 0);
#else
            Decoder_Interface_Decode(dec, rx_pkt.data, s_rx_20ms, 0);
#endif
        }

        const int16_t *far_10ms = &s_rx_20ms[(t & 1) * ctx->frame_10ms];

        /* Simulate near-end speech (last 10 ticks) + 15ms acoustic echo from far_10ms */
        if (t >= 20) {
            gen_tone_frame(s_near_10ms, ctx->frame_10ms, ctx->sample_rate, t, 520.0f, 1240.0f, 3500.0f);
        } else {
            memset(s_near_10ms, 0, (size_t)ctx->frame_10ms * sizeof(int16_t));
        }

        for (int i = 0; i < ctx->frame_10ms; i++) {
            s_delay_ring[wr & (VOICE_DELAY_RING - 1)] = far_10ms[i];
            int16_t echo = (int16_t)((int32_t)s_delay_ring[(wr - delay_samples) & (VOICE_DELAY_RING - 1)] * 6 / 10);
            int32_t m = (int32_t)echo + (int32_t)s_near_10ms[i];
            if (m > 32767) m = 32767;
            if (m < -32768) m = -32768;
            s_mic_10ms[i] = (int16_t)m;
            wr++;
        }

        if (alg_3a_process(st_3a, far_10ms, s_mic_10ms, s_out_10ms) != 0) {
            rep->rc = -5;
            goto cleanup;
        }

        if (t >= 10 && t < 20) {
            /* Single-talk echo window for RMS reporting */
            rx_e += (double)voice_rms(far_10ms, ctx->frame_10ms);
            mic_e += (double)voice_rms(s_mic_10ms, ctx->frame_10ms);
            tx_e += (double)voice_rms(s_out_10ms, ctx->frame_10ms);
            n_eval++;
        }

        /* Accumulate 2 x 10ms -> 20ms and encode uplink AMR packet */
        memcpy(&s_tx_20ms[(t & 1) * ctx->frame_10ms], s_out_10ms,
               (size_t)ctx->frame_10ms * sizeof(int16_t));

        if ((t & 1) == 1) {
            voice_pkt_t tx_pkt;
            memset(&tx_pkt, 0, sizeof(tx_pkt));
            tx_pkt.seq = (uint16_t)(t / 2);
#if AMR_ENABLE_WB
            int nbytes = E_IF_encode(enc, 2 /* 12.65k */, s_tx_20ms, tx_pkt.data, 0);
#else
            int nbytes = Encoder_Interface_Encode(enc, MR122, s_tx_20ms, tx_pkt.data, 0);
#endif
            if (nbytes <= 0 || nbytes > VOICE_MAX_BITSTREAM) {
                rep->rc = -6;
                goto cleanup;
            }
            tx_pkt.len = (uint16_t)nbytes;
            if (xQueueSend(ctx->tx_q, &tx_pkt, pdMS_TO_TICKS(200)) != pdPASS) {
                rep->rc = -7;
                goto cleanup;
            }
        }
    }

    rep->ticks_elapsed = (uint32_t)(xTaskGetTickCount() - t0);
    rep->rx_rms = (n_eval > 0) ? (float)(rx_e / n_eval) : 0.0f;
    rep->mic_rms = (n_eval > 0) ? (float)(mic_e / n_eval) : 0.0f;
    rep->tx_rms = (n_eval > 0) ? (float)(tx_e / n_eval) : 0.0f;
    rep->rc = 0;

cleanup:
#if AMR_ENABLE_WB
    D_IF_exit(dec);
    E_IF_exit(enc);
#else
    Decoder_Interface_exit(dec);
    Encoder_Interface_exit(enc);
#endif
    alg_3a_deinit(st_3a);
    return rep->rc;
}

static void voice_task_entry(void *arg) {
    voice_ctx_t *ctx = (voice_ctx_t *)arg;
    voice_report_t rep;
    uint32_t pat[16];

    memset(&rep, 0, sizeof(rep));
    vPortTaskUsesFPU();

    for (int i = 0; i < 16; i++) {
        pat[i] = 0x5A001234u + (uint32_t)i * 0x1020304u;
    }

    rep.rc = voice_fp_guard(pat, voice_pipeline_body, ctx, &rep);
    rep.stack_unused_words = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    (void)xQueueSend(ctx->done_q, &rep, pdMS_TO_TICKS(1000));
    vTaskDelete(NULL);
}

int test_voice_rtos_run(void) {
    static voice_ctx_t s_ctx;
    static int16_t s_far_20ms[VOICE_MAX_FRAME_20M];

#if AMR_ENABLE_WB
    s_ctx.sample_rate = 16000;
    s_ctx.frame_10ms = 160;
    s_ctx.frame_20ms = 320;
    const char *codec_name = "AMR-WB(12.65k)";
    const int expect_bytes = 33;
    void *feed_enc = E_IF_init();
#else
    s_ctx.sample_rate = 8000;
    s_ctx.frame_10ms = 80;
    s_ctx.frame_20ms = 160;
    const char *codec_name = "AMR-NB(12.2k)";
    const int expect_bytes = 32;
    void *feed_enc = Encoder_Interface_init(0);
#endif
    if (!feed_enc) return 1;

    s_ctx.rx_q = xQueueCreate(VOICE_CODEC_FRAMES, sizeof(voice_pkt_t));
    s_ctx.tx_q = xQueueCreate(VOICE_CODEC_FRAMES, sizeof(voice_pkt_t));
    s_ctx.done_q = xQueueCreate(1, sizeof(voice_report_t));
    if (!s_ctx.rx_q || !s_ctx.tx_q || !s_ctx.done_q) {
        return 1;
    }

    /* Pre-fill downlink queue with 15 x 20ms encoded far-end speech frames */
    for (int f = 0; f < VOICE_CODEC_FRAMES; f++) {
        voice_pkt_t pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.seq = (uint16_t)f;
        gen_tone_frame(s_far_20ms, s_ctx.frame_20ms, s_ctx.sample_rate, f, 380.0f, 940.0f, 6000.0f);
#if AMR_ENABLE_WB
        int nb = E_IF_encode(feed_enc, 2 /* 12.65k */, s_far_20ms, pkt.data, 0);
#else
        int nb = Encoder_Interface_Encode(feed_enc, MR122, s_far_20ms, pkt.data, 0);
#endif
        pkt.len = (uint16_t)nb;
        if (nb != expect_bytes || xQueueSend(s_ctx.rx_q, &pkt, 0) != pdPASS) {
            return 1;
        }
    }
#if AMR_ENABLE_WB
    E_IF_exit(feed_enc);
#else
    Encoder_Interface_exit(feed_enc);
#endif

    if (xTaskCreate(voice_task_entry, "voice", VOICE_STACK_WORDS, &s_ctx, VOICE_PRIORITY, NULL) != pdPASS) {
        return 1;
    }

    voice_report_t rep;
    memset(&rep, 0, sizeof(rep));
    if (xQueueReceive(s_ctx.done_q, &rep, pdMS_TO_TICKS(5000)) != pdPASS) {
        printf("[voice_rtos] FAILED: voice task timed out\r\n");
        return 1;
    }

    int tx_ok = 0;
    for (int f = 0; f < VOICE_CODEC_FRAMES; f++) {
        voice_pkt_t tx_pkt;
        if (xQueueReceive(s_ctx.tx_q, &tx_pkt, 0) == pdPASS &&
            tx_pkt.seq == (uint16_t)f && tx_pkt.len == (uint16_t)expect_bytes) {
            tx_ok++;
        }
    }

    vQueueDelete(s_ctx.rx_q);
    vQueueDelete(s_ctx.tx_q);
    vQueueDelete(s_ctx.done_q);

    uint32_t used_bytes = (VOICE_STACK_WORDS - rep.stack_unused_words) * 4u;
    int pass = (rep.rc == 0) && (rep.fp_ok == 1) && (tx_ok == VOICE_CODEC_FRAMES);

    printf("[voice_rtos] %dHz %s + 3A(%s/%s/%s): %d/%d frames (%u ticks), "
           "mic_rms=%.0f tx_rms=%.0f, stack_peak=%u/%u B, fp_ctx=%s -> %s\r\n",
           s_ctx.sample_rate, codec_name,
           alg_aec_name(), alg_ns_name(), alg_agc_name(),
           tx_ok, VOICE_CODEC_FRAMES, (unsigned)rep.ticks_elapsed,
           (double)rep.mic_rms, (double)rep.tx_rms,
           (unsigned)used_bytes, (unsigned)(VOICE_STACK_WORDS * 4u),
           rep.fp_ok ? "ok" : "CORRUPTED",
           pass ? "ok" : "FAILED");

    return pass ? 0 : 1;
}

#else
int test_voice_rtos_run(void) { return 0; }
#endif /* AMR_ENABLE_WB || AMR_ENABLE_NB */

#else
int test_voice_rtos_run(void) { return 0; }
#endif /* FREERTOS_ENABLE */
