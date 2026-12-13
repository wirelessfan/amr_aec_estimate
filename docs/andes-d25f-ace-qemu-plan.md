# AndesCore D25F ACE 自定义指令加速语音链路（FIR / FFT / MDF）与 QEMU 源码验证探索方案

> **目标**：基于 `amr_aec_estimate` 已实测的 RV32IMAFDC 基线（**162.07 MCPS** 标称 / **186.92 MCPS** 压测峰值），结合 **跨核通用快速算法（手戳无递归 320 点 FFT + `preprocess.c` 快速数学近似 + `c4t64fx.c` 无损等价重写）** 与 AndesCore D25F **ACE（Andes Custom Extension™）** 12 条极简自定义指令，在 **QEMU `10.2.0` `target/riscv/` 源码 + GCC `.insn` 宏（零编译器修改）** 上完成功能、TS 26.174 bit-exact、饱和等价性与周期收益闭环验证。

---

## 1. D25F 对 ACE 的硬件能力支撑

AndesCore D25F 原生支持 **ACE（Andes Custom Extension™）**，允许 SoC 架构师通过 Andes COPILOT 在 RISC-V 标准 `custom-0`（`0x0b`）/`custom-1`（`0x2b`）编码空间定义私有指令，关键硬件特性包括：
- **直接复用 D25F 既有寄存器堆**：32 个 32-bit GPR（`x0–x31`）+ 32 个 64-bit FPR（`f0–f31`，D 扩展天然可将复数 `(float re, float im)` 打包进单个 64-bit FP 寄存器，用单条 `fld`/`fsd` 吞吐 64 bit）。
- **自定义内部寄存器（ACR）**：仅需 1 个 64-bit 蝶形暂存寄存器（`ACR_BFLY`），避开标准 RISC-V 仅 1 个写回端口（`rd`）的限制。
- **流水化/多周期执行**：支持 1–2 拍流水化 MAC / 蝶形运算（通过 CSR `0x7C0` 诚实扣除 2 拍惩罚）。

---

## 2. 热点定位：为什么专攻 FIR + FFT/MDF + 跨核快速算法

基于初始 RV32IMAFDC（无 P 扩展、无 DSP 库，`-O3` + `-icount shift=0`）基线：

| 模块 | 初始基线 MCPS | 占比 | 核心热点算子 | 优化抓手 |
| :--- | :---: | :---: | :--- | :--- |
| **AMR-WB 12.65k Enc** | **82.56 MCPS** | 50.9% | `Syn_filt`/`Syn_filt_32`、`Residu`、`Convolve`、`cor_h_vec`、`cor_h_x`、`Down_samp`、`Pred_lt4`、`Dot_product12`、`search_ixiy` | Group A `ace.kmada`/`ace.kaddw` + `search_ixiy` 跨核无损外提（100% bit-exact） |
| **SpeexDSP 3A（128 ms）** | **60.55 MCPS** | 37.4% | 每 20 ms 24 次 320 点实数 FFT（占 21.94 MCPS）+ `mdf.c` 频域复数乘加 + `preprocess.c` `expf`/`pow`/`sqrtf` | 跨核手戳无递归 320 点 FFT（`fft320_fast.c`）+ Group B 打包复数指令 + `preprocess.c` 快速数学近似 |
| **AMR-WB 12.65k Dec** | **16.94 MCPS** | 10.5% | `wb_syn_filt`（16 阶）、`AmrWbInterpol`（24 阶 12.8k→16k 上采样） | Group A `ace.kmada`/`ace.kaddw` |
| **FWP DSP（Tx+Rx+DRC）** | **2.02 MCPS** | 1.2% | 5 个二阶 Biquad + 线性包络 DRC | 已极快，无需定制指令 |

---

## 3. ACE 定制指令集设计（12 条指令 + 1 个 64-bit ACR + 2 个 CSR）

### 3.1 Group A：Q15 定点 FIR / 相关加速（`custom-0 = 0b0001011`）

| 指令助记符 | 格式 / 编码（`opcode=0x0b`） | 语义（硬件行为） | 硬件代价与目标热点 | 实现状态 |
| :--- | :--- | :--- | :--- | :---: |
| **`ace.kmada rd, rs1, rs2`** | R-type (`f3=0, f7=0x00`) | 2×16-bit 有符号打包乘加并 32-bit 饱和；若单抽头中间值或双抽头和越界，则 `CSR 0x7C1` (`ace_sat_events`) 自增 1 | 复用 D25F 乘法器，极低门数；覆盖 `vo-amrwbenc` 11 个热点内核 + `opencore-amrwb` 解码 2 个 FIR | **已实现（实测）** |
| **`ace.kaddw rd, rs1, rs2`** | R-type (`f3=1, f7=0x00`) | 32-bit 有符号饱和加法：`rd = sat32((int64_t)rs1 + (int64_t)rs2)` | 替代 FIR 末端 Q-shift 饱和链 | **已实现（实测）** |

### 3.2 Group B：F32 复数 FFT / MDF 频域滤波加速（`custom-1 = 0b0101011`）

> 复用 64-bit `D` 浮点寄存器 + 同一对单精度 FMA 单元 + 1 个 64-bit `ACR_BFLY` 暂存寄存器，零新增乘法器覆盖 `mdf.c` + `fft320_fast.c` + `kiss_fft.c`。

| 指令助记符 | 格式 / 编码（`opcode=0x2b`） | 语义（硬件行为） | 延迟建模（`CSR 0x7C0`） | 实现状态 |
| :--- | :--- | :--- | :---: | :---: |
| **`ace.cmac.f32 fd, fs1, fs2`** | R-type (`f3=0, f7=0x00`) | `fd += fs1 * fs2` | 2 拍（`+1`） | **已实现** |
| **`ace.cmacc.f32 fd, fs1, fs2`** | R-type (`f3=1, f7=0x00`) | `fd += fs1 * conj(fs2)` | 2 拍（`+1`） | **已实现** |
| **`ace.cmagsq.f32 fd, fs1, fs1`** | R-type (`f3=2, f7=0x00`) | `fd.re += fs1.re^2 + fs1.im^2` | 1 拍（`+0`） | **已实现** |
| **`ace.bfly2.f32 fd, fs1, fs2, fs3`** | R4-type (`f3=3, f2=0x00`) | `t = fs2 * fs3; fd = fs1 + t; ACR_BFLY = fs1 - t` | 2 拍（`+1`） | **已实现** |
| **`ace.mvbfly.f32 fd`** | R-type (`f3=4, rs1=rs2=0`) | `fd = ACR_BFLY` | 1 拍（`+0`） | **已实现** |
| **`ace.cmul.f32 fd, fs1, fs2`** | R-type (`f3=5, f7=0x00`) | `fd = fs1 * fs2` | 2 拍（`+1`） | **已实现** |
| **`ace.cadd.f32` / `ace.csub.f32`** | R-type (`f3=6/7, f7=0x00`) | `fd = fs1 ± fs2` | 1 拍（`+0`） | **已实现** |
| **`ace.caddj.f32` / `ace.csubj.f32`** | R-type (`f3=6/7, f7=0x01`) | `fd = fs1 ± j*fs2`（Radix-4 ±90° 旋转合并） | 1 拍（`+0`） | **已实现** |

### 3.3 自定义只读 M-mode CSR（已实现于 QEMU `10.2.0` 补丁）

| CSR 地址 | 名称 | 语义 | 用途 |
| :---: | :--- | :--- | :--- |
| **`0x7C0`** | `ace_extra_cyc` | 每执行 1 次 `cmac`/`cmacc`/`cmul`/`bfly2` 自增 1 | 修正 `-icount shift=0` 2 拍延迟：`effective_cycles = Δmcycle + Δace_extra_cyc` |
| **`0x7C1`** | `ace_sat_events` | `ace.kmada` 单抽头中间值或双抽头和越界即自增 1 | `Δace_sat_events == 0` 实证双抽头 `ace.kmada` 与逐抽头 `L_mac` 全量等价 |

---

## 4. QEMU `10.2.0` 补丁包与一键落地

完整补丁与脚本位于 `patches/qemu-andes-ace/`（`xandes_ace.decode` / `trans_xace.c.inc` / `ace_helper.c` / `apply_to_qemu_10_2.py`），锁定 QEMU `10.2.x`，自动完成 `cpu.h`/`cpu.c`/`machine.c`/`helper.h`/`meson.build`/`translate.c`/`csr.c` 7 处修改。

---

## 5. 实测演进对账（QEMU `10.2.0` + GCC `12.2.0`，`-O3 -icount shift=0`）

> **全量正确性验证（v4）**：
> - `RV32_ACE=0`（v4 纯跨核软件）与 `RV32_ACE=1`（v4 全开）均 `EXITCODE=0`（`== PASS`）；
> - `ts26174-dec`（4/4）与 `ts26174-enc`（`T00_1265` / `T00_2385` / `T23_1265`）全部 **`0 mismatches` BIT-EXACT**（`T00_660` 为上游已知差异且逐帧一致），CSR `0x7C1` 实测 **`kmada_sat_events = 0`（ZERO-SAT ok）**；
> - 10 项 3GPP/FWP 声学用例（`TCLw=55.8 dB`、`ERLE=47.9 dB`、`ST_TCLw=47.8 dB`、`Idle=-82.1 dBFS`、`217Hz_notch=72.5 dB` 等）与原始基线**零劣化（0.0 dB 差异）全 PASS**。

| 模块（`-O3 -icount shift=0`，@400 MHz） | 原始基线 `ACE=0` | v3 纯软件 `ACE=0` | **v4 纯软件 `ACE=0`** | v3 全开 `ACE=1` | **v4 全开 `ACE=1`** | v4 相对原始基线 |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **AMR-WB 12.65k Enc** | 82.56 MCPS | 79.90 MCPS | **78.24 MCPS** | 55.70 MCPS | **50.64 MCPS** | **−38.7%（−31.92）** |
| **AMR-WB 12.65k Dec** | 16.94 MCPS | 16.94 MCPS | 16.94 MCPS | 14.63 MCPS | **14.63 MCPS** | **−13.6%（−2.31）** |
| **SpeexDSP 3A（64 ms）** | 50.10 MCPS | 41.56 MCPS | **37.19 MCPS** | 32.40 MCPS | **27.69 MCPS** | **−44.7%（−22.41）** |
| **SpeexDSP 3A（128 ms）** | 60.55 MCPS | 52.02 MCPS | **44.48 MCPS** | 39.81 MCPS | **31.48 MCPS** | **−48.0%（−29.07）** |
| ↳ *其中 1 拍流水 / 2 拍惩罚 (`0x7C0`)* | — | — | — | *38.54 + 1.27* | *30.00 + 1.48* | — |
| **FWP DSP（Tx+Rx+DRC）** | 2.02 MCPS | 2.02 MCPS | 2.02 MCPS | 2.02 MCPS | 2.02 MCPS | 0% |
| **标称全双工合计（128 ms）** | **162.07 (40.5%)** | 150.88 (37.7%) | **141.68 (35.4%)** | 112.16 (28.0%) | **98.77 (24.7%)** | **−39.1%（−63.30）** |
| **压测 AMR-WB 23.85k Enc (avg/max)** | 90.03 / 95.25 | 88.30 / 93.52 | 86.60 / 91.83 | 61.63 / 66.85 | **56.91 / 62.15** | **−36.8%** |
| **压测 FD 12.65k+3A128 (avg/max)** | 163.78 / 171.59 | 152.55 / 159.58 | 143.36 / 151.32 | 113.84 / 121.68 | **99.52 / 106.37** | **−39.2%（压测均值 <100）** |
| **压测 FD 23.85k+3A128 (avg/max)** | 171.99 / 186.92 | 163.14 / 170.06 | 153.93 / 161.95 | 120.49 / 132.93 | **107.99 / 115.71** | **−37.2% / −71.21 峰值** |

### 5.1 三核横向对比（v6 同版源码实测，`-O3 -icount shift=0`，128 ms 全双工——三核全部打进 `< 100 MCPS`）

> v5+v6 跨核与 ARM DSP 优化：`vo-amrwbenc` 补齐 5 处 `AMR_CM4_DSP` 宏守卫并为 `basic_op.h` 接入 ARM 硬件饱和 DSP 指令（`ssat`/`qadd`/`qsub`/`qadd16`/`qsub16`/`qdadd`/`qdsub`/`clz`）；`opencore-amrwb` 解码器 `oversamp_12k8_to_16k` 与 `wb_syn_filt` 接入 M4 `smlad`/`qadd`（M4 Dec `12.73 → 11.41 MCPS`）；SpeexDSP 消除 `WORD2INT` 软件双精度 `floor()` 与 `floorf` 调用、加 `-fno-math-errno`、`fft320_fast` 全展开去分支与指针步进、`filterbank` + `preprocess` 去别名展开、`mdf.c` `W_upd` 展开与 ARM `ldmdb/stmdb` 8 字块拷贝。

| 架构 / 配置 | 主频 | AMR-WB 12.65k (Enc / Dec) | 3A 16k (64 ms / 128 ms) | FWP DSP | **标称 128 ms 全双工** | CPU 占比 | 12.65k / 23.85k 压测峰值 |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **ARM Cortex-A7 (NEON + v6)** | 800 MHz | 34.10 / 12.62 | 22.99 / 24.75 | 2.44 | **73.91 MCPS** *(原 80.74)* | **9.2%** | 81.91 / 88.24 MCPS |
| **AndesCore D25F (v6 + ACE)** | 400 MHz | 50.64 / 14.63 | 25.63 / 29.35 | 2.02 | **96.64 MCPS** *(原 162.07)* | **24.2%** | 104.74 / 116.41 MCPS |
| **ARM Cortex-M4 (CMSIS-DSP + v6)** | 384 MHz | 49.29 / 11.41 | 30.96 / 36.58 | 2.31 | **99.59 MCPS** *(原 133.36)* | **25.9%** | 109.94 / 115.77 MCPS |
| **RV32IMAFDC (v4 纯软件, 无 ACE)** | 400 MHz | 78.24 / 16.94 | 37.19 / 44.48 | 2.02 | **141.68 MCPS** *(原 162.07)* | **35.4%** | 151.32 / 161.95 MCPS |
