#ifndef FWP_DSP_H
#define FWP_DSP_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Fixed Wireless Phone (FWP) Front-End / Back-End Audio Conditioning Chain
 * Designed for 16 kHz wideband VoLTE (20 ms = 320 samples or 10 ms = 160 samples),
 * zero dynamic allocation (static / TCM-friendly context), single-precision float only.
 *
 * Uplink (Tx Pre-3A):
 *   mic_in -> 85 Hz 4th-order Butterworth HPF (50 Hz AC mains hum & desk thump rejection)
 *          -> optional 2nd-order Notch (e.g., 217 Hz TDMA / 100 Hz harmonic)
 *          -> Hook-Switch POP/Click Mute + Smooth Ramp
 *          -> tx_out (feeds AEC/NS/AGC) + optional Handset Sidetone tap (STMR)
 *
 * Downlink (Rx Post-Decoder / Pre-DAC):
 *   dec_in -> Rx Digital Volume -> 150 Hz (Hands-Free) / 100 Hz (Handset) Speaker HPF
 *          -> 2-Band Voice Clarity Parametric EQ (presence boost + cavity trim)
 *          -> Soft-Knee DRC / Peak Limiter (THD protection)
 *          -> rx_ref_out (EXACT AEC Ref tap point, strictly post-Volume/EQ/DRC)
 *          -> optional Handset Sidetone mix -> dac_out
 */

typedef enum {
    FWP_PROFILE_HANDSET   = 0,
    FWP_PROFILE_HANDSFREE = 1
} fwp_profile_t;

typedef struct {
    float b0, b1, b2;
    float a1, a2; /* stored with standard DF-II-T sign: y = b0*x + z1; z1 = b1*x - a1*y + z2 */
    float z1, z2;
} fwp_biquad_t;

typedef struct {
    float env;          /* linear envelope follower (0..1) */
    float thresh;       /* soft-knee threshold in linear full-scale (e.g. 0.50f = -6 dBFS) */
    float ceiling;      /* hard safety ceiling in linear full-scale (e.g. 0.85f = -1.4 dBFS) */
    float ratio_inv;    /* 1 / compression_ratio (e.g. 0.333f for 3:1) */
    float att_coeff;    /* fast attack smoothing coeff */
    float rel_coeff;    /* smooth release smoothing coeff */
    float makeup;       /* makeup gain */
} fwp_drc_t;

typedef struct {
    fwp_profile_t profile;
    int           sample_rate;

    /* Uplink (Tx) filters */
    fwp_biquad_t  tx_hpf[2];     /* 85 Hz 4th-order Butterworth HPF (2 cascaded biquads) */
    fwp_biquad_t  tx_notch;      /* Optional 217 Hz / 100 Hz RF/hum notch */
    int           tx_notch_en;

    /* Downlink (Rx) filters */
    fwp_biquad_t  rx_hpf;        /* 150 Hz (HF) or 100 Hz (HS) speaker-protection HPF */
    fwp_biquad_t  rx_eq[2];      /* 2-band parametric EQ (cavity trim + vocal clarity) */
    fwp_drc_t     rx_drc;        /* Soft-knee DRC + peak limiter */

    /* Gain, Sidetone & Hook-Switch POP-Mute state */
    float         rx_vol_gain;   /* Linear Rx volume (applied BEFORE DRC & AEC Ref tap) */
    float         sidetone_gain; /* Handset STMR sidetone gain (0 in Hands-Free) */
    int           mute_hold;     /* Remaining hard-mute samples (hook-switch click suppress) */
    int           ramp_len;      /* Cross-fade / ramp-in duration in samples */
    int           ramp_pos;      /* Current ramp position */
    int           rx_ramp_pos;   /* Rx hot-switch fade-in position */
} fwp_dsp_ctx_t;

/* Exact static memory requirement (bytes) for TCM placement */
size_t fwp_dsp_ctx_size(void);

/* Initialize context in caller-provided static/TCM memory (zero malloc) */
int  fwp_dsp_init(fwp_dsp_ctx_t *ctx, int sample_rate, fwp_profile_t profile);

/* Switch between Handset & Hands-Free; arms 20 ms fade-in. Returns 1 if AEC reset needed. */
int  fwp_dsp_set_profile(fwp_dsp_ctx_t *ctx, fwp_profile_t profile);

/* Enable/disable optional 2nd-order notch (e.g. 217 Hz GSM/TDD buzz or 100 Hz hum harmonic) */
void fwp_dsp_config_notch(fwp_dsp_ctx_t *ctx, int enable, float freq_hz, float q_factor);

/* Set Rx digital volume gain (linear, e.g. 0.25f..2.5f) applied pre-DRC & pre-Ref */
void fwp_dsp_set_rx_volume(fwp_dsp_ctx_t *ctx, float gain_linear);

/* Trigger Hook-Switch POP/Click hard mute + smooth ramp-in (e.g. 100 ms mute + 20 ms ramp) */
void fwp_dsp_trigger_hook_mute(fwp_dsp_ctx_t *ctx, int mute_ms, int ramp_ms);

/*
 * Process Uplink (Tx) frame BEFORE 3A:
 *   mic_in       : raw ADC PCM
 *   tx_out       : conditioned PCM feeding AEC/NS/AGC (may alias mic_in)
 *   sidetone_out : optional attenuated sidetone buffer for Handset DAC mix (may be NULL)
 */
void fwp_dsp_process_tx(fwp_dsp_ctx_t *ctx,
                        const int16_t *mic_in,
                        int16_t *tx_out,
                        int16_t *sidetone_out,
                        int samples);

/*
 * Process Downlink (Rx) frame AFTER AMR-WB Decoder, BEFORE DAC & AEC Ref:
 *   dec_in      : decoded far-end PCM
 *   aec_ref_out : post-Volume/HPF/EQ/DRC PCM -> feed DIRECTLY to AEC far_ref!
 *   dac_out     : final DAC PCM (equals aec_ref_out + optional Handset sidetone; may alias aec_ref_out if sidetone_in==NULL)
 *   sidetone_in : optional sidetone PCM from fwp_dsp_process_tx (NULL in Hands-Free)
 */
void fwp_dsp_process_rx(fwp_dsp_ctx_t *ctx,
                        const int16_t *dec_in,
                        int16_t *aec_ref_out,
                        int16_t *dac_out,
                        const int16_t *sidetone_in,
                        int samples);

#ifdef __cplusplus
}
#endif

#endif /* FWP_DSP_H */
