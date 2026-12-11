#!/system/bin/sh
# Feature module: svooc_tune kernel module loader, safe config parser, and apply/reload handlers
# Sourced by chg_ctl.sh (expects MODDIR, SVOOC_KO, SVOOC_CONF, SVOOC_PARAM, _KVER, _PSZ).

SVOOC_STATE_DIR="${SVOOC_STATE_DIR:-/data/adb/horae_policy}"
SVOOC_INSMOD_BIN="${SVOOC_INSMOD_BIN:-insmod}"

# HIDE_PROBE_MODE: 隐藏探进模式，无论 conf/前端传何值都强制 FAS (ctrl_mode=1)。
# 想恢复探进模式：仅需把本行默认值从 1 改为 0（三处钳制共用此变量），
# 并按 HIDE_PROBE_MODE 标记恢复 index.html / app.js 的 UI。
HIDE_PROBE_MODE="${HIDE_PROBE_MODE:-1}"

# 加载时一次性配置（cfg_tz_map + FAS 阈值）：由 insmod 传参，模块 init 解析一次，之后只读。
# 默认表与内核内置一致；前端不暴露这些键，apply 重写 conf 时会保留用户手改值。
SVOOC_TZ_MAP_DEFAULT='ap_ntc:5:1,sys-therm-0:4:1,quiet-therm:4:1,xo-therm:4:1,board_temp:4:1,pm7550ba_tz:3:1,pm8550b_tz:3:1,pm8550_tz:3:1,pmk8550_tz:3:1,soc_max:2:0,mtktscpu:2:0'
SVOOC_FAS_AP_GUARD_DELTA_DEFAULT=100
SVOOC_FAS_AP_GUARD_ABS_DEFAULT=520
SVOOC_FAS_AP_GUARD_SLOPE_DEFAULT=6
SVOOC_FAS_COLD_DELTA_DEFAULT=20
SVOOC_FAS_SPOOF_TARGET_DEFAULT=350
SVOOC_FAS_WIN_GAP_S_DEFAULT=30
SVOOC_FAS_LOG_EN_DEFAULT=0

# 构造加载时配置参数（cfg_tz_map + FAS 阈值 + 日志开关），仅由 insmod 走 module_param 传入。
# 各值经白名单校验，无空格/特殊字符；用单个字符串展开为多个 argv（不用 set -- 以免污染位置参数）。
svooc_boot_conf_args() {
    SVOOC_BOOT_ARGS="cfg=tz_map=${TZ_MAP:-$SVOOC_TZ_MAP_DEFAULT};ap_d=${FAS_AP_GUARD_DELTA:-$SVOOC_FAS_AP_GUARD_DELTA_DEFAULT};ap_abs=${FAS_AP_GUARD_ABS:-$SVOOC_FAS_AP_GUARD_ABS_DEFAULT};ap_s=${FAS_AP_GUARD_SLOPE:-$SVOOC_FAS_AP_GUARD_SLOPE_DEFAULT};cold_d=${FAS_COLD_DELTA:-$SVOOC_FAS_COLD_DELTA_DEFAULT};spoof_t=${FAS_SPOOF_TARGET:-$SVOOC_FAS_SPOOF_TARGET_DEFAULT};win_gap=${FAS_WIN_GAP_S:-$SVOOC_FAS_WIN_GAP_S_DEFAULT};log_en=${FAS_LOG_EN:-$SVOOC_FAS_LOG_EN_DEFAULT}"
}

# 把 insmod 失败翻译成可操作的原因（区分 CRC / 未知符号 / 保护符号 / vermagic / 页大小）
svooc_classify_insmod_err() {
    _cand_p="$1"
    _stderr="$2"
    SVOOC_LAST_ERR=""
    _dm=$(dmesg 2>/dev/null | grep -i "svooc_tune" | tail -n 8)
    case "$_dm" in
        *"disagrees about version of symbol module_layout"*)
            SVOOC_LAST_ERR="module_layout CRC 不符（内核代际/KMI 档选错，本机=$(uname -r)）" ;;
        *"Protected symbol:"*|*"Unknown symbol"*)
            _unk=$(printf '%s' "$_dm" | sed -n 's/.*Unknown symbol \([^ ]*\).*/\1/p' | sort -u | tr '\n' ' ')
            _prot=$(printf '%s' "$_dm" | sed -n 's/.*Protected symbol: \([^ ]*\).*/\1/p' | sort -u | tr '\n' ' ')
            SVOOC_LAST_ERR="非 KMI 符号不可用（未导出: ${_unk:-无} / 受保护: ${_prot:-无}），需改源码而非换档" ;;
        *"version magic"*)
            SVOOC_LAST_ERR="vermagic 不匹配（ko=$(grep -a -o -m1 'vermagic=[^ ]*' "$_cand_p" 2>/dev/null | head -n 1) / 本机=$(uname -r)）" ;;
        *"disagrees about version of symbol"*)
            SVOOC_LAST_ERR="符号 CRC 不符（页大小或内核树不匹配），见 dmesg" ;;
    esac
    if [ -z "$SVOOC_LAST_ERR" ]; then
        case "$_stderr" in
            *"Exec format error"*|*"invalid module format"*) SVOOC_LAST_ERR="镜像格式不符（常见于 4K/16K 页大小选错）" ;;
            *"Permission denied"*) SVOOC_LAST_ERR="内核拒绝加载（保护符号/签名/权限）" ;;
            *"File exists"*) SVOOC_LAST_ERR="模块已处于加载状态" ;;
            "") SVOOC_LAST_ERR="未知失败（insmod 无输出，请查 dmesg）" ;;
            *) SVOOC_LAST_ERR=$(printf '%s' "$_stderr" | tr '\n' ' ' | cut -c1-120) ;;
        esac
    fi
}

svooc_try_one() {
    _cand="$1"
    [ -f "$_cand" ] || return 1
    # ko_good / ko_bad 绑定 sha256：同名文件被替换后不会误用旧缓存
    _sha=$(sha256sum "$_cand" 2>/dev/null | awk '{print $1}')
    [ -n "$_sha" ] || _sha="nosha"
    _key="${_KFULL}|${_cand}|${_sha}"
    if [ -f "$_BAD_FILE" ]; then
        if grep -qxF "$_key" "$_BAD_FILE" 2>/dev/null || grep -qxF "${_KFULL}|${_cand}" "$_BAD_FILE" 2>/dev/null; then
            return 1
        fi
    fi
    printf '%s\n' "$_key" > "$_TRY_FILE" 2>/dev/null
    sync 2>/dev/null || true
    # 加载时一次性传参：配置参数作为 insmod argv，模块 init 解析一次。
    # 用未加引号的 $SVOOC_BOOT_ARGS 展开为多个 argv（各值已做白名单校验，无空格/特殊字符）。
    # shellcheck disable=SC2086
    _err=$("$SVOOC_INSMOD_BIN" "$_cand" $SVOOC_BOOT_ARGS 2>&1)
    _rc=$?
    rm -f "$_TRY_FILE" 2>/dev/null
    if [ "$_rc" -eq 0 ]; then
        printf '%s\n' "$_key" > "$_GOOD_FILE" 2>/dev/null
        rm -f "$SVOOC_STATE_DIR/ko_last_err" 2>/dev/null
        SVOOC_LAST_ERR=""
        return 0
    fi
    svooc_classify_insmod_err "$_cand" "$_err"
    printf '%s\n' "$SVOOC_LAST_ERR" > "$SVOOC_STATE_DIR/ko_last_err" 2>/dev/null
    return 1
}

svooc_insmod_auto() {
    mkdir -p "$SVOOC_STATE_DIR" 2>/dev/null
    svooc_boot_conf_args
    _KFULL="${_KFULL_OVERRIDE:-$(uname -r 2>/dev/null || echo unknown)}"
    _TRY_FILE="$SVOOC_STATE_DIR/ko_trying"
    _BAD_FILE="$SVOOC_STATE_DIR/ko_bad.list"
    _GOOD_FILE="$SVOOC_STATE_DIR/ko_good"
    _MANIFEST="$SVOOC_STATE_DIR/ko_manifest.conf"

    # 预检清单门禁：OTA 升级驱动变更时自动重算；未通过安全匹配校验则拒绝加载 .ko
    if [ -f "$_MANIFEST" ]; then
        _m_blocked=$(sed -n 's/^KO_BLOCKED=//p' "$_MANIFEST" 2>/dev/null | head -n 1 | tr -d '\r')
        _m_path=$(sed -n 's/^KO_PATH=//p' "$_MANIFEST" 2>/dev/null | head -n 1 | tr -d '\r')
        _m_sha=$(sed -n 's/^KO_SHA256=//p' "$_MANIFEST" 2>/dev/null | head -n 1 | tr -d '\r')
        if [ -n "$_m_path" ] && [ -r "$_m_path" ] && [ -x "$MODDIR/tools/ko_probe" ]; then
            _cur_sha=$(sha256sum "$_m_path" 2>/dev/null | awk '{print $1}')
            if [ -n "$_cur_sha" ] && [ "$_cur_sha" != "$_m_sha" ]; then
                _p_out=$("$MODDIR/tools/ko_probe" "$_m_path" 2>&1)
                _p_rc=$?
                {
                    printf '%s\n' "$_p_out"
                    printf 'KO_SHA256=%s\n' "$_cur_sha"
                    printf 'KO_BLOCKED=%d\n' "$([ "$_p_rc" -eq 0 ] && echo 0 || echo 1)"
                } > "$_MANIFEST" 2>/dev/null
                _m_blocked=$([ "$_p_rc" -eq 0 ] && echo 0 || echo 1)
            fi
        fi
        if [ "$_m_blocked" = "1" ]; then
            return 1
        fi
    fi

    # 防卡米熔断：若上次 insmod 触发内核重启导致 ko_trying 残留，永久拉黑该 .ko（绑定当前内核版本）
    if [ -f "$_TRY_FILE" ]; then
        _prev_try=$(head -n 1 "$_TRY_FILE" 2>/dev/null | tr -d '\r\n')
        if [ -n "$_prev_try" ]; then
            touch "$_BAD_FILE" 2>/dev/null
            grep -qxF "$_prev_try" "$_BAD_FILE" 2>/dev/null || printf '%s\n' "$_prev_try" >> "$_BAD_FILE"
        fi
        rm -f "$_TRY_FILE" 2>/dev/null
    fi

    # 1. 优先加载当前内核已验证成功的缓存 .ko
    if [ -f "$_GOOD_FILE" ]; then
        _good_line=$(head -n 1 "$_GOOD_FILE" 2>/dev/null | tr -d '\r\n')
        case "$_good_line" in
            "${_KFULL}|"*)
                _good_ko=$(printf '%s' "${_good_line#*|}" | cut -d'|' -f1)
                svooc_try_one "$_good_ko" && return 0
                ;;
        esac
    fi

    # 2. 尝试首选默认 .ko
    svooc_try_one "$SVOOC_KO" && return 0

    # 3. 按相同内核大版本与页大小遍历其余变体（如 -kmi1 / -kmi3；自动跳过已拉黑项）
    if [ -n "$_KVER" ] && [ -d "$MODDIR/tools/ko" ]; then
        if [ "$_PSZ" = "16384" ]; then
            for _cand in "$MODDIR/tools/ko/${_KVER}-16k"-*/svooc_tune.ko; do
                [ -f "$_cand" ] || continue
                [ "$_cand" = "$SVOOC_KO" ] && continue
                svooc_try_one "$_cand" && return 0
            done
        else
            for _cand in "$MODDIR/tools/ko/${_KVER}"-*/svooc_tune.ko; do
                [ -f "$_cand" ] || continue
                case "$_cand" in
                    */"${_KVER}-16k"/svooc_tune.ko|*/"${_KVER}-16k"-*/svooc_tune.ko) continue ;;
                esac
                [ "$_cand" = "$SVOOC_KO" ] && continue
                svooc_try_one "$_cand" && return 0
            done
        fi
    fi
    return 1
}

# 安全纯数据解析 svooc_tune.conf（绝不 source / eval，仅白名单键与格式校验）
load_svooc_conf() {
    [ -f "$SVOOC_CONF" ] || return 0
    while IFS= read -r _line || [ -n "$_line" ]; do
        _line=$(printf '%s' "$_line" | tr -d '\r')
        case "$_line" in
            ""|\#*) continue ;;
            *=*) ;;
            *) continue ;;
        esac
        _k="${_line%%=*}"
        _v="${_line#*=}"
        case "$_v" in
            \"*\") _v="${_v#\"}"; _v="${_v%\"}" ;;
            \'*\') _v="${_v#\'}"; _v="${_v%\'}" ;;
        esac
        case "$_k" in
            ENABLE)        case "$_v" in 0|1) ENABLE="$_v" ;; esac ;;
            BYPASS_LED)    case "$_v" in 0|1) BYPASS_LED="$_v" ;; esac ;;
            BYPASS_SMART)  case "$_v" in 0|1) BYPASS_SMART="$_v" ;; esac ;;
            BYPASS_FULL)   case "$_v" in 0|1) BYPASS_FULL="$_v" ;; esac ;;
            DEBUG_LOG)     case "$_v" in 0|1) DEBUG_LOG="$_v" ;; esac ;;
            CFG_STEPS)     case "$_v" in ""|*[!0-9:,]*) ;; *) CFG_STEPS="$_v" ;; esac ;;
            CFG_CURVE)     case "$_v" in ""|*[!0-9:,]*) ;; *) CFG_CURVE="$_v" ;; esac ;;
            CFG_PUC_CURVE) case "$_v" in ""|*[!0-9:,]*) ;; *) CFG_PUC_CURVE="$_v" ;; esac ;;
            PROBE_HOLD_S)  case "$_v" in ""|*[!0-9]*) ;; *) PROBE_HOLD_S="$_v" ;; esac ;;
            HYST_TEMP)     case "$_v" in ""|*[!0-9]*) ;; *) HYST_TEMP="$_v" ;; esac ;;
            MAX_SLOPE)     case "$_v" in ""|*[!0-9]*) ;; *) MAX_SLOPE="$_v" ;; esac ;;
            MAX_SAFE_TEMP) case "$_v" in ""|*[!0-9]*) ;; *) MAX_SAFE_TEMP="$_v" ;; esac ;;
            BATT_MAX_TEMP) case "$_v" in ""|*[!0-9]*) ;; *) BATT_MAX_TEMP="$_v" ;; esac ;;
            COOL_HYST)     case "$_v" in ""|*[!0-9]*) ;; *) COOL_HYST="$_v" ;; esac ;;
            STOP_SOC)      case "$_v" in ""|*[!0-9]*) ;; *) STOP_SOC="$_v" ;; esac ;;
            AP_MAX_TEMP)   case "$_v" in ""|*[!0-9]*) ;; *) AP_MAX_TEMP="$_v" ;; esac ;;
            CTRL_MODE)     case "$_v" in 0|1) CTRL_MODE="$_v" ;; esac ;;
            TARGET_TEMP)   case "$_v" in ""|*[!0-9]*) ;; *) TARGET_TEMP="$_v" ;; esac ;;
            PID_PROFILE)   case "$_v" in 0|1|2) PID_PROFILE="$_v" ;; esac ;;
            PROTO_MODE)    case "$_v" in 0|1|2|3|4) PROTO_MODE="$_v" ;; esac ;;
            # 加载时配置：温区白名单，仅允许 [A-Za-z0-9_:,.-]，限长 300 防溢出内核 384 buffer
            TZ_MAP)
                case "$_v" in
                    *[!A-Za-z0-9_:,.-]*) ;;
                    *) [ ${#_v} -le 300 ] && TZ_MAP="$_v" ;;
                esac
                ;;
            FAS_AP_GUARD_DELTA) case "$_v" in ""|*[!0-9]*) ;; *) FAS_AP_GUARD_DELTA="$_v" ;; esac ;;
            FAS_AP_GUARD_ABS)   case "$_v" in ""|*[!0-9]*) ;; *) FAS_AP_GUARD_ABS="$_v" ;; esac ;;
            FAS_AP_GUARD_SLOPE) case "$_v" in ""|*[!0-9]*) ;; *) FAS_AP_GUARD_SLOPE="$_v" ;; esac ;;
            FAS_COLD_DELTA)     case "$_v" in ""|*[!0-9]*) ;; *) FAS_COLD_DELTA="$_v" ;; esac ;;
            FAS_SPOOF_TARGET)   case "$_v" in ""|*[!0-9]*) ;; *) FAS_SPOOF_TARGET="$_v" ;; esac ;;
            FAS_WIN_GAP_S)      case "$_v" in ""|*[!0-9]*) ;; *) FAS_WIN_GAP_S="$_v" ;; esac ;;
            FAS_LOG_EN)         case "$_v" in 0|1) FAS_LOG_EN="$_v" ;; esac ;;
            RELAX_CUR_MAX)      case "$_v" in 0|1) RELAX_CUR_MAX="$_v" ;; esac ;;
            BOOST_PCT)          case "$_v" in ""|*[!0-9]*) ;; *) BOOST_PCT="$_v" ;; esac ;;
            BOOST_MAX_A)        case "$_v" in ""|*[!0-9]*) ;; *) BOOST_MAX_A="$_v" ;; esac ;;
        esac
    done < "$SVOOC_CONF"
}

# 从普通充电曲线文件提取指定协议的 temp01:ma:hyst01 点阵（按温度严格升序，最多 24 点）
svooc_extract_curve_proto() {
    _cfile="$1"
    _proto="$2"
    [ -r "$_cfile" ] || return 0
    awk -v proto="$_proto" '
        BEGIN { in_blk = 0; n = 0; last_t = -9999; start_tag = proto "_THERMAL_CONTROL_START"; end_tag = proto "_THERMAL_CONTROL_END" }
        {
            gsub(/\r/, "")
            if ($0 == start_tag) { in_blk = 1; next }
            if ($0 == end_tag)   { in_blk = 0; exit }
            if (!in_blk) next
            if ($0 ~ /^[[:space:]]*$/ || $0 ~ /^[[:space:]]*#/) next
            cnt = split($0, a, ",")
            if (cnt < 2) next
            t = int(a[1] + 0)
            ma = int(a[2] + 0)
            h = (cnt >= 3) ? int(a[3] + 0) : 4
            if (t < 200 || t > 600 || ma < 500 || ma > 12000) next
            if (h < 0) h = 0
            if (h > 50) h = 50
            if (t <= last_t) next
            if (n >= 24) next
            item = t ":" ma ":" h
            next_len = length(out) + (out != "" ? 1 : 0) + length(item)
            if (next_len > 360) next
            last_t = t
            n++
            if (out != "") out = out ","
            out = out item
        }
        END { printf "%s", out }
    ' "$_cfile" 2>/dev/null
}

svooc_resolve_curve_file() {
    _cdir="${CUSTOM_DIR:-/data/adb/horae_policy/curves}"
    for _cname in charging_hyper_mode_config.txt charging_thermal_config_default.txt; do
        if [ -r "$_cdir/$_cname" ]; then
            printf '%s' "$_cdir/$_cname"
            return 0
        fi
    done
    if command -v find_odm_file >/dev/null 2>&1; then
        _odm=$(find_odm_file "charging_hyper_mode_config.txt")
        if [ -n "$_odm" ] && [ -r "$_odm" ]; then
            printf '%s' "$_odm"
            return 0
        fi
    fi
    return 1
}

cmd_svooc_tune_reload() {
    mkdir -p /data/adb/horae_policy 2>/dev/null
    ENABLE=0
    CFG_STEPS="405:22,415:18,425:15,435:12"
    CFG_CURVE=""
    CFG_PUC_CURVE=""
    PROBE_HOLD_S=12
    HYST_TEMP=10
    MAX_SLOPE=15
    MAX_SAFE_TEMP=470
    BATT_MAX_TEMP=480
    COOL_HYST=10
    STOP_SOC=80
    AP_MAX_TEMP=700
    BYPASS_LED=1
    BYPASS_SMART=1
    BYPASS_FULL=1
    CTRL_MODE=1
    TARGET_TEMP=440
    PID_PROFILE=2
    PROTO_MODE=0
    DEBUG_LOG=0
    RELAX_CUR_MAX=0
    BOOST_PCT=25
    BOOST_MAX_A=25
    TZ_MAP="$SVOOC_TZ_MAP_DEFAULT"
    FAS_AP_GUARD_DELTA="$SVOOC_FAS_AP_GUARD_DELTA_DEFAULT"
    FAS_AP_GUARD_ABS="$SVOOC_FAS_AP_GUARD_ABS_DEFAULT"
    FAS_AP_GUARD_SLOPE="$SVOOC_FAS_AP_GUARD_SLOPE_DEFAULT"
    FAS_COLD_DELTA="$SVOOC_FAS_COLD_DELTA_DEFAULT"
    FAS_SPOOF_TARGET="$SVOOC_FAS_SPOOF_TARGET_DEFAULT"
    FAS_WIN_GAP_S="$SVOOC_FAS_WIN_GAP_S_DEFAULT"
    FAS_LOG_EN="$SVOOC_FAS_LOG_EN_DEFAULT"
    BOOST_PCT=25
    BOOST_MAX_A=25
    if [ -f "$SVOOC_CONF" ]; then
        load_svooc_conf
    else
        cat > "$SVOOC_CONF" <<'EOF'
ENABLE=0
CFG_STEPS="405:22,415:18,425:15,435:12"
PROBE_HOLD_S=12
HYST_TEMP=10
MAX_SLOPE=15
MAX_SAFE_TEMP=470
BATT_MAX_TEMP=480
COOL_HYST=10
STOP_SOC=80
AP_MAX_TEMP=700
BYPASS_LED=1
BYPASS_SMART=1
BYPASS_FULL=1
CTRL_MODE=1
TARGET_TEMP=440
PID_PROFILE=2
PROTO_MODE=0
DEBUG_LOG=0
TZ_MAP="ap_ntc:5:1,sys-therm-0:4:1,quiet-therm:4:1,xo-therm:4:1,board_temp:4:1,pm7550ba_tz:3:1,pm8550b_tz:3:1,pm8550_tz:3:1,pmk8550_tz:3:1,soc_max:2:0,mtktscpu:2:0"
FAS_AP_GUARD_DELTA=100
FAS_AP_GUARD_ABS=520
FAS_AP_GUARD_SLOPE=6
FAS_COLD_DELTA=20
FAS_SPOOF_TARGET=350
FAS_WIN_GAP_S=30
FAS_LOG_EN=0
EOF
    fi
    # 优先从普通充电分协议曲线文件提取 SVOOC / PPS / UFCS 独立曲线
    CFG_UFCS_CURVE=""
    _CFILE=$(svooc_resolve_curve_file)
    if [ -n "$_CFILE" ] && [ -r "$_CFILE" ]; then
        _EX_SV=$(svooc_extract_curve_proto "$_CFILE" "SVOOC")
        [ -z "$_EX_SV" ] && _EX_SV=$(svooc_extract_curve_proto "$_CFILE" "VOOC")
        [ -n "$_EX_SV" ] && CFG_CURVE="$_EX_SV"
        _EX_PPS=$(svooc_extract_curve_proto "$_CFILE" "PPS")
        _EX_UFCS=$(svooc_extract_curve_proto "$_CFILE" "UFCS")
        [ -n "$_EX_PPS" ] && CFG_PUC_CURVE="$_EX_PPS"
        [ -n "$_EX_UFCS" ] && CFG_UFCS_CURVE="$_EX_UFCS"
    fi
    if [ ! -d "$SVOOC_PARAM" ]; then
        svooc_insmod_auto || { echo "ERR: svooc_tune.ko 加载失败 -> ${SVOOC_LAST_ERR:-未知原因}"; exit 1; }
    fi
    # HIDE_PROBE_MODE: 强制 FAS，忽略 conf 里可能残留的探进模式(0)
    [ "${HIDE_PROBE_MODE:-1}" = "1" ] && CTRL_MODE=1
    if [ -w "$SVOOC_PARAM/cfg" ]; then
        _CFG_LINE="steps=$CFG_STEPS hold=$PROBE_HOLD_S hyst=$HYST_TEMP slope=$MAX_SLOPE safe=$MAX_SAFE_TEMP bmax=$BATT_MAX_TEMP cool=${COOL_HYST:-10} soc=$STOP_SOC ap=${AP_MAX_TEMP:-700} led=${BYPASS_LED:-1} smart=${BYPASS_SMART:-1} full=${BYPASS_FULL:-1} mode=${CTRL_MODE:-1} tgt=${TARGET_TEMP:-440} prof=${PID_PROFILE:-2} proto=${PROTO_MODE:-0} dbg=${DEBUG_LOG:-0} log_en=${FAS_LOG_EN:-0} rcur=${RELAX_CUR_MAX:-0} bpct=${BOOST_PCT:-25} bma=${BOOST_MAX_A:-25}"
        echo "$_CFG_LINE" > "$SVOOC_PARAM/cfg" || { echo "ERR: kernel cfg rejected"; exit 1; }
    else
        # 兼容旧版多节点内核模块
        if [ ! -w "$SVOOC_PARAM/cfg_ufcs_curve" ] && [ -z "$CFG_PUC_CURVE" ] && [ -n "$CFG_UFCS_CURVE" ]; then
            CFG_PUC_CURVE="$CFG_UFCS_CURVE"
        fi
        # 注意：必须使用 shell 内建 echo 单次 write() 写入 sysfs；Android Toybox printf '%s\n' 会拆成两次 write()，第二次单独写 "\n" 会导致 int/bool 参数返回 -EINVAL
        echo "$CFG_STEPS" > "$SVOOC_PARAM/cfg_steps" || { echo "ERR: invalid cfg_steps"; exit 1; }
        [ -w "$SVOOC_PARAM/cfg_curve" ] && echo "$CFG_CURVE" > "$SVOOC_PARAM/cfg_curve" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/cfg_puc_curve" ] && echo "$CFG_PUC_CURVE" > "$SVOOC_PARAM/cfg_puc_curve" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/cfg_ufcs_curve" ] && echo "$CFG_UFCS_CURVE" > "$SVOOC_PARAM/cfg_ufcs_curve" 2>/dev/null || true
        echo "$PROBE_HOLD_S" > "$SVOOC_PARAM/probe_hold_s" || { echo "ERR: write probe_hold_s failed"; exit 1; }
        echo "$HYST_TEMP" > "$SVOOC_PARAM/hyst_temp" || { echo "ERR: write hyst_temp failed"; exit 1; }
        echo "$MAX_SLOPE" > "$SVOOC_PARAM/max_slope" || { echo "ERR: write max_slope failed"; exit 1; }
        echo "$MAX_SAFE_TEMP" > "$SVOOC_PARAM/max_safe_temp" || { echo "ERR: write max_safe_temp failed"; exit 1; }
        echo "$BATT_MAX_TEMP" > "$SVOOC_PARAM/batt_max_temp" || { echo "ERR: write batt_max_temp failed"; exit 1; }
        [ -w "$SVOOC_PARAM/cool_hyst" ] && echo "${COOL_HYST:-10}" > "$SVOOC_PARAM/cool_hyst" 2>/dev/null || true
        echo "$STOP_SOC" > "$SVOOC_PARAM/stop_soc" || { echo "ERR: write stop_soc failed"; exit 1; }
        [ -w "$SVOOC_PARAM/ap_max_temp" ] && echo "${AP_MAX_TEMP:-700}" > "$SVOOC_PARAM/ap_max_temp" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/bypass_led_on" ] && echo "${BYPASS_LED:-1}" > "$SVOOC_PARAM/bypass_led_on" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/bypass_smart_chg" ] && echo "${BYPASS_SMART:-1}" > "$SVOOC_PARAM/bypass_smart_chg" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/bypass_full_limit" ] && echo "${BYPASS_FULL:-1}" > "$SVOOC_PARAM/bypass_full_limit" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/ctrl_mode" ] && echo "${CTRL_MODE:-1}" > "$SVOOC_PARAM/ctrl_mode" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/target_temp" ] && echo "${TARGET_TEMP:-440}" > "$SVOOC_PARAM/target_temp" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/pid_profile" ] && echo "${PID_PROFILE:-2}" > "$SVOOC_PARAM/pid_profile" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/proto_mode" ] && echo "${PROTO_MODE:-0}" > "$SVOOC_PARAM/proto_mode" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/debug_log" ] && echo "${DEBUG_LOG:-0}" > "$SVOOC_PARAM/debug_log" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/relax_cur_max" ] && echo "${RELAX_CUR_MAX:-0}" > "$SVOOC_PARAM/relax_cur_max" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/boost_pct" ] && echo "${BOOST_PCT:-25}" > "$SVOOC_PARAM/boost_pct" 2>/dev/null || true
        [ -w "$SVOOC_PARAM/boost_max_a" ] && echo "${BOOST_MAX_A:-25}" > "$SVOOC_PARAM/boost_max_a" 2>/dev/null || true
        echo "1" > "$SVOOC_PARAM/reload" || { echo "ERR: kernel reload rejected"; exit 1; }
    fi
    echo "$ENABLE" > "$SVOOC_PARAM/enable" || { echo "ERR: write enable failed"; exit 1; }
    svooc_sync_proto_votables "$ENABLE" "${PROTO_MODE:-0}"
    echo "OK: svooc_tune reloaded (enable=$ENABLE mode=${CTRL_MODE:-1} target=${TARGET_TEMP:-440} prof=${PID_PROFILE:-2} proto=${PROTO_MODE:-0} cool=${COOL_HYST:-10} stop_soc=$STOP_SOC ap_max=${AP_MAX_TEMP:-700})"
    echo "NOTE: TZ_MAP/FAS/FAS_LOG_EN 为加载时配置，修改后需重启设备（重新 insmod）才生效。"
    echo "NOTE: FAS 日志需 FAS_LOG_EN=1；手动查看: cat /sys/module/svooc_tune/parameters/fas_log（只读参数，无需落盘）。"
}

svooc_sync_proto_votables() {
    _sp_en="${1:-0}"
    _sp_mode="${2:-0}"
    [ "$_sp_en" = "1" ] || _sp_mode="0"
    _sp_ufcs=0
    _sp_pps=0
    _sp_vooc=0
    case "$_sp_mode" in
        1) _sp_ufcs=1 ;;
        2) _sp_ufcs=1; _sp_pps=1 ;;
        3) _sp_vooc=1; _sp_ufcs=1 ;;
        4) _sp_vooc=1; _sp_pps=1 ;;
    esac
    for _sp_pair in "UFCS_DISABLE:$_sp_ufcs" "PPS_DISABLE:$_sp_pps" "VOOC_DISABLE:$_sp_vooc"; do
        _sp_vn="${_sp_pair%%:*}"
        _sp_want="${_sp_pair#*:}"
        _sp_fa="/proc/oplus-votable/$_sp_vn/force_active"
        [ -e "$_sp_fa" ] || continue
        _sp_cur=$(cat "$_sp_fa" 2>/dev/null | tr -d '\r\n ')
        if [ "$_sp_want" = "1" ]; then
            command -v votable_force_set >/dev/null 2>&1 && votable_force_set "$_sp_vn" 1 1 >/dev/null 2>&1 || true
        elif [ "$_sp_cur" = "1" ]; then
            command -v votable_force_set >/dev/null 2>&1 && votable_force_set "$_sp_vn" 0 0 >/dev/null 2>&1 || true
        fi
    done
}

cmd_svooc_tune_apply() {
    _EN="${2:-1}"
    _STEPS="${3:-405:22,415:18,425:15,435:12}"
    _HOLD="${4:-12}"
    _HYST="${5:-10}"
    _SLOPE="${6:-15}"
    _SAFE="${7:-470}"
    _BTEMP="${8:-480}"
    _SOC="${9:-80}"
    _AP="${10:-700}"
    _LED="${11:-1}"
    _SMART="${12:-1}"
    _FULL="${13:-1}"
    _COOL="${14:-10}"
    _MODE="${15:-1}"
    _TARGET="${16:-440}"
    _PROF="${17:-2}"
    _PMODE="${18:-0}"
    _DBG="${19:-0}"
    _RELAX="${20:-0}"
    _FLOG="${21:-}"
    echo "$_EN" | grep -qE '^[01]$' || { echo "ERR: invalid enable"; exit 1; }
    echo "$_LED" | grep -qE '^[01]$' || { echo "ERR: invalid bypass_led"; exit 1; }
    echo "$_SMART" | grep -qE '^[01]$' || { echo "ERR: invalid bypass_smart"; exit 1; }
    echo "$_FULL" | grep -qE '^[01]$' || { echo "ERR: invalid bypass_full"; exit 1; }
    echo "$_MODE" | grep -qE '^[01]$' || { echo "ERR: invalid ctrl_mode"; exit 1; }
    # HIDE_PROBE_MODE: 强制 FAS，前端即使传 0 也按 1 落盘
    [ "${HIDE_PROBE_MODE:-1}" = "1" ] && _MODE=1
    echo "$_PROF" | grep -qE '^[012]$' || { echo "ERR: invalid pid_profile"; exit 1; }
    echo "$_PMODE" | grep -qE '^[0-4]$' || { echo "ERR: invalid proto_mode"; exit 1; }
    echo "$_DBG" | grep -qE '^[01]$' || { echo "ERR: invalid debug_log"; exit 1; }
    echo "$_RELAX" | grep -qE '^[01]$' || { echo "ERR: invalid relax_cur_max"; exit 1; }
    if [ -n "$_FLOG" ]; then
        echo "$_FLOG" | grep -qE '^[01]$' || { echo "ERR: invalid fas_log_en"; exit 1; }
    fi
    echo "$_STEPS" | grep -qE '^[0-9:,]+$' || { echo "ERR: invalid steps format"; exit 1; }
    for _n in "$_HOLD" "$_HYST" "$_SLOPE" "$_SAFE" "$_BTEMP" "$_SOC" "$_AP" "$_COOL" "$_TARGET"; do
        echo "$_n" | grep -qE '^[0-9]+$' || { echo "ERR: non-numeric param"; exit 1; }
    done
    [ "$_SAFE" -ge 350 ] && [ "$_SAFE" -le 500 ] || { echo "ERR: max_safe_temp out of range (350..500)"; exit 1; }
    [ "$_BTEMP" -ge 380 ] && [ "$_BTEMP" -le 520 ] || { echo "ERR: batt_max_temp out of range (380..520)"; exit 1; }
    [ "$_COOL" -ge 0 ] && [ "$_COOL" -le 100 ] || { echo "ERR: cool_hyst out of range (0..100)"; exit 1; }
    [ "$_TARGET" -ge 350 ] && [ "$_TARGET" -le 470 ] || { echo "ERR: target_temp out of range (350..470)"; exit 1; }
    [ "$_SOC" -ge 1 ] && [ "$_SOC" -le 100 ] || { echo "ERR: stop_soc out of range (1..100)"; exit 1; }
    if [ "$_AP" -ne 0 ]; then
        [ "$_AP" -ge 450 ] && [ "$_AP" -le 750 ] || { echo "ERR: ap_max_temp out of range (0 or 450..750)"; exit 1; }
    fi
    # 加载时配置（TZ_MAP/FAS）不经过前端：先设定默认，再从旧 conf 读取用户手改值保留，避免部署时被冲掉。
    TZ_MAP="$SVOOC_TZ_MAP_DEFAULT"
    FAS_AP_GUARD_DELTA="$SVOOC_FAS_AP_GUARD_DELTA_DEFAULT"
    FAS_AP_GUARD_ABS="$SVOOC_FAS_AP_GUARD_ABS_DEFAULT"
    FAS_AP_GUARD_SLOPE="$SVOOC_FAS_AP_GUARD_SLOPE_DEFAULT"
    FAS_COLD_DELTA="$SVOOC_FAS_COLD_DELTA_DEFAULT"
    FAS_SPOOF_TARGET="$SVOOC_FAS_SPOOF_TARGET_DEFAULT"
    FAS_WIN_GAP_S="$SVOOC_FAS_WIN_GAP_S_DEFAULT"
    FAS_LOG_EN="$SVOOC_FAS_LOG_EN_DEFAULT"
    [ -f "$SVOOC_CONF" ] && load_svooc_conf
    [ -n "$_FLOG" ] && FAS_LOG_EN="$_FLOG"
    mkdir -p /data/adb/horae_policy 2>/dev/null
    cat > "$SVOOC_CONF.tmp" <<EOF
ENABLE=$_EN
CFG_STEPS="$_STEPS"
PROBE_HOLD_S=$_HOLD
HYST_TEMP=$_HYST
MAX_SLOPE=$_SLOPE
MAX_SAFE_TEMP=$_SAFE
BATT_MAX_TEMP=$_BTEMP
COOL_HYST=$_COOL
STOP_SOC=$_SOC
AP_MAX_TEMP=$_AP
BYPASS_LED=$_LED
BYPASS_SMART=$_SMART
BYPASS_FULL=$_FULL
CTRL_MODE=$_MODE
TARGET_TEMP=$_TARGET
PID_PROFILE=$_PROF
PROTO_MODE=$_PMODE
DEBUG_LOG=$_DBG
RELAX_CUR_MAX=$_RELAX
BOOST_PCT=$BOOST_PCT
BOOST_MAX_A=$BOOST_MAX_A
TZ_MAP="$TZ_MAP"
FAS_AP_GUARD_DELTA=$FAS_AP_GUARD_DELTA
FAS_AP_GUARD_ABS=$FAS_AP_GUARD_ABS
FAS_AP_GUARD_SLOPE=$FAS_AP_GUARD_SLOPE
FAS_COLD_DELTA=$FAS_COLD_DELTA
FAS_SPOOF_TARGET=$FAS_SPOOF_TARGET
FAS_WIN_GAP_S=$FAS_WIN_GAP_S
FAS_LOG_EN=$FAS_LOG_EN
EOF
    mv -f "$SVOOC_CONF.tmp" "$SVOOC_CONF"
    if [ -d "$SVOOC_PARAM" ] || [ -f "$SVOOC_KO" ]; then
        cmd_svooc_tune_reload
    else
        echo "OK: saved $SVOOC_CONF (svooc_tune.ko not present yet)"
    fi
}

cmd_svooc_tune_set_log() {
    _DBG="${2:-}"
    _FLOG="${3:-}"
    echo "$_DBG" | grep -qE '^[01]$' || { echo "ERR: invalid debug_log"; exit 1; }
    echo "$_FLOG" | grep -qE '^[01]$' || { echo "ERR: invalid fas_log_en"; exit 1; }
    mkdir -p /data/adb/horae_policy 2>/dev/null
    if [ -f "$SVOOC_CONF" ]; then
        awk -v dbg="$_DBG" -v flog="$_FLOG" '
            BEGIN { h_dbg=0; h_flog=0 }
            /^DEBUG_LOG=/ { print "DEBUG_LOG=" dbg; h_dbg=1; next }
            /^FAS_LOG_EN=/ { print "FAS_LOG_EN=" flog; h_flog=1; next }
            { print }
            END {
                if (!h_dbg) print "DEBUG_LOG=" dbg
                if (!h_flog) print "FAS_LOG_EN=" flog
            }
        ' "$SVOOC_CONF" > "$SVOOC_CONF.tmp" && mv -f "$SVOOC_CONF.tmp" "$SVOOC_CONF"
    else
        printf 'DEBUG_LOG=%s
FAS_LOG_EN=%s
' "$_DBG" "$_FLOG" > "$SVOOC_CONF.tmp" && mv -f "$SVOOC_CONF.tmp" "$SVOOC_CONF"
    fi
    if [ -w "$SVOOC_PARAM/cfg" ]; then
        printf '%s' "dbg=$_DBG log_en=$_FLOG" > "$SVOOC_PARAM/cfg" 2>/dev/null || { echo "ERR: write cfg failed"; exit 1; }
    elif [ -w "$SVOOC_PARAM/debug_log" ]; then
        echo "$_DBG" > "$SVOOC_PARAM/debug_log" 2>/dev/null || true
    fi
    echo "OK: dbg=$_DBG log_en=$_FLOG"
}
