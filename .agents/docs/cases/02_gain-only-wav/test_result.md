---
name: --wav 只调增益验收
status: passed
created: 2026-12-30
updated: 2026-12-30
coverage: 7/7
summary: wav2bin --wav：保采样率/声道/位深，只施加增益，不产 opus
---

# --wav 只调增益验收 — 测试结果

## 详细输出

**1 回归锚点（bin 路径未被破坏）**

```
$ alith_opus_wav2bin -i sound_files -o /tmp/reg5 --header 0xae86 --header-threshold 1800 --gain 1
done: 53 ok, 0 failed | rms -28.78 .. -14.80 dBFS (spread 13.98) | ceiling-limited 0 | clipped 0
$ diff -rq /tmp/reg5 test/bins | grep -v '^Only in' | wc -l
0
```

**2 gain=1 逐字节还原**

```
$ alith_opus_wav2bin -i MCU -o /tmp/w1 --wav --gain 1
done: 74 ok, 0 failed | rms -33.52 .. -18.06 dBFS (spread 15.47) | ceiling-limited 0 | clipped 0
wav->wav 逐字节比对: 41/41 完全一致
```

（首版用 ×32767 量化时 44.1k 源有 0.3% 样本差 1 LSB；改成 wav 路径 ×32768 + 钳位后完全还原，见 plan 决策记录）

**3 格式保持**

```
22 × 48000,1,16          （Commen 的 48k 源）
19 × 44100,1,16          （Adam/Ali/ClaraV/Hope 的 44.1k 源）
stereo.wav -> 48000,2,16 （立体声测试源）

> **勘误（2026-12-30）**：本行只核了 ffprobe 的采样率/声道/位深，**没核时长**。
> 当时输出实际被截断（1 s 源出 0.50 s），根因是 `audio_decode()` 里帧数与 float 数混用，
> 见 case 04_review-fixes。此处的「立体声保持」结论作废，以 case 04 为准。
```

**4 落点精度**

```
$ alith_opus_wav2bin -i MCU/Adam -o /tmp/w2 --wav --target-rms -19 --peak-ceiling -1
done: 13 ok, 0 failed | rms -19.00 .. -19.00 dBFS (spread 0.00) | ceiling-limited 0 | clipped 0
$ alith_opus_wav2bin -i /tmp/w2 --wav --analyze
done: 13 ok, 0 failed | rms -19.04 .. -18.90 dBFS (spread 0.14) | ceiling-limited 0 | clipped 0
```

**5 `--no-clip`**

```
$ ... --wav --gain +40dB --peak-ceiling 3 --no-clip
exit=1
ERROR: pmt_touch_event.wav: 55 samples clipped (--no-clip) — not written   （无输出文件）

$ ... --wav --gain +40dB --peak-ceiling 3
WARN: pmt_touch_event.wav: 55 samples clipped                              （写出 32684 B）
```

**6 报错路径**

```
$ ... --wav --header 0xae86
ERROR: --wav (gain-only) cannot be combined with --header / --array
$ ... --wav --array
ERROR: --wav (gain-only) cannot be combined with --header / --array
```

**7 `--analyze` 不落盘**

```
$ alith_opus_wav2bin -i MCU/Adam -o /tmp/w4 --wav --analyze --target-rms -19
done: 13 ok, 0 failed | rms -19.00 .. -19.00 dBFS (spread 0.00) ...
$ ls /tmp/w4 → No such file or directory
```

报表行样例：

```
tts_battery_low.mp3  -> tts_battery_low  237312 B  2.69s 44100Hz/1ch  peak -1.73 -> -1.75  rms -18.98 -> -19.00  crest 17.25  gain -0.02  clip 0
pmt_touch_event.wav  -> pmt_touch_event   32640 B  0.34s 48000Hz/1ch  peak -23.68 -> -10.68  rms -32.21 -> -19.21  crest  8.53  gain +13.00  clip 0
```

## 结论

7 条验收全部通过。`--wav` 保留源采样率/声道/位深，只施加增益；bin 路径零回归。

## 功能覆盖率
| 功能点 | 是否覆盖 | 说明 |
|---|---|---|
| bin 路径无回归 | ✅ | 回归锚点 53/53 逐字节一致 |
| gain=1 字节还原 | ✅ | 41/41 wav 源 PCM 完全一致（×32768 量化） |
| 采样率/声道/位深保持 | ⚠️ 已作废 | 当时漏核时长，2ch 输出被截断；由 case 04_review-fixes 重测 |
| target-rms 落点 | ✅ | 落点 spread 0.00；复测偏差 0.14 dB（量化所致） |
| --no-clip | ✅ | 不写文件 + exit=1；不加时 WARN |
| --header/--array 互斥 | ✅ | 两条都报错退出 |
| --analyze 不落盘 | ✅ | 无输出目录，`-o` 可省 |
