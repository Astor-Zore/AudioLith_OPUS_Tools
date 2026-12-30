---
name: opus_convert 提示音工具
summary: 任意音频→MCU 提示音 bin 与 bin→WAV 交叉验证的双工具（C11 + miniaudio + libopus 静态）
updated: 2026-12-30
---

# opus_convert 提示音工具

> 只写当前最新状态。历史与决策见 plans/，问题见 issues/，测试见 docs/cases/。

## 职责

Clover 提示音的两个命令行工具，客户可脱离 ffmpeg / opus 工具链独立使用：

- `alith_opus_wav2bin`：任意常见音频（单文件或递归目录）→ MCU 可播的提示音 `.bin`
- `alith_opus_bin2wav`：`.bin` → 16 kHz 单声道 WAV，用于交叉验证编码效果

交付形态：两个静态二进制 + `README_zh.md` / `README_en.md`（在仓库外的客户交付目录）。

## 关键文件

| 路径 | 职责 |
|---|---|
| `src/wav2bin.c`（962 行） | 解码 → 单声道 → 重采样 → 测量/增益 → 编码 → `.bin`；参数解析、递归遍历、AR1 传输头、`.h` 数组、报表；`--wav` 只调增益分支 |
| `src/bin2wav.c`（182 行） | 80 字节帧解码回 WAV；传输头自动判定、`--header-bytes` / `--loose` |
| `src/pcm_resampler.c`（91 行）+.h | 96 抽头 Blackman 窗 sinc，直接求值（非多相表） |
| `src/wav_writer.c`（60 行）+.h | 最小 PCM16 WAV 写出；`wav_writer_write()`（单声道包装）+ `wav_writer_write_ex()`（N 声道） |
| `third_party/miniaudio.h` | 第三方解码库，单翻译单元引入（`MA_NO_ENGINE/DEVICE_IO/GENERATION`） |
| `test/bins/` | 真实素材产出 53 个 `.bin` + 53 个 `.h`（Adam/Ali/ClaraV/Hope 四音色），回归基线（本地，不入库） |
| `test/legacy/`、`test/*.wav` | 历史素材（16k/48k 立体声）与旧工具产出，交叉验证用（本地，不入库） |
| `Makefile` | 自动构建 vendored libopus 静态库并链两个工具，`-static` |

## 数据流

**wav2bin**

1. 输入：文件或目录递归（后缀白名单 wav/mp3/flac/ogg/opus/aac/m4a/mp4/wv/aiff/aif，大小写不敏感），输出目录镜像输入结构
2. `ma_decoder` 解码为 f32 单声道、保留原生采样率
3. 采样率 ≠ 16k 时走 `pcm_resampler_run`：`fc = 0.94 × 0.5 × min(in,out) / in`，`TAPS_HALF = 48`
4. **测量**（在重采样之后的 float PCM 上）：peak 取全段最大值；RMS 去静音（`|x| < -50 dBFS` 的样本排除）
5. **增益决策** `compute_gain()`：`mode` 为 `--gain`（固定）或 `--target-rms`（`target − rms_db`）；然后 `gain = min(gain, ceiling − peak_db)`，被截断置 `limited`。无增益参数时返回 0 且不施加 ceiling
6. 量化 int16：`v = src × gain`，钳位 ±1.0 **并统计削波样本数**，`lrintf(v × 32767)`；按 320 样本切帧，尾帧补零
7. `opus_encoder_create(16000, 1, OPUS_APPLICATION_VOIP)`，`BITRATE 32000` / `COMPLEXITY 1` / `VBR 0` / `FEC 0` / `DTX 0` / `PACKET_LOSS_PERC 0`；每帧写满 80 字节（不足补零，超出报错）
8. 传输头：仅当 `--header` 给了且 `raw_len < threshold`（默认 1800，严格小于）才前置 `header_len`（1..4）字节；默认**不加**
9. 写 `<base>.bin`；`--array` 时另写 `<base>.h`（`const unsigned char <sym>[]` + `<sym>_len`，**用 raw，不带头**）；`--analyze` 时这两步跳过
10. 报表一行：`peak/rms 增益前->增益后`、`crest`、`gain`（`(lim)` 标记被 ceiling 截断）、`clip`、`+hdr` / `+array` / `[analyze]`；批量末尾汇总输出 RMS 范围/极差、ceiling-limited 数、有削波的文件数

**bin2wav**

读 `.bin` → 传输头判定（`--header-bytes` 给定则用之，否则自动：`size % 80 == 0` → 无头；否则找 N∈1..4 使 `(size−N) % 80 == 0`，命中即剥 N 字节并打印字节）→ 校验 `size % 80 == 0`（否则报错，`--loose` 补零容忍）→ 逐帧 `opus_decode(320)` → 16k 单声道 PCM16 WAV。

**wav2bin --wav（只调增益，不改格式）**

1. 解码保留源采样率与声道数（`ma_decoder_config_init(f32, 0, 0)`），不再混单声道、不重采样
2. 在原生 PCM 上测量（`measure_and_decide`：peak 取全声道最大，RMS 把全部声道样本合并，-50 dBFS 样本门限）
3. 同一标量增益施加到所有声道（保持声道平衡），钳位 ±1.0 并统计削波
4. 量化用 `quant_gain_wav`（×32768 + 钳位），使 s16 源在 gain=1 时逐字节还原
5. 写 `<outdir>/<相对路径>/<base>.wav`（PCM16，源采样率/声道）；报表行显示 `size / 时长 / rate/ch`
6. `--header` / `--array` 与 `--wav` 互斥报错；`--analyze` 照旧只测不写
7. 容器只能是 WAV：vendored miniaudio 的编码器 `ma_encoder_init__internal()` 只有 `ma_encoding_format_wav` 分支（flac/mp3 仅解码器）


## 约束与坑

- **帧契约冻结**：16000/单声道/20 ms/320 样本/CBR 32 kbps/80 字节/VOIP/cplx1。任一参数改动必须同时对齐固件 `prompt_player_ops.c` 并更新双语 README。
- **传输头默认关**：`--header <hex>`（1..4 字节）才加，`--header-threshold` 默认 1800 且必须配合 `--header`；头字节无语义。小文件没加头会打 WARN 提醒。
- **ceiling 是硬上限，对所有增益模式生效**；未传任何增益参数时不施加（保证默认输出与旧版逐字节一致）。
- **被 ceiling 卡住时 输出 rms = ceiling − crest**；要让 `--target-rms T` 生效需 `ceiling ≥ T + crest`。`--peak-ceiling` 默认 `-1`。
- 削波计数在量化钳位处统计；`--no-clip` 时不写该文件、返回失败、批处理继续。
- **`--analyze` 只测不写**（仍要解码+重采样，因为测量必须在重采样后）。注意 `walk_dir()` 里 `mkdir_p(out_path)` 必须受 `!ao->analyze` 保护，否则 `--analyze` 会把输出目录树建出来（曾把 6 个空目录造到仓库根）。
- **`--wav` 的测量点在原生采样率/声道**（bin 路径在重采样到 16k 之后），同一素材两条路径的数字可能差 0.x dB，属预期。
- **量化尺度分两套**：bin 路径 ×32767（帧契约基线由来，不能改）；wav 路径 ×32768+钳位（miniaudio 解码 s16 是 ÷32768，gain=1 能逐字节还原）。改任一处都要重跑回归锚点。
- **重采样器有回归风险**：Blackman 窗映射曾写反导致带通（通带被衰减、7–9 kHz 被放大）。改它必须重跑频响测试：1k–6k 通带 / 9k@48k 混叠抑制（现行 ~78 dB）/ 12k 阻带；测稳态须跳过首尾 48 样本。
- 重采样器是直接求值，10 s 44.1k 素材约 1 s CPU；不要用长素材做批量性能基线。
- 目录模式失败计数非零时退出码 1；单文件失败返回 1。
- `test/bins/` 是回归基线，不要删改（本地保留，已 gitignore）；`third_party/miniaudio.h` 不要改。
- 回归锚点：`--header 0xae86 --header-threshold 1800 --gain 1` 对同一素材的产出与旧版 `test/bins/*.bin` 逐字节一致（已验证 53/53）。
- 实机验证状态：2026-12-04 推过 4 个 bin 到 AR1（含 2 个带 AE86 头的小文件），播放结果未记录。
- 有损编码导致解码后 RMS 与编码前目标有约 ±1 dB 浮动（实测 -21.15 .. -19.07，目标 -20），属正常。
