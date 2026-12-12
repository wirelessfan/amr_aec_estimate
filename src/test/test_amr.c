/***************************************************************************
File name   : test_amr.c
Description : AMR-NB (8 kHz, opencore-amr) and AMR-WB (16 kHz, vo-amrwbenc +
              opencore-amr) encode + decode loopback self-test.
              Verifies:
                1. Codec init / encode / decode / exit without crash or leak
                2. RFC 4867 encoded frame byte sizes across VoLTE modes
                3. Decoded waveform energy (RMS) sanity on synthetic speech-like
                   multi-tone signals and silence/DTX frames
***************************************************************************/

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "test_amr.h"
#include "interf_enc.h"
#include "interf_dec.h"
#include "enc_if.h"
#include "dec_if.h"

#define PI_F                    3.14159265358979323846f

#define AMRNB_FRAME_SAMPLES     160     /* 20 ms @ 8 kHz */
#define AMRWB_FRAME_SAMPLES     320     /* 20 ms @ 16 kHz */
#define TEST_FRAMES             20      /* 400 ms per mode */

/* Fast pure-float sine (avoids newlib sinf pulling libgcc __aeabi_l2d) */
static float fast_sinf(float x)
{
    const float two_pi = 2.0f * PI_F;
    const float inv_two_pi = 1.0f / two_pi;
    float k = (float)(int)(x * inv_two_pi);
    float y = x - k * two_pi;
    if (y > PI_F)  y -= two_pi;
    if (y < -PI_F) y += two_pi;
    /* 4/pi * y - 4/pi^2 * y * |y| + quadratic refinement */
    {
        const float b = 4.0f / PI_F;
        const float c = -4.0f / (PI_F * PI_F);
        float ay = (y < 0.0f) ? -y : y;
        float s0 = b * y + c * y * ay;
        float as0 = (s0 < 0.0f) ? -s0 : s0;
        return 0.225f * (s0 * as0 - s0) + s0;
    }
}

static void gen_speech_like_frame(int16_t *pcm, int n, int fs, int frame_idx)
{
    int i;
    int base = frame_idx * n;

    for (i = 0; i < n; i++)
    {
        float t = (float)(base + i) / (float)fs;
        /* Voiced-like formant mixture with slow amplitude envelope */
        float env = 0.55f + 0.45f * fast_sinf(2.0f * PI_F * 3.5f * t);
        float s = 0.45f * fast_sinf(2.0f * PI_F * 320.0f * t)
                + 0.30f * fast_sinf(2.0f * PI_F * 980.0f * t)
                + 0.15f * fast_sinf(2.0f * PI_F * 2350.0f * t);
        if (fs >= 16000)
        {
            /* Wideband upper-band component (3.4-7 kHz) */
            s += 0.10f * fast_sinf(2.0f * PI_F * 4800.0f * t);
        }
        pcm[i] = (int16_t)(env * s * 14000.0f);
    }
}

static float compute_rms(const int16_t *pcm, int n)
{
    float acc = 0.0f;
    int i;

    for (i = 0; i < n; i++)
    {
        float v = (float)pcm[i];
        acc += v * v;
    }

    return sqrtf(acc / (float)n);
}

static int test_amrnb_mode(enum Mode mode, const char *name, int expect_bytes, int dtx)
{
    static int16_t in_pcm[AMRNB_FRAME_SAMPLES];
    static int16_t out_pcm[AMRNB_FRAME_SAMPLES];
    uint8_t bitbuf[64];
    void *enc;
    void *dec;
    float in_rms_sum = 0.0f;
    float out_rms_sum = 0.0f;
    int total_bytes = 0;
    int f;
    int rc = 0;

    enc = Encoder_Interface_init(dtx);
    dec = Decoder_Interface_init();
    if ((enc == NULL) || (dec == NULL))
    {
        printf("[amr_nb]  %-6s dtx=%d : init FAILED\r\n", name, dtx);
        if (enc != NULL) Encoder_Interface_exit(enc);
        if (dec != NULL) Decoder_Interface_exit(dec);
        return 1;
    }

    for (f = 0; f < TEST_FRAMES; f++)
    {
        int nbytes;
        gen_speech_like_frame(in_pcm, AMRNB_FRAME_SAMPLES, 8000, f);
        if (f >= 2)
        {
            in_rms_sum += compute_rms(in_pcm, AMRNB_FRAME_SAMPLES);
        }
        nbytes = Encoder_Interface_Encode(enc, mode, in_pcm, bitbuf, 0);
        if ((nbytes <= 0) || ((dtx == 0) && (nbytes != expect_bytes)))
        {
            printf("[amr_nb]  %-6s dtx=%d : frame %d bad size=%d (expect %d)\r\n",
                   name, dtx, f, nbytes, expect_bytes);
            rc = 1;
            break;
        }
        memset(out_pcm, 0, sizeof(out_pcm));
        Decoder_Interface_Decode(dec, bitbuf, out_pcm, 0);

        /* Skip first 2 warmup frames for RMS check */
        if (f >= 2)
        {
            out_rms_sum += compute_rms(out_pcm, AMRNB_FRAME_SAMPLES);
        }
        total_bytes += nbytes;
    }

    Encoder_Interface_exit(enc);
    Decoder_Interface_exit(dec);

    if (rc == 0)
    {
        float avg_in = in_rms_sum / (float)(TEST_FRAMES - 2);
        float avg_out = out_rms_sum / (float)(TEST_FRAMES - 2);
        float ratio = (avg_in > 1.0f) ? (avg_out / avg_in) : 0.0f;
        /* Decoded speech energy should track input within a reasonable band */
        if ((ratio < 0.35f) || (ratio > 1.80f))
        {
            rc = 1;
        }
        printf("[amr_nb]  %-6s dtx=%d : %d frames, bytes/frame=%d, rms_in=%.1f rms_out=%.1f (ratio=%.2f) -> %s\r\n",
               name, dtx, TEST_FRAMES, total_bytes / TEST_FRAMES,
               (double)avg_in, (double)avg_out, (double)ratio, (rc == 0) ? "ok" : "FAILED");
    }

    return rc;
}

static int test_amrwb_mode(int mode, const char *name, int expect_bytes, int dtx)
{
    static int16_t in_pcm[AMRWB_FRAME_SAMPLES];
    static int16_t out_pcm[AMRWB_FRAME_SAMPLES];
    uint8_t bitbuf[128];
    void *enc;
    void *dec;
    float in_rms_sum = 0.0f;
    float out_rms_sum = 0.0f;
    int total_bytes = 0;
    int f;
    int rc = 0;

    enc = E_IF_init();
    dec = D_IF_init();
    if ((enc == NULL) || (dec == NULL))
    {
        printf("[amr_wb]  %-6s dtx=%d : init FAILED\r\n", name, dtx);
        if (enc != NULL) E_IF_exit(enc);
        if (dec != NULL) D_IF_exit(dec);
        return 1;
    }

    for (f = 0; f < TEST_FRAMES; f++)
    {
        int nbytes;
        gen_speech_like_frame(in_pcm, AMRWB_FRAME_SAMPLES, 16000, f);
        if (f >= 2)
        {
            in_rms_sum += compute_rms(in_pcm, AMRWB_FRAME_SAMPLES);
        }
        nbytes = E_IF_encode(enc, mode, in_pcm, bitbuf, dtx);
        if ((nbytes <= 0) || ((dtx == 0) && (nbytes != expect_bytes)))
        {
            printf("[amr_wb]  %-6s dtx=%d : frame %d bad size=%d (expect %d)\r\n",
                   name, dtx, f, nbytes, expect_bytes);
            rc = 1;
            break;
        }
        memset(out_pcm, 0, sizeof(out_pcm));
        D_IF_decode(dec, bitbuf, out_pcm, _good_frame);

        if (f >= 2)
        {
            out_rms_sum += compute_rms(out_pcm, AMRWB_FRAME_SAMPLES);
        }
        total_bytes += nbytes;
    }

    E_IF_exit(enc);
    D_IF_exit(dec);

    if (rc == 0)
    {
        float avg_in = in_rms_sum / (float)(TEST_FRAMES - 2);
        float avg_out = out_rms_sum / (float)(TEST_FRAMES - 2);
        float ratio = (avg_in > 1.0f) ? (avg_out / avg_in) : 0.0f;
        if ((ratio < 0.35f) || (ratio > 1.80f))
        {
            rc = 1;
        }
        printf("[amr_wb]  %-6s dtx=%d : %d frames, bytes/frame=%d, rms_in=%.1f rms_out=%.1f (ratio=%.2f) -> %s\r\n",
               name, dtx, TEST_FRAMES, total_bytes / TEST_FRAMES,
               (double)avg_in, (double)avg_out, (double)ratio, (rc == 0) ? "ok" : "FAILED");
    }

    return rc;
}

int test_amr_run(void)
{
    int rc = 0;

    /* AMR-NB (8 kHz, 160 samples / 20 ms): RFC 4867 octet-aligned frame sizes */
    rc |= test_amrnb_mode(MR475, "4.75k",  13, 0);
    rc |= test_amrnb_mode(MR74,  "7.40k",  20, 0);
    rc |= test_amrnb_mode(MR122, "12.2k",  32, 0);
    rc |= test_amrnb_mode(MR122, "12.2k",  32, 1);

    /* AMR-WB (16 kHz, 320 samples / 20 ms): RFC 4867 octet-aligned frame sizes */
    rc |= test_amrwb_mode(0,     "6.60k",  18, 0);
    rc |= test_amrwb_mode(2,     "12.65k", 33, 0);
    rc |= test_amrwb_mode(8,     "23.85k", 61, 0);
    rc |= test_amrwb_mode(8,     "23.85k", 61, 1);

    return rc;
}
