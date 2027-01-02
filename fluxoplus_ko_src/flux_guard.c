/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * flux_guard.c — L0 物理安全红线、6s 看门狗、250ms 高压急退与 400ms Soft-FCL 护栏
 *
 * 设计边界：
 *  - 仅保留用户态无法替代的物理兜底（watchdog、硬温红线、250ms 防 OVP 急退、
 *    400ms 通用 dV/dI Soft-FCL 护栏与 T_FG 线性降额）；
 *  - 零机型硬编码、零业务策略、零 ARM64 逆向扫描器。
 */
#include "flux_act.h"

bool g_enable;
bool g_debug;
bool g_tas_log_en;
bool g_chg_v1;
bool g_adsp_v1_cfg;
bool g_soft_pause;
bool g_relax_cur_max = true;
bool g_bypass_led = true;
bool g_bypass_smart = true;
int  g_bypass_wfv = WFV_MASK_WARM;
int  g_proto_mode;
int  g_max_safe_temp = 550;
int  g_batt_max_temp = 520;
int  g_ap_max_temp = 780;
int  g_stop_soc = 80;
int  g_max_pwr_w;
int  g_hw_cap_max_a = 15;
int  g_dual_cell_cfg = -1;
int  g_ctrl_mode = 1;
int  g_target_temp = 440;
int  g_pid_prof = 1;
int  g_use_shell_ctrl;
int  g_ext_guard = 1;
int  g_cool_hyst = 10;
int  g_full_soc = 100;

atomic_t   g_usr_target_ma    = ATOMIC_INIT(0);
atomic_t   g_usr_hb_seq       = ATOMIC_INIT(0);
atomic64_t g_usr_hb_ts_ns     = ATOMIC64_INIT(0);
atomic_t   g_usr_st_clamp_mc  = ATOMIC_INIT(0);
atomic_t   g_usr_st_min_mc    = ATOMIC_INIT(0);
atomic_t   g_usr_ap_clamp_mc  = ATOMIC_INIT(0);
atomic_t   g_usr_soft_exit    = ATOMIC_INIT(0);
atomic_t   g_usr_se_pct       = ATOMIC_INIT(0);
atomic_t   g_usr_ext_heat     = ATOMIC_INIT(0);
atomic_t   g_usr_lim_reason   = ATOMIC_INIT(0);
atomic_t   g_usr_ieq_ma       = ATOMIC_INIT(0);
atomic_t   g_usr_slope        = ATOMIC_INIT(0);
atomic_t   g_usr_osc_lvl      = ATOMIC_INIT(0);
atomic_t   g_usr_osc_pk       = ATOMIC_INIT(0);
atomic_t   g_usr_osc_tr       = ATOMIC_INIT(0);
atomic_t   g_usr_osc_md       = ATOMIC_INIT(0);
atomic_t   g_usr_wup_s        = ATOMIC_INIT(0);
atomic_t   g_usr_fcl_rescue_ma = ATOMIC_INIT(0);
atomic_t   g_usr_vp_fcl_100   = ATOMIC_INIT(0);
atomic_t   g_usr_t_ibat_lo    = ATOMIC_INIT(0);
atomic_t   g_usr_t_ibat_hi    = ATOMIC_INIT(0);
atomic_t   g_usr_req_action   = ATOMIC_INIT(0);

atomic_t   g_safe_bypass      = ATOMIC_INIT(1);
atomic_t   g_unloading        = ATOMIC_INIT(0);
atomic_t   g_fault_mask       = ATOMIC_INIT(0);
atomic_t   g_psy_valid        = ATOMIC_INIT(0);
atomic_t   g_cached_charging  = ATOMIC_INIT(0);
atomic_t   g_cached_soc       = ATOMIC_INIT(50);
atomic_t   g_cached_btemp     = ATOMIC_INIT(300);
atomic_t   g_cached_vbat      = ATOMIC_INIT(0);
atomic_t   g_vbat_valid       = ATOMIC_INIT(0);
atomic_t   g_cached_ibat_ma   = ATOMIC_INIT(0);
atomic_t   g_cached_ibat_dischg = ATOMIC_INIT(0);
atomic_t   g_cached_vbus_mv   = ATOMIC_INIT(0);
atomic_t   g_cached_ibus_ma   = ATOMIC_INIT(0);
atomic_t   g_cached_pwr_mw    = ATOMIC_INIT(0);
atomic_t   g_cached_fv_max_mv = ATOMIC_INIT(0);
atomic_t   g_design_vfull_mv  = ATOMIC_INIT(0);
atomic_t   g_is_dual_cell     = ATOMIC_INIT(0);
atomic_t   g_cached_shell_temp = ATOMIC_INIT(TEMP_INVALID);
atomic64_t g_shell_ts_ns      = ATOMIC64_INIT(0);
atomic64_t g_btemp_ts_ns      = ATOMIC64_INIT(0);
atomic_t   g_cached_ap_temp   = ATOMIC_INIT(0);
atomic64_t g_ap_ts_ns         = ATOMIC64_INIT(0);
atomic64_t g_ap_tz_ptr        = ATOMIC64_INIT(0);
atomic_t   g_ap_tz_prio       = ATOMIC_INIT(0);
atomic_t   g_ap_tz_spoof      = ATOMIC_INIT(0);
atomic_t   g_cached_tfg_temp  = ATOMIC_INIT(TEMP_INVALID);
atomic_t   g_tfg_derate_act   = ATOMIC_INIT(0);
atomic_t   g_cached_v1time_mv = ATOMIC_INIT(0);
atomic_t   g_cached_vntime_mv = ATOMIC_INIT(0);
atomic_t   g_cached_vcut_mv   = ATOMIC_INIT(0);
atomic64_t g_vcut_ts_ns       = ATOMIC64_INIT(0);
atomic_t   g_soft_full_100    = ATOMIC_INIT(0);
atomic_t   g_soft_full_dv_100 = ATOMIC_INIT(0);
atomic_t   g_reff_mohm        = ATOMIC_INIT(0);
atomic_t   g_fcl_hit_seq      = ATOMIC_INIT(0);
atomic_t   g_fcl_norm_sw_mv   = ATOMIC_INIT(0);
atomic_t   g_fcl_i2_streak    = ATOMIC_INIT(0);
atomic64_t g_soft_full_last_ns = ATOMIC64_INIT(0);
atomic_t   g_ladder_cur_max   = ATOMIC_INIT(0);
atomic_t   g_ladder_stock     = ATOMIC_INIT(0);
atomic_t   g_ladder_ours      = ATOMIC_INIT(0);
atomic_t   g_ladder_target    = ATOMIC_INIT(0);
atomic_t   g_ladder_cap       = ATOMIC_INIT(0);
atomic_t   g_ladder_full      = ATOMIC_INIT(0);
atomic_t   g_ladder_tempc     = ATOMIC_INIT(0);
atomic_t   g_ladder_specc     = ATOMIC_INIT(0);
atomic_t   g_ladder_pcc_en    = ATOMIC_INIT(0);
atomic_t   g_ladder_pcc       = ATOMIC_INIT(0);
atomic_t   g_puc_proto        = ATOMIC_INIT(PUC_PROTO_NONE);
atomic_t   g_ufcs_hw_cap_ma   = ATOMIC_INIT(0);
atomic_t   g_ufcs_soc_cap_ma  = ATOMIC_INIT(0);
atomic_t   g_ufcs_fcl_cap_ma  = ATOMIC_INIT(0);
atomic_t   g_ufcs_tas_ma      = ATOMIC_INIT(0);
atomic_t   g_ufcs_oem_step_ma = ATOMIC_INIT(0);
atomic_t   g_cached_tail_ma   = ATOMIC_INIT(0);
atomic_t   g_act_out_ma       = ATOMIC_INIT(0);
atomic_t   g_act_vguard       = ATOMIC_INIT(0);
atomic_t   g_vp_canary        = ATOMIC_INIT(0);
atomic_t   g_fv_canary        = ATOMIC_INIT(0);
atomic_t   g_sm_stemp_latched = ATOMIC_INIT(0);
atomic_t   g_sm_btemp_latched = ATOMIC_INIT(0);
atomic_t   g_sm_soc_latched   = ATOMIC_INIT(0);

atomic_t stat_calls      = ATOMIC_INIT(0);
atomic_t stat_overrides  = ATOMIC_INIT(0);
atomic_t stat_vbrake     = ATOMIC_INIT(0);
atomic_t stat_tz_spoof   = ATOMIC_INIT(0);
atomic_t stat_fv_ov      = ATOMIC_INIT(0);
atomic_t stat_fcl_sw_align = ATOMIC_INIT(0);
atomic_t stat_fcl_i2_filt  = ATOMIC_INIT(0);
atomic_t stat_tfg_derate = ATOMIC_INIT(0);
atomic_t stat_rehandshake = ATOMIC_INIT(0);
atomic_t stat_pdo_rec    = ATOMIC_INIT(0);
atomic_t stat_vp_lift    = ATOMIC_INIT(0);
atomic_t stat_vp_rb      = ATOMIC_INIT(0);
atomic_t stat_adsp_calls = ATOMIC_INIT(0);
atomic_t stat_adsp_cool_ov = ATOMIC_INIT(0);
atomic_t g_adsp_bcc_orig_100 = ATOMIC_INIT(0);
atomic_t g_adsp_bcc_out_100  = ATOMIC_INIT(0);
atomic_t g_adsp_cool_orig    = ATOMIC_INIT(0);

struct act_offsets g_off = {
	-1, -1, -1, -1, -1, -1, -1, -1,
	-1, -1, -1, -1, -1, 0,
	-1, -1, -1, -1, false,
	-1, -1, -1, -1, -1, -1,
	-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
};
struct act_strat_slot g_cgcl, g_puc, g_puc2;
DEFINE_RAW_SPINLOCK(g_act_lock);

static DEFINE_RAW_SPINLOCK(g_log_lock);
static char g_log_ring[ACT_LOG_RING_SZ];
static u32  g_log_head, g_log_len;
static u64  g_last_hv_ns;
static int  g_ir_v0_mv, g_ir_i0_ma;
static int  g_sf_prev_vbat, g_sf_prev_cur;

int rd_mem(void *dst, const void *src, size_t n)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 8, 0)
	return copy_from_kernel_nofault(dst, src, n);
#else
	return probe_kernel_read(dst, src, n);
#endif
}

bool rd_u32_checked(unsigned long a, u32 *out)
{
	u32 v = 0;

	if (!kaddr_valid(a) || (a & 3))
		return false;
	if (rd_mem(&v, (const void *)a, sizeof(v)) != 0)
		return false;
	*out = v;
	return true;
}

bool rd_u64_checked(unsigned long a, unsigned long *out)
{
	unsigned long v = 0;

	if (!kaddr_valid(a) || (a & 7))
		return false;
	if (rd_mem(&v, (const void *)a, sizeof(v)) != 0)
		return false;
	*out = v;
	return true;
}

int rd_str(char *dst, const void *src, size_t n)
{
	size_t i;

	if (!n)
		return -EINVAL;
	if (rd_mem(dst, src, n) != 0)
		return -EFAULT;
	for (i = 0; i < n; i++) {
		if (dst[i] == '\0')
			return 0;
	}
	dst[n - 1] = '\0';
	return 0;
}

bool a64_entry_ok(u32 insn)
{
	return insn == 0xd503233fu || insn == 0xd503245fu || insn == 0xd50324dfu ||
	       (insn & 0xffc003ffu) == 0xd10003ffu ||
	       (insn & 0xffc003e0u) == 0xa98003e0u ||
	       (insn & 0xffc003e0u) == 0xa90003e0u;
}

unsigned long lookup_sym_addr(const char *const *cands, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		struct kprobe kp;
		unsigned long addr = 0;

		if (!cands || !cands[i])
			continue;
		memset(&kp, 0, sizeof(kp));
		kp.symbol_name = cands[i];
		if (register_kprobe(&kp) == 0) {
			addr = (unsigned long)kp.addr;
			unregister_kprobe(&kp);
			if (kaddr_valid(addr))
				return addr;
		}
	}
	return 0;
}

void act_log_str(const char *msg, int len)
{
	unsigned long flags;
	int i;

	if (!msg || len <= 0)
		return;
	if (len > ACT_LOG_RING_SZ) {
		msg += (len - ACT_LOG_RING_SZ);
		len = ACT_LOG_RING_SZ;
	}
	raw_spin_lock_irqsave(&g_log_lock, flags);
	for (i = 0; i < len; i++) {
		g_log_ring[g_log_head] = msg[i];
		g_log_head = (g_log_head + 1) & (ACT_LOG_RING_SZ - 1);
	}
	g_log_len = min_t(u32, g_log_len + (u32)len, ACT_LOG_RING_SZ);
	raw_spin_unlock_irqrestore(&g_log_lock, flags);
}

int tas_log_get(char *buf, const struct kernel_param *kp)
{
	unsigned long flags;
	u32 start, n, i;

	(void)kp;
	raw_spin_lock_irqsave(&g_log_lock, flags);
	n = min_t(u32, g_log_len, PAGE_SIZE - 1);
	start = (g_log_head + ACT_LOG_RING_SZ - n) & (ACT_LOG_RING_SZ - 1);
	for (i = 0; i < n; i++)
		buf[i] = g_log_ring[(start + i) & (ACT_LOG_RING_SZ - 1)];
	raw_spin_unlock_irqrestore(&g_log_lock, flags);
	buf[n] = '\0';
	return (int)n;
}

bool act_wdog_alive(u64 now_ns)
{
	u64 last = (u64)atomic64_read(&g_usr_hb_ts_ns);

	return last != 0 && now_ns >= last && (now_ns - last) <= ACT_WDOG_TIMEOUT_NS;
}

void act_feed_wdog(int target_ma, int hb_seq, u64 now_ns)
{
	atomic_set(&g_usr_target_ma, clamp(target_ma, 0, 20000));
	atomic_set(&g_usr_hb_seq, hb_seq);
	atomic64_set(&g_usr_hb_ts_ns, (s64)now_ns);
}

void act_clear_wdog(void)
{
	atomic_set(&g_usr_target_ma, 0);
	atomic64_set(&g_usr_hb_ts_ns, 0);
	atomic_set(&g_usr_st_clamp_mc, 0);
	atomic_set(&g_usr_st_min_mc, 0);
	atomic_set(&g_usr_ap_clamp_mc, 0);
	atomic_set(&g_usr_soft_exit, 0);
	atomic_set(&g_usr_se_pct, 0);
	atomic_set(&g_usr_fcl_rescue_ma, 0);
	atomic_set(&g_usr_vp_fcl_100, 0);
	atomic_set(&g_usr_t_ibat_lo, 0);
	atomic_set(&g_usr_t_ibat_hi, 0);
}

void act_reset_session(bool unplug)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&g_act_lock, flags);
	g_last_hv_ns = 0;
	g_sf_prev_vbat = 0;
	g_sf_prev_cur = 0;
	g_ir_v0_mv = 0;
	g_ir_i0_ma = 0;
	raw_spin_unlock_irqrestore(&g_act_lock, flags);

	atomic_set(&g_act_out_ma, 0);
	atomic_set(&g_act_vguard, 0);
	atomic_set(&g_soft_full_100, 0);
	atomic_set(&g_soft_full_dv_100, 0);
	atomic_set(&g_reff_mohm, 0);
	atomic_set(&g_fcl_i2_streak, 0);
	atomic64_set(&g_soft_full_last_ns, 0);
	atomic_set(&g_ladder_cur_max, 0);
	atomic_set(&g_ladder_stock, 0);
	atomic_set(&g_ladder_ours, 0);
	atomic_set(&g_ladder_target, 0);
	atomic_set(&g_ladder_cap, 0);
	atomic_set(&g_ladder_full, 0);
	atomic_set(&g_ladder_tempc, 0);
	atomic_set(&g_ladder_specc, 0);
	atomic_set(&g_ladder_pcc_en, 0);
	atomic_set(&g_ladder_pcc, 0);
	atomic_set(&g_ufcs_hw_cap_ma, 0);
	atomic_set(&g_ufcs_soc_cap_ma, 0);
	atomic_set(&g_ufcs_fcl_cap_ma, 0);
	atomic_set(&g_ufcs_tas_ma, 0);
	atomic_set(&g_ufcs_oem_step_ma, 0);
	atomic_set(&g_cached_tail_ma, 0);
	atomic_set(&g_puc_proto, PUC_PROTO_NONE);
	if (unplug) {
		atomic_set(&g_fcl_hit_seq, 0);
		atomic_set(&g_usr_t_ibat_lo, 0);
		atomic_set(&g_usr_t_ibat_hi, 0);
		atomic_set(&g_cached_ibat_dischg, 0);
		atomic_set(&g_fcl_norm_sw_mv, 0);
		atomic_set(&g_cached_vcut_mv, 0);
		atomic64_set(&g_vcut_ts_ns, 0);
		atomic_set(&g_cached_v1time_mv, 0);
		atomic_set(&g_cached_vntime_mv, 0);
		atomic_set(&g_sm_stemp_latched, 0);
		atomic_set(&g_sm_btemp_latched, 0);
		atomic_set(&g_sm_soc_latched, 0);
		act_clear_wdog();
	}
}

int act_get_fresh_shell_temp(u64 now_ns)
{
	u64 ts = (u64)atomic64_read(&g_shell_ts_ns);
	int st = atomic_read(&g_cached_shell_temp);

	if (ts == 0 || now_ns < ts || (now_ns - ts) > 15000000000ULL)
		return TEMP_INVALID;
	return temp_d10_valid(st) ? st : TEMP_INVALID;
}

int act_get_vfull_mv(void)
{
	int fv = atomic_read(&g_cached_fv_max_mv);
	int dv = atomic_read(&g_design_vfull_mv);

	if (fv >= 4000 && fv <= 5200)
		return fv;
	if (dv >= 4000 && dv <= 5200)
		return dv;
	return 4500;
}

int act_get_vcut_mv(u64 now_ns)
{
	int vc = atomic_read(&g_cached_vcut_mv);
	u64 ts = (u64)atomic64_read(&g_vcut_ts_ns);

	if (vc > 3500 && vc < 5200 && ts > 0 && now_ns >= ts &&
	    (now_ns - ts) < 60000000000ULL)
		return vc;
	return 0;
}

int act_hw_cap_ceil_100(void)
{
	return clamp(READ_ONCE(g_hw_cap_max_a), 5, 25) * 10;
}

int act_tfg_derate_cap_100(u64 now_ns, int cap_100)
{
	int tfg = atomic_read(&g_cached_tfg_temp);
	int der;

	(void)now_ns;
	if (cap_100 <= 5 || !temp_d10_valid(tfg) || tfg < 720) {
		atomic_set(&g_tfg_derate_act, 0);
		return cap_100;
	}
	atomic_set(&g_tfg_derate_act, 1);
	atomic_inc(&stat_tfg_derate);
	if (tfg >= 775)
		return 5;
	der = 5 + ((cap_100 - 5) * (775 - tfg)) / 55;
	return clamp(der, 5, cap_100);
}

bool act_temp_cooldown_active(int stemp, int btemp)
{
	int smax = READ_ONCE(g_max_safe_temp);
	int bmax = clamp(READ_ONCE(g_batt_max_temp), 380, 520);

	if (temp_d10_valid(stemp)) {
		if (stemp >= smax)
			atomic_set(&g_sm_stemp_latched, 1);
		else if (atomic_read(&g_sm_stemp_latched) && stemp <= smax - 15)
			atomic_set(&g_sm_stemp_latched, 0);
	}
	if (temp_d10_valid(btemp)) {
		if (btemp >= bmax)
			atomic_set(&g_sm_btemp_latched, 1);
		else if (atomic_read(&g_sm_btemp_latched) && btemp <= bmax - 15)
			atomic_set(&g_sm_btemp_latched, 0);
	}
	return atomic_read(&g_sm_stemp_latched) != 0 || atomic_read(&g_sm_btemp_latched) != 0;
}

/* 400ms 通用 dV/dI Soft-FCL 护栏（兜底无原生 off_full 的低系统 6.1/150W 机型） */
int act_soft_fcl_update(u64 now_ns, int vbat_mv, int cur_100, int hw_cap_100, int v_ref_mv)
{
	u64 prev_ns;
	int sf = atomic_read(&g_soft_full_100);
	int dv_100 = atomic_read(&g_soft_full_dv_100);
	int k_cell = atomic_read(&g_is_dual_cell) ? 2 : 1;
	int probe_add, margin;

	if (hw_cap_100 <= 5 || vbat_mv < 2500 || v_ref_mv < 3800)
		return hw_cap_100;
	if (sf <= 0 || sf > hw_cap_100)
		sf = hw_cap_100;

	prev_ns = (u64)atomic64_read(&g_soft_full_last_ns);
	if (prev_ns != 0 && now_ns >= prev_ns && (now_ns - prev_ns) < SOFT_FCL_MIN_NS)
		return min(hw_cap_100, sf);
	if (atomic64_cmpxchg(&g_soft_full_last_ns, (s64)prev_ns, (s64)now_ns) != (s64)prev_ns)
		return min(hw_cap_100, sf);

	if (g_sf_prev_vbat > 2500 && g_sf_prev_cur > 0 && cur_100 != g_sf_prev_cur) {
		int dc = cur_100 - g_sf_prev_cur;
		int dv = vbat_mv - g_sf_prev_vbat;

		if ((dc >= 2 || dc <= -2) && ((dc > 0 && dv > 0) || (dc < 0 && dv < 0))) {
			int est = clamp((dv * 10) / dc, 2, 120);

			dv_100 = dv_100 > 0 ? ((dv_100 * 3 + est) / 4) : est;
			atomic_set(&g_soft_full_dv_100, dv_100);
		}
	}
	g_sf_prev_vbat = vbat_mv;
	g_sf_prev_cur = cur_100;

	margin = v_ref_mv - vbat_mv;
	if (margin <= 0) {
		sf = max(5, min(sf, cur_100) - 2);
	} else if (margin <= 12) {
		sf = max(5, min(sf, cur_100) - 1);
	} else if (margin >= 25 && sf < hw_cap_100) {
		int step_mv = max(dv_100 / 10, k_cell * 12);

		probe_add = (margin - 15) / max(step_mv, 1);
		probe_add = clamp(probe_add, 0, 2);
		sf = min(hw_cap_100, sf + probe_add);
	}
	atomic_set(&g_soft_full_100, sf);
	return min(hw_cap_100, sf);
}

/* 通用环路等效内阻 Reff (mΩ) 遥测估算（只读参考，不干预电流上限） */
void act_update_reff(int vbat_mv, int ibat_ma)
{
	unsigned long flags;

	if (vbat_mv < 2500 || ibat_ma < 500)
		return;
	raw_spin_lock_irqsave(&g_act_lock, flags);
	if (g_ir_v0_mv == 0) {
		g_ir_v0_mv = vbat_mv;
		g_ir_i0_ma = ibat_ma;
	} else {
		int di = ibat_ma - g_ir_i0_ma;

		if (di >= 500 || di <= -500) {
			int dv = vbat_mv - g_ir_v0_mv;

			if ((dv > 0 && di > 0) || (dv < 0 && di < 0)) {
				int r_inst = clamp((dv * 1000) / di, 20, 300);
				int prev = atomic_read(&g_reff_mohm);
				int r_est = prev > 0 ? ((prev * 3 + r_inst) / 4) : r_inst;

				atomic_set(&g_reff_mohm, r_est);
			}
			g_ir_v0_mv = vbat_mv;
			g_ir_i0_ma = ibat_ma;
		}
	}
	raw_spin_unlock_irqrestore(&g_act_lock, flags);
}

/* 核心 L0+L1 目标电流裁剪 + 250ms 高压贴边防熔断快降护栏 */
int act_eval_target_ma(u64 now_ns, int hw_cap_ma, int full_lim_ma, int orig_max_ma,
		       int vbat_mv, bool allow_boost, bool *passthrough_out)
{
	int usr_ma = atomic_read(&g_usr_target_ma);
	int min_ma = 500;
	int eff_ma, pwr_cap, v_cut, v1, v_ref, hv_ceil, prev_out;
	bool vg_act = atomic_read(&g_act_vguard) != 0;
	bool near_vcut, near_v1;
	unsigned long flags;

	if (passthrough_out)
		*passthrough_out = false;
	if (!act_wdog_alive(now_ns) || usr_ma <= 0) {
		atomic_set(&g_act_out_ma, 0);
		atomic_set(&g_act_vguard, 0);
		if (passthrough_out)
			*passthrough_out = true;
		return 0;
	}

	eff_ma = usr_ma;
	if (hw_cap_ma > 0 && eff_ma > hw_cap_ma)
		eff_ma = hw_cap_ma;
	if (full_lim_ma > 0 && eff_ma > full_lim_ma)
		eff_ma = full_lim_ma;
	if (!allow_boost && orig_max_ma > 0 && eff_ma > orig_max_ma)
		eff_ma = orig_max_ma;

	if (READ_ONCE(g_max_pwr_w) > 0 && vbat_mv > 2500) {
		int cells = atomic_read(&g_is_dual_cell) ? 2 : 1;

		pwr_cap = (READ_ONCE(g_max_pwr_w) * 1000000) / max(vbat_mv * cells, 3000);
		if (pwr_cap >= min_ma && eff_ma > pwr_cap)
			eff_ma = pwr_cap;
	}

	v_cut = act_get_vcut_mv(now_ns);
	v1 = atomic_read(&g_cached_v1time_mv);
	v_ref = (v_cut > 0) ? v_cut : ((v1 > 0) ? (v1 - 10) : 0);
	hv_ceil = (v_cut > 3500 && v_cut < 5200) ? (v_cut - 4) :
		  ((atomic_read(&g_cached_fv_max_mv) > 3500) ?
		   (atomic_read(&g_cached_fv_max_mv) - 10) : 0);
	near_vcut = (hv_ceil > 0 && vbat_mv >= hv_ceil);
	near_v1 = (v1 > 0 && vbat_mv >= v1 - 10);

	raw_spin_lock_irqsave(&g_act_lock, flags);
	prev_out = atomic_read(&g_act_out_ma);
	if (vbat_mv > 2500 && (near_vcut || near_v1)) {
		vg_act = true;
		if (prev_out > min_ma &&
		    (g_last_hv_ns == 0 || now_ns - g_last_hv_ns >= ACT_HV_STEP_NS)) {
			int vstep = ((v_cut > 0 && vbat_mv >= v_cut) || near_v1) ? 200 : 100;
			int stepped = max(min_ma, prev_out - vstep);
			int ibus = atomic_read(&g_cached_ibus_ma);

			if (ibus >= 300 && prev_out > ibus + 1000)
				stepped = max(min_ma, min(stepped, ((ibus + 50) / 100) * 100 - vstep));
			if (eff_ma > stepped)
				eff_ma = stepped;
			g_last_hv_ns = now_ns;
			atomic_inc(&stat_vbrake);
		} else if (prev_out > 0 && eff_ma > prev_out) {
			eff_ma = prev_out;
		}
	} else if (vg_act) {
		if (v_ref <= 0 || vbat_mv <= v_ref - 25)
			vg_act = false;
		else if (prev_out > 0 && eff_ma > prev_out)
			eff_ma = prev_out;
	} else if (v_cut > 0 && vbat_mv >= v_cut - 10 && prev_out > 0 && eff_ma > prev_out) {
		eff_ma = prev_out;
	}
	eff_ma = max(eff_ma, min_ma);
	atomic_set(&g_act_out_ma, eff_ma);
	atomic_set(&g_act_vguard, vg_act ? 1 : 0);
	raw_spin_unlock_irqrestore(&g_act_lock, flags);
	return eff_ma;
}

bool act_apply_offset_kv(const char *k, int iv)
{
	if (!strcmp(k, "vp_omax")) g_off.off_max = iv;
	else if (!strcmp(k, "vp_oap")) g_off.off_ap = iv;
	else if (!strcmp(k, "vp_ofull")) g_off.off_full = iv;
	else if (!strcmp(k, "vp_otmp")) g_off.off_temp = iv;
	else if (!strcmp(k, "vp_ospc")) g_off.off_spec = iv;
	else if (!strcmp(k, "vp_oexp")) g_off.off_expect = iv;
	else if (!strcmp(k, "vp_opce")) g_off.off_pcc_en = iv;
	else if (!strcmp(k, "vp_opcc")) g_off.off_pcc = iv;
	else if (!strcmp(k, "vp_ocrv")) g_off.off_curv_ptr = iv;
	else if (!strcmp(k, "vp_ocix")) g_off.off_curv_idx = iv;
	else if (!strcmp(k, "vp_ovbt")) g_off.off_batt_volt = iv;
	else if (!strcmp(k, "vp_otrg")) g_off.off_temp_reg = iv;
	else if (!strcmp(k, "vp_ofv1")) g_off.off_full_v1 = iv;
	else if (!strcmp(k, "vp_fvmx")) g_off.full_v_max_reg = iv;
	else if (!strcmp(k, "vp_otx")) g_off.off_txbuff = iv;
	else if (!strcmp(k, "vp_ocmd")) g_off.off_ask_cmd = iv;
	else if (!strcmp(k, "vp_oat")) g_off.off_adapter_type = iv;
	else if (!strcmp(k, "vp_oadj")) g_off.off_adjust_curr = iv;
	else if (!strcmp(k, "vp_ocdef")) g_off.has_cur_def = (iv != 0);
	else if (!strcmp(k, "uf_eoff")) g_off.uf_err_off = iv;
	else if (!strcmp(k, "uf_rrn")) g_off.uf_ready_rn = iv;
	else if (!strcmp(k, "uf_rimm")) g_off.uf_ready_imm = iv;
	else if (!strcmp(k, "uf_orn")) g_off.uf_online_rn = iv;
	else if (!strcmp(k, "uf_ooff")) g_off.uf_online_off = iv;
	else if (!strcmp(k, "uf_eimm")) g_off.uf_exit_imm = iv;
	else if (!strcmp(k, "cg_orow")) g_off.cg_rows = iv;
	else if (!strcmp(k, "cg_olvl")) g_off.cg_lvl = iv;
	else if (!strcmp(k, "cg_otmp")) g_off.cg_tmp = iv;
	else if (!strcmp(k, "puc_orow")) g_off.puc_rows = iv;
	else if (!strcmp(k, "puc_olvl")) g_off.puc_lvl = iv;
	else if (!strcmp(k, "puc_otmp")) g_off.puc_tmp = iv;
	else if (!strcmp(k, "puc_ocrv")) g_off.puc_crv = iv;
	else if (!strcmp(k, "puc2_orow")) g_off.puc2_rows = iv;
	else if (!strcmp(k, "puc2_olvl")) g_off.puc2_lvl = iv;
	else if (!strcmp(k, "puc2_otmp")) g_off.puc2_tmp = iv;
	else if (!strcmp(k, "puc2_ocrv")) g_off.puc2_crv = iv;
	else return false;
	return true;
}
