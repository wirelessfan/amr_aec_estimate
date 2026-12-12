#!/usr/bin/env python3
"""
检查主机端 ELF 的动态库依赖和 glibc 版本需求。

只依赖 python3 标准库，不需要 readelf / ldd，可以直接读 .tar / .tar.gz / .tar.xz / .zip
包里的 ELF，所以能在解压之前先确认一个包能不能在目标系统上跑。

用法：
    elf-deps.py [--glibc 2.36] [--verbose] <文件、目录或归档>...

对每个 ELF 读出 NEEDED、RPATH/RUNPATH、PT_INTERP 和最高的 GLIBC_x.y 版本需求，
汇总后报告：
  - 最高 glibc 需求是否不超过 --glibc（默认 2.36，即 Debian 12）
  - 哪些依赖既不是 glibc 基础库、包里也没自带（到了目标机器上会缺库）
退出码：0 = 满足，1 = 不满足。
"""

import argparse
import os
import struct
import sys
import tarfile
import zipfile

SHT_DYNAMIC = 6
SHT_GNU_VERNEED = 0x6ffffffe
DT_NULL, DT_NEEDED, DT_SONAME, DT_RPATH, DT_RUNPATH = 0, 1, 14, 15, 29
PT_INTERP = 3
MAX_VERSION_ENTRIES = 4096

# glibc 系统自带的库：不要求包里自带
SYSTEM_LIBS = {
    "libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1",
    "libutil.so.1", "libresolv.so.2", "ld-linux-x86-64.so.2", "ld-linux.so.2",
    "libgcc_s.so.1", "libstdc++.so.6",
}


def parse_elf(buf):
    """解析一个 ELF（32/64 位、大小端），返回 dict；不是 ELF 时返回 None。"""
    if len(buf) < 52 or buf[:4] != b"\x7fELF" or buf[4] not in (1, 2) or buf[5] not in (1, 2):
        return None
    is64 = buf[4] == 2
    end = "<" if buf[5] == 1 else ">"

    if is64:
        e_phoff, = struct.unpack_from(end + "Q", buf, 0x20)
        e_shoff, = struct.unpack_from(end + "Q", buf, 0x28)
        e_phentsize, e_phnum = struct.unpack_from(end + "HH", buf, 0x36)
        e_shentsize, e_shnum = struct.unpack_from(end + "HH", buf, 0x3a)
        sh_fmt, sh_size = end + "IIQQQQIIQQ", 64
        dyn_fmt, dyn_size = end + "qQ", 16
        ph_fmt = end + "IIQQQQQQ"      # p_type p_flags p_offset p_vaddr p_paddr p_filesz ...
        i_off, i_size = 2, 5
    else:
        e_phoff, = struct.unpack_from(end + "I", buf, 0x1c)
        e_shoff, = struct.unpack_from(end + "I", buf, 0x20)
        e_phentsize, e_phnum = struct.unpack_from(end + "HH", buf, 0x2a)
        e_shentsize, e_shnum = struct.unpack_from(end + "HH", buf, 0x2e)
        sh_fmt, sh_size = end + "IIIIIIIIII", 40
        dyn_fmt, dyn_size = end + "iI", 8
        ph_fmt = end + "IIIIIIII"      # p_type p_offset p_vaddr p_paddr p_filesz ...
        i_off, i_size = 1, 4

    info = {"needed": [], "interp": "", "rpath": "", "soname": "", "glibc": (0, 0),
            "private": [], "dynamic": False}
    if e_shoff == 0 or e_shnum == 0:
        return info                     # 没有节头表，按静态链接处理

    for i in range(e_phnum):
        ph = struct.unpack_from(ph_fmt, buf, e_phoff + i * e_phentsize)
        if ph[0] == PT_INTERP:
            info["interp"] = buf[ph[i_off]:ph[i_off] + ph[i_size] - 1].decode("utf-8", "replace")

    if e_shoff + e_shnum * e_shentsize > len(buf):
        return None
    # 字段顺序 32/64 位一致：name type flags addr offset size link info align entsize
    sections = [struct.unpack_from(sh_fmt, buf, e_shoff + i * e_shentsize) for i in range(e_shnum)]

    def string_of(section, off):
        start = section[4] + off
        stop = buf.find(b"\x00", start)
        return buf[start:stop if stop >= 0 else len(buf)].decode("utf-8", "replace")

    dyn = next((s for s in sections if s[1] == SHT_DYNAMIC), None)
    if dyn is None:
        return info
    info["dynamic"] = True
    dynstr = sections[dyn[6]] if dyn[6] < len(sections) else (0, 0, 0, 0, 0, 0, 0, 0, 0, 0)

    tags = {DT_NEEDED: "needed", DT_SONAME: "soname", DT_RPATH: "rpath", DT_RUNPATH: "rpath"}
    for off in range(dyn[4], dyn[4] + dyn[5], dyn[9] or dyn_size):
        tag, val = struct.unpack_from(dyn_fmt, buf, off)
        if tag == DT_NULL:
            break
        if tag in tags:
            name = string_of(dynstr, val)
            if tag == DT_NEEDED:
                info["needed"].append(name)
            else:
                info[tags[tag]] = name

    verneed = next((s for s in sections if s[1] == SHT_GNU_VERNEED), None)
    if verneed is not None:
        # vn_next 相对本 Verneed 项起点，vn_aux / vna_next 相对 Vernaux 所在的位置
        base, size = verneed[4], verneed[5]
        entry = 0
        for _ in range(MAX_VERSION_ENTRIES):            # 数据异常时兜底，不让循环跑飞
            if entry >= size:
                break
            # Elf32_Verneed / Elf64_Verneed 布局相同
            _version, _count, _file, aux, nxt = struct.unpack_from(end + "HHIII", buf, base + entry)
            while aux:
                # Elf32_Vernaux / Elf64_Vernaux 布局相同
                _hash, _flags, _other, name, nxt_aux = struct.unpack_from(end + "IHHII", buf, base + entry + aux)
                version = string_of(dynstr, name)
                if version.startswith("GLIBC_"):
                    # 普通版本号是 2.14 / 2.2.5 这种纯数字；GLIBC_PRIVATE 是 glibc 内部接口
                    parts = version[6:].split(".")
                    if all(p.isdigit() for p in parts):
                        ver = tuple(int(p) for p in parts)
                        if ver > info["glibc"]:
                            info["glibc"] = ver
                    else:
                        info["private"].append(version)
                if nxt_aux == 0:
                    break
                aux += nxt_aux
            if nxt == 0:
                break
            entry += nxt

    return info


def iter_files(path):
    """产出 (名字, 内容)。内容为 None 表示只提供一个名字（符号链接）。
    path 可以是 ELF 文件、目录、tar 系列或 zip。"""
    if os.path.isdir(path):
        for root, _dirs, files in os.walk(path):
            for name in sorted(files):
                full = os.path.join(root, name)
                if os.path.islink(full):
                    yield full, None
                elif os.path.isfile(full):
                    with open(full, "rb") as fh:
                        yield full, fh.read()
    elif os.path.isfile(path) and path.endswith(".zip"):
        with zipfile.ZipFile(path) as z:
            for info in z.infolist():
                if not info.is_dir():
                    yield info.filename, z.read(info)
    elif os.path.isfile(path) and tarfile.is_tarfile(path):
        # 流式读取：xz 包不能随机访问，否则每读一个成员都要从头解压一遍
        with tarfile.open(path, "r|*") as t:
            for member in t:
                if member.isfile():
                    yield member.name, t.extractfile(member).read()
                elif member.issym():
                    yield member.name, None
    elif os.path.isfile(path):
        with open(path, "rb") as fh:
            yield path, fh.read()


def main():
    ap = argparse.ArgumentParser(description="检查 ELF 的 glibc 需求与外部库依赖")
    ap.add_argument("--glibc", default="2.36", help="目标系统的 glibc 版本，默认 2.36（Debian 12）")
    ap.add_argument("--verbose", action="store_true", help="列出每个 ELF")
    ap.add_argument("paths", nargs="+", help="ELF、目录或归档")
    args = ap.parse_args()
    want = tuple(int(x) for x in args.glibc.split("."))

    def glibc_name(ver):
        return "GLIBC_" + ".".join(str(v) for v in ver) if ver != (0, 0) else "-"

    nelf = 0
    provided = set()
    needed = {}          # 库名 -> 依赖它的 ELF 名集合
    private = {}         # 版本串（如 GLIBC_PRIVATE）-> 依赖它的 ELF 名集合
    max_glibc, max_name = (0, 0), ""

    for path in args.paths:
        for name, buf in iter_files(path):
            provided.add(os.path.basename(name))
            if buf is None:
                continue
            info = parse_elf(buf)
            if info is None:
                continue
            nelf += 1
            if info["soname"]:
                provided.add(info["soname"])
            for lib in info["needed"]:
                needed.setdefault(lib, set()).add(os.path.basename(name))
            for version in info["private"]:
                private.setdefault(version, set()).add(os.path.basename(name))
            if info["glibc"] > max_glibc:
                max_glibc, max_name = info["glibc"], os.path.basename(name)
            if args.verbose:
                print("%s\n    needed: %s\n    rpath: %s    glibc: %s" % (
                    name, " ".join(info["needed"]) or "(static)", info["rpath"] or "-", glibc_name(info["glibc"])))

    system = sorted(lib for lib in needed if lib in SYSTEM_LIBS)
    bundled = sorted(lib for lib in needed if lib not in SYSTEM_LIBS and lib in provided)
    missing = sorted(lib for lib in needed if lib not in SYSTEM_LIBS and lib not in provided)

    print("ELF 数量        : %d" % nelf)
    print("最高 glibc 需求 : %s（%s）" % (glibc_name(max_glibc), max_name))
    print("目标 glibc      : GLIBC_%s" % args.glibc)
    print("系统库          : %s" % (" ".join(system) or "无"))
    print("包内自带        : %d 个" % len(bundled))
    if missing:
        print("缺的库（包里没有，也不属于 glibc）:")
        for lib in missing:
            print("    %-28s <- %s" % (lib, ", ".join(sorted(needed[lib]))))
    else:
        print("缺的库          : 无")
    for version, names in sorted(private.items()):
        print("注意            : %s 依赖 %s（glibc 内部接口，换 glibc 大版本时要重新确认）"
              % (", ".join(sorted(names)), version))

    ok = max_glibc <= want and not missing
    print("结论            : %s" % ("OK，可以在 glibc %s 上运行" % args.glibc if ok else "不满足"))

    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
