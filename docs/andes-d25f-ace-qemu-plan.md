# AndesCore D25F ACE 自定义指令加速语音链路（FIR / FFT / MDF）与 QEMU 源码验证探索方案

> **目标**：基于 `amr_aec_estimate` 已实测的 RV32IMAFDC 基线（**162.07 MCPS** 标称 / **186.92 MCPS** 压测峰值），利用 AndesCore D25F 支持的 **ACE（Andes Custom Extension™）** 设计一组极简、低门数自定义指令，定向加速 **AMR-WB 定点 FIR/相关** 与 **SpeexDSP 3A 浮点 FFT/复数 MDF**，并通过修改 **QEMU `10.2.0` `target/riscv/` 源码 + GCC `.insn` 宏（零编译器修改）** 完成功能、饱和等价性与周期收益验证。

---

## 1. D25F 对 ACE 的硬件能力支撑

AndesCore D25F 原生支持 **ACE（Andes Custom Extension™）**，允许 SoC 架构师通过 Andes COPILOT 在 RISC-V 标准 `custom-0`（`0x0b`）/`custom-1`（`0x2b`）/`custom-2`（`0x5b`）/`custom-3`（`0x7b`）编码空间定义私有指令，关键硬件特性包括：
- **直接复用 D25F 既有寄存器堆**：32 个 32-bit GPR（`x0–x31`）+ 32 个 64-bit FPR（`f0–f31`，因为 D25F 带 `D` 双精度扩展，**天然可把一个复数 `(float re, float im)` 打包放进单个 64-bit FP 寄存器**，用单条 `fld`/`fsd` 一次吞吐 64 bit，无需额外扩大总线）。
- **自定义内部寄存器（ACR, ACE Custom Registers）**：可定义极小面积的 40/64-bit 饱和累加器或复数蝶形暂存寄存器（`ACR_BFLY`），避开标准 RISC-V 仅 1 个写回端口（`rd`）的限制。
- **自定义内存端口（ACM）与流水化/多周期执行**：可直接对接 D25F 的低延迟本地内存 **DLM**，支持 1–2 拍流水化 MAC / 蝶形运算。

---

## 2. 热点定位：为什么专攻 FIR + FFT/MDF 收益最大

基于已实测的 RV32IMAFDC（无 P 扩展、无 DSP 库，`-O3` + `-icount shift=0`）基线：

| 模块 | RV32IMAFDC 实测 MCPS | 占比 | 核心热点算子 | 瓶颈根因 |
| :--- | :---: | :---: | :--- | :--- |
| **AMR-WB 12.65k Enc** | **82.56 MCPS** | 50.9% | `Syn_filt`/`Syn_filt_32`、`Residu`、`Convolve`、`cor_h_vec`、`cor_h_x`、`Down_samp`、`Pred_lt4`、`Dot_product12`、`search_ixiy` | 纯 Q15 定点 16–32 阶 FIR/相关，缺硬件饱和加减与 2×16-bit 打包 MAC |
| **SpeexDSP 3A（128 ms）** | **60.55 MCPS** | 37.4% | `kiss_fft`（Radix-2/4/5 蝶形）+ `kiss_fftr`、`mdf.c`（频域复数乘加）、`preprocess.c` | 每次复数 MAC/蝶形需 4 条 `fmadd.s`/`fmsub.s` + 多次 `flw`/`fsw` 拆装实虚部 |
| **AMR-WB 12.65k Dec** | **16.94 MCPS** | 10.5% | `wb_syn_filt`、`AmrWbInterpol`（24 阶 12.8k→16k 上采样）、`Pred_lt4` | 同上（Q15 FIR + 插值滤波） |
| **FWP DSP（Tx+Rx+DRC）** | **2.02 MCPS** | 1.2% | 5 个二阶 Biquad + 线性包络 DRC | 已极快，无需定制指令 |

---

## 3. ACE 定制指令集设计（v2 已实现 12 条 + 1 个 64-bit ACR + 2 个 CSR）

### 3.1 Group A：Q15 定点 FIR / 相关加速（`custom-0 = 0b0001011`）

| 指令助记符 | 格式 / 编码（`opcode=0x0b`） | 语义（硬件行为） | 硬件代价与目标热点 | 当前实现状态 |
| :--- | :--- | :--- | :--- | :---: |
| **`ace.kmada rd, rs1, rs2`** | R-type (`f3=0, f7=0x00`) | 2×16-bit 有符号打包乘加并 32-bit 饱和：`rd = sat32(rd + s16(rs1.lo)*s16(rs2.lo) + s16(rs1.hi)*s16(rs2.hi))`；若单抽头中间值或双抽头和越界，则 `CSR 0x7C1` (`ace_sat_events`) 自增 1 | 复用 D25F 乘法器，极低门数；覆盖 `vo-amrwbenc` 11 个热点内核 + `opencore-amrwb` 解码 `wb_syn_filt`/`AmrWbInterpol` | **已实现（v2 实测）** |
| **`ace.kaddw rd, rs1, rs2`** | R-type (`f3=1, f7=0x00`) | 32-bit 有符号饱和加法：`rd = sat32((int64_t)rs1 + (int64_t)rs2)` | 替代 `Residu`/`Syn_filt`/`Down_samp`/`Pred_lt4`/`AmrWbInterpol` 末端 Q-shift 饱和链 | **已实现（v2 实测）** |
| **`ace.kmada.acr` / `ace.mrac`** | R/I-type (`f3=2,3`) | 40-bit 内部 ACR 累加 + 单指令舍入右移饱和截断 | 长阶 FIR 进一步省末端移位饱和链 | **后续可选（v3）** |

### 3.2 Group B：F32 复数 FFT / MDF 频域滤波加速（`custom-1 = 0b0101011`）

> **核心巧思**：直接复用 D25F 的 **64-bit `D` 浮点寄存器** 存放打包复数 `cfloat = { float re (bits 31:0), float im (bits 63:32) }`，并复用同一对单精度 FMA 单元 + 1 个 64-bit `ACR_BFLY` 暂存寄存器，零新增乘法器覆盖 `mdf.c` + `kiss_fft.c`（Radix-2/4/5）+ `kiss_fftr.c`。

| 指令助记符 | 格式 / 编码（`opcode=0x2b`） | 语义（硬件行为） | 延迟建模（`CSR 0x7C0`） | 当前实现状态 |
| :--- | :--- | :--- | :---: | :---: |
| **`ace.cmac.f32 fd, fs1, fs2`** | R-type (`f3=0, f7=0x00`) | `fd += fs1 * fs2` | 2 拍（`+1`） | **已实现（v1/v2）** |
| **`ace.cmacc.f32 fd, fs1, fs2`** | R-type (`f3=1, f7=0x00`) | `fd += fs1 * conj(fs2)` | 2 拍（`+1`） | **已实现（v1/v2）** |
| **`ace.cmagsq.f32 fd, fs1, fs1`** | R-type (`f3=2, f7=0x00`) | `fd.re += fs1.re^2 + fs1.im^2` | 1 拍（`+0`） | **已实现（v1/v2）** |
| **`ace.bfly2.f32 fd, fs1, fs2, fs3`** | R4-type (`f3=3, f2=0x00`) | `t = fs2 * fs3; fd = fs1 + t; ACR_BFLY = fs1 - t`（`kf_bfly2` / `kiss_fftr`） | 2 拍（`+1`） | **已实现（v2 实测）** |
| **`ace.mvbfly.f32 fd`** | R-type (`f3=4, rs1=rs2=0`) | `fd = ACR_BFLY`（读出蝶形差项） | 1 拍（`+0`） | **已实现（v2 实测）** |
| **`ace.cmul.f32 fd, fs1, fs2`** | R-type (`f3=5, f7=0x00`) | `fd = fs1 * fs2`（`kf_bfly4` / `kf_bfly5`） | 2 拍（`+1`） | **已实现（v2 实测）** |
| **`ace.cadd.f32` / `ace.csub.f32`** | R-type (`f3=6/7, f7=0x00`) | `fd = fs1 ± fs2`（打包 2×FP32 加减） | 1 拍（`+0`） | **已实现（v2 实测）** |
| **`ace.caddj.f32` / `ace.csubj.f32`** | R-type (`f3=6/7, f7=0x01`) | `fd = fs1 ± j*fs2`（Radix-4 ±90° 旋转合并） | 1 拍（`+0`） | **已实现（v2 实测）** |

### 3.3 自定义只读 M-mode CSR（已实现于 QEMU `10.2.0` 补丁）

| CSR 地址 | 名称 | 语义 | 用途 |
| :---: | :--- | :--- | :--- |
| **`0x7C0`** | `ace_extra_cyc` | 每执行 1 次 `cmac`/`cmacc`/`cmul`/`bfly2` 自增 1 | 修正 QEMU `-icount shift=0` 默认“每指令 1 拍”误差：`effective_cycles = Δmcycle + Δace_extra_cyc` |
| **`0x7C1`** | `ace_sat_events` | `ace.kmada` 执行时若单抽头中间值或双抽头和超出 `int32` 即自增 1 | 跑完全量 TS 26.174 后若 `Δace_sat_events == 0`，实证双抽头 `ace.kmada` 与逐抽头 `L_mac` 完全等价 |

---

## 4. QEMU `10.2.0` 补丁包与一键落地

完整补丁文件与自动打补丁脚本位于仓库 `patches/qemu-andes-ace/`：
- `xandes_ace.decode` / `trans_xace.c.inc` / `ace_helper.c`
- `apply_to_qemu_10_2.py`：锁定 QEMU `10.2.x`，自动完成 `cpu.h`、`cpu.c`（reset 清零）、`machine.c`（`vmstate_ace` 含 `ace_acr_bfly`）、`helper.h`、`meson.build`、`translate.c`、`csr.c`（`0x7C0`/`0x7C1`）7 处修改，支持幂等从 v1 升级到 v2，并支持 `--commit` 生成 `git format-patch`。

---

## 5. 实测演进对账（QEMU `10.2.0` + GCC `12.2.0`，`-O3 -icount shift=0`）

> **全量正确性验证**：
> - `EXITCODE=0`（`== PASS`）；`ts26174-dec`（4/4）与 `ts26174-enc`（`T00_1265` / `T00_2385` / `T23_1265`）全 **`0 mismatches` BIT-EXACT**（`T00_660` 与基线逐帧一致为上游已知差异）；**`kmada_sat_events = 0`（CSR `0x7C1`，ZERO-SAT ok）**；10 项 3GPP/FWP 声学用例与基线逐项一致并全 PASS。
> - 反汇编确认 `amrwb_enc_cm4.o` 内零 `lbu`/`lhu` 字节拼装（`amrwb_dot_s16_cm4` 直出 `lw → lw → ace.kmada`），`kiss_fft.o` / `kiss_fftr.o` 共生成 43 条 `custom-1` 复数 FFT 指令。

| 模块（`-O3 -icount shift=0`，@400 MHz） | 基线 `ACE=0` | v1-fix（5 指令，`lw` 修复） | **v2（12 指令 + `kiss_fft` + 编解码扩展）** | v2 相对基线 |
| :--- | :---: | :---: | :---: | :---: |
| **AMR-WB 12.65k Enc** | 82.56 MCPS | 66.68 MCPS（−19.2%） | **58.36 MCPS** | **−29.3%（−24.20）** |
| **AMR-WB 12.65k Dec** | 16.94 MCPS | 16.94 MCPS（0%） | **14.63 MCPS** | **−13.6%（−2.31）** |
| **SpeexDSP 3A（64 ms）** | 50.10 MCPS | 46.25 MCPS（−7.7%） | **39.77 MCPS** | **−20.6%（−10.33）** |
| ↳ *其中 1 拍流水 / 2 拍惩罚 (`0x7C0`)* | — | *45.92 + 0.33 MCPS* | *38.59 + 1.18 MCPS* | — |
| **SpeexDSP 3A（128 ms）** | 60.55 MCPS | 53.65 MCPS（−11.4%） | **47.17 MCPS** | **−22.1%（−13.38）** |
| ↳ *其中 1 拍流水 / 2 拍惩罚 (`0x7C0`)* | — | *53.03 + 0.62 MCPS* | *45.70 + 1.46 MCPS* | — |
| **FWP DSP（Tx+Rx+DRC）** | 2.02 MCPS | 2.02 MCPS | 2.02 MCPS | 0% |
| **标称全双工合计（128 ms）** | **162.07 MCPS (40.5%)** | 139.29 MCPS (34.8%) | **122.18 MCPS (30.5%)** | **−24.6%（−39.89）** |
| **200 帧压测 AMR-WB 23.85k Enc (avg/max)** | 90.03 / 95.25 | 73.53 / 78.75 | **63.36 / 68.58 MCPS** | **−29.6%** |
| **200 帧压测 FD 12.65k+3A128 (avg/max)** | 163.78 / 171.59 | 140.99 / 148.80 | **123.89 / 131.70 MCPS** | **−24.4%** |
| **200 帧压测 FD 23.85k+3A128 (avg/max)** | 171.99 / 186.92 | 148.59 / 163.56 | **129.64 / 144.60 MCPS** | **−24.6%** |

### 5.1 三核横向对比与进一步破百（< 100 MCPS）路径

| 架构 / 配置 | 主频 | 标称 128 ms 全双工 | CPU 占比 | 23.85k 压测峰值 |
| :--- | :---: | :---: | :---: | :---: |
| **ARM Cortex-A7 (NEON)** | 800 MHz | 80.74 MCPS | 10.1% | 96.79 MCPS |
| **AndesCore D25F + ACE v2（12 指令）** | 400 MHz | **122.18 MCPS** | **30.5%** | **144.60 MCPS** |
| **ARM Cortex-M4 (CMSIS-DSP)** | 384 MHz | 133.36 MCPS | 34.7% | 147.63 MCPS |
| **RV32IMAFDC 基线（无 ACE）** | 400 MHz | 162.07 MCPS | 40.5% | 186.92 MCPS |

- **当前定位**：D25F + ACE v2 已以 **122.18 MCPS（30.5% @400 MHz）** 反超 Cortex-M4 + CMSIS-DSP（133.36 MCPS / 34.7% @384 MHz），净省 39.89 MCPS（−24.6%）。
- **继续向 < 100 MCPS 冲刺的剩余两块大头（v3 候选）**：
  1. **AMR-WB Enc 剩余 58.36 MCPS**：核心热点已转移到 `c4t64fx.c` 的 ACELP 码本搜索（`search_ixiy` / `cor_h`），属于 16-bit 并行比较/最大比值搜索（`ps^2 * alpk > psk * alp`），而非单纯 FIR MAC。
  2. **3A 128 ms 剩余 47.17 MCPS**：`kiss_fft` + `mdf` 复数乘加完成后，剩余热点在 `preprocess.c` 的标量 `exp`/`log`/`sqrt` 超越函数与频带能量统计，以及 `mdf.c` 的权重更新与时域加窗循环。
