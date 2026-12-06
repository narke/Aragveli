#include <lwip/etharp.h>
#include <lwip/stats.h>
#include <lib/c/string.h>
#include <drivers/rtl8139.h>

#include "rtl8139_netif.h"

static void
input(void *arg, const uint8_t *frame, size_t length)
{
	struct netif *netif = arg;
	struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)length, PBUF_POOL);

	if (p == NULL)
	{
		LINK_STATS_INC(link.memerr);
		LINK_STATS_INC(link.drop);
		return;
	}

	pbuf_take(p, frame, (u16_t)length);
	LINK_STATS_INC(link.recv);

	if (netif->input(p, netif) != ERR_OK)
	{
		LINK_STATS_INC(link.drop);
		pbuf_free(p);
	}
}

/* Runs with the tcpip core lock held, which also serializes frame[]. */
static err_t
linkoutput(struct netif *netif, struct pbuf *p)
{
	static uint8_t frame[1514];
	u16_t length = pbuf_copy_partial(p, frame, sizeof(frame), 0);

	if (send_packet(netif->state, frame, length) < 0)
	{
		LINK_STATS_INC(link.err);
		return ERR_IF;
	}

	LINK_STATS_INC(link.xmit);
	return ERR_OK;
}

/* netif->state must be the card's rtl8139_dev_t. */
err_t
rtl8139_netif_init(struct netif *netif)
{
	rtl8139_dev_t *dev = netif->state;

	if (dev == NULL || dev->tx_buffer == NULL)
	{
		return ERR_IF;
	}

	netif->name[0] = 'e';
	netif->name[1] = 'n';
	netif->hwaddr_len = sizeof(dev->mac_addr);
	memcpy_s(netif->hwaddr, sizeof(netif->hwaddr),
		 dev->mac_addr, sizeof(dev->mac_addr));
	netif->mtu = 1500;
	netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP |
		NETIF_FLAG_ETHERNET | NETIF_FLAG_LINK_UP;
	netif->output = etharp_output;
	netif->linkoutput = linkoutput;

	return ERR_OK;
}

bool
rtl8139_netif_is_card(const struct netif *netif)
{
	return netif->linkoutput == linkoutput;
}

void
rtl8139_netif_poll(struct netif *netif)
{
	rtl8139_receive(netif->state, input, netif);
}
