#!/system/bin/sh
# ============================================================
# MyHorae 充电曲线与 FAS 决策守护记录进程
# 低功耗设计：拔电每 15s 休眠零写入；充电每 5s 采样一次；自动按次轮转（最多保留 10 次）
# ============================================================

SCRIPT_DIR="${0%/*}"
[ "$SCRIPT_DIR" = "$0" ] && SCRIPT_DIR="."

WORK_DIR="/data/adb/horae_policy"
LOG_DIR="$WORK_DIR/chg_logs"
CONF_FILE="$WORK_DIR/chg_rec.conf"
PID_FILE="$WORK_DIR/chg_rec.pid"
DIAG_NODE="/sys/module/svooc_tune/parameters/diag"

mkdir -p "$WORK_DIR" "$LOG_DIR" 2>/dev/null

# 单例锁：核对 /proc/<pid>/cmdline 确为 chg_rec 相关进程才退出，防 PID 复用误判
if [ -f "$PID_FILE" ]; then
    _old_pid=$(cat "$PID_FILE" 2>/dev/null | tr -d '\r\n ')
    case "$_old_pid" in
        ''|*[!0-9]*) _old_pid="" ;;
    esac
    if [ -n "$_old_pid" ] && [ "$_old_pid" != "$$" ] && kill -0 "$_old_pid" 2>/dev/null; then
        _ocmd=$(tr '\0' ' ' < "/proc/$_old_pid/cmdline" 2>/dev/null)
        case "$_ocmd" in
            *chg_rec*) exit 0 ;;
        esac
    fi
fi
echo "$$" > "$PID_FILE" 2>/dev/null

cleanup() {
    _cur=$(cat "$PID_FILE" 2>/dev/null | tr -d '\r\n ')
    [ "$_cur" = "$$" ] && rm -f "$PID_FILE" 2>/dev/null
    exit 0
}
trap cleanup INT TERM EXIT

read_conf() {
    REC_ENABLE=1
    REC_INTERVAL=5
    if [ -f "$CONF_FILE" ]; then
        while IFS='=' read -r _k _v; do
            _v=$(printf '%s' "$_v" | tr -d '\r\n ')
            case "$_k" in
                REC_ENABLE)   [ "$_v" = "0" ] && REC_ENABLE=0 || REC_ENABLE=1 ;;
                REC_INTERVAL)
                    case "$_v" in
                        ''|*[!0-9]*) ;;
                        *) [ "$_v" -ge 2 ] 2>/dev/null && [ "$_v" -le 60 ] 2>/dev/null && REC_INTERVAL="$_v" ;;
                    esac
                    ;;
            esac
        done < "$CONF_FILE"
    fi
}

UNPLUG_GRACE_SECS=120
CUR_SESSION=""
UNPLUG_SINCE=0

while true; do
    read_conf
    [ "$REC_ENABLE" = "0" ] && exit 0

    _online=$(cat /sys/class/power_supply/usb/online 2>/dev/null | tr -d '\r\n ')
    if [ "$_online" != "1" ]; then
        if [ -n "$CUR_SESSION" ]; then
            _now=$(date '+%s' 2>/dev/null || echo 0)
            [ "$UNPLUG_SINCE" -eq 0 ] && UNPLUG_SINCE="$_now"
            if [ "$_now" -ge "$UNPLUG_SINCE" ] && [ $((_now - UNPLUG_SINCE)) -ge "$UNPLUG_GRACE_SECS" ]; then
                CUR_SESSION=""
                UNPLUG_SINCE=0
            fi
        fi
        sleep 15
        continue
    fi

    _ts=$(date '+%s' 2>/dev/null || echo 0)
    if [ "$UNPLUG_SINCE" -gt 0 ]; then
        if [ "$_ts" -ge "$UNPLUG_SINCE" ] && [ $((_ts - UNPLUG_SINCE)) -ge "$UNPLUG_GRACE_SECS" ]; then
            CUR_SESSION=""
        fi
        UNPLUG_SINCE=0
    fi
    if [ -z "$CUR_SESSION" ] || [ ! -f "$CUR_SESSION" ]; then
        _tag=$(date '+%Y%m%d_%H%M%S' 2>/dev/null || echo "$_ts")
        CUR_SESSION="$LOG_DIR/session_${_tag}.tsv"
        printf 'ts\tsoc\tvbat_mv\tibat_ma\tpwr_w\tbtemp_d10\tstemp_d10\tfas_out_ma\tfas_lim\tfas_ext\tfas_en\tfas_tgt\tproto\n' > "$CUR_SESSION" 2>/dev/null
        # 最多保留最近 10 场充电记录
        ls -1t "$LOG_DIR"/session_*.tsv 2>/dev/null | tail -n +11 | xargs rm -f 2>/dev/null
    fi

    _soc=$(cat /sys/class/power_supply/battery/capacity 2>/dev/null | tr -d '\r\n ')
    _gv_raw=$(cat /sys/class/oplus_chg/battery/gauge_vbat 2>/dev/null | tr -d '\r\n ')
    _vraw=$(cat /sys/class/power_supply/battery/voltage_now 2>/dev/null | tr -d '\r\n ')
    _gv=$(awk -v v="${_gv_raw:-0}" 'BEGIN{ v+=0; if (v>100000) v=int(v/1000); printf "%d", v }')
    _vn=$(awk -v v="${_vraw:-0}" 'BEGIN{ v+=0; if (v>100000) v=int(v/1000); printf "%d", v }')
    _iraw=$(cat /sys/class/power_supply/battery/current_now 2>/dev/null | tr -d '\r\n ')
    _ibat=$(awk -v i="${_iraw:-0}" 'BEGIN{ i+=0; if (i<0) i=-i; if (i>50000) i=int(i/1000); printf "%d", i }')
    _btemp=$(cat /sys/class/power_supply/battery/temp 2>/dev/null | tr -d '\r\n ')

    _st_raw=$(cat /proc/shell-temp 2>/dev/null | tr -d '\r\n ')
    _stemp=$(awk -v s="${_st_raw:-0}" 'BEGIN{ s+=0; if (s>1000) s=int((s+50)/100); else if (s<0) s=0; printf "%d", s }')

    _vooc_ing=$(cat /sys/class/oplus_chg/battery/voocchg_ing 2>/dev/null | tr -d '\r\n ')
    _pps_ing=$(cat /sys/class/oplus_chg/battery/ppschg_ing 2>/dev/null | tr -d '\r\n ')
    _utype=$(cat /sys/class/power_supply/usb/usb_type 2>/dev/null | tr -d '\r\n ')
    _proto="DCP"
    if [ "$_vooc_ing" = "1" ]; then
        _proto="SVOOC"
    elif [ "$_pps_ing" = "1" ] || [ "$_pps_ing" = "2" ]; then
        _proto="PPS"
    elif [ "$_pps_ing" = "3" ] || [ "$_pps_ing" = "4" ]; then
        _proto="UFCS"
    else
        case "$_utype" in
            *UFCS*) _proto="UFCS" ;;
            *PPS*)  _proto="PPS" ;;
            *VOOC*) _proto="SVOOC" ;;
        esac
    fi

    _fas_en=0
    _fas_tgt=0
    _fas_ext=0
    _fas_lim=0
    _fas_out=0
    _diag_dual=-1
    if [ -r "$DIAG_NODE" ]; then
        _fline=$(grep -m1 '^fas: ' "$DIAG_NODE" 2>/dev/null)
        for _tok in $_fline; do
            case "$_tok" in
                en=*)   _fas_en="${_tok#en=}" ;;
                tgt=*)  _fas_tgt="${_tok#tgt=}" ;;
                ext=*)  _fas_ext="${_tok#ext=}" ;;
                lim=*)  _fas_lim="${_tok#lim=}" ;;
                out=*)  _fas_out="${_tok#out=}" ;;
                dual=*) _diag_dual="${_tok#dual=}" ;;
            esac
        done
    fi

    _is_dual=0
    if [ "$_fas_en" = "1" ] && [ "$_diag_dual" = "1" ]; then
        _is_dual=1
    elif [ "${_vn:-0}" -gt 5500 ] 2>/dev/null; then
        _is_dual=1
    else
        _vmax_d=$(awk -v v="$(cat /sys/class/power_supply/battery/voltage_max_design 2>/dev/null | tr -d '\r\n ')" 'BEGIN{ v+=0; if (v>100000) v=int(v/1000); printf "%d", v }')
        _vmax_m=$(awk -v v="$(cat /sys/class/power_supply/battery/voltage_max 2>/dev/null | tr -d '\r\n ')" 'BEGIN{ v+=0; if (v>100000) v=int(v/1000); printf "%d", v }')
        _sub_v=$(cat /sys/class/oplus_chg/battery/sub_gauge_vbat 2>/dev/null | tr -d '\r\n ')
        if [ "${_vmax_d:-0}" -gt 5500 ] 2>/dev/null || [ "${_vmax_m:-0}" -gt 5500 ] 2>/dev/null || [ "${_sub_v:-0}" -gt 2500 ] 2>/dev/null; then
            _is_dual=1
        fi
    fi

    _raw_v="$_gv"
    [ "${_raw_v:-0}" -le 0 ] 2>/dev/null && _raw_v="$_vn"
    if [ "${_raw_v:-0}" -gt 5500 ] 2>/dev/null; then
        _vbat=$(( _raw_v / 2 ))
        _pack_v="$_raw_v"
    elif [ "$_is_dual" = "1" ]; then
        _vbat="$_raw_v"
        _pack_v=$(( _raw_v * 2 ))
    else
        _vbat="$_raw_v"
        _pack_v="$_raw_v"
    fi

    _pwr=$(awk -v v="${_pack_v:-0}" -v i="${_ibat:-0}" 'BEGIN{ printf "%.1f", (v+0)*(i+0)/1000000.0 }')

    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
        "$_ts" "${_soc:-0}" "${_vbat:-0}" "${_ibat:-0}" "$_pwr" "${_btemp:-0}" "${_stemp:-0}" \
        "${_fas_out:-0}" "${_fas_lim:-0}" "${_fas_ext:-0}" "${_fas_en:-0}" "${_fas_tgt:-0}" "$_proto" \
        >> "$CUR_SESSION" 2>/dev/null

    sleep "$REC_INTERVAL"
done
