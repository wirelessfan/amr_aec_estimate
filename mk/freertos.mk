# ---------------------------------------------------------------------------
# FreeRTOS，由 FREERTOS_ENABLE 控制。
#
#   make FREERTOS_ENABLE=1 check    起调度器：原有的测试在任务里跑（src/freertos/freertos_app.c）
#   make check                      默认 0：不编 FreeRTOS，行为与以前完全一样
#
# 内核和 GCC/ARM_CA7 端口来自 freertos_bw（Platform/Os/FreeRTOS/Source，V10.3.1），
# 放在 src/freertos/kernel/，原样不改。板级部分在 src/freertos/ 下：
#   FreeRTOSConfig.h  配置（以产品 t4mod 的为准；和板子有关的几项按 DEVICE 分开）
#   bsp_gic.c/.h      GIC 驱动（产品的，只有基地址按 DEVICE 分开）
#   freertos_hooks.c  tick 中断、IRQ 分发、断言和钩子
#   portASM_wrap.S    端口汇编的壳文件，让它走现有的 %.S 规则
#
# 这个文件在 local.mk 和 mk/toolchain.mk 之间被 include：FREERTOS_ENABLE 的默认值要在
# local.mk 之后定，-DFREERTOS_ENABLE=... 在 toolchain.mk 里加进公共参数。下面用到的
# BUILD 要到 Makefile 里才定义，所以变量都用 = 延后展开。
# ---------------------------------------------------------------------------

FREERTOS_ENABLE ?= 0

ifneq ($(filter-out 0 1,$(FREERTOS_ENABLE)),)
  $(error FREERTOS_ENABLE must be 0 or 1)
endif

FREERTOS_ROOT := $(TOP)/src/freertos
FREERTOS_KERNEL := $(FREERTOS_ROOT)/kernel

FREERTOS_C_SRCS :=
FREERTOS_S_SRCS :=

ifeq ($(FREERTOS_ENABLE),1)
  ifeq ($(TARGET_ARCH),cortex-m4)
    $(error FREERTOS_ENABLE=1 is currently ported for Cortex-A7 only; Cortex-M4 (ARM_CM4F) port not added yet)
  endif
  # 内核 + 堆（heap_4）+ 端口。src/freertos/ 顶层的 .c 是板级代码；
  # kernel/ 下的源文件只列这里用到的，所以 Makefile 里的通配符不用进子目录
  FREERTOS_C_SRCS = $(wildcard $(FREERTOS_ROOT)/*.c) \
                    $(addprefix $(FREERTOS_KERNEL)/,tasks.c queue.c list.c timers.c \
                       event_groups.c stream_buffer.c portable/MemMang/heap_4.c \
                       portable/GCC/ARM_CA7/port.c)
  FREERTOS_S_SRCS = $(FREERTOS_ROOT)/portASM_wrap.S

  # 只有 src/freertos/ 下的目标文件要找 FreeRTOS 的头文件。这个文件被包含时 OBJS 还没定义，
  # 所以写成模式专属变量，make 在编的时候再匹配
  FREERTOS_CFLAGS := -I$(FREERTOS_ROOT) -I$(FREERTOS_KERNEL)/include \
                     -I$(FREERTOS_KERNEL)/portable/GCC/ARM_CA7
  $(BUILD)/freertos/%.o: CFLAGS += $(FREERTOS_CFLAGS)
  $(BUILD)/test/test_voice_rtos.o: CFLAGS += $(FREERTOS_CFLAGS)
endif
