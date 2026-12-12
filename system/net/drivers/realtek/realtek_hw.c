// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2012 Michael Brown <mbrown@fensystems.co.uk>.
 *
 * (EEPROM code originally implemented for rtl8139.c)
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; version 2 only.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
 * 02110-1301, USA.
 */

#include <ipxe/compiler.h>

FILE_LICENCE ( GPL2_ONLY );
FILE_SECBOOT ( PERMITTED );

#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <byteswap.h>
#include <ipxe/netdevice.h>
#include <ipxe/ethernet.h>
#include <ipxe/if_ether.h>
#include <ipxe/iobuf.h>
#include <ipxe/pci.h>
#include <ipxe/dma.h>
#include <ipxe/io.h>
#include <ipxe/timer.h>
#include <ipxe/mii.h>
#include "../../core.h"
#include "../../eeprom.h"
#include "../../phy.h"
#include "realtek_hw.h"
#include "realtek_8125_tables.h"
#include "realtek_8127_tables.h"

/* memtest86+ adaptation: direct current-image PHY helpers. */
static int realtek_mii_read ( struct realtek_nic *rtl, unsigned int reg );
static int realtek_mii_write ( struct realtek_nic *rtl, unsigned int reg,
			       unsigned int data );
static bool realtek_detect ( struct realtek_nic *rtl );

/** @file
 *
 * Realtek 10/100/1000 network card driver
 *
 * Based on the following datasheets:
 *
 *    http://www.datasheetarchive.com/dl/Datasheets-8/DSA-153536.pdf
 *    http://www.datasheetarchive.com/indexdl/Datasheet-028/DSA00494723.pdf
 */

/******************************************************************************
 *
 * Debugging
 *
 ******************************************************************************
 */

/**
 * Dump all registers (for debugging)
 *
 * @v rtl		Realtek device
 */
static __attribute__ (( unused )) void realtek_dump ( struct realtek_nic *rtl ){
	uint8_t regs[256];
	unsigned int i;

	/* Do nothing unless debug output is enabled */
	if ( ! DBG_LOG )
		return;

	/* Dump registers (via byte accesses; may not work for all registers) */
	for ( i = 0 ; i < sizeof ( regs ) ; i++ )
		regs[i] = readb ( rtl->regs + i );
	DBGC ( rtl, "REALTEK %p register dump:\n", rtl );
	DBGC_HDA ( rtl, 0, regs, sizeof ( regs ) );
}

/******************************************************************************
 *
 * EEPROM interface
 *
 ******************************************************************************
 */

/**
 * Initialise EEPROM
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_init_eeprom ( struct realtek_nic *rtl ) {
	uint16_t id;

	/* Detect EEPROM type */
	rtl->eeprom_bits = ( readl ( rtl->regs + RTL_RCR ) & RTL_RCR_9356SEL ) ?
		8 : 6;

	/* Check for EEPROM presence.  Some onboard NICs will have no
	 * EEPROM connected, with the BIOS being responsible for
	 * programming the initial register values.
	 */
	if ( ! net_eeprom_93_read ( ( uintptr_t ) rtl->regs + RTL_9346CR,
				    rtl->eeprom_bits, RTL_EEPROM_ID, &id ) ) {
		DBGC ( rtl, "REALTEK %p could not read EEPROM ID\n", rtl );
		return -EIO;
	}
	if ( id != RTL_EEPROM_ID_MAGIC ) {
		DBGC ( rtl, "REALTEK %p EEPROM ID incorrect (%#04x); assuming "
		       "no EEPROM\n", rtl, id );
		return -ENODEV;
	}

	return 0;
}

/**
 * Fetch MAC address from EEPROM
 *
 * @v rtl		Realtek device
 * @v hw_addr		Hardware address to fill in
 * @ret rc		Return status code
 */
static int realtek_fetch_mac_eeprom ( struct realtek_nic *rtl,
				      uint8_t *hw_addr ) {
	uint16_t word;
	unsigned int i;

	for ( i = 0 ; i < 3 ; i++ ) {
		if ( ! net_eeprom_93_read ( ( uintptr_t ) rtl->regs + RTL_9346CR,
					    rtl->eeprom_bits,
					    RTL_EEPROM_MAC + i, &word ) )
			return -EIO;
		hw_addr[ ( i * 2 ) ] = word;
		hw_addr[ ( i * 2 ) + 1 ] = ( word >> 8 );
	}

	return 0;
}

/******************************************************************************
 *
 * GPHY OCP interface
 *
 ******************************************************************************
 */

/**
 * Read from GPHY OCP register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @ret value		Data read, or negative error
 */
static int realtek_gphy_ocp_read ( struct realtek_nic *rtl, uint32_t reg ) {
	uint32_t value;
	unsigned int i;

	/* OCP registers are 16-bit and must be 2-byte aligned */
	if ( reg & 0xffff0001 )
		return -EINVAL;

	/* Initiate read */
	writel ( ( reg << 15 ), rtl->regs + RTL_GPHY_OCP );

	/* Wait for read to complete */
	for ( i = 0 ; i < RTL_GPHY_OCP_MAX_WAIT_US ; i++ ) {
		value = readl ( rtl->regs + RTL_GPHY_OCP );
		if ( value & RTL_OCPAR_FLAG )
			return ( value & RTL_EPHYAR_DATA_MASK );
		udelay ( 1 );
	}

	DBGC ( rtl, "REALTEK %p timed out waiting for GPHY OCP read\n", rtl );
	return -ETIMEDOUT;
}

/**
 * Write to GPHY OCP register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @v data		Data to write
 */
static void realtek_gphy_ocp_write ( struct realtek_nic *rtl, uint32_t reg,
				     uint32_t data ) {
	unsigned int i;

	/* OCP registers are 16-bit and must be 2-byte aligned */
	if ( reg & 0xffff0001 )
		return;

	/* Initiate write */
	writel ( ( RTL_OCPAR_FLAG | ( reg << 15 ) | data ),
		 rtl->regs + RTL_GPHY_OCP );

	/* Wait for write to complete */
	for ( i = 0 ; i < RTL_GPHY_OCP_MAX_WAIT_US ; i++ ) {
		if ( ! ( readl ( rtl->regs + RTL_GPHY_OCP ) & RTL_OCPAR_FLAG ) )
			return;
		udelay ( 1 );
	}

	DBGC ( rtl, "REALTEK %p timed out waiting for GPHY OCP write\n", rtl );
}

/**
 * Modify GPHY OCP register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @v clear		Bits to clear
 * @v set		Bits to set
 */
static void realtek_gphy_ocp_modify ( struct realtek_nic *rtl, uint32_t reg,
				      uint32_t clear, uint32_t set ) {
	int data;

	data = realtek_gphy_ocp_read ( rtl, reg );
	if ( data < 0 )
		return;
	data &= ~clear;
	data |= set;
	realtek_gphy_ocp_write ( rtl, reg, data );
}

/**
 * Read from CSI register
 *
 * @v rtl		Realtek device
 * @v addr		PCI configuration space address
 * @ret value		Data read, or all ones on error
 */
static uint32_t realtek_csi_read ( struct realtek_nic *rtl,
				   unsigned int addr ) {
	uint32_t value;
	unsigned int i;

	/* Initiate read */
	writel ( ( ( addr & RTL_CSIAR_ADDR_MASK ) | RTL_CSIAR_BYTE_ENABLE |
		   ( PCI_FUNC ( rtl->pci->busdevfn ) << 16 ) ),
		 rtl->regs + RTL_CSIAR );

	/* Wait for read to complete */
	for ( i = 0 ; i < RTL_MII_MAX_WAIT_US ; i++ ) {
		value = readl ( rtl->regs + RTL_CSIAR );
		if ( value & RTL_CSIAR_FLAG )
			return readl ( rtl->regs + RTL_CSIDR );
		udelay ( 1 );
	}

	DBGC ( rtl, "REALTEK %p timed out waiting for CSI read\n", rtl );
	return ~0;
}

/**
 * Write to CSI register
 *
 * @v rtl		Realtek device
 * @v addr		PCI configuration space address
 * @v value		Data to write
 */
static void realtek_csi_write ( struct realtek_nic *rtl, unsigned int addr,
				uint32_t value ) {
	unsigned int i;

	/* Initiate write */
	writel ( value, rtl->regs + RTL_CSIDR );
	writel ( ( RTL_CSIAR_FLAG | ( addr & RTL_CSIAR_ADDR_MASK ) |
		   RTL_CSIAR_BYTE_ENABLE |
		   ( PCI_FUNC ( rtl->pci->busdevfn ) << 16 ) ),
		 rtl->regs + RTL_CSIAR );

	/* Wait for write to complete */
	for ( i = 0 ; i < RTL_MII_MAX_WAIT_US ; i++ ) {
		if ( ! ( readl ( rtl->regs + RTL_CSIAR ) & RTL_CSIAR_FLAG ) )
			return;
		udelay ( 1 );
	}

	DBGC ( rtl, "REALTEK %p timed out waiting for CSI write\n", rtl );
}

/**
 * Modify CSI register
 *
 * @v rtl		Realtek device
 * @v addr		PCI configuration space address
 * @v clear		Bits to clear
 * @v set		Bits to set
 */
static void realtek_csi_modify ( struct realtek_nic *rtl, unsigned int addr,
				 uint32_t clear, uint32_t set ) {
	uint32_t value;

	value = realtek_csi_read ( rtl, addr );
	value &= ~clear;
	value |= set;
	realtek_csi_write ( rtl, addr, value );
}

/******************************************************************************
 *
 * RTL8125 hardware initialisation
 *
 ******************************************************************************
 */

/**
 * Detect RTL8125 chip version
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_detect_8125 ( struct realtek_nic *rtl ) {
	const struct realtek_chip_version *chip;
	uint32_t txconfig;
	unsigned int xid;
	unsigned int i;

	/* Read chip ID from TxConfig register */
	txconfig = readl ( rtl->regs + RTL_TCR );
	if ( txconfig == 0xffffffff )
		return -ENODEV;
	xid = ( ( txconfig >> 20 ) & 0xfcf );

	/* Search for matching chip version */
	for ( i = 0 ; i < ( sizeof ( realtek_8125_versions ) /
			    sizeof ( realtek_8125_versions[0] ) ) ; i++ ) {
		chip = &realtek_8125_versions[i];
		if ( ( xid & chip->mask ) == chip->value ) {
			rtl->mac_ver = chip->version;
			return 0;
		}
	}

	return -ENODEV;
}

/**
 * Read from MAC OCP register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @ret value		Data read
 */
static uint32_t realtek_mac_ocp_read ( struct realtek_nic *rtl,
				       uint32_t reg ) {

	/* OCP registers are 16-bit and must be 2-byte aligned */
	if ( reg & 0xffff0001 )
		return 0;

	/* Initiate read */
	writel ( ( reg << 15 ), rtl->regs + RTL_OCPDR );

	/* Return register value */
	return readl ( rtl->regs + RTL_OCPDR );
}

/**
 * Write to MAC OCP register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @v data		Data to write
 */
static void realtek_mac_ocp_write ( struct realtek_nic *rtl, uint32_t reg,
				    uint32_t data ) {

	/* OCP registers are 16-bit and must be 2-byte aligned */
	if ( reg & 0xffff0001 )
		return;

	/* Initiate write */
	writel ( ( RTL_OCPAR_FLAG | ( reg << 15 ) | data ),
		 rtl->regs + RTL_OCPDR );
}

/**
 * Modify MAC OCP register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @v clear		Bits to clear
 * @v set		Bits to set
 */
static void realtek_mac_ocp_modify ( struct realtek_nic *rtl, uint32_t reg,
				     uint32_t clear, uint32_t set ) {
	uint16_t data;

	data = realtek_mac_ocp_read ( rtl, reg );
	data &= ~clear;
	data |= set;
	realtek_mac_ocp_write ( rtl, reg, data );
}

/**
 * Write to EPHY register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @v value		Value to write
 */
static void realtek_ephy_write ( struct realtek_nic *rtl, unsigned int reg,
				 unsigned int value ) {
	unsigned int i;

	/* Initiate write */
	writel ( ( RTL_EPHYAR_FLAG | ( value & RTL_EPHYAR_DATA_MASK ) |
		   ( ( reg & RTL_EPHYAR_REG_MASK ) << RTL_EPHYAR_REG_SHIFT ) ),
		 rtl->regs + RTL_EPHYAR );

	/* Wait for write to complete */
	for ( i = 0 ; i < RTL_MII_MAX_WAIT_US ; i++ ) {
		if ( ! ( readl ( rtl->regs + RTL_EPHYAR ) & RTL_EPHYAR_FLAG ) )
			return;
		udelay ( 1 );
	}

	DBGC ( rtl, "REALTEK %p timed out waiting for EPHY write\n", rtl );
}

/**
 * Initialise RTL8125 hardware
 *
 * @v rtl		Realtek device
 */
static void realtek_hw_start_8125 ( struct realtek_nic *rtl ) {
	const struct realtek_ephy_init *ephy = NULL;
	unsigned int count = 0;
	unsigned int i;

	/* Configure EPHY registers, as applicable */
	switch ( rtl->mac_ver ) {
	case 61:
		ephy = realtek_8125a_ephy;
		count = ( sizeof ( realtek_8125a_ephy ) /
			  sizeof ( realtek_8125a_ephy[0] ) );
		break;
	case 63:
		ephy = realtek_8125b_ephy;
		count = ( sizeof ( realtek_8125b_ephy ) /
			  sizeof ( realtek_8125b_ephy[0] ) );
		break;
	default:
		break;
	}
	for ( i = 0 ; i < count ; i++ )
		realtek_ephy_write ( rtl, ephy[i].reg, ephy[i].value );

	/* Disable L2/L3 power state */
	writeb ( ( readb ( rtl->regs + RTL_CONFIG3 ) &
		   ~RTL_CONFIG3_RDY_TO_L23 ), rtl->regs + RTL_CONFIG3 );

	/* Configure common registers */
	writew ( 0x221b, rtl->regs + 0x382 );
	writel ( 0, rtl->regs + RTL_RSS_CTRL_8125 );
	writew ( 0, rtl->regs + RTL_Q_NUM_CTRL_8125 );

	/* Disable UPS */
	realtek_mac_ocp_modify ( rtl, 0xd40a, 0x0010, 0x0000 );

	/* Disable PCIe clock request */
	writeb ( ( readb ( rtl->regs + RTL_CONFIG1 ) & ~0x10 ),
		 rtl->regs + RTL_CONFIG1 );

	realtek_mac_ocp_write ( rtl, 0xc140, 0xffff );
	realtek_mac_ocp_write ( rtl, 0xc142, 0xffff );
	realtek_mac_ocp_modify ( rtl, 0xd3e2, 0x0fff, 0x03a9 );
	realtek_mac_ocp_modify ( rtl, 0xd3e4, 0x00ff, 0x0000 );
	realtek_mac_ocp_modify ( rtl, 0xe860, 0x0000, 0x0080 );

	/* Disable new TX descriptor format */
	realtek_mac_ocp_modify ( rtl, 0xeb58, 0x0001, 0x0000 );

	/* Disable ZRXDC timeout reporting */
	if ( ( rtl->mac_ver == 70 ) || ( rtl->mac_ver == 80 ) )
		writeb ( ( readb ( rtl->regs + 0xd8 ) & ~0x02 ),
			 rtl->regs + 0xd8 );

	/* Configure descriptor ring behaviour */
	/* memtest86+ adaptation: RTL8127 descriptor-ring deltas. */
	if ( rtl->mac_ver == 80 ) {
		realtek_mac_ocp_modify ( rtl, 0xe614, 0x0f00, 0x0f00 );
		realtek_mac_ocp_modify ( rtl, 0xe63e, 0x0c30, 0x0020 );
	} else if ( rtl->mac_ver == 70 ) {
		realtek_mac_ocp_modify ( rtl, 0xe614, 0x0700, 0x0400 );
	} else if ( rtl->mac_ver == 63 ) {
		realtek_mac_ocp_modify ( rtl, 0xe614, 0x0700, 0x0200 );
		realtek_mac_ocp_modify ( rtl, 0xe63e, 0x0c30, 0x0000 );
	} else {
		realtek_mac_ocp_modify ( rtl, 0xe614, 0x0700, 0x0300 );
		realtek_mac_ocp_modify ( rtl, 0xe63e, 0x0c30, 0x0020 );
	}

	realtek_mac_ocp_modify ( rtl, 0xc0b4, 0x0000, 0x000c );
	realtek_mac_ocp_modify ( rtl, 0xeb6a, 0x00ff, 0x0033 );
	realtek_mac_ocp_modify ( rtl, 0xeb50, 0x03e0, 0x0040 );
	realtek_mac_ocp_modify ( rtl, 0xe056, 0x00f0, 0x0000 );
	realtek_mac_ocp_modify ( rtl, 0xe040, 0x1000, 0x0000 );
	realtek_mac_ocp_modify ( rtl, 0xea1c, 0x0003, 0x0001 );
	if ( ( rtl->mac_ver == 70 ) || ( rtl->mac_ver == 80 ) )
		realtek_mac_ocp_modify ( rtl, 0xea1c, 0x0300, 0x0000 );
	else
		realtek_mac_ocp_modify ( rtl, 0xea1c, 0x0004, 0x0000 );
	realtek_mac_ocp_modify ( rtl, 0xe0c0, 0x4f0f, 0x4403 );
	realtek_mac_ocp_modify ( rtl, 0xe052, 0x0080, 0x0068 );
	realtek_mac_ocp_modify ( rtl, 0xd430, 0x0fff, 0x047f );

	realtek_mac_ocp_modify ( rtl, 0xea1c, 0x0004, 0x0000 );
	realtek_mac_ocp_modify ( rtl, 0xeb54, 0x0000, 0x0001 );
	udelay ( 1 );
	realtek_mac_ocp_modify ( rtl, 0xeb54, 0x0001, 0x0000 );
	writew ( ( readw ( rtl->regs + 0x1880 ) & ~0x0030 ),
		 rtl->regs + 0x1880 );

	realtek_mac_ocp_write ( rtl, 0xe098, 0xc302 );

	/* Wait for MAC to complete initialisation */
	for ( i = 0 ; i < 1000 ; i++ ) {
		if ( realtek_mac_ocp_read ( rtl, 0xe00e ) & ( 1 << 13 ) )
			break;
		udelay ( 10 );
	}

	/* Disable RX descriptor gate */
	writel ( ( readl ( rtl->regs + RTL_MISC ) &
		   ~RTL_MISC_RXDV_DIS ), rtl->regs + RTL_MISC );
}

/******************************************************************************
 *
 * RTL8126 hardware initialisation
 *
 ******************************************************************************
 */

/**
 * Detect RTL8127 chip version
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
/* memtest86+ adaptation: RTL8127 detection adapted from Linux r8169. */
static int realtek_detect_8127 ( struct realtek_nic *rtl ) {
	uint32_t txconfig;

	/* Read chip ID from TxConfig register */
	txconfig = readl ( rtl->regs + RTL_TCR );
	if ( txconfig == 0xffffffff )
		return -ENODEV;

	/* Detect RTL8127 */
	if ( ( txconfig & 0x7c800000 ) != 0x6c800000 )
		return -ENODEV;

	/* Distinguish the two RTL8127A configuration methods */
	rtl->mcfg = ( ( ( txconfig & 0x00700000 ) == 0 ) ? 1 : 2 );
	rtl->mac_ver = 80;
	return 0;
}

/**
 * Detect RTL8126 chip version
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_detect_8126 ( struct realtek_nic *rtl ) {
	uint32_t txconfig;
	unsigned int icverid;

	/* Read chip ID from TxConfig register */
	txconfig = readl ( rtl->regs + RTL_TCR );
	if ( txconfig == 0xffffffff )
		return -ENODEV;

	/* Detect RTL8126 */
	if ( ( txconfig & 0x7c800000 ) != 0x64800000 )
		return -ENODEV;

	/* Determine PHY configuration method from the IC version ID */
	icverid = ( txconfig & 0x00700000 ) >> 20;
	switch ( icverid ) {
	case 0:
		rtl->mcfg = 1;
		break;
	case 1:
		rtl->mcfg = 2;
		break;
	case 2:
		rtl->mcfg = 3;
		break;
	default:
		rtl->mcfg = 3;
		break;
	}

	rtl->mac_ver = 70;
	return 0;
}

/**
 * Configure RTL8126 PHY
 *
 * @v rtl		Realtek device
 */
static void realtek_hw_phy_config_8126 ( struct realtek_nic *rtl ) {
	const struct realtek_phy_ocp_init *phy = NULL;
	unsigned int count = 0;
	unsigned int i;
	int mcu_version;
	unsigned int mcu_expected;

	/* Check PHY MCU firmware version */
	switch ( rtl->mcfg ) {
	case 1:
		mcu_expected = RTL_MCU_VER_8126A_1;
		break;
	case 2:
		mcu_expected = RTL_MCU_VER_8126A_2;
		break;
	case 3:
		mcu_expected = RTL_MCU_VER_8126A_3;
		break;
	default:
		mcu_expected = 0;
		break;
	}
	if ( mcu_expected != 0 ) {
		realtek_gphy_ocp_write ( rtl, 0xa436, 0x801e );
		mcu_version = realtek_gphy_ocp_read ( rtl, 0xa438 );
		if ( mcu_version < 0 ) {
			DBGC ( rtl, "REALTEK %p could not read PHY MCU firmware "
			       "version\n", rtl );
		} else if ( ( unsigned int ) mcu_version != mcu_expected ) {
			DBGC ( rtl, "REALTEK %p PHY MCU firmware version %#04x "
			       "does not match expected %#04x\n", rtl,
			       mcu_version, mcu_expected );
		}
	}

	/* Configure GPHY OCP registers, as applicable */
	switch ( rtl->mcfg ) {
	case 1:
		phy = realtek_8126a_1_phy;
		count = ( sizeof ( realtek_8126a_1_phy ) /
			  sizeof ( realtek_8126a_1_phy[0] ) );
		break;
	case 2:
		phy = realtek_8126a_2_phy;
		count = ( sizeof ( realtek_8126a_2_phy ) /
			  sizeof ( realtek_8126a_2_phy[0] ) );
		break;
	case 3:
		phy = realtek_8126a_3_phy;
		count = ( sizeof ( realtek_8126a_3_phy ) /
			  sizeof ( realtek_8126a_3_phy[0] ) );
		break;
	default:
		break;
	}
	for ( i = 0 ; i < count ; i++ ) {
		if ( phy[i].write ) {
			realtek_gphy_ocp_write ( rtl, phy[i].reg, phy[i].set );
		} else {
			realtek_gphy_ocp_modify ( rtl, phy[i].reg, phy[i].clear,
						  phy[i].set );
		}
	}

	/* Force legacy power management mode */
	realtek_gphy_ocp_modify ( rtl, 0xa5b4, 0x8000, 0 );

	/* Return to standard MII register page */
	realtek_mii_write ( rtl, 0x1f, 0 );
}

/**
 * Initialise RTL8126 hardware
 *
 * @v rtl		Realtek device
 */
static void realtek_hw_start_8126 ( struct realtek_nic *rtl ) {

	/* Disable ZRXDC timeout reporting */
	realtek_csi_modify ( rtl, 0x0890, 0x00000001, 0 );

	/* Set default ASPM entry latency */
	realtek_csi_modify ( rtl, 0x070c, 0xff000000, 0x27000000 );

	/* Configure common registers */
	realtek_hw_start_8125 ( rtl );

	/* Configure PHY */
	realtek_hw_phy_config_8126 ( rtl );
}

/******************************************************************************
 *
 * RTL8127 hardware initialisation
 *
 ******************************************************************************
 */

/* memtest86+ adaptation: RTL8127 copper initialisation adapted from Linux
 * 7.3.6 r8169_phy_config.c, with r8127-11.017.02 as a secondary reference.
 * GPHY OCP page tracking mirrors the Linux r8169 software page selection. */

static int realtek_mii_read ( struct realtek_nic *rtl, unsigned int reg );
static int realtek_mii_write ( struct realtek_nic *rtl, unsigned int reg,
			       unsigned int value );

/**
 * Modify an MII register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @v clear		Bits to clear
 * @v set		Bits to set
 * @ret rc		Return status code
 */
static int realtek_mii_modify ( struct realtek_nic *rtl, unsigned int reg,
				unsigned int clear, unsigned int set ) {
	int value;

	value = realtek_mii_read ( rtl, reg );
	if ( value < 0 )
		return value;
	value &= ~clear;
	value |= set;
	return realtek_mii_write ( rtl, reg, value );
}

/**
 * Modify a paged MII register
 *
 * @v rtl		Realtek device
 * @v page		PHY page
 * @v reg		Register address
 * @v clear		Bits to clear
 * @v set		Bits to set
 */
static void realtek_phy_modify_paged ( struct realtek_nic *rtl,
				       unsigned int page, unsigned int reg,
				       unsigned int clear, unsigned int set ) {
	int oldpage;

	oldpage = realtek_mii_read ( rtl, 0x1f );
	if ( oldpage < 0 )
		oldpage = 0;
	realtek_mii_write ( rtl, 0x1f, page );
	realtek_mii_modify ( rtl, reg, clear, set );
	realtek_mii_write ( rtl, 0x1f, oldpage );
}

/**
 * Write a paged MII register
 *
 * @v rtl		Realtek device
 * @v page		PHY page
 * @v reg		Register address
 * @v value		Value to write
 */
static void realtek_phy_write_paged ( struct realtek_nic *rtl,
				      unsigned int page, unsigned int reg,
				      unsigned int value ) {
	int oldpage;

	oldpage = realtek_mii_read ( rtl, 0x1f );
	if ( oldpage < 0 )
		oldpage = 0;
	realtek_mii_write ( rtl, 0x1f, page );
	realtek_mii_write ( rtl, reg, value );
	realtek_mii_write ( rtl, 0x1f, oldpage );
}

/**
 * Modify a GPHY parameter
 *
 * @v rtl		Realtek device
 * @v parm		Parameter address
 * @v mask		Mask
 * @v value		Value
 */
static void realtek_phy_param_8168g ( struct realtek_nic *rtl,
				      unsigned int parm, unsigned int mask,
				      unsigned int value ) {
	int oldpage;

	oldpage = realtek_mii_read ( rtl, 0x1f );
	if ( oldpage < 0 )
		oldpage = 0;
	realtek_mii_write ( rtl, 0x1f, 0x0a43 );
	realtek_mii_write ( rtl, 0x13, parm );
	realtek_mii_modify ( rtl, 0x14, mask, value );
	realtek_mii_write ( rtl, 0x1f, oldpage );
}

/**
 * Modify an RTL8125-family PHY parameter
 *
 * @v rtl		Realtek device
 * @v parm		Parameter address
 * @v mask		Mask
 * @v value		Value
 */
static void realtek_phy_param_8125 ( struct realtek_nic *rtl,
				     unsigned int parm, unsigned int mask,
				     unsigned int value ) {
	realtek_gphy_ocp_write ( rtl, 0xb87c, parm );
	realtek_gphy_ocp_modify ( rtl, 0xb87e, mask, value );
}

/**
 * Configure RTL8127 PHY
 *
 * @v rtl		Realtek device
 */
static void realtek_hw_phy_config_8127 ( struct realtek_nic *rtl ) {
	const struct realtek_8127_phy_op *op;
	unsigned int i;

	for ( i = 0 ; i < ARRAY_SIZE ( realtek_8127_phy ) ; i++ ) {
		op = &realtek_8127_phy[i];
		switch ( op->op ) {
		case RTL8127_PHY_MODIFY:
			realtek_phy_modify_paged ( rtl, op->first, op->second,
						   op->third, op->fourth );
			break;
		case RTL8127_PHY_WRITE:
			realtek_phy_write_paged ( rtl, op->first, op->second,
						  op->third );
			break;
		case RTL8127_PHY_PARAM_8168G:
			realtek_phy_param_8168g ( rtl, op->first, op->second,
						  op->third );
			break;
		case RTL8127_PHY_PARAM_8125:
			realtek_phy_param_8125 ( rtl, op->first, op->second,
						 op->third );
			break;
		default:
			break;
		}
	}

	realtek_mii_write ( rtl, 0x1f, 0 );
}

/**
 * Initialise RTL8127 hardware
 *
 * @v rtl		Realtek device
 */
static void realtek_hw_start_8127 ( struct realtek_nic *rtl ) {

	/* Set default ASPM entry latency */
	realtek_csi_modify ( rtl, 0x070c, 0xff000000, 0x27000000 );

	/* Configure common registers */
	realtek_hw_start_8125 ( rtl );

	/* Configure PHY */
	realtek_hw_phy_config_8127 ( rtl );
}

/******************************************************************************
 *
 * MII interface
 *
 ******************************************************************************
 */

/* memtest86+ adaptation: direct PHY helpers avoid stored MII operations. */
#define REALTEK_PHY_ADDRESS 0

/**
 * Read from MII register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @ret value		Data read, or negative error
 */
static int realtek_mii_read ( struct realtek_nic *rtl, unsigned int reg ) {
	uint32_t addr;
	uint16_t value;
	int offset;

	/* Fail if PHYAR register is not present */
	if ( ! rtl->have_phy_regs )
		return -ENOTSUP;

	if ( rtl->have_ocp ) {
		if ( reg == 0x1f )
			return ( rtl->ocp_base == RTL_OCP_STD_PHY_BASE ) ?
				0 : ( rtl->ocp_base >> 4 );
		offset = reg;
		if ( rtl->ocp_base != RTL_OCP_STD_PHY_BASE )
			offset -= 0x10;
		if ( offset < 0 )
			return -EINVAL;
		addr = ( rtl->ocp_base + ( 2 * offset ) );
		return realtek_gphy_ocp_read ( rtl, addr );
	}

	if ( ! net_phy_read ( rtl->iface, REALTEK_PHY_ADDRESS, reg, &value ) )
		return -ETIMEDOUT;

	return value;
}

/**
 * Write to MII register
 *
 * @v rtl		Realtek device
 * @v reg		Register address
 * @v data		Data to write
 * @ret rc		Return status code
 */
static int realtek_mii_write ( struct realtek_nic *rtl, unsigned int reg,
			       unsigned int data ) {
	uint32_t addr;
	int offset;

	/* Fail if PHYAR register is not present */
	if ( ! rtl->have_phy_regs )
		return -ENOTSUP;

	if ( rtl->have_ocp ) {
		if ( reg == 0x1f ) {
			rtl->ocp_base = data ?
				( data << 4 ) : RTL_OCP_STD_PHY_BASE;
			return 0;
		}
		offset = reg;
		if ( rtl->ocp_base != RTL_OCP_STD_PHY_BASE )
			offset -= 0x10;
		if ( offset < 0 )
			return -EINVAL;
		addr = ( rtl->ocp_base + ( 2 * offset ) );
		realtek_gphy_ocp_write ( rtl, addr, data );
		return 0;
	}

	if ( ! net_phy_write ( rtl->iface, REALTEK_PHY_ADDRESS, reg, data ) )
		return -ETIMEDOUT;

	return 0;
}

/**
 * Restart autonegotiation
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_mii_restart ( struct realtek_nic *rtl ) {
	int bmcr;
	int rc;

	/* Read BMCR */
	bmcr = realtek_mii_read ( rtl, MII_BMCR );
	if ( bmcr < 0 ) {
		rc = bmcr;
		DBGC ( rtl, "REALTEK %p could not read BMCR: %s\n",
		       rtl, strerror ( rc ) );
		return rc;
	}

	/* Enable and restart autonegotiation */
	bmcr |= ( BMCR_ANENABLE | BMCR_ANRESTART );
	if ( ( rc = realtek_mii_write ( rtl, MII_BMCR, bmcr ) ) != 0 ) {
		DBGC ( rtl, "REALTEK %p could not write BMCR: %s\n",
		       rtl, strerror ( rc ) );
		return rc;
	}

	DBGC ( rtl, "REALTEK %p restarted autonegotiation\n", rtl );
	return 0;
}

/**
 * Reset MII device
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_mii_reset ( struct realtek_nic *rtl ) {
	unsigned int i;
	int bmcr;
	int rc;

	/* Power-up, enable autonegotiation and initiate reset */
	if ( ( rc = realtek_mii_write ( rtl, MII_BMCR,
					( BMCR_RESET | BMCR_ANENABLE ) ) ) != 0 ) {
		DBGC ( rtl, "REALTEK %p could not write BMCR: %s\n",
		       rtl, strerror ( rc ) );
		return rc;
	}

	/* Wait for reset to complete */
	for ( i = 0 ; i < MII_RESET_MAX_WAIT_MS ; i++ ) {

		/* Check if reset has completed */
		bmcr = realtek_mii_read ( rtl, MII_BMCR );
		if ( bmcr < 0 ) {
			rc = bmcr;
			DBGC ( rtl, "REALTEK %p could not read BMCR: %s\n",
			       rtl, strerror ( rc ) );
			return rc;
		}

		/* If reset is not complete, delay 1ms and retry */
		if ( bmcr & BMCR_RESET ) {
			mdelay ( 1 );
			continue;
		}

		/* Force autonegotiation on again, in case it was
		 * cleared by the reset.
		 */
		if ( ( rc = realtek_mii_restart ( rtl ) ) != 0 )
			return rc;

		DBGC ( rtl, "REALTEK %p reset after %dms\n", rtl, i );
		return 0;
	}

	DBGC ( rtl, "REALTEK %p timed out waiting for reset\n", rtl );
	return -ETIMEDOUT;
}

/******************************************************************************
 *
 * Device reset
 *
 ******************************************************************************
 */

/**
 * Reset hardware
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_reset ( struct realtek_nic *rtl ) {
	uint32_t misc;
	unsigned int i;

	/* Issue reset */
	writeb ( RTL_CR_RST, rtl->regs + RTL_CR );

	/* Wait for reset to complete */
	for ( i = 0 ; i < RTL_RESET_MAX_WAIT_MS ; i++ ) {

		/* If reset is not complete, delay 1ms and retry */
		if ( readb ( rtl->regs + RTL_CR ) & RTL_CR_RST ) {
			mdelay ( 1 );
			continue;
		}

		/* Some models (e.g. RTL8168E+) have the ability to
		 * disable the receive data valid (RXDV) signal from
		 * the PHY to the MAC, and some operating systems may
		 * leave it in a disabled state when performing a warm
		 * reboot.  This state is left unaltered by a normal
		 * reset, and must be cleared separately.
		 *
		 * This register is completely undocumented: the only
		 * source of information is the Linux driver.
		 *
		 * Some other models have the Function Event register
		 * at this offset.  Clearing bits in the Function
		 * Event register should have no effect.
		 */
		misc = readl ( rtl->regs + RTL_MISC );
		writel ( ( misc & ~RTL_MISC_RXDV_DIS ), rtl->regs + RTL_MISC );

		return 0;
	}

	DBGC ( rtl, "REALTEK %p timed out waiting for reset\n", rtl );
	return -ETIMEDOUT;
}

/**
 * Configure PHY for Gigabit operation
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_phy_speed ( struct realtek_nic *rtl ) {
	int ctrl1000;
	int rc;

	/* Read CTRL1000 register */
	ctrl1000 = realtek_mii_read ( rtl, MII_CTRL1000 );
	if ( ctrl1000 < 0 ) {
		rc = ctrl1000;
		DBGC ( rtl, "REALTEK %p could not read CTRL1000: %s\n",
		       rtl, strerror ( rc ) );
		return rc;
	}

	/* Advertise 1000Mbps speeds */
	ctrl1000 |= ( ADVERTISE_1000FULL | ADVERTISE_1000HALF );
	if ( ( rc = realtek_mii_write ( rtl, MII_CTRL1000, ctrl1000 ) ) != 0 ) {
		DBGC ( rtl, "REALTEK %p could not write CTRL1000: %s\n",
		       rtl, strerror ( rc ) );
		return rc;
	}

	/* memtest86+ adaptation: advertise RTL8127 copper speeds. */
	if ( rtl->mac_ver == 80 ) {
		int ctrl2500;

		ctrl2500 = realtek_gphy_ocp_read ( rtl, RTL_PHY_2500_CTRL_8127 );
		if ( ctrl2500 >= 0 ) {
			ctrl2500 |= ( RTL_ADV_2500FULL_8127 |
				      RTL_ADV_5000FULL_8127 |
				      RTL_ADV_10000FULL_8127 );
			realtek_gphy_ocp_write ( rtl, RTL_PHY_2500_CTRL_8127,
					 ctrl2500 );
		}
	}

	return 0;
}

/**
 * Reset PHY
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_phy_reset ( struct realtek_nic *rtl ) {
	int rc;

	/* Do nothing if we have no separate PHY register access */
	if ( ! rtl->have_phy_regs )
		return 0;

	/* Perform MII reset */
	if ( ( rc = realtek_mii_reset ( rtl ) ) != 0 ) {
		DBGC ( rtl, "REALTEK %p could not reset MII: %s\n",
		       rtl, strerror ( rc ) );
		return rc;
	}

	/* Some cards (e.g. RTL8169SC) do not advertise Gigabit by
	 * default.  Try to enable advertisement of Gigabit speeds.
	 */
	if ( ( rc = realtek_phy_speed ( rtl ) ) != 0 ) {
		/* Ignore failures, since the register may not be
		 * present on non-Gigabit PHYs (e.g. RTL8101).
		 */
	}

	/* Some cards (e.g. RTL8211B) have a hardware errata that
	 * requires the MII_MMD_DATA register to be cleared before the
	 * link will come up.
	 */
	if ( ( rc = realtek_mii_write ( rtl, MII_MMD_DATA, 0 ) ) != 0 ) {
		/* Ignore failures, since the register may not be
		 * present on all PHYs.
		 */
	}

	/* Restart autonegotiation */
	if ( ( rc = realtek_mii_restart ( rtl ) ) != 0 ) {
		DBGC ( rtl, "REALTEK %p could not restart MII: %s\n",
		       rtl, strerror ( rc ) );
		return rc;
	}

	return 0;
}

/******************************************************************************
 *
 * Link state
 *
 ******************************************************************************
 */

/**
 * Check link state
 *
 * @v netdev		Network device
 */
/* memtest86+ adaptation: 2.5G/5G/10G parts use a larger BAR window. */
static unsigned int realtek_bar_size ( uint16_t vendor, uint16_t device ) {

	if ( vendor == 0x10ec &&
	     ( device == 0x8125 || device == 0x8126 ||
	       device == 0x8127 || device == 0x0e10 ) )
		return RTL_BAR_SIZE_8125;

	return RTL_BAR_SIZE;
}

/**
 * Check link state
 *
 * @v netdev		Network device
 */
static void realtek_check_link ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;
	uint32_t phystatus;
	uint8_t msr;
	int link_up;

	/* Determine link state */
	if ( rtl->have_phy_regs ) {
		/* memtest86+ adaptation: MII dump used the removed callback table. */
#if 0
		mii_dump ( &rtl->mii );
#endif
		/* memtest86+ adaptation: RTL8127 uses 32-bit PHY status. */
		if ( rtl->mac_ver == 80 ) {
			phystatus = readl ( rtl->regs + RTL_PHYSTATUS );
		} else {
			phystatus = readb ( rtl->regs + RTL_PHYSTATUS );
		}
		link_up = ( phystatus & RTL_PHYSTATUS_LINKSTS );
		DBGC ( rtl, "REALTEK %p PHY status is %08x (%s%s%s%s%s%s%s%s%s, "
		       "Link%s, %sDuplex)\n", rtl, phystatus,
		       ( ( phystatus & RTL_PHYSTATUS_ENTBI ) ? "TBI" : "GMII" ),
		       ( ( phystatus & RTL_PHYSTATUS_TXFLOW ) ?
			 ", TxFlow" : "" ),
		       ( ( phystatus & RTL_PHYSTATUS_RXFLOW ) ?
			 ", RxFlow" : "" ),
		       ( ( phystatus & RTL_PHYSTATUS_10000MF ) ?
			 ", 10Gbps" : "" ),
		       ( ( phystatus & RTL_PHYSTATUS_5000MF ) ?
			 ", 5Gbps" : "" ),
		       ( ( phystatus & RTL_PHYSTATUS_2500MF ) ?
			 ", 2.5Gbps" : "" ),
		       ( ( phystatus & RTL_PHYSTATUS_1000MF ) ?
			 ", 1000Mbps" : "" ),
		       ( ( phystatus & RTL_PHYSTATUS_100M ) ?
			 ", 100Mbps" : "" ),
		       ( ( phystatus & RTL_PHYSTATUS_10M ) ?
			 ", 10Mbps" : "" ),
		       ( ( phystatus & RTL_PHYSTATUS_LINKSTS ) ?
			 "Up" : "Down" ),
		       ( ( phystatus & RTL_PHYSTATUS_FULLDUP ) ?
			 "Full" : "Half" ) );
	} else {
		msr = readb ( rtl->regs + RTL_MSR );
		link_up = ( ! ( msr & RTL_MSR_LINKB ) );
		DBGC ( rtl, "REALTEK %p media status is %02x (Link%s, "
		       "%dMbps%s%s%s%s%s)\n", rtl, msr,
		       ( ( msr & RTL_MSR_LINKB ) ? "Down" : "Up" ),
		       ( ( msr & RTL_MSR_SPEED_10 ) ? 10 : 100 ),
		       ( ( msr & RTL_MSR_TXFCE ) ? ", TxFlow" : "" ),
		       ( ( msr & RTL_MSR_RXFCE ) ? ", RxFlow" : "" ),
		       ( ( msr & RTL_MSR_AUX_STATUS ) ? ", AuxPwr" : "" ),
		       ( ( msr & RTL_MSR_TXPF ) ? ", TxPause" : "" ),
		       ( ( msr & RTL_MSR_RXPF ) ? ", RxPause" : "" ) );
	}

	/* Report link state */
	if ( link_up ) {
		netdev_link_up ( netdev );
	} else {
		netdev_link_down ( netdev );
	}
}

/******************************************************************************
 *
 * Network device interface
 *
 ******************************************************************************
 */

/**
 * Create receive buffer (legacy mode)
 *
 * @v rtl		Realtek device
 * @ret rc		Return status code
 */
static int realtek_create_buffer ( struct realtek_nic *rtl ) {
	struct realtek_rx_buffer *rxbuf = &rtl->rxbuf;
	size_t len = ( RTL_RXBUF_LEN + RTL_RXBUF_PAD );

	/* Do nothing unless in legacy mode */
	if ( ! rtl->legacy )
		return 0;

	/* Allocate buffer */
	rxbuf->data = dma_alloc ( rtl->dma, &rxbuf->map, len,
				  RTL_RXBUF_ALIGN );
	if ( ! rxbuf->data )
		return -ENOMEM;

	/* Program buffer address */
	writel ( dma ( &rxbuf->map, rxbuf->data ), rtl->regs + RTL_RBSTART );
	DBGC ( rtl, "REALTEK %p receive buffer is at [%08lx,%08lx,%08lx)\n",
	       rtl, virt_to_phys ( rxbuf->data ),
	       ( virt_to_phys ( rxbuf->data ) + RTL_RXBUF_LEN ),
	       ( virt_to_phys ( rxbuf->data ) + len ) );

	return 0;
}

/**
 * Destroy receive buffer (legacy mode)
 *
 * @v rtl		Realtek device
 */
static void realtek_destroy_buffer ( struct realtek_nic *rtl ) {
	struct realtek_rx_buffer *rxbuf = &rtl->rxbuf;
	size_t len = ( RTL_RXBUF_LEN + RTL_RXBUF_PAD );

	/* Do nothing unless in legacy mode */
	if ( ! rtl->legacy )
		return;

	/* Clear buffer address */
	writel ( 0, rtl->regs + RTL_RBSTART );

	/* Free buffer */
	if ( rxbuf->data ) {
		dma_free ( &rxbuf->map, rxbuf->data, len );
		rxbuf->data = NULL;
	}
	rxbuf->offset = 0;
}

/**
 * Create descriptor ring
 *
 * @v rtl		Realtek device
 * @v ring		Descriptor ring
 * @ret rc		Return status code
 */
static int realtek_create_ring ( struct realtek_nic *rtl,
				 struct realtek_ring *ring ) {
	physaddr_t address;

	/* Do nothing in legacy mode */
	if ( rtl->legacy )
		return 0;

	/* Allocate descriptor ring */
	ring->desc = dma_alloc ( rtl->dma, &ring->map, ring->len,
				 RTL_RING_ALIGN );
	if ( ! ring->desc )
		return -ENOMEM;

	/* Initialise descriptor ring */
	memset ( ring->desc, 0, ring->len );

	/* Program ring address */
	address = dma ( &ring->map, ring->desc );
	writel ( ( ( ( uint64_t ) address ) >> 32 ),
		 rtl->regs + ring->reg + 4 );
	writel ( ( address & 0xffffffffUL ), rtl->regs + ring->reg );
	DBGC ( rtl, "REALTEK %p ring %02x is at [%08lx,%08lx)\n",
	       rtl, ring->reg, virt_to_phys ( ring->desc ),
	       ( virt_to_phys ( ring->desc ) + ring->len ) );

	return 0;
}

/**
 * Destroy descriptor ring
 *
 * @v rtl		Realtek device
 * @v ring		Descriptor ring
 */
static void realtek_destroy_ring ( struct realtek_nic *rtl,
				   struct realtek_ring *ring ) {

	/* Reset producer and consumer counters */
	ring->prod = 0;
	ring->cons = 0;

	/* Do nothing more if in legacy mode */
	if ( rtl->legacy )
		return;

	/* Clear ring address */
	writel ( 0, rtl->regs + ring->reg );
	writel ( 0, rtl->regs + ring->reg + 4 );

	/* Free descriptor ring (close may be reached twice after a failed
	 * recovery, before the interface is stopped). */
	if ( ring->desc ) {
		dma_free ( &ring->map, ring->desc, ring->len );
		ring->desc = NULL;
	}
}

/**
 * Refill receive descriptor ring
 *
 * @v rtl		Realtek device
 */
static void realtek_refill_rx ( struct realtek_nic *rtl ) {
	struct realtek_descriptor *rx;
	struct io_buffer *iobuf;
	unsigned int rx_idx;
	int is_last;

	/* Do nothing in legacy mode */
	if ( rtl->legacy )
		return;

	while ( ( rtl->rx.prod - rtl->rx.cons ) < RTL_NUM_RX_DESC ) {

		/* Allocate I/O buffer */
		iobuf = alloc_rx_iob ( RTL_RX_MAX_LEN, rtl->dma );
		if ( ! iobuf ) {
			/* Wait for next refill */
			return;
		}

		/* Get next receive descriptor */
		rx_idx = ( rtl->rx.prod++ % RTL_NUM_RX_DESC );
		is_last = ( rx_idx == ( RTL_NUM_RX_DESC - 1 ) );
		rx = &rtl->rx.desc[rx_idx];

		/* Populate receive descriptor */
		rx->address = cpu_to_le64 ( iob_dma ( iobuf ) );
		rx->length = cpu_to_le16 ( RTL_RX_MAX_LEN );
		wmb();
		rx->flags = ( cpu_to_le16 ( RTL_DESC_OWN ) |
			      ( is_last ? cpu_to_le16 ( RTL_DESC_EOR ) : 0 ) );
		wmb();

		/* Record I/O buffer */
		assert ( rtl->rx_iobuf[rx_idx] == NULL );
		rtl->rx_iobuf[rx_idx] = iobuf;

		DBGC2 ( rtl, "REALTEK %p RX %d is [%lx,%lx)\n",
			rtl, rx_idx, virt_to_phys ( iobuf->data ),
			( virt_to_phys ( iobuf->data ) + RTL_RX_MAX_LEN ) );
	}
}

/**
 * Open network device
 *
 * @v netdev		Network device
 * @ret rc		Return status code
 */
static int realtek_open ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;
	uint32_t tcr;
	uint32_t rcr;
	int rc;

	/* Create transmit descriptor ring */
	if ( ( rc = realtek_create_ring ( rtl, &rtl->tx ) ) != 0 )
		goto err_create_tx;

	/* Create receive descriptor ring */
if ( netdev_rx_enabled(netdev) ) {
	if ( ( rc = realtek_create_ring ( rtl, &rtl->rx ) ) != 0 )
		goto err_create_rx;

	/* Create receive buffer */
	if ( ( rc = realtek_create_buffer ( rtl ) ) != 0 )
		goto err_create_buffer;
}

	/* Initialise RTL8125/RTL8126 hardware, if applicable */
	if ( rtl->have_ocp ) {
		if ( rtl->mac_ver == 80 ) {
			realtek_hw_start_8127 ( rtl );
		} else if ( rtl->mac_ver == 70 ) {
			realtek_hw_start_8126 ( rtl );
		} else {
			realtek_hw_start_8125 ( rtl );
		}
if ( netdev_rx_enabled(netdev) ) {
		/* memtest86+ adaptation: RMS filters frames above
		 * RTL_RX_MAX_LEN; realtek_poll_rx() validates lengths too.
		 */
		writew ( ( RTL_RX_MAX_LEN | RTL_RMS_ACCEPT_VLAN ),
			 rtl->regs + RTL_RMS );
}
	}

	/* memtest86+ adaptation: mask every interrupt source; the driver
	 * polls, and a PCI 2.2 device cannot mask INTx through command
	 * register bit 10, which is reserved there and reads as zero. */
	if ( rtl->have_ocp )
		writel ( 0, rtl->regs + RTL_IMR_8125 );
	else
		writew ( 0, rtl->regs + RTL_IMR );

	/* memtest86+ adaptation: leave the multicast hash empty and disable
	 * accept-all-physical; keep broadcast and our own MAC. */
if ( netdev_rx_enabled(netdev) ) {
	writel ( 0, rtl->regs + RTL_MAR0 );
	writel ( 0, rtl->regs + RTL_MAR4 );
}

	/* Enable transmitter and receiver.  RTL8139 requires that
	 * this happens before writing to RCR.
	 */
	writeb ( ( RTL_CR_TE | ( netdev_rx_enabled(netdev) ? RTL_CR_RE : 0 ) ), rtl->regs + RTL_CR );

	/* Configure transmitter */
	tcr = readl ( rtl->regs + RTL_TCR );
	tcr &= ~RTL_TCR_MXDMA_MASK;
	tcr |= RTL_TCR_MXDMA_DEFAULT;
	writel ( tcr, rtl->regs + RTL_TCR );

if ( netdev_rx_enabled(netdev) ) {
	/* Configure receiver */
	/* memtest86+ adaptation: do not accept every physical address. */
	rcr = readl ( rtl->regs + RTL_RCR );
	rcr &= ~( RTL_RCR_STOP_WORKING | RTL_RCR_RXFTH_MASK |
		  RTL_RCR_RBLEN_MASK | RTL_RCR_MXDMA_MASK );
	rcr |= ( RTL_RCR_RXFTH_DEFAULT | RTL_RCR_RBLEN_DEFAULT |
		 RTL_RCR_MXDMA_DEFAULT | RTL_RCR_WRAP | RTL_RCR_AB |
		 RTL_RCR_AM | RTL_RCR_APM );
	if ( rtl->have_ocp )
		rcr |= ( RTL_RCR_FETCH_8125 | RTL_RCR_PAUSE_SLOT_8125 );
	writel ( rcr, rtl->regs + RTL_RCR );

	/* memtest86+ adaptation: RTL8169SB needs TE/RE reasserted after
	 * the final configuration writes. */
	if ( ! rtl->legacy && ! rtl->have_ocp )
		writeb ( ( RTL_CR_TE | RTL_CR_RE ), rtl->regs + RTL_CR );

	/* Fill receive ring */
	realtek_refill_rx ( rtl );
}

	/* Update link state */
	realtek_check_link ( netdev );

	return 0;

	realtek_destroy_buffer ( rtl );
 err_create_buffer:
	realtek_destroy_ring ( rtl, &rtl->rx );
 err_create_rx:
	realtek_destroy_ring ( rtl, &rtl->tx );
 err_create_tx:
	return rc;
}

/**
 * Close network device
 *
 * @v netdev		Network device
 */
static void realtek_close ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;
	unsigned int i;

	/* Disable receiver and transmitter */
	writeb ( 0, rtl->regs + RTL_CR );

	/* Destroy receive buffer */
	realtek_destroy_buffer ( rtl );

	/* Destroy receive descriptor ring */
	realtek_destroy_ring ( rtl, &rtl->rx );

	/* Discard any unused receive buffers */
	for ( i = 0 ; i < RTL_NUM_RX_DESC ; i++ ) {
		if ( rtl->rx_iobuf[i] )
			free_rx_iob ( rtl->rx_iobuf[i] );
		rtl->rx_iobuf[i] = NULL;
	}

	/* Destroy transmit descriptor ring */
	realtek_destroy_ring ( rtl, &rtl->tx );

	/* Reset legacy transmit descriptor index, if applicable */
	if ( rtl->legacy )
		realtek_reset ( rtl );
}

/**
 * Transmit packet
 *
 * @v netdev		Network device
 * @v iobuf		I/O buffer
 * @ret rc		Return status code
 */
static int realtek_transmit ( struct net_device *netdev,
			      struct io_buffer *iobuf ) {
	struct realtek_nic *rtl = netdev->priv;
	struct realtek_descriptor *tx;
	unsigned int tx_idx;
	int is_last;
	int rc;

	/* Get next transmit descriptor */
	if ( ( rtl->tx.prod - rtl->tx.cons ) >= RTL_NUM_TX_DESC )
		return -ENOBUFS;
	tx_idx = ( rtl->tx.prod % RTL_NUM_TX_DESC );

	/* Pad and align packet, if needed */
	if ( rtl->legacy )
		iob_pad ( iobuf, ETH_ZLEN );

	/* Map I/O buffer */
	if ( ( rc = iob_map_tx ( iobuf, rtl->dma ) ) != 0 )
		return rc;

	/* Update producer index */
	rtl->tx.prod++;

	/* Transmit packet */
	if ( rtl->legacy ) {

		/* Add to transmit ring */
		writel ( iob_dma ( iobuf ), rtl->regs + RTL_TSAD ( tx_idx ) );
		wmb();
		writel ( ( RTL_TSD_ERTXTH_DEFAULT | iob_len ( iobuf ) ),
			 rtl->regs + RTL_TSD ( tx_idx ) );

	} else {

		/* Populate transmit descriptor */
		is_last = ( tx_idx == ( RTL_NUM_TX_DESC - 1 ) );
		tx = &rtl->tx.desc[tx_idx];
		tx->address = cpu_to_le64 ( iob_dma ( iobuf ) );
		tx->length = cpu_to_le16 ( iob_len ( iobuf ) );
		wmb();
		tx->flags = ( cpu_to_le16 ( RTL_DESC_OWN | RTL_DESC_FS |
					    RTL_DESC_LS ) |
			      ( is_last ? cpu_to_le16 ( RTL_DESC_EOR ) : 0 ) );
		wmb();

		/* Notify card that there are packets ready to transmit */
		if ( rtl->have_ocp )
			writew ( RTL_TPPOLL_8125_NPQ,
				 rtl->regs + RTL_TPPOLL_8125 );
		else
			writeb ( RTL_TPPOLL_NPQ, rtl->regs + rtl->tppoll );
	}

	DBGC2 ( rtl, "REALTEK %p TX %d is [%lx,%lx)\n",
		rtl, tx_idx, virt_to_phys ( iobuf->data ),
		virt_to_phys ( iobuf->data ) + iob_len ( iobuf ) );

	return 0;
}

/**
 * Poll for completed packets
 *
 * @v netdev		Network device
 */
static void realtek_poll_tx ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;
	struct realtek_descriptor *tx;
	unsigned int tx_idx;

	/* Check for completed packets */
	while ( rtl->tx.cons != rtl->tx.prod ) {

		/* Get next transmit descriptor */
		tx_idx = ( rtl->tx.cons % RTL_NUM_TX_DESC );

		/* Stop if descriptor is still in use */
		if ( rtl->legacy ) {

			/* Check completion status in transmit status register */
			if ( ! ( readl ( rtl->regs + RTL_TSD ( tx_idx ) ) &
				 ( RTL_TSD_TOK | RTL_TSD_TUN |
				   RTL_TSD_TABT ) ) )
				return;

		} else {

			/* Check ownership bit in descriptor */
			tx = &rtl->tx.desc[tx_idx];
			if ( tx->flags & cpu_to_le16 ( RTL_DESC_OWN ) )
				return;
		}

		DBGC2 ( rtl, "REALTEK %p TX %d complete\n", rtl, tx_idx );

		/* Complete TX descriptor */
		rtl->tx.cons++;
		netdev_tx_complete_next ( netdev );
	}
}

/**
 * Poll for received packets (legacy mode)
 *
 * @v netdev		Network device
 */
static void realtek_legacy_poll_rx ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;
	struct realtek_legacy_header *rx;
	struct io_buffer *iobuf;
	size_t len;

	/* Check for received packets */
	while ( ! ( readb ( rtl->regs + RTL_CR ) & RTL_CR_BUFE ) ) {

		/* Extract packet from receive buffer */
		rx = ( rtl->rxbuf.data + rtl->rxbuf.offset );
		len = le16_to_cpu ( rx->length );
		/* memtest86+ adaptation: reduce max packet size */
		if ( ( rx->status & cpu_to_le16 ( RTL_STAT_ROK ) ) &&
		     ( len <= RTL_RX_MAX_LEN ) ) {

			DBGC2 ( rtl, "REALTEK %p RX offset %x+%zx\n",
				rtl, rtl->rxbuf.offset, len );

			/* Allocate I/O buffer */
			iobuf = alloc_iob ( len );
			if ( ! iobuf ) {
				netdev_rx_err ( netdev, NULL, -ENOMEM );
				/* Leave packet for next poll */
				break;
			}

			/* Copy data to I/O buffer */
			memcpy ( iob_put ( iobuf, len ), rx->data, len );
			iob_unput ( iobuf, 4 /* strip CRC */ );

			/* Hand off to network stack */
			netdev_rx ( netdev, iobuf );

		} else {

			DBGC ( rtl, "REALTEK %p RX offset %x+%zx error %04x\n",
			       rtl, rtl->rxbuf.offset, len,
			       le16_to_cpu ( rx->status ) );
			netdev_rx_err ( netdev, NULL, -EIO );
		}

		/* Update buffer offset */
		rtl->rxbuf.offset += ( sizeof ( *rx ) + len );
		rtl->rxbuf.offset = ( ( rtl->rxbuf.offset + 3 ) & ~3 );
		rtl->rxbuf.offset = ( rtl->rxbuf.offset % RTL_RXBUF_LEN );
		writew ( ( rtl->rxbuf.offset - 16 ), rtl->regs + RTL_CAPR );

		/* Give chip time to react before rechecking RTL_CR */
		readw ( rtl->regs + RTL_CAPR );
	}
}

/**
 * Poll for received packets
 *
 * @v netdev		Network device
 */
static void realtek_poll_rx ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;
	struct realtek_descriptor *rx;
	struct io_buffer *iobuf;
	unsigned int rx_idx;
	uint16_t flags;
	size_t len;

	/* Poll receive buffer if in legacy mode */
	if ( rtl->legacy ) {
		realtek_legacy_poll_rx ( netdev );
		return;
	}

	/* Check for received packets */
	while ( rtl->rx.cons != rtl->rx.prod ) {

		/* Get next receive descriptor */
		rx_idx = ( rtl->rx.cons % RTL_NUM_RX_DESC );
		rx = &rtl->rx.desc[rx_idx];

		/* Stop if descriptor is still in use */
		flags = le16_to_cpu ( rx->flags );
		if ( flags & RTL_DESC_OWN )
			return;
		rmb();

		len = ( le16_to_cpu ( rx->length ) & RTL_DESC_SIZE_MASK );

		/* Some 8169 variants clear OWN before completing the
		 * descriptor.  Wait for the length and frame flags to be
		 * written rather than consuming an incomplete packet.
		 */
		if ( ( len == 0 ) ||
		     ( ( flags & ( RTL_DESC_FS | RTL_DESC_LS ) ) !=
		       ( RTL_DESC_FS | RTL_DESC_LS ) ) )
			return;

		/* Populate I/O buffer */
		iobuf = rtl->rx_iobuf[rx_idx];
		if ( ! iobuf ) {
			DBGC ( rtl, "REALTEK %p RX %d has no I/O buffer\n",
			       rtl, rx_idx );
			rtl->rx.cons++;
			continue;
		}
		rtl->rx_iobuf[rx_idx] = NULL;

		/* Discard malformed packets */
		if ( ( len < 4 ) || ( len > RTL_RX_MAX_LEN ) ||
		     ( flags & RTL_DESC_RES ) ) {
			DBGC ( rtl, "REALTEK %p RX %d error (length %zd, "
			       "flags %04x)\n", rtl, rx_idx, len, flags );
			netdev_rx_err ( netdev, iobuf, -EIO );
		} else {
			iob_put ( iobuf, ( len - 4 /* strip CRC */ ) );
			DBGC2 ( rtl, "REALTEK %p RX %d complete (length "
				"%zd)\n", rtl, rx_idx, len );
			netdev_rx ( netdev, iobuf );
		}
		rtl->rx.cons++;
	}
}

/**
 * Recover from a wedged TX ring
 *
 * @v netdev		Network device
 * @ret success		Device was reopened
 */
/* memtest86+ adaptation: Linux handles this via ndo_tx_timeout() and
 * rtl_reset_work(); this is the polled equivalent. */
static bool realtek_recover ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;

	netdev_tx_reset ( netdev );
	realtek_close ( netdev );
	if ( realtek_reset ( rtl ) != 0 ) {
		netdev_link_down ( netdev );
		return false;
	}
	/* Rerun probe-time detection so the chip configuration is restored
	 * after the reset, as rtl_hw_start() does in Linux. */
	rtl->legacy = 0;
	rtl->have_phy_regs = 0;
	rtl->have_ocp = 0;
	rtl->ocp_base = 0;
	rtl->mac_ver = 0;
	rtl->mcfg = 0;
	rtl->tppoll = 0;
	if ( ! realtek_detect ( rtl ) ) {
		netdev_link_down ( netdev );
		return false;
	}
	if ( realtek_open ( netdev ) != 0 ) {
		netdev_link_down ( netdev );
		return false;
	}
	rtl->recoveries++;
	rtl->tx_stall_armed = 0;
	return true;
}

/**
 * Check for a stalled TX ring
 *
 * @v netdev		Network device
 */
/* memtest86+ adaptation: there is no netdev watchdog in this environment. */
static void realtek_check_stall ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;
	uint64_t now;

	/* Ignore idle rings, legacy mode and links that are down. */
	if ( rtl->legacy || ! netdev_link_ok ( netdev ) ||
	     ( rtl->tx.prod == rtl->tx.cons ) ) {
		rtl->tx_stall_armed = 0;
		return;
	}

	now = net_now();
	if ( ( ! rtl->tx_stall_armed ) ||
	     ( rtl->tx.cons != rtl->tx_stall_cons ) ) {
		rtl->tx_stall_armed = 1;
		rtl->tx_stall_cons = rtl->tx.cons;
		rtl->tx_stall_start = now;
		return;
	}
	if ( ! net_expired ( now, net_deadline ( rtl->tx_stall_start,
						RTL_STALL_TIMEOUT_MS ) ) )
		return;

	rtl->tx_stall_armed = 0;
	realtek_recover ( netdev );
}

/**
 * Poll for completed and received packets
 *
 * @v netdev		Network device
 */
static void realtek_poll ( struct net_device *netdev ) {
	struct realtek_nic *rtl = netdev->priv;
	uint32_t isr;

	/* memtest86+ adaptation: refresh link state even when no interrupt
	 * is pending; some 8169 variants do not signal initial link-up. */
	realtek_check_link ( netdev );

	/* Check for and acknowledge interrupts */
	if ( rtl->have_ocp ) {
		isr = readl ( rtl->regs + RTL_ISR_8125 );
		if ( isr )
			writel ( isr, rtl->regs + RTL_ISR_8125 );
	} else {
		isr = readw ( rtl->regs + RTL_ISR );
		if ( isr )
			writew ( isr, rtl->regs + RTL_ISR );
	}

	bool rx_poll = netdev_rx_poll_due ( netdev );

	/* Poll TX and RX descriptors even when the interrupt status is
	 * clear; some 8169 variants do not report initial ring activity. */
	realtek_poll_tx ( netdev );
if ( rx_poll ) {
	realtek_poll_rx ( netdev );

	/* Refill RX ring */
	realtek_refill_rx ( rtl );
}

	/* Recover a TX ring that has stopped making progress. */
	realtek_check_stall ( netdev );
}

/* memtest86+ adaptation: no movable code pointers in permanent netdev state. */
#if 0
/**
 * Enable or disable interrupts
 *
 * @v netdev		Network device
 * @v enable		Interrupts should be enabled
 */
static void realtek_irq ( struct net_device *netdev, int enable ) {
	struct realtek_nic *rtl = netdev->priv;
	uint32_t imr;

	/* Set interrupt mask */
	imr = ( enable ? ( RTL_IRQ_PUN_LINKCHG | RTL_IRQ_TER | RTL_IRQ_TOK |
			   RTL_IRQ_RER | RTL_IRQ_ROK ) : 0 );
	if ( rtl->have_ocp )
		writel ( imr, rtl->regs + RTL_IMR_8125 );
	else
		writew ( imr, rtl->regs + RTL_IMR );
}

/** Realtek network device operations */
static struct net_device_operations realtek_operations = {
	.open		= realtek_open,
	.close		= realtek_close,
	.transmit	= realtek_transmit,
	.poll		= realtek_poll,
	.irq		= realtek_irq,
};
#endif

/******************************************************************************
 *
 * PCI interface
 *
 ******************************************************************************
 */

/* memtest86+ adaptation: identify 8169 variants from TxConfig. */
static bool realtek_xid_8169s ( uint32_t xid ) {
	uint32_t type = ( xid & 0xfc8 );
	return ( type == 0x008 || type == 0x040 );
}

static bool realtek_xid_8169sb ( uint32_t xid ) {
	return ( ( xid & 0xfc8 ) == 0x100 );
}

static bool realtek_xid_8169sc ( uint32_t xid ) {
	uint32_t type = ( xid & 0xfc8 );
	return ( type == 0x180 || type == 0x980 );
}

/* memtest86+ adaptation: Linux-compatible 8169 config registers. */
static void realtek_init_8169 ( struct realtek_nic *rtl, uint32_t xid,
				bool early, bool sc, bool is_8169 ) {
	if ( ! is_8169 )
		return;
	writeb ( RTL_9346CR_UNLOCK, rtl->regs + RTL_9346CR );
	if ( early ) {
		writew ( ( readw ( rtl->regs + RTL_CPCR ) | RTL_CPCR_ENAPLL ),
			 rtl->regs + RTL_CPCR );
	}
	writeb ( RTL_EARLYTXTHRES_NO_EARLY, rtl->regs + RTL_EARLYTXTHRES );
	if ( sc ) {
		uint32_t magic = ( ( xid & 0xfc8 ) == 0x980 ) ?
				 0x00ffff00UL : 0x000fff00UL;
		if ( readb ( rtl->regs + RTL_CONFIG2 ) & RTL_CONFIG2_66MHZ )
			magic |= 0xff;
		writel ( magic, rtl->regs + RTL_MAGIC );
	}
	writeb ( RTL_9346CR_LOCK, rtl->regs + RTL_9346CR );
}

/**
 * Detect device type
 *
 * @v rtl		Realtek device
 * @ret detected	Device responded to the probe
 */
static bool realtek_detect ( struct realtek_nic *rtl ) {
	uint16_t rms;
	uint16_t check_rms;
	uint16_t cpcr;
	uint16_t check_cpcr;
	uint32_t tcr;
	uint32_t xid;
	bool early;
	bool sb;
	bool sc;
	bool is_8169;

	/* Detect RTL8125/RTL8126/RTL8127 */
	if ( ( realtek_detect_8127 ( rtl ) == 0 ) ||
	     ( realtek_detect_8126 ( rtl ) == 0 ) ||
	     ( realtek_detect_8125 ( rtl ) == 0 ) ) {
		rtl->have_phy_regs = 1;
		rtl->have_ocp = 1;
		rtl->ocp_base = RTL_OCP_STD_PHY_BASE;
		rtl->tppoll = RTL_TPPOLL_8125;
		dma_set_mask_64bit ( rtl->dma );
		return true;
	}

	/* Identify 8169 variants from TxConfig */
	tcr = readl ( rtl->regs + RTL_TCR );
	xid = ( ( tcr >> 20 ) & 0xfcf );
	early = realtek_xid_8169s ( xid );
	sb = realtek_xid_8169sb ( xid );
	sc = realtek_xid_8169sc ( xid );
	is_8169 = ( early || sb || sc );

	/* The RX Packet Maximum Size register is present only on
	 * 8169.  Try to set to our intended MTU.  The RMS filter drops
	 * frames above RTL_RX_MAX_LEN; realtek_poll_rx() validates lengths too.
	 */
	rms = RTL_RX_MAX_LEN;
	writew ( rms, rtl->regs + RTL_RMS );
	check_rms = readw ( rtl->regs + RTL_RMS );

	if ( is_8169 )
		writeb ( RTL_9346CR_UNLOCK, rtl->regs + RTL_9346CR );

	/* Keep DAC/VLAN offloads disabled, but preserve board-specific
	 * CPCR bits.  DAC can cause lockups even when only 32-bit
	 * addresses are used.
	 */
	cpcr = readw ( rtl->regs + RTL_CPCR );
	cpcr &= ~( RTL_CPCR_DAC | RTL_CPCR_VLAN );
	cpcr |= ( RTL_CPCR_MULRW | RTL_CPCR_CPRX | RTL_CPCR_CPTX );
	if ( early )
		cpcr |= RTL_CPCR_ENAPLL;
	writew ( cpcr, rtl->regs + RTL_CPCR );
	check_cpcr = readw ( rtl->regs + RTL_CPCR );

	/* A controller that returns all ones from TxConfig is not responding
	 * and would otherwise look like a legacy 8139. */
	if ( tcr == 0xffffffffUL ) {
		DBGC ( rtl, "REALTEK %p is not responding\n", rtl );
		return false;
	}

	/* Detect device type */
	if ( ( check_rms == rms ) || is_8169 ) {
		DBGC ( rtl, "REALTEK %p appears to be an RTL8169\n", rtl );
		rtl->have_phy_regs = 1;
		rtl->tppoll = RTL_TPPOLL_8169;
		dma_set_mask_64bit ( rtl->dma );
		realtek_init_8169 ( rtl, xid, early, sc, is_8169 );
	} else {
		if ( ( check_cpcr == cpcr ) && ( cpcr != 0xffff ) ) {
			DBGC ( rtl, "REALTEK %p appears to be an RTL8139C+\n",
			       rtl );
			rtl->tppoll = RTL_TPPOLL_8139CP;
			dma_set_mask_64bit ( rtl->dma );
		} else {
			DBGC ( rtl, "REALTEK %p appears to be an RTL8139\n",
			       rtl );
			rtl->legacy = 1;
		}
	}
	return true;
}

/**
 * Probe PCI device
 *
 * @v pci		PCI device
 * @ret rc		Return status code
 */
static int realtek_probe ( struct pci_device *pci ) {
	struct net_device *netdev;
	struct realtek_nic *rtl;
	unsigned int i;
	int rc;

	/* Allocate and initialise net device */
	netdev = alloc_etherdev ( sizeof ( *rtl ) );
	if ( ! netdev ) {
		rc = -ENOMEM;
		goto err_alloc;
	}
	netdev_init ( netdev );
	rtl = netdev->priv;
	pci_set_drvdata ( pci, netdev );
	netdev->dev = &pci->dev;
	memset ( rtl, 0, sizeof ( *rtl ) );
	rtl->iface = pci->iface;
	rtl->pci = pci;
	realtek_init_ring ( &rtl->tx, RTL_NUM_TX_DESC, RTL_TNPDS );
	realtek_init_ring ( &rtl->rx, RTL_NUM_RX_DESC, RTL_RDSAR );

	/* Fix up PCI device */
	adjust_pci_device ( pci );

	/* Map registers */
	rtl->regs = pci_ioremap ( pci, pci->membase, realtek_bar_size ( pci->vendor, pci->device ) );
	if ( ! rtl->regs ) {
		rc = -ENODEV;
		goto err_ioremap;
	}
	rtl->iface->mmio = ( uintptr_t ) rtl->regs;

	/* Configure DMA */
	rtl->dma = &pci->dma;
	netdev->dma = rtl->dma;

	/* Reset the NIC */
	if ( ( rc = realtek_reset ( rtl ) ) != 0 )
		goto err_reset;

	/* Detect device type */
	if ( ! realtek_detect ( rtl ) ) {
		rc = -ENODEV;
		goto err_reset;
	}

	/* Fetch MAC address from the backup or ID register */
	for ( i = 0 ; i < ETH_ALEN ; i++ ) {
		if ( rtl->have_ocp ) {
			netdev->hw_addr[i] =
				readb ( rtl->regs + RTL_MAC0_BKP + i );
		} else {
			netdev->hw_addr[i] =
				readb ( rtl->regs + RTL_IDR0 + i );
		}
	}
	if ( ! is_valid_ether_addr ( netdev->hw_addr ) ) {
		if ( rtl->have_ocp ) {
			rc = -ENODEV;
			goto err_nvs_read;
		}
		if ( ( rc = realtek_init_eeprom ( rtl ) ) != 0 )
			goto err_nvs_read;
		if ( ( rc = realtek_fetch_mac_eeprom ( rtl,
						       netdev->hw_addr ) ) != 0 )
			goto err_nvs_read;
	}

	/* memtest86+ adaptation: MII access uses direct helpers. */

	/* Initialise RTL8125/RTL8126 hardware, if applicable */
	if ( rtl->have_ocp ) {
		if ( rtl->mac_ver == 80 ) {
			realtek_hw_start_8127 ( rtl );
		} else if ( rtl->mac_ver == 70 ) {
			realtek_hw_start_8126 ( rtl );
		} else {
			realtek_hw_start_8125 ( rtl );
		}
	}

	/* Reset PHY */
	if ( ( rc = realtek_phy_reset ( rtl ) ) != 0 )
		goto err_phy_reset;

	/* Register network device */
	if ( ( rc = register_netdev ( netdev ) ) != 0 )
		goto err_register_netdev;

	/* Set initial link state */
	realtek_check_link ( netdev );

	return 0;

 err_register_netdev:
 err_phy_reset:
 err_nvs_read:
	realtek_reset ( rtl );
 err_reset:
	iounmap ( rtl->regs );
 err_ioremap:
	netdev_nullify ( netdev );
	netdev_put ( netdev );
 err_alloc:
	return rc;
}

/**
 * Remove PCI device
 *
 * @v pci		PCI device
 */
static void realtek_remove ( struct pci_device *pci ) {
	struct net_device *netdev = pci_get_drvdata ( pci );
	struct realtek_nic *rtl = netdev->priv;

	/* Unregister network device */
	unregister_netdev ( netdev );

	/* Reset card */
	realtek_reset ( rtl );

	/* Free network device */
	iounmap ( rtl->regs );
	netdev_nullify ( netdev );
	netdev_put ( netdev );
}

/** Realtek PCI device IDs */
static struct pci_device_id realtek_nics[] = {
	PCI_ROM ( 0x0001, 0x8168, "clone8169",	"Cloned 8169", 0 ),
	PCI_ROM ( 0x018a, 0x0106, "fpc0106tx",	"LevelOne FPC-0106TX", 0 ),
	PCI_ROM ( 0x021b, 0x8139, "hne300",	"Compaq HNE-300", 0 ),
	PCI_ROM ( 0x02ac, 0x1012, "s1012",	"SpeedStream 1012", 0 ),
	PCI_ROM ( 0x0357, 0x000a, "ttpmon",	"TTTech TTP-Monitoring", 0 ),
	PCI_ROM ( 0x10ec, 0x8125, "rtl8125",	"RTL8125 2.5Gbps", 0 ),
	PCI_ROM ( 0x10ec, 0x8126, "rtl8126",	"RTL8126 5Gbps", 0 ),
	/* memtest86+ adaptation: RTL8127 PCI IDs. */
	PCI_ROM ( 0x10ec, 0x8127, "rtl8127",	"RTL8127 10Gbps", 0 ),
	PCI_ROM ( 0x10ec, 0x0e10, "rtl8127",	"RTL8127 10Gbps", 0 ),
	PCI_ROM ( 0x10ec, 0x8129, "rtl8129",	"RTL-8129", 0 ),
	PCI_ROM ( 0x10ec, 0x8136, "rtl8136",	"RTL8101E/RTL8102E", 0 ),
	PCI_ROM ( 0x10ec, 0x8138, "rtl8138",	"RT8139 (B/C)", 0 ),
	PCI_ROM ( 0x10ec, 0x8139, "rtl8139",	"RTL-8139/8139C/8139C+", 0 ),
	PCI_ROM ( 0x10ec, 0x8167, "rtl8167",	"RTL-8110SC/8169SC", 0 ),
	PCI_ROM ( 0x10ec, 0x8168, "rtl8168",	"RTL8111/8168B", 0 ),
	PCI_ROM ( 0x10ec, 0x8169, "rtl8169",	"RTL-8169", 0 ),
	PCI_ROM ( 0x1113, 0x1211, "smc1211",	"SMC2-1211TX", 0 ),
	PCI_ROM ( 0x1186, 0x1300, "dfe538",	"DFE530TX+/DFE538TX", 0 ),
	PCI_ROM ( 0x1186, 0x1340, "dfe690",	"DFE-690TXD", 0 ),
	PCI_ROM ( 0x1186, 0x4300, "dge528t",	"DGE-528T", 0 ),
	PCI_ROM ( 0x11db, 0x1234, "sega8139",	"Sega Enterprises 8139", 0 ),
	PCI_ROM ( 0x1259, 0xa117, "allied8139",	"Allied Telesyn 8139", 0 ),
	PCI_ROM ( 0x1259, 0xa11e, "allied81xx",	"Allied Telesyn 81xx", 0 ),
	PCI_ROM ( 0x1259, 0xc107, "allied8169",	"Allied Telesyn 8169", 0 ),
	PCI_ROM ( 0x126c, 0x1211, "northen8139","Northern Telecom 8139", 0 ),
	PCI_ROM ( 0x13d1, 0xab06, "fe2000vx",	"Abocom FE2000VX", 0 ),
	PCI_ROM ( 0x1432, 0x9130, "edi8139",	"Edimax 8139", 0 ),
	PCI_ROM ( 0x14ea, 0xab06, "fnw3603tx",	"Planex FNW-3603-TX", 0 ),
	PCI_ROM ( 0x14ea, 0xab07, "fnw3800tx",	"Planex FNW-3800-TX", 0 ),
	PCI_ROM ( 0x1500, 0x1360, "delta8139",	"Delta Electronics 8139", 0 ),
	PCI_ROM ( 0x16ec, 0x0116, "usr997902",	"USR997902", 0 ),
	PCI_ROM ( 0x1737, 0x1032, "linksys8169","Linksys 8169", 0 ),
	PCI_ROM ( 0x1743, 0x8139, "rolf100",	"Peppercorn ROL/F-100", 0 ),
	PCI_ROM ( 0x4033, 0x1360, "addron8139",	"Addtron 8139", 0 ),
	PCI_ROM ( 0xffff, 0x8139, "clonse8139",	"Cloned 8139", 0 ),
};

static const struct pci_device_id *realtek_hw_id ( uint16_t vendor,
						    uint16_t device ) {
	unsigned int i;

	for ( i = 0 ; i < ( sizeof ( realtek_nics ) / sizeof ( realtek_nics[0] ) ) ; i++ ) {
		if ( ( realtek_nics[i].vendor == vendor ) && ( realtek_nics[i].device == device ) )
			return &realtek_nics[i];
	}
	return NULL;
}

/** Realtek PCI driver */
static struct pci_driver realtek_driver __pci_driver __unused = {
	.ids = realtek_nics,
	.id_count = ( sizeof ( realtek_nics ) / sizeof ( realtek_nics[0] ) ),
	.probe = realtek_probe,
	.remove = realtek_remove,
};
