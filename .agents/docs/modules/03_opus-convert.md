---
name: opus_convert 提示音工具
summary: 任意音频→响度均衡 WAV→MCU 提示音 bin 的三工具链（C11 + miniaudio + libopus 静态）
updated: 2026-12-30
---

# opus_convert 提示音工具

> 只写当前最新状态。历史与决策见 plans/，问题见 issues/，测试见 docs/cases/。

## 职责

Clover 提示音的三个命令行工具，客户可脱离 ffmpeg / opus 工具链独立使用：

- `alith_loudness`：**只调响度**，不转格式。任意音频 → 同采样率/声道/位深的 PCM16 WAV
- `alith_opus_wav2bin`：**只做转换**。任意音频 → MCU 可播的提示音 `.bin`（帧契约 + 传输头 + `.h` 数组）
- `alith_opus_bin2wav`：`.bin` → 16 kHz 单声道 WAV，用于交叉验证编码效果

典型链路：`loudness`（定电平，输出 WAV）→ `wav2bin`（编码成 bin）。
交付形态：三个静态二进制 + `README_zh.md` / `README_en.md`（在仓库外的客户交付目录）。

## 关键文件

| 路径 | 职责 |
|---|---|
| `src/loudness_main.c`（~420 行） | 响度工具 CLI：`--gain` / `--target-krms` / `--target-lufs` + ceiling/no-clip/analyze；增益施加与 WAV 写出 |
| `src/loudness.c`（~215 行）+.h | BS.1770-4 K 加权（运行时按 fs 推导系数）、K 加权门限 RMS、Integrated LUFS |
| `src/wav2bin.c`（~510 行） | 解码 → 单声道 → 重采样 → 编码 → `.bin`；AR1 传输头、`.h` 数组、递归遍历、报表 |
| `src/bin2wav.c`（182 行） | 80 字节帧解码回 WAV；传输头自动判定、`--header-bytes` / `--loose` |
| `src/audio_decode.c`（~90 行）+.h | miniaudio 解码为 float PCM（`MA_IMPLEMENTATION` 在此）；可保留源声道/采样率 |
| `src/cli_common.c`（~200 行）+.h | `parse_db` / `parse_gain` / `mkdir_p` / `is_audio_ext` / `write_all` / `walk_audio_dir`（两工具共用的递归遍历） |
| `src/pcm_resampler.c`（~150 行）+.h | 96 抽头 Blackman 窗 sinc；按 `period = out/gcd(in,out)` 预计算相位表（≤2048 相位，超了回退直接求值） |
| `src/wav_writer.c`（60 行）+.h | 最小 PCM16 WAV 写出；`wav_writer_write()`（单声道包装）+ `wav_writer_write_ex()`（N 声道） |
| `third_party/miniaudio.h` | 第三方解码库，单翻译单元引入（`MA_NO_ENGINE/DEVICE_IO/GENERATION`） |
| `test/bins/` | 真实素材产出 53 个 `.bin` + 53 个 `.h`，回归基线（本地，不入库） |
| `Makefile` | 自动构建 vendored libopus 静态库并链三个工具，`-static`；`make check` |
| `scripts/check.sh` | 自包含验收（python3 造夹具，不依赖 ffmpeg）：格式/时长、落点、守卫、削波告警；传语料目录才跑 53 锚点比对 |

## 数据流

**alith_loudness（只调响度）**

1. 输入：文件或目录递归（后缀白名单，大小写不敏感），输出目录镜像输入结构
2. `audio_decode(path, 0)` 解码为 f32，**保留源采样率与声道数**
3. `loudness_measure()`（单遍：只留每帧功率的 float 数组，不存加权信号/前缀和）：
   - `peak_db`：全声道最大绝对值
   - `krms_db`：K 加权后 RMS，**门限在未加权信号上判**（`|x| < -50 dBFS` 视为静音），门限通过的样本累加加权平方
   - `lufs`：BS.1770-4 integrated，400 ms 块 / 100 ms 跳（75% 重叠）、绝对门限 -70 LUFS、相对门限 -10 LU；**不足 400 ms 则 `lufs_valid = 0`**；多声道按等权（1.0）求和，未做 5.1 的 1.41 环绕加权
   - `crest_db = peak_db − krms_db`
   - 全静音（`peak_db ≤ -199`）时不做增益计算，`gain = +0.00` 并打 WARN
4. 增益决策：`want = target − metric`（或 `--gain` 给定值），再 `gain = min(want, ceiling − peak_db)`，被截断标 `(lim)`
5. 同一标量增益施加到所有声道；钳位 ±1.0 并统计削波样本；量化 `lrintf(v × 32768)` + 钳位到 int16 范围
6. 写 `<outdir>/<相对路径>/<base>.wav`（PCM16，源采样率/声道）；报表行 `peak / krms / lufs / crest / gain / clip`
7. 批量末尾汇总：`landed min..max (spread)`、`ceiling-limited`、`clipped`

**alith_opus_wav2bin（只做转换）**

1. `audio_decode(path, 1)` 解码为 f32 单声道
2. 采样率 ≠ 16k 时走 `pcm_resampler_run`：`fc = 0.94 × 0.5 × min(in,out) / in`，`TAPS_HALF = 48`
   —— **只重采样一次**，报表指标和编码共用同一份 16 kHz 缓冲
3. 量化 int16（钳位 ±1.0，`lrintf(v × 32767)`），按 320 样本切帧，尾帧补零；超过满刻度的样本**计数并在报表后打 WARN**
4. `opus_encoder_create(16000, 1, OPUS_APPLICATION_VOIP)`，`BITRATE 32000` / `COMPLEXITY 1` / `VBR 0` / `FEC 0` / `DTX 0` / `PACKET_LOSS_PERC 0`；每帧写满 80 字节
5. 传输头：仅当 `--header` 给了且 `raw_len < threshold`（默认 1800，严格小于）才前置；默认**不加**
6. 写 `<base>.bin`；`--array` 另写 `<base>.h`（用 raw，不带头）；`--analyze` 跳过写盘
7. 报表一行：`size / frames / peak / rms / crest` + `+hdr` / `+array` / `[analyze]`；小 bin 没带头打 WARN

**alith_opus_bin2wav**

读 `.bin` → 传输头判定（`--header-bytes` 给定则用之，否则自动：`size % 80 == 0` → 无头；否则找 N∈1..4 使 `(size−N) % 80 == 0`）→ 校验 `size % 80 == 0`（`--loose` 补零容忍）→ 逐帧 `opus_decode(320)` → 16k 单声道 PCM16 WAV。

## 约束与坑

- **帧契约冻结**：16000/单声道/20 ms/320 样本/CBR 32 kbps/80 字节/VOIP/cplx1。任一参数改动必须同时对齐固件 `prompt_player_ops.c` 并更新双语 README。
- **工具分工不能混**：响度只在 `loudness` 里做，`wav2bin` 不再有任何增益参数（`--gain` 会打印 usage 退出 1）。
- **测量域**：`loudness` 在原生采样率/声道测，`wav2bin` 在重采样到 16k 之后测（仅用于报表）。同一素材两边数字可差 0.x dB。
- **门限在未加权信号上判**（`-50 dBFS`），测量在 K 加权信号上。改口径要重标目标值。
- **`--target-lufs` 遇 <400 ms 文件报错**，不静默回退到别的口径（pmt 有 3 个 0.34–0.36 s 的文件）。
- **tts 用 Integrated LUFS，pmt 用 K 加权门限 RMS**：pmt 短且稀疏，400 ms 块会把静音尾巴算进去，LUFS 比 RMS 低 6.8 dB、极差大 4 dB。
- **量化尺度分两套**：bin 路径 ×32767（帧契约基线由来，不能改）；loudness 路径 ×32768+钳位（miniaudio 解码 s16 是 ÷32768，`--gain 1` 能逐字节还原）。改任一处都要重跑回归锚点。
- **ceiling 是硬上限**；被卡住时 `输出 rms = ceiling − crest`，要让目标生效需 `ceiling ≥ target + crest`。默认 `-1`。
- 削波计数在量化钳位处统计；`--no-clip` 时不写该文件、返回失败、批处理继续。
- **`--analyze` 只测不写**；`walk_audio_dir()` 的 `make_dirs` 参数由调用方传 `!analyze`，不要在遍历里无条件建目录（否则会把输出目录树造出来）。
- **`audio_decode()` 的 `len`/`cap` 以 float 计，`ma_decoder_read_pcm_frames()` 以帧计**：多声道时必须先 `(cap - len) / chans`，返回后 `len += got * chans`。搞反会截断（2 s 立体声出 1 s）甚至越界崩溃。
- **重采样相位表不能改到「近似」**：表按 `period = out/gcd(in,out)` 建，改动后必须 `make check <语料>` 确认 53 个锚点逐字节一致。
- **重采样器有回归风险**：Blackman 窗映射曾写反导致带通。改它必须重跑频响测试：1k–6k 通带 / 9k@48k 混叠抑制（现行 ~78 dB）/ 12k 阻带；测稳态须跳过首尾 48 样本。
- 目录模式失败计数非零时退出码 1；单文件失败返回 1。
- `test/bins/` 是回归基线，不要删改（本地保留，已 gitignore）；`third_party/miniaudio.h` 不要改。
- 回归锚点：`--header 0xae86 --header-threshold 1800`（**无 `--gain`**）对同一素材的产出与 `test/bins/*.bin` 逐字节一致（53/53）。
- 实机验证状态：2026-12-04 推过 4 个 bin 到 AR1，播放结果未记录。
- 有损编码导致解码后 RMS 与编码前目标有约 ±1 dB 浮动，属正常。
- Opus 解码过冲可达 +0.84 dB：ceiling -1 时解码峰值可能到 -0.2 dBFS（仍在 0 以下）。
