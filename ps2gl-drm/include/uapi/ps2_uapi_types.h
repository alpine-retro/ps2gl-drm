/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * Minimal kernel types for the vendored PS2 UAPI headers.
 *
 * The vendored headers below are copies of
 *
 *   arch/mips/include/uapi/asm/gs.h
 *   arch/mips/include/uapi/asm/gif.h
 *   arch/mips/include/uapi/asm/bitfield.h
 *   include/uapi/drm/gs_drm.h
 *
 * from linux-mips (ps2-7.4-port, commit 7b45cf12d), with the kernel-internal
 * include of <linux/types.h> replaced by this header so that the same structs
 * can be used by freestanding R5900 user-space programs that have neither
 * glibc nor a kernel headers package.
 */

#ifndef _PS2_UAPI_TYPES_H
#define _PS2_UAPI_TYPES_H

#include <stdint.h>
#include <stddef.h>

typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
typedef uint64_t __u64;

typedef int8_t __s8;
typedef int16_t __s16;
typedef int32_t __s32;
typedef int64_t __s64;

typedef __u16 __le16;
typedef __u32 __le32;

#endif /* _PS2_UAPI_TYPES_H */
