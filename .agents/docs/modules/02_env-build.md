---
name: 环境与构建事实
summary: opus_convert 的编译、运行、烧录、调试命令与外部依赖路径
updated: 2026-12-30
---

# 环境与构建事实

## 构建（opus_convert）

- 目录：仓库根（`make` 在仓库根执行）
- 命令：`make` → 产物 `build/alith_opus_wav2bin`、`build/alith_opus_bin2wav`、`build/alith_loudness`
- 编译器：gcc（Ubuntu 15.2.0）
- 编译参数：`-O2 -Wall -Wextra -std=c11 -D_DEFAULT_SOURCE`，链接 `-static -lm`
- 依赖（都已 vendored 进仓库，无外部下载）：
  - libopus 1.6.1 源码：`third_party/opus-1.6.1`（Makefile 变量 `OPUS_SRC`）；缺 `.libs/libopus.a` 时 Makefile 自动 `./configure --disable-shared --enable-static` 后 make
  - miniaudio 单头文件：`third_party/miniaudio.h`（解码 wav/mp3/flac/ogg/aac/m4a/mp4/wv/aiff/aif）
- 产物是静态 ELF x86_64（`file` 显示 statically linked），无运行时依赖
- 其他 target：`clean`（删 `build/`）、`check`（跑 `scripts/check.sh`，自包含验收；`make check CORPUS=<语料目录>` 额外比对 53 个 golden bin）

## 运行

```
# 1) 调响度（不转格式，输出同采样率/声道的 PCM16 WAV）
./build/alith_loudness -i <文件|目录> -o <输出目录>
        (--gain <x|NdB> | --target-krms <dBFS> | --target-lufs <LUFS>)
        [--peak-ceiling <dBFS>] [--no-clip] [--analyze] [-h]
./build/alith_loudness -i <文件|目录> --analyze [mode] [options]  # 只测不写，-o 可省

# 2) 转 bin（纯转换，无增益）
./build/alith_opus_wav2bin -i <文件|目录> -o <输出目录>
        [--header <hex>] [--header-threshold N] [--array] [--analyze] [-h]
./build/alith_opus_wav2bin -i <文件|目录> --analyze [options]

# 3) 回解验证
./build/alith_opus_bin2wav -i <prompt.bin> -o <out.wav> [--header-bytes N] [--loose]
```

传输头默认关，`--header 0xae86` 显式开；`bin2wav` 自动判定头长度。
典型链路：`loudness --target-lufs -20`（tts）/ `--target-krms -20.5`（pmt）→ `wav2bin --header 0xae86 --header-threshold 1800`。
`wav2bin` 不接受任何增益参数（`--gain` 会打印 usage 退出 1）。

## 烧录 / 上机

- 推送到 persist：`adb push <out>.bin /mnt/vendor/persist/mcu/audio/<资源表内文件名>.bin`
- 推送后需重启或触发文件同步，AR1 才会把文件 SPI 同步到 MCU `/tmp`
- 串口 shell 播放：`prompt play <id> <mode> <scene_id>`；查看：`prompt status`
- 同步时留意 MCU 串口 log 里 file sync 的 CRC 校验

## 调试 / 验证

- 往返验证：`alith_opus_wav2bin -i x.wav -o out/` → `alith_opus_bin2wav -i out/x.bin -o check.wav`（听感对比；opus 有损 + 固定 6.5 ms 延迟，不逐样本比）
- 帧对齐检查：`stat -c%s x.bin` 必须 `% 80 == 0`（默认不加头，必为 80 整数倍）
- 传输头判定：只有 `--header` 给了且裸帧 `< 1800` 字节才加（`--header-threshold` 可改）
- 幅值对比：`alith_loudness --analyze` 打 peak/krms/lufs/crest 报表，不写文件；批量汇总含 landed 极差、ceiling-limited 数
- 只调响度：`alith_loudness --gain 1` 对 wav 源应逐字节还原（PCM 完全一致）；`ffprobe` 确认采样率/声道/位深**和时长**与源一致（漏查时长曾放过立体声截断 bug）
- 一键验收：`make check`（无 ffmpeg 依赖，python3 造夹具）；改动解码/重采样/量化后必跑 `make check CORPUS=<语料目录>`

## 仓库外路径（不入库）

| 用途 | 位置 |
|---|---|
| 客户交付物（两静态二进制 + 双语手册 + pdf） | 仓库外同级目录 `alith_opus_converter/` |
| 旧 shell 工作流（退役，查历史用） | 仓库外同级目录 `opus_convert_scripts/` |
| 固件播放契约来源 | 外部固件仓库 `apps/mcu/audio/prompt_sound/prompt_player_ops.c` |
| 固件内置提示音资源 | 外部固件仓库 `apps/mcu/audio/prompt_sound/resource/opus_default_prompt.h` |
| 回归素材与基线 | 本地 `test/`（已 gitignore，不进仓库） |

## 上下文文件与记忆

- 项目导航：`AGENTS.md`（仓库根）
- 项目记忆根：`.agents/`（本库）
- git 仓库，分支 `main`
