/*
 * Hand-crafted ARMv7 Thumb-2 NEON assembly kernels for vo-amrwbenc (AMR-WB Encoder).
 *
 * Calling convention: ARMv7 AAPCS hard-float (-mthumb -mfloat-abi=hard -mfpu=neon*).
 * Register discipline: uses ONLY caller-saved NEON registers (q0-q3, q8-q15),
 * never touching callee-saved d8-d15 (q4-q7) so FreeRTOS FPU context isolation
 * and zero-spill guarantees are preserved.
 *
 * Bit-exactness: every kernel matches the exact 3GPP TS 26.174 fixed-point
 * rounding, shifting, and saturation semantics of vo-amrwbenc C code.
 */

    .syntax unified
    .thumb
    .fpu neon

    .text

/* ============================================================================
 * Word32 amrwb_dot_s16_neon(const Word16 *a, const Word16 *b, Word32 len)
 *   r0 = a, r1 = b, r2 = len
 *   Returns exact 32-bit sum_{i=0}^{len-1} (Word32)a[i] * (Word32)b[i].
 * ============================================================================ */
    .align 2
    .global amrwb_dot_s16_neon
    .thumb_func
    .type amrwb_dot_s16_neon, %function
amrwb_dot_s16_neon:
    push    {r4}
    vmov.i32 q8, #0
    vmov.i32 q9, #0

    cmp     r2, #16
    blt     .Ldot_try8
.Ldot_loop16:
    vld1.16 {d0, d1, d2, d3}, [r0]!
    vld1.16 {d4, d5, d6, d7}, [r1]!
    vmlal.s16 q8, d0, d4
    vmlal.s16 q9, d1, d5
    vmlal.s16 q8, d2, d6
    vmlal.s16 q9, d3, d7
    sub     r2, r2, #16
    cmp     r2, #16
    bge     .Ldot_loop16

.Ldot_try8:
    cmp     r2, #8
    blt     .Ldot_try4
    vld1.16 {d0, d1}, [r0]!
    vld1.16 {d4, d5}, [r1]!
    vmlal.s16 q8, d0, d4
    vmlal.s16 q9, d1, d5
    sub     r2, r2, #8

.Ldot_try4:
    cmp     r2, #4
    blt     .Ldot_reduce
    vld1.16 {d0}, [r0]!
    vld1.16 {d4}, [r1]!
    vmlal.s16 q8, d0, d4
    sub     r2, r2, #4

.Ldot_reduce:
    vadd.i32 q8, q8, q9
    vadd.i32 d0, d16, d17
    vpadd.i32 d0, d0, d0
    vmov.32 r3, d0[0]

    cmp     r2, #0
    ble     .Ldot_done
.Ldot_tail:
    ldrsh   r4, [r0], #2
    ldrsh   r12, [r1], #2
    mla     r3, r4, r12, r3
    subs    r2, r2, #1
    bne     .Ldot_tail

.Ldot_done:
    mov     r0, r3
    pop     {r4}
    bx      lr
    .size amrwb_dot_s16_neon, . - amrwb_dot_s16_neon


/* ============================================================================
 * void cor_h_vec_012_neon(Word16 h[], Word16 vec[], Word16 track,
 *                         Word16 sign[], Word16 rrixix[][16],
 *                         Word16 cor_1[], Word16 cor_2[])
 *   r0 = h, r1 = vec, r2 = track (0..2), r3 = sign
 *   [sp+0] = rrixix, [sp+4] = cor_1, [sp+8] = cor_2
 * ============================================================================ */
    .align 2
    .global cor_h_vec_012_neon
    .thumb_func
    .type cor_h_vec_012_neon, %function
cor_h_vec_012_neon:
    push    {r4-r11, lr}
    ldr     r4, [sp, #36]               /* rrixix */
    ldr     r6, [sp, #40]               /* cor_1 */
    ldr     r7, [sp, #44]               /* cor_2 */

    add     r4, r4, r2, lsl #5          /* r4 = &rrixix[track][0] (p0); [r4,#32] = p3 */
    mov     r8, r2                      /* r8 = pos = track */

.L012_outer:
    mov     r10, r0                     /* p1 = h */
    add     r11, r1, r8, lsl #1         /* p2 = &vec[pos] */
    rsb     r12, r8, #63                /* n = 63 - pos */

    vmov.i32 q8, #0                     /* L_sum1 */
    vmov.i32 q9, #0                     /* L_sum2 */

    cmp     r12, #8
    blt     .L012_reduce
.L012_loop8:
    vld1.16 {d0, d1}, [r10]!            /* h[k..k+7] */
    vld1.16 {d2, d3}, [r11]!            /* vec[pos+k..pos+k+7] */
    vld1.16 {d4[0]}, [r11]              /* vec[pos+k+8] (safe: n = 63-pos >= 8) */
    vext.16 d5, d2, d3, #1              /* vec[pos+k+1..pos+k+4] */
    vext.16 d6, d3, d4, #1              /* vec[pos+k+5..pos+k+8] */
    vmlal.s16 q8, d0, d2
    vmlal.s16 q8, d1, d3
    vmlal.s16 q9, d0, d5
    vmlal.s16 q9, d1, d6
    sub     r12, r12, #8
    cmp     r12, #8
    bge     .L012_loop8

.L012_reduce:
    vadd.i32 d0, d16, d17
    vpadd.i32 d0, d0, d0
    vmov.32 lr, d0[0]                   /* lr = L_sum1 */

    vadd.i32 d1, d18, d19
    vpadd.i32 d1, d1, d1
    vmov.32 r2, d1[0]                   /* r2 = L_sum2 */

    cmp     r12, #0
    beq     .L012_last
.L012_tail:
    ldrsh   r5, [r10], #2
    ldrsh   r9, [r11], #2
    mla     lr, r5, r9, lr
    ldrsh   r9, [r11]
    mla     r2, r5, r9, r2
    subs    r12, r12, #1
    bne     .L012_tail

.L012_last:
    ldrsh   r5, [r10]
    ldrsh   r9, [r11]
    mla     lr, r5, r9, lr

    /* cor_1[i] = vo_mult((L_sum1<<2 + 0x8000)>>16, sign[pos]) + *p0 */
    lsl     lr, lr, #2
    add     lr, lr, #0x8000
    asr     lr, lr, #16
    add     r5, r3, r8, lsl #1          /* &sign[pos] */
    ldrsh   r9, [r5]
    mul     lr, lr, r9
    ldrsh   r9, [r4]
    add     lr, r9, lr, asr #15
    strh    lr, [r6], #2

    /* cor_2[i] = vo_mult((L_sum2<<2 + 0x8000)>>16, sign[pos+1]) + *p3 */
    lsl     r2, r2, #2
    add     r2, r2, #0x8000
    asr     r2, r2, #16
    ldrsh   r9, [r5, #2]
    mul     r2, r2, r9
    ldrsh   r9, [r4, #32]
    add     r2, r9, r2, asr #15
    strh    r2, [r7], #2

    add     r4, r4, #2
    add     r8, r8, #4
    cmp     r8, #64
    blt     .L012_outer

    pop     {r4-r11, pc}
    .size cor_h_vec_012_neon, . - cor_h_vec_012_neon


/* ============================================================================
 * void cor_h_vec_30_neon(Word16 h[], Word16 vec[], Word16 track,
 *                        Word16 sign[], Word16 rrixix[][16],
 *                        Word16 cor_1[], Word16 cor_2[])
 *   r0 = h, r1 = vec, r2 = track (3), r3 = sign
 *   [sp+0] = rrixix, [sp+4] = cor_1, [sp+8] = cor_2
 * ============================================================================ */
    .align 2
    .global cor_h_vec_30_neon
    .thumb_func
    .type cor_h_vec_30_neon, %function
cor_h_vec_30_neon:
    push    {r4-r11, lr}
    ldr     r4, [sp, #36]               /* r4 = &rrixix[0][0] (p3); [r4,#96] = p0 */
    ldr     r6, [sp, #40]               /* cor_1 */
    ldr     r7, [sp, #44]               /* cor_2 */
    mov     r8, r2                      /* pos = track (3) */

.L30_outer:
    mov     r10, r0                     /* p1 = h */
    add     r11, r1, r8, lsl #1         /* p2 = &vec[pos] */
    rsb     r12, r8, #64                /* n1 = 64 - pos (>= 1) */

    vmov.i32 q8, #0                     /* L_sum1 */
    vmov.i32 q9, #0                     /* L_sum2 */

    cmp     r12, #8
    blt     .L30_reduce
.L30_loop8:
    vld1.16 {d0, d1}, [r10]!            /* h[k..k+7] */
    sub     r5, r11, #6                 /* &vec[pos-3+k] */
    vld1.16 {d2, d3}, [r11]!            /* vec[pos+k..pos+k+7] */
    vld1.16 {d4, d5}, [r5]              /* vec[pos-3+k..pos+4+k] */
    vmlal.s16 q8, d0, d2
    vmlal.s16 q8, d1, d3
    vmlal.s16 q9, d0, d4
    vmlal.s16 q9, d1, d5
    sub     r12, r12, #8
    cmp     r12, #8
    bge     .L30_loop8

.L30_reduce:
    vadd.i32 d0, d16, d17
    vpadd.i32 d0, d0, d0
    vmov.32 lr, d0[0]                   /* lr = L_sum1 */

    vadd.i32 d1, d18, d19
    vpadd.i32 d1, d1, d1
    vmov.32 r2, d1[0]                   /* r2 = L_sum2 */

    cmp     r12, #0
    beq     .L30_extra3
.L30_tail:
    ldrsh   r5, [r10], #2
    ldrsh   r9, [r11]
    mla     lr, r5, r9, lr
    ldrsh   r9, [r11, #-6]
    mla     r2, r5, r9, r2
    add     r11, r11, #2
    subs    r12, r12, #1
    bne     .L30_tail

.L30_extra3:
    ldrsh   r5, [r10], #2
    ldrsh   r9, [r11, #-6]
    mla     r2, r5, r9, r2
    ldrsh   r5, [r10], #2
    ldrsh   r9, [r11, #-4]
    mla     r2, r5, r9, r2
    ldrsh   r5, [r10]
    ldrsh   r9, [r11, #-2]
    mla     r2, r5, r9, r2

    /* cor_1[i] = vo_mult((L_sum1<<2 + 0x8000)>>16, sign[pos]) + *p0 */
    lsl     lr, lr, #2
    add     lr, lr, #0x8000
    asr     lr, lr, #16
    add     r5, r3, r8, lsl #1          /* &sign[pos] */
    ldrsh   r9, [r5]
    mul     lr, lr, r9
    ldrsh   r9, [r4, #96]
    add     lr, r9, lr, asr #15
    strh    lr, [r6], #2

    /* cor_2[i] = vo_mult((L_sum2<<2 + 0x8000)>>16, sign[pos-3]) + *p3 */
    lsl     r2, r2, #2
    add     r2, r2, #0x8000
    asr     r2, r2, #16
    ldrsh   r9, [r5, #-6]
    mul     r2, r2, r9
    ldrsh   r9, [r4]
    add     r2, r9, r2, asr #15
    strh    r2, [r7], #2

    add     r4, r4, #2
    add     r8, r8, #4
    cmp     r8, #64
    blt     .L30_outer

    pop     {r4-r11, pc}
    .size cor_h_vec_30_neon, . - cor_h_vec_30_neon


/* ============================================================================
 * void Convolve_neon(Word16 x[], Word16 h[], Word16 y[], Word16 L)
 *   r0 = x, r1 = h, r2 = y, r3 = L (always 64 in vo-amrwbenc)
 *   Reverses h[0..63] on stack once, then computes y[0..63] via 8-wide NEON.
 * ============================================================================ */
    .align 2
    .global Convolve_neon
    .thumb_func
    .type Convolve_neon, %function
Convolve_neon:
    push    {r4-r8, lr}
    sub     sp, sp, #128                /* h_rev[64] on stack */

    /* Reverse h[0..63] -> sp[0..127] so h_rev[63-k] = h[k] */
    add     r3, sp, #112
    movs    r4, #8
.Lconv_rev:
    vld1.16 {d0, d1}, [r1]!
    vrev64.16 d0, d0
    vrev64.16 d1, d1
    vswp    d0, d1
    vst1.16 {d0, d1}, [r3]
    sub     r3, r3, #16
    subs    r4, r4, #1
    bne     .Lconv_rev

    /* Outer loop: n = 0..63, len = n+1, pH = &h_rev[63 - n] */
    add     r3, sp, #126                /* pH = &h_rev[63] */
    movs    r4, #1                      /* len = 1..64 */

.Lconv_outer:
    mov     r5, r0                      /* pX = x */
    mov     r6, r3                      /* pH_cur = pH */
    mov     r7, r4                      /* rem = len */
    vmov.i32 q8, #0

    cmp     r7, #8
    blt     .Lconv_try4
.Lconv_loop8:
    vld1.16 {d0, d1}, [r5]!
    vld1.16 {d2, d3}, [r6]!
    vmlal.s16 q8, d0, d2
    vmlal.s16 q8, d1, d3
    sub     r7, r7, #8
    cmp     r7, #8
    bge     .Lconv_loop8

.Lconv_try4:
    cmp     r7, #4
    blt     .Lconv_reduce
    vld1.16 {d0}, [r5]!
    vld1.16 {d2}, [r6]!
    vmlal.s16 q8, d0, d2
    sub     r7, r7, #4

.Lconv_reduce:
    vadd.i32 d0, d16, d17
    vpadd.i32 d0, d0, d0
    vmov.32 r8, d0[0]

    cmp     r7, #0
    beq     .Lconv_store
.Lconv_tail:
    ldrsh   r12, [r5], #2
    ldrsh   lr, [r6], #2
    mla     r8, r12, lr, r8
    subs    r7, r7, #1
    bne     .Lconv_tail

.Lconv_store:
    lsl     r8, r8, #1
    add     r8, r8, #0x8000
    asr     r8, r8, #16
    strh    r8, [r2], #2

    sub     r3, r3, #2
    add     r4, r4, #1
    cmp     r4, #65
    blt     .Lconv_outer

    add     sp, sp, #128
    pop     {r4-r8, pc}
    .size Convolve_neon, . - Convolve_neon


/* ============================================================================
 * void Residu_neon(Word16 a[], Word16 x[], Word16 y[], Word16 lg)
 *   r0 = a[0..16], r1 = x (valid x[-16..lg-1]), r2 = y, r3 = lg
 *   Computes 4 outputs in parallel per iteration with all 17 taps pinned
 *   in q8-q10 and exact saturating L_shl2(s, 5) + L_add(s, 0x8000).
 * ============================================================================ */
    .align 2
    .global Residu_neon
    .thumb_func
    .type Residu_neon, %function
Residu_neon:
    push    {r4-r5}

    /* Pin a[0..16] into d0..d3, d4[0] (NEON 16-bit scalar lane requires d0-d7) */
    vld1.16 {d0, d1, d2, d3}, [r0]
    add     r12, r0, #32
    vld1.16 {d4[0]}, [r12]
    vmov.i32 q15, #0x8000

    lsrs    r4, r3, #2                  /* lg / 4 */
    beq     .Lres_tail_check

    /* Preload x[-16..-1] into d16, d17, d18, d19 */
    sub     r12, r1, #32
    vld1.16 {d16, d17, d18, d19}, [r12]! /* r12 now == x */

.Lres_loop4:
    vld1.16 {d20}, [r12]!               /* x[i..i+3] */

    vmull.s16 q12, d20, d0[0]           /* a[0] * x[i..i+3] */
    vext.16 d21, d19, d20, #3
    vmlal.s16 q12, d21, d0[1]           /* a[1] * x[i-1..i+2] */
    vext.16 d22, d19, d20, #2
    vmlal.s16 q12, d22, d0[2]           /* a[2] * x[i-2..i+1] */
    vext.16 d23, d19, d20, #1
    vmlal.s16 q12, d23, d0[3]           /* a[3] * x[i-3..i] */

    vmlal.s16 q12, d19, d1[0]           /* a[4] */
    vext.16 d21, d18, d19, #3
    vmlal.s16 q12, d21, d1[1]           /* a[5] */
    vext.16 d22, d18, d19, #2
    vmlal.s16 q12, d22, d1[2]           /* a[6] */
    vext.16 d23, d18, d19, #1
    vmlal.s16 q12, d23, d1[3]           /* a[7] */

    vmlal.s16 q12, d18, d2[0]           /* a[8] */
    vext.16 d21, d17, d18, #3
    vmlal.s16 q12, d21, d2[1]           /* a[9] */
    vext.16 d22, d17, d18, #2
    vmlal.s16 q12, d22, d2[2]           /* a[10] */
    vext.16 d23, d17, d18, #1
    vmlal.s16 q12, d23, d2[3]           /* a[11] */

    vmlal.s16 q12, d17, d3[0]           /* a[12] */
    vext.16 d21, d16, d17, #3
    vmlal.s16 q12, d21, d3[1]           /* a[13] */
    vext.16 d22, d16, d17, #2
    vmlal.s16 q12, d22, d3[2]           /* a[14] */
    vext.16 d23, d16, d17, #1
    vmlal.s16 q12, d23, d3[3]           /* a[15] */

    vmlal.s16 q12, d16, d4[0]           /* a[16] */

    /* Saturating L_shl2(s, 5), L_add(s, 0x8000), extract_h */
    vqshl.s32 q12, q12, #5
    vqadd.s32 q12, q12, q15
    vshrn.i32 d21, q12, #16
    vst1.16 {d21}, [r2]!

    vmov    d16, d17
    vmov    d17, d18
    vmov    d18, d19
    vmov    d19, d20

    subs    r4, r4, #1
    bne     .Lres_loop4
    mov     r1, r12                     /* advance x for any scalar tail */

.Lres_tail_check:
    ands    r3, r3, #3
    beq     .Lres_done
    push    {r6-r8}
.Lres_tail_loop:
    movs    r4, #0                      /* s = 0 */
    mov     r5, r0                      /* p1 = a */
    mov     r6, r1                      /* p2 = &x[i] */
    movs    r7, #17
.Lres_tail_tap:
    ldrsh   r8, [r5], #2
    ldrsh   r12, [r6], #-2
    mla     r4, r8, r12, r4
    subs    r7, r7, #1
    bne     .Lres_tail_tap
    qadd    r4, r4, r4
    qadd    r4, r4, r4
    qadd    r4, r4, r4
    qadd    r4, r4, r4
    qadd    r4, r4, r4
    mov     r12, #0x8000
    qadd    r4, r4, r12
    asr     r4, r4, #16
    strh    r4, [r2], #2
    add     r1, r1, #2
    subs    r3, r3, #1
    bne     .Lres_tail_loop
    pop     {r6-r8}
.Lres_done:
    pop     {r4-r5}
    bx      lr
    .size Residu_neon, . - Residu_neon


/* ============================================================================
 * void norm_corr_dots64_neon(const Word16 *xn, const Word16 *excf,
 *                            Word32 *out_xy, Word32 *out_yy)
 *   r0 = xn, r1 = excf, r2 = out_xy, r3 = out_yy
 * ============================================================================ */
    .align 2
    .global norm_corr_dots64_neon
    .thumb_func
    .type norm_corr_dots64_neon, %function
norm_corr_dots64_neon:
    vmov.i32 q8, #0                     /* sum(xn * excf) */
    vmov.i32 q9, #0                     /* sum(excf * excf) */
    movs    r12, #8                     /* 8 x 8 = 64 samples */
.Lncd_loop:
    vld1.16 {d0, d1}, [r0]!
    vld1.16 {d2, d3}, [r1]!
    vmlal.s16 q8, d0, d2
    vmlal.s16 q8, d1, d3
    vmlal.s16 q9, d2, d2
    vmlal.s16 q9, d3, d3
    subs    r12, r12, #1
    bne     .Lncd_loop

    vadd.i32 d0, d16, d17
    vpadd.i32 d0, d0, d0
    vst1.32 {d0[0]}, [r2]

    vadd.i32 d1, d18, d19
    vpadd.i32 d1, d1, d1
    vst1.32 {d1[0]}, [r3]
    bx      lr
    .size norm_corr_dots64_neon, . - norm_corr_dots64_neon


/* ============================================================================
 * void norm_corr_update64_neon(Word16 *excf, const Word16 *h, Word16 tmp)
 *   r0 = excf, r1 = h, r2 = tmp
 *   for (i = 63; i > 0; i--) excf[i] = ((tmp * h[i]) >> 15) + excf[i - 1];
 *   excf[0] = (tmp * h[0]) >> 15;
 * ============================================================================ */
    .align 2
    .global norm_corr_update64_neon
    .thumb_func
    .type norm_corr_update64_neon, %function
norm_corr_update64_neon:
    vdup.16 d30, r2                     /* broadcast tmp */
    add     r3, r0, #112                /* p_excf = &excf[56] */
    add     r12, r1, #112               /* p_h    = &h[56] */
.Lncu_loop:
    sub     r2, r3, #2                  /* &excf[i - 1] */
    vld1.16 {d0, d1}, [r2]              /* excf[i-1..i+6] */
    vld1.16 {d2, d3}, [r12]             /* h[i..i+7] */
    vmull.s16 q8, d2, d30
    vmull.s16 q9, d3, d30
    vshrn.i32 d4, q8, #15
    vshrn.i32 d5, q9, #15
    vadd.i16 d4, d4, d0
    vadd.i16 d5, d5, d1
    vst1.16 {d4, d5}, [r3]
    sub     r3, r3, #16
    sub     r12, r12, #16
    cmp     r3, r0
    bne     .Lncu_loop

    /* Final 8 elements i = 0..7 */
    vld1.16 {d2, d3}, [r0]              /* excf[0..7] */
    vmov.i16 d6, #0
    vext.16 d0, d6, d2, #3              /* [0, excf[0], excf[1], excf[2]] */
    vext.16 d1, d2, d3, #3              /* [excf[3], excf[4], excf[5], excf[6]] */
    vld1.16 {d2, d3}, [r1]              /* h[0..7] */
    vmull.s16 q8, d2, d30
    vmull.s16 q9, d3, d30
    vshrn.i32 d4, q8, #15
    vshrn.i32 d5, q9, #15
    vadd.i16 d4, d4, d0
    vadd.i16 d5, d5, d1
    vst1.16 {d4, d5}, [r0]
    bx      lr
    .size norm_corr_update64_neon, . - norm_corr_update64_neon


/* ============================================================================
 * void pred_lt4_fir32_neon(Word16 *dst, const Word16 *x,
 *                          const Word16 *coeff32, Word32 L_subfr)
 *   r0 = dst, r1 = x, r2 = coeff32, r3 = L_subfr
 *   Pins all 32 filter taps in q8-q11; exact L_shl2(s, 2) + L_add(s, 0x8000).
 * ============================================================================ */
    .align 2
    .global pred_lt4_fir32_neon
    .thumb_func
    .type pred_lt4_fir32_neon, %function
pred_lt4_fir32_neon:
    vld1.16 {d16, d17, d18, d19}, [r2]!
    vld1.16 {d20, d21, d22, d23}, [r2]
    mov     r12, #0x8000

.Lplt_loop:
    vld1.16 {d0, d1, d2, d3}, [r1]
    add     r2, r1, #32
    vld1.16 {d4, d5, d6, d7}, [r2]
    vmull.s16 q12, d0, d16
    vmull.s16 q13, d1, d17
    vmlal.s16 q12, d2, d18
    vmlal.s16 q13, d3, d19
    vmlal.s16 q12, d4, d20
    vmlal.s16 q13, d5, d21
    vmlal.s16 q12, d6, d22
    vmlal.s16 q13, d7, d23
    vadd.i32 q12, q12, q13
    vadd.i32 d0, d24, d25
    vpadd.i32 d0, d0, d0
    vmov.32 r2, d0[0]
    qadd    r2, r2, r2
    qadd    r2, r2, r2
    qadd    r2, r2, r12
    asr     r2, r2, #16
    strh    r2, [r0], #2
    add     r1, r1, #2
    subs    r3, r3, #1
    bne     .Lplt_loop
    bx      lr
    .size pred_lt4_fir32_neon, . - pred_lt4_fir32_neon


/* ============================================================================
 * void down_samp_neon(const Word16 *sig, Word16 *sig_d,
 *                     Word32 L_frame_d, const Word16 fir_down1[4][30])
 *   r0 = sig, r1 = sig_d, r2 = L_frame_d, r3 = fir_down1
 *   30-tap FIR per output: 16 + 8 + 4 NEON + 2 scalar, exact L_shl2(s,2)+0x8000.
 * ============================================================================ */
    .align 2
    .global down_samp_neon
    .thumb_func
    .type down_samp_neon, %function
down_samp_neon:
    push    {r4-r8, lr}
    movs    r4, #0                      /* pos = 0 */
    mov     r5, #0x8000
    sub     r0, r0, #28                 /* sig - (NB_COEF_DOWN - 1) = sig - 14 */

.Lds_loop:
    lsr     r6, r4, #2                  /* i = pos >> 2 */
    and     r7, r4, #3                  /* frac = pos & 3 */
    add     r6, r0, r6, lsl #1          /* x = sig + i - 14 */
    movs    r8, #60
    mla     r7, r7, r8, r3              /* y = fir_down1 + frac * 60 */

    /* First 16 taps */
    vld1.16 {d0, d1, d2, d3}, [r6]!
    vld1.16 {d4, d5, d6, d7}, [r7]!
    vmull.s16 q8, d0, d4
    vmull.s16 q9, d1, d5
    vmlal.s16 q8, d2, d6
    vmlal.s16 q9, d3, d7

    /* Next 8 taps (16..23) */
    vld1.16 {d0, d1}, [r6]!
    vld1.16 {d4, d5}, [r7]!
    vmlal.s16 q8, d0, d4
    vmlal.s16 q9, d1, d5

    /* Next 4 taps (24..27) */
    vld1.16 {d0}, [r6]!
    vld1.16 {d4}, [r7]!
    vmlal.s16 q8, d0, d4

    vadd.i32 q8, q8, q9
    vadd.i32 d0, d16, d17
    vpadd.i32 d0, d0, d0
    vmov.32 r8, d0[0]

    /* Last 2 taps (28..29) */
    ldrsh   r12, [r6], #2
    ldrsh   lr, [r7], #2
    mla     r8, r12, lr, r8
    ldrsh   r12, [r6]
    ldrsh   lr, [r7]
    mla     r8, r12, lr, r8

    qadd    r8, r8, r8
    qadd    r8, r8, r8
    qadd    r8, r8, r5
    asr     r8, r8, #16
    strh    r8, [r1], #2

    add     r4, r4, #5
    subs    r2, r2, #1
    bne     .Lds_loop

    pop     {r4-r8, pc}
    .size down_samp_neon, . - down_samp_neon
