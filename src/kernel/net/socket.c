/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 *
 * BSD sockets for user processes: process fds map to refcounted lwIP sockets.
 */

#include <lwip/sockets.h>
#include <lwip/api.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include <lib/c/stdlib.h>
#include <lib/c/string.h>
#include <lib/c/stdbool.h>
#include <arch/x86/irq.h>
#include <arch/x86/spinlock.h>
#include <arch/x86/syscall.h>
#include <arch/x86/uaccess.h>
#include <process/process.h>
#include <process/thread.h>

#include "net.h"
#include "socket.h"

#define NET_CHUNK	8192	/* bounce buffer, also the max datagram size */
#define NET_OPT_MAX	64
#define NET_NAME_MAX	256
#define NET_POLL_MAX	(2 * PROC_NFDS)

struct ksock
{
	int lwip_fd;
	int refs;		/* under ref_lock */
};

static spinlock_t ref_lock = SPINLOCK_INIT;

void
ksock_ref(struct ksock *sock)
{
	uint32_t flags = spinlock_lock_irqsave(&ref_lock);

	sock->refs++;

	spinlock_unlock_irqrestore(&ref_lock, flags);
}

void
ksock_put(struct ksock *sock)
{
	uint32_t flags = spinlock_lock_irqsave(&ref_lock);

	int refs = --sock->refs;

	spinlock_unlock_irqrestore(&ref_lock, flags);

	if (refs == 0)
	{
		lwip_close(sock->lwip_fd);
		free(sock);
	}
}

static int
neg_errno(void)
{
	return errno ? -errno : -EIO;
}

/*
 * Socket calls may block for long: let IRQs (and preemption) in, as for a
 * kernel thread. The syscall stub entered with IRQs off.
 */
#define NET_IRQS_ON(flags)	do { X86_IRQs_DISABLE(flags); \
				     asm volatile("sti" ::: "memory"); } while (0)
#define NET_IRQS_RESTORE(flags)	X86_IRQs_ENABLE(flags)

/* Wrap a new lwIP socket in a process fd; closes it on failure. */
static int
install_socket(process_t *p, int lwip_fd)
{
	struct ksock *sock = malloc(sizeof(*sock));
	int fd;

	if (!sock)
	{
		lwip_close(lwip_fd);
		return -ENOMEM;
	}

	sock->lwip_fd = lwip_fd;
	sock->refs = 1;
	fd = fd_alloc(p, FD_SOCKET, sock);

	if (fd < 0)
	{
		ksock_put(sock);
		return -EMFILE;
	}

	return fd;
}

static int
lookup(process_t *p, uint32_t fd)
{
	struct fd *f = fd_get(p, (int)fd);

	if (!f || f->type != FD_SOCKET)
	{
		return -1;
	}

	return f->sock->lwip_fd;
}

static int
addr_from_user(process_t *p, uint32_t user_address, uint32_t length,
	       struct sockaddr_storage *ss)
{
	if (length == 0 || length > sizeof(*ss))
	{
		return -EINVAL;
	}

	memset(ss, 0, sizeof(*ss));

	if (copy_from_user(p->page_directory, ss, user_address, length) != 0)
	{
		return -EFAULT;
	}

	return 0;
}

/* Read the user's buffer size for an output address; 0 if none wanted. */
static int
addrlen_from_user(process_t *p, uint32_t user_address, uint32_t ulenp, uint32_t *user_length)
{
	*user_length = 0;

	if (!user_address)
	{
		return 0;
	}

	if (!ulenp || copy_user_u32(p->page_directory, ulenp, user_length) != 0)
	{
		return -EFAULT;
	}

	return 0;
}

static int
addr_to_user(process_t *p, uint32_t user_address, uint32_t ulenp, uint32_t user_length,
	     const struct sockaddr_storage *ss, socklen_t length)
{
	uint32_t n = length < user_length ? length : user_length;

	if (!user_address)
	{
		return 0;
	}

	if (n > 0 && copy_to_user(p->page_directory, user_address, ss, n) != 0)
	{
		return -EFAULT;
	}

	if (write_user_u32(p->page_directory, ulenp, length) != 0)
	{
		return -EFAULT;
	}

	return 0;
}

static ssize_t
do_send(process_t *p, int s, uint32_t user_buffer, size_t length, int flags,
	const struct sockaddr *to, socklen_t tolen)
{
	size_t total = 0;
	uint8_t *bounce;

	if (length == 0)
	{
		return 0;
	}

	if (to != NULL && length > NET_CHUNK)
	{
		return -EMSGSIZE;
	}

	bounce = malloc(length < NET_CHUNK ? length : NET_CHUNK);

	if (!bounce)
	{
		return -ENOMEM;
	}

	while (total < length)
	{
		size_t n = length - total;
		ssize_t r;

		if (n > NET_CHUNK)
		{
			n = NET_CHUNK;
		}

		if (copy_from_user(p->page_directory, bounce, user_buffer + total, n) != 0)
		{
			free(bounce);
			return total ? (ssize_t)total : -EFAULT;
		}

		r = to ? lwip_sendto(s, bounce, n, flags, to, tolen)
		       : lwip_send(s, bounce, n, flags);

		if (r < 0)
		{
			int err = neg_errno();

			free(bounce);
			return total ? (ssize_t)total : err;
		}

		total += (size_t)r;

		if ((size_t)r < n)
		{
			break;
		}
	}

	free(bounce);
	return (ssize_t)total;
}

static ssize_t
do_recv(process_t *p, int s, uint32_t user_buffer, size_t length, int flags,
	struct sockaddr *from, socklen_t *fromlen)
{
	uint8_t *bounce;
	ssize_t r;

	if (length == 0)
	{
		return 0;
	}

	if (length > NET_CHUNK)
	{
		length = NET_CHUNK;
	}

	bounce = malloc(length);

	if (!bounce)
	{
		return -ENOMEM;
	}

	r = from ? lwip_recvfrom(s, bounce, length, flags, from, fromlen)
		 : lwip_recv(s, bounce, length, flags);

	if (r < 0)
	{
		r = neg_errno();
	}
	else if (r > 0 && copy_to_user(p->page_directory, user_buffer, bounce,
				       (size_t)r) != 0)
	{
		r = -EFAULT;
	}

	free(bounce);
	return r;
}

ssize_t
ksock_read(process_t *p, struct ksock *sock, uint32_t user_buffer, size_t length)
{
	uint32_t flags;
	ssize_t r;

	NET_IRQS_ON(flags);
	errno = 0;
	r = do_recv(p, sock->lwip_fd, user_buffer, length, 0, NULL, NULL);
	NET_IRQS_RESTORE(flags);

	return r;
}

ssize_t
ksock_write(process_t *p, struct ksock *sock, uint32_t user_buffer, size_t length)
{
	uint32_t flags;
	ssize_t r;

	NET_IRQS_ON(flags);
	errno = 0;
	r = do_send(p, sock->lwip_fd, user_buffer, length, 0, NULL, 0);
	NET_IRQS_RESTORE(flags);

	return r;
}

static int
net_poll(process_t *p, uint32_t ufds, uint32_t nfds, int timeout)
{
	struct pollfd ufd[NET_POLL_MAX];
	struct pollfd kfd[NET_POLL_MAX];
	int ready = 0;
	bool any_socket = false;

	if (nfds > NET_POLL_MAX)
	{
		return -EINVAL;
	}

	if (nfds && copy_from_user(p->page_directory, ufd, ufds,
				   nfds * sizeof(struct pollfd)) != 0)
	{
		return -EFAULT;
	}

	for (uint32_t i = 0; i < nfds; i++)
	{
		int s = ufd[i].fd < 0 ? -1 : lookup(p, (uint32_t)ufd[i].fd);

		kfd[i].fd = s;
		kfd[i].events = ufd[i].events;
		kfd[i].revents = 0;
		ufd[i].revents = (ufd[i].fd >= 0 && s < 0) ? POLLNVAL : 0;

		if (s >= 0)
		{
			any_socket = true;
		}

		if (ufd[i].revents)
		{
			ready++;
		}
	}

	/* Only bad fds: report now. No fd at all: plain sleep, like poll(2). */
	if (any_socket && ready == 0)
	{
		if (lwip_poll(kfd, nfds, timeout) < 0)
		{
			return neg_errno();
		}
	}
	else if (!any_socket && ready == 0 && timeout > 0)
	{
		thread_sleep_ms((uint32_t)timeout);
	}

	for (uint32_t i = 0; i < nfds; i++)
	{
		if (kfd[i].fd >= 0)
		{
			ufd[i].revents = kfd[i].revents;

			if (ufd[i].revents)
				ready++;
		}
	}

	if (nfds && copy_to_user(p->page_directory, ufds, ufd,
				 nfds * sizeof(struct pollfd)) != 0)
	{
		return -EFAULT;
	}

	return ready;
}

static int
net_gethostbyname(process_t *p, uint32_t uname, uint32_t user_address)
{
	char name[NET_NAME_MAX]; /* Flawfinder: ignore */
	ip_addr_t addr;
	err_t err;

	if (copy_user_string(p->page_directory, uname, name, sizeof(name)) != 0)
	{
		return -EFAULT;
	}

	err = netconn_gethostbyname(name, &addr);

	if (err != ERR_OK)
	{
		return -EHOSTUNREACH;
	}

	if (write_user_u32(p->page_directory, user_address, ip4_addr_get_u32(&addr)) != 0)
	{
		return -EFAULT;
	}

	return 0;
}

static int
net_ifconfig(process_t *p, uint32_t uinfo)
{
	struct netif *nif = net_default_netif();
	struct net_ifconfig info;

	if (!nif)
	{
		return -ENETDOWN;
	}

	memset(&info, 0, sizeof(info));

	LOCK_TCPIP_CORE();

	info.ip = ip4_addr_get_u32(netif_ip4_addr(nif));
	info.netmask = ip4_addr_get_u32(netif_ip4_netmask(nif));
	info.gateway = ip4_addr_get_u32(netif_ip4_gw(nif));

	memcpy_s(info.mac, sizeof(info.mac), nif->hwaddr, sizeof(info.mac));

	info.up = netif_is_up(nif) ? 1 : 0;
	info.link_up = netif_is_link_up(nif) ? 1 : 0;

	UNLOCK_TCPIP_CORE();

	if (copy_to_user(p->page_directory, uinfo, &info, sizeof(info)) != 0)
	{
		return -EFAULT;
	}

	return 0;
}

static int
net_dispatch(process_t *p, uint32_t op, const uint32_t *a)
{
	struct sockaddr_storage ss;
	socklen_t sslen = sizeof(ss);
	uint32_t user_length;
	int s = -1;
	int r;

	/* Every op but these takes a socket fd as a[0]. */
	if (op != NET_SOCKET && op != NET_POLL && op != NET_GETHOSTBYNAME
	    && op != NET_IFCONFIG)
	{
		s = lookup(p, a[0]);

		if (s < 0)
		{
			return -EBADF;
		}
	}

	switch (op)
	{
		case NET_SOCKET:
			s = lwip_socket((int)a[0], (int)a[1], (int)a[2]);
			return s < 0 ? neg_errno() : install_socket(p, s);

		case NET_BIND:
		case NET_CONNECT:
			r = addr_from_user(p, a[1], a[2], &ss);

			if (r < 0)
			{
				return r;
			}

			r = (op == NET_BIND)
				? lwip_bind(s, (struct sockaddr *)&ss, a[2])
				: lwip_connect(s, (struct sockaddr *)&ss, a[2]);
			return r < 0 ? neg_errno() : 0;

		case NET_LISTEN:
			return lwip_listen(s, (int)a[1]) < 0 ? neg_errno() : 0;

		case NET_ACCEPT:
			r = addrlen_from_user(p, a[1], a[2], &user_length);

			if (r < 0)
			{
				return r;
			}

			r = lwip_accept(s, (struct sockaddr *)&ss, &sslen);

			if (r < 0)
			{
				return neg_errno();
			}

			r = install_socket(p, r);

			if (r >= 0 && addr_to_user(p, a[1], a[2], user_length, &ss, sslen) != 0)
			{
				fd_close(p, r);
				return -EFAULT;
			}
			return r;

		case NET_SEND:
			return do_send(p, s, a[1], a[2], (int)a[3], NULL, 0);

		case NET_RECV:
			return do_recv(p, s, a[1], a[2], (int)a[3], NULL, NULL);

		case NET_SENDTO:
			if (!a[4])
			{
				return do_send(p, s, a[1], a[2], (int)a[3], NULL, 0);
			}

			r = addr_from_user(p, a[4], a[5], &ss);

			if (r < 0)
			{
				return r;
			}

			return do_send(p, s, a[1], a[2], (int)a[3],
				       (struct sockaddr *)&ss, a[5]);

		case NET_RECVFROM:
			r = addrlen_from_user(p, a[4], a[5], &user_length);

			if (r < 0)
			{
				return r;
			}

			r = do_recv(p, s, a[1], a[2], (int)a[3],
				    (struct sockaddr *)&ss, &sslen);

			if (r >= 0 && addr_to_user(p, a[4], a[5], user_length, &ss, sslen) != 0)
			{
				return -EFAULT;
			}

			return r;

		case NET_SHUTDOWN:
			return lwip_shutdown(s, (int)a[1]) < 0 ? neg_errno() : 0;

		case NET_SETSOCKOPT:
		{
			uint8_t opt[NET_OPT_MAX];

			if (a[4] == 0 || a[4] > sizeof(opt))
			{
				return -EINVAL;
			}

			if (copy_from_user(p->page_directory, opt, a[3], a[4]) != 0)
			{
				return -EFAULT;
			}

			r = lwip_setsockopt(s, (int)a[1], (int)a[2], opt, a[4]);
			return r < 0 ? neg_errno() : 0;
		}

		case NET_GETSOCKOPT:
		{
			uint8_t opt[NET_OPT_MAX];
			socklen_t optlen;

			if (copy_user_u32(p->page_directory, a[4], &user_length) != 0)
			{
				return -EFAULT;
			}

			optlen = user_length < sizeof(opt) ? user_length : sizeof(opt);
			memset(opt, 0, sizeof(opt));

			if (lwip_getsockopt(s, (int)a[1], (int)a[2], opt, &optlen) < 0)
			{
				return neg_errno();
			}

			if ((optlen && copy_to_user(p->page_directory, a[3], opt, optlen) != 0)
			    || write_user_u32(p->page_directory, a[4], optlen) != 0)
			{
				return -EFAULT;
			}

			return 0;
		}

		case NET_GETSOCKNAME:
		case NET_GETPEERNAME:
			r = addrlen_from_user(p, a[1], a[2], &user_length);

			if (r < 0)
			{
				return r;
			}

			r = (op == NET_GETSOCKNAME)
				? lwip_getsockname(s, (struct sockaddr *)&ss, &sslen)
				: lwip_getpeername(s, (struct sockaddr *)&ss, &sslen);

			if (r < 0)
			{
				return neg_errno();
			}

			return addr_to_user(p, a[1], a[2], user_length, &ss, sslen);

		case NET_POLL:
			return net_poll(p, a[0], a[1], (int)a[2]);

		case NET_GETHOSTBYNAME:
			return net_gethostbyname(p, a[0], a[1]);

		case NET_IFCONFIG:
			return net_ifconfig(p, a[0]);

		case NET_FCNTL:
			r = lwip_fcntl(s, (int)a[1], (int)a[2]);
			return r < 0 ? neg_errno() : r;

		default:
			return -ENOSYS;
	}
}

uint32_t
sys_net(struct syscall_frame *frame)
{
	process_t *p = thread_get_current()->process;
	uint32_t args[NET_MAX_ARGS];
	uint32_t flags;
	int r;

	if (!p)
	{
		return (uint32_t)-EINVAL;
	}

	if (copy_from_user(p->page_directory, args, frame->ecx, sizeof(args)) != 0)
	{
		return (uint32_t)-EFAULT;
	}

	NET_IRQS_ON(flags);
	errno = 0;
	r = net_dispatch(p, frame->ebx, args);
	NET_IRQS_RESTORE(flags);

	return (uint32_t)r;
}
