#include "svooc_tune.h"
#include <linux/fs.h>

/* kernel_write is namespace-exported with two different names depending on
 * which symbol table is consulted:
 *   - build time (GKI vmlinux.symvers, android15-6.6):
 *       VFS_internal_I_am_really_a_filesystem_and_am_NOT_a_driver
 *   - runtime (OnePlusOSS official kernel, sm8550-5.15 / mt6991-6.6):
 *       ANDROID_GKI_VFS_EXPORT_ONLY
 * 6.1 / 6.12 OnePlus kernels export kernel_write globally (no namespace).
 * modpost only requires that a used symbol's namespace appears in the
 * module's import list; extra imports and the empty namespace are ignored.
 * Importing both keeps every matrix target buildable and loadable.
 */
MODULE_IMPORT_NS(VFS_internal_I_am_really_a_filesystem_and_am_NOT_a_driver);
MODULE_IMPORT_NS(ANDROID_GKI_VFS_EXPORT_ONLY);

/* ---- FAS in-memory ring log ----
 * Written in atomic context (kprobe handler) via spinlock; dumped to a plain
 * file on reload=2 from process context. No sysfs/proc node, no daemon, no polling.
 * fas_log_en=0 (default): completely silent, zero overhead.
 */
void fas_log_write(const char *fmt, ...)
{
	va_list args;
	char line[FAS_LOG_LINE];
	int n, payload;
	unsigned long flags;
	size_t pos;
	u64 now_ns;

	if (!READ_ONCE(fas_log_en))
		return;
	now_ns = ktime_get_boottime_ns();
	n = scnprintf(line, sizeof(line), "[%llums] ",
		      (unsigned long long)(now_ns / 1000000ULL));
	va_start(args, fmt);
	payload = vscnprintf(line + n, sizeof(line) - n, fmt, args);
	va_end(args);
	if (payload <= 0)
		return;
	n += payload;

	spin_lock_irqsave(&fas_log_lock, flags);
	pos = fas_log_len % FAS_LOG_CAP;
	{
		int i;
		for (i = 0; i < n; i++) {
			fas_log_buf[pos] = line[i];
			pos = (pos + 1) % FAS_LOG_CAP;
		}
	}
	fas_log_len += n;
	spin_unlock_irqrestore(&fas_log_lock, flags);
}

int fas_log_dump_to_file(void)
{
	static const char path[] = "/data/adb/horae_policy/fas_capture.log";
	struct file *filp;
	loff_t pos = 0;
	size_t total, start, n1, n2;
	unsigned long flags;
	int ret;

	if (!READ_ONCE(fas_log_en))
		return -EINVAL;

	spin_lock_irqsave(&fas_log_lock, flags);
	if (fas_log_len > FAS_LOG_CAP) {
		start = fas_log_len % FAS_LOG_CAP;
		total = FAS_LOG_CAP;
	} else {
		start = 0;
		total = fas_log_len;
	}
	n1 = min(total, (size_t)(FAS_LOG_CAP - start));
	n2 = total - n1;
	spin_unlock_irqrestore(&fas_log_lock, flags);

	if (total == 0)
		return -ENODATA;

	filp = filp_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (IS_ERR(filp))
		return PTR_ERR(filp);
	ret = (int)kernel_write(filp, fas_log_buf + start, n1, &pos);
	if (ret >= 0 && n2 > 0)
		ret = (int)kernel_write(filp, fas_log_buf, n2, &pos);
	filp_close(filp, NULL);
	return ret < 0 ? ret : 0;
}

int vcmp_cell_mv(int vbat_mv)
{
	int ib;

	if (!READ_ONCE(ir_comp))
		return vbat_mv;
	ib = atomic_read(&g_cached_ibat_ma);
	if (ib <= 0)
		return vbat_mv;
	return vbat_mv - (ib * clamp(READ_ONCE(ir_mohm), 1, 80)) / 1000;
}

int get_vfull_mv(void)
{
	int fv = atomic_read(&g_cached_fv_max_mv);
	int dv = atomic_read(&g_design_vfull_mv);
	u64 now = ktime_get_boottime_ns();
	u64 dts = (u64)atomic64_read(&g_design_ts_ns);
	/*
	 * fv 不做时间过期：FV_MAX 是设备的静态属性，而投票只在数值变化时才写入，
	 * 数值一旦稳定就再也不刷新时间戳。实测 4435 稳定后 120s 即被判过期，
	 * vfull 归 0 导致刹车整块 fail-open（参数开着、参考值也对，却完全不动作）。
	 * 脏值防护由两侧共同承担：
	 *   向下污染（临时降 CV，实测把 4460 写成 4141）→ 写入侧单调取大挡住；
	 *   向上污染（上层补偿目标，实测投出 4630）→ FV_SANE_MAX_MV 区间挡住。
	 */
	bool fv_ok = (fv >= FV_SANE_MIN_MV && fv <= FV_SANE_MAX_MV);
	/* design 同样要求新鲜：被拒的脏样本不会刷新时间戳，最多存活 120s 自动过期 */
	bool dv_ok = (dv >= FV_SANE_MIN_MV && dv <= FV_SANE_MAX_MV && dts != 0 && now >= dts &&
		      (now - dts) < 120000000000ULL);

	if (fv_ok && dv_ok)
		return max(fv, dv);
	if (fv_ok)
		return fv;
	if (dv_ok)
		return dv;
	/*
	 * 三源全部不可信：默认返回 0 = fail-open，由调用方跳过电压刹车。
	 * 绝不在此猜一个常数（旧版硬编码 4480mV）——跨机型猜错的后果不是少一层
	 * 保护，而是参考值污染：四级门槛整体平移，端电压一动就判越线，形成死锁。
	 * 只有用户显式设置 vfull_fallback_mv 时才使用固定值。
	 */
	{
		int fb = READ_ONCE(vfull_fallback_mv);

		return (fb >= 3000 && fb <= 5000) ? fb : 0;
	}
}

int vfull_band_mv(int v_full, int pct_d10)
{
	int mv;

	if (v_full <= 0 || pct_d10 <= 0)
		return 0;
	mv = (v_full * pct_d10) / 1000;
	return clamp(mv, 20, 1000);
}

int hw_cap_ceiling_100(void)
{
	int a = READ_ONCE(hw_cap_max_a);

	if (a > 0)
		return clamp(a * 10, 20, 500);
	if (g_cgcl.bounds.ready && g_cgcl.bounds.max_level >= 20)
		return clamp(g_cgcl.bounds.max_level, 20, 500);
	return 250;
}

int get_fresh_shell_temp(u64 now_ns)
{
	int st = atomic_read(&g_cached_shell_temp);
	u64 ts = (u64)atomic64_read(&g_shell_ts_ns);

	if (st <= 0 || st > 750 || ts == 0 || now_ns < ts ||
	    (now_ns - ts) >= 15000000000ULL)
		return 0;
	return st;
}

void thermal_chan_reset(struct thermal_chan *ch)
{
	ch->idx = 0;
	ch->count = 0;
	ch->last_ts_ns = 0;
	ch->slope_d10_per_min = 0;
}

void thermal_chan_push(struct thermal_chan *ch, int real_temp_d10, u64 now_ns)
{
	int old_sum = 0, new_sum = 0;
	u64 t0, old_rel = 0, new_rel = 0, dt_ms;
	s64 slope_raw;
	int i, pos;

	/* 若采样间隔断档超过 fas_win_gap_s（默认 30s，如长时间休眠或旁路），重置窗口避免陈旧温度拼接 */
	{
		u64 gap_ns = (u64)READ_ONCE(fas_win_gap_s) * 1000000000ULL;

		if (ch->count > 0 && ch->last_ts_ns != 0 &&
		    (now_ns < ch->last_ts_ns || (now_ns - ch->last_ts_ns) > gap_ns))
			thermal_chan_reset(ch);
	}

	ch->hist[ch->idx] = real_temp_d10;
	ch->ts_ns[ch->idx] = now_ns;
	ch->last_ts_ns = now_ns;
	ch->idx = (ch->idx + 1) % TEMP_WIN_SIZE;
	if (ch->count < TEMP_WIN_SIZE) {
		ch->count++;
		ch->slope_d10_per_min = 0;
		return;
	}
	t0 = ch->ts_ns[ch->idx]; /* 窗口内最早采样点 */
	for (i = 0; i < TEMP_WIN_SIZE; i++) {
		u64 rel;

		pos = (ch->idx + i) % TEMP_WIN_SIZE;
		rel = (ch->ts_ns[pos] >= t0) ? (ch->ts_ns[pos] - t0) : 0;
		if (i < 4) {
			old_sum += ch->hist[pos];
			old_rel += rel;
		} else {
			new_sum += ch->hist[pos];
			new_rel += rel;
		}
	}
	if (new_rel <= old_rel) {
		ch->slope_d10_per_min = 0;
		return;
	}
	/* 前后半窗时间中心距 dt_ms = ((new_rel - old_rel) / 4) / 1e6 */
	dt_ms = (new_rel - old_rel) / 4000000ULL;
	if (dt_ms < 1000 || dt_ms > 120000) {
		ch->slope_d10_per_min = 0;
		return;
	}
	/* 分钟斜率 = ((new_sum - old_sum)/4) * (60000 / dt_ms) = (new_sum - old_sum) * 15000 / dt_ms */
	slope_raw = div_s64((s64)(new_sum - old_sum) * 15000LL, (s64)dt_ms);
	ch->slope_d10_per_min = clamp_t(int, (int)slope_raw, -100, 150);
}

void fas_reset_locked(void)
{
	thermal_chan_reset(&ch_shell);
	thermal_chan_reset(&ch_batt);
	thermal_chan_reset(&ch_ap);
	fas_last_tick_ns = 0;
	fas_last_step_ns = 0;
	fas_ieq_freeze_until_ns = 0;
	fas_last_ieq_ns = 0;
	fas_out_ma = 0;
	fas_pre_dip_ma = 0;
	fas_ieq_ma = 0;
	fas_slope = 0;
	fas_ext_heat = EXT_HEAT_NONE;
	fas_limit_reason = LIMIT_NONE;
	fas_last_delta = 0;
	fas_last_hw_cap_ma = 0;
}

int calc_chan_delta_ma(int real_temp, int slope_min, int target_temp,
			      int kp_down, int kp_up, int max_drop,
			      int max_rise_warm, int max_rise_cold, bool cold_zone)
{
	int t_pred = real_temp + (slope_min / 5);
	int err = target_temp - t_pred;

	/* ±0.2°C 稳态控制死区：消灭量化微跳导致的频繁切档 */
	if (err >= -2 && err <= 2 && slope_min >= -2 && slope_min <= 2)
		return 0;

	if (err < 0) {
		int drop = (err * kp_down) / 10;

		/* 按 100mA 步进对齐，与升流及 100mA 返回口径一致，消除累积截断偏移 */
		drop = ((drop - 50) / 100) * 100;
		if (drop > -100)
			drop = -100;
		if (drop < max_drop)
			drop = max_drop;
		return drop;
	} else {
		int rise = (err * kp_up) / 10;
		int max_rise = cold_zone ? max_rise_cold : max_rise_warm;

		if (rise < 100)
			return 0;
		if (rise > max_rise)
			rise = max_rise;
		return (rise / 100) * 100;
	}
}

int fas_step_locked(u64 now_ns, int raw_stemp, int btemp,
			   int cur_max_100, int hw_cap_100)
{
	bool has_shell = (raw_stemp > 0 && raw_stemp <= 750);
	bool ap_fresh = false;
	int tgt_batt, ap_t = 0, ap_ceil;
	int kp_dn, kp_up, max_drop, max_rise_warm, max_rise_cold, floor_ma, prof;
	int d_batt = 0, delta = 0;
	int dom_temp, dom_tgt, dom_slope, hw_cap_ma;
	int prev_ext = fas_ext_heat;
	int pwr_w, ibat_ma, ibus_est, vbat;
	u64 ap_ts, dwell_ns, warm_dwell_ns;
	bool cold_zone, ap_guard = false;

	hw_cap_ma = clamp(hw_cap_100, 5, hw_cap_ceiling_100()) * 100;
	if (fas_out_ma <= 0) {
		int ieq_lo = min(2200, hw_cap_ma);

		/* 直接以 100% DTBO 硬件阶梯上限起步，仅在逼近电池/主板目标温区时由 FAS 平滑收流 */
		fas_out_ma = hw_cap_ma;
		fas_ieq_ma = clamp((hw_cap_ma * 65) / 100, ieq_lo, hw_cap_ma);
		fas_last_tick_ns = now_ns;
		fas_last_step_ns = now_ns;
		return clamp((fas_out_ma + 50) / 100, min(8, hw_cap_100), hw_cap_100);
	}

	/* 固定 2s 主 tick */
	if (fas_last_tick_ns != 0 && now_ns >= fas_last_tick_ns &&
	    (now_ns - fas_last_tick_ns) < 2000000000ULL) {
		if (fas_out_ma > hw_cap_ma) {
			if (fas_out_ma > fas_pre_dip_ma)
				fas_pre_dip_ma = fas_out_ma;
			fas_out_ma = hw_cap_ma;
		}
		return clamp((fas_out_ma + 50) / 100, min(8, hw_cap_100), hw_cap_100);
	}
	fas_last_tick_ns = now_ns;

	/* 1. 三通道独立入环与独立求导（按真实时间戳归一化，消除被动回调间隔漂移导致的斜率失真） */
	thermal_chan_push(&ch_batt, btemp, now_ns);
	if (has_shell)
		thermal_chan_push(&ch_shell, raw_stemp, now_ns);

	ap_ceil = READ_ONCE(ap_max_temp);
	ap_t = atomic_read(&g_cached_ap_temp);
	ap_ts = (u64)atomic64_read(&g_ap_ts_ns);
	if (ap_t > 100 && ap_t <= 1050 &&
	    ap_ts != 0 && now_ns >= ap_ts && (now_ns - ap_ts) < 10000000000ULL) {
		ap_fresh = true;
		thermal_chan_push(&ch_ap, ap_t, now_ns);
	}

	/* 2. 仅以电池目标温度 (+ 主板 AP 护栏) 作为闭环主控目标，不因壳温提前降流 */
	tgt_batt = clamp(g_active_cfg.target_temp, 350, 470);
	if (tgt_batt > g_active_cfg.batt_max_temp - 10)
		tgt_batt = g_active_cfg.batt_max_temp - 10;

	/* 3. 双条件热梯度外热判定（仅关注电芯与 AP 主板；EXT_HEAT_ENV 仅在逼近电芯目标 0.5°C 内触发） */
	pwr_w = atomic_read(&g_cached_pwr_mw) / 1000;
	if (ap_fresh && (ap_t - btemp) >= READ_ONCE(fas_ap_guard_delta) &&
	    ap_t >= READ_ONCE(fas_ap_guard_abs) &&
	    ch_ap.slope_d10_per_min >= READ_ONCE(fas_ap_guard_slope)) {
		fas_ext_heat = EXT_HEAT_SOC;
	} else if (pwr_w >= 15 &&
		   btemp >= tgt_batt - 5 &&
		   ch_batt.slope_d10_per_min >= 8 &&
		   (!ap_fresh || ch_ap.slope_d10_per_min <= 4)) {
		fas_ext_heat = EXT_HEAT_ENV;
	} else if (fas_ext_heat != EXT_HEAT_NONE &&
		   ((ch_batt.slope_d10_per_min <= 3 &&
		     (!ap_fresh || ch_ap.slope_d10_per_min <= 3)) ||
		    /* 温度已回落到进入阈值 (tgt-5) 以下 3°C 以上：说明外热已不存在，
		     * 此时若仍要求斜率<=3 才能解锁，会在电流被压死、温升停滞的状态下永久锁死 */
		    btemp < tgt_batt - 8)) {
		fas_ext_heat = EXT_HEAT_NONE;
	}

	prof = clamp(g_active_cfg.pid_profile, 0, 2);
	/* 按本机 hw_cap_ma 自适应冷启动步长（约 5% 硬件上限/拍，对齐 100mA，范围 200..500mA） */
	max_rise_cold = clamp_t(int, ((hw_cap_ma / 20) / 100) * 100, 200, 500);
	if (prof == 0) {
		kp_dn = 180; kp_up = 100; max_drop = -300;
		max_rise_warm = 100; max_rise_cold = min_t(int, max_rise_cold, 200);
		floor_ma = 1200; warm_dwell_ns = 6000000000ULL;
	} else if (prof == 2) {
		kp_dn = 120; kp_up = 180; max_drop = -200;
		max_rise_warm = clamp_t(int, ((hw_cap_ma / 25) / 100) * 100, 200, 300);
		floor_ma = 2200; warm_dwell_ns = 4000000000ULL;
	} else {
		kp_dn = 140; kp_up = 140; max_drop = -300;
		max_rise_warm = 200; max_rise_cold = min_t(int, max_rise_cold, 300);
		floor_ma = 1800; warm_dwell_ns = 4000000000ULL;
	}

	cold_zone = ((tgt_batt - btemp) >= READ_ONCE(fas_cold_delta));

	/* 4. 电芯温度闭环控制（低温区紧贴满额 DTBO 阶梯） */
	d_batt = calc_chan_delta_ma(btemp, ch_batt.slope_d10_per_min, tgt_batt,
				    kp_dn, kp_up, max_drop, max_rise_warm, max_rise_cold, cold_zone);
	delta = d_batt;
	dom_temp = btemp;
	dom_tgt = tgt_batt;
	dom_slope = ch_batt.slope_d10_per_min;
	fas_limit_reason = (delta < 0) ? LIMIT_BATT_CTRL : LIMIT_NONE;
	fas_slope = dom_slope;

	/* 兼容 33W/45W 小功率机型：常规区保底不超过硬件上限的 35%（最低 800mA）；超目标 +1.5°C 允许直接下探至 800mA */
	{
		int cap_floor = max_t(int, 800, ((hw_cap_ma * 35) / 10000) * 100);
		if (floor_ma > cap_floor)
			floor_ma = cap_floor;
	}
	if (dom_temp >= dom_tgt + 15)
		floor_ma = 800;
	if (floor_ma > hw_cap_ma)
		floor_ma = hw_cap_ma;

	/* 5. 三门控 fas_ieq_ma 稳态平衡电流学习（目标温区 + 18s 热惯性冷却 + 2:1/1:1 口径有效负载门控） */
	vbat = atomic_read(&g_cached_vbat);
	ibat_ma = atomic_read(&g_cached_ibat_ma);
	ibus_est = atomic_read(&g_cached_ibus_ma);
	if (ibus_est < 100)
		ibus_est = atomic_read(&g_is_dual_cell) ? ibat_ma : (ibat_ma / 2);
	if (dom_temp >= dom_tgt - 15 && dom_temp <= dom_tgt + 10 &&
	    now_ns >= fas_ieq_freeze_until_ns &&
	    vbat < get_vfull_mv() &&
	    ibus_est >= 500 &&
	    abs(ibus_est - fas_out_ma) <= 800 &&
	    (fas_last_ieq_ns == 0 || now_ns - fas_last_ieq_ns >= 6000000000ULL)) {
		int ieq_step = clamp(-dom_slope * 15, -100, 100);

		if (ieq_step == 0 && fas_out_ma != fas_ieq_ma)
			ieq_step = clamp(fas_out_ma - fas_ieq_ma, -100, 100);
		fas_ieq_ma = clamp(fas_ieq_ma + ieq_step, 800, hw_cap_ma);
		fas_last_ieq_ns = now_ns;
	}

	/* 若主导温度已回落至目标 -0.5°C 以下且壳温/电芯均已企稳降温，提前解除外热锁存 */
	if (fas_ext_heat != EXT_HEAT_NONE &&
	    dom_temp <= dom_tgt - 5 &&
	    ch_batt.slope_d10_per_min <= 2)
		fas_ext_heat = EXT_HEAT_NONE;

	/* 6. AP 软护栏与外热锁升（外热仅限制 2500mA 以上或贴近目标的激进升流，不卡死常规边玩边充） */
	if (ap_fresh && ap_ceil > 0 && ap_t >= ap_ceil - 20)
		ap_guard = true;
	if (delta > 0 && ap_guard) {
		delta = 0;
		fas_limit_reason = LIMIT_AP_GUARD;
	} else if (delta > 0 && fas_ext_heat != EXT_HEAT_NONE) {
		if (fas_out_ma >= 2500 || dom_temp >= dom_tgt - 3) {
			delta = 0;
			fas_limit_reason = LIMIT_EXT_HEAT;
		} else if (delta > 100) {
			delta = 100;
		}
	}

	/* 6b. 端电压余量刹车（跨机型：余量按 FV 百分比缩放，而非绝对 mV）
	 * 实测 PKB110 80W: 模块把端电压推到 FV_MAX-90mV 时 OEM 立即硬砍到 2W,
	 * 形成 0<->44W 极限环。四级回落让电流在撞上 OEM 断崖之前先自己退下来,
	 * 用可控的小幅降流换取功率连续性, 平均功率反而更高。
	 * 注意: 此处 vbat 是带载端电压(含 IR 压降), 刹车本质是 IR 感知的电流上限。
	 *
	 * 跨机型三点:
	 * 1. 余量 = FV * pct (vbrake_p*)，绝对 mV 会随 FV/压降差异整体失配；
	 * 2. vfull 不可信时整块 fail-open，绝不猜常数；
	 * 3. 若已观测到本机 OEM 断崖 (g_cliff_vbat_mv)，第一档提前收窄到断崖下方，
	 *    该点是本机实测而非机型常量，换机后自动重新学习。
	 */
	if (vbat > 2500 && atomic_read(&g_vbat_valid)) {
		int v_full = get_vfull_mv();
		bool vb = false;
		/*
		 * 比较用的电压。ir_comp 开启时去掉 IR 压降还原成电芯电压；
		 * 关闭时沿用带载电压（原厂已做补偿的平台上更贴近其判断口径）。
		 */
		bool ir_on = READ_ONCE(ir_comp);
		int vcmp = vcmp_cell_mv(vbat);

		if (v_full > 0 && READ_ONCE(vbrake_p1) > 0 &&
		    atomic_read(&g_cached_soc) >= clamp(READ_ONCE(vbrake_soc_min), 0, 100)) {
			int b1 = vfull_band_mv(v_full, READ_ONCE(vbrake_p1));
			int b2 = vfull_band_mv(v_full, READ_ONCE(vbrake_p2));
			int b3 = vfull_band_mv(v_full, READ_ONCE(vbrake_p3));
			int b4 = vfull_band_mv(v_full, READ_ONCE(vbrake_p4));
			int cliff = atomic_read(&g_cliff_vbat_mv);

			/* 强制单调：用户把比例改成非单调时，低档位不至于被高档位遮蔽 */
			b2 = max(b2, b1);
			b3 = max(b3, b2);
			b4 = max(b4, b3);

			/*
			 * 自校准收窄：断崖下方留 20mV。
			 * ir_comp 开启时跳过——IR 补偿已经从物理上给出了电芯电压，
			 * cliff 是基于带载电压的启发式，两者叠加会重复收窄。
			 * 区间取 [20, b4]：收窄方向就是"更早介入"，不能被 clamp 抬回 b1
			 * （旧写法 clamp(cm, b1, b4) 在 cm<b1 时返回 b1，等于自校准从未生效）。
			 */
			if (!ir_on && cliff > 3000 && cliff < v_full) {
				int cm = v_full - cliff + 20;

				b1 = clamp(cm, 20, b4);
			}

			if (vcmp >= v_full - b1) {
				if (delta > -300)
					delta = -300;
				fas_limit_reason = LIMIT_OEM_CV;
				atomic_inc(&stat_vbrake);
				vb = true;
			} else if (vcmp >= v_full - b2) {
				if (delta > -200)
					delta = -200;
				if (fas_limit_reason == LIMIT_NONE)
					fas_limit_reason = LIMIT_OEM_CV;
				atomic_inc(&stat_vbrake);
				vb = true;
			} else if (vcmp >= v_full - b3 && delta > 0) {
				delta = 0;
				if (fas_limit_reason == LIMIT_NONE)
					fas_limit_reason = LIMIT_OEM_CV;
				atomic_inc(&stat_vbrake);
				vb = true;
			} else if (vcmp >= v_full - b4 && delta > 100) {
				delta = 100;
				atomic_inc(&stat_vbrake);
				vb = true;
			}
		}

		/*
		 * OEM 让位：原厂 cap 已从本会话峰值跌 20% 以上，说明它在按自己的
		 * CV 曲线降流，模块再叠加就是重复削减——实测端电压未超而功率从
		 * 22W 被压到 6-11W。让位后只维持当前目标，既不砍也不加。
		 */
		if (vb && READ_ONCE(vbrake_oem_yield)) {
			int peak = atomic_read(&g_cap_peak_100);

			if (peak > 0 && hw_cap_100 * 100 < peak * 80) {
				delta = 0;
				atomic_inc(&stat_oem_yield);
				vb = false;
			}
		}

		/* 底流护栏：刹车允许降流，但绝不把目标压到地板以下。
		 * 实测脏参考值(4141 vs 真实 4460)下, 刹车每拍 -300 一路顶到 1300mA
		 * 底线(9W) 且 OEM 允许的 cap=3800 被完全浪费, 形成比振荡更差的死锁。
		 * 此处只约束"刹车生效时"的行为: 到护栏仅禁止继续加流, 不强制降流。
		 * 地板默认取 hw_cap 的 30%（跨机型），vbrake_floor_ma>0 时才用绝对值。 */
		if (vb) {
			int fpct = clamp(READ_ONCE(vbrake_floor_pct), 0, 95);
			int fab = READ_ONCE(vbrake_floor_ma);
			int vfloor;

			if (fab > 0)
				vfloor = fab;
			else if (fpct > 0)
				vfloor = (hw_cap_ma * fpct) / 100;
			else
				vfloor = 0;
			vfloor = min(vfloor, hw_cap_ma);
			if (vfloor < 0)
				vfloor = 0;
			if (fas_out_ma <= vfloor) {
				if (delta > 0)
					delta = 0;
			} else if (delta < vfloor - fas_out_ma) {
				delta = vfloor - fas_out_ma;
			}
		}
	}

	/* 7. 中温软着陆锚定（仅在距目标 1.0°C 内且温升 >= 0.7°C/min 时启用，避免 42°C 附近过早锁死爬坡） */
	if (!cold_zone && dom_temp >= dom_tgt - 10 && delta > 0 && fas_ieq_ma >= 800 &&
	    fas_last_ieq_ns != 0 && now_ns >= fas_last_ieq_ns &&
	    (now_ns - fas_last_ieq_ns) < 60000000000ULL &&
	    fas_out_ma >= fas_ieq_ma + 600 && dom_slope >= 7) {
		delta = 0;
	}

	/* 8. hw_cap 瞬时回落后在低温区快速追平 + 升流驻留防抖（min_dwell） */
	if (delta < 0) {
		fas_pre_dip_ma = 0; /* 温控主动降流时清除回落记忆 */
		fas_out_ma = clamp(fas_out_ma + delta, floor_ma, hw_cap_ma);
		fas_last_step_ns = now_ns;
		if (delta <= -200)
			fas_ieq_freeze_until_ns = now_ns + 18000000000ULL;
	} else {
		if (fas_out_ma > hw_cap_ma) {
			if (fas_out_ma > fas_pre_dip_ma)
				fas_pre_dip_ma = fas_out_ma;
			fas_out_ma = hw_cap_ma;
		} else if (cold_zone && fas_ext_heat == EXT_HEAT_NONE && !ap_guard && hw_cap_ma > fas_out_ma) {
			/* 低温区且主板安全时直接跑满当前 DTBO 阶梯上限 */
			fas_out_ma = hw_cap_ma;
			fas_last_step_ns = now_ns;
			fas_pre_dip_ma = 0;
		}
		if (delta > 0) {
			dwell_ns = cold_zone ? 2000000000ULL : warm_dwell_ns;
			if (fas_last_step_ns == 0 || now_ns - fas_last_step_ns >= dwell_ns) {
				fas_out_ma = clamp(fas_out_ma + delta, floor_ma, hw_cap_ma);
				fas_last_step_ns = now_ns;
			}
		} else if (fas_out_ma < floor_ma) {
			fas_out_ma = floor_ma;
		}
	}

	if (cur_max_100 > 0 && cur_max_100 == hw_cap_100 && fas_out_ma >= hw_cap_ma &&
	    fas_limit_reason == LIMIT_NONE)
		fas_limit_reason = LIMIT_OEM_CV;

	/*
	 * 自校准 OEM 断崖：hw_cap 相对上一拍骤降 45% 以上，且端电压处在满电附近，
	 * 判定为撞上 OEM 的过压/CV 断崖，记录当时的带载 vbat。
	 * 换机型无需任何常量：本机自己撞一次就学到拐点，供第一档刹车提前收窄。
	 * 下界 vfull-400mV 用于排除低电量与温度导致的正常降档。
	 */
	if (fas_last_hw_cap_ma > 0 && hw_cap_ma > 0 &&
	    hw_cap_ma * 100 < fas_last_hw_cap_ma * 55 && vbat > 2500) {
		int vf = get_vfull_mv();

		if (vf > 0 && vbat < vf && vbat > vf - 400) {
			int old = atomic_read(&g_cliff_vbat_mv);

			if (old == 0 || vbat > old)
				atomic_set(&g_cliff_vbat_mv, vbat);
			atomic_inc(&stat_cliff);
		}
	}

	fas_last_delta = delta;
	fas_last_hw_cap_ma = hw_cap_ma;
	if (fas_ext_heat != prev_ext)
		fas_last_dbg_ns = 0; /* 外热状态切换时允许调用方锁外立即打印一次日志 */

	return clamp((fas_out_ma + 50) / 100, min(8, hw_cap_100), hw_cap_100);
}

void fas_maybe_log_unlocked(const char *tag, u64 now_ns, int st, int bt,
				   int out_ma, int ieq_ma, int delta, int hw_cap_ma,
				   int sb, int ss, int sa, int ext, int limit,
				   bool force_log)
{
	static atomic64_t last_log_ns = ATOMIC64_INIT(0);
	u64 prev;

	if (!force_log && !READ_ONCE(debug_log))
		return;
	prev = (u64)atomic64_read(&last_log_ns);
	if (!force_log && prev != 0 && now_ns >= prev && (now_ns - prev) < 6000000000ULL)
		return;
	atomic64_set(&last_log_ns, (s64)now_ns);
	pr_info("svooc_tune: [%s] st=%d bt=%d ap=%d(p%d) slope=%d/%d/%d pwr=%dW vbat=%d/%d ibat=%d dual=%d ext=%d lim=%d d=%d out=%d ieq=%d cap=%d\n",
		tag, st, bt, atomic_read(&g_cached_ap_temp), atomic_read(&g_ap_tz_prio),
		sb, ss, sa, atomic_read(&g_cached_pwr_mw) / 1000,
		atomic_read(&g_cached_vbat), get_vfull_mv(), atomic_read(&g_cached_ibat_ma),
		atomic_read(&g_is_dual_cell), ext, limit, delta, out_ma, ieq_ma, hw_cap_ma);
	/* 内存环形日志：与 dmesg 同源同限流；fas_log_en=0 时 fas_log_write 立即返回 */
	fas_log_write("[%s] st=%d bt=%d ap=%d(p%d) slope=%d/%d/%d pwr=%dW vbat=%d/%d ibat=%d dual=%d ext=%d lim=%d d=%d out=%d ieq=%d cap=%d\n",
		tag, st, bt, atomic_read(&g_cached_ap_temp), atomic_read(&g_ap_tz_prio),
		sb, ss, sa, atomic_read(&g_cached_pwr_mw) / 1000,
		atomic_read(&g_cached_vbat), get_vfull_mv(), atomic_read(&g_cached_ibat_ma),
		atomic_read(&g_is_dual_cell), ext, limit, delta, out_ma, ieq_ma, hw_cap_ma);
}

bool temp_cooldown_active(int stemp, int btemp)
{
	int cool = READ_ONCE(g_active_cfg.cool_hyst);
	int smax = READ_ONCE(g_active_cfg.max_safe_temp);
	int bmax = READ_ONCE(g_active_cfg.batt_max_temp);

	if (stemp > -400 && stemp <= 750) {
		if (stemp >= smax) {
			atomic_set(&sm_stemp_latched, 1);
		} else if (atomic_read(&sm_stemp_latched)) {
			if (cool <= 0 || stemp <= smax - cool)
				atomic_set(&sm_stemp_latched, 0);
		}
	}
	if (btemp > -400 && btemp <= 750) {
		if (btemp >= bmax) {
			atomic_set(&sm_btemp_latched, 1);
		} else if (atomic_read(&sm_btemp_latched)) {
			if (cool <= 0 || btemp <= bmax - cool)
				atomic_set(&sm_btemp_latched, 0);
		}
	}
	return atomic_read(&sm_stemp_latched) || atomic_read(&sm_btemp_latched);
}

void psy_poll_fn(struct work_struct *work)
{
	struct power_supply *psy;
	union power_supply_propval val;
	bool got_soc = false, got_temp = false, got_vbat = false, got_status = false;
	bool charging = false, hard_fault = false;
	int cur_vbat = 4500, cur_ibat = 0, cur_ibus = 0, cur_btemp = 480, cur_soc = 100;
	u64 now_ns = ktime_get_boottime_ns();
	unsigned long flags;

	if (!READ_ONCE(enable))
		return;

	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (power_supply_get_property(psy, POWER_SUPPLY_PROP_CAPACITY, &val) == 0) {
			cur_soc = val.intval;
			atomic_set(&g_cached_soc, cur_soc);
			got_soc = true;
		}
		if (power_supply_get_property(psy, POWER_SUPPLY_PROP_TEMP, &val) == 0) {
			cur_btemp = val.intval;
			if (cur_btemp >= -100 && cur_btemp <= 850) {
				atomic_set(&g_cached_btemp, cur_btemp);
				atomic64_set(&g_btemp_ts_ns, (s64)now_ns);
				got_temp = true;
			}
		}
		if (power_supply_get_property(psy, POWER_SUPPLY_PROP_VOLTAGE_NOW, &val) == 0) {
			int mv = val.intval > 100000 ? (val.intval / 1000) : val.intval;

			{
				union power_supply_propval vmax;
				bool design_dual = false;

				if (power_supply_get_property(psy, POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN, &vmax) == 0 ||
				    power_supply_get_property(psy, POWER_SUPPLY_PROP_VOLTAGE_MAX, &vmax) == 0) {
					int dmv = vmax.intval > 100000 ? (vmax.intval / 1000) : vmax.intval;
					int mv1 = (mv > 5500) ? (mv / 2) : mv;

					if (dmv > 5500) {
						design_dual = true;
						dmv /= 2;
					}
					/*
					 * 静态满电截止电压必然高于当前带载端电压。若两者几乎相等，
					 * 说明该 psy 把 VOLTAGE_MAX(_DESIGN) 实现成了 voltage_now 的别名
					 * （实测 PKB110: voltage_max == voltage_now == 4319，真实 FV=4435，
					 * 且 voltage_max_design 读空才会走到 || 的第二个条件）。
					 * 这种样本一旦入库，vfull 就贴着 vbat 移动，四级刹车每拍都判越线，
					 * 实测把 30W 稳定充电打成 9W<->31W 振荡。故要求至少高出 30mV。
					 */
					if (dmv >= FV_SANE_MIN_MV && dmv <= FV_SANE_MAX_MV &&
					    !(mv1 >= 2500 && mv1 <= 5000 && dmv < mv1 + 30)) {
						atomic_set(&g_design_vfull_mv, dmv);
						atomic64_set(&g_design_ts_ns, (s64)now_ns);
					}
				}
				if (mv > 5500) {
					atomic_set(&g_is_dual_cell, 1);
					mv /= 2;
				} else if (mv >= 2500) {
					atomic_set(&g_is_dual_cell, design_dual ? 1 : 0);
				}
			}
			if (mv >= 2500 && mv <= 5000) {
				cur_vbat = mv;
				atomic_set(&g_cached_vbat, mv);
				atomic64_set(&g_vbat_ts_ns, (s64)now_ns);
				got_vbat = true;
			}
		}
		if (power_supply_get_property(psy, POWER_SUPPLY_PROP_CURRENT_NOW, &val) == 0) {
			int ma = val.intval;

			if (ma < 0)
				ma = -ma;
			if (ma > 50000)
				ma /= 1000;
			if (ma <= 30000)
				cur_ibat = ma;
		}
		if (power_supply_get_property(psy, POWER_SUPPLY_PROP_STATUS, &val) == 0) {
			got_status = true;
			if (val.intval == POWER_SUPPLY_STATUS_CHARGING)
				charging = true;
		}
		power_supply_put(psy);
	}
	if (!got_vbat) {
		atomic_set(&g_cached_vbat, 4500);
		atomic_set(&g_vbat_valid, 0);
	} else {
		atomic_set(&g_vbat_valid, 1);
	}

	/* 读取 usb 节点：必要时回退检查 usb/online，同时采集真实母线电流 ibus 或通过 VBUS 反算（兼容 4:1/2:1/1:1/Buck） */
	psy = power_supply_get_by_name("usb");
	if (psy) {
		if (!got_status && !charging &&
		    power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &val) == 0 &&
		    val.intval > 0)
			charging = true;
		if (charging) {
			if (power_supply_get_property(psy, POWER_SUPPLY_PROP_CURRENT_NOW, &val) == 0) {
				int ma = val.intval;
				if (ma < 0)
					ma = -ma;
				if (ma > 50000)
					ma /= 1000;
				if (ma >= 100 && ma <= 15000)
					cur_ibus = ma;
			}
			if (cur_ibus == 0 && got_vbat && cur_ibat > 0 &&
			    power_supply_get_property(psy, POWER_SUPPLY_PROP_VOLTAGE_NOW, &val) == 0) {
				int vbus_mv = val.intval > 100000 ? (val.intval / 1000) : val.intval;
				if (vbus_mv >= 4000 && vbus_mv <= 25000) {
					int pack_mv = atomic_read(&g_is_dual_cell) ? (cur_vbat * 2) : cur_vbat;
					int est = (int)div_s64((s64)pack_mv * (s64)cur_ibat, (s64)vbus_mv);
					if (est >= 100 && est <= 15000)
						cur_ibus = est;
				}
			}
		}
		power_supply_put(psy);
	}

	atomic_set(&g_cached_ibat_ma, charging ? cur_ibat : 0);
	atomic_set(&g_cached_ibus_ma, charging ? cur_ibus : 0);
	atomic_set(&g_cached_pwr_mw, (charging && got_vbat) ? ((cur_vbat * cur_ibat) / 1000) : 0);
	/* 新一次充电会话：cap 峰值重新学习，避免上一轮的高 cap 压制本轮让位判断 */
	if (charging && !atomic_read(&g_cached_charging))
		atomic_set(&g_cap_peak_100, 0);
	atomic_set(&g_cached_charging, charging ? 1 : 0);
	atomic_set(&g_psy_valid, (got_soc && got_temp) ? 1 : 0);

	if (!charging) {
		bool was_bypass = (atomic_xchg(&g_safe_bypass, 1) != 0);

		atomic_set(&g_fault_mask, FAULT_UNPLUG);
		g_bypass_clear_ticks = 0;
		if (!was_bypass) {
			pr_info("svooc_tune: bypass ON (unplug/not_charging, soc=%d bt=%d vbat=%d)\n",
				cur_soc, cur_btemp, cur_vbat);
			fas_log_write("BYPASS ON (unplug/not_charging, soc=%d bt=%d vbat=%d)\n",
				cur_soc, cur_btemp, cur_vbat);
		}
		if (++g_unplug_ticks >= 2) {
			g_had_hard_fault = false;
			atomic_set(&sm_stemp_latched, 0);
			atomic_set(&sm_btemp_latched, 0);
			atomic_set(&g_cached_shell_temp, 0);
			atomic_set(&g_puc_proto, PUC_PROTO_NONE);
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
	} else {
		int st = get_fresh_shell_temp(now_ns);
		int bt = atomic_read(&g_cached_btemp);
		int ap_t = atomic_read(&g_cached_ap_temp);
		int ap_ceil = READ_ONCE(ap_max_temp);
		int stop_s = READ_ONCE(g_active_cfg.stop_soc);
		u64 bt_ts = (u64)atomic64_read(&g_btemp_ts_ns);
		u64 vb_ts = (u64)atomic64_read(&g_vbat_ts_ns);
		u64 ap_ts = (u64)atomic64_read(&g_ap_ts_ns);
		int fmask = 0;

		g_unplug_ticks = 0;
		if (st <= 0 || st > 750)
			st = bt;

		/* 刚性安全监督器：传感器异常/超时、红线锁存、AP超限、高电量截止任一命中即原子旁路 */
		if (!got_soc || !got_temp || !got_vbat)
			fmask |= FAULT_SENSOR_MISSING;
		if ((now_ns >= bt_ts && (now_ns - bt_ts) > 10000000000ULL) ||
		    (now_ns >= vb_ts && (now_ns - vb_ts) > 10000000000ULL))
			fmask |= FAULT_SENSOR_TIMEOUT;
		if (temp_cooldown_active(st, bt))
			fmask |= FAULT_TEMP_COOLDOWN;
		if (ap_ceil > 0 && ap_t > 100 && ap_t <= 1050 &&
		    ap_ts != 0 && now_ns >= ap_ts && (now_ns - ap_ts) < 10000000000ULL &&
		    ap_t >= ap_ceil)
			fmask |= FAULT_AP_OVER_CEIL;
		if (stop_s < 100 && (cur_soc >= stop_s || (READ_ONCE(sm_soc_latched) && cur_soc > stop_s - 3)))
			fmask |= FAULT_STOP_SOC;

		hard_fault = (fmask != 0);
		atomic_set(&g_fault_mask, fmask);

		if (hard_fault) {
			bool was_bypass = (atomic_xchg(&g_safe_bypass, 1) != 0);

			g_bypass_clear_ticks = 0;
			g_had_hard_fault = true;
			tune_lock(&flags);
			if (!was_bypass)
				fas_reset_locked();
			fas_limit_reason = LIMIT_SAFE_BYPASS;
			tune_unlock(flags);
			if (!was_bypass) {
				pr_info("svooc_tune: bypass ON (fault=%#x soc=%d/%d st=%d bt=%d ap=%d/%d vbat=%d)\n",
					fmask, cur_soc, stop_s, st, bt, ap_t, ap_ceil, cur_vbat);
				fas_log_write("BYPASS ON (fault=%#x soc=%d/%d st=%d bt=%d ap=%d/%d vbat=%d)\n",
					fmask, cur_soc, stop_s, st, bt, ap_t, ap_ceil, cur_vbat);
			}
		} else if (atomic_read(&g_safe_bypass)) {
			int cur_out;

			tune_lock(&flags);
			cur_out = fas_out_ma;
			tune_unlock(flags);
			/* 硬故障恢复严格执行 3 周期防抖；仅刚插电冷启动允许快速就绪 */
			if (++g_bypass_clear_ticks >= 3 || (!g_had_hard_fault && cur_out == 0)) {
				atomic_set(&g_safe_bypass, 0);
				g_bypass_clear_ticks = 0;
				g_had_hard_fault = false;
				pr_info("svooc_tune: bypass OFF (ready, soc=%d st=%d bt=%d ap=%d vbat=%d dual=%d)\n",
					cur_soc, st, bt, ap_t, cur_vbat, atomic_read(&g_is_dual_cell));
				fas_log_write("BYPASS OFF (ready, soc=%d st=%d bt=%d ap=%d vbat=%d dual=%d)\n",
					cur_soc, st, bt, ap_t, cur_vbat, atomic_read(&g_is_dual_cell));
			}
		}
	}

	if (READ_ONCE(enable) && !atomic_read(&g_unloading))
		schedule_delayed_work(&psy_poll_dw, msecs_to_jiffies(2000));
}

int __maybe_unused eval_curve_locked(const struct curve_tbl *ct, int temp, int *idx_io)
{
	int idx = *idx_io;

	if (ct->n_pts <= 0)
		return 0;

	if (idx < 0 || idx >= ct->n_pts) {
		idx = 0;
		while (idx + 1 < ct->n_pts && temp >= ct->pts[idx + 1].temp)
			idx++;
	} else {
		while (idx + 1 < ct->n_pts && temp >= ct->pts[idx + 1].temp)
			idx++;
		while (idx > 0) {
			int hyst = ct->pts[idx].hyst > 0 ? ct->pts[idx].hyst : 4;

			if (temp <= ct->pts[idx].temp - hyst)
				idx--;
			else
				break;
		}
	}
	*idx_io = idx;
	return ct->pts[idx].ma;
}

int probe_eval_level_locked(u64 now_ns, int temp)
{
	int i;

	if (sm_slope_ts_ns == 0) {
		sm_slope_ts_ns = now_ns;
		sm_slope_temp = temp;
		sm_slope_ready = false;
	} else {
		u64 dt_s = (now_ns - sm_slope_ts_ns) / 1000000000ULL;

		if (dt_s >= 15) {
			sm_last_slope = (int)((temp - sm_slope_temp) * 60 / (s64)dt_s);
			sm_slope_ready = true;
			if (dt_s >= 30) {
				sm_slope_ts_ns = now_ns;
				sm_slope_temp = temp;
			}
		}
	}

	if (sm_cur_idx < 0 || sm_cur_idx >= g_active_cfg.n_steps) {
		sm_cur_idx = g_active_cfg.n_steps - 1;
		for (i = 0; i < g_active_cfg.n_steps; i++) {
			if (temp <= g_active_cfg.steps[i].temp_max) {
				sm_cur_idx = i;
				break;
			}
		}
		sm_hold_start_ns = now_ns;
	} else {
		while (sm_cur_idx < g_active_cfg.n_steps - 1 &&
		       temp > g_active_cfg.steps[sm_cur_idx].temp_max) {
			sm_cur_idx++;
			sm_hold_start_ns = now_ns;
		}
		if (sm_cur_idx > 0) {
			int up_thr = g_active_cfg.steps[sm_cur_idx - 1].temp_max -
				     g_active_cfg.hyst_temp;
			u64 held_s = (now_ns - sm_hold_start_ns) / 1000000000ULL;

			if (temp <= up_thr &&
			    held_s >= (u64)g_active_cfg.probe_hold_s &&
			    sm_slope_ready &&
			    sm_last_slope <= g_active_cfg.max_slope) {
				sm_cur_idx--;
				sm_hold_start_ns = now_ns;
			}
		}
	}
	return g_active_cfg.steps[sm_cur_idx].level;
}

int probe_map_range(int lvl, int min_out, int max_out)
{
	int i, sv_min, sv_max;

	if (max_out <= min_out || g_active_cfg.n_steps <= 0)
		return max_out;
	sv_min = g_active_cfg.steps[0].level;
	sv_max = g_active_cfg.steps[0].level;
	for (i = 1; i < g_active_cfg.n_steps; i++) {
		if (g_active_cfg.steps[i].level < sv_min)
			sv_min = g_active_cfg.steps[i].level;
		if (g_active_cfg.steps[i].level > sv_max)
			sv_max = g_active_cfg.steps[i].level;
	}
	if (sv_max > sv_min)
		return clamp(min_out + (lvl - sv_min) * (max_out - min_out) / (sv_max - sv_min),
			     min_out, max_out);
	return max_out;
}

