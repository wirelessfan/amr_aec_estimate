# =============================================================================
# AMR-NB (opencore-amr) & AMR-WB (vo-amrwbenc + opencore-amr) build rules
#
# All three codecs are compiled as pure C (no C++ runtime required) and
# partially linked with objcopy --keep-global-symbols so internal helper
# symbols (Residu, Syn_filt, isp_az, etc.) never collide across codecs.
# =============================================================================

# Codec selection (supports NB-only, WB-only, or both coexisting):
#   AMR_ENABLE_NB = 1 (default) | 0
#   AMR_ENABLE_WB = 1 (default) | 0
AMR_ENABLE_NB ?= 1
AMR_ENABLE_WB ?= 1
AMR_NEON      ?= 0

ifeq ($(AMR_NEON),1)
  ifeq ($(TARGET_ARCH),cortex-m4)
    $(error AMR_NEON=1 requires ARMv7 NEON; not supported on cortex-m4)
  endif
endif

AMR_CFLAGS := -DAMR_ENABLE_NB=$(AMR_ENABLE_NB) -DAMR_ENABLE_WB=$(AMR_ENABLE_WB)

OC_ROOT := $(SRC)/amr/opencore-amr
OC_AMR  := $(OC_ROOT)/opencore/codecs_v2/audio/gsm_amr
VO_ROOT := $(SRC)/amr/vo-amrwbenc

AMR_PUBLIC_INC := \
    -I$(OC_ROOT)/amrnb \
    -I$(OC_ROOT)/amrwb \
    -I$(VO_ROOT)

AMRNB_INC := \
    -I$(OC_ROOT)/oscl \
    -I$(OC_AMR)/amr_nb/dec/src \
    -I$(OC_AMR)/amr_nb/common/include \
    -I$(OC_AMR)/amr_nb/dec/include \
    -I$(OC_AMR)/common/dec/include \
    -I$(OC_AMR)/amr_nb/enc/src

AMRWB_DEC_INC := \
    -I$(OC_ROOT)/oscl \
    -I$(OC_AMR)/amr_wb/dec/src \
    -I$(OC_AMR)/amr_wb/dec/include \
    -I$(OC_AMR)/common/dec/include

AMRWB_ENC_INC := \
    -I$(VO_ROOT)/amrwbenc/inc \
    -I$(VO_ROOT)/common/include

# Pure C compile flags for upstream codecs (disable noisy upstream warnings)
AMR_CM4_DSP_EN  := $(if $(filter 1,$(CMSIS_DSP)),$(if $(filter cortex-m4,$(TARGET_ARCH)),1,),)
AMR_RV32_ACE_EN := $(if $(filter 1,$(RV32_ACE)),$(if $(filter riscv32,$(TARGET_ARCH)),$(if $(filter 1,$(AMR_RV32_ACE_KERNEL)),1,),),)
AMR_C_FLAGS := $(if $(filter cortex-m4 riscv32,$(TARGET_ARCH)),,-mno-unaligned-access) $(ARCH_FLAGS) -std=c99 -g -w -ffunction-sections -fdata-sections -MMD -MP $(OPT) $(CFLAGS_EXTRA) $(if $(filter 1,$(AMR_NEON)),-DAMR_NEON=1,) $(if $(AMR_CM4_DSP_EN),-DAMR_CM4_DSP=1,) $(if $(AMR_RV32_ACE_EN),-DAMR_RV32_ACE=1 -DAMR_RV32_ACE_INSN=$(AMR_RV32_ACE_INSN) -DRV32_ACE=1 -I$(SRC)/alg,)

AMRNB_SRCS := \
    $(SRC)/amr/opencore-amr/amrnb/wrapper.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/add.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/az_lsp.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/bitno_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/bitreorder_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/c2_9pf_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/div_s.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/extract_h.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/extract_l.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/gains_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/gc_pred.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/get_const_tbls.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/gmed_n.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/gray_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/grid_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/int_lpc.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/inv_sqrt.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/inv_sqrt_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/l_deposit_h.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/l_deposit_l.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/l_shr_r.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/log2.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/log2_norm.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/log2_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/lsfwt.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/lsp.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/lsp_az.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/lsp_lsf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/lsp_lsf_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/lsp_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/mult_r.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/negate.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/norm_l.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/norm_s.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/overflow_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/ph_disp_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/pow2.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/pow2_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/pred_lt.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/q_plsf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/q_plsf_3.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/q_plsf_3_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/q_plsf_5.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/q_plsf_5_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/qua_gain_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/reorder.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/residu.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/round.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/set_zero.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/shr.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/shr_r.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/sqrt_l.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/sqrt_l_tbl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/sub.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/syn_filt.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/weight_a.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/common/src/window_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/a_refl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/agc.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/amrdecode.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/b_cn_cod.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/bgnscd.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/c_g_aver.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d1035pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d2_11pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d2_9pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d3_14pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d4_17pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d8_31pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d_gain_c.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d_gain_p.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d_plsf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d_plsf_3.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/d_plsf_5.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/dec_amr.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/dec_gain.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/dec_input_format_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/dec_lag3.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/dec_lag6.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/dtx_dec.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/ec_gains.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/ex_ctrl.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/if2_to_ets.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/int_lsf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/lsp_avg.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/ph_disp.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/post_pro.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/preemph.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/pstfilt.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/qgain475_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/sp_dec.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/dec/src/wmf_to_ets.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/amrencode.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/autocorr.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/c1035pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/c2_11pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/c2_9pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/c3_14pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/c4_17pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/c8_31pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/calc_cor.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/calc_en.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/cbsearch.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/cl_ltp.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/cod_amr.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/convolve.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/cor_h.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/cor_h_x.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/cor_h_x2.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/corrwght_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/div_32.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/dtx_enc.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/enc_lag3.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/enc_lag6.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/enc_output_format_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/ets_to_if2.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/ets_to_wmf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/g_adapt.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/g_code.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/g_pitch.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/gain_q.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/hp_max.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/inter_36.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/inter_36_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/l_abs.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/l_comp.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/l_extract.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/l_negate.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/lag_wind.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/lag_wind_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/levinson.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/lflg_upd.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/lpc.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/ol_ltp.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/p_ol_wgh.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/pitch_fr.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/pitch_ol.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/pre_big.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/pre_proc.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/prm2bits.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/q_gain_c.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/q_gain_p.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/qgain475.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/qgain795.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/qua_gain.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/s10_8pf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/set_sign.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/sid_sync.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/sp_enc.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/spreproc.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/spstproc.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/ton_stab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_nb/enc/src/vad1.cpp

AMRWB_DEC_SRCS := \
    $(SRC)/amr/opencore-amr/amrwb/wrapper.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/agc2_amr_wb.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/band_pass_6k_7k.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/dec_acelp_2p_in_64.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/dec_acelp_4p_in_64.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/dec_alg_codebook.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/dec_gain2_amr_wb.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/deemphasis_32.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/dtx_decoder_amr_wb.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/get_amr_wb_bits.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/highpass_400hz_at_12k8.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/highpass_50hz_at_12k8.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/homing_amr_wb_dec.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/interpolate_isp.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/isf_extrapolation.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/isp_az.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/isp_isf.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/lagconceal.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/low_pass_filt_7k.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/median5.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/mime_io.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/noise_gen_amrwb.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/normalize_amr_wb.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/oversamp_12k8_to_16k.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/phase_dispersion.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/pit_shrp.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/pred_lt4.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/preemph_amrwb_dec.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/pvamrwb_math_op.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/pvamrwbdecoder.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/q_gain2_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/qisf_ns.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/qisf_ns_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/qpisf_2s.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/qpisf_2s_tab.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/scale_signal.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/synthesis_amr_wb.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/voice_factor.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/wb_syn_filt.cpp \
    $(SRC)/amr/opencore-amr/opencore/codecs_v2/audio/gsm_amr/amr_wb/dec/src/weight_amrwb_lpc.cpp

AMRWB_ENC_SRCS := \
    $(SRC)/amr/vo-amrwbenc/wrapper.c \
    $(SRC)/amr/vo-amrwbenc/common/cmnMemory.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/autocorr.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/az_isp.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/bits.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/c2t64fx.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/c4t64fx.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/convolve.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/cor_h_x.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/decim54.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/deemph.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/dtx.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/g_pitch.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/gpclip.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/homing.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/hp400.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/hp50.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/hp6k.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/hp_wsp.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/int_lpc.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/isp_az.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/isp_isf.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/lag_wind.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/levinson.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/log2.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/lp_dec2.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/math_op.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/mem_align.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/oper_32b.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/p_med_ol.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/pit_shrp.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/pitch_f4.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/pred_lt4.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/preemph.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/q_gain2.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/q_pulse.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/qisf_ns.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/qpisf_2s.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/random.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/residu.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/scale.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/stream.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/syn_filt.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/updt_tar.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/util.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/voAMRWBEnc.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/voicefac.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/wb_vad.c \
    $(SRC)/amr/vo-amrwbenc/amrwbenc/src/weight_a.c

AMRNB_OBJS     := $(patsubst $(SRC)/%,$(BUILD)/%,$(AMRNB_SRCS:.cpp=.o))
AMRWB_DEC_OBJS := $(patsubst $(SRC)/%,$(BUILD)/%,$(AMRWB_DEC_SRCS:.cpp=.o))
ifeq ($(AMR_CM4_DSP_EN),1)
  AMRWB_ENC_SRCS += $(SRC)/amr/vo-amrwbenc/amrwbenc/src/amrwb_enc_cm4.c
  AMRWB_ENC_INC  += -I$(SRC)/alg/cmsis_dsp/Include
else ifeq ($(AMR_RV32_ACE_EN),1)
  AMRWB_ENC_SRCS += $(SRC)/amr/vo-amrwbenc/amrwbenc/src/amrwb_enc_cm4.c
endif
AMRWB_ENC_OBJS := $(patsubst $(SRC)/%,$(BUILD)/%,$(AMRWB_ENC_SRCS:.c=.o))
AMRWB_ENC_ASM_OBJS :=
ifeq ($(AMR_NEON),1)
  AMRWB_ENC_ASM_OBJS += $(BUILD)/amr/vo-amrwbenc/amrwbenc/src/amrwb_enc_neon.o
endif

AMRNB_LIB_OBJ     := $(BUILD)/amr/libamrnb.o
AMRWB_DEC_LIB_OBJ := $(BUILD)/amr/libamrwb_dec.o
AMRWB_ENC_LIB_OBJ := $(BUILD)/amr/libamrwb_enc.o

AMR_DEPS :=
AMR_LINK_OBJS :=
ifeq ($(AMR_ENABLE_NB),1)
  AMR_DEPS      += $(AMRNB_OBJS:.o=.d)
  AMR_LINK_OBJS += $(AMRNB_LIB_OBJ)
endif
ifeq ($(AMR_ENABLE_WB),1)
  AMR_DEPS      += $(AMRWB_DEC_OBJS:.o=.d) $(AMRWB_ENC_OBJS:.o=.d) $(AMRWB_ENC_ASM_OBJS:.o=.d)
  AMR_LINK_OBJS += $(AMRWB_DEC_LIB_OBJ) $(AMRWB_ENC_LIB_OBJ)
endif

# Compile opencore-amrnb (.cpp as C99)
$(AMRNB_OBJS): $(BUILD)/%.o: $(SRC)/%.cpp | toolcheck
	@mkdir -p $(dir $@)
	$(Q)$(CC) -x c $(AMR_C_FLAGS) $(AMRNB_INC) -c $< -o $@

# Compile opencore-amrwb decoder (.cpp as C99)
$(AMRWB_DEC_OBJS): $(BUILD)/%.o: $(SRC)/%.cpp | toolcheck
	@mkdir -p $(dir $@)
	$(Q)$(CC) -x c $(AMR_C_FLAGS) $(AMRWB_DEC_INC) -c $< -o $@

# Compile vo-amrwbenc (.c)
$(AMRWB_ENC_OBJS): $(BUILD)/%.o: $(SRC)/%.c | toolcheck
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(AMR_C_FLAGS) $(AMRWB_ENC_INC) -c $< -o $@

# Assemble vo-amrwbenc NEON kernels (.S)
$(AMRWB_ENC_ASM_OBJS): $(BUILD)/%.o: $(SRC)/%.S | toolcheck
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ASFLAGS) $(AMRWB_ENC_INC) -c $< -o $@

# Partial link + localize internal symbols to avoid cross-codec collisions
$(AMRNB_LIB_OBJ): $(AMRNB_OBJS) $(OC_ROOT)/amrnb/opencore-amrnb.sym | toolcheck
	@echo "  LD-R    $@"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ARCH_FLAGS) -nostdlib -r $(AMRNB_OBJS) -o $@.tmp
	$(Q)$(OBJCOPY) --keep-global-symbols=$(OC_ROOT)/amrnb/opencore-amrnb.sym $@.tmp $@
	$(Q)rm -f $@.tmp

$(AMRWB_DEC_LIB_OBJ): $(AMRWB_DEC_OBJS) $(OC_ROOT)/amrwb/opencore-amrwb.sym | toolcheck
	@echo "  LD-R    $@"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ARCH_FLAGS) -nostdlib -r $(AMRWB_DEC_OBJS) -o $@.tmp
	$(Q)$(OBJCOPY) --keep-global-symbols=$(OC_ROOT)/amrwb/opencore-amrwb.sym $@.tmp $@
	$(Q)rm -f $@.tmp

$(AMRWB_ENC_LIB_OBJ): $(AMRWB_ENC_OBJS) $(AMRWB_ENC_ASM_OBJS) $(VO_ROOT)/vo-amrwbenc.sym | toolcheck
	@echo "  LD-R    $@"
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(ARCH_FLAGS) -nostdlib -r $(AMRWB_ENC_OBJS) $(AMRWB_ENC_ASM_OBJS) -o $@.tmp
	$(Q)$(OBJCOPY) --keep-global-symbols=$(VO_ROOT)/vo-amrwbenc.sym $@.tmp $@
	$(Q)rm -f $@.tmp
