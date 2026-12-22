// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Texture objects.
 *
 * Each texture owns one GEM buffer and one VRAM block.  The image is kept in
 * EE memory because GL lets the application discard it after glTexImage2D and
 * because DRM_GS_OP_UPLOAD only handles CT16/CT32; paletted 8-bit images must
 * travel through a validated TRX sequence, which libgs builds here.
 *
 * Alpha convention: GL stores 255 = 1.0, the GS uses 128 = 1.0, so texture
 * alpha is halved once at upload time.  Vertex alpha uses the same scale.
 */

#include <stdint.h>

#include "pgl_internal.h"
#include "ps2gl_drm/ps2_platform.h"

struct pgl_texture *pgl_texture_get(GLuint name)
{
	if (name == 0 || name > PGL_MAX_TEXTURES)
		return NULL;
	return pgl.textures[name - 1].used ? &pgl.textures[name - 1] : NULL;
}

struct pgl_texture *pgl_texture_current(void)
{
	return pgl_texture_get(pgl.bound_texture);
}

static struct pgl_texture *pgl_texture_alloc(GLuint name)
{
	struct pgl_texture *tex;

	if (name == 0 || name > PGL_MAX_TEXTURES)
		return NULL;

	tex = &pgl.textures[name - 1];
	ps2_memset(tex, 0, sizeof(*tex));
	tex->used = 1;
	tex->name = name;
	tex->target = GL_TEXTURE_2D;
	tex->min_filter = GL_NEAREST;
	tex->mag_filter = GL_NEAREST;
	tex->wrap_s = GL_REPEAT;
	tex->wrap_t = GL_REPEAT;
	return tex;
}

static int pgl_is_pow2(int v)
{
	return v > 0 && (v & (v - 1)) == 0;
}

void glGenTextures(GLsizei n, GLuint *textures)
{
	GLsizei k;
	GLuint name;

	if (!textures || n < 0) {
		pgl.error = GL_INVALID_VALUE;
		return;
	}

	name = 1;
	for (k = 0; k < n; k++) {
		while (name <= PGL_MAX_TEXTURES && pgl.textures[name - 1].used)
			name++;
		if (name > PGL_MAX_TEXTURES) {
			textures[k] = 0;
			pgl.error = GL_OUT_OF_MEMORY;
			continue;
		}
		textures[k] = name;
		name++;
	}
}

void glBindTexture(GLenum target, GLuint texture)
{
	struct pgl_texture *tex;

	if (target != GL_TEXTURE_2D) {
		pgl.error = GL_INVALID_ENUM;
		return;
	}
	if (texture > PGL_MAX_TEXTURES) {
		pgl.error = GL_INVALID_VALUE;
		return;
	}

	if (texture && !pgl.textures[texture - 1].used)
		pgl_texture_alloc(texture);

	pgl.bound_texture = texture;
	tex = pgl_texture_current();
	(void)tex;
	pgl_flush_batch();
}

static void pgl_texture_destroy(struct pgl_texture *tex)
{
	if (!tex)
		return;
	if (tex->bo.handle) {
		ps2_drm_resource_destroy(&pgl.drm, tex->bo.handle);
		ps2_drm_bo_destroy(&pgl.drm, &tex->bo);
	}
	if (tex->image)
		ps2_mem_free(tex->image);
	if (pgl.bound_texture == tex->name)
		pgl.bound_texture = 0;
	ps2_memset(tex, 0, sizeof(*tex));
}

void glDeleteTextures(GLsizei n, const GLuint *textures)
{
	GLsizei k;

	for (k = 0; k < n; k++)
		pgl_texture_destroy(pgl_texture_get(textures[k]));
	pgl_flush_batch();
}

void glColorTable(GLenum target, GLenum internalFormat, GLsizei width,
		  GLenum format, GLenum type, const GLvoid *table)
{
	const uint32_t *src = table;
	int entries;
	int i;

	(void)internalFormat;

	if (target != GL_COLOR_TABLE || !table) {
		pgl.error = GL_INVALID_ENUM;
		return;
	}
	if (width != 16 && width != 256) {
		pgl.error = GL_INVALID_VALUE;
		return;
	}
	if (type != GL_UNSIGNED_INT && type != GL_UNSIGNED_INT_8_8_8_8) {
		pgl.error = GL_INVALID_ENUM;
		return;
	}

	entries = width;
	if (entries > 256)
		entries = 256;

	for (i = 0; i < entries; i++) {
		uint32_t c = src[i];
		uint32_t a = (c >> 24) & 0xff;

		a = (a + 1) >> 1;
		pgl.cur_clut[i] = (c & 0x00ffffffu) | (a << 24);
	}
	for (; i < 256; i++)
		pgl.cur_clut[i] = 0;

	pgl.cur_clut_entries = entries;
	if (pgl.cur_clut_entries != 256) {
		/* The GS CLUT block is always 64x4; pad the rest. */
		pgl.cur_clut_entries = 256;
	}
}

void glPixelStorei(GLenum pname, GLint param)
{
	(void)pname;
	(void)param;
}

void glPixelMapfv(GLenum map, GLint mapsize, const GLfloat *values)
{
	(void)map;
	(void)mapsize;
	(void)values;
}

void glPixelMapuiv(GLenum map, GLint mapsize, const GLuint *values)
{
	(void)map;
	(void)mapsize;
	(void)values;
}

void glPixelMapusv(GLenum map, GLint mapsize, const GLushort *values)
{
	(void)map;
	(void)mapsize;
	(void)values;
}

void glTexParameteri(GLenum target, GLenum pname, GLint param)
{
	struct pgl_texture *tex = pgl_texture_current();

	if (target != GL_TEXTURE_2D || !tex)
		return;

	switch (pname) {
	case GL_TEXTURE_MIN_FILTER:
		if (param == GL_NEAREST || param == GL_LINEAR)
			tex->min_filter = param;
		else
			pgl.error = GL_INVALID_ENUM;	/* no mipmaps */
		break;
	case GL_TEXTURE_MAG_FILTER:
		if (param == GL_NEAREST || param == GL_LINEAR)
			tex->mag_filter = param;
		else
			pgl.error = GL_INVALID_ENUM;
		break;
	case GL_TEXTURE_WRAP_S:
		if (param == GL_REPEAT || param == GL_CLAMP)
			tex->wrap_s = param;
		else
			pgl.error = GL_INVALID_ENUM;
		break;
	case GL_TEXTURE_WRAP_T:
		if (param == GL_REPEAT || param == GL_CLAMP)
			tex->wrap_t = param;
		else
			pgl.error = GL_INVALID_ENUM;
		break;
	default:
		break;
	}
	pgl_flush_batch();
}

void glTexParameterf(GLenum target, GLenum pname, GLfloat param)
{
	glTexParameteri(target, pname, (GLint)param);
}

void glTexParameteriv(GLenum target, GLenum pname, const GLint *param)
{
	glTexParameteri(target, pname, param[0]);
}

void glTexParameterfv(GLenum target, GLenum pname, const GLfloat *param)
{
	glTexParameteri(target, pname, (GLint)param[0]);
}

void glTexEnvi(GLenum target, GLenum pname, GLint param)
{
	if (target != GL_TEXTURE_ENV || pname != GL_TEXTURE_ENV_MODE)
		return;
	if (param == GL_MODULATE || param == GL_DECAL)
		pgl.tex_env = (GLenum)param;
	else
		pgl.error = GL_INVALID_ENUM;
	pgl_flush_batch();
}

void glTexEnvf(GLenum target, GLenum pname, GLfloat param)
{
	glTexEnvi(target, pname, (GLint)param);
}

/* ------------------------------------------------------------------ */
/* upload                                                             */
/* ------------------------------------------------------------------ */

static int pgl_texture_rows_left(const struct pgl_texture *tex)
{
	return tex->height;
}

static int pgl_texture_make_storage(struct pgl_texture *tex)
{
	unsigned int bpp = tex->bpp;
	unsigned int tbw = ((unsigned int)tex->width + 63) / 64;
	unsigned int psm = tex->psm;
	int err;

	err = ps2_drm_bo_create(&pgl.drm, (unsigned int)tex->width,
				(unsigned int)tex->height, bpp * 8, &tex->bo);
	if (err < 0)
		return 0;

	tex->pitch = tex->bo.pitch;
	tex->tbw = tbw;

	err = ps2_drm_resource_create(&pgl.drm, &tex->bo, 0,
				      (unsigned int)tex->width,
				      (unsigned int)tex->height, psm, tbw,
				      tex->pitch,
				      psm == gs_psm_t8 ? gs_psm_ct32 : 0,
				      psm == gs_psm_t8 ? 256 : 0,
				      &tex->res);
	if (err < 0) {
		ps2_drm_bo_destroy(&pgl.drm, &tex->bo);
		return 0;
	}

	tex->res_handle = tex->bo.handle;
	tex->vram_offset = tex->res.vram_offset;
	return 1;
}

static int pgl_upload_rect(struct pgl_texture *tex, unsigned int marker,
			   unsigned int dbw, unsigned int psm,
			   unsigned int bpp, const uint8_t *src,
			   unsigned int src_pitch, unsigned int width,
			   unsigned int rows, unsigned int x, unsigned int y)
{
	struct gs_upload up;
	int guard = 0;

	ps2_memset(&up, 0, sizeof(up));
	up.marker = marker;
	up.dbw = dbw;
	up.psm = psm;
	up.bpp = bpp;
	up.x = x;
	up.y = y;
	up.width = width;
	up.rows_total = rows;
	up.src = src;
	up.src_pitch = src_pitch;

	while (up.rows_done < up.rows_total) {
		unsigned int done;
		int slot = gs_use_resource(&pgl.cmd, tex->bo.handle);

		if (slot < 0) {
			pgl_submit_frame(pgl.draw_area, pgl.zbuf_area);
			if (++guard > 128)
				return 0;
			continue;
		}
		up.slot = (unsigned int)slot;

		done = gs_upload_chunk(&pgl.cmd, &up, 32);
		if (!done) {
			if (pgl.cmd.used == 0)
				return 0;	/* row larger than the buffer */
			pgl_submit_frame(pgl.draw_area, pgl.zbuf_area);
			if (++guard > 128)
				return 0;
			continue;
		}

		if (pgl.cmd.capacity - pgl.cmd.used < 8) {
			pgl_submit_frame(pgl.draw_area, pgl.zbuf_area);
			++guard;
		}
	}

	gs_state_invalidate(&pgl.gs);
	return 1;
}

int pgl_texture_upload(struct pgl_texture *tex)
{
	if (!tex || !tex->used || !tex->bo.handle)
		return 0;
	if (tex->uploaded)
		return 1;

	if (!pgl_upload_rect(tex, GS_MARK_TBP, tex->tbw, tex->psm, tex->bpp,
			     tex->image, (unsigned int)tex->width * tex->bpp,
			     (unsigned int)tex->width,
			     pgl_texture_rows_left(tex), 0, 0))
		return 0;

	if (tex->has_clut) {
		if (!pgl_upload_rect(tex, GS_MARK_CBP, 1, gs_psm_ct32, 4,
				     (const uint8_t *)tex->clut, 256, 64, 4,
				     0, 0))
			return 0;
	}

	tex->uploaded = 1;
	return 1;
}

/* ------------------------------------------------------------------ */
/* glTexImage2D                                                       */
/* ------------------------------------------------------------------ */

static int pgl_texture_convert(struct pgl_texture *tex, GLenum format,
			       const uint8_t *src)
{
	int w = tex->width;
	int h = tex->height;
	int i, count;

	if (format == GL_RGBA) {
		count = w * h;
		for (i = 0; i < count; i++) {
			tex->image[i * 4 + 0] = src[i * 4 + 0];
			tex->image[i * 4 + 1] = src[i * 4 + 1];
			tex->image[i * 4 + 2] = src[i * 4 + 2];
			tex->image[i * 4 + 3] =
				(uint8_t)((src[i * 4 + 3] + 1) >> 1);
		}
		return 1;
	}
	if (format == GL_RGB) {
		ps2_memcpy(tex->image, src, (size_t)w * h * 3);
		return 1;
	}
	if (format == GL_COLOR_INDEX) {
		ps2_memcpy(tex->image, src, (size_t)w * h);
		return 1;
	}
	return 0;
}

void glTexImage2D(GLenum target, GLint level, GLint internalFormat,
		  GLsizei width, GLsizei height, GLint border, GLenum format,
		  GLenum type, const GLvoid *pixels)
{
	struct pgl_texture *tex = pgl_texture_current();
	unsigned int psm;
	unsigned int bpp;
	int has_clut = 0;

	(void)internalFormat;

	if (target != GL_TEXTURE_2D) {
		pgl.error = GL_INVALID_ENUM;
		return;
	}
	if (level > 0 || border > 0) {
		pgl.error = GL_INVALID_VALUE;
		return;
	}
	if (!tex) {
		pgl.error = GL_INVALID_OPERATION;
		return;
	}
	if (width < 16 || height < 16 || width > 1024 || height > 1024 ||
	    !pgl_is_pow2(width) || !pgl_is_pow2(height)) {
		pgl.error = GL_INVALID_VALUE;
		return;
	}
	if (!pixels) {
		pgl.error = GL_INVALID_VALUE;
		return;
	}

	switch (format) {
	case GL_RGBA:
		if (type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_INT_8_8_8_8) {
			pgl.error = GL_INVALID_ENUM;
			return;
		}
		psm = gs_psm_ct32;
		bpp = 4;
		break;
	case GL_RGB:
		if (type != GL_UNSIGNED_BYTE) {
			pgl.error = GL_INVALID_ENUM;
			return;
		}
		psm = gs_psm_ct24;
		bpp = 3;
		break;
	case GL_COLOR_INDEX:
		if (type != GL_UNSIGNED_BYTE) {
			pgl.error = GL_INVALID_ENUM;
			return;
		}
		psm = gs_psm_t8;
		bpp = 1;
		has_clut = 1;
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		return;
	}

	pgl_flush_batch();

	if (tex->image) {
		ps2_mem_free(tex->image);
		tex->image = NULL;
	}
	if (tex->bo.handle) {
		ps2_drm_resource_destroy(&pgl.drm, tex->bo.handle);
		ps2_drm_bo_destroy(&pgl.drm, &tex->bo);
	}

	tex->width = width;
	tex->height = height;
	tex->psm = psm;
	tex->bpp = bpp;
	tex->has_clut = has_clut;
	tex->uploaded = 0;

	tex->image = ps2_mem_alloc((size_t)width * height * bpp);
	if (!tex->image) {
		pgl.error = GL_OUT_OF_MEMORY;
		return;
	}
	if (!pgl_texture_convert(tex, format, pixels)) {
		pgl.error = GL_INVALID_ENUM;
		return;
	}

	if (has_clut)
		ps2_memcpy(tex->clut, pgl.cur_clut, sizeof(tex->clut));

	if (!pgl_texture_make_storage(tex)) {
		pgl.error = GL_OUT_OF_MEMORY;
		return;
	}
}

void glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
		     GLsizei width, GLsizei height, GLenum format, GLenum type,
		     const GLvoid *pixels)
{
	struct pgl_texture *tex = pgl_texture_current();
	unsigned int bpp;
	const uint8_t *src = pixels;
	int row, col;

	if (!tex || target != GL_TEXTURE_2D || level > 0) {
		pgl.error = GL_INVALID_OPERATION;
		return;
	}
	if (xoffset + width > tex->width || yoffset + height > tex->height) {
		pgl.error = GL_INVALID_VALUE;
		return;
	}

	/* Rebuild the whole image; the GS cannot patch a sub-rectangle cheaply. */
	bpp = tex->bpp;
	for (row = 0; row < height; row++)
		for (col = 0; col < width; col++) {
			int di = ((yoffset + row) * tex->width +
				  (xoffset + col)) * (int)bpp;
			int si = (row * width + col) * (int)bpp;

			if (format == GL_RGBA)
				tex->image[di + 3] = (uint8_t)((src[si + 3] + 1) >> 1);
			/* RGB and index images copy verbatim. */
			tex->image[di + 0] = src[si + 0];
			if (bpp > 1) {
				tex->image[di + 1] = src[si + 1];
				tex->image[di + 2] = src[si + 2];
			}
		}

	tex->uploaded = 0;
	(void)type;
}

/* ------------------------------------------------------------------ */
/* ps2gl texture extensions                                           */
/* ------------------------------------------------------------------ */

void pglTextureFromGsMemArea(pgl_area_handle_t tex_area_handle)
{
	(void)tex_area_handle;
	pgl.error = GL_INVALID_OPERATION;
}

void pglBindTextureToSlot(GLuint texId, pgl_slot_handle_t mem_slot)
{
	(void)texId;
	(void)mem_slot;
}

void pglFreeTexture(GLuint texId)
{
	glDeleteTextures(1, &texId);
}
