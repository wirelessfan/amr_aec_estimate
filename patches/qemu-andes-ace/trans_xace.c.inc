/*
 * AndesCore D25F ACE Prototype v2 Translation Helpers (for QEMU target/riscv/)
 * Copy to: target/riscv/insn_trans/trans_xace.c.inc
 * Include from target/riscv/translate.c right after other trans_*.c.inc includes,
 * and call `decode_xandes_ace(ctx, ctx->opcode)` inside `decode_opc()`.
 */

static bool trans_ace_kmada(DisasContext *ctx, arg_ace_kmada *a)
{
    TCGv dst = tcg_temp_new();
    TCGv acc = get_gpr(ctx, a->rd, EXT_NONE);
    TCGv s1  = get_gpr(ctx, a->rs1, EXT_NONE);
    TCGv s2  = get_gpr(ctx, a->rs2, EXT_NONE);

    gen_helper_ace_kmada(dst, tcg_env, acc, s1, s2);
    gen_set_gpr(ctx, a->rd, dst);
    return true;
}

static bool trans_ace_kaddw(DisasContext *ctx, arg_ace_kaddw *a)
{
    TCGv dst = tcg_temp_new();
    TCGv s1  = get_gpr(ctx, a->rs1, EXT_NONE);
    TCGv s2  = get_gpr(ctx, a->rs2, EXT_NONE);

    gen_helper_ace_kaddw(dst, tcg_env, s1, s2);
    gen_set_gpr(ctx, a->rd, dst);
    return true;
}

static bool trans_ace_cmac_f32(DisasContext *ctx, arg_ace_cmac_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];
    TCGv_i64 s2  = cpu_fpr[a->rs2];

    gen_helper_ace_cmac_f32(dst, tcg_env, cpu_fpr[a->rd], s1, s2);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_cmacc_f32(DisasContext *ctx, arg_ace_cmacc_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];
    TCGv_i64 s2  = cpu_fpr[a->rs2];

    gen_helper_ace_cmacc_f32(dst, tcg_env, cpu_fpr[a->rd], s1, s2);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_cmagsq_f32(DisasContext *ctx, arg_ace_cmagsq_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];

    gen_helper_ace_cmagsq_f32(dst, tcg_env, cpu_fpr[a->rd], s1);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_bfly2_f32(DisasContext *ctx, arg_ace_bfly2_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];
    TCGv_i64 s2  = cpu_fpr[a->rs2];
    TCGv_i64 s3  = cpu_fpr[a->rs3];

    gen_helper_ace_bfly2_f32(dst, tcg_env, s1, s2, s3);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_mvbfly_f32(DisasContext *ctx, arg_ace_mvbfly_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();

    gen_helper_ace_mvbfly_f32(dst, tcg_env);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_cmul_f32(DisasContext *ctx, arg_ace_cmul_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];
    TCGv_i64 s2  = cpu_fpr[a->rs2];

    gen_helper_ace_cmul_f32(dst, tcg_env, s1, s2);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_cadd_f32(DisasContext *ctx, arg_ace_cadd_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];
    TCGv_i64 s2  = cpu_fpr[a->rs2];

    gen_helper_ace_cadd_f32(dst, tcg_env, s1, s2);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_caddj_f32(DisasContext *ctx, arg_ace_caddj_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];
    TCGv_i64 s2  = cpu_fpr[a->rs2];

    gen_helper_ace_caddj_f32(dst, tcg_env, s1, s2);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_csub_f32(DisasContext *ctx, arg_ace_csub_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];
    TCGv_i64 s2  = cpu_fpr[a->rs2];

    gen_helper_ace_csub_f32(dst, tcg_env, s1, s2);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}

static bool trans_ace_csubj_f32(DisasContext *ctx, arg_ace_csubj_f32 *a)
{
    REQUIRE_FPU;
    REQUIRE_EXT(ctx, RVD);
    TCGv_i64 dst = tcg_temp_new_i64();
    TCGv_i64 s1  = cpu_fpr[a->rs1];
    TCGv_i64 s2  = cpu_fpr[a->rs2];

    gen_helper_ace_csubj_f32(dst, tcg_env, s1, s2);
    tcg_gen_mov_i64(cpu_fpr[a->rd], dst);
    mark_fs_dirty(ctx);
    return true;
}
