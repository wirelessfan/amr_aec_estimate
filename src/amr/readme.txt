AMR-NB & AMR-WB 编解码源码目录（Apache 2.0）

- opencore-amr/
  - 来源：https://git.code.sf.net/p/opencore-amr/code
  - 包含：AMR-NB 编码+解码（8 kHz，160 samples/20ms），AMR-WB 解码（16 kHz，320 samples/20ms）
  - 构建方式：全部源码已改为标准 `.c` 文件并按纯 C99 编译（`-std=c99`），无需 C++ 编译器或 `-x c`，零 C++ 运行时依赖；通过 objcopy --keep-global-symbols 仅导出官方公共接口符号，避免内部辅助函数跨编解码器冲突。

- vo-amrwbenc/
  - 来源：https://git.code.sf.net/p/opencore-amr/vo-amrwbenc
  - 包含：AMR-WB 编码（16 kHz，320 samples/20ms）
  - 构建方式：纯 C 编译，支持 Cortex-A7 NEON、Cortex-M4 CMSIS-DSP/ARMv7E-M DSP、AndesCore D25F RV32 ACE 加速。
