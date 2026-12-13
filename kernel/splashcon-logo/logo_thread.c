// SPDX-License-Identifier: GPL-2.0
/*
 * Replacement body for splashcon's log_thread() (kernel/splashcon.c): instead
 * of the scrolling kernel log, the Omarchy logo on Omarchy's background,
 * portrait, centred - the same picture Plymouth's omarchy theme draws.
 *
 * The downstream 6.6.98 tree that built the running kernel is gone, so this is
 * compiled on its own and written over log_thread in the existing Image by
 * patch-image.py, which links it at log_thread's address against the
 * kernel's own symbols (from /proc/kallsyms). Constraints that come with that:
 *  - same entry address, and the kCFI type hash in the 4 bytes before it is
 *    left alone (kthread() calls threadfn indirectly and checks it);
 *  - pac-ret (paciasp/autiasp), as the kernel's own code; the CPU has PAC, so
 *    the boot-time PAC->SCS patching (DYNAMIC_SCS) never runs; x18 untouched;
 *  - no FP/SIMD, no stack protector, no calls other than the three below.
 *
 * region_ours() is the original's check, as compiled there: struct page is 64
 * bytes, vmemmap = 0xfffffffe00000000 - (memstart_addr >> 12) * 64, and
 * PG_reserved is bit 14. Once msm_drm frees the region it stops drawing, as
 * before; msm_drm also stops the thread (splashcon_stop) before freeing.
 */
typedef unsigned int u32;
typedef unsigned char u8;

#define FB_WIDTH	1440
#define FB_VIS_H	3120		/* the mode the bootloader scans out */
#define COL_BG		0xff1a1b26u	/* omarchy.plymouth background */
#define COL_FG		0xffa8cd76u	/* logo.png green */
#define LW		80
#define LH		19
#define BS		10		/* px per block: logo.png is 800 px wide */
#define X0		((FB_WIDTH - LW * BS) / 2)
#define Y0		((FB_VIS_H - LH * BS) / 2)
#define SPLASH_PFN_FIRST_OFF	0x3f20000ul	/* pfn(0xfc800000) * 64 */
#define SPLASH_PFN_LAST_OFF	0x3f664c0ul	/* pfn(0xfd993fff) * 64 */

#include "logo_bits.h"

#ifndef USERSPACE_TEST
extern u32 *splash_fb;
extern long memstart_addr;
extern _Bool kthread_should_stop(void);
extern void msleep(unsigned int msecs);
extern void dcache_clean_poc(unsigned long start, unsigned long end);


static int region_ours(void)
{
	unsigned long vmemmap = 0xfffffffe00000000ul -
		((unsigned long)(memstart_addr >> 12) << 6);
	unsigned long a = *(volatile unsigned long *)(vmemmap + SPLASH_PFN_FIRST_OFF);
	unsigned long b = *(volatile unsigned long *)(vmemmap + SPLASH_PFN_LAST_OFF);

	return ((a >> 14) & 1) && ((b >> 14) & 1);
}

#endif

static void draw(u32 *fb)
{
	unsigned long i;
	int x, y;

	for (i = 0; i < (unsigned long)FB_WIDTH * FB_VIS_H; i++)
		fb[i] = COL_BG;
	for (y = 0; y < LH * BS; y++) {
		const u8 *row = logo[y / BS];
		u32 *dst = fb + (unsigned long)(Y0 + y) * FB_WIDTH + X0;

		for (x = 0; x < LW * BS; x++) {
			int bx = x / BS;

			dst[x] = (row[bx >> 3] & (0x80 >> (bx & 7))) ? COL_FG : COL_BG;
		}
	}
}

#ifndef USERSPACE_TEST
__attribute__((section(".text.log_thread")))
int log_thread(void *unused)
{
	int drawn = 0;

	while (!kthread_should_stop()) {
		if (!region_ours())
			break;
		if (!drawn) {
			u32 *fb = splash_fb;

			if (fb) {
				draw(fb);
				dcache_clean_poc((unsigned long)fb,
					(unsigned long)(fb + (unsigned long)FB_WIDTH * FB_VIS_H));
			}
			drawn = 1;
		}
		msleep(100);
	}
	/* Stay until stopped, so kthread_stop() never sees a freed task. */
	while (!kthread_should_stop())
		msleep(1000);
	return 0;
}

#endif

#ifdef USERSPACE_TEST
/* Build for aarch64 Linux and run: writes the frame as a PPM to stdout. */
#include <stdio.h>
#include <stdlib.h>
int main(void)
{
	u32 *fb = malloc((size_t)FB_WIDTH * FB_VIS_H * 4);
	unsigned long i;

	draw(fb);
	printf("P6\n%d %d\n255\n", FB_WIDTH, FB_VIS_H);
	for (i = 0; i < (unsigned long)FB_WIDTH * FB_VIS_H; i++) {
		putchar(fb[i] >> 16 & 255); putchar(fb[i] >> 8 & 255); putchar(fb[i] & 255);
	}
	return 0;
}
#endif
