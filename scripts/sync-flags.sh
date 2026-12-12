#!/usr/bin/env bash
# 把当前的编译参数指纹存到 build/<CONFIG>/.flags；和上次不一样就清空该目录，让 make 整体重编。
# 由 Makefile 末尾在解析阶段调用：sync-flags.sh <指纹文件> '<指纹>'
# 指纹是 mk/toolchain.mk 的 BUILD_FLAGS，作为参数传进来（$(shell) 里拿不到 make 导出的变量）。
set -u

stamp=$1
new=${2:-}
dir=$(dirname "$stamp")

mkdir -p "$dir"
if [ -f "$stamp" ]; then
    old=$(cat "$stamp")
    if [ "$old" != "$new" ]; then
        echo "  CLEAN   build flags changed"
        rm -rf "$dir"/*
    fi
fi
printf '%s' "$new" > "$stamp"
