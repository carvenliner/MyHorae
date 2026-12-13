#!/system/bin/sh
# Feature module: Charging telemetry & FAS decision recorder control
# Sourced by chg_ctl.sh (expects SCRIPT_DIR).

REC_WORK="/data/adb/horae_policy"
REC_LOG_DIR="$REC_WORK/chg_logs"
REC_CONF="$REC_WORK/chg_rec.conf"
REC_PID_FILE="$REC_WORK/chg_rec.pid"
REC_BIN="${MODDIR:-${SCRIPT_DIR%/webroot}}/tools/chg_rec"
REC_DAEMON="$SCRIPT_DIR/chg_rec_daemon.sh"

rec_read_conf() {
    REC_ENABLE=1
    REC_INTERVAL=5
    if [ -f "$REC_CONF" ]; then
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
        done < "$REC_CONF"
    fi
}

# 校验 PID 对应进程的 cmdline 确为 chg_rec / chg_rec_daemon.sh，防止 PID 复用误判或误杀
rec_pid_matches() {
    _mpid="$1"
    case "$_mpid" in
        ''|*[!0-9]*) return 1 ;;
    esac
    [ -r "/proc/$_mpid/cmdline" ] || return 1
    _mcmd=$(tr '\0' ' ' < "/proc/$_mpid/cmdline" 2>/dev/null)
    case "$_mcmd" in
        *chg_rec*) return 0 ;;
    esac
    return 1
}

rec_is_running() {
    _rpid=""
    if [ -f "$REC_PID_FILE" ]; then
        _rpid=$(cat "$REC_PID_FILE" 2>/dev/null | tr -d '\r\n ')
        if [ -n "$_rpid" ] && kill -0 "$_rpid" 2>/dev/null && rec_pid_matches "$_rpid"; then
            return 0
        fi
    fi
    _rpid=""
    return 1
}

# 安全停服：先核对 cmdline 身份再发 SIGTERM 等待优雅 flush，超时再强杀，最后清理 PID 文件（不删 chg_rec.lock）
rec_stop_daemon() {
    if rec_is_running; then
        kill "$_rpid" 2>/dev/null
        _w=0
        while [ "$_w" -lt 10 ]; do
            kill -0 "$_rpid" 2>/dev/null || break
            sleep 0.1
            _w=$((_w + 1))
        done
        if kill -0 "$_rpid" 2>/dev/null && rec_pid_matches "$_rpid"; then
            kill -9 "$_rpid" 2>/dev/null
        fi
    fi
    rm -f "$REC_PID_FILE" 2>/dev/null
}

cmd_rec_status() {
    rec_read_conf
    _run=0
    if rec_is_running; then
        _run=1
    fi
    _cnt=$(ls -1 "$REC_LOG_DIR"/session_*.tsv 2>/dev/null | wc -l | tr -d ' ')
    _latest=$(ls -1t "$REC_LOG_DIR"/session_*.tsv 2>/dev/null | head -n 1)
    [ -n "$_latest" ] && _latest=$(basename "$_latest") || _latest=""
    echo "enabled=$REC_ENABLE running=$_run pid=${_rpid:-0} interval=$REC_INTERVAL sessions=${_cnt:-0} latest=$_latest"
}

cmd_rec_toggle() {
    _en="$2"
    case "$_en" in
        0|1) ;;
        *) echo "ERR: invalid rec_toggle arg (0|1)"; exit 1 ;;
    esac
    rec_read_conf
    mkdir -p "$REC_WORK" "$REC_LOG_DIR" 2>/dev/null
    printf 'REC_ENABLE=%s\nREC_INTERVAL=%s\n' "$_en" "$REC_INTERVAL" > "$REC_CONF" 2>/dev/null
    if [ "$_en" = "1" ]; then
        if ! rec_is_running; then
            if [ -x "$REC_BIN" ]; then
                nohup "$REC_BIN" >/dev/null 2>&1 &
                sleep 0.2
            elif [ -f "$REC_DAEMON" ]; then
                nohup sh "$REC_DAEMON" >/dev/null 2>&1 &
                sleep 0.2
            fi
        fi
        cmd_rec_status
    else
        rec_stop_daemon
        cmd_rec_status
    fi
}

cmd_rec_list() {
    [ -d "$REC_LOG_DIR" ] || return 0
    if [ -x "$REC_BIN" ]; then
        if "$REC_BIN" --rec-list "$REC_LOG_DIR" 2>/dev/null; then
            return 0
        fi
    fi
    for _f in $(ls -1t "$REC_LOG_DIR"/session_*.tsv 2>/dev/null); do
        [ -f "$_f" ] || continue
        _bn=$(basename "$_f")
        awk -F'\t' -v fn="$_bn" '
            NR == 1 { next }
            {
                n++
                if (n == 1) { t0 = $1; s0 = $2 }
                t1 = $1; s1 = $2
                pw = $5 + 0
                if (pw > maxp) maxp = pw
                pr = $13
            }
            END {
                if (n > 0) printf "%s|%s|%s|%d|%.1f|%s|%s|%s\n", fn, t0, t1, n, maxp, s0, s1, pr
            }
        ' "$_f"
    done
}

cmd_rec_read() {
    _name="$2"
    _skip="${3:-}"
    case "$_name" in
        */*|*..*|'') echo "ERR: invalid session name"; exit 1 ;;
        session_*.tsv) ;;
        *) echo "ERR: invalid session name"; exit 1 ;;
    esac
    _f="$REC_LOG_DIR/$_name"
    [ -f "$_f" ] || { echo "ERR: session not found"; exit 1; }
    case "$_skip" in
        ''|*[!0-9]*) cat "$_f" ;;
        *)
            if [ "$_skip" -gt 0 ] 2>/dev/null; then
                tail -n +"$((_skip + 1))" "$_f"
            else
                cat "$_f"
            fi
            ;;
    esac
}

cmd_rec_clear() {
    rm -f "$REC_LOG_DIR"/session_*.tsv 2>/dev/null
    echo "OK: cleared charging logs"
}

cmd_rec_del() {
    _name="$2"
    case "$_name" in
        */*|*..*|'') echo "ERR: invalid session name"; exit 1 ;;
        session_*.tsv) ;;
        *) echo "ERR: invalid session name"; exit 1 ;;
    esac
    rm -f "$REC_LOG_DIR/$_name" 2>/dev/null
    echo "OK: deleted $_name"
}
