/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <stdio.h>
#include <socket.h>

static void
print_addr(const char *label, uint32_t addr)
{
	struct in_addr in = { .s_addr = addr };

	printf("  %s %s\n", label, inet_ntoa(in));
}

static void
print_iface(const struct net_ifconfig *info)
{
	printf("%s: %s%s%s", info->name,
	       info->up ? "UP" : "DOWN",
	       info->link_up ? ", LINK" : "",
	       info->is_default ? ", DEFAULT" : "");

	/* 0 means no limit (loopback). */
	if (info->mtu != 0)
	{
		printf("  mtu %u", (unsigned int)info->mtu);
	}

	printf("\n");

	if (info->name[0] != 'l')
	{
		printf("  ether ");

		for (int i = 0; i < 6; i++)
		{
			static const char hex[] = "0123456789abcdef";

			printf("%c%c%s", hex[info->mac[i] >> 4],
			       hex[info->mac[i] & 0xf], i < 5 ? ":" : "\n");
		}
	}

	print_addr("inet   ", info->ip);
	print_addr("netmask", info->netmask);
	print_addr("gateway", info->gateway);

	if (info->name[0] != 'l')
	{
		printf("  rx %u packets, %u bytes\n",
		       (unsigned int)info->rx_packets,
		       (unsigned int)info->rx_bytes);
		printf("  tx %u packets, %u bytes, %u dropped\n",
		       (unsigned int)info->tx_packets,
		       (unsigned int)info->tx_bytes,
		       (unsigned int)info->tx_dropped);
	}
}

int
main(int argc, char **argv)
{
	struct net_ifconfig info;
	int index;

	(void)argc;
	(void)argv;

	for (index = 0; ifconfig_get(index, &info) == 0; index++)
	{
		print_iface(&info);
	}

	if (errno != ENODEV || index == 0)
	{
		printf("ifconfig: %s\n", strerror(errno));
		return 1;
	}

	return 0;
}
