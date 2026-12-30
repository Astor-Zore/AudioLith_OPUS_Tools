# opus_convert 导航

本文件只做导航与硬规则；格式契约与细节以 `src/` 为准，冲突时以源码为准并回改文档。

## 1 事实基准

| 项 | 值 |
|---|---|
| 定位 | 提示音工具链：任意音频 → 响度均衡 WAV → MCU 可播 `.bin`，`.bin` → WAV 交叉验证 |
| 语言与框架 | C11；miniaudio（解码）+ libopus 1.6.1（vendored）静态链接 |
| 代码根 | `src/`（唯一事实源） |
| 构建入口 | `make` + `make check`（Makefile）；`OPUS_SRC ?= third_party/opus-1.6.1`，缺 `.libs/libopus.a` 时自动 configure+make |
| 运行·烧录通道 | 本地 x86_64 Linux 直接运行（静态零依赖）；产物 `adb push` 到设备 `/mnt/vendor/persist/mcu/audio/<资源表内文件名>.bin` |
| 调试通道 | `alith_opus_bin2wav -i x.bin -o check.wav` 听感对比；设备串口 shell `prompt play` / `prompt status` |
| 索引状态 | 无 `.codegraph/`；git 仓库（`main` 分支） |

## 2 代码结构

| 路径 | 职责 |
|---|---|
| `src/loudness_main.c` | 响度工具 CLI：`--gain` / `--target-krms` / `--target-lufs` + ceiling/no-clip/analyze，输出同采样率/声道 WAV |
| `src/loudness.c` `.h` | BS.1770-4 K 加权、K 加权门限 RMS、Integrated LUFS 测量内核 |
| `src/wav2bin.c` | 任意格式解码 → 单声道 → 重采样 → 16k/20ms/CBR32k 编码 → `.bin`（AE86 头、`--array` `.h`、递归目录）；**无增益参数** |
| `src/bin2wav.c` | 80 字节帧解码回 16 kHz 单声道 WAV（传输头自动判定 / `--header-bytes` / `--loose`） |
| `src/audio_decode.c` `.h` | miniaudio 解码为 float PCM（`MA_IMPLEMENTATION` 在此），可保留源声道/采样率 |
| `src/cli_common.c` `.h` | `parse_db` / `parse_gain` / `mkdir_p` / `is_audio_ext` / `write_all` |
| `src/pcm_resampler.c` `.h` | 96 抽头 Blackman 窗 sinc 重采样，抗混叠实测约 -78 dB |
| `src/wav_writer.c` `.h` | 最小 PCM16 WAV 写出（`wav_writer_write` 单声道 / `wav_writer_write_ex` N 声道） |
| `third_party/miniaudio.h` | 第三方单头解码库（wav/mp3/flac/ogg/aac…） |
| `third_party/opus-1.6.1/` | vendored libopus 1.6.1 源码（构建产物已 gitignore） |
| `test/` | 回归素材与基线，**不进 git**（本地保留）：`test/bins/` 53 个 `.bin` + `.h`，`test/legacy/` 历史 wav |
| `build/` | 三个静态二进制 `alith_loudness`、`alith_opus_wav2bin`、`alith_opus_bin2wav`（入库） |
| `.agents/` | 项目记忆：`docs/modules/` 模块手册、`plans/` 计划 |

## 3 文档索引

| 需求 | 文档路径 |
|---|---|
| 项目记忆（术语 / 环境构建 / 工具现状） | `.agents/docs/modules/01_glossary.md`、`02_env-build.md`、`03_opus-convert.md` |
| 计划与决策记录 | `.agents/plans/` |
| 客户使用手册（中/英） | 仓库外的客户交付目录（`README_zh.md` / `README_en.md`，不入库） |
| 旧 shell 工作流（已退役，仅查历史） | 仓库外 `opus_convert_scripts/`（不入库） |
| 设备端播放契约来源 | 外部固件仓库 `apps/mcu/audio/prompt_sound/prompt_player_ops.c` |

## 4 硬规则

1. 格式契约冻结，不得擅改：16000 Hz / 单声道 / 20 ms 帧（320 样本）/ CBR 32000 bps / 每帧恰好 80 字节 / `OPUS_APPLICATION_VOIP` / complexity 1 / VBR·FEC·DTX 关 / 尾帧补零。任一项要改必须同时对齐固件 `prompt_player_ops.c` 并更新文档。
2. AR1 传输头规则：**默认不加**；`--header <hex>`（1..4 字节，如 `0xae86`）开启，`--header-threshold N`（默认 1800，严格小于）控阈值；头字节无语义，`--array` 生成的 `.h` 永不带头。小文件未加头会打 WARN。
3. 工具分工：响度只在 `alith_loudness` 里做（`--gain` / `--target-krms` / `--target-lufs` 三选一，`--peak-ceiling` 硬上限默认 -1 对所有模式生效，门限在未加权信号上判 -50 dBFS）；`wav2bin` 不接任何增益参数。测量在原生采样率/声道上做。
4. 定位代码直接读 `src/*.c`（总共 ~1700 行）；本仓库未建 CodeGraph 索引。
5. 不要改 `third_party/miniaudio.h`；不要删除本地 `test/`（回归基线，已 gitignore）。
6. 验证方式：`make check`（自包含 13 项，无 ffmpeg 依赖）；带语料 `make check CORPUS=<语料目录>` 额外比对回归锚点（`wav2bin --header 0xae86 --header-threshold 1800` 输出应与 `test/bins/*.bin` 逐字节一致）。改解码/重采样/量化必跑语料版。
7. 对外只交付 `build/` 三个静态二进制 + 手册；构建说明、验证数据、源码清单不写进客户手册。
8. **本仓库公开**：任何入库文件不得写客户素材、内部固件仓库路径、内部主机绝对路径。
9. 收尾前按 §5 自查一次，只改受影响的条目，不重写全文。

## 5 文档维护

| 变更 | 动作 |
|---|---|
| 新增/删除模块、目录、构建变体 | 更新 §2 + §3 |
| 构建、运行、烧录、调试命令变化 | 更新 §1 |
| 新增外部依赖（工具链、服务、端口、MCP、索引） | 更新 §1 |
| 设计层变化（数据流、接口、分层） | 更新 `.agents/docs/modules/` 对应手册，§3 索引跟随 |
| 发现文档与源码不一致 | 以源码为准，回改文档 |
| 普通 bug 修复、局部重构、文案调整 | 不更新 |

## 项目记忆

- 根：`.agents/`（本项目自带）；模块手册：`docs/modules/01_glossary.md`、`02_env-build.md`、`03_opus-convert.md`
- 只写当前事实到 `docs/modules/`；历史进 `plans/`，问题进 `issues/`，测试进 `docs/cases/`
