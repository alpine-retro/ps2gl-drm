// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Hosted Linux platform layer: used for cross builds and for the packet
 * tests, which run on the build machine and never open a DRM device.
 */

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "ps2gl_drm/ps2_platform.h"

int ps2_os_errno;

int ps2_os_open(const char *path, int flags, int mode)
{
	int fd = open(path, flags, mode);

	return fd < 0 ? -errno : fd;
}

int ps2_os_close(int fd)
{
	return close(fd) < 0 ? -errno : 0;
}

long ps2_os_ioctl(int fd, unsigned long request, void *arg)
{
	if (ioctl(fd, request, arg) < 0)
		return -errno;
	return 0;
}

void *ps2_os_mmap(uintptr_t addr, size_t length, int prot, int flags, int fd,
	    size_t offset)
{
	void *p = mmap((void *)addr, length, prot, flags, fd, (off_t)offset);

	return p == MAP_FAILED ? NULL : p;
}

int ps2_os_munmap(void *addr, size_t length)
{
	return munmap(addr, length) < 0 ? -errno : 0;
}

long ps2_os_write(int fd, const void *buf, size_t length)
{
	ssize_t n = write(fd, buf, length);

	return n < 0 ? -errno : (long)n;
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
