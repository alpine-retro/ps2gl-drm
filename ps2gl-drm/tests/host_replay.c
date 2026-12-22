// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host replay of the ps2gl DRM backend.
 *
 * A stub DRM platform records what the library would submit, then applies the
 * kernel's own validation rules (gs_validate_commands) to the finished
 * display list.  This reproduces driver rejections without booting the
 * emulator, so packet-layout bugs can be fixed in seconds.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "GL/gl.h"
#include "GL/ps2gl.h"
#include "ps2gl_drm/ps2_platform.h"
#include "ps2gl_drm/ps2_drm.h"
#include "ps2gl_drm/ps2gl_drm.h"

/* KMS ioctl numbers, mirrored from libdrm_ps2/ps2_drm.c. */
#define DRM_IOCTL_GEM_CLOSE		DRM_IOW(0x09, struct ps2_drm_gem_close)
#define DRM_IOCTL_SET_MASTER		DRM_IO(0x1e)
#define DRM_IOCTL_MODE_GETCRTC		DRM_IOWR(0xA1, struct ps2_drm_crtc)
#define DRM_IOCTL_MODE_SETCRTC		DRM_IOWR(0xA2, struct ps2_drm_crtc)
#define DRM_IOCTL_MODE_CREATE_DUMB	\
	DRM_IOWR(0xB2, struct ps2_drm_create_dumb)
#define DRM_IOCTL_MODE_MAP_DUMB		\
	DRM_IOWR(0xB3, struct ps2_drm_map_dumb)
#define DRM_IOCTL_MODE_DESTROY_DUMB	\
	DRM_IOWR(0xB4, struct ps2_drm_create_dumb)
#define DRM_IOCTL_MODE_ADDFB2		\
	DRM_IOWR(0xB8, struct ps2_drm_fb_cmd2)
struct fake_page_flip {
	uint32_t crtc_id;
	uint32_t fb_id;
	uint32_t flags;
	uint32_t reserved;
	uint64_t user_data;
};
#define DRM_IOCTL_MODE_PAGE_FLIP	\
	DRM_IOWR(0xB0, struct fake_page_flip)

/* ------------------------------------------------------------------ */
/* fake DRM                                                           */
/* ------------------------------------------------------------------ */

#define MAX_BO 64
#define MAX_RES 32

struct fake_bo {
	unsigned int handle;
	unsigned int pitch;
	unsigned int size;
	unsigned char *map;
};

struct fake_res {
	unsigned int handle;
	unsigned int psm;
	unsigned int tbw;
	unsigned int width;
	unsigned int height;
	unsigned int clut_entries;
	int valid;
};

static struct fake_bo bos[MAX_BO];
static int nbo;
static struct fake_res ress[MAX_RES];
static int nres;
static int next_handle = 40;
static unsigned int pending_map;
static unsigned int vram_word = 307200;
static int submit_count;

int ps2_os_errno;
void *ps2_mem_alloc(size_t bytes) { return malloc(bytes); }
void ps2_mem_free(void *p) { free(p); }
void *ps2_mem_zalloc(size_t bytes) { return calloc(1, bytes); }

int ps2_os_open(const char *path, int flags, int mode)
{
	(void)path; (void)flags; (void)mode;
	return 7;
}

int ps2_os_close(int fd) { (void)fd; return 0; }

static struct fake_bo *bo_by_handle(unsigned int handle)
{
	int i;

	for (i = 0; i < nbo; i++)
		if (bos[i].handle == handle)
			return &bos[i];
	return NULL;
}

/* ------------------------------------------------------------------ */
/* kernel validation, copied from drivers/gpu/drm/gs/gs_cmd.c        */
/* ------------------------------------------------------------------ */

static int addr_allowed(unsigned char a)
{
	if (a <= 0x0a) return 1;
	if (a >= 0x0c && a <= 0x1c) return 1;
	if (a == 0x22) return 1;
	if (a >= 0x34 && a <= 0x37) return 1;
	if (a == 0x3b || a == 0x3d || a == 0x3f) return 1;
	if (a >= 0x40 && a <= 0x4b) return 1;
	if (a >= 0x50 && a <= 0x54) return 1;
	if (a == 0x7f) return 1;
	return 0;
}

struct vctx {
	const struct fake_res *res;
	unsigned int res_count;
	int bitblt_valid;
	int trx_active;
	unsigned int trx_rrw, trx_rrh;
	size_t trx_expected, trx_sent;
	unsigned int dpsm;
	const struct fake_res *dst_res;
};

static const struct fake_res *slot_res(struct vctx *c, unsigned int slot)
{
	return slot < c->res_count ? &c->res[slot] : NULL;
}

static int patch_tex0(struct vctx *c, uint64_t v)
{
	unsigned int tbp0 = v & 0x3fff;
	unsigned int tbw = (v >> 14) & 0x3f;
	unsigned int psm = (v >> 20) & 0x3f;
	unsigned int cbp = (v >> 37) & 0x3fff;

	if (!(tbp0 & 0x2000))
		return -1;	/* -EPERM */

	if (tbp0 & 0x1000) {	/* CLUT marker */
		unsigned int slot = tbp0 & 0xfff;
		const struct fake_res *r = slot_res(c, slot);

		if (!r || !r->valid || !r->clut_entries)
			return -22;
		return 0;
	}

	{
		unsigned int slot = tbp0 & 0xfff;
		const struct fake_res *r = slot_res(c, slot);

		if (!r || !r->valid)
			return -22;
		if (psm != r->psm || tbw != r->tbw)
			return -22;
		if (cbp && !(cbp & 0x1000))
			return -1;
	}
	return 0;
}

static int patch_bitblt(struct vctx *c, uint64_t v)
{
	unsigned int sbp = v & 0x3fff;
	unsigned int dbp = (v >> 32) & 0x3fff;
	unsigned int dbw = (v >> 48) & 0x3f;
	unsigned int dpsm = (v >> 56) & 0x3f;
	unsigned int spsm = (v >> 24) & 0x3f;

	c->bitblt_valid = 1;
	c->dst_res = NULL;

	if (sbp & 0x2000)
		return -22;	/* source uploads are not used */

	if (dbp & 0x2000) {
		unsigned int slot = dbp & 0xfff;
		const struct fake_res *r = slot_res(c, slot);

		if (!r || !r->valid) {
			printf("bitblt: dbp 0x%x slot %u missing\n", dbp, slot);
			return -22;
		}
		if (dpsm != r->psm || dbw != r->tbw) {
			printf("bitblt: dbp 0x%x slot %u psm %u/%u tbw %u/%u\n",
			       dbp, slot, dpsm, r->psm, dbw, r->tbw);
			return -22;
		}
		c->dst_res = r;
		c->dpsm = dpsm;
		return 0;
	}
	if (dbp)
		return -1;
	return 0;
}

static int apply_reg(struct vctx *c, unsigned char addr, uint64_t v)
{
	switch (addr) {
	case 0x06:
	case 0x07:
		return patch_tex0(c, v);
	case 0x50:
		return patch_bitblt(c, v);
	case 0x51:
		return 0;
	case 0x52:
		if (!c->bitblt_valid)
			return -22;
		c->trx_rrw = v & 0xffff;
		c->trx_rrh = (v >> 16) & 0xffff;
		{
			unsigned int bpp = c->dpsm == 2 ? 2 : 4;

			c->trx_expected = (size_t)c->trx_rrw * c->trx_rrh * bpp;
		}
		return 0;
	case 0x53:
		{
			unsigned int xdir = v & 3;

			if (xdir == 0) {	/* host -> local */
				if (!c->bitblt_valid || !c->trx_rrw || !c->dst_res)
					return -22;
				c->trx_active = 1;
				c->trx_sent = 0;
				return 0;
			}
			if (xdir == 2) {	/* local -> host unsupported */
				return -95;
			}
			return 0;
		}
	}
	return 0;
}

static unsigned int packet_qwords(const uint64_t *q, unsigned int avail,
				  unsigned int *flg_out)
{
	uint64_t tag0 = q[0];
	unsigned int nloop = (unsigned int)(tag0 & 0x7fff);
	unsigned int flg = (unsigned int)((tag0 >> 58) & 3);
	unsigned int nreg = (unsigned int)((tag0 >> 60) & 0xf);
	unsigned int data;

	*flg_out = flg;
	switch (flg) {
	case 0: data = nloop * (nreg ? nreg : 16); break;
	case 1: data = nloop * ((nreg ? nreg : 16) + 1) / 2; break;
	case 2: data = nloop; break;
	default: return 0;
	}
	if (data > avail - 1)
		return 0;
	return 1 + data;
}

static int validate(const struct fake_res *res, unsigned int res_count,
		    const uint64_t *q, unsigned int qwords)
{
	struct vctx c = { .res = res, .res_count = res_count };
	unsigned int i = 0, pkt = 0;

	while (i < qwords) {
		unsigned int flg = 0, pq = packet_qwords(&q[2 * i], qwords - i,
							 &flg);
		uint64_t tag0 = q[2 * i], tag1 = q[2 * i + 1];
		unsigned int nloop = (unsigned int)(tag0 & 0x7fff);
		unsigned int nreg = (unsigned int)((tag0 >> 60) & 0xf);
		unsigned int u, k;
		int err = 0;

		if (!pq) {
			printf("validate: packet %u truncated at unit %u (tag %016llx flg %u nloop %u nreg %u avail %u)\n",
			       pkt, i, (unsigned long long)tag0, flg,
			       nloop, nreg, qwords - i);
			return -22;
			}

		if (flg == 0) {
			unsigned int count = nloop * (nreg ? nreg : 16);

			for (u = 0; u < count; u++) {
				unsigned char a = (unsigned char)
					(q[2 * (i + 1 + u) + 1] & 0xff);

				if (!addr_allowed(a)) {
					printf("validate: pkt%u packed addr 0x%02x at unit %u -> EPERM\n",
					       pkt, a, i + 1 + u);
					return -1;
				}
				err = apply_reg(&c, a, q[2 * (i + 1 + u)]);
				if (err) {
					printf("validate: pkt%u packed addr 0x%02x unit %u -> %d\n",
					       pkt, a, i + 1 + u, err);
					return err;
				}
			}
		} else if (flg == 1) {
			unsigned int qpw = ((nreg ? nreg : 16) + 1) / 2;

			for (u = 0; u < nloop; u++) {
				for (k = 0; k < qpw; k++) {
					uint64_t unit = q[2 * (i + 1 + u * qpw + k)];
					unsigned int d0 = (unsigned int)
						((tag1 >> (4 * (2 * k))) & 0xf);
					unsigned int d1 = (unsigned int)
						((tag1 >> (4 * (2 * k + 1))) & 0xf);

					if (d0 != 0xf) {
						if (!addr_allowed(d0)) {
							printf("validate: pkt%u reglist d0 0x%x -> EPERM\n",
							       pkt, d0);
							return -1;
						}
						apply_reg(&c, d0,
							  unit & 0xffffffffu);
					}
					if (d1 != 0xf) {
						if (!addr_allowed(d1)) {
							printf("validate: pkt%u reglist d1 0x%x -> EPERM\n",
							       pkt, d1);
							return -1;
						}
						apply_reg(&c, d1,
							  unit >> 32);
					}
				}
			}
		} else {
			if (!c.trx_active) {
				printf("validate: pkt%u image without transfer\n",
				       pkt);
				return -22;
			}
			c.trx_sent += (size_t)nloop * 16;
		}

		i += pq;
		pkt++;
	}

	if (c.trx_active && c.trx_sent < c.trx_expected) {
		printf("validate: short transfer %zu of %zu bytes\n",
		       c.trx_sent, c.trx_expected);
		return -22;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* ioctl stubs                                                        */
/* ------------------------------------------------------------------ */

long ps2_os_ioctl(int fd, unsigned long request, void *arg)
{
	(void)fd;

	if (request == DRM_IOCTL_GS_GET_PARAM) {
		struct drm_gs_get_param *p = arg;

		switch (p->param) {
		case DRM_GS_PARAM_VRAM_SIZE: p->value = 4 * 1024 * 1024; break;
		case DRM_GS_PARAM_VRAM_FREE: p->value = 2965504; break;
		case DRM_GS_PARAM_SCANOUT_WIDTH: p->value = 640; break;
		case DRM_GS_PARAM_SCANOUT_HEIGHT: p->value = 480; break;
		default: p->value = 1; break;
		}
		return 0;
	}
	if (request == DRM_IOCTL_SET_MASTER)
		return 0;
	if (request == DRM_IOCTL_MODE_CREATE_DUMB) {
		struct ps2_drm_create_dumb *d = arg;

		d->handle = (unsigned int)next_handle++;
		d->pitch = (d->width * d->bpp + 7) / 8;
		d->size = d->pitch * d->height;
		bos[nbo].handle = d->handle;
		bos[nbo].pitch = d->pitch;
		bos[nbo].size = d->size;
		bos[nbo].map = NULL;
		nbo++;
		return 0;
	}
	if (request == DRM_IOCTL_MODE_MAP_DUMB) {
		struct ps2_drm_map_dumb *m = arg;

		m->offset = 0;
		pending_map = m->handle;
		return 0;
	}
	if (request == DRM_IOCTL_MODE_DESTROY_DUMB ||
	    request == DRM_IOCTL_GEM_CLOSE)
		return 0;
	if (request == DRM_IOCTL_GS_RESOURCE_CREATE) {
		struct drm_gs_resource_create *r = arg;

		if (nres < MAX_RES) {
			ress[nres].handle = r->bo_handle;
			ress[nres].psm = r->psm;
			ress[nres].tbw = r->tbw;
			ress[nres].width = r->width;
			ress[nres].height = r->height;
			ress[nres].clut_entries = r->clut_entries;
			ress[nres].valid = 1;
			nres++;
		}
		r->vram_offset = vram_word;
		r->vram_size = r->width * r->height * 4;
		vram_word += r->width * r->height;
		return 0;
	}
	if (request == DRM_IOCTL_GS_ACCEL)
		return 0;
	if (request == DRM_IOCTL_GS_WAIT_SEQ ||
	    request == DRM_IOCTL_GS_WAIT_BO ||
	    request == DRM_IOCTL_GS_BO_MARK)
		return 0;
	if (request == DRM_IOCTL_MODE_ADDFB2) {
		struct ps2_drm_fb_cmd2 *f = arg;

		f->fb_id = 42;
		return 0;
	}
	if (request == DRM_IOCTL_MODE_SETCRTC ||
	    request == DRM_IOCTL_MODE_PAGE_FLIP)
		return 0;
	if (request == DRM_IOCTL_GS_SUBMIT) {
		struct drm_gs_submit *s = arg;
		struct fake_bo *bo = bo_by_handle(s->cmd_handle);
		const uint32_t *handles = (const uint32_t *)(uintptr_t)s->res_handles;
		struct fake_res selected[MAX_RES];
		unsigned int i, count = 0;

		printf("submit %d: qwords %u res %u target %u zbuf %u\n",
		       submit_count, s->cmd_qwords, s->res_count,
		       s->target_handle, s->zbuf_handle);
		if (!bo || !bo->map) {
			printf("submit: no command buffer\n");
			return -14;
			}
		for (i = 0; i < s->res_count && i < MAX_RES; i++) {
			struct fake_res *r = NULL;
			unsigned int j;

			for (j = 0; j < (unsigned int)nres; j++)
				if (ress[j].handle == handles[i])
					r = &ress[j];
			if (!r) {
				printf("submit: resource %u not bound\n",
				       handles[i]);
				return -22;
			}
			selected[count++] = *r;
		}
		submit_count++;
		return validate(selected, count,
				(const uint64_t *)(bo->map + s->cmd_offset),
				s->cmd_qwords);
	}
	printf("ioctl: unknown request 0x%08lx\n", request);
	return -22;
}

void *ps2_os_mmap(uintptr_t addr, size_t length, int prot, int flags, int fd,
		  size_t offset)
{
	struct fake_bo *bo = bo_by_handle(pending_map);
	(void)addr; (void)prot; (void)flags; (void)fd; (void)offset;

	if (!bo)
		return NULL;
	bo->map = calloc(1, length ? length : 1);
	return bo->map;
}

int ps2_os_munmap(void *addr, size_t length)
{
	(void)addr; (void)length;
	return 0;
}

long ps2_os_write(int fd, const void *buf, size_t length)
{
	(void)fd; (void)buf; (void)length;
	return 0;
}

/* ------------------------------------------------------------------ */
/* replay                                                             */
/* ------------------------------------------------------------------ */

static unsigned char checker[64 * 64 * 4];

static void make_checker(void)
{
	int x, y;

	for (y = 0; y < 64; y++)
		for (x = 0; x < 64; x++) {
			unsigned char *p = &checker[(y * 64 + x) * 4];

			p[0] = (unsigned char)((x ^ y) & 1 ? 255 : 30);
			p[1] = (unsigned char)(x * 4);
			p[2] = (unsigned char)(y * 4);
			p[3] = 255;
		}
}

int main(void)
{
	pgl_area_handle_t fb0, zbuf;
	GLuint texture;
	int i;

	if (pglInit(4096, 16384) != 0) {
		printf("pglInit failed: %s\n", pglGetDrmError());
		return 1;
	}
	fb0 = pglCreateGsMemArea(640, 480, 0x00);
	zbuf = pglCreateGsMemArea(640, 480, 0x32);
	printf("areas %u %u\n", fb0, zbuf);
	pglSetDrawBuffers(0, fb0, 0, zbuf);

	make_checker();
	glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA,
		     GL_UNSIGNED_BYTE, checker);
	glEnable(GL_TEXTURE_2D);
	glEnable(GL_DEPTH_TEST);

	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glFrustum(-1.3f, 1.3f, -1.0f, 1.0f, 1.0f, 12.0f);
	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();
	glTranslatef(0.0f, 0.0f, -4.0f);

	glClearColor(0.04f, 0.06f, 0.12f, 1.0f);
	glClearDepth(1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	glBegin(GL_TRIANGLE_STRIP);
	for (i = 0; i < 4; i++) {
		GLfloat x = (i == 0 || i == 3) ? -1.0f : 1.0f;
		GLfloat y = (i < 2) ? -1.0f : 1.0f;

		glTexCoord2f(i < 2 ? 0.0f : 1.0f, (i & 1) ? 1.0f : 0.0f);
		glVertex3f(x, y, 0.0f);
	}
	glEnd();

	pglSwapBuffers();
	printf("done, submissions %d\n", submit_count);
	return 0;
}
