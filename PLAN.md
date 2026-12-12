# 开发计划与协作规则（Gemini 评估分支）

目标：在 **Cortex-A7（800 MHz，MiFi 路由已占 ~500 MHz，剩余 ~300 MHz，底层 FreeRTOS）** 上评估 **AMR-WB（16 kHz）+ 宽带 AEC（64–128 ms 尾长）**，为通过 **运营商 3GPP TS 26.131 / 26.132 声学认证** 提供可量化的算力、内存、ABI 隔离与集成方案。

## 1. Debian 12 沙箱基线验收（基于 `c46fe60`）

- **工具链与 QEMU**：`arm-none-eabi-gcc 10.3.1` 与 `xPack QEMU 9.2.4` 在 Debian 12（`glibc 2.36`）实跑通过，`libresolv-2.28.so` 无运行异常，`scripts/elf-deps.py` 报告 `OK`。
- **默认构建与审计（`MFPU=neon`）**：`make clean && make check` 全部通过（`RAM 19280 B`，`EXITCODE=0`，`make audit` 报告 0 处软浮点调用，除启动/异常向量外全为 Thumb-2）。
- **本分支顺手修复的 1 个脚本问题**：
  - 在 `scripts/run-qemu.sh` 顶部补充 `cd "$(dirname "$0")/.."`（与 `setup-tools.sh` 一致），避免在带 `BASH_ENV` 的非交互子 shell 中工作目录偏移导致 semihosting 相对路径 `build/release/selftest.txt` 打开失败。
- **实测发现的 1 个工具包 multilib 缺口（需维护者确认）**：
  - GCC 10.3.1 下 `-mthumb -mcpu=cortex-a7 -mfpu=neon -mfloat-abi=hard` 命中 `thumb/v7-a+simd/hard`（已打包）；
  - 但 **`MFPU=neon-vfpv4` 实际命中 `thumb/v7ve+simd/hard`**（不在当前裁剪包内），因此 `make MFPU=neon-vfpv4` 链接会报 `cannot find -lm / -lc_nano`。后续如需直接评估 `neon-vfpv4`，可在 `scripts/pack-tools.py` 补留 `thumb/v7ve+simd/hard`，或在链接阶段单独传 `-mfpu=neon`（仅编译 `.o` 时开 `neon-vfpv4`）。

## 2. 分阶段开发计划

### Phase 1：AMR-WB 编解码集成与静态/功能评估
- **目录**：`src/amr/`、`src/test/`
- **内容**：
  1. 集成开源无 OS 依赖实现（优先 `vo-amrwbenc` + `opencore-amr`），打通 16 kHz / 20 ms（320 采样点）全双工编解码通路，覆盖 12.65 kbps 与 23.85 kbps 两个 VoLTE 典型码率。
  2. 通过 semihosting 读写宿主机的 16 kHz PCM 与测试矢量（含 3GPP TS 26.174 标准矢量比对），验证编解码比特精确性。
  3. 同步对比 **`MFPU=neon`**（与 `freertos_bw` 一致）与 **`MFPU=neon-vfpv4`**（Cortex-A7 真实 FPU，带 `vfma`）两组构建，输出：
     - `make size` 及 `.map` 分模块 Flash（`.text`/`.rodata`）与 SRAM（`.data`/`.bss`）账本；
     - `make audit` 的 NEON/VFP 指令分布与零软浮点审计；
     - 热点函数识别（自相关、LPC/ISP、固定码本搜索、合成滤波）及 NEON intrinsics 优化评估。

### Phase 2：宽带 AEC（64–128 ms）与 3A 管线评估
- **目录**：`src/alg/`、`src/utils/`、`src/test/`
- **内容**：
  1. 在 `src/alg/` 搭建 16 kHz / 10 ms 帧处理管线（对齐 20 ms AMR-WB 帧边界），定义无 OS 依赖的纯 C 适配接口（`get_mem_size / init / process`），同时兼容开源与后续商用 3A 静态库（如 Alango / ForteMedia / 国内 3GPP 认证库）。
  2. 开源基线：评估去 POSIX/无锁裁剪版 **WebRTC AEC3（或轻量频域 PBFDAF + NLP）** 在 64 ms 与 128 ms 尾长下的内存占用、栈峰值与 NEON 利用率。
  3. 用脚本生成确定性合成回声测试矢量（单讲回声、双讲 Double-Talk、固定/微漂移延时、轻微非线性削波），在 QEMU 下跑回归测试，输出 ERLE 与残余回声量化对比，并明确与 3GPP TS 26.132 暗室指标（TCLw、P.502、BGN、SLR/RLR 频响掩膜）的差距清单。

### Phase 3：单线程 NEON 隔离与 `freertos_bw` 集成设计
- **内容**：
  1. **ABI 路线对齐**：
     - 当前最小工具链只包含 `thumb/v7-a+simd/hard` 单一 multilib。若 `freertos_bw` 希望**非语音线程彻底禁用 VFP/NEON**（`-mfloat-abi=soft`）而仅语音线程启用 NEON（`-mfloat-abi=softfp -mfpu=neon`），需通过 `scripts/pack-tools.py` 增补 `softfp/soft` multilib，或确认全工程统一 `hard` 配合编译器禁用向量化 + 硬件门控的可行性。
  2. **硬件防呆门控**：交付基于 Cortex-A7 **`FPEXC.EN`（bit 30）** 的 FreeRTOS 任务切换门控方案（切入语音线程置 1，切入其他线程与 ISR 置 0），并在 `scripts/audit-disasm.py` 中补充“非语音模块零 VFP/NEON 指令”审计模式。

### Phase 4：真板周期精确测速交接（800 MHz Cortex-A7）
- **内容**：
  - 由于 QEMU 不做周期精确仿真，在 `src/utils/` 交付轻量级硬件 **PMU `PMCCNTR` 测速桩**与 100 帧（2 秒语音）基准测试入口。
  - 在 800 MHz Cortex-A7 真板上配合 MiFi 满载路由打流，实测 AMR-WB + AEC 的真实 MHz 消耗、`MFPU=neon` vs `neon-vfpv4` 收益、以及 10 ms 音频任务最大调度抖动，形成最终上板决策报告。

## 3. 分支与双 AI 协作规则

1. **分支边界**：
   - `main` 保持受保护，所有实验和开发在 `exp/gemini-*` 分支（当前为 `exp/gemini-amrwb-aec`）推进，审阅后再合并回 `main`，绝不向 `main` 直接推送或强推。
2. **代码与工具边界**：
   - 不修改 `packages/` 和 `tools/`；不擅自更改 `mk/toolchain.mk` 中的核心编译选项（`-mthumb -mcpu=cortex-a7 -mfloat-abi=hard`）。若因 ABI 评估需要新增选项，通过 `CFLAGS_EXTRA` / 新建评估 target 或在 PR 说明中先确认。
   - 新增源码严格按现有目录归类：`src/amr/`（编解码）、`src/alg/`（AEC/NS/EQ/DRC）、`src/utils/`（公共工具/PMU/缓冲）、`src/test/`（测试驱动与回归用例）。
3. **每次 Push 的质量门禁**：
   - 推送前必须在本地通过 `make check`（退出码 `0` 且 `make audit` 报告 **0 处软浮点调用**）。
   - Commit Message 简要写明本次改动目标、`make size` 关键内存变化，以及遗留问题或需要另一方（人类/另一 AI）确认的事项。
4. **测试矢量与大文件控制**：
   - 不向 Git 主分支提交 >1 MB 的音频文件或二进制工具包；短测试矢量尽量由 Python 脚本确定性生成，大测试集放本地忽略目录或 GitHub Releases。
5. **交接约定**：
   - 每个 Phase 完成后在分支根目录或对应目录更新实测数据表（编译参数、`.text`/`.rodata`/`.bss` 大小、NEON 指令数、测试结论），方便另一端 AI 或真板工程师直接拉取复现。
