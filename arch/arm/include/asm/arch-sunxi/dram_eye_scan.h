/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * Per data bit eye centring for sunxi DRAM PHYs.
 *
 * (C) Copyright 2026 Jernej Skrabec <jernej.skrabec@gmail.com>
 */

#ifndef _DRAM_EYE_SCAN_H
#define _DRAM_EYE_SCAN_H

#include <linux/types.h>

#define EYE_LANES		4
#define EYE_BITS_PER_LANE	8

/* Index of the data mask (DBI) delay next to a lane's data bits. */
#define EYE_DM			EYE_BITS_PER_LANE

/* Delays of every data bit, plus the data mask, of every byte lane. */
struct eye_delays {
	u8 rx[EYE_LANES][EYE_BITS_PER_LANE + 1];
	u8 tx[EYE_LANES][EYE_BITS_PER_LANE + 1];
};

struct eye_scan {
	/* Byte lanes in use, 2 or 4. */
	unsigned int lanes;
	/* DRAM size in bytes; the upper half is tested as well. */
	unsigned long size;
	/* Narrowest acceptable eye, in delay steps. */
	unsigned int min_width;
	/* Centre every bit on its own, instead of each lane as a whole. */
	bool per_bit;
	/* Board TX delay for each lane, shared by its DQ and DM signals. */
	u8 tx_delay[EYE_LANES];
};

/*
 * Implemented by the DRAM controller driver, which knows its own PHY.
 * Delays are staged between begin() and commit(); nothing reaches the
 * delay chain until commit() hands the staged values over.  The strobe
 * delay of a lane moves the eye of all its bits the other way, which lets
 * the scan look past either end of the data delay range.
 */
u8 mctl_phy_bit_delay_max(bool tx);
u8 mctl_phy_strobe_delay_max(bool tx);
void mctl_phy_bit_delay_begin(bool tx);
void mctl_phy_bit_delay_set(bool tx, unsigned int lane, unsigned int bit,
			    u8 delay);
void mctl_phy_dm_delay_set(bool tx, unsigned int lane, u8 delay);
u8 mctl_phy_strobe_delay_get(bool tx, unsigned int lane);
void mctl_phy_strobe_delay_set(bool tx, unsigned int lane, u8 delay);
void mctl_phy_bit_delay_commit(bool tx);

/*
 * Find the delays that centre every data bit in the region passing a memory
 * test, leave them in the PHY and copy them to @out.  A preliminary TX
 * sweep can recover writes before RX is centred.  Returns false when a
 * required eye is narrower than scan->min_width or no delay works at all.
 */
bool mctl_phy_eye_scan(const struct eye_scan *scan, struct eye_delays *out);

/* Full memory test of both halves, for after the scan's delays are in. */
bool mctl_phy_eye_verify(const struct eye_scan *scan);

#endif
