/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 *
 * Minimal netcat:
 *   nc <host> <port>               TCP: send typed lines, print replies
 *   nc <host> <port> <text...>     TCP: send text + CRLF, print the reply
 *   nc -u <host> <port> <text...>  UDP: send one datagram, print one reply
 *   nc -l <port>                   TCP: accept one peer, print and echo back
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <socket.h>

#define IDLE_TIMEOUT_MS	10000
#define UDP_TIMEOUT_MS	3000

static char buffer[2048]; /* Flawfinder: ignore */

static int
parse_port(const char *s)
{
	int port = 0;

	if (*s == '\0')
	{
		return -1;
	}

	while (*s >= '0' && *s <= '9')
	{
		port = port * 10 + (*s++ - '0');

		if (port > 65535)
		{
			return -1;
		}
	}

	return (*s == '\0' && port > 0) ? port : -1;
}

static void
fail(const char *what)
{
	printf("nc: %s: %s\n", what, strerror(errno));
	exit(1);
}

/* Join argv[from..] with spaces, then CRLF. Returns the length. */
static size_t
build_text(int argc, char **argv, int from)
{
	size_t length = 0;

	for (int i = from; i < argc; i++)
	{
		const char *s = argv[i];

		if (i > from && length < sizeof(buffer) - 3)
		{
			buffer[length++] = ' ';
		}

		while (*s && length < sizeof(buffer) - 3)
		{
			buffer[length++] = *s++;
		}
	}

	buffer[length++] = '\r';
	buffer[length++] = '\n';

	return length;
}

static int
resolve(const char *host, const char *port, int socktype, struct sockaddr_in *sa)
{
	struct addrinfo hints = { 0 };
	struct addrinfo *res;
	int err;

	hints.ai_family = AF_INET;
	hints.ai_socktype = socktype;

	err = getaddrinfo(host, port, &hints, &res);

	if (err != 0)
	{
		printf("nc: %s:%s: %s\n", host, port, gai_strerror(err));
		return -1;
	}

	*sa = *(struct sockaddr_in *)res->ai_addr;
	freeaddrinfo(res);

	return 0;
}

/* Send typed lines and print what comes back until close or idle timeout. */
static void
interactive(int fd)
{
	struct pollfd pfd[2];
	char line[256]; /* Flawfinder: ignore */
	size_t used = 0;

	pfd[0].fd = 0;
	pfd[0].events = POLLIN;
	pfd[1].fd = fd;
	pfd[1].events = POLLIN;

	for (;;)
	{
		int ready = poll(pfd, 2, IDLE_TIMEOUT_MS);

		if (ready < 0)
		{
			fail("poll");
		}

		if (ready == 0)
		{
			printf("\nnc: idle timeout\n");
			return;
		}

		if (pfd[1].revents)
		{
			ssize_t n = recv(fd, buffer, sizeof(buffer), 0);

			if (n < 0)
			{
				fail("recv");
			}

			if (n == 0)
			{
				printf("\nnc: connection closed\n");
				return;
			}

			write(1, buffer, (size_t)n);
		}

		if (pfd[0].revents & POLLIN)
		{
			char keys[64]; /* Flawfinder: ignore */
			int n = read(0, keys, sizeof(keys)); /* Flawfinder: ignore */

			for (int i = 0; i < n; i++)
			{
				char c = keys[i];

				if (c == '\b')
				{
					if (used)
					{
						used--;
						write(1, "\b", 1);
					}

					continue;
				}

				write(1, &c, 1);

				if (used < sizeof(line))
				{
					line[used++] = c;
				}

				if (c == '\n' || used == sizeof(line))
				{
					if (send(fd, line, used, 0) != (ssize_t)used)
					{
						fail("send");
					}

					used = 0;
				}
			}
		}
	}
}

/* Print what arrives until the peer closes or goes quiet. */
static void
print_until_closed(int fd, int echo)
{
	struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };

	for (;;)
	{
		int ready = poll(&pfd, 1, IDLE_TIMEOUT_MS);
		ssize_t n;

		if (ready < 0)
		{
			fail("poll");
		}

		if (ready == 0)
		{
			printf("\nnc: idle timeout\n");
			return;
		}

		n = recv(fd, buffer, sizeof(buffer), 0);

		if (n < 0)
		{
			fail("recv");
		}

		if (n == 0)
		{
			return;
		}

		write(1, buffer, (size_t)n);

		if (echo && send(fd, buffer, (size_t)n, 0) != n)
		{
			fail("send");
		}
	}
}

static int
tcp_client(int argc, char **argv)
{
	struct sockaddr_in sa;
	int port = parse_port(argv[2]);
	int fd;

	if (port < 0 || resolve(argv[1], argv[2], SOCK_STREAM, &sa) < 0)
	{
		return 1;
	}

	fd = socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0)
	{
		fail("socket");
	}

	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0)
	{
		fail("connect");
	}

	printf("nc: connected to %s:%d\n", inet_ntoa(sa.sin_addr), port);

	if (argc == 3)
	{
		interactive(fd);
		close(fd);
		return 0;
	}

	{
		size_t length = build_text(argc, argv, 3);

		if (write(fd, buffer, length) != (int)length)
		{
			fail("write");
		}
	}

	print_until_closed(fd, 0);
	close(fd);

	return 0;
}

static int
udp_client(int argc, char **argv)
{
	struct sockaddr_in sa;
	struct sockaddr_in from;
	socklen_t fromlen = sizeof(from);
	struct pollfd pfd;
	int port = parse_port(argv[3]);
	size_t length;
	ssize_t n;
	int fd;

	if (port < 0 || resolve(argv[2], argv[3], SOCK_DGRAM, &sa) < 0)
	{
		return 1;
	}

	fd = socket(AF_INET, SOCK_DGRAM, 0);

	if (fd < 0)
	{
		fail("socket");
	}

	length = build_text(argc, argv, 4);

	if (sendto(fd, buffer, length, 0, (struct sockaddr *)&sa, sizeof(sa)) < 0)
	{
		fail("sendto");
	}

	pfd.fd = fd;
	pfd.events = POLLIN;
	pfd.revents = 0;

	if (poll(&pfd, 1, UDP_TIMEOUT_MS) <= 0)
	{
		printf("nc: no UDP reply\n");
		close(fd);
		return 1;
	}

	n = recvfrom(fd, buffer, sizeof(buffer), 0,
		     (struct sockaddr *)&from, &fromlen);

	if (n < 0)
	{
		fail("recvfrom");
	}

	printf("nc: %d bytes from %s:%d\n", (int)n, inet_ntoa(from.sin_addr),
	       ntohs(from.sin_port));

	write(1, buffer, (size_t)n);
	close(fd);

	return 0;
}

static int
tcp_server(const char *port_arg)
{
	struct sockaddr_in sa = { 0 };
	struct sockaddr_in peer;
	socklen_t peerlen = sizeof(peer);
	int port = parse_port(port_arg);
	int one = 1;
	int fd;
	int client;

	if (port < 0)
	{
		return 1;
	}

	fd = socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0)
	{
		fail("socket");
	}

	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	sa.sin_len		= sizeof(sa);
	sa.sin_family		= AF_INET;
	sa.sin_port		= htons((uint16_t)port);
	sa.sin_addr.s_addr	= INADDR_ANY;

	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0)
	{
		fail("bind");
	}

	if (listen(fd, 1) < 0)
	{
		fail("listen");
	}

	printf("nc: listening on port %d\n", port);

	client = accept(fd, (struct sockaddr *)&peer, &peerlen);

	if (client < 0)
	{
		fail("accept");
	}

	close(fd);

	printf("nc: connection from %s:%d\n", inet_ntoa(peer.sin_addr),
	       ntohs(peer.sin_port));

	print_until_closed(client, 1);
	close(client);
	printf("\nnc: connection closed\n");

	return 0;
}

int
main(int argc, char **argv)
{
	if (argc == 3 && argv[1][0] == '-' && argv[1][1] == 'l')
	{
		return tcp_server(argv[2]);
	}

	if (argc >= 5 && argv[1][0] == '-' && argv[1][1] == 'u')
	{
		return udp_client(argc, argv);
	}

	if (argc >= 3 && argv[1][0] != '-')
	{
		return tcp_client(argc, argv);
	}

	printf("usage: nc <host> <port>            (interactive)\n"
	       "       nc <host> <port> <text...>\n"
	       "       nc -u <host> <port> <text...>\n"
	       "       nc -l <port>\n");

	return 1;
}
