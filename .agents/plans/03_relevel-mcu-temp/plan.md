---
name: MCU/Temp 重新定电平交付
status: dropped
stage: finalized
created: 2026-12-30
updated: 2026-12-30
summary: 四个音色 tts 目标 -19 dBFS、pmt 目标 -20.5 dBFS，输出到 MCU/Temp，带 AE86 头
---

# MCU/Temp 重新定电平交付

## 作废说明

已被 `plans/04_split-loudness-tool` 取代：响度均衡拆出为 `alith_opus_loudness`，
测量口径从「16k 门限 RMS」改为「tts Integrated LUFS / pmt K 加权门限 RMS」，
且 `MCU/Temp` 下的旧输出已按用户要求清空，源目录重组为 `MCU/TTS` + `MCU/Prompt`。

## 目标

把客户素材（4 音色 tts + Commen pmt）统一到同一听感电平，产出可直接上机的 bin 到 `MCU/Temp/`。
不改源文件、不改目录结构。

## 参数

```bash
# tts（Adam / Ali / ClaraV / Hope 各 13 个）
alith_opus_wav2bin -i MCU/<voice> -o MCU/Temp/<voice> \
    --target-rms -19 --peak-ceiling -1 --header 0xae86 --header-threshold 1800
# pmt（Commen 22 个，含 boot_start 出 .h）
alith_opus_wav2bin -i MCU/Commen -o MCU/Temp/Commen \
    --target-rms -20.5 --peak-ceiling -1 --header 0xae86 --header-threshold 1800
# boot_start.wav 单独加 --array 出 .h（.h 不带头），之后删掉 boot_start.bin
```

## 决策与权衡

- **为什么 tts 和 pmt 两个目标**：pmt 固定比语音低 1.5 dB，否则 21 个音效（4–49% 活跃占比）会被抬得刺耳。
- **为什么不是统一 -20.5**：为躲 Ali 的 6 个高 crest 文件，会把 Adam 的 13 个 tts 白压 1.5 dB。
- **为什么不是统一 -19**：pmt 要抬 +14.54 dB（x5.33），32 kbps 编码噪声跟着放大。
- **指标口径**：gated RMS（`SILENCE_GATE_DB -50`，只在活跃样本上算）。LUFS 在 100–400 ms 的短素材上不可用（ffmpeg ebur128 给 `M = -120.691`）。

## 验收
- [x] 73 个 .bin + 1 个 boot_start.h，0 失败、0 WARN
- [x] 体积合规：65 个 `%80==0`，8 个带 2 字节 AE86 头（raw 均 < 1800）
- [x] 解码复测 73 个：无过冲 > 0 dBFS；最高 -0.24 dBFS（10 个 > -1）
- [x] 源目录文件数不变（Adam/Ali/ClaraV/Hope 13、Commen 22）

## 结果（完成后回写 docs 模块手册）

落点（encode 前测量值）：Adam/Hope -19.00 极差 0.00；Ali -20.35..-19.00（5 个被 ceiling 限）；
ClaraV -20.25..-19.00（1 个被限）；Commen -20.50 极差 0.00。全部 0 削波。
