/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * The A733 PHY trains itself with firmware that has to be in the SPL.
 *
 * The image is not carried in this tree: point
 * CONFIG_SUNXI_DRAM_A733_PHY_FIRMWARE at a file and it is built in.
 */

	.section .rodata.a733_phy_imem, "a"
	.balign 4

	.global a733_phy_imem
a733_phy_imem:
	.incbin CONFIG_SUNXI_DRAM_A733_PHY_FIRMWARE
	.global a733_phy_imem_end
a733_phy_imem_end:

	.balign 4
	.global a733_msgblock_tail
a733_msgblock_tail:
	.incbin CONFIG_SUNXI_DRAM_A733_MSGBLOCK_TAIL
	.global a733_msgblock_tail_end
a733_msgblock_tail_end:

	.balign 4
	.global a733_dmem_extra
a733_dmem_extra:
	.incbin CONFIG_SUNXI_DRAM_A733_DMEM_EXTRA
	.global a733_dmem_extra_end
a733_dmem_extra_end:
