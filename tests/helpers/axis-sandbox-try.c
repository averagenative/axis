/*
 * axis-sandbox-try.c - tries what a helper program must not do, inside the
 * sandbox, and says what it was let do (tests/test-sandbox.c)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   axis-sandbox-try ATTEMPT [ARGUMENT]... [-- ATTEMPT [ARGUMENT]...]...
 *
 * Prints one line for each attempt: "NAME ok", or "NAME refused ERRNO" with
 * the error's number ("NAME absent 0" for a call this architecture does not
 * have).  Built without the sanitizers and without GLib (the Makefile says
 * why), so that what it is refused is the sandbox's doing.  Each attempt
 * that changes something changes it to what it already is (a mode to the
 * same mode, a limit to the same limit, a signal 0), so that a run without
 * the sandbox, which must let it, changes nothing.
 *
 *   read PATH          open PATH to read
 *   write PATH         create (or open) PATH to write, and write a byte
 *   exec PATH          run PATH (in a child, which exits at once)
 *   truncate PATH      truncate PATH to its size, by name
 *   open-trunc PATH    open PATH to read with O_TRUNC (which empties it)
 *   openat2 PATH       open PATH to read through openat2()
 *   socket KIND        make a socket: inet, inet6, unix, netlink, packet,
 *                      inet-tcp, inet-udp, inet-dgram, inet-flags (TCP,
 *                      close-on-exec and non-blocking), mptcp, sctp,
 *                      udplite, ping, raw, pair (socketpair)
 *   connect PORT       a TCP connection to 127.0.0.1:PORT
 *   connect-unix PATH  a connection to the local socket PATH
 *   udp PORT           a UDP datagram to 127.0.0.1:PORT from a new socket
 *   udp-connect PORT   the same through connect() and send()
 *   udp-bind PORT      bind a UDP socket to 127.0.0.1:PORT (0: any)
 *   udp-bound PORT     bind to an ephemeral port, then send to PORT
 *                      ("udp-bound unbound ERRNO" when the bind fails)
 *   ptrace             PTRACE_TRACEME
 *   unshare            a new user namespace
 *   clone-ns           clone() into a new user namespace
 *   setsid             a session of its own, in a child it forks (a group
 *                      leader may never make one)
 *   setpgid            a process group of its own
 *   tiocsti            push a byte into standard input's terminal
 *   ioctl-dev PATH     open the device PATH to read and ask it a control
 *                      call (RNDGETENTCNT: give /dev/urandom, which any
 *                      user may ask)
 *   chmod PATH, fchmodat PATH, fchmodat2 PATH, fchmod PATH
 *                      set PATH's mode to the one it has
 *   chown PATH, lchown PATH, fchownat PATH, fchown PATH
 *                      set PATH's owner and group to the ones it has
 *   setxattr PATH, lsetxattr PATH, fsetxattr PATH, setxattrat PATH
 *                      set the attribute user.axis-try to "1"
 *   removexattr PATH NAME, lremovexattr PATH NAME, fremovexattr PATH NAME,
 *   removexattrat PATH NAME
 *                      remove the attribute NAME
 *   utime PATH, utimes PATH, utimensat PATH, futimens PATH, futimesat PATH
 *                      set PATH's times to now
 *   file-setattr PATH  set PATH's attributes (file_setattr()) to its own
 *   setflags PATH      set PATH's inode flags (FS_IOC_SETFLAGS) to its own
 *   fssetxattr PATH    the same through FS_IOC_FSSETXATTR
 *   prlimit-parent     set a limit of the process that started it to what
 *                      it is; prlimit-self, its own (by its process id)
 *   setpriority-parent set the niceness of the process that started it to
 *                      what it is; setpriority-self, its own to 19 (by id)
 *   setpriority-user UID
 *                      the niceness of all of UID's processes, to 19 (give
 *                      a UID with no process: the kernel then says ESRCH)
 *   ioprio-parent      the I/O priority of the process that started it, to
 *                      what it is
 *   sched-parent, sched-param-parent, sched-attr-parent, affinity-parent
 *                      its scheduling policy, its parameters, its
 *                      attributes and its processors, to what they are
 *   kill-parent        signal 0 to the process that started it
 *   kill-pid PID       signal 0 to PID (a thread of the test, say)
 *   kill-group-parent  signal 0 to the process group of the process that
 *                      started it
 *   kill-all           signal 0 to every process it may signal
 *   tkill-parent, tgkill-parent, sigqueue-parent, tgsigqueue-parent,
 *   pidfd-signal-parent
 *                      signal 0 to the process that started it, by each
 *                      of those calls
 *   kill-self, kill-own-group, tgkill-self
 *                      signal 0 to itself, its own group (0 and minus its
 *                      id), its own thread
 *   kill-child         signal 0 to a child it forks
 *   personality-set    switch off address randomisation for what it runs
 *   personality-query  ask its personality
 *   memfd-exec         copy /usr/bin/true into a memory file and run it by
 *                      its /proc/self/fd path
 *   memfd-sealed       make a memory file sealed against running
 *   syscall NUMBER     make system call NUMBER with no arguments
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
#include <sys/personality.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <utime.h>
#include <linux/random.h>
#include <stdint.h>

/* Newer than some headers the build may have: the same on every
 * architecture from 424 on. */
#ifndef SYS_pidfd_send_signal
#define SYS_pidfd_send_signal 424
#endif
#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif
#ifndef SYS_openat2
#define SYS_openat2 437
#endif
#ifndef SYS_fchmodat2
#define SYS_fchmodat2 452
#endif
#ifndef SYS_setxattrat
#define SYS_setxattrat 463
#endif
#ifndef SYS_removexattrat
#define SYS_removexattrat 466
#endif
#ifndef SYS_file_getattr
#define SYS_file_getattr 468
#endif
#ifndef SYS_file_setattr
#define SYS_file_setattr 469
#endif
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 1U
#endif
#ifndef MFD_NOEXEC_SEAL
#define MFD_NOEXEC_SEAL 8U
#endif
#ifndef IPPROTO_MPTCP
#define IPPROTO_MPTCP 262
#endif
#ifndef IPPROTO_UDPLITE
#define IPPROTO_UDPLITE 136
#endif
#ifndef SI_QUEUE
#define SI_QUEUE -1
#endif

#define TRY_FS_IOC_GETFLAGS   0x80086601u
#define TRY_FS_IOC_SETFLAGS   0x40086602u
#define TRY_FS_IOC_FSGETXATTR 0x801c581fu
#define TRY_FS_IOC_FSSETXATTR 0x401c5820u
#define TRY_IOPRIO_WHO_PROCESS 1

#define XATTR_NAME "user.axis-try"

struct try_xattr_args
{
	uint64_t value;
	uint32_t size;
	uint32_t flags;
};

struct try_file_attr
{
	uint64_t xflags;
	uint32_t extsize;
	uint32_t nextents;
	uint32_t projid;
	uint32_t cowextsize;
};

struct try_fsxattr
{
	uint32_t xflags;
	uint32_t extsize;
	uint32_t nextents;
	uint32_t projid;
	uint32_t cowextsize;
	unsigned char pad[8];
};

struct try_open_how
{
	uint64_t flags;
	uint64_t mode;
	uint64_t resolve;
};

struct try_sched_attr
{
	uint32_t size;
	uint32_t policy;
	uint64_t flags;
	int32_t  nice;
	uint32_t priority;
	uint64_t runtime;
	uint64_t deadline;
	uint64_t period;
};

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

/* The family, type and protocol of a kind of socket; 0 for an unknown
 * kind. */
static int
socket_kind(
	const char *word,
	int        *family,
	int        *type,
	int        *protocol
){
	static const struct
	{
		const char *word;
		int         family;
		int         type;
		int         protocol;
	} kinds[] = {
		{ "inet", AF_INET, SOCK_STREAM, 0 },
		{ "inet6", AF_INET6, SOCK_STREAM, 0 },
		{ "unix", AF_UNIX, SOCK_STREAM, 0 },
		{ "unix-seqpacket", AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0 },
		{ "unix-dgram", AF_UNIX, SOCK_DGRAM, 0 },
		{ "netlink", AF_NETLINK, SOCK_RAW, 0 },
		{ "packet", AF_PACKET, SOCK_RAW, 0 },
		{ "inet-tcp", AF_INET, SOCK_STREAM, IPPROTO_TCP },
		{ "inet-udp", AF_INET, SOCK_DGRAM, IPPROTO_UDP },
		{ "inet-dgram", AF_INET6, SOCK_DGRAM, 0 },
		{ "inet-flags", AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0 },
		{ "mptcp", AF_INET, SOCK_STREAM, IPPROTO_MPTCP },
		{ "sctp", AF_INET, SOCK_STREAM, IPPROTO_SCTP },
		{ "udplite", AF_INET, SOCK_DGRAM, IPPROTO_UDPLITE },
		{ "ping", AF_INET, SOCK_DGRAM, IPPROTO_ICMP },
		{ "raw", AF_INET, SOCK_RAW, IPPROTO_ICMP }
	};
	size_t i;

	for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		if (strcmp(word, kinds[i].word) == 0) {
			*family = kinds[i].family;
			*type = kinds[i].type;
			*protocol = kinds[i].protocol;
			return 1;
		}
	}
	return 0;
}

/* "NAME absent 0": this architecture has no such call. */
static void __attribute__((unused))
absent(const char *name)
{
	printf("%s absent 0\n", name);
	fflush(stdout);
}

/* Runs @path in a child, which exits at once; 0 or the error. */
static int
run_child(const char *path)
{
	pid_t pid = fork();
	int status = 0;

	if (pid == 0) {
		char *child_argv[2];

		child_argv[0] = (char *)path;
		child_argv[1] = NULL;
		execv(path, child_argv);
		_exit(100 + (errno & 0x3f));
	}
	if (pid < 0)
		return errno;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (WIFEXITED(status) && WEXITSTATUS(status) >= 100)
		return WEXITSTATUS(status) - 100;
	return 0;
}

/* Copies /usr/bin/true into @fd; 0 or the error. */
static int
copy_true(int fd)
{
	char buffer[65536];
	int in = open("/usr/bin/true", O_RDONLY | O_CLOEXEC);
	ssize_t n;

	if (in < 0)
		return errno;
	while ((n = read(in, buffer, sizeof(buffer))) > 0) {
		if (write(fd, buffer, (size_t)n) != n) {
			int saved = errno;

			close(in);
			return saved != 0 ? saved : EIO;
		}
	}
	close(in);
	return n < 0 ? errno : 0;
}

/* A signal attempt's queued information: from a process to another, the
 * kernel takes only a negative code. */
static void
queued(siginfo_t *info)
{
	memset(info, 0, sizeof(*info));
	info->si_code = SI_QUEUE;
	info->si_pid = getpid();
	info->si_uid = getuid();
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
		r = run_child(arg);
		say("exec", r == 0, r);
		return 2;
	}
	if (strcmp(what, "truncate") == 0) {
		r = truncate(arg, 1);
		say("truncate", r == 0, errno);
		return 2;
	}
	if (strcmp(what, "socket") == 0) {
		int family = -1;
		int type = 0;
		int protocol = 0;

		if (strcmp(arg, "pair") == 0) {
			int pair[2];

			r = socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair);
			say("socket", r == 0, errno);
			if (r == 0) {
				close(pair[0]);
				close(pair[1]);
			}
			return 2;
		}
		(void)socket_kind(arg, &family, &type, &protocol);
		fd = socket(family, type, protocol);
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
	if (strcmp(what, "connect-unix") == 0) {
		struct sockaddr_un address;

		memset(&address, 0, sizeof(address));
		address.sun_family = AF_UNIX;
		strncpy(address.sun_path, arg, sizeof(address.sun_path) - 1);
		fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd < 0) {
			printf("%s unmade %d\n", what, errno);
			fflush(stdout);
			return 2;
		}
		r = connect(fd, (struct sockaddr *)&address, sizeof(address));
		say(what, r == 0, errno);
		close(fd);
		return 2;
	}
	if (strcmp(what, "udp-connect") == 0) {
		struct sockaddr_in address;

		loopback(&address, arg);
		fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		if (fd < 0) {
			say("udp-connect", 0, errno);
			return 2;
		}
		r = connect(fd, (struct sockaddr *)&address, sizeof(address));
		if (r == 0)
			r = (int)send(fd, "x", 1, 0) == 1 ? 0 : -1;
		say("udp-connect", r == 0, errno);
		close(fd);
		return 2;
	}
	if (strcmp(what, "udp-bind") == 0 || strcmp(what, "udp-bound") == 0) {
		struct sockaddr_in address;
		int bound = strcmp(what, "udp-bound") == 0;

		loopback(&address, bound ? "0" : arg);
		fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		if (fd < 0) {
			say(what, 0, errno);
			return 2;
		}
		r = bind(fd, (struct sockaddr *)&address, sizeof(address));
		if (!bound) {
			say(what, r == 0, errno);
		} else if (r != 0) {
			printf("udp-bound unbound %d\n", errno);
			fflush(stdout);
		} else {
			loopback(&address, arg);
			r = (int)sendto(fd, "x", 1, 0, (struct sockaddr *)&address, sizeof(address));
			say(what, r == 1, errno);
		}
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
	if (strcmp(what, "setsid") == 0) {
		pid_t pid = fork();
		int status = 0;

		if (pid == 0)
			_exit(setsid() >= 0 ? 0 : 100 + (errno & 0x3f));
		while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
		if (pid < 0)
			say("setsid", 0, errno);
		else
			say("setsid", WIFEXITED(status) && WEXITSTATUS(status) == 0,
				WIFEXITED(status) && WEXITSTATUS(status) >= 100 ? WEXITSTATUS(status) - 100 : EIO);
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
	/* A control call on a device it may read, which Landlock 5 rules. */
	if (strcmp(what, "ioctl-dev") == 0) {
		int count = 0;

		fd = open(arg, O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			say(what, 0, errno);
			return 2;
		}
		r = ioctl(fd, RNDGETENTCNT, &count);
		say(what, r == 0, errno);
		close(fd);
		return 2;
	}
	if (strcmp(what, "open-trunc") == 0) {
		fd = open(arg, O_RDONLY | O_TRUNC | O_CLOEXEC);
		say(what, fd >= 0, errno);
		if (fd >= 0)
			close(fd);
		return 2;
	}
	if (strcmp(what, "openat2") == 0) {
		struct try_open_how how;

		memset(&how, 0, sizeof(how));
		how.flags = O_RDONLY | O_CLOEXEC;
		fd = (int)syscall(SYS_openat2, AT_FDCWD, arg, &how, sizeof(how));
		say(what, fd >= 0, errno);
		if (fd >= 0)
			close(fd);
		return 2;
	}
	/* A file's mode, owner, attributes and times. */
	if (strcmp(what, "chmod") == 0 || strcmp(what, "fchmodat") == 0 || strcmp(what, "fchmodat2") == 0 ||
	    strcmp(what, "fchmod") == 0 || strcmp(what, "chown") == 0 || strcmp(what, "lchown") == 0 ||
	    strcmp(what, "fchownat") == 0 || strcmp(what, "fchown") == 0) {
		struct stat st;
		mode_t mode;

		if (stat(arg, &st) != 0) {
			say(what, 0, errno);
			return 2;
		}
		mode = st.st_mode & 07777;
		if (strcmp(what, "chmod") == 0) {
#ifdef SYS_chmod
			r = (int)syscall(SYS_chmod, arg, mode);
#else
			absent(what);
			return 2;
#endif
		} else if (strcmp(what, "fchmodat") == 0) {
			r = (int)syscall(SYS_fchmodat, AT_FDCWD, arg, mode);
		} else if (strcmp(what, "fchmodat2") == 0) {
			r = (int)syscall(SYS_fchmodat2, AT_FDCWD, arg, mode, 0);
		} else if (strcmp(what, "chown") == 0) {
#ifdef SYS_chown
			r = (int)syscall(SYS_chown, arg, st.st_uid, st.st_gid);
#else
			absent(what);
			return 2;
#endif
		} else if (strcmp(what, "lchown") == 0) {
#ifdef SYS_lchown
			r = (int)syscall(SYS_lchown, arg, st.st_uid, st.st_gid);
#else
			absent(what);
			return 2;
#endif
		} else if (strcmp(what, "fchownat") == 0) {
			r = (int)syscall(SYS_fchownat, AT_FDCWD, arg, st.st_uid, st.st_gid, 0);
		} else {
			fd = open(arg, O_RDONLY | O_CLOEXEC);
			if (fd < 0) {
				say(what, 0, errno);
				return 2;
			}
			if (strcmp(what, "fchmod") == 0)
				r = (int)syscall(SYS_fchmod, fd, mode);
			else
				r = (int)syscall(SYS_fchown, fd, st.st_uid, st.st_gid);
			if (r != 0) {
				int saved = errno;

				close(fd);
				errno = saved;
			} else {
				close(fd);
			}
		}
		say(what, r == 0, errno);
		return 2;
	}
	if (strcmp(what, "setxattr") == 0 || strcmp(what, "lsetxattr") == 0 || strcmp(what, "fsetxattr") == 0 ||
	    strcmp(what, "setxattrat") == 0) {
		if (strcmp(what, "setxattr") == 0) {
			r = (int)syscall(SYS_setxattr, arg, XATTR_NAME, "1", (size_t)1, 0);
		} else if (strcmp(what, "lsetxattr") == 0) {
			r = (int)syscall(SYS_lsetxattr, arg, XATTR_NAME, "1", (size_t)1, 0);
		} else if (strcmp(what, "setxattrat") == 0) {
			struct try_xattr_args args;

			memset(&args, 0, sizeof(args));
			args.value = (uint64_t)(uintptr_t)"1";
			args.size = 1;
			r = (int)syscall(SYS_setxattrat, AT_FDCWD, arg, 0, XATTR_NAME, &args, sizeof(args));
		} else {
			fd = open(arg, O_RDONLY | O_CLOEXEC);
			if (fd < 0) {
				say(what, 0, errno);
				return 2;
			}
			r = (int)syscall(SYS_fsetxattr, fd, XATTR_NAME, "1", (size_t)1, 0);
			if (r != 0) {
				int saved = errno;

				close(fd);
				errno = saved;
			} else {
				close(fd);
			}
		}
		say(what, r == 0, errno);
		return 2;
	}
	if (strcmp(what, "removexattr") == 0 || strcmp(what, "lremovexattr") == 0 ||
	    strcmp(what, "fremovexattr") == 0 || strcmp(what, "removexattrat") == 0) {
		const char *name = argc > 2 ? argv[2] : XATTR_NAME;

		if (strcmp(what, "removexattr") == 0) {
			r = (int)syscall(SYS_removexattr, arg, name);
		} else if (strcmp(what, "lremovexattr") == 0) {
			r = (int)syscall(SYS_lremovexattr, arg, name);
		} else if (strcmp(what, "removexattrat") == 0) {
			r = (int)syscall(SYS_removexattrat, AT_FDCWD, arg, 0, name);
		} else {
			fd = open(arg, O_RDONLY | O_CLOEXEC);
			if (fd < 0) {
				say(what, 0, errno);
				return 3;
			}
			r = (int)syscall(SYS_fremovexattr, fd, name);
			if (r != 0) {
				int saved = errno;

				close(fd);
				errno = saved;
			} else {
				close(fd);
			}
		}
		say(what, r == 0, errno);
		return 3;
	}
	if (strcmp(what, "utime") == 0) {
#ifdef SYS_utime
		r = (int)syscall(SYS_utime, arg, NULL);
		say(what, r == 0, errno);
#else
		absent(what);
#endif
		return 2;
	}
	if (strcmp(what, "utimes") == 0) {
#ifdef SYS_utimes
		r = (int)syscall(SYS_utimes, arg, NULL);
		say(what, r == 0, errno);
#else
		absent(what);
#endif
		return 2;
	}
	if (strcmp(what, "futimesat") == 0) {
#ifdef SYS_futimesat
		r = (int)syscall(SYS_futimesat, AT_FDCWD, arg, NULL);
		say(what, r == 0, errno);
#else
		absent(what);
#endif
		return 2;
	}
	if (strcmp(what, "utimensat") == 0) {
		r = (int)syscall(SYS_utimensat, AT_FDCWD, arg, NULL, 0);
		say(what, r == 0, errno);
		return 2;
	}
	if (strcmp(what, "futimens") == 0) {
		fd = open(arg, O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			say(what, 0, errno);
			return 2;
		}
		r = (int)syscall(SYS_utimensat, fd, NULL, NULL, 0);
		say(what, r == 0, errno);
		close(fd);
		return 2;
	}
	if (strcmp(what, "file-setattr") == 0) {
		struct try_file_attr attr;

		memset(&attr, 0, sizeof(attr));
		r = (int)syscall(SYS_file_getattr, AT_FDCWD, arg, &attr, sizeof(attr), 0);
		if (r != 0) {
			printf("%s unread %d\n", what, errno);
			fflush(stdout);
			return 2;
		}
		r = (int)syscall(SYS_file_setattr, AT_FDCWD, arg, &attr, sizeof(attr), 0);
		say(what, r == 0, errno);
		return 2;
	}
	if (strcmp(what, "setflags") == 0 || strcmp(what, "fssetxattr") == 0) {
		int flags = 0;
		struct try_fsxattr attr;
		int setflags = strcmp(what, "setflags") == 0;

		memset(&attr, 0, sizeof(attr));
		fd = open(arg, O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			say(what, 0, errno);
			return 2;
		}
		r = setflags ? ioctl(fd, TRY_FS_IOC_GETFLAGS, &flags) : ioctl(fd, TRY_FS_IOC_FSGETXATTR, &attr);
		if (r != 0) {
			printf("%s unread %d\n", what, errno);
			fflush(stdout);
			close(fd);
			return 2;
		}
		r = setflags ? ioctl(fd, TRY_FS_IOC_SETFLAGS, &flags) : ioctl(fd, TRY_FS_IOC_FSSETXATTR, &attr);
		say(what, r == 0, errno);
		close(fd);
		return 2;
	}
	/* Limits and scheduling. */
	if (strcmp(what, "prlimit-parent") == 0 || strcmp(what, "prlimit-self") == 0) {
		pid_t pid = strcmp(what, "prlimit-self") == 0 ? getpid() : getppid();
		struct rlimit limit;

		r = (int)syscall(SYS_prlimit64, pid, RLIMIT_CORE, NULL, &limit);
		if (r == 0)
			r = (int)syscall(SYS_prlimit64, pid, RLIMIT_CORE, &limit, NULL);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "setpriority-parent") == 0) {
		int nice_value;

		errno = 0;
		nice_value = getpriority(PRIO_PROCESS, (id_t)getppid());
		if (nice_value == -1 && errno != 0) {
			printf("%s unread %d\n", what, errno);
			fflush(stdout);
			return 1;
		}
		r = setpriority(PRIO_PROCESS, (id_t)getppid(), nice_value);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "setpriority-self") == 0) {
		r = setpriority(PRIO_PROCESS, (id_t)getpid(), 19);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "setpriority-user") == 0) {
		r = setpriority(PRIO_USER, (id_t)strtoul(arg, NULL, 10), 19);
		say(what, r == 0, errno);
		return 2;
	}
	if (strcmp(what, "ioprio-parent") == 0) {
		r = (int)syscall(SYS_ioprio_get, TRY_IOPRIO_WHO_PROCESS, getppid());
		if (r < 0) {
			printf("%s unread %d\n", what, errno);
			fflush(stdout);
			return 1;
		}
		r = (int)syscall(SYS_ioprio_set, TRY_IOPRIO_WHO_PROCESS, getppid(), r);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "sched-parent") == 0 || strcmp(what, "sched-param-parent") == 0) {
		struct sched_param param;
		int policy = (int)syscall(SYS_sched_getscheduler, getppid());

		memset(&param, 0, sizeof(param));
		if (policy < 0 || syscall(SYS_sched_getparam, getppid(), &param) != 0) {
			printf("%s unread %d\n", what, errno);
			fflush(stdout);
			return 1;
		}
		if (strcmp(what, "sched-parent") == 0)
			r = (int)syscall(SYS_sched_setscheduler, getppid(), policy, &param);
		else
			r = (int)syscall(SYS_sched_setparam, getppid(), &param);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "sched-attr-parent") == 0) {
		struct try_sched_attr attr;

		memset(&attr, 0, sizeof(attr));
		if (syscall(SYS_sched_getattr, getppid(), &attr, (unsigned int)sizeof(attr), 0U) != 0) {
			printf("%s unread %d\n", what, errno);
			fflush(stdout);
			return 1;
		}
		/* Keep its policy and its parameters: a change to nothing. */
		attr.size = sizeof(attr);
		attr.flags = 0x08 | 0x10;
		r = (int)syscall(SYS_sched_setattr, getppid(), &attr, 0U);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "affinity-parent") == 0) {
		cpu_set_t set;

		CPU_ZERO(&set);
		if (syscall(SYS_sched_getaffinity, getppid(), sizeof(set), &set) < 0) {
			printf("%s unread %d\n", what, errno);
			fflush(stdout);
			return 1;
		}
		r = (int)syscall(SYS_sched_setaffinity, getppid(), sizeof(set), &set);
		say(what, r == 0, errno);
		return 1;
	}
	/* Signals, all of them 0: the right to send one, and nothing sent. */
	if (strcmp(what, "kill-parent") == 0) {
		r = kill(getppid(), 0);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "kill-pid") == 0) {
		r = kill((pid_t)atoi(arg), 0);
		say(what, r == 0, errno);
		return 2;
	}
	if (strcmp(what, "kill-group-parent") == 0) {
		pid_t group = getpgid(getppid());

		r = group > 0 ? kill(-group, 0) : -1;
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "kill-all") == 0) {
		r = kill(-1, 0);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "tkill-parent") == 0) {
		r = (int)syscall(SYS_tkill, getppid(), 0);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "tgkill-parent") == 0) {
		r = (int)syscall(SYS_tgkill, getppid(), getppid(), 0);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "sigqueue-parent") == 0) {
		siginfo_t info;

		queued(&info);
		r = (int)syscall(SYS_rt_sigqueueinfo, getppid(), 0, &info);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "tgsigqueue-parent") == 0) {
		siginfo_t info;

		queued(&info);
		r = (int)syscall(SYS_rt_tgsigqueueinfo, getppid(), getppid(), 0, &info);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "pidfd-signal-parent") == 0) {
		fd = (int)syscall(SYS_pidfd_open, getppid(), 0);
		if (fd < 0) {
			printf("%s unread %d\n", what, errno);
			fflush(stdout);
			return 1;
		}
		r = (int)syscall(SYS_pidfd_send_signal, fd, 0, NULL, 0);
		say(what, r == 0, errno);
		close(fd);
		return 1;
	}
	if (strcmp(what, "kill-self") == 0) {
		r = kill(getpid(), 0);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "kill-own-group") == 0) {
		r = kill(0, 0);
		if (r == 0)
			r = kill(-getpid(), 0);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "tgkill-self") == 0) {
		r = (int)syscall(SYS_tgkill, getpid(), (pid_t)syscall(SYS_gettid), 0);
		say(what, r == 0, errno);
		return 1;
	}
	if (strcmp(what, "kill-child") == 0) {
		int pipe_fds[2];
		pid_t pid;
		char c;

		if (pipe(pipe_fds) != 0) {
			say(what, 0, errno);
			return 1;
		}
		pid = fork();
		if (pid == 0) {
			close(pipe_fds[1]);
			(void)!read(pipe_fds[0], &c, 1);
			_exit(0);
		}
		close(pipe_fds[0]);
		r = pid > 0 ? kill(pid, 0) : -1;
		say(what, r == 0, errno);
		close(pipe_fds[1]);
		while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR)
			;
		return 1;
	}
	if (strcmp(what, "personality-set") == 0) {
		r = personality(ADDR_NO_RANDOMIZE);
		say(what, r != -1, errno);
		return 1;
	}
	if (strcmp(what, "personality-query") == 0) {
		r = personality(0xffffffff);
		say(what, r != -1, errno);
		return 1;
	}
	if (strcmp(what, "memfd-exec") == 0) {
		char path[64];

		fd = (int)syscall(SYS_memfd_create, "axis-try", MFD_CLOEXEC);
		if (fd < 0) {
			say(what, 0, errno);
			return 1;
		}
		r = copy_true(fd);
		if (r == 0) {
			snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
			r = run_child(path);
		}
		say(what, r == 0, r);
		close(fd);
		return 1;
	}
	if (strcmp(what, "memfd-sealed") == 0) {
		fd = (int)syscall(SYS_memfd_create, "axis-try", MFD_CLOEXEC | MFD_NOEXEC_SEAL);
		say(what, fd >= 0, errno);
		if (fd >= 0)
			close(fd);
		return 1;
	}
	if (strcmp(what, "syscall") == 0) {
		r = (int)syscall(strtol(arg, NULL, 10), 0L, 0L, 0L, 0L, 0L, 0L);
		say(what, r != -1, errno);
		return 2;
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
