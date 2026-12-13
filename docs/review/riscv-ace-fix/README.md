# RV32_ACE 补丁修复包（GLM 实测产出，可直接覆盖）

对 `patches/qemu-andes-ace/` 的三个文件做了修复。Gemini 侧只需用本目录的文件替换同名文件，然后重新跑 `apply_to_qemu_10_2.py`。

## 1. `apply_to_qemu_10_2.py`（decoder 表正则）

干净 QEMU 10.2.0 的 decoder 表是 `{ always_true_p, decode_insn32 },`（带大括号），原正则找的是 `(decode_insn32,)`，匹配不到：

```diff
-        r"(decode_insn32,)",
-        r"\1\n            decode_xandes_ace,",
+        r"(\{ always_true_p, decode_insn32 \},?\n)",
+        r"\1    { always_true_p, decode_xandes_ace },\n",
```

## 2. `xandes_ace.decode`（`arg_r` 重定义）

`&r` 会让 decodetree 生成 `arg_r`，与 `decode-insn32.c.inc` 的 `arg_r` 冲突，**编译直接失败**：

```
decode-xandes_ace.c.inc:7:3: error: conflicting types for 'arg_r'
decode-insn32.c.inc:115:3: note: previous declaration of 'arg_r'
```

改成 `&ace_r` / `@ace_r` 即可（`trans_xace.c.inc` 的函数签名不用动，decodetree 会 `typedef arg_ace_r arg_ace_kmada`）。

## 3. `trans_xace.c.inc`（`cpu_env` → `tcg_env`，崩溃根因）

QEMU 10.2 里 `cpu_env` 是**函数**（`CPUArchState *cpu_env(CPUState *)`），不是 TCGv；riscv 的 TCGv 全局叫 `tcg_env`。把函数指针当 `TCGTemp *` 传给 helper，TCG call op 里存的是函数地址，优化器 `init_arguments` 一 `test_bit` 就段错误：

```
SIGSEGV in test_bit <- init_ts_info <- init_arguments (nb_args=5) <- fold_call <- tcg_optimize
gdb: op->args[1] = 0xd554f9c28550   # 就是 cpu_env 的函数地址
```

编译期只有 5 条被忽略的告警：

```
trans_xace.c.inc:15:31: warning: passing argument 2 of 'gen_helper_ace_kmada'
    from incompatible pointer type        |  CPUArchState * (*)(CPUState *)
```

另外把 helper 输出改成 temp 中转（`tcg_temp_new()` / `tcg_temp_new_i64()` + `tcg_gen_mov_i64`），符合 QEMU 惯例，虽不是崩溃根因但建议保留。

## 4. 原始日志

- `log_ace0.txt`：`RV32_ACE=0` 全量（`EXIT=0`）
- `log_ace1.txt`：`RV32_ACE=1` 全量（`EXIT=0`）

跑法与结果见 `../2026-12-13-riscv-ace-measured-tables.md`。
