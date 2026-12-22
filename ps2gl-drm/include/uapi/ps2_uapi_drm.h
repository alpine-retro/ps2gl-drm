/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * The small part of <drm/drm.h> that the GS UAPI needs, without requiring
 * libdrm or a cross libdrm headers package.  The ioctl encoding is the
 * asm-generic one that MIPS uses (verified against the ioctl numbers the
 * kernel's own GS tests use).
 */

#ifndef _PS2_UAPI_DRM_H
#define _PS2_UAPI_DRM_H

#define DRM_IOCTL_BASE			'd'
#define DRM_COMMAND_BASE		0x40

#define _PS2_IOC_NRBITS		8
#define _PS2_IOC_TYPEBITS	8
#define _PS2_IOC_SIZEBITS	14
#define _PS2_IOC_DIRBITS	2

#define _PS2_IOC_NRSHIFT	0
#define _PS2_IOC_TYPESHIFT	(_PS2_IOC_NRSHIFT + _PS2_IOC_NRBITS)
#define _PS2_IOC_SIZESHIFT	(_PS2_IOC_TYPESHIFT + _PS2_IOC_TYPEBITS)
#define _PS2_IOC_DIRSHIFT	(_PS2_IOC_SIZESHIFT + _PS2_IOC_SIZEBITS)

#define _PS2_IOC_NONE	0U
#define _PS2_IOC_WRITE	1U
#define _PS2_IOC_READ	2U

#define _PS2_IOC(dir, type, nr, size) \
	(((dir) << _PS2_IOC_DIRSHIFT) | \
	 ((type) << _PS2_IOC_TYPESHIFT) | \
	 ((nr) << _PS2_IOC_NRSHIFT) | \
	 ((size) << _PS2_IOC_SIZESHIFT))

#define _PS2_IO(type, nr)		_PS2_IOC(_PS2_IOC_NONE, type, nr, 0)
#define _PS2_IOR(type, nr, size)	_PS2_IOC(_PS2_IOC_READ, type, nr, \
						 sizeof(size))
#define _PS2_IOW(type, nr, size)	_PS2_IOC(_PS2_IOC_WRITE, type, nr, \
						 sizeof(size))
#define _PS2_IOWR(type, nr, size)	_PS2_IOC(_PS2_IOC_READ | \
						 _PS2_IOC_WRITE, type, nr, \
						 sizeof(size))

#define DRM_IO(nr)		_PS2_IO(DRM_IOCTL_BASE, nr)
#define DRM_IOR(nr, type)	_PS2_IOR(DRM_IOCTL_BASE, nr, type)
#define DRM_IOW(nr, type)	_PS2_IOW(DRM_IOCTL_BASE, nr, type)
#define DRM_IOWR(nr, type)	_PS2_IOWR(DRM_IOCTL_BASE, nr, type)

#endif /* _PS2_UAPI_DRM_H */
