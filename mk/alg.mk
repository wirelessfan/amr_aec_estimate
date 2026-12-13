# =============================================================================
# 3A 算法模块选择与按目录链接（AEC / Denoise / AGC）
#
# 用法示例：
#   make                                   # 默认 ALG_PRESET=speexdsp
#   make ALG_PRESET=webrtc                 # WebRTC AECM + NS + AGC
#   make ALG_PRESET=webrtc AECM_NEON=1     # 启用 WebRTC AECM ARMv7 NEON 内核
#   make ALG_PRESET=hybrid                 # SpeexDSP AEC + WebRTC NS + WebRTC AGC
#   make ALG_PRESET=none                   # 不链接任何 3A 算法（纯 AMR 基线）
#   make AEC_IMPL=speexdsp NS_IMPL=webrtc_ns AGC_IMPL=none
#   make ALG_PRESET=speexdsp SPEEX_FIXED=0 # SpeexDSP 浮点版（用于测 VFP/vfma）
# =============================================================================

ALG_PRESET ?= speexdsp

ifeq ($(ALG_PRESET),speexdsp)
  AEC_IMPL ?= speexdsp
  NS_IMPL  ?= speexdsp
  AGC_IMPL ?= speexdsp
else ifeq ($(ALG_PRESET),webrtc)
  AEC_IMPL ?= webrtc_aecm
  NS_IMPL  ?= webrtc_ns
  AGC_IMPL ?= webrtc_agc
else ifeq ($(ALG_PRESET),hybrid)
  AEC_IMPL ?= speexdsp
  NS_IMPL  ?= webrtc_ns
  AGC_IMPL ?= webrtc_agc
else ifeq ($(ALG_PRESET),none)
  AEC_IMPL ?= none
  NS_IMPL  ?= none
  AGC_IMPL ?= none
else
  $(error unknown ALG_PRESET=$(ALG_PRESET); expected speexdsp|webrtc|hybrid|none)
endif

SPEEX_FIXED ?= 0
SPEEX_NEON  ?= 0
AECM_NEON   ?= 0
CMSIS_DSP   ?= 0

ALG_ROOT  := $(SRC)/alg
ALG_BUILD := $(BUILD)/alg
ALG_CFLAGS := -I$(ALG_ROOT)
ALG_LINK_OBJS :=
ALG_DEPS :=

ifneq ($(AEC_IMPL),none)
  ALG_CFLAGS += -DALG_HAS_AEC
endif
ifneq ($(NS_IMPL),none)
  ALG_CFLAGS += -DALG_HAS_NS
endif
ifneq ($(AGC_IMPL),none)
  ALG_CFLAGS += -DALG_HAS_AGC
endif

# 第三方 3A 源码通用编译选项：纯 C99、裸机 MMU 关状态防非对齐访问异常、抑制上游警告
# Cortex-M4 仅有单精度硬件 FPU (fpv4-sp-d16)：开启 -fsingle-precision-constant，避免第三方浮点源码里
# 未加 f 后缀的常量（如 0.5 / 1e-10）隐式提升为 double 掉进软浮点库。
ALG_CM4_CFLAGS := $(if $(filter cortex-m4,$(TARGET_ARCH)),-fsingle-precision-constant,)
ifeq ($(TARGET_ARCH),cortex-m4)
  ifeq ($(AECM_NEON),1)
    $(error AECM_NEON=1 requires ARMv7 NEON and is not supported on Cortex-M4)
  endif
endif

ALG_3P_CFLAGS := $(ARCH_FLAGS) $(ALG_CM4_CFLAGS) $(OPT) $(CFLAGS_EXTRA) -fno-math-errno -std=c11 -Dstatic_assert=_Static_assert $(if $(filter riscv32 cortex-m4,$(TARGET_ARCH)),,-mno-unaligned-access) \
    -ffunction-sections -fdata-sections -MMD -MP -w -I$(ALG_ROOT)

# -----------------------------------------------------------------------------
# 1. SpeexDSP (src/alg/speexdsp)
# -----------------------------------------------------------------------------
SPEEX_NEEDED :=
SPEEX_DEFS := -DUSE_KISS_FFT -DEXPORT= $(if $(filter 1,$(RV32_ACE)),-DRV32_ACE=1 -I$(SRC)/alg,)
ifeq ($(SPEEX_FIXED),1)
  SPEEX_DEFS += -DFIXED_POINT
else
  SPEEX_DEFS += -DFLOATING_POINT
endif

SPEEX_DIR := $(ALG_ROOT)/speexdsp
SPEEX_INC := -I$(SPEEX_DIR)/include -I$(SPEEX_DIR)/libspeexdsp
SPEEX_SRCS :=

SPEEX_ASM_SRCS :=
ifeq ($(AEC_IMPL),speexdsp)
  SPEEX_NEEDED := 1
  SPEEX_DEFS += -DALG_SPEEX_AEC
  SPEEX_SRCS += $(SPEEX_DIR)/libspeexdsp/mdf.c
  ifeq ($(SPEEX_NEON),1)
    ifeq ($(TARGET_ARCH),cortex-m4)
      $(error SPEEX_NEON=1 requires ARMv7 NEON and is not supported on Cortex-M4)
    endif
    ifeq ($(SPEEX_FIXED),1)
      $(error SPEEX_NEON=1 is for floating-point SpeexDSP MDF; set SPEEX_FIXED=0)
    endif
    SPEEX_DEFS += -DSPEEX_USE_NEON
    SPEEX_ASM_SRCS += $(SPEEX_DIR)/libspeexdsp/mdf_neon.S $(SPEEX_DIR)/libspeexdsp/kiss_fft_neon.S
  endif
endif
ifeq ($(NS_IMPL),speexdsp)
  SPEEX_NEEDED := 1
  SPEEX_DEFS += -DALG_SPEEX_NS
endif
ifeq ($(AGC_IMPL),speexdsp)
  ifeq ($(SPEEX_FIXED),1)
    $(error AGC_IMPL=speexdsp is not supported with SPEEX_FIXED=1 (upstream SpeexDSP has no fixed-point AGC); use SPEEX_FIXED=0 or AGC_IMPL=webrtc_agc|none)
  endif
  SPEEX_NEEDED := 1
  SPEEX_DEFS += -DALG_SPEEX_AGC
endif

ifdef SPEEX_NEEDED
  ifneq ($(filter speexdsp,$(NS_IMPL) $(AGC_IMPL)),)
    SPEEX_SRCS += $(SPEEX_DIR)/libspeexdsp/preprocess.c \
                  $(SPEEX_DIR)/libspeexdsp/filterbank.c
  endif
  ifeq ($(CMSIS_DSP),1)
    ifneq ($(TARGET_ARCH),cortex-m4)
      $(error CMSIS_DSP=1 is intended for TARGET_ARCH=cortex-m4 (DEVICE=mps2_an386))
    endif
    CMSIS_DSP_DIR := $(ALG_ROOT)/cmsis_dsp
    SPEEX_DEFS += -DUSE_CMSIS_DSP -DARM_MATH_CM4 -DARM_MATH_LOOPUNROLL
SPEEX_INC  += -I$(CMSIS_DSP_DIR)/Include
    SPEEX_SRCS += $(SPEEX_DIR)/libspeexdsp/kiss_fft_cmsis.c
    CMSIS_DSP_SRCS := \
      $(CMSIS_DSP_DIR)/Source/TransformFunctions/arm_cfft_f32.c \
      $(CMSIS_DSP_DIR)/Source/TransformFunctions/arm_cfft_radix8_f32.c \
      $(CMSIS_DSP_DIR)/Source/TransformFunctions/arm_bitreversal2.c \
      $(CMSIS_DSP_DIR)/Source/CommonTables/arm_common_tables_f32_mini.c \
      $(CMSIS_DSP_DIR)/Source/CommonTables/arm_const_structs_f32_mini.c \
      $(CMSIS_DSP_DIR)/Source/BasicMathFunctions/arm_dot_prod_f32.c \
      $(CMSIS_DSP_DIR)/Source/ComplexMathFunctions/arm_cmplx_mag_squared_f32.c
    CMSIS_DSP_OBJS := $(patsubst $(CMSIS_DSP_DIR)/%.c,$(ALG_BUILD)/cmsis_dsp/%.o,$(CMSIS_DSP_SRCS))
    ALG_LINK_OBJS += $(CMSIS_DSP_OBJS)
    ALG_DEPS += $(CMSIS_DSP_OBJS:.o=.d)
  endif
  SPEEX_SRCS += $(SPEEX_DIR)/libspeexdsp/fftwrap.c \
                $(SPEEX_DIR)/libspeexdsp/kiss_fft.c \
                $(SPEEX_DIR)/libspeexdsp/kiss_fftr.c \
                $(SPEEX_DIR)/libspeexdsp/fft320_fast.c \
                $(SPEEX_DIR)/alg_speexdsp.c

  SPEEX_OBJS := $(patsubst $(SPEEX_DIR)/%.c,$(ALG_BUILD)/speexdsp/%.o,$(SPEEX_SRCS)) \
                $(patsubst $(SPEEX_DIR)/%.S,$(ALG_BUILD)/speexdsp/%.o,$(SPEEX_ASM_SRCS))
  SPEEX_LIB  := $(ALG_BUILD)/libalg_speexdsp.o
  ALG_LINK_OBJS += $(SPEEX_LIB)
  ALG_DEPS += $(SPEEX_OBJS:.o=.d)

$(ALG_BUILD)/speexdsp/%.o: $(SPEEX_DIR)/%.c | toolcheck
	@echo "  CC(3a)  $<"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ALG_3P_CFLAGS) $(SPEEX_INC) $(SPEEX_DEFS) -c $< -o $@

$(ALG_BUILD)/speexdsp/%.o: $(SPEEX_DIR)/%.S | toolcheck
	@echo "  AS(3a)  $<"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ASFLAGS) -c $< -o $@

ifeq ($(CMSIS_DSP),1)
$(ALG_BUILD)/cmsis_dsp/%.o: $(ALG_ROOT)/cmsis_dsp/%.c | toolcheck
	@echo "  CC(dsp) $<"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ALG_3P_CFLAGS) -DARM_MATH_CM4 -DARM_MATH_LOOPUNROLL -I$(ALG_ROOT)/cmsis_dsp/Include -c $< -o $@
endif

$(SPEEX_LIB): $(SPEEX_OBJS) | toolcheck
	@echo "  LD(3a)  $@"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ARCH_FLAGS) -nostdlib -r $^ -o $@
endif

# -----------------------------------------------------------------------------
# 2. WebRTC AECM (src/alg/webrtc_aecm)
# -----------------------------------------------------------------------------
ifeq ($(AEC_IMPL),webrtc_aecm)
  AECM_DIR := $(ALG_ROOT)/webrtc_aecm
  AECM_DEFS :=
  AECM_SRCS := \
      $(AECM_DIR)/aecm_core.c \
      $(AECM_DIR)/aecm_core_c.c \
      $(AECM_DIR)/complex_fft.c \
      $(AECM_DIR)/delay_estimator.c \
      $(AECM_DIR)/delay_estimator_wrapper.c \
      $(AECM_DIR)/echo_control_mobile.c \
      $(AECM_DIR)/real_fft.c \
      $(AECM_DIR)/ring_buffer.c \
      $(AECM_DIR)/signal_processing_library.c \
      $(AECM_DIR)/alg_webrtc_aecm.c

  ifeq ($(AECM_NEON),1)
    AECM_DEFS += -DWEBRTC_HAS_NEON
    AECM_SRCS += $(AECM_DIR)/aecm_core_neon.c
  endif

  AECM_OBJS := $(patsubst $(AECM_DIR)/%.c,$(ALG_BUILD)/webrtc_aecm/%.o,$(AECM_SRCS))
  AECM_LIB  := $(ALG_BUILD)/libalg_webrtc_aecm.o
  ALG_LINK_OBJS += $(AECM_LIB)
  ALG_DEPS += $(AECM_OBJS:.o=.d)

$(ALG_BUILD)/webrtc_aecm/%.o: $(AECM_DIR)/%.c | toolcheck
	@echo "  CC(3a)  $<"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ALG_3P_CFLAGS) -I$(AECM_DIR) $(AECM_DEFS) -c $< -o $@

$(AECM_LIB): $(AECM_OBJS) | toolcheck
	@echo "  LD(3a)  $@"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ARCH_FLAGS) -nostdlib -r $^ -o $@
endif

# -----------------------------------------------------------------------------
# 3. WebRTC NS (src/alg/webrtc_ns)
# -----------------------------------------------------------------------------
ifeq ($(NS_IMPL),webrtc_ns)
  WNS_DIR := $(ALG_ROOT)/webrtc_ns
  WNS_SRCS := $(WNS_DIR)/noise_suppression.c $(WNS_DIR)/alg_webrtc_ns.c
  WNS_OBJS := $(patsubst $(WNS_DIR)/%.c,$(ALG_BUILD)/webrtc_ns/%.o,$(WNS_SRCS))
  WNS_LIB  := $(ALG_BUILD)/libalg_webrtc_ns.o
  ALG_LINK_OBJS += $(WNS_LIB)
  ALG_DEPS += $(WNS_OBJS:.o=.d)

$(ALG_BUILD)/webrtc_ns/%.o: $(WNS_DIR)/%.c | toolcheck
	@echo "  CC(3a)  $<"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ALG_3P_CFLAGS) -I$(WNS_DIR) -c $< -o $@

$(WNS_LIB): $(WNS_OBJS) | toolcheck
	@echo "  LD(3a)  $@"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ARCH_FLAGS) -nostdlib -r $^ -o $@
endif

# -----------------------------------------------------------------------------
# 4. WebRTC Legacy AGC (src/alg/webrtc_agc)
# -----------------------------------------------------------------------------
ifeq ($(AGC_IMPL),webrtc_agc)
  WAGC_DIR := $(ALG_ROOT)/webrtc_agc
  WAGC_SRCS := $(WAGC_DIR)/agc.c $(WAGC_DIR)/alg_webrtc_agc.c
  WAGC_OBJS := $(patsubst $(WAGC_DIR)/%.c,$(ALG_BUILD)/webrtc_agc/%.o,$(WAGC_SRCS))
  WAGC_LIB  := $(ALG_BUILD)/libalg_webrtc_agc.o
  ALG_LINK_OBJS += $(WAGC_LIB)
  ALG_DEPS += $(WAGC_OBJS:.o=.d)

$(ALG_BUILD)/webrtc_agc/%.o: $(WAGC_DIR)/%.c | toolcheck
	@echo "  CC(3a)  $<"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ALG_3P_CFLAGS) -I$(WAGC_DIR) -c $< -o $@

$(WAGC_LIB): $(WAGC_OBJS) | toolcheck
	@echo "  LD(3a)  $@"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ARCH_FLAGS) -nostdlib -r $^ -o $@
endif
