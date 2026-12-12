#!/usr/bin/env python3
"""
从官方发布包裁剪出本工程需要的最小工具包。

归档到归档处理，不解压到磁盘：symlink / hardlink / 可执行位原样保留，
所以在 Windows 上也能生成 Linux x86_64 的包。

用法：
    pack-tools.py toolchain <官方 arm-none-eabi 包(.tar.bz2|.tar.xz|.zip)> <输出.tar.xz> [--multilib DIR]...
    pack-tools.py qemu      <xPack qemu-arm 包(.tar.gz|.zip)>               <输出.tar.xz>
    pack-tools.py all       <存放四个官方包的目录> <输出目录> [--host linux-x64|win32-x64]

裁剪后的包只有一个顶层目录（gcc-arm-none-eabi/ 或 qemu/），
setup-tools.sh 用 --strip-components=1 解压到 tools/ 下。
"""

import argparse
import fnmatch
import hashlib
import io
import os
import posixpath
import re
import sys
import tarfile
import zipfile

XZ_PRESET = 9

GCC_TOP = "gcc-arm-none-eabi"
QEMU_TOP = "qemu"

OFFICIAL_PACKAGES = (
    # (宿主平台, 官方包文件名, 裁剪后文件名)
    ("linux-x64", "gcc-arm-none-eabi-10.3-2021.10-x86_64-linux.tar.bz2",
     "gcc-arm-none-eabi-10.3.1-cortex-a7-hard-linux-x64.tar.xz"),
    ("win32-x64", "gcc-arm-none-eabi-10.3-2021.10-win32.zip",
     "gcc-arm-none-eabi-10.3.1-cortex-a7-hard-win32-x64.tar.xz"),
    ("linux-x64", "xpack-qemu-arm-9.2.4-1-linux-x64.tar.gz",
     "qemu-system-arm-9.2.4-linux-x64.tar.xz"),
    ("win32-x64", "xpack-qemu-arm-9.2.4-1-win32-x64.zip",
     "qemu-system-arm-9.2.4-win32-x64.tar.xz"),
)

# 保留的 gcc 驱动与 binutils。arm-none-eabi-<tool> 和 arm-none-eabi/bin/<tool> 互为硬链接，两边都留。
GCC_BINUTILS = (
    "gcc gcc-10.3.1 g++ c++ cpp as ld ld.bfd ar ranlib nm objcopy objdump readelf "
    "size strings strip addr2line c++filt elfedit gcc-ar gcc-nm gcc-ranlib"
).split()

# -mcpu=cortex-a7 -mfloat-abi=hard 选中的 multilib，是 lib/gcc/<ver>/thumb/ 和
# arm-none-eabi/lib/thumb/ 下的目录名。-mthumb / -marm 不影响目录，由 -mfpu 决定：
#   -mfpu=neon         -> v7-a+simd/hard   （与 freertos_bw 产品固件一致）
#   -mfpu=neon-vfpv4   -> v7ve+simd/hard   （A7 的真实 FPU，会生成 vfma）
# softfp / soft ABI 落在别的目录（v7-a+simd/softfp、v7-a/nofp），不在包里。
DEFAULT_MULTILIBS = ("v7-a+simd/hard", "v7ve+simd/hard")

# 裁剪结果里必须有的文件：fnmatch 模式，每一个都得匹配到，否则算打包失败。
# "%s" 处填 multilib 目录名。
REQUIRED_TOOLCHAIN_FILES = (
    "bin/*gcc*",
    "bin/*objdump*",
    "bin/*ld.bfd*",
    "arm-none-eabi/bin/*as*",
    "lib/gcc/arm-none-eabi/*/cc1*",
    "lib/gcc/arm-none-eabi/*/cc1plus*",
    "lib/gcc/arm-none-eabi/*/liblto_plugin*",
    "lib/gcc/arm-none-eabi/*/include/stddef.h",
    "lib/gcc/arm-none-eabi/*/thumb/%s/libgcc.a",
    "lib/gcc/arm-none-eabi/*/thumb/%s/crtbegin.o",
    "arm-none-eabi/lib/thumb/%s/libc.a",
    "arm-none-eabi/lib/thumb/%s/libc_nano.a",
    "arm-none-eabi/lib/thumb/%s/libm.a",
    "arm-none-eabi/lib/thumb/%s/libnosys.a",
    "arm-none-eabi/lib/thumb/%s/libstdc++.a",
    "arm-none-eabi/lib/thumb/%s/nano.specs",
    "arm-none-eabi/lib/thumb/%s/nosys.specs",
    "arm-none-eabi/lib/ldscripts/armelf.x",
    "arm-none-eabi/lib/nano.specs",
    "arm-none-eabi/lib/nosys.specs",
    "arm-none-eabi/include/stdio.h",
)
REQUIRED_QEMU_FILES = ("bin/qemu-system-arm*",)


def required_toolchain(multilibs):
    out = []
    for pat in REQUIRED_TOOLCHAIN_FILES:
        out += [GCC_TOP + "/" + pat % ml for ml in multilibs] if "%s" in pat else [GCC_TOP + "/" + pat]
    return out


def toolchain_rules(multilibs):
    """匹配"官方包顶层目录以下的相对路径"，命中的文件保留。multilibs 是 thumb/ 下的目录名。"""
    ml = "|".join(re.escape(m) for m in multilibs)
    g = r"lib/gcc/arm-none-eabi/[^/]+/"
    binutils = "|".join(re.escape(t) for t in GCC_BINUTILS)
    return [
        # gcc 驱动与 binutils（含硬链接别名）
        rf"bin/(arm-none-eabi-)?({binutils})(\.exe)?$",
        r"arm-none-eabi/bin/[^/]+$",
        # GCC 核心：cc1 / cc1plus / collect2 / LTO
        rf"{g}(cc1|cc1plus|collect2|lto-wrapper|lto1)(\.exe)?$",
        rf"{g}liblto_plugin[^/]+$",
        rf"{g}(crt[a-z]*\.o|libgcc\.a|libgcc_eh\.a)$",
        rf"{g}(include|include-fixed)/",
        # 目标库：只要指定的 multilib
        rf"{g}thumb/({ml})/",
        rf"arm-none-eabi/lib/thumb/({ml})/",
        # newlib 头文件、链接脚本、根目录下的 specs
        r"arm-none-eabi/include/",
        r"arm-none-eabi/lib/[^/]+\.(specs|ld|o)$",
        r"arm-none-eabi/lib/ldscripts/",
        r"arm-none-eabi/lib/cpu-init/",
        # 许可证与发行说明
        r"share/doc/gcc-arm-none-eabi/[^/]+$",
    ]


QEMU_RULES = [
    r"bin/qemu-system-arm(\.exe)?$",
    r"bin/[^/]+\.dll$",       # Windows：qemu-system-arm.exe 依赖的 DLL
    r"libexec/",              # Linux：RPATH=$ORIGIN/../libexec 指向的私有库
    r"distro-info/licenses/",
    r"README\.md$",
]


def read_zip(path):
    """逐项产出 (name, kind, mode, linkname, data)。"""
    with zipfile.ZipFile(path) as z:
        for info in z.infolist():
            name = info.filename[:-1] if info.filename.endswith("/") else info.filename
            unix = info.external_attr >> 16
            if info.is_dir():
                yield name, "d", 0o755, "", None
            elif (unix & 0o170000) == 0o120000:
                yield name, "l", 0o777, z.read(info).decode(), None
            else:
                yield name, "f", unix & 0o7777, "", z.read(info)


def read_tar(path):
    """流式读取；regular file 的数据必须在读下一项之前取出。"""
    with tarfile.open(path, "r|*") as t:
        for m in t:
            if m.isdir():
                kind = "d"
            elif m.isfile():
                kind = "f"
            elif m.issym():
                kind = "l"
            elif m.islnk():
                kind = "h"
            else:
                kind = "?"
            data = t.extractfile(m).read() if kind == "f" else None
            yield m.name.rstrip("/"), kind, m.mode, m.linkname, data


def pack(src, dst, top, rules):
    """裁剪并写出 dst，返回 (文件数, 内容总字节数, 链接数, {成员名: sha256})。
    哈希只记最大的几个文件，供 verify() 核对内容确实写进去了。"""
    rx = [re.compile(r) for r in rules]
    read = read_zip if src.endswith(".zip") else read_tar
    strip = None
    links = []          # 硬链接 / 符号链接放到最后写，不依赖官方包内的先后顺序
    digests = {}        # 大小排序后的 (size, name, sha256)
    nfiles = 0
    total = 0
    with tarfile.open(dst, "w:xz", preset=XZ_PRESET, format=tarfile.GNU_FORMAT) as out:
        for name, kind, mode, link, data in read(src):
            if strip is None:
                strip = name.split("/", 1)[0] + "/"
            if name + "/" == strip:
                continue
            if not name.startswith(strip):
                sys.exit("error: %s: 意外的路径 %s" % (src, name))
            rel = name[len(strip):]
            if kind == "d" or not any(r.search(rel) for r in rx):
                continue
            ti = tarfile.TarInfo(top + "/" + rel)
            ti.mode = mode & 0o7777 or 0o644
            if kind == "f":
                ti.size = len(data)
                out.addfile(ti, io.BytesIO(data))
                nfiles += 1
                total += len(data)
                digests[(len(data), ti.name)] = hashlib.sha256(data).hexdigest()
            elif kind == "l":
                ti.type = tarfile.SYMTYPE
                ti.linkname = link
                ti.mode = 0o777
                links.append(ti)
            elif kind == "h":
                if not link.startswith(strip):
                    sys.exit("error: %s: 硬链接 %s 指向包外 %s" % (src, name, link))
                ti.type = tarfile.LNKTYPE
                ti.linkname = top + "/" + link[len(strip):]
                links.append(ti)
            else:
                sys.exit("error: %s: 不支持的成员类型 %s (%s)" % (src, kind, name))
        for ti in links:
            out.addfile(ti)
            nfiles += 1
    # 只保留最大的 3 个文件的哈希
    keep = {}
    for (_size, name), digest in sorted(digests.items(), reverse=True)[:3]:
        keep[name] = digest
    return nfiles, total, len(links), keep


def verify(dst, top, total, digests, required=()):
    """重新打开成品：顶层目录、链接目标、内容总字节数、关键文件哈希、必需文件。"""
    with tarfile.open(dst, "r:xz") as t:
        names = set()
        members = []
        got_total = 0
        for m in t:
            names.add(m.name)
            members.append(m)
            if m.isfile():
                got_total += m.size
                if m.name in digests:
                    h = hashlib.sha256()
                    f = t.extractfile(m)
                    for chunk in iter(lambda: f.read(1 << 20), b""):
                        h.update(chunk)
                    if h.hexdigest() != digests[m.name]:
                        sys.exit("error: %s: %s 内容与官方包不一致" % (dst, m.name))
    if got_total != total:
        sys.exit("error: %s: 内容总字节数 %d != 预期 %d" % (dst, got_total, total))
    for m in members:
        if m.issym():
            target = posixpath.normpath(posixpath.join(posixpath.dirname(m.name), m.linkname))
        elif m.islnk():
            target = m.linkname
        else:
            continue
        if target not in names:
            sys.exit("error: %s: 链接 %s 的目标 %s 不在包内" % (dst, m.name, target))
        stray = [n for n in names if not n.startswith(top + "/")]
        if stray:
            sys.exit("error: %s: 顶层目录不统一 %s" % (dst, stray[:3]))
    for pat in required:
        if not any(fnmatch.fnmatch(n, pat) for n in names):
            sys.exit("error: %s: 缺少必需文件 %s" % (dst, pat))
    return len(members)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def finish(dst, label, packed, required=()):
    top = GCC_TOP if label == "toolchain" else QEMU_TOP
    nfiles, total, links, digests = packed
    n = verify(dst, top, total, digests, required)
    size = os.path.getsize(dst)
    print("%-9s %s" % (label, os.path.basename(dst)))
    print("          %d 项, 解压 %.1f MB -> %.1f MB, %d 个链接" % (n, total / 1e6, size / 1e6, links))
    print("          sha256 %s" % sha256(dst))


def main():
    ap = argparse.ArgumentParser(description="裁剪官方工具包为本工程的最小包")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("toolchain", help="裁剪 arm-none-eabi 工具链")
    p.add_argument("src")
    p.add_argument("dst")
    p.add_argument("--multilib", action="append", default=[],
                   help="保留的 multilib 目录（thumb/ 之下），可重复；默认 %s" % " ".join(DEFAULT_MULTILIBS))
    p = sub.add_parser("qemu", help="裁剪 xPack qemu-system-arm")
    p.add_argument("src")
    p.add_argument("dst")
    p = sub.add_parser("all", help="从目录里的四个官方包生成全套最小包")
    p.add_argument("src_dir")
    p.add_argument("out_dir")
    p.add_argument("--host", choices=["linux-x64", "win32-x64"], help="只生成一个宿主平台")
    args = ap.parse_args()

    qemu_required = [QEMU_TOP + "/" + pat for pat in REQUIRED_QEMU_FILES]
    if args.cmd == "toolchain":
        multilibs = args.multilib or list(DEFAULT_MULTILIBS)
        finish(args.dst, "toolchain", pack(args.src, args.dst, GCC_TOP, toolchain_rules(multilibs)),
               required_toolchain(multilibs))
    elif args.cmd == "qemu":
        finish(args.dst, "qemu", pack(args.src, args.dst, QEMU_TOP, QEMU_RULES), qemu_required)
    else:
        os.makedirs(args.out_dir, exist_ok=True)
        for host, src_name, dst_name in OFFICIAL_PACKAGES:
            if args.host and host != args.host:
                continue
            src = os.path.join(args.src_dir, src_name)
            if not os.path.isfile(src):
                sys.exit("error: 找不到官方包 %s" % src)
            dst = os.path.join(args.out_dir, dst_name)
            if src_name.startswith("gcc-"):
                finish(dst, "toolchain", pack(src, dst, GCC_TOP, toolchain_rules(DEFAULT_MULTILIBS)),
                       required_toolchain(DEFAULT_MULTILIBS))
            else:
                finish(dst, "qemu", pack(src, dst, QEMU_TOP, QEMU_RULES), qemu_required)


if __name__ == "__main__":
    main()
