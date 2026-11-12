// SPDX-License-Identifier: GPL-2.0+
/*
 * Per data bit eye centring for sunxi DRAM PHYs.
 *
 * Every point of a delay sweep is scored with a mask of the data bits that
 * read back wrong, so one sweep with all bits moving together measures each
 * bit's eye on its own.  The receive side goes first and, when the board's
 * own delays can write the test data, is judged on reads alone, so a bad
 * write delay cannot narrow a receive eye.  Where an eye runs off either end
 * of the data delay range, the lane's strobe is moved to see the rest of it.
 *
 * (C) Copyright 2026 Jernej Skrabec <jernej.skrabec@gmail.com>
 */

#include <config.h>
#include <log.h>
#include <asm/io.h>
#include <asm/arch/dram_eye_scan.h>
#include <linux/kernel.h>

/* Words per pattern in each half of the memory, while sweeping. */
#define EYE_WORDS		128
/* Words per pattern in each half of the memory, for the final check. */
#define EYE_VERIFY_WORDS	1024
/* A point only passes when every round of the test passes. */
#define EYE_ROUNDS		2
static const u32 eye_fixed[] = {
	0xffffffff, 0x0000ffff, 0x00ff00ff, 0x0f0f0f0f, 0x5a5a5a5a, 0x55555555,
};

#define EYE_FIXED		ARRAY_SIZE(eye_fixed)
#define EYE_WALKING		(EYE_FIXED + EYE_BITS_PER_LANE)
#define EYE_PATTERNS		(EYE_WALKING + 2)

/*
 * Word @i of pattern @p.  Fixed values and a one walking through every byte
 * alternate with their inverse, so every line toggles from one beat to the
 * next and a lone bit runs against all its neighbours; a counting and a
 * pseudo random pattern follow.
 */
static u32 eye_word(unsigned int p, unsigned int i)
{
	u32 v;

	if (p == EYE_WALKING)
		return 0x01234567 + i * 0x01010101;

	if (p > EYE_WALKING) {
		v = (i + 1) * 0x9e3779b9;
		v ^= v >> 16;
		v *= 0x85ebca6b;
		return v ^ (v >> 13);
	}

	if (p < EYE_FIXED)
		v = eye_fixed[p];
	else
		v = 0x01010101U << (p - EYE_FIXED);

	return (i & 1) ? ~v : v;
}

/* Pattern @p of @words words in half @half of the memory. */
static u32 *eye_addr(const struct eye_scan *scan, unsigned int half,
		     unsigned int p, unsigned int words)
{
	return (u32 *)(CFG_SYS_SDRAM_BASE + half * (scan->size / 2) +
		       p * words * sizeof(u32));
}

static void eye_fill(const struct eye_scan *scan, unsigned int words,
		     u32 invert)
{
	unsigned int half, p, i;

	for (half = 0; half < 2; half++) {
		for (p = 0; p < EYE_PATTERNS; p++) {
			u32 *mem = eye_addr(scan, half, p, words);

			for (i = 0; i < words; i++)
				__raw_writel(eye_word(p, i) ^ invert,
					     &mem[i]);
		}
	}
	dsb();
}

/* Every bit that read back wrong anywhere. */
static u32 eye_check(const struct eye_scan *scan, unsigned int words,
		     u32 invert)
{
	unsigned int half, p, i;
	u32 fail = 0;

	for (half = 0; half < 2; half++) {
		for (p = 0; p < EYE_PATTERNS; p++) {
			u32 *mem = eye_addr(scan, half, p, words);

			for (i = 0; i < words; i++)
				fail |= __raw_readl(&mem[i]) ^
					eye_word(p, i) ^ invert;
		}
	}

	return fail;
}

/*
 * Bit (lane * 8 + bit) of the result is set when that data bit failed.  A
 * half width bus carries every bit twice per word, in both halves of it.
 */
static u32 eye_test(const struct eye_scan *scan, unsigned int words, bool write)
{
	u32 fail = 0;
	int i;

	for (i = 0; i < EYE_ROUNDS; i++) {
		/* A masked write must not pass on data left by the last round. */
		u32 invert = write && (i & 1) ? ~0U : 0;

		if (write)
			eye_fill(scan, words, invert);
		fail |= eye_check(scan, words, invert);
	}

	if (scan->lanes == 2)
		fail = (fail | fail >> 16) & 0xffff;

	return fail;
}

bool mctl_phy_eye_verify(const struct eye_scan *scan)
{
	return !eye_test(scan, EYE_VERIFY_WORDS, true);
}
