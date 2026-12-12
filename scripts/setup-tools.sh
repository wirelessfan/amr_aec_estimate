#!/usr/bin/env bash
# 拉取 / 校验 / 解压 gcc-arm-none-eabi 与 qemu-system-arm 到 tools/。
# Linux x86_64（Debian / Ubuntu）和 Windows Git Bash 通用，
# 只依赖 bash、tar、xz、sha256sum，以及 curl 或 python3 之一。
#
#   make setup                        先用仓库自带的 packages/，没有的包再从 GitHub Releases 下载
#   TOOLS_PKG_DIR=dist make setup     指定本地目录（比如 Windows 包在 dist/）
#
# tools/<名字>/.bundle-sha256 记录已安装包的校验和；与 tools-versions.sh 里的
# 固定值一致就跳过，所以 make setup 可以重复执行。
set -eu

cd "$(dirname "$0")/.."
. scripts/tools-versions.sh

# Linux 最小包随仓库提交在 packages/ 里；没带的包（Windows）走下载
: "${TOOLS_PKG_DIR:=packages}"

case "$(uname -s)" in
    Linux)
        if [ "$(uname -m)" != "x86_64" ]; then
            echo "error: 只支持 x86_64 Linux，当前 $(uname -m)" >&2
            exit 1
        fi
        host=linux-x64
        ;;
    MINGW*|MSYS*|CYGWIN*)
        host=win32-x64
        ;;
    *)
        echo "error: 不认识的系统 $(uname -s)" >&2
        exit 1
        ;;
esac

tmp_archive=""
trap 'rm -f "$tmp_archive"' EXIT

fetch() {
    # fetch <url> <目标文件>
    if command -v curl >/dev/null 2>&1; then
        curl -fL --retry 3 -o "$2" "$1"
    else
        python3 - "$1" "$2" <<'PY'
import sys
import urllib.request
urllib.request.urlretrieve(sys.argv[1], sys.argv[2])
PY
    fi
}

# install_one <宿主平台> <gcc|qemu> <安装目录>
# 变量名由 scripts/tools-versions.sh 约定：<KIND>_<host> 与 <KIND>_<host>_SHA256
install_one() {
    local kind=$2 dir=$3
    local host=${1//-/_}
    local name sum
    name=$(eval "echo \${${kind}_${host}}")
    sum=$(eval "echo \${${kind}_${host}_SHA256}")
    local marker="$dir/.bundle-sha256"
    local archive

    if [ "$(cat "$marker" 2>/dev/null)" = "$sum" ]; then
        echo "[setup] $dir 已是最新（$name）"
        return
    fi
    if [ -e "$dir" ] && [ ! -f "$marker" ]; then
        echo "error: $dir 已存在且不是 setup 安装的，请先移走" >&2
        exit 1
    fi

    if [ -n "${TOOLS_PKG_DIR:-}" ] && [ -f "${TOOLS_PKG_DIR}/$name" ]; then
        archive="${TOOLS_PKG_DIR}/$name"
        echo "[setup] 使用本地包 $archive"
    else
        tmp_archive="${TMPDIR:-/tmp}/amr_aec_setup.$$"
        archive=$tmp_archive
        echo "[setup] 下载 $TOOLS_RELEASE/$name"
        fetch "$TOOLS_RELEASE/$name" "$archive"
    fi

    if ! echo "$sum  $archive" | sha256sum -c - >/dev/null; then
        echo "error: $name 校验失败，期望 sha256 $sum" >&2
        exit 1
    fi

    rm -rf "$dir"
    mkdir -p "$dir"
    tar -xJf "$archive" -C "$dir" --strip-components=1
    echo "$sum" > "$marker"
    rm -f "$tmp_archive"
    tmp_archive=""
    echo "[setup] 已安装 $dir"
}

install_one "$host" GCC tools/gcc-arm-none-eabi
install_one "$host" QEMU tools/qemu

EXE=
[ "$host" = win32-x64 ] && EXE=.exe
echo
tools/gcc-arm-none-eabi/bin/arm-none-eabi-gcc$EXE --version | head -n 1
tools/qemu/bin/qemu-system-arm$EXE --version | head -n 1

if [ "$host" = linux-x64 ] && command -v python3 >/dev/null 2>&1; then
    echo
    # 只是信息性的 glibc 需求报告，失败或超时都不影响安装
    timeout 30 python3 scripts/elf-deps.py tools/ || echo "[setup] 提示：elf-deps.py 没跑成功，不影响使用"
fi
