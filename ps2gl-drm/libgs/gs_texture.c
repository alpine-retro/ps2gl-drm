// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host-to-local transfers.
 *
 * A transfer is activated by TRXDIR and must then be fed exactly
 * RRW*RRH*bpp bytes of image data before the next TRXDIR or the end of the
 * submission.  The chunks are therefore sized by both the command buffer and
 * the caller's row budget, never by a fixed packet size.
 */

#include <stdint.h>

#include "ps2gl_drm/gs.h"
#include "ps2gl_drm/ps2_platform.h"

static uint64_t gs_pack_bitbltbuf(unsigned int dbp, unsigned int dbw,
				  unsigned int dpsm, unsigned int sbp,
				  unsigned int sbw, unsigned int spsm)
{
	union {
		struct gs_bitbltbuf b;
		uint64_t u;
	} r;

	ps2_memset(&r, 0, sizeof(r));
	r.b.dbp = dbp;
	r.b.dbw = dbw;
	r.b.dpsm = dpsm;
	r.b.sbp = sbp;
	r.b.sbw = sbw;
	r.b.spsm = spsm;
	return r.u;
}

static uint64_t gs_pack_trxpos(unsigned int dir, unsigned int dsax,
			       unsigned int dsay, unsigned int ssax,
			       unsigned int ssay)
{
	union {
		struct gs_trxpos p;
		uint64_t u;
	} r;

	ps2_memset(&r, 0, sizeof(r));
	r.p.dir = dir;
	r.p.dsax = dsax;
	r.p.dsay = dsay;
	r.p.ssax = ssax;
	r.p.ssay = ssay;
	return r.u;
}

static uint64_t gs_pack_trxreg(unsigned int rrw, unsigned int rrh)
{
	union {
		struct gs_trxreg v;
		uint64_t u;
	} r;

	ps2_memset(&r, 0, sizeof(r));
	r.v.rrw = rrw;
	r.v.rrh = rrh;
	return r.u;
}

static uint64_t gs_pack_trxdir(unsigned int xdir)
{
	union {
		struct gs_trxdir d;
		uint64_t u;
	} r;

	ps2_memset(&r, 0, sizeof(r));
	r.d.xdir = xdir;
	return r.u;
}

/*
 * Image packet covering @rows rows of @row_bytes bytes.  Rows are copied one
 * at a time so that a source with padding needs no scratch buffer.
 */
static void gs_image_rows(struct gs_cmd *cmd, const uint8_t *src,
			  unsigned int row_bytes, unsigned int rows,
			  unsigned int pitch, int eop)
{
	unsigned int rows_left = rows;
	unsigned int r = 0;

	while (rows_left) {
		unsigned int rows_tag = rows_left;
		size_t qwords;
		uint64_t *tag;

		if ((size_t)rows_tag * row_bytes / 16 > GS_TAG_NLOOP_MAX)
			rows_tag = (unsigned int)(GS_TAG_NLOOP_MAX * 16 /
						  row_bytes);

		qwords = 1 + (size_t)rows_tag * row_bytes / 16;
		tag = cmd->qwords + cmd->used * 2;
		if (!gs_cmd_space(cmd, qwords)) {
			cmd->overflow = 1;
			return;
		}

		cmd->used += qwords;
		tag[0] = (uint64_t)(rows_tag * row_bytes / 16) |
			 ((uint64_t)(eop && rows_left == rows_tag) << 15) |
			 ((uint64_t)2 << 58);
		tag[1] = 0;

		for (unsigned int i = 0; i < rows_tag; i++)
			ps2_memcpy(tag + 2 + (size_t)i * (row_bytes / 16),
				   src + (size_t)(r + i) * pitch, row_bytes);

		r += rows_tag;
		rows_left -= rows_tag;
	}
}

unsigned int gs_upload_chunk(struct gs_cmd *cmd, struct gs_upload *up,
			     unsigned int max_rows)
{
	unsigned int row_bytes = up->width * up->bpp;
	unsigned int rows_left = up->rows_total - up->rows_done;
	unsigned int rows;
	unsigned int max_fit;
	uint64_t *tag;

	if (!rows_left || !row_bytes || (row_bytes & 15))
		return 0;

	if (cmd->packed_open)
		gs_packed_end(cmd, 0);
	if (cmd->batch_open)
		gs_prim_end(cmd);

	/* 4 A+D pairs plus the packed tag itself. */
	if (!gs_cmd_space(cmd, 5))
		return 0;

	rows = rows_left;
	if (rows > max_rows)
		rows = max_rows;

	max_fit = (unsigned int)(((cmd->capacity - cmd->used - 5) * 16) /
				 row_bytes);
	if (!max_fit)
		return 0;
	if (rows > max_fit)
		rows = max_fit;

	tag = cmd->qwords + cmd->used * 2;
	(void)tag;

	/* Slot zero is a valid resource index: keep the marker bit. */
	gs_ad(cmd, gs_addr_bitbltbuf,
	      gs_pack_bitbltbuf(up->marker | up->slot,
				up->dbw, up->psm, 0, up->dbw, up->psm));
	gs_ad(cmd, gs_addr_trxpos, gs_pack_trxpos(gs_trxpos_dir_ul_lr,
						  up->x, up->y, 0, 0));
	gs_ad(cmd, gs_addr_trxreg, gs_pack_trxreg(up->width, rows));
	gs_ad(cmd, gs_addr_trxdir, gs_pack_trxdir(gs_trxdir_host_to_local));
	gs_packed_end(cmd, 0);

	gs_image_rows(cmd, up->src + (size_t)up->rows_done * up->src_pitch,
		      row_bytes, rows, up->src_pitch, 1);

	up->rows_done += rows;
	return rows;
}
