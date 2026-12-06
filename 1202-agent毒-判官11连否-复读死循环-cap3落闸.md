# 1202 agent 毒案：判官 11 连否复读死循环 → cap=3 落闸

时间：2026-12-02 00:35 | 处置：杀会话 + 落闸（commit 3ef245c）

## 毒链（会话 s1202-002136，任务"逆向 bchdxmm APK 确认病毒/可疑行为"）

```
think 循环计划（"Let me write a Python script..."×N + 词表复读）
  → 正文只出一句声明："先写扫描脚本：逐 entry 正则可疑特征…落 findings"（非 bash 命令）
  → 判官否决 final_claim（非终答）→ 回灌"发一条可执行命令推进"
  → 下一轮正文逐字复读同一句（seq 104 vs 115 同款）
  → 循环 11 次判官否决，纯烧：40 轮 / 237k prompt tok / 判官 52.5k tok
  → 无自愈无停机，人工 kill 止损
```

## 与 1129 毒案的鉴别（根不同）

- 1129：no_think 谓词漏网 → 禁思考轮照烧 → 零正文空轮死
- 1202：谓词已修（coder 档命中 `_QWEN`），每轮有正文——毒在**模型行为**：think 打转不收敛 + 正文"说而不做"（声明写脚本但从不写）
- 空轮隔离闸/逃生阀谓词都是"零正文"，管不住"有正文但是复读声明"

## 闸缺口

[bonsai_agent.py](file://~/lrn/ai/bonsai_agent.py) 判官否决段（:4707）绕开了完成闸：

- goal 完成闸 `_goal_veto`（:5621）有 cap=3（满 3/impossible 转 blocked 停机）
- 但判官否决分支自己 hist.append 回灌自己 continue，**不接记账**——1027 用户定"否决不设上限（防早收程），循环由预算硬顶/ctx 顶兜底"
- 本次实证：预算/ctx 兜底太慢（11 连否 40 轮才烧到哪），模型复读回灌救不回 → 1128 机械闸哲学"同一问题两次实证即落闸"适用，推翻 1027 不设上限

## 修复（cap=3 双档，最小 diff +22/-4）

```python
else:
    # 1202 毒案：判官否决 cap=3 ...
    _hist_asst(hist, reply, tcs)  # 终答入史（三振/回灌共用，防双写）
    if _GOAL["on"] and _goal_veto(hist, cwd, jv["reason"], False):
        _exit_why("done"); return hist      # goal 档：满 3 转 blocked（口径对齐 4639 三振）
    if not _GOAL["on"] and tty_judge_n >= 3:
        ... "[判官三振停机] ... 停止重试转人工（不再空烧）"  # TTY 档：同 cap 停机
        _exit_why("done"); return hist
    ... 原 [判官否决] 回灌 + continue        # 前 2 次照常回灌逼续
```

- goal 档接现成 `_goal_veto`（fuse_log goal_veto 记账 + _goal_emit blocked + 事件流留痕）
- TTY 档 tty_judge_n 同 cap（该变量 :4320 注释本来就写着"上限 3 次"，代码从未实现——本次补齐）
- impossible 放行分支不动；防早收程顾虑由 cap=3 宽限兜住（三振同构）
- 原 4715 的 `_hist_asst` 挪到分支顶统一单写（防 goal_veto 路径双写）

验证：py_compile OK；commit `3ef245c`。

## 遗留观察

- 判官每次否决给的 hint 是对的（"解压 APK 反汇编 classes.dex"），模型不执行——判官建议对 coder 档模型行为无效，闸是唯一解
- 11 次否决里混着空轮回灌（"直接给结论或下一条 bash 命令"）——think 烧干和正文复读交替出现，同一病灶两种形态
