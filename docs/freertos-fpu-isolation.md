# FreeRTOS 单线程 FPU/NEON 隔离与 `freertos_bw` 集成指南

面向 **Cortex-A7（`freertos_bw`，FreeRTOS V10.3.1，全工程 `-mfloat-abi=hard -mfpu=neon`，`configUSE_TASK_FPU_SUPPORT = 1`）** 的语音任务接入与三道防线设计：**单线程收敛 + 编译期反汇编门禁 + 运行期 `FPEXC.EN` 硬件防呆**。

> 本仓库保留 `src/freertos/kernel/` 与 `freertos_bw` 原样一致，不在本仓直接修改内核源码；下文第 3 节给出可直接合入 `freertos_bw` 的精确补丁。

## 1. 现状与三大隐患

在 `configUSE_TASK_FPU_SUPPORT = 1` 模式下，任务初始栈中的 `ulPortTaskHasFPUContext = 0`，只有显式调用 `vPortTaskUsesFPU()` 的任务才会在 `portSAVE_CONTEXT` / `portRESTORE_CONTEXT` 中保存/恢复 `D0–D31 + FPSCR`（每次切换 260 B 栈空间）。这在全工程 `-mfloat-abi=hard -mfpu=neon` 下存在三类静默破坏风险：

1. **漏调 `vPortTaskUsesFPU()`**：业务任务调用浮点运算或 `printf("%f")` 却未声明 FPU 上下文，会直接覆盖语音任务的 `D0–D31`。
2. **编译器隐式 NEON 生成（不止 `-O3`，`-O2` 同样中招）**：
   - GCC 在 `-O3` 下会对纯整数循环启用 `-ftree-vectorize`；
   - **本仓库实测发现**：即使在 `-O2` 下，GCC 10.3.1 也会将 FreeRTOS 内核 `stream_buffer.c` 中 36 字节结构体清零（`memset`）内联展开为 `vmov.i32 q8, #0` + `vst1.8 {d16-d17}`（共 **12 条 NEON 指令**，分布在 `xStreamBufferGenericCreate` / `vStreamBufferDelete` / `xStreamBufferReset`），直接污染调用任务的 `d16–d17`！
3. **Hard-float/NEON multilib 的 libc 泄漏**：即使非语音任务完全不写浮点 C 代码，链接 `hard + neon` 版 newlib 仍可能通过标准库函数引入 NEON/VFP 指令。本仓库实测反汇编审计已发现 **`newlib` 的 `memchr` 包含 22 条 NEON 指令与 6 条 VFP 指令**。

此外，现有 `src/freertos/kernel/portable/GCC/ARM_CA7/portASM.s` 在 `ulPortTaskHasFPUContext == 0` 时仅跳过 `VPUSH/VPOP`，**并未关闭硬件 `FPEXC.EN`（bit 30）**，导致上述误触不会报错，而是以极难复现的音质爆音或计算错乱呈现。

## 2. 单线程语音任务接入规范（已实测）

将全双工语音链（**AMR-WB/NB 解码 → 20 ms 拆 10 ms → 宽带 3A（AEC/NS/AGC）→ 10 ms 拼 20 ms → AMR-WB/NB 编码**）收敛在**单一高优先级 FreeRTOS 语音任务**中执行，其余路由/控制/BSP 任务保持零 FPU/NEON：

- **任务入口**：在执行任何浮点、NEON 或 `printf("%f")` 之前，第一行调用 `vPortTaskUsesFPU()`。
- **节拍模型**：使用 `vTaskDelayUntil(&last, pdMS_TO_TICKS(10))` 驱动 10 ms 3A 节拍；偶数拍从下行队列取 20 ms AMR 包解码并切片，奇数拍拼满 20 ms 上行 PCM 编码入队。
- **ISR 隔离**：`FreeRTOS_IRQ_Handler` 默认回调应用提供的 `vApplicationIRQHandler`（不保存 `D0–D31`），严禁在 ISR、tick 钩子或 GIC 分发路径中使用浮点/NEON。若确有 ISR 需要浮点，需改用 `vApplicationFPUSafeIRQHandler`（`portASM.s` 第 288–303 行会自动保存/恢复 260 B FPU 现场）。
- **参考实现与实测资源（`src/test/test_voice_rtos.c`，QEMU Cortex-A7）**：
  - 链路：`16 kHz AMR-WB (12.65k) + SpeexDSP(float) 64 ms 3A`（通过 `alg_3a_init` 静态外层句柄），与两个同优先级 NEON 抢占任务 `fp0`/`fp1` 并发运行 30 个 10 ms 节拍（15 帧 20 ms 语音）。
  - 栈高水位峰值：**`11,044 B / 16,384 B`**（建议语音任务栈按 **16 KB** 配置，留 ~5.3 KB 安全余量）。
  - 内存预算：外层 `alg_3a_ctx_t` 静态句柄 `712 B`；后端堆（或静态池）64 ms 尾长约 `83–84 KB`、128 ms 尾长约 `106–107 KB`。
  - 寄存器守护：`d8–d15` 图样跨全部 30 拍抢占 100% 完好（`fp_ctx=ok`）。

## 3. 运行期硬件防呆补丁：`FPEXC.EN`（bit 30）门控

为防止非语音任务因漏调 `vPortTaskUsesFPU()`、`-O3` 自动向量化或 `memchr` 等 libc 函数静默污染 `D0–D31`，建议在 `freertos_bw` 的 `ARM_CA7` 端口落地以下两处最小改动：

### 3.1 `portASM.s`（`portRESTORE_CONTEXT`，第 102–112 行）

在恢复任务上下文时，按 `ulPortTaskHasFPUContext` 同步切换 `FPEXC.EN`（bit 30 = `0x40000000`）：

```asm
	/* Is there a floating point context to restore? */
	LDR		R0, ulPortTaskHasFPUContextConst
	POP		{R1}
	STR		R1, [R0]
	CMP		R1, #0

	/* Hardware FPU/NEON gate: enable FPEXC.EN only for FPU-enabled tasks */
	MOVNE	R2, #0x40000000
	MOVEQ	R2, #0
	VMSR	FPEXC, R2

	/* Restore the floating point context, if any. */
	POPNE	{R0}
	VPOPNE	{D16-D31}
	VPOPNE	{D0-D15}
	VMSRNE	FPSCR, R0
```

效果：切换到非 FPU 任务时，`FPEXC.EN` 自动清零。该任务一旦执行任何 VFP/NEON 指令，CPU 立即进入 **Undefined Instruction 异常**，配合异常栈回溯可在开发阶段 100% 捕获违规调用点。

> 注意：`portSAVE_CONTEXT` 中仅在 `ulPortTaskHasFPUContext != 0` 时执行 `FMRXNE/VPUSHNE`，此时当前任务必然已使能 `FPEXC.EN = 1`，无需改动 `portSAVE_CONTEXT`。

### 3.2 `port.c`（`vPortTaskUsesFPU`，第 482–492 行）

启用上述硬件门控后，任务刚启动时 `FPEXC.EN == 0`，因此在 `vPortTaskUsesFPU()` 写 `FPSCR` **之前**必须先置位 `FPEXC.EN`，且放在临界区内避免中间被抢占：

```c
void vPortTaskUsesFPU( void )
{
    uint32_t ulInitialFPSCR = 0;
    uint32_t ulFPEXC = 0x40000000UL; /* FPEXC.EN = 1 (bit 30) */

    taskENTER_CRITICAL();
    {
        ulPortTaskHasFPUContext = pdTRUE;
        __asm volatile ( "VMSR FPEXC, %0" :: "r" ( ulFPEXC ) : "memory" );
        __asm volatile ( "FMXR FPSCR, %0" :: "r" ( ulInitialFPSCR ) : "memory" );
    }
    taskEXIT_CRITICAL();
}
```

## 4. 编译期防线与自动化审计门禁（`make audit-isolation`）

硬件门控负责运行期兜底，编译期则通过以下两项规则在构建阶段阻断泄漏：

1. **编译选项约束（核心：`-mgeneral-regs-only`）**：
   - 对非语音模块（FreeRTOS 内核、BSP、路由/协议栈）追加 **`-mgeneral-regs-only`**（已在本仓库 `Makefile` 的 `$(NO_FPU_OBJS)` 落地）。
   - 实测 `readelf -A` 确认：`-mgeneral-regs-only` 保留与 `-mfloat-abi=hard -mfpu=neon` **完全一致的 EABI 链接属性**（`Tag_ABI_VFP_args: VFP registers`），可直接无缝链接；同时在编译期彻底禁止 `-O2` `memset/memcpy` NEON 展开、`-O3` 自动向量化以及误写浮点代码。
   - 仅对语音/3A 目录不加 `-mgeneral-regs-only`，允许使用硬件 VFP/NEON。
2. **反汇编自动化门禁**：
   - `scripts/audit-disasm.py --no-fpu OBJ [OBJ ...]` 支持对单个或多个 `.o`/`.elf` 逐函数反汇编审计，要求 **NEON = 0 且 VFP = 0**（仅豁免 `vmrs`/`vmsr` 系统寄存器访问，如 `vPortTaskUsesFPU`）。
   - `Makefile` 已新增 `make audit-isolation` 目标，并自动挂载到 `make check`，默认审计：
     - 裸机与公共层：`console.o`、`semihost.o`、`syscalls.o`
     - `FREERTOS_ENABLE=1` 时追加：FreeRTOS 内核全部 8 个 `.o`（`tasks.o`、`queue.o`、`list.o`、`timers.o`、`event_groups.o`、`stream_buffer.o`、`heap_4.o`、`port.o`）及板级 `bsp_gic.o`、`freertos_hooks.o`。
   - 后续 `freertos_bw` 集成 MiFi 路由业务模块时，直接将非语音 `.o` 清单追加到 `NO_FPU_OBJS` 即可纳入 CI 阻断。
