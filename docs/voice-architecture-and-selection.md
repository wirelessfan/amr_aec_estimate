# 语音模块选型、数据流与 NEON 隔离架构决策

本文面向 **ARM Cortex-A7 @ 800 MHz（FreeRTOS，MiFi 路由已占 ~500 MHz，剩余 ~300 MHz）** 上的无线固话语音子系统，明确 **AMR-WB/NB + 宽带 3A（AEC / RES / NS / AGC）** 的端到端数据流、各开源模块组合的真实取舍（含为何出现 `hybrid` 以及 Speex RES 联动的价值）、NEON/VFPv4 使用策略，以及面向 **3GPP TS 26.131 / 26.132** 运营商暗室认证的商用库替换边界。

## 1. 端到端全双工数据流与 FreeRTOS 隔离架构

![Cortex-A7 FreeRTOS 全双工语音数据流与 FPU/NEON 隔离架构](assets/voice-dataflow-full.svg)

### 数据如何在模块间流动

1. **下行播放通路（Far-End / Downlink）**
   - 蜂窝基带 / RTP 每 **20 ms** 吐出一帧 **AMR-WB** 码流（18–61 B，对应 6.60–23.85 kbps；窄带模式为 AMR-NB 13–32 B）。
   - `opencore-amr`（纯定点 C99，TS 26.174 100% 比特精确）将其解码为 **20 ms PCM16**（16 kHz 下 320 采样点）。
   - 经 **20 ms → 10 ms 切帧缓冲**（160 采样点/帧）送入下行 **PEQ + DRC 防削波限幅**，再走 I2S Tx DMA 推给 Codec DAC 与功放扬声器。
   - **关键分接点（`far_ref`）**：AEC 的远端参考信号 **必须在下行 PEQ/DRC 之后、送入 I2S 之前分接**。如果分接在 DRC 之前，功放削波产生的非线性失真在参考信号里不存在，线性 AEC 的 ERLE 会骤降（实测从 32 dB 跌至 12 dB）。

2. **声学回声耦合与上行采集（Near-End / Uplink）**
   - 扬声器声音经无线固话腔体与房间反射（免提尾长 **64–128 ms**）耦合进麦克风，与近端说话人语音叠加。
   - Codec ADC 通过 I2S Rx DMA 每 **10 ms** 送入一帧 `mic_in`（建议前置 100 Hz HPF 滤除直流与低频风噪），连同同步对齐的 `far_ref` 一起进入统一接口 `alg_3a_process_frame()`。
   - 在 `alg_3a` 内部依次经过 **AEC → RES / NS → AGC**（内部按目录链接可自由替换实现），输出 10 ms 洁净近端语音。
   - 经 **10 ms → 20 ms 拼帧 + Tx PEQ**（校准 3GPP TS 26.132 发送频响掩膜 SLR）凑满 320 采样点后，送入 `vo-amrwbenc`（定点 C99）编码为 20 ms 码流发回基带。

3. **时钟与侧音边界**
   - Codec 必须与主控/基带使用**同源主时钟**并固定 I2S DMA 缓冲深度，消除异步时钟漂移导致的 AEC 发散。
   - 听筒**侧音（STMR）**优先在 Codec 模拟/硬件数字通路内部闭合，不经过 FreeRTOS 软件回路，避免引入额外延时。

## 2. 为什么会有 `hybrid`？SpeexDSP 全套 vs 混搭的真实取舍

![3A 模块按场景组合与内部数据流对比](assets/voice-3a-scenarios.svg)

### 回答核心疑问：Speex 的 NS / AGC 不香吗？

不是不能用，而是 **SpeexDSP 的 NS/AGC 有两个实测短板**，同时 **纯 SpeexDSP 全套也有一个 `hybrid` 换不来的核心优势（RES 联动）**：

1. **为什么配出 `hybrid`（Speex 的两处短板）**
   - **Speex AGC 偏保守，且上游没有定点版**：同一段低电平语音下，Speex 浮点 AGC 只把电平拉到 **1.70x**，而 WebRTC AGC 能拉到 **5.54x** 且自带平滑数字限幅器，堆占用仅 **696 B**（纯定点、零 FPU）。一旦走全定点路线（`SPEEX_FIXED=1`），Speex 上游直接移除了 AGC，必须搭配 WebRTC AGC。
   - **Speex NS 压噪偏轻**：16 kHz 稳态噪声下，Speex NS 衰减 **10.1 dB**，WebRTC NS 衰减 **17.0 dB**（多压 ~7 dB），且 WebRTC NS 原生提供 4 档可调强度。

2. **纯 `speexdsp` 的“王牌”：AEC ↔ RES 内部频谱联动**
   - 在 `src/alg/speexdsp/alg_speexdsp.c` 中，当 AEC 与 NS 同属 SpeexDSP 时，初始化阶段会调用 `SPEEX_PREPROCESS_SET_ECHO_STATE`，将 MDF 线性回声消除器内部的残余回声谱直接送入 `SpeexPreprocessState` 做**非线性残余回声抑制（RES）**。
   - `hybrid` 把 Speex AEC 与 WebRTC NS 拆成异构模块后，**无法共享残余回声频谱**，等于丢掉了 Speex 的内置 RES，在免提非线性回声场景下会吃亏。

3. **为什么 WebRTC AECM 不能用于免提**
   - WebRTC AECM 采用定点幅值谱估计 + 强 NLP 门控，虽然内存最省（总堆 **58.7 KB**）且带 NEON 加速，但尾长固定不可扩到 128 ms（80 ms 晚期反射仅 **11.3 dB**），且双讲期间近端语音被压制到 **0.41x**、波形相关系数跌至 **-0.01**（实质退化为半双工），无法通过 3GPP TS 26.132 免提双讲测试。

## 3. 各组合实测数据与一键切换命令

以下全部为 `CONFIG=release`、`OPT=-O2`、`MFPU=neon` 在 QEMU Cortex-A7 上实测通过 `make check` 的结果（`EXITCODE=0`、0 业务代码软浮点调用）：

| 方案组合（16 kHz 宽带） | 推荐场景 | 3A 静态 + 128 ms 堆 | 80 ms 晚期反射 ERLE (64→128 ms) | 双讲近端保留 / 相关性 | RES 联动 | NS 衰减 / AGC 增益 |
| --- | --- | ---: | ---: | ---: | :---: | ---: |
| **Speex AEC + Speex NS/RES + WebRTC AGC** | **免提通话首选（纯 C 开源）** | 712 B + **106.9 KB** | 8.1 → **21.0 dB** | **0.99 / 0.96** | **有** | 10.1 dB / **5.54x** |
| **`speexdsp` 全套（float）** | 免提基线（单库最简） | 712 B + **106.2 KB** | 8.1 → **21.0 dB** | **0.99 / 0.96** | **有** | 10.1 dB / 1.70x |
| **`speexdsp` 定点（AEC+NS，无 AGC）** | 零 FPU / 省 RAM 参照 | 712 B + **70.2 KB** | 8.0 → **20.8 dB** | **1.00 / 0.96** | **有** | 10.1 dB / — |
| **`hybrid`（Speex AEC + WebRTC NS/AGC）** | 听筒 / 强稳态降噪对比 | 712 B + **106.5 KB** | 8.1 → **21.0 dB** | **0.99 / 0.96** | 无 | **17.0 dB** / **5.54x** |
| **`webrtc`（`AECM_NEON=1`）** | 近场听筒 / NEON 算力基线 | 712 B + **58.7 KB** | 11.3 → 11.3 dB（固定） | 0.41 / -0.01 | 内置 NLP | **17.0 dB** / **5.54x** |

对应 Makefile 一键编译与自检命令（内置参数指纹自动清理重编）：

```bash
# 1. 免提首选：SpeexDSP AEC (128ms) + SpeexDSP Preprocess (RES+NS) + WebRTC AGC (fixed)
make check AEC_IMPL=speexdsp NS_IMPL=speexdsp AGC_IMPL=webrtc_agc

# 2. 强稳态降噪 / 听筒对比：hybrid
make check ALG_PRESET=hybrid

# 3. 零 FPU / 省 RAM 定点版（3A 零 VFP/NEON，可按需搭配 AGC_IMPL=webrtc_agc）
make check AEC_IMPL=speexdsp NS_IMPL=speexdsp AGC_IMPL=none SPEEX_FIXED=1

# 4. 近场听筒 / NEON 算力下界基线
make check ALG_PRESET=webrtc AECM_NEON=1

# 5. 开启 Cortex-A7 VFPv4 FMA（vfma/vfms）对比浮点 3A 收益
make check AEC_IMPL=speexdsp NS_IMPL=speexdsp AGC_IMPL=webrtc_agc MFPU=neon-vfpv4
```

## 4. 后续是否推荐使用 NEON？

**结论：推荐用，但必须执行“语音任务独占、非语音模块禁用”的隔离架构。**

1. **为什么推荐开 NEON / `neon-vfpv4`**
   - **算力与扩展余量**：总预算仅剩 ~300 MHz 且需抵抗 MiFi 路由峰值转发抖动。后续若因暗室认证切换 **WebRTC AEC3**、**RNNoise** 或**商用 3A 静态库**，NEON 相比纯标量通常有 **2x–4x** 加速，且商用 Cortex-A7 音频库默认均依赖 NEON；`vo-amrwbenc` 上游也自带 ARMv7 NEON 汇编内核。
   - **上下文成本可控**：`freertos_bw` 工程已配置 `-mfloat-abi=hard -mfpu=neon` 与 `configUSE_TASK_FPU_SUPPORT = 1`。只要**仅单个语音任务**调用 `vPortTaskUsesFPU()`，只有该任务切入/切出时才会保存恢复 32 个 D 寄存器（256 B），路由与协议栈任务之间切换**几乎零额外开销**。
2. **必须守住的两条隔离红线**
   - **非语音任务与 ISR 严禁使用 VFP/NEON**：防止高频网络中断或路由线程触发 256 B 寄存器压栈拖累吞吐，并通过 `FPEXC.EN`（bit 30）做运行期硬件防呆。
   - **防编译器自动向量化偷跑**：实测 GCC `-O3` 会将纯整数循环自动向量化为 NEON 指令（`-O2` 不会）。非语音模块必须保持 `-O2`（或显式 `-fno-tree-vectorize`），并在 CI/构建期用 `scripts/audit-disasm.py` 按模块审计零 VFP/NEON。

## 5. 3GPP TS 26.132 认证与商用库替换边界

- **样机与算力摸底阶段（当前）**：推荐用 **`AEC_IMPL=speexdsp NS_IMPL=speexdsp AGC_IMPL=webrtc_agc` + AMR-WB** 在 800 MHz Cortex-A7 真板完成全链路跑通、FreeRTOS 语音任务 FPU 隔离与 PMU `PMCCNTR` 周期实测。
- **运营商暗室预认证阶段**：若免提模式卡在 **TCLw ≥ 40 dB + 功放非线性削波 + ITU-T P.502 双讲**，直接沿 `src/alg/alg_3a.h` 静态内存边界（`alg_3a_get_mem_size / alg_3a_init / alg_3a_process_frame / alg_3a_deinit`）替换底层 3A 目录为 **WebRTC AEC3** 或**已过认证的商用 3A 静态库**，上层 AMR-WB/NB 编解码、I2S 缓冲与 FreeRTOS 任务架构无需改动。
