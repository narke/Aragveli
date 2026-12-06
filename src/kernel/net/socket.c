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
#include <lwip/priv/sockets_priv.h>
#include <lwip/stats.h>
#include <drivers/rtl8139.h>
#include <net/port/rtl8139_netif.h>
#include <lib/c/stdlib.h>
#include <lib/c/string.h>
#include <lib/c/stdbool.h>
#include <arch/x86/irq.h>
#include <arch/x86/spinlock.h>
#include <arch/x86/syscall.h>
#include <arch/x86/uaccess.h>
#include <process/poll.h>
#include <process/process.h>
#include <process/thread.h>

#include "net.h"
#include "socket.h"

#define NET_CHUNK	8192	/* stream bounce buffer */
#define NET_DGRAM_MAX	65507	/* largest UDP payload over IPv4 */
#define NET_DGRAM_BUF	65535	/* largest datagram lwIP can deliver */
#define NET_IOV_MAX	16
#define NET_OPT_MAX	64
#define NET_NAME_MAX	256

struct ksock
{
	int lwip_fd;
	int type;		/* SOCK_STREAM, SOCK_DGRAM or SOCK_RAW */
	int refs;		/* under ref_lock */
};

/* struct iovec and struct msghdr as laid out by 32-bit userland. */
struct uiovec
{
	uint32_t base;
	uint32_t len;
};

struct umsghdr
{
	uint32_t name;
	uint32_t namelen;
	uint32_t iov;
	int32_t  iovlen;
	uint32_t control;
	uint32_t controllen;
	int32_t  flags;
};

struct iov_cursor
{
	const struct uiovec *iov;
	int count;
	int index;
	uint32_t offset;
};

static spinlock_t ref_lock = SPINLOCK_INIT;
static netconn_callback lwip_event_callback;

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

static void
ksock_event(struct netconn *conn, enum netconn_evt evt, u16_t len)
{
	lwip_event_callback(conn, evt, len);
	poll_wake_all();
}

/*
 * Chain lwIP's socket event callback so poll() sleepers wake up. Accepted
 * connections inherit the listener's callback, so they come pre-hooked.
 */
static void
hook_events(int lwip_fd)
{
	struct lwip_sock *ls;

	LOCK_TCPIP_CORE();

	ls = lwip_socket_dbg_get_socket(lwip_fd);

	if (ls && ls->conn && ls->conn->callback != ksock_event)
	{
		lwip_event_callback = ls->conn->callback;
		/* Readers outside the core lock must see the saved callback first. */
		asm volatile("" ::: "memory");
		ls->conn->callback = ksock_event;
	}

	UNLOCK_TCPIP_CORE();
}

/* Wrap a new lwIP socket in a process fd; closes it on failure. */
static int
install_socket(process_t *p, int lwip_fd, int type)
{
	struct ksock *sock = malloc(sizeof(*sock));
	int fd;

	if (!sock)
	{
		lwip_close(lwip_fd);
		return -ENOMEM;
	}

	hook_events(lwip_fd);

	sock->lwip_fd = lwip_fd;
	sock->type = type;
	sock->refs = 1;
	fd = fd_alloc(p, FD_SOCKET, sock);

	if (fd < 0)
	{
		ksock_put(sock);
		return -EMFILE;
	}

	return fd;
}

static struct ksock *
lookup(process_t *p, uint32_t fd)
{
	struct fd *f = fd_get(p, (int)fd);

	if (!f || f->type != FD_SOCKET)
	{
		return NULL;
	}

	return f->sock;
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

static int
iov_total(const struct uiovec *iov, int count, size_t *total)
{
	*total = 0;

	for (int i = 0; i < count; i++)
	{
		if (iov[i].len > 0x7fffffffU - *total)
		{
			return -EINVAL;
		}

		*total += iov[i].len;
	}

	return 0;
}

/* Copy n bytes between buffer and the user iovecs, advancing the cursor. */
static int
iov_copy(process_t *p, struct iov_cursor *c, uint8_t *buffer, size_t n, bool to_user)
{
	while (n > 0)
	{
		const struct uiovec *v;
		size_t chunk;
		int r;

		if (c->index >= c->count)
		{
			return -EFAULT;
		}

		v = &c->iov[c->index];

		if (c->offset == v->len)
		{
			c->index++;
			c->offset = 0;
			continue;
		}

		chunk = v->len - c->offset;

		if (chunk > n)
		{
			chunk = n;
		}

		r = to_user
			? copy_to_user(p->page_directory, v->base + c->offset, buffer, chunk)
			: copy_from_user(p->page_directory, buffer, v->base + c->offset, chunk);

		if (r != 0)
		{
			return -EFAULT;
		}

		c->offset += chunk;
		buffer += chunk;
		n -= chunk;
	}

	return 0;
}

static ssize_t
do_send(process_t *p, struct ksock *sock, const struct uiovec *iov, int count,
	int flags, const struct sockaddr *to, socklen_t tolen)
{
	struct iov_cursor cursor = { iov, count, 0, 0 };
	bool dgram = sock->type != SOCK_STREAM;
	size_t length;
	size_t total = 0;
	size_t cap;
	uint8_t *bounce;
	int r = iov_total(iov, count, &length);

	if (r < 0)
	{
		return r;
	}

	if (length == 0)
	{
		return 0;
	}

	if (dgram && length > NET_DGRAM_MAX)
	{
		return -EMSGSIZE;
	}

	/* A datagram has to leave in one call, so it is bounced whole. */
	cap = (dgram || length < NET_CHUNK) ? length : NET_CHUNK;
	bounce = malloc(cap);

	if (!bounce)
	{
		return -ENOMEM;
	}

	while (total < length)
	{
		size_t n = length - total;
		ssize_t sent;

		if (n > cap)
		{
			n = cap;
		}

		if (iov_copy(p, &cursor, bounce, n, false) != 0)
		{
			free(bounce);
			return total ? (ssize_t)total : -EFAULT;
		}

		sent = to ? lwip_sendto(sock->lwip_fd, bounce, n, flags, to, tolen)
			  : lwip_send(sock->lwip_fd, bounce, n, flags);

		if (sent < 0)
		{
			int err = neg_errno();

			free(bounce);
			return total ? (ssize_t)total : err;
		}

		total += (size_t)sent;

		if ((size_t)sent < n)
		{
			break;
		}
	}

	free(bounce);
	return (ssize_t)total;
}

/* msg_flags non-NULL: go through recvmsg so truncation gets reported. */
static ssize_t
do_recv(process_t *p, struct ksock *sock, const struct uiovec *iov, int count,
	int flags, struct sockaddr *from, socklen_t *fromlen, int *msg_flags)
{
	struct iov_cursor cursor = { iov, count, 0, 0 };
	size_t cap = (sock->type != SOCK_STREAM) ? NET_DGRAM_BUF : NET_CHUNK;
	size_t length;
	uint8_t *bounce;
	ssize_t r = iov_total(iov, count, &length);

	if (r < 0)
	{
		return r;
	}

	if (length == 0)
	{
		return 0;
	}

	if (length > cap)
	{
		length = cap;
	}

	bounce = malloc(length);

	if (!bounce)
	{
		return -ENOMEM;
	}

	if (msg_flags)
	{
		struct iovec kiov = { bounce, length };
		struct msghdr km = {
			.msg_name	= from,
			.msg_namelen	= from ? *fromlen : 0,
			.msg_iov	= &kiov,
			.msg_iovlen	= 1,
		};

		r = lwip_recvmsg(sock->lwip_fd, &km, flags);

		if (r >= 0)
		{
			/* lwIP reports the full datagram length; we copied less. */
			if ((size_t)r > length)
			{
				r = (ssize_t)length;
			}

			*msg_flags = km.msg_flags;

			if (from)
			{
				*fromlen = km.msg_namelen;
			}
		}
	}
	else
	{
		r = from ? lwip_recvfrom(sock->lwip_fd, bounce, length, flags, from, fromlen)
			 : lwip_recv(sock->lwip_fd, bounce, length, flags);
	}

	if (r < 0)
	{
		r = neg_errno();
	}
	else if (r > 0 && iov_copy(p, &cursor, bounce, (size_t)r, true) != 0)
	{
		r = -EFAULT;
	}

	free(bounce);
	return r;
}

ssize_t
ksock_read(process_t *p, struct ksock *sock, uint32_t user_buffer, size_t length)
{
	struct uiovec iov = { user_buffer, length };
	uint32_t flags;
	ssize_t r;

	NET_IRQS_ON(flags);
	errno = 0;
	r = do_recv(p, sock, &iov, 1, 0, NULL, NULL, NULL);
	NET_IRQS_RESTORE(flags);

	return r;
}

ssize_t
ksock_write(process_t *p, struct ksock *sock, uint32_t user_buffer, size_t length)
{
	struct uiovec iov = { user_buffer, length };
	uint32_t flags;
	ssize_t r;

	NET_IRQS_ON(flags);
	errno = 0;
	r = do_send(p, sock, &iov, 1, 0, NULL, 0);
	NET_IRQS_RESTORE(flags);

	return r;
}

int
ksock_poll_scan(struct ksock *const *socks, struct pollfd *fds, uint32_t n)
{
	int r;

	for (uint32_t i = 0; i < n; i++)
	{
		fds[i].fd = socks[i]->lwip_fd;
		fds[i].revents = 0;
	}

	errno = 0;
	r = lwip_poll(fds, n, 0);

	return r < 0 ? neg_errno() : r;
}

int
ksock_ioctl(process_t *p, struct ksock *sock, uint32_t cmd, uint32_t argp)
{
	int value = 0;
	uint32_t flags;
	int r;

	if (cmd != (uint32_t)FIONREAD && cmd != (uint32_t)FIONBIO)
	{
		return -ENOTTY;
	}

	if (cmd == (uint32_t)FIONBIO
	    && copy_user_u32(p->page_directory, argp, (uint32_t *)&value) != 0)
	{
		return -EFAULT;
	}

	NET_IRQS_ON(flags);
	errno = 0;
	r = lwip_ioctl(sock->lwip_fd, (long)cmd, &value) < 0 ? neg_errno() : 0;
	NET_IRQS_RESTORE(flags);

	if (r == 0 && cmd == (uint32_t)FIONREAD
	    && write_user_u32(p->page_directory, argp, (uint32_t)value) != 0)
	{
		return -EFAULT;
	}

	return r;
}

static int
msg_from_user(process_t *p, uint32_t umsg, struct umsghdr *m, struct uiovec *iov)
{
	if (copy_from_user(p->page_directory, m, umsg, sizeof(*m)) != 0)
	{
		return -EFAULT;
	}

	if (m->iovlen < 0 || m->iovlen > NET_IOV_MAX)
	{
		return -EMSGSIZE;
	}

	if (m->iovlen && copy_from_user(p->page_directory, iov, m->iov,
					(size_t)m->iovlen * sizeof(*iov)) != 0)
	{
		return -EFAULT;
	}

	return 0;
}

static int
net_sendmsg(process_t *p, struct ksock *sock, uint32_t umsg, int flags)
{
	struct uiovec iov[NET_IOV_MAX];
	struct sockaddr_storage ss;
	struct umsghdr m;
	int r = msg_from_user(p, umsg, &m, iov);

	if (r < 0)
	{
		return r;
	}

	/* Ancillary data is not supported; msg_control is ignored. */
	if (!m.name)
	{
		return do_send(p, sock, iov, m.iovlen, flags, NULL, 0);
	}

	r = addr_from_user(p, m.name, m.namelen, &ss);

	if (r < 0)
	{
		return r;
	}

	return do_send(p, sock, iov, m.iovlen, flags,
		       (struct sockaddr *)&ss, m.namelen);
}

static int
net_recvmsg(process_t *p, struct ksock *sock, uint32_t umsg, int flags)
{
	struct uiovec iov[NET_IOV_MAX];
	struct sockaddr_storage ss;
	socklen_t sslen = sizeof(ss);
	struct umsghdr m;
	int msg_flags = 0;
	bool want_name;
	int r = msg_from_user(p, umsg, &m, iov);

	if (r < 0)
	{
		return r;
	}

	/* A stream's peer is fixed; recvmsg() leaves msg_name alone for it. */
	want_name = m.name && sock->type != SOCK_STREAM;
	memset(&ss, 0, sizeof(ss));

	r = do_recv(p, sock, iov, m.iovlen, flags,
		    want_name ? (struct sockaddr *)&ss : NULL,
		    want_name ? &sslen : NULL, &msg_flags);

	if (r < 0)
	{
		return r;
	}

	if (want_name)
	{
		uint32_t n = sslen < m.namelen ? sslen : m.namelen;

		if (n && copy_to_user(p->page_directory, m.name, &ss, n) != 0)
		{
			return -EFAULT;
		}

		m.namelen = sslen;
	}
	else
	{
		m.namelen = 0;
	}

	m.controllen = 0;
	m.flags = msg_flags;

	if (copy_to_user(p->page_directory, umsg, &m, sizeof(m)) != 0)
	{
		return -EFAULT;
	}

	return r;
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

/* Cards are named after their probe order; lwIP's num is shared with lo. */
static void
ifconfig_fill(struct netif *nif, struct net_ifconfig *info)
{
	info->ip = ip4_addr_get_u32(netif_ip4_addr(nif));
	info->netmask = ip4_addr_get_u32(netif_ip4_netmask(nif));
	info->gateway = ip4_addr_get_u32(netif_ip4_gw(nif));

	memcpy_s(info->mac, sizeof(info->mac), nif->hwaddr, sizeof(info->mac));

	info->up = netif_is_up(nif) ? 1 : 0;
	info->link_up = netif_is_link_up(nif) ? 1 : 0;
	info->is_default = (nif == netif_default) ? 1 : 0;
	info->mtu = nif->mtu;

	info->name[0] = nif->name[0];
	info->name[1] = nif->name[1];

	if (rtl8139_netif_is_card(nif))
	{
		rtl8139_dev_t *dev = nif->state;
		uint32_t flags = spinlock_lock_irqsave(&dev->tx_lock);

		info->name[2] = (char)('0' + dev->index);
		info->rx_packets = dev->rx_packets;
		info->rx_bytes = dev->rx_bytes;
		info->tx_packets = dev->tx_packets;
		info->tx_bytes = dev->tx_bytes;
		info->tx_dropped = dev->tx_dropped;
		spinlock_unlock_irqrestore(&dev->tx_lock, flags);
	}
	else
	{
		info->name[2] = (char)('0' + nif->num % 10);
	}
}

/* lwIP lists netifs newest first; order cards by index, others after. */
static uint32_t
ifconfig_rank(struct netif *nif)
{
	if (rtl8139_netif_is_card(nif))
	{
		return (uint32_t)((rtl8139_dev_t *)nif->state)->index;
	}

	return RTL8139_MAX_DEVICES + nif->num;
}

static int
net_ifconfig(process_t *p, uint32_t index, uint32_t uinfo)
{
	struct net_ifconfig info;
	struct netif *nif;
	struct netif *pick = NULL;
	uint32_t below;

	if (!net_ready())
	{
		return -ENETDOWN;
	}

	memset(&info, 0, sizeof(info));

	LOCK_TCPIP_CORE();

	/* The netif with exactly index others ranked before it. */
	NETIF_FOREACH(nif)
	{
		struct netif *other;

		below = 0;

		NETIF_FOREACH(other)
		{
			if (ifconfig_rank(other) < ifconfig_rank(nif))
			{
				below++;
			}
		}

		if (below == index)
		{
			pick = nif;
			break;
		}
	}

	if (pick != NULL)
	{
		ifconfig_fill(pick, &info);
	}

	UNLOCK_TCPIP_CORE();

	if (pick == NULL)
	{
		return -ENODEV;
	}

	if (copy_to_user(p->page_directory, uinfo, &info, sizeof(info)) != 0)
	{
		return -EFAULT;
	}

	return 0;
}

static void
proto_stats_copy(struct net_proto_stats *out, const struct stats_proto *in)
{
	out->xmit = in->xmit;
	out->recv = in->recv;
	out->fw = in->fw;
	out->drop = in->drop;
	out->chkerr = in->chkerr;
	out->lenerr = in->lenerr;
	out->memerr = in->memerr;
	out->rterr = in->rterr;
	out->proterr = in->proterr;
	out->opterr = in->opterr;
	out->err = in->err;
	out->cachehit = in->cachehit;
}

static void
sys_stats_copy(struct net_sys_stats *out, const struct stats_syselem *in)
{
	out->used = in->used;
	out->max = in->max;
	out->err = in->err;
}

static int
net_stats(process_t *p, uint32_t ustats)
{
	struct net_stats st;
	SYS_ARCH_DECL_PROTECT(lev);

	memset(&st, 0, sizeof(st));

	LOCK_TCPIP_CORE();

	proto_stats_copy(&st.link, &lwip_stats.link);
	proto_stats_copy(&st.etharp, &lwip_stats.etharp);
	proto_stats_copy(&st.ip, &lwip_stats.ip);
	proto_stats_copy(&st.ip_frag, &lwip_stats.ip_frag);
	proto_stats_copy(&st.icmp, &lwip_stats.icmp);
	proto_stats_copy(&st.udp, &lwip_stats.udp);
	proto_stats_copy(&st.tcp, &lwip_stats.tcp);

	st.heap_avail = lwip_stats.mem.avail;
	st.heap_used = lwip_stats.mem.used;
	st.heap_max = lwip_stats.mem.max;
	st.heap_err = lwip_stats.mem.err;

	UNLOCK_TCPIP_CORE();

	SYS_ARCH_PROTECT(lev);
	sys_stats_copy(&st.sem, &lwip_stats.sys.sem);
	sys_stats_copy(&st.mutex, &lwip_stats.sys.mutex);
	sys_stats_copy(&st.mbox, &lwip_stats.sys.mbox);
	SYS_ARCH_UNPROTECT(lev);

	if (copy_to_user(p->page_directory, ustats, &st, sizeof(st)) != 0)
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
	struct ksock *sock = NULL;
	struct uiovec iov = { a[1], a[2] };
	uint32_t user_length;
	int s = -1;
	int r;

	/* Every op but these takes a socket fd as a[0]. */
	if (op != NET_SOCKET && op != NET_POLL && op != NET_GETHOSTBYNAME
	    && op != NET_IFCONFIG && op != NET_STATS)
	{
		sock = lookup(p, a[0]);

		if (!sock)
		{
			return -EBADF;
		}

		s = sock->lwip_fd;
	}

	switch (op)
	{
		case NET_SOCKET:
			s = lwip_socket((int)a[0], (int)a[1], (int)a[2]);
			return s < 0 ? neg_errno() : install_socket(p, s, (int)a[1]);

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

			r = install_socket(p, r, SOCK_STREAM);

			if (r >= 0 && addr_to_user(p, a[1], a[2], user_length, &ss, sslen) != 0)
			{
				fd_close(p, r);
				return -EFAULT;
			}
			return r;

		case NET_SEND:
			return do_send(p, sock, &iov, 1, (int)a[3], NULL, 0);

		case NET_RECV:
			return do_recv(p, sock, &iov, 1, (int)a[3], NULL, NULL, NULL);

		case NET_SENDTO:
			if (!a[4])
			{
				return do_send(p, sock, &iov, 1, (int)a[3], NULL, 0);
			}

			r = addr_from_user(p, a[4], a[5], &ss);

			if (r < 0)
			{
				return r;
			}

			return do_send(p, sock, &iov, 1, (int)a[3],
				       (struct sockaddr *)&ss, a[5]);

		case NET_RECVFROM:
			r = addrlen_from_user(p, a[4], a[5], &user_length);

			if (r < 0)
			{
				return r;
			}

			r = do_recv(p, sock, &iov, 1, (int)a[3],
				    (struct sockaddr *)&ss, &sslen, NULL);

			if (r >= 0 && addr_to_user(p, a[4], a[5], user_length, &ss, sslen) != 0)
			{
				return -EFAULT;
			}

			return r;

		case NET_SENDMSG:
			return net_sendmsg(p, sock, a[1], (int)a[2]);

		case NET_RECVMSG:
			return net_recvmsg(p, sock, a[1], (int)a[2]);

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

		case NET_GETHOSTBYNAME:
			return net_gethostbyname(p, a[0], a[1]);

		case NET_IFCONFIG:
			return net_ifconfig(p, a[0], a[1]);

		case NET_STATS:
			return net_stats(p, a[0]);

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
