/*
 * axis-worker-builtin.h - this server's own worker: axisd starts axis-worker
 * itself, as a child, hands it its token, relays its log, starts it again
 * when it stops, and says what it is doing (built-in-worker)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The child is the worker program every other worker runs, speaking the
 * same worker API over loopback (api/axis-worker-api.h), so the daemon takes
 * nothing it says on its word.  What this adds is only the starting:
 *
 *  - The program is axis-worker in the folder of the running axisd
 *    (/proc/self/exe), never one found on PATH.
 *  - Its token is made at each start (32 random bytes), its hash put in
 *    the token store in memory (never in the database), the token written
 *    into a pipe that the child gets as descriptor 3 (AXIS_WORKER_TOKEN_FD)
 *    and wiped here.  It is on no command line, in no environment, in no
 *    file and in no log line.  While no child runs, the store refuses it
 *    (revoked in memory), and the worker API refuses it from an address
 *    that is not loopback (axis_worker_api_set_built_in()).
 *  - Its environment is built from nothing (PATH, HOME, LC_ALL and its
 *    AXIS_WORKER_* variables, with the four worker options and the
 *    sanitizers' passed on from @environ), so that the database URL and
 *    the keys in axisd's environment do not reach it.  Every other
 *    descriptor is closed in it.
 *  - It reads the daemon's disks that have a marker at the daemon's own
 *    paths, one job at a time, with ffmpeg's threads capped
 *    (convert.on_this_server_threads, 0: half the processors), the
 *    daemon's sandbox mode, its scratch and state folders in the data
 *    directory (<data>/this-server/), in a process group of its own, at
 *    the lowest CPU and I/O priority, and with SIGTERM as its parent-death
 *    signal.
 *  - Its standard error is read here, a line at a time (cut at 4096
 *    bytes), and logged as "this server's worker: ..." at the level the
 *    line had.
 *
 * It runs while convert.on_this_server is on and convert.checks_where is
 * not worker_only; a change of either starts or stops it (a stop is
 * SIGTERM: the worker gives its jobs back and exits).  A change of the
 * thread cap, of sandbox.mode or of the disks' paths starts it again.  A
 * child that exits by itself is started again after a delay that doubles
 * from @backoff_first_ms to @backoff_cap_ms and starts over once a child
 * ran @reset_after_ms.  The notice (axis_worker_builtin_get_status()'s
 * @notice) is due while it cannot start at all, and after
 * @failures_for_notice exits in a row without a registration.
 *
 * Main loop thread, but for the status functions, which any thread may
 * call.
 */

#ifndef AXIS_WORKER_BUILTIN_H
#define AXIS_WORKER_BUILTIN_H

#include <glib.h>

#include "api/axis-worker-tokens.h"
#include "core/axis-log.h"
#include "core/axis-settings.h"
#include "storage/axis-storage.h"

G_BEGIN_DECLS

/* Where in the data directory its scratch and state folders are. */
#define AXIS_WORKER_BUILT_IN_DIR "this-server"

typedef struct _AxisWorkerBuiltIn AxisWorkerBuiltIn;

/**
 * AxisWorkerBuiltInState:
 * @AXIS_WORKER_BUILT_IN_OFF: convert.on_this_server is off
 * @AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY: convert.checks_where is
 *   worker_only: this server does no heavy work
 * @AXIS_WORKER_BUILT_IN_CANNOT_START: it should run and cannot (the reason
 *   says why); tried again when something changes
 * @AXIS_WORKER_BUILT_IN_STARTING: started, not registered yet
 * @AXIS_WORKER_BUILT_IN_RUNNING: registered
 * @AXIS_WORKER_BUILT_IN_STOPPING: told to stop
 * @AXIS_WORKER_BUILT_IN_WAITING: it exited by itself; started again later
 */
typedef enum
{
	AXIS_WORKER_BUILT_IN_OFF,
	AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY,
	AXIS_WORKER_BUILT_IN_CANNOT_START,
	AXIS_WORKER_BUILT_IN_STARTING,
	AXIS_WORKER_BUILT_IN_RUNNING,
	AXIS_WORKER_BUILT_IN_STOPPING,
	AXIS_WORKER_BUILT_IN_WAITING
} AxisWorkerBuiltInState;

/**
 * AxisWorkerBuiltInOptions:
 * @program: (nullable): the worker program; default axis-worker beside the
 *   running program
 * @url: (nullable): the daemon over loopback (axis_worker_builtin_url());
 *   %NULL: it cannot start, @url_problem says why
 * @url_problem: (nullable): why there is no @url
 * @data_dir: the daemon's data directory
 * @log_level: what the child logs
 * @environ: (nullable): where the worker options passed on are read
 *   (default the process's)
 * @backoff_first_ms, @backoff_cap_ms, @reset_after_ms: the restart delay
 *   (0: 5 s, 5 min, 10 min)
 * @stop_wait_ms: how long axis_worker_builtin_stop() waits for it (0: 20 s)
 * @failures_for_notice: exits in a row without a registration before the
 *   notice (0: 3)
 */
typedef struct
{
	const gchar        *program;
	const gchar        *url;
	const gchar        *url_problem;
	const gchar        *data_dir;
	AxisLogLevel        log_level;
	const gchar *const *environ;
	guint               backoff_first_ms;
	guint               backoff_cap_ms;
	guint               reset_after_ms;
	guint               stop_wait_ms;
	guint               failures_for_notice;
} AxisWorkerBuiltInOptions;

/**
 * AxisWorkerBuiltInStatus:
 * @state: where it is
 * @sentence: the state in words, for the Workers page
 * @why_not: (nullable): why it takes no work now, for a run or a
 *   conversion that waits; %NULL while it runs
 * @notice: (nullable): the notice's words when one is due
 * @notice_since_s: since when it has been due (seconds since 1970), 0 when
 *   it is not
 * @pid: the child's process id, 0 for none
 * @failures: its exits in a row without a registration
 * @restarts: how many times it was started again after it exited by itself
 */
typedef struct
{
	AxisWorkerBuiltInState  state;
	gchar                  *sentence;
	gchar                  *why_not;
	gchar                  *notice;
	gint64                  notice_since_s;
	GPid                    pid;
	guint                   failures;
	guint                   restarts;
} AxisWorkerBuiltInStatus;

void
axis_worker_builtin_status_clear(AxisWorkerBuiltInStatus *status);

/**
 * axis_worker_builtin_url:
 * @host: the daemon's listen address (server.host)
 * @port: its port
 * @problem: (out) (transfer full): why there is none
 *
 * Returns: (transfer full) (nullable): the address its own worker reaches
 *   it at over loopback: 127.0.0.1 for 0.0.0.0 and the loopback addresses,
 *   [::1] for :: and ::1, localhost as given; %NULL for another address
 */
gchar *
axis_worker_builtin_url(
	const gchar  *host,
	guint16       port,
	gchar       **problem
);

/**
 * axis_worker_builtin_new:
 * @tokens: the workers' tokens (borrowed): where its token's hash goes
 * @worker: its row (axis_worker_store_ensure_built_in())
 * @name: its row's name
 * @settings: (nullable): convert.on_this_server, convert.checks_where,
 *   convert.on_this_server_threads, sandbox.mode, followed from start
 * @storage: (nullable): the disks, followed from start
 *
 * Nothing is started until axis_worker_builtin_start().
 */
AxisWorkerBuiltIn *
axis_worker_builtin_new(
	const AxisWorkerBuiltInOptions *options,
	AxisWorkerTokens               *tokens,
	gint64                          worker,
	const gchar                    *name,
	AxisSettings                   *settings,
	AxisStorage                    *storage
);

/* Follows the settings and the disks from now on, and starts the child when
 * it should run. */
void
axis_worker_builtin_start(AxisWorkerBuiltIn *self);

/* Starts nothing more, tells the child to stop (SIGTERM) and runs the
 * default main context until it has exited, at most @stop_wait_ms; then
 * kills it (SIGKILL).  Call it while the worker API still answers, so that
 * the child's give-back is heard. */
void
axis_worker_builtin_stop(AxisWorkerBuiltIn *self);

/* The worker @name registered (the worker API's registered callback): if it
 * is this one's, it runs. */
void
axis_worker_builtin_note_registered(
	AxisWorkerBuiltIn *self,
	const gchar       *name
);

/* Looks again at the settings and the disks (a test's, or after a change
 * nothing announced). */
void
axis_worker_builtin_reconsider(AxisWorkerBuiltIn *self);

/* A copy of its state.  Any thread. */
void
axis_worker_builtin_get_status(
	AxisWorkerBuiltIn       *self,
	AxisWorkerBuiltInStatus *status
);

/* Why it takes no work now, or %NULL while it runs (any thread):
 * AxisConversionsThisServerFunc. */
gchar *
axis_worker_builtin_why_not(gpointer self);

/* Its row and name. */
gint64
axis_worker_builtin_get_worker(AxisWorkerBuiltIn *self);

const gchar *
axis_worker_builtin_get_name(AxisWorkerBuiltIn *self);

/* Stops it (axis_worker_builtin_stop()) and frees. */
void
axis_worker_builtin_free(AxisWorkerBuiltIn *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisWorkerBuiltIn, axis_worker_builtin_free)

G_END_DECLS

#endif /* AXIS_WORKER_BUILTIN_H */
