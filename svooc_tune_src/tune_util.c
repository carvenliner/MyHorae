#include "svooc_tune.h"

int rd_mem(void *dst, const void *src, size_t n)
{
	if (!src || !kaddr_valid((unsigned long)src))
		return -EFAULT;
	return copy_from_kernel_nofault(dst, src, n);
}

bool rd_u32_checked(unsigned long a, u32 *out)
{
	u32 v = 0;

	if (rd_mem(&v, (const void *)a, sizeof(v)) != 0)
		return false;
	*out = v;
	return true;
}

bool rd_u64_checked(unsigned long a, unsigned long *out)
{
	unsigned long v = 0;

	if (rd_mem(&v, (const void *)a, sizeof(v)) != 0)
		return false;
	*out = v;
	return true;
}

u32 rd_u32(unsigned long a)
{
	u32 v = 0;

	rd_mem(&v, (const void *)a, 4);
	return v;
}

int rd_str(char *dst, const void *src, size_t n)
{
	size_t i;

	if (!dst || !n || !src || !kaddr_valid((unsigned long)src))
		return -EFAULT;
	for (i = 0; i < n - 1; i++) {
		char c = 0;

		if (copy_from_kernel_nofault(&c, (const char *)src + i, 1) != 0) {
			dst[0] = '\0';
			return -EFAULT;
		}
		dst[i] = c;
		if (c == '\0')
			return 0;
	}
	dst[n - 1] = '\0';
	return 0;
}

int int_str(char *buf, int v)
{
	char rev[12];
	unsigned int u;
	int n = 0, r = 0, i;

	if (v < 0) {
		buf[n++] = '-';
		u = 0U - (unsigned int)v;
	} else {
		u = (unsigned int)v;
	}
	if (u == 0U) {
		buf[n++] = '0';
		return n;
	}
	while (u > 0U) {
		rev[r++] = '0' + (u % 10U);
		u /= 10U;
	}
	for (i = r - 1; i >= 0; i--)
		buf[n++] = rev[i];
	return n;
}

