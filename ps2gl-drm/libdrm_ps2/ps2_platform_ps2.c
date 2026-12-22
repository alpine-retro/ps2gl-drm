// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * PS2 platform layer for freestanding R5900 user space.
 *
 * The kernel ABI is o32.  The 5th and 6th syscall arguments go on the user
 * stack, which is the detail that costs most people an afternoon: putting
 * them in $a4/$a5 makes mmap2 read fd = 0 and offset = 0.
 */

#include <stddef.h>
#include <stdint.h>

#include "ps2gl_drm/ps2_platform.h"

#define PS2_SYS_read		4003
#define PS2_SYS_write		4004
#define PS2_SYS_open		4005
#define PS2_SYS_close		4006
#define PS2_SYS_ioctl		4054
#define PS2_SYS_munmap		4091
#define PS2_SYS_mmap2		4210

static long ps2_syscall_decode(long result, long error)
{
	/*
	 * Linux/MIPS o32 reports failures in $a3 (non-zero) with a positive
	 * errno in $2, not with a negative $2.  Everything else in this file
	 * expects the usual -errno, so convert here, once.
	 */
	return error ? -result : result;
}

static long ps2_sys3(long n, long a, long b, long c)
{
	register long r2 asm("$2") = n;
	register long r4 asm("$4") = a;
	register long r5 asm("$5") = b;
	register long r6 asm("$6") = c;
	register long r7 asm("$7");

	asm volatile("syscall"
		     : "+r"(r2), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
		     :
		     : "v1", "t0", "t1", "t2", "t3", "t4", "t5", "t6",
		       "t7", "t8", "t9", "memory");
	return ps2_syscall_decode(r2, r7);
}

static long __attribute__((unused))
ps2_sys5(long n, long a, long b, long c, long d, long e)
{
	register long r2 asm("$2") = n;
	register long r4 asm("$4") = a;
	register long r5 asm("$5") = b;
	register long r6 asm("$6") = c;
	register long r7 asm("$7") = d;
	register long r8 asm("$8") = e;

	asm volatile(".set push\n\t.set noreorder\n\t"
		     "addiu $sp,$sp,-24\n\tnop\n\t"
		     "sw $8,16($sp)\n\tnop\n\t"
		     "syscall\n\tnop\n\t"
		     "addiu $sp,$sp,24\n\tnop\n\t"
		     ".set pop\n\t"
		     : "+r"(r2), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7), "+r"(r8)
		     :
		     : "t2", "t3", "t4", "t5", "t6", "t7", "t8", "t9",
		       "memory");
	return ps2_syscall_decode(r2, r7);
}

static long ps2_sys6(long n, long a, long b, long c, long d, long e, long f)
{
	register long r2 asm("$2") = n;
	register long r4 asm("$4") = a;
	register long r5 asm("$5") = b;
	register long r6 asm("$6") = c;
	register long r7 asm("$7") = d;
	register long r8 asm("$8") = e;
	register long r9 asm("$9") = f;

	asm volatile(".set push\n\t.set noreorder\n\t"
		     "addiu $sp,$sp,-24\n\tnop\n\t"
		     "sw $8,16($sp)\n\t"
		     "sw $9,20($sp)\n\tnop\n\t"
		     "syscall\n\tnop\n\t"
		     "addiu $sp,$sp,24\n\tnop\n\t"
		     ".set pop\n\t"
		     : "+r"(r2), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7), "+r"(r8),
		       "+r"(r9)
		     :
		     : "t2", "t3", "t4", "t5", "t6", "t7", "t8", "t9",
		       "memory");
	return ps2_syscall_decode(r2, r7);
}

int ps2_os_errno;

static long ps2_syscall_result(long result)
{
	/* ps2_sys3/5/6 already normalised errors to -errno. */
	return result;
}

int ps2_os_open(const char *path, int flags, int mode)
{
	return (int)ps2_syscall_result(ps2_sys3(PS2_SYS_open, (long)path,
					      flags, mode));
}

int ps2_os_close(int fd)
{
	return (int)ps2_syscall_result(ps2_sys3(PS2_SYS_close, fd, 0, 0));
}

long ps2_os_ioctl(int fd, unsigned long request, void *arg)
{
	long result = ps2_sys3(PS2_SYS_ioctl, fd, request, (long)arg);

	if (result < 0)
		ps2_os_errno = (int)-result;
	return ps2_syscall_result(result);
}

void *ps2_os_mmap(uintptr_t addr, size_t length, int prot, int flags, int fd,
		  size_t offset)
{
	long result = ps2_sys6(PS2_SYS_mmap2, (long)addr, (long)length, prot,
			       flags, fd, (long)(offset >> 12));

	if (result < 0) {
		ps2_os_errno = (int)-result;
		return NULL;
	}
	return (void *)result;
}

int ps2_os_munmap(void *addr, size_t length)
{
	return (int)ps2_syscall_result(ps2_sys3(PS2_SYS_munmap, (long)addr,
						(long)length, 0));
}

long ps2_os_write(int fd, const void *buf, size_t length)
{
	return ps2_syscall_result(ps2_sys3(PS2_SYS_write, fd, (long)buf,
					  (long)length));
}

void ps2_memcpy(void *dst, const void *src, size_t bytes)
{
	unsigned char *d = dst;
	const unsigned char *s = src;

	while (bytes--)
		*d++ = *s++;
}

void *memcpy(void *dst, const void *src, size_t bytes)
{
	ps2_memcpy(dst, src, bytes);
	return dst;
}

void ps2_memset(void *dst, int value, size_t bytes)
{
	unsigned char *d = dst;

	while (bytes--)
		*d++ = (unsigned char)value;
}

void *memset(void *dst, int value, size_t bytes)
{
	ps2_memset(dst, value, bytes);
	return dst;
}

void *memmove(void *dst, const void *src, size_t bytes)
{
	unsigned char *d = dst;
	const unsigned char *s = src;

	if (d < s) {
		while (bytes--)
			*d++ = *s++;
	} else {
		d += bytes;
		s += bytes;
		while (bytes--)
			*--d = *--s;
	}
	return dst;
}
