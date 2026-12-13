# QEMU `10.2.0` `qemu-system-riscv32` AndesCore D25F ACE 原型补丁包

本目录已由 GLM 在**干净 QEMU `10.2.0`** 上完成实机编译与全量运行验证（`RV32_ACE=0/1` 均 `EXIT=0`；已合入 `arg_r -> ace_r`、`cpu_env -> tcg_env`、`decoder_table[]` 正则三项修复，亦兼容 `10.2.50` API）。

## 1. 一键应用到 QEMU `10.2.0` 源码树

```bash
python3 patches/qemu-andes-ace/apply_to_qemu_10_2.py <QEMU_10_2_SRC>
# 如需直接生成绑定当前 QEMU commit 的 git format-patch：
python3 patches/qemu-andes-ace/apply_to_qemu_10_2.py <QEMU_10_2_SRC> --commit
```

脚本会校验 `<QEMU_10_2_SRC>/VERSION` 为 `10.2.x`，拷贝 3 个新文件并幂等修改以下 **7 个已有文件**：

| 文件 | 修改内容 |
| :--- | :--- |
| `target/riscv/xandes_ace.decode` | 新增：5 条指令 decodetree 定义（使用 `&ace_r` / `@ace_r` 避免与 `insn32.decode` 的 `arg_r` 冲突） |
| `target/riscv/insn_trans/trans_xace.c.inc` | 新增：5 条指令 TCG 翻译函数（使用 `tcg_env` 与 `tcg_temp_new` 中转写回） |
| `target/riscv/ace_helper.c` | 新增：5 条指令算术 helper（含 `ace.kmada` 单抽头 `mid` 与双抽头 `sum` 双重溢出检测写 `CSR 0x7C1`） |
| `target/riscv/cpu.h` | 在 `CPUArchState` 末尾增加 `uint64_t ace_extra_cycles;` 与 `uint64_t ace_sat_events;` |
| `target/riscv/cpu.c` | 在 `riscv_cpu_reset_hold()` 中复位清零 `env->ace_extra_cycles = 0; env->ace_sat_events = 0;` |
| `target/riscv/machine.c` | 新增 `vmstate_ace` subsection（`.needed = ace_needed`）并注册到 `vmstate_riscv_cpu.subsections` |
| `target/riscv/helper.h` | 增加 5 条 `DEF_HELPER_*` 声明 |
| `target/riscv/meson.build` | 注册 `xandes_ace.decode`（`--static-decode=decode_xandes_ace`）与 `'ace_helper.c'` |
| `target/riscv/translate.c` | `#include "decode-xandes_ace.c.inc"`、`#include "insn_trans/trans_xace.c.inc"`，并在 `decoder_table[]` 的 `{ always_true_p, decode_insn32 },` 后加入 `{ always_true_p, decode_xandes_ace },` |
| `target/riscv/csr.c` | 注册 `[0x7c0] = { "ace_extra_cyc", any, read_ace_extra_cycles }` 与 `[0x7c1] = { "ace_sat_events", any, read_ace_sat_events }` |

## 2. 编译自定义 `qemu-system-riscv32`

```bash
cd <QEMU_10_2_SRC>
mkdir -p build-rv32 && cd build-rv32
../configure --target-list=riscv32-softmmu --disable-docs --disable-gtk --disable-sdl
ninja -j$(nproc)
```

## 3. 第二轮 A/B 实测命令（已修复 `load_s16x2` 直出 `lw` + `EXITCODE=0` + 3A `raw_mcycle` 拆账）

```bash
# A) 完整 v1-fix（直出 lw + ace.kmada/kaddw + 3A mdf ACE）：
make run DEVICE=riscv32_d25f RV32_ACE=1 AMR_RV32_ACE_KERNEL=1 AMR_RV32_ACE_INSN=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1 \
    QEMU_SYSTEM_RISCV32=<QEMU_10_2_SRC>/build-rv32/qemu-system-riscv32 \
    QEMU_FLAGS="-bios none -nographic -monitor none -nic none -semihosting-config enable=on -icount shift=0"

# B) A/B 对照：仅启 kernel 结构 + lw，关闭 ace.kmada/kaddw 指令（纯标量算术，隔离 kernel 开销）：
make run DEVICE=riscv32_d25f RV32_ACE=1 AMR_RV32_ACE_KERNEL=1 AMR_RV32_ACE_INSN=0 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1 \
    QEMU_SYSTEM_RISCV32=<QEMU_10_2_SRC>/build-rv32/qemu-system-riscv32 \
    QEMU_FLAGS="-bios none -nographic -monitor none -nic none -semihosting-config enable=on -icount shift=0"

# C) A/B 对照：AMR-WB 保持标量 C，仅 3A MDF 走 ACE：
make run DEVICE=riscv32_d25f RV32_ACE=1 AMR_RV32_ACE_KERNEL=0 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1 \
    QEMU_SYSTEM_RISCV32=<QEMU_10_2_SRC>/build-rv32/qemu-system-riscv32 \
    QEMU_FLAGS="-bios none -nographic -monitor none -nic none -semihosting-config enable=on -icount shift=0"
```
