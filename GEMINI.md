# GEMINI.md

给在这个仓库里工作的 AI agent 看的说明。

## 环境

- 宿主机：Linux x86_64，Debian 12（glibc 2.36），有 `make`、`python3`、`tar`、`xz`。
- 工具在 `tools/` 下，由 `make setup` 安装，不要修改：
  - `tools/gcc-arm-none-eabi`：gcc / g++ 10.3.1，binutils，newlib。带两个 multilib：
    `thumb/v7-a+simd/hard`（`MFPU=neon` 用）和 `thumb/v7ve+simd/hard`（`MFPU=neon-vfpv4` 用），
    没有 gdb。`-mfloat-abi=softfp` / `soft` 的库不在包里。
  - `tools/qemu/bin/qemu-system-arm`：QEMU 9.2.4。
- 目标：Cortex-A7 裸机程序，QEMU `-M virt -cpu cortex-a7`，C 代码编译成 Thumb-2，硬浮点
  VFP/NEON（`-mfloat-abi=hard`）。
- 用法细节看 `README.md`。

## 第一次

```sh
make setup && make check
```

`make check` 退出码为 0 说明环境是好的。

## 工作循环

1. 改 `src/` 下的代码。
2. `make` 编译。
3. `make run` 在 QEMU 里跑：串口输出直接打印，guest 的退出码就是 `make` 的退出码。
4. `make audit` 反汇编审计；`make size` 看段大小；`make disasm` 看完整反汇编。
5. 调整（改算法、加 `arm_neon.h` 内建函数、换 `OPT` / `MFPU`），回到第 2 步。

## 约定

- 编译参数在 `mk/toolchain.mk`。`-mthumb -mcpu=cortex-a7 -mfloat-abi=hard` 不要动；
  `MFPU` 可以在 `neon`（与产品固件一致）和 `neon-vfpv4`（A7 的真实 FPU）之间切换。
- 浮点必须走硬件 FPU。`make audit` 里出现 `__aeabi_fadd`、`__mulsf3`、`__fixsfsi` 之类的
  软浮点调用，就说明那段代码没用到 FPU，要查编译参数。
- 审计输出里的"提示：镜像里链进了 N 个软浮点库函数"不是失败，不用处理：newlib 的数学函数会引用
  `__aeabi_l2d`（ARMv7 没有 64 位整数转 double 的指令，硬浮点下也要调），libgcc 把它和软浮点
  后备例程放在同一个目标文件里，于是一起进了镜像，但没有代码调用它们。`sinf` / `cosf` / `sqrtf`
  照常用，不要为了这条提示去改算法代码。
- 改 `MFPU`、`OPT`、`CFLAGS_EXTRA`、`FREERTOS_ENABLE`、`DEVICE` 或模块开关后再 `make` 会自动整体重编，不用先 `make clean`。

## FreeRTOS 和板子

- `make FREERTOS_ENABLE=1 check`：起 FreeRTOS 调度器（freertos_bw 的同一份内核和 GCC/ARM_CA7 端口），
  `main.c` 里的测试改名成了 `app_run_tests()`，原样在 app 任务里跑（SYS 模式），之后还有几项自检。
  默认 `FREERTOS_ENABLE=0`，不编 FreeRTOS。
- **用浮点的任务第一件事是调 `vPortTaskUsesFPU()`**（端口是 `configUSE_TASK_FPU_SUPPORT 1`），
  否则任务切换后这个任务自己的浮点寄存器会变。中断服务程序里不要用浮点。
- 板子：`make DEVICE=qemu_virt`（默认）或 `u560`，代码里用 `#if DEVICE_QEMU_VIRT` / `#elif DEVICE_U560`。
  U560 的 FreeRTOS/GIC 配置已经按产品写好，但启动代码、链接脚本、串口还没移过来，`DEVICE=u560` 会报错。
- QEMU 的定时器中断有抖动（Windows 上一个 tick 可能有 2–4 ms），不要按毫秒做时间上的断言，按 tick 数做。
- 细节看 `src/freertos/README.md`。
- 想确认 NEON 是否生效，看 `make audit` 的 NEON 列（按函数统计向量指令数）。
- 程序结束用 `return code` / `exit(code)`，0 表示通过。不要死循环。
- 读宿主机上的文件（测试矢量等）用标准 stdio，经 semihosting，路径相对仓库根目录。
- QEMU 的时间不是目标板周期数，不能拿 `make run` 的耗时当性能结论。
