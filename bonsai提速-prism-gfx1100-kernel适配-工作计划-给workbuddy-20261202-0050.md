# 工作计划：prism 引擎 gfx1100 kernel 适配（bonsai 提速攻坚）

> 任务来源：1201 深夜 bonsai2.5 速度扫参收尾（定档 106.5 tok/s，参数级已挖尽）。
> 结论：剩余增益在引擎侧 kernel，非参数。本计划交 workbuddy 执行。

## 1. 背景与证据链（已完成，勿重测）

- 卡史：1126 换卡 5060-8G(NVIDIA, CUDA sm_120a) → RX 7900XTX 24G(AMD RDNA3, gfx1100)。
- bonsai 裸跑（无投机）58 tok/s @ 7900XTX。每 token 权重读取 5.94GB（PROGRESS_4star_elite.md:132 口径）。
- 带宽账：58 × 5.94 ≈ 344 GB/s ÷ 960 GB/s（7900XTX GDDR6 实带宽）= **36% 利用率，远未贴墙**。
- 5060 时代曾把 CUDA 后端做到 78.2%（56.2/71.9 硬顶，427GB/s 实测定标）——史册：`~/lrn/ai/PROGRESS_4star_elite.md`、`~/lrn/ai/llamasrv_bonsai_ptq10.sh:5`。
- **换卡后同一套源码被 HIP 转译编译（AMDGPU_TARGETS=gfx1100, clang++/llvm-21），CUDA 侧优化在 RDNA3 上失效/退化**——这就是 36% 的来源。
- 对照组：strata 引擎（hip-rx7900 专用 build）同卡拿到高吞吐（GyroCoder 125B MoE 106+ tok/s），证明这张卡的 HIP 栈本身吃得动。

## 2. 精确坐标

| 项 | 路径/值 |
|---|---|
| 源码树 | `~/lrn/llama-prism-src/`（PrismML fork，非战场锁文件，可改） |
| ternary mat-vec kernel | `ggml/src/ggml-cuda/mmvq-pq2_0.cuh`（308 行，头注释自记 CUDA 侧 "44% of peak at 4 columns"，warp32/launch_bounds 3 语义） |
| ternary ptq1 kernel | `ggml/src/ggml-cuda/mmvq-ptq1_0.cuh` |
| ternary batch matmul | `ggml/src/ggml-cuda/mmq-pq2-j128.cuh`（921 行，j128 tile） |
| build 配置 | `build/CMakeCache.txt`: AMDGPU_TARGETS=gfx1100, CMAKE_HIP_COMPILER=/usr/lib/llvm-21/bin/clang++ |
| 引擎二进制 | `build/bin/llama-server`（qwen38 主力在用，改前备份） |
| 模型 | `~/bigdata/gguf_dl/Ternary-Bonsai-2.5-27B-PQ2_0-mtp-fixed.gguf`（7.48G） |
| 参照引擎 | strata（自编译过 sha fbf84665，源码线索见 `~/Desktop/logs/20261128-1640-GyroCoder-最终配置-运行手册.md`） |

## 3. 任务分解

### Phase 0：profile 定位（先测量后动手）
- rocprof/nsys 采 58 tok/s 裸跑的 kernel 时间线，确认热点是否真在 mmvq-pq2_0（vs 采样/胶水 kernel/CPU 同步）。
- 5060 时代教训（PROGRESS_4star_elite.md:133）：残余差距也可能在 kernel 内部税而非主 kernel。**热点没定位前不重写任何 kernel**。

### Phase 1：HIP 转译核查（低垂果实先摘）
- 检查 .cuh 内 `#if __CUDA_ARCH__` / sm_ 分支：哪些 120a 专属分支在 gfx1100 下走 fallback 路径。
- 检查 HIP 编译警告（转译丢弃的 intrinsics/ptx 内联）。
- RDNA3 是 wave64；CUDA warp32 语义（warp shuffle/reduce、launch_bounds 占用）转译后的实际 occupancy 与预期差异。
- 尝试纯编译级调优：`-O3` + gfx1100 专属 flag（`--offload-arch=gfx1100` 各变体、wave64/warp32 编译开关若 HIP 支持）——零代码改动的 A/B。

### Phase 2：kernel 适配（按 Phase 0/1 结果决定打哪个）
- 路线 A（若 mat-vec 是热点）：mmvq-pq2_0 加 gfx1100 分支——RDNA3 wave64 组织、LDS 复用激活切片（头注释说 32-block 激活被 warp 内所有行复用，这个模式天然适合 LDS）。
- 路线 B（若 fallback 是根因）：把 120a 分支的优化逻辑复制到 gfx1100 分支。
- 路线 C（若编译级已够）：不动代码。
- 参照 strata 同卡 kernel 组织方式（它是私有仓库，若源码不可得就靠 rocprof 反推其 kernel 维度）。

### Phase 3：验收 + 回归
- 每轮改动：`cmake --build build -j16` → 起服 @18099 → 三口径测速 → 对比。
- **qwen38 回归必测**（同引擎！qwen38 是 UD-Q4_K_M 走标准 kernel，理论不互扰，但必须实证速度零退化）：`llm start` + 同口径测。
- 正确性：repeat 20/20 逐字节（5060 时代史册口径）；输出对 diff 无损。

## 4. 测速口径（全程统一，防口径漂移）

```bash
# 裸跑（带宽口径，必须用它算带宽账）
llama-server ... -m mtp-fixed.gguf --host 127.0.0.1 --port 18099 -c 16384 -b 256 -ngl 99 -fa on -t 8 --no-webui --parallel 1
# 注意：不带 --spec-type（关投机）

# 定档链路（速度口径）
LLAMA_MTP_CHAIN=1 同上 + --spec-type draft-mtp --spec-draft-n-max 3
# 请求体加 "backend_sampling":true

# prompt：Fibonacci 代码 400tok / 真实编码任务（LRU 模块）1000tok / 数学（红蓝球）400tok
# temperature 0 非流式，3 轮均值，数据取 llama-server 日志 print_timing 行
```

基线数字（1201 实测，供对比）：
| 口径 | 当前值 |
|---|---|
| 裸跑（无投机） | 58 tok/s（11-29 破案档） |
| 定档链路 Fibonacci 400tok | 106.5 |
| 定档链路 真实代码任务 1000tok | 101.9 |
| 定档链路 数学 | 113.9 |

## 5. 验收标准

| 档 | 裸跑 | 定档链路（MTP） | 判定 |
|---|---|---|---|
| 合格 | ≥ 70 | ≥ 128 | 值得合入 |
| 达标 | ≥ 90 | ≥ 165 | 本计划成功 |
| 顶 | ≥ 110 | ≥ 200 | 追平 CUDA 时代 78% 效率位 |

（换算依据：裸 X → MTP 链路 ≈ X × 1.84±0.05，acceptance 0.845 定档）

## 6. 坑清单

- 测速前 `swapoff -a`（strata 手册坑，全引擎通用）。
- 改 build/bin 前备份旧二进制（qwen38 主力 + llm 生态全依赖它）；建议 `llama-server.bak-<日期>`。
- **史册卡代标签（rule 已记）**：5060 时代一切速度/带宽/效率数字（56.2/75.4/74.5%/427GB/s）不可当现卡参照，只可当方法论参照。
- nvidia-smi 已死是正常的（AMD 卡）；用 `rocm-smi`/`rocprof`。
- 显存互斥：测速期间 strata-GyroM/qwen38 不得同跑。
- MTP 链式需 `--parallel 1`（n_slots>1 引擎自动判死链式）。
- 带宽账永远用裸跑速度算（投机后是有效吞吐，verify 批量摊薄读取）。
- 战果落盘 `~/Desktop/logs/`（日志纪律）；每 Phase 一小节，含 A/B 数字表。

## 7. 边界（不做什么）

- 不碰 MTP 线本体（草稿头重训/词表缩表，另一条线）。
- 不碰 strata 引擎本体（它是 Gyro 系的，只作参照阅读）。
- 不换上游 llama.cpp 二进制（rule 铁律）。
- 不做"以后备用"的抽象层，改哪补哪。
