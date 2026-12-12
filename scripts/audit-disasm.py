#!/usr/bin/env python3
"""
反汇编审计：检查一个 ARM ELF 的代码生成结果是不是符合预期。

  - 每个函数是 Thumb 还是 ARM 状态
  - 每个函数里有多少 NEON 向量指令、多少 VFP 标量浮点指令
  - 有没有调用软浮点库函数（__aeabi_fadd / __mulsf3 / __fixsfsi ...），
    出现就说明那段浮点运算没走硬件 FPU

用法：
    audit-disasm.py [--objdump PATH] [--nm PATH] [--all] [--top N] [--allow-arm NAME] ELF
    audit-disasm.py --no-fpu [--objdump PATH] OBJ [OBJ ...]

默认只列出"有看头"的函数（含 NEON / VFP / 软浮点调用，或 ARM 状态）和最大的若干函数，
--all 列出全部。退出码：0 = 通过，1 = 发现软浮点调用，或允许名单之外的 ARM 状态函数。
"""

import argparse
import re
import subprocess
import sys

# 允许是 ARM 状态的函数：启动代码和异常向量手写在 .arm 里，其余都应该是 Thumb。
# FreeRTOS_* / vPortRestore* 是 FreeRTOS 的 GCC/ARM_CA7 端口（FREERTOS_ENABLE=1 时才有），
# 也是手写 ARM 汇编；后两个是它 FreeRTOS_IRQ_Handler 里的两个标号（这段汇编没写 .size，
# nm 把它们单独列成了符号）。
DEFAULT_ALLOW_ARM = {"_start", "vectors", "vector_undef", "vector_swi", "vector_pabt",
                     "vector_dabt", "vector_reserved", "vector_irq", "vector_fiq",
                     "FreeRTOS_SWI_Handler", "FreeRTOS_IRQ_Handler", "vPortRestoreTaskContext",
                     "exit_without_switch", "switch_before_exit"}

# 链接器自动生成的状态切换桩 / 长跳转桩
VENEER = re.compile(r"veneer|_from_(arm|thumb)$|^(__stubs|\$__ARM.*)$")

# 软浮点 / 浮点辅助函数。整数辅助函数（__aeabi_lmul、__aeabi_uldivmod 等）不算。
SOFT_FLOAT = re.compile(
    r"(__aeabi_[fdh][a-z0-9]*|__(add|sub|mul|div|neg)[sd]f3|__(extendsfdf2|truncdfsf2|trunctfdf2|"
    r"extendhfsf2|truncsfhf2|cmp[sd]f2)|__(fix|float)[a-z0-9]*[sd]f[a-z0-9]*|"
    r"__(eq|ne|lt|le|gt|ge|unord)[sd]f2)$")

# 上面的名字里，硬浮点下也照样要调的：浮点与 64 位整数互转（ARMv7 没有对应指令）、半精度转换
NOT_SOFT = re.compile(r"^__aeabi_[fd](2l|2ul|2ll|2ull)z?$|^__aeabi_(h2f|f2h)$")


SOFT_DOUBLE = re.compile(
    r"(__aeabi_d[a-z0-9]*|__aeabi_f2d|__(add|sub|mul|div|neg)df3|__(extendsfdf2|truncdfsf2|cmpdf2)|"
    r"__(fix|float)[a-z0-9]*df[a-z0-9]*|__(eq|ne|lt|le|gt|ge|unord)df2)$")


def is_soft(name):
    return bool(SOFT_FLOAT.search(name)) and not NOT_SOFT.search(name)


def is_soft_double(name):
    return bool(SOFT_DOUBLE.search(name))

# 只在 NEON 里有的指令（出现即按向量指令计，即使操作的是 d 寄存器）
NEON_ONLY = re.compile(
    r"^(vld[1-4]|vst[1-4]|vzip|vuzp|vtrn|vswp|vext|vpadd|vpmax|vpmin|vpadal|vpaddl|vtbl|vtbx|"
    r"vbsl|vbit|vbif|vrev|vrecpe|vrsqrte|vrecps|vrsqrts|vcnt|vmvn|vshll|vqdmulh|vqrdmulh|"
    r"vaddhn|vsubhn|vrsubhn|vraddhn|vsli|vsri|vqshlu|vsha|vshl|vsra|vrsra|vmlal|vmlsl|vmull|"
    r"vqdmlal|vqdmlsl|vqdmull|vtst|vceq|vcgt|vclt|vcge|vcle|vmaxnm|vminnm|vsel)")

BRANCH = {"b", "bl", "blx", "cbz", "cbnz", "b.n", "b.w", "bl.n", "bl.w", "blx.n", "blx.w"}

LABEL_RE = re.compile(r"^([0-9a-f]+) <([^>]+)>:$")
# ARM 指令是连续 8 位十六进制；Thumb 是 16 位半字（32 位 Thumb-2 打成 "xxxx xxxx"）
INSN_RE = re.compile(r"^\s*([0-9a-f]+):\t([0-9a-f]{4}(?:\s+[0-9a-f]{4}|[0-9a-f]{4})?)\s+(.*)$")
# nm -S：没有 .size 的函数（手写汇编）不打印大小列
NM_RE = re.compile(r"^([0-9a-f]+)\s+(?:([0-9a-f]+)\s+)?([tT])\s+(\S+)$")


def run(tool, *args):
    out = subprocess.run([tool] + list(args), stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    if out.returncode != 0:
        sys.exit("error: %s 执行失败（退出码 %d）\n%s" % (tool, out.returncode, out.stderr.decode("utf-8", "replace")))
    return out.stdout.decode("utf-8", "replace")


def classify(mnemonic, operands):
    """'neon' / 'vfp' / 'sys' / None。"""
    if not mnemonic.startswith("v"):
        return None
    if mnemonic in ("vmrs", "vmsr"):
        return "sys"
    if NEON_ONLY.match(mnemonic) or re.search(r"\bq\d+\b", operands) or re.search(r"\bd\d+\[\d\]", operands):
        return "neon"
    return "vfp"


def new_stat():
    return {"arm": 0, "thumb": 0, "neon": 0, "vfp": 0, "sys": 0, "soft": set()}



def audit_no_fpu(objdump, files):
    """按目标文件/ELF 审计：要求所有函数 NEON=0 且 VFP=0（允许 vmrs/vmsr 系统寄存器访问）。"""
    violations = []
    total_funcs = 0
    print("非语音模块 FPU/NEON 隔离审计（--no-fpu，共 %d 个目标文件）：" % len(files))
    for path in files:
        cur = None
        fstats = {}
        order = []
        for line in run(objdump, "-d", path).splitlines():
            m = LABEL_RE.match(line)
            if m:
                lbl = m.group(2)
                if not lbl.startswith(".") and not lbl.startswith("$"):
                    cur = lbl
                    if cur not in fstats:
                        fstats[cur] = {"neon": 0, "vfp": 0, "sys": 0}
                        order.append(cur)
                continue
            m = INSN_RE.match(line)
            if not m or cur is None:
                continue
            body = m.group(3).split(";", 1)[0].strip()
            if not body or body.startswith("."):
                continue
            parts = body.split(None, 1)
            mnemonic = parts[0]
            operands = parts[1] if len(parts) > 1 else ""
            kind = classify(mnemonic, operands)
            if kind:
                fstats[cur][kind] += 1

        total_funcs += len(order)
        file_neon = sum(fstats[n]["neon"] for n in order)
        file_vfp = sum(fstats[n]["vfp"] for n in order)
        bad = [(n, fstats[n]["neon"], fstats[n]["vfp"])
               for n in order if fstats[n]["neon"] or fstats[n]["vfp"]]
        status = "FAIL" if bad else "PASS"
        print("  [%s] %-52s funcs=%3d  NEON=%3d  VFP=%3d" % (
            status, path[-52:], len(order), file_neon, file_vfp))
        for n, nn, nv in bad:
            print("         -> %s (NEON=%d, VFP=%d)" % (n, nn, nv))
            violations.append((path, n, nn, nv))

    if violations:
        print("FAIL：发现 %d 个非语音函数含 VFP/NEON 指令（请检查浮点调用或 -O3 自动向量化）" % len(violations))
        return 1
    print("PASS：全部 %d 个目标文件（%d 个函数）零 VFP / 零 NEON 指令" % (len(files), total_funcs))
    return 0


def main():
    ap = argparse.ArgumentParser(description="ARM ELF 反汇编审计")
    ap.add_argument("--objdump", default="arm-none-eabi-objdump")
    ap.add_argument("--nm", default="arm-none-eabi-nm")
    ap.add_argument("--all", action="store_true", help="列出全部函数")
    ap.add_argument("--top", type=int, default=10, help="列出最大的 N 个函数，默认 10")
    ap.add_argument("--allow-arm", action="append", default=[], help="额外的允许 ARM 状态函数名")
    ap.add_argument("--allow-soft-double", action="store_true",
                    help="允许双精度软浮点调用（用于仅含单精度 FPU 的 Cortex-M4）")
    ap.add_argument("--no-fpu", action="store_true",
                    help="按模块严格检查零 VFP/NEON 指令（用于非语音内核/BSP/路由模块隔离门禁）")
    ap.add_argument("files", nargs="+", metavar="ELF_OR_OBJ")
    args = ap.parse_args()
    if args.no_fpu:
        return audit_no_fpu(args.objdump, args.files)
    args.elf = args.files[0]
    allow_arm = DEFAULT_ALLOW_ARM | set(args.allow_arm)

    # 函数范围用 nm -S 的地址和大小；非函数符号（数据）不算
    funcs = {}
    for line in run(args.nm, "-S", "-n", "--defined-only", args.elf).splitlines():
        m = NM_RE.match(line)
        if m:
            funcs[int(m.group(1), 16)] = (int(m.group(2), 16) if m.group(2) else 0, m.group(4))

    order, stats = [], {}
    current, start, size = None, 0, 0
    for line in run(args.objdump, "-d", args.elf).splitlines():
        m = LABEL_RE.match(line)
        if m:
            addr = int(m.group(1), 16)
            if addr in funcs:                       # 函数起点
                size, current = funcs[addr]
                start = addr
                order.append(current)
                stats[current] = new_stat()
            else:                                   # 函数内标签或数据符号
                if current is None or addr >= start + size:
                    current = None
            continue
        m = INSN_RE.match(line)
        if not m or current is None:
            continue
        addr, encoding, text = int(m.group(1), 16), m.group(2), m.group(3)
        if size and addr >= start + size:           # 函数范围之外：veneer 等，不计
            continue
        body = text.split(";", 1)[0].strip()
        if not body or body.startswith("."):       # .word 等字面量池
            continue
        parts = body.split(None, 1)
        mnemonic = parts[0]
        operands = parts[1] if len(parts) > 1 else ""
        st = stats[current]
        nbytes = 2 if len(encoding.replace(" ", "")) == 4 else 4
        st["thumb" if (" " in encoding or nbytes == 2) else "arm"] += nbytes
        kind = classify(mnemonic, operands)
        if kind:
            st[kind] += 1
        if mnemonic in BRANCH and "<" in operands:
            target = operands[operands.index("<") + 1:operands.rindex(">")].split("+")[0]
            # 库自己的软浮点例程之间有别名跳转（如 __aeabi_drsub -> __subdf3），那不是业务代码走了软浮点
            if is_soft(target) and not is_soft(current):
                st["soft"].add(target)

    def state_of(st):
        if st["arm"] and st["thumb"]:
            return "mixed"
        return "ARM" if st["arm"] else "Thumb"

    interesting = [n for n in order if stats[n]["neon"] or stats[n]["vfp"] or stats[n]["soft"]
                   or state_of(stats[n]) != "Thumb"]
    addr_of = {name: addr for addr, (_size, name) in funcs.items()}
    biggest = sorted(order, key=lambda n: -funcs[addr_of[n]][0])[:args.top]
    show = order if args.all else [n for n in order if n in interesting or n in biggest]

    print("反汇编审计：%s" % args.elf)
    print("%-32s %-6s %7s %6s %6s  %s" % ("函数", "状态", "字节", "NEON", "VFP", "软浮点调用"))
    for name in show:
        st = stats[name]
        state = "veneer" if VENEER.search(name) else state_of(st)
        print("%-32s %-6s %7d %6d %6d  %s" % (
            name[:32], state, funcs[addr_of[name]][0] or (st["arm"] + st["thumb"]), st["neon"], st["vfp"],
            " ".join(sorted(st["soft"])) or "-"))
    hidden = len(order) - len(show)
    if hidden > 0:
        print("... 其余 %d 个函数见 --all" % hidden)

    n_thumb = sum(1 for n in order if state_of(stats[n]) == "Thumb")
    n_arm = sum(1 for n in order if state_of(stats[n]) == "ARM")
    neon_funcs = [n for n in order if stats[n]["neon"]]
    soft_calls = [(n, s) for n in order for s in sorted(stats[n]["soft"])]
    bad_arm = [n for n in order if state_of(stats[n]) != "Thumb"
               and n not in allow_arm and not VENEER.search(n)]

    print()
    print("合计：%d 个函数，Thumb %d / ARM %d" % (len(order), n_thumb, n_arm))
    print("NEON 向量指令 %d 条，分布在 %d 个函数：%s" % (
        sum(stats[n]["neon"] for n in order), len(neon_funcs), " ".join(neon_funcs) or "无"))
    print("VFP 标量指令 %d 条" % sum(stats[n]["vfp"] for n in order))
    print("软浮点调用：%d 处%s" % (len(soft_calls), "" if not soft_calls else
                                 "（" + "，".join("%s -> %s" % p for p in soft_calls) + "）"))
    # 只是"被链进来"不等于"被调用"：newlib 的 libm 会引用 __aeabi_l2d 这类转换辅助函数
    # （ARMv7 没有 64 位整数转浮点的单条指令，硬浮点下也要调它），而 libgcc 把它和软浮点
    # 后备例程放在同一个目标文件里，于是一起进了镜像。上面没有调用记录就说明没走软浮点。
    linked = [n for n in order if is_soft(n)]
    if linked:
        print("提示：镜像里链进了 %d 个软浮点库函数（%s），业务代码没有调用它们" % (
            len(linked), " ".join(linked[:8]) + (" ..." if len(linked) > 8 else "")))

    soft_single = [(n, fn) for (n, fn) in soft_calls if not is_soft_double(fn)]
    ok = True
    if args.allow_soft_double:
        if soft_single:
            print("FAIL：有单精度浮点运算走了软浮点库，没用到硬件单精度 FPU：%s" %
                  "，".join("%s -> %s" % p for p in soft_single))
            ok = False
        elif soft_calls:
            print("提示：--allow-soft-double 模式下允许 %d 处双精度软浮点调用（单精度软浮点 0 处）" % len(soft_calls))
    elif soft_calls:
        print("FAIL：有浮点运算走了软浮点库，没用到硬件 FPU/NEON")
        ok = False
    if bad_arm:
        print("FAIL：以下函数不是 Thumb 状态：%s" % " ".join(bad_arm))
        ok = False
    if ok:
        print("PASS：无软浮点调用，除启动代码外全部为 Thumb")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
