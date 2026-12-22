// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Fixed-function state: client state that maps onto GS registers, lighting
 * parameters, and the GL query entry points the library can honestly answer.
 */

#include <stdint.h>

#include "pgl_internal.h"
#include "ps2gl_drm/ps2_platform.h"

void glEnable(GLenum cap)
{
	switch (cap) {
	case GL_DEPTH_TEST:
		pgl.depth_test = 1;
		break;
	case GL_BLEND:
		pgl.blend = 1;
		pgl_flush_batch();
		break;
	case GL_CULL_FACE:
		pgl.cull = 1;
		break;
	case GL_TEXTURE_2D:
		pgl.texture_2d = 1;
		pgl_flush_batch();
		break;
	case GL_LIGHTING:
		pgl.lighting = 1;
		break;
	case GL_ALPHA_TEST:
		pgl.alpha_test = 1;
		break;
	case GL_SCISSOR_TEST:
		pgl.scissor_test = 1;
		pgl_flush_batch();
		break;
	case GL_COLOR_MATERIAL:
		pgl.color_material = 1;
		break;
	case GL_DITHER:
		pgl.dither = 1;
		pgl_flush_batch();
		break;
	case GL_FOG:
	case GL_NORMALIZE:
		/* Normals are always normalised; fog is a P4 item. */
		break;
	default:
		if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + PGL_MAX_LIGHTS) {
			pgl.lights[cap - GL_LIGHT0].enabled = 1;
			break;
		}
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glDisable(GLenum cap)
{
	switch (cap) {
	case GL_DEPTH_TEST:
		pgl.depth_test = 0;
		break;
	case GL_BLEND:
		pgl.blend = 0;
		pgl_flush_batch();
		break;
	case GL_CULL_FACE:
		pgl.cull = 0;
		break;
	case GL_TEXTURE_2D:
		pgl.texture_2d = 0;
		pgl_flush_batch();
		break;
	case GL_LIGHTING:
		pgl.lighting = 0;
		break;
	case GL_ALPHA_TEST:
		pgl.alpha_test = 0;
		break;
	case GL_SCISSOR_TEST:
		pgl.scissor_test = 0;
		pgl_flush_batch();
		break;
	case GL_COLOR_MATERIAL:
		pgl.color_material = 0;
		break;
	case GL_DITHER:
		pgl.dither = 0;
		pgl_flush_batch();
		break;
	case GL_FOG:
	case GL_NORMALIZE:
		break;
	default:
		if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + PGL_MAX_LIGHTS) {
			pgl.lights[cap - GL_LIGHT0].enabled = 0;
			break;
		}
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glDepthFunc(GLenum func)
{
	pgl.depth_func = func;
}

void glDepthMask(GLboolean flag)
{
	pgl.depth_mask = flag ? 1 : 0;
	pgl_flush_batch();
}

void glBlendFunc(GLenum src, GLenum dst)
{
	pgl.blend_src = src;
	pgl.blend_dst = dst;
	pgl_flush_batch();
}

void glAlphaFunc(GLenum func, GLclampf ref)
{
	pgl.alpha_func = func;
	pgl.alpha_ref = ref;
}

void glCullFace(GLenum mode)
{
	pgl.cull_face = mode;
}

void glFrontFace(GLenum mode)
{
	pgl.front_face = mode;
}

void glShadeModel(GLenum mode)
{
	pgl.shade_model = mode;
	pgl_flush_batch();
}

void glColorMask(GLboolean red, GLboolean green, GLboolean blue,
		 GLboolean alpha)
{
	/*
	 * The GS has no per-channel write mask.  The state is accepted so that
	 * portable code runs, but it has no effect on the framebuffer.
	 */
	(void)red;
	(void)green;
	(void)blue;
	(void)alpha;
}

void glDepthRange(GLclampd z_near, GLclampd z_far)
{
	pgl.depth_range[0] = (GLclampf)z_near;
	pgl.depth_range[1] = (GLclampf)z_far;
}

void glClearStencil(GLint s)
{
	(void)s;
}

void glHint(GLenum target, GLenum mode)
{
	(void)target;
	(void)mode;
}

void glPolygonMode(GLenum face, GLenum mode)
{
	(void)face;
	if (mode != GL_FILL)
		pgl.error = GL_INVALID_ENUM;
}

void glLightf(GLenum light, GLenum pname, GLfloat param)
{
	struct pgl_light *l;

	if (light < GL_LIGHT0 || light >= GL_LIGHT0 + PGL_MAX_LIGHTS) {
		pgl.error = GL_INVALID_ENUM;
		return;
	}
	l = &pgl.lights[light - GL_LIGHT0];

	switch (pname) {
	case GL_CONSTANT_ATTENUATION:
		l->kc = param;
		break;
	case GL_LINEAR_ATTENUATION:
		l->kl = param;
		break;
	case GL_QUADRATIC_ATTENUATION:
		l->kq = param;
		break;
	case GL_SPOT_EXPONENT:
		l->spot_exponent = param;
		break;
	case GL_SPOT_CUTOFF:
		l->spot_cutoff = param;
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glLightfv(GLenum light, GLenum pname, const GLfloat *params)
{
	struct pgl_light *l;
	int i;

	if (light < GL_LIGHT0 || light >= GL_LIGHT0 + PGL_MAX_LIGHTS) {
		pgl.error = GL_INVALID_ENUM;
		return;
	}
	l = &pgl.lights[light - GL_LIGHT0];

	switch (pname) {
	case GL_POSITION:
		for (i = 0; i < 4; i++)
			l->position[i] = params[i];
		break;
	case GL_AMBIENT:
		for (i = 0; i < 4; i++)
			l->ambient[i] = params[i];
		break;
	case GL_DIFFUSE:
		for (i = 0; i < 4; i++)
			l->diffuse[i] = params[i];
		break;
	case GL_SPECULAR:
		for (i = 0; i < 4; i++)
			l->specular[i] = params[i];
		break;
	case GL_SPOT_DIRECTION:
		for (i = 0; i < 3; i++)
			l->spot_direction[i] = params[i];
		break;
	case GL_SPOT_EXPONENT:
		l->spot_exponent = params[0];
		break;
	case GL_SPOT_CUTOFF:
		l->spot_cutoff = params[0];
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glLighti(GLenum light, GLenum pname, GLint param)
{
	glLightf(light, pname, (GLfloat)param);
}

void glLightiv(GLenum light, GLenum pname, const GLint *params)
{
	GLfloat f[4];

	f[0] = (GLfloat)params[0];
	f[1] = (GLfloat)params[1];
	f[2] = (GLfloat)params[2];
	f[3] = (GLfloat)params[3];
	glLightfv(light, pname, f);
}

void glLightModelf(GLenum pname, GLfloat param)
{
	if (pname == GL_LIGHT_MODEL_TWO_SIDE)
		pgl.two_side = param != 0.0f;
	else if (pname == GL_LIGHT_MODEL_LOCAL_VIEWER)
		pgl.local_viewer = param != 0.0f;
}

void glLightModelfv(GLenum pname, const GLfloat *params)
{
	int i;

	if (pname == GL_LIGHT_MODEL_AMBIENT) {
		for (i = 0; i < 4; i++)
			pgl.lm_ambient[i] = params[i];
	} else if (pname == GL_LIGHT_MODEL_TWO_SIDE) {
		pgl.two_side = params[0] != 0.0f;
	} else if (pname == GL_LIGHT_MODEL_LOCAL_VIEWER) {
		pgl.local_viewer = params[0] != 0.0f;
	}
}

void glMaterialf(GLenum face, GLenum pname, GLfloat param)
{
	(void)face;
	if (pname == GL_SHININESS)
		pgl.mat_shininess = param;
	else
		pgl.error = GL_INVALID_ENUM;
}

void glMaterialfv(GLenum face, GLenum pname, const GLfloat *params)
{
	int i;

	(void)face;
	switch (pname) {
	case GL_AMBIENT:
		for (i = 0; i < 4; i++)
			pgl.mat_ambient[i] = params[i];
		break;
	case GL_DIFFUSE:
		for (i = 0; i < 4; i++)
			pgl.mat_diffuse[i] = params[i];
		break;
	case GL_SPECULAR:
		for (i = 0; i < 4; i++)
			pgl.mat_specular[i] = params[i];
		break;
	case GL_EMISSION:
		for (i = 0; i < 4; i++)
			pgl.mat_emission[i] = params[i];
		break;
	case GL_SHININESS:
		pgl.mat_shininess = params[0];
		break;
	case GL_AMBIENT_AND_DIFFUSE:
	default:
		for (i = 0; i < 4; i++) {
			pgl.mat_ambient[i] = params[i];
			pgl.mat_diffuse[i] = params[i];
		}
		break;
	}
}

void glMateriali(GLenum face, GLenum pname, GLint param)
{
	glMaterialf(face, pname, (GLfloat)param);
}

void glMaterialiv(GLenum face, GLenum pname, const GLint *params)
{
	GLfloat f[4];

	f[0] = (GLfloat)params[0];
	f[1] = (GLfloat)params[1];
	f[2] = (GLfloat)params[2];
	f[3] = (GLfloat)params[3];
	glMaterialfv(face, pname, f);
}

void glColorMaterial(GLenum face, GLenum mode)
{
	(void)face;
	pgl.color_material_mode = mode;
}

/* ------------------------------------------------------------------ */
/* queries                                                            */
/* ------------------------------------------------------------------ */

GLenum glGetError(void)
{
	GLenum e = pgl.error;

	pgl.error = GL_NO_ERROR;
	return e;
}

void glGetIntegerv(GLenum pname, GLint *params)
{
	if (!params)
		return;

	switch (pname) {
	case GL_MATRIX_MODE:
		params[0] = (GLint)pgl.matrix_mode;
		break;
	case GL_DEPTH_FUNC:
		params[0] = (GLint)pgl.depth_func;
		break;
	case GL_BLEND_SRC:
		params[0] = (GLint)pgl.blend_src;
		break;
	case GL_BLEND_DST:
		params[0] = (GLint)pgl.blend_dst;
		break;
	case GL_CULL_FACE_MODE:
		params[0] = (GLint)pgl.cull_face;
		break;
	case GL_FRONT_FACE:
		params[0] = (GLint)pgl.front_face;
		break;
	case GL_SHADE_MODEL:
		params[0] = (GLint)pgl.shade_model;
		break;
	case GL_TEXTURE_BINDING_2D:
		params[0] = (GLint)pgl.bound_texture;
		break;
	case GL_MAX_TEXTURE_SIZE:
		params[0] = 1024;
		break;
	case GL_MAX_LIGHTS:
		params[0] = PGL_MAX_LIGHTS;
		break;
	case GL_VIEWPORT:
		params[0] = (GLint)pgl.viewport[0];
		params[1] = (GLint)pgl.viewport[1];
		params[2] = (GLint)pgl.viewport[2];
		params[3] = (GLint)pgl.viewport[3];
		break;
	case GL_SCISSOR_BOX:
		params[0] = (GLint)pgl.scissor_box[0];
		params[1] = (GLint)pgl.scissor_box[1];
		params[2] = (GLint)pgl.scissor_box[2];
		params[3] = (GLint)pgl.scissor_box[3];
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glGetFloatv(GLenum pname, GLfloat *params)
{
	if (!params)
		return;

	switch (pname) {
	case GL_MODELVIEW_MATRIX:
		for (int i = 0; i < 16; i++)
			params[i] = pgl.matrices[PGL_MATRIX_MODELVIEW].m[
				pgl.matrices[PGL_MATRIX_MODELVIEW].depth][i];
		break;
	case GL_PROJECTION_MATRIX:
		for (int i = 0; i < 16; i++)
			params[i] = pgl.matrices[PGL_MATRIX_PROJECTION].m[
				pgl.matrices[PGL_MATRIX_PROJECTION].depth][i];
		break;
	case GL_TEXTURE_MATRIX:
		for (int i = 0; i < 16; i++)
			params[i] = pgl.matrices[PGL_MATRIX_TEXTURE].m[
				pgl.matrices[PGL_MATRIX_TEXTURE].depth][i];
		break;
	case GL_COLOR_CLEAR_VALUE:
		for (int i = 0; i < 4; i++)
			params[i] = pgl.clear_color[i];
		break;
	case GL_DEPTH_CLEAR_VALUE:
		params[0] = pgl.clear_depth;
		break;
	case GL_CURRENT_COLOR:
		for (int i = 0; i < 4; i++)
			params[i] = pgl.cur_color[i];
		break;
	case GL_VIEWPORT:
		for (int i = 0; i < 4; i++)
			params[i] = pgl.viewport[i];
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glGetBooleanv(GLenum pname, GLboolean *params)
{
	GLint tmp[4];

	if (!params)
		return;
	glGetIntegerv(pname, tmp);
	params[0] = tmp[0] != 0;
}

GLboolean glIsEnabled(GLenum cap)
{
	switch (cap) {
	case GL_DEPTH_TEST:
		return pgl.depth_test;
	case GL_BLEND:
		return pgl.blend;
	case GL_CULL_FACE:
		return pgl.cull;
	case GL_TEXTURE_2D:
		return pgl.texture_2d;
	case GL_LIGHTING:
		return pgl.lighting;
	case GL_ALPHA_TEST:
		return pgl.alpha_test;
	case GL_SCISSOR_TEST:
		return pgl.scissor_test;
	case GL_COLOR_MATERIAL:
		return pgl.color_material;
	case GL_DITHER:
		return pgl.dither;
	default:
		if (cap >= GL_LIGHT0 && cap < GL_LIGHT0 + PGL_MAX_LIGHTS)
			return pgl.lights[cap - GL_LIGHT0].enabled;
		return GL_FALSE;
	}
}

const GLubyte *glGetString(GLenum name)
{
	switch (name) {
	case GL_VENDOR:
		return (const GLubyte *)"ps2gl-drm";
	case GL_RENDERER:
		return (const GLubyte *)"EE T&L / GS raster";
	case GL_VERSION:
		return (const GLubyte *)"1.1 (ps2gl-drm)";
	case GL_EXTENSIONS:
		return (const GLubyte *)"";
	default:
		pgl.error = GL_INVALID_ENUM;
		return (const GLubyte *)"";
	}
}

void glFlush(void)
{
	if (pgl.inited)
		pgl_submit_frame(pgl.draw_area, pgl.zbuf_area);
}

void glFinish(void)
{
	pglFinish();
}

void glAccum(GLenum op, GLfloat value)
{
	(void)op;
	(void)value;
}
