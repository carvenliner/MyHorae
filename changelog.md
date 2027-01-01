## 公告

- 发现某项目根据本项目更新日志跟进思路。自即日起，更新日志将不再清晰展示具体改动，仅作版本记录。

## v4.0.9 (2026-12-31)

- **电芯保护温度上限与默认解除温度保护**：电芯硬保护四层统一默认并封顶 `52°C`（旧配置超限自动钳制）；默认开启「解除温度保护」高温区偏温对齐（`wfv=1`），低温区 `0°C~15°C` 保持默认关闭与二次确认、`≤0°C` 冰冻区内核硬锁。
- **原厂保护防误报重构**：彻底消除 UFCS/PPS 常规 `IMP_VOTER` 误报「链路接触异常」；严格区分「退出快充(原厂策略)」与「退出快充(异常退出)」；隔离 PD/PPS/UFCS/QC 与 VOOC 投票作用域，过滤空置票与正常满电/高电量常规票。
- **`STEP_VOTER` 影子同步治本**：补齐 `UFCS_CURR/PPS_CURR:STEP_VOTER` 主动跟票，并留存 `puc/puc2` 覆写前原厂真值防止影子原值污染，退出/关阶梯接管 0 延迟还原原厂档位。
- **高电量软退出状态统一**：全链路透传 `soft: state=1`（`0x400`），实时归因准确显示「高电量软退出让位」，WebUI 顶部胶囊、保护徽章与投票卡片口径一致。
- **充电器供电受限 / 疑似硬件限流提示**：实锤 `PR_ADAPTER_LIMIT_VOTER` 显示「充电器供电受限」；结合 UFCS 实测母线电流 `iin` 与含 PCC/TFG 排他的 7 重 12s 稳态门控提示「充电器疑似硬件限流」。

## v4.0.8

- **新增原厂底层保护 / 退快充告警提示与诊断采集增强**：
  - 实时充电卡片新增 `oem_prot` 保护胶囊条，覆盖 `PPS_IBAT_ABNOR_VOTER`（原厂 PPS 电荷泵电流异常退出）、USB/BTB/保护板电量计芯片过温、原厂过压/过流、链路阻抗与排线接触异常、非标充电器、ColorOS 系统充电上限（`CHG_LIMIT_CHG_VOTER`）、充电超时（`TIMEOUT_VOTER`）、原厂壳温切档退出及 ADSP/电荷泵故障等底层原因，与限流投票栏独立展示并附排查提示；
  - 升级 `diag_collect.sh` 一键诊断采集：补齐 `PPS/UFCS` 禁用池与 `WIRED_ICL`/`CHG_SUSPEND`/`PLC_FORCE_BUCK`（拉满前 35 行防 `UFCS_CURR` 截断）、USB/电池温度与 CC 节点及原厂退快充关键 `dmesg` 事件抓取
- **补齐 Linux 5.15 / V1 老平台 SVOOC 握手功率识别与早期 5.15 扫描适配**：
  - 基于 45 项原厂 `adapter_id_table` 逆向口径，在 `fluxd` 与 `status.sh` 增加 `fast_chg_type` 握手功率回退映射与 `battery/{adapter,ui}_power` 兜底，修复一加 Ace 3 等 5.15/V1 机型缺失 `common/cpa_power` 时仅显示协议不显示握手功率（如 `SVOOC 100W`）的问题；
  - 扩展内核 `scan_puc_get_data()` 兼容早期 5.15 省略 `cbz` 判空的指令形态，归档一加 Ace 3（`PJE110`）与 Ace 3V（`PJF110` Android 17）原厂 `.ko` 样本并补齐 `T21`/`T22` 回归断言
- **WebUI 无授权引导弹窗与多处文案/状态一致性修正**：
  - 新增快充调度无授权提醒弹窗，按「未激活（一键领取免费试用 / 购买开通）」「试用已到期」「买断版仅本地短租凭证到期（联网续签）」精准引导，未适配机型或已授权状态绝不误弹，且避免与「调参提示 / 欢迎弹窗」叠加；
  - 修正「调参提示」「欢迎弹窗」升级保留配置口径与控件名称，修复「散热器模式 / 默认电芯控温」下副标题与遥测通道数误显、`takeover.badge` 字段名拼写错误导致概览页降级态回落，以及 HAL 滑块左半段刻度对齐
- **本地代码图谱索引工作流**：
  - 补齐 `.gitignore` 忽略 `.codegraph/` 并在 `AGENTS.md` 固化 CodeGraph 本地索引优先检索规范

## v4.0.7

- **补齐 UFCS / PPS / VOOC 已知低频漏票覆盖并统一快慢路径安全门禁**：
  - 补齐 `UFCS_CURR` / `PPS_CURR` 下 `IOUT_CURR_VOTER`、`BATT_TEMP_VOTER`（内置电芯 `< 15.0°C` 低温禁放行护栏）以及三协议（UFCS / PPS / VOOC）下 `BCC_VOTER`、`SLOW_CHG_VOTER` 的低频残票主动同步与撤票；
  - 统一快路径（`vote_pre`）与慢路径（`vote_shadow_sync_active`）的温区门禁（有效温度 `< safe_max` 与 `< 15.0°C` 低温保护）及 `HIDL_VOTER` 权限校验；
  - 修复 `PR_VOTER` / `PR_ADAPTER_LIMIT_VOTER` 覆写后污染原厂原值缓存的问题，以及 `vote_pre` 实时撤票在退出、关闭开关或卸载时的对称恢复
- **新增 UFCS / PPS 高温暖区 FCL 死锁退回常温后的 Soft-FCL 缓步救回**：
  - 根治 UFCS / PPS 快充中因短时触及高温暖区（`>= 44.5°C` 或过温闩锁）触发原厂 `LIMIT_FCL_VOTER`（如 1A 限流）后，即便退回常温仍因原厂单向下降逻辑整轮锁死的问题（仅针对暖区死锁介入，常温正常高压区触发的 FCL 绝不触碰，SVOOC 路径零改动）；
  - 待电芯回到 `15.0~42.9°C`、壳温 `< 43.5°C` 且具备有效电压余量并完成 8 秒冷却防抖后，通过 Soft-FCL 从原厂锁死值起按 `+100 mA/2s`（深低压余量 `+200 mA/2s`）缓步同步抬升；常温区原厂一旦重投 FCL 立即一票否决退回原厂控制，临近暖区稳态保持、退出/过温/卸载对称还原原值
- **加固 `fluxd` 后台守护脱离会话机制，根治免重启升级后充电记录中断**：
  - `fluxd` 新增 `--daemon` 标准双 `fork()` + `setsid()` 脱离控制终端与进程组、重定向 stdio 至 `/dev/null` 并忽略 `SIGHUP` / `SIGPIPE`，统一收口安装（`customize.sh`）、热重载（`hot_reload.sh`）、开机启动（`service.sh`）与 WebUI 启动入口；
  - 彻底修复免重启覆盖刷入模块退出时内核/管理器回收子进程组误杀 `fluxd`，导致充电曲线停止记录、WebUI 显示旧场次电量的问题
- **离线原厂 `.ko` 投票池静态审计门禁（`T37`）与逆向知识沉淀**：
  - 新增零依赖 ARM64 ELF64 投票审计工具 `scripts/audit_ko_voters.py` 并纳入 `T37` 自动化门禁（含损坏 ELF 负向 fail-closed 检验），自动校验 11 份原厂 `.ko`（5.15–6.12）的 `votable` 池与高频/低频 `*_VOTER` 覆盖一致性；
  - 归档 `PLK110` 暖区 FCL 死锁、5.10/5.15 Cross-DSO CFI 跳表对齐、Linux 5.4 ADSP 边界与 SVOOC 首帧握手时序等实证

## v4.0.6

- **修复 UFCS / PPS 电量阶梯残票导致高电量段限流卡死（`BATT_SOC_VOTER` 存在即主动改票同步）**：
  - 根治 UFCS / PPS 协议在插电前 4 秒防抖窗或热启用前已投出低频 `BATT_SOC_VOTER` 电量阶梯票（如 `2300 mA`）后，后续同电量段内原厂不再重投导致整条快充链路被锁死的问题；
  - 仅在当前活跃协议匹配、TAS 已产出有效目标电流且原厂该票已生效（`en=1`）时，保持 `en=1` 主动改值平滑跟随 `g_ufcs_tas_ma`（受硬件上限封顶，稳态零重复调用、变温动态跟踪），并自动回填原厂阶梯值供关闭 `rcur` 时贴合；
  - 过温、`stop_soc` / 软退出、关闭 `rcur`、停用或卸载时自动精准恢复原厂最新真实电量阶梯值，原厂主动关票时绝不强行重开
- **守护进程 `fluxd` 并发原子性、生命周期与诊断观测加固**：
  - 统一磁盘状态与缓存持久化为同目录 `.tmp.<pid>.<seq>` + `create_new` + `rename` 原子替换（排除 `/sys`、`/proc` 节点），消除后台守护与前台 CLI 并发写冲突及掉电半截文件风险；
  - 为 `netlink uevent` 补齐 RAII 自动释放守卫，`.ko` 加载失败排查复用零 `fork` 的 `SYS_syslog` 256KB 定长 `dmesg` 窗口；
  - 状态接口新增只读限流归因字段（`sv_lim_win` / `sv_lim_win_zh`，区分未充电待机、温控、高压刹车、外热降额与安全旁路）
- **爱发电自动验单与全链路工程门禁升级**：
  - 云端授权服务集成爱发电 OpenAPI 自动秒过验单、Webhook 防伪回调与买断 ¥5/单机配置；
  - 新增 `fluxd` `clippy -D warnings` 零告警门禁、通用 ELF64 `.ko` 元数据一致性校验、10 组实机脱敏轨迹回放 + 2RC 反事实仿真与 32 场景物理扰动测试（`T35` / `T36`），CI 升级 40 位上游内核精确 SHA 钉扎并写入 `.build_stamp`

## v4.0.5

- **WebUI 底部导航栏 60/120fps 流畅度重构**：
  - 移除胶囊按压/滑动期间的双层嵌套 `backdrop-filter`、10 节点 SVG 折射滤镜（`feDisplacementMap`）及首次按压同步 Canvas PNG 烘焙阻塞，底座固定单层模糊半径避免 Skia 模糊缓冲重建；
  - 消除动画循环逐帧修改 `--pill-rim-angle` / `--pill-glow-x/y` 导致的每帧重绘与遮罩重光栅化，导航胶囊全程走纯 GPU 合成器 `transform + opacity`；
  - 切页滑块重绘与多路 Shell 轮询错峰至导航弹簧主滑行之后，消除切页卡顿
- **WebUI 授权卡片拆分「当前套餐」与「本地续约期」**：
  - 设置页授权卡片新增双栏展示：独立显示真实套餐权益（如「买断版 (PRO) · 永久有效」或 30 天总试用期）与防盗刷本地短租续约期，不再将短租到期日误解为套餐到期；
  - `fluxd` 持久化 `entitlement_expire_ts` 并同步补全离线签导入对 `pro_blob` 与套餐期限的完整保留；
  - 授权通道全面切换至自有加速域名 `https://fluxoplus.us.ci`（自动迁移老设备旧 `workers.dev` 缓存）并移除设置页自定义服务器地址输入框
- **全链路安全与跨内核兼容性加固**：
  - 内核升级 Manifest v3（288B）代码签名与 3 处独立内联 `.text` 规范化 SHA-256 完整性校验（移除单一 helper 函数），兼容 ARM64 Erratum 843419 页尾 `ADRP` 改写与 Android GKI 6.1+ `PAC→SCS` 动态补丁；
  - 升级 RFC 8439 ChaCha20-Poly1305 AEAD 加密动态租赁载荷（`pro_blob` v2，随每次续签轮换密钥）、5 域业务消费与安全钳位，以及 `/api/time` 签名时间见证绑定；
  - 云端管理后台新增单设备专属租期控制、离线签自定义有效天数与纯离线模式开关，并重构移动端管理表格为响应式卡片视图

## v4.0.4

- **「解除温度保护」升级为高/低温区独立位掩码（`wfv=0..3`）与低温析锂二次确认**：
  - WebUI 原「温度保护」改名为「解除温度保护」（默认关闭），开启后默认仅勾选「高温区」；勾选「低温区」强制弹出析锂/鼓包风险二次确认弹窗（取消即回弹不下发），后台轮询不再覆盖弹窗态；
  - 内核仅在电芯严格 **> 0.0°C** 时放行低温区解限（零下结冰区硬禁放行），解耦真实壳温采集与低温伪装范围消除零度空洞，并为低温判满投票补齐电压天花板护栏防止满电后无法退快充
- **默认电芯保护红线调整为 52.0°C（壳温维持 55.0°C）**：全链路（内核 / Rust / Shell / WebUI）统一默认电芯保护温度并修补旧兜底值残留
- **液态玻璃底栏自动反色**：按视口比例居中裁剪采样壁纸底部亮度，浅色遇深壁纸 / 深色遇亮壁纸自动反转底栏文字与图标色调（同时兼容旧版 Android WebView 及关闭模糊时的不透明降级底栏）
- **离线授权便捷性增强**：云端用户自助页新增「导出离线签」入口，便于无外网设备直接配合模块离线导入使用
- **旧版 `.ko` 热升级与隐身加载加固**：
  - 修复覆盖升级未重启时陈旧 `.ko` 检测盲区，以及对旧版 `.ko` 下发 `wfv` 时的向后兼容降级（不再静默丢弃 `st_ctrl`）；
  - 隐身加载遇 LSM/SELinux 拒载时改为显式关闭隐身并在内存原地还原权限字节重试（零二次读盘 TOCTOU），自愈重载路径纳入 `ko_trying` 防卡米熔断
- **高频性能与内核/Rust 架构全面加固**：
  - `chg_rec --status` 电荷泵电流回退改用零 fork 的 `SYS_syslog` 64KB 尾窗直读（替代全量 `dmesg` 拉取），消除高频轮询内存与 CPU 抖动；
  - 无路径 `prctl` 通道新增快照 `seq` 防撕裂校验与 IPC 文件锁严格报错；
  - 内核优化 `tz_ret` 温区匹配缓存、`voocphy_entry` 早退跳过返回蹦床、线程级 CPA 重握手保护、先扫描后挂探针顺序及拔电稳态授权复核 60s 节流；
  - 完成 `tas.c` / `psy_monitor.c` / `status.rs` / `sys.rs` 模块化重构与 6.1+ kCFI 编译门禁补齐

## v4.0.3

- 内核 `hook_thermal` 豁免 `horae` 守护进程读取硬件 NTC（仅对 `thermal_core` 与内核线程保持防限流温区伪装），根治部分机型因壳温拟合模型存在负权重 `ap_ntc` 在贴散热器冷机时拟合壳温虚高误触高温断充的问题
- 快充控温与红线默认值升级：默认壳温保护红线调整为 **55°C**、电芯保护红线调整为 **51°C**，默认 TAS 控温温度源切换为**电芯温度**，并在 WebUI「充电控制」新增 `电池温度 / 壳温` 热切换开关（`st_ctrl`）
- 开启/部署/恢复及开机/热重载同步 Horae 自定义温控时，自动通过 `resetprop persist.sys.horae.enable 1`（自动检索 PATH 与 KSU / APatch / Magisk 路径并补发 `setprop`）强制恢复被第三方模块关停的 `horae` 服务
- Horae 温控小白开箱默认偏移：首次未部署自定义覆盖层时，基于当前实机合并后的原厂表预置 **温控阈值 `+5°C` / HAL 映射 `-2 档`**（严格锁定 `EMERGENCY` / `SHUTDOWN` 过热关机红线），打开温控开关即可一步生效；已有自定义配置绝不覆写

## v4.0.2

- AP-SVOOC 首帧 `ASK_CURRENT_LEVEL` 解锁与协议层确定性回落：根治高电量（50%~75%）或亮屏插电时 SVOOC 充电头首帧按低起步档（如 2.5A）锁死整轮会话电流的问题；启动期零硬编码自动解码 `tx_buff` / `ask_cmd` / `adapter_type` / `adjust_curr`（12/12 归档 V2 驱动 100% 命中）
- 内核态非阻塞无痛伪拔插（不依赖 `/proc/oplus-votable` 可写）：针对热启用或待机卸探针首拍漏掉首帧握手的会话，持续 12s 确认母线锁流后自动经 `VOOC_DISABLE:USER_VOTER` 触发一次软重握手并短窗无状态隔离 UFCS/PPS，完整覆盖只读 proc 机型
- 一加 15（`PLK110`）等 `ufcs_pr` 机型 UFCS 80%+ 掉 5V 与控流闭环修复：
  - `UFCS_CURR` / `PPS_CURR` 补齐 `PR_VOTER` / `PR_ADAPTER_LIMIT_VOTER` / `IOUT_CURR_VOTER` 同步覆写与影子撤票（硬件安全票永不触碰），并支持热启用进程上下文回填硬件上限 `g_ufcs_hw_cap_ma`；
  - `UFCS_DISABLE` / `UFCS_NOT_ALLOW` / `PPS_DISABLE` / `PPS_NOT_ALLOW` 受控门禁拦截提前判满票 `CHG_FULL_*`（动态兼容硅碳高压电芯 `FV_MAX=4610mV`，硬顶 `4650mV`）；
  - `puc2` 末档高压末段可逆 `+20mV/芯` 护栏（停用/旁路/拔电/卸载原子写回原值，原厂 `v_cut` 保持不变）；
  - `vguard` 消除 CV 空打死区（一步贴近实测电流并禁死区向上空探，支持无直采 `usb/current_now` 机型回退估算），且 `vbat >= v_cut - 35mV` 禁止 TAS 重入冷区快爬防反手猛拉顶穿 5V
- `diag` 新增独立 `svinit:` 遥测行（兼容既有 `status:`/`tas:`/`hw:` 契约）

## FluxOplus v4.0.1 更新日志

### 核心增强与修复
1. **无路径内核通信双通道（兼容隐藏环境模块）**：
   - 内核模块新增 0 新增 KMI 符号的 `security_task_prctl` 无路径通信通道，默认作为退路通道，当 `/sys/module/svooc_tune/parameters/*` 被隐藏模块屏蔽、缺失或路径传递异常时自动退回无路径通道；
   - 设置页新增「无路径内核通信」开关：开启后加载 `.ko` 时在已验签内存镜像清零 `__param` 权限，彻底不注册参数 sysfs 节点并全程走 `prctl` 通信（支持安全热重载）。
2. **授权同步彻底摆脱系统 `curl` 与 WebUI 联网限制**：
   - `chg_rec` 内置纯 Rust TLS 1.3 + Android `/dev/socket/dnsproxyd` 域名解析（兼容 BakaSU 关闭 WebUI 联网、精简 ROM 无 `curl` 及 Clash/Fake-IP 代理），同时保留系统 `curl`（补齐 `/odm/bin/curl`）与 WebView `fetch()` 多级兜底；
   - 设置页新增「离线导入」入口（配合管理后台「导出离线签」，仍受全局滚动租期续约约束）；「自助申请页 ↗」改为拉起系统浏览器打开并自动预填本机设备码。
3. **高通 ADSP UFCS PDO 死锁自愈与软重启热部署**：
   - 内核新增高通 ADSP `ufcs_power_ready` 死锁自愈探针（`pdo_hook`）；
   - 新增只读陈旧 `.ko` 检测与拔电安全热重载，增强软重启 / 临时 Root 自动合并热部署能力。

---

## v4.0

- 授权系统默认对接 Cloudflare Workers + D1 云端服务：新增公开自助申请页（首次试用自动通过、买断选支付宝/微信并校验订单号）、管理后台审核/免单直授/设备禁用与恢复
- 全链路反破解加固：`.ko` 完整性验签、原生内存加载（`init_module`/`finit_module`）与授权推票全部收口至 Rust `chg_rec --svooc-sync`；内核 `.ko` 接入构建时间戳下界、三路独立曲线派生门禁与全量密码学常量脱敏，彻底清除明文脚本 `fail-open`
- 快充适配增强：补齐 V1/V2 机型温区电压与充电曲线兼容、一加 13 等 6.6/6.12 机型加载保护，以及息屏 `HIDL_VOTER` 限流拦截与 TAS 控温斜率去噪优化
- 前端流畅度零视觉改动减负：壁纸模糊与饱和度改由离屏 Canvas 预烘焙、移除底栏 `backdrop-filter` 逐帧过渡动画、消除底栏与滑条拖拽强制同步回流、去重滑块触感子进程风暴与概览页并发重绘，并拆分 `horae.sh status_fast` 热轮询路径（实测提速约 3×，不动 Rust 常驻后台服务）
- WebUI「快充调度授权」新增云端服务器地址配置与一键恢复默认（默认直连 Cloudflare，配置持久化至 `/data/adb/fluxoplus/license.dat`）
- 归档已完成的历史阶段性规格文档至 `docs/archive/`

## v3.9.10

- PPS/UFCS 下 LIMIT_FCL_VOTER 对齐 SVOOC 高压限流标记，并补齐 34 项高频投票者中文映射
- 握手功率优先读取 ppschg_power 并结合设备树 target_vbus_mv 与 BASE_MAX 交叉校验档位，支持 5V 回落标记
- 充电记录新增满电/高压双规则尾充防拉扁停录，WebUI 新增跳空梯形 mAh 积分显示
- 一键诊断 diag_collect.sh 接入 chg_rec --dt-bench，只读采集 term_coeff、温区浮充表与 dec_cv_cc

## v3.9.9

1. 兼容 V1（`oplus_chg.ko`）/ V2（`oplus_chg_v2.ko`）双充电驱动共存自动判活与 VOOCPHY 数据流扫描增强，归档 PJA110 样本并纳入离线回归
2. 统一基于设备树 `oplus,batt_num` / `qcom,vbatt_num` 的单/双串联电芯识别，修复 1S2P 并联机型误判与 2S PPS 充电器电流反算腰斩问题，并引入负向缓存避免重复扫设备树
3. 新增 `stop_soc` 90 秒平滑软退出、中途掉充 5 秒 CPA 重握手兜底、可选功率上限 `max_pwr` 与 COSA 前台游戏自动暂停
4. 高电量停止加速 `stop_soc` 保持默认 80%、上限放宽至 90%，优化刚插电握手防抖期前端状态文案
5. 收紧 `/sys/module/svooc_tune`（含 `parameters/`）与 `/data/adb/horae_policy` 目录权限至 `0700`（状态/清单文件 `0600`），隔离非 root 用户态探测

## v3.9.7

1. 内核入口校验重构为 ARM64 排黑守卫，彻底修复 GKI 6.12+ 开启 Shadow Call Stack（`0xF800865E`）或 ftrace nop 导致探针误杀的问题
2. 优化加载器报错归因：当某档 `.ko` 已过 KMI 进入 init 但探针不兼容时立即中止轮询，不再被后续档位覆盖成假 CRC 不匹配
3. 修复温控阈值与壳温拟合页面未修改内容时部署按钮误亮未保存样式的问题
4. 借鉴 SukiSU Nova 升级液态玻璃导航栏与可拨动药丸（`circleMap` 光学折射、3D 定向高光棱边与径向触控光斑）
5. 优化云端 CI 构建速度（缓存内核准备头文件与 Cargo 依赖 + 多核并行，产物每次全量新鲜编译）

## v3.9.6

1. 修复开启 FAS 内存环日志时因 `debug_log=0` 导致周期决策日志未写入的问题，并将环形缓冲收敛至 16KB 节省内核静态内存
2. 一键诊断包新增自动打包最近 1 场充电记录（`current/chg_logs/`）
3. 修复液态玻璃导航胶囊按压/切换时发黑不透与回弹过猛问题
4. 修复前端充电调参变量声明遗漏及文档/测试同步

## v3.9.5

1. 内核充电算法模块化重构，引入 `chg_algo_ops` 插件接口与 Golden Master 黄金基线测试，并消除 GKI 5.15 跨 DSO CFI 慢路径符号依赖
2. 加固 PPS / UFCS 控流链路：修复 5.10/5.15 Kbuild C89 声明顺序，补齐 `BATT_TEMP_VOTER` 同步覆写与偏温安全窗拦截、15A 硬件上限采样、`puc2` 扫描放宽适配 PMA120（`0x448`）及 UFCS 上限兜底
3. 修复 `chg_rec` 从 `usb_type` 中精确解析方括号激活项，避免误判 PPS 协议
4. 修复 WebUI 温控阈值与壳温拟合页面间部署按钮未保存状态串扰问题
5. 云端 CI 默认将 Release 与 `update.json` 发布至公开仓库 `carvenliner/MyHorae`

## v3.9.4

- **UFCS / PPS 策略双挂与投票链全对称修复**：
  - `hook_puc.c` / `reverse.c` 新增 `puc_strategy`（V1，`curve_off=0x290`）与 `puc2_strategy`（V2，`curve_off=0x378`）独立双挂，解决单策略漏挂与同名静态符号冲突，同时保障双协议下实时提取 `v_cut` / `tail_ma` 与 FAS 调流
  - `hook_votable.c` 在 `UFCS_CURR` / `PPS_CURR` 中补齐 `BASE_MAX_VOTER` 只读单调硬件上限采样（修复 PPS 协议无 `ADAPTER_IMAX_VOTER`/`CABLE_MAX_VOTER` 时的上限感知盲区）
  - 对齐 SVOOC / PPS / UFCS 投票对称性（`CHG_FULL_WARM_VOTER` 偏温防早退受 `max_safe_temp` 门控、`COOL_DOWN_VOTER` 旁路、`CHG_FULL_VOTER` 真满电红线永不拦截），并解耦 `cgcl_ret` 与 `voocphy_kp_ok`
- **修复切换协议再切回原厂偶发锁死 5V DCP**：现代机型协议屏蔽改由 `cpa_req_pre` 无状态返回 `-EINVAL`（`regs[1]=0xff`），不再向 `Set_any` 投票表（`*_DISABLE` / `*_NOT_ALLOW`）反写脏票；无 CPA 探针老机型兜底时在未充电/拔电态亦不再拦截原厂 `en=0` 复位清票，切回原厂无需额外多拔插一次
- **PCC v2 只读遥测与 Soft-FCL 首拍加固**：新增只读 PCC 状态采样（旁路期保持刷新）、`diag` `abi=1` 契约与 WebUI 展示，补齐构建时间戳；Soft-FCL 补充悲观初始压升斜率与首拍限幅
- **新增「外热主动避让」热切换开关（`extg=0/1` / `FAS_EXT_GUARD`）**：默认开启；开启后检测到主板高负载或散热不良时主动锁定/降流避让（功率会略偏低），关闭后跳过 `EXT_HEAT_SOC`/`EXT_HEAT_ENV` 锁定并按目标温自由控流，同时始终保留主板红线硬保护（`ap_max_temp`、`ap_guard`、`3b` 缓冲）与稳压/高电量底线
- **离线质量门禁升级**：新增 `tests/host_c/` 零侵入宿主机 C 单元测试套件（36 项用例 + ASan/UBSan + `#pragma GCC poison` 拦截非 KMI 禁用符号）并作为 `T23` 接入 `tests/run_tests.sh`；归档 SVOOC / UFCS / PPS 三协议全链路逆向终审文档

## v3.9.3

- **取消 FAS 常规高保底限制**：移除温柔/均衡/激进三档 `1.2A / 1.8A / 2.2A` 常规保底，统一放开至 `0.5A` 不断充安全底线，单双电芯均交由三通道 PID 自由收敛；控温风格仅专注升降流增益、步长与冷却节奏，并同步更新 WebUI 说明
- **内核 6.1 无 FCL 机型适配 + 自研 500ms 同拍 Soft-FCL（根治 Ace 5 等 6.1 机型 60% 误触发 `CHG_FULL_VOTER` → FFC「禁止充电」）**：
  - 升级 `scan_voocphy_curv_once()` 按**由高往低**顺序扫描：优先扫描 `oplus_voocphy_vol_event_handle`（6.6+ 内联路径），未命中再回退扫描 `oplus_voocphy_request_fastchg_curv`（6.1 及老机型独立函数），并新增序言 `mov xRd, xRm` 寄存器别名追踪（解决 6.1 `mov x19, x0` 失配）
  - 新增 `scan_full_volt_in_insns()` 从 `oplus_voocphy_vol_event_handle` 动态提取 `chip->batt_volt`、`batt_temp_region` 与 `full_voltage[].{v_1time, v_ntime}`（支持标量回退与第三方魔改 `dtbo` 实时生效值）
  - 对无原厂 FCL 机型（`off_full < 0`）引入 **500ms 前瞻防超调 Soft-FCL（`soft_full_100`）**：400ms 原子防重入 + 升档实测 `dV/dI` 在线估算单档压升 `sfdv`（`dv_100`）与电压惯性前瞻，临近高压区对超 `cur_max` 上限施加一次性 5% 安全垫、撞 `v_1time - 10mV` 红区 1 拍直撤回 `cur_max`；若既无 `full_voltage` 也无曲线 `v_cut` 则严格 Fail-Closed 禁止放开 `cur_max`；`diag` `hw:` 新增 `sfull=/v1=/vn=/sfdv=` 可观测字段
- **诊断包增强**：`diag_collect.sh` 补充采集 `WIRED_CHARGING_DISABLE` / `WIRED_CHARGE_SUSPEND` / `CHG_DISABLE` votable 及 `curv_vbat|full_volt|ffc charge done|charging_disable|usbtemp` 关键内核日志
- **Horae 新机多项目复合键与 ODM 顶层字段兼容（适配 Find X9 Ultra / ColorOS 17 等机型）**：`app.js` 的 `buildTrueFactoryConfig()` 兼容 `"25022,25021"` 类多项目逗号复合工程键并自动合并 `horae_target.conf` 所有非项目键顶层字段（`specified_tempzone_info`、`config_version` 等）；新增 `syncTargetTopLevel()` 在载入与部署时自动补齐缺失的多路温区与 `tsensor_tempzone_info`，防止覆盖层退化为单电池温区
- **修复两处会话状态残留 Bug**：新增 `reset_ladder_cache()` 在拔电、`enable=0` 与 UFCS/PPS 协议切换时清零全部 8 个 `g_ladder_*` 原子量（根治 SVOOC 换插 UFCS/PPS 后闭环失效）；在 `psy_poll_fn()` 中带 `got_soc` 守卫直接维护 `sm_soc_latched` 3% 滞回锁存（消除 79%↔80% 边充边玩拉锯）
- **内核 6.12 / Clang 19 扫描器全兼容（实测 Find X9 Ultra / `6.12.69`）**：`reverse_voocphy.c` 与 `ko_probe.c` 补齐 64 位 `mov xRd, xRm`（`0xAA0003E0`）传递 `_printk` 格式串及 caller-saved `x0..x18` 清理，解决 6.12 `VOOCPHY_OK=0`；`scan_full_volt_in_insns()` 同步兼容 6.12 Clang 预加基址 `add xTmp, xChip, #off_fv1`，已在 6.1 / 6.6 / 6.12 三代原厂 `.ko` 离线全命中

## v3.9.2

- **全协议（SVOOC / UFCS / PPS）贴边零损防熔断稳压护栏（根治 70%~78% 高电量断崖掉回 5V）**：
  - 修复 SVOOC 曲线指针 `!(cptr & 7)` 8 字节对齐误杀（原厂温区表步长 `0x25c=604B`，奇数温区如 `normal` 为 4B 对齐，此前导致常温区全程 `cv=0`），改用双字段语义结构校验动态提取当前温区真实熔断电压 `v_cut` 与末档尾流底线 `tail_ma`
  - 扩展至 UFCS / PPS：`scan_puc_get_data()` 动态定位 `puc_curve_off`（兼容 V1/V2 策略）并修复 `puc2` 描述符表扫描被相邻 `set_process_data (desc+0x40)` 覆盖误挂的历史缺陷，`puc_ret()` 同步提取当前温区 `v_cut` 与 `tail_ma` 并接入同一套稳压护栏；无真实曲线时 fail-open，绝不回退偏低静态 `FV_MAX`
  - 极窄零损缓冲带：`< v_cut - 10mV` 零干预（低中电量 0W 损失），`[-10..-5mV]` 锁升不降，`[-4..-1mV]` 微降 `-100mA`，`>= v_cut` 立即 `-200mA` 并自动放宽尾流至 `tail_ma`；仅在 `vbat >= v_cut - 15mV` 临界区启用 `1s` 自适应采样与独立 `1s` 快路径退档（不扰动 2s 温控环），稳赢原厂 6 拍（3s）熔断窗口；`diag` `hw:` 新增 `vcut=/tail=/vg=` 可观测字段
- **修复高电量 `dev_cap_ma` 塌陷与 `vp_votes` 显示偏差**：`scale_pct` / `ext_lock_ma` / `cap_floor` 改以本机额定能力 `dev_cap_ma` 为锚避免高电量 `full_lim` 拉低阻尼；WebUI 与 `chg_rec --status` 在 FAS 接管阶梯生效时正确回报覆写后生效值 `ours=`

## v3.9.1

- **FAS 向下兼容无量纲化（50%~100%）**：以 `6000mA` 为基准对 33W/45W 小功率机按比例收敛增益防过猛，65W~240W 大功率机封顶 `100%` 保持平稳阻尼（消除高功率机型增益放大引起的 `2200 ↔ 3200mA` 锯齿）；冷区拉升改用本机 `max_rise_cold`（近 `v_full` 自动回落 `200mA` 防过压）
- **主板红线逼近保护让位（边充边玩功率回归）**：常规边充边玩严守用户设定目标温，不再提前 `-0.8°C` 扣减目标温误砍功率；仅当主板温度真正逼近硬红线（`ap_ceil - 4°C`）时才温和让位 `-0.3 ~ -0.6°C`，退出高负载降温时 2 倍速回收
- **修复 `fas_ieq_ma` 隐性死锁 + 内核 `tz_entry` O(1) 缓存**：打破 `(目标-1.5°C, 目标]` 斜率归零死锁、降温提前解冻 18s 冻结期、剧烈超调提速至 `10% / 8s` 下修；`tz_entry()` 引入 128 槽无锁 O(1) 负向指针缓存直接跳过无关温区 kretprobe 返回开销；彻底移除存在 OVP 风险的「脱离高压限流」开关
- **Rust `chg_rec` 零唤醒休眠与零 fork 快路径**：拔电 2 分钟宽限期后进入 `poll(-1)` 零唤醒休眠，过滤放电态电池 uevent 噪声，充电期采用 `ConfCache` mtime 门控与常驻写入句柄；内置 `--status`（~70ms）、`--rec-list`（~60ms）、`--zones`（~150ms）Rust 快路径，并支持充电记录 `rec_read` 增量尾追与传感器 2.5s 轻量轮询
- **WebUI 120Hz 流畅度与极简状态交互**：默认切换为 **MD4 (Material Expressive)** 主题，液态玻璃取消滚动卡片 `backdrop-filter` 模糊并启用 720px 壁纸缩放缓存，底栏升级为 SukiSU Nova 风格无色透明光学折射透镜 + 120Hz 弹簧物理动效；充电记录页重构为 Scene 风格细腻方格分图 + 高信息密度遥测；精简全站冗余文字提示，移除冗余 `dmesg` 日志开关（保留 `fas_log`）；Horae（校验官方进程 PID + 开关）、实时充电（充/待机/关）与充电记录统一采用绿/黄/红三态极简状态圆点，Horae 顶部第 3 格新增实时 **HAL 级别** 展示

## v3.9

- 内核模块 `svooc_tune.ko` 抗锯齿闭环重构：0.01°C 定点 EMA 滤波、亚 100mA 积分吐步、连续自适应前瞻、6% 温和重校准、逼近区平衡点软收敛与 6s/10s 分级反转冷却
- 修复中途开关 ko 异常退回 5V：统一 3 拍（4~6s）真静默旁路防抖、5s `FAS_WARMUP_NS` 纯观测零覆写、充电中途关闭仅置旁路透传待拔电后再拆探针
- 强化 AP 温区保护与可观测性：`diag` 新增 `ap_tz`/`ap_sp`/`ap_st`/`tz_sp`，`fas_log` 记录 `AP_TZ_LOCK`/`AP_OVER_CEIL_BYPASS`，`tz_ret` 超限即时旁路消除 0~2s 监督窗口，已锁定温区 `STALE`(>15s) 纳入超时旁路
- 完整修复内核代码审计项 #1-#8（`g_vp_inflight` 卸载复位、温控降流优先权、动态变比换算、原厂基准保底、AP 温区锁同步等）
- 加固 `chg_rec` 与脚本生命周期：独立常驻 `chg_rec.lock` 原子 `flock`、优雅退出 flush、全链路 `/proc/<pid>/cmdline` 防误杀、`uninstall.sh` 无清单防误删与诊断包补齐守护进程状态
- 修复 WebUI 前端交互与生命周期：自定义确认弹窗替代全部原生 `confirm()`、充电记录自动切换/显示项持久化/前台 5s 静默轮询、`visibilitychange` 切后台停轮询、系统设置页状态与日志开关解耦防回弹
- 全量同步算法说明、适配指南（含 8 维真机验收表）、测试套件（20 项离线测试 + `cargo test`）与源码说明文档

## 3.7.3

- Merge pull request #6 from carvenliner/feat/split-ko-novfs (157a9f9)
- refactor(diag): 诊断大文件与适配文件改为独立提取进压缩包，精简 .log 正文 (554e223)
- fix(diag): 修复 status 18 字段导致 diag_collect.sh 算术解析崩溃 (5e4c9c1)
- ci: 升级 Actions 至 Node 24 版本（checkout@v7、upload-artifact@v7、download-artifact@v8） (345dab6)
- chore(merge): 合入 origin/main 同步 v3.7.2 元数据并解决冲突 (ee76973)
- docs: 同步 AGENTS/changelog/KO_ADAPTATION/源码说明（修正 KBUILD_MODPOST_WARN、补充日志与新机适配采集说明） (951bea2)
- feat(diag): 补齐新机适配采集项（原厂 KO KMI CRC/ko_probe、kallsyms 符号、修复 tools/ko 路径） (b2860c3)
- fix(log): 修复 fas_log 头部半行裁剪与 raw_spinlock，修复 WebUI 诊断导出丢 stdout 与打包兜底 (c629993)
