/*
 * Copyright (c) 2018, 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#pragma once

#include <arch/x86/spinlock.h>
#include <lib/c/stdbool.h>
#include <lib/types.h>
#include <process/semaphore.h>
#include "pci.h"

#define RTL8139_VENDOR_ID 0x10EC
#define RTL8139_DEVICE_ID 0x8139

#define RTL8139_MAX_DEVICES 4

typedef struct rtl8139_dev {
	int      index;
	pci_device_t pci;
	uint8_t  irq;
	uint8_t  bar_type;
	uint16_t io_base;
	uint32_t mem_base;
	bool     eeprom_exist;
	uint8_t  mac_addr[6];
	uint8_t  *rx_buffer;
	uint32_t rx_buffer_idx;
	uint8_t  *tx_buffer;
	volatile uint32_t tx_buffer_idx;

	spinlock_t   tx_lock;
	semaphore_t  *tx_free;		/* free TX descriptors */
	uint32_t     tx_dirty_idx;	/* oldest descriptor still owned by the card */
	uint32_t     tx_in_flight;	/* under tx_lock */
	uint32_t     rx_resets;
#ifdef CONFIG_SELFTEST
	volatile bool rx_reset_requested;
#endif

	/* rx_* are written by the rx thread only, tx_* under tx_lock. */
	uint32_t rx_packets;
	uint32_t rx_bytes;
	uint32_t tx_packets;
	uint32_t tx_bytes;
	uint32_t tx_dropped;
} rtl8139_dev_t;

typedef void (*rtl8139_rx_handler_t)(void *arg, const uint8_t *frame,
				     size_t length);

/* Probe and start every RTL8139 on the PCI bus. */
void rtl8139_setup(void);
int rtl8139_count(void);
rtl8139_dev_t *rtl8139_get(int index);

ssize_t send_packet(rtl8139_dev_t *dev, const void *data, size_t length);
void rtl8139_receive(rtl8139_dev_t *dev, rtl8139_rx_handler_t deliver,
		     void *arg);
/* One callback for all cards: they share a single rx thread. */
void rtl8139_set_rx_notify(void (*notify)(void));

#ifdef CONFIG_SELFTEST
/* Ask the next rtl8139_receive() call on every card to reset the receiver. */
void rtl8139_rx_reset_selftest(void);
#endif
