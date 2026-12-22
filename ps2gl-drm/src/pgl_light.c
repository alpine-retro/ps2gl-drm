// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Per-vertex lighting on the EE.
 *
 * The ps2sdk backend delegates this to the VU1 microprograms.  With the DRM
 * UAPI there is no VIF1 path yet, so the same fixed-function equation is
 * evaluated here: ambient plus Blinn-Phong diffuse and specular, with the
 * OpenGL attenuation model.
 */

#include <stdint.h>

#include "pgl_internal.h"

float pgl_sqrtf(float x);
float pgl_powf(float x, float y);

static void pgl_normalize3(GLfloat *n)
{
	GLfloat len = pgl_sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);

	if (len > 1.0e-12f) {
		n[0] /= len;
		n[1] /= len;
		n[2] /= len;
	}
}

static void pgl_material_color(GLfloat *ambient, GLfloat *diffuse)
{
	int i;

	for (i = 0; i < 4; i++) {
		ambient[i] = pgl.mat_ambient[i];
		diffuse[i] = pgl.mat_diffuse[i];
	}

	if (!pgl.color_material)
		return;

	switch (pgl.color_material_mode) {
	case GL_AMBIENT:
		for (i = 0; i < 4; i++)
			ambient[i] = pgl.cur_color[i];
		break;
	case GL_DIFFUSE:
		for (i = 0; i < 4; i++)
			diffuse[i] = pgl.cur_color[i];
		break;
	case GL_AMBIENT_AND_DIFFUSE:
	default:
		for (i = 0; i < 4; i++) {
			ambient[i] = pgl.cur_color[i];
			diffuse[i] = pgl.cur_color[i];
		}
		break;
	}
}

void pgl_light_vertex(const struct pgl_vertex *v, const GLfloat *mv,
		      GLfloat *color_out)
{
	GLfloat eye[4];
	GLfloat normal[3];
	GLfloat nmat[16];
	GLfloat mat_ambient[4], mat_diffuse[4];
	GLfloat amb[4], dif[4], spec[4];
	GLfloat view[3];
	GLfloat emission[4];
	int i;

	pgl_matrix_transform(eye, mv, v->pos);
	pgl_matrix_inverse_transpose3(nmat, mv);
	pgl_matvec3(normal, nmat, v->normal);
	pgl_normalize3(normal);

	view[0] = -eye[0];
	view[1] = -eye[1];
	view[2] = -eye[2];
	pgl_normalize3(view);

	pgl_material_color(mat_ambient, mat_diffuse);

	/* Emission and the ambient term. */
	for (i = 0; i < 4; i++) {
		emission[i] = pgl.mat_emission[i];
		amb[i] = pgl.lm_ambient[i];
	}
	for (i = 0; i < PGL_MAX_LIGHTS; i++)
		if (pgl.lights[i].enabled)
			for (int c = 0; c < 4; c++)
				amb[c] += pgl.lights[i].ambient[c];

	for (i = 0; i < 4; i++) {
		amb[i] = emission[i] + mat_ambient[i] * amb[i];
		dif[i] = 0.0f;
		spec[i] = 0.0f;
	}

	for (i = 0; i < PGL_MAX_LIGHTS; i++) {
		const struct pgl_light *light = &pgl.lights[i];
		GLfloat lpos[4];
		GLfloat ldir[3];
		GLfloat dist = 1.0f;
		GLfloat atten = 1.0f;
		GLfloat ndl, ndh;

		if (!light->enabled)
			continue;

		pgl_matrix_transform(lpos, mv, light->position);

		if (light->position[3] == 0.0f) {
			ldir[0] = -lpos[0];
			ldir[1] = -lpos[1];
			ldir[2] = -lpos[2];
		} else {
			ldir[0] = lpos[0] - eye[0];
			ldir[1] = lpos[1] - eye[1];
			ldir[2] = lpos[2] - eye[2];
			dist = pgl_sqrtf(ldir[0] * ldir[0] + ldir[1] * ldir[1] +
					 ldir[2] * ldir[2]);
			if (dist > 1.0e-8f) {
				GLfloat d = light->kc + light->kl * dist +
					    light->kq * dist * dist;

				if (d > 1.0e-8f)
					atten = 1.0f / d;
			}
		}
		pgl_normalize3(ldir);

		ndl = normal[0] * ldir[0] + normal[1] * ldir[1] +
		      normal[2] * ldir[2];
		if (ndl < 0.0f)
			ndl = 0.0f;

		for (int c = 0; c < 4; c++)
			dif[c] += mat_diffuse[c] * light->diffuse[c] * ndl *
				  atten;

		if (pgl.mat_shininess > 0.0f) {
			GLfloat h[3];

			h[0] = ldir[0] + view[0];
			h[1] = ldir[1] + view[1];
			h[2] = ldir[2] + view[2];
			pgl_normalize3(h);
			ndh = normal[0] * h[0] + normal[1] * h[1] +
			      normal[2] * h[2];
			if (ndh < 0.0f)
				ndh = 0.0f;
			ndh = pgl_powf(ndh, pgl.mat_shininess);
			for (int c = 0; c < 4; c++)
				spec[c] += pgl.mat_specular[c] *
					   light->specular[c] * ndh * atten;
		}
	}

	for (i = 0; i < 4; i++)
		color_out[i] = pgl_clampf(amb[i] + dif[i] + spec[i], 0.0f, 1.0f);
}
