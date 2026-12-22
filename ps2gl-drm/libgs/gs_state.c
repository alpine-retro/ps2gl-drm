// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * GS state shadowing.  Every submission must carry a self-contained state
 * block, because the driver replays a fresh FRAME/ZBUF environment per submit
 * and does not preserve client state across ioctls.
 */

#include <stdint.h>

#include "ps2gl_drm/gs.h"
#include "ps2gl_drm/ps2_platform.h"

#define GS_ADDR_COLCLAMP	0x46

void gs_state_init(struct gs_state *state)
{
	ps2_memset(state, 0, sizeof(*state));
	state->dirty = GS_DIRTY_ALL;
}

void gs_state_set(struct gs_state *state, unsigned int reg, uint64_t value)
{
	switch (reg) {
	case gs_addr_prim:
		state->prim = value;
		break;
	case gs_addr_test_1:
		state->test = value;
		state->dirty |= GS_DIRTY_TEST;
		break;
	case gs_addr_alpha_1:
		state->alpha = value;
		state->dirty |= GS_DIRTY_ALPHA;
		break;
	case gs_addr_tex0_1:
		state->tex0 = value;
		state->dirty |= GS_DIRTY_TEX0;
		break;
	case gs_addr_tex1_1:
		state->tex1 = value;
		state->dirty |= GS_DIRTY_TEX1;
		break;
	case gs_addr_clamp_1:
		state->clamp = value;
		state->dirty |= GS_DIRTY_CLAMP;
		break;
	case gs_addr_texa:
		state->texa = value;
		state->dirty |= GS_DIRTY_TEXA;
		break;
	case gs_addr_xyoffset_1:
		state->xyoffset = value;
		state->dirty |= GS_DIRTY_XYOFFSET;
		break;
	case gs_addr_scissor_1:
		state->scissor = value;
		state->dirty |= GS_DIRTY_SCISSOR;
		break;
	case gs_addr_dthe:
		state->dthe = value;
		state->dirty |= GS_DIRTY_DTHE;
		break;
	case GS_ADDR_COLCLAMP:
		state->colclamp = value;
		state->dirty |= GS_DIRTY_COLCLAMP;
		break;
	default:
		break;
	}
}

void gs_state_invalidate(struct gs_state *state)
{
	state->dirty = GS_DIRTY_ALL;
}

void gs_state_emit(struct gs_cmd *cmd, struct gs_state *state)
{
	unsigned int dirty = state->dirty;

	if (!dirty)
		return;

	/* AC=1: PRIM carries the primitive attributes, not PRMODE. */
	gs_ad(cmd, gs_addr_prmodecont, 1);

	if (dirty & GS_DIRTY_XYOFFSET)
		gs_ad(cmd, gs_addr_xyoffset_1, state->xyoffset);
	if (dirty & GS_DIRTY_SCISSOR)
		gs_ad(cmd, gs_addr_scissor_1, state->scissor);
	if (dirty & GS_DIRTY_TEX1)
		gs_ad(cmd, gs_addr_tex1_1, state->tex1);
	if (dirty & GS_DIRTY_CLAMP)
		gs_ad(cmd, gs_addr_clamp_1, state->clamp);
	if (dirty & GS_DIRTY_TEXA)
		gs_ad(cmd, gs_addr_texa, state->texa);

	if (dirty & GS_DIRTY_TEX0) {
		gs_ad(cmd, 0x3f /* TEXFLUSH */, 0);
		gs_ad(cmd, gs_addr_tex0_1, state->tex0);
	}

	if (dirty & GS_DIRTY_TEST)
		gs_ad(cmd, gs_addr_test_1, state->test);
	if (dirty & GS_DIRTY_ALPHA)
		gs_ad(cmd, gs_addr_alpha_1, state->alpha);
	if (dirty & GS_DIRTY_DTHE)
		gs_ad(cmd, gs_addr_dthe, state->dthe);
	if (dirty & GS_DIRTY_COLCLAMP)
		gs_ad(cmd, GS_ADDR_COLCLAMP, state->colclamp);

	gs_packed_end(cmd, 0);
	state->dirty = 0;
}

void gs_texture_flush(struct gs_cmd *cmd, struct gs_state *state)
{
	(void)state;
	gs_ad(cmd, 0x3f /* TEXFLUSH */, 0);
	gs_packed_end(cmd, 0);
}
