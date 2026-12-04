/*
 * Copyright (c) 2026 Konstantin Tcholokachvili
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <lib/types.h>
#include <lib/c/assert.h>
#include <lib/c/stdio.h>
#include <lib/c/string.h>
#include <process/semaphore.h>
#include <process/thread.h>

#include "semaphore-test.h"

extern volatile uint32_t g_pit_ticks;

static semaphore_t *signal_sem;

static void
signaler(uint32_t arg)
{
	thread_sleep_ms(arg);
	semaphore_up(signal_sem);
}

void
test_semaphore_timeout(void)
{
	semaphore_t *sem = semaphore_create(0);
	uint32_t start;
	int ret;

	assert(sem != NULL);

	/* Nobody signals: must time out after roughly 50 ms. */
	start = g_pit_ticks;
	ret = semaphore_down_timeout(sem, 50);
	assert(ret == -1);
	assert(g_pit_ticks - start >= 5);

	/* Count already available: immediate success. */
	semaphore_up(sem);
	assert(semaphore_trydown(sem));
	assert(!semaphore_trydown(sem));
	semaphore_up(sem);
	assert(semaphore_down_timeout(sem, 50) == 0);

	/* Signaled at ~30 ms, well before the 1 s timeout. */
	signal_sem = sem;
	start = g_pit_ticks;
	thread_kernel_create("sem-test", signaler, (void *)30);
	ret = semaphore_down_timeout(sem, 1000);
	assert(ret == 0);
	assert(g_pit_ticks - start < 100);

	/* The cancelled timeout must not fire later or leave a sleeper. */
	thread_sleep_ms(1100);
	assert(!semaphore_trydown(sem));

	semaphore_destroy(sem);
	kprintf("semaphore timeout test: OK\n");
}
