/*
 * axis-requests-decide.c - deciding a request: approving and placing its
 * title, declining, withdrawing, closing a title, and a person's switches
 * and limits
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A decision is one transaction under the title's lock with the request's
 * row locked: it checks that the request still waits, so of two decisions at
 * the same moment (two administrators, or an approval and a withdrawal)
 * exactly one takes effect and the other is told the request was decided.
 *
 * Placing the title comes after the commit: it adds the title or finds it,
 * monitors the request's seasons (and changes no other), and queues the
 * search.  Two placings of one title wait for each other (a lock of the
 * placing's own, held on one connection for the whole placing); the movies and
 * the TV module work on connections of their own.  It can be run again
 * (axis_requests_try_again()): every step finds what an earlier attempt did.
 * A placing never removes what it added: a series whose season could not be
 * monitored stays, with the seasons monitored so far, the request says why,
 * and "Try adding it again" completes it.
 *
 * A book is not placed after the commit: its module adds it on the decision's
 * own connection (axis_requests_add_book_on()), so an approval that cannot
 * add decides nothing, and there is nothing to try again.
 */

#include "requests/axis-requests-private.h"

#include <string.h>

static gboolean
refuse(
	GError            **error,
	AxisRequestsError   code,
	const gchar        *message
){
	g_set_error_literal(error, AXIS_REQUESTS_ERROR, code, message);
	return FALSE;
}

static gboolean
no_such_request(GError **error)
{
	return refuse(error, AXIS_REQUESTS_ERROR_NOT_FOUND, "there is no such request");
}

typedef struct
{
	gint64          id;
	gint64          title_id;
	AxisRequestKind kind;
} Ref;

/* The request a public identifier names (a random value of 22 characters:
 * anything else names none). */
static gboolean
find_ref(
	AxisDbConn   *conn,
	const gchar  *public_id,
	Ref          *ref,
	GError      **error
){
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { public_id };

	memset(ref, 0, sizeof(*ref));
	if (public_id == NULL || strlen(public_id) != 22 || !g_utf8_validate(public_id, -1, NULL))
		return no_such_request(error);
	if (!axis_db_conn_exec(conn, "SELECT id, title_id, kind FROM request WHERE public_id = $1", 1, params, &result,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return no_such_request(error);
	axis_db_result_get_int64(result, 0, 0, &ref->id);
	axis_db_result_get_int64(result, 0, 1, &ref->title_id);
	return axis_requests_kind_of_row(axis_db_result_get_text(result, 0, 2), &ref->kind, error);
}

/* The request's row locked, inside a transaction with its title locked:
 * its decision, who asked, and whether its title was added and is still
 * there (@placed, optional). */
static gboolean
lock_request(
	AxisDbConn  *conn,
	const Ref   *ref,
	gchar      **decision,
	gint64      *requested_by,
	gboolean    *placed,
	GError     **error
){
	g_autofree gchar *id = axis_requests_int_text(ref->id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { id };

	if (!axis_db_conn_exec(conn, "SELECT decision, coalesce(requested_by, 0),"
	        " added_at IS NOT NULL AND coalesce(movie_id, series_id, book_id) IS NOT NULL FROM request WHERE id = $1::bigint"
	        " FOR UPDATE", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return no_such_request(error);
	*decision = g_strdup(axis_db_result_get_text(result, 0, 0));
	if (requested_by != NULL)
		axis_db_result_get_int64(result, 0, 1, requested_by);
	if (placed != NULL)
		axis_db_result_get_boolean(result, 0, 2, placed);
	return TRUE;
}

/* Runs @body in a transaction on a connection of the pool, and again after
 * a deadlock or a lock not had in time (axis_db_pool_transact()): a body
 * changes the database only, and sets what it hands back afresh. */
typedef gboolean (*Body)(AxisRequests *self, AxisDbConn *conn, gpointer data, GError **error);

typedef struct
{
	AxisRequests *self;
	Body          body;
	gpointer      data;
} Bodied;

static gboolean
body_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Bodied *bodied = data;

	return bodied->body(bodied->self, conn, bodied->data, error);
}

static gboolean
in_transaction(
	AxisRequests  *self,
	const gchar   *what,
	Body           body,
	gpointer       data,
	GError       **error
){
	Bodied bodied;

	bodied.self = self;
	bodied.body = body;
	bodied.data = data;
	return axis_db_pool_transact(self->pool, what, body_work, &bodied, error);
}

/* ── Placing ────────────────────────────────────────────────────── */

static gchar *
sentence(const gchar *message)
{
	g_autofree gchar *clean = NULL;
	glong length;

	if (message == NULL || message[0] == '\0')
		return g_strdup("It could not be added.");
	clean = g_utf8_make_valid(message, -1);
	length = g_utf8_strlen(clean, -1);
	if (length > 400) {
		gchar *end = g_utf8_offset_to_pointer(clean, 400);

		*end = '\0';
	}
	return g_strdup_printf("%c%s%s", g_ascii_toupper(clean[0]), clean + 1, g_str_has_suffix(clean, ".") ? "" : ".");
}

static gboolean
record_placed(
	AxisRequests  *self,
	gint64         request_id,
	AxisRequestKind kind,
	gint64         managed_id,
	const gchar   *problem,
	GError       **error
){
	g_autofree gchar *id = axis_requests_int_text(request_id);
	g_autofree gchar *managed = axis_requests_int_text(managed_id);
	g_autofree gchar *now = axis_requests_int_text(axis_requests_now(self));
	const gchar *params[] = { id, managed, now };
	const gchar *failed[] = { id, problem };

	if (problem != NULL)
		return axis_db_pool_exec(self->pool, "UPDATE request SET add_error = $2 WHERE id = $1::bigint"
			" AND decision = 'approved'", 2, failed, NULL, error);
	/* (The title's row may be gone again by now: then nothing is recorded,
	 * and the request reads as not added until it is tried again.) */
	return axis_db_pool_exec(self->pool, kind == AXIS_REQUEST_SERIES ?
		"UPDATE request SET series_id = (SELECT id FROM series WHERE id = $2::bigint), added_at = "
		AXIS_REQUESTS_TS(3) ", add_error = NULL WHERE id = $1::bigint AND decision = 'approved'"
		" AND EXISTS (SELECT 1 FROM series WHERE id = $2::bigint)" :
		"UPDATE request SET movie_id = (SELECT id FROM movie WHERE id = $2::bigint), added_at = "
		AXIS_REQUESTS_TS(3) ", add_error = NULL WHERE id = $1::bigint AND decision = 'approved'"
		" AND EXISTS (SELECT 1 FROM movie WHERE id = $2::bigint)", 3, params, NULL, error);
}

/* The managed movie or series of a title, 0 for none. */
static gboolean
find_managed(
	AxisRequests    *self,
	AxisRequestKind  kind,
	gint64           title_id,
	gint64          *managed_id,
	GError         **error
){
	const AxisRequestsKindInfo *info = axis_requests_kind_info(kind);
	g_autofree gchar *title = axis_requests_int_text(title_id);
	g_autofree gchar *sql = g_strdup_printf("SELECT id FROM %s WHERE title_id = $1::bigint", info->table);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { title };

	*managed_id = 0;
	if (!axis_db_pool_exec(self->pool, sql, 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) > 0)
		axis_db_result_get_int64(result, 0, 0, managed_id);
	return TRUE;
}

/* Whether @error is the database's (a failure of the attempt itself), not a
 * module's answer about the title. */
static gboolean
is_database_error(const GError *error)
{
	return error != NULL && error->domain == AXIS_DB_ERROR;
}

/* Adds or finds the movie.  *@problem: (transfer full) why it could not be
 * added. */
AxisMovieAvailability
axis_requests_movie_availability(AxisRequests *self)
{
	AxisMovieAvailability availability = AXIS_MOVIE_RELEASED;

	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_MOVIES_SETTING_AVAILABILITY, NULL) != NULL) {
		g_autofree gchar *name = axis_settings_get_string(self->settings, AXIS_MOVIES_SETTING_AVAILABILITY);

		axis_movie_availability_from_name(name, &availability);
	}
	return availability;
}

static gboolean
place_movie(
	AxisRequests  *self,
	gint64         title_id,
	gint64         root_id,
	gint64         profile_id,
	const gchar   *user,
	gint64        *movie_id,
	gboolean      *added,
	gchar        **problem,
	GError       **error
){
	g_autoptr(GError) local = NULL;
	AxisMovieSpec spec;

	if (added != NULL)
		*added = FALSE;
	if (!find_managed(self, AXIS_REQUEST_MOVIE, title_id, movie_id, error))
		return FALSE;
	if (*movie_id != 0)
		return TRUE;
	memset(&spec, 0, sizeof(spec));
	spec.title_id = title_id;
	spec.root_id = root_id;
	spec.profile_id = profile_id;
	spec.monitored = TRUE;
	spec.availability = axis_requests_movie_availability(self);
	spec.search_now = TRUE;
	spec.user = user;
	if (axis_movies_add(self->movies, &spec, movie_id, &local)) {
		if (added != NULL)
			*added = TRUE;
		return TRUE;
	}
	/* Added by someone else in this moment: that one is it. */
	if (g_error_matches(local, AXIS_MOVIES_ERROR, AXIS_MOVIES_ERROR_EXISTS))
		return find_managed(self, AXIS_REQUEST_MOVIE, title_id, movie_id, error);
	if (is_database_error(local)) {
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	*problem = sentence(local->message);
	return TRUE;
}

static gboolean
place_series(
	AxisRequests  *self,
	gint64         title_id,
	gint64         root_id,
	gint64         profile_id,
	const GArray  *seasons,
	const gchar   *user,
	const gchar   *numbering,
	gint64        *series_id,
	gchar        **problem,
	GError       **error
){
	g_autoptr(GError) local = NULL;
	guint i;

	if (!find_managed(self, AXIS_REQUEST_SERIES, title_id, series_id, error))
		return FALSE;
	if (*series_id == 0) {
		AxisTvSpec spec;

		/* With nothing monitored: the request's seasons are monitored next,
		 * and no other. */
		memset(&spec, 0, sizeof(spec));
		spec.title_id = title_id;
		spec.root_id = root_id;
		spec.profile_id = profile_id;
		spec.monitor = AXIS_TV_MONITOR_NONE;
		spec.user = user;
		/* The numbering named for it ("Add it with TMDb's numbering" after
		 * TheTVDB's order could not be had); else the default. */
		spec.source = numbering;
		if (axis_tv_add(self->tv, &spec, series_id, &local)) {
			/* Added: its seasons next. */
		} else if (g_error_matches(local, AXIS_TV_ERROR, AXIS_TV_ERROR_EXISTS)) {
			g_clear_error(&local);
			if (!find_managed(self, AXIS_REQUEST_SERIES, title_id, series_id, error))
				return FALSE;
		} else if (is_database_error(local)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		} else {
			*problem = sentence(local->message);
			return TRUE;
		}
	}
	if (*series_id == 0) {
		*problem = g_strdup("The series could not be added.");
		return TRUE;
	}
	/* Approval widens what is monitored and never narrows it: a season is
	 * only ever switched on here, and the series' folder and profile are its
	 * own.  What fails part-way is left as it is, never removed: the series
	 * may hold another request's seasons, or an administrator's, by now, and
	 * "Try adding it again" completes what is left. */
	for (i = 0; i < seasons->len; i++) {
		if (axis_tv_set_season_monitored(self->tv, *series_id, g_array_index(seasons, gint, i), TRUE, user, &local))
			continue;
		if (is_database_error(local)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		*problem = sentence(local->message);
		*series_id = 0;
		return TRUE;
	}
	for (i = 0; i < seasons->len; i++) {
		g_autoptr(GError) search = NULL;

		/* The scheduler takes what a search not queued here leaves. */
		if (!axis_tv_request_search(self->tv, *series_id, AXIS_TV_SCOPE_SEASON, g_array_index(seasons, gint, i), "added",
		        user, NULL, &search))
			g_debug("requests: a season's search was not queued: %s", search->message);
	}
	return TRUE;
}

/* The placing itself, with the placing's lock of the title held. */
static gboolean
place_locked(
	AxisRequests  *self,
	gint64         request_id,
	const gchar   *numbering,
	gboolean      *added,
	GError       **error
){
	g_autofree gchar *id = axis_requests_int_text(request_id);
	g_autoptr(GArray) seasons = g_array_new(FALSE, FALSE, sizeof(gint));
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *user = NULL;
	g_autofree gchar *problem = NULL;
	const gchar *params[] = { id };
	AxisRequestKind kind = AXIS_REQUEST_MOVIE;
	gint64 title_id = 0;
	gint64 root_id = 0;
	gint64 profile_id = 0;
	gint64 managed_id = 0;
	gboolean placed;

	if (!axis_db_pool_exec(self->pool, "SELECT r.title_id, r.kind, coalesce(r.root_id, 0),"
	        " coalesce(r.quality_profile_id, 0), coalesce(r.decided_by, r.requested_name),"
	        " coalesce((SELECT string_agg(s.season::text, ',' ORDER BY s.season) FROM request_season s"
	        "  WHERE s.request_id = r.id), '') FROM request r WHERE r.id = $1::bigint AND r.decision = 'approved'", 1,
	        params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	axis_db_result_get_int64(result, 0, 0, &title_id);
	if (!axis_requests_kind_of_row(axis_db_result_get_text(result, 0, 1), &kind, error))
		return FALSE;
	/* (Nobody asks for this: a book is added with its request's approval.) */
	if (kind == AXIS_REQUEST_BOOK)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "a book is added when its request is approved");
	axis_db_result_get_int64(result, 0, 2, &root_id);
	axis_db_result_get_int64(result, 0, 3, &profile_id);
	user = g_strdup(axis_db_result_get_text(result, 0, 4));
	axis_requests_parse_list(axis_db_result_get_text(result, 0, 5), FALSE, seasons);
	g_clear_pointer(&result, axis_db_result_free);

	if (!axis_requests_kind_on(self, kind)) {
		problem = g_strdup_printf("The %s module is switched off.", axis_requests_kind_info(kind)->module_name);
	} else {
		/* A title Axis has already needs no folder: it keeps its own. */
		if (!find_managed(self, kind, title_id, &managed_id, error))
			return FALSE;
		if (managed_id == 0 && root_id == 0) {
			problem = g_strdup("The library folder chosen for it no longer exists.");
		} else if (managed_id == 0 && profile_id == 0) {
			problem = g_strdup("The quality profile chosen for it no longer exists.");
		} else {
			placed = kind == AXIS_REQUEST_SERIES ?
				place_series(self, title_id, root_id, profile_id, seasons, user, numbering, &managed_id, &problem,
					error) :
				place_movie(self, title_id, root_id, profile_id, user, &managed_id, NULL, &problem, error);
			if (!placed) {
				/* The database failed in the middle: said at once, for "Try
				 * again", when it can still be written. */
				record_placed(self, request_id, kind, 0, "The database failed while it was being added.", NULL);
				return FALSE;
			}
		}
	}
	if (problem == NULL && managed_id == 0)
		problem = g_strdup("It could not be added.");
	if (!record_placed(self, request_id, kind, managed_id, problem, error))
		return FALSE;
	*added = problem == NULL;
	return TRUE;
}

gboolean
axis_requests_place(
	AxisRequests  *self,
	gint64         request_id,
	gboolean      *added,
	GError       **error
){
	return axis_requests_place_numbered(self, request_id, NULL, added, error);
}

gboolean
axis_requests_place_numbered(
	AxisRequests  *self,
	gint64         request_id,
	const gchar   *numbering,
	gboolean      *added,
	GError       **error
){
	g_autofree gchar *id = axis_requests_int_text(request_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { id };
	AxisDbConn *lock;
	gboolean dummy;
	gboolean ok;
	gint64 title_id = 0;

	if (added == NULL)
		added = &dummy;
	*added = FALSE;
	if (!axis_db_pool_exec(self->pool, "SELECT title_id FROM request WHERE id = $1::bigint AND decision = 'approved'", 1,
	        params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 0)
		return TRUE;
	axis_db_result_get_int64(result, 0, 0, &title_id);
	/* Held until the placing is over, whichever way it ends; the request is
	 * read again under it. */
	lock = axis_requests_lock_placing(self, title_id, error);
	if (lock == NULL)
		return FALSE;
	ok = place_locked(self, request_id, numbering, added, error);
	axis_requests_unlock_placing(self, lock, title_id);
	return ok;
}

/* ── A title decided elsewhere (add-title-api) ────────────────── */

void
axis_request_placed_clear(AxisRequestPlaced *placed)
{
	if (placed == NULL)
		return;
	g_clear_pointer(&placed->seasons, g_array_unref);
	g_clear_pointer(&placed->problem, g_free);
	placed->managed_id = 0;
	placed->added = FALSE;
	placed->searches = 0;
}

gboolean
axis_requests_may_add_decided(
	AxisRequests     *self,
	AxisRequestKind   kind,
	GError          **error
){
	/* The defaults it is placed with are the Requests module's, and so is
	 * the page that closes a title. */
	if (!axis_requests_is_on(self))
		return refuse(error, AXIS_REQUESTS_ERROR_OFF, "the Requests module is switched off");
	if (!axis_requests_kind_on(self, kind)) {
		g_set_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_KIND_OFF, "the %s module is switched off",
			axis_requests_kind_info(kind)->module_name);
		return FALSE;
	}
	return TRUE;
}

gboolean
axis_requests_manages(
	AxisRequests     *self,
	AxisRequestKind   kind,
	const gchar      *provider,
	const gchar      *provider_id,
	gboolean         *managed,
	GError          **error
){
	const AxisRequestsKindInfo *info = axis_requests_kind_info(kind);
	g_autofree gchar *sql = g_strdup_printf("SELECT 1 FROM meta_title t JOIN %s m ON m.title_id = t.id"
		" WHERE t.provider = $1 AND t.provider_id = $2 AND t.kind = $3", info->table);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { provider, provider_id, info->meta_kind };

	*managed = FALSE;
	if (!axis_db_pool_exec(self->pool, sql, 3, params, &result, error))
		return FALSE;
	*managed = axis_db_result_get_n_rows(result) > 0;
	return TRUE;
}

static gboolean
title_closed(
	AxisRequests  *self,
	gint64         title_id,
	gboolean      *closed,
	GError       **error
){
	g_autofree gchar *title = axis_requests_int_text(title_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { title };

	if (!axis_db_pool_exec(self->pool, "SELECT 1 FROM request_closed_title WHERE title_id = $1::bigint", 1, params,
	        &result, error))
		return FALSE;
	*closed = axis_db_result_get_n_rows(result) > 0;
	return TRUE;
}

/* What the module said of a title it did not add: a season that the series
 * does not have, a provider that did not answer and the database's failure
 * fail the call, and anything else is the title's problem. */
static gboolean
module_refused(
	AxisRequestPlaced  *placed,
	GError             *local,
	GError            **error
){
	if (g_error_matches(local, AXIS_TV_ERROR, AXIS_TV_ERROR_NO_SEASON)) {
		g_error_free(local);
		return refuse(error, AXIS_REQUESTS_ERROR_NO_SEASON, "the series has no such season");
	}
	if (g_error_matches(local, AXIS_TV_ERROR, AXIS_TV_ERROR_NO_ORDER_NOW)) {
		refuse(error, AXIS_REQUESTS_ERROR_LATER, local->message);
		g_error_free(local);
		return FALSE;
	}
	if (is_database_error(local)) {
		g_propagate_error(error, local);
		return FALSE;
	}
	placed->problem = sentence(local->message);
	g_error_free(local);
	return TRUE;
}

/* The series of @decided, whose row is @placed's managed_id (0: it has none
 * yet): added with its seasons, or its seasons taken; %FALSE with the
 * module's error.  One transaction either way, so that a series is never left
 * with some of them. */
static gboolean
take_decided(
	AxisRequests              *self,
	const AxisRequestDecided  *decided,
	gint64                     root_id,
	gint64                     profile_id,
	AxisTvTake                *take,
	AxisRequestPlaced         *placed,
	GError                   **error
){
	if (placed->managed_id == 0) {
		g_autoptr(GError) local = NULL;
		AxisTvSpec spec;

		memset(&spec, 0, sizeof(spec));
		spec.title_id = decided->title_id;
		spec.root_id = root_id;
		spec.profile_id = profile_id;
		spec.monitor = AXIS_TV_MONITOR_NONE;
		spec.user = decided->user;
		spec.take = take;
		if (axis_tv_add(self->tv, &spec, &placed->managed_id, &local)) {
			placed->added = TRUE;
			return TRUE;
		}
		placed->managed_id = 0;
		if (!g_error_matches(local, AXIS_TV_ERROR, AXIS_TV_ERROR_EXISTS)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		/* Added by someone else in this moment: that one is it. */
		if (!find_managed(self, AXIS_REQUEST_SERIES, decided->title_id, &placed->managed_id, error))
			return FALSE;
		if (placed->managed_id == 0) {
			g_set_error_literal(error, AXIS_TV_ERROR, AXIS_TV_ERROR_FAILED, "The series could not be added.");
			return FALSE;
		}
	}
	/* No season named for a series Axis has: nothing is asked of it. */
	return decided->seasons == NULL || axis_tv_take_seasons(self->tv, placed->managed_id, take, decided->user, error);
}

/* How often the caller is asked whether more seasons may be taken. */
#define ADMIT_TRIES 3

/* @decided's series placed with at most @admitted seasons taken.  Would more
 * be, nothing is, and the caller is asked about the number that the module
 * found, before it is tried again. */
static gboolean
place_decided_series(
	AxisRequests              *self,
	const AxisRequestDecided  *decided,
	gint64                     root_id,
	gint64                     profile_id,
	guint                      admitted,
	AxisRequestPlaced         *placed,
	GError                   **error
){
	AxisTvTake take = { decided->seasons, admitted, 0, placed->seasons, 0 };
	guint i;

	for (i = 0; ; i++) {
		GError *local = NULL;

		if (take_decided(self, decided, root_id, profile_id, &take, placed, &local)) {
			placed->searches = take.searches;
			return TRUE;
		}
		if (i >= ADMIT_TRIES || !g_error_matches(local, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_ADMITTED))
			return module_refused(placed, local, error);
		g_error_free(local);
		if (decided->admit != NULL && !decided->admit(placed->managed_id == 0 ? 1 : 0, take.needed, decided->admit_data))
			return refuse(error, AXIS_REQUESTS_ERROR_NOT_ADMITTED, "no more may be added now");
		take.admitted = take.needed;
	}
}

/* What placing @decided would add and search for now, as far as it is known
 * before the series is read: with no season named for a new one, how many it
 * has is place_decided_series()'s to find, and @searches is 0.  @placed has
 * a problem when the module refused. */
static gboolean
decided_need(
	AxisRequests              *self,
	const AxisRequestDecided  *decided,
	AxisRequestPlaced         *placed,
	guint                     *titles,
	guint                     *searches,
	GError                   **error
){
	AxisTvTake take = { decided->seasons, 0, 0, NULL, 0 };
	GError *local = NULL;

	*titles = placed->managed_id == 0 ? 1 : 0;
	*searches = 0;
	if (decided->kind == AXIS_REQUEST_MOVIE) {
		*searches = *titles;
		return TRUE;
	}
	if (decided->seasons == NULL)
		return TRUE;
	if (placed->managed_id == 0) {
		*searches = decided->seasons->len;
		return TRUE;
	}
	if (axis_tv_count_take(self->tv, placed->managed_id, &take, searches, &local))
		return TRUE;
	/* The provider may have a season that the series does not yet: read
	 * once, now, and not at the series' next refresh. */
	if (g_error_matches(local, AXIS_TV_ERROR, AXIS_TV_ERROR_NO_SEASON)) {
		g_clear_error(&local);
		if (axis_tv_catch_up(self->tv, placed->managed_id, decided->seasons, &local) &&
		    axis_tv_count_take(self->tv, placed->managed_id, &take, searches, &local))
			return TRUE;
	}
	return module_refused(placed, local, error);
}

/* With the placing's lock of the title held. */
static gboolean
place_decided(
	AxisRequests              *self,
	const AxisRequestDecided  *decided,
	AxisRequestPlaced         *placed,
	GError                   **error
){
	AxisRequestDefaults defaults;
	gint64 root_id = 0;
	gint64 profile_id = 0;
	gboolean closed = FALSE;
	guint titles = 0;
	guint searches = 0;

	if (!title_closed(self, decided->title_id, &closed, error))
		return FALSE;
	if (closed)
		return refuse(error, AXIS_REQUESTS_ERROR_CLOSED, "the title is closed to requests");
	if (!find_managed(self, decided->kind, decided->title_id, &placed->managed_id, error))
		return FALSE;
	if (placed->managed_id == 0) {
		if (!axis_requests_get_defaults(self, &defaults, error))
			return FALSE;
		if (!axis_requests_default_of(&defaults, decided->kind, &root_id, &profile_id))
			return refuse(error, AXIS_REQUESTS_ERROR_PLACEMENT, decided->kind == AXIS_REQUEST_MOVIE ?
				"set a library folder and a quality profile for requested movies" :
				"set a library folder and a quality profile for requested series");
	}
	if (!decided_need(self, decided, placed, &titles, &searches, error))
		return FALSE;
	if (placed->problem != NULL)
		return TRUE;
	if ((titles > 0 || searches > 0) && decided->admit != NULL &&
	    !decided->admit(titles, searches, decided->admit_data))
		return refuse(error, AXIS_REQUESTS_ERROR_NOT_ADMITTED, "no more may be added now");
	if (decided->kind == AXIS_REQUEST_SERIES)
		return place_decided_series(self, decided, root_id, profile_id, searches, placed, error);
	if (placed->managed_id != 0)
		return TRUE;
	if (!place_movie(self, decided->title_id, root_id, profile_id, decided->user, &placed->managed_id, &placed->added,
	        &placed->problem, error))
		return FALSE;
	placed->searches = placed->added ? 1 : 0;
	return TRUE;
}

/* ── A book and an album decided elsewhere (add-title-search-api) ─── */

typedef struct
{
	const AxisRequestDecided *decided;
	AxisRequestPlaced        *placed;
} DecidedBook;

/*
 * The transaction of a book decided elsewhere, under the title's lock: as an
 * approval of a request for it, with nothing that a person was shown, so a
 * book that looks like another is refused and the other is named.  Two books
 * that look alike have a title each, so the lock of the books is taken too:
 * the second of two added at once sees the first.
 */
static gboolean
decided_book_body(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gpointer       data,
	GError       **error
){
	DecidedBook *work = data;
	const AxisRequestDecided *decided = work->decided;
	AxisRequestPlaced *placed = work->placed;
	g_autofree gchar *title = axis_requests_int_text(decided->title_id);
	g_autofree gchar *how = g_strdup_printf("Added through the API: %s.", decided->user);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GArray) mine = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) others = NULL;
	g_autoptr(GHashTable) alike = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *params[] = { title };
	const GPtrArray *found;
	AxisRequestDefaults defaults;
	AxisBooksAdd add;
	gint64 root_id = 0;
	gint64 profile_id = 0;

	if (!axis_requests_lock_title(conn, decided->title_id, error) ||
	    !axis_requests_lock_books(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT (SELECT id FROM book WHERE title_id = $1::bigint),"
	        " EXISTS (SELECT 1 FROM request_closed_title WHERE title_id = $1::bigint)", 1, params, &result, error))
		return FALSE;
	if (!axis_db_result_is_null(result, 0, 0)) {
		/* Managed already: left as it is, stopped or not. */
		axis_db_result_get_int64(result, 0, 0, &placed->managed_id);
		return TRUE;
	}
	{
		gboolean closed = FALSE;

		axis_db_result_get_boolean(result, 0, 1, &closed);
		if (closed)
			return refuse(error, AXIS_REQUESTS_ERROR_CLOSED, "the title is closed to requests");
	}
	if (!axis_requests_defaults_read(self, conn, &defaults, error))
		return FALSE;
	if (!axis_requests_default_of(&defaults, AXIS_REQUEST_BOOK, &root_id, &profile_id))
		return refuse(error, AXIS_REQUESTS_ERROR_PLACEMENT, "set a library folder and a format profile for requested "
			"books");
	g_array_append_val(mine, decided->title_id);
	if (!axis_requests_compared_books(conn, decided->title_id, &others, error) ||
	    !axis_books_find_alike(self->books, conn, mine, others, &alike, error))
		return FALSE;
	found = g_hash_table_lookup(alike, &decided->title_id);
	if (found != NULL && found->len > 0) {
		placed->alike_title_id = ((const AxisBooksAlike *)g_ptr_array_index(found, 0))->title_id;
		return refuse(error, AXIS_REQUESTS_ERROR_SAME_BOOK, "it looks like the same book as another that Axis has "
			"or that is asked for");
	}
	if (decided->admit != NULL && !decided->admit(1, 1, decided->admit_data))
		return refuse(error, AXIS_REQUESTS_ERROR_NOT_ADMITTED, "no more may be added now");
	memset(&add, 0, sizeof(add));
	add.title_id = decided->title_id;
	add.root_id = root_id;
	add.profile_id = profile_id;
	add.monitored = TRUE;
	add.how = how;
	if (axis_books_add_on(self->books, conn, &add, decided->user, &placed->managed_id, &local)) {
		placed->added = TRUE;
		placed->searches = 1;
		return TRUE;
	}
	/* (Books refused it with nothing written: the transaction ends well, and
	 * the caller says why.) */
	if (local->domain == AXIS_BOOKS_ERROR && !is_database_error(local)) {
		placed->managed_id = 0;
		placed->problem = sentence(local->message);
		return TRUE;
	}
	g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

static gboolean
add_decided_book(
	AxisRequests              *self,
	const AxisRequestDecided  *decided,
	AxisRequestPlaced         *placed,
	GError                   **error
){
	g_autoptr(GError) local = NULL;
	DecidedBook work = { decided, placed };
	gint64 managed_id = 0;

	if (!find_managed(self, AXIS_REQUEST_BOOK, decided->title_id, &managed_id, error))
		return FALSE;
	/* Its whole record and a cover first, with no connection held; a
	 * provider that does not answer in time leaves what is stored. */
	if (managed_id == 0 && !axis_books_add_prepare(self->books, 0, decided->title_id, &local)) {
		if (g_error_matches(local, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND) ||
		    g_error_matches(local, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID))
			return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the title is not a book");
		g_debug("requests: a book's record was not read before its add: %s", local->message);
	}
	if (!in_transaction(self, "adding a book decided elsewhere", decided_book_body, &work, error))
		return FALSE;
	if (placed->problem == NULL && placed->managed_id == 0)
		placed->problem = g_strdup("It could not be added.");
	return TRUE;
}

gboolean
axis_requests_add_album_decided(
	AxisRequests           *self,
	gint64                  title_id,
	const gchar            *user,
	AxisRequestsAdmitFunc   admit,
	gpointer                admit_data,
	AxisRequestPlaced      *placed,
	GError                **error
){
	g_autofree gchar *title = axis_requests_int_text(title_id);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) local = NULL;
	const gchar *params[] = { title };
	AxisRequestDefaults defaults;
	AxisMusicAdd add;
	AxisDbConn *lock;
	gboolean ok = FALSE;

	g_return_val_if_fail(self != NULL && placed != NULL, FALSE);

	memset(placed, 0, sizeof(*placed));
	placed->seasons = g_array_new(FALSE, FALSE, sizeof(gint));
	if (!axis_requests_is_on(self))
		return refuse(error, AXIS_REQUESTS_ERROR_OFF, "the Requests module is switched off");
	if (!axis_requests_music_on(self))
		return refuse(error, AXIS_REQUESTS_ERROR_KIND_OFF, "the Music module is switched off");
	lock = axis_requests_lock_placing(self, title_id, error);
	if (lock == NULL)
		return FALSE;
	if (!axis_db_pool_exec(self->pool, "SELECT t.kind = 'album', (SELECT a.id FROM music_album a WHERE a.title_id = t.id)"
	        " FROM meta_title t WHERE t.id = $1::bigint", 1, params, &result, error))
		goto out;
	if (axis_db_result_get_n_rows(result) == 0 || g_strcmp0(axis_db_result_get_text(result, 0, 0), "t") != 0) {
		refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the title is not an album");
		goto out;
	}
	if (!axis_db_result_is_null(result, 0, 1)) {
		/* Music has it: left as it is, Get this album on or off. */
		axis_db_result_get_int64(result, 0, 1, &placed->managed_id);
		ok = TRUE;
		goto out;
	}
	if (!axis_requests_get_defaults(self, &defaults, error))
		goto out;
	if (!defaults.music_ok) {
		refuse(error, AXIS_REQUESTS_ERROR_PLACEMENT, "set a Music folder and a format profile for albums added "
			"through the API");
		goto out;
	}
	if (admit != NULL && !admit(1, 1, admit_data)) {
		refuse(error, AXIS_REQUESTS_ERROR_NOT_ADMITTED, "no more may be added now");
		goto out;
	}
	memset(&add, 0, sizeof(add));
	add.title_id = title_id;
	add.profile_id = defaults.music_profile;
	add.root_id = defaults.music_root;
	add.how = "request";
	if (axis_music_add(self->music, &add, user, &placed->managed_id, &local)) {
		placed->added = TRUE;
		placed->searches = 1;
		ok = TRUE;
	} else if (g_error_matches(local, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS) && placed->managed_id != 0) {
		/* Added by someone else in this moment: that one is it. */
		ok = TRUE;
	} else if (local->domain == AXIS_MUSIC_ERROR) {
		placed->managed_id = 0;
		placed->problem = sentence(local->message);
		ok = TRUE;
	} else {
		g_propagate_error(error, g_steal_pointer(&local));
	}
out:
	axis_requests_unlock_placing(self, lock, title_id);
	if (ok && placed->problem == NULL && placed->managed_id == 0)
		placed->problem = g_strdup("It could not be added.");
	return ok;
}

gboolean
axis_requests_add_decided(
	AxisRequests              *self,
	const AxisRequestDecided  *decided,
	AxisRequestPlaced         *placed,
	GError                   **error
){
	AxisDbConn *lock;
	gboolean ok;

	g_return_val_if_fail(self != NULL && decided != NULL && placed != NULL, FALSE);
	g_return_val_if_fail(decided->kind == AXIS_REQUEST_MOVIE || decided->kind == AXIS_REQUEST_SERIES ||
		decided->kind == AXIS_REQUEST_BOOK, FALSE);

	memset(placed, 0, sizeof(*placed));
	placed->seasons = g_array_new(FALSE, FALSE, sizeof(gint));
	if (!axis_requests_may_add_decided(self, decided->kind, error))
		return FALSE;
	if (decided->kind == AXIS_REQUEST_BOOK)
		return add_decided_book(self, decided, placed, error);
	/* Held until the placing is over, as an approval's is: two adds of one
	 * title, or an add and an approval, wait for each other. */
	lock = axis_requests_lock_placing(self, decided->title_id, error);
	if (lock == NULL)
		return FALSE;
	ok = place_decided(self, decided, placed, error);
	axis_requests_unlock_placing(self, lock, decided->title_id);
	if (ok && placed->problem == NULL && placed->managed_id == 0)
		placed->problem = g_strdup("It could not be added.");
	return ok;
}

/* ── A book, added with the decision ────────────────────────────── */

gboolean
axis_requests_compared_books(
	AxisDbConn  *conn,
	gint64       title_id,
	GArray     **title_ids,
	GError     **error
){
	g_autofree gchar *title = axis_requests_int_text(title_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { title };
	guint i;

	*title_ids = NULL;
	if (!axis_db_conn_exec(conn, "SELECT title_id FROM request WHERE kind = 'book' AND decision IN ('waiting', 'approved')"
	        " AND title_id <> $1::bigint UNION SELECT title_id FROM request_closed_title WHERE kind = 'book'"
	        " AND title_id <> $1::bigint", 1, params, &result, error))
		return FALSE;
	*title_ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 id = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		g_array_append_val(*title_ids, id);
	}
	return TRUE;
}

gboolean
axis_requests_add_book_on(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gint64         title_id,
	gint64         root_id,
	gint64         profile_id,
	const gchar   *admin,
	gint64        *book_id,
	GError       **error
){
	g_autofree gchar *how = admin != NULL ? g_strdup_printf("Added by a request that %s approved.", admin) :
		g_strdup("Added by a request that was approved automatically.");
	g_autoptr(GError) local = NULL;
	AxisBooksAdd add;

	memset(&add, 0, sizeof(add));
	add.title_id = title_id;
	add.root_id = root_id;
	add.profile_id = profile_id;
	add.monitored = TRUE;
	add.how = how;
	add.by_request = TRUE;
	if (axis_books_add_on(self->books, conn, &add, admin, book_id, &local))
		return TRUE;
	/* Managed already: that book is it.  One that a person stopped, or that
	 * has no folder, is looked for again; the folder and the profile that it
	 * has are its own.  Only an administrator does that. */
	if (g_error_matches(local, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_EXISTS) && *book_id != 0) {
		g_autofree gchar *again = NULL;

		if (admin == NULL)
			return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the title changed at this moment; ask again");
		again = g_strdup_printf("Looked for again: %s approved a request for it.", admin);
		g_clear_error(&local);
		if (axis_books_look_again_on(self->books, conn, *book_id, root_id, admin, again, &local))
			return TRUE;
	}
	if (local != NULL && local->domain == AXIS_BOOKS_ERROR) {
		g_set_error_literal(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_INVALID, local->message);
		return FALSE;
	}
	g_propagate_error(error, g_steal_pointer(&local));
	return FALSE;
}

/* ── Approving ──────────────────────────────────────────────────── */

/* A folder given for an approval must be one of the request's kind.  One that
 * does not exist (any more) passes: it is recorded as none, and the request
 * then says that its folder is gone.  (A book's is refused then, by the
 * Books module, as is an import folder's or a Calibre library's.) */
static gboolean
folder_of_kind(
	AxisDbConn       *conn,
	gint64            root_id,
	AxisRequestKind   kind,
	GError          **error
){
	g_autofree gchar *given = axis_requests_int_text(root_id);
	g_autoptr(AxisDbResult) found = NULL;
	const gchar *params[] = { given };

	if (root_id <= 0)
		return TRUE;
	if (!axis_db_conn_exec(conn, "SELECT media_type FROM library_root WHERE id = $1::bigint", 1, params, &found, error))
		return FALSE;
	if (axis_db_result_get_n_rows(found) > 0 &&
	    g_strcmp0(axis_db_result_get_text(found, 0, 0), axis_requests_kind_info(kind)->media) != 0) {
		g_set_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_INVALID, "that library folder is not one for %s",
			axis_requests_kind_info(kind)->many);
		return FALSE;
	}
	return TRUE;
}

typedef struct
{
	const gchar *public_id;
	const gchar *admin;
	gint64       root_id;
	gint64       profile_id;
	gboolean     again;
	Ref          ref;
	const gchar *numbering;	/* a series': "tmdb", or NULL for the default */
	const GArray *seen;	/* (nullable) gint64: the works like the book that @admin was shown */
	gboolean     managed;	/* Books managed the book when the approval began */
} Approval;

/*
 * Whether another work that looks like the same book as @title_id is one that
 * the administrator was not shown: refused then, with the work's name, and
 * nothing is added.  The whole record of a book can come between the page and
 * the approval, or with the approval, and only it names a translation.
 */
static gboolean
check_alike(
	AxisRequests    *self,
	AxisDbConn      *conn,
	const Approval  *approval,
	gint64           title_id,
	GError         **error
){
	g_autoptr(GArray) mine = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) others = NULL;
	g_autoptr(GHashTable) alike = NULL;
	const GPtrArray *found;
	guint i;
	guint j;

	g_array_append_val(mine, title_id);
	if (!axis_requests_compared_books(conn, title_id, &others, error) ||
	    !axis_books_find_alike(self->books, conn, mine, others, &alike, error))
		return FALSE;
	found = g_hash_table_lookup(alike, &title_id);
	for (i = 0; found != NULL && i < found->len; i++) {
		const AxisBooksAlike *one = g_ptr_array_index(found, i);
		gboolean shown = FALSE;

		for (j = 0; !shown && approval->seen != NULL && j < approval->seen->len; j++)
			shown = g_array_index(approval->seen, gint64, j) == one->title_id;
		if (!shown) {
			g_set_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_SAME_BOOK,
				"it looks like the same book as %s; look at the request again, and approve it there to add it all the same",
				one->label);
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * A book that Books manages keeps the folder and the format profile that it
 * has: they are what an approval records, whatever it named, and the book
 * stays there until the transaction ends.  With no folder of its own it gets
 * the approval's.
 */
static gboolean
own_placement(
	AxisDbConn  *conn,
	Approval    *approval,
	gint64      *root_id,
	gint64      *profile_id,
	gboolean    *managed,
	GError     **error
){
	g_autofree gchar *title = axis_requests_int_text(approval->ref.title_id);
	g_autoptr(AxisDbResult) book = NULL;
	const gchar *params[] = { title };
	gint64 own_root = 0;

	if (!axis_db_conn_exec(conn, "SELECT coalesce(root_id, 0), profile_id FROM book WHERE title_id = $1::bigint"
	        " FOR KEY SHARE", 1, params, &book, error))
		return FALSE;
	*managed = axis_db_result_get_n_rows(book) > 0;
	if (!*managed)
		return !approval->managed || refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the book was removed from Books at this "
			"moment; look at the request again");
	axis_db_result_get_int64(book, 0, 0, &own_root);
	axis_db_result_get_int64(book, 0, 1, profile_id);
	if (own_root != 0)
		*root_id = own_root;
	return TRUE;
}

/* The rest of an approval of a book, its request's row locked: the add and
 * the decision, which the caller's transaction commits together. */
static gboolean
approve_book_on(
	AxisRequests    *self,
	AxisDbConn      *conn,
	const Approval  *approval,
	gint64           root_id,
	gint64           profile_id,
	gboolean         managed,
	GError         **error
){
	g_autofree gchar *id = axis_requests_int_text(approval->ref.id);
	g_autofree gchar *now = axis_requests_int_text(axis_requests_now(self));
	g_autofree gchar *root = axis_requests_int_text(root_id);
	g_autofree gchar *profile = axis_requests_int_text(profile_id);
	g_autofree gchar *book = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[6];
	gint64 title_id = 0;
	gint64 book_id = 0;

	params[0] = id;
	if (!axis_db_conn_exec(conn, "SELECT title_id FROM request WHERE id = $1::bigint", 1, params, &row, error))
		return FALSE;
	/* (Its record was joined to another between the look and the lock: the
	 * next press finds it there.) */
	axis_db_result_get_int64(row, 0, 0, &title_id);
	if (title_id != approval->ref.title_id)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the book's record changed at this moment; approve it again");
	if (!managed && !check_alike(self, conn, approval, title_id, error))
		return FALSE;
	if (!axis_requests_add_book_on(self, conn, title_id, root_id, profile_id, approval->admin, &book_id, error))
		return FALSE;
	params[1] = approval->admin;
	params[2] = now;
	params[3] = root;
	params[4] = profile;
	params[5] = book = axis_requests_int_text(book_id);
	return axis_db_conn_exec(conn, "UPDATE request SET decision = 'approved', approved_how = 'admin', decided_by = $2,"
		" decided_at = " AXIS_REQUESTS_TS(3) ", wait_reason = NULL, added_at = " AXIS_REQUESTS_TS(3) ","
		" root_id = $4::bigint, book_profile_id = $5::bigint, book_id = $6::bigint WHERE id = $1::bigint", 6, params, NULL,
		error);
}

static gboolean
approve_body(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gpointer       data,
	GError       **error
){
	Approval *approval = data;
	g_autofree gchar *decision = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *root = NULL;
	g_autofree gchar *profile = NULL;
	g_autofree gchar *now = axis_requests_int_text(axis_requests_now(self));
	const gchar *media = NULL;
	AxisRequestDefaults defaults;
	gint64 default_root = 0;
	gint64 default_profile = 0;
	gint64 root_id = approval->root_id;
	gint64 profile_id = approval->profile_id;
	gboolean placed = FALSE;
	gboolean managed = FALSE;

	if (!find_ref(conn, approval->public_id, &approval->ref, error) ||
	    !axis_requests_lock_title(conn, approval->ref.title_id, error) ||
	    !lock_request(conn, &approval->ref, &decision, NULL, &placed, error))
		return FALSE;
	id = axis_requests_int_text(approval->ref.id);
	media = axis_requests_kind_info(approval->ref.kind)->media;
	if (approval->again) {
		const gchar *params[4];

		if (g_strcmp0(decision, "approved") != 0)
			return refuse(error, AXIS_REQUESTS_ERROR_DECIDED, "the request is not an approved one");
		/* Only a title that was never added, or is gone: what an
		 * administrator changed since was changed on purpose.  (An approved
		 * request for a book always has its book.) */
		if (placed || approval->ref.kind == AXIS_REQUEST_BOOK)
			return refuse(error, AXIS_REQUESTS_ERROR_DECIDED, "its title was added and is still in Axis");
		if (!folder_of_kind(conn, root_id, approval->ref.kind, error) ||
		    !axis_requests_defaults_read(self, conn, &defaults, error))
			return FALSE;
		/* Another folder or profile when given; what the approval had
		 * otherwise, and the defaults where that is gone. */
		params[0] = id;
		params[1] = root = axis_requests_int_text(root_id);
		params[2] = profile = axis_requests_int_text(profile_id);
		params[3] = media;
		if (!axis_db_conn_exec(conn, "UPDATE request SET"
		        " root_id = coalesce((SELECT id FROM library_root WHERE id = $2::bigint AND media_type = $4), root_id),"
		        " quality_profile_id = coalesce((SELECT id FROM quality_profile WHERE id = $3::bigint),"
		        "  quality_profile_id) WHERE id = $1::bigint", 4, params, NULL, error))
			return FALSE;
		g_clear_pointer(&root, g_free);
		g_clear_pointer(&profile, g_free);
		axis_requests_default_of(&defaults, approval->ref.kind, &default_root, &default_profile);
		params[1] = root = axis_requests_int_text(default_root);
		params[2] = profile = axis_requests_int_text(default_profile);
		return axis_db_conn_exec(conn, "UPDATE request SET"
			" root_id = coalesce(root_id, (SELECT id FROM library_root WHERE id = $2::bigint AND media_type = $4)),"
			" quality_profile_id = coalesce(quality_profile_id, (SELECT id FROM quality_profile WHERE id = $3::bigint))"
			" WHERE id = $1::bigint", 4, params, NULL, error);
	}
	if (g_strcmp0(decision, "waiting") != 0)
		return refuse(error, AXIS_REQUESTS_ERROR_DECIDED, "the request was already decided");
	if (approval->ref.kind == AXIS_REQUEST_BOOK &&
	    !own_placement(conn, approval, &root_id, &profile_id, &managed, error))
		return FALSE;
	if (!folder_of_kind(conn, root_id, approval->ref.kind, error))
		return FALSE;
	if (root_id == 0 || profile_id == 0) {
		if (!axis_requests_defaults_read(self, conn, &defaults, error))
			return FALSE;
		axis_requests_default_of(&defaults, approval->ref.kind, &default_root, &default_profile);
		if (root_id == 0)
			root_id = default_root;
		if (profile_id == 0)
			profile_id = default_profile;
	}
	/* Nothing is approved until both are chosen. */
	if (root_id == 0 || profile_id == 0)
		return refuse(error, AXIS_REQUESTS_ERROR_PLACEMENT, managed ? "choose a library folder for it" :
			approval->ref.kind == AXIS_REQUEST_BOOK ? "choose a library folder and a format profile for it" :
			"choose a library folder and a quality profile for it");
	if (approval->ref.kind == AXIS_REQUEST_BOOK)
		return approve_book_on(self, conn, approval, root_id, profile_id, managed, error);
	{
		const gchar *params[] = {
			id, approval->admin, now, root = axis_requests_int_text(root_id),
			profile = axis_requests_int_text(profile_id), media
		};

		/* A folder or a profile that is gone at this moment is recorded as
		 * none: the title is then not added, and the page says why.  (A
		 * default is checked for its kind here, as a folder given above.) */
		return axis_db_conn_exec(conn, "UPDATE request SET decision = 'approved', approved_how = 'admin',"
			" decided_by = $2, decided_at = " AXIS_REQUESTS_TS(3) ", wait_reason = NULL,"
			" root_id = (SELECT id FROM library_root WHERE id = $4::bigint AND media_type = $6),"
			" quality_profile_id = (SELECT id FROM quality_profile WHERE id = $5::bigint)"
			" WHERE id = $1::bigint", 6, params, NULL, error);
	}
}

/*
 * Before the approval of a book, while no connection is held: its module is
 * on, and its whole record is read when its provider answers in time.  A
 * request that is not a book's, or that is not there, is the transaction's to
 * answer.
 */
static gboolean
approve_book_ready(
	AxisRequests  *self,
	Approval      *approval,
	GError       **error
){
	g_autoptr(GError) local = NULL;
	AxisDbConn *conn;
	gint64 managed_id = 0;
	gboolean found;
	Ref ref;

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	found = find_ref(conn, approval->public_id, &ref, error);
	axis_db_pool_release(self->pool, conn);
	if (!found)
		return FALSE;
	if (ref.kind != AXIS_REQUEST_BOOK || approval->again)
		return TRUE;
	if (!axis_requests_kind_on(self, AXIS_REQUEST_BOOK))
		return refuse(error, AXIS_REQUESTS_ERROR_KIND_OFF, "the Books module is switched off, and a book cannot be added "
			"while it is; switch it on to approve the request, or decline it");
	if (!find_managed(self, AXIS_REQUEST_BOOK, ref.title_id, &managed_id, error))
		return FALSE;
	approval->managed = managed_id != 0;
	if (managed_id == 0 && !axis_books_add_prepare(self->books, 0, ref.title_id, &local))
		g_debug("requests: a book's record was not read before its add: %s", local->message);
	return TRUE;
}

static gboolean
approve(
	AxisRequests  *self,
	Approval      *approval,
	gboolean      *added,
	GError       **error
){
	if (approval->admin == NULL || approval->admin[0] == '\0')
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "an approval is an administrator's");
	if (approval->root_id < 0 || approval->profile_id < 0)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "there is no such folder or profile");
	if (!approve_book_ready(self, approval, error) ||
	    !in_transaction(self, "approving a request", approve_body, approval, error))
		return FALSE;
	if (approval->numbering != NULL && approval->ref.kind != AXIS_REQUEST_SERIES)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "a movie has no numbering");
	/* A book was added with the decision. */
	if (approval->ref.kind == AXIS_REQUEST_BOOK) {
		if (added != NULL)
			*added = TRUE;
		return TRUE;
	}
	return axis_requests_place_numbered(self, approval->ref.id, approval->numbering, added, error);
}

gboolean
axis_requests_approve(
	AxisRequests  *self,
	const gchar   *public_id,
	const gchar   *admin,
	gint64         root_id,
	gint64         profile_id,
	gboolean      *added,
	GError       **error
){
	return axis_requests_approve_seen(self, public_id, admin, root_id, profile_id, NULL, added, error);
}

gboolean
axis_requests_approve_seen(
	AxisRequests  *self,
	const gchar   *public_id,
	const gchar   *admin,
	gint64         root_id,
	gint64         profile_id,
	const GArray  *seen,
	gboolean      *added,
	GError       **error
){
	Approval approval = { public_id, admin, root_id, profile_id, FALSE, { 0, 0, AXIS_REQUEST_MOVIE }, NULL, seen, FALSE };

	return approve(self, &approval, added, error);
}

gboolean
axis_requests_try_again(
	AxisRequests  *self,
	const gchar   *public_id,
	const gchar   *admin,
	gint64         root_id,
	gint64         profile_id,
	gboolean      *added,
	GError       **error
){
	return axis_requests_try_again_numbered(self, public_id, admin, root_id, profile_id, NULL, added, error);
}

gboolean
axis_requests_try_again_numbered(
	AxisRequests  *self,
	const gchar   *public_id,
	const gchar   *admin,
	gint64         root_id,
	gint64         profile_id,
	const gchar   *numbering,
	gboolean      *added,
	GError       **error
){
	Approval approval = { public_id, admin, root_id, profile_id, TRUE, { 0, 0, AXIS_REQUEST_MOVIE }, NULL, NULL, FALSE };

	if (numbering != NULL && g_strcmp0(numbering, "tmdb") != 0)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "there is no such numbering");
	approval.numbering = numbering != NULL ? "tmdb" : NULL;
	return approve(self, &approval, added, error);
}

/* ── Declining and closing ──────────────────────────────────────── */

typedef struct
{
	const gchar *public_id;
	const gchar *admin;
	const gchar *reason;
	gboolean     close_title;
} Decline;

static gboolean
close_on(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gint64         title_id,
	const gchar   *admin,
	gboolean      *known,
	GError       **error
){
	g_autofree gchar *title = axis_requests_int_text(title_id);
	g_autofree gchar *now = axis_requests_int_text(axis_requests_now(self));
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { title, admin, now };

	if (!axis_db_conn_exec(conn, "WITH t AS (SELECT id, CASE kind WHEN 'film' THEN 'movie' ELSE kind END AS kind"
	        " FROM meta_title WHERE id = $1::bigint AND kind IN ('film', 'series', 'book')),"
	        " i AS (INSERT INTO request_closed_title (title_id, kind, closed_by, closed_at)"
	        "  SELECT t.id, t.kind, $2, " AXIS_REQUESTS_TS(3) " FROM t ON CONFLICT (title_id) DO NOTHING)"
	        " SELECT count(*) FROM t", 3, params, &result, error))
		return FALSE;
	if (known != NULL) {
		gint64 count = 0;

		axis_db_result_get_int64(result, 0, 0, &count);
		*known = count > 0;
	}
	return TRUE;
}

static gboolean
decline_body(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gpointer       data,
	GError       **error
){
	Decline *decline = data;
	g_autofree gchar *decision = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *now = axis_requests_int_text(axis_requests_now(self));
	const gchar *params[4];
	Ref ref;

	if (!find_ref(conn, decline->public_id, &ref, error) || !axis_requests_lock_title(conn, ref.title_id, error) ||
	    !lock_request(conn, &ref, &decision, NULL, NULL, error))
		return FALSE;
	if (g_strcmp0(decision, "waiting") != 0)
		return refuse(error, AXIS_REQUESTS_ERROR_DECIDED, "the request was already decided");
	params[0] = id = axis_requests_int_text(ref.id);
	params[1] = decline->admin;
	params[2] = now;
	params[3] = decline->reason;
	if (!axis_db_conn_exec(conn, "UPDATE request SET decision = 'declined', decided_by = $2, decided_at = "
	        AXIS_REQUESTS_TS(3) ", decline_reason = $4, wait_reason = NULL WHERE id = $1::bigint", 4, params, NULL, error))
		return FALSE;
	return !decline->close_title || close_on(self, conn, ref.title_id, decline->admin, NULL, error);
}

gboolean
axis_requests_decline(
	AxisRequests  *self,
	const gchar   *public_id,
	const gchar   *admin,
	const gchar   *reason,
	gboolean       close_title,
	GError       **error
){
	g_autofree gchar *clean = reason != NULL && g_utf8_validate(reason, -1, NULL) ? g_strstrip(g_strdup(reason)) : NULL;
	Decline decline = { public_id, admin, clean, close_title };
	const gchar *p;

	if (admin == NULL || admin[0] == '\0')
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "a decline is an administrator's");
	if (clean == NULL || clean[0] == '\0')
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "a decline needs a reason");
	if (g_utf8_strlen(clean, -1) > AXIS_REQUESTS_MAX_REASON)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the reason is longer than 300 characters");
	for (p = clean; *p != '\0'; p = g_utf8_next_char(p)) {
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the reason must be one line of plain text");
	}
	return in_transaction(self, "declining a request", decline_body, &decline, error);
}

gboolean
axis_requests_set_title_closed(
	AxisRequests  *self,
	gint64         title_id,
	gboolean       closed,
	const gchar   *admin,
	GError       **error
){
	g_autofree gchar *title = axis_requests_int_text(title_id);
	const gchar *params[] = { title };
	AxisDbConn *conn;
	gboolean known = FALSE;
	gboolean ok;

	if (!closed)
		return axis_db_pool_exec(self->pool, "DELETE FROM request_closed_title WHERE title_id = $1::bigint", 1, params,
			NULL, error);
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = close_on(self, conn, title_id, admin, &known, error);
	axis_db_pool_release(self->pool, conn);
	if (ok && !known)
		return refuse(error, AXIS_REQUESTS_ERROR_NOT_FOUND, "there is no such title");
	return ok;
}

/* ── Withdrawing ────────────────────────────────────────────────── */

gboolean
axis_requests_withdraw_locked(
	AxisRequests    *self,
	AxisDbConn      *conn,
	gint64           request_id,
	AxisRequestKind  kind,
	gboolean        *handed_over,
	GError         **error
){
	g_autofree gchar *id = axis_requests_int_text(request_id);
	g_autofree gchar *now = axis_requests_int_text(axis_requests_now(self));
	g_autoptr(AxisDbResult) follower = NULL;
	const gchar *params[] = { id };

	if (handed_over != NULL)
		*handed_over = FALSE;
	/* The earliest follower, if they may still log in. */
	if (!axis_db_conn_exec(conn, "SELECT f.user_id, u.username, u.disabled,"
	        " (SELECT count(*) FROM request_season s WHERE s.request_id = f.request_id)"
	        " FROM request_follower f JOIN app_user u ON u.id = f.user_id WHERE f.request_id = $1::bigint"
	        " ORDER BY f.followed_at, f.user_id LIMIT 1", 1, params, &follower, error))
		return FALSE;
	if (axis_db_result_get_n_rows(follower) > 0) {
		const AxisRequestAllowance *allowance;
		AxisRequestQuota quota;
		gint64 follower_id = 0;
		gint64 n_seasons = 0;
		gboolean disabled = TRUE;
		gboolean found = FALSE;
		guint need;

		axis_db_result_get_int64(follower, 0, 0, &follower_id);
		axis_db_result_get_boolean(follower, 0, 2, &disabled);
		axis_db_result_get_int64(follower, 0, 3, &n_seasons);
		need = kind == AXIS_REQUEST_SERIES ? (guint)n_seasons : 1;
		/* Theirs only if they have it left: counted with the person locked,
		 * as a request of their own would be. */
		if (!disabled) {
			if (!axis_requests_lock_person(conn, follower_id, error) ||
			    !axis_requests_quota_on(self, conn, follower_id, &quota, &found, error))
				return FALSE;
			allowance = axis_request_quota_of(&quota, kind);
			if (found && (allowance->unlimited || need <= allowance->left)) {
				g_autofree gchar *user = axis_requests_int_text(follower_id);
				const gchar *take[] = { id, user, axis_db_result_get_text(follower, 0, 1), now };
				const gchar *drop[] = { id, user };

				if (!axis_db_conn_exec(conn, "UPDATE request SET requested_by = $2::bigint, requested_name = $3,"
				        " counted_at = " AXIS_REQUESTS_TS(4) " WHERE id = $1::bigint", 4, take, NULL, error) ||
				    !axis_db_conn_exec(conn, "DELETE FROM request_follower WHERE request_id = $1::bigint"
				        " AND user_id = $2::bigint", 2, drop, NULL, error))
					return FALSE;
				if (handed_over != NULL)
					*handed_over = TRUE;
				return TRUE;
			}
		}
	}
	{
		const gchar *withdraw[] = { id, now };

		return axis_db_conn_exec(conn, "UPDATE request SET decision = 'withdrawn', decided_at = " AXIS_REQUESTS_TS(2)
			", wait_reason = NULL WHERE id = $1::bigint", 2, withdraw, NULL, error);
	}
}

typedef struct
{
	const gchar *public_id;
	gint64       user_id;
	gboolean     handed_over;
} Withdrawal;

static gboolean
withdraw_body(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gpointer       data,
	GError       **error
){
	Withdrawal *withdrawal = data;
	g_autofree gchar *decision = NULL;
	gint64 by = 0;
	Ref ref;

	withdrawal->handed_over = FALSE;
	if (!find_ref(conn, withdrawal->public_id, &ref, error) || !axis_requests_lock_title(conn, ref.title_id, error) ||
	    !lock_request(conn, &ref, &decision, &by, NULL, error))
		return FALSE;
	/* Another person's request: the answer of one that does not exist.  Also
	 * a person's own for a book while Books is off: nobody is told of it. */
	if (by != withdrawal->user_id || withdrawal->user_id == 0 ||
	    (ref.kind == AXIS_REQUEST_BOOK && !axis_requests_kind_on(self, ref.kind)))
		return no_such_request(error);
	if (g_strcmp0(decision, "waiting") != 0)
		return refuse(error, AXIS_REQUESTS_ERROR_DECIDED, "the request is no longer waiting");
	return axis_requests_withdraw_locked(self, conn, ref.id, ref.kind, &withdrawal->handed_over, error);
}

gboolean
axis_requests_withdraw(
	AxisRequests  *self,
	const gchar   *public_id,
	gint64         user_id,
	gboolean      *handed_over,
	GError       **error
){
	Withdrawal withdrawal = { public_id, user_id, FALSE };

	if (!in_transaction(self, "withdrawing a request", withdraw_body, &withdrawal, error))
		return FALSE;
	if (handed_over != NULL)
		*handed_over = withdrawal.handed_over;
	return TRUE;
}

gboolean
axis_requests_unfollow(
	AxisRequests  *self,
	const gchar   *public_id,
	gint64         user_id,
	GError       **error
){
	g_autofree gchar *user = axis_requests_int_text(user_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { public_id, user, axis_requests_kind_on(self, AXIS_REQUEST_BOOK) ? "t" : "f" };

	if (public_id == NULL || strlen(public_id) != 22 || !g_utf8_validate(public_id, -1, NULL))
		return no_such_request(error);
	if (!axis_db_pool_exec(self->pool, "DELETE FROM request_follower f USING request r WHERE r.id = f.request_id"
	        " AND r.public_id = $1 AND f.user_id = $2::bigint AND (r.kind <> 'book' OR $3::boolean)", 3, params, &result,
	        error))
		return FALSE;
	if (axis_db_result_get_affected_rows(result) == 0)
		return no_such_request(error);
	return TRUE;
}

typedef struct
{
	Ref    ref;
	gint64 user_id;
} Gone;

static gboolean
gone_body(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gpointer       data,
	GError       **error
){
	Gone *gone = data;
	g_autofree gchar *decision = NULL;
	gint64 by = 0;

	if (!axis_requests_lock_title(conn, gone->ref.title_id, error) ||
	    !lock_request(conn, &gone->ref, &decision, &by, NULL, error))
		return FALSE;
	/* Decided, or taken over, since it was listed: nothing to do.  (An
	 * account that was deleted left its requests with no one.) */
	if ((by != gone->user_id && by != 0) || g_strcmp0(decision, "waiting") != 0)
		return TRUE;
	return axis_requests_withdraw_locked(self, conn, gone->ref.id, gone->ref.kind, NULL, error);
}

gboolean
axis_requests_account_gone(
	AxisRequests  *self,
	gint64         user_id,
	GError       **error
){
	g_autofree gchar *user = axis_requests_int_text(user_id);
	g_autoptr(AxisDbResult) waiting = NULL;
	const gchar *params[] = { user };
	guint i;

	/* Its own, and those of any account deleted before (the row then names
	 * no one): a deleted account's waiting requests are found here whichever
	 * call comes after the deletion. */
	if (!axis_db_pool_exec(self->pool, "SELECT id, title_id, kind FROM request"
	        " WHERE (requested_by = $1::bigint OR requested_by IS NULL) AND decision = 'waiting' ORDER BY id", 1, params,
	        &waiting, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(waiting); i++) {
		Gone gone;

		memset(&gone, 0, sizeof(gone));
		gone.user_id = user_id;
		axis_db_result_get_int64(waiting, i, 0, &gone.ref.id);
		axis_db_result_get_int64(waiting, i, 1, &gone.ref.title_id);
		if (!axis_requests_kind_of_row(axis_db_result_get_text(waiting, i, 2), &gone.ref.kind, error))
			return FALSE;
		if (!in_transaction(self, "withdrawing the requests of a deleted account", gone_body, &gone, error))
			return FALSE;
	}
	/* Its part in what it follows ends. */
	return axis_db_pool_exec(self->pool, "DELETE FROM request_follower WHERE user_id = $1::bigint", 1, params, NULL,
		error);
}

/* ── A person's switches and limits, and the defaults ───────────── */

gboolean
axis_requests_set_person(
	AxisRequests            *self,
	const AxisRequestPerson *person,
	GError                 **error
){
	g_autofree gchar *id = axis_requests_int_text(person->id);
	g_autofree gchar *movies = person->movies_limit >= 0 ? axis_requests_int_text(person->movies_limit) : NULL;
	g_autofree gchar *seasons = person->seasons_limit >= 0 ? axis_requests_int_text(person->seasons_limit) : NULL;
	g_autofree gchar *books = person->books_limit >= 0 ? axis_requests_int_text(person->books_limit) : NULL;
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = {
		id, person->auto_movies ? "t" : "f", person->auto_series ? "t" : "f", movies, seasons,
		person->keep_books ? "t" : "f", person->auto_books ? "t" : "f", books
	};

	if (person->movies_limit > AXIS_REQUESTS_MAX_LIMIT || person->seasons_limit > AXIS_REQUESTS_MAX_LIMIT ||
	    person->movies_limit < -1 || person->seasons_limit < -1 ||
	    (!person->keep_books && (person->books_limit > AXIS_REQUESTS_MAX_LIMIT || person->books_limit < -1)))
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "a limit is a number from 0 to 1000");
	if (!axis_db_pool_exec(self->pool, "UPDATE app_user SET request_auto_movies = $2::boolean,"
	        " request_auto_series = $3::boolean, request_movies_limit = $4::integer,"
	        " request_seasons_limit = $5::integer,"
	        " request_auto_books = CASE WHEN $6::boolean THEN request_auto_books ELSE $7::boolean END,"
	        " request_books_limit = CASE WHEN $6::boolean THEN request_books_limit ELSE $8::integer END,"
	        " updated_at = now() WHERE id = $1::bigint", 8, params, &result, error))
		return FALSE;
	if (axis_db_result_get_affected_rows(result) == 0)
		return refuse(error, AXIS_REQUESTS_ERROR_NOT_FOUND, "there is no such account");
	return TRUE;
}

gboolean
axis_requests_set_new_account_switches(
	AxisRequests  *self,
	gboolean       movies,
	gboolean       series,
	GError       **error
){
	if (self->settings == NULL ||
	    axis_settings_lookup(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_MOVIES, NULL) == NULL)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the settings are not available");
	return axis_settings_set(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_MOVIES, movies ? "true" : "false", error) &&
		axis_settings_set(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_SERIES, series ? "true" : "false", error);
}

gboolean
axis_requests_set_new_account_books(
	AxisRequests  *self,
	gboolean       books,
	GError       **error
){
	if (self->settings == NULL ||
	    axis_settings_lookup(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_BOOKS, NULL) == NULL)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the settings are not available");
	return axis_settings_set(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_BOOKS, books ? "true" : "false", error);
}

gboolean
axis_requests_set_defaults(
	AxisRequests               *self,
	const AxisRequestDefaults  *defaults,
	GError                    **error
){
	static const gchar *const keys[] = {
		AXIS_REQUESTS_SETTING_MOVIES_ROOT, AXIS_REQUESTS_SETTING_MOVIES_PROFILE, AXIS_REQUESTS_SETTING_SERIES_ROOT,
		AXIS_REQUESTS_SETTING_SERIES_PROFILE, AXIS_REQUESTS_SETTING_BOOKS_ROOT, AXIS_REQUESTS_SETTING_BOOKS_PROFILE,
		AXIS_REQUESTS_SETTING_MUSIC_ROOT, AXIS_REQUESTS_SETTING_MUSIC_PROFILE
	};
	/* (Those kept are checked as 0, and not written.) */
	const gint64 values[] = {
		defaults->movies_root, defaults->movies_profile, defaults->series_root, defaults->series_profile,
		defaults->keep_books ? 0 : defaults->books_root, defaults->keep_books ? 0 : defaults->books_profile,
		defaults->keep_music ? 0 : defaults->music_root, defaults->keep_music ? 0 : defaults->music_profile
	};
	const gboolean kept[] = {
		FALSE, FALSE, FALSE, FALSE, defaults->keep_books, defaults->keep_books, defaults->keep_music,
		defaults->keep_music
	};
	gchar *texts[G_N_ELEMENTS(values)];
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[G_N_ELEMENTS(values)];
	gboolean ok = FALSE;
	gboolean written = TRUE;
	guint i;

	if (self->settings == NULL || axis_settings_lookup(self->settings, keys[0], NULL) == NULL)
		return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "the settings are not available");
	for (i = 0; i < G_N_ELEMENTS(values); i++) {
		if (values[i] < 0)
			return refuse(error, AXIS_REQUESTS_ERROR_INVALID, "there is no such folder or profile");
	}
	for (i = 0; i < G_N_ELEMENTS(values); i++)
		params[i] = texts[i] = axis_requests_int_text(values[i]);
	/* Each one given must be a folder of its kind, or a profile, that exists. */
	if (!axis_db_pool_exec(self->pool, "SELECT"
	        " ($1::bigint = 0 OR EXISTS (SELECT 1 FROM library_root WHERE id = $1::bigint AND media_type = 'movies'))"
	        " AND ($2::bigint = 0 OR EXISTS (SELECT 1 FROM quality_profile WHERE id = $2::bigint))"
	        " AND ($3::bigint = 0 OR EXISTS (SELECT 1 FROM library_root WHERE id = $3::bigint AND media_type = 'tv'))"
	        " AND ($4::bigint = 0 OR EXISTS (SELECT 1 FROM quality_profile WHERE id = $4::bigint))"
	        " AND ($5::bigint = 0 OR EXISTS (SELECT 1 FROM library_root WHERE id = $5::bigint AND media_type = 'books'"
	        "  AND mode IN ('keep', 'handover')))"
	        " AND ($6::bigint = 0 OR EXISTS (SELECT 1 FROM book_profile WHERE id = $6::bigint))"
	        " AND ($7::bigint = 0 OR EXISTS (SELECT 1 FROM library_root WHERE id = $7::bigint AND media_type = 'music'"
	        "  AND mode = 'keep'))"
	        " AND ($8::bigint = 0 OR EXISTS (SELECT 1 FROM music_profile WHERE id = $8::bigint))", G_N_ELEMENTS(values),
	        params, &result, error)) {
		written = FALSE;
	} else {
		axis_db_result_get_boolean(result, 0, 0, &ok);
		if (!ok) {
			refuse(error, AXIS_REQUESTS_ERROR_INVALID, "there is no such folder or profile");
			written = FALSE;
		}
	}
	for (i = 0; written && i < G_N_ELEMENTS(keys); i++) {
		if (!kept[i] && !axis_settings_set(self->settings, keys[i], params[i], error))
			written = FALSE;
	}
	for (i = 0; i < G_N_ELEMENTS(values); i++)
		g_free(texts[i]);
	return written;
}
