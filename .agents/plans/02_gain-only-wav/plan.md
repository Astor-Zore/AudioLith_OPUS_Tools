---
name: 只调增益不改格式（--wav 模式）
status: shipped
stage: finalized
created: 2026-12-30
updated: 2026-12-30
summary: wav2bin 增加 --wav：保留源采样率/声道/位深，只施加 gain/target-rms，输出 WAV（PCM16），不编码 opus
---

# 只调增益不改格式（--wav 模式）

> 本计划的产出物（html 原型 / 图 / 脚本 / 数据）一律放本目录或 `artifacts/`，正文用相对链接。

## 目标

需要一个能力：输入任意音频（wav/mp3/…），**只改音量**（`--gain` / `--target-rms` / `--peak-ceiling` / `--no-clip`），
输出保持源采样率、声道数、位深的 WAV，不产出 opus bin。

## 实施步骤
- [x] `wav_writer.c/.h`：加 `wav_writer_write_ex(path, rate, channels, int16, n_frames)`，N 声道头；原 `wav_writer_write()` 变 channels=1 的包装
- [x] `wav2bin.c`：`mono_pcm_t` 加 `channels`；`decode_any(path, mono_mixdown, out)` 支持保声道；`amp_opts_t` 加 `wav_out`
- [x] 抽共用辅助：`measure_and_decide()` / `quant_gain()` / `agg_stats()` / `clip_check()`，bin 路径复用（行为不变）
- [x] 新增 `quant_gain_wav()`：×32768 + 钳位，s16 源在 gain=1 时逐字节还原
- [x] 新增 `convert_gain_wav()`：原生采样率/声道测量 → 增益 → 写 `<outdir>/<base>.wav`
- [x] 参数 `--wav`，与 `--header` / `--array` 互斥报错；`--analyze` 照旧；Makefile 加 `src/wav_writer.c`

## 决策与权衡

- **为什么是 `--wav` 开关而不是第三个二进制**：整条链路（解码/测量/增益决策/报表/批量遍历）90% 相同，拆二进制要复制 ~200 行参数解析且会漂移。
- **为什么容器只能是 WAV**：vendored miniaudio 的 `ma_encoder_init__internal()` switch 里只有 `ma_encoding_format_wav` 一个分支（flac/mp3 只有解码器）。写 mp3 需引入 LAME 等新依赖，且是对已有损素材的二次有损编码 —— 更差。
- **测量点在原生采样率/声道**（bin 路径在重采样到 16k 之后）：`--wav` 量的是它真正写出去的那份音频，所以两路径的数字可能差 0.x dB，属预期。
- **多声道**：施加同一个标量增益（保持声道平衡）；peak 取全声道最大，RMS 把全部声道样本合并算。
- **量化尺度**：bin 路径保持 ×32767（帧契约基线的由来，不能动）；wav 路径用 ×32768 + 钳位，因为 miniaudio 解码 s16 是 ÷32768 —— 这样 gain=1 能逐字节还原源文件。

## 决策记录

- 保留格式的范围 → 采样率 / 声道 / 位深（PCM16），容器统一 WAV
- mp3 输入 → 输出 WAV（解码后 PCM 无损保存），不做 mp3→mp3
- `--header`/`--array` 与 `--wav` 同时给 → 报错退出，不静默忽略
- `--wav` + `--analyze` → 只测量不写文件（`-o` 可省）
- WAV 报告行与 bin 报告行分开：`size  duration  rate/ch  peak→ rms→ crest gain clip`
- 输出文件名 `<outdir>/<相对路径>/<base>.wav`，保持输入目录结构

## Review 记录

验收数据见 `docs/cases/02_gain-only-wav/`。

## 验收
- [x] `--wav --gain 1` 对 41 个 wav 源逐字节还原（PCM 完全一致）
- [x] 48k 源保持 48k、44.1k 保持 44.1k；立体声源保持 2ch
- [x] `--wav --target-rms -19` 落点精确（spread 0.00），复测 -19.04 .. -18.90
- [x] `--wav --no-clip` 削波时不写文件且退出码 1；不加时 WARN + 写出
- [x] `--wav --header` / `--wav --array` 报错
- [x] bin 路径回归锚点 53/53 逐字节一致

## 结果（完成后回写 docs 模块手册）

已写入 `docs/modules/03_opus-convert.md`、`02_env-build.md` 与双语 README（客户手册）。
