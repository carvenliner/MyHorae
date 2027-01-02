/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * flux_patch.c — 受限有界瞬态槽位执行器（entry 保存+改写 -> ret 强制原样还原）
 *
 * 覆盖全部微秒级/原厂结构体瞬态路径（所有偏移由用户态 fluxd 离线扫描注入）：
 *  1. voocphy 查表限流（ap/temp/spec/cur_max + pcc 观测 + Soft-FCL + 250ms 高压护栏）；
 *  2. wfv 暖区满压微秒级常温对齐（vol_event + fcl 双探针，返回即还原）；
 *  3. cgcl/puc/puc2 策略返回限流对齐 + 可逆 vbat_guard；
 *  4. AP-SVOOC 首帧 0x03 解锁 + 首帧 0x01 置 adjust_curr=5 确定性回落；
 *  5. 高通 ADSP UFCS 超时死锁 1 字节复位 + oplus_ufcs_pdo_set 15s 自动退避。
 */
#include "flux_act.h"

struct vp_ctx {
	unsigned long chip;
	u32 o_ap, o_max, o_full;
	bool w_ap, w_max, w_full;
};

struct fv_ctx {
	unsigned long chip;
	int off_v1;
	u32 o_v1, o_vn;
	bool wrote;
};

struct strat_ctx {
	int proto;
	unsigned long ptr;
	unsigned long out_ptr;
};

struct pdo_ctx {
	int vol_mv, curr_ma;
};

bool g_kp_cgcl_ok, g_kp_puc_ok, g_kp_puc2_ok, g_kp_vp_ok;
bool g_kp_vol_ok, g_kp_fcl_ok, g_kp_gauge_fcl_ok, g_kp_ufcs_pdo_ok, g_kp_adsp_ufcs_ok, g_kp_vp_tx_ok;
unsigned long g_vp_fn_addr, g_vol_fn_addr, g_fcl_fn_addr, g_adsp_ufcs_fn_addr;

static atomic_t g_vp_inflight = ATOMIC_INIT(0);
static atomic_t g_fv_inflight = ATOMIC_INIT(0);
static unsigned long g_vbat_guard_addr;
static u32 g_vbat_guard_orig, g_vbat_guard_new;
static bool g_vbat_guard_active;

static unsigned long g_vp_chip;
static bool g_vp_handled, g_vp_need_rb;
atomic_t g_vp_init_sent = ATOMIC_INIT(0);
static atomic_t g_ufcs_last_ok_ma = ATOMIC_INIT(0);
static atomic_t g_ufcs_boff_ma = ATOMIC_INIT(0);
static atomic64_t g_ufcs_boff_ts = ATOMIC64_INIT(0);

bool vp_is_inflight(void) { return atomic_read(&g_vp_inflight) > 0; }
void reset_vp_inflight(void) { atomic_set(&g_vp_inflight, 0); }
bool fv_is_inflight(void) { return atomic_read(&g_fv_inflight) > 0; }
void reset_fv_inflight(void) { atomic_set(&g_fv_inflight, 0); }

void puc_vbat_guard_restore(void)
{
	unsigned long flags, addr = 0;
	u32 orig = 0, newv = 0, cur = 0;
	bool act;

	raw_spin_lock_irqsave(&g_act_lock, flags);
	act = g_vbat_guard_active;
	if (act) {
		addr = g_vbat_guard_addr;
		orig = g_vbat_guard_orig;
		newv = g_vbat_guard_new;
		g_vbat_guard_active = false;
	}
	raw_spin_unlock_irqrestore(&g_act_lock, flags);
	if (act && kaddr_valid(addr) && rd_u32_checked(addr, &cur) && cur == newv)
		WRITE_ONCE(*(u32 *)addr, orig);
}

static void puc_vbat_guard_apply(unsigned long addr, u32 orig_val, bool is_2s)
{
	int orig_cell = is_2s ? (int)(orig_val / 2) : (int)orig_val;
	int new_cell;
	u32 new_val, cur = 0;
	unsigned long flags;

	if (!kaddr_valid(addr) || orig_cell < 4350 || orig_cell >= 4645)
		return;
	new_cell = min(orig_cell + 20, 4650);
	new_val = is_2s ? (u32)(new_cell * 2) : (u32)new_cell;
	if (new_val <= orig_val)
		return;
	raw_spin_lock_irqsave(&g_act_lock, flags);
	if (g_vbat_guard_active && g_vbat_guard_addr == addr && g_vbat_guard_new == new_val) {
		raw_spin_unlock_irqrestore(&g_act_lock, flags);
		return;
	}
	raw_spin_unlock_irqrestore(&g_act_lock, flags);
	puc_vbat_guard_restore();
	if (!rd_u32_checked(addr, &cur) || cur != orig_val)
		return;
	raw_spin_lock_irqsave(&g_act_lock, flags);
	g_vbat_guard_addr = addr;
	g_vbat_guard_orig = orig_val;
	g_vbat_guard_new = new_val;
	g_vbat_guard_active = true;
	raw_spin_unlock_irqrestore(&g_act_lock, flags);
	WRITE_ONCE(*(u32 *)addr, new_val);
}

void flux_patch_session_reset(void)
{
	unsigned long flags;

	puc_vbat_guard_restore();
	raw_spin_lock_irqsave(&g_act_lock, flags);
	g_vp_chip = 0;
	g_vp_handled = false;
	g_vp_need_rb = false;
	raw_spin_unlock_irqrestore(&g_act_lock, flags);
	atomic_set(&g_vp_init_sent, 0);
	atomic_set(&g_ufcs_last_ok_ma, 0);
	atomic_set(&g_ufcs_boff_ma, 0);
	atomic64_set(&g_ufcs_boff_ts, 0);
}

static bool fv_slot_valid(u32 v1, u32 vn, bool *is_2s, int *c_v1, int *c_vn)
{
	bool s2 = (v1 > 5500);
	int cv1 = s2 ? (int)(v1 / 2) : (int)v1;
	int cvn = s2 ? (int)(vn / 2) : (int)vn;

	if ((vn > 5500) != s2 || cv1 < 3800 || cv1 > 4750 || cvn < 3800 || cvn > 4750 || cvn > cv1 + 50)
		return false;
	*is_2s = s2;
	*c_v1 = cv1;
	*c_vn = cvn;
	return true;
}

static bool fv_validate_slot(unsigned long chip, u32 reg, int max_reg, int off_fv1,
			     bool is_cold, u32 *o1, u32 *on, u32 *n1, u32 *nn,
			     int *ncv1, int *ncvn)
{
	u32 p1 = 0, pn = 0, nv1 = 0, nvn = 0, w1 = 0, wn = 0, cur1 = 0, curn = 0;
	bool p2 = false, n2 = false, w2 = false, c2 = false;
	int pc1 = 0, pcn = 0, nc1 = 0, ncn = 0, wc1 = 0, wcn = 0, cc1 = 0, ccn = 0;
	unsigned long base;
	u32 mr;

	if (atomic_read(&g_fv_canary) < 0 || off_fv1 < 8 || max_reg < 5 || max_reg > 12)
		return false;
	mr = (u32)max_reg;
	if (!is_cold && reg != mr)
		return false;
	if (is_cold && reg >= mr - 1)
		return false;
	base = chip + (unsigned long)off_fv1;
	if (!rd_u32_checked(base + (unsigned long)(mr - 2) * 8UL, &p1) ||
	    !rd_u32_checked(base + (unsigned long)(mr - 2) * 8UL + 4UL, &pn) ||
	    !rd_u32_checked(base + (unsigned long)(mr - 1) * 8UL, &nv1) ||
	    !rd_u32_checked(base + (unsigned long)(mr - 1) * 8UL + 4UL, &nvn) ||
	    !rd_u32_checked(base + (unsigned long)mr * 8UL, &w1) ||
	    !rd_u32_checked(base + (unsigned long)mr * 8UL + 4UL, &wn))
		return false;
	if (p1 == 0 && nv1 == 0 && w1 == 0)
		return false;
	if (!fv_slot_valid(p1, pn, &p2, &pc1, &pcn) ||
	    !fv_slot_valid(nv1, nvn, &n2, &nc1, &ncn) ||
	    !fv_slot_valid(w1, wn, &w2, &wc1, &wcn) || p2 != n2 || n2 != w2) {
		atomic_set(&g_fv_canary, -1);
		return false;
	}
	if (!rd_u32_checked(base + (unsigned long)reg * 8UL, &cur1) ||
	    !rd_u32_checked(base + (unsigned long)reg * 8UL + 4UL, &curn) ||
	    !fv_slot_valid(cur1, curn, &c2, &cc1, &ccn) || c2 != n2 || nv1 <= cur1)
		return false;
	*o1 = cur1; *on = curn; *n1 = nv1; *nn = nvn; *ncv1 = nc1; *ncvn = ncn;
	return true;
}

static bool fv_override_allowed(int need_bit, int btemp, int stemp, int soc)
{
	int wfv = READ_ONCE(g_bypass_wfv) & WFV_MASK_ALL;
	int stop_s = READ_ONCE(g_stop_soc);

	if (!(wfv & need_bit) || !READ_ONCE(g_enable) || atomic_read(&g_safe_bypass) ||
	    READ_ONCE(g_soft_pause) || atomic_read(&g_usr_soft_exit) != 0)
		return false;
	if (stop_s < 100 && (soc >= stop_s || (atomic_read(&g_sm_soc_latched) && soc > stop_s - 3)))
		return false;
	if (act_temp_cooldown_active(stemp, btemp))
		return false;
	if (need_bit == WFV_MASK_COLD)
		return btemp >= COLD_BYPASS_MIN_D10 && btemp < COLD_BYPASS_MAX_D10;
	return btemp >= 150 && btemp < clamp(READ_ONCE(g_batt_max_temp), 380, 520);
}

/* ---- 1. voocphy 瞬态槽位改写与还原 ---- */
ACT_TESTABLE int voocphy_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct vp_ctx *ctx = (struct vp_ctx *)ri->data;
	unsigned long chip = (unsigned long)regs->regs[0];
	u32 cur_max = 0, ap = 0, full = 0, tmp = 0, spc = 0, exp = 0, pcc_en = 0, pcc = 0;
	int hw_cap_100, full_ma = 0, tgt_ma, tgt_100, vbat, btemp, eff_t, soc;
	u64 now_ns = ktime_get_boottime_ns();
	bool pt = false, allow_boost;

	memset(ctx, 0, sizeof(*ctx));
	atomic_inc(&stat_calls);
	if (!kaddr_valid(chip) || (chip & 7) || atomic_read(&g_vp_canary) < 0 ||
	    g_off.off_max < 0 || g_off.off_ap < 0 || g_off.off_temp < 0 || g_off.off_spec < 0)
		return 0;

	if (!rd_u32_checked(chip + g_off.off_max, &cur_max) ||
	    !rd_u32_checked(chip + g_off.off_ap, &ap) ||
	    !rd_u32_checked(chip + g_off.off_temp, &tmp) ||
	    !rd_u32_checked(chip + g_off.off_spec, &spc))
		return 0;
	if (g_off.off_full >= 0)
		rd_u32_checked(chip + g_off.off_full, &full);
	if (g_off.off_expect >= 0)
		rd_u32_checked(chip + g_off.off_expect, &exp);
	if (g_off.off_pcc_en >= 0)
		rd_u32_checked(chip + g_off.off_pcc_en, &pcc_en);
	if (g_off.off_pcc >= 0)
		rd_u32_checked(chip + g_off.off_pcc, &pcc);
	if (g_off.off_curv_ptr >= 0 && g_off.off_curv_idx >= 0) {
		unsigned long cptr = 0;
		u8 cidx = 0;
		u32 cv = 0, ci = 0;

		if (rd_u64_checked(chip + g_off.off_curv_ptr, &cptr) && kaddr_valid(cptr) &&
		    rd_mem(&cidx, (const void *)(chip + g_off.off_curv_idx), 1) == 0 &&
		    cidx < 30 && rd_u32_checked(cptr + (unsigned long)cidx * 0x14UL, &cv) &&
		    rd_u32_checked(cptr + (unsigned long)cidx * 0x14UL + 4, &ci)) {
			int i, max_v = (cv > 5500 && cv <= 10500) ? (int)(cv / 2) : (int)cv;
			int last_i = (int)ci;

			if (max_v >= 3500 && max_v <= 4700 && ci >= 5 && ci <= 250) {
				for (i = 0; i < 30; i++) {
					u32 ev = 0, ei = 0;
					u8 ex = 0;
					int ec;

					if (!rd_u32_checked(cptr + (unsigned long)i * 0x14UL, &ev) ||
					    !rd_u32_checked(cptr + (unsigned long)i * 0x14UL + 4, &ei))
						break;
					ec = (ev > 5500 && ev <= 10500) ? (int)(ev / 2) : (int)ev;
					if (ec < 3500 || ec > 4700 || ei < 5 || ei > 250)
						break;
					if (ec > max_v)
						max_v = ec;
					last_i = (int)ei;
					if (rd_mem(&ex, (const void *)(cptr + (unsigned long)i * 0x14UL + 8), 1) == 0 && ex == 1)
						break;
				}
				atomic_set(&g_cached_vcut_mv, max_v);
				atomic64_set(&g_vcut_ts_ns, (s64)now_ns);
				atomic_set(&g_cached_tail_ma, clamp(last_i * 100, 500, 2000));
			}
		}
	}

	btemp = atomic_read(&g_cached_btemp);
	eff_t = act_get_fresh_shell_temp(now_ns);
	soc = atomic_read(&g_cached_soc);
	/* 同步 100ms 硬件实时电芯电压 + 读取分温区 v1/vn（WFV 启用时同步抬升 vcut 至常温值防误杀） */
	if (g_off.off_batt_volt >= 0) {
		u32 vb_raw = 0, reg = 0;

		if (rd_u32_checked(chip + g_off.off_batt_volt, &vb_raw)) {
			int vc = (vb_raw > 5500 && vb_raw <= 10500) ? (int)(vb_raw / 2) : (int)vb_raw;

			if (vc >= 3000 && vc <= 4800) {
				atomic_set(&g_cached_vbat, vc);
				atomic_set(&g_vbat_valid, 1);
			}
		}
		if (g_off.off_temp_reg >= 0 && g_off.off_full_v1 >= 8 &&
		    rd_u32_checked(chip + g_off.off_temp_reg, &reg) &&
		    (g_off.full_v_max_reg <= 0 || (int)reg <= g_off.full_v_max_reg)) {
			bool is_cold = (g_off.full_v_max_reg >= 5 && (int)reg < g_off.full_v_max_reg - 1);
			int need_bit = ((int)reg == g_off.full_v_max_reg) ? WFV_MASK_WARM :
				       (is_cold ? WFV_MASK_COLD : 0);
			u32 o1 = 0, on = 0, n1 = 0, nn = 0, v1r = 0, vnr = 0;
			int nc1 = 0, ncn = 0;

			if (need_bit && fv_override_allowed(need_bit, btemp, eff_t, soc) &&
			    fv_validate_slot(chip, reg, g_off.full_v_max_reg, g_off.off_full_v1,
					     is_cold, &o1, &on, &n1, &nn, &nc1, &ncn)) {
				atomic_set(&g_cached_v1time_mv, nc1);
				atomic_set(&g_cached_vntime_mv, ncn);
				if (atomic_read(&g_cached_vcut_mv) < ncn) {
					atomic_set(&g_cached_vcut_mv, ncn);
					atomic64_set(&g_vcut_ts_ns, (s64)now_ns);
				}
			} else if (rd_u32_checked(chip + g_off.off_full_v1 + (unsigned long)reg * 8UL, &v1r) &&
				   rd_u32_checked(chip + g_off.off_full_v1 + (unsigned long)reg * 8UL + 4UL, &vnr)) {
				int v1c = (v1r > 5500 && v1r <= 10500) ? (int)(v1r / 2) : (int)v1r;
				int vnc = (vnr > 5500 && vnr <= 10500) ? (int)(vnr / 2) : (int)vnr;

				if (v1c >= 3800 && v1c <= 4750)
					atomic_set(&g_cached_v1time_mv, v1c);
				if (vnc >= 3800 && vnc <= 4750)
					atomic_set(&g_cached_vntime_mv, vnc);
			}
		}
	}

	atomic_set(&g_ladder_cur_max, (int)cur_max);
	atomic_set(&g_ladder_tempc, (int)tmp);
	atomic_set(&g_ladder_specc, (int)spc);
	atomic_set(&g_ladder_full, (int)full);
	atomic_set(&g_ladder_pcc_en, pcc_en ? 1 : 0);
	atomic_set(&g_ladder_pcc, (int)pcc);

	if (cur_max < 5 || cur_max > 250 || tmp < 5 || tmp > 250)
		return 0;
	hw_cap_100 = (int)tmp;
	if (spc > 0 && (int)spc < hw_cap_100)
		hw_cap_100 = (int)spc;
	hw_cap_100 = min(hw_cap_100, act_hw_cap_ceil_100());
	allow_boost = READ_ONCE(g_relax_cur_max);
	if (g_off.off_full >= 0 && full >= 5 && full <= 250) {
		int vp_r = atomic_read(&g_usr_vp_fcl_100);
		int eff_full = max_t(int, 5, (int)full - 1);

		/* 受控软回弹：仅在用户态确认大电压余量且内核看门狗/高压护栏均正常时瞬态抬升上限 */
		if (allow_boost && READ_ONCE(g_enable) && act_wdog_alive(now_ns) &&
		    !atomic_read(&g_safe_bypass) && !atomic_read(&g_act_vguard) &&
		    !READ_ONCE(g_soft_pause) && atomic_read(&g_usr_soft_exit) == 0 &&
		    vp_r > (int)full)
			eff_full = min(vp_r, hw_cap_100);
		full_ma = eff_full * 100;
		hw_cap_100 = min(hw_cap_100, eff_full);
	} else if (g_off.off_full < 0) {
		int vref = act_get_vcut_mv(now_ns);

		if (vref <= 0)
			vref = atomic_read(&g_cached_vntime_mv);
		if (vref < 3800) {
			/* 无原厂 FCL 且无有效满压参考时 fail-closed 禁止越过 cur_max */
			allow_boost = false;
		} else {
			vbat = atomic_read(&g_cached_vbat);
			hw_cap_100 = act_soft_fcl_update(now_ns, vbat,
							 (int)exp > 0 ? (int)exp : (int)cur_max,
							 hw_cap_100, vref);
		}
	}
	hw_cap_100 = act_tfg_derate_cap_100(now_ns, hw_cap_100);
	if (hw_cap_100 < 5)
		return 0;
	atomic_set(&g_ladder_cap, hw_cap_100);
	atomic_set(&g_ladder_stock, (int)cur_max);

	if (!READ_ONCE(g_enable) || atomic_read(&g_safe_bypass) || atomic_read(&g_unloading) ||
	    READ_ONCE(g_soft_pause) || atomic_read(&g_usr_soft_exit) != 0)
		return 0;
	if (act_temp_cooldown_active(eff_t, btemp))
		return 0;

	vbat = atomic_read(&g_cached_vbat);
	tgt_ma = act_eval_target_ma(now_ns, hw_cap_100 * 100, full_ma, (int)cur_max * 100,
				    vbat, allow_boost, &pt);
	if (pt || tgt_ma < 500) {
		atomic_set(&g_ladder_ours, 0);
		return 0;
	}

	tgt_100 = clamp((tgt_ma + 50) / 100, min(5, hw_cap_100), hw_cap_100);
	/* 串行化入口瞬态覆写（与 v4.0.9 一致）：防并发交错破坏 orig 还原值 */
	if (atomic_cmpxchg(&g_vp_inflight, 0, 1) != 0)
		return 0;
	if (!READ_ONCE(g_enable) || atomic_read(&g_safe_bypass) || atomic_read(&g_unloading)) {
		atomic_set(&g_vp_inflight, 0);
		return 0;
	}

	ctx->chip = chip;
	ctx->o_ap = ap;
	ctx->w_ap = true;
	WRITE_ONCE(*(u32 *)(chip + g_off.off_ap), (u32)tgt_100);
	atomic_set(&g_ladder_target, tgt_100);

	if (allow_boost && tgt_100 != (int)cur_max) {
		ctx->o_max = cur_max;
		ctx->w_max = true;
		WRITE_ONCE(*(u32 *)(chip + g_off.off_max), (u32)tgt_100);
		atomic_set(&g_ladder_ours, tgt_100);
	} else {
		atomic_set(&g_ladder_ours, 0);
	}
	if (allow_boost && g_off.off_full >= 0 && full >= 5 && tgt_100 > (int)full) {
		ctx->o_full = full;
		ctx->w_full = true;
		WRITE_ONCE(*(u32 *)(chip + g_off.off_full), (u32)tgt_100);
	}
	atomic_inc(&stat_overrides);
	return 0;
}

ACT_TESTABLE int voocphy_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct vp_ctx *ctx = (struct vp_ctx *)ri->data;

	(void)regs;
	if (!ctx->chip)
		return 0;
	if (ctx->w_ap)
		WRITE_ONCE(*(u32 *)(ctx->chip + g_off.off_ap), ctx->o_ap);
	if (ctx->w_max)
		WRITE_ONCE(*(u32 *)(ctx->chip + g_off.off_max), ctx->o_max);
	if (ctx->w_full)
		WRITE_ONCE(*(u32 *)(ctx->chip + g_off.off_full), ctx->o_full);
	atomic_set(&g_vp_inflight, 0);
	return 0;
}

/*
 * ---- 1.5 全局 FCL 总闸防误判探针（oplus_gauge_get_fcl_curr，通吃 SVOOC/UFCS/PPS）----
 * 原型: bool oplus_gauge_get_fcl_curr(int hw_vth, int sw_vth, int vbat, ...)
 *  1. 绝不修改 x0(hw_vth) 硬过压线；
 *  2. 仅当 hw_vth - sw_vth >= 100mV*k（确认进入暖区 4130mV / 凉区 4080mV，绝不误碰常温 40mV 第三方 UFCS/PPS）
 *     且 wfv 安全门禁允许时，将 x1(sw_vth) 瞬态对齐回本轮缓存的常温 sw_vth（兜底 hw_vth - 50mV*k）；
 *  3. i=0(硬过压) 与 i=1(sw_vth - 20mV) 零防抖立刻放行；仅对 i=2(sw_vth - 60mV 零扣流锁死档)
 *     执行 3 拍防抖，过滤单拍毛刺导致的永久锁死；
 *  4. 返回 true 时递增 g_fcl_hit_seq，给闭源 fluxd 提供 100% 精确的原厂撞线反馈。
 */
ACT_TESTABLE int gauge_fcl_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	int hw_vth = (int)(s32)regs->regs[0];
	int sw_vth = (int)(s32)regs->regs[1];
	int vbat = (int)(s32)regs->regs[2];
	int k = (hw_vth > 6000) ? 2 : 1;
	u64 now_ns = ktime_get_boottime_ns();

	(void)ri;
	if (hw_vth < 3800 * k || hw_vth > 4900 * k ||
	    sw_vth < 3500 * k || sw_vth > hw_vth ||
	    vbat < 2500 * k || vbat > 5500 * k)
		return 0;

	/* 缓存本轮常温态观测到的真实 sw_vth（常温差值 <= 80mV*k，兼容原厂 10mV 与第三方 40mV） */
	if (hw_vth - sw_vth <= 80 * k)
		atomic_set(&g_fcl_norm_sw_mv, sw_vth);

	if (!READ_ONCE(g_enable) || !act_wdog_alive(now_ns) || atomic_read(&g_safe_bypass) ||
	    READ_ONCE(g_soft_pause) || atomic_read(&g_usr_soft_exit) != 0) {
		atomic_set(&g_fcl_i2_streak, 0);
		return 0;
	}

	/* 温区 sw_vth 对齐（仅当落差 >= 100mV*k 铁证处于暖/凉区降压时介入） */
	if (hw_vth - sw_vth >= 100 * k) {
		int btemp = atomic_read(&g_cached_btemp);
		int eff_t = act_get_fresh_shell_temp(now_ns);
		int soc = atomic_read(&g_cached_soc);
		int need_bit = (btemp < 150) ? WFV_MASK_COLD : WFV_MASK_WARM;

		if (fv_override_allowed(need_bit, btemp, eff_t, soc)) {
			int norm_sw = atomic_read(&g_fcl_norm_sw_mv);
			int norm_k = (norm_sw > 6000) ? 2 : 1;
			int tgt_sw;

			if (norm_sw >= 3800 * k && norm_k == k && norm_sw <= hw_vth - 10 * k)
				tgt_sw = norm_sw;
			else
				tgt_sw = hw_vth - 50 * k;
			if (tgt_sw > sw_vth && tgt_sw < hw_vth) {
				regs->regs[1] = (u64)(unsigned int)tgt_sw;
				sw_vth = tgt_sw;
				atomic_inc(&stat_fcl_sw_align);
			}
		}
	}

	/* i=0(>=hw_vth) 与 i=1(>sw_vth-20mV*k) 零延迟放行；仅对 i=2(sw_vth-60mV*k..sw_vth-20mV*k) 3 拍防抖 */
	if (vbat >= hw_vth || vbat > sw_vth - 20 * k) {
		atomic_set(&g_fcl_i2_streak, 0);
	} else if (vbat > sw_vth - 60 * k) {
		int st = atomic_inc_return(&g_fcl_i2_streak);

		if (st < 3) {
			regs->regs[2] = (u64)(unsigned int)(sw_vth - 65 * k);
			atomic_inc(&stat_fcl_i2_filt);
		}
	} else {
		atomic_set(&g_fcl_i2_streak, 0);
	}
	return 0;
}

ACT_TESTABLE int gauge_fcl_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	(void)ri;
	if (regs_return_value(regs) != 0) {
		atomic_inc(&g_fcl_hit_seq);
		atomic_set(&g_fcl_i2_streak, 0);
	}
	return 0;
}

/* ---- 2. WFV 暖区/低温满压微秒级常温对齐与还原（精确校验 mr-2/mr-1/mr 三槽） ---- */
ACT_TESTABLE int wfv_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct fv_ctx *ctx = (struct fv_ctx *)ri->data;
	unsigned long chip = (unsigned long)regs->regs[0];
	u32 reg = 0, o1 = 0, on = 0, n1 = 0, nn = 0;
	int off_fv1 = READ_ONCE(g_off.off_full_v1);
	int off_trg = READ_ONCE(g_off.off_temp_reg);
	int max_reg = READ_ONCE(g_off.full_v_max_reg);
	int btemp, eff_t, soc, nc1 = 0, ncn = 0, need_bit;
	bool is_cold;
	u64 now_ns = ktime_get_boottime_ns();

	memset(ctx, 0, sizeof(*ctx));
	if (!kaddr_valid(chip) || (chip & 7) || off_fv1 < 8 || off_trg < 0 ||
	    max_reg < 5 || max_reg > 12 || atomic_read(&g_fv_canary) < 0 ||
	    !act_wdog_alive(now_ns))
		return 0;
	if (!rd_u32_checked(chip + off_trg, &reg) || (int)reg > max_reg)
		return 0;
	is_cold = ((int)reg < max_reg - 1);
	need_bit = ((int)reg == max_reg) ? WFV_MASK_WARM : (is_cold ? WFV_MASK_COLD : 0);
	if (!need_bit)
		return 0;
	btemp = atomic_read(&g_cached_btemp);
	eff_t = act_get_fresh_shell_temp(now_ns);
	soc = atomic_read(&g_cached_soc);
	if (!fv_override_allowed(need_bit, btemp, eff_t, soc))
		return 0;
	if (!fv_validate_slot(chip, reg, max_reg, off_fv1, is_cold,
			      &o1, &on, &n1, &nn, &nc1, &ncn))
		return 0;

	ctx->chip = chip;
	ctx->off_v1 = off_fv1 + (int)reg * 8;
	ctx->o_v1 = o1;
	ctx->o_vn = on;
	ctx->wrote = true;
	atomic_inc(&g_fv_inflight);
	WRITE_ONCE(*(u32 *)(chip + ctx->off_v1), n1);
	WRITE_ONCE(*(u32 *)(chip + ctx->off_v1 + 4), nn);
	atomic_set(&g_cached_v1time_mv, nc1);
	atomic_set(&g_cached_vntime_mv, ncn);
	atomic_inc(&stat_fv_ov);
	return 0;
}

ACT_TESTABLE int wfv_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct fv_ctx *ctx = (struct fv_ctx *)ri->data;

	(void)regs;
	if (!ctx->wrote)
		return 0;
	WRITE_ONCE(*(u32 *)(ctx->chip + ctx->off_v1), ctx->o_v1);
	WRITE_ONCE(*(u32 *)(ctx->chip + ctx->off_v1 + 4), ctx->o_vn);
	atomic_dec(&g_fv_inflight);
	return 0;
}

/* ---- 3. 通用策略返值覆写 (cgcl / puc / puc2，精确适配 int* 与 puc_strategy_ret_data) ---- */
static int strat_entry_common(struct kretprobe_instance *ri, struct pt_regs *regs, int proto)
{
	struct strat_ctx *ctx = (struct strat_ctx *)ri->data;

	ctx->proto = proto;
	ctx->ptr = (unsigned long)regs->regs[0];
	ctx->out_ptr = (unsigned long)regs->regs[1];
	return 0;
}

static int cgcl_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{ return strat_entry_common(ri, regs, PUC_PROTO_NONE); }
ACT_TESTABLE int puc_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{ return strat_entry_common(ri, regs, PUC_PROTO_UFCS); }
static int puc2_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{ return strat_entry_common(ri, regs, PUC_PROTO_PPS); }

ACT_TESTABLE int strat_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct strat_ctx *ctx = (struct strat_ctx *)ri->data;
	int rc = (int)regs_return_value(regs);
	unsigned long ibus_ptr = ctx->out_ptr, last_vb_addr = 0;
	u32 u0 = 0, u1 = 0, u2 = 0, last_vb_orig = 0;
	s32 cur_ma = 0;
	bool last_vb_2s = false, pt = false;
	u64 now_ns = ktime_get_boottime_ns();
	int hw_ma, fcl_ma, tgt_ma, pcrv_off;

	if (rc < 0 || !kaddr_valid(ctx->out_ptr) || (ctx->out_ptr & 3))
		return 0;
	atomic_inc(&stat_calls);
	if (!rd_u32_checked(ctx->out_ptr, &u0))
		return 0;

	if (ctx->proto != PUC_PROTO_NONE) {
		atomic_set(&g_puc_proto, ctx->proto);
		if (rd_u32_checked(ctx->out_ptr + 4, &u1) &&
		    rd_u32_checked(ctx->out_ptr + 8, &u2) &&
		    (s32)u0 >= 4000 && (s32)u0 <= 25000 &&
		    (s32)u1 >= 3000 && (s32)u1 <= 10500 &&
		    (s32)u2 >= 500 && (s32)u2 <= 15000) {
			int vb_cell = ((s32)u1 > 5500) ? ((s32)u1 / 2) : (s32)u1;

			ibus_ptr = ctx->out_ptr + 8;
			cur_ma = (s32)u2;
			if (vb_cell >= 3500 && vb_cell <= 4700) {
				atomic_set(&g_cached_vcut_mv, vb_cell);
				atomic64_set(&g_vcut_ts_ns, (s64)now_ns);
			}
			pcrv_off = (ctx->proto == PUC_PROTO_PPS) ? g_off.puc2_crv : g_off.puc_crv;
			if (pcrv_off >= 0 && kaddr_valid(ctx->ptr)) {
				unsigned long cdata = 0;
				u32 cnum = 0, rv = 0;

				if (rd_u64_checked(ctx->ptr + pcrv_off, &cdata) &&
				    rd_u32_checked(ctx->ptr + pcrv_off + 8, &cnum) &&
				    kaddr_valid(cdata) && cnum >= 1 && cnum <= 16 &&
				    rd_u32_checked(cdata + (unsigned long)(cnum - 1) * 20 + 4, &rv) &&
				    rv >= 3500 && rv <= 10500) {
					int cell = (rv > 5500) ? (int)(rv / 2) : (int)rv;

					atomic_set(&g_cached_vcut_mv, cell);
					atomic64_set(&g_vcut_ts_ns, (s64)now_ns);
					last_vb_addr = cdata + (unsigned long)(cnum - 1) * 20 + 4;
					last_vb_orig = rv;
					last_vb_2s = (rv > 5500);
				}
			}
		} else {
			cur_ma = (s32)u0;
		}
	} else {
		cur_ma = (s32)u0;
	}

	if (cur_ma >= 500 && cur_ma <= 15000 && ctx->proto != PUC_PROTO_NONE)
		atomic_set(&g_ufcs_oem_step_ma, cur_ma);

	if (cur_ma < 500 || cur_ma > 15000 || !READ_ONCE(g_enable) ||
	    atomic_read(&g_safe_bypass) || atomic_read(&g_unloading) ||
	    READ_ONCE(g_soft_pause) || atomic_read(&g_usr_soft_exit) != 0) {
		if (ctx->proto != PUC_PROTO_NONE)
			puc_vbat_guard_restore();
		return 0;
	}

	hw_ma = atomic_read(&g_ufcs_hw_cap_ma);
	fcl_ma = atomic_read(&g_ufcs_fcl_cap_ma);
	{
		int fcl_r = atomic_read(&g_usr_fcl_rescue_ma);

		if (fcl_ma >= 500 && fcl_r > fcl_ma && !atomic_read(&g_act_vguard) &&
		    !atomic_read(&g_tfg_derate_act) && act_wdog_alive(now_ns))
			fcl_ma = fcl_r;
	}
	tgt_ma = act_eval_target_ma(now_ns, hw_ma > 0 ? hw_ma : act_hw_cap_ceil_100() * 100,
				    fcl_ma, cur_ma, atomic_read(&g_cached_vbat),
				    READ_ONCE(g_relax_cur_max), &pt);
	if (pt || tgt_ma < 500) {
		atomic_set(&g_ufcs_tas_ma, 0);
		return 0;
	}
	tgt_ma = ((tgt_ma + 50) / 100) * 100;
	atomic_set(&g_ufcs_tas_ma, tgt_ma);
	if (tgt_ma != cur_ma) {
		WRITE_ONCE(*(s32 *)ibus_ptr, tgt_ma);
		atomic_inc(&stat_overrides);
	}
	if (ctx->proto != PUC_PROTO_NONE && READ_ONCE(g_relax_cur_max) &&
	    last_vb_addr && last_vb_orig && atomic_read(&g_vbat_valid)) {
		int vc = atomic_read(&g_cached_vcut_mv);
		int vb = atomic_read(&g_cached_vbat);

		if (vc >= 4350 && vb >= vc - 60)
			puc_vbat_guard_apply(last_vb_addr, last_vb_orig, last_vb_2s);
	}
	return 0;
}

/* ---- 4. AP-SVOOC 首帧 0x03 解锁 + 0x01 确定性回落 ---- */
static int vp_reset_pre(struct kprobe *p, struct pt_regs *regs)
{
	unsigned long flags;

	(void)p;
	(void)regs;
	raw_spin_lock_irqsave(&g_act_lock, flags);
	g_vp_chip = 0;
	g_vp_handled = false;
	g_vp_need_rb = false;
	raw_spin_unlock_irqrestore(&g_act_lock, flags);
	atomic_set(&g_vp_init_sent, 0);
	return 0;
}

ACT_TESTABLE int vp_tx_pre(struct kprobe *p, struct pt_regs *regs)
{
	unsigned long chip = (unsigned long)regs->regs[0];
	u8 cmd = 0, tx0 = 0, tx1 = 0, adj = 1;
	u32 atype = 0, c_exp = 0, c_max = 0, c_ap = 0, c_def = 0, c_tmp = 0, c_spc = 0, c_ful = 0, tgt;
	unsigned long flags;

	(void)p;
	if (!kaddr_valid(chip) || (chip & 7) || g_off.off_txbuff < 0 ||
	    g_off.off_ask_cmd < 0 || g_off.off_adapter_type < 0 || g_off.off_expect < 4 ||
	    !g_off.has_cur_def)
		return 0;
	if (rd_mem(&cmd, (const void *)(chip + g_off.off_ask_cmd), 1) != 0)
		return 0;

	if (cmd == 0x01u) {
		raw_spin_lock_irqsave(&g_act_lock, flags);
		if (g_vp_need_rb && chip == g_vp_chip) {
			g_vp_need_rb = false;
			if (g_off.off_adjust_curr >= 0 &&
			    rd_mem(&adj, (const void *)(chip + g_off.off_adjust_curr), 1) == 0 &&
			    adj == 0) {
				WRITE_ONCE(*(u8 *)(chip + g_off.off_adjust_curr), 5u);
				atomic_inc(&stat_vp_rb);
			}
		}
		raw_spin_unlock_irqrestore(&g_act_lock, flags);
		return 0;
	}
	if (cmd != 0x03u || !READ_ONCE(g_enable) || !act_wdog_alive(ktime_get_boottime_ns()) ||
	    !READ_ONCE(g_relax_cur_max) || atomic_read(&g_safe_bypass) || READ_ONCE(g_soft_pause))
		return 0;
	if (!rd_u32_checked(chip + g_off.off_adapter_type, &atype) || atype != 2u)
		return 0;

	raw_spin_lock_irqsave(&g_act_lock, flags);
	if (chip != g_vp_chip) {
		g_vp_chip = chip;
		g_vp_handled = false;
		g_vp_need_rb = false;
	}
	if (g_vp_handled) {
		raw_spin_unlock_irqrestore(&g_act_lock, flags);
		return 0;
	}
	if (rd_mem(&tx0, (const void *)(chip + g_off.off_txbuff), 1) != 0 ||
	    rd_mem(&tx1, (const void *)(chip + g_off.off_txbuff + 1), 1) != 0 ||
	    !rd_u32_checked(chip + g_off.off_expect, &c_exp) ||
	    !rd_u32_checked(chip + g_off.off_max, &c_max) ||
	    !rd_u32_checked(chip + g_off.off_ap, &c_ap) ||
	    !rd_u32_checked(chip + g_off.off_expect - 4, &c_def) ||
	    !rd_u32_checked(chip + g_off.off_temp, &c_tmp) ||
	    !rd_u32_checked(chip + g_off.off_spec, &c_spc)) {
		raw_spin_unlock_irqrestore(&g_act_lock, flags);
		return 0;
	}
	if (c_exp < 1 || c_exp > 127 || (tx0 & 0x7fu) != c_exp || (tx1 & 0xfcu) != 0 ||
	    c_def < 10 || c_def > 127 || c_tmp < 10 || c_tmp > 127) {
		raw_spin_unlock_irqrestore(&g_act_lock, flags);
		return 0;
	}
	tgt = min(c_def, c_tmp);
	if (c_spc >= 10 && c_spc <= 127 && c_spc < tgt)
		tgt = c_spc;
	if (g_off.off_full >= 0 && rd_u32_checked(chip + g_off.off_full, &c_ful) &&
	    c_ful >= 10 && c_ful <= 127 && c_ful < tgt)
		tgt = c_ful;
	tgt = min_t(u32, tgt, min_t(u32, (u32)act_hw_cap_ceil_100(), 127u));
	g_vp_handled = true;
	if (tgt > c_exp && (c_max == c_exp || (c_ap == c_exp && READ_ONCE(g_bypass_led)))) {
		WRITE_ONCE(*(u8 *)(chip + g_off.off_txbuff), (u8)((tx0 & 0x80u) | (tgt & 0x7fu)));
		if (g_off.off_adjust_curr >= 0)
			g_vp_need_rb = true;
		else
			WRITE_ONCE(*(u32 *)(chip + g_off.off_expect), tgt);
		atomic_set(&g_vp_init_sent, 1);
		atomic_inc(&stat_vp_lift);
	}
	raw_spin_unlock_irqrestore(&g_act_lock, flags);
	return 0;
}

/* ---- 5. 高通 ADSP UFCS 超时死锁 1 字节复位 + PDO 错误退避 ---- */
static int ufcs_pdo_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct pdo_ctx *ctx = (struct pdo_ctx *)ri->data;
	u64 now_ns = ktime_get_boottime_ns();
	int boff = atomic_read(&g_ufcs_boff_ma);
	u64 ts = (u64)atomic64_read(&g_ufcs_boff_ts);

	ctx->vol_mv = (int)regs->regs[1];
	ctx->curr_ma = (int)regs->regs[2];
	if (READ_ONCE(g_enable) && !atomic_read(&g_safe_bypass) && act_wdog_alive(now_ns) &&
	    boff >= 500 && ts > 0 && now_ns >= ts && (now_ns - ts) <= 15000000000ULL &&
	    ctx->curr_ma > boff) {
		regs->regs[2] = (unsigned long)boff;
		ctx->curr_ma = boff;
	}
	return 0;
}

static int ufcs_pdo_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct pdo_ctx *ctx = (struct pdo_ctx *)ri->data;
	int rc = (int)regs_return_value(regs);

	if (rc == 0 && ctx->curr_ma >= 500) {
		atomic_set(&g_ufcs_last_ok_ma, ctx->curr_ma);
	} else if (rc < 0 && READ_ONCE(g_enable) && !atomic_read(&g_safe_bypass)) {
		int ok = atomic_read(&g_ufcs_last_ok_ma);
		int nxt = max(500, ctx->curr_ma - 200);

		if (ok >= 500 && ok < nxt)
			nxt = ok;
		atomic_set(&g_ufcs_boff_ma, nxt);
		atomic64_set(&g_ufcs_boff_ts, (s64)ktime_get_boottime_ns());
	}
	return 0;
}

ACT_TESTABLE int adsp_ufcs_recover_pre(struct kprobe *p, struct pt_regs *regs)
{
	unsigned long r_va, o_va, e_va = 0;
	u32 online = 0;
	u8 ready = 1, exit_f = 0;

	(void)p;
	if (!READ_ONCE(g_enable) || !act_wdog_alive(ktime_get_boottime_ns()) ||
	    atomic_read(&g_unloading) || !a64_callee_reg(g_off.uf_ready_rn) ||
	    !a64_callee_reg(g_off.uf_online_rn) || g_off.uf_ready_imm < 0 || g_off.uf_online_off < 0)
		return 0;
	r_va = (unsigned long)regs->regs[g_off.uf_ready_rn] + g_off.uf_ready_imm;
	o_va = (unsigned long)regs->regs[g_off.uf_online_rn] + g_off.uf_online_off;
	if (g_off.uf_exit_imm >= 0)
		e_va = (unsigned long)regs->regs[g_off.uf_ready_rn] + g_off.uf_exit_imm;
	if (!kaddr_valid(r_va) || !rd_u32_checked(o_va, &online) || !online)
		return 0;
	if (rd_mem(&ready, (const void *)r_va, 1) != 0 || ready != 0)
		return 0;
	if (e_va && (rd_mem(&exit_f, (const void *)e_va, 1) != 0 || exit_f != 0))
		return 0;
	WRITE_ONCE(*(u8 *)r_va, 1u);
	atomic_inc(&stat_pdo_rec);
	return 0;
}

static struct kretprobe g_vp_krp   = { .entry_handler = voocphy_entry, .handler = voocphy_ret, .data_size = sizeof(struct vp_ctx), .maxactive = 16 };
static struct kretprobe g_gauge_fcl_krp = { .entry_handler = gauge_fcl_entry, .handler = gauge_fcl_ret, .maxactive = 16 };
static struct kretprobe g_vol_krp  = { .entry_handler = wfv_entry, .handler = wfv_ret, .data_size = sizeof(struct fv_ctx), .maxactive = 8 };
static struct kretprobe g_fcl_krp  = { .entry_handler = wfv_entry, .handler = wfv_ret, .data_size = sizeof(struct fv_ctx), .maxactive = 8 };
static struct kretprobe g_cgcl_krp = { .entry_handler = cgcl_entry, .handler = strat_ret, .data_size = sizeof(struct strat_ctx), .maxactive = 16 };
static struct kretprobe g_puc_krp  = { .entry_handler = puc_entry, .handler = strat_ret, .data_size = sizeof(struct strat_ctx), .maxactive = 16 };
static struct kretprobe g_puc2_krp = { .entry_handler = puc2_entry, .handler = strat_ret, .data_size = sizeof(struct strat_ctx), .maxactive = 16 };
static struct kretprobe g_pdo_krp  = { .entry_handler = ufcs_pdo_entry, .handler = ufcs_pdo_ret, .data_size = sizeof(struct pdo_ctx), .maxactive = 8 };
static struct kprobe g_vp_rst_kp   = { .pre_handler = vp_reset_pre };
static struct kprobe g_vp_tx_kp    = { .pre_handler = vp_tx_pre };
static struct kprobe g_adsp_uf_kp  = { .pre_handler = adsp_ufcs_recover_pre };

void flux_patch_resolve_all(void)
{
	static const char *const vp_s[]   = { "oplus_chg_v2:oplus_voocphy_set_fastchg_current", "oplus_chg:oplus_voocphy_set_fastchg_current", "oplus_voocphy_set_fastchg_current" };
	static const char *const vol_s[]  = { "oplus_voocphy_vol_event_handle" };
	static const char *const fcl_s[]  = { "oplus_voocphy_check_fcl_curr" };
	static const char *const cgcl_s[] = { "oplus_chg_v2:cgcl_strategy_get_data", "cgcl_strategy_get_data" };
	static const char *const puc2_s[] = { "oplus_chg_v2:puc2_strategy_get_data", "puc2_strategy_get_data" };
	static const char *const puc_s[]  = { "oplus_chg_v2:puc_strategy_get_data", "puc_strategy_get_data" };
	static const char *const uf_s[]   = { "oplus_chg_v2:oplus_chg_adsp_ufcs_pdo_set", "oplus_chg_adsp_ufcs_pdo_set" };

	g_vp_fn_addr = lookup_sym_addr(vp_s, ARRAY_SIZE(vp_s));
	if (!READ_ONCE(g_chg_v1)) {
		g_vol_fn_addr = lookup_sym_addr(vol_s, ARRAY_SIZE(vol_s));
		g_fcl_fn_addr = lookup_sym_addr(fcl_s, ARRAY_SIZE(fcl_s));
		g_cgcl.gd_addr = lookup_sym_addr(cgcl_s, ARRAY_SIZE(cgcl_s));
		g_puc2.gd_addr = lookup_sym_addr(puc2_s, ARRAY_SIZE(puc2_s));
		g_puc.gd_addr = g_puc2.gd_addr ? 0 : lookup_sym_addr(puc_s, ARRAY_SIZE(puc_s));
		g_adsp_ufcs_fn_addr = lookup_sym_addr(uf_s, ARRAY_SIZE(uf_s));
	}
}

static bool reg_krp_addr(struct kretprobe *krp, unsigned long addr)
{
	if (!kaddr_valid(addr))
		return false;
	krp->kp.symbol_name = NULL;
	krp->kp.addr = (kprobe_opcode_t *)addr;
	krp->kp.flags = 0;
	krp->nmissed = 0;
	return register_kretprobe(krp) == 0;
}

void flux_patch_attach_deferred(void)
{
	if (!READ_ONCE(g_probes_attached) || atomic_read(&g_unloading) || READ_ONCE(g_chg_v1))
		return;
	if (!READ_ONCE(g_kp_vol_ok) && g_off.off_full_v1 >= 8 && g_off.off_temp_reg >= 0 &&
	    reg_krp_addr(&g_vol_krp, g_vol_fn_addr))
		WRITE_ONCE(g_kp_vol_ok, true);
	if (!READ_ONCE(g_kp_fcl_ok) && g_off.off_full_v1 >= 8 && g_off.off_temp_reg >= 0 &&
	    reg_krp_addr(&g_fcl_krp, g_fcl_fn_addr))
		WRITE_ONCE(g_kp_fcl_ok, true);
	if (!READ_ONCE(g_kp_adsp_ufcs_ok) && kaddr_valid(g_adsp_ufcs_fn_addr) &&
	    g_off.uf_err_off >= 0 && a64_callee_reg(g_off.uf_ready_rn)) {
		u32 insn = 0;

		if (rd_u32_checked(g_adsp_ufcs_fn_addr + g_off.uf_err_off, &insn) &&
		    insn == 0x12800000u) {
			g_adsp_uf_kp.symbol_name = NULL;
			g_adsp_uf_kp.addr = (kprobe_opcode_t *)(g_adsp_ufcs_fn_addr + g_off.uf_err_off);
			g_adsp_uf_kp.flags = 0;
			if (register_kprobe(&g_adsp_uf_kp) == 0)
				WRITE_ONCE(g_kp_adsp_ufcs_ok, true);
		}
	}
}

void flux_patch_probes_attach(void)
{
	if (reg_krp_addr(&g_cgcl_krp, g_cgcl.gd_addr)) WRITE_ONCE(g_kp_cgcl_ok, true);
	if (reg_krp_addr(&g_puc_krp, g_puc.gd_addr))   WRITE_ONCE(g_kp_puc_ok, true);
	if (reg_krp_addr(&g_puc2_krp, g_puc2.gd_addr)) WRITE_ONCE(g_kp_puc2_ok, true);
	if (reg_krp_addr(&g_vp_krp, g_vp_fn_addr))     WRITE_ONCE(g_kp_vp_ok, true);

	if (!READ_ONCE(g_chg_v1)) {
		g_gauge_fcl_krp.kp.symbol_name = "oplus_gauge_get_fcl_curr";
		g_gauge_fcl_krp.kp.addr = NULL;
		g_gauge_fcl_krp.kp.flags = 0;
		if (register_kretprobe(&g_gauge_fcl_krp) == 0)
			WRITE_ONCE(g_kp_gauge_fcl_ok, true);
		g_pdo_krp.kp.symbol_name = "oplus_ufcs_pdo_set";
		g_pdo_krp.kp.addr = NULL;
		g_pdo_krp.kp.flags = 0;
		if (register_kretprobe(&g_pdo_krp) == 0)
			WRITE_ONCE(g_kp_ufcs_pdo_ok, true);
		g_vp_rst_kp.symbol_name = "oplus_voocphy_reset_variables";
		g_vp_rst_kp.addr = NULL;
		g_vp_rst_kp.flags = 0;
		(void)register_kprobe(&g_vp_rst_kp);
		g_vp_tx_kp.symbol_name = "oplus_voocphy_set_txbuff";
		g_vp_tx_kp.addr = NULL;
		g_vp_tx_kp.flags = 0;
		if (register_kprobe(&g_vp_tx_kp) == 0)
			WRITE_ONCE(g_kp_vp_tx_ok, true);
	}
}

void flux_patch_probes_detach(void)
{
	if (READ_ONCE(g_kp_adsp_ufcs_ok)) { unregister_kprobe(&g_adsp_uf_kp); WRITE_ONCE(g_kp_adsp_ufcs_ok, false); }
	if (READ_ONCE(g_kp_gauge_fcl_ok)) { unregister_kretprobe(&g_gauge_fcl_krp); WRITE_ONCE(g_kp_gauge_fcl_ok, false); }
	if (READ_ONCE(g_kp_ufcs_pdo_ok))  { unregister_kretprobe(&g_pdo_krp); WRITE_ONCE(g_kp_ufcs_pdo_ok, false); }
	if (READ_ONCE(g_kp_vp_tx_ok))     { unregister_kprobe(&g_vp_tx_kp); WRITE_ONCE(g_kp_vp_tx_ok, false); }
	if (g_vp_rst_kp.addr)             { unregister_kprobe(&g_vp_rst_kp); g_vp_rst_kp.addr = NULL; }
	if (READ_ONCE(g_kp_fcl_ok))       { unregister_kretprobe(&g_fcl_krp); WRITE_ONCE(g_kp_fcl_ok, false); }
	if (READ_ONCE(g_kp_vol_ok))       { unregister_kretprobe(&g_vol_krp); WRITE_ONCE(g_kp_vol_ok, false); }
	reset_fv_inflight();
	puc_vbat_guard_restore();
	if (READ_ONCE(g_kp_vp_ok))        { unregister_kretprobe(&g_vp_krp); reset_vp_inflight(); WRITE_ONCE(g_kp_vp_ok, false); }
	if (READ_ONCE(g_kp_puc2_ok))      { unregister_kretprobe(&g_puc2_krp); WRITE_ONCE(g_kp_puc2_ok, false); }
	if (READ_ONCE(g_kp_puc_ok))       { unregister_kretprobe(&g_puc_krp); WRITE_ONCE(g_kp_puc_ok, false); }
	if (READ_ONCE(g_kp_cgcl_ok))      { unregister_kretprobe(&g_cgcl_krp); WRITE_ONCE(g_kp_cgcl_ok, false); }
}
