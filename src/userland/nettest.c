/*
 * Copyright (c) 2026 Konstantin Tcholokachvili.
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 *
 * Checks of the POSIX socket surface, all over 127.0.0.1:
 *   nettest                            run every check
 *   nettest udp <host> <port> <size>   send one datagram, wait for its echo
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <socket.h>

#define BIG_DGRAM	60000

static uint8_t out[65536];
static uint8_t in[65536];
static int failures;

static void
check(int ok, const char *what)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", what);

	if (!ok)
	{
		failures++;
	}
}

static void
fill(uint8_t *buffer, size_t n, unsigned seed)
{
	for (size_t i = 0; i < n; i++)
	{
		buffer[i] = (uint8_t)(i * 7 + seed);
	}
}

static int
same(const void *a, const void *b, size_t n)
{
	const uint8_t *x = a;
	const uint8_t *y = b;

	for (size_t i = 0; i < n; i++)
	{
		if (x[i] != y[i])
		{
			return 0;
		}
	}

	return 1;
}

static int
to_int(const char *s)
{
	int v = 0;

	while (*s >= '0' && *s <= '9')
	{
		v = v * 10 + (*s++ - '0');
	}

	return v;
}

static void
to_str(int v, char *buffer)
{
	char digits[12]; /* Flawfinder: ignore */
	int n = 0;

	do
	{
		digits[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);

	while (n)
	{
		*buffer++ = digits[--n];
	}

	*buffer = '\0';
}

static void
loopback(struct sockaddr_in *sa)
{
	char *p = (char *)sa;

	for (unsigned i = 0; i < sizeof(*sa); i++)
	{
		p[i] = 0;
	}

	sa->sin_len = sizeof(*sa);
	sa->sin_family = AF_INET;
	sa->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
}

/* UDP socket bound to an ephemeral 127.0.0.1 port, returned in self. */
static int
udp_bound(struct sockaddr_in *self)
{
	socklen_t len = sizeof(*self);
	int fd = socket(AF_INET, SOCK_DGRAM, 0);

	loopback(self);

	if (fd < 0 || bind(fd, (struct sockaddr *)self, sizeof(*self)) < 0
	    || getsockname(fd, (struct sockaddr *)self, &len) < 0)
	{
		printf("nettest: udp socket: %s\n", strerror(errno));
	}

	return fd;
}

static int
wait_readable(int fd, int ms)
{
	struct pollfd pfd;

	pfd.fd = fd;
	pfd.events = POLLIN;
	pfd.revents = 0;

	return poll(&pfd, 1, ms) == 1 && (pfd.revents & POLLIN);
}

static void
test_console(void)
{
	struct pollfd pfd[2];
	int avail = -1;
	int r;

	pfd[0].fd = 0;
	pfd[0].events = POLLIN;
	pfd[1].fd = 1;
	pfd[1].events = POLLOUT;

	r = poll(pfd, 2, 0);
	check(r == 1 && pfd[0].revents == 0 && pfd[1].revents == POLLOUT,
	      "poll on console fds (no key: 0, stdout: POLLOUT)");

	check(ioctl(0, FIONREAD, &avail) == 0 && avail == 0,
	      "FIONREAD on console");
	check(ioctl(1, FIONBIO, &avail) < 0 && errno == ENOTTY,
	      "other console ioctl gives ENOTTY");

	r = dup2(1, 10);
	check(r == 10 && write(10, "      (written through dup2(1, 10))\n", 36) == 36,
	      "dup2 of stdout");
	close(10);
}

static void
test_select(void)
{
	struct sockaddr_in self;
	struct timeval tv;
	fd_set rd;
	fd_set wr;
	int fd = udp_bound(&self);
	int n;

	FD_ZERO(&rd);
	FD_SET(fd, &rd);
	tv.tv_sec = 0;
	tv.tv_usec = 200000;
	n = select(fd + 1, &rd, NULL, NULL, &tv);
	check(n == 0 && !FD_ISSET(fd, &rd), "select times out with nothing to read");

	sendto(fd, "x", 1, 0, (struct sockaddr *)&self, sizeof(self));

	FD_ZERO(&rd);
	FD_SET(fd, &rd);
	tv.tv_sec = 1;
	tv.tv_usec = 0;
	n = select(fd + 1, &rd, NULL, NULL, &tv);
	check(n == 1 && FD_ISSET(fd, &rd), "select reports a readable socket");

	FD_ZERO(&wr);
	FD_SET(1, &wr);
	FD_SET(fd, &wr);
	tv.tv_sec = 0;
	n = select(fd + 1, NULL, &wr, NULL, &tv);
	check(n == 2 && FD_ISSET(1, &wr) && FD_ISSET(fd, &wr),
	      "select reports writable stdout and socket");

	close(fd);
}

static void
test_msg(void)
{
	struct sockaddr_in self;
	struct sockaddr_in from;
	struct iovec iov[3];
	struct msghdr m;
	char a[4]; /* Flawfinder: ignore */
	char b[10]; /* Flawfinder: ignore */
	int avail = -1;
	int fd = udp_bound(&self);
	ssize_t n;

	iov[0].iov_base = "abc";
	iov[0].iov_len = 3;
	iov[1].iov_base = "defg";
	iov[1].iov_len = 4;
	iov[2].iov_base = "hi";
	iov[2].iov_len = 2;

	m.msg_name = &self;
	m.msg_namelen = sizeof(self);
	m.msg_iov = iov;
	m.msg_iovlen = 3;
	m.msg_control = NULL;
	m.msg_controllen = 0;
	m.msg_flags = 0;

	check(sendmsg(fd, &m, 0) == 9, "sendmsg gathers 3 iovecs");
	wait_readable(fd, 1000);
	check(ioctl(fd, FIONREAD, &avail) == 0 && avail == 9, "FIONREAD on UDP");

	iov[0].iov_base = a;
	iov[0].iov_len = sizeof(a);
	iov[1].iov_base = b;
	iov[1].iov_len = sizeof(b);
	m.msg_name = &from;
	m.msg_namelen = sizeof(from);
	m.msg_iovlen = 2;

	n = recvmsg(fd, &m, 0);
	check(n == 9 && same(a, "abcd", 4) && same(b, "efghi", 5)
	      && m.msg_namelen == sizeof(from) && from.sin_port == self.sin_port
	      && !(m.msg_flags & MSG_TRUNC),
	      "recvmsg scatters into 2 iovecs and returns the sender");

	sendto(fd, "abcdefghi", 9, 0, (struct sockaddr *)&self, sizeof(self));
	m.msg_iovlen = 1;
	m.msg_namelen = sizeof(from);
	n = recvmsg(fd, &m, 0);
	check(n == 4 && same(a, "abcd", 4) && (m.msg_flags & MSG_TRUNC),
	      "recvmsg sets MSG_TRUNC on a cut datagram");

	close(fd);
}

static void
test_big_udp(void)
{
	struct sockaddr_in sa;
	struct sockaddr_in sb;
	int a = udp_bound(&sa);
	int b = udp_bound(&sb);
	ssize_t n;

	fill(out, BIG_DGRAM, 3);
	n = sendto(a, out, BIG_DGRAM, 0, (struct sockaddr *)&sb, sizeof(sb));
	check(n == BIG_DGRAM, "sendto a 60000-byte datagram");

	n = wait_readable(b, 2000) ? recvfrom(b, in, sizeof(in), 0, NULL, NULL) : -1;
	check(n == BIG_DGRAM && same(in, out, BIG_DGRAM),
	      "receive the 60000-byte datagram intact");

	n = sendto(a, out, 65508, 0, (struct sockaddr *)&sb, sizeof(sb));
	check(n < 0 && errno == EMSGSIZE, "65508-byte datagram gives EMSGSIZE");

	close(a);
	close(b);
}

static void
test_getaddrinfo(void)
{
	struct addrinfo hints;
	struct addrinfo *res;
	struct sockaddr_in *sin;
	int err;

	hints.ai_flags = 0;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = 0;

	err = getaddrinfo("localhost", "echo", &hints, &res);
	sin = err ? NULL : (struct sockaddr_in *)res->ai_addr;
	check(err == 0 && !res->ai_next && res->ai_protocol == IPPROTO_TCP
	      && sin->sin_addr.s_addr == htonl(INADDR_LOOPBACK)
	      && sin->sin_port == htons(7),
	      "getaddrinfo(localhost, echo) gives 127.0.0.1:7/tcp");

	if (!err)
	{
		freeaddrinfo(res);
	}

	err = getaddrinfo("127.0.0.1", "7", NULL, &res);
	check(err == 0 && res->ai_socktype == SOCK_STREAM && res->ai_next
	      && res->ai_next->ai_socktype == SOCK_DGRAM && !res->ai_next->ai_next,
	      "getaddrinfo without hints gives a stream and a datagram entry");

	if (!err)
	{
		freeaddrinfo(res);
	}

	hints.ai_flags = AI_PASSIVE;
	err = getaddrinfo(NULL, "8080", &hints, &res);
	sin = err ? NULL : (struct sockaddr_in *)res->ai_addr;
	check(err == 0 && sin->sin_addr.s_addr == INADDR_ANY
	      && sin->sin_port == htons(8080),
	      "getaddrinfo(NULL, 8080, AI_PASSIVE) gives 0.0.0.0:8080");

	if (!err)
	{
		freeaddrinfo(res);
	}

	hints.ai_flags = 0;
	check(getaddrinfo("localhost", "nosuch", &hints, &res) == EAI_SERVICE,
	      "unknown service gives EAI_SERVICE");

	hints.ai_flags = AI_NUMERICHOST;
	check(getaddrinfo("localhost", "7", &hints, &res) == EAI_NONAME,
	      "AI_NUMERICHOST rejects a name");
}

static void
test_tcp(void)
{
	struct sockaddr_in sa;
	struct addrinfo hints;
	struct addrinfo *res = NULL;
	socklen_t len = sizeof(sa);
	char port[8]; /* Flawfinder: ignore */
	char reply[8]; /* Flawfinder: ignore */
	int avail = -1;
	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	int c = -1;
	int s;
	int d;
	int e;
	ssize_t n;

	loopback(&sa);

	if (lfd < 0 || bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) < 0
	    || listen(lfd, 2) < 0
	    || getsockname(lfd, (struct sockaddr *)&sa, &len) < 0)
	{
		check(0, "TCP listener on 127.0.0.1");
		return;
	}

	to_str(ntohs(sa.sin_port), port);
	hints.ai_flags = AI_NUMERICSERV;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = 0;

	if (getaddrinfo("localhost", port, &hints, &res) == 0)
	{
		c = socket(res->ai_family, res->ai_socktype, res->ai_protocol);

		if (c >= 0 && connect(c, res->ai_addr, res->ai_addrlen) < 0)
		{
			close(c);
			c = -1;
		}

		freeaddrinfo(res);
	}

	check(c >= 0, "connect to a getaddrinfo() result");

	if (c < 0)
	{
		close(lfd);
		return;
	}

	s = accept(lfd, NULL, NULL);
	close(lfd);

	fill(out, 100, 5);
	send(c, out, 100, 0);
	wait_readable(s, 1000);
	check(ioctl(s, FIONREAD, &avail) == 0 && avail == 100, "FIONREAD on TCP");
	n = recv(s, in, sizeof(in), 0);
	check(n == 100 && same(in, out, 100), "TCP data arrives");

	d = dup(c);
	close(c);
	n = (d >= 0 && send(d, "dup", 3, 0) == 3 && wait_readable(s, 1000))
		? recv(s, reply, sizeof(reply), 0) : -1;
	check(n == 3 && same(reply, "dup", 3), "dup keeps the socket open after close");

	e = dup2(d, 9);
	close(d);
	n = (e == 9 && send(9, "dup2", 4, 0) == 4 && wait_readable(s, 1000))
		? recv(s, reply, sizeof(reply), 0) : -1;
	check(n == 4 && same(reply, "dup2", 4), "dup2 onto fd 9");

	close(9);
	n = wait_readable(s, 1000) ? recv(s, reply, sizeof(reply), 0) : -1;
	check(n == 0, "closing the last duplicate ends the connection");

	close(s);
}

static int
udp_mode(const char *host, const char *port, int size)
{
	struct addrinfo hints;
	struct addrinfo *res;
	ssize_t n;
	int err;
	int fd;

	if (size <= 0 || size > (int)sizeof(out))
	{
		printf("nettest: bad size\n");
		return 1;
	}

	hints.ai_flags = 0;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	hints.ai_protocol = 0;
	err = getaddrinfo(host, port, &hints, &res);

	if (err)
	{
		printf("nettest: %s\n", gai_strerror(err));
		return 1;
	}

	fd = socket(AF_INET, SOCK_DGRAM, 0);
	fill(out, (size_t)size, 11);
	n = sendto(fd, out, (size_t)size, 0, res->ai_addr, res->ai_addrlen);
	freeaddrinfo(res);

	if (n != size)
	{
		printf("nettest: sendto: %s\n", strerror(errno));
		return 1;
	}

	n = wait_readable(fd, 3000) ? recvfrom(fd, in, sizeof(in), 0, NULL, NULL) : -1;
	printf("nettest: sent %d, got %d back, %s\n", size, (int)n,
	       (n == size && same(in, out, (size_t)size)) ? "intact" : "BAD");
	close(fd);

	return n == size ? 0 : 1;
}

int
main(int argc, char **argv)
{
	if (argc == 5 && same(argv[1], "udp", 4))
	{
		return udp_mode(argv[2], argv[3], to_int(argv[4]));
	}

	test_console();
	test_select();
	test_msg();
	test_big_udp();
	test_getaddrinfo();
	test_tcp();

	printf("nettest: %d failure(s)\n", failures);

	return failures ? 1 : 0;
}
