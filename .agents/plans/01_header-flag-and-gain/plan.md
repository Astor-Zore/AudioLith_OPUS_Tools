---
name: 提示音工具：header 改默认关 + 幅值控制与批量音量统一
status: shipped
stage: finalized
created: 2026-12-30
updated: 2026-12-30
summary: wav2bin 传输头改为默认不加、显式 --header 才加；bin2wav 自动判定头长度；新增 --gain/--target-rms/--peak-ceiling 与削波检测、每文件 peak/rms/crest 报表
---

# 提示音工具：header 改默认关 + 幅值控制与批量音量统一

> 讲解 + 实验台：[plan.html](./plan.html)

> 本计划的产出物（html 原型 / 图 / 脚本 / 数据）一律放本目录或 `artifacts/`，正文用相对链接引用。

## 目标

1. `alith_opus_wav2bin` 的 AR1 传输头改为**默认不加**，显式传 `--header` 才加；`--header-threshold` 控制加头阈值（默认 1800）。
2. `alith_opus_bin2wav` 去掉 `--strip-2`，改为**自动判定**头长度 + `--header-bytes N` 显式覆盖。
3. 新增幅值控制：`--gain`（倍率或 dB）、`--target-rms`（批量音量统一目标）、`--peak-ceiling`（峰值上限）。
4. 削波检测：默认告警并继续，`--no-clip` 直接判失败。
5. 每文件报表输出 peak / rms / crest（dBFS）+ 实际增益 + 削波数，便于批量快速比对。

## 实施步骤

- [x] `src/wav2bin.c`：`hdr_opts_t` 改语义 —— `do_header` 默认 0；新增 `header_len`（由 `--header 0xae86` 解析出，允许 1..4 字节）；`--header-threshold` 缺省 1800；给 `--header-threshold` 但无 `--header` → 报错退出
- [x] `src/wav2bin.c`：幅值参数解析 —— `--gain <倍率|dB>`（无后缀=倍率，带 `dB`=分贝）、`--target-rms <dBFS>`、`--peak-ceiling <dBFS>`（三者均接受可选 `dB`/`dBFS` 后缀）；`--gain` 与 `--target-rms` 互斥，同时给报错
- [x] `src/wav2bin.c`：增益应用点 —— 重采样后、量化前（现 `encode_bin` 的 `src[0..src_n)` 处），float 域乘增益；先测 peak（全段）、rms（去静音：|x| < -50 dBFS 的样本排除）
- [x] `src/wav2bin.c`：`--target-rms` 增益公式 `gain = min(target_rms - rms, ceiling - peak)`，被 ceiling 卡住时报表标注
- [x] `src/wav2bin.c`：削波统计（钳位处计数），`>0` 打 WARN；`--no-clip` 时不写该文件、计入 failed、批处理继续
- [x] `src/wav2bin.c`：报表行加 peak / rms / crest / gain / clip 列；新增 `--analyze`（只测量打印，不编码不写盘，`-o` 可省；若同时给了增益参数则打印**将要**施加的 gain 与 ceiling-limited 标记，批处理末尾给汇总：文件数 / rms 极差 / ceiling-limited 计数）
- [x] `src/bin2wav.c`：删 `--strip-2`；默认自动判定（`size%80==0` → 无头；否则找 N∈1..4 使 `(size-N)%80==0` → 剥 N 字节并打印）；`--header-bytes N` 显式覆盖（`0` 关自动判定）
- [x] 回归锚点：新二进制用 `--header 0xae86 --header-threshold 1800 --gain 1` 跑 `test/bins` 同源素材，输出应与现有 `test/bins/*.bin` **逐字节一致**
- [x] 交叉验证：新 `bin2wav` 自动判定解 `test/bins` 全部 53 个 bin（含带头 2 个）+ 旧 `opus_bin_cvt` 产物，全部成功
- [x] 文档回写：`README_zh.md` / `README_en.md`（参数表 + AR1 章节 + 新增幅值章节）、`.agents/docs/modules/03_opus-convert.md`、`02_env-build.md`（运行参数）、`AGENTS.md` §4 硬规则 2

## 决策与权衡

**为什么默认不加头**：默认产出必须是契约文件（`size % 80 == 0`）。带头是 AR1 传输的 quirk，且让文件不再合规（`bin2wav` 得先剥头才能解）。代价是"忘了加头 → 设备静默不播"，用告警兜：raw < 1800 且未加头时打一行 WARN 提示用 `--header`。

**为什么解码端自动判定**：裸帧文件必为 80 整数倍，`size % 80 == N`（N∈1..4）只可能是 N 字节头造成，判据唯一不会误判。好处是旧产物（`test/bins` 里带头的、旧 `opus_bin_cvt` 的）零参数就能解。

**为什么增益只能在编码前、且在 float 域**：Opus 码流没有可调幅值字段，编码后调 = 解回来重编（多一次有损）。对 int16 乘会多一次舍入，白送量化噪声。在 float 域且共用现有那一次量化 → 增益本身零误差。

**为什么峰值要在重采样之后测**：96 抽头 sinc 有 Gibbs 过冲，重采样后峰值可能高于输入；立体声混单声道也会抬电平。按输入峰值算增益会在重采样后溢出。

**为什么用 RMS 不用 LUFS**：LUFS（BS.1770）门限块 400 ms，而提示音常见 100–400 ms，测出来没有意义。峰值归一化只对齐峰，click 与 chime 同峰值听感能差 10 dB 以上。RMS dBFS（去静音）是短音频唯一稳定可靠的量。

**为什么用 ceiling 卡住**：动态度大的文件（短 click）为了凑 RMS 会被迫放大到削波。`min(target - rms, ceiling - peak)` 保证永不削波；这类文件就让它 RMS 低一点，是物理限制，硬凑只会失真。ceiling 默认 -1 dBFS（不留 0：Opus 解码后瞬态峰值可能高于编码前）。

**为什么报表加 crest**：`crest = peak - rms` 最能暴露"音量不统一"；批量比对只看 peak 会误判。

**crest 与 ceiling 的关系（用的时候必记）**：`输出 rms = ceiling − crest`。所以 `--target-rms T` 能被满足的前提是 `ceiling ≥ T + crest`；否则 gain 被 ceiling 支配、标 `(ceiling-limited)`，输出 rms 就停在 `ceiling − crest`。例：peak -1.20、rms -21.01（crest 19.81）、target -20、ceiling -1 → 需要 +1.01 dB，但上限只允许 +0.20 dB（-1 − (-1.20)）→ gain = +0.20 dB，输出 rms = -20.81（= -1 − 19.81）。

## 决策记录

- 传输头默认策略 → 默认**不加**；`--header 0xae86` 显式开启，`--header-threshold N` 控制阈值（默认 1800），判定用严格小于、比较对象是裸帧长度
- `--header` 长度 → **允许 1..4 字节**（`0xae86` = 2 字节）；解码自动判定在 N∈1..4 中找 `(size−N)%80==0`
- `--header-threshold` 单独出现 → 报错退出，不静默忽略
- 解码端去头 → 自动判定 + `--header-bytes N` 覆盖，**删除** `--strip-2`
- 旧参数名 → 删除 `--no-header` / `--threshold` / `--header-hex`（不留别名，旧 shell 工作流已退役，无外部依赖）
- 削波 → 默认 WARN 并继续；`--no-clip` 直接判失败（不写该文件，批处理继续）
- 增益两种输入 → `--gain` 支持倍率与 dB（带 `dB` 后缀按分贝解析）
- 单位一致性 → `--gain` / `--target-rms` / `--peak-ceiling` 均接受可选 `dB` / `dBFS` 后缀
- 批量统一 → `--target-rms <dBFS>` 逐文件独立算增益，配合 `--peak-ceiling` 上限；`--gain` 与 `--target-rms` 互斥
- `--peak-ceiling` 语义 → **硬上限，对所有增益模式生效**（`--gain` / `--target-rms` 都受限；显式 `--gain` 被截断时打 WARN 说明请求值 vs 实际值）。未传任何增益参数时不施加（默认行为不变，回归锚点安全）
- 报表 → 每文件打 peak / rms / crest（dBFS）+ 实际 gain + clip 数；新增 `--analyze` 只测不写（可省 `-o`）
- RMS 测量区域 → 去静音（|x| < -50 dBFS 的样本排除），峰值按全段

## Review 记录

第 1 轮（自查，2026-12-30）—— 发现与处置：

| # | 发现 | 处置 |
|---|---|---|
| 1 | `--header` 支持多少字节？若只允许 2 字节，自动判定的 N 集合也只需 {2}；若允许多字节需限定范围 | 用户定：**1..4 字节**，自动判定 N∈1..4 ✅ |
| 2 | `--target-rms` 时被 ceiling 卡住的文件，用户如何知道没对齐 | 报表标 `(ceiling-limited)`；采纳 ✅ |
| 3 | `--no-clip` 触发时该文件是否还写盘 | 不写，计入 failed，批处理继续；采纳 ✅ |
| 4 | `--array` 生成的 `.h` 是否受增益影响 | 受影响（增益在 PCM 域，与输出形式无关）；`.h` 仍永不带头；采纳 ✅ |
| 5 | 旧脚本/文档里 `--no-header` 是否要保留别名 | 用户定：**直接删** ✅ |
| 6 | `--analyze` 与 `-o` 的关系 | `--analyze` 时 `-o` 可省略；采纳 ✅ |
| 7 | 报表格式变更会不会被脚本解析 | 无外部解析方；采纳 ✅ |
| 8 | `--header 0xae86` 而 `--header-threshold` 未给时的默认阈值 | 默认 1800（与旧行为一致）；采纳 ✅ |
| 9 | 增益公式必须用 min 保证不削波，但被卡住要显式标注 | 见决策记录与验收 #4/#5；采纳 ✅ |
| 10 | `--peak-ceiling` 在 `--gain` 模式下管不管？ | 用户定：**方案 A** —— 硬上限对所有增益模式生效，被截断打 WARN ✅ |

结论：全部 9 条已有结论，`stage` 推到 `finalized`，本目录已生成 `plan.html`。

## 验收

- [x] `--gain 1 --header 0xae86 --header-threshold 1800` 对同源素材输出与现有 `test/bins` 逐字节一致
- [x] 默认（无 `--header`）产出全部 `size % 80 == 0`，且 raw < 1800 时有 WARN
- [x] `bin2wav` 无参数解 `test/bins` 全部 53 个 bin 成功（含 2 个带头的）
- [x] `--header-bytes 0` 对带头文件按无头处理并报错（可预期）
- [x] `--gain +6dB` / `--gain 1.5` 等价（误差 < 0.01 dB）
- [x] `--target-rms -20` 批量后各文件 RMS 落在 -20 ± 0.3 dB（除 ceiling-limited）
- [x] 削波：构造过载素材 → 默认 WARN + clip 计数正确；`--no-clip` 返回非零且不写文件
- [x] `--analyze` 不产生任何输出文件，且与正式跑时的 gain 预测值一致（同参数下）
- [x] 文档三处（README 双语 + 模块手册 + AGENTS.md 硬规则）同步

## 结果（完成后回写 docs 模块手册）

- 实施：`src/wav2bin.c`（798 行）、`src/bin2wav.c`（182 行）改完，`make` 零警告通过
- 验收：见 `docs/cases/01_header-gain-acceptance/test_result.md`（coverage 10/10，全部通过）
- 回归锚点：`--header 0xae86 --header-threshold 1800 --gain 1` 对 53 个素材产出与 `test/bins/*.bin` 逐字节一致
- 默认不加头：53/53 满足 `size % 80 == 0`，2 个小文件打 WARN
- `--target-rms -20 --peak-ceiling -1`：编码前 rms 极差 0.35 dB，2 个 ceiling-limited；解码回 WAV 后 -21.15..-19.07（有损编码 ±1 dB，已写进 README FAQ）
- 文档回写：README_zh/en、`.agents/docs/modules/` 三份、`AGENTS.md` §2/§4、`docs/cases/01_*`
- 遗留：AR1 实机播放验证仍未做（4 个 bin 已推过，结果未记录）
