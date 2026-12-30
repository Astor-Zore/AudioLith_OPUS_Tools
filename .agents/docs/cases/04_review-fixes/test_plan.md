---
name: 04_review-fixes
created: 2026-12-30
updated: 2026-12-30
---

# 04_review-fixes — 测试计划

## 目标

验证 05_fix-review-findings 的 7 项修复没有破坏既有契约，且修掉了截断/崩溃/静默削波。

## 前置条件（固件版本 / 硬件 / 接线）

不需要设备。需要：能编译（`make`）；可选 53 锚点语料目录
（`earcon/prompt_files/sound_files`）；python3（`scripts/check.sh` 造夹具）。

## 用例步骤

1. `make`，确认三个二进制编译无 warning
2. `make check <语料目录>`：13 项（锚点 53/53、立体声时长、44.1k 保持、gain=1 字节一致、
   krms/lufs 落点、no-clip、静音、analyze 不落盘、削波 WARN、帧数、阈值头）
3. 立体声压力：2 s 立体声输出时长 = 2.00 s；25 s 立体声 exit 0 且时长 = 25.00 s
4. `--gain 1` 对 MCU 全量 41 个 wav 源逐字节比对
5. LUFS 抽检三点（Adam/Ali/Hope）与改前一致
6. 性能：30 s 44.1k 单声道转换耗时
7. 落点：TTS `--target-lufs -20`、PMT `--target-krms -20.5`（`--peak-ceiling -1`）

## 期望结果

- 13/13 通过；立体声时长与源一致；`--gain 1` 41/41 无差异
- LUFS 数值 −19.45 / −25.91 / −22.61 不变；锚点 53/53 逐字节一致
- 耗时从 1.71 s 降到 ~0.1 s；落点 spread：TTS 0.28、PMT 0.00

## 功能覆盖点
- [x] 多声道时长/崩溃
- [x] 静默削波 WARN
- [x] 相位表不改锚点
- [x] 内存重构不改 LUFS 数值
- [x] 共用 walk_audio_dir 后文件数不变
- [x] 静音文件不套增益
