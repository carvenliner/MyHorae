#include "svooc_tune.h"

DEFINE_RAW_SPINLOCK(tune_lock_obj);

struct strat_desc g_cgcl = { .rows_off = -1, .cur_lvl_off = -1, .last_temp_off = -1 };

struct strat_desc g_puc = { .rows_off = -1, .cur_lvl_off = -1, .last_temp_off = -1 };

bool kp_ok;

bool puc_kp_ok;

struct voocphy_desc g_voocphy = {
	.off_max = -1, .off_ap = -1, .off_full = -1,
	.off_temp = -1, .off_spec = -1, .off_expect = -1,
};

bool voocphy_kp_ok;

bool voocphy_registered;

atomic_t g_vp_canary = ATOMIC_INIT(0); /* 0=pending, 1=ok, -1=tripped */

struct tune_cfg g_active_cfg = {
	.n_steps = 4,
	.steps = {
		{ .temp_max = 405, .level = 22 },
		{ .temp_max = 415, .level = 18 },
		{ .temp_max = 425, .level = 15 },
		{ .temp_max = 435, .level = 12 },
	},
	.probe_hold_s = 12,
	.hyst_temp = 10,
	.max_slope = 15,
	.max_safe_temp = 470,
	.batt_max_temp = 480,
	.cool_hyst = 10,
	.stop_soc = 80,
	.ctrl_mode = 1,
	.target_temp = 440,
	.pid_profile = 2,
};

bool enable;

const struct kernel_param_ops enable_ops = {
	.set = enable_set,
	.get = enable_get,
};

char cfg_steps[128] = "405:22,415:18,425:15,435:12";

int probe_hold_s = 12;

int hyst_temp = 10;

int max_slope = 15;

int max_safe_temp = 470;

int batt_max_temp = 480;

int cool_hyst = 10;

int stop_soc = 80;

int ap_max_temp = 700;

bool bypass_led_on = true;

bool bypass_smart_chg = true;

bool bypass_full_limit = true;

bool relax_cur_max;

int relax_step = 5;

int relax_soc_max = 50;

int relax_vmargin_mv = 100;

int vbrake_floor_ma;

int vbrake_floor_pct = 30;

int vbrake_p1 = 22;

int vbrake_p2 = 29;

int vbrake_p3 = 36;

int vbrake_p4 = 56;

int vbrake_soc_min = 55;

bool ir_comp;

int ir_mohm = 10;

bool vbrake_oem_yield = true;

atomic_t g_cap_peak_100 = ATOMIC_INIT(0);

int vfull_fallback_mv;

int hw_cap_max_a;

atomic_t g_ladder_cur_max = ATOMIC_INIT(0);  /* 本拍读到的原厂 cur_max */

atomic_t g_ladder_stock = ATOMIC_INIT(0);    /* 原厂基准值（我们未接管时的值） */

atomic_t g_ladder_ours = ATOMIC_INIT(0);     /* 我们上次写入的值，0 = 未接管 */

atomic_t g_ladder_target = ATOMIC_INIT(0);   /* 本拍目标值 (0.1A) */

atomic_t g_ladder_cap = ATOMIC_INIT(0);      /* 本拍 hw_cap (0.1A) */

atomic_t g_ladder_full = ATOMIC_INIT(0);     /* full_limit 原始值 */

atomic_t g_ladder_tempc = ATOMIC_INIT(0);    /* temp_curr 原始值 */

atomic_t g_ladder_specc = ATOMIC_INIT(0);    /* spec_curr 原始值 */

atomic_t stat_ladder_raise = ATOMIC_INIT(0);

atomic_t stat_ladder_restore = ATOMIC_INIT(0);

atomic_t stat_vbrake = ATOMIC_INIT(0);

atomic_t stat_oem_yield = ATOMIC_INIT(0);

int ctrl_mode = 1;

int target_temp = 440;

int pid_profile = 2;

int proto_mode;

bool debug_log = true;

char cfg_curve[384] = "";

char cfg_puc_curve[384] = "";

char cfg_ufcs_curve[384] = "";

struct curve_tbl g_svooc_curve;

struct curve_tbl g_puc_curve;

struct curve_tbl g_ufcs_curve;

int vp_cur_idx = -1;

int puc_cur_idx = -1;

int sm_cur_idx = -1;

int sm_last_temp;

u64 sm_last_temp_ts_ns;

bool sm_soc_latched;

u64 sm_hold_start_ns;

u64 sm_slope_ts_ns;

int sm_slope_temp;

int sm_last_slope;

bool sm_slope_ready;

int sm_last_out;

int g_pps_seen_max_ma;

int g_ufcs_seen_max_ma;

int g_puc_last_proto;

atomic_t g_puc_proto = ATOMIC_INIT(PUC_PROTO_NONE);

atomic_t g_cached_soc = ATOMIC_INIT(100);

atomic_t g_cached_btemp = ATOMIC_INIT(480);

atomic_t g_cached_vbat = ATOMIC_INIT(4500);

atomic_t g_cached_fv_max_mv = ATOMIC_INIT(0);

atomic64_t g_fv_max_ts_ns = ATOMIC64_INIT(0);

atomic_t g_design_vfull_mv = ATOMIC_INIT(0);

atomic64_t g_design_ts_ns = ATOMIC64_INIT(0);

atomic_t g_cliff_vbat_mv = ATOMIC_INIT(0);

atomic_t stat_cliff = ATOMIC_INIT(0);

atomic_t g_vbat_valid = ATOMIC_INIT(0);

atomic64_t g_vbat_ts_ns = ATOMIC64_INIT(0);

atomic_t g_cached_shell_temp = ATOMIC_INIT(0);

atomic64_t g_shell_ts_ns = ATOMIC64_INIT(0);

atomic_t g_cached_ap_temp = ATOMIC_INIT(0);

atomic64_t g_ap_ts_ns = ATOMIC64_INIT(0);

atomic_t g_ap_tz_prio = ATOMIC_INIT(0);

/* 温区白名单：默认与内置硬编码一一对应
 * prio 5=ap_ntc, 4=板温, 3=PMIC, 2=只读结温；spoof=1 允许封顶伪造 */
char cfg_tz_map[TZ_MAP_LEN] =
	"ap_ntc:5:1,sys-therm-0:4:1,quiet-therm:4:1,xo-therm:4:1,board_temp:4:1,"
	"pm7550ba_tz:3:1,pm8550b_tz:3:1,pm8550_tz:3:1,pmk8550_tz:3:1,"
	"soc_max:2:0,mtktscpu:2:0";
struct tz_rule g_tz_rules[MAX_TZ_RULES];
int g_tz_rule_count;

/* FAS 闭环可调阈值（加载时一次性读取，默认值与内置原值一致） */
int fas_ap_guard_delta = 100;   /* AP 比电芯高多少触发 SOC 外热 (0.1°C) */
int fas_ap_guard_abs = 520;     /* AP 绝对温度触发阈值 (0.1°C) */
int fas_ap_guard_slope = 6;     /* AP 斜率触发阈值 (0.1°C/min) */
int fas_cold_delta = 20;        /* 冷区判定：目标温-电芯温 (0.1°C) */
int fas_spoof_target_d10 = 350; /* 温区封顶伪造目标 (0.1°C, ×100→m°C) */
int fas_win_gap_s = 30;         /* 温度窗口断档重置 (秒) */

/* FAS 内存环形日志：原子上下文写入，reload=2 时落盘。默认关闭，零开销。 */
int fas_log_en;                 /* 0=不记录(无痕), 1=写入内存环形缓冲 */
char fas_log_buf[FAS_LOG_CAP];
size_t fas_log_len;
spinlock_t fas_log_lock = __SPIN_LOCK_UNLOCKED(fas_log_lock);

atomic_t g_fault_mask = ATOMIC_INIT(0);

atomic64_t g_btemp_ts_ns = ATOMIC64_INIT(0);

atomic_t g_cached_ibat_ma = ATOMIC_INIT(0);

atomic_t g_cached_ibus_ma = ATOMIC_INIT(0);

atomic_t g_cached_pwr_mw = ATOMIC_INIT(0);

atomic_t g_is_dual_cell = ATOMIC_INIT(0);

atomic_t g_cached_charging = ATOMIC_INIT(0);

atomic_t g_psy_valid = ATOMIC_INIT(0);

atomic_t g_safe_bypass = ATOMIC_INIT(1);

atomic_t sm_stemp_latched = ATOMIC_INIT(0);

atomic_t sm_btemp_latched = ATOMIC_INIT(0);

atomic_t stat_calls = ATOMIC_INIT(0);

atomic_t stat_overrides = ATOMIC_INIT(0);

struct thermal_chan ch_shell;

struct thermal_chan ch_batt;

struct thermal_chan ch_ap;

u64 fas_last_tick_ns;

u64 fas_last_step_ns;       /* 上次改档时间（用于升流驻留防抖 min_dwell） */

u64 fas_ieq_freeze_until_ns;/* 主动降流 >=200mA 后冻结 ieq 学习 18s */

u64 fas_last_ieq_ns;        /* ieq 每 6s 最多慢修一次 */

u64 fas_last_dbg_ns;        /* debug_log 限速时间戳（每 6s 最多一条） */

int fas_last_delta;         /* 最近一次 FAS 步进量 (mA) */

int fas_last_hw_cap_ma;     /* 最近一次硬件上限 (mA) */

int fas_out_ma;             /* 当前输出电流 (mA, 800..12000) */

int fas_pre_dip_ma;         /* 记录因 hw_cap 瞬时回落被压低前的温控目标，用于低温区快速恢复 */

int fas_ieq_ma;             /* 三门控辨识的稳态热平衡电流 (mA) */

int fas_slope;              /* 当前主导温升斜率 (0.1°C/min) */

int fas_ext_heat;           /* enum ext_heat_t: 0/1/2 */

int fas_limit_reason;       /* enum limit_reason_t */

int g_unplug_ticks;         /* 连续非充电计数（防 SVOOC 握手切换 1 拍抖动） */

int g_bypass_clear_ticks;   /* 红线解除需连续稳定 3 周期防抖 */

bool g_had_hard_fault;      /* 标记是否经历过硬故障旁路（防止重置 fas_out_ma 后跳过 3 周期防抖） */

struct delayed_work psy_poll_dw;

DEFINE_MUTEX(psy_poll_mutex);

bool psy_poll_ready; /* protected by psy_poll_mutex */

atomic_t g_unloading = ATOMIC_INIT(0);

const struct kernel_param_ops reload_ops = { .set = reload_set };

const struct kernel_param_ops vp_ok_ops = { .get = vp_ok_get };

const struct kernel_param_ops status_ops = { .get = status_get };

const struct kernel_param_ops fas_diag_ops = { .get = fas_diag_get };

const struct kernel_param_ops fas_log_ops = { .get = fas_log_get };

const struct kernel_param_ops hw_raw_ops = { .get = hw_raw_get };

struct kprobe voocphy_kp = {
	.pre_handler = voocphy_pre,
};

struct kretprobe cgcl_krp = {
	.handler = cgcl_ret,
	.entry_handler = cgcl_entry,
	.data_size = sizeof(struct cgcl_ctx),
	.maxactive = 16,
};

struct kretprobe puc_krp = {
	.handler = puc_ret,
	.entry_handler = cgcl_entry,
	.data_size = sizeof(struct cgcl_ctx),
	.maxactive = 16,
};

bool tz_kp_ok;

bool vote_kp_ok;

struct kretprobe tz_krp = {
	.kp.symbol_name = "thermal_zone_get_temp",
	.handler = tz_ret,
	.entry_handler = tz_entry,
	.data_size = sizeof(struct tz_ctx),
	.maxactive = 32,
};

atomic_t g_votable_name_off = ATOMIC_INIT(-1);

bool shell_kp_ok;

struct kretprobe shell_krp = {
	.kp.symbol_name = "oplus_chg_v2:oplus_chglib_get_shell_temp",
	.handler = shell_temp_ret,
	.maxactive = 16,
};

bool cpa_power_kp_ok;

bool cpa_req_kp_ok;

struct kprobe cpa_power_kp = {
	.pre_handler = cpa_power_pre,
};

struct kprobe cpa_req_kp = {
	.pre_handler = cpa_req_pre,
};

struct kprobe vote_kp = {
	.symbol_name = "oplus_chg_v2:vote",
	.pre_handler = vote_pre,
};

