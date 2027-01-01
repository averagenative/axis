/*
 * main.c - axisd, the Axis media engine daemon
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <glib.h>
#include <glib-unix.h>
#include <json-glib/json-glib.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "axis-version.h"
#include "axisd/axis-daemon-lock.h"
#include "check/axis-database-check.h"
#include "acquire/axis-acquire.h"
#include "api/axis-api.h"
#include "api/axis-api-limits.h"
#include "api/axis-api-tokens.h"
#include "api/axis-portal-api.h"
#include "api/axis-portal-tokens.h"
#include "api/axis-worker-api.h"
#include "api/axis-worker-builtin.h"
#include "api/axis-worker-store.h"
#include "import/axis-import-disc.h"
#include "api/axis-worker-tokens.h"
#include "arr/axis-arr.h"
#include "core/axis-region.h"
#include "core/axis-config.h"
#include "core/axis-data-dir.h"
#include "core/axis-error.h"
#include "core/axis-crash.h"
#include "core/axis-log.h"
#include "core/axis-log-files.h"
#include "core/axis-module.h"
#include "core/axis-module-state.h"
#include "core/axis-outbound.h"
#include "core/axis-settings.h"
#include "db/axis-db-migrate.h"
#include "db/axis-db-schema.h"
#include "db/axis-db-pool.h"
#include "download/axis-download.h"
#include "download/axis-download-deluge.h"
#include "download/axis-download-qbittorrent.h"
#include "download/axis-download-sabnzbd.h"
#include "download/axis-download-slskd.h"
#include "probe/axis-sandbox.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-cardigann.h"
#include "indexer/axis-indexer-def-check.h"
#include "indexer/axis-indexer-newznab.h"
#include "indexer/axis-indexer-sites.h"
#include "indexer/axis-indexer-prowlarr.h"
#include "jobs/axis-history.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-queue.h"
#include "jobs/axis-job-registry.h"
#include "library/axis-analysis.h"
#include "library/axis-library.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-tmdb.h"
#include "meta/axis-meta-hardcover.h"
#include "meta/axis-meta-musicbrainz.h"
#include "meta/axis-meta-openlibrary.h"
#include "meta/axis-meta-tvdb.h"
#include "modules/movies/axis-movies.h"
#include "modules/books/axis-books.h"
#include "modules/books/axis-books-convert.h"
#include "modules/books/axis-books-mail.h"
#include "modules/books/axis-books-read.h"
#include "modules/books/axis-books-source.h"
#include "modules/music/axis-music.h"
#include "modules/tv/axis-tv.h"
#include "plugin/axis-fault-guard.h"
#include "plugin/axis-plugin-manager.h"
#include "plugin/axis-plugin-provider.h"
#include "plugin/axis-plugin-requests.h"
#include "plugin/axis-plugin-thread.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality-store.h"
#include "storage/axis-storage.h"
#include "compat/axis-compat.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-conversion-run.h"
#include "transcode/axis-estimator.h"
#include "web/axis-web.h"
#include "web/axis-access-log.h"
#include "web/axis-web-plugins.h"
#include "web/axis-web-analysis.h"
#include "web/axis-web-arr.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-auth.h"
#include "web/axis-user-store.h"
#include "web/axis-web-api-access.h"
#include "web/axis-web-auth-portal.h"
#include "web/axis-web-browser.h"
#include "web/axis-web-compat.h"
#include "requests/axis-requests.h"
#include "web/axis-web-discover.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-health.h"
#include "web/axis-web-schema.h"
#include "web/axis-web-database.h"
#include "web/axis-web-identify.h"
#include "web/axis-web-imports.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-limits.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-jobs.h"
#include "web/axis-web-library.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-metrics.h"
#include "web/axis-web-preview.h"
#include "web/axis-web-probe.h"
#include "web/axis-web-profiles.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-ready.h"
#include "web/axis-web-savings.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-setup.h"
#include "web/axis-web-storage.h"
#include "web/axis-web-title-files.h"
#include "web/axis-web-workers.h"
#include "web/axis-web-youtube.h"
#include "youtube/axis-youtube.h"
#include "web/axis-web-conversions.h"

/* Generated at build time (the Makefile, OWN_PLUGINS_SOURCE). */
extern const gchar *const axis_own_plugins_sha256[];

/* A health check gives the database this long to answer. */
#define HEALTH_PING_TIMEOUT_MS 2000

/* --healthcheck gives the daemon this long to answer. */
#define HEALTHCHECK_TIMEOUT_SECONDS 4

/* Waiting for the database at start: the first retry after this long,
 * doubling up to the cap. */
#define START_RETRY_FIRST_S 1
#define START_RETRY_MAX_S   30

/* A pool that job threads still running at exit may use: deliberately not
 * freed, and kept reachable so that a leak checker does not report it. */
static AxisDbPool *pool_left_open;

/* The single-daemon lock, likewise: held until the process ends while those
 * threads may still run, so that no other daemon takes over beside them. */
static AxisDaemonLock *lock_left_open;
/* This server's own worker, when a conversion's thread may still ask it. */
static AxisWorkerBuiltIn *built_in_left_open;

/* The same for what a still-running deletion of old history uses. */
static AxisHistory    *history_left_open;

/* The same for what a still-running storage check or scan uses. */
static AxisStorage    *storage_left_open;
static AxisWebStorage *storage_ui_left_open;
static AxisLibrary    *library_left_open;
static AxisWebLibrary *library_ui_left_open;
static AxisProbe      *probe_left_open;
static AxisWebProbe   *probe_ui_left_open;
static AxisAnalysis    *analysis_left_open;
static AxisWebAnalysis *analysis_ui_left_open;
static AxisEstimator   *estimator_left_open;
static AxisWebSavings  *savings_ui_left_open;
static AxisCompat      *compat_left_open;
static AxisWebCompat   *compat_ui_left_open;
static AxisWebProfiles *profiles_ui_left_open;
static AxisWebWorkers  *workers_ui_left_open;
static AxisMeta        *meta_left_open;
static AxisWebMeta     *meta_ui_left_open;
static AxisDownloads    *downloads_left_open;
static AxisWebDownloads *downloads_ui_left_open;
static AxisIndexers     *indexers_left_open;
static AxisWebIndexers  *indexers_ui_left_open;
static AxisQualityStore *quality_left_open;
static AxisWebQuality   *quality_ui_left_open;
static AxisMovies       *movies_left_open;
static AxisTv           *tv_left_open;
static AxisBooks        *books_left_open;
static AxisMusic        *music_left_open;
static AxisImport       *import_left_open;
static AxisWebImports   *imports_ui_left_open;
static AxisIdentify     *identify_left_open;
static AxisWebIdentify  *identify_ui_left_open;
static AxisConversions    *conversions_left_open;
static AxisWebConversions *conversions_ui_left_open;
static AxisDiscover       *discover_left_open;
static AxisWebDiscover    *discover_ui_left_open;
static AxisArr            *arr_left_open;
static AxisWebArr         *arr_ui_left_open;
static AxisYoutube        *youtube_left_open;
static AxisWebYoutube     *youtube_ui_left_open;

G_STATIC_ASSERT(AXIS_CONFIG_MIN_POOL_SIZE >= AXIS_DB_POOL_MIN_SIZE);
G_STATIC_ASSERT(AXIS_CONFIG_MAX_POOL_SIZE <= AXIS_DB_POOL_MAX_SIZE);

/*
 * What the probes ask (web/axis-web-health.h, which shares each question
 * among the probes that arrive while it is asked): the pool, and the lock
 * that readiness needs held.
 */
typedef struct
{
	AxisDbPool               *pool;
	AxisDaemonLock           *daemon_lock;
	const AxisDbSchemaReport *schema;	/* (nullable) what the schema check at start found */
} Probes;

/* (Main thread) The sources of SIGINT and SIGTERM that fired and removed
 * themselves, which leaves the signal's handler as it was before GLib's: a
 * change of Axis's own, which a plugin's call that ends meanwhile is not
 * blamed for.  signals_settled() ends them. */
static gint signals_fired;

static void
signal_fired(void)
{
	signals_fired++;
	axis_plugin_thread_signals_changing();
}

/* The sources that fired are gone: their handlers are Axis's again. */
static void
signals_settled(void)
{
	for (; signals_fired > 0; signals_fired--)
		axis_plugin_thread_signals_changed();
}

static guint
add_signal_source(
	gint        signum,
	GSourceFunc func,
	gpointer    data
){
	guint id;

	axis_plugin_thread_signals_changing();
	id = g_unix_signal_add(signum, func, data);
	axis_plugin_thread_signals_changed();
	return id;
}

/* A source that fired has already removed itself. */
static void
remove_signal_source(guint id)
{
	signals_settled();
	if (g_main_context_find_source_by_id(NULL, id) == NULL)
		return;
	axis_plugin_thread_signals_changing();
	g_source_remove(id);
	axis_plugin_thread_signals_changed();
}

/*
 * (Main thread) SIGINT and SIGTERM, from before the daemon listens until
 * serve() ends: one source for each the whole way.  Each step of the start
 * once added sources of its own and removed them when it ended, which left
 * gaps: a signal between two steps met the default action (GLib's handler
 * goes with the last source of its signal) and ended the process at once,
 * and one that came while a step's sources were going was dropped with them.
 *
 * A step that can be stopped says what a signal does while it runs
 * (stop_watch_set()); between steps a signal is only kept.  The first one
 * is kept in @requested, which each step looks at before it begins, and
 * after it ends.  A step's function answers whether its source stays: as
 * before, a step's own except the plugins' goes when it fires, so that a
 * second signal ends the process.
 */
typedef struct
{
	guint        sigint_id;	/* 0 once gone */
	guint        sigterm_id;
	gboolean     requested;	/* a signal came */
	GSourceFunc  func;	/* (nullable) what the step under way does with one */
	gpointer     data;
} StopWatch;

static StopWatch stop_watch;

static gboolean
on_stop_signal(gpointer user_data)
{
	gint signum = GPOINTER_TO_INT(user_data);
	gboolean stays = G_SOURCE_REMOVE;

	if (stop_watch.func != NULL)
		stays = stop_watch.func(stop_watch.data);
	else if (!stop_watch.requested)
		g_message("shutting down before serving");
	stop_watch.requested = TRUE;
	if (stays == G_SOURCE_REMOVE) {
		if (signum == SIGINT)
			stop_watch.sigint_id = 0;
		else
			stop_watch.sigterm_id = 0;
		signal_fired();
	}
	return stays;
}

static void
stop_watch_begin(void)
{
	memset(&stop_watch, 0, sizeof(stop_watch));
	stop_watch.sigint_id = add_signal_source(SIGINT, on_stop_signal, GINT_TO_POINTER(SIGINT));
	stop_watch.sigterm_id = add_signal_source(SIGTERM, on_stop_signal, GINT_TO_POINTER(SIGTERM));
}

/* What a signal does from now on (@func NULL: it is only kept, as between
 * steps).  Returns whether one came already. */
static gboolean
stop_watch_set(
	GSourceFunc func,
	gpointer    data
){
	stop_watch.func = func;
	stop_watch.data = data;
	return stop_watch.requested;
}

/* Ends the watch; a signal from now on has the default action. */
static void
stop_watch_end(void)
{
	stop_watch_set(NULL, NULL);
	if (stop_watch.sigint_id != 0)
		remove_signal_source(stop_watch.sigint_id);
	if (stop_watch.sigterm_id != 0)
		remove_signal_source(stop_watch.sigterm_id);
	stop_watch.sigint_id = 0;
	stop_watch.sigterm_id = 0;
	signals_settled();
}

#if defined(AXIS_DEBUG)
/* (Debug builds, for the tests) AXIS_DEBUG_START_PAUSE_MS: the start waits
 * that long once the modules and the job queue have started, before the
 * daemon serves, with the main context running, as a step of the start that
 * waits for an answer does.  A signal meanwhile comes between two steps: it
 * must stop the daemon in order. */
static void
debug_start_pause(void)
{
	const gchar *text = g_getenv("AXIS_DEBUG_START_PAUSE_MS");
	guint64 ms = 0;
	gint64 until;

	if (text == NULL || !g_ascii_string_to_unsigned(text, 10, 1, 60000, &ms, NULL))
		return;
	g_message("pausing %" G_GUINT64_FORMAT " ms before serving (AXIS_DEBUG_START_PAUSE_MS)", ms);
	until = g_get_monotonic_time() + (gint64)ms * 1000;
	while (g_get_monotonic_time() < until) {
		while (g_main_context_iteration(NULL, FALSE))
			;
		g_usleep(10 * 1000);
	}
}
#endif

/* While the daemon serves: the main loop ends. */
static gboolean
on_signal(gpointer user_data)
{
	GMainLoop *loop = user_data;

	g_message("shutting down");
	g_main_loop_quit(loop);

	return G_SOURCE_REMOVE;
}

/* On a thread of its own: the database answers. */
static gboolean
probe_ping(
	gpointer  data,
	GError  **error
){
	Probes *probes = data;

	return axis_db_pool_ping(probes->pool, HEALTH_PING_TIMEOUT_MS, error);
}

/* On a thread of its own: the database answers at this build's schema. */
static gboolean
probe_current(
	gpointer  data,
	GError  **error
){
	Probes *probes = data;

	return axis_db_migrate_check_current(probes->pool, HEALTH_PING_TIMEOUT_MS, error);
}

static gboolean
probe_held(gpointer data)
{
	Probes *probes = data;

	return probes->daemon_lock == NULL || axis_daemon_lock_is_held(probes->daemon_lock);
}

/* Any thread: the schema check at start found a difference, and it is
 * strict.  The report does not change while the daemon serves. */
static const gchar *
probe_blocked(gpointer data)
{
	Probes *probes = data;

	return axis_db_schema_report_blocks(probes->schema) ? AXIS_DB_SCHEMA_NOT_READY : NULL;
}

/*
 * Start-up.  The daemon listens at once, before it has a database, so that
 * a container platform sees it alive; until everything is ready, the gate
 * (the outermost middleware) answers every request itself: /livez alive,
 * /readyz and /healthz not ready ({"status":"starting"}, or, while another
 * daemon holds the database, {"status":"held by another daemon"}), and
 * anything else 503 with Retry-After.  No page, no API and no static file
 * is served before the database is connected, held and migrated and every
 * module has started.
 *
 * While serving, a daemon that loses its database lock suspends: the gate
 * passes only the probes and the metrics to their own handlers (/readyz
 * then answers {"status":"database lock lost"}) and answers everything else
 * 503 itself, until the lock is held again (axis-daemon-lock.h).
 *
 * The phase is atomic: the start thread sets the standby, and the lock's
 * watcher the suspension.
 */
typedef enum
{
	START_WAITING,	/* for the database, or for the migrations */
	START_STANDBY,	/* another daemon holds the database */
	START_SERVING,
	START_SUSPENDED,	/* serving, but the database lock was lost */
	START_STOPPING	/* stopping: only the worker API, for this server's own worker's give-back */
} StartPhase;

typedef struct
{
	gint phase;	/* atomic: a StartPhase */
} StartGate;

static HtmxResponse *
gate_refusal(const gchar *text)
{
	HtmxResponse *response = htmx_response_new();

	htmx_response_set_status(response, 503);
	htmx_response_set_content(response, text);
	htmx_response_set_content_type(response, "text/plain; charset=utf-8");
	htmx_response_add_header(response, "Retry-After", "5");
	htmx_response_add_header(response, "Cache-Control", "no-store");

	return response;
}

/* What the gate says to a request it does not serve in @phase (and what a
 * request with a body is told then, by the request limits). */
static const gchar *
gate_words(gint phase)
{
	if (phase == START_STOPPING)
		return "Axis is stopping.\n";
	if (phase == START_SUSPENDED)
		return "Axis has lost its hold on its database and is taking it back; it serves nothing meanwhile. "
			"Try again in a few seconds.\n";
	if (phase == START_STANDBY)
		return "Axis is waiting: another Axis daemon is using this database. This one takes over when that "
			"one stops.\n";
	return "Axis is starting: it is waiting for its database. Try again in a few seconds.\n";
}

/* The request limits' words for a body refused (axis-web-limits.h). */
static const gchar *
gate_refusal_words(gpointer data)
{
	StartGate *gate = data;

	return gate_words(g_atomic_int_get(&gate->phase));
}

static void
start_gate(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	StartGate *gate = user_data;
	HtmxRequest *request;
	const gchar *path;
	HtmxResponse *response;
	gint phase = g_atomic_int_get(&gate->phase);

	if (phase == START_SERVING) {
		next(context, next_data);
		return;
	}

	request = htmx_context_get_request(context);
	path = htmx_request_get_path(request);
	if (phase == START_STOPPING) {
		/* Only this server's own worker's last requests (its job given back)
		 * get through, and any other worker's while they last. */
		if (path != NULL && g_str_has_prefix(path, AXIS_WORKER_API_PREFIX)) {
			next(context, next_data);
			return;
		}
		if (g_strcmp0(path, "/livez") == 0) {
			response = axis_web_health_probe_response(200, "stopping");
			axis_web_health_mark(request, response);
		} else if (g_strcmp0(path, "/readyz") == 0 || g_strcmp0(path, "/healthz") == 0) {
			response = axis_web_health_probe_response(503, "stopping");
			axis_web_health_mark(request, response);
		} else {
			response = gate_refusal(gate_words(phase));
		}
	} else if (phase == START_SUSPENDED) {
		/* The probes and the metrics answer from their own handlers:
		 * they change nothing, and /readyz says why it is not ready. */
		if (g_strcmp0(path, "/livez") == 0 || g_strcmp0(path, "/readyz") == 0 ||
		    g_strcmp0(path, "/healthz") == 0 || g_strcmp0(path, "/metrics") == 0) {
			next(context, next_data);
			return;
		}
		response = gate_refusal(gate_words(phase));
	} else if (g_strcmp0(path, "/livez") == 0) {
		response = axis_web_health_probe_response(200, "alive");
		axis_web_health_mark(request, response);
	} else if (g_strcmp0(path, "/readyz") == 0 || g_strcmp0(path, "/healthz") == 0) {
		response = axis_web_health_probe_response(503, phase == START_STANDBY ? "held by another daemon" :
			"starting");
		axis_web_health_mark(request, response);
	} else {
		response = gate_refusal(gate_words(phase));
	}
	/* The shell's headers are not installed yet: the strictest ones. */
	htmx_response_add_header(response, "X-Content-Type-Options", "nosniff");
	htmx_response_add_header(response, "Content-Security-Policy", "default-src 'none'; frame-ancestors 'none'");
	htmx_response_add_header(response, "Referrer-Policy", "no-referrer");
	htmx_context_set_response(context, response);	/* takes it */
}

/*
 * The start thread: connects to the database (retrying with back-off for
 * as long as database.wait allows), takes the single-daemon lock (waiting,
 * within the same database.wait, while another daemon holds it), applies the
 * migrations, checks the schema against what they make (db/axis-db-schema.h)
 * and brings the built-in profiles up to date.  It touches
 * nothing of the main loop's but the gate's phase (atomic); it hands its
 * result back through start_finished().
 */
typedef struct
{
	gchar          *url;		/* a copy; wiped when freed */
	guint           pool_size;
	guint           statement_timeout_ms;	/* database.statement_timeout; 0: none */
	guint           lock_timeout_ms;	/* database.lock_timeout; 0: none */
	gint            wait_s;	/* or AXIS_CONFIG_WAIT_FOREVER */
	AxisDbSchemaMode schema_mode;	/* database.schema_check */
	gint           *phase;	/* the gate's, atomic */
	GMutex          lock;
	GCond           wake;
	gboolean        cancelled;	/* (lock) */
	GMainLoop      *loop;
	AxisDbPool     *pool;		/* the result, or NULL */
	AxisDaemonLock *daemon_lock;	/* with it, held */
	AxisDbSchemaReport *schema;	/* what the schema check found, once migrated */
	GError         *error;	/* why not, unless cancelled */
} StartWork;

static gboolean
start_finished(gpointer data)
{
	StartWork *work = data;

	g_main_loop_quit(work->loop);
	return G_SOURCE_REMOVE;
}

/* Sleeps @ms unless cancelled first; returns FALSE when cancelled. */
static gboolean
start_sleep_ms(
	StartWork *work,
	guint      ms
){
	gint64 until = g_get_monotonic_time() + (gint64)ms * 1000;
	gboolean go_on;

	g_mutex_lock(&work->lock);
	while (!work->cancelled && g_cond_wait_until(&work->wake, &work->lock, until))
		;
	go_on = !work->cancelled;
	g_mutex_unlock(&work->lock);

	return go_on;
}

static gboolean
start_sleep(
	StartWork *work,
	guint      seconds
){
	return start_sleep_ms(work, seconds * 1000);
}

static gboolean
start_cancelled(StartWork *work)
{
	gboolean cancelled;

	g_mutex_lock(&work->lock);
	cancelled = work->cancelled;
	g_mutex_unlock(&work->lock);

	return cancelled;
}

/* While another daemon holds the database, a reminder this often. */
#define STANDBY_NOTE_US (G_GINT64_CONSTANT(600) * G_USEC_PER_SEC)

/*
 * Takes the single-daemon lock, trying again every
 * AXIS_DAEMON_LOCK_RETRY_MS while another daemon holds it (the gate then
 * says so) and with the connection's back-off while the database cannot be
 * asked, all within database.wait counted from @begin.  FALSE: cancelled,
 * or gave up (work->error says why).
 */
static gboolean
take_daemon_lock(
	StartWork      *work,
	AxisDaemonLock *daemon_lock,
	gint64          begin
){
	g_autofree gchar *noted = NULL;	/* the holder last logged */
	gint64 waiting_since = 0;
	gint64 noted_at = 0;
	guint delay = START_RETRY_FIRST_S;

	for (;;) {
		g_autofree gchar *holder = NULL;
		g_autoptr(GError) local = NULL;
		AxisDbLockResult result = axis_daemon_lock_try(daemon_lock, &holder, &local);
		gint64 now = g_get_monotonic_time();
		gint64 elapsed_s = (now - begin) / G_USEC_PER_SEC;
		guint sleep_ms;

		if (result == AXIS_DB_LOCK_TAKEN) {
			g_atomic_int_set(work->phase, START_WAITING);
			if (waiting_since != 0)
				g_message("took the database lock after waiting %" G_GINT64_FORMAT " s: the daemon that "
					"held it has stopped", (now - waiting_since) / G_USEC_PER_SEC);
			g_info("holds the database lock (database session %d, named \"%s\")",
				axis_daemon_lock_get_backend_pid(daemon_lock), axis_daemon_lock_get_name(daemon_lock));
			return TRUE;
		}

		if (result == AXIS_DB_LOCK_BUSY) {
			g_atomic_int_set(work->phase, START_STANDBY);
			if (work->wait_s == 0) {
				g_set_error(&work->error, AXIS_ERROR, AXIS_ERROR_DATABASE_IN_USE,
					"the database is in use by another Axis daemon (%s); database.wait is 0, so this one "
					"does not wait for it", holder);
				return FALSE;
			}
			if (work->wait_s != AXIS_CONFIG_WAIT_FOREVER && elapsed_s >= work->wait_s) {
				g_set_error(&work->error, AXIS_ERROR, AXIS_ERROR_DATABASE_IN_USE,
					"gave up waiting after %" G_GINT64_FORMAT " s (database.wait is %d): the database is "
					"still in use by another Axis daemon (%s)", elapsed_s, work->wait_s, holder);
				return FALSE;
			}
			if (g_strcmp0(holder, noted) != 0 || now - noted_at >= STANDBY_NOTE_US) {
				g_autofree gchar *budget = work->wait_s == AXIS_CONFIG_WAIT_FOREVER ?
					g_strdup("for as long as it takes (database.wait is forever)") :
					g_strdup_printf("for %d s at most since it started (database.wait)", work->wait_s);

				g_warning("the database is in use by another Axis daemon: %s. This daemon serves only the "
					"probes and runs no job until that one stops, then takes over; it checks every %d s, "
					"%s", holder, AXIS_DAEMON_LOCK_RETRY_MS / 1000, budget);
				g_free(noted);
				noted = g_strdup(holder);
				noted_at = now;
			}
			if (waiting_since == 0)
				waiting_since = now;
			sleep_ms = AXIS_DAEMON_LOCK_RETRY_MS;
			delay = START_RETRY_FIRST_S;
		} else {
			/* The database went away after the connection was made: as
			 * when it cannot be reached at all.  (An earlier session of
			 * this same lock cannot hold it at start, its name being new;
			 * it is waited for the same way.) */
			if (local == NULL)
				g_set_error_literal(&local, AXIS_ERROR, AXIS_ERROR_DATABASE_IN_USE,
					"an earlier connection of this daemon still holds the database lock");
			if (work->wait_s != AXIS_CONFIG_WAIT_FOREVER && elapsed_s + (gint64)delay > work->wait_s) {
				if (work->wait_s == 0)
					g_propagate_error(&work->error, g_steal_pointer(&local));
				else
					g_set_error(&work->error, AXIS_DB_ERROR, AXIS_DB_ERROR_CONNECT,
						"gave up waiting for the database after %" G_GINT64_FORMAT " s (database.wait is "
						"%d): %s", elapsed_s, work->wait_s, local->message);
				return FALSE;
			}
			g_warning("cannot take the database lock: %s; trying again in %u s", local->message, delay);
			sleep_ms = delay * 1000;
			delay = MIN(delay * 2, START_RETRY_MAX_S);
		}

		if (!start_sleep_ms(work, sleep_ms))
			return FALSE;
	}
}

static gpointer
start_main(gpointer data)
{
	StartWork *work = data;
	gint64 begin = g_get_monotonic_time();
	guint delay = START_RETRY_FIRST_S;
	AxisDbPool *pool = NULL;
	AxisDaemonLock *daemon_lock = NULL;

	/* A URL libpq cannot read never starts working: no waiting for it. */
	if (!axis_db_url_check(work->url, &work->error))
		goto done;

	for (;;) {
		g_autoptr(GError) local = NULL;
		gint64 elapsed_s;

		pool = axis_db_pool_new_full(work->url, work->pool_size, work->statement_timeout_ms, work->lock_timeout_ms,
			&local);
		if (pool != NULL)
			break;
		/* A server that is too old does not get younger. */
		if (g_error_matches(local, AXIS_DB_ERROR, AXIS_DB_ERROR_VERSION)) {
			g_propagate_error(&work->error, g_steal_pointer(&local));
			goto done;
		}
		elapsed_s = (g_get_monotonic_time() - begin) / G_USEC_PER_SEC;
		if (work->wait_s != AXIS_CONFIG_WAIT_FOREVER && elapsed_s + (gint64)delay > work->wait_s) {
			if (work->wait_s == 0)
				g_propagate_error(&work->error, g_steal_pointer(&local));
			else
				g_set_error(&work->error, AXIS_DB_ERROR, AXIS_DB_ERROR_CONNECT,
					"gave up waiting for the database after %" G_GINT64_FORMAT " s (database.wait is %d): %s",
					elapsed_s, work->wait_s, local->message);
			goto done;
		}
		g_warning("%s; trying again in %u s", local->message, delay);
		if (!start_sleep(work, delay))
			goto done;
		delay = MIN(delay * 2, START_RETRY_MAX_S);
	}
	g_info("connected to the database (pool of %u connections; statement timeout %u s, lock timeout %u s)",
		axis_db_pool_get_size(pool), axis_db_pool_get_statement_timeout(pool) / 1000,
		axis_db_pool_get_lock_timeout(pool) / 1000);

	if (start_cancelled(work))
		goto done;
	/* One daemon per database, held before anything is written: a daemon
	 * that waits for another (a newer one during an update, say) never
	 * migrates the schema under it. */
	daemon_lock = axis_daemon_lock_new(pool);
	if (!take_daemon_lock(work, daemon_lock, begin))
		goto done;
	if (start_cancelled(work))
		goto done;
	/* The schema, then the schema check (the catalog against what the
	 * migrations make: each difference is logged, and while there is one in
	 * strict mode /readyz does not answer ready; it never stops the start),
	 * then the built-in conversion profiles as this version's code has them
	 * (a built-in whose definition changed gets a new revision: the old one
	 * is kept, and the new one is locked), then the built-in quality
	 * profiles, brought up to date in place (a person never edits one), then
	 * every title's name keys that a migration left to be made again
	 * (nothing reads them before this). */
	if (!axis_db_migrate(pool, &work->error))
		goto done;
	/* A stop that came meanwhile ends the start here, as it would at the
	 * end (wait_for_database()), only sooner. */
	if (start_cancelled(work))
		goto done;
	work->schema = axis_db_schema_check(pool, NULL, work->schema_mode);
	if (start_cancelled(work))
		goto done;
	if (!axis_profile_store_sync_builtins(pool, NULL, &work->error) ||
	    !axis_quality_store_sync_builtins(pool, NULL, &work->error) ||
	    !axis_meta_fill_every_name_key(pool, &work->error))
		goto done;

	work->pool = g_steal_pointer(&pool);
	work->daemon_lock = g_steal_pointer(&daemon_lock);

done:
	/* The lock uses the pool's settings: it goes first. */
	if (daemon_lock != NULL)
		axis_daemon_lock_free(daemon_lock);
	if (pool != NULL)
		axis_db_pool_free(pool);
	g_idle_add(start_finished, work);
	return NULL;
}

static gboolean
on_start_signal(gpointer user_data)
{
	StartWork *work = user_data;

	g_message("shutting down before the database was ready");
	g_mutex_lock(&work->lock);
	work->cancelled = TRUE;
	g_cond_broadcast(&work->wake);
	g_mutex_unlock(&work->lock);

	return G_SOURCE_REMOVE;
}

/*
 * The in-process job queues of this build's modules (the queues their
 * handler tables name; the worker API's queue has no thread here).  serve()
 * checks that the job queue it builds has exactly these, so a module that
 * names another one fails every start of the daemon, its tests included.
 */
static const gchar *const job_queues[] = {
	AXIS_JOB_MAINTENANCE_QUEUE, AXIS_LIBRARY_SCAN_QUEUE, AXIS_PROBE_QUEUE, AXIS_ESTIMATE_SAMPLE_QUEUE,
	AXIS_COMPAT_QUEUE, AXIS_META_QUEUE, AXIS_DOWNLOAD_QUEUE, AXIS_ACQUIRE_SEARCH_QUEUE, AXIS_CONVERSION_QUEUE,
	AXIS_YOUTUBE_QUEUE, AXIS_BOOKS_CONVERT_QUEUE, AXIS_BOOKS_FETCH_QUEUE, AXIS_BOOKS_IRC_QUEUE,
	AXIS_BOOKS_SEND_QUEUE, AXIS_MUSIC_FIX_COMPARE_QUEUE, AXIS_MUSIC_FIX_TAGS_QUEUE,
	AXIS_MUSIC_SOULSEEK_QUEUE,
	NULL
};

/* The worker threads the job queue will have, at the configured concurrency
 * (1 for a queue not set), and the connections it needs of the pool. */
static guint
jobs_pool_need(
	AxisConfig *config,
	guint      *threads
){
	guint total = 0;
	guint i;

	for (i = 0; job_queues[i] != NULL; i++) {
		guint n = AXIS_JOB_QUEUE_DEFAULT_CONCURRENCY;

		axis_config_get_jobs_concurrency(config, job_queues[i], &n);
		total += n;
	}
	if (threads != NULL)
		*threads = total;
	return total + AXIS_JOB_QUEUE_RESERVED_CONNECTIONS;
}

/*
 * The pool's size: as set, when it is set, refused (before the database is
 * asked anything, so that no migration of this build is applied and the
 * image before it still starts) when it is less than the job queue needs;
 * otherwise what the queue needs and AXIS_CONFIG_POOL_HEADROOM for the pages,
 * the health checks and the worker API, never less than
 * AXIS_CONFIG_DEFAULT_POOL_SIZE, so that a build with another queue never
 * stops a setup that set nothing.
 */
static gboolean
pool_size_for(
	AxisConfig  *config,
	guint       *size,
	GError     **error
){
	guint threads = 0;
	guint need = jobs_pool_need(config, &threads);

	if (axis_config_has_database_pool_size(config)) {
		*size = axis_config_get_database_pool_size(config);
		if (*size >= need)
			return TRUE;
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG,
			"the database pool has %u connections, but the job queue needs %u: one for each of its %u worker "
			"threads (the queues' concurrency added up) and %d for itself; set database.pool_size (or "
			"AXIS_DATABASE_POOL_SIZE) to at least %u (%u leaves room for the pages), or remove it and Axis "
			"chooses; nothing was changed in the database", *size, need, threads,
			AXIS_JOB_QUEUE_RESERVED_CONNECTIONS, need, need + AXIS_CONFIG_POOL_HEADROOM);
		return FALSE;
	}

	*size = MAX(need + AXIS_CONFIG_POOL_HEADROOM, AXIS_CONFIG_DEFAULT_POOL_SIZE);
	if (*size > AXIS_CONFIG_MAX_POOL_SIZE)
		*size = MAX(need, AXIS_CONFIG_MAX_POOL_SIZE);
	if (*size <= AXIS_CONFIG_MAX_POOL_SIZE)
		return TRUE;
	g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG,
		"the job queue needs %u database connections (%u worker threads and %d for itself), more than the pool "
		"can have (%d); lower jobs.concurrency", need, threads, AXIS_JOB_QUEUE_RESERVED_CONNECTIONS,
		AXIS_CONFIG_MAX_POOL_SIZE);
	return FALSE;
}

/*
 * Runs the main loop (the gate answering the probes) while the start thread
 * works.  SIGINT and SIGTERM cancel the wait between attempts; a connection
 * attempt, a migration or a check in progress is finished first (each is
 * bounded, and a migration is a transaction), and the start ends after it,
 * even when it was the last step.  Returns the migrated pool and, in
 * *@daemon_lock, the single-daemon lock, held, and in *@schema what the
 * schema check found; or %NULL: with *@stopped set when a signal came before
 * the start was done, else with @error set.
 */
static AxisDbPool *
wait_for_database(
	AxisConfig          *config,
	StartGate           *gate,
	AxisDaemonLock     **daemon_lock,
	AxisDbSchemaReport **schema,
	gboolean            *stopped,
	GError             **error
){
	g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
	StartWork work;
	GThread *thread;

	*stopped = FALSE;
	*daemon_lock = NULL;
	*schema = NULL;
	memset(&work, 0, sizeof(work));
	if (!pool_size_for(config, &work.pool_size, error))
		return NULL;
	/* Told to stop already, while it began to listen. */
	if (stop_watch.requested) {
		*stopped = TRUE;
		return NULL;
	}
	work.url = g_strdup(axis_config_get_database_url(config));
	work.wait_s = axis_config_get_database_wait(config);
	work.statement_timeout_ms = axis_config_get_database_statement_timeout(config) * 1000;
	work.lock_timeout_ms = axis_config_get_database_lock_timeout(config) * 1000;
	work.schema_mode = axis_config_get_database_schema_warn(config) ? AXIS_DB_SCHEMA_WARN : AXIS_DB_SCHEMA_STRICT;
	work.phase = &gate->phase;
	work.loop = loop;
	g_mutex_init(&work.lock);
	g_cond_init(&work.wake);

	stop_watch_set(on_start_signal, &work);
	thread = g_thread_new("axis-start", start_main, &work);
	g_main_loop_run(loop);
	g_thread_join(thread);
	/* start_finished() has run: nothing of @work is left on the loop. */
	stop_watch_set(NULL, NULL);
	signals_settled();

	/* A stop that came during the last step, which is finished first, is
	 * not forgotten: the start ends as for one that came before it.  (One
	 * that comes from now on is seen by the next step, or the main loop.) */
	if (stop_watch.requested && work.pool != NULL) {
		/* The lock uses the pool's settings: it goes first. */
		axis_daemon_lock_free(work.daemon_lock);
		work.daemon_lock = NULL;
		axis_db_pool_free(work.pool);
		work.pool = NULL;
	}
	if (work.pool == NULL) {
		if (work.cancelled || stop_watch.requested)
			*stopped = TRUE;
		else if (work.error != NULL)
			g_propagate_error(error, g_steal_pointer(&work.error));
		else
			g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_LISTEN, "start-up failed");
	}
	g_clear_error(&work.error);
	memset(work.url, 0, strlen(work.url));
	g_free(work.url);
	g_mutex_clear(&work.lock);
	g_cond_clear(&work.wake);

	*daemon_lock = work.daemon_lock;
	if (work.pool != NULL)
		*schema = g_steal_pointer(&work.schema);
	axis_db_schema_report_free(work.schema);
	return work.pool;
}

/*
 * The job queue: every module's job kinds and schedules (the queue's own
 * retention job among them), with the concurrency the configuration sets.
 */
static AxisJobQueue *
jobs_new(
	AxisConfig         *config,
	AxisDbPool         *pool,
	AxisModuleRegistry *modules,
	AxisJobRegistry   **registry_out,
	GError            **error
){
	g_autoptr(AxisJobRegistry) registry = axis_job_registry_new();
	g_autoptr(AxisJobQueue) queue = NULL;
	g_auto(GStrv) queues = NULL;
	guint i;

	if (!axis_job_registry_add_modules(registry, modules, error))
		return NULL;
	/* The kinds only remote workers run, through the worker API. */
	if (!axis_worker_api_register_kinds(registry, modules, error))
		return NULL;
	/* Every job is named in plain words and is work or upkeep wherever it
	 * is shown: a kind that says neither is a mistake in its module. */
	{
		g_auto(GStrv) undescribed = axis_job_registry_list_undescribed(registry);

		if (undescribed[0] != NULL) {
			g_autofree gchar *list = g_strjoinv(", ", undescribed);

			g_set_error(error, AXIS_ERROR, AXIS_ERROR_MODULE,
				"job kinds without a label or a class (work or upkeep): %s", list);
			return NULL;
		}
	}

	queue = axis_job_queue_new(pool, registry);
	queues = axis_config_list_jobs_concurrency(config);
	for (i = 0; queues[i] != NULL; i++) {
		guint n = 0;

		axis_config_get_jobs_concurrency(config, queues[i], &n);
		axis_job_queue_set_concurrency(queue, queues[i], n);
	}

	*registry_out = axis_job_registry_ref(registry);
	return g_steal_pointer(&queue);
}

/* Jobs held for a module start as soon as it is switched on. */
static void
on_module_switched(
	AxisModuleRegistry *registry,
	const gchar        *id,
	gboolean            enabled,
	gpointer            user_data
){
	if (enabled)
		axis_job_queue_wake(user_data);
}

/* Who hears that a worker registered, or that conversion work was resumed:
 * set before serving, and this server's own worker once it is made. */
typedef struct
{
	AxisWebWorkers    *workers_ui;
	AxisJobQueue      *jobs;
	AxisWorkerApi     *worker_api;	/* nullable until made */
	AxisWorkerBuiltIn *built_in;	/* nullable */
} Listeners;

/* A worker registered: the pages that wait for one look again, and this
 * server's own worker, if it was that one, runs. */
static void
on_worker_registered(
	const gchar *worker,
	gpointer     user_data
){
	Listeners *listeners = user_data;

	axis_web_workers_note_registered(listeners->workers_ui, worker);
	if (listeners->built_in != NULL)
		axis_worker_builtin_note_registered(listeners->built_in, worker);
}

/* --no-plugins. */
static gboolean no_plugins;

/* The kinds that plugins bring.  One that a layer does not take (its name is
 * taken) is left out. */
typedef struct
{
	AxisDownloads *downloads;
	AxisIndexers  *indexers;
	AxisMeta      *meta;
} PluginKinds;

static void
add_plugin_download(
	const AxisDownloadKindInfo *info,
	gpointer                    data
){
	g_autoptr(GError) error = NULL;

	if (((PluginKinds *)data)->downloads != NULL && !axis_downloads_add_kind(((PluginKinds *)data)->downloads, info, &error))
		g_message("plugins: %s", error->message);
}

static void
add_plugin_indexer(
	const AxisIndexerKindInfo *info,
	gpointer                   data
){
	g_autoptr(GError) error = NULL;

	if (((PluginKinds *)data)->indexers != NULL && !axis_indexers_add_kind(((PluginKinds *)data)->indexers, info, &error))
		g_message("plugins: %s", error->message);
}

static void
add_plugin_meta(
	const AxisMetaProviderInfo *info,
	gpointer                    data
){
	g_autoptr(GError) error = NULL;

	if (((PluginKinds *)data)->meta != NULL && !axis_meta_add_provider(((PluginKinds *)data)->meta, info, &error))
		g_message("plugins: %s", error->message);
}

static void
add_plugin_kinds(
	AxisPluginManager *plugins,
	AxisDownloads     *downloads,
	AxisIndexers      *indexers,
	AxisMeta          *meta
){
	PluginKinds kinds;

	kinds.downloads = downloads;
	kinds.indexers = indexers;
	kinds.meta = meta;
	if (plugins != NULL)
		axis_plugin_providers_add(plugins, add_plugin_download, add_plugin_indexer, add_plugin_meta, &kinds);
}

/* Whichever way serve() ends: what an abandoned call may still use is kept. */
typedef struct
{
	gboolean           *pool_in_use;
	AxisPluginRequests *requests;
	AxisPluginManager  *manager; /* never freed */
} PluginsEnd;

static void
plugins_end_clear(PluginsEnd *end)
{
	guint running = 0;

	if (end->manager == NULL)
		return;
	axis_plugin_requests_end(end->requests);
	(void)axis_plugin_thread_get_lost(&running);
	if (running > 0 || axis_plugin_manager_is_busy(end->manager))
		*end->pool_in_use = TRUE;
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(PluginsEnd, plugins_end_clear)

typedef struct
{
	const AxisPluginConfig  *config;
	AxisPluginManager       *manager;
	GError                  *error;
	gint                     done; /* atomic */
	gint                     stopped; /* atomic */
} PluginsMaking;

static gpointer
make_plugins_thread(gpointer data)
{
	PluginsMaking *making = data;

	making->manager = axis_plugin_manager_new(making->config, &making->error);
	g_atomic_int_set(&making->done, 1);
	g_main_context_wakeup(NULL);
	return NULL;
}

static gboolean
on_making_signal(gpointer data)
{
	/* In this order: the manager looks at it once it can be found. */
	g_atomic_int_set(&((PluginsMaking *)data)->stopped, 1);
	axis_plugin_manager_cancel(NULL);
	return G_SOURCE_CONTINUE;
}

/* Loading and compiling takes as long as it takes: meanwhile the gate answers
 * (/livez), and a signal ends it.  Nothing is loaded after a signal that came
 * before. */
static AxisPluginManager *
make_plugins(
	AxisPluginConfig  *config,
	gboolean          *stopped,
	GError           **error
){
	PluginsMaking making = { config, NULL, NULL, 0, 0 };
	GThread *thread;

	*stopped = FALSE;
	if (stop_watch_set(on_making_signal, &making)) {
		stop_watch_set(NULL, NULL);
		*stopped = TRUE;
		return NULL;
	}
	g_info("loading the plugins");
	config->stop = &making.stopped;
	thread = g_thread_new("axis-plugins", make_plugins_thread, &making);
	while (!g_atomic_int_get(&making.done))
		g_main_context_iteration(NULL, TRUE);
	g_thread_join(thread);
	config->stop = NULL;
	stop_watch_set(NULL, NULL);
	signals_settled();
	if (making.stopped != 0)
		g_message("shutting down while the plugins were loaded");
	*stopped = making.stopped != 0 || stop_watch.requested;
	if (making.error != NULL)
		g_propagate_error(error, making.error);
	return making.manager;
}

static gboolean
wake_jobs(gpointer user_data)
{
	axis_job_queue_wake(user_data);
	return G_SOURCE_REMOVE;
}

/* Conversion work held since the start is resumed (on a page's thread): the
 * jobs held start at once, from the main loop, and count as ready from now
 * for this server's own worker's deferral, and this server's own worker,
 * which waited for it, starts (built-in-worker). */
static void
on_conversions_resumed(gpointer user_data)
{
	Listeners *listeners = user_data;

	if (listeners->worker_api != NULL)
		axis_worker_api_note_resumed(listeners->worker_api);
	if (listeners->built_in != NULL)
		axis_worker_builtin_note_resumed(listeners->built_in);
	g_idle_add(wake_jobs, listeners->jobs);
}

/* convert.on_this_server, when the deployment gives it
 * (AXIS_CONVERT_ON_THIS_SERVER): it wins over the Settings page. */
static gboolean
give_on_this_server(
	AxisConfig    *config,
	AxisSettings  *settings,
	GError       **error
){
	const gchar *origin = NULL;
	const gchar *value = axis_config_get_convert_on_this_server(config, &origin);

	if (value == NULL)
		return TRUE;
	if (!axis_settings_give(settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, value, origin, error))
		return FALSE;
	g_message("\"Convert on this server\" is %s, given by %s; the Settings page does not change it",
		strcmp(value, "true") == 0 ? "on" : "off", origin);
	return TRUE;
}

/* An import placed files (on the import job's thread): the standing
 * conversion runs' pick-up is queued, de-duplicated. */
static void
on_imported(
	gint64   import_id,
	gpointer user_data
){
	(void)import_id;
	axis_conversion_runs_nudge(user_data);
}

/*
 * What the single-daemon lock's watcher stops and starts again
 * (axis-daemon-lock.h).  Its hooks run on the watcher's thread; what must
 * happen on the main loop is passed there.
 */
typedef struct
{
	AxisDaemonLock *daemon_lock;
	AxisJobQueue   *jobs;
	AxisWorkerApi  *worker_api;
	StartGate      *gate;
	AxisWebLimits  *limits;	/* bodies follow the gate */
	GMainLoop      *loop;
	AxisPluginManager *plugins;	/* nullable */
	AxisWeb        *web;	/* nullable: the notices are told while the lock is held */
	gboolean        taken;	/* main loop: another session took the lock */
} Serving;

/* Main loop: the worker API hands back no lease while the lock is not held
 * (its workers' requests are refused meanwhile). */
static gboolean
serving_pause_workers(gpointer data)
{
	Serving *serving = data;

	axis_worker_api_pause(serving->worker_api, !axis_daemon_lock_is_held(serving->daemon_lock));
	return G_SOURCE_REMOVE;
}

/* Main loop: the daemon stops (status 1), to start afresh as a standby. */
static gboolean
serving_stop_taken(gpointer data)
{
	Serving *serving = data;

	serving->taken = TRUE;
	g_main_loop_quit(serving->loop);
	return G_SOURCE_REMOVE;
}

static void
on_lock_lost(gpointer data)
{
	Serving *serving = data;

	/* No new request (nor any body: what still answers needs none), then
	 * no new job, and every running one told to stop.  A daemon that is
	 * stopping stays so (its gate lets the worker API through). */
	if (g_atomic_int_compare_and_exchange(&serving->gate->phase, START_SERVING, START_SUSPENDED))
		axis_web_limits_set_bodies(serving->limits, FALSE);
	axis_job_queue_suspend(serving->jobs);
	if (serving->plugins != NULL)
		axis_plugin_manager_set_paused(serving->plugins, TRUE);
	/* Nothing of the notices is told or recorded meanwhile (any thread). */
	if (serving->web != NULL)
		axis_web_attention_set_telling(serving->web, FALSE);
	g_idle_add(serving_pause_workers, serving);
}

static gboolean
on_lock_wait_handlers(
	gpointer data,
	guint    timeout_ms
){
	Serving *serving = data;

	return axis_job_queue_wait_handlers(serving->jobs, timeout_ms);
}

static void
on_lock_regained(
	gpointer     data,
	gint         backend_pid,
	const gchar *backend_start
){
	Serving *serving = data;

	/* The new session is the one the claims and renewals depend on. */
	axis_job_queue_set_lock(serving->jobs, axis_daemon_lock_get_key(serving->daemon_lock), backend_pid,
		backend_start);
	axis_job_queue_resume(serving->jobs);
	if (serving->plugins != NULL)
		axis_plugin_manager_set_paused(serving->plugins, FALSE);
	/* What stands is told at the next reading. */
	if (serving->web != NULL)
		axis_web_attention_set_telling(serving->web, TRUE);
	g_idle_add(serving_pause_workers, serving);
	axis_web_limits_set_bodies(serving->limits, TRUE);
	/* Not while it stops (the job queue does not resume then either). */
	(void)g_atomic_int_compare_and_exchange(&serving->gate->phase, START_SUSPENDED, START_SERVING);
}

static void
on_lock_taken(gpointer data)
{
	g_idle_add(serving_stop_taken, data);
}

/* Whether the daemon serves: what the portal listener asks before it answers
 * anything (api/axis-portal-api.h).  Any thread. */
static gboolean
portal_serving(gpointer data)
{
	StartGate *gate = data;

	return g_atomic_int_get(&gate->phase) == START_SERVING;
}

/* The API listener asks the same (api/axis-api.h).  Any thread. */
static gboolean
api_serving(gpointer data)
{
	return portal_serving(data);
}

/* An account that is disabled, demoted or deleted loses its API tokens, in
 * the transaction of that change (web/axis-user-store.h). */
static gboolean
api_revoke_maker(
	AxisDbConn      *conn,
	gint64           id,
	AxisUserRevoke   why,
	gpointer         user_data,
	GError         **error
){
	AxisApiRevokeReason reason = why == AXIS_USER_REVOKE_DISABLED ? AXIS_API_REVOKED_MAKER_DISABLED :
		why == AXIS_USER_REVOKE_DEMOTED ? AXIS_API_REVOKED_MAKER_DEMOTED : AXIS_API_REVOKED_MAKER_DELETED;

	return axis_api_tokens_revoke_maker(user_data, conn, id, "axis", reason, error);
}

static const AxisDaemonLockHooks lock_hooks = {
	on_lock_lost,
	on_lock_wait_handlers,
	on_lock_regained,
	on_lock_taken
};

static gboolean give_provider_keys(AxisConfig *config, AxisSettings *settings, GError **error);

/*
 * Serves until SIGINT or SIGTERM, or until another session takes the
 * database lock this daemon lost (then status 1).  The database is ready
 * (connected, held with @daemon_lock and migrated) before this is called,
 * and @server is already listening behind @gate, which answers only the
 * probes until this opens it, once every route is registered and every
 * module has started.  Sets *@pool_in_use when job threads that may still
 * use the pool were left running at shutdown: the pool (and the lock) must
 * then not be freed.
 */
static int
serve(
	AxisConfig     *config,
	AxisDbPool     *pool,
	AxisDaemonLock *daemon_lock,
	const AxisDbSchemaReport *schema,
	AxisDataDir    *data,
	HtmxServer     *server,
	StartGate      *gate,
	AxisWebMetrics *metrics,
	gboolean       *pool_in_use,
	GError        **error
){
	g_autoptr(AxisModuleRegistry) registry = axis_module_registry_new();
	g_autoptr(AxisSettings) settings = axis_settings_new();	/* before @web_settings goes */
	g_autoptr(AxisWebSettings) web_settings = axis_web_settings_new(settings, pool);
	g_autoptr(AxisHistory) history = axis_history_new(settings);	/* after @jobs */
	g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
	g_autoptr(AxisWorkerTokens) worker_tokens = axis_worker_tokens_new();	/* after @auth, @worker_api, @workers_ui */
	g_autoptr(AxisJobRegistry) job_registry = NULL;
	g_autoptr(AxisJobQueue) jobs = NULL;
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisPortalTokens) portal_tokens = axis_portal_tokens_new();	/* after @auth, @portal_api, the pages */
	g_autoptr(AxisApiTokens) api_tokens = axis_api_tokens_new();	/* after @auth, @api, the pages */
	g_autoptr(AxisWebAuth) auth = NULL;	/* after @hub and @web are freed */
	g_autoptr(AxisApi) api = NULL;	/* before @auth: it asks it for the trusted proxies */
	g_autoptr(AxisWebApiAccess) api_access_ui = NULL;	/* after @web, before @pool goes */
	g_autoptr(HtmxServer) api_server = NULL;	/* the API listener, when one is configured */
	g_autoptr(AxisPortalApi) portal_api = NULL;	/* before @auth: it asks it who a request is from */
	g_autoptr(HtmxServer) portal_server = NULL;	/* the portal listener, when one is configured */
	g_autoptr(AxisWorkerApi) worker_api = NULL;	/* after @web */
	g_autoptr(AxisWebWorkers) workers_ui = NULL;	/* after @web */
	g_autoptr(AxisWebHub) hub = NULL;	/* after @jobs_ui, before @auth */
	g_autoptr(AxisWebJobs) jobs_ui = NULL;	/* after @web, before @pool goes */
	g_autoptr(AxisWebStorage) storage_ui = NULL;	/* after @web, before @hub */
	g_autoptr(AxisWebLibrary) library_ui = NULL;	/* after @web */
	g_autoptr(AxisWebProbe) probe_ui = NULL;	/* after @web */
	g_autoptr(AxisWebPreview) preview = NULL;	/* after @web; stopped before @storage */
	g_autoptr(AxisWebBrowser) browser_ui = NULL;	/* after @web, before @hub */
	g_autoptr(AxisWebAnalysis) analysis_ui = NULL;	/* after @web */
	g_autoptr(AxisWebSavings) savings_ui = NULL;	/* after @web */
	g_autoptr(AxisWebCompat) compat_ui = NULL;	/* after @web */
	g_autoptr(AxisWebProfiles) profiles_ui = NULL;	/* after @web */
	g_autoptr(AxisWebConversions) conversions_ui = NULL;	/* after @web, @probe_ui and @worker_api stop */
	g_autoptr(AxisConversions) conversions = NULL;
	g_autoptr(AxisWebMeta) meta_ui = NULL;	/* after @web */
	g_autoptr(AxisWebDownloads) downloads_ui = NULL;	/* after @web, before @hub */
	g_autoptr(AxisDownloads) downloads = NULL;
	g_autoptr(AxisWebIndexers) indexers_ui = NULL;	/* after @web */
	g_autoptr(AxisIndexers) indexers = NULL;
	g_autoptr(AxisWebImports) imports_ui = NULL;	/* after @web and @probe_ui stop */
	g_autoptr(AxisImport) import = NULL;	/* after @movies and @tv, which borrow it */
	g_autoptr(AxisWebDiscover) discover_ui = NULL;	/* after @web */
	g_autoptr(AxisDiscover) discover = NULL;
	g_autoptr(AxisWebArr) arr_ui = NULL;	/* after @web */
	g_autoptr(AxisArr) arr = NULL;
	g_autoptr(AxisYoutube) youtube = NULL;	/* before @downloads, whose built-in kind it is; before @tv,
						 * which borrows it */
	g_autoptr(AxisWebYoutube) youtube_ui = NULL;	/* after @web; declared after @youtube, which its
							 * stop calls, so that it is freed first */
	g_autoptr(AxisRequests) requests = NULL;	/* after @web; it keeps its own references */
	g_autoptr(AxisMovies) movies = NULL;	/* after @web */
	g_autoptr(AxisTv) tv = NULL;	/* after @web */
	g_autoptr(AxisBooks) books = NULL;	/* after @web */
	g_autoptr(AxisMusic) music = NULL;	/* after @web */
	g_autoptr(AxisWebReady) ready_ui = NULL;	/* after @web */
	g_autoptr(AxisWebSetup) setup_ui = NULL;	/* after @web */
	g_autoptr(AxisWebIdentify) identify_ui = NULL;	/* after @web */
	g_autoptr(AxisIdentify) identify = NULL;	/* before @movies, which it borrows as its owner */
	g_autoptr(AxisWebQuality) quality_ui = NULL;	/* after @web */
	g_autoptr(AxisQualityStore) quality = NULL;
	g_autoptr(AxisMeta) meta = NULL;
	g_autoptr(AxisCompat) compat = NULL;
	g_autoptr(AxisWeb) web = NULL;	/* before @server is freed */
	g_autoptr(AxisEstimator) estimator = NULL;
	g_autoptr(AxisAnalysis) analysis = NULL;
	g_autoptr(AxisProbe) probe = NULL;
	g_autoptr(AxisLibrary) library = NULL;
	g_autoptr(AxisStorage) storage = NULL;
	AxisWebHealth *health = NULL;
	g_autoptr(AxisWebPlugins) plugins_ui = NULL;
	static AxisPluginRequests plugin_requests;	/* a plugin thread may be in it when serve() ends */
	gboolean guards_left = FALSE;
	gboolean plugins_busy = FALSE;
	gboolean stopped = FALSE;
	g_auto(PluginsEnd) plugins_end = { pool_in_use, &plugin_requests, NULL };	/* after @plugins was stopped */
	g_autoptr(AxisPluginManager) plugins = NULL;	/* declared last: stopped before what it uses goes */
	AxisWebDatabase *database_ui = NULL;	/* the shell's: freed with @web */
	AxisWorkerBuiltIn *built_in = NULL;	/* made once the daemon serves; stopped first */
	g_autofree gchar *built_in_name = NULL;
	gint64 built_in_id = 0;
	Listeners listeners;
	Probes probes;
	Serving serving;

	*pool_in_use = FALSE;
	memset(&serving, 0, sizeof(serving));
	memset(&listeners, 0, sizeof(listeners));

	/* Region and language first: its card leads the Settings page, and the
	 * settings of later modules follow it (add-region-rule). */
	if (!axis_module_registry_register(registry, axis_region_get_module(), NULL, error))
		return 1;
	if (!axis_module_registry_register(registry, axis_job_builtin_get_module(), settings, error))
		return 1;
	/* How long the history of movies, series, downloads and imports is kept. */
	if (!axis_module_registry_register(registry, axis_history_get_module(), history, error))
		return 1;
	/* The Settings and Modules pages. */
	if (!axis_module_registry_register(registry, axis_web_settings_get_module(), web_settings,
	                                   error))
		return 1;
	/* The Jobs pages and the hub their live updates go through. */
	hub = axis_web_hub_new(NULL);
	jobs_ui = axis_web_jobs_new(pool, hub);
	if (!axis_module_registry_register(registry, axis_web_jobs_get_module(), jobs_ui, error))
		return 1;
	/* Volumes and roots, their check and their pages. */
	storage = axis_storage_new(pool, settings);
	storage_ui = axis_web_storage_new(storage, hub);
	if (!axis_module_registry_register(registry, axis_web_storage_get_module(), storage_ui, error))
		return 1;
	/* The file index: scans of the roots, and each root's page. */
	library = axis_library_new(pool, storage);
	library_ui = axis_web_library_new(library, storage);
	if (!axis_module_registry_register(registry, axis_web_library_get_module(), library_ui, error))
		return 1;
	/* What is inside the indexed video and audio files (ffprobe). */
	probe = axis_probe_new(pool, storage, settings);
	probe_ui = axis_web_probe_new(probe, storage);
	if (!axis_module_registry_register(registry, axis_web_probe_get_module(), probe_ui, error))
		return 1;
	/* The Library pages: volumes, folders and files, read from the index. */
	browser_ui = axis_web_browser_new(library, probe, storage, hub);
	if (!axis_module_registry_register(registry, axis_web_browser_get_module(), browser_ui, error))
		return 1;
	/* The Analysis pages: reports computed from the index into snapshots. */
	analysis = axis_analysis_new(pool, settings);
	analysis_ui = axis_web_analysis_new(analysis);
	if (!axis_module_registry_register(registry, axis_web_analysis_get_module(), analysis_ui, error))
		return 1;
	/* The Savings pages: what each conversion target would save, the file
	 * page's "If converted" card and the file lists by estimate. */
	estimator = axis_estimator_new(pool, storage, settings);
	savings_ui = axis_web_savings_new(estimator);
	if (!axis_module_registry_register(registry, axis_web_savings_get_module(), savings_ui, error))
		return 1;
	axis_web_probe_set_estimator(probe_ui, estimator);
	axis_web_browser_set_estimator(browser_ui, estimator);
	/* The Compatibility pages: what the household's players can play, read
	 * from the media server; the Savings pages show its verdicts. */
	compat = axis_compat_new(pool, storage, settings, estimator);
	compat_ui = axis_web_compat_new(compat);
	if (!axis_module_registry_register(registry, axis_web_compat_get_module(), compat_ui, error))
		return 1;
	axis_web_savings_set_compat(savings_ui, compat);
	/* The conversion profiles: their pages and the assignment to roots. */
	profiles_ui = axis_web_profiles_new(estimator);
	axis_web_profiles_set_compat(profiles_ui, compat);
	if (!axis_module_registry_register(registry, axis_web_profiles_get_module(), profiles_ui, error))
		return 1;
	/* Plugins, when they are allowed: loaded here, before the layers below
	 * take the kinds they bring. */
	if (!axis_config_get_plugins_enabled(config) && !axis_plugin_any_guards(pool, &guards_left, error))
		return 1;
	if (axis_config_get_plugins_enabled(config) || guards_left) {
		g_autofree gchar *path = g_build_filename(axis_data_dir_get_path(data), "plugins", NULL);
		g_autofree gchar *self_path = g_file_read_link("/proc/self/exe", NULL);
		g_autofree gchar *built_in_path = axis_plugin_installed(self_path, AXIS_PLUGIN_BUILT_IN_DIR);
		g_autofree gchar *include_path = axis_plugin_installed(self_path, AXIS_PLUGIN_INCLUDE_DIR);
		g_autofree gchar *guard_problem = NULL;
		AxisPluginConfig plugin_config;

		memset(&plugin_config, 0, sizeof(plugin_config));
		plugin_requests.pool = pool;
		plugin_requests.library = library;
		plugin_config.pool = pool;
		plugin_config.built_in_dir = built_in_path;
		plugin_config.own_sha256 = axis_own_plugins_sha256;
		plugin_config.plugin_dir = axis_config_get_plugins_dir(config);
		plugin_config.include_dir = include_path;
		if (self_path == NULL) {
			g_set_error_literal(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "the daemon's own program cannot be found "
				"(/proc/self/exe), and plugins are tried in it before they are loaded");
			return 1;
		}
		plugin_config.checker = self_path;
		plugin_config.data_dir = path;
		/* Open for as long as the process: an abandoned call may use it. */
		plugin_config.data_dir_fd = axis_data_dir_subdir(data, "plugins", error);
		if (plugin_config.data_dir_fd < 0)
			return 1;
		plugin_config.safe = no_plugins || !axis_config_get_plugins_enabled(config);
		plugin_config.scripts_unconfined = axis_config_get_plugins_scripts_unconfined(config);
		if (!axis_config_get_plugins_enabled(config)) {
			plugin_config.safe_text = "Plugins are off (AXIS_PLUGINS_ENABLED), and this one is switched on and has a say in "
				"what is replaced, deleted or converted: that is held until you switch it off here, or plugins on.";
			g_warning("plugins are off, and one that is switched on has a say in what is replaced, deleted or converted: "
				"that is held (System, General, Plugins)");
		}
		plugin_config.request = axis_plugin_requests_ask;
		plugin_config.request_data = &plugin_requests;
		/* Where a plugin's fault could not be recovered, Axis starts as with
		 * --no-plugins (what a plugin switched on guards stays held), and
		 * says why, here and on the page. */
		if (!plugin_config.safe && !axis_fault_guard_init()) {
			guard_problem = g_strdup_printf("Plugins are on, but cannot run on this machine: %s. None is loaded; what "
				"one that is switched on has a say in (replacing, deleting, converting) is held.",
				axis_fault_guard_get_problem() != NULL ? axis_fault_guard_get_problem() : "a signal handler was refused");
			g_warning("%s", guard_problem);
			plugin_config.safe = TRUE;
			plugin_config.safe_text = guard_problem;
		}
		plugins = make_plugins(&plugin_config, &stopped, error);
		plugins_end.manager = plugins;
		if (stopped) {
			htmx_server_stop(server);
			return 0;
		}
		if (plugins == NULL)
			return 1;
	} else {
		axis_plugin_forget_subscriptions(pool);
	}
	plugins_ui = axis_web_plugins_new(plugins, pool);
	/* (A manager made only to hold what a plugin guards is not plugins on.) */
	axis_web_plugins_set_plugins_off(plugins_ui, !axis_config_get_plugins_enabled(config));
	if (!axis_module_registry_register(registry, axis_web_plugins_get_module(), plugins_ui, error))
		return 1;
	/* Remote workers: their tokens (by hash), their page, and (below) the
	 * worker API they call. */
	{
		AxisDbConn *conn = axis_db_pool_acquire(pool, error);
		gboolean loaded;

		if (conn == NULL)
			return 1;
		/* And the request portal's, a class of their own. */
		loaded = axis_worker_tokens_load(worker_tokens, conn, error) &&
			axis_portal_tokens_load(portal_tokens, conn, error) &&
			axis_api_tokens_load(api_tokens, conn, error);
		axis_db_pool_release(pool, conn);
		if (!loaded)
			return 1;
	}
	/* From now on a disabled, demoted or deleted administrator's API tokens
	 * are revoked with that change (cleared again when the daemon stops). */
	axis_user_store_set_revoke_func(api_revoke_maker, api_tokens);
	/* This server's own worker's row (built-in-worker): made when there is
	 * none; its program is started once the daemon serves. */
	if (!axis_worker_store_ensure_built_in(pool, &built_in_id, &built_in_name, error))
		return 1;
	workers_ui = axis_web_workers_new(pool, worker_tokens, estimator,
		axis_config_get_worker_lease(config) * 1000 / 4);
	if (!axis_module_registry_register(registry, axis_web_workers_get_module(), workers_ui, error))
		return 1;
	/* Conversions: one file at a time on request, encoded on a worker, checked
	 * by the daemon and put in the original's place; a "Convert this file"
	 * card on the file page. */
	conversions = axis_conversions_new(pool, settings, storage, probe, estimator);
	axis_conversions_set_verdict(conversions, axis_web_conversions_compat_verdict, compat);
	conversions_ui = axis_web_conversions_new(conversions);
	if (!axis_module_registry_register(registry, axis_web_conversions_get_module(), conversions_ui, error))
		return 1;
	axis_web_probe_add_file_card(probe_ui, axis_web_conversions_file_collect, axis_web_conversions_file_render,
		axis_web_conversions_file_free, conversions_ui);
	/* Playing a file, or a trial's converted file, in the browser or in a
	 * media player through a link: the file page and a conversion's page
	 * show the players, and their modules register the routes. */
	preview = axis_web_preview_new(storage, probe, conversions, NULL);
	axis_web_probe_set_preview(probe_ui, preview);
	axis_web_conversions_set_preview(conversions_ui, preview);
	/* The Workers page says what workers do where the checks run. */
	axis_web_workers_set_conversions(workers_ui, conversions);
	/* Metadata: titles from the providers, kept in the database, and their
	 * artwork in the data directory.  TMDb is the provider of films and
	 * series; TheTVDB, after it, a second source of series' details, asked
	 * only where it is named and offered only with its key.  Hardcover gives
	 * the details of books once a person signs Axis in to it on the Book
	 * details page, so it comes before Open Library, which gives the covers
	 * and answers for books without a sign-in; both are asked only while the
	 * Books module is on.  MusicBrainz gives the details of albums and the
	 * Cover Art Archive their covers, asked only while the Music module is
	 * on. */
	meta = axis_meta_new(pool, settings, data, error);
	if (meta == NULL || !axis_meta_add_provider(meta, axis_meta_tmdb_get_info(), error) ||
	    !axis_meta_add_provider(meta, axis_meta_tvdb_get_info(), error) ||
	    !axis_meta_add_provider(meta, axis_meta_hardcover_get_info(), error) ||
	    !axis_meta_add_provider(meta, axis_meta_openlibrary_get_info(), error) ||
	    !axis_meta_add_provider(meta, axis_meta_musicbrainz_get_info(), error))
		return 1;
	add_plugin_kinds(plugins, NULL, NULL, meta);
	meta_ui = axis_web_meta_new(meta);
	if (!axis_module_registry_register(registry, axis_web_meta_get_module(meta_ui), meta_ui, error))
		return 1;
	/* Downloads: the download clients Axis drives, the record of every
	 * release it sent them, and the job that follows them.  SABnzbd (Usenet),
	 * Deluge and qBittorrent (torrents) are the kinds built in so far; the
	 * pages say so when none is. */
	downloads = axis_downloads_new(pool, storage, settings);
	if (!axis_downloads_add_kind(downloads, axis_download_sabnzbd_kind(), error) ||
	    !axis_downloads_add_kind(downloads, axis_download_deluge_kind(), error) ||
	    !axis_downloads_add_kind(downloads, axis_download_qbittorrent_kind(), error) ||
	    !axis_downloads_add_kind(downloads, axis_download_slskd_kind(), error))
		return 1;
	add_plugin_kinds(plugins, downloads, NULL, NULL);
	downloads_ui = axis_web_downloads_new(downloads, storage, hub);
	if (!axis_module_registry_register(registry, axis_web_downloads_get_module(), downloads_ui, error))
		return 1;
	/* Imports: a completed download taken into the library, through the
	 * volume guard, by hardlink or verified copy; the first code that writes
	 * into a library (and nothing while storage.read_only is on). */
	import = axis_import_new(pool, settings, storage, downloads, probe);
	/* An import that placed files: the standing conversion runs look for
	 * them now, rather than at their next quarter of an hour. */
	axis_import_set_on_imported(import, on_imported, conversions);
	imports_ui = axis_web_imports_new(import, settings);
	/* An import's page plays its files through the same streaming. */
	axis_web_imports_set_preview(imports_ui, preview);
	/* A file's page: Delete this file (into the recycle folder, as a removed
	 * duplicate goes), and for a missing file a search for a replacement and
	 * its record removed now, by the library's own statement. */
	axis_web_imports_set_library(imports_ui, library);
	axis_web_probe_add_file_card(probe_ui, axis_web_imports_file_collect, axis_web_imports_file_render,
		axis_web_imports_file_free, imports_ui);
	/* The job's page of a deletion of a title's files says in words what was
	 * asked and what was done. */
	axis_web_jobs_add_describe(jobs_ui, AXIS_IMPORT_TITLE_FILES_KIND, axis_web_title_files_job_collect,
		axis_web_title_files_job_render, axis_web_title_files_job_free, import);
	if (!axis_module_registry_register(registry, axis_web_imports_get_module(), imports_ui, error))
		return 1;
	/* Indexers: where releases are found.  Usenet indexers (Newznab) and
	 * torrent feeds (Torznab) asked directly with the user's own keys, and
	 * Prowlarr as a source of many, and three public torrent sites with a JSON
	 * API of their own (YTS, EZTV, The Pirate Bay) that need no key, and other
	 * public sites through definitions: those Axis ships (LimeTorrents,
	 * TheRARBG, Torrents-CSV; written to the database when the
	 * module starts, with an administrator's overrides from the data
	 * directory's "definitions") and those an administrator installs; every
	 * enabled one is searched at once, and a release is fetched only from one
	 * that found it. */
	indexers = axis_indexers_new(pool, settings);
	if (!axis_indexers_add_kind(indexers, axis_indexer_newznab_kind(), error) ||
	    !axis_indexers_add_kind(indexers, axis_indexer_torznab_kind(), error) ||
	    !axis_indexers_add_kind(indexers, axis_indexer_yts_kind(), error) ||
	    !axis_indexers_add_kind(indexers, axis_indexer_eztv_kind(), error) ||
	    !axis_indexers_add_kind(indexers, axis_indexer_piratebay_kind(), error) ||
	    !axis_indexers_add_kind(indexers, axis_indexer_cardigann_kind(), error) ||
	    !axis_indexers_add_kind(indexers, axis_indexer_prowlarr_kind(), error))
		return 1;
	add_plugin_kinds(plugins, NULL, indexers, NULL);
	indexers_ui = axis_web_indexers_new(indexers);
	{
		g_autofree gchar *overrides = g_build_filename(axis_data_dir_get_path(data), "definitions", NULL);

		axis_web_indexers_set_definitions_dir(indexers_ui, overrides);
	}
	if (!axis_module_registry_register(registry, axis_web_indexers_get_module(), indexers_ui, error))
		return 1;
	/* Quality profiles: which releases of a title are acceptable and which is
	 * best, decided with reasons; the Quality page and its Try a name box.
	 * The modules that will use profiles register what refers to them with
	 * the store, so that a profile in use is not deleted. */
	quality = axis_quality_store_new(pool, settings);
	quality_ui = axis_web_quality_new(quality);
	axis_web_quality_set_compat(quality_ui, compat);
	if (!axis_module_registry_register(registry, axis_web_quality_get_module(), quality_ui, error))
		return 1;
	/* Films: the first media module.  It joins the layers above: a title
	 * from the metadata, releases from the indexers, read by the release
	 * parser and decided by the film's quality profile, the best sent to a
	 * download client once and followed until it has arrived. */
	/* Identification: the films and series already in the library matched
	 * to titles, with evidence and a review by a person.  It only reads the
	 * library; the films and the series (below) are its owners, linking what
	 * it identified. */
	identify = axis_identify_new(pool, settings, storage, meta);
	identify_ui = axis_web_identify_new(identify, quality);
	if (!axis_module_registry_register(registry, axis_web_identify_get_module(), identify_ui, error))
		return 1;
	movies = axis_movies_new(pool, settings, meta, indexers, downloads, storage, quality);
	axis_movies_set_compat(movies, compat);
	axis_movies_set_import(movies, import);
	axis_movies_set_identify(movies, identify);
	if (!axis_module_registry_register(registry, axis_movies_get_module(), movies, error))
		return 1;
	/* Series: the second media module, on the same acquisition layer as the
	 * films, with episodes imported file by file; the owner of what
	 * identification finds in the roots for TV. */
	tv = axis_tv_new(pool, settings, meta, indexers, downloads, storage, quality);
	axis_tv_set_compat(tv, compat);
	axis_tv_set_import(tv, import);
	axis_tv_set_identify(tv, identify);
	if (!axis_module_registry_register(registry, axis_tv_get_module(), tv, error))
		return 1;
	/* Books: the third media module, off until an administrator switches it
	 * on, on the same acquisition layer as the films.  It finds books,
	 * searches for them, downloads them, and its imports check each file from
	 * inside and file it in the book's library folder. */
	books = axis_books_new(pool, settings, meta, indexers, downloads, storage);
	axis_books_set_import(books, import);
	/* The owner of what identification finds in the Books folders that Axis
	 * keeps (stage 3). */
	axis_books_set_identify(books, identify);
	/* A book's Download is sent by the file preview's handler, under its
	 * cap, through the volume guard. */
	axis_books_set_preview(books, preview);
	if (!axis_module_registry_register(registry, axis_books_get_module(), books, error))
		return 1;
	/* Music: the fourth media module, after Books and off until an
	 * administrator switches it on.  It finds and keeps the albums a person
	 * wants, with their releases from MusicBrainz, and searches for them on
	 * the same acquisition layer as the films and the books; its imports
	 * check each download's audio files, match them to a release and file
	 * the songs an album lacks in its Music folder (stage 1c). */
	music = axis_music_new(pool, settings, meta, indexers, downloads, storage);
	axis_music_set_import(music, import);
	axis_music_set_probe(music, probe);
	axis_music_set_preview(music, preview);
	if (!axis_module_registry_register(registry, axis_music_get_module(), music, error))
		return 1;
	/* The Library's folders of a films or series root show the title each
	 * holds; the pages' work is awaited (axis_web_browser_stop()) before
	 * either goes. */
	axis_web_browser_set_folder_titles(browser_ui, AXIS_MEDIA_MOVIES, AXIS_IDENTIFY_MODULE_ID,
		axis_web_identify_folder_titles, identify);
	axis_web_browser_set_folder_titles(browser_ui, AXIS_MEDIA_TV, AXIS_TV_MODULE_ID, axis_tv_folder_titles, tv);
	/* Requests: a person who is not an administrator asks for a movie, for
	 * seasons of a series or for a book, and an administrator decides.  An
	 * approval adds the title through the three modules above, unchanged. */
	requests = axis_requests_new(pool, settings, meta, movies, tv, books, storage, quality);
	/* Albums added through the API (add_album) go where its Defaults say. */
	axis_requests_set_music(requests, music);
	/* Its page "Request portal" makes and revokes the portal's tokens. */
	axis_requests_set_portal(requests, portal_tokens, axis_config_get_portal_port(config));
	if (!axis_module_registry_register(registry, axis_requests_get_module(), requests, error))
		return 1;
	/* The API for agents and scripts: what a token may add in 24 hours. */
	if (!axis_module_registry_register(registry, axis_api_get_module(), NULL, error))
		return 1;
	/* Discover: TMDb's lists of movies and series, kept and refreshed by a
	 * job, and recommendations for what the modules above refer to; its cards
	 * show the films' and the series' own state or one-step add. */
	discover = axis_discover_new(pool, settings, meta);
	discover_ui = axis_web_discover_new(discover);
	if (!axis_module_registry_register(registry, axis_web_discover_get_module(), discover_ui, error))
		return 1;
	/* Bring over: a Radarr the household already runs, read through its own
	 * API with GET requests only, into a preview of what Axis would take
	 * over.  It writes nothing to the library. */
	arr = axis_arr_new(pool, meta);
	/* What a run adds its movies through: the movies module's own Add. */
	axis_arr_set_movies(arr, movies);
	axis_arr_set_tv(arr, tv);
	arr_ui = axis_web_arr_new(arr);
	if (!axis_module_registry_register(registry, axis_web_arr_get_module(), arr_ui, error))
		return 1;
	/* YouTube: one video at a time, fetched by yt-dlp (a separate program)
	 * through a built-in download client, into a YouTube library folder.
	 * Off until an administrator switches it on; what yt-dlp is given as
	 * its home, its settings folder (both kept empty) and its cache are in
	 * the data directory, made when first needed. */
	{
		g_autofree gchar *state = g_build_filename(axis_data_dir_get_path(data), "youtube", NULL);

		youtube = axis_youtube_new(pool, settings, storage, downloads, library, state, error);
		if (youtube == NULL)
			return 1;
	}
	/* An episode of a series may be given a YouTube video, which the
	 * series' import takes into its folder (youtube-episode). */
	axis_tv_set_youtube(tv, youtube);
	g_mutex_lock(&plugin_requests.lock);
	plugin_requests.movies = movies;
	plugin_requests.tv = tv;
	g_mutex_unlock(&plugin_requests.lock);
	youtube_ui = axis_web_youtube_new(youtube, storage);
	if (!axis_module_registry_register(registry, axis_web_youtube_get_module(), youtube_ui, error))
		return 1;
	/* Getting started: what is still needed before anything can be found
	 * and downloaded, on the dashboard until it is all there. */
	ready_ui = axis_web_ready_new(meta, indexers, downloads, storage);
	if (!axis_module_registry_register(registry, axis_web_ready_get_module(), ready_ui, error))
		return 1;
	/* The setup guide: a path through the pages above, step by step, each
	 * showing that page's own form and what its layer's check says. */
	{
		AxisWebSetupLayers layers;

		memset(&layers, 0, sizeof(layers));
		layers.settings = settings;
		layers.meta = meta;
		layers.indexers = indexers;
		layers.downloads = downloads;
		layers.storage = storage;
		layers.quality = quality;
		layers.compat = compat;
		layers.identify = identify;
		setup_ui = axis_web_setup_new(&layers);
		if (!axis_module_registry_register(registry, axis_web_setup_get_module(), setup_ui, error))
			return 1;
	}

	/* What administrators have set and switched, before anything uses it.
	 * Declarations are checked first: a duplicate key stops the daemon. */
	if (!axis_settings_add_modules(settings, registry, error) ||
	    !axis_settings_load(settings, pool, error) ||
	    !give_provider_keys(config, settings, error) ||
	    !give_on_this_server(config, settings, error) ||
	    !axis_module_state_load(registry, pool, error) ||
	    !axis_storage_load(storage, error))
		return 1;
	axis_web_settings_sync(web_settings);

	jobs = jobs_new(config, pool, registry, &job_registry, error);
	if (jobs == NULL)
		return 1;
	/* The pool was sized for job_queues before the database was asked
	 * anything; a module whose queue is not among them is this build's
	 * mistake. */
	{
		guint threads = 0;

		jobs_pool_need(config, &threads);
		if (axis_job_queue_get_total_concurrency(jobs) != threads) {
			g_set_error(error, AXIS_ERROR, AXIS_ERROR_MODULE,
				"the job queue has %u worker threads, but the pool was sized for %u: the modules' job queues "
				"are not those axisd lists (job_queues in axisd/main.c)",
				axis_job_queue_get_total_concurrency(jobs), threads);
			return 1;
		}
	}
	/* One daemon per database (axis-daemon-lock.h): the workers are named
	 * after this run, each claim and lease renewal needs the lock, and what
	 * earlier runs left running is taken back once whoever held the
	 * database before must have stopped. */
	axis_job_queue_set_instance(jobs, axis_daemon_lock_get_instance(daemon_lock));
	axis_job_queue_set_lease(jobs, AXIS_DAEMON_LOCK_JOB_LEASE_MS);
	axis_job_queue_set_lock(jobs, axis_daemon_lock_get_key(daemon_lock),
		axis_daemon_lock_get_backend_pid(daemon_lock), axis_daemon_lock_get_backend_start(daemon_lock));
	axis_job_queue_set_take_over(jobs, AXIS_DAEMON_LOCK_TAKE_OVER_MS);
	/* Conversion work (encodes, the checks' measurements, sample
	 * measurements) follows one hold, which is on from now until a person
	 * resumes it while convert.wait_after_start is on: nothing heavy starts
	 * by itself after a restart (design.md of verify-on-worker). */
	{
		const gchar *const *held = axis_conversion_held_kinds();
		guint i;

		for (i = 0; held[i] != NULL; i++) {
			if (!axis_job_registry_set_hold(job_registry, held[i], axis_conversions_get_hold(conversions), error))
				return 1;
		}
		listeners.jobs = jobs;
		axis_conversions_set_on_resume(conversions, on_conversions_resumed, &listeners);
		axis_conversions_hold_after_start(conversions);
	}
	/* Jobs are named in plain words, and only work counts as running. */
	axis_web_jobs_set_kinds(jobs_ui, job_registry);
	axis_web_workers_set_kinds(workers_ui, job_registry);
	axis_module_registry_add_listener(registry, on_module_switched, jobs);
	worker_api = axis_worker_api_new(pool, job_registry, worker_tokens, estimator);
	axis_worker_api_set_convert(worker_api, axis_web_conversions_worker_hooks(), conversions);
	axis_worker_api_set_disc(worker_api, axis_import_disc_worker_hooks(), import);
	listeners.workers_ui = workers_ui;
	listeners.worker_api = worker_api;
	axis_worker_api_set_registered(worker_api, on_worker_registered, &listeners);
	/* This server's own worker: loopback only, no DVD title, and a worker of
	 * a person preferred. */
	axis_worker_api_set_built_in(worker_api, built_in_id);
	/* Its claims and expiries need the daemon's lock, as the queue's do. */
	axis_worker_api_set_fence(worker_api, jobs);
	{
		AxisWorkerApiTiming timing;

		memset(&timing, 0, sizeof(timing));
		timing.lease_ms = axis_config_get_worker_lease(config) * 1000;
		axis_worker_api_set_timing(worker_api, &timing);
	}

	/* Accounts and sessions are loaded before anything is served.  The
	 * auth's threads hold a pooled connection only while they use it,
	 * one at a time, so they wait for (never deadlock on) connections
	 * the job queue's threads hold. */
	/* With no account yet, the first administrator from the configuration
	 * (if one is given) is created here instead of a setup token; its
	 * password is wiped from memory straight after. */
	auth = axis_web_auth_new_with_admin(pool, axis_config_get_trusted_proxies(config),
		axis_config_get_secure_cookies(config), axis_config_get_admin_username(config),
		axis_config_get_admin_password(config), error);
	axis_config_forget_admin_password(config);
	if (auth == NULL)
		return 1;
	axis_web_auth_set_worker_tokens(auth, worker_tokens);
	/* The portal's addresses (server.portal_peers): the portal listener
	 * answers them alone, and no login to Axis itself is taken from one of
	 * them, whether a portal listener is on or not. */
	if (!axis_web_auth_set_portal_peers(auth, axis_config_get_portal_peers(config), &local)) {
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_CONFIG, "server.portal_peers: %s", local->message);
		return 1;
	}
	{
		g_autofree gchar *peer = NULL;
		g_autofree gchar *proxy = NULL;

		if (axis_config_get_portal_peers(config)[0] != '\0')
			g_message("portal's addresses: %s (the portal API answers these alone, and nobody logs in to Axis itself "
				"from them)", axis_config_get_portal_peers(config));
		/* An address that is both: a login that arrives from it is refused
		 * as the portal's is, whoever it forwards for, so a reverse proxy at
		 * such an address lets no administrator in.  (A proxy listed by name
		 * is compared once its name has resolved: the notice under "Worth a
		 * look" then says the same.) */
		if (axis_web_auth_portal_peers_overlap(auth, &peer, &proxy))
			g_warning("server.portal_peers (AXIS_PORTAL_PEERS) and server.trusted_proxies (AXIS_TRUSTED_PROXIES) "
				"share an address: %s is among the portal's addresses and %s among the trusted proxies. A login to Axis "
				"that arrives from an address in both is refused, whoever it is forwarded for: if the reverse proxy you "
				"reach Axis through is at such an address, nobody can log in through it. List only the proxy's own "
				"addresses in trusted_proxies and only the portal's own in portal_peers, so that the two do not meet",
				peer, proxy);
	}
	/* A browser that logged in stays remembered across restarts (its own
	 * count of failed logins); without the key file, until this one stops. */
	if (!axis_web_auth_load_device_key(auth, axis_data_dir_get_fd(data), &local)) {
		g_warning("remembered browsers are forgotten when the daemon stops: the device key in %s cannot be "
			"kept: %s", axis_data_dir_get_path(data), local->message);
		g_clear_error(&local);
	}

	/* The portal API (add-request-portal): a listener of its own, only when
	 * a port is configured for it (none by default), with a router that holds
	 * its eleven operations and nothing else.  Like the main listener it
	 * answers 503 until the daemon serves, and while it has lost its database
	 * lock.  The main listener answers none of it (web/axis-web-auth.c). */
	if (axis_config_get_portal_port(config) != 0) {
		guint16 portal_port = axis_config_get_portal_port(config);

		if (portal_port == axis_config_get_port(config)) {
			g_set_error(error, AXIS_ERROR, AXIS_ERROR_LISTEN, "the portal listener (server.portal_listen_port, "
				"AXIS_PORTAL_LISTEN_PORT) needs a port of its own: %u is the main listener's", (guint)portal_port);
			return 1;
		}
		portal_api = axis_portal_api_new(pool, auth, portal_tokens, requests, meta, discover);
		axis_portal_api_set_serving(portal_api, portal_serving, gate);
		portal_server = htmx_server_new();
		axis_portal_api_install(portal_api, portal_server, axis_config_get_max_connections(config));
		/* Every request of the portal API in api.log, naming the portal by
		 * its token's number. */
		{
			AxisAccessLogOptions options;

			memset(&options, 0, sizeof(options));
			options.stream = AXIS_LOG_STREAM_API;
			axis_access_log_install(portal_server, &options);
		}
		/* On an address of its own when one is set (server.portal_listen_host),
		 * so that the portal's network alone reaches it. */
		if (!htmx_server_listen_on(portal_server, axis_config_get_portal_host(config), portal_port, &local) ||
		    !htmx_server_start(portal_server, &local)) {
			g_set_error(error, AXIS_ERROR, AXIS_ERROR_LISTEN, "cannot listen on %s:%u for the portal API: %s",
				axis_config_get_portal_host(config), (guint)portal_port, local->message);
			return 1;
		}
		g_message("portal API: listening on %s:%u (the portal API and nothing else)",
			axis_config_get_portal_host(config), (guint)portal_port);
		if (axis_config_get_portal_peers(config)[0] == '\0')
			g_warning("portal API: the portal's addresses are not set, so the portal API answers 503 to everyone. Set "
				"portal_peers in the [server] section of the configuration file, or AXIS_PORTAL_PEERS in the "
				"environment, to the address the portal connects from (and every other address the portal has), and "
				"restart Axis");
	}

	/* The API for agents and scripts (add-automation-api): a listener of its
	 * own, only when a port is configured for it (none by default), with a
	 * router that holds the operations of its table and nothing else.  It
	 * answers 503 until the daemon serves.  The main listener answers none
	 * of it (web/axis-web-auth.c). */
	if (axis_config_get_api_port(config) != 0) {
		guint16 api_port = axis_config_get_api_port(config);
		AxisApiEngine engine;

		if (api_port == axis_config_get_port(config) || api_port == axis_config_get_portal_port(config)) {
			g_set_error(error, AXIS_ERROR, AXIS_ERROR_LISTEN, "the API listener (server.api_listen_port, "
				"AXIS_API_LISTEN_PORT) needs a port of its own: %u is the %s listener's", (guint)api_port,
				api_port == axis_config_get_port(config) ? "main" : "portal");
			return 1;
		}
		memset(&engine, 0, sizeof(engine));
		engine.pool = pool;
		engine.tokens = api_tokens;
		engine.auth = auth;
		engine.conversions = conversions;
		engine.runs = axis_web_conversions_get_runs(conversions_ui);
		engine.compat = compat;
		engine.settings = settings;
		engine.requests = requests;
		engine.meta = meta;
		engine.music = music;
		api = axis_api_new(&engine);
		axis_api_set_serving(api, api_serving, gate);
		api_server = htmx_server_new();
		axis_api_install(api, api_server, axis_config_get_max_connections(config));
		if (!htmx_server_listen_on(api_server, axis_config_get_api_host(config), api_port, &local) ||
		    !htmx_server_start(api_server, &local)) {
			g_set_error(error, AXIS_ERROR, AXIS_ERROR_LISTEN, "cannot listen on %s:%u for the API: %s",
				axis_config_get_api_host(config), (guint)api_port, local->message);
			return 1;
		}
		g_message("API: listening on %s:%u (the API for agents and scripts and nothing else; reach it from the home "
			"network or a VPN only)", axis_config_get_api_host(config), (guint)api_port);
	}

	/* The probes share each database question among the requests that
	 * arrive while it is asked (axis-web-health.h). */
	{
		AxisWebHealthHooks hooks;

		memset(&probes, 0, sizeof(probes));
		probes.pool = pool;
		probes.daemon_lock = daemon_lock;
		probes.schema = schema;
		memset(&hooks, 0, sizeof(hooks));
		hooks.ping = probe_ping;
		hooks.current = probe_current;
		hooks.held = probe_held;
		hooks.blocked = probe_blocked;
		hooks.data = &probes;
		hooks.metrics = metrics;
		health = axis_web_health_new(&hooks);
	}
	/* The shell: security headers, error pages, assets, login, the
	 * dashboard at "/" and every module's pages.  The probes go through it
	 * too, so a wrong method gets a 405 and its response the security
	 * headers; they are among the few routes that need no session.
	 * /healthz (the database answers) is what `axisd --healthcheck` and the
	 * compose example ask; /livez (the process serves) and /readyz (the
	 * database answers and is at this build's schema) are for Kubernetes. */
	web = axis_web_new(server, registry, auth);
	axis_web_health_register(health, web);
	/* What the schema check at start found, for an administrator: a page,
	 * and a notice while there is something to say. */
	axis_web_schema_register(web, schema, g_get_real_time() / G_USEC_PER_SEC);
	/* The Database page under System: health, server, pool, the longest
	 * open transaction, read when it is opened. */
	database_ui = axis_web_database_register(web, pool, schema);
	/* API access under System: the API's tokens and its listener. */
	api_access_ui = axis_web_api_access_register(web, pool, api_tokens, axis_config_get_api_host(config),
		axis_config_get_api_port(config));
	/* /metrics, only when a metrics token is configured. */
	axis_web_metrics_register(metrics, web, pool);
	axis_web_hub_install(hub, web, auth);
	/* The third class of route: a worker's token, never a session. */
	axis_worker_api_register_routes(worker_api, web);

	if (!axis_module_registry_start_all(registry, error)) {
		htmx_server_stop(server);
		if (portal_server != NULL)
			htmx_server_stop(portal_server);
		if (api_server != NULL)
			htmx_server_stop(api_server);
		axis_web_health_free(health);
		return 1;
	}

	/* After the modules, whose state the handlers may need. */
	if (!axis_job_queue_start(jobs, error)) {
		axis_module_registry_stop_all(registry);
		htmx_server_stop(server);
		if (portal_server != NULL)
			htmx_server_stop(portal_server);
		if (api_server != NULL)
			htmx_server_stop(api_server);
		axis_web_health_drain(health);
		axis_web_auth_stop(auth);
		while (g_main_context_iteration(NULL, FALSE))
			;
		axis_web_health_free(health);
		return 1;
	}

	/* What a run that was killed during a YouTube download left (a video
	 * recorded as downloading, the folder yt-dlp worked in) is put right,
	 * now that the queue has taken that run's jobs back. */
	axis_web_youtube_recover(youtube_ui);

	/* Leases of remote workers that fell silent are handed back. */
	axis_worker_api_start(worker_api);

	/* This server's own worker (built-in-worker): axis-worker beside axisd,
	 * over loopback, on this server's disks; started below once requests are
	 * let through, when its settings say so. */
	{
		AxisWorkerBuiltInOptions options;
		g_autofree gchar *url = NULL;
		g_autofree gchar *url_problem = NULL;

		url = axis_worker_builtin_url(axis_config_get_host(config), axis_config_get_port(config), &url_problem);
		memset(&options, 0, sizeof(options));
		options.url = url;
		options.url_problem = url_problem;
		options.data_dir = axis_data_dir_get_path(data);
		options.log_level = axis_config_get_log_level(config);
		built_in = axis_worker_builtin_new(&options, worker_tokens, built_in_id, built_in_name, settings, storage);
		/* Not while conversion work is held since the start, not even to
		 * measure its encoders; a restart for a new disk or setting waits
		 * until it holds no job. */
		axis_worker_builtin_set_conversions(built_in, conversions);
		axis_worker_builtin_set_api(built_in, worker_api);
		listeners.built_in = built_in;
		axis_web_workers_set_built_in(workers_ui, built_in);
		axis_conversions_set_this_server(conversions, axis_worker_builtin_why_not, built_in);
	}

	/* Job events reach the pages, and cancel and retry reach the queue.
	 * Without it the pages still show jobs; they just do not move. */
	if (!axis_web_jobs_attach(jobs_ui, jobs, &local))
		g_warning("the Jobs pages will not update live: %s", local->message);
	g_clear_error(&local);

	/* What needs a person (the bell in the header, the page "Needs
	 * attention") is read from here on, in the background: a timer on the
	 * main loop and a worker thread, no job kind and no queue.
	 * axis_web_stop() ends it before any module is stopped. */
	axis_web_attention_start(web, pool);
	/* And told to the plugins (attention.raised, attention.ended) while
	 * plugins are on, whether this start loads any or not (--no-plugins, a
	 * fault guard that cannot be set up): then none listens, and what was
	 * told is recorded all the same.  A start with plugins off that made a
	 * manager only to hold what a plugin guards tells nothing. */
	if (plugins != NULL && axis_config_get_plugins_enabled(config))
		axis_web_attention_set_telling(web, TRUE);
	/* The dashboard's figures likewise: read in the background from here on,
	 * and a page view draws what was last read. */
	axis_web_dashboard_start(web);
	if (plugins != NULL)
		axis_plugin_manager_start(plugins);
#if defined(AXIS_DEBUG)
	debug_start_pause();
#endif

	/* From here a signal ends the main loop.  One that came while the
	 * modules started was kept (stop_watch): the daemon then stops before
	 * it opens the gate, the same way as it stops from serving. */
	if (!stop_watch_set(on_signal, loop)) {
		/* Everything is in place: the gate lets requests through from
		 * here, bodies too, and the lock is watched (its watcher may close
		 * the gate again). */
		serving.limits = axis_web_limits_get(server);
		axis_web_limits_set_bodies(serving.limits, TRUE);
		g_atomic_int_set(&gate->phase, START_SERVING);
		serving.daemon_lock = daemon_lock;
		serving.jobs = jobs;
		serving.plugins = plugins;
		serving.web = plugins != NULL && axis_config_get_plugins_enabled(config) ? web : NULL;
		serving.worker_api = worker_api;
		serving.gate = gate;
		serving.loop = loop;
		axis_daemon_lock_watch(daemon_lock, &lock_hooks, &serving);
		g_message("listening on %s:%u",
			axis_config_get_host(config), (guint)axis_config_get_port(config));
		axis_worker_builtin_start(built_in);
		g_main_loop_run(loop);
	}
	/* (A signal's source that fired is gone by now: the plugins' last calls
	 * are checked against the handlers as they are.) */
	signals_settled();

	/* Stopping.  The gate lets only the worker API through (this server's
	 * own worker's give-back), the job queue starts nothing more and tells
	 * its jobs to stop, its grace period running from now; then this
	 * server's own worker stops, while the worker API still answers: it gives
	 * its job back and exits, within its stop's wait (10 s, then SIGKILL and
	 * at most 5 s), which the job queue's grace covers.  So the whole stop
	 * takes about the grace period, as before there was a worker here. */
	g_atomic_int_set(&gate->phase, START_STOPPING);
	axis_job_queue_stop_begin(jobs, axis_config_get_jobs_grace_period(config) * 1000);
	axis_worker_builtin_stop(built_in);

	/* Stop taking requests first.  A health check still running holds the
	 * pool: wait for it, then deliver what the finished ones left on the
	 * loop so nothing is leaked.  The lock's watcher stops next (one that
	 * lost the lock first sees its handlers stop, or ends the process);
	 * the lock itself stays held until the job queue has stopped.  Then
	 * the job queue, which gives running jobs their grace period, then the
	 * modules their handlers belong to (the registry stops them in reverse
	 * registration order). */
	htmx_server_stop(server);
	if (portal_server != NULL)
		htmx_server_stop(portal_server);
	if (api_server != NULL)
		htmx_server_stop(api_server);
	axis_daemon_lock_stop_watching(daemon_lock);
	axis_web_health_drain(health);
	axis_web_metrics_drain(metrics);
	/* A dashboard being built reads through the modules' parts. */
	axis_web_stop(web);
	/* No page asks for a resume any more (@listeners is this function's). */
	axis_conversions_set_on_resume(conversions, NULL, NULL);
	while (g_main_context_iteration(NULL, FALSE))
		;
	/* Worker requests in flight are answered; leases are left to the
	 * database (a worker still running is adopted after a restart). */
	axis_worker_api_stop(worker_api);
	axis_worker_api_set_registered(worker_api, NULL, NULL);
	axis_web_workers_stop(workers_ui);
	axis_web_workers_set_built_in(workers_ui, NULL);
	/* Portal operations in flight are answered; a login among them ends with
	 * the password work below, so this comes first. */
	if (portal_api != NULL)
		axis_portal_api_stop(portal_api);
	/* API calls in flight are answered while the pool and the engine are
	 * there; then no account change reaches the tokens any more. */
	if (api != NULL)
		axis_api_stop(api);
	axis_user_store_set_revoke_func(NULL, NULL);
	/* Password work in flight is answered (or skipped), and the session
	 * changes still queued are written, while the pool is certainly
	 * there. */
	axis_web_auth_stop(auth);
	axis_web_database_stop(database_ui);
	axis_web_api_access_stop(api_access_ui);
	axis_web_settings_stop(web_settings);
	axis_web_jobs_stop(jobs_ui);
	/* Files being played are cut off; their openings are bounded by the
	 * storage deadlines. */
	axis_web_preview_stop(preview);
	/* Storage work in flight is bounded by the storage deadlines. */
	axis_web_storage_stop(storage_ui);
	axis_web_library_stop(library_ui);
	axis_web_probe_stop(probe_ui);
	axis_web_browser_stop(browser_ui);
	axis_web_analysis_stop(analysis_ui);
	axis_web_savings_stop(savings_ui);
	axis_web_compat_stop(compat_ui);
	axis_web_profiles_stop(profiles_ui);
	axis_web_conversions_stop(conversions_ui);
	axis_web_meta_stop(meta_ui);
	axis_web_downloads_stop(downloads_ui);
	axis_web_imports_stop(imports_ui);
	axis_web_indexers_stop(indexers_ui);
	axis_web_quality_stop(quality_ui);
	axis_web_identify_stop(identify_ui);
	axis_web_setup_stop(setup_ui);
	axis_web_discover_stop(discover_ui);
	axis_web_arr_stop(arr_ui);
	/* A look at a YouTube video in flight, and a download that runs, are
	 * cancelled (yt-dlp is killed); the download's video says that Axis
	 * stopped. */
	axis_web_youtube_stop(youtube_ui);
	plugins_busy = !axis_web_plugins_stop(plugins_ui);
	/* A request to a Radarr in flight is cancelled. */
	axis_arr_stop(arr);
	/* A decision in flight is awaited: it ends with the database's answer. */
	axis_requests_stop(requests);
	axis_movies_stop(movies);
	axis_tv_stop(tv);
	axis_books_stop(books);
	axis_music_stop(music);
	/* What is left of the grace period that began when the daemon began to
	 * stop (axis_job_queue_stop_begin() above). */
	*pool_in_use = !axis_job_queue_stop(jobs, axis_config_get_jobs_grace_period(config) * 1000);
	/* Nothing asks plugins any more.  A call that was abandoned may still use
	 * the pool; what it could ask for is taken away from it. */
	axis_plugin_requests_end(&plugin_requests);
	{
		AxisPluginManager *ended = plugins;	/* never freed */
		guint running = 0;

		g_clear_pointer(&plugins, axis_plugin_manager_stop);
		*pool_in_use = *pool_in_use || (ended != NULL && axis_plugin_manager_is_busy(ended));

		(void)axis_plugin_thread_get_lost(&running);
		*pool_in_use = *pool_in_use || plugins_busy || running > 0;
	}
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_stop_all(registry);
	axis_storage_stop(storage);
	/* What is being fetched is cancelled; its threads are awaited (their
	 * requests have a deadline). */
	axis_meta_stop(meta);
	/* Requests to download clients in flight are cancelled. */
	axis_downloads_stop(downloads);
	/* Requests to indexer sources in flight are cancelled. */
	axis_indexers_stop(indexers);
	if (*pool_in_use) {
		/* A deletion of old history still running uses this. */
		history_left_open = g_steal_pointer(&history);
		/* A conversion's check or placement still running uses these. */
		conversions_ui_left_open = g_steal_pointer(&conversions_ui);
		conversions_left_open = g_steal_pointer(&conversions);
		identify_ui_left_open = g_steal_pointer(&identify_ui);
		identify_left_open = g_steal_pointer(&identify);
		/* A refresh of the Discover lists still running uses these. */
		discover_ui_left_open = g_steal_pointer(&discover_ui);
		discover_left_open = g_steal_pointer(&discover);
		/* A reading of a Radarr still running uses these. */
		arr_ui_left_open = g_steal_pointer(&arr_ui);
		arr_left_open = g_steal_pointer(&arr);
		/* A YouTube fetch still running uses these. */
		youtube_ui_left_open = g_steal_pointer(&youtube_ui);
		youtube_left_open = g_steal_pointer(&youtube);
		movies_left_open = g_steal_pointer(&movies);
		tv_left_open = g_steal_pointer(&tv);
		books_left_open = g_steal_pointer(&books);
		music_left_open = g_steal_pointer(&music);
		imports_ui_left_open = g_steal_pointer(&imports_ui);
		import_left_open = g_steal_pointer(&import);
		quality_ui_left_open = g_steal_pointer(&quality_ui);
		quality_left_open = g_steal_pointer(&quality);
		indexers_ui_left_open = g_steal_pointer(&indexers_ui);
		indexers_left_open = g_steal_pointer(&indexers);
		downloads_ui_left_open = g_steal_pointer(&downloads_ui);
		downloads_left_open = g_steal_pointer(&downloads);
		meta_ui_left_open = g_steal_pointer(&meta_ui);
		meta_left_open = g_steal_pointer(&meta);
		/* A storage check, a scan, a probe, a refresh or a measurement still
		 * running uses these. */
		profiles_ui_left_open = g_steal_pointer(&profiles_ui);
		workers_ui_left_open = g_steal_pointer(&workers_ui);
		compat_ui_left_open = g_steal_pointer(&compat_ui);
		compat_left_open = g_steal_pointer(&compat);
		savings_ui_left_open = g_steal_pointer(&savings_ui);
		estimator_left_open = g_steal_pointer(&estimator);
		analysis_ui_left_open = g_steal_pointer(&analysis_ui);
		analysis_left_open = g_steal_pointer(&analysis);
		probe_ui_left_open = g_steal_pointer(&probe_ui);
		probe_left_open = g_steal_pointer(&probe);
		library_ui_left_open = g_steal_pointer(&library_ui);
		library_left_open = g_steal_pointer(&library);
		storage_ui_left_open = g_steal_pointer(&storage_ui);
		storage_left_open = g_steal_pointer(&storage);
	}
	axis_web_health_free(health);
	/* A conversion's thread still running may ask it why it waits. */
	if (*pool_in_use) {
		built_in_left_open = built_in;
	} else {
		axis_conversions_set_this_server(conversions, NULL, NULL);
		axis_worker_builtin_free(built_in);
	}
	built_in = NULL;

	/* (@loop goes with this function.) */
	stop_watch_end();
	/* What the lock's watcher left on the loop refers to @serving. */
	while (g_main_context_iteration(NULL, FALSE))
		;

	if (serving.taken) {
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_DATABASE_IN_USE,
			"stopped: another session took the database lock while this daemon had lost it (%s); start "
			"this daemon again to wait for that one", axis_daemon_lock_get_taken_by(daemon_lock) != NULL ?
			axis_daemon_lock_get_taken_by(daemon_lock) : "unknown");
		return 1;
	}
	return 0;
}

/*
 * Listen (behind the start-up gate), wait for the database and migrate it,
 * then serve; the server and the pool outlive everything that uses them.
 */
static int
run(
	AxisConfig  *config,
	AxisDataDir *data,
	GError     **error
){
	g_autoptr(HtmxServer) server = htmx_server_new();
	g_autoptr(AxisDbPool) pool = NULL;
	g_autoptr(AxisWebMetrics) metrics = NULL;	/* before @server goes */
	g_autoptr(GError) local = NULL;
	g_autoptr(AxisDbSchemaReport) schema = NULL;	/* after serve(), whose pages read it */
	AxisDaemonLock *daemon_lock = NULL;
	StartGate gate;
	gboolean pool_in_use = FALSE;
	gboolean stopped = FALSE;
	int status;

	/* The gate is the outermost middleware: everything else the shell
	 * installs later runs inside it.  Then the request timing for the
	 * metrics, when they are on, so that it sees every answer the shell
	 * and the login checks give. */
	g_atomic_int_set(&gate.phase, START_WAITING);
	htmx_server_use(server, start_gate, &gate, NULL);
	metrics = axis_web_metrics_new(axis_config_get_metrics_token(config));
	axis_web_metrics_install_timing(metrics, server);
	/* What a request and a client may cost holds from the first
	 * connection, whatever the daemon is waiting for; no body is taken
	 * until it serves (axis-web-limits.h). */
	{
		AxisWebLimitsOptions options;
		AxisWebLimits *limits;

		memset(&options, 0, sizeof(options));
		options.head_timeout_ms = axis_config_get_head_timeout(config) * 1000;
		options.body_timeout_ms = axis_config_get_body_timeout(config) * 1000;
		options.idle_timeout_ms = axis_config_get_idle_timeout(config) * 1000;
		options.max_connections = axis_config_get_max_connections(config);
		options.max_per_address = axis_config_get_max_connections_per_address(config);
		options.trusted_proxies = axis_config_get_trusted_proxies(config);
		limits = axis_web_limits_install(server, &options);
		axis_web_limits_set_bodies(limits, FALSE);
		axis_web_limits_set_refusal(limits, gate_refusal_words, &gate);
	}
	/* A line for every request in access.log, and for the worker API's in
	 * api.log (web/axis-access-log.h). */
	{
		AxisAccessLogOptions options;

		memset(&options, 0, sizeof(options));
		options.stream = AXIS_LOG_STREAM_ACCESS;
		options.api_prefix = AXIS_WORKER_API_PREFIX;
		options.secret_prefixes = axis_web_auth_secret_path_prefixes();
		options.routine = axis_config_get_log_access_routine(config) ? NULL : axis_web_auth_is_routine_request;
		axis_access_log_install(server, &options);
	}
	if (!htmx_server_listen_on(server, axis_config_get_host(config),
	                           axis_config_get_port(config), &local)) {
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_LISTEN,
			"cannot listen on %s:%u: %s",
			axis_config_get_host(config), (guint)axis_config_get_port(config),
			local->message);
		return 1;
	}
	if (!htmx_server_start(server, &local)) {
		g_set_error(error, AXIS_ERROR, AXIS_ERROR_LISTEN,
			"cannot start server on %s:%u: %s",
			axis_config_get_host(config), (guint)axis_config_get_port(config),
			local->message);
		return 1;
	}
	g_message("starting: until the database is ready, %s:%u answers only /livez (alive), "
		"/readyz and /healthz (not ready)",
		axis_config_get_host(config), (guint)axis_config_get_port(config));

	pool = wait_for_database(config, &gate, &daemon_lock, &schema, &stopped, error);
	if (pool == NULL) {
		htmx_server_stop(server);
		return stopped ? 0 : 1;
	}

	status = serve(config, pool, daemon_lock, schema, data, server, &gate, metrics, &pool_in_use, error);
	/* Whatever serve() left: stopped already on its way out. */
	if (status != 0)
		htmx_server_stop(server);

	/* Job threads still running may use it until the process exits, so it
	 * is deliberately not freed; nor is the lock, which the end of the
	 * process releases, so that no daemon takes over beside them.
	 * Otherwise the lock goes (first: it uses the pool's settings). */
	if (pool_in_use) {
		g_warning("exiting with job threads still running; the database pool and lock are left open");
		lock_left_open = daemon_lock;
		pool_left_open = g_steal_pointer(&pool);
	} else {
		axis_daemon_lock_free(daemon_lock);
	}

	return status;
}

/*
 * The address a health check connects to for a daemon listening on @host:
 * the wildcard addresses mean "every interface", so the loopback one does.
 */
static const gchar *
healthcheck_host(const gchar *host)
{
	if (strcmp(host, "0.0.0.0") == 0)
		return "127.0.0.1";
	if (strcmp(host, "::") == 0)
		return "::1";

	return host;
}

/*
 * --healthcheck: asks the daemon the configuration describes for /healthz
 * and reports the answer as the exit status (0 only for a 200).  It opens
 * no database connection and starts no job; the daemon it asks does the
 * database ping.  Gives up after HEALTHCHECK_TIMEOUT_SECONDS, whatever
 * the network does.
 */
static int
healthcheck(AxisConfig *config)
{
	g_autoptr(SoupSession) session = NULL;
	g_autoptr(SoupMessage) message = NULL;
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GUri) uri = NULL;
	guint status;

	/* Backstop: SIGALRM ends the process, with a non-zero status. */
	alarm(HEALTHCHECK_TIMEOUT_SECONDS + 1);

	uri = g_uri_build(G_URI_FLAGS_NONE, "http", NULL,
		healthcheck_host(axis_config_get_host(config)),
		(gint)axis_config_get_port(config), "/healthz", NULL, NULL);
	message = soup_message_new_from_uri(SOUP_METHOD_GET, uri);
	/* No proxy: this asks the daemon on this machine. */
	session = soup_session_new_with_options("timeout", HEALTHCHECK_TIMEOUT_SECONDS,
		"proxy-resolver", (GProxyResolver *)NULL, NULL);

	body = soup_session_send_and_read(session, message, NULL, &error);
	if (body == NULL) {
		g_printerr("axisd: health check failed: %s\n", error->message);
		return 1;
	}

	status = soup_message_get_status(message);
	if (status != SOUP_STATUS_OK) {
		g_printerr("axisd: health check failed: the daemon answered %u\n", status);
		return 1;
	}

	return 0;
}

/*
 * The details providers' keys, and TheTVDB's PIN, that the environment, a
 * file it names or the configuration file gives (AXIS_TMDB_KEY_FILE,
 * AXIS_TVDB_KEY, AXIS_TVDB_PIN_FILE, ...): they win over a value stored on
 * the Settings page, which then cannot change them
 * (tvdb-keys-and-default-source).  A value the provider's own rule refuses
 * stops the start, naming where it came from and never what it is.  The
 * configuration's copies are wiped once given.
 */
static gboolean
give_provider_keys(
	AxisConfig    *config,
	AxisSettings  *settings,
	GError       **error
){
	static const struct
	{
		const gchar *provider;
		const gchar *setting;
		const gchar *label;
	} keys[] = {
		{ "tmdb", AXIS_META_TMDB_SETTING_KEY, "TMDb's key" },
		{ "tvdb", AXIS_META_TVDB_SETTING_KEY, "TheTVDB's key" },
		{ "tvdb-pin", AXIS_META_TVDB_SETTING_PIN, "TheTVDB's PIN" },
		/* Send to Kindle's mail password (add-books-module, section 6c). */
		{ "books-smtp", "books.smtp_password", "The mail password" }
	};
	gboolean ok = TRUE;
	guint i;

	for (i = 0; ok && i < G_N_ELEMENTS(keys); i++) {
		const gchar *origin = NULL;
		const gchar *key = axis_config_get_provider_key(config, keys[i].provider, &origin);

		if (key == NULL)
			continue;
		ok = axis_settings_give(settings, keys[i].setting, key, origin, error);
		if (ok)
			g_message("%s is given by %s; one stored in Settings is not used", keys[i].label, origin);
	}
	axis_config_forget_provider_keys(config);
	return ok;
}

/*
 * --check-database: the read-only check of axis-database-check.h, against
 * the database the configuration names, while a daemon serves or not.  It
 * takes no lock, migrates nothing, listens on nothing and writes nothing;
 * the report goes to standard output, the log to standard error.  Exit
 * status 0: nothing found; 1: findings; 2: it could not check, or not all.
 */
static int
check_database(
	AxisConfig  *config,
	const gchar *config_path,
	gchar      **envp
){
	g_autoptr(AxisDatabaseCheckReport) report = NULL;
	g_autoptr(AxisDbPool) pool = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;

	/* The details providers' keys are not used here: a key file it cannot
	 * read, or a key that is not good, does not stop the check. */
	axis_config_ignore_provider_secrets(config);
	if ((config_path != NULL && !axis_config_load_file(config, config_path, &error)) ||
	    !axis_config_apply_environment(config, envp, &error) ||
	    !axis_config_check_required(config, &error)) {
		g_printerr("axisd: %s\n", error->message);
		return AXIS_DATABASE_CHECK_NOT_CHECKED;
	}
	axis_log_init(axis_config_get_log_level(config));
	axis_log_set_format(axis_config_get_log_format(config));

	/* Two connections: one for the reading, one for a pool that replaces a
	 * connection lost on the way. */
	if (axis_db_url_check(axis_config_get_database_url(config), &error))
		pool = axis_db_pool_new_full(axis_config_get_database_url(config), 2,
			axis_config_get_database_statement_timeout(config) * 1000,
			axis_config_get_database_lock_timeout(config) * 1000, &error);
	if (pool == NULL)
		report = axis_database_check_report_not_run(error->message);
	else
		report = axis_database_check_run(pool, NULL);
	text = axis_database_check_report_text(report);
	g_print("%s", text);
	return axis_database_check_report_status(report);
}

/*
 * The log files (core/axis-log-files.h): opened once the data directory is
 * there.  A folder that cannot be written is said once, and on the page Log
 * files and at Needs attention; the daemon goes on without the files, and
 * its log still goes to standard error.
 */
static void
open_log_files(AxisConfig *config)
{
	g_autofree gchar *dir = axis_config_dup_log_dir(config);
	g_autoptr(GError) error = NULL;
	AxisLogFilesOptions options;
	AxisLogFiles *files;

	if (!axis_config_get_log_files(config)) {
		axis_log_files_set_off(NULL, NULL);
		g_info("log files: off (log.files); the log goes to standard error only");
		return;
	}
	axis_log_files_options_init(&options);
	options.dir = dir;
	options.max_bytes = axis_config_get_log_max_size(config);
	options.keep = axis_config_get_log_keep(config);
	options.keep_audit = axis_config_get_log_keep_audit(config);
	options.max_total = axis_config_get_log_max_total(config);
	files = axis_log_files_open(&options, &error);
	if (files == NULL) {
		axis_log_files_keep_early(FALSE);
		axis_log_files_set_off(dir, error->message);
		g_warning("log files: Axis writes no log files: %s. It goes on without them; its log still goes to "
			"standard error. Make the folder writable by Axis's user, or set log.dir (AXIS_LOG_DIR), and restart",
			error->message);
		return;
	}
	axis_log_files_install(files);
	g_message("log files: in %s (axis.log, access.log, api.log, audit.log; each rotated at %" G_GUINT64_FORMAT
		" bytes, %u kept, %u for audit.log, %" G_GUINT64_FORMAT " bytes in all at most)", dir, options.max_bytes,
		options.keep, options.keep_audit, options.max_total);
}

int
main(int argc, char **argv)
{
	g_autoptr(GOptionContext) context = g_option_context_new(NULL);
	g_autoptr(AxisConfig) config = axis_config_new();
	g_autoptr(AxisDataDir) data = NULL;
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) envp = NULL;
	g_autofree gchar *config_path = NULL;
	g_autofree gchar *check_plugin = NULL;
	g_autofree gchar *description = NULL;
	gboolean show_version = FALSE;
	gboolean check_health = FALSE;
	g_autofree gchar *check_definition = NULL;
	g_autofree gchar *check_page = NULL;
	g_autofree gchar *check_release_page = NULL;
	g_autofree gchar *check_words = NULL;
	g_autofree gchar *check_address = NULL;
	g_autofree gchar *check_save = NULL;
	gboolean check_excerpts = FALSE;
	gboolean check_db = FALSE;
	int status;
	GOptionEntry entries[] = {
		{ "config", 'c', 0, G_OPTION_ARG_FILENAME, &config_path,
		  "Read settings from FILE", "FILE" },
		{ "version", 0, 0, G_OPTION_ARG_NONE, &show_version,
		  "Print the version and exit", NULL },
		{ "healthcheck", 0, 0, G_OPTION_ARG_NONE, &check_health,
		  "Ask the running daemon whether it is healthy; exit 0 if it is", NULL },
		{ "no-plugins", 0, 0, G_OPTION_ARG_NONE, &no_plugins,
		  "Load no plugin, whatever is set; what they guard is held", NULL },
		{ "check-plugin", 0, G_OPTION_FLAG_HIDDEN, G_OPTION_ARG_FILENAME, &check_plugin,
		  "Load a plugin in this process, and say whether that worked", "FILE" },
		{ "check-definition", 0, 0, G_OPTION_ARG_STRING, &check_definition,
		  "Run an indexer definition (a FILE, or a built-in one's id) step by step and print what it read; no "
		  "daemon or database is needed", "FILE" },
		{ "page", 0, 0, G_OPTION_ARG_FILENAME, &check_page,
		  "With --check-definition: read this saved answer instead of asking the site", "FILE" },
		{ "release-page", 0, 0, G_OPTION_ARG_FILENAME, &check_release_page,
		  "With --check-definition: read a release's download from this saved page", "FILE" },
		{ "words", 0, 0, G_OPTION_ARG_STRING, &check_words,
		  "With --check-definition: the words to search for (none: the definition's test)", "WORDS" },
		{ "address", 0, 0, G_OPTION_ARG_STRING, &check_address,
		  "With --check-definition: the site's address (none: the definition's first)", "URL" },
		{ "excerpts", 0, 0, G_OPTION_ARG_NONE, &check_excerpts,
		  "With --check-definition: print an excerpt of each row read", NULL },
		{ "save", 0, 0, G_OPTION_ARG_FILENAME, &check_save,
		  "With --check-definition: write the site's answers into DIR, to make a fixture of", "DIR" },
		{ "check-database", 0, 0, G_OPTION_ARG_NONE, &check_db,
		  "Check the database and the disks, read only, beside a running daemon or without one: orphaned jobs, "
		  "files that no row records, rows that point at nothing, volumes without a marker; exit 0 when nothing "
		  "is found, 1 when something is, 2 when it could not check", NULL },
		{ NULL, 0, 0, G_OPTION_ARG_NONE, NULL, NULL, NULL }
	};

	g_option_context_set_summary(context, "Axis media engine daemon");
	g_option_context_add_main_entries(context, entries, NULL);
	if (!g_option_context_parse(context, &argc, &argv, &error)) {
		g_printerr("axisd: %s\n", error->message);
		return 1;
	}

	if (check_plugin != NULL)
		return axis_plugin_check_object(check_plugin, argc > 1 ? argv[1] : "");

	if (show_version) {
		g_print("axisd %s (%s)\n", AXIS_VERSION, AXIS_GIT_SHA);
		return 0;
	}

	/* defaults -> file -> environment */
	envp = g_get_environ();
	if (check_health) {
		/* Only the address matters: no secret (the database URL, the first
		 * administrator's password, the metrics token, or the files that
		 * may hold them) is read or required. */
		g_auto(GStrv) public_env = axis_config_environ_without_secrets(envp);

		if ((config_path != NULL && !axis_config_load_file(config, config_path, &error)) ||
		    !axis_config_apply_environment(config, public_env, &error)) {
			g_printerr("axisd: %s\n", error->message);
			return 1;
		}
		return healthcheck(config);
	}
	if (check_db)
		return check_database(config, config_path, envp);
	if (check_definition != NULL) {
		/* A developer's or an administrator's check, not the daemon: only
		 * the outbound binding is taken from the settings (no secret is read
		 * or needed), so a live check goes out the way the daemon's searches
		 * do. */
		g_auto(GStrv) public_env = axis_config_environ_without_secrets(envp);
		g_autoptr(GString) out = g_string_new(NULL);
		AxisDefCheckOptions check;
		AxisOutboundTarget target;

		if ((config_path != NULL && !axis_config_load_file(config, config_path, &error)) ||
		    !axis_config_apply_environment(config, public_env, &error)) {
			g_printerr("axisd: %s\n", error->message);
			return 2;
		}
		if (check_page == NULL && axis_outbound_target_parse(axis_config_get_outbound_bind(config), &target, NULL))
			axis_outbound_configure(&target, axis_config_get_outbound_scope(config));
		memset(&check, 0, sizeof(check));
		check.definition = check_definition;
		check.page = check_page;
		check.release_page = check_release_page;
		check.words = check_words;
		check.address = check_address;
		check.excerpts = check_excerpts;
		check.save_dir = check_save;
		status = axis_indexer_def_check_run(&check, out);
		g_print("%s", out->str);
		return status;
	}

	if ((config_path != NULL && !axis_config_load_file(config, config_path, &error)) ||
	    !axis_config_apply_environment(config, envp, &error) ||
	    !axis_config_check_required(config, &error)) {
		g_printerr("axisd: %s\n", error->message);
		return 1;
	}

	axis_log_init(axis_config_get_log_level(config));
	axis_log_set_format(axis_config_get_log_format(config));
	/* The lines of the start are kept until the log files are open, and are
	 * the first lines of axis.log then (core/axis-log-files.h). */
	if (axis_config_get_log_files(config))
		axis_log_files_keep_early(TRUE);
	/* A fatal signal leaves its stack in the log (axis-crash.h). */
	axis_crash_report_install("axis", "axisd " AXIS_VERSION " (" AXIS_GIT_SHA ")");
	/* No other process of its user (a helper among them) may read its
	 * memory or environment, unless core dumps are kept. */
	{
		g_autofree gchar *dumpable = axis_crash_set_not_dumpable();

		if (dumpable != NULL)
			g_message("%s", dumpable);
	}
	/* The line shows the pool size in use; a size that cannot be used is refused later, with its reason. */
	{
		guint used = 0;

		if (pool_size_for(config, &used, NULL))
			axis_config_set_database_pool_size_used(config, used);
	}
	description = axis_config_describe(config);
	g_info("axisd %s (%s) starting: %s", AXIS_VERSION, AXIS_GIT_SHA, description);
	/* The sandbox of ffprobe, ffmpeg and yt-dlp: what this machine offers is
	 * read once, now, and said with what is missing.  The mode is the
	 * setting sandbox.mode, best effort until the settings are read. */
	{
		g_autofree gchar *line = axis_sandbox_describe();

		if (axis_sandbox_get_missing_required() != 0)
			g_warning("%s", line);
		else
			g_message("%s", line);
	}

	/* The interface outbound connections are tied to: its state is logged
	 * now and whenever it changes.  Start-up does not wait for it (a VPN
	 * may come up later); until it is up, connections it must carry are
	 * refused. */
	{
		AxisOutboundTarget target;

		/* Validated when the configuration was read. */
		if (axis_outbound_target_parse(axis_config_get_outbound_bind(config), &target, NULL))
			axis_outbound_configure(&target, axis_config_get_outbound_scope(config));
		axis_outbound_watch_start();
	}

	/* The daemon's own files: it does not start without a place for them,
	 * and the database is not touched until it has one. */
	data = axis_data_dir_open(axis_config_get_data_dir(config), &error);
	if (data == NULL) {
		g_critical("%s", error->message);
		return 1;
	}
	open_log_files(config);

	/* SIGINT and SIGTERM stop it in order from here, whichever step of the
	 * start they come in. */
	stop_watch_begin();
	status = run(config, data, &error);
	stop_watch_end();
	axis_outbound_watch_stop();
	if (status != 0)
		g_critical("%s", error->message);
	else
		g_info("stopped");
	/* What is queued for the files is written before the process ends. */
	axis_log_files_shutdown();
	/* Not by way of exit(), whatever the status: the destructors of the
	 * plugins' objects would run in this thread, unguarded and for as long as
	 * they like, while calls that were given up may still run. */
	if (axis_plugin_any_loaded()) {
		(void)fflush(stdout);
		(void)fflush(stderr);
		_exit(status);
	}
	return status;
}
