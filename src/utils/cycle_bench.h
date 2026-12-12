#ifndef UTILS_CYCLE_BENCH_H
#define UTILS_CYCLE_BENCH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 跨架构硬件周期计数器抽象：
 *   - Cortex-M4 (ARMv7E-M): DWT->CYCCNT (0xE0001004)，需先置 CoreDebug->DEMCR.TRCENA
 *   - Cortex-A7 (ARMv7-A) : PMU PMCCNTR (CP15 c9, c13, 0)
 *
 * 在真实芯片或 QEMU -icount 模式下返回真实周期/指令计数；
 * 在默认非周期精确 QEMU 模式下（计数器返回 0），cycle_bench_init() 返回 0，不输出虚假数据。
 */
int         cycle_bench_init(void);
uint32_t    cycle_bench_read(void);
const char *cycle_bench_source_name(void);
uint32_t    cycle_bench_target_mhz(void);

/*
 * 运行 AMR-WB(12.65k) 编解码 + 3A(64ms / 128ms) 分项周期基准测试。
 * n_frames_20ms: 20 ms 语音帧数（例如 50 = 1.0 秒，100 = 2.0 秒）。
 * 仅在硬件周期计数器活跃时执行并打印 avg/max cycles 与折算 MHz；否则打印提示后直接返回。
 */
void        cycle_bench_run_voice(int n_frames_20ms);

#ifdef __cplusplus
}
#endif

#endif /* UTILS_CYCLE_BENCH_H */
