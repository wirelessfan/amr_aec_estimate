# amr_aec_estimate

评估 **Cortex-A7（Thumb-2 + VFP/NEON）** 上做 **AMR-WB + AEC（尾长 64–128 ms）**、
需要通过 3GPP VoLTE 语音声学 case 的方案与消耗。

目前是第一阶段的最小工程：一个能在 QEMU 里跑到 `main`、能 `printf` 的裸机程序，
加上"编译 → 运行 → 反汇编审计"的闭环脚本，以及开箱即用的交叉工具链和 QEMU。

## 快速开始

Linux x86_64（Debian 12 / Ubuntu，Gemini 沙箱），只需要 `make`、`python3`、`tar`、`xz`：

```sh
make setup     # 安装 tools/：arm-none-eabi-gcc 10.3.1 + qemu-system-arm 9.2.4
make check     # 编译 → QEMU 运行 → 反汇编审计，退出码 0 表示全部通过
```

两个 Linux 工具包随仓库放在 `packages/`（共 27 MB），`make setup` 不需要联网。

Windows（Git Bash）：

```sh
make setup TOOLS_PKG_DIR=dist   # dist/ 里是 Windows 包，不入库
make check
```

Windows 上的 `make`：用 `mingw32-make`（freertos_bw 的工具链目录里带了一个），
或者在 msys2 的 shell 里用 msys2 自带的 make。
不要在 Git Bash 里直接调 `C:\msys64\usr\bin\make.exe`：它和 Git Bash 是两套运行时，
变量和引号会被传坏。

## make 目标

| 目标 | 作用 |
| --- | --- |
| `make setup` | 把工具链和 QEMU 装到 `tools/`，重复执行会跳过已装好的 |
| `make` | 编译出 `build/<CONFIG>/amr_aec.elf` 和 `.bin` |
| `make run` | 在 QEMU 里跑，guest 的退出码就是 make 的退出码 |
| `make audit` | 反汇编审计：函数是 Thumb 还是 ARM、NEON / VFP 指令数、有没有软浮点调用 |
| `make disasm` | 生成带源码的完整反汇编 `build/<CONFIG>/amr_aec.lst` |
| `make size` | 各段大小 |
| `make check` | `make` + `run` + `audit` |
| `make gdb` | QEMU 带 gdbstub 停在入口，另开终端 `gdb` 连 `localhost:1234` |
| `make clean` | 删除 `build/` |

常用变量（命令行、环境变量或不入库的 `local.mk` 都可以设）：

| 变量 | 默认 | 说明 |
| --- | --- | --- |
| `CONFIG` | `release` | `release`（-O2）或 `debug`（-Og），决定输出目录 |
| `OPT` | `-O2` | 优化级别，例如 `make OPT=-Os` |
| `MFPU` | `neon` | `neon` 与产品固件一致（不生成 `vfma`）；`neon-vfpv4` 是 A7 的真实 FPU，会用上 `vfma` |
| `CFLAGS_EXTRA` | 空 | 追加编译参数 |
| `FREERTOS_ENABLE` | `0` | `1` 起 FreeRTOS 调度器，测试在任务里跑，见下面的 FreeRTOS 一节 |
| `DEVICE` | `qemu_virt` | 板子：`qemu_virt`（QEMU virt）或 `u560`（产品芯片，待适配）；代码里用宏 `DEVICE_QEMU_VIRT` / `DEVICE_U560` 区分 |
| `TOOLCHAIN_ROOT` | `tools/gcc-arm-none-eabi` | 指向别的工具链；目录里没有 gcc 就退回 PATH |
| `QEMU_SYSTEM_ARM` | `tools/qemu/bin/qemu-system-arm` | 指向别的 QEMU，比如自己编译的版本 |
| `QEMU_TIMEOUT` | `20` | guest 多久没退出算失败（秒） |
| `V=1` | `0` | 打印完整命令 |

改了 `MFPU`、`OPT`、`CFLAGS_EXTRA`、`FREERTOS_ENABLE`、`DEVICE` 或模块开关再 `make`，会自动整体重编
（`build/<CONFIG>/.flags` 记着上次用的参数），不用先 `make clean`。

## FreeRTOS

内核和 GCC/ARM_CA7 端口来自 freertos_bw（产品固件用的同一份，V10.3.1），默认不编：

```sh
make FREERTOS_ENABLE=1 check
```

原有的测试原样搬到 FreeRTOS 的 app 任务里跑（任务用 SYS 模式），之后再跑几项自检：tick、
队列往返、同优先级任务的时间片轮转、任务切换时浮点上下文有没有保存好。细节、和产品配置的
差别、用浮点的规矩（**用浮点的任务必须先调 `vPortTaskUsesFPU()`**）见 [src/freertos/README.md](src/freertos/README.md)。

板子由 `DEVICE` 选（`mk/device.mk`）。`qemu_virt` 是 QEMU 的 GICv2 模型，`u560` 是产品的 GIC-400，
两者地址和优先级位数不同，已经在 `FreeRTOSConfig.h`、`bsp_gic.c` 里用宏分开；U560 的启动代码、
链接脚本、串口还没移过来，`make DEVICE=u560` 会报错说明缺什么。

## 运行输出

```text
[amr_aec] hello from main: qemu-system-arm -M virt -cpu cortex-a7
[amr_aec] cpu     : MIDR=0x410fc075 r0p7, CPSR=0x600001d3 (SVC mode)
[amr_aec] build   : gcc 10.3.1 20210824 (release), thumb=1 neon=1 fma=0
[amr_aec] printf  : int=-1234 hex=0x40000000 str=ok float=1.500000 (expect 1.500000)
[amr_aec] dot     : scalar=408.000 neon=408.000 expect=408.000
[amr_aec] heap    : malloc(4096) -> ok
[amr_aec] clock   : semihost SYS_CLOCK = 6 ms
[amr_aec] file    : read build/release/selftest.txt via semihosting -> ok
[amr_aec] done, exit code 0

EXITCODE=0
== PASS（guest 退出码 0）
```

## 目录

```
Makefile            构建入口
mk/                 工具链查找与 Cortex-A7 编译参数、QEMU 运行参数、板子（device.mk）、FreeRTOS 开关（freertos.mk）
src/                startup.S 启动代码、main.c、串口、semihosting、newlib 系统调用重定向
src/freertos/       FreeRTOS 内核（kernel/，来自 freertos_bw）、配置、GIC 驱动、tick/钩子、FreeRTOS 下的入口
ld/                 链接脚本（QEMU virt，RAM @ 0x40000000）
scripts/            setup-tools.sh、run-qemu.sh、audit-disasm.py、elf-deps.py、pack-tools.py
packages/           随仓库提交的 Linux 最小工具包
tools/              make setup 安装出来的工具链和 QEMU（不入库）
```

## 程序怎么写

- `printf` 输出到 QEMU 串口（PL011），`-nographic` 下直接打到终端。nano 版 libc 默认不支持
  `%f`，工程里已经链接了 `_printf_float`。
- 读文件用标准 stdio（`fopen` / `fread`），经 semihosting 直接读宿主机文件，路径相对仓库根目录。
  以后喂测试矢量走这条路。调试文件读写：`make run CFLAGS_EXTRA=-DSEMIHOST_DEBUG`。
- 堆：`malloc` 可用，范围是 `_end` 到 `_heap_end`（RAM 顶部 64 KB 是 SVC 栈，栈底下还有 IRQ/FIQ/ABT/UND
  各一个栈）。要更多内存改链接脚本里的 `LENGTH` 和 `QEMU_MEMORY`。
- 程序结束用 `return code` 或 `exit(code)`：0 表示通过。不要死循环，否则要等 `QEMU_TIMEOUT`。
- 出异常会打印 `!!! exception: <类型>, LR=..., SPSR=..., FAR=...` 然后以退出码 2 结束。
- QEMU 的 semihosting 在 A-profile 上只认 `svc`（Thumb 下是 `svc 0xab`），`bkpt 0xab` 只对
  M-profile 有效。

## 工具包

| 包 | 来源 | 压缩后 | 最高 glibc 需求 |
| --- | --- | --- | --- |
| `gcc-arm-none-eabi-10.3.1-cortex-a7-hard-linux-x64.tar.xz` | Arm 官方 GNU Arm Embedded 10.3-2021.10（与 freertos_bw 同版本） | 17.0 MB | GLIBC_2.14 |
| `qemu-system-arm-9.2.4-linux-x64.tar.xz` | xPack QEMU Arm 9.2.4-1 | 10.1 MB | GLIBC_2.28 |

工具链保留了 gcc / g++ / binutils（含 objdump、readelf、nm、size）、LTO、newlib 头文件和
`-mcpu=cortex-a7 -mfloat-abi=hard` 用到的**两个** multilib。`-mthumb` / `-marm` 不影响选哪个目录，
由 `-mfpu` 决定（gcc 10.3.1 实测）：

| 编译参数 | gcc 选中的 multilib | 包里 |
| --- | --- | --- |
| `-mfpu=neon -mfloat-abi=hard` | `thumb/v7-a+simd/hard` | 有（`make` 默认） |
| `-mfpu=neon-vfpv4 -mfloat-abi=hard` | `thumb/v7ve+simd/hard` | 有（`make MFPU=neon-vfpv4`） |
| `-mfpu=neon -mfloat-abi=softfp` | `thumb/v7-a+simd/softfp` | 没有 |
| `-mfloat-abi=soft` | `thumb/v7-a/nofp` | 没有 |

去掉了 gdb（依赖 `libncurses.so.5`，Debian 12 上没有）、文档和其余 multilib。
要 softfp / soft 的库，需要用 `pack-tools.py --multilib <目录>` 重新打包。

QEMU 只留了 `qemu-system-arm` 和它自带的私有库（`libexec/`，RPATH 指向），无界面运行，
支持 `-M virt -cpu cortex-a7 -nographic`。

`python3 scripts/elf-deps.py tools/` 可以随时复查这两个包的 glibc 需求和缺库情况。

## 重新生成工具包

维护者操作。把四个官方包放到一个目录，然后：

```sh
python3 scripts/pack-tools.py all <官方包目录> dist
```

生成的 Linux 包拷到 `packages/`，再把新的 sha256 更新到 `scripts/tools-versions.sh`。
裁剪脚本是归档到归档处理，symlink / hardlink / 可执行位原样保留，在 Windows 上也能生成
Linux 的包。打包会校验内容总字节数、关键文件哈希、链接目标和必需文件。

## 验证情况

| 环境 | 结果 |
| --- | --- |
| Windows + Git Bash（`mingw32-make`），裁剪后的 Windows 包 | `make check`、`make MFPU=neon-vfpv4 check` 通过 |
| Ubuntu 22.04 x86_64（glibc 2.35），仓库自带的 Linux 包 | `make setup` 后 `make check`、`make MFPU=neon-vfpv4 check` 通过 |
| Debian 12（Gemini 沙箱，glibc 2.36） | 当前包 `make check`、`make MFPU=neon-vfpv4 check` 通过（Gemini 报告） |

QEMU 包里自带的 `libresolv-2.28.so` 依赖 glibc 的内部接口（`GLIBC_PRIVATE`），这是换 glibc
版本时唯一的风险点，在 Ubuntu 22.04 和 Debian 12 上实跑都没有问题。

## 限制

- QEMU 是功能级仿真，不做周期精确。`make run` 的时间、`SYS_CLOCK` 都不能当作目标板周期数。
- 反汇编审计只看静态指令，不是运行时统计。
- `MFPU` 默认 `neon`。Cortex-A7 硬件其实是 VFPv4，`make MFPU=neon-vfpv4` 会生成 `vfma`，
  评估 NEON 收益时建议两种都跑一下。只有用到浮点的代码才有区别，纯定点代码两种构建基本相同。
