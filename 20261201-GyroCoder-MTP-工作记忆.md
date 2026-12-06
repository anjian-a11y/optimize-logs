# 2026-12-01 夜班（GyroCoder MTP 投机加速）

## 一、索引空间 bug（整条线的方法论错误，已修）
- 草稿头 logits 在**子集行空间**（106299 行）；引擎落盘前 `map_ids(out_ids_, dvocab_)`，所以 dump 的 `dtok`/`label` 都是**真实 token id**。
- `dvocab.bin` 只有 **30.8%** 是固定点。`argmax行号 == label` 只有 56.6%，之前所有 top1 都算错了。
- 正确关系：`dtok == dvocab[argmax]` = **99.33~99.72%**，`label == dvocab[argmax]` = 60.70%（与引擎一致）。
- 已在 `mtpdump.py` 加 `dsub()` / `dinv()`。**任何脚本拿 argmax 比 label 前必须先过 dvocab。**
- 标签对齐已独立验证：`dtok==label(c)` 63.5%，错位版本仅 7% / 0.06% → 标签本身没错，是索引空间错。

## 二、修正后的头训练：离线 +5pp，引擎不认
- 固定切分（每个数据集 block%10∈{0,1,2} 作验证，与训练内容无关）+ 主指标 `good = P(发出)×P(猜对|发出)`。
- 基线 top1 62.85% / 门控后 80.26%；r256 lr1e-4 wd1e-5 最佳 68.74%（+5.16pp）。
- 秩/学习率全部落在 **66.6% 平台**：r16 65.53、r64 65.97~66.03、r128 66.51、r256 66.60 → 瓶颈是数据不是容量。
- **引擎 A/B（80 条 prompt 配对）**：β=1 **−2.83pp ± 1.27（t=−2.2，34/80 更好）**；β=0.5 +0.6pp；β=0.25 +0.1pp。修正确实在伤害，收缩到 0 就回基线。

## 三、为什么离线增益传不过去（根因）
- `dump_head0()` **只记录每步第 0 位的 x**；引擎 `draft_accepted/draft_offered` 统计整条链（位置 1..W−1）。
- 位置 1 之后的输入是**草稿层自己生成的 token**，分布完全不同 —— 我们的低秩修正在那上面从没拟合过，把 logits 推坏。
- 彻底修法：给引擎 dump 打补丁，记录链上每个位置（需重编译引擎，风险高，未做）。

## 四、DFlash2：今晚唯一的明确正收益
- `--drafting dflash2` 有效（日志有 `DFlash2: a parked conversation came back ... rebuilt from the drafter's log`），**无需下载**。
- 80 条 prompt / 200 token：接受 69.14%、**102.0 tok/s**；MTP 对照组 67.7~68.7%、89~94 tok/s → **+9~14%**。

## 五、工程坑（今晚新增）
- **运行间抖动很大**：同一批 prompt 的基线接受率在 67.7~68.7%、tok/s 89~94 之间浮（跨会话）。任何 A/B 必须**同会话配对**且 ≥80 条 prompt。
- `mkdir` 出来的 dump 目录属主可能是 nobody/755 → 引擎（anjian）写不进去，dump 静默为空。脚本里一律 `chmod 777`。
- `--spec` / `--spec-min-p` **不是** `strata launch` 的选项（只有引擎二进制认），1-2 月睡眠期想调就得改 CLI 源码或直接起引擎。
- `strata launch` 不提供引擎参数透传。
- 在 `nsenter` 里跑脚本会让 `$HOME=/root`，路径全错 → 这类脚本要在沙箱里跑，只把 `docker exec` 留给引擎。
- 引擎跑久了会被驱动暂停（`paused the GPU for 376404 ms`），之后吞吐崩到 6 行/分钟；`drop_caches` 无效，只能重启引擎。

## 六、新增工具
`chain_eval.py`（链级模拟）、`ab_report.py`（逐请求配对报告）、`run_pipeline.sh`（任意启动参数测速）、
`collect.sh`（分段采集 + 停滞保护）、`tok_sweep.sh`、`bake_npz.py`（含 --beta 收缩）、
`head_train2.py`（固定切分训练器）、`gpu_agree.py`、`gpu_ab_partial.py`、`gpu_overlap_check.py`

## 七、最终交错配对（3 组，同会话，80 prompt × 200 token）
| 组 | mtp | dflash2 |
|---|---|---|
| 1 | 93.3 | 93.1 |
| 2 | 93.0 | 101.9 |
| 3 | 90.6 | 96.8 |
→ mtp 均值 92.3(sd 1.4)，dflash2 均值 97.3(sd 4.4)，配对差 **+5.0% ± 2.8（t=1.8，n=3）**。方向为正、未达显著。
之前单次测得的 +8.6% 是高估；min-p=0.6 那次 106 tok/s 也不可复现（重跑 85）。

## 八、其它旋钮全部无余量
- spec 4/8：97.4 / 95.2（默认 6 最好）
- min-p 0.4/0.6/0.65/0.7：101.5 / 106.2(复现85.1) / 101.4 / 96.0 → 全在噪声内
- expert-cache 8192/6144：84.0 / 73.9（默认 11264 最好）
- 注意：请求数不足时接受率会被抬高（慢请求被丢弃），e8/e6 出现 80% 是假象。

## 九、收尾状态
- 引擎已停，显存 0.3GB。
- `gyro-coder.json` 里的 `drafting` 被我的测试持久化成了 dflash2，已改回 mtp（备份 gyro-coder.json.bak-0411）。
- 报告：`~/lrn/ai/mtp_tune/NIGHT_REPORT.md`
- 未做的事（判断风险过高，留白天）：给引擎 dump 打补丁记录全链位置 + 重编译。这是头校准唯一能生效的前提。

## 十、白天：词表缩表失败 + 链长才是瓶颈（重要）

### 缩表（否定）
- 词表 106299 行里 **95.1% 从未被命中**，标定集只用到 4874 行，8192 行即覆盖 100%。
- 但缩表让 top1 **下降**（106299→64.54%，65536→64.54%，32768→62.70%，8192→61.05%）：覆盖率的损失超过竞争稀释的收益。
- 65536 与全表 top1 完全相同 → 后 4 万行零贡献，可无损裁剪省显存，但无性能收益。
- 脚本 `gpu_vocab_eval.py`；验证集用独立 prompt 集 ab-t2/base，避免自证。

### 链长：真正被浪费的地方
从全部引擎日志重算（`token 1629259 | 草稿 1443592 | 接受 1025506`）：
- 接受率 **71.0%**，但 **草稿/轮 2.39、推进 2.70 token/轮**，而 `--spec 6` 允许多推一倍。
- 原因：`min_p=0.5` 逐位门控，第 0 位 prob<0.5 就停。d3 的 prob 分布：中位 0.638，**37.5% 的位置被截断**，
  而 `prob>=0.5` 子集真实命中 **78%** —— 门控明显偏保守（prob 被低估）。
- 验证是批量前向，多验几个草稿边际成本极低，所以这里很可能是唯一还有大空间的地方。
- 下一步用 `STRATA_DRAFT_TIMING=1`（现成开关，每 300 轮打印 steps/round、每步 GPU ms、host gap）拿真实成本模型，再定 min_p。

### 引擎补丁：dump 链上全位置（mtp4）
- 原 `dump_head0()` 只在每轮第 0 位调一次；`sample_` 被后续 step 图覆盖。
- 改法：在默认路径 step 循环的 `wait_step(j)` 之后补一次 `mtp_dump::head_row(..., cell = p+a+j, ...)`，
  外面套 `if (mtp_dump_head_on())`，不开 dump 时零开销。
- 备份 `~/bigdata3/backup_mtp4/`（mtp.cpp / build strata / 已装 strata / engine-component.json 各一份）。
- **增量编译只要 6.9 秒**（`make strata -j8`），`install_engine.sh` 同步 sha 后生效。
- 实测：40 prompt×200 token → **7485 行**，cell 覆盖 93%，而旧数据同规模约 40 行/prompt。链内位置确实补上了。

### 坑
- 配置里的字段是 `--draft`（不是 `drafting`）；`--drafting mtp` 才是 launcher 参数。用 dflash2 时 MTP 的 dump 钩子完全不触发（dump 目录为空）。
- `head_train2.py` 的 `--train` **不做路径前缀拼接**，必须传绝对路径，否则报「没有 mtp_head_*.bin」。
- chain1 只有 7485 行，rank64/8轮直接把验证 top1 从 55.35% 训到 49.59%（loss 一直降）—— 数据量不够别上大 rank。

### 结论：头校准彻底关闭（原理性，不是调参问题）
三组独立实验，全部同型：
| 数据 | 规模 | rank | 基线 top1 | 训练后 | 结果 |
|---|---|---|---|---|---|
| chain1（链上全位置） | 7.5k | 64 | 55.35% | 49.59% | −5.8pp，loss 4.97→1.54 |
| chain2（链上全位置） | 32.8k | 64 | 45.62% | 42.48% | −3.1pp，loss 4.97→2.37 |
| d2+d3+d4（旧口径修正后） | 61k | 16–256 | 62.41% | 66.6% 平台 | 引擎侧仍 −2.83pp |

**判别特征：loss 单调降、验证 top1 单调降 = 纯过拟合**，不是欠拟合、不是数据噪声、不是切分问题。
**原因**：草稿头就是主模型 `output.weight` 的行子集，它已经是「x → 下一 token」这个线性映射的最优解
（主模型自己训出来的）。再叠一层线性修正，只会在训练分布上拟合噪声，换分布就掉。
→ 这条线（含 soft target、per-token bias）不要再试。
**真正瓶颈**：链长。接受率 71% 但草稿/轮仅 2.39（上限 6），门控 min_p=0.5 偏保守（该子集实际命中 78%）。

### 卡死根因修正：是 VRAM，不是系统内存
dmesg（今天 5 次）：`amdgpu 0000:03:00.0: [drm] *ERROR* Not enough memory for command submission!`
落在 workbuddy / Xwayland / trae-cn / **gnome-shell**（21:14 那次 = 桌面卡死）。
显卡 23.98 GB，引擎吃满，`--vram-reserve-mib` 默认 **700 MB** 要供 GNOME+Xwayland+2 个 Electron。
另有 `amdgpu: VM memory stats for proc X is non-zero when fini`（GPU VM 泄漏）。
→ 把 reserve 提到 **900**（+200，保专家全驻留）后，扫描全程计数停在 5 无新增，桌面未复发。
**别再把它当内存问题排查；看 `dmesg | grep "command submission"`。**

### min_p / 链长：理论很香，实测无收益
- `STRATA_DRAFT_TIMING=1` 实测：**草稿 2.7 ms/轮（0.774 ms/步），整轮 27.6 ms** → 草稿只占 10%，90% 在等主模型验证。
- 现状 草稿/轮 2.39、推进 2.70 token/轮（spec 上限 6），`min_p=0.5` 砍掉了 37.5% 的位置，而该子集命中 78%。
- 用 **per-request `spec_min_p`**（generate.cpp:18934 支持）一次启动扫完四档，避免反复启停：
  0.7→83.8 / 0.5→83.0 / 0.3→85.2（批1）；0.5→88.8 / 0.2→88.0 / 0.1→83.2（批2）。
- **同配置两批差 7.0%**（83.0 vs 88.8）→ <10% 的差异全是噪声，0.3 的 +2.7% 不成立。
- 放宽门控接受率不降（66.27 vs 66.38，说明多发草稿真被吃下），但 tok/s 不变 → **验证成本随 T 增长**，
  "多一步只花 0.77ms" 的 1:32 划算假设不成立。此路关闭。

### 今天的工程增量
- `feed_minp.py` / `run_minp.sh`：一次启动完成 min_p 扫描（**per-request spec_min_p**，省 7 次启停）。
- 报告：`~/lrn/ai/mtp_tune/DAY_REPORT.md`
- 坑：`feed_minp.py` 的 parse 正则分组索引写错两次（group(2) 单组 → IndexError），已修并单测。
