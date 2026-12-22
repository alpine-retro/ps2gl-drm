// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host-side implementations of the two memory helpers libgs needs.  They are
 * deliberately not named memcpy/memset so the libc versions stay untouched.
 */

#include <stddef.h>

void ps2_memcpy(void *dst, const void *src, size_t bytes)
{
	unsigned char *d = dst;
	const unsigned char *s = src;

	while (bytes--)
		*d++ = *s++;
}

void ps2_memset(void *dst, int value, size_t bytes)
{
	unsigned char *d = dst;

	while (bytes--)
		*d++ = (unsigned char)value;
}
