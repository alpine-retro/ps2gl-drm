// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * libgs - GS command stream builder for the DRM submission model
 *
 * Everything here writes validated GIF packets into a mapped command buffer
 * owned by the client.  The only addresses a client may put into packets are
 * resource slot markers (0x2000 for TBP/SBP/DBP, 0x1000 for CBP); the driver
 * patches in the VRAM block address at submission time.
 */

#ifndef _LIBGS_GS_H
#define _LIBGS_GS_H

#include <stdint.h>
#include <stddef.h>

#include <asm/gs.h>
#include <asm/gif.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GS_MAX_RESOURCES	32
#define GS_TAG_NLOOP_MAX	0x7fff

/* PRIM primitive types (enum gs_prim_type as a plain value) */
#define GS_PRIM_POINT		0
#define GS_PRIM_LINE		1
#define GS_PRIM_LINESTRIP	2
#define GS_PRIM_TRIANGLE	3
#define GS_PRIM_TRIANGLESTRIP	4
#define GS_PRIM_TRIANGLEFAN	5
#define GS_PRIM_SPRITE		6

/* TEST.ZTST */
#define GS_ZTST_NEVER		0
#define GS_ZTST_ALWAYS		1
#define GS_ZTST_GE		2
#define GS_ZTST_GT		3

/* TEX0 markers understood by the kernel validator */
#define GS_MARK_TBP		0x2000
#define GS_MARK_CBP		0x1000

struct gs_cmd {
	uint64_t *qwords;	/* 128-bit units, two u64 each */
	size_t capacity;
	size_t used;

	/* resource slot table for this submission */
	uint32_t resources[GS_MAX_RESOURCES];
	unsigned int resource_count;

	/* open packed A+D tag */
	size_t packed_tag;
	unsigned int packed_nloop;
	int packed_open;

	/* open REGLIST vertex tag */
	size_t batch_tag;
	unsigned int batch_nloop;
	int batch_open;
	int batch_textured;
	uint32_t batch_prim;

	int overflow;
};

struct gs_vertex {
	int16_t x, y;		/* window coordinates * 16 */
	uint32_t z;
	uint16_t u, v;		/* texel coordinates * 16 */
	uint8_t r, g, b, a;
};

struct gs_state {
	uint64_t prim;
	uint64_t test;
	uint64_t alpha;
	uint64_t tex0;
	uint64_t tex1;
	uint64_t clamp;
	uint64_t texa;
	uint64_t xyoffset;
	uint64_t scissor;
	uint64_t dthe;
	uint64_t colclamp;
	unsigned int dirty;
};

enum {
	GS_DIRTY_TEST		= 1 << 0,
	GS_DIRTY_ALPHA		= 1 << 1,
	GS_DIRTY_TEX0		= 1 << 2,
	GS_DIRTY_TEX1		= 1 << 3,
	GS_DIRTY_CLAMP		= 1 << 4,
	GS_DIRTY_TEXA		= 1 << 5,
	GS_DIRTY_XYOFFSET	= 1 << 6,
	GS_DIRTY_SCISSOR	= 1 << 7,
	GS_DIRTY_DTHE		= 1 << 8,
	GS_DIRTY_COLCLAMP	= 1 << 9,
	GS_DIRTY_ALL		= 0x3ff,
};

/* ---------------- command buffer ---------------- */

void gs_cmd_init(struct gs_cmd *cmd, void *buffer, size_t bytes);
void gs_cmd_reset(struct gs_cmd *cmd);
size_t gs_cmd_used(const struct gs_cmd *cmd);
int gs_cmd_space(const struct gs_cmd *cmd, size_t qwords);

/* Resource slot for a GEM handle; -1 when the table is full. */
int gs_use_resource(struct gs_cmd *cmd, uint32_t handle);

/* ---------------- packets ---------------- */

void gs_packed_begin(struct gs_cmd *cmd);
void gs_ad(struct gs_cmd *cmd, unsigned int reg, uint64_t value);
void gs_packed_end(struct gs_cmd *cmd, int eop);

/* Image-mode packet; @bytes must be a multiple of 16. */
void gs_image(struct gs_cmd *cmd, const void *data, size_t bytes, int eop);

/* ---------------- primitives ---------------- */

void gs_prim_begin(struct gs_cmd *cmd, uint32_t prim, int textured);
void gs_prim_vertex(struct gs_cmd *cmd, const struct gs_vertex *v,
		    int textured);
void gs_prim_end(struct gs_cmd *cmd);

/* ---------------- state ---------------- */

void gs_state_init(struct gs_state *state);
void gs_state_set(struct gs_state *state, unsigned int reg, uint64_t value);
void gs_state_invalidate(struct gs_state *state);
void gs_state_emit(struct gs_cmd *cmd, struct gs_state *state);

/* ---------------- transfers ---------------- */

struct gs_upload {
	unsigned int slot;	/* resource slot for DBP */
	unsigned int marker;	/* GS_MARK_TBP or GS_MARK_CBP */
	unsigned int dbw;	/* destination buffer width, 64-pixel units */
	unsigned int psm;
	unsigned int bpp;	/* bytes per pixel */
	unsigned int x, y;	/* destination offset */
	unsigned int width;	/* pixels per row */
	unsigned int rows_total;
	unsigned int rows_done;
	unsigned int src_pitch;	/* bytes between source rows */
	const uint8_t *src;
};

/**
 * Append one chunk of a host-to-local transfer.  Returns the number of rows
 * queued (>= 1) and advances @rows_done; a return of 0 means the command
 * buffer could not hold a single row and the caller must flush first.
 */
unsigned int gs_upload_chunk(struct gs_cmd *cmd, struct gs_upload *up,
			     unsigned int max_rows);

void gs_texture_flush(struct gs_cmd *cmd, struct gs_state *state);

#ifdef __cplusplus
}
#endif

#endif /* _LIBGS_GS_H */
