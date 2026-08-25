// SPDX-License-Identifier: GPL-2.0+
/*
 * A733 clocks.
 *
 * (C) Copyright 2026 Jernej Skrabec <jernej.skrabec@gmail.com>
 *
 * The A733 lays its clock controller out differently from the H6 family:
 * every UART has a bus gating register of its own, and the PLLs sit at
 * their own offsets.  Only what the SPL needs is here.
 */

#include <asm/io.h>
#include <asm/arch/clock.h>
#include <asm/arch/cpu.h>
#include <asm/arch/prcm.h>

/* One bus gating and reset register per UART, four bytes apart. */
#define CCU_A733_UART_BGR(n)		((uintptr_t)SUNXI_CCM_BASE + 0x0e00 + \
					 (n) * 4)
#define CCU_A733_TWI_BGR(n)		((uintptr_t)SUNXI_CCM_BASE + 0x0e80 + \
					 (n) * 4)

/* The TWI the PMIC sits on is clocked by the always-on controller. */
#define CCU_A733_R_TWI_BGR		((uintptr_t)SUNXI_PRCM_BASE + 0x019c)
#define CCU_A733_R_TWI_PORT		5

/* The gate is in bit 0 and the reset in bit 16, as on every sunxi SoC. */
#define CCU_A733_BGR_GATE		BIT(0)
#define CCU_A733_BGR_RESET		BIT(16)

void clock_init_uart(void)
{
	setbits_le32(CCU_A733_UART_BGR(CONFIG_CONS_INDEX - 1),
		     CCU_A733_BGR_GATE | CCU_A733_BGR_RESET);
}

/*
 * The boot ROM leaves the PLLs running at rates that carry the SPL, so
 * there is nothing here yet.  Raising the CPU and bus clocks needs the
 * PLL_CPU and PLL_PERI setup from the manual's clock chapter.
 */
void clock_init_safe(void)
{
}

void clock_set_pll1(unsigned int clk)
{
}

/*
 * PLL_PERI0 is what the peripherals divide down from.  The boot ROM leaves
 * it at its default rate, which the manual gives as 600 MHz on its first
 * output.
 */
unsigned int clock_get_pll6(void)
{
	return 600000000;
}

int clock_twi_onoff(int port, int state)
{
	uintptr_t reg;

	if (port == CCU_A733_R_TWI_PORT)
		reg = CCU_A733_R_TWI_BGR;
	else if (port <= 4)
		reg = CCU_A733_TWI_BGR(port);
	else
		return -1;

	if (state)
		setbits_le32(reg, CCU_A733_BGR_GATE | CCU_A733_BGR_RESET);
	else
		clrbits_le32(reg, CCU_A733_BGR_GATE | CCU_A733_BGR_RESET);

	return 0;
}
