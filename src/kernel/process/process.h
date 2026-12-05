#pragma once

#include <lib/types.h>
#include <lib/queue.h>
#include <fs/vfs.h>
#include <process/mutex.h>

#include "thread.h"

typedef enum { PROC_LIVE, PROC_ZOMBIE } proc_state;

#define PROC_NFDS	16
#define FD_NONE		0
#define FD_CONSOLE	1
#define FD_SOCKET	2

struct ksock;

struct fd
{
	uint8_t		type;
	struct ksock	*sock;		/* FD_SOCKET only, holds a reference */
};

typedef struct process {
	int		pid;
	int		ppid;
	proc_state	state;
	int		exit_status;
	uint32_t	page_directory;	/* physical, matches page_* API */
	uint32_t	entry;		/* user-mode entry point (virtual address) */
	volatile uint32_t vm_cpus;	/* bit i = CPU i has this CR3 loaded */
	mutex_t		vm_lock;	/* page_directory and its page tables */
	uint32_t	user_stack_top;
	thread_t	*thread;	/* the 1:1 kernel thread */
	struct process	*parent;
	LIST_HEAD(, process) children;
	LIST_ENTRY(process) sibling;	/* on parent's children */
	TAILQ_HEAD(, thread) waiters;	/* parents blocked in wait */
	struct fd	fds[PROC_NFDS];	/* only touched by the owning thread */
	char		cwd[PATH_MAX];	/* current working directory*/
} process_t;

struct syscall_frame;

void process_init(void);
process_t *process_get_init(void);
process_t *process_create_from_elf(const char *path);
int process_image_load(uint32_t pd, const char *path, char *const argv[],
		       const char *cwd, uint32_t *entry_out, uint32_t *esp_out);
int process_exec_elf(process_t *p, const char *path, char *const argv[]);
int process_fork(process_t *parent, struct syscall_frame *frame);
void process_exit(process_t *p, int status) __attribute__((noreturn));
int process_wait(process_t *parent, int *status);

/* File descriptors (fd.c) */
int fd_alloc(process_t *p, uint8_t type, struct ksock *sock);
struct fd *fd_get(process_t *p, int fd);
int fd_close(process_t *p, int fd);
int fd_dup(process_t *p, int oldfd, int newfd);
void fd_inherit(process_t *child, process_t *parent);
void fd_close_all(process_t *p);
