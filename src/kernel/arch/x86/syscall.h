/*
 * Copyright (c) 2018, 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#pragma once

#include <lib/types.h>

// System call numbers (passed in eax).
#define SYS_EXIT	0
#define SYS_WRITE	1
#define SYS_WAIT	2
#define SYS_EXEC	3
#define SYS_READ	4
#define SYS_FORK	5
#define SYS_FS		6
#define SYS_HALT	7
#define SYS_REBOOT	8
#define SYS_PCI		9
#define SYS_NET		10	/* opcodes in net/socket.h */
#define SYS_CLOSE	11
#define SYS_POLL	12	/* fds, nfds, timeout_ms */
#define SYS_DUP		13	/* oldfd, newfd (-1: lowest free) */
#define SYS_IOCTL	14	/* fd, cmd, argp */

// SYS_FS opcodes (ebx)
#define FS_LS		0
#define FS_PWD		1
#define FS_CD		2
#define FS_MKDIR	3
#define FS_TOUCH	4
#define FS_RM		5
#define FS_RMDIR	6
#define FS_CAT		7
#define FS_FILE		8
#define FS_MV		9
#define FS_CP		10

// SYS_PCI opcodes (ebx)
#define PCI_LIST	0

/**
 * Register state as saved by syscall_stub (see syscall-entry.asm).
 *
 * The layout matches the push order of the stub: pusha followed by the
 * data segment registers, then the interrupt frame pushed by the CPU.
 */
struct syscall_frame
{
	uint32_t gs, fs, es, ds;
	uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
	uint32_t eip, cs, eflags, user_esp, ss;
} __attribute__((packed));

// Install the int 0x80 gate (callable from ring 3).
void system_calls_setup(void);

// C-level system call dispatcher, called by syscall_stub.
void syscall_dispatch(struct syscall_frame *frame);

// Child resume after fork: load frame as stack and iret to user (noreturn).
void syscall_fork_return(struct syscall_frame *frame) __attribute__((noreturn));
