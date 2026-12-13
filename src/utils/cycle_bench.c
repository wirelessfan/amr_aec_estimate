#include "cycle_bench.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "alg_3a.h"
#include "fwp_dsp.h"

#ifndef AMR_ENABLE_WB
#define AMR_ENABLE_WB 1
#endif

#if AMR_ENABLE_WB
#include "dec_if.h"
#include "enc_if.h"
#endif

#if defined(__riscv)
#if defined(RV32_ACE)
#include "rv32_ace.h"
const char *cycle_bench_source_name(void) { return "CSR->mcycle+ACE(0x7C0)"; }
#else
const char *cycle_bench_source_name(void) { return "CSR->mcycle"; }
#endif
uint32_t    cycle_bench_target_mhz(void)  { return 400u; }

uint32_t cycle_bench_read(void) {
    uint32_t c;
    __asm__ volatile ("rdcycle %0" : "=r"(c));
#if defined(RV32_ACE)
    c += ace_read_extra_cycles();
#endif
    return c;
}

static uint32_t cycle_bench_elapsed(uint32_t t0, uint32_t t1) {
    return (t1 - t0);
}

static void cycle_counter_enable(void) {
    /* mcycle is always enabled in M-mode on QEMU virt rv32 */
}
#elif defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_7M__)

#define COREDEBUG_DEMCR   (*(volatile uint32_t *)0xE000EDFCu)
#define DWT_CTRL          (*(volatile uint32_t *)0xE0001000u)
#define DWT_CYCCNT        (*(volatile uint32_t *)0xE0001004u)
#define DEMCR_TRCENA      (1u << 24)
#define DWT_CTRL_CYCCNT   (1u << 0)

#define SYSTICK_CTRL      (*(volatile uint32_t *)0xE000E010u)
#define SYSTICK_LOAD      (*(volatile uint32_t *)0xE000E014u)
#define SYSTICK_VAL       (*(volatile uint32_t *)0xE000E018u)
#define SYSTICK_CTRL_EN   (1u << 0)
#define SYSTICK_CTRL_CLK  (1u << 2)

static int      s_use_systick = 0;
static uint32_t s_systick_scale = 1u;

const char *cycle_bench_source_name(void) {
    return s_use_systick ? "SysTick->VAL(scaled)" : "DWT->CYCCNT";
}
uint32_t    cycle_bench_target_mhz(void)  { return 384u; }

uint32_t cycle_bench_read(void) {
    if (s_use_systick) {
        return (0x00FFFFFFu - (SYSTICK_VAL & 0x00FFFFFFu));
    }
    return DWT_CYCCNT;
}

static uint32_t cycle_bench_elapsed(uint32_t t0, uint32_t t1) {
    if (s_use_systick) {
        return ((t1 - t0) & 0x00FFFFFFu) * s_systick_scale;
    }
    return (t1 - t0);
}

static void cycle_counter_enable(void) {
    volatile uint32_t sink = 0u;
    s_use_systick = 0;
    s_systick_scale = 1u;
    COREDEBUG_DEMCR |= DEMCR_TRCENA;
    __asm__ volatile ("dsb" ::: "memory");
    DWT_CYCCNT = 0u;
    DWT_CTRL |= DWT_CTRL_CYCCNT;
    __asm__ volatile ("dsb; isb" ::: "memory");

    uint32_t c0 = DWT_CYCCNT;
    for (uint32_t i = 0; i < 64u; i++) sink += i;
    if ((DWT_CYCCNT - c0) > 0u) {
        (void)sink;
        return;
    }

    /* DWT->CYCCNT unmodeled (e.g. QEMU mps2-an386): fall back to SysTick.
     * Calibrate against a deterministic 10000-iteration 4-insn loop (40000 insns)
     * so QEMU -icount shift=0 (25 MHz SysTick vs 1 GHz icount => scale=40)
     * reports 1:1 instruction cycles directly. */
    SYSTICK_CTRL = 0u;
    SYSTICK_LOAD = 0x00FFFFFFu;
    SYSTICK_VAL  = 0u;
    SYSTICK_CTRL = SYSTICK_CTRL_EN | SYSTICK_CTRL_CLK;
    __asm__ volatile ("dsb; isb" ::: "memory");

    uint32_t s0 = SYSTICK_VAL & 0x00FFFFFFu;
    __asm__ volatile (
        "movw r0, #10000\n"
        "1: nop\n"
        "   nop\n"
        "   subs r0, r0, #1\n"
        "   bne 1b\n"
        ::: "r0", "cc"
    );
    uint32_t s1 = SYSTICK_VAL & 0x00FFFFFFu;
    uint32_t ticks = (s0 - s1) & 0x00FFFFFFu;
    if (ticks > 0u) {
        s_use_systick = 1;
        /* 40000 instructions / ticks (rounded) */
        uint32_t sc = (40000u + (ticks / 2u)) / ticks;
        s_systick_scale = (sc > 0u) ? sc : 1u;
    }
    (void)sink;
}

#else /* Cortex-A7 / ARMv7-A PMU */

const char *cycle_bench_source_name(void) { return "PMU->PMCCNTR"; }
uint32_t    cycle_bench_target_mhz(void)  { return 800u; }

uint32_t cycle_bench_read(void) {
    uint32_t v;
    __asm__ volatile ("mrc p15, 0, %0, c9, c13, 0" : "=r"(v));
    return v;
}

static uint32_t cycle_bench_elapsed(uint32_t t0, uint32_t t1) {
    return (t1 - t0);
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
    for (uint32_t i = 0; i < 256u; i++) {
        sink += i;
    }
    (void)sink;
    uint32_t c1 = cycle_bench_read();
    return (cycle_bench_elapsed(c0, c1) > 0u) ? 1 : 0;
}

static void print_stage(const char *label, uint64_t total_cyc, uint32_t max_cyc, int n_frames_20ms) {
    /* 1 frame = 20 ms => 50 frames/sec => MCPS = avg_cyc_per_20ms * 50 / 1e6 */
    double avg_cyc = (n_frames_20ms > 0) ? ((double)total_cyc / (double)n_frames_20ms) : 0.0;
    double avg_mcps = (avg_cyc * 50.0) / 1.0e6;
    double max_mcps = ((double)max_cyc * 50.0) / 1.0e6;
    double pct = (avg_mcps / (double)cycle_bench_target_mhz()) * 100.0;
    printf("[bench  ] %-22s avg=%9.0f cyc/20ms (%6.2f MCPS, %5.1f%% @%uMHz)  max=%9lu cyc (%6.2f MCPS)\r\n",
           label, avg_cyc, avg_mcps, pct, (unsigned)cycle_bench_target_mhz(),
           (unsigned long)max_cyc, max_mcps);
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
#if defined(__riscv) && defined(RV32_ACE)
    uint32_t ace_ex0 = ace_read_extra_cycles();
#endif
    for (int f = 0; f < n_frames_20ms; f++) {
        uint32_t t0 = cycle_bench_read();
        alg_3a_process(st, far20, mic20, s_out);
        alg_3a_process(st, far20 + 160, mic20 + 160, s_out + 160);
        uint32_t dt = cycle_bench_elapsed(t0, cycle_bench_read());
        total += (uint64_t)dt;
        if (dt > max_c) max_c = dt;
    }

    char label[32];
    snprintf(label, sizeof(label), "3A 16k tail=%dms", tail_ms);
    print_stage(label, total, max_c, n_frames_20ms);
#if defined(__riscv) && defined(RV32_ACE)
    {
        uint32_t dex = ace_read_extra_cycles() - ace_ex0;
        uint64_t raw_tot = (total > (uint64_t)dex) ? (total - (uint64_t)dex) : 0u;
        double raw_mcps = (((double)raw_tot / (double)n_frames_20ms) * 50.0) / 1.0e6;
        double ex_mcps  = (((double)dex / (double)n_frames_20ms) * 50.0) / 1.0e6;
        printf("[bench  ]   -> raw_mcycle=%6.2f MCPS (1-cyc pipe) + ace_0x7c0=%5.2f MCPS (2-cyc pen)\r\n",
               raw_mcps, ex_mcps);
    }
#endif
    alg_3a_deinit(st);
}


#if defined(BENCH_STRESS) && BENCH_STRESS
static void sort_u32(uint32_t *a, int n) {
    for (int i = 1; i < n; i++) {
        uint32_t key = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > key) {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = key;
    }
}

static void gen_dynamic_frame(int frame_idx, uint32_t *lcg, int16_t *far20, int16_t *mic20) {
    /* 4 regimes cycling every 25 frames: active ST, double-talk, high-level burst, low noise */
    int regime = (frame_idx / 25) & 3;
    int far_shift = (regime == 2) ? 2 : (regime == 3) ? 6 : 3;
    int near_add  = (regime == 1) ? 1 : 0;
    for (int i = 0; i < 320; i++) {
        *lcg = (*lcg) * 1664525u + 1013904223u;
        int32_t f = ((int32_t)((*lcg) >> 16)) >> far_shift;
        *lcg = (*lcg) * 1664525u + 1013904223u;
        int32_t n = near_add ? (((int32_t)((*lcg) >> 16)) >> 3) : 0;
        int32_t m = (f * 6) / 10 + n;
        if (m > 32767) m = 32767;
        if (m < -32768) m = -32768;
        far20[i] = (int16_t)f;
        mic20[i] = (int16_t)m;
    }
}

static void print_stress_stats(const char *label, uint32_t *samples, int n) {
    uint64_t tot = 0u;
    for (int i = 0; i < n; i++) tot += samples[i];
    sort_u32(samples, n);
    double avg_mcps = (((double)tot / (double)n) * 50.0) / 1.0e6;
    double p95_mcps = ((double)samples[(n * 95) / 100] * 50.0) / 1.0e6;
    double p99_mcps = ((double)samples[(n * 99) / 100] * 50.0) / 1.0e6;
    double max_mcps = ((double)samples[n - 1] * 50.0) / 1.0e6;
    double pct_avg  = (avg_mcps / (double)cycle_bench_target_mhz()) * 100.0;
    double pct_max  = (max_mcps / (double)cycle_bench_target_mhz()) * 100.0;
    printf("[stress ] %-24s avg=%6.2f MCPS (%4.1f%%)  p95=%6.2f  p99=%6.2f  max=%6.2f MCPS (%4.1f%% @%uMHz)\r\n",
           label, avg_mcps, pct_avg, p95_mcps, p99_mcps, max_mcps, pct_max,
           (unsigned)cycle_bench_target_mhz());
}

static void bench_stress_suite(void) {
    enum { N_STRESS = 200 };
    static uint32_t s_cyc[N_STRESS];
    static uint32_t s_dec_cyc[N_STRESS];
    static int16_t  s_far[320], s_mic[320], s_out[320], s_dec[320];
    static uint8_t  s_bit[64];
    static uint8_t  s_mem[1024] __attribute__((aligned(8)));

    printf("[stress ] 200 frames x 20ms (4.0s dynamic ST/DT/burst/noise), target=%u MHz, source=%s\r\n",
           (unsigned)cycle_bench_target_mhz(), cycle_bench_source_name());

#if AMR_ENABLE_WB
    void *enc = E_IF_init();
    void *dec = D_IF_init();
    if (enc && dec) {
        uint32_t lcg = 0xCAFEBABEu;
        for (int f = 0; f < 5; f++) {
            gen_dynamic_frame(f, &lcg, s_far, s_mic);
            E_IF_encode(enc, 8 /* 23.85k */, s_far, s_bit, 0);
            D_IF_decode(dec, s_bit, s_dec, 0);
        }
        for (int f = 0; f < N_STRESS; f++) {
            gen_dynamic_frame(f, &lcg, s_far, s_mic);
            uint32_t t0 = cycle_bench_read();
            E_IF_encode(enc, 8 /* 23.85k */, s_far, s_bit, 0);
            s_cyc[f] = cycle_bench_elapsed(t0, cycle_bench_read());

            t0 = cycle_bench_read();
            D_IF_decode(dec, s_bit, s_dec, 0);
            s_dec_cyc[f] = cycle_bench_elapsed(t0, cycle_bench_read());
        }
        print_stress_stats("AMR-WB 23.85k Enc", s_cyc, N_STRESS);
        print_stress_stats("AMR-WB 23.85k Dec", s_dec_cyc, N_STRESS);
    }
    if (enc) E_IF_exit(enc);
    if (dec) D_IF_exit(dec);

    static fwp_dsp_ctx_t s_fwp;
    static int16_t s_ref[320], s_dac[320], s_txc[320];
    const int modes[2] = { 2, 8 };
    const char *names[2] = { "FD 12.65k+3A+FWP(128m)", "FD 23.85k+3A+FWP(128m)" };
    for (int m = 0; m < 2; m++) {
        fwp_dsp_init(&s_fwp, 16000, FWP_PROFILE_HANDSFREE);
        fwp_dsp_config_notch(&s_fwp, 1, 217.0f, 8.0f);
        alg_3a_config_t cfg;
        alg_3a_default_config(&cfg, 16000);
        cfg.frame_ms = 10;
        cfg.aec_tail_ms = 128;
        cfg.aec_delay_ms = 15;
        cfg.enable_aec = 1;
        cfg.enable_ns  = 1;
        cfg.enable_agc = 1;
        alg_3a_ctx_t *st = alg_3a_init(&cfg, s_mem, sizeof(s_mem));
        enc = E_IF_init();
        dec = D_IF_init();
        if (st && enc && dec) {
            uint32_t lcg = 0x13579BDFu + (uint32_t)m;
            for (int f = 0; f < 5; f++) {
                gen_dynamic_frame(f, &lcg, s_far, s_mic);
                alg_3a_process(st, s_far, s_mic, s_out);
                alg_3a_process(st, s_far + 160, s_mic + 160, s_out + 160);
                E_IF_encode(enc, modes[m], s_out, s_bit, 0);
                D_IF_decode(dec, s_bit, s_dec, 0);
            }
            for (int f = 0; f < N_STRESS; f++) {
                gen_dynamic_frame(f, &lcg, s_far, s_mic);
                uint32_t t0 = cycle_bench_read();
                D_IF_decode(dec, s_bit, s_dec, 0);
                fwp_dsp_process_rx(&s_fwp, s_dec, s_ref, s_dac, NULL, 320);
                fwp_dsp_process_tx(&s_fwp, s_mic, s_txc, NULL, 320);
                alg_3a_process(st, s_ref, s_txc, s_out);
                alg_3a_process(st, s_ref + 160, s_txc + 160, s_out + 160);
                E_IF_encode(enc, modes[m], s_out, s_bit, 0);
                s_cyc[f] = cycle_bench_elapsed(t0, cycle_bench_read());
            }
            print_stress_stats(names[m], s_cyc, N_STRESS);
        }
        if (enc) E_IF_exit(enc);
        if (dec) D_IF_exit(dec);
        if (st)  alg_3a_deinit(st);
    }
#endif
}
#endif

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
            uint32_t dt = cycle_bench_elapsed(t0, cycle_bench_read());
            enc_tot += (uint64_t)dt;
            if (dt > enc_max) enc_max = dt;

            t0 = cycle_bench_read();
            D_IF_decode(dec, s_bit, s_dec, 0);
            dt = cycle_bench_elapsed(t0, cycle_bench_read());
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
    {
        static fwp_dsp_ctx_t s_fwp;
        static int16_t s_ref[320], s_dac[320], s_tx[320];
        fwp_dsp_init(&s_fwp, 16000, FWP_PROFILE_HANDSFREE);
        fwp_dsp_config_notch(&s_fwp, 1, 217.0f, 8.0f);
        for (int f = 0; f < 3; f++) {
            fwp_dsp_process_rx(&s_fwp, s_far, s_ref, s_dac, NULL, 320);
            fwp_dsp_process_tx(&s_fwp, s_mic, s_tx, NULL, 320);
        }
        uint64_t fwp_tot = 0u;
        uint32_t fwp_max = 0u;
        for (int f = 0; f < n_frames_20ms; f++) {
            uint32_t t0 = cycle_bench_read();
            fwp_dsp_process_rx(&s_fwp, s_far, s_ref, s_dac, NULL, 320);
            fwp_dsp_process_tx(&s_fwp, s_mic, s_tx, NULL, 320);
            uint32_t dt = cycle_bench_elapsed(t0, cycle_bench_read());
            fwp_tot += (uint64_t)dt;
            if (dt > fwp_max) fwp_max = dt;
        }
        print_stage("FWP DSP (Tx+Rx+DRC)", fwp_tot, fwp_max, n_frames_20ms);
    }
#if defined(BENCH_STRESS) && BENCH_STRESS
    bench_stress_suite();
#endif
}
