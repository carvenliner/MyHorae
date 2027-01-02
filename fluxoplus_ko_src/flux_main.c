/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * flux_main.c — 极简开源 GPL-2.0 内核执行器入口、sysfs 通道与 PSY 生命周期管理
 *
 * 职责：
 *  - 暴露标准 0600/0400 sysfs 参数（enable / cfg / diag / tas_log），零外部非 KMI 符号；
 *  - 拔电自动摘除全部探针、恢复原厂票并清空会话态，实现 0 常驻断点与零残留卸载；
 *  - 周期采样电池/USB PSY 供 L0 物理安全红线与用户态闭环控制使用。
 */
#include "flux_act.h"

bool g_probes_attached;

static DEFINE_MUTEX(g_probe_mutex);
static DEFINE_MUTEX(g_cfg_mutex);
static struct delayed_work g_psy_dw;
static bool g_psy_ready;
static int g_unplug_cnt;
static int g_rehandshake_rc;

void flux_probes_attach(void)
{
	mutex_lock(&g_probe_mutex);
	if (g_probes_attached || atomic_read(&g_unloading))
		goto out;
	flux_patch_probes_attach();
	flux_therm_probes_attach();
	flux_vote_probes_attach();
	WRITE_ONCE(g_probes_attached, true);
	flux_patch_attach_deferred();
out:
	mutex_unlock(&g_probe_mutex);
}

void flux_probes_detach(void)
{
	mutex_lock(&g_probe_mutex);
	if (!g_probes_attached)
		goto out;
	flux_vote_probes_detach();
	flux_therm_probes_detach();
	flux_patch_probes_detach();
	WRITE_ONCE(g_probes_attached, false);
out:
	mutex_unlock(&g_probe_mutex);
}

#if !defined(SVOOC_HOST_TEST) && LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 0)
#define FLUX_SYS_WQ system_percpu_wq
#else
#define FLUX_SYS_WQ system_wq
#endif

void flux_schedule_poll(unsigned long delay_ms)
{
	unsigned long j;

	if (!READ_ONCE(g_psy_ready) || atomic_read(&g_unloading))
		return;
	/* 必须传编译期常量给 msecs_to_jiffies()，避免运行期变量退化为 KMI 快照外的 __msecs_to_jiffies */
	if (delay_ms == 0)
		j = 0;
	else if (delay_ms <= 500)
		j = msecs_to_jiffies(500);
	else if (delay_ms <= 1000)
		j = msecs_to_jiffies(1000);
	else
		j = msecs_to_jiffies(2000);
	mod_delayed_work(FLUX_SYS_WQ, &g_psy_dw, j);
}

static void psy_sample(u64 now_ns, bool *chg_out)
{
	struct power_supply *batt = power_supply_get_by_name("battery");
	struct power_supply *usb = power_supply_get_by_name("usb");
	union power_supply_propval pv;
	bool charging = false;
	int vbat = 0, ibat = 0, vbus = 0, ibus = 0;

	if (batt) {
		if (power_supply_get_property(batt, POWER_SUPPLY_PROP_STATUS, &pv) == 0)
			charging = (pv.intval == POWER_SUPPLY_STATUS_CHARGING);
		if (power_supply_get_property(batt, POWER_SUPPLY_PROP_CAPACITY, &pv) == 0)
			atomic_set(&g_cached_soc, clamp(pv.intval, 0, 100));
		if (power_supply_get_property(batt, POWER_SUPPLY_PROP_TEMP, &pv) == 0) {
			atomic_set(&g_cached_btemp, pv.intval);
			atomic64_set(&g_btemp_ts_ns, (s64)now_ns);
		}
		if (power_supply_get_property(batt, POWER_SUPPLY_PROP_VOLTAGE_NOW, &pv) == 0) {
			vbat = pv.intval > 20000 ? pv.intval / 1000 : pv.intval;
			atomic_set(&g_cached_vbat, vbat);
			atomic_set(&g_vbat_valid, vbat > 2500 ? 1 : 0);
			if (READ_ONCE(g_dual_cell_cfg) < 0 && vbat > 5500)
				atomic_set(&g_is_dual_cell, 1);
		}
		if (power_supply_get_property(batt, POWER_SUPPLY_PROP_CURRENT_NOW, &pv) == 0) {
			int raw_ma = (abs(pv.intval) > 50000) ? (pv.intval / 1000) : pv.intval;

			ibat = abs(raw_ma);
			atomic_set(&g_cached_ibat_ma, ibat);
			atomic_set(&g_cached_ibat_dischg, raw_ma > 500 ? 1 : 0);
		}
		if (power_supply_get_property(batt, POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX, &pv) == 0 &&
		    pv.intval > 3500000)
			atomic_set(&g_cached_fv_max_mv, pv.intval / 1000);
		if (power_supply_get_property(batt, POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN, &pv) == 0 &&
		    pv.intval > 3500000)
			atomic_set(&g_design_vfull_mv, pv.intval / 1000);
		atomic_set(&g_psy_valid, 1);
		power_supply_put(batt);
	}
	if (usb) {
		if (power_supply_get_property(usb, POWER_SUPPLY_PROP_ONLINE, &pv) == 0 && pv.intval > 0)
			charging = true;
		if (power_supply_get_property(usb, POWER_SUPPLY_PROP_VOLTAGE_NOW, &pv) == 0)
			vbus = pv.intval > 30000 ? pv.intval / 1000 : pv.intval;
		if (power_supply_get_property(usb, POWER_SUPPLY_PROP_CURRENT_NOW, &pv) == 0) {
			ibus = abs(pv.intval);
			if (ibus > 20000)
				ibus /= 1000;
		}
		power_supply_put(usb);
	}
	atomic_set(&g_cached_vbus_mv, vbus);
	atomic_set(&g_cached_ibus_ma, ibus);
	atomic_set(&g_cached_pwr_mw, (vbat > 0 && ibat > 0) ? ((vbat * ibat) / 1000) : 0);
	atomic_set(&g_cached_charging, charging ? 1 : 0);
	if (charging)
		act_update_reff(vbat, ibat);
	*chg_out = charging;
}

static void psy_poll_fn(struct work_struct *work)
{
	u64 now_ns = ktime_get_boottime_ns();
	bool charging = false, allow_act;
	int soc, btemp, stemp, ap_t, ap_hot_th, faults = 0, req;
	u64 ap_ts;

	(void)work;
	if (atomic_read(&g_unloading))
		return;
	psy_sample(now_ns, &charging);

	if (!READ_ONCE(g_enable)) {
		if (READ_ONCE(g_probes_attached)) {
			flux_probes_detach();
			flux_vote_replug_hold(false);
			flux_vote_restore_all(true);
		}
		return;
	}

	if (!charging) {
		if (++g_unplug_cnt >= 3) {
			if (READ_ONCE(g_probes_attached)) {
				flux_probes_detach();
				flux_vote_replug_hold(false);
				flux_vote_restore_all(true);
				flux_patch_session_reset();
				act_reset_session(true);
			}
			flux_schedule_poll(3000);
			return;
		}
	} else {
		g_unplug_cnt = 0;
		if (!READ_ONCE(g_probes_attached))
			flux_probes_attach();
		else
			flux_patch_attach_deferred();
	}

	/* L0 物理红线评估（含 AP 传感器过期过温防失明兜底 ap_hot_th） */
	soc = atomic_read(&g_cached_soc);
	btemp = atomic_read(&g_cached_btemp);
	stemp = act_get_fresh_shell_temp(now_ns);
	ap_t = atomic_read(&g_cached_ap_temp);
	ap_ts = (u64)atomic64_read(&g_ap_ts_ns);
	ap_hot_th = READ_ONCE(g_ap_max_temp);

	if (act_temp_cooldown_active(stemp, btemp))
		faults |= FAULT_TEMP_COOLDOWN;
	if (ap_hot_th > 0 && ((ap_t >= ap_hot_th) ||
	    (ap_ts > 0 && now_ns >= ap_ts && (now_ns - ap_ts) > 15000000000ULL && ap_t >= ap_hot_th - 50)))
		faults |= FAULT_AP_OVER_CEIL;
	if (READ_ONCE(g_stop_soc) < 100) {
		if (soc >= READ_ONCE(g_stop_soc))
			atomic_set(&g_sm_soc_latched, 1);
		else if (soc <= READ_ONCE(g_stop_soc) - 3)
			atomic_set(&g_sm_soc_latched, 0);
		if (atomic_read(&g_sm_soc_latched))
			faults |= FAULT_STOP_SOC;
	}
	atomic_set(&g_fault_mask, faults);

	allow_act = charging && !faults && !READ_ONCE(g_soft_pause) && act_wdog_alive(now_ns);
	atomic_set(&g_safe_bypass, (faults & (FAULT_TEMP_COOLDOWN | FAULT_AP_OVER_CEIL)) ? 1 : 0);
	flux_vote_reconcile(allow_act);

	/* 消费用户态下发的一次性动作：1=CPA重握手(VOOC), 2=CPA(UFCS), 3=CPA(PPS), 10=replug_hold, 11=replug_rel */
	req = atomic_xchg(&g_usr_req_action, 0);
	if (req >= 1 && req <= 6)
		g_rehandshake_rc = flux_cpa_trigger_rehandshake(req);
	else if (req == 10)
		flux_vote_replug_hold(true);
	else if (req == 11)
		flux_vote_replug_hold(false);

	flux_schedule_poll(1000);
}

static void apply_kv(const char *k, const char *v)
{
	int iv = 0;

	if (!strcmp(k, "vr")) {
		if (!strcmp(v, "clr"))
			flux_vote_clear_rules();
		else
			flux_vote_add_rule(v);
		return;
	}
	if (!strcmp(k, "vd") || !strcmp(k, "vf")) {
		flux_vote_set_special(k, v);
		return;
	}
	if (!strcmp(k, "tz")) {
		if (!strcmp(v, "clr"))
			flux_therm_clear_rules();
		else
			flux_therm_add_rule(v);
		return;
	}
	if (!strcmp(k, "tz_ex")) {
		flux_therm_set_exempt(v);
		return;
	}
	if (kstrtoint(v, 10, &iv) != 0)
		return;
	if (act_apply_offset_kv(k, iv))
		return;

	if (!strcmp(k, "usr_ma"))
		act_feed_wdog(iv, atomic_read(&g_usr_hb_seq), ktime_get_boottime_ns());
	else if (!strcmp(k, "usr_hb"))
		act_feed_wdog(atomic_read(&g_usr_target_ma), iv, ktime_get_boottime_ns());
	else if (!strcmp(k, "usr_st_max") || !strcmp(k, "usr_stemp"))
		atomic_set(&g_usr_st_clamp_mc, iv > 1000 ? iv : iv * 100);
	else if (!strcmp(k, "usr_st_min"))
		atomic_set(&g_usr_st_min_mc, iv > 1000 ? iv : iv * 100);
	else if (!strcmp(k, "usr_ap_max"))
		atomic_set(&g_usr_ap_clamp_mc, iv > 1000 ? iv : iv * 100);
	else if (!strcmp(k, "usr_se"))      atomic_set(&g_usr_soft_exit, iv ? 1 : 0);
	else if (!strcmp(k, "usr_se_pct"))  atomic_set(&g_usr_se_pct, clamp(iv, 0, 100));
	else if (!strcmp(k, "usr_ext"))     atomic_set(&g_usr_ext_heat, clamp(iv, 0, 2));
	else if (!strcmp(k, "usr_lim"))     atomic_set(&g_usr_lim_reason, clamp(iv, 0, 10));
	else if (!strcmp(k, "usr_ieq"))     atomic_set(&g_usr_ieq_ma, clamp(iv, 0, 20000));
	else if (!strcmp(k, "usr_slope"))   atomic_set(&g_usr_slope, clamp(iv, -200, 200));
	else if (!strcmp(k, "usr_osc"))     atomic_set(&g_usr_osc_lvl, clamp(iv, 0, 3));
	else if (!strcmp(k, "usr_opk"))     atomic_set(&g_usr_osc_pk, clamp(iv, 0, 20000));
	else if (!strcmp(k, "usr_otr"))     atomic_set(&g_usr_osc_tr, clamp(iv, 0, 20000));
	else if (!strcmp(k, "usr_omd"))     atomic_set(&g_usr_osc_md, clamp(iv, 0, 20000));
	else if (!strcmp(k, "usr_wup"))     atomic_set(&g_usr_wup_s, clamp(iv, 0, 60));
	else if (!strcmp(k, "usr_fcl_r"))   atomic_set(&g_usr_fcl_rescue_ma, clamp(iv, 0, 15000));
	else if (!strcmp(k, "usr_vp_fcl"))  atomic_set(&g_usr_vp_fcl_100, clamp(iv, 0, 250));
	else if (!strcmp(k, "usr_ti_lo"))   atomic_set(&g_usr_t_ibat_lo, clamp(iv, 0, 25000));
	else if (!strcmp(k, "usr_ti_hi"))   atomic_set(&g_usr_t_ibat_hi, clamp(iv, 0, 25000));
	else if (!strcmp(k, "usr_act"))     atomic_set(&g_usr_req_action, iv);
	else if (!strcmp(k, "safe"))        WRITE_ONCE(g_max_safe_temp, clamp(iv, 400, 600));
	else if (!strcmp(k, "bmax"))        WRITE_ONCE(g_batt_max_temp, clamp(iv, 380, 520));
	else if (!strcmp(k, "soc"))         WRITE_ONCE(g_stop_soc, clamp(iv, 50, 100));
	else if (!strcmp(k, "ap"))          WRITE_ONCE(g_ap_max_temp, clamp(iv, 0, 950));
	else if (!strcmp(k, "wfv"))         WRITE_ONCE(g_bypass_wfv, iv & WFV_MASK_ALL);
	else if (!strcmp(k, "led"))         WRITE_ONCE(g_bypass_led, iv != 0);
	else if (!strcmp(k, "smart"))       WRITE_ONCE(g_bypass_smart, iv != 0);
	else if (!strcmp(k, "rcur"))        WRITE_ONCE(g_relax_cur_max, iv != 0);
	else if (!strcmp(k, "proto"))       WRITE_ONCE(g_proto_mode, clamp(iv, 0, 4));
	else if (!strcmp(k, "max_pwr"))     WRITE_ONCE(g_max_pwr_w, clamp(iv, 0, 300));
	else if (!strcmp(k, "cool"))        WRITE_ONCE(g_cool_hyst, clamp(iv, 0, 100));
	else if (!strcmp(k, "full"))        WRITE_ONCE(g_full_soc, clamp(iv, 50, 100));
	else if (!strcmp(k, "hwmax"))       WRITE_ONCE(g_hw_cap_max_a, clamp(iv, 5, 25));
	else if (!strcmp(k, "mode"))        WRITE_ONCE(g_ctrl_mode, iv == 2 ? 2 : 1);
	else if (!strcmp(k, "tgt"))         WRITE_ONCE(g_target_temp, clamp(iv, 350, 520));
	else if (!strcmp(k, "prof"))        WRITE_ONCE(g_pid_prof, clamp(iv, 0, 2));
	else if (!strcmp(k, "st_ctrl"))     WRITE_ONCE(g_use_shell_ctrl, iv != 0 ? 1 : 0);
	else if (!strcmp(k, "extg"))        WRITE_ONCE(g_ext_guard, iv != 0 ? 1 : 0);
	else if (!strcmp(k, "dbg"))         WRITE_ONCE(g_debug, iv != 0);
	else if (!strcmp(k, "log_en"))      WRITE_ONCE(g_tas_log_en, iv != 0);
	else if (!strcmp(k, "pause"))       WRITE_ONCE(g_soft_pause, iv != 0);
	else if (!strcmp(k, "v1"))          WRITE_ONCE(g_chg_v1, iv != 0);
	else if (!strcmp(k, "adsp"))        WRITE_ONCE(g_adsp_v1_cfg, iv != 0);
	else if (!strcmp(k, "dual")) {
		WRITE_ONCE(g_dual_cell_cfg, clamp(iv, -1, 1));
		if (iv >= 0)
			atomic_set(&g_is_dual_cell, iv ? 1 : 0);
	}
}

/* 独立 noinline 辅助：避免把 192B 行缓冲叠加进 cfg_set 栈帧 */
static noinline void act_log_hb_snapshot(void)
{
	char line[192];
	int reff = atomic_read(&g_reff_mohm);
	int len;

	if (reff <= 0)
		reff = atomic_read(&g_soft_full_dv_100) * 10;
	len = scnprintf(line, sizeof(line),
		"hb=%d mode=%d st=%d bt=%d ap=%d vbat=%d ibat=%d soc=%d "
		"usr=%d out=%d cap=%d full=%d lim=%d ext=%d slope=%d vg=%d reff=%d\n",
		atomic_read(&g_usr_hb_seq), READ_ONCE(g_ctrl_mode),
		atomic_read(&g_cached_shell_temp), atomic_read(&g_cached_btemp),
		atomic_read(&g_cached_ap_temp), atomic_read(&g_cached_vbat),
		atomic_read(&g_cached_ibat_ma), atomic_read(&g_cached_soc),
		atomic_read(&g_usr_target_ma), atomic_read(&g_act_out_ma),
		atomic_read(&g_ladder_cap) * 100, atomic_read(&g_ladder_full) * 100,
		atomic_read(&g_usr_lim_reason), atomic_read(&g_usr_ext_heat),
		atomic_read(&g_usr_slope), atomic_read(&g_act_vguard), reff);
	if (len > 0)
		act_log_str(line, len);
}

int cfg_set(const char *val, const struct kernel_param *kp)
{
	char tok[96];
	const char *p = val;
	bool saw_hb = false;

	(void)kp;
	if (!val)
		return -EINVAL;
	mutex_lock(&g_cfg_mutex);
	while (*p) {
		size_t n = 0;
		char *eq;

		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			p++;
		if (!*p)
			break;
		while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
			if (n < sizeof(tok) - 1)
				tok[n++] = *p;
			p++;
		}
		tok[n] = '\0';
		eq = (char *)act_strchr(tok, '=');
		if (eq && eq != tok) {
			*eq = '\0';
			if (!strcmp(tok, "usr_hb"))
				saw_hb = true;
			apply_kv(tok, eq + 1);
		}
	}
	if (saw_hb && READ_ONCE(g_tas_log_en))
		act_log_hb_snapshot();
	mutex_unlock(&g_cfg_mutex);
	return 0;
}

int cfg_get(char *buf, const struct kernel_param *kp)
{
	(void)kp;
	return scnprintf(buf, PAGE_SIZE,
		"safe=%d bmax=%d soc=%d ap=%d led=%d smart=%d wfv=%d extg=%d st_ctrl=%d full=%d cool=%d "
		"dbg=%d log_en=%d rcur=%d mode=%d tgt=%d prof=%d proto=%d max_pwr=%d v1=%d adsp=%d dual=%d\n",
		READ_ONCE(g_max_safe_temp), READ_ONCE(g_batt_max_temp), READ_ONCE(g_stop_soc),
		READ_ONCE(g_ap_max_temp), READ_ONCE(g_bypass_led) ? 1 : 0,
		READ_ONCE(g_bypass_smart) ? 1 : 0, READ_ONCE(g_bypass_wfv),
		READ_ONCE(g_ext_guard), READ_ONCE(g_use_shell_ctrl), READ_ONCE(g_full_soc),
		READ_ONCE(g_cool_hyst), READ_ONCE(g_debug) ? 1 : 0,
		READ_ONCE(g_tas_log_en) ? 1 : 0, READ_ONCE(g_relax_cur_max) ? 1 : 0,
		READ_ONCE(g_ctrl_mode), READ_ONCE(g_target_temp), READ_ONCE(g_pid_prof),
		READ_ONCE(g_proto_mode), READ_ONCE(g_max_pwr_w), READ_ONCE(g_chg_v1) ? 1 : 0,
		READ_ONCE(g_adsp_v1_cfg) ? 1 : 0, READ_ONCE(g_dual_cell_cfg));
}

int enable_set(const char *val, const struct kernel_param *kp)
{
	bool want = false;

	(void)kp;
	if (!val || kstrtobool(val, &want) != 0)
		return -EINVAL;
	WRITE_ONCE(g_enable, want);
	if (!want) {
		atomic_set(&g_safe_bypass, 1);
		act_clear_wdog();
		flux_probes_detach();
		flux_vote_replug_hold(false);
		flux_vote_restore_all(true);
	} else {
		flux_schedule_poll(0);
	}
	return 0;
}

int enable_get(char *buf, const struct kernel_param *kp)
{
	(void)kp;
	return scnprintf(buf, PAGE_SIZE, "%d\n", READ_ONCE(g_enable) ? 1 : 0);
}

int diag_get(char *buf, const struct kernel_param *kp)
{
	u64 now_ns = ktime_get_boottime_ns();
	u64 st_ts = (u64)atomic64_read(&g_shell_ts_ns);
	u64 bt_ts = (u64)atomic64_read(&g_btemp_ts_ns);
	u64 ap_ts = (u64)atomic64_read(&g_ap_ts_ns);
	long st_age = (st_ts && now_ns >= st_ts) ? (long)((now_ns - st_ts) / 1000000ULL) : -1L;
	long bt_age = (bt_ts && now_ns >= bt_ts) ? (long)((now_ns - bt_ts) / 1000000ULL) : -1L;
	long ap_age = (ap_ts && now_ns >= ap_ts) ? (long)((now_ns - ap_ts) / 1000000ULL) : -1L;
	const char *ap_st = "MISSING";
	int ap_t = atomic_read(&g_cached_ap_temp), ap_c = READ_ONCE(g_ap_max_temp);
	int ready = (g_kp_vp_ok || g_kp_cgcl_ok || g_kp_puc_ok || g_kp_puc2_ok || g_kp_adsp_bcc_ok) ? 1 : 0;
	int out_ma = atomic_read(&g_act_out_ma), ieq = atomic_read(&g_usr_ieq_ma);
	int n = 0;

	(void)kp;
	if (atomic64_read(&g_ap_tz_ptr) && ap_ts)
		ap_st = (ap_age < 0 || ap_age > 15000) ? "STALE" :
			((ap_c > 0 && ap_t >= ap_c) ? "OVER_LIMIT" : "VALID");

	n += scnprintf(buf + n, PAGE_SIZE - n,
		"status: %d %d 500 15000 550 0 %d %d %d %d %d %d %d %d %d %d %d %d\n",
		ready, ready, atomic_read(&g_cached_btemp), out_ma,
		atomic_read(&stat_calls), atomic_read(&stat_overrides),
		READ_ONCE(g_ctrl_mode), READ_ONCE(g_target_temp), READ_ONCE(g_pid_prof),
		atomic_read(&g_usr_slope), atomic_read(&g_cached_pwr_mw),
		atomic_read(&g_usr_ext_heat), atomic_read(&g_usr_lim_reason), ieq);

	n += scnprintf(buf + n, PAGE_SIZE - n,
		"tas: en=%d chg=%d bypass=%d fault=%#x mode=%d tgt=%d prof=%d "
		"soc=%d vbat=%d/%d ibat=%d dual=%d pwr=%dW "
		"st=%d(%ldms) bt=%d(%ldms) ap=%d(%ldms,p%d) "
		"slope=%d/0/0 ext=%d lim=%d d=0 out=%d ieq=%d cap=%d "
		"vp_reg=%d vp_ok=%d vp_can=%d att=%d ap_tz=%s ap_sp=%d ap_st=%s tz_sp=%d\n",
		READ_ONCE(g_enable) ? 1 : 0, atomic_read(&g_cached_charging),
		atomic_read(&g_safe_bypass), atomic_read(&g_fault_mask),
		READ_ONCE(g_ctrl_mode), READ_ONCE(g_target_temp), READ_ONCE(g_pid_prof),
		atomic_read(&g_cached_soc), atomic_read(&g_cached_vbat), act_get_vfull_mv(),
		atomic_read(&g_cached_ibat_ma), atomic_read(&g_is_dual_cell),
		atomic_read(&g_cached_pwr_mw) / 1000,
		atomic_read(&g_cached_shell_temp), st_age, atomic_read(&g_cached_btemp), bt_age,
		ap_t, ap_age, atomic_read(&g_ap_tz_prio), atomic_read(&g_usr_slope),
		atomic_read(&g_usr_ext_heat), atomic_read(&g_usr_lim_reason), out_ma, ieq,
		atomic_read(&g_ladder_cap) * 100, g_kp_vp_ok ? 1 : 0, g_kp_vp_ok ? 1 : 0,
		atomic_read(&g_vp_canary), g_probes_attached ? 1 : 0,
		g_ap_tz_name[0] ? g_ap_tz_name : "none",
		atomic_read(&g_ap_tz_spoof), ap_st, atomic_read(&stat_tz_spoof));

	n += scnprintf(buf + n, PAGE_SIZE - n,
		"hw: cur_max=%d stock=%d ours=%d target=%d cap=%d full_lim=%d temp_curr=%d spec_curr=%d "
		"vfull=%d vbat=%d soc=%d relax=%d vbrake=%d hwmax=%d fv=%d dv=%d wup=%d "
		"reff=%d vcut=%d tail=%d vg=%d sfull=%d v1=%d vn=%d sfdv=%d pcc_en=%d pcc=%d abi=%d build=%s\n",
		atomic_read(&g_ladder_cur_max), atomic_read(&g_ladder_stock),
		atomic_read(&g_ladder_ours), atomic_read(&g_ladder_target),
		atomic_read(&g_ladder_cap), atomic_read(&g_ladder_full),
		atomic_read(&g_ladder_tempc), atomic_read(&g_ladder_specc),
		act_get_vfull_mv(), atomic_read(&g_cached_vbat), atomic_read(&g_cached_soc),
		READ_ONCE(g_relax_cur_max) ? 1 : 0, atomic_read(&stat_vbrake),
		act_hw_cap_ceil_100(), atomic_read(&g_cached_fv_max_mv),
		atomic_read(&g_design_vfull_mv), atomic_read(&g_usr_wup_s),
		atomic_read(&g_reff_mohm) > 0 ? atomic_read(&g_reff_mohm)
					      : (atomic_read(&g_soft_full_dv_100) * 10),
		act_get_vcut_mv(now_ns), atomic_read(&g_cached_tail_ma), atomic_read(&g_act_vguard),
		atomic_read(&g_soft_full_100), atomic_read(&g_cached_v1time_mv),
		atomic_read(&g_cached_vntime_mv), atomic_read(&g_soft_full_dv_100),
		atomic_read(&g_ladder_pcc_en), atomic_read(&g_ladder_pcc),
		SVOOC_DIAG_ABI, SVOOC_BUILD_STAMP_STR);

	n += scnprintf(buf + n, PAGE_SIZE - n,
		"act: mode=thin_gpl usr_ma=%d act_out=%d wdog=%d hb=%d vguard=%d st_clmp=%d vp_init=%d fcl_wp=%d ufcs_fcl=%d fcl_hit=%d vp_fcl_r=%d ti=%d..%d\n"
		"soft: state=%d pct=%d rh_tot=%d rh_rc=%d pause=%d st_ctrl=%d\n"
		"ripple: valid=0 n=0 vbus=%d osc=%d/%d/%d/%d\n",
		atomic_read(&g_usr_target_ma), out_ma, act_wdog_alive(now_ns) ? 1 : 0,
		atomic_read(&g_usr_hb_seq), atomic_read(&g_act_vguard),
		atomic_read(&g_usr_st_clamp_mc), atomic_read(&g_vp_init_sent),
		atomic_read(&g_fcl_warm_poisoned), atomic_read(&g_ufcs_fcl_cap_ma),
		atomic_read(&g_fcl_hit_seq), atomic_read(&g_usr_vp_fcl_100),
		atomic_read(&g_usr_t_ibat_lo), atomic_read(&g_usr_t_ibat_hi),
		atomic_read(&g_usr_soft_exit), atomic_read(&g_usr_se_pct),
		atomic_read(&stat_rehandshake), g_rehandshake_rc,
		READ_ONCE(g_soft_pause) ? 1 : 0, READ_ONCE(g_use_shell_ctrl),
		atomic_read(&g_cached_vbus_mv), atomic_read(&g_usr_osc_lvl),
		atomic_read(&g_usr_osc_pk), atomic_read(&g_usr_osc_tr), atomic_read(&g_usr_osc_md));

	n += scnprintf(buf + n, PAGE_SIZE - n,
		"wfv: en=%d can=%d ov=%d vol_kp=%d fcl_kp=%d gfcl_kp=%d sw_al=%d i2_f=%d\n"
		"tfg: kp=%d temp=%d act=%d cnt=%d\n"
		"adsp: cfg=%d bcc_kp=%d cd_kp=%d calls=%d bcc=%d out=%d cd=%d cd_ov=%d\n",
		READ_ONCE(g_bypass_wfv), atomic_read(&g_fv_canary), atomic_read(&stat_fv_ov),
		g_kp_vol_ok ? 1 : 0, g_kp_fcl_ok ? 1 : 0, g_kp_gauge_fcl_ok ? 1 : 0,
		atomic_read(&stat_fcl_sw_align), atomic_read(&stat_fcl_i2_filt),
		g_kp_tfg_ok ? 1 : 0, atomic_read(&g_cached_tfg_temp),
		atomic_read(&g_tfg_derate_act), atomic_read(&stat_tfg_derate),
		READ_ONCE(g_adsp_v1_cfg) ? 1 : 0, g_kp_adsp_bcc_ok ? 1 : 0,
		g_kp_adsp_cool_ok ? 1 : 0, atomic_read(&stat_adsp_calls),
		atomic_read(&g_adsp_bcc_orig_100), atomic_read(&g_adsp_bcc_out_100),
		atomic_read(&g_adsp_cool_orig), atomic_read(&stat_adsp_cool_ov));
	return n;
}

static const struct kernel_param_ops g_en_ops __maybe_unused   = { .set = enable_set, .get = enable_get };
static const struct kernel_param_ops g_cfg_ops __maybe_unused  = { .set = cfg_set,    .get = cfg_get };
static const struct kernel_param_ops g_diag_ops __maybe_unused = { .get = diag_get };
static const struct kernel_param_ops g_log_ops __maybe_unused  = { .get = tas_log_get };

module_param_cb(enable,  &g_en_ops,   &g_enable, 0600);
module_param_cb(cfg,     &g_cfg_ops,  NULL,      0600);
module_param_cb(diag,    &g_diag_ops, NULL,      0400);
module_param_cb(tas_log, &g_log_ops,  NULL,      0400);

int __init fluxoplus_init(void)
{
	INIT_DELAYED_WORK(&g_psy_dw, psy_poll_fn);
	flux_patch_resolve_all();
	if (!READ_ONCE(g_chg_v1))
		flux_vote_resolve_syms();
	flux_probes_attach();
	if (!g_kp_vp_ok && !g_kp_cgcl_ok && !g_kp_puc_ok && !g_kp_puc2_ok && !g_kp_adsp_bcc_ok) {
		flux_probes_detach();
		pr_err("fluxoplus: no compatible charging probes found\n");
		return -ENOENT;
	}
	if (!READ_ONCE(g_enable))
		flux_probes_detach();
	WRITE_ONCE(g_psy_ready, true);
	if (READ_ONCE(g_enable))
		flux_schedule_poll(0);
	sv_dbg_info("fluxoplus: ready build=%s stack=%s\n",
		    SVOOC_BUILD_STAMP_STR, READ_ONCE(g_chg_v1) ? "v1" : "v2");
	return 0;
}

void __exit fluxoplus_exit(void)
{
	u64 t0 = ktime_get_boottime_ns();

	atomic_set(&g_unloading, 1);
	WRITE_ONCE(g_psy_ready, false);
	WRITE_ONCE(g_enable, false);
	atomic_set(&g_safe_bypass, 1);
	smp_mb();
	while ((vp_is_inflight() || fv_is_inflight()) &&
	       (ktime_get_boottime_ns() - t0) < 50000000ULL)
		cpu_relax();
	flux_probes_detach();
	cancel_delayed_work_sync(&g_psy_dw);
	flux_vote_replug_hold(false);
	puc_vbat_guard_restore();
	flux_vote_restore_all(true);
}

module_init(fluxoplus_init);
module_exit(fluxoplus_exit);
MODULE_LICENSE("GPL");
MODULE_INFO(build_stamp, SVOOC_BUILD_STAMP_STR);
MODULE_DESCRIPTION("FluxOplus thin GPL-2.0 data-driven charging actuator");
