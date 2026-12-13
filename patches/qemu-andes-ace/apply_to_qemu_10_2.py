#!/usr/bin/env python3
"""
Apply AndesCore D25F ACE Prototype v2 (12 instructions + ACR_BFLY + CSR 0x7C0/0x7C1 + reset + vmstate)
to a QEMU 10.2.x (tested API: 10.2.0 / 10.2.50) source tree, and optionally emit a `git format-patch`.

Usage:
  python3 patches/qemu-andes-ace/apply_to_qemu_10_2.py <QEMU_SRC_DIR> [--commit]
"""
import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

EXPECTED_MAJOR_MINOR = ("10.2",)


def patch_once(path: Path, marker: str, pattern: str, replacement: str, desc: str) -> None:
    text = path.read_text(encoding="utf-8")
    if marker in text:
        print(f"  [skip] {path.name}: already contains '{marker}'")
        return
    new_text, n = re.subn(pattern, replacement, text, count=1, flags=re.MULTILINE)
    if n != 1:
        raise RuntimeError(f"Failed to patch {path} ({desc}): pattern not matched")
    path.write_text(new_text, encoding="utf-8")
    print(f"  [ok]   {path.name}: {desc}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("qemu_src", type=Path, help="Path to QEMU 10.2.x source tree")
    ap.add_argument("--force", action="store_true", help="Proceed even if VERSION != 10.2.x")
    ap.add_argument("--commit", action="store_true", help="Create a git commit & format-patch in QEMU tree")
    args = ap.parse_args()

    qdir = args.qemu_src.resolve()
    pdir = Path(__file__).resolve().parent
    ver_file = qdir / "VERSION"
    if not ver_file.is_file():
        print(f"ERROR: {ver_file} not found", file=sys.stderr)
        return 2
    ver = ver_file.read_text(encoding="utf-8").strip()
    print(f"Target QEMU VERSION: {ver}")
    if not any(ver.startswith(p) for p in EXPECTED_MAJOR_MINOR) and not args.force:
        print(f"ERROR: pinned to QEMU 10.2.x (found {ver}); pass --force to override.", file=sys.stderr)
        return 2

    riscv = qdir / "target" / "riscv"
    # 1. Copy 3 new files
    shutil.copy2(pdir / "xandes_ace.decode", riscv / "xandes_ace.decode")
    shutil.copy2(pdir / "trans_xace.c.inc", riscv / "insn_trans" / "trans_xace.c.inc")
    shutil.copy2(pdir / "ace_helper.c", riscv / "ace_helper.c")
    print("  [ok]   copied xandes_ace.decode, insn_trans/trans_xace.c.inc, ace_helper.c")

    # 2. target/riscv/cpu.h: add ace_extra_cycles, ace_sat_events, ace_acr_bfly to CPUArchState
    patch_once(
        riscv / "cpu.h",
        "ace_extra_cycles",
        r"(struct\s+CPUArchState\s*\{[\s\S]*?)(\n\};)",
        r"\1\n    /* AndesCore D25F ACE prototype state (CSR 0x7C0/0x7C1 + ACR_BFLY) */\n"
        r"    uint64_t ace_extra_cycles;\n"
        r"    uint64_t ace_sat_events;\2",
        "add ace_extra_cycles & ace_sat_events to CPUArchState",
    )
    patch_once(
        riscv / "cpu.h",
        "ace_acr_bfly",
        r"(uint64_t ace_sat_events;)",
        r"\1\n    uint64_t ace_acr_bfly;",
        "add ace_acr_bfly (ACR butterfly scratch) to CPUArchState",
    )

    # 3. target/riscv/cpu.c: zero counters & ACR in riscv_cpu_reset_hold
    patch_once(
        riscv / "cpu.c",
        "env->ace_extra_cycles = 0;",
        r"(riscv_cpu_reset_hold\([^)]*\)\s*\{[\s\S]*?CPURISCVState \*env = &cpu->env;)",
        r"\1\n    env->ace_extra_cycles = 0;\n    env->ace_sat_events = 0;",
        "reset ace_extra_cycles & ace_sat_events in riscv_cpu_reset_hold",
    )
    patch_once(
        riscv / "cpu.c",
        "env->ace_acr_bfly = 0;",
        r"(env->ace_sat_events = 0;)",
        r"\1\n    env->ace_acr_bfly = 0;",
        "reset ace_acr_bfly in riscv_cpu_reset_hold",
    )

    # 4. target/riscv/machine.c: vmstate subsection for ACE state
    vmstate_block = """
static bool ace_needed(void *opaque)
{
    RISCVCPU *cpu = opaque;
    return cpu->env.ace_extra_cycles != 0 || cpu->env.ace_sat_events != 0 ||
           cpu->env.ace_acr_bfly != 0;
}

static const VMStateDescription vmstate_ace = {
    .name = "cpu/ace",
    .version_id = 2,
    .minimum_version_id = 2,
    .needed = ace_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(env.ace_extra_cycles, RISCVCPU),
        VMSTATE_UINT64(env.ace_sat_events, RISCVCPU),
        VMSTATE_UINT64(env.ace_acr_bfly, RISCVCPU),
        VMSTATE_END_OF_LIST()
    }
};
"""
    patch_once(
        riscv / "machine.c",
        "vmstate_ace",
        r"(const VMStateDescription vmstate_riscv_cpu = \{)",
        vmstate_block + r"\n\1",
        "define vmstate_ace subsection",
    )
    patch_once(
        riscv / "machine.c",
        "env.ace_acr_bfly",
        r"(VMSTATE_UINT64\(env\.ace_sat_events,\s*RISCVCPU\),)",
        r"\1\n        VMSTATE_UINT64(env.ace_acr_bfly, RISCVCPU),",
        "add env.ace_acr_bfly to vmstate_ace",
    )
    patch_once(
        riscv / "machine.c",
        "&vmstate_ace,",
        r"(\.subsections\s*=\s*\(const VMStateDescription \* const \[\]\)\s*\{)",
        r"\1\n        &vmstate_ace,",
        "register &vmstate_ace in vmstate_riscv_cpu.subsections",
    )

    # 5. target/riscv/helper.h: declare v1 + v2 ACE helpers
    helper_text = (riscv / "helper.h").read_text(encoding="utf-8")
    changed_h = False
    if "ace_kmada" not in helper_text:
        helper_text += (
            "\n/* AndesCore D25F ACE prototype v1 helpers */\n"
            "DEF_HELPER_4(ace_kmada,      tl,  env, tl, tl, tl)\n"
            "DEF_HELPER_3(ace_kaddw,      tl,  env, tl, tl)\n"
            "DEF_HELPER_4(ace_cmac_f32,   i64, env, i64, i64, i64)\n"
            "DEF_HELPER_4(ace_cmacc_f32,  i64, env, i64, i64, i64)\n"
            "DEF_HELPER_3(ace_cmagsq_f32, i64, env, i64, i64)\n"
        )
        changed_h = True
    if "ace_bfly2_f32" not in helper_text:
        helper_text += (
            "\n/* AndesCore D25F ACE prototype v2 complex FFT helpers */\n"
            "DEF_HELPER_4(ace_bfly2_f32,  i64, env, i64, i64, i64)\n"
            "DEF_HELPER_1(ace_mvbfly_f32, i64, env)\n"
            "DEF_HELPER_3(ace_cmul_f32,   i64, env, i64, i64)\n"
            "DEF_HELPER_3(ace_cadd_f32,   i64, env, i64, i64)\n"
            "DEF_HELPER_3(ace_caddj_f32,  i64, env, i64, i64)\n"
            "DEF_HELPER_3(ace_csub_f32,   i64, env, i64, i64)\n"
            "DEF_HELPER_3(ace_csubj_f32,  i64, env, i64, i64)\n"
        )
        changed_h = True
    if changed_h:
        (riscv / "helper.h").write_text(helper_text, encoding="utf-8")
        print("  [ok]   helper.h: added ACE v1/v2 DEF_HELPER_* declarations")
    else:
        print("  [skip] helper.h: already contains v1+v2 helpers")

    # 6. target/riscv/meson.build: decodetree + ace_helper.c
    patch_once(
        riscv / "meson.build",
        "xandes_ace.decode",
        r"(decodetree\.process\('insn32\.decode'[^\n]*\n)",
        r"\1  decodetree.process('xandes_ace.decode', extra_args: '--static-decode=decode_xandes_ace'),\n",
        "register xandes_ace.decode in decodetree",
    )
    patch_once(
        riscv / "meson.build",
        "'ace_helper.c'",
        r"('fpu_helper\.c',)",
        r"\1\n  'ace_helper.c',",
        "add ace_helper.c to riscv_ss",
    )

    # 7. target/riscv/translate.c: include decode/trans + hook decode_xandes_ace
    patch_once(
        riscv / "translate.c",
        "decode-xandes_ace.c.inc",
        r'(#include\s+"decode-insn32\.c\.inc"\n)',
        r'\1#include "decode-xandes_ace.c.inc"\n',
        "include decode-xandes_ace.c.inc",
    )
    patch_once(
        riscv / "translate.c",
        "insn_trans/trans_xace.c.inc",
        r'(#include\s+"insn_trans/trans_rvf\.c\.inc"\n)',
        r'\1#include "insn_trans/trans_xace.c.inc"\n',
        "include insn_trans/trans_xace.c.inc",
    )
    patch_once(
        riscv / "translate.c",
        "decode_xandes_ace }",
        r"(\{ always_true_p, decode_insn32 \},?\n)",
        r"\1    { always_true_p, decode_xandes_ace },\n",
        "hook decode_xandes_ace in decode_opc() decoders[]",
    )

    # 8. target/riscv/csr.c: CSR 0x7C0 (ace_extra_cyc) & CSR 0x7C1 (ace_sat_events)
    csr_funcs = """
static RISCVException read_ace_extra_cycles(CPURISCVState *env, int csrno,
                                            target_ulong *val)
{
    *val = (target_ulong)env->ace_extra_cycles;
    return RISCV_EXCP_NONE;
}

static RISCVException read_ace_sat_events(CPURISCVState *env, int csrno,
                                          target_ulong *val)
{
    *val = (target_ulong)env->ace_sat_events;
    return RISCV_EXCP_NONE;
}
"""
    patch_once(
        riscv / "csr.c",
        "read_ace_extra_cycles",
        r"(riscv_csr_operations csr_ops\[CSR_TABLE_SIZE\] = \{)",
        csr_funcs + r"\n\1",
        "define read_ace_extra_cycles & read_ace_sat_events",
    )
    patch_once(
        riscv / "csr.c",
        '[0x7c0] = { "ace_extra_cyc"',
        r"(riscv_csr_operations csr_ops\[CSR_TABLE_SIZE\] = \{)",
        r'\1\n    [0x7c0] = { "ace_extra_cyc",  any, read_ace_extra_cycles },\n'
        r'    [0x7c1] = { "ace_sat_events", any, read_ace_sat_events },',
        "register CSR 0x7C0 & 0x7C1 in csr_ops[]",
    )

    if args.commit:
        subprocess.run(["git", "-C", str(qdir), "add",
                        "target/riscv/xandes_ace.decode",
                        "target/riscv/insn_trans/trans_xace.c.inc",
                        "target/riscv/ace_helper.c",
                        "target/riscv/cpu.h",
                        "target/riscv/cpu.c",
                        "target/riscv/machine.c",
                        "target/riscv/helper.h",
                        "target/riscv/meson.build",
                        "target/riscv/translate.c",
                        "target/riscv/csr.c"], check=True)
        subprocess.run(["git", "-C", str(qdir), "commit", "-m",
                        "target/riscv: add AndesCore D25F ACE v2 (12 insns + ACR_BFLY + CSR 0x7C0/0x7C1)"],
                       check=True)
        subprocess.run(["git", "-C", str(qdir), "format-patch", "-1", "-o", str(pdir)], check=True)
        print(f"  [ok]   generated git format-patch in {pdir}")

    print("Done! Build with: ./configure --target-list=riscv32-softmmu --disable-docs --disable-gtk --disable-sdl && ninja -C build")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
