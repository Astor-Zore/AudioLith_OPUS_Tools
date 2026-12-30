---
name: 05_fix-review-findings
status: shipped
stage: done
created: 2026-12-30
updated: 2026-12-30
---

# 05_fix-review-findings

修掉 2026-12-30 代码审查（含“评审的评审”）确认的问题。

## 目标

1. 立体声解码截断/崩溃（P0，`--wav` 那次引入）
2. `wav2bin` 静默削波（重构回退）
3. 重复重采样 + 重采样 sin/cos 逐拍重算
4. loudness 内存 ~4× 输入
5. 死代码、重复 walk_dir、小隐患
6. 补自动化验收脚本 + 回改夸大的用例记录

## 实施步骤
- [x] `audio_decode.c`：`len/cap` 以 float 计，读帧用 `(cap - len)/chans`，`len += got*chans`；realloc 失败报错而非静默截断
- [x] `wav2bin.c`：重采样只做一次（报表与编码共用缓冲区）；统计钳位样本并打 WARN；删死 `stats_t`；检查 `pcm_resampler_run` 返回值
- [x] `loudness.c`：单遍，去掉 `w` 与 `pfx`，只留每帧功率 float 数组 + 滑动块和
- [x] `loudness_main.c`：`audio_decode_free` 前存下 rate/channels；全静音不套增益（`+0.00` + WARN）
- [x] `cli_common.c`：抽出 `walk_audio_dir()` 供两工具共用；`mkdir_p` 缓冲 1024 → 4096 并查截断
- [x] `pcm_resampler.c`：按 `period = out/gcd(in,out)` 预计算相位表（≤2048 相位）
- [x] `scripts/check.sh` + `make check`
- [x] 文档：模块手册 02/03、README 双语、case 02 勘误、case 04

## 决策与权衡

- 相位表理论上与逐拍求值差 1e-16 量级，**必须**用 53 锚点验证；结果逐字节一致才保留。
- 内存只降不重构算法：`w`（230 MB）不要，换成每帧功率 float（58 MB），5 min 48k 立体声 460 MB → 173 MB。加权结果与改前逐位一致（LUFS 三个抽检值未变）。

## 决策记录
- 静默削波要不要加 `--no-clip`？→ 不加，`wav2bin` 已无任何增益参数，只保留计数 + WARN。
- 多声道 LUFS 权重？→ 不改算法（等权），在文档里写明未做 5.1 1.41 环绕加权。

## Review 记录

第一轮（初始审查，10 条）→ 第二轮（评审的评审）：2 条改判（根因归属、`walk_dir` 降级为口味），新增 4 条（静默削波、相位表、多声道 LUFS 权重说明、用例记录夸大），全部采纳。

## 验收
- [x] 回归锚点 53/53 逐字节一致（`make check <语料>`）
- [x] `--gain 1` 41/41 逐字节还原
- [x] 2 s 立体声出 2 s；25 s 立体声不再崩（exit 0）
- [x] LUFS 抽检三点不改：-19.45 / -25.91 / -22.61
- [x] 落点：TTS `--target-lufs -20` spread 0.28；PMT `--target-krms -20.5` spread 0.00
- [x] 30 s 44.1k 单声道：1.71 s → 0.12 s
- [x] 热 float 输入打削波 WARN；全静音 `gain +0.00`
- [x] `make check` 13/13

## 结果（完成后回写 docs 模块手册）

已回写 `docs/modules/03_opus-convert.md`（关键文件表、测量/编码流程、坑）与 `02_env-build.md`（`make check`）。
