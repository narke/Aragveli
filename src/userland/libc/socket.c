/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include "socket.h"
#include "string.h"

#define SYS_NET		10
#define SYS_CLOSE	11
#define SYS_POLL	12
#define SYS_DUP		13
#define SYS_IOCTL	14

#define NET_SOCKET	0
#define NET_BIND	1
#define NET_LISTEN	2
#define NET_ACCEPT	3
#define NET_CONNECT	4
#define NET_SEND	5
#define NET_RECV	6
#define NET_SENDTO	7
#define NET_RECVFROM	8
#define NET_SHUTDOWN	9
#define NET_SETSOCKOPT	10
#define NET_GETSOCKOPT	11
#define NET_GETSOCKNAME	12
#define NET_GETPEERNAME	13
#define NET_GETHOSTBYNAME 15
#define NET_IFCONFIG	16
#define NET_FCNTL	17
#define NET_SENDMSG	18
#define NET_RECVMSG	19
#define NET_STATS	20

int errno;

/* Plain syscall whose failures come back as -errno. */
static int
syscall3(int number, uint32_t b, uint32_t c, uint32_t d)
{
	int ret;

	asm volatile("int $0x80"
		: "=a"(ret)
		: "a"(number), "b"(b), "c"(c), "d"(d)
		: "memory");

	if (ret < 0)
	{
		errno = -ret;
		return -1;
	}

	return ret;
}

/* The kernel returns -errno on failure. */
static int
net_call(int op, uint32_t a0, uint32_t a1, uint32_t a2,
	 uint32_t a3, uint32_t a4, uint32_t a5)
{
	uint32_t args[6] = { a0, a1, a2, a3, a4, a5 };
	int ret;

	asm volatile("int $0x80"
		: "=a"(ret)
		: "a"(SYS_NET), "b"(op), "c"(args)
		: "memory");

	if (ret < 0)
	{
		errno = -ret;
		return -1;
	}

	return ret;
}

#define U(x) ((uint32_t)(x))

int
socket(int domain, int type, int protocol)
{
	return net_call(NET_SOCKET, U(domain), U(type), U(protocol), 0, 0, 0);
}

int
bind(int fd, const struct sockaddr *addr, socklen_t len)
{
	return net_call(NET_BIND, U(fd), U(addr), len, 0, 0, 0);
}

int
listen(int fd, int backlog)
{
	return net_call(NET_LISTEN, U(fd), U(backlog), 0, 0, 0, 0);
}

int
accept(int fd, struct sockaddr *addr, socklen_t *len)
{
	return net_call(NET_ACCEPT, U(fd), U(addr), U(len), 0, 0, 0);
}

int
connect(int fd, const struct sockaddr *addr, socklen_t len)
{
	return net_call(NET_CONNECT, U(fd), U(addr), len, 0, 0, 0);
}

ssize_t
send(int fd, const void *buf, size_t len, int flags)
{
	return net_call(NET_SEND, U(fd), U(buf), len, U(flags), 0, 0);
}

ssize_t
recv(int fd, void *buf, size_t len, int flags)
{
	return net_call(NET_RECV, U(fd), U(buf), len, U(flags), 0, 0);
}

ssize_t
sendto(int fd, const void *buf, size_t len, int flags,
       const struct sockaddr *to, socklen_t tolen)
{
	return net_call(NET_SENDTO, U(fd), U(buf), len, U(flags), U(to), tolen);
}

ssize_t
recvfrom(int fd, void *buf, size_t len, int flags,
	 struct sockaddr *from, socklen_t *fromlen)
{
	return net_call(NET_RECVFROM, U(fd), U(buf), len, U(flags),
			U(from), U(fromlen));
}

int
shutdown(int fd, int how)
{
	return net_call(NET_SHUTDOWN, U(fd), U(how), 0, 0, 0, 0);
}

int
setsockopt(int fd, int level, int name, const void *val, socklen_t len)
{
	return net_call(NET_SETSOCKOPT, U(fd), U(level), U(name), U(val), len, 0);
}

int
getsockopt(int fd, int level, int name, void *val, socklen_t *len)
{
	return net_call(NET_GETSOCKOPT, U(fd), U(level), U(name), U(val), U(len), 0);
}

int
getsockname(int fd, struct sockaddr *addr, socklen_t *len)
{
	return net_call(NET_GETSOCKNAME, U(fd), U(addr), U(len), 0, 0, 0);
}

int
getpeername(int fd, struct sockaddr *addr, socklen_t *len)
{
	return net_call(NET_GETPEERNAME, U(fd), U(addr), U(len), 0, 0, 0);
}

ssize_t
sendmsg(int fd, const struct msghdr *msg, int flags)
{
	return net_call(NET_SENDMSG, U(fd), U(msg), U(flags), 0, 0, 0);
}

ssize_t
recvmsg(int fd, struct msghdr *msg, int flags)
{
	return net_call(NET_RECVMSG, U(fd), U(msg), U(flags), 0, 0, 0);
}

int
poll(struct pollfd *fds, nfds_t nfds, int timeout_ms)
{
	return syscall3(SYS_POLL, U(fds), nfds, U(timeout_ms));
}

int
select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
       struct timeval *timeout)
{
	struct pollfd pfd[FD_SETSIZE];
	int count = 0;
	int ready = 0;
	int timeout_ms = -1;

	if (nfds < 0 || nfds > FD_SETSIZE)
	{
		errno = EINVAL;
		return -1;
	}

	if (timeout)
	{
		if (timeout->tv_sec < 0 || timeout->tv_usec < 0)
		{
			errno = EINVAL;
			return -1;
		}

		timeout_ms = (int)(timeout->tv_sec * 1000
				   + (timeout->tv_usec + 999) / 1000);
	}

	for (int fd = 0; fd < nfds; fd++)
	{
		short events = 0;
		int wanted = 0;

		if (readfds && FD_ISSET(fd, readfds))
		{
			events |= POLLIN;
			wanted = 1;
		}

		if (writefds && FD_ISSET(fd, writefds))
		{
			events |= POLLOUT;
			wanted = 1;
		}

		/* No out-of-band data: exceptfds only reports bad fds. */
		if (exceptfds && FD_ISSET(fd, exceptfds))
		{
			wanted = 1;
		}

		if (wanted)
		{
			pfd[count].fd = fd;
			pfd[count].events = events;
			pfd[count].revents = 0;
			count++;
		}
	}

	if (poll(pfd, (nfds_t)count, timeout_ms) < 0)
	{
		return -1;
	}

	for (int i = 0; i < count; i++)
	{
		if (pfd[i].revents & POLLNVAL)
		{
			errno = EBADF;
			return -1;
		}
	}

	if (readfds)
	{
		FD_ZERO(readfds);
	}

	if (writefds)
	{
		FD_ZERO(writefds);
	}

	if (exceptfds)
	{
		FD_ZERO(exceptfds);
	}

	for (int i = 0; i < count; i++)
	{
		short rev = pfd[i].revents;

		if ((pfd[i].events & POLLIN) && (rev & (POLLIN | POLLHUP | POLLERR)))
		{
			FD_SET(pfd[i].fd, readfds);
			ready++;
		}

		if ((pfd[i].events & POLLOUT) && (rev & (POLLOUT | POLLHUP | POLLERR)))
		{
			FD_SET(pfd[i].fd, writefds);
			ready++;
		}
	}

	return ready;
}

int
fcntl(int fd, int cmd, int val)
{
	return net_call(NET_FCNTL, U(fd), U(cmd), U(val), 0, 0, 0);
}

int
ioctl(int fd, unsigned long request, void *argp)
{
	return syscall3(SYS_IOCTL, U(fd), (uint32_t)request, U(argp));
}

int
dup(int fd)
{
	return syscall3(SYS_DUP, U(fd), U(-1), 0);
}

int
dup2(int oldfd, int newfd)
{
	if (newfd < 0)
	{
		errno = EBADF;
		return -1;
	}

	return syscall3(SYS_DUP, U(oldfd), U(newfd), 0);
}

int
close(int fd)
{
	int ret;

	asm volatile("int $0x80"
		: "=a"(ret)
		: "a"(SYS_CLOSE), "b"(fd)
		: "memory");

	if (ret < 0)
	{
		errno = EBADF;
		return -1;
	}

	return 0;
}

int
gethostbyname4(const char *name, struct in_addr *out)
{
	if (inet_aton(name, out))
	{
		return 0;
	}

	return net_call(NET_GETHOSTBYNAME, U(name), U(&out->s_addr), 0, 0, 0, 0);
}

#define AI_POOL_SIZE	16

struct ai_slot
{
	struct addrinfo    ai;	/* first: freeaddrinfo() casts back */
	struct sockaddr_in sin;
	int                used;
};

static struct ai_slot ai_pool[AI_POOL_SIZE];

static const struct
{
	const char *name;
	int port;
} services[] = {
	{ "echo",   7 },
	{ "domain", 53 },
	{ "http",   80 },
	{ "https",  443 },
};

static int
streq(const char *a, const char *b)
{
	while (*a && *a == *b)
	{
		a++;
		b++;
	}

	return *a == *b;
}

/* Port in host order, or -1 if service isn't a number or known name. */
static int
service_port(const char *service, int numeric_only)
{
	int port = 0;
	const char *s = service;

	if (!service)
	{
		return 0;
	}

	while (*s >= '0' && *s <= '9')
	{
		port = port * 10 + (*s++ - '0');

		if (port > 65535)
		{
			return -1;
		}
	}

	if (s != service && *s == '\0')
	{
		return port;
	}

	if (numeric_only)
	{
		return -1;
	}

	for (unsigned i = 0; i < sizeof(services) / sizeof(services[0]); i++)
	{
		if (streq(service, services[i].name))
		{
			return services[i].port;
		}
	}

	return -1;
}

static struct addrinfo *
ai_new(int flags, int socktype, int protocol, in_addr_t addr, int port)
{
	for (int i = 0; i < AI_POOL_SIZE; i++)
	{
		struct ai_slot *slot = &ai_pool[i];
		char *zero = (char *)&slot->sin;

		if (slot->used)
		{
			continue;
		}

		slot->used = 1;

		for (unsigned k = 0; k < sizeof(slot->sin); k++)
		{
			zero[k] = 0;
		}

		slot->sin.sin_len = sizeof(slot->sin);
		slot->sin.sin_family = AF_INET;
		slot->sin.sin_port = htons((uint16_t)port);
		slot->sin.sin_addr.s_addr = addr;

		slot->ai.ai_flags = flags;
		slot->ai.ai_family = AF_INET;
		slot->ai.ai_socktype = socktype;
		slot->ai.ai_protocol = protocol;
		slot->ai.ai_addrlen = sizeof(slot->sin);
		slot->ai.ai_addr = (struct sockaddr *)&slot->sin;
		slot->ai.ai_canonname = NULL;
		slot->ai.ai_next = NULL;

		return &slot->ai;
	}

	return NULL;
}

void
freeaddrinfo(struct addrinfo *res)
{
	while (res)
	{
		struct addrinfo *next = res->ai_next;

		((struct ai_slot *)res)->used = 0;
		res = next;
	}
}

int
getaddrinfo(const char *node, const char *service,
	    const struct addrinfo *hints, struct addrinfo **res)
{
	int flags = hints ? hints->ai_flags : 0;
	int family = hints ? hints->ai_family : AF_UNSPEC;
	int socktype = hints ? hints->ai_socktype : 0;
	int protocol = hints ? hints->ai_protocol : 0;
	static const int both[][2] = {
		{ SOCK_STREAM, IPPROTO_TCP },
		{ SOCK_DGRAM,  IPPROTO_UDP },
	};
	struct addrinfo *head = NULL;
	struct addrinfo **tail = &head;
	struct in_addr addr;
	int port;

	*res = NULL;

	if (family != AF_UNSPEC && family != AF_INET)
	{
		return EAI_FAMILY;
	}

	if (socktype != 0 && socktype != SOCK_STREAM && socktype != SOCK_DGRAM
	    && socktype != SOCK_RAW)
	{
		return EAI_SOCKTYPE;
	}

	if (!node && !service)
	{
		return EAI_NONAME;
	}

	port = service_port(service, flags & AI_NUMERICSERV);

	if (port < 0)
	{
		return (flags & AI_NUMERICSERV) ? EAI_NONAME : EAI_SERVICE;
	}

	if (!node)
	{
		addr.s_addr = htonl((flags & AI_PASSIVE) ? INADDR_ANY : INADDR_LOOPBACK);
	}
	else if (!inet_aton(node, &addr))
	{
		if (flags & AI_NUMERICHOST)
		{
			return EAI_NONAME;
		}

		if (net_call(NET_GETHOSTBYNAME, U(node), U(&addr.s_addr),
			     0, 0, 0, 0) < 0)
		{
			return EAI_NONAME;
		}
	}

	for (int i = 0; i < 2; i++)
	{
		int type = socktype ? socktype : both[i][0];
		int proto = protocol;
		struct addrinfo *ai;

		if (!proto)
		{
			proto = (type == SOCK_STREAM) ? IPPROTO_TCP
			      : (type == SOCK_DGRAM) ? IPPROTO_UDP : 0;
		}

		ai = ai_new(flags, type, proto, addr.s_addr, port);

		if (!ai)
		{
			freeaddrinfo(head);
			return EAI_MEMORY;
		}

		*tail = ai;
		tail = &ai->ai_next;

		if (socktype)
		{
			break;
		}
	}

	*res = head;
	return 0;
}

const char *
gai_strerror(int err)
{
	switch (err)
	{
		case 0:			return "success";
		case EAI_NONAME:	return "name or service not known";
		case EAI_SERVICE:	return "service not supported";
		case EAI_FAIL:		return "non-recoverable failure";
		case EAI_MEMORY:	return "out of addrinfo entries";
		case EAI_FAMILY:	return "address family not supported";
		case EAI_SOCKTYPE:	return "socket type not supported";
		default:		return "unknown error";
	}
}

int
ifconfig_get(int index, struct net_ifconfig *info)
{
	return net_call(NET_IFCONFIG, (uint32_t)index, U(info), 0, 0, 0, 0);
}

int
netstat_get(struct net_stats *stats)
{
	return net_call(NET_STATS, U(stats), 0, 0, 0, 0, 0);
}

uint16_t
htons(uint16_t x)
{
	return (uint16_t)((x << 8) | (x >> 8));
}

uint16_t
ntohs(uint16_t x)
{
	return htons(x);
}

uint32_t
htonl(uint32_t x)
{
	return ((x & 0xffUL) << 24) | ((x & 0xff00UL) << 8)
		| ((x >> 8) & 0xff00UL) | (x >> 24);
}

uint32_t
ntohl(uint32_t x)
{
	return htonl(x);
}

int
inet_aton(const char *s, struct in_addr *out)
{
	uint32_t addr = 0;

	for (int part = 0; part < 4; part++)
	{
		uint32_t value = 0;
		int digits = 0;

		while (*s >= '0' && *s <= '9')
		{
			value = value * 10 + (uint32_t)(*s++ - '0');

			if (++digits > 3 || value > 255)
			{
				return 0;
			}
		}

		if (digits == 0)
		{
			return 0;
		}

		addr = (addr << 8) | value;

		if (part < 3 && *s++ != '.')
		{
			return 0;
		}
	}

	if (*s != '\0')
	{
		return 0;
	}

	out->s_addr = htonl(addr);

	return 1;
}

in_addr_t
inet_addr(const char *s)
{
	struct in_addr in;

	return inet_aton(s, &in) ? in.s_addr : INADDR_NONE;
}

char *
inet_ntoa(struct in_addr in)
{
	static char buf[16]; /* Flawfinder: ignore */
	uint32_t a = ntohl(in.s_addr);
	char *p = buf;

	for (int shift = 24; shift >= 0; shift -= 8)
	{
		uint32_t octet = (a >> shift) & 0xff;
		char digits[3]; /* Flawfinder: ignore */
		int n = 0;

		do
		{
			digits[n++] = (char)('0' + octet % 10);
			octet /= 10;
		} while (octet);

		while (n)
		{
			*p++ = digits[--n];
		}

		if (shift)
		{
			*p++ = '.';
		}
	}

	*p = '\0';

	return buf;
}

const char *
strerror(int err)
{
	switch (err)
	{
		case 0:			return "success";
		case EBADF:		return "bad file descriptor";
		case EAGAIN:		return "try again";
		case ENOMEM:		return "out of memory";
		case EFAULT:		return "bad address";
		case ENODEV:		return "no such device";
		case EINVAL:		return "invalid argument";
		case EMFILE:		return "too many open files";
		case ENOTTY:		return "inappropriate ioctl";
		case ENOSYS:		return "not implemented";
		case EOPNOTSUPP:	return "operation not supported";
		case EMSGSIZE:		return "message too long";
		case EADDRINUSE:	return "address in use";
		case ENETDOWN:		return "network is down";
		case ENETUNREACH:	return "network unreachable";
		case ECONNABORTED:	return "connection aborted";
		case ECONNRESET:	return "connection reset";
		case ENOTCONN:		return "not connected";
		case ETIMEDOUT:		return "timed out";
		case ECONNREFUSED:	return "connection refused";
		case EHOSTUNREACH:	return "host unreachable";
		case EINPROGRESS:	return "in progress";
		default:		return "error";
	}
}
