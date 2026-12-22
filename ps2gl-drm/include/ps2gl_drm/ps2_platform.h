/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * ps2gl-drm platform layer
 *
 * The library builds both for the PS2 Linux user space (freestanding, direct
 * o32 syscalls, no libc) and for a hosted Linux environment (libc).  Only
 * open/close/ioctl/mmap/munmap/write and a small arena allocator are needed.
 */

#ifndef _PS2_PLATFORM_H
#define _PS2_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* open flags (same values as the o32 ABI) */
#define PS2_O_RDONLY	0
#define PS2_O_WRONLY	1
#define PS2_O_RDWR	2
#define PS2_O_CLOEXEC	02000000

#define PS2_PROT_READ	1
#define PS2_PROT_WRITE	2
#define PS2_MAP_SHARED	1
#define PS2_MAP_PRIVATE	2
#define PS2_MAP_ANONYMOUS 0x800

int ps2_os_open(const char *path, int flags, int mode);
int ps2_os_close(int fd);
long ps2_os_ioctl(int fd, unsigned long request, void *arg);
/* errno of the most recent failing platform call, positive. */
extern int ps2_os_errno;

void *ps2_os_mmap(uintptr_t addr, size_t length, int prot, int flags, int fd,
		  size_t offset);
int ps2_os_munmap(void *addr, size_t length);
long ps2_os_write(int fd, const void *buf, size_t length);

void *ps2_mem_alloc(size_t bytes);
void *ps2_mem_zalloc(size_t bytes);
void ps2_mem_free(void *ptr);
size_t ps2_mem_used(void);
size_t ps2_mem_available(void);

void ps2_memcpy(void *dst, const void *src, size_t bytes);
void ps2_memset(void *dst, int value, size_t bytes);

/* Compiler may emit these for struct copies and small initialisers. */
void *memcpy(void *dst, const void *src, size_t bytes);
void *memset(void *dst, int value, size_t bytes);
void *memmove(void *dst, const void *src, size_t bytes);

#ifdef __cplusplus
}
#endif

#endif /* _PS2_PLATFORM_H */
