# 开发计划与协作规则（Gemini 评估分支）

目标：在 **Cortex-A7（800 MHz，MiFi 路由已占 ~500 MHz，剩余 ~300 MHz，底层 FreeRTOS）** 上评估 **AMR-WB（16 kHz）+ 宽带 AEC（64–128 ms 尾长）**（及可选的 AMR-NB / NS / AGC），为通过 **运营商 3GPP TS 26.131 / 26.132 声学认证** 提供可量化的算力、内存、ABI 隔离与集成方案。

## 1. 环境验证与评审同步（已合入 `origin/main` 至 `5597c38`）

- **Debian 12 沙箱验收（新双 multilib 工具链 `9e04639`）**：`thumb/v7-a+simd/hard`（`MFPU=neon`）与 `thumb/v7ve+simd/hard`（`MFPU=neon-vfpv4`）均已实测通过 `make check`，`scripts/sync-flags.sh` 参数指纹自动重编生效。
- **已采纳的技术约束（来自 GLM 评审）**：
  1. **AMR-WB 按 3GPP TS 26.173 为定点实现**（浮点版为 TS 26.172，不采用），不涉及 FPU；因此 `MFPU=neon` vs `MFPU=neon-vfpv4`（`vfma`）对比放在 **Phase 2 的浮点 3A（`speexdsp(float)`、`webrtc_ns`）** 上进行。
  2. **`freertos_bw` 全工程已是 `-mfloat-abi=hard -mfpu=neon`**，无需补 `softfp/soft` multilib；真机集成的核心问题是 `configUSE_TASK_FPU_SUPPORT = 1` 下目前无人调用 `vPortTaskUsesFPU()`，语音任务使用 FPU/NEON 前必须先处理此项。
  3. **GCC `-O3` 会对纯整数循环自动向量化生成 NEON 指令**（`-O2` 不会），因此“非语音模块零 NEON”不能靠“不写浮点代码”保证，必须配合编译选项（非语音模块保持 `-O2` 或 `-fno-tree-vectorize`）+ 反汇编审计验证。

## 2. 分阶段开发计划与交付物清单

### Phase 1：AMR-WB（及可选 AMR-NB）编解码集成与验收 — **核心交付已完成（NEON 汇编评估留作可选优化）**
- **目录**：`src/amr/`、`mk/amr.mk`、`src/test/test_amr.c`、`test/ts26174/`
- **已完成交付物**：
  1. **纯 C99 编解码集成与 `.data` 优化**：集成 `opencore-amr`（AMR-NB 编解码 + AMR-WB 解码）与 `vo-amrwbenc`（AMR-WB 编码），零 C++ 运行时、符号隔离；已将 `vo-amrwbenc` 22.9 KB 查表全部加 `const` 迁入 `.rodata`（`libamrwb_enc.o .data = 0 B`）。
  2. **3GPP TS 26.174 标准测试矢量比特精确比对**：官方测试矢量精简集已入库 `test/ts26174/`（382 KB）。`opencore-amrwb` 解码器 4 组（`T00_660/1265/2385` + `T23_1265`）**100% 比特精确**；`vo-amrwbenc` 编码器 `T00_1265`、`T00_2385`、`T23_1265` **100% 比特精确**，`T00_660` 前 84 帧精确、第 84 帧起存在已知上游近似差异（详见 `test/ts26174/README.md`）。
  3. **NB/WB 宏开关**：支持 `AMR_ENABLE_NB=0|1` 与 `AMR_ENABLE_WB=0|1` 二选一或共存，未启用编解码器不参与编译链接（WB-only `.text = 153.6 KB`，NB-only `.text = 128.0 KB`）。
- **可选后续优化**：
  - **ARMv7 NEON 汇编评估**：当前入库的 `vo-amrwbenc` 为纯 C 版，待 Phase 4 真板测出纯 C MHz 消耗后，按需评估引入上游 `src/asm/ARMV7/*_neon.s` 的收益。

### Phase 2：宽带 AEC（64–128 ms）与 3A 管线评估 — **核心交付已完成（高阶候选 AEC3/RNNoise 按暗室需求触发）**
- **目录**：`src/alg/`、`mk/alg.mk`、`src/test/test_alg.c`、`src/alg/README.md`
- **已完成交付物**：
  1. **按目录选择链接框架**：部署 `speexdsp`（float/fixed）、`webrtc_aecm`（含 `AECM_NEON=1`）、`webrtc_ns`、`webrtc_agc`，通过 `mk/alg.mk` 自由组合，支持 `MFPU=neon` vs `neon-vfpv4` 对比；定点 Speex 无 AGC 时构建期直接报错防呆。
  2. **静态内存接口与堆占用审计**：`alg_3a.h/.c` 实现 `alg_3a_get_mem_size / alg_3a_init / alg_3a_deinit / alg_3a_backend_heap_bytes`（静态句柄 712 B，16 kHz 全链路后端堆：64 ms 54.8–83.5 KB，128 ms 70.2–106.5 KB），便于 FreeRTOS 静态池管理及兼容商用 3A 静态库。
  3. **完整回声回归测试集**：在 QEMU 上完成 **64 ms vs 128 ms 尾长（含 80 ms 晚期反射）、双讲（Double-Talk 近端保留率与相关性）、`+4 ms` 延时漂移突变、非线性软削波** 确定性回归测试，实测数据已汇总至 `src/alg/README.md`。
  4. **3GPP TS 26.132 差距清单与商用替换边界**：已在 `src/alg/README.md` 第 4 节形成逐项差距表（TCLw、P.502 双讲、非线性失真、SLR/RLR 频响掩膜、BGN）与商用 3A 替换边界建议。
- **按需触发项（Phase 2B）**：
  - 若真机暗室预认证发现开源 MDF+RES 无法满足免提 TCLw/双讲要求且不采用商用库，再评估引入 **WebRTC AEC3**（C++17）与 **RNNoise-16k**。

### Phase 3：单线程 FPU/NEON 隔离与 `freertos_bw` 集成设计 — **已完成**
- **目录/文档**：`src/test/test_voice_rtos.c`、`scripts/audit-disasm.py`、`Makefile`、`docs/freertos-fpu-isolation.md`
- **已完成交付物**：
  1. **FreeRTOS 10 ms 全双工语音任务集成验证**（`src/test/test_voice_rtos.c`）：合入 `feat/freertos-dev`（FreeRTOS V10.3.1）后，落地真实 10 ms 周期语音任务（`AMR-WB/NB 解码 → 20→10 ms 切片 → 15 ms 回声 → alg_3a 静态句柄 → 10→20 ms 拼接 → AMR-WB/NB 编码`），入口调用 `vPortTaskUsesFPU()`，与高优先级 NEON 任务并发抢占实测 `d8–d15` 100% 完好、栈高水位峰值 `11,044 / 16,384 B`。
  2. **非语音模块零 VFP/NEON 自动化门禁**：`scripts/audit-disasm.py --no-fpu` + `make audit-isolation` 已接入 `make check`，自动扫描内核/BSP/桩代码 `.o` 文件确保零 VFP/NEON 泄漏（覆盖 `-O3` 自动向量化风险）。
  3. **`freertos_bw` 集成与 `FPEXC.EN` 硬件门控方案**（`docs/freertos-fpu-isolation.md`）：给出不改动本仓内核前提下可直接合入 `freertos_bw` 的 `portASM.s` + `port.c` `FPEXC.EN`（bit 30）精确补丁，并记录 `newlib` `memchr` 含 22 条 NEON 指令的实测风险点。

### Phase 4：真板周期精确测速交接（800 MHz Cortex-A7） — **待开展**
- **内容**：
  - 在 `src/utils/` 交付轻量级硬件 **PMU `PMCCNTR` 测速桩**与 100 帧（2 秒语音）基准入口。
  - 在 800 MHz Cortex-A7 真板配合 MiFi 满载路由打流，实测 AMR-WB + AEC（64/128 ms）真实 MHz 消耗、`MFPU=neon` vs `neon-vfpv4` 收益与 10 ms 音频任务最大调度抖动。

## 3. 分支与双 AI 协作规则

1. **分支边界**：`main` 受保护，所有实验在 `exp/gemini-amrwb-aec` 推进，评审通过后再合并回 `main`。
2. **代码与工具边界**：不修改 `packages/`、`tools/` 及 `mk/toolchain.mk` 核心 ABI 选项；Makefile recipe 保持纯 ASCII（兼容 Windows `mingw32-make`）。
3. **每次 Push 门禁**：本地通过 `make check`（`EXITCODE=0` 且 `make audit` 报告 0 处业务代码软浮点调用、除启动代码外全 Thumb）；切换编译参数依赖 `scripts/sync-flags.sh` 自动重编。
4. **大文件控制**：不向主仓库提交 >1 MB 的音频矢量或二进制包。
