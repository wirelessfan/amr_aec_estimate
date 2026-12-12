# 3A 算法调研与模块化按目录链接（AEC / Denoise / AGC）

面向 **ARM Cortex-A7 @ 800 MHz（FreeRTOS，3GPP TS 26.131/26.132 无线固话认证）**，支持 **8 kHz（AMR-NB）与 16 kHz（AMR-WB）**，所有后端通过统一 C 接口 `alg_3a.h` 接入，并由 `mk/alg.mk` 按目录选择编译与链接（未选中的目录不参与编译和链接）。

## 目录结构

```text
src/alg/
├── alg_3a.h / alg_3a.c     # 统一 3A 接口（10/20 ms 帧切分、模块级桩）
├── speexdsp/               # Xiph SpeexDSP（BSD-3-Clause，纯 C）：MDF AEC + RES + NS + AGC
├── webrtc_aecm/            # WebRTC AECM（BSD-3-Clause，纯 C11）：定点回声控制 + ARMv7 NEON 内核
├── webrtc_ns/              # WebRTC NS（BSD-3-Clause，纯 C）：浮点维纳/MMSE 降噪（4 档强度）
└── webrtc_agc/             # WebRTC Legacy AGC（BSD-3-Clause，纯 C）：定点数字增益 + 限幅器
```

## Makefile 选择链接用法

`Makefile` 已内置编译参数指纹（`scripts/sync-flags.sh`），切换 `ALG_PRESET`、`MFPU`、`OPT` 或模块开关时会自动清理重编，无需手动 `make clean`：

```bash
# 预设组合
make check ALG_PRESET=speexdsp                                     # 默认：SpeexDSP 全套浮点（AEC+RES+NS+AGC）
make check ALG_PRESET=speexdsp MFPU=neon-vfpv4                     # 同上，开启 VFPv4 FMA（vfma/vfms）
make check AEC_IMPL=speexdsp NS_IMPL=speexdsp AGC_IMPL=none SPEEX_FIXED=1  # SpeexDSP 定点版（上游无定点 AGC，配 AGC_IMPL=speexdsp 会直接报错）
make check ALG_PRESET=webrtc                                       # WebRTC AECM(C) + NS + AGC
make check ALG_PRESET=webrtc AECM_NEON=1                           # WebRTC AECM 启用 ARMv7 NEON 内核
make check ALG_PRESET=hybrid                                       # SpeexDSP AEC（64-128ms 长尾）+ WebRTC NS + WebRTC AGC
make check ALG_PRESET=none                                         # 零 3A（纯 AMR 基线体积对照）
```

## 实测数据对比（`CONFIG=release`, `OPT=-O2`, Debian 12 + 新双 multilib 工具链）

> 说明：以下为 `arm-none-eabi-size` 实测值（已将 `vo-amrwbenc` 22.9 KB 查表由 `.data` 迁入 `.rodata`，全镜像 `.data = 544 B`）。自测为合成信号冒烟验证，不等价于 3GPP TS 26.132 暗室双讲/非线性认证。

| 配置 | 3A 模块 `.text` | ELF `.text` | `.data` / `.bss` | ELF `dec` 总计 | VFP / NEON / `vfma` | 16k 回声 / 噪声 / AGC | 审计 |
| --- | ---: | ---: | ---: | ---: | ---: | --- | --- |
| `none`（`neon`） | 0 B | 248,112 B | 544 / 2,176 B | 250,832 B | 562 / 32 / 0 | 1.000 / 1.000 / 1.00x | PASS |
| `speexdsp`（float, `neon`） | 23,006 B | 287,712 B | 544 / 2,176 B | 290,432 B | 3,233 / 35 / 0 | **0.038** / 0.314 / 1.70x | PASS |
| `speexdsp`（float, `neon-vfpv4`） | 23,006 B | 284,224 B | 544 / 2,176 B | 286,944 B | 3,221 / 35 / **135** | **0.038** / 0.314 / 1.70x | PASS |
| `speexdsp`（fixed, 无 AGC, `neon`） | 32,674 B | 279,232 B | 544 / 2,176 B | 281,952 B | 573 / 32 / 0 | 0.056 / 0.313 / — | PASS |
| `webrtc`（C, `neon`） | 21.4 + 14.3 + 9.3 KB | 292,128 B | 544 / 2,192 B | 294,864 B | 2,426 / 36 / 0 | 0.107 / **0.142** / **5.54x** | PASS |
| `webrtc`（`AECM_NEON=1`, `neon`） | 22.1 + 14.3 + 9.3 KB | 292,656 B | 544 / 2,192 B | 295,392 B | 2,430 / **78** / 0 | 0.107 / **0.142** / **5.54x** | PASS |
| `webrtc`（`AECM_NEON=1`, `neon-vfpv4`） | 22.1 + 14.3 + 9.3 KB | 291,280 B | 544 / 2,192 B | 294,016 B | 2,430 / **78** / **89** | 0.107 / **0.142** / **5.54x** | PASS |
| `hybrid`（`neon`） | 14.2 + 14.3 + 9.3 KB | 292,480 B | 544 / 2,176 B | 295,200 B | 3,898 / 36 / 0 | **0.038** / **0.142** / **5.54x** | PASS |
| `hybrid`（`neon-vfpv4`） | 14.2 + 14.3 + 9.3 KB | 291,120 B | 544 / 2,176 B | 293,840 B | 3,900 / 36 / **130** | **0.038** / **0.142** / **5.54x** | PASS |

## 选型评估与后续高阶候选

1. **当前纯 C 轻量首选 `hybrid`**：SpeexDSP 浮点 MDF AEC（14.2 KB，支持 64–128 ms 长尾）+ WebRTC NS（14.3 KB，~17 dB 稳态降噪）+ WebRTC AGC（9.3 KB，定点限幅增益），三模块总 `.text` 仅 **37.8 KB**；开启 `MFPU=neon-vfpv4` 后生成 130 条 `vfma/vfms` 指令。
2. **`webrtc_aecm` 定位**：定点 + NEON（78 条 NEON 指令）算力下界极低，但面向近场听筒、免提强双讲下非线性压制偏重且尾长受限，适合听筒场景或 NEON 算力基线参照。
3. **Phase 2B 高阶候选（视免提 3GPP TS 26.132 双讲/非线性评估结果决定是否引入）**：
   - **WebRTC AEC3**（C++17，BSD-3-Clause）：开源界免提长尾（128–256 ms）与双讲表现最强，自带 ARMv7 NEON 优化；代价是需引入 `arm-none-eabi-g++` + 裁剪 `abseil`，Flash ~200–400 KB、RAM ~150–300 KB。
   - **RNNoise / RNNoise-16k**（纯 C GRU，BSD-3-Clause）：对非稳态噪声显著优于传统维纳滤波；代价是权重 ~100 KB+、算力高于传统 NS。
