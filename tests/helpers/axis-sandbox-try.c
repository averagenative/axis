/*
 * axis-sandbox-try.c - tries what a helper program must not do, inside the
 * sandbox, and says what it was let do (tests/test-sandbox.c)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   axis-sandbox-try ATTEMPT [ARGUMENT]... [-- ATTEMPT [ARGUMENT]...]...
 *
 * Prints one line for each attempt: "NAME ok", or "NAME refused ERRNO" with
 * the error's number.  Built without the sanitizers and without GLib (the
 * Makefile says why), so that what it is refused is the sandbox's doing.
 *
 *   read PATH          open PATH to read
 *   write PATH         create (or open) PATH to write, and write a byte
 *   exec PATH          run PATH (in a child, which exits at once)
 *   truncate PATH      truncate PATH to its size, by name
 *   socket FAMILY      make a socket: inet, inet6, unix, netlink, packet
 *   connect PORT       a TCP connection to 127.0.0.1:PORT
 *   udp PORT           a UDP datagram to 127.0.0.1:PORT
 *   ptrace             PTRACE_TRACEME
 *   unshare            a new user namespace
 *   clone-ns           clone() into a new user namespace
 *   kill-parent        signal 0 to the process that started it
 *   setsid             a session of its own
 *   setpgid            a process group of its own
 *   tiocsti            push a byte into standard input's terminal
 *   memory BYTES       map BYTES of memory
 *   files N            open /dev/null N times
 *   big PATH BYTES     write BYTES to PATH (SIGXFSZ ignored)
 *   no-new-privs       "no-new-privs ok N": N is the flag
 *   seccomp            "seccomp ok N": N is PR_GET_SECCOMP (2: filtered)
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>

static void
say(
	const char *name,
	int         ok,
	int         error_number
){
	if (ok)
		printf("%s ok\n", name);
	else
		printf("%s refused %d\n", name, error_number);
	fflush(stdout);
}

static int
family_of(const char *word)
{
	if (strcmp(word, "inet") == 0)
		return AF_INET;
	if (strcmp(word, "inet6") == 0)
		return AF_INET6;
	if (strcmp(word, "unix") == 0)
		return AF_UNIX;
	if (strcmp(word, "netlink") == 0)
		return AF_NETLINK;
	if (strcmp(word, "packet") == 0)
		return AF_PACKET;
	return -1;
}

static void
loopback(
	struct sockaddr_in *address,
	const char         *port
){
	memset(address, 0, sizeof(*address));
	address->sin_family = AF_INET;
	address->sin_port = htons((unsigned short)atoi(port));
	address->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
}

/* Runs one attempt; returns how many arguments it took. */
static int
attempt(
	int    argc,
	char **argv
){
	const char *what = argv[0];
	const char *arg = argc > 1 ? argv[1] : "";
	int fd;
	int r;

	if (strcmp(what, "read") == 0) {
		fd = open(arg, O_RDONLY | O_CLOEXEC);
		say("read", fd >= 0, errno);
		if (fd >= 0)
			close(fd);
		return 2;
	}
	if (strcmp(what, "write") == 0) {
		fd = open(arg, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
		if (fd >= 0 && write(fd, "x", 1) != 1) {
			int saved = errno;

			close(fd);
			fd = -1;
			errno = saved;
		}
		say("write", fd >= 0, errno);
		if (fd >= 0)
			close(fd);
		return 2;
	}
	if (strcmp(what, "exec") == 0) {
		pid_t pid = fork();
		int status = 0;

		if (pid == 0) {
			char *child_argv[2];

			child_argv[0] = (char *)arg;
			child_argv[1] = NULL;
			execv(arg, child_argv);
			_exit(100 + (errno & 0x3f));
		}
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
		if (WIFEXITED(status) && WEXITSTATUS(status) >= 100)
			say("exec", 0, WEXITSTATUS(status) - 100);
		else
			say("exec", 1, 0);
		return 2;
	}
	if (strcmp(what, "truncate") == 0) {
		r = truncate(arg, 1);
		say("truncate", r == 0, errno);
		return 2;
	}
	if (strcmp(what, "socket") == 0) {
		int family = family_of(arg);

		fd = socket(family, family == AF_NETLINK || family == AF_PACKET ? SOCK_RAW : SOCK_STREAM, 0);
		say("socket", fd >= 0, errno);
		if (fd >= 0)
			close(fd);
		return 2;
	}
	if (strcmp(what, "connect") == 0) {
		struct sockaddr_in address;

		loopback(&address, arg);
		fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0) {
			say("connect", 0, errno);
			return 2;
		}
		r = connect(fd, (struct sockaddr *)&address, sizeof(address));
		say("connect", r == 0, errno);
		close(fd);
		return 2;
	}
	if (strcmp(what, "udp") == 0) {
		struct sockaddr_in address;

		loopback(&address, arg);
		fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		if (fd < 0) {
			say("udp", 0, errno);
			return 2;
		}
		r = (int)sendto(fd, "x", 1, 0, (struct sockaddr *)&address, sizeof(address));
		say("udp", r == 1, errno);
		close(fd);
		return 2;
	}
	if (strcmp(what, "ptrace") == 0) {
		r = (int)ptrace(PTRACE_TRACEME, 0, NULL, NULL);
		say("ptrace", r == 0, errno);
		return 1;
	}
	if (strcmp(what, "unshare") == 0) {
		r = unshare(CLONE_NEWUSER);
		say("unshare", r == 0, errno);
		return 1;
	}
	if (strcmp(what, "clone-ns") == 0) {
		long pid = syscall(SYS_clone, (long)(CLONE_NEWUSER | SIGCHLD), 0L, 0L, 0L, 0L);

		if (pid == 0)
			_exit(0);
		if (pid > 0) {
			int status;

			while (waitpid((pid_t)pid, &status, 0) < 0 && errno == EINTR)
				;
		}
		say("clone-ns", pid > 0, errno);
		return 1;
	}
	if (strcmp(what, "kill-parent") == 0) {
		r = kill(getppid(), 0);
		say("kill-parent", r == 0, errno);
		return 1;
	}
	if (strcmp(what, "setsid") == 0) {
		r = (int)setsid();
		say("setsid", r >= 0, errno);
		return 1;
	}
	if (strcmp(what, "setpgid") == 0) {
		r = setpgid(0, 0);
		say("setpgid", r == 0, errno);
		return 1;
	}
	if (strcmp(what, "tiocsti") == 0) {
		char c = 'x';

		r = ioctl(0, TIOCSTI, &c);
		say("tiocsti", r == 0, errno);
		return 1;
	}
	if (strcmp(what, "memory") == 0) {
		size_t bytes = (size_t)strtoull(arg, NULL, 10);
		void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		say("memory", p != MAP_FAILED, errno);
		if (p != MAP_FAILED)
			munmap(p, bytes);
		return 2;
	}
	if (strcmp(what, "files") == 0) {
		int n = atoi(arg);
		int opened[1024];
		int i;
		int k;
		int failed = 0;

		for (i = 0; i < n && i < 1024; i++) {
			opened[i] = open("/dev/null", O_RDONLY);
			if (opened[i] < 0) {
				failed = errno;
				break;
			}
		}
		for (k = 0; k < i; k++)
			close(opened[k]);
		say("files", failed == 0, failed);
		return 2;
	}
	if (strcmp(what, "big") == 0) {
		long bytes = argc > 2 ? atol(argv[2]) : 0;
		char block[4096];
		long done = 0;
		int failed = 0;

		signal(SIGXFSZ, SIG_IGN);
		memset(block, 'x', sizeof(block));
		fd = open(arg, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (fd < 0) {
			say("big", 0, errno);
			return 3;
		}
		while (done < bytes) {
			ssize_t n = write(fd, block, (size_t)(bytes - done < (long)sizeof(block) ? bytes - done :
				(long)sizeof(block)));

			if (n <= 0) {
				failed = n < 0 ? errno : EIO;
				break;
			}
			done += n;
		}
		close(fd);
		say("big", failed == 0, failed);
		return 3;
	}
	if (strcmp(what, "no-new-privs") == 0) {
		printf("no-new-privs ok %d\n", prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0));
		fflush(stdout);
		return 1;
	}
	if (strcmp(what, "seccomp") == 0) {
		printf("seccomp ok %d\n", prctl(PR_GET_SECCOMP, 0, 0, 0, 0));
		fflush(stdout);
		return 1;
	}
	printf("%s unknown 0\n", what);
	fflush(stdout);
	return 1;
}

int
main(
	int    argc,
	char **argv
){
	int i = 1;

	while (i < argc) {
		int end = i;

		while (end < argc && strcmp(argv[end], "--") != 0)
			end++;
		if (end > i)
			attempt(end - i, argv + i);
		i = end + 1;
	}
	return 0;
}
