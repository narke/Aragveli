/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <stdio.h>
#include <socket.h>

#define COLUMN	9

/* printf has no field widths: right-align by hand. */
static void
print_column(uint32_t value)
{
	char digits[11]; /* Flawfinder: ignore */
	int n = 0;

	do
	{
		digits[n++] = (char)('0' + value % 10);
		value /= 10;
	} while (value != 0);

	for (int pad = COLUMN - n; pad > 0; pad--)
	{
		printf(" ");
	}

	while (n > 0)
	{
		printf("%c", digits[--n]);
	}
}

static void
print_text(const char *s, int width)
{
	int n = 0;

	printf("%s", s);

	while (s[n])
	{
		n++;
	}

	for (; n < width; n++)
	{
		printf(" ");
	}
}

static void
print_proto(const char *name, const struct net_proto_stats *s)
{
	uint32_t errors = s->chkerr + s->lenerr + s->memerr + s->rterr
		+ s->proterr + s->opterr + s->err;

	print_text(name, 8);
	print_column(s->xmit);
	print_column(s->recv);
	print_column(s->fw);
	print_column(s->drop);
	print_column(errors);
	print_column(s->memerr);
	print_column(s->chkerr);
	printf("\n");
}

static void
print_sys(const char *name, const struct net_sys_stats *s)
{
	printf("  %s used %u max %u err %u\n", name, (unsigned int)s->used,
	       (unsigned int)s->max, (unsigned int)s->err);
}

int
main(int argc, char **argv)
{
	struct net_stats st;

	(void)argc;
	(void)argv;

	if (netstat_get(&st) < 0)
	{
		printf("netstat: %s\n", strerror(errno));
		return 1;
	}

	print_text("proto", 8);
	print_text("     xmit", COLUMN);
	print_text("     recv", COLUMN);
	print_text("       fw", COLUMN);
	print_text("     drop", COLUMN);
	print_text("   errors", COLUMN);
	print_text("   memerr", COLUMN);
	print_text("   chkerr", COLUMN);
	printf("\n");

	print_proto("link", &st.link);
	print_proto("etharp", &st.etharp);
	print_proto("ip", &st.ip);
	print_proto("ipfrag", &st.ip_frag);
	print_proto("icmp", &st.icmp);
	print_proto("udp", &st.udp);
	print_proto("tcp", &st.tcp);

	printf("heap: avail %u used %u max %u err %u\n",
	       (unsigned int)st.heap_avail, (unsigned int)st.heap_used,
	       (unsigned int)st.heap_max, (unsigned int)st.heap_err);
	printf("sys:\n");
	print_sys("sem  ", &st.sem);
	print_sys("mutex", &st.mutex);
	print_sys("mbox ", &st.mbox);

	return 0;
}
