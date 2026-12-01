/*
 * axis-worker-builtin.c - this server's own worker (built-in-worker)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "api/axis-worker-builtin.h"

#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "probe/axis-sandbox.h"
#include "transcode/axis-conversion.h"
#include "web/axis-secret.h"

#ifndef IOPRIO_WHO_PROCESS
#define IOPRIO_WHO_PROCESS 1
#endif
#define IOPRIO_CLASS_IDLE_VALUE (3 << 13)

#define DEFAULT_BACKOFF_FIRST_MS 5000
#define DEFAULT_BACKOFF_CAP_MS   (5 * 60 * 1000)
#define DEFAULT_RESET_AFTER_MS   (10 * 60 * 1000)
#define DEFAULT_STOP_WAIT_MS     20000
#define DEFAULT_FAILURES         3
#define KILL_WAIT_MS             5000
#define LINE_MAX_BYTES           4096
#define TOKEN_FD                 3
#define SANDBOX_SETTING          "sandbox.mode"

/* The worker options axisd's environment may give its own worker: "what
 * workers already read" (design.md), and what a test's or a core dump's
 * run needs. */
static const gchar *const passed_on[] = {
	"AXIS_WORKER_ENCODER_FAMILIES", "AXIS_WORKER_DECODE_ON_GPU", "AXIS_WORKER_FFMPEG", "AXIS_WORKER_FFPROBE",
	"AXIS_CORE_DUMPS", "ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS", NULL
};

struct _AxisWorkerBuiltIn
{
	/* Main loop. */
	gchar            *program;
	gchar            *url;
	gchar            *url_problem;
	gchar            *data_dir;		/* <data>/this-server */
	AxisLogLevel      log_level;
	gchar           **environ;
	guint             backoff_first_ms;
	guint             backoff_cap_ms;
	guint             reset_after_ms;
	guint             stop_wait_ms;
	guint             failures_for_notice;
	AxisWorkerTokens *tokens;
	gint64            worker;
	gchar            *name;
	AxisSettings     *settings;		/* nullable, owned reference */
	AxisStorage      *storage;		/* nullable, owned reference */
	guint             subscription;
	guint             storage_listener;
	gboolean          started;		/* axis_worker_builtin_start() */
	gboolean          stopped;		/* axis_worker_builtin_stop(): nothing more starts */

	GPid              pid;			/* 0: none */
	guint             child_watch;
	gint              err_fd;		/* -1: none */
	guint             err_source;
	GString          *line;		/* what came of the line being read */
	gboolean          line_cut;		/* the rest of a long line is dropped */
	gboolean          stopping;		/* SIGTERM sent */
	gboolean          restart;		/* start again as soon as it has exited */
	gboolean          registered;		/* since its last start */
	gchar            *spawned_with;	/* what it was started with: threads, sandbox, disks */
	gint64            started_us;		/* monotonic */
	guint             delay_ms;		/* the next restart's delay */
	guint             restart_source;
	gint64            restart_at_us;	/* real time */
	gchar            *last_problem;	/* why it could not start, last said */

	/* Any thread. */
	GMutex            lock;
	AxisWorkerBuiltInStatus status;	/* (lock) */
};

void
axis_worker_builtin_status_clear(AxisWorkerBuiltInStatus *status)
{
	if (status == NULL)
		return;
	g_free(status->sentence);
	g_free(status->why_not);
	g_free(status->notice);
	memset(status, 0, sizeof(*status));
}

/* ── The address ────────────────────────────────────────────────── */

gchar *
axis_worker_builtin_url(
	const gchar  *host,
	guint16       port,
	gchar       **problem
){
	*problem = NULL;
	if (host == NULL || port == 0) {
		*problem = g_strdup("Axis's listen address is not known");
		return NULL;
	}
	if (strcmp(host, "0.0.0.0") == 0 || g_str_has_prefix(host, "127."))
		return g_strdup_printf("http://127.0.0.1:%u", (guint)port);
	if (strcmp(host, "::") == 0 || strcmp(host, "::1") == 0 || strcmp(host, "[::]") == 0 ||
	    strcmp(host, "[::1]") == 0)
		return g_strdup_printf("http://[::1]:%u", (guint)port);
	if (g_ascii_strcasecmp(host, "localhost") == 0)
		return g_strdup_printf("http://localhost:%u", (guint)port);
	*problem = g_strdup_printf("Axis listens on %s only, which its own worker cannot reach over loopback. Set "
		"AXIS_LISTEN_HOST (server.host) to 0.0.0.0 or 127.0.0.1", host);
	return NULL;
}

/* ── The state, for any thread ──────────────────────────────────── */

/* Why convert.on_this_server is off, in words: the deployment's variable
 * when it gives it, else the page. */
static gchar *
off_by(AxisWorkerBuiltIn *self)
{
	g_autofree gchar *given = self->settings != NULL ?
		axis_settings_given_by(self->settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER) : NULL;

	if (given != NULL)
		return g_strdup_printf("%s turns it off", given);
	return g_strdup("the setting \"Convert on this server\" is off (Settings, Conversions)");
}

static void
set_state(
	AxisWorkerBuiltIn      *self,
	AxisWorkerBuiltInState  state,
	const gchar            *reason	/* CANNOT_START, WAITING: what happened */
){
	g_autofree gchar *sentence = NULL;
	g_autofree gchar *why_not = NULL;
	g_autofree gchar *notice = NULL;
	guint failures;

	switch (state) {
	case AXIS_WORKER_BUILT_IN_OFF:
	{
		g_autofree gchar *by = off_by(self);

		sentence = g_strdup_printf("Off: %s.", by);
		why_not = g_strdup_printf("This server's own worker is off: %s.", by);
		break;
	}
	case AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY:
		sentence = g_strdup("Off: \"Where converted files are checked\" is \"Only on a worker: this server does no "
			"heavy work\", so this server runs no worker of its own.");
		why_not = g_strdup("This server's own worker does not run: this server does no heavy work (Settings, "
			"\"Where converted files are checked\").");
		break;
	case AXIS_WORKER_BUILT_IN_CANNOT_START:
		sentence = g_strdup_printf("Cannot start: %s. Axis tries again when a setting or a disk changes, and when it "
			"restarts.", reason != NULL ? reason : "unknown");
		why_not = g_strdup_printf("This server's own worker cannot start: %s.", reason != NULL ? reason : "unknown");
		notice = g_strdup_printf("This server's own worker cannot run: %s.", reason != NULL ? reason : "unknown");
		break;
	case AXIS_WORKER_BUILT_IN_STARTING:
		sentence = g_strdup("Starting: Axis started it and waits for it to register.");
		why_not = g_strdup("This server's own worker is starting.");
		break;
	case AXIS_WORKER_BUILT_IN_RUNNING:
		sentence = g_strdup("On: Axis runs it on this server and starts it again if it stops.");
		break;
	case AXIS_WORKER_BUILT_IN_STOPPING:
		sentence = g_strdup("Stopping: it gives its work back and exits.");
		why_not = g_strdup("This server's own worker is stopping.");
		break;
	case AXIS_WORKER_BUILT_IN_WAITING:
	{
		guint seconds = (self->delay_ms + 999) / 1000;

		sentence = g_strdup_printf("Stopped by itself (%s); Axis starts it again in %u seconds.",
			reason != NULL ? reason : "unknown", seconds);
		why_not = g_strdup_printf("This server's own worker stopped (%s) and is started again in %u seconds.",
			reason != NULL ? reason : "unknown", seconds);
		break;
	}
	}

	g_mutex_lock(&self->lock);
	failures = self->status.failures;
	if (state == AXIS_WORKER_BUILT_IN_WAITING && failures >= self->failures_for_notice)
		notice = g_strdup_printf("This server's own worker cannot run: it stopped %u times in a row before it "
			"registered, the last time %s. Axis starts it again in %u seconds.", failures,
			reason != NULL ? reason : "for an unknown reason", (self->delay_ms + 999) / 1000);
	self->status.state = state;
	if (notice == NULL)
		self->status.notice_since_s = 0;
	else if (self->status.notice == NULL)
		self->status.notice_since_s = g_get_real_time() / G_USEC_PER_SEC;
	g_free(self->status.sentence);
	self->status.sentence = g_steal_pointer(&sentence);
	g_free(self->status.why_not);
	self->status.why_not = g_steal_pointer(&why_not);
	g_free(self->status.notice);
	self->status.notice = g_steal_pointer(&notice);
	self->status.pid = self->pid;
	g_mutex_unlock(&self->lock);
}

void
axis_worker_builtin_get_status(
	AxisWorkerBuiltIn       *self,
	AxisWorkerBuiltInStatus *status
){
	g_return_if_fail(self != NULL && status != NULL);

	g_mutex_lock(&self->lock);
	*status = self->status;
	status->sentence = g_strdup(self->status.sentence);
	status->why_not = g_strdup(self->status.why_not);
	status->notice = g_strdup(self->status.notice);
	g_mutex_unlock(&self->lock);
}

gchar *
axis_worker_builtin_why_not(gpointer data)
{
	AxisWorkerBuiltIn *self = data;
	gchar *why;

	g_return_val_if_fail(self != NULL, NULL);

	g_mutex_lock(&self->lock);
	why = g_strdup(self->status.why_not);
	g_mutex_unlock(&self->lock);
	return why;
}

gint64
axis_worker_builtin_get_worker(AxisWorkerBuiltIn *self)
{
	g_return_val_if_fail(self != NULL, 0);
	return self->worker;
}

const gchar *
axis_worker_builtin_get_name(AxisWorkerBuiltIn *self)
{
	g_return_val_if_fail(self != NULL, NULL);
	return self->name;
}

/* ── What it should run with ────────────────────────────────────── */

static gboolean
declared(
	AxisWorkerBuiltIn *self,
	const gchar       *key
){
	return self->settings != NULL && axis_settings_lookup(self->settings, key, NULL) != NULL;
}

static gboolean
setting_on(AxisWorkerBuiltIn *self)
{
	return !declared(self, AXIS_CONVERSION_SETTING_ON_THIS_SERVER) ||
		axis_settings_get_boolean(self->settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER);
}

static gboolean
worker_only(AxisWorkerBuiltIn *self)
{
	g_autofree gchar *where = NULL;

	if (!declared(self, AXIS_CONVERSION_SETTING_CHECKS_WHERE))
		return FALSE;
	where = axis_settings_get_string(self->settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE);
	return g_strcmp0(where, "worker_only") == 0;
}

static guint
thread_cap(AxisWorkerBuiltIn *self)
{
	gint64 threads = declared(self, AXIS_CONVERSION_SETTING_ON_THIS_SERVER_THREADS) ?
		axis_settings_get_integer(self->settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER_THREADS) : 0;

	if (threads <= 0)
		threads = MAX(1, g_get_num_processors() / 2);
	return (guint)MIN(threads, 64);
}

static const gchar *
sandbox_mode(AxisWorkerBuiltIn *self)
{
	AxisSandboxMode mode = axis_sandbox_get_mode();

	/* The setting when it is set; else the mode this process runs with. */
	if (declared(self, SANDBOX_SETTING) && axis_settings_is_set(self->settings, SANDBOX_SETTING)) {
		g_autofree gchar *text = axis_settings_get_string(self->settings, SANDBOX_SETTING);

		if (!axis_sandbox_mode_parse(text, &mode))
			mode = axis_sandbox_get_mode();
	}
	return axis_sandbox_mode_to_string(mode);
}

/* The paths of the disks that have a marker, ','-separated, as the worker's
 * AXIS_WORKER_VOLUMES takes them; a path with a ',' cannot be one (said
 * when @say: at a start, not at every look). */
static gchar *
volume_paths(
	AxisWorkerBuiltIn *self,
	gboolean           say
){
	g_autoptr(GPtrArray) volumes = NULL;
	GString *out = g_string_new(NULL);
	guint i;

	if (self->storage == NULL)
		return g_string_free(out, FALSE);
	volumes = axis_storage_list_volumes(self->storage);
	for (i = 0; i < volumes->len; i++) {
		const AxisVolumeInfo *v = g_ptr_array_index(volumes, i);

		if (!v->has_marker || v->path == NULL || v->path[0] != '/')
			continue;
		if (strchr(v->path, ',') != NULL) {
			if (say)
				g_message("this server's worker: the disk %s is left out: its path holds a ',', which the worker's list "
				"of disks cannot carry", v->name);
			continue;
		}
		g_string_append_printf(out, "%s%s", out->len > 0 ? "," : "", v->path);
	}
	return g_string_free(out, FALSE);
}

/* What it is started with, to compare: a change of any starts it again. */
static gchar *
start_signature(AxisWorkerBuiltIn *self)
{
	g_autofree gchar *volumes = volume_paths(self, FALSE);

	return g_strdup_printf("threads=%u sandbox=%s volumes=%s", thread_cap(self), sandbox_mode(self), volumes);
}

/* Whether the program can be started: NULL, or why not. */
static gchar *
program_problem(AxisWorkerBuiltIn *self)
{
	struct stat st;

	if (self->program == NULL)
		return g_strdup("the folder of the running axisd cannot be read, so axis-worker cannot be found beside it");
	if (stat(self->program, &st) != 0) {
		if (errno == ENOENT)
			return g_strdup_printf("axis-worker is not installed beside axisd (looked for %s)", self->program);
		return g_strdup_printf("axis-worker at %s cannot be read: %s", self->program, g_strerror(errno));
	}
	if (!S_ISREG(st.st_mode) || access(self->program, X_OK) != 0)
		return g_strdup_printf("axis-worker at %s cannot be run: %s", self->program,
			S_ISREG(st.st_mode) ? g_strerror(errno) : "it is not a regular file");
	return NULL;
}

/* Its folder in the data directory, 0700, made when missing. */
static gchar *
folder_problem(AxisWorkerBuiltIn *self)
{
	struct stat st;

	if (mkdir(self->data_dir, 0700) != 0 && errno != EEXIST)
		return g_strdup_printf("its folder %s cannot be made: %s", self->data_dir, g_strerror(errno));
	if (lstat(self->data_dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid())
		return g_strdup_printf("%s is not a folder of Axis's own user", self->data_dir);
	if ((st.st_mode & 077) != 0 && chmod(self->data_dir, 0700) != 0)
		return g_strdup_printf("%s cannot be made private (mode 0700): %s", self->data_dir, g_strerror(errno));
	return NULL;
}

/* ── The child's log ────────────────────────────────────────────── */

/* A line of the worker's log ("STAMP LEVEL axis-worker: message"), logged
 * here with its level; anything else (a crash report, a refusal printed at
 * start) is a warning. */
static void
relay_line(
	const gchar *line,
	gboolean     cut
){
	static const struct
	{
		const gchar    *word;
		GLogLevelFlags  level;
	} levels[] = {
		{ " DEBUG axis-worker: ", G_LOG_LEVEL_DEBUG },
		{ " INFO axis-worker: ", G_LOG_LEVEL_MESSAGE },
		{ " WARNING axis-worker: ", G_LOG_LEVEL_WARNING },
		{ " ERROR axis-worker: ", G_LOG_LEVEL_WARNING }
	};
	GLogLevelFlags level = G_LOG_LEVEL_WARNING;
	const gchar *message = line;
	const gchar *space = strchr(line, ' ');
	guint i;

	if (line[0] == '\0')
		return;
	for (i = 0; space != NULL && i < G_N_ELEMENTS(levels); i++) {
		if (g_str_has_prefix(space, levels[i].word)) {
			level = levels[i].level;
			message = space + strlen(levels[i].word);
			break;
		}
	}
	g_log(G_LOG_DOMAIN, level, "this server's worker: %s%s", message, cut ? " (the rest of the line was cut)" : "");
}

static void
flush_lines(AxisWorkerBuiltIn *self)
{
	gchar *newline;

	while ((newline = memchr(self->line->str, '\n', self->line->len)) != NULL) {
		*newline = '\0';
		if (!self->line_cut)
			relay_line(self->line->str, FALSE);
		self->line_cut = FALSE;
		g_string_erase(self->line, 0, (newline - self->line->str) + 1);
	}
	if (self->line->len >= LINE_MAX_BYTES) {
		if (!self->line_cut)
			relay_line(self->line->str, TRUE);
		self->line_cut = TRUE;
		g_string_truncate(self->line, 0);
	}
}

static void
close_err(AxisWorkerBuiltIn *self)
{
	if (self->err_source != 0) {
		g_source_remove(self->err_source);
		self->err_source = 0;
	}
	if (self->err_fd >= 0) {
		close(self->err_fd);
		self->err_fd = -1;
	}
	if (self->line->len > 0 && !self->line_cut)
		relay_line(self->line->str, FALSE);
	g_string_truncate(self->line, 0);
	self->line_cut = FALSE;
}

/* Reads and relays what the child wrote.  Returns: FALSE at its end (the
 * child closed its side) or on an error, TRUE when more may come. */
static gboolean
read_err(AxisWorkerBuiltIn *self)
{
	gchar buffer[LINE_MAX_BYTES];
	gssize n;

	if (self->err_fd < 0)
		return FALSE;
	for (;;) {
		n = read(self->err_fd, buffer, sizeof(buffer));
		if (n > 0) {
			g_string_append_len(self->line, buffer, n);
			flush_lines(self);
			continue;
		}
		if (n < 0 && errno == EINTR)
			continue;
		return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
	}
}

static gboolean
on_err(
	gint         fd,
	GIOCondition condition,
	gpointer     user_data
){
	AxisWorkerBuiltIn *self = user_data;

	if (read_err(self))
		return G_SOURCE_CONTINUE;
	/* Removed by returning so. */
	self->err_source = 0;
	close_err(self);
	return G_SOURCE_REMOVE;
}

/* ── Starting ───────────────────────────────────────────────────── */

typedef struct
{
	pid_t parent;
} ChildSetup;

/* Between fork and exec: system calls only. */
static void
child_setup(gpointer data)
{
	const ChildSetup *setup = data;

	/* A group of its own: a signal to axisd's group does not reach it. */
	(void)setpgid(0, 0);
	/* It does not outlive axisd: told to stop (it gives its work back). */
	(void)prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() != setup->parent)
		_exit(127);
	(void)setpriority(PRIO_PROCESS, 0, 19);
	(void)syscall(SYS_ioprio_set, IOPRIO_WHO_PROCESS, 0, IOPRIO_CLASS_IDLE_VALUE);
}

/* The token's hash in the store, refused (no child runs) or not. */
static void
put_token(
	AxisWorkerBuiltIn *self,
	const gchar       *token,
	gboolean           refused
){
	gchar *nobody = token == NULL ? axis_random_token() : NULL;
	g_autofree gchar *hash = axis_token_hash(token != NULL ? token : nobody);

	axis_worker_tokens_put(self->tokens, self->worker, self->name, hash, refused);
	axis_secret_free(nobody);
}

static gchar **
child_environment(
	AxisWorkerBuiltIn *self,
	guint              threads,
	const gchar       *sandbox,
	const gchar       *volumes
){
	g_autofree gchar *scratch = g_build_filename(self->data_dir, "scratch", NULL);
	g_autofree gchar *state = g_build_filename(self->data_dir, "state", NULL);
	GPtrArray *env = g_ptr_array_new();
	guint i;

	g_ptr_array_add(env, g_strdup("PATH=/usr/local/bin:/usr/bin:/bin"));
	g_ptr_array_add(env, g_strdup("LC_ALL=C"));
	g_ptr_array_add(env, g_strdup_printf("HOME=%s", state));
	g_ptr_array_add(env, g_strdup_printf("AXIS_WORKER_URL=%s", self->url));
	g_ptr_array_add(env, g_strdup_printf("AXIS_WORKER_TOKEN_FD=%d", TOKEN_FD));
	g_ptr_array_add(env, g_strdup_printf("AXIS_WORKER_VOLUMES=%s", volumes));
	g_ptr_array_add(env, g_strdup_printf("AXIS_WORKER_SCRATCH=%s", scratch));
	g_ptr_array_add(env, g_strdup_printf("AXIS_WORKER_STATE=%s", state));
	g_ptr_array_add(env, g_strdup("AXIS_WORKER_MAX_JOBS=1"));
	g_ptr_array_add(env, g_strdup_printf("AXIS_WORKER_FFMPEG_THREADS=%u", threads));
	g_ptr_array_add(env, g_strdup_printf("AXIS_WORKER_SANDBOX=%s", sandbox));
	g_ptr_array_add(env, g_strdup_printf("AXIS_WORKER_LOG_LEVEL=%s", axis_log_level_to_string(self->log_level)));
	for (i = 0; passed_on[i] != NULL; i++) {
		const gchar *value = g_environ_getenv(self->environ, passed_on[i]);

		if (value != NULL && value[0] != '\0')
			g_ptr_array_add(env, g_strdup_printf("%s=%s", passed_on[i], value));
	}
	g_ptr_array_add(env, NULL);
	return (gchar **)g_ptr_array_free(env, FALSE);
}

static void on_exited(GPid pid, gint wait_status, gpointer user_data);

/* Starts the child: TRUE, or FALSE with *@problem when it could not be. */
static gboolean
spawn(
	AxisWorkerBuiltIn  *self,
	gchar             **problem
){
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) env = NULL;
	g_autofree gchar *volumes = volume_paths(self, TRUE);
	const gchar *argv[2];
	gchar *token;
	gint pipe_fds[2];
	gint source_fds[1];
	gint target_fds[1];
	gint err_fd = -1;
	gsize written = 0;
	ChildSetup setup;
	GPid pid = 0;
	guint threads = thread_cap(self);
	const gchar *sandbox = sandbox_mode(self);

	*problem = program_problem(self);
	if (*problem == NULL && self->url == NULL)
		*problem = g_strdup(self->url_problem != NULL ? self->url_problem : "Axis's listen address is not known");
	if (*problem == NULL)
		*problem = folder_problem(self);
	if (*problem != NULL)
		return FALSE;

	/* The token: a new one at each start, its hash in memory only, handed
	 * over through a pipe that is close-on-exec here from the start (a
	 * helper started on another thread meanwhile does not get it). */
	if (!g_unix_open_pipe(pipe_fds, O_CLOEXEC, &error)) {
		*problem = g_strdup_printf("a pipe for its token cannot be made: %s", error->message);
		return FALSE;
	}
	token = axis_random_token();
	while (written < strlen(token)) {
		gssize n = write(pipe_fds[1], token + written, strlen(token) - written);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		written += (gsize)n;
	}
	close(pipe_fds[1]);
	if (written != strlen(token)) {
		axis_secret_free(token);
		close(pipe_fds[0]);
		*problem = g_strdup("its token could not be written into its pipe");
		return FALSE;
	}
	put_token(self, token, FALSE);
	axis_secret_free(token);

	env = child_environment(self, threads, sandbox, volumes);
	argv[0] = self->program;
	argv[1] = NULL;
	source_fds[0] = pipe_fds[0];
	target_fds[0] = TOKEN_FD;
	setup.parent = getpid();
	if (!g_spawn_async_with_pipes_and_fds("/", argv, (const gchar *const *)env,
	                                      G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDIN_FROM_DEV_NULL |
	                                      G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_CLOEXEC_PIPES,
	                                      child_setup, &setup, -1, -1, -1, source_fds, target_fds, 1, &pid, NULL,
	                                      NULL, &err_fd, &error)) {
		close(pipe_fds[0]);
		put_token(self, NULL, TRUE);
		*problem = g_strdup_printf("%s could not be started: %s", self->program, error->message);
		return FALSE;
	}
	close(pipe_fds[0]);

	self->pid = pid;
	self->started_us = g_get_monotonic_time();
	self->registered = FALSE;
	self->stopping = FALSE;
	self->restart = FALSE;
	g_free(self->spawned_with);
	self->spawned_with = g_strdup_printf("threads=%u sandbox=%s volumes=%s", threads, sandbox, volumes);
	self->child_watch = g_child_watch_add(pid, on_exited, self);
	self->err_fd = err_fd;
	(void)g_unix_set_fd_nonblocking(err_fd, TRUE, NULL);
	self->err_source = g_unix_fd_add(err_fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_err, self);
	g_message("this server's worker: started (process %d) with %u threads for ffmpeg, the sandbox %s, the disks %s",
		(gint)pid, threads, sandbox, volumes[0] != '\0' ? volumes : "(none)");
	return TRUE;
}

/* ── Deciding ───────────────────────────────────────────────────── */

static void reconsider(AxisWorkerBuiltIn *self);

static gboolean
on_restart_due(gpointer user_data)
{
	AxisWorkerBuiltIn *self = user_data;

	self->restart_source = 0;
	reconsider(self);
	return G_SOURCE_REMOVE;
}

static void
signal_child(
	AxisWorkerBuiltIn *self,
	gint               signal_number
){
	if (self->pid > 0)
		(void)kill(self->pid, signal_number);
}

/* What should be, made so: start, stop or start again. */
static void
reconsider(AxisWorkerBuiltIn *self)
{
	g_autofree gchar *problem = NULL;
	AxisWorkerBuiltInState off = AXIS_WORKER_BUILT_IN_OFF;
	gboolean run = TRUE;

	if (!self->started || self->stopped)
		return;
	if (!setting_on(self)) {
		run = FALSE;
	} else if (worker_only(self)) {
		run = FALSE;
		off = AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY;
	}

	if (self->pid > 0) {
		if (self->stopping)
			return;
		if (!run) {
			g_message("this server's worker: told to stop (%s)", off == AXIS_WORKER_BUILT_IN_OFF ?
				"\"Convert on this server\" is off" : "this server does no heavy work");
			self->stopping = TRUE;
			signal_child(self, SIGTERM);
			set_state(self, AXIS_WORKER_BUILT_IN_STOPPING, NULL);
			return;
		}
		{
			g_autofree gchar *now = start_signature(self);

			if (g_strcmp0(now, self->spawned_with) != 0) {
				g_message("this server's worker: started again for what changed (%s, was %s)", now,
					self->spawned_with);
				self->stopping = TRUE;
				self->restart = TRUE;
				signal_child(self, SIGTERM);
				set_state(self, AXIS_WORKER_BUILT_IN_STOPPING, NULL);
			}
		}
		return;
	}

	if (!run) {
		if (self->restart_source != 0) {
			g_source_remove(self->restart_source);
			self->restart_source = 0;
		}
		g_mutex_lock(&self->lock);
		self->status.failures = 0;
		g_mutex_unlock(&self->lock);
		self->delay_ms = 0;
		set_state(self, off, NULL);
		return;
	}
	/* Waiting for its delay to pass. */
	if (self->restart_source != 0)
		return;
	if (!spawn(self, &problem)) {
		/* Said once, not at every look of the disks. */
		if (g_strcmp0(problem, self->last_problem) != 0)
			g_warning("this server's worker cannot start: %s", problem);
		g_free(self->last_problem);
		self->last_problem = g_strdup(problem);
		set_state(self, AXIS_WORKER_BUILT_IN_CANNOT_START, problem);
		return;
	}
	g_clear_pointer(&self->last_problem, g_free);
	set_state(self, AXIS_WORKER_BUILT_IN_STARTING, NULL);
}

static void
on_exited(
	GPid     pid,
	gint     wait_status,
	gpointer user_data
){
	AxisWorkerBuiltIn *self = user_data;
	g_autofree gchar *how = NULL;
	gboolean asked = self->stopping;
	gboolean again = self->restart;
	gint64 ran_ms = (g_get_monotonic_time() - self->started_us) / 1000;

	g_spawn_close_pid(pid);
	self->child_watch = 0;
	self->pid = 0;
	self->stopping = FALSE;
	self->restart = FALSE;
	/* Its token is refused from now on. */
	put_token(self, NULL, TRUE);
	/* What it wrote last; then the pipe is closed (a program it started could
	 * still hold the other side). */
	if (self->err_fd >= 0) {
		(void)read_err(self);
		close_err(self);
	}
	if (WIFEXITED(wait_status))
		how = g_strdup_printf("exit status %d", WEXITSTATUS(wait_status));
	else if (WIFSIGNALED(wait_status))
		how = g_strdup_printf("killed by signal %d, %s", WTERMSIG(wait_status), g_strsignal(WTERMSIG(wait_status)));
	else
		how = g_strdup("unknown");

	if (asked) {
		g_message("this server's worker: stopped (%s)", how);
		if (again)
			self->delay_ms = 0;
		reconsider(self);
		if (self->pid == 0 && !self->stopped && self->restart_source == 0) {
			AxisWorkerBuiltInState state;

			g_mutex_lock(&self->lock);
			state = self->status.state;
			g_mutex_unlock(&self->lock);
			if (state == AXIS_WORKER_BUILT_IN_STOPPING)
				set_state(self, AXIS_WORKER_BUILT_IN_OFF, NULL);
		}
		return;
	}
	if (self->stopped) {
		set_state(self, AXIS_WORKER_BUILT_IN_OFF, NULL);
		return;
	}

	/* By itself: started again after the delay, which doubles each time and
	 * starts over after a long run. */
	if (ran_ms >= (gint64)self->reset_after_ms || self->delay_ms == 0)
		self->delay_ms = self->backoff_first_ms;
	else
		self->delay_ms = MIN(self->delay_ms * 2, self->backoff_cap_ms);
	g_mutex_lock(&self->lock);
	if (!self->registered)
		self->status.failures++;
	else
		self->status.failures = 0;
	self->status.restarts++;
	g_mutex_unlock(&self->lock);
	self->restart_at_us = g_get_real_time() + (gint64)self->delay_ms * 1000;
	g_warning("this server's worker stopped by itself (%s) after %" G_GINT64_FORMAT " s%s; started again in %u ms",
		how, ran_ms / 1000, self->registered ? "" : ", before it registered", self->delay_ms);
	self->restart_source = g_timeout_add(self->delay_ms, on_restart_due, self);
	set_state(self, AXIS_WORKER_BUILT_IN_WAITING, how);
}

/* ── Following the settings and the disks ───────────────────────── */

static void
on_setting(
	AxisSettings *settings,
	const gchar  *key,
	gpointer      user_data
){
	AxisWorkerBuiltIn *self = user_data;

	if (g_strcmp0(key, AXIS_CONVERSION_SETTING_ON_THIS_SERVER) == 0 ||
	    g_strcmp0(key, AXIS_CONVERSION_SETTING_CHECKS_WHERE) == 0 ||
	    g_strcmp0(key, AXIS_CONVERSION_SETTING_ON_THIS_SERVER_THREADS) == 0 ||
	    g_strcmp0(key, SANDBOX_SETTING) == 0)
		reconsider(self);
}

static void
on_storage(
	AxisStorage          *storage,
	const AxisVolumeInfo *volume,
	gboolean              state_changed,
	gpointer              user_data
){
	reconsider(user_data);
}

/* ── Lifetime ───────────────────────────────────────────────────── */

static gchar *
program_beside_self(void)
{
	g_autofree gchar *self_path = g_file_read_link("/proc/self/exe", NULL);
	g_autofree gchar *folder = NULL;

	if (self_path == NULL || !g_path_is_absolute(self_path))
		return NULL;
	folder = g_path_get_dirname(self_path);
	return g_build_filename(folder, "axis-worker", NULL);
}

AxisWorkerBuiltIn *
axis_worker_builtin_new(
	const AxisWorkerBuiltInOptions *options,
	AxisWorkerTokens               *tokens,
	gint64                          worker,
	const gchar                    *name,
	AxisSettings                   *settings,
	AxisStorage                    *storage
){
	AxisWorkerBuiltIn *self;

	g_return_val_if_fail(options != NULL && options->data_dir != NULL && tokens != NULL && worker > 0 &&
		name != NULL, NULL);

	self = g_new0(AxisWorkerBuiltIn, 1);
	g_mutex_init(&self->lock);
	self->program = options->program != NULL ? g_strdup(options->program) : program_beside_self();
	self->url = g_strdup(options->url);
	self->url_problem = g_strdup(options->url_problem);
	self->data_dir = g_build_filename(options->data_dir, AXIS_WORKER_BUILT_IN_DIR, NULL);
	self->log_level = options->log_level;
	self->environ = options->environ != NULL ? g_strdupv((gchar **)options->environ) : g_get_environ();
	self->backoff_first_ms = options->backoff_first_ms != 0 ? options->backoff_first_ms : DEFAULT_BACKOFF_FIRST_MS;
	self->backoff_cap_ms = MAX(options->backoff_cap_ms != 0 ? options->backoff_cap_ms : DEFAULT_BACKOFF_CAP_MS,
		self->backoff_first_ms);
	self->reset_after_ms = options->reset_after_ms != 0 ? options->reset_after_ms : DEFAULT_RESET_AFTER_MS;
	self->stop_wait_ms = options->stop_wait_ms != 0 ? options->stop_wait_ms : DEFAULT_STOP_WAIT_MS;
	self->failures_for_notice = options->failures_for_notice != 0 ? options->failures_for_notice : DEFAULT_FAILURES;
	self->tokens = tokens;
	self->worker = worker;
	self->name = g_strdup(name);
	self->settings = settings != NULL ? axis_settings_ref(settings) : NULL;
	self->storage = storage != NULL ? axis_storage_ref(storage) : NULL;
	self->err_fd = -1;
	self->line = g_string_new(NULL);
	/* Until a child of this daemon runs, its token is refused. */
	put_token(self, NULL, TRUE);
	set_state(self, AXIS_WORKER_BUILT_IN_OFF, NULL);
	return self;
}

void
axis_worker_builtin_start(AxisWorkerBuiltIn *self)
{
	g_return_if_fail(self != NULL);

	if (self->started)
		return;
	self->started = TRUE;
	if (self->settings != NULL)
		self->subscription = axis_settings_subscribe(self->settings, NULL, on_setting, self);
	if (self->storage != NULL)
		self->storage_listener = axis_storage_add_listener(self->storage, on_storage, self);
	reconsider(self);
}

void
axis_worker_builtin_reconsider(AxisWorkerBuiltIn *self)
{
	g_return_if_fail(self != NULL);

	reconsider(self);
}

void
axis_worker_builtin_note_registered(
	AxisWorkerBuiltIn *self,
	const gchar       *name
){
	g_return_if_fail(self != NULL);

	if (g_strcmp0(name, self->name) != 0 || self->pid == 0 || self->stopping)
		return;
	self->registered = TRUE;
	g_mutex_lock(&self->lock);
	self->status.failures = 0;
	g_mutex_unlock(&self->lock);
	set_state(self, AXIS_WORKER_BUILT_IN_RUNNING, NULL);
}

static gboolean
child_gone(gpointer data)
{
	return ((AxisWorkerBuiltIn *)data)->pid == 0;
}

static gboolean
on_tick(gpointer data)
{
	*(gboolean *)data = TRUE;
	return G_SOURCE_REMOVE;
}

/* Runs the default main context until @done or @timeout_ms. */
static gboolean
pump_until(
	GSourceFunc done,
	gpointer    data,
	guint       timeout_ms
){
	gint64 deadline = g_get_monotonic_time() + (gint64)timeout_ms * 1000;

	while (!done(data) && g_get_monotonic_time() < deadline) {
		gboolean fired = FALSE;
		guint tick = g_timeout_add(50, on_tick, &fired);

		g_main_context_iteration(NULL, TRUE);
		if (!fired)
			g_source_remove(tick);
	}
	return done(data);
}

void
axis_worker_builtin_stop(AxisWorkerBuiltIn *self)
{
	g_return_if_fail(self != NULL);

	if (self->stopped)
		return;
	self->stopped = TRUE;
	if (self->subscription != 0) {
		axis_settings_unsubscribe(self->settings, self->subscription);
		self->subscription = 0;
	}
	if (self->storage_listener != 0) {
		axis_storage_remove_listener(self->storage, self->storage_listener);
		self->storage_listener = 0;
	}
	if (self->restart_source != 0) {
		g_source_remove(self->restart_source);
		self->restart_source = 0;
	}
	if (self->pid > 0) {
		g_message("this server's worker: told to stop (Axis stops)");
		self->stopping = TRUE;
		signal_child(self, SIGTERM);
		set_state(self, AXIS_WORKER_BUILT_IN_STOPPING, NULL);
		if (!pump_until(child_gone, self, self->stop_wait_ms)) {
			g_warning("this server's worker did not stop within %u ms: killed (its job is taken back when its lease "
				"runs out)", self->stop_wait_ms);
			signal_child(self, SIGKILL);
			(void)pump_until(child_gone, self, KILL_WAIT_MS);
		}
	}
	close_err(self);
	put_token(self, NULL, TRUE);
	set_state(self, AXIS_WORKER_BUILT_IN_OFF, NULL);
}

void
axis_worker_builtin_free(AxisWorkerBuiltIn *self)
{
	if (self == NULL)
		return;
	axis_worker_builtin_stop(self);
	if (self->child_watch != 0) {
		/* Never reaped (it did not die even of SIGKILL in time): left. */
		g_source_remove(self->child_watch);
		self->child_watch = 0;
	}
	g_free(self->program);
	g_free(self->url);
	g_free(self->url_problem);
	g_free(self->data_dir);
	g_strfreev(self->environ);
	g_free(self->name);
	g_free(self->spawned_with);
	g_free(self->last_problem);
	if (self->settings != NULL)
		axis_settings_unref(self->settings);
	if (self->storage != NULL)
		axis_storage_unref(self->storage);
	g_string_free(self->line, TRUE);
	axis_worker_builtin_status_clear(&self->status);
	g_mutex_clear(&self->lock);
	g_free(self);
}
