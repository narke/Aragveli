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

static struct netif nifs[RTL8139_MAX_DEVICES];
static int nb_nifs;
static semaphore_t *net_sem;
static volatile bool ready;

void
net_wakeup(void)
{
	if (net_sem != NULL)
	{
		semaphore_up(net_sem);
	}
}

bool
net_ready(void)
{
	return ready;
}

/* Runs in the tcpip thread. The first card to get a lease becomes default. */
static void
status_changed(struct netif *netif)
{
	rtl8139_dev_t *dev = netif->state;
	bool has_addr = !ip4_addr_isany_val(*netif_ip4_addr(netif));

	kprintf("en%d IP address: %s\n", dev->index,
		ip4addr_ntoa(netif_ip4_addr(netif)));
	kprintf(" mask %s\n", ip4addr_ntoa(netif_ip4_netmask(netif)));
	kprintf(" gw %s\n", ip4addr_ntoa(netif_ip4_gw(netif)));

	if (has_addr && netif_default != netif
	    && (netif_default == NULL
		|| ip4_addr_isany_val(*netif_ip4_addr(netif_default))))
	{
		netif_set_default(netif);
		kprintf("en%d is the default route\n", dev->index);
	}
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

/* One thread drains every card; any card's interrupt wakes it. */
static void
rx_thread(uint32_t arg)
{
	(void)arg;

	for (;;)
	{
		semaphore_down(net_sem);

		for (int i = 0; i < nb_nifs; i++)
		{
			rtl8139_netif_poll(&nifs[i]);
		}
	}
}

/* Runs as a thread: tcpip_init() must block until the stack is up. */
static void
net_init_thread(uint32_t arg)
{
	semaphore_t *tcpip_up = semaphore_create(0);

	(void)arg;

#ifdef CONFIG_SELFTEST
	test_semaphore_timeout();
#endif

	tcpip_init(tcpip_ready, tcpip_up);
	semaphore_down(tcpip_up);
	semaphore_destroy(tcpip_up);

	LOCK_TCPIP_CORE();

	for (int i = 0; i < rtl8139_count(); i++)
	{
		if (netif_add(&nifs[nb_nifs], NULL, NULL, NULL, rtl8139_get(i),
			      rtl8139_netif_init, tcpip_input) != NULL)
		{
			nb_nifs++;
		}
	}

	if (nb_nifs > 0)
	{
		/* Receive before DHCP starts so the first reply is not missed. */
		rtl8139_set_rx_notify(net_wakeup);
		thread_kernel_create("net-rx", rx_thread, NULL);

		netif_set_default(&nifs[0]);

		for (int i = 0; i < nb_nifs; i++)
		{
			netif_set_status_callback(&nifs[i], status_changed);
			netif_set_up(&nifs[i]);
			dhcp_start(&nifs[i]);
		}
	}

	UNLOCK_TCPIP_CORE();

	if (nb_nifs == 0)
	{
		kprintf("net: no usable network interface\n");
		return;
	}

	ready = true;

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
