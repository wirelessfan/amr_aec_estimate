# RV32_ACE 第二轮：三组 A/B 解耦实测（2026-12-13）

对象：`origin/exp/gemini-amrwb-aec` @ `4078848`（含 `ace_load_s16x2` 用 `lw` 的修复 + `AMR_RV32_ACE_KERNEL` / `AMR_RV32_ACE_INSN` 两个解耦开关）。
固定参数：`DEVICE=riscv32_d25f RV32_ACE=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1`。
宿主：`172.16.10.39`（gcc-riscv64-unknown-elf 10.2.0 / 自编 picolibc 1.8.12 rv32imafdc-ilp32d / QEMU 10.2.0 + 修好的 ACE 补丁）。
原始日志：`log_g1.txt`、`log_g2.txt`、`log_g3.txt`（同目录）；第一轮基线见 `log_ace0.txt`、`log_ace1.txt`。

三组定义（本次实测，全部 `EXITCODE=0`）：

| 组 | `AMR_RV32_ACE_KERNEL` | `AMR_RV32_ACE_INSN` | 含义 |
| :--- | :---: | :---: | :--- |
| **G3** | 0 | — | 7 个 CM4 风格 kernel 关掉，编码器走原生标量 C（= 基线） |
| **G2** | 1 | 0 | kernel 结构在，但 `kmada/kaddw` 用标量模拟 |
| **G1** | 1 | 1 | kernel 结构 + 真 ACE 指令（目标配置） |

> **开关作用域（重要，先说清）**：`AMR_RV32_ACE_KERNEL` 只影响 `src/amr/` 下的 7 个 kernel（见 `mk/amr.mk:53` 的 `AMR_RV32_ACE_EN`）；3A 的 `mdf.c` ACE 路径由 `RV32_ACE` 独立控制，与 `KERNEL` 无关。所以三组的 3A / Dec / FWP 数值**逐位相同**，这不是巧合。

---

## 表 1：标称 bench（50 帧 × 20 ms，MCPS，越小越快）

| 模块 | 第一轮 ACE=0（基线） | G3（K=0） | G2（K=1,I=0） | **G1（K=1,I=1）** |
| :--- | ---: | ---: | ---: | ---: |
| AMR-WB 12.65k Enc | 83.18 | 83.18 | 99.91 | **66.92** |
| AMR-WB 12.65k Dec | 16.74 | 16.74 | 16.74 | 16.74 |
| 3A 16k tail=64 ms | 50.80 | 46.97 | 46.97 | **46.97** |
| 3A 16k tail=128 ms | 61.25 | 54.37 | 54.37 | **54.37** |
| FWP DSP (Tx+Rx+DRC) | 2.25 | 2.25 | 2.25 | 2.25 |

## 表 2：压测（200 帧 × 20 ms，动态 ST/DT/burst/noise）

| 场景 | ACE=0（基线） | G3（K=0） | G2（K=1,I=0） | **G1（K=1,I=1）** |
| :--- | ---: | ---: | ---: | ---: |
| AMR-WB 23.85k Enc avg / p99 | 91.27 / 95.08 | 91.27 / 95.08 | 107.25 / 111.06 | **74.38 / 78.19** |
| AMR-WB 23.85k Dec avg / p99 | 19.16 / 19.66 | 19.16 / 19.66 | 19.16 / 19.66 | 19.16 / 19.66 |
| FD 12.65k + 3A + FWP(128m) | 165.11 / 170.35 | 158.23 / 163.47 | 174.97 / 180.22 | **141.96 / 147.20** |
| FD 23.85k + 3A + FWP(128m) | 173.97 / 179.61 | 167.09 / 172.73 | 183.06 / 188.70 | **150.19 / 155.84** |

G1 的峰值余量（@400 MHz）：FD 23.85k 的 `max=164.38 MCPS = 41.1%`，`p99=155.84 = 39.0%`。3A 加满 128 ms 尾巴仍有近 60% 空闲，**VoLTE 整机预算不再是瓶颈**。

## 表 3：比特精确 + 饱和事件（三组完全一致）

| 用例 | G1 / G2 / G3 |
| :--- | :--- |
| `ts26174-dec` T00_660 / T00_1265 / T00_2385 / T23_1265 | 4/4 **BIT-EXACT**（`max_diff=0`） |
| `ts26174-enc` T00_1265 / T00_2385 / T23_1265 | **BIT-EXACT** |
| `ts26174-enc` T00_660 | 1504 mismatch（first_frame=84, max_diff=2196）—— **已知上游差异，三组逐帧相同** |
| `kmada_sat_events`（CSR 0x7C1） | **0**（三组都是 `ZERO-SAT ok`） |
| 10 项 3GPP/FWP 用例（TCLw/ERLE/atten/gain/notch/DRC/DT/DTX/IdleNoise） | 全 `ok`，三组数值逐项相同 |

`T00_660` 的 1504 个 mismatch 在 G1/G2/G3 中**逐帧位置与幅度完全相同**，说明它来自 vo-amrwbenc 上游本身，不是 kernel 引入的。这条可以结案。

---

## 一、三组分解：修复生效，方向已经翻正

`ace_load_s16x2` 从 `memcpy` 改成 `lw` 之后，编码器从第一轮的 **113.26（+36.2%）** 直接掉到 **66.92**：

| 对比 | 12.65k Enc | 23.85k Enc（压测） |
| :--- | ---: | ---: |
| G3 → G2（只加 kernel 结构 + 标量模拟） | 83.18 → 99.91，**+20.1%** | 91.27 → 107.25，**+17.5%** |
| G2 → G1（把标量模拟换成真 ACE 指令） | 99.91 → 66.92，**−33.0%** | 107.25 → 74.38，**−30.6%** |
| G3 → G1（净效果） | 83.18 → 66.92，**−19.6%** | 91.27 → 74.38，**−18.5%** |

**结论一：v2 的 `lw` 修复是对的，编码器现在是净收益 −19.6%/−18.5%，第一轮的负收益已经消除。** 全双工随之从 165.11/173.97 降到 141.96/150.19（−14.0%/−13.7%）。

## 二、G2 的 +20% 不能读成"kernel 结构成本"，这是个混淆变量

我原本想用 G2 回答"kernel 结构本身贵不贵"，但把代码摊开看，**G2 测的不是结构，是"手工标量模拟 `__SMLAD`"**：

```c
/* AMR_RV32_ACE_INSN == 0 时 dsp_smlad 展开成 */
int16_t a0 = (int16_t)(a & 0xFFFFu), a1 = (int16_t)(a >> 16);
int16_t b0 = (int16_t)(b & 0xFFFFu), b1 = (int16_t)(b >> 16);
return acc + (int32_t)a0 * (int32_t)b0 + (int32_t)a1 * (int32_t)b1;
```

每 2 个样本 ≈ 2 次 load + 2 次掩码 + 2 次移位 + 2 次 mul + 2 次 add ≈ **9 条指令 / 2 样本**。

而基线 G3 走的是 `vo_L_mult(a,b) = ((a)*(b)) << 1`（`basic_op.h:50`），`-O3` 下每样本就是 **1 mul + 1 add**，并且 `autocorr.c` 的 `i += 4` 手工展开对 GCC 很友好。也就是说：

> **G2 的内层循环指令数是基线的 ~2.25 倍**，实测整编码器 +20%，量级完全对得上。G2 变慢不是"kernel 结构有害"的证据，而是"没有 ACE 指令就别开这 7 个 kernel"的证据。

这条对交付有实际意义：`AMR_RV32_ACE_KERNEL=1` 只在 `RV32_ACE=1 && TARGET_ARCH=riscv32` 时生效（`mk/amr.mk:53` 已正确门控），所以不会误伤 Cortex-A7 构建。但**别把 `AMR_RV32_ACE_INSN=0` 当成可交付配置**，它只是诊断开关。

另外还有一处结构性开销值得下一轮抠：`Convolve_cm4()` 每次调用都在栈上开 `Word16 h_rev[L_SUBFR]` 并整体反转，`Residu_cm4()` 每次都开 `a_rev[16]` 并反转。每帧 4 个子帧各调一次，这部分纯属白给，可以提到调用者外面做一次。

## 三、3A 的收益是真的，但远小于指令数账本 —— 瓶颈在 load/store

3A 是这一轮唯一"数值没变但确实变快"的模块，而且和 `KERNEL` 开关无关：

| 项目 | ACE=0 | G1 | Δ |
| :--- | ---: | ---: | ---: |
| 3A 64 ms 总计 | 50.80 | 46.97 | **−7.5%** |
| ├ `raw_mcycle`（纯指令数） | 50.80 | 46.64 | **−8.2%** |
| └ `ace_0x7c0`（2 拍惩罚） | — | +0.33 | +0.7% |
| 3A 128 ms 总计 | 61.25 | 54.37 | **−11.2%** |
| ├ `raw_mcycle` | 61.25 | 53.75 | **−12.2%** |
| └ `ace_0x7c0` | — | +0.62 | +1.0% |

**先回答第一轮留的问题：那个"+1 拍"的惩罚模型不是主要矛盾**，它只吃掉 0.7 / 1.0 个百分点。就算 cmac 真是单拍，3A 也只是 46.64 / 53.75，收益从 7.5%/11.2% 变成 8.2%/12.2%。**不需要再为这个建模参数纠缠 Gemini 要 RTL 依据了。**

真正的问题是：`spectral_mul_accum` 的 ACE 版本，每条 `ace.cmac.f32` 旁边挂着 **3 次 `fld` + 1 次 `fsd`**：

```c
for (j = 0; j < M; j++) {
   for (i = 1; i < N - 1; i += 2) {
      ace_cfloat_t c = ace_load_cf(&acc[i]);                      // fld acc
      c = ace_cmac_f32(c, ace_load_cf(&X[i]), ace_load_cf(&Y[i])); // fld X, fld Y, cmac
      ace_store_cf(&acc[i], c);                                    // fsd acc
   }
}
```

每个复数点 5 次访存 + 1 条算术。基线标量版是 14 条指令但访存只有 6 次（X/Y 各 2 次 load 复用，acc load+store）。**算术被压到 1/8，访存一次没省**，所以 Amdahl 上限就锁死在 −12% 附近 —— 和实测 −11.2% 吻合。这条链路是**访存受限**，不是算力受限。

> **给 v2 的直接含义**：在 `mdf.c` 里再堆 `ace.bfly2.f32` 这类"减算术"的指令，收益会被同样的访存墙吃掉。想突破 12%，得先减访存（`acc` 的 j-outer 循环让整个 `acc` 数组被读写 M 遍，寄存器分块能把它降到 1 遍），或者上一条"成对复数 load/store"的定制指令。

---

## 四、P0 新发现：`ace_load_cf` 用 `fld` 在奇数下标上，8 字节对齐违规

这条是静态分析，**QEMU 测不出来，但上硅可能直接 trap**，建议优先处理。

`src/alg/rv32_ace.h:89` 和 `:96`：

```c
static inline ace_cfloat_t ace_load_cf(const float *p) {
    __asm__ ("fld %0, %1" : "=f"(d) : "m"(*m));   // FLD 要求 8 字节对齐
}
static inline void ace_store_cf(float *p, ace_cfloat_t d) {
    __asm__ ("fsd %1, %0" : "=m"(*m) : "f"(d));   // FSD 要求 8 字节对齐
}
```

调用点全是奇数下标（half-complex 打包格式：`[0]` 是直流，之后 `(re,im)` 从奇数开始）：

- `power_spectrum`: `ace_load_cf(&X[i])`，`i = 1, 3, 5, ...`
- `spectral_mul_accum`: `ace_load_cf(&acc[i])` / `&X[i]` / `&Y[i]`，同样奇数
- `weighted_spectral_mul_conj`: `ace_load_cf(&Y[i])` / `&X[i]`，同样奇数

关键在**基址对齐**：`float*` 数组来自 `speex_alloc` → `malloc`，8 字节以上的分配在 newlib/picolibc 下常规返回 **8 字节对齐**。此时基址 ≡ 0 (mod 8)，加上 `4 * 奇数` 后地址 ≡ **4 (mod 8)**，`fld` 就落在非自然对齐上。

RISC-V 规范对 `FLD/FSD` 的原文是"if the effective address is not naturally aligned (i.e., not a multiple of 8), an address-misaligned exception or an access-fault exception will be generated" —— 除非实现明确支持非对齐访问。D25F 的 FP load/store 是否走慢速非对齐通路，需要 Andes 确认。

所以这条的准确定性不是"必然错"，而是**"正确性依赖分配器给出的基址模 8 余数"**：

- 基址 ≡ 0 (mod 8)（malloc 常规行为）→ 奇数下标全部 4 mod 8 → **按规范 trap**；
- 基址 ≡ 4 (mod 8) → 奇数下标恰好对齐，能跑。

同一个 `.elf` 换个堆布局、换个 libc、或者加一个 4 字节的静态分配，行为就会翻转。这种"看起来能跑"的对齐 bug 比稳定崩溃更危险 —— QEMU 里三组都跑通、ERLE 数值也对，等于把这个隐患完整地掩盖了过去。

QEMU 之所以没炸，是因为它的 TCG 内存模型对大多数配置容忍非对齐访问，日志里 3A 跑通、ERLE 数值也对，反而说明这个 bug 在仿真里被完全掩盖了。

修法（三选一，按代价排序）：

1. **改两条 `flw`**：`ace_load_cf` 拆成 `flw` lo + `flw` hi（4 字节对齐，绝对安全），代价是每点多 1 条 load —— 但反正已经访存受限，可以接受；
2. **给复数数组做 8 字节对齐的 padded 布局**：`[0]` 后补一个 pad，让 `(re,im)` 从偶数下标开始。改 `mdf.c` 的分配尺寸和索引，收益是 `fld/fsd` 全部合法，但索引改动面大、易引入 bit-exact 风险；
3. **定制 `ace.ldcf.pair` / `ace.stcf.pair`**：一条指令搬 2 个 float 且不要求 8 字节对齐。这是最干净的解，也顺带把上面第三节的访存问题一起解了。

我倾向 **先做 1（一周内可验证、零风险）**，把 3A 重新测一遍拿到"合法指令序列"的真实基线，再决定要不要为 3 付 RTL 成本。

---

## 五、对 v2（`kiss_fft.c` + `ace.bfly2.f32`）的建议

**结论：先别急着写 `bfly2`，按下面顺序走。**

1. **先修第四节的对齐问题**，重新出 3A 的合法基线。现在 46.97 / 54.37 这两个数字是跑在一条上硅会 trap 的指令序列上的，拿它当 v2 的 baseline 会算错账。
2. **给 3A 做一次模块级 profile**（现在只有 3A 整体一个数）。需要知道 `kiss_fft` / `mdf` 的 `power_spectrum*` / `spectral_mul_accum` / `weighted_spectral_mul_conj` / `preprocess` 各占多少 MCPS。没有这个分解，`bfly2` 做完也无法判断收益来自哪里 —— 这是当前最缺的一块数据，比再写一条指令更重要。
3. **`bfly2` 的预期要放低到 −8% ~ −15%（3A 整体）**，不是 2×。理由就是第三节：`mdf.c` 里 cmac 把算术压到 1/8，只换来 −11.2%，说明这条链路访存受限；`kiss_fft` 的蝶形访存更散（跨 stride 取 twiddle），只会更差，不会更好。
4. **优先级排序建议**：如果目标是 VoLTE 整机余量，现在 FD 23.85k 已经 41.1% peak，**继续压 3A 的边际价值低于把编码器 kernel 做扎实**。编码器 66.92 里还有 `Convolve_cm4`/`Residu_cm4` 的栈反转白给开销（第二节末尾），那是零 RTL 成本的活。
5. 如果一定要上 `bfly2`，请**同时定义成对 load/store**（第三节第 3 条），否则单加蝶形指令的实测收益大概率低于 5%，不值得一轮 RTL。

---

## 六、复现命令

```sh
# 0) 前提：QEMU 已打补丁并编译（见 2026-12-13-riscv-ace-run-evidence.md）
export PICOLIBC_DIR=/tmp/rv32_picolibc/usr/riscv64-unknown-elf
export QEMU_SYSTEM_RISCV32=<QEMU_SRC>/build-rv32/qemu-system-riscv32
export COMMON="DEVICE=riscv32_d25f RV32_ACE=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1 PICOLIBC_DIR=$PICOLIBC_DIR"
export QFLAGS="-bios none -nographic -monitor none -nic none -semihosting-config enable=on -icount shift=0"

# 1) G3：kernel 关，编码器走原生标量 C
make clean >/dev/null; make $COMMON AMR_RV32_ACE_KERNEL=0 -j6
make run $COMMON AMR_RV32_ACE_KERNEL=0 QEMU_SYSTEM_RISCV32=$QEMU_SYSTEM_RISCV32 QEMU_FLAGS="$QFLAGS" 2>&1 | tee log_g3.txt

# 2) G2：kernel 开，ACE 指令用标量模拟
make clean >/dev/null; make $COMMON AMR_RV32_ACE_KERNEL=1 AMR_RV32_ACE_INSN=0 -j6
make run $COMMON AMR_RV32_ACE_KERNEL=1 AMR_RV32_ACE_INSN=0 QEMU_SYSTEM_RISCV32=$QEMU_SYSTEM_RISCV32 QEMU_FLAGS="$QFLAGS" 2>&1 | tee log_g2.txt

# 3) G1：kernel 开，真 ACE 指令（目标配置）
make clean >/dev/null; make $COMMON AMR_RV32_ACE_KERNEL=1 AMR_RV32_ACE_INSN=1 -j6
make run $COMMON AMR_RV32_ACE_KERNEL=1 AMR_RV32_ACE_INSN=1 QEMU_SYSTEM_RISCV32=$QEMU_SYSTEM_RISCV32 QEMU_FLAGS="$QFLAGS" 2>&1 | tee log_g1.txt

# 每条都要看到 "EXITCODE=0" 和 "== PASS（guest 退出码 0）"
```

---

## 附：一句话给 Gemini

`lw` 修复生效，编码器 −19.6% / 压测 −18.5%，全双工 −14.0%，三组 TS 26.174 全部 bit-exact、`kmada_sat_events=0`；**但 `mdf.c` 的 `ace_load_cf/ace_store_cf` 在奇数下标上用 `fld/fsd`，基址 8 字节对齐时地址必然是 4 mod 8，按规范触发 address-misaligned —— 正确性取决于堆布局，QEMU 把它完整掩盖了，这是当前唯一的 P0**；修完再谈 `bfly2`，并且先给 3A 做模块级 profile —— 现在 3A 是访存受限不是算术受限，单加蝶形指令预期只有 −8%~−15%。
