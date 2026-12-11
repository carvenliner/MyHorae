## v3.8.2

- WebUI 新增 **MD4 (Material Expressive)** 界面风格，参照 SukiSU Nova 双 UI 主题管理支持与液态玻璃实时切换及首帧防闪烁
- 修复 SVOOC 充电控制四宫格在 FAS 接管时误显示「上层温控」并标红的问题，改为动态显示「FAS 目标 / 内核目标」
- 同步更新 README.md 与 horae_policy/README.md 双主题说明

## v3.8.1

### 新增内核适配与兼容性
- **新增 Linux 5.10 GKI 档位（11 档全覆盖）**：基于 `OnePlusOSS/android_kernel_common_oneplus_sm8475`（`oneplus/sm8475_b_16.0.0_ace_2`）构建，通用覆盖高通/天玑 5.10 GKI 机型（`module_layout = 0x7c24b32d`），并补齐 `oplus_chg_get_shell_temp` 兼容 5.10 v1 壳温采集。
- **KO 不匹配机型清晰提示**：`svooc.sh` 落盘 `insmod` 分类失败原因，WebUI 充电控制与系统设置页新增三类醒目提示横幅（内核未适配 / KMI 加载失败含具体原因 / 快充驱动不兼容）。

### 修复与架构完善
- **修复 WebUI 日志开关点击失败**：新增专用 `svooc_tune_set_log` 子命令，仅原地热切 `DEBUG_LOG` / `FAS_LOG_EN` 而不触碰其他控温参数。
- **升级全局备份与恢复**：移除已退役的旧版曲线文件备份，改为精确备份与还原 `horae.conf`、`svooc_tune.conf` 及扩展状态项，并兼容旧快照恢复。
- **规范化发版流与自动化门禁**：先回写元数据再打 Tag、前置追加保留 `changelog.md` 历史、支持 `prerelease` 与 `.sha256` 校验产物；新增 `T16`（文档/KMI 一致性）与 `T17`（前后端跨层接口联动）门禁并全量同步 5 份文档。

## v3.8

### 核心重构与低痕化
- **sysfs 节点精简（53 → 4）**：仅保留 `enable`/`cfg`（`0600`）与 `diag`/`fas_log`（`0400`）四个仅 root 可读写节点，统一走 `cfg` 原子配置。
- **探针按需挂载/自动卸载**：拔电连续 2 拍或关闭开关时自动卸载全部 8 个 kprobe/kretprobe，插电恢复后自动重挂（`diag` 新增 `att=0|1` 状态）。
- **彻底移除旧版 ptrace 注入与 sepolicy**：删除 `sepolicy.rule`、`chg_inject`、`libchg_hook.so` 及 `chg_rust/` 源码，主板温区放行统一由 `svooc_tune.ko` 接管。
- **内核死代码清理**：移除未使用的静态曲线表与曲线解析代码（保留旧 `cfg` 键兼容忽略及完整 UFCS 协议支持），`debug_log`/`fas_log_en` 默认关闭并支持运行期热切换。

### WebUI 与文档优化
- 系统设置页新增内核调试日志与 FAS 遥测日志运行期热开关，移除已退役的 Ptrace Hook、曲线源码编辑与恢复原厂曲线入口。
- 修复充电控制页 6 个滑块中点刻度与实际拖动数值/视觉中心不符的问题（精确对齐 50% 中点值与居中网格布局）。
- 同步更新 `README.md`、`horae_policy/README.md`、`源码说明.md` 与 `docs/KO_ADAPTATION.md`。
