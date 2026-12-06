#pragma once

#include <lib/types.h>

struct ksock;
struct pollfd;
struct process;
struct syscall_frame;

/* SYS_NET opcodes (ebx); ecx points to a uint32_t argument array. */
#define NET_SOCKET	0	/* domain, type, protocol */
#define NET_BIND	1	/* fd, addr, addrlen */
#define NET_LISTEN	2	/* fd, backlog */
#define NET_ACCEPT	3	/* fd, addr, &addrlen */
#define NET_CONNECT	4	/* fd, addr, addrlen */
#define NET_SEND	5	/* fd, buf, len, flags */
#define NET_RECV	6	/* fd, buf, len, flags */
#define NET_SENDTO	7	/* fd, buf, len, flags, addr, addrlen */
#define NET_RECVFROM	8	/* fd, buf, len, flags, addr, &addrlen */
#define NET_SHUTDOWN	9	/* fd, how */
#define NET_SETSOCKOPT	10	/* fd, level, name, val, len */
#define NET_GETSOCKOPT	11	/* fd, level, name, val, &len */
#define NET_GETSOCKNAME	12	/* fd, addr, &addrlen */
#define NET_GETPEERNAME	13	/* fd, addr, &addrlen */
#define NET_POLL	14	/* reserved: poll() is SYS_POLL */
#define NET_GETHOSTBYNAME 15	/* name, &ipv4 (network order) */
#define NET_IFCONFIG	16	/* index, struct net_ifconfig * */
#define NET_FCNTL	17	/* fd, cmd, val */
#define NET_SENDMSG	18	/* fd, msghdr, flags */
#define NET_RECVMSG	19	/* fd, msghdr, flags */
#define NET_STATS	20	/* struct net_stats * */

#define NET_MAX_ARGS	6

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
	uint32_t rx_packets;	/* driver counters; 0 for loopback */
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

/* Stable user copy of lwip_stats; layout must match libc/socket.h. */
struct net_stats
{
	struct net_proto_stats link, etharp, ip, ip_frag, icmp, udp, tcp;
	uint32_t heap_avail, heap_used, heap_max, heap_err;
	struct net_sys_stats sem, mutex, mbox;
};

void ksock_ref(struct ksock *sock);
void ksock_put(struct ksock *sock);

/* Socket side of read()/write() on a socket fd; return -errno on failure. */
ssize_t ksock_read(struct process *p, struct ksock *sock, uint32_t ubuf,
		   size_t len);
ssize_t ksock_write(struct process *p, struct ksock *sock, uint32_t ubuf,
		    size_t len);

/* Non-blocking readiness of n sockets; fills fds[i].revents. */
int ksock_poll_scan(struct ksock *const *socks, struct pollfd *fds, uint32_t n);

/* FIONREAD / FIONBIO; argp is a user int pointer. */
int ksock_ioctl(struct process *p, struct ksock *sock, uint32_t cmd,
		uint32_t argp);

uint32_t sys_net(struct syscall_frame *frame);
