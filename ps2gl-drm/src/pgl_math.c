// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Scalar maths for the EE pipeline.  The freestanding build has no libm,
 * and the R5900 FPU only has single precision anyway, so approximations are
 * used where the exact libm rounding is irrelevant.
 */

#include <stdint.h>

#include "pgl_internal.h"

float pgl_sqrtf(float x)
{
	return __builtin_sqrtf(x);
}

float pgl_sinf(float x)
{
	const float pi = 3.14159265358979323846f;
	const float two_pi = 6.28318530717958647692f;
	float x2, r;

	/* Range reduce to [-pi, pi]. */
	x = x - two_pi * (float)(int)(x / two_pi);
	if (x > pi)
		x -= two_pi;
	else if (x < -pi)
		x += two_pi;

	x2 = x * x;
	r = 1.0f
	    - x2 / 6.0f
	    + x2 * x2 / 120.0f
	    - x2 * x2 * x2 / 5040.0f
	    + x2 * x2 * x2 * x2 / 362880.0f;
	/* sin(x) = x * (1 - x^2/3! + ...) */
	r = 1.0f - x2 / 6.0f + x2 * x2 / 120.0f -
	    x2 * x2 * x2 / 5040.0f + x2 * x2 * x2 * x2 / 362880.0f;
	return x * r;
}

float pgl_cosf(float x)
{
	return pgl_sinf(x + 1.57079632679489661923f);
}

float pgl_logf(float x)
{
	union {
		float f;
		uint32_t u;
	} v;
	float m, t, t2, sum;
	int e;

	if (x <= 0.0f)
		return -1.0e30f;

	v.f = x;
	e = (int)((v.u >> 23) & 0xff) - 127;
	v.u = (v.u & 0x007fffffu) | 0x3f800000u;	/* m in [1, 2) */
	m = v.f;

	if (m > 1.41421356f) {
		m *= 0.5f;
		e++;
	}

	t = (m - 1.0f) / (m + 1.0f);
	t2 = t * t;
	sum = t * (1.0f + t2 * (1.0f / 3.0f + t2 * (1.0f / 5.0f +
	      t2 * (1.0f / 7.0f + t2 * (1.0f / 9.0f)))));
	return 2.0f * sum + (float)e * 0.6931471805599453f;
}

float pgl_expf(float x)
{
	const float ln2 = 0.6931471805599453f;
	union {
		float f;
		uint32_t u;
	} v;
	float r, sum;
	int k;

	if (x > 88.0f)
		x = 88.0f;
	if (x < -88.0f)
		x = -88.0f;

	k = (int)(x / ln2 + (x >= 0.0f ? 0.5f : -0.5f));
	r = x - (float)k * ln2;

	sum = 1.0f + r * (1.0f + r * (0.5f + r * (1.0f / 6.0f +
	      r * (1.0f / 24.0f + r * (1.0f / 120.0f +
	      r * (1.0f / 720.0f))))));

	k += 127;
	if (k <= 0)
		return 0.0f;
	if (k >= 255)
		return 3.0e38f;
	v.u = (uint32_t)k << 23;
	return v.f * sum;
}

float pgl_powf(float x, float y)
{
	if (x <= 0.0f)
		return 0.0f;
	if (y == 0.0f)
		return 1.0f;
	return pgl_expf(y * pgl_logf(x));
}
