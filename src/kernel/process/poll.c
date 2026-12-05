/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 *
 * poll() over every fd type. Each caller sleeps on its own semaphore, which
 * socket events and keyboard input bump through poll_wake_all(); it then
 * rescans, so readiness is never missed and nothing spins.
 */

#include <lwip/sockets.h>
#include <lwip/sys.h>
#include <lib/queue.h>
#include <arch/x86/irq.h>
#include <arch/x86/spinlock.h>
#include <arch/x86/syscall.h>
#include <arch/x86/uaccess.h>
#include <drivers/ps2_keyboard.h>
#include <net/socket.h>

#include "process.h"
#include "semaphore.h"
#include "thread.h"
#include "poll.h"

#define POLL_MAX	(2 * PROC_NFDS)

struct poll_waiter
{
	semaphore_t *sem;
	TAILQ_ENTRY(poll_waiter) link;
};

static TAILQ_HEAD(, poll_waiter) waiters = TAILQ_HEAD_INITIALIZER(waiters);
static spinlock_t waiters_lock = SPINLOCK_INIT;

void
poll_wake_all(void)
{
	struct poll_waiter *w;
	uint32_t flags = spinlock_lock_irqsave(&waiters_lock);

	TAILQ_FOREACH(w, &waiters, link)
	{
		semaphore_up(w->sem);
	}

	spinlock_unlock_irqrestore(&waiters_lock, flags);
}

static void
waiter_add(struct poll_waiter *w)
{
	uint32_t flags = spinlock_lock_irqsave(&waiters_lock);

	TAILQ_INSERT_TAIL(&waiters, w, link);

	spinlock_unlock_irqrestore(&waiters_lock, flags);
}

static void
waiter_remove(struct poll_waiter *w)
{
	uint32_t flags = spinlock_lock_irqsave(&waiters_lock);

	TAILQ_REMOVE(&waiters, w, link);

	spinlock_unlock_irqrestore(&waiters_lock, flags);
}

/* Fill in revents; returns the number of ready fds or -errno. */
static int
poll_scan(process_t *p, struct pollfd *fds, uint32_t nfds)
{
	struct ksock *socks[POLL_MAX];
	struct pollfd kfd[POLL_MAX];
	uint32_t slot[POLL_MAX];
	uint32_t nsocks = 0;
	int ready = 0;

	for (uint32_t i = 0; i < nfds; i++)
	{
		struct fd *f;

		fds[i].revents = 0;

		if (fds[i].fd < 0)
		{
			continue;
		}

		f = fd_get(p, fds[i].fd);

		if (!f)
		{
			fds[i].revents = POLLNVAL;
		}
		else if (f->type == FD_CONSOLE)
		{
			if ((fds[i].events & POLLIN) && keyboard_available() > 0)
			{
				fds[i].revents |= POLLIN;
			}

			fds[i].revents |= fds[i].events & POLLOUT;
		}
		else if (f->type == FD_SOCKET)
		{
			socks[nsocks] = f->sock;
			kfd[nsocks].events = fds[i].events;
			slot[nsocks++] = i;
		}

		if (fds[i].revents)
		{
			ready++;
		}
	}

	if (nsocks)
	{
		int r = ksock_poll_scan(socks, kfd, nsocks);

		if (r < 0)
		{
			return r;
		}

		for (uint32_t k = 0; k < nsocks; k++)
		{
			fds[slot[k]].revents = kfd[k].revents;

			if (kfd[k].revents)
			{
				ready++;
			}
		}
	}

	return ready;
}

uint32_t
sys_poll(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	uint32_t ufds = frame->ebx;
	uint32_t nfds = frame->ecx;
	int timeout = (int)frame->edx;
	struct pollfd fds[POLL_MAX];
	struct poll_waiter waiter;
	uint32_t start;
	uint32_t flags;
	int ready;

	if (!p)
	{
		return (uint32_t)-EINVAL;
	}

	if (nfds > POLL_MAX)
	{
		return (uint32_t)-EINVAL;
	}

	if (nfds && copy_from_user(p->page_directory, fds, ufds,
				   nfds * sizeof(struct pollfd)) != 0)
	{
		return (uint32_t)-EFAULT;
	}

	/* Entered with IRQs off; sleeping and socket scans need them on. */
	X86_IRQs_DISABLE(flags);
	asm volatile("sti" ::: "memory");

	waiter.sem = semaphore_create(0);

	if (!waiter.sem)
	{
		X86_IRQs_ENABLE(flags);
		return (uint32_t)-ENOMEM;
	}

	waiter_add(&waiter);
	start = sys_now();

	for (;;)
	{
		uint32_t wait_ms = 0;	/* 0: forever */

		ready = poll_scan(p, fds, nfds);

		if (ready != 0 || timeout == 0)
		{
			break;
		}

		if (timeout > 0)
		{
			uint32_t elapsed = sys_now() - start;

			if (elapsed >= (uint32_t)timeout)
			{
				break;
			}

			wait_ms = (uint32_t)timeout - elapsed;
		}

		semaphore_down_timeout(waiter.sem, wait_ms);
	}

	waiter_remove(&waiter);
	semaphore_destroy(waiter.sem);
	X86_IRQs_ENABLE(flags);

	if (ready < 0)
	{
		return (uint32_t)ready;
	}

	if (nfds && copy_to_user(p->page_directory, ufds, fds,
				 nfds * sizeof(struct pollfd)) != 0)
	{
		return (uint32_t)-EFAULT;
	}

	return (uint32_t)ready;
}
