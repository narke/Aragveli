/*
 * Copyright (c) 2017-2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 *
 * Programmable Interrupt Timer.
 */

#include <lib/status.h>
#include <arch/x86/io-ports.h>
#include <arch/x86//irq.h>
#include <process/scheduler.h>
#include <process/thread.h>
#include <net/net.h>
#include <usb/usb.h>

#include "pit.h"

extern uintptr_t g_localApicAddr;
volatile uint32_t g_pit_ticks = 0;

/** 82C54's clock's maximal frequency */
#define MAX_FREQUENCY 1193182

/* 82C54's ports */
#define CHANNEL0  0x40	/* Raise an IRQ periodically */
#define CHANNEL1  0x41	/* DRAM refresh */
#define CHANNEL2  0x42	/* PC speaker */
#define CONTROL_REGISTER 0x43


/**
 * "The timer will divide it's input clock of 1.19MHz (1193180Hz)
 * by the number you give it in the data register to figure out
 * how many times per second to fire the signal for that channel."
 * Brandon Friesen
 *
 * IRQ0 will be raised periodically.
 */
status_t
x86_pit_set_frequency(uint32_t frequency)
{
	uint32_t divisor;

	if (frequency == 0 || frequency > MAX_FREQUENCY)
		return -KERNEL_INVALID_VALUE;

	/* Ticks per second
	 * The divisor (16 bits value) is the value which divides the PIT's
	 * input clock (1193180 Hz) to get the desired frequency */
	divisor = MAX_FREQUENCY / frequency;

	/* The divisor must be between 1 and 65536 (16 bits value) */
	if (divisor == 0 || divisor > 65536)
		return -KERNEL_INVALID_VALUE;

	/* Prevent the divisor value to overflow, because it is coded
	 * on 16 bits (can't be greater than 65536) */
	if (divisor == 65536)
		divisor = 0;

	/* Configure the timer (channel 0) frequency by sending LSB+MSB
	 * (0x30) and tell it to behave as a rate generator (mode 2: 0x4)
	 * 0x30 + 0x4 = 0x34 */
	out8(CONTROL_REGISTER, 0x34);

	/* Send LSB */
	out8(CHANNEL0, (divisor & 0xFF));

	/* Send MSB */
	out8(CHANNEL0, (divisor >> 8) & 0xFF);

	return KERNEL_OK;
}

void
timer_interrupt_handler(int number)
{
	static int seconds = 0;
	uint32_t flags;

	(void)number; // Avoid a useless warning ;-)

	g_pit_ticks++;
	thread_sleep_tick();

	usb_tick();

	if (g_pit_ticks % 10 == 0)
	{
		net_wakeup();
	}

	if (g_pit_ticks % 100 == 0)
	{
		seconds++;
	}

	X86_IRQs_DISABLE(flags);
	schedule();
	X86_IRQs_ENABLE(flags);
}

void
PitWait(uint32_t ms)
{
    uint32_t now = g_pit_ticks;
    //kprintf("PitWait: now = %d, ms = %d\n", now, ms);
    ++ms;

    while (g_pit_ticks - now < ms)
    {
        ;
    }
}
