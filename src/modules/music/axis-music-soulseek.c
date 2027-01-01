/*
 * axis-music-soulseek.c - Soulseek as a source of albums, through slskd
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, tasks 10.9; design.md section 15.)  See
 * axis-music-soulseek.h.
 *
 * Each rule on time is arithmetic on microseconds read from the one clock
 * (axis_music_soulseek_now()): the database's, which a test moves.  The row of
 * the source is read, changed and written under its lock
 * (axis_music_soulseek_change()), so that two turns, a page's press and a
 * search that asks see one another's work.
 */

#include "modules/music/axis-music-soulseek-private.h"
#include "modules/music/axis-music-words.h"

#include <string.h>

#include <json-glib/json-glib.h>

#include "download/axis-download-slskd.h"
#include "jobs/axis-job-lifecycle.h"
#include "release/axis-release.h"

#define LIVE "state IN ('queued', 'posting', 'open')"

/* Searches that wait, looked at in one turn. */
#define MAX_WAITING 50

/* Rows followed, and searches deleted at slskd, in one turn. */
#define MAX_FOLLOWED 50
#define MAX_DELETED  10

#define KEEP_USES_S     (2 * 24 * 60 * 60)
#define KEEP_SEARCHES_S (365 * 24 * 60 * 60)

struct _AxisMusicSoulseekMemory
{
	gint64 ahead_us;		/* (module lock) for tests */
	guint  percent;			/* (module lock) for tests; 0: 100 */
	gint   watching;		/* atomic: it read the state since it started, or was switched on */
	gint   running;			/* atomic: a turn runs */
};

/* ── Small pieces ───────────────────────────────────────────────── */

void
axis_music_soulseek_set_text(
	gchar       **where,
	const gchar  *text
){
	gchar *copy = g_strdup(text);

	g_free(*where);
	*where = copy;
}

struct _AxisMusicSoulseekMemory *
axis_music_soulseek_memory_new(void)
{
	return g_new0(struct _AxisMusicSoulseekMemory, 1);
}

void
axis_music_soulseek_set_clock(
	AxisMusic *self,
	gint64     ahead_s
){
	g_mutex_lock(&self->lock);
	self->soulseek->ahead_us = ahead_s * SECOND;
	g_mutex_unlock(&self->lock);
}

void
axis_music_soulseek_set_waits(
	AxisMusic *self,
	guint      percent
){
	g_mutex_lock(&self->lock);
	self->soulseek->percent = percent;
	g_mutex_unlock(&self->lock);
}

void
axis_music_soulseek_set_started(AxisMusic *self)
{
	g_atomic_int_set(&self->soulseek->watching, 0);
}

gint64
axis_music_soulseek_ahead(AxisMusic *self)
{
	gint64 ahead;

	g_mutex_lock(&self->lock);
	ahead = self->soulseek->ahead_us;
	g_mutex_unlock(&self->lock);
	return ahead;
}

static guint
wait_of(
	AxisMusic *self,
	guint      usual_ms
){
	guint percent;

	g_mutex_lock(&self->lock);
	percent = self->soulseek->percent;
	g_mutex_unlock(&self->lock);
	return percent != 0 ? MAX(1, usual_ms / 100 * percent) : usual_ms;
}

gboolean
axis_music_soulseek_now(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gint64      *now,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;

	if (!(conn != NULL ? axis_db_conn_exec(conn, "SELECT " US("clock_timestamp()"), 0, NULL, &row, error) :
	      axis_db_pool_exec(self->pool, "SELECT " US("clock_timestamp()"), 0, NULL, &row, error)))
		return FALSE;
	*now = row_int(row, 0, 0) + axis_music_soulseek_ahead(self);
	return TRUE;
}

/* Waits, unless @cancellable ends it: %FALSE then, with the error. */
gboolean
axis_music_soulseek_pause(
	AxisMusic     *self,
	guint          usual_ms,
	GCancellable  *cancellable,
	GError       **error
){
	gint64 end = g_get_monotonic_time() + (gint64)wait_of(self, usual_ms) * 1000;
	gint64 left;

	while ((left = end - g_get_monotonic_time()) > 0) {
		if (g_cancellable_set_error_if_cancelled(cancellable, error))
			return FALSE;
		g_usleep((gulong)MIN(left, 200 * 1000));
	}
	return !g_cancellable_set_error_if_cancelled(cancellable, error);
}

static gboolean
declared(
	AxisMusic   *self,
	const gchar *key
){
	return self->settings != NULL && axis_settings_lookup(self->settings, key, NULL) != NULL;
}

/* Off whenever that cannot be told. */
static gboolean
switched_on(
	AxisMusic   *self,
	const gchar *key
){
	return declared(self, key) && axis_settings_get_boolean(self->settings, key);
}

gint64
axis_music_soulseek_limit(
	AxisMusic   *self,
	const gchar *key,
	gint64       usual
){
	return declared(self, key) ? axis_settings_get_integer(self->settings, key) : usual;
}

gboolean
axis_music_soulseek_cancelled(const GError *error)
{
	return g_error_matches(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED) ||
		g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
}

/* ── The source's row ───────────────────────────────────────────── */

void
axis_music_soulseek_free(AxisMusicSoulseek *source)
{
	if (source == NULL)
		return;
	g_free(source->client_address);
	g_free(source->client_path);
	g_free(source->confirmed_by);
	g_free(source->state_words);
	g_free(source->watchdog);
	g_free(source->stop_kind);
	g_free(source->stop_seen);
	g_free(source->resumed_by);
	g_free(source->fetch_fault);
	g_clear_pointer(&source->stop_times, g_array_unref);
	g_free(source);
}

static AxisMusicSoulseekSeen
seen_from(const gchar *text)
{
	return g_strcmp0(text, "logged_in") == 0 ? AXIS_MUSIC_SOULSEEK_LOGGED_IN :
		g_strcmp0(text, "logged_out") == 0 ? AXIS_MUSIC_SOULSEEK_LOGGED_OUT :
		g_strcmp0(text, "no_answer") == 0 ? AXIS_MUSIC_SOULSEEK_NO_ANSWER : AXIS_MUSIC_SOULSEEK_NOT_READ;
}

static const gchar *
seen_text(AxisMusicSoulseekSeen seen)
{
	return seen == AXIS_MUSIC_SOULSEEK_LOGGED_IN ? "logged_in" : seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT ? "logged_out" :
		seen == AXIS_MUSIC_SOULSEEK_NO_ANSWER ? "no_answer" : NULL;
}

static const gchar *
loss_text(const AxisMusicSoulseek *source)
{
	return source->lost_us == 0 ? NULL : source->lost_silent && source->lost_out ? "both" : source->lost_out ?
		"logged_out" : "no_answer";
}

/* The times of a list, oldest first, as the statement gives them. */
static guint
times_from(
	const gchar *text,
	gint64      *times,
	guint        max
){
	g_auto(GStrv) parts = g_strsplit(text != NULL ? text : "", " ", -1);
	guint n = 0;
	guint i;

	for (i = 0; parts[i] != NULL && n < max; i++) {
		if (parts[i][0] != '\0')
			times[n++] = g_ascii_strtoll(parts[i], NULL, 10);
	}
	return n;
}

static gchar *
times_text(
	const gint64 *times,
	guint         n
){
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; i < n; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", times[i]);
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

#define TIMES(column) "array_to_string(ARRAY(SELECT floor(extract(epoch FROM t) * 1000000)::bigint FROM unnest(" column \
	") WITH ORDINALITY AS u(t, o) ORDER BY o), ' ')"
#define TIMES_AT(param) "ARRAY(SELECT timestamptz 'epoch' + t * interval '1 microsecond' FROM unnest(" param \
	"::bigint[]) WITH ORDINALITY AS u(t, o) ORDER BY o)"

/* A moment further ahead than it was ever set for: the clock was set back. */
static void
cut(
	gint64 *until,
	gint64  now,
	gint64  most_s
){
	if (*until > now + most_s * SECOND)
		*until = now + most_s * SECOND;
}

static gboolean
axis_music_soulseek_read_source(
	AxisMusic          *self,
	AxisDbConn         *conn,
	gboolean            lock,
	gint64              now,
	AxisMusicSoulseek **source_out,
	GError            **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *sql = g_strconcat("SELECT coalesce(s.client_id, 0), coalesce(c.enabled, false),"
		" coalesce(s.account_confirmed_client = s.client_id AND s.account_confirmed_address = c.address"
		"  AND s.account_confirmed_path = c.base_path AND s.account_confirmed_key_at IS NOT DISTINCT FROM"
		"  (SELECT k.set_at FROM download_client_secret k WHERE k.client_id = c.id), false), "
		US("s.account_confirmed_at") ","
		" s.account_confirmed_by, " US("s.last_request_at") ", " US("s.last_scheduled_at") ", " US("s.quiet_until") ","
		" " US("s.half_until") ", " US("s.state_read_at") ", s.state_seen, s.state_words, s.watchdog,"
		" " US("s.next_attempt_at") ", coalesce(s.shared_folders, -1), coalesce(s.shared_files, -1), " US("s.good_at") ","
		" " US("s.login_lost_at") ", s.login_lost_seen, " US("s.earlier_loss_at") ", " US("s.unsettled_request_at") ","
		" " TIMES("s.lost_after_requests") ", s.silent, " US("s.rest_until") ", " US("s.stopped_at") ", s.stop_kind,"
		" " US("s.stop_since") ", s.stop_seen, " US("s.stop_good_at") ", " TIMES("s.stop_times") ","
		" " US("s.resumed_at") ", s.resumed_by, s.failures, " US("s.failing_until") ","
		" s.fetch_failures, " US("s.fetch_failing_until") ", s.fetch_fault, c.address, c.base_path,"
		" " US("(SELECT k.set_at FROM download_client_secret k WHERE k.client_id = c.id)")
		" FROM music_soulseek_source s LEFT JOIN download_client c ON c.id = s.client_id AND c.kind = '"
		AXIS_DOWNLOAD_SLSKD_NAME "' WHERE s.id = 1", lock ? " FOR UPDATE OF s" : "", NULL);
	AxisMusicSoulseek *source;
	gint64 times[10];
	guint n;

	*source_out = NULL;
	if (!axis_db_conn_exec(conn, sql, 0, NULL, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "the row of Soulseek's source is gone");
		return FALSE;
	}
	source = g_new0(AxisMusicSoulseek, 1);
	source->on = switched_on(self, AXIS_MUSIC_SETTING_SOULSEEK);
	source->on_schedule = source->on && switched_on(self, AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE);
	source->client_id = row_int(row, 0, 0);
	source->client_on = row_bool(row, 0, 1) && self->downloads != NULL;
	source->confirmed = row_bool(row, 0, 2);
	source->confirmed_us = row_int(row, 0, 3);
	source->confirmed_by = g_strdup(axis_db_result_get_text(row, 0, 4));
	source->last_request_us = row_int(row, 0, 5);
	source->last_scheduled_us = row_int(row, 0, 6);
	source->quiet_until_us = row_int(row, 0, 7);
	source->half_until_us = row_int(row, 0, 8);
	source->state_read_us = row_int(row, 0, 9);
	source->seen = seen_from(axis_db_result_get_text(row, 0, 10));
	source->state_words = g_strdup(axis_db_result_get_text(row, 0, 11));
	source->watchdog = g_strdup(axis_db_result_get_text(row, 0, 12));
	source->next_attempt_us = row_int(row, 0, 13);
	source->shared_folders = row_int(row, 0, 14);
	source->shared_files = row_int(row, 0, 15);
	source->good_us = row_int(row, 0, 16);
	source->lost_us = row_int(row, 0, 17);
	source->lost_silent = source->lost_us != 0 && g_strcmp0(axis_db_result_get_text(row, 0, 18), "logged_out") != 0;
	source->lost_out = source->lost_us != 0 && g_strcmp0(axis_db_result_get_text(row, 0, 18), "no_answer") != 0;
	source->earlier_loss_us = row_int(row, 0, 19);
	source->unsettled_us = row_int(row, 0, 20);
	source->n_lost_after = times_from(axis_db_result_get_text(row, 0, 21), source->lost_after,
		G_N_ELEMENTS(source->lost_after));
	source->silent = (guint)CLAMP(row_int(row, 0, 22), 0, 1000);
	source->rest_until_us = row_int(row, 0, 23);
	source->stopped_us = row_int(row, 0, 24);
	source->stop_kind = g_strdup(axis_db_result_get_text(row, 0, 25));
	source->stop_since_us = row_int(row, 0, 26);
	source->stop_seen = g_strdup(axis_db_result_get_text(row, 0, 27));
	source->stop_good_us = row_int(row, 0, 28);
	source->stop_times = g_array_new(FALSE, FALSE, sizeof(gint64));
	n = times_from(axis_db_result_get_text(row, 0, 29), times, G_N_ELEMENTS(times));
	g_array_append_vals(source->stop_times, times, n);
	source->resumed_us = row_int(row, 0, 30);
	source->resumed_by = g_strdup(axis_db_result_get_text(row, 0, 31));
	source->failures = (guint)CLAMP(row_int(row, 0, 32), 0, 1000);
	source->failing_until_us = row_int(row, 0, 33);
	source->fetch_failures = (guint)CLAMP(row_int(row, 0, 34), 0, 1000);
	source->fetch_failing_until_us = row_int(row, 0, 35);
	source->fetch_fault = g_strdup(axis_db_result_get_text(row, 0, 36));
	source->client_address = g_strdup(axis_db_result_get_text(row, 0, 37));
	source->client_path = g_strdup(axis_db_result_get_text(row, 0, 38));
	source->client_key_us = row_int(row, 0, 39);
	cut(&source->quiet_until_us, now, AXIS_MUSIC_SOULSEEK_QUIET_S);
	cut(&source->half_until_us, now, AXIS_MUSIC_SOULSEEK_HALF_S);
	cut(&source->rest_until_us, now, AXIS_MUSIC_SOULSEEK_REST_S);
	cut(&source->failing_until_us, now, AXIS_MUSIC_SOULSEEK_FAILING_S);
	cut(&source->fetch_failing_until_us, now, AXIS_MUSIC_SOULSEEK_FAILING_S);
	*source_out = source;
	return TRUE;
}

static gboolean
source_write(
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	GError                  **error
){
	g_autoptr(GPtrArray) numbers = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *after = times_text(source->lost_after, source->n_lost_after);
	g_autofree gchar *times = times_text((const gint64 *)(gpointer)source->stop_times->data, source->stop_times->len);
	g_autofree gchar *fetch_failures = int_text(source->fetch_failures);
	g_autofree gchar *fetch_failing = int_text(source->fetch_failing_until_us);
	const gchar *params[32];
	const gint64 values[] = {
		source->last_request_us, source->last_scheduled_us, source->quiet_until_us, source->half_until_us,
		source->state_read_us, source->next_attempt_us, source->shared_folders, source->shared_files, source->good_us,
		source->lost_us, source->earlier_loss_us, source->unsettled_us, source->silent, source->rest_until_us,
		source->stopped_us, source->stop_since_us, source->stop_good_us, source->resumed_us, source->failures,
		source->failing_until_us
	};
	guint i;

	G_STATIC_ASSERT(G_N_ELEMENTS(values) == 20);
	for (i = 0; i < G_N_ELEMENTS(values); i++) {
		gchar *number = int_text(values[i]);

		g_ptr_array_add(numbers, number);
		params[i] = number;
	}
	params[20] = seen_text(source->seen);
	params[21] = source->state_words;
	params[22] = source->watchdog;
	params[23] = loss_text(source);
	params[24] = after;
	params[25] = source->stop_kind;
	params[26] = source->stop_seen;
	params[27] = times;
	params[28] = source->resumed_by;
	params[29] = fetch_failures;
	params[30] = fetch_failing;
	params[31] = source->fetch_fault;
	return axis_db_conn_exec(conn, "UPDATE music_soulseek_source SET last_request_at = " AT("$1") ", last_scheduled_at = " AT("$2")
		", quiet_until = " AT("$3") ", half_until = " AT("$4") ", state_read_at = " AT("$5") ", next_attempt_at = " AT("$6")
		", shared_folders = nullif($7::bigint, -1), shared_files = nullif($8::bigint, -1), good_at = " AT("$9")
		", login_lost_at = " AT("$10") ", earlier_loss_at = " AT("$11") ", unsettled_request_at = " AT("$12")
		", silent = $13::integer, rest_until = " AT("$14") ", stopped_at = " AT("$15") ", stop_since = " AT("$16")
		", stop_good_at = " AT("$17") ", resumed_at = " AT("$18") ", failures = $19::integer, failing_until = " AT("$20") ","
		" state_seen = $21, state_words = $22, watchdog = $23,"
		" login_lost_seen = $24, lost_after_requests = " TIMES_AT("$25") ", stop_kind = $26, stop_seen = $27,"
		" stop_times = " TIMES_AT("$28") ", resumed_by = $29, fetch_failures = $30::integer, fetch_failing_until = " AT("$31") ","
		" fetch_fault = $32 WHERE id = 1", 32, params, NULL, error);
}

gboolean
axis_music_soulseek_change(
	AxisMusic   *self,
	AxisMusicSoulseekFunc   change,
	gpointer     data,
	GError     **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gint64 now = 0;
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_soulseek_now(self, conn, &now, error) &&
		axis_music_soulseek_read_source(self, conn, TRUE, now, &source, error) && change(self, conn, source, now, data, error) &&
		source_write(conn, source, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_soulseek_get(
	AxisMusic          *self,
	AxisMusicSoulseek **source,
	GError            **error
){
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gint64 now = 0;
	gboolean ok;

	*source = NULL;
	if (conn == NULL)
		return FALSE;
	ok = axis_music_soulseek_now(self, conn, &now, error) &&
		axis_music_soulseek_read_source(self, conn, FALSE, now, source, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_soulseek_choose_client(
	AxisMusic  *self,
	gint64      client_id,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(client_id);
	const gchar *params[1] = { id };

	if (client_id != 0) {
		if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM download_client WHERE id = $1::bigint AND kind = '"
		        AXIS_DOWNLOAD_SLSKD_NAME "'", 1, params, &row, error))
			return FALSE;
		if (axis_db_result_get_n_rows(row) == 0) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "there is no such slskd client");
			return FALSE;
		}
	}
	/* (What another slskd failed says nothing of this one.) */
	return axis_db_pool_exec(self->pool, "UPDATE music_soulseek_source SET client_id = nullif($1::bigint, 0), failures = 0,"
		" failing_until = NULL, fetch_failures = 0, fetch_failing_until = NULL, fetch_fault = NULL WHERE id = 1", 1, params, NULL, error);
}

gboolean
axis_music_soulseek_confirm_account(
	AxisMusic                *self,
	const AxisMusicSoulseek  *shown,
	const gchar              *user,
	gboolean                 *confirmed,
	GError                  **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *client = int_text(shown->client_id);
	g_autofree gchar *key = int_text(shown->client_key_us);
	const gchar *params[5] = { user, client, shown->client_address, shown->client_path, key };

	*confirmed = FALSE;

	if (!axis_db_pool_exec(self->pool, "UPDATE music_soulseek_source s SET account_confirmed_at = now(),"
	        " account_confirmed_by = $1, account_confirmed_client = c.id, account_confirmed_address = c.address,"
	        " account_confirmed_path = c.base_path, account_confirmed_key_at ="
	        "  (SELECT k.set_at FROM download_client_secret k WHERE k.client_id = c.id), failures = 0, failing_until = NULL,"
	        " fetch_failures = 0, fetch_failing_until = NULL, fetch_fault = NULL FROM download_client c WHERE s.id = 1"
	        " AND s.client_id = $2::bigint AND c.id = s.client_id AND c.address = $3 AND c.base_path IS NOT DISTINCT FROM $4"
	        " AND " US("(SELECT k.set_at FROM download_client_secret k WHERE k.client_id = c.id)") " = $5::bigint RETURNING s.id",
	        5, params, &row, error))
		return FALSE;
	*confirmed = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

/* ── A stop, a loss, silence ────────────────────────────────────── */

void
axis_music_soulseek_stop(
	AxisMusicSoulseek *source,
	const gchar       *kind,
	gint64             now
){
	if (source->stopped_us != 0)
		return;
	source->stopped_us = now;
	axis_music_soulseek_set_text(&source->stop_kind, kind);
	source->stop_since_us = source->lost_us;
	axis_music_soulseek_set_text(&source->stop_seen, loss_text(source));
	source->stop_good_us = source->good_us;
	g_array_set_size(source->stop_times, 0);
	if (strcmp(kind, "lost_twice") == 0) {
		if (source->earlier_loss_us != 0)
			g_array_append_val(source->stop_times, source->earlier_loss_us);
		g_array_append_val(source->stop_times, source->lost_us);
	} else if (strcmp(kind, "lost_after_requests") == 0) {
		g_array_append_vals(source->stop_times, source->lost_after, source->n_lost_after);
	}
	g_message("music: Soulseek is stopped (%s): nothing is asked of it until a person switches it on again", kind);
}

/* slskd itself failed a search, or did not make it. */
static void
note_failure(
	AxisMusicSoulseek *source,
	gint64             now
){
	source->failures = MIN(source->failures + 1, 1000);
	if (source->failures < AXIS_MUSIC_SOULSEEK_FAILURES)
		return;
	source->failing_until_us = now + (gint64)AXIS_MUSIC_SOULSEEK_FAILING_S * SECOND;
	if (source->failures == AXIS_MUSIC_SOULSEEK_FAILURES)
		g_message("music: slskd failed %d searches in a row: it is asked for one an hour until one succeeds",
			AXIS_MUSIC_SOULSEEK_FAILURES);
}

static void
end_failures(AxisMusicSoulseek *source)
{
	source->failures = 0;
	source->failing_until_us = 0;
}

void
axis_music_soulseek_fetch_failed(
	AxisMusicSoulseek *source,
	gboolean           setup,
	gint64             now
){
	if (!setup) {
		source->fetch_failures = MIN(source->fetch_failures + 1, 1000);
		if (source->fetch_failures < AXIS_MUSIC_SOULSEEK_FAILURES)
			return;
		if (source->fetch_failures == AXIS_MUSIC_SOULSEEK_FAILURES)
			g_message("music: slskd failed %d fetches in a row: it is asked for one an hour until one arrives",
				AXIS_MUSIC_SOULSEEK_FAILURES);
	}
	source->fetch_failing_until_us = now + (gint64)AXIS_MUSIC_SOULSEEK_FAILING_S * SECOND;
	axis_music_soulseek_set_text(&source->fetch_fault, setup ? "setup" : "failing");
}

void
axis_music_soulseek_fetch_went(AxisMusicSoulseek *source)
{
	source->fetch_failures = 0;
	source->fetch_failing_until_us = 0;
	axis_music_soulseek_set_text(&source->fetch_fault, NULL);
}

/* slskd's state was read, and @seen is what it was.  @resumed: the first read
 * after a time in which Axis was not looking. */
static void
state_seen(
	AxisMusicSoulseek     *source,
	AxisMusicSoulseekSeen  seen,
	gboolean               resumed,
	gint64                 now
){
	gint64 gone;

	source->state_read_us = now;
	source->seen = seen;
	if (source->lost_us > now)
		source->lost_us = now;
	/* A loss in which slskd only did not answer is not counted over a time in
	 * which Axis did not look: both may have been off. */
	if (resumed && source->lost_us != 0 && !source->lost_out) {
		source->lost_us = 0;
		source->lost_silent = FALSE;
	}

	/* What became of the login after the last request. */
	if (source->unsettled_us != 0 && seen == AXIS_MUSIC_SOULSEEK_LOGGED_IN) {
		source->unsettled_us = 0;
		source->n_lost_after = 0;
	} else if (source->unsettled_us != 0 && seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT) {
		gint64 request = source->unsettled_us;
		guint kept = 0;
		guint i;

		for (i = 0; i < source->n_lost_after; i++) {
			if (source->lost_after[i] >= request - (gint64)AXIS_MUSIC_SOULSEEK_LOST_WITHIN_S * SECOND)
				source->lost_after[kept++] = source->lost_after[i];
		}
		if (kept == AXIS_MUSIC_SOULSEEK_LOST_REQUESTS) {
			memmove(source->lost_after, source->lost_after + 1, sizeof(gint64) * (kept - 1));
			kept--;
		}
		source->lost_after[kept++] = request;
		source->n_lost_after = kept;
		source->unsettled_us = 0;
	}

	if (seen == AXIS_MUSIC_SOULSEEK_LOGGED_IN) {
		gone = source->lost_us != 0 ? now - source->lost_us : 0;
		if (gone > (gint64)AXIS_MUSIC_SOULSEEK_LOSS_LONG_S * SECOND) {
			axis_music_soulseek_stop(source, "lost", now);
		} else if (gone >= (gint64)AXIS_MUSIC_SOULSEEK_LOSS_SHORT_S * SECOND && source->stopped_us == 0) {
			if (source->lost_us < source->half_until_us) {
				axis_music_soulseek_stop(source, "lost_twice", now);
			} else {
				source->quiet_until_us = now + (gint64)AXIS_MUSIC_SOULSEEK_QUIET_S * SECOND;
				source->half_until_us = now + (gint64)AXIS_MUSIC_SOULSEEK_HALF_S * SECOND;
				source->earlier_loss_us = source->lost_us;
			}
		}
		source->lost_us = 0;
		source->lost_silent = source->lost_out = FALSE;
		source->good_us = now;
		return;
	}
	if (source->lost_us == 0)
		source->lost_us = now;
	if (seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT)
		source->lost_out = TRUE;
	else
		source->lost_silent = TRUE;
	gone = now - source->lost_us;
	if (source->n_lost_after == AXIS_MUSIC_SOULSEEK_LOST_REQUESTS)
		axis_music_soulseek_stop(source, "lost_after_requests", now);
	else if (gone > (gint64)AXIS_MUSIC_SOULSEEK_LOSS_LONG_S * SECOND)
		axis_music_soulseek_stop(source, "lost", now);
	else if (gone >= (gint64)AXIS_MUSIC_SOULSEEK_LOSS_SHORT_S * SECOND && source->lost_us < source->half_until_us)
		axis_music_soulseek_stop(source, "lost_twice", now);
}

typedef struct
{
	AxisMusicSoulseekSeen  seen;
	const AxisSlskdState  *state;	/* nullable */
	gboolean               resumed;
} Look;

/* slskd's flags of its connection, when they are words and nothing else. */
static const gchar *
plain_words(const gchar *text)
{
	gsize i;

	if (text == NULL || text[0] == '\0')
		return NULL;
	for (i = 0; text[i] != '\0'; i++) {
		if (i >= 100 || (!g_ascii_isalpha(text[i]) && text[i] != ',' && text[i] != ' '))
			return NULL;
	}
	return text;
}

static gboolean
look_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	const Look *look = data;
	const AxisSlskdState *state = look->state;

	(void)self;
	(void)conn;
	(void)error;
	state_seen(source, look->seen, look->resumed || source->state_read_us > now ||
		now - source->state_read_us > (gint64)AXIS_MUSIC_SOULSEEK_UNSEEN_S * SECOND, now);
	axis_music_soulseek_set_text(&source->state_words, state != NULL ? plain_words(state->server) : NULL);
	axis_music_soulseek_set_text(&source->watchdog, state == NULL ? NULL : !state->watchdog_enabled ? "off" : state->watchdog_vpn ? "vpn" :
		state->watchdog_attempting ? "trying" : "on");
	source->next_attempt_us = state != NULL ? state->next_attempt_us : 0;
	if (state != NULL) {
		source->shared_folders = state->shared_folders;
		source->shared_files = state->shared_files;
	}
	return TRUE;
}

gboolean
axis_music_soulseek_look_at(
	AxisMusic     *self,
	gint64         client_id,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisSlskdState) state = NULL;
	g_autoptr(GError) local = NULL;
	Look look;

	memset(&look, 0, sizeof(look));
	if (!axis_slskd_get_state(self->downloads, client_id, cancellable, &state, &local)) {
		if (axis_music_soulseek_cancelled(local) || local->domain == AXIS_DB_ERROR) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		look.seen = AXIS_MUSIC_SOULSEEK_NO_ANSWER;
	} else {
		look.seen = state->logged_in ? AXIS_MUSIC_SOULSEEK_LOGGED_IN : AXIS_MUSIC_SOULSEEK_LOGGED_OUT;
		look.state = state;
	}
	look.resumed = g_atomic_int_get(&self->soulseek->watching) == 0;
	if (!axis_music_soulseek_change(self, look_change, &look, error))
		return FALSE;
	g_atomic_int_set(&self->soulseek->watching, 1);
	return TRUE;
}

gboolean
axis_music_soulseek_look(
	AxisMusic     *self,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;

	if (!axis_music_soulseek_get(self, &source, error))
		return FALSE;
	if (!source->on || !source->client_on) {
		/* (Not looked at: that time is no loss.) */
		g_atomic_int_set(&self->soulseek->watching, 0);
		return TRUE;
	}
	return axis_music_soulseek_look_at(self, source->client_id, cancellable, error);
}

typedef struct
{
	const gchar  *user;
	gchar       **problem;
} Resume;

static gboolean
resume_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	Resume *resume = data;

	(void)self;
	if (source->stopped_us == 0) {
		*resume->problem = g_strdup("Soulseek is not stopped.");
		return TRUE;
	}
	if (source->seen != AXIS_MUSIC_SOULSEEK_LOGGED_IN ||
	    now - source->state_read_us > (gint64)AXIS_MUSIC_SOULSEEK_WATCH_S * SECOND) {
		*resume->problem = g_strdup(source->seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT ?
			"slskd is not logged in to Soulseek: Soulseek stays stopped." :
			"slskd does not answer: Soulseek stays stopped.");
		return TRUE;
	}
	source->stopped_us = 0;
	axis_music_soulseek_set_text(&source->stop_kind, NULL);
	axis_music_soulseek_set_text(&source->stop_seen, NULL);
	source->stop_since_us = source->stop_good_us = 0;
	g_array_set_size(source->stop_times, 0);
	source->lost_us = source->earlier_loss_us = source->unsettled_us = 0;
	source->lost_silent = source->lost_out = FALSE;
	source->n_lost_after = 0;
	source->silent = 0;
	source->rest_until_us = 0;
	end_failures(source);
	axis_music_soulseek_fetch_went(source);
	source->quiet_until_us = now + (gint64)AXIS_MUSIC_SOULSEEK_QUIET_S * SECOND;
	source->half_until_us = now + (gint64)AXIS_MUSIC_SOULSEEK_HALF_S * SECOND;
	source->resumed_us = now;
	axis_music_soulseek_set_text(&source->resumed_by, resume->user);
	return axis_music_soulseek_wake(conn, error);
}

gboolean
axis_music_soulseek_resume(
	AxisMusic     *self,
	const gchar   *user,
	GCancellable  *cancellable,
	gchar        **problem,
	GError       **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;
	Resume resume = { user, problem };

	*problem = NULL;
	if (!axis_music_soulseek_get(self, &source, error))
		return FALSE;
	if (!source->client_on) {
		*problem = g_strdup("Its slskd client is switched off or gone: Soulseek stays stopped.");
		return TRUE;
	}
	return axis_music_soulseek_look_at(self, source->client_id, cancellable, error) &&
		axis_music_soulseek_change(self, resume_change, &resume, error);
}

/* ── The job's keys ─────────────────────────────────────────────── */

/* Two keys in turn, since a job that runs cannot queue its own again. */
static gboolean
queue_turn(
	AxisDbConn  *conn,
	guint        turn,
	gint64       delay_ms,
	gboolean    *created,
	GError     **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = g_strdup_printf(AXIS_MUSIC_SOULSEEK_KIND ":%u", turn);
	AxisJobSpec spec;

	json_object_set_int_member(payload, "turn", turn);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_MUSIC_SOULSEEK_KIND;
	spec.queue = AXIS_MUSIC_SOULSEEK_QUEUE;
	spec.payload = payload;
	spec.delay_ms = delay_ms;
	spec.dedupe_key = key;
	spec.max_attempts = AXIS_MUSIC_SOULSEEK_ATTEMPTS;
	return axis_job_enqueue(conn, &spec, NULL, created, error);
}

/* Whether a turn is queued. */
static gboolean
turn_queued(
	AxisDbConn  *conn,
	gboolean    *queued,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;

	if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM job WHERE dedupe_key IN ('" AXIS_MUSIC_SOULSEEK_KIND ":0', '"
	        AXIS_MUSIC_SOULSEEK_KIND ":1') AND state = 'queued')", 0, NULL, &row, error))
		return FALSE;
	*queued = row_bool(row, 0, 0);
	return TRUE;
}

gboolean
axis_music_soulseek_wake(
	AxisDbConn  *conn,
	GError     **error
){
	gboolean queued = FALSE;
	gboolean made = FALSE;

	if (!axis_job_bring_forward(conn, AXIS_MUSIC_SOULSEEK_KIND ":0", NULL, error) ||
	    !axis_job_bring_forward(conn, AXIS_MUSIC_SOULSEEK_KIND ":1", NULL, error) || !turn_queued(conn, &queued, error))
		return FALSE;
	/* (The one that runs has a key: the other is free.) */
	return queued || (queue_turn(conn, 0, 0, &made, error) && (made || queue_turn(conn, 1, 0, NULL, error)));
}

/* ── Asking ─────────────────────────────────────────────────────── */

static void
append_words(
	GString     *query,
	const gchar *text
){
	g_autofree gchar *words = axis_release_title_words(text, NULL);
	g_auto(GStrv) parts = g_strsplit(words != NULL ? words : "", " ", -1);
	guint i;

	for (i = 0; parts[i] != NULL; i++) {
		if (g_utf8_strlen(parts[i], -1) < 2)
			continue;
		if (query->len + 1 + strlen(parts[i]) > AXIS_MUSIC_SOULSEEK_QUERY_MAX)
			return;
		if (query->len > 0)
			g_string_append_c(query, ' ');
		g_string_append(query, parts[i]);
	}
}

gchar *
axis_music_soulseek_query(
	const gchar *artist,
	const gchar *title
){
	g_autofree gchar *core = axis_music_core_title(title);
	g_autoptr(GString) of_title = g_string_new(NULL);
	GString *query;

	append_words(of_title, core);
	/* (An artist's words alone would ask for everything of theirs.) */
	if (of_title->len == 0)
		return NULL;
	query = g_string_new(NULL);
	if (artist != NULL)
		append_words(query, artist);
	append_words(query, of_title->str);
	return g_string_free(query, FALSE);
}

void
axis_music_soulseek_asked_clear(AxisMusicSoulseekAsked *asked)
{
	g_free(asked->not_asked);
	memset(asked, 0, sizeof(*asked));
}

gboolean
axis_music_soulseek_usable(
	AxisMusic  *self,
	gboolean   *usable,
	GError    **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;

	*usable = FALSE;
	if (self->downloads == NULL || !switched_on(self, AXIS_MUSIC_SETTING_SOULSEEK))
		return TRUE;
	if (!axis_music_soulseek_get(self, &source, error))
		return FALSE;
	*usable = source->client_on;
	return TRUE;
}

/* Why the source makes no search for a new request now, %NULL when it may. */
const gchar *
axis_music_soulseek_closed(
	const AxisMusicSoulseek *source,
	gint64                   now
){
	if (!source->on)
		return "Search Soulseek is off";
	if (!source->client_on)
		return "its slskd client is off or gone";
	if (!source->confirmed)
		return "no one has confirmed the Soulseek account that slskd uses";
	if (source->stopped_us != 0)
		return "it is stopped until a person switches it on again";
	if (source->rest_until_us > now)
		return "it rests for a day, since nobody answered its last searches";
	return NULL;
}

typedef struct
{
	gint64   id;
	gboolean queued;
	gboolean person;
	gboolean for_grab;
	gint64   hold_until_us;
	gboolean found;
} LiveRow;

static gboolean
live_row(
	AxisDbConn   *conn,
	const gchar  *album,
	LiveRow      *live,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[1] = { album };

	memset(live, 0, sizeof(*live));
	if (!axis_db_conn_exec(conn, "SELECT id, state = 'queued', person, for_grab, " US("hold_until") " FROM"
	        " music_soulseek_search WHERE album_id = $1::bigint AND " LIVE " FOR UPDATE", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	live->found = TRUE;
	live->id = row_int(row, 0, 0);
	live->queued = row_bool(row, 0, 1);
	live->person = row_bool(row, 0, 2);
	live->for_grab = row_bool(row, 0, 3);
	live->hold_until_us = row_int(row, 0, 4);
	return TRUE;
}

/* Why this search may make no request of its own (a clause), %NULL when it
 * may: the table of causes.  @preferred: the kept answer has a folder of a
 * preferred format that can be taken. */
static gboolean
may_ask(
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	const gchar              *album,
	gboolean                  person,
	gboolean                  preferred,
	gint64                    now,
	gchar                   **why,
	gboolean                 *kept,
	GError                  **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *at = int_text(now);
	const gchar *params[2] = { album, at };
	const gchar *shut = axis_music_soulseek_closed(source, now);

	*why = g_strdup(shut);
	*kept = FALSE;
	/* (A search that slskd failed is none of the album's.) */
	if (!axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM music_soulseek_search k WHERE k.album_id = a.id"
	        "  AND k.kept_until > " AT("$2") "),"
	        " (SELECT count(*) FROM music_soulseek_search p WHERE p.album_id = a.id AND NOT p.person"
	        "  AND p.state IN ('read', 'unreadable')),"
	        " EXISTS (SELECT 1 FROM meta_music_release r WHERE r.title_id = a.title_id AND NOT r.gone"
	        "  AND ((r.audio_only AND (r.status IS NULL OR r.status = 'official')) OR r.id = a.chosen_release_id))"
	        " FROM music_album a WHERE a.id = $1::bigint", 2, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		axis_music_soulseek_set_text(why, "the album was removed");
		return TRUE;
	}
	*kept = row_bool(row, 0, 0);
	if (*why != NULL)
		return TRUE;
	/* (What the import holds any download of it for.) */
	if (!row_bool(row, 0, 2)) {
		*why = g_strdup("MusicBrainz lists no release of the album to check a folder's songs against");
	} else if (person) {
		/* (An answer with nothing left to take does not hold a person back.) */
		if (preferred)
			*why = g_strdup("its last answer still stands, and has a folder of a preferred format");
	} else {
		if (!source->on_schedule)
			*why = g_strdup("Search Soulseek on the schedule is off");
		else if (*kept)
			*why = g_strdup("its last answer still stands");
		else if (row_int(row, 0, 1) >= AXIS_MUSIC_SOULSEEK_ALBUM_SEARCHES)
			*why = g_strdup_printf("Axis asked it %d times for this album by itself, which is the most", 
				AXIS_MUSIC_SOULSEEK_ALBUM_SEARCHES);
	}
	return TRUE;
}

/* Whether the kept answer has a folder that a person's search need not ask
 * past: @album is the album, loaded before @conn was taken, which a second
 * connection is never waited for with. */
static gboolean
kept_has(
	AxisMusic                     *self,
	AxisDbConn                    *conn,
	const AxisMusicSoulseek       *source,
	gint64                         album_id,
	const AxisMusicSoulseekAlbum  *album,
	gint64                         now,
	gboolean                      *has,
	GError                       **error
){
	g_autoptr(GPtrArray) kept = NULL;
	g_autofree gchar *shut = NULL;
	gboolean answered = FALSE;

	*has = FALSE;
	if (album == NULL)
		return TRUE;
	if (!axis_music_soulseek_kept_load(self, conn, source, album_id, FALSE, now, &kept, &answered, &shut, error))
		return FALSE;
	*has = axis_music_soulseek_kept_preferred(album, kept, now);
	return TRUE;
}

gboolean
axis_music_soulseek_ask(
	AxisMusic               *self,
	gint64                   album_id,
	const gchar             *artist,
	const gchar             *title,
	const gchar             *cause,
	const gchar             *user,
	gboolean                 have_preferred,
	AxisMusicSoulseekAsked  *asked,
	GError                 **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;
	g_autoptr(AxisMusicSoulseekAlbum) loaded = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *query = axis_music_soulseek_query(artist, title);
	gboolean list = g_strcmp0(cause, "list") == 0;
	gboolean person = list || g_strcmp0(cause, "manual") == 0;
	gboolean arrived = g_strcmp0(cause, "arrived") == 0;
	gboolean preferred = FALSE;
	AxisDbConn *conn;
	LiveRow live;
	gint64 now = 0;
	gboolean ok;

	memset(asked, 0, sizeof(*asked));
	memset(&live, 0, sizeof(live));
	if (person && !have_preferred && !axis_music_soulseek_album_load(self, album_id, &loaded, error))
		return FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_soulseek_now(self, conn, &now, error) &&
		axis_music_soulseek_read_source(self, conn, FALSE, now, &source, error) && live_row(conn, album, &live, error);
	if (ok && have_preferred) {
		asked->not_asked = g_strdup("the indexers have a release of a preferred format");
	} else if (ok && !arrived) {
		ok = kept_has(self, conn, source, album_id, loaded, now, &preferred, error) &&
			may_ask(conn, source, album, person, preferred, now, &asked->not_asked, &asked->kept, error);
		if (ok && asked->not_asked == NULL && query == NULL)
			asked->not_asked = g_strdup("its title has no word that Soulseek can be asked for");
		if (ok && asked->not_asked == NULL) {
			g_autofree gchar *id = int_text(live.id);
			g_autofree gchar *drop = int_text(person ? now + (gint64)AXIS_MUSIC_SOULSEEK_DROP_S * SECOND : 0);
			g_autofree gchar *hold = int_text(now + (gint64)AXIS_MUSIC_SOULSEEK_HOLD_S * SECOND);
			g_autofree gchar *at = int_text(now);
			const gchar *params[10];

			params[0] = live.found ? id : album;
			params[1] = list ? "true" : "false";
			params[2] = list ? "false" : "true";
			params[3] = cause;
			params[4] = user;
			params[5] = drop;
			if (!live.found) {
				params[6] = query;
				params[7] = person ? "true" : "false";
				params[8] = at;
				params[9] = hold;
				ok = axis_db_conn_exec(conn, "INSERT INTO music_soulseek_search (album_id, client_id, query, cause,"
					" person, created_by, created_at, drop_at, hold_until, for_list, for_grab) SELECT $1::bigint,"
					" s.client_id, $7, $4, $8::boolean, $5, " AT("$9") ", " AT("$6") ", " AT("$10") ", $2::boolean,"
					" $3::boolean FROM music_soulseek_source s WHERE s.id = 1", 10, params, NULL, error);
				live.for_grab = !list;
				live.hold_until_us = now + (gint64)AXIS_MUSIC_SOULSEEK_HOLD_S * SECOND;
			} else if (person && !live.person && live.queued) {
				/* A person's now, in cause and half. */
				ok = axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET for_list = for_list OR $2::boolean,"
					" for_grab = for_grab OR $3::boolean, cause = $4, person = true, created_by = $5,"
					" drop_at = " AT("$6") ", next_at = NULL, waits = NULL WHERE id = $1::bigint", 6, params, NULL, error);
				live.for_grab = live.for_grab || !list;
			} else {
				ok = axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET for_list = for_list OR $2::boolean,"
					" for_grab = for_grab OR $3::boolean WHERE id = $1::bigint", 3, params, NULL, error);
				live.for_grab = live.for_grab || !list;
			}
			asked->later = TRUE;
			ok = ok && axis_music_soulseek_wake(conn, error);
		}
	}
	/* While its answer is on its way, and for an hour at most, nothing is
	 * taken that is not preferred, whatever this search itself may ask. */
	if (ok && !list && !have_preferred && (live.found || asked->later) && live.for_grab && live.hold_until_us > now) {
		asked->hold_until_us = live.hold_until_us - axis_music_soulseek_ahead(self);
		if (!asked->later)
			axis_music_soulseek_set_text(&asked->not_asked, "its answer to an earlier search is on its way");
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok) {
		axis_db_conn_rollback(conn, NULL);
		axis_music_soulseek_asked_clear(asked);
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── What a search waits for ────────────────────────────────────── */

typedef struct
{
	gint64 hour;		/* in the last 60 minutes */
	gint64 hour_free_us;	/* when the oldest of them that counts leaves it */
	gint64 hour_sched;
	gint64 day;		/* since 00:00 UTC */
	gint64 day_sched;
	gint64 half;		/* since the half budget began */
	gint64 half_sched;
} Used;

/* What was used of the budget of searches.  A use stamped up to a day ahead of
 * the clock was made before the clock was set back, and counts. */
static gboolean
used_read(
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	gint64                    now,
	gint64                    per_hour,
	Used                     *used,
	GError                  **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *from = int_text(source->half_until_us - (gint64)AXIS_MUSIC_SOULSEEK_HALF_S * SECOND);
	g_autofree gchar *skip = int_text(MAX(per_hour - 1, 0));
	const gchar *params[3] = { at, from, skip };

	memset(used, 0, sizeof(*used));
	if (!axis_db_conn_exec(conn, "WITH u AS (SELECT at, person, at > " AT("$1") " - interval '60 minutes' AS hour,"
	        " at >= date_trunc('day', " AT("$1") ", 'UTC') AS day, at >= " AT("$2") " AS half"
	        " FROM music_soulseek_use WHERE kind = 'search' AND made AND at < " AT("$1") " + interval '1 day')"
	        " SELECT count(*) FILTER (WHERE hour), count(*) FILTER (WHERE hour AND NOT person),"
	        " count(*) FILTER (WHERE day), count(*) FILTER (WHERE day AND NOT person),"
	        " count(*) FILTER (WHERE half), count(*) FILTER (WHERE half AND NOT person),"
	        " (SELECT " US("o.at") " FROM (SELECT at FROM u WHERE hour ORDER BY at DESC OFFSET $3::bigint LIMIT 1) o)"
	        " FROM u", 3, params, &row, error))
		return FALSE;
	used->hour = row_int(row, 0, 0);
	used->hour_sched = row_int(row, 0, 1);
	used->day = row_int(row, 0, 2);
	used->day_sched = row_int(row, 0, 3);
	used->half = row_int(row, 0, 4);
	used->half_sched = row_int(row, 0, 5);
	used->hour_free_us = row_int(row, 0, 6) + (gint64)3600 * SECOND;
	return TRUE;
}

gint64
axis_music_soulseek_midnight(gint64 now)
{
	const gint64 day = (gint64)86400 * SECOND;

	return (now / day + 1) * day;
}

/* Why a search of this half cannot be made now (a word), %NULL when it can;
 * *@until when that may end, 0 when no one can say.  In the order of the
 * design: the source, its login, the pace, the budget. */
static const gchar *
blocked(
	const AxisMusicSoulseek  *source,
	const Used               *used,
	gint64                    per_hour,
	gint64                    per_day,
	gboolean                  person,
	gint64                    now,
	gint64                   *until
){
	gint64 gap = source->last_request_us + (gint64)AXIS_MUSIC_SOULSEEK_GAP_S * SECOND;
	gint64 scheduled = source->last_scheduled_us + (gint64)AXIS_MUSIC_SOULSEEK_SCHEDULED_GAP_S * SECOND;

	*until = 0;
	if (!source->confirmed)
		return "account";
	if (source->stopped_us != 0)
		return "stopped";
	if (source->rest_until_us > now) {
		*until = source->rest_until_us;
		return "resting";
	}
	if (source->failing_until_us > now) {
		*until = source->failing_until_us;
		return "failing";
	}
	if (source->seen != AXIS_MUSIC_SOULSEEK_LOGGED_IN)
		return source->seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT ? "logged_out" : "no_answer";
	if (source->quiet_until_us > now) {
		*until = source->quiet_until_us;
		return "quiet";
	}
	/* (A time further ahead than the gap is cut to it: the clock was set
	 * back.) */
	cut(&gap, now, AXIS_MUSIC_SOULSEEK_GAP_S);
	cut(&scheduled, now, AXIS_MUSIC_SOULSEEK_SCHEDULED_GAP_S);
	if (source->last_request_us != 0 && gap > now) {
		*until = gap;
		return "gap";
	}
	if (!person && !source->on_schedule)
		return "schedule_off";
	if (!person && source->last_scheduled_us != 0 && scheduled > now) {
		*until = scheduled;
		return "schedule_gap";
	}
	if (used->day >= per_day || (!person && used->day_sched >= per_day / 2)) {
		*until = axis_music_soulseek_midnight(now);
		return "budget_day";
	}
	if (source->half_until_us > now && (used->half >= per_day / 2 || (!person && used->half_sched >= per_day / 2 / 2))) {
		*until = source->half_until_us;
		return "budget_half";
	}
	if (used->hour >= per_hour || (!person && used->hour_sched >= per_hour / 2)) {
		*until = MAX(used->hour_free_us, now + (gint64)AXIS_MUSIC_SOULSEEK_GAP_S * SECOND);
		cut(until, now, 3600);
		return "budget_hour";
	}
	return NULL;
}

/* ── A search taken ─────────────────────────────────────────────── */

typedef struct
{
	gint64    id;
	gint64    album_id;
	gint64    client_id;
	gboolean  person;
	gboolean  by_hand;	/* Search by hand asked for it */
	gboolean  posting;	/* not known yet whether slskd has it */
	gchar    *query;
	gchar    *slskd_id;
	gint64    posted_us;
	gint64    before_us;	/* the source's last request before this one, and */
	gint64    before_scheduled_us;	/* the schedule's last search */
} Item;

static void
item_clear(Item *item)
{
	g_free(item->query);
	g_free(item->slskd_id);
	memset(item, 0, sizeof(*item));
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Item, item_clear)

/* The first search that waits and may be made now, a person's before the
 * schedule's and then the oldest: @item->id 0 when there is none, and then
 * *@next the soonest that one may be.  What each waits for is written. */
static gboolean
pick(
	AxisMusic                *self,
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	gint64                    now,
	Item                     *item,
	gint64                   *next,
	GError                  **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *limit = int_text(MAX_WAITING);
	const gchar *params[3] = { limit, NULL, NULL };
	gint64 per_hour = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_HOUR, 10);
	gint64 per_day = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_DAY, 100);
	Used used;
	guint i;

	*next = 0;
	if (!axis_db_conn_exec(conn, "SELECT id, coalesce(album_id, 0), person, for_list, query, coalesce(waits, ''),"
	        " " US("next_at") " FROM music_soulseek_search WHERE state = 'queued' AND slskd_id IS NULL"
	        " ORDER BY person DESC, created_at, id LIMIT $1::bigint FOR UPDATE", 1, params, &rows, error) ||
	    !used_read(conn, source, now, per_hour, &used, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gboolean person = row_bool(rows, i, 2);
		const gchar *waits = axis_db_result_get_text(rows, i, 5);
		gint64 until = row_int(rows, i, 6);
		const gchar *why;

		/* (slskd was at other searches, refused the key, or was not ready
		 * though it is logged in: the row's own.) */
		if ((g_strcmp0(waits, "busy") == 0 || g_strcmp0(waits, "client") == 0 ||
		     g_strcmp0(waits, "not_ready") == 0) && until > now &&
		    until <= now + (gint64)AXIS_MUSIC_SOULSEEK_BUSY_S * SECOND) {
			if (*next == 0 || until < *next)
				*next = until;
			continue;
		}
		why = blocked(source, &used, per_hour, per_day, person, now, &until);
		if (why == NULL) {
			item->id = row_int(rows, i, 0);
			item->album_id = row_int(rows, i, 1);
			item->client_id = source->client_id;
			item->person = person;
			item->by_hand = row_bool(rows, i, 3);
			item->query = g_strdup(axis_db_result_get_text(rows, i, 4));
			return TRUE;
		}
		if (until != 0 && (*next == 0 || until < *next))
			*next = until;
		if (strcmp(waits, why) != 0 || row_int(rows, i, 6) != until) {
			g_autofree gchar *id = int_text(row_int(rows, i, 0));
			g_autofree gchar *at = int_text(until);

			params[0] = id;
			params[1] = why;
			params[2] = at;
			if (!axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET waits = $2, next_at = " AT("$3")
			        " WHERE id = $1::bigint", 3, params, NULL, error))
				return FALSE;
		}
	}
	return TRUE;
}

/* A request for @item is made now. */
static void
mark_request(
	AxisMusicSoulseek *source,
	const Item        *item,
	gint64             now
){
	source->last_request_us = now;
	source->unsettled_us = now;
	if (!item->person)
		source->last_scheduled_us = now;
}

/* slskd was at another search, and @item's request was none: no wait counts
 * from it. */
static void
unmark_request(
	AxisMusicSoulseek *source,
	const Item        *item
){
	source->last_request_us = item->before_us;
	source->last_scheduled_us = item->before_scheduled_us;
}

typedef struct
{
	Item     *item;
	gboolean  take;		/* mark it, count it: it is asked now */
	gint64    next_us;
	gint64    now_us;
} Take;

/* The turn's transaction: the checks, the use and the mark, before anything is
 * asked. */
static gboolean
take_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	Take *take = data;
	gint64 wanted = take->item->id;
	g_autofree gchar *id = NULL;
	g_autofree gchar *at = int_text(now);
	const gchar *params[5];

	take->now_us = now;
	item_clear(take->item);
	if (!source->on || !source->client_on)
		return TRUE;
	if (!pick(self, conn, source, now, take->item, &take->next_us, error))
		return FALSE;
	if (!take->take || take->item->id == 0)
		return TRUE;
	if (take->item->id != wanted) {
		/* (Another came first: the next turn's.) */
		take->next_us = now;
		item_clear(take->item);
		return TRUE;
	}
	id = int_text(take->item->id);
	take->item->slskd_id = g_uuid_string_random();
	take->item->posted_us = now;
	take->item->posting = TRUE;
	params[0] = id;
	params[1] = take->item->slskd_id;
	params[2] = at;
	if (!axis_db_conn_exec(conn, "UPDATE music_soulseek_search s SET state = 'posting', slskd_id = $2::uuid, posted_at = "
	        AT("$3") ", waits = NULL, next_at = NULL, client_id = o.client_id FROM music_soulseek_source o"
	        " WHERE s.id = $1::bigint AND o.id = 1", 3, params, NULL, error) ||
	    !axis_db_conn_exec(conn, "INSERT INTO music_soulseek_use (kind, album_id, search_id, person, at)"
	        " SELECT 'search', s.album_id, s.id, s.person, " AT("$3") " FROM music_soulseek_search s WHERE s.id = $1::bigint"
	        " AND $2::uuid IS NOT NULL", 3, params, NULL, error))
		return FALSE;
	take->item->before_us = source->last_request_us;
	take->item->before_scheduled_us = source->last_scheduled_us;
	mark_request(source, take->item, now);
	return TRUE;
}

/* ── A search's end ─────────────────────────────────────────────── */

/* One line in the history of the row's album, if it has one. */
static gboolean
say(
	AxisDbConn   *conn,
	gint64        row_id,
	const gchar  *text,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(row_id);
	g_autofree gchar *label = NULL;
	const gchar *params[1] = { id };

	if (!axis_db_conn_exec(conn, "SELECT a.id, a.title_id FROM music_soulseek_search s JOIN music_album a ON a.id = s.album_id"
	        " WHERE s.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	label = axis_music_label_of(conn, row_int(row, 0, 1), error);
	return label != NULL && axis_music_store_event(conn, row_int(row, 0, 0), row_int(row, 0, 1), label, "soulseek", text,
		NULL, 0, 0, error);
}

typedef struct
{
	const Item             *item;
	const gchar            *state;
	const gchar            *problem;	/* nullable */
	const AxisSlskdAnswers *answers;	/* of a search that was read */
	const GPtrArray        *folders;	/* its releases of the album (AxisMusicSoulseekFolder) */
	const gchar            *refused;	/* how many others each rule refused, as JSON */
	gint64                  responses;
	gboolean                not_made;	/* slskd made none: its use counts for nothing */
	gboolean                busy;	/* slskd was at another search, at each try */
	gboolean                failed;	/* and it is slskd that failed */
	const gchar            *requeue;	/* wait again, for this word; NULL: @state ends it */
	gint64                  requeue_s;
	gboolean                made_record;	/* slskd keeps a record of it: to be deleted */
} End;

/* Whether the last use of the search @id counts; one that does was at @now. */
static gboolean
set_made(
	AxisDbConn   *conn,
	const gchar  *id,
	gboolean      made,
	gint64        now,
	GError      **error
){
	g_autofree gchar *at = int_text(now);
	const gchar *params[3] = { id, made ? "true" : "false", at };

	return axis_db_conn_exec(conn, "UPDATE music_soulseek_use SET made = $2::boolean, at = CASE WHEN $2::boolean THEN "
		AT("$3") " ELSE at END WHERE search_id = $1::bigint AND id = (SELECT max(id) FROM music_soulseek_use"
		" WHERE search_id = $1::bigint)", 3, params, NULL, error);
}

static gboolean
end_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	const End *end = data;
	g_autofree gchar *id = int_text(end->item->id);
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *text = NULL;
	const gchar *params[7];

	(void)self;
	params[0] = id;
	if (end->failed)
		note_failure(source, now);
	else if (g_strcmp0(end->state, "read") == 0 || g_strcmp0(end->state, "unreadable") == 0)
		end_failures(source);
	if (end->busy)
		unmark_request(source, end->item);
	if (end->not_made) {
		/* (Nothing reached the network, so nothing can follow from it.) */
		source->unsettled_us = 0;
		if (!set_made(conn, id, FALSE, now, error))
			return FALSE;
	}
	if (end->requeue != NULL) {
		g_autofree gchar *next = int_text(end->requeue_s > 0 ? now + end->requeue_s * SECOND : 0);

		params[1] = end->requeue;
		params[2] = next;
		params[3] = end->made_record ? "true" : "false";
		return axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET state = 'queued', posted_at = NULL,"
			" slskd_id = CASE WHEN $4::boolean THEN slskd_id END, waits = $2, next_at = " AT("$3") " WHERE id = $1::bigint"
			" AND " LIVE, 4, params, NULL, error);
	}
	{
		gboolean was_read = strcmp(end->state, "read") == 0;
		g_autofree gchar *responses = int_text(end->responses);
		g_autofree gchar *files = int_text(end->answers != NULL ? end->answers->n_files : 0);
		g_autofree gchar *locked = int_text(end->answers != NULL ? end->answers->n_locked : 0);
		g_autofree gchar *query = g_strdup(end->item->query);

		params[1] = end->state;
		params[2] = at;
		params[3] = end->problem;
		params[4] = was_read ? responses : NULL;
		params[5] = was_read ? files : NULL;
		params[6] = was_read ? locked : NULL;
		if (!axis_db_conn_exec(conn, "UPDATE music_soulseek_search s SET state = $2, ended_at = " AT("$3") ", problem = $4,"
		        " responses = $5::integer, files = $6::integer, locked_files = $7::integer, waits = NULL, next_at = NULL,"
		        " kept_until = CASE WHEN $2 = 'read' THEN " AT("$3") " + least(coalesce((SELECT p.wait_days"
		        "  FROM music_album a JOIN music_profile p ON p.id = a.profile_id WHERE a.id = s.album_id), 0) + 1, "
		        G_STRINGIFY(AXIS_MUSIC_SOULSEEK_KEPT_DAYS) ") * interval '1 day' END"
		        " WHERE s.id = $1::bigint AND " LIVE, 7, params, NULL, error))
			return FALSE;
		if (!was_read) {
			text = g_strdup_printf("The search of Soulseek for \"%s\" has no answer: %s.", query, end->problem);
			return say(conn, end->item->id, text, error);
		}
		/* The answer and what stands of it, as one: no search of the album reads
		 * the one without the other. */
		if (end->folders != NULL && !axis_music_soulseek_folders_store(conn, id, end->folders, end->refused, error))
			return FALSE;
		if (end->responses > 0) {
			source->silent = 0;
			source->rest_until_us = 0;
			text = g_strdup_printf("Soulseek was searched for \"%s\": %" G_GINT64_FORMAT " %s answered, and %u %s the album.",
				query, end->responses, end->responses == 1 ? "person" : "people", end->folders != NULL ? end->folders->len :
				0, end->folders != NULL && end->folders->len == 1 ? "of their folders holds" : "of their folders hold");
		} else {
			source->silent++;
			if (source->silent == AXIS_MUSIC_SOULSEEK_SILENT) {
				source->rest_until_us = now + (gint64)AXIS_MUSIC_SOULSEEK_REST_S * SECOND;
				g_message("music: nobody answered the last %d searches of Soulseek: it is asked nothing for a day",
					AXIS_MUSIC_SOULSEEK_SILENT);
			} else if (source->silent > AXIS_MUSIC_SOULSEEK_SILENT) {
				axis_music_soulseek_stop(source, "silent", now);
			}
			text = g_strdup_printf("Soulseek was searched for \"%s\": nobody answered.", query);
		}
		return say(conn, end->item->id, text, error);
	}
}

static gboolean
end_item(
	AxisMusic    *self,
	const End    *end,
	GError      **error
){
	return axis_music_soulseek_change(self, end_change, (gpointer)end, error);
}

static gboolean
lose(
	AxisMusic    *self,
	const Item   *item,
	const gchar  *state,
	const gchar  *problem,
	gboolean      failed,
	GError      **error
){
	End end;

	memset(&end, 0, sizeof(end));
	end.item = item;
	end.failed = failed;
	end.state = state;
	end.problem = problem;
	return end_item(self, &end, error);
}

/* ── A search at slskd ──────────────────────────────────────────── */

static gboolean
set_open(
	AxisMusic  *self,
	Item       *item,
	GError    **error
){
	g_autofree gchar *id = int_text(item->id);
	const gchar *params[1] = { id };

	if (!item->posting)
		return TRUE;
	item->posting = FALSE;
	return axis_db_pool_exec(self->pool, "UPDATE music_soulseek_search SET state = 'open' WHERE id = $1::bigint"
		" AND state = 'posting'", 1, params, NULL, error);
}

typedef struct
{
	Item     *item;
	gboolean  needed;	/* the album still needs it */
	gboolean  again;	/* out: it may be asked once more, and is marked so */
} Again;

static gboolean
refused_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	const Item *item = data;
	g_autofree gchar *id = int_text(item->id);

	(void)self;
	unmark_request(source, item);
	source->unsettled_us = 0;
	return set_made(conn, id, FALSE, now, error);
}

/* Every check is made again for the next try, which then counts, and the waits
 * from it.  A row that fails one waits again. */
static gboolean
again_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	Again *again = data;
	Item *item = again->item;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *next = NULL;
	gint64 per_hour = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_HOUR, 10);
	gint64 per_day = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_DAY, 100);
	const gchar *params[3] = { id, at, NULL };
	const gchar *why = NULL;
	gint64 until = 0;
	Used used;

	again->again = FALSE;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_soulseek_search WHERE id = $1::bigint AND state = 'posting'"
	        " AND album_id IS NOT NULL FOR UPDATE", 1, params, &row, error) ||
	    !used_read(conn, source, now, per_hour, &used, error))
		return FALSE;
	if (!source->on)
		why = "source_off";
	else if (!source->client_on || source->client_id != item->client_id)
		why = "client_off";
	else if (!again->needed || axis_db_result_get_n_rows(row) == 0)
		why = "not_needed";
	else
		why = blocked(source, &used, per_hour, per_day, item->person, now, &until);
	if (why == NULL) {
		again->again = TRUE;
		item->posted_us = now;
		mark_request(source, item, now);
		return set_made(conn, id, TRUE, now, error) &&
			axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET posted_at = " AT("$2") " WHERE id = $1::bigint", 2,
				params, NULL, error);
	}
	/* (The next turn drops what is not wanted any more, and says why.) */
	next = int_text(until);
	params[1] = why;
	params[2] = next;
	return axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET state = 'queued', posted_at = NULL, slskd_id = NULL,"
		" waits = $2, next_at = " AT("$3") " WHERE id = $1::bigint AND state = 'posting'", 3, params, NULL, error);
}

/* Whether @item may be asked once more, after the wait for a busy slskd. */
static gboolean
ask_again(
	AxisMusic     *self,
	Item          *item,
	GCancellable  *cancellable,
	gboolean      *again_out,
	GError       **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;
	const gchar *why = NULL;
	Again again = { item, FALSE, FALSE };

	if (!axis_music_still_needed(self, item->album_id, item->by_hand, &why, error) ||
	    !axis_music_soulseek_get(self, &source, error))
		return FALSE;
	again.needed = why == NULL;
	if (source->on && source->client_on && source->client_id == item->client_id &&
	    !axis_music_soulseek_look_at(self, item->client_id, cancellable, error))
		return FALSE;
	if (!axis_music_soulseek_change(self, again_change, &again, error))
		return FALSE;
	*again_out = again.again;
	return TRUE;
}

/* slskd refused a search as not logged in, and was read since.  When it says
 * that it is, the login's return does not end the wait: a quarter of an hour
 * does. */
static gboolean
not_ready_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	const Item *item = data;
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *next = int_text(now + (gint64)AXIS_MUSIC_SOULSEEK_BUSY_S * SECOND);
	const gchar *params[2] = { id, next };

	(void)self;
	if (source->seen != AXIS_MUSIC_SOULSEEK_LOGGED_IN)
		return TRUE;
	note_failure(source, now);
	return axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET waits = 'not_ready', next_at = " AT("$2")
		" WHERE id = $1::bigint AND state = 'queued'", 2, params, NULL, error);
}

/* slskd is asked to search.  *@open: it does, or may: to be followed. */
static gboolean
post_item(
	AxisMusic     *self,
	Item          *item,
	GCancellable  *cancellable,
	gboolean      *open,
	GError       **error
){
	g_autoptr(GError) local = NULL;
	AxisSlskdAnswer answer = AXIS_SLSKD_ANSWER_OK;
	End end;
	guint tries;

	*open = FALSE;
	memset(&end, 0, sizeof(end));
	end.item = item;
	for (tries = 0;; tries++) {
		gboolean again = FALSE;

		if (!axis_slskd_search_start(self->downloads, item->client_id, cancellable, item->slskd_id, item->query, &answer,
		        &local))
			break;
		if (answer != AXIS_SLSKD_ANSWER_BUSY || tries == AXIS_MUSIC_SOULSEEK_BUSY_TRIES)
			break;
		if (!axis_music_soulseek_change(self, refused_change, item, error) ||
		    !axis_music_soulseek_pause(self, AXIS_MUSIC_SOULSEEK_BUSY_MS, cancellable, error) ||
		    !ask_again(self, item, cancellable, &again, error))
			return FALSE;
		if (!again)
			return TRUE;
	}
	if (local != NULL) {
		if (axis_music_soulseek_cancelled(local) || local->domain == AXIS_DB_ERROR) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_AUTH) ||
		    g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP)) {
			end.not_made = TRUE;
			end.failed = TRUE;
			end.requeue = "client";
			end.requeue_s = AXIS_MUSIC_SOULSEEK_BUSY_S;
			return end_item(self, &end, error);
		}
		/* (No answer: whether slskd has it is read by its id.) */
		if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE)) {
			*open = TRUE;
			return TRUE;
		}
		return lose(self, item, "lost", "slskd failed to make it", TRUE, error);
	}
	switch (answer) {
	case AXIS_SLSKD_ANSWER_OK:
		*open = TRUE;
		return set_open(self, item, error);
	case AXIS_SLSKD_ANSWER_BUSY:
		end.not_made = TRUE;
		end.busy = TRUE;
		end.requeue = "busy";
		end.requeue_s = AXIS_MUSIC_SOULSEEK_BUSY_S;
		return end_item(self, &end, error);
	case AXIS_SLSKD_ANSWER_NOT_READY:
		/* It made none, and keeps a record of it all the same. */
		end.not_made = TRUE;
		end.requeue = "logged_out";
		end.made_record = TRUE;
		return end_item(self, &end, error) && axis_music_soulseek_look_at(self, item->client_id, cancellable, error) &&
			axis_music_soulseek_change(self, not_ready_change, item, error);
	default:
		end.not_made = TRUE;
		end.failed = TRUE;
		end.state = "not_made";
		end.problem = "slskd did not take the request";
		return end_item(self, &end, error);
	}
}

/* {"<the rule's code>": <how many folders it refused>}. */
static gchar *
counts_json(GHashTable *counts)
{
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autoptr(JsonNode) root = NULL;
	g_autoptr(GList) codes = g_list_sort(g_hash_table_get_keys(counts), (GCompareFunc)g_strcmp0);
	const GList *l;

	json_builder_begin_object(builder);
	for (l = codes; l != NULL; l = l->next) {
		json_builder_set_member_name(builder, l->data);
		json_builder_add_int_value(builder, GPOINTER_TO_UINT(g_hash_table_lookup(counts, l->data)));
	}
	json_builder_end_object(builder);
	root = json_builder_get_root(builder);
	return json_to_string(root, FALSE);
}

/* The search has ended at slskd: its answers are read, once. */
static gboolean
read_item(
	AxisMusic              *self,
	const Item             *item,
	const AxisSlskdSearch  *search,
	gboolean                broken,
	GCancellable           *cancellable,
	GError                **error
){
	g_autoptr(AxisSlskdAnswers) answers = NULL;
	g_autoptr(AxisMusicSoulseekAlbum) album = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autoptr(GHashTable) counts = g_hash_table_new(g_str_hash, g_str_equal);
	g_autofree gchar *refused = NULL;
	g_autoptr(GError) local = NULL;
	AxisSlskdAnswer answer = AXIS_SLSKD_ANSWER_OK;
	AxisMusicJudge judge;
	gint64 now = 0;
	End end;

	if (search->errored)
		return lose(self, item, "lost", "slskd says that the search failed", TRUE, error);
	if (!axis_slskd_search_answers(self->downloads, item->client_id, cancellable, item->slskd_id, &answer, &answers,
	        &local)) {
		if (axis_music_soulseek_cancelled(local) || local->domain == AXIS_DB_ERROR) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREADABLE))
			return lose(self, item, "unreadable", "Soulseek's answer was too large to read, or not one that Axis can read",
				FALSE, error);
		return lose(self, item, "lost", "slskd did not give the answers", TRUE, error);
	}
	if (answer != AXIS_SLSKD_ANSWER_OK)
		return lose(self, item, "lost", "slskd no longer has the search", TRUE, error);
	memset(&end, 0, sizeof(end));
	end.item = item;
	end.state = "read";
	end.answers = answers;
	end.responses = MAX((gint64)answers->responses, (gint64)search->responses);
	/* A restart of slskd ends a search as its time does, and its answers are
	 * gone: that is not silence. */
	if (end.responses == 0) {
		g_autoptr(AxisMusicSoulseek) source = NULL;

		if (!broken && (!axis_music_soulseek_look_at(self, item->client_id, cancellable, error) ||
		        !axis_music_soulseek_get(self, &source, error)))
			return FALSE;
		if (broken || source->seen != AXIS_MUSIC_SOULSEEK_LOGGED_IN)
			return lose(self, item, "lost", "slskd restarted or lost its login during the search", FALSE, error);
	}
	/* (Read here, and not under the source's lock: a page and a search wait for
	 * that.) */
	if (!axis_music_soulseek_album_load(self, item->album_id, &album, error) ||
	    !axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	if (album != NULL && album->usable) {
		axis_music_soulseek_album_judge(album, now, &judge);
		folders = axis_music_soulseek_folders_choose(answers, &album->wanted, &judge, counts);
		refused = counts_json(counts);
		end.folders = folders;
		end.refused = refused;
	}
	return end_item(self, &end, error);
}

/* Reads @item's search until it has ended, cancels it at its time, and gives
 * it up a little later.  @found: another turn made it. */
static gboolean
follow_item(
	AxisMusic     *self,
	Item          *item,
	gboolean       found,
	GCancellable  *cancellable,
	GError       **error
){
	gint64 start = g_get_monotonic_time();
	gint64 limit = (gint64)wait_of(self, AXIS_MUSIC_SOULSEEK_SEARCH_MS) * 1000;
	gint64 last = limit + (gint64)wait_of(self, AXIS_MUSIC_SOULSEEK_GRACE_MS) * 1000;
	gint64 before = 0;
	gboolean broken = found;
	gboolean told = FALSE;

	if (found) {
		gint64 now = 0;

		if (!axis_music_soulseek_now(self, NULL, &now, error))
			return FALSE;
		before = CLAMP(now - item->posted_us, 0, limit);
	}
	for (;;) {
		g_autoptr(AxisSlskdSearch) search = NULL;
		g_autoptr(GError) local = NULL;
		AxisSlskdAnswer answer = AXIS_SLSKD_ANSWER_OK;
		gint64 gone;

		if (!axis_slskd_search_read(self->downloads, item->client_id, cancellable, item->slskd_id, &answer, &search,
		        &local)) {
			if (axis_music_soulseek_cancelled(local) || local->domain == AXIS_DB_ERROR) {
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			}
			broken = TRUE;
		} else if (answer != AXIS_SLSKD_ANSWER_OK) {
			/* (The use of one that was perhaps never made stays counted.  One
			 * that an earlier turn left was perhaps never sent.) */
			return item->posting ? lose(self, item, "not_made", "slskd did not make it", !found, error) :
				lose(self, item, "lost", "slskd no longer has the search", !found, error);
		} else {
			if (!set_open(self, item, error))
				return FALSE;
			if (search->complete)
				return read_item(self, item, search, broken, cancellable, error);
		}
		gone = before + g_get_monotonic_time() - start;
		if (gone >= last)
			return lose(self, item, "lost", "slskd did not end the search in time", TRUE, error);
		if (gone >= limit && !told) {
			g_autoptr(GError) ignored = NULL;

			told = axis_slskd_search_cancel(self->downloads, item->client_id, cancellable, item->slskd_id, &answer,
				&ignored);
		}
		if (!axis_music_soulseek_pause(self, AXIS_MUSIC_SOULSEEK_POLL_MS, cancellable, error))
			return FALSE;
	}
}

/* A search that an earlier turn left at slskd: one at a time, across Axis. */
static gboolean
left_open(
	AxisMusic  *self,
	Item       *item,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;

	if (!axis_db_pool_exec(self->pool, "SELECT id, coalesce(album_id, 0), coalesce(client_id, 0), person, state = 'posting',"
	        " query, slskd_id::text, " US("posted_at") " FROM music_soulseek_search WHERE state IN ('posting', 'open')"
	        " ORDER BY id LIMIT 1", 0, NULL, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	item->id = row_int(row, 0, 0);
	item->album_id = row_int(row, 0, 1);
	item->client_id = row_int(row, 0, 2);
	item->person = row_bool(row, 0, 3);
	item->posting = row_bool(row, 0, 4);
	item->query = g_strdup(axis_db_result_get_text(row, 0, 5));
	item->slskd_id = g_strdup(axis_db_result_get_text(row, 0, 6));
	item->posted_us = row_int(row, 0, 7);
	return TRUE;
}

static gboolean
finish_left(
	AxisMusic                *self,
	const AxisMusicSoulseek  *source,
	GCancellable             *cancellable,
	GError                  **error
){
	guint i;

	for (i = 0; i < MAX_WAITING; i++) {
		g_auto(Item) item = { 0 };
		gboolean ok;

		if (!left_open(self, &item, error))
			return FALSE;
		if (item.id == 0)
			return TRUE;
		if (item.client_id != 0 && (!source->on || item.album_id == 0)) {
			g_autoptr(GError) ignored = NULL;
			AxisSlskdAnswer answer = AXIS_SLSKD_ANSWER_OK;

			/* (Deleted at slskd below, whatever it says to this.) */
			(void)axis_slskd_search_cancel(self->downloads, item.client_id, cancellable, item.slskd_id, &answer, &ignored);
		}
		if (item.client_id == 0)
			ok = lose(self, &item, "lost", "its slskd client was removed", FALSE, error);
		else if (!source->on)
			ok = lose(self, &item, "lost", "Search Soulseek was switched off", FALSE, error);
		else if (item.album_id == 0)
			ok = lose(self, &item, "lost", "the album was removed", FALSE, error);
		else
			ok = follow_item(self, &item, TRUE, cancellable, error);
		if (!ok)
			return FALSE;
	}
	return TRUE;
}

/* ── What waits, dropped and followed ───────────────────────────── */

/* Queued searches that are not made any more: every one while the source is
 * off; a person's after its time; one of a removed album. */
static gboolean
drop_waiting(
	AxisMusic  *self,
	gboolean    off,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *at = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	const gchar *params[2];
	gint64 now = 0;
	gboolean ok;
	guint i;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_soulseek_now(self, conn, &now, error);
	at = int_text(now);
	params[0] = at;
	params[1] = off ? "true" : "false";
	/* (A search that holds the album's releases back is followed by one that
	 * takes them, unless the hold's end was followed already.) */
	ok = ok && axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET state = 'dropped', ended_at = " AT("$1") ","
		" waits = NULL, next_at = NULL, for_list = false, for_grab = for_grab AND NOT hold_followed AND album_id IS NOT NULL,"
		" problem = CASE WHEN $2::boolean THEN 'Search Soulseek was switched off' WHEN album_id IS NULL THEN"
		"  'the album was removed' ELSE 'it could not be sent within 6 hours' END"
		" WHERE state = 'queued' AND ($2::boolean OR album_id IS NULL OR (person AND drop_at <= " AT("$1") "))"
		" RETURNING id, problem", 2, params, &rows, error);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		g_autofree gchar *text = g_strdup_printf("Soulseek was not asked: %s.", axis_db_result_get_text(rows, i, 1));

		ok = say(conn, row_int(rows, i, 0), text, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* The album no longer needs what @item asks for. */
static gboolean
drop_item(
	AxisMusic    *self,
	const Item   *item,
	const gchar  *why,
	GError      **error
){
	g_autofree gchar *id = int_text(item->id);
	g_autofree gchar *at = NULL;
	const gchar *params[3];
	gint64 now = 0;

	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	at = int_text(now);
	params[0] = id;
	params[1] = at;
	params[2] = why;
	return axis_db_pool_exec(self->pool, "UPDATE music_soulseek_search SET state = 'dropped', ended_at = " AT("$2") ","
		" problem = $3, waits = NULL, next_at = NULL, for_list = false, for_grab = false WHERE id = $1::bigint"
		" AND state = 'queued'", 3, params, NULL, error);
}

/* One row whose album is to be searched again: its answer came or never will
 * (@ended), or the hold is over.  Search by hand's is only told of it, and
 * keeps its list: one press asks once.  A search of the album that is in hand may
 * have read Soulseek's part already, so its mark stays until one was made. */
static gboolean
follow_row(
	AxisDbConn   *conn,
	const gchar  *id,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[4];
	gboolean ended;
	gboolean list;
	gboolean grab;
	gboolean made_list = FALSE;
	gboolean made_grab = FALSE;
	gint64 album;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT coalesce(album_id, 0), ended_at IS NOT NULL, for_list, for_grab FROM"
	        " music_soulseek_search WHERE id = $1::bigint FOR UPDATE", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	album = row_int(row, 0, 0);
	ended = row_bool(row, 0, 1);
	list = row_bool(row, 0, 2) && ended;
	grab = row_bool(row, 0, 3);
	if (album != 0 && list && !axis_music_store_enqueue_list_again(conn, album, &made_list, error))
		return FALSE;
	if (album != 0 && grab && !axis_music_store_enqueue_search(conn, album, "arrived", NULL, &made_grab, error))
		return FALSE;
	params[1] = list && (made_list || album == 0) ? "true" : "false";
	params[2] = grab && ended && (made_grab || album == 0) ? "true" : "false";
	params[3] = grab && made_grab ? "true" : "false";
	return axis_db_conn_exec(conn, "UPDATE music_soulseek_search SET for_list = for_list AND NOT $2::boolean,"
		" for_grab = for_grab AND NOT $3::boolean, hold_followed = hold_followed OR $4::boolean WHERE id = $1::bigint", 4,
		params, NULL, error);
}

static gboolean
follow_rows(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *at = NULL;
	g_autofree gchar *limit = int_text(MAX_FOLLOWED);
	const gchar *params[2];
	AxisDbConn *conn;
	gint64 now = 0;
	gboolean ok = TRUE;
	guint i;

	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	at = int_text(now);
	params[0] = at;
	params[1] = limit;
	if (!axis_db_pool_exec(self->pool, "SELECT id FROM music_soulseek_search WHERE (for_list OR for_grab)"
	        " AND (ended_at > " AT("$1") " - interval '7 days'"
	        "  OR (ended_at IS NULL AND for_grab AND NOT hold_followed AND hold_until <= " AT("$1") "))"
	        " ORDER BY id LIMIT $2::bigint", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++)
		ok = axis_db_conn_begin(conn, error) && follow_row(conn, axis_db_result_get_text(rows, i, 0), error) &&
			axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

#define TO_DELETE "slskd_id IS NOT NULL AND deleted_at IS NULL AND state NOT IN ('posting', 'open')"

/* A search that could not be deleted for too long stays in slskd's list: one
 * that waits to be made again must not wait for that.  Else its end is a
 * week's trying. */
static gboolean
give_up_deleting(
	AxisMusic    *self,
	gint64        now,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *waiting = int_text(now - (gint64)AXIS_MUSIC_SOULSEEK_DELETE_QUEUED_S * SECOND);
	g_autofree gchar *ended = int_text(now - (gint64)AXIS_MUSIC_SOULSEEK_DELETE_S * SECOND);
	const gchar *params[3] = { at, waiting, ended };

	if (!axis_db_pool_exec(self->pool, "UPDATE music_soulseek_search SET slskd_id = CASE WHEN state <> 'queued' THEN slskd_id"
	        " END, deleted_at = CASE WHEN state <> 'queued' THEN " AT("$1") " END, delete_failed_at = NULL,"
	        " delete_next_at = NULL WHERE " TO_DELETE " AND delete_failed_at <= CASE WHEN state = 'queued' THEN " AT("$2")
	        " ELSE " AT("$3") " END RETURNING id", 3, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) > 0)
		g_message("music: %u searches could not be deleted at slskd and stay in its list", axis_db_result_get_n_rows(rows));
	return TRUE;
}

/* slskd's list of searches holds none of Axis's that has ended.  One that
 * cannot be deleted keeps none of the others. */
static gboolean
delete_ended(
	AxisMusic     *self,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GArray) silent = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *limit = int_text(MAX_DELETED);
	g_autofree gchar *start = NULL;
	g_autofree gchar *most = NULL;
	const gchar *params[4] = { limit, NULL, NULL, NULL };
	gint64 now = 0;
	guint i;
	guint k;

	if (!axis_music_soulseek_now(self, NULL, &now, error) || !give_up_deleting(self, now, error))
		return FALSE;
	start = int_text(now);
	most = int_text(now + (gint64)AXIS_MUSIC_SOULSEEK_DELETE_WAIT_S * SECOND);
	params[1] = start;
	params[2] = most;
	/* (A time further ahead than the wait: the clock was set back.) */
	if (!axis_db_pool_exec(self->pool, "SELECT s.id, s.slskd_id::text, coalesce(s.client_id, 0) FROM music_soulseek_search s"
	        " WHERE " TO_DELETE " AND (delete_next_at IS NULL OR delete_next_at <= " AT("$2") " OR delete_next_at > " AT("$3")
	        ") ORDER BY s.id LIMIT $1::bigint", 3, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autoptr(GError) local = NULL;
		g_autofree gchar *at = NULL;
		g_autofree gchar *client_text = NULL;
		g_autofree gchar *next = NULL;
		AxisSlskdAnswer answer = AXIS_SLSKD_ANSWER_OK;
		gint64 client = row_int(rows, i, 2);
		gboolean passed = FALSE;
		gboolean whole;

		for (k = 0; k < silent->len; k++)
			passed = passed || g_array_index(silent, gint64, k) == client;
		if (passed)
			continue;
		/* (A removed client's cannot be deleted by anyone.) */
		if (client != 0)
			(void)axis_slskd_search_delete(self->downloads, client, cancellable, axis_db_result_get_text(rows, i, 1), &answer,
				&local);
		if (local != NULL && (axis_music_soulseek_cancelled(local) || local->domain == AXIS_DB_ERROR)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		if (!axis_music_soulseek_now(self, NULL, &now, error))
			return FALSE;
		at = int_text(now);
		params[0] = axis_db_result_get_text(rows, i, 0);
		params[1] = at;
		if (local == NULL) {
			/* (One that waits again keeps nothing of the one that was not made.) */
			if (!axis_db_pool_exec(self->pool, "UPDATE music_soulseek_search SET slskd_id = CASE WHEN state <> 'queued' THEN"
			        " slskd_id END, deleted_at = CASE WHEN state <> 'queued' THEN " AT("$2") " END, delete_failed_at = NULL,"
			        " delete_next_at = NULL WHERE id = $1::bigint", 2, params, NULL, error))
				return FALSE;
			continue;
		}
		/* No answer, or a key that is refused, is every search's there. */
		whole = g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE) ||
			g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_AUTH) ||
			g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP);
		if (whole)
			g_array_append_val(silent, client);
		client_text = int_text(whole ? client : 0);
		next = int_text(now + (gint64)AXIS_MUSIC_SOULSEEK_DELETE_WAIT_S * SECOND);
		params[2] = next;
		params[3] = client_text;
		if (!axis_db_pool_exec(self->pool, "UPDATE music_soulseek_search SET delete_failed_at = coalesce(delete_failed_at, "
		        AT("$2") "), delete_next_at = " AT("$3") " WHERE " TO_DELETE " AND (id = $1::bigint OR client_id = $4::bigint)",
		        4, params, NULL, error))
			return FALSE;
	}
	return TRUE;
}

static gboolean
prune(
	AxisMusic  *self,
	GError    **error
){
	g_autofree gchar *at = NULL;
	g_autofree gchar *uses = NULL;
	g_autofree gchar *searches = NULL;
	const gchar *params[1];
	gint64 now = 0;

	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	params[0] = at = int_text(now);
	if (!axis_db_pool_exec(self->pool, "DELETE FROM music_soulseek_folder f WHERE f.kept_until <= " AT("$1")
	        /* (One that waits for its fetch is fetched all the same.) */
	        " AND NOT EXISTS (SELECT 1 FROM music_soulseek_fetch x WHERE x.folder_id = f.id AND x.ended_at IS NULL)", 1,
	        params, NULL, error))
		return FALSE;
	uses = int_text(now - (gint64)KEEP_USES_S * SECOND);
	searches = int_text(now - (gint64)KEEP_SEARCHES_S * SECOND);
	params[0] = uses;
	if (!axis_db_pool_exec(self->pool, "DELETE FROM music_soulseek_use u WHERE u.at < " AT("$1")
	        /* (The listings of an answer are counted as long as it is kept.) */
	        " AND NOT EXISTS (SELECT 1 FROM music_soulseek_folder f WHERE f.search_id = u.search_id)", 1, params, NULL,
	        error))
		return FALSE;
	params[0] = searches;
	if (!axis_db_pool_exec(self->pool, "DELETE FROM music_soulseek_strike WHERE at < " AT("$1"), 1, params, NULL, error) ||
	    !axis_db_pool_exec(self->pool, "DELETE FROM music_soulseek_fetch WHERE ended_at < " AT("$1"), 1, params, NULL,
	        error))
		return FALSE;
	return axis_db_pool_exec(self->pool, "DELETE FROM music_soulseek_search WHERE ended_at < " AT("$1")
		" AND (slskd_id IS NULL OR deleted_at IS NOT NULL)", 1, params, NULL, error);
}

/* ── The turn ───────────────────────────────────────────────────── */

/* At most one search made.  Each that is next and not needed is dropped. */
static gboolean
make_one(
	AxisMusic     *self,
	gint64         client_id,
	GCancellable  *cancellable,
	gint64        *next_us,
	GError       **error
){
	guint i;

	for (i = 0; i < MAX_WAITING; i++) {
		g_auto(Item) item = { 0 };
		const gchar *why = NULL;
		gboolean open = FALSE;
		Take take;

		memset(&take, 0, sizeof(take));
		take.item = &item;
		if (!axis_music_soulseek_change(self, take_change, &take, error))
			return FALSE;
		*next_us = take.next_us;
		if (item.id == 0)
			return TRUE;
		if (item.album_id == 0)
			why = "the album was removed";
		else if (!axis_music_still_needed(self, item.album_id, item.by_hand, &why, error))
			return FALSE;
		if (why != NULL) {
			if (!drop_item(self, &item, why, error))
				return FALSE;
			continue;
		}
		/* By a read of slskd's state made now. */
		if (!axis_music_soulseek_look_at(self, client_id, cancellable, error))
			return FALSE;
		take.take = TRUE;
		if (!axis_music_soulseek_change(self, take_change, &take, error))
			return FALSE;
		*next_us = take.next_us;
		if (item.id == 0)
			return TRUE;
		return post_item(self, &item, cancellable, &open, error) && (!open ||
			follow_item(self, &item, FALSE, cancellable, error));
	}
	return TRUE;
}

static gboolean
turn_now(
	AxisMusic     *self,
	GCancellable  *cancellable,
	gint64        *next_ms,
	GError       **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;
	gint64 fetch_us = 0;
	gint64 next_us = 0;
	gint64 now = 0;

	if (!axis_music_soulseek_get(self, &source, error) || !axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	if (!source->on || !source->client_on)
		g_atomic_int_set(&self->soulseek->watching, 0);
	if (source->on && source->client_on) {
		/* (Before what was left: whether the login is there is never older
		 * than a minute and a search.) */
		if ((g_atomic_int_get(&self->soulseek->watching) == 0 || source->state_read_us > now ||
		     now - source->state_read_us >= (gint64)AXIS_MUSIC_SOULSEEK_WATCH_S * SECOND) &&
		    !axis_music_soulseek_look_at(self, source->client_id, cancellable, error))
			return FALSE;
	}
	if ((source->client_on || !source->on) && self->downloads != NULL && !finish_left(self, source, cancellable, error))
		return FALSE;
	if (!drop_waiting(self, !source->on, error))
		return FALSE;
	/* (A folder that a grab waits for comes before the next search.) */
	if (self->downloads != NULL && self->acquire != NULL && !axis_music_soulseek_fetches(self, cancellable, &fetch_us, error))
		return FALSE;
	if (source->on && source->client_on && !make_one(self, source->client_id, cancellable, &next_us, error))
		return FALSE;
	if (!follow_rows(self, error) || (self->downloads != NULL && !delete_ended(self, cancellable, error)) ||
	    !prune(self, error) || !axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	*next_ms = !source->on ? -1 : AXIS_MUSIC_SOULSEEK_WATCH_S * 1000;
	if (fetch_us != 0 && (next_us == 0 || fetch_us < next_us))
		next_us = fetch_us;
	/* (One at slskd is held to its limits although nothing new is asked.) */
	if (!source->on && fetch_us != 0)
		*next_ms = AXIS_MUSIC_SOULSEEK_WATCH_S * 1000;
	if (source->on && next_us != 0)
		*next_ms = CLAMP((next_us - now) / 1000 + 1, 1, *next_ms);
	return TRUE;
}

gboolean
axis_music_soulseek_turn(
	AxisMusic     *self,
	GCancellable  *cancellable,
	gint64        *next_ms,
	GError       **error
){
	gboolean ok;

	*next_ms = AXIS_MUSIC_SOULSEEK_WATCH_S * 1000;
	/* (Whatever the queue's concurrency was set to.) */
	if (!g_atomic_int_compare_and_exchange(&self->soulseek->running, 0, 1))
		return TRUE;
	ok = turn_now(self, cancellable, next_ms, error);
	g_atomic_int_set(&self->soulseek->running, 0);
	return ok;
}

gboolean
axis_music_soulseek_run(
	AxisMusic     *self,
	guint          turn,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(GError) local = NULL;
	gint64 next_ms = AXIS_MUSIC_SOULSEEK_WATCH_S * 1000;
	gboolean done = axis_music_soulseek_turn(self, cancellable, &next_ms, &local);
	gboolean queued = FALSE;
	AxisDbConn *conn;
	gboolean ok;

	if (next_ms >= 0) {
		conn = axis_db_pool_acquire(self->pool, error);
		if (conn == NULL)
			return FALSE;
		/* (One that was queued meanwhile comes sooner than this would.) */
		ok = turn_queued(conn, &queued, error) && (queued || queue_turn(conn, turn == 0 ? 1 : 0, next_ms, NULL, error));
		axis_db_pool_release(self->pool, conn);
		if (!ok)
			return FALSE;
	}
	if (!done)
		g_propagate_error(error, g_steal_pointer(&local));
	return done;
}

gboolean
axis_music_soulseek_sweep(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;
	gboolean on = self->downloads != NULL && switched_on(self, AXIS_MUSIC_SETTING_SOULSEEK);
	gboolean queued = FALSE;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_exec(conn, "SELECT EXISTS (SELECT 1 FROM music_soulseek_search WHERE " LIVE
		" OR (slskd_id IS NOT NULL AND deleted_at IS NULL)) OR "
		AXIS_MUSIC_SOULSEEK_FETCHES_LEFT, 0, NULL, &row, error) && turn_queued(conn, &queued, error);
	if (ok && !queued && (on || row_bool(row, 0, 0)))
		ok = axis_music_soulseek_wake(conn, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
}
