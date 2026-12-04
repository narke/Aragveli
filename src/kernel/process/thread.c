/*
 * Copyright (c) 2017 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <lib/c/assert.h>
#include <lib/c/string.h>
#include <lib/c/stdlib.h>
#include <lib/status.h>
#include <arch/x86/irq.h>
#include <arch/x86/paging.h>
#include <arch/x86/gdt.h>
#include <arch/x86/syscall.h>
#include <arch/x86/per_cpu.h>
#include "thread.h"
#include "scheduler.h"
#include "semaphore.h"
#include "process.h"

extern void enter_user_mode(uint32_t, uint32_t);
extern volatile uint32_t g_pit_ticks;

static TAILQ_HEAD(, thread) zombie_threads;
static spinlock_t zombie_lock = SPINLOCK_INIT;

static TAILQ_HEAD(, thread) sleepers = TAILQ_HEAD_INITIALIZER(sleepers);
static spinlock_t sleeper_lock = SPINLOCK_INIT;

static void
thread_reap(void)
{
	TAILQ_HEAD(, thread) dead;
	uint32_t flags;
	thread_t *zombie_thread;
	thread_t *tmp;

	TAILQ_INIT(&dead);
	flags = spinlock_lock_irqsave(&zombie_lock);

	for (zombie_thread = TAILQ_FIRST(&zombie_threads);
		zombie_thread != NULL;
		zombie_thread = tmp)
	{
		tmp = TAILQ_NEXT(zombie_thread, zombie);

		if (zombie_thread->on_cpu)
		{
			continue;
		}

		TAILQ_REMOVE(&zombie_threads, zombie_thread, zombie);
		TAILQ_INSERT_TAIL(&dead, zombie_thread, zombie);
	}

	spinlock_unlock_irqrestore(&zombie_lock, flags);

	while ((zombie_thread = TAILQ_FIRST(&dead)) != NULL)
	{
		TAILQ_REMOVE(&dead, zombie_thread, zombie);
		free((void *)zombie_thread->stack_base_address);
		free(zombie_thread);
	}
}

static void
idle_thread(uint32_t arg)
{
	(void)arg;

	for (;;)
	{
		thread_reap();
		asm volatile("sti; hlt" ::: "memory");
	}
}

static void
user_thread_entry(uint32_t arg)
{
	process_t *p = (process_t *)arg;

	page_directory_switch(p->page_directory);
	set_kernel_stack(p->thread->kernel_stack_top);
	enter_user_mode(p->entry, p->user_stack_top);
}

static thread_t *
thread_alloc_stack(const char *name)
{
	thread_t *t;

	t = malloc(sizeof(thread_t));
	if (!t)
		return NULL;

	memset(t, 0, sizeof(*t));
	strzcpy(t->name, ((name) ? name : "[NONAME]"), THREAD_MAX_NAMELEN);

	t->stack_base_address = (uint32_t)malloc(THREAD_KERNEL_STACK_SIZE);
	t->stack_size = THREAD_KERNEL_STACK_SIZE;

	if (!t->stack_base_address)
	{
		free(t);
		return NULL;
	}

	/* Needed before the first switch_to(): TSS.esp0 must be valid. */
	t->kernel_stack_top = t->stack_base_address + t->stack_size;
	return t;
}

static thread_t *
thread_alloc(const char *name,
		kernel_thread_start_routine_t start_func,
		void *start_arg)
{
	thread_t *new_thread;

	if (!start_func)
		return NULL;

	new_thread = thread_alloc_stack(name);
	if (!new_thread)
		return NULL;

	cpu_kstate_init(&new_thread->cpu_state,
			(cpu_kstate_function_arg1_t *)start_func,
			(uint32_t)start_arg,
			new_thread->stack_base_address,
			new_thread->stack_size,
			(cpu_kstate_function_arg1_t *)thread_exit,
			(uint32_t)NULL);

	return new_thread;
}

thread_t *
thread_get_current(void)
{
	thread_t *current_thread = this_cpu_current();

	/*
	 * BLOCKED is allowed: wait/sem set that state before schedule(),
	 * which still needs to identify the outgoing thread.
	 */
	assert(current_thread != NULL);
	assert(current_thread->state == THREAD_RUNNING
	    || current_thread->state == THREAD_BLOCKED);
	return current_thread;
}

void
threading_setup(void)
{
	TAILQ_INIT(&zombie_threads);
	threading_setup_cpu();
}

void
threading_setup_cpu(void)
{
	struct cpu *cpu = this_cpu();
	thread_t *idle = thread_alloc("idle", idle_thread, NULL);

	assert(idle != NULL);

	idle->state  = THREAD_RUNNING;
	idle->on_cpu = 1;
	cpu->idle    = idle;
	cpu->current = idle;
}

thread_t *
thread_kernel_create(const char *name,
		kernel_thread_start_routine_t start_func,
		void *start_arg)
{
	thread_t *new_thread = thread_alloc(name, start_func, start_arg);

	if (!new_thread)
		return NULL;

	scheduler_insert_thread(new_thread);

	return new_thread;
}

thread_t *
thread_user_create(const char *name, struct process *process)
{
	thread_t *t;

	if (!process)
		return NULL;

	t = thread_alloc(name, user_thread_entry, process);
	if (!t)
		return NULL;

	t->process = process;
	process->thread = t;
	scheduler_insert_thread(t);

	return t;
}

static void
forkret(uint32_t frame_addr)
{
	syscall_fork_return((struct syscall_frame *)frame_addr);
}

thread_t *
thread_fork_create(const char *name, struct process *process,
		   struct syscall_frame *parent_frame)
{
	thread_t *t;
	struct syscall_frame *cframe;

	if (!process || !parent_frame)
		return NULL;

	t = thread_alloc_stack(name ? name : "[fork]");
	if (!t)
		return NULL;

	/* Frame at stack top; kstate uses the remainder below it. */
	cframe = (struct syscall_frame *)(t->kernel_stack_top
					  - sizeof(struct syscall_frame));
	memcpy_s(cframe, sizeof(*cframe), parent_frame, sizeof(*cframe));
	cframe->eax = 0;

	cpu_kstate_init(&t->cpu_state,
			(cpu_kstate_function_arg1_t *)forkret,
			(uint32_t)cframe,
			t->stack_base_address,
			t->stack_size - sizeof(struct syscall_frame),
			(cpu_kstate_function_arg1_t *)thread_exit,
			(uint32_t)NULL);

	t->process = process;
	process->thread = t;
	scheduler_insert_thread(t);

	return t;
}

void
thread_exit(void)
{
	uint32_t flags;

	X86_IRQs_DISABLE(flags);

	thread_t *self = this_cpu_current();

	if (self->process)
	{
		self->process->thread = NULL;
		self->process = NULL;
	}

	self->state = THREAD_ZOMBIE;

	spinlock_lock(&zombie_lock);
	TAILQ_INSERT_TAIL(&zombie_threads, self, zombie);
	spinlock_unlock(&zombie_lock);

	/* Never returns: switches to the next ready thread. */
	scheduler_switch_to_next(self);
}

uint32_t
thread_ms_to_ticks(uint32_t msec)
{
	/* PIT runs at 100 Hz (10 ms per tick); round up, at least one tick */
	uint32_t ticks = msec / 10 + (msec % 10 != 0);

	return ticks ? ticks : 1;
}

void
thread_sleep_ms(uint32_t msec)
{
	uint32_t flags;
	thread_t *self;

	if (msec == 0)
	{
		return;
	}

	self = thread_get_current();
	flags = spinlock_lock_irqsave(&sleeper_lock);
	self->wake_tick = g_pit_ticks + thread_ms_to_ticks(msec);
	self->on_sleepers = true;
	TAILQ_INSERT_TAIL(&sleepers, self, sleep_next);
	sched_sleep(&sleeper_lock);
	X86_IRQs_ENABLE(flags);
}

void
thread_sleeper_add(thread_t *t, uint32_t ticks)
{
	spinlock_lock(&sleeper_lock);

	t->wake_tick = g_pit_ticks + ticks;
	t->on_sleepers = true;
	TAILQ_INSERT_TAIL(&sleepers, t, sleep_next);

	spinlock_unlock(&sleeper_lock);
}

void
thread_sleeper_remove(thread_t *t)
{
	spinlock_lock(&sleeper_lock);

	if (t->on_sleepers)
	{
		TAILQ_REMOVE(&sleepers, t, sleep_next);
		t->on_sleepers = false;
	}

	spinlock_unlock(&sleeper_lock);
}

/*
 * Expire a timed semaphore waiter. The lock order is sem then sleepers, so
 * only a trylock is allowed here; on contention retry on the next tick.
 */
static bool
sleeper_expire_sem(thread_t *t)
{
	struct semaphore *sem = t->wait_sem;

	if (!spinlock_trylock(&sem->lock))
	{
		return false;
	}

	/* Both locks held: on_sleepers implies still on sem's waitqueue. */
	assert(t->on_waitqueue);

	TAILQ_REMOVE(&sem->waitqueue, t, next);

	t->on_waitqueue = false;
	t->timed_out = true;

	spinlock_unlock(&sem->lock);

	return true;
}

void
thread_sleep_tick(void)
{
	TAILQ_HEAD(, thread) ready;
	thread_t *t;
	thread_t *tmp;
	uint32_t flags;
	uint32_t now = g_pit_ticks;

	TAILQ_INIT(&ready);
	flags = spinlock_lock_irqsave(&sleeper_lock);

	for (t = TAILQ_FIRST(&sleepers); t != NULL; t = tmp)
	{
		tmp = TAILQ_NEXT(t, sleep_next);

		if ((int32_t)(now - t->wake_tick) < 0)
		{
			continue;
		}

		if (t->wait_sem != NULL && !sleeper_expire_sem(t))
		{
			continue;
		}

		TAILQ_REMOVE(&sleepers, t, sleep_next);
		t->on_sleepers = false;
		TAILQ_INSERT_TAIL(&ready, t, sleep_next);
	}

	spinlock_unlock_irqrestore(&sleeper_lock, flags);

	for (t = TAILQ_FIRST(&ready); t != NULL; t = tmp)
	{
		tmp = TAILQ_NEXT(t, sleep_next);
		TAILQ_REMOVE(&ready, t, sleep_next);
		scheduler_insert_thread(t);
	}
}
