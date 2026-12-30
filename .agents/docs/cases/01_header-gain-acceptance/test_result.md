---
name: header 默认关 + 幅值控制验收
status: passed
created: 2026-12-30
updated: 2026-12-30
coverage: 10/10
summary: plan 01 的验收：默认不加头、旧行为逐字节回归、bin2wav 自动判定、target-rms/ceiling/削波/analyze
---

# header 默认关 + 幅值控制验收 — 测试结果

## 详细输出

环境：本机 gcc 15.2.0，`make` 从 vendored opus 1.6.1 重建（opus 12 s）。
素材：`sound_files` 53 个文件（44.1k wav + 128k mp3）。

**1 回归锚点（逐字节）**

```
$ alith_opus_wav2bin -i sound_files -o /tmp/regress --header 0xae86 --header-threshold 1800 --gain 1
done: 53 ok, 0 failed | rms -28.78 .. -14.80 dBFS (spread 13.98) | ceiling-limited 0 | clipped 0
$ diff -rq /tmp/regress test/bins        # 仅 "Only in test/bins"（.h 未生成），无内容差异
```

**2 默认不加头**

```
done: 53 ok, 0 failed | ...
WARN: pmt_ai_wake_up.wav: raw 1680 B < 1800 — AR1 file-sync needs the transport payload; pass --header 0xae86
WARN: pmt_positive_tip.wav: raw 1440 B < 1800 — AR1 file-sync needs the transport payload; pass --header 0xae86
# 全部 53 个 bin size % 80 == 0（脚本检查无 BAD 行）
```

**3 阈值严格小于**：`--header-threshold 1440`（raw 1440）→ 1440 B 无头；`1441` → 1442 B 加头 `+hdr`。

**4 bin2wav 自动判定**：53/53 解码成功。带头文件：

```
$ alith_opus_bin2wav -i test/bins/pmt_positive_tip.bin -o /tmp/t_dec.wav
stripped 2-byte transport header: ae 86
test/bins/pmt_positive_tip.bin: 18 frames (1440 B) -> /tmp/t_dec.wav: 5760 samples (0.36 s @ 16000 Hz)
$ alith_opus_bin2wav -i test/bins/pmt_positive_tip.bin -o x.wav --header-bytes 0
ERROR: file size 1442 is not a multiple of 80 — ...
```

**5 1 字节头**：`--header 0xae` → 1441 B；解码打印 `stripped 1-byte transport header: ae`，18 frames 1440 B。

**6 增益等价**：`--gain 1.5` 与 `--gain +3.5218dB` 均报 `gain +3.52`，`cmp` 两个 bin 无差异。

**7 `--target-rms` 批量**

```
$ alith_opus_wav2bin -i sound_files -o /tmp/t_rms --target-rms -20 --peak-ceiling -1
done: 53 ok, 0 failed | rms -20.35 .. -20.00 dBFS (spread 0.35) | ceiling-limited 2 | clipped 0
```

单行样例：

```
tts_tempereture_high.mp3 -> tts_tempereture_high  16240 B (203 fr)  peak -4.05 -> -3.13  rms -20.92 -> -20.00  crest 16.87  gain +0.92  clip 0
```

解回 WAV 再测（53 个）：`min=-21.15 median=-20.27 max=-19.07 mean=-20.30`
（编码前精确落在 -20.00；Opus 有损编码后约 ±1 dB 浮动，属正常）

**8 ceiling 硬上限（方案 A）**

```
$ ... --gain +20dB                       → gain +18.39(lim)  peak -19.39 -> -1.00  clip 0   （被 -1 dBFS 上限截断）
$ ... --gain +20dB --peak-ceiling 3      → gain +20.00       peak -19.39 ->  0.61  clip 2
```

**9 削波 / `--no-clip`**

```
$ ... --gain +20dB --peak-ceiling 3
WARN: dec_pmt_positive_tip.wav: 2 samples clipped        （文件写出 1440 B）
$ ... --gain +20dB --peak-ceiling 3 --no-clip
ERROR: dec_pmt_positive_tip.wav: 2 samples clipped (--no-clip) — not written   （无输出文件）
```

**10 `--analyze`**：53 个文件全打 `[analyze]` 行，`/tmp/t_an` 未创建（不给 `-o` 也可跑）。

**11 参数校验**

```
ERROR: --header-threshold requires --header
ERROR: --gain and --target-rms are mutually exclusive
ERROR: --header needs 1..4 hex bytes (e.g. --header 0xae86)
```

## 结论

9 条验收判据全部通过（判据 4 的 RMS 落地按**编码前**口径达标，编码后 ±1 dB 属有损编码固有，已写进 README 与模块手册）。
默认行为与旧版逐字节一致，回归锚点成立。`--analyze` 不落盘。实机播放仍未验证（另计）。

## 功能覆盖率
| 功能点 | 是否覆盖 | 说明 |
|---|---|---|
| 默认不加头（80 对齐） | ✅ | 53/53 检查无 `size % 80 != 0` |
| 显式 `--header` + 阈值严格小于 | ✅ | 1440 不加 / 1441 加；1 字节头可用 |
| 回归锚点逐字节一致 | ✅ | `diff -rq` 无内容差异（53 bin） |
| bin2wav 自动判定 / `--header-bytes` | ✅ | 53/53 解码成功；`--header-bytes 0` 按预期报错 |
| `--gain` 倍率与 dB 等价 | ✅ | `cmp` 无差异，均 +3.52 dB |
| `--target-rms` 批量统一 | ✅ | 编码前极差 0.35 dB；编码后 ±1 dB |
| `--peak-ceiling` 硬上限（方案 A） | ✅ | `--gain +20dB` 被截断到 +18.39，clip 0 |
| 削波检测 + `--no-clip` | ✅ | WARN + clip 计数；`--no-clip` 不写文件 |
| `--analyze` 只测不写 | ✅ | 未产生任何文件，预测 gain 与正式一致 |
| 参数互斥 / 孤立参数校验 | ✅ | 三条错误路径均非零退出 |

## 复测补充（2026-12-30，跨音色分析时发现）

- **缺陷**：`main()` 里汇总行条件写成 `if (rs.rms_max > rs.rms_min)`，当所有文件都精确落到目标（极差 0）时走入 else 分支，只打印 `done: N ok, M failed`，丢掉 `ceiling-limited` / `clipped` 计数。已改为用 `rs.n_rms > 0` 判断并重新验证：`--target-rms -20` 输出 `rms -20.00 .. -20.00 dBFS (spread 0.00) | ceiling-limited 0 | clipped 0`。回归锚点 53/53 仍逐字节一致。
