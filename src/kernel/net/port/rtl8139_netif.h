#pragma once

#include <lwip/netif.h>
#include <lib/c/stdbool.h>

err_t rtl8139_netif_init(struct netif *netif);
bool rtl8139_netif_is_card(const struct netif *netif);
void rtl8139_netif_poll(struct netif *netif);
