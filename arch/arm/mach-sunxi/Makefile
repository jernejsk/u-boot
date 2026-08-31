# SPDX-License-Identifier: GPL-2.0+
#
# (C) Copyright 2012 Henrik Nordstrom <henrik@henriknordstrom.net>
#
# Based on some other Makefile
# (C) Copyright 2000-2003
# Wolfgang Denk, DENX Software Engineering, wd@denx.de.

obj-y	+= board.o
obj-y	+= cpu_info.o
obj-y	+= dram_helpers.o
obj-$(CONFIG_SUN6I_PRCM)	+= prcm.o
obj-$(CONFIG_AXP_PMIC_BUS)	+= pmic_bus.o
obj-$(CONFIG_MACH_SUNIV)	+= clock_sun6i.o
obj-$(CONFIG_MACH_SUN4I)	+= clock_sun4i.o
obj-$(CONFIG_MACH_SUN5I)	+= clock_sun4i.o
obj-$(CONFIG_MACH_SUN6I)	+= clock_sun6i.o
obj-$(CONFIG_MACH_SUN7I)	+= clock_sun4i.o
obj-$(CONFIG_MACH_SUN50I)	+= clock_sun6i.o
ifdef CONFIG_MACH_SUN8I_A83T
obj-y				+= clock_sun8i_a83t.o
else
obj-$(CONFIG_MACH_SUN8I)	+= clock_sun6i.o
endif
obj-$(CONFIG_MACH_SUN9I)	+= clock_sun9i.o gtbus_sun9i.o
obj-$(CONFIG_SUN50I_GEN_H6)	+= clock_sun50i_h6.o
ifdef CONFIG_MACH_SUN60I_A733
obj-y	+= clock_sun60i_a733.o
else
obj-$(CONFIG_SUNXI_GEN_NCAT2)	+= clock_sun50i_h6.o
endif
ifndef CONFIG_ARM64
obj-y	+= timer.o
endif

ifdef CONFIG_XPL_BUILD
obj-y				+= clock.o
obj-$(CONFIG_MACH_SUNIV)	+= dram_suniv.o
obj-$(CONFIG_DRAM_SUN4I)	+= dram_sun4i.o
obj-$(CONFIG_DRAM_SUN6I)	+= dram_sun6i.o
obj-$(CONFIG_DRAM_SUN8I_A23)	+= dram_sun8i_a23.o
obj-$(CONFIG_DRAM_SUN8I_A33)	+= dram_sun8i_a33.o
obj-$(CONFIG_DRAM_SUN8I_A83T)	+= dram_sun8i_a83t.o
obj-$(CONFIG_DRAM_SUN9I)	+= dram_sun9i.o
obj-$(CONFIG_SPL_SPI_SUNXI)	+= spl_spi_sunxi.o
obj-$(CONFIG_SUNXI_DRAM_DW)	+= dram_sunxi_dw.o
obj-$(CONFIG_SUNXI_DRAM_DW)	+= dram_timings/
obj-$(CONFIG_DRAM_SUN50I_H6)	+= dram_sun50i_h6.o dram_dw_helpers.o
obj-$(CONFIG_DRAM_SUN50I_H6)	+= dram_timings/
obj-$(CONFIG_DRAM_SUN50I_H616)	+= dram_sun50i_h616.o dram_dw_helpers.o
obj-$(CONFIG_DRAM_SUN50I_H616)	+= dram_timings/
obj-$(CONFIG_DRAM_SUN50I_A133)	+= dram_sun50i_a133.o
obj-$(CONFIG_DRAM_SUN50I_A133)	+= dram_timings/
obj-$(CONFIG_MACH_SUN55I_A523)	+= dram_sun55i_a523.o dram_dw_helpers.o
obj-$(CONFIG_DRAM_SUN60I_A733)	+= dram_sun60i_a733.o dram_sun60i_a733_fw.o dram_dw_helpers.o
ifdef CONFIG_SUNXI_DRAM_VENDOR_LIB
CFLAGS_dram_sun60i_a733.o += -Dsunxi_dram_init=mine_dram_init -Dmctl_core_init=mine_core_init
endif
ifndef CONFIG_SUNXI_DRAM_VENDOR_LIB
endif

# DIAGNOSTIC: swap this tree's DRAM driver for the vendor's prebuilt one.
ifdef CONFIG_SUNXI_DRAM_VENDOR_LIB
obj-y += dram_vendor.o dram_vendor_lib.o
VENDOR_LIBDRAM := /home/jernej/research/allwinner/sdk/a733/brandy/dramlib/sun60iw2p1/spl_libdram/libdram
quiet_cmd_vendor_lib = COPY    $@
      cmd_vendor_lib = cp $< $@
$(obj)/dram_vendor_lib.o: $(VENDOR_LIBDRAM) FORCE
	$(call if_changed,vendor_lib)
endif
# the firmware paths may be relative to the source or the build directory
AFLAGS_dram_sun60i_a733_fw.o += -I$(srctree) -I$(objtree)
obj-$(CONFIG_DRAM_SUN55I_A523)	+= dram_timings/
endif
