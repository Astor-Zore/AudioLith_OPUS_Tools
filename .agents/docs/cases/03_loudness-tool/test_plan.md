---
name: 响度工具验收
created: 2026-12-30
updated: 2026-12-30
---

# 响度工具验收 — 测试计划

## 目标

验证新工具 `alith_opus_loudness`（只调响度、不转格式）以及 `alith_opus_wav2bin` 回归纯转换。

## 前置条件（固件版本 / 硬件 / 接线）

- 纯本地 CLI，不需要设备
- 素材：`MCU/TTS/{Adam,Ali,ClaraV,Hope}`（各 13 个：19 wav + 33 mp3，44.1 kHz 单声道）+ `MCU/Prompt`（22 个 48 kHz 单声道 wav，其中 3 个 <400 ms）
- 回归基线：本地 `test/bins/`（53 个 bin）

## 用例步骤

1. **wav2bin 纯转换回归**：`--header 0xae86 --header-threshold 1800` → 与 `test/bins` 逐字节 diff
2. **wav2bin 旧参数已删**：`--gain 1` → 报错退出 1
3. **`--gain 1` 字节还原**：对全部 wav 源，输出 PCM 与源逐字节比较
4. **LUFS 正确性**：与 ffmpeg `ebur128` 的 integrated 值对照
5. **TTS 落点**：`--target-lufs -20 --peak-ceiling -1` 跑 Adam，再 `--analyze` 复测
6. **Prompt 落点**：`--target-krms -20.5 --peak-ceiling -1` 跑 Prompt，再复测
7. **<400 ms 用 LUFS 报错**：`pmt_touch_event.wav --target-lufs -20`
8. **`--no-clip`**：`--gain +40dB --peak-ceiling 3 --no-clip` → 不写文件、exit 1
9. **`--analyze` 不落盘**；**模式互斥报错**
10. **格式保持**：44.1k/48k、单声道、立体声
11. **两步链路**：loudness → wav2bin，bin 全部合规

## 期望结果

1. 0 处差异
2. 退出码 1
3. 41/41 完全一致
4. 差 ≤0.05 dB
5. 落点 spread ≤0.3 dB
6. spread 0.00
7. ERROR + 退出码 1
8. 无输出文件、exit 1
9. 无输出目录；两模式同给报错
10. 采样率/声道/位深与源一致
11. 22 个 bin，8 个带 2 字节头

## 功能覆盖点
- [ ] wav2bin 纯转换无回归
- [ ] wav2bin 增益参数已删
- [ ] gain=1 字节还原
- [ ] LUFS 数值正确
- [ ] target-lufs 落点
- [ ] target-krms 落点
- [ ] <400ms 报错
- [ ] --no-clip
- [ ] --analyze / 互斥
- [ ] 格式保持
- [ ] 两步链路
