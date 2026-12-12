# 3GPP TS 26.174 AMR-WB 官方测试矢量（精简子集）

来源：3GPP 官方归档 `https://www.3gpp.org/ftp/Specs/archive/26_series/26.174/26174-j00.zip`（`T.zip` 原始未修改文件，合计 382.2 KB）。

## 包含文件
- `T00.inp`（90 帧 / 1.8 s 语音）及 3 个典型码率参考输出：`T00_{660,1265,2385}.{cod,out}`
- `T23.inp`（2 帧 homing 矢量）及 `T23_1265.{cod,out}`

## Cortex-A7 QEMU 比特精确比对结果（`src/test/test_amr.c`）
- **解码器（`opencore-amrwb`，`.cod -> D_IF_decode -> .out`）**：`T00_660`、`T00_1265`、`T00_2385`、`T23_1265` **4 组 100% 比特精确**（0 样本误差）。
- **编码+解码（`vo-amrwbenc -> opencore-amrwb`，`.inp -> .out`）**：
  - `T00_1265`（90 帧 / 28,800 样本）：**100% 比特精确**（`mismatches=0`）
  - `T00_2385`（90 帧 / 28,800 样本）：**100% 比特精确**（`mismatches=0`）
  - `T23_1265`（2 帧 / 640 样本）：**100% 比特精确**（`mismatches=0`）
  - `T00_660`（90 帧）：前 84 帧（0..83，26,880 样本）比特精确，**第 84 帧起 `vo-amrwbenc` 上游 6.60k 编码存在已知近似差异**（`mismatches=1504`）。若运营商认证要求 6.60k 编码器也 100% 比特精确，需排查 `vo-amrwbenc` 6.60k 码本搜索或替换为 3GPP TS 26.173 参考编码器。
