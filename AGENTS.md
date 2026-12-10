# MyHorae 开发与 AI 协作规范 (AGENTS.md)

本文件为后续参与本项目的开发者与 AI 助手提供强制性工程规范、安全红线与既有设计约定。修改代码前请先阅读对应章节。

> **给 AI 助手**：先读第 0 节。第 0 节是硬约束，与后文任何描述冲突时以第 0 节为准。违反第 0 节的改动一律视为破坏性变更，必须回退。

---

## 0. AI 协作铁律（最高优先级）

### 0.1 动手前必须做的事

1. 先执行 `git status -sb` + `git log --oneline -5`，确认当前分支与工作区状态，不得凭记忆假设仓库结构。
2. 读本文件 + 本次改动涉及的 `docs/*.md`；涉及内核模块再读 `docs/KO_ADAPTATION.md`。
3. 需求有歧义先问，**不得自行扩大改动范围**（用户问 A，不要顺手重构 B）。

### 0.2 禁止擅自触发 CI / 推送 / 发布

| 动作 | 规定 |
| --- | --- |
| `git push`（任何分支） | **禁止**，除用户当轮明确说"推送/推上去/跑一下" |
| `gh workflow run` / 重跑 CI | **禁止**，理由同上 |
| `git tag v*` | **禁止**，会直接触发 Release 发布 |
| 创建 / 合并 PR | **禁止**，除非用户明确要求 |
| 改 `horae_policy/module.prop` 版本号 | **禁止**，发布流程负责，本地调试用的临时版本号不得提交 |
| 在本地 / 沙箱里编译 `.ko`（`make`、`clang -c`、`modpost`、clone 内核源码后构建） | **禁止**。内核模块**只能在 GitHub Actions 上编译**（`build.yml` 的 10 档矩阵），本地没有对齐的工具链与内核树，编出来的结论不作数 |

改完代码的正确交付方式：**本地提交 + 把 `git diff` 贴给用户 + 说明验证结果**，等用户说"推"再推。

本地**允许**执行的只有静态/离线检查（不产生编译产物）：

```sh
sh -n horae_policy/webroot/*.sh horae_policy/webroot/features/*.sh
sh tests/run_tests.sh
python3 scripts/kmi_symvers.py gen|merge|verify ...   # 只解析 ELF，不编译
```

**禁止为了让 CI 变绿而修改测试断言、放宽校验、注释掉门禁。** 红就是红，先查根因。

### 0.3 KMI 符号表：唯一真源是仓库内的 `kmi/`

编译 `svooc_tune.ko` 时，`modpost` 依赖 `Module.symvers` 给每个外部符号写 CRC（`__versions` 段）。CRC 错了，ko 能编出来、能 push、CI 全绿，但真机 `insmod` 必定 `disagrees about version of symbol`。

1. **唯一真源**：`kmi/<ver>/Module.symvers`（10 档，随仓库分发）。生成方式：
   ```sh
   python3 scripts/kmi_symvers.py gen <ko_root> kmi    # <ko_root>/<ver>/svooc_tune.ko
   ```
   数据来自**真机验证过的发布 .ko** 的 `__versions` 段反推，CRC 与零售内核一致。
2. **禁止恢复 AOSP 在线拉取**（`ci.android.com/builds/.../vmlinux.symvers`）。该接口已失效（`status.json` 返回空 `targets`），且在拉取失败时 modpost 会把全部 CRC 写成 0 —— 静默产出废件，比编译失败危险得多。
3. **禁止设置 `KBUILD_MODPOST_WARN`（任何非空值，包括 `0`，都会让 modpost 进入 `-w` 宽松模式）**。`scripts/Makefile.modpost` 的判断是 `$(if $(KBUILD_MODPOST_WARN),-w)`，只看"是否非空"，不看值。要严格就**不传这个变量**。未定义符号必须在编译期失败。
4. **新增内核档位必须同时提交 `kmi/<ver>/Module.symvers`**，否则 CI 直接 `::error::` 失败，不允许降级为 warning。
5. 官方符号集若将来恢复可用，只能作为 `kmi/` 的**补充**（合并去重，同名以官方为准），不得反过来替换或绕过 `kmi/` 快照。
6. **新增外部符号前，先确认它在全部 10 档 `kmi/*/Module.symvers` 里都有非零 CRC**。只在部分档可得的符号，宁可改代码规避（例如用 `scnprintf` 取代 `vscnprintf`、用 `s64_div()` 内联除法取代 `div_s64`、按 ABI 前缀读 `thermal_zone_device` 的 `type` 字段取代 `thermal_zone_device_type()`、用逐字节复制取代会被 fortify 插桩的 `memcpy`），也不得"先编出来再说"。

### 0.4 产物有效性硬门禁（缺一不可打包）

每个 `.ko` 出包前必须同时满足：

- `__versions` 段长度 > 0（`readelf -SW` 可见，非 0 字节）；
- 段内**不存在 CRC = 0** 的符号；
- `module_layout` CRC 与 `kmi/<ver>/Module.symvers` 中该档的值**完全相等**（4K/16K、KMI1/KMI3 各不相同，见下表）；
- `.modinfo` 不含 `import_ns=VFS` 等内部命名空间；
- `.modinfo` 的 `depends=` 为空（符号表第三列必须写 `vmlinux`；写成别的名字会被 modpost 当成真实模块依赖，`modprobe` 会去找一个不存在的模块）；
- `nm -u` 列出的未定义符号全部命中 `kmi/<ver>/Module.symvers`。

校验命令（CI 与本地同一套）：

```sh
python3 scripts/kmi_symvers.py verify dist_ko/6.6/svooc_tune.ko kmi/6.6/Module.symvers
```

现役 10 档 `module_layout` CRC（用于人工核对，**不得改动**）：

| 档位 | module_layout CRC | 页大小 | 备注 |
| --- | --- | --- | --- |
| 5.15 | `0x0222dd63` | 4K | OnePlus sm8550 |
| 6.1 | `0xea759d7f` | 4K | OnePlus sm8650 |
| 6.6 | `0x4e276f37` | 4K | MTK mt6991 / 通用 GKI |
| 6.6-16k | `0x4e276f37` | 16K | CRC 同 6.6，仅页大小不同 |
| 6.12 | `0x81dc4d9e` | 4K | sm8850 |
| 6.12-16k | `0x81dc4d9e` | 16K | |
| 6.12-kmi1 | `0xe976b219` | 4K | android16-6.12-2025-09 |
| 6.12-kmi3 | `0x797f2b3e` | 4K | android16-6.12-2026-09 |
| 6.12-16k-kmi1 | `0xe976b219` | 16K | |
| 6.12-16k-kmi3 | `0x797f2b3e` | 16K | |

### 0.5 矩阵不得随意增删

- 现役 **10 档**。删档必须先用 `python3 tests/ko_abi_dedupe.py <ko_root>` 证明两档 `__versions` 表完全一致（ABI 等价），否则禁止删除。
- 已知可合并的只有"发行名 vs 代号"这类同 ABI 重复项（历史：`6.12-mtk ≡ 6.12`、`6.6-qcom ≡ 6.6`）。
- **4K / 16K、5.15 / 6.1 / 6.6 / 6.12 代际、kmi1 / kmi3 绝对不可合并**，CRC 必然不同。

### 0.6 内核模块安全红线

- `max_safe_temp`、`batt_max_temp`、`stop_soc`、`ap_max_temp` 与 `VOOC_DISABLE` / `VOOC_NOT_ALLOW` 拦截策略是**安全功能**，任何重构、性能优化、"统一代码风格"都不得静默改动其默认值或回退路径。
- 探测失败必须 **fail-closed**：拒绝注册 hook、回退原厂逻辑，禁止把读取失败当 `0` 继续参与业务。
- 禁止在内核态做文件落盘（`filp_open` / `kernel_write`）。VFS 相关符号在零售 GKI 上要么未导出、要么属于 `VFS` 内部命名空间，真机必报 `Protected symbol` / `Unknown symbol`。诊断日志走 `module_param_cb`（如 `fas_log`）由用户态读取。

### 0.7 凭据与隐私
- **禁止把 Personal Access Token / 密码 / 私钥写入仓库、提交信息、CI 日志或文档**。
- 发现用户曾在对话中明文粘贴 token，必须提示其尽快到平台撤销，不得代为保存到任何文件。

### 0.8 结论必须真机验证

不得仅凭 "CI 全绿" / "编译通过" 声称问题已修复。内核模块改动的验收标准：

```sh
sh /data/adb/modules/horae_policy/webroot/chg_ctl.sh diag
```

需看到：`insmod rc=0`、`svooc_hook_reg` PASS、`kp_ok=1 vp_ok=1`、快充电流实时递增、`dmesg` 无异常、`rmmod` 可正常卸载。没做这一步，只能表述为"已编译，待真机验证"。

### 0.9 常见错误模式（本项目已踩过的坑，禁止重犯）

| 错误做法 | 为什么错 |
| --- | --- |
| 看到 `insmod failed (kernel mismatch)` 就去改版本号 / 加档位 | 真因是符号 CRC 或 `Protected symbol`，与版本号无关；vermagic 相同也会拒载 |
| 用 `vermagic` 相同判断 ABI 兼容 | ABI 看 `__versions` 的 CRC 表，不看版本字符串 |
| CI 全绿就发版 | 缺 `Module.symvers` 时会编出 `__versions` 为空 / 全 0 的废件，CI 仍是绿的 |
| 为"兼容"把 `KBUILD_MODPOST_WARN` 设为 1 | 掩盖未定义符号，把编译期问题推迟到用户真机 |
| 设 `KBUILD_MODPOST_WARN=0` 以为就是严格模式 | `Makefile.modpost` 用 `$(if $(KBUILD_MODPOST_WARN),-w)` 判断，**传 `0` 也是非空 → 仍是宽松**；必须完全不传 |
| 在本地/沙箱用 `make` 试编 `.ko` 并据此下结论 | 工具链与内核树未对齐，产物 CRC/告警与 Actions 不一致；编译只允许走 Actions |
| 内核模块里用 `vscnprintf` / `vsnprintf` / `memcpy` 到定长数组成员 | `v*` 系列在部分 KMI 档无权威 CRC；`memcpy` 会被 fortify 插桩引入 `__warn_printk`，两者都会变成无版本符号 |
| 引用 `filp_open` / `kernel_write` 写日志 | 零售内核未导出，必失败；改用 module param 导出环形缓冲 |
| 直接调 `div_s64` / `div_u64` 做 64 位除法 | 二者是 `lib/math/div64.c` 的 extern 符号，10 档快照全缺；AArch64 有 SDIV 指令，写 `a / b` 由 clang 直接生成硬件除法，零外部符号 |
| 用 `thermal_zone_device_type()` 读温区名 | 6.10 才新增的导出符号，快照里没有；6.12 四档（尤其 kmi1/kmi3）无真机 ko 可反推 CRC。`struct thermal_zone_device` 前两个字段 `int id; char type[20];` 在 5.15/6.1/6.6/6.12 完全一致（GKI 冻结），按偏移 4 读并做可打印校验即可 |
| 拿"其它档的 CRC"套到 kmi1/kmi3 | 同代际不同冻结日的 CRC 不同；4K 与 16K 也不同（实测 6.12 `0xa1865fe8` vs 6.12-16k `0x109056bd`） |
| 用 `source` / `eval` 读用户配置 | 配置可写，等于任意代码执行 |
| 4K 档与 16K 档共用一份 ko | 页大小决定结构体布局，必崩 |

### 0.10 适配范围只限 OPPO 系（OPPO / OnePlus / realme）

- 本模块依赖 `oplus_chg_v2` / `oplus_voocphy` / `oplus_chglib` 等 OEM 私有符号，**只对 OPPO / OnePlus / realme 零售内核负责**。在 AOSP 公版 GKI、Pixel 或其它厂商设备上，`.ko` 即便能 `insmod` 也不产生任何业务效果。
- **对外表述不得写成"GKI 全平台支持"**，只能写"覆盖 OPPO 系 10 档 KMI × 页大小组合"。
- `6.12-kmi1` / `6.12-kmi3` 两档源码取 AOSP `kernel/common`，仅因拿不到对应 KMI 冻结日的 OnePlusOSS 源码，用它充作编译基线；**不得因此推断或承诺支持公版 GKI**。新增档位时优先在 OnePlusOSS 组织下找对应分支。
- realme 与 OPPO / OnePlus 共用 sm8550 / sm8650 / mt6991 / sm8850 平台，KMI 相同，**不为 realme 单独增加档位**。

---

## 1. 仓库结构与职责边界

```text
MyHorae/
├── AGENTS.md                        # 本规范文档
├── build.sh                         # 本地构建脚本
├── update.json / changelog.md       # KernelSU 在线更新元数据（由发布流程同步）
├── .github/workflows/build.yml      # 跨内核矩阵编译、静态检查与 Release 打包
├── svooc_tune_src/                  # SVOOC 温控微调内核模块 (C / GKI ARM64)，多文件架构
│   ├── svooc_tune.h                 # 共享声明：结构体、宏、全局状态、fas_log_write 宏
│   ├── main.c                       # 模块 init/exit：注册与注销全部 kprobe/kretprobe
│   ├── hooks.c                      # hook 回调（cgcl / puc / voocphy / tz）与 strategy_ret_common
│   ├── reverse.c                    # A64 指令扫描：ADRP+ADD 解析、cgcl/puc 策略描述符定位
│   ├── reverse_voocphy.c            # voocphy set_fastchg_current 扫描与参数寄存器格式化
│   ├── params.c                     # module_param 定义、配置串白名单解析、fas_log 参数
│   ├── tune_state.c                 # 全局状态、DEFINE_RAW_SPINLOCK、原子量、参数 ops
│   ├── tune_util.c                  # 带状态检查的内存读取 rd_u32_checked / rd_u64_checked / rd_mem
│   └── fas.c                        # FAS 温控环、壳温/电芯/AP 斜率、内存环形日志
├── kmi/<ver>/Module.symvers         # 每档内核的 KMI 符号 CRC 表（ko 编译的唯一真源，见 0.3）
├── scripts/kmi_symvers.py           # 符号表生成 / 合并 / 校验工具（gen | merge | verify）
├── chg_rust/                        # Rust 侧原生工具源码
├── docs/
│   ├── KO_ADAPTATION.md             # svooc_tune.ko 跨内核矩阵、Hook 原理与新内核适配指南
│   └── OPPO_CHARGING_THERMAL_ARCH.md # OPPO 四层充电温控架构、节点与瓶颈定位详解
├── tests/
│   └── run_tests.sh                 # 离线自动化回归测试套件（接入 CI）
└── horae_policy/                    # 最终打包的 KernelSU / Magisk / APatch 模块目录
    ├── module.prop
    ├── customize.sh                 # 安装脚本（权限初始化 + ownership.list 记录）
    ├── service.sh                   # 开机自启脚本
    ├── uninstall.sh                 # 卸载脚本（按 ownership.list 安全清理）
    ├── tools/                       # 预编译二进制与按内核 tag 分类的 ko/<tag>/svooc_tune.ko
    └── webroot/
        ├── index.html               # 纯 HTML 结构（禁止内联大段 CSS / JS）
        ├── assets/
        │   ├── styles.css           # WebUI 独立样式表
        │   └── app.js               # WebUI 独立交互逻辑
        ├── horae.sh                 # Horae 策略加密/读写控制脚本
        ├── diag_collect.sh          # 真机只读自动诊断与单文件 .log 打包工具
        ├── chg_ctl.sh               # 轻量统一 CLI 分发入口（保持 100% 向后兼容）
        └── features/                # 按功能拆分的 Shell 子模块（由 chg_ctl.sh 加载）
            ├── charge_curve.sh      # 充电曲线读写/还原与 charger 注入/重载
            ├── svooc.sh             # svooc_tune 加载、白名单配置解析、apply/reload
            ├── mtk_other.sh         # MTK thermal_core、OPLUS votable、FPSGO、cpulimit
            └── status.sh            # 只读实时状态聚合（充电/温控/votable/svooc）
```

### 渐进式重构原则
- 新增或重构功能时，优先按职责放进 `horae_policy/webroot/features/<name>.sh`，由 `chg_ctl.sh` 统一加载与分发。
- **严禁破坏既有 CLI 子命令名与参数位置**（`chg_ctl.sh <subcmd> ...`），前端与外部脚本均依赖向后兼容接口。
- 禁止向 `horae_policy/` 目录提交 `.c` 源码文件（CI 会拦截泄漏的源码）。

---

## 2. Shell 脚本安全与生命周期红线

1. **目标解释器为 Android `/system/bin/sh` (mksh)**
   - 仅使用 POSIX sh 兼容语法；**不得假设系统预装 `bash`、`jq`、`python3`**。
   - 每次改动脚本后，必须通过 `sh -n` 语法检查。
2. **配置与执行逻辑严格解耦（禁止 `source` / `eval` 配置文件）**
   - 任何用户可写配置文件（如 `/data/adb/horae_policy/svooc_tune.conf`）必须是纯数据格式，**严禁使用 `. "$CONF"`、`source` 或 `eval` 载入**。
   - 必须使用逐行白名单键值与正则校验解析（参考 `webroot/features/svooc.sh` 中的 `load_svooc_conf()`）。
   - CI 静态检查会自动扫描并拒绝 `SVOOC_CONF` 的 `source`/`.` 调用。
3. **资源所有权与安全卸载**
   - 充电曲线统一持久化于 `/data/adb/horae_policy/curves/`；旧版 `/data/oplus_lib/charging_*.txt` 仅在升级/卸载/禁用时**严格按 `/data/adb/horae_policy/ownership.list` 清理**，保护安装前已存在的用户或原厂曲线文件。
   - 模块专属运行时覆盖层与工作目录（`/data/oplus_lib/horae.conf`、`/data/vendor/thermal/custom`、`/data/adb/horae_policy`）在卸载/禁用时一并清理以还原原厂状态。
4. **状态查询性能与有界读取**
   - `chg_ctl.sh status` 等高频轮询路径禁止无界扫描 `dmesg`（必须限定如 `tail -n 300`）或重复重启服务。
   - 只读状态查询与写操作分离，不在状态查询中产生副作用。

---

## 3. 内核模块 (`svooc_tune_src/`) 规范

1. **并发与锁安全**
   - 必须使用标准内核自旋锁 `DEFINE_RAW_SPINLOCK(...)` + `raw_spin_lock_irqsave()` / `raw_spin_unlock_irqrestore()`。
   - **禁止手写 `atomic_cmpxchg` 忙等自旋锁**（未关抢占/中断会导致高负载或同核竞争卡死 CPU）。
   - 锁内禁止做耗时扫描或无节制日志打印。
2. **内存安全与错误处理**
   - 跨结构体探测或指针解引用必须使用带返回状态检查的 `rd_u32_checked()` / `rd_u64_checked()` / `rd_mem()`。
   - **禁止把内存读取失败静默当作 `0` 继续参与业务逻辑或写入**；读取失败时必须立即回退原厂逻辑。
3. **Hook 目标识别与 Fail-Closed 门禁**
   - 优先使用精确符号查找（如 `oplus_chg_v2:cgcl_strategy_get_data`、`puc2_strategy_get_data`、`puc_strategy_get_data`）。
   - 启用指令启发式扫描时必须经过严格签名校验（例如 2 参数 `x1` 使用门禁 `uses_x1 == true`），无法确认目标 ABI 时必须 **fail-closed（拒绝注册/退出）**，绝不盲目挂钩。
   - 保留 `strategy_ret_common()` 中的运行时壳温/电池温度交叉校验，防止结构字段偏移错位。
4. **跨内核矩阵编译警告策略**
   - CI 覆盖 10 档内核矩阵（5.15 / 6.1 / 6.6 / 6.6-16k / 6.12 系列，含 4K 与 16K 页、CFI、KMI1/KMI3）：
     - **C 编译阶段**受 Clang `-Werror` 类检查约束：禁止遗留未使用的 `static` 函数/变量（`-Wunused-function`）、禁止恒真/恒假位运算比较（`-Wtautological-bitwise-compare`）。
     - **`modpost` 阶段**完全不传 `KBUILD_MODPOST_WARN`（传 `0` 也会触发 `-w` 宽松模式），符号 CRC 由仓库内 `kmi/<ver>/Module.symvers` 提供（见第 0.3 节）。缺符号必须编译失败，禁止降级为警告。
5. **产品策略红线**
   - `max_safe_temp`、`batt_max_temp`、`stop_soc`（CGCL/PUC 策略退回红线）、`ap_max_temp`（`tz_ret` 主板温区伪造上限）与 `VOOC_DISABLE` / `VOOC_NOT_ALLOW` 拦截策略属于有意功能，重构或性能优化时**不得静默改变安全上限或回退策略**。

---

## 4. WebUI 前端约定 (`horae_policy/webroot/`)

1. **三层分离**
   - 结构放 `index.html`，样式放 `assets/styles.css`，逻辑放 `assets/app.js`。
   - 保持现有 DOM ID 与事件绑定兼容，不随意改名破坏状态刷新或配置保存。
2. **刻意设计的非线性防呆滑块（严禁“规范化”为线性）**
   - **温控阈值偏移滑块**（`min=-20..20`）：左半段映射 `-10..0°C`，右半段映射 `0..+20°C`。
   - **壳温拟合偏移滑块**（`min=-20..20`）：左半段映射 `-20..0°C`，右半段映射 `0..+10°C`（防止误拉过高导致过热关机）。
   - **HAL 严重等级映射偏移滑块**（`min=-6..6`）：左半段映射 `-3..0` 级，右半段映射 `0..+6` 级，且强制锁定 `EMERGENCY`（idx 5）与 `SHUTDOWN`（idx 6）不可被偏移覆盖。
3. **交互、沉浸式状态栏与视觉一致性**
   - 沉浸式边到边状态栏必须保留 `<link rel="stylesheet" href="/internal/insets.css">`（KernelSU / SukiSU 原生协议）+ `viewport-fit=cover` + `--window-inset-top/bottom` 安全区避让，不可仅依赖 `window.ksu.enableInsets`。
   - 开关统一使用 `.md-switch`（50×30px 轨道，未选中时滑块 `transform: translateX(0)` 保持垂直居中）。
   - 耗时部署操作走后台任务管理（`_bgTasks` / `syncFabState`），切页不中断；次级面板采用非阻塞空闲预加载。

---

## 5. CI、提交与发布规范

1. **提交前本地必检清单**
   ```sh
   sh tests/run_tests.sh
   ```
   - 如新增了 `webroot/features/*.sh` 或 `webroot/assets/*` 关键文件，同步更新 `horae_policy/customize.sh` 权限设置、`tests/run_tests.sh` 与 `.github/workflows/build.yml` 的 `Static checks & package validation` 步骤。
2. **发布边界与工作流模式**
   - 普通 `push` 到 `main` 仅执行构建与静态校验，不自动发布 Release。
   - 推送 `v*` 标签自动执行完整编译并发布 Release、同步 `update.json` / `changelog.md`。
   - 手动触发 `workflow_dispatch` 支持 `mode` 参数：`build_only`（纯编译）、`build_and_release`（编译并发布）、`release_only`（不编译 `.ko`，通过 `ko_source_tag` 复用已有 Release 的 `.ko` 快速发布前端/脚本改动）。
   - 本地测试 OTA 更新而临时调低设备上的 `module.prop` 版本号时，**严禁将临时版本号提交到仓库**。

---

## 6. 真机调试、`.ko` 适配与热部署注意

- 跨内核 `.ko` 矩阵（10 档 4K/16K GKI，KMI1/KMI3）、KMI 适配步骤与 Hook 原理详见 [docs/KO_ADAPTATION.md](docs/KO_ADAPTATION.md)。
- 通过 ADB 手动热推送文件到 `/data/adb/modules/horae_policy/` 时，推送可能会重置文件权限为 `0644`。推送后**必须显式恢复可执行权限**：
  ```sh
  chmod 0755 /data/adb/modules/horae_policy/tools/horae_crypt \
             /data/adb/modules/horae_policy/tools/chg_inject \
             /data/adb/modules/horae_policy/service.sh \
             /data/adb/modules/horae_policy/uninstall.sh \
             /data/adb/modules/horae_policy/webroot/*.sh \
             /data/adb/modules/horae_policy/webroot/features/*.sh
  ```
- 内核模块改动必须在目标真机运行 `sh /data/adb/modules/horae_policy/webroot/chg_ctl.sh diag` 完成实测（验收 `svooc_hook_reg` PASS、`svooc_intercept` 快充实时递增、`dmesg` 无异常及 `rmmod` 正常卸载）。
