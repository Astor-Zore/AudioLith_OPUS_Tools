---
name: 响度工具验收
status: passed
created: 2026-12-30
updated: 2026-12-30
coverage: 11/11
summary: alith_opus_loudness 三模式 + ceiling/no-clip/analyze + wav2bin 纯转换回归
---

# 响度工具验收 — 测试结果

## 详细输出

**1 wav2bin 纯转换回归**

```
$ alith_opus_wav2bin -i sound_files -o /tmp/reg7 --header 0xae86 --header-threshold 1800
done: 53 ok, 0 failed
$ diff -rq /tmp/reg7 test/bins | grep -v '^Only in' | wc -l
0
```

**2 旧增益参数已删**

```
$ alith_opus_wav2bin -i MCU/Prompt -o /tmp/x --gain 1
（打印 usage）exit=1
```

**3 `--gain 1` 字节还原**

```
$ alith_opus_loudness -i MCU/TTS -o /tmp/l1/TTS --gain 1
done: 52 ok, 0 failed | ceiling-limited 0 | clipped 0
$ alith_opus_loudness -i MCU/Prompt -o /tmp/l1/Prompt --gain 1
done: 22 ok, 0 failed | ceiling-limited 0 | clipped 0
wav→wav 逐字节比对: 41/41 完全一致
```

**4 LUFS 数值正确**

```
Adam/tts_battery_critical.wav  →  lufs -19.45   （python BS.1770 参考 -19.45）
Ali/tts_ota_successful.mp3     →  lufs -25.91   （ffmpeg ebur128 -25.9）
Hope/tts_battery_low.wav       →  lufs -22.61   （ffmpeg ebur128 -22.6）
```

**5 TTS 落点（Integrated LUFS -20）**

```
$ alith_opus_loudness -i MCU/TTS/Adam -o /tmp/l2/Adam --target-lufs -20 --peak-ceiling -1
done: 13 ok, 0 failed | landed -20.28 .. -20.00 (spread 0.28) | ceiling-limited 1 | clipped 0
$ alith_opus_loudness -i /tmp/l2/Adam --analyze
lufs -20.28 .. -20.00
```

**6 Prompt 落点（K 加权门限 RMS -20.5）**

```
$ alith_opus_loudness -i MCU/Prompt -o /tmp/l2/Prompt --target-krms -20.5 --peak-ceiling -1
done: 22 ok, 0 failed | landed -20.50 .. -20.50 (spread 0.00) | ceiling-limited 0 | clipped 0
```

**7 <400 ms 用 LUFS 报错**

```
$ alith_opus_loudness -i MCU/Prompt/pmt_touch_event.wav -o /tmp/l3 --target-lufs -20
ERROR: pmt_touch_event.wav: shorter than 400 ms — integrated LUFS is undefined; use --target-krms
$ alith_opus_loudness -i MCU/Prompt/pmt_touch_event.wav -o /tmp/l3 --target-krms -20.5
pmt_touch_event.wav -> pmt_touch_event  32640 B  0.34s 48000Hz/1ch  peak -23.68  krms -31.89  lufs n/a  crest 8.21  gain +11.39  clip 0
```

**8 `--no-clip`**

```
$ ... --gain +40dB --peak-ceiling 3 --no-clip
ERROR: pmt_touch_event.wav: 55 samples clipped (--no-clip) — not written
no-clip exit=1        （无输出文件）
```

**9 `--analyze` 不落盘 / 模式互斥**

```
$ alith_opus_loudness -i MCU/Prompt -o /tmp/l5 --analyze --target-krms -20.5
done: 22 ok, 0 failed | ceiling-limited 0 | clipped 0
$ ls /tmp/l5 → No such file or directory

$ ... --gain 1 --target-krms -20
ERROR: pick one of --gain / --target-krms / --target-lufs
$ ... -i MCU/Prompt            （无模式无 -o）
ERROR: need a mode and -o (or use --analyze)
```

**10 格式保持**

```
Prompt/pmt_touch_event.wav   → 48000,1,16
TTS/Adam/tts_battery_critical.wav → 44100,1,16
st.wav (立体声 48k 正弦)     → 48000,2     gain +4.00
```

**11 两步链路**

```
$ alith_opus_loudness -i MCU/Prompt -o /tmp/p1 --target-krms -20.5 --peak-ceiling -1
done: 22 ok, 0 failed | landed -20.50 .. -20.50 (spread 0.00) | ceiling-limited 0 | clipped 0
$ alith_opus_wav2bin -i /tmp/p1 -o /tmp/p2 --header 0xae86 --header-threshold 1800
done: 22 ok, 0 failed
bin 22 个, 带 2 字节头的 8 个, 全部合规: True
```

`--array` 也复核：`boot_start.wav` → `boot_start.h`，`boot_start_len = 3120`。

## 结论

11 条验收全部通过。响度均衡已完全拆出，wav2bin 回归纯转换且零回归。

## 功能覆盖率
| 功能点 | 是否覆盖 | 说明 |
|---|---|---|
| wav2bin 纯转换无回归 | ✅ | 53/53 逐字节一致 |
| 增益参数已删 | ✅ | `--gain` 打印 usage，exit=1 |
| gain=1 字节还原 | ✅ | 41/41 一致（×32768 量化） |
| LUFS 数值正确 | ✅ | 与 ffmpeg ebur128 差 ≤0.05 dB |
| target-lufs 落点 | ✅ | spread 0.28，1 个 ceiling-limited |
| target-krms 落点 | ✅ | spread 0.00，0 limited |
| <400ms 报错 | ✅ | ERROR + 提示改用 --target-krms |
| --no-clip | ✅ | 不写文件 + exit 1 |
| --analyze / 互斥 | ✅ | 不落盘；两模式同给报错 |
| 格式保持 | ✅ | 44.1k/48k/2ch 全部保持 |
| 两步链路 | ✅ | 22 bin 合规，8 个带 AE86 头 |
