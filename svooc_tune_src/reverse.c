#include "svooc_tune.h"

bool a64_entry_ok(u32 insn)
{
	switch (insn) {
	case 0xD503233F: /* paciasp */
	case 0xD503237F: /* pacibsp */
	case 0xD503245F: /* bti c */
	case 0xD503249F: /* bti j */
	case 0xD50324DF: /* bti jc */
	case 0x910003FD: /* mov x29, sp */
		return true;
	default:
		break;
	}
	if ((insn & 0xFFC07FFFu) == 0xA9807BFDu) /* stp x29, x30, [sp, #-N]! */
		return true;
	if ((insn & 0xFF8003FFu) == 0xD10003FFu) /* sub sp, sp, #N */
		return true;
	return false;
}

unsigned long decode_adrp_add(unsigned long pc, u32 adrp, u32 add)
{
	long immhi = (long)((adrp >> 5) & 0x7FFFFu);
	long immlo = (long)((adrp >> 29) & 0x3u);
	long imm = (immhi << 2) | immlo;

	if (imm & (1L << 20))
		imm -= (1L << 21);
	imm <<= 12;
	return (pc & ~0xFFFUL) + (unsigned long)imm + (unsigned long)((add >> 10) & 0xFFFu);
}

unsigned long find_strategy_desc(unsigned long reg_fn)
{
	u32 w[12];
	int i;

	for (i = 0; i < 12; i++)
		w[i] = rd_u32(reg_fn + (unsigned long)i * 4);
	for (i = 0; i + 1 < 12; i++) {
		if ((w[i] & 0x9F000000u) != 0x90000000u)
			continue;
		if ((w[i + 1] & 0xFFC00000u) != 0x91000000u)
			continue;
		if ((w[i] & 0x1Fu) != (w[i + 1] & 0x1Fu))
			continue;
		if ((w[i] & 0x1Fu) != ((w[i + 1] >> 5) & 0x1Fu))
			continue;
		return decode_adrp_add(reg_fn + (unsigned long)i * 4, w[i], w[i + 1]);
	}
	return 0;
}

bool scan_strategy_get_data(unsigned long fn, struct strat_desc *sd, bool *uses_x1_out)
{
	u32 w[160];
	u32 base_mask = 1u << 0; /* x0 = strategy struct */
	int i;
	bool has_stride = false, uses_x1 = false;
	int rows_off = -1, lvl_off = -1, temp_off = -1;

	if (!a64_entry_ok(rd_u32(fn)))
		return false;

	for (i = 0; i < 160; i++)
		w[i] = rd_u32(fn + (unsigned long)i * 4);

	for (i = 0; i < 160; i++) {
		if (i < 32 &&
		    ((w[i] & 0xFFFFFFE0u) == 0xAA0103E0u || /* mov xN, x1 */
		     (w[i] & 0xFE00001Fu) == 0xB4000001u || /* cbz/cbnz x1, ... */
		     w[i] == 0xF100003Fu))                  /* cmp x1, #0 */
			uses_x1 = true;

		if ((w[i] & 0xFFE0FFE0u) == 0xAA0003E0u) {
			u32 rm = (w[i] >> 16) & 0x1Fu;
			u32 rd = w[i] & 0x1Fu;

			if (rd < 31 && rm < 31 && (base_mask & (1u << rm)))
				base_mask |= (1u << rd);
		}
		if ((w[i] & 0xFF800000u) == 0x52800000u &&
		    ((w[i] >> 5) & 0xFFFFu) == CGCL_ROW_SZ) {
			has_stride = true;
		}
		if (rows_off < 0 && (w[i] & 0xFFC00000u) == 0xF9400000u) {
			u32 rn = (w[i] >> 5) & 0x1Fu;
			int off = (int)(((w[i] >> 10) & 0xFFFu) * 8);

			if ((base_mask & (1u << rn)) && off >= 0x08 && off <= 0x30)
				rows_off = off;
		}
		if ((w[i] & 0xFFC00000u) == 0xB9400000u) {
			u32 rn = (w[i] >> 5) & 0x1Fu;
			int off = (int)(((w[i] >> 10) & 0xFFFu) * 4);

			if ((base_mask & (1u << rn)) && off >= 0x20 && off <= 0x48) {
				if (temp_off < 0)
					temp_off = off;
				else if (lvl_off < 0 && off != temp_off)
					lvl_off = off;
			}
		}
	}

	if (!has_stride || rows_off < 0 || temp_off < 0 || lvl_off < 0)
		return false;

	sd->rows_off = rows_off;
	sd->last_temp_off = temp_off;
	sd->cur_lvl_off = lvl_off;
	if (uses_x1_out)
		*uses_x1_out = uses_x1;
	return true;
}

bool scan_puc_get_data(unsigned long fn, bool *uses_x1_out)
{
	u32 w[160];
	int i;
	bool has_stride = false, has_tbl = false, uses_x1 = false;

	if (!rd_u32_checked(fn, &w[0]) || !a64_entry_ok(w[0]))
		return false;

	for (i = 1; i < 160; i++) {
		if (!rd_u32_checked(fn + (unsigned long)i * 4, &w[i]))
			return false;
	}

	for (i = 0; i < 160; i++) {
		if (i < 32 &&
		    ((w[i] & 0xFFFFFFE0u) == 0xAA0103E0u || /* mov xN, x1 */
		     (w[i] & 0xFE00001Fu) == 0xB4000001u || /* cbz/cbnz x1, ... */
		     w[i] == 0xF100003Fu))                  /* cmp x1, #0 */
			uses_x1 = true;

		if ((w[i] & 0xFF800000u) == 0x52800000u &&
		    ((w[i] >> 5) & 0xFFFFu) == CGCL_ROW_SZ) {
			has_stride = true;
		}
		if ((w[i] & 0xFFC00000u) == 0xF9400000u) {
			int off = (int)(((w[i] >> 10) & 0xFFFu) * 8);

			if (off >= 0x200 && off <= 0x450)
				has_tbl = true;
		}
	}
	if (uses_x1_out)
		*uses_x1_out = uses_x1;
	return has_stride && has_tbl;
}

unsigned long lookup_sym_addr(const char * const *cands, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		struct kprobe kp = { .symbol_name = cands[i] };

		if (register_kprobe(&kp) == 0) {
			unsigned long addr = (unsigned long)kp.addr;

			unregister_kprobe(&kp);
			if (kaddr_valid(addr) && !(addr & 3))
				return addr;
		}
	}
	return 0;
}

int resolve_strategy_get_data(const char *anchor_sym, const char * const *direct_syms,
				     int n_direct, struct strat_desc *sd, bool is_puc)
{
	struct kprobe anchor = { .symbol_name = anchor_sym };
	unsigned long reg_fn, desc;
	unsigned long best_cand = 0;
	int best_off = -1;
	struct strat_desc best_sd = *sd;
	int off;

	/* 优先按真实符号名直连，零反汇编误差（跨 5.15/6.1/6.6/6.12 通用） */
	if (direct_syms && n_direct > 0) {
		unsigned long direct = lookup_sym_addr(direct_syms, n_direct);

		if (direct) {
			struct strat_desc tmp = *sd;
			bool x1 = false;

			if ((is_puc ? scan_puc_get_data(direct, &x1)
				    : scan_strategy_get_data(direct, &tmp, &x1)) && x1) {
				*sd = tmp;
				sd->gd_addr = direct;
				pr_info("svooc_tune: %s direct get_data=%px (rows=%#x t=%#x lvl=%#x x1=1)\n",
					anchor_sym, (void *)direct,
					sd->rows_off, sd->last_temp_off, sd->cur_lvl_off);
				return 0;
			}
		}
	}

	/* 无符号机型兜底：严格要求双参数 x1 校验通过，否则拒绝注册（fail-closed） */
	if (register_kprobe(&anchor))
		return -ENOENT;
	reg_fn = (unsigned long)anchor.addr;
	unregister_kprobe(&anchor);

	if (!kaddr_valid(reg_fn) || (reg_fn & 3))
		return -EINVAL;

	desc = find_strategy_desc(reg_fn);
	if (!kaddr_valid(desc) || (desc & 7))
		return -EINVAL;

	for (off = 0x10; off <= 0x70; off += 8) {
		unsigned long cand = 0;
		struct strat_desc tmp = *sd;
		bool x1 = false;

		if (!rd_u64_checked(desc + (unsigned long)off, &cand) ||
		    !kaddr_valid(cand) || (cand & 3))
			continue;
		if (is_puc) {
			if (scan_puc_get_data(cand, &x1) && x1) {
				best_cand = cand;
				best_off = off;
			}
		} else if (scan_strategy_get_data(cand, &tmp, &x1) && x1) {
			best_cand = cand;
			best_off = off;
			best_sd = tmp;
		}
	}

	if (best_cand) {
		*sd = best_sd;
		sd->gd_addr = best_cand;
		pr_info("svooc_tune: %s get_data=%px (desc+%#x rows=%#x t=%#x lvl=%#x x1=1)\n",
			anchor_sym, (void *)best_cand, best_off,
			sd->rows_off, sd->last_temp_off, sd->cur_lvl_off);
		return 0;
	}
	return -ENOENT;
}

void detect_bounds_locked(unsigned long ptr, struct strat_desc *sd, int max_val)
{
	unsigned long rows_ptr = 0;
	s32 row[5];
	int i, min_l = 0x7fffffff, max_l = -1, max_t = -1;

	if (sd->bounds.ready || sd->rows_off < 0 || !kaddr_valid(ptr) || (ptr & 7))
		return;

	if (!rd_u64_checked(ptr + (unsigned long)sd->rows_off, &rows_ptr) ||
	    !kaddr_valid(rows_ptr) || (rows_ptr & 3))
		return;

	for (i = 0; i < CGCL_MAX_ROWS; i++) {
		if (rd_mem(row, (const void *)(rows_ptr + (unsigned long)i * CGCL_ROW_SZ),
			   CGCL_ROW_SZ) != 0)
			break;
		if (row[0] < -400 || row[0] > 700 ||
		    row[1] <= row[0] || row[1] > 750 ||
		    row[2] <= 0 || row[2] > max_val ||
		    row[3] < 0 || row[3] >= CGCL_MAX_ROWS ||
		    row[4] < 0 || row[4] >= CGCL_MAX_ROWS) {
			break;
		}
		if (row[2] < min_l)
			min_l = row[2];
		if (row[2] > max_l)
			max_l = row[2];
		if (row[1] > max_t)
			max_t = row[1];
		if (row[3] == i && i > 0) {
			i++;
			break;
		}
	}

	if (i < 2 || min_l > max_l || max_t < 350)
		return;

	sd->bounds.num_rows = i;
	sd->bounds.min_level = min_l;
	sd->bounds.max_level = max_l;
	sd->bounds.safe_temp_max = max_t;
	sd->bounds.ready = true;
	pr_info("svooc_tune: bounds detected rows=%d level=[%d..%d] safe_temp_max=%d\n",
		i, min_l, max_l, max_t);
}

