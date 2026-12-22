// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * ps2gl extensions that are not GL entry points.
 *
 * Custom renderers and custom primitive types belong to the VU1 renderer
 * architecture in ../src; the DRM backend has one EE pipeline, so these are
 * accepted as no-ops to keep portable startup code working.
 */

#include <stdint.h>

#include "pgl_internal.h"

void pglEnable(GLenum cap)
{
	glEnable(cap);
}

void pglDisable(GLenum cap)
{
	glDisable(cap);
}

void pglBeginRendererDefs(void)
{
}

void pglRegisterRenderer(void *renderer)
{
	(void)renderer;
}

void pglEndRendererDefs(void)
{
}

void pglRegisterCustomPrimType(GLenum primType, pglU64_t requirements,
			       pglU64_t rendererReqMask, int mergeContiguous)
{
	(void)primType;
	(void)requirements;
	(void)rendererReqMask;
	(void)mergeContiguous;
}

void pglEnableCustom(pglU64_t flag)
{
	(void)flag;
}

void pglDisableCustom(pglU64_t flag)
{
	(void)flag;
}
