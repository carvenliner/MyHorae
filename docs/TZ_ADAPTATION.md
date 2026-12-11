# 温区适配指南（TZ_MAP）

不同 SoC 平台（高通 SM8475 / SM8550 / SM8650 / SM8750、联发科 MT6895 / MT6989 / MT6991 等）的主板/AP 温区名称各不相同。如果你希望自己的机型获得更精准的 AP 过热预判保护，可以按本指南提取温区信息并提交适配。

## 1. 提取本机温区列表

方法一：在 WebUI「系统设置 → 终端输出与加密自检」点击 **「一键诊断并导出 `.log`」**，打开日志中的 `all thermal zones` 小节即可看到全部温区及当前命中状态（`[MATCHED]` / `[not-in-map]`）。

方法二：在 root 终端直接执行：
```sh
for z in /sys/class/thermal/thermal_zone*; do
  [ -r "$z/type" ] && printf '%-18s type=%-24s temp=%s
' "$(basename "$z")" "$(cat "$z/type" 2>/dev/null)" "$(cat "$z/temp" 2>/dev/null)"
done
```

## 2. `TZ_MAP` 格式说明

默认配置位于 `/data/adb/horae_policy/svooc_tune.conf` 中的 `TZ_MAP` 字段，格式为逗号分隔的 `温区名:优先级:spoof标记`：

```text
ap_ntc:5:1,sys-therm-0:4:1,quiet-therm:4:1,xo-therm:4:1,board_temp:4:1,pm7550ba_tz:3:1,pm8550b_tz:3:1,pm8550_tz:3:1,pmk8550_tz:3:1,soc_max:2:0,mtktscpu:2:0
```

- **优先级（1~5）**：数字越大优先级越高。
  - `5`：主板/AP 专用热敏电阻（如 `ap_ntc`）
  - `4`：机身/主板附近 NTC（如 `sys-therm-0`、`quiet-therm`、`xo-therm`、`board_temp`）
  - `3`：充电/PMIC 温区（如 `pm8550b_tz`）
  - `2`：SoC 结温兜底（如 `soc_max`、`mtktscpu`）
- **spoof 标记（`0` 或 `1`）**：
  - 仅已验证与充电温控联动且不会影响系统正常保护的主板 NTC 设为 `1`。
  - **新增未验证温区请一律保持 `0`**，切勿把电池温度、CPU/GPU 结温或虚温（`vtskin*`、`shell_*`）设为 `1`。

## 3. 提交温区适配 PR / Issue

提交时请附带以下信息：
1. **机型与平台**：如 `OPPO Find X8 (PKB110 / MT6991)`
2. **完整温区列表**：上方命令输出或诊断日志中的 `all thermal zones` 段落
3. **重负载 / 快充时的温区读数变化**：便于区分真实主板 NTC 与空值（`-27400` / `-4000`）或固定假值温区
