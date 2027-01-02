/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * flux_vote.c — 通用数据驱动投票过滤执行器、可逆影子票恢复与 V1 ADSP 安全隔离
 *
 * 设计边界：
 *  - 内核零业务投票器硬编码名单：所有 votable/client 匹配规则均由闭源用户态 fluxd
 *    动态编译后经 cfg (vr=...) 下发；
 *  - 原子上下文 vote_pre 绝不睡眠，仅做规则查表、原厂意图快照与安全护栏校验；
 *  - 进程上下文 flux_vote_reconcile() 经 NOCFI 动态符号执行可逆影子撤票/恢复；
 *  - V1 ADSP 严格仅控用户态温控（保底 1.0A、只降不升），绝不触碰 C 口/副板保护。
 */
#include "flux_act.h"

bool g_kp_vote_ok, g_kp_cpa_ok, g_kp_adsp_bcc_ok, g_kp_adsp_cool_ok;

static DEFINE_RAW_SPINLOCK(g_vr_lock);
static DEFINE_MUTEX(g_shadow_mutex);
static struct act_vote_rule g_vrules[MAX_VOTE_RULES];
static int g_vrule_cnt;
static atomic_t g_votable_name_off = ATOMIC_INIT(-1);

static char g_vd_vname[28];
static char g_vd_cname[28];
static char g_fcl_u_vname[28];
static char g_fcl_p_vname[28];
static char g_fcl_cname[28];
static bool g_vd_held;

static struct task_struct *g_self_vote_task;
static unsigned long g_vote_find_addr, g_vote_en_addr, g_vote_get_addr, g_vote_fn_addr;
static bool g_shadow_ready;
static unsigned long g_cpa_req_addr, g_cpa_topic_ptr;
static unsigned long g_mms_get_addr, g_mms_put_addr;
static atomic_t g_ufcs_hw_proto = ATOMIC_INIT(PUC_PROTO_NONE);
atomic_t g_fcl_warm_poisoned = ATOMIC_INIT(0);
static atomic_t g_fcl_oem_seq = ATOMIC_INIT(0);
static int g_fcl_applied_val;
static int g_fcl_orig_val;
static int g_fcl_seen_seq;
static char g_fcl_applied_vname[28];

static SVOOC_CROSS_MOD_NOCFI void *call_find_votable(unsigned long fn, const char *name)
{
	void *(*f)(const char *) = (void *(*)(const char *))fn;

	return f(name);
}

static SVOOC_CROSS_MOD_NOCFI bool call_is_vote_en(unsigned long fn, void *v, const char *c)
{
	bool (*f)(void *, const char *) = (bool (*)(void *, const char *))fn;

	return f(v, c);
}

static SVOOC_CROSS_MOD_NOCFI int call_get_vote(unsigned long fn, void *v, const char *c)
{
	int (*f)(void *, const char *) = (int (*)(void *, const char *))fn;

	return f(v, c);
}

static SVOOC_CROSS_MOD_NOCFI int call_vote(unsigned long fn, void *v, const char *c,
					   bool en, int val, bool step)
{
	int (*f)(void *, const char *, bool, int, bool) =
		(int (*)(void *, const char *, bool, int, bool))fn;

	return f(v, c, en, val, step);
}

static SVOOC_CROSS_MOD_NOCFI int call_cpa_req(unsigned long fn, void *topic, int ptype)
{
	int (*f)(void *, int) = (int (*)(void *, int))fn;

	return f(topic, ptype);
}

static SVOOC_CROSS_MOD_NOCFI void *call_mms_get(unsigned long fn, const char *name)
{
	void *(*f)(const char *) = (void *(*)(const char *))fn;

	return f(name);
}

static SVOOC_CROSS_MOD_NOCFI void call_mms_put(unsigned long fn, void *topic)
{
	void (*f)(void *) = (void (*)(void *))fn;

	f(topic);
}

void flux_vote_clear_rules(void)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&g_vr_lock, flags);
	g_vrule_cnt = 0;
	raw_spin_unlock_irqrestore(&g_vr_lock, flags);
}

/* 解析 vr=<vname>:<cname>:<op>:<flags_hex> */
bool flux_vote_add_rule(const char *spec)
{
	const char *p1, *p2, *p3;
	int op = 0, fl = 0;
	size_t vn, cn;
	unsigned long flags;

	if (!spec)
		return false;
	p1 = act_strchr(spec, ':');
	if (!p1)
		return false;
	p2 = act_strchr(p1 + 1, ':');
	if (!p2)
		return false;
	p3 = act_strchr(p2 + 1, ':');
	if (!p3)
		return false;
	vn = (size_t)(p1 - spec);
	cn = (size_t)(p2 - (p1 + 1));
	if (!vn || vn >= 28 || !cn || cn >= 28)
		return false;
	if (kstrtoint(p3 + 1, 16, &fl) != 0)
		return false;
	op = p2[1] - '0';
	if (op < 0 || op > VR_OP_PROTO_GATE)
		return false;

	raw_spin_lock_irqsave(&g_vr_lock, flags);
	if (g_vrule_cnt >= MAX_VOTE_RULES) {
		raw_spin_unlock_irqrestore(&g_vr_lock, flags);
		return false;
	}
	{
		struct act_vote_rule *r = &g_vrules[g_vrule_cnt++];

		memset(r, 0, sizeof(*r));
		act_copy_bytes(r->vname, spec, vn);
		act_copy_bytes(r->cname, p1 + 1, cn);
		r->op = (u8)op;
		r->flags = (u16)fl;
	}
	raw_spin_unlock_irqrestore(&g_vr_lock, flags);
	return true;
}

/* 配置特殊句柄名（replug 与 fcl 救回，避免在开源 .ko 中写死业务票名） */
void flux_vote_set_special(const char *kind, const char *spec)
{
	const char *p1, *p2;
	unsigned long flags;

	if (!kind || !spec)
		return;
	raw_spin_lock_irqsave(&g_vr_lock, flags);
	if (!strcmp(kind, "vd")) {
		p1 = act_strchr(spec, ':');
		if (p1 && (size_t)(p1 - spec) < 28 && act_strlen(p1 + 1) < 28) {
			size_t clen = act_strlen(p1 + 1);

			act_copy_bytes(g_vd_vname, spec, (size_t)(p1 - spec));
			g_vd_vname[p1 - spec] = '\0';
			act_copy_bytes(g_vd_cname, p1 + 1, clen + 1);
		}
	} else if (!strcmp(kind, "vf")) {
		p1 = act_strchr(spec, ':');
		p2 = p1 ? act_strchr(p1 + 1, ':') : NULL;
		if (p1 && p2 && (size_t)(p1 - spec) < 28 &&
		    (size_t)(p2 - (p1 + 1)) < 28 && act_strlen(p2 + 1) < 28) {
			size_t clen = act_strlen(p2 + 1);

			act_copy_bytes(g_fcl_u_vname, spec, (size_t)(p1 - spec));
			g_fcl_u_vname[p1 - spec] = '\0';
			act_copy_bytes(g_fcl_p_vname, p1 + 1, (size_t)(p2 - (p1 + 1)));
			g_fcl_p_vname[p2 - (p1 + 1)] = '\0';
			act_copy_bytes(g_fcl_cname, p2 + 1, clen + 1);
		}
	}
	raw_spin_unlock_irqrestore(&g_vr_lock, flags);
}

static bool vname_matches_any_rule_locked(const char *s)
{
	int i;

	for (i = 0; i < g_vrule_cnt; i++) {
		if (strcmp(g_vrules[i].vname, s) == 0)
			return true;
	}
	return false;
}

static bool get_votable_name(unsigned long vptr, char *out, size_t sz)
{
	int off = atomic_read(&g_votable_name_off);
	unsigned long ptr = 0;

	if (!kaddr_valid(vptr) || (vptr & 7))
		return false;
	if (off >= 0) {
		if (!rd_u64_checked(vptr + (unsigned long)off, &ptr) || !kaddr_valid(ptr))
			return false;
		return rd_str(out, (const void *)ptr, sz) == 0 && out[0] != '\0';
	}
	for (off = 0; off < 128; off += sizeof(unsigned long)) {
		unsigned long flags;
		bool matched;

		if (!rd_u64_checked(vptr + (unsigned long)off, &ptr) || !kaddr_valid(ptr))
			continue;
		if (rd_str(out, (const void *)ptr, sz) != 0 || !out[0])
			continue;
		raw_spin_lock_irqsave(&g_vr_lock, flags);
		matched = vname_matches_any_rule_locked(out);
		raw_spin_unlock_irqrestore(&g_vr_lock, flags);
		if (matched) {
			atomic_cmpxchg(&g_votable_name_off, -1, off);
			return true;
		}
	}
	return false;
}

static bool rule_guards_pass(u16 fl, int btemp, int eff_t, int safe_max, bool soft_exit)
{
	int wfv = READ_ONCE(g_bypass_wfv) & WFV_MASK_ALL;

	if (soft_exit && !(fl & VRF_SOFT_EXIT_KEEP))
		return false;
	if ((fl & VRF_LED) && !READ_ONCE(g_bypass_led))
		return false;
	if ((fl & VRF_SMART) && !READ_ONCE(g_bypass_smart))
		return false;
	if ((fl & VRF_NEED_RELAX) && !READ_ONCE(g_relax_cur_max))
		return false;
	if ((fl & VRF_NEED_SHELL_SAFE) && (!temp_d10_valid(eff_t) || eff_t >= safe_max))
		return false;
	if (fl & VRF_COLD_ONLY) {
		if (!(wfv & WFV_MASK_COLD) || soft_exit ||
		    btemp < COLD_BYPASS_MIN_D10 || btemp >= COLD_BYPASS_MAX_D10)
			return false;
	} else if (fl & VRF_NEED_WARM_BATT) {
		bool ok = (btemp >= 150) ||
			  ((wfv & WFV_MASK_COLD) && btemp >= COLD_BYPASS_MIN_D10);
		if (!ok)
			return false;
	}
	if (fl & VRF_NEED_VCEIL) {
		u64 now_ns = ktime_get_boottime_ns();
		int vbat = atomic_read(&g_cached_vbat);
		int vref = act_get_vcut_mv(now_ns);
		int vceil;

		if (vref <= 0)
			vref = act_get_vfull_mv();
		vceil = (vref > 0) ? min(vref + 25, 4650) : 0;
		if (!atomic_read(&g_vbat_valid) || vbat <= 2500 || vceil <= 0 || vbat >= vceil)
			return false;
	}
	/* 通用有界电流窗口门禁（默认 lo=hi=0 永不激活；反向放电/高压护栏/T_FG 降额/越界立即放行原厂保护） */
	if (fl & VRF_THIRD_IBAT) {
		int lo = atomic_read(&g_usr_t_ibat_lo);
		int hi = atomic_read(&g_usr_t_ibat_hi);
		int ibat = atomic_read(&g_cached_ibat_ma);

		if (lo <= 0 || hi <= lo || atomic_read(&g_cached_ibat_dischg) ||
		    atomic_read(&g_act_vguard) || atomic_read(&g_tfg_derate_act) ||
		    ibat < lo || ibat > hi)
			return false;
	}
	return true;
}

ACT_TESTABLE int vote_pre(struct kprobe *p, struct pt_regs *regs)
{
	char vname[28], cname[28];
	bool vote_en = regs->regs[2] != 0;
	int val = (int)regs->regs[3];
	u64 now_ns;
	int i, idx = -1, btemp, eff_t, safe_max;
	u8 op = 0;
	u16 fl = 0;
	bool active, soft_exit;
	unsigned long flags;

	(void)p;
	if (READ_ONCE(g_self_vote_task) == current)
		return 0;
	if (!get_votable_name((unsigned long)regs->regs[0], vname, sizeof(vname)))
		return 0;
	if (!kaddr_valid((unsigned long)regs->regs[1]) ||
	    rd_str(cname, (const void *)(unsigned long)regs->regs[1], sizeof(cname)) != 0)
		return 0;

	raw_spin_lock_irqsave(&g_vr_lock, flags);
	for (i = 0; i < g_vrule_cnt; i++) {
		if (strcmp(g_vrules[i].vname, vname) == 0 &&
		    strcmp(g_vrules[i].cname, cname) == 0) {
			int rec_val = val;

			idx = i;
			op = g_vrules[i].op;
			fl = g_vrules[i].flags;
			/* 防跟踪票影子污染：若策略钩子已先将出参改写成目标值，则记录覆写前的原厂曲线真值 */
			if (op == VR_OP_TRACK && vote_en) {
				int tas_now = atomic_read(&g_ufcs_tas_ma);
				int oem_step = atomic_read(&g_ufcs_oem_step_ma);

				if (tas_now >= 500 && rec_val == tas_now &&
				    oem_step >= 500 && oem_step <= 15000)
					rec_val = oem_step;
			}
			g_vrules[i].orig_known = true;
			g_vrules[i].orig_en = vote_en;
			g_vrules[i].orig_val = rec_val;
			g_vrules[i].pre_seq++;
			break;
		}
	}
	raw_spin_unlock_irqrestore(&g_vr_lock, flags);
	if (idx < 0)
		return 0;

	/* 被动观测类规则：在 g_safe_bypass 之前始终观测原厂硬件上限/SOC/FCL */
	if (op == VR_OP_OBS_HW && vote_en && val >= 1000 && val <= 15000) {
		int pnew = (fl & VRF_PPS) ? PUC_PROTO_PPS : PUC_PROTO_UFCS;
		int pold = atomic_xchg(&g_ufcs_hw_proto, pnew);
		int cur_hw;

		if (pold != PUC_PROTO_NONE && pold != pnew) {
			atomic_set(&g_ufcs_hw_cap_ma, 0);
			atomic_set(&g_ufcs_soc_cap_ma, 0);
			atomic_set(&g_ufcs_fcl_cap_ma, 0);
			atomic_set(&g_fcl_warm_poisoned, 0);
		}
		cur_hw = atomic_read(&g_ufcs_hw_cap_ma);
		if (cur_hw == 0 || val < cur_hw)
			atomic_set(&g_ufcs_hw_cap_ma, val);
		return 0;
	}
	if (op == VR_OP_OBS_FCL) {
		btemp = atomic_read(&g_cached_btemp);
		atomic_inc(&g_fcl_oem_seq);
		if (!vote_en) {
			atomic_set(&g_ufcs_fcl_cap_ma, 0);
			atomic_set(&g_fcl_warm_poisoned, 0);
		} else if (val >= 500 && val <= 15000) {
			atomic_set(&g_ufcs_fcl_cap_ma, val);
			if (btemp >= 445 || atomic_read(&g_sm_stemp_latched))
				atomic_set(&g_fcl_warm_poisoned, 1);
			else if (btemp < 430)
				atomic_set(&g_fcl_warm_poisoned, 0);
		}
		return 0;
	}
	if (op == VR_OP_OBS_SOC) {
		if (!vote_en) {
			atomic_set(&g_ufcs_soc_cap_ma, 0);
			return 0;
		}
		if (val >= 500 && val <= 15000)
			atomic_set(&g_ufcs_soc_cap_ma, val);
	}

	now_ns = ktime_get_boottime_ns();
	active = READ_ONCE(g_enable) && act_wdog_alive(now_ns) &&
		 atomic_read(&g_psy_valid) && atomic_read(&g_cached_charging) &&
		 !atomic_read(&g_safe_bypass) && !atomic_read(&g_unloading);
	if (!active)
		return 0;

	btemp = atomic_read(&g_cached_btemp);
	eff_t = act_get_fresh_shell_temp(now_ns);
	if (!temp_d10_valid(eff_t))
		eff_t = btemp;
	safe_max = READ_ONCE(g_max_safe_temp);
	soft_exit = atomic_read(&g_usr_soft_exit) != 0;
	if (btemp >= clamp(READ_ONCE(g_batt_max_temp), 380, 520) ||
	    atomic_read(&g_sm_stemp_latched) || atomic_read(&g_sm_btemp_latched))
		return 0;
	if (!rule_guards_pass(fl, btemp, eff_t, safe_max, soft_exit))
		return 0;

	if (op == VR_OP_CLEAR || op == VR_OP_PROTO_GATE) {
		regs->regs[2] = 0;
		if (op == VR_OP_PROTO_GATE)
			regs->regs[3] = 0;
		if (vote_en) {
			raw_spin_lock_irqsave(&g_vr_lock, flags);
			if (idx < g_vrule_cnt)
				g_vrules[idx].suppressed = true;
			raw_spin_unlock_irqrestore(&g_vr_lock, flags);
		}
		atomic_inc(&stat_overrides);
	} else if ((op == VR_OP_TRACK || op == VR_OP_OBS_SOC) && vote_en) {
		int tas_ma = atomic_read(&g_ufcs_tas_ma);
		int hw_ma = atomic_read(&g_ufcs_hw_cap_ma);
		int want = tas_ma >= 500 ? tas_ma : (hw_ma >= 1000 ? hw_ma : 0);

		if (hw_ma >= 1000 && want > hw_ma)
			want = hw_ma;
		if (want >= 500 && want != val) {
			regs->regs[3] = (unsigned long)want;
			atomic_inc(&stat_overrides);
		}
		if (want >= 500) {
			raw_spin_lock_irqsave(&g_vr_lock, flags);
			if (idx < g_vrule_cnt) {
				g_vrules[idx].suppressed = true;
				g_vrules[idx].applied_val = want;
			}
			raw_spin_unlock_irqrestore(&g_vr_lock, flags);
		}
	}
	return 0;
}

void flux_vote_resolve_syms(void)
{
	static const char *const s_find[] = { "oplus_chg_v2:find_votable", "oplus_chg:find_votable", "find_votable" };
	static const char *const s_en[]   = { "oplus_chg_v2:is_client_vote_enabled", "oplus_chg:is_client_vote_enabled", "is_client_vote_enabled" };
	static const char *const s_get[]  = { "oplus_chg_v2:get_client_vote", "oplus_chg:get_client_vote", "get_client_vote" };
	static const char *const s_vote[] = { "oplus_chg_v2:vote", "oplus_chg:vote", "vote" };
	static const char *const s_mget[] = { "oplus_chg_v2:oplus_mms_get_by_name", "oplus_mms_get_by_name" };
	static const char *const s_mput[] = { "oplus_chg_v2:oplus_mms_put", "oplus_mms_put" };
	unsigned long f1 = lookup_sym_addr(s_find, ARRAY_SIZE(s_find));
	unsigned long f2 = lookup_sym_addr(s_en, ARRAY_SIZE(s_en));
	unsigned long f3 = lookup_sym_addr(s_get, ARRAY_SIZE(s_get));
	unsigned long f4 = lookup_sym_addr(s_vote, ARRAY_SIZE(s_vote));

	if (f1 && f2 && f3 && f4) {
		WRITE_ONCE(g_vote_find_addr, f1);
		WRITE_ONCE(g_vote_en_addr, f2);
		WRITE_ONCE(g_vote_get_addr, f3);
		WRITE_ONCE(g_vote_fn_addr, f4);
		WRITE_ONCE(g_shadow_ready, true);
	}
	WRITE_ONCE(g_mms_get_addr, lookup_sym_addr(s_mget, ARRAY_SIZE(s_mget)));
	WRITE_ONCE(g_mms_put_addr, lookup_sym_addr(s_mput, ARRAY_SIZE(s_mput)));
}

static void shadow_restore_slot_held(struct act_vote_rule *r, bool reset_orig)
{
	unsigned long f_find = READ_ONCE(g_vote_find_addr);
	unsigned long f_vote = READ_ONCE(g_vote_fn_addr);
	bool need = false, en = false;
	int val = 0;
	unsigned long flags;
	void *v;

	raw_spin_lock_irqsave(&g_vr_lock, flags);
	if (r->suppressed && r->orig_known) {
		need = true;
		en = r->orig_en;
		val = r->orig_val;
	}
	r->suppressed = false;
	r->applied_val = 0;
	if (reset_orig)
		r->orig_known = false;
	raw_spin_unlock_irqrestore(&g_vr_lock, flags);
	if (!need || !READ_ONCE(g_shadow_ready) || !f_find || !f_vote)
		return;
	v = call_find_votable(f_find, r->vname);
	if (!kaddr_valid((unsigned long)v))
		return;
	WRITE_ONCE(g_self_vote_task, current);
	smp_wmb();
	call_vote(f_vote, v, r->cname, en, val, false);
	smp_wmb();
	WRITE_ONCE(g_self_vote_task, NULL);
}

static void fcl_rescue_restore_held(void)
{
	unsigned long f_find = READ_ONCE(g_vote_find_addr);
	unsigned long f_en = READ_ONCE(g_vote_en_addr);
	unsigned long f_get = READ_ONCE(g_vote_get_addr);
	unsigned long f_vote = READ_ONCE(g_vote_fn_addr);
	int cur_seq = atomic_read(&g_fcl_oem_seq);

	if (g_fcl_applied_val > 0 && g_fcl_orig_val >= 500 &&
	    g_fcl_seen_seq == cur_seq && g_fcl_applied_vname[0] && g_fcl_cname[0] &&
	    READ_ONCE(g_shadow_ready) && f_find && f_en && f_get && f_vote) {
		void *v = call_find_votable(f_find, g_fcl_applied_vname);

		/* 仅当当前投票仍等于模块写入的救回值时才还原，绝不覆写原厂新落盘的 FCL 票 */
		if (kaddr_valid((unsigned long)v) && call_is_vote_en(f_en, v, g_fcl_cname) &&
		    call_get_vote(f_get, v, g_fcl_cname) == g_fcl_applied_val) {
			WRITE_ONCE(g_self_vote_task, current);
			smp_wmb();
			call_vote(f_vote, v, g_fcl_cname, true, g_fcl_orig_val, false);
			smp_wmb();
			WRITE_ONCE(g_self_vote_task, NULL);
		}
	}
	g_fcl_applied_val = 0;
	g_fcl_orig_val = 0;
	g_fcl_applied_vname[0] = '\0';
	g_fcl_seen_seq = cur_seq;
}

void flux_vote_reconcile(bool allow_active)
{
	unsigned long f_find = READ_ONCE(g_vote_find_addr);
	unsigned long f_en = READ_ONCE(g_vote_en_addr);
	unsigned long f_get = READ_ONCE(g_vote_get_addr);
	unsigned long f_vote = READ_ONCE(g_vote_fn_addr);
	u64 now_ns = ktime_get_boottime_ns();
	int i, n, btemp, eff_t, safe_max, fcl_r;
	bool soft_exit;

	if (!READ_ONCE(g_shadow_ready) || !f_find || !f_en || !f_get || !f_vote)
		return;
	btemp = atomic_read(&g_cached_btemp);
	eff_t = act_get_fresh_shell_temp(now_ns);
	if (!temp_d10_valid(eff_t))
		eff_t = btemp;
	safe_max = READ_ONCE(g_max_safe_temp);
	soft_exit = atomic_read(&g_usr_soft_exit) != 0;

	mutex_lock(&g_shadow_mutex);
	n = READ_ONCE(g_vrule_cnt);
	for (i = 0; i < n && i < MAX_VOTE_RULES; i++) {
		struct act_vote_rule *r = &g_vrules[i];
		void *v;
		bool can_run;

		if (!(r->flags & VRF_SHADOW))
			continue;
		can_run = allow_active && rule_guards_pass(r->flags, btemp, eff_t, safe_max, soft_exit);
		if (!can_run) {
			if (r->suppressed)
				shadow_restore_slot_held(r, false);
			continue;
		}
		v = call_find_votable(f_find, r->vname);
		if (!kaddr_valid((unsigned long)v))
			continue;
		if (r->op == VR_OP_CLEAR) {
			if (!r->suppressed && call_is_vote_en(f_en, v, r->cname)) {
				int ov = call_get_vote(f_get, v, r->cname);
				unsigned long flags;

				raw_spin_lock_irqsave(&g_vr_lock, flags);
				r->orig_known = true;
				r->orig_en = true;
				r->orig_val = ov;
				r->suppressed = true;
				raw_spin_unlock_irqrestore(&g_vr_lock, flags);
				WRITE_ONCE(g_self_vote_task, current);
				call_vote(f_vote, v, r->cname, false, 0, false);
				WRITE_ONCE(g_self_vote_task, NULL);
			}
		} else if (r->op == VR_OP_TRACK || r->op == VR_OP_OBS_SOC) {
			int want = atomic_read(&g_ufcs_tas_ma);
			int hw_ma = atomic_read(&g_ufcs_hw_cap_ma);

			if (want < 500)
				continue;
			if (hw_ma >= 1000 && want > hw_ma)
				want = hw_ma;
			if (call_is_vote_en(f_en, v, r->cname) &&
			    (!r->suppressed || r->applied_val != want)) {
				unsigned long flags;
				int cur_v = call_get_vote(f_get, v, r->cname);

				raw_spin_lock_irqsave(&g_vr_lock, flags);
				if (!r->orig_known) {
					r->orig_known = true;
					r->orig_en = true;
					r->orig_val = cur_v;
				}
				r->suppressed = true;
				r->applied_val = want;
				raw_spin_unlock_irqrestore(&g_vr_lock, flags);
				WRITE_ONCE(g_self_vote_task, current);
				call_vote(f_vote, v, r->cname, true, want, false);
				WRITE_ONCE(g_self_vote_task, NULL);
			}
		}
	}

	/* 通用 FCL 受控救回（覆盖暖区毒化与冷电芯/瞬态锁死；内核只守物理红线，策略由 fluxd 裁决并支持对称还原） */
	fcl_r = atomic_read(&g_usr_fcl_rescue_ma);
	{
		int cur_seq = atomic_read(&g_fcl_oem_seq);
		int oem_fcl = atomic_read(&g_ufcs_fcl_cap_ma);
		bool fcl_ok = allow_active && !atomic_read(&g_act_vguard) &&
			      !atomic_read(&g_tfg_derate_act) &&
			      fcl_r >= 500 && oem_fcl >= 500 && fcl_r > oem_fcl &&
			      g_fcl_cname[0] != '\0';

		if (cur_seq != g_fcl_seen_seq) {
			g_fcl_applied_val = 0;
			g_fcl_orig_val = 0;
			g_fcl_applied_vname[0] = '\0';
			g_fcl_seen_seq = cur_seq;
		}
		if (fcl_ok) {
			const char *vn = (atomic_read(&g_puc_proto) == PUC_PROTO_PPS) ?
					 g_fcl_p_vname : g_fcl_u_vname;

			if (fcl_r != g_fcl_applied_val && vn[0]) {
				void *v = call_find_votable(f_find, vn);

				if (kaddr_valid((unsigned long)v) && call_is_vote_en(f_en, v, g_fcl_cname)) {
					if (g_fcl_applied_val == 0) {
						size_t vlen = act_strlen(vn);

						g_fcl_orig_val = call_get_vote(f_get, v, g_fcl_cname);
						if (vlen < sizeof(g_fcl_applied_vname))
							act_copy_bytes(g_fcl_applied_vname, vn, vlen + 1);
					}
					WRITE_ONCE(g_self_vote_task, current);
					smp_wmb();
					call_vote(f_vote, v, g_fcl_cname, true, fcl_r, false);
					smp_wmb();
					WRITE_ONCE(g_self_vote_task, NULL);
					g_fcl_applied_val = fcl_r;
				}
			}
		} else if (g_fcl_applied_val > 0) {
			fcl_rescue_restore_held();
		}
	}
	mutex_unlock(&g_shadow_mutex);
}

void flux_vote_restore_all(bool reset_orig)
{
	int i, n;

	mutex_lock(&g_shadow_mutex);
	n = READ_ONCE(g_vrule_cnt);
	for (i = 0; i < n && i < MAX_VOTE_RULES; i++)
		shadow_restore_slot_held(&g_vrules[i], reset_orig);
	fcl_rescue_restore_held();
	mutex_unlock(&g_shadow_mutex);
}

void flux_vote_replug_hold(bool hold)
{
	unsigned long f_find = READ_ONCE(g_vote_find_addr);
	unsigned long f_vote = READ_ONCE(g_vote_fn_addr);
	void *v;

	if (!READ_ONCE(g_shadow_ready) || !f_find || !f_vote || !g_vd_vname[0] || !g_vd_cname[0])
		return;
	mutex_lock(&g_shadow_mutex);
	if (hold == g_vd_held) {
		mutex_unlock(&g_shadow_mutex);
		return;
	}
	v = call_find_votable(f_find, g_vd_vname);
	if (kaddr_valid((unsigned long)v)) {
		WRITE_ONCE(g_self_vote_task, current);
		call_vote(f_vote, v, g_vd_cname, hold, hold ? 1 : 0, false);
		WRITE_ONCE(g_self_vote_task, NULL);
		g_vd_held = hold;
	}
	mutex_unlock(&g_shadow_mutex);
}

/* CPA 协议过滤与掉 5V / 切协议主动重握手（与 OnePlusOSS oplus_chg_cpa.h 枚举 1:1 对齐） */
#define CPA_PROTO_PD   1
#define CPA_PROTO_PPS  2
#define CPA_PROTO_VOOC 3
#define CPA_PROTO_UFCS 4
#define CPA_PROTO_QC   5

static bool proto_is_blocked(int mode, int ptype)
{
	if (mode == 1)
		return ptype == CPA_PROTO_UFCS;
	if (mode == 2)
		return ptype == CPA_PROTO_UFCS || ptype == CPA_PROTO_PPS;
	if (mode == 3)
		return ptype == CPA_PROTO_VOOC || ptype == CPA_PROTO_UFCS;
	if (mode == 4)
		return ptype == CPA_PROTO_VOOC || ptype == CPA_PROTO_PPS;
	return false;
}

ACT_TESTABLE int cpa_power_pre(struct kprobe *p, struct pt_regs *regs)
{
	int ptype = (int)regs->regs[1];

	(void)p;
	if (kaddr_valid((unsigned long)regs->regs[0]))
		WRITE_ONCE(g_cpa_topic_ptr, (unsigned long)regs->regs[0]);
	/* AP-SVOOC 软重握手窗口内临时屏蔽 PPS/UFCS 功率宣告，防重握手跳协议 */
	if (READ_ONCE(g_vd_held) && (ptype == CPA_PROTO_PPS || ptype == CPA_PROTO_UFCS)) {
		regs->regs[2] = 0;
		return 0;
	}
	if (READ_ONCE(g_enable) && proto_is_blocked(READ_ONCE(g_proto_mode), ptype))
		regs->regs[2] = 0;
	return 0;
}

static int cpa_req_pre(struct kprobe *p, struct pt_regs *regs)
{
	(void)p;
	if (kaddr_valid((unsigned long)regs->regs[0]))
		WRITE_ONCE(g_cpa_topic_ptr, (unsigned long)regs->regs[0]);
	return 0;
}

int flux_cpa_trigger_rehandshake(int ptype)
{
	unsigned long fn = READ_ONCE(g_cpa_req_addr);
	unsigned long topic = READ_ONCE(g_cpa_topic_ptr);
	void *owned = NULL;
	int rc;

	if (ptype < CPA_PROTO_PD || ptype > CPA_PROTO_QC)
		return -EINVAL;
	if (READ_ONCE(g_enable) && proto_is_blocked(READ_ONCE(g_proto_mode), ptype))
		return -EPERM;
	if (!kaddr_valid(fn))
		return -ENOENT;
	if (!kaddr_valid(topic)) {
		unsigned long mg = READ_ONCE(g_mms_get_addr);

		if (kaddr_valid(mg)) {
			owned = call_mms_get(mg, "cpa");
			if (kaddr_valid((unsigned long)owned))
				topic = (unsigned long)owned;
		}
	}
	if (!kaddr_valid(topic))
		return -ENODEV;
	rc = call_cpa_req(fn, (void *)topic, ptype);
	if (owned && kaddr_valid(READ_ONCE(g_mms_put_addr)))
		call_mms_put(READ_ONCE(g_mms_put_addr), owned);
	atomic_inc(&stat_rehandshake);
	return rc;
}

/* V1 ADSP 安全隔离：仅拦截用户态温控，严守只降不升 + 1.0A (10) 保底，绝不碰 C 口/副板 */
ACT_TESTABLE int adsp_bcc_pre(struct kprobe *p, struct pt_regs *regs)
{
	int orig = (int)(u32)regs->regs[0];
	u64 now_ns = ktime_get_boottime_ns();
	int tgt_ma, out_100, btemp, eff_t, soc, stop_s;
	bool pt = false;

	(void)p;
	if (!READ_ONCE(g_chg_v1) || orig < 5 || orig > act_hw_cap_ceil_100())
		return 0;
	atomic_inc(&stat_adsp_calls);
	atomic_inc(&stat_calls);
	atomic_set(&g_adsp_bcc_orig_100, orig);
	atomic_set(&g_ladder_cur_max, orig);
	atomic_set(&g_ladder_stock, orig);
	atomic_set(&g_ladder_cap, orig);
	if (!READ_ONCE(g_enable) || atomic_read(&g_safe_bypass) ||
	    !atomic_read(&g_psy_valid) || !atomic_read(&g_cached_charging) ||
	    !act_wdog_alive(now_ns) || READ_ONCE(g_soft_pause) ||
	    atomic_read(&g_vp_canary) > 0 || orig <= 10) {
		atomic_set(&g_adsp_bcc_out_100, orig);
		atomic_set(&g_ladder_ours, orig);
		atomic_set(&g_ladder_target, orig);
		return 0;
	}
	btemp = atomic_read(&g_cached_btemp);
	eff_t = act_get_fresh_shell_temp(now_ns);
	soc = atomic_read(&g_cached_soc);
	stop_s = READ_ONCE(g_stop_soc);
	if ((stop_s < 100 && (soc >= stop_s || (atomic_read(&g_sm_soc_latched) && soc > stop_s - 3))) ||
	    btemp >= clamp(READ_ONCE(g_batt_max_temp), 380, 520) ||
	    act_temp_cooldown_active(eff_t, btemp)) {
		atomic_set(&g_adsp_bcc_out_100, orig);
		atomic_set(&g_ladder_ours, orig);
		atomic_set(&g_ladder_target, orig);
		return 0;
	}
	tgt_ma = act_eval_target_ma(now_ns, orig * 100, 0, orig * 100,
				    atomic_read(&g_cached_vbat), false, &pt);
	if (pt || tgt_ma < 1000) {
		atomic_set(&g_adsp_bcc_out_100, orig);
		atomic_set(&g_ladder_ours, orig);
		atomic_set(&g_ladder_target, orig);
		return 0;
	}
	out_100 = clamp((tgt_ma + 50) / 100, min(10, orig), orig);
	if (out_100 < orig) {
		regs->regs[0] = (u64)(u32)out_100;
		atomic_inc(&stat_overrides);
	}
	atomic_set(&g_adsp_bcc_out_100, out_100);
	atomic_set(&g_ladder_ours, out_100);
	atomic_set(&g_ladder_target, out_100);
	return 0;
}

ACT_TESTABLE int adsp_cool_pre(struct kprobe *p, struct pt_regs *regs)
{
	int orig = (int)(u32)regs->regs[1];
	u64 now_ns;
	int soc, btemp, stemp, stop_s;

	(void)p;
	if (!READ_ONCE(g_chg_v1))
		return 0;
	atomic_set(&g_adsp_cool_orig, orig);
	if ((!READ_ONCE(g_adsp_v1_cfg) && atomic_read(&stat_adsp_calls) == 0) ||
	    atomic_read(&g_vp_canary) > 0 || orig <= 0 || orig > 32)
		return 0;
	now_ns = ktime_get_boottime_ns();
	if (!READ_ONCE(g_enable) || !READ_ONCE(g_bypass_led) ||
	    !atomic_read(&g_psy_valid) || !atomic_read(&g_cached_charging) ||
	    atomic_read(&g_safe_bypass) || READ_ONCE(g_soft_pause) ||
	    !act_wdog_alive(now_ns))
		return 0;
	soc = atomic_read(&g_cached_soc);
	btemp = atomic_read(&g_cached_btemp);
	stemp = act_get_fresh_shell_temp(now_ns);
	stop_s = READ_ONCE(g_stop_soc);
	if ((stop_s < 100 && (soc >= stop_s || (atomic_read(&g_sm_soc_latched) && soc > stop_s - 3))) ||
	    btemp >= clamp(READ_ONCE(g_batt_max_temp), 380, 520) ||
	    act_temp_cooldown_active(stemp, btemp))
		return 0;
	regs->regs[1] = 0;
	atomic_inc(&stat_adsp_cool_ov);
	return 0;
}

static struct kprobe g_vote_kp = { .pre_handler = vote_pre };
static struct kprobe g_cpa_pow_kp = { .pre_handler = cpa_power_pre };
static struct kprobe g_cpa_req_kp = { .pre_handler = cpa_req_pre };
static struct kprobe g_adsp_bcc_kp = { .pre_handler = adsp_bcc_pre };
static struct kprobe g_adsp_cool_kp = { .pre_handler = adsp_cool_pre };

static bool reg_kp_cands(struct kprobe *kp, const char *const *cands, size_t n)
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

void flux_vote_probes_attach(void)
{
	static const char *const vote_s[] = { "oplus_chg_v2:vote", "oplus_chg:vote", "vote" };
	static const char *const pow_s[]  = { "oplus_chg_v2:oplus_cpa_protocol_set_power", "oplus_cpa_protocol_set_power" };
	static const char *const req_s[]  = { "oplus_chg_v2:oplus_cpa_request", "oplus_cpa_request" };
	static const char *const bcc_s[]  = { "oplus_chg:oplus_set_bcc_curr_to_voocphy", "oplus_set_bcc_curr_to_voocphy" };
	static const char *const cool_s[] = { "oplus_chg:oplus_smart_charge_by_cool_down", "oplus_smart_charge_by_cool_down" };

	if (!READ_ONCE(g_chg_v1)) {
		if (reg_kp_cands(&g_vote_kp, vote_s, ARRAY_SIZE(vote_s)))
			WRITE_ONCE(g_kp_vote_ok, true);
		if (reg_kp_cands(&g_cpa_pow_kp, pow_s, ARRAY_SIZE(pow_s)))
			WRITE_ONCE(g_kp_cpa_ok, true);
		if (reg_kp_cands(&g_cpa_req_kp, req_s, ARRAY_SIZE(req_s)))
			WRITE_ONCE(g_cpa_req_addr, (unsigned long)g_cpa_req_kp.addr);
	} else {
		if (reg_kp_cands(&g_adsp_bcc_kp, bcc_s, ARRAY_SIZE(bcc_s)))
			WRITE_ONCE(g_kp_adsp_bcc_ok, true);
		if (reg_kp_cands(&g_adsp_cool_kp, cool_s, ARRAY_SIZE(cool_s)))
			WRITE_ONCE(g_kp_adsp_cool_ok, true);
	}
}

void flux_vote_probes_detach(void)
{
	if (READ_ONCE(g_kp_vote_ok)) {
		unregister_kprobe(&g_vote_kp);
		WRITE_ONCE(g_kp_vote_ok, false);
	}
	if (READ_ONCE(g_kp_cpa_ok)) {
		unregister_kprobe(&g_cpa_pow_kp);
		WRITE_ONCE(g_kp_cpa_ok, false);
	}
	if (READ_ONCE(g_cpa_req_addr)) {
		unregister_kprobe(&g_cpa_req_kp);
		WRITE_ONCE(g_cpa_req_addr, 0);
	}
	if (READ_ONCE(g_kp_adsp_bcc_ok)) {
		unregister_kprobe(&g_adsp_bcc_kp);
		WRITE_ONCE(g_kp_adsp_bcc_ok, false);
	}
	if (READ_ONCE(g_kp_adsp_cool_ok)) {
		unregister_kprobe(&g_adsp_cool_kp);
		WRITE_ONCE(g_kp_adsp_cool_ok, false);
	}
}
