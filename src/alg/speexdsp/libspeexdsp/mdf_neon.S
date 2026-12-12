/*
 * Hand-crafted ARMv7 Thumb-2 NEON assembly kernels for SpeexDSP MDF (float mode).
 *
 * Calling convention: ARMv7 AAPCS hard-float (-mthumb -mfloat-abi=hard -mfpu=neon*).
 * Register discipline: uses ONLY caller-saved NEON registers (q0-q3, q8-q15),
 * avoiding any callee-saved d8-d15 stack spills in hot inner loops.
 */

    .syntax unified
    .thumb
    .fpu neon

    .text

/* ============================================================================
 * void mdf_spectral_mul_accum_neon(const float *X, const float *Y,
 *                                  float *acc, int N, int M)
 *   r0 = X, r1 = Y, r2 = acc, r3 = N, [sp] = M
 * ============================================================================ */
    .align 2
    .global mdf_spectral_mul_accum_neon
    .thumb_func
    .type mdf_spectral_mul_accum_neon, %function
mdf_spectral_mul_accum_neon:
    push    {r4-r9, lr}
    ldr     r4, [sp, #28]               /* r4 = M (7 regs pushed = 28 bytes) */

    /* Zero acc[0..N-1] */
    mov     r5, r2
    mov     r6, r3
    vmov.i32 q8, #0
    vmov.i32 q9, #0
    lsrs    r7, r6, #3                  /* N / 8 */
    beq     .Lsma_zero_tail
.Lsma_zero_loop:
    vst1.32 {d16, d17, d18, d19}, [r5]!
    subs    r7, r7, #1
    bne     .Lsma_zero_loop
.Lsma_zero_tail:
    ands    r6, r6, #7
    beq     .Lsma_outer_init
    vmov.i32 d0, #0
.Lsma_zero_scalar:
    vstr    s0, [r5]
    adds    r5, r5, #4
    subs    r6, r6, #1
    bne     .Lsma_zero_scalar

.Lsma_outer_init:
    cmp     r4, #0
    ble     .Lsma_done
    subs    r8, r3, #2                  /* r8 = N - 2 */
    lsrs    r8, r8, #1                  /* r8 = pairs = (N - 2) / 2 */

.Lsma_outer:
    mov     r5, r2                      /* r5 = acc */

    /* DC bin: acc[0] += X[0] * Y[0] */
    vldm    r0!, {s0}
    vldm    r1!, {s1}
    vldr    s2, [r5]
    vmla.f32 s2, s0, s1
    vstm    r5!, {s2}

    /* Complex bins: 4 complex pairs (8 floats) per NEON iteration */
    lsrs    r6, r8, #2                  /* pairs / 4 */
    beq     .Lsma_tail_init
.Lsma_vec:
    vld2.32  {d0, d1, d2, d3}, [r0]!    /* q0 = Xr[0..3], q1 = Xi[0..3] */
    vld2.32  {d4, d5, d6, d7}, [r1]!    /* q2 = Yr[0..3], q3 = Yi[0..3] */
    vld2.32  {d16, d17, d18, d19}, [r5] /* q8 = Ar[0..3], q9 = Ai[0..3] */
    vmla.f32 q8, q0, q2                 /* Ar += Xr * Yr */
    vmls.f32 q8, q1, q3                 /* Ar -= Xi * Yi */
    vmla.f32 q9, q1, q2                 /* Ai += Xi * Yr */
    vmla.f32 q9, q0, q3                 /* Ai += Xr * Yi */
    vst2.32  {d16, d17, d18, d19}, [r5]!
    subs    r6, r6, #1
    bne     .Lsma_vec

.Lsma_tail_init:
    ands    r6, r8, #3                  /* pairs % 4 */
    beq     .Lsma_nyquist
.Lsma_tail:
    vldm    r0!, {s0, s1}               /* s0 = Xr, s1 = Xi */
    vldm    r1!, {s2, s3}               /* s2 = Yr, s3 = Yi */
    vldm    r5, {s4, s5}                /* s4 = Ar, s5 = Ai */
    vmla.f32 s4, s0, s2
    vmls.f32 s4, s1, s3
    vmla.f32 s5, s1, s2
    vmla.f32 s5, s0, s3
    vstm    r5!, {s4, s5}
    subs    r6, r6, #1
    bne     .Lsma_tail

.Lsma_nyquist:
    /* Nyquist bin: acc[N-1] += X[N-1] * Y[N-1] */
    vldm    r0!, {s0}
    vldm    r1!, {s1}
    vldr    s2, [r5]
    vmla.f32 s2, s0, s1
    vstr    s2, [r5]

    subs    r4, r4, #1
    bne     .Lsma_outer

.Lsma_done:
    pop     {r4-r9, pc}
    .size mdf_spectral_mul_accum_neon, . - mdf_spectral_mul_accum_neon


/* ============================================================================
 * void mdf_weighted_spectral_mul_conj_add_neon(const float *w, float p,
 *                                              const float *X, const float *Y,
 *                                              float *W_dst, int N)
 *   Hard-float AAPCS: r0 = w, s0 = p, r1 = X, r2 = Y, r3 = W_dst, [sp] = N
 *   Fuses weighted_spectral_mul_conj() + W_dst[i] += PHI[i]
 * ============================================================================ */
    .align 2
    .global mdf_weighted_spectral_mul_conj_add_neon
    .thumb_func
    .type mdf_weighted_spectral_mul_conj_add_neon, %function
mdf_weighted_spectral_mul_conj_add_neon:
    push    {r4-r6, lr}
    ldr     r4, [sp, #16]               /* r4 = N (4 regs pushed = 16 bytes) */

    vmov    r12, s0                     /* save scalar p in caller-saved r12 */
    vdup.32 q15, d0[0]                  /* q15 = {p, p, p, p} */

    /* DC bin: W_dst[0] += (p * w[0]) * (X[0] * Y[0]) */
    vldm    r0!, {s2}                   /* w[0] */
    vmul.f32 s2, s2, s0                 /* W = p * w[0] */
    vldm    r1!, {s3}                   /* X[0] */
    vldm    r2!, {s4}                   /* Y[0] */
    vmul.f32 s3, s3, s4                 /* X[0] * Y[0] */
    vldr    s5, [r3]                    /* W_dst[0] */
    vmla.f32 s5, s2, s3
    vstm    r3!, {s5}

    subs    r5, r4, #2
    lsrs    r5, r5, #1                  /* r5 = pairs = (N - 2) / 2 */

    /* Complex bins: 4 complex pairs per NEON iteration */
    lsrs    r6, r5, #2                  /* pairs / 4 */
    beq     .Lwsmc_tail_init
.Lwsmc_vec:
    vld1.32  {d28, d29}, [r0]!          /* q14 = w[j..j+3] */
    vmul.f32 q14, q14, q15              /* q14 = W[0..3] = p * w[j..j+3] */
    vld2.32  {d0, d1, d2, d3}, [r1]!    /* q0 = Xr, q1 = Xi */
    vld2.32  {d4, d5, d6, d7}, [r2]!    /* q2 = Yr, q3 = Yi */
    vld2.32  {d16, d17, d18, d19}, [r3] /* q8 = Dst_r, q9 = Dst_i */
    vmul.f32 q10, q0, q2                /* Xr * Yr */
    vmla.f32 q10, q1, q3                /* Re = Xr*Yr + Xi*Yi */
    vmul.f32 q11, q0, q3                /* Xr * Yi */
    vmls.f32 q11, q1, q2                /* Im = Xr*Yi - Xi*Yr */
    vmla.f32 q8, q10, q14               /* Dst_r += W * Re */
    vmla.f32 q9, q11, q14               /* Dst_i += W * Im */
    vst2.32  {d16, d17, d18, d19}, [r3]!
    subs    r6, r6, #1
    bne     .Lwsmc_vec

.Lwsmc_tail_init:
    vmov    s14, r12                    /* s14 = p (caller-saved d7[0]) */
    ands    r6, r5, #3
    beq     .Lwsmc_nyquist
.Lwsmc_tail:
    vldm    r0!, {s6}                   /* w[j] */
    vmul.f32 s6, s6, s14                /* W = p * w[j] */
    vldm    r1!, {s0, s1}               /* Xr, Xi */
    vldm    r2!, {s2, s3}               /* Yr, Yi */
    vldm    r3, {s4, s5}                /* Dst_r, Dst_i */
    vmul.f32 s7, s0, s2
    vmla.f32 s7, s1, s3                 /* Re = Xr*Yr + Xi*Yi */
    vmul.f32 s8, s0, s3
    vmls.f32 s8, s1, s2                 /* Im = Xr*Yi - Xi*Yr */
    vmla.f32 s4, s7, s6
    vmla.f32 s5, s8, s6
    vstm    r3!, {s4, s5}
    subs    r6, r6, #1
    bne     .Lwsmc_tail

.Lwsmc_nyquist:
    vldr    s2, [r0]                    /* w[N/2] */
    vmul.f32 s2, s2, s14                /* W = p * w[N/2] */
    vldr    s3, [r1]                    /* X[N-1] */
    vldr    s4, [r2]                    /* Y[N-1] */
    vmul.f32 s3, s3, s4
    vldr    s5, [r3]                    /* W_dst[N-1] */
    vmla.f32 s5, s2, s3
    vstr    s5, [r3]

    pop     {r4-r6, pc}
    .size mdf_weighted_spectral_mul_conj_add_neon, . - mdf_weighted_spectral_mul_conj_add_neon


/* ============================================================================
 * void mdf_power_spectrum_neon(const float *X, float *ps, int N)
 *   r0 = X, r1 = ps, r2 = N
 * ============================================================================ */
    .align 2
    .global mdf_power_spectrum_neon
    .thumb_func
    .type mdf_power_spectrum_neon, %function
mdf_power_spectrum_neon:
    vldm    r0!, {s0}
    vmul.f32 s0, s0, s0
    vstm    r1!, {s0}

    subs    r2, r2, #2
    lsrs    r2, r2, #1                  /* pairs = (N - 2) / 2 */
    lsrs    r3, r2, #2
    beq     .Lps_tail_init
.Lps_vec:
    vld2.32  {d0, d1, d2, d3}, [r0]!    /* q0 = Xr, q1 = Xi */
    vmul.f32 q8, q0, q0
    vmla.f32 q8, q1, q1
    vst1.32  {d16, d17}, [r1]!
    subs    r3, r3, #1
    bne     .Lps_vec
.Lps_tail_init:
    ands    r2, r2, #3
    beq     .Lps_nyquist
.Lps_tail:
    vldm    r0!, {s0, s1}
    vmul.f32 s2, s0, s0
    vmla.f32 s2, s1, s1
    vstm    r1!, {s2}
    subs    r2, r2, #1
    bne     .Lps_tail
.Lps_nyquist:
    vldr    s0, [r0]
    vmul.f32 s0, s0, s0
    vstr    s0, [r1]
    bx      lr
    .size mdf_power_spectrum_neon, . - mdf_power_spectrum_neon


/* ============================================================================
 * void mdf_power_spectrum_accum_neon(const float *X, float *ps, int N)
 *   r0 = X, r1 = ps, r2 = N
 * ============================================================================ */
    .align 2
    .global mdf_power_spectrum_accum_neon
    .thumb_func
    .type mdf_power_spectrum_accum_neon, %function
mdf_power_spectrum_accum_neon:
    vldm    r0!, {s0}
    vldr    s1, [r1]
    vmla.f32 s1, s0, s0
    vstm    r1!, {s1}

    subs    r2, r2, #2
    lsrs    r2, r2, #1                  /* pairs = (N - 2) / 2 */
    lsrs    r3, r2, #2
    beq     .Lpsa_tail_init
.Lpsa_vec:
    vld2.32  {d0, d1, d2, d3}, [r0]!
    vld1.32  {d16, d17}, [r1]
    vmla.f32 q8, q0, q0
    vmla.f32 q8, q1, q1
    vst1.32  {d16, d17}, [r1]!
    subs    r3, r3, #1
    bne     .Lpsa_vec
.Lpsa_tail_init:
    ands    r2, r2, #3
    beq     .Lpsa_nyquist
.Lpsa_tail:
    vldm    r0!, {s0, s1}
    vldr    s2, [r1]
    vmla.f32 s2, s0, s0
    vmla.f32 s2, s1, s1
    vstm    r1!, {s2}
    subs    r2, r2, #1
    bne     .Lpsa_tail
.Lpsa_nyquist:
    vldr    s0, [r0]
    vldr    s1, [r1]
    vmla.f32 s1, s0, s0
    vstr    s1, [r1]
    bx      lr
    .size mdf_power_spectrum_accum_neon, . - mdf_power_spectrum_accum_neon


/* ============================================================================
 * float mdf_inner_prod_neon(const float *x, const float *y, int len)
 *   r0 = x, r1 = y, r2 = len -> returns sum in s0
 * ============================================================================ */
    .align 2
    .global mdf_inner_prod_neon
    .thumb_func
    .type mdf_inner_prod_neon, %function
mdf_inner_prod_neon:
    vmov.i32 q8, #0
    vmov.i32 q9, #0
    lsrs    r3, r2, #3                  /* len / 8 */
    beq     .Lip_reduce
.Lip_vec8:
    vld1.32  {d0, d1, d2, d3}, [r0]!    /* q0, q1 */
    vld1.32  {d4, d5, d6, d7}, [r1]!    /* q2, q3 */
    vmla.f32 q8, q0, q2
    vmla.f32 q9, q1, q3
    subs    r3, r3, #1
    bne     .Lip_vec8
.Lip_reduce:
    vadd.f32 q8, q8, q9
    vpadd.f32 d16, d16, d17
    vpadd.f32 d0, d16, d16              /* s0 = horizontal sum */
    ands    r2, r2, #7
    beq     .Lip_done
.Lip_tail:
    vldm    r0!, {s2}
    vldm    r1!, {s3}
    vmla.f32 s0, s2, s3
    subs    r2, r2, #1
    bne     .Lip_tail
.Lip_done:
    bx      lr
    .size mdf_inner_prod_neon, . - mdf_inner_prod_neon
