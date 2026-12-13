# =============================================================================
# amr_aec_estimate
# Cortex-A7（Thumb-2 + VFP/NEON）上 AMR-WB + AEC 的方案与消耗评估。
#
#   make setup     拉取工具链和 qemu-system-arm 到 tools/（每台机器一次）
#   make           编译 build/<CONFIG>/amr_aec.elf（CONFIG 默认 release）
#   make run       QEMU 里运行，guest 退出码作为 make 的退出码
#   make disasm    完整反汇编 build/<CONFIG>/amr_aec.lst
#   make audit     反汇编审计：Thumb/ARM 状态、NEON/VFP 指令数、软浮点调用
#   make size      各段大小
#   make check     build + run + audit
#   make gdb       QEMU 带 gdbstub 停在入口，另开终端用 gdb 连 localhost:1234
#   make clean
#
# 常用变量（命令行或环境变量覆盖，也可以写进不入库的 local.mk）：
#   TOOLCHAIN_ROOT    arm-none-eabi 工具链根目录（默认 tools/gcc-arm-none-eabi，其次 PATH）
#   QEMU_SYSTEM_ARM   qemu-system-arm 路径（默认 tools/qemu/bin/，其次 PATH）
#   MFPU              neon（默认，与 freertos_bw 一致）| neon-vfpv4（A7 的真实 FPU，会生成 vfma）
#   CONFIG            release（-O2，默认）| debug（-Og）
#   OPT               覆盖优化级别，例如 make OPT=-Os
#   DEVICE            qemu_virt（默认，QEMU virt 机）| u560（产品芯片，待适配），见 mk/device.mk
#                      代码里用宏 DEVICE_QEMU_VIRT / DEVICE_U560 区分
#   FREERTOS_ENABLE   0（默认，裸机）| 1（起 FreeRTOS 调度器，测试在任务里跑，见 mk/freertos.mk）
#                      改了 MFPU / OPT / 模块开关再 make 会自动整体重编，不用先 make clean（见 mk/toolchain.mk）
#   V=1               打印完整命令
# =============================================================================

CONFIG ?= release
TARGET ?= amr_aec

TOP := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
BUILD := $(TOP)/build/$(CONFIG)
SRC := $(TOP)/src

EXE :=
ifeq ($(OS),Windows_NT)
  EXE := .exe
endif

# local.mk 是本机覆盖（不入库），先读，后面 ?= 的变量以它为准。
# 板子（DEVICE）和 FREERTOS_ENABLE 的默认值要在 local.mk 之后才定，所以这两个 .mk 也放在这里。
-include $(TOP)/local.mk
include $(TOP)/mk/device.mk
include $(TOP)/mk/freertos.mk
include $(TOP)/mk/toolchain.mk
include $(TOP)/mk/qemu.mk
include $(TOP)/mk/amr.mk
include $(TOP)/mk/alg.mk

Q := @
ifeq ($(V),1)
  Q :=
endif

# 能用的 python（审计脚本用）。Windows 上 python/python3 可能是应用商店的占位程序，所以实际跑一下再认。
PYTHON ?= $(shell for p in python3 python py; do if $$p -c 'import sys; sys.exit(sys.version_info < (3, 6))' >/dev/null 2>&1; then echo $$p; break; fi; done)

# src/ 顶层和一级子目录（alg/ amr/ utils/ test/ ...）下的 .c 都会编进来。
# 对象文件保留 src/ 之后的相对路径，不同子目录下的同名 .c 不会冲突。
# src/freertos/ 例外：FREERTOS_ENABLE=1 时才编，源文件清单在 mk/freertos.mk。
C_SRCS := $(filter-out $(SRC)/freertos/%,$(wildcard $(SRC)/*.c) $(wildcard $(SRC)/*/*.c)) $(FREERTOS_C_SRCS)
ASM_SRCS := $(STARTUP_ASM) $(FREERTOS_S_SRCS)
OBJS := $(patsubst $(SRC)/%,$(BUILD)/%,$(C_SRCS:.c=.o) $(ASM_SRCS:.S=.o))
DEPS := $(OBJS:.o=.d) $(AMR_DEPS) $(ALG_DEPS)

CFLAGS += $(AMR_PUBLIC_INC) $(AMR_CFLAGS) $(ALG_CFLAGS) -I$(SRC)/test

ELF := $(BUILD)/$(TARGET).elf
BIN := $(BUILD)/$(TARGET).bin
LST := $(BUILD)/$(TARGET).lst

# semihosting 文件读写自检：make 生成一个内容已知的文件，guest 用标准 stdio 读回来比对。
# 用相对路径，QEMU 的当前目录是仓库根目录（make 在哪里运行，cwd 就是哪里）。
SELFTEST_REL := build/$(CONFIG)/selftest.txt
SELFTEST_TXT := $(TOP)/$(SELFTEST_REL)
SELFTEST_TEXT := amr_aec-semihosting-selftest-0123456789
CFLAGS += -DSELFTEST_FILE='"$(SELFTEST_REL)"' -DSELFTEST_TEXT='"$(SELFTEST_TEXT)"'

.DEFAULT_GOAL := all
.PHONY: all run disasm audit audit-isolation size check gdb setup dist clean help toolcheck

all: $(ELF) $(BIN)

# 注意：recipe 里只写 ASCII。native 的 mingw32-make 在中文 Windows 上会把命令行里的
# UTF-8 中文转坏（引号不配对）；中文说明放在注释和脚本内部。

# 编译类目标的前置检查：工具链不在时给出明确提示，而不是 shell 的 "command not found"
toolcheck:
	@$(CC) --version >/dev/null 2>&1 || { echo "error: arm-none-eabi-gcc not found at $(CC). Run 'make setup' first, or set TOOLCHAIN_ROOT=<dir>."; exit 1; }

$(BUILD):
	$(Q)mkdir -p $@

$(BUILD)/%.o: $(SRC)/%.c | toolcheck
	@echo "  CC      $<"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: $(SRC)/%.S | toolcheck
	@echo "  AS      $<"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ASFLAGS) -c $< -o $@

$(ELF): $(OBJS) $(AMR_LINK_OBJS) $(ALG_LINK_OBJS) $(LDSCRIPT) | toolcheck
	@echo "  LD      $@"
	$(Q)$(CC) $(ARCH_FLAGS) $(OBJS) $(AMR_LINK_OBJS) $(ALG_LINK_OBJS) $(LDFLAGS) $(LIBS) -o $@
	$(Q)$(SIZE) $@

$(BIN): $(ELF) | toolcheck
	@echo "  OBJCOPY $@"
	$(Q)$(OBJCOPY) -O binary $< $@

$(LST): $(ELF) | toolcheck
	@echo "  OBJDUMP $@"
	$(Q)$(OBJDUMP) -d -S $< > $@

$(SELFTEST_TXT): $(TOP)/Makefile | $(BUILD)
	@echo '  GEN     $@'
	@printf '%s\n' '$(SELFTEST_TEXT)' > $@

run: $(ELF) $(SELFTEST_TXT)
	@$(QEMU_RUN) $<

# 审计发现软浮点调用或非 Thumb 函数时退出码非 0
AUDIT_FLAGS := $(if $(filter cortex-m4,$(TARGET_ARCH)),--allow-soft-double,)

audit: $(ELF)
	@if [ -z "$(PYTHON)" ]; then echo "error: python 3.6+ not found"; exit 1; fi
	@$(PYTHON) $(TOP)/scripts/audit-disasm.py $(AUDIT_FLAGS) --objdump "$(OBJDUMP)" --nm "$(NM)" $<

# 非语音模块零 VFP/NEON 隔离审计（覆盖内核、BSP、桩代码，防 -O3 自动向量化泄漏）
NO_FPU_OBJS := $(BUILD)/console.o $(BUILD)/semihost.o $(BUILD)/syscalls.o
ifeq ($(FREERTOS_ENABLE),1)
NO_FPU_OBJS += $(BUILD)/freertos/bsp_gic.o $(BUILD)/freertos/freertos_hooks.o \
               $(BUILD)/freertos/kernel/tasks.o $(BUILD)/freertos/kernel/queue.o \
               $(BUILD)/freertos/kernel/list.o $(BUILD)/freertos/kernel/timers.o \
               $(BUILD)/freertos/kernel/event_groups.o $(BUILD)/freertos/kernel/stream_buffer.o \
               $(BUILD)/freertos/kernel/portable/MemMang/heap_4.o \
               $(BUILD)/freertos/kernel/portable/GCC/ARM_CA7/port.o
endif

# 强制非语音目标文件仅用通用寄存器（禁止 -O2 memset/memcpy 展开或 -O3 自动向量化生成 NEON），
# 同时保留与 -mfloat-abi=hard -mfpu=neon 完全一致的 ELF EABI 链接属性。
ifneq ($(TARGET_ARCH),riscv32)
$(NO_FPU_OBJS): CFLAGS += -mgeneral-regs-only
endif

audit-isolation: $(NO_FPU_OBJS)
	@if [ -z "$(PYTHON)" ]; then echo "error: python 3.6+ not found"; exit 1; fi
	@$(PYTHON) $(TOP)/scripts/audit-disasm.py --no-fpu --objdump "$(OBJDUMP)" $(NO_FPU_OBJS)

disasm: $(LST)
	@echo "disassembly: $(LST)"

size: $(ELF)
	@$(SIZE) -A $<

check: all run audit audit-isolation

gdb: $(ELF)
	@echo "in another terminal: arm-none-eabi-gdb $(ELF) -ex 'target remote localhost:1234'"
	$(Q)$(QEMU_SYSTEM_ARM) -M $(QEMU_MACHINE) -cpu $(QEMU_CPU) -m $(QEMU_MEMORY) $(QEMU_FLAGS) \
	    -S -gdb tcp::1234 -kernel $<

# packages/ 里随仓库带了 Linux 最小包；没有的包从 GitHub Releases 下载。
# TOOLS_PKG_DIR=<目录> 时优先用该目录下已有的最小包（比如 Windows 包在 dist/）
export TOOLS_PKG_DIR
setup:
	@bash $(TOP)/scripts/setup-tools.sh

# 维护用：从四个官方包重新生成 dist/（见 scripts/pack-tools.py）
dist:
	$(PYTHON) $(TOP)/scripts/pack-tools.py all $(DIST_SRC) $(TOP)/dist

clean:
	$(Q)rm -rf $(TOP)/build

help:
	@echo "targets: setup / all / run / audit / audit-isolation / disasm / size / check / gdb / clean"
	@echo "variables: CONFIG=release|debug  OPT=-O2|-Os|-O3  MFPU=neon|neon-vfpv4  AMR_ENABLE_NB=1|0 AMR_ENABLE_WB=1|0  ALG_PRESET=speexdsp|webrtc|hybrid|none  AEC_IMPL=... NS_IMPL=... AGC_IMPL=...  SPEEX_FIXED=1|0  AECM_NEON=0|1  V=1"

-include $(DEPS)

# 放在最后：等各模块 .mk 里的开关变量都定义完，再比对编译参数指纹（见 mk/toolchain.mk）。
# make -n 和只做 clean / help 时不比对。
ifeq ($(filter n,$(MAKEFLAGS))$(filter clean help,$(MAKECMDGOALS)),)
  _stamp_msg := $(shell bash $(TOP)/scripts/sync-flags.sh $(BUILD_STAMP) '$(BUILD_STAMP_ARG)')
  ifneq ($(_stamp_msg),)
    $(info $(_stamp_msg))
  endif
endif
