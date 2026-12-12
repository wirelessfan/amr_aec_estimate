/***************************************************************************
@(#)Copyright(C)2026,BlueWave Technology Co,. LTD.
File name   : freertos_app.c
Description : FREERTOS_ENABLE=1 时的 main：初始化 GIC，建任务，起调度器。
              原有的自检和算法测试（app_run_tests）在 app 任务里跑，退出码不变。
              另有两个优先级更高的 fp 任务，周期性醒来做浮点运算，用来检查任务
              切换时浮点上下文有没有保存好（见 fp_guard_run）。
History:
***************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arm_neon.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "../app.h"
#include "../test/test_voice_rtos.h"
#include "bsp_gic.h"
#include "freertos_port.h"

/* 板子（make DEVICE=qemu_virt|u560，mk/device.mk） */
#if DEVICE_QEMU_VIRT
#define DEVICE_DESC            "qemu-system-arm -M virt -cpu cortex-a7"
#elif DEVICE_U560
#define DEVICE_DESC            "U560 (Cortex-A7, GIC-400)"
#else
#error "DEVICE_QEMU_VIRT or DEVICE_U560 must be 1 (make DEVICE=qemu_virt|u560)"
#endif

/* app 任务：栈和裸机时的主栈一样是 64 KB（测试里可能开大数组） */
#define APP_STACK_WORDS        (64 * 1024 / 4)
#define APP_PRIORITY           2

/* fp 任务：两个，同优先级，比 app 任务高，所以 app 跑测试时它们照样按时醒来 */
#define FP_TASK_COUNT          2
#define FP_STACK_WORDS         (4 * 1024 / 4)
#define FP_PRIORITY            3
#define FP_PERIOD_MS           20
#define FP_BURST_MS_IDLE       1      /* 测试期间：每 20 ms 忙 1 ms */
#define FP_STRESS_TICKS        3      /* 测试之后：两个任务同时忙满 3 个 tick，tick 应在它们之间轮转 */
#define QUEUE_LEN              8
#define REQUEST_ROUNDS         12
#define REPORT_COUNT           12

/* 退出码：4 = FreeRTOS 下面的这几项检查没过（tick / 队列 / 浮点上下文） */
#define RC_FREERTOS            4

/* 图样的种子，每个任务不一样 */
#define APP_SEED               0x11u
#define FP_SEED                0x22u

typedef struct {
    uint32_t seq;
    float32x4_t a;
} request_t;

typedef struct {
    uint32_t seq;
    uint32_t who;
    float32x4_t result;
} response_t;

typedef struct {
    uint32_t who;
    uint32_t iters;
    uint32_t switches;      /* 忙的这段时间里发生的任务切换次数 */
    float32x4_t acc;
} report_t;

typedef struct {
    uint32_t id;
    uint32_t runs;
    uint32_t pattern[16];
    char name[configMAX_TASK_NAME_LEN];
} fp_ctx_t;

static QueueHandle_t s_req[FP_TASK_COUNT];
static QueueHandle_t s_resp;
static QueueHandle_t s_report;

/* app 任务写、fp 任务读：0 = 测试期间（每 20 ms 忙 1 ms），1 = 测试之后（忙满 3 个 tick 并上报） */
static volatile uint32_t s_stress;

static uint32_t s_counts_per_ms;
static fp_ctx_t s_fp_ctx[FP_TASK_COUNT];

static uint32_t read_cntv(void)
{
    uint32_t lo;
    uint32_t hi;

    __asm__ volatile ("mrrc p15, 1, %0, %1, c14" : "=r"(lo), "=r"(hi));
    return lo;
}

/* 原来的退出码是 0 才改成 code，不让后面的检查盖掉测试本身的失败 */
static int set_rc(int rc, int code)
{
    return (rc != 0) ? rc : code;
}

/* 每个任务一组 16 个字的图样，互不相同 */
static void pattern_make(uint32_t pattern[16], uint32_t seed)
{
    int i;

    for (i = 0; i < 16; i++)
    {
        pattern[i] = seed * 0x9E3779B9u + (uint32_t)i * 0x41C64E6Du + 0x1234u;
    }
}

/*
 * 任务私有的浮点寄存器图样检查。
 *
 * d8-d15 是硬浮点 ABI 里由"被调用者保存"的浮点寄存器（AAPCS），编译器会把跨调用
 * 存活的浮点变量放在里面。先往里写一组只属于本任务的值，调 body()，回来后核对。
 * body 里做浮点运算，中间会被 tick 中断、别的任务抢占，也会阻塞等队列；
 * 任务切换时浮点上下文或任务栈没有保存好（比如用浮点的任务没调
 * vPortTaskUsesFPU()，或者中断里用了浮点寄存器），这里的值就会被改掉。
 *
 * 返回：body 的返回码；body 返回 0 而图样变了，返回 -1。
 *
 * 必须 noinline：被内联进调用者以后，两条 asm 之间就是调用者的一大段代码，编译器会在
 * 装入图样之后把自己的浮点常量放进 d8-d15（它们是被调用者保存的，可以跨调用一直放着），
 * 最后核对读到的就是这些常量，白白报失败。
 */
static __attribute__((noinline)) int fp_guard_run(const uint32_t pattern[16], int (*body)(void *), void *arg)
{
    uint32_t now[16];
    int rc;

    __asm__ volatile ("vldm %0, {d8-d15}" : : "r"(pattern)
                     : "d8", "d9", "d10", "d11", "d12", "d13", "d14", "d15", "memory");
    rc = body(arg);
    __asm__ volatile ("vstm %0, {d8-d15}" : : "r"(now)
                     : "d8", "d9", "d10", "d11", "d12", "d13", "d14", "d15", "memory");

    return (rc != 0) ? rc : ((memcmp(now, pattern, sizeof(now)) != 0) ? -1 : 0);
}

/* 故意不保存就把 d8-d15 清零，用来确认 fp_guard_run 真的查得出问题（见 app_task）。
 * 必须是 naked：普通函数里编译器会在入口保存这些被调用者寄存器、返回前恢复，就破坏不成了。 */
static void fp_clobber(void) __attribute__((naked));
static void fp_clobber(void)
{
    __asm__ volatile (
        "vmov.i32  q4, #0\n"
        "vmov.i32  q5, #0\n"
        "vmov.i32  q6, #0\n"
        "vmov.i32  q7, #0\n"
        "movs      r0, #0\n"
        "bx        lr");
}

static int fp_clobber_body(void *arg)
{
    (void)arg;

    fp_clobber();

    return 0;
}

/* 浮点忙循环里反复做的一步。结果只跟做过的次数有关，fp_replay() 用同样的算式
 * 重算一遍来核对。 */
static inline float32x4_t fp_step(float32x4_t v)
{
    return vmlaq_f32(vrev64q_f32(v), vdupq_n_f32(0.0001f), vdupq_n_f32(0.001f));
}

/* 忙到定时器计数走够 counts、并且 tick 计数走够 ticks 为止（填 0 的那一项不参与判断），
 * 返回做了多少次 fp_step，累加结果放在 *acc_out。按 tick 算的那一种不依赖主机快慢：
 * QEMU 投递定时器中断有抖动（Windows 上一个 tick 可能拖到几毫秒），也一定跨够 tick 数。 */
static uint32_t fp_busy(float32x4_t *acc_out, uint32_t counts, uint32_t ticks)
{
    const float32x4_t init = { 1.0f, 2.0f, 3.0f, 4.0f };
    float32x4_t v = init;
    float32x4_t acc = vdupq_n_f32(0.0f);
    TickType_t t0 = xTaskGetTickCount();
    uint32_t c0 = read_cntv();
    uint32_t iters = 0;

    while (((uint32_t)(read_cntv() - c0) < counts) ||
           ((uint32_t)(xTaskGetTickCount() - t0) < (TickType_t)ticks))
    {
        v = fp_step(v);
        acc = vaddq_f32(acc, v);
        iters++;
    }
    *acc_out = acc;

    return iters;
}

static float32x4_t fp_replay(uint32_t iters)
{
    const float32x4_t init = { 1.0f, 2.0f, 3.0f, 4.0f };
    float32x4_t v = init;
    float32x4_t acc = vdupq_n_f32(0.0f);
    uint32_t i;

    for (i = 0; i < iters; i++)
    {
        v = fp_step(v);
        acc = vaddq_f32(acc, v);
    }

    return acc;
}

/* 请求的载荷和 fp 任务对它做的运算。发送方用同样的算式算出期望值，逐位比对 */
static float32x4_t fp_request_value(uint32_t seq)
{
    const float32x4_t lanes = { 0.5f, 1.5f, 2.5f, 3.5f };

    return vmlaq_f32(lanes, lanes, vdupq_n_f32((float)seq));
}

static float32x4_t fp_transform(float32x4_t a)
{
    return vmlaq_f32(vmulq_n_f32(a, 0.5f), vrev64q_f32(a), vdupq_n_f32(0.25f));
}

static int vec_is_zero(uint32x4_t v)
{
    uint32_t w[4];

    vst1q_u32(w, v);

    return (w[0] | w[1] | w[2] | w[3]) == 0u;
}

static int fp_body(void *arg)
{
    fp_ctx_t *ctx = (fp_ctx_t *)arg;
    request_t req;
    response_t resp;
    report_t rep;
    float32x4_t acc;
    uint32_t sw0;

    /* 测试任务发来的请求：算完把结果放进应答队列（两个队列之间搬浮点数据） */
    while (xQueueReceive(s_req[ctx->id], &req, 0) == pdPASS)
    {
        resp.seq = req.seq;
        resp.who = ctx->id;
        resp.result = fp_transform(req.a);
        if (xQueueSend(s_resp, &resp, pdMS_TO_TICKS(1000)) != pdPASS)
        {
            return 1;
        }
    }

    sw0 = ulTaskSwitchIns;
    rep.who = ctx->id;
    if (s_stress == 0u)
    {
        (void)fp_busy(&acc, FP_BURST_MS_IDLE * s_counts_per_ms, 0u);

        return 0;
    }
    rep.iters = fp_busy(&rep.acc, 0u, FP_STRESS_TICKS);
    rep.switches = ulTaskSwitchIns - sw0;

    return (xQueueSend(s_report, &rep, pdMS_TO_TICKS(1000)) == pdPASS) ? 0 : 1;
}

static void fp_task(void *arg)
{
    fp_ctx_t *ctx = (fp_ctx_t *)arg;
    TickType_t last = xTaskGetTickCount();
    int rc;

    vPortTaskUsesFPU();
    for (;;)
    {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(FP_PERIOD_MS));
        rc = fp_guard_run(ctx->pattern, fp_body, ctx);
        if (rc != 0)
        {
            printf("\r\n[freertos] fp task %u: %s (after %u runs)\r\n", (unsigned)ctx->id,
                   (rc == -1) ? "FPU context check failed (d8-d15 changed)" : "queue error",
                   (unsigned)ctx->runs);
            fflush(stdout);
            exit(RC_FREERTOS);
        }
        ctx->runs++;
    }
}

/* 1 kHz 的 tick 在走：vTaskDelay(10 ms) 应该过 10 个 tick 回来。顺带量一下每个 tick
 * 实际用了多少定时器计数（应该是 CNTFRQ / 1000 加上一点中断处理的开销）。 */
static int check_tick(int rc)
{
    TickType_t t0 = xTaskGetTickCount();
    TickType_t t1;
    uint32_t c0 = read_cntv();
    uint32_t c1;
    uint32_t ticks;
    uint32_t per_tick;

    vTaskDelay(pdMS_TO_TICKS(10));
    c1 = read_cntv();
    t1 = xTaskGetTickCount();
    ticks = (uint32_t)(t1 - t0);
    per_tick = (ticks != 0u) ? ((c1 - c0) / ticks) : 0u;
    printf("[freertos] tick    : vTaskDelay(10 ms) took %u ticks, %u timer counts per tick (expect about %u)\r\n",
           (unsigned)ticks, (unsigned)per_tick, (unsigned)s_counts_per_ms);
    /* 比 62500 快是配置错了（比如一次定时器中断打了两个 tick）。慢一些不算错：QEMU 投递
     * 定时器中断有抖动，Windows 上一个 tick 拖到两三毫秒是常事。 */
    if ((ticks < 10u) || (ticks > 50u) || (per_tick < (s_counts_per_ms - s_counts_per_ms / 10u)))
    {
        printf("[freertos] FAILED  : tick is not running at 1000 Hz\r\n");
        rc = set_rc(rc, RC_FREERTOS);
    }

    return rc;
}

/* 队列往返：app 任务往两个 fp 任务各发一个请求，然后阻塞等应答（这时 fp 任务才能跑）。
 * 核对序号、是谁答的、浮点结果逐位相同。 */
static int check_queue(int rc)
{
    request_t req;
    response_t resp;
    uint32_t got = 0;
    uint32_t seq;
    int i;
    int k;

    for (i = 0; i < REQUEST_ROUNDS; i++)
    {
        for (k = 0; k < FP_TASK_COUNT; k++)
        {
            req.seq = (uint32_t)(i * FP_TASK_COUNT + k);
            req.a = fp_request_value(req.seq);
            if (xQueueSend(s_req[k], &req, pdMS_TO_TICKS(1000)) != pdPASS)
            {
                printf("[freertos] FAILED  : request %u not sent\r\n", (unsigned)req.seq);
                return set_rc(rc, RC_FREERTOS);
            }
        }
        for (k = 0; k < FP_TASK_COUNT; k++)
        {
            if (xQueueReceive(s_resp, &resp, pdMS_TO_TICKS(2000)) != pdPASS)
            {
                printf("[freertos] FAILED  : no response in round %d\r\n", i);
                return set_rc(rc, RC_FREERTOS);
            }
            seq = resp.seq;
            if ((seq >= (uint32_t)(REQUEST_ROUNDS * FP_TASK_COUNT)) ||
                (resp.who != (seq % FP_TASK_COUNT)) || ((got & (1u << seq)) != 0u) ||
                !vec_is_zero(veorq_u32(vreinterpretq_u32_f32(resp.result),
                                       vreinterpretq_u32_f32(fp_transform(fp_request_value(seq))))))
            {
                printf("[freertos] FAILED  : bad response (seq=%u from fp%u)\r\n",
                       (unsigned)seq, (unsigned)resp.who);
                return set_rc(rc, RC_FREERTOS);
            }
            got |= 1u << seq;
        }
    }
    if (got != ((1u << (REQUEST_ROUNDS * FP_TASK_COUNT)) - 1u))
    {
        printf("[freertos] FAILED  : responses missing (0x%x)\r\n", (unsigned)got);
        return set_rc(rc, RC_FREERTOS);
    }
    printf("[freertos] queue   : %u requests round-tripped through the fp tasks, results match\r\n",
           (unsigned)(REQUEST_ROUNDS * FP_TASK_COUNT));

    return rc;
}

/* 两个 fp 任务同时忙满 3 个 tick：同优先级的任务应该被 tick 轮转。app 任务这时阻塞在
 * 等上报，所以 fp 任务在忙的时候被打断，只可能是让给了另一个 fp 任务。
 * 每次做完报上来：做了多少次浮点运算、累加结果、忙的期间发生了多少次任务切换。
 * 结果重算一遍核对，对得上说明它们被打断、切换回来以后浮点寄存器和栈还是自己的；
 * 切换次数大于 0 说明确实轮转了。 */
static int check_fp_tasks(int rc)
{
    report_t rep;
    uint32_t runs[FP_TASK_COUNT] = {0u};
    uint32_t switches[FP_TASK_COUNT] = {0u};
    uint32_t iters = 0;
    int bad = 0;
    int k;

    s_stress = 1;

    for (k = 0; k < REPORT_COUNT; k++)
    {
        if (xQueueReceive(s_report, &rep, pdMS_TO_TICKS(2000)) != pdPASS)
        {
            break;
        }
        if (rep.who < FP_TASK_COUNT)
        {
            runs[rep.who]++;
            switches[rep.who] += rep.switches;
        }
        iters += rep.iters;
        if (!vec_is_zero(veorq_u32(vreinterpretq_u32_f32(rep.acc),
                                   vreinterpretq_u32_f32(fp_replay(rep.iters)))))
        {
            bad++;
        }
    }

    s_stress = 0;
    printf("[freertos] fp tasks : %d reports (%u from fp0, %u from fp1), %u fp iterations,"
           " %u + %u task switches while busy\r\n",
           k, (unsigned)runs[0], (unsigned)runs[1], (unsigned)iters,
           (unsigned)switches[0], (unsigned)switches[1]);

    if ((k != REPORT_COUNT) || (runs[0] == 0u) || (runs[1] == 0u) || (bad != 0) || (iters == 0u))
    {
        printf("[freertos] FAILED  : fp task results are not reproducible after task switches\r\n");
        return set_rc(rc, RC_FREERTOS);
    }
    if ((switches[0] == 0u) || (switches[1] == 0u))
    {
        printf("[freertos] FAILED  : the two fp tasks did not time-slice\r\n");
        return set_rc(rc, RC_FREERTOS);
    }

    return rc;
}

static int app_body(void *arg)
{
    TickType_t t0 = xTaskGetTickCount();
    int rc;

    (void)arg;

    rc = app_run_tests();
    printf("[freertos] tests   : %u ticks passed while the tests ran\r\n",
           (unsigned)(xTaskGetTickCount() - t0));

    if (test_voice_rtos_run() != 0)
    {
        rc = set_rc(rc, RC_FREERTOS);
    }

    rc = check_tick(rc);
    rc = check_queue(rc);
    rc = check_fp_tasks(rc);

    return rc;
}

static void app_task(void *arg)
{
    static uint32_t s_pattern[16];
    char list[512];
    int rc;

    (void)arg;
    vPortTaskUsesFPU();      /* 用到浮点之前必须先调，printf 的 %f 也算 */
    pattern_make(s_pattern, APP_SEED);

    /* 先确认这个检查本身是好的：故意把 d8-d15 清零，fp_guard_run 必须报 -1 */
    if (fp_guard_run(s_pattern, fp_clobber_body, NULL) != -1)
    {
        printf("[freertos] FAILED  : the FPU context check does not notice a clobbered d8-d15\r\n");
        exit(RC_FREERTOS);
    }

    rc = fp_guard_run(s_pattern, app_body, NULL);
    if (rc == -1)
    {
        printf("[freertos] FAILED  : app task FPU context check failed (d8-d15 changed)\r\n");
        rc = RC_FREERTOS;
    }
    else if (rc == 0)
    {
        printf("[freertos] fp ctx  : app task kept its d8-d15 across every task switch\r\n");
    }

    printf("[freertos] heap    : %u bytes free now, %u bytes at worst\r\n",
           (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize());
    printf("[freertos] app task: %u words of its stack never used\r\n",
           (unsigned)uxTaskGetStackHighWaterMark(NULL));
    vTaskList(list);
    printf("[freertos] tasks   :\r\n%s", list);

    printf("[freertos] done, exit code %d\r\n", rc);
    fflush(stdout);
    exit(rc);
}

int freertos_run(void)
{
    BaseType_t ret;
    uint32_t hz;
    int i;

    hz = freertos_timer_hz();
    s_counts_per_ms = hz / 1000u;

    printf("\r\n[freertos] FreeRTOS %s, %s\r\n", tskKERNEL_VERSION_NUMBER, DEVICE_DESC);
    printf("[freertos] gic     : distributor at 0x%08lx, %lu priority levels,"
           " FromISR API at priority %lu\r\n",
           configINTERRUPT_CONTROLLER_BASE_ADDRESS, (unsigned long)configUNIQUE_INTERRUPT_PRIORITIES,
           (unsigned long)configMAX_API_CALL_INTERRUPT_PRIORITY);
    printf("[freertos] timer   : CNTFRQ=%lu Hz, tick %lu Hz, FreeRTOS heap %lu bytes\r\n",
           (unsigned long)hz, (unsigned long)configTICK_RATE_HZ, (unsigned long)configTOTAL_HEAP_SIZE);

    /* 中断控制器：处理函数表、优先级宽度、PMR/BPR（调度器启动时会检查这两项） */
    bsp_gic_init();

    s_resp = xQueueCreate(QUEUE_LEN, sizeof(response_t));
    s_report = xQueueCreate(QUEUE_LEN, sizeof(report_t));
    if ((s_resp == NULL) || (s_report == NULL))
    {
        return 6;
    }

    for (i = 0; i < FP_TASK_COUNT; i++)
    {
        s_fp_ctx[i].id = (uint32_t)i;
        pattern_make(s_fp_ctx[i].pattern, FP_SEED + (uint32_t)i);
        snprintf(s_fp_ctx[i].name, sizeof(s_fp_ctx[i].name), "fp%d", i);
        s_req[i] = xQueueCreate(QUEUE_LEN, sizeof(request_t));
        if (s_req[i] == NULL)
        {
            return 6;
        }
        ret = xTaskCreate(fp_task, s_fp_ctx[i].name, FP_STACK_WORDS, &s_fp_ctx[i], FP_PRIORITY, NULL);
        if (ret != pdPASS)
        {
            return 6;
        }
    }
    ret = xTaskCreate(app_task, "app", APP_STACK_WORDS, NULL, APP_PRIORITY, NULL);
    if (ret != pdPASS)
    {
        return 6;
    }

    vTaskStartScheduler();

    /* 只有堆不够、建不出空闲任务或定时器任务时才会走到这里 */
    printf("[freertos] FAILED  : scheduler could not start (FreeRTOS heap too small)\r\n");

    return 6;
}
