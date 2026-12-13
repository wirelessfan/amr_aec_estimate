#include "fwp_dsp.h"

#include <math.h>
#include <string.h>

#define FWP_PI_F        3.14159265358979323846f
#define FWP_INV_32768   (1.0f / 32768.0f)

static inline int16_t fwp_clamp16(float x) {
    if (x > 32767.0f)  return 32767;
    if (x < -32768.0f) return -32768;
    return (int16_t)(x >= 0.0f ? (x + 0.5f) : (x - 0.5f));
}

static void biquad_reset(fwp_biquad_t *bq) {
    bq->z1 = 0.0f;
    bq->z2 = 0.0f;
}

static void biquad_set_passthrough(fwp_biquad_t *bq) {
    bq->b0 = 1.0f; bq->b1 = 0.0f; bq->b2 = 0.0f;
    bq->a1 = 0.0f; bq->a2 = 0.0f;
    bq->z1 = 0.0f; bq->z2 = 0.0f;
}

/* RBJ Audio EQ Cookbook: 2nd-order High-Pass Filter */
static void biquad_design_hpf(fwp_biquad_t *bq, float fs, float fc, float q) {
    float w0 = 2.0f * FWP_PI_F * fc / fs;
    float cw = cosf(w0);
    float sw = sinf(w0);
    float alpha = sw / (2.0f * q);
    float a0_inv = 1.0f / (1.0f + alpha);
    float half_1_cw = 0.5f * (1.0f + cw);

    bq->b0 =  half_1_cw * a0_inv;
    bq->b1 = -(1.0f + cw) * a0_inv;
    bq->b2 =  half_1_cw * a0_inv;
    bq->a1 = (-2.0f * cw) * a0_inv;
    bq->a2 = (1.0f - alpha) * a0_inv;
    biquad_reset(bq);
}

/* RBJ Audio EQ Cookbook: 2nd-order Peaking EQ */
static void biquad_design_peaking(fwp_biquad_t *bq, float fs, float fc, float q, float gain_db) {
    float A = powf(10.0f, gain_db * 0.025f); /* 10^(dB/40) */
    float w0 = 2.0f * FWP_PI_F * fc / fs;
    float cw = cosf(w0);
    float sw = sinf(w0);
    float alpha = sw / (2.0f * q);
    float a0_inv = 1.0f / (1.0f + alpha / A);

    bq->b0 = (1.0f + alpha * A) * a0_inv;
    bq->b1 = (-2.0f * cw) * a0_inv;
    bq->b2 = (1.0f - alpha * A) * a0_inv;
    bq->a1 = (-2.0f * cw) * a0_inv;
    bq->a2 = (1.0f - alpha / A) * a0_inv;
    biquad_reset(bq);
}

/* RBJ Audio EQ Cookbook: 2nd-order Notch Filter */
static void biquad_design_notch(fwp_biquad_t *bq, float fs, float fc, float q) {
    float w0 = 2.0f * FWP_PI_F * fc / fs;
    float cw = cosf(w0);
    float sw = sinf(w0);
    float alpha = sw / (2.0f * q);
    float a0_inv = 1.0f / (1.0f + alpha);

    bq->b0 =  1.0f * a0_inv;
    bq->b1 = (-2.0f * cw) * a0_inv;
    bq->b2 =  1.0f * a0_inv;
    bq->a1 = (-2.0f * cw) * a0_inv;
    bq->a2 = (1.0f - alpha) * a0_inv;
    biquad_reset(bq);
}

static inline float biquad_step(fwp_biquad_t *bq, float x) {
    float y  = bq->b0 * x + bq->z1;
    bq->z1   = bq->b1 * x - bq->a1 * y + bq->z2;
    bq->z2   = bq->b2 * x - bq->a2 * y;
    return y;
}

static void apply_profile_params(fwp_dsp_ctx_t *ctx, fwp_profile_t profile) {
    float fs = (float)ctx->sample_rate;
    ctx->profile = profile;

    /* Uplink: 85 Hz 4th-order Butterworth HPF (Q1 = 0.541196, Q2 = 1.306563)
     * Rejects DC, 50 Hz AC mains hum (>18 dB), and desk thumps while keeping 100 Hz+ intact. */
    biquad_design_hpf(&ctx->tx_hpf[0], fs, 85.0f, 0.5411961f);
    biquad_design_hpf(&ctx->tx_hpf[1], fs, 85.0f, 1.3065630f);

    if (profile == FWP_PROFILE_HANDSFREE) {
        /* Desktop Hands-Free: 150 Hz speaker-protection HPF + clarity EQ + 3:1 soft-knee DRC */
        biquad_design_hpf(&ctx->rx_hpf, fs, 150.0f, 0.7071068f);
        biquad_design_peaking(&ctx->rx_eq[0], fs,  800.0f, 1.5f, -2.0f); /* trim plastic cavity resonance */
        biquad_design_peaking(&ctx->rx_eq[1], fs, 2200.0f, 1.2f, +3.0f); /* elderly/office vocal clarity */

        ctx->rx_drc.env       = 0.0f;
        ctx->rx_drc.thresh    = 0.50f;  /* -6.0 dBFS knee */
        ctx->rx_drc.ceiling   = 0.85f;  /* -1.4 dBFS speaker THD safety ceiling */
        ctx->rx_drc.ratio_inv = 0.3333333f; /* 3:1 soft compression above knee */
        ctx->rx_drc.att_coeff = 1.0f - expf(-1.0f / (0.001f * fs)); /* 1 ms attack */
        ctx->rx_drc.rel_coeff = 1.0f - expf(-1.0f / (0.060f * fs)); /* 60 ms release */
        ctx->rx_drc.makeup    = 1.0f;

        ctx->sidetone_gain    = 0.0f;   /* no sidetone in hands-free */
    } else {
        /* Handset: 100 Hz HPF + gentle earpiece EQ + protective limiter + STMR sidetone */
        biquad_design_hpf(&ctx->rx_hpf, fs, 100.0f, 0.7071068f);
        biquad_design_peaking(&ctx->rx_eq[0], fs, 1200.0f, 1.0f, +1.0f);
        biquad_set_passthrough(&ctx->rx_eq[1]);

        ctx->rx_drc.env       = 0.0f;
        ctx->rx_drc.thresh    = 0.65f;  /* -3.7 dBFS knee */
        ctx->rx_drc.ceiling   = 0.89f;  /* -1.0 dBFS earpiece hearing protection */
        ctx->rx_drc.ratio_inv = 0.25f;  /* 4:1 limiter above knee */
        ctx->rx_drc.att_coeff = 1.0f - expf(-1.0f / (0.001f * fs));
        ctx->rx_drc.rel_coeff = 1.0f - expf(-1.0f / (0.050f * fs));
        ctx->rx_drc.makeup    = 1.0f;

        ctx->sidetone_gain    = 0.125f; /* ~-18 dB nominal sidetone (targets STMR 15..23 dB) */
    }
}

size_t fwp_dsp_ctx_size(void) {
    return sizeof(fwp_dsp_ctx_t);
}

int fwp_dsp_init(fwp_dsp_ctx_t *ctx, int sample_rate, fwp_profile_t profile) {
    if (!ctx || (sample_rate != 8000 && sample_rate != 16000)) return -1;
    memset(ctx, 0, sizeof(*ctx));
    ctx->sample_rate = sample_rate;
    ctx->rx_vol_gain = 1.0f;
    ctx->ramp_len    = (sample_rate * 20) / 1000; /* 20 ms smooth ramp */
    ctx->ramp_pos    = ctx->ramp_len;
    ctx->rx_ramp_pos = ctx->ramp_len;
    biquad_set_passthrough(&ctx->tx_notch);
    apply_profile_params(ctx, profile);
    return 0;
}

int fwp_dsp_set_profile(fwp_dsp_ctx_t *ctx, fwp_profile_t profile) {
    if (!ctx) return 0;
    if (ctx->profile == profile) return 0;
    apply_profile_params(ctx, profile);
    /* Arm 20 ms fade-in on both Tx & Rx to avoid mode-switch click/howl */
    ctx->ramp_pos    = 0;
    ctx->rx_ramp_pos = 0;
    return 1; /* caller should reset AEC state */
}

void fwp_dsp_config_notch(fwp_dsp_ctx_t *ctx, int enable, float freq_hz, float q_factor) {
    if (!ctx) return;
    ctx->tx_notch_en = enable ? 1 : 0;
    if (enable && freq_hz > 20.0f && freq_hz < (float)ctx->sample_rate * 0.45f) {
        biquad_design_notch(&ctx->tx_notch, (float)ctx->sample_rate, freq_hz, q_factor);
    } else {
        biquad_set_passthrough(&ctx->tx_notch);
    }
}

void fwp_dsp_set_rx_volume(fwp_dsp_ctx_t *ctx, float gain_linear) {
    if (!ctx) return;
    if (gain_linear < 0.0f) gain_linear = 0.0f;
    if (gain_linear > 4.0f) gain_linear = 4.0f;
    ctx->rx_vol_gain = gain_linear;
}

void fwp_dsp_trigger_hook_mute(fwp_dsp_ctx_t *ctx, int mute_ms, int ramp_ms) {
    if (!ctx) return;
    if (mute_ms < 0) mute_ms = 0;
    if (ramp_ms < 1) ramp_ms = 20;
    ctx->mute_hold = (ctx->sample_rate * mute_ms) / 1000;
    ctx->ramp_len  = (ctx->sample_rate * ramp_ms) / 1000;
    ctx->ramp_pos  = 0;
}

void fwp_dsp_process_tx(fwp_dsp_ctx_t *ctx,
                        const int16_t *mic_in,
                        int16_t *tx_out,
                        int16_t *sidetone_out,
                        int samples) {
    if (!ctx || !mic_in || !tx_out || samples <= 0) return;

    fwp_biquad_t *h0 = &ctx->tx_hpf[0];
    fwp_biquad_t *h1 = &ctx->tx_hpf[1];
    fwp_biquad_t *nt = &ctx->tx_notch;
    const int notch_en = ctx->tx_notch_en;
    const float st_gain = ctx->sidetone_gain;
    const float inv_ramp = (ctx->ramp_len > 0) ? (1.0f / (float)ctx->ramp_len) : 1.0f;

    for (int i = 0; i < samples; ++i) {
        float x = (float)mic_in[i];
        x = biquad_step(h0, x);
        x = biquad_step(h1, x);
        if (notch_en) {
            x = biquad_step(nt, x);
        }

        /* Hook-Switch hard mute window + linear fade-in ramp */
        float g = 1.0f;
        if (ctx->mute_hold > 0) {
            ctx->mute_hold--;
            g = 0.0f;
        } else if (ctx->ramp_pos < ctx->ramp_len) {
            g = (float)ctx->ramp_pos * inv_ramp;
            ctx->ramp_pos++;
        }

        float y = x * g;
        tx_out[i] = fwp_clamp16(y);
        if (sidetone_out) {
            sidetone_out[i] = (st_gain > 0.0f) ? fwp_clamp16(y * st_gain) : 0;
        }
    }
}

void fwp_dsp_process_rx(fwp_dsp_ctx_t *ctx,
                        const int16_t *dec_in,
                        int16_t *aec_ref_out,
                        int16_t *dac_out,
                        const int16_t *sidetone_in,
                        int samples) {
    if (!ctx || !dec_in || !aec_ref_out || !dac_out || samples <= 0) return;

    fwp_biquad_t *hpf = &ctx->rx_hpf;
    fwp_biquad_t *eq0 = &ctx->rx_eq[0];
    fwp_biquad_t *eq1 = &ctx->rx_eq[1];
    fwp_drc_t    *drc = &ctx->rx_drc;

    const float vol      = ctx->rx_vol_gain;
    const float thresh   = drc->thresh;
    const float ceiling  = drc->ceiling;
    const float r_inv    = drc->ratio_inv;
    const float att      = drc->att_coeff;
    const float rel      = drc->rel_coeff;
    const float makeup   = drc->makeup;
    const float inv_ramp = (ctx->ramp_len > 0) ? (1.0f / (float)ctx->ramp_len) : 1.0f;
    float env            = drc->env;

    for (int i = 0; i < samples; ++i) {
        /* 1. Digital Volume -> Speaker-Protection HPF -> 2-Band Clarity EQ */
        float x = (float)dec_in[i] * vol;
        x = biquad_step(hpf, x);
        x = biquad_step(eq0, x);
        x = biquad_step(eq1, x);

        /* 2. Soft-Knee DRC / Peak Limiter (zero log/pow in sample loop -> deterministic TCM speed) */
        float xn = x * FWP_INV_32768;
        float ax = (xn >= 0.0f) ? xn : -xn;
        env += (ax > env ? att : rel) * (ax - env);

        float gain = makeup;
        if (env > thresh) {
            float target = thresh + (env - thresh) * r_inv;
            if (target > ceiling) target = ceiling;
            gain = (target / env) * makeup;
        }
        float y = x * gain;

        /* Instantaneous hard peak safety clamp */
        float max_lin = ceiling * 32768.0f;
        if (y >  max_lin) y =  max_lin;
        if (y < -max_lin) y = -max_lin;

        /* Profile hot-switch fade-in */
        if (ctx->rx_ramp_pos < ctx->ramp_len) {
            y *= (float)ctx->rx_ramp_pos * inv_ramp;
            ctx->rx_ramp_pos++;
        }

        /* 3. EXACT AEC Ref tap point: strictly post-Volume / HPF / EQ / DRC */
        int16_t ref_s = fwp_clamp16(y);
        aec_ref_out[i] = ref_s;

        /* 4. Optional Handset Sidetone mixed AFTER AEC Ref (never enters AEC Ref) */
        if (sidetone_in) {
            dac_out[i] = fwp_clamp16((float)ref_s + (float)sidetone_in[i]);
        } else {
            dac_out[i] = ref_s;
        }
    }

    drc->env = env;
}
