#pragma once

#include <lib/types.h>

struct semaphore;
struct thread;
struct sys_mbox;

typedef struct
{
	struct semaphore *sem;
} sys_sem_t;

typedef struct
{
	void *mtx;	/* mutex_t, opaque to keep kernel headers out of lwIP */
} sys_mutex_t;

typedef struct sys_mbox *sys_mbox_t;
typedef struct thread *sys_thread_t;
typedef uint32_t sys_prot_t;

#define sys_sem_valid(s)		((s)->sem != NULL)
#define sys_sem_set_invalid(s)		((s)->sem = NULL)
#define sys_mutex_valid(m)		((m)->mtx != NULL)
#define sys_mutex_set_invalid(m)	((m)->mtx = NULL)
#define sys_mbox_valid(m)		(*(m) != NULL)
#define sys_mbox_set_invalid(m)		(*(m) = NULL)

void thread_sleep_ms(uint32_t msec);
#define sys_msleep(ms)			thread_sleep_ms(ms)
