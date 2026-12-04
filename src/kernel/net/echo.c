#include <lwip/sockets.h>
#include <lib/c/stdio.h>
#include <process/thread.h>

#include "echo.h"

#define ECHO_PORT 7

static void
echo_client(uint32_t arg)
{
	int fd = (int)arg;
	char buffer[512]; /* Flawfinder: ignore */
	ssize_t n;

	while ((n = lwip_recv(fd, buffer, sizeof(buffer), 0)) > 0)
	{
		if (lwip_send(fd, buffer, (size_t)n, 0) != n)
		{
			break;
		}
	}

	lwip_close(fd);
}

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
