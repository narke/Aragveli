#include <lwip/sockets.h>
#include <lib/c/stdio.h>
#include <lib/c/string.h>
#include <process/thread.h>

#include "echo.h"

#define ECHO_PORT 7

static void
echo_client(uint32_t arg)
{
	int fd = (int)arg;
	char buffer[512]; /* Flawfinder: ignore */
	int nodelay = 1;
	ssize_t n;

	/* Otherwise Nagle holds back the second half of a larger write
	 * until the peer's delayed ACK arrives. */
	lwip_setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

	while ((n = lwip_recv(fd, buffer, sizeof(buffer), 0)) > 0)
	{
		if (lwip_send(fd, buffer, (size_t)n, 0) != n)
		{
			break;
		}
	}

	lwip_close(fd);
}

#ifdef CONFIG_SELFTEST
#define LOOPBACK_TCP_BYTES	(64 * 1024)
#define LOOPBACK_CHUNK		1024

static void
loopback_addr(struct sockaddr_in *addr, uint16_t port)
{
	*addr = (struct sockaddr_in){ 0 };
	addr->sin_len		= sizeof(*addr);
	addr->sin_family	= AF_INET;
	addr->sin_port		= lwip_htons(port);
	addr->sin_addr.s_addr	= lwip_htonl(INADDR_LOOPBACK);
}

/* Chunked so neither side's TCP window fills while the other waits. */
static const char *
loopback_tcp(void)
{
	static uint8_t out[LOOPBACK_CHUNK], in[LOOPBACK_CHUNK];
	struct sockaddr_in addr;
	const char *failed = NULL;
	int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0)
	{
		return "tcp socket";
	}

	loopback_addr(&addr, ECHO_PORT);

	if (lwip_connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
	{
		lwip_close(fd);
		return "tcp connect";
	}

	for (uint32_t sent = 0; sent < LOOPBACK_TCP_BYTES && !failed;
	     sent += LOOPBACK_CHUNK)
	{
		size_t got = 0;

		for (uint32_t i = 0; i < LOOPBACK_CHUNK; i++)
		{
			out[i] = (uint8_t)((sent + i) * 7);
		}

		if (lwip_send(fd, out, LOOPBACK_CHUNK, 0) != LOOPBACK_CHUNK)
		{
			failed = "tcp send";
			break;
		}

		while (got < LOOPBACK_CHUNK)
		{
			ssize_t n = lwip_recv(fd, in + got, LOOPBACK_CHUNK - got, 0);

			if (n <= 0)
			{
				failed = "tcp recv";
				break;
			}

			got += (size_t)n;
		}

		if (!failed && memcmp(in, out, LOOPBACK_CHUNK) != 0)
		{
			failed = "tcp data mismatch";
		}
	}

	lwip_close(fd);
	return failed;
}

static const char *
loopback_udp(void)
{
	static const char ping[] = "loopback-udp";
	char reply[sizeof(ping)]; /* Flawfinder: ignore */
	struct timeval timeout = { .tv_sec = 1, .tv_usec = 0 };
	struct sockaddr_in addr;
	socklen_t len = sizeof(addr);
	const char *failed = NULL;

	int fd = lwip_socket(AF_INET, SOCK_DGRAM, 0);

	if (fd < 0)
	{
		return "udp socket";
	}

	loopback_addr(&addr, 0);

	if (lwip_bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0
	    || lwip_getsockname(fd, (struct sockaddr *)&addr, &len) < 0)
	{
		failed = "udp bind";
	}
	else if (lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
				 &timeout, sizeof(timeout)) < 0)
	{
		failed = "udp setsockopt";
	}
	else if (lwip_sendto(fd, ping, sizeof(ping), 0,
			     (struct sockaddr *)&addr, sizeof(addr)) != sizeof(ping))
	{
		failed = "udp sendto";
	}
	else if (lwip_recvfrom(fd, reply, sizeof(reply), 0, NULL, NULL)
		 != sizeof(ping))
	{
		failed = "udp recvfrom";
	}
	else if (memcmp(reply, ping, sizeof(ping)) != 0)
	{
		failed = "udp data mismatch";
	}

	lwip_close(fd);

	return failed;
}

static void
loopback_selftest(uint32_t arg)
{
	const char *failed;

	(void)arg;

	failed = loopback_tcp();

	if (!failed)
	{
		failed = loopback_udp();
	}

	if (failed)
	{
		kprintf("loopback test: FAILED (%s)\n", failed);
	}
	else
	{
		kprintf("loopback test: OK\n");
	}
}
#endif

static void
echo_server(uint32_t arg)
{
	struct sockaddr_in addr = { 0 };
	int fd;

	(void)arg;

	fd = lwip_socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0)
	{
		kprintf("echo: socket failed\n");
		return;
	}

	addr.sin_family		= AF_INET;
	addr.sin_port		= lwip_htons(ECHO_PORT);
	addr.sin_addr.s_addr	= lwip_htonl(INADDR_ANY);

	if (lwip_bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0
	    || lwip_listen(fd, 4) < 0)
	{
		kprintf("echo: bind/listen failed\n");
		lwip_close(fd);

		return;
	}

	kprintf("echo: listening on port %d\n", ECHO_PORT);

#ifdef CONFIG_SELFTEST
	thread_kernel_create("echo-loopback", loopback_selftest, NULL);
#endif

	for (;;)
	{
		int client = lwip_accept(fd, NULL, NULL);

		if (client < 0)
		{
			continue;
		}

		if (!thread_kernel_create("echo-client", echo_client,
					  (void *)client))
		{
			lwip_close(client);
		}
	}
}

void
echo_server_start(void)
{
	thread_kernel_create("echo", echo_server, NULL);
}
