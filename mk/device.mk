# ---------------------------------------------------------------------------
# 目标板，由 DEVICE 选择（命令行、环境变量或 local.mk）：
#
#   make DEVICE=qemu_virt   默认。QEMU 自家的 virt 机（-M virt -cpu cortex-a7）。中断控制器
#                           是 QEMU 的 GICv2 模型（设备树里叫 arm,cortex-a15-gic），256 级
#                           优先级，CPU 接口在分发器 + 0x10000。
#   make DEVICE=u560        产品芯片 U560（Cortex-A7 + GIC-400，32 级优先级，CPU 接口在
#                           分发器 + 0x1000）。FreeRTOS 和 GIC 的配置已经按产品写好，但启动
#                           代码、链接脚本、串口还没从 freertos_bw 移过来，暂时编不了，
#                           见下面的 error。
#
# 代码里用宏区分：DEVICE_<名字>=1，C 和汇编都拿得到（加在 mk/toolchain.mk 的公共参数里）。
#     #if DEVICE_QEMU_VIRT ... #elif DEVICE_U560 ... #else #error
# 整块都不一样的文件（启动代码、链接脚本）不写宏，在这里按 DEVICE 挑文件。
# DEVICE 在编译参数指纹里（mk/toolchain.mk），换了板子会整体重编。
#
# 这个文件在 local.mk 之后、mk/toolchain.mk 之前被 include。
# ---------------------------------------------------------------------------

DEVICE ?= qemu_virt

ifeq ($(DEVICE),qemu_virt)
  TARGET_ARCH := cortex-a7
  DEVICE_CFLAGS := -DDEVICE_QEMU_VIRT=1
  LDSCRIPT := $(TOP)/ld/qemu-virt-ca7.ld
  STARTUP_ASM := $(SRC)/startup.S
else ifeq ($(DEVICE),mps2_an386)
  TARGET_ARCH := cortex-m4
  DEVICE_CFLAGS := -DDEVICE_MPS2_AN386=1
  LDSCRIPT := $(TOP)/ld/mps2-an386-cm4.ld
  STARTUP_ASM := $(SRC)/startup_cm4.S
else ifeq ($(DEVICE),riscv32_d25f)
  TARGET_ARCH := riscv32
  DEVICE_CFLAGS := -DDEVICE_RISCV32_D25F=1
  LDSCRIPT := $(TOP)/ld/qemu-virt-rv32.ld
  STARTUP_ASM :=
else ifeq ($(DEVICE),u560)
  TARGET_ARCH := cortex-a7
  DEVICE_CFLAGS := -DDEVICE_U560=1
  LDSCRIPT := $(TOP)/ld/u560-ca7.ld
  STARTUP_ASM := $(SRC)/startup_u560.S

  # TODO(U560)：从 freertos_bw 移过来下面这些，放成上面两个文件，这行检查就自然通过了。
  #   启动代码    Projects/t4mod/common/main_entry/cstartup.s（向量表、各模式栈、SystemInit）
  #   链接脚本    U560 的内存布局（产品 recovery 的 lds）
  #   串口/文件   src/console.c、src/syscalls.c 现在是 QEMU 的 PL011 + semihosting，要换成板上的
  #   退出        现在靠 semihosting SYS_EXIT 带 QEMU 退出码，板上要换成别的方式
  # 两个文件都齐了才往下编（现在都还没有）
  ifneq ($(sort $(wildcard $(LDSCRIPT) $(STARTUP_ASM))),$(sort $(LDSCRIPT) $(STARTUP_ASM)))
    $(error DEVICE=u560 is not ported yet: need ld/u560-ca7.ld and src/startup_u560.S (see mk/device.mk))
  endif
else
  $(error DEVICE must be qemu_virt, mps2_an386, riscv32_d25f, or u560)
endif
