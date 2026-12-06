#pragma once

#define NO_SYS                     0
#define SYS_LIGHTWEIGHT_PROT       1
#define LWIP_NETCONN               1
#define LWIP_SOCKET                1
#define LWIP_NETIF_API             1

void sys_lock_tcpip_core(void);
void sys_unlock_tcpip_core(void);
void sys_check_core_locking(void);
void sys_mark_tcpip_thread(void);

#define LWIP_TCPIP_CORE_LOCKING       1
#define LWIP_TCPIP_CORE_LOCKING_INPUT 0
#define LOCK_TCPIP_CORE()          sys_lock_tcpip_core()
#define UNLOCK_TCPIP_CORE()        sys_unlock_tcpip_core()
#define LWIP_ASSERT_CORE_LOCKED()  sys_check_core_locking()
#define LWIP_MARK_TCPIP_THREAD()   sys_mark_tcpip_thread()

/* Kernel threads all get THREAD_KERNEL_STACK_SIZE (4 pages). */
#define TCPIP_THREAD_NAME          "tcpip"
#define TCPIP_THREAD_STACKSIZE     (4 * 4096)
#define TCPIP_THREAD_PRIO          1
#define DEFAULT_THREAD_STACKSIZE   (4 * 4096)
#define DEFAULT_THREAD_PRIO        1

#define TCPIP_MBOX_SIZE            32
#define DEFAULT_RAW_RECVMBOX_SIZE  16
#define DEFAULT_UDP_RECVMBOX_SIZE  16
#define DEFAULT_TCP_RECVMBOX_SIZE  16
#define DEFAULT_ACCEPTMBOX_SIZE    8

#define MEM_ALIGNMENT              4
#define MEM_SIZE                   (256 * 1024)
#define PBUF_POOL_SIZE             96
#define MEMP_NUM_PBUF              32
#define MEMP_NUM_NETCONN           16
#define MEMP_NUM_NETBUF            16
#define MEMP_NUM_TCP_PCB           16
#define MEMP_NUM_TCP_PCB_LISTEN    8
#define MEMP_NUM_TCP_SEG           64
#define MEMP_NUM_UDP_PCB           8
#define MEMP_NUM_TCPIP_MSG_API     16
#define MEMP_NUM_TCPIP_MSG_INPKT   32

#define TCP_MSS                    1460
#define TCP_WND                    (8 * TCP_MSS)
#define TCP_SND_BUF                (8 * TCP_MSS)
#define TCP_SND_QUEUELEN           ((4 * TCP_SND_BUF) / TCP_MSS)

#define LWIP_IPV4                  1
#define LWIP_IPV6                  0
#define LWIP_ARP                   1
#define LWIP_ETHERNET              1
#define LWIP_ICMP                  1
#define LWIP_RAW                   1
#define LWIP_UDP                   1
#define LWIP_TCP                   1
#define LWIP_DHCP                  1
#define LWIP_DHCP_DOES_ACD_CHECK   0
#define LWIP_DNS                   1
#define LWIP_NETIF_STATUS_CALLBACK 1
#define LWIP_NETIF_LOOPBACK        1
#define LWIP_HAVE_LOOPIF           1
#define LWIP_LOOPBACK_MAX_PBUFS    32   /* cap queued loopback pbufs */
#define LWIP_STATS                 1
#define LWIP_STATS_LARGE           1	/* 32-bit counters */
#define LWIP_STATS_DISPLAY         0

/* Room to fragment and reassemble a 64 KB UDP datagram (45 fragments). */
#define IP_FRAG                    1
#define IP_REASSEMBLY              1
#define IP_REASS_MAX_PBUFS         48
#define MEMP_NUM_FRAG_PBUF         48
/* Hold every fragment while ARP resolves, not just the last one. */
#define ARP_QUEUEING               1
#define ARP_QUEUE_LEN              48
#define MEMP_NUM_ARP_QUEUE         48

#define LWIP_SO_RCVTIMEO           1
#define LWIP_SO_SNDTIMEO           1
#define LWIP_SO_RCVBUF             1	/* FIONREAD on TCP */
#define LWIP_FIONREAD_LINUXMODE    1	/* FIONREAD on UDP: next datagram */
#define LWIP_SO_REUSE              1
#define LWIP_SOCKET_SELECT         1
#define LWIP_SOCKET_POLL           1
#define LWIP_TCP_KEEPALIVE         1

/* Sockets are reached through syscalls: keep lwIP's names out of the kernel. */
#define LWIP_COMPAT_SOCKETS         0
#define LWIP_POSIX_SOCKETS_IO_NAMES 0
#define LWIP_TIMEVAL_PRIVATE        1
#define LWIP_PROVIDE_ERRNO          1
