# AndesCore D25F ACE 自定义指令加速语音链路（FIR / FFT / MDF）与 QEMU 源码验证探索方案

> **目标**：基于 `amr_aec_estimate` 已实测的 RV32IMAFDC 基线（**162.07 MCPS** 标称 / **186.92 MCPS** 压测峰值），利用 AndesCore D25F 支持的 **ACE（Andes Custom Extension™）** 设计一组极简、低门数自定义指令，定向加速 **AMR-WB 定点 FIR/相关** 与 **SpeexDSP 3A 浮点 FFT/复数 MDF**，并通过修改 **QEMU `target/riscv/` 源码 + GCC `.insn` 宏（零编译器修改）** 快速完成功能与周期收益验证。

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
| **SpeexDSP 3A（128 ms）** | **60.55 MCPS** | 37.4% | `kiss_fft`（蝶形变换）、`mdf.c`（频域复数乘加 `spectral_mul_accum` / `weighted_spectral_mul_conj_add` / `power_spectrum`） | 每次复数 MAC 需 4 条 `fmadd.s`/`fmsub.s` + 多次 `flw`/`fsw` 拆装实虚部 |
| **AMR-WB 12.65k Dec** | **16.94 MCPS** | 10.5% | `synthesis_amr_wb`、`Pred_lt4`、`phase_dispersion` | 同上（Q15 FIR + 插值滤波） |
| **FWP DSP（Tx+Rx+DRC）** | **2.02 MCPS** | 1.2% | 5 个二阶 Biquad + 线性包络 DRC | 已极快，无需定制指令 |

**结论**：只要用 **7 条以内极简 ACE 指令**覆盖 **Q15 双抽头饱和 FIR** 与 **打包 64-bit 复数 F32 MAC/蝶形**，就能命中全链路 **> 85%** 的算力。

---

## 3. ACE 定制指令集设计（共 7 条，分两组）

### 3.1 Group A：Q15 定点 FIR / 相关加速（`custom-0 = 0b0001011`）

| 指令助记符 | 格式 / 编码（`opcode=0x0b`） | 语义（硬件行为） | 硬件代价与目标热点 |
| :--- | :--- | :--- | :--- |
| **`ace.kmada rd, rs1, rs2`** | R-type (`f3=0, f7=0x00`) | 2×16-bit 有符号打包乘加并 32-bit 饱和：`rd = sat32(rd + s16(rs1.lo)*s16(rs2.lo) + s16(rs1.hi)*s16(rs2.hi))` | 复用 D25F 乘法器，极低门数；直接覆盖 `Syn_filt`/`Residu`/`Convolve`/`cor_h_vec`/`Pred_lt4` |
| **`ace.kmada.acr acc, rs1, rs2`** | R-type (`f3=1, f7=acc_id`) | 累加进 40-bit 内部 ACR 累加器（防中间溢出），单拍吞吐 2 个 FIR 抽头 | 消除 `L_mac` 中间饱和判断，长阶 FIR（32–64 阶）零溢出 |
| **`ace.mrac rd, acc, shamt`** | I/R-type (`f3=2`) | 读出 40-bit ACR，带四舍五入右移 `shamt` 并饱和截断为 Q15/Q31 输出到 `rd`，可选清零 `acc` | 1 条指令完成 FIR 末端的 `round + shift + sat16` |

### 3.2 Group B：F32 复数 FFT / MDF 频域滤波加速（`custom-1 = 0b0101011`）

> **核心巧思**：直接复用 D25F 的 **64-bit `D` 浮点寄存器** 存放打包复数 `cfloat = { float re (bits 31:0), float im (bits 63:32) }`。一条 `fld` 即可同时加载实部和虚部！

| 指令助记符 | 格式 / 编码（`opcode=0x2b`） | 语义（硬件行为） | 硬件代价与目标热点 |
| :--- | :--- | :--- | :--- |
| **`ace.cmac.f32 fd, fs1, fs2`** | R-type (`f3=0, f7=0x00`) | 复数乘加：`fd.re += fs1.re*fs2.re - fs1.im*fs2.im`; `fd.im += fs1.re*fs2.im + fs1.im*fs2.re` | 2 个单精度 FMA 单元（2 拍流水），1 条指令替代 4 条 FMA + 拆包；直击 `mdf.c` `spectral_mul_accum` |
| **`ace.cmacc.f32 fd, fs1, fs2`** | R-type (`f3=1, f7=0x00`) | 共轭复数乘加（`fs1 * conj(fs2)`）：`fd.re += r1*r2 + i1*i2`; `fd.im += i1*r2 - r1*i2` | 直击 `mdf.c` `weighted_spectral_mul_conj_add`（自适应权重更新核心） |
| **`ace.cmagsq.f32 fd, fs1`** | R-type (`f3=2, f7=0x00`) | 复数模平方累加：`fd.re += fs1.re^2 + fs1.im^2`（或覆盖模式 `f7=0x01`） | 直击 `power_spectrum` / `power_spectrum_accum` |
| **`ace.bfly2.f32 fd, fs1, fs2, fs3`** | R4-type (`f3=3`, 用 `rs3=twiddle`) | Radix-2 复数蝶形：`t = fs2 * fs3`; `fd = fs1 + t`; `ACR_BFLY = fs1 - t`（随后用 `ace.mvbfly fd2` 读出 `ACR_BFLY`） | 2 条指令完成整个复数 Radix-2 蝶形（原标量需 ~14 条指令），大幅加速 `kiss_fft` |

---

## 4. 修改 QEMU 源码的极简落地步骤（无需改 GCC！）

### 4.1 软件侧：用 GCC `.insn` 直接发射自定义指令（零编译器改动）
GCC 12+ 的 `riscv64-unknown-elf-gcc` 原生支持 `.insn r` / `.insn r4` 伪指令，在 C 头文件（如 `src/alg/rv32_ace.h`）里封装内联汇编即可，无需重新编译 GCC/binutils：

```c
/* Example: ace.kmada rd, rs1, rs2  (custom-0 = 0x0b, funct3 = 0, funct7 = 0x00) */
static inline int32_t ace_kmada(int32_t acc, uint32_t pair_a, uint32_t pair_b) {
    __asm__ volatile (
        ".insn r 0x0b, 0, 0x00, %0, %1, %2"
        : "+r"(acc) : "r"(pair_a), "r"(pair_b)
    );
    return acc;
}

/* Example: ace.cmac.f32 fd, fs1, fs2 (custom-1 = 0x2b, funct3 = 0, funct7 = 0x00)
 * Packed complex float stored in 64-bit double register (re=lo32, im=hi32). */
static inline uint64_t ace_cmac_f32(uint64_t acc_c, uint64_t a_c, uint64_t b_c) {
    double acc_d, a_d, b_d;
    __builtin_memcpy(&acc_d, &acc_c, 8);
    __builtin_memcpy(&a_d,   &a_c,   8);
    __builtin_memcpy(&b_d,   &b_c,   8);
    __asm__ volatile (
        ".insn r 0x2b, 0, 0x00, %0, %1, %2"
        : "+f"(acc_d) : "f"(a_d), "f"(b_d)
    );
    __builtin_memcpy(&acc_c, &acc_d, 8);
    return acc_c;
}
```

### 4.2 QEMU 源码修改清单（仅需改动 `target/riscv/` 下 5 处，~200 行代码）

拉取 QEMU 源码（建议 `v8.2` 或 `v9.x`）并仅编译 `riscv32-softmmu`（`./configure --target-list=riscv32-softmmu`）：

1. **`target/riscv/cpu.h`**：在 `CPURISCVState` 结构体末尾添加 ACE 状态与周期统计字段：
   ```c
   int64_t  ace_acr[4];        /* 40/64-bit FIR accumulators */
   uint64_t ace_bfly_out;      /* Paired complex output for ace.bfly2.f32 */
   uint64_t ace_extra_cycles;  /* Optional: count multi-cycle RTL penalty (readable via CSR 0x7C0) */
   ```
2. **`target/riscv/xandes_ace.decode`**（新建 decodetree 描述文件，并在 `target/riscv/meson.build` 中注册）：
   ```text
   # Fields
   %rd    7:5
   %rs1   15:5
   %rs2   20:5
   %rs3   27:5
   %f7    25:7

   # Group A: custom-0 (0001011)
   ace_kmada      0000000 ..... ..... 000 ..... 0001011 @r
   ace_kmada_acr  ....... ..... ..... 001 ..... 0001011 @r
   ace_mrac       ....... ..... ..... 010 ..... 0001011 @r

   # Group B: custom-1 (0101011)
   ace_cmac_f32   0000000 ..... ..... 000 ..... 0101011 @r
   ace_cmacc_f32  0000000 ..... ..... 001 ..... 0101011 @r
   ace_cmagsq_f32 0000000 00000 ..... 010 ..... 0101011 @r2
   ace_bfly2_f32  .....00 ..... ..... 011 ..... 0101011 @r4
   ace_mvbfly_f32 0000001 00000 00000 011 ..... 0101011 @r1
   ```
3. **`target/riscv/insn_trans/trans_xace.c.inc`**（新建翻译层，并在 `target/riscv/translate.c` 的 `decode_opc()` 中挂接 `decode_xandes_ace(ctx, ctx->opcode)`）：
   - `trans_ace_kmada`：取 `get_gpr(ctx, a->rd)`、`rs1`、`rs2`，调用 `gen_helper_ace_kmada(dst, cpu_env, rd_v, rs1_v, rs2_v)`，写回 `gen_set_gpr(ctx, a->rd, dst)`。
   - `trans_ace_cmac_f32` / `trans_ace_bfly2_f32`：通过 `cpu_fpr[a->rd]` / `cpu_fpr[a->rs1]` / `cpu_fpr[a->rs2]` 直接传入 64-bit `TCGv_i64` 给 helper，写回 `cpu_fpr[a->rd]` 并调用 `mark_fs_dirty(ctx)`。
4. **`target/riscv/ace_helper.c`**（新建算术实现并在 `helper.h` 声明）：
   - 用纯 C 实现精确的 `sat32`、`s16` 打包乘加与 IEEE-754 `float` 复数运算（`memcpy` 拆解 `uint64_t` 为两个 `float`）。
   - 同时对多拍指令（例如硬件实现若需 2 拍流水的 `ace.cmac.f32` / `ace.bfly2.f32`）执行 `env->ace_extra_cycles += 1;`。
5. **`target/riscv/csr.c`**：挂一个自定义只读 CSR（如 `0x7C0`，`CSR_ACE_EXTRA_CYC`），guest 侧在 `cycle_bench.c` 中用 `effective_cycles = delta_mcycle + delta_ace_extra_cyc` 统计，**即可修正 QEMU `-icount shift=0` 默认“每指令 1 拍”的理想化误差**！

---

## 5. 预期收益推演（400 MHz AndesCore D25F + ACE，数据在 ILM/DLM）

| 模块 | RV32IMAFDC 实测（无扩展） | D25F + ACE（FIR 3 条 + FFT/MDF 4 条）推算 | 加速比 | 核心原因 |
| :--- | :---: | :---: | :---: | :--- |
| **AMR-WB 12.65k Enc** | 82.56 MCPS | **~40–46 MCPS** | **~1.9×** | `ace.kmada`/`acr` 消除饱和开销并 2 抽头并行，命中 `Syn_filt`/`Residu`/`Convolve`/`cor_h_vec`/`search_ixiy` |
| **AMR-WB 12.65k Dec** | 16.94 MCPS | **~10–12 MCPS** | **~1.5×** | 加速 `synthesis_amr_wb` / `Pred_lt4` |
| **SpeexDSP 3A（128 ms）** | 60.55 MCPS | **~24–30 MCPS** | **~2.2×** | `ace.cmac.f32` / `cmacc` / `cmagsq` / `bfly2` 直击 `mdf.c` 与 `kiss_fft` 全部内环（接近 Cortex-A7 NEON 的 27.4 MCPS！） |
| **FWP DSP（Tx+Rx+DRC）** | 2.02 MCPS | **2.02 MCPS** | 1.0× | 保持不变 |
| **标称全双工合计（128 ms）** | **162.07 MCPS**（40.5%） | **~76–90 MCPS（19%–22.5% @400MHz）** | **~1.95×** | **单颗 32 位 5 级流水线小核跑出接近 Cortex-A7 NEON（80.74 MCPS）的周期效率** |
| **200 帧压测峰值（23.85k）** | 186.92 MCPS（46.7%） | **~90–105 MCPS（22.5%–26.3% @400MHz）** | **~1.9×** | 400 MHz 主频下留出 > 70% 算力余量（甚至可在 200 MHz 低功耗档位稳跑 VoLTE 全双工） |

---

## 6. 建议的 3 步实验验证路线

1. **Step 1（QEMU 最小闭环）**：在 QEMU 源码中先加最核心的 2 条指令——`ace.kmada`（定点 FIR）与 `ace.cmac.f32`（浮点复数 MAC）+ `CSR 0x7C0` 额外周期计数，写 10 行冒烟程序验证 bit-exact 结果与反汇编编码。
2. **Step 2（接回本仓库 `amr_aec_estimate`）**：新建 `src/alg/rv32_ace.h`，用 `#ifdef RV32_ACE` 分别替换：
   - `vo-amrwbenc` 中已定位的 6 个热点函数（可对照 `amrwb_enc_cm4.c` 的 100 行模板）；
   - `mdf.c` 中 5 个复数频域函数 + `kiss_fft.c` Radix-2/4 蝶形。
3. **Step 3（回测认证与周期对账）**：运行 `make run DEVICE=riscv32_d25f RV32_ACE=1 BENCH_STRESS=1`，同时确认 **TS 26.174 0 mismatch（比特精确）**、**10 项 3GPP/FWP 声学用例指标零退化**，以及 `mcycle + ace_extra_cyc` 实测 MCPS 落点。
