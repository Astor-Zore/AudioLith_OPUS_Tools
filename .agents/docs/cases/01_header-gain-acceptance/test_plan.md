---
name: header 默认关 + 幅值控制验收
created: 2026-12-30
updated: 2026-12-30
---

# header 默认关 + 幅值控制验收 — 测试计划

## 目标

验证 plan `01_header-flag-and-gain` 的 9 条验收判据：默认不加头、旧行为可逐字节回归、bin2wav 自动判定、`--target-rms` / `--peak-ceiling` / 削波检测 / `--analyze`。

## 前置条件（固件版本 / 硬件 / 接线）

- 纯本地 CLI 测试，**不需要设备**（实机播放另计，见 issues/待办）
- 素材：`/mnt/d/Documents/02_Development/05_Clover/earcon/prompt_files/sound_files`（53 个文件，44.1k wav + 128k mp3 混合）
- 回归基线：本地 `test/bins/`（53 个 `.bin`，旧版二进制产出，含 2 个带 AE86 头的）
- 构建：`make`（vendored opus 1.6.1）

## 用例步骤

1. **回归锚点**：`alith_opus_wav2bin -i sound_files -o /tmp/regress --header 0xae86 --header-threshold 1800 --gain 1` → 与 `test/bins/*.bin` 逐字节 `diff -rq`
2. **默认不加头**：`-i sound_files -o /tmp/t_def`（无 `--header`）→ 检查全部 `size % 80 == 0`，且 2 个小文件打 WARN
3. **阈值严格小于**：`--header 0xae86 --header-threshold 1440`（raw 恰为 1440）→ 不加头；改成 1441 → 加头
4. **bin2wav 自动判定**：无参数解码 `test/bins` 全部 53 个 bin（含 2 个带头的）；`--header-bytes 0` 对带头文件应报错
5. **1 字节头**：`--header 0xae` → 文件 +1 字节；`bin2wav` 自动剥 1 字节
6. **增益两模式等价**：`--gain 1.5` 与 `--gain +3.5218dB` 输出 bin 应完全一致
7. **`--target-rms` 批量**：`-i sound_files -o /tmp/t_rms --target-rms -20 --peak-ceiling -1` → 看汇总的 rms 极差与 ceiling-limited 数；再解回 WAV 测实际 RMS
8. **`--peak-ceiling` 硬上限（方案 A）**：`--gain +20dB`（默认 ceiling -1）应被截断到 +18.39 dB、`clip 0`；`--peak-ceiling 3` 才真的削波
9. **削波检测 / `--no-clip`**：`--gain +20dB --peak-ceiling 3` → WARN + clip 计数；加 `--no-clip` → ERROR 且不写文件
10. **`--analyze`**：`-i sound_files --analyze --target-rms -20`（不给 `-o`）→ 打印预测 gain，**不产生任何文件**
11. **参数校验**：`--header-threshold` 无 `--header` / `--gain` 与 `--target-rms` 同给 / `--header 0xae8`（奇数位）→ 均应报错退出

## 期望结果

- 1：53/53 逐字节一致
- 2：全部 80 对齐；2 条 WARN
- 3：1440 不加头（1440 B），1441 加头（1442 B）
- 4：53/53 解码成功；`--header-bytes 0` 报 size not multiple of 80
- 5：1441 B；解码打印 `stripped 1-byte transport header: ae`
- 6：`cmp` 无差异
- 7：输出 rms 落在 -20 附近，极差 < 1 dB，少数 `(lim)`
- 8：被 ceiling 截断且 clip 0
- 9：WARN/ERROR 行为符合；`--no-clip` 时无输出文件
- 10：无任何文件写出
- 11：三条都非零退出并打印 ERROR

## 功能覆盖点
- [ ] 默认不加头（80 对齐）
- [ ] 显式 `--header` + 阈值（严格小于）
- [ ] 回归锚点逐字节一致
- [ ] bin2wav 自动判定 / `--header-bytes` / 1 字节头
- [ ] `--gain` 倍率与 dB 等价
- [ ] `--target-rms` 批量统一
- [ ] `--peak-ceiling` 硬上限（方案 A）
- [ ] 削波检测 + `--no-clip`
- [ ] `--analyze` 只测不写
- [ ] 参数互斥 / 孤立参数校验
