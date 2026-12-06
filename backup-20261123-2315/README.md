# 配置备份 · 2026-11-23 23:15

这是 **prefill 1289 tok/s / decode 57 tok/s** 这一档的全部配置快照。
回滚到这里，就是把下面 7 个文件放回原路径、重启服务。

## 文件清单与作用

| 备份路径 | 原路径 | 作用 |
|---|---|---|
| `presets/gyro-m-fast.json` | `~/.config/strata/launch-presets/gyro-m-fast.json` | **启动预设**：模型路径、ctx 131072、kv q4_0、drafting mtp、`extra: {"--vram-reserve-mib":"2200"}` |
| `launch/gyro-m-fast.json` | `~/.local/state/strata/launch/gyro-m-fast.json` | **实际启动状态**：`user_args` 与 `env` 都在这里，`strata launch` 每次会读它 |
| `settings.json` | `~/.config/strata/settings.json` | strata 全局设置 |
| `state/816ce539...json` | `~/.config/strata/presets/` | `strata tune auto` 产出的调优结果（baseline decode 61.4 / pp4k 723.5，rss_peak 19.8G） |
| `state/active.json` | `~/.config/strata/presets/active.json` | 当前激活的调优档指针 |
| `tuning/gfx1100-hipblaslt-100200.txt` | `.../engine/0.1.64-linux-x86_64-hip-rx7900/tuning/` | **关键文件**：逐 shape 的 hipBLASLt solution 表，26 行，gfx1100 + 版本 100200 |
| `engine/BUILD.json` | 同上目录 | 引擎构建信息，`hipblaslt_version: 100200` 决定该用哪张表 |

## 恢复方法

```bash
# 1) 停服务
strata launch --preset gyro-m-fast --stop

# 2) 放回配置（注意保持属主为 anjian）
B=~/Desktop/logs/backup-20261123-2315
cp "$B/presets/gyro-m-fast.json"  ~/.config/strata/launch-presets/gyro-m-fast.json
cp "$B/launch/gyro-m-fast.json"   ~/.local/state/strata/launch/gyro-m-fast.json
cp "$B/settings.json"             ~/.config/strata/settings.json
cp "$B/tuning/gfx1100-hipblaslt-100200.txt" \
   ~/.local/share/strata/components/engine/0.1.64-linux-x86_64-hip-rx7900/tuning/
chown -R anjian:anjian ~/.config/strata ~/.local/state/strata

# 3) 起服务（user_args/env 会自动带上）
llm start flash
```

## 这档配置的四个关键点

1. `--vram-reserve-mib 2200` —— 给桌面合成器留显存。**不加这条，加载后只剩 138MiB，会重演 11-22 的 amdgpu 死锁**。
2. `--batch 1` —— 并行槽位 3→1，让出 2.37 GiB 给专家缓存（decode +13.6%）。
3. `--pool-workers 8` —— host 线程数，让出一个物理核（+5%）。
4. `STRATA_HIPBLASLT_TABLE=on` —— **prefill +65% 的来源**。关掉就退回 780 tok/s。

## 注意事项

- `~/.local/state/strata/launch/gyro-m-fast.json` 里的 `user_args` 是**覆盖式**的：以后单独 `--set` 某个参数，其余项会丢失，必须一次写全。
- 该目录若被 root 写过，属主会变成 root，`strata launch` 会报 `saved settings cannot be read (Permission denied)`。修复：`chown -R anjian:anjian ~/.local/state/strata`。
- 调优表的 solution ID 与 hipBLASLt 版本绑定。**引擎或 ROCm 一升级，这张表就失效**（版本不匹配时引擎自动回退到通用 hipBLAS，不会算错，只是变慢）。
