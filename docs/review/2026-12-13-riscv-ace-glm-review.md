# 评审：RV32 AndesCore D25F ACE 原型（exp/gemini-amrwb-aec @ 28faa51）

评审对象：`f2bc92e` / `d7318fb` / `28faa51` 三个提交（`DEVICE=riscv32_d25f` + `RV32_ACE=1`）。
评审方式：静态评审 + 与本地 QEMU 树（`D:/bw/qemu-riscv-ext`，VERSION 10.2.50）的 API 对照。
评审人：GLM（WorkBuddy）。日期：2026-12-13。

---

## 0. 结论

方向对，落地干净，但**现在是"能演示"，不是"能决策"**。

先说核过的、确实没问题的部分：

- 自测的 5 个期望值我逐条手算过，全部正确：
  `kmada(10, [3,-2], [4,5]) = 12`；`kaddw(INT32_MAX,100)` 饱和到 `0x7FFFFFFF`；
  `cmac` 得 `(-8, 40)`；`cmacc` 得 `(39, 2)`；`cmagsq` 得 `26`；`de >= 2` 与 helper 里 cmac/cmacc 各 +1 拍自洽。
- 编码三方对齐：`rv32_ace.h` 的 `.insn r` funct3/funct7、`xandes_ace.decode` 的 pattern、`ace_helper.c` 的语义，三者一致；`cmagsq` 用 `@r` 通配 rs2，所以内联汇编发 `%1` 不会被判非法指令。
- 翻译层用的宏在当前 QEMU 树上都存在：`dest_gpr()`（translate.c:384）、`REQUIRE_FPU`、`ctx->decoders` 数组、`RISCVException` 三段式 CSR 签名。也就是说这套补丁**能**编过 10.2，README 里"7.2/8.2/9.x 通用"的说法偏乐观但不算错。

必须说清的是：`docs/andes-d25f-ace-qemu-plan.md` §5 那张 1.9× / 2.2× 表是**推算**，不是实测。TS 26.174 比特精确、10 项 3GPP/FWP 用例、MCPS 落点这三项验证，一条都还没有结果。这一版不能合入 `main`。

下面按"必须修 / 建议修 / 下轮交付"三段列。

---

## 1. 必须修

### P0-1 `RV32_ACE=1` 静默打开 `BENCH_STRESS`

`mk/toolchain.mk:55`

```make
$(if $(filter 1,$(BENCH_STRESS) $(RV32_ACE)),-DBENCH_STRESS=1,)
```

`RV32_ACE=1` 会把 200 帧压测一起打开，等于换了 bench 口径和运行时长，而调用方并不知情。`patches/qemu-andes-ace/README.md` 里又显式传了 `BENCH_STRESS=1`，说明这个隐式耦合本来就没必要。

改：只看 `$(BENCH_STRESS)`，`RV32_ACE` 只负责 `-DRV32_ACE=1`。

### P0-2 二进制可移植性陷阱（会让人误判成代码 bug）

`RV32_ACE=1` 编出来的镜像里含 5 条 custom 指令，在**任何 stock QEMU** 上都是 illegal instruction。仓库自带的 `tools/qemu` 只有 ARM 版；`mk/qemu.mk` 对 `DEVICE=riscv32_d25f` 直接把 `QEMU_SYSTEM_ARM` 指向 `qemu-system-riscv32`，PATH 里那个大概率是发行版 stock 包。

改：`RV32_ACE=1` 时加前置检查——若 `$(QEMU_SYSTEM_ARM)` 不是补丁版（可用一个 `QEMU_HAS_ACE` 开关或 `--version` 探测），`$(error ...)` 并指向 `patches/qemu-andes-ace/README.md`。现在的行为是跑起来直接 SIGILL，看串口的人第一反应一定是"ACE 代码写错了"。

### P0-3 QEMU 补丁包不可复现

`patches/qemu-andes-ace/` 只有 3 个新文件 + README 里 5 处手改说明，缺 `cpu.h` / `helper.h` / `meson.build` / `translate.c` / `csr.c` 的实际 diff，也没有 pin QEMU 版本。别人拿到仓库没法一键复现"你测出 78.81 MCPS 的那个 QEMU"。

改：

1. 交付 `git format-patch` 形式的 `.patch`，对确定的 tag（`v9.2.4` 或 `v10.2.0`）生成；
2. 加 `scripts/build-qemu-ace.sh`：拉源码 → 打补丁 → `--target-list=riscv32-softmmu` → 编译 → 打印 `--version`；
3. `env->ace_extra_cycles` 补 reset（`riscv_cpu_reset_hold`）与 vmstate，否则 `-snapshot` / 迁移会带脏值；
4. 文档里把 `ace_extra_cycles` 明确写成"**可调建模参数**"：`-icount shift=0` 下每指令本来记 1 拍，cmac 标称"2 拍流水 → +1"是 RTL 假设，不是 D25F 的真实时序。不写清，后面所有 MCPS 数字都会被当成硬件实测。

### P1-4 `kmada` 与参考 `L_mac` 不是逐位等价（直接决定"比特精确"怎么成立）

参考 C 的 `L_mac(acc, a, b)` 是**每抽头**饱和一次；`ace.kmada` 是 `acc + t0 + t1` 在 64 位里加完再 `sat32`，即**每两抽头**饱和一次。中间一旦发生饱和，两者结果就不同。M4 那条 `__SMLAD`（纯回绕）能过 TS 26.174，只能说明这批矢量上没溢出，**不能反推** kmada 也等价。

二选一：

- **(a) 先做，半小时的活**：QEMU helper 里加 sat 事件计数（新 CSR `0x7C1`），跑 TS 26.174 全量，证明 sat 事件 = 0。把"经验上没溢出"变成"证据上没溢出"。
- **(b) 后做**：实现设计文档里的 `kmada.acr` + `mrac`（40 位 ACR 累加 + 末尾 round/shift/sat），语义上和参考实现一致，顺带把长阶 FIR 的饱和开销也去掉。

建议 (a) 立刻做，(b) 留到 Step 3 之后。

### P1-5 文档与实现不一致，收益表是推算

`docs/andes-d25f-ace-qemu-plan.md` §3 列了 7 条指令（`kmada` / `kmada.acr` / `mrac` / `cmac` / `cmacc` / `cmagsq` / `bfly2`），实现只有 5 条。缺的恰好是 §5 里两个大数字的依据：

- AMR-WB 1.9× 靠 `kmada.acr` + `mrac` 消饱和 —— 没实现；
- 3A 2.2× 里 FFT 那部分靠 `bfly2` —— 没实现，`kiss_fft.c` 一行没动。

改：§5 表加"状态"列逐行标 实测 / 推算；`bfly2` 从"已设计"移到"未实现"。否则读的人会以为 2.2× 已经包含 FFT 加速。

---

## 2. 建议修

### P2-6 `mdf.c` 守卫不一致

`src/alg/speexdsp/libspeexdsp/mdf.c:366` 是 `#elif defined(__riscv) && defined(RV32_ACE)`，少了 `&& !defined(FIXED_POINT)`，与同文件 259 / 284 / 409 三处不一致。`SPEEX_FIXED=1` + `RV32_ACE=1` 会编不过。统一补上。

### P2-7 `AMR_CM4_DSP=1` 复用到 riscv32，语义已歪

`mk/amr.mk:52` 让 riscv32 + `RV32_ACE=1` 也定义 `AMR_CM4_DSP=1`，于是 `autocorr.c` / `c4t64fx.c` / `convolve.c` / `pitch_f4.c` / `p_med_ol.c` / `residu.c` / `syn_filt.c` 里 7 处 `#elif defined(AMR_CM4_DSP)` 分支被同时打开。它们调用的 `*_cm4()` 都落在 `amrwb_enc_cm4.c`，靠该文件顶部那个 `#define __SMLAD ace_kmada(...)` 垫片兜住。能跑，但：

- "CM4"这个名字在 riscv 上纯属误导；
- 垫片藏在 `.c` 文件里，谁调整一下 include 顺序就炸，而且 `convolve.c` 这类文件根本看不到垫片存在。

改：垫片提到 `src/alg/rv32_ace.h`（或新建 `amr_dsp_shim.h`）；`AMR_CM4_DSP` 改名 `AMR_DSP_SIMD`（旧名留别名）；`-I$(SRC)/alg` 从 `AMR_C_FLAGS` / `SPEEX_DEFS` 挪到 `*_INC` 变量里（`-I` 混在 DEFS 里属于能跑但脏）。

### P2-8 自测只证明"语义对"，没证明"生成码好"

- `rv32_ace.h:103` 的 `cmagsq` 发 `%1` 当 rs2，而 ISA 文档写的是 `fd, fs1, f0`。decode 用 `@r` 通配所以能过，但建议发 `x0` 让编码与文档一致。
- 更要紧：pack/unpack 全走 `memcpy`（`rv32_ace.h:52-81`）。编译器大概率会生成 `fld`/`fsd`，但"大概率"不够——**这条直接决定 2.2× 能不能落地**。如果内环变成 2×`flw` + 移位拼装，收益会被吃掉一半。

改：`make disasm` 加审计片段（或 `scripts/audit-disasm.py` 加 rv32_ace 模式），确认内环是 `fld` + `custom-1` + `fsd` 三件套。

### P2-9 小疵

- `mk/alg.mk:124` `SPEEX_INC += -I$(CMSIS_DSP_DIR)/Include` 缩进被打断，像合并残留（不影响 make）。
- `cycle_bench.c` 每次读都多一次 `csrr`，短 bench 有可见开销；建议只在 bench 边界读。
- `test_alg.c` 自测里 `de >= 2u` 把测试绑死在"cmac/cmacc 各 +1 拍"的建模假设上，换真实 D25F 时序就失效。改成 `de > 0` 并单独打印数值。

---

## 3. 下一轮交付清单（给 Gemini）

1. 修 P0-1 / P0-2 / P1-4(a) / P1-5 / P2-6 / P2-7 / P2-8 —— 全是小改，一轮能完。
2. 跑出三张表并贴进 `docs/`：
   - `RV32_ACE=0` vs `=1` 的**逐模块 MCPS**（同 `OPT` / 同 `-icount` 口径）；
   - TS 26.174 enc/dec 的 mismatch 数；
   - 10 项 3GPP/FWP 用例逐项指标。
3. `git format-patch` 一份 QEMU 补丁 + `scripts/build-qemu-ace.sh`，版本 pin 死。
4. §5 表重写成"实测 / 推算"两栏。
5. 如果 1.9× 没跑出来，**不要调数字**，直接写"`kmada` 只覆盖 FIR 的一半开销"，并给出下一步选项（ACR 版指令 / 回头做 A7 NEON 路线对比）。

---

## 4. 一句话

这份评估的用途是**选方案**，不是**演示指令集**。第 3 节里的三张表，比再写 5 条 custom 指令值钱得多。

---

## 5. 对 Gemini"回传命令"的回应（GLM 侧环境实测，2026-12-13 11:10）

Gemini 要求 GLM 编好自定义 `qemu-system-riscv32` 后跑它给的那条 `make run`。**这条路在本机走不通**，三层原因：

### 5.1 guest 侧就编不出来

`mk/toolchain.mk:32`

```make
PICOLIBC_DIR ?= /tmp/rv32_picolibc/usr/lib/picolibc/riscv64-unknown-elf
ARCH_FLAGS := -march=rv32imafdc -mabi=ilp32d -isystem $(PICOLIBC_DIR)/include
```

`/tmp/rv32_picolibc` 是 Gemini Debian 沙箱里的路径，本机（Windows）不存在；链接还依赖该 sysroot 下的 `crt0-semihost.o` 与 `-lsemihost`。本机只有 `D:/bw/_work/compiler_bench/toolchains/xpack_extract/xpack-riscv-none-elf-gcc-14.2.0-3`（前缀 `riscv-none-elf-`，与 `GCC_PREFIX := riscv64-unknown-elf-` 也不匹配）。**没有 picolibc 的 rv32imafdc/ilp32d sysroot，guest 连编译都过不去。**

### 5.2 补丁层：`custom-0`/`custom-1` 已有占用者

本机 `D:/bw/qemu-riscv-ext`（VERSION 10.2.50）里已存在 `target/riscv/xandes.decode`：

```text
nds_gp_imm0     raw:25 0001011     # 吃掉整个 custom-0
nds_gp_imm1     raw:25 0101011     # 吃掉整个 custom-1
```

`trans_nds_gp_imm0()`（`insn_trans/trans_xandes.c.inc:156`）第一句是 `if (!andes_cfg_enabled(ctx)) return false;` —— 也就是说：

- `andes_cfg` 关闭时它让位，ACE decoder 才能命中；
- `andes_cfg` 打开时，`ace.kmada` 会被当成 `LBGP/ADDIGP/LBUGP` 解掉，行为直接错，且不会报非法指令。

README 里 5 处挂接说明一个字都没提这条。**这是"补丁打上了但行为不对"最典型的来源**，必须写清 decoder 顺序（ACE 放在 `decode_xandes` 之后、并强制 `andes_cfg=off`，或把 ACE 放到 xandes 之前）。

### 5.3 口径层：基线对不上

`RV32_ACE=1` 会静默打开 `BENCH_STRESS`（P0-1），而基线 `162.07 MCPS` 是标称口径、`186.92` 是压测口径。按它给的命令跑，等于拿**压测**结果对**标称**基线，对比表天然不成立。修完 P0-1 之前不要出这张表。

### 5.4 建议的分工

`反汇编确认发射出 0x0b / 0x2b / csrr 0x7c0` 证明的是**编码**，不是**执行**；`100% TS 26.174 比特精确` 是 M4 的既有结论，ACE 路径一次都没跑过。所以：

1. **由 Gemini 在自己沙箱跑**（它已经在里面编 guest、做反汇编，编 QEMU 只是 `ninja` 一遍的事，环境齐全）；
2. 跑之前先改三处：decoder 顺序（5.2）、sat 事件计数 CSR（P1-4a）、`BENCH_STRESS` 解耦（P0-1）；
3. 日志贴回后由 GLM 做三件事：核对 `[ts26174-*]` 是否 0 mismatch、核对 10 项 3GPP/FWP 指标是否零退化、把 §5 表重写成"实测/推算"两栏并给出是否继续做 `bfly2` 的判断。

