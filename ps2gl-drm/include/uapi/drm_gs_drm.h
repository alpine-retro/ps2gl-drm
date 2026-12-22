/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * PlayStation 2 Graphics Synthesizer DRM UAPI
 *
 * Copyright (C) 2026 Fredrik Noring
 *
 * The driver owns GS local memory, scanout and the GIF/DMA path.  User space
 * binds GEM buffers to GS local memory once (DRM_GS_RESOURCE_CREATE), then
 *
 *   - submits validated GIF display lists for three-dimensional rendering
 *     (DRM_GS_SUBMIT), and
 *   - submits validated two-dimensional operations for EXA-style acceleration
 *     (DRM_GS_ACCEL).
 *
 * Both submission paths are asynchronous: each returns when the display list
 * has been handed to the DMA engine, and DRM_GS_WAIT_SEQ waits for a given
 * sequence number.  User space never sees or supplies a physical GS address.
 */

#ifndef _GS_DRM_H_
#define _GS_DRM_H_

#include <ps2_uapi_types.h>
#include <ps2_uapi_drm.h>

#define DRM_GS_GET_PARAM	0x00
#define DRM_GS_WAIT_BO		0x01
#define DRM_GS_SUBMIT		0x02
#define DRM_GS_RESOURCE_CREATE	0x03
#define DRM_GS_RESOURCE_DESTROY	0x04
#define DRM_GS_ACCEL		0x05
#define DRM_GS_WAIT_SEQ		0x06
#define DRM_GS_BO_MARK		0x07

enum drm_gs_param {
	DRM_GS_PARAM_VRAM_SIZE		= 0,
	DRM_GS_PARAM_VRAM_FREE		= 1,
	DRM_GS_PARAM_NUM_PORTS		= 2,
	DRM_GS_PARAM_SCANOUT_WIDTH	= 3,
	DRM_GS_PARAM_SCANOUT_HEIGHT	= 4,
	DRM_GS_PARAM_SCANOUT_FOURCC	= 5,
	DRM_GS_PARAM_VU1		= 6,
	/* Last sequence number known to have completed. */
	DRM_GS_PARAM_SEQUENCE		= 7,
	/* Last render fence sequence known to have completed. */
	DRM_GS_PARAM_RENDER_SEQUENCE	= 8,
};

enum drm_gs_opcode {
	DRM_GS_OP_UPLOAD	= 0,
	DRM_GS_OP_DOWNLOAD	= 1,
	DRM_GS_OP_COPY		= 2,
	DRM_GS_OP_SOLID		= 3,
	DRM_GS_OP_SPRITE	= 4,
	DRM_GS_OP_DRAW		= 5,
};

/* Read back pixels from GS local memory into a bound buffer. */
#define DRM_GS_OP_READBACK	DRM_GS_OP_DOWNLOAD

/**
 * enum drm_gs_copy_dir - COPY direction
 *
 * The value is the GS TRXPOS DIR field verbatim: the corner of the rectangle
 * where the transfer starts.  For an overlapping copy the driver selects the
 * corner opposite the destination offset, so that source pixels are read
 * before the destination overwrites them.
 *
 * @DRM_GS_COPY_UL_LR: start at the upper left, proceed left to right
 * @DRM_GS_COPY_LL_UR: start at the lower left, proceed left to right
 * @DRM_GS_COPY_UR_LL: start at the upper right, proceed right to left
 * @DRM_GS_COPY_LR_UL: start at the lower right, proceed right to left
 */
enum drm_gs_copy_dir {
	DRM_GS_COPY_UL_LR	= 0,
	DRM_GS_COPY_LL_UR	= 1,
	DRM_GS_COPY_UR_LL	= 2,
	DRM_GS_COPY_LR_UL	= 3,
};

struct drm_gs_get_param {
	__u32 param;
	__u32 value;
};

struct drm_gs_wait_bo {
	__u32 handle;
	__u32 __pad;
	__u64 timeout_ns;
};

/**
 * struct drm_gs_resource_create - bind a GEM buffer to GS local memory
 * @bo_handle: dumb GEM buffer handle
 * @flags: DRM_GS_RESOURCE_* flags
 * @width: visible width in pixels
 * @height: visible height in pixels
 * @psm: GS pixel storage mode, an enum gs_psm value
 * @tbw: buffer width in 64-pixel units, 0 to derive from @pitch
 * @pitch: row stride in bytes, 0 to derive from @width
 * @clut_psm: CLUT pixel storage mode, 0 for no CLUT
 * @clut_entries: number of CLUT entries
 * @vram_offset: out, byte offset of the allocation in GS local memory
 * @vram_size: out, size of the allocation in bytes
 *
 * The driver allocates a page-aligned GS local-memory block wide enough for
 * @pitch and tall enough for @height, and remembers the geometry for scanout,
 * texture addressing and later submission operations.  A buffer can be bound
 * only once; bind it again with the same geometry to query the allocation.
 *
 * Display-list TEX0/BITBLTBUF fields refer to a bound buffer by its index in
 * &drm_gs_submit.res_handles; the driver patches in the block address.
 */
struct drm_gs_resource_create {
	__u32 bo_handle;
	__u32 flags;
	__u32 width;
	__u32 height;
	__u32 psm;
	__u32 tbw;
	__u32 pitch;
	__u32 clut_psm;
	__u32 clut_entries;
	__u32 vram_offset;
	__u32 vram_size;
};

/* The buffer is GPU-resident: do not upload it on plane updates. */
#define DRM_GS_RESOURCE_SCANOUT		(1 << 0)

/**
 * struct drm_gs_submit - validated GIF display-list submission
 * @cmd_handle: GEM buffer containing 128-bit GIF packets
 * @cmd_offset: byte offset of the first packet, 16-byte aligned
 * @cmd_qwords: number of 128-bit quadwords to execute
 * @res_count: number of entries in @res_handles
 * @res_handles: user pointer to __u32 GEM handles (resources, in slot order)
 * @flags: DRM_GS_SUBMIT_* flags
 * @sequence: out, sequence number of the last DMA kick of this submission
 * @target_handle: render target GEM handle, 0 for the scanout framebuffer
 * @zbuf_handle: depth buffer GEM handle, 0 for no depth buffer
 *
 * TEX0 TBP and BITBLTBUF SBP/DBP fields that carry the symbolic marker
 * 0x2000, and TEX0 CBP with marker 0x1000, are replaced by the driver with
 * the resource slot's VRAM block address.  Unmarked TEX0 addresses, unmarked
 * BITBLTBUF transfer addresses, FRAME/ZBUF writes and the privileged GS
 * registers are rejected.
 *
 * FRAME is bound to @target_handle and ZBUF to @zbuf_handle before the
 * display list is executed, so a three-dimensional client renders into its
 * own buffers rather than into the scanout framebuffer.
 */
struct drm_gs_submit {
	__u32 cmd_handle;
	__u32 cmd_offset;
	__u32 cmd_qwords;
	__u32 res_count;
	__u64 res_handles;
	__u32 flags;
	__u32 sequence;
	__u32 target_handle;
	__u32 zbuf_handle;
};

/* Wait for the submission to complete before returning. */
#define DRM_GS_SUBMIT_SYNC		(1 << 0)
/*
 * Append FINISH and SIGNAL to the display list and publish a render fence on
 * the target, depth and resource buffers.  The fence completes when the GS
 * reports the SIGNAL identifier, which is after FINISH has drained the
 * drawing pipeline.
 */
#define DRM_GS_SUBMIT_FENCE		(1 << 1)

/**
 * struct drm_gs_accel - validated two-dimensional drawing operation
 * @op: DRM_GS_OP_* operation
 * @flags: reserved, must be zero
 * @bo_handle: destination GEM handle
 * @src_handle: source GEM handle, for DRM_GS_OP_COPY
 * @x: destination X coordinate
 * @y: destination Y coordinate
 * @src_x: source X coordinate in the source buffer
 * @src_y: source Y coordinate in the source buffer
 * @width: rectangle width in pixels
 * @height: rectangle height in pixels
 * @color: fill colour for DRM_GS_OP_SOLID, 0xAABBGGRR
 * @dir: DRM_GS_COPY_* direction for DRM_GS_OP_COPY
 *
 * UPLOAD copies a rectangle from the destination buffer's CPU mapping into
 * its GS local-memory block, READBACK reads it back, COPY copies between two
 * bound buffers entirely in GS local memory, and SOLID fills a rectangle.
 */
struct drm_gs_accel {
	__u32 op;
	__u32 flags;
	__u32 bo_handle;
	__u32 src_handle;
	__s32 x;
	__s32 y;
	__s32 src_x;
	__s32 src_y;
	__u32 width;
	__u32 height;
	__u32 color;
	__u32 dir;
};

/**
 * struct drm_gs_wait_seq - wait for a submission sequence number
 * @sequence: sequence number returned by DRM_GS_SUBMIT
 * @timeout_ns: timeout in nanoseconds, 0 to wait indefinitely
 */
struct drm_gs_wait_seq {
	__u32 sequence;
	__u32 __pad;
	__u64 timeout_ns;
};

/**
 * struct drm_gs_bo_mark - change the residency state of a bound buffer
 * @handle: GEM buffer handle
 * @flags: DRM_GS_BO_* flags
 */
struct drm_gs_bo_mark {
	__u32 handle;
	__u32 flags;
};

/* The buffer's GS local-memory contents are authoritative; skip uploads. */
#define DRM_GS_BO_GPU_RESIDENT		(1 << 0)
/* The buffer's CPU mapping was modified; upload it on the next plane update. */
#define DRM_GS_BO_CPU_DIRTY		(1 << 1)

/* GS pixel storage modes, matching enum gs_psm in uapi/asm/gs.h. */
#define DRM_GS_PSM_CT32		0x00
#define DRM_GS_PSM_CT16		0x02
#define DRM_GS_PSM_Z32		0x30
#define DRM_GS_PSM_Z24		0x31
#define DRM_GS_PSM_Z16		0x32

#define DRM_IOCTL_GS_GET_PARAM	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_GET_PARAM, \
					 struct drm_gs_get_param)
#define DRM_IOCTL_GS_WAIT_BO	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_WAIT_BO, \
					 struct drm_gs_wait_bo)
#define DRM_IOCTL_GS_SUBMIT	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_SUBMIT, \
					 struct drm_gs_submit)
#define DRM_IOCTL_GS_RESOURCE_CREATE \
				DRM_IOWR(DRM_COMMAND_BASE + \
					 DRM_GS_RESOURCE_CREATE, \
					 struct drm_gs_resource_create)
#define DRM_IOCTL_GS_RESOURCE_DESTROY \
				DRM_IOWR(DRM_COMMAND_BASE + \
					 DRM_GS_RESOURCE_DESTROY, \
					 struct drm_gs_resource_create)
#define DRM_IOCTL_GS_ACCEL	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_ACCEL, \
					 struct drm_gs_accel)
#define DRM_IOCTL_GS_WAIT_SEQ	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_WAIT_SEQ, \
					 struct drm_gs_wait_seq)
#define DRM_IOCTL_GS_BO_MARK	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_BO_MARK, \
					 struct drm_gs_bo_mark)

/* Symbolic resource marker in TEX0/BITBLTBUF address fields. */
#define GS_RES_MARK		0x2000
#define GS_RES_MARK_CLUT	0x1000
#define GS_RES_SLOT_MASK	0x0fff

#endif /* _GS_DRM_H_ */
