---
name: 术语表
summary: Clover 提示音链路的术语与缩写：opus bin、AR1 传输头、帧契约、音色
updated: 2026-12-30
---

# 术语表

## 文件与格式

| 术语 | 含义 |
|---|---|
| 提示音 bin（prompt .bin） | MCU 播放用的 raw Opus 帧文件：无 Ogg 封装、80 字节帧直接首尾拼接 |
| 帧契约（device contract） | 16000 Hz / 单声道 / 20 ms 帧（320 样本）/ CBR 32000 bps / 每帧恰好 80 字节 / `OPUS_APPLICATION_VOIP` / complexity 1 / VBR·FEC·DTX 关 / 尾帧补零。来自固件 `prompt_player_ops.c`，不是工具自定 |
| 裸帧 | 单帧 opus 包，20 ms @32 kbps CBR 恒为 80 字节 |
| `--array` / `.h` 数组 | 内置提示音（编译进固件）：`const unsigned char <sym>[]` + `<sym>_len`，**永不带**传输头 |
| `opus_default_prompt.h` | 固件里内置提示音的资源数组头 |

## AR1 传输

| 术语 | 含义 |
|---|---|
| AR1 | 通过 SPI 把 persist 分区文件同步到 MCU `/tmp` 的文件同步服务 |
| AR1 传输头 / AE86 payload | 开启 `--header` 后，裸帧 **小于 1800 字节**时文件头前置的 payload（默认例 `0xAE 0x86`，允许 1..4 字节）；AR1 传输时剥掉，MCU 看不到；字节值本身无意义。**默认不开启** |
| 阈值 1800 | 加传输头的上限（严格 `<`），由 `--header-threshold` 控制。历史上曾用 8192 / 8000 / 1800 三个值，现行 1800 |
| crest | `peak − rms`（动态度，dB）。被 ceiling 卡住时 `输出 rms = ceiling − crest` |
| ceiling-limited | 增益被 `--peak-ceiling` 截断的标记，报表里打 `(lim)` |

## 响度计量

| 术语 | 含义 |
|---|---|
| K 加权（K-weighting） | ITU-R BS.1770 的两级预滤波：+4 dB 高架（f0≈1681.97 Hz）+ RLB 高通（f0≈38.14 Hz），模拟人耳对低频不敏感 |
| K 加权门限 RMS（krms） | K 加权信号的 RMS，门限 -50 dBFS（**在未加权信号上判静音**）。任何时长都有定义；用于 pmt |
| Integrated LUFS | BS.1770-4 积分响度：400 ms 块 / 100 ms 跳、绝对门限 -70 LUFS、相对门限 -10 LU。需 ≥400 ms，否则无定义；用于 tts |
| Momentary LUFS | 单个 400 ms 滑窗的响度（未门控）。未采用：归约成单一数字时聚合方式不唯一，且会把带重音节的片段压下去 |
| crest（响度口径） | `peak − 指标值`；它决定目标能不能达成：要全部不被 ceiling 限需 `target ≤ ceiling − max_crest` |

## 设备侧

| 术语 | 含义 |
|---|---|
| persist 分区路径 | `/mnt/vendor/persist/mcu/audio/`，prompt bin 落地处 |
| 资源表 | 固件里的提示音文件名表（`tts_*` / `pmt_*`）；push 的文件名必须与之一致 |
| 音色 | 四套提示音素材子目录：Adam / Ali / ClaraV / Hope |
| 串口 shell 命令 | `prompt play <id> <mode> <scene_id>`、`prompt status` |

## 工具与工作流

| 术语 | 含义 |
|---|---|
| `alith_opus_loudness` | 只调响度不转格式：`--gain` / `--target-krms` / `--target-lufs` + ceiling/no-clip/analyze，输出同采样率/声道 PCM16 WAV |
| `alith_opus_wav2bin` | 任意音频 → 提示音 bin（纯转换，递归目录、AE86 头、`--array`）；**无增益参数** |
| `alith_opus_bin2wav` | 提示音 bin → 16 kHz 单声道 WAV，交叉验证用 |
| `opus_bin_cvt` | 旧 CLI（mode 2 解码 / mode 3 编码），旧 shell 工作流的核心，已退役，仅留作交叉验证 |
| 旧 shell 工作流 | `all2wav.sh` / `wav2opus.sh` / `all2bin.sh` / `bin2wav.sh` / `sound2bin.sh` + ffmpeg + `header.bin`，已被 C 工具替代 |
