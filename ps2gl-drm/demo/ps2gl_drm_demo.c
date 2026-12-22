// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * ps2gl-drm demo: a lit, textured, depth-tested spinning cube drawn through
 * the DRM GS backend.  Builds as a freestanding o32 /init for the PS2 Linux
 * initramfs, mirroring tests/initramfs/init-gs-triangle.c.
 */

#include <stdint.h>

#include "GL/gl.h"
#include "GL/ps2gl.h"
#include "ps2gl_drm/ps2gl_drm.h"
#include "ps2gl_drm/ps2_platform.h"

/* ------------------------------------------------------------------ */
/* freestanding console                                               */
/* ------------------------------------------------------------------ */

#define SYS_read	4003
#define SYS_write	4004
#define SYS_open	4005
#define SYS_close	4006
#define SYS_mkdir	4039
#define SYS_mount	4021
#define SYS_mknod	4014

static long sys3(long n, long a, long b, long c)
{
	register long r2 asm("$2") = n;
	register long r4 asm("$4") = a;
	register long r5 asm("$5") = b;
	register long r6 asm("$6") = c;

	asm volatile("syscall"
		     : "+r"(r2), "+r"(r4), "+r"(r5), "+r"(r6)
		     :
		     : "v1", "a3", "t0", "t1", "t2", "t3", "t4", "t5", "t6",
		       "t7", "t8", "t9", "memory");
	return r2;
}

static long sys5(long n, long a, long b, long c, long d, long e)
{
	register long r2 asm("$2") = n;
	register long r4 asm("$4") = a;
	register long r5 asm("$5") = b;
	register long r6 asm("$6") = c;
	register long r7 asm("$7") = d;
	register long r8 asm("$8") = e;

	asm volatile(".set push\n\t.set noreorder\n\t"
		     "addiu $sp,$sp,-24\n\tnop\n\t"
		     "sw $8,16($sp)\n\tnop\n\t"
		     "syscall\n\tnop\n\t"
		     "addiu $sp,$sp,24\n\tnop\n\t"
		     ".set pop\n\t"
		     : "+r"(r2), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7), "+r"(r8)
		     :
		     : "v1", "t2", "t3", "t4", "t5", "t6", "t7", "t8", "t9",
		       "memory");
	return r2;
}

static int out_fd = -1;
static int log_fd = -1;

static void write_str(const char *s)
{
	size_t n = 0;
	const char *p = s;

	while (*p++)
		n++;
	if (out_fd >= 0)
		ps2_os_write(out_fd, s, n);
	if (log_fd >= 0)
		sys3(SYS_write, log_fd, (long)s, n);
}

static void write_hex(unsigned int v)
{
	int i;
	char b[9];

	for (i = 7; i >= 0; i--) {
		b[i] = (char)('0' + (v & 0xf));
		if (b[i] > '9')
			b[i] = (char)(b[i] - '0' + 'a' - 10);
		v >>= 4;
	}
	b[8] = 0;
	write_str("0x");
	write_str(b);
}

static void write_num(long v)
{
	char b[16];
	int n = 0;

	if (v < 0) {
		write_str("-");
		v = -v;
	}
	if (v == 0) {
		write_str("0");
		return;
	}
	while (v > 0 && n < 15) {
		b[n++] = (char)('0' + v % 10);
		v /= 10;
	}
	while (n--)
		write_str((char[]){ b[n], 0 });
}

/* ------------------------------------------------------------------ */
/* shaders (procedural texture)                                       */
/* ------------------------------------------------------------------ */

#define TEX_SIZE 16

static uint8_t checker[TEX_SIZE * TEX_SIZE * 4];

static void make_checker(void)
{
	int y, x;

	for (y = 0; y < TEX_SIZE; y++) {
		for (x = 0; x < TEX_SIZE; x++) {
			int odd = ((x >> 3) ^ (y >> 3)) & 1;
			uint8_t *p = &checker[(y * TEX_SIZE + x) * 4];

			p[0] = odd ? 235 : 40;
			p[1] = odd ? 150 : 90;
			p[2] = odd ? 60 : 200;
			p[3] = 255;	/* converted to 128 by the backend */
		}
	}
}

/* ------------------------------------------------------------------ */
/* geometry                                                           */
/* ------------------------------------------------------------------ */

struct face {
	GLfloat n[3];
	GLfloat v[4][3];
};

static const struct face cube[6] = {
	{ { 0, 0, 1 }, { { -1, -1, 1 }, { 1, -1, 1 }, { 1, 1, 1 }, { -1, 1, 1 } } },
	{ { 1, 0, 0 }, { { 1, -1, 1 }, { 1, -1, -1 }, { 1, 1, -1 }, { 1, 1, 1 } } },
	{ { 0, 0, -1 }, { { 1, -1, -1 }, { -1, -1, -1 }, { -1, 1, -1 }, { 1, 1, -1 } } },
	{ { -1, 0, 0 }, { { -1, -1, -1 }, { -1, -1, 1 }, { -1, 1, 1 }, { -1, 1, -1 } } },
	{ { 0, 1, 0 }, { { -1, 1, 1 }, { 1, 1, 1 }, { 1, 1, -1 }, { -1, 1, -1 } } },
	{ { 0, -1, 0 }, { { -1, -1, -1 }, { 1, -1, -1 }, { 1, -1, 1 }, { -1, -1, 1 } } },
};

static void draw_cube(void)
{
	int f;

	glBegin(GL_QUADS);
	for (f = 0; f < 6; f++) {
		int v;
		GLfloat u[4] = { 0, 1, 1, 0 };
		GLfloat t[4] = { 0, 0, 1, 1 };

		glNormal3fv(cube[f].n);
		for (v = 0; v < 4; v++) {
			glTexCoord2f(u[v], t[v]);
			glVertex3fv(cube[f].v[v]);
		}
	}
	glEnd();
}

/* ------------------------------------------------------------------ */
/* demo                                                               */
/* ------------------------------------------------------------------ */

static volatile long delay_count;

static void delay(void)
{
	volatile long i;

	for (i = 0; i < delay_count; i++)
		;
}

static int setup_console(void)
{
	static const char devdir[] = "/dev";
	static const char fstype[] = "devtmpfs";
	static const char cons[] = "/dev/console";

	sys3(SYS_mkdir, (long)devdir, 0755, 0);
	sys5(SYS_mount, (long)fstype, (long)devdir, (long)fstype, 0, 0);
	sys3(SYS_mknod, (long)cons, 0020600, 0x501);
	out_fd = (int)sys3(SYS_open, (long)cons, 2, 0);
	return out_fd;
}

static void setup_log(void)
{
	log_fd = (int)sys3(SYS_open, (long)"host:/tmp/ps2gl.log", 0x241, 0);
}

/* Diagnostics first: leave the console visible unless we test the switch. */
static int demo_switch = 1;

void demo(void)
{
	pgl_area_handle_t fb0, zbuf;
	GLuint texture;
	GLfloat angle = 0.0f;
	int frame;

	setup_log();
	write_str("ps2gl-drm: start\n");

	if (pglInit(4096, 16384) != 0) {
		write_str("ps2gl-drm: pglInit failed: ");
		write_str(pglGetDrmError());
		write_str("\n");
		return;
	}

	write_str("ps2gl-drm: mode ");
	write_num((long)pglGetDrawableWidth());
	write_str("x");
	write_num((long)pglGetDrawableHeight());
	write_str(", vram free ");
	write_num((long)pglGetVramFree());
	write_str("\n");

	/*
	 * The GS DRM plane only advertises XRGB8888 and the ABGR variants, so
	 * the scanout buffer must be CT32.  With the fbdev framebuffer already
	 * holding 1.2 MiB, one CT32 buffer plus a Z16 block is what fits; the
	 * demo therefore runs single buffered.
	 */
	fb0 = pglCreateGsMemArea(pglGetDrawableWidth(), pglGetDrawableHeight(),
				 0x00 /* PSMCT32 */);
	zbuf = pglCreateGsMemArea(pglGetDrawableWidth(),
				  pglGetDrawableHeight(), 0x32 /* PSMZ16 */);
	if (!fb0 || !zbuf) {
		write_str("ps2gl-drm: VRAM allocation failed: ");
		write_str(pglGetDrmError());
		write_str("\n");
		return;
	}

	/*
	 * Draw first and switch the scanout afterwards: once SETCRTC succeeds the
	 * fbcon text console is no longer visible, so every diagnostic has to be
	 * printed before it.
	 */
	pglSetDrawBuffers(0, fb0, 0, zbuf);

	write_str("ps2gl-drm: vram ");
	write_num((long)pglGetGsMemAreaWordAddr(fb0));
	write_str("\n");

	/*
	 * Fast display test: fill the scanout buffer with the 2D accel engine
	 * and read one pixel back before switching the CRTC.  This exercises
	 * the display path without any geometry submission.
	 */
	{
		uint32_t px = 0;
		int rc;

		write_str("ps2gl-drm: fill full\n");
		pglFillPixels(0, 0, (int)pglGetDrawableWidth(),
			      (int)pglGetDrawableHeight(), 0x00ff00);
		rc = pglReadbackPixels((int)pglGetDrawableWidth() / 2,
				       (int)pglGetDrawableHeight() / 2,
				       1, 1, &px);
		write_str("ps2gl-drm: full rb ");
		write_num((long)rc);
		write_str(" ");
		write_hex(px);
		write_str("\n");

		if (demo_switch) {
			write_str("ps2gl-drm: setcrtc begin\n");
			pglSetDisplayBuffers(0, fb0, 0);
			write_str("ps2gl-drm: setcrtc done: ");
			write_str(pglGetDrmError());
			write_str("\n");
			for (;;)
				delay();
		}
	}

	write_str("ps2gl-drm: tr A");
	make_checker();
	write_str("B");
	glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);
	write_str("C");
	if (0)
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TEX_SIZE, TEX_SIZE, 0,
			     GL_RGBA, GL_UNSIGNED_BYTE, checker);
	write_str("D\n");
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	/* texture upload disabled for the raster test */
	glEnable(GL_DEPTH_TEST);
	glEnable(GL_CULL_FACE);
	glEnable(GL_LIGHTING);
	glEnable(GL_LIGHT0);
	glShadeModel(GL_SMOOTH);
	glDepthFunc(GL_LESS);

	{
		GLfloat light_pos[4] = { 1.0f, 1.5f, 2.0f, 0.0f };
		GLfloat light_diff[4] = { 1.0f, 0.95f, 0.85f, 1.0f };
		GLfloat amb[4] = { 0.25f, 0.28f, 0.35f, 1.0f };
		GLfloat spec[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		GLfloat mat_diff[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		GLfloat mat_spec[4] = { 0.6f, 0.6f, 0.6f, 1.0f };
		GLfloat shininess = 24.0f;

		glLightfv(GL_LIGHT0, GL_POSITION, light_pos);
		glLightfv(GL_LIGHT0, GL_DIFFUSE, light_diff);
		glLightfv(GL_LIGHT0, GL_AMBIENT, amb);
		glLightfv(GL_LIGHT0, GL_SPECULAR, spec);
		glLightModelfv(GL_LIGHT_MODEL_AMBIENT, amb);
		glMaterialfv(GL_FRONT, GL_DIFFUSE, mat_diff);
		glMaterialfv(GL_FRONT, GL_SPECULAR, mat_spec);
		glMaterialf(GL_FRONT, GL_SHININESS, shininess);
	}

	glClearColor(1.0f, 0.0f, 1.0f, 1.0f);
	glClearDepth(1.0f);

	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glFrustum(-1.3f, 1.3f, -1.0f, 1.0f, 1.0f, 12.0f);

	glViewport(0, 0, (GLint)pglGetDrawableWidth(),
		   (GLint)pglGetDrawableHeight());

	delay_count = 20000;

	/* Draw a handful of frames off-screen and report any GL error. */
	for (frame = 0; frame < 1; frame++) {
		glMatrixMode(GL_MODELVIEW);
		glLoadIdentity();
		glTranslatef(0.0f, 0.0f, -4.2f);
		glRotatef(angle, 0.6f, 1.0f, 0.3f);
		angle += 1.6f;

		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		write_str("ps2gl-drm: f");
		write_num((long)frame);
		write_str(" draw\n");
		draw_cube();
		write_str("ps2gl-drm: f");
		write_num((long)frame);
		write_str(" swap\n");

		pglSwapBuffers();
		write_str("ps2gl-drm: f");
		write_num((long)frame);
		write_str(" back\n");
		delay();

		write_str("ps2gl-drm: frame ");
		write_num((long)frame);
		if (glGetError() != GL_NO_ERROR) {
			write_str(" FAILED: ");
			write_str(pglGetDrmError());
		}
		write_str("\n");
	}

	write_str("ps2gl-drm: draw error ");
	write_num((long)glGetError());
	write_str("\n");

	{
		uint32_t px[16];
		int i, rc0, rcm;
		uint32_t px0, pxm;

		{
			unsigned int where = 0;
			int bad = pglDebugBadReg(&where);

			write_str("ps2gl-drm: badreg ");
			if (bad == -1)
				write_str("none");
			else if (bad == -2)
				write_str("trunc");
			else {
				write_hex((unsigned int)bad);
				write_str("@");
				write_num((long)where);
			}
			write_str("\n");
		}

		write_str("ps2gl-drm: fill ");
		write_num((long)pglFillPixels(0, 0, 8, 8, 0x00ff00));
		write_str("\n");

		rc0 = pglReadbackPixels(0, 0, 4, 4, px);
		px0 = px[0];
		write_str("ps2gl-drm: rb00 ");
		write_num((long)rc0);
		write_str(" rbmid ");
		rcm = pglReadbackPixels(318, 238, 4, 4, px);
		write_num((long)rcm);
		pxm = px[0];
		write_str("\n");

		if (rc0 == 0) {
			write_str("ps2gl-drm: readback ok px0 ");
			write_hex(px0);
			write_str(" pxm ");
			write_hex(pxm);
			write_str("\n");
		} else {
			write_str("ps2gl-drm: readback fail: ");
			write_str(pglGetDrmError());
			write_str("\n");
		}
	}

	if (!demo_switch) {
		write_str("ps2gl-drm: halt (no scanout switch)\n");
		for (;;)
			delay();
	}

	/* Hold the console on screen long enough to read the diagnostics. */
	for (frame = 0; frame < 0; frame++)
		delay();

	/* Hand the buffer to the CRTC and keep animating in place. */
	write_str("ps2gl-drm: setcrtc begin\n");
	pglSetDisplayBuffers(0, fb0, 0);
	write_str("ps2gl-drm: setcrtc done: ");
	write_str(pglGetDrmError());
	write_str("\n");

	{
		int n = 0;

	for (;;) {
		glMatrixMode(GL_MODELVIEW);
		glLoadIdentity();
		glTranslatef(0.0f, 0.0f, -4.2f);
		glRotatef(angle, 0.6f, 1.0f, 0.3f);
		angle += 1.6f;

		glClearColor((GLfloat)((n & 1) ? 0.6f : 0.15f), 0.2f, 0.7f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		draw_cube();
		pglSwapBuffers();
		delay();

		if ((n & 7) == 0) {
			write_str("live ");
			write_num((long)n);
			write_str("\n");
		}
		n++;
	}
	}
}

void _start(void)
{
	__asm__ __volatile__(".word 0x40a6601d");	/* ps2gl-drm demo */

	setup_console();
	demo();

	for (;;)
		delay();
}
