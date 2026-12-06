/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 *
 * BSD sockets. Layouts and constants match the kernel's lwIP (BSD-style
 * sockaddr with a length byte, lwIP option/flag values).
 */

#pragma once

#include "stdint.h"

typedef uint32_t size_t;
typedef int32_t  ssize_t;
typedef uint32_t socklen_t;
typedef uint8_t  sa_family_t;
typedef uint16_t in_port_t;
typedef uint32_t in_addr_t;

struct in_addr
{
	in_addr_t s_addr;	/* network byte order */
};

struct sockaddr
{
	uint8_t     sa_len;
	sa_family_t sa_family;
	char        sa_data[14];
};

struct sockaddr_in
{
	uint8_t        sin_len;
	sa_family_t    sin_family;
	in_port_t      sin_port;	/* network byte order */
	struct in_addr sin_addr;
	char           sin_zero[8];
};

struct timeval
{
	long tv_sec;
	long tv_usec;
};

struct pollfd
{
	int   fd;
	short events;
	short revents;
};

typedef unsigned int nfds_t;

struct iovec
{
	void  *iov_base;
	size_t iov_len;
};

struct msghdr
{
	void         *msg_name;
	socklen_t     msg_namelen;
	struct iovec *msg_iov;
	int           msg_iovlen;
	void         *msg_control;	/* ancillary data: not supported */
	socklen_t     msg_controllen;
	int           msg_flags;
};

#define IOV_MAX		16	/* kernel limit per sendmsg/recvmsg */

/* select() is built on poll(); fds above FD_SETSIZE can't be used. */
#define FD_SETSIZE	32

typedef struct
{
	uint32_t bits;
} fd_set;

#define FD_ZERO(set)		((set)->bits = 0)
#define FD_SET(fd, set)		((set)->bits |= (1U << (fd)))
#define FD_CLR(fd, set)		((set)->bits &= ~(1U << (fd)))
#define FD_ISSET(fd, set)	(((set)->bits >> (fd)) & 1U)

struct addrinfo
{
	int              ai_flags;
	int              ai_family;
	int              ai_socktype;
	int              ai_protocol;
	socklen_t        ai_addrlen;
	struct sockaddr *ai_addr;
	char            *ai_canonname;
	struct addrinfo *ai_next;
};

#define AI_PASSIVE	0x01
#define AI_CANONNAME	0x02
#define AI_NUMERICHOST	0x04
#define AI_NUMERICSERV	0x08

#define EAI_NONAME	200
#define EAI_SERVICE	201
#define EAI_FAIL	202
#define EAI_MEMORY	203
#define EAI_FAMILY	204
#define EAI_SOCKTYPE	205

/* Layouts match the kernel's net/socket.h. */
struct net_ifconfig
{
	char     name[8];	/* "en0", "lo0" */
	uint32_t ip;		/* network byte order */
	uint32_t netmask;
	uint32_t gateway;
	uint8_t  mac[6];
	uint8_t  up;
	uint8_t  link_up;
	uint8_t  is_default;
	uint8_t  pad;
	uint16_t mtu;
	uint32_t rx_packets;	/* 0 for loopback */
	uint32_t tx_packets;
	uint32_t rx_bytes;
	uint32_t tx_bytes;
	uint32_t tx_dropped;
};

struct net_proto_stats
{
	uint32_t xmit, recv, fw, drop;
	uint32_t chkerr, lenerr, memerr, rterr;
	uint32_t proterr, opterr, err, cachehit;
};

struct net_sys_stats
{
	uint32_t used, max, err;
};

struct net_stats
{
	struct net_proto_stats link, etharp, ip, ip_frag, icmp, udp, tcp;
	uint32_t heap_avail, heap_used, heap_max, heap_err;
	struct net_sys_stats sem, mutex, mbox;
};

#define AF_UNSPEC	0
#define AF_INET		2
#define PF_INET		AF_INET

#define SOCK_STREAM	1
#define SOCK_DGRAM	2
#define SOCK_RAW	3

#define IPPROTO_IP	0
#define IPPROTO_ICMP	1
#define IPPROTO_TCP	6
#define IPPROTO_UDP	17

#define INADDR_ANY		((in_addr_t)0x00000000UL)
#define INADDR_BROADCAST	((in_addr_t)0xffffffffUL)
#define INADDR_NONE		((in_addr_t)0xffffffffUL)
#define INADDR_LOOPBACK		((in_addr_t)0x7f000001UL)

#define SOL_SOCKET	0xfff
#define SO_REUSEADDR	0x0004
#define SO_KEEPALIVE	0x0008
#define SO_BROADCAST	0x0020
#define SO_SNDTIMEO	0x1005
#define SO_RCVTIMEO	0x1006
#define SO_ERROR	0x1007
#define SO_TYPE		0x1008

#define TCP_NODELAY	0x01	/* level IPPROTO_TCP */

#define MSG_PEEK	0x01
#define MSG_TRUNC	0x04	/* msg_flags: datagram was cut */
#define MSG_CTRUNC	0x08	/* msg_flags */
#define MSG_DONTWAIT	0x08
#define MSG_MORE	0x10

#define FIONREAD	0x4004667fUL	/* int: bytes readable now */
#define FIONBIO		0x8004667eUL	/* int: non-blocking on/off */

#define SHUT_RD		0
#define SHUT_WR		1
#define SHUT_RDWR	2

#define POLLIN		0x1
#define POLLOUT		0x2
#define POLLERR		0x4
#define POLLNVAL	0x8
#define POLLHUP		0x200

#define F_GETFL		3
#define F_SETFL		4
#define O_NONBLOCK	1

/* errno values (lwIP numbering, same as Linux) */
#define EPERM		1
#define ENOENT		2
#define EINTR		4
#define EIO		5
#define EBADF		9
#define EAGAIN		11
#define EWOULDBLOCK	EAGAIN
#define ENOMEM		12
#define EFAULT		14
#define ENODEV		19
#define EINVAL		22
#define EMFILE		24
#define ENOTTY		25
#define ENOSYS		38
#define ENOTSOCK	88
#define EMSGSIZE	90
#define EOPNOTSUPP	95
#define EAFNOSUPPORT	97
#define EADDRINUSE	98
#define EADDRNOTAVAIL	99
#define ENETDOWN	100
#define ENETUNREACH	101
#define ECONNABORTED	103
#define ECONNRESET	104
#define ENOBUFS		105
#define EISCONN		106
#define ENOTCONN	107
#define ETIMEDOUT	110
#define ECONNREFUSED	111
#define EHOSTUNREACH	113
#define EALREADY	114
#define EINPROGRESS	115

extern int errno;

int socket(int domain, int type, int protocol);
int bind(int fd, const struct sockaddr *addr, socklen_t len);
int listen(int fd, int backlog);
int accept(int fd, struct sockaddr *addr, socklen_t *len);
int connect(int fd, const struct sockaddr *addr, socklen_t len);
ssize_t send(int fd, const void *buf, size_t len, int flags);
ssize_t recv(int fd, void *buf, size_t len, int flags);
ssize_t sendto(int fd, const void *buf, size_t len, int flags,
	       const struct sockaddr *to, socklen_t tolen);
ssize_t recvfrom(int fd, void *buf, size_t len, int flags,
		 struct sockaddr *from, socklen_t *fromlen);
int shutdown(int fd, int how);
int setsockopt(int fd, int level, int name, const void *val, socklen_t len);
int getsockopt(int fd, int level, int name, void *val, socklen_t *len);
int getsockname(int fd, struct sockaddr *addr, socklen_t *len);
int getpeername(int fd, struct sockaddr *addr, socklen_t *len);
ssize_t sendmsg(int fd, const struct msghdr *msg, int flags);
ssize_t recvmsg(int fd, struct msghdr *msg, int flags);
int poll(struct pollfd *fds, nfds_t nfds, int timeout_ms);
int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
	   struct timeval *timeout);
int fcntl(int fd, int cmd, int val);
int ioctl(int fd, unsigned long request, void *argp);
int dup(int fd);
int dup2(int oldfd, int newfd);
int close(int fd);

/*
 * IPv4 only. Results come from a small static pool (EAI_MEMORY when it runs
 * out), so always freeaddrinfo() them.
 */
int getaddrinfo(const char *node, const char *service,
		const struct addrinfo *hints, struct addrinfo **res);
void freeaddrinfo(struct addrinfo *res);
const char *gai_strerror(int err);

/* Resolve a host name or dotted quad to an IPv4 address (network order). */
int gethostbyname4(const char *name, struct in_addr *out);
/* Interface number index (0, 1, ...); fails with ENODEV past the last one. */
int ifconfig_get(int index, struct net_ifconfig *info);
int netstat_get(struct net_stats *stats);

uint16_t htons(uint16_t x);
uint16_t ntohs(uint16_t x);
uint32_t htonl(uint32_t x);
uint32_t ntohl(uint32_t x);
in_addr_t inet_addr(const char *s);
int inet_aton(const char *s, struct in_addr *out);

/* Formats into a static buffer, overwritten by the next call. */
char *inet_ntoa(struct in_addr in);
const char *strerror(int err);
