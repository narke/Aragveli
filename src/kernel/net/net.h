#pragma once

struct netif;

void net_setup(void);
void net_wakeup(void);

/* NULL until the stack and interface are up. */
struct netif *net_default_netif(void);
