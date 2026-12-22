// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * GIF packet construction: packed A+D registers, REGLIST vertex streams and
 * image-mode transfers.
 *
 * A tag stores NLOOP in bits 0..14, EOP in bit 15, FLG in bits 58..59 and
 * NREG in bits 60..63 of its low doubleword; the register descriptors live in
 * the low nibbles of the high doubleword (REG0 first).
 */

#include <stdint.h>
#include <stddef.h>

#include "ps2gl_drm/gs.h"
#include "ps2gl_drm/ps2_platform.h"

#define GS_TAG_BYTES		16
#define GS_AD_BYTES		16
#define GS_IMAGE_BYTES		16

static uint64_t gs_tag_low(unsigned int nloop, unsigned int eop,
			   unsigned int flg, unsigned int nreg)
{
	return (uint64_t)(nloop & GS_TAG_NLOOP_MAX) |
	       ((uint64_t)(eop ? 1 : 0) << 15) |
	       ((uint64_t)(flg & 3) << 58) |
	       ((uint64_t)(nreg & 0xf) << 60);
}

static uint64_t gs_tag_regs(unsigned int nreg, const unsigned int *reg)
{
	uint64_t high = 0;
	unsigned int i;

	for (i = 0; i < nreg; i++)
		high |= (uint64_t)(reg[i] & 0xf) << (4 * i);
	return high;
}

static uint64_t *gs_reserve(struct gs_cmd *cmd, size_t qwords)
{
	uint64_t *p;

	if (cmd->used + qwords > cmd->capacity) {
		cmd->overflow = 1;
		return NULL;
	}
	p = &cmd->qwords[cmd->used * 2];
	cmd->used += qwords;
	return p;
}

void gs_cmd_init(struct gs_cmd *cmd, void *buffer, size_t bytes)
{
	ps2_memset(cmd, 0, sizeof(*cmd));
	cmd->qwords = buffer;
	cmd->capacity = bytes / GS_TAG_BYTES;
}

void gs_cmd_reset(struct gs_cmd *cmd)
{
	cmd->used = 0;
	cmd->resource_count = 0;
	cmd->packed_open = 0;
	cmd->batch_open = 0;
	cmd->overflow = 0;
}

size_t gs_cmd_used(const struct gs_cmd *cmd)
{
	return cmd->used;
}

int gs_cmd_space(const struct gs_cmd *cmd, size_t qwords)
{
	return cmd->used + qwords <= cmd->capacity;
}

int gs_use_resource(struct gs_cmd *cmd, uint32_t handle)
{
	unsigned int i;

	for (i = 0; i < cmd->resource_count; i++)
		if (cmd->resources[i] == handle)
			return (int)i;

	if (cmd->resource_count >= GS_MAX_RESOURCES)
		return -1;

	cmd->resources[cmd->resource_count] = handle;
	return (int)cmd->resource_count++;
}

void gs_packed_begin(struct gs_cmd *cmd)
{
	uint64_t *tag;

	if (cmd->packed_open)
		return;

	tag = gs_reserve(cmd, 1);
	if (!tag)
		return;

	tag[0] = gs_tag_low(0, 0, 0, 1);
	tag[1] = gs_tag_regs(1, (unsigned int[]){ 0xe });
	cmd->packed_tag = cmd->used - 1;
	cmd->packed_nloop = 0;
	cmd->packed_open = 1;
}

void gs_ad(struct gs_cmd *cmd, unsigned int reg, uint64_t value)
{
	uint64_t *ad;

	if (!cmd->packed_open)
		gs_packed_begin(cmd);
	if (!cmd->packed_open)
		return;

	ad = gs_reserve(cmd, 1);
	if (!ad)
		return;

	ad[0] = value;
	ad[1] = (uint64_t)(reg & 0xff);
	cmd->packed_nloop++;
}

void gs_packed_end(struct gs_cmd *cmd, int eop)
{
	uint64_t *tag;

	if (!cmd->packed_open)
		return;

	tag = &cmd->qwords[cmd->packed_tag * 2];
	tag[0] = gs_tag_low(cmd->packed_nloop, eop, 0, 1);
	cmd->packed_open = 0;
}

void gs_image(struct gs_cmd *cmd, const void *data, size_t bytes, int eop)
{
	const uint8_t *src = data;

	if (cmd->packed_open)
		gs_packed_end(cmd, 0);

	while (bytes) {
		size_t total = bytes / GS_IMAGE_BYTES;
		unsigned int nloop = (unsigned int)total;
		uint64_t *p;

		if (nloop > GS_TAG_NLOOP_MAX)
			nloop = GS_TAG_NLOOP_MAX;

		p = gs_reserve(cmd, 1 + (size_t)nloop);
		if (!p)
			return;

		p[0] = gs_tag_low(nloop, eop && (nloop == total), 2, 0);
		p[1] = 0;
		ps2_memcpy(p + 2, src, (size_t)nloop * GS_IMAGE_BYTES);
		src += (size_t)nloop * GS_IMAGE_BYTES;
		bytes -= (size_t)nloop * GS_IMAGE_BYTES;
	}
}

void gs_prim_begin(struct gs_cmd *cmd, uint32_t prim, int textured)
{
	uint64_t *tag;
	unsigned int regs[4];

	if (cmd->batch_open)
		gs_prim_end(cmd);
	if (cmd->packed_open) {
		gs_ad(cmd, gs_addr_prim, prim);
		gs_packed_end(cmd, 0);
	} else {
		gs_packed_begin(cmd);
		gs_ad(cmd, gs_addr_prim, prim);
		gs_packed_end(cmd, 0);
	}

	/*
	 * Three registers per vertex, not four: gs_packet_qwords() computes
	 * nloop * (nreg + 1) / 2, which only equals nloop * ceil(nreg / 2)
	 * for odd nreg.  With nreg = 4 the driver would skip two extra
	 * quadwords per batch and misparse the following packets.
	 */
	regs[0] = gs_addr_rgbaq;
	regs[1] = textured ? gs_addr_uv : gs_addr_xyz2;
	regs[2] = textured ? gs_addr_xyz2 : 0x0e;

	tag = gs_reserve(cmd, 1);
	if (!tag)
		return;

	tag[0] = gs_tag_low(0, 0, 1, 3);
	tag[1] = gs_tag_regs(3, regs);
	cmd->batch_tag = cmd->used - 1;
	cmd->batch_nloop = 0;
	cmd->batch_prim = prim;
	cmd->batch_textured = textured;
	cmd->batch_open = 1;
}

static uint64_t gs_pack_rgbaq(const struct gs_vertex *v)
{
	return (uint64_t)v->r | ((uint64_t)v->g << 8) |
	       ((uint64_t)v->b << 16) | ((uint64_t)v->a << 24);
}

static uint64_t gs_pack_uv(const struct gs_vertex *v)
{
	return (uint64_t)(v->u & 0x3fff) | ((uint64_t)(v->v & 0x3fff) << 16);
}

static uint64_t gs_pack_xyz2(const struct gs_vertex *v)
{
	uint64_t x = (uint16_t)v->x;
	uint64_t y = (uint16_t)v->y;

	return x | (y << 16) | ((uint64_t)v->z << 32);
}

void gs_prim_vertex(struct gs_cmd *cmd, const struct gs_vertex *v,
		    int textured)
{
	uint64_t *q;
	uint64_t rgbaq = gs_pack_rgbaq(v);
	uint64_t uv = gs_pack_uv(v);
	uint64_t xyz2 = gs_pack_xyz2(v);

	if (!cmd->batch_open)
		return;
	if (cmd->batch_nloop >= GS_TAG_NLOOP_MAX)
		return;

	q = gs_reserve(cmd, 2);
	if (!q)
		return;

	textured = cmd->batch_textured;
	q[0] = rgbaq;
	q[1] = textured ? uv : xyz2;
	q[2] = textured ? xyz2 : 0;
	q[3] = 0;
	cmd->batch_nloop++;
}

void gs_prim_end(struct gs_cmd *cmd)
{
	uint64_t *tag;

	if (!cmd->batch_open)
		return;

	tag = &cmd->qwords[cmd->batch_tag * 2];
	tag[0] = gs_tag_low(cmd->batch_nloop, 1, 1, 3);
	cmd->batch_open = 0;
}
