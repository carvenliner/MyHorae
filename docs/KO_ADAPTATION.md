# `svooc_tune.ko` 跨内核与 Hook 适配指南

本文档面向后续接手本仓库的开发者与 AI 助手，系统说明 `svooc_tune_src/`（多文件架构：`main.c` 注册 hook、`hooks.c` 回调、`reverse*.c` 指令扫描、`params.c` 参数与配置、`tune_state.c` 全局状态、`tune_util.c` 安全读取、`fas.c` 温控环与环形日志）的工作机制、跨内核矩阵编译原理、运行时加载逻辑及新增内核/机型适配的标准流程。

---

## 1. 模块目标与 5 类内核 Hook

`svooc_tune.ko` 通过 Linux `kprobe` / `kretprobe` 挂钩 OPPO/一加/真我 `oplus_chg_v2` 驱动，在不修改电池截止电压 (`FV_MAX`)、老化策略与硬件安全芯片的前提下，实现 **`voocphy` 极速充电分协议曲线直控 + 四重安全红线兜底**：

| Hook 对象 | Probe 类型 | 目标符号 / 机制 | 核心作用 |
|---|---|---|---|
| **VOOCPHY 电流直控** | `kprobe` (`voocphy_kp`) | `oplus_voocphy_set_fastchg_current` + 动态指令扫描（零硬编码偏移） | 主力控流点：按 `cfg_curve` 极速曲线与每档自带滞回直接设定 `max_curr`/`ap_curr`，低电压非恒压段条件放宽 `full_limit`；Fail-Closed 强制校验 `off_temp` 与 `off_spec`，严守 `min(temp_curr, batt_spec_curr)` |
| **CGCL 策略表** | `kretprobe` (`cgcl_krp`) | 优先精确符号 `oplus_chg_v2:cgcl_strategy_get_data`；支持多跳 `mov xD, xM` 寄存器追踪 | 兼容无 `voocphy` 或旧策略机型，作为阶梯控流补充 |
| **PUC 策略表** | `kretprobe` (`puc_krp`) | 优先精确符号 `puc2_strategy_get_data` / `puc_strategy_get_data`；兜底扫描 | 兼容 PPS / UFCS 策略表（按协议独立走 `cfg_puc_curve` / `cfg_ufcs_curve` 或 FAS 闭环控流） |
| **Votable 投票器** | `kprobe` (`vote_kp`) | `vote` | 拦截 `LED_ON_VOTER` / `BCC_VOTER` / `SLOW_CHG_VOTER` / `COOL_DOWN (USER_VOTER)`；在安全范围内拦截 `VOOC_DISABLE` (`WARM_FULL_VOTER` / `SHELL_TEMP_VOTER`) 与 `VOOC_NOT_ALLOW` (`WARM_*_VOTER`) |
| **壳温 & 热区采样** | `kretprobe` (`shell_krp`, `tz_krp`) | `oplus_chglib_get_shell_temp` / `thermal_zone_get_temp` | 实时缓存壳温（无拟合壳温机型与原厂一致回退电池温度）与 AP 主板温，配合 10 秒新鲜度校验的 `vbat` 采样做安全门禁 |

### 安全保护边界
- **三重策略退回红线（触发任一条即退出 `voocphy` / CGCL / PUC 接管、交回原厂）**：
  - `max_safe_temp`（拟合壳温上限，默认 `470` = 47.0°C，可调 `350..500`）
  - `batt_max_temp`（真实电芯温度上限，默认 `480` = 48.0°C）
  - `stop_soc`（高电量退回阈值，默认 `80`%，带 3% 滞回）
- **主板温区伪造上限（`ap_max_temp`，默认 `620` = 62.0°C）**：
  - 作用于 `tz_ret()` 的主板热区（`ap_ntc`）读数放行边界：低于该值且在充电中时上报 `35000`（35°C）；**达到或超过该值时停止本次温区伪造、如实向系统上报真实主板温度**。
- **硬件规格与恒压段红线（不可绕过）**：
  - `voocphy_pre` 必须同时识别并校验 `temp_curr`（`1..150`）、`batt_spec_curr`（`0..150`）与 `cur_max`，任一失败直接跳过接管（Fail-Closed）；
  - `bypass_full_limit` 仅在 `vbat` 有效、采样距今 `< 10s` 且 `vbat < 4320mV` 时生效，进入恒压段或采样过期立即 100% 交回原厂。

---

## 2. 跨内核编译矩阵与 ABI 要点

CI（`.github/workflows/build.yml`）目前覆盖 **10 套** ARM64 GKI 目标，产物全部打包至 `horae_policy/tools/ko/<tag>/svooc_tune.ko`：

> **适配范围：只面向 OPPO / OnePlus / realme 零售内核。** 模块依赖 `oplus_chg_v2` / `oplus_voocphy` / `oplus_chglib` 等 OEM 私有驱动符号，在 AOSP 公版 GKI、Pixel 或其它厂商设备上即便 `.ko` 能 `insmod` 也不会有任何实际作用。
>
> `6.12-kmi1` / `6.12-kmi3` 两档的源码取自 AOSP `kernel/common`（对应 KMI 冻结日 `2025-09` / `2026-09`），**仅因为拿不到这些冻结日的 OnePlusOSS 源码，用它充当编译基线**；产物依旧是喂给 OPPO 系零售内核的，**不构成对公版 GKI / Pixel 的支持承诺**。realme 与 OPPO / OnePlus 共用同一批 SoC 平台（sm8550 / sm8650 / mt6991 / sm8850），KMI 相同，不单独出包。

| Tag 目录 | 内核版本 | 源码来源 | 页大小 | 关键构建选项与说明 |
|---|---|---|---|---|
| `5.15` | Android 13 GKI 5.15 | OnePlusOSS (`sm8550`) | 4K | 不加 `CONFIG_DEBUG_INFO_BTF_MODULES` |
| `6.1` | Android 14 GKI 6.1 | OnePlusOSS (`sm8650`) | 4K | `-DCONFIG_DEBUG_INFO_BTF_MODULES=1` |
| `6.6` / `6.6-16k` | Android 15 GKI 6.6 | OnePlusOSS (`mt6991` Ace 5 Ultra) | 4K / 16K | 16K 开启 `ARM64_16K_PAGES`；同 KMI 下 MTK/高通零售机通用 |
| `6.12` / `6.12-16k` | Android 16 GKI 6.12 | OnePlusOSS (`sm8850` OnePlus 15) | 4K / 16K | 开启 `CONFIG_CFI_ICALL_NORMALIZE_INTEGERS=y` |
| `6.12-kmi1` / `6.12-16k-kmi1` | Android 16 GKI 6.12（KMI `2025-09`） | AOSP `kernel/common`（仅作基线） | 4K / 16K | OPPO 系早期冻结日兜底，不承诺公版 |
| `6.12-kmi3` / `6.12-16k-kmi3` | Android 16 GKI 6.12（KMI `2026-09`） | AOSP `kernel/common`（仅作基线） | 4K / 16K | OPPO 系较新冻结日兜底，不承诺公版 |

> **档位划分依据是「KMI 代际 × 页大小」，不是 SoC 厂商。** 同一 KMI 下 MTK 与高通的 `__versions` CRC 表完全一致（`6.12-mtk` 曾实测与 `6.12` 逐字节相同），故 `-mtk` / `-qcom` 变体已按 ABI 去重删除。跨平台差异（热区名、`batt_spec_curr`、voocphy/cgcl/puc2 拓扑）全部在运行时探测，不进编译期分支。

**构建期五道门禁**（任一失败即终止打包）：
1. `.modinfo` 的 `depends=` 必须为空（`Module.symvers` 第三列须为 `vmlinux`，否则 modprobe 会寻找不存在的依赖模块）；
2. `.modinfo` 中出现 VFS 内部命名空间（`import_ns=*VFS*`）→ 直接失败，防止内核态文件读写再次混入；
3. `__versions` 段非空、无 CRC=0 符号、`module_layout` 与该档 `kmi/<ver>/Module.symvers` 完全相等 → 否则失败（缺符号表时 modpost 会把 CRC 全写 0，产物静默变废件）；
4. `nm -u` 的每个未定义符号必须命中该档 `kmi/<ver>/Module.symvers`，未命中即失败；
5. 打包前 `tests/ko_abi_dedupe.py` 解析各档 `__versions`，CRC 表重复则失败，强制合并冗余档。

### 关键构建原理
1. **KMI 符号 CRC（唯一真源是仓库内 `kmi/<ver>/Module.symvers`）**：不再从 `ci.android.com` 在线拉取 `vmlinux.symvers`（该接口已失效，且拉取失败时 modpost 会把全部 CRC 写成 0）。十档快照由真机验证过的发布 `.ko` 的 `__versions` 段反推生成，CI 直接拷入 `$KOUT/Module.symvers`；缺档直接失败。生成/校验：`python3 scripts/kmi_symvers.py gen|verify`。
2. **OnePlusOSS 断链 Kconfig 清理**：部分厂商开源内核仓库引用了闭源 out-of-tree `Kconfig`，CI 通过 Python 预处理注释缺失的 `source` 行后再执行 `gki_defconfig` + `modules_prepare`。
3. **编译警告策略**：C 编译阶段在 6.6/6.12 Clang 下遵循零警告约束（`-Wunused-function` / `-Wtautological-bitwise-compare` 等在 `-Werror` 下直接失败）；`modpost` 阶段**完全不传 `KBUILD_MODPOST_WARN`**（传 `0` 也是非空值，会被 `Makefile.modpost` 解释成 `-w` 宽松模式），未定义符号在任何模式下都在编译期中断。
4. **能用内联/字段就不引新符号**：每引入一个 extern 符号都要在 10 档快照里凑齐 CRC，凑不齐就只能改写法。已经踩过的三处：
   - 64 位除法用 `s64_div()`（`a / b` 由 AArch64 SDIV 直接生成），不用 `div_s64` / `div_u64`；
   - 日志格式化用调用点 `scnprintf`，不用 `vscnprintf`（`va_list` 版本在部分 KMI 无权威 CRC）；
   - 温区名按 ABI 前缀读 `type` 字段（偏移 4，长度 20，`int id; char type[20];` 在 5.15/6.1/6.6/6.12 完全一致），不用 6.10 才有的 `thermal_zone_device_type()` —— 6.12 四档没有真机 ko 可反推它的 CRC，而 4K 与 16K 的 CRC 本就不同（实测 `0xa1865fe8` vs `0x109056bd`），拿一档的值套另一档必然拒载。

---

## 3. 运行时 `.ko` 自动匹配机制

加载逻辑位于 `horae_policy/webroot/features/svooc.sh` 的 `svooc_insmod_auto()` 与 `chg_ctl.sh` 头部：
1. 读取 `_KVER=$(uname -r | sed -n 's/^\([0-9]*\.[0-9]*\).*/\1/p')`（如 `6.6`、`6.12`）和 `_PSZ=$(getconf PAGESIZE)`（`4096` 或 `16384`）。
2. 组合首选标签 `_KTAG`（16K 页为 `${_KVER}-16k`，4K 页为 `${_KVER}`），优先尝试 `tools/ko/$_KTAG/svooc_tune.ko`。
3. 不在 `-mtk` / `-qcom` 上分支：档位只按「KMI 代际 × 页大小」划分，同一 KMI 下 MTK 与高通 CRC 表一致，跨平台差异（热区名、`batt_spec_curr`、voocphy/cgcl/puc2 拓扑）全部运行时探测。首选 ko 加载失败后，按页大小遍历 `<ver>-*` 其余变体（如 `6.12-kmi1`、`6.12-kmi3`），逐个尝试并自动跳过 `ko_trying` 已拉黑的项，直到成功或全部失败。

---

## 4. Hook 目标定位与安全防错机制

1. **精确符号优先 + Fail-Closed 签名门禁**：
   - 历史上仅靠扫描 `desc+0x30/0x38` 曾在 6.6+ 误挂 `cgcl_strategy_init`（单参数初始化函数），导致 `ap_curr` 停留在原厂 2.0A。
   - 现已改为优先通过 `register_kprobe` 探测真实导出/内部符号（`oplus_chg_v2:cgcl_strategy_get_data`、`puc2_strategy_get_data`、`puc_strategy_get_data`）；所有候选函数均需通过 ARM64 指令检查确认使用了第二参数 `x1`（`uses_x1 == true`），无法确认时 **fail-closed 拒绝挂钩**。
2. **标准自旋锁与受检内存读**：
   - 统一使用 `DEFINE_RAW_SPINLOCK(tune_lock_obj)` + `raw_spin_lock_irqsave/restore`，禁止手写 `atomic_cmpxchg` 忙等锁。
   - 所有结构体字段读取必须通过 `rd_u32_checked()` / `rd_u64_checked()` 检查返回值，失败立即回退原厂。
3. **运行时温度交叉校验**：
   - `strategy_ret_common()` 将结构体读出的温度与缓存壳温/电芯温交叉比对；若偏差 > 15°C 且另一候选偏移吻合，自动交换 `last_temp_off` 与 `cur_lvl_off`；两者均不符时退回原厂。

---

## 5. 新增内核版本或 KMI 的标准步骤

当新机型升级到新的 GKI 分支（如 `6.12` 新 KMI 或 `6.18`）导致 `insmod` 报 `Exec format error` / `Invalid argument` / symbol CRC mismatch 时：

1. 在真机运行 `chg_ctl.sh diag`（或在 WebUI 点击「一键诊断并导出压缩包」），从 1b 章节直接获取 `uname -r`、`PAGESIZE`、原厂充电 KO 的 `vermagic` / 关键 KMI CRC / `ko_probe` 结果以及 `/proc/kallsyms` 充电符号清单；将 `module_layout` CRC 与现有 10 档逐一比对，确认是否已有 ABI 等价档。
2. 在 `.github/workflows/build.yml` 的 `build-ko.strategy.matrix.include` 中新增一条矩阵项：
   - `ver`：遵循 `<major.minor>[-16k][-kmiN]` 命名（与 `svooc_insmod_auto()` 通配符自动兼容，无需改 Shell 代码）。
   - `repo` / `branch` / `page_size`：填写厂商内核分支与页大小；优先在 OnePlusOSS 组织下找分支（适配范围见第 2 节声明）。
3. **同时提交 `kmi/<ver>/Module.symvers`**：从真机可加载的同 KMI 发布 `.ko` 用 `python3 scripts/kmi_symvers.py gen <ko_root> kmi` 反推。缺这一档 CI 会直接 `::error::` 失败——不允许"没有符号表先编出来"。
4. 提交触发 CI `build_only` 模式验证：全矩阵编过、`kmi_symvers.py verify` 通过（`__versions` 非空、无 CRC=0、`module_layout` 匹配）。
5. 在目标真机安装测试，运行：
   ```sh
   sh /data/adb/modules/horae_policy/webroot/chg_ctl.sh diag
   ```
   验收标准：
   - `svooc_hook_reg`: `PASS`（`kp_ok=1`）
   - 插上 SVOOC 快充时 `svooc_intercept`: `PASS`（`ready=1` 且 `calls` / `overrides` 实时递增）
   - `dmesg | grep svooc_tune` 无 panic / oops / 误匹配报错，且 `rmmod svooc_tune` 可干净卸载。

---

## 6. `/sys/module/svooc_tune/parameters/status` 字段协议

读取该节点返回 **10 个空格分隔整数**：

```text
kp_ok  bounds_ready  min_lvl  max_lvl  safe_temp_max  cur_idx  last_temp  last_out  calls  overrides
```

- `kp_ok`：`1` 表示至少一个核心快充策略 probe 注册成功。
- `bounds_ready`：`1` 表示已从原厂策略表成功识别档位边界 `[min_lvl..max_lvl]`。
- `cur_idx`：当前命中的 `cfg_steps` 台阶索引（`-1` 表示处于待命或触发安全红线已交回原厂）。
- `calls` / `overrides`：累计命中策略回调次数与实际改写输出次数。
