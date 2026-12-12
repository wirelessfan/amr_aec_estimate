/*
 * Hand-crafted ARMv7 Thumb-2 NEON assembly kernels for KissFFT (float mode).
 *
 * Calling convention: ARMv7 AAPCS hard-float (-mthumb -mfloat-abi=hard -mfpu=neon*).
 * Register discipline: uses ONLY caller-saved NEON registers (q0-q3 / d0-d7,
 * q8-q15 / d16-d31), never touching callee-saved d8-d15 (q4-q7).
 */

    .syntax unified
    .thumb
    .fpu neon

    .text

/* ============================================================================
 * void kf_bfly5_m1_neon(kiss_fft_cpx *Fout, int N,
 *                       const kiss_fft_cpx *ya, const kiss_fft_cpx *yb)
 *   r0 = Fout, r1 = N (number of radix-5 butterflies, e.g. 32 for NFFT=160)
 *   r2 = &ya, r3 = &yb
 *
 *   For leaf stage m == 1, u == 0 so tw[0] == (1, 0): all 4 twiddle multiplies
 *   are identity and eliminated. Processes 2 butterflies in parallel using
 *   q0-q3 and q8-q15 (zero d8-d15).
 * ============================================================================ */
    .align 2
    .global kf_bfly5_m1_neon
    .thumb_func
    .type kf_bfly5_m1_neon, %function
kf_bfly5_m1_neon:
    push    {r4, lr}

    /* Broadcast constants:
     *   q9  = [ya.r,  ya.r,  ya.r,  ya.r]
     *   q10 = [yb.r,  yb.r,  yb.r,  yb.r]
     *   q11 = [ya.i, -ya.i,  ya.i, -ya.i]
     *   q12 = [yb.i, -yb.i,  yb.i, -yb.i]
     */
    vld1.32 {d0}, [r2]                  /* d0 = [ya.r, ya.i] */
    vld1.32 {d1}, [r3]                  /* d1 = [yb.r, yb.i] */
    vdup.32 q9, d0[0]
    vdup.32 q10, d1[0]
    vdup.32 q11, d0[1]
    vdup.32 q12, d1[1]
    /* Negate odd lanes of q11, q12 -> [y.i, -y.i, y.i, -y.i] */
    vmov.i32 d2, #0
    vmov.i32 d3, #0x80000000
    vtrn.32 d2, d3                      /* d2 = [0, 0x80000000] */
    vmov    d3, d2                      /* q1 = [0, -0.0, 0, -0.0] */
    veor    q11, q11, q1
    veor    q12, q12, q1

    lsrs    r4, r1, #1                  /* N / 2 */
    beq     .Lb5_tail

.Lb5_loop2:
    add     r2, r0, #40                 /* Butterfly B = Fout + 5 (40 bytes) */

    /* Load A[0..4] into d0,d2,d4,d6,d16 and B[0..4] into d1,d3,d5,d7,d17 */
    vld1.32 {d0}, [r0]
    vld1.32 {d1}, [r2]
    add     r3, r0, #8
    vld1.32 {d2}, [r3]
    add     lr, r2, #8
    vld1.32 {d3}, [lr]
    add     r3, r0, #16
    vld1.32 {d4}, [r3]
    add     lr, r2, #16
    vld1.32 {d5}, [lr]
    add     r3, r0, #24
    vld1.32 {d6}, [r3]
    add     lr, r2, #24
    vld1.32 {d7}, [lr]
    add     r3, r0, #32
    vld1.32 {d16}, [r3]
    add     lr, r2, #32
    vld1.32 {d17}, [lr]

    /* s7 = s1 + s4 (q13), s10 = s1 - s4 (q1) */
    vadd.f32 q13, q1, q8
    vsub.f32 q1,  q1, q8
    /* s8 = s2 + s3 (q14), s9  = s2 - s3 (q2) */
    vadd.f32 q14, q2, q3
    vsub.f32 q2,  q2, q3

    /* Fout0 = s0 + s7 + s8 */
    vadd.f32 q3, q0, q13
    vadd.f32 q3, q3, q14
    vst1.32 {d6}, [r0]
    vst1.32 {d7}, [r2]

    /* Swap (r,i) -> (i,r) in s10 (q1) and s9 (q2) */
    vrev64.32 q1, q1
    vrev64.32 q2, q2

    /* s5 = s0 + s7*ya.r + s8*yb.r (q3) */
    vmov    q3, q0
    vmla.f32 q3, q13, q9
    vmla.f32 q3, q14, q10

    /* s6 = [s10.i*ya.i + s9.i*yb.i, -s10.r*ya.i - s9.r*yb.i] (q15) */
    vmul.f32 q15, q1, q11
    vmla.f32 q15, q2, q12

    /* Fout1 = s5 - s6, Fout4 = s5 + s6 */
    vsub.f32 q8, q3, q15
    vadd.f32 q15, q3, q15
    add     r3, r0, #8
    add     lr, r2, #8
    vst1.32 {d16}, [r3]
    vst1.32 {d17}, [lr]
    add     r3, r0, #32
    add     lr, r2, #32
    vst1.32 {d30}, [r3]
    vst1.32 {d31}, [lr]

    /* s11 = s0 + s7*yb.r + s8*ya.r (q3) */
    vmov    q3, q0
    vmla.f32 q3, q13, q10
    vmla.f32 q3, q14, q9

    /* s12 = [-s10.i*yb.i + s9.i*ya.i, +s10.r*yb.i - s9.r*ya.i] (q15) */
    vmul.f32 q15, q2, q11
    vmls.f32 q15, q1, q12

    /* Fout2 = s11 + s12, Fout3 = s11 - s12 */
    vadd.f32 q8, q3, q15
    vsub.f32 q15, q3, q15
    add     r3, r0, #16
    add     lr, r2, #16
    vst1.32 {d16}, [r3]
    vst1.32 {d17}, [lr]
    add     r3, r0, #24
    add     lr, r2, #24
    vst1.32 {d30}, [r3]
    vst1.32 {d31}, [lr]

    add     r0, r0, #80
    subs    r4, r4, #1
    bne     .Lb5_loop2

.Lb5_tail:
    tst     r1, #1
    beq     .Lb5_done
    /* Single trailing butterfly in d0..d4 */
    vld1.32 {d0}, [r0]
    add     r3, r0, #8
    vld1.32 {d2}, [r3]
    add     r3, r0, #16
    vld1.32 {d4}, [r3]
    add     r3, r0, #24
    vld1.32 {d6}, [r3]
    add     r3, r0, #32
    vld1.32 {d16}, [r3]

    vadd.f32 d26, d2, d16               /* s7 */
    vsub.f32 d2,  d2, d16               /* s10 */
    vadd.f32 d28, d4, d6                /* s8 */
    vsub.f32 d4,  d4, d6                /* s9 */

    vadd.f32 d6, d0, d26
    vadd.f32 d6, d6, d28
    vst1.32 {d6}, [r0]

    vrev64.32 d2, d2
    vrev64.32 d4, d4

    vmov    d6, d0
    vmla.f32 d6, d26, d18
    vmla.f32 d6, d28, d20
    vmul.f32 d30, d2, d22
    vmla.f32 d30, d4, d24
    vsub.f32 d16, d6, d30
    vadd.f32 d30, d6, d30
    add     r3, r0, #8
    vst1.32 {d16}, [r3]
    add     r3, r0, #32
    vst1.32 {d30}, [r3]

    vmov    d6, d0
    vmla.f32 d6, d26, d20
    vmla.f32 d6, d28, d18
    vmul.f32 d30, d4, d22
    vmls.f32 d30, d2, d24
    vadd.f32 d16, d6, d30
    vsub.f32 d30, d6, d30
    add     r3, r0, #16
    vst1.32 {d16}, [r3]
    add     r3, r0, #24
    vst1.32 {d30}, [r3]

.Lb5_done:
    pop     {r4, pc}
    .size kf_bfly5_m1_neon, . - kf_bfly5_m1_neon


/* ============================================================================
 * void kf_bfly2_neon(kiss_fft_cpx *Fout, size_t fstride,
 *                    const kiss_fft_cpx *twiddles, int m, int N, int mm)
 *   r0 = Fout_beg, r1 = fstride, r2 = twiddles, r3 = m
 *   [sp+0] = N, [sp+4] = mm
 * ============================================================================ */
    .align 2
    .global kf_bfly2_neon
    .thumb_func
    .type kf_bfly2_neon, %function
kf_bfly2_neon:
    push    {r4-r10, lr}
    ldr     r4, [sp, #32]               /* r4 = N */
    ldr     r5, [sp, #36]               /* r5 = mm */
    lsl     r5, r5, #3                  /* mm_bytes = mm * 8 */
    lsl     r6, r3, #3                  /* m_bytes  = m * 8 */
    lsl     r1, r1, #3                  /* tw_step  = fstride * 8 */

.Lb2_outer:
    mov     r7, r0                      /* p0 = Fout */
    add     r8, r0, r6                  /* p1 = Fout + m */
    mov     r9, r2                      /* tw = twiddles */
    mov     r10, r3                     /* j = m */

    cmp     r10, #2
    blt     .Lb2_tail
.Lb2_loop2:
    /* Load 2 butterflies deinterleaved: d0=F0.r, d1=F0.i; d2=F1.r, d3=F1.i */
    vld2.32 {d0, d1}, [r7]
    vld2.32 {d2, d3}, [r8]
    /* Load 2 twiddles at stride r1 */
    vld1.32 {d4}, [r9], r1              /* [w0.r, w0.i] */
    vld1.32 {d5}, [r9], r1              /* [w1.r, w1.i] */
    vuzp.32 d4, d5                      /* d4 = [w0.r, w1.r], d5 = [w0.i, w1.i] */

    /* t = F1 * tw */
    vmul.f32 d16, d2, d4
    vmls.f32 d16, d3, d5                /* t.r = F1.r*w.r - F1.i*w.i */
    vmul.f32 d17, d2, d5
    vmla.f32 d17, d3, d4                /* t.i = F1.r*w.i + F1.i*w.r */

    vsub.f32 d2, d0, d16
    vsub.f32 d3, d1, d17
    vadd.f32 d0, d0, d16
    vadd.f32 d1, d1, d17

    vst2.32 {d0, d1}, [r7]!
    vst2.32 {d2, d3}, [r8]!

    sub     r10, r10, #2
    cmp     r10, #2
    bge     .Lb2_loop2

.Lb2_tail:
    cmp     r10, #0
    beq     .Lb2_next
    /* Single trailing butterfly (e.g. j=4 when m=5) */
    vld1.32 {d0}, [r7]                  /* [F0.r, F0.i] -> s0, s1 */
    vld1.32 {d1}, [r8]                  /* [F1.r, F1.i] -> s2, s3 */
    vld1.32 {d2}, [r9]                  /* [w.r,  w.i]  -> s4, s5 */
    vmul.f32 s6, s2, s4
    vmls.f32 s6, s3, s5                 /* t.r */
    vmul.f32 s7, s2, s5
    vmla.f32 s7, s3, s4                 /* t.i */
    vsub.f32 s2, s0, s6
    vsub.f32 s3, s1, s7
    vadd.f32 s0, s0, s6
    vadd.f32 s1, s1, s7
    vst1.32 {d0}, [r7]
    vst1.32 {d1}, [r8]

.Lb2_next:
    add     r0, r0, r5
    subs    r4, r4, #1
    bne     .Lb2_outer

    pop     {r4-r10, pc}
    .size kf_bfly2_neon, . - kf_bfly2_neon


/* ============================================================================
 * void kf_bfly4_neon(kiss_fft_cpx *Fout, size_t fstride,
 *                    const kiss_fft_cpx *twiddles, int m, int N, int mm,
 *                    int inverse)
 *   r0 = Fout_beg, r1 = fstride, r2 = twiddles, r3 = m
 *   [sp+0] = N, [sp+4] = mm, [sp+8] = inverse
 *
 *   Processes 2 radix-4 butterflies per iteration in d0-d7 / d16-d31
 *   (zero d8-d15, zero stack spills). Handles m=10 (5x2) & m=40 (20x2) with
 *   zero tail!
 * ============================================================================ */
    .align 2
    .global kf_bfly4_neon
    .thumb_func
    .type kf_bfly4_neon, %function
kf_bfly4_neon:
    push    {r4-r11, lr}
    ldr     r4, [sp, #36]               /* r4 = N */
    ldr     r5, [sp, #40]               /* r5 = mm */
    ldr     r6, [sp, #44]               /* r6 = inverse */
    lsl     r5, r5, #3                  /* mm_bytes = mm * 8 */
    lsl     r1, r1, #3                  /* tw1_step = fstride * 8 */

    /* Save m_bytes in r12, tw2_step = 2*r1, tw3_step = 3*r1 */
    lsl     r12, r3, #3                 /* m_bytes = m * 8 */

    cmp     r6, #0
    bne     .Lb4_inv_outer

/* ---- Forward radix-4 ---- */
.Lb4_fwd_outer:
    mov     r7, r0                      /* p0 = Fout */
    add     r8, r7, r12                 /* p1 = Fout + m */
    add     r9, r8, r12                 /* p2 = Fout + 2*m */
    add     r10, r9, r12                /* p3 = Fout + 3*m */
    mov     r11, r2                     /* tw1 */
    mov     r6, r2                      /* tw2 */
    mov     lr, r2                      /* tw3 */

    push    {r0, r3, r4}
    /* r0 = j = m >> 1 (number of pairs); r3 = tw2_step; r4 = tw3_step */
    lsrs    r0, r3, #1
    lsl     r3, r1, #1                  /* tw2_step = 2 * tw1_step */
    add     r4, r3, r1                  /* tw3_step = 3 * tw1_step */
    beq     .Lb4_fwd_end_inner

.Lb4_fwd_loop2:
    vld2.32 {d0, d1}, [r7]              /* F0.r, F0.i */
    vld2.32 {d2, d3}, [r8]              /* F1.r, F1.i */
    vld2.32 {d4, d5}, [r9]              /* F2.r, F2.i */
    vld2.32 {d6, d7}, [r10]             /* F3.r, F3.i */

    /* s0 = F1 * tw1 -> d18, d19 */
    vld1.32 {d16}, [r11], r1
    vld1.32 {d17}, [r11], r1
    vuzp.32 d16, d17
    vmul.f32 d18, d2, d16
    vmls.f32 d18, d3, d17
    vmul.f32 d19, d2, d17
    vmla.f32 d19, d3, d16

    /* s1 = F2 * tw2 -> d20, d21 */
    vld1.32 {d16}, [r6], r3
    vld1.32 {d17}, [r6], r3
    vuzp.32 d16, d17
    vmul.f32 d20, d4, d16
    vmls.f32 d20, d5, d17
    vmul.f32 d21, d4, d17
    vmla.f32 d21, d5, d16

    /* s2 = F3 * tw3 -> d22, d23 */
    vld1.32 {d16}, [lr], r4
    vld1.32 {d17}, [lr], r4
    vuzp.32 d16, d17
    vmul.f32 d22, d6, d16
    vmls.f32 d22, d7, d17
    vmul.f32 d23, d6, d17
    vmla.f32 d23, d7, d16

    /* s5 = F0 - s1 (d24, d25); F0 += s1 (d0, d1) */
    vsub.f32 d24, d0, d20
    vsub.f32 d25, d1, d21
    vadd.f32 d0,  d0, d20
    vadd.f32 d1,  d1, d21

    /* s3 = s0 + s2 (d26, d27); s4 = s0 - s2 (d28, d29) */
    vadd.f32 d26, d18, d22
    vadd.f32 d27, d19, d23
    vsub.f32 d28, d18, d22
    vsub.f32 d29, d19, d23

    /* F2 = F0 - s3; F0 = F0 + s3 */
    vsub.f32 d4, d0, d26
    vsub.f32 d5, d1, d27
    vadd.f32 d0, d0, d26
    vadd.f32 d1, d1, d27

    /* Forward: F1 = (s5.r + s4.i, s5.i - s4.r); F3 = (s5.r - s4.i, s5.i + s4.r) */
    vadd.f32 d2, d24, d29
    vsub.f32 d3, d25, d28
    vsub.f32 d6, d24, d29
    vadd.f32 d7, d25, d28

    vst2.32 {d0, d1}, [r7]!
    vst2.32 {d2, d3}, [r8]!
    vst2.32 {d4, d5}, [r9]!
    vst2.32 {d6, d7}, [r10]!

    subs    r0, r0, #1
    bne     .Lb4_fwd_loop2

.Lb4_fwd_end_inner:
    pop     {r0, r3, r4}
    add     r0, r0, r5
    subs    r4, r4, #1
    bne     .Lb4_fwd_outer

    pop     {r4-r11, pc}

/* ---- Inverse radix-4 ---- */
.Lb4_inv_outer:
    mov     r7, r0                      /* p0 = Fout */
    add     r8, r7, r12                 /* p1 = Fout + m */
    add     r9, r8, r12                 /* p2 = Fout + 2*m */
    add     r10, r9, r12                /* p3 = Fout + 3*m */
    mov     r11, r2                     /* tw1 */
    mov     r6, r2                      /* tw2 */
    mov     lr, r2                      /* tw3 */

    push    {r0, r3, r4}
    lsrs    r0, r3, #1
    lsl     r3, r1, #1
    add     r4, r3, r1
    beq     .Lb4_inv_end_inner

.Lb4_inv_loop2:
    vld2.32 {d0, d1}, [r7]
    vld2.32 {d2, d3}, [r8]
    vld2.32 {d4, d5}, [r9]
    vld2.32 {d6, d7}, [r10]

    /* s0 = F1 * tw1 -> d18, d19 */
    vld1.32 {d16}, [r11], r1
    vld1.32 {d17}, [r11], r1
    vuzp.32 d16, d17
    vmul.f32 d18, d2, d16
    vmls.f32 d18, d3, d17
    vmul.f32 d19, d2, d17
    vmla.f32 d19, d3, d16

    /* s1 = F2 * tw2 -> d20, d21 */
    vld1.32 {d16}, [r6], r3
    vld1.32 {d17}, [r6], r3
    vuzp.32 d16, d17
    vmul.f32 d20, d4, d16
    vmls.f32 d20, d5, d17
    vmul.f32 d21, d4, d17
    vmla.f32 d21, d5, d16

    /* s2 = F3 * tw3 -> d22, d23 */
    vld1.32 {d16}, [lr], r4
    vld1.32 {d17}, [lr], r4
    vuzp.32 d16, d17
    vmul.f32 d22, d6, d16
    vmls.f32 d22, d7, d17
    vmul.f32 d23, d6, d17
    vmla.f32 d23, d7, d16

    /* s5 = F0 - s1; F0 += s1 */
    vsub.f32 d24, d0, d20
    vsub.f32 d25, d1, d21
    vadd.f32 d0,  d0, d20
    vadd.f32 d1,  d1, d21

    /* s3 = s0 + s2; s4 = s0 - s2 */
    vadd.f32 d26, d18, d22
    vadd.f32 d27, d19, d23
    vsub.f32 d28, d18, d22
    vsub.f32 d29, d19, d23

    /* F2 = F0 - s3; F0 = F0 + s3 */
    vsub.f32 d4, d0, d26
    vsub.f32 d5, d1, d27
    vadd.f32 d0, d0, d26
    vadd.f32 d1, d1, d27

    /* Inverse: F1 = (s5.r - s4.i, s5.i + s4.r); F3 = (s5.r + s4.i, s5.i - s4.r) */
    vsub.f32 d2, d24, d29
    vadd.f32 d3, d25, d28
    vadd.f32 d6, d24, d29
    vsub.f32 d7, d25, d28

    vst2.32 {d0, d1}, [r7]!
    vst2.32 {d2, d3}, [r8]!
    vst2.32 {d4, d5}, [r9]!
    vst2.32 {d6, d7}, [r10]!

    subs    r0, r0, #1
    bne     .Lb4_inv_loop2

.Lb4_inv_end_inner:
    pop     {r0, r3, r4}
    add     r0, r0, r5
    subs    r4, r4, #1
    bne     .Lb4_inv_outer

    pop     {r4-r11, pc}
    .size kf_bfly4_neon, . - kf_bfly4_neon


/* ============================================================================
 * int kiss_fftr2_unpack_neon(const kiss_fft_cpx *tmpbuf,
 *                            const kiss_fft_cpx *super_twiddles,
 *                            float *freqdata, int ncfft)
 *   Processes k = 1 .. 4*cnt in 4-wide NEON blocks (cnt = (ncfft/2 - 1) >> 2).
 *   Returns next k (= 1 + 4*cnt) for scalar tail (including k = ncfft/2).
 *   Caller-saved NEON regs only: q0-q3, q8-q15 (NEVER touches d8-d15).
 *   r0 = tmpbuf, r1 = super_twiddles, r2 = freqdata, r3 = ncfft
 * ============================================================================ */
    .align 2
    .global kiss_fftr2_unpack_neon
    .thumb_func
    .type kiss_fftr2_unpack_neon, %function
kiss_fftr2_unpack_neon:
    push    {r4-r7, lr}
    lsrs    r4, r3, #1                  /* ncfft / 2 */
    subs    r4, r4, #1
    lsrs    r4, r4, #2                  /* cnt = (ncfft/2 - 1) >> 2 */
    beq     .Lfftr2_ret1

    /* p_lo  = &tmpbuf[1]                  (r0 + 8)
     * p_hi  = &tmpbuf[ncfft - 4]          (r0 + (ncfft - 4)*8)
     * p_tw  = &super_twiddles[1]          (r1 + 8)
     * o_lo  = &freqdata[1]                (r2 + 4)
     * o_hi  = &freqdata[2*(ncfft - 4)-1]  (r2 + (2*ncfft - 9)*4)
     */
    add     r5, r0, r3, lsl #3          /* &tmpbuf[ncfft] */
    sub     r5, r5, #32                 /* p_hi = &tmpbuf[ncfft - 4] */
    add     r0, r0, #8                  /* p_lo = &tmpbuf[1] */
    add     r1, r1, #8                  /* p_tw = &super_twiddles[1] */
    add     r6, r2, r3, lsl #3          /* &freqdata[2*ncfft] */
    sub     r6, r6, #36                 /* o_hi = &freqdata[2*ncfft - 9] */
    add     r2, r2, #4                  /* o_lo = &freqdata[1] */
    mov     r7, r4                      /* save cnt for return value */

.Lfftr2_loop:
    vld2.32 {d0, d1, d2, d3}, [r0]!     /* q0 = a.r, q1 = a.i */
    vld2.32 {d4, d5, d6, d7}, [r5]      /* q2 = b.r[3..0], q3 = b.i[3..0] */
    sub     r5, r5, #32
    vrev64.32 d4, d4
    vrev64.32 d5, d5
    vswp    d4, d5                      /* q2 = b.r[0..3] */
    vrev64.32 d6, d6
    vrev64.32 d7, d7
    vswp    d6, d7                      /* q3 = b.i[0..3] */

    vld2.32 {d16, d17, d18, d19}, [r1]! /* q8 = tw.r, q9 = tw.i */

    vadd.f32 q10, q0, q2                /* f1kr = a.r + b.r */
    vsub.f32 q11, q1, q3                /* f1ki = a.i - b.i */
    vsub.f32 q12, q0, q2                /* f2kr = a.r - b.r */
    vadd.f32 q13, q1, q3                /* f2ki = a.i + b.i */

    vmul.f32 q14, q12, q8               /* twr = f2kr * tr */
    vmls.f32 q14, q13, q9               /*     - f2ki * ti */
    vmul.f32 q15, q13, q8               /* twi = f2ki * tr */
    vmla.f32 q15, q12, q9               /*     + f2kr * ti */

    vmov.f32 q8, #0.5                   /* 0.5f */

    vadd.f32 q0, q10, q14               /* f1kr + twr */
    vadd.f32 q1, q11, q15               /* f1ki + twi */
    vmul.f32 q0, q0, q8
    vmul.f32 q1, q1, q8
    vst2.32 {d0, d1, d2, d3}, [r2]!     /* freqdata[2*k-1 .. 2*k+6] */

    vsub.f32 q2, q10, q14               /* f1kr - twr */
    vsub.f32 q3, q15, q11               /* twi - f1ki */
    vmul.f32 q2, q2, q8
    vmul.f32 q3, q3, q8
    vrev64.32 d4, d4
    vrev64.32 d5, d5
    vswp    d4, d5
    vrev64.32 d6, d6
    vrev64.32 d7, d7
    vswp    d6, d7
    vst2.32 {d4, d5, d6, d7}, [r6]
    sub     r6, r6, #32

    subs    r4, r4, #1
    bne     .Lfftr2_loop

    lsl     r0, r7, #2
    adds    r0, r0, #1                  /* return 1 + 4*cnt */
    pop     {r4-r7, pc}

.Lfftr2_ret1:
    movs    r0, #1
    pop     {r4-r7, pc}
    .size kiss_fftr2_unpack_neon, . - kiss_fftr2_unpack_neon


/* ============================================================================
 * int kiss_fftri2_pack_neon(const float *freqdata,
 *                           const kiss_fft_cpx *super_twiddles,
 *                           kiss_fft_cpx *tmpbuf, int ncfft)
 *   Processes k = 1 .. 4*cnt in 4-wide NEON blocks (cnt = (ncfft/2 - 1) >> 2).
 *   Returns next k (= 1 + 4*cnt) for scalar tail.
 *   r0 = freqdata, r1 = super_twiddles, r2 = tmpbuf, r3 = ncfft
 * ============================================================================ */
    .align 2
    .global kiss_fftri2_pack_neon
    .thumb_func
    .type kiss_fftri2_pack_neon, %function
kiss_fftri2_pack_neon:
    push    {r4-r7, lr}
    lsrs    r4, r3, #1
    subs    r4, r4, #1
    lsrs    r4, r4, #2                  /* cnt = (ncfft/2 - 1) >> 2 */
    beq     .Lfftri2_ret1

    /* f_lo  = &freqdata[1]                (r0 + 4)
     * f_hi  = &freqdata[2*ncfft - 9]      (r0 + (2*ncfft - 9)*4)
     * p_tw  = &super_twiddles[1]          (r1 + 8)
     * t_lo  = &tmpbuf[1]                  (r2 + 8)
     * t_hi  = &tmpbuf[ncfft - 4]          (r2 + (ncfft - 4)*8)
     */
    add     r5, r0, r3, lsl #3          /* &freqdata[2*ncfft] */
    sub     r5, r5, #36                 /* f_hi = &freqdata[2*ncfft - 9] */
    add     r0, r0, #4                  /* f_lo = &freqdata[1] */
    add     r1, r1, #8                  /* p_tw = &super_twiddles[1] */
    add     r6, r2, r3, lsl #3          /* &tmpbuf[ncfft] */
    sub     r6, r6, #32                 /* t_hi = &tmpbuf[ncfft - 4] */
    add     r2, r2, #8                  /* t_lo = &tmpbuf[1] */
    mov     r7, r4

.Lfftri2_loop:
    vld2.32 {d0, d1, d2, d3}, [r0]!     /* q0 = fk.r, q1 = fk.i */
    vld2.32 {d4, d5, d6, d7}, [r5]      /* q2 = fnk.r[3..0], q3 = fnk.i[3..0] */
    sub     r5, r5, #32
    vrev64.32 d4, d4
    vrev64.32 d5, d5
    vswp    d4, d5
    vrev64.32 d6, d6
    vrev64.32 d7, d7
    vswp    d6, d7

    vld2.32 {d16, d17, d18, d19}, [r1]! /* q8 = tw.r, q9 = tw.i */

    /* fnkc = (fnk.r, -fnk.i):
     * fek = fk + fnkc = (fk.r + fnk.r, fk.i - fnk.i)
     * tmp = fk - fnkc = (fk.r - fnk.r, fk.i + fnk.i)
     */
    vadd.f32 q10, q0, q2                /* fek.r */
    vsub.f32 q11, q1, q3                /* fek.i */
    vsub.f32 q12, q0, q2                /* tmp.r */
    vadd.f32 q13, q1, q3                /* tmp.i */

    vmul.f32 q14, q12, q8               /* fok.r = tmp.r * tr - tmp.i * ti */
    vmls.f32 q14, q13, q9
    vmul.f32 q15, q13, q8               /* fok.i = tmp.i * tr + tmp.r * ti */
    vmla.f32 q15, q12, q9

    vadd.f32 q0, q10, q14               /* tmpbuf[k].r = fek.r + fok.r */
    vadd.f32 q1, q11, q15               /* tmpbuf[k].i = fek.i + fok.i */
    vst2.32 {d0, d1, d2, d3}, [r2]!

    vsub.f32 q2, q10, q14               /* tmpbuf[ncfft-k].r = fek.r - fok.r */
    vsub.f32 q3, q15, q11               /* tmpbuf[ncfft-k].i = fok.i - fek.i */
    vrev64.32 d4, d4
    vrev64.32 d5, d5
    vswp    d4, d5
    vrev64.32 d6, d6
    vrev64.32 d7, d7
    vswp    d6, d7
    vst2.32 {d4, d5, d6, d7}, [r6]
    sub     r6, r6, #32

    subs    r4, r4, #1
    bne     .Lfftri2_loop

    lsl     r0, r7, #2
    adds    r0, r0, #1
    pop     {r4-r7, pc}

.Lfftri2_ret1:
    movs    r0, #1
    pop     {r4-r7, pc}
    .size kiss_fftri2_pack_neon, . - kiss_fftri2_pack_neon
