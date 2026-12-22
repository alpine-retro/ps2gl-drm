// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * PlayStation 2 GS DRM user-space device layer
 *
 * A small, dependency-free client for include/uapi/drm/gs_drm.h.  It hides
 * the ioctl numbers, the GEM dumb-buffer plumbing and the KMS mode-set that
 * a full-screen GS client needs.  Nothing here knows about OpenGL; libgs and
 * ps2gl-drm are built on top.
 */

#ifndef _PS2_DRM_H
#define _PS2_DRM_H

#include <stdint.h>
#include <stddef.h>

#include <asm/gs.h>
#include <drm_gs_drm.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_DRM_MAX_RESOURCES	32

/* DRM fourcc for blue=0, green=8, red=16, alpha ignored. */
#define PS2_DRM_FORMAT_XRGB8888	0x34325258u
#define PS2_DRM_FORMAT_RGB565	0x36314752u

/* ------------------------------------------------------------------ */
/* KMS objects (the subset of drm_mode.h the GS driver needs)          */
/* ------------------------------------------------------------------ */

#define PS2_DRM_CONNECTED	1
#define PS2_DRM_MODE_TYPE_PREFERRED	(1 << 3)
#define PS2_DRM_MODE_LEN	32

struct ps2_drm_modeinfo {
	uint32_t clock;
	uint16_t hdisplay, hsync_start, hsync_end, htotal, hskew;
	uint16_t vdisplay, vsync_start, vsync_end, vtotal, vscan;
	uint32_t vrefresh;
	uint32_t flags;
	uint32_t type;
	char name[PS2_DRM_MODE_LEN];
};

struct ps2_drm_card_res {
	uint64_t fb_id_ptr;
	uint64_t crtc_id_ptr;
	uint64_t connector_id_ptr;
	uint64_t encoder_id_ptr;
	uint32_t count_fbs;
	uint32_t count_crtcs;
	uint32_t count_connectors;
	uint32_t count_encoders;
	uint32_t min_width, max_width, min_height, max_height;
};

struct ps2_drm_get_connector {
	uint64_t encoders_ptr;
	uint64_t modes_ptr;
	uint64_t props_ptr;
	uint64_t prop_values_ptr;
	uint32_t count_modes;
	uint32_t count_props;
	uint32_t count_encoders;
	uint32_t encoder_id;
	uint32_t connector_id;
	uint32_t connector_type;
	uint32_t connector_type_id;
	uint32_t connection;
	uint32_t mm_width, mm_height, subpixel, pad;
};

struct ps2_drm_get_encoder {
	uint32_t encoder_id;
	uint32_t encoder_type;
	uint32_t crtc_id;
	uint32_t possible_crtcs;
	uint32_t possible_clones;
};

struct ps2_drm_crtc {
	uint64_t set_connectors_ptr;
	uint32_t count_connectors;
	uint32_t crtc_id;
	uint32_t fb_id;
	uint32_t x, y;
	uint32_t gamma_size;
	uint32_t mode_valid;
	struct ps2_drm_modeinfo mode;
};

struct ps2_drm_create_dumb {
	uint32_t height;
	uint32_t width;
	uint32_t bpp;
	uint32_t flags;
	uint32_t handle;
	uint32_t pitch;
	uint64_t size;
};

struct ps2_drm_map_dumb {
	uint32_t handle;
	uint32_t pad;
	uint64_t offset;
};

struct ps2_drm_fb_cmd2 {
	uint32_t fb_id;
	uint32_t width;
	uint32_t height;
	uint32_t pixel_format;
	uint32_t flags;
	uint32_t handles[4];
	uint32_t pitches[4];
	uint32_t offsets[4];
	uint64_t modifier[4];
};

struct ps2_drm_gem_close {
	uint32_t handle;
	uint32_t pad;
};

/* ------------------------------------------------------------------ */
/* device                                                             */
/* ------------------------------------------------------------------ */

struct ps2_drm {
	int fd;
	unsigned int vram_size;
	unsigned int scanout_width;
	unsigned int scanout_height;
	unsigned int scanout_fourcc;

	/* KMS state, filled lazily by ps2_drm_mode_probe() */
	unsigned int crtc_id;
	unsigned int connector_id;
	unsigned int encoder_id;
	unsigned int fb_id;		/* currently scanned out */
	struct ps2_drm_modeinfo mode;
	int mode_valid;
};

struct ps2_drm_bo {
	uint32_t handle;
	uint32_t pitch;
	uint64_t size;
	void *map;
};

struct ps2_drm_accel {
	uint32_t op;
	uint32_t flags;
	uint32_t bo_handle;
	uint32_t src_handle;
	int32_t x, y, src_x, src_y;
	uint32_t width, height;
	uint32_t color, dir;
};

struct ps2_drm_resource {
	uint32_t bo_handle;
	uint32_t vram_offset;
	uint32_t vram_size;
	uint32_t psm;
	uint32_t tbw;
	uint32_t width;
	uint32_t height;
	uint32_t pitch;
	uint32_t clut_psm;
	uint32_t clut_entries;
};

/**
 * Open the GS render node.  @path may be NULL for /dev/dri/card0.
 * The first available card that answers DRM_GS_GET_PARAM is used when
 * @path is NULL and card0 is not a GS.
 */
int ps2_drm_open(struct ps2_drm *drm, const char *path);
void ps2_drm_close(struct ps2_drm *drm);

unsigned int ps2_drm_param(struct ps2_drm *drm, unsigned int param);
const char *ps2_drm_last_error(void);
void ps2_drm_clear_error(void);

/* ------------------------------------------------------------------ */
/* buffers and GS local memory                                        */
/* ------------------------------------------------------------------ */

int ps2_drm_bo_create(struct ps2_drm *drm, unsigned int width,
		      unsigned int height, unsigned int bpp,
		      struct ps2_drm_bo *bo);
int ps2_drm_bo_create_bytes(struct ps2_drm *drm, size_t bytes,
			    struct ps2_drm_bo *bo);
void ps2_drm_bo_destroy(struct ps2_drm *drm, struct ps2_drm_bo *bo);

int ps2_drm_resource_create(struct ps2_drm *drm,
			    const struct ps2_drm_bo *bo, unsigned int flags,
			    unsigned int width, unsigned int height,
			    unsigned int psm, unsigned int tbw,
			    unsigned int pitch,
			    unsigned int clut_psm,
			    unsigned int clut_entries,
			    struct ps2_drm_resource *res);
int ps2_drm_resource_destroy(struct ps2_drm *drm, uint32_t bo_handle);

/* ------------------------------------------------------------------ */
/* submission                                                         */
/* ------------------------------------------------------------------ */

/**
 * Submit a validated GIF display list.
 *
 * @cmd is the mapped BO holding the list, @offset is a byte offset (16-byte
 * aligned), @qwords is the length in 128-bit quadwords.  @target and @zbuf
 * are GEM handles of bound resources, or zero.  @resources is an array of
 * GEM handles in slot order, referenced by GS_RES_MARK markers inside the
 * list.  Returns the DMA kick sequence number in @sequence.
 */
/* Copy a rectangle out of GS local memory into the buffer's CPU mapping. */
int ps2_drm_readback(struct ps2_drm *drm, const struct ps2_drm_bo *bo,
		     int x, int y, int width, int height,
		     int dst_x, int dst_y);
int ps2_drm_submit(struct ps2_drm *drm, const struct ps2_drm_bo *cmd,
		   unsigned int offset, unsigned int qwords,
		   const uint32_t *resources, unsigned int resource_count,
		   uint32_t target, uint32_t zbuf, unsigned int flags,
		   uint32_t *sequence);

int ps2_drm_wait_seq(struct ps2_drm *drm, uint32_t sequence,
		     uint64_t timeout_ns);
int ps2_drm_wait_bo(struct ps2_drm *drm, uint32_t handle,
		    uint64_t timeout_ns);
int ps2_drm_bo_mark(struct ps2_drm *drm, uint32_t handle, unsigned int flags);

/* ------------------------------------------------------------------ */
/* display                                                            */
/* ------------------------------------------------------------------ */

/**
 * Probe connector/CRTC/mode once.  A GS client normally does not change the
 * timings: gs_mode_program() is a no-op until the timing table is validated,
 * so only the display buffer is switched.
 */
int ps2_drm_mode_probe(struct ps2_drm *drm);

int ps2_drm_add_fb(struct ps2_drm *drm, const struct ps2_drm_bo *bo,
		   unsigned int width, unsigned int height,
		   unsigned int fourcc, unsigned int *fb_id);
int ps2_drm_rm_fb(struct ps2_drm *drm, unsigned int fb_id);

/**
 * Set the CRT controller to scan out @fb_id with the probed mode.
 * Returns 0, or -errno.  A driver without mode-setting still switches
 * DISPFB, which is what a full-screen client needs.
 */
/* Flip the CRTC to another framebuffer without a full modeset. */
int ps2_drm_fill(struct ps2_drm *drm, const struct ps2_drm_bo *bo,
		 int x, int y, int width, int height, uint32_t color);
int ps2_drm_page_flip(struct ps2_drm *drm, unsigned int crtc_id,
		      unsigned int fb_id);
int ps2_drm_set_crtc(struct ps2_drm *drm, unsigned int fb_id);

#ifdef __cplusplus
}
#endif

#endif /* _PS2_DRM_H */
