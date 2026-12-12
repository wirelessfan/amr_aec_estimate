AMR-NB & AMR-WB 编解码源码目录（Apache 2.0）

- opencore-amr/
  - 来源：https://git.code.sf.net/p/opencore-amr/code
  - 包含：AMR-NB 编码+解码（8 kHz，160 samples/20ms），AMR-WB 解码（16 kHz，320 samples/20ms）
  - 构建方式：按纯 C99 编译（-x c -std=c99），零 C++ 运行时依赖；通过 objcopy --keep-global-symbols 仅导出官方公共接口符号，避免内部辅助函数跨编解码器冲突。

- vo-amrwbenc/
  - 来源：https://git.code.sf.net/p/opencore-amr/vo-amrwbenc
  - 包含：AMR-WB 编码（16 kHz，320 samples/20ms）
  - 构建方式：纯 C 编译，当前先跑通 C 基线；待工具链 multilib 补齐后再做 neon / neon-vfpv4 对比及热点 NEON 优化评估。
