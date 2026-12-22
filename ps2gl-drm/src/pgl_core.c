// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * ps2gl-drm core: device bring-up, VRAM areas, display plumbing, state
 * derivation and submission.
 *
 * VRAM policy: the kernel owns GS local memory, so an "area" is one GEM
 * buffer bound to one page-aligned VRAM block.  ps2gl's page-numbered slots
 * are kept as budget pools for source compatibility, but they no longer
 * decide placement - that is the driver's job.
 */

#include <stddef.h>
#include <stdint.h>

#include "pgl_internal.h"
#include "ps2gl_drm/ps2_platform.h"
#include "ps2gl_drm/ps2gl_drm.h"

float pgl_sqrtf(float x);

struct pgl_ctx pgl;

/* ------------------------------------------------------------------ */
/* pixel storage modes                                                */
/* ------------------------------------------------------------------ */

static unsigned int pgl_psm_bpp(unsigned int psm)
{
	switch (psm) {
	case gs_psm_ct32:
	case gs_psm_z32:
	case gs_psm_z24:
		return 4;
	case gs_psm_ct24:
	case gs_psm_gpu24:
		return 3;
	case gs_psm_ct16:
	case gs_psm_ct16s:
	case gs_psm_z16:
	case gs_psm_z16s:
		return 2;
	case gs_psm_t8:
	case gs_psm_t8h:
		return 1;
	default:
		return 0;
	}
}

static unsigned int pgl_psm_page_width(unsigned int psm)
{
	switch (psm) {
	case gs_psm_t8:
	case gs_psm_t8h:
	case gs_psm_t4:
		return 128;
	default:
		return 64;
	}
}

static unsigned int pgl_psm_page_height(unsigned int psm)
{
	switch (psm) {
	case gs_psm_ct32:
	case gs_psm_ct24:
	case gs_psm_z32:
	case gs_psm_z24:
		return 32;
	case gs_psm_t4:
		return 128;
	default:
		return 64;
	}
}

static unsigned int pgl_psm_pages(unsigned int psm, int width, int height)
{
	unsigned int pw = pgl_psm_page_width(psm);
	unsigned int ph = pgl_psm_page_height(psm);

	return ((unsigned int)width + pw - 1) / pw *
	       ((unsigned int)height + ph - 1) / ph;
}

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

struct pgl_area *pgl_area_get(pgl_area_handle_t handle)
{
	struct pgl_area *area;

	if (handle == 0 || handle > PGL_MAX_AREAS)
		return NULL;
	area = &pgl.areas[handle - 1];
	return area->used ? area : NULL;
}

static int pgl_area_is_scanout(unsigned int psm)
{
	return psm == 0x00 || psm == 0x01 || psm == 0x02;
}

static struct pgl_area *pgl_area_new(int width, int height, unsigned int psm)
{
	struct pgl_area *area;
	unsigned int bpp = pgl_psm_bpp(psm);
	unsigned int tbw;
	unsigned int i;
	int err;

	if (!bpp || width <= 0 || height <= 0)
		return NULL;
	if (width > 2048 || height > 2048)
		return NULL;

	for (i = 0; i < PGL_MAX_AREAS; i++)
		if (!pgl.areas[i].used)
			break;
	if (i == PGL_MAX_AREAS) {
		pgl.error = GL_OUT_OF_MEMORY;
		return NULL;
	}

	area = &pgl.areas[i];
	ps2_memset(area, 0, sizeof(*area));
	area->width = width;
	area->height = height;
	area->psm = psm;
	area->bpp = bpp;
	area->pages = pgl_psm_pages(psm, width, height);

	err = ps2_drm_bo_create(&pgl.drm, (unsigned int)width,
				(unsigned int)height, bpp * 8, &area->bo);
	if (err < 0) {
		pgl.error = GL_OUT_OF_MEMORY;
		return NULL;
	}

	area->pitch = area->bo.pitch;
	tbw = ((unsigned int)width + 63) / 64;
	area->tbw = tbw;

	/*
	 * Scanout buffers are marked resident: the GS renders into them, so the
	 * kernel must not upload the stale CPU-side copy on plane updates.
	 */
	err = ps2_drm_resource_create(&pgl.drm, &area->bo,
				      pgl_area_is_scanout(psm) ? 1u : 0u,
				      (unsigned int)width,
				      (unsigned int)height, psm, tbw,
				      area->pitch,
				      psm == gs_psm_t8 ? gs_psm_ct32 : 0,
				      psm == gs_psm_t8 ? 256 : 0,
				      &area->res);
	if (err < 0) {
		ps2_drm_bo_destroy(&pgl.drm, &area->bo);
		pgl.error = GL_OUT_OF_MEMORY;
		return NULL;
	}

	area->used = 1;
	return area;
}

static void pgl_area_delete(struct pgl_area *area)
{
	if (!area || !area->used)
		return;
	if (area->bo.handle)
		ps2_drm_resource_destroy(&pgl.drm, area->bo.handle);
	ps2_drm_bo_destroy(&pgl.drm, &area->bo);
	ps2_memset(area, 0, sizeof(*area));
}

/* ------------------------------------------------------------------ */
/* init                                                               */
/* ------------------------------------------------------------------ */

static void pgl_defaults(void)
{
	int i;

	pgl.depth_func = GL_LESS;
	pgl.blend_src = GL_SRC_ALPHA;
	pgl.blend_dst = GL_ONE_MINUS_SRC_ALPHA;
	pgl.alpha_func = GL_ALWAYS;
	pgl.cull_face = GL_BACK;
	pgl.front_face = GL_CCW;
	pgl.shade_model = GL_SMOOTH;
	pgl.tex_env = GL_MODULATE;
	pgl.dither = 1;
	pgl.alpha_ref = 0.0f;
	pgl.depth_range[0] = 0.0f;
	pgl.depth_range[1] = 1.0f;
	pgl.clear_color[0] = 0.0f;
	pgl.clear_color[1] = 0.0f;
	pgl.clear_color[2] = 0.0f;
	pgl.clear_color[3] = 0.0f;
	pgl.clear_depth = 1.0f;

	pgl.cur_color[0] = pgl.cur_color[1] = pgl.cur_color[2] =
		pgl.cur_color[3] = 1.0f;
	pgl.cur_normal[0] = pgl.cur_normal[1] = 0.0f;
	pgl.cur_normal[2] = 1.0f;
	pgl.cur_tex[0] = pgl.cur_tex[1] = 0.0f;

	for (i = 0; i < 3; i++) {
		pgl.matrices[i].depth = 0;
		pgl_matrix_identity(pgl.matrices[i].m[0]);
	}

	pgl.lm_ambient[0] = pgl.lm_ambient[1] = pgl.lm_ambient[2] = 0.2f;
	pgl.lm_ambient[3] = 1.0f;
	pgl.mat_ambient[0] = pgl.mat_ambient[1] = pgl.mat_ambient[2] = 0.2f;
	pgl.mat_ambient[3] = 1.0f;
	pgl.mat_diffuse[0] = pgl.mat_diffuse[1] = pgl.mat_diffuse[2] = 0.8f;
	pgl.mat_diffuse[3] = 1.0f;
	pgl.mat_specular[0] = pgl.mat_specular[1] = pgl.mat_specular[2] = 0.0f;
	pgl.mat_specular[3] = 1.0f;
	pgl.mat_emission[0] = pgl.mat_emission[1] = pgl.mat_emission[2] = 0.0f;
	pgl.mat_emission[3] = 1.0f;
	pgl.mat_shininess = 0.0f;

	for (i = 0; i < PGL_MAX_LIGHTS; i++) {
		pgl.lights[i].position[0] = 0.0f;
		pgl.lights[i].position[1] = 0.0f;
		pgl.lights[i].position[2] = 1.0f;
		pgl.lights[i].position[3] = 0.0f;
		pgl.lights[i].ambient[0] = pgl.lights[i].ambient[1] =
			pgl.lights[i].ambient[2] = 0.0f;
		pgl.lights[i].ambient[3] = 1.0f;
		pgl.lights[i].diffuse[0] = pgl.lights[i].diffuse[1] =
			pgl.lights[i].diffuse[2] = 1.0f;
		pgl.lights[i].diffuse[3] = 1.0f;
		pgl.lights[i].specular[0] = pgl.lights[i].specular[1] =
			pgl.lights[i].specular[2] = 1.0f;
		pgl.lights[i].specular[3] = 1.0f;
		pgl.lights[i].kc = 1.0f;
		pgl.lights[i].kl = 0.0f;
		pgl.lights[i].kq = 0.0f;
		pgl.lights[i].spot_cutoff = 180.0f;
		pgl.lights[i].spot_exponent = 0.0f;
	}

	pgl.gs.dirty = GS_DIRTY_ALL;
	pgl.viewport[0] = 0.0f;
	pgl.viewport[1] = 0.0f;
	pgl.viewport[2] = (GLfloat)(pgl.width ? pgl.width : 640);
	pgl.viewport[3] = (GLfloat)(pgl.height ? pgl.height : 448);
	pgl.scissor_box[0] = 0.0f;
	pgl.scissor_box[1] = 0.0f;
	pgl.scissor_box[2] = pgl.viewport[2];
	pgl.scissor_box[3] = pgl.viewport[3];
}

int pglInit(int immBufferVertexSize, int immDrawBufferQwordSize)
{
	size_t bytes;
	int err;

	if (pgl.inited)
		return 0;

	ps2_memset(&pgl, 0, sizeof(pgl));
	pgl.error = GL_NO_ERROR;

	(void)immBufferVertexSize;

	err = ps2_drm_open(&pgl.drm, NULL);
	if (err < 0) {
		pgl.error = GL_OUT_OF_MEMORY;
		return 1;
	}

	bytes = (size_t)(immDrawBufferQwordSize > 0 ?
			 immDrawBufferQwordSize : 4096) * 16;
	if (bytes < 64 * 1024)
		bytes = 64 * 1024;
	if (bytes > 1024 * 1024)
		bytes = 1024 * 1024;

	err = ps2_drm_bo_create_bytes(&pgl.drm, bytes, &pgl.cmd_bo);
	if (err < 0) {
		ps2_drm_close(&pgl.drm);
		pgl.error = GL_OUT_OF_MEMORY;
		return 1;
	}
	gs_cmd_init(&pgl.cmd, pgl.cmd_bo.map, bytes);
	gs_state_init(&pgl.gs);

	pgl.width = (int)pgl.drm.scanout_width;
	pgl.height = (int)pgl.drm.scanout_height;
	if (!pgl.width || !pgl.height) {
		pgl.width = 640;
		pgl.height = 448;
	}

	pgl_defaults();

	pgl.inited = 1;
	return 0;
}

int pglHasLibraryBeenInitted(void)
{
	return pgl.inited;
}

int pglHasGsMemBeenInitted(void)
{
	return pgl.inited;
}

void pglWaitForVU1(void)
{
	/* No VU1 submission exists in the DRM UAPI yet. */
}

void pglWaitForVSync(void)
{
	/* The GS CRTC presents asynchronously; a flip is queued by SwapBuffers. */
}

void pglFinish(void)
{
	if (!pgl.inited)
		return;
	pgl_submit_frame(pgl.draw_area, pgl.zbuf_area);
	if (pgl.seq)
		ps2_drm_wait_seq(&pgl.drm, pgl.seq, 0);
}

void pglSwapBuffers(void)
{
	struct pgl_area *area;
	pgl_area_handle_t shown;

	if (!pgl.inited)
		return;

	pgl_submit_frame(pgl.draw_area, pgl.zbuf_area);
	if (pgl.seq)
		ps2_drm_wait_seq(&pgl.drm, pgl.seq, 0);

	shown = pgl.draw_area;
	area = pgl_area_get(shown);
	/*
	 * Switching the scanout runs through a page flip once the CRTC has a
	 * mode: SETCRTC always carries the mode here (this driver rejects
	 * "count_connectors == 0" without one) and therefore performs a full
	 * modeset every time.  The first buffer still needs the modeset.
	 */
	if (area && area->fb_id && area->fb_id != pgl.last_fb_id) {
		int err = -1;

		if (pgl.last_fb_id && pgl.drm.crtc_id)
			err = ps2_drm_page_flip(&pgl.drm, pgl.drm.crtc_id,
						area->fb_id);
		else
			err = ps2_drm_set_crtc(&pgl.drm, area->fb_id);
		if (err == 0)
			pgl.last_fb_id = area->fb_id;
	}

	if (pgl.double_buffered && pgl.next_area) {
		pgl.draw_area = pgl.next_area;
		pgl.next_area = shown;
	}
}

void pglPrintGsMemAllocation(void)
{
}

unsigned int pglGetSequence(void)
{
	return pgl.seq;
}

static int pgl_reg_allowed(unsigned int a)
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

/* Walk the queued submission the way gs_validate_commands() does and
 * report the first register the driver refuses. */
int pglDebugBadReg(unsigned int *where)
{
	uint64_t *q = pgl.cmd.qwords;
	size_t i = 0;

	while (i < pgl.cmd.used) {
		uint64_t lo = q[2 * i], hi = q[2 * i + 1];
		unsigned int nloop = (unsigned int)(lo & 0x7fff);
		unsigned int flg = (unsigned int)((lo >> 58) & 3);
		unsigned int nreg = (unsigned int)((lo >> 60) & 0xf);
		unsigned int units, u, k;

		if (flg == 0) {
			units = nloop * (nreg ? nreg : 16);
			for (u = 0; u < units; u++) {
				unsigned int a = (unsigned int)
					(q[2 * (i + 1 + u) + 1] & 0xff);

				if (!pgl_reg_allowed(a)) {
					*where = (unsigned int)(i + 1 + u);
					return (int)a;
				}
			}
		} else if (flg == 1) {
			units = nloop * ((nreg ? nreg : 16) + 1) / 2;
			for (u = 0; u < units; u++) {
				for (k = 0; k < 2; k++) {
					unsigned int j = 2 * u + k;
					unsigned int a;

					if (j >= (nreg ? nreg : 16))
						continue;
					a = (unsigned int)((hi >> (4 * j)) & 0xf);
					if (a == 0xf)
						continue;
					if (!pgl_reg_allowed(a)) {
						*where = (unsigned int)(i + 1 + u);
						return (int)a;
					}
				}
			}
		} else {
			units = nloop;	/* image */
		}
		if (i + 1 + units > pgl.cmd.used)
			return -2;	/* truncated packet */
		i += 1 + units;
	}
	return -1;
}

int pglFillPixels(int x, int y, int width, int height, uint32_t color)
{
	struct pgl_area *area = pgl_area_get(pgl.draw_area);

	if (!area)
		return -1;
	return ps2_drm_fill(&pgl.drm, &area->bo, x, y, width, height, color);
}

int pglReadbackPixels(int x, int y, int width, int height, uint32_t *dst)
{
	struct pgl_area *area = pgl_area_get(pgl.draw_area);
	const uint32_t *src;
	int err, i;

	if (!area)
		return -1;
	err = ps2_drm_readback(&pgl.drm, &area->bo, x, y, width, height, x, y);
	if (err < 0)
		return err;
	src = (const uint32_t *)((const char *)area->bo.map +
				 (long)y * area->pitch + (long)x * 4);
	for (i = 0; i < width * height; i++)
		dst[i] = src[i];
	return 0;
}

const char *pglGetDrmError(void)
{
	return ps2_drm_last_error();
}

int pglGetDrawableWidth(void)
{
	return pgl.width;
}

int pglGetDrawableHeight(void)
{
	return pgl.height;
}

unsigned int pglGetVramOffset(int area)
{
	struct pgl_area *a = pgl_area_get((pgl_area_handle_t)area);

	return a ? a->res.vram_offset : 0;
}

unsigned int pglGetVramSize(void)
{
	return pgl.drm.vram_size;
}

unsigned int pglGetVramFree(void)
{
	return ps2_drm_param(&pgl.drm, DRM_GS_PARAM_VRAM_FREE);
}

/* ------------------------------------------------------------------ */
/* slots and areas                                                    */
/* ------------------------------------------------------------------ */

pgl_slot_handle_t pglAddGsMemSlot(int startingPage, int pageLength,
				  unsigned int pixelMode)
{
	unsigned int i;

	(void)startingPage;
	for (i = 0; i < PGL_MAX_SLOTS; i++)
		if (!pgl.slots[i].used)
			break;
	if (i == PGL_MAX_SLOTS)
		return 0;

	pgl.slots[i].used = 1;
	pgl.slots[i].psm = pixelMode;
	pgl.slots[i].pages = pageLength > 0 ? (unsigned int)pageLength : 0;
	pgl.slots[i].used_pages = 0;
	return i + 1;
}

void pglLockGsMemSlot(pgl_slot_handle_t slot_handle)
{
	(void)slot_handle;
}

void pglUnlockGsMemSlot(pgl_slot_handle_t slot_handle)
{
	(void)slot_handle;
}

void pglRemoveAllGsMemSlots(void)
{
	ps2_memset(pgl.slots, 0, sizeof(pgl.slots));
}

pgl_area_handle_t pglCreateGsMemArea(int width, int height,
				     unsigned int pix_format)
{
	struct pgl_area *area;
	int index;

	if (!pgl.inited)
		return 0;

	area = pgl_area_new(width, height, pix_format);
	if (!area)
		return 0;

	index = (int)(area - pgl.areas) + 1;
	return (pgl_area_handle_t)index;
}

void pglDestroyGsMemArea(pgl_area_handle_t mem_area)
{
	pgl_area_delete(pgl_area_get(mem_area));
}

void pglAllocGsMemArea(pgl_area_handle_t mem_area)
{
	struct pgl_area *area = pgl_area_get(mem_area);

	if (area)
		area->bound = 1;
}

void pglFreeGsMemArea(pgl_area_handle_t mem_area)
{
	struct pgl_area *area = pgl_area_get(mem_area);

	if (area)
		area->bound = 0;
}

void pglSetGsMemAreaWordAddr(pgl_area_handle_t mem_area, unsigned int addr)
{
	/*
	 * Placement belongs to the DRM allocator; a client-supplied word
	 * address cannot be honoured without breaking resource binding.
	 */
	(void)mem_area;
	(void)addr;
}

void pglBindGsMemAreaToSlot(pgl_area_handle_t mem_area,
			    pgl_slot_handle_t mem_slot)
{
	struct pgl_area *area = pgl_area_get(mem_area);
	struct pgl_slot *slot;

	if (!area || mem_slot == 0 || mem_slot > PGL_MAX_SLOTS)
		return;
	slot = &pgl.slots[mem_slot - 1];
	if (!slot->used)
		return;
	if (slot->psm && slot->psm != area->psm) {
		pgl.error = GL_INVALID_OPERATION;
		return;
	}
	if (slot->used_pages + area->pages > slot->pages) {
		pgl.error = GL_OUT_OF_MEMORY;
		return;
	}
	slot->used_pages += area->pages;
	area->slot = (int)mem_slot;
	area->bound = 1;
}

void pglUnbindGsMemArea(pgl_area_handle_t mem_area)
{
	struct pgl_area *area = pgl_area_get(mem_area);
	struct pgl_slot *slot;

	if (!area)
		return;
	if (area->slot > 0) {
		slot = &pgl.slots[area->slot - 1];
		if (slot->used)
			slot->used_pages -= area->pages;
	}
	area->slot = 0;
	area->bound = 0;
}

void pglLockGsMemArea(pgl_area_handle_t mem_area)
{
	struct pgl_area *area = pgl_area_get(mem_area);

	if (area)
		area->locked++;
}

void pglUnlockGsMemArea(pgl_area_handle_t mem_area)
{
	struct pgl_area *area = pgl_area_get(mem_area);

	if (area && area->locked)
		area->locked--;
}

int pglGsMemAreaIsAllocated(pgl_area_handle_t mem_area)
{
	struct pgl_area *area = pgl_area_get(mem_area);

	return area && area->bo.handle;
}

unsigned int pglGetGsMemAreaWordAddr(pgl_area_handle_t mem_area)
{
	struct pgl_area *area = pgl_area_get(mem_area);

	return area ? area->res.vram_offset >> 2 : 0;
}

/* ------------------------------------------------------------------ */
/* display                                                            */
/* ------------------------------------------------------------------ */

static unsigned int pgl_area_fourcc(const struct pgl_area *area)
{
	if (area->psm == gs_psm_ct16)
		return PS2_DRM_FORMAT_RGB565;
	return PS2_DRM_FORMAT_XRGB8888;
}

void pglSetDisplayBuffers(int interlaced, pgl_area_handle_t frame0_mem,
			  pgl_area_handle_t frame1_mem)
{
	struct pgl_area *a0 = pgl_area_get(frame0_mem);
	struct pgl_area *a1 = pgl_area_get(frame1_mem);
	unsigned int i;
	struct pgl_area *buffers[2] = { a0, a1 };

	for (i = 0; i < 2; i++) {
		struct pgl_area *a = buffers[i];

		if (!a)
			continue;
		if (!a->fb_id) {
			if (ps2_drm_add_fb(&pgl.drm, &a->bo,
					   (unsigned int)a->width,
					   (unsigned int)a->height,
					   pgl_area_fourcc(a),
					   &a->fb_id) < 0) {
				pgl.error = GL_OUT_OF_MEMORY;
				continue;
			}
			/* Tell the driver not to upload this on plane updates. */
			ps2_drm_resource_create(&pgl.drm, &a->bo,
						DRM_GS_RESOURCE_SCANOUT,
						(unsigned int)a->width,
						(unsigned int)a->height,
						a->psm, a->tbw, a->pitch, 0, 0,
						&a->res);
		}
		pgl.disp_area[i] = (i == 0 ? frame0_mem : frame1_mem);
	}

	pgl.interlaced = interlaced;
	if (a0 && a0->fb_id)
		ps2_drm_set_crtc(&pgl.drm, a0->fb_id);
}

void pglSetDrawBuffers(int interlaced, pgl_area_handle_t frame0_mem,
		       pgl_area_handle_t frame1_mem,
		       pgl_area_handle_t depth_mem)
{
	struct pgl_area *a0 = pgl_area_get(frame0_mem);
	struct pgl_area *a1 = pgl_area_get(frame1_mem);
	struct pgl_area *d = pgl_area_get(depth_mem);

	if (!a0) {
		pgl.error = GL_INVALID_VALUE;
		return;
	}

	pgl.draw_area = frame0_mem;
	pgl.next_area = frame1_mem;
	pgl.zbuf_area = depth_mem;
	pgl.double_buffered = a1 != NULL;
	pgl.interlaced = interlaced;
	pgl.width = a0->width;
	pgl.height = a0->height;

	pgl.viewport[0] = 0.0f;
	pgl.viewport[1] = 0.0f;
	pgl.viewport[2] = (GLfloat)pgl.width;
	pgl.viewport[3] = (GLfloat)pgl.height;
	pgl.scissor_box[0] = 0.0f;
	pgl.scissor_box[1] = 0.0f;
	pgl.scissor_box[2] = (GLfloat)pgl.width;
	pgl.scissor_box[3] = (GLfloat)pgl.height;

	(void)d;
	gs_state_invalidate(&pgl.gs);
}

const char *pglGetCurRendererName(void)
{
	return "ps2gl-drm (EE T&L, GS raster)";
}

void pglSetInterlacingOffset(float yPixels)
{
	(void)yPixels;
}

void pglSetRenderingFinishedCallback(void (*cb)(void))
{
	(void)cb;
}

/* ------------------------------------------------------------------ */
/* state derivation                                                   */
/* ------------------------------------------------------------------ */

static uint64_t pgl_pack_prim(unsigned int type, int textured)
{
	union pgl_reg r;

	ps2_memset(&r, 0, sizeof(r));
	r.prim.prim = type;
	r.prim.iip = pgl.shade_model == GL_SMOOTH;
	r.prim.tme = textured;
	r.prim.abe = pgl.blend;
	r.prim.fge = 0;
	r.prim.aa1 = 0;
	r.prim.fst = 0;
	r.prim.ctxt = 0;
	r.prim.fix = 0;
	return r.u64;
}

static void pgl_set_scissor(void)
{
	union pgl_reg r;
	int x0, y0, x1, y1;

	if (pgl.scissor_test) {
		x0 = (int)pgl.scissor_box[0];
		y0 = (int)pgl.scissor_box[1];
		x1 = x0 + (int)pgl.scissor_box[2] - 1;
		y1 = y0 + (int)pgl.scissor_box[3] - 1;
		/* GL scissor is in window coordinates, GS raster is y down. */
		x0 = x0 < 0 ? 0 : x0;
		x1 = x1 > pgl.width - 1 ? pgl.width - 1 : x1;
		y0 = y0 < 0 ? 0 : y0;
		y1 = y1 > pgl.height - 1 ? pgl.height - 1 : y1;
		y0 = pgl.height - 1 - y0;
		y1 = pgl.height - 1 - y1;
		if (y0 > y1) {
			int t = y0;
			y0 = y1;
			y1 = t;
		}
	} else {
		x0 = (int)pgl.viewport[0];
		y0 = (int)pgl.viewport[1];
		x1 = x0 + (int)pgl.viewport[2] - 1;
		y1 = y0 + (int)pgl.viewport[3] - 1;
		x0 = x0 < 0 ? 0 : x0;
		y0 = y0 < 0 ? 0 : y0;
		x1 = x1 > pgl.width - 1 ? pgl.width - 1 : x1;
		y1 = y1 > pgl.height - 1 ? pgl.height - 1 : y1;
		y0 = pgl.height - 1 - y0;
		y1 = pgl.height - 1 - y1;
		if (y0 > y1) {
			int t = y0;
			y0 = y1;
			y1 = t;
		}
	}

	if (x1 < x0 || y1 < y0) {
		x0 = y0 = 0;
		x1 = y1 = 0;
	}

	ps2_memset(&r, 0, sizeof(r));
	r.scissor.scax0 = (unsigned int)x0;
	r.scissor.scax1 = (unsigned int)x1;
	r.scissor.scay0 = (unsigned int)y0;
	r.scissor.scay1 = (unsigned int)y1;
	gs_state_set(&pgl.gs, gs_addr_scissor_1, r.u64);
}

static uint64_t pgl_depth_ztst(void)
{
	switch (pgl.depth_func) {
	case GL_NEVER:
		return GS_ZTST_NEVER;
	case GL_ALWAYS:
		return GS_ZTST_ALWAYS;
	case GL_LESS:
		return GS_ZTST_GT;
	case GL_LEQUAL:
		return GS_ZTST_GE;
	case GL_EQUAL:
		return GS_ZTST_GE;
	case GL_GEQUAL:
	case GL_GREATER:
	case GL_NOTEQUAL:
	default:
		/*
		 * GS compares with GE/GT only.  With the inverted depth
		 * mapping (near = large Z), LESS is GT and LEQUAL is GE.
		 */
		return GS_ZTST_ALWAYS;
	}
}

static uint64_t pgl_alpha_atst(void)
{
	switch (pgl.alpha_func) {
	case GL_NEVER:
		return gs_alpha_method_fail;
	case GL_LESS:
		return gs_alpha_method_less;
	case GL_EQUAL:
		return gs_alpha_method_equal;
	case GL_LEQUAL:
		return gs_alpha_method_lequal;
	case GL_GREATER:
		return gs_alpha_method_greater;
	case GL_NOTEQUAL:
		return gs_alpha_method_notequal;
	case GL_GEQUAL:
		return gs_alpha_method_gequal;
	case GL_ALWAYS:
	default:
		return gs_alpha_method_pass;
	}
}

static uint64_t pgl_alpha_blend_reg(void)
{
	unsigned int a = gs_alpha_a_cs;
	unsigned int b = gs_alpha_b_cd;
	unsigned int c = gs_alpha_c_cs;
	unsigned int d = gs_alpha_d_cd;
	unsigned int fix = 0x80;

	switch (pgl.blend_src) {
	case GL_ZERO:
		a = gs_alpha_a_0;
		c = gs_alpha_c_fix;
		fix = 0;
		break;
	case GL_ONE:
		a = gs_alpha_a_cs;
		if (pgl.blend_dst == GL_ONE_MINUS_SRC_ALPHA) {
			b = gs_alpha_b_cd;
			c = gs_alpha_c_fix;
			d = gs_alpha_d_cd;
			fix = 0x80;
		} else {
			b = gs_alpha_b_0;
			c = gs_alpha_c_fix;
			fix = 0x80;
			d = pgl.blend_dst == GL_ZERO ? gs_alpha_d_0 :
				gs_alpha_d_cd;
		}
		break;
	case GL_DST_ALPHA:
	case GL_ONE_MINUS_DST_ALPHA:
		a = gs_alpha_a_cs;
		b = gs_alpha_b_cd;
		c = gs_alpha_c_fix;
		d = gs_alpha_d_cd;
		break;
	case GL_SRC_ALPHA:
	case GL_ONE_MINUS_SRC_ALPHA:
	default:
		a = gs_alpha_a_cs;
		b = pgl.blend_dst == GL_ONE ? gs_alpha_b_0 : gs_alpha_b_cd;
		c = gs_alpha_c_cs;
		d = pgl.blend_dst == GL_ZERO ? gs_alpha_d_0 : gs_alpha_d_cd;
		break;
	}

	{
		union pgl_reg r;

		ps2_memset(&r, 0, sizeof(r));
		r.alpha.a = a;
		r.alpha.b = b;
		r.alpha.c = c;
		r.alpha.d = d;
		r.alpha.fix = fix;
		return r.u64;
	}
}

static unsigned int pgl_log2(unsigned int v)
{
	unsigned int l = 0;

	while (v > 1) {
		v >>= 1;
		l++;
	}
	return l;
}

static int pgl_texture_slot(struct pgl_texture *tex)
{
	int slot = gs_use_resource(&pgl.cmd, tex->res_handle);

	if (slot >= 0)
		return slot;

	/* Out of slots for this submission: submit and rebuild the table. */
	pgl_submit_frame(pgl.draw_area, pgl.zbuf_area);
	return gs_use_resource(&pgl.cmd, tex->res_handle);
}

static void pgl_apply_tex0(void)
{
	struct pgl_texture *tex;
	union pgl_reg r;
	int slot;
	unsigned int tfx;

	if (!pgl.texture_2d)
		return;

	tex = pgl_texture_current();
	if (!tex || !tex->used)
		return;
	if (!pgl_texture_upload(tex))
		return;

	slot = pgl_texture_slot(tex);
	if (slot < 0)
		return;

	tfx = gs_tfx_modulate;
	if (pgl.tex_env == GL_DECAL)
		tfx = gs_tfx_decal;

	ps2_memset(&r, 0, sizeof(r));
	r.tex0.tbp0 = GS_MARK_TBP | (unsigned int)slot;
	r.tex0.tbw = tex->tbw;
	r.tex0.psm = tex->psm;
	r.tex0.tw = pgl_log2((unsigned int)tex->width);
	r.tex0.th = pgl_log2((unsigned int)tex->height);
	r.tex0.tcc = tex->psm == gs_psm_ct24 ? gs_tcc_rgb : gs_tcc_rgba;
	r.tex0.tfx = tfx;
	r.tex0.csm = gs_csm1;
	r.tex0.csa = 0;
	r.tex0.cld = 0;
	if (tex->has_clut) {
		r.tex0.cbp = GS_MARK_CBP | (unsigned int)slot;
		r.tex0.cpsm = gs_psm_ct32;
	} else {
		r.tex0.cbp = 0;
		r.tex0.cpsm = gs_psm_ct32;
	}
	gs_state_set(&pgl.gs, gs_addr_tex0_1, r.u64);

	ps2_memset(&r, 0, sizeof(r));
	r.tex1.mmag = tex->mag_filter == GL_LINEAR ? gs_lod_linear :
						    gs_lod_nearest;
	r.tex1.mmin = tex->min_filter == GL_LINEAR ? gs_lod_linear :
						    gs_lod_nearest;
	r.tex1.mxl = 0;
	r.tex1.lcm = gs_lcm_fixed;
	r.tex1.mtba = 0;
	gs_state_set(&pgl.gs, gs_addr_tex1_1, r.u64);

	ps2_memset(&r, 0, sizeof(r));
	r.clamp.wms = tex->wrap_s == GL_CLAMP ? gs_clamp_clamp : gs_clamp_repeat;
	r.clamp.wmt = tex->wrap_t == GL_CLAMP ? gs_clamp_clamp : gs_clamp_repeat;
	r.clamp.minu = 0;
	r.clamp.maxu = (unsigned int)(tex->width - 1);
	r.clamp.minv = 0;
	r.clamp.maxv = (unsigned int)(tex->height - 1);
	gs_state_set(&pgl.gs, gs_addr_clamp_1, r.u64);

	ps2_memset(&r, 0, sizeof(r));
	r.texa.ta0 = 0;
	r.texa.ta1 = 0x80;
	r.texa.aem = gs_aem_normal;
	gs_state_set(&pgl.gs, gs_addr_texa, r.u64);
}

void pgl_apply_state(void)
{
	union pgl_reg r;

	pgl_set_scissor();

	ps2_memset(&r, 0, sizeof(r));
	gs_state_set(&pgl.gs, gs_addr_xyoffset_1, r.u64);

	ps2_memset(&r, 0, sizeof(r));
	r.test.zte = pgl.depth_test && pgl.depth_mask;
	r.test.ztst = pgl_depth_ztst();
	r.test.ate = pgl.alpha_test;
	r.test.atst = pgl_alpha_atst();
	r.test.aref = (unsigned int)(pgl_clampf(pgl.alpha_ref, 0.0f, 1.0f) *
				     128.0f + 0.5f);
	r.test.afail = gs_alpha_failed_keep;
	r.test.date = 0;
	r.test.datm = 0;
	gs_state_set(&pgl.gs, gs_addr_test_1, r.u64);

	ps2_memset(&r, 0, sizeof(r));
	r.u64 = pgl_alpha_blend_reg();
	gs_state_set(&pgl.gs, gs_addr_alpha_1, r.u64);

	pgl_apply_tex0();

	ps2_memset(&r, 0, sizeof(r));
	r.dthe.dthe = (pgl.dither && pgl_area_get(pgl.draw_area) &&
		       pgl_area_get(pgl.draw_area)->bpp == 2) ? 1 : 0;
	gs_state_set(&pgl.gs, gs_addr_dthe, r.u64);

	ps2_memset(&r, 0, sizeof(r));
	r.u64 = 1;	/* COLCLAMP */
	gs_state_set(&pgl.gs, 0x46, r.u64);
}

/* ------------------------------------------------------------------ */
/* batching and submission                                            */
/* ------------------------------------------------------------------ */

void pgl_flush_batch(void)
{
	if (!pgl.batch_open)
		return;
	gs_prim_end(&pgl.cmd);
	pgl.batch_open = 0;
	pgl.batch_prim = 0;
}

void pgl_begin_batch(uint32_t prim_type, int textured)
{
	uint32_t prim = (uint32_t)pgl_pack_prim(prim_type, textured ? 1 : 0);

	if (pgl.batch_open && pgl.batch_prim == prim)
		return;

	pgl_flush_batch();
	pgl_apply_state();
	gs_state_emit(&pgl.cmd, &pgl.gs);
	gs_prim_begin(&pgl.cmd, prim, textured ? 1 : 0);
	pgl.batch_open = 1;
	pgl.batch_prim = prim;
	pgl.batch_textured = textured;
}

int pgl_make_space(size_t qwords)
{
	if (gs_cmd_space(&pgl.cmd, qwords))
		return 1;

	pgl_submit_frame(pgl.draw_area, pgl.zbuf_area);
	return gs_cmd_space(&pgl.cmd, qwords);
}

int pgl_submit_frame(pgl_area_handle_t target, pgl_area_handle_t zbuf)
{
	struct pgl_area *ta = pgl_area_get(target);
	struct pgl_area *za = pgl_area_get(zbuf);
	uint32_t target_handle = ta ? ta->bo.handle : 0;
	uint32_t zbuf_handle = za ? za->bo.handle : 0;
	uint32_t seq = 0;
	int err;

	pgl_flush_batch();
	if (pgl.cmd.packed_open)
		gs_packed_end(&pgl.cmd, 1);

	if (!pgl.cmd.used) {
		gs_state_invalidate(&pgl.gs);
		return 0;
	}

	err = ps2_drm_submit(&pgl.drm, &pgl.cmd_bo, 0,
			     (unsigned int)pgl.cmd.used, pgl.cmd.resources,
			     pgl.cmd.resource_count, target_handle, zbuf_handle,
			     0, &seq);
	if (err < 0) {
		pgl.error = GL_OUT_OF_MEMORY;
		return err;
	}

	pgl.seq = seq;
	if (ta)
		ta->last_seq = seq;

	gs_cmd_reset(&pgl.cmd);
	gs_state_invalidate(&pgl.gs);
	pgl.batch_prim = 0;
	return 0;
}

/* ------------------------------------------------------------------ */
/* clear                                                              */
/* ------------------------------------------------------------------ */

static void pgl_emit_clear_vertex(int x, int y, uint32_t rgba, uint32_t z)
{
	struct gs_vertex v;
	union pgl_reg r;

	v.x = (int16_t)(x * 16);
	v.y = (int16_t)(y * 16);
	v.z = z;
	v.u = 0;
	v.v = 0;
	ps2_memset(&r, 0, sizeof(r));
	r.rgbaq.r = (rgba >> 0) & 0xff;
	r.rgbaq.g = (rgba >> 8) & 0xff;
	r.rgbaq.b = (rgba >> 16) & 0xff;
	r.rgbaq.a = (rgba >> 24) & 0xff;
	v.r = (uint8_t)r.rgbaq.r;
	v.g = (uint8_t)r.rgbaq.g;
	v.b = (uint8_t)r.rgbaq.b;
	v.a = (uint8_t)r.rgbaq.a;
	gs_prim_vertex(&pgl.cmd, &v, 0);
}

void glClear(GLbitfield mask)
{
	struct pgl_area *target = pgl_area_get(pgl.draw_area);
	uint32_t rgba;
	uint32_t z = 0;
	int depth_bits = 24;
	int w, h;

	if (!target)
		return;

	w = target->width;
	h = target->height;
	if (target->psm == gs_psm_z16)
		depth_bits = 16;

	rgba = ((unsigned int)(pgl_clampf(pgl.clear_color[0], 0.0f, 1.0f) *
			       255.0f + 0.5f)) |
	       ((unsigned int)(pgl_clampf(pgl.clear_color[1], 0.0f, 1.0f) *
			       255.0f + 0.5f) << 8) |
	       ((unsigned int)(pgl_clampf(pgl.clear_color[2], 0.0f, 1.0f) *
			       255.0f + 0.5f) << 16) |
	       ((unsigned int)(pgl_clampf(pgl.clear_color[3], 0.0f, 1.0f) *
			       128.0f + 0.5f) << 24);

	if (depth_bits == 16)
		z = (uint32_t)((1.0f - pgl_clampf(pgl.clear_depth, 0.0f, 1.0f)) *
			       0xffff);
	else
		z = (uint32_t)((1.0f - pgl_clampf(pgl.clear_depth, 0.0f, 1.0f)) *
			       0xffffff);

	pgl_flush_batch();
	pgl_make_space(16);

	{
		union pgl_reg r;
		uint32_t prim = (uint32_t)pgl_pack_prim(GS_PRIM_TRIANGLESTRIP, 0);

		ps2_memset(&r, 0, sizeof(r));
		r.test.zte = (mask & GL_DEPTH_BUFFER_BIT) ? 1 : 0;
		r.test.ztst = GS_ZTST_ALWAYS;
		r.test.ate = 0;
		r.test.afail = gs_alpha_failed_keep;
		gs_ad(&pgl.cmd, gs_addr_test_1, r.u64);
		gs_ad(&pgl.cmd, gs_addr_prim, prim);
		gs_packed_end(&pgl.cmd, 0);

		gs_prim_begin(&pgl.cmd, prim, 0);
	}

	pgl.batch_open = 1;
	pgl_emit_clear_vertex(0, 0, rgba, z);
	pgl_emit_clear_vertex(0, h, rgba, z);
	pgl_emit_clear_vertex(w, 0, rgba, z);
	pgl_emit_clear_vertex(w, h, rgba, z);
	gs_prim_end(&pgl.cmd);
	pgl.batch_open = 0;

	gs_state_invalidate(&pgl.gs);
}

void glClearColor(GLclampf red, GLclampf green, GLclampf blue,
		  GLclampf alpha)
{
	pgl.clear_color[0] = red;
	pgl.clear_color[1] = green;
	pgl.clear_color[2] = blue;
	pgl.clear_color[3] = alpha;
}

void glClearDepth(GLclampd depth)
{
	pgl.clear_depth = depth;
}

void glViewport(GLint x, GLint y, GLsizei width, GLsizei height)
{
	pgl.viewport[0] = (GLfloat)x;
	pgl.viewport[1] = (GLfloat)y;
	pgl.viewport[2] = (GLfloat)width;
	pgl.viewport[3] = (GLfloat)height;
	pgl_flush_batch();
}

void glScissor(GLint x, GLint y, GLsizei width, GLsizei height)
{
	pgl.scissor_box[0] = (GLfloat)x;
	pgl.scissor_box[1] = (GLfloat)y;
	pgl.scissor_box[2] = (GLfloat)width;
	pgl.scissor_box[3] = (GLfloat)height;
	pgl_flush_batch();
}
