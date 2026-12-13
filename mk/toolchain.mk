# arm-none-eabi 工具链定位与 Cortex-A7 编译参数。
#
# 查找顺序：make TOOLCHAIN_ROOT=... / 环境变量 → local.mk → tools/gcc-arm-none-eabi（make setup 安装）→ PATH

TOOLCHAIN_ROOT ?= $(TOP)/tools/gcc-arm-none-eabi

ifeq ($(wildcard $(TOOLCHAIN_ROOT)/bin/arm-none-eabi-gcc*),)
  TOOLCHAIN_ROOT :=
endif

ifeq ($(TARGET_ARCH),riscv32)
  GCC_PREFIX := riscv64-unknown-elf-
else
  GCC_PREFIX := $(if $(TOOLCHAIN_ROOT),$(TOOLCHAIN_ROOT)/bin/arm-none-eabi-,arm-none-eabi-)
endif
CC      := $(GCC_PREFIX)gcc$(EXE)
CXX     := $(GCC_PREFIX)g++$(EXE)
OBJDUMP := $(GCC_PREFIX)objdump$(EXE)
OBJCOPY := $(GCC_PREFIX)objcopy$(EXE)
SIZE    := $(GCC_PREFIX)size$(EXE)
NM      := $(GCC_PREFIX)nm$(EXE)

# ---------------------------------------------------------------------------
# 目标参数。与 freertos_bw 的 cortex_a7.cmake 相比只有 -marm 换成 -mthumb。
#
# MFPU=neon        与产品固件一致（VFPv3 + NEON，不生成 vfma）
# MFPU=neon-vfpv4  Cortex-A7 的真实 FPU（VFPv4），会用上 vfma.f32 / q 寄存器
# -mfpu 决定 gcc 选中的 multilib（-mthumb / -marm 不影响），两个包里都带：
#   neon -> thumb/v7-a+simd/hard    neon-vfpv4 -> thumb/v7ve+simd/hard
# ---------------------------------------------------------------------------
ifeq ($(TARGET_ARCH),riscv32)
  PICOLIBC_DIR ?= /tmp/rv32_picolibc/usr/lib/picolibc/riscv64-unknown-elf
  ARCH_FLAGS := -march=rv32imafdc -mabi=ilp32d -isystem $(PICOLIBC_DIR)/include
  AS_ARCH_FLAGS := -march=rv32imafdc -mabi=ilp32d
else ifeq ($(TARGET_ARCH),cortex-m4)
  MFPU ?= fpv4-sp-d16
  ARCH_FLAGS := -mthumb -mcpu=cortex-m4 -mtune=cortex-m4 -mfpu=$(MFPU) -mfloat-abi=hard
  AS_ARCH_FLAGS := -mthumb -mcpu=cortex-m4 -mfpu=$(MFPU) -mfloat-abi=hard
else
  MFPU ?= neon
  ARCH_FLAGS := -mthumb -mcpu=cortex-a7 -mtune=cortex-a7 -mfpu=$(MFPU) -mfloat-abi=hard
  AS_ARCH_FLAGS := -mcpu=cortex-a7 -mfpu=$(MFPU)
endif
CSTD ?= gnu99
BENCH_STRESS ?= 0
RV32_ACE ?= 0
AMR_RV32_ACE_KERNEL ?= 1
AMR_RV32_ACE_INSN ?= 1
CFLAGS_EXTRA ?=

OPT ?= $(if $(filter debug,$(CONFIG)),-Og,-O2)
# 下面几个用 := 而不是 ?=：环境里带了别的 CFLAGS/LDFLAGS（比如 conda 的 x86 参数）时不能被带偏。
# 要加参数用 CFLAGS_EXTRA，要整体替换用命令行 make CFLAGS=...
# 板子和 FreeRTOS 的开关做成宏，C 和汇编都拿得到（定义见 mk/device.mk、mk/freertos.mk）：
#   DEVICE_QEMU_VIRT / DEVICE_U560  其中一个是 1
#   FREERTOS_ENABLE                 0 或 1
CFLAGS_COMMON := $(ARCH_FLAGS) $(if $(filter 1,$(BENCH_STRESS)),-DBENCH_STRESS=1,) $(if $(filter 1,$(RV32_ACE)),-DRV32_ACE=1,) $(DEVICE_CFLAGS) -DFREERTOS_ENABLE=$(FREERTOS_ENABLE) \
                 -std=$(CSTD) -g -Wall -Wno-unused-function \
                 -ffunction-sections -fdata-sections -MMD -MP
CFLAGS := $(CFLAGS_COMMON) $(OPT) $(CFLAGS_EXTRA)
ASFLAGS := $(AS_ARCH_FLAGS) -g -x assembler-with-cpp -MMD -MP \
           $(DEVICE_CFLAGS) -DFREERTOS_ENABLE=$(FREERTOS_ENABLE)
LDFLAGS := -nostartfiles -T $(LDSCRIPT) -Wl,-Map,$(BUILD)/$(TARGET).map -Wl,--gc-sections -Wl,--print-memory-usage

# newlib：nano 版 libc（产品固件同款）。nano 的 printf 默认不支持 %f，
# PRINTF_FLOAT=1 链接 _printf_float 把浮点格式化加回来。
ifeq ($(TARGET_ARCH),riscv32)
  LDFLAGS += -nostdlib -L$(PICOLIBC_DIR)/lib/rv32imafdc/ilp32d
  LIBS := $(PICOLIBC_DIR)/lib/rv32imafdc/ilp32d/crt0-semihost.o -Wl,--start-group -lc -lm -lsemihost -lgcc -Wl,--end-group
else
  SPECS ?= --specs=nano.specs --specs=nosys.specs
  PRINTF_FLOAT ?= 1
  LIBS := $(SPECS) -lm $(if $(filter-out 0,$(PRINTF_FLOAT)),-u _printf_float,)
endif

# ---------------------------------------------------------------------------
# 编译参数变了就整体重编。影响代码生成的变量做成一个指纹，存在 build/<CONFIG>/.flags 里；
# 指纹和上次不一样时，先把该配置目录下的产物清掉，避免新旧参数编出来的目标文件混在一个
# 镜像里（比如先 make，再不 clean 直接 make MFPU=neon-vfpv4：旧的 .o 不会重编，看起来
# 换了参数，其实镜像里还是旧代码）。BUILD_FLAGS 用 = 延后展开，后面才定义的变量
# （比如各模块 .mk 里的开关）也会算进指纹。比对在 Makefile 末尾、make 解析阶段执行：
# 放在目标的 order-only 前置里不行，make 进入目标时已经缓存了 .o 的时间戳。
BUILD_FLAGS = $(ARCH_FLAGS) $(OPT) $(CFLAGS_EXTRA) $(CSTD) $(PRINTF_FLOAT) $(ALG_PRESET) \
              $(AEC_IMPL) $(NS_IMPL) $(AGC_IMPL) $(AECM_NEON) $(SPEEX_FIXED) $(SPEEX_NEON) $(AMR_NEON) $(CMSIS_DSP) $(BENCH_STRESS) $(RV32_ACE) $(AMR_RV32_ACE_KERNEL) $(AMR_RV32_ACE_INSN) $(AMR_ENABLE_NB) $(AMR_ENABLE_WB)
BUILD_STAMP := $(BUILD)/.flags
# 指纹作为命令行参数传给 scripts/sync-flags.sh（$(shell) 里拿不到 make 导出的变量）。
# 去掉引号字符：引号会破坏传给 shell 的命令行。
BUILD_STAMP_ARG = $(subst ',,$(subst ",,$(BUILD_FLAGS)))

# 板子（mk/device.mk）和 FREERTOS_ENABLE（mk/freertos.mk）也进指纹：换了就整个重编。
BUILD_FLAGS += $(FREERTOS_ENABLE) $(DEVICE)
