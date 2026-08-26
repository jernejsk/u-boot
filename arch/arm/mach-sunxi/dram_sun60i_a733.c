// SPDX-License-Identifier: GPL-2.0+
/*
 * A733 DRAM controller driver.
 *
 * (C) Copyright 2026 Jernej Skrabec <jernej.skrabec@gmail.com>
 *
 * The PHY is a Synopsys design that trains itself: firmware runs on the
 * PHY's own microcontroller, and the SoC loads that firmware, describes the
 * board to it in a message block, and then reads back what it made of the
 * training through a mailbox.
 */

#include <init.h>
#include <log.h>
#include <time.h>
#include <asm/io.h>
#include <asm/arch/cpu.h>
#include <asm/arch/dram_dw_helpers.h>
#include <linux/delay.h>
#include <linux/string.h>

/* How long the firmware may take before we call the training failed. */
#define PHY_TRAIN_TIMEOUT_US		10000000

/* The training firmware, built into the SPL. */
extern const u8 a733_phy_imem[];
extern const u8 a733_phy_imem_end[];
extern const u8 a733_dmem_extra[];
extern const u8 a733_dmem_extra_end[];

/* PHY registers are 16 bit wide. */
static void phy_write(uintptr_t reg, u16 val)
{
	writew(val, reg);
}

static u16 phy_read(uintptr_t reg)
{
	return readw(reg);
}

/*
 * Hand the PHY's instruction memory to the APB bus so it can be written, or
 * to the microcontroller so it can run what is in there.
 */
static void mctl_phy_sram_owner(bool microcontroller)
{
	phy_write(PHY_MICRO_CONT_MUX_SEL,
		  microcontroller ? PHY_MICRO_CONT_MUX_SEL_UC
				  : PHY_MICRO_CONT_MUX_SEL_APB);
}

/*
 * Copy the training firmware into the PHY and clear the rest of the window,
 * so the microcontroller does not run whatever was left there.
 */
static bool mctl_phy_load_firmware(void)
{
	size_t len = a733_phy_imem_end - a733_phy_imem;
	uintptr_t dst = PHY_IMEM_BASE;
	size_t i;

	if (!len || len > PHY_IMEM_SIZE) {
		debug("DRAM: PHY firmware is %zu bytes, which cannot be right\n",
		      len);
		return false;
	}

	mctl_phy_sram_owner(false);

	for (i = 0; i < len; i += 2)
		phy_write(dst + i, a733_phy_imem[i] | (a733_phy_imem[i + 1] << 8));

	/* Clear only what is left of the window, not all 64 KiB of it. */
	for (; i < PHY_IMEM_SIZE; i += 2)
		phy_write(dst + i, 0);

	return true;
}

/* How many channels the board populated. */
static unsigned int mctl_channels(const struct dram_para *para)
{
	return para->tpr13 & TPR13_TWO_CHANNELS ? 2 : 1;
}

static bool mctl_ddrc_init(const struct dram_para *para, unsigned int ch,
			   const struct dram_config *config);

/*
 * Bring the DRAM clock up and take the controller and PHY out of reset.  The
 * clock is set once, here: the frequency points differ in what the PHY is
 * told about them, not in what the SoC runs at.
 */
/*
 * None of the DRAM subsystem is clocked out of reset: the PLL it runs from
 * is off, the controller is held in reset, and the PHY has no clock at all,
 * which makes its registers hang the bus rather than answer.
 */
static void mctl_sys_prologue(const struct dram_para *para)
{
	unsigned int n = para->clk / 24;

	clrsetbits_le32(CCU_DRAM_AUX2, BIT(31), CCU_DRAM_AUX2_PREPARE);
	clrbits_le32(CCU_DRAM_AUX1, CCU_DRAM_AUX1_GATE);
	clrbits_le32(CCU_DRAM_AUX1, CCU_DRAM_AUX1_RESET);

	clrbits_le32(CCU_DRAM0_BGR, CCU_DRAM0_BGR_RESET);
	clrbits_le32(CCU_DRAM0_BGR, CCU_DRAM0_BGR_GATE);
	setbits_le32(CCU_DRAM0_BGR, CCU_DRAM0_BGR_RESET);
	setbits_le32(CCU_DRAM0_BGR, CCU_DRAM0_BGR_GATE);

	clrsetbits_le32(DRAM_CCU_CFG, 0x2600, DRAM_CCU_CFG_PREPARE);
	udelay(1);
	clrsetbits_le32(DRAM_CCU_CFG, 0x100, DRAM_CCU_CFG_PREPARE2);

	/* The PLL may not be reprogrammed while anything runs from it. */
	clrbits_le32(CCU_PLL_DDR, CCU_PLL_DDR_ENABLE);
	clrsetbits_le32(CCU_DRAM0_CLK, BIT(31), CCU_DRAM0_CLK_PREPARE);
	udelay(5);

	clrsetbits_le32(CCU_PLL_DDR, ~0xff8f00fdU,
			BIT(24) | CCU_PLL_DDR_N(n));
	setbits_le32(CCU_PLL_DDR, CCU_PLL_DDR_ENABLE | CCU_PLL_DDR_LDO_ENABLE);
	setbits_le32(CCU_PLL_DDR, CCU_PLL_DDR_LOCK_ENABLE);
	udelay(20);
	mctl_await_completion((u32 *)CCU_PLL_DDR, CCU_PLL_DDR_LOCKED,
			      CCU_PLL_DDR_LOCKED);
	setbits_le32(CCU_PLL_DDR, CCU_PLL_DDR_OUTPUT_ENABLE);

	clrsetbits_le32(CCU_DRAM0_CLK, 0x1f,
			CCU_DRAM0_CLK_DIV_DEFAULT | CCU_DRAM0_CLK_PREPARE);
	clrsetbits_le32(CCU_DRAM0_CLK, 0x07000000, CCU_DRAM0_CLK_PREPARE);

	setbits_le32(CCU_DRAM0_BGR, CCU_DRAM0_BGR_RESET);
	setbits_le32(CCU_DRAM0_BGR, CCU_DRAM0_BGR_GATE);

	clrsetbits_le32(CCU_DRAM_AUX2, 0x0f000000, CCU_DRAM_AUX2_VALUE);
	setbits_le32(CCU_DRAM_AUX1, CCU_DRAM_AUX1_RESET);
	setbits_le32(CCU_DRAM_AUX1, CCU_DRAM_AUX1_GATE);
	clrsetbits_le32(CCU_DRAM_AUX0, 0x0f00001f, CCU_DRAM_AUX0_VALUE);

	setbits_le32(CCU_DRAM0_CLK, CCU_DRAM0_CLK_RUN);
	udelay(5);
}

static bool mctl_sys_init(const struct dram_para *para,
			  const struct dram_config *config)
{
	u32 channels = mctl_channels(para);
	unsigned int i;
	u32 val;

	mctl_sys_prologue(para);

	clrbits_le32(DRAM_CCU_CFG, BIT(4) | BIT(2));
	clrbits_le32(DRAM_CCU_CFG, BIT(5) | BIT(3));

	/*
	 * The controller only takes its channel settings while its cores
	 * are held, so they go in with the low bits still clear and the
	 * cores are let go once everything is in place.
	 */
	val = channels == 2 ? DRAM_CCU_CFG_TWO_CHANNELS
			    : DRAM_CCU_CFG_ONE_CHANNEL;
	clrsetbits_le32(DRAM_CCU_CFG, ~DRAM_CCU_CFG_CHANNELS_MASK,
			val & ~DRAM_CCU_CFG_CORES);

	val = 0;
	if (channels == 2)
		val |= DRAM_CCU_TYPE_TWO_CHANNELS;
	if (para->type == SUNXI_DRAM_TYPE_LPDDR5)
		val |= DRAM_CCU_TYPE_LPDDR5;
	clrsetbits_le32(DRAM_CCU_TYPE, 3, val);

	for (i = 0; i < DRAM_CCU_UNK_000_COUNT; i++)
		writel(DRAM_CCU_UNK_000_VALUE, DRAM_CCU_UNK_000(i));

	writel(DRAM_CCU_UNK_02C_VALUE, DRAM_CCU_UNK_02C);

	for (i = 0; i < MCTL_CHANNEL_COUNT; i++) {
		writel(DRAM_CCU_CLK_ENABLE, DRAM_CCU_CLK(i));
		writel(DRAM_CCU_CLK_RELEASE, DRAM_CCU_CLK(i));
		writel(DRAM_CCU_CLK_LIMIT_VALUE, DRAM_CCU_CLK_LIMIT(i));
	}

	setbits_le32(SYS_DRAM_GATE, SYS_DRAM_GATE_ON);

	/* Everything the memory runs on needs this long to settle. */
	udelay(10000);

	setbits_le32(CCU_DRAM_GATE, CCU_DRAM_GATE_ENABLE);
	udelay(10);

	return true;
}

/*
 * The controller cores are held after they are programmed, and only start
 * once this lets them go.
 */
static void mctl_sys_release_reset(const struct dram_para *para)
{
	u32 val = mctl_channels(para) == 2 ? DRAM_CCU_CFG_CORE_RESET_2CH
					   : DRAM_CCU_CFG_CORE_RESET;

	clrsetbits_le32(DRAM_CCU_CFG, BIT(4), val);
	clrsetbits_le32(DRAM_CCU_CFG, BIT(0), BIT(1));
	udelay(1);
	setbits_le32(DRAM_CCU_CFG, DRAM_CCU_CFG_RESET_RELEASE);
	udelay(1);
}

/* Let the configured cores run, in the order the hardware wants. */
static void mctl_sys_release_cores(void)
{
	setbits_le32(DRAM_CCU_CFG, BIT(4) | BIT(2));
	setbits_le32(DRAM_CCU_CFG, BIT(1));
	setbits_le32(DRAM_CCU_CFG, BIT(1) | BIT(0));
}

static void mctl_write(unsigned int ch, u32 off, u32 val)
{
	writel(val, MCTL_BASE(ch) + off);
}

static void mctl_rmw(unsigned int ch, u32 off, u32 keep, u32 set)
{
	clrsetbits_le32(MCTL_BASE(ch) + off, ~keep, set);
}

/*
 * The controller side of one channel: how it is wired, and the handover
 * that leaves the DRAM initialised with the mode registers it was given.
 * Both channels of a two channel board are told exactly the same thing.
 */
/*
 * Two settings the wrapper only takes once its cores are running: what
 * kind of memory hangs off the channel, and how its queue is arbitrated.
 */
static void mctl_com_settle_channel(unsigned int ch)
{
	mctl_write(ch, MCTL_DEVICE_CFG, MCTL_DEVICE_CFG_LPDDR5);
	mctl_write(ch, MCTL_QUEUE_CFG, MCTL_QUEUE_CFG_VALUE);
}

static bool mctl_com_init_channel(const struct dram_para *para,
				  const struct dram_config *config,
				  unsigned int ch)
{
	unsigned int n;

	mctl_write(ch, MCTL_UNK_380, 0x80013414);

	for (n = 0; n < MCTL_DDRC_COUNT; n++)
		writel(MCTL_DDRC_ENABLE_ALL,
		       MCTL_DDRC_BASE(ch, n) + MCTL_DDRC_ENABLE);

	mctl_write(ch, MCTL_BUS_WIDTH,
		   para->para2 & PARA2_BUS_FULL_WIDTH ? MCTL_BUS_WIDTH_FULL
						      : MCTL_BUS_WIDTH_HALF);

	mctl_rmw(ch, MCTL_UNK_010, 0xfffffeff, 0x00000001);
	mctl_rmw(ch, MCTL_UNK_18c, 0xffffffc0, 0);
	mctl_rmw(ch, MCTL_PORT_CTL, 0xffffff00, MCTL_PORT_CTL_HOLD);
	mctl_rmw(ch, MCTL_UNK_508, 0xffff7fff, 0xc0000000);
	mctl_rmw(ch, MCTL_UNK_280, 0xdfffffff, 0x80000000);
	mctl_rmw(ch, MCTL_UNK_288, 0xffffffff, 0x00000001);
	mctl_rmw(ch, MCTL_UNK_300, 0xff00ff00, 0x00c000c0);
	mctl_rmw(ch, MCTL_UNK_308, 0xffffffff, 0x00000001);
	mctl_write(ch, MCTL_UNK_500, 0);
	mctl_rmw(ch, MCTL_UNK_518, 0x00fffffe, 0x25000000);
	mctl_rmw(ch, MCTL_UNK_208, 0xffffffff, 0x00000001);
	mctl_rmw(ch, MCTL_OPERATION, 0xfffcffff, MCTL_OPERATION_IDLE);

	if (!mctl_ddrc_init(para, ch, config))
		return false;

	/* Quasi dynamic registers may only be written while this is low. */
	mctl_rmw(ch, MCTL_QUASI_DYNAMIC_GATE, (u32)~MCTL_QUASI_DYNAMIC_OPEN, 0);

	/*
	 * The controller is only configured here, never started: while the
	 * PHY trains, its own sequencer drives the memory, and a controller
	 * driving the same bus would fight it.  Starting it is what
	 * mctl_post_train() does, once training is over.
	 */

	return true;
}

static bool mctl_com_init(const struct dram_para *para,
			  const struct dram_config *config)
{
	unsigned int ch;

	for (ch = 0; ch < mctl_channels(para); ch++)
		if (!mctl_com_init_channel(para, config, ch))
			return false;

	return true;
}

/*
 * The rate a frequency point runs the controller at.  A board divides its
 * own clock down for each point, and says by how much in TPR2, one nibble
 * per point.
 */
static unsigned int mctl_ddrc_freq(const struct dram_para *para, unsigned int n)
{
	unsigned int divider = ((para->tpr2 >> (n * 8)) & 0x1f) + 1;

	return para->clk / divider;
}

/*
 * How many clocks of a given rate a span of nanoseconds takes, rounded up
 * the way every timing in the tables below is.
 */
static u32 mctl_ns_to_clk(u32 ns, unsigned int freq_mhz)
{
	return DIV_ROUND_UP(ns * freq_mhz, 1000);
}

/*
 * What the memory needs, at one frequency point.  Every field is a JEDEC
 * span in nanoseconds turned into clocks of that point's rate, with the
 * floor the controller insists on.  The names are the offsets they end up
 * in, because what the controller calls them is not documented.
 */
struct mctl_ddrc_timings {
	u32	t_34, t_38, t_3c, t_40, t_44, t_48, t_4c, t_50;
	u32	t_6c, t_70, t_74, t_78, t_7c, t_80, t_84, t_88, t_8c;
	u32	t_94, t_98, t_9c, t_a0, t_a4, t_ac, t_b0, t_b4, t_b8, t_bc;
	u32	t_c0, t_c4, t_c8, t_cc, t_d0, t_d4, t_d8;
	u32	t_e0, t_e4, t_e8, t_ec, t_f0, t_f4, t_f8, t_fc;
	u32	t_100, t_104, t_108, t_10c, t_110, t_114, t_118, t_11c;
	u32	wl, rl, u4, u5;
};

static void mctl_ddrc_compute(const struct dram_para *para, unsigned int freq,
			      struct mctl_ddrc_timings *t)
{
	bool long_latency = para->tpr10 & BIT(31);

	t->wl = long_latency ? 14 : 13;
	t->rl = long_latency ? 22 : 21;

	t->t_c8	 = mctl_ns_to_clk(20, freq);
	t->t_84	 = max(mctl_ns_to_clk(5, freq), 3u);
	t->t_cc	 = max(mctl_ns_to_clk(5, freq), 2u);
	t->t_9c	 = max(mctl_ns_to_clk(18, freq), 2u);
	t->t_c4	 = max(mctl_ns_to_clk(7, freq), 3u);
	t->t_f4	 = max(mctl_ns_to_clk(long_latency ? 14 : 12, freq), 4u);
	t->t_114 = mctl_ns_to_clk(8, freq);
	t->t_118 = max(t->t_114, 2u);
	t->t_100 = t->t_118;
	t->t_104 = max(mctl_ns_to_clk(21, freq), 2u);
	t->t_f8	 = max(mctl_ns_to_clk(42, freq), 3u);
	t->t_98	 = t->t_f8 + t->t_104;
	t->t_c0	 = mctl_ns_to_clk(3906, freq) >> 5;
	t->t_8c	 = (t->t_c0 * 9) >> 5;
	t->t_f0	 = mctl_ns_to_clk(380, freq);
	t->t_110 = t->t_f0 + t->t_118;
	t->t_50	 = mctl_ns_to_clk(260, freq);
	t->t_94	 = mctl_ns_to_clk(90, freq);
	t->t_80	 = mctl_ns_to_clk(3, freq);
	t->t_78	 = t->t_80 + 7;
	t->t_48	 = t->t_cc + 1;
	t->t_d0	 = mctl_ns_to_clk(10, freq) + 1;
	t->t_34	 = t->t_d0;
	t->t_88	 = max(mctl_ns_to_clk(15, freq), 2u);
	t->t_e0	 = mctl_ns_to_clk(6000, freq) + 10;
	t->t_6c	 = mctl_ns_to_clk(30, freq);
	t->t_108 = max(t->t_6c, 4u);
	t->t_70	 = max(mctl_ns_to_clk(50, freq), 3u);
	t->t_44	 = max(mctl_ns_to_clk(7, freq), 4u) + 9;
	t->t_4c	 = DIV_ROUND_UP(mctl_ns_to_clk(200000, freq), 1024);
	t->t_d8	 = t->wl * 4 - 5;
	t->t_ec	 = t->rl + 10;
	t->t_3c	 = t->t_ec;
	t->t_7c	 = t->wl + 5;
	t->t_40	 = t->wl + 1;
	t->t_e8	 = t->wl + 3;
	t->t_bc	 = t->t_f4 + 11;
	t->t_11c = t->t_c8 + 11 + t->wl;
	t->t_fc	 = t->t_100 + max(t->t_114, 4u) + t->wl + 6;
	t->t_d4	 = max(t->t_114, 4u) + 7 + t->rl + 4;
	t->t_ac	 = (mctl_ns_to_clk(1, freq) >> 2) + 11;
	t->t_74	 = (mctl_ns_to_clk(1, freq) >> 2) + 2 + t->t_e8;
	t->t_b0	 = 12;
	t->t_a0	 = 4;
	t->t_38	 = 16;
	t->t_b4	 = 2;
	t->t_10c = 10;
	t->t_e4	 = 3;
	t->t_b8	 = 2;
	t->t_a4	 = 7;
	t->u4	 = 10;
	t->u5	 = max(mctl_ns_to_clk(40, freq), 8u);
}

static void ddrc_write(unsigned int ch, unsigned int n, u32 off, u32 val)
{
	writel(val, MCTL_DDRC_BASE(ch, n) + off);
}

static void ddrc_rmw(unsigned int ch, unsigned int n, u32 off, u32 keep, u32 set)
{
	clrsetbits_le32(MCTL_DDRC_BASE(ch, n) + off, ~keep, set);
}

/* Everything one frequency point needs to know about the memory. */
static void mctl_ddrc_bank_init(const struct dram_para *para, unsigned int ch,
				unsigned int n)
{
	struct mctl_ddrc_timings t;

	mctl_ddrc_compute(para, mctl_ddrc_freq(para, n), &t);

	ddrc_write(ch, n, 0x000, t.t_f8 | t.t_8c << 8 | t.t_c8 << 16 |
			  t.t_ec << 24);
	ddrc_write(ch, n, 0x004, t.t_98 | t.t_100 << 8 | t.t_c4 << 16);
	ddrc_write(ch, n, 0x008, t.t_bc | t.t_e8 << 8 | t.wl << 16 |
			  t.t_a4 << 24);
	ddrc_write(ch, n, 0x00c, t.t_d4 | t.t_fc << 8 | t.u4 << 16);
	ddrc_write(ch, n, 0x010, t.t_104 | t.t_cc << 8 | t.t_a0 << 16 |
			  t.t_9c << 24);
	ddrc_write(ch, n, 0x014, t.t_d0 | t.t_88 << 8 | t.t_84 << 16 |
			  t.t_b8 << 24);
	ddrc_write(ch, n, 0x018, t.t_c4 + 2);
	ddrc_write(ch, n, 0x01c, t.t_80);
	ddrc_write(ch, n, 0x024, t.t_44 | t.t_48 << 8 | BIT(17));
	ddrc_write(ch, n, 0x030, t.t_e4 << 16);
	ddrc_write(ch, n, 0x034, t.t_b4 | t.t_38 << 16 | t.t_10c << 24);
	ddrc_write(ch, n, 0x038, t.t_110 | t.u5 << 16);
	ddrc_write(ch, n, 0x05c, t.t_34 | t.t_4c << 16);
	ddrc_write(ch, n, 0x060, t.t_b0 | t.t_7c << 8 | t.t_40 << 16);
	ddrc_write(ch, n, 0x064, t.t_118 | t.t_3c << 8);
	ddrc_write(ch, n, 0x078, 0x00556262);
	ddrc_write(ch, n, 0x080, 0);

	ddrc_rmw(ch, n, 0xd00, (u32)~BIT(0), BIT(0));
	ddrc_rmw(ch, n, 0xd04, 0xffff0000, t.t_ac | t.t_78 << 8);
	ddrc_rmw(ch, n, 0xd08, 0xffff0000, t.t_11c | t.t_74 << 8);
	ddrc_write(ch, n, 0xd0c, 0x00400005);

	ddrc_write(ch, n, 0x580, 0x03000217 | t.t_d8 << 16);
	ddrc_write(ch, n, 0x584, 0x00070303);
	ddrc_write(ch, n, 0x588, 0x00180017 | t.t_d8 << 8);
	ddrc_write(ch, n, 0x590, 0x10080411);
	ddrc_write(ch, n, 0x594, 0x040c000f);
	ddrc_write(ch, n, 0x5a0, 0x00020202);
	ddrc_write(ch, n, 0x5a4, 0x00000201);
	ddrc_write(ch, n, 0x5a8, 0x001c0003);
	ddrc_write(ch, n, 0x5ac, 0x005800a0);
	ddrc_write(ch, n, 0x5b0, 0x00000097);
	ddrc_write(ch, n, 0x5b8, 0x00000147);

	ddrc_rmw(ch, n, 0x600, 0x7fff0000, t.t_c0);
	ddrc_rmw(ch, n, 0x604, 0xf000f000, t.t_f0 | t.t_f0 << 16);
	ddrc_rmw(ch, n, 0x608, 0x0000ffff, t.t_94 << 16 | t.t_114 << 24);
	ddrc_rmw(ch, n, 0x650, 0xfffff000, t.t_50);

	ddrc_write(ch, n, 0x800, t.t_e0 | t.t_108 << 16);
	ddrc_write(ch, n, 0x804, 0x00000100 | t.t_70 << 20);
	ddrc_write(ch, n, 0x808, t.t_6c);
	ddrc_write(ch, n, 0xa80, 0x00001f74);
	ddrc_write(ch, n, 0xb00, 0x07c0c3e2);
	ddrc_write(ch, n, 0xb04, 0x1024100a);
	ddrc_write(ch, n, 0xb08, 0x00000033);
	ddrc_write(ch, n, 0xb80, 0x00170000);
}

/*
 * The refresh windows the memory needs, which the controller keeps in the
 * quarter rate domain of the first frequency point rather than per point.
 */
static void mctl_refresh_init(const struct dram_para *para, unsigned int ch)
{
	unsigned int freq = mctl_ddrc_freq(para, 0) / 4;
	u32 lo = (mctl_ns_to_clk(2000000, freq) >> 10) + 1;
	u32 hi = (mctl_ns_to_clk(2000, freq) >> 10) + 1;

	/*
	 * The training firmware brings the memory up, so the controller is
	 * told to skip doing it and to wait in self refresh instead.
	 */
	clrsetbits_le32(MCTL_BASE(ch) + MCTL_REFRESH, ~MCTL_REFRESH_KEEP,
			(lo & 0xffff) | hi << 16 | MCTL_REFRESH_SKIP_INIT);

	clrbits_le32(MCTL_BASE(ch) + MCTL_OPERATION, BIT(0));
}

static void mctl_program_open(unsigned int ch)
{
	mctl_write(ch, MCTL_PROGRAM, MCTL_PROGRAM_OPEN);
}

static bool mctl_program_commit(unsigned int ch)
{
	u32 tmo = timer_get_us() + 1000;

	mctl_write(ch, MCTL_PROGRAM, MCTL_PROGRAM_COMMIT);

	while (!(readl(MCTL_BASE(ch) + MCTL_PROGRAM_ACK) &
		 MCTL_PROGRAM_ACK_DONE))
		if (timer_get_us() > tmo) {
			debug("DRAM: channel %u never took its settings\n", ch);
			return false;
		}

	mctl_write(ch, MCTL_PROGRAM, MCTL_PROGRAM_OPEN);

	return true;
}

static void addrmap_write(unsigned int ch, unsigned int n, u32 val)
{
	writel(val, MCTL_ADDRMAP(ch) + MCTL_ADDRMAP_REG(n));
}

/*
 * Which address bit selects what, worked out from how the memory turned
 * out to be built.  The first column bits are left as they come out of
 * reset, and the rank bit is dealt with elsewhere.
 */
static bool mctl_addrmap_init(const struct dram_para *para, unsigned int ch,
			      const struct dram_config *config)
{
	unsigned int bank = PARA1_BANK_CODE(para->para1);
	unsigned int width = PARA2_WIDTH_BITS(para->para2);
	unsigned int col = config->cols;
	unsigned int rank = config->ranks;
	unsigned int spread = rank + bank + col;
	unsigned int row_base = spread - 6;
	unsigned int bank_group, rank_row;

	mctl_program_open(ch);
	if (rank != 2) {
		debug("DRAM: no address map for %u ranks\n", rank);
		return false;
	}

	bank_group = col - 3 + rank;
	rank_row = rank + width;

	addrmap_write(ch, 1, (spread + 8) |
			     MCTL_ADDRMAP_UNUSED_6BIT << 8);
	addrmap_write(ch, 3, bank_group | bank_group << 8 |
			     MCTL_ADDRMAP_UNUSED_6BIT << 16);
	addrmap_write(ch, 4, 1 | 1 << 8);
	addrmap_write(ch, 5, rank | rank << 8 | rank << 16 |
			     MCTL_ADDRMAP_UNUSED_5BIT << 24);
	addrmap_write(ch, 6, rank << 8 | rank << 16 | rank << 24);
	addrmap_write(ch, 7, rank_row | rank_row << 8 |
			     MCTL_ADDRMAP_UNUSED_5BIT << 16 |
			     MCTL_ADDRMAP_UNUSED_5BIT << 24);
	addrmap_write(ch, 8, row_base * 0x01010101);
	addrmap_write(ch, 9, row_base * 0x01010101);
	addrmap_write(ch, 10, row_base * 0x01010101);
	addrmap_write(ch, 11, row_base | row_base << 8);
	addrmap_write(ch, 12, 3);

	mctl_write(ch, MCTL_UNK_220, MCTL_UNK_220_LPDDR5);
	mctl_write(ch, MCTL_UNK_224, 0);

	return mctl_program_commit(ch);
}

/*
 * Program every frequency point the board uses, each with the timings that
 * suit the rate it runs at, and then how the memory is addressed.
 */
static bool mctl_ddrc_init(const struct dram_para *para, unsigned int ch,
			   const struct dram_config *config)
{
	unsigned int points = para->tpr13 & TPR13_TRAIN_ALL_PSTATES ?
			      MCTL_DDRC_COUNT : 1;
	unsigned int n;

	for (n = 0; n < points; n++)
		mctl_ddrc_bank_init(para, ch, n);

	mctl_refresh_init(para, ch);

	return mctl_addrmap_init(para, ch, config);
}

/*
 * The PHY's clock comes from a table with a row per rate band, holding the
 * pair of values its phase locked loop and its interface clock want.
 */
struct phy_clk_band {
	u16	up_to;
	u16	pll;
	u16	dfi_clk;
	u16	rate;
};

static const struct phy_clk_band phy_clk_bands[] = {
	{  358, 0x502, 0x123e, 0x6823 }, {  424, 0x502, 0x123e, 0x4823 },
	{  521, 0x402, 0x123e, 0x2823 }, {  625, 0x302, 0x123e, 0x0827 },
	{  716, 0x502, 0x123e, 0x6957 }, {  848, 0x502, 0x123e, 0x4957 },
	{ 1042, 0x402, 0x123e, 0x2957 }, { 1250, 0x302, 0x123e, 0x095b },
	{ 1430, 0x502, 0x123e, 0x6a8b }, { 1696, 0x502, 0x123e, 0x4a8b },
	{ 2084, 0x402, 0x123e, 0x2a8b }, { 2500, 0x302, 0x123e, 0x0a8f },
	{ 2700, 0x701, 0x1c3e, 0x4e8f }, {    0, 0x601, 0x1c3e, 0x2e8f },
};

static const struct phy_clk_band *mctl_phy_clk_band_for(unsigned int clk)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(phy_clk_bands) - 1; i++)
		if (clk <= phy_clk_bands[i].up_to)
			return &phy_clk_bands[i];

	return &phy_clk_bands[ARRAY_SIZE(phy_clk_bands) - 1];
}

/*
 * What the PHY wants set before its firmware runs: how fast it is clocked,
 * how hard its lanes drive, what they sample against, and the pattern the
 * training drives across the bus.
 */
static bool mctl_phy_static_config(const struct dram_para *para)
{
	const struct phy_clk_band *band = mctl_phy_clk_band_for(para->clk);
	bool all_pstates = para->tpr13 & TPR13_TRAIN_ALL_PSTATES;
	unsigned int i;

	if (para->type != SUNXI_DRAM_TYPE_LPDDR5) {
		debug("DRAM: no PHY settings for type %u\n", para->type);
		return false;
	}

	phy_write(PHY_MASTER_BASE + PHY_MASTER_PLL, band->pll);
	phy_write(PHY_MASTER_BASE + PHY_MASTER_DFI_CLK, band->dfi_clk);
	phy_write(PHY_MASTER_BASE + PHY_MASTER_CHANNELS,
		  para->tpr13 & TPR13_TWO_CHANNELS ? PHY_MASTER_CHANNELS_TWO
						   : PHY_MASTER_CHANNELS_ONE);
	phy_write(PHY_MASTER_BASE + 0x0c0, 0x0002);
	phy_write(PHY_MASTER_BASE + 0x110, 0x0101);
	phy_write(PHY_MASTER_BASE + 0x14a, 0x0001);
	phy_write(PHY_MASTER_BASE + 0x17a, 0x00ff);
	phy_write(PHY_MASTER_BASE + 0x600, 0x0808);
	phy_write(PHY_MASTER_BASE + 0x602, 0x0003);
	phy_write(PHY_MASTER_BASE + 0x604, 0x0026);
	phy_write(PHY_MASTER_BASE + 0x606, 0x0009);
	phy_write(PHY_MASTER_BASE + 0x616, 0x0000);
	phy_write(PHY_MASTER_BASE + 0x650, 0x0000);


	for (i = 0; i < PHY_VREF_COUNT; i++) {
		uintptr_t base = PHY_MSGBLOCK_BLOCK_BASE + i * PHY_MSGBLOCK_STRIDE;

		phy_write(base + PHY_VREF_DQ0, PHY_VREF_LPDDR5);
		phy_write(base + PHY_VREF_DQ1, PHY_VREF_LPDDR5);
		phy_write(base + PHY_VREF_CA, PHY_VREF_LPDDR5);
	}

	for (i = 0; i < PHY_DBYTE_COUNT; i++) {
		phy_write(PHY_DBYTE(i) + PHY_DBYTE_DRIVE,
			  i & 1 ? PHY_DBYTE_DRIVE_ODD : PHY_DBYTE_DRIVE_EVEN);
		phy_write(PHY_DBYTE(i) + PHY_DBYTE_UNK_126, 0x0000);
	}

	/* The pattern the training drives, and the gaps between its bursts. */
	phy_write(PHY_PPGC_BASE + 0x10c, 0x0000);
	phy_write(PHY_PPGC_BASE + 0x242, all_pstates ? 0x0002 : 0x0000);
	phy_write(PHY_PPGC_BASE + 0x1e2, 0x6000);
	phy_write(PHY_PPGC_BASE + 0x1e4, 0x00a9);
	phy_write(PHY_PPGC_BASE + 0x1e6, 0x8000);
	phy_write(PHY_PPGC_BASE + 0x1e8, all_pstates ? 0x5555 : 0x0005);
	phy_write(PHY_PPGC_BASE + 0x1ea, 0x4000);
	phy_write(PHY_PPGC_BASE + 0x1ec, all_pstates ? 0x2222 : 0x0002);
	phy_write(PHY_PPGC_BASE + 0x1ee, 0xf000);
	phy_write(PHY_PPGC_BASE + 0x1f2, 0x6000);
	phy_write(PHY_PPGC_BASE + 0x1f4, 0x00a9);
	phy_write(PHY_PPGC_BASE + 0x1f6, 0x8000);
	phy_write(PHY_PPGC_BASE + 0x1f8, 0x0000);
	phy_write(PHY_PPGC_BASE + 0x1fa, 0x4000);
	phy_write(PHY_PPGC_BASE + 0x1fc, 0x0000);
	phy_write(PHY_PPGC_BASE + 0x1fe, 0xf000);

	/* A lone write into a block nothing else here touches. */
	phy_write(PHY_SEQ_BASE + PHY_UNK_AA2_1FE, 0x000f);

	phy_write(PHY_APBONLY_BASE + 0x06c, 0x0000);

	return true;
}

/* The part of the message block that is the same on every board. */
extern const u8 a733_msgblock_tail[];
extern const u8 a733_msgblock_tail_end[];

/*
 * The memory behind the message block commits writes a whole word at a
 * time: a halfword whose neighbour is never written does not land.  So the
 * block is assembled here and written out in one sequential pass, which
 * gives every word both its halves.
 */
static void msg_write(u16 *block, u32 off, u16 val)
{
	if (off < PHY_MSG_SIZE)
		block[off / 2] = val;
}

static void msg_flush(const u16 *block)
{
	u32 off;

	for (off = 0; off < PHY_MSG_SIZE; off += 2)
		phy_write(PHY_DMEM_BASE + off, block[off / 2]);
}

/*
 * What the firmware is asked to do with each frequency point: the first one
 * it trains carries the full sequence, the rest follow on from it.
 */
static u16 mctl_msg_sequence_ctrl(const struct dram_para *para,
				  unsigned int pstate)
{
	static const u16 per_pstate[PHY_PSTATE_COUNT] = {
		0xa0, 0x91, 0x82, 0x83
	};

	if (!(para->tpr13 & TPR13_TRAIN_ALL_PSTATES))
		return MSG_SEQUENCE_SINGLE_POINT;

	return per_pstate[pstate];
}

/*
 * The rate a point is trained at.  A board can scale the points down from
 * its own clock with a divider per point, and the firmware will not train
 * below 1600.
 */
static u16 mctl_msg_dram_freq(const struct dram_para *para, unsigned int pstate)
{
	u32 freq = (para->clk & 0x7fff) << 1;
	u32 ratio = (para->tpr2 >> (pstate * 8)) & 0x1f;

	if (ratio)
		freq = freq * PHY_PSTATE_COUNT / (ratio + 1);

	return max_t(u32, freq, 0x640);
}

/* Which chip selects are populated, and how wide the memory is. */
static u16 mctl_msg_cs_present(const struct dram_para *para)
{
	if (para->para2 & PARA2_DUAL_RANK)
		return para->para2 & PARA2_BUS_FULL_WIDTH ? 0x310 : 0x110;

	return para->para2 & PARA2_BUS_FULL_WIDTH ? 0x320 : 0x120;
}

static u16 mctl_msg_channels(const struct dram_para *para)
{
	if (!(para->tpr13 & TPR13_TWO_CHANNELS))
		return 0;

	return para->para2 & PARA2_BUS_FULL_WIDTH ? 3 : 1;
}

/* A mode register value goes to both ranks, so write it into both bytes. */
static void msg_write_mr(u16 *block, u32 off, u32 value)
{
	u16 both = (value & 0xff) | ((value & 0xff) << 8);

	msg_write(block, off, both);
	msg_write(block, off + 2, both);
}

/* MR17 carries a different value for each rank. */
static void msg_write_mr17(u16 *block, u32 off, u32 value)
{
	u16 both = value | value << 8 | 0x2800;

	msg_write(block, off, both);
	msg_write(block, off + 2, both);
}

/*
 * The mode registers the memory is to be programmed with, and the reference
 * voltage it samples against.  Two dimensional training takes its voltages
 * from a pair of their own; nothing does yet, so the one dimensional values
 * are used.
 */
static void mctl_msg_write_mode_registers(u16 *block,
					   const struct dram_para *para)
{
	msg_write_mr(block, MSG_MR_BASE + 0x00, para->mr1);
	msg_write_mr(block, MSG_MR_BASE + 0x04, para->mr2);
	msg_write_mr(block, MSG_MR_BASE + 0x08, para->mr3);
	msg_write(block, MSG_MR_BASE + 0x0c, 0x5454);
	msg_write(block, MSG_MR_BASE + 0x0e, 0x5454);
	msg_write_mr(block, MSG_MR_BASE + 0x10, para->mr11);
	msg_write_mr(block, MSG_MR_BASE + 0x14, para->mr12);
	msg_write_mr(block, MSG_MR_BASE + 0x18, para->mr13);

	msg_write_mr(block, MSG_VREF_BASE + 0x00, para->mr14);
	msg_write_mr(block, MSG_VREF_BASE + 0x04, para->mr14);

	msg_write_mr(block, MSG_MR_TAIL, para->mr16);
	msg_write_mr17(block, MSG_MR_TAIL + 0x04, para->mr17);
	msg_write_mr(block, MSG_MR_TAIL + 0x08, 0x1c);
	msg_write_mr(block, MSG_MR_TAIL + 0x0c, 0x10);
	msg_write_mr(block, MSG_MR_TAIL + 0x10, 0x02);
	msg_write_mr(block, MSG_MR22, para->mr22);
	msg_write(block, MSG_MR22 + 0x14, 0x0404);
	msg_write(block, MSG_MR22 + 0x16, 0x0404);
}

/*
 * Describe the board to the training firmware: the rates it should train,
 * the mode register values the memory wants, and how it is wired.  This is
 * rebuilt for every frequency point, because the point's own rate and the
 * command sequence it should run are part of it.
 */
/*
 * Every point but the first is trained twice, once against the eye the
 * firmware measures itself, if the board asks for it.
 */
static u16 mctl_msg_train_2d(const struct dram_para *para, unsigned int pstate)
{
	if (!pstate || !(para->tpr10 & BIT(29)))
		return 0;

	return para->tpr13 & TPR13_TRAIN_ALL_PSTATES ? 1 : 0;
}

static unsigned int mctl_msg_write_latency(const struct dram_para *para)
{
	return para->tpr10 & BIT(31) ? 14 : 13;
}

static bool mctl_phy_write_message_block(const struct dram_para *para,
					 const struct dram_config *config,
					 unsigned int pstate)
{
	size_t tail = a733_msgblock_tail_end - a733_msgblock_tail;
	size_t i;

	if (tail != 0x536) {
		debug("DRAM: message block tail is %zu bytes, expected 0x536\n",
		      tail);
		return false;
	}

	u16 block[PHY_MSG_SIZE / 2];

	mctl_phy_sram_owner(false);

	memset(block, 0, sizeof(block));

	msg_write(block, MSG_SEQUENCE_CTRL, mctl_msg_sequence_ctrl(para, pstate));
	msg_write(block, MSG_DRAM_FREQ, mctl_msg_dram_freq(para, pstate));

	msg_write(block, MSG_PLL_BYPASS, 4);
	msg_write(block, MSG_DRAM_TYPE, 4);
	msg_write(block, MSG_HDT_CTRL, MSG_HDT_CTRL_QUIET);
	msg_write(block, MSG_PHY_CFG, 2);
	msg_write(block, MSG_UNK_010, (para->tpr10 >> 16) & 0x1fff);
	msg_write(block, MSG_X16_PRESENT, para->tpr10 & BIT(31) ? 0xf : 0);
	msg_write(block, MSG_CS_PRESENT, mctl_msg_cs_present(para));
	msg_write(block, MSG_MISC, para->tpr13 & TPR13_TWO_CHANNELS ?
				   0x1000 : 0);
	msg_write(block, MSG_CHANNELS, mctl_msg_channels(para));

	mctl_msg_write_mode_registers(block, para);

	msg_write(block, MSG_UNK_0ca, MSG_UNK_0ca_VALUE);
	msg_write(block, MSG_UNK_0cc, MSG_UNK_0ca_VALUE);
	msg_write(block, MSG_TRAIN_2D, mctl_msg_train_2d(para, pstate));
	msg_write(block, MSG_UNK_0e8, MSG_UNK_0e8_VALUE);
	msg_write(block, MSG_UNK_0ea, MSG_UNK_0ea_VALUE);

	if (para->tpr13 & TPR13_TRAIN_ALL_PSTATES) {
		msg_write(block, MSG_ACSM_START, MSG_ACSM_START_BASE +
			  pstate * MSG_ACSM_PSTATE_STRIDE);
		msg_write(block, MSG_ACSM_END, MSG_ACSM_END_BASE +
			  pstate * MSG_ACSM_PSTATE_STRIDE);
	}

	msg_write(block, MSG_UNK_100, MSG_UNK_100_VALUE);
	/* Both are counted from the write latency the memory runs with. */
	msg_write(block, MSG_UNK_102, (mctl_msg_write_latency(para) * 4 - 1) << 8);
	msg_write(block, MSG_UNK_104, mctl_msg_write_latency(para) * 4 - 5);
	msg_write(block, MSG_UNK_408, 0x0500);
	msg_write(block, MSG_UNK_424, 0x715d);
	msg_write(block, MSG_UNK_426, 0x00ce);
	msg_write(block, MSG_UNK_43a, 4);
	msg_write(block, MSG_UNK_45a, 4);

	for (i = 0; i < tail; i += 2)
		msg_write(block, PHY_DMEM_STATIC_TAIL + i,
			  a733_msgblock_tail[i] |
			  (a733_msgblock_tail[i + 1] << 8));

	msg_flush(block);

	for (i = PHY_MSG_SIZE; i < PHY_DMEM_SIZE; i += 2)
		phy_write(PHY_DMEM_BASE + i, 0);

	return true;
}

/*
 * Wait for the firmware to send a mail and return what it says.  The
 * firmware raises a flag, the SoC reads the two halves of the message, and
 * then acknowledges so the firmware may carry on.
 */
static bool mctl_phy_get_mail(u32 *mail)
{
	unsigned long tmo = timer_get_us() + PHY_TRAIN_TIMEOUT_US;

	while (phy_read(PHY_UCT_WRITE_PROT) & PHY_UCT_WRITE_PROT_MAIL_READY)
		if (timer_get_us() > tmo)
			return false;

	/*
	 * The mail itself is the low half; the other register carries what
	 * the firmware is streaming alongside it, which is only of interest
	 * while debugging.
	 */
	*mail = phy_read(PHY_UCT_WRITE_ONLY_SHADOW);

	phy_write(PHY_DCT_WRITE_PROT, 0);

	tmo = timer_get_us() + PHY_TRAIN_TIMEOUT_US;
	while (!(phy_read(PHY_UCT_WRITE_PROT) & PHY_UCT_WRITE_PROT_MAIL_READY))
		if (timer_get_us() > tmo)
			return false;

	phy_write(PHY_DCT_WRITE_PROT, PHY_DCT_WRITE_PROT_ACK);

	return true;
}

/*
 * Let the microcontroller run, and read what it has to say until it reports
 * how the training went.  The firmware talks as it works, so a mail that is
 * neither the completion nor a failure is one of those remarks and the next
 * one is what matters.  There is nothing to retry here either way: the
 * firmware does its own retries before it answers.
 */
static bool mctl_phy_train_pstate(unsigned int pstate)
{
	unsigned long tmo = timer_get_us() + PHY_TRAIN_TIMEOUT_US;
	u32 mail;

	/* Each point may take seconds; the clock restarts with every mail. */

	mctl_phy_sram_owner(true);

	/*
	 * The sequencer runs on its own clock: without it the firmware
	 * starts and reports, but nothing ever reaches the memory.
	 */
	phy_write(PHY_UC_CLK_ENABLES, PHY_UC_CLK_ENABLES_ALL);

	phy_write(PHY_MICRO_RUN, PHY_MICRO_RUN_HELD);
	phy_write(PHY_MICRO_RUN, PHY_MICRO_RUN_STALLED);
	phy_write(PHY_MICRO_RUN, PHY_MICRO_RUN_GO);

	/* Open the mailbox before waiting on anything to arrive in it. */
	phy_write(PHY_DCT_WRITE_PROT, PHY_DCT_WRITE_PROT_ACK);
	phy_write(PHY_MICRO_RESET, 1);

	while (timer_get_us() < tmo) {
		tmo = timer_get_us() + PHY_TRAIN_TIMEOUT_US;

		if (!mctl_phy_get_mail(&mail)) {
			debug("DRAM: pstate %u training did not answer\n",
			      pstate);
			return false;
		}

		if (mail == PHY_TRAINING_COMPLETE)
			return true;

		if (mail == PHY_TRAINING_STREAM) {
			u32 count, arg;

			/*
			 * One word follows, holding both what the firmware
			 * wants to say and how many values come with it.
			 */
			if (!mctl_phy_get_mail(&count))
				return false;

			count &= 0xffff;

			while (count--)
				if (!mctl_phy_get_mail(&arg))
					return false;

			continue;
		}

		if (mail == PHY_TRAINING_FAILED) {
			debug("DRAM: pstate %u training failed\n", pstate);
			return false;
		}

	}

	debug("DRAM: pstate %u training never finished\n", pstate);

	return false;
}

/*
 * The command sequencer has a bank per frequency point, holding the mode
 * register write the training firmware issues to the memory.  Left at zero
 * the firmware cannot drive the memory at all and every lane fails its
 * first check, whatever the frequency.
 */
static void mctl_phy_seq_config(const struct dram_para *para,
				unsigned int pstate)
{
	unsigned int freq = mctl_msg_dram_freq(para, pstate) / 2;
	uintptr_t seq = PHY_SEQ_CTRL;
	u16 settle = mctl_ns_to_clk(PHY_SEQ_SETTLE_NS, freq);

	phy_write(seq + 0x00, 0x0000);
	phy_write(seq + 0x02, settle);
	phy_write(seq + 0x12, 0x6800);
	phy_write(seq + 0x14, 0x1300);
	phy_write(seq + 0x16, 0x000f);
	phy_write(seq + 0x18, 0x000f);

}

/*
 * The sequencer program the vendor runs for the 1200 MHz point.
 */
static const u16 acsm_program[] = {
	0x4658, 0x0000, 0x085c, 0x001a,
	0x0000, 0x0000, 0x085d, 0x001a,
	0x6208, 0x0000, 0x085e, 0x001a,
	0x0000, 0x0000, 0x085f, 0x001a,
	0x8658, 0x0000, 0x0860, 0x001a,
	0x0000, 0x0010, 0x0861, 0x001a,
	0xa208, 0x0000, 0x0862, 0x001a,
	0x0000, 0x0010, 0x0863, 0x001a,
	0x0000, 0x0000, 0x0864, 0x001a,
	0x0000, 0x1b00, 0x0865, 0x001a,
	0x0000, 0x0000, 0x0866, 0x001a,
	0x0000, 0x0000, 0x0867, 0x001a,
	0x0000, 0x0000, 0x0868, 0x001a,
	0x0000, 0x0000, 0x0869, 0x001a,
	0x0000, 0x0000, 0x086a, 0x001a,
	0x0000, 0x0000, 0x086b, 0x001a,
	0x0000, 0x0000, 0x086c, 0x001a,
	0x0000, 0x0000, 0x086d, 0x001a,
	0x0000, 0x0000, 0x086e, 0x001a,
	0x0000, 0x0000, 0x086f, 0x001a,
	0x0000, 0x0000, 0x0870, 0x001a,
	0x0000, 0x1b00, 0x0871, 0x001a,
	0x0000, 0x0000, 0x0872, 0x001a,
	0x0000, 0x0000, 0x0873, 0x001a,
	0x4758, 0x0000, 0x0874, 0x001a,
	0x0000, 0x0000, 0x0875, 0x001a,
	0x5a08, 0x0000, 0x0876, 0x001a,
	0x0000, 0x0000, 0x0877, 0x001a,
	0x8758, 0x0000, 0x0878, 0x001a,
	0x0000, 0x0010, 0x0879, 0x001a,
	0x9a08, 0x0000, 0x087a, 0x001a,
	0x0000, 0x0010, 0x087b, 0x001a,
	0x0000, 0x0000, 0x087c, 0x001a,
	0x0000, 0x1b00, 0x087d, 0x001a,
	0x0000, 0x0000, 0x087e, 0x001a,
	0x0000, 0x0000, 0x087f, 0x001a,
	0x47d8, 0x0000, 0x0880, 0x001a,
	0x0000, 0x0000, 0x0881, 0x001a,
	0x5a08, 0x0000, 0x0882, 0x001a,
	0x0000, 0x0000, 0x0883, 0x001a,
	0x87d8, 0x0000, 0x0884, 0x001a,
	0x0000, 0x0010, 0x0885, 0x001a,
	0x9a08, 0x0000, 0x0886, 0x001a,
	0x0000, 0x0010, 0x0887, 0x001a,
	0x0000, 0x0000, 0x0888, 0x001a,
	0x0000, 0x1b00, 0x0889, 0x001a,
	0x0000, 0x0000, 0x088a, 0x001a,
	0x0000, 0x0000, 0x088b, 0x001a,
	0x4c58, 0x0000, 0x088c, 0x001a,
	0x0000, 0x0000, 0x088d, 0x001a,
	0x4008, 0x0000, 0x088e, 0x001a,
	0x0000, 0x0000, 0x088f, 0x001a,
	0x8c58, 0x0000, 0x0890, 0x001a,
	0x0000, 0x0010, 0x0891, 0x001a,
	0x8008, 0x0000, 0x0892, 0x001a,
	0x0000, 0x0010, 0x0893, 0x001a,
	0x0000, 0x0000, 0x0894, 0x001a,
	0x0000, 0x1b00, 0x0895, 0x001a,
	0x0000, 0x0000, 0x0896, 0x001a,
	0x0000, 0x0000, 0x0897, 0x001a,
	0x4f58, 0x0000, 0x0898, 0x001a,
	0x0000, 0x0000, 0x0899, 0x001a,
	0x5548, 0x0000, 0x089a, 0x001a,
	0x0000, 0x0000, 0x089b, 0x001a,
	0x8f58, 0x0000, 0x089c, 0x001a,
	0x0000, 0x0010, 0x089d, 0x001a,
	0x9008, 0x0000, 0x089e, 0x001a,
	0x0000, 0x0010, 0x089f, 0x001a,
	0x4658, 0x0000, 0x08a0, 0x001a,
	0x0000, 0x0000, 0x08a1, 0x001a,
	0x6208, 0x0000, 0x08a2, 0x001a,
	0x0000, 0x0000, 0x08a3, 0x001a,
	0x8658, 0x0000, 0x08a4, 0x001a,
	0x0000, 0x0010, 0x08a5, 0x001a,
	0xa208, 0x0000, 0x08a6, 0x001a,
	0x0000, 0x0010, 0x08a7, 0x001a,
	0x0000, 0x0000, 0x08a8, 0x001a,
	0x0000, 0x1b00, 0x08a9, 0x001a,
	0x0000, 0x0000, 0x08aa, 0x001a,
	0x0000, 0x0000, 0x08ab, 0x001a,
	0x0000, 0x0000, 0x08ac, 0x001a,
	0x0000, 0x0000, 0x08ad, 0x001a,
	0x0000, 0x0000, 0x08ae, 0x001a,
	0x0000, 0x0000, 0x08af, 0x001a,
	0x0000, 0x0000, 0x08b0, 0x001a,
	0x0000, 0x0000, 0x08b1, 0x001a,
	0x0000, 0x0000, 0x08b2, 0x001a,
	0x0000, 0x0000, 0x08b3, 0x001a,
	0x0000, 0x0000, 0x08b4, 0x001a,
	0x0000, 0x1b00, 0x08b5, 0x001a,
	0x0000, 0x0000, 0x08b6, 0x001a,
	0x0000, 0x0000, 0x08b7, 0x001a,
	0x4758, 0x0000, 0x08b8, 0x001a,
	0x0000, 0x0000, 0x08b9, 0x001a,
	0x5a08, 0x0000, 0x08ba, 0x001a,
	0x0000, 0x0000, 0x08bb, 0x001a,
	0x8758, 0x0000, 0x08bc, 0x001a,
	0x0000, 0x0010, 0x08bd, 0x001a,
	0x9a08, 0x0000, 0x08be, 0x001a,
	0x0000, 0x0010, 0x08bf, 0x001a,
	0x0000, 0x0000, 0x08c0, 0x001a,
	0x0000, 0x1b00, 0x08c1, 0x001a,
	0x0000, 0x0000, 0x08c2, 0x001a,
	0x0000, 0x0000, 0x08c3, 0x001a,
	0x47d8, 0x0000, 0x08c4, 0x001a,
	0x0000, 0x0000, 0x08c5, 0x001a,
	0x5a08, 0x0000, 0x08c6, 0x001a,
	0x0000, 0x0000, 0x08c7, 0x001a,
	0x87d8, 0x0000, 0x08c8, 0x001a,
	0x0000, 0x0010, 0x08c9, 0x001a,
	0x9a08, 0x0000, 0x08ca, 0x001a,
	0x0000, 0x0010, 0x08cb, 0x001a,
	0x0000, 0x0000, 0x08cc, 0x001a,
	0x0000, 0x1b00, 0x08cd, 0x001a,
	0x0000, 0x0000, 0x08ce, 0x001a,
	0x0000, 0x0000, 0x08cf, 0x001a,
	0x4c58, 0x0000, 0x08d0, 0x001a,
	0x0000, 0x0000, 0x08d1, 0x001a,
	0x4008, 0x0000, 0x08d2, 0x001a,
	0x0000, 0x0000, 0x08d3, 0x001a,
	0x8c58, 0x0000, 0x08d4, 0x001a,
	0x0000, 0x0010, 0x08d5, 0x001a,
	0x8008, 0x0000, 0x08d6, 0x001a,
	0x0000, 0x0010, 0x08d7, 0x001a,
	0x0000, 0x0000, 0x08d8, 0x001a,
	0x0000, 0x1b00, 0x08d9, 0x001a,
	0x0000, 0x0000, 0x08da, 0x001a,
	0x0000, 0x0000, 0x08db, 0x001a,
	0x4f58, 0x0000, 0x08dc, 0x001a,
	0x0000, 0x0000, 0x08dd, 0x001a,
	0x5508, 0x0000, 0x08de, 0x001a,
	0x0000, 0x0000, 0x08df, 0x001a,
	0x8f58, 0x0000, 0x08e0, 0x001a,
	0x0000, 0x0010, 0x08e1, 0x001a,
	0x9048, 0x0000, 0x08e2, 0x001a,
	0x0000, 0x0010, 0x08e3, 0x001a,
	0xff46, 0xebe3, 0xfffa, 0x001a,
	0x0212, 0x1454, 0xb160, 0x0004,
	0x4f77, 0xb8bd, 0xb376, 0x0015,
	0xa422, 0x2a02, 0x1880, 0x0008,
	0xbf55, 0x8fdd, 0xb4df, 0x001f,
	0x02de, 0xc162, 0x902b, 0x0000,
	0x0000, 0x0000, 0x8401, 0x000c,
	0x0002, 0x0000, 0x0001, 0x0009,
	0x0002, 0x0000, 0x0000, 0x0009,
	0x0000, 0x001d, 0x8400, 0x0014,
	0x0000, 0x6800, 0x8404, 0x0014,
	0x0026, 0x0070, 0x8478, 0x001c,
	0x0000, 0x0058, 0x8479, 0x001c,
	0x0007, 0x0000, 0x847a, 0x001c,
	0x00b0, 0x0000, 0x847b, 0x001c,
	0x0135, 0x0135, 0x0087, 0x000e,
	0x0366, 0x0000, 0x802f, 0x0008,
	0x0366, 0x0000, 0x8030, 0x0008,
	0x0366, 0x0000, 0x8031, 0x0008,
	0x0366, 0x0000, 0x8032, 0x0008,
	0x0000, 0x0366, 0x802f, 0x0010,
	0x0000, 0x0366, 0x8030, 0x0010,
	0x0000, 0x0366, 0x8031, 0x0010,
	0x0000, 0x0366, 0x8032, 0x0010,
	0x0366, 0x0000, 0x882f, 0x0008,
	0x0366, 0x0000, 0x8830, 0x0008,
	0x0366, 0x0000, 0x8831, 0x0008,
	0x0366, 0x0000, 0x8832, 0x0008,
	0x0000, 0x0366, 0x882f, 0x0010,
	0x0000, 0x0366, 0x8830, 0x0010,
	0x0000, 0x0366, 0x8831, 0x0010,
	0x0000, 0x0366, 0x8832, 0x0010,
	0x0366, 0x0000, 0x902f, 0x0008,
	0x0366, 0x0000, 0x9030, 0x0008,
	0x0366, 0x0000, 0x9031, 0x0008,
	0x0366, 0x0000, 0x9032, 0x0008,
	0x0000, 0x0366, 0x902f, 0x0010,
	0x0000, 0x0366, 0x9030, 0x0010,
	0x0000, 0x0366, 0x9031, 0x0010,
	0x0000, 0x0366, 0x9032, 0x0010,
	0x0366, 0x0000, 0x982f, 0x0008,
	0x0366, 0x0000, 0x9830, 0x0008,
	0x0366, 0x0000, 0x9831, 0x0008,
	0x0366, 0x0000, 0x9832, 0x0008,
	0x0000, 0x0366, 0x982f, 0x0010,
	0x0000, 0x0366, 0x9830, 0x0010,
	0x0000, 0x0366, 0x9831, 0x0010,
	0x0000, 0x0366, 0x9832, 0x0010,
	0x0000, 0x0000, 0x8002, 0x0010,
	0x0000, 0x0000, 0x8005, 0x0010,
	0x0000, 0x0000, 0x8802, 0x0010,
	0x0000, 0x0000, 0x8805, 0x0010,
	0x0000, 0x0000, 0x9002, 0x0010,
	0x0000, 0x0000, 0x9005, 0x0010,
	0x0000, 0x0000, 0x9802, 0x0010,
	0x0000, 0x0000, 0x9805, 0x0010,
	0x0000, 0x0000, 0x0003, 0x0011,
	0x0000, 0x002c, 0x0009, 0x0011,
	0x0003, 0x0003, 0x801c, 0x0019,
	0x0003, 0x0000, 0x801d, 0x0009,
	0x0003, 0x0003, 0x881c, 0x0019,
	0x0003, 0x0000, 0x881d, 0x0009,
	0x0003, 0x0000, 0x801c, 0x0008,
	0x0003, 0x0000, 0x801d, 0x0008,
	0x0003, 0x0000, 0x881c, 0x0008,
	0x0003, 0x0000, 0x881d, 0x0008,
	0x0003, 0x0000, 0x901c, 0x0008,
	0x0003, 0x0000, 0x901d, 0x0008,
	0x0003, 0x0000, 0x981c, 0x0008,
	0x0003, 0x0000, 0x981d, 0x0008,
	0x0000, 0x0003, 0x801d, 0x0010,
	0x0000, 0x0003, 0x881d, 0x0010,
	0x0000, 0x0003, 0x901d, 0x0010,
	0x0000, 0x0003, 0x981d, 0x0010,
	0x0000, 0x0000, 0x8004, 0x0010,
	0x0000, 0x0000, 0x801b, 0x0010,
	0x0000, 0x0000, 0x8804, 0x0010,
	0x0000, 0x0000, 0x881b, 0x0010,
	0x0000, 0x0000, 0x9004, 0x0010,
	0x0000, 0x0000, 0x901b, 0x0010,
	0x0000, 0x0000, 0x9804, 0x0010,
	0x0000, 0x0000, 0x981b, 0x0010,
	0x0000, 0x0000, 0x8002, 0x0008,
	0x0000, 0x0000, 0x8001, 0x0010,
	0x0000, 0x0000, 0x8802, 0x0008,
	0x0000, 0x0000, 0x8801, 0x0010,
	0x0000, 0x0000, 0x9002, 0x0008,
	0x0000, 0x0000, 0x9001, 0x0010,
	0x0000, 0x0000, 0x9802, 0x0008,
	0x0000, 0x0000, 0x9801, 0x0010,
	0x012c, 0x0000, 0x0002, 0x0009,
	0x0035, 0x0035, 0x8028, 0x0019,
	0x0035, 0x0035, 0x8029, 0x0019,
	0x0035, 0x0035, 0x8828, 0x0019,
	0x0035, 0x0035, 0x8829, 0x0019,
	0x0035, 0x0035, 0x8027, 0x0018,
	0x0035, 0x0035, 0x8028, 0x0018,
	0x0035, 0x0035, 0x80a7, 0x0018,
	0x0035, 0x0035, 0x80a8, 0x0018,
	0x0035, 0x0035, 0x8127, 0x0018,
	0x0035, 0x0035, 0x8128, 0x0018,
	0x0035, 0x0035, 0x81a7, 0x0018,
	0x0035, 0x0035, 0x81a8, 0x0018,
	0x0035, 0x0035, 0x8227, 0x0018,
	0x0035, 0x0035, 0x8228, 0x0018,
	0x0035, 0x0035, 0x82a7, 0x0018,
	0x0035, 0x0035, 0x82a8, 0x0018,
	0x0035, 0x0035, 0x8327, 0x0018,
	0x0035, 0x0035, 0x8328, 0x0018,
	0x0035, 0x0035, 0x83a7, 0x0018,
	0x0035, 0x0035, 0x83a8, 0x0018,
	0x0035, 0x0035, 0x8427, 0x0018,
	0x0035, 0x0035, 0x8428, 0x0018,
	0x0035, 0x0035, 0x8827, 0x0018,
	0x0035, 0x0035, 0x8828, 0x0018,
	0x0035, 0x0035, 0x88a7, 0x0018,
	0x0035, 0x0035, 0x88a8, 0x0018,
	0x0035, 0x0035, 0x8927, 0x0018,
	0x0035, 0x0035, 0x8928, 0x0018,
	0x0035, 0x0035, 0x89a7, 0x0018,
	0x0035, 0x0035, 0x89a8, 0x0018,
	0x0035, 0x0035, 0x8a27, 0x0018,
	0x0035, 0x0035, 0x8a28, 0x0018,
	0x0035, 0x0035, 0x8aa7, 0x0018,
	0x0035, 0x0035, 0x8aa8, 0x0018,
	0x0035, 0x0035, 0x8b27, 0x0018,
	0x0035, 0x0035, 0x8b28, 0x0018,
	0x0035, 0x0035, 0x8ba7, 0x0018,
	0x0035, 0x0035, 0x8ba8, 0x0018,
	0x0035, 0x0035, 0x8c27, 0x0018,
	0x0035, 0x0035, 0x8c28, 0x0018,
	0x0035, 0x0035, 0x9027, 0x0018,
	0x0035, 0x0035, 0x9028, 0x0018,
	0x0035, 0x0035, 0x90a7, 0x0018,
	0x0035, 0x0035, 0x90a8, 0x0018,
	0x0035, 0x0035, 0x9127, 0x0018,
	0x0035, 0x0035, 0x9128, 0x0018,
	0x0035, 0x0035, 0x91a7, 0x0018,
	0x0035, 0x0035, 0x91a8, 0x0018,
	0x0035, 0x0035, 0x9227, 0x0018,
	0x0035, 0x0035, 0x9228, 0x0018,
	0x0035, 0x0035, 0x92a7, 0x0018,
	0x0035, 0x0035, 0x92a8, 0x0018,
	0x0035, 0x0035, 0x9327, 0x0018,
	0x0035, 0x0035, 0x9328, 0x0018,
	0x0035, 0x0035, 0x93a7, 0x0018,
	0x0035, 0x0035, 0x93a8, 0x0018,
	0x0035, 0x0035, 0x9427, 0x0018,
	0x0035, 0x0035, 0x9428, 0x0018,
	0x0035, 0x0035, 0x9827, 0x0018,
	0x0035, 0x0035, 0x9828, 0x0018,
	0x0035, 0x0035, 0x98a7, 0x0018,
	0x0035, 0x0035, 0x98a8, 0x0018,
	0x0035, 0x0035, 0x9927, 0x0018,
	0x0035, 0x0035, 0x9928, 0x0018,
	0x0035, 0x0035, 0x99a7, 0x0018,
	0x0035, 0x0035, 0x99a8, 0x0018,
	0x0035, 0x0035, 0x9a27, 0x0018,
	0x0035, 0x0035, 0x9a28, 0x0018,
	0x0035, 0x0035, 0x9aa7, 0x0018,
	0x0035, 0x0035, 0x9aa8, 0x0018,
	0x0035, 0x0035, 0x9b27, 0x0018,
	0x0035, 0x0035, 0x9b28, 0x0018,
	0x0035, 0x0035, 0x9ba7, 0x0018,
	0x0035, 0x0035, 0x9ba8, 0x0018,
	0x0035, 0x0035, 0x9c27, 0x0018,
	0x0035, 0x0035, 0x9c28, 0x0018,
	0x0000, 0x0000, 0x8018, 0x0019,
	0x0000, 0x0000, 0x801a, 0x0011,
	0x0000, 0x0000, 0x8818, 0x0019,
	0x0000, 0x0000, 0x881a, 0x0011,
	0x0000, 0x0000, 0x8018, 0x0008,
	0x0000, 0x0000, 0x801a, 0x0010,
	0x0000, 0x0000, 0x801b, 0x0008,
	0x0000, 0x0000, 0x8818, 0x0008,
	0x0000, 0x0000, 0x881a, 0x0010,
	0x0000, 0x0000, 0x881b, 0x0008,
	0x0000, 0x0000, 0x9018, 0x0008,
	0x0000, 0x0000, 0x901a, 0x0010,
	0x0000, 0x0000, 0x901b, 0x0008,
	0x0000, 0x0000, 0x9818, 0x0008,
	0x0000, 0x0000, 0x981a, 0x0010,
	0x0000, 0x0000, 0x981b, 0x0008,
	0x0005, 0x0000, 0x801e, 0x0009,
	0x0005, 0x0000, 0x881e, 0x0009,
	0x0005, 0x0005, 0x801e, 0x0018,
	0x0005, 0x0000, 0x801f, 0x0008,
	0x0005, 0x0005, 0x881e, 0x0018,
	0x0005, 0x0000, 0x881f, 0x0008,
	0x0005, 0x0005, 0x901e, 0x0018,
	0x0005, 0x0000, 0x901f, 0x0008,
	0x0005, 0x0005, 0x981e, 0x0018,
	0x0005, 0x0000, 0x981f, 0x0008,
	0x0000, 0x0001, 0x0001, 0x0011,
	0x0000, 0x1122, 0x0000, 0x0011,
	0x0000, 0x0000, 0x0004, 0x0019,
	0x0000, 0x0001, 0x006c, 0x0011,
	0x1301, 0x0000, 0x000a, 0x0009,
	0x1300, 0x0000, 0x8405, 0x000c,
	0x0f0f, 0x0000, 0x8020, 0x0008,
	0x0f0f, 0x0000, 0x8021, 0x0008,
	0x0000, 0x0000, 0x8406, 0x0014,
	0x0000, 0x0000, 0x8021, 0x0010,
	0x0f0f, 0x0f0f, 0x8022, 0x0018,
	0x0f0f, 0x0000, 0x8820, 0x0008,
	0x0f0f, 0x0000, 0x8821, 0x0008,
	0x0000, 0x0000, 0x8406, 0x0014,
	0x0000, 0x0000, 0x8821, 0x0010,
	0x0f0f, 0x0f0f, 0x8822, 0x0018,
	0x0f0f, 0x0000, 0x9020, 0x0008,
	0x0f0f, 0x0000, 0x9021, 0x0008,
	0x0000, 0x0000, 0x8406, 0x0014,
	0x0000, 0x0000, 0x9021, 0x0010,
	0x0f0f, 0x0f0f, 0x9022, 0x0018,
	0x0f0f, 0x0000, 0x9820, 0x0008,
	0x0f0f, 0x0000, 0x9821, 0x0008,
	0x0000, 0x0000, 0x8406, 0x0014,
	0x0000, 0x0000, 0x9821, 0x0010,
	0x0f0f, 0x0f0f, 0x9822, 0x0018,
	0x0f0f, 0x0f0f, 0x8020, 0x0019,
	0x0e0e, 0x0e0e, 0x8021, 0x0019,
	0x0033, 0x0000, 0x8198, 0x0009,
	0x0f0f, 0x0f0f, 0x8820, 0x0019,
	0x0e0e, 0x0e0e, 0x8821, 0x0019,
	0x0033, 0x0000, 0x8998, 0x0009,
	0x0000, 0x0033, 0x0198, 0x0011,
	0x0e00, 0x0000, 0x8024, 0x0008,
	0x0e00, 0x0e00, 0x8025, 0x0018,
	0x0800, 0x0800, 0x8026, 0x0018,
	0x0e00, 0x0000, 0x8824, 0x0008,
	0x0e00, 0x0e00, 0x8825, 0x0018,
	0x0800, 0x0800, 0x8826, 0x0018,
	0x0e00, 0x0000, 0x9024, 0x0008,
	0x0e00, 0x0e00, 0x9025, 0x0018,
	0x0800, 0x0800, 0x9026, 0x0018,
	0x0e00, 0x0000, 0x9824, 0x0008,
	0x0e00, 0x0e00, 0x9825, 0x0018,
	0x0800, 0x0800, 0x9826, 0x0018,
	0x0c00, 0x0c00, 0x8024, 0x0019,
	0x0e00, 0x0e00, 0x8025, 0x0019,
	0x0c00, 0x0c00, 0x8824, 0x0019,
	0x0e00, 0x0e00, 0x8825, 0x0019,
	0x0000, 0x0000, 0x8019, 0x0011,
	0x0000, 0x0000, 0x801a, 0x0009,
	0x0000, 0x0000, 0x8017, 0x0009,
	0x0000, 0x0000, 0x8819, 0x0011,
	0x0000, 0x0000, 0x881a, 0x0009,
	0x0000, 0x0000, 0x8817, 0x0009,
	0x0000, 0x0000, 0x8019, 0x0010,
	0x0000, 0x0000, 0x8017, 0x0018,
	0x0000, 0x0000, 0x8819, 0x0010,
	0x0000, 0x0000, 0x8817, 0x0018,
	0x0000, 0x0000, 0x9019, 0x0010,
	0x0000, 0x0000, 0x9017, 0x0018,
	0x0000, 0x0000, 0x9819, 0x0010,
	0x0000, 0x0000, 0x9817, 0x0018,
	0x0000, 0x0000, 0x8403, 0x000c,
	0x0000, 0x0035, 0x8074, 0x0018,
	0x0000, 0x0035, 0x8874, 0x0018,
	0x0000, 0x0035, 0x9074, 0x0018,
	0x0000, 0x0035, 0x9874, 0x0018,
	0x0000, 0x0000, 0x8000, 0x0010,
	0x0000, 0x0000, 0x8800, 0x0010,
	0x0000, 0x0000, 0x9000, 0x0010,
	0x0000, 0x0000, 0x9800, 0x0010,
	0xa1a1, 0x0000, 0x0009, 0x0009,
	0x0000, 0x0040, 0x000b, 0x0011,
	0x0040, 0x0000, 0x0005, 0x0009,
	0x00a1, 0x0040, 0x00c3, 0x0019,
	0x0050, 0x000f, 0x0008, 0x0019,
	0x0000, 0x000f, 0x8405, 0x0014,
	0x000f, 0x0000, 0x8406, 0x000c,
	0x0000, 0x0001, 0x8052, 0x0010,
	0x0000, 0x0001, 0x8852, 0x0010,
	0x0000, 0x0001, 0x9052, 0x0010,
	0x0000, 0x0001, 0x9852, 0x0010,
	0x3232, 0x0000, 0x800a, 0x0008,
	0x3232, 0x0000, 0x880a, 0x0008,
	0x3232, 0x0000, 0x900a, 0x0008,
	0x3232, 0x0000, 0x980a, 0x0008,
	0x0000, 0x0c08, 0x001a, 0x0011,
	0x0c08, 0x0414, 0x001b, 0x0019,
	0x1918, 0x0c10, 0x001c, 0x0019,
	0x0c10, 0x041c, 0x001d, 0x0019,
	0x2920, 0x0c04, 0x001e, 0x0019,
	0x0c04, 0x0410, 0x001f, 0x0019,
	0x1114, 0x0000, 0x0020, 0x0009,
	0x082f, 0x082f, 0x0016, 0x0019,
	0x082f, 0x0000, 0x0018, 0x0009,
	0x0817, 0x0817, 0x0017, 0x0019,
	0x0000, 0x0000, 0x0006, 0x0009,
	0x0000, 0x0000, 0x000d, 0x0011,
	0x0000, 0x0000, 0x8003, 0x0010,
	0x0000, 0x0000, 0x8803, 0x0010,
	0x0000, 0x0000, 0x9003, 0x0010,
	0x0000, 0x0000, 0x9803, 0x0010,
	0x0302, 0x123e, 0x0025, 0x0019,
	0x095b, 0x0000, 0x0026, 0x0009,
	0x0000, 0x0000, 0x000a, 0x0011,
	0x0000, 0x0000, 0x8025, 0x0019,
	0x0000, 0x0000, 0x8825, 0x0019,
	0x080f, 0x0000, 0x0026, 0x0019,
	0x0000, 0x0001, 0x0020, 0x0011,
	0x0001, 0x0000, 0x8401, 0x000c,
	0x0000, 0x0002, 0x0022, 0x0011,
	0x0000, 0x0000, 0x802b, 0x0010,
	0x0000, 0x0000, 0x882b, 0x0010,
	0x0000, 0x0000, 0x902b, 0x0010,
	0x0000, 0x0000, 0x982b, 0x0010,
	0x0000, 0x0688, 0x8007, 0x0010,
	0x0000, 0x0688, 0x8807, 0x0010,
	0x0000, 0x0688, 0x9007, 0x0010,
	0x0000, 0x0688, 0x9807, 0x0010,
	0x0000, 0x0004, 0x8401, 0x0014,
	0x0082, 0x0001, 0x8402, 0x001c,
	0x0000, 0x0000, 0x8481, 0x0014,
	0x0000, 0x0002, 0x8485, 0x0014,
	0x0000, 0x0001, 0x8408, 0x0014,
	0xff01, 0x0000, 0x8409, 0x000c,
	0x0003, 0x0000, 0x0039, 0x0009,
	0x0003, 0x0000, 0x8407, 0x000c,
	0x0000, 0x0003, 0x0039, 0x0011,
	0x0000, 0x0003, 0x8407, 0x0014,
	0x0e3e, 0x0e3e, 0x0025, 0x0019,
	0x081b, 0x0000, 0x0026, 0x0009,
};

static void mctl_phy_config_pstate(const struct dram_para *para,
				   unsigned int pstate)
{
	unsigned int freq = mctl_msg_dram_freq(para, pstate) / 2;
	unsigned int i;
	const struct phy_clk_band *band = mctl_phy_clk_band_for(freq);
	uintptr_t acsm = PHY_ACSM(pstate) + MSG_ACSM_START_BASE * 8;

	phy_write(PHY_MASTER_BASE + 0x000, 0x0002);
	phy_write(PHY_MASTER_BASE + 0x002, 0x1122);
	phy_write(PHY_MASTER_BASE + 0x006, 0x0001);
	phy_write(PHY_MASTER_BASE + 0x008, 0x012c);
	phy_write(PHY_MASTER_BASE + 0x014, 0x0040);
	phy_write(PHY_MASTER_BASE + 0x020, 0x0050);
	phy_write(PHY_MASTER_BASE + 0x022, 0x000f);
	phy_write(PHY_MASTER_BASE + 0x024, 0xa1a1);
	phy_write(PHY_MASTER_BASE + 0x026, 0x002c);
	phy_write(PHY_MASTER_BASE + 0x028, 0x1301);
	phy_write(PHY_MASTER_BASE + 0x02e, 0x0040);
	phy_write(PHY_MASTER_BASE + 0x058, 0x082f);
	phy_write(PHY_MASTER_BASE + 0x05a, 0x082f);
	phy_write(PHY_MASTER_BASE + 0x05c, 0x0817);
	phy_write(PHY_MASTER_BASE + 0x05e, 0x0817);
	phy_write(PHY_MASTER_BASE + 0x060, 0x082f);
	phy_write(PHY_MASTER_BASE + 0x06a, 0x0c08);
	phy_write(PHY_MASTER_BASE + 0x06c, 0x0c08);
	phy_write(PHY_MASTER_BASE + 0x06e, 0x0414);
	phy_write(PHY_MASTER_BASE + 0x070, 0x1918);
	phy_write(PHY_MASTER_BASE + 0x072, 0x0c10);
	phy_write(PHY_MASTER_BASE + 0x074, 0x0c10);
	phy_write(PHY_MASTER_BASE + 0x076, 0x041c);
	phy_write(PHY_MASTER_BASE + 0x078, 0x2920);
	phy_write(PHY_MASTER_BASE + 0x07a, 0x0c04);
	phy_write(PHY_MASTER_BASE + 0x07c, 0x0c04);
	phy_write(PHY_MASTER_BASE + 0x07e, 0x0410);
	phy_write(PHY_MASTER_BASE + 0x080, 0x1114);
	phy_write(PHY_MASTER_BASE + 0x08e, 0x007f);
	phy_write(PHY_MASTER_BASE + 0x1b2, 0x0001);
	phy_write(PHY_MASTER_BASE + 0x30c, 0x00a1);
	phy_write(PHY_MASTER_BASE + 0x30e, 0x0040);

	for (i = 0; i < PHY_VREF_COUNT; i++) {
		uintptr_t d = PHY_MSGBLOCK_BLOCK_BASE + i * PHY_MSGBLOCK_STRIDE;

		phy_write(d + 0x172, 0x0001);
		phy_write(d + 0x174, 0x0002);
		phy_write(d + 0x180, 0x0004);
	}
	phy_write(PHY_MASTER_BASE + PHY_MASTER_PLL, band->pll);
	phy_write(PHY_MASTER_BASE + PHY_MASTER_DFI_CLK, band->dfi_clk);
	phy_write(PHY_MASTER_BASE + 0x004, 0x0002);
	phy_write(PHY_MASTER_BASE + 0x098, band->rate);

	/* How hard the command bus drives, and what the memory compares
	 * against when it samples it. */
	for (i = 0; i < PHY_DBYTE_COUNT; i++) {
		uintptr_t a = PHY_DBYTE(i);
		u32 dri = (para->dx_dri >> (i * 8)) & 0xff;
		u32 odt = ((para->dx_odt >> (i * 8)) << 8) & 0xf00;
		u32 vref = (para->tpr6 >> 8) & 0x7f;
		unsigned int j;

		for (j = 0; j < 4; j++)
			phy_write(a + 0x070 + j * 2, 0x0003);
		for (j = 0; j < 3; j++)
			phy_write(a + 0x078 + j * 2, 0x0005);

		phy_write(a + 0x080, dri | dri << 8);
		phy_write(a + 0x084, dri | dri << 8);
		phy_write(a + 0x088, dri | dri << 8);
		phy_write(a + 0x08a, dri | dri << 8);
		phy_write(a + 0x090, odt);
		phy_write(a + 0x094, odt);
		phy_write(a + 0x096, odt);
		phy_write(a + 0x098, 0x0800);
		phy_write(a + 0x09a, 0x0800);
		phy_write(a + 0x016, 0x0000);
		phy_write(a + 0x01e, 0x0686);
		phy_write(a + 0x028, 0x3232);
		phy_write(a + 0x05c, 0x0000);
		phy_write(a + 0x05e, 0x0000);
		phy_write(a + 0x066, 0x0000);
		phy_write(a + 0x09c, vref);
		phy_write(a + 0x09e, vref);
		phy_write(a + 0x0a0, vref);
		phy_write(a + 0x0a2, vref);

		for (j = 0; j < 4; j++)
			phy_write(a + 0x0b4 + j * 2, 0x0266);
		for (j = 0; j < 8; j++)
			phy_write(a + 0x0bc + j * 2, 0x0366);
		phy_write(a + 0x0cc, 0x0002);
		phy_write(a + 0x0ce, 0x0002);
		for (j = 0; j < 8; j++)
			phy_write(a + 0x0d0 + j * 2, 0x001f);

		phy_write(a + 0x0e0, 0x7694);
		phy_write(a + 0x0e2, 0x7400);
		phy_write(a + 0x0ea, 0x0003);
		phy_write(a + 0x12a, 0x00aa);
		phy_write(a + 0x12e, 0x07ff);
		phy_write(a + 0x14a, 0x0001);
		phy_write(a + 0x15a, 0x0002);
		phy_write(a + 0x15c, 0x001f);
		phy_write(a + 0x1aa, 0x006a);
		phy_write(a + 0x1ac, 0x0058);
		phy_write(a + 0x1ae, 0x0300);
		phy_write(a + 0x1b0, 0x1f80);
		phy_write(a + 0x1b2, 0x009c);
		phy_write(a + 0x1b4, 0x1200);
		phy_write(a + 0x1be, 0x006b);
		phy_write(a + 0x1c0, 0x0400);
		phy_write(a + 0x1b2, 0x0080);
		phy_write(a + 0x1c2, 0x0008);
		phy_write(a + 0x1c4, 0x0294);
		phy_write(a + 0x1d2, vref);
		phy_write(a + 0x1d6, 0x0040);
	}

	/* The data byte lanes carry their own copy of the same story. */
	for (i = 0; i < PHY_VREF_COUNT; i++) {
		uintptr_t d = PHY_MSGBLOCK_BLOCK_BASE + i * PHY_MSGBLOCK_STRIDE;
		u32 dri = para->dx_dri & 0xff;
		u32 odt = para->dx_odt & 0xff;
		u32 vref = (para->tpr6 >> 8) & 0x7f;
		unsigned int j;

		phy_write(d + 0x000, 0x0006);
		phy_write(d + 0x00a, 0x0266);
		phy_write(d + 0x00c, 0x0266);
		phy_write(d + 0x010, 0x0002);
		phy_write(d + 0x05c, 0x0000);
		phy_write(d + 0x066, 0x0000);
		phy_write(d + 0x068, 0x0000);
		phy_write(d + 0x070, 0x0003);
		phy_write(d + 0x072, 0x0003);
		phy_write(d + 0x074, 0x0003);
		phy_write(d + 0x078, 0x0005);
		phy_write(d + 0x080, dri | dri << 8);
		phy_write(d + 0x082, dri | dri << 8);
		phy_write(d + 0x084, odt | odt << 8);
		phy_write(d + 0x086, odt | odt << 8);
		phy_write(d + 0x090, 0x0c00);
		phy_write(d + 0x092, 0x0c00);
		phy_write(d + 0x094, 0x0e00);
		phy_write(d + 0x096, 0x0e00);
		for (j = 0; j < 4; j++)
			phy_write(d + 0x0a0 + j * 2, vref);
		phy_write(d + 0x0c0, 0x0003);

		phy_write(d + 0x108, 0x0001);
		phy_write(d + 0x10e, 0x00aa);
		phy_write(d + 0x146, 0x0800);
		phy_write(d + 0x14e, 0x0007);
		phy_write(d + 0x150, 0x0001);
		phy_write(d + 0x152, 0x0001);
		phy_write(d + 0x156, 0x0001);
		phy_write(d + 0x162, 0xffff);
		phy_write(d + 0x164, 0xfefe);
		phy_write(d + 0x166, 0xfefe);
		phy_write(d + 0x168, 0xfede);
		phy_write(d + 0x16a, 0xffde);
		phy_write(d + 0x16c, 0xffdf);
		phy_write(d + 0x172, 0x0001);
		phy_write(d + 0x174, 0x0002);
		phy_write(d + 0x17c, 0x01bd);
		phy_write(d + 0x180, 0x0004);
		phy_write(d + 0x17e, 0x0400);
		phy_write(d + 0x192, 0x7e7e);
		phy_write(d + 0x194, 0xf821);
		phy_write(d + 0x196, 0xb647);
		phy_write(d + 0x198, 0x0f00);
		phy_write(d + 0x19a, 0x0800);
		phy_write(d + 0x1d2, 0x0040);
		phy_write(d + 0x202, 0x0039);
	}
	phy_write(PHY_MASTER_BASE + 0x09a, 0x0000);

	/*
	 * The command sequencer runs a program, not a handful of registers:
	 * every command the memory is walked through during training lives
	 * here, one four word instruction per step.  The bank belonging to
	 * the frequency point holds it, starting where the message block
	 * says the firmware will look.
	 */
	for (i = 0; i < ARRAY_SIZE(acsm_program) / 4; i++) {
		uintptr_t at = acsm + i * 8;

		phy_write(at + 0, acsm_program[i * 4 + 0]);
		phy_write(at + 2, acsm_program[i * 4 + 1]);
		phy_write(at + 4, acsm_program[i * 4 + 2]);
		phy_write(at + 6, acsm_program[i * 4 + 3]);
	}

	mctl_phy_seq_config(para, pstate);

}

/*
 * Tell the controller and the clock which frequency point is about to be
 * trained.  Each point runs the memory at its own rate, so the divider is
 * set again for every one of them.
 */
static void mctl_phy_dfi_pstate(const struct dram_para *para,
				unsigned int pstate)
{
	unsigned int ch;
	u32 div;

	for (ch = 0; ch < mctl_channels(para); ch++) {
		mctl_write(ch, MCTL_TRIGGER, 0);
		mctl_rmw(ch, MCTL_OPERATION,
			 (u32)~MCTL_OPERATION_DFI_FREQ_MASK,
			 MCTL_OPERATION_DFI_FREQ(pstate));
		mctl_write(ch, MCTL_TRIGGER, MCTL_TRIGGER_GO);
	}

	if (para->tpr13 & TPR13_TRAIN_ALL_PSTATES)
		div = (para->tpr2 >> (pstate * 8)) & 0x1f;
	else
		div = CCU_DRAM0_CLK_DIV_DEFAULT;

	/*
	 * The register reads back what the clock runs with, not what was
	 * last written, so the divider and the bit that makes it take
	 * effect have to go in together.
	 */
	clrsetbits_le32(CCU_DRAM0_CLK, 0x0700001f,
			div | CCU_DRAM0_CLK_PREPARE);
	udelay(1000);
}

/*
 * Which pad of each byte lane carries which data bit.  Without this the
 * PHY drives the wrong pins and the memory sees a scrambled bus, so its
 * mode registers never read back what was written.
 */
static void mctl_phy_load_dq_map(void)
{
	static const u16 map[2][PHY_DQ_MAP_COUNT] = {
		{ 3, 6, 4, 0, 2, 5, 1 },
		{ 3, 0, 6, 4, 2, 5, 1 },
	};
	unsigned int lane, i;

	for (lane = 0; lane < ARRAY_SIZE(map); lane++)
		for (i = 0; i < PHY_DQ_MAP_COUNT; i++)
			phy_write(PHY_DQ_MAP(lane) + i * 2, map[lane][i]);
}

/*
 * The same for the command and address bus, one map per slice.  Between
 * this and the data map, the PHY knows how the board is wired.
 */
static void mctl_phy_load_ca_map(void)
{
	static const u16 map[PHY_DBYTE_COUNT][PHY_CA_MAP_COUNT] = {
		{ 4, 3, 5, 7, 0, 1, 6, 2 },
		{ 3, 2, 1, 0, 5, 7, 6, 4 },
		{ 1, 4, 5, 2, 7, 6, 0, 3 },
		{ 6, 7, 3, 0, 4, 5, 1, 2 },
	};
	unsigned int slice, i;

	for (slice = 0; slice < PHY_DBYTE_COUNT; slice++)
		for (i = 0; i < PHY_CA_MAP_COUNT; i++)
			phy_write(PHY_DBYTE(slice) + PHY_CA_MAP + i * 2,
				  map[slice][i]);
}

/* Everything one frequency point needs, from its tables to its training. */
static bool mctl_train_pstate(const struct dram_para *para,
			      const struct dram_config *config,
			      unsigned int pstate)
{
	mctl_phy_config_pstate(para, pstate);
	mctl_phy_dfi_pstate(para, pstate);

	if (!mctl_phy_write_message_block(para, config, pstate))
		return false;

	mctl_phy_load_dq_map();
	mctl_phy_load_ca_map();
	mctl_phy_sram_owner(true);

	/*
	 * The firmware leaves the delays it found in the PHY, so the point it
	 * just trained is ready to run.  Reading them back into a per point
	 * shadow is only needed to switch between points later, which this
	 * driver does not do.
	 */
	return mctl_phy_train_pstate(pstate);
}

/*
 * Put the controller back into normal operation now that the firmware is
 * done holding it, and open the paths the rest of the SoC reaches memory
 * through.
 *
 * The measured rank to rank skew the firmware also leaves behind could
 * tighten the turnaround times the controller was programmed with.  Without
 * that it keeps the conservative ones, which costs margin but works.
 */
/*
 * The training left the controller with refresh and power down held off.
 * One update cycle lifts that, and the controller then has to report that
 * it is running normally again before anything may use the memory.
 */
/*
 * The sequence the PHY runs by itself once training is over: it is what
 * answers the controller when it asks for the interface to come up.
 */
static const u16 phy_init_engine[] = {
	0x0008, 0x03c8, 0x0c09, 0x0000, 0x0150, 0x0809, 0x0002, 0x0370,
	0x0809, 0x0000, 0x0400, 0x080e, 0x0008, 0xc848, 0x0c0c, 0x0000,
	0xc890, 0x0804, 0x0020, 0x8302, 0x000b, 0x0018, 0x8582, 0x0008,
	0x0000, 0x82b0, 0x0808, 0x1000, 0x8539, 0x0808, 0x0000, 0x8588,
	0x0808, 0x0040, 0x85c8, 0x0808, 0x07f8, 0xfdf0, 0x0808, 0x0800,
	0xc5f0, 0x0808, 0x0080, 0x8088, 0x080b, 0x1ff8, 0xfdd8, 0x0c08,
	0x0018, 0xfda8, 0x0808, 0x0200, 0x8520, 0x08d8, 0x0400, 0x8520,
	0x08e8, 0x02da, 0x0100, 0x08d9, 0x02ea, 0x0100, 0x08e9, 0x0002,
	0x0001, 0x0008, 0x0000, 0x0100, 0x0809, 0x1ff8, 0xfdd8, 0x0c08,
	0x0008, 0xfda8, 0x0808, 0x0a00, 0x8520, 0x08d8, 0x0c00, 0x8520,
	0x08e8, 0x02da, 0x0100, 0x08d9, 0x02ea, 0x0100, 0x08e9, 0x0000,
	0x0001, 0x0008, 0x0000, 0x0100, 0x0809, 0x0009, 0x0500, 0x0c09,
	0x0010, 0x82b0, 0x0808, 0x0000, 0x8520, 0x0808, 0x0008, 0x03c8,
	0x0c09, 0x0000, 0x0150, 0x0809, 0x0002, 0x0370, 0x0809, 0x0000,
	0x0400, 0x080e, 0x0008, 0xc848, 0x0c0c, 0x0000, 0xc890, 0x0804,
	0x1008, 0x853b, 0x0808, 0x0c00, 0x8588, 0x0808, 0x0008, 0x85a8,
	0x0808, 0x0008, 0x85c8, 0x0808, 0x0060, 0x0138, 0x0809, 0x0018,
	0x00c8, 0x0809, 0x0000, 0x00a4, 0x0809, 0x0000, 0x8510, 0x0808,
	0x02fa, 0x0100, 0x08d9, 0x031a, 0x0100, 0x08e9, 0x0002, 0x0001,
	0x0008, 0x0002, 0x0100, 0x0809, 0x0202, 0x8510, 0x0c08, 0x0050,
	0x00a2, 0x0009, 0x0000, 0x0000, 0x0008, 0x0000, 0x0000, 0x0008,
	0x0000, 0x0000, 0x0008, 0x0000, 0x00c8, 0x0809, 0x000b, 0x0508,
	0x0809, 0x0008, 0x1900, 0x0c09, 0x0002, 0x0000, 0x0008, 0x0000,
	0x0508, 0x0809, 0x0009, 0x0500, 0x0c09, 0x0010, 0x82b0, 0x0808,
	0x0000, 0x8520, 0x0808, 0x0008, 0x03c8, 0x0c09, 0x0000, 0x0150,
	0x0809, 0x0002, 0x0370, 0x0809, 0x0000, 0x0400, 0x080e, 0x0008,
	0xc848, 0x0c0c, 0x0000, 0xc890, 0x0804, 0x0020, 0x8302, 0x000b,
	0x0018, 0x8582, 0x0008, 0x1000, 0x8539, 0x0808, 0x0000, 0x8588,
	0x0808, 0x0040, 0x85c8, 0x0808, 0x0008, 0xfdf0, 0x0808, 0x0080,
	0x8088, 0x080b, 0x0000, 0x03b8, 0x0869, 0x1ff8, 0xfdd8, 0x0c08,
	0x0018, 0xfda8, 0x0808, 0x0040, 0x8520, 0x08d8, 0x0080, 0x8520,
	0x08e8, 0x02da, 0x0100, 0x08d9, 0x02ea, 0x0100, 0x08e9, 0x0002,
	0x0001, 0x0008, 0x0000, 0x0100, 0x0809, 0x1ff8, 0xfdd8, 0x0c08,
	0x0008, 0xfda8, 0x0808, 0x0140, 0x8520, 0x08d8, 0x0180, 0x8520,
	0x08e8, 0x02da, 0x0100, 0x08d9, 0x02ea, 0x0100, 0x08e9, 0x0000,
	0x0001, 0x0008, 0x0000, 0x0100, 0x0809, 0x0009, 0x0500, 0x0c09,
	0x0010, 0x82b0, 0x0808, 0x0000, 0x8520, 0x0808, 0x0008, 0x03c8,
	0x0c09, 0x0000, 0x0150, 0x0809, 0x0002, 0x0370, 0x0809, 0x0000,
	0x0400, 0x080e, 0x0008, 0xc848, 0x0c0c, 0x0000, 0xc890, 0x0804,
};

static void mctl_phy_load_init_engine(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(phy_init_engine); i++)
		phy_write(PHY_SEQ_BASE + 0x800 + i * 2, phy_init_engine[i]);

	phy_write(PHY_SEQ_BASE + 0xe00, 0x014c);
	phy_write(PHY_SEQ_BASE + 0xe02, 0x016e);
	phy_write(PHY_SEQ_BASE + 0xe04, 0x018d);
	phy_write(PHY_SEQ_BASE + 0xe06, 0x012b);
}

/*
 * Hand the interface over to the PHY: the sequencer gets the settings it
 * runs with once training is behind it, and the start-up sequence is
 * pointed at its entry.
 */
static void mctl_phy_dfi_handoff(const struct dram_para *para)
{
	bool dual_rank = para->para2 & PARA2_DUAL_RANK;
	uintptr_t seq = PHY_SEQ_CTRL;
	unsigned int i;

	mctl_phy_sram_owner(false);
	udelay(1);

	phy_write(seq + 0x04, 0x0001);
	phy_write(seq + 0x06, 0x0004);
	phy_write(seq + 0x08, 0x0082);
	phy_write(seq + 0x0a, 0x0001);
	phy_write(seq + 0x1c, 0x0003);
	phy_write(seq + 0x1e, 0x0003);
	phy_write(seq + 0x24, 0xff00);
	phy_write(seq + 0x26, 0x8f01);

	mctl_phy_load_init_engine();

	phy_write(PHY_PPGC_BASE + 0x002, 0x5061);
	phy_write(PHY_PPGC_BASE + 0x004, 0x7098);
	phy_write(PHY_PPGC_BASE + 0x006, 0x0000);
	phy_write(PHY_PPGC_BASE + 0x000, 0xbedc);
	phy_write(PHY_PPGC_BASE + 0x00c, 0xb0db);
	phy_write(PHY_PPGC_BASE + 0x00e, 0x0000);

	phy_write(PHY_SEQ_BASE + 0xe18, 0x0000);
	phy_write(PHY_SEQ_BASE + 0xe1a, 0x07ff);
	phy_write(PHY_SEQ_BASE + 0xe1c, 0x0668);
	phy_write(PHY_SEQ_BASE + 0xe1e, 0x7910);
	phy_write(PHY_SEQ_BASE + 0xe20, 0x355e);
	phy_write(PHY_SEQ_BASE + 0xe22, 0xcbb5);
	phy_write(PHY_SEQ_BASE + 0xe26, 0x0710);
	phy_write(PHY_SEQ_BASE + 0xe28, 0xffff);
	phy_write(PHY_SEQ_BASE + 0xe2a, 0x7800);
	phy_write(PHY_SEQ_BASE + 0x1820, 0xffff);
	phy_write(PHY_SEQ_BASE + 0x1824, 0xff10);
	phy_write(PHY_SEQ_BASE + 0xe24, 0x2ee8);
	phy_write(PHY_SEQ_BASE + 0x1822, 0xffff);
	phy_write(PHY_SEQ_BASE + 0xe2c, 0xffdf);
	phy_write(PHY_SEQ_BASE + 0xe2e, 0x6f10);
	phy_write(PHY_SEQ_BASE + 0xe30, 0x6f10);
	phy_write(PHY_SEQ_BASE + 0xe32, 0x2868);
	phy_write(PHY_SEQ_BASE + 0xe34, 0x2868);
	phy_write(PHY_SEQ_BASE + 0xe36, 0xfeef);

	phy_write(PHY_SEQ_BASE + 0x1208, 0xe400);
	phy_write(PHY_SEQ_BASE + 0x130c, 0xe400);
	for (i = 0; i < 4; i++)
		phy_write(PHY_SEQ_BASE + 0x1240 + i * 2, 0x0000);
	for (i = 0; i < 4; i++)
		phy_write(PHY_SEQ_BASE + 0x1248 + i * 2, 0xff00);
	phy_write(PHY_SEQ_BASE + 0x1260, 0x4000);
	phy_write(PHY_SEQ_BASE + 0x1262, 0x2000);
	phy_write(PHY_SEQ_BASE + 0x1264, 0xff00);
	phy_write(PHY_SEQ_BASE + 0x1266, 0xff00);
	phy_write(PHY_SEQ_BASE + 0x1214, 0x0000);
	phy_write(PHY_SEQ_BASE + 0x1218, 0x0000);
	phy_write(PHY_SEQ_BASE + 0x121a, dual_rank ? 1 : 0);

	phy_write(PHY_MASTER_BASE + 0x1e0, 0x27f7);
	phy_write(PHY_MASTER_BASE + 0x1e2, 0x2108);
	phy_write(PHY_MASTER_BASE + 0x1e4, 0x2108);

	for (i = 0; i < PHY_PSTATE_COUNT; i++) {
		uintptr_t b = PHY_DBYTE_BASE + i * 0x2000;

		phy_write(b + 0x162, 0x0180);
		phy_write(b + 0x16a, 0x0001);
		phy_write(b + 0x172, 0x0001);
		phy_write(b + 0x174, 0x0001);
		phy_write(b + 0x144, 0x0000);
	}

	phy_write(PHY_ACSM_RAM + 0x0ca, 0x01ff);
	for (i = 0x048; i < 0x0ca; i += 2)
		phy_write(PHY_ACSM_RAM + i, 0x5a3c);

	phy_write(PHY_MASTER_BASE + 0x0fc, dual_rank ? 0x33 : 0x11);
	phy_write(PHY_MASTER_BASE + 0x1de, 0xffff);

	/* Start the sequence and give the PHY its bus back. */
	phy_write(PHY_SEQ_BASE + 0x1220, 0x0002);
	phy_write(PHY_MASTER_BASE + 0x620, 0x0001);
	phy_write(PHY_MASTER_BASE + 0x622, 0x0001);
	phy_write(PHY_PPGC_BASE + 0x100, 0x0002);
	phy_write(PHY_APBONLY_BASE + 0x006, 0x0000);


	mctl_phy_sram_owner(true);
}

static void mctl_exit_training(unsigned int ch)
{
	/* Arm the interface and let the controller bring it up. */
	mctl_write(ch, MCTL_PROGRAM, MCTL_PROGRAM_OPEN);
	mctl_rmw(ch, MCTL_DFI_MISC, 0xffffffff,
		 MCTL_DFI_MISC_INIT | MCTL_DFI_MISC_START);
	mctl_rmw(ch, MCTL_DFI_MISC, 0xffffffff, MCTL_DFI_MISC_TRAINED);
	mctl_write(ch, MCTL_PROGRAM, MCTL_PROGRAM_COMMIT);
	mctl_await_completion((u32 *)(MCTL_BASE(ch) + MCTL_PROGRAM_ACK),
			      MCTL_PROGRAM_ACK_DONE, MCTL_PROGRAM_ACK_DONE);
	mctl_await_completion((u32 *)(MCTL_BASE(ch) + MCTL_DFI_STATUS),
			      MCTL_DFI_STATUS_READY, MCTL_DFI_STATUS_READY);

	udelay(50);
	setbits_le32(SYS_DRAM_GATE, SYS_DRAM_GATE_ON);
	udelay(2000);

	/* Drop the training flags and wait for it to run normally. */
	mctl_write(ch, MCTL_PROGRAM, MCTL_PROGRAM_OPEN);
	mctl_rmw(ch, MCTL_DFI_MISC, (u32)~MCTL_DFI_MISC_TRAINED, 0);
	mctl_rmw(ch, MCTL_PORT_CTL, (u32)~MCTL_PORT_CTL_TRAINING, 0);
	mctl_await_completion((u32 *)(MCTL_BASE(ch) + MCTL_STATUS),
			      MCTL_STATUS_NORMAL_MASK, MCTL_STATUS_NORMAL);

	udelay(50);
	mctl_rmw(ch, MCTL_DFI_MISC, (u32)~MCTL_DFI_MISC_INIT, 0);
	mctl_write(ch, MCTL_PROGRAM, MCTL_PROGRAM_COMMIT);
	mctl_await_completion((u32 *)(MCTL_BASE(ch) + MCTL_PROGRAM_ACK),
			      MCTL_PROGRAM_ACK_DONE, MCTL_PROGRAM_ACK_DONE);
	udelay(2);
}

static void mctl_post_train(const struct dram_para *para,
			    const struct dram_config *config)
{
	bool two_channels = para->tpr13 & TPR13_TWO_CHANNELS;
	unsigned int ch, n;

	for (ch = 0; ch < (two_channels ? MCTL_CHANNEL_COUNT : 1); ch++) {
		mctl_exit_training(ch);

		mctl_write(ch, MCTL_TRIGGER, 0);
		mctl_write(ch, MCTL_UNK_208, 0);
		mctl_rmw(ch, MCTL_OPERATION, 0xffffffff,
			 MCTL_OPERATION_RESUME);
		mctl_await_completion((u32 *)(MCTL_BASE(ch) + MCTL_TRIGGER_DONE),
				      MCTL_TRIGGER_DONE_FLAG, 0);
	}

	if (two_channels) {
		writel(NSI_DRAM_PORT_OPEN, NSI_DRAM_PORT);
		writel(NSI_DRAM_PORT_MASK_ALL, NSI_DRAM_PORT_MASK);
		writel(AXI2HIF_PORT_OPEN, AXI2HIF_PORT);
		writel(AXI2HIF_PORT_MASK_ALL, AXI2HIF_PORT_MASK);
		writel(NSI_DRAM_PORT_MODE_TWO_CH, NSI_DRAM_PORT_MODE);

		for (n = 0; n < NSI_MASTER_PORT_COUNT; n++)
			writel(NSI_MASTER_PORT_ALL, NSI_MASTER_PORT(n));

		writel(NSI_QOS_READ_VALUE, NSI_QOS_READ);
		writel(NSI_QOS_WRITE_VALUE, NSI_QOS_WRITE);
	} else {
		writel(1, NSI_SINGLE_CHANNEL_PORT);
		writel(1, NSI_SINGLE_CHANNEL_PORT_HIGH);
	}

	writel(AXI2HIF_ENABLE_BOTH, AXI2HIF_ENABLE);

	for (ch = 0; ch < (two_channels ? MCTL_CHANNEL_COUNT : 1); ch++)
		mctl_rmw(ch, MCTL_PORT_CTL, 0xffffffff, MCTL_PORT_CTL_OPEN);
}

bool mctl_core_init(const struct dram_para *para,
		    const struct dram_config *config)
{
	static const u8 order[PHY_PSTATE_COUNT] = { 1, 2, 3, 0 };
	unsigned int i;

	if (!mctl_sys_init(para, config))
		return false;

	if (!mctl_com_init(para, config))
		return false;

	/* The controller cores only start once this lets them go. */
	mctl_sys_release_cores();
	mctl_sys_release_reset(para);

	for (i = 0; i < mctl_channels(para); i++)
		mctl_com_settle_channel(i);

	/*
	 * The memory only answers the training once the chip glue has
	 * handed its pins over.
	 */
	clrbits_le32(SYS_CFG_DRAM_SEL, SYS_CFG_DRAM_SEL_HANDOVER);

	if (!mctl_phy_static_config(para))
		return false;

	if (!mctl_phy_load_firmware())
		return false;

	if (!(para->tpr13 & TPR13_TRAIN_ALL_PSTATES)) {
		if (!mctl_train_pstate(para, config, 0))
			return false;

	} else {
		for (i = 0; i < PHY_PSTATE_COUNT; i++)
			if (!mctl_train_pstate(para, config, order[i]))
				return false;
	}

	mctl_phy_dfi_handoff(para);

	debug("post-train\n");
	mctl_post_train(para, config);
	debug("ports open\n");

	return true;
}

/* What the board's own parameter block says about its DRAM. */
static const struct dram_para para = {
	.clk		= CONFIG_DRAM_CLK,
	.type		= SUNXI_DRAM_TYPE_LPDDR5,
	.dx_odt		= CONFIG_DRAM_SUNXI_DX_ODT,
	.dx_dri		= CONFIG_DRAM_SUNXI_DX_DRI,
	.ca_dri		= CONFIG_DRAM_SUNXI_CA_DRI,
	.odt_en		= CONFIG_DRAM_SUNXI_ODT_EN,
	.para1		= CONFIG_DRAM_SUNXI_PARA1,
	.para2		= CONFIG_DRAM_SUNXI_PARA2,
	.mr1		= CONFIG_DRAM_SUNXI_MR1,
	.mr2		= CONFIG_DRAM_SUNXI_MR2,
	.mr3		= CONFIG_DRAM_SUNXI_MR3,
	.mr11		= CONFIG_DRAM_SUNXI_MR11,
	.mr12		= CONFIG_DRAM_SUNXI_MR12,
	.mr13		= CONFIG_DRAM_SUNXI_MR13,
	.mr14		= CONFIG_DRAM_SUNXI_MR14,
	.mr16		= CONFIG_DRAM_SUNXI_MR16,
	.mr17		= CONFIG_DRAM_SUNXI_MR17,
	.mr22		= CONFIG_DRAM_SUNXI_MR22,
	.tpr0		= CONFIG_DRAM_SUNXI_TPR0,
	.tpr1		= CONFIG_DRAM_SUNXI_TPR1,
	.tpr2		= CONFIG_DRAM_SUNXI_TPR2,
	.tpr3		= CONFIG_DRAM_SUNXI_TPR3,
	.tpr6		= CONFIG_DRAM_SUNXI_TPR6,
	.tpr10		= CONFIG_DRAM_SUNXI_TPR10,
	.tpr13		= CONFIG_DRAM_SUNXI_TPR13,
};

/*
 * How much memory the board turned out to have, from what it says it is
 * made of.  The controller addresses it in units the width of the bus, so
 * the address bits add up first and the size follows from them.
 */
static unsigned long mctl_dram_size(const struct dram_para *para,
				    const struct dram_config *config)
{
	unsigned int bits, shift;
	unsigned long size;

	bits = config->cols + config->rows + PARA1_BANK_CODE(para->para1) +
	       config->ranks + PARA2_WIDTH_BITS(para->para2);

	if (!PARA2_TYPE(para->para2))
		shift = bits - 0x12;
	else if (!(para->tpr13 & TPR13_TWO_CHANNELS))
		shift = bits - 0x13;
	else
		shift = bits - 0x12;

	size = 1UL << shift;

	/* Parts that are three quarters populated say so. */
	if ((para->tpr13 & TPR13_THREE_QUARTER_DENSITY) &&
	    PARA2_SIZE_CACHE(para->para2) != 2)
		size = size * 3 / 4;

	return size << 20;
}

unsigned long sunxi_dram_init(void)
{
	/* What the memory needs from the rest of the chip. */
	setbits_le32(SYS_CFG_DRAM_CTL, SYS_CFG_DRAM_CTL_ON);

	struct dram_config config = {
		.cols		= PARA1_COLUMNS(para.para1),
		.rows		= PARA1_ROWS(para.para1),
		.ranks		= PARA1_RANKS(para.para1),
		.bus_full_width	= !!(para.para2 & PARA2_BUS_FULL_WIDTH),
	};

	/*
	 * The board's own parameters are taken as given.  Probing for the
	 * geometry means bringing the memory up in configurations the
	 * address map has no encoding for, which this controller does not
	 * take kindly to.
	 */
	if (!mctl_core_init(&para, &config))
		return 0;

	debug("sizing\n");
	debug("DRAM: %u columns, %u rows, %u ranks, %u bit bus\n",
	      config.cols, config.rows, config.ranks,
	      config.bus_full_width ? 32 : 16);

	return mctl_dram_size(&para, &config);
}
