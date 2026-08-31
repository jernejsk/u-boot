// SPDX-License-Identifier: GPL-2.0+
/*
 * DIAGNOSTIC ONLY: bring the DRAM up with the vendor's prebuilt library
 * instead of this tree's driver.
 *
 * The point is to tell two failures apart.  If memory comes up here, the
 * chip is being set up correctly and the fault is in our own DRAM
 * procedure.  If it does not, our procedure is not the problem and
 * whatever the SPL does before DRAM init is.
 *
 * This is not a build anybody should ship: the library is not ours to
 * redistribute, and it forces the SPL to 32 bit.
 */

#include <stdio.h>
#include <asm/io.h>
#include <linux/string.h>
#include <stdbool.h>
#include <linux/compiler.h>
#include <linux/delay.h>
#include <configs/sunxi-common.h>
#include <asm/arch/dram_sun60i_a733.h>
#include <asm/arch/clock.h>
#include <asm/arch/cpu.h>
#include <init.h>
#include <linux/types.h>

/* The library's entry point.  Returns the size it found, or zero. */
#define CONSOLE_WAIT_MS 5000
#define RUN_MINE 0

int init_DRAM(int type, void *para);
void mctl_sys_init(void *para);

/*
 * The parameter block the vendor's own boot loader passes for this board,
 * taken verbatim so the library sees byte for byte what it expects.
 */
static void raw_putc(char c);

u8 vendor_para[208] __aligned(8) = {
	0x08, 0x07, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00,
	0x0e, 0x0e, 0x0e, 0x0e, 0x0f, 0x0f, 0x0f, 0x0f,
	0x0f, 0x0e, 0x03, 0xec, 0x00, 0x00, 0x00, 0x00,
	0x0a, 0xa1, 0x00, 0x00, 0x01, 0x10, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x12, 0x00, 0x00, 0x00,
	0x44, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x34, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x86, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x40, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x03, 0x05, 0x08, 0x11, 0x00, 0x38, 0x00, 0x00,
	0x14, 0x35, 0x00, 0x00, 0x00, 0x00, 0x5f, 0x32,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x65, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x02, 0x09, 0x02, 0x01,
	0xff, 0xff, 0x00, 0x00, 0x02, 0x0a, 0x02, 0x01,
	0xff, 0xff, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
	0x02, 0x00, 0x07, 0xff, 0xff, 0xff, 0x00, 0x00,
	0x02, 0x01, 0x07, 0xff, 0xff, 0xff, 0x00, 0x00,
	0x02, 0x02, 0x07, 0xff, 0xff, 0xff, 0x00, 0x00,
	0x02, 0x03, 0x07, 0xff, 0xff, 0xff, 0x00, 0x00,
	0x00, 0x52, 0x41, 0x57, 0xb6, 0xe9, 0x00, 0x00,
	0x06, 0x02, 0x02, 0x01, 0x01, 0xff, 0x00, 0x00,
	0x06, 0x03, 0x02, 0x01, 0x01, 0xff, 0x00, 0x00,
};

/*
 * The library asks for these.  The rails this board needs are already up
 * by the time DRAM init runs, and the security glitch workaround is not
 * something the SPL wants, so both are answered with nothing.
 */
int set_ddr_voltage_ext(int vol)
{
	return 0;
}

void sunxi_smc_en_with_glitch_workaround(void)
{
	raw_putc('S');
	raw_putc('T');
}

/*
 * Walk a stride of memory writing a value derived from the address and
 * reading it straight back, so a dead bus shows up as everything failing
 * rather than as a plausible looking size.
 */
static unsigned int mctl_memtest(unsigned long mbytes)
{
	unsigned long base = CFG_SYS_SDRAM_BASE;
	unsigned int bad = 0, n = 0;
	unsigned long off;

	for (off = 0; off < (mbytes << 20); off += 0x40000) {
		u32 pat = 0x5a5a0000 + (u32)off;

		writel(pat, base + off);
		writel(~pat, base + off + 4);
		n++;
		if (readl(base + off) != pat ||
		    readl(base + off + 4) != (u32)~pat)
			bad++;
	}

	printf("DRAM: memtest %u bad of %u\n", bad, n);

	return bad;
}

/*
 * The library reaches out to us for delays and block moves.  Counting those
 * calls and reporting them as they go turns a silent hang into a position:
 * the last number printed says how far the library got.
 */
void __real_udelay(unsigned long us);
void *__real_memcpy(void *d, const void *s, size_t n);
void *__real_memset(void *d, int c, size_t n);
unsigned int __real___aeabi_uidiv(unsigned int n, unsigned int d);
int __real___aeabi_idiv(int n, int d);

extern char __bss_start[], __bss_end[], _start[];

static unsigned int trace_udelay, trace_memcpy, trace_memset, trace_div;
/*
 * Non-zero initialised so it lands in .data rather than .bss: the flag has
 * to be trustworthy before anything has cleared the BSS.
 */
u32 trace_flag = 0x600df00d;
#define TRACE_ARMED 0xa5a5a5a5
#define trace_on (trace_flag == TRACE_ARMED)

/*
 * The library reconfigures the clock tree the timer runs from, and once it
 * has done so the timer based delay never returns: the very first delay the
 * library asks for after that hangs the machine.  Once the library is
 * running, count the delay out on the processor instead, which does not care
 * what the clocks are doing.  The loop is deliberately slow rather than
 * calibrated: memory initialisation only cares that a delay is long enough.
 */
void __wrap_udelay(unsigned long us)
{
	volatile unsigned long i;

	if (!trace_on) {
		__real_udelay(us);
		return;
	}

	for (i = 0; i < us * 300UL + 300UL; i++)
		barrier();
}

/*
 * The divide helpers are the only thing left that a loop can call without
 * reaching udelay, so counting them says whether the machine is computing
 * or waiting on a register.
 */
unsigned int __wrap___aeabi_uidiv(unsigned int n, unsigned int d)
{
	if (trace_on && ++trace_div % 64 == 0)
		raw_putc('/');
	return __real___aeabi_uidiv(n, d);
}

int __wrap___aeabi_idiv(int n, int d)
{
	if (trace_on && ++trace_div % 64 == 0)
		raw_putc('i');
	return __real___aeabi_idiv(n, d);
}

void *__wrap_memcpy(void *d, const void *s, size_t n)
{
	if (trace_on)
		raw_putc('c');
	return __real_memcpy(d, s, n);
}

void *__wrap_memset(void *d, int c, size_t n)
{
	if (trace_on)
		raw_putc('m');
	return __real_memset(d, c, n);
}

/*
 * Put one character on the port without going near the console driver, so
 * a marker cannot be lost to anything the driver depends on.
 */
static void raw_putc(char c)
{
	unsigned int wait = 100000;

	/* Bounded, so a port that never drains cannot become the hang. */
	while (wait-- && !(readl(0x02500014) & 0x20))
		;
	writel(c, 0x02500000);
}

/*
 * Bring the console back from scratch.  A silent machine can mean the
 * processor stopped, or it can mean something took the port's clock away
 * while the processor carried on; putting the port back tells the two
 * apart.
 */
static void __maybe_unused console_kick(void)
{
	uintptr_t uart = 0x02500000;

	writel(APB2_CLK_SRC_OSC24M | APB2_CLK_RATE_N_1 | APB2_CLK_RATE_M(1),
	       SUNXI_CCM_BASE + CCU_H6_APB2_CFG);
	setbits_le32(SUNXI_CCM_BASE + CCU_H6_UART_GATE_RESET, BIT(0));
	setbits_le32(SUNXI_CCM_BASE + CCU_H6_UART_GATE_RESET,
		     BIT(RESET_SHIFT));

	writel(0x80, uart + 0x0c);	/* let the divisor be written */
	writel(13, uart + 0x00);	/* 115200 from 24 MHz */
	writel(0, uart + 0x04);
	writel(0x03, uart + 0x0c);	/* 8N1 */
	writel(0x07, uart + 0x08);	/* fifos on and emptied */
}

void phy_dump(const char *tag)
{
	static const struct { uintptr_t base; unsigned int len; char id; } b[] = {
		{ 0x0aa40000, 0x2000, 'A' }, { 0x0aa20000, 0x2000, 'I' },	/* ACSM registers and operand RAM */
		{ 0x0aaa0000, 0x0040, 'P' },	/* APBONLY */
		{ 0x0a920000, 0x0400, '0' }, { 0x0a922000, 0x0400, '1' },
		{ 0x0a924000, 0x0400, '2' }, { 0x0a926000, 0x0400, '3' },
		{ 0x0a940000, 0x0800, 'M' },
		{ 0x0a960000, 0x0800, 'X' }, { 0x0a962000, 0x0800, 'Y' },
	};
	unsigned int n, o;

	writew(0, 0x0aaa0000);
	udelay(1);
	for (n = 0; n < ARRAY_SIZE(b); n++) {
		printf("PHY%s%c", tag, b[n].id);
		for (o = 0; o < b[n].len; o += 2)
			if (readw(b[n].base + o))
				printf(" %04x=%04x", o, readw(b[n].base + o));
		printf("\n");
	}
	printf("PHYEND\n");
}

unsigned long sunxi_dram_init(void)
{
	int size;

	/*
	 * DRAM init runs out of board_init_f, which is before the SPL
	 * clears the BSS, so the library's own variables still hold
	 * whatever the SRAM came up with.  The vendor's loader has zeroed
	 * them by the time it calls in, so do that here too.
	 */
	__real_memset(__bss_start, 0, __bss_end - __bss_start);

	/*
	 * The clock control registers the library is about to program are
	 * write protected out of reset.  The vendor's loader lifts that
	 * before it calls in; without it the writes are dropped and the
	 * library waits forever for a lock that cannot arrive.
	 */
	clrsetbits_le32(CCU_PLL_CFG_LOCK, 0x07000000, CCU_PLL_CFG_UNLOCK);

	/* What the memory needs from the rest of the chip, as boot0 does
	 * before it calls the library. */
	setbits_le32(SYS_CFG_DRAM_CTL, SYS_CFG_DRAM_CTL_ON);

	mdelay(CONSOLE_WAIT_MS);	/* let the console adapter enumerate */
	printf("DRAM: vendor library\n");
	raw_putc('<');
	trace_flag = TRACE_ARMED;

	/*
	 * Point the fault vectors at the SPL's own table and select the low
	 * vector base, so a fault lands in a handler that says so instead
	 * of wherever the vectors happened to point.
	 */
	{
		u32 sctlr;

		asm volatile("mrc p15, 0, %0, c1, c0, 0" : "=r" (sctlr));
		sctlr &= ~(1 << 13);
		asm volatile("mcr p15, 0, %0, c1, c0, 0" : : "r" (sctlr));
		asm volatile("mcr p15, 0, %0, c12, c0, 0" : : "r" (_start));
		isb();
	}



	if (RUN_MINE) {
		extern unsigned long mine_dram_init(void);

		trace_flag = 0;		/* our driver wants real delays */
		size = mine_dram_init() >> 20;
	} else {
		size = init_DRAM(0, vendor_para);
	}
	raw_putc('>');
	printf("DRAM: vendor library returned %d\n", size);

	if (size <= 0)
		return 0;

	{
		/* ask each channel's memory who it is */
		unsigned int c;

		static const u8 mrs[] = { 0, 1, 2, 3, 4, 5, 8, 16, 17, 18,
					  19, 20, 41 };
		unsigned int q;

		for (c = 0; c < 2; c++) {
			uintptr_t b = 0x0a110000 + c * 0x400000;
			unsigned int t;

			printf("MRS ch%u", c);
			for (q = 0; q < ARRAY_SIZE(mrs); q++) {
				for (t = 0; t < 100000; t++)
					if (!(readl(b + 0x90) & 1))
						break;
				writel(0x11, b + 0x80);
				writel(mrs[q] << 8, b + 0x84);
				writel(0x80000011, b + 0x80);
				for (t = 0; t < 100000; t++)
					if (!(readl(b + 0x80) & 0x80000000))
						break;
				printf(" %u=%04x", mrs[q],
				       (readl(c ? 0x0a020040 : 0x0a02002c)
					>> 8) & 0xff);
			}
			printf("\n");
		}
	}

	phy_dump(RUN_MINE ? "mine" : "lib");

	{
		/* take the CSR bus back, or the PHY answers zero */
		writew(0, 0x0aaa0000);
		udelay(1);
		printf("AC ch0 660=%04x  ch1 660=%04x  ch0 65e=%04x "
		       "ch1 65e=%04x\n",
		       readw(0x0a960660), readw(0x0a962660),
		       readw(0x0a96065e), readw(0x0a96265e));
	}

	{
		/* does channel 1's half alias onto channel 0's? */
		volatile u32 *a = (volatile u32 *)(CFG_SYS_SDRAM_BASE);
		volatile u32 *b = (volatile u32 *)(CFG_SYS_SDRAM_BASE + 0x80);

		unsigned int k;

		{
			static const u16 off[] = { 0x26,0x28,0x2a,0x2c,0x2e,
						   0x30,0x40,0x42,0x44,0x46,
						   0x48,0x4a,0x4c };
			unsigned int q;

			writew(0, 0x0aaa0000);	/* read DMEM, not zeros */
			udelay(1);
			printf("DFIMRL");
			for (q = 0; q < ARRAY_SIZE(off); q++)
				printf(" %02x=%04x", off[q],
				       readw(0x0a9b0000 + off[q]));
			printf("\n");
		}
		printf("RDLAT ch0 d04=%08x d08=%08x 008=%08x 060=%08x\n",
		       readl(0x0a100d04), readl(0x0a100d08),
		       readl(0x0a100008), readl(0x0a100060));
		printf("RDLAT ch1 d04=%08x d08=%08x 008=%08x 060=%08x\n",
		       readl(0x0a500d04), readl(0x0a500d08),
		       readl(0x0a500008), readl(0x0a500060));
		printf("GEOM ch0 c9c=%08x mstr=%08x  ch1 c9c=%08x mstr=%08x\n",
		       readl(0x0a110c9c), readl(0x0a110000),
		       readl(0x0a510c9c), readl(0x0a510000));
		printf("GEOM amap0 004=%08x 00c=%08x 010=%08x 014=%08x "
		       "018=%08x\n", readl(0x0a130004), readl(0x0a13000c),
		       readl(0x0a130010), readl(0x0a130014), readl(0x0a130018));
		printf("GEOM amap1 004=%08x 00c=%08x 010=%08x 014=%08x "
		       "018=%08x\n", readl(0x0a530004), readl(0x0a53000c),
		       readl(0x0a530010), readl(0x0a530014), readl(0x0a530018));

		printf("WALK ch0:");
		for (k = 0; k < 32; k++) {
			*a = 1u << k;
			printf("%c", *a == (1u << k) ? 'o' : '.');
		}
		printf("\nWALK ch1:");
		for (k = 0; k < 32; k++) {
			*b = 1u << k;
			printf("%c", *b == (1u << k) ? 'o' : '.');
		}
		printf("\n");
	}

	{
		volatile u32 *q = (volatile u32 *)CFG_SYS_SDRAM_BASE;
		unsigned int k, bad = 0;

		for (k = 0; k < 0x10000; k++)
			q[k] = k * 0x01010101u;
		for (k = 0; k < 0x10000; k++)
			if (q[k] != k * 0x01010101u)
				bad++;
		printf("DENSE %u bad of %u ", bad, 0x10000);
		for (k = 0; k < 48; k++)
			printf("%c", q[k] == k * 0x01010101u ? 'o' : '.');
		printf("\n");
	}

	return (unsigned long)size << 20;
}
