/* SPDX-License-Identifier: GPL-2.0 */
/* Auto-split from svooc_tune.c — mechanical, behavior-identical. */
#ifndef SVOOC_TUNE_H
#define SVOOC_TUNE_H

/* ---- includes ---- */
#include <linux/atomic.h>
#include <linux/irqflags.h>
#include <linux/stdarg.h>
#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/power_supply.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/thermal.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/workqueue.h>

/* ---- macros ---- */
#define KADDR_MIN 0xffff000000000000UL
#define KADDR_MAX ((unsigned long)-4095UL)
#define CGCL_ROW_SZ   0x14
#define CGCL_MAX_ROWS 16
#define MAX_CFG_STEPS 8
#define MAX_CURVE_PTS 24
#define VP_SCAN_MAX_INSNS 320
#define VP_OSET_MAX       10
#define FV_SANE_MIN_MV 4100
#define FV_SANE_MAX_MV 4500
#define FAULT_UNPLUG          BIT(0)
#define FAULT_SENSOR_MISSING  BIT(1)
#define FAULT_SENSOR_TIMEOUT  BIT(2)
#define FAULT_TEMP_COOLDOWN   BIT(3)
#define FAULT_AP_OVER_CEIL    BIT(4)
#define FAULT_STOP_SOC        BIT(5)
#define TEMP_WIN_SIZE 8
#define TEMP_WIN_MAX_GAP_NS 30000000000ULL /* 超过 30s 断档自动重置窗口防陈旧拼接 */
#define CPA_PROTO_PD   1
#define CPA_PROTO_PPS  2
#define CPA_PROTO_VOOC 3
#define CPA_PROTO_UFCS 4
#define MAX_TZ_RULES 16
#define TZ_NAME_MAX  24
/* FAS in-memory ring log: written in atomic context, read via fas_log module param. */
#define FAS_LOG_CAP  65536
#define FAS_LOG_LINE 512
#define TZ_MAP_LEN   384

/* ---- types ---- */
struct cgcl_bounds {
	bool ready;
	int num_rows;
	int min_level;
	int max_level;
	int safe_temp_max;
};

struct strat_desc {
	unsigned long gd_addr;
	int rows_off;
	int cur_lvl_off;
	int last_temp_off;
	struct cgcl_bounds bounds;
};

struct voocphy_desc {
	unsigned long fn_addr;
	int off_max;
	int off_ap;
	int off_full;
	int off_temp;
	int off_spec;
	int off_expect;
};

struct vp_oset {
	int n;
	int offs[VP_OSET_MAX];
};

struct vp_scan_ws {
	u32 w[VP_SCAN_MAX_INSNS];
	unsigned long adrp_pc[31];
	u32 adrp_insn[31];
	unsigned long str_addr[31];
	int ldr_off[31];
	struct vp_oset srcs[31];
	char fmt_buf[160];
};

struct tune_step {
	int temp_max; /* 0.1°C */
	int level;
};

struct tune_cfg {
	int n_steps;
	struct tune_step steps[MAX_CFG_STEPS];
	int probe_hold_s;   /* 稳态试探升档等待秒数 */
	int hyst_temp;      /* 回升滞回 (0.1°C) */
	int max_slope;      /* 升档允许的最大温升速率 (0.1°C/min) */
	int max_safe_temp;  /* 超过该目标壳温/温度自动退回原厂 (0.1°C) */
	int batt_max_temp;  /* 真实电池温度兜底红线 (0.1°C) */
	int cool_hyst;      /* 触顶后冷却回差：降温该幅度后才恢复接管 (0.1°C, 0=关闭) */
	int stop_soc;       /* 高电量退出接管阈值 (%, 100=不按电量退出) */
	int ctrl_mode;      /* 0 = 曲线直控, 1 = IPA/FAS 闭环平滑控温 */
	int target_temp;    /* 闭环稳态目标温度 (0.1°C, 默认 425 = 42.5°C) */
	int pid_profile;    /* 闭环阻尼档位: 0=温柔(Eco), 1=均衡(Balanced), 2=激进(Turbo) */
};

struct curve_pt {
	int temp; /* 0.1C */
	int ma;   /* mA */
	int hyst; /* 0.1C */
};

struct curve_tbl {
	int n_pts;
	struct curve_pt pts[MAX_CURVE_PTS];
};

enum puc_proto_kind {
	PUC_PROTO_NONE = 0,
	PUC_PROTO_PPS  = 1,
	PUC_PROTO_UFCS = 2,
};

struct thermal_chan {
	int hist[TEMP_WIN_SIZE];   /* 历史真实温度 (0.1°C) */
	u64 ts_ns[TEMP_WIN_SIZE];  /* 对应采样时间戳 (ns) */
	u64 last_ts_ns;
	u8  idx;
	u8  count;
	int slope_d10_per_min;     /* 温升斜率 (0.1°C/min) */
};

enum limit_reason_t {
	LIMIT_NONE = 0,
	LIMIT_SHELL_CTRL,  /* 壳温回路主导限流 */
	LIMIT_BATT_CTRL,   /* 电芯温度回路主导限流 */
	LIMIT_AP_GUARD,    /* AP 主板过热软护栏锁升 */
	LIMIT_EXT_HEAT,    /* 外部热源(游戏)或散热恶化锁升 */
	LIMIT_OEM_CV,      /* 高压恒压段交还原厂 CV 阶梯 */
	LIMIT_SAFE_BYPASS, /* 触及硬红线或传感器异常，全 Hook 旁路 */
};

enum ext_heat_t {
	EXT_HEAT_NONE = 0,
	EXT_HEAT_SOC  = 1, /* SoC 大型游戏等外部热源 */
	EXT_HEAT_ENV  = 2, /* 厚壳/被窝等散热恶化 */
};

struct cgcl_ctx {
	unsigned long cgcl;
	unsigned long out_ptr;
};

struct tz_ctx {
	struct thermal_zone_device *tz;
	int *temp;
};

/* 温区白名单规则：name 为 thermal_zone type，prio 为锁定优先级，
 * spoof=1 表示该温区可被 AP 封顶伪造，spoof=0 仅采样不伪造。 */
struct tz_rule {
	char name[TZ_NAME_MAX];
	int prio;
	bool spoof;
};

/* ---- extern globals ---- */
extern struct strat_desc g_cgcl;
extern struct strat_desc g_puc;
extern bool kp_ok;
extern bool puc_kp_ok;
extern struct voocphy_desc g_voocphy;
extern bool voocphy_kp_ok;
extern bool voocphy_registered;
extern atomic_t g_vp_canary;
extern struct tune_cfg g_active_cfg;
extern bool enable;
extern const struct kernel_param_ops enable_ops;
extern char cfg_steps[128];
extern int probe_hold_s;
extern int hyst_temp;
extern int max_slope;
extern int max_safe_temp;
extern int batt_max_temp;
extern int cool_hyst;
extern int stop_soc;
extern int ap_max_temp;
extern bool bypass_led_on;
extern bool bypass_smart_chg;
extern bool bypass_full_limit;
extern bool relax_cur_max;
extern int relax_step;
extern int relax_soc_max;
extern int relax_vmargin_mv;
extern int vbrake_floor_ma;
extern int vbrake_floor_pct;
extern int vbrake_p1;
extern int vbrake_p2;
extern int vbrake_p3;
extern int vbrake_p4;
extern int vbrake_soc_min;
extern bool ir_comp;
extern int ir_mohm;
extern bool vbrake_oem_yield;
extern atomic_t g_cap_peak_100;
extern int vfull_fallback_mv;
extern int hw_cap_max_a;
extern atomic_t g_ladder_cur_max;
extern atomic_t g_ladder_stock;
extern atomic_t g_ladder_ours;
extern atomic_t g_ladder_target;
extern atomic_t g_ladder_cap;
extern atomic_t g_ladder_full;
extern atomic_t g_ladder_tempc;
extern atomic_t g_ladder_specc;
extern atomic_t stat_ladder_raise;
extern atomic_t stat_ladder_restore;
extern atomic_t stat_vbrake;
extern atomic_t stat_oem_yield;
extern int ctrl_mode;
extern int target_temp;
extern int pid_profile;
extern int proto_mode;
extern bool debug_log;
extern char cfg_curve[384];
extern char cfg_puc_curve[384];
extern char cfg_ufcs_curve[384];
extern struct curve_tbl g_svooc_curve;
extern struct curve_tbl g_puc_curve;
extern struct curve_tbl g_ufcs_curve;
extern int vp_cur_idx;
extern int puc_cur_idx;
extern int sm_cur_idx;
extern int sm_last_temp;
extern u64 sm_last_temp_ts_ns;
extern bool sm_soc_latched;
extern u64 sm_hold_start_ns;
extern u64 sm_slope_ts_ns;
extern int sm_slope_temp;
extern int sm_last_slope;
extern bool sm_slope_ready;
extern int sm_last_out;
extern int g_pps_seen_max_ma;
extern int g_ufcs_seen_max_ma;
extern int g_puc_last_proto;
extern atomic_t g_puc_proto;
extern atomic_t g_cached_soc;
extern atomic_t g_cached_btemp;
extern atomic_t g_cached_vbat;
extern atomic_t g_cached_fv_max_mv;
extern atomic64_t g_fv_max_ts_ns;
extern atomic_t g_design_vfull_mv;
extern atomic64_t g_design_ts_ns;
extern atomic_t g_cliff_vbat_mv;
extern atomic_t stat_cliff;
extern atomic_t g_vbat_valid;
extern atomic64_t g_vbat_ts_ns;
extern atomic_t g_cached_shell_temp;
extern atomic64_t g_shell_ts_ns;
extern atomic_t g_cached_ap_temp;
extern atomic64_t g_ap_ts_ns;
extern atomic_t g_ap_tz_prio;
extern char cfg_tz_map[TZ_MAP_LEN];
extern struct tz_rule g_tz_rules[MAX_TZ_RULES];
extern int g_tz_rule_count;
extern int fas_ap_guard_delta;
extern int fas_ap_guard_abs;
extern int fas_ap_guard_slope;
extern int fas_cold_delta;
extern int fas_spoof_target_d10;
extern int fas_win_gap_s;
extern atomic_t g_fault_mask;
extern atomic64_t g_btemp_ts_ns;
extern atomic_t g_cached_ibat_ma;
extern atomic_t g_cached_ibus_ma;
extern atomic_t g_cached_pwr_mw;
extern atomic_t g_is_dual_cell;
extern atomic_t g_cached_charging;
extern atomic_t g_psy_valid;
extern atomic_t g_safe_bypass;
extern atomic_t sm_stemp_latched;
extern atomic_t sm_btemp_latched;
extern atomic_t stat_calls;
extern atomic_t stat_overrides;
extern struct thermal_chan ch_shell;
extern struct thermal_chan ch_batt;
extern struct thermal_chan ch_ap;
extern u64 fas_last_tick_ns;
extern u64 fas_last_step_ns;
extern u64 fas_ieq_freeze_until_ns;
extern u64 fas_last_ieq_ns;
extern u64 fas_last_dbg_ns;
extern int fas_last_delta;
extern int fas_last_hw_cap_ma;
extern int fas_out_ma;
extern int fas_pre_dip_ma;
extern int fas_ieq_ma;
extern int fas_slope;
extern int fas_ext_heat;
extern int fas_limit_reason;
extern int g_unplug_ticks;
extern int g_bypass_clear_ticks;
extern bool g_had_hard_fault;
extern struct delayed_work psy_poll_dw;
extern bool psy_poll_ready;
extern atomic_t g_unloading;
extern const struct kernel_param_ops reload_ops;
extern const struct kernel_param_ops vp_ok_ops;
extern const struct kernel_param_ops status_ops;
extern const struct kernel_param_ops fas_diag_ops;
extern const struct kernel_param_ops fas_log_ops;
extern const struct kernel_param_ops hw_raw_ops;
extern int fas_log_en;
extern char fas_log_buf[FAS_LOG_CAP];
extern size_t fas_log_len;
extern raw_spinlock_t fas_log_lock;
extern struct kprobe voocphy_kp;
extern struct kretprobe cgcl_krp;
extern struct kretprobe puc_krp;
extern bool tz_kp_ok;
extern bool vote_kp_ok;
extern struct kretprobe tz_krp;
extern atomic_t g_votable_name_off;
extern bool shell_kp_ok;
extern struct kretprobe shell_krp;
extern bool cpa_power_kp_ok;
extern bool cpa_req_kp_ok;
extern struct kprobe cpa_power_kp;
extern struct kprobe cpa_req_kp;
extern struct kprobe vote_kp;
extern raw_spinlock_t tune_lock_obj;
extern struct mutex psy_poll_mutex;

/* ---- function prototypes ---- */
int rd_mem(void *dst, const void *src, size_t n);
bool rd_u32_checked(unsigned long a, u32 *out);
bool rd_u64_checked(unsigned long a, unsigned long *out);
u32 rd_u32(unsigned long a);
int rd_str(char *dst, const void *src, size_t n);
int int_str(char *buf, int v);
bool a64_entry_ok(u32 insn);
unsigned long decode_adrp_add(unsigned long pc, u32 adrp, u32 add);
unsigned long find_strategy_desc(unsigned long reg_fn);
bool scan_strategy_get_data(unsigned long fn, struct strat_desc *sd, bool *uses_x1_out);
bool scan_puc_get_data(unsigned long fn, bool *uses_x1_out);
unsigned long lookup_sym_addr(const char * const *cands, int n);
int resolve_strategy_get_data(const char *anchor_sym, const char * const *direct_syms, int n_direct, struct strat_desc *sd, bool is_puc);
bool vp_off_ok(int off);
void vp_oset_add(struct vp_oset *s, int off);
void vp_oset_merge(struct vp_oset *dst, const struct vp_oset *a, const struct vp_oset *b);
bool vp_oset_has(const struct vp_oset *s, int off);
int vp_fmt_arg_reg(const char *fmt, const char *key);
bool scan_voocphy_set_fastchg_current(unsigned long fn, struct voocphy_desc *vd);
void detect_bounds_locked(unsigned long ptr, struct strat_desc *sd, int max_val);
int vcmp_cell_mv(int vbat_mv);
int get_vfull_mv(void);
int vfull_band_mv(int v_full, int pct_d10);
int hw_cap_ceiling_100(void);
int get_fresh_shell_temp(u64 now_ns);
void thermal_chan_reset(struct thermal_chan *ch);
void thermal_chan_push(struct thermal_chan *ch, int real_temp_d10, u64 now_ns);
void fas_reset_locked(void);
int calc_chan_delta_ma(int real_temp, int slope_min, int target_temp, int kp_down, int kp_up, int max_drop, int max_rise_warm, int max_rise_cold, bool cold_zone);
int fas_step_locked(u64 now_ns, int raw_stemp, int btemp, int cur_max_100, int hw_cap_100);
void fas_maybe_log_unlocked(const char *tag, u64 now_ns, int st, int bt, int out_ma, int ieq_ma, int delta, int hw_cap_ma, int sb, int ss, int sa, int ext, int limit, bool force_log);
void fas_log_str(const char *msg, int len);

/*
 * 不引用 vscnprintf / vsnprintf：零售 GKI 只稳定导出 scnprintf（其 CRC 已收录在
 * kmi/<ver>/Module.symvers 中），而 v* 系列在 6.12-kmi1 / kmi3 等档位拿不到权威
 * CRC，modpost 只能写成"无版本符号"，真机加载即 disagrees about version of symbol。
 * 因此格式化放在调用点用 scnprintf 完成，再交给 fas_log_str 加时间戳入环。
 *
 * 外层先判 fas_log_en：默认关闭时只花一次 READ_ONCE，不再做 512 字节格式化
 * （kprobe 上下文里每 tick 都格式化整行是纯浪费，且会多占一份栈）。
 */
#define fas_log_write(fmt, ...)                                          \
	do {                                                             \
		if (READ_ONCE(fas_log_en)) {                             \
			char __fas_line[FAS_LOG_LINE];                   \
			int __fas_n;                                     \
                                                                         \
			__fas_n = scnprintf(__fas_line, sizeof(__fas_line), \
					    fmt, ##__VA_ARGS__);         \
			fas_log_str(__fas_line, __fas_n);                \
		}                                                        \
	} while (0)
int fas_log_get(char *buf, const struct kernel_param *kp);
bool temp_cooldown_active(int stemp, int btemp);
void psy_poll_fn(struct work_struct *work);
int enable_set(const char *val, const struct kernel_param *kp);
int enable_get(char *buf, const struct kernel_param *kp);
int parse_steps_str(const char *s, struct tune_step *out, int max_n);
int parse_curve_str(const char *s, struct curve_tbl *out);
int parse_tz_map_str(const char *s, struct tz_rule *out, int max_n);
int __maybe_unused eval_curve_locked(const struct curve_tbl *ct, int temp, int *idx_io);
int reload_set(const char *val, const struct kernel_param *kp);
int vp_ok_get(char *buf, const struct kernel_param *kp);
int status_get(char *buf, const struct kernel_param *kp);
int fas_diag_get(char *buf, const struct kernel_param *kp);
int hw_raw_get(char *buf, const struct kernel_param *kp);
int cgcl_entry(struct kretprobe_instance *ri, struct pt_regs *regs);
int probe_eval_level_locked(u64 now_ns, int temp);
int probe_map_range(int lvl, int min_out, int max_out);
int strategy_ret_common(struct cgcl_ctx *ctx, struct pt_regs *regs, struct strat_desc *sd, bool is_puc);
int cgcl_ret(struct kretprobe_instance *ri, struct pt_regs *regs);
int puc_ret(struct kretprobe_instance *ri, struct pt_regs *regs);
int voocphy_pre(struct kprobe *p, struct pt_regs *regs);
int tz_entry(struct kretprobe_instance *ri, struct pt_regs *regs);
int tz_ret(struct kretprobe_instance *ri, struct pt_regs *regs);
bool proto_is_blocked(int mode, int ptype);
bool is_known_votable_name(const char *s);
bool get_votable_name(unsigned long votable_ptr, char *out, size_t out_sz);
bool is_curr_votable(const char *vname);
int vote_pre(struct kprobe *p, struct pt_regs *regs);
int shell_temp_ret(struct kretprobe_instance *ri, struct pt_regs *regs);
bool register_shell_kretprobe(void);
int cpa_power_pre(struct kprobe *p, struct pt_regs *regs);
int cpa_req_pre(struct kprobe *p, struct pt_regs *regs);
bool register_cands_kprobe(struct kprobe *kp, const char * const *cands, size_t n);
bool register_vote_kprobe(void);
void register_cpa_kprobes(void);
bool register_voocphy_kprobe(void);
void unregister_voocphy_kprobe(void);
int __init svooc_tune_init(void);
void __exit svooc_tune_exit(void);

/* ---- static inline helpers ---- */
static inline bool kaddr_valid(unsigned long p)
{
	return p >= KADDR_MIN && p < KADDR_MAX;
}

/*
 * 64 位有符号除法：AArch64 基线带 SDIV 指令，clang 对 s64 的 `/` 直接生成
 * 硬件除法，不产生任何外部符号；反之 lib/math/div64.c 的 div_s64 / div_u64
 * 是 extern 且未收录在 kmi/<ver>/Module.symvers 里（10 档全缺），一旦引用
 * 严格 modpost 会直接失败，宽松模式则会编出真机拒载的废件。
 * 除数为 0 时返回 0：调用点都已限定分母范围，这只是兜底。
 */
static inline s64 s64_div(s64 a, s64 b)
{
	return b ? a / b : 0;
}

static inline void tune_lock(unsigned long *flags)
{
	raw_spin_lock_irqsave(&tune_lock_obj, *flags);
}

static inline void tune_unlock(unsigned long flags)
{
	raw_spin_unlock_irqrestore(&tune_lock_obj, flags);
}

#endif /* SVOOC_TUNE_H */
