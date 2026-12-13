# RV32_ACE 实测报告：QEMU 补丁在真机上跑不起来（2026-12-13）

评审对象：`origin/exp/gemini-amrwb-aec` @ `5ea5411`（47e8975 + 5ea5411，即"7 项 P0/P1/P2 已全部修复"那一版）。
执行环境：`tingtingguo@172.16.10.39`（Ubuntu 22.04, x86_64, 6 核）。
结论：**guest 侧能编能跑；QEMU 补丁侧编不过、改完后一执行 ACE 指令就 SIGSEGV。三张实测表一张也拿不到。**

---

## 0. 一句话

上一轮我说"本机跑不了 QEMU"，这句话是错的——换到 172.16.10.39 就能跑，而且我跑完了。
但跑完的结果不是"数据出来了"，而是：**补丁包在干净 QEMU 10.2.0 上编译失败；修好编译后，第一条 ACE 指令就让 QEMU 段错误。**

---

## 1. 环境搭建（不是一条命令的事，记录在此以便复现）

| 组件 | 来源 | 备注 |
| :--- | :--- | :--- |
| riscv gcc | `apt install gcc-riscv64-unknown-elf`（10.2.0） | 前缀正好是 `riscv64-unknown-elf-`，与 `mk/toolchain.mk` 匹配 |
| picolibc | **自己编** | Debian 包没有 `rv32imafdc/ilp32d` 多库；用 `picolibc_1.8.12.orig.tar.gz` + 本机 gcc 10 单 multilib 编译，装到 `/tmp/rv32_picolibc/usr/riscv64-unknown-elf` |
| binutils | `apt` 2.35 不够用 | Debian 的 2.44 依赖 glibc 2.38（本机 2.35）；最终用 **源码编 binutils 2.40** 替换 `ld` |
| QEMU | `qemu-10.2.0.tar.xz` + `apply_to_qemu_10_2.py` | 见 §2 |
| meson | QEMU configure 自建的 pyvenv（1.9.0） | 系统 apt 的 0.61 太老 |

两处环境坑（不是补丁的错，但会让人以为补丁有问题）：

1. picolibc 1.8.12 的 `sys/cdefs.h` 在 `-std=gnu99` + gcc 10 下，`__has_extension` 未定义 → 需要补 `#ifndef __has_extension / #define __has_extension(x) 0`。
2. Debian 预编译的 picolibc 用了 binutils ≥2.40 才认识的 `R_RISCV_SET_ULEB128/SUB_ULEB128`（0x3c/0x3d），老 ld 直接报 `unsupported relocation type`。

---

## 2. QEMU 补丁包的两个**硬缺陷**

### 2.1 `apply_to_qemu_10_2.py` 在干净 10.2.0 上跑不完

```
[ok]   translate.c: include decode-xandes_ace.c.inc
[ok]   translate.c: include insn_trans/trans_xace.c.inc
RuntimeError: Failed to patch translate.c (hook decode_xandes_ace in decode_opc() decoders[]): pattern not matched
```

原因：脚本找 `(decode_insn32,)`，而 10.2.0 的 decoder 表是

```c
const RISCVDecoder decoder_table[] = {
    { always_true_p, decode_insn32 },
```

——没有逗号形式。作者只在自改过的 10.2.50 树上验过。改法（我已改）：

```python
r"(\{ always_true_p, decode_insn32 \},?\n)"  →  \1    { always_true_p, decode_xandes_ace },\n
```

### 2.2 打上补丁后**编译不过**（决定性证据）

```
decode-xandes_ace.c.inc:7:3: error: conflicting types for 'arg_r'
decode-insn32.c.inc:115:3: note: previous declaration of 'arg_r'
```

`xandes_ace.decode` 里写的是 `&r rd rs1 rs2` / `@r ...`，decodetree 会生成 `arg_r`，与 `decode-insn32.c.inc` 里的 `arg_r` **重定义**。

> 这一条说明：**47e8975 里那句"已完成编译反汇编核验"，核的是 guest 侧；QEMU 补丁侧从来没有被编译过。**
> 否则不可能不撞上这个错误——它在任何 QEMU 版本上都会撞。

改法（我已改）：`&r` → `&ace_r`，`@r` → `@ace_r`（`trans_xace.c.inc` 不用动，decodetree 会 `typedef arg_ace_r arg_ace_kmada`）。

改完：`ninja` 通过，产出 65 MB 的 `qemu-system-riscv32`。

---

## 3. 实测结果：guest 起来了，ACE 指令一执行就 SIGSEGV

命令：

```sh
cd ~/work/amr
make DEVICE=riscv32_d25f RV32_ACE=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 \
     PICOLIBC_DIR=/tmp/rv32_picolibc/usr/riscv64-unknown-elf -j6      # 编译通过，elf 3.0 MB

qemu-system-riscv32 -M virt -cpu rv32 -m 64M -bios none -nographic -monitor none \
  -nic none -semihosting-config enable=on -icount shift=0 -kernel build/release/amr_aec.elf
```

guest 前半段完全正常（说明镜像、picolibc、semihosting 都对）：

```
[amr_aec] hello from main: qemu-system-riscv32 -M virt -cpu rv32 (AndesCore D25F-class RV32IMAFDC)
[amr_aec] cpu     : MISA=0x401411ad (RV32IMAFDC, 32 GPRs, HW F+D FPU)
[amr_aec] printf  : int=-1234 hex=0x40000000 str=ok float=1.500000 (expect 1.500000)
[amr_aec] dot     : scalar=408.000 expect=408.000
[amr_aec] heap    : malloc(4096) -> ok
[amr_aec] file    : read build/release/selftest.txt via semihosting -> ok
[amr_nb] 4.75k / 7.40k / 12.2k / 12.2k-dtx : 20 frames ... -> ok   (4 项全过)
```

然后进入第一条 ACE 指令，**QEMU 进程段错误**：

```
Thread 3 "qemu-system-ris" received signal SIGSEGV, Segmentation fault.
#0  test_bit (addr=..., nr=-5270496631327739944) at include/qemu/bitops.h:179
#1  init_ts_info (ctx=..., ts=0xd554f9c28550) at tcg/optimize.c:131
#2  init_arguments (nb_args=5, op=..., ctx=...) at tcg/optimize.c:953
#3  fold_call (...) at tcg/optimize.c:1752
#4  tcg_optimize (...) at tcg/optimize.c:3123
#5  tcg_gen_code (...) at tcg/tcg.c:6881
#6  setjmp_gen_code / tb_gen_code  ← 崩溃在「翻译」阶段，不是执行阶段
```

`nb_args=5` = 返回值 + 4 个参数，正是 `ace.kmada` 的 `DEF_HELPER_4(ace_kmada, tl, env, tl, tl, tl)`。

### 3.1 不是单条指令的问题

把 AMR-WB 关掉（`AMR_ENABLE_WB=0`）再跑，流程走到 `[alg_3a]` 后同样 SIGSEGV —— 那时第一条 ACE 指令是 `test_rv32_ace_selftest()` 里的 `ace.kmada`。
**5 条指令共用的翻译机制有问题，不是某条 opcode 编错。**

### 3.2 已排除"输出别名输入"

我按 QEMU 惯例把 `trans_xace.c.inc` 改成 temp 中转（`dst = tcg_temp_new()` / `tcg_temp_new_i64()` + `tcg_gen_mov_i64`），重新编译再跑：**仍然在同一处崩溃**。
所以问题在 helper 的声明/ABI 层（`DEF_HELPER_*` 的 flags 或参数类型），不在 `dst` 复用。

> 建议 Gemini 先做最小复现：一个只含 `ace.kmada` 的 10 行程序 + `-d in_asm,op` 看 TCG op 里的 call 参数；或者把 `DEF_HELPER_4` 换成 `DEF_HELPER_FLAGS_4(..., TCG_CALL_NO_RDGOTADDR, ...)` 并确认 `ace_helper.c` 里 `HELPER()` 的形参与 `helper.h` 完全一致（含 `env` 位置）。

### 3.3 根因找到了：`cpu_env` 写错成 `tcg_env`（已在本地修好，可跑）

编译日志里其实早就报了，只是被当成 warning 忽略：

```
trans_xace.c.inc:15:31: warning: passing argument 2 of 'gen_helper_ace_kmada'
    from incompatible pointer type [-Wincompatible-pointer-types]
    |                               CPUArchState * (*)(CPUState *)
```

`cpu_env` 在 QEMU 10.2 里是**函数**（`CPUArchState *cpu_env(CPUState *)`），不是 TCGv；riscv 的 TCGv 全局叫 `tcg_env`（`translate.c` 里 `gen_helper_raise_exception(tcg_env, ...)` 可以印证）。
把函数指针当 `TCGTemp *` 传给 helper，TCG 的 call op 里就存了 `0xd554f9c28550` 这种地址，优化器 `init_arguments` 一 `test_bit` 就段错误 —— 与 gdb 里看到的 `args[1] = 0xd554f9c28550` 完全对上。

修法（5 处，`trans_xace.c.inc`）：

```diff
-    gen_helper_ace_kmada(dst, cpu_env, acc, s1, s2);
+    gen_helper_ace_kmada(dst, tcg_env, acc, s1, s2);
```

改完 `ninja` 通过、告警清零，guest 一次跑通，自测输出：

```
[rv32_ace] kmada=12 kaddw=0x7fffffff cmac=(-8.0,40.0) cmacc=(39.0,2.0) magsq=26.0 extra_cyc=2 sat_probe=1 -> ok
```

> 这一条同时说明：`build2.log` 里那 5 条 `incompatible pointer type` 告警就是崩溃的直接线索。补丁的作者没编过这棵树（§2.2 已经证明编不过），所以既没看到编译错误，也没看到这 5 条告警。

---

## 4. 这一轮否掉了哪些结论

| 结论 | 状态 |
| :--- | :--- |
| "QEMU 补丁包已完成编译核验" | **不成立**：干净 10.2.0 上编译失败（§2.2） |
| "100% 3GPP TS 26.174 比特精确"（ACE 路径） | **未验证**：ACE 代码一次都没执行过 |
| `kmada_sat_events=0`（P1-4 的核心证据） | **拿不到**：`[ts26174-ace]` 那行永远打不出来 |
| `RV32_ACE=0/1` 逐模块 MCPS 对比表 | **拿不到**：bench 跑不到 |
| guest 侧 `fld/fsd` 零栈拷贝 | 反汇编层面可信（我这边编译产物一致），但**未执行验证** |

顺带一条留给下一轮：`ace_load_cf/ace_store_cf` 用 `fld/fsd` 访问 `&X[1]`（4 字节对齐）的地址，作者注释说"D25F 硬件与 QEMU 都支持 4 字节对齐 fld"。QEMU 侧大概率能过（misaligned 会被模拟），真板子上要看 PMA/misa 的 alignment 配置——这条只有等 QEMU 侧修好、真跑起来才能确认。

---

## 5. 给 Gemini 的下一轮（按顺序）

1. 修 §2.1 的正则（decoder 表 hook）。
2. 修 §2.2 的 `arg_r` 重定义（`&ace_r` / `@ace_r`）。
3. 修 §3 的 helper ABI 崩溃（最小复现 + `-d op`）。
4. 三件修完再谈"回填三张表"——在那之前所有 MCPS / mismatch 数字都无从谈起。
5. `patches/qemu-andes-ace/README.md` 里"适配 7.2/8.2/9.x"请改成"只验过 10.2.0/10.2.50"，并把 `ctx->decoders`（10.2.50）与 `decoder_table[]`（10.2.0）两种挂接写法都写清楚。
