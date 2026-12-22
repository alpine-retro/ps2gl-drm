// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Matrix stacks and GL matrix entry points.
 *
 * Matrices are column-major, exactly as OpenGL stores them, so they can be
 * handed to glLoadMatrixf unchanged and the transform is
 * out[i] = sum_j m[j*4+i] * v[j].
 */

#include <stdint.h>

#include "pgl_internal.h"

float pgl_sinf(float x);
float pgl_cosf(float x);

void pgl_matrix_identity(GLfloat *m)
{
	int i;

	for (i = 0; i < 16; i++)
		m[i] = 0.0f;
	m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void pgl_matrix_multiply(GLfloat *out, const GLfloat *a, const GLfloat *b)
{
	GLfloat r[16];
	int row, col, k;

	for (col = 0; col < 4; col++) {
		for (row = 0; row < 4; row++) {
			GLfloat s = 0.0f;

			for (k = 0; k < 4; k++)
				s += a[k * 4 + row] * b[col * 4 + k];
			r[col * 4 + row] = s;
		}
	}

	for (k = 0; k < 16; k++)
		out[k] = r[k];
}

void pgl_matrix_transform(GLfloat *out, const GLfloat *m, const GLfloat *v)
{
	GLfloat r[4];
	int row;

	for (row = 0; row < 4; row++)
		r[row] = m[row] * v[0] + m[4 + row] * v[1] +
			 m[8 + row] * v[2] + m[12 + row] * v[3];

	for (row = 0; row < 4; row++)
		out[row] = r[row];
}

void pgl_matvec3(GLfloat *out, const GLfloat *m, const GLfloat *v)
{
	int row;

	for (row = 0; row < 3; row++)
		out[row] = m[row] * v[0] + m[4 + row] * v[1] +
			   m[8 + row] * v[2];
}

/*
 * Inverse-transpose of the upper-left 3x3, needed to transform normals.
 * Falls back to the original matrix for singular modelviews.
 */
void pgl_matrix_inverse_transpose3(GLfloat *out, const GLfloat *m)
{
	GLfloat a = m[0], b = m[4], c = m[8];
	GLfloat d = m[1], e = m[5], f = m[9];
	GLfloat g = m[2], h = m[6], i = m[10];
	GLfloat co00 =  (e * i - f * h);
	GLfloat co01 = -(d * i - f * g);
	GLfloat co02 =  (d * h - e * g);
	GLfloat co10 = -(b * i - c * h);
	GLfloat co11 =  (a * i - c * g);
	GLfloat co12 = -(a * h - b * g);
	GLfloat co20 =  (b * f - c * e);
	GLfloat co21 = -(a * f - c * d);
	GLfloat co22 =  (a * e - b * d);
	GLfloat det = a * co00 + b * co01 + c * co02;

	if (det > -1.0e-12f && det < 1.0e-12f) {
		int k;

		for (k = 0; k < 16; k++)
			out[k] = m[k];
		return;
	}

	det = 1.0f / det;
	/* inverse = adjugate / det; transpose while writing = cofactor / det */
	out[0] = co00 * det; out[1] = co10 * det; out[2] = co20 * det;
	out[4] = co01 * det; out[5] = co11 * det; out[6] = co21 * det;
	out[8] = co02 * det; out[9] = co12 * det; out[10] = co22 * det;
	out[3] = out[7] = out[11] = 0.0f;
	out[12] = out[13] = out[14] = 0.0f;
	out[15] = 1.0f;
}

static struct pgl_matrix *pgl_matrix_current(void)
{
	return &pgl.matrices[pgl.matrix_mode];
}

void glMatrixMode(GLenum mode)
{
	switch (mode) {
	case GL_MODELVIEW:
		pgl.matrix_mode = PGL_MATRIX_MODELVIEW;
		break;
	case GL_PROJECTION:
		pgl.matrix_mode = PGL_MATRIX_PROJECTION;
		break;
	case GL_TEXTURE:
		pgl.matrix_mode = PGL_MATRIX_TEXTURE;
		break;
	default:
		pgl.error = GL_INVALID_ENUM;
		break;
	}
}

void glLoadIdentity(void)
{
	pgl_matrix_identity(pgl_matrix_current()->m[0]);
}

void glLoadMatrixf(const GLfloat *m)
{
	struct pgl_matrix *ms = pgl_matrix_current();
	int i;

	for (i = 0; i < 16; i++)
		ms->m[ms->depth][i] = m[i];
}

void glMultMatrixf(const GLfloat *m)
{
	struct pgl_matrix *ms = pgl_matrix_current();

	pgl_matrix_multiply(ms->m[ms->depth], ms->m[ms->depth], m);
}

void glPushMatrix(void)
{
	struct pgl_matrix *ms = pgl_matrix_current();
	int depth = ms->depth;

	if (depth + 1 >= PGL_MATRIX_DEPTH) {
		pgl.error = GL_STACK_OVERFLOW;
		return;
	}

	ms->depth++;
	for (int i = 0; i < 16; i++)
		ms->m[ms->depth][i] = ms->m[depth][i];
}

void glPopMatrix(void)
{
	struct pgl_matrix *ms = pgl_matrix_current();

	if (ms->depth <= 0) {
		pgl.error = GL_STACK_UNDERFLOW;
		return;
	}
	ms->depth--;
}

void glTranslatef(GLfloat x, GLfloat y, GLfloat z)
{
	GLfloat t[16];

	pgl_matrix_identity(t);
	t[12] = x;
	t[13] = y;
	t[14] = z;
	glMultMatrixf(t);
}

void glScalef(GLfloat x, GLfloat y, GLfloat z)
{
	GLfloat t[16];

	pgl_matrix_identity(t);
	t[0] = x;
	t[5] = y;
	t[10] = z;
	glMultMatrixf(t);
}

void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
	const GLfloat deg = 3.14159265358979323846f / 180.0f;
	GLfloat r[16];
	GLfloat len, c, s, xx, yy, zz, xy, xz, yz;

	len = pgl_sqrtf(x * x + y * y + z * z);
	if (len < 1.0e-8f)
		return;

	x /= len;
	y /= len;
	z /= len;
	c = pgl_cosf(angle * deg);
	s = pgl_sinf(angle * deg);
	xx = x * x;
	yy = y * y;
	zz = z * z;
	xy = x * y;
	xz = x * z;
	yz = y * z;

	pgl_matrix_identity(r);
	r[0] = xx + (1.0f - xx) * c;
	r[1] = xy * (1.0f - c) + z * s;
	r[2] = xz * (1.0f - c) - y * s;
	r[4] = xy * (1.0f - c) - z * s;
	r[5] = yy + (1.0f - yy) * c;
	r[6] = yz * (1.0f - c) + x * s;
	r[8] = xz * (1.0f - c) + y * s;
	r[9] = yz * (1.0f - c) - x * s;
	r[10] = zz + (1.0f - zz) * c;

	glMultMatrixf(r);
}

void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top,
	     GLdouble z_near, GLdouble z_far)
{
	GLfloat m[16];

	pgl_matrix_identity(m);
	m[0] = (GLfloat)(2.0f / (right - left));
	m[5] = (GLfloat)(2.0f / (top - bottom));
	m[10] = (GLfloat)(-2.0f / (z_far - z_near));
	m[12] = (GLfloat)(-(right + left) / (right - left));
	m[13] = (GLfloat)(-(top + bottom) / (top - bottom));
	m[14] = (GLfloat)(-(z_far + z_near) / (z_far - z_near));
	glMultMatrixf(m);
}

void glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top,
	       GLdouble z_near, GLdouble z_far)
{
	GLfloat m[16];

	pgl_matrix_identity(m);
	m[0] = (GLfloat)((2.0f * z_near) / (right - left));
	m[5] = (GLfloat)((2.0f * z_near) / (top - bottom));
	m[8] = (GLfloat)((right + left) / (right - left));
	m[9] = (GLfloat)((top + bottom) / (top - bottom));
	m[10] = (GLfloat)(-(z_far + z_near) / (z_far - z_near));
	m[11] = -1.0f;
	m[14] = (GLfloat)(-(2.0f * z_far * z_near) / (z_far - z_near));
	m[15] = 0.0f;
	glMultMatrixf(m);
}
