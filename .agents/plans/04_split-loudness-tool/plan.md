---
name: 响度均衡拆成独立工具 alith_opus_loudness
status: shipped
stage: finalized
created: 2026-12-30
updated: 2026-12-30
summary: wav2bin 只做转换；新增 alith_opus_loudness：--gain / --target-krms / --target-lufs，输出同格式 WAV
---

# 响度均衡拆成独立工具 alith_opus_loudness

## 目标

把响度均衡从 `alith_opus_wav2bin` 里拆出来，成为一个只调响度、不做任何格式转换的工具；
`wav2bin` 回归纯转换（帧契约 + 传输头 + `.h` 数组）。

## 实施步骤
- [x] `src/loudness.c/.h`：BS.1770-4 K 加权（运行时按 fs 推导系数）、K 加权门限 RMS、Integrated LUFS
- [x] `src/audio_decode.c/.h`：从 wav2bin 抽出的 miniaudio 解码（含 `MA_IMPLEMENTATION`）
- [x] `src/cli_common.c/.h`：`parse_db` / `parse_gain` / `mkdir_p` / `is_audio_ext` / `write_all`
- [x] `src/loudness_main.c`：新 CLI（`--gain` / `--target-krms` / `--target-lufs` + `--peak-ceiling` / `--no-clip` / `--analyze`）
- [x] `src/wav2bin.c`：删除所有增益参数（含 `--wav`）与相关代码，改用共享解码/CLI 模块
- [x] `Makefile`：新增 `build/alith_opus_loudness`，wav2bin 链接新模块

## 决策与权衡

- **为什么拆**：计量 DSP（K 加权 biquad、400 ms 块门控）与 opus 帧契约无关；wav2bin 保持"只验证帧契约"这一件事。
- **测量域变了**：原来在 16 kHz 重采样后测，现在在原生采样率/声道测。同一素材数字会变（实测峰值 -2.36 → -2.42 dBFS），目标值需按新口径重标。
- **门限在未加权信号上判**：门限的语义是"这段是不是静音"，用原始信号判断更符合直觉；K 加权的 RLB 高通会压掉低频残余，让门限飘。
- **tts 用 Integrated LUFS，pmt 用 K 加权门限 RMS**：pmt 有 3 个文件短于 400 ms（0.34/0.36/0.36 s），BS.1770 integrated 无定义；稀疏短音还会被 400 ms 块的静音尾巴拉低 6.8 dB。
- **量化用 ×32768 + 钳位**（与旧 `--wav` 一致）：s16 源在 `--gain 1` 时逐字节还原。
- **`--target-lufs` 遇到 <400 ms 文件报错**而不是静默回退，避免两种口径混在一个批里。

## 决策记录

- 三选一模式 → `--gain <x|NdB>` / `--target-krms <dBFS>` / `--target-lufs <LUFS>`，同时给两个报错
- 不加模式且不加 `--analyze` → 报错（不再默认"复制一份"）
- `--analyze` 可以不带模式（只测不写），也可以带模式（预测增益）
- 输出始终 WAV，采样率/声道/位深跟随源
- `wav2bin` 的 `--gain`/`--target-rms`/`--peak-ceiling`/`--no-clip`/`--wav` 全部删除，不留别名
- 回归锚点改为纯转换：`--header 0xae86 --header-threshold 1800`（不再需要 `--gain 1`）

## 验收
- [x] wav2bin 纯转换回归锚点 53/53 逐字节一致
- [x] `--gain 1` 对 41 个 wav 源逐字节还原
- [x] LUFS 与 ffmpeg ebur128 对齐（≤0.05 dB）
- [x] TTS `--target-lufs -20` 落点 spread 0.28；Prompt `--target-krms -20.5` spread 0.00
- [x] `<400 ms` 文件用 `--target-lufs` 报错；`--no-clip` 不写文件 + exit 1；`--analyze` 不落盘
- [x] 两步链路：loudness → wav2bin 产出的 bin 全部合帧契约（8 个带 AE86 头）

## 结果（完成后回写 docs 模块手册）

见 `docs/modules/03_opus-convert.md`（数据流）与 `docs/cases/03_loudness-tool/`。
