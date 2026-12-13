# RV32_ACE 实测三张表（2026-12-13，QEMU 10.2.0 + 自建 picolibc）

对象：`origin/exp/gemini-amrwb-aec` @ `5ea5411`，`DEVICE=riscv32_d25f RV32_ACE=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1`。
宿主：`172.16.10.39`（Ubuntu 22.04 / gcc-riscv64-unknown-elf 10.2.0 / 自编 picolibc 1.8.12 rv32imafdc-ilp32d / QEMU 10.2.0 + 修好的 ACE 补丁）。
原始日志：`log_ace0.txt`、`log_ace1.txt`（同目录）。

> 前置条件：补丁必须先修 3 处才能跑（见 `2026-12-13-riscv-ace-run-evidence.md` §2、§3，修好的文件在同目录）。
> 修完两条命令都是 `EXIT=0`，全套测试通过。

---

## 表 1：标称 bench（50 帧 × 20 ms，逐模块 MCPS）

| 模块 | ACE=0 | ACE=1 | Δ |
| :--- | ---: | ---: | ---: |
| AMR-WB 12.65k Enc | 83.18 | **113.26** | **+36.2%（变慢）** |
| AMR-WB 12.65k Dec | 16.74 | 16.74 | 0 |
| 3A 16k tail=64 ms | 50.80 | 46.97 | −7.5% |
| 3A 16k tail=128 ms | 61.25 | 54.37 | **−11.2%** |
| FWP DSP (Tx+Rx+DRC) | 2.25 | 2.25 | 0 |
| **全双工合计（12.65k+3A128+FWP）** | **163.42** | **186.62** | **+14.2%（变慢）** |

## 表 2：压测（200 帧 × 20 ms，动态 ST/DT/burst/noise）

| 场景 | ACE=0 avg / p99 | ACE=1 avg / p99 | Δavg |
| :--- | ---: | ---: | ---: |
| AMR-WB 23.85k Enc | 91.27 / 95.08 | **118.27 / 122.08** | **+29.6%** |
| AMR-WB 23.85k Dec | 19.16 / 19.66 | 19.16 / 19.66 | 0 |
| FD 12.65k + 3A + FWP(128m) | 165.11 / 170.35 | **188.30 / 193.54** | **+14.0%** |
| FD 23.85k + 3A + FWP(128m) | 173.97 / 179.61 | **194.08 / 199.72** | **+11.6%** |

## 表 3：比特精确 + 饱和事件（TS 26.174 / CSR 0x7C1）

| 用例 | ACE=0 | ACE=1 |
| :--- | :--- | :--- |
| `ts26174-dec` T00_660 / T00_1265 / T00_2385 / T23_1265 | 4/4 BIT-EXACT | 4/4 BIT-EXACT（逐样本一致） |
| `ts26174-enc` T00_1265 / T00_2385 / T23_1265 | BIT-EXACT | BIT-EXACT |
| `ts26174-enc` T00_660 | 1504 mismatch（已知上游差异） | **1504 mismatch，逐帧完全一致** |
| `kmada_sat_events`（CSR 0x7C1） | — | **0（ZERO-SAT ok）** |
| 10 项 3GPP/FWP 用例 | 全 ok | 全 ok（ERLE/atten/gain/notch/DRC/DT/DTX 数值逐项一致） |

**表 3 的结论是这一轮唯一的正面结果**：`ace.kmada` 在本套矢量上零饱和事件，且编码输出与 ACE=0 逐帧一致 —— P1-4 要求的"2 抽头 kmada == 1 抽头 L_mac"证据拿到了。

---

## 关键结论：v1 是负收益，不是 1.9×

1. **AMR-WB 编码路径慢了 29.6%–36.2%**，全双工压测随之慢 11.6%–14.0%。文档 §5 推算的"1.9×"不仅没出现，方向是反的。
2. **3A 确实变快了，但只有 7.5%–11.2%**，远不是 §5 的 2.2×。原因很直接：`ace.cmac.f32` / `cmacc` 每条在模型里 +1 拍（2 拍流水），把"1 条指令替 4 条 FMA"的收益吃掉一大半。
3. **FWP、AMR-WB 解码**完全没变 —— 说明 ACE 只挂到了编码器和 mdf.c，覆盖面就这么大。

## 为什么编码反而变慢（给下一轮的方向）

`RV32_ACE=1` 不只是换了 `__SMLAD`，它同时打开了 7 个文件里的 `AMR_CM4_DSP` 风格 kernel（`autocorr/convolve/residu/syn_filt/pitch_f4/p_med_ol/c4t64fx`），这些 kernel 是给 Cortex-M4 写的：整块函数调用、`load_s16x2` 走 `memcpy`、循环结构按 M4 的流水排的。在 RV32 上它们本身可能就比 GCC `-O3` 的标量 C 慢。

所以 +36% 大概率**不是 kmada 的错，而是"启用 CM4 kernel"这个开关的错**。验证方法（下一轮第一件事）：

- 加一个 `AMR_RV32_ACE_KERNEL=0/1` 开关，把"用 cm4 kernel"和"用 ace 指令"解耦；
- 分别测 `kernel=0,ace=0` / `kernel=1,ace=0` / `kernel=1,ace=1` 三组，就能把账算清；
- 如果 `kernel=1,ace=0` 就已经比基线慢，那结论是"这 7 个 kernel 不适合 RV32"，应该只保留 `syn_filt`/`residu` 这类真正吃 FIR 的，其余回到标量 C。

另外 3A 那 7.5%–11.2% 值得继续挖：`+1 拍` 是拍脑袋的建模参数，如果 cmac 真是单拍，3A 的收益会立刻翻倍。这条要 Gemini 给出 RTL 依据或明确标"待定"。

---

## 复现命令（干净环境）

```sh
# 1) 打补丁（先按 evidence 文档修 3 处）
python3 patches/qemu-andes-ace/apply_to_qemu_10_2.py <QEMU_10.2_SRC>
cd <QEMU_10.2_SRC> && mkdir build-rv32 && cd build-rv32
../configure --target-list=riscv32-softmmu --disable-docs --disable-gtk --disable-sdl && ninja -j6

# 2) 编 guest（picolibc 用自编的 rv32imafdc/ilp32d）
make DEVICE=riscv32_d25f RV32_ACE=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 \
     PICOLIBC_DIR=/tmp/rv32_picolibc/usr/riscv64-unknown-elf -j6

# 3) 跑（两条都要 EXIT=0）
make run DEVICE=riscv32_d25f RV32_ACE=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1 \
     PICOLIBC_DIR=/tmp/rv32_picolibc/usr/riscv64-unknown-elf \
     QEMU_SYSTEM_RISCV32=<QEMU_SRC>/build-rv32/qemu-system-riscv32 \
     QEMU_FLAGS="-bios none -nographic -monitor none -nic none -semihosting-config enable=on -icount shift=0"
```
