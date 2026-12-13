#ifndef RV32_ACE_H
#define RV32_ACE_H

#include <stdint.h>
#include <string.h>

/*
 * AndesCore D25F ACE (Andes Custom Extension) Prototype v2 Intrinsics for RV32IMAFDC.
 * Emits raw RISC-V custom-0 (0x0b) & custom-1 (0x2b) R/R4-type instructions via GCC `.insn`,
 * requiring ZERO GCC/binutils modifications.
 *
 * Matching QEMU 10.2.x patch kit: patches/qemu-andes-ace/
 *
 * Instruction Encoding Table (v2 Prototype: 12 instructions):
 *   Group A (Fixed-Point Q15 FIR / AMR-WB, opcode = custom-0 = 0x0b):
 *     ace.kmada   rd, rs1, rs2   f3=0, f7=0x00  rd = sat32(rd + s16(rs1.lo)*s16(rs2.lo) + s16(rs1.hi)*s16(rs2.hi))
 *                                               (increments CSR 0x7C1 if 1-tap mid OR 2-tap sum overflows int32)
 *     ace.kaddw   rd, rs1, rs2   f3=1, f7=0x00  rd = sat32((int64_t)rs1 + (int64_t)rs2)
 *
 *   Group B (Packed 64-bit Complex F32 MDF / FFT, opcode = custom-1 = 0x2b):
 *     Complex float pair packed in a 64-bit D-ext FP register: lo32 = re, hi32 = im.
 *     ace.cmac.f32   fd, fs1, fs2      f3=0, f7=0x00  fd += fs1 * fs2                   (+1 extra cyc in 0x7C0)
 *     ace.cmacc.f32  fd, fs1, fs2      f3=1, f7=0x00  fd += fs1 * conj(fs2)             (+1 extra cyc in 0x7C0)
 *     ace.cmagsq.f32 fd, fs1, fs1      f3=2, f7=0x00  fd.re += fs1.re^2 + fs1.im^2
 *     ace.bfly2.f32  fd, fs1, fs2, fs3 f3=3, f2=0x00  t=fs2*fs3; fd=fs1+t; ACR=fs1-t    (+1 extra cyc in 0x7C0)
 *     ace.mvbfly.f32 fd                f3=4, f7=0x00  fd = ACR_BFLY
 *     ace.cmul.f32   fd, fs1, fs2      f3=5, f7=0x00  fd = fs1 * fs2                    (+1 extra cyc in 0x7C0)
 *     ace.cadd.f32   fd, fs1, fs2      f3=6, f7=0x00  fd = fs1 + fs2
 *     ace.caddj.f32  fd, fs1, fs2      f3=6, f7=0x01  fd = fs1 + j*fs2 = {r1-i2, i1+r2}
 *     ace.csub.f32   fd, fs1, fs2      f3=7, f7=0x00  fd = fs1 - fs2
 *     ace.csubj.f32  fd, fs1, fs2      f3=7, f7=0x01  fd = fs1 - j*fs2 = {r1+i2, i1-r2}
 *
 *   Custom CSRs (read-only M-mode):
 *     0x7C0 (CSR_ACE_EXTRA_CYC):  counter of multi-cycle ACE penalties (+1 per cmac/cmacc/cmul/bfly2)
 *     0x7C1 (CSR_ACE_SAT_EVENTS): counter of ace.kmada saturation/intermediate-overflow events
 *                                 (0 across TS 26.174 proves 2-tap kmada == 1-tap L_mac)
 */

#if defined(__riscv) && defined(RV32_ACE)

static inline int32_t ace_kmada(int32_t acc, uint32_t pair_a, uint32_t pair_b) {
    __asm__ volatile (
        ".insn r 0x0b, 0, 0x00, %0, %1, %2"
        : "+r"(acc)
        : "r"(pair_a), "r"(pair_b)
    );
    return acc;
}

static inline int32_t ace_kaddw(int32_t a, int32_t b) {
    int32_t out;
    __asm__ volatile (
        ".insn r 0x0b, 1, 0x00, %0, %1, %2"
        : "=r"(out)
        : "r"(a), "r"(b)
    );
    return out;
}

typedef struct __attribute__((may_alias)) { int16_t lo, hi; } ace_s16x2_mem_t;

/*
 * Direct 32-bit word load for packed {int16_t lo, int16_t hi}.
 * AndesCore D25F hardware and QEMU rv32 support 2-byte-aligned lw natively;
 * avoids GCC's conservative memcpy byte/halfword expansion (+36% overhead in v1).
 */
static inline uint32_t ace_load_s16x2(const int16_t *p) {
    uint32_t v;
    const ace_s16x2_mem_t *m = (const ace_s16x2_mem_t *)p;
    __asm__ ("lw %0, %1" : "=r"(v) : "m"(*m));
    return v;
}

typedef double ace_cfloat_t; /* 64-bit FP register holding {float re (lo32), float im (hi32)} */
typedef struct __attribute__((may_alias)) { float re, im; } ace_cf_mem_t;

static inline ace_cfloat_t ace_zero_cf(void) {
    /* IEEE-754 +0.0 (double) is 0x00000000_00000000 == {+0.0f, +0.0f}. */
    return 0.0;
}

static inline ace_cfloat_t ace_pack_cf(float re, float im) {
    ace_cf_mem_t tmp = { re, im };
    ace_cfloat_t d;
    __asm__ ("fld %0, %1" : "=f"(d) : "m"(tmp));
    return d;
}

/*
 * Direct 64-bit FP load/store for packed complex floats {re, im}.
 * AndesCore D25F hardware and QEMU rv32 support 4-byte-aligned fld/fsd natively;
 * avoids GCC's conservative byte-by-byte memcpy stack bounce on -mstrict-align targets.
 */
static inline ace_cfloat_t ace_load_cf(const float *p) {
    ace_cfloat_t d;
    const ace_cf_mem_t *m = (const ace_cf_mem_t *)p;
    __asm__ ("fld %0, %1" : "=f"(d) : "m"(*m));
    return d;
}

static inline void ace_store_cf(float *p, ace_cfloat_t d) {
    ace_cf_mem_t *m = (ace_cf_mem_t *)p;
    __asm__ ("fsd %1, %0" : "=m"(*m) : "f"(d));
}

/* Load a single float into lo32 of a 64-bit FP register (hi32 is NaN-boxed; ignored by cmagsq). */
static inline ace_cfloat_t ace_load_cf_re(const float *p) {
    ace_cfloat_t d;
    __asm__ ("flw %0, %1" : "=f"(d) : "m"(*p));
    return d;
}

/* Store lo32 (re) of a 64-bit FP register directly to float *p via FSW (zero stack bounce). */
static inline void ace_store_cf_re(float *p, ace_cfloat_t d) {
    __asm__ ("fsw %1, %0" : "=m"(*p) : "f"(d));
}

static inline float ace_cf_re(ace_cfloat_t d) {
    float re;
    __asm__ ("fsw %1, %0" : "=m"(re) : "f"(d));
    return re;
}

static inline ace_cfloat_t ace_cmac_f32(ace_cfloat_t acc, ace_cfloat_t a, ace_cfloat_t b) {
    __asm__ volatile (
        ".insn r 0x2b, 0, 0x00, %0, %1, %2"
        : "+f"(acc)
        : "f"(a), "f"(b)
    );
    return acc;
}

static inline ace_cfloat_t ace_cmacc_f32(ace_cfloat_t acc, ace_cfloat_t a, ace_cfloat_t b) {
    __asm__ volatile (
        ".insn r 0x2b, 1, 0x00, %0, %1, %2"
        : "+f"(acc)
        : "f"(a), "f"(b)
    );
    return acc;
}

static inline ace_cfloat_t ace_cmagsq_f32(ace_cfloat_t acc, ace_cfloat_t a) {
    __asm__ volatile (
        ".insn r 0x2b, 2, 0x00, %0, %1, %1"
        : "+f"(acc)
        : "f"(a)
    );
    return acc;
}

/* v2: Radix-2 butterfly: returns a + b*w and writes a - b*w to ACR_BFLY */
static inline ace_cfloat_t ace_bfly2_f32(ace_cfloat_t a, ace_cfloat_t b, ace_cfloat_t w) {
    ace_cfloat_t out;
    __asm__ volatile (
        ".insn r4 0x2b, 3, 0, %0, %1, %2, %3"
        : "=f"(out)
        : "f"(a), "f"(b), "f"(w)
    );
    return out;
}

/* v2: Read ACR_BFLY (a - b*w from immediately preceding ace.bfly2.f32) */
static inline ace_cfloat_t ace_mvbfly_f32(void) {
    ace_cfloat_t out;
    __asm__ volatile (
        ".insn r 0x2b, 4, 0x00, %0, x0, x0"
        : "=f"(out)
    );
    return out;
}

/* v2: Packed complex multiply a * b */
static inline ace_cfloat_t ace_cmul_f32(ace_cfloat_t a, ace_cfloat_t b) {
    ace_cfloat_t out;
    __asm__ volatile (
        ".insn r 0x2b, 5, 0x00, %0, %1, %2"
        : "=f"(out)
        : "f"(a), "f"(b)
    );
    return out;
}

/* v2: Packed complex add a + b */
static inline ace_cfloat_t ace_cadd_f32(ace_cfloat_t a, ace_cfloat_t b) {
    ace_cfloat_t out;
    __asm__ volatile (
        ".insn r 0x2b, 6, 0x00, %0, %1, %2"
        : "=f"(out)
        : "f"(a), "f"(b)
    );
    return out;
}

/* v2: Packed complex add with +j rotation: a + j*b = {a.re - b.im, a.im + b.re} */
static inline ace_cfloat_t ace_caddj_f32(ace_cfloat_t a, ace_cfloat_t b) {
    ace_cfloat_t out;
    __asm__ volatile (
        ".insn r 0x2b, 6, 0x01, %0, %1, %2"
        : "=f"(out)
        : "f"(a), "f"(b)
    );
    return out;
}

/* v2: Packed complex sub a - b */
static inline ace_cfloat_t ace_csub_f32(ace_cfloat_t a, ace_cfloat_t b) {
    ace_cfloat_t out;
    __asm__ volatile (
        ".insn r 0x2b, 7, 0x00, %0, %1, %2"
        : "=f"(out)
        : "f"(a), "f"(b)
    );
    return out;
}

/* v2: Packed complex sub with -j rotation: a - j*b = {a.re + b.im, a.im - b.re} */
static inline ace_cfloat_t ace_csubj_f32(ace_cfloat_t a, ace_cfloat_t b) {
    ace_cfloat_t out;
    __asm__ volatile (
        ".insn r 0x2b, 7, 0x01, %0, %1, %2"
        : "=f"(out)
        : "f"(a), "f"(b)
    );
    return out;
}

static inline uint32_t ace_read_extra_cycles(void) {
    uint32_t c;
    __asm__ volatile ("csrr %0, 0x7c0" : "=r"(c));
    return c;
}

static inline uint32_t ace_read_sat_events(void) {
    uint32_t c;
    __asm__ volatile ("csrr %0, 0x7c1" : "=r"(c));
    return c;
}

#endif /* __riscv && RV32_ACE */

#endif /* RV32_ACE_H */
