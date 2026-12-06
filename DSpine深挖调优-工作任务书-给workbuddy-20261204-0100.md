# 工作任务书：DSpine（Qwen3.8-27B 特化 MTP）调优深挖——到底为止

**交 workbuddy 执行 | 2026-12-04 01:00 拟 | 不限时长**

## 0. 任务来源与硬要求

用户 1204 凌晨原话要点："dspine 是针对 27b 的特化 mtp，我们之前测试出现些许问题，写份任务书交给 workbuddy，让他负责调优，深挖一系列任务，要详细，且不限制时间，还有必须深，要求无油水或到底，不留挂账，不询问用户"。

五条硬要求（违反任何一条 = 任务失败）：

1. **深**：挖到结构性根因或物理上限。不许停在"调参试了没效果"的表面结论。
2. **无油水**：每项产出要么是数字结论，要么是"结构性封死"的证据链。禁止"建议后续观察""初步看还行"式收尾。
3. **不留挂账**：第 4 节七项挂账全部闭环。发现新问题即时入挂账清单并同样闭环。
4. **不询问用户**：全程自闭环。遇歧义按证据链自行裁定，把裁定理由落记录。
5. **不限时长**：夜班长任务可跨多晚。非阻塞发车 + 周期查进度（≤90s 单次 sleep）；发车终端禁跑新命令；值守低频放宽。

### 授权范围（1204 用户明示：允许深挖 DSpine 代码和数据）

以下全部无需请示，直接动手：

- 引擎源码仓 `~/lrn/llama-dspine/llama.cpp-dspine`：读 / 改 / 重编译 / 二进制备份
- GGUF 逆向：draft 与主模型文件解析、元数据 dump、权重结构对读
- 史册全量：`~/Desktop/logs/` 全部日志、扫参数据、engine 手册
- web 检索：DSPine / DFlash 上游论文与官方仓（走 0dcloud 代理 `http://127.0.0.1:17891`，GitHub token `~/.config/gh_pull_token`）
- GPU 独占：27b 档启停自由（注意与 strata-GyroM 互斥）；bge/qemb 联动坑见第 7 节
- 修改 `llmasrv_27b.sh`、重写 `llm_27b.spec`、同步 rule

唯一禁区 = 第 8 节。

## 1. DSpine 是什么（动手前先读明白）

- 定义：Qwen3.8-27B 的**特化 MTP 草稿**（非通用 draft），配合引擎里的 dflash 投机实现跑。
- GGUF 元数据（史册 20.6.1 已逆向过一轮）：arch `dflash`、2.0B 总参、5 层从主模型抽取（target_layers=[2,17,32,47,62]）、hidden 5120、FFN 17408、GQA 32/8、SWA 8192、block_size 16、selector_top_k 16、n_rs_seq 16。**b16 即 block 16**。
- 标准 MTP 对照草稿（从未 A/B 过，见挂账②）：`mtp-Qwen3.8-27B-Q4_0.gguf`，1 层 full MTP 头。

**深挖作业①**：通读 fork 里 dflash 草稿实现（`common/speculative.cpp` 及相关），搞清 DFlash 采样逻辑 / 训练目标 / selector_top_k 语义 / 双草稿（draft-dflash + ngram-simple）的优先级仲裁；web 检索 DSPine 官方仓与论文对齐术语。产出 ≤300 字机制小结入战报。这是后面所有挂账的理论底座。

## 2. 精确坐标表

| 物件 | 路径 | 备注 |
|---|---|---|
| 主模型 | `~/bigdata2/dl/qwen38-27b/Qwen3.8-27B-UD-Q4_K_M.gguf` | 16.5G，qwen38 主档 |
| DSpine draft | `~/bigdata3/dl/dspine-b16/Qwen3.8-27B-DSpine-b16-Q4_K_M.gguf` | 1.26G |
| 标准 MTP draft | `~/bigdata2/dl/qwen38-27b/mtp-Qwen3.8-27B-Q4_0.gguf` | 1.37G，A/B 对照用 |
| 引擎源码 | `~/lrn/llama-dspine/llama.cpp-dspine` | **非 git 仓**（1204 确认），本地补丁零版本控制 |
| 引擎二进制 | 同仓 `build/bin/llama-server` | 改前必备份（cp 加日期后缀） |
| 启动档 | `~/lrn/ai/llmasrv_27b.sh` | LLM27_* 旋钮族全在此，不在战场锁内 |
| llm 包装 | `~/bin/llm` | `llm start/stop/status`，host 档名 27b |
| 复位工具 | `~/Desktop/exp/restart27.sh` | A/B 每轮复位用 |
| bench 工具 | `~/Desktop/exp/bench1.py` | 五场景：code / copy / 33k / 104k / tools |
| HumanEval 薄壳 | `/tmp/coder_vs_bonsai/humaneval_run.py` | think/no-think 双口径判分+测速 |
| 史册总日志 | `~/Desktop/logs/20261126-2030-Strata提速-总日志.md` | 17-3/20.x/21/22/23/24.x/25/26/27/28 节 = DSpine 全史 |
| 扫参数据 | `~/Desktop/logs/20261127-gate-*.log` `20261127-sq*.log` `nat33*.log` | gate 扫参七场景原始数 |
| 当前档 | `~/llm_27b.spec` | drafts=dflash+ngram-simple、NG_N=8/NG_M=48/min-hits=1、n_max=15、minacc=0.15/0.15、probe 128-256、warmup 6、KV q8_0(ub192)/q4_0、ctx 131072 |

## 3. 现状数字（直接引用，勿重测）

五场景（20261127 扫参，7900XTX，同会话口径）：

| 场景 | tg t/s | acc |
|---|---|---|
| code 短文 | 124-149 | 0.54-0.60 |
| copy 逐字复制 | 175-205 | 0.946 |
| 33k 中文总结 | 17.6-29.5 | 0.05-0.15 |
| 104k（n=1） | 29 | 0.06 |
| tools | 110 | 0.55 |

真原生 33k（gate 弃权口径）：25.7 t/s。
HumanEval 20 题双口径（1203-04）：think 20/20 @52.7、no-think 20/20 @97.4——**think 吞吐减半未解释，从未解剖**。
机器上限（28 节）：decode 36（短）/25.7（33k）/12（104k）；accept 长度 6.5；带宽效率 62%。
史册定性（26.3）：短文草稿 3.5x、长文草稿 -6%（DSpine 常驻显存固定税）、两档各自吊打对面场景。
接受率强内容依赖（20.6.3）：英文 code 50-53% → 134 t/s；中文分点 25-27%；**中文详细讲解 14-18% → 45-54 t/s**。

已修 bug 史（勿重踩，详见总日志 20-23 节）：GDN 融合污染 recurrent state（env `LLAMA_GDN_FUSE_DISABLE=1`）、WMMA FA prefill 算错（env `GGML_CUDA_FA_WMMA_DECODE_ONLY=1`）、草稿失步 0 接受（根因 = GDN bug + 官方层0 CPU 绕过，22 节结案）、gate 五处修复（token 级 EMA、空手记 0、回滚喂反馈、按 impl 弃权、每请求复位 + 探针退避，26.2 节，已编译在跑）。

## 4. 挂账清单（七项，全部闭环）

### 挂账① think 模式吞吐减半之谜（最高优先）

现象：HumanEval think 52.7 t/s vs no-think 97.4 t/s（同模型同引擎同投机配置同 20 题）。

假设池：
- a) 思考链 token 分布与草稿失配 → 接受率塌 → 闸门关闭走原生 + 探测税
- b) 纯输出长度效应（think 输出 2k+ 字符 vs no-think 数百）：KV/注意力衰减，与草稿无关
- c) 闸门 EMA 在 think 上抖动（接受率中段）造成频繁弃权/复启震荡

判别实验：
1. `LLAMA_SPEC_GATE_DEBUG=1` 起服务，跑 `humaneval_run.py --n 20` think 口径，服务端日志全程留档，提取门状态分布 + acc EMA 轨迹
2. 同法跑 no-think 对照
3. 跑 4 题 think 但 max_tokens 限 500（短思考），看吞吐是否回升至 ~90（分离"长度"与"think 分布"两因子）

产出：think 场景吞吐曲线 + 根因定性。可救（minacc/warmup/退避参数）则给实测数字并改档；结构性（草稿分布失配）则给"think 场景 DSpine 净亏 X%"终判 + 无 think 信号约束下最接近的自适应方案。

### 挂账② 标准 MTP vs DSpine A/B（换代 log 承诺未兑现）

1126 换代 log 首跑清单写了"裸 vs -md MTP vs -md DSpine"三路 A/B，实际只定档 DSpine+ngram，**MTP 路从未跑过**。

判别实验：bench1.py 五场景 × 三路（MTP 单草稿 / DSpine 单草稿 / 现双草稿档），同会话对照，restart27.sh 每轮复位。

产出：五场景三路表。若 MTP 中文/33k 接受率显著高于 DSpine（0.05-0.15），评估 MTP 主草稿 + ngram 副草稿组合档；若不如，DSpine 优势场景终判。

**深挖作业②**：GGUF 头对读两草稿架构（`llama-gguf` dump 或 python gguf 库）——层数/抽取结构/block 语义差异写清，落战报。

### 挂账③ 中文接受率塌（agent 主场景失配）

20.6.3：中文详细讲解接受率 14-18%、33k 中文总结 0.088。qwen38 定位 = agent/通用主档（rule 1204），真实 agent 会话 = 中文 + 工具混合长链——**接受率 0.1x 意味着主场景投机近失效**。这就是用户说的"些许问题"最可疑的根。

判别实验：
1. 自建中文 think 长 prompt bench（400+ tok 中文 prompt，开 think 生成 1k+，语料放 /tmp），量 acc EMA；英文同长度对照
2. **深挖作业③**：采样草稿 vs 目标对齐样本（gate debug 日志，或源码加 ≤5 行打印前 20 tok 的 draft/target token+概率），人工看 50 例中文失配模式（语料分布？分词边界？数字/标点？），写 ≤200 字失配画像

产出：中文场景终判数字。若"草 draft 训练分布无中文"→ 找证据（GGUF 训练元数据 / 上游论文语料说明）结构性封死，并给中文场景关投机的档位方案（minacc 自适应够不够）。

### 挂账④ 原生基线口径矛盾 + agent 长会话账

史册两处原生基线互相矛盾：20.6.3 记 15-16 t/s（62-66 ms/tok）、25.1 记短上下文原生 36 t/s——差 2 倍以上，从未闭合（疑为 f16 KV/32k 时代 vs q4_0/128k 时代口径差）。

判别实验：同一二进制同现档配置跑真原生（无 draft）三口径：短 ctx / 33k / 50k 中文工具混合（模拟 agent 真实会话）。

产出：统一原生基线表 + 口径归因说明 + "主档实际收益"终判（中文混合场景草稿净赚/亏 X%）。
`shortcut: 不上 104k（史册已有 29 t/s n=1 数据），三轮封口`

### 挂账⑦ 长 prompt 接受率塌的机制解剖（长度维度，1204 补立）

现象：接受率随 prompt 长度塌方——短文 0.54-0.60 → 33k 0.05-0.15 → 104k 0.06。史册 26.3 只有定性（"DSpine 草稿跟 prompt 无关、33k 塌是 KV 状态所致、DSpine 原生如此与引擎无关"，21 节验证），**塌的机制从未解剖**。塌方曲线形状、断崖位置、可救性全部未知。

假设池：
- a) **SWA 窗口假说**（结构性首选）：草稿 SWA 8192——上下文超 8k 后远距依赖对草稿是盲区，目标模型注意力能看全 → 上下文越长草稿/目标分布差越大。预言：acc 在前缀跨过 8k 边界后断崖式下降
- b) KV 状态稀释：草稿抽取层 [2,17,32,47,62] 浅层在长 KV 上表示退化，平滑下降无断崖
- c) 20.6.3 反证记录"8k 上下文复用长前缀 → 0 接受"曾归因 GDN bug（22 节修了）——修后长前缀接受率是否仍异常，需复测干净

判别实验：
1. **塌方曲线扫描**：同一中文生成任务，前缀长度扫 4k / 8k / 9k / 16k / 33k 五档（9k 专为探 SWA 8192 边界断崖），每档记 acc EMA + tg t/s
2. 断崖若在 8-9k 出现 → 假说 a 成立，结构性封死可判；平滑下降 → 假说 b，查抽取层表示
3. 对照：同长度下 ngram-only 路的 acc（ngram 不受 SWA 限制，若 ngram 也塌则是 KV/内容重复度问题而非草稿窗口）

产出：塌方曲线表 + 机制终判 + 可救性结论。若结构性封死 → 给"ctx 水位感知降 n_max / 关 draft"的档位方案建议（闸门已有 minacc 自适应，评估它够不够把长文场景的伤害压到 0）；若平滑可救 → 列参数组合实测。

### 挂账⑤ 两个 env 开关复证

`llmasrv_27b.sh` 显式 export `LLAMA_GDN_FUSE_DISABLE=1` / `GGML_CUDA_FA_WMMA_DECODE_ONLY=1`，注释称"源码已默认关闭"——若真默认关，export 冗余；若没关，注释是错的。

作业：grep 源码两开关默认值给证据；存疑则去 env 对照各跑一轮（短 + 33k）。产出：默认值证据 + 冗余判定；冗余则删 export（最小 diff 改 llmasrv_27b.sh）。

### 挂账⑥ 引擎仓本地补丁盘点归档（必须，1204 发现真实丢失风险）

`~/lrn/llama-dspine/llama.cpp-dspine` **不是 git 仓**（1204 00:55 确认 `fatal: 不是 Git 仓库`）——gate 五处修复、草稿 KV f16 等全部本地补丁零版本控制，一次误删/覆盖即永久丢失。

作业：
1. 从上游（fork 来源，git remote 历史或 build 目录 CMake 记录推断；不行就 web 找 DSPine 官方仓）重新 clone 一份干净源到 /tmp
2. `diff -r` 本地仓 vs 干净仓，全量差异归档 `~/Desktop/logs/dspine-engine-patches-20261204.diff`
3. 补丁逐个注释用途（对照史册 20-26 节）
4. 本地仓 `git init + git add -A + git commit` 一次性落底，此后每改动一 commit

产出：diff 归档文件 + 补丁清单表 + git 仓落底。

## 5. Phase 分解（建议顺序，证据优先）

- **Phase 0 盘点**：挂账⑥（补丁归档，防丢最急）+ 深挖作业①（读懂 dflash 源码）+ 挂账④基线复测
- **Phase 1 解剖**：挂账①（think 之谜）+ 挂账③（中文失配）+ 挂账⑦（长 prompt 塌方曲线）——用户所指"些许问题"的根，最深三刀；三个假设池可共享 gate debug 基建
- **Phase 2 对照**：挂账②（MTP A/B）+ 挂账⑤（开关复证）
- **Phase 3 调优**：Phase 1-2 找到空间才进（接受率可救 / 档位组合更优 / 源码微改），否则跳过直接收官
- **Phase 4 收官**：全量表 + 每挂账终判一节 + 战报落盘；档位若变：`llmasrv_27b.sh` + `llm_27b.spec` + rule qwen38 行 tg 数字三处同步

## 6. 测速口径（全任务统一）

1. **同会话对照**——跨时段 tg 漂 4-10%，跨时段数字禁止同表比较
2. 每改配置必 `restart27.sh` 复位（每请求复位虽已修，跨请求状态仍存疑）
3. bench1.py 的 acc 字段有陈旧值坑（史册 25.2）——以 gate debug / 服务端日志为准
4. 每轮记录四元组：tg t/s、acc EMA、门状态分布、显存占用
5. 所有数字标注卡代：7900XTX 24G
6. 实验端口用 LLM27_PORT 改 18098+，不占 llm 主档 18087 口径；跑完恢复 `llm start` 27b 常驻

## 7. 坑清单（血泪合集，全来自史册，勿重踩）

- `llm stop` 无参报"行 360: PORT: 数组下标不正确"（1203 发现未修）——停 27b 用显式档名 `llm stop 27b`，或 pgrep 拿 PID 直接 kill
- 27b 与 strata-GyroM 显存互斥（各吃 ~24G）；生图/Flux 另算
- 拉回 qwen38 联动 bge 重启，撞上跑着的嵌入任务 = 挂死——先收尾再拉，嵌入任务一律 `timeout 1800` 护住
- 测速前 `swapoff -a`（防 swap 污染；测完 swapon 回）
- 发车终端禁跑新命令（SIGINT 清挂起作业）；轮询走独立终端
- 周期检查 sleep 单次 ≤90s；夜班值守放宽 ~1000s
- web 走 0dcloud 代理 `http://127.0.0.1:17891`；未开回退 gh-proxy.com
- GitHub API 记得带 `~/.config/gh_pull_token` Bearer（裸调 rate limit）
- **GPU perf level 保持 AUTO，勿锁 HIGH**（1204 实测：7900XTX + ROCm 7.2.4 上 HIGH 锁的是保守运行点 GFX 1967MHz，比 AUTO 动态 boost 2636MHz 低 25%，bench 三场景全面慢 7-18%；见 `20261204-0125-amd-smi-perflevel-AUTO-vs-HIGH-7900XTX实测.md.log`）
- **VRAM 悬崖**：27b 满配吃 23.6G/24.5G，桌面只分到 ~950MB。bench 连打曾两度饿死 GNOME（`Not enough memory for command submission`）+ 一次触发全局主存 OOM 把 llama-server 处决（表象是"服务自己挂了"，真凶 OOM killer）。防呆：重负载前 `amd-smi metric | grep FREE_VRAM` 确认 >800MB；27b 挂了先 `journalctl -k --since "-1h" | grep -iE "oom|Not enough memory"` 再定处置；桌面冻结时等 1-2 分钟自己缓回，不要重启；`llm stop` 无参有 bug，停 27b 必须 `llm stop 27b` 显式档名。ctx 已改 120k（122880，1204 定），要 128k 临时 `LLM27_CTX=131072 llm start 27b`（同战报附录）

## 8. 边界（不做）

- 不动 attack.py 等战场锁文件（~/lrn/ai/ 六文件 444）
- 不换主模型、不动 bonsai / Gyro-M 档
- 不升级引擎上游二进制（strata 偷换引擎的教训）——一切改动留在 llama-dspine fork 内自编译
- 不引入 ollama（已坏勿排查）
- 不新建常驻文件：bench 中文语料等一次性数据放 /tmp；产出只落战报 / 归档 diff / 既有配置文件
- 不改动 `~/bin/llm` 包装脚本本体（llm stop 无参 bug 记录在案即可）

## 9. 验收标准（一票否决式）

1. 七挂账每项：数字结论 或 结构性封死证据链——无第三种收尾
2. think 吞吐之谜有根因定性（不许"建议后续观察"）
3. 中文场景有终判数字 + 失配画像
4. 长 prompt 塌方曲线表（4k/8k/9k/16k/33k 五档）+ 机制终判（SWA 断崖 or 平滑稀释）
5. MTP vs DSpine 五场景三路表有数
6. 引擎补丁 diff 归档落盘 + git 落底
7. 终报落盘 `~/Desktop/logs/DSpine深挖-终报-<日期>.log`：全量对照表 + 每挂账一节（含实验原始数据引用路径）+ rule 同步项清单
8. 档位若变：llmasrv_27b.sh / llm_27b.spec / rule 三处同步完成，且新旧档五场景对照数字齐

## 10. 起手第一步

Phase 0 挂账⑥（补丁归档）——丢失风险是实时的，先落底再深挖。
