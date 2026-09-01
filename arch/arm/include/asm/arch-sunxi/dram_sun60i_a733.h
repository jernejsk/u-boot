/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * A733 DRAM controller and DesignWare LPDDR5 PHY definitions.
 *
 * (C) Copyright 2026 Jernej Skrabec <jernej.skrabec@gmail.com>
 *
 * The PHY is a Synopsys design trained by firmware running on the PHY's own
 * microcontroller.  Its registers are 16 bit wide and sit two bytes apart, so
 * a Synopsys register number becomes a CPU address by doubling it.
 */

#ifndef _SUNXI_DRAM_SUN60I_A733_H
#define _SUNXI_DRAM_SUN60I_A733_H

#include <linux/bitops.h>
#include <linux/types.h>

/* Clock and reset of the whole DRAM subsystem. */
/* What the chip glue has to say about the memory. */
#define SYS_CFG_DRAM_CTL		((uintptr_t)0x03000160)
#define SYS_CFG_DRAM_CTL_ON		(BIT(8) | BIT(13))
#define SYS_CFG_DRAM_SEL		((uintptr_t)0x03000168)
#define SYS_CFG_DRAM_SEL_HANDOVER	0xff

/* The bit the always-on block holds over the memory's supply of clocks. */
#define PRCM_DRAM_GATE			((uintptr_t)0x07010250)
#define PRCM_DRAM_GATE_ON		BIT(0)

#define DRAM_CCU_BASE			((uintptr_t)0x0a020000)
#define DRAM_CCU_CFG			(DRAM_CCU_BASE + 0x010)
#define DRAM_CCU_CFG_ONE_CHANNEL	0x2208
#define DRAM_CCU_CFG_TWO_CHANNELS	0x273f
#define DRAM_CCU_CFG_PREPARE		0x100
#define DRAM_CCU_CFG_PREPARE2		0x2600
#define DRAM_CCU_CFG_CHANNELS_MASK	0xffffc0c0
/* The bits that let the controller cores out of reset. */
#define DRAM_CCU_CFG_CORES		0x17
#define DRAM_CCU_CFG_CORE_RESET		BIT(2)
#define DRAM_CCU_CFG_CORE_RESET_2CH	(BIT(4) | BIT(2))
#define DRAM_CCU_CFG_RESET_CTL		BIT(1)
#define DRAM_CCU_CFG_RESET_RELEASE	(BIT(1) | BIT(0))
#define DRAM_CCU_TYPE			(DRAM_CCU_BASE + 0x014)
#define DRAM_CCU_TYPE_LPDDR5		BIT(0)
#define DRAM_CCU_TYPE_TWO_CHANNELS	BIT(1)
/* Four of these, holding the same thing, one per half of each channel. */
#define DRAM_CCU_UNK_000(n)		(DRAM_CCU_BASE + (n) * 4)
#define DRAM_CCU_UNK_000_COUNT		4
#define DRAM_CCU_UNK_000_VALUE		0x800009f4
#define DRAM_CCU_UNK_02C		(DRAM_CCU_BASE + 0x02c)
#define DRAM_CCU_UNK_02C_VALUE		0x00003e00

/* A pair per channel: the clock itself, then what it is allowed to do. */
#define DRAM_CCU_CLK(ch)		(DRAM_CCU_BASE + 0x21c + (ch) * 8)
#define DRAM_CCU_CLK_LIMIT(ch)		(DRAM_CCU_CLK(ch) + 4)
#define DRAM_CCU_CLK_ENABLE		0x103
#define DRAM_CCU_CLK_RELEASE		0x107
#define DRAM_CCU_CLK_LIMIT_VALUE	0x13ff

/*
 * The DRAM controller comes out of reset held and unclocked, so the main
 * clock controller has to let it go before any of its registers answer.
 */
/*
 * The DRAM subsystem hangs off its own PLL and a handful of fabric gates,
 * none of which the boot ROM leaves on.
 */
/*
 * The fabric the memory traffic runs over, and the bus behind it.  Both
 * pick a source and a divider, and both hand the choice over on the same
 * update bit rather than taking it from a plain write.
 */
#define CCU_NSI_CLK			((uintptr_t)0x02002580)
#define CCU_CLK_UPDATE			BIT(27)
#define CCU_CLK_UPDATE_TIMEOUT		100000

/*
 * The two fabric clocks number their sources differently, so each gets its
 * own names rather than sharing one set.
 */
#define CCU_NSI_CLK_SRC_PERI0_600M	(3 << 24)
#define CCU_NSI_CLK_GATE		BIT(31)
#define CCU_NSI_CLK_DEASSERT		BIT(30)
/* Undivided, the way the memory's own traffic wants it. */
#define CCU_NSI_CLK_DIV			0
#define CCU_NSI_CLK_SETUP		(CCU_CLK_UPDATE | CCU_NSI_CLK_DIV)
#define CCU_NSI_CLK_SOURCE		(CCU_NSI_CLK_GATE | CCU_CLK_UPDATE | \
					 CCU_NSI_CLK_SRC_PERI0_600M)
#define CCU_NSI_CLK_RUN			(CCU_NSI_CLK_GATE | \
					 CCU_NSI_CLK_DEASSERT | \
					 CCU_CLK_UPDATE | \
					 CCU_NSI_CLK_SRC_PERI0_600M)
#define CCU_NSI_BGR			((uintptr_t)0x02002584)
#define CCU_NSI_BGR_GATE		BIT(0)
#define CCU_NSI_BGR_RESET		BIT(16)
#define CCU_MBUS_CLK			((uintptr_t)0x02002588)
#define CCU_MBUS_CLK_UPDATE		BIT(27)
#define CCU_MBUS_CLK_GATE		BIT(31)
#define CCU_MBUS_CLK_SRC_PERI0_600M	(1 << 24)
#define CCU_MBUS_CLK_SOURCE		(CCU_MBUS_CLK_GATE | CCU_CLK_UPDATE | \
					 CCU_MBUS_CLK_SRC_PERI0_600M)
#define CCU_PLL_CFG_LOCK		((uintptr_t)0x07010010)
#define CCU_PLL_CFG_UNLOCK		0x04000000

#define CCU_PLL_DDR			((uintptr_t)0x02002020)
#define CCU_PLL_DDR_ENABLE		BIT(31)
#define CCU_PLL_DDR_LDO_ENABLE		BIT(30)
#define CCU_PLL_DDR_LOCK_ENABLE		BIT(29)
#define CCU_PLL_DDR_LOCKED		BIT(28)
#define CCU_PLL_DDR_OUTPUT_ENABLE	BIT(27)
#define CCU_PLL_DDR_DIV_OUT(p)		(((p) - 1) << 20)
#define CCU_PLL_DDR_N(n)		(((n) - 1) << 8)
#define CCU_PLL_DDR_DIV_IN(m)		(((m) - 1) << 1)

#define CCU_DRAM0_CLK			((uintptr_t)0x02002c00)
#define CCU_DRAM0_CLK_ENABLE		BIT(31)
#define CCU_DRAM0_CLK_UPDATE		BIT(27)
#define CCU_DRAM0_CLK_SRC_DDRPLL	(0 << 24)
#define CCU_DRAM0_CLK_DIV(m)		((m) - 1)
#define CCU_DRAM0_CLK_DIV_DEFAULT	3
#define CCU_DRAM0_CLK_PREPARE		0x08000000
#define CCU_DRAM0_CLK_RUN		(BIT(31) | BIT(27))
#define CCU_DRAM0_BGR			((uintptr_t)0x02002c0c)
#define CCU_DRAM0_BGR_GATE		BIT(0)
#define CCU_DRAM0_BGR_RESET		BIT(16)

/*
 * Synopsys uMCTL2.  Each channel has a control block and four instances of
 * the timing registers, spread through its own 4 MB window.
 */
#define MCTL_CHANNEL_COUNT		2
#define MCTL_CHANNEL_STRIDE		0x400000
#define MCTL_BASE(ch)			((uintptr_t)0x0a110000 + \
					 (ch) * MCTL_CHANNEL_STRIDE)
/*
 * The controller keeps one set of timing registers per frequency point,
 * not one per channel half: bank n holds what the memory needs at the rate
 * that point runs at.
 */
#define MCTL_DDRC_COUNT			4
#define MCTL_DDRC_STRIDE		0x100000
#define MCTL_DDRC_BASE(ch, n)		((uintptr_t)0x0a100000 + \
					 (ch) * MCTL_CHANNEL_STRIDE + \
					 (n) * MCTL_DDRC_STRIDE)

/*
 * How the memory is addressed: one block per channel, shared by the banks.
 * These are the DesignWare address map registers, numbered as Synopsys
 * numbers them, and a byte of 0x1f or 0x3f means the address bit that field
 * would select is not used.
 */
#define MCTL_ADDRMAP(ch)		((uintptr_t)0x0a130000 + \
					 (ch) * MCTL_CHANNEL_STRIDE)
#define MCTL_ADDRMAP_REG(n)		((n) * 4)
#define MCTL_ADDRMAP_UNUSED_5BIT	0x1f
#define MCTL_ADDRMAP_UNUSED_6BIT	0x3f


/* Controller registers, by what they do rather than by their number. */
#define MCTL_DEVICE_CFG			0x000
#define MCTL_DEVICE_CFG_LPDDR5		0x03081008
#define MCTL_QUEUE_CFG			0x184
#define MCTL_QUEUE_CFG_VALUE		0x00000002
#define MCTL_UNK_010			0x010

/*
 * The controller's own view of what it is doing.  Normal operation with
 * neither self refresh nor power down held is what the DRAM has to be in
 * before anything may use it.
 */
#define MCTL_STATUS			0x014
/* Operating mode is three bits, with the kind of sleep beside it. */
#define MCTL_STATUS_MODE		0x07
#define MCTL_STATUS_MODE_NORMAL		0x01
#define MCTL_STATUS_MODE_SELFREF	0x03
#define MCTL_STATUS_SELFREF_TYPE	0x30
#define MCTL_STATUS_NORMAL_MASK		(MCTL_STATUS_MODE | \
					 MCTL_STATUS_SELFREF_TYPE)
#define MCTL_STATUS_NORMAL		MCTL_STATUS_MODE_NORMAL
/*
 * Power control.  Bit 0 lets the controller put the memory to sleep on its
 * own and bit 4 is reserved: setting either leaves every later access
 * waiting forever, so neither is ever written here.
 */
#define MCTL_PWRCTL			0x180
#define MCTL_PWRCTL_SELFREF_SW		BIT(11)
#define MCTL_UNK_18c			0x18c
#define MCTL_UNK_008			0x008
/* Read turnaround, worked out from the trained lanes. */
#define MCTL_DDRC_READ_LATENCY		0x588
#define MCTL_DDRC_READ_LATENCY_MASK	(0x3f << 16)
#define MCTL_DDRC_READ_LATENCY_BASE	0x15

#define MCTL_UNK_208			0x208
#define MCTL_UNK_220			0x220
#define MCTL_UNK_220_LPDDR5		0x0a090e01
#define MCTL_UNK_224			0x224

/* The refresh windows, kept in the quarter rate domain of the first point. */
#define MCTL_REFRESH			0xd00
#define MCTL_REFRESH_ENABLE		BIT(30)
/* Leave bringing the memory up to the training firmware. */
#define MCTL_REFRESH_SKIP_INIT		(BIT(31) | BIT(30))
#define MCTL_REFRESH_KEEP		0xfc00e000
#define MCTL_UNK_280			0x280
#define MCTL_UNK_288			0x288
#define MCTL_UNK_300			0x300
#define MCTL_UNK_308			0x308
#define MCTL_UNK_380			0x380
#define MCTL_UNK_500			0x500
#define MCTL_UNK_508			0x508
#define MCTL_DFI_MISC_FSP		(3 << 14)
#define MCTL_DFI_MISC_FSP_ONE		BIT(14)

/* Which frequency point the interface is running for. */
#define MCTL_DFI_MISC_FREQ(n)	((n) << 8)
#define MCTL_DFI_MISC_FREQ_MASK	0x1f00
#define MCTL_DFI_MISC_EXIT_TRAINING	(BIT(12) | BIT(0))
#define MCTL_DFI_MISC			0x510
#define MCTL_DFI_MISC_COMPLETE_EN	BIT(0)

#define MCTL_DFI_MISC_INIT_START	BIT(5)
#define MCTL_DFI_STATUS			0x514
#define MCTL_DFI_STATUS_READY		BIT(0)
#define MCTL_UNK_518			0x518
#define MCTL_QUASI_DYNAMIC_GATE		0xb84
/*
 * Registers the controller only takes on between these two: drop the
 * flag, write them, raise it, and wait for the controller to say it has
 * them.
 */
#define MCTL_PROGRAM			0xc80
#define MCTL_PROGRAM_OPEN		0
#define MCTL_PROGRAM_COMMIT		1
#define MCTL_PROGRAM_ACK		0xc84
#define MCTL_PROGRAM_ACK_DONE		BIT(0)
#define MCTL_QUASI_DYNAMIC_OPEN		BIT(0)
#define MCTL_BUS_WIDTH			0xc9c
#define MCTL_BUS_WIDTH_FULL		0x303
#define MCTL_BUS_WIDTH_HALF		1

/* Each timing instance is opened for programming through this. */
#define MCTL_DDRC_ENABLE		0xc00
#define MCTL_DDRC_ENABLE_ALL		0xff

/*
 * What the controller is told to do while the DRAM is being initialised:
 * hand over the mode registers, then let the DRAM come up.
 */
#define MCTL_DFI_MISC_IDLE		0x00010015
#define MCTL_DFI_MISC_WRITE_MR		0x00010004
#define MCTL_DFI_MISC_START_VAL		0x00010014

/*
 * The interconnect the rest of the SoC reaches memory through.  Its
 * registers are not in the manual, so these are named for what they do.
 */
#define NSI_BASE			((uintptr_t)0x02020000)
/*
 * The masters that reach the memory through the fabric.  The slots are
 * evenly spaced but not all of them are wired up on this part, so the
 * ones that are get named rather than counted.
 */
#define NSI_MASTER_PORT(n)		(NSI_BASE + 0x3a00 + (n) * 0x200)
#define NSI_MASTER_PORT_MASK_OFS	0x004
#define NSI_MASTER_PORT_ON		0x00000001
#define NSI_MASTER_PORT_ALL		0x0000ffff
/*
 * Each port group has a pair of these, one for reads and one for writes, and
 * both halves of both pairs want setting.
 */
#define NSI_QOS_READ(n)			(NSI_BASE + 0x4490 + (n) * 0x200)
#define NSI_QOS_READ_VALUE		0x10102010
#define NSI_QOS_WRITE(n)		(NSI_BASE + 0x4494 + (n) * 0x200)
#define NSI_QOS_WRITE_VALUE		0x08081008
#define NSI_QOS_GROUPS			2
#define NSI_DRAM_PORT			(NSI_BASE + 0x4818)
#define NSI_DRAM_PORT_OPEN		0x8002
#define NSI_DRAM_PORT_MASK		(NSI_BASE + 0x481c)
#define NSI_DRAM_PORT_MASK_ALL		0xffffffff
#define NSI_DRAM_PORT_MODE		(NSI_BASE + 0x4838)
#define NSI_DRAM_PORT_MODE_TWO_CH	2
#define NSI_SINGLE_CHANNEL_PORT		(NSI_BASE + 0x44a8)
#define NSI_SINGLE_CHANNEL_PORT_HIGH	(NSI_BASE + 0x4528)

/* Where the processor's own traffic enters the DRAM controller. */
#define AXI2HIF_BASE			((uintptr_t)0x0a030000)
#define AXI2HIF_ENABLE			(AXI2HIF_BASE + 0x008)
#define AXI2HIF_ENABLE_BOTH		2
#define AXI2HIF_PORT			(AXI2HIF_BASE + 0x018)
#define AXI2HIF_PORT_OPEN		0x8002
#define AXI2HIF_PORT_MASK		(AXI2HIF_BASE + 0x068)
#define AXI2HIF_PORT_MASK_ALL		0xffffffff
/* There is a second one of these beside the first, and it needs opening too. */
#define AXI2HIF_PORT_SECOND		(AXI2HIF_PORT + 0x10000)
#define AXI2HIF_PORT_MASK_SECOND	(AXI2HIF_PORT_MASK + 0x10000)
#define NSI_PORT_MODE_A			(NSI_BASE + 0x448c)
#define NSI_PORT_MODE_B			(NSI_BASE + 0x468c)
#define NSI_PORT_MODE_TWO_CH		2

/*
 * The PHY's registers are numbered the way Synopsys numbers them, and each
 * 16 bit register occupies two bytes of address space.
 */
#define PHY_BASE			((uintptr_t)0x0a900000)
#define PHY_REG(regnum)			(PHY_BASE + ((regnum) << 1))

/* Blocks within the PHY, by CPU address. */
#define PHY_DBYTE_BASE			((uintptr_t)0x0a920000)
#define PHY_DBYTE_STRIDE		0x2000
#define PHY_DBYTE(lane)			(PHY_DBYTE_BASE + (lane) * PHY_DBYTE_STRIDE)
#define PHY_DBYTE_COUNT			4
/* Which pad of each slice carries which command and address bit. */
#define PHY_CA_MAP			0x100
#define PHY_CA_MAP_COUNT		8
#define PHY_DBYTE_DRIVE			0x146
#define PHY_DBYTE_DRIVE_EVEN		0x0b3f
#define PHY_DBYTE_DRIVE_ODD		0x0b33
#define PHY_DBYTE_UNK_126		0x126

#define PHY_MASTER_BASE			((uintptr_t)0x0a940000)
#define PHY_MASTER_PLL			0x094
#define PHY_MASTER_DFI_CLK		0x096
#define PHY_MASTER_CHANNELS		0x0a2
/*
 * The band the PHY runs on once training is over.  The firmware leaves the
 * PHY on the band the last point trained at, which is not the one mission
 * mode uses, so the rate has to be put back by hand before the interface is
 * brought up.
 */
#define PHY_MASTER_RATE			0x098
#define PHY_MASTER_MISSION_PLL		0x0e3e
#define PHY_MASTER_MISSION_DFI_CLK	0x0e3e
#define PHY_MASTER_MISSION_RATE		0x280b
#define PHY_MASTER_PLL_CTRL		0x0b4
#define PHY_MASTER_PLL_CTRL2		0x0b6
#define PHY_MASTER_MISSION_PLL_CTRL	0x1062
#define PHY_MASTER_CHANNELS_TWO		3
#define PHY_MASTER_CHANNELS_ONE		1

/*
 * The address and command block: the reference voltage each half of the
 * interface samples against lives here, alongside the command timing.
 */
#define PHY_AC_BASE		((uintptr_t)0x0a960000)
/*
 * Which pad of the byte lane carries which data bit.  The firmware
 * rewrites these while it trains, so what a trained PHY reads back is not
 * what it was given.
 */
#define PHY_DQ_MAP_BASE			(PHY_AC_BASE + 0x120)
#define PHY_DQ_MAP(lane)		(PHY_DQ_MAP_BASE + (lane) * 0x2000)
#define PHY_DQ_MAP_COUNT		7
#define PHY_MSGBLOCK_STRIDE		0x2000
#define PHY_VREF_COUNT			2
#define PHY_VREF_DQ0			0x158
#define PHY_VREF_DQ1			0x15a
#define PHY_VREF_CA			0x15c
#define PHY_VREF_LPDDR5			0x0080
#define PHY_IMEM_BASE			((uintptr_t)0x0a9a0000)
#define PHY_IMEM_SIZE			0x10000
/* The message block sits in the PHY's data memory, right after the code. */
#define PHY_DMEM_BASE			((uintptr_t)0x0a9b0000)
#define PHY_DMEM_SIZE			0x10000
#define PHY_DMEM_STATIC_TAIL		0x46a
/* Fields, static tail, and the firmware data that follows them. */
#define PHY_MSG_SIZE			0x1400
/*
 * The command sequencer the training firmware drives the memory through,
 * and the block beside it, both with a bank per frequency point.
 */
#define PHY_PSTATE_STRIDE		0x2000
#define PHY_ACSM_BASE			((uintptr_t)0x0aa40000)
#define PHY_ACSM(pstate)		(PHY_ACSM_BASE + \
					 (pstate) * PHY_PSTATE_STRIDE)
#define PHY_ACSM_MRW			0x730
#define PHY_ACSM_MRW_OPCODE		0x8401
#define PHY_ACSM_MRW_SECOND		0x8400
/*
 * The sequencer's control block sits at one address for every frequency
 * point, unlike the command banks beside it: each point rewrites it with
 * its own values.
 */
#define PHY_INITENG_BASE			((uintptr_t)0x0aa20000)
#define PHY_INITENG_CTRL			(PHY_INITENG_BASE + 0x1000)
/* The gap the memory needs before the sequencer may drive it again. */
#define PHY_INITENG_SETTLE_NS		24
#define PHY_ACSM_MR_COMMANDS		(PHY_ACSM_BASE + 0x1ad0)
/* The debug and test block, which also gates the microcontroller's clocks. */
#define PHY_DRTUB_BASE			((uintptr_t)0x0aa80000)

/*
 * What the microcontroller inside the PHY runs on: bit 0 is its own
 * clock and bit 1 the one the registers around it answer from.  The
 * firmware needs both; once it has finished only the second is left on.
 */
#define PHY_MICRO_CLK			(PHY_DRTUB_BASE + 0x100)
#define PHY_MICRO_CLK_RUN		0x0003
#define PHY_MICRO_CLK_OFF		0x0000
/*
 * The pattern generator, which holds the command engine's instruction
 * store: one block per entry the engine can be pointed at.
 */
#define PHY_PPGC_BASE			((uintptr_t)0x0a9e0000)
#define PHY_PPGC_ACSM_BLOCKS		9
#define PHY_PPGC_ACSM_STRIDE		0x200

/* The window the firmware leaves its per lane results in. */
#define PHY_DBYTE_MAILBOX		((uintptr_t)0x0a982000)
#define PHY_MSGBLOCK_BASE		((uintptr_t)0x0a9b0000)
#define PHY_MSGBLOCK_READ_LATENCY	0x028
#define PHY_MSGBLOCK_WRITE_LATENCY	0x02c
#define PHY_LATENCY_LANES		4
#define PHY_DBYTE_MAILBOX_SIZE		0x2000

/* A register in a block the vendor code otherwise never touches. */
#define PHY_UNK_AA2_1FE			0x11fe

/*
 * APBONLY: the mailbox the training firmware talks through, and the switch
 * that decides whether the APB bus or the microcontroller owns the PHY's
 * instruction memory.
 */
#define PHY_APBONLY_BASE		((uintptr_t)0x0aaa0000)
/* Which of the sequencer's inputs the program is allowed to drive. */
#define PHY_SEQUENCER_OVERRIDE		(PHY_APBONLY_BASE + 0x1ce)
#define PHY_SEQUENCER_OVERRIDE_ON	0x0600
/* Clocks for the microcontroller and for the sequencer it drives. */
#define PHY_MICRO_CONT_MUX_SEL		(PHY_APBONLY_BASE + 0x000)
#define PHY_MICRO_CONT_MUX_SEL_APB	0
#define PHY_MICRO_CONT_MUX_SEL_UC	1
#define PHY_UCT_WRITE_PROT		(PHY_APBONLY_BASE + 0x008)
#define PHY_UCT_WRITE_PROT_MAIL_READY	BIT(0)
/* Told alongside the mailbox that its contents have been taken. */
#define PHY_UCT_ACK			(PHY_APBONLY_BASE + 0x066)
#define PHY_DCT_WRITE_PROT		(PHY_APBONLY_BASE + 0x062)
#define PHY_DCT_WRITE_PROT_ACK		BIT(0)
#define PHY_UCT_WRITE_ONLY_SHADOW	(PHY_APBONLY_BASE + 0x064)
#define PHY_UCT_DAT_WRITE_ONLY_SHADOW	(PHY_APBONLY_BASE + 0x068)
/*
 * Starting the training firmware: hold the microcontroller in reset and
 * stalled, let the reset go, then let it run.
 */
/*
 * The microcontroller's reset.  Stepping it down through these three
 * values is what starts the firmware; leaving it stalled is how a working
 * board parks it once training is over.
 */
#define PHY_MICRO_RESET			(PHY_APBONLY_BASE + 0x132)
#define PHY_MICRO_RESET_HELD		9
#define PHY_MICRO_RESET_STALLED		1
#define PHY_MICRO_RESET_GO		0

/*
 * Where the training firmware looks for the board's description.  Offsets
 * are from the start of the PHY's data memory.
 */
#define MSG_SEQUENCE_CTRL		0x004
#define MSG_DRAM_FREQ			0x006
#define MSG_PLL_BYPASS			0x008
#define MSG_DRAM_TYPE			0x00a
#define MSG_TCK				0x010
/*
 * How talkative the training firmware is.  Silenced, it sends one mail at
 * the end of a frequency point; lowered, it narrates, and every remark has
 * to be collected and acknowledged.
 */
#define MSG_HDT_CTRL			0x012
#define MSG_HDT_CTRL_QUIET		0xff
#define MSG_HDT_CTRL_VERBOSE		0xc8
#define MSG_PHY_CFG			0x016
/*
 * Where the firmware finds the command sequences it drives the memory
 * with, one block per frequency point.
 */
#define MSG_ACSM_START			0x0f0
#define MSG_ACSM_START_BASE		0x0058
#define MSG_ACSM_END			0x0f2
#define MSG_ACSM_END_BASE		0x0287
#define MSG_ACSM_PSTATE_STRIDE		0x400
#define MSG_UNK_010			0x010
#define MSG_UNK_0ca			0x0ca
#define MSG_UNK_0cc			0x0cc
#define MSG_UNK_0ca_VALUE		0x6060
#define MSG_TRAIN_2D			0x0ce
#define MSG_UNK_0e8			0x0e8
#define MSG_UNK_0e8_VALUE		0x002e
#define MSG_UNK_0ea			0x0ea
#define MSG_UNK_0ea_VALUE		0x0050
#define MSG_UNK_100			0x100
#define MSG_UNK_100_VALUE		0x0f01
#define MSG_UNK_102			0x102
#define MSG_UNK_104			0x104
#define MSG_UNK_408			0x408
#define MSG_UNK_424			0x424
#define MSG_UNK_426			0x426
#define MSG_UNK_43a			0x43a
#define MSG_UNK_45a			0x45a
#define MSG_X16_PRESENT			0x01c
#define MSG_CS_PRESENT			0x024
#define MSG_MISC			0x03e
#define MSG_CHANNELS			0x040
#define MSG_MR_BASE			0x05a
#define MSG_VREF_BASE			0x076
#define MSG_MR_TAIL			0x07e
#define MSG_MR22			0x096
#define MSG_TRAIN_2D			0x0ce
#define MSG_ACSM_POINTER		0x0f0
#define MSG_RANK_COUNT			0x102

/* What the firmware is told to do with a frequency point. */
#define MSG_SEQUENCE_SINGLE_POINT	0x30

/*
 * What the firmware has to say.  It reports progress as it goes, so only
 * these two end a frequency point.
 */
#define PHY_TRAINING_COMPLETE		7
/* A streaming message: an index, a count, and that many arguments. */
#define PHY_TRAINING_STREAM		8
#define PHY_TRAINING_FAILED		0xff

/* The PHY trains one register table per frequency point. */
#define PHY_PSTATE_COUNT		4

/* The firmware will not train a point slower than this, in transfers/s. */
#define PHY_MIN_TRAIN_RATE		0x640

/* PARA1 says how the memory is laid out. */
#define PARA1_COLUMNS(x)		((x) & 0xf)
#define PARA1_ROWS(x)			(((x) >> 4) & 0xff)
#define PARA1_BANK_CODE(x)		(((x) >> 12) & 3)
/* Not the ranks: the groups the banks are gathered into. */
#define PARA1_BANK_GROUPS(x)		(((x) >> 14) & 3)

/* What the memory is brought up as while it is being worked out. */
#define MCTL_PROBE_COLUMNS		0xb0eb
#define MCTL_PROBE_COLUMNS_X		0x30eb
#define MCTL_PROBE_ROWS			0x6118
#define MCTL_PROBE_ROWS_X		0x2118
#define MCTL_PROBE_ROWS_TOP		0x6128
#define MCTL_PROBE_ROWS_TOP_X		0x2128
#define MCTL_MIN_COLUMNS		7
#define MCTL_MAX_COLUMNS		11
#define MCTL_MIN_ROWS			12
#define MCTL_MAX_ROWS			17

/* PARA2 says how the memory is populated. */
#define PARA2_DUAL_RANK			BIT(0)
#define PARA2_BUS_FULL_WIDTH		BIT(12)
#define PARA2_WIDTH_BITS(x)		(((x) >> 12) & 0xf)
#define PARA2_TYPE(x)			((x) & 0xf)
#define PARA2_SIZE_CACHE(x)		(((x) >> 30) & 3)

/* TPR13 says a few things about how large the memory is. */
#define TPR13_THREE_QUARTER_DENSITY	0x70000

/* What the board's own parameters ask for. */
#define TPR13_TRAIN_ALL_PSTATES		BIT(2)
#define TPR13_TWO_CHANNELS		BIT(6)
#define TPR10_SKIP_MODE_REGISTERS	BIT(29)

/* The type number a board's own parameters use for the memory fitted. */
enum sunxi_dram_type {
	SUNXI_DRAM_TYPE_LPDDR4X = 8,
	SUNXI_DRAM_TYPE_LPDDR5,
};

/* What a board says about its DRAM.  Only what this driver reads is named. */
struct dram_para {
	enum sunxi_dram_type	type;
	u32			clk;
	u32			dx_odt;
	u32			dx_dri;
	u32			ca_dri;
	u32			odt_en;
	u32			para1;
	u32			para2;
	u32			mr1;
	u32			mr2;
	u32			mr3;
	u32			mr11;
	u32			mr12;
	u32			mr13;
	u32			mr14;
	u32			mr16;
	u32			mr17;
	u32			mr22;
	u32			tpr0;
	u32			tpr1;
	u32			tpr2;
	u32			tpr3;
	u32			tpr6;
	u32			tpr10;
	u32			tpr13;
};

/* How the memory turned out to be wired, as the shared helpers describe it. */
struct dram_config {
	u8	cols;
	u8	rows;
	u8	ranks;
	u8	bus_full_width;
};

/* The training firmware and the fixed tail of its message block. */
extern const u8 a733_phy_imem[];
extern const u8 a733_phy_imem_end[];
extern const u8 a733_dmem_extra[];
extern const u8 a733_dmem_extra_end[];
extern const u8 a733_msgblock_tail[];
extern const u8 a733_msgblock_tail_end[];

#endif /* _SUNXI_DRAM_SUN60I_A733_H */
