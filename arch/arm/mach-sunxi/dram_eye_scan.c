// SPDX-License-Identifier: GPL-2.0+
/*
 * Per data bit eye centring for sunxi DRAM PHYs.
 *
 * Every point of a delay sweep is scored with a mask of the data bits that
 * read back wrong, so one sweep with all bits moving together measures each
 * bit's eye on its own.  If the board delays fail the initial test, try to
 * establish working writes before measuring receive on reads alone.  The
 * final transmit sweep uses the centred receive delays.  If an eye runs
 * off either end of the range, move its strobe to see the rest of the eye.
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
/* How far a strobe may move to look past the end of the delay range. */
#define EYE_EXT			64
#define EYE_POINTS		(256 + 2 * EYE_EXT)

#define EYE_LANE_MASK(lane)	(0xffU << ((lane) * EYE_BITS_PER_LANE))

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

static void eye_set_lane(bool tx, unsigned int lane, u8 delay)
{
	unsigned int bit;

	for (bit = 0; bit < EYE_BITS_PER_LANE; bit++)
		mctl_phy_bit_delay_set(tx, lane, bit, delay);
	mctl_phy_dm_delay_set(tx, lane, delay);
}

/*
 * Sweep the delays [from, to] with each lane's strobe moved by shift[lane]:
 * a later strobe has the effect of an earlier data delay and the other way
 * around, so the result of delay d lands at d - shift[lane].  Past the first
 * sweep only what lands outside the delay range is new.
 */
static void eye_sweep(bool tx, const struct eye_scan *scan, bool write,
		      const u8 *strobe, const int *shift, int from, int to,
		      u32 *fail)
{
	int max = mctl_phy_bit_delay_max(tx);
	bool first = from == 0 && to == max;
	u8 moved[EYE_LANES];
	unsigned int lane;
	int d;

	for (lane = 0; lane < scan->lanes; lane++)
		moved[lane] = strobe[lane] + shift[lane];

	for (d = from; d <= to; d++) {
		u32 res;

		mctl_phy_bit_delay_begin(tx);
		for (lane = 0; lane < scan->lanes; lane++) {
			eye_set_lane(tx, lane, d);
			mctl_phy_strobe_delay_set(tx, lane, moved[lane]);
		}
		mctl_phy_bit_delay_commit(tx);
		res = eye_test(scan, EYE_WORDS, write);

		for (lane = 0; lane < scan->lanes; lane++) {
			int e = d - shift[lane];
			u32 mask = EYE_LANE_MASK(lane);

			if (!first && e >= 0 && e <= max)
				continue;
			fail[EYE_EXT + e] = (fail[EYE_EXT + e] & ~mask) |
					    (res & mask);
		}
	}
}

/*
 * Keep the widest passing window whose centre can be programmed with the
 * original strobe. Trim an overhanging window symmetrically about the
 * nearest available delay if its midpoint lies outside the hardware range.
 */
static int eye_window(const u32 *fail, u32 mask, int limit, int *centre)
{
	int i, start = -EYE_EXT, best = 0;

	*centre = 0;
	for (i = -EYE_EXT; i <= limit + EYE_EXT; i++) {
		int width, mid;

		if (fail[EYE_EXT + i] & mask) {
			start = i + 1;
			continue;
		}

		width = i - start + 1;
		mid = start + (width - 1) / 2;
		if (mid < 0)
			width = 2 * i + 1;
		else if (mid > limit)
			width = 2 * (limit - start) + 1;

		if (width > best) {
			best = width;
			*centre = clamp(mid, 0, limit);
		}
	}

	return best;
}

static bool eye_scan_dir(bool tx, const struct eye_scan *scan, bool write,
			 u8 (*out)[EYE_BITS_PER_LANE + 1])
{
	int max = mctl_phy_bit_delay_max(tx);
	int smax = mctl_phy_strobe_delay_max(tx);
	int shift[EYE_LANES] = { 0 };
	u8 strobe[EYE_LANES];
	u32 fail[EYE_POINTS];
	unsigned int lane, bit;
	bool result = true;
	int i, ext;

	for (i = 0; i < EYE_POINTS; i++)
		fail[i] = ~0;
	for (lane = 0; lane < scan->lanes; lane++)
		strobe[lane] = mctl_phy_strobe_delay_get(tx, lane);

	eye_sweep(tx, scan, write, strobe, shift, 0, max, fail);

	/* Eyes still open at delay 0 go on below it: move the strobe later. */
	for (ext = 0, lane = 0; lane < scan->lanes; lane++) {
		shift[lane] = 0;
		if (~fail[EYE_EXT] & EYE_LANE_MASK(lane))
			shift[lane] = min(EYE_EXT, smax - strobe[lane]);
		ext = max(ext, shift[lane]);
	}
	if (ext)
		eye_sweep(tx, scan, write, strobe, shift, 0, ext - 1, fail);

	/* And those open at the top go on above it: move it earlier. */
	for (ext = 0, lane = 0; lane < scan->lanes; lane++) {
		shift[lane] = 0;
		if (~fail[EYE_EXT + max] & EYE_LANE_MASK(lane))
			shift[lane] = -min(EYE_EXT, (int)strobe[lane]);
		ext = max(ext, -shift[lane]);
	}
	if (ext)
		eye_sweep(tx, scan, write, strobe, shift, max - ext + 1, max,
			  fail);

	mctl_phy_bit_delay_begin(tx);

	for (lane = 0; lane < scan->lanes; lane++) {
		int width[EYE_BITS_PER_LANE + 1], centre[EYE_BITS_PER_LANE + 1];
		int sum = 0;

		for (bit = 0; bit < EYE_BITS_PER_LANE; bit++) {
			width[bit] = eye_window(fail, BIT(lane * 8 + bit), max,
						&centre[bit]);
			sum += centre[bit];
		}
		width[EYE_DM] = eye_window(fail, EYE_LANE_MASK(lane), max,
					   &centre[EYE_DM]);

		/*
		 * The data mask has no eye of its own here; it follows the lane,
		 * or the average of its bits when they never all pass at once.
		 */
		if (!width[EYE_DM])
			centre[EYE_DM] = sum / EYE_BITS_PER_LANE;

		for (bit = 0; bit <= EYE_DM; bit++) {
			int c = scan->per_bit ? centre[bit] : centre[EYE_DM];
			int w = scan->per_bit ? width[bit] : width[EYE_DM];

			if ((!scan->per_bit || bit != EYE_DM) &&
			    (!w || w < scan->min_width))
				result = false;

			out[lane][bit] = c;
		}

		for (bit = 0; bit < EYE_BITS_PER_LANE; bit++)
			mctl_phy_bit_delay_set(tx, lane, bit, out[lane][bit]);
		mctl_phy_dm_delay_set(tx, lane, out[lane][EYE_DM]);
		mctl_phy_strobe_delay_set(tx, lane, strobe[lane]);

		debug("DRAM: %s lane %u eyes %d %d %d %d %d %d %d %d (%d) at %u %u %u %u %u %u %u %u (%u)\n",
		      tx ? "tx" : "rx", lane,
		      width[0], width[1], width[2], width[3],
		      width[4], width[5], width[6], width[7], width[EYE_DM],
		      out[lane][0], out[lane][1], out[lane][2], out[lane][3],
		      out[lane][4], out[lane][5], out[lane][6], out[lane][7],
		      out[lane][EYE_DM]);
	}

	mctl_phy_bit_delay_commit(tx);

	return result;
}

/* Write the test data with the delays in place now and read it back. */
static bool eye_reads_back(const struct eye_scan *scan)
{
	eye_fill(scan, EYE_WORDS, 0);

	return !eye_test(scan, EYE_WORDS, false);
}

/* Can we leave the test data in memory for the whole receive sweep? */
static bool eye_prepare_rx(const struct eye_scan *scan, struct eye_delays *out)
{
	unsigned int lane;

	if (eye_reads_back(scan))
		return true;

	/*
	 * Bad writes can hide the entire receive eye.  Try centring TX
	 * through the board's RX delays before sweeping RX.
	 */
	debug("DRAM: eye scan, board delays fail, transmit first\n");
	if (eye_scan_dir(true, scan, true, out->tx))
		return eye_reads_back(scan);

	/*
	 * Bad RX delays can hide the transmit eye too.  The sweep restored
	 * DQS.  Restore DQ and DM so each RX point can try a fresh write
	 * with the board's original TX delays.
	 */
	mctl_phy_bit_delay_begin(true);
	for (lane = 0; lane < scan->lanes; lane++)
		eye_set_lane(true, lane, scan->tx_delay[lane]);
	mctl_phy_bit_delay_commit(true);

	return false;
}

bool mctl_phy_eye_scan(const struct eye_scan *scan, struct eye_delays *out)
{
	bool rx_reads_only = eye_prepare_rx(scan, out);

	debug("DRAM: eye scan, receive %s, at least %u steps per %s\n",
	      rx_reads_only ? "on reads alone" : "with writes",
	      scan->min_width, scan->per_bit ? "bit" : "lane");

	if (!eye_scan_dir(false, scan, !rx_reads_only, out->rx))
		return false;

	/* Measure the final TX windows through the centred RX delays. */
	return eye_scan_dir(true, scan, true, out->tx);
}

bool mctl_phy_eye_verify(const struct eye_scan *scan)
{
	return !eye_test(scan, EYE_VERIFY_WORDS, true);
}
