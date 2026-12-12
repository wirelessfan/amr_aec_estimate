# 3A 算法调研与模块化按目录链接（AEC / Denoise / AGC）

面向 **ARM Cortex-A7 @ 800 MHz（FreeRTOS，3GPP TS 26.131/26.132 无线固话认证）**，支持 **8 kHz（AMR-NB）与 16 kHz（AMR-WB）**，所有后端通过统一 C 接口 `alg_3a.h` 接入，并由 `mk/alg.mk` 按目录选择编译与链接（未选中的目录不参与编译和链接）。

## 目录结构

```text
src/alg/
├── alg_3a.h / alg_3a.c     # 统一 3A 接口（10/20 ms 帧切分、模块级桩）
├── speexdsp/               # Xiph SpeexDSP（BSD-3-Clause，纯 C）：MDF AEC + RES + NS + AGC
├── webrtc_aecm/            # WebRTC AECM（BSD-3-Clause，纯 C）：定点回声控制 + ARMv7 NEON 内核
├── webrtc_ns/              # WebRTC NS（BSD-3-Clause，纯 C）：浮点维纳/MMSE 降噪（4 档强度）
└── webrtc_agc/             # WebRTC Legacy AGC（BSD-3-Clause，纯 C）：定点数字增益 + 限幅器
```

## Makefile 选择链接用法

切换预设或模块组合前请先 `make clean`：

```bash
# 预设组合
make check ALG_PRESET=speexdsp                 # 默认：SpeexDSP 全套浮点（含 AEC+RES+NS+AGC）
make check ALG_PRESET=speexdsp SPEEX_FIXED=1   # SpeexDSP 定点版（注：上游定点模式不含 AGC）
make check ALG_PRESET=webrtc                   # WebRTC AECM(C) + NS + AGC
make check ALG_PRESET=webrtc AECM_NEON=1       # WebRTC AECM 启用 ARMv7 NEON 内核
make check ALG_PRESET=hybrid                   # SpeexDSP AEC（64-128ms 长尾）+ WebRTC NS + WebRTC AGC
make check ALG_PRESET=none                     # 零 3A（纯 AMR 基线体积对照）

# 任意按模块自由组合
make check AEC_IMPL=speexdsp NS_IMPL=webrtc_ns AGC_IMPL=webrtc_agc
```

## 已部署后端实测对比（`CONFIG=release`, `OPT=-O2`, `MFPU=neon`）

| 预设 / 模块 | `.text` 增量 / 模块体积 | ELF 总计 | 16kHz 合成回声残余比 | 16kHz 稳态噪声残余比 | 16kHz 弱信号 AGC 增益 | VFP / NEON 指令数 | 软浮点审计 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `none`（纯 AMR 基线） | 0 B | 249,072 B | 1.000 | 1.000 | 1.00x | 547 / 32 | PASS（0） |
| `speexdsp`（float，默认） | 38,702 B | 303,120 B | **0.038**（~28 dB） | 0.314（~10 dB） | 1.70x | 4,046 / 32 | PASS（0） |
| `speexdsp`（`SPEEX_FIXED=1`） | 48,756 B | 295,008 B | 0.059（~25 dB） | 0.313（~10 dB） | 1.00x（上游未实现） | 559 / 32 | PASS（0） |
| `webrtc`（AECM C + NS + AGC） | ~88 KB | 335,040 B | 0.107（~19 dB） | **0.142**（~17 dB） | **5.54x**（+14.9 dB） | 3,732 / 32 | PASS（0） |
| `webrtc`（`AECM_NEON=1`） | 41.0 + 32.2 + 15.2 KB | 338,848 B | 0.107（~19 dB） | **0.142**（~17 dB） | **5.54x**（+14.9 dB） | 4,139 / **73** | PASS（0） |
| `hybrid`（Speex AEC + WebRTC NS/AGC） | ~72 KB | 325,728 B | **0.038**（~28 dB） | **0.142**（~17 dB） | **5.54x**（+14.9 dB） | **5,345** / 32 | PASS（0） |

> 注：`webrtc_ns` 原版在 FFT 初始化阶段调用 `sinf/cosf`，会触发 newlib `libm` 内部的 `__aeabi_l2d`（间接拉入软浮点 `__adddf3`），已替换为初始化期 `(float)cos/(float)sin`，确保全链路 0 软浮点。

## 面向 3GPP TS 26.131 / 26.132 认证的选型建议与 Phase 2B 候选

1. **当前纯 C 轻量最优组合**：`ALG_PRESET=hybrid`（`speexdsp` 浮点 MDF AEC 支持 64–128 ms 尾长 + `webrtc_ns` 17 dB 降噪 + `webrtc_agc` 定点限幅增益），全套纯 C 仅增 ~76 KB Flash，且 `speexdsp` 浮点版 + `webrtc_ns` 合计 5,345 条 VFP 指令，适合在 GLM 补齐 `neon-vfpv4` multilib 后直接量化 `vfma` 收益。
2. **关于 `webrtc_aecm`**：定点数 + NEON 极省算力，但原生面向手机近场听筒，免提强双讲（Double-Talk）下非线性压制偏重、尾长受限，更适合听筒模式或作为 NEON 算力下界参照。
3. **Phase 2B 高阶候选（暂未入库，视真板算力与免提认证结果决定）**：
   - **WebRTC AEC3**（C++17，BSD-3-Clause）：开源界免提长尾（128–256 ms）与双讲（3GPP TS 26.132）表现最强，自带 ARMv7 NEON 优化；代价是需引入 `arm-none-eabi-g++` + 裁剪 `abseil` 依赖，Flash ~200–400 KB、RAM ~150–300 KB。
   - **RNNoise / RNNoise-16k**（纯 C GRU 神经网络降噪，BSD-3-Clause）：对非稳态噪声（键盘、电视、马路、餐具声）显著优于传统谱减/维纳滤波；代价是权重约 100 KB+、算力高于传统 NS（上游原版为 48 kHz，16 kHz 需用 16k 训练权重或重采样）。
