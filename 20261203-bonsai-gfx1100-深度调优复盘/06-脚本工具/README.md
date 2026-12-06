# 06 脚本工具

全部从 `~/lrn/ai/` 原样归档（保留时间戳）。**改代码前建议先在这里看一眼原始版本**。

> 所有 GPU 脚本都必须经 `run_host.sh` 调用（沙箱看不到 GPU）：
> `run_host.sh bash <脚本> <参数...>`

---

## 基础设施

### `run_host.sh`
宿主命名空间执行器。`docker exec strata-night nsenter -t 1 -a`，内为 root。
所有 GPU 命令的入口。用法：`run_host.sh <命令> [参数...]`

### `safe_gpu.sh` ⭐ 最重要
安全 GPU 执行器。**任何 GPU 任务都要过它**，黑屏事故之后写的。

```bash
run_host.sh bash safe_gpu.sh <超时秒> <命令...>
```
- 启动前 VRAM > 3000 MiB 直接拒绝（防与已有引擎抢显存）
- `timeout -k 5` 硬超时
- **只清理本次新增的 `llama-*` 进程**（早期版本用 `pkill -f llama`，误杀过用户的 18088 服务，已修）
- 前后打印 VRAM / mem_busy

---

## 验证

### `ab_bitwise.sh` ⭐
逐位一致性校验。同一 prompt、`temp=0`、96 token，比较某开关开/关的生成文本。

```bash
run_host.sh bash safe_gpu.sh 280 bash ab_bitwise.sh /tmp/check GGML_CUDA_GDN_FUSION_AMD
# 输出 RESULT: 逐位相同 / 有差异
```
**融合类改动必须过这一关**，光看输出通顺不算。

---

## 测速

### `engine_bench.sh` ⭐
真实引擎口径（含 MTP 投机验证）。短 ctx（默认 8192）保证显存安全。

```bash
run_host.sh bash safe_gpu.sh 280 bash engine_bench.sh <tag> <ctx> <ntok> <n_max>
# 例：engine_bench.sh final 8192 320 3
```
- 起 `llama-server`（端口 18099）→ 等 `/health` → 预热一次 → 连测 3 次
- 关键细节：`/health` 要 `curl -sf`（503 时返回非零；不加 `-f` 会把 503 当成功）
- 请求必须带 `"ignore_eos": true`，否则长 prompt 直接吐 EOS，数据无效

### `smoke_262k.sh`
真机完整配置冒烟：262144 ctx + q4_0 KV + n_max=3。验证不 OOM。

### `engine_quality.sh`
多列（投机验证）路径的输出质量检查，直接打印模型正文。改完几何后跑一次，防"速度对了但输出错了"。

---

## 扫参

这三个脚本用 `sed` 改 `mmvq.cu` 里的注释标记常量 → 编译 → 测速。**跑完记得把常量落回最优值。**

| 脚本 | 扫什么 | 标记 |
|---|---|---|
| `sweep_nwarps.sh 1 2 4 8` | 单列 nwarps | `/*PQ2_RDNA3_NWARPS*/` |
| `sweep_rpb.sh 1x2 2x4` | (nwarps × rows_per_block) | `/*PQ2_RDNA3_NWARPS*/` + `/*PQ2_RDNA3_RPB*/` |
| `sweep_mc.sh 1 2 4` | 多列 nwarps（引擎口径） | `/*PQ2_RDNA3_NWARPS_MC*/` |

注意：`sweep_*` 内部会自己调 `safe_gpu.sh`，但**改常量后必须重新编译**——脚本已包含编译步骤，失败会记录到 `sweep_*.txt`。

---

## 采样

### `finalize_and_profile.sh`
落定 `nw=2 / rpb=1 / MC nw=1` → 编译 → `rocprofv3 --kernel-trace` 采样 8 token → 打印 tg8。

产物在 `~/lrn/ai/prof3/t_kernel_trace.csv`。聚合脚本见 `02-诊断手段手册.md`。

> `rocprofv3` 在这台机器上偶发挂死（两晚 4 次），必须超时保护。

---

## 布局实验（已否定，留档）

### `pq2_soa_repack.py`
把 PQ2_0 权重重排成 SoA（每行 `[nblk*32 codes][nblk*2 scales]`）→ 输出 `~/bigdata2/Ternary-Bonsai-2.5-27B-PQ2_0-soa.gguf`（7.5 GB，约 19 秒）。
**结论：无效（+2% 且破坏正确性），文件可删。**

### `pq2_gemv_bench.cpp`
自建 GEMV microbench，测出 AoS 537 / SoA 915 GB/s。
**这个结论不可迁移到真实 decode**——它骗了我三小时，留在这里作为"microbench 陷阱"的物证。

---

## 完整改动

### `amd_fusion_final.diff`
第一轮（仅融合门限）。第二轮完整版在
`~/bigdata3/backup_soa/amd_fusion_round2_final.diff`（+ 几何常量）。

```bash
cd ~/lrn/llama-prism-src && git checkout -- ggml/src/ggml-cuda/ && \
git apply ~/bigdata3/backup_soa/amd_fusion_round2_final.diff
```

---

## 一条建议

这些脚本都硬编码了模型路径 `~/bigdata/gguf_dl/Ternary-Bonsai-2.5-27B-PQ2_0-mtp-fixed.gguf`。
**换模型时用 `sed` 批量替换，别手改每个文件**——漏一个就会测错对象（我犯过：拿 AoS 模型配 SoA 内核测了半天）。
