/*
 * Copyright (c) 2018, 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <lwip/sockets.h>
#include <lib/c/stdio.h>
#include <lib/c/string.h>
#include <lib/status.h>
#include <fs/vfs.h>
#include <memory/frame.h>
#include <process/process.h>
#include <process/thread.h>
#include <process/poll.h>
#include <drivers/vbe.h>
#include <drivers/pci.h>
#include <drivers/ps2_keyboard.h>
#include <fs/commands.h>
#include <net/socket.h>
#include "idt.h"
#include "irq.h"
#include "paging.h"
#include "acpi.h"
#include "uaccess.h"
#include "syscall.h"

#define SYSCALL_INTERRUPT 0x80

#define EXEC_PATH_MAX	256
#define EXEC_ARG_MAX	32
#define EXEC_ARG_LEN	256
#define WRITE_MAX	4096
#define READ_MAX	256
#define FS_PATH_MAX	256

// A system call handler receives the saved user frame and returns a value
// that is written back into the user's eax.
typedef uint32_t (*syscall_t)(struct syscall_frame *frame);

static uint32_t
sys_exit(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;

	process_exit(p, (int)frame->ebx);
	return 0;	/* not reached */
}

static uint32_t
sys_write(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	int fd = (int)frame->ebx;
	uint32_t buffer = frame->ecx;
	uint32_t lengh = frame->edx;
	char chunk[256]; /* Flawfinder: ignore */
	uint32_t done;
	struct fd *f;

	if (!p)
		return (uint32_t)-1;

	f = fd_get(p, fd);
	if (!f)
		return (uint32_t)-1;

	if (f->type == FD_SOCKET)
		return (uint32_t)ksock_write(p, f->sock, buffer, lengh);

	if (lengh == 0)
		return 0;

	if (!buffer || lengh > WRITE_MAX)
		return (uint32_t)-1;

	for (done = 0; done < lengh; )
	{
		uint32_t n = lengh - done < sizeof(chunk) ? lengh - done : sizeof(chunk);

		if (copy_from_user(p->page_directory, chunk, buffer + done, n) != 0)
		{
			return done ? done : (uint32_t)-1;
		}

		vbe_console_write(chunk, n);
		done += n;
	}

	return lengh;
}

static uint32_t
sys_read(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	int fd = (int)frame->ebx;
	uint32_t buffer = frame->ecx;
	uint32_t lengh = frame->edx;
	uint8_t kbuffer[READ_MAX];
	size_t n;
	struct fd *f;

	if (!p)
	{
		return (uint32_t)-1;
	}

	f = fd_get(p, fd);
	if (!f)
	{
		return (uint32_t)-1;
	}

	if (f->type == FD_SOCKET)
	{
		return (uint32_t)ksock_read(p, f->sock, buffer, lengh);
	}

	if (lengh == 0)
	{
		return 0;
	}

	if (!buffer)
	{
		return (uint32_t)-1;
	}

	/* Short reads are fine: return what was typed, as a terminal does. */
	n = keyboard_read(kbuffer, lengh < sizeof(kbuffer) ? lengh : sizeof(kbuffer));

	if (copy_to_user(p->page_directory, buffer, kbuffer, n) != 0)
	{
		return (uint32_t)-1;
	}

	return (uint32_t)n;
}

static uint32_t
sys_close(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	uint32_t flags;
	int ret;

	if (!p)
	{
		return (uint32_t)-1;
	}

	/* Closing the last socket reference may block in lwip_close(). */
	X86_IRQs_DISABLE(flags);
	asm volatile("sti" ::: "memory");
	ret = fd_close(p, (int)frame->ebx);
	X86_IRQs_ENABLE(flags);

	return (uint32_t)ret;
}

static uint32_t
sys_dup(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	uint32_t flags;
	int ret;

	if (!p)
	{
		return (uint32_t)-EINVAL;
	}

	/* Replacing newfd may drop the last socket reference, which blocks. */
	X86_IRQs_DISABLE(flags);
	asm volatile("sti" ::: "memory");
	ret = fd_dup(p, (int)frame->ebx, (int)frame->ecx);
	X86_IRQs_ENABLE(flags);

	if (ret == -1)
	{
		return (uint32_t)-EBADF;
	}

	if (ret == -2)
	{
		return (uint32_t)-EMFILE;
	}

	return (uint32_t)ret;
}

static uint32_t
sys_ioctl(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	uint32_t cmd = frame->ecx;
	uint32_t argp = frame->edx;
	struct fd *f = fd_get(p, (int)frame->ebx);

	if (!f)
	{
		return (uint32_t)-EBADF;
	}

	if (f->type == FD_SOCKET)
	{
		return (uint32_t)ksock_ioctl(p, f->sock, cmd, argp);
	}

	if (cmd != (uint32_t)FIONREAD)
	{
		return (uint32_t)-ENOTTY;
	}

	if (write_user_u32(p->page_directory, argp,
			   (uint32_t)keyboard_available()) != 0)
	{
		return (uint32_t)-EFAULT;
	}

	return 0;
}

static uint32_t
sys_wait(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	int status = 0;
	int pid;

	if (!p)
	{
		return (uint32_t)-1;
	}

	pid = process_wait(p, &status);

	if (pid >= 0 && frame->ebx != 0
	    && write_user_u32(p->page_directory, frame->ebx,
			      (uint32_t)status) != 0)
	{
		return (uint32_t)-1;
	}

	return (uint32_t)pid;
}

static uint32_t
sys_exec(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	uint32_t pd;
	/* Filled only via copy_user_string(..., sizeof/EXEC_ARG_LEN). */
	char path[EXEC_PATH_MAX]; /* Flawfinder: ignore */
	char arg_storage[EXEC_ARG_MAX][EXEC_ARG_LEN]; /* Flawfinder: ignore */
	char *argv[EXEC_ARG_MAX + 1]; /* Flawfinder: ignore */
	int argc = 0;
	uint32_t uargv;
	uint32_t uarg;
	int ret;

	if (!p || !p->page_directory)
		return (uint32_t)-1;

	pd = p->page_directory;

	if (copy_user_string(pd, frame->ebx, path, sizeof(path)) != 0)
		return (uint32_t)-1;

	uargv = frame->ecx;
	if (!uargv)
		return (uint32_t)-1;

	for (argc = 0; argc < EXEC_ARG_MAX; argc++)
	{
		if (copy_user_u32(pd, uargv + (uint32_t)argc * sizeof(uint32_t),
				  &uarg) != 0)
			return (uint32_t)-1;

		if (uarg == 0)
			break;

		if (copy_user_string(pd, uarg, arg_storage[argc], EXEC_ARG_LEN) != 0)
			return (uint32_t)-1;

		argv[argc] = arg_storage[argc];
	}

	if (argc == EXEC_ARG_MAX)
	{
		/* Require a NULL terminator within the limit. */
		if (copy_user_u32(pd, uargv + (uint32_t)argc * sizeof(uint32_t),
				  &uarg) != 0 || uarg != 0)
			return (uint32_t)-1;
	}

	argv[argc] = NULL;

	ret = process_exec_elf(p, path, argv);
	if (ret != 0)
		return (uint32_t)-1;	/* not reached on post-clear failure */

	frame->eip = p->entry;
	frame->user_esp = p->user_stack_top;
	return 0;
}

static uint32_t
sys_fork(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;

	if (!p)
		return (uint32_t)-1;

	return (uint32_t)process_fork(p, frame);
}

typedef int (*fs_op_fn)(process_t *p, const char *a1, const char *a2);

static int
op_ls(process_t *p, const char *a1, const char *a2)
{
	(void)a2;
	return cmd_ls(p->cwd, a1);
}

static int
op_pwd(process_t *p, const char *a1, const char *a2)
{
	(void)a1;
	(void)a2;
	return cmd_pwd(p->cwd);
}

static int
op_cd(process_t *p, const char *a1, const char *a2)
{
	(void)a2;
	return cmd_cd(p->cwd, sizeof(p->cwd), a1);
}

static int
op_mkdir(process_t *p, const char *a1, const char *a2)
{
	(void)a2;
	return cmd_mkdir(p->cwd, a1);
}

static int
op_touch(process_t *p, const char *a1, const char *a2)
{
	(void)a2;
	return cmd_touch(p->cwd, a1);
}

static int
op_rm(process_t *p, const char *a1, const char *a2)
{
	(void)a2;
	return cmd_rm(p->cwd, a1);
}

static int
op_rmdir(process_t *p, const char *a1, const char *a2)
{
	(void)a2;
	return cmd_rmdir(p->cwd, a1);
}

static int
op_cat(process_t *p, const char *a1, const char *a2)
{
	(void)a2;
	return cmd_cat(p->cwd, a1);
}

static int
op_file(process_t *p, const char *a1, const char *a2)
{
	(void)a2;
	return cmd_file(p->cwd, a1);
}

static int
op_mv(process_t *p, const char *a1, const char *a2)
{
	return cmd_mv(p->cwd, a1, a2);
}

static int
op_cp(process_t *p, const char *a1, const char *a2)
{
	return cmd_cp(p->cwd, a1, a2);
}

static const struct {
	uint32_t op;
	int nargs;
	fs_op_fn fn;
} fs_ops[] = {
	{ FS_LS,    0, op_ls },	/* 0 args required; optional path in a1 */
	{ FS_PWD,   0, op_pwd },
	{ FS_CD,    1, op_cd },
	{ FS_MKDIR, 1, op_mkdir },
	{ FS_TOUCH, 1, op_touch },
	{ FS_RM,    1, op_rm },
	{ FS_RMDIR, 1, op_rmdir },
	{ FS_CAT,   1, op_cat },
	{ FS_FILE,  1, op_file },
	{ FS_MV,    2, op_mv },
	{ FS_CP,    2, op_cp },
};

static uint32_t
sys_fs(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	uint32_t op = frame->ebx;
	uint32_t uarg1 = frame->ecx;
	uint32_t uarg2 = frame->edx;
	/* Filled only via copy_user_string(..., sizeof(pathN)). */
	char path1[FS_PATH_MAX]; /* Flawfinder: ignore */
	char path2[FS_PATH_MAX]; /* Flawfinder: ignore */
	const char *a1 = NULL;
	const char *a2 = NULL;
	unsigned int i;

	if (!p)
	{
		return (uint32_t)-1;
	}

	if (uarg1)
	{
		if (copy_user_string(p->page_directory, uarg1, path1,
				    sizeof(path1)) != 0)
		{
			return (uint32_t)-1;
		}

		a1 = path1;
	}

	if (uarg2)
	{
		if (copy_user_string(p->page_directory, uarg2, path2,
				    sizeof(path2)) != 0)
		{
			return (uint32_t)-1;
		}

		a2 = path2;
	}

	for (i = 0; i < sizeof(fs_ops) / sizeof(fs_ops[0]); i++)
	{
		if (fs_ops[i].op != op)
			continue;

		if (fs_ops[i].nargs >= 1 && !a1)
			return (uint32_t)-1;
		if (fs_ops[i].nargs >= 2 && !a2)
			return (uint32_t)-1;

		return (uint32_t)fs_ops[i].fn(p, a1, a2);
	}

	return (uint32_t)-1;
}

static uint32_t
sys_halt(struct syscall_frame *frame)
{
	(void)frame;
	AcpiPowerOff();
	return 0;
}

static uint32_t
sys_reboot(struct syscall_frame *frame)
{
	(void)frame;
	AcpiReboot();
	return 0;
}

static uint32_t
sys_pci(struct syscall_frame *frame)
{
	uint32_t op 		= frame->ebx;
	uint32_t user_buffer	= frame->ecx;
	uint32_t capacity	= frame->edx;
	pci_device_t devices[16];
	uint8_t count = 0;
	process_t *currrent_process = thread_get_current()->process;

	if (op != PCI_LIST)
	{
		return (uint32_t)-1;
	}

	if (!currrent_process || !user_buffer || capacity == 0)
	{
		return (uint32_t)-1;
	}

	pci_devices_copy(devices, &count);

	if (count > capacity)
	{
		count = (uint8_t)capacity;
	}

	if (count == 0)
	{
		return 0;
	}

	if (copy_to_user(currrent_process->page_directory,
		user_buffer,
		devices,
		count * sizeof(pci_device_t)) != 0)
	{
		return (uint32_t)-1;
	}

	return count;
}

static syscall_t syscall_table[] = {
	[SYS_EXIT]   = sys_exit,
	[SYS_WRITE]  = sys_write,
	[SYS_WAIT]   = sys_wait,
	[SYS_EXEC]   = sys_exec,
	[SYS_READ]   = sys_read,
	[SYS_FORK]   = sys_fork,
	[SYS_FS]     = sys_fs,
	[SYS_HALT]   = sys_halt,
	[SYS_REBOOT] = sys_reboot,
	[SYS_PCI]    = sys_pci,
	[SYS_NET]    = sys_net,
	[SYS_CLOSE]  = sys_close,
	[SYS_POLL]   = sys_poll,
	[SYS_DUP]    = sys_dup,
	[SYS_IOCTL]  = sys_ioctl,
};

#define SYSCALL_COUNT (sizeof(syscall_table) / sizeof(syscall_table[0]))

void
syscall_dispatch(struct syscall_frame *frame)
{
	uint32_t number = frame->eax;

	if (number < SYSCALL_COUNT && syscall_table[number] != NULL)
	{
		frame->eax = syscall_table[number](frame);
	}
	else
	{
		kprintf("Unknown syscall: %d\n", (int)number);
		frame->eax = (uint32_t)-1;
	}
}

void
system_calls_setup(void)
{
	extern void syscall_stub(void);

	// DPL 3 so ring 3 code is allowed to trigger the gate.
	status_t ret = x86_idt_set_handler(SYSCALL_INTERRUPT,
			(uint32_t)syscall_stub, 3);

	if (ret != KERNEL_OK)
	{
		kprintf("Syscall idt error\n");
	}
}
