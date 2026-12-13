# QEMU `qemu-system-riscv32` AndesCore D25F ACE 原型补丁包

本目录提供一套**版本无关（适配 QEMU 7.2 / 8.2 / 9.x）**的即插即用文件，用于在 `qemu-system-riscv32` 中启用 `amr_aec_estimate` 仓库 `RV32_ACE=1` 所使用的 5 条 Andes D25F ACE 原型指令 + 多周期修正 CSR (`0x7C0`)。

## 1. 拷贝 3 个新文件到 QEMU 源码树

```bash
cp patches/qemu-andes-ace/xandes_ace.decode  <QEMU_SRC>/target/riscv/
cp patches/qemu-andes-ace/trans_xace.c.inc   <QEMU_SRC>/target/riscv/insn_trans/
cp patches/qemu-andes-ace/ace_helper.c       <QEMU_SRC>/target/riscv/
```

## 2. 在 QEMU `target/riscv/` 中补齐 5 处挂接代码

### (1) `target/riscv/cpu.h`
在 `struct CPUArchState`（即 `CPURISCVState`）末尾增加：
```c
    uint64_t ace_extra_cycles;
```

### (2) `target/riscv/helper.h`
在文件末尾增加：
```c
DEF_HELPER_4(ace_kmada,      tl,  env, tl, tl, tl)
DEF_HELPER_3(ace_kaddw,      tl,  env, tl, tl)
DEF_HELPER_4(ace_cmac_f32,   i64, env, i64, i64, i64)
DEF_HELPER_4(ace_cmacc_f32,  i64, env, i64, i64, i64)
DEF_HELPER_3(ace_cmagsq_f32, i64, env, i64, i64)
```

### (3) `target/riscv/meson.build`
在 `gen = [...]` 的 decodetree 列表中加入一行：
```meson
  decodetree.process('xandes_ace.decode', extra_args: '--static-decode=decode_xandes_ace'),
```
并在 `riscv_ss.add(files(...))` 中加入：
```meson
  'ace_helper.c',
```

### (4) `target/riscv/translate.c`
1. 在其他 `#include "decode-insn32.c.inc"` 附近加入：
```c
#include "decode-xandes_ace.c.inc"
```
2. 在其他 `#include "insn_trans/trans_*.c.inc"` 末尾加入：
```c
#include "insn_trans/trans_xace.c.inc"
```
3. 在 `decode_opc()` 中（32-bit 指令分支 `decode_insn32` 附近）加入 `decode_xandes_ace`：
```c
    static bool (*const decoders[])(DisasContext *, uint32_t) = {
        decode_insn32,
        decode_xandes_ace,
        ...
    };
```
*(不同 QEMU 版本若为 `if (!decode_insn32(ctx, ctx->opcode) && !decode_xandes_ace(ctx, ctx->opcode))` 直接串联即可)*

### (5) `target/riscv/csr.c`
注册自定义只读 M-mode CSR `0x7C0`（读取多周期 ACE 惩罚计数）：
```c
static RISCVException read_ace_extra_cycles(CPURISCVState *env, int csrno,
                                            target_ulong *val)
{
    *val = (target_ulong)env->ace_extra_cycles;
    return RISCV_EXCP_NONE;
}
```
在 `csr_ops[CSR_TABLE_SIZE]` 表中添加：
```c
    [0x7c0] = { "ace_extra_cyc", any, read_ace_extra_cycles },
```

## 3. 编译自定义 `qemu-system-riscv32`

```bash
cd <QEMU_SRC>
mkdir -p build-rv32 && cd build-rv32
../configure --target-list=riscv32-softmmu --disable-docs --disable-gtk --disable-sdl
ninja -j$(nproc)
```

## 4. 在本仓库运行 `RV32_ACE=1` 全量验证与压测

```bash
cd amr_aec_estimate
make run DEVICE=riscv32_d25f RV32_ACE=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1 \
    QEMU_SYSTEM_ARM=<QEMU_SRC>/build-rv32/qemu-system-riscv32 \
    QEMU_FLAGS="-bios none -nographic -monitor none -nic none -semihosting-config enable=on -icount shift=0"
```

### 预期验证点
1. `[rv32_ace] kmada/kaddw/cmac/cmacc/cmagsq self-test (extra_cyc>=2) -> ok`
2. 全部 `ts26174-enc` / `ts26174-dec` 保持 **BIT-EXACT (mismatches=0)**
3. 全部 10 项 3GPP / FWP 声学用例数值零退化
4. `[bench]` 与 `[stress]` 输出 `source=CSR->mcycle+ACE(0x7C0)`，可与 `RV32_ACE=0`（`162.07 / 186.92 MCPS`）直接逐模块对比！
