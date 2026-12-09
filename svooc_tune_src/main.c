#include "svooc_tune.h"

bool register_shell_kretprobe(void)
{
	static const char * const cands[] = {
		"oplus_chg_v2:oplus_chglib_get_shell_temp",
		"oplus_chg:oplus_chglib_get_shell_temp",
		"oplus_chglib_get_shell_temp",
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(cands); i++) {
		shell_krp.kp.symbol_name = cands[i];
		shell_krp.kp.addr = NULL;
		shell_krp.kp.flags = 0;
		if (register_kretprobe(&shell_krp) == 0)
			return true;
	}
	return false;
}

bool register_cands_kprobe(struct kprobe *kp, const char * const *cands, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		kp->symbol_name = cands[i];
		kp->addr = NULL;
		kp->flags = 0;
		if (register_kprobe(kp) == 0)
			return true;
	}
	return false;
}

bool register_vote_kprobe(void)
{
	static const char * const cands[] = {
		"oplus_chg_v2:vote",
		"oplus_chg:vote",
		"vote",
	};
	return register_cands_kprobe(&vote_kp, cands, ARRAY_SIZE(cands));
}

void register_cpa_kprobes(void)
{
	static const char * const pow_cands[] = {
		"oplus_chg_v2:oplus_cpa_protocol_set_power",
		"oplus_chg:oplus_cpa_protocol_set_power",
		"oplus_cpa_protocol_set_power",
	};
	static const char * const req_cands[] = {
		"oplus_chg_v2:oplus_cpa_request",
		"oplus_chg:oplus_cpa_request",
		"oplus_cpa_request",
	};

	if (register_cands_kprobe(&cpa_power_kp, pow_cands, ARRAY_SIZE(pow_cands)))
		cpa_power_kp_ok = true;
	if (register_cands_kprobe(&cpa_req_kp, req_cands, ARRAY_SIZE(req_cands)))
		cpa_req_kp_ok = true;
}

bool register_voocphy_kprobe(void)
{
	static const char * const cands[] = {
		"oplus_chg_v2:oplus_voocphy_set_fastchg_current",
		"oplus_chg:oplus_voocphy_set_fastchg_current",
		"oplus_voocphy_set_fastchg_current",
	};
	unsigned long fn;

	fn = lookup_sym_addr(cands, ARRAY_SIZE(cands));
	if (!fn)
		return false;
	if (!scan_voocphy_set_fastchg_current(fn, &g_voocphy))
		return false;
	voocphy_kp.symbol_name = NULL;
	voocphy_kp.addr = (kprobe_opcode_t *)fn;
	voocphy_kp.flags = 0;
	if (register_kprobe(&voocphy_kp) != 0)
		return false;
	pr_info("svooc_tune: voocphy_set_fastchg_current=%px (max=%#x ap=%#x full=%#x temp=%#x spec=%#x expect=%#x)\n",
		(void *)fn, g_voocphy.off_max, g_voocphy.off_ap, g_voocphy.off_full,
		g_voocphy.off_temp, g_voocphy.off_spec, g_voocphy.off_expect);
	return true;
}

void unregister_voocphy_kprobe(void)
{
	if (!voocphy_registered)
		return;
	unregister_kprobe(&voocphy_kp);
	voocphy_registered = false;
	WRITE_ONCE(voocphy_kp_ok, false);
}

int __init svooc_tune_init(void)
{
	static const char * const cgcl_syms[] = {
		"oplus_chg_v2:cgcl_strategy_get_data",
		"oplus_chg:cgcl_strategy_get_data",
		"cgcl_strategy_get_data",
	};
	static const char * const puc2_syms[] = {
		"oplus_chg_v2:puc2_strategy_get_data",
		"oplus_chg:puc2_strategy_get_data",
		"puc2_strategy_get_data",
	};
	static const char * const puc_syms[] = {
		"oplus_chg_v2:puc_strategy_get_data",
		"oplus_chg:puc_strategy_get_data",
		"puc_strategy_get_data",
	};

	INIT_DELAYED_WORK(&psy_poll_dw, psy_poll_fn);

	/* 温区白名单与 FAS 阈值加载时一次性解析（此后只读，无锁读取安全）。
	 * 必须在 tz_krp 注册前完成，避免初始化窗口内 tz_ret 拿到空规则表。 */
	{
		int n_tz = parse_tz_map_str(cfg_tz_map, g_tz_rules, MAX_TZ_RULES);

		if (n_tz > 0)
			WRITE_ONCE(g_tz_rule_count, n_tz);
		else
			pr_warn("svooc_tune: invalid cfg_tz_map '%s', AP zone spoof disabled\n",
				cfg_tz_map);
		fas_ap_guard_delta = clamp(fas_ap_guard_delta, 10, 500);
		fas_ap_guard_abs = clamp(fas_ap_guard_abs, 300, 900);
		fas_ap_guard_slope = clamp(fas_ap_guard_slope, 1, 100);
		fas_cold_delta = clamp(fas_cold_delta, 0, 200);
		fas_spoof_target_d10 = clamp(fas_spoof_target_d10, 200, 600);
		fas_win_gap_s = clamp(fas_win_gap_s, 1, 300);
	}

	if (resolve_strategy_get_data("cgcl_strategy_register",
				      cgcl_syms, ARRAY_SIZE(cgcl_syms),
				      &g_cgcl, false) == 0 &&
	    g_cgcl.gd_addr) {
		cgcl_krp.kp.addr = (kprobe_opcode_t *)g_cgcl.gd_addr;
		if (register_kretprobe(&cgcl_krp) == 0)
			kp_ok = true;
	}

	if ((resolve_strategy_get_data("puc2_strategy_register",
				       puc2_syms, ARRAY_SIZE(puc2_syms),
				       &g_puc, true) == 0 ||
	     resolve_strategy_get_data("puc_strategy_register",
				       puc_syms, ARRAY_SIZE(puc_syms),
				       &g_puc, true) == 0) &&
	    g_puc.gd_addr) {
		puc_krp.kp.addr = (kprobe_opcode_t *)g_puc.gd_addr;
		if (register_kretprobe(&puc_krp) == 0)
			puc_kp_ok = true;
	}

	voocphy_registered = register_voocphy_kprobe();
	if (voocphy_registered)
		WRITE_ONCE(voocphy_kp_ok, true);
	if (register_kretprobe(&tz_krp) == 0)
		tz_kp_ok = true;
	if (register_vote_kprobe())
		vote_kp_ok = true;
	if (register_shell_kretprobe())
		shell_kp_ok = true;
	register_cpa_kprobes();

	if (!kp_ok && !puc_kp_ok && !READ_ONCE(voocphy_kp_ok) && !vote_kp_ok && !shell_kp_ok) {
		unregister_voocphy_kprobe();
		if (cpa_req_kp_ok) {
			unregister_kprobe(&cpa_req_kp);
			cpa_req_kp_ok = false;
		}
		if (cpa_power_kp_ok) {
			unregister_kprobe(&cpa_power_kp);
			cpa_power_kp_ok = false;
		}
		if (tz_kp_ok) {
			unregister_kretprobe(&tz_krp);
			tz_kp_ok = false;
		}
		pr_err("svooc_tune: no compatible charging probes found\n");
		return -ENOENT;
	}

	mutex_lock(&psy_poll_mutex);
	psy_poll_ready = true;
	if (READ_ONCE(enable))
		schedule_delayed_work(&psy_poll_dw, 0);
	mutex_unlock(&psy_poll_mutex);
	pr_info("svooc_tune: ready (enable=%d, ap_max=%d, cgcl=%d, puc=%d, voocphy=%d, vote=%d, shell=%d, cpa=%d/%d, proto=%d, led=%d, smart=%d, full=%d)\n",
		enable ? 1 : 0, READ_ONCE(ap_max_temp),
		kp_ok ? 1 : 0, puc_kp_ok ? 1 : 0, voocphy_kp_ok ? 1 : 0,
		vote_kp_ok ? 1 : 0, shell_kp_ok ? 1 : 0,
		cpa_power_kp_ok ? 1 : 0, cpa_req_kp_ok ? 1 : 0,
		clamp(READ_ONCE(proto_mode), 0, 4),
		bypass_led_on ? 1 : 0, bypass_smart_chg ? 1 : 0,
		bypass_full_limit ? 1 : 0);
	return 0;
}

void __exit svooc_tune_exit(void)
{
	mutex_lock(&psy_poll_mutex);
	atomic_set(&g_unloading, 1);
	psy_poll_ready = false;
	WRITE_ONCE(enable, false);
	cancel_delayed_work_sync(&psy_poll_dw);
	mutex_unlock(&psy_poll_mutex);
	if (cpa_req_kp_ok) {
		unregister_kprobe(&cpa_req_kp);
		cpa_req_kp_ok = false;
	}
	if (cpa_power_kp_ok) {
		unregister_kprobe(&cpa_power_kp);
		cpa_power_kp_ok = false;
	}
	unregister_voocphy_kprobe();
	if (shell_kp_ok) {
		unregister_kretprobe(&shell_krp);
		shell_kp_ok = false;
	}
	if (vote_kp_ok) {
		unregister_kprobe(&vote_kp);
		vote_kp_ok = false;
	}
	if (tz_kp_ok) {
		unregister_kretprobe(&tz_krp);
		tz_kp_ok = false;
	}
	if (puc_kp_ok) {
		unregister_kretprobe(&puc_krp);
		puc_kp_ok = false;
	}
	if (kp_ok) {
		unregister_kretprobe(&cgcl_krp);
		kp_ok = false;
	}
	pr_info("svooc_tune: unloaded (calls=%d overrides=%d)\n",
		atomic_read(&stat_calls), atomic_read(&stat_overrides));
}

module_init(svooc_tune_init);
module_exit(svooc_tune_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Universal OPLUS SVOOC shell_temp probing ladder module");
