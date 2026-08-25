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

/* How long the firmware may take before we call the training failed. */
#define PHY_TRAIN_TIMEOUT_US		1000000

/* How long the controller may take to say it has done what it was told. */
#define MCTL_TRIGGER_TIMEOUT_US		1000000

/* The training firmware, built into the SPL. */
extern const u8 a733_phy_imem[];
extern const u8 a733_phy_imem_end[];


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

static bool mctl_ddrc_init(const struct dram_para *para, unsigned int ch);

/*
 * Bring the DRAM clock up and take the controller and PHY out of reset.  The
 * clock is set once, here: the frequency points differ in what the PHY is
 * told about them, not in what the SoC runs at.
 */
static bool mctl_sys_init(const struct dram_para *para,
			  const struct dram_config *config)
{
	u32 channels = mctl_channels(para);
	unsigned int i;
	u32 val;

	val = channels == 2 ? DRAM_CCU_CFG_TWO_CHANNELS
			    : DRAM_CCU_CFG_ONE_CHANNEL;
	writel(val, DRAM_CCU_CFG);

	val = 0;
	if (channels == 2)
		val |= DRAM_CCU_TYPE_TWO_CHANNELS;
	if (para->type == SUNXI_DRAM_TYPE_LPDDR5)
		val |= DRAM_CCU_TYPE_LPDDR5;
	writel(val, DRAM_CCU_TYPE);

	for (i = 0; i < DRAM_CCU_CLK_COUNT; i++) {
		writel(DRAM_CCU_CLK_ENABLE, DRAM_CCU_CLK(i));
		writel(DRAM_CCU_CLK_RELEASE, DRAM_CCU_CLK(i));
	}
	writel(DRAM_CCU_CLK_LAST, DRAM_CCU_CLK(DRAM_CCU_CLK_COUNT - 1));

	setbits_le32(CCU_DRAM_GATE, CCU_DRAM_GATE_ENABLE);
	udelay(10);

	return true;
}

/* Let the controller and the PHY out of reset, once both are programmed. */
static void mctl_sys_release_reset(const struct dram_config *config)
{
	u32 val = config->bus_full_width ? DRAM_CCU_CFG_RESET_PHY_2CH
					 : DRAM_CCU_CFG_RESET_PHY;

	setbits_le32(DRAM_CCU_CFG, val);
	udelay(1);
	setbits_le32(DRAM_CCU_CFG, DRAM_CCU_CFG_RESET_CTL);
	udelay(1);
	setbits_le32(DRAM_CCU_CFG, DRAM_CCU_CFG_RESET_RELEASE);
	udelay(1);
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
 * Some of what the controller is told only takes effect when it is asked
 * to, and it answers when it has done it.
 */
static bool mctl_trigger(unsigned int ch)
{
	unsigned long tmo;

	mctl_write(ch, MCTL_TRIGGER, MCTL_TRIGGER_GO);

	tmo = timer_get_us() + MCTL_TRIGGER_TIMEOUT_US;
	while (!(readl(MCTL_BASE(ch) + MCTL_TRIGGER_DONE) &
		 MCTL_TRIGGER_DONE_FLAG))
		if (timer_get_us() > tmo)
			return false;

	return true;
}

/*
 * The controller side of one channel: how it is wired, and the handover
 * that leaves the DRAM initialised with the mode registers it was given.
 * Both channels of a two channel board are told exactly the same thing.
 */
static bool mctl_com_init_channel(const struct dram_para *para, unsigned int ch)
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
	mctl_rmw(ch, MCTL_UNK_180, 0xffffff00, 0x00000800);
	mctl_rmw(ch, MCTL_UNK_508, 0xffff7fff, 0xc0000000);
	mctl_rmw(ch, MCTL_UNK_280, 0xdfffffff, 0x80000000);
	mctl_rmw(ch, MCTL_UNK_288, 0xffffffff, 0x00000001);
	mctl_rmw(ch, MCTL_UNK_300, 0xff00ff00, 0x00c000c0);
	mctl_rmw(ch, MCTL_UNK_308, 0xffffffff, 0x00000001);
	mctl_write(ch, MCTL_UNK_500, 0);
	mctl_rmw(ch, MCTL_UNK_518, 0x00fffffe, 0x25000000);
	mctl_rmw(ch, MCTL_UNK_208, 0xffffffff, 0x00000001);
	mctl_rmw(ch, MCTL_OPERATION, 0xfffcffff, MCTL_OPERATION_IDLE);

	if (!mctl_ddrc_init(para, ch))
		return false;

	/* Quasi dynamic registers may only be written while this is low. */
	mctl_rmw(ch, MCTL_QUASI_DYNAMIC_GATE, ~MCTL_QUASI_DYNAMIC_OPEN, 0);

	mctl_write(ch, MCTL_TRIGGER, 0);
	mctl_rmw(ch, MCTL_OPERATION, 0xfffcffee, MCTL_OPERATION_WRITE_MR);
	if (!mctl_trigger(ch))
		return false;

	mctl_write(ch, MCTL_TRIGGER, 0);
	mctl_rmw(ch, MCTL_OPERATION, 0xfffcfffe, MCTL_OPERATION_START);

	return mctl_trigger(ch);
}

static bool mctl_com_init(const struct dram_para *para,
			  const struct dram_config *config)
{
	unsigned int ch;

	for (ch = 0; ch < mctl_channels(para); ch++)
		if (!mctl_com_init_channel(para, ch))
			return false;

	return true;
}

/* One timing register, as the table below spells it out. */
struct mctl_ddrc_reg {
	u16	off;
	u32	val;
};

/*
 * The timings, the address map and the termination that go into each of a
 * channel's four instances.  They follow from the rate the board runs at,
 * so there is one table per rate; only the rate the A7A uses is here.
 */
static const struct mctl_ddrc_reg mctl_ddrc_lpddr5_1800[] = {
};

/*
 * Program one channel's timing instances.  All four get the same table:
 * they differ in which part of the address space they answer for, not in
 * how the memory behaves.
 */
static bool mctl_ddrc_init(const struct dram_para *para, unsigned int ch)
{
	const struct mctl_ddrc_reg *table = mctl_ddrc_lpddr5_1800;
	unsigned int n, i;

	if (!ARRAY_SIZE(mctl_ddrc_lpddr5_1800)) {
		debug("DRAM: no timings for %u MHz yet\n", para->clk);
		return false;
	}

	for (n = 0; n < MCTL_DDRC_COUNT; n++)
		for (i = 0; i < ARRAY_SIZE(mctl_ddrc_lpddr5_1800); i++)
			writel(table[i].val,
			       MCTL_DDRC_BASE(ch, n) + table[i].off);

	return true;
}

/*
 * The PHY is preloaded with constants that depend on how fast the memory
 * runs, and the vendor picks them from a table with a row per rate band.
 * These are the boundaries between those bands.
 */
static const u16 phy_rate_bands[] = {
	425, 522, 626, 849, 1043, 1250, 1697, 2245
};

static unsigned int mctl_phy_rate_band(const struct dram_para *para)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(phy_rate_bands); i++)
		if (para->clk <= phy_rate_bands[i])
			return i;

	return ARRAY_SIZE(phy_rate_bands);
}

/*
 * The PHY's own registers, spread over its blocks, for the band the board
 * runs in.  The constants that go in them are not here yet.
 */
static bool mctl_phy_static_config(const struct dram_para *para)
{
	debug("DRAM: no PHY constants for rate band %u yet\n",
	      mctl_phy_rate_band(para));

	return false;
}

/* The part of the message block that is the same on every board. */
extern const u8 a733_msgblock_tail[];
extern const u8 a733_msgblock_tail_end[];

static void msg_write(u32 off, u16 val)
{
	phy_write(PHY_DMEM_BASE + off, val);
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
		freq = freq * (ratio + 1) / PHY_PSTATE_COUNT;

	return max_t(u32, freq, 0x640);
}

/* Which chip selects are populated, and how wide the memory is. */
static u16 mctl_msg_cs_present(const struct dram_para *para)
{
	if (para->para2 & PARA2_DUAL_RANK)
		return para->para2 & PARA2_BUS_FULL_WIDTH ? 0x310 : 0x110;

	return para->para2 & PARA2_BUS_FULL_WIDTH ? 0x320 : 0x120;
}

/* A mode register value goes to both ranks, so write it into both bytes. */
static void msg_write_mr(u32 off, u32 value)
{
	u16 both = (value & 0xff) | ((value & 0xff) << 8);

	phy_write(PHY_DMEM_BASE + off, both);
	phy_write(PHY_DMEM_BASE + off + 2, both);
}

/*
 * The mode registers the memory is to be programmed with, and the reference
 * voltage it samples against.  Two dimensional training takes its voltages
 * from a pair of their own; nothing does yet, so the one dimensional values
 * are used.
 */
static void mctl_msg_write_mode_registers(const struct dram_para *para)
{
	msg_write_mr(MSG_MR_BASE + 0x00, para->mr1);
	msg_write_mr(MSG_MR_BASE + 0x04, para->mr2);
	msg_write_mr(MSG_MR_BASE + 0x08, para->mr3);
	msg_write(MSG_MR_BASE + 0x0c, 0x5454);
	msg_write(MSG_MR_BASE + 0x0e, 0x5454);
	msg_write_mr(MSG_MR_BASE + 0x10, para->mr11);
	msg_write_mr(MSG_MR_BASE + 0x14, para->mr12);
	msg_write_mr(MSG_MR_BASE + 0x18, para->mr13);

	msg_write_mr(MSG_VREF_BASE + 0x00, para->mr14);
	msg_write_mr(MSG_VREF_BASE + 0x04, para->mr14);

	msg_write_mr(MSG_MR_TAIL, para->mr16);
	msg_write_mr(MSG_MR_TAIL + 0x04, para->mr17 | 0x2800);
	msg_write(MSG_MR_TAIL + 0x08, 0x1c1c);
	msg_write(MSG_MR_TAIL + 0x0a, 0x1010);
	msg_write(MSG_MR_TAIL + 0x0c, 0x0202);
	msg_write_mr(MSG_MR22, para->mr22);
	msg_write(MSG_MR22 + 0x14, 0x0404);
}

/*
 * Describe the board to the training firmware: the rates it should train,
 * the mode register values the memory wants, and how it is wired.  This is
 * rebuilt for every frequency point, because the point's own rate and the
 * command sequence it should run are part of it.
 */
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

	mctl_phy_sram_owner(false);

	for (i = 0; i < PHY_DMEM_STATIC_TAIL; i += 2)
		msg_write(i, 0);

	msg_write(MSG_SEQUENCE_CTRL, mctl_msg_sequence_ctrl(para, pstate));
	msg_write(MSG_DRAM_FREQ, mctl_msg_dram_freq(para, pstate));
	msg_write(MSG_PLL_BYPASS, 4);
	msg_write(MSG_DRAM_TYPE, 4);
	msg_write(MSG_HDT_CTRL, MSG_HDT_CTRL_QUIET);
	msg_write(MSG_PHY_CFG, 2);
	msg_write(MSG_X16_PRESENT, para->tpr10 & BIT(31) ? 0xf : 0);
	msg_write(MSG_CS_PRESENT, mctl_msg_cs_present(para));
	msg_write(MSG_MISC, para->tpr13 & BIT(6) ? 0x1000 : 0);

	mctl_msg_write_mode_registers(para);

	for (i = 0; i < tail; i += 2)
		msg_write(PHY_DMEM_STATIC_TAIL + i,
			  a733_msgblock_tail[i] |
			  (a733_msgblock_tail[i + 1] << 8));

	for (i = PHY_DMEM_STATIC_TAIL + tail; i < PHY_DMEM_SIZE; i += 2)
		msg_write(i, 0);

	mctl_phy_sram_owner(true);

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

	*mail = phy_read(PHY_UCT_WRITE_ONLY_SHADOW) |
		(phy_read(PHY_UCT_DAT_WRITE_ONLY_SHADOW) << 16);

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

	mctl_phy_sram_owner(true);

	while (timer_get_us() < tmo) {
		if (!mctl_phy_get_mail(&mail)) {
			debug("DRAM: pstate %u training did not answer\n",
			      pstate);
			return false;
		}

		if (mail == PHY_TRAINING_COMPLETE)
			return true;

		if (mail == PHY_TRAINING_FAILED) {
			debug("DRAM: pstate %u training failed\n", pstate);
			return false;
		}

		debug("DRAM: pstate %u training says 0x%x\n", pstate, mail);
	}

	debug("DRAM: pstate %u training never finished\n", pstate);

	return false;
}

/*
 * What the firmware worked out has to be handed back to the controller
 * before the DRAM can be used.
 */
static bool mctl_phy_post_train(const struct dram_para *para,
				unsigned int pstate)
{
	return false;
}

/* Everything one frequency point needs, from its tables to its training. */
static bool mctl_train_pstate(const struct dram_para *para,
			      const struct dram_config *config,
			      unsigned int pstate)
{
	if (!mctl_phy_write_message_block(para, config, pstate))
		return false;
	if (!mctl_phy_train_pstate(pstate))
		return false;

	return mctl_phy_post_train(para, pstate);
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

	/* Nothing may touch a PHY register while the PHY is held in reset. */
	mctl_sys_release_reset(config);

	if (!mctl_phy_static_config(para))
		return false;
	if (!mctl_phy_load_firmware())
		return false;

	if (!(para->tpr13 & TPR13_TRAIN_ALL_PSTATES))
		return mctl_train_pstate(para, config, 0);

	for (i = 0; i < PHY_PSTATE_COUNT; i++)
		if (!mctl_train_pstate(para, config, order[i]))
			return false;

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

unsigned long sunxi_dram_init(void)
{
	struct dram_config config = { };

	if (!mctl_core_init(&para, &config))
		return 0;

	return mctl_calc_size(&config);
}
