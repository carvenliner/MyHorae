#include "svooc_tune.h"

int cgcl_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct cgcl_ctx *ctx = (struct cgcl_ctx *)ri->data;

	ctx->cgcl = (unsigned long)regs->regs[0];
	ctx->out_ptr = (unsigned long)regs->regs[1];
	return 0;
}

int strategy_ret_common(struct cgcl_ctx *ctx, struct pt_regs *regs,
			       struct strat_desc *sd, bool is_puc)
{
	int ret = (int)regs->regs[0];
	unsigned long flags;
	s32 shell_temp = 0;
	u64 now_ns;
	int out_lvl = -1, soc, btemp;

	if (ret < 0 || !kaddr_valid(ctx->cgcl) || (ctx->cgcl & 7) ||
	    !kaddr_valid(ctx->out_ptr) || (ctx->out_ptr & 3))
		return 0;

	atomic_inc(&stat_calls);
	soc = atomic_read(&g_cached_soc);
	btemp = atomic_read(&g_cached_btemp);

	tune_lock(&flags);
	if (!sd->bounds.ready)
		detect_bounds_locked(ctx->cgcl, sd, 15000);

	if (!READ_ONCE(enable) || !sd->bounds.ready || !atomic_read(&g_psy_valid)) {
		tune_unlock(flags);
		return 0;
	}

	/* 高电量自动退出接管（带 3% 滞回防边界抖动） */
	if (g_active_cfg.stop_soc < 100) {
		if (soc >= g_active_cfg.stop_soc) {
			WRITE_ONCE(sm_soc_latched, true);
			sm_cur_idx = -1;
			tune_unlock(flags);
			return 0;
		}
		if (sm_soc_latched && soc > g_active_cfg.stop_soc - 3) {
			tune_unlock(flags);
			return 0;
		}
		WRITE_ONCE(sm_soc_latched, false);
	}

	now_ns = ktime_get_boottime_ns();
	{
		u32 raw_t = 0;
		int ref_t = atomic_read(&g_cached_shell_temp);

		if (!rd_u32_checked(ctx->cgcl + (unsigned long)sd->last_temp_off, &raw_t)) {
			sm_cur_idx = -1;
			tune_unlock(flags);
			return 0;
		}
		shell_temp = (s32)raw_t;

		if (ref_t <= 0 || ref_t > 750)
			ref_t = btemp;
		/* 运行时交叉校验：防止编译器重排导致 last_temp_off 与 cur_lvl_off 互换 */
		if (ref_t >= 100 && abs(shell_temp - ref_t) > 150) {
			u32 raw_alt = 0;
			s32 alt_temp;

			if (rd_u32_checked(ctx->cgcl + (unsigned long)sd->cur_lvl_off, &raw_alt) &&
			    abs((alt_temp = (s32)raw_alt) - ref_t) <= 150) {
				int tmp_off = sd->last_temp_off;

				sd->last_temp_off = sd->cur_lvl_off;
				sd->cur_lvl_off = tmp_off;
				shell_temp = alt_temp;
				pr_info("svooc_tune: auto-swapped temp/lvl offsets (t=%#x lvl=%#x temp=%d ref=%d)\n",
					sd->last_temp_off, sd->cur_lvl_off, shell_temp, ref_t);
			} else {
				/* 两个偏移均读取失败或严重偏离真实参考温度，fail-safe 退回原厂 */
				sm_cur_idx = -1;
				tune_unlock(flags);
				return 0;
			}
		}
	}
	sm_last_temp = shell_temp;
	sm_last_temp_ts_ns = now_ns;

	if (shell_temp < -400 || shell_temp > 750 ||
	    temp_cooldown_active(shell_temp, btemp)) {
		sm_cur_idx = -1;
		tune_unlock(flags);
		return 0;
	}

	out_lvl = probe_eval_level_locked(now_ns, shell_temp);
	if (sd->bounds.max_level > 100)
		out_lvl = probe_map_range(out_lvl, sd->bounds.min_level, sd->bounds.max_level);
	out_lvl = clamp(out_lvl, sd->bounds.min_level, sd->bounds.max_level);
	sm_last_out = out_lvl;
	tune_unlock(flags);

	if (out_lvl > 0) {
		WRITE_ONCE(*(s32 *)ctx->out_ptr, out_lvl);
		atomic_inc(&stat_overrides);
	}
	return 0;
}

int cgcl_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct cgcl_ctx *ctx = (struct cgcl_ctx *)ri->data;

	if (voocphy_kp_ok) {
		int ret = (int)regs->regs[0];
		int soc, btemp, stemp, stop_s, want = 0;
		s32 cur;
		unsigned long flags;

		if (ret < 0 || !kaddr_valid(ctx->out_ptr) || (ctx->out_ptr & 3))
			return 0;
		if (!READ_ONCE(enable) || !atomic_read(&g_psy_valid) ||
		    !atomic_read(&g_cached_charging) || atomic_read(&g_safe_bypass))
			return 0;
		soc = atomic_read(&g_cached_soc);
		btemp = atomic_read(&g_cached_btemp);
		stemp = atomic_read(&g_cached_shell_temp);
		if (stemp <= 0 || stemp > 750)
			stemp = btemp;
		stop_s = READ_ONCE(g_active_cfg.stop_soc);
		if (stop_s < 100 && (soc >= stop_s || (READ_ONCE(sm_soc_latched) && soc > stop_s - 3)))
			return 0;
		if (temp_cooldown_active(stemp, btemp))
			return 0;

		cur = READ_ONCE(*(s32 *)ctx->out_ptr);
		if (cur <= 0)
			return 0;
		tune_lock(&flags);
		if (g_cgcl.bounds.ready) {
			if (g_cgcl.bounds.max_level <= 100)
				want = g_cgcl.bounds.max_level;
			else if (sm_last_out > 0)
				want = min(sm_last_out * 100, g_cgcl.bounds.max_level);
		}
		tune_unlock(flags);
		/* 协同放行：仅在原厂上游档位偏低时向上抬高，绝不反向压低 */
		if (want > cur) {
			WRITE_ONCE(*(s32 *)ctx->out_ptr, want);
			atomic_inc(&stat_overrides);
		}
		return 0;
	}
	return strategy_ret_common(ctx, regs, &g_cgcl, false);
}

int puc_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct cgcl_ctx *ctx = (struct cgcl_ctx *)ri->data;
	int ret = (int)regs->regs[0];
	unsigned long flags;
	s32 cur_ma = 0, target_ma = 0;
	int temp, soc, btemp, lvl, min_ma, max_ma, pproto;
	int *seen_max_p;
	const struct cgcl_bounds *pb;
	u64 now_ns;

	if (ret < 0 || !kaddr_valid(ctx->out_ptr) || (ctx->out_ptr & 3))
		return 0;

	cur_ma = READ_ONCE(*(s32 *)ctx->out_ptr);
	if (cur_ma <= 0)
		return 0;

	atomic_inc(&stat_calls);
	soc = atomic_read(&g_cached_soc);
	btemp = atomic_read(&g_cached_btemp);
	pproto = atomic_read(&g_puc_proto);
	now_ns = ktime_get_boottime_ns();

	tune_lock(&flags);
	if (!g_puc.bounds.ready && g_puc.rows_off >= 0)
		detect_bounds_locked(ctx->cgcl, &g_puc, 15000);

	if (pproto != PUC_PROTO_NONE && pproto != g_puc_last_proto) {
		puc_cur_idx = -1;
		g_puc_last_proto = pproto;
		if (g_puc.rows_off < 0) {
			g_puc.bounds.min_level = 0;
			g_puc.bounds.max_level = 0;
		}
	}
	seen_max_p = (pproto == PUC_PROTO_UFCS) ? &g_ufcs_seen_max_ma : &g_pps_seen_max_ma;
	if (cur_ma <= 12000) {
		if (cur_ma > *seen_max_p)
			*seen_max_p = cur_ma;
		if (g_puc.rows_off < 0) {
			g_puc.bounds.ready = true;
			if (g_puc.bounds.min_level == 0 || cur_ma < g_puc.bounds.min_level)
				g_puc.bounds.min_level = cur_ma;
			if (*seen_max_p > g_puc.bounds.max_level)
				g_puc.bounds.max_level = *seen_max_p;
			g_puc.bounds.safe_temp_max = g_active_cfg.max_safe_temp;
		}
	}

	if (!READ_ONCE(enable) || !atomic_read(&g_psy_valid) ||
	    !atomic_read(&g_cached_charging) || atomic_read(&g_safe_bypass)) {
		tune_unlock(flags);
		return 0;
	}

	if (g_active_cfg.stop_soc < 100) {
		if (soc >= g_active_cfg.stop_soc) {
			WRITE_ONCE(sm_soc_latched, true);
			tune_unlock(flags);
			return 0;
		}
		if (sm_soc_latched && soc > g_active_cfg.stop_soc - 3) {
			tune_unlock(flags);
			return 0;
		}
		WRITE_ONCE(sm_soc_latched, false);
	}

	if (sm_last_temp_ts_ns != 0 &&
	    now_ns >= sm_last_temp_ts_ns &&
	    (now_ns - sm_last_temp_ts_ns) < 15ULL * 1000000000ULL)
		temp = sm_last_temp;
	else
		temp = btemp;

	pb = g_puc.bounds.ready ? &g_puc.bounds : (g_cgcl.bounds.ready ? &g_cgcl.bounds : NULL);
	if (temp < -400 || temp > 750 ||
	    temp_cooldown_active(temp, btemp) ||
	    (pb && temp >= pb->safe_temp_max) ||
	    (g_cgcl.bounds.ready && temp >= g_cgcl.bounds.safe_temp_max)) {
		puc_cur_idx = -1;
		sm_cur_idx = -1;
		fas_reset_locked();
		tune_unlock(flags);
		return 0;
	}

	/* 以当前协议实测原厂峰值电流为上界（未观察到高电流前保守限制在 5000mA），避免硬编码 11A 越界 */
	max_ma = *seen_max_p > 3000 ? *seen_max_p : 5000;
	if (g_puc.bounds.ready && g_puc.rows_off >= 0 &&
	    g_puc.bounds.max_level > 100 && max_ma > g_puc.bounds.max_level)
		max_ma = g_puc.bounds.max_level;
	if (g_cgcl.bounds.ready && g_cgcl.bounds.max_level > 100 &&
	    max_ma > g_cgcl.bounds.max_level)
		max_ma = g_cgcl.bounds.max_level;

	if (g_active_cfg.ctrl_mode == 1) {
		int raw_st = get_fresh_shell_temp(now_ns);
		int hw_cap_100, t100, l_out, l_ieq, l_d, l_cap, l_sb, l_ss, l_sa, l_ext, l_lim;
		bool force_dbg;

		hw_cap_100 = clamp((max_ma + 50) / 100, 8, hw_cap_ceiling_100());
		t100 = fas_step_locked(now_ns, raw_st, btemp, (cur_ma + 50) / 100, hw_cap_100);
		target_ma = clamp(t100 * 100, 500, max_ma);
		sm_last_out = t100;
		l_out = fas_out_ma; l_ieq = fas_ieq_ma; l_d = fas_last_delta; l_cap = fas_last_hw_cap_ma;
		l_sb = ch_batt.slope_d10_per_min; l_ss = ch_shell.slope_d10_per_min; l_sa = ch_ap.slope_d10_per_min;
		l_ext = fas_ext_heat; l_lim = fas_limit_reason;
		force_dbg = (fas_last_dbg_ns == 0 && l_ext != EXT_HEAT_NONE);
		if (force_dbg)
			fas_last_dbg_ns = now_ns;
		tune_unlock(flags);
		fas_maybe_log_unlocked("puc", now_ns, raw_st, btemp, l_out, l_ieq, l_d, l_cap,
				       l_sb, l_ss, l_sa, l_ext, l_lim, force_dbg);
		if (target_ma > 0 && target_ma != cur_ma) {
			WRITE_ONCE(*(s32 *)ctx->out_ptr, target_ma);
			atomic_inc(&stat_overrides);
		}
		return 0;
	}

	/* ctrl_mode == 0: 探进模式（功率优先），低温段满跑当前协议峰值上限，高温按阶梯回落并斜率探进回升 */
	lvl = probe_eval_level_locked(now_ns, temp);
	min_ma = min(cur_ma, max_ma);
	if (min_ma > 3000)
		min_ma = 3000;
	if (min_ma < 1500 && max_ma >= 1500)
		min_ma = 1500;
	target_ma = probe_map_range(lvl, min_ma, max_ma);
	puc_cur_idx = sm_cur_idx;
	sm_last_out = (target_ma + 50) / 100;
	tune_unlock(flags);

	if (target_ma > 0 && target_ma != cur_ma) {
		WRITE_ONCE(*(s32 *)ctx->out_ptr, target_ma);
		atomic_inc(&stat_overrides);
	}
	return 0;
}

int voocphy_pre(struct kprobe *p, struct pt_regs *regs)
{
	unsigned long chip = (unsigned long)regs->regs[0];
	unsigned long flags;
	u64 now_ns;
	int soc, btemp, vbat, raw_stemp, stemp, target_100, hw_cap_100;
	u32 temp_curr = 0, spec_curr = 0, cur_max = 0, full_lim = 0;

	if (!READ_ONCE(enable) || !atomic_read(&g_psy_valid) ||
	    !atomic_read(&g_cached_charging) || atomic_read(&g_safe_bypass))
		return 0;
	if (atomic_read(&g_vp_canary) < 0)
		return 0;
	if (!kaddr_valid(chip) || (chip & 7))
		return 0;

	soc = atomic_read(&g_cached_soc);
	btemp = atomic_read(&g_cached_btemp);
	vbat = atomic_read(&g_cached_vbat);
	now_ns = ktime_get_boottime_ns();
	/* 保留 15s 内新鲜拟合壳温用于闭环判断；超时或无壳温时自动回退电芯单回路 */
	raw_stemp = get_fresh_shell_temp(now_ns);
	stemp = (raw_stemp > 0 && raw_stemp <= 750) ? raw_stemp : btemp;

	/* 严守原厂硬件规格上限（fail-closed）：必须成功读取且校验通过才允许接管 */
	if (g_voocphy.off_temp < 0 || g_voocphy.off_spec < 0)
		return 0;
	if (!rd_u32_checked(chip + (unsigned long)g_voocphy.off_temp, &temp_curr) ||
	    temp_curr == 0 || temp_curr > 150) {
		if (atomic_xchg(&g_vp_canary, -1) != -1) {
			WRITE_ONCE(voocphy_kp_ok, false);
			pr_err("svooc_tune: voocphy canary tripped on temp_curr=%u, disabled!\n", temp_curr);
		}
		return 0;
	}
	if (!rd_u32_checked(chip + (unsigned long)g_voocphy.off_spec, &spec_curr) ||
	    spec_curr > 150) {
		if (atomic_xchg(&g_vp_canary, -1) != -1) {
			WRITE_ONCE(voocphy_kp_ok, false);
			pr_err("svooc_tune: voocphy canary tripped on spec_curr=%u, disabled!\n", spec_curr);
		}
		return 0;
	}
	/* 首次运行态全字段只读体检（Canary）：任一字段值异常则永久熔断 voocphy 接管 */
	if (atomic_read(&g_vp_canary) == 0) {
		u32 c_max = 0, c_ap = 0, c_full = 0;
		bool c_ok = rd_u32_checked(chip + (unsigned long)g_voocphy.off_max, &c_max) &&
			    c_max > 0 && c_max <= hw_cap_ceiling_100() &&
			    rd_u32_checked(chip + (unsigned long)g_voocphy.off_ap, &c_ap) &&
			    c_ap <= hw_cap_ceiling_100();

		if (c_ok && g_voocphy.off_full >= 0)
			c_ok = rd_u32_checked(chip + (unsigned long)g_voocphy.off_full, &c_full) &&
			       c_full <= hw_cap_ceiling_100();
		if (!c_ok) {
			if (atomic_xchg(&g_vp_canary, -1) != -1) {
				WRITE_ONCE(voocphy_kp_ok, false);
				pr_err("svooc_tune: voocphy canary tripped (max=%u ap=%u full=%u), disabled!\n",
				       c_max, c_ap, c_full);
			}
			return 0;
		}
		if (atomic_cmpxchg(&g_vp_canary, 0, 1) < 0)
			return 0;
	}
	if (!rd_u32_checked(chip + (unsigned long)g_voocphy.off_max, &cur_max) ||
	    cur_max > 150)
		return 0;

	/*
	 * 阶梯所有权跟踪：区分"原厂自己改了档"与"我们写入的值"。
	 * 原厂若覆盖了我们的写入，立即放弃接管并同步基准，避免与其反复拉锯。
	 */
	{
		int ours = atomic_read(&g_ladder_ours);

		atomic_set(&g_ladder_cur_max, (int)cur_max);
		atomic_set(&g_ladder_tempc, (int)temp_curr);
		atomic_set(&g_ladder_specc, (int)spec_curr);
		if (ours != 0 && (int)cur_max != ours) {
			atomic_set(&g_ladder_ours, 0);
			atomic_set(&g_ladder_stock, (int)cur_max);
		} else if (ours == 0) {
			atomic_set(&g_ladder_stock, (int)cur_max);
		}
	}

	/*
	 * 严守原厂电压阶梯 cur_max (chip->off_max / fastchg_curv2)，默认绝不覆写 off_max：
	 * - 向下覆写 off_max 会形成自锁棘轮（降温后永不恢复）；
	 * - 向上抬高 off_max 会绕过原厂电压/内阻阶梯，实测在 68% 电量高内阻电芯上会瞬间把 gauge_vbatt 顶到 4528mV 触发硬件断充归 0W！
	 * 控流目标统一写入 chip->off_ap，由原厂 min(off_max, off_ap, temp_curr, spec_curr, full_limit) 仲裁。
	 * 例外：relax_cur_max=1 时，仅在低 SOC 恒流段按 relax_step 限速向上放行，
	 * 并在离开安全区后立即写回原厂基准值（见 off_ap 写入后的对称回落逻辑）。
	 */
	{
		bool cc_safe = false;

		if (atomic_read(&g_vbat_valid)) {
			u64 vbat_ts = (u64)atomic64_read(&g_vbat_ts_ns);

			if (now_ns >= vbat_ts && (now_ns - vbat_ts) < 10ULL * 1000000000ULL &&
			    vbat > 2500 && cur_max > 15 && soc < 60)
				cc_safe = true;
		}
		hw_cap_100 = (int)temp_curr;
		if (spec_curr > 0 && (int)spec_curr < hw_cap_100)
			hw_cap_100 = (int)spec_curr;
		if (cur_max > 0 && cur_max <= hw_cap_ceiling_100() && (int)cur_max < hw_cap_100) {
			/*
			 * 默认严格采纳原厂阶梯（9a18ac0 行为）。
			 * 仅在 relax_cur_max=1 且同时满足低 SOC / 电压余量时，才让 cur_max
			 * 退出硬上限，交由下方按 relax_step 限速放行逻辑接管；
			 * 否则 target_100 会被 hw_cap 夹住，放行分支永不触发。
			 */
			bool allow_raise = READ_ONCE(relax_cur_max) && cc_safe &&
					   soc < clamp(READ_ONCE(relax_soc_max), 0, 90) &&
					   atomic_read(&g_vbat_valid) &&
					   vbat < get_vfull_mv() -
						  clamp(READ_ONCE(relax_vmargin_mv), 30, 300);

			if (!allow_raise)
				hw_cap_100 = (int)cur_max;
		}
		/* 联动原厂 FCL 实时过压限流 (full_lim > 15)：直接纳入上限，零硬编码适配各机型电荷泵压降 */
		if (g_voocphy.off_full >= 0 &&
		    rd_u32_checked(chip + (unsigned long)g_voocphy.off_full, &full_lim) &&
		    full_lim > 15 && full_lim <= hw_cap_ceiling_100() && (int)full_lim < hw_cap_100)
			hw_cap_100 = (int)full_lim;
		atomic_set(&g_ladder_full, (int)full_lim);
		if (hw_cap_100 < 5)
			return 0;
		if (hw_cap_100 > hw_cap_ceiling_100())
			hw_cap_100 = hw_cap_ceiling_100();
		atomic_set(&g_ladder_cap, hw_cap_100);
		if (hw_cap_100 > atomic_read(&g_cap_peak_100))
			atomic_set(&g_cap_peak_100, hw_cap_100);

		tune_lock(&flags);
		if (g_active_cfg.stop_soc < 100) {
			if (soc >= g_active_cfg.stop_soc) {
				WRITE_ONCE(sm_soc_latched, true);
				vp_cur_idx = -1;
				sm_cur_idx = -1;
				fas_reset_locked();
				tune_unlock(flags);
				return 0;
			}
			if (sm_soc_latched && soc > g_active_cfg.stop_soc - 3) {
				vp_cur_idx = -1;
				sm_cur_idx = -1;
				fas_reset_locked();
				tune_unlock(flags);
				return 0;
			}
			WRITE_ONCE(sm_soc_latched, false);
		}

		sm_last_temp = stemp;
		sm_last_temp_ts_ns = now_ns;

		if (stemp < -400 || stemp > 750 ||
		    temp_cooldown_active(stemp, btemp)) {
			vp_cur_idx = -1;
			sm_cur_idx = -1;
			fas_reset_locked();
			tune_unlock(flags);
			return 0;
		}

		{
			int l_out = 0, l_ieq = 0, l_d = 0, l_cap = 0;
			int l_sb = 0, l_ss = 0, l_sa = 0, l_ext = 0, l_lim = 0;
			bool is_fas = (g_active_cfg.ctrl_mode == 1), force_dbg = false;

			if (is_fas) {
				target_100 = fas_step_locked(now_ns, raw_stemp, btemp, (int)cur_max, hw_cap_100);
				vp_cur_idx = fas_ext_heat ? -2 : 0;
				l_out = fas_out_ma; l_ieq = fas_ieq_ma; l_d = fas_last_delta; l_cap = fas_last_hw_cap_ma;
				l_sb = ch_batt.slope_d10_per_min; l_ss = ch_shell.slope_d10_per_min; l_sa = ch_ap.slope_d10_per_min;
				l_ext = fas_ext_heat; l_lim = fas_limit_reason;
				force_dbg = (fas_last_dbg_ns == 0 && l_ext != EXT_HEAT_NONE);
				if (force_dbg)
					fas_last_dbg_ns = now_ns;
			} else {
				/* ctrl_mode == 0: 探进模式（功率优先），低温首档直接跑满硬件/电压上限，升温逐档回落并斜率探进 */
				int lvl = probe_eval_level_locked(now_ns, stemp);
				int min_100 = min(hw_cap_100, clamp(hw_cap_100 / 3, 15, 25));

				target_100 = probe_map_range(lvl, min_100, hw_cap_100);
				vp_cur_idx = sm_cur_idx;
			}
			sm_last_out = target_100;
			tune_unlock(flags);
			if (is_fas)
				fas_maybe_log_unlocked("voocphy", now_ns, raw_stemp, btemp, l_out, l_ieq, l_d, l_cap,
						       l_sb, l_ss, l_sa, l_ext, l_lim, force_dbg);
		}

		atomic_inc(&stat_calls);

		WRITE_ONCE(*(u32 *)(chip + (unsigned long)g_voocphy.off_ap), (u32)target_100);
		atomic_set(&g_ladder_target, target_100);

		/*
		 * 原厂电压阶梯向上放行 + 对称回落（默认关闭）。
		 * 四重门限共同防止 9a18ac0 描述的 OVP 归零：
		 *   1. 仅在低 SOC 恒流段（soc < relax_soc_max）
		 *   2. 每拍抬升不超过 relax_step，避免端电压阶跃冲顶
		 *   3. 端电压逼近 vfull - relax_vmargin_mv 即停止抬升
		 *   4. 一旦离开安全区，立即写回原厂基准值，杜绝高位残留
		 */
		{
			int ours = atomic_read(&g_ladder_ours);
			int stock = atomic_read(&g_ladder_stock);
			int step = clamp(READ_ONCE(relax_step), 0, 50);
			int soc_max = clamp(READ_ONCE(relax_soc_max), 0, 90);
			int vmargin = clamp(READ_ONCE(relax_vmargin_mv), 30, 300);
			bool safe = cc_safe && soc < soc_max && stock > 0 && step > 0 &&
				    atomic_read(&g_vbat_valid) &&
				    vbat < get_vfull_mv() - vmargin;

			if (READ_ONCE(relax_cur_max) && safe &&
			    (int)cur_max < (int)target_100) {
				int base = ours ? ours : (int)cur_max;
				int next = min_t(int, (int)target_100, base + step);

				if (next > (int)cur_max) {
					WRITE_ONCE(*(u32 *)(chip + (unsigned long)g_voocphy.off_max),
						   (u32)next);
					atomic_set(&g_ladder_ours, next);
					atomic_inc(&stat_ladder_raise);
				}
			} else if (ours != 0) {
				WRITE_ONCE(*(u32 *)(chip + (unsigned long)g_voocphy.off_max),
					   (u32)stock);
				atomic_set(&g_ladder_ours, 0);
				atomic_inc(&stat_ladder_restore);
			}
		}

		/* 仅解除原厂异常 6W 锁流 (full_lim <= 15，且原厂电压阶梯 cur_max > 15 处于低电量区)；绝不覆写正常 FCL 过压限流 */
		if (cc_safe && g_voocphy.off_full >= 0 && READ_ONCE(bypass_full_limit) &&
		    rd_u32_checked(chip + (unsigned long)g_voocphy.off_full, &full_lim) &&
		    full_lim > 0 && full_lim <= 15 && full_lim < (u32)target_100) {
			WRITE_ONCE(*(u32 *)(chip + (unsigned long)g_voocphy.off_full), (u32)target_100);
		}
	}

	atomic_inc(&stat_overrides);
	return 0;
}

int tz_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct tz_ctx *ctx = (struct tz_ctx *)ri->data;

	ctx->tz = (struct thermal_zone_device *)regs->regs[0];
	ctx->temp = (int *)regs->regs[1];
	return 0;
}

/*
 * 读取温区名（thermal_zone type），不引用任何 thermal 辅助符号。
 *
 * 为什么不用 thermal_zone_device_type()：
 *   6.10 起 struct thermal_zone_device 从 include/linux/thermal.h 移入
 *   drivers/thermal/thermal_core.h，模块侧看不到字段，只能改调该 helper。
 *   但它是 6.10 才新增的导出符号，不在 kmi/<ver>/Module.symvers 快照里；
 *   6.12 四档（尤其 kmi1 / kmi3）没有对应的真机 ko 可反推 CRC，写推测值
 *   会让真机 insmod 报 "disagrees about version of symbol"（AGENTS.md 0.3）。
 *
 * 结构体前缀在 5.15 / 6.1 / 6.6 / 6.12 完全一致（GKI 冻结字段）：
 *   int id; char type[THERMAL_NAME_LENGTH];  → type 偏移 4，长 20 字节
 * 读出后逐字节校验可打印 ASCII，不合法直接放弃（fail-closed），
 * 该温区不参与任何伪造/采样。
 */
#define TZ_ABI_TYPE_OFF	4
#define TZ_ABI_TYPE_LEN	20

static bool tz_type_name(const struct thermal_zone_device *tz, char *out)
{
	int i;

	if (!kaddr_valid((unsigned long)tz))
		return false;
	if (copy_from_kernel_nofault(out, (const char *)tz + TZ_ABI_TYPE_OFF,
				     TZ_ABI_TYPE_LEN) != 0)
		return false;
	out[TZ_ABI_TYPE_LEN - 1] = '\0';
	for (i = 0; i < TZ_ABI_TYPE_LEN - 1 && out[i]; i++) {
		if (out[i] < 0x20 || out[i] > 0x7e)
			return false;
	}
	return i > 0;
}

int tz_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	struct tz_ctx *ctx = (struct tz_ctx *)ri->data;
	int ceil, t, soc, btemp, stop_s, batt_max;

	if (regs_return_value(regs) != 0)
		return 0;
	if (!ctx->tz || !ctx->temp || !kaddr_valid((unsigned long)ctx->temp))
		return 0;
	{
		char tz_name[TZ_ABI_TYPE_LEN];
		const char *tz_type = tz_name;
		int prio = 0, cur_prio;
		bool allow_spoof = false;

		if (!tz_type_name(ctx->tz, tz_name))
			return 0;
		/* 温区白名单来自加载时配置 cfg_tz_map（名:优先级:是否允许封顶伪造）。
		 * 规则表在 init 阶段解析一次，此后只读；未命中的温区一律忽略。
		 * 默认表与内置原值一致：板温/PMIC 允许伪造，CPU/SoC 结温只读采样。 */
		{
			int tr, tr_cnt = READ_ONCE(g_tz_rule_count);

			for (tr = 0; tr < tr_cnt && tr < MAX_TZ_RULES; tr++) {
				if (strcmp(tz_type, g_tz_rules[tr].name) == 0) {
					prio = g_tz_rules[tr].prio;
					allow_spoof = g_tz_rules[tr].spoof;
					break;
				}
			}
			if (tr >= tr_cnt)
				return 0;
		}

		/* 始终先记录未篡改的真实 AP 温度；按优先级锁定单一温区防止多传感器并存时乒乓串扰 */
		t = READ_ONCE(*ctx->temp);
		cur_prio = atomic_read(&g_ap_tz_prio);
		if (t > 10000 && t <= 105000 && prio >= cur_prio) {
			if (prio > cur_prio && atomic_cmpxchg(&g_ap_tz_prio, cur_prio, prio) == cur_prio)
				pr_info("svooc_tune: locked AP thermal zone '%s' (prio=%d, spoof=%d, t=%d)\n",
					tz_type, prio, allow_spoof ? 1 : 0, t / 100);
			atomic_set(&g_cached_ap_temp, t / 100);
			atomic64_set(&g_ap_ts_ns, (s64)ktime_get_boottime_ns());
		}
		if (!allow_spoof)
			return 0;
	}

	if (!READ_ONCE(enable) || !atomic_read(&g_psy_valid) ||
	    !atomic_read(&g_cached_charging) || atomic_read(&g_safe_bypass))
		return 0;

	soc = atomic_read(&g_cached_soc);
	btemp = atomic_read(&g_cached_btemp);
	stop_s = READ_ONCE(g_active_cfg.stop_soc);
	batt_max = READ_ONCE(g_active_cfg.batt_max_temp);
	if (stop_s < 100 && (soc >= stop_s || (READ_ONCE(sm_soc_latched) && soc > stop_s - 3)))
		return 0;
	if (btemp >= batt_max || atomic_read(&sm_stemp_latched) || atomic_read(&sm_btemp_latched))
		return 0;

	ceil = READ_ONCE(ap_max_temp);
	if (ceil <= 0)
		return 0;
	if (ceil < 450)
		ceil = 450;
	if (ceil > 750)
		ceil = 750;
	if (t < ceil * 100) {
		int spoof_mc = READ_ONCE(fas_spoof_target_d10) * 100;

		if (spoof_mc < 20000)
			spoof_mc = 20000;
		if (spoof_mc > 60000)
			spoof_mc = 60000;
		WRITE_ONCE(*ctx->temp, spoof_mc);
	}
	return 0;
}

bool proto_is_blocked(int mode, int ptype)
{
	switch (mode) {
	case 1: /* 禁用 UFCS */
		return ptype == CPA_PROTO_UFCS;
	case 2: /* 仅允许 SVOOC/VOOC (屏蔽 UFCS / PPS) */
		return ptype == CPA_PROTO_UFCS || ptype == CPA_PROTO_PPS;
	case 3: /* 仅允许 PPS/PD (屏蔽 VOOC / UFCS) */
		return ptype == CPA_PROTO_VOOC || ptype == CPA_PROTO_UFCS;
	case 4: /* 仅允许 UFCS (屏蔽 VOOC / PPS) */
		return ptype == CPA_PROTO_VOOC || ptype == CPA_PROTO_PPS;
	default:
		return false;
	}
}

bool is_known_votable_name(const char *s)
{
	static const char *const known[] = {
		"VOOC_CURR", "PPS_CURR", "UFCS_CURR", "WIRED_FCC", "WIRED_ICL",
		"VOOC_NOT_ALLOW", "VOOC_DISABLE", "UFCS_NOT_ALLOW", "UFCS_DISABLE",
		"PPS_NOT_ALLOW", "PPS_DISABLE", "COOL_DOWN", "CHG_DISABLE",
		"WIRED_CHARGING_DISABLE", "WIRED_CHARGE_SUSPEND", "CHG_SUSPEND",
		"FV_MAX", "FV_MIN",
	};
	int i;

	for (i = 0; i < ARRAY_SIZE(known); i++) {
		if (strcmp(s, known[i]) == 0)
			return true;
	}
	return false;
}

bool get_votable_name(unsigned long votable_ptr, char *out, size_t out_sz)
{
	int off = atomic_read(&g_votable_name_off);
	unsigned long ptr = 0;

	if (!kaddr_valid(votable_ptr) || (votable_ptr & 7))
		return false;

	if (off >= 0) {
		if (rd_mem(&ptr, (const void *)(votable_ptr + (unsigned long)off), sizeof(ptr)) != 0 ||
		    !kaddr_valid(ptr))
			return false;
		if (rd_str(out, (const void *)ptr, out_sz) != 0)
			return false;
		return out[0] != '\0';
	}

	for (off = 0; off < 128; off += sizeof(unsigned long)) {
		if (rd_mem(&ptr, (const void *)(votable_ptr + (unsigned long)off), sizeof(ptr)) != 0 ||
		    !kaddr_valid(ptr))
			continue;
		if (rd_str(out, (const void *)ptr, out_sz) != 0)
			continue;
		if (is_known_votable_name(out)) {
			atomic_cmpxchg(&g_votable_name_off, -1, off);
			return true;
		}
	}
	return false;
}

bool is_curr_votable(const char *vname)
{
	return strcmp(vname, "VOOC_CURR") == 0 ||
	       strcmp(vname, "PPS_CURR") == 0 ||
	       strcmp(vname, "UFCS_CURR") == 0 ||
	       strcmp(vname, "WIRED_FCC") == 0 ||
	       strcmp(vname, "WIRED_ICL") == 0;
}

int vote_pre(struct kprobe *p, struct pt_regs *regs)
{
	unsigned long votable_ptr = (unsigned long)regs->regs[0];
	unsigned long client_ptr = (unsigned long)regs->regs[1];
	bool led_on = READ_ONCE(bypass_led_on);
	bool smart_chg = READ_ONCE(bypass_smart_chg);
	char vname[28];
	char cname[28];
	int soc, btemp, stemp, stop_s, batt_max, safe_max, pmode;
	bool is_vooc_allow, is_vooc_disable, is_cool_down, have_vname = false;

	if (!READ_ONCE(enable) || !kaddr_valid(client_ptr))
		return 0;

	pmode = clamp(READ_ONCE(proto_mode), 0, 4);

	/*
	 * 协议控制独立于 g_cached_charging / g_safe_bypass：
	 * 刚插电进入 switch_check_work 时即截断被屏蔽协议的 *_DISABLE / *_NOT_ALLOW，
	 * 让驱动立即调用 oplus_cpa_switch_end() 切换到目标协议。
	 */
	if (pmode != 0) {
		if (!get_votable_name(votable_ptr, vname, sizeof(vname)))
			return 0;
		have_vname = true;
		if (proto_is_blocked(pmode, CPA_PROTO_UFCS) &&
		    (strcmp(vname, "UFCS_DISABLE") == 0 ||
		     strcmp(vname, "UFCS_NOT_ALLOW") == 0)) {
			regs->regs[2] = 1;
			regs->regs[3] = 1;
			return 0;
		}
		if (proto_is_blocked(pmode, CPA_PROTO_PPS) &&
		    (strcmp(vname, "PPS_DISABLE") == 0 ||
		     strcmp(vname, "PPS_NOT_ALLOW") == 0)) {
			regs->regs[2] = 1;
			regs->regs[3] = 1;
			return 0;
		}
		if (proto_is_blocked(pmode, CPA_PROTO_VOOC) &&
		    (strcmp(vname, "VOOC_DISABLE") == 0 ||
		     strcmp(vname, "VOOC_NOT_ALLOW") == 0)) {
			regs->regs[2] = 1;
			regs->regs[3] = 1;
			return 0;
		}
	}

	if (!atomic_read(&g_psy_valid) || !atomic_read(&g_cached_charging) ||
	    atomic_read(&g_safe_bypass))
		return 0;

	soc = atomic_read(&g_cached_soc);
	btemp = atomic_read(&g_cached_btemp);
	stop_s = READ_ONCE(g_active_cfg.stop_soc);
	batt_max = READ_ONCE(g_active_cfg.batt_max_temp);
	if (stop_s < 100 && (soc >= stop_s || (READ_ONCE(sm_soc_latched) && soc > stop_s - 3)))
		return 0;
	if (btemp >= batt_max || atomic_read(&sm_stemp_latched) || atomic_read(&sm_btemp_latched))
		return 0;

	if (!have_vname && !get_votable_name(votable_ptr, vname, sizeof(vname)))
		return 0;

	/* 只读监听 FV_MAX 投票以动态获取本机实时满电截止电压（绝不修改 FV_MAX） */
	if (strcmp(vname, "FV_MAX") == 0) {
		if (regs->regs[2]) {
			int fv = (int)regs->regs[3];

			if (fv > 100000)
				fv /= 1000;
			if (fv > 5500)
				fv /= 2;
			if (fv >= FV_SANE_MIN_MV && fv <= FV_SANE_MAX_MV) {
				/* 单调取大：临时降 CV 的投票不得覆盖已学到的真实 FV */
				if (fv > atomic_read(&g_cached_fv_max_mv))
					atomic_set(&g_cached_fv_max_mv, fv);
				atomic64_set(&g_fv_max_ts_ns,
					     (s64)ktime_get_boottime_ns());
			}
		}
		return 0;
	}

	is_vooc_allow = (strcmp(vname, "VOOC_NOT_ALLOW") == 0);
	is_vooc_disable = (strcmp(vname, "VOOC_DISABLE") == 0);
	is_cool_down = (strcmp(vname, "COOL_DOWN") == 0);
	if (!is_vooc_allow && !is_vooc_disable && !is_cool_down && !is_curr_votable(vname))
		return 0;

	if (regs->regs[2]) {
		if (strcmp(vname, "UFCS_CURR") == 0)
			atomic_set(&g_puc_proto, PUC_PROTO_UFCS);
		else if (strcmp(vname, "PPS_CURR") == 0)
			atomic_set(&g_puc_proto, PUC_PROTO_PPS);
	}

	if (rd_str(cname, (const void *)client_ptr, sizeof(cname)) != 0)
		return 0;

	if (is_vooc_allow) {
		if (strcmp(cname, "WARM_SOC_VOTER") == 0 ||
		    strcmp(cname, "WARM_VOL_VOTER") == 0 ||
		    strcmp(cname, "WARM_FULL_VOTER") == 0) {
			stemp = atomic_read(&g_cached_shell_temp);
			safe_max = READ_ONCE(g_active_cfg.max_safe_temp);
			if (stemp < safe_max)
				regs->regs[2] = 0;
		}
		return 0;
	}

	if (is_vooc_disable) {
		if (strcmp(cname, "WARM_FULL_VOTER") == 0 ||
		    strcmp(cname, "SHELL_TEMP_VOTER") == 0) {
			stemp = atomic_read(&g_cached_shell_temp);
			safe_max = READ_ONCE(g_active_cfg.max_safe_temp);
			if (stemp < safe_max)
				regs->regs[2] = 0;
		}
		return 0;
	}

	if (is_cool_down) {
		if (led_on && strcmp(cname, "USER_VOTER") == 0) {
			stemp = atomic_read(&g_cached_shell_temp);
			safe_max = READ_ONCE(g_active_cfg.max_safe_temp);
			if (stemp < safe_max)
				regs->regs[2] = 0;
		}
		return 0;
	}

	if (led_on && strcmp(cname, "LED_ON_VOTER") == 0) {
		regs->regs[2] = 0;
	} else if (smart_chg &&
		   (strcmp(cname, "BCC_VOTER") == 0 ||
		    strcmp(cname, "SLOW_CHG_VOTER") == 0)) {
		regs->regs[2] = 0;
	}
	return 0;
}

int shell_temp_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
	int t, soc, btemp, stop_s;

	t = (int)regs_return_value(regs);
	if (t > 0 && t <= 800) {
		atomic_set(&g_cached_shell_temp, t);
		atomic64_set(&g_shell_ts_ns, (s64)ktime_get_boottime_ns());
	}

	if (!READ_ONCE(enable) || !atomic_read(&g_psy_valid) ||
	    !atomic_read(&g_cached_charging) || atomic_read(&g_safe_bypass))
		return 0;
	/* 仅当至少存在一条健康控流通路时才伪造壳温，防止 voocphy 熔断后原厂温控失明 */
	if (!((READ_ONCE(voocphy_kp_ok) && atomic_read(&g_vp_canary) >= 0) ||
	      puc_kp_ok || kp_ok))
		return 0;

	btemp = atomic_read(&g_cached_btemp);
	/* 无论当前壳温是否低于 38°C，均先更新过温冷却回差锁存状态 */
	if (t > 0 && t <= 750 && temp_cooldown_active(t, btemp))
		return 0;

	/* 动态假壳温锚点：不超过 38.0°C 且低于用户 target_temp 2.0°C（下限 33.0°C），适配低温目标与保守原厂温控 */
	{
		int spoof_t = min_t(int, 380, READ_ONCE(g_active_cfg.target_temp) - 20);

		if (spoof_t < 330)
			spoof_t = 330;
		if (t <= spoof_t || t > 800)
			return 0;

		atomic_inc(&stat_calls);

		soc = atomic_read(&g_cached_soc);
		stop_s = READ_ONCE(g_active_cfg.stop_soc);

		if (stop_s < 100 && (soc >= stop_s || (READ_ONCE(sm_soc_latched) && soc > stop_s - 3)))
			return 0;

		regs->regs[0] = (unsigned long)spoof_t;
	}
	atomic_inc(&stat_overrides);
	return 0;
}

int cpa_power_pre(struct kprobe *p, struct pt_regs *regs)
{
	int pmode;
	int ptype;

	if (!READ_ONCE(enable))
		return 0;
	pmode = clamp(READ_ONCE(proto_mode), 0, 4);
	if (pmode == 0)
		return 0;
	ptype = (int)regs->regs[1];
	if (proto_is_blocked(pmode, ptype))
		regs->regs[2] = 0;
	return 0;
}

int cpa_req_pre(struct kprobe *p, struct pt_regs *regs)
{
	int pmode;
	int ptype;

	if (!READ_ONCE(enable))
		return 0;
	pmode = clamp(READ_ONCE(proto_mode), 0, 4);
	ptype = (int)regs->regs[1];
	if (pmode != 0 && proto_is_blocked(pmode, ptype)) {
		regs->regs[1] = 0;
		return 0;
	}
	if (ptype == CPA_PROTO_UFCS)
		atomic_set(&g_puc_proto, PUC_PROTO_UFCS);
	else if (ptype == CPA_PROTO_PPS)
		atomic_set(&g_puc_proto, PUC_PROTO_PPS);
	return 0;
}

