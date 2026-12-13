# QEMU 定位与运行参数。
#
# 查找顺序：
#   ARM  : make QEMU_SYSTEM_ARM=... / 环境变量 → local.mk → tools/qemu（make setup 安装）→ PATH
#   RV32 : make QEMU_SYSTEM_RISCV32=... (或 CLI QEMU_SYSTEM_ARM=...) / 环境变量 → local.mk → PATH

ifeq ($(DEVICE),riscv32_d25f)
  QEMU_SYSTEM_RISCV32 ?= qemu-system-riscv32$(EXE)
  ifneq ($(origin QEMU_SYSTEM_ARM),command line)
    QEMU_SYSTEM_ARM := $(QEMU_SYSTEM_RISCV32)
  endif
  QEMU_MACHINE ?= virt
  QEMU_CPU ?= rv32
  QEMU_MEMORY ?= 64M
  QEMU_BIOS_FLAGS := -bios none
else
  QEMU_SYSTEM_ARM ?= $(TOP)/tools/qemu/bin/qemu-system-arm$(EXE)
  ifeq ($(wildcard $(QEMU_SYSTEM_ARM)),)
    QEMU_SYSTEM_ARM := qemu-system-arm$(EXE)
  endif
  ifeq ($(DEVICE),mps2_an386)
    QEMU_MACHINE ?= mps2-an386
    QEMU_CPU ?= cortex-m4
    QEMU_MEMORY ?=
  else
    QEMU_MACHINE ?= virt
    QEMU_CPU ?= cortex-a7
    QEMU_MEMORY ?= 64M
  endif
endif
QEMU_TIMEOUT ?= 20

# -nic none：virt 默认建一块 virtio 网卡，并要加载 share/ 里的 efi-virtio.rom（最小包里没带）。
#            本工程用不到网络，关掉最省事。
# semihosting：guest 用 SYS_EXIT 结束 QEMU，并用它读写宿主机文件（测试矢量）
QEMU_FLAGS ?= $(QEMU_BIOS_FLAGS) -nographic -monitor none -nic none -semihosting-config enable=on

QEMU := $(QEMU_SYSTEM_ARM) -M $(QEMU_MACHINE) -cpu $(QEMU_CPU) $(if $(QEMU_MEMORY),-m $(QEMU_MEMORY)) $(QEMU_FLAGS)
# run-qemu.sh 从环境变量读参数。用 make 的 export 传，不写在命令行里：
# 某些 make / sh 组合（msys2 的 make 配 Git Bash）会把 VAR=value cmd 形式的引号传坏。
export QEMU_SYSTEM_ARM QEMU_MACHINE QEMU_CPU QEMU_MEMORY QEMU_FLAGS QEMU_TIMEOUT RV32_ACE

# 用 bash 显式调用，不依赖 git 里记录的可执行位
QEMU_RUN := bash '$(TOP)/scripts/run-qemu.sh'
