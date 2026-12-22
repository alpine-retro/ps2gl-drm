// SPDX-License-Identifier: GPL-2.0
/*
 * gs_triangle - phase-0 smoke test for the PS2 GS display-list UAPI
 *
 * Draws a full-screen clear and one triangle straight into the GS scanout
 * buffer, using the merged UAPI in /shared/linux-mips (commit 95cace303):
 * DRM_GS_RESOURCE_CREATE binds the scanout buffer to GS local memory and
 * DRM_GS_SUBMIT draws into it through target_handle.  Without a depth buffer
 * the driver masks the depth test, which is exactly what this test wants.
 *
 * This must NOT be run against the older display-list UAPI (commit 76f744c8e)
 * or the op-based one in /shared/linux-mips-2d: struct drm_gs_submit differs
 * there and the ioctl will fail with EINVAL.
 *
 * Build on the PS2 (native gcc):
 *
 *     gcc -O2 -mfix-r5900 gs_triangle.c -o gs_triangle -ldrm
 *
 * Build on a cross toolchain (syntax check only, not runnable):
 *
 *     mipsel-linux-gnu-gcc -O2 -fsyntax-only gs_triangle.c
 *
 * Usage:
 *
 *     ./gs_triangle [/dev/dri/card0] [--bench N]
 *
 * The picture stays on screen until something else redraws the scanout
 * buffer, so do not run this while X owns the display.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

/* ------------------------------------------------------------------ */
/* UAPI mirror: include/uapi/drm/gs_drm.h (display-list variant)       */
/* ------------------------------------------------------------------ */

#define DRM_GS_GET_PARAM	0x00
#define DRM_GS_SUBMIT		0x02
#define DRM_GS_RESOURCE_CREATE	0x03
#define DRM_GS_WAIT_SEQ		0x06

#define DRM_GS_PARAM_VRAM_SIZE		0
#define DRM_GS_PARAM_SCANOUT_WIDTH	3
#define DRM_GS_PARAM_SCANOUT_HEIGHT	4
#define DRM_GS_PARAM_SEQUENCE		7

#define DRM_GS_SUBMIT_SYNC		(1 << 0)
#define DRM_GS_RESOURCE_SCANOUT		(1 << 0)
#define DRM_GS_PSM_CT32			0x00

struct drm_gs_get_param {
	uint32_t param;
	uint32_t value;
};

struct drm_gs_resource_create {
	uint32_t bo_handle;
	uint32_t flags;
	uint32_t width;
	uint32_t height;
	uint32_t psm;
	uint32_t tbw;
	uint32_t pitch;
	uint32_t clut_psm;
	uint32_t clut_entries;
	uint32_t vram_offset;
	uint32_t vram_size;
};

struct drm_gs_submit {
	uint32_t cmd_handle;
	uint32_t cmd_offset;
	uint32_t cmd_qwords;
	uint32_t res_count;
	uint64_t res_handles;
	uint32_t flags;
	uint32_t sequence;
	uint32_t target_handle;
	uint32_t zbuf_handle;
};

struct drm_gs_wait_seq {
	uint32_t sequence;
	uint32_t pad;
	uint64_t timeout_ns;
};

#define DRM_IOCTL_GS_GET_PARAM \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_GET_PARAM, struct drm_gs_get_param)
#define DRM_IOCTL_GS_SUBMIT \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_SUBMIT, struct drm_gs_submit)
#define DRM_IOCTL_GS_RESOURCE_CREATE \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_RESOURCE_CREATE, \
		 struct drm_gs_resource_create)
#define DRM_IOCTL_GS_WAIT_SEQ \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_GS_WAIT_SEQ, struct drm_gs_wait_seq)

/* ------------------------------------------------------------------ */
/* GIF / GS packet builder                                             */
/* ------------------------------------------------------------------ */

#define GS_PRIM_POINT		0
#define GS_PRIM_LINE		1
#define GS_PRIM_LINESTRIP	2
#define GS_PRIM_TRIANGLE	3
#define GS_PRIM_TRIANGLESTRIP	4
#define GS_PRIM_TRIANGLEFAN	5
#define GS_PRIM_SPRITE		6

#define GS_REG_PRIM		0x00
#define GS_REG_RGBAQ		0x01
#define GS_REG_XYZ2		0x05
#define GS_REG_XYOFFSET_1	0x18
#define GS_REG_PRMODECONT	0x1a
#define GS_REG_SCISSOR_1	0x40
#define GS_REG_TEST_1		0x47

#define GS_A_D			0x0e	/* packed-mode register descriptor */

struct qw {
	uint64_t lo;
	uint64_t hi;
} __attribute__((aligned(16)));

static uint64_t gs_prim(uint32_t prim, int iip)
{
	return (uint64_t)prim | ((uint64_t)!!iip << 3);
}

static uint64_t gs_test(int ztst)
{
	/* ZTE must always be 1; ZTST=PASS (1) emulates "depth test off". */
	return (uint64_t)1 << 16 | (uint64_t)(ztst & 3) << 17;
}

static uint64_t gs_rgbaq(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
	return (uint64_t)r | (uint64_t)g << 8 | (uint64_t)b << 16 |
	       (uint64_t)a << 24;
}

static uint64_t gs_xyz2(int32_t x, int32_t y, uint32_t z)
{
	/* x and y are 16-bit signed fixed point with 4 fractional bits. */
	return (uint64_t)(uint16_t)(x * 16) |
	       (uint64_t)(uint16_t)(y * 16) << 16 |
	       (uint64_t)z << 32;
}

static uint64_t gs_scissor(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
{
	return (uint64_t)(x0 & 0x7ff) |
	       (uint64_t)(x1 & 0x7ff) << 16 |
	       (uint64_t)(y0 & 0x7ff) << 32 |
	       (uint64_t)(y1 & 0x7ff) << 48;
}

static void gif_tag(struct qw *qw, uint32_t nloop, uint32_t nreg,
		    uint32_t flg, uint32_t eop)
{
	qw->lo = (uint64_t)(nloop & 0x7fff) |
		 (uint64_t)(eop & 1) << 15 |
		 (uint64_t)(flg & 3) << 58 |
		 (uint64_t)(nreg & 0xf) << 60;
	qw->hi = 0;
}

static void gif_ad(struct qw *qw, uint32_t addr, uint64_t data)
{
	qw->lo = data;
	qw->hi = (uint64_t)(addr & 0xff);
}

/* ------------------------------------------------------------------ */
/* DRM plumbing                                                        */
/* ------------------------------------------------------------------ */

static int xioctl(int fd, unsigned long req, void *arg)
{
	int ret = ioctl(fd, req, arg);

	if (ret < 0)
		fprintf(stderr, "ioctl 0x%lx: %s\n", req, strerror(errno));
	return ret;
}

static uint32_t gs_param(int fd, uint32_t param)
{
	struct drm_gs_get_param args = { .param = param, .value = 0 };

	if (xioctl(fd, DRM_IOCTL_GS_GET_PARAM, &args) < 0)
		return 0;
	return args.value;
}

struct dumb {
	uint32_t handle;
	uint32_t pitch;
	uint64_t size;
	void *map;
};

static int dumb_create(int fd, uint32_t width, uint32_t height, struct dumb *d)
{
	struct drm_mode_create_dumb create = {
		.width = width,
		.height = height,
		.bpp = 32,
	};
	struct drm_mode_map_dumb map = { 0 };

	if (xioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) < 0)
		return -1;

	d->handle = create.handle;
	d->pitch = create.pitch;
	d->size = create.size;

	map.handle = create.handle;
	if (xioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map) < 0)
		return -1;

	d->map = mmap(NULL, d->size, PROT_READ | PROT_WRITE, MAP_SHARED,
		      fd, map.offset);
	if (d->map == MAP_FAILED) {
		fprintf(stderr, "mmap: %s\n", strerror(errno));
		return -1;
	}

	return 0;
}

static void dumb_destroy(int fd, struct dumb *d)
{
	struct drm_gem_close close = { .handle = d->handle };

	if (d->map)
		munmap(d->map, d->size);
	xioctl(fd, DRM_IOCTL_GEM_CLOSE, &close);
}

/*
 * Pick a connector/crtc and program a mode with our own framebuffer.  If
 * the driver already has a scanout (fbdev), this replaces it; that is
 * intentional, the test wants a stable buffer it can draw into.
 */
static int set_mode(int fd, uint32_t width, uint32_t height, uint32_t *fb_id,
		    uint32_t *crtc_id, uint32_t *fb_handle, uint32_t *fb_pitch)
{
	drmModeRes *res;
	drmModeConnector *conn = NULL;
	drmModeEncoder *enc;
	uint32_t crtc;
	uint32_t handle = 0, pitch = 0;
	int i, ret = -1;

	res = drmModeGetResources(fd);
	if (!res) {
		fprintf(stderr, "drmModeGetResources: %s\n", strerror(errno));
		return -1;
	}

	for (i = 0; i < res->count_connectors; i++) {
		conn = drmModeGetConnector(fd, res->connectors[i]);
		if (conn && conn->connection == DRM_MODE_CONNECTED &&
		    conn->count_modes > 0)
			break;
		if (conn)
			drmModeFreeConnector(conn);
		conn = NULL;
	}
	if (!conn) {
		fprintf(stderr, "no connected connector with modes\n");
		goto out;
	}

	enc = conn->encoder_id ? drmModeGetEncoder(fd, conn->encoder_id) : NULL;
	crtc = enc && enc->crtc_id ? enc->crtc_id : res->crtcs[0];
	if (enc)
		drmModeFreeEncoder(enc);

	{
		struct dumb fb;

		if (dumb_create(fd, width, height, &fb) < 0)
			goto out;

		uint32_t handles[4] = { fb.handle };
		uint32_t pitches[4] = { fb.pitch };
		uint32_t offsets[4] = { 0 };

		if (drmModeAddFB2(fd, width, height, DRM_FORMAT_XRGB8888,
				  handles, pitches, offsets, fb_id, 0) < 0) {
			fprintf(stderr, "drmModeAddFB2: %s\n", strerror(errno));
			dumb_destroy(fd, &fb);
			goto out;
		}

		/* Keep the BO alive for the lifetime of the process. */
		handle = fb.handle;
		pitch = fb.pitch;

		if (drmModeSetCrtc(fd, crtc, *fb_id, 0, 0,
				   &conn->connector_id, 1, &conn->modes[0]) < 0) {
			fprintf(stderr, "drmModeSetCrtc: %s\n", strerror(errno));
			goto out;
		}

		*crtc_id = crtc;
		*fb_handle = handle;
		*fb_pitch = pitch;
		ret = 0;
	}

out:
	if (conn)
		drmModeFreeConnector(conn);
	drmModeFreeResources(res);
	return ret;
}

/* ------------------------------------------------------------------ */
/* Test display list                                                   */
/* ------------------------------------------------------------------ */

static uint32_t build_list(struct qw *qw, uint32_t width, uint32_t height)
{
	uint32_t n = 0;

	/* Packet 1: clear the screen with a dark blue triangle strip. */
	gif_tag(&qw[n++], 9, 1, 0 /* PACKED */, 1);
	gif_ad(&qw[n++], GS_REG_PRIM,
	       gs_prim(GS_PRIM_TRIANGLESTRIP, 0));
	gif_ad(&qw[n++], GS_REG_TEST_1, gs_test(1 /* PASS */));
	gif_ad(&qw[n++], GS_REG_XYOFFSET_1, 0);
	gif_ad(&qw[n++], GS_REG_SCISSOR_1,
	       gs_scissor(0, 0, width - 1, height - 1));
	gif_ad(&qw[n++], GS_REG_RGBAQ, gs_rgbaq(0x00, 0x00, 0x40, 0x80));
	gif_ad(&qw[n++], GS_REG_XYZ2, gs_xyz2(0, 0, 0));
	gif_ad(&qw[n++], GS_REG_XYZ2, gs_xyz2((int32_t)width, 0, 0));
	gif_ad(&qw[n++], GS_REG_XYZ2, gs_xyz2(0, (int32_t)height, 0));
	gif_ad(&qw[n++], GS_REG_XYZ2,
	       gs_xyz2((int32_t)width, (int32_t)height, 0));

	/* Packet 2: a red triangle.  GS state persists between packets. */
	gif_tag(&qw[n++], 5, 1, 0 /* PACKED */, 1);
	gif_ad(&qw[n++], GS_REG_PRIM, gs_prim(GS_PRIM_TRIANGLE, 0));
	gif_ad(&qw[n++], GS_REG_RGBAQ, gs_rgbaq(0xff, 0x00, 0x00, 0x80));
	gif_ad(&qw[n++], GS_REG_XYZ2, gs_xyz2(100, 100, 0));
	gif_ad(&qw[n++], GS_REG_XYZ2, gs_xyz2(300, 100, 0));
	gif_ad(&qw[n++], GS_REG_XYZ2, gs_xyz2(100, 300, 0));

	return n;
}

static int submit(int fd, struct dumb *cmd, uint32_t qwords, uint32_t target,
		  int sync, uint32_t *seq)
{
	struct drm_gs_submit args = {
		.cmd_handle = cmd->handle,
		.cmd_offset = 0,
		.cmd_qwords = qwords,
		.res_count = 0,
		.res_handles = 0,
		.flags = sync ? DRM_GS_SUBMIT_SYNC : 0,
		.target_handle = target,
		.zbuf_handle = 0,
	};

	if (xioctl(fd, DRM_IOCTL_GS_SUBMIT, &args) < 0)
		return -1;
	if (seq)
		*seq = args.sequence;
	return 0;
}

static int bind_scanout(int fd, uint32_t handle, uint32_t width, uint32_t height,
			uint32_t pitch)
{
	struct drm_gs_resource_create args = {
		.bo_handle = handle,
		.flags = DRM_GS_RESOURCE_SCANOUT,
		.width = width,
		.height = height,
		.psm = DRM_GS_PSM_CT32,
		.tbw = 0,
		.pitch = pitch,
	};

	if (xioctl(fd, DRM_IOCTL_GS_RESOURCE_CREATE, &args) < 0)
		return -1;

	printf("scanout bound: vram offset %u size %u\n",
	       args.vram_offset, args.vram_size);

	return 0;
}

static int wait_seq(int fd, uint32_t seq)
{
	struct drm_gs_wait_seq args = { .sequence = seq };

	return xioctl(fd, DRM_IOCTL_GS_WAIT_SEQ, &args);
}

static uint64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

/* A single NOP packet: one tag, one A+D to the NOP register. */
static uint32_t build_nop(struct qw *qw)
{
	gif_tag(&qw[0], 1, 1, 0, 1);
	gif_ad(&qw[1], 0x7f /* NOP */, 0);
	return 2;
}

int main(int argc, char **argv)
{
	const char *device = "/dev/dri/card0";
	int bench = 0;
	uint32_t width, height, fb_id = 0, crtc_id = 0, seq = 0;
	uint32_t fb_handle = 0, fb_pitch = 0;
	struct dumb cmd;
	int fd, i;

	if (argc > 1 && strcmp(argv[1], "--bench") != 0)
		device = argv[1];
	for (i = 1; i < argc; i++)
		if (!strcmp(argv[i], "--bench") && i + 1 < argc)
			bench = atoi(argv[++i]);

	fd = open(device, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", device, strerror(errno));
		return 1;
	}

	printf("device: %s\n", device);
	printf("VRAM: %u bytes\n", gs_param(fd, DRM_GS_PARAM_VRAM_SIZE));

	width = gs_param(fd, DRM_GS_PARAM_SCANOUT_WIDTH);
	height = gs_param(fd, DRM_GS_PARAM_SCANOUT_HEIGHT);
	if (!width || !height) {
		width = 640;
		height = 480;
	}
	printf("scanout: %ux%u\n", width, height);

	if (!bench) {
		if (set_mode(fd, width, height, &fb_id, &crtc_id,
			     &fb_handle, &fb_pitch) < 0) {
			fprintf(stderr, "warning: could not set a mode; "
					"drawing into whatever is bound\n");
			fb_handle = 0;
		} else if (bind_scanout(fd, fb_handle, width, height,
					fb_pitch) < 0) {
			fprintf(stderr, "bind scanout: %s\n", strerror(errno));
			return 1;
		}
	}

	if (dumb_create(fd, 1024, 16, &cmd) < 0)
		return 1;

	{
		struct qw *list = cmd.map;
		uint32_t qwords = build_list(list, width, height);

		printf("display list: %u qwords (%u bytes)\n",
		       qwords, qwords * 16);

		if (submit(fd, &cmd, qwords, fb_handle, 1, &seq) < 0)
			return 1;
		printf("submitted sequence %u\n", seq);
	}

	if (bench > 0) {
		struct qw *list = cmd.map;
		uint32_t qwords = build_nop(list);
		uint64_t t0, t1;

		/* Warm up. */
		for (i = 0; i < 10; i++)
			submit(fd, &cmd, qwords, 0, 0, NULL);

		t0 = now_ns();
		for (i = 0; i < bench; i++)
			if (submit(fd, &cmd, qwords, 0, 0, &seq) < 0)
				break;
		t1 = now_ns();

		/* Submission is asynchronous; wait so the GPU drains. */
		if (i == bench)
			wait_seq(fd, seq);

		if (i == bench)
			printf("bench: %d submits, %.2f us/submit (%.2f ksub/s)\n",
			       bench, (double)(t1 - t0) / bench / 1000.0,
			       (double)bench * 1000.0 / ((t1 - t0) / 1000.0));
	}

	dumb_destroy(fd, &cmd);
	if (!bench) {
		printf("triangle on screen; press Ctrl-C to exit\n");
		sleep(3);
	}
	close(fd);
	return 0;
}
