# Cortex-A7 周期精确（Cycle-Accurate）仿真模型调研与落地评估报告

面向 **ARM Cortex-A7 @ 800 MHz（ARMv7-A + VFPv4 + NEON，裸机 / FreeRTOS）**，评估在现有 QEMU 冒烟测试之外引入 **周期精确 / 周期近似（Cycle-Approximate）模型** 的可行性，并给出可直接交由 **GLM 在 Ubuntu 22.04 本地编译、打包与上传** 的工程方案。

## 1. 核心结论

1. **开源界不存在 100% RTL 级周期精确的 Cortex-A7 模型**（唯一 100% 精确的是商业闭源的 **Arm Cycle Models**，由 RTL 编译生成，无法开源分发）。
2. **开源界最接近且最成熟的方案是 `gem5`（`MinorCPU` 顺序流水线模型）**：
   - 原生支持 ARMv7-A（Thumb-2 + VFPv4 + NEON）、**裸机 ELF（`--bare-metal`）**、**`ArmSemihosting`** 与 **PMU `PMCCNTR`**。
   - 按 Cortex-A7 TRM 配置 L1 I/D Cache（32 KB + 32 KB）、顺序双发射流水线与 VFP/NEON 延迟后，周期误差通常在 **7%–15%**（学术界对 gem5 `MinorCPU` 在 Cortex-A 顺序核上的标定结果），足以在无真板阶段量化评估 **`MFPU=neon` vs `neon-vfpv4`**、**64 ms vs 128 ms 尾长**、**NEON 汇编加速比** 与 **Cache 命中率**。
   - **限制**：不支持原生 Windows 编译（仅 Linux 原生 / Windows WSL2）；运行速度约 **0.2–1 MIPS**（比 QEMU 慢 500–2000 倍），必须配合专门的 **10 帧微基准入口（`BENCH_ONLY=1`）** 运行。
3. **推荐采用“三层递进”测速体系（一套 `PMCCNTR` 测速代码通吃三层）**：
   - **L1（日常 CI 回归，零新依赖）**：利用现有 xPack QEMU 9.2.4 已内置的 **`-icount shift=0` + TCG 插件（`-plugin`）** 统计 100% 确定性的动态指令数与热点函数，做快速相对回归。
   - **L2（深入微架构分析，请 GLM 在 Ubuntu 22.04 编译上传）**：引入 **`gem5`（`ARM/gem5.fast` + `MinorCPU` Cortex-A7 配置）**，在 Linux 环境测周期、IPC、L1/L2 Cache Miss 与流水线停顿。
   - **L3（最终拍板基准，100% 真实周期）**：**800 MHz Cortex-A7 真板硬件 PMU `PMCCNTR`**（配合 MiFi 路由满载打流，捕捉真实 DDR 带宽与中断抢占）。

## 2. 候选方案横向对比

| 方案 | 精度级别 | Cortex-A7 流水线 / Cache / VFPv4 | 裸机 ELF + Semihosting | 仿真速度 | 开源与跨平台打包 | 适用定位 |
| --- | --- | --- | --- | --- | --- | --- |
| **QEMU 9.2.4 `-icount` + TCG 插件** | 指令级（**非周期精确**） | 无流水线/Cache 建模，仅指令计数与指令分类 | 原生支持（现有镜像免改） | ~100–500 MIPS | BSD/GPL，现成 xPack 包已支持 `-icount` 与 `-plugin` | **L1**：零成本指令数回归、热点函数与指令占比分析 |
| **gem5 (`MinorCPU` + Cortex-A7 配置)** | **周期近似（误差 ~7%–15%）** | 完整建模顺序流水线、分支预测、L1/L2 Cache、VFP/NEON FU 延迟 | **支持**（`--bare-metal` + `ArmSemihosting` + `PMCCNTR`） | ~0.2–1 MIPS（10 帧语音约 10–30 秒） | BSD-3-Clause；**仅 Linux 原生**（Windows 需 WSL2） | **L2（推荐引入）**：无真板深度微架构分析与 MHz 预估 |
| **LLVM-MCA (`llvm-mca -mcpu=cortex-a7`)** | 静态基本块级 | 静态发射端口与延迟分析，不建模分支与 Cache | 仅吃汇编片段（不能跑 ELF） | 毫秒级 | Apache-2.0；Linux/Windows 均有 | 辅助调优单个 NEON/DSP 内循环（如 `mdf`、`coder`） |
| **Arm FVP (`FVP_VE_Cortex-A7x1`)** | 功能/指令级（非周期精确） | 默认固定 CPI，不建模真实流水线停顿 | 支持 | ~50–200 MIPS | 闭源免费许可，限制二次打包分发 | 不推荐（相比 QEMU 收益有限） |
| **Arm Cycle Models（原 Carbon）** | **100% RTL 周期精确** | 由 Arm RTL 编译生成 | 支持 | ~10–100 KIPS | 商业闭源授权（昂贵） | 不适用于开源评估仓库 |
| **Renode** | 功能级（固定 MIPS） | 无微架构周期模型 | 支持 | ~10–50 MIPS | BSD-3-Clause | 不适合周期分析 |
| **真板 Cortex-A7 + 硬件 `PMCCNTR`** | **100% 真实硅片周期** | 真实硅片 + DDR + 外设 + MiFi 打流 | 原生 | 800 MHz 实时 | 需目标板或廉价 A7 开发板 | **L3**：最终 MHz 预算拍板与路由并发验证 |

## 3. `gem5` 接入本仓库的技术可行性与改动评估

经核查，本仓库当前的 `amr_aec.elf` 架构与 `gem5` 契合度极高，接入成本很低：

1. **内存映射与串口适配（最小改动）**
   - 现有 QEMU `-M virt` 链接地址为 `0x40000000`，PL011 UART 为 `0x09000000`。
   - `gem5` 标准的 ARMv7 裸机平台 `VExpress_GEM5_V1` 内存起始地址为 `0x80000000`，PL011 UART0 为 `0x1c090000`。
   - 只需在 `Makefile` 中增加 `PLATFORM=qemu|gem5` 开关，复用同一套源码，仅切换链接脚本基址和 UART 基址即可；Semihosting（`ArmSemihosting`）与 `newlib-nano` 均可直接复用。
2. **统一硬件周期计数器 `PMCCNTR`（一处实现、gem5 与真板共用）**
   - Cortex-A7 通过 CP15 协处理器读取 32 位周期计数器 `PMCCNTR`（`MRC p15, 0, r0, c9, c13, 0`），并开启 `PMCR.E`（bit 0）与 `PMCNTENSET.C`（bit 31）。
   - `gem5` 的 `ArmPMU` 原生模拟 `PMCCNTR`，并且能在退出时自动输出更细粒度的 `m5out/stats.txt`（包含 `numCycles`、`ipc`、`dcache.overallMissRate`、`icache.overallMissRate`、分支预测失误率与各类指令计数）。
   - 同一个 `src/utils/pmu.h` 在 Phase 4 上真板时零修改直接测出真实硅片周期。
3. **规避 gem5 速度瓶颈的测试入口设计**
   - 现有 `make check` 会跑 8 组 AMR 环回 + 90 帧 TS 26.174 矢量 + 7 组长 3A 回归，在 gem5 上全量跑完需数十分钟。
   - 新增编译宏 `BENCH_ONLY=1`：跳过冒烟与长矢量校验，仅执行 **预热 2 帧 + 精确计时 10 帧（200 ms 语音）** 的 AMR-WB 编解码与 3A（64 ms / 128 ms）微基准，在 `gem5 MinorCPU` 上 **15–40 秒内即可出完整周期与 Cache 报告**。

## 4. 给 GLM 的本地编译、打包与上传建议

由于 `gem5` 不支持原生 Windows 编译，建议由 GLM 在已验证过的 **Ubuntu 22.04 x86_64** 机器上编译，并沿用 `pack-tools.py` + GitHub Releases 的分发模式（**不要**直接把数十 MB 二进制提交进 Git 仓库）：

### 4.1 Ubuntu 22.04 编译步骤（仅编 ARM ISA，最小化体积与耗时）

```bash
# 1. 安装依赖（Ubuntu 22.04）
sudo apt-get update
sudo apt-get install -y build-essential git m4 scons zlib1g zlib1g-dev \
    libprotobuf-dev protobuf-compiler libprotoc-dev libgoogle-perftools-dev \
    python3-dev python3-venv libboost-all-dev pkg-config

# 2. 拉取 gem5 稳定版本（建议固定 tag，例如 v24.0.0.1 或 v24.1.0.0）
git clone --depth 1 --branch v24.0.0.1 https://github.com/gem5/gem5.git
cd gem5

# 3. 仅编译 ARM 的 fast 版（无调试断言、速度最快、体积最小）
#    预计耗时 15-30 分钟，内存建议 >= 8 GB（否则适当调小 -j）
scons build/ARM/gem5.fast -j$(nproc)
```

### 4.2 打包与便携性注意事项（给 GLM 核查）

1. **二进制与运行时依赖**：
   - `gem5.fast` 强依赖宿主机的 **`libpython3.x.so`** 与 **`glibc`**（Ubuntu 22.04 默认 Python 3.10 / glibc 2.35；本沙箱 Debian 12 为 Python 3.11 / glibc 2.36）。
   - 如果直接打包 `gem5.fast`，跨发行版（Ubuntu 22.04 → Debian 12）会因为 `libpython3.10.so.1.0` 缺失而无法启动！
   - **两种推荐解决方式（二选一）**：
     - **方案 A（推荐，最稳健）**：在打包脚本中用 `ldd build/ARM/gem5.fast` 将 `libpython3.10.so*`、`libprotobuf`、`libtcmalloc` 等非 glibc 运行时动态库 + 对应 `python3.10` 标准库精简集一并打进 `lib/`，再用包装脚本 `bin/gem5-arm` 设置 `LD_LIBRARY_PATH` 和 `PYTHONHOME` 启动（与 xPack QEMU 的便携封装思路一致）。
     - **方案 B（更省事）**：提供 `Dockerfile` / 预构建容器或针对 Ubuntu 22.04 与 Debian 12 分别打一个包，在 `make setup-gem5` 时按宿主 Python/OS 自动选择。
2. **仓库内配套文件（由 Gemini 后续补齐）**：
   - `scripts/gem5-cortex-a7.py`：极简 Cortex-A7 `MinorCPU` 裸机配置脚本（L1I 32 KB 2-way / L1D 32 KB 4-way / L2 256 KB / 800 MHz 时钟 / `ArmSemihosting` / `ArmPMU`）。
   - `src/utils/pmu.h`：Cortex-A7 `PMCCNTR` 周期计数桩（gem5 与真板通用）。
   - `Makefile` 新增 `make bench-qemu`（L1 指令数）与 `make bench-gem5`（L2 周期近似 + Cache 报告）。

### 4.3 附：可立即落地的 L1 轻量化方案（无需等 gem5 编译）

如果希望**本周内**先看到各配置（`speexdsp` vs `hybrid` vs `webrtc AECM_NEON=1`，`MFPU=neon` vs `neon-vfpv4`）的动态执行热点和指令数对比：
- 现有 xPack QEMU 9.2.4 已经支持 `-icount shift=0` 和 `-plugin`。
- 只需 GLM 顺手编译一个几十 KB 的 QEMU TCG 插件（`contrib/plugins/libhotblocks.so` 和 `libhowvec.so`，或自定义按函数符号区间计数的轻量 `.so`/`.dll`），就能在 Windows 和 Linux 上以 **1 秒级耗时** 输出每个核心函数的动态执行指令数与 VFP/NEON 占比，作为日常回归门禁；再用 **L2 `gem5`** 做深度周期/Cache 分析，最后用 **L3 真板 PMU** 拍板。
