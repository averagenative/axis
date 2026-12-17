/*
 * axis-probe-run.c - running the probe tool as a contained subprocess
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "probe/axis-probe-run.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "library/axis-library-name.h"
#include "probe/axis-sandbox.h"

/* The child's descriptors 3 (to read) and 4 (to write). */
#define CHILD_FD 3
#define CHILD_OUTPUT_FD 4

/* How long a killed child is waited for before it is given to a reaper
 * thread, and how long after its exit the pipes are drained. */
#define REAP_WAIT_MS   5000
#define DRAIN_AFTER_EXIT_MS 2000

#define READ_CHUNK 65536

#ifndef IOPRIO_WHO_PROCESS
#define IOPRIO_WHO_PROCESS 1
#endif
#define IOPRIO_CLASS_IDLE_VALUE (3 << 13)

/* How many times, 5 ms apart, a supervisor looks for what it must reap
 * before it gives up. */
#define SUPERVISOR_TURNS 400

static gint started_total;	/* atomic */
static gint unreaped_total;	/* atomic */
static gint supervisor_gives_up;	/* atomic; tests */

typedef struct
{
	guint64 memory_limit;
	guint   cpu_seconds;
	guint   cpu_grace;
	gboolean oom_first;
	guint64 file_size_limit;
	pid_t   parent;
	const AxisSandboxRun *sandbox;	/* NULL: none (off) */
	gboolean supervised;
} ChildLimits;

/* ── The child, between fork and exec ───────────────────────────── */

static void
set_limit(
	int     resource,
	guint64 value
){
	struct rlimit limit;

	limit.rlim_cur = (rlim_t)value;
	limit.rlim_max = (rlim_t)value;
	(void)setrlimit(resource, &limit);
}

/* The CPU limit: SIGXCPU at @seconds and SIGKILL @grace seconds later; with
 * no grace, both at once, which the kernel makes SIGKILL. */
static void
set_cpu_limit(
	guint seconds,
	guint grace
){
	struct rlimit limit;

	limit.rlim_cur = (rlim_t)seconds;
	limit.rlim_max = (rlim_t)seconds + (rlim_t)grace;
	(void)setrlimit(RLIMIT_CPU, &limit);
}

/* The out-of-memory killer's score, at its most: this tool first.  Raising
 * it needs no privilege; a failure (no /proc) is ignored.  Safe between fork
 * and exec: open, write and close only. */
static void
oom_score_first(void)
{
	int fd = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);

	if (fd < 0)
		return;
	(void)!write(fd, "1000", 4);
	(void)close(fd);
}

/* ── The supervisor ─────────────────────────────────────────────── */

/* The children of this process, ended; their children become this one's, so
 * that asked often enough, all are.  %FALSE when there is none. */
static gboolean
end_children(void)
{
	gchar text[4096];
	gssize n;
	gssize i;
	pid_t pid = 0;
	gboolean any = FALSE;
	/* A process with one thread: its children are its first thread's. */
	gint fd = open("/proc/thread-self/children", O_RDONLY | O_CLOEXEC);

	if (fd < 0)
		return FALSE;
	while ((n = read(fd, text, sizeof(text))) > 0) {
		for (i = 0; i < n; i++) {
			if (text[i] >= '0' && text[i] <= '9') {
				pid = pid * 10 + (text[i] - '0');
			} else {
				if (pid > 1) {
					(void)kill(pid, SIGKILL);
					any = TRUE;
				}
				pid = 0;
			}
		}
	}
	if (pid > 1) {
		(void)kill(pid, SIGKILL);
		any = TRUE;
	}
	close(fd);
	return any;
}

/* Waits for @child, then ends whatever it left.  Never returns; calls only
 * what is safe in a child of a program with threads. */
static void
supervise(pid_t child)
{
	struct timespec pause_for = { 0, 5 * 1000 * 1000 };
	sigset_t set;
	/* The child's wait status once its end is seen.  Until then that of a
	 * process killed by SIGKILL (the signal's number, and nothing else), and
	 * it stays so when the end is never seen: told to end, this kills the
	 * child and gives up on reaping it after a while (stuck in the kernel on
	 * a hung mount or a failing disk).  Never "exited with 0" by default,
	 * which the caller takes for the program's own answer (of a decision
	 * script: no objection). */
	int status = SIGKILL;
	G_STATIC_ASSERT(WIFSIGNALED(SIGKILL) && WTERMSIG(SIGKILL) == SIGKILL);
	int other;
	gboolean over = FALSE;
	guint turns = g_atomic_int_get(&supervisor_gives_up) ? 0 : SUPERVISOR_TURNS;
	guint i;

	/* Nothing of the daemon's, and not the pipes: their end must be seen
	 * when the script's own copies are closed. */
	if (syscall(SYS_close_range, 0U, ~0U, 0U) != 0) {
		for (i = 0; i < 4096; i++)
			(void)close((int)i);
	}
	sigemptyset(&set);
	sigaddset(&set, SIGCHLD);
	sigaddset(&set, SIGTERM);
	while (!over) {
		siginfo_t info;
		pid_t pid;

		if (sigwaitinfo(&set, &info) < 0) {
			/* Interrupted (by a handler the daemon left, or a stop and a
			 * continue): nothing was taken, and @info holds nothing. */
			if (errno == EINTR)
				continue;
			break;
		}
		if (info.si_signo == SIGTERM)
			break;
		while ((pid = waitpid(-1, &other, WNOHANG)) > 0) {
			if (pid == child) {
				status = other;
				over = TRUE;
			}
		}
	}
	/* Not once its end was seen: the number may be another process's by now. */
	if (!over)
		(void)kill(child, SIGKILL);
	/* A fork bomb is outrun for a while, not for ever. */
	for (i = 0; i < turns; i++) {
		pid_t pid;

		(void)end_children();
		while ((pid = waitpid(-1, &other, WNOHANG)) > 0) {
			if (pid == child && !over)
				status = other;
		}
		if (pid < 0 && errno == ECHILD)
			break;
		(void)nanosleep(&pause_for, NULL);
	}
	/* Ended by a signal, or not seen to end: this ends by the same signal
	 * (SIGKILL needs no handler put back, and cannot be blocked). */
	if (WIFSIGNALED(status)) {
		struct sigaction dfl;

		memset(&dfl, 0, sizeof(dfl));
		dfl.sa_handler = SIG_DFL;
		(void)sigaction(WTERMSIG(status), &dfl, NULL);
		sigemptyset(&set);
		(void)sigprocmask(SIG_SETMASK, &set, NULL);
		(void)kill(getpid(), WTERMSIG(status));
		_exit(128 + WTERMSIG(status));
	}
	_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
}

/* In the child, before it becomes the program: it becomes the supervisor, and
 * a child of its own the program. */
static void
begin_supervision(void)
{
	sigset_t set;
	sigset_t before;
	pid_t supervisor = getpid();
	pid_t child;

	(void)prctl(PR_SET_CHILD_SUBREAPER, 1);
	/* Told when the daemon ends, and not ended itself: there is something
	 * to do then. */
	(void)prctl(PR_SET_PDEATHSIG, SIGTERM);
	sigemptyset(&set);
	sigaddset(&set, SIGCHLD);
	sigaddset(&set, SIGTERM);
	(void)sigprocmask(SIG_BLOCK, &set, &before);
	child = fork();
	if (child < 0)
		_exit(127);
	if (child > 0)
		supervise(child);
	(void)sigprocmask(SIG_SETMASK, &before, NULL);
	(void)prctl(PR_SET_PDEATHSIG, SIGKILL);
	if (getppid() != supervisor)
		_exit(127);
}

/* Only calls that are safe between fork and exec. */
static void
child_setup(gpointer data)
{
	const ChildLimits *limits = data;

	/* A tool never outlives the process that runs it: if that process is
	 * killed (SIGKILL leaves it no say), the tool is killed too.  The
	 * signal follows the thread that forked, which waits in
	 * axis_probe_run() until the tool has exited.  If the parent died
	 * before this, the tool does not start. */
	(void)prctl(PR_SET_PDEATHSIG, SIGKILL);
	if (getppid() != limits->parent)
		_exit(127);
	(void)setpgid(0, 0);
	(void)setpriority(PRIO_PROCESS, 0, 19);
	(void)syscall(SYS_ioprio_set, IOPRIO_WHO_PROCESS, 0, IOPRIO_CLASS_IDLE_VALUE);

	/*
	 * No core dump of a tool that crashes on a hostile file: its memory
	 * holds pieces of the user's media, and a crash is something Axis
	 * records itself.  The limit is 1, not 0: where the system's crash
	 * handler is a pipe (systemd-coredump, the usual case), the kernel
	 * ignores a limit of 0 and runs the handler anyway, but treats 1 as
	 * "do not dump".  Where cores are plain files, 1 byte is as good as
	 * none.
	 */
	set_limit(RLIMIT_CORE, 1);
	set_limit(RLIMIT_FSIZE, limits->file_size_limit);
	set_limit(RLIMIT_NOFILE, 64);
	if (limits->memory_limit > 0)
		set_limit(RLIMIT_AS, limits->memory_limit);
	set_cpu_limit(limits->cpu_seconds, limits->cpu_grace);
	if (limits->oom_first)
		oom_score_first();
	/* The supervisor first, outside the sandbox: it must fork, signal and
	 * reap what the program leaves behind (axis-plugin-host.c). */
	if (limits->supervised)
		begin_supervision();

	/* Last, so that nothing above is refused by it: no new privileges, the
	 * file system rules and the system-call filter (axis-sandbox.h).  When
	 * one cannot be applied, the child says which on the run's status pipe
	 * and exits without running the tool. */
	axis_sandbox_run_enter(limits->sandbox);
}

/* ── Waiting ────────────────────────────────────────────────────── */

typedef struct
{
	GPid pid;
} Reaper;

static gpointer
reaper_thread(gpointer data)
{
	Reaper *reaper = data;
	int status;

	while (waitpid(reaper->pid, &status, 0) < 0 && errno == EINTR)
		;
	g_atomic_int_add(&unreaped_total, -1);
	g_free(reaper);
	return NULL;
}

static void
kill_group(GPid pid)
{
	(void)kill(-pid, SIGKILL);
	(void)kill(pid, SIGKILL);
}

/* Whether the child has exited, without reaping it. */
static gboolean
has_exited(GPid pid)
{
	siginfo_t info;

	memset(&info, 0, sizeof(info));
	if (waitid(P_PID, (id_t)pid, &info, WEXITED | WNOHANG | WNOWAIT) != 0)
		return errno == ECHILD;
	return info.si_pid != 0;
}

/* A supervisor is told to end everything first; ended at once, it could not. */
static void
kill_run(
	GPid     pid,
	gboolean supervised
){
	gint64 until = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;

	if (supervised)
		(void)kill(pid, SIGTERM);
	while (supervised && !has_exited(pid) && g_get_monotonic_time() < until)
		g_usleep(2000);
	kill_group(pid);
}

/* Reaps the child, waiting up to REAP_WAIT_MS; FALSE if it would not die. */
static gboolean
reap(
	GPid  pid,
	int  *wstatus
){
	gint64 deadline = g_get_monotonic_time() + REAP_WAIT_MS * 1000;

	for (;;) {
		pid_t r = waitpid(pid, wstatus, WNOHANG);

		if (r == pid)
			return TRUE;
		if (r < 0 && errno != EINTR) {
			/* Somebody else reaped it: its status is not known, which
			 * is neither an exit nor a signal. */
			*wstatus = -1;
			return TRUE;
		}
		if (g_get_monotonic_time() >= deadline)
			return FALSE;
		g_usleep(2000);
	}
}

/* Reads what is there, at most a few chunks (a child writing without end
 * must not keep the loop from looking at the clock); returns FALSE at the
 * end of the stream (*@ended TRUE, when given) or on an error that ends
 * it. */
static gboolean
drain(
	gint        *fd,
	GByteArray  *into,
	guint64     *count,
	gsize        cap,
	gboolean     is_output,
	gboolean     discard,
	gboolean     keep_start,
	gboolean    *too_much,
	guint8      *chunk,
	void       (*piece)(const guint8 *data, gsize length, gpointer user_data),
	gpointer     piece_data,
	gboolean    *ended
){
	guint turns;

	for (turns = 0; turns < 16; turns++) {
		gssize n = read(*fd, chunk, READ_CHUNK);

		if (n > 0) {
			guint64 had = discard ? *count : into->len;
			gsize room = cap > had ? (gsize)(cap - had) : 0;

			if ((gsize)n > room) {
				/* Beyond the cap: standard output is a breach, standard
				 * error is simply dropped. */
				if (is_output && !keep_start)
					*too_much = TRUE;
				n = (gssize)room;
			}
			if (n > 0 && !discard)
				g_byte_array_append(into, chunk, (guint)n);
			if (n > 0 && piece != NULL)
				piece(chunk, (gsize)n, piece_data);
			if (count != NULL)
				*count += (guint64)n;
			if (*too_much)
				return TRUE;
			continue;
		}
		if (n == 0) {
			close(*fd);
			*fd = -1;
			if (ended != NULL)
				*ended = TRUE;
			return FALSE;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			return TRUE;
		close(*fd);
		*fd = -1;
		return FALSE;
	}
	return TRUE;
}

static const gchar *const child_env[] = {
	"PATH=/usr/local/bin:/usr/bin:/bin",
	"LC_ALL=C",
	"AV_LOG_FORCE_NOCOLOR=1",
	NULL
};

void
axis_probe_run(
	const AxisProbeRunSpec *spec,
	AxisProbeRunResult     *result
){
	ChildLimits limits;
	GError *error = NULL;
	gint source_fds[2 + AXIS_PROBE_RUN_MAX_EXTRA_FDS];
	gint target_fds[2 + AXIS_PROBE_RUN_MAX_EXTRA_FDS];
	guint n_fds = 0;
	gint out_fd = -1;
	gint err_fd = -1;
	GPid pid = 0;
	gint64 started;
	gint64 deadline;
	gint64 exit_seen = 0;
	gboolean exited = FALSE;
	gboolean too_much = FALSE;
	AxisProbeRunStatus forced = AXIS_PROBE_RUN_OK;
	GPollFD cancel_poll;
	gboolean has_cancel_poll = FALSE;
	guint8 *chunk;
	int wstatus = 0;
	gboolean reaped;
	g_autofree const gchar **env = NULL;
	g_autoptr(AxisSandboxRun) sandbox = NULL;
	g_autofree gchar *refusal = NULL;
	g_autofree gchar *sandbox_failure = NULL;
	guint n_env = 0;
	guint e;

	g_return_if_fail(spec != NULL && spec->argv != NULL && spec->argv[0] != NULL);
	g_return_if_fail(result != NULL);

	memset(result, 0, sizeof(*result));
	result->output = g_byte_array_new();
	result->errors = g_byte_array_new();

	limits.memory_limit = spec->memory_limit;
	limits.cpu_seconds = spec->cpu_seconds > 0 ? spec->cpu_seconds : spec->timeout_ms / 1000 + 10;
	limits.cpu_grace = spec->cpu_grace;
	limits.oom_first = spec->oom_first;
	limits.file_size_limit = spec->file_size_limit;
	limits.parent = getpid();
	limits.supervised = spec->supervised;
	/* Not begun to be ended at once. */
	if (spec->cancellable != NULL && g_cancellable_is_cancelled(spec->cancellable)) {
		result->status = AXIS_PROBE_RUN_CANCELLED;
		return;
	}

	/* The sandbox is made here, before the fork; the child only applies it.
	 * A run it refuses is not started, and reads as one that could not be
	 * started: the tool cannot run, which is not the file's fault. */
	if (spec->n_extra_fds > AXIS_PROBE_RUN_MAX_EXTRA_FDS) {
		result->status = AXIS_PROBE_RUN_SPAWN_FAILED;
		result->message = g_strdup("too many descriptors to pass");
		return;
	}
	sandbox = axis_sandbox_run_prepare(&spec->sandbox, spec->argv, spec->working_directory, spec->extra_fds,
		spec->n_extra_fds, &refusal);
	if (sandbox == NULL && refusal != NULL) {
		result->status = AXIS_PROBE_RUN_SPAWN_FAILED;
		result->sandbox_refused = TRUE;
		result->message = g_steal_pointer(&refusal);
		return;
	}
	limits.sandbox = sandbox;

	if (spec->fd >= 0) {
		source_fds[n_fds] = spec->fd;
		target_fds[n_fds] = CHILD_FD;
		n_fds++;
	}
	/* 0 to 2 are the standard streams, never an output: 0 is "none". */
	if (spec->output_fd > 2) {
		source_fds[n_fds] = spec->output_fd;
		target_fds[n_fds] = CHILD_OUTPUT_FD;
		n_fds++;
	}
	for (e = 0; e < spec->n_extra_fds; e++) {
		source_fds[n_fds] = spec->extra_fds[e];
		target_fds[n_fds] = AXIS_PROBE_RUN_FIRST_EXTRA_FD + (gint)e;
		n_fds++;
	}
	/* The minimal environment, then what the caller names. */
	for (e = 0; spec->environment != NULL && spec->environment[e] != NULL; e++)
		;
	env = g_new0(const gchar *, G_N_ELEMENTS(child_env) + e);
	for (e = 0; child_env[e] != NULL; e++)
		env[n_env++] = child_env[e];
	for (e = 0; spec->environment != NULL && spec->environment[e] != NULL; e++)
		env[n_env++] = spec->environment[e];
	started = g_get_monotonic_time();

	if (!g_spawn_async_with_pipes_and_fds(spec->working_directory != NULL ? spec->working_directory : "/",
	                                      (const gchar * const *)spec->argv, env,
	                                      G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_CLOEXEC_PIPES |
	                                      G_SPAWN_STDIN_FROM_DEV_NULL,
	                                      child_setup, &limits, -1, -1, -1,
	                                      n_fds > 0 ? source_fds : NULL,
	                                      n_fds > 0 ? target_fds : NULL,
	                                      n_fds, &pid, NULL, &out_fd, &err_fd, &error)) {
		result->status = AXIS_PROBE_RUN_SPAWN_FAILED;
		result->message = axis_library_text_clean(error->message, 200);
		g_error_free(error);
		return;
	}
	axis_sandbox_run_started(sandbox);
	result->pid = pid;
	g_atomic_int_inc(&started_total);

	(void)fcntl(out_fd, F_SETFL, fcntl(out_fd, F_GETFL) | O_NONBLOCK);
	(void)fcntl(err_fd, F_SETFL, fcntl(err_fd, F_GETFL) | O_NONBLOCK);
	if (spec->cancellable != NULL)
		has_cancel_poll = g_cancellable_make_pollfd(spec->cancellable, &cancel_poll);

	chunk = g_malloc(READ_CHUNK);
	deadline = started + (gint64)MAX(spec->timeout_ms, 100u) * 1000;

	for (;;) {
		GPollFD fds[3];
		guint n = 0;
		guint out_slot = 0;
		guint err_slot = 0;
		guint cancel_slot = 0;
		gint64 now = g_get_monotonic_time();
		gint wait_ms;

		if (!exited && has_exited(pid)) {
			exited = TRUE;
			exit_seen = now;
			/* Anything it left behind goes with it, so that the pipes
			 * close. */
			kill_group(pid);
		}
		if (too_much) {
			forced = AXIS_PROBE_RUN_TOO_MUCH;
			break;
		}
		if (!exited && now >= deadline) {
			forced = AXIS_PROBE_RUN_TIMEOUT;
			break;
		}
		if (!exited && spec->cancellable != NULL && g_cancellable_is_cancelled(spec->cancellable)) {
			forced = AXIS_PROBE_RUN_CANCELLED;
			break;
		}
		if (exited && out_fd < 0 && err_fd < 0)
			break;
		if (exited && now - exit_seen > DRAIN_AFTER_EXIT_MS * 1000)
			break;

		if (out_fd >= 0) {
			out_slot = n;
			fds[n].fd = out_fd;
			fds[n].events = G_IO_IN | G_IO_HUP | G_IO_ERR;
			fds[n].revents = 0;
			n++;
		}
		if (err_fd >= 0) {
			err_slot = n;
			fds[n].fd = err_fd;
			fds[n].events = G_IO_IN | G_IO_HUP | G_IO_ERR;
			fds[n].revents = 0;
			n++;
		}
		if (has_cancel_poll) {
			cancel_slot = n;
			fds[n] = cancel_poll;
			fds[n].revents = 0;
			n++;
		}

		if (out_fd < 0 && err_fd < 0)
			wait_ms = 3;
		else if (exited)
			wait_ms = 20;
		else
			wait_ms = (gint)MIN((deadline - now) / 1000 + 1, (gint64)100);
		if (wait_ms < 1)
			wait_ms = 1;
		g_poll(fds, n, wait_ms);

		if (out_fd >= 0 && (out_slot < n) && fds[out_slot].revents != 0)
			drain(&out_fd, result->output, &result->output_bytes, spec->output_cap, TRUE, spec->discard_output,
				spec->keep_start, &too_much, chunk, spec->output_func, spec->output_data, NULL);
		if (err_fd >= 0 && (err_slot < n) && fds[err_slot].revents != 0)
			drain(&err_fd, result->errors, NULL, spec->error_cap, FALSE, FALSE, FALSE, &too_much, chunk, NULL, NULL,
				&result->errors_ended);
		(void)cancel_slot;
	}

	/* Whatever way out of the loop: the group goes, once more, while the
	 * leader is still unreaped (so its process group id cannot have been
	 * handed to anything else), then the leader is reaped. */
	kill_run(pid, spec->supervised);
	if (out_fd >= 0)
		close(out_fd);
	if (err_fd >= 0)
		close(err_fd);
	out_fd = err_fd = -1;
	reaped = reap(pid, &wstatus);
	if (!reaped) {
		Reaper *reaper = g_new0(Reaper, 1);

		reaper->pid = pid;
		g_atomic_int_inc(&unreaped_total);
		g_thread_unref(g_thread_new("axis-probe-reap", reaper_thread, reaper));
		forced = AXIS_PROBE_RUN_UNKILLABLE;
	}

	if (has_cancel_poll)
		g_cancellable_release_fd(spec->cancellable);
	g_free(chunk);

	result->elapsed_ms = (g_get_monotonic_time() - started) / 1000;
	/* A child that could not apply its sandbox ran nothing. */
	if (reaped && (sandbox_failure = axis_sandbox_run_failure(sandbox)) != NULL) {
		result->status = AXIS_PROBE_RUN_SPAWN_FAILED;
		result->sandbox_refused = TRUE;
		result->exit_status = 0;
		result->message = g_steal_pointer(&sandbox_failure);
		return;
	}
	if (forced != AXIS_PROBE_RUN_OK) {
		result->status = forced;
		result->exit_status = reaped && WIFSIGNALED(wstatus) ? WTERMSIG(wstatus) : 0;
	} else if (WIFEXITED(wstatus)) {
		result->exit_status = WEXITSTATUS(wstatus);
		result->status = result->exit_status == 0 ? AXIS_PROBE_RUN_OK : AXIS_PROBE_RUN_EXITED;
	} else if (WIFSIGNALED(wstatus)) {
		result->exit_status = WTERMSIG(wstatus);
		result->status = AXIS_PROBE_RUN_SIGNALLED;
	} else {
		result->status = AXIS_PROBE_RUN_EXITED;
		result->exit_status = -1;
	}
}

void
axis_probe_run_result_clear(AxisProbeRunResult *result)
{
	if (result == NULL)
		return;

	if (result->output != NULL)
		g_byte_array_unref(result->output);
	if (result->errors != NULL)
		g_byte_array_unref(result->errors);
	g_free(result->message);
	memset(result, 0, sizeof(*result));
}

guint64
axis_probe_run_get_started(void)
{
	return (guint64)(guint)g_atomic_int_get(&started_total);
}

guint
axis_probe_run_get_unreaped(void)
{
	return (guint)g_atomic_int_get(&unreaped_total);
}

void
axis_probe_run_supervisor_gives_up_for_test(gboolean at_once)
{
	g_atomic_int_set(&supervisor_gives_up, at_once ? 1 : 0);
}

const gchar *
axis_probe_run_status_describe(AxisProbeRunStatus status)
{
	switch (status) {
	case AXIS_PROBE_RUN_OK:
		return "finished";
	case AXIS_PROBE_RUN_EXITED:
		return "failed";
	case AXIS_PROBE_RUN_SIGNALLED:
		return "crashed";
	case AXIS_PROBE_RUN_TIMEOUT:
		return "did not finish in time and was stopped";
	case AXIS_PROBE_RUN_TOO_MUCH:
		return "wrote more output than is accepted and was stopped";
	case AXIS_PROBE_RUN_CANCELLED:
		return "was stopped";
	case AXIS_PROBE_RUN_SPAWN_FAILED:
		return "could not be started";
	case AXIS_PROBE_RUN_UNKILLABLE:
		return "could not be stopped";
	default:
		return "failed";
	}
}

gboolean
axis_probe_run_crashed(const AxisProbeRunResult *result)
{
	g_return_val_if_fail(result != NULL, FALSE);

	return result->status == AXIS_PROBE_RUN_SIGNALLED && result->exit_status != SIGXFSZ &&
		result->exit_status != SIGXCPU;
}

const gchar *
axis_probe_run_signal_name(gint signal_number)
{
	switch (signal_number) {
	case SIGHUP:
		return "HUP";
	case SIGINT:
		return "INT";
	case SIGQUIT:
		return "QUIT";
	case SIGILL:
		return "ILL";
	case SIGTRAP:
		return "TRAP";
	case SIGABRT:
		return "ABRT";
	case SIGBUS:
		return "BUS";
	case SIGFPE:
		return "FPE";
	case SIGKILL:
		return "KILL";
	case SIGSEGV:
		return "SEGV";
	case SIGPIPE:
		return "PIPE";
	case SIGALRM:
		return "ALRM";
	case SIGTERM:
		return "TERM";
	case SIGXCPU:
		return "XCPU";
	case SIGXFSZ:
		return "XFSZ";
	case SIGSYS:
		return "SYS";
	default:
		return "unknown";
	}
}
