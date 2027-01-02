# FluxOplus Kernel Actuator Module (`fluxoplus_ko_src`)

本目录是 **FluxOplus (`v5-hybrid`)** 的极简开源 Linux 内核执行器模块（`fluxoplus.ko`），遵循 **GNU General Public License v2.0 only (`GPL-2.0-only`)** 协议开源（完整许可正文见同目录 [`COPYING`](./COPYING) 与 [`LICENSE`](./LICENSE)）。

## 极简数据驱动架构（5 个核心 `.c` 文件）

- **`flux_guard.c`**：L0 物理安全红线（电芯 52°C / 壳温 55°C / AP 78°C）、6 秒用户态 Watchdog（失联自动 passthrough 退回原厂）、250ms 高压贴边急退与 400ms 通用 `dV/dI` Soft-FCL 护栏。
- **`flux_vote.c`**：通用数据驱动投票过滤执行器与可逆影子恢复（零业务投票器硬编码名单，所有规则表由用户态经标准 `sysfs` 参数下发），并包含 V1 ADSP 安全隔离。
- **`flux_patch.c`**：受限有界瞬态槽位执行器（`entry` 保存+改写 → `ret` 无条件还原），所有结构体偏移均由用户态下发纯整数。
- **`flux_therm.c`**：通用内核态热传感采集与 `!current->mm` 区间钳位（用户态始终读取真实物理温度）。
- **`flux_main.c`**：标准 `0600`/`0400` `sysfs` 参数节点（`enable` / `cfg` / `diag` / `tas_log`）与拔电自动摘除探针生命周期管理。

## 编译示例（Out-of-Tree GKI / Android Kernel）

```sh
make -C "$KOUT" M="$PWD" ARCH=arm64 LLVM=1 modules
```

## 许可与架构边界说明

- 本目录全部源码与编译产出的 `fluxoplus.ko` 均受 `GPL-2.0-only` 约束（完整条款见 [`COPYING`](./COPYING)）。
- 通过标准 Linux `sysfs` 参数接口与本模块通信的独立用户态程序（守护进程、规则编译器、控制大脑与 WebUI）属于独立作品，不受本模块 GPL-2.0 传染。
