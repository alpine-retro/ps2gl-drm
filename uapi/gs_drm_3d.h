/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * PlayStation 2 Graphics Synthesizer DRM UAPI -- 3D / offload extensions
 *
 * PROPOSAL ONLY.  Not applied to any tree.  Merge target:
 *   include/uapi/drm/gs_drm.h   (linux-mips @ 76f744c8e)
 *
 * Design notes
 * ------------
 * 1. The GS is a fixed-function rasteriser.  Everything here exists to let
 *    user space submit geometry, render targets and textures without ever
 *    seeing a physical GS address.
 * 2. Render targets are named by GEM handle, not by a marker in FRAME.FBP or
 *    ZBUF.ZBP: those fields are only 9 bits (a page index in 0..511) and
 *    cannot carry the 0x2000 sentinel used for TEX0.TBP (14 bits).
 * 3. FRAME_1/2 (0x4c-0x4d) and ZBUF_1/2 (0x4e-0x4f) stay forbidden in the
 *    display list.  The driver emits them from @target_handle and
 *    @zbuf_handle on every submission.
 * 4. The VU1 is a single, stateful resource.  Only a built-in T&L micro-
 *    program is exposed to unprivileged clients (DRM_GS_DRAW).  Raw
 *    microcode upload (DRM_GS_VU1_LOAD) is a DRM-master-only debugging
 *    feature, because VU1 can write any GS register and bypass validation.
 */

#ifndef _GS_DRM_3D_H_
#define _GS_DRM_3D_H_

#include <linux/types.h>
#include <drm/drm.h>

/* Pulls in struct drm_gs_submit and the base parameters. */
#include <drm/gs_drm.h>

/* ------------------------------------------------------------------ */
/* ioctl numbers, continuing after the existing 0x00-0x04              */
/* ------------------------------------------------------------------ */

#define DRM_GS_WAIT_SEQ		0x05
#define DRM_GS_UPLOAD		0x06
#define DRM_GS_READBACK		0x07
#define DRM_GS_BO_MARK		0x08
#define DRM_GS_DRAW		0x09
#define DRM_GS_VU1_LOAD		0x0a

/* ------------------------------------------------------------------ */
/* parameters                                                          */
/* ------------------------------------------------------------------ */

enum drm_gs_param_3d {
	/* Version of the built-in VU1 T&L microprogram; 0 = not available. */
	DRM_GS_PARAM_VU1_VERSION	= 7,
	/* Largest supported texture edge, in pixels (1024 on real GS). */
	DRM_GS_PARAM_MAX_TEXTURE_SIZE	= 8,
	/* Number of 8 KiB pages in GS local memory (512). */
	DRM_GS_PARAM_VRAM_PAGES		= 9,
	/* Bytes of VU1 code memory / data memory. */
	DRM_GS_PARAM_VU1_CODE_SIZE	= 10,
	DRM_GS_PARAM_VU1_DATA_SIZE	= 11,
};

/* ------------------------------------------------------------------ */
/* submission                                                          */
/* ------------------------------------------------------------------ */

/*
 * Submit flags.
 *
 * DRM_GS_SUBMIT_DEFER
 *	Queue the display list and return a sequence number without waiting
 *	for DMA completion.  Without this flag the ioctl waits for the GIF to
 *	drain, as the 2D path always did.
 *
 * DRM_GS_SUBMIT_TRUSTED
 *	Skip the per-register whitelist scan.  Address patching, resource
 *	bounds checks and FRAME/ZBUF ownership checks still apply.  Only
 *	accepted from a DRM master (the X server / compositor), which is
 *	trusted to program the GS directly.  Render-node clients must not
 *	set this.
 */
#define DRM_GS_SUBMIT_DEFER		(1u << 0)
#define DRM_GS_SUBMIT_TRUSTED		(1u << 1)

/**
 * struct drm_gs_submit - validated GIF display-list submission
 * @cmd_handle: GEM buffer containing 128-bit GIF packets
 * @cmd_offset: byte offset of the first packet, 16-byte aligned
 * @cmd_qwords: number of 128-bit quadwords to execute
 * @res_count: number of entries in @res_handles
 * @res_handles: user pointer to __u32 GEM handles (resources, slot order)
 * @target_handle: colour render target, GEM handle of a resource created
 *	with DRM_GS_RESOURCE_CREATE; 0 keeps the driver's current scanout
 *	buffer as FRAME
 * @zbuf_handle: depth render target, GEM handle of a Z16/Z24/Z32 resource;
 *	0 disables depth writes (ZBUF.ZMSK = 1)
 * @flags: DRM_GS_SUBMIT_*
 * @sequence: out, monotonically increasing submission sequence
 *
 * TEX0 TBP and BITBLTBUF SBP/DBP fields that carry the symbolic marker
 * 0x2000, and TEX0 CBP with marker 0x1000, are replaced by the driver with
 * the resource slot's VRAM block address.  FRAME/ZBUF are emitted by the
 * driver from @target_handle/@zbuf_handle.  Unmarked TEX0 addresses,
 * unmarked BITBLTBUF transfer addresses, FRAME/ZBUF writes and privileged
 * GS registers are rejected.
 *
 * @target_handle must have been created with width/height matching the
 * visible area; @zbuf_handle must have the same width/height as the colour
 * target.  Both are checked.
 */
struct drm_gs_submit {
	__u32 cmd_handle;
	__u32 cmd_offset;
	__u32 cmd_qwords;
	__u32 res_count;
	__u64 res_handles;
	__u32 target_handle;
	__u32 zbuf_handle;
	__u32 flags;
	__u32 sequence;
};

/**
 * struct drm_gs_wait_seq - wait for a submission sequence to complete
 * @sequence: sequence number returned by DRM_GS_SUBMIT
 * @flags: reserved, must be zero
 * @timeout_ns: timeout in nanoseconds, 0 means no timeout
 *
 * Waits until the GIF/VU1 work for @sequence has completed, i.e. all GS
 * writes issued by that submission are visible in GS local memory.
 */
struct drm_gs_wait_seq {
	__u32 sequence;
	__u32 flags;
	__u64 timeout_ns;
};

/* ------------------------------------------------------------------ */
/* buffer residency                                                    */
/* ------------------------------------------------------------------ */

/*
 * DRM_GS_BO_MARK tells the driver who wrote a bound buffer last, so that
 * plane updates can skip the full-frame upload that the 2D path performs.
 *
 * DRM_GS_BO_GPU_RESIDENT
 *	The VRAM block is up to date; a subsequent plane update or page flip
 *	must not copy the shmem shadow into VRAM.
 *
 * DRM_GS_BO_CPU_DIRTY
 *	The CPU wrote the shmem shadow (mmap); the next use must upload it.
 */
#define DRM_GS_BO_GPU_RESIDENT		(1u << 0)
#define DRM_GS_BO_CPU_DIRTY		(1u << 1)

struct drm_gs_bo_mark {
	__u32 handle;
	__u32 flags;
};

/* ------------------------------------------------------------------ */
/* transfers                                                           */
/* ------------------------------------------------------------------ */

/**
 * struct drm_gs_upload - host-to-local rectangle upload
 * @src_handle: source GEM buffer (shmem, CPU mapped)
 * @src_offset: byte offset of the first source pixel
 * @src_pitch: source row stride in bytes
 * @res_handle: destination resource
 * @x: destination X coordinate
 * @y: destination Y coordinate
 * @width: rectangle width in pixels
 * @height: rectangle height in pixels
 * @flags: reserved, must be zero
 * @sequence: out, submission sequence
 *
 * The driver builds TRXDIR host-to-local packets from the source buffer,
 * so user space does not have to copy pixels into the command buffer.
 */
struct drm_gs_upload {
	__u32 src_handle;
	__u32 src_offset;
	__u32 src_pitch;
	__u32 res_handle;
	__s32 x;
	__s32 y;
	__u32 width;
	__u32 height;
	__u32 flags;
	__u32 sequence;
};

/**
 * struct drm_gs_readback - local-to-host rectangle readback
 * @res_handle: source resource
 * @x: source X coordinate
 * @y: source Y coordinate
 * @width: rectangle width in pixels
 * @height: rectangle height in pixels
 * @dst_ptr: user pointer to the destination buffer
 * @dst_pitch: destination row stride in bytes
 * @flags: reserved, must be zero
 * @sequence: out, submission sequence
 *
 * Uses GS FINISH, TRXDIR local-to-host and VIF1 with BUSDIR, the same path
 * the 2D DOWNLOAD operation already uses.  The transfer is synchronous
 * with respect to GS local memory, but does not wait for unrelated
 * submissions.
 */
struct drm_gs_readback {
	__u32 res_handle;
	__s32 x;
	__s32 y;
	__u32 width;
	__u32 height;
	__u64 dst_ptr;
	__u32 dst_pitch;
	__u32 flags;
	__u32 sequence;
};

/* ------------------------------------------------------------------ */
/* built-in VU1 T&L                                                    */
/* ------------------------------------------------------------------ */

#define DRM_GS_DRAW_INDEX_NONE		0
#define DRM_GS_DRAW_INDEX_U16		1
#define DRM_GS_DRAW_INDEX_U32		2

#define DRM_GS_DRAW_LIGHTING		(1u << 0)
#define DRM_GS_DRAW_TEXTURE		(1u << 1)
#define DRM_GS_DRAW_FOG			(1u << 2)
#define DRM_GS_DRAW_SPECULAR		(1u << 3)

/**
 * struct drm_gs_draw - run the built-in VU1 transform/lighting program
 * @vertex_handle: GEM buffer holding V4-32 vertices (x, y, z, w floats)
 * @vertex_offset: byte offset of the first vertex
 * @vertex_stride: 16 or 32 bytes (the second half may hold normal/uv)
 * @vertex_count: number of vertices
 * @index_handle: optional index buffer, 0 for non-indexed draws
 * @index_offset: byte offset of the first index
 * @index_count: number of indices
 * @index_type: DRM_GS_DRAW_INDEX_*
 * @env_handle: environment blob (matrices, lights, material, viewport)
 * @env_offset: byte offset of the blob
 * @env_size: blob size in bytes, at most 256 quadwords
 * @prim: GS primitive type (enum gs_prim_type)
 * @flags: DRM_GS_DRAW_*
 * @sequence: out, submission sequence
 *
 * The environment blob is opaque to the kernel.  Its layout is defined by
 * the microprogram version reported by DRM_GS_PARAM_VU1_VERSION and must be
 * produced by libgs3d; mismatch is a user-space bug, not a kernel error.
 *
 * The driver DMAs the blob into VU1 data memory, unpacks the vertices,
 * starts the program with MSCAL and fences on the VU1 completion interrupt.
 * The program XGKICKs RGBAQ/UV/XYZ2 packets to the GS over PATH2.
 */
struct drm_gs_draw {
	__u32 vertex_handle;
	__u32 vertex_offset;
	__u32 vertex_stride;
	__u32 vertex_count;
	__u32 index_handle;
	__u32 index_offset;
	__u32 index_count;
	__u32 index_type;
	__u32 env_handle;
	__u32 env_offset;
	__u32 env_size;
	__u32 prim;
	__u32 flags;
	__u32 sequence;
};

/**
 * struct drm_gs_vu1_load - load a custom VU1 microprogram (master only)
 * @code_handle: GEM buffer with VU1 microcode (8-byte instructions)
 * @code_offset: byte offset
 * @code_size: size in bytes, multiple of 8
 * @data_handle: optional initial data memory image
 * @data_offset: byte offset
 * @data_size: size in bytes, multiple of 16
 * @entry: entry point in 8-byte code units
 * @flags: reserved, must be zero
 *
 * This replaces the built-in program until the next load or until the file
 * that holds the VU1 lease closes.  Because arbitrary microcode can program
 * any GS register, this is restricted to DRM master.
 */
struct drm_gs_vu1_load {
	__u32 code_handle;
	__u32 code_offset;
	__u32 code_size;
	__u32 data_handle;
	__u32 data_offset;
	__u32 data_size;
	__u32 entry;
	__u32 flags;
};

/* ------------------------------------------------------------------ */
/* ioctls                                                              */
/* ------------------------------------------------------------------ */

#define DRM_IOCTL_GS_WAIT_SEQ \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_WAIT_SEQ, struct drm_gs_wait_seq)
#define DRM_IOCTL_GS_UPLOAD \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_UPLOAD, struct drm_gs_upload)
#define DRM_IOCTL_GS_READBACK \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_READBACK, struct drm_gs_readback)
#define DRM_IOCTL_GS_BO_MARK \
	DRM_IOW(DRM_COMMAND_BASE + DRM_GS_BO_MARK, struct drm_gs_bo_mark)
#define DRM_IOCTL_GS_DRAW \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_DRAW, struct drm_gs_draw)
#define DRM_IOCTL_GS_VU1_LOAD \
	DRM_IOW(DRM_COMMAND_BASE + DRM_GS_VU1_LOAD, struct drm_gs_vu1_load)

#endif /* _GS_DRM_3D_H_ */
