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

int
main(int argc, char **argv)
{
	struct net_ifconfig info;

	(void)argc;
	(void)argv;

	if (ifconfig_get(&info) < 0)
	{
		printf("ifconfig: %s\n", strerror(errno));
		return 1;
	}

	printf("en0: %s%s\n", info.up ? "UP" : "DOWN",
	       info.link_up ? ", LINK" : "");
	printf("  ether ");

	for (int i = 0; i < 6; i++)
	{
		static const char hex[] = "0123456789abcdef";

		printf("%c%c%s", hex[info.mac[i] >> 4], hex[info.mac[i] & 0xf],
		       i < 5 ? ":" : "\n");
	}

	print_addr("inet   ", info.ip);
	print_addr("netmask", info.netmask);
	print_addr("gateway", info.gateway);

	return 0;
}
