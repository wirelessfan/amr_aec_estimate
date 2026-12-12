# 工具包固定信息：setup-tools.sh 用，改版本只改这里。
#
# 最小包由 scripts/pack-tools.py 从官方包裁剪而来（去掉 gdb、文档和用不到的 multilib），
# 放在 GitHub Releases。重新生成后要把下面的 sha256 一起更新。
#
#   官方来源（sha256 是本次打包所用官方包的校验和）：
#     gcc  https://developer.arm.com/downloads/-/gnu-rm  GNU Arm Embedded 10.3-2021.10
#          gcc-arm-none-eabi-10.3-2021.10-x86_64-linux.tar.bz2
#            97dbb4f019ad1650b732faffcc881689cedc14e2b7ee863d390e0a41ef16c9a3
#          gcc-arm-none-eabi-10.3-2021.10-win32.zip
#            d287439b3090843f3f4e29c7c41f81d958a5323aecefcf705c203bfd8ae3f2e7
#     qemu https://github.com/xpack-dev-tools/qemu-arm-xpack/releases/tag/v9.2.4-1
#          xpack-qemu-arm-9.2.4-1-linux-x64.tar.gz
#            203dc2c71e25fcf97b95181328e9b888cc8092ff404bffd4d267b9defabcb698
#          xpack-qemu-arm-9.2.4-1-win32-x64.zip
#            f029d6549fabe5b0ddce07921832bb97a20f56d54b63c8f4d3d5e82c3c8eae33
#
# Linux 的两个包随仓库提交在 packages/ 里；Windows 的包不入库，由 dist/ 或 Releases 提供。

# 下载地址：默认是本仓库的 GitHub Releases，可用环境变量 TOOLS_RELEASE 换成镜像
: "${TOOLS_RELEASE:=https://github.com/wirelessfan/amr_aec_estimate/releases/download/tools-v1}"

# Linux x86_64：Debian 12 / Ubuntu 22.04 实测可用（gcc 最高只要 GLIBC_2.14，qemu 最高 GLIBC_2.28）
GCC_linux_x64="gcc-arm-none-eabi-10.3.1-cortex-a7-hard-linux-x64.tar.xz"
GCC_linux_x64_SHA256="5ea1939eeab946990df6f5f630ed837e0e0822408c2962507c0edc64029be3f5"
QEMU_linux_x64="qemu-system-arm-9.2.4-linux-x64.tar.xz"
QEMU_linux_x64_SHA256="d59fc197b5c8e12c3055e44b0e52614fc43fdb899409e36bbd988049a4246d06"

# Windows x86_64：Git Bash / msys2
GCC_win32_x64="gcc-arm-none-eabi-10.3.1-cortex-a7-hard-win32-x64.tar.xz"
GCC_win32_x64_SHA256="40506b9d970cd41724bf77046c3bcd5d2cf0d27ed1d71291d1f523cdd6af1372"
QEMU_win32_x64="qemu-system-arm-9.2.4-win32-x64.tar.xz"
QEMU_win32_x64_SHA256="150fafec21d7cdc755640890bc26633e54034b1b88c2d9a70592dc6e020eac38"
