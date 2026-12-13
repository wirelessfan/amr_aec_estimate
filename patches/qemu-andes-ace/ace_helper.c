/*
 * AndesCore D25F ACE Prototype v2 Runtime Helpers (for QEMU 10.2.x target/riscv/)
 * Copy to: target/riscv/ace_helper.c
 * Register in target/riscv/meson.build (riscv_ss.add(files('ace_helper.c')))
 * and declare in target/riscv/helper.h.
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/helper-proto.h"
#include <string.h>

static inline int32_t sat32_i64(int64_t v)
{
    if (v > (int64_t)INT32_MAX) {
        return INT32_MAX;
    }
    if (v < (int64_t)INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)v;
}

static inline void unpack_cf(uint64_t u, float *re, float *im)
{
    uint32_t r = (uint32_t)(u & 0xFFFFFFFFu);
    uint32_t i = (uint32_t)(u >> 32);
    memcpy(re, &r, 4);
    memcpy(im, &i, 4);
}

static inline uint64_t pack_cf(float re, float im)
{
    uint32_t r, i;
    memcpy(&r, &re, 4);
    memcpy(&i, &im, 4);
    return ((uint64_t)i << 32) | (uint64_t)r;
}

/*
 * Group A: ace.kmada (1-cycle pipelined -> +0 extra cycles)
 * Checks BOTH intermediate 1-tap sum (`mid`) and final 2-tap sum (`sum`) against
 * [INT32_MIN, INT32_MAX] and increments env->ace_sat_events (CSR 0x7C1) on any
 * overflow, so sat_events == 0 empirically proves 2-tap kmada == 1-tap L_mac.
 */
target_ulong HELPER(ace_kmada)(CPURISCVState *env,
                               target_ulong acc,
                               target_ulong s1,
                               target_ulong s2)
{
    int16_t a0 = (int16_t)(s1 & 0xFFFFu);
    int16_t a1 = (int16_t)((s1 >> 16) & 0xFFFFu);
    int16_t b0 = (int16_t)(s2 & 0xFFFFu);
    int16_t b1 = (int16_t)((s2 >> 16) & 0xFFFFu);
    int64_t mid = (int64_t)(int32_t)acc + (int64_t)a0 * (int64_t)b0;
    int64_t sum = mid + (int64_t)a1 * (int64_t)b1;

    if (mid > (int64_t)INT32_MAX || mid < (int64_t)INT32_MIN ||
        sum > (int64_t)INT32_MAX || sum < (int64_t)INT32_MIN) {
        env->ace_sat_events += 1;
    }
    return (target_ulong)(uint32_t)sat32_i64(sum);
}

/* Group A: ace.kaddw (1-cycle -> +0 extra cycles) */
target_ulong HELPER(ace_kaddw)(CPURISCVState *env,
                               target_ulong s1,
                               target_ulong s2)
{
    (void)env;
    int64_t sum = (int64_t)(int32_t)s1 + (int64_t)(int32_t)s2;
    return (target_ulong)(uint32_t)sat32_i64(sum);
}

/* Group B: ace.cmac.f32 (2-cycle pipelined FMA -> +1 extra cycle in CSR 0x7C0) */
uint64_t HELPER(ace_cmac_f32)(CPURISCVState *env,
                              uint64_t acc,
                              uint64_t s1,
                              uint64_t s2)
{
    float cr, ci, ar, ai, br, bi;
    unpack_cf(acc, &cr, &ci);
    unpack_cf(s1,  &ar, &ai);
    unpack_cf(s2,  &br, &bi);
    cr += ar * br - ai * bi;
    ci += ar * bi + ai * br;
    env->ace_extra_cycles += 1;
    return pack_cf(cr, ci);
}

/* Group B: ace.cmacc.f32 (conjugate: s1 * conj(s2), 2-cycle -> +1 extra cycle) */
uint64_t HELPER(ace_cmacc_f32)(CPURISCVState *env,
                               uint64_t acc,
                               uint64_t s1,
                               uint64_t s2)
{
    float cr, ci, ar, ai, br, bi;
    unpack_cf(acc, &cr, &ci);
    unpack_cf(s1,  &ar, &ai);
    unpack_cf(s2,  &br, &bi);
    cr += ar * br + ai * bi;
    ci += ai * br - ar * bi;
    env->ace_extra_cycles += 1;
    return pack_cf(cr, ci);
}

/* Group B: ace.cmagsq.f32 (lo32 += re^2 + im^2, 1-cycle -> +0 extra cycles) */
uint64_t HELPER(ace_cmagsq_f32)(CPURISCVState *env,
                                uint64_t acc,
                                uint64_t s1)
{
    (void)env;
    float cr, ci, ar, ai;
    unpack_cf(acc, &cr, &ci);
    unpack_cf(s1,  &ar, &ai);
    cr += ar * ar + ai * ai;
    return pack_cf(cr, ci);
}

/*
 * Group B v2: ace.bfly2.f32 fd, fs1, fs2, fs3 (2-cycle -> +1 extra cycle in CSR 0x7C0)
 *   t = fs2 * fs3
 *   fd = fs1 + t
 *   env->ace_acr_bfly = fs1 - t
 */
uint64_t HELPER(ace_bfly2_f32)(CPURISCVState *env,
                               uint64_t s1,
                               uint64_t s2,
                               uint64_t s3)
{
    float ar, ai, br, bi, wr, wi;
    unpack_cf(s1, &ar, &ai);
    unpack_cf(s2, &br, &bi);
    unpack_cf(s3, &wr, &wi);
    float tr = br * wr - bi * wi;
    float ti = br * wi + bi * wr;
    env->ace_acr_bfly = pack_cf(ar - tr, ai - ti);
    env->ace_extra_cycles += 1;
    return pack_cf(ar + tr, ai + ti);
}

/* Group B v2: ace.mvbfly.f32 fd (1-cycle read of ACR_BFLY) */
uint64_t HELPER(ace_mvbfly_f32)(CPURISCVState *env)
{
    return env->ace_acr_bfly;
}

/* Group B v2: ace.cmul.f32 fd, fs1, fs2 (2-cycle -> +1 extra cycle in CSR 0x7C0) */
uint64_t HELPER(ace_cmul_f32)(CPURISCVState *env,
                              uint64_t s1,
                              uint64_t s2)
{
    float ar, ai, br, bi;
    unpack_cf(s1, &ar, &ai);
    unpack_cf(s2, &br, &bi);
    env->ace_extra_cycles += 1;
    return pack_cf(ar * br - ai * bi, ar * bi + ai * br);
}

/* Group B v2: ace.cadd.f32 fd, fs1, fs2 (1-cycle packed 2xFP32 add) */
uint64_t HELPER(ace_cadd_f32)(CPURISCVState *env, uint64_t s1, uint64_t s2)
{
    (void)env;
    float ar, ai, br, bi;
    unpack_cf(s1, &ar, &ai);
    unpack_cf(s2, &br, &bi);
    return pack_cf(ar + br, ai + bi);
}

/* Group B v2: ace.caddj.f32 fd, fs1, fs2 (1-cycle: fs1 + j*fs2 = {ar - bi, ai + br}) */
uint64_t HELPER(ace_caddj_f32)(CPURISCVState *env, uint64_t s1, uint64_t s2)
{
    (void)env;
    float ar, ai, br, bi;
    unpack_cf(s1, &ar, &ai);
    unpack_cf(s2, &br, &bi);
    return pack_cf(ar - bi, ai + br);
}

/* Group B v2: ace.csub.f32 fd, fs1, fs2 (1-cycle packed 2xFP32 sub) */
uint64_t HELPER(ace_csub_f32)(CPURISCVState *env, uint64_t s1, uint64_t s2)
{
    (void)env;
    float ar, ai, br, bi;
    unpack_cf(s1, &ar, &ai);
    unpack_cf(s2, &br, &bi);
    return pack_cf(ar - br, ai - bi);
}

/* Group B v2: ace.csubj.f32 fd, fs1, fs2 (1-cycle: fs1 - j*fs2 = {ar + bi, ai - br}) */
uint64_t HELPER(ace_csubj_f32)(CPURISCVState *env, uint64_t s1, uint64_t s2)
{
    (void)env;
    float ar, ai, br, bi;
    unpack_cf(s1, &ar, &ai);
    unpack_cf(s2, &br, &bi);
    return pack_cf(ar + bi, ai - br);
}
