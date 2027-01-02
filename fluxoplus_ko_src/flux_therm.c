/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * flux_therm.c — 通用内核态热传感采集与区间钳位执行器
 *
 * 设计边界：
 *  - 温区匹配前缀与豁免进程名均由闭源用户态 fluxd 经 cfg 下发；
 *  - 仅在内核线程上下文 (!current->mm) 执行壳温钳位，用户态始终读取真实温度；
 *  - 90s 软退出回归斜坡与温控目标计算全部由 fluxd 完成后下发 usr_st_max/min。
 */
#include "flux_act.h"

struct tz_ctx {
	struct thermal_zone_device *tz;
	int *temp;
	u8  kind;
	u8  slot;
};

struct tfg_ctx {
	int *temp;
};

char g_ap_tz_name[TZ_ABI_TYPE_LEN];
bool g_kp_tz_ok, g_kp_shell_ok, g_kp_tfg_ok;

static DEFINE_RAW_SPINLOCK(g_tz_lock);
static struct act_tz_rule g_tz_rules[MAX_TZ_RULES];
static int  g_tz_rule_cnt;
static char g_tz_exempt_comm[16] = "horae";
static int  g_sh_vals[3] = { TEMP_INVALID, TEMP_INVALID, TEMP_INVALID };
static u64  g_sh_ts[3];

void flux_therm_clear_rules(void)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&g_tz_lock, flags);
	g_tz_rule_cnt = 0;
	raw_spin_unlock_irqrestore(&g_tz_lock, flags);
}

/* 解析 tz=<prefix>:<kind>:<prio>（kind: 1=AP, 2=SHELL） */
bool flux_therm_add_rule(const char *spec)
{
	const char *p1, *p2;
	int kind = 0, prio = 0;
	size_t plen;
	unsigned long flags;

	if (!spec || !*spec)
		return false;
	p1 = act_strchr(spec, ':');
	if (!p1)
		return false;
	p2 = act_strchr(p1 + 1, ':');
	if (!p2)
		return false;
	plen = (size_t)(p1 - spec);
	if (plen == 0 || plen >= TZ_ABI_TYPE_LEN)
		return false;
	if (kstrtoint(p2 + 1, 10, &prio) != 0)
		return false;
	kind = p1[1] - '0';
	if (kind != TZ_KIND_AP && kind != TZ_KIND_SHELL)
		return false;

	raw_spin_lock_irqsave(&g_tz_lock, flags);
	if (g_tz_rule_cnt < MAX_TZ_RULES) {
		struct act_tz_rule *r = &g_tz_rules[g_tz_rule_cnt++];

		act_copy_bytes(r->prefix, spec, plen);
		r->prefix[plen] = '\0';
		r->kind = (u8)kind;
		r->prio = (u8)clamp(prio, 0, 15);
	}
	raw_spin_unlock_irqrestore(&g_tz_lock, flags);
	return true;
}

void flux_therm_set_exempt(const char *comm)
{
	unsigned long flags;
	size_t n;

	if (!comm)
		return;
	n = min_t(size_t, act_strlen(comm), sizeof(g_tz_exempt_comm) - 1);
	raw_spin_lock_irqsave(&g_tz_lock, flags);
	act_copy_bytes(g_tz_exempt_comm, comm, n);
	g_tz_exempt_comm[n] = '\0';
	raw_spin_unlock_irqrestore(&g_tz_lock, flags);
}

void flux_therm_reset_ap(void)
{
	unsigned long flags;

	atomic64_set(&g_ap_tz_ptr, 0);
	atomic_set(&g_ap_tz_prio, 0);
	atomic_set(&g_ap_tz_spoof, 0);
	raw_spin_lock_irqsave(&g_tz_lock, flags);
	g_ap_tz_name[0] = '\0';
	raw_spin_unlock_irqrestore(&g_tz_lock, flags);
}

static bool tz_caller_exempt(void)
{
	struct task_struct *leader;
	char ex[16];
	unsigned long flags;

	if (!current->mm)
		return false;
	raw_spin_lock_irqsave(&g_tz_lock, flags);
	act_copy_bytes(ex, g_tz_exempt_comm, sizeof(ex));
	raw_spin_unlock_irqrestore(&g_tz_lock, flags);
	if (!ex[0])
		return false;
	if (strcmp(current->comm, ex) == 0)
		return true;
	leader = READ_ONCE(current->group_leader);
	return leader && leader != current && strcmp(leader->comm, ex) == 0;
}

static bool tz_classify(const char *name, u8 *kind_out, u8 *prio_out)
{
	unsigned long flags;
	int i;
	bool hit = false;

	raw_spin_lock_irqsave(&g_tz_lock, flags);
	for (i = 0; i < g_tz_rule_cnt; i++) {
		size_t plen = act_strlen(g_tz_rules[i].prefix);

		if (plen > 0 && act_strncmp(name, g_tz_rules[i].prefix, plen) == 0) {
			*kind_out = g_tz_rules[i].kind;
			*prio_out = g_tz_rules[i].prio;
			hit = true;
			break;
		}
	}
	raw_spin_unlock_irqrestore(&g_tz_lock, flags);
	return hit;
}

/*
 * 跨 5.10–6.12 通用读取 thermal_zone->type：
 * 6.10+ 起 struct thermal_zone_device 从 <linux/thermal.h> 隐藏为不透明结构，
 * 而 thermal_zone_device_type() 不在旧 KMI/6.12 kmi1/kmi3 快照中。
 * 其前缀 `int id; char type[20];` 在 5.10–6.12 冻结不变，偏移固定为 TZ_ABI_TYPE_OFF(4)。
 */
static bool tz_type_name(const struct thermal_zone_device *tz, char *out)
{
	int i;

	if (!kaddr_valid((unsigned long)tz))
		return false;
	if (rd_str(out, (const char *)tz + TZ_ABI_TYPE_OFF, TZ_ABI_TYPE_LEN) != 0)
		return false;
	out[TZ_ABI_TYPE_LEN - 1] = '\0';
	for (i = 0; i < TZ_ABI_TYPE_LEN - 1 && out[i]; i++) {
		if (out[i] < 0x20 || out[i] > 0x7e)
			return false;
	}
	return i > 0;
}

ACT_TESTABLE int tz_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct tz_ctx *ctx = (struct tz_ctx *)ri->data;
	char name[TZ_ABI_TYPE_LEN];

	ctx->tz = (struct thermal_zone_device *)(unsigned long)regs->regs[0];
	ctx->temp = (int *)(unsigned long)regs->regs[1];
	ctx->kind = TZ_KIND_NONE;
	ctx->slot = 0;
	if (!kaddr_valid((unsigned long)ctx->tz) || !kaddr_valid((unsigned long)ctx->temp))
		return 0;
	if (tz_type_name(ctx->tz, name))
		tz_classify(name, &ctx->kind, &ctx->slot);
	return 0;
}

ACT_TESTABLE int tz_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct tz_ctx *ctx = (struct tz_ctx *)ri->data;
	u64 now_ns;
	int t_mc, d10;

	if (regs_return_value(regs) != 0 || ctx->kind == TZ_KIND_NONE ||
	    !kaddr_valid((unsigned long)ctx->temp))
		return 0;
	t_mc = READ_ONCE(*ctx->temp);
	d10 = (t_mc >= 0) ? ((t_mc + 50) / 100) : ((t_mc - 50) / 100);
	now_ns = ktime_get_boottime_ns();

	if (ctx->kind == TZ_KIND_SHELL && ctx->slot < 3 && temp_d10_valid(d10)) {
		unsigned long flags;
		int i, max_t = TEMP_INVALID;
		bool has_max = false;

		raw_spin_lock_irqsave(&g_tz_lock, flags);
		g_sh_vals[ctx->slot] = d10;
		g_sh_ts[ctx->slot] = now_ns;
		for (i = 0; i < 3; i++) {
			if (g_sh_ts[i] && now_ns >= g_sh_ts[i] &&
			    (now_ns - g_sh_ts[i]) < 10000000000ULL &&
			    temp_d10_valid(g_sh_vals[i]) && (!has_max || g_sh_vals[i] > max_t)) {
				max_t = g_sh_vals[i];
				has_max = true;
			}
		}
		raw_spin_unlock_irqrestore(&g_tz_lock, flags);
		if (has_max) {
			atomic_set(&g_cached_shell_temp, max_t);
			atomic64_set(&g_shell_ts_ns, (s64)now_ns);
		}
		if (!current->mm && has_max && READ_ONCE(g_enable) &&
		    act_wdog_alive(now_ns) && atomic_read(&g_cached_charging) &&
		    !atomic_read(&g_safe_bypass) &&
		    !act_temp_cooldown_active(max_t, atomic_read(&g_cached_btemp))) {
			int clamp_mc = atomic_read(&g_usr_st_clamp_mc);
			int min_mc = atomic_read(&g_usr_st_min_mc);

			if (clamp_mc > 0 && t_mc > clamp_mc) {
				WRITE_ONCE(*ctx->temp, clamp_mc);
				atomic_inc(&stat_tz_spoof);
			} else if (min_mc > 0 && t_mc < min_mc &&
				   atomic_read(&g_cached_btemp) >= COLD_BYPASS_MIN_D10) {
				WRITE_ONCE(*ctx->temp, min_mc);
				atomic_inc(&stat_tz_spoof);
			}
		}
		return 0;
	}

	if (ctx->kind == TZ_KIND_AP && temp_d10_valid(d10)) {
		int cur_p = atomic_read(&g_ap_tz_prio);
		unsigned long ptr = (unsigned long)ctx->tz;

		if (atomic64_read(&g_ap_tz_ptr) == 0 || (int)ctx->slot > cur_p) {
			unsigned long flags;
			char name[TZ_ABI_TYPE_LEN];

			atomic64_set(&g_ap_tz_ptr, (s64)ptr);
			atomic_set(&g_ap_tz_prio, (int)ctx->slot);
			if (tz_type_name(ctx->tz, name)) {
				raw_spin_lock_irqsave(&g_tz_lock, flags);
				act_copy_bytes(g_ap_tz_name, name, sizeof(g_ap_tz_name));
				raw_spin_unlock_irqrestore(&g_tz_lock, flags);
			}
		}
		if ((unsigned long)atomic64_read(&g_ap_tz_ptr) == ptr) {
			int ap_max = READ_ONCE(g_ap_max_temp);

			atomic_set(&g_cached_ap_temp, d10);
			atomic64_set(&g_ap_ts_ns, (s64)now_ns);
			if (ap_max > 0 && d10 >= ap_max) {
				/* AP 触碰过温硬红线立即触发安全旁路 (AP_OVER_CEIL_BYPASS) */
				atomic_set(&g_safe_bypass, AP_OVER_CEIL_BYPASS);
				atomic_set(&g_ap_tz_spoof, 0);
				return 0;
			}
			if (!tz_caller_exempt() && READ_ONCE(g_enable) &&
			    act_wdog_alive(now_ns) && atomic_read(&g_cached_charging) &&
			    !atomic_read(&g_safe_bypass)) {
				int ap_clmp = atomic_read(&g_usr_ap_clamp_mc);

				if (ap_clmp > 0 && t_mc > ap_clmp) {
					WRITE_ONCE(*ctx->temp, ap_clmp);
					atomic_set(&g_ap_tz_spoof, ap_clmp / 100);
					atomic_inc(&stat_tz_spoof);
				} else {
					atomic_set(&g_ap_tz_spoof, 0);
				}
			}
		}
	}
	return 0;
}

ACT_TESTABLE int shell_temp_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	int raw = (int)regs_return_value(regs);
	u64 now_ns = ktime_get_boottime_ns();
	int clamp_mc, min_mc;

	(void)ri;
	if (!temp_d10_valid(raw))
		return 0;
	atomic_set(&g_cached_shell_temp, raw);
	atomic64_set(&g_shell_ts_ns, (s64)now_ns);

	if (!READ_ONCE(g_enable) || !act_wdog_alive(now_ns) ||
	    !atomic_read(&g_cached_charging) || atomic_read(&g_safe_bypass) ||
	    act_temp_cooldown_active(raw, atomic_read(&g_cached_btemp)))
		return 0;

	clamp_mc = atomic_read(&g_usr_st_clamp_mc);
	min_mc = atomic_read(&g_usr_st_min_mc);
	if (clamp_mc > 0 && raw > clamp_mc / 100)
		regs->regs[0] = (unsigned long)(clamp_mc / 100);
	else if (min_mc > 0 && raw < min_mc / 100 &&
		 atomic_read(&g_cached_btemp) >= COLD_BYPASS_MIN_D10)
		regs->regs[0] = (unsigned long)(min_mc / 100);
	return 0;
}

static int tfg_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct tfg_ctx *ctx = (struct tfg_ctx *)ri->data;

	ctx->temp = (int *)(unsigned long)regs->regs[1];
	return 0;
}

static int tfg_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct tfg_ctx *ctx = (struct tfg_ctx *)ri->data;
	int t;

	if (regs_return_value(regs) != 0 || !kaddr_valid((unsigned long)ctx->temp))
		return 0;
	t = READ_ONCE(*ctx->temp);
	if (temp_d10_valid(t))
		atomic_set(&g_cached_tfg_temp, t);
	return 0;
}

static struct kretprobe g_tz_krp = {
	.entry_handler = tz_entry, .handler = tz_ret,
	.data_size = sizeof(struct tz_ctx), .maxactive = 32,
};
static struct kretprobe g_shell_krp = {
	.handler = shell_temp_ret, .maxactive = 16,
};
static struct kretprobe g_tfg_krp = {
	.entry_handler = tfg_entry, .handler = tfg_ret,
	.data_size = sizeof(struct tfg_ctx), .maxactive = 16,
};

void flux_therm_probes_attach(void)
{
	static const char *const sh_v2[] = {
		"oplus_chg_v2:oplus_chglib_get_shell_temp",
		"oplus_chg:oplus_chglib_get_shell_temp",
		"oplus_chglib_get_shell_temp",
		"oplus_chg:oplus_chg_get_shell_temp",
		"oplus_chg_get_shell_temp",
	};
	static const char *const sh_v1[] = {
		"oplus_chg:oplus_chg_get_shell_temp",
		"oplus_chg_get_shell_temp",
	};
	static const char *const tfg_cands[] = {
		"oplus_chg_v2:oplus_mms_gauge_real_temp",
		"oplus_mms_gauge_real_temp",
	};
	const char *const *cands = READ_ONCE(g_chg_v1) ? sh_v1 : sh_v2;
	size_t n = READ_ONCE(g_chg_v1) ? ARRAY_SIZE(sh_v1) : ARRAY_SIZE(sh_v2);
	size_t i;

	g_tz_krp.kp.symbol_name = "thermal_zone_get_temp";
	g_tz_krp.kp.addr = NULL;
	g_tz_krp.kp.flags = 0;
	if (register_kretprobe(&g_tz_krp) == 0)
		WRITE_ONCE(g_kp_tz_ok, true);

	for (i = 0; i < n; i++) {
		g_shell_krp.kp.symbol_name = cands[i];
		g_shell_krp.kp.addr = NULL;
		g_shell_krp.kp.flags = 0;
		if (register_kretprobe(&g_shell_krp) == 0) {
			WRITE_ONCE(g_kp_shell_ok, true);
			break;
		}
	}
	if (!READ_ONCE(g_chg_v1)) {
		for (i = 0; i < ARRAY_SIZE(tfg_cands); i++) {
			g_tfg_krp.kp.symbol_name = tfg_cands[i];
			g_tfg_krp.kp.addr = NULL;
			g_tfg_krp.kp.flags = 0;
			if (register_kretprobe(&g_tfg_krp) == 0) {
				WRITE_ONCE(g_kp_tfg_ok, true);
				break;
			}
		}
	}
}

void flux_therm_probes_detach(void)
{
	if (READ_ONCE(g_kp_tz_ok)) {
		unregister_kretprobe(&g_tz_krp);
		WRITE_ONCE(g_kp_tz_ok, false);
	}
	if (READ_ONCE(g_kp_shell_ok)) {
		unregister_kretprobe(&g_shell_krp);
		WRITE_ONCE(g_kp_shell_ok, false);
	}
	if (READ_ONCE(g_kp_tfg_ok)) {
		unregister_kretprobe(&g_tfg_krp);
		WRITE_ONCE(g_kp_tfg_ok, false);
	}
}
