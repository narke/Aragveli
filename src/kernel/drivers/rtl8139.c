/*
 * Copyright (c) 2018, 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <arch/x86/spinlock.h>
#include <arch/x86/io-ports.h>
#include <lib/c/stdlib.h>
#include <lib/c/string.h>
#include <lib/c/stdio.h>
#include <lib/c/stdbool.h>
#include <arch/x86/irq.h>
#include <arch/x86/paging.h>
#include <drivers/vbe.h>
#include <arch/x86/acpi.h>
#include <arch/x86/idt.h>
#include <arch/x86/ioapic.h>
#include <process/semaphore.h>

#include "rtl8139.h"
#include "pci.h"


// https://wiki.osdev.org/RTL8139

#define CMD 0x37
#define IMR 0x3c // Interrupt Mask Register
#define ISR 0x3e // Interrupt Status Register

#define RCR 0x44 // Receive Config Register

#define CONFIG_1 0x52

#define RX_OK 0x01
#define RX_ERR 0x02
#define TX_OK 0x04
#define TX_ERR 0x08
#define RX_OVERFLOW 0x10      /* RxBufOvw: ring full */
#define RX_FIFO_OVERFLOW 0x40 /* RxFIFOOvw */
#define TX_STATUS 0x10
#define TX_ADDRESS 0x20
#define TX_BUFFER_SIZE 1536
#define TX_HOST_OWNS 0x2000
#define TX_FIFO_THRESHOLD 256

#define RCR_AAP  (1 << 0) /* Accept All Packets */
#define RCR_APM  (1 << 1) /* Accept Physical Match Packets */
#define RCR_AM   (1 << 2) /* Accept Multicast Packets */
#define RCR_AB   (1 << 3) /* Accept Broadcast Packets */
#define RCR_WRAP (1 << 7) /* Wrap packets too long */

#define RX_BUF 0x30
#define RX_BUF_PTR 0x38
#define RX_BUF_ADDR 0x3a

#define RX_MISSED 0x4c

#define CMD_NOT_EMPTY 0x01

#define RX_RING_SIZE 8192
#define RX_BUFFER_LENGTH (RX_RING_SIZE + 16 + 2048)

#define RX_STATUS_OK 0x1
#define RX_BAD_ALIGN 0x2
#define RX_CRC_ERR 0x4
#define RX_TOO_LONG 0x8
#define RX_RUNT 0x10
#define RX_BAD_SYMBOL 0x20
#define RX_BROADCAST 0x2000
#define RX_PHYSICAL 0x4000
#define RX_MULTICAST 0x8000
#define RX_ERROR_BITS (RX_BAD_SYMBOL | RX_RUNT | RX_TOO_LONG | RX_CRC_ERR | RX_BAD_ALIGN)

/* Header length while the card is still DMA-ing the frame */
#define RX_EARLY_PENDING 0xfff0

/* Bound on CMD register polls in the receiver on/off handshake */
#define RX_HANDSHAKE_POLLS 1000

#define NB_TX_DESCRIPTORS 4
#define TX_TIMEOUT_MS 100

#define ETH_MIN_LENGTH 60
#define ETH_FRAME_LEGTH 1514

#define CMD_TE 0x04 /* Transmitter Enable */
#define CMD_RE 0x08 /* Receiver Enable */

#define RCR_CONFIG (RCR_AAP | RCR_APM | RCR_AM | RCR_AB | RCR_WRAP)

pci_device_t  pci_rtl8139_device;
rtl8139_dev_t rtl8139_device;
static spinlock_t tx_lock = SPINLOCK_INIT;
static semaphore_t *tx_free;		/* free TX descriptors */
static uint32_t tx_dirty_idx;		/* oldest descriptor still owned by the card */
static uint32_t tx_in_flight;		/* under tx_lock */
static void (*rx_notify)(void);
static uint32_t rx_resets;
#ifdef CONFIG_SELFTEST
static volatile bool rx_reset_requested;
#endif


/* Wait (bounded) until the CMD bits in mask read back as value. */
static bool
cmd_wait(uint8_t mask, uint8_t value)
{
	for (int i = 0; i < RX_HANDSHAKE_POLLS; i++)
	{
		if ((in8(rtl8139_device.io_base + CMD) & mask) == value)
		{
			return true;
		}
	}

	return false;
}

/*
 * Restart the receiver on an empty ring, as Linux 8139too's rtl8139_rx_err()
 * does. TE stays set, so transmission is not disturbed.
 * Only the rx thread (rtl8139_receive's caller) may call this.
 */
static void
rtl8139_rx_reset(uint32_t bad_status, uint32_t bad_size)
{
	uint16_t io = rtl8139_device.io_base;
	bool ok;

	rx_resets++;

	out8(io + CMD, CMD_TE);
	ok = cmd_wait(CMD_RE, 0);

	out8(io + CMD, CMD_RE | CMD_TE);
	ok = cmd_wait(CMD_RE | CMD_TE, CMD_RE | CMD_TE) && ok;

	out32(io + RCR, RCR_CONFIG);
	out32(io + RX_BUF, VA2PA(rtl8139_device.rx_buffer));
	rtl8139_device.rx_buffer_idx = 0;
	out16(io + RX_BUF_PTR, (uint16_t)(0 - 0x10));

	kprintf("RTL8139: RX reset #%u (status 0x%x, size %u)%s\n",
		(unsigned int)rx_resets, (unsigned int)bad_status,
		(unsigned int)bad_size, ok ? "" : ", handshake timed out");
}

#ifdef CONFIG_SELFTEST
void
rtl8139_rx_reset_selftest(void)
{
	rx_reset_requested = true;
}
#endif

void
rtl8139_receive(rtl8139_rx_handler_t deliver)
{
#ifdef CONFIG_SELFTEST
	if (rx_reset_requested)
	{
		rx_reset_requested = false;
		rtl8139_rx_reset(0, 0);
		return;
	}
#endif

	while ((in8(rtl8139_device.io_base + CMD) & CMD_NOT_EMPTY) == 0)
	{
		uint32_t offset = rtl8139_device.rx_buffer_idx;
		uint32_t rx_status = *(uint32_t *)(rtl8139_device.rx_buffer + offset);
		uint32_t rx_size = rx_status >> 16;
		rx_status &= 0xFFFF;

		// Still being written: the frame's own RX_OK interrupt follows.
		if (rx_size == RX_EARLY_PENDING)
		{
			return;
		}

		if (!(rx_status & RX_STATUS_OK) ||
			(rx_status & RX_ERROR_BITS) ||
			(rx_size < ETH_MIN_LENGTH) ||
			(rx_size > ETH_FRAME_LEGTH + 4)) // 4-byte checksum
		{
			rtl8139_rx_reset(rx_status, rx_size);
			return;
		}

		// Discard FCS
		deliver(rtl8139_device.rx_buffer + offset + 4, rx_size - 4);

		// Align on 4 bytes
		rtl8139_device.rx_buffer_idx = ((offset + rx_size + 4 + 3) & ~3UL) % RX_RING_SIZE;
		out16(rtl8139_device.io_base + RX_BUF_PTR, (uint16_t)(rtl8139_device.rx_buffer_idx - 0x10));
	}
}

void
rtl8139_set_rx_notify(void (*notify)(void))
{
	rx_notify = notify;
}

/*
 * Return descriptors the card has handed back (OWN set) to the free pool.
 * Called from the TX interrupt, and from send_packet() as a recovery path
 * should an interrupt ever be lost.
 */
static void
tx_reap(void)
{
	uint32_t reclaimed = 0;
	uint32_t flags = spinlock_lock_irqsave(&tx_lock);

	while (tx_in_flight > 0)
	{
		uint32_t status = in32((uint16_t)(rtl8139_device.io_base
				+ TX_STATUS + tx_dirty_idx * 4));

		if (!(status & TX_HOST_OWNS))
		{
			break;
		}

		tx_dirty_idx = (tx_dirty_idx + 1) % NB_TX_DESCRIPTORS;
		tx_in_flight--;
		reclaimed++;
	}

	spinlock_unlock_irqrestore(&tx_lock, flags);

	while (reclaimed--)
	{
		semaphore_up(tx_free);
	}
}

static void
handle_tx(void)
{
	tx_reap();
}

static void
packet_handler(int number)
{
	(void)number;
	uint16_t status = in16(rtl8139_device.io_base + ISR);

	if (!status)
		return;

	// Acknowledge
	out16(rtl8139_device.io_base + ISR, status);

	// Draining the ring (moving CAPR) is also how the card recovers from
	// an overflow.
	if (status & (RX_OK | RX_ERR | RX_OVERFLOW | RX_FIFO_OVERFLOW))
	{
		if (rx_notify != NULL)
		{
			rx_notify();
		}
	}

	if (status & (TX_OK | TX_ERR))
	{
		handle_tx();
	}
}

static void
read_mac_address(void)
{
	uint32_t mac_part1 = in32(rtl8139_device.io_base + 0x00);
	uint16_t mac_part2 = in16(rtl8139_device.io_base + 0x04);

	rtl8139_device.mac_addr[0] = (uint8_t)(mac_part1 >> 0);
	rtl8139_device.mac_addr[1] = (uint8_t)(mac_part1 >> 8);
	rtl8139_device.mac_addr[2] = (uint8_t)(mac_part1 >> 16);
	rtl8139_device.mac_addr[3] = (uint8_t)(mac_part1 >> 24);

	rtl8139_device.mac_addr[4] = (uint8_t)(mac_part2 >> 0);
	rtl8139_device.mac_addr[5] = (uint8_t)(mac_part2 >> 8);

	vbe_set_color(NORMAL_YELLOW);
	kprintf("MAC address: %02x:%02x:%02x:%02x:%02x:%02x\n",
			rtl8139_device.mac_addr[0],
			rtl8139_device.mac_addr[1],
			rtl8139_device.mac_addr[2],
			rtl8139_device.mac_addr[3],
			rtl8139_device.mac_addr[4],
			rtl8139_device.mac_addr[5]);
}

/*
 * Blocks (never spins) until a TX descriptor is free, so it must be called
 * from thread context.
 */
ssize_t
send_packet(const void *data, size_t length)
{
	uint32_t flags;
	uint8_t *buffer;

	if (tx_free == NULL || length > TX_BUFFER_SIZE)
	{
		return -1;
	}

	if (semaphore_down_timeout(tx_free, TX_TIMEOUT_MS) != 0)
	{
		tx_reap();

		if (!semaphore_trydown(tx_free))
		{
			kprintf("RTL8139: TX timeout, frame dropped.\n");
			return -1;
		}
	}

	flags = spinlock_lock_irqsave(&tx_lock);

	// The free descriptor is always the one after the in-flight ones.
	buffer = rtl8139_device.tx_buffer
		+ (TX_BUFFER_SIZE * rtl8139_device.tx_buffer_idx);

	memcpy_s(buffer, TX_BUFFER_SIZE, data, length);

	// Padding
	while (length < ETH_MIN_LENGTH)
	{
		buffer[length++] = '\0';
	}

	tx_in_flight++;

	// Move TX buffer's content to the internal transmission FIFO
	// and then to PCI bus.
	out32((uint16_t)(rtl8139_device.io_base + TX_STATUS + rtl8139_device.tx_buffer_idx * 4),
			((TX_FIFO_THRESHOLD << 11) & 0x003F0000) | length);

	// Select a new descriptor for future transmission.
	rtl8139_device.tx_buffer_idx = (rtl8139_device.tx_buffer_idx + 1) % NB_TX_DESCRIPTORS;

	spinlock_unlock_irqrestore(&tx_lock, flags);

	return (ssize_t)length;
}

void
rtl8139_setup(void)
{
	// Get RTL8139 PCI device
	pci_rtl8139_device = pci_device_lookup(RTL8139_VENDOR_ID,
			RTL8139_DEVICE_ID);

	if (pci_rtl8139_device.vendor_id == 0 && pci_rtl8139_device.device_id == 0)
		return;

	// 1. Enable PCI Bus Mastering (allows DMA)
	uint32_t cmd_register = pci_config_read_dword(pci_rtl8139_device.bus,
			pci_rtl8139_device.slot, pci_rtl8139_device.func, 0x4);
	cmd_register |= (1 << 2);
	pci_config_write_dword(pci_rtl8139_device.bus, pci_rtl8139_device.slot,
			pci_rtl8139_device.func, 0x4, cmd_register);

	// Set current TSAD
	rtl8139_device.tx_buffer_idx = 0;
	tx_dirty_idx = 0;
	tx_in_flight = 0;

	// 2. Get the I/O base address
	uint32_t io_base = pci_config_read_dword(
			pci_rtl8139_device.bus,
			pci_rtl8139_device.slot,
			pci_rtl8139_device.func,
			0x10
	);

	rtl8139_device.io_base = (uint16_t)(io_base & (~0x3UL));

	// 3. Power on the device
	out8(rtl8139_device.io_base + CONFIG_1, 0x0);

	// 4. Software reset
	out8(rtl8139_device.io_base + CMD, 0x10);

	while ((in8(rtl8139_device.io_base + CMD) & 0x10) != 0)
	{
		/* Wait for RST to be done */
	}

	// 5. Init the receive buffer
	rtl8139_device.rx_buffer = malloc(RX_BUFFER_LENGTH);

	if (!rtl8139_device.rx_buffer)
	{
		return;
	}

	memset(rtl8139_device.rx_buffer, 0x0, RX_BUFFER_LENGTH);
	out32(rtl8139_device.io_base + RX_BUF, VA2PA(rtl8139_device.rx_buffer));
	out32(rtl8139_device.io_base + RX_BUF_PTR, 0);
	out32(rtl8139_device.io_base + RX_BUF_ADDR, 0);

	rtl8139_device.rx_buffer_idx = 0;

	// and Tx buffer DMA addresses
	rtl8139_device.tx_buffer = malloc(TX_BUFFER_SIZE * NB_TX_DESCRIPTORS);

	if (!rtl8139_device.tx_buffer)
	{
		free(rtl8139_device.rx_buffer);
		rtl8139_device.rx_buffer = NULL;
		return;
	}

	for (uint16_t i = 0; i < NB_TX_DESCRIPTORS; i++)
	{
		out32((uint16_t)(rtl8139_device.io_base + TX_ADDRESS + (i * 4)),
				VA2PA(rtl8139_device.tx_buffer + (TX_BUFFER_SIZE * i)));
	}

	tx_free = semaphore_create(NB_TX_DESCRIPTORS);

	if (!tx_free)
	{
		free(rtl8139_device.tx_buffer);
		free(rtl8139_device.rx_buffer);
		rtl8139_device.tx_buffer = NULL;
		rtl8139_device.rx_buffer = NULL;
		return;
	}

	// 6. Set IMR + ISR, enable some interrupts
	out16(rtl8139_device.io_base + IMR, RX_OK | RX_ERR | TX_OK | TX_ERR
			| RX_OVERFLOW | RX_FIFO_OVERFLOW);

	// 7. Set RCR (Receive Configuration Register)
	out32(rtl8139_device.io_base + RCR, RCR_CONFIG);

	// 8. Enable RX and TX
	out32(rtl8139_device.io_base + RX_MISSED, 0x0);
	out8(rtl8139_device.io_base + CMD, 0x0c); // Sets the RE and TE bits high

	// 9. Register IRQ handler
	uint32_t irq_number = pci_config_read_dword(pci_rtl8139_device.bus,
			pci_rtl8139_device.slot, pci_rtl8139_device.func, 0x3c) & 0xff;

	x86_irq_set_routine(irq_number, packet_handler);

	IoApicEnablePciIrq((uint8_t)irq_number);

	read_mac_address();
}
