// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host-side packet encoder test.  It never opens a DRM device: the point is
 * to check the GIF wire format (tag fields, register packings, image packets)
 * independently of the kernel.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <asm/gs.h>
#include <asm/gif.h>
#include <ps2gl_drm/gs.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static uint64_t tag_low(unsigned nloop, unsigned eop, unsigned flg,
			unsigned nreg)
{
	return (uint64_t)nloop | ((uint64_t)eop << 15) |
	       ((uint64_t)flg << 58) | ((uint64_t)nreg << 60);
}

static void test_layout(void)
{
	CHECK(sizeof(struct gif_tag) == 16);
	CHECK(sizeof(struct gs_prim) == 8);
	CHECK(sizeof(struct gs_tex0) == 8);
	CHECK(sizeof(union gif_data) == 16);
	CHECK(sizeof(struct gs_scissor_12) == 8);
}

static void test_batch(void)
{
	static uint64_t buffer[256 * 2];
	struct gs_cmd cmd;
	struct gs_vertex v;
	unsigned prim = 0x11;
	/* PRIM's packed tag (1), its A+D (1), the batch tag (1). */
	size_t tag = 2;

	gs_cmd_init(&cmd, buffer, sizeof(buffer));
	gs_prim_begin(&cmd, prim, 1);
	v.x = 16;
	v.y = 32;
	v.z = 0x00ffffffu;
	v.u = 4096;
	v.v = 2048;
	v.r = 1;
	v.g = 2;
	v.b = 3;
	v.a = 0x80;
	gs_prim_vertex(&cmd, &v, 1);
	gs_prim_vertex(&cmd, &v, 1);
	gs_prim_end(&cmd);

	/* The PRIM state packet: one A+D carrying PRIM. */
	CHECK(cmd.qwords[0] == tag_low(1, 0, 0, 1));
	CHECK(cmd.qwords[1] == ((uint64_t)0x0e));
	CHECK(cmd.qwords[2] == prim);
	CHECK(cmd.qwords[3] == gs_addr_prim);

	CHECK(cmd.qwords[tag * 2] == tag_low(2, 1, 1, 3));
	CHECK(cmd.qwords[tag * 2 + 1] ==
	      ((uint64_t)0x01 | ((uint64_t)0x03 << 4) |
	       ((uint64_t)0x05 << 8)));
	CHECK(cmd.qwords[(tag + 1) * 2] ==
	      (1ULL | (2ULL << 8) | (3ULL << 16) | (0x80ULL << 24)));
	CHECK(cmd.qwords[(tag + 1) * 2 + 1] ==
	      (4096ULL | (2048ULL << 16)));
	CHECK(cmd.qwords[(tag + 2) * 2] ==
	      (16ULL | (32ULL << 16) | (0x00ffffffULL << 32)));
	CHECK(cmd.qwords[(tag + 2) * 2 + 1] == 0);
	CHECK(cmd.used == 7);

	/* Untextured layout: XYZ2 in the low half, NOP in the high half. */
	gs_cmd_reset(&cmd);
	gs_prim_begin(&cmd, prim, 0);
	gs_prim_vertex(&cmd, &v, 0);
	gs_prim_end(&cmd);
	CHECK(cmd.qwords[tag * 2 + 1] ==
	      ((uint64_t)0x01 | ((uint64_t)0x05 << 4) |
	       ((uint64_t)0x0e << 8)));
	CHECK(cmd.qwords[(tag + 1) * 2 + 1] ==
	      (16ULL | (32ULL << 16) | (0x00ffffffULL << 32)));
	CHECK(cmd.qwords[(tag + 1) * 2 + 2] == 0);
	CHECK(cmd.qwords[(tag + 1) * 2 + 3] == 0);
}

static void test_image(void)
{
	static uint64_t buffer[64 * 2];
	uint8_t data[32];
	struct gs_cmd cmd;
	int i;

	for (i = 0; i < 32; i++)
		data[i] = (uint8_t)i;

	gs_cmd_init(&cmd, buffer, sizeof(buffer));
	gs_image(&cmd, data, sizeof(data), 1);
	CHECK(cmd.used == 3);	/* tag + two data quadwords */
	CHECK(cmd.qwords[0] == tag_low(2, 1, 2, 0));
	CHECK(memcmp(&cmd.qwords[2], data, 32) == 0);
}

static void test_upload(void)
{
	static uint64_t buffer[256 * 2];
	uint8_t image[4 * 16 * 4];
	struct gs_cmd cmd;
	struct gs_upload up;
	unsigned int rows;

	memset(image, 0x5a, sizeof(image));

	gs_cmd_init(&cmd, buffer, sizeof(buffer));
	memset(&up, 0, sizeof(up));
	up.marker = GS_MARK_TBP;
	up.dbw = 1;
	up.psm = gs_psm_ct32;
	up.bpp = 4;
	up.width = 16;
	up.rows_total = 4;
	up.src = image;
	up.src_pitch = 64;

	/* Slot 2 is a placeholder; the kernel patches the block address. */
	up.slot = 2;
	rows = gs_upload_chunk(&cmd, &up, 4);
	CHECK(rows == 4);
	CHECK(up.rows_done == 4);
	CHECK(up.slot == 2);

	/* BITBLTBUF: dbp in bits 32..45, dbw 48..53, dpsm 56..61. */
	CHECK(cmd.qwords[0] == tag_low(4, 0, 0, 1));
	CHECK((cmd.qwords[2] >> 32 & 0x3fff) == (GS_MARK_TBP | 2));
	CHECK((cmd.qwords[2] >> 48 & 0x3f) == 1);
	CHECK((cmd.qwords[2] >> 56 & 0x3f) == gs_psm_ct32);
	CHECK((cmd.qwords[2] & 0x3fff) == 0);	/* SBP */

	/* TRXREG: rrw in bits 0..11, rrh in bits 32..43. */
	CHECK((cmd.qwords[6] & 0xfff) == 16);
	CHECK((cmd.qwords[6] >> 32 & 0xfff) == 4);

	/* TRXDIR: host -> local. */
	CHECK((cmd.qwords[8] & 3) == gs_trxdir_host_to_local);

	/* Image tag: 4 rows * 16 pixels * 4 bytes = 16 quadwords. */
	CHECK(cmd.qwords[10] == tag_low(16, 1, 2, 0));
	CHECK(cmd.qwords[12] == 0x5a5a5a5a5a5a5a5aULL);
	CHECK(cmd.used == 22);
}

static void test_overflow(void)
{
	static uint64_t buffer[8 * 2];
	struct gs_cmd cmd;
	struct gs_vertex v;

	gs_cmd_init(&cmd, buffer, sizeof(buffer));
	gs_prim_begin(&cmd, 0x11, 1);
	memset(&v, 0, sizeof(v));
	for (int i = 0; i < 16; i++)
		gs_prim_vertex(&cmd, &v, 1);
	gs_prim_end(&cmd);
	CHECK(cmd.overflow == 1);
}

int main(void)
{
	test_layout();
	test_batch();
	test_image();
	test_upload();
	test_overflow();

	if (failures) {
		printf("%d failure(s)\n", failures);
		return 1;
	}
	printf("gs packet tests: ok\n");
	return 0;
}
