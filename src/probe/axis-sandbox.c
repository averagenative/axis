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
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <netinet/in.h>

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

#ifdef FILTER_ARCH
/*
 * From 424 on, a system call has the same number on every architecture.  The
 * build's headers may be older than the kernels the helpers run on (the
 * image's are Debian's), so the newer calls the filter names are written
 * here: a call the headers lack would otherwise drop out of the deny list and
 * be allowed on a newer kernel.
 */
#ifndef __NR_pidfd_send_signal
#define __NR_pidfd_send_signal 424
#endif
#ifndef __NR_io_uring_setup
#define __NR_io_uring_setup 425
#endif
#ifndef __NR_io_uring_enter
#define __NR_io_uring_enter 426
#endif
#ifndef __NR_io_uring_register
#define __NR_io_uring_register 427
#endif
#ifndef __NR_open_tree
#define __NR_open_tree 428
#endif
#ifndef __NR_move_mount
#define __NR_move_mount 429
#endif
#ifndef __NR_fsopen
#define __NR_fsopen 430
#endif
#ifndef __NR_fsconfig
#define __NR_fsconfig 431
#endif
#ifndef __NR_fsmount
#define __NR_fsmount 432
#endif
#ifndef __NR_fspick
#define __NR_fspick 433
#endif
#ifndef __NR_clone3
#define __NR_clone3 435
#endif
#ifndef __NR_openat2
#define __NR_openat2 437
#endif
#ifndef __NR_pidfd_getfd
#define __NR_pidfd_getfd 438
#endif
#ifndef __NR_process_madvise
#define __NR_process_madvise 440
#endif
#ifndef __NR_mount_setattr
#define __NR_mount_setattr 442
#endif
#ifndef __NR_quotactl_fd
#define __NR_quotactl_fd 443
#endif
#ifndef __NR_fchmodat2
#define __NR_fchmodat2 452
#endif
#ifndef __NR_statmount
#define __NR_statmount 457
#endif
#ifndef __NR_listmount
#define __NR_listmount 458
#endif
#ifndef __NR_setxattrat
#define __NR_setxattrat 463
#endif
#ifndef __NR_removexattrat
#define __NR_removexattrat 466
#endif
#ifndef __NR_open_tree_attr
#define __NR_open_tree_attr 467
#endif
#ifndef __NR_file_setattr
#define __NR_file_setattr 469
#endif
#ifndef __NR_listns
#define __NR_listns 470
#endif

/* The highest call the filter knows: rseq_slice_yield, Linux 7.2.  Every
 * number above it is answered "not here" (ENOSYS), as an older kernel would:
 * a call added later is refused until someone has looked at it, and a
 * program that tries one falls back as it does on such a kernel. */
#define FILTER_LAST_NR AXIS_SANDBOX_FILTER_LAST_NR
#endif /* FILTER_ARCH */

/* What the filter's argument checks compare with: the kernel's stable
 * interface, written here for the same reason as Landlock's. */
#define FILTER_MFD_NOEXEC_SEAL      0x0008u
#define FILTER_IOPRIO_WHO_PROCESS   1u
#define FILTER_IOPRIO_WHO_PGRP      2u
#define FILTER_PRIO_PROCESS         0u
#define FILTER_PRIO_PGRP            1u
#define FILTER_FS_IOC_SETFLAGS      0x40086602u	/* _IOW('f', 2, long) */
#define FILTER_FS_IOC32_SETFLAGS    0x40046602u	/* _IOW('f', 2, int) */
#define FILTER_FS_IOC_FSSETXATTR    0x401c5820u	/* _IOW('X', 32, struct fsxattr) */
#define FILTER_FS_IOC_ENABLE_VERITY 0x40806685u	/* _IOW('f', 133, struct fsverity_enable_arg) */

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

/* The most instructions that compare with the helper's own process id. */
#define FILTER_OWN_MAX 32

/* What those instructions compare with until the child writes its own id
 * in (filter_patch()): no process has it (Linux gives ids up to 4194304). */
#define OWN_UNSET 0x7fffffffu

typedef struct
{
	struct sock_filter code[FILTER_MAX];
	guint              n;
	gboolean           overflow;
	guint              own[FILTER_OWN_MAX];	/* instructions whose k is the helper's id */
	guint              n_own;
	guint              own_group[FILTER_OWN_MAX];	/* those whose k is minus it: its process group */
	guint              n_own_group;
} Filter;

/* Which sockets a filter lets a helper make. */
typedef enum
{
	SOCKETS_NONE,	/* ffprobe, and ffmpeg on the processor */
	SOCKETS_GPU,	/* ffmpeg on the GPU: local ones it cannot connect */
	SOCKETS_NETWORK,	/* yt-dlp: TCP and UDP over IP */
	N_SOCKETS
} Sockets;

/* [sockets][truncation ruled by Landlock]: for each kind of helper, and for
 * a kernel whose Landlock rules truncation (ABI 3) or not. */
static Filter filters[N_SOCKETS][2];
static GOnce filter_once = G_ONCE_INIT;

#ifdef FILTER_ARCH
/* Refused with EPERM, whatever the arguments. */
static const guint32 denied_calls[] = {
	/* Another process's memory, descriptors or state.  pidfd_send_signal
	 * names its process by a descriptor, which a filter cannot look into. */
#ifdef __NR_ptrace
	__NR_ptrace,
#endif
#ifdef __NR_process_vm_readv
	__NR_process_vm_readv,
#endif
#ifdef __NR_process_vm_writev
	__NR_process_vm_writev,
#endif
	__NR_process_madvise,
#ifdef __NR_kcmp
	__NR_kcmp,
#endif
	__NR_pidfd_getfd,
	__NR_pidfd_send_signal,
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
	__NR_move_mount,
	__NR_open_tree,
	__NR_open_tree_attr,
	__NR_fsopen,
	__NR_fsconfig,
	__NR_fsmount,
	__NR_fspick,
	__NR_mount_setattr,
	__NR_listmount,
	__NR_statmount,
	__NR_listns,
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
	__NR_io_uring_setup,
	__NR_io_uring_enter,
	__NR_io_uring_register,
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
	__NR_quotactl_fd,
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
	/* A file's mode, owner, extended attributes and times, which Landlock
	 * does not rule: by path they reach every file the daemon's user owns
	 * (the library's folders, the secrets), and by descriptor the media a
	 * helper is given to read.  No helper needs them: yt-dlp is run with
	 * --no-mtime, and where it still sets a mode or a time (its cache's
	 * files, a merged file's time) it carries on when refused.  The ones an
	 * architecture lacks (arm64 has no chmod, chown, lchown, utime, utimes or
	 * futimesat) are left out there. */
#ifdef __NR_chmod
	__NR_chmod,
#endif
#ifdef __NR_fchmod
	__NR_fchmod,
#endif
#ifdef __NR_fchmodat
	__NR_fchmodat,
#endif
	__NR_fchmodat2,
#ifdef __NR_chown
	__NR_chown,
#endif
#ifdef __NR_fchown
	__NR_fchown,
#endif
#ifdef __NR_lchown
	__NR_lchown,
#endif
#ifdef __NR_fchownat
	__NR_fchownat,
#endif
#ifdef __NR_setxattr
	__NR_setxattr,
#endif
#ifdef __NR_lsetxattr
	__NR_lsetxattr,
#endif
#ifdef __NR_fsetxattr
	__NR_fsetxattr,
#endif
	__NR_setxattrat,
#ifdef __NR_removexattr
	__NR_removexattr,
#endif
#ifdef __NR_lremovexattr
	__NR_lremovexattr,
#endif
#ifdef __NR_fremovexattr
	__NR_fremovexattr,
#endif
	__NR_removexattrat,
#ifdef __NR_utime
	__NR_utime,
#endif
#ifdef __NR_utimes
	__NR_utimes,
#endif
#ifdef __NR_utimensat
	__NR_utimensat,
#endif
#ifdef __NR_futimesat
	__NR_futimesat,
#endif
	__NR_file_setattr,
	/* Leaving the process group that a time limit kills whole. */
#ifdef __NR_setsid
	__NR_setsid,
#endif
#ifdef __NR_setpgid
	__NR_setpgid,
#endif
};

/* ioctl() commands refused: pushing input into a terminal, and a file's
 * inode flags (append-only, no-dump and the rest) and fs-verity, which
 * would make a file of the library unchangeable, by descriptor. */
static const guint32 denied_ioctls[] = {
	TIOCSTI,
	TIOCLINUX,
	FILTER_FS_IOC_SETFLAGS,
	FILTER_FS_IOC32_SETFLAGS,
	FILTER_FS_IOC_FSSETXATTR,
	FILTER_FS_IOC_ENABLE_VERITY
};

/* The calls whose first argument names a process (or a thread) and that
 * change it: its limits, its scheduling. */
static const guint32 self_calls[] = {
	__NR_prlimit64,
	__NR_sched_setscheduler,
	__NR_sched_setparam,
	__NR_sched_setattr,
	__NR_sched_setaffinity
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
#define JSET(f, bits, t, e)  put((f), BPF_JMP | BPF_JSET | BPF_K, (t), (e), (bits))
#define RET(f, value)        put((f), BPF_RET | BPF_K, 0, 0, (value))
#define ERRNO(e)             (SECCOMP_RET_ERRNO | ((guint32)(e) & SECCOMP_RET_DATA))

#ifdef FILTER_ARCH
/* A comparison with the helper's own process id (or, @group, minus it),
 * which the child writes in. */
static void
put_own(
	Filter   *f,
	guint8    jt,
	guint8    jf,
	gboolean  group
){
	guint *slots = group ? f->own_group : f->own;
	guint *n = group ? &f->n_own_group : &f->n_own;

	if (*n >= FILTER_OWN_MAX || f->n >= FILTER_MAX) {
		f->overflow = TRUE;
		return;
	}
	slots[(*n)++] = f->n;
	JEQ(f, group ? (guint32)(-(gint32)OWN_UNSET) : OWN_UNSET, jt, jf);
}

/* Which processes an argument may name (target_rule()). */
enum
{
	TARGET_ZERO = 1 << 0,	/* 0: the caller itself, or its own group */
	TARGET_OWN = 1 << 1,	/* the helper's own process id */
	TARGET_OWN_GROUP = 1 << 2,	/* minus it: the helper's process group */
	TARGET_OTHERS = 1 << 3	/* any other positive id but the daemon's */
};

/*
 * @nr is allowed when its argument @arg names one of @targets, else refused
 * with EPERM.  The layout, after the comparison with @nr: the argument's
 * load, a comparison for each target (each jumps to the allow), with
 * TARGET_OTHERS a test of the sign and of @parent (each jumps to the
 * refusal), the refusal, the allow.
 */
static void
target_rule(
	Filter  *f,
	guint32  nr,
	guint    arg,
	guint    targets,
	guint32  parent
){
	guint n = ((targets & TARGET_ZERO) != 0) + ((targets & TARGET_OWN) != 0) + ((targets & TARGET_OWN_GROUP) != 0);
	guint extra = (targets & TARGET_OTHERS) != 0 ? 2 : 0;
	guint allow = n + extra + 2;	/* places after the comparison with @nr */
	guint refuse = allow - 1;
	guint q = 1;

	JEQ(f, nr, 0, (guint8)(allow + 1));
	LOAD(f, ARG_LOW(arg));
	if ((targets & TARGET_ZERO) != 0) {
		JEQ(f, 0, (guint8)(allow - q - 1), 0);
		q++;
	}
	if ((targets & TARGET_OWN) != 0) {
		put_own(f, (guint8)(allow - q - 1), 0, FALSE);
		q++;
	}
	if ((targets & TARGET_OWN_GROUP) != 0) {
		put_own(f, (guint8)(allow - q - 1), 0, TRUE);
		q++;
	}
	if ((targets & TARGET_OTHERS) != 0) {
		/* A negative id is a process group, or everyone (-1). */
		JSET(f, 0x80000000u, (guint8)(refuse - q - 1), 0);
		q++;
		JEQ(f, parent, (guint8)(refuse - q - 1), (guint8)(allow - q - 1));
	}
	RET(f, ERRNO(EPERM));
	RET(f, SECCOMP_RET_ALLOW);
}

/* setpriority() and ioprio_set(): the helper's own process (0 or its id)
 * or its own group, never all of a user's processes (the daemon's among
 * them). */
static void
priority_rule(
	Filter  *f,
	guint32  nr,
	guint32  which_process,
	guint32  which_group
){
	JEQ(f, nr, 0, 8);
	LOAD(f, ARG_LOW(0));
	JEQ(f, which_process, 1, 0);
	JEQ(f, which_group, 0, 3);
	LOAD(f, ARG_LOW(1));
	JEQ(f, 0, 2, 0);
	put_own(f, 1, 0, FALSE);
	RET(f, ERRNO(EPERM));
	RET(f, SECCOMP_RET_ALLOW);
}

/* @nr opens a file with the flags in argument @arg: refused when they
 * truncate a file opened only to read, which Landlock before ABI 3 lets
 * through on any file it lets the helper read. */
static void
truncate_rule(
	Filter  *f,
	guint32  nr,
	guint    arg
){
	JEQ(f, nr, 0, 5);
	LOAD(f, ARG_LOW(arg));
	JSET(f, O_TRUNC, 0, 2);
	JSET(f, O_ACCMODE, 1, 0);
	RET(f, ERRNO(EPERM));
	RET(f, SECCOMP_RET_ALLOW);
}

static void
build_filter(
	Filter   *f,
	Sockets   sockets,
	gboolean  truncate_ruled,
	guint32   parent
){
	gboolean network = sockets == SOCKETS_NETWORK;
	guint signal_others = network ? TARGET_OTHERS : 0;
	guint m = G_N_ELEMENTS(denied_ioctls);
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
	/* A call newer than the filter: "not here". */
	put(f, BPF_JMP | BPF_JGT | BPF_K, 0, 1, FILTER_LAST_NR);
	RET(f, ERRNO(ENOSYS));
	for (i = 0; i < G_N_ELEMENTS(denied_calls); i++) {
		JEQ(f, denied_calls[i], 0, 1);
		RET(f, ERRNO(EPERM));
	}
	/* Its flags are in memory, where a filter cannot look: "not here", so
	 * that the C library falls back to clone(). */
	JEQ(f, __NR_clone3, 0, 1);
	RET(f, ERRNO(ENOSYS));
	/* clone(): a thread or a process, never a namespace. */
	JEQ(f, __NR_clone, 0, 4);
	LOAD(f, ARG_LOW(0));
	JSET(f, NEW_NAMESPACES, 0, 1);
	RET(f, ERRNO(EPERM));
	RET(f, SECCOMP_RET_ALLOW);
	/* ioctl(): not the commands above (compared as 32 bits, as the kernel
	 * takes them). */
	JEQ(f, __NR_ioctl, 0, (guint8)(m + 3));
	LOAD(f, ARG_LOW(1));
	for (i = 0; i < m; i++)
		JEQ(f, denied_ioctls[i], (guint8)(m - i), 0);
	RET(f, SECCOMP_RET_ALLOW);
	RET(f, ERRNO(EPERM));
	/* personality(): asked (0xffffffff) or set to plain Linux (0), never
	 * a flag such as switching off address randomisation for what it runs. */
	JEQ(f, __NR_personality, 0, 5);
	LOAD(f, ARG_LOW(0));
	JEQ(f, 0, 2, 0);
	JEQ(f, 0xffffffffu, 1, 0);
	RET(f, ERRNO(EPERM));
	RET(f, SECCOMP_RET_ALLOW);
	/* memfd_create(): a memory file is on the kernel's internal mount,
	 * which Landlock does not rule, so one that can be run would get past
	 * the rule that a helper runs nothing from outside the system's
	 * folders (by fexecve(), or by its /proc/self/fd path, which the C
	 * library falls back to).  Only one sealed against running
	 * (MFD_NOEXEC_SEAL, Linux 6.3) is made; any other is "not here", so
	 * that a program falls back to a temporary file, as on a kernel
	 * without memory files (libffi, Mesa). */
	JEQ(f, __NR_memfd_create, 0, 4);
	LOAD(f, ARG_LOW(1));
	JSET(f, FILTER_MFD_NOEXEC_SEAL, 1, 0);
	RET(f, ERRNO(ENOSYS));
	RET(f, SECCOMP_RET_ALLOW);
	/* Opening to read with O_TRUNC truncates, which Landlock rules from
	 * ABI 3 only; openat2() keeps its flags in memory, so where Landlock
	 * does not rule truncation it is "not here" (the C library and the
	 * helpers use openat()). */
#ifdef __NR_open
	truncate_rule(f, __NR_open, 1);
#endif
	truncate_rule(f, __NR_openat, 2);
	if (!truncate_ruled) {
		JEQ(f, __NR_openat2, 0, 1);
		RET(f, ERRNO(ENOSYS));
	}
	/* Limits and scheduling: its own process only (0 or its own id; a
	 * driver names its own process by its id), never the daemon's. */
	for (i = 0; i < G_N_ELEMENTS(self_calls); i++)
		target_rule(f, self_calls[i], 0, TARGET_ZERO | TARGET_OWN, parent);
	priority_rule(f, __NR_setpriority, FILTER_PRIO_PROCESS, FILTER_PRIO_PGRP);
	priority_rule(f, __NR_ioprio_set, FILTER_IOPRIO_WHO_PROCESS, FILTER_IOPRIO_WHO_PGRP);
	/*
	 * Signals: to itself, its own threads (by its own process id) and its
	 * own process group, which holds everything it started (it cannot leave
	 * it).  Never to everyone (-1) or another group.  A filter cannot tell
	 * which other process is a helper's child: without the network (ffmpeg,
	 * ffprobe) a helper signals no other process; yt-dlp signals the
	 * programs it starts, and the JavaScript runtime and ffmpeg it starts
	 * signal their own threads by their own ids, so its filter lets any
	 * positive id through but the daemon's.  Landlock's signal scope (ABI
	 * 6) is what keeps it from the rest.  tkill() names a thread with no
	 * process: only its own main thread.
	 */
	target_rule(f, __NR_kill, 0, TARGET_ZERO | TARGET_OWN | TARGET_OWN_GROUP | signal_others, parent);
	target_rule(f, __NR_tkill, 0, TARGET_OWN, parent);
	target_rule(f, __NR_tgkill, 0, TARGET_OWN | signal_others, parent);
	target_rule(f, __NR_rt_sigqueueinfo, 0, TARGET_OWN | signal_others, parent);
	target_rule(f, __NR_rt_tgsigqueueinfo, 0, TARGET_OWN | signal_others, parent);
	/* Sockets: none without the network.  On the GPU: a local stream or
	 * sequenced socket may be made but connected to nothing (NVIDIA's
	 * library makes one to look for its MPS server, and takes a refused
	 * socket() for a broken system, while it goes on without the server
	 * when the connect() is refused).  With the network: TCP and UDP over
	 * IPv4 and IPv6 (Landlock's port rules cover those two and nothing
	 * else: not MPTCP, SCTP, UDP-Lite, ping or raw sockets), and the
	 * routing table's netlink (which the C library reads for name lookups);
	 * no local socket (the C library's name service falls back without
	 * one), but socketpair(), which only ever joins two ends of its own
	 * (Python's asyncio and Node's child processes use it). */
	if (sockets == SOCKETS_NONE) {
		JEQ(f, __NR_socket, 0, 1);
		RET(f, ERRNO(EACCES));
		JEQ(f, __NR_socketpair, 0, 1);
		RET(f, ERRNO(EACCES));
	} else if (sockets == SOCKETS_GPU) {
		JEQ(f, __NR_socket, 0, 8);
		LOAD(f, ARG_LOW(0));
		JEQ(f, AF_UNIX, 0, 4);
		LOAD(f, ARG_LOW(1));
		put(f, BPF_ALU | BPF_AND | BPF_K, 0, 0, ~(guint32)(SOCK_CLOEXEC | SOCK_NONBLOCK));
		JEQ(f, SOCK_SEQPACKET, 2, 0);
		JEQ(f, SOCK_STREAM, 1, 0);
		RET(f, ERRNO(EACCES));
		RET(f, SECCOMP_RET_ALLOW);
		JEQ(f, __NR_connect, 0, 1);
		RET(f, ERRNO(EACCES));
		JEQ(f, __NR_socketpair, 0, 1);
		RET(f, ERRNO(EACCES));
	} else {
		JEQ(f, __NR_socket, 0, 16);
		LOAD(f, ARG_LOW(0));
		JEQ(f, AF_INET, 2, 0);
		JEQ(f, AF_INET6, 1, 0);
		JEQ(f, AF_NETLINK, 8, 10);
		LOAD(f, ARG_LOW(1));
		put(f, BPF_ALU | BPF_AND | BPF_K, 0, 0, ~(guint32)(SOCK_CLOEXEC | SOCK_NONBLOCK));
		JEQ(f, SOCK_STREAM, 1, 0);
		JEQ(f, SOCK_DGRAM, 0, 6);
		LOAD(f, ARG_LOW(2));
		JEQ(f, 0, 5, 0);
		JEQ(f, IPPROTO_TCP, 4, 0);
		JEQ(f, IPPROTO_UDP, 3, 2);
		LOAD(f, ARG_LOW(2));
		JEQ(f, 0, 1, 0);	/* NETLINK_ROUTE */
		RET(f, ERRNO(EACCES));
		RET(f, SECCOMP_RET_ALLOW);
	}
	RET(f, SECCOMP_RET_ALLOW);
}
#endif

static gpointer
build_filters(gpointer data)
{
#ifdef FILTER_ARCH
	guint32 parent = (guint32)getpid();
	guint sockets;
	guint ruled;

	for (sockets = 0; sockets < N_SOCKETS; sockets++) {
		for (ruled = 0; ruled < 2; ruled++)
			build_filter(&filters[sockets][ruled], (Sockets)sockets, ruled != 0, parent);
	}
#endif
	return NULL;
}

static Sockets
sockets_of(
	AxisSandboxProfile profile,
	gboolean           devices
){
	if (profile == AXIS_SANDBOX_YOUTUBE || profile == AXIS_SANDBOX_SCRIPT)
		return SOCKETS_NETWORK;
	if (profile == AXIS_SANDBOX_CONVERT && devices)
		return SOCKETS_GPU;
	return SOCKETS_NONE;
}

/* The filter for a kind of helper, or NULL where none can be written. */
static const Filter *
get_filter(
	Sockets  sockets,
	gboolean truncate_ruled
){
	const Filter *f;

	g_once(&filter_once, build_filters, NULL);
	f = &filters[sockets][truncate_ruled ? 1 : 0];
	if (f->n == 0 || f->overflow)
		return NULL;
	return f;
}

/* In the child: writes the helper's own process id into its copy of the
 * filter.  Stores only. */
static void
filter_patch(
	struct sock_filter *code,
	guint               n,
	const Filter       *f,
	guint32             own
){
	guint i;

	for (i = 0; i < f->n_own; i++) {
		if (f->own[i] < n)
			code[f->own[i]].k = own;
	}
	for (i = 0; i < f->n_own_group; i++) {
		if (f->own_group[i] < n)
			code[f->own_group[i]].k = (guint32)(-(gint32)own);
	}
}

gpointer
axis_sandbox_test_filter(
	AxisSandboxProfile  profile,
	gboolean            devices,
	gboolean            truncate_ruled,
	guint32             own,
	guint              *length
){
	const Filter *f = get_filter(sockets_of(profile, devices), truncate_ruled);
	struct sock_filter *code;

	g_return_val_if_fail(length != NULL, NULL);

	*length = 0;
	if (f == NULL)
		return NULL;
	code = g_memdup2(f->code, f->n * sizeof(struct sock_filter));
	filter_patch(code, f->n, f, own);
	*length = f->n;
	return code;
}

/* ── What the machine offers ────────────────────────────────────── */

/* "EPERM": an error's name, for the reasons below. */
static gchar *
errno_name(gint error_number)
{
	switch (error_number) {
	case ENOSYS:
		return g_strdup("ENOSYS");
	case EPERM:
		return g_strdup("EPERM");
	case EACCES:
		return g_strdup("EACCES");
	case EOPNOTSUPP:
		return g_strdup("EOPNOTSUPP");
	case E2BIG:
		return g_strdup("E2BIG");
	case EINVAL:
		return g_strdup("EINVAL");
	case ENOMEM:
		return g_strdup("ENOMEM");
	case EFAULT:
		return g_strdup("EFAULT");
	default:
		return g_strdup_printf("error %d", error_number);
	}
}

/* Whether Axis itself runs under a system-call filter (a container
 * runtime's seccomp profile, a service manager's). */
static gboolean
filtered_already(void)
{
	return prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 2;
}

/* Whether the kernel's list of security modules names Landlock: 1 it does, 0
 * it does not, -1 it cannot be read (securityfs is seldom mounted inside a
 * container). */
static gint
landlock_listed(void)
{
	g_autofree gchar *text = NULL;
	g_auto(GStrv) names = NULL;

	if (!g_file_get_contents("/sys/kernel/security/lsm", &text, NULL, NULL))
		return -1;
	names = g_strsplit(g_strstrip(text), ",", -1);
	return g_strv_contains((const gchar *const *)names, "landlock") ? 1 : 0;
}

/*
 * Why Landlock is missing, with the error.  A container runtime's seccomp
 * profile that does not know the Landlock calls answers them ENOSYS (Podman's
 * containers-common) or EPERM (Docker's, older ones), so ENOSYS under a
 * filter is not taken for a kernel without Landlock unless the kernel's list
 * of security modules says so.
 */
static gchar *
landlock_reason(gint error_number)
{
	g_autofree gchar *code = errno_name(error_number);

	switch (error_number) {
	case ENOSYS:
		switch (landlock_listed()) {
		case 1:
			return g_strdup_printf("refused by the container's seccomp profile (%s; the kernel has Landlock)", code);
		case 0:
			return g_strdup_printf("not in this kernel (%s; Landlock needs Linux 5.13 or later, built with it)",
				code);
		default:
			if (filtered_already())
				return g_strdup_printf("refused by the container's seccomp profile or not in this kernel (%s)", code);
			return g_strdup_printf("not in this kernel (%s; Landlock needs Linux 5.13 or later, built with it)",
				code);
		}
	case EOPNOTSUPP:
		return g_strdup_printf("in this kernel but switched off when it started (%s; landlock is not in its lsm= "
			"list)", code);
	case EPERM:
	case EACCES:
		return g_strdup_printf("refused by the container's seccomp profile or another system-call filter around Axis "
			"(%s)", code);
	case E2BIG:
		return g_strdup_printf("refused: Axis already runs inside 16 Landlock sandboxes, the most there can be (%s)",
			code);
	default:
		return g_strdup_printf("not usable here (%s)", code);
	}
}

static gchar *
seccomp_reason(gint error_number)
{
	g_autofree gchar *code = errno_name(error_number);

	switch (error_number) {
	case EINVAL:
		return g_strdup_printf("not in this kernel (%s; it needs CONFIG_SECCOMP_FILTER)", code);
	case ENOSYS:
		return g_strdup_printf("refused by the container's seccomp profile or not in this kernel (%s)", code);
	case EPERM:
	case EACCES:
		return g_strdup_printf("refused by the container's seccomp profile or another system-call filter around Axis "
			"(%s)", code);
	case ENOMEM:
		return g_strdup_printf("refused: there are too many filters around Axis already (%s)", code);
	default:
		return g_strdup_printf("not usable here (%s)", code);
	}
}

/* Keeps @reason as the support's reason, for as long as the process runs. */
static void
set_reason(
	const gchar **slot,
	gchar        *reason
){
	g_free((gchar *)*slot);
	*slot = reason;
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
	const Filter *f = s->seccomp ? get_filter(SOCKETS_NONE, s->landlock_abi >= 3) : NULL;
	struct sock_fprog program;
	struct sock_fprog *filter = NULL;
	gint answers[3] = { 0, 0, 0 };
	gint fds[2];
	gint ruleset = -1;
	pid_t pid;

	if (f != NULL) {
		/* As in a run, less its own id (the trial's child signals nobody). */
		program.len = (unsigned short)f->n;
		program.filter = (struct sock_filter *)f->code;
		filter = &program;
	}
	if (s->landlock_abi > 0) {
		struct ll_ruleset_attr attr;

		memset(&attr, 0, sizeof(attr));
		attr.handled_access_fs = LL_FS_READ_FILE;
		ruleset = (gint)syscall(SYS_landlock_create_ruleset, &attr, sizeof(guint64), 0);
		if (ruleset < 0) {
			set_reason(&s->landlock_problem, landlock_reason(errno));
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
		set_reason(&s->landlock_problem, landlock_reason(answers[1]));
	}
	if (answers[2] != 0 && s->seccomp) {
		s->seccomp = FALSE;
		set_reason(&s->seccomp_problem, seccomp_reason(answers[2]));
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
		set_reason(&s->landlock_problem, landlock_reason(errno));
		abi = 0;
	}
	s->landlock_abi = (gint)MIN(abi, 255);
#ifdef FILTER_ARCH
	s->seccomp = TRUE;
#else
	set_reason(&s->seccomp_problem, g_strdup("not written for this processor architecture (only x86-64 and ARM64)"));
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
		g_string_append(out, (s.layers & AXIS_SANDBOX_LAYER_FILES) == 0 ?
			"; helper programs run without them, except yt-dlp, which is not run without the file system rules" :
			"; helper programs run without them");
	return g_string_free(out, FALSE);
}

gchar *
axis_sandbox_youtube_problem(void)
{
	AxisSandboxSupport s;

	if (axis_sandbox_get_mode() == AXIS_SANDBOX_OFF)
		return NULL;
	axis_sandbox_get_support(&s);
	if ((s.layers & AXIS_SANDBOX_LAYER_FILES) != 0)
		return NULL;
	return g_strdup_printf("this machine lacks the file system rules (Landlock) of the helper programs' sandbox (%s), "
		"and yt-dlp, which reaches the network and runs YouTube's JavaScript, is never run without them, in best "
		"effort too", missing_reason(&s, AXIS_SANDBOX_LAYER_FILES));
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
	const Filter            *filter;	/* NULL: none */
	struct sock_filter      *code;	/* this run's copy of it, which the child completes */
	struct sock_fprog        program;	/* the copy, as the kernel takes it */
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

/* What a hardware encoder's driver reads besides its devices and the GPU's
 * own folders of /sys (allow_gpu_devices()), as traced for NVENC (libcuda)
 * and VA-API (libva, libdrm, Intel's iHD): the driver's settings in /etc;
 * NVIDIA's parameters, the major numbers (for its capability devices), the
 * loaded modules and the lowest address a mapping may take, in /proc; the
 * memory block size, the PCI bus's list, the DRM nodes' list and NVIDIA's
 * modules, in /sys.  Never /proc or /sys whole. */
static const gchar *const driver_files[] = { "/etc/nvidia", "/etc/OpenCL", "/etc/vulkan", "/etc/glvnd", "/etc/egl",
	"/etc/drirc", "/etc/libva.conf", "/proc/driver/nvidia", "/proc/devices", "/proc/modules",
	"/proc/sys/vm/mmap_min_addr", "/sys/devices/system/memory", "/sys/bus/pci", "/sys/class/drm" };

/* The folder of /sys of each GPU (its PCI device's), which libdrm and the
 * drivers read through /sys/dev/char and /sys/bus/pci: the render nodes'
 * devices, and the devices the NVIDIA driver holds.  Landlock looks at the
 * path a link leads to, so the device's own folder is what is given. */
static void
allow_gpu_devices(Rules *r)
{
	static const struct
	{
		const gchar *dir;
		const gchar *prefix;
		const gchar *below;
	} sources[] = {
		{ "/sys/class/drm", "renderD", "device" },
		{ "/sys/bus/pci/drivers/nvidia", "0", NULL }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(sources); i++) {
		GDir *listing = g_dir_open(sources[i].dir, 0, NULL);
		const gchar *name;

		if (listing == NULL)
			continue;
		while ((name = g_dir_read_name(listing)) != NULL) {
			g_autofree gchar *link = NULL;
			g_autofree gchar *real = NULL;

			if (!g_str_has_prefix(name, sources[i].prefix))
				continue;
			link = g_build_filename(sources[i].dir, name, sources[i].below, NULL);
			real = realpath(link, NULL);
			if (real != NULL && g_str_has_prefix(real, "/sys/devices/"))
				(void)allow_path(r, real, READ_ONLY, FALSE);
			free(g_steal_pointer(&real));
		}
		g_dir_close(listing);
	}
}

/* What yt-dlp, Python and the JavaScript runtime read of /etc: name lookups,
 * certificates, users (for a home folder), file types. */
static const gchar *const network_files[] = { "/etc/resolv.conf", "/etc/hosts", "/etc/nsswitch.conf",
	"/etc/host.conf", "/etc/gai.conf", "/etc/services", "/etc/protocols", "/etc/passwd", "/etc/group",
	"/etc/mime.types", "/etc/os-release", "/etc/timezone", "/etc/ssl", "/etc/ca-certificates", "/etc/pki",
	"/etc/crypto-policies", "/etc/alternatives" };

/*
 * Allows reading the file behind @fd, which the helper is given: it opens it
 * again by /proc/self/fd/N (a DVD's VOB parts, which libdvdread opens by
 * name), and Landlock judges that opening by where the file itself is.  The
 * rule is made from the descriptor, so it is the file the caller opened and
 * checked, whatever its name now leads to; a pipe or a socket needs none
 * (Landlock does not rule the kernel's internal file systems, and refuses a
 * rule on them).
 */
static gboolean
allow_given(
	Rules *r,
	gint   fd
){
	struct ll_path_beneath rule;
	struct stat st;

	if (fstat(fd, &st) != 0) {
		r->problem = g_strdup_printf("its descriptor %d cannot be given to it (%s)", fd, g_strerror(errno));
		return FALSE;
	}
	if (!S_ISREG(st.st_mode))
		return TRUE;
	memset(&rule, 0, sizeof(rule));
	rule.allowed_access = LL_FS_READ_FILE;
	rule.parent_fd = fd;
	if (syscall(SYS_landlock_add_rule, r->ruleset, LL_RULE_PATH_BENEATH, &rule, 0) != 0) {
		r->problem = g_strdup_printf("the file of its descriptor %d cannot be given to it (%s)", fd,
			g_strerror(errno));
		return FALSE;
	}
	return TRUE;
}

static gboolean
build_ruleset(
	AxisSandboxRun        *run,
	const AxisSandboxSpec *spec,
	const gchar *const    *argv,
	const gchar           *working_directory,
	const gint            *given,
	guint                  n_given,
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
	/* A script may connect to any port: its ports are not ruled. */
	if ((layers & AXIS_SANDBOX_LAYER_TCP) != 0 && spec->profile != AXIS_SANDBOX_SCRIPT) {
		attr.handled_access_net |= LL_NET_BIND_TCP | LL_NET_CONNECT_TCP;
		size = 2 * sizeof(guint64);
	}
	if ((layers & AXIS_SANDBOX_LAYER_UDP) != 0 && spec->profile != AXIS_SANDBOX_SCRIPT) {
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
	for (i = 0; given != NULL && i < n_given; i++) {
		if (!allow_given(&r, given[i]))
			goto failed;
	}

	writes = spec->profile != AXIS_SANDBOX_PROBE;
	if (writes && working_directory != NULL && strcmp(working_directory, "/") != 0 &&
	    !allow_path(&r, working_directory, READ_WRITE, TRUE))
		goto failed;

	if (spec->profile == AXIS_SANDBOX_CONVERT && spec->devices) {
		/* The render nodes, never the card nodes (which can take a
		 * display, and which VA-API does not open), and /dev/dri itself to
		 * list (libdrm does); every NVIDIA device node. */
		(void)allow_path(&r, "/dev/dri", LL_FS_READ_DIR, FALSE);
		allow_named(&r, "/dev/dri", "renderD", DEVICE);
		allow_named(&r, "/dev", "nvidia", DEVICE);
		for (i = 0; i < G_N_ELEMENTS(driver_files); i++)
			(void)allow_path(&r, driver_files[i], READ_ONLY, FALSE);
		allow_named(&r, "/sys/module", "nvidia", READ_ONLY);
		allow_gpu_devices(&r);
	}

	if (spec->profile == AXIS_SANDBOX_SCRIPT) {
		for (i = 0; i < G_N_ELEMENTS(network_files); i++)
			(void)allow_path(&r, network_files[i], READ_ONLY, FALSE);
		/* What it starts (curl, jq, its own children) has /proc entries
		 * of its own; what another process keeps there stays behind
		 * Landlock's rule, as for yt-dlp. */
		(void)allow_path(&r, "/proc", READ_ONLY, FALSE);
		(void)allow_path(&r, "/dev/tty", LL_FS_READ_FILE | LL_FS_WRITE_FILE, FALSE);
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
		/* UDP to 53, and the bind to an ephemeral port that the kernel
		 * makes for an unbound socket on its first connect() or send
		 * (the C library's resolver connects its socket): with both UDP
		 * rights handled, that bind is ruled too, and port 0 is "any
		 * ephemeral port", never a chosen one. */
		if ((layers & AXIS_SANDBOX_LAYER_UDP) != 0 &&
		    (!allow_port(&r, LL_NET_CONNECT_SEND_UDP, 53) || !allow_port(&r, LL_NET_BIND_UDP, 0)))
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
	const gint            *given,
	guint                  n_given,
	gchar                **refusal
){
	static const AxisSandboxSpec none = { AXIS_SANDBOX_PROBE, NULL, NULL, NULL, FALSE, { 0 }, 0, FALSE };
	AxisSandboxMode m = axis_sandbox_get_mode();
	AxisSandboxSupport s;
	AxisSandboxRun *run;
	gchar *problem = NULL;
	guint missing;

	g_return_val_if_fail(refusal != NULL, NULL);

	*refusal = NULL;
	if (m == AXIS_SANDBOX_OFF)
		return NULL;
	/* An administrator's choice for that script, never a default. */
	if (spec != NULL && spec->unconfined && spec->profile == AXIS_SANDBOX_SCRIPT)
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
	/* yt-dlp reaches the network and runs a site's JavaScript: never
	 * without the file system rules, in best effort too. */
	if (spec->profile == AXIS_SANDBOX_YOUTUBE && (s.layers & AXIS_SANDBOX_LAYER_FILES) == 0)
		return refuse(NULL, refusal, g_strdup_printf("yt-dlp is never run without the file system rules (Landlock), "
			"which this machine lacks: %s", missing_reason(&s, AXIS_SANDBOX_LAYER_FILES)));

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
	    !build_ruleset(run, spec, argv, working_directory, given, n_given, s.landlock_abi, s.layers, &problem))
		return refuse(run, refusal, problem);
	if ((s.layers & AXIS_SANDBOX_LAYER_SYSCALLS) != 0) {
		run->filter = get_filter(sockets_of(spec->profile, spec->devices),
			(s.layers & AXIS_SANDBOX_LAYER_FILES) != 0 && s.landlock_abi >= 3);
		if (run->filter == NULL)
			return refuse(run, refusal, g_strdup("its system-call filter could not be written"));
		/* The child writes its own process id into this copy. */
		run->code = g_memdup2(run->filter->code, run->filter->n * sizeof(struct sock_filter));
		run->program.len = (unsigned short)run->filter->n;
		run->program.filter = run->code;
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
	if (run->filter != NULL) {
		/* Its own process id, which is also its process group's
		 * (axis-probe-run.c made it a group leader). */
		filter_patch(run->code, run->program.len, run->filter, (guint32)getpid());
		if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &run->program, 0, 0) != 0)
			report(run, STEP_FILTER, errno);
	}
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
	g_free(run->code);
	g_free(run);
}
