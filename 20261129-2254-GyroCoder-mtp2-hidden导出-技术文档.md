# mtp2 报告 · MTP 层源定位 + hidden 导出钩子（已实现并实证）

> 2026-11-29 22:56　承接 `HANDOFF_MTP2.md` §4　状态：**钩子已落地、引擎已重编译、采集已跑通并验证**

---

## 1. 结论先行

**MTP 层要喂的训练样本，本来就是 `MtpDrafter` 的输入参数**——不需要在 MoE 内部插桩。

`bind()` 收 `window_R`（"the verify window's final residuals, T rows, hc*n_embd each"），
`prefill()` 收 `R_rows`（device），`draft()` 经 `stage_source_R()` 落到 `window_R_`。
所以钩子只在**消费点**做一次 device→host 拷贝即可，零侵入前向逻辑。

已实现三个调用点，覆盖全部路径：

| 调用点 | 位置 | src | 覆盖 |
|---|---|---|---|
| `MtpDrafter::prefill()` 入口 | `src/core/mtp.cpp` | 0 | decode 路径的 prompt cell（E-9 拒绝时） |
| `MtpDrafter::draft()` stage 后 | `src/core/mtp.cpp` | 1 | 解码每轮的 verify window |
| `MtpDrafter::chain_launch()` stage 后 | `src/core/mtp.cpp` | 1 | `--pipeline-windows` 的流水线解码 |
| `Prefill::draft_kv()` | `src/prefill/prefill.cpp` | 0 | **prompt 的主路径（E-9）** |

## 2. 样本语义（决定 mtp3 怎么用）

`mtp.hpp` 头注释（源码权威）：
> Cell i of its sequence pairs the main model's **final multi-stream residual at position i** with **the token at
> position i+1**, at rope position i; its output predicts the token at **i+2**, and its own residual feeds the next
> draft step.

所以一行 = `(R_i, tok_{i+1})`，**标签 `tok_{i+2}` 直接从 token 流取**，不需要额外记录。
`R_i` 是 4 个超连接 stream × 2560 = 10240 维（`ModelGeometry.hc=4`, `n_embd=2560`）。

## 3. 文件格式

`STRATA_MTP_DUMP_HIDDEN=<dir>`，每个 drafter 实例一个文件 `mtp_hidden_<ms>_<seq>.bin`：

```
header: "MTH1" u32 | hc u32 | n_embd u32
row:    i64 cell | i32 tok_next | i32 src(0=prefill,1=draft) | f32 R[hc*n_embd]
```

- 40,976 B/行（f32，10,240 维）→ **1 万 token ≈ 400 MB**
- 同一 cell 只写一次（窗口重读会重复，按 `cell <= last_cell` 去重）
- 默认完全惰性：变量未设时不分配、不拷贝、不改任何既有路径

## 4. 实证结果

跑法：`strata launch --preset gyro-coder --drafting mtp` + 上面的环境变量，单条 200 token 生成。

```
行数 274 (prefill 75 / draft 199)    cell 范围 [0, 273] 单调递增
每行 R 的 rms: 中位 0.566  p1 0.262  p99 0.910
R 全局: mean +8.99e-03  std 0.613  NaN 0
各 stream rms: 0.651 / 0.956 / 0.236 / 0.333
draft 统计: draft_n 185, draft_n_accepted 104
```

判读：
- prompt 76 token → 75 行（末位无 next token），decode 200 token → 199 行，**覆盖率完整**
- 4 个 stream 的 rms 明显不同（0.24–0.96）——符合超连接各流承载不同量级的语义，不是解码错位
- 零 NaN、cell 严格单调、无重复

## 5. 两个真坑（都踩过，务必知道）

### 5.1 装引擎必须同步 `engine-component.json` 的 sha

把重编译的 `strata` 拷进 `~/.local/share/strata/components/engine/<ver>/` 后，
**必须同步 `engine-component.json` 里 `files[0].sha256/bytes`**，否则 launcher 判定该组件无效，
**静默回落到另一个引擎版本**（本例回落到 `0.1.69`，而它在这个 pack 上加载失败：
`native dense: duplicate tensor blk.0.attn_gate.weight`）。

脚本：`install_engine.sh`（cp + json 同步一步到位）。

### 5.2 本沙箱 `/tmp` 每次调用间不持久

引擎日志写 `/tmp` 会在下一次工具调用时消失，排障会失去全部线索。
一律写 `~/lrn/ai/mtp_tune/logs/`。引擎自己的日志在
`~/.local/state/strata/launch/gyro-coder.engine.log`（持久，最有用）。

## 6. 采集用法

```bash
# 1. 装带钩子的引擎（同时同步 json）
bash ~/lrn/ai/mtp_tune/install_engine.sh

# 2. 起采集实例（会先停掉 8082 上原有实例）
MTP_DUMP_DIR=$HOME/bigdata2/strata_coder/mtp_dump3 \
  bash ~/lrn/ai/mtp_tune/run_dump_collect.sh 8082

# 3. 灌数据（任意 OpenAI 兼容客户端，MTP 只在 decode 阶段出草稿）
bash ~/lrn/ai/mtp_tune/fire_request.sh 8082 512

# 4. 校验
/usr/bin/python3 ~/lrn/ai/mtp_tune/mtp_dump_read.py $HOME/bigdata2/strata_coder/mtp_dump3

# 5. 收工恢复原档
llm start coder
```

## 7. 已知边界

1. **`--batch-mtp` 不要与采集同用**：多 slot 共享一个 drafter，cell 索引交错，单调去重会丢行。
   单序列采集是干净的。
2. **`--drafting mtp` 必须显式给**：preset 里是 `dflash2`，不覆盖就不会加载 MTP 层，钩子自然不触发。
3. **f32 存储**：40 KB/行。要长期大规模采，可加 fp16 开关（还没加，避免多一条转换路径引入 bug）。
4. **同步拷贝**：钩子用了阻塞 `cudaMemcpy`，会略微拖慢 decode（诊断路径，可接受；
   连续采集跑时实测 78 tok/s，与不采集时的量级一致）。
5. `tools/mtp_probe.py`（`mtp.hpp` 注释提到的官方参考前向）**源码树里不存在**，未随包发布。
   做 mtp3 的 gold 校验时不能指望它。

## 8. 改动清单（可 review / 可回退）

| 文件 | 改动 |
|---|---|
| `engine/include/strata/core/mtp.hpp` | +`namespace mtp_dump { void rows(...); }` 声明（11 行） |
| `engine/src/core/mtp.cpp` | +`MtpDumpState` / `mtp_dump::rows()` 实现；+3 处调用；+`<map> <mutex> <climits>` |
| `engine/src/prefill/prefill.cpp` | +1 处调用（prompt 主路径） |

全部行为由 `STRATA_MTP_DUMP_HIDDEN` 门控。未设该变量时：不分配内存、不做拷贝、不写文件。

## 9. 下一棒 mtp3

手里已有：`(R_i, tok_{i+1}) → tok_{i+2}` 的原始样本流 + 完整的权重解码器（`mtp_experts.py`）。
缺的是：
1. **MTP 前向的 Python 参考实现**（对照引擎逐位对齐），才能算 loss、做梯度
2. **训练目标**：MTP 层是 next-next-token 预测；需要确认是对全部 512 专家联合训练，还是只训 router + 共享专家 + 草稿头（后者成本低一个数量级）
3. 回装路径：训完的权重需按 `mtp_rt.py` 的布局重新打包成 `rt/`，或用原生格式 + `experts.txt`
