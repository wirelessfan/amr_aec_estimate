#!/usr/bin/env bash
# 在 QEMU 里运行一个 ELF，并把 guest 的退出码透传出来。
#
#   run-qemu.sh <elf> [额外的 qemu 参数...]
#
# 环境变量（Makefile 会设好）：
#   QEMU_SYSTEM_ARM  qemu-system-arm / qemu-system-riscv32 路径
#   QEMU_MACHINE     默认 virt
#   QEMU_CPU         默认 cortex-a7
#   QEMU_MEMORY      默认 64M
#   QEMU_FLAGS       默认 -nographic -monitor none -nic none -semihosting-config enable=on
#   QEMU_TIMEOUT     默认 20 秒
#   RV32_ACE         1 时前置校验 QEMU 二进制是否含 Andes ACE 补丁（防 stock QEMU 报 SIGILL）
#
# guest 结束时打印一行 "EXITCODE=<n>" 再调 semihosting SYS_EXIT。32 位 semihosting
# 不保证把退出码透传给 QEMU 进程，所以这里以 guest 打印的那一行为准。
set -u

cd "$(dirname "$0")/.."

if [ $# -lt 1 ]; then
    echo "用法：run-qemu.sh <elf> [额外的 qemu 参数...]" >&2
    exit 2
fi
ELF=$1
shift

: "${QEMU_SYSTEM_ARM:=qemu-system-arm}"
: "${QEMU_MACHINE:=virt}"
: "${QEMU_CPU:=cortex-a7}"
: "${RV32_ACE:=0}"
MEM_ARGS=()
if [ -n "${QEMU_MEMORY-}" ]; then
    MEM_ARGS=(-m "$QEMU_MEMORY")
fi
: "${QEMU_FLAGS:=-nographic -monitor none -nic none -semihosting-config enable=on}"
: "${QEMU_TIMEOUT:=20}"

# P0-2 前置校验：RV32_ACE=1 镜像包含 custom-0/custom-1 自定义指令，不能在 stock QEMU 上运行。
if [ "$RV32_ACE" = "1" ]; then
    QEMU_BIN_PATH=$(command -v "$QEMU_SYSTEM_ARM" 2>/dev/null || true)
    if [ -z "$QEMU_BIN_PATH" ] || [ ! -f "$QEMU_BIN_PATH" ]; then
        echo "== FAIL: RV32_ACE=1 requires a patched qemu-system-riscv32, but '$QEMU_SYSTEM_ARM' was not found." >&2
        echo "         Apply patches/qemu-andes-ace/ and pass QEMU_SYSTEM_RISCV32=<path/to/qemu-system-riscv32>." >&2
        exit 2
    fi
    if ! grep -a -q "ace_extra_cyc" "$QEMU_BIN_PATH" 2>/dev/null; then
        echo "== FAIL: RV32_ACE=1 requires a QEMU binary patched with Andes ACE (patches/qemu-andes-ace/)," >&2
        echo "         but '$QEMU_BIN_PATH' does not contain ACE support (missing CSR 'ace_extra_cyc')." >&2
        echo "         Running on stock QEMU would trap with illegal instruction (SIGILL)." >&2
        echo "         Pass QEMU_SYSTEM_RISCV32=<path/to/patched/qemu-system-riscv32> to run." >&2
        exit 2
    fi
fi

OUT=$(mktemp)
trap 'rm -f "$OUT"' EXIT

timeout "$QEMU_TIMEOUT" "$QEMU_SYSTEM_ARM" \
    -M "$QEMU_MACHINE" -cpu "$QEMU_CPU" "${MEM_ARGS[@]}" \
    -kernel "$ELF" $QEMU_FLAGS "$@" >"$OUT" 2>&1 </dev/null
QEMU_RC=$?

cat "$OUT"

CODE=$(sed -n 's/^.*EXITCODE=\([0-9]\{1,3\}\).*/\1/p' "$OUT" | tail -n 1)
if [ -n "$CODE" ]; then
    if [ "$CODE" -eq 0 ]; then
        echo "== PASS（guest 退出码 0）"
    else
        echo "== FAIL（guest 退出码 $CODE）"
    fi
    exit "$CODE"
fi

if [ "$QEMU_RC" -eq 124 ] || [ "$QEMU_RC" -eq 137 ]; then
    echo "== FAIL：QEMU 跑了 ${QEMU_TIMEOUT}s 没退出（guest 挂死，或没调 exit）"
    exit 124
fi
echo "== FAIL：QEMU 自身退出码 $QEMU_RC"
exit "$QEMU_RC"
