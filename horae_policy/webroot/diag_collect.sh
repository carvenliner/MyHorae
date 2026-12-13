#!/system/bin/sh
# ============================================================
# MyHorae 真机自动诊断测试与日志提取工具
# 用法: sh /data/adb/modules/horae_policy/webroot/diag_collect.sh [输出目录或输出路径.log]
# 说明: 全程只读检测，不修改任何系统/用户配置；FAS 内存日志直接读取只读模块参数
#       /sys/module/svooc_tune/parameters/fas_log（旧版内核回退读 fas_capture.log），汇总为单个 .log 并打包。
# ============================================================

SCRIPT_DIR="${0%/*}"
[ "$SCRIPT_DIR" = "$0" ] && SCRIPT_DIR="."
MODDIR="${SCRIPT_DIR%/webroot}"
if [ ! -f "$MODDIR/module.prop" ] && [ -f "/data/adb/modules/horae_policy/module.prop" ]; then
    MODDIR="/data/adb/modules/horae_policy"
    SCRIPT_DIR="$MODDIR/webroot"
fi

STATE_DIR="/data/adb/horae_policy"
TS=$(date '+%Y%m%d_%H%M%S' 2>/dev/null || echo "unknown")

# 确定最终输出 .log 路径（支持传目录或完整 .log/.txt 路径；默认导出至用户根目录）
if [ -n "$1" ]; then
    _arg_out="${1%/}"
    case "$_arg_out" in
        *.log|*.txt)
            mkdir -p "$(dirname "$_arg_out")" 2>/dev/null || true
            OUT_LOG="$_arg_out"
            ;;
        *)
            mkdir -p "$_arg_out" 2>/dev/null || true
            OUT_LOG="${_arg_out}/horae_diag_${TS}.log"
            ;;
    esac
elif [ -d "/storage/emulated/0" ] && [ -w "/storage/emulated/0" ]; then
    OUT_LOG="/storage/emulated/0/horae_diag_${TS}.log"
elif [ -d "/storage/emulated/0/Download" ] && [ -w "/storage/emulated/0/Download" ]; then
    OUT_LOG="/storage/emulated/0/Download/horae_diag_${TS}.log"
elif [ -d "$STATE_DIR" ] && [ -w "$STATE_DIR" ]; then
    OUT_LOG="$STATE_DIR/horae_diag_${TS}.log"
elif [ -n "${TMPDIR:-}" ] && [ -d "$TMPDIR" ] && [ -w "$TMPDIR" ]; then
    OUT_LOG="$TMPDIR/horae_diag_${TS}.log"
elif [ -w "." ]; then
    OUT_LOG="./horae_diag_${TS}.log"
else
    OUT_LOG="/tmp/horae_diag_${TS}.log"
fi

PASS_CNT=0
WARN_CNT=0
FAIL_CNT=0
SUMMARY_LINES=""

record_res() {
    _lvl="$1"
    _name="$2"
    _msg="$3"
    case "$_lvl" in
        PASS) PASS_CNT=$((PASS_CNT + 1)) ;;
        WARN) WARN_CNT=$((WARN_CNT + 1)) ;;
        FAIL) FAIL_CNT=$((FAIL_CNT + 1)) ;;
    esac
    SUMMARY_LINES="${SUMMARY_LINES}[${_lvl}] ${_name}: ${_msg}
"
}

sec() {
    printf '\n==================== %s ====================\n' "$1" >> "$BODY_TMP"
}

read_node() {
    [ -r "$1" ] && head -n 1 "$1" 2>/dev/null | tr -d '\r\n' || echo "<N/A>"
}

BODY_TMP="${OUT_LOG}.body.tmp"
: > "$BODY_TMP" || { echo "ERR: cannot write to $OUT_LOG"; exit 1; }
BUNDLE_DIR="${OUT_LOG%.log}_bundle.tmp"
rm -rf "$BUNDLE_DIR" 2>/dev/null
mkdir -p "$BUNDLE_DIR" 2>/dev/null || BUNDLE_DIR=""

bundle_copy() {
    _bc_src="$1"; _bc_rel="$2"
    [ -n "$BUNDLE_DIR" ] && [ -r "$_bc_src" ] || return 1
    _bc_dst="$BUNDLE_DIR/$_bc_rel"
    mkdir -p "$(dirname "$_bc_dst")" 2>/dev/null || return 1
    cp -f "$_bc_src" "$_bc_dst" 2>/dev/null || return 1
    chmod 0644 "$_bc_dst" 2>/dev/null || true
    echo "  extracted -> $_bc_rel ($(stat -c %s "$_bc_dst" 2>/dev/null || echo '?') bytes)"
    return 0
}

# ------------------------------------------------------------
# 1. 设备与模块基础环境
# ------------------------------------------------------------
sec "1. DEVICE & MODULE ENV"
{
    echo "Timestamp : $(date '+%Y-%m-%d %H:%M:%S %z' 2>/dev/null || echo unknown)"
    echo "UID/ID    : $(id 2>/dev/null || echo unknown)"
    echo "MODDIR    : $MODDIR"
    echo "--- device identity ---"
    echo "Brand     : $(getprop ro.product.brand 2>/dev/null)"
    echo "Model     : $(getprop ro.product.model 2>/dev/null)"
    echo "Device    : $(getprop ro.product.device 2>/dev/null) / board=$(getprop ro.board.platform 2>/dev/null)"
    echo "MarketName: $(getprop ro.product.marketname 2>/dev/null) / $(getprop ro.vendor.oplus.market.name 2>/dev/null)"
    echo "Fingerprint: $(getprop ro.build.fingerprint 2>/dev/null)"
    echo "--- processor / SoC ---"
    echo "Platform  : $(getprop ro.board.platform 2>/dev/null) / hardware=$(getprop ro.hardware 2>/dev/null)"
    echo "Chipset   : $(getprop ro.chipname 2>/dev/null) / $(getprop ro.soc.model 2>/dev/null) / $(getprop ro.vendor.qti.hardware 2>/dev/null)"
    echo "CPU       : $(grep -m1 -E '^Hardware|^Processor|^model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2- | sed 's/^ *//')"
    echo "CPU cores : $(grep -c '^processor' /proc/cpuinfo 2>/dev/null || echo '?')"
    echo "ABIs      : $(getprop ro.product.cpu.abilist 2>/dev/null)"
    echo "--- system / kernel ---"
    echo "Android   : $(getprop ro.build.version.release 2>/dev/null) / SDK $(getprop ro.build.version.sdk 2>/dev/null)"
    echo "Build     : $(getprop ro.build.display.id 2>/dev/null) / incremental=$(getprop ro.build.version.incremental 2>/dev/null)"
    echo "Kernel    : $(uname -a 2>/dev/null)"
    echo "KernelRel : $(uname -r 2>/dev/null)"
    echo "PageSize  : $(getconf PAGESIZE 2>/dev/null || echo unknown)"
    echo "Selinux   : $(getenforce 2>/dev/null || echo unknown)"
    echo "--- module.prop ---"
    [ -f "$MODDIR/module.prop" ] && cat "$MODDIR/module.prop" 2>/dev/null || echo "<missing module.prop>"
} >> "$BODY_TMP"

if [ "$(id -u 2>/dev/null)" = "0" ]; then
    record_res PASS "root_env" "running as root (uid=0)"
else
    record_res WARN "root_env" "not root (uid=$(id -u 2>/dev/null)), dmesg/sysfs/votable may be incomplete"
fi

# ------------------------------------------------------------
# 1b. 设备树与充电 KO 适配快照（新机适配的输入采集）
# ------------------------------------------------------------
sec "1b. DEVICE TREE & CHARGER KO ADAPTATION"
{
    echo "--- uname -r / page size (decides KO variant) ---"
    echo "uname_r  = $(uname -r 2>/dev/null || echo unknown)"
    echo "pagesize = $(getconf PAGESIZE 2>/dev/null || echo unknown)"
    echo "--- device tree: model & compatible ---"
    for _dt in /proc/device-tree /sys/firmware/devicetree/base; do
        [ -d "$_dt" ] || continue
        echo "[$_dt]"
        [ -r "$_dt/model" ]      && printf '  model      = %s\n' "$(tr '\0' ' ' < "$_dt/model" 2>/dev/null)"
        [ -r "$_dt/compatible" ] && printf '  compatible = %s\n' "$(tr '\0' ' ' < "$_dt/compatible" 2>/dev/null)"
    done
    echo "--- lsmod (charging / thermal related) ---"
    lsmod 2>/dev/null | grep -iE 'svooc|oplus|vooc|charger|thermal|cgcl|puc|battery' || echo "  <none or lsmod unavailable>"
    echo "--- candidate KO vermagic (module-dir tools/ko) ---"
    _ko_n=0
    for _ko in "$MODDIR/tools/ko/"*/*.ko "$MODDIR/tools/ko/"*.ko; do
        [ -f "$_ko" ] || continue
        _ko_n=$((_ko_n + 1))
        _rel="${_ko#$MODDIR/tools/ko/}"
        _vm=$(modinfo "$_ko" 2>/dev/null | awk -F: '/^vermagic/{gsub(/^ +/,"",$2);print $2;exit}')
        [ -n "$_vm" ] || _vm=$(grep -a -o -m1 'vermagic=[^ ]*' "$_ko" 2>/dev/null | head -n 1 | sed 's/^vermagic=//')
        printf '  %-32s vermagic=%s\n' "$_rel" "${_vm:-?}"
    done
    [ "$_ko_n" -gt 0 ] || echo "  <no bundled .ko found under $MODDIR/tools/ko>"
    echo "--- stock vendor KO (vermagic / KMI CRC / ko_probe, for new-KMI adaptation) ---"
    _vko=""
    for _kdir in /vendor_dlkm/lib/modules /vendor/lib/modules /odm/lib/modules /system_dlkm/lib/modules; do
        [ -d "$_kdir" ] || continue
        _found=$(find "$_kdir" -maxdepth 4 -name "oplus_chg_v2.ko" 2>/dev/null | head -n 1)
        if [ -n "$_found" ] && [ -r "$_found" ]; then
            _vko="$_found"
            break
        fi
    done
    if [ -z "$_vko" ]; then
        for _kdir in /vendor_dlkm/lib/modules /vendor/lib/modules /odm/lib/modules /system_dlkm/lib/modules; do
            [ -d "$_kdir" ] || continue
            _found=$(find "$_kdir" -maxdepth 4 \( -name "oplus_chg*.ko" -o -name "*.ko" \) 2>/dev/null | head -n 1)
            if [ -n "$_found" ] && [ -r "$_found" ]; then
                _vko="$_found"
                break
            fi
        done
    fi
    if [ -n "$_vko" ]; then
        _vvm=$(modinfo "$_vko" 2>/dev/null | awk -F: '/^vermagic/{gsub(/^ +/,"",$2);print $2;exit}')
        [ -n "$_vvm" ] || _vvm=$(grep -a -o -m1 'vermagic=[^ ]*' "$_vko" 2>/dev/null | head -n 1 | sed 's/^vermagic=//')
        echo "  stock_ko = $_vko"
        echo "  vermagic = ${_vvm:-?}"
        bundle_copy "$_vko" "stock/ko/${_vko##*/}" || true
        _mv=$(modprobe --dump-modversions "$_vko" 2>/dev/null || true)
        if [ -n "$_mv" ]; then
            _mv_cnt=$(printf '%s\n' "$_mv" | wc -l | tr -d ' ')
            echo "  modversions (${_mv_cnt} symbols, key KMI CRCs):"
            printf '%s\n' "$_mv" | grep -E '(^|[[:space:]])(module_layout|_printk|scnprintf|_raw_spin_lock_irqsave|_raw_spin_unlock_irqrestore|register_kprobe|register_kretprobe|copy_from_kernel_nofault|ktime_get_with_offset|power_supply_get_by_name|kmalloc_trace|__kmalloc_cache_noprof|kmem_cache_alloc_trace)$' | sed 's/^/    /'
        else
            echo "  modversions = <modprobe --dump-modversions unavailable; pull stock_ko above to extract __versions>"
        fi
        case "$_vko" in
            *oplus_chg_v2.ko)
                if [ -x "$MODDIR/tools/ko_probe" ]; then
                    _kp_out=$("$MODDIR/tools/ko_probe" "$_vko" 2>&1)
                    _kp_rc=$?
                    echo "  ko_probe (rc=$_kp_rc):"
                    printf '%s\n' "$_kp_out" | sed 's/^/    /'
                fi
                ;;
        esac
    else
        echo "  <no readable vendor .ko found under standard module dirs>"
    fi
    echo "--- /proc/kallsyms (charging & thermal hook targets) ---"
    if [ -r /proc/kallsyms ]; then
        _ks=$(awk '($3 ~ /^(oplus_voocphy_set_fastchg_current|cgcl_strategy|puc[0-9]*_strategy|oplus_chglib_get_shell_temp|thermal_zone_get_temp|find_votable|vote)$/ || $3 ~ /cgcl_strategy_get_data|puc[0-9]*_strategy_get_data|oplus_voocphy_set_fastchg/) { print $2, $3, $4 }' /proc/kallsyms 2>/dev/null | head -n 80)
        if [ -n "$_ks" ]; then
            printf '%s\n' "$_ks" | sed 's/^/  /'
        else
            echo "  <no matching charging/thermal hook symbols in /proc/kallsyms>"
        fi
    else
        echo "  </proc/kallsyms unreadable>"
    fi
    echo "--- TZ_MAP currently in effect (from module param) ---"
    _tzm=$(read_node "/sys/module/svooc_tune/parameters/cfg_tz_map" 2>/dev/null)
    [ "$_tzm" = "<N/A>" ] && [ -r /sys/module/svooc_tune/parameters/cfg ] && _tzm=$(sed -n "s/^tz_map=//p" /sys/module/svooc_tune/parameters/cfg 2>/dev/null | head -n 1)
    echo "  cfg_tz_map = ${_tzm:-<N/A>}"
    echo "--- STOCK BASE/ODM THERMAL CONFIG (extracted to bundle stock/) ---"
    _crypt="$MODDIR/tools/horae_crypt"
    # 找原厂基准配置：base 走 4 个候选路径，target 优先 odm horae_target*.conf
    _base=""
    for _p in /system_ext/etc/horae/horae.conf /vendor/etc/horae/horae.conf /odm/etc/horae/horae.conf /my_product/etc/horae/horae.conf; do
        [ -f "$_p" ] && { _base="$_p"; break; }
    done
    _target=""
    for _d in /odm/etc/horae /my_product/etc/horae /vendor/etc/horae /system_ext/etc/horae; do
        for _f in "$_d"/horae_target*.conf; do
            [ -f "$_f" ] && { _target="$_f"; break 2; }
        done
    done
    for _pair in "base:$_base" "target:$_target"; do
        _tag="${_pair%%:*}"; _src="${_pair#*:}"
        if [ -n "$_src" ] && [ -f "$_src" ]; then
            echo ">>> STOCK_${_tag} = $_src ($(stat -c %s "$_src" 2>/dev/null || echo '?') bytes)"
            if [ -x "$_crypt" ] && [ -n "$BUNDLE_DIR" ]; then
                mkdir -p "$BUNDLE_DIR/stock" 2>/dev/null
                _dec_out="$BUNDLE_DIR/stock/horae_${_tag}.json"
                if "$_crypt" dec "$_src" "$_dec_out" 2>/dev/null && [ -s "$_dec_out" ]; then
                    chmod 0644 "$_dec_out" 2>/dev/null || true
                    echo "  extracted -> stock/horae_${_tag}.json ($(stat -c %s "$_dec_out" 2>/dev/null || echo '?') bytes)"
                else
                    rm -f "$_dec_out" 2>/dev/null
                    echo "  <decrypt failed; copying raw encrypted file>"
                    bundle_copy "$_src" "stock/horae_${_tag}.conf" || true
                fi
            else
                bundle_copy "$_src" "stock/horae_${_tag}.conf" || echo "  <horae_crypt unavailable>"
            fi
        else
            echo ">>> STOCK_${_tag} = <absent>"
        fi
    done
    echo "--- STOCK ODM CHARGING STEP TABLES (extracted to bundle stock/fastchg/) ---"
    _odm_n=0
    for _odir in /odm/firmware/fastchg /odm/firmware/fastchg/*; do
        [ -d "$_odir" ] || continue
        for _cname in charging_hyper_mode_config.txt charging_thermal_config_default.txt; do
            [ -f "$_odir/$_cname" ] || continue
            _odm_n=$((_odm_n + 1))
            _sub="${_odir#/odm/firmware/fastchg}"
            _sub="${_sub#/}"
            _rel="stock/fastchg/${_sub:+${_sub}_}${_cname}"
            echo ">>> $_odir/$_cname"
            bundle_copy "$_odir/$_cname" "$_rel" || echo "  <copy failed>"
        done
    done
    [ "$_odm_n" -gt 0 ] || echo "  <no ODM fastchg step tables found under /odm/firmware/fastchg>"
} >> "$BODY_TMP"

# ------------------------------------------------------------
# 2. 文件完整性、权限与脚本语法自检
# ------------------------------------------------------------
sec "2. FILES, PERMISSIONS & SYNTAX"
PERM_FAIL=""
for _f in "$MODDIR/tools/horae_crypt" "$MODDIR/service.sh" "$MODDIR/uninstall.sh" "$MODDIR/webroot/horae.sh" "$MODDIR/webroot/chg_ctl.sh"; do
    if [ ! -f "$_f" ]; then
        PERM_FAIL="${PERM_FAIL}missing:${_f##*/} "
    elif [ ! -x "$_f" ]; then
        PERM_FAIL="${PERM_FAIL}no+x:${_f##*/} "
    fi
done
if [ -z "$PERM_FAIL" ]; then
    record_res PASS "exec_perms" "core binaries and scripts present & executable"
else
    record_res FAIL "exec_perms" "$PERM_FAIL"
fi

ASSET_FAIL=""
for _a in "$MODDIR/webroot/index.html" "$MODDIR/webroot/assets/styles.css" "$MODDIR/webroot/assets/app.js" "$MODDIR/webroot/features/svooc.sh" "$MODDIR/webroot/features/mtk_other.sh"; do
    [ -s "$_a" ] || ASSET_FAIL="${ASSET_FAIL}${_a#$MODDIR/} "
done
if [ -z "$ASSET_FAIL" ]; then
    record_res PASS "webui_assets" "split assets & feature scripts present"
else
    record_res FAIL "webui_assets" "missing/empty: $ASSET_FAIL"
fi

SYN_FAIL=""
for _s in "$MODDIR/customize.sh" "$MODDIR/service.sh" "$MODDIR/uninstall.sh" "$MODDIR/webroot/"*.sh "$MODDIR/webroot/features/"*.sh; do
    [ -f "$_s" ] || continue
    if ! sh -n "$_s" >> "$BODY_TMP" 2>&1; then
        SYN_FAIL="${SYN_FAIL}${_s#$MODDIR/} "
    fi
done
if [ -z "$SYN_FAIL" ]; then
    record_res PASS "sh_syntax" "all shell scripts passed sh -n"
else
    record_res FAIL "sh_syntax" "syntax error in: $SYN_FAIL"
fi

{
    echo "--- ls -la MODDIR/tools ---"
    ls -la "$MODDIR/tools" 2>/dev/null
    echo "--- ls -la MODDIR/tools/ko ---"
    ls -la "$MODDIR/tools/ko" 2>/dev/null
    echo "--- ls -la MODDIR/webroot & subdirs ---"
    ls -la "$MODDIR/webroot" "$MODDIR/webroot/assets" "$MODDIR/webroot/features" 2>/dev/null
} >> "$BODY_TMP"

# ------------------------------------------------------------
# 3. horae_crypt 加解密引擎自检
# ------------------------------------------------------------
sec "3. HORAE_CRYPT SELFTEST"
if [ -x "$MODDIR/tools/horae_crypt" ]; then
    _hc_out=$("$MODDIR/tools/horae_crypt" selftest 2>&1)
    _hc_rc=$?
    echo "rc=$_hc_rc output=$_hc_out" >> "$BODY_TMP"
    if [ "$_hc_rc" = "0" ]; then
        record_res PASS "horae_crypt" "$_hc_out"
    else
        record_res FAIL "horae_crypt" "rc=$_hc_rc $_hc_out"
    fi
else
    echo "horae_crypt not executable or missing" >> "$BODY_TMP"
    record_res FAIL "horae_crypt" "missing or not executable"
fi

# ------------------------------------------------------------
# 4. chg_ctl.sh 状态接口自检（含耗时与基础 JSON 结构校验）
# ------------------------------------------------------------
sec "4. CHG_CTL STATUS & OTHER_STATUS"
if [ -f "$MODDIR/webroot/chg_ctl.sh" ]; then
    _t0=$(date +%s 2>/dev/null || echo 0)
    _st_out=$(sh "$MODDIR/webroot/chg_ctl.sh" status 2>&1)
    _st_rc=$?
    _t1=$(date +%s 2>/dev/null || echo 0)
    _dt=$((_t1 - _t0))
    echo "--- chg_ctl.sh status (rc=$_st_rc, elapsed=${_dt}s) ---" >> "$BODY_TMP"
    printf '%s\n' "$_st_out" >> "$BODY_TMP"
    case "$_st_out" in
        \{*\})
            [ "$_st_rc" = "0" ] && record_res PASS "chg_ctl_status" "valid JSON object (${_dt}s)" || record_res WARN "chg_ctl_status" "rc=$_st_rc"
            ;;
        *)
            record_res FAIL "chg_ctl_status" "non-JSON output or error (rc=$_st_rc)"
            ;;
    esac

    _ot_out=$(sh "$MODDIR/webroot/chg_ctl.sh" other_status 2>&1)
    _ot_rc=$?
    echo "--- chg_ctl.sh other_status (rc=$_ot_rc) ---" >> "$BODY_TMP"
    printf '%s\n' "$_ot_out" >> "$BODY_TMP"
    case "$_ot_out" in
        \{*\})
            [ "$_ot_rc" = "0" ] && record_res PASS "chg_ctl_other" "valid JSON object" || record_res WARN "chg_ctl_other" "rc=$_ot_rc"
            ;;
        *)
            record_res FAIL "chg_ctl_other" "non-JSON output or error (rc=$_ot_rc)"
            ;;
    esac
else
    record_res FAIL "chg_ctl" "chg_ctl.sh missing"
fi

# ------------------------------------------------------------
# 5. svooc_tune 内核模块、Hook 挂载与函数拦截实测
# ------------------------------------------------------------
sec "5. SVOOC_TUNE KERNEL MODULE & HOOK INTERCEPTION"
SVOOC_PARAM="/sys/module/svooc_tune/parameters"
_USB_ON=$(read_node /sys/class/power_supply/usb/online)
_VOOC_ING=$(read_node /sys/class/oplus_chg/battery/voocchg_ing)
_PPS_ING=$(read_node /sys/class/oplus_chg/battery/ppschg_ing)

{
    echo "--- lsmod | grep svooc ---"
    lsmod 2>/dev/null | grep -i svooc || echo "(not loaded)"
    if [ -d "$SVOOC_PARAM" ]; then
        echo "--- $SVOOC_PARAM ---"
        for _p in "$SVOOC_PARAM"/*; do
            [ -r "$_p" ] || continue
            printf '%s = %s\n' "${_p##*/}" "$(cat "$_p" 2>/dev/null | tr '\n' ' ')"
        done
    else
        echo "$SVOOC_PARAM not present"
    fi
    echo "--- dmesg svooc_tune hook registration ---"
    dmesg 2>/dev/null | grep -i 'svooc_tune:' | tail -n 30 || echo "<none>"
    echo "--- kallsyms (voocphy / fastchg / strategy) ---"
    grep -iE 'voocphy.*set_fastchg|fastchg_curr|cgcl_strategy|puc[0-9]?_strategy|oplus_chglib_get_shell_temp' /proc/kallsyms 2>/dev/null | head -n 40 || echo "<none>"
    if [ -r /sys/kernel/debug/kprobes/list ]; then
        echo "--- debugfs kprobes/list (oplus/cgcl/puc/vote/thermal) ---"
        grep -iE 'oplus|cgcl|puc|vote|vooc|chg|thermal_zone_get_temp' /sys/kernel/debug/kprobes/list 2>/dev/null | head -n 30 || echo "<none>"
    fi
} >> "$BODY_TMP"

if [ -d "$SVOOC_PARAM" ]; then
    _en=$(read_node "$SVOOC_PARAM/enable")
    case "$_en" in Y|y|1) _en=1 ;; *) _en=0 ;; esac

    _kp=0; _rdy=0; _min=0; _max=0; _smax=0; _idx=-1; _ltemp=0; _lout=0; _calls1=0; _ovr1=0
    if [ -r "$SVOOC_PARAM/diag" ]; then
        _stline=$(grep "^status: " "$SVOOC_PARAM/diag" 2>/dev/null | head -n 1)
        read -r _tag _kp _rdy _min _max _smax _idx _ltemp _lout _calls1 _ovr1 _rest <<EOF
$_stline
EOF
    elif [ -r "$SVOOC_PARAM/status" ]; then
        read -r _kp _rdy _min _max _smax _idx _ltemp _lout _calls1 _ovr1 _rest < "$SVOOC_PARAM/status" 2>/dev/null
    fi

    # 解析 dmesg 中最近一次 svooc_tune ready/get_data 行，确认具体挂钩函数
    _ready_line=$(dmesg 2>/dev/null | grep 'svooc_tune: ready (' | tail -n 1 | sed 's/.*svooc_tune: //')
    _getdata_lines=$(dmesg 2>/dev/null | grep 'svooc_tune: .*get_data=' | tail -n 4 | sed 's/.*svooc_tune: //' | tr '\n' '; ')

    if [ "$_kp" = "1" ]; then
        record_res PASS "svooc_hook_reg" "kp_ok=1 enable=$_en ${_ready_line:-probes registered} ${_getdata_lines:+| $_getdata_lines}"
    else
        record_res FAIL "svooc_hook_reg" "kp_ok=$_kp (no compatible charging probes registered!)"
    fi

    # 采样 2 次（间隔 1.5s）验证函数是否正在实时触发并拦截
    _calls2="$_calls1"; _ovr2="$_ovr1"
    if [ "$_kp" = "1" ] && [ "$_en" = "1" ] && { [ "$_USB_ON" = "1" ] || [ "$_VOOC_ING" = "1" ] || [ "$_PPS_ING" = "1" ] || [ "$_calls1" -gt 0 ] 2>/dev/null; }; then
        sleep 1.5
        if [ -r "$SVOOC_PARAM/diag" ]; then
            _stline=$(grep "^status: " "$SVOOC_PARAM/diag" 2>/dev/null | head -n 1)
            read -r _tag _kp _rdy _min _max _smax _idx _ltemp _lout _calls2 _ovr2 _rest <<EOF
$_stline
EOF
        elif [ -r "$SVOOC_PARAM/status" ]; then
            read -r _kp _rdy _min _max _smax _idx _ltemp _lout _calls2 _ovr2 _rest < "$SVOOC_PARAM/status" 2>/dev/null
        fi
    fi
    case "$_calls1" in ""|*[!0-9]*) _calls1=0 ;; esac
    case "$_calls2" in ""|*[!0-9]*) _calls2=0 ;; esac
    case "$_ovr1"   in ""|*[!0-9]*) _ovr1=0 ;; esac
    case "$_ovr2"   in ""|*[!0-9]*) _ovr2=0 ;; esac
    _dc=$((_calls2 - _calls1))
    _do=$((_ovr2 - _ovr1))
    {
        echo "--- svooc_tune live interception probe (1.5s window) ---"
        echo "usb_online=$_USB_ON voocchg_ing=$_VOOC_ING ppschg_ing=$_PPS_ING"
        echo "kp_ok=$_kp bounds_ready=$_rdy lvl=[$_min..$_max] smax=$_smax idx=$_idx temp=$_ltemp out=$_lout"
        echo "calls: $_calls1 -> $_calls2 (delta=+$_dc), overrides: $_ovr1 -> $_ovr2 (delta=+$_do)"
    } >> "$BODY_TMP"

    if [ "$_kp" != "1" ]; then
        record_res FAIL "svooc_intercept" "cannot intercept (kp_ok=$_kp)"
    elif [ "${_calls2:-0}" -gt 0 ] 2>/dev/null && [ "${_ovr2:-0}" -gt 0 ] 2>/dev/null; then
        record_res PASS "svooc_intercept" "active! ready=$_rdy calls=$_calls2(+$_dc) overrides=$_ovr2(+$_do) temp=$_ltemp out=$_lout"
    elif [ "${_calls2:-0}" -gt 0 ] 2>/dev/null && [ "$_en" = "0" ]; then
        record_res PASS "svooc_intercept" "hook hit (calls=$_calls2) while enable=0 (bypassed as expected)"
    elif [ "${_calls2:-0}" -gt 0 ] 2>/dev/null; then
        record_res WARN "svooc_intercept" "hook hit (calls=$_calls2, +$_dc) but overrides=0 (ready=$_rdy temp=$_ltemp)"
    elif [ "$_VOOC_ING" = "1" ] || [ "$_PPS_ING" = "1" ]; then
        record_res FAIL "svooc_intercept" "fastchg active (vooc=$_VOOC_ING pps=$_PPS_ING) but calls=0 — target function NOT intercepted!"
    else
        record_res PASS "svooc_intercept" "standby (unplugged/idle, kp_ok=1 ready for fastchg)"
    fi
else
    record_res WARN "svooc_hook_reg" "svooc_tune module not loaded in kernel"
    record_res WARN "svooc_intercept" "skipped (module not loaded)"
fi

# ------------------------------------------------------------
# 6. 充电/温控/Votable 硬件节点快照
# ------------------------------------------------------------
sec "6. CHARGING, THERMAL & VOTABLE SNAPSHOT"
{
    echo "--- /sys/class/power_supply/battery ---"
    printf 'proc/shell-temp = %s\n' "$(read_node "/proc/shell-temp")"
    for _n in status capacity voltage_now current_now temp charge_type; do
        printf 'battery/%s = %s\n' "$_n" "$(read_node "/sys/class/power_supply/battery/$_n")"
    done
    echo "--- /sys/class/oplus_chg/common ---"
    for _n in cool_down cpa_power adapter_power ui_power voocchg_ing fastchg_status batt_fcc; do
        [ -e "/sys/class/oplus_chg/common/$_n" ] && printf 'common/%s = %s\n' "$_n" "$(read_node "/sys/class/oplus_chg/common/$_n")"
    done
    echo "--- /proc/oplus-votable ---"
    for _v in COOL_DOWN VOOC_CURR PPS_CURR UFCS_CURR WIRED_FCC FCC VOOC_DISABLE VOOC_NOT_ALLOW; do
        if [ -d "/proc/oplus-votable/$_v" ]; then
            echo "[$_v]"
            [ -r "/proc/oplus-votable/$_v/status" ] && cat "/proc/oplus-votable/$_v/status" 2>/dev/null | head -n 20
        fi
    done
    echo "--- horae / charger / thermal processes ---"
    ps -A 2>/dev/null | grep -iE 'horae|oplus_chg|charger|thermal_core|chg_rec' | grep -v grep || true
    echo "--- all thermal zones (type | temp | in cfg_tz_map?) ---"
    _cur_map=$(read_node "$SVOOC_PARAM/cfg_tz_map" 2>/dev/null)
    [ "$_cur_map" = "<N/A>" ] && [ -r "$SVOOC_PARAM/cfg" ] && _cur_map=$(sed -n "s/^tz_map=//p" "$SVOOC_PARAM/cfg" 2>/dev/null | head -n 1)
    [ "$_cur_map" = "<N/A>" ] && _cur_map=""
    _tz_n=0
    for _tz in /sys/class/thermal/thermal_zone*; do
        [ -d "$_tz" ] || continue
        _tz_n=$((_tz_n + 1))
        _ttype=$(read_node "$_tz/type")
        _ttemp=$(read_node "$_tz/temp")
        _tc=$(awk -v t="$_ttemp" 'BEGIN{printf "%.1f", t/10}' 2>/dev/null || echo "?")
        if [ -n "$_cur_map" ] && echo "$_cur_map" | tr ',' '\n' | grep -q "^${_ttype}:" 2>/dev/null; then
            _mark="MATCHED"
        else
            _mark="not-in-map"
        fi
        printf '  %-18s type=%-22s temp=%sC  [%s]\n' "${_tz##*/}" "$_ttype" "$_tc" "$_mark"
    done
    [ "$_tz_n" -gt 0 ] || echo "  <no thermal_zone nodes found>"
    echo "--- TZ_MAP hint: 'not-in-map' zones are unknown to current config; add only AP/board/PMIC zones, keep spoof=0 unless verified. ---"
} >> "$BODY_TMP"

# ------------------------------------------------------------
# 7. 持久化配置、资源所有权与 /data/oplus_lib 审计
# ------------------------------------------------------------
sec "7. PERSISTENCE, OWNERSHIP & OPLUS_LIB"
{
    echo "--- $STATE_DIR ---"
    ls -la "$STATE_DIR" 2>/dev/null || echo "<missing>"
    echo "--- $STATE_DIR/curves ---"
    ls -la "$STATE_DIR/curves" 2>/dev/null || echo "<missing>"
    echo "--- ko_manifest.conf ---"
    [ -f "$STATE_DIR/ko_manifest.conf" ] && cat "$STATE_DIR/ko_manifest.conf" 2>/dev/null || echo "<missing>"
    echo "--- ko_bad.list ---"
    [ -f "$STATE_DIR/ko_bad.list" ] && cat "$STATE_DIR/ko_bad.list" 2>/dev/null || echo "<none>"
    echo "--- svooc_tune.conf ---"
    [ -f "$STATE_DIR/svooc_tune.conf" ] && cat "$STATE_DIR/svooc_tune.conf" 2>/dev/null || echo "<missing>"
    echo "--- ownership.list ---"
    [ -f "$STATE_DIR/ownership.list" ] && cat "$STATE_DIR/ownership.list" 2>/dev/null || echo "<missing>"
    echo "--- chg_rec daemon & logs ---"
    sh "$MODDIR/webroot/chg_ctl.sh" rec_status 2>&1 || true
    [ -f "$STATE_DIR/chg_rec.conf" ] && echo "conf: $(tr '\n' ' ' < "$STATE_DIR/chg_rec.conf" 2>/dev/null)" || echo "conf: <missing>"
    [ -f "$STATE_DIR/chg_rec.lock" ] && echo "lock: present" || echo "lock: <missing>"
    if [ -f "$STATE_DIR/chg_rec.pid" ]; then
        _dpid=$(cat "$STATE_DIR/chg_rec.pid" 2>/dev/null | tr -d '\r\n ')
        _dcmd="<not running>"
        [ -n "$_dpid" ] && [ -r "/proc/$_dpid/cmdline" ] && _dcmd=$(tr '\0' ' ' < "/proc/$_dpid/cmdline" 2>/dev/null)
        echo "pid_file: $_dpid  cmdline: $_dcmd"
    else
        echo "pid_file: <missing>"
    fi
    _rl_cnt=$(ls -1 "$STATE_DIR/chg_logs"/session_*.tsv 2>/dev/null | wc -l | tr -d ' ')
    _rl_new=$(ls -1t "$STATE_DIR/chg_logs"/session_*.tsv 2>/dev/null | head -n 1)
    echo "chg_logs: count=${_rl_cnt:-0} latest=${_rl_new##*/}"
    echo "--- /data/oplus_lib ---"
    ls -laZ /data/oplus_lib 2>/dev/null || ls -la /data/oplus_lib 2>/dev/null || echo "<missing>"
    [ -f "$STATE_DIR/svooc_tune.conf" ] && bundle_copy "$STATE_DIR/svooc_tune.conf" "current/svooc_tune.conf" >/dev/null 2>&1 || true
    [ -f "$STATE_DIR/ko_manifest.conf" ] && bundle_copy "$STATE_DIR/ko_manifest.conf" "current/ko_manifest.conf" >/dev/null 2>&1 || true
    echo "--- user custom curves (extracted to bundle current/curves/) ---"
    _cf_n=0
    for _cf in "$STATE_DIR"/curves/*.txt; do
        [ -f "$_cf" ] || continue
        _cf_n=$((_cf_n + 1))
        echo ">>> $_cf (mtime=$(stat -c '%y' "$_cf" 2>/dev/null || echo '?'))"
        bundle_copy "$_cf" "current/curves/${_cf##*/}" || echo "  <copy failed>"
    done
    [ "$_cf_n" -gt 0 ] || echo "  <no curve .txt files>"
    echo "--- horae overlay /data/oplus_lib/horae.conf (extracted to bundle current/) ---"
    _ovl="/data/oplus_lib/horae.conf"
    _crypt="$MODDIR/tools/horae_crypt"
    if [ -f "$_ovl" ] && [ -x "$_crypt" ] && [ -n "$BUNDLE_DIR" ]; then
        mkdir -p "$BUNDLE_DIR/current" 2>/dev/null
        _ovl_out="$BUNDLE_DIR/current/horae_overlay.json"
        if "$_crypt" dec "$_ovl" "$_ovl_out" 2>/dev/null && [ -s "$_ovl_out" ]; then
            chmod 0644 "$_ovl_out" 2>/dev/null || true
            echo "  extracted -> current/horae_overlay.json ($(stat -c %s "$_ovl_out" 2>/dev/null || echo '?') bytes)"
        else
            rm -f "$_ovl_out" 2>/dev/null
            echo "  <decrypt failed — copying raw overlay>"
            bundle_copy "$_ovl" "current/horae_overlay.conf" || true
        fi
    elif [ -f "$_ovl" ]; then
        bundle_copy "$_ovl" "current/horae_overlay.conf" || echo "  <overlay present, horae_crypt unavailable>"
    else
        echo "  <no overlay — running on base/ODM config>"
    fi
    echo "--- MTK thermal config (extracted to bundle stock/mtk_thermal/) ---"
    _mtk_idx=0
    for _mtk in /data/vendor/thermal/custom/thermal.conf /vendor/etc/thermal/thermal.conf; do
        if [ -r "$_mtk" ]; then
            _mtk_idx=$((_mtk_idx + 1))
            _mtk_tag=$([ "$_mtk_idx" = "1" ] && echo "custom_thermal.conf" || echo "vendor_thermal.conf")
            echo ">>> $_mtk"
            bundle_copy "$_mtk" "stock/mtk_thermal/$_mtk_tag" || echo "  <copy failed>"
        fi
    done
    echo "--- User backups (gbackup_*) ---"
    ls -1dt "$STATE_DIR"/gbackup_* 2>/dev/null | head -n 5 || echo "  <none>"
} >> "$BODY_TMP"

# ------------------------------------------------------------
# 8. 内核 dmesg、pstore 崩溃残留与模块历史日志（有界提取）
# ------------------------------------------------------------
sec "8. KERNEL DMESG, PSTORE & MODULE LOGS"
{
    echo "--- dmesg (svooc/oplus_chg/horae/thermal, tail 200) ---"
    dmesg 2>/dev/null | grep -iE 'svooc_tune|oplus_chg|vooc|cgcl|puc|horae|thermal_core' | tail -n 200 || echo "<dmesg unavailable>"
    echo "--- runtime voocphy current steps (max_curr/ap_curr/temp_curr/full_limit) ---"
    dmesg 2>/dev/null | grep 'oplus_voocphy_set_fastchg_current:max_curr' | tail -n 12 \
        || echo "  <no voocphy current-step log — charging idle or symbol not hit>"
    for _ps in /sys/fs/pstore/console-ramoops*; do
        [ -r "$_ps" ] || continue
        echo "--- pstore ($_ps, filtered tail 120) ---"
        grep -iE 'svooc_tune|oplus_chg|BUG:|Unable to handle|Oops:|Panic|Call Trace|pc :|lr :' "$_ps" 2>/dev/null | tail -n 120 || echo "<no match>"
    done
    for _lf in "$STATE_DIR"/*.log; do
        [ -f "$_lf" ] || continue
        echo "--- tail -n 80 $_lf ---"
        tail -n 80 "$_lf" 2>/dev/null
    done
} >> "$BODY_TMP"

# ------------------------------------------------------------
# 8b. FAS 内存日志快照（只读模块参数，无 VFS、无落盘、无常驻进程）
# ------------------------------------------------------------
sec "8b. FAS IN-MEMORY LOG SNAPSHOT"
{
    _fasnode="/sys/module/svooc_tune/parameters/fas_log"
    _faslog="/data/adb/horae_policy/fas_capture.log"

    if [ -r "$_fasnode" ]; then
        # 新版内核：日志通过只读参数暴露，单次最多 PAGE_SIZE（取最新尾部）
        echo "--- $_fasnode ---"
        _snap=$(cat "$_fasnode" 2>/dev/null)
        if [ -n "$_snap" ]; then
            printf '%s\n' "$_snap"
        else
            echo "<empty — set FAS_LOG_EN=1 in svooc_tune.conf then reload to record>"
        fi
        echo ""
        echo "  note: 参数单次最多返回 $(( $(getconf PAGESIZE 2>/dev/null || echo 4096) - 1 )) 字节（最新尾部整行）"
        echo "        手动查看最新记录: cat /sys/module/svooc_tune/parameters/fas_log"
    elif [ -r "$_faslog" ]; then
        # 旧版内核（v3.7.2 及以前）：曾用 reload=2 落盘
        echo "--- $_faslog (legacy, tail 300) ---"
        tail -n 300 "$_faslog" 2>/dev/null || echo "<unreadable>"
    else
        echo "<no fas_log node — module not loaded, or kernel too old (needs Horae >= v3.7.3-fixko)>"
    fi
} >> "$BODY_TMP"

# ------------------------------------------------------------
# 组装最终单个 .log 文件（顶部摘要 + 详细诊断正文）
# ------------------------------------------------------------
{
    echo "============================================================"
    echo "  MyHorae Automated Diagnostic & Log Report"
    echo "  Generated: $(date '+%Y-%m-%d %H:%M:%S %z' 2>/dev/null || echo unknown)"
    echo "  Result   : PASS=$PASS_CNT  WARN=$WARN_CNT  FAIL=$FAIL_CNT"
    echo "============================================================"
    printf '%s' "$SUMMARY_LINES"
    cat "$BODY_TMP"
} > "$OUT_LOG"
rm -f "$BODY_TMP" 2>/dev/null

# 确保导出日志对用户态文件管理器可读
chmod 0644 "$OUT_LOG" 2>/dev/null || true

# ------------------------------------------------------------
# 打包为压缩包（含精简 .log + stock/ 原厂适配文件 + current/ 当前配置）
# ------------------------------------------------------------
ARCHIVE=""
_OUT_DIR=$(dirname "$OUT_LOG" 2>/dev/null || echo ".")
_OUT_BASE=$(basename "$OUT_LOG" 2>/dev/null || echo "diag.log")
_OUT_STEM="${_OUT_BASE%.log}"
_ABS_OUT_DIR=$(cd "$_OUT_DIR" 2>/dev/null && pwd)
if [ -n "$BUNDLE_DIR" ] && [ -d "$BUNDLE_DIR" ]; then
    cp -f "$OUT_LOG" "$BUNDLE_DIR/$_OUT_BASE" 2>/dev/null || true
    _PACK_SRC="$BUNDLE_DIR"
else
    _PACK_SRC=""
fi
# 优先：系统 zip（递归打包整个适配包目录）
if [ -n "$_PACK_SRC" ] && [ -n "$_ABS_OUT_DIR" ] && command -v zip >/dev/null 2>&1; then
    _cand="${OUT_LOG%.log}.zip"
    ( cd "$_PACK_SRC" 2>/dev/null && zip -q -r "$_ABS_OUT_DIR/${_OUT_STEM}.zip" . 2>/dev/null ) && [ -s "$_cand" ] && ARCHIVE="$_cand"
    [ -n "$ARCHIVE" ] || rm -f "$_cand" 2>/dev/null
fi
# 兜底 1：busybox zip / busybox tar -czf（Magisk / KSU / APatch 自带 busybox）
if [ -z "$ARCHIVE" ] && [ -n "$_PACK_SRC" ] && [ -n "$_ABS_OUT_DIR" ]; then
    for _bb in /data/adb/ksu/bin/busybox /data/adb/magisk/busybox /data/adb/ap/bin/busybox "$(command -v busybox 2>/dev/null)"; do
        [ -n "$_bb" ] && [ -x "$_bb" ] || continue
        _cand="${OUT_LOG%.log}.zip"
        if ( cd "$_PACK_SRC" 2>/dev/null && "$_bb" zip -q -r "$_ABS_OUT_DIR/${_OUT_STEM}.zip" . 2>/dev/null ) && [ -s "$_cand" ]; then
            ARCHIVE="$_cand"; break
        fi
        rm -f "$_cand" 2>/dev/null
        _cand="${OUT_LOG%.log}.tar.gz"
        if ( cd "$_PACK_SRC" 2>/dev/null && "$_bb" tar -czf "$_ABS_OUT_DIR/${_OUT_STEM}.tar.gz" . 2>/dev/null ) && [ -s "$_cand" ]; then
            ARCHIVE="$_cand"; break
        fi
        rm -f "$_cand" 2>/dev/null
    done
fi
# 兜底 2：系统 tar -czf
if [ -z "$ARCHIVE" ] && [ -n "$_PACK_SRC" ] && [ -n "$_ABS_OUT_DIR" ] && command -v tar >/dev/null 2>&1; then
    _cand="${OUT_LOG%.log}.tar.gz"
    ( cd "$_PACK_SRC" 2>/dev/null && tar -czf "$_ABS_OUT_DIR/${_OUT_STEM}.tar.gz" . 2>/dev/null ) && [ -s "$_cand" ] && ARCHIVE="$_cand"
    [ -n "$ARCHIVE" ] || rm -f "$_cand" 2>/dev/null
fi
# 兜底 3：gzip / busybox gzip 单文件压缩（.log.gz）
if [ -z "$ARCHIVE" ]; then
    _cand="${OUT_LOG}.gz"
    if command -v gzip >/dev/null 2>&1 && gzip -c "$OUT_LOG" > "$_cand" 2>/dev/null && [ -s "$_cand" ]; then
        ARCHIVE="$_cand"
    else
        rm -f "$_cand" 2>/dev/null
        for _bb in /data/adb/ksu/bin/busybox /data/adb/magisk/busybox /data/adb/ap/bin/busybox "$(command -v busybox 2>/dev/null)"; do
            [ -n "$_bb" ] && [ -x "$_bb" ] || continue
            if "$_bb" gzip -c "$OUT_LOG" > "$_cand" 2>/dev/null && [ -s "$_cand" ]; then
                ARCHIVE="$_cand"; break
            fi
            rm -f "$_cand" 2>/dev/null
        done
    fi
fi
[ -n "$BUNDLE_DIR" ] && rm -rf "$BUNDLE_DIR" 2>/dev/null
[ -n "$ARCHIVE" ] && chmod 0644 "$ARCHIVE" 2>/dev/null || true

# 终端回显简洁摘要与日志路径
echo "========================================"
echo "  MyHorae 自动诊断完成"
echo "  PASS=$PASS_CNT  WARN=$WARN_CNT  FAIL=$FAIL_CNT"
echo "========================================"
printf '%s' "$SUMMARY_LINES"
echo "----------------------------------------"
echo "日志文件已生成: $OUT_LOG"
if [ -n "$ARCHIVE" ]; then
    echo "压缩包已生成: $ARCHIVE"
else
    echo "压缩包已生成: <打包失败，仅 .log 可用: $OUT_LOG>"
fi

[ "$FAIL_CNT" -eq 0 ] || exit 1
