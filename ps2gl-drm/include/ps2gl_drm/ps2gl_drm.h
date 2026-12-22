// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * ps2gl-drm extension API.
 *
 * Everything reachable through GL/gl.h and GL/ps2gl.h keeps ps2gl's
 * signatures; these helpers expose the DRM backend's own notion of the
 * drawable, which a full-screen client needs before it creates areas.
 */

#ifndef _PS2GL_DRM_H
#define _PS2GL_DRM_H

#include <stdint.h>

#include "ps2gl_drm/ps2_drm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Scanout geometry reported by the driver (640x448 on a stock GS). */
int pglGetDrawableWidth(void);
int pglGetDrawableHeight(void);

/* Byte offset of a drawable/area in GS local memory. */
unsigned int pglGetVramOffset(int area);

/* Total and free GS local memory, in bytes. */
unsigned int pglGetVramSize(void);
unsigned int pglGetVramFree(void);

/* Sequence number of the most recent submission. */
unsigned int pglGetSequence(void);

/* Text of the last failed DRM operation, for bring-up diagnostics. */
int pglDebugBadReg(unsigned int *where);
int pglFillPixels(int x, int y, int width, int height, uint32_t color);
int pglReadbackPixels(int x, int y, int width, int height, uint32_t *dst);
const char *pglGetDrmError(void);

#ifdef __cplusplus
}
#endif

#endif /* _PS2GL_DRM_H */
