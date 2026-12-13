/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : main.c
Description : AMR-NB / AMR-WB + AEC 评估工程入口。确认在 QEMU virt（Cortex-A7）上
              基础环境、VFP/NEON、semihosting 以及 AMR-NB / AMR-WB 编解码自检通过。
History:
***************************************************************************/

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

#include "semihost.h"
#include "test_amr.h"
#include "test_alg.h"
#include "utils/cycle_bench.h"

#ifndef BENCH_FRAMES
#define BENCH_FRAMES 50
#endif

/* Makefile 传入：semihosting 文件自检用的文件和内容 */
#ifndef SELFTEST_FILE
#define SELFTEST_FILE           "build/release/selftest.txt"
#define SELFTEST_TEXT           "amr_aec-semihosting-selftest-0123456789"
#endif

#if defined(__thumb__)
#define IS_THUMB                1
#else
#define IS_THUMB                0
#endif

#if defined(__ARM_NEON__)
#define IS_NEON                 1
#else
#define IS_NEON                 0
#endif

#if defined(__ARM_FEATURE_FMA)
#define HAS_FMA                 1
#else
#define HAS_FMA                 0
#endif

/* 点积的两个版本：标量走 VFP，NEON 走向量。给 make audit 当对照样本。 */
#define DOT_LEN                 8

static float dot_scalar(const float *a, const float *b, int n)
{
    float acc = 0.0f;
    int i;

    for (i = 0; i < n; i++)
    {
        acc += a[i] * b[i];
    }

    return acc;
}

#if defined(__ARM_NEON__)
static float dot_neon(const float *a, const float *b, int n)
{
    float32x4_t acc = vdupq_n_f32(0.0f);
    float32x2_t sum;
    int i;

    for (i = 0; (i + 4) <= n; i += 4)
    {
        acc = vmlaq_f32(acc, vld1q_f32(&a[i]), vld1q_f32(&b[i]));
    }
    sum = vpadd_f32(vget_low_f32(acc), vget_high_f32(acc));

    return vget_lane_f32(sum, 0) + vget_lane_f32(sum, 1);
}
#elif defined(__ARM_FEATURE_DSP)
static int32_t dot_dsp_q15(const int16_t *a, const int16_t *b, int n)
{
    int32_t acc = 0;
    int i;

    for (i = 0; (i + 2) <= n; i += 2)
    {
        uint32_t va = (uint32_t)(uint16_t)a[i] | ((uint32_t)(uint16_t)a[i + 1] << 16);
        uint32_t vb = (uint32_t)(uint16_t)b[i] | ((uint32_t)(uint16_t)b[i + 1] << 16);
        __asm__ volatile ("smlad %0, %1, %2, %0" : "+r"(acc) : "r"(va), "r"(vb));
    }
    return acc;
}
#endif

#if defined(__riscv)
static uint32_t cpsr_read(void) { return 0u; }
static uint32_t midr_read(void) {
    uint32_t v;
    __asm__ volatile ("csrr %0, misa" : "=r"(v));
    return v;
}
static uint32_t far_read(int kind) { (void)kind; return 0u; }
#elif defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_7M__)
static uint32_t cpsr_read(void)
{
    uint32_t value;
    __asm__ volatile ("mrs %0, xpsr" : "=r"(value));
    return value;
}

static uint32_t midr_read(void)
{
    return *(volatile uint32_t *)0xE000ED00u; /* SCB->CPUID */
}

static uint32_t far_read(int kind)
{
    (void)kind;
    return *(volatile uint32_t *)0xE000ED28u; /* SCB->CFSR */
}
#else
static uint32_t cpsr_read(void)
{
    uint32_t value;

    __asm__ volatile ("mrs %0, cpsr" : "=r"(value));

    return value;
}

static uint32_t midr_read(void)
{
    uint32_t value;

    __asm__ volatile ("mrc p15, 0, %0, c0, c0, 0" : "=r"(value));

    return value;
}

static uint32_t far_read(int kind)
{
    uint32_t value = 0u;

    if (kind == 4)
    {
        __asm__ volatile ("mrc p15, 0, %0, c6, c0, 0" : "=r"(value));    /* DFAR */
    }
    else if (kind == 3)
    {
        __asm__ volatile ("mrc p15, 0, %0, c6, c0, 4" : "=r"(value));    /* IFAR */
    }

    return value;
}
#endif

/* 经 semihosting 读宿主机文件（Makefile 生成的 selftest.txt）。以后喂测试矢量走同一条路。 */
static int check_file_io(void)
{
    static const char expect[] = SELFTEST_TEXT "\n";
    char buf[sizeof(expect) + 1];
    FILE *fp;
    long size = -1;
    size_t n = 0;

    fp = fopen(SELFTEST_FILE, "rb");
    if (fp != NULL)
    {
        fseek(fp, 0, SEEK_END);
        size = ftell(fp);
        rewind(fp);
        n = fread(buf, 1u, sizeof(buf), fp);
        fclose(fp);
    }
    if ((size != (long)(sizeof(expect) - 1u)) || (n != sizeof(expect) - 1u) ||
        (memcmp(buf, expect, n) != 0))
    {
        return 1;
    }

    return 0;
}

/* 异常向量入口（startup.S）：r0=异常号 r1=LR_mode r2=SPSR_mode */
void exception_handler(unsigned kind, unsigned lr, unsigned spsr)
{
    static volatile uint32_t s_depth;
    static const char *const names[] =
    {
        "?", "undefined instruction", "svc", "prefetch abort",
        "data abort", "hyp/reserved", "irq", "fiq"
    };

    if (s_depth++ != 0u)
    {
        /* 退出路径上再出异常，多半是 semihosting 没使能 */
        printf("\r\nexception while exiting: QEMU 需要 -semihosting-config enable=on\r\n");
        for (;;)
        {
            __asm__ volatile ("wfi");
        }
    }

    printf("\r\n!!! exception: %s, LR=0x%08x, SPSR=0x%08x, FAR=0x%08x\r\n",
           (kind < 8u) ? names[kind] : names[0], (unsigned int)lr, (unsigned int)spsr,
           (unsigned int)far_read((int)kind));
    fflush(stdout);
    exit(2);
}

/* 全部自检和算法测试。裸机时由 main 调用；FREERTOS_ENABLE=1 时在 FreeRTOS 的任务里
 * 调用（src/freertos/freertos_app.c），任务用 SYS 模式。 */
int app_run_tests(void)
{
    static float s_a[DOT_LEN];
    static float s_b[DOT_LEN];
    /* volatile：挡住编译期常量折叠，保证点积真的在目标板上算 */
    static volatile uint32_t s_seed;
    float expect = 0.0f;
    float got_scalar;
    float got_neon;
    uint32_t cpsr = cpsr_read();
    uint32_t midr = midr_read();
    int rc = 0;
    int i;
    void *mem;

    for (i = 0; i < DOT_LEN; i++)
    {
        s_a[i] = (float)(i + 1 + (int)s_seed);
        s_b[i] = (float)(2 * (i + 1) + (int)s_seed);
        expect += s_a[i] * s_b[i];
    }
    got_scalar = dot_scalar(s_a, s_b, DOT_LEN);
#if defined(__ARM_NEON__)
    got_neon = dot_neon(s_a, s_b, DOT_LEN);
#else
    got_neon = got_scalar;
#endif

#if DEVICE_RISCV32_D25F
    printf("\r\n[amr_aec] hello from main: qemu-system-riscv32 -M virt -cpu rv32 (AndesCore D25F-class RV32IMAFDC)\r\n");
    (void)cpsr;
    printf("[amr_aec] cpu     : MISA=0x%08x (RV32IMAFDC, 32 GPRs, HW F+D FPU)\r\n", (unsigned int)midr);
#elif DEVICE_MPS2_AN386
    printf("\r\n[amr_aec] hello from main: qemu-system-arm -M mps2-an386 -cpu cortex-m4\r\n");
    printf("[amr_aec] cpu     : CPUID=0x%08x r%dp%d, xPSR=0x%08x (Thread mode)\r\n",
           (unsigned int)midr, (int)((midr >> 20) & 0xfu), (int)(midr & 0xfu), (unsigned int)cpsr);
#else
    printf("\r\n[amr_aec] hello from main: qemu-system-arm -M virt -cpu cortex-a7\r\n");
    /* MRS 读 CPSR 时 T 位恒为 0（架构规定执行状态位不可读），Thumb/ARM 以 __thumb__ 为准 */
    printf("[amr_aec] cpu     : MIDR=0x%08x r%dp%d, CPSR=0x%08x (%s)\r\n",
           (unsigned int)midr, (int)((midr >> 20) & 0xfu), (int)((midr >> 4) & 0xfu), (unsigned int)cpsr,
           ((cpsr & 0x1fu) == 0x13u) ? "SVC mode" :
           ((cpsr & 0x1fu) == 0x1fu) ? "SYS mode (FreeRTOS task)" : "other mode");
#endif
    printf("[amr_aec] build   : gcc %s, thumb=%d neon=%d fma=%d\r\n",
           __VERSION__, IS_THUMB, IS_NEON, HAS_FMA);

    /* %f 在 nano.specs 下要链接 _printf_float */
    printf("[amr_aec] printf  : int=%d hex=0x%08x str=%s float=%f (expect 1.500000)\r\n",
           -1234, 0x40000000u, "ok", (double)1.5f);

#if defined(__ARM_NEON__)
    printf("[amr_aec] dot     : scalar=%.3f neon=%.3f expect=%.3f\r\n",
           (double)got_scalar, (double)got_neon, (double)expect);
#elif defined(__ARM_FEATURE_DSP)
    {
        int16_t qa[DOT_LEN], qb[DOT_LEN];
        int32_t q_got;
        for (i = 0; i < DOT_LEN; i++) { qa[i] = (int16_t)s_a[i]; qb[i] = (int16_t)s_b[i]; }
        q_got = dot_dsp_q15(qa, qb, DOT_LEN);
        printf("[amr_aec] dot     : scalar=%.3f dsp_smlad=%ld expect=%.3f\r\n",
               (double)got_scalar, (long)q_got, (double)expect);
        if (q_got != (int32_t)expect) rc = 1;
    }
#else
    printf("[amr_aec] dot     : scalar=%.3f expect=%.3f\r\n",
           (double)got_scalar, (double)expect);
#endif
    if ((got_scalar != expect) || (got_neon != expect))
    {
        rc = 1;
    }

    mem = malloc(4096u);
    printf("[amr_aec] heap    : malloc(4096) -> %s\r\n", (mem != NULL) ? "ok" : "FAILED");
    if (mem == NULL)
    {
        rc = 1;
    }
    free(mem);

    printf("[amr_aec] clock   : semihost SYS_CLOCK = %ld ms\r\n", semihost_clock_ms());

    /* 文件自检失败多半是没开 semihosting，或不在仓库根目录运行 QEMU */
    if (check_file_io() != 0)
    {
        printf("[amr_aec] file    : read %s via semihosting -> FAILED"
               "（QEMU 要带 -semihosting-config enable=on，且在仓库根目录运行）\r\n", SELFTEST_FILE);
        rc = 1;
    }
    else
    {
        printf("[amr_aec] file    : read %s via semihosting -> ok\r\n", SELFTEST_FILE);
    }

    if (test_amr_run() != 0)
    {
        rc = 1;
    }

    if (test_alg_run() != 0)
    {
        rc = 1;
    }

    cycle_bench_run_voice(BENCH_FRAMES);

    printf("[amr_aec] done, exit code %d\r\n", rc);
#if defined(__riscv)
    printf("EXITCODE=%d\r\n", rc);
#endif

    return rc;
}

/* FREERTOS_ENABLE=1：起调度器，测试在任务里跑，不返回。否则照旧在 SVC 模式下直接跑 */
#if FREERTOS_ENABLE
int freertos_run(void);

int main(void)
{
    return freertos_run();
}
#else
int main(void)
{
    return app_run_tests();
}
#endif
