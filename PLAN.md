# 开发计划与协作规则（Gemini 评估分支）

目标：在 **Cortex-A7（800 MHz，MiFi 路由已占 ~500 MHz，剩余 ~300 MHz，底层 FreeRTOS）** 上评估 **AMR-WB（16 kHz）+ 宽带 AEC（64–128 ms 尾长）**（及可选的 AMR-NB / NS / AGC），为通过 **运营商 3GPP TS 26.131 / 26.132 声学认证** 提供可量化的算力、内存、ABI 隔离与集成方案。

## 1. 环境验证与评审同步（已合入 `origin/main` 至 `5597c38`）

- **Debian 12 沙箱验收（新双 multilib 工具链 `9e04639`）**：`thumb/v7-a+simd/hard`（`MFPU=neon`）与 `thumb/v7ve+simd/hard`（`MFPU=neon-vfpv4`）均已实测通过 `make check`，`scripts/sync-flags.sh` 参数指纹自动重编生效。
- **已采纳的技术约束（来自 GLM 评审）**：
  1. **AMR-WB 按 3GPP TS 26.173 为定点实现**（浮点版为 TS 26.172，不采用），不涉及 FPU；因此 `MFPU=neon` vs `MFPU=neon-vfpv4`（`vfma`）对比放在 **Phase 2 的浮点 3A（`speexdsp(float)`、`webrtc_ns`）** 上进行。
  2. **`freertos_bw` 全工程已是 `-mfloat-abi=hard -mfpu=neon`**，无需补 `softfp/soft` multilib；真机集成的核心问题是 `configUSE_TASK_FPU_SUPPORT = 1` 下目前无人调用 `vPortTaskUsesFPU()`，语音任务使用 FPU/NEON 前必须先处理此项。
  3. **GCC `-O3` 会对纯整数循环自动向量化生成 NEON 指令**（`-O2` 不会），因此“非语音模块零 NEON”不能靠“不写浮点代码”保证，必须配合编译选项（非语音模块保持 `-O2` 或 `-fno-tree-vectorize`）+ 反汇编审计验证。

## 2. 分阶段开发计划与交付物清单

### Phase 1：AMR-WB（及可选 AMR-NB）编解码集成与验收 — **进行中（冒烟基线已通，待补正式验收）**
- **目录**：`src/amr/`、`mk/amr.mk`、`src/test/test_amr.c`
- **已完成（冒烟基线）**：
  - 集成 `opencore-amr`（AMR-NB 编解码 + AMR-WB 解码）与 `vo-amrwbenc`（AMR-WB 编码），纯 C99 零 C++ 运行时、符号隔离；已将 `vo-amrwbenc` 22.9 KB 查表全部加 `const` 迁入 `.rodata`（`.data = 0 B`）。
  - QEMU 8 组码率/DTX 环回冒烟通过，`make audit` 报告 0 软浮点。
- **待补齐交付物（补齐后方可标“已完成”）**：
  1. **3GPP TS 26.174 标准测试矢量比特精确比对（已入库 `test/ts26174/`，382 KB）**：`opencore-amrwb` 解码器 4 组（`T00_660/1265/2385` + `T23_1265`）100% 比特精确；`vo-amrwbenc` 编码器 `T00_1265`、`T00_2385`、`T23_1265` 100% 比特精确，`T00_660` 前 84 帧精确、第 84 帧起存在已知上游近似差异（已在 `test/ts26174/README.md` 记录）。
  2. **NB/WB 宏开关（已完成）**：支持 `AMR_ENABLE_NB=0|1` 与 `AMR_ENABLE_WB=0|1` 二选一或共存，未启用编解码器不参与编译链接。
  3. **ARMv7 NEON 优化评估**：当前入库的 `vo-amrwbenc` 为纯 C 版（尚未引入上游 `src/asm/ARMV7/*_neon.s`），后续评估引入 NEON 汇编内核的收益与热点函数（自相关、LPC/ISP、固定码本搜索、合成滤波）。

### Phase 2：宽带 AEC（64–128 ms）与 3A 管线评估 — **进行中（模块化框架与冒烟已通，待补核心声学交付物）**
- **目录**：`src/alg/`、`mk/alg.mk`、`src/test/test_alg.c`
- **已完成（Phase 2A 框架与冒烟）**：
  - 按目录部署 `speexdsp`、`webrtc_aecm`（含 `AECM_NEON=1`）、`webrtc_ns`、`webrtc_agc`，通过 `mk/alg.mk` 选择链接（`-O2` 实测数据与 `MFPU=neon` vs `neon-vfpv4` 见 `src/alg/README.md`）。
- **待补齐交付物（补齐后方可标“已完成”）**：
  1. **静态内存接口（无 `malloc` 适配）**：补齐 `get_mem_size / init / process` 静态内存分配接口，便于 FreeRTOS 静态内存池管理并兼容后续商用 3A 静态库（如 Alango / ForteMedia / 国内 3GPP 认证库）。
  2. **完整回声回归测试集**：在 QEMU 上补齐 **双讲（Double-Talk）、延时漂移、轻微非线性削波** 确定性合成矢量测试，并输出 **64 ms vs 128 ms 尾长** 的内存（堆/栈峰值）、ERLE 与残余回声量化对比。
  3. **3GPP TS 26.132 差距清单**：结合上述测试结果，明确开源方案与运营商暗室指标（TCLw、P.502 双讲、BGN 背景噪声、SLR/RLR 频响掩膜）的差距清单与商用库替换边界。
  4. **Phase 2B 高阶候选评估**：视免提双讲与非稳态噪声缺口，评估是否引入 WebRTC AEC3（C++17）与 RNNoise-16k。

### Phase 3：单线程 FPU/NEON 隔离与 `freertos_bw` 集成设计 — **待开展**
- **内容**：
  1. 针对 `freertos_bw`（`-mfloat-abi=hard -mfpu=neon`，`configUSE_TASK_FPU_SUPPORT = 1`），明确语音任务调用 `vPortTaskUsesFPU()` 的接入点、上下文保存开销与 ISR 保护策略。
  2. 交付基于 Cortex-A7 **`FPEXC.EN`（bit 30）** 的任务切换硬件防呆门控方案，并在 `scripts/audit-disasm.py` 中补充“非语音模块零 VFP/NEON 指令”按模块审计模式（覆盖 `-O3` 整数自动向量化风险）。

### Phase 4：真板周期精确测速交接（800 MHz Cortex-A7） — **待开展**
- **内容**：
  - 在 `src/utils/` 交付轻量级硬件 **PMU `PMCCNTR` 测速桩**与 100 帧（2 秒语音）基准入口。
  - 在 800 MHz Cortex-A7 真板配合 MiFi 满载路由打流，实测 AMR-WB + AEC（64/128 ms）真实 MHz 消耗、`MFPU=neon` vs `neon-vfpv4` 收益与 10 ms 音频任务最大调度抖动。

## 3. 分支与双 AI 协作规则

1. **分支边界**：`main` 受保护，所有实验在 `exp/gemini-amrwb-aec` 推进，评审通过后再合并回 `main`。
2. **代码与工具边界**：不修改 `packages/`、`tools/` 及 `mk/toolchain.mk` 核心 ABI 选项；Makefile recipe 保持纯 ASCII（兼容 Windows `mingw32-make`）。
3. **每次 Push 门禁**：本地通过 `make check`（`EXITCODE=0` 且 `make audit` 报告 0 处业务代码软浮点调用、除启动代码外全 Thumb）；切换编译参数依赖 `scripts/sync-flags.sh` 自动重编。
4. **大文件控制**：不向主仓库提交 >1 MB 的音频矢量或二进制包。
