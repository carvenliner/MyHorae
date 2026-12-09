#include "svooc_tune.h"

bool vp_off_ok(int off)
{
	return off >= 0x40 && off <= 0x1000 && (off & 3) == 0;
}

void vp_oset_add(struct vp_oset *s, int off)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (s->offs[i] == off)
			return;
	if (s->n < VP_OSET_MAX)
		s->offs[s->n++] = off;
}

void vp_oset_merge(struct vp_oset *dst, const struct vp_oset *a, const struct vp_oset *b)
{
	struct vp_oset tmp;
	int i;

	tmp.n = 0;
	for (i = 0; i < a->n; i++)
		vp_oset_add(&tmp, a->offs[i]);
	for (i = 0; i < b->n; i++)
		vp_oset_add(&tmp, b->offs[i]);
	*dst = tmp;
}

bool vp_oset_has(const struct vp_oset *s, int off)
{
	int i;

	for (i = 0; i < s->n; i++)
		if (s->offs[i] == off)
			return true;
	return false;
}

int vp_fmt_arg_reg(const char *fmt, const char *key)
{
	const char *p = strstr(fmt, key);
	const char *q;
	int spec_idx = 0;

	if (!p)
		return -1;
	for (q = fmt; q < p; q++) {
		if (*q == '%') {
			if (q + 1 < p && q[1] == '%')
				q++;
			else
				spec_idx++;
		}
	}
	return 1 + spec_idx;
}

bool scan_voocphy_set_fastchg_current(unsigned long fn, struct voocphy_desc *vd)
{
	struct vp_scan_ws *ws;
	u32 base_mask = 1u << 0;
	int ninsns = 0, i, r;
	int e1_max = -1, e1_ap = -1, e1_temp = -1, e1_full = -1, e1_spec = -1;
	bool e1_has_full_str = false;
	struct vp_oset s_min = { .n = 0 };
	int e2_expect = -1, e2_spec = -1, expect_idx = 0;
	int final_spec = -1;
	bool e1_ok, ok = false;

	ws = kzalloc(sizeof(*ws), GFP_KERNEL);
	if (!ws)
		return false;

	if (!rd_u32_checked(fn, &ws->w[0]) || !a64_entry_ok(ws->w[0]))
		goto out;
	ninsns = 1;
	for (i = 1; i < VP_SCAN_MAX_INSNS; i++) {
		if (!rd_u32_checked(fn + (unsigned long)i * 4, &ws->w[i]))
			break;
		ninsns = i + 1;
		if (i >= 32 && (ws->w[i] == 0xD65F03C0u || ws->w[i] == 0xD65F0FFFu))
			break; /* ret / retab */
	}
	if (ninsns < 16)
		goto out;

	for (i = 0; i < ninsns && i < 32; i++) {
		if ((ws->w[i] & 0xFFE0FFE0u) == 0xAA0003E0u) {
			u32 rm = (ws->w[i] >> 16) & 0x1Fu;
			u32 rd = ws->w[i] & 0x1Fu;

			if (rd < 31 && rm < 31 && (base_mask & (1u << rm)))
				base_mask |= (1u << rd);
		}
	}

	/* Engine 1: printk 格式串语义反推 */
	for (r = 0; r < 31; r++)
		ws->ldr_off[r] = -1;

	for (i = 0; i < ninsns; i++) {
		u32 insn = ws->w[i];
		unsigned long pc = fn + (unsigned long)i * 4;

		if ((insn & 0x9F000000u) == 0x90000000u) {
			u32 rd = insn & 0x1Fu;

			if (rd < 31) {
				ws->adrp_pc[rd] = pc;
				ws->adrp_insn[rd] = insn;
				ws->str_addr[rd] = 0;
			}
		} else if ((insn & 0xFFC00000u) == 0x91000000u) {
			u32 rn = (insn >> 5) & 0x1Fu;
			u32 rd = insn & 0x1Fu;

			if (rd < 31 && rn < 31 && ws->adrp_insn[rn] != 0)
				ws->str_addr[rd] = decode_adrp_add(ws->adrp_pc[rn],
								   ws->adrp_insn[rn], insn);
		} else if ((insn & 0xFFC00000u) == 0xB9400000u) {
			u32 rn = (insn >> 5) & 0x1Fu;
			u32 rt = insn & 0x1Fu;
			int off = (int)(((insn >> 10) & 0xFFFu) * 4);

			if (rt < 31)
				ws->ldr_off[rt] = ((base_mask & (1u << rn)) && vp_off_ok(off)) ? off : -1;
		} else if ((insn & 0xFFE0FFE0u) == 0x2A0003E0u) {
			u32 rm = (insn >> 16) & 0x1Fu;
			u32 rd = insn & 0x1Fu;

			if (rd < 31 && rm < 31)
				ws->ldr_off[rd] = ws->ldr_off[rm];
		} else if ((insn & 0xFC000000u) == 0x94000000u) {
			if (kaddr_valid(ws->str_addr[0]) &&
			    rd_str(ws->fmt_buf, (const void *)ws->str_addr[0],
				   sizeof(ws->fmt_buf)) == 0) {
				if (strstr(ws->fmt_buf, "max_curr[") &&
				    strstr(ws->fmt_buf, "ap_curr[") &&
				    strstr(ws->fmt_buf, "temp_curr[")) {
					int rm = vp_fmt_arg_reg(ws->fmt_buf, "max_curr[");
					int ra = vp_fmt_arg_reg(ws->fmt_buf, "ap_curr[");
					int rt = vp_fmt_arg_reg(ws->fmt_buf, "temp_curr[");
					int rf = vp_fmt_arg_reg(ws->fmt_buf, "full_limit[");

					if (rm >= 1 && rm <= 7)
						e1_max = ws->ldr_off[rm];
					if (ra >= 1 && ra <= 7)
						e1_ap = ws->ldr_off[ra];
					if (rt >= 1 && rt <= 7)
						e1_temp = ws->ldr_off[rt];
					if (rf >= 1 && rf <= 7) {
						e1_has_full_str = true;
						e1_full = ws->ldr_off[rf];
					}
				} else if (strstr(ws->fmt_buf, "batt_spec_curr[")) {
					int rs = vp_fmt_arg_reg(ws->fmt_buf, "batt_spec_curr[");

					if (rs >= 1 && rs <= 7 && ws->ldr_off[rs] >= 0) {
						e1_spec = ws->ldr_off[rs];
					} else if (rs >= 1 && rs <= 7) {
						int k;

						for (k = i + 1; k < i + 5 && k < ninsns; k++) {
							if ((ws->w[k] & 0xFFC00000u) == 0xB9400000u) {
								u32 rn = (ws->w[k] >> 5) & 0x1Fu;
								u32 rt = ws->w[k] & 0x1Fu;
								int off = (int)(((ws->w[k] >> 10) & 0xFFFu) * 4);

								if ((base_mask & (1u << rn)) &&
								    (int)rt == rs && vp_off_ok(off)) {
									e1_spec = off;
									break;
								}
							}
						}
					}
				}
			}
			for (r = 0; r <= 7; r++) {
				ws->adrp_insn[r] = 0;
				ws->str_addr[r] = 0;
				ws->ldr_off[r] = -1;
			}
		}
	}

	/* Engine 2: 31 寄存器数据流 min() 汇聚演算 */
	for (i = 0; i < ninsns && i < 160; i++) {
		u32 insn = ws->w[i];

		if ((insn & 0xFFC00000u) == 0xB9400000u) {
			u32 rn = (insn >> 5) & 0x1Fu;
			u32 rt = insn & 0x1Fu;
			int off = (int)(((insn >> 10) & 0xFFFu) * 4);

			if (rt < 31) {
				ws->srcs[rt].n = 0;
				if ((base_mask & (1u << rn)) && vp_off_ok(off))
					vp_oset_add(&ws->srcs[rt], off);
			}
		} else if ((insn & 0xFFE0FFE0u) == 0x2A0003E0u) {
			u32 rm = (insn >> 16) & 0x1Fu;
			u32 rd = insn & 0x1Fu;

			if (rd < 31 && rm < 31)
				ws->srcs[rd] = ws->srcs[rm];
		} else if ((insn & 0xFFE00C00u) == 0x1A800000u) {
			u32 cond = (insn >> 12) & 0xFu;
			u32 rd = insn & 0x1Fu;
			u32 rn = (insn >> 5) & 0x1Fu;
			u32 rm = (insn >> 16) & 0x1Fu;

			if (rd < 31 && rn < 31 && rm < 31 && cond <= 0xDu)
				vp_oset_merge(&ws->srcs[rd], &ws->srcs[rn], &ws->srcs[rm]);
		} else if ((insn & 0xFFC00000u) == 0xB9000000u) {
			u32 rn = (insn >> 5) & 0x1Fu;
			u32 rt = insn & 0x1Fu;
			int off = (int)(((insn >> 10) & 0xFFFu) * 4);

			if (e2_expect < 0 && rt < 31 && (base_mask & (1u << rn)) &&
			    vp_off_ok(off) && ws->srcs[rt].n >= 3 &&
			    !vp_oset_has(&ws->srcs[rt], off)) {
				s_min = ws->srcs[rt];
				e2_expect = off;
				expect_idx = i;
				break;
			}
		}
	}

	if (e2_expect >= 0) {
		int k;

		for (k = expect_idx + 1; k < expect_idx + 32 && k + 1 < ninsns; k++) {
			if ((ws->w[k] & 0xFFC00000u) == 0xB9400000u &&
			    (ws->w[k + 1] & 0xFF000000u) == 0x34000000u) {
				u32 rn = (ws->w[k] >> 5) & 0x1Fu;
				u32 rt = ws->w[k] & 0x1Fu;
				int off = (int)(((ws->w[k] >> 10) & 0xFFFu) * 4);

				if ((base_mask & (1u << rn)) && (ws->w[k + 1] & 0x1Fu) == rt &&
				    vp_off_ok(off) && !vp_oset_has(&s_min, off) &&
				    off != e2_expect) {
					e2_spec = off;
					break;
				}
			}
		}
	}

	/* 双引擎交叉验证门禁（Fail-Closed） */
	e1_ok = vp_off_ok(e1_max) && vp_off_ok(e1_ap) && vp_off_ok(e1_temp) &&
		(!e1_has_full_str || vp_off_ok(e1_full));
	if (e1_spec >= 0 && e2_spec >= 0) {
		if (e1_spec != e2_spec)
			goto out;
		final_spec = e1_spec;
	} else if (e2_spec >= 0) {
		final_spec = e2_spec;
	} else if (e1_spec >= 0) {
		final_spec = e1_spec;
	}

	if (e1_ok && e2_expect >= 0 && final_spec >= 0) {
		if (!vp_oset_has(&s_min, e1_max) || !vp_oset_has(&s_min, e1_ap) ||
		    !vp_oset_has(&s_min, e1_temp))
			goto out;
		if (e1_has_full_str && !vp_oset_has(&s_min, e1_full))
			goto out;
		if (e1_max == e1_ap || e1_max == e1_temp || e1_ap == e1_temp ||
		    final_spec == e1_max || final_spec == e1_ap || final_spec == e1_temp ||
		    final_spec == e2_expect || e2_expect == e1_max || e2_expect == e1_ap ||
		    e2_expect == e1_temp)
			goto out;
		if (e1_full >= 0 && (e1_full == e1_max || e1_full == e1_ap || e1_full == e1_temp ||
				     e1_full == final_spec || e1_full == e2_expect))
			goto out;

		vd->fn_addr = fn;
		vd->off_max = e1_max;
		vd->off_ap = e1_ap;
		vd->off_full = e1_full;
		vd->off_temp = e1_temp;
		vd->off_expect = e2_expect;
		vd->off_spec = final_spec;
		ok = true;
	} else if (!e1_ok && e1_max < 0 && e2_expect >= 0 && e2_spec >= 0 &&
		   (s_min.n == 3 || s_min.n == 4)) {
		vd->fn_addr = fn;
		vd->off_max = s_min.offs[0];
		vd->off_ap = s_min.offs[1];
		vd->off_full = (s_min.n == 4) ? s_min.offs[2] : -1;
		vd->off_temp = (s_min.n == 4) ? s_min.offs[3] : s_min.offs[2];
		vd->off_expect = e2_expect;
		vd->off_spec = e2_spec;
		ok = true;
	}
out:
	kfree(ws);
	return ok;
}

