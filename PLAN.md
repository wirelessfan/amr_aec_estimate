# 开发计划与协作规则（Gemini 评估分支）

目标：在 **Cortex-A7（800 MHz，MiFi 路由已占 ~500 MHz，剩余 ~300 MHz，底层 FreeRTOS）** 上评估 **AMR-NB/WB（8/16 kHz）+ 宽带 3A（AEC 64–128 ms 尾长 / NS / AGC）**，为通过 **运营商 3GPP TS 26.131 / 26.132 声学认证** 提供可量化的算力、内存、ABI 隔离与集成方案。

## 1. 环境验证与评审同步（基于 `c46fe60` + GLM 评审意见）

- **Debian 12 沙箱验收**：`arm-none-eabi-gcc 10.3.1` 与 `xPack QEMU 9.2.4` 在 Debian 12（`glibc 2.36`）实跑通过。
- **已合入/待合入环境修补**：
  - `scripts/run-qemu.sh` 顶部补充 `cd "$(dirname "$0")/.."`（已在 Windows Git Bash + `mingw32-make` 验证通过）。
  - 工具链 `thumb/v7ve+simd/hard` multilib 缺口已确认，GLM 正在重打包支持 `MFPU=neon` 与 `MFPU=neon-vfpv4` 双 multilib 的工具链包。
- **根据 GLM 评审修正的三项技术约束**：
  1. **AMR-WB 按 3GPP TS 26.173 为定点实现**（浮点版为 26.172，不采用），不涉及 FPU；因此 `MFPU=neon` vs `MFPU=neon-vfpv4`（`vfma`）的对比移至 **Phase 2 的浮点 3A（如 `speexdsp(float)`、`webrtc_ns`）**。
  2. **`freertos_bw` 全工程已是 `-mfloat-abi=hard -mfpu=neon`**，无需补 `softfp/soft` multilib；真机集成的核心问题是 `configUSE_TASK_FPU_SUPPORT = 1` 下目前无人调用 `vPortTaskUsesFPU()`，语音任务使用 FPU/NEON 前必须显式调用并落实上下文隔离。
  3. **GCC `-O3` 会对纯整数循环自动向量化生成 NEON 指令**（`-O2` 不会），因此“非语音模块零 NEON”不能靠“不写浮点代码”保证，必须配合编译选项（非语音模块保持 `-O2` 或 `-fno-tree-vectorize`）+ 反汇编审计脚本验证。

## 2. 分阶段开发计划

### Phase 1：AMR-NB / AMR-WB 纯 C 基线集成（已完成，`19abe0e`）
- **目录**：`src/amr/`、`mk/amr.mk`、`src/test/test_amr.c`
- **现状**：
  - 已集成 `opencore-amr`（AMR-NB 编解码 + AMR-WB 解码）与 `vo-amrwbenc`（AMR-WB 编码），纯 C99 零 C++ 运行时，局部符号隔离。
  - QEMU 8 组码率/DTX 环回自测全部通过，`make audit` 报告 0 软浮点；裸机 MMU 关状态下用 `-mno-unaligned-access` 规避 Data Abort。
  - 后续：待 GLM 新工具链合入后，评估 `vo-amrwbenc` 自带 ARMv7 NEON 汇编内核与真板 cycle 消耗。

### Phase 2：宽带 3A（AEC / NS / AGC）模块化调研与部署（Phase 2A 已完成）
- **目录**：`src/alg/`、`mk/alg.mk`、`src/test/test_alg.c`
- **Phase 2A（已完成）**：
  - 已按目录部署 4 套纯 C 开源模块：`speexdsp`（MDF AEC + RES + NS + AGC）、`webrtc_aecm`（含 ARMv7 NEON 内核开关 `AECM_NEON=1`）、`webrtc_ns`、`webrtc_agc`。
  - 通过 `mk/alg.mk` 支持 `ALG_PRESET=speexdsp|webrtc|hybrid|none` 及 `AEC_IMPL/NS_IMPL/AGC_IMPL` 任意按目录选择链接，6 种组合全部通过 QEMU 8k/16k 自测与零软浮点审计（详见 `src/alg/README.md`）。
- **Phase 2B（待 GLM 更新 `neon-vfpv4` 工具链后推进）**：
  1. 在 `speexdsp(float)` 与 `hybrid`（5,345 条 VFP 指令）上对比 `MFPU=neon` vs `MFPU=neon-vfpv4`（`vfma`）与 `-O2` vs `-O3`。
  2. 视免提双讲（3GPP TS 26.132）要求，评估是否引入 **WebRTC AEC3（C++17）** 与 **RNNoise-16k** 作为高阶候选目录。

### Phase 3：单线程 FPU/NEON 隔离与 `freertos_bw` 集成设计
- **内容**：
  1. 针对 `freertos_bw`（`-mfloat-abi=hard -mfpu=neon`，`configUSE_TASK_FPU_SUPPORT = 1`），明确语音任务调用 `vPortTaskUsesFPU()` 的时序与 ISR 保护策略。
  2. 在 `scripts/audit-disasm.py` 扩展按模块/目标文件审计，确保非语音模块在 `-O2` / `-fno-tree-vectorize` 下 **0 条 VFP/NEON 指令**，并结合 `FPEXC.EN` 硬件门控防呆。

### Phase 4：真板周期精确测速交接（800 MHz Cortex-A7）
- **内容**：
  - 在 `src/utils/` 交付轻量级 **PMU `PMCCNTR` 测速桩**与 100 帧（2 秒语音）基准入口。
  - 在 800 MHz Cortex-A7 真板 + MiFi 满载路由下实测 AMR-WB + 3A 真实 MHz 占用、NEON/VFPv4 收益与 10 ms 任务最大调度抖动。

## 3. 分支与双 AI 协作规则

1. **分支边界**：`main` 受保护，所有实验在 `exp/gemini-amrwb-aec` 推进，绝不直推 `main`。
2. **代码与工具边界**：不修改 `packages/`、`tools/` 及 `mk/toolchain.mk` 核心 ABI 选项；Makefile recipe 保持纯 ASCII（兼容 Windows `mingw32-make`）。
3. **每次 Push 门禁**：本地通过 `make check`（`EXITCODE=0` 且 `make audit` 报告 0 软浮点、除启动代码外全 Thumb）。
4. **大文件控制**：不向主仓库提交 >1 MB 的音频矢量或二进制包。
