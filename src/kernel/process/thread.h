/*
 * Copyright (c) 2017, 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#pragma once

#include <lib/queue.h>
#include <lib/types.h>
#include <lib/c/stdbool.h>
#include <arch/x86/cpu-context.h>
#include <memory/frame.h>


/*
 * The size of the stack of a kernel thread
 */
#define THREAD_KERNEL_STACK_SIZE (4 * PAGE_SIZE)

#define THREAD_MAX_NAMELEN 32

/*
 * The possible states of a valid thread
 */
typedef enum
{
	/* 0 = new thread after memset, not yet on the ready queue */
	THREAD_READY = 1,
	THREAD_RUNNING,
	THREAD_BLOCKED,
	THREAD_ZOMBIE,
} thread_state;

/*
 * Definition of the function executed by a kernel thread
 */
typedef void (*kernel_thread_start_routine_t)(uint32_t arg);

typedef struct thread
{
	/* Kernel stack parameters */
	paddr_t		stack_base_address;
	uint32_t	stack_size;
	/* THREAD_MAX_NAMELEN; write only via strzcpy(..., THREAD_MAX_NAMELEN). */
	char		name[THREAD_MAX_NAMELEN]; /* Flawfinder: ignore */
	thread_state	state;
	struct cpu_state *cpu_state;
	struct process  *process;
	uint32_t        kernel_stack_top;
	volatile uint32_t on_cpu;
	uint32_t wake_tick;			/* PIT tick to wake a sleeper */
	struct semaphore *wait_sem;		/* set during a timed down */
	bool on_waitqueue;			/* under wait_sem->lock */
	bool on_sleepers;			/* under sleeper_lock */
	bool timed_out;
	int lwip_errno;
	TAILQ_ENTRY(thread) next;		/* mutex/sem waitqueue */
	TAILQ_ENTRY(thread) sched_next;		/* ready queue */
	TAILQ_ENTRY(thread) sleep_next;		/* timed sleepers */
	TAILQ_ENTRY(thread) zombie;
} thread_t;


struct syscall_frame;

void threading_setup(void);
thread_t *thread_kernel_create(const char *name,
		kernel_thread_start_routine_t start_func,
		void *start_arg);
thread_t *thread_user_create(const char *name, struct process *process);
thread_t *thread_fork_create(const char *name, struct process *process,
			     struct syscall_frame *parent_frame);
void thread_exit(void) __attribute__((noreturn));
thread_t *thread_get_current(void);
void threading_setup_cpu(void);
void thread_sleep_ms(uint32_t msec);
void thread_sleep_tick(void);
uint32_t thread_ms_to_ticks(uint32_t msec);

/* Caller holds t->wait_sem->lock with IRQs off (lock order: sem, sleepers). */
void thread_sleeper_add(thread_t *t, uint32_t ticks);
void thread_sleeper_remove(thread_t *t);
