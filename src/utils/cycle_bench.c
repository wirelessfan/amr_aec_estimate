#include "cycle_bench.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "alg_3a.h"

#ifndef AMR_ENABLE_WB
#define AMR_ENABLE_WB 1
#endif

#if AMR_ENABLE_WB
#include "dec_if.h"
#include "enc_if.h"
#endif

#if defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_7M__)

#define COREDEBUG_DEMCR   (*(volatile uint32_t *)0xE000EDFCu)
#define DWT_CTRL          (*(volatile uint32_t *)0xE0001000u)
#define DWT_CYCCNT        (*(volatile uint32_t *)0xE0001004u)
#define DEMCR_TRCENA      (1u << 24)
#define DWT_CTRL_CYCCNT   (1u << 0)

const char *cycle_bench_source_name(void) { return "DWT->CYCCNT"; }
uint32_t    cycle_bench_target_mhz(void)  { return 384u; }

uint32_t cycle_bench_read(void) {
    return DWT_CYCCNT;
}

static void cycle_counter_enable(void) {
    COREDEBUG_DEMCR |= DEMCR_TRCENA;
    __asm__ volatile ("dsb" ::: "memory");
    DWT_CYCCNT = 0u;
    DWT_CTRL |= DWT_CTRL_CYCCNT;
    __asm__ volatile ("dsb; isb" ::: "memory");
}

#else /* Cortex-A7 / ARMv7-A PMU */

const char *cycle_bench_source_name(void) { return "PMU->PMCCNTR"; }
uint32_t    cycle_bench_target_mhz(void)  { return 800u; }

uint32_t cycle_bench_read(void) {
    uint32_t v;
    __asm__ volatile ("mrc p15, 0, %0, c9, c13, 0" : "=r"(v));
    return v;
}

static void cycle_counter_enable(void) {
    uint32_t val;
    /* Allow user-mode access (harmless in SVC/SYS) */
    __asm__ volatile ("mcr p15, 0, %0, c9, c14, 0" :: "r"(1u));
    /* Reset cycle counter (C=1) and enable PMU (E=1), divider D=0 (1:1 cycles) */
    __asm__ volatile ("mrc p15, 0, %0, c9, c12, 0" : "=r"(val));
    val = (val & ~(1u << 3)) | (1u << 2) | (1u << 0);
    __asm__ volatile ("mcr p15, 0, %0, c9, c12, 0" :: "r"(val));
    /* Enable PMCCNTR in PMCNTENSET (bit 31) */
    __asm__ volatile ("mcr p15, 0, %0, c9, c12, 1" :: "r"(1u << 31));
    __asm__ volatile ("isb" ::: "memory");
}

#endif

int cycle_bench_init(void) {
    volatile uint32_t sink = 0u;
    cycle_counter_enable();
    uint32_t c0 = cycle_bench_read();
    for (uint32_t i = 0; i < 64u; i++) {
        sink += i;
    }
    (void)sink;
    uint32_t c1 = cycle_bench_read();
    return ((c1 - c0) > 0u) ? 1 : 0;
}

static void print_stage(const char *label, uint64_t total_cyc, uint32_t max_cyc, int n_frames_20ms) {
    /* 1 frame = 20 ms => 50 frames/sec => MHz = avg_cyc_per_20ms * 50 / 1e6 */
    double avg_cyc = (n_frames_20ms > 0) ? ((double)total_cyc / (double)n_frames_20ms) : 0.0;
    double avg_mhz = (avg_cyc * 50.0) / 1.0e6;
    double max_mhz = ((double)max_cyc * 50.0) / 1.0e6;
    double pct = (avg_mhz / (double)cycle_bench_target_mhz()) * 100.0;
    printf("[bench  ] %-22s avg=%9.0f cyc/20ms (%6.2f MHz, %5.1f%% @%uMHz)  max=%9lu cyc (%6.2f MHz)\r\n",
           label, avg_cyc, avg_mhz, pct, (unsigned)cycle_bench_target_mhz(),
           (unsigned long)max_cyc, max_mhz);
}

static void bench_3a_tail(int tail_ms, int n_frames_20ms, const int16_t *far20, const int16_t *mic20) {
    static uint8_t s_mem[1024] __attribute__((aligned(8)));
    static int16_t s_out[320];

    alg_3a_config_t cfg;
    alg_3a_default_config(&cfg, 16000);
    cfg.frame_ms = 10;
    cfg.aec_tail_ms = tail_ms;
    cfg.aec_delay_ms = 15;
    cfg.enable_aec = 1;
    cfg.enable_ns = 1;
    cfg.enable_agc = 1;

    alg_3a_ctx_t *st = alg_3a_init(&cfg, s_mem, sizeof(s_mem));
    if (!st) return;

    /* Warmup 5 frames */
    for (int f = 0; f < 5; f++) {
        alg_3a_process(st, far20, mic20, s_out);
        alg_3a_process(st, far20 + 160, mic20 + 160, s_out + 160);
    }

    uint64_t total = 0u;
    uint32_t max_c = 0u;
    for (int f = 0; f < n_frames_20ms; f++) {
        uint32_t t0 = cycle_bench_read();
        alg_3a_process(st, far20, mic20, s_out);
        alg_3a_process(st, far20 + 160, mic20 + 160, s_out + 160);
        uint32_t dt = cycle_bench_read() - t0;
        total += (uint64_t)dt;
        if (dt > max_c) max_c = dt;
    }

    char label[32];
    snprintf(label, sizeof(label), "3A 16k tail=%dms", tail_ms);
    print_stage(label, total, max_c, n_frames_20ms);
    alg_3a_deinit(st);
}

void cycle_bench_run_voice(int n_frames_20ms) {
    if (n_frames_20ms <= 0) return;

    if (!cycle_bench_init()) {
        printf("[bench  ] %s inactive (not modeled in this QEMU machine; active on real silicon)\r\n",
               cycle_bench_source_name());
        return;
    }

    static int16_t s_far[320];
    static int16_t s_mic[320];
    static int16_t s_dec[320];
    static uint8_t s_bit[64];

    /* Deterministic pseudo-speech excitation (fixed-point, no libm overhead) */
    uint32_t lcg = 0x12345678u;
    for (int i = 0; i < 320; i++) {
        lcg = lcg * 1664525u + 1013904223u;
        int16_t x = (int16_t)((int32_t)(lcg >> 16) >> 3);
        s_far[i] = x;
        s_mic[i] = (int16_t)((x * 6) / 10);
    }

    printf("[bench  ] source=%s, frames=%d x 20ms (%.1fs 16kHz), target=%u MHz, 3A=(%s/%s/%s)\r\n",
           cycle_bench_source_name(), n_frames_20ms, (double)n_frames_20ms * 0.02,
           (unsigned)cycle_bench_target_mhz(), alg_aec_name(), alg_ns_name(), alg_agc_name());

#if AMR_ENABLE_WB
    void *enc = E_IF_init();
    void *dec = D_IF_init();
    if (enc && dec) {
        uint64_t enc_tot = 0u, dec_tot = 0u;
        uint32_t enc_max = 0u, dec_max = 0u;
        /* Warmup */
        for (int f = 0; f < 3; f++) {
            E_IF_encode(enc, 2 /* 12.65k */, s_far, s_bit, 0);
            D_IF_decode(dec, s_bit, s_dec, 0);
        }
        for (int f = 0; f < n_frames_20ms; f++) {
            uint32_t t0 = cycle_bench_read();
            E_IF_encode(enc, 2 /* 12.65k */, s_far, s_bit, 0);
            uint32_t dt = cycle_bench_read() - t0;
            enc_tot += (uint64_t)dt;
            if (dt > enc_max) enc_max = dt;

            t0 = cycle_bench_read();
            D_IF_decode(dec, s_bit, s_dec, 0);
            dt = cycle_bench_read() - t0;
            dec_tot += (uint64_t)dt;
            if (dt > dec_max) dec_max = dt;
        }
        print_stage("AMR-WB 12.65k Enc", enc_tot, enc_max, n_frames_20ms);
        print_stage("AMR-WB 12.65k Dec", dec_tot, dec_max, n_frames_20ms);
    }
    if (enc) E_IF_exit(enc);
    if (dec) D_IF_exit(dec);
#endif

    bench_3a_tail(64,  n_frames_20ms, s_far, s_mic);
    bench_3a_tail(128, n_frames_20ms, s_far, s_mic);
}
