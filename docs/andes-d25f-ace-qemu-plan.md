# AndesCore D25F ACE 自定义指令加速语音链路（FIR / FFT / MDF）与 QEMU 源码验证探索方案

> **目标**：基于 `amr_aec_estimate` 已实测的 RV32IMAFDC 基线（**162.07 MCPS** 标称 / **186.92 MCPS** 压测峰值），利用 AndesCore D25F 支持的 **ACE（Andes Custom Extension™）** 设计一组极简、低门数自定义指令，定向加速 **AMR-WB 定点 FIR/相关** 与 **SpeexDSP 3A 浮点 FFT/复数 MDF**，并通过修改 **QEMU `10.2.0` `target/riscv/` 源码 + GCC `.insn` 宏（零编译器修改）** 完成功能、饱和等价性与周期收益验证。

---

## 1. D25F 对 ACE 的硬件能力支撑

AndesCore D25F 原生支持 **ACE（Andes Custom Extension™）**，允许 SoC 架构师通过 Andes COPILOT 在 RISC-V 标准 `custom-0`（`0x0b`）/`custom-1`（`0x2b`）/`custom-2`（`0x5b`）/`custom-3`（`0x7b`）编码空间定义私有指令，关键硬件特性包括：
- **直接复用 D25F 既有寄存器堆**：32 个 32-bit GPR（`x0–x31`）+ 32 个 64-bit FPR（`f0–f31`，因为 D25F 带 `D` 双精度扩展，**天然可把一个复数 `(float re, float im)` 打包放进单个 64-bit FP 寄存器**，用单条 `fld`/`fsd` 一次吞吐 64 bit，无需额外扩大总线）。
- **自定义内部寄存器（ACR, ACE Custom Registers）**：可定义极小面积的 40/64-bit 饱和累加器（`acc0..acc3`）或复数蝶形暂存寄存器，避开标准 RISC-V 仅 1 个写回端口（`rd`）的限制。
- **自定义内存端口（ACM）与流水化/多周期执行**：可直接对接 D25F 的低延迟本地内存 **DLM**，支持 1–2 拍流水化 MAC / 蝶形运算。

---

## 2. 热点定位：为什么专攻 FIR + FFT/MDF 收益最大

基于已实测的 RV32IMAFDC（无 P 扩展、无 DSP 库，`-O3` + `-icount shift=0`）基线：

| 模块 | RV32IMAFDC 实测 MCPS | 占比 | 核心热点算子 | 瓶颈根因 |
| :--- | :---: | :---: | :--- | :--- |
| **AMR-WB 12.65k Enc** | **82.56 MCPS** | 50.9% | `Syn_filt`、`Residu`、`Convolve`、`cor_h_vec`、`search_ixiy`、`Pred_lt4` | 纯 Q15 定点 16–32 阶 FIR/相关，缺硬件饱和加减与 2×16-bit 打包 MAC |
| **SpeexDSP 3A（128 ms）** | **60.55 MCPS** | 37.4% | `kiss_fft`（蝶形变换）、`mdf.c`（频域复数乘加 `spectral_mul_accum` / `weighted_spectral_mul_conj` / `power_spectrum`） | 每次复数 MAC 需 4 条 `fmadd.s`/`fmsub.s` + 多次 `flw`/`fsw` 拆装实虚部 |
| **AMR-WB 12.65k Dec** | **16.94 MCPS** | 10.5% | `synthesis_amr_wb`、`Pred_lt4`、`phase_dispersion` | 同上（Q15 FIR + 插值滤波） |
| **FWP DSP（Tx+Rx+DRC）** | **2.02 MCPS** | 1.2% | 5 个二阶 Biquad + 线性包络 DRC | 已极快，无需定制指令 |

---

## 3. ACE 定制指令集设计（v1 已实现 5 条 + v2 规划 3 条）

### 3.1 Group A：Q15 定点 FIR / 相关加速（`custom-0 = 0b0001011`）

| 指令助记符 | 格式 / 编码（`opcode=0x0b`） | 语义（硬件行为） | 硬件代价与目标热点 | 当前实现状态 |
| :--- | :--- | :--- | :--- | :---: |
| **`ace.kmada rd, rs1, rs2`** | R-type (`f3=0, f7=0x00`) | 2×16-bit 有符号打包乘加并 32-bit 饱和：`rd = sat32(rd + s16(rs1.lo)*s16(rs2.lo) + s16(rs1.hi)*s16(rs2.hi))`；若单抽头中间值或双抽头和越界，则 `CSR 0x7C1` (`ace_sat_events`) 自增 1 | 复用 D25F 乘法器，极低门数；覆盖 `vo-amrwbenc` 6 个热点内核（`dot`/`Convolve`/`Residu`/`Syn_filt`/`cor_h_vec_012`/`cor_h_vec_30`） | **已实现（v1-fix 实测）** |
| **`ace.kaddw rd, rs1, rs2`** | R-type (`f3=1, f7=0x00`) | 32-bit 有符号饱和加法：`rd = sat32((int64_t)rs1 + (int64_t)rs2)` | 替代 `Residu`/`Syn_filt` 末端 Q-shift 饱和链（对应 Cortex-M4 `__QADD`） | **已实现（v1-fix 实测）** |
| **`ace.kmada.acr acc, rs1, rs2`** | R-type (`f3=2, f7=acc_id`) | 累加进 40-bit 内部 ACR 累加器（防中间溢出），单拍吞吐 2 个 FIR 抽头 | 长阶 FIR（32–64 阶）零溢出 | **规划未实现（v2）** |
| **`ace.mrac rd, acc, shamt`** | I/R-type (`f3=3`) | 读出 40-bit ACR，带四舍五入右移 `shamt` 并饱和截断为 Q15/Q31 输出到 `rd`，可选清零 `acc` | 1 条指令完成 FIR 末端的 `round + shift + sat16` | **规划未实现（v2）** |

### 3.2 Group B：F32 复数 FFT / MDF 频域滤波加速（`custom-1 = 0b0101011`）

> **核心巧思**：直接复用 D25F 的 **64-bit `D` 浮点寄存器** 存放打包复数 `cfloat = { float re (bits 31:0), float im (bits 63:32) }`。一条 `fld`/`fsd` 直接加载/写回实部+虚部（`rv32_ace.h` 使用内联汇编 `fld`/`fsd`/`flw`/`fsw`，经 `objdump` 验证零栈拷贝）。

| 指令助记符 | 格式 / 编码（`opcode=0x2b`） | 语义（硬件行为） | 硬件代价与目标热点 | 当前实现状态 |
| :--- | :--- | :--- | :--- | :---: |
| **`ace.cmac.f32 fd, fs1, fs2`** | R-type (`f3=0, f7=0x00`) | 复数乘加：`fd.re += fs1.re*fs2.re - fs1.im*fs2.im`; `fd.im += fs1.re*fs2.im + fs1.im*fs2.re`（`CSR 0x7C0` 计 +1 额外拍） | 2 个单精度 FMA 单元（2 拍流水）；直击 `mdf.c` `spectral_mul_accum` | **已实现（v1-fix 实测）** |
| **`ace.cmacc.f32 fd, fs1, fs2`** | R-type (`f3=1, f7=0x00`) | 共轭复数乘加（`fs1 * conj(fs2)`）：`fd.re += r1*r2 + i1*i2`; `fd.im += i1*r2 - r1*i2`（`CSR 0x7C0` 计 +1 额外拍） | 直击 `mdf.c` `weighted_spectral_mul_conj` | **已实现（v1-fix 实测）** |
| **`ace.cmagsq.f32 fd, fs1, fs1`** | R-type (`f3=2, f7=0x00`) | 复数模平方累加：`fd.re += fs1.re^2 + fs1.im^2` | 直击 `mdf.c` `power_spectrum` / `power_spectrum_accum` | **已实现（v1-fix 实测）** |
| **`ace.bfly2.f32 fd, fs1, fs2, fs3`** | R4-type (`f3=3`, `rs3=twiddle`) | Radix-2 复数蝶形：`t = fs2 * fs3`; `fd = fs1 + t`; `ACR_BFLY = fs1 - t`（配 `ace.mvbfly`） | 加速 `kiss_fft.c` Radix-2/4 蝶形（**注：v1-fix 尚未改动 `kiss_fft.c`**） | **规划未实现（v2）** |

### 3.3 自定义只读 M-mode CSR（已实现于 QEMU `10.2.0` 补丁）

| CSR 地址 | 名称 | 语义 | 用途 |
| :---: | :--- | :--- | :--- |
| **`0x7C0`** | `ace_extra_cyc` | 每执行 1 次 `ace.cmac.f32` / `ace.cmacc.f32` 自增 1 | 修正 QEMU `-icount shift=0` 默认“每指令 1 拍”的误差：`effective_cycles = Δmcycle + Δace_extra_cyc` |
| **`0x7C1`** | `ace_sat_events` | `ace.kmada` 执行时若单抽头中间值 `acc + a0*b0` 或双抽头总和超出 `int32` 范围即自增 1 | 跑完全量 TS 26.174 后若 `Δace_sat_events == 0`，从实证上证明双抽头 `ace.kmada` 与逐抽头 `L_mac` 完全等价 |

---

## 4. QEMU `10.2.0` 补丁包与一键落地

完整补丁文件与自动打补丁脚本位于仓库 `patches/qemu-andes-ace/`：
- `xandes_ace.decode` / `trans_xace.c.inc` / `ace_helper.c`
- `apply_to_qemu_10_2.py`：锁定 QEMU `10.2.x`，自动完成 `cpu.h`、`cpu.c`（reset 清零）、`machine.c`（`vmstate_ace`）、`helper.h`、`meson.build`、`translate.c`、`csr.c`（`0x7C0`/`0x7C1`）7 处修改，并支持 `--commit` 直接生成 `git format-patch`。

---

## 5. 实测对账（QEMU `10.2.0`，`-O3 -icount shift=0`）

### 5.1 第二轮四组 A/B 实测（v1-fix：直出 `lw`，GCC `12.2.0` + 自编译补丁 QEMU `10.2.0`）

> **正确性与反汇编验证**：
> - 四组均输出 `EXITCODE=0`（`== PASS`）；`ts26174-dec`（4/4）与 `ts26174-enc`（`T00_1265` / `T00_2385` / `T23_1265`）全部 `0 mismatches`（`T00_660` 与基线逐帧一致为上游已知差异）；**`kmada_sat_events = 0`（CSR `0x7C1`，ZERO-SAT ok）**；10 项 3GPP/FWP 声学用例与基线逐项一致并全 PASS。
> - `amrwb_enc_cm4.o` 反汇编确认 `amrwb_dot_s16_cm4` 内循环已直接生成 `lw → lw → .4byte 0x68878b (ace.kmada)`（4 抽头仅 10 条指令 = 2.5 拍/抽头，**零 `lbu`/`lhu` 字节拼装**）。

| 模块（`-O3 -icount shift=0`，@400 MHz） | 基线 `ACE=0` | **组 1：v1-fix 全开** (`KERNEL=1, INSN=1`) | 组 2：仅内核结构 (`KERNEL=1, INSN=0`) | 组 3：仅 3A MDF (`KERNEL=0`) | v1-fix 相对基线 |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **AMR-WB 12.65k Enc** | 82.56 MCPS | **66.68 MCPS** | 99.33 MCPS | 82.56 MCPS | **−19.2%（−15.88）** |
| **AMR-WB 12.65k Dec** | 16.94 MCPS | 16.94 MCPS | 16.94 MCPS | 16.94 MCPS | 0%（未改） |
| **SpeexDSP 3A（64 ms）** | 50.10 MCPS | **46.25 MCPS** | 46.25 MCPS | 46.25 MCPS | **−7.7%（−3.85）** |
| ↳ *其中 1 拍流水 / 2 拍惩罚 (`0x7C0`)* | — | *45.92 + 0.33 MCPS* | *45.92 + 0.33 MCPS* | *45.92 + 0.33 MCPS* | — |
| **SpeexDSP 3A（128 ms）** | 60.55 MCPS | **53.65 MCPS** | 53.65 MCPS | 53.65 MCPS | **−11.4%（−6.90）** |
| ↳ *其中 1 拍流水 / 2 拍惩罚 (`0x7C0`)* | — | *53.03 + 0.62 MCPS* | *53.03 + 0.62 MCPS* | *53.03 + 0.62 MCPS* | — |
| **FWP DSP（Tx+Rx+DRC）** | 2.02 MCPS | 2.02 MCPS | 2.02 MCPS | 2.02 MCPS | 0% |
| **标称全双工合计（128 ms）** | **162.07 MCPS (40.5%)** | **139.29 MCPS (34.8%)** | 171.94 MCPS (43.0%) | 155.17 MCPS (38.8%) | **−14.1%（−22.78）** |
| **200 帧压测 AMR-WB 23.85k Enc (avg/max)** | 90.03 / 95.25 | **73.53 / 78.75** | 105.98 / 111.19 | 90.03 / 95.25 | **−18.3%** |
| **200 帧压测 FD 12.65k+3A128 (avg/max)** | 163.78 / 171.59 | **140.99 / 148.80** | 173.64 / 181.45 | 156.88 / 164.69 | **−13.9%** |
| **200 帧压测 FD 23.85k+3A128 (avg/max)** | 171.99 / 186.92 | **148.59 / 163.56** | 181.04 / 196.00 | 165.09 / 180.05 | **−13.6%** |

### 5.2 关键归因与三核横向位置

1. **`memcpy` → 直出 `lw` 翻转了 46.58 MCPS**：第一轮 GLM 实测（GCC 10.2，`5ea5411`）因 `load_s16x2()` 走 `memcpy` 导致 AMR-WB Enc 从 `83.18` 倒退到 `113.26 MCPS`（`+36.2%`）；改为 `ace_load_s16x2` 内联 `lw` 后直接降到 **`66.68 MCPS`（`−19.2%`）**。
2. **A/B 隔离揭示进一步挖潜空间**：组 2（`KERNEL=1, INSN=0`）为 `99.33 MCPS`，比基线 `82.56 MCPS` 多出 `+16.77 MCPS` 的跨文件调用/外层循环开销；而仅 `ace.kmada` 一条指令本身就砍掉了 **`32.65 MCPS`（−32.9%）**。后续若将短循环（如 `Residu`、`Syn_filt` 16 阶）改为静态内联或引入 `ace.kmada.acr`，AMR-WB Enc 仍可再省 ~10–15 MCPS。
3. **3A `0x7C0` 2 拍惩罚仅 0.62 MCPS**：128 ms 尾长下 MDF 复数 MAC 惩罚仅占 0.62 MCPS（说明 3A 剩余 53 MCPS 的绝对大头在 **`kiss_fft.c` 蝶形变换**），下一阶段（v2）在 `kiss_fft.c` 落地 `ace.bfly2.f32` 是 3A 降载的最大杠杆。
4. **横向对比**：仅凭 v1-fix 的 5 条极简指令，D25F @ 400 MHz 的标称负载已从 **40.5%（162.07 MCPS）** 降至 **34.8%（139.29 MCPS）**，**CPU 负载占比已追平 Cortex-M4 @ 384 MHz + CMSIS-DSP（34.7% / 133.36 MCPS）**。
