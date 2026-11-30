/*
 * axis-sandbox.c - the sandbox around the helper programs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * design.md of sandbox-helper-programs says why each rule is there.  The
 * Landlock values are written here rather than taken from <linux/landlock.h>:
 * they are the kernel's stable interface, and the build image's headers are
 * older than the kernels Axis runs on.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "probe/axis-sandbox.h"
#include "probe/axis-probe-run.h"

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stddef.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>

/* ── The kernel's interfaces ────────────────────────────────────── */

#ifndef SYS_landlock_create_ruleset
#define SYS_landlock_create_ruleset 444
#endif
#ifndef SYS_landlock_add_rule
#define SYS_landlock_add_rule 445
#endif
#ifndef SYS_landlock_restrict_self
#define SYS_landlock_restrict_self 446
#endif

#define LL_CREATE_RULESET_VERSION  (1u << 0)
#define LL_RULE_PATH_BENEATH       1
#define LL_RULE_NET_PORT           2

#define LL_FS_EXECUTE       (G_GUINT64_CONSTANT(1) << 0)
#define LL_FS_WRITE_FILE    (G_GUINT64_CONSTANT(1) << 1)
#define LL_FS_READ_FILE     (G_GUINT64_CONSTANT(1) << 2)
#define LL_FS_READ_DIR      (G_GUINT64_CONSTANT(1) << 3)
#define LL_FS_REMOVE_DIR    (G_GUINT64_CONSTANT(1) << 4)
#define LL_FS_REMOVE_FILE   (G_GUINT64_CONSTANT(1) << 5)
#define LL_FS_MAKE_DIR      (G_GUINT64_CONSTANT(1) << 7)
#define LL_FS_MAKE_REG      (G_GUINT64_CONSTANT(1) << 8)
#define LL_FS_ABI1          ((G_GUINT64_CONSTANT(1) << 13) - 1)
#define LL_FS_REFER         (G_GUINT64_CONSTANT(1) << 13)
#define LL_FS_TRUNCATE      (G_GUINT64_CONSTANT(1) << 14)
#define LL_FS_IOCTL_DEV     (G_GUINT64_CONSTANT(1) << 15)
#define LL_FS_RESOLVE_UNIX  (G_GUINT64_CONSTANT(1) << 16)

/* What a rule on a file (not a folder) may carry. */
#define LL_FS_FILE_RIGHTS   (LL_FS_EXECUTE | LL_FS_WRITE_FILE | LL_FS_READ_FILE | LL_FS_TRUNCATE | LL_FS_IOCTL_DEV)

#define LL_NET_BIND_TCP          (G_GUINT64_CONSTANT(1) << 0)
#define LL_NET_CONNECT_TCP       (G_GUINT64_CONSTANT(1) << 1)
#define LL_NET_BIND_UDP          (G_GUINT64_CONSTANT(1) << 2)
#define LL_NET_CONNECT_SEND_UDP  (G_GUINT64_CONSTANT(1) << 3)

#define LL_SCOPE_ABSTRACT_UNIX   (G_GUINT64_CONSTANT(1) << 0)
#define LL_SCOPE_SIGNAL          (G_GUINT64_CONSTANT(1) << 1)

struct ll_ruleset_attr
{
	guint64 handled_access_fs;
	guint64 handled_access_net;
	guint64 scoped;
};

struct ll_path_beneath
{
	guint64 allowed_access;
	gint32  parent_fd;
} __attribute__((packed));

struct ll_net_port
{
	guint64 allowed_access;
	guint64 port;
};

/* The rights of each kind of grant. */
#define READ_RUN    (LL_FS_READ_FILE | LL_FS_READ_DIR | LL_FS_EXECUTE)
#define READ_ONLY   (LL_FS_READ_FILE | LL_FS_READ_DIR)
#define READ_WRITE  (LL_FS_READ_FILE | LL_FS_READ_DIR | LL_FS_WRITE_FILE | LL_FS_TRUNCATE | LL_FS_MAKE_REG | \
                     LL_FS_MAKE_DIR | LL_FS_REMOVE_FILE | LL_FS_REMOVE_DIR | LL_FS_REFER)
#define DEVICE      (LL_FS_READ_FILE | LL_FS_READ_DIR | LL_FS_WRITE_FILE | LL_FS_IOCTL_DEV)

#if defined(__x86_64__) && !defined(__ILP32__)
#define FILTER_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__) && !defined(__ILP32__)
#define FILTER_ARCH AUDIT_ARCH_AARCH64
#endif

#ifndef SECCOMP_RET_KILL_PROCESS
#define SECCOMP_RET_KILL_PROCESS 0x80000000U
#endif

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define ARG_LOW(i) ((guint32)(offsetof(struct seccomp_data, args) + 8 * (i)))
#else
#define ARG_LOW(i) ((guint32)(offsetof(struct seccomp_data, args) + 8 * (i) + 4))
#endif

#ifndef CLONE_NEWCGROUP
#define CLONE_NEWCGROUP 0x02000000
#endif

#define NEW_NAMESPACES (CLONE_NEWNS | CLONE_NEWCGROUP | CLONE_NEWUTS | CLONE_NEWIPC | CLONE_NEWUSER | \
                        CLONE_NEWPID | CLONE_NEWNET)

/* Descriptors made here for the child stay at or above this, so that the
 * child's own descriptors (3, 4 and the extra ones from 5, axis-probe-run.h)
 * never land on one: GLib puts those in place over whatever has their
 * numbers before the child applies its sandbox. */
#define FIRST_PRIVATE_FD 32
G_STATIC_ASSERT(FIRST_PRIVATE_FD >= AXIS_PROBE_RUN_FIRST_EXTRA_FD + AXIS_PROBE_RUN_MAX_EXTRA_FDS);

/* The steps of the child's side, as its status pipe reports them. */
enum
{
	STEP_NO_NEW_PRIVS = 1,
	STEP_PROC_RULE,
	STEP_LANDLOCK,
	STEP_FILTER
};

/* ── State ──────────────────────────────────────────────────────── */

static AxisSandboxSupport support;
static GOnce support_once = G_ONCE_INIT;
static gint hidden;	/* atomic: layers a test took away */
static gint mode = AXIS_SANDBOX_BEST_EFFORT;	/* atomic */

static GMutex refusal_lock;
static guint64 refusal_count;	/* (refusal_lock) */
static gint64 refusal_last_us;	/* (refusal_lock) */
static gchar *refusal_last;	/* (refusal_lock) */

/* ── The system-call filter ─────────────────────────────────────── */

#define FILTER_MAX 512

typedef struct
{
	struct sock_filter code[FILTER_MAX];
	guint              n;
	gboolean           overflow;
	struct sock_fprog  program;
} Filter;

static Filter filter_plain;	/* no network */
static Filter filter_network;	/* yt-dlp's */
static GOnce filter_once = G_ONCE_INIT;

#ifdef FILTER_ARCH
/* Refused with EPERM, whatever the arguments. */
static const guint32 denied_calls[] = {
	/* Another process's memory, descriptors or state. */
#ifdef __NR_ptrace
	__NR_ptrace,
#endif
#ifdef __NR_process_vm_readv
	__NR_process_vm_readv,
#endif
#ifdef __NR_process_vm_writev
	__NR_process_vm_writev,
#endif
#ifdef __NR_process_madvise
	__NR_process_madvise,
#endif
#ifdef __NR_kcmp
	__NR_kcmp,
#endif
#ifdef __NR_pidfd_getfd
	__NR_pidfd_getfd,
#endif
#ifdef __NR_pidfd_send_signal
	__NR_pidfd_send_signal,
#endif
#ifdef __NR_migrate_pages
	__NR_migrate_pages,
#endif
#ifdef __NR_move_pages
	__NR_move_pages,
#endif
	/* Mounts and namespaces. */
#ifdef __NR_mount
	__NR_mount,
#endif
#ifdef __NR_umount2
	__NR_umount2,
#endif
#ifdef __NR_pivot_root
	__NR_pivot_root,
#endif
#ifdef __NR_chroot
	__NR_chroot,
#endif
#ifdef __NR_move_mount
	__NR_move_mount,
#endif
#ifdef __NR_open_tree
	__NR_open_tree,
#endif
#ifdef __NR_open_tree_attr
	__NR_open_tree_attr,
#endif
#ifdef __NR_fsopen
	__NR_fsopen,
#endif
#ifdef __NR_fsconfig
	__NR_fsconfig,
#endif
#ifdef __NR_fsmount
	__NR_fsmount,
#endif
#ifdef __NR_fspick
	__NR_fspick,
#endif
#ifdef __NR_mount_setattr
	__NR_mount_setattr,
#endif
#ifdef __NR_listmount
	__NR_listmount,
#endif
#ifdef __NR_statmount
	__NR_statmount,
#endif
#ifdef __NR_unshare
	__NR_unshare,
#endif
#ifdef __NR_setns
	__NR_setns,
#endif
	/* The kernel itself. */
#ifdef __NR_init_module
	__NR_init_module,
#endif
#ifdef __NR_finit_module
	__NR_finit_module,
#endif
#ifdef __NR_delete_module
	__NR_delete_module,
#endif
#ifdef __NR_kexec_load
	__NR_kexec_load,
#endif
#ifdef __NR_kexec_file_load
	__NR_kexec_file_load,
#endif
#ifdef __NR_bpf
	__NR_bpf,
#endif
#ifdef __NR_perf_event_open
	__NR_perf_event_open,
#endif
#ifdef __NR_userfaultfd
	__NR_userfaultfd,
#endif
#ifdef __NR_io_uring_setup
	__NR_io_uring_setup,
#endif
#ifdef __NR_io_uring_enter
	__NR_io_uring_enter,
#endif
#ifdef __NR_io_uring_register
	__NR_io_uring_register,
#endif
#ifdef __NR_keyctl
	__NR_keyctl,
#endif
#ifdef __NR_add_key
	__NR_add_key,
#endif
#ifdef __NR_request_key
	__NR_request_key,
#endif
#ifdef __NR_iopl
	__NR_iopl,
#endif
#ifdef __NR_ioperm
	__NR_ioperm,
#endif
#ifdef __NR_modify_ldt
	__NR_modify_ldt,
#endif
#ifdef __NR_uselib
	__NR_uselib,
#endif
#ifdef __NR_quotactl
	__NR_quotactl,
#endif
#ifdef __NR_quotactl_fd
	__NR_quotactl_fd,
#endif
#ifdef __NR_swapon
	__NR_swapon,
#endif
#ifdef __NR_swapoff
	__NR_swapoff,
#endif
#ifdef __NR_reboot
	__NR_reboot,
#endif
#ifdef __NR_acct
	__NR_acct,
#endif
#ifdef __NR_syslog
	__NR_syslog,
#endif
#ifdef __NR_vhangup
	__NR_vhangup,
#endif
#ifdef __NR_sethostname
	__NR_sethostname,
#endif
#ifdef __NR_setdomainname
	__NR_setdomainname,
#endif
#ifdef __NR_settimeofday
	__NR_settimeofday,
#endif
#ifdef __NR_clock_settime
	__NR_clock_settime,
#endif
#ifdef __NR_lookup_dcookie
	__NR_lookup_dcookie,
#endif
#ifdef __NR_nfsservctl
	__NR_nfsservctl,
#endif
#ifdef __NR__sysctl
	__NR__sysctl,
#endif
#ifdef __NR_fanotify_init
	__NR_fanotify_init,
#endif
	/* Ways around the file system rules: a handle opens a file without its
	 * path, and truncate() by name needs Landlock ABI 3 to be ruled. */
#ifdef __NR_open_by_handle_at
	__NR_open_by_handle_at,
#endif
#ifdef __NR_name_to_handle_at
	__NR_name_to_handle_at,
#endif
#ifdef __NR_truncate
	__NR_truncate,
#endif
	/* Leaving the process group that a time limit kills whole. */
#ifdef __NR_setsid
	__NR_setsid,
#endif
#ifdef __NR_setpgid
	__NR_setpgid,
#endif
};

/* The calls whose first argument is the process to signal. */
static const guint32 signal_calls[] = {
#ifdef __NR_kill
	__NR_kill,
#endif
#ifdef __NR_tkill
	__NR_tkill,
#endif
#ifdef __NR_tgkill
	__NR_tgkill,
#endif
#ifdef __NR_rt_sigqueueinfo
	__NR_rt_sigqueueinfo,
#endif
#ifdef __NR_rt_tgsigqueueinfo
	__NR_rt_tgsigqueueinfo,
#endif
};
#endif /* FILTER_ARCH */

static void
put(
	Filter  *f,
	guint16  code,
	guint8   jt,
	guint8   jf,
	guint32  k
){
	if (f->n >= FILTER_MAX) {
		f->overflow = TRUE;
		return;
	}
	f->code[f->n].code = code;
	f->code[f->n].jt = jt;
	f->code[f->n].jf = jf;
	f->code[f->n].k = k;
	f->n++;
}

#define LOAD(f, offset)      put((f), BPF_LD | BPF_W | BPF_ABS, 0, 0, (offset))
#define JEQ(f, value, t, e)  put((f), BPF_JMP | BPF_JEQ | BPF_K, (t), (e), (value))
#define RET(f, value)        put((f), BPF_RET | BPF_K, 0, 0, (value))
#define ERRNO(e)             (SECCOMP_RET_ERRNO | ((guint32)(e) & SECCOMP_RET_DATA))

#ifdef FILTER_ARCH
static void
build_filter(
	Filter   *f,
	gboolean  network,
	guint32   parent,
	guint32   group
){
	guint i;

	memset(f, 0, sizeof(*f));
	/* Another architecture's calls have other numbers: none is let through. */
	LOAD(f, (guint32)offsetof(struct seccomp_data, arch));
	JEQ(f, FILTER_ARCH, 1, 0);
	RET(f, SECCOMP_RET_KILL_PROCESS);
	LOAD(f, (guint32)offsetof(struct seccomp_data, nr));
#ifdef __x86_64__
	/* The x32 calls are this architecture's with a bit set. */
	put(f, BPF_JMP | BPF_JGE | BPF_K, 0, 1, 0x40000000u);
	RET(f, ERRNO(ENOSYS));
#endif
	for (i = 0; i < G_N_ELEMENTS(denied_calls); i++) {
		JEQ(f, denied_calls[i], 0, 1);
		RET(f, ERRNO(EPERM));
	}
#ifdef __NR_clone3
	/* Its flags are in memory, where a filter cannot look: "not here", so
	 * that the C library falls back to clone(). */
	JEQ(f, __NR_clone3, 0, 1);
	RET(f, ERRNO(ENOSYS));
#endif
	/* clone(): a thread or a process, never a namespace. */
	JEQ(f, __NR_clone, 0, 4);
	LOAD(f, ARG_LOW(0));
	put(f, BPF_JMP | BPF_JSET | BPF_K, 0, 1, NEW_NAMESPACES);
	RET(f, ERRNO(EPERM));
	RET(f, SECCOMP_RET_ALLOW);
	/* ioctl(): not the two that push input into a terminal. */
	JEQ(f, __NR_ioctl, 0, 5);
	LOAD(f, ARG_LOW(1));
	JEQ(f, TIOCSTI, 1, 0);
	JEQ(f, TIOCLINUX, 0, 1);
	RET(f, ERRNO(EPERM));
	RET(f, SECCOMP_RET_ALLOW);
	/* No signal to the process that started it, its group, or everyone. */
	for (i = 0; i < G_N_ELEMENTS(signal_calls); i++) {
		JEQ(f, signal_calls[i], 0, 7);
		LOAD(f, ARG_LOW(0));
		JEQ(f, parent, 4, 0);
		JEQ(f, (guint32)(-(gint32)parent), 3, 0);
		JEQ(f, (guint32)(-(gint32)group), 2, 0);
		JEQ(f, 0xffffffffu, 1, 0);
		RET(f, SECCOMP_RET_ALLOW);
		RET(f, ERRNO(EPERM));
	}
	/* Sockets: none without the network; with it, local, IP and the
	 * routing table's netlink (which the C library reads for name lookups). */
	if (!network) {
		JEQ(f, __NR_socket, 0, 1);
		RET(f, ERRNO(EACCES));
	} else {
		JEQ(f, __NR_socket, 0, 9);
		LOAD(f, ARG_LOW(0));
		JEQ(f, AF_UNIX, 6, 0);
		JEQ(f, AF_INET, 5, 0);
		JEQ(f, AF_INET6, 4, 0);
		JEQ(f, AF_NETLINK, 0, 2);
		LOAD(f, ARG_LOW(2));
		JEQ(f, 0, 1, 0);	/* NETLINK_ROUTE */
		RET(f, ERRNO(EACCES));
		RET(f, SECCOMP_RET_ALLOW);
	}
	RET(f, SECCOMP_RET_ALLOW);
	f->program.len = (unsigned short)f->n;
	f->program.filter = f->code;
}
#endif

static gpointer
build_filters(gpointer data)
{
#ifdef FILTER_ARCH
	guint32 parent = (guint32)getpid();
	guint32 group = (guint32)getpgrp();

	build_filter(&filter_plain, FALSE, parent, group);
	build_filter(&filter_network, TRUE, parent, group);
#endif
	return NULL;
}

/* The filter for a profile, or NULL where none can be written. */
static const struct sock_fprog *
get_filter(gboolean network)
{
	const Filter *f;

	g_once(&filter_once, build_filters, NULL);
	f = network ? &filter_network : &filter_plain;
	if (f->n == 0 || f->overflow)
		return NULL;
	return &f->program;
}

/* ── What the machine offers ────────────────────────────────────── */

static const gchar *
landlock_reason(gint error_number)
{
	switch (error_number) {
	case ENOSYS:
		return "not in this kernel (Landlock needs Linux 5.13 or later, built with it)";
	case EOPNOTSUPP:
		return "in this kernel but switched off when it started (landlock is not in its lsm= list)";
	case EPERM:
	case EACCES:
		return "refused by a system-call filter around Axis (a container runtime's seccomp profile that does not "
			"know the Landlock calls)";
	case E2BIG:
		return "refused: Axis already runs inside 16 Landlock sandboxes, the most there can be";
	default:
		return "not usable here";
	}
}

static const gchar *
seccomp_reason(gint error_number)
{
	switch (error_number) {
	case EINVAL:
		return "not in this kernel (it needs CONFIG_SECCOMP_FILTER)";
	case EPERM:
	case EACCES:
		return "refused by a system-call filter around Axis";
	case ENOMEM:
		return "refused: there are too many filters around Axis already";
	default:
		return "not usable here";
	}
}

static guint
layers_of_abi(gint abi)
{
	guint layers = 0;

	if (abi >= 1)
		layers |= AXIS_SANDBOX_LAYER_FILES;
	if (abi >= 4)
		layers |= AXIS_SANDBOX_LAYER_TCP;
	if (abi >= 5)
		layers |= AXIS_SANDBOX_LAYER_DEVICE_CALLS;
	if (abi >= 6)
		layers |= AXIS_SANDBOX_LAYER_SCOPES;
	if (abi >= 9)
		layers |= AXIS_SANDBOX_LAYER_UNIX_SOCKETS;
	if (abi >= 10)
		layers |= AXIS_SANDBOX_LAYER_UDP;
	return layers;
}

/* Reads exactly @length bytes, or fewer at the end. */
static gssize
read_all(
	gint     fd,
	gpointer buffer,
	gsize    length
){
	gsize got = 0;

	while (got < length) {
		gssize n = read(fd, (guint8 *)buffer + got, length - got);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		got += (gsize)n;
	}
	return (gssize)got;
}

/*
 * Tries every layer in a child that exits at once, as the children of the
 * runs will (a container's own filter can refuse what the kernel has).  The
 * child makes system calls only.
 */
static void
trial(AxisSandboxSupport *s)
{
	const struct sock_fprog *filter = s->seccomp ? get_filter(FALSE) : NULL;
	gint answers[3] = { 0, 0, 0 };
	gint fds[2];
	gint ruleset = -1;
	pid_t pid;

	if (s->landlock_abi > 0) {
		struct ll_ruleset_attr attr;

		memset(&attr, 0, sizeof(attr));
		attr.handled_access_fs = LL_FS_READ_FILE;
		ruleset = (gint)syscall(SYS_landlock_create_ruleset, &attr, sizeof(guint64), 0);
		if (ruleset < 0) {
			s->landlock_problem = landlock_reason(errno);
			s->landlock_abi = 0;
		}
	}
	if (pipe2(fds, O_CLOEXEC) != 0) {
		answers[0] = answers[1] = answers[2] = errno;
	} else {
		pid = fork();
		if (pid == 0) {
			gint results[3] = { 0, 0, 0 };

			if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
				results[0] = errno != 0 ? errno : EINVAL;
			if (ruleset >= 0 && syscall(SYS_landlock_restrict_self, ruleset, 0) != 0)
				results[1] = errno != 0 ? errno : EINVAL;
			if (filter != NULL && prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, filter, 0, 0) != 0)
				results[2] = errno != 0 ? errno : EINVAL;
			(void)!write(fds[1], results, sizeof(results));
			_exit(0);
		}
		close(fds[1]);
		if (pid < 0 || read_all(fds[0], answers, sizeof(answers)) != (gssize)sizeof(answers))
			answers[0] = answers[1] = answers[2] = pid < 0 ? errno : EIO;
		close(fds[0]);
		if (pid > 0) {
			int status;

			while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
				;
		}
	}
	if (ruleset >= 0)
		close(ruleset);

	if (answers[0] != 0)
		s->no_new_privs = FALSE;
	if (answers[1] != 0 && s->landlock_abi > 0) {
		s->landlock_abi = 0;
		s->landlock_problem = landlock_reason(answers[1]);
	}
	if (answers[2] != 0 && s->seccomp) {
		s->seccomp = FALSE;
		s->seccomp_problem = seccomp_reason(answers[2]);
	}
}

static gpointer
detect(gpointer data)
{
	AxisSandboxSupport *s = &support;
	long abi;

	memset(s, 0, sizeof(*s));
	s->no_new_privs = TRUE;
	s->no_new_privs_inherited = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1;
	abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LL_CREATE_RULESET_VERSION);
	if (abi < 0) {
		s->landlock_problem = landlock_reason(errno);
		abi = 0;
	}
	s->landlock_abi = (gint)MIN(abi, 255);
#ifdef FILTER_ARCH
	s->seccomp = TRUE;
#else
	s->seccomp_problem = "not written for this processor architecture (only x86-64 and ARM64)";
#endif
	trial(s);

	s->layers = layers_of_abi(s->landlock_abi);
	if (s->seccomp)
		s->layers |= AXIS_SANDBOX_LAYER_SYSCALLS;
	if (s->no_new_privs)
		s->layers |= AXIS_SANDBOX_LAYER_NO_NEW_PRIVS;
	else
		/* Without it, both need a privilege the helpers do not have. */
		s->layers = 0;
	return NULL;
}

void
axis_sandbox_get_support(AxisSandboxSupport *out)
{
	guint gone;

	g_return_if_fail(out != NULL);

	g_once(&support_once, detect, NULL);
	*out = support;
	gone = (guint)g_atomic_int_get(&hidden);
	if (gone == 0)
		return;
	if ((gone & AXIS_SANDBOX_LAYER_NO_NEW_PRIVS) != 0)
		gone = AXIS_SANDBOX_LAYERS_ALL;
	if ((gone & AXIS_SANDBOX_LAYER_FILES) != 0)
		gone |= layers_of_abi(255);
	out->layers &= ~gone;
	if ((gone & AXIS_SANDBOX_LAYER_NO_NEW_PRIVS) != 0)
		out->no_new_privs = FALSE;
	if ((gone & AXIS_SANDBOX_LAYER_FILES) != 0 && out->landlock_abi > 0) {
		out->landlock_abi = 0;
		out->landlock_problem = "taken away by a test";
	}
	if ((gone & AXIS_SANDBOX_LAYER_SYSCALLS) != 0 && out->seccomp) {
		out->seccomp = FALSE;
		out->seccomp_problem = "taken away by a test";
	}
}

void
axis_sandbox_test_hide(guint layers)
{
	g_atomic_int_set(&hidden, (gint)(layers & AXIS_SANDBOX_LAYERS_ALL));
}

/* ── The mode ───────────────────────────────────────────────────── */

void
axis_sandbox_set_mode(AxisSandboxMode value)
{
	gint was;

	g_return_if_fail(value == AXIS_SANDBOX_ENFORCE || value == AXIS_SANDBOX_BEST_EFFORT || value == AXIS_SANDBOX_OFF);

	was = g_atomic_int_get(&mode);
	g_atomic_int_set(&mode, (gint)value);
	if (was == (gint)value)
		return;
	/* The refusals counted are of the mode that is gone. */
	g_mutex_lock(&refusal_lock);
	refusal_count = 0;
	refusal_last_us = 0;
	g_clear_pointer(&refusal_last, g_free);
	g_mutex_unlock(&refusal_lock);
}

AxisSandboxMode
axis_sandbox_get_mode(void)
{
	return (AxisSandboxMode)g_atomic_int_get(&mode);
}

const gchar *
axis_sandbox_mode_to_string(AxisSandboxMode value)
{
	switch (value) {
	case AXIS_SANDBOX_ENFORCE:
		return "enforce";
	case AXIS_SANDBOX_OFF:
		return "off";
	case AXIS_SANDBOX_BEST_EFFORT:
	default:
		return "best_effort";
	}
}

gboolean
axis_sandbox_mode_parse(
	const gchar     *text,
	AxisSandboxMode *value
){
	if (g_strcmp0(text, "enforce") == 0)
		*value = AXIS_SANDBOX_ENFORCE;
	else if (g_strcmp0(text, "best_effort") == 0)
		*value = AXIS_SANDBOX_BEST_EFFORT;
	else if (g_strcmp0(text, "off") == 0)
		*value = AXIS_SANDBOX_OFF;
	else
		return FALSE;
	return TRUE;
}

guint
axis_sandbox_get_active(void)
{
	AxisSandboxSupport s;

	if (axis_sandbox_get_mode() == AXIS_SANDBOX_OFF)
		return 0;
	axis_sandbox_get_support(&s);
	return s.layers;
}

guint
axis_sandbox_get_missing_required(void)
{
	AxisSandboxSupport s;

	axis_sandbox_get_support(&s);
	return AXIS_SANDBOX_REQUIRED & ~s.layers;
}

static const struct
{
	guint        layer;
	const gchar *word;
	const gchar *text;
} layer_names[] = {
	{ AXIS_SANDBOX_LAYER_NO_NEW_PRIVS, "no_new_privs", "no new privileges" },
	{ AXIS_SANDBOX_LAYER_FILES, "files", "the file system rules (Landlock)" },
	{ AXIS_SANDBOX_LAYER_SYSCALLS, "system_calls", "the system-call filter (seccomp)" },
	{ AXIS_SANDBOX_LAYER_TCP, "tcp", "the TCP port rules (Landlock 4)" },
	{ AXIS_SANDBOX_LAYER_DEVICE_CALLS, "device_calls", "the device control rules (Landlock 5)" },
	{ AXIS_SANDBOX_LAYER_SCOPES, "scopes", "the signal and abstract socket rules (Landlock 6)" },
	{ AXIS_SANDBOX_LAYER_UNIX_SOCKETS, "unix_sockets", "the local socket rules (Landlock 9)" },
	{ AXIS_SANDBOX_LAYER_UDP, "udp", "the UDP port rules (Landlock 10)" }
};

const gchar *
axis_sandbox_layer_describe(guint layer)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(layer_names); i++) {
		if (layer_names[i].layer == layer)
			return layer_names[i].text;
	}
	return "an unknown layer";
}

const gchar *
axis_sandbox_layer_word(guint layer)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(layer_names); i++) {
		if (layer_names[i].layer == layer)
			return layer_names[i].word;
	}
	return NULL;
}

guint
axis_sandbox_layer_from_word(const gchar *word)
{
	guint i;

	for (i = 0; word != NULL && i < G_N_ELEMENTS(layer_names); i++) {
		if (strcmp(layer_names[i].word, word) == 0)
			return layer_names[i].layer;
	}
	return 0;
}

gchar *
axis_sandbox_layers_to_words(guint layers)
{
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(layer_names); i++) {
		if ((layers & layer_names[i].layer) == 0)
			continue;
		if (out->len > 0)
			g_string_append_c(out, ',');
		g_string_append(out, layer_names[i].word);
	}
	return g_string_free(out, FALSE);
}

gboolean
axis_sandbox_layers_from_words(
	const gchar *text,
	guint       *layers
){
	g_auto(GStrv) words = NULL;
	guint i;

	*layers = 0;
	if (text == NULL || text[0] == '\0')
		return text != NULL;
	words = g_strsplit(text, ",", -1);
	for (i = 0; words[i] != NULL; i++) {
		guint layer = axis_sandbox_layer_from_word(words[i]);

		if (layer == 0 || (*layers & layer) != 0)
			return FALSE;
		*layers |= layer;
	}
	return TRUE;
}

/* Why a layer is missing here, from what the support says. */
static const gchar *
missing_reason(
	const AxisSandboxSupport *s,
	guint                     layer
){
	if (layer == AXIS_SANDBOX_LAYER_NO_NEW_PRIVS)
		return "the kernel refused it";
	if (layer == AXIS_SANDBOX_LAYER_SYSCALLS)
		return s->seccomp_problem != NULL ? s->seccomp_problem : "not usable here";
	if (s->landlock_abi == 0)
		return s->landlock_problem != NULL ? s->landlock_problem : "not usable here";
	return "this kernel's Landlock is older";
}

gchar *
axis_sandbox_describe(void)
{
	AxisSandboxSupport s;
	AxisSandboxMode m = axis_sandbox_get_mode();
	GString *out = g_string_new("helper programs' sandbox: ");
	gboolean first = TRUE;
	guint i;

	axis_sandbox_get_support(&s);
	g_string_append(out, m == AXIS_SANDBOX_ENFORCE ? "enforced" : m == AXIS_SANDBOX_OFF ? "off" : "best effort");
	if (s.landlock_abi > 0)
		g_string_append_printf(out, " (Landlock ABI %d)", s.landlock_abi);
	if (m != AXIS_SANDBOX_OFF) {
		g_string_append(out, "; applied:");
		for (i = 0; i < G_N_ELEMENTS(layer_names); i++) {
			if ((s.layers & layer_names[i].layer) == 0)
				continue;
			g_string_append_printf(out, "%s %s", first ? "" : ",", layer_names[i].text);
			first = FALSE;
		}
		if (first)
			g_string_append(out, " nothing");
	}
	first = TRUE;
	for (i = 0; i < G_N_ELEMENTS(layer_names); i++) {
		if ((s.layers & layer_names[i].layer) != 0)
			continue;
		g_string_append_printf(out, "%s %s (%s)", first ? "; not available here:" : ",", layer_names[i].text,
			missing_reason(&s, layer_names[i].layer));
		first = FALSE;
	}
	if (m == AXIS_SANDBOX_ENFORCE && (AXIS_SANDBOX_REQUIRED & ~s.layers) != 0)
		g_string_append(out, "; no helper program is run until they are");
	else if (m == AXIS_SANDBOX_BEST_EFFORT && (AXIS_SANDBOX_REQUIRED & ~s.layers) != 0)
		g_string_append(out, "; helper programs run without them");
	return g_string_free(out, FALSE);
}

gboolean
axis_sandbox_argv_uses_gpu(const gchar *const *argv)
{
	static const gchar *const options[] = { "-hwaccel", "-hwaccel_device", "-vaapi_device", "-init_hw_device",
		"-filter_hw_device", "-qsv_device" };
	static const gchar *const suffixes[] = { "_nvenc", "_vaapi", "_qsv", "_cuvid", "_vulkan", "_amf" };
	guint i;
	guint k;

	for (i = 0; argv != NULL && argv[i] != NULL; i++) {
		for (k = 0; k < G_N_ELEMENTS(options); k++) {
			if (strcmp(argv[i], options[k]) == 0)
				return TRUE;
		}
		for (k = 0; k < G_N_ELEMENTS(suffixes); k++) {
			if (g_str_has_suffix(argv[i], suffixes[k]))
				return TRUE;
		}
		if (strstr(argv[i], "hwupload") != NULL)
			return TRUE;
	}
	return FALSE;
}

GPtrArray *
axis_sandbox_command_join(
	const gchar *const *first,
	const gchar *const *second
){
	GPtrArray *words = g_ptr_array_new();
	guint i;

	for (i = 0; first != NULL && first[i] != NULL; i++)
		g_ptr_array_add(words, (gpointer)first[i]);
	for (i = 0; second != NULL && second[i] != NULL; i++)
		g_ptr_array_add(words, (gpointer)second[i]);
	g_ptr_array_add(words, NULL);
	return words;
}

/* ── Refusals ───────────────────────────────────────────────────── */

static void
count_refusal(const gchar *reason)
{
	g_mutex_lock(&refusal_lock);
	refusal_count++;
	refusal_last_us = g_get_real_time();
	g_free(refusal_last);
	refusal_last = g_strdup(reason);
	g_mutex_unlock(&refusal_lock);
}

void
axis_sandbox_get_refusals(
	guint64  *count,
	gint64   *last_us,
	gchar   **last_reason
){
	g_mutex_lock(&refusal_lock);
	if (count != NULL)
		*count = refusal_count;
	if (last_us != NULL)
		*last_us = refusal_last_us;
	if (last_reason != NULL)
		*last_reason = g_strdup(refusal_last);
	g_mutex_unlock(&refusal_lock);
}

/* ── One run ────────────────────────────────────────────────────── */

struct _AxisSandboxRun
{
	gint                     ruleset;	/* -1: none */
	guint64                  proc_access;	/* what /proc/self gets, added in the child */
	gboolean                 no_new_privs;
	const struct sock_fprog *filter;	/* NULL: none */
	gint                     status[2];	/* the child writes a failed step to [1] */
	guint                    layers;
};

typedef struct
{
	gint     ruleset;
	guint64  handled;
	gchar   *problem;
} Rules;

/* Moves a descriptor of ours above the ones the child is given. */
static gint
lift(gint fd)
{
	gint high;

	if (fd < 0 || fd >= FIRST_PRIVATE_FD)
		return fd;
	high = fcntl(fd, F_DUPFD_CLOEXEC, FIRST_PRIVATE_FD);
	close(fd);
	return high;
}

/* Allows @access beneath @path (a folder) or on it (anything else).  A path
 * that is not there is left out, unless @required. */
static gboolean
allow_path(
	Rules       *r,
	const gchar *path,
	guint64      access,
	gboolean     required
){
	struct ll_path_beneath rule;
	struct stat st;
	gint fd;

	/* Only absolute paths: a relative one would be read against the
	 * daemon's own working directory. */
	if (path == NULL || !g_path_is_absolute(path)) {
		if (!required)
			return TRUE;
		r->problem = g_strdup_printf("%s is not an absolute path", path != NULL ? path : "(none)");
		return FALSE;
	}
	fd = open(path, O_PATH | O_CLOEXEC);
	if (fd < 0) {
		if (!required)
			return TRUE;
		r->problem = g_strdup_printf("%s cannot be given to it (%s)", path, g_strerror(errno));
		return FALSE;
	}
	if (fstat(fd, &st) != 0) {
		gint saved = errno;

		close(fd);
		if (!required)
			return TRUE;
		r->problem = g_strdup_printf("%s cannot be given to it (%s)", path, g_strerror(saved));
		return FALSE;
	}
	if (!S_ISDIR(st.st_mode))
		access &= LL_FS_FILE_RIGHTS;
	access &= r->handled;
	if (access == 0) {
		close(fd);
		return TRUE;
	}
	memset(&rule, 0, sizeof(rule));
	rule.allowed_access = access;
	rule.parent_fd = fd;
	if (syscall(SYS_landlock_add_rule, r->ruleset, LL_RULE_PATH_BENEATH, &rule, 0) != 0) {
		gint saved = errno;

		close(fd);
		if (!required)
			return TRUE;
		r->problem = g_strdup_printf("%s cannot be given to it (%s)", path, g_strerror(saved));
		return FALSE;
	}
	close(fd);
	return TRUE;
}

static gboolean
allow_port(
	Rules   *r,
	guint64  access,
	guint16  port
){
	struct ll_net_port rule;

	memset(&rule, 0, sizeof(rule));
	rule.allowed_access = access;
	rule.port = port;
	if (syscall(SYS_landlock_add_rule, r->ruleset, LL_RULE_NET_PORT, &rule, 0) != 0) {
		r->problem = g_strdup_printf("port %u cannot be given to it (%s)", (guint)port, g_strerror(errno));
		return FALSE;
	}
	return TRUE;
}

/* Every entry of @dir whose name begins with @prefix. */
static void
allow_named(
	Rules       *r,
	const gchar *dir,
	const gchar *prefix,
	guint64      access
){
	GDir *listing = g_dir_open(dir, 0, NULL);
	const gchar *name;

	if (listing == NULL)
		return;
	while ((name = g_dir_read_name(listing)) != NULL) {
		g_autofree gchar *path = NULL;

		if (!g_str_has_prefix(name, prefix))
			continue;
		path = g_build_filename(dir, name, NULL);
		(void)allow_path(r, path, access, FALSE);
	}
	g_dir_close(listing);
}

/* What every helper reads: the system's programs and libraries, the
 * loader's cache, a few devices, and how many processors there are. */
static const gchar *const system_trees[] = { "/usr", "/bin", "/sbin", "/lib", "/lib64", "/lib32", "/libx32" };
static const gchar *const system_files[] = { "/etc/ld.so.cache", "/etc/ld.so.preload", "/etc/localtime",
	"/dev/zero", "/dev/urandom", "/dev/random", "/proc/cpuinfo", "/proc/meminfo", "/proc/stat",
	"/sys/devices/system/cpu", "/sys/devices/system/node" };

/* What a hardware encoder's driver reads, besides /proc and /sys. */
static const gchar *const driver_files[] = { "/etc/nvidia", "/etc/OpenCL", "/etc/vulkan", "/etc/glvnd", "/etc/egl",
	"/etc/drirc", "/etc/libva.conf" };

/* What yt-dlp, Python and the JavaScript runtime read of /etc: name lookups,
 * certificates, users (for a home folder), file types. */
static const gchar *const network_files[] = { "/etc/resolv.conf", "/etc/hosts", "/etc/nsswitch.conf",
	"/etc/host.conf", "/etc/gai.conf", "/etc/services", "/etc/protocols", "/etc/passwd", "/etc/group",
	"/etc/mime.types", "/etc/os-release", "/etc/timezone", "/etc/ssl", "/etc/ca-certificates", "/etc/pki",
	"/etc/crypto-policies", "/etc/alternatives" };

static gboolean
build_ruleset(
	AxisSandboxRun        *run,
	const AxisSandboxSpec *spec,
	const gchar *const    *argv,
	const gchar           *working_directory,
	gint                   abi,
	guint                  layers,
	gchar                **problem
){
	struct ll_ruleset_attr attr;
	gsize size = sizeof(guint64);
	Rules r;
	gboolean writes;
	guint i;

	memset(&attr, 0, sizeof(attr));
	attr.handled_access_fs = LL_FS_ABI1;
	if (abi >= 2)
		attr.handled_access_fs |= LL_FS_REFER;
	if (abi >= 3)
		attr.handled_access_fs |= LL_FS_TRUNCATE;
	if ((layers & AXIS_SANDBOX_LAYER_DEVICE_CALLS) != 0)
		attr.handled_access_fs |= LL_FS_IOCTL_DEV;
	if ((layers & AXIS_SANDBOX_LAYER_UNIX_SOCKETS) != 0)
		attr.handled_access_fs |= LL_FS_RESOLVE_UNIX;
	if ((layers & AXIS_SANDBOX_LAYER_TCP) != 0) {
		attr.handled_access_net |= LL_NET_BIND_TCP | LL_NET_CONNECT_TCP;
		size = 2 * sizeof(guint64);
	}
	if ((layers & AXIS_SANDBOX_LAYER_UDP) != 0) {
		attr.handled_access_net |= LL_NET_BIND_UDP | LL_NET_CONNECT_SEND_UDP;
		size = 2 * sizeof(guint64);
	}
	if ((layers & AXIS_SANDBOX_LAYER_SCOPES) != 0) {
		attr.scoped = LL_SCOPE_ABSTRACT_UNIX | LL_SCOPE_SIGNAL;
		size = 3 * sizeof(guint64);
	}

	r.ruleset = lift((gint)syscall(SYS_landlock_create_ruleset, &attr, size, 0));
	r.handled = attr.handled_access_fs;
	r.problem = NULL;
	if (r.ruleset < 0) {
		*problem = g_strdup_printf("its file system rules could not be made (%s)", g_strerror(errno));
		return FALSE;
	}
	run->ruleset = r.ruleset;
	run->proc_access = READ_ONLY & r.handled;

	for (i = 0; i < G_N_ELEMENTS(system_trees); i++)
		(void)allow_path(&r, system_trees[i], READ_RUN, FALSE);
	for (i = 0; i < G_N_ELEMENTS(system_files); i++)
		(void)allow_path(&r, system_files[i], READ_ONLY, FALSE);
	(void)allow_path(&r, "/dev/null", LL_FS_READ_FILE | LL_FS_WRITE_FILE | LL_FS_TRUNCATE, FALSE);

	/* The program, and the files of the command before its arguments. */
	if (argv != NULL && argv[0] != NULL && g_path_is_absolute(argv[0]))
		(void)allow_path(&r, argv[0], LL_FS_READ_FILE | LL_FS_EXECUTE, FALSE);
	for (i = 0; spec->command != NULL && spec->command[i] != NULL; i++) {
		if (g_path_is_absolute(spec->command[i]) &&
		    g_file_test(spec->command[i], G_FILE_TEST_IS_REGULAR))
			(void)allow_path(&r, spec->command[i], LL_FS_READ_FILE | LL_FS_EXECUTE, FALSE);
	}
	for (i = 0; spec->read != NULL && spec->read[i] != NULL; i++) {
		if (!allow_path(&r, spec->read[i], READ_ONLY, FALSE))
			goto failed;
	}
	for (i = 0; spec->write != NULL && spec->write[i] != NULL; i++) {
		if (!allow_path(&r, spec->write[i], READ_WRITE, FALSE))
			goto failed;
	}

	writes = spec->profile == AXIS_SANDBOX_CONVERT || spec->profile == AXIS_SANDBOX_YOUTUBE;
	if (writes && working_directory != NULL && strcmp(working_directory, "/") != 0 &&
	    !allow_path(&r, working_directory, READ_WRITE, TRUE))
		goto failed;

	if (spec->profile == AXIS_SANDBOX_CONVERT && spec->devices) {
		(void)allow_path(&r, "/dev/dri", DEVICE, FALSE);
		allow_named(&r, "/dev", "nvidia", DEVICE);
		(void)allow_path(&r, "/proc", READ_ONLY, FALSE);
		(void)allow_path(&r, "/sys", READ_ONLY, FALSE);
		for (i = 0; i < G_N_ELEMENTS(driver_files); i++)
			(void)allow_path(&r, driver_files[i], READ_ONLY, FALSE);
	}

	if (spec->profile == AXIS_SANDBOX_YOUTUBE) {
		static const guint16 default_ports[] = AXIS_SANDBOX_YOUTUBE_PORTS;
		const guint16 *ports = spec->n_ports > 0 ? spec->ports : default_ports;
		guint n_ports = spec->n_ports > 0 ? MIN(spec->n_ports, (guint)AXIS_SANDBOX_MAX_PORTS) :
			G_N_ELEMENTS(default_ports);

		for (i = 0; i < G_N_ELEMENTS(network_files); i++)
			(void)allow_path(&r, network_files[i], READ_ONLY, FALSE);
		allow_named(&r, "/etc", "python3", READ_ONLY);
		/* yt-dlp starts ffmpeg and the JavaScript runtime, new processes
		 * whose /proc entries the child's own rule does not cover: /proc
		 * is read.  What another process keeps there (its environment,
		 * its memory, its descriptors) stays behind Landlock's rule that a
		 * sandboxed process may not look into one outside its sandbox. */
		(void)allow_path(&r, "/proc", READ_ONLY, FALSE);
		if ((layers & AXIS_SANDBOX_LAYER_TCP) != 0) {
			for (i = 0; i < n_ports; i++) {
				if (!allow_port(&r, LL_NET_CONNECT_TCP, ports[i]))
					goto failed;
			}
			if (!allow_port(&r, LL_NET_CONNECT_TCP, 53))
				goto failed;
		}
		if ((layers & AXIS_SANDBOX_LAYER_UDP) != 0 && !allow_port(&r, LL_NET_CONNECT_SEND_UDP, 53))
			goto failed;
	}
	return TRUE;

failed:
	*problem = r.problem;
	return FALSE;
}

static AxisSandboxRun *
refuse(
	AxisSandboxRun  *run,
	gchar          **refusal,
	gchar           *reason
){
	*refusal = g_strdup_printf("it was not run, because its sandbox could not be set up: %s", reason);
	count_refusal(*refusal);
	g_free(reason);
	axis_sandbox_run_free(run);
	return NULL;
}

AxisSandboxRun *
axis_sandbox_run_prepare(
	const AxisSandboxSpec *spec,
	const gchar *const    *argv,
	const gchar           *working_directory,
	gchar                **refusal
){
	static const AxisSandboxSpec none = { AXIS_SANDBOX_PROBE, NULL, NULL, NULL, FALSE, { 0 }, 0 };
	AxisSandboxMode m = axis_sandbox_get_mode();
	AxisSandboxSupport s;
	AxisSandboxRun *run;
	gchar *problem = NULL;
	guint missing;

	g_return_val_if_fail(refusal != NULL, NULL);

	*refusal = NULL;
	if (m == AXIS_SANDBOX_OFF)
		return NULL;
	if (spec == NULL)
		spec = &none;
	axis_sandbox_get_support(&s);
	missing = AXIS_SANDBOX_REQUIRED & ~s.layers;
	if (m == AXIS_SANDBOX_ENFORCE && missing != 0) {
		GString *names = g_string_new(NULL);
		guint i;

		for (i = 0; i < AXIS_SANDBOX_N_LAYERS; i++) {
			guint layer = 1u << i;

			if ((missing & layer) == 0)
				continue;
			g_string_append_printf(names, "%s%s: %s", names->len > 0 ? "; and " : "",
				axis_sandbox_layer_describe(layer), missing_reason(&s, layer));
		}
		problem = g_strdup_printf("the sandbox is enforced, and this machine lacks %s", names->str);
		g_string_free(names, TRUE);
		return refuse(NULL, refusal, problem);
	}

	run = g_new0(AxisSandboxRun, 1);
	run->ruleset = -1;
	run->status[0] = run->status[1] = -1;
	if (pipe2(run->status, O_CLOEXEC) != 0)
		return refuse(run, refusal, g_strdup_printf("a pipe could not be made (%s)", g_strerror(errno)));
	run->status[0] = lift(run->status[0]);
	run->status[1] = lift(run->status[1]);
	if (run->status[0] < 0 || run->status[1] < 0)
		return refuse(run, refusal, g_strdup_printf("a pipe could not be made (%s)", g_strerror(errno)));
	run->layers = s.layers;
	run->no_new_privs = (s.layers & AXIS_SANDBOX_LAYER_NO_NEW_PRIVS) != 0;
	if ((s.layers & AXIS_SANDBOX_LAYER_FILES) != 0 &&
	    !build_ruleset(run, spec, argv, working_directory, s.landlock_abi, s.layers, &problem))
		return refuse(run, refusal, problem);
	if ((s.layers & AXIS_SANDBOX_LAYER_SYSCALLS) != 0) {
		run->filter = get_filter(spec->profile == AXIS_SANDBOX_YOUTUBE);
		if (run->filter == NULL)
			return refuse(run, refusal, g_strdup("its system-call filter could not be written"));
	}
	return run;
}

/* In the child: says which step failed, and goes. */
static void
report(
	const AxisSandboxRun *run,
	gint                  step,
	gint                  error_number
){
	gint message[2];

	message[0] = step;
	message[1] = error_number;
	(void)!write(run->status[1], message, sizeof(message));
	_exit(127);
}

void
axis_sandbox_run_enter(const AxisSandboxRun *run)
{
	if (run == NULL)
		return;
	if (run->no_new_privs && prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
		report(run, STEP_NO_NEW_PRIVS, errno);
	if (run->ruleset >= 0) {
		/* Its own /proc entry, which only it knows: the rule is the
		 * child's to add. */
		gint self_fd = open("/proc/self", O_PATH | O_CLOEXEC | O_DIRECTORY);

		if (self_fd >= 0 && run->proc_access != 0) {
			struct ll_path_beneath rule;

			memset(&rule, 0, sizeof(rule));
			rule.allowed_access = run->proc_access;
			rule.parent_fd = self_fd;
			if (syscall(SYS_landlock_add_rule, run->ruleset, LL_RULE_PATH_BENEATH, &rule, 0) != 0)
				report(run, STEP_PROC_RULE, errno);
		}
		if (self_fd >= 0)
			close(self_fd);
		if (syscall(SYS_landlock_restrict_self, run->ruleset, 0) != 0)
			report(run, STEP_LANDLOCK, errno);
	}
	if (run->filter != NULL && prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, run->filter, 0, 0) != 0)
		report(run, STEP_FILTER, errno);
}

void
axis_sandbox_run_started(AxisSandboxRun *run)
{
	if (run == NULL)
		return;
	if (run->status[1] >= 0)
		close(run->status[1]);
	run->status[1] = -1;
	if (run->ruleset >= 0)
		close(run->ruleset);
	run->ruleset = -1;
}

static const gchar *
step_describe(gint step)
{
	switch (step) {
	case STEP_NO_NEW_PRIVS:
		return "no new privileges";
	case STEP_PROC_RULE:
		return "the rule for its own /proc entry";
	case STEP_LANDLOCK:
		return "the file system rules (Landlock)";
	case STEP_FILTER:
		return "the system-call filter (seccomp)";
	default:
		return "an unknown step";
	}
}

gchar *
axis_sandbox_run_failure(AxisSandboxRun *run)
{
	gint message[2];
	gssize n;
	gchar *reason;

	if (run == NULL || run->status[0] < 0)
		return NULL;
	(void)fcntl(run->status[0], F_SETFL, fcntl(run->status[0], F_GETFL) | O_NONBLOCK);
	n = read_all(run->status[0], message, sizeof(message));
	if (n != (gssize)sizeof(message))
		return NULL;
	reason = g_strdup_printf("it was not run, because its sandbox could not be applied: %s failed in the new process "
		"(%s)", step_describe(message[0]), g_strerror(message[1]));
	count_refusal(reason);
	return reason;
}

guint
axis_sandbox_run_get_layers(const AxisSandboxRun *run)
{
	return run != NULL ? run->layers : 0;
}

void
axis_sandbox_run_free(AxisSandboxRun *run)
{
	if (run == NULL)
		return;
	axis_sandbox_run_started(run);
	if (run->status[0] >= 0)
		close(run->status[0]);
	g_free(run);
}
