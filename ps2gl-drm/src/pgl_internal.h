// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * ps2gl-drm internal state
 *
 * This backend keeps ps2gl's public API and its fixed-function state machine,
 * but replaces the ps2sdk VIF1/VU1 transport with the DRM GS submission
 * interface:
 *
 *   glBegin/glEnd --> EE transform and lighting --> clipped triangles -->
 *   GIF REGLIST packets --> DRM_GS_SUBMIT --> GS rasterisation
 *
 * The VU1 microprograms in ../src remain untouched for the ps2sdk backend;
 * the DRM UAPI does not expose VIF1 yet (DRM_GS_PARAM_VU1 == 0).
 */

#ifndef _PGL_INTERNAL_H
#define _PGL_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "GL/gl.h"
#include "GL/ps2gl.h"

#include "ps2gl_drm/ps2_drm.h"
#include "ps2gl_drm/gs.h"

#define PGL_MAX_AREAS		48
#define PGL_MAX_TEXTURES	64
#define PGL_MAX_LIGHTS		8
#define PGL_MATRIX_DEPTH	32
#define PGL_MAX_SLOTS		32
#define PGL_VERTEX_WINDOW	4

#define PGL_MATRIX_MODELVIEW	0
#define PGL_MATRIX_PROJECTION	1
#define PGL_MATRIX_TEXTURE	2

struct pgl_matrix {
	GLfloat m[PGL_MATRIX_DEPTH][16];
	int depth;
};

struct pgl_light {
	int enabled;
	GLfloat position[4];
	GLfloat ambient[4];
	GLfloat diffuse[4];
	GLfloat specular[4];
	GLfloat spot_direction[3];
	GLfloat spot_cutoff;
	GLfloat spot_exponent;
	GLfloat kc, kl, kq;
};

struct pgl_area {
	int used;
	int width, height;
	unsigned int psm;
	unsigned int bpp;
	unsigned int tbw;
	unsigned int pitch;
	unsigned int pages;
	struct ps2_drm_bo bo;
	struct ps2_drm_resource res;
	int bound;
	unsigned int fb_id;
	int locked;
	int slot;
	uint32_t last_seq;
};

struct pgl_slot {
	int used;
	unsigned int psm;
	unsigned int pages;
	unsigned int used_pages;
};

struct pgl_texture {
	int used;
	GLuint name;
	GLenum target;
	int width, height;
	unsigned int psm;
	unsigned int tbw;
	unsigned int bpp;
	unsigned int pitch;
	uint8_t *image;
	size_t image_bytes;
	uint32_t clut[256];
	int clut_entries;
	int has_clut;
	GLint min_filter;
	GLint mag_filter;
	GLint wrap_s;
	GLint wrap_t;
	struct ps2_drm_bo bo;
	struct ps2_drm_resource res;
	uint32_t res_handle;
	unsigned int vram_offset;
	int uploaded;
};

struct pgl_vertex {
	GLfloat pos[4];
	GLfloat normal[3];
	GLfloat color[4];
	GLfloat tex[2];
};

union pgl_reg {
	uint64_t u64;
	struct gs_prim prim;
	struct gs_test_12 test;
	struct gs_alpha_12 alpha;
	struct gs_tex0 tex0;
	struct gs_tex1 tex1;
	struct gs_clamp clamp;
	struct gs_texa texa;
	struct gs_xyoffset_12 xyoffset;
	struct gs_scissor_12 scissor;
	struct gs_dthe dthe;
	struct gs_rgbaq rgbaq;
	struct gs_uv uv;
	struct gs_xyz23 xyz2;
	struct gs_bitbltbuf bitblt;
};

struct pgl_ctx {
	int inited;

	struct ps2_drm drm;
	struct ps2_drm_bo cmd_bo;
	struct gs_cmd cmd;
	struct gs_state gs;
	uint32_t seq;
	uint32_t last_fb_id;	/* framebuffer currently on the CRTC */

	/* display and draw buffers */
	pgl_area_handle_t draw_area;
	pgl_area_handle_t next_area;
	pgl_area_handle_t zbuf_area;
	pgl_area_handle_t disp_area[2];
	int double_buffered;
	int interlaced;
	int width, height;
	GLenum clear_mask;

	struct pgl_area areas[PGL_MAX_AREAS];
	struct pgl_slot slots[PGL_MAX_SLOTS];
	struct pgl_texture textures[PGL_MAX_TEXTURES];

	/* matrices */
	struct pgl_matrix matrices[3];
	GLenum matrix_mode;

	GLfloat viewport[4];
	GLclampf clear_color[4];
	GLclampf clear_depth;
	GLclampf depth_range[2];

	/* raster state */
	int depth_test;
	int depth_mask;
	int blend;
	int cull;
	int alpha_test;
	int scissor_test;
	int texture_2d;
	int dither;
	int lighting;
	int color_material;
	GLenum color_material_mode;
	GLenum depth_func;
	GLenum blend_src;
	GLenum blend_dst;
	GLenum alpha_func;
	GLenum cull_face;
	GLenum shade_model;
	GLenum front_face;
	GLenum tex_env;
	GLclampf alpha_ref;
	GLfloat scissor_box[4];

	/* current attributes */
	GLfloat cur_color[4];
	GLfloat cur_normal[3];
	GLfloat cur_tex[2];

	/* lighting */
	struct pgl_light lights[PGL_MAX_LIGHTS];
	GLfloat lm_ambient[4];
	GLfloat mat_ambient[4];
	GLfloat mat_diffuse[4];
	GLfloat mat_specular[4];
	GLfloat mat_emission[4];
	GLfloat mat_shininess;
	GLfloat mat_ambient_scene[4];
	int two_side;
	int local_viewer;

	/* textures */
	GLuint bound_texture;
	uint32_t cur_clut[256];
	int cur_clut_entries;

	/* arrays */
	int vertex_array;
	int normal_array;
	int color_array;
	int texcoord_array;
	int vertex_size, normal_size, color_size, texcoord_size;
	GLsizei vertex_stride, normal_stride, color_stride, texcoord_stride;
	GLenum vertex_type, normal_type, color_type, texcoord_type;
	const void *vertex_ptr;
	const void *normal_ptr;
	const void *color_ptr;
	const void *texcoord_ptr;

	/* immediate mode */
	GLenum vmode;
	int prim_open;
	int vcount;
	int parity;
	struct pgl_vertex vwin[PGL_VERTEX_WINDOW];
	struct pgl_vertex first;
	struct pgl_vertex last;

	/* batching */
	uint32_t batch_prim;
	int batch_textured;
	int batch_open;

	GLenum error;
	GLenum client_active_texture;
};

extern struct pgl_ctx pgl;

/* core */
void pgl_apply_state(void);
void pgl_flush_batch(void);
int pgl_submit_frame(pgl_area_handle_t target, pgl_area_handle_t zbuf);

/* Freestanding math (no libm in the PS2 Linux user space image). */
float pgl_sqrtf(float x);
float pgl_sinf(float x);
float pgl_cosf(float x);
float pgl_logf(float x);
float pgl_expf(float x);
float pgl_powf(float x, float y);
int pgl_make_space(size_t qwords);
void pgl_begin_batch(uint32_t prim_type, int textured);
struct pgl_area *pgl_area_get(pgl_area_handle_t handle);
struct pgl_texture *pgl_texture_get(GLuint name);
struct pgl_texture *pgl_texture_current(void);
int pgl_texture_upload(struct pgl_texture *tex);
void pgl_emit_triangle(struct pgl_vertex *a, struct pgl_vertex *b,
		       struct pgl_vertex *c);
void pgl_emit_line(struct pgl_vertex *a, struct pgl_vertex *b);
void pgl_emit_point(struct pgl_vertex *a);
void pgl_vertex_input(const struct pgl_vertex *v);
void pgl_clear(GLbitfield mask);

/* matrices */
void pgl_matrix_identity(GLfloat *m);
void pgl_matrix_multiply(GLfloat *out, const GLfloat *a, const GLfloat *b);
void pgl_matrix_transform(GLfloat *out, const GLfloat *m, const GLfloat *v);
void pgl_matrix_inverse_transpose3(GLfloat *out, const GLfloat *m);
void pgl_matvec3(GLfloat *out, const GLfloat *m, const GLfloat *v);

/* lighting */
void pgl_light_vertex(const struct pgl_vertex *v, const GLfloat *mv,
		      GLfloat *color_out);

/* helpers */
static inline GLfloat pgl_clampf(GLfloat v, GLfloat lo, GLfloat hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

#endif /* _PGL_INTERNAL_H */
