# Horae温控策略自定义

- **模块 ID**: `horae_policy`
- **模块名称**: `Horae温控策略自定义`
- **版本**: 详见同目录 `module.prop`（单一真源，随发版自动同步）
- **作者**: `汲水拾遗`
- **交流 QQ 群**: `1098137020`

## 功能简介

针对 OPPO / OnePlus / Realme 机型内置的 `/system_ext/bin/horae` 温控守护进程与 `oplus_chg_v2` 快充体系打造的 KernelSU / SukiSU / Magisk / APatch WebUI 调控模块，默认 **MD4 (Material Expressive)** 并支持切换 **液态玻璃**（SukiSU Nova 风格无色透明光学折射底栏）及莫奈动态取色。

### 核心特性

1. **原厂 ODM 壳温拟合模型无损自动合并**
   - 自动将 `/system_ext/etc/horae/horae.conf` 基础模板与 `/odm/etc/horae/horae_target.conf` 中的本机 Project 专属 `shell_temp_fitting_model` 深度合并，避免覆盖 `/data/oplus_lib/horae.conf` 后丢失壳温拟合系数。
2. **动态档位增删、HAL 严重度偏移与实时状态指示**
   - 动态识别不同机型的温控档位数量，支持首部/尾部增删档位、行内上下插入与删除、独立调节降温回落阈值差（`UP - DN`）。
   - 提供防呆横向 **HAL 严重度映射偏移滑条**（强制锁定 `EMERGENCY` / `SHUTDOWN` 过热关机红线），状态栏实时显示当前 **HAL 级别**，并通过三态圆点严格校验官方 `horae` 进程存活与开关状态。
3. **全局温控温度偏移滑条 & 2.5s 壳温拟合监控**
   - 支持防呆非线性温度偏移；「壳温拟合」页通过 Rust `chg_rec --zones` 快路径每 2.5 秒无阻塞刷新硬件 NTC 读数，支持精调 `front`、`back`、`frame`、`battery` 等部位常数偏置与权重。
4. **SVOOC / PPS / UFCS 无量纲 FAS 内核调度（`svooc_tune.ko`，11 套跨内核通用）**
   - **精确符号直连 + 严格门禁 + O(1) 温区缓存**：优先精确挂钩 `cgcl_strategy_get_data` / `puc2_strategy_get_data` / `oplus_voocphy_set_fastchg_current`，兜底扫描强制校验签名与运行时温度交叉校验，内核锁采用 `raw_spinlock_t`（`irqsave`）；`tz_entry()` 引入 128 槽无锁 O(1) 负向指针缓存直接跳过无关温区 kretprobe 返回开销。
   - **11 套跨内核 4K / 16K 全覆盖**：内置 `5.10`、`5.15`、`6.1`、`6.6`、`6.6-16k`、`6.12`（全部 3 代 Android 16 GKI KMI）× 4K/16K，按 `uname -r` 与 `getconf PAGESIZE` 自动匹配加载。
   - **跨机型无量纲 FAS 与四重安全保护边界**：按本机 `hw_cap_ma` 自动缩放升降流增益（33W ~ 240W 通用），结合 AP 负载自适应热预算让位（边充边玩优化）；触及高电量退回（`stop_soc` 默认 80%）、壳温红线（`max_safe_temp` 默认 48°C / 上限 52°C）或电芯红线（`batt_max_temp` 默认 48°C / 上限 52°C）自动退出接管并交回原厂；主板温度达到 `ap_max_temp` 时停止温区放行并如实上报真实温度；绝不触碰 `FV_MAX` 截止电压与老化策略。
   - **独立投票器开关与防退快充**：支持绕过亮屏限流（`LED_ON_VOTER`）、智能/夜间慢充（`BCC_VOTER` / `SLOW_CHG_VOTER`），并在安全范围内拦截 `VOOC_DISABLE` / `VOOC_NOT_ALLOW` 防止微热退快充。
5. **低痕内核架构、零唤醒充电记录与 120Hz 仪表盘**
   - 全面移除旧版 `ptrace` 注入器（`chg_inject`/`libchg_hook.so`）与 `sepolicy.rule`，天玑 `ap_ntc` 与高通主板温区充电期放行统一由 `svooc_tune.ko` 接管。
   - `/sys/module/svooc_tune/parameters/` 精简为 4 个仅 root 可读写的节点（`enable`/`cfg` `0600`、`diag`/`fas_log` `0400`），拔电稳定后自动卸载全部 kprobe 探针；系统设置页保留 `FAS 内存环日志 (fas_log)` 热开关。
   - Rust 守护进程 `chg_rec` 实现拔电后 `poll(-1)` 零唤醒休眠，并提供 `--status` / `--rec-list` / `--zones` 零 fork 快路径；充电记录页提供 Scene 风格三联分图、高密度遥测与增量尾追读取；实时充电状态、Horae 与充电记录统一采用绿/黄/红三态极简状态圆点。
6. **模块化安全架构、一键诊断与资源所有权卸载**
   - WebUI 三层分离（`index.html` + `assets/styles.css` + `assets/app.js`），取消滚动卡片 `backdrop-filter` 模糊并启用 720px 壁纸缩放缓存保障 120Hz 流畅度，支持 `/internal/insets.css` 沉浸式状态栏与后台任务不中断部署。
   - 内置「**一键诊断并导出**」（`webroot/diag_collect.sh`），自动校验权限、语法、加解密引擎与 `svooc_tune.ko` 实时函数拦截增量，并导出排障诊断包。
   - 安装与启动时记录 `/data/adb/horae_policy/ownership.list` 保护已存在的 `charging_*.txt` 曲线文件，卸载或禁用时按所有权清理曲线副本并移除模块专属运行时覆盖层（`horae.conf`、MTK custom 目录与工作目录）。

### 控制脚本

- `webroot/horae.sh`：温控配置读写、部署、回滚、`zones`（优先走 `chg_rec --zones`）、`backup_global` / `backups` / `restore` / `del_backup`。
- `webroot/chg_ctl.sh`：统一 CLI 分发入口（加载 `webroot/features/{charge_curve,svooc,mtk_other,status,recorder}.sh`），支持 `status`、`read`、`save`、`restore`、`enable`/`disable`/`reload`、`mtk_*`、`votable_*`、`other_*`、`svooc_tune_*`、`rec_*`、`diag`。
- `webroot/diag_collect.sh`：真机只读自动诊断与诊断包提取。

### 源码与构建

- `svooc_tune_src/`：内核模块 C 源码，通过 `.github/workflows/build.yml` 矩阵构建 11 套跨内核 `.ko`（详见 `docs/KO_ADAPTATION.md`）。
- `tests/run_tests.sh`：离线自动化回归测试套件（已接入 CI 门禁）。
- `build.sh`：本地一键打包脚本（`BUILD_NATIVE=1` 重编 C 原生组件）。