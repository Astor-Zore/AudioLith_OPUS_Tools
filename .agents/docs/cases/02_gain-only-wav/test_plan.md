---
name: --wav 只调增益验收
created: 2026-12-30
updated: 2026-12-30
---

# --wav 只调增益验收 — 测试计划

## 目标

验证 `wav2bin --wav`：保留源采样率/声道/位深，只施加增益（`--gain` / `--target-rms` / `--peak-ceiling` / `--no-clip`），不产出 opus bin；并确认 bin 路径未被回归破坏。

## 前置条件（固件版本 / 硬件 / 接线）

- 纯本地 CLI 测试，不需要设备
- 素材：`MCU`（4 音色 tts 52 个 + Commen 22 个，共 74 个；33 mp3 + 41 wav；wav 为 16-bit mono，19 个 44.1k / 22 个 48k）
- 立体声测试素材：`ffmpeg -f lavfi -i "sine=...:sample_rate=48000" -ac 2` 生成的 1 s 立体声 wav
- 回归基线：本地 `test/bins/`（53 个 bin）

## 用例步骤

1. **回归锚点**：bin 路径 `--header 0xae86 --header-threshold 1800 --gain 1` → 与 `test/bins` 逐字节 diff
2. **字节还原**：`--wav --gain 1` 跑 MCU 全量 → wav 源与输出的 data 块逐字节比较
3. **格式保持**：ffprobe 检查 44.1k/48k、单声道、16-bit；立体声源结果应为 2ch
4. **落点精度**：`--wav --target-rms -19 --peak-ceiling -1` 跑 Adam → 再 `--wav --analyze` 复测
5. **`--no-clip`**：`--wav --gain +40dB --peak-ceiling 3 --no-clip` → 不写文件、退出码 1
6. **报错路径**：`--wav --header 0xae86` / `--wav --array` → 报错退出
7. **`--analyze`**：`--wav --analyze --target-rms -19`（省 `-o`）→ 不产生文件

## 期望结果

1. 0 处差异
2. 41/41 完全一致
3. 22 个 48k、44.1k 保持；立体声 48000/2/16
4. 落点 spread 0.00；复测偏差 < 0.2 dB
5. 无文件写出、exit=1
6. 两条都打印 ERROR 并退出
7. 无输出目录

## 功能覆盖点
- [ ] bin 路径无回归
- [ ] gain=1 字节还原
- [ ] 采样率/声道/位深保持
- [ ] target-rms 落点
- [ ] --no-clip
- [ ] --header/--array 互斥
- [ ] --analyze 不落盘
