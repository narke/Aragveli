/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include "socket.h"

#define SYS_NET		10
#define SYS_CLOSE	11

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
#define NET_POLL	14
#define NET_GETHOSTBYNAME 15
#define NET_IFCONFIG	16
#define NET_FCNTL	17

int errno;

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

int
poll(struct pollfd *fds, nfds_t nfds, int timeout_ms)
{
	return net_call(NET_POLL, U(fds), nfds, U(timeout_ms), 0, 0, 0);
}

int
fcntl(int fd, int cmd, int val)
{
	return net_call(NET_FCNTL, U(fd), U(cmd), U(val), 0, 0, 0);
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

int
ifconfig_get(struct net_ifconfig *info)
{
	return net_call(NET_IFCONFIG, U(info), 0, 0, 0, 0, 0);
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
		case EINVAL:		return "invalid argument";
		case EMFILE:		return "too many open files";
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
