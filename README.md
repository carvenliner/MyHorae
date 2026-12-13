# Horae温控策略自定义 (MyHorae)

面向 **OPPO / OnePlus / Realme** 机型的 **KernelSU / SukiSU / Magisk / APatch** 温控策略与有线快充调控 WebUI 模块。

> **仓库说明**：本仓库为开源前端、Shell 运行时脚本、温区适配文档及正式版 Release 发布仓库；内核模块（`svooc_tune.ko`）与底层二进制工具源码在私有仓库独立维护，所有成品模块包均在 [Releases](https://github.com/carvenliner/MyHorae/releases) 统一发布并支持管理器 `updateJson` 在线更新。

## 核心功能

- **Horae 温控策略与壳温拟合**：支持按档位增删、上下限/回落差联动、HAL 严重等级映射与实时 HAL 级别展示，以及壳温拟合系数 2.5s 低功耗精细调校。
- **有线快充调控与闭环控温**：支持 SVOOC / PPS / UFCS 跨机型无量纲 FAS 闭环控温、AP 负载自适应热预算让位、亮屏/智能慢充软限流解除与协议筛选。
- **Scene 风格低功耗充电记录**：内置拔电零唤醒充电记录守护进程与高信息密度三联方格分图/综合叠加图，支持 `+Wh` 能量积分、FAS 限流瓶颈占比与增量尾追刷新。
- **现代化 120Hz 双主题 WebUI**：默认 **MD4 (Material Expressive)** 并支持实时切换 **液态玻璃**（SukiSU Nova 风格无色透明光学折射底栏）、莫奈动态取色、720px 壁纸缓存、绿/黄/红三态极简状态圆点与 `/internal/insets.css` 沉浸式状态栏。
- **一键诊断与全局备份**：内置完整诊断包导出与一键备份/还原，卸载模块自动还原原厂配置。

## 安装与更新

1. 前往 [Releases](https://github.com/carvenliner/MyHorae/releases) 下载最新 `Horae_Policy_v*.zip`。
2. 在 **KernelSU / SukiSU / Magisk / APatch** 中刷入并**重启设备**。
3. 在管理器中打开本模块的 **WebUI** 即可使用（后续支持通过模块内置 `updateJson` 直接在线更新）。

## 参与温区适配与前端开源贡献

- **新机型温区适配（`TZ_MAP`）**：请阅读 [docs/TZ_ADAPTATION.md](docs/TZ_ADAPTATION.md)，按指南提取你机型的 `/sys/class/thermal/thermal_zone*` 列表并提交 Issue 或 PR。
- **前端与 Shell 改进**：本仓库 `horae_policy/webroot/` 与 `horae_policy/*.sh` 完全开源，欢迎直接提 PR 改进 WebUI 交互、主题样式或 Shell 兼容性。

## 仓库目录结构

```text
MyHorae/
├── README.md                  # 项目说明
├── update.json                # 管理器在线更新元数据
├── changelog.md               # 版本更新日志
├── docs/
│   └── TZ_ADAPTATION.md       # 新机型温区（TZ_MAP）适配指南
└── horae_policy/
    ├── META-INF/              # 模块刷入脚本
    ├── module.prop            # 模块元数据
    ├── customize.sh           # 安装脚本
    ├── service.sh             # 开机守护与热插拔调度
    ├── uninstall.sh           # 卸载还原脚本
    └── webroot/
        ├── index.html         # WebUI 页面结构
        ├── assets/            # styles.css（液态玻璃 / MD4 双主题）与 app.js
        ├── horae.sh           # Horae 配置读写与备份脚本
        ├── chg_ctl.sh         # 快充调控入口
        ├── diag_collect.sh    # 一键诊断打包脚本
        └── features/          # 快充/状态/MTK 功能模块脚本
```
