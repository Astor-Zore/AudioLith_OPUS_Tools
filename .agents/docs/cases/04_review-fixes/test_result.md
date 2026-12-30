---
name: 04_review-fixes
status: passed
created: 2026-12-30
updated: 2026-12-30
---

# 04_review-fixes — 测试结果

## 详细输出

```
$ make check <语料目录>
== 1. format-contract anchor (53 golden .bin) ==
  ok    53 golden bins byte-identical
== 2. loudness: format + duration preserved ==
  ok    stereo 2 s stays 2 s (no truncation)
  ok    44.1k mono unchanged
  ok    --gain 1 s16 payload byte-exact
== 3. loudness: target landing ==
  ok    --target-krms -20.5 lands -20.50
  ok    --target-lufs -20 lands -20.00
== 4. loudness: guards ==
  ok    --no-clip exits 1
  ok    --no-clip writes nothing
  ok    silence keeps gain +0.00
== 5. loudness: --analyze writes nothing ==
  ok    --analyze creates no output dir
== 6. wav2bin: clip warning + pure conversion ==
  ok    hot float input warns about clipping
  ok    44.1k -> 16k frame math (75 frames)
  ok    threshold forces the 2 B AR1 header

passed 13, failed 0
```

```
# 立体声（修 P0 前：1 s 源 → 0.50 s；25 s 源 → Segmentation fault exit 139）
st2.wav  -> st2   384000 B  2.00s 48000Hz/2ch  peak -21.07  krms -24.00  lufs -21.76  crest 2.92  gain +0.00  clip 0
st25.wav -> st25 4800000 B 25.00s 48000Hz/2ch  peak -21.07  krms -24.00  lufs -21.76  crest 2.92  gain +0.00  clip 0
ffprobe duration: 2.000000 / 25.000000   exit=0

# gain=1 逐字节
done: 74 ok, 0 failed | ceiling-limited 0 | clipped 0
41/41 完全一致

# 削波告警（+6 dBFS float 输入）
WARN: hot2.wav: 13360 samples above full scale were clipped

# 全静音
WARN: sil.wav: digital silence — level unchanged
sil.wav -> sil  96000 B  1.00s 48000Hz/1ch  peak -200.00  krms -200.00  lufs n/a  crest 0.00  gain +0.00  clip 0

# 落点复测
TTS/Adam  --target-lufs -20   : done: 13 ok, 0 failed | landed -20.28 .. -20.00 (spread 0.28) | ceiling-limited 1 | clipped 0
PMT       --target-krms -20.5 : done: 22 ok, 0 failed | landed -20.50 .. -20.50 (spread 0.00) | ceiling-limited 0 | clipped 0

# LUFS 抽检不改
tts_battery_critical.wav -19.45 / tts_ota_successful.mp3 -25.91 / tts_battery_low.wav -22.61

# 性能（30 s 44.1k 单声道）
1.71 s → 0.96 s（去掉重复重采样）→ 0.12 s（相位表）
```

## 结论

7 项修复全部生效，53 锚点逐字节一致，`--gain 1` 41/41 还原，立体声时长正确且不再崩。
case 02 里“立体声保持”的结论作废，以本条为准。

## 功能覆盖率
| 功能点 | 是否覆盖 | 说明 |
|---|---|---|
| 多声道时长 | ✅ | 2 s / 25 s 与源一致，exit 0 |
| 53 锚点 | ✅ | 逐字节一致（相位表改后重跑） |
| gain=1 还原 | ✅ | 41/41 |
| LUFS 数值不变 | ✅ | 三点抽检完全一致 |
| 静默削波 WARN | ✅ | 13360 samples clipped |
| 全静音保护 | ✅ | gain +0.00 + WARN |
| 共用遍历 | ✅ | TTS 13 / PMT 22 文件数不变 |
| 内存降低 | ✅ | 5 min 立体声 460 MB → 173 MB（算术） |
| 自动化验收 | ✅ | `make check` 13 项 |
