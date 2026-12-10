#include "svooc_tune.h"

module_param_cb(enable, &enable_ops, &enable, 0644);
MODULE_PARM_DESC(enable, "1 = enable probing ladder; 0 = stock (default 0)");
module_param_string(cfg_steps, cfg_steps, sizeof(cfg_steps), 0644);
MODULE_PARM_DESC(cfg_steps, "comma-separated temp01:level pairs, e.g. 405:22,415:18,425:15,435:12");
module_param(probe_hold_s, int, 0644);
MODULE_PARM_DESC(probe_hold_s, "seconds to hold before probing higher level");
module_param(hyst_temp, int, 0644);
MODULE_PARM_DESC(hyst_temp, "temperature hysteresis in 0.1C before probing up (default 10 = 1.0C)");
module_param(max_slope, int, 0644);
MODULE_PARM_DESC(max_slope, "max allowed shell_temp slope (0.1C/min) to probe up");
module_param(max_safe_temp, int, 0644);
MODULE_PARM_DESC(max_safe_temp, "fallback to stock when target temp >= max_safe_temp (0.1C, default 470)");
module_param(batt_max_temp, int, 0644);
MODULE_PARM_DESC(batt_max_temp, "fallback to stock when real batt_temp >= batt_max_temp (0.1C, default 480)");
module_param(cool_hyst, int, 0644);
MODULE_PARM_DESC(cool_hyst, "cooldown hysteresis in 0.1C after hitting max_safe_temp/batt_max_temp (default 10 = 1.0C, 0 = off)");
module_param(stop_soc, int, 0644);
MODULE_PARM_DESC(stop_soc, "stop takeover when battery SOC >= stop_soc (1..100, default 80)");
module_param(ap_max_temp, int, 0644);
MODULE_PARM_DESC(ap_max_temp, "ap_ntc spoof ceiling in 0.1C (default 700 = 70.0C, 0 = disabled)");
module_param(bypass_led_on, bool, 0644);
MODULE_PARM_DESC(bypass_led_on, "ignore LED_ON_VOTER screen-on current throttling (default 1)");
module_param(bypass_smart_chg, bool, 0644);
MODULE_PARM_DESC(bypass_smart_chg, "ignore BCC_VOTER / SLOW_CHG_VOTER smart/night throttling (default 1)");
module_param(bypass_full_limit, bool, 0644);
MODULE_PARM_DESC(bypass_full_limit, "conditionally relax voocphy full_limit when vbat < 4320mV and below redlines (default 1)");
module_param(relax_cur_max, bool, 0644);
MODULE_PARM_DESC(relax_cur_max, "allow raising stock voltage-ladder cur_max in low-SOC CC phase (default 0)");
module_param(relax_step, int, 0644);
MODULE_PARM_DESC(relax_step, "max ladder relaxation per poll in 0.1A units (0..50, default 5 = 0.5A)");
module_param(relax_soc_max, int, 0644);
MODULE_PARM_DESC(relax_soc_max, "upper SOC bound for ladder relaxation in percent (default 50)");
module_param(relax_vmargin_mv, int, 0644);
MODULE_PARM_DESC(relax_vmargin_mv, "stop relaxing when vbat exceeds vfull-this margin in mV (default 100, min 30)");
module_param(vbrake_floor_ma, int, 0644);
MODULE_PARM_DESC(vbrake_floor_ma, "absolute voltage-brake current floor in mA (0 = use vbrake_floor_pct, default 0)");
module_param(vbrake_floor_pct, int, 0644);
MODULE_PARM_DESC(vbrake_floor_pct, "voltage-brake floor as percent of hw cap (default 30, 0 disables floor)");
module_param(vbrake_p1, int, 0644);
MODULE_PARM_DESC(vbrake_p1, "voltage-brake band 1 in 0.1% of vfull (default 22 = 2.2%, 0 disables vbrake)");
module_param(vbrake_p2, int, 0644);
MODULE_PARM_DESC(vbrake_p2, "voltage-brake band 2 in 0.1% of vfull (default 29)");
module_param(vbrake_p3, int, 0644);
MODULE_PARM_DESC(vbrake_p3, "voltage-brake band 3 in 0.1% of vfull (default 36)");
module_param(vbrake_p4, int, 0644);
MODULE_PARM_DESC(vbrake_p4, "voltage-brake band 4 in 0.1% of vfull (default 56)");
module_param(vbrake_soc_min, int, 0644);
MODULE_PARM_DESC(vbrake_soc_min, "only enable vbrake above this SOC percent (default 55, 0 = always)");
module_param(ir_comp, bool, 0644);
MODULE_PARM_DESC(ir_comp, "compensate IR drop (v_cell = vbat - ibat*mOhm/1000) before vbrake compare (default N)");
module_param(ir_mohm, int, 0644);
MODULE_PARM_DESC(ir_mohm, "pack internal resistance in mOhm for ir_comp (default 10, 1-80)");
module_param(vbrake_oem_yield, bool, 0644);
MODULE_PARM_DESC(vbrake_oem_yield, "yield vbrake to OEM once its cap drops 20% from session peak (default Y)");
module_param(vfull_fallback_mv, int, 0644);
MODULE_PARM_DESC(vfull_fallback_mv, "last-resort vfull in mV when all sources are stale (0 = fail-open, skip vbrake)");
module_param(hw_cap_max_a, int, 0644);
MODULE_PARM_DESC(hw_cap_max_a, "hard ceiling for hw cap in A (0 = auto from strategy max_level, fallback 25A)");
module_param(ctrl_mode, int, 0644);
MODULE_PARM_DESC(ctrl_mode, "0 = probing power-first mode, 1 = FAS thermal-first closed-loop control (default 1)");
module_param(target_temp, int, 0644);
MODULE_PARM_DESC(target_temp, "closed-loop target steady temperature in 0.1C (350..470, default 440 = 44.0C)");
module_param(pid_profile, int, 0644);
MODULE_PARM_DESC(pid_profile, "closed-loop PID damping profile: 0=eco, 1=balanced, 2=turbo (default)");
module_param(proto_mode, int, 0644);
MODULE_PARM_DESC(proto_mode, "0=stock, 1=disable UFCS, 2=SVOOC/VOOC only, 3=PPS/PD only, 4=UFCS only");
module_param(debug_log, bool, 0644);
MODULE_PARM_DESC(debug_log, "enable rate-limited FAS diagnostic logs in dmesg (0=off, 1=on, default=1)");
module_param_string(cfg_curve, cfg_curve, sizeof(cfg_curve), 0644);
MODULE_PARM_DESC(cfg_curve, "SVOOC curve: temp01:ma[:hyst01],... (empty = legacy cfg_steps)");
module_param_string(cfg_puc_curve, cfg_puc_curve, sizeof(cfg_puc_curve), 0644);
MODULE_PARM_DESC(cfg_puc_curve, "PPS curve: temp01:ma[:hyst01],... (empty = fallback cfg_ufcs_curve/cfg_curve)");
module_param_string(cfg_ufcs_curve, cfg_ufcs_curve, sizeof(cfg_ufcs_curve), 0644);
MODULE_PARM_DESC(cfg_ufcs_curve, "UFCS curve: temp01:ma[:hyst01],... (empty = fallback cfg_puc_curve/cfg_curve)");
module_param_string(cfg_tz_map, cfg_tz_map, sizeof(cfg_tz_map), 0444);
MODULE_PARM_DESC(cfg_tz_map, "thermal zone allowlist name:prio:spoof[,...] (load-time once; spoof only on trusted names)");
module_param(fas_ap_guard_delta, int, 0444);
MODULE_PARM_DESC(fas_ap_guard_delta, "FAS: AP-batt delta to flag external heat in 0.1C (load-time once)");
module_param(fas_ap_guard_abs, int, 0444);
MODULE_PARM_DESC(fas_ap_guard_abs, "FAS: AP absolute temp threshold in 0.1C (load-time once)");
module_param(fas_ap_guard_slope, int, 0444);
MODULE_PARM_DESC(fas_ap_guard_slope, "FAS: AP slope threshold in 0.1C/min (load-time once)");
module_param(fas_cold_delta, int, 0444);
MODULE_PARM_DESC(fas_cold_delta, "FAS: cold-zone判定 target-batt delta in 0.1C (load-time once)");
module_param(fas_spoof_target_d10, int, 0444);
MODULE_PARM_DESC(fas_spoof_target_d10, "FAS: AP zone spoof target in 0.1C (load-time once)");
module_param(fas_win_gap_s, int, 0444);
MODULE_PARM_DESC(fas_win_gap_s, "FAS: thermal window gap reset in seconds (load-time once)");
module_param(fas_log_en, int, 0444);
MODULE_PARM_DESC(fas_log_en, "FAS in-memory ring log: 0=off(no trace, default), 1=record; read via fas_log");
int enable_set(const char *val, const struct kernel_param *kp)
{
	bool v = false;
	int ret;
	unsigned long flags;

	ret = kstrtobool(val, &v);
	if (ret)
		return ret;
	mutex_lock(&psy_poll_mutex);
	if (atomic_read(&g_unloading)) {
		ret = -EBUSY;
		goto out;
	}
	WRITE_ONCE(enable, v);
	/* Module arguments can be parsed before INIT_DELAYED_WORK. */
	if (!psy_poll_ready)
		goto out;
	if (v) {
		mod_delayed_work(system_wq, &psy_poll_dw, 0);
	} else {
		cancel_delayed_work_sync(&psy_poll_dw);
		atomic_set(&g_psy_valid, 0);
		atomic_set(&g_cached_charging, 0);
		atomic_set(&g_safe_bypass, 1);
		atomic_set(&g_cached_vbat, 4500);
		atomic_set(&g_cached_ibat_ma, 0);
		atomic_set(&g_cached_ibus_ma, 0);
		atomic_set(&g_cached_pwr_mw, 0);
		atomic_set(&g_vbat_valid, 0);
		atomic_set(&g_puc_proto, PUC_PROTO_NONE);
		g_unplug_ticks = 0;
		g_bypass_clear_ticks = 0;
		g_had_hard_fault = false;
		atomic_set(&g_ap_tz_prio, 0);
		atomic_set(&g_fault_mask, 0);
		tune_lock(&flags);
		g_pps_seen_max_ma = 0;
		g_ufcs_seen_max_ma = 0;
		g_puc_last_proto = PUC_PROTO_NONE;
		puc_cur_idx = -1;
		if (g_puc.rows_off < 0)
			memset(&g_puc.bounds, 0, sizeof(g_puc.bounds));
		fas_reset_locked();
		tune_unlock(flags);
	}
out:
	mutex_unlock(&psy_poll_mutex);
	return ret;
}

int enable_get(char *buf, const struct kernel_param *kp)
{
	int n = int_str(buf, READ_ONCE(enable) ? 1 : 0);

	buf[n++] = '\n';
	return n;
}

int parse_steps_str(const char *s, struct tune_step *out, int max_n)
{
	int n = 0;
	const char *p = s;

	while (*p && n < max_n) {
		int t = 0, l = 0;
		bool neg = false;

		while (*p == ' ' || *p == ',' || *p == '\n')
			p++;
		if (!*p)
			break;
		if (*p == '-') {
			neg = true;
			p++;
		}
		if (*p < '0' || *p > '9')
			return -EINVAL;
		while (*p >= '0' && *p <= '9')
			t = t * 10 + (*p++ - '0');
		if (neg)
			t = -t;
		if (*p != ':')
			return -EINVAL;
		p++;
		if (*p < '0' || *p > '9')
			return -EINVAL;
		while (*p >= '0' && *p <= '9')
			l = l * 10 + (*p++ - '0');

		if (t < 200 || t > 600 || l < 1 || l > 100)
			return -EINVAL;
		if (n > 0 && t <= out[n - 1].temp_max)
			return -EINVAL; /* 必须严格按温度升序 */

		out[n].temp_max = t;
		out[n].level = l;
		n++;
	}
	return n > 0 ? n : -EINVAL;
}

int parse_curve_str(const char *s, struct curve_tbl *out)
{
	int n = 0;
	const char *p = s;

	out->n_pts = 0;
	while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r')
		p++;
	if (!*p)
		return 0;

	while (*p && n < MAX_CURVE_PTS) {
		int t = 0, ma = 0, hyst = 4;

		while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r')
			p++;
		if (!*p)
			break;
		if (*p < '0' || *p > '9')
			return -EINVAL;
		while (*p >= '0' && *p <= '9')
			t = t * 10 + (*p++ - '0');
		if (*p != ':')
			return -EINVAL;
		p++;
		if (*p < '0' || *p > '9')
			return -EINVAL;
		while (*p >= '0' && *p <= '9')
			ma = ma * 10 + (*p++ - '0');
		if (*p == ':') {
			p++;
			hyst = 0;
			if (*p < '0' || *p > '9')
				return -EINVAL;
			while (*p >= '0' && *p <= '9')
				hyst = hyst * 10 + (*p++ - '0');
		}
		if (t < 200 || t > 600 || ma < 500 || ma > 12000 || hyst < 0 || hyst > 50)
			return -EINVAL;
		if (n > 0 && t <= out->pts[n - 1].temp)
			return -EINVAL;

		out->pts[n].temp = t;
		out->pts[n].ma = ma;
		out->pts[n].hyst = hyst;
		n++;
	}
	out->n_pts = n;
	return n;
}

/* 解析温区白名单字符串：name:prio:spoof[,name:prio:spoof...]
 * name 仅允许 [A-Za-z0-9_-]，长度 1..TZ_NAME_MAX-1；
 * prio 0..9；spoof 0/1。任一非法即整串拒绝（fail-closed）。 */
int parse_tz_map_str(const char *s, struct tz_rule *out, int max_n)
{
	const char *p = s;
	int n = 0;

	while (*p && n < max_n) {
		const char *name;
		int len = 0, prio, spoof;

		while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r')
			p++;
		if (!*p)
			break;
		name = p;
		while (*p && *p != ':' && *p != ',' && *p != ' ' &&
		       *p != '\n' && *p != '\r') {
			char c = *p;

			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			      (c >= '0' && c <= '9') || c == '_' || c == '-'))
				return -EINVAL;
			if (++len >= TZ_NAME_MAX)
				return -EINVAL;
			p++;
		}
		if (!len || *p != ':')
			return -EINVAL;
		p++;
		if (*p < '0' || *p > '9')
			return -EINVAL;
		prio = *p - '0';
		p++;
		if (*p != ':')
			return -EINVAL;
		p++;
		if (*p != '0' && *p != '1')
			return -EINVAL;
		spoof = *p - '0';
		p++;
		if (*p && *p != ',' && *p != ' ' && *p != '\n' && *p != '\r')
			return -EINVAL;

		/*
		 * 逐字节复制而非 memcpy：clang 的 -fsanitize=array-bounds 与
		 * __builtin_object_size 无法证明 len < sizeof(out[n].name)，
		 * 会为 memcpy 插入 __memcpy_chk 失败分支并引用 __warn_printk。
		 * 该符号在 6.12-kmi1/kmi3 等档位没有权威 CRC，会变成无版本符号。
		 */
		{
			int i;

			for (i = 0; i < len; i++)
				out[n].name[i] = name[i];
		}
		out[n].name[len] = '\0';
		out[n].prio = prio;
		out[n].spoof = (bool)spoof;
		n++;
	}
	return n > 0 ? n : -EINVAL;
}

int reload_set(const char *val, const struct kernel_param *kp)
{
	int v = 0, ret = kstrtoint(val, 0, &v);
	struct tune_cfg next;
	struct curve_tbl next_sv, next_puc, next_ufcs;
	unsigned long flags;
	int n, n_sv, n_puc, n_ufcs, i;

	if (ret)
		return ret;
	if (!v)
		return 0;
	/* reload=2 保留兼容位：内核不再落盘（VFS 符号在零售内核不可用），
	 * 日志改由只读参数 fas_log 读取，用户态可轮询或 cat。 */
	if (v == 2) {
		pr_info("svooc_tune: FAS log is available at /sys/module/svooc_tune/parameters/fas_log\n");
		return -EOPNOTSUPP;
	}

	n = parse_steps_str(cfg_steps, next.steps, MAX_CFG_STEPS);
	if (n <= 0) {
		pr_err("svooc_tune: invalid cfg_steps '%s'\n", cfg_steps);
		return -EINVAL;
	}
	n_sv = parse_curve_str(cfg_curve, &next_sv);
	if (n_sv < 0) {
		pr_err("svooc_tune: invalid cfg_curve '%s'\n", cfg_curve);
		return -EINVAL;
	}
	n_puc = parse_curve_str(cfg_puc_curve, &next_puc);
	if (n_puc < 0) {
		pr_err("svooc_tune: invalid cfg_puc_curve '%s'\n", cfg_puc_curve);
		return -EINVAL;
	}
	n_ufcs = parse_curve_str(cfg_ufcs_curve, &next_ufcs);
	if (n_ufcs < 0) {
		pr_err("svooc_tune: invalid cfg_ufcs_curve '%s'\n", cfg_ufcs_curve);
		return -EINVAL;
	}
	next.n_steps = n;
	next.probe_hold_s = clamp(READ_ONCE(probe_hold_s), 2, 120);
	next.hyst_temp = clamp(READ_ONCE(hyst_temp), 1, 30);
	next.max_slope = clamp(READ_ONCE(max_slope), 1, 100);
	next.max_safe_temp = clamp(READ_ONCE(max_safe_temp), 350, 500);
	next.batt_max_temp = clamp(READ_ONCE(batt_max_temp), 380, 520);
	next.cool_hyst = clamp(READ_ONCE(cool_hyst), 0, 100);
	next.stop_soc = clamp(READ_ONCE(stop_soc), 1, 100);
	next.ctrl_mode = clamp(READ_ONCE(ctrl_mode), 0, 1);
	next.target_temp = clamp(READ_ONCE(target_temp), 350, 470);
	if (next.target_temp > next.max_safe_temp - 5)
		next.target_temp = next.max_safe_temp - 5;
	next.pid_profile = clamp(READ_ONCE(pid_profile), 0, 2);

	tune_lock(&flags);
	if (g_cgcl.bounds.ready && g_cgcl.bounds.max_level <= 100) {
		for (i = 0; i < next.n_steps; i++)
			next.steps[i].level = clamp(next.steps[i].level,
						    g_cgcl.bounds.min_level,
						    g_cgcl.bounds.max_level);
	}
	g_active_cfg = next;
	g_svooc_curve = next_sv;
	g_puc_curve = next_puc;
	g_ufcs_curve = next_ufcs;
	sm_cur_idx = -1;
	vp_cur_idx = -1;
	puc_cur_idx = -1;
	g_pps_seen_max_ma = 0;
	g_ufcs_seen_max_ma = 0;
	g_puc_last_proto = PUC_PROTO_NONE;
	if (g_puc.rows_off < 0)
		memset(&g_puc.bounds, 0, sizeof(g_puc.bounds));
	sm_soc_latched = false;
	atomic_set(&sm_stemp_latched, 0);
	atomic_set(&sm_btemp_latched, 0);
	sm_hold_start_ns = 0;
	sm_slope_ts_ns = 0;
	sm_last_slope = 0;
	sm_slope_ready = false;
	sm_last_temp_ts_ns = 0;
	fas_reset_locked();
	tune_unlock(flags);

	pr_info("svooc_tune: hot-reloaded (mode=%d target=%d prof=%d steps=%d sv_curve=%d pps_curve=%d ufcs_curve=%d safe_max=%d batt_max=%d cool=%d stop_soc=%d full=%d)\n",
		next.ctrl_mode, next.target_temp, next.pid_profile,
		next.n_steps, next_sv.n_pts, next_puc.n_pts, next_ufcs.n_pts,
		next.max_safe_temp, next.batt_max_temp, next.cool_hyst, next.stop_soc,
		READ_ONCE(bypass_full_limit) ? 1 : 0);
	return 0;
}

module_param_cb(reload, &reload_ops, NULL, 0200);
MODULE_PARM_DESC(reload, "write 1 to atomically hot-reload config parameters");
int vp_ok_get(char *buf, const struct kernel_param *kp)
{
	int n = int_str(buf, voocphy_kp_ok ? 1 : 0);

	buf[n++] = '\n';
	return n;
}

module_param_cb(vp_ok, &vp_ok_ops, NULL, 0444);
MODULE_PARM_DESC(vp_ok, "read: 1 if oplus_voocphy_set_fastchg_current kprobe is active");
int status_get(char *buf, const struct kernel_param *kp)
{
	int n = 0;
	unsigned long flags;
	int ready, min_l, max_l, smax, idx, ltemp, lout;
	int cmode, ttemp, pprof, fslope, fext, flimit, fieq;

	tune_lock(&flags);
	{
		const struct cgcl_bounds *b = g_cgcl.bounds.ready ? &g_cgcl.bounds : &g_puc.bounds;

		cmode = g_active_cfg.ctrl_mode;
		ttemp = g_active_cfg.target_temp;
		pprof = g_active_cfg.pid_profile;
		ready = (b->ready || voocphy_kp_ok || puc_kp_ok) ? 1 : 0;
		min_l = b->min_level;
		max_l = b->max_level;
		smax = b->safe_temp_max;
	}
	if (cmode == 0) {
		idx = sm_cur_idx;
		fslope = sm_last_slope;
	} else {
		idx = (puc_cur_idx >= 0 && vp_cur_idx < 0) ? puc_cur_idx :
		      (voocphy_kp_ok ? vp_cur_idx : sm_cur_idx);
		fslope = fas_slope;
	}
	ltemp = sm_last_temp;
	lout = sm_last_out;
	fext = fas_ext_heat;
	flimit = atomic_read(&g_safe_bypass) ? LIMIT_SAFE_BYPASS : fas_limit_reason;
	fieq = fas_ieq_ma;
	tune_unlock(flags);

	n += int_str(buf + n, (kp_ok || puc_kp_ok || voocphy_kp_ok) ? 1 : 0);
	buf[n++] = ' ';
	n += int_str(buf + n, ready);
	buf[n++] = ' ';
	n += int_str(buf + n, min_l);
	buf[n++] = ' ';
	n += int_str(buf + n, max_l);
	buf[n++] = ' ';
	n += int_str(buf + n, smax);
	buf[n++] = ' ';
	n += int_str(buf + n, idx);
	buf[n++] = ' ';
	n += int_str(buf + n, ltemp);
	buf[n++] = ' ';
	n += int_str(buf + n, lout);
	buf[n++] = ' ';
	n += int_str(buf + n, atomic_read(&stat_calls));
	buf[n++] = ' ';
	n += int_str(buf + n, atomic_read(&stat_overrides));
	buf[n++] = ' ';
	n += int_str(buf + n, cmode);
	buf[n++] = ' ';
	n += int_str(buf + n, ttemp);
	buf[n++] = ' ';
	n += int_str(buf + n, pprof);
	buf[n++] = ' ';
	n += int_str(buf + n, fslope);
	buf[n++] = ' ';
	n += int_str(buf + n, atomic_read(&g_cached_pwr_mw));
	buf[n++] = ' ';
	n += int_str(buf + n, fext);
	buf[n++] = ' ';
	n += int_str(buf + n, flimit);
	buf[n++] = ' ';
	n += int_str(buf + n, fieq);
	buf[n++] = '\n';
	return n;
}

module_param_cb(status, &status_ops, NULL, 0444);
MODULE_PARM_DESC(status, "read: kp_ok bounds_ready min_lvl max_lvl safe_temp_max cur_idx last_temp last_out calls overrides");
int fas_diag_get(char *buf, const struct kernel_param *kp)
{
	unsigned long flags;
	u64 now_ns = ktime_get_boottime_ns();
	u64 st_ts = (u64)atomic64_read(&g_shell_ts_ns);
	u64 bt_ts = (u64)atomic64_read(&g_btemp_ts_ns);
	u64 ap_ts = (u64)atomic64_read(&g_ap_ts_ns);
	long st_age = (st_ts && now_ns >= st_ts) ? (long)((now_ns - st_ts) / 1000000ULL) : -1L;
	long bt_age = (bt_ts && now_ns >= bt_ts) ? (long)((now_ns - bt_ts) / 1000000ULL) : -1L;
	long ap_age = (ap_ts && now_ns >= ap_ts) ? (long)((now_ns - ap_ts) / 1000000ULL) : -1L;
	int out_ma, ieq_ma, delta, cap_ma, sb, ss, sa, ext, lim, mode, tgt, prof;

	tune_lock(&flags);
	mode = g_active_cfg.ctrl_mode;
	tgt = g_active_cfg.target_temp;
	prof = g_active_cfg.pid_profile;
	out_ma = fas_out_ma;
	ieq_ma = fas_ieq_ma;
	delta = fas_last_delta;
	cap_ma = fas_last_hw_cap_ma;
	sb = ch_batt.slope_d10_per_min;
	ss = ch_shell.slope_d10_per_min;
	sa = ch_ap.slope_d10_per_min;
	ext = fas_ext_heat;
	lim = atomic_read(&g_safe_bypass) ? LIMIT_SAFE_BYPASS : fas_limit_reason;
	tune_unlock(flags);

	return scnprintf(buf, PAGE_SIZE,
		"en=%d chg=%d bypass=%d fault=%#x mode=%d tgt=%d prof=%d "
		"soc=%d vbat=%d/%d ibat=%d dual=%d pwr=%dW "
		"st=%d(%ldms) bt=%d(%ldms) ap=%d(%ldms,p%d) "
		"slope=%d/%d/%d ext=%d lim=%d d=%d out=%d ieq=%d cap=%d "
		"vp_reg=%d vp_ok=%d vp_can=%d\n",
		READ_ONCE(enable) ? 1 : 0, atomic_read(&g_cached_charging),
		atomic_read(&g_safe_bypass), atomic_read(&g_fault_mask),
		mode, tgt, prof,
		atomic_read(&g_cached_soc), atomic_read(&g_cached_vbat), get_vfull_mv(),
		atomic_read(&g_cached_ibat_ma), atomic_read(&g_is_dual_cell),
		atomic_read(&g_cached_pwr_mw) / 1000,
		atomic_read(&g_cached_shell_temp), st_age,
		atomic_read(&g_cached_btemp), bt_age,
		atomic_read(&g_cached_ap_temp), ap_age, atomic_read(&g_ap_tz_prio),
		sb, ss, sa, ext, lim, delta, out_ma, ieq_ma, cap_ma,
		voocphy_registered ? 1 : 0, READ_ONCE(voocphy_kp_ok) ? 1 : 0,
		atomic_read(&g_vp_canary));
}

module_param_cb(fas_diag, &fas_diag_ops, NULL, 0444);
module_param_cb(fas_log, &fas_log_ops, NULL, 0444);
MODULE_PARM_DESC(fas_log, "read: tail of FAS in-memory ring log (requires fas_log_en=1, max PAGE_SIZE per read)");
int hw_raw_get(char *buf, const struct kernel_param *kp)
{
	u64 now = ktime_get_boottime_ns();
	u64 fts = (u64)atomic64_read(&g_fv_max_ts_ns);
	long fv_age = -1;

	if (fts != 0 && now >= fts)
		fv_age = (long)((now - fts) / 1000000000ULL);

	return scnprintf(buf, PAGE_SIZE,
			 "cur_max=%d stock=%d ours=%d target=%d cap=%d "
			 "full_lim=%d temp_curr=%d spec_curr=%d "
			 "vfull=%d vbat=%d soc=%d relax=%d step=%d raise=%d restore=%d vbrake=%d "
			 "cliff=%d ncliff=%d band=%d,%d,%d,%d floor=%d/%d hwmax=%d fb=%d "
			 "fv=%d dv=%d socmin=%d fvage=%lds "
			 "vcell=%d ir=%d/%d peak=%d yld=%d\n",
			 atomic_read(&g_ladder_cur_max), atomic_read(&g_ladder_stock),
			 atomic_read(&g_ladder_ours), atomic_read(&g_ladder_target),
			 atomic_read(&g_ladder_cap),
			 atomic_read(&g_ladder_full), atomic_read(&g_ladder_tempc),
			 atomic_read(&g_ladder_specc),
			 get_vfull_mv(), atomic_read(&g_cached_vbat),
			 atomic_read(&g_cached_soc),
			 READ_ONCE(relax_cur_max) ? 1 : 0, READ_ONCE(relax_step),
			 atomic_read(&stat_ladder_raise), atomic_read(&stat_ladder_restore),
			 atomic_read(&stat_vbrake),
			 atomic_read(&g_cliff_vbat_mv), atomic_read(&stat_cliff),
			 READ_ONCE(vbrake_p1), READ_ONCE(vbrake_p2),
			 READ_ONCE(vbrake_p3), READ_ONCE(vbrake_p4),
			 READ_ONCE(vbrake_floor_ma), READ_ONCE(vbrake_floor_pct),
			 hw_cap_ceiling_100(), READ_ONCE(vfull_fallback_mv),
			 atomic_read(&g_cached_fv_max_mv), atomic_read(&g_design_vfull_mv),
			 READ_ONCE(vbrake_soc_min), fv_age,
			 vcmp_cell_mv(atomic_read(&g_cached_vbat)),
			 READ_ONCE(ir_comp) ? 1 : 0, READ_ONCE(ir_mohm),
			 atomic_read(&g_cap_peak_100), atomic_read(&stat_oem_yield));
}

module_param_cb(hw_raw, &hw_raw_ops, NULL, 0444);
MODULE_PARM_DESC(hw_raw, "read: raw voocphy arbitration values (cur_max/full_lim/temp_curr/spec_curr)");
MODULE_PARM_DESC(fas_diag, "read: human-readable FAS diagnostic snapshot");
