# 3A 算法调研、声学回归与 3GPP TS 26.132 差距评估

面向 **ARM Cortex-A7 @ 800 MHz（FreeRTOS，3GPP TS 26.131 / 26.132 无线固话认证）**，支持 **8 kHz（AMR-NB）与 16 kHz（AMR-WB）**，所有后端通过统一 C 接口 `alg_3a.h` 接入，并由 `mk/alg.mk` 按目录选择编译与链接（未选中的目录不参与编译和链接）。

## 1. 目录结构与静态内存接口

```text
src/alg/
├── alg_3a.h / alg_3a.c     # 统一 3A 接口（10/20 ms 帧切分、静态内存初始化、堆占用统计）
├── speexdsp/               # Xiph SpeexDSP（BSD-3-Clause，纯 C）：MDF AEC + RES + NS + AGC
├── webrtc_aecm/            # WebRTC AECM（BSD-3-Clause，纯 C11）：定点回声控制 + ARMv7 NEON 内核
├── webrtc_ns/              # WebRTC NS（BSD-3-Clause，纯 C）：浮点维纳/MMSE 降噪（4 档强度）
└── webrtc_agc/             # WebRTC Legacy AGC（BSD-3-Clause，纯 C）：定点数字增益 + 限幅器
```

为便于 FreeRTOS 静态内存池管理及后续无缝替换为商用 3A 静态库，`alg_3a.h` 提供标准无外层 `malloc` 接口：

- `size_t alg_3a_get_mem_size(const alg_3a_config_t *cfg)`：返回句柄与 10 ms 帧缓冲所需静态内存（当前 8 字节对齐 **712 B**）。
- `alg_3a_t *alg_3a_init(void *mem, size_t mem_bytes, const alg_3a_config_t *cfg)` / `void alg_3a_deinit(alg_3a_t *st)`：在调用方提供的静态缓冲区内就地初始化/反初始化（兼容 `alg_3a_create / alg_3a_destroy`）。
- `size_t alg_3a_backend_heap_bytes(const alg_3a_t *st)`：通过 newlib `mallinfo()` 统计底层开源后端内部实际分配的堆字节数，便于精确规划片上 RAM 预算。

## 2. Makefile 选择链接用法

`Makefile` 已内置编译参数指纹（`scripts/sync-flags.sh`），切换 `ALG_PRESET`、`MFPU`、`OPT` 或模块开关时会自动清理重编，无需手动 `make clean`：

```bash
make check ALG_PRESET=speexdsp                                     # 默认：SpeexDSP 全套浮点（AEC+RES+NS+AGC）
make check ALG_PRESET=speexdsp MFPU=neon-vfpv4                     # 同上，开启 VFPv4 FMA（vfma/vfms）
make check AEC_IMPL=speexdsp NS_IMPL=speexdsp AGC_IMPL=none SPEEX_FIXED=1  # SpeexDSP 定点版（零 VFP/NEON；配 AGC_IMPL=speexdsp 直接报错）
make check ALG_PRESET=webrtc                                       # WebRTC AECM(C) + NS + AGC
make check ALG_PRESET=webrtc AECM_NEON=1                           # WebRTC AECM 启用 ARMv7 NEON 内核
make check ALG_PRESET=hybrid                                       # SpeexDSP AEC（64-128ms 长尾）+ WebRTC NS + WebRTC AGC
make check ALG_PRESET=none                                         # 零 3A（纯 AMR 基线体积对照）
```

## 3. 16 kHz 声学回归与内存实测（`CONFIG=release`, `OPT=-O2`, `MFPU=neon`, QEMU Cortex-A7）

测试集（`src/test/test_alg.c`）包含 7 项确定性声学用例：
1. **短尾单讲（`short`）**：15 ms + 25 ms 多径回声，对比 64 ms 尾长 ERLE。
2. **80 ms 晚期反射（`late80ms`）**：主回声 15 ms（0.55）+ 强晚期反射 80 ms（0.35），直接对比 **64 ms vs 128 ms 尾长**。
3. **双讲（`Double-Talk`）**：先单讲收敛（`ST_ERLE`），再叠加远端回声与独立近端语音，测量近端保留率（`DT_near_ratio`，理想 ≈ 1.0）与波形相关系数（`DT_corr`，理想 ≈ 1.0）。
4. **延时漂移（`Delay Drift`）**：通话中途声学延时由 15 ms 突变至 19 ms（`+4 ms` 跳变），测量跳变前与跳变后重收敛 ERLE。
5. **非线性扬声器削波（`Nonlinear`）**：回声经 `tanh` 软限幅产生奇次谐波，检验线性 AEC 对非线性失真的衰减上限。
6. **稳态宽带降噪（`NS`）** 与 **低电平自动增益（`AGC`）**。
7. **全链路静态 + 堆内存统计（64 ms / 128 ms）**。

| 指标（16 kHz 宽带） | `speexdsp` (float) | `speexdsp` (fixed, 无 AGC) | `webrtc` (`AECM_NEON=1`) | `hybrid` (Speex AEC + WebRTC NS/AGC) | `none` (基线) |
| --- | ---: | ---: | ---: | ---: | ---: |
| **ELF `.text` / `dec`** | 301,036 / 314,172 B | 292,528 / 305,664 B | 305,948 / 319,100 B | 305,772 / 318,908 B | 261,392 / 274,528 B |
| **3A 静态句柄 + 64 ms 堆** | 712 B + **83,132 B** | 712 B + **54,820 B** | 712 B + **58,652 B** | 712 B + **83,456 B** | 712 B + 0 B |
| **3A 静态句柄 + 128 ms 堆** | 712 B + **106,212 B** | 712 B + **70,196 B** | 712 B + **58,652 B** | 712 B + **106,524 B** | 712 B + 0 B |
| **AEC 64 ms `short` ERLE** | **32.0 dB** | 27.5 dB | 21.4 dB | **32.0 dB** | 0.0 dB |
| **AEC 64 ms `late80ms` ERLE** | 8.1 dB | 8.0 dB | 11.3 dB | 8.1 dB | 0.0 dB |
| **AEC 128 ms `late80ms` ERLE** | **21.0 dB** (+12.9 dB) | **20.8 dB** (+12.8 dB) | 11.3 dB（尾长固定） | **21.0 dB** (+12.9 dB) | 0.0 dB |
| **双讲 `ST_ERLE`** | 18.4 dB | 22.0 dB | 21.3 dB | 18.4 dB | 0.0 dB |
| **双讲 `DT_near_ratio` / `DT_corr`** | **0.99 / 0.96** | **1.00 / 0.96** | 0.41 / -0.01（半双工削损） | **0.99 / 0.96** | 1.15 / 0.88 |
| **延时跳变 `+4 ms`（前 → 后）** | 18.3 → **22.8 dB** | 21.4 → **27.2 dB** | 20.0 → **28.9 dB** | 18.3 → **22.8 dB** | 0.0 → 0.0 dB |
| **非线性软削波 ERLE** | 12.0 dB | 11.8 dB | **18.8 dB** | 12.0 dB | 0.0 dB |
| **NS 衰减（16 kHz）** | 10.1 dB | 10.1 dB | **17.0 dB** | **17.0 dB** | 0.0 dB |
| **AGC 增益（16 kHz）** | 1.70x | —（无定点 AGC） | **5.54x** | **5.54x** | 1.00x |
| **VFP / NEON / 软浮点调用** | 3,591 / 36 / 0 | 935 / 33 / 0（3A 零 FPU） | 2,783 / 79 / 0 | 4,251 / 37 / 0 | 932 / 33 / 0 |

> 注：表格中 `ELF .bss` 为 12,592 B（含 `test_alg.c` 声学回归测试的静态帧缓存，产品集成时不含测试文件）；`MFPU=neon-vfpv4` 相比 `neon` 可额外生成 `vfma/vfms` 指令（`speexdsp` 135 条、`hybrid` 130 条、`webrtc AECM_NEON=1` 89 条），真实 MHz 收益须在 Phase 4 800 MHz Cortex-A7 真板用 PMU `PMCCNTR` 实测。

### 核心结论

1. **64 ms vs 128 ms 尾长**：当房间存在 80 ms 晚期反射时，SpeexDSP 64 ms 尾长 ERLE 骤降至 **8.1 dB**，切到 128 ms 后回升至 **21.0 dB**（多耗 **+23.1 KB** 浮点堆或 **+15.4 KB** 定点堆）。无线固话免提模式建议默认按 **128 ms** 预留 RAM 与算力。
2. **双讲决定免提生死**：SpeexDSP MDF 为真全双工（`DT_near_ratio = 0.99`, `DT_corr = 0.96`）；WebRTC AECM 采用幅值谱估计 + 强 NLP 门控，双讲期间近端语音被压制到 `0.41x` 且相位严重失真（`DT_corr = -0.01`），仅适合近场听筒或对双讲要求极低的场景。
3. **纯 C 开源首选 `hybrid`（或定点版 `speexdsp(fixed) AEC + webrtc_ns + webrtc_agc`）**：兼具 SpeexDSP 128 ms 长尾 + 真全双工双讲，以及 WebRTC NS 17 dB 降噪 + WebRTC AGC 696 B 定点限幅。

## 4. 3GPP TS 26.131 / 26.132 运营商暗室认证差距清单与商用库替换边界

结合上述实测数据与 3GPP TS 26.131（宽带无线固话/免提终端限值）及 TS 26.132（声学测试方法），当前开源 3A 管线与运营商一次过认证的逐项差距如下：

| TS 26.131 / 26.132 认证项 | 典型运营商/标准要求 | 当前开源方案实测/现状 | 差距等级 | 工程对策 / 商用替换边界 |
| --- | --- | --- | --- | --- |
| **TCLw（单讲回声损耗）** | 听筒 ≥ 46 dB；免提 ≥ 40 dB（含残余抑制） | 纯线性 MDF 在 64 ms 线性回声达 **32 dB**，软削波非线性跌至 **12 dB**；未接入独立宽带 RES/NLP 时无法达 40 dB | **高** | `hybrid` 模式下 Speex AEC 未联动 WebRTC NS 做残余回声抑制；需：(a) 启用 Speex `SPEEX_PREPROCESS_SET_ECHO_STATE` 做 RES，或 (b) 替换为 **WebRTC AEC3** / 商用 3A（内置多段子带 NLP + 舒适噪声 CNG） |
| **Double-Talk（ITU-T P.502 / Cat.1–2a）** | 双讲近端衰减小（< 3–6 dB）且无明显回声漏出 | SpeexDSP 近端保留 **0.99 / corr 0.96**（极佳），但无独立双讲检测器（DTD）配合 NLP；WebRTC AECM 双讲削损 **0.41 / -0.01**（直接不通过） | **中–高** | 弃用 AECM 做免提；开源路线需上 **WebRTC AEC3**（带 Shadow Filter + 线性/非线性双路径），或整包采用商用认证库 |
| **延时波动 / 时钟漂移** | I2S/DMA 抖动或主从时钟微漂下不发散 | `+4 ms` 突变下 SpeexDSP（22.8 dB）与 AECM（28.9 dB）均可重收敛；但长通话连续异步漂移（> ±100 ppm）缺乏重采样补偿 | **中** | 硬件侧强制 Codec 与基带/主控同源时钟（消灭异步漂移），软件侧固定 I2S DMA 缓冲深度保证稳定已知延时 |
| **非线性扬声器失真** | 无线固话小腔体高音量免提常见 THD 5%–15% | 实测 `tanh` 软削波下 SpeexDSP ERLE 从 32 dB 掉至 **12 dB** | **高** | 硬件声学腔体与功放防破音限幅（DRC/Limiter）+ 算法侧非线性回声模型/子带 NLP（开源 MDF 无非线性模型） |
| **SLR / RLR 与发送/接收频响掩膜** | 100 Hz–7 kHz 宽带掩膜（±3~6 dB 容差） | 当前 3A 管线未包含参量均衡器（PEQ）与高通滤波（HPF） | **必补（低成本）** | 在 `alg_3a` 前后挂接 2–4 阶双二阶 IIR（HPF 100 Hz + 发送/接收 PEQ + 接收 DRC），产线按整机腔体标定系数即可，无需商业库 |
| **BGN（背景噪声与 S-MOS / N-MOS / G-MOS，ETSI TS 103 106）** | 多种实录环境噪声下语音自然度与噪声抑制平衡 | WebRTC NS 对稳态白噪达 **17 dB**，但对非稳态人声/街道噪易产生音乐噪声（musical noise） | **中** | 开源可评估 **RNNoise-16k**（需 ~100 KB 权重与更高算力）；商用 3A 通常自带面向 ETSI 3QUEST 调优的降噪与 CNG |
| **侧音（STMR）与端到端延时** | 听筒侧音 13±5 dB；终端处理延时需受控 | 当前 3A 帧长 10 ms + AMR-WB 20 ms 帧长，算法缓冲可控 | **低** | 侧音优先在音频 Codec 模拟/硬件数字通路闭合，避免走 FreeRTOS 软件回路引入额外延时 |

### 商用 3A 替换边界建议

- **接口解耦已完成**：业务层只调用 `alg_3a_get_mem_size / alg_3a_init / alg_3a_process_frame / alg_3a_deinit`（10/20 ms PCM16 帧），底层通过 `mk/alg.mk` 按目录切换。
- **阶段策略**：
  1. **样机联调与算力摸底阶段（当前）**：使用 `hybrid`（或 `speexdsp`）配合 `AMR-WB` 在 800 MHz Cortex-A7 真板完成全链路跑通、FreeRTOS FPU 隔离与 MHz/RAM 实测，确认剩余 ~300 MHz 算力边界。
  2. **运营商 3GPP TS 26.132 预认证阶段**：若免提暗室测试卡在 **TCLw ≥ 40 dB + 非线性失真 + P.502 双讲**，优先对比两条路线：(a) 开源升级 **WebRTC AEC3**（需 C++17 与 ~200–300 KB RAM，零授权费但需自行暗室调参），(b) 直接按 `alg_3a.h` 边界切入已过运营商认证的商用 3A 静态库（如 Alango / ForteMedia / 国内 3GPP 认证方案，免调参风险、缩短认证周期）。
