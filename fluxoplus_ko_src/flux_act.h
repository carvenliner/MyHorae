/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _FLUX_ACT_H
#define _FLUX_ACT_H

#include <linux/atomic.h>
#include <linux/cred.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/power_supply.h>
#include <linux/sched.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/thermal.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/workqueue.h>

#ifdef SVOOC_HOST_TEST
#define ACT_TESTABLE
#else
#define ACT_TESTABLE static
#endif

#ifdef CONFIG_CFI_CLANG
#define SVOOC_CROSS_MOD_NOCFI __nocfi
#else
#define SVOOC_CROSS_MOD_NOCFI
#endif

#ifndef SVOOC_BUILD_STAMP
#define SVOOC_BUILD_STAMP dev
#endif
#define _SVOOC_STR(x)         #x
#define SVOOC_STR(x)          _SVOOC_STR(x)
#define SVOOC_BUILD_STAMP_STR SVOOC_STR(SVOOC_BUILD_STAMP)
#define SVOOC_DIAG_ABI        2

#define KADDR_MIN             0xffff000000000000UL
#define ACT_WDOG_TIMEOUT_NS   (6ULL * 1000000000ULL)
#define ACT_HV_STEP_NS        (250ULL * 1000000ULL)
#define SOFT_FCL_MIN_NS       (400ULL * 1000000ULL)
#define TAS_WARMUP_NS         (5ULL * 1000000000ULL)
#define ACT_LOG_RING_SZ       4096

#define TEMP_INVALID          (-9999)
#define COLD_BYPASS_MIN_D10   1
#define COLD_BYPASS_MAX_D10   150
#define WFV_MASK_WARM         1
#define WFV_MASK_COLD         2
#define WFV_MASK_ALL          (WFV_MASK_WARM | WFV_MASK_COLD)
#define AP_OVER_CEIL_BYPASS   1

#define FAULT_TEMP_COOLDOWN   BIT(0)
#define FAULT_AP_OVER_CEIL    BIT(1)
#define FAULT_STOP_SOC        BIT(2)

#define PUC_PROTO_NONE        0
#define PUC_PROTO_UFCS        1
#define PUC_PROTO_PPS         2

#define MAX_VOTE_RULES        64
#define MAX_TZ_RULES          16
#define TZ_ABI_TYPE_OFF       4
#define TZ_ABI_TYPE_LEN       20

/* 通用投票规则操作码（由闭源用户态 fluxd 下发，内核零业务硬编码） */
#define VR_OP_CLEAR           0
#define VR_OP_TRACK           1
#define VR_OP_OBS_HW          2
#define VR_OP_OBS_SOC         3
#define VR_OP_OBS_FCL         4
#define VR_OP_PROTO_GATE      5

/* 投票规则安全护栏位掩码 */
#define VRF_SOFT_EXIT_KEEP    BIT(0)
#define VRF_NEED_WARM_BATT    BIT(1)
#define VRF_NEED_VCEIL        BIT(2)
#define VRF_NEED_RELAX        BIT(3)
#define VRF_SHADOW            BIT(4)
#define VRF_PPS               BIT(5)
#define VRF_LED               BIT(6)
#define VRF_SMART             BIT(7)
#define VRF_COLD_ONLY         BIT(8)
#define VRF_NEED_SHELL_SAFE   BIT(9)
#define VRF_THIRD_IBAT        BIT(10)

/* 温区规则类型 */
#define TZ_KIND_NONE          0
#define TZ_KIND_AP            1
#define TZ_KIND_SHELL         2

/* 由用户态一次性下发的结构体纯数字偏移表（内核零反汇编扫描） */
struct act_offsets {
	int off_max, off_ap, off_full, off_temp, off_spec, off_expect;
	int off_pcc_en, off_pcc;
	int off_curv_ptr, off_curv_idx, off_batt_volt, off_temp_reg, off_full_v1;
	int full_v_max_reg;
	int off_txbuff, off_ask_cmd, off_adapter_type, off_adjust_curr;
	bool has_cur_def;
	int uf_err_off, uf_ready_rn, uf_ready_imm, uf_online_rn, uf_online_off, uf_exit_imm;
	int cg_rows, cg_lvl, cg_tmp;
	int puc_rows, puc_lvl, puc_tmp, puc_crv;
	int puc2_rows, puc2_lvl, puc2_tmp, puc2_crv;
};

struct act_vote_rule {
	char vname[28];
	char cname[28];
	u8   op;
	u16  flags;
	bool orig_known;
	bool orig_en;
	int  orig_val;
	bool suppressed;
	int  applied_val;
	u32  pre_seq;
};

struct act_tz_rule {
	char prefix[TZ_ABI_TYPE_LEN];
	u8   kind;
	u8   prio;
};

struct act_strat_slot {
	unsigned long gd_addr;
	int min_ma;
	int max_ma;
	bool ready;
};

/* 全局核心配置与 L0 物理安全红线 */
extern bool g_enable;
extern bool g_debug;
extern bool g_tas_log_en;
extern bool g_chg_v1;
extern bool g_adsp_v1_cfg;
extern bool g_soft_pause;
extern bool g_relax_cur_max;
extern bool g_bypass_led;
extern bool g_bypass_smart;
extern int  g_bypass_wfv;
extern int  g_proto_mode;
extern int  g_max_safe_temp;
extern int  g_batt_max_temp;
extern int  g_ap_max_temp;
extern int  g_stop_soc;
extern int  g_max_pwr_w;
extern int  g_hw_cap_max_a;
extern int  g_dual_cell_cfg;
extern int  g_ctrl_mode;
extern int  g_target_temp;
extern int  g_pid_prof;
extern int  g_use_shell_ctrl;
extern int  g_ext_guard;
extern int  g_cool_hyst;
extern int  g_full_soc;

/* 用户态喂狗与执行器遥测镜像 */
extern atomic_t   g_usr_target_ma;
extern atomic_t   g_usr_hb_seq;
extern atomic64_t g_usr_hb_ts_ns;
extern atomic_t   g_usr_st_clamp_mc;
extern atomic_t   g_usr_st_min_mc;
extern atomic_t   g_usr_ap_clamp_mc;
extern atomic_t   g_usr_soft_exit;
extern atomic_t   g_usr_se_pct;
extern atomic_t   g_usr_ext_heat;
extern atomic_t   g_usr_lim_reason;
extern atomic_t   g_usr_ieq_ma;
extern atomic_t   g_usr_slope;
extern atomic_t   g_usr_osc_lvl;
extern atomic_t   g_usr_osc_pk;
extern atomic_t   g_usr_osc_tr;
extern atomic_t   g_usr_osc_md;
extern atomic_t   g_usr_wup_s;
extern atomic_t   g_usr_fcl_rescue_ma;
extern atomic_t   g_usr_vp_fcl_100;
extern atomic_t   g_usr_t_ibat_lo;
extern atomic_t   g_usr_t_ibat_hi;
extern atomic_t   g_usr_req_action;

/* 实时硬件观测状态 */
extern atomic_t   g_safe_bypass;
extern atomic_t   g_unloading;
extern atomic_t   g_fault_mask;
extern atomic_t   g_psy_valid;
extern atomic_t   g_cached_charging;
extern atomic_t   g_cached_soc;
extern atomic_t   g_cached_btemp;
extern atomic_t   g_cached_vbat;
extern atomic_t   g_vbat_valid;
extern atomic_t   g_cached_ibat_ma;
extern atomic_t   g_cached_ibat_dischg;
extern atomic_t   g_cached_vbus_mv;
extern atomic_t   g_cached_ibus_ma;
extern atomic_t   g_cached_pwr_mw;
extern atomic_t   g_cached_fv_max_mv;
extern atomic_t   g_design_vfull_mv;
extern atomic_t   g_is_dual_cell;
extern atomic_t   g_cached_shell_temp;
extern atomic64_t g_shell_ts_ns;
extern atomic64_t g_btemp_ts_ns;
extern atomic_t   g_cached_ap_temp;
extern atomic64_t g_ap_ts_ns;
extern atomic64_t g_ap_tz_ptr;
extern atomic_t   g_ap_tz_prio;
extern atomic_t   g_ap_tz_spoof;
extern atomic_t   g_cached_tfg_temp;
extern atomic_t   g_tfg_derate_act;
extern atomic_t   g_cached_v1time_mv;
extern atomic_t   g_cached_vntime_mv;
extern atomic_t   g_cached_vcut_mv;
extern atomic64_t g_vcut_ts_ns;
extern atomic_t   g_soft_full_100;
extern atomic_t   g_soft_full_dv_100;
extern atomic_t   g_reff_mohm;
extern atomic_t   g_fcl_hit_seq;
extern atomic_t   g_fcl_norm_sw_mv;
extern atomic_t   g_fcl_i2_streak;
extern atomic64_t g_soft_full_last_ns;
extern atomic_t   g_ladder_cur_max;
extern atomic_t   g_ladder_stock;
extern atomic_t   g_ladder_ours;
extern atomic_t   g_ladder_target;
extern atomic_t   g_ladder_cap;
extern atomic_t   g_ladder_full;
extern atomic_t   g_ladder_tempc;
extern atomic_t   g_ladder_specc;
extern atomic_t   g_ladder_pcc_en;
extern atomic_t   g_ladder_pcc;
extern atomic_t   g_puc_proto;
extern atomic_t   g_ufcs_hw_cap_ma;
extern atomic_t   g_ufcs_soc_cap_ma;
extern atomic_t   g_ufcs_fcl_cap_ma;
extern atomic_t   g_ufcs_tas_ma;
extern atomic_t   g_ufcs_oem_step_ma;
extern atomic_t   g_cached_tail_ma;
extern atomic_t   g_fcl_warm_poisoned;
extern atomic_t   g_vp_init_sent;
extern atomic_t   g_act_out_ma;
extern atomic_t   g_act_vguard;
extern atomic_t   g_vp_canary;
extern atomic_t   g_fv_canary;
extern atomic_t   g_sm_stemp_latched;
extern atomic_t   g_sm_btemp_latched;
extern atomic_t   g_sm_soc_latched;

/* 统计计数 */
extern atomic_t stat_calls;
extern atomic_t stat_overrides;
extern atomic_t stat_vbrake;
extern atomic_t stat_tz_spoof;
extern atomic_t stat_fv_ov;
extern atomic_t stat_fcl_sw_align;
extern atomic_t stat_fcl_i2_filt;
extern atomic_t stat_tfg_derate;
extern atomic_t stat_rehandshake;
extern atomic_t stat_pdo_rec;
extern atomic_t stat_vp_lift;
extern atomic_t stat_vp_rb;
extern atomic_t stat_adsp_calls;
extern atomic_t stat_adsp_cool_ov;
extern atomic_t g_adsp_bcc_orig_100;
extern atomic_t g_adsp_bcc_out_100;
extern atomic_t g_adsp_cool_orig;

extern struct act_offsets g_off;
extern struct act_strat_slot g_cgcl, g_puc, g_puc2;
extern bool g_probes_attached;
extern bool g_kp_cgcl_ok, g_kp_puc_ok, g_kp_puc2_ok, g_kp_vp_ok;
extern bool g_kp_vol_ok, g_kp_fcl_ok, g_kp_gauge_fcl_ok, g_kp_tz_ok, g_kp_shell_ok;
extern bool g_kp_tfg_ok, g_kp_vote_ok, g_kp_cpa_ok, g_kp_adsp_bcc_ok, g_kp_adsp_cool_ok;
extern bool g_kp_ufcs_pdo_ok, g_kp_adsp_ufcs_ok, g_kp_vp_tx_ok;
extern unsigned long g_vp_fn_addr, g_vol_fn_addr, g_fcl_fn_addr, g_adsp_ufcs_fn_addr;
extern char g_ap_tz_name[TZ_ABI_TYPE_LEN];
extern raw_spinlock_t g_act_lock;

#define sv_dbg_info(fmt, ...) do { if (READ_ONCE(g_debug)) pr_info(fmt, ##__VA_ARGS__); } while (0)

static inline bool kaddr_valid(unsigned long a)
{
	return a >= KADDR_MIN && a != ~0UL;
}

static inline bool temp_d10_valid(int t)
{
	return t > -400 && t < 1200;
}

/*
 * 零外部符号内联字符串辅助函数：
 * 避开 6.1/6.12 CONFIG_FORTIFY_SOURCE 展开的 fortify_panic/__fortify_panic/strnlen
 * 以及 KMI 快照中未导出的 strchr/strlen/strncmp，保证全 11 档零未定义符号。
 */
static inline const char *act_strchr(const char *s, int c)
{
	char ch = (char)c;

	while (*s) {
		if (*s == ch)
			return s;
		s++;
	}
	return ch == '\0' ? s : NULL;
}

static inline size_t act_strlen(const char *s)
{
	size_t n = 0;

	while (s[n])
		n++;
	return n;
}

static inline int act_strncmp(const char *a, const char *b, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		unsigned char ca = (unsigned char)a[i];
		unsigned char cb = (unsigned char)b[i];

		if (ca != cb)
			return (int)ca - (int)cb;
		if (ca == '\0')
			return 0;
	}
	return 0;
}

static inline void act_copy_bytes(char *dst, const char *src, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		dst[i] = src[i];
}

static inline bool a64_callee_reg(int rn)
{
	return rn >= 19 && rn <= 28;
}

/* flux_guard.c */
int  rd_mem(void *dst, const void *src, size_t n);
bool rd_u32_checked(unsigned long a, u32 *out);
bool rd_u64_checked(unsigned long a, unsigned long *out);
int  rd_str(char *dst, const void *src, size_t n);
bool a64_entry_ok(u32 insn);
unsigned long lookup_sym_addr(const char *const *cands, int n);
void act_log_str(const char *msg, int len);
void act_update_reff(int vbat_mv, int ibat_ma);
int  tas_log_get(char *buf, const struct kernel_param *kp);
bool act_wdog_alive(u64 now_ns);
void act_feed_wdog(int target_ma, int hb_seq, u64 now_ns);
void act_clear_wdog(void);
void act_reset_session(bool unplug);
int  act_get_fresh_shell_temp(u64 now_ns);
int  act_get_vfull_mv(void);
int  act_get_vcut_mv(u64 now_ns);
int  act_hw_cap_ceil_100(void);
int  act_tfg_derate_cap_100(u64 now_ns, int cap_100);
bool act_temp_cooldown_active(int stemp, int btemp);
int  act_soft_fcl_update(u64 now_ns, int vbat_mv, int cur_100, int hw_cap_100, int v_ref_mv);
int  act_eval_target_ma(u64 now_ns, int hw_cap_ma, int full_lim_ma, int orig_max_ma,
			int vbat_mv, bool allow_boost, bool *passthrough_out);
bool act_apply_offset_kv(const char *key, int iv);

/* flux_vote.c */
void flux_vote_clear_rules(void);
bool flux_vote_add_rule(const char *spec);
void flux_vote_set_special(const char *kind, const char *spec);
void flux_vote_resolve_syms(void);
void flux_vote_reconcile(bool allow_active);
void flux_vote_restore_all(bool reset_orig);
void flux_vote_replug_hold(bool hold);
int  flux_cpa_trigger_rehandshake(int ptype);
void flux_vote_probes_attach(void);
void flux_vote_probes_detach(void);

/* flux_patch.c */
bool vp_is_inflight(void);
void reset_vp_inflight(void);
bool fv_is_inflight(void);
void reset_fv_inflight(void);
void puc_vbat_guard_restore(void);
void flux_patch_session_reset(void);
void flux_patch_resolve_all(void);
void flux_patch_probes_attach(void);
void flux_patch_attach_deferred(void);
void flux_patch_probes_detach(void);

/* flux_therm.c */
void flux_therm_clear_rules(void);
bool flux_therm_add_rule(const char *spec);
void flux_therm_set_exempt(const char *comm);
void flux_therm_reset_ap(void);
void flux_therm_probes_attach(void);
void flux_therm_probes_detach(void);

/* flux_main.c */
void flux_probes_attach(void);
void flux_probes_detach(void);
void flux_schedule_poll(unsigned long delay_ms);
int  cfg_set(const char *val, const struct kernel_param *kp);
int  cfg_get(char *buf, const struct kernel_param *kp);
int  diag_get(char *buf, const struct kernel_param *kp);
int  enable_set(const char *val, const struct kernel_param *kp);
int  enable_get(char *buf, const struct kernel_param *kp);

#endif /* _FLUX_ACT_H */
