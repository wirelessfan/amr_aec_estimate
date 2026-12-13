#ifndef RV32_ACE_H
#define RV32_ACE_H

#include <stdint.h>
#include <string.h>

/*
 * AndesCore D25F ACE (Andes Custom Extension) Prototype Intrinsics for RV32IMAFDC.
 * Emits raw RISC-V custom-0 (0x0b) & custom-1 (0x2b) R-type instructions via GCC `.insn r`,
 * requiring ZERO GCC/binutils modifications.
 *
 * Matching QEMU patch kit: patches/qemu-andes-ace/
 *
 * Instruction Encoding Table:
 *   Group A (Fixed-Point Q15 FIR / AMR-WB, opcode = custom-0 = 0x0b):
 *     ace.kmada   rd, rs1, rs2   f3=0, f7=0x00  rd = sat32(rd + s16(rs1.lo)*s16(rs2.lo) + s16(rs1.hi)*s16(rs2.hi))
 *     ace.kaddw   rd, rs1, rs2   f3=1, f7=0x00  rd = sat32((int64_t)rs1 + (int64_t)rs2)
 *
 *   Group B (Packed 64-bit Complex F32 MDF / FFT, opcode = custom-1 = 0x2b):
 *     Complex float pair packed in a 64-bit D-ext FP register: lo32 = re, hi32 = im.
 *     ace.cmac.f32   fd, fs1, fs2   f3=0, f7=0x00  fd += fs1 * fs2         (+1 extra RTL cycle in CSR 0x7C0)
 *     ace.cmacc.f32  fd, fs1, fs2   f3=1, f7=0x00  fd += fs1 * conj(fs2)   (+1 extra RTL cycle in CSR 0x7C0)
 *     ace.cmagsq.f32 fd, fs1, f0    f3=2, f7=0x00  fd.re += fs1.re^2 + fs1.im^2
 *
 *   Custom CSR:
 *     0x7C0 (CSR_ACE_EXTRA_CYC): read-only M-mode counter of multi-cycle ACE penalties.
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

typedef double ace_cfloat_t; /* 64-bit FP register holding {float re (lo32), float im (hi32)} */

static inline ace_cfloat_t ace_pack_cf(float re, float im) {
    uint32_t r, i;
    uint64_t u;
    ace_cfloat_t d;
    memcpy(&r, &re, 4);
    memcpy(&i, &im, 4);
    u = ((uint64_t)i << 32) | (uint64_t)r;
    memcpy(&d, &u, 8);
    return d;
}

static inline ace_cfloat_t ace_load_cf(const float *p) {
    ace_cfloat_t d;
    memcpy(&d, p, 8);
    return d;
}

static inline void ace_store_cf(float *p, ace_cfloat_t d) {
    memcpy(p, &d, 8);
}

static inline float ace_cf_re(ace_cfloat_t d) {
    uint64_t u;
    uint32_t r;
    float re;
    memcpy(&u, &d, 8);
    r = (uint32_t)(u & 0xFFFFFFFFu);
    memcpy(&re, &r, 4);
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

static inline uint32_t ace_read_extra_cycles(void) {
    uint32_t c;
    __asm__ volatile ("csrr %0, 0x7c0" : "=r"(c));
    return c;
}

#endif /* __riscv && RV32_ACE */

#endif /* RV32_ACE_H */
