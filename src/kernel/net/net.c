#include <lwip/tcpip.h>
#include <lwip/dhcp.h>
#include <lwip/netif.h>
#include <netif/ethernet.h>
#include <lib/c/stdio.h>
#include <lib/c/stdbool.h>
#include <process/semaphore.h>
#include <process/thread.h>
#include <drivers/rtl8139.h>
#include <net/port/rtl8139_netif.h>
#ifdef CONFIG_SELFTEST
#include <test-suite/semaphore-test.h>
#include "echo.h"
#endif

#include "net.h"

static struct netif rtl_netif;
static semaphore_t *net_sem;
static volatile bool net_ready;

void
net_wakeup(void)
{
	if (net_sem != NULL)
	{
		semaphore_up(net_sem);
	}
}

struct netif *
net_default_netif(void)
{
	return net_ready ? &rtl_netif : NULL;
}

static void
status_changed(struct netif *netif)
{
	kprintf("IP address: %s\n", ip4addr_ntoa(netif_ip4_addr(netif)));
	kprintf(" mask %s\n", ip4addr_ntoa(netif_ip4_netmask(netif)));
	kprintf(" gw %s\n", ip4addr_ntoa(netif_ip4_gw(netif)));
}

#ifdef CONFIG_SELFTEST
/* Exercise the RX recovery path under traffic: TCP must ride through it. */
static void
rx_reset_stress(uint32_t arg)
{
	(void)arg;

	for (;;)
	{
		thread_sleep_ms(500);
		rtl8139_rx_reset_selftest();
		net_wakeup();
	}
}
#endif

static void
tcpip_ready(void *arg)
{
	semaphore_up((semaphore_t *)arg);
}

static void
rx_thread(uint32_t arg)
{
	(void)arg;

	for (;;)
	{
		semaphore_down(net_sem);
		rtl8139_netif_poll();
	}
}

/* Runs as a thread: tcpip_init() must block until the stack is up. */
static void
net_init_thread(uint32_t arg)
{
	semaphore_t *ready = semaphore_create(0);
	struct netif *added;

	(void)arg;

#ifdef CONFIG_SELFTEST
	test_semaphore_timeout();
#endif

	tcpip_init(tcpip_ready, ready);
	semaphore_down(ready);
	semaphore_destroy(ready);

	LOCK_TCPIP_CORE();
	added = netif_add(&rtl_netif, NULL, NULL, NULL, NULL,
			  rtl8139_netif_init, tcpip_input);

	if (added != NULL)
	{
		/* Receive before DHCP starts so the first reply is not missed. */
		rtl8139_set_rx_notify(net_wakeup);
		thread_kernel_create("net-rx", rx_thread, NULL);

		netif_set_status_callback(&rtl_netif, status_changed);
		netif_set_default(&rtl_netif);
		netif_set_up(&rtl_netif);
		dhcp_start(&rtl_netif);
	}
	UNLOCK_TCPIP_CORE();

	if (added == NULL)
	{
		kprintf("net: no usable network interface\n");
		return;
	}

	net_ready = true;

#ifdef CONFIG_SELFTEST
	echo_server_start();
	thread_kernel_create("rx-reset-stress", rx_reset_stress, NULL);
#endif
}

void
net_setup(void)
{
	net_sem = semaphore_create(0);
	thread_kernel_create("net-init", net_init_thread, NULL);
}
