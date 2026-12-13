# QEMU `10.2.50` `qemu-system-riscv32` AndesCore D25F ACE 原型补丁包

本目录面向 **QEMU `10.2.50`**（已核对 `dest_gpr()`、`REQUIRE_FPU`、`ctx->decoders`、`RISCVException` 签名），在 `qemu-system-riscv32` 中启用 `amr_aec_estimate` 仓库 `RV32_ACE=1` 所使用的 **5 条 Andes D25F ACE v1 原型指令** + **2 个只读 M-mode CSR**（`0x7C0` 多周期惩罚计数、`0x7C1` `ace.kmada` 单/双抽头饱和事件计数），并包含 **`riscv_cpu_reset_hold` 复位清零**与 **`vmstate_ace` 迁移状态保存**。

## 1. 一键应用到 QEMU `10.2.50` 源码树（推荐）

```bash
python3 patches/qemu-andes-ace/apply_to_qemu_10_2.py <QEMU_10_2_SRC>
# 如需直接生成绑定当前 QEMU commit 的 git format-patch：
python3 patches/qemu-andes-ace/apply_to_qemu_10_2.py <QEMU_10_2_SRC> --commit
```

脚本会校验 `<QEMU_10_2_SRC>/VERSION` 为 `10.2.x`，拷贝 3 个新文件并幂等修改以下 **7 个已有文件**：

| 文件 | 修改内容 |
| :--- | :--- |
| `target/riscv/xandes_ace.decode` | 新增：5 条指令 decodetree 定义（`custom-0` / `custom-1`） |
| `target/riscv/insn_trans/trans_xace.c.inc` | 新增：5 条指令 TCG 翻译函数 |
| `target/riscv/ace_helper.c` | 新增：5 条指令算术 helper（含 `ace.kmada` 单抽头 `mid` 与双抽头 `sum` 双重溢出检测写 `ace_sat_events`） |
| `target/riscv/cpu.h` | 在 `CPUArchState` 末尾增加 `uint64_t ace_extra_cycles;` 与 `uint64_t ace_sat_events;` |
| `target/riscv/cpu.c` | 在 `riscv_cpu_reset_hold()` 中复位清零 `env->ace_extra_cycles = 0; env->ace_sat_events = 0;` |
| `target/riscv/machine.c` | 新增 `vmstate_ace` subsection（`.needed = ace_needed`）并注册到 `vmstate_riscv_cpu.subsections` |
| `target/riscv/helper.h` | 增加 5 条 `DEF_HELPER_*` 声明 |
| `target/riscv/meson.build` | 注册 `xandes_ace.decode`（`--static-decode=decode_xandes_ace`）与 `'ace_helper.c'` |
| `target/riscv/translate.c` | `#include "decode-xandes_ace.c.inc"`、`#include "insn_trans/trans_xace.c.inc"`，并在 `decode_opc()` 的 `decoders[]` 中加入 `decode_xandes_ace` |
| `target/riscv/csr.c` | 注册 `[0x7c0] = { "ace_extra_cyc", any, read_ace_extra_cycles }` 与 `[0x7c1] = { "ace_sat_events", any, read_ace_sat_events }` |

## 2. 编译自定义 `qemu-system-riscv32`

```bash
cd <QEMU_10_2_SRC>
mkdir -p build-rv32 && cd build-rv32
../configure --target-list=riscv32-softmmu --disable-docs --disable-gtk --disable-sdl
ninja -j$(nproc)
```

## 3. 在本仓库运行 `RV32_ACE=1` 全量验证与压测

> `scripts/run-qemu.sh` 在 `RV32_ACE=1` 时会自动前置校验 QEMU 二进制中是否包含 `ace_extra_cyc`；若误指向 stock QEMU 会立即报错退出，不会触发 `SIGILL`。

```bash
cd amr_aec_estimate
make run DEVICE=riscv32_d25f RV32_ACE=1 OPT=-O3 FREERTOS_ENABLE=0 SPEEX_FIXED=0 BENCH_STRESS=1 \
    QEMU_SYSTEM_RISCV32=<QEMU_10_2_SRC>/build-rv32/qemu-system-riscv32 \
    QEMU_FLAGS="-bios none -nographic -monitor none -nic none -semihosting-config enable=on -icount shift=0"
```

### 预期验证点（供同步回传三张实测表）
1. `[rv32_ace] kmada=12 kaddw=0x7fffffff cmac=(-8.0,40.0) cmacc=(39.0,2.0) magsq=26.0 extra_cyc>=2 sat_probe=1 -> ok`
2. 全部 `ts26174-enc` / `ts26174-dec` 保持 **BIT-EXACT (mismatches=0)**，且输出：
   `[ts26174-ace] kmada_sat_events=0 (CSR 0x7C1; 0 => 2-tap kmada == 1-tap L_mac proven) -> ZERO-SAT ok`
3. 全部 10 项 3GPP / FWP 声学用例数值零退化
4. `[bench]` 与 `[stress]` 输出 `source=CSR->mcycle+ACE(0x7C0)`，与 `RV32_ACE=0`（`162.07 / 186.92 MCPS`）逐模块对账。
