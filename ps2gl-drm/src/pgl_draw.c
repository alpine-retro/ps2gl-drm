// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Geometry front end: immediate mode, vertex arrays, EE transform, frustum
 * clipping and GIF vertex emission.
 *
 * Every triangle is clipped on the EE against seven half spaces (near, far,
 * four side planes and w > 0) and then fan-triangulated.  This keeps XYZ2
 * coordinates inside the 16-bit signed range the GS expects, which is what
 * makes scissor clipping well defined instead of wrapping around a 12-bit
 * coordinate space.
 */

#include <stdint.h>

#include "pgl_internal.h"
#include "ps2gl_drm/ps2_platform.h"

#define PGL_CLIP_MAX	16

struct pgl_shaded {
	GLfloat clip[4];
	GLfloat color[4];
	GLfloat u, v;
};

enum {
	PGL_PLANE_NEAR,
	PGL_PLANE_FAR,
	PGL_PLANE_LEFT,
	PGL_PLANE_RIGHT,
	PGL_PLANE_BOTTOM,
	PGL_PLANE_TOP,
	PGL_PLANE_W,
};

/* ------------------------------------------------------------------ */
/* transforms                                                         */
/* ------------------------------------------------------------------ */

static void pgl_shade(const struct pgl_vertex *v, struct pgl_shaded *s)
{
	const GLfloat *mv = pgl.matrices[PGL_MATRIX_MODELVIEW].m[
		pgl.matrices[PGL_MATRIX_MODELVIEW].depth];
	const GLfloat *pm = pgl.matrices[PGL_MATRIX_PROJECTION].m[
		pgl.matrices[PGL_MATRIX_PROJECTION].depth];
	const GLfloat *tm = pgl.matrices[PGL_MATRIX_TEXTURE].m[
		pgl.matrices[PGL_MATRIX_TEXTURE].depth];
	GLfloat eye[4];
	GLfloat tex[4];
	int i;

	pgl_matrix_transform(eye, mv, v->pos);
	pgl_matrix_transform(s->clip, pm, eye);

	if (pgl.lighting) {
		pgl_light_vertex(v, mv, s->color);
	} else {
		for (i = 0; i < 4; i++)
			s->color[i] = v->color[i];
	}

	tex[0] = v->tex[0];
	tex[1] = v->tex[1];
	tex[2] = 0.0f;
	tex[3] = 1.0f;
	pgl_matrix_transform(tex, tm, tex);
	if (tex[3] > 1.0e-8f || tex[3] < -1.0e-8f) {
		s->u = tex[0] / tex[3];
		s->v = tex[1] / tex[3];
	} else {
		s->u = tex[0];
		s->v = tex[1];
	}
}

static GLfloat pgl_plane_distance(int plane, const struct pgl_shaded *s)
{
	switch (plane) {
	case PGL_PLANE_NEAR:
		return s->clip[2] + s->clip[3];
	case PGL_PLANE_FAR:
		return s->clip[3] - s->clip[2];
	case PGL_PLANE_LEFT:
		return s->clip[0] + s->clip[3];
	case PGL_PLANE_RIGHT:
		return s->clip[3] - s->clip[0];
	case PGL_PLANE_BOTTOM:
		return s->clip[1] + s->clip[3];
	case PGL_PLANE_TOP:
		return s->clip[3] - s->clip[1];
	case PGL_PLANE_W:
	default:
		return s->clip[3] - 1.0e-4f;
	}
}

static void pgl_lerp_shaded(struct pgl_shaded *out, const struct pgl_shaded *a,
			    const struct pgl_shaded *b, GLfloat t)
{
	int i;

	for (i = 0; i < 4; i++)
		out->clip[i] = a->clip[i] + (b->clip[i] - a->clip[i]) * t;
	for (i = 0; i < 4; i++)
		out->color[i] = a->color[i] + (b->color[i] - a->color[i]) * t;
	out->u = a->u + (b->u - a->u) * t;
	out->v = a->v + (b->v - a->v) * t;
}

static int pgl_clip_plane(const struct pgl_shaded *in, int n,
			  struct pgl_shaded *out, int plane)
{
	int m = 0;
	int i;

	for (i = 0; i < n; i++) {
		const struct pgl_shaded *a = &in[i];
		const struct pgl_shaded *b = &in[(i + 1) % n];
		GLfloat da = pgl_plane_distance(plane, a);
		GLfloat db = pgl_plane_distance(plane, b);

		if (da >= 0.0f)
			out[m++] = *a;

		if ((da >= 0.0f) != (db >= 0.0f)) {
			GLfloat t = da / (da - db);

			pgl_lerp_shaded(&out[m++], a, b, t);
		}
		if (m >= PGL_CLIP_MAX - 1)
			break;
	}
	return m;
}

/* ------------------------------------------------------------------ */
/* raster-space emission                                              */
/* ------------------------------------------------------------------ */

static int pgl_textured(void)
{
	struct pgl_texture *tex = pgl_texture_current();

	return pgl.texture_2d && tex && tex->used;
}

static void pgl_emit_projected(const struct pgl_shaded *s, int textured)
{
	struct gs_vertex gv;
	GLfloat w = s->clip[3];
	GLfloat inv = 1.0f / w;
	GLfloat ndc_x = s->clip[0] * inv;
	GLfloat ndc_y = s->clip[1] * inv;
	GLfloat ndc_z = s->clip[2] * inv;
	GLfloat sx = pgl.viewport[0] + (ndc_x * 0.5f + 0.5f) * pgl.viewport[2];
	GLfloat sy_gl = pgl.viewport[1] + (ndc_y * 0.5f + 0.5f) * pgl.viewport[3];
	GLfloat sy = (GLfloat)pgl.height - sy_gl;
	GLfloat z = 0.5f - ndc_z * 0.5f;
	GLfloat c;

	z = pgl_clampf(z, 0.0f, 1.0f);

	gv.x = (int16_t)(int)(pgl_clampf(sx * 16.0f, -32000.0f, 32000.0f));
	gv.y = (int16_t)(int)(pgl_clampf(sy * 16.0f, -32000.0f, 32000.0f));
	gv.z = (uint32_t)(z * 16777215.0f);

	gv.u = (uint16_t)((int)(s->u * 4096.0f) & 0x3fff);
	gv.v = (uint16_t)((int)(s->v * 4096.0f) & 0x3fff);

	c = pgl_clampf(s->color[0], 0.0f, 1.0f) * 255.0f + 0.5f;
	gv.r = (uint8_t)(int)c;
	c = pgl_clampf(s->color[1], 0.0f, 1.0f) * 255.0f + 0.5f;
	gv.g = (uint8_t)(int)c;
	c = pgl_clampf(s->color[2], 0.0f, 1.0f) * 255.0f + 0.5f;
	gv.b = (uint8_t)(int)c;
	c = pgl_clampf(s->color[3], 0.0f, 1.0f) * 128.0f + 0.5f;
	gv.a = (uint8_t)(int)c;

	gs_prim_vertex(&pgl.cmd, &gv, textured);
}

/* ------------------------------------------------------------------ */
/* primitives                                                         */
/* ------------------------------------------------------------------ */

void pgl_emit_triangle(struct pgl_vertex *a, struct pgl_vertex *b,
		       struct pgl_vertex *c)
{
	struct pgl_shaded sa, sb, sc;
	struct pgl_shaded poly[PGL_CLIP_MAX];
	struct pgl_shaded tmp[PGL_CLIP_MAX];
	struct pgl_shaded *src = poly;
	struct pgl_shaded *dst = tmp;
	int n = 3;
	int plane, i;
	int textured = pgl_textured();

	pgl_shade(a, &sa);
	pgl_shade(b, &sb);
	pgl_shade(c, &sc);

	if (pgl.cull) {
		GLfloat area = 0.0f;

		{
			GLfloat ax = sa.clip[0] / sa.clip[3];
			GLfloat ay = sa.clip[1] / sa.clip[3];
			GLfloat bx = sb.clip[0] / sb.clip[3];
			GLfloat by = sb.clip[1] / sb.clip[3];
			GLfloat cx = sc.clip[0] / sc.clip[3];
			GLfloat cy = sc.clip[1] / sc.clip[3];

			area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
		}

		if (sa.clip[3] > 0.0f && sb.clip[3] > 0.0f &&
		    sc.clip[3] > 0.0f) {
			int ccw = area > 0.0f;

			if (pgl.front_face == GL_CW)
				ccw = !ccw;

			if (pgl.cull_face == GL_FRONT_AND_BACK)
				return;
			if (pgl.cull_face == GL_BACK && !ccw)
				return;
			if (pgl.cull_face == GL_FRONT && ccw)
				return;
		}
	}

	poly[0] = sa;
	poly[1] = sb;
	poly[2] = sc;

	for (plane = PGL_PLANE_NEAR; plane <= PGL_PLANE_W; plane++) {
		n = pgl_clip_plane(src, n, dst, plane);
		if (n < 3)
			return;
		{
			struct pgl_shaded *t = src;

			src = dst;
			dst = t;
		}
	}

	if (!pgl_make_space(40))
		return;
	pgl_begin_batch(GS_PRIM_TRIANGLE, textured);

	for (i = 1; i + 1 < n; i++) {
		pgl_emit_projected(&src[0], textured);
		pgl_emit_projected(&src[i], textured);
		pgl_emit_projected(&src[i + 1], textured);
	}
}

void pgl_emit_line(struct pgl_vertex *a, struct pgl_vertex *b)
{
	struct pgl_shaded sa, sb;
	struct pgl_shaded poly[PGL_CLIP_MAX];
	struct pgl_shaded tmp[PGL_CLIP_MAX];
	struct pgl_shaded *src = poly;
	struct pgl_shaded *dst = tmp;
	int n = 2;
	int plane;
	GLfloat ax, ay, bx, by, dx, dy, t0 = 0.0f, t1 = 1.0f;
	int textured = pgl_textured();

	pgl_shade(a, &sa);
	pgl_shade(b, &sb);
	poly[0] = sa;
	poly[1] = sb;

	for (plane = PGL_PLANE_NEAR; plane <= PGL_PLANE_W; plane++) {
		n = pgl_clip_plane(src, n, dst, plane);
		if (n < 2)
			return;
		{
			struct pgl_shaded *t = src;

			src = dst;
			dst = t;
		}
	}

	ax = src[0].clip[0] / src[0].clip[3];
	ay = src[0].clip[1] / src[0].clip[3];
	bx = src[1].clip[0] / src[1].clip[3];
	by = src[1].clip[1] / src[1].clip[3];

	/* Clip in 2D against the viewport to keep coordinates in range. */
	dx = bx - ax;
	dy = by - ay;
#define PGL_LINE_EDGE(p, q)					\
	do {							\
		if ((p) == 0.0f) {				\
			if ((q) < 0.0f)				\
				return;				\
		} else {					\
			GLfloat r = (q) / (p);			\
			if ((p) < 0.0f) {			\
				if (r > t1) return;		\
				if (r > t0) t0 = r;		\
			} else {				\
				if (r < t0) return;		\
				if (r < t1) t1 = r;		\
			}					\
		}						\
	} while (0)

	PGL_LINE_EDGE(-dx, ax - 1.0f);
	PGL_LINE_EDGE(dx, 1.0f - ax);
	PGL_LINE_EDGE(-dy, ay - 1.0f);
	PGL_LINE_EDGE(dy, 1.0f - ay);
#undef PGL_LINE_EDGE

	if (t0 > t1)
		return;

	if (t0 != 0.0f || t1 != 1.0f) {
		struct pgl_shaded a0 = src[0];
		struct pgl_shaded b0 = src[1];

		if (t0 != 0.0f)
			pgl_lerp_shaded(&src[0], &a0, &b0, t0);
		if (t1 != 1.0f)
			pgl_lerp_shaded(&src[1], &a0, &b0, t1);
	}

	if (!pgl_make_space(32))
		return;
	pgl_begin_batch(GS_PRIM_LINE, textured);
	pgl_emit_projected(&src[0], textured);
	pgl_emit_projected(&src[1], textured);
}

void pgl_emit_point(struct pgl_vertex *a)
{
	struct pgl_shaded s;
	GLfloat sx, sy;
	int textured = pgl_textured();

	pgl_shade(a, &s);
	if (s.clip[3] <= 0.0f)
		return;

	sx = s.clip[0] / s.clip[3];
	sy = s.clip[1] / s.clip[3];
	if (sx < -1.0f || sx > 1.0f || sy < -1.0f || sy > 1.0f)
		return;

	if (!pgl_make_space(24))
		return;
	pgl_begin_batch(GS_PRIM_POINT, textured);
	pgl_emit_projected(&s, textured);
}

/* ------------------------------------------------------------------ */
/* immediate mode                                                     */
/* ------------------------------------------------------------------ */

void pgl_vertex_input(const struct pgl_vertex *v)
{
	switch (pgl.vmode) {
	case GL_POINTS:
		pgl_emit_point((struct pgl_vertex *)v);
		break;
	case GL_LINES:
		pgl.vwin[pgl.vcount++] = *v;
		if (pgl.vcount == 2) {
			pgl_emit_line(&pgl.vwin[0], &pgl.vwin[1]);
			pgl.vcount = 0;
		}
		break;
	case GL_LINE_STRIP:
		/* ps2gl aliases GL_LINE_LOOP to GL_LINE_STRIP, so loops stay open. */
		if (pgl.vcount == 0) {
			pgl.first = *v;
			pgl.last = *v;
			pgl.vcount = 1;
		} else {
			pgl_emit_line(&pgl.last, (struct pgl_vertex *)v);
			pgl.last = *v;
		}
		break;
	case GL_TRIANGLES:
		pgl.vwin[pgl.vcount++] = *v;
		if (pgl.vcount == 3) {
			pgl_emit_triangle(&pgl.vwin[0], &pgl.vwin[1],
					  &pgl.vwin[2]);
			pgl.vcount = 0;
		}
		break;
	case GL_TRIANGLE_STRIP:
		if (pgl.vcount < 2) {
			pgl.vwin[pgl.vcount++] = *v;
		} else if (pgl.parity == 0) {
			pgl_emit_triangle(&pgl.vwin[0], &pgl.vwin[1],
					  (struct pgl_vertex *)v);
			pgl.vwin[0] = pgl.vwin[1];
			pgl.vwin[1] = *v;
			pgl.parity = 1;
		} else {
			pgl_emit_triangle(&pgl.vwin[1], &pgl.vwin[0],
					  (struct pgl_vertex *)v);
			pgl.vwin[0] = pgl.vwin[1];
			pgl.vwin[1] = *v;
			pgl.parity = 0;
		}
		break;
	case GL_TRIANGLE_FAN:
	case GL_POLYGON:
		if (pgl.vcount == 0) {
			pgl.first = *v;
			pgl.vcount = 1;
		} else if (pgl.vcount == 1) {
			pgl.last = *v;
			pgl.vcount = 2;
		} else {
			pgl_emit_triangle(&pgl.first, &pgl.last,
					  (struct pgl_vertex *)v);
			pgl.last = *v;
		}
		break;
	case GL_QUADS:
		pgl.vwin[pgl.vcount++] = *v;
		if (pgl.vcount == 4) {
			pgl_emit_triangle(&pgl.vwin[0], &pgl.vwin[1],
					  &pgl.vwin[2]);
			pgl_emit_triangle(&pgl.vwin[0], &pgl.vwin[2],
					  &pgl.vwin[3]);
			pgl.vcount = 0;
		}
		break;
	case GL_QUAD_STRIP:
		if (pgl.vcount < 2) {
			pgl.vwin[pgl.vcount++] = *v;
		} else {
			pgl_emit_triangle(&pgl.vwin[0], &pgl.vwin[1],
					  (struct pgl_vertex *)v);
			pgl_emit_triangle(&pgl.vwin[0], (struct pgl_vertex *)v,
					  &pgl.vwin[1]);
			pgl.vwin[0] = pgl.vwin[1];
			pgl.vwin[1] = *v;
		}
		break;
	default:
		break;
	}
}

void glBegin(GLenum mode)
{
	if (pgl.prim_open) {
		pgl.error = GL_INVALID_OPERATION;
		return;
	}

	switch (mode) {
	case GL_POINTS:
	case GL_LINES:
	case GL_LINE_STRIP:
	case GL_TRIANGLES:
	case GL_TRIANGLE_STRIP:
	case GL_TRIANGLE_FAN:
	case GL_QUADS:
	case GL_QUAD_STRIP:
	case GL_POLYGON:
		pgl.vmode = mode;
		pgl.vcount = 0;
		pgl.parity = 0;
		pgl.prim_open = 1;
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glEnd(void)
{
	if (!pgl.prim_open)
		return;

	if ((pgl.vmode == GL_LINE_LOOP) && pgl.vcount >= 2)
		pgl_emit_line(&pgl.last, &pgl.first);

	pgl.prim_open = 0;
	pgl.vcount = 0;
}

static void pgl_vertex3(GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
	struct pgl_vertex v;
	int i;

	v.pos[0] = x;
	v.pos[1] = y;
	v.pos[2] = z;
	v.pos[3] = w;
	for (i = 0; i < 3; i++)
		v.normal[i] = pgl.cur_normal[i];
	for (i = 0; i < 4; i++)
		v.color[i] = pgl.cur_color[i];
	v.tex[0] = pgl.cur_tex[0];
	v.tex[1] = pgl.cur_tex[1];
	pgl_vertex_input(&v);
}

void glVertex2f(GLfloat x, GLfloat y)
{
	pgl_vertex3(x, y, 0.0f, 1.0f);
}

void glVertex3f(GLfloat x, GLfloat y, GLfloat z)
{
	pgl_vertex3(x, y, z, 1.0f);
}

void glVertex4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
	pgl_vertex3(x, y, z, w);
}

void glVertex2fv(const GLfloat *v)
{
	glVertex2f(v[0], v[1]);
}

void glVertex3fv(const GLfloat *v)
{
	glVertex3f(v[0], v[1], v[2]);
}

void glVertex4fv(const GLfloat *v)
{
	glVertex4f(v[0], v[1], v[2], v[3]);
}

void glVertex2d(GLdouble x, GLdouble y)
{
	glVertex2f((GLfloat)x, (GLfloat)y);
}

void glVertex3d(GLdouble x, GLdouble y, GLdouble z)
{
	glVertex3f((GLfloat)x, (GLfloat)y, (GLfloat)z);
}

void glColor3f(GLfloat r, GLfloat g, GLfloat b)
{
	pgl.cur_color[0] = r;
	pgl.cur_color[1] = g;
	pgl.cur_color[2] = b;
	pgl.cur_color[3] = 1.0f;
}

void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
	pgl.cur_color[0] = r;
	pgl.cur_color[1] = g;
	pgl.cur_color[2] = b;
	pgl.cur_color[3] = a;
}

void glColor3fv(const GLfloat *c)
{
	glColor3f(c[0], c[1], c[2]);
}

void glColor4fv(const GLfloat *c)
{
	glColor4f(c[0], c[1], c[2], c[3]);
}

void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a)
{
	glColor4f(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
}

void glColor3ub(GLubyte r, GLubyte g, GLubyte b)
{
	glColor4ub(r, g, b, 255);
}

void glColor4ubv(const GLubyte *c)
{
	glColor4ub(c[0], c[1], c[2], c[3]);
}

void glColor3ubv(const GLubyte *c)
{
	glColor3ub(c[0], c[1], c[2]);
}

void glNormal3f(GLfloat x, GLfloat y, GLfloat z)
{
	pgl.cur_normal[0] = x;
	pgl.cur_normal[1] = y;
	pgl.cur_normal[2] = z;
}

void glNormal3fv(const GLfloat *n)
{
	glNormal3f(n[0], n[1], n[2]);
}

void glTexCoord2f(GLfloat u, GLfloat v)
{
	pgl.cur_tex[0] = u;
	pgl.cur_tex[1] = v;
}

void glTexCoord2fv(const GLfloat *t)
{
	glTexCoord2f(t[0], t[1]);
}

void glEdgeFlag(GLboolean flag)
{
	(void)flag;
}

void glEdgeFlagv(const GLboolean *flag)
{
	(void)flag;
}

void glRectf(GLfloat x1, GLfloat y1, GLfloat x2, GLfloat y2)
{
	glBegin(GL_QUADS);
	glVertex2f(x1, y1);
	glVertex2f(x2, y1);
	glVertex2f(x2, y2);
	glVertex2f(x1, y2);
	glEnd();
}

/* ------------------------------------------------------------------ */
/* vertex arrays                                                      */
/* ------------------------------------------------------------------ */

void glVertexPointer(GLint size, GLenum type, GLsizei stride,
		     const GLvoid *ptr)
{
	pgl.vertex_size = size;
	pgl.vertex_type = type;
	pgl.vertex_stride = stride;
	pgl.vertex_ptr = ptr;
}

void glNormalPointer(GLenum type, GLsizei stride, const GLvoid *ptr)
{
	pgl.normal_type = type;
	pgl.normal_stride = stride;
	pgl.normal_ptr = ptr;
}

void pglNormalPointer(GLint size, GLenum type, GLsizei stride,
		      const GLvoid *ptr)
{
	(void)size;
	glNormalPointer(type, stride, ptr);
}

void glColorPointer(GLint size, GLenum type, GLsizei stride,
		    const GLvoid *ptr)
{
	pgl.color_size = size;
	pgl.color_type = type;
	pgl.color_stride = stride;
	pgl.color_ptr = ptr;
}

void glTexCoordPointer(GLint size, GLenum type, GLsizei stride,
		       const GLvoid *ptr)
{
	pgl.texcoord_size = size;
	pgl.texcoord_type = type;
	pgl.texcoord_stride = stride;
	pgl.texcoord_ptr = ptr;
}

static int pgl_type_size(GLenum type)
{
	switch (type) {
	case GL_FLOAT:
		return 4;
	case GL_SHORT:
	case GL_UNSIGNED_SHORT:
		return 2;
	case GL_UNSIGNED_BYTE:
		return 1;
	default:
		return 0;
	}
}

static const void *pgl_array_element(const void *ptr, GLsizei stride,
				     int index, int element_size)
{
	size_t step = stride > 0 ? (size_t)stride : (size_t)element_size;

	return (const uint8_t *)ptr + step * (size_t)index;
}

static void pgl_read_float(const void *p, GLenum type, int index,
			   GLfloat *out, int components)
{
	int i;

	switch (type) {
	case GL_FLOAT:
		for (i = 0; i < components; i++)
			out[i] = ((const GLfloat *)p)[i];
		break;
	case GL_UNSIGNED_BYTE:
		for (i = 0; i < components; i++) {
			const uint8_t *b = (const uint8_t *)p;

			out[i] = b[i] / 255.0f;
		}
		break;
	case GL_SHORT:
		for (i = 0; i < components; i++) {
			const int16_t *s = (const int16_t *)p;

			out[i] = s[i] / 32767.0f;
		}
		break;
	default:
		for (i = 0; i < components; i++)
			out[i] = 0.0f;
		break;
	}
	(void)index;
}

static void pgl_array_vertex(int index, struct pgl_vertex *v)
{
	GLfloat tmp[4];
	const void *p;
	int i;

	/* position */
	p = pgl_array_element(pgl.vertex_ptr, pgl.vertex_stride, index,
				  pgl.vertex_size * pgl_type_size(pgl.vertex_type));
	{
		const GLfloat *f = p;
		GLfloat x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;

		(void)tmp;
		switch (pgl.vertex_type) {
		case GL_FLOAT:
			x = f[0];
			y = f[1];
			z = pgl.vertex_size > 2 ? f[2] : 0.0f;
			w = pgl.vertex_size > 3 ? f[3] : 1.0f;
			break;
		case GL_SHORT:
			x = ((const int16_t *)p)[0];
			y = ((const int16_t *)p)[1];
			z = pgl.vertex_size > 2 ? ((const int16_t *)p)[2] : 0.0f;
			w = 1.0f;
			break;
		default:
			break;
		}
		v->pos[0] = x;
		v->pos[1] = y;
		v->pos[2] = z;
		v->pos[3] = w;
	}

	/* normal */
	if (pgl.normal_array) {
		p = pgl_array_element(pgl.normal_ptr, pgl.normal_stride, index,
				  3 * pgl_type_size(pgl.normal_type));
		switch (pgl.normal_type) {
		case GL_FLOAT:
			for (i = 0; i < 3; i++)
				v->normal[i] = ((const GLfloat *)p)[i];
			break;
		case GL_SHORT:
			for (i = 0; i < 3; i++)
				v->normal[i] = ((const int16_t *)p)[i] / 32767.0f;
			break;
		default:
			for (i = 0; i < 3; i++)
				v->normal[i] = pgl.cur_normal[i];
			break;
		}
	} else {
		for (i = 0; i < 3; i++)
			v->normal[i] = pgl.cur_normal[i];
	}

	/* colour */
	if (pgl.color_array) {
		p = pgl_array_element(pgl.color_ptr, pgl.color_stride, index,
				  pgl.color_size * pgl_type_size(pgl.color_type));
		pgl_read_float(p, pgl.color_type, index, v->color,
			       pgl.color_size);
		if (pgl.color_size < 4)
			v->color[3] = 1.0f;
	} else {
		for (i = 0; i < 4; i++)
			v->color[i] = pgl.cur_color[i];
	}

	/* texture coordinate */
	if (pgl.texcoord_array) {
		p = pgl_array_element(pgl.texcoord_ptr, pgl.texcoord_stride,
				      index, pgl.texcoord_size *
				      pgl_type_size(pgl.texcoord_type));
		if (pgl.texcoord_type == GL_FLOAT) {
			v->tex[0] = ((const GLfloat *)p)[0];
			v->tex[1] = ((const GLfloat *)p)[1];
		} else {
			v->tex[0] = 0.0f;
			v->tex[1] = 0.0f;
		}
	} else {
		v->tex[0] = pgl.cur_tex[0];
		v->tex[1] = pgl.cur_tex[1];
	}
}

void glEnableClientState(GLenum cap)
{
	switch (cap) {
	case GL_VERTEX_ARRAY:
		pgl.vertex_array = 1;
		break;
	case GL_NORMAL_ARRAY:
		pgl.normal_array = 1;
		break;
	case GL_COLOR_ARRAY:
		pgl.color_array = 1;
		break;
	case GL_TEXTURE_COORD_ARRAY:
		pgl.texcoord_array = 1;
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glDisableClientState(GLenum cap)
{
	switch (cap) {
	case GL_VERTEX_ARRAY:
		pgl.vertex_array = 0;
		break;
	case GL_NORMAL_ARRAY:
		pgl.normal_array = 0;
		break;
	case GL_COLOR_ARRAY:
		pgl.color_array = 0;
		break;
	case GL_TEXTURE_COORD_ARRAY:
		pgl.texcoord_array = 0;
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
	struct pgl_vertex v;
	int i;

	if (!pgl.vertex_array || !pgl.vertex_ptr) {
		pgl.error = GL_INVALID_OPERATION;
		return;
	}

	glBegin(mode);
	for (i = 0; i < count; i++) {
		pgl_array_vertex(first + i, &v);
		pgl_vertex_input(&v);
	}
	glEnd();
}

void glDrawElements(GLenum mode, GLsizei count, GLenum type,
		    const GLvoid *indices)
{
	struct pgl_vertex v;
	int i;

	if (!pgl.vertex_array || !pgl.vertex_ptr) {
		pgl.error = GL_INVALID_OPERATION;
		return;
	}

	glBegin(mode);
	for (i = 0; i < count; i++) {
		int index;

		switch (type) {
		case GL_UNSIGNED_BYTE:
			index = ((const uint8_t *)indices)[i];
			break;
		case GL_UNSIGNED_SHORT:
			index = ((const uint16_t *)indices)[i];
			break;
		case GL_UNSIGNED_INT:
			index = (int)((const uint32_t *)indices)[i];
			break;
		default:
			pgl.error = GL_INVALID_ENUM;
			glEnd();
			return;
		}
		pgl_array_vertex(index, &v);
		pgl_vertex_input(&v);
	}
	glEnd();
}

void pglDrawIndexedArrays(GLenum primType, int numIndices,
			  const unsigned char *indices, int numVertices)
{
	(void)numVertices;
	glDrawElements(primType, numIndices, GL_UNSIGNED_BYTE, indices);
}

/* The immediate/geometry split of ps2gl maps onto one path here. */
void pglBeginImmediateGeometry(void) { }
void pglEndImmediateGeometry(void) { }
void pglRenderImmediateGeometry(void) { }
void pglFinishRenderingImmediateGeometry(int forceImmediateStop)
{
	(void)forceImmediateStop;
}
void pglBeginGeometry(void) { }
void pglEndGeometry(void) { }
void pglRenderGeometry(void) { }
void pglFinishRenderingGeometry(int forceImmediateStop)
{
	(void)forceImmediateStop;
}
