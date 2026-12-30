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
| `src/wav2bin.c`（477 行） | 解码 → 单声道 → 重采样 → 编码 → `.bin`；参数解析、递归遍历、AE86 头、`.h` 数组 |
| `src/bin2wav.c`（157 行） | 80 字节帧解码回 WAV；`--strip-2` / `--loose` |
| `src/pcm_resampler.c`（91 行）+.h | 96 抽头 Blackman 窗 sinc，直接求值（非多相表） |
| `src/wav_writer.c`（49 行）+.h | 最小 PCM16 单声道 WAV 写出 |
| `third_party/miniaudio.h` | 第三方解码库，单翻译单元引入（`MA_NO_ENGINE/DEVICE_IO/GENERATION`） |
| `test/bins/` | 真实素材产出 53 个 `.bin` + 53 个 `.h`（Adam/Ali/ClaraV/Hope 四音色），回归基线 |
| `test/legacy/`、`test/*.wav` | 历史素材（16k/48k 立体声）与旧工具产出，交叉验证用 |
| `Makefile` | 自动构建 libopus 静态库并链两个工具，`-static` |

## 数据流

**wav2bin**

1. 输入：文件或目录递归（后缀白名单 wav/mp3/flac/ogg/opus/aac/m4a/mp4/wv/aiff/aif，大小写不敏感），输出目录镜像输入结构
2. `ma_decoder` 解码为 f32 单声道、保留原生采样率
3. 采样率 ≠ 16k 时走 `pcm_resampler_run`：`fc = 0.94 × 0.5 × min(in,out) / in`，`TAPS_HALF = 48`
4. 量化 int16：钳位到 ±1.0，`lrintf(v × 32767)`；按 320 样本切帧，尾帧补零
5. `opus_encoder_create(16000, 1, OPUS_APPLICATION_VOIP)`，`BITRATE 32000` / `COMPLEXITY 1` / `VBR 0` / `FEC 0` / `DTX 0` / `PACKET_LOSS_PERC 0`；每帧写满 80 字节（不足补零，超出报错）
6. 若 `raw_len < threshold`（默认 1800）且未 `--no-header`：前置 2 字节头（默认 `AE 86`）
7. 写 `<base>.bin`；`--array` 时另写 `<base>.h`（`const unsigned char <sym>[]` + `<sym>_len`，**用 raw，不带头**）

**bin2wav**

读 `.bin` →（可选 `--strip-2` 跳 2 字节）→ 校验 `size % 80 == 0`（否则报错，`--loose` 补零容忍）→ 逐帧 `opus_decode(320)` → 16k 单声道 PCM16 WAV。

## 约束与坑

- **帧契约冻结**：16000/单声道/20 ms/320 样本/CBR 32 kbps/80 字节/VOIP/cplx1。任一参数改动必须同时对齐固件 `prompt_player_ops.c` 并更新双语 README。
- **AE86 头只在 raw < 1800 字节时加**，`--array` 的 `.h` 永不带头；头 2 字节本身无语义，仅满足 AR1 传输规则。
- **bin2wav 对带头文件会直接报错**（如 1682 % 80 ≠ 0），提示里已写"try --strip-2"——是预期行为，不是 bug。
- **重采样器有回归风险**：Blackman 窗映射曾写反导致带通（通带被衰减、7–9 kHz 被放大）。改它必须重跑频响测试：1k–6k 通带 / 9k@48k 混叠抑制（现行 ~78 dB）/ 12k 阻带；测稳态须跳过首尾 48 样本。
- 重采样器是直接求值，10 s 44.1k 素材约 1 s CPU；不要用长素材做批量性能基线。
- 目录模式失败计数非零时退出码 1；单文件失败返回 -1。
- `usage()` 文案有一处笔误：格式串开头多了 `dir>`，会打印成 `dir>alith_opus_wav2bin -i ...`（仅影响帮助文本）。
- `test/bins/` 是回归基线，不要删改；`third_party/miniaudio.h` 不要改。
- 实机验证状态：2026-12-04 推过 4 个 bin 到 AR1（含 2 个带 AE86 头的小文件），播放结果未记录。
- 该目录不是 git 仓库，改动没有版本历史兜底。
