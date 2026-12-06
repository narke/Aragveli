#include <lwip/sys.h>
#include <lwip/stats.h>
#include <lwip/tcpip.h>
#include <lib/status.h>
#include <lib/c/stdlib.h>
#include <lib/c/assert.h>
#include <arch/x86/spinlock.h>
#include <arch/x86/per_cpu.h>
#include <process/semaphore.h>
#include <process/mutex.h>
#include <process/thread.h>

#define DEFAULT_MBOX_SIZE 16
#define NO_OWNER 0xffffffffUL

/* sys objects come and go on any thread: the counters need the lock. */
#define SYS_STAT(stmt)					\
	do						\
	{						\
		SYS_ARCH_DECL_PROTECT(lev);		\
		SYS_ARCH_PROTECT(lev);			\
		stmt;					\
		SYS_ARCH_UNPROTECT(lev);		\
	} while (0)

extern volatile uint32_t g_pit_ticks;

struct sys_mbox
{
	void		**slots;
	int		size;
	int		head;
	int		tail;
	spinlock_t	lock;
	semaphore_t	*not_empty;	/* counts queued messages */
	semaphore_t	*not_full;	/* counts free slots */
};

struct lwip_thread_start
{
	lwip_thread_fn	fn;
	void		*arg;
};

static spinlock_t prot_lock = SPINLOCK_INIT;
static volatile uint32_t prot_owner = NO_OWNER;
static uint32_t prot_depth;

static thread_t *tcpip_thread;
static thread_t *core_lock_holder;

u32_t
sys_now(void)
{
	/* The PIT runs at 100 Hz. */
	return g_pit_ticks * 10;
}

u32_t
net_rand(void)
{
	static uint32_t state;

	if (state == 0)
	{
		uint32_t lo, hi;

		asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
		state = (lo ^ hi) | 1;
	}

	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;

	return state;
}

int *
sys_arch_errno(void)
{
	return &thread_get_current()->lwip_errno;
}

void
sys_init(void)
{
}

static u32_t
elapsed_ms(uint32_t start)
{
	return (g_pit_ticks - start) * 10;
}

/*
 * Semaphores
 */

err_t
sys_sem_new(sys_sem_t *sem, u8_t count)
{
	sem->sem = semaphore_create(count);

	if (!sem->sem)
	{
		SYS_STAT(SYS_STATS_INC(sem.err));
		return ERR_MEM;
	}

	SYS_STAT(SYS_STATS_INC_USED(sem));
	return ERR_OK;
}

void
sys_sem_free(sys_sem_t *sem)
{
	semaphore_destroy(sem->sem);
	sem->sem = NULL;
	SYS_STAT(SYS_STATS_DEC(sem.used));
}

void
sys_sem_signal(sys_sem_t *sem)
{
	semaphore_up(sem->sem);
}

u32_t
sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout)
{
	uint32_t start = g_pit_ticks;

	if (semaphore_down_timeout(sem->sem, timeout) != 0)
	{
		return SYS_ARCH_TIMEOUT;
	}

	return elapsed_ms(start);
}

/*
 * Mutexes
 */

err_t
sys_mutex_new(sys_mutex_t *mutex)
{
	mutex->mtx = mutex_create();

	if (!mutex->mtx)
	{
		SYS_STAT(SYS_STATS_INC(mutex.err));
		return ERR_MEM;
	}

	SYS_STAT(SYS_STATS_INC_USED(mutex));
	return ERR_OK;
}

void
sys_mutex_free(sys_mutex_t *mutex)
{
	mutex_destroy(mutex->mtx);
	mutex->mtx = NULL;
	SYS_STAT(SYS_STATS_DEC(mutex.used));
}

void
sys_mutex_lock(sys_mutex_t *mutex)
{
	/* Kernel mutexes are not recursive and report it instead of blocking. */
	status_t status = mutex_lock(mutex->mtx);

	assert(status == KERNEL_OK);
}

void
sys_mutex_unlock(sys_mutex_t *mutex)
{
	status_t status = mutex_unlock(mutex->mtx);

	assert(status == KERNEL_OK);
}

/*
 * Mailboxes: a ring buffer whose slots are counted by two semaphores.
 */

err_t
sys_mbox_new(sys_mbox_t *mbox, int size)
{
	struct sys_mbox *mb;

	if (size <= 0)
	{
		size = DEFAULT_MBOX_SIZE;
	}

	mb = malloc(sizeof(*mb));

	if (!mb)
	{
		SYS_STAT(SYS_STATS_INC(mbox.err));
		return ERR_MEM;
	}

	mb->slots = malloc((size_t)size * sizeof(void *));
	mb->not_empty = semaphore_create(0);
	mb->not_full = semaphore_create(size);

	if (!mb->slots || !mb->not_empty || !mb->not_full)
	{
		if (mb->not_full)
		{
			semaphore_destroy(mb->not_full);
		}

		if (mb->not_empty)
		{
			semaphore_destroy(mb->not_empty);
		}

		free(mb->slots);
		free(mb);
		SYS_STAT(SYS_STATS_INC(mbox.err));
		return ERR_MEM;
	}

	mb->size = size;
	mb->head = 0;
	mb->tail = 0;
	spinlock_init(&mb->lock);
	*mbox = mb;

	SYS_STAT(SYS_STATS_INC_USED(mbox));
	return ERR_OK;
}

void
sys_mbox_free(sys_mbox_t *mbox)
{
	struct sys_mbox *mb = *mbox;

	semaphore_destroy(mb->not_full);
	semaphore_destroy(mb->not_empty);
	free(mb->slots);
	free(mb);
	*mbox = NULL;
	SYS_STAT(SYS_STATS_DEC(mbox.used));
}

/* Caller owns a not_full token. */
static void
mbox_put(struct sys_mbox *mb, void *msg)
{
	uint32_t flags = spinlock_lock_irqsave(&mb->lock);

	mb->slots[mb->tail] = msg;
	mb->tail = (mb->tail + 1) % mb->size;

	spinlock_unlock_irqrestore(&mb->lock, flags);
	semaphore_up(mb->not_empty);
}

/* Caller owns a not_empty token. */
static void *
mbox_get(struct sys_mbox *mb)
{
	void *msg;
	uint32_t flags = spinlock_lock_irqsave(&mb->lock);

	msg = mb->slots[mb->head];
	mb->head = (mb->head + 1) % mb->size;

	spinlock_unlock_irqrestore(&mb->lock, flags);
	semaphore_up(mb->not_full);

	return msg;
}

void
sys_mbox_post(sys_mbox_t *mbox, void *msg)
{
	semaphore_down((*mbox)->not_full);
	mbox_put(*mbox, msg);
}

err_t
sys_mbox_trypost(sys_mbox_t *mbox, void *msg)
{
	if (!semaphore_trydown((*mbox)->not_full))
	{
		return ERR_MEM;
	}

	mbox_put(*mbox, msg);
	return ERR_OK;
}

err_t
sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *msg)
{
	return sys_mbox_trypost(mbox, msg);
}

u32_t
sys_arch_mbox_fetch(sys_mbox_t *mbox, void **msg, u32_t timeout)
{
	uint32_t start = g_pit_ticks;
	void *m;

	if (semaphore_down_timeout((*mbox)->not_empty, timeout) != 0)
	{
		if (msg)
		{
			*msg = NULL;
		}

		return SYS_ARCH_TIMEOUT;
	}

	m = mbox_get(*mbox);

	if (msg)
	{
		*msg = m;
	}

	return elapsed_ms(start);
}

u32_t
sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg)
{
	void *m;

	if (!semaphore_trydown((*mbox)->not_empty))
	{
		return SYS_MBOX_EMPTY;
	}

	m = mbox_get(*mbox);

	if (msg)
	{
		*msg = m;
	}

	return 0;
}

/*
 * Threads
 */

static void
lwip_thread_entry(uint32_t arg)
{
	struct lwip_thread_start start = *(struct lwip_thread_start *)arg;

	free((void *)arg);
	start.fn(start.arg);
	thread_exit();
}

sys_thread_t
sys_thread_new(const char *name, lwip_thread_fn thread, void *arg,
	       int stacksize, int prio)
{
	struct lwip_thread_start *start = malloc(sizeof(*start));
	thread_t *t;

	/* Kernel stacks have a fixed size (THREAD_KERNEL_STACK_SIZE). */
	(void)stacksize;
	(void)prio;

	assert(start != NULL);
	start->fn = thread;
	start->arg = arg;

	t = thread_kernel_create(name, lwip_thread_entry, start);
	assert(t != NULL);

	return t;
}

/*
 * Critical sections: one recursive, SMP-safe lock with IRQs disabled.
 */

sys_prot_t
sys_arch_protect(void)
{
	uint32_t flags;
	uint32_t cpu;

	X86_IRQs_DISABLE(flags);
	cpu = this_cpu()->id;

	if (prot_owner == cpu)
	{
		prot_depth++;
		return flags;
	}

	spinlock_lock(&prot_lock);
	prot_owner = cpu;
	prot_depth = 1;

	return flags;
}

void
sys_arch_unprotect(sys_prot_t pval)
{
	if (--prot_depth == 0)
	{
		prot_owner = NO_OWNER;
		spinlock_unlock(&prot_lock);
	}

	X86_IRQs_ENABLE(pval);
}

/*
 * Core locking
 */

void
sys_lock_tcpip_core(void)
{
	sys_mutex_lock(&lock_tcpip_core);
	core_lock_holder = thread_get_current();
}

void
sys_unlock_tcpip_core(void)
{
	core_lock_holder = NULL;
	sys_mutex_unlock(&lock_tcpip_core);
}

void
sys_mark_tcpip_thread(void)
{
	tcpip_thread = thread_get_current();
}

void
sys_check_core_locking(void)
{
	/* lwip_init() runs unlocked inside tcpip_init(), before the mark. */
	if (tcpip_thread == NULL)
	{
		return;
	}

	LWIP_ASSERT("Function called without core lock",
		    core_lock_holder == thread_get_current());
}
