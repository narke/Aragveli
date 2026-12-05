/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <lib/c/string.h>
#include <net/socket.h>

#include "process.h"

/* Lowest free descriptor, which takes over the caller's reference on sock. */
int
fd_alloc(process_t *p, uint8_t type, struct ksock *sock)
{
	for (int fd = 0; fd < PROC_NFDS; fd++)
	{
		if (p->fds[fd].type == FD_NONE)
		{
			p->fds[fd].type = type;
			p->fds[fd].sock = sock;
			return fd;
		}
	}

	return -1;
}

struct fd *
fd_get(process_t *p, int fd)
{
	if (!p || fd < 0 || fd >= PROC_NFDS || p->fds[fd].type == FD_NONE)
	{
		return NULL;
	}

	return &p->fds[fd];
}

int
fd_close(process_t *p, int fd)
{
	struct fd *f = fd_get(p, fd);
	struct ksock *sock;

	if (!f)
	{
		return -1;
	}

	sock = (f->type == FD_SOCKET) ? f->sock : NULL;
	f->type = FD_NONE;
	f->sock = NULL;

	if (sock)
	{
		ksock_put(sock);
	}

	return 0;
}

/*
 * Make newfd (or the lowest free slot if newfd < 0) refer to oldfd's file.
 * Returns the new fd, -1 if oldfd/newfd is invalid, -2 if the table is full.
 */
int
fd_dup(process_t *p, int oldfd, int newfd)
{
	struct fd *f = fd_get(p, oldfd);
	struct fd copy;

	if (!f || newfd >= PROC_NFDS)
	{
		return -1;
	}

	if (newfd == oldfd)
	{
		return newfd;
	}

	copy = *f;

	if (copy.type == FD_SOCKET)
	{
		ksock_ref(copy.sock);
	}

	if (newfd < 0)
	{
		newfd = fd_alloc(p, copy.type, copy.sock);

		if (newfd < 0 && copy.type == FD_SOCKET)
		{
			ksock_put(copy.sock);
		}

		return newfd < 0 ? -2 : newfd;
	}

	fd_close(p, newfd);
	p->fds[newfd] = copy;

	return newfd;
}

void
fd_inherit(process_t *child, process_t *parent)
{
	memcpy_s(child->fds, sizeof(child->fds), parent->fds, sizeof(parent->fds));

	for (int fd = 0; fd < PROC_NFDS; fd++)
	{
		if (child->fds[fd].type == FD_SOCKET)
		{
			ksock_ref(child->fds[fd].sock);
		}
	}
}

void
fd_close_all(process_t *p)
{
	for (int fd = 0; fd < PROC_NFDS; fd++)
	{
		fd_close(p, fd);
	}
}
