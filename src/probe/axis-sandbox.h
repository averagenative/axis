/*
 * axis-sandbox.h - the sandbox around the helper programs (ffprobe, ffmpeg,
 * yt-dlp)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (sandbox-helper-programs.)  Every helper Axis starts goes through
 * axis_probe_run(), in the daemon and in axis-worker alike; this is what that
 * function adds between fork and exec, on top of what it always did (a
 * minimal environment, closed descriptors, a process group of its own and
 * resource limits).  It needs no privilege, no package and no helper
 * program: what an unprivileged process in an unprivileged container can do
 * to itself.  The layers:
 *
 *  - No new privileges (PR_SET_NO_NEW_PRIVS): nothing the helper runs gains
 *    a privilege, and the two layers below are allowed without one.
 *  - The file system rules (Landlock): the helper opens nothing but the
 *    system's programs and libraries (read and run), a few files of /etc and
 *    /dev, its own /proc entry, and what its profile adds.  Media reach it
 *    as descriptors that Axis opened, never by name (those beyond 3 and 4 it
 *    may open again through /proc/self/fd, to read: a DVD's VOB parts).  Where the kernel's
 *    Landlock has them, also: TCP ports (ABI 4), UDP ports (ABI 10), device
 *    control calls (ABI 5), signals and abstract sockets outside the sandbox
 *    (ABI 6), and pathname sockets outside it (ABI 9).
 *  - The system-call filter (seccomp, written here as BPF by hand, no
 *    libseccomp): refuses debugging other processes, mounting, kernel
 *    modules, keys, BPF, performance counters, userfaultfd, io_uring, new
 *    namespaces, handles that bypass paths, truncating by name or by opening
 *    to read, changing a file's mode, owner, extended attributes, times or
 *    inode flags, leaving the process group, the limits and scheduling of
 *    any process but its own, signals outside its own process (yt-dlp's:
 *    to the process that started it, its group or everyone), memory files
 *    that could be run, personalities, any call newer than the filter
 *    ("not here"), and, for every profile but yt-dlp's, making a socket at
 *    all (an encode on the GPU makes a local one it cannot connect, which
 *    NVIDIA's library needs); yt-dlp's makes TCP and UDP sockets over IP,
 *    and routing netlink, nothing else.
 *
 * The profiles (AxisSandboxProfile) say what a helper may touch besides that
 * base.  Which layers a run gets depends on the mode (axis_sandbox_set_mode())
 * and on what the kernel offers, detected once (axis_sandbox_get_support()).
 *
 * The child side (axis_sandbox_run_enter()) makes system calls only, so that
 * it is safe between fork and exec in a threaded program (and under the
 * sanitizers, which the helpers are not built with).  Everything that
 * allocates happens before the fork, in axis_sandbox_run_prepare().
 */

#ifndef AXIS_SANDBOX_H
#define AXIS_SANDBOX_H

#include <glib.h>

G_BEGIN_DECLS

/**
 * AxisSandboxMode:
 * @AXIS_SANDBOX_BEST_EFFORT: apply every layer the kernel offers, run the
 *   helper whatever is missing, and say what is missing (the default); but
 *   never yt-dlp without the file system rules
 * @AXIS_SANDBOX_ENFORCE: a helper is not run when one of the required
 *   layers (%AXIS_SANDBOX_REQUIRED) cannot be applied, or a rule its profile
 *   needs cannot be made
 * @AXIS_SANDBOX_OFF: none of the layers; the resource limits, the minimal
 *   environment, the closed descriptors and the process group stay
 */
typedef enum
{
	AXIS_SANDBOX_BEST_EFFORT = 0,
	AXIS_SANDBOX_ENFORCE,
	AXIS_SANDBOX_OFF
} AxisSandboxMode;

/**
 * AxisSandboxProfile:
 * @AXIS_SANDBOX_PROBE: reads only the descriptors it is given and writes
 *   only its pipes; no network.  ffprobe, every ffmpeg run that measures or
 *   lists, and the version queries.  The zero value: a spec that names no
 *   profile gets the tightest.
 * @AXIS_SANDBOX_CONVERT: an encode: as the probe, and it may write its
 *   working directory (a private scratch directory); with @devices, the
 *   GPU's device nodes and the driver files the hardware encoders read.  No
 *   network.
 * @AXIS_SANDBOX_YOUTUBE: yt-dlp, and the ffmpeg and JavaScript runtime it
 *   starts (they inherit the same sandbox): reads the network
 *   configuration and the certificates of /etc, writes its working directory
 *   (the fetch's folder) and the folders the caller names (its cache and
 *   temporary folder), and connects to the network: TCP to the ports named
 *   (by default 443 and 80) and to 53, and UDP to 53, where the kernel can
 *   restrict ports.  Never run without the file system rules, whatever the
 *   mode but off.
 * @AXIS_SANDBOX_COMPILE: the C compiler, compiling a plugin's source: as
 *   the probe, and it may write its working directory (a private folder that
 *   holds the source, and where its object and its temporary files are
 *   written) and read the folders the caller names (the plugin header).  No
 *   network.
 * @AXIS_SANDBOX_SCRIPT: a script that Run scripts starts: as the probe, and
 *   it may write its working directory (its private home), read and write
 *   the folders the caller names, read the network configuration and the
 *   certificates of /etc and /proc, and make TCP and UDP sockets over IP to
 *   any port.  Unless an administrator runs it unconfined (@unconfined).
 */
typedef enum
{
	AXIS_SANDBOX_PROBE = 0,
	AXIS_SANDBOX_CONVERT,
	AXIS_SANDBOX_YOUTUBE,
	AXIS_SANDBOX_COMPILE,
	AXIS_SANDBOX_SCRIPT
} AxisSandboxProfile;

/* The layers, as bits. */
#define AXIS_SANDBOX_LAYER_NO_NEW_PRIVS  (1u << 0)
#define AXIS_SANDBOX_LAYER_FILES         (1u << 1)	/* Landlock, any ABI */
#define AXIS_SANDBOX_LAYER_SYSCALLS      (1u << 2)	/* seccomp */
#define AXIS_SANDBOX_LAYER_TCP           (1u << 3)	/* Landlock ABI 4 */
#define AXIS_SANDBOX_LAYER_DEVICE_CALLS  (1u << 4)	/* Landlock ABI 5 */
#define AXIS_SANDBOX_LAYER_SCOPES        (1u << 5)	/* Landlock ABI 6 */
#define AXIS_SANDBOX_LAYER_UNIX_SOCKETS  (1u << 6)	/* Landlock ABI 9 */
#define AXIS_SANDBOX_LAYER_UDP           (1u << 7)	/* Landlock ABI 10 */
#define AXIS_SANDBOX_N_LAYERS            8

#define AXIS_SANDBOX_LAYERS_ALL          ((1u << AXIS_SANDBOX_N_LAYERS) - 1)

/* What enforce insists on.  The rest add to them where the kernel has them:
 * without TCP and UDP ports, a profile with no network still makes no
 * socket (the filter); without device calls, a helper still opens no device
 * it is not given; without scopes, the filter still keeps it from
 * signalling the process that started it. */
#define AXIS_SANDBOX_REQUIRED (AXIS_SANDBOX_LAYER_NO_NEW_PRIVS | AXIS_SANDBOX_LAYER_FILES | \
                               AXIS_SANDBOX_LAYER_SYSCALLS)

/* The default TCP ports of the YouTube profile, when the spec names none. */
#define AXIS_SANDBOX_YOUTUBE_PORTS { 443, 80 }

/* The most ports a spec may name. */
#define AXIS_SANDBOX_MAX_PORTS 8

/**
 * AxisSandboxSpec:
 * @profile: what the helper is (see #AxisSandboxProfile)
 * @command: (nullable): the words of the command before the tool's own
 *   arguments (a configured "/bin/sh script.sh" prefix, or the program
 *   alone), ended by %NULL: each that is an absolute path to a regular file
 *   may be read and run.  argv[0] always may.
 * @read: (nullable): more files or folders it may read, ended by %NULL
 *   (yt-dlp's empty home; a test's fixtures).  One that does not exist is
 *   left out.
 * @write: (nullable): more files or folders it may read and write, ended by
 *   %NULL (yt-dlp's cache and temporary folder; a test's records).  One
 *   that does not exist is left out.
 * @devices: (%AXIS_SANDBOX_CONVERT) the GPU: the render nodes of /dev/dri
 *   (not the card nodes), the NVIDIA device nodes, and to read, what the
 *   drivers look at: the GPUs' own folders of /sys, NVIDIA's entries of
 *   /proc and /sys, the module and PCI lists (axis_sandbox_argv_uses_gpu()
 *   says whether a command needs it)
 * @ports: (%AXIS_SANDBOX_YOUTUBE) the TCP ports it may connect to, besides
 *   53; none: %AXIS_SANDBOX_YOUTUBE_PORTS
 * @n_ports: how many, at most %AXIS_SANDBOX_MAX_PORTS
 * @unconfined: (%AXIS_SANDBOX_SCRIPT) none of the layers for this run,
 *   whatever the mode: an administrator chose it for a script, which then
 *   does what Axis's user can (the resource limits, the minimal environment,
 *   the closed descriptors and the process group stay)
 *
 * A zeroed spec is the probe profile with nothing added.  The working
 * directory of the run (AxisProbeRunSpec's) is written to by the convert
 * and YouTube profiles, and only read by the probe profile.
 */
typedef struct
{
	AxisSandboxProfile  profile;
	const gchar *const *command;
	const gchar *const *read;
	const gchar *const *write;
	gboolean            devices;
	guint16             ports[AXIS_SANDBOX_MAX_PORTS];
	guint               n_ports;
	gboolean            unconfined;
} AxisSandboxSpec;

/**
 * AxisSandboxSupport:
 * @landlock_abi: the kernel's Landlock ABI version, 0 when there is none
 * @landlock_problem: (nullable): why there is none, a sentence fragment
 *   ("switched off when the kernel started: landlock is not in its lsm=
 *   list")
 * @seccomp: a system-call filter can be installed
 * @seccomp_problem: (nullable): why not
 * @no_new_privs: no new privileges can be set (always, since Linux 3.5)
 * @no_new_privs_inherited: this process already has it (a container's
 *   no-new-privileges, or a service manager's)
 * @layers: the layers this machine offers (AXIS_SANDBOX_LAYER_*)
 *
 * Read once, the first time anything asks, by trying them in a child that
 * exits at once: what a container's own filter refuses counts as missing.
 */
typedef struct
{
	gint         landlock_abi;
	const gchar *landlock_problem;
	gboolean     seccomp;
	const gchar *seccomp_problem;
	gboolean     no_new_privs;
	gboolean     no_new_privs_inherited;
	guint        layers;
} AxisSandboxSupport;

void
axis_sandbox_get_support(AxisSandboxSupport *support);

/* The mode for every run started from now on (process-wide). */
void
axis_sandbox_set_mode(AxisSandboxMode mode);

AxisSandboxMode
axis_sandbox_get_mode(void);

/* "enforce", "best_effort", "off". */
const gchar *
axis_sandbox_mode_to_string(AxisSandboxMode mode);

gboolean
axis_sandbox_mode_parse(
	const gchar     *text,
	AxisSandboxMode *mode
);

/* The layers each run gets now: none when off, else what the machine
 * offers.  (Under enforce, a run without the required ones is refused.) */
guint
axis_sandbox_get_active(void);

/* The required layers this machine lacks (whatever the mode). */
guint
axis_sandbox_get_missing_required(void);

/* "the file system rules (Landlock)": a layer's name in a sentence. */
const gchar *
axis_sandbox_layer_describe(guint layer);

/* "files", "system_calls": a layer's word in the worker protocol and the
 * database, or NULL for no single layer. */
const gchar *
axis_sandbox_layer_word(guint layer);

/* The layer of a word, or 0. */
guint
axis_sandbox_layer_from_word(const gchar *word);

/* Layers as a comma-separated list of words ("files,system_calls"). */
gchar *
axis_sandbox_layers_to_words(guint layers);

/* The words back (each known word once; FALSE for anything else). */
gboolean
axis_sandbox_layers_from_words(
	const gchar *text,
	guint       *layers
);

/*
 * One line for the log at start and when the mode changes: the mode, each
 * layer applied, each missing with its reason.  Transfer full.
 */
gchar *
axis_sandbox_describe(void);

/* Whether a command runs a hardware encoder or decoder (an NVENC or VA-API
 * encoder, -hwaccel, a VA-API device): the convert profile's @devices. */
gboolean
axis_sandbox_argv_uses_gpu(const gchar *const *argv);

/* The words of two commands (each nullable) as one %NULL-ended list, for
 * @command when a caller runs either (ffmpeg's and ffprobe's).  The strings
 * are not copied; free with g_ptr_array_unref(). */
GPtrArray *
axis_sandbox_command_join(
	const gchar *const *first,
	const gchar *const *second
);

/* ── One run ────────────────────────────────────────────────────── */

typedef struct _AxisSandboxRun AxisSandboxRun;

/**
 * axis_sandbox_run_prepare:
 * @spec: what the helper may touch
 * @argv: the command
 * @working_directory: (nullable): the run's working directory; %NULL is "/"
 * @given: (array length=n_given) (nullable): the descriptors the helper is
 *   given beyond 3 and 4 (AxisProbeRunSpec's extra ones), which it may open
 *   again by /proc/self/fd/N to read (Landlock judges such an opening by
 *   the file's own path, wherever it is): a rule on each file itself, made
 *   from the descriptor, never from a name or for its folder
 * @n_given: how many
 * @refusal: (out) (transfer full): why the helper must not run, or %NULL
 *
 * Builds what the child applies: the Landlock ruleset (opening each path it
 * names, here, before the fork) and the filter.  Under enforce, a missing
 * required layer refuses the run; in any mode, a path the profile needs (the
 * working directory it writes) or a given file that cannot be given refuses
 * it.  A refusal is counted (axis_sandbox_get_refusals()).
 *
 * Returns: (transfer full) (nullable): the run, or %NULL: with *@refusal set,
 *   the helper is not to run; without, it runs with no sandbox (off)
 */
AxisSandboxRun *
axis_sandbox_run_prepare(
	const AxisSandboxSpec *spec,
	const gchar *const    *argv,
	const gchar           *working_directory,
	const gint            *given,
	guint                  n_given,
	gchar                **refusal
);

/*
 * In the child, between fork and exec, last: applies the layers.  System
 * calls only.  When one fails it writes which to the run's status pipe and
 * exits with status 127; it returns only when all are in place.
 */
void
axis_sandbox_run_enter(const AxisSandboxRun *run);

/* In the parent once the child is started: closes the child's end of the
 * status pipe. */
void
axis_sandbox_run_started(AxisSandboxRun *run);

/* In the parent once the child is reaped: why the child could not apply
 * the sandbox (it then ran nothing), or %NULL.  Transfer full. */
gchar *
axis_sandbox_run_failure(AxisSandboxRun *run);

/* The layers this run applies. */
guint
axis_sandbox_run_get_layers(const AxisSandboxRun *run);

void
axis_sandbox_run_free(AxisSandboxRun *run);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisSandboxRun, axis_sandbox_run_free)

/**
 * axis_sandbox_get_refusals:
 * @count: (out) (optional): how many runs were refused since the mode was
 *   last set
 * @last_us: (out) (optional): when the last was (g_get_real_time()), 0 for
 *   none
 * @last_reason: (out) (optional) (transfer full): its reason
 */
void
axis_sandbox_get_refusals(
	guint64  *count,
	gint64   *last_us,
	gchar   **last_reason
);

/*
 * Why yt-dlp is not run now (the YouTube profile needs the file system
 * rules, in best effort too), or %NULL: the mode is off, or the machine has
 * them.  A phrase for a sentence.  Transfer full.
 */
gchar *
axis_sandbox_youtube_problem(void);

/* For tests: the machine is taken to lack @layers (0 restores it). */
void
axis_sandbox_test_hide(guint layers);

/* The highest system call number the filter knows; above it, ENOSYS. */
#define AXIS_SANDBOX_FILTER_LAST_NR 471

/*
 * For tests: a copy of a profile's filter as the kernel takes it (struct
 * sock_filter[@length]), with @own written in as the helper's process id,
 * so that a test can run it on calls it cannot make for real.  %NULL where
 * this architecture has none.  Free with g_free().
 */
gpointer
axis_sandbox_test_filter(
	AxisSandboxProfile  profile,
	gboolean            devices,
	gboolean            truncate_ruled,
	guint32             own,
	guint              *length
);

G_END_DECLS

#endif /* AXIS_SANDBOX_H */
