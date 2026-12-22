// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * PS2 GS DRM user-space device layer
 *
 * Mirrors include/uapi/drm/gs_drm.h.  Keep the ioctl arguments byte-for-byte
 * identical to the kernel structures: a stale copy here is a silent EINVAL
 * later.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>

#include "ps2gl_drm/ps2_platform.h"
#include "ps2gl_drm/ps2_drm.h"

#define DRM_IOCTL_GEM_CLOSE		DRM_IOW(0x09, struct ps2_drm_gem_close)
#define DRM_IOCTL_SET_MASTER		DRM_IO(0x1e)
#define DRM_IOCTL_MODE_GETRESOURCES	\
	DRM_IOWR(0xA0, struct ps2_drm_card_res)
#define DRM_IOCTL_MODE_GETCRTC		DRM_IOWR(0xA1, struct ps2_drm_crtc)
#define DRM_IOCTL_MODE_SETCRTC		DRM_IOWR(0xA2, struct ps2_drm_crtc)
#define DRM_IOCTL_MODE_GETENCODER	\
	DRM_IOWR(0xA6, struct ps2_drm_get_encoder)
#define DRM_IOCTL_MODE_GETCONNECTOR	\
	DRM_IOWR(0xA7, struct ps2_drm_get_connector)
#define DRM_IOCTL_MODE_CREATE_DUMB	\
	DRM_IOWR(0xB2, struct ps2_drm_create_dumb)
#define DRM_IOCTL_MODE_MAP_DUMB		\
	DRM_IOWR(0xB3, struct ps2_drm_map_dumb)
#define DRM_IOCTL_MODE_DESTROY_DUMB	\
	DRM_IOWR(0xB4, struct ps2_drm_create_dumb)
#define DRM_IOCTL_GS_ACCEL		DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_ACCEL, \
					 struct drm_gs_accel)
struct ps2_drm_page_flip {
	uint32_t crtc_id;
	uint32_t fb_id;
	uint32_t flags;
	uint32_t reserved;
	uint64_t user_data;
};

#define DRM_IOCTL_MODE_PAGE_FLIP	DRM_IOWR(0xB0, struct ps2_drm_page_flip)
#define DRM_IOCTL_MODE_ADDFB2		\
	DRM_IOWR(0xB8, struct ps2_drm_fb_cmd2)

#define DRM_MODE_CONNECTED	1

static char ps2_drm_error[96];

const char *ps2_drm_last_error(void)
{
	return ps2_drm_error[0] ? ps2_drm_error : "no error";
}

void ps2_drm_clear_error(void)
{
	ps2_drm_error[0] = '\0';
}

static int ps2_drm_fail(int err, const char *what)
{
	unsigned int i = 0;
	const char *p;

	/* No snprintf in the freestanding build; the name is enough. */
	for (p = what; *p && i + 1 < sizeof(ps2_drm_error); p++)
		ps2_drm_error[i++] = *p;
	ps2_drm_error[i] = '\0';

	return err;
}

static char *ps2_drm_put(char *out, char *end, const char *s)
{
	while (*s && out < end)
		*out++ = *s++;
	return out;
}

static char *ps2_drm_putnum(char *out, char *end, unsigned int value, int base)
{
	char digits[12];
	unsigned int n = 0;

	do {
		digits[n++] = "0123456789abcdef"[value % base];
		value /= base;
	} while (value && n < sizeof(digits));

	while (n && out < end)
		*out++ = digits[--n];
	return out;
}

/*
 * Tiny formatter for bring-up diagnostics: %s, %c, %u/%d, %x are the only
 * conversions the DRM layer needs, and none of them allocate.
 */
static int ps2_drm_failf(int err, const char *fmt, ...)
{
	char buf[sizeof(ps2_drm_error)];
	char *out = buf, *end = buf + sizeof(buf) - 1;
	va_list ap;
	const char *p;

	va_start(ap, fmt);
	for (p = fmt; *p && out < end; p++) {
		if (*p != '%') {
			*out++ = *p;
			continue;
		}
		switch (*++p) {
		case 's':
			out = ps2_drm_put(out, end, va_arg(ap, const char *));
			break;
		case 'c':
			*out++ = (char)va_arg(ap, int);
			break;
		case 'd':
			{
				int v = va_arg(ap, int);

				if (v < 0 && out + 1 < end) {
					*out++ = '-';
					v = -v;
				}
				out = ps2_drm_putnum(out, end, (unsigned int)v, 10);
			}
			break;
		case 'u':
			out = ps2_drm_putnum(out, end,
					     va_arg(ap, unsigned int), 10);
			break;
		case 'x':
			out = ps2_drm_putnum(out, end,
					     va_arg(ap, unsigned int), 16);
			break;
		default:
			*out++ = '%';
			if (out < end)
				*out++ = *p;
			break;
		}
	}
	va_end(ap);
	*out = '\0';

	ps2_memcpy(ps2_drm_error, buf, (unsigned int)(out - buf) + 1);
	return err;
}

int ps2_drm_open(struct ps2_drm *drm, const char *path)
{
	static const char *const candidates[] = {
		"/dev/dri/card0", "/dev/dri/card1", "/dev/dri/card2",
		"/dev/dri/card3",
	};
	unsigned int i;
	int fd = -1;

	ps2_drm_clear_error();
	ps2_memset(drm, 0, sizeof(*drm));
	drm->fd = -1;

	if (path) {
		fd = ps2_os_open(path, PS2_O_RDWR | PS2_O_CLOEXEC, 0);
		if (fd < 0)
			return ps2_drm_fail(fd, "open device");
	} else {
		for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
			struct drm_gs_get_param param = {
				.param = DRM_GS_PARAM_VRAM_SIZE,
			};

			fd = ps2_os_open(candidates[i],
					 PS2_O_RDWR | PS2_O_CLOEXEC, 0);
			if (fd < 0)
				continue;
			if (ps2_os_ioctl(fd, DRM_IOCTL_GS_GET_PARAM,
					 &param) == 0 && param.value)
				break;
			ps2_os_close(fd);
			fd = -1;
		}
		if (fd < 0)
			return ps2_drm_fail(-2, "no GS DRM device");
	}

	drm->fd = fd;

	/* KMS requires master; the fbdev in-kernel client does not hold it. */
	if (ps2_os_ioctl(fd, DRM_IOCTL_SET_MASTER, NULL) < 0)
		ps2_drm_fail(-22, "SET_MASTER");

	drm->vram_size = ps2_drm_param(drm, DRM_GS_PARAM_VRAM_SIZE);
	drm->scanout_width = ps2_drm_param(drm, DRM_GS_PARAM_SCANOUT_WIDTH);
	drm->scanout_height = ps2_drm_param(drm, DRM_GS_PARAM_SCANOUT_HEIGHT);
	drm->scanout_fourcc = ps2_drm_param(drm, DRM_GS_PARAM_SCANOUT_FOURCC);

	return 0;
}

void ps2_drm_close(struct ps2_drm *drm)
{
	if (!drm || drm->fd < 0)
		return;
	ps2_os_close(drm->fd);
	drm->fd = -1;
}

unsigned int ps2_drm_param(struct ps2_drm *drm, unsigned int param)
{
	struct drm_gs_get_param args = { .param = param, .value = 0 };

	if (ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_GET_PARAM, &args) < 0)
		return 0;
	return args.value;
}

int ps2_drm_bo_create(struct ps2_drm *drm, unsigned int width,
		      unsigned int height, unsigned int bpp,
		      struct ps2_drm_bo *bo)
{
	struct ps2_drm_create_dumb create = {
		.width = width,
		.height = height,
		.bpp = bpp,
	};
	struct ps2_drm_map_dumb map = { 0 };
	int err;

	ps2_memset(bo, 0, sizeof(*bo));

	err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_CREATE_DUMB, &create);
	if (err < 0)
		return ps2_drm_failf((int)err, "create dumb err%d (%ux%u)",
				     err, width, height);

	bo->handle = create.handle;
	bo->pitch = create.pitch;
	bo->size = create.size;

	map.handle = create.handle;
	err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_MAP_DUMB, &map);
	if (err < 0) {
		ps2_drm_failf((int)err, "map dumb err%d", err);
		goto fail;
	}

	bo->map = ps2_os_mmap(0, bo->size, PS2_PROT_READ | PS2_PROT_WRITE,
			      PS2_MAP_SHARED, drm->fd, map.offset);
	if (!bo->map) {
		ps2_drm_failf(-12, "mmap dumb err%d size%u off%u",
			      ps2_os_errno, bo->size, map.offset);
		err = -12;
		goto fail;
	}

	return 0;

fail:
	ps2_drm_bo_destroy(drm, bo);
	return (int)err;
}

int ps2_drm_bo_create_bytes(struct ps2_drm *drm, size_t bytes,
			    struct ps2_drm_bo *bo)
{
	const unsigned int pitch = 4096;
	const unsigned int rows =
		(unsigned int)((bytes + pitch * 4 - 1) / (pitch * 4));

	return ps2_drm_bo_create(drm, pitch, rows ? rows : 1, 32, bo);
}

void ps2_drm_bo_destroy(struct ps2_drm *drm, struct ps2_drm_bo *bo)
{
	struct ps2_drm_gem_close close = { .handle = bo->handle };
	struct ps2_drm_create_dumb destroy = { .handle = bo->handle };

	if (bo->map)
		ps2_os_munmap(bo->map, bo->size);
	if (bo->handle) {
		ps2_os_ioctl(drm->fd, DRM_IOCTL_GEM_CLOSE, &close);
		ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
	}
	ps2_memset(bo, 0, sizeof(*bo));
}

int ps2_drm_readback(struct ps2_drm *drm, const struct ps2_drm_bo *bo,
		     int x, int y, int width, int height,
		     int dst_x, int dst_y)
{
	struct ps2_drm_accel args = {
		.op = 1,			/* DRM_GS_OP_DOWNLOAD */
		.bo_handle = bo->handle,
		.x = x,
		.y = y,
		.src_x = dst_x,
		.src_y = dst_y,
		.width = width,
		.height = height,
	};
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_ACCEL, &args);

	if (err < 0)
		return ps2_drm_failf((int)err, "readback err%d (%d,%d %dx%d)",
				     err, x, y, width, height);
	return 0;
}

int ps2_drm_resource_create(struct ps2_drm *drm,
			    const struct ps2_drm_bo *bo, unsigned int flags,
			    unsigned int width, unsigned int height,
			    unsigned int psm, unsigned int tbw,
			    unsigned int pitch,
			    unsigned int clut_psm,
			    unsigned int clut_entries,
			    struct ps2_drm_resource *res)
{
	struct drm_gs_resource_create args = {
		.bo_handle = bo->handle,
		.flags = flags,
		.width = width,
		.height = height,
		.psm = psm,
		.tbw = tbw,
		.pitch = pitch,
		.clut_psm = clut_psm,
		.clut_entries = clut_entries,
	};
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_RESOURCE_CREATE, &args);

	if (err < 0)
		return ps2_drm_fail((int)err, "DRM_GS_RESOURCE_CREATE");

	ps2_memset(res, 0, sizeof(*res));
	res->bo_handle = bo->handle;
	res->vram_offset = args.vram_offset;
	res->vram_size = args.vram_size;
	res->psm = psm;
	res->width = width;
	res->height = height;
	res->pitch = pitch ? pitch : width;
	res->clut_psm = clut_psm;
	res->clut_entries = clut_entries;

	if (psm == gs_psm_t8 || psm == gs_psm_t8h) {
		res->tbw = tbw ? tbw : (width + 63) / 64;
	} else if (psm == gs_psm_ct16 || psm == gs_psm_ct16s ||
		   psm == gs_psm_z16 || psm == gs_psm_z16s) {
		res->tbw = tbw ? tbw : (width + 63) / 64;
	} else {
		res->tbw = tbw ? tbw : (width + 63) / 64;
	}

	return 0;
}

int ps2_drm_resource_destroy(struct ps2_drm *drm, uint32_t bo_handle)
{
	struct drm_gs_resource_create args = { .bo_handle = bo_handle };
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_RESOURCE_DESTROY, &args);

	return err < 0 ? (int)err : 0;
}

int ps2_drm_submit(struct ps2_drm *drm, const struct ps2_drm_bo *cmd,
		   unsigned int offset, unsigned int qwords,
		   const uint32_t *resources, unsigned int resource_count,
		   uint32_t target, uint32_t zbuf, unsigned int flags,
		   uint32_t *sequence)
{
	struct drm_gs_submit args = {
		.cmd_handle = cmd->handle,
		.cmd_offset = offset,
		.cmd_qwords = qwords,
		.res_count = resource_count,
		.res_handles = (uint64_t)(uintptr_t)resources,
		.flags = flags,
		.target_handle = target,
		.zbuf_handle = zbuf,
	};
	int err;

	if (resource_count > PS2_DRM_MAX_RESOURCES)
		return ps2_drm_fail(-22, "too many resources");
	if (qwords == 0 || qwords > 0x40000 || (offset & 0xf))
		return ps2_drm_fail(-22, "bad command buffer range");

	err = ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_SUBMIT, &args);
	if (err < 0) {
		const unsigned char *p =
			(const unsigned char *)cmd->map + offset;
		unsigned int w0 = *(const unsigned int *)p;
		unsigned int w1 = *(const unsigned int *)(p + 4);
		unsigned int w2 = *(const unsigned int *)(p + 8);
		unsigned int w3 = *(const unsigned int *)(p + 12);

		return ps2_drm_failf((int)err,
				     "DRM_GS_SUBMIT err%d qw%u %x %x %x %x",
				     err, qwords, w0, w1, w2, w3);
	}

	if (sequence)
		*sequence = args.sequence;
	return 0;
}

int ps2_drm_wait_seq(struct ps2_drm *drm, uint32_t sequence,
		     uint64_t timeout_ns)
{
	struct drm_gs_wait_seq args = {
		.sequence = sequence,
		.timeout_ns = timeout_ns,
	};
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_WAIT_SEQ, &args);

	return err < 0 ? (int)err : 0;
}

int ps2_drm_wait_bo(struct ps2_drm *drm, uint32_t handle,
		    uint64_t timeout_ns)
{
	struct drm_gs_wait_bo args = {
		.handle = handle,
		.timeout_ns = timeout_ns,
	};
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_WAIT_BO, &args);

	return err < 0 ? (int)err : 0;
}

int ps2_drm_bo_mark(struct ps2_drm *drm, uint32_t handle, unsigned int flags)
{
	struct drm_gs_bo_mark args = { .handle = handle, .flags = flags };
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_BO_MARK, &args);

	return err < 0 ? (int)err : 0;
}

/*
 * DRM object ids are small integers handed out by the core idr, so a bounded
 * GETCRTC sweep finds the CRTC without depending on GETRESOURCES.  That
 * matters on this kernel: GETRESOURCES(ids) faults with -EFAULT when it copies
 * the id arrays out, and the CRTC path needs no connector at all.
 */
static uint32_t ps2_drm_crtc_by_getcrtc(struct ps2_drm *drm,
					struct ps2_drm_crtc *cur)
{
	uint32_t id;

	for (id = 1; id <= 255; id++) {
		ps2_memset(cur, 0, sizeof(*cur));
		cur->crtc_id = id;
		if (ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_GETCRTC, cur) < 0)
			continue;
		if (cur->mode_valid && cur->mode.hdisplay && cur->mode.vdisplay)
			return id;
	}

	return 0;
}

/*
 * SETCRTC rejects a mode with count_connectors == 0, so a connector id is
 * mandatory.  Sweep the id space the same way as for the CRTC: ids are small
 * and the first connected connector with modes is the AV multi-out one.
 */
static uint32_t ps2_drm_connector_by_sweep(struct ps2_drm *drm)
{
	struct ps2_drm_get_connector conn;
	uint32_t id;

	for (id = 1; id <= 255; id++) {
		ps2_memset(&conn, 0, sizeof(conn));
		conn.connector_id = id;
		if (ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_GETCONNECTOR,
				 &conn) < 0)
			continue;
		if (conn.connection == DRM_MODE_CONNECTED && conn.count_modes)
			return id;
	}

	return 0;
}

int ps2_drm_mode_probe(struct ps2_drm *drm)
{
	static uint32_t crtcs[8], connectors[8], encoders[8];
	struct ps2_drm_card_res res;
	struct ps2_drm_get_connector conn;
	struct ps2_drm_modeinfo modes[16];
	struct ps2_drm_crtc cur;
	uint32_t connector_id = 0;
	uint32_t crtc_id;
	unsigned int i, ncrtc, nconn, nenc;
	int rejected = 0;
	int err;

	/*
	 * The fbdev client already programmed a mode on the CRTC at boot.  Reuse
	 * it verbatim: SETCRTC with an unchanged mode turns into a plain plane
	 * update, which avoids re-validating timings and avoids a flicker.
	 */
	crtc_id = ps2_drm_crtc_by_getcrtc(drm, &cur);
	if (crtc_id) {
		drm->mode = cur.mode;
		drm->crtc_id = crtc_id;
		drm->connector_id = ps2_drm_connector_by_sweep(drm);
		drm->mode_valid = 1;
		return drm->connector_id ? 0 :
		       ps2_drm_fail(-19, "no connector");
	}

	ps2_memset(&res, 0, sizeof(res));
	ps2_memset(crtcs, 0, sizeof(crtcs));
	ps2_memset(connectors, 0, sizeof(connectors));
	ps2_memset(encoders, 0, sizeof(encoders));

	err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_GETRESOURCES, &res);
	if (err < 0)
		return ps2_drm_failf((int)err, "resources err%d", err);

	res.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
	res.connector_id_ptr = (uint64_t)(uintptr_t)connectors;
	res.encoder_id_ptr = (uint64_t)(uintptr_t)encoders;
	res.count_crtcs = 8;
	res.count_connectors = 8;
	res.count_encoders = 8;

	err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_GETRESOURCES, &res);
	if (err < 0)
		return ps2_drm_failf((int)err, "res ids err%d", err);

	ncrtc = res.count_crtcs;
	nconn = res.count_connectors;
	nenc = res.count_encoders;

	if (!ncrtc)
		return ps2_drm_fail(-19, "no crtc");

	for (i = 0; i < nconn; i++) {
		ps2_memset(&conn, 0, sizeof(conn));
		conn.connector_id = connectors[i];
		err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn);
		if (err < 0 || conn.connection != DRM_MODE_CONNECTED ||
		    !conn.count_modes) {
			rejected++;
			continue;
		}

		if (conn.count_modes > 16)
			conn.count_modes = 16;
		ps2_memset(modes, 0, sizeof(modes));
		conn.modes_ptr = (uint64_t)(uintptr_t)modes;
		err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn);
		if (err < 0)
			continue;

		drm->mode = modes[0];
		drm->connector_id = connectors[i];
		connector_id = connectors[i];
		break;
	}

	if (!connector_id)
		return rejected ? -19 :
		       ps2_drm_fail(-19, "no connected connector");

	drm->crtc_id = crtcs[0];

	if (conn.encoder_id) {
		struct ps2_drm_get_encoder enc;

		ps2_memset(&enc, 0, sizeof(enc));
		enc.encoder_id = conn.encoder_id;
		err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_GETENCODER, &enc);
		if (err == 0 && enc.crtc_id)
			drm->crtc_id = enc.crtc_id;
	}

	(void)nenc;
	drm->mode_valid = 1;

	return 0;
}

int ps2_drm_fill(struct ps2_drm *drm, const struct ps2_drm_bo *bo,
		 int x, int y, int width, int height, uint32_t color)
{
	struct ps2_drm_accel args = {
		.op = 3,			/* DRM_GS_OP_SOLID */
		.bo_handle = bo->handle,
		.x = x,
		.y = y,
		.width = width,
		.height = height,
		.color = color,
	};
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_GS_ACCEL, &args);

	if (err < 0)
		return ps2_drm_failf((int)err, "solid err%d", err);
	return 0;
}

int ps2_drm_page_flip(struct ps2_drm *drm, unsigned int crtc_id,
		      unsigned int fb_id)
{
	struct ps2_drm_page_flip flip = {
		.crtc_id = crtc_id,
		.fb_id = fb_id,
	};
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_PAGE_FLIP, &flip);

	if (err < 0)
		return ps2_drm_failf((int)err, "page flip err%d crtc%u fb%u",
				     err, crtc_id, fb_id);
	return 0;
}

int ps2_drm_add_fb(struct ps2_drm *drm, const struct ps2_drm_bo *bo,
		   unsigned int width, unsigned int height,
		   unsigned int fourcc, unsigned int *fb_id)
{
	struct ps2_drm_fb_cmd2 fb = {
		.width = width,
		.height = height,
		.pixel_format = fourcc,
		.handles = { bo->handle, 0, 0, 0 },
		.pitches = { bo->pitch, 0, 0, 0 },
		.offsets = { 0, 0, 0, 0 },
	};
	int err = ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_ADDFB2, &fb);

	if (err < 0)
		return ps2_drm_fail((int)err, "ADDFB2");

	*fb_id = fb.fb_id;
	return 0;
}

int ps2_drm_rm_fb(struct ps2_drm *drm, unsigned int fb_id)
{
	struct ps2_drm_fb_cmd2 fb = { .fb_id = fb_id };
	int err;

	(void)drm;
	/* No DRM_IOCTL_MODE_RMFB in the UAPI shim; keep the fb alive. */
	(void)fb;
	(void)err;
	return 0;
}

int ps2_drm_set_crtc(struct ps2_drm *drm, unsigned int fb_id)
{
	uint32_t connector = drm->connector_id;
	struct ps2_drm_crtc crtc;

	if (!drm->mode_valid && ps2_drm_mode_probe(drm) < 0)
		return -19;

	/* Re-assert master: the fbdev client may have grabbed it meanwhile. */
	if (ps2_os_ioctl(drm->fd, DRM_IOCTL_SET_MASTER, NULL) < 0)
		return ps2_drm_failf(-22, "master err%d", ps2_os_errno);

	ps2_memset(&crtc, 0, sizeof(crtc));
	crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&connector;
	crtc.count_connectors = connector ? 1 : 0;
	crtc.crtc_id = drm->crtc_id;
	crtc.fb_id = fb_id;
	crtc.mode_valid = 1;
	crtc.mode = drm->mode;

	if (ps2_os_ioctl(drm->fd, DRM_IOCTL_MODE_SETCRTC, &crtc) < 0)
		return ps2_drm_failf(-22, "SETCRTC err%d id%u fb%u m%ux%u",
				     ps2_os_errno, drm->crtc_id, fb_id,
				     crtc.mode.hdisplay, crtc.mode.vdisplay);

	drm->fb_id = fb_id;
	return 0;
}
