/* init v16: minimal DRM probe (stack-arg syscall fix under test). */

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

static long sys6(long n, long a, long b, long c, long d, long e, long f)
{
	register long r2 asm("$2") = n;
	register long r4 asm("$4") = a;
	register long r5 asm("$5") = b;
	register long r6 asm("$6") = c;
	register long r7 asm("$7") = d;
	register long r8 asm("$8") = e;
	register long r9 asm("$9") = f;

	asm volatile(".set push\n\t.set noreorder\n\t"
		     "addiu $sp,$sp,-24\n\tnop\n\t"
		     "sw $8,16($sp)\n\t"
		     "sw $9,20($sp)\n\tnop\n\t"
		     "syscall\n\tnop\n\t"
		     "addiu $sp,$sp,24\n\tnop\n\t"
		     ".set pop\n\t"
		     : "+r"(r2), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7), "+r"(r8),
		       "+r"(r9)
		     :
		     : "v1", "t2", "t3", "t4", "t5", "t6", "t7", "t8", "t9",
		       "memory");
	return r2;
}

static const char devdir[] = "/dev";
static const char cons[] = "/dev/console";
static const char fstype[] = "devtmpfs";
static const char dricard[] = "/dev/dri/card0";
static const char sysdir[] = "/dev/sys";
static const char systype[] = "sysfs";
static const char dbgpath[] = "/dev/sys/devices/platform/gs-drm/dbg";

static int outfd = 1;

static long r0, ch0, cp0, sz0, md0, mdv, mo0;

static void putstr(const char *s)
{
	long n = 0;

	while (s[n])
		n++;
	sys3(4004, outfd, (long)s, n);
}

static void putdec(long v)
{
	char b[24];
	int i = 0, j;
	unsigned long u;

	if (v < 0) {
		putstr("-");
		u = (unsigned long)-v;
	} else {
		u = (unsigned long)v;
	}
	do {
		b[i++] = '0' + (u % 10);
		u /= 10;
	} while (u);
	for (j = i - 1; j >= 0; j--)
		sys3(4004, outfd, (long)&b[j], 1);
}

static void kv(const char *t, long v)
{
	putstr(t);
	putdec(v);
	putstr("\n");
}

struct dumb_create {
	unsigned int height, width, bpp, flags, handle, pitch;
	unsigned long long size;
};

struct dumb_map {
	unsigned int handle, __pad;
	unsigned long long offset;
};

struct gs_submit {
	unsigned int cmd_handle, cmd_offset, cmd_qwords, res_count;
	unsigned long long res_handles;
	unsigned int flags, sequence, target_handle, zbuf_handle;
};

struct qw {
	unsigned long long lo, hi;
} __attribute__((aligned(16)));

#define GS_PRIM_TRIANGLE	3
#define GS_REG_PRIM		0x00
#define GS_REG_RGBAQ		0x01
#define GS_REG_XYZ2		0x05
#define GS_REG_XYOFFSET_1	0x18
#define GS_REG_SCISSOR_1	0x40
#define GS_REG_TEST_1		0x47

static struct qw dl[9];
static struct gs_submit gsub;
static long sret = -1, seq;

static void gif_ad(int i, unsigned int addr, unsigned long long data)
{
	dl[i].lo = data;
	dl[i].hi = addr & 0xff;
}

static void build_triangle(unsigned int n)
{
	dl[0].lo = (unsigned long long)n | (1ULL << 15) | (1ULL << 60);
	dl[0].hi = 0xe;	/* REG0 = A+D: the address lives in each data qword */
	gif_ad(1, GS_REG_PRIM, GS_PRIM_TRIANGLE);
	gif_ad(2, GS_REG_TEST_1, 1ULL << 16 | 1ULL << 17);
	gif_ad(3, GS_REG_XYOFFSET_1, 0);
	gif_ad(4, GS_REG_SCISSOR_1,
	       0 | (639ULL << 16) | (0ULL << 32) | (479ULL << 48));
	dl[5].lo = 0xffULL;
	dl[5].hi = GS_REG_RGBAQ & 0xff;
	gif_ad(6, GS_REG_XYZ2, (unsigned long long)(20 * 16) |
	       (unsigned long long)(20 * 16) << 16);
	gif_ad(7, GS_REG_XYZ2, (unsigned long long)(620 * 16) |
	       (unsigned long long)(20 * 16) << 16);
	gif_ad(8, GS_REG_XYZ2, (unsigned long long)(20 * 16) |
	       (unsigned long long)(200 * 16) << 16);
}

void _start(void)
{
	__asm__ __volatile__(".word 0x40a6601b"); /* init v16 beacon */
	static volatile long limit = 400000;
	volatile long k;
	int i, fd;
	long r, cmap = -1;
	struct dumb_create dc;
	struct dumb_map dm;

	putstr("Z\n");

	sys3(4039 /* mkdir */, (long)devdir, 0755, 0);
	sys5(4021 /* mount */, (long)fstype, (long)devdir, (long)fstype, 0, 0);
	sys3(4014 /* mknod */, (long)cons, 0020600, 0x501);
	i = (int)sys3(4005 /* open */, (long)cons, 2, 0);
	if (i >= 0)
		outfd = i;

	putstr("S\n");

	sys3(4039, (long)sysdir, 0755, 0);
	{
		long mr = sys5(4021, (long)systype, (long)sysdir,
			       (long)systype, 0, 0);
		int df = (int)sys3(4005, (long)dbgpath, 0, 0);

		kv("m", mr);
		kv("d", df);
		if (df >= 0) {
			char b[64];
			long n = sys3(4003, df, (long)b, 40);

			if (n > 0) {
				b[n] = 0;
				putstr("D");
				putstr(b);
			}
		}
	}

	fd = (int)sys3(4005, (long)dricard, 2, 0);
	kv("o", fd);

	dc.height = 64;
	dc.width = 64;
	dc.bpp = 32;
	dc.flags = 0;
	dc.handle = 0;
	dc.pitch = 0;
	dc.size = 0;
	r = sys3(4054 /* ioctl */, fd, 0xC02064B2 /* CREATE_DUMB */, (long)&dc);

	dm.handle = dc.handle;
	dm.__pad = 0;
	dm.offset = 0;
	r = sys3(4054, fd, 0xC01064B3 /* MAP_DUMB */, (long)&dm);

	if (dc.handle && dc.size)
		cmap = sys6(4210 /* mmap2 */, 0, (long)dc.size, 3, 1, fd,
			    (long)(dm.offset >> 12));
	kv("x", cmap);
	putstr("M\n");

	if ((unsigned long)cmap >= 0x00400000UL &&
	    ((unsigned long)cmap & 15) == 0) {
		int j;
		struct qw *dst = (struct qw *)cmap;

		build_triangle(8);
		for (j = 0; j < 9; j++)
			dst[j] = dl[j];
		gsub.cmd_handle = dc.handle;
		gsub.cmd_offset = 0;
		gsub.cmd_qwords = 9;
		gsub.res_count = 0;
		gsub.res_handles = 0;
		gsub.flags = 1;
		gsub.sequence = 0;
		gsub.target_handle = 0;
		gsub.zbuf_handle = 0;
		sret = sys3(4054, fd, 0xC0286442L /* GS_SUBMIT */, (long)&gsub);
		seq = (long)gsub.sequence;
		putstr("Q");
		putdec(sret);
		putstr(" ");
		putdec(seq);
		putstr("\n");
	}
	r0 = r;
	ch0 = (long)dc.handle;
	cp0 = (long)dc.pitch;
	sz0 = (long)dc.size;
	md0 = mdv;
	mo0 = (long)dm.offset;

	{
		long n = 0;

		for (;;) {
			for (k = 0; k < limit; k++)
				;
			if (dc.handle)
				sys3(4054, fd, 0xC0286442L /* GS_SUBMIT */, (long)&gsub);
			if (++n % 20 == 0) {
				int df = (int)sys3(4005, (long)dbgpath, 0, 0);

				putstr("L\n");
				if (df >= 0) {
					char b[64];
					long rn = sys3(4003, df, (long)b, 40);

					if (rn > 0) {
						b[rn] = 0;
						putstr("D");
						putstr(b);
					}
				}
			}
		}
	}
}
