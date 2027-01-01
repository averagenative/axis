/*
 * axis-download-conn.c - a connection to one configured download client
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The only place a client's secret is read (through the store) and handed
 * to anything: the HTTP session made for that client's own origin, which
 * sends it only there and blanks it out of every message.
 */

#include "download/axis-download-private.h"

#include <string.h>

#include "axis-version.h"
#include "core/axis-http-blank.h"
#include "db/axis-db-conn.h"

#define USER_AGENT "Axis/" AXIS_VERSION

/* A part of a secret this long is blanked out of a client's words. */
#define SECRET_PART_BYTES 6

/* ── Errors ─────────────────────────────────────────────────────── */

/* The outbound client's error as the layer's; its message (already free
 * of the secret, the cookies and any query) is kept. */
static void
map_error(
	GError  *http,
	GError **error
){
	AxisDownloadError code = AXIS_DOWNLOAD_ERROR_FAILED;

	if (http->domain == AXIS_HTTP_ERROR) {
		switch (http->code) {
		case AXIS_HTTP_ERROR_CONNECT:
		case AXIS_HTTP_ERROR_TIMEOUT:
		case AXIS_HTTP_ERROR_TLS:
			code = AXIS_DOWNLOAD_ERROR_UNREACHABLE;
			break;
		case AXIS_HTTP_ERROR_TOO_LARGE:
			code = AXIS_DOWNLOAD_ERROR_UNREADABLE;
			break;
		case AXIS_HTTP_ERROR_CANCELLED:
			code = AXIS_DOWNLOAD_ERROR_CANCELLED;
			break;
		case AXIS_HTTP_ERROR_CONFIG:
			code = AXIS_DOWNLOAD_ERROR_INVALID;
			break;
		default:
			code = AXIS_DOWNLOAD_ERROR_FAILED;
			break;
		}
	}
	g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, (gint)code, http->message);
}

/* What the client wrote, safe to show: cleaned, then the secret blanked out,
 * and any part of it too, since these are the first bytes only and may end
 * inside it. */
static gchar *
words_to_show(
	const gchar *said,
	const gchar *secret
){
	gchar *text = axis_download_text_clean(said, AXIS_DOWNLOAD_MESSAGE_MAX_CHARS);

	text = axis_http_blank_spaced(text, secret);
	return axis_http_blank_secret(text, secret, SECRET_PART_BYTES, FALSE);
}

gchar *
axis_download_conn_words(
	AxisDownloadConn *conn,
	const gchar      *text
){
	return text != NULL ? words_to_show(text, conn->secret) : NULL;
}

static gboolean
finish(
	AxisDownloadConn  *conn,
	gboolean           ok,
	AxisHttpResponse  *response,
	GError            *local,
	GError           **error
){
	conn->last_status = response->status;
	g_clear_pointer(&conn->last_words, g_free);
	/* (Of a 403 alone: a 400's words are for another reader.) */
	g_strlcpy(conn->last_refusal, response->refusal != NULL && response->status != 400 ? response->refusal : "",
		sizeof(conn->last_refusal));
	if (response->status == 400 && conn->kind->rest_api && response->refusal != NULL)
		conn->last_words = words_to_show(response->refusal, conn->secret);
	if (response->sent)
		conn->sent = TRUE;
	axis_http_response_clear(response);
	if (ok)
		return TRUE;
	/* A 401 or 403 is the secret refused, whatever the kind; but for one whose
	 * API tells the two apart. */
	if (conn->kind->rest_api && conn->last_status == 403 &&
	    g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS))
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_SETUP,
			"it answered 403: as it is set up, it does not let Axis do this");
	else if (g_error_matches(local, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS) &&
	    (conn->last_status == 401 || conn->last_status == 403))
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_AUTH, local->message);
	else
		map_error(local, error);
	g_error_free(local);
	return FALSE;
}

/* @path under the client's base path: the configured prefix and nothing
 * else (it comes from the administrator, was checked when it was saved, and
 * is never changed by an answer).  A kind asks for "/api"; the client
 * served under "/sabnzbd" is asked for "/sabnzbd/api". */
static gchar *
prefixed(
	AxisDownloadConn *conn,
	const gchar      *path
){
	if (conn->base_path == NULL || conn->base_path[0] == '\0')
		return g_strdup(path);
	return g_strconcat(conn->base_path, path, NULL);
}

gboolean
axis_download_conn_post(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar         *content_type,
	GBytes              *body,
	const gchar *const  *headers,
	GBytes             **answer,
	GError             **error
){
	AxisHttpResponse response;
	g_autofree gchar *full = NULL;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(conn != NULL && answer != NULL, FALSE);

	if (conn->session == NULL) {
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID, "a built-in client is asked nothing");
		return FALSE;
	}
	full = prefixed(conn, path);
	ok = axis_http_session_post(conn->session, full, content_type, body, headers, answer, &response, &local);
	return finish(conn, ok, &response, local, error);
}

static gboolean
no_rest(
	AxisDownloadConn *conn,
	GError          **error
){
	if (conn->session != NULL && conn->kind->rest_api)
		return FALSE;
	g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID, "%s is asked by GET and POST alone",
		conn->kind->label);
	return TRUE;
}

gboolean
axis_download_conn_put(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar         *content_type,
	GBytes              *body,
	const gchar *const  *headers,
	GBytes             **answer,
	GError             **error
){
	AxisHttpResponse response;
	g_autofree gchar *full = NULL;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(conn != NULL && answer != NULL, FALSE);

	if (no_rest(conn, error))
		return FALSE;
	full = prefixed(conn, path);
	ok = axis_http_session_put(conn->session, full, content_type, body, headers, answer, &response, &local);
	return finish(conn, ok, &response, local, error);
}

gboolean
axis_download_conn_delete(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar *const  *headers,
	GBytes             **answer,
	GError             **error
){
	AxisHttpResponse response;
	g_autofree gchar *full = NULL;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(conn != NULL && answer != NULL, FALSE);

	if (no_rest(conn, error))
		return FALSE;
	full = prefixed(conn, path);
	ok = axis_http_session_delete(conn->session, full, headers, answer, &response, &local);
	return finish(conn, ok, &response, local, error);
}

gboolean
axis_download_conn_get(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar *const  *headers,
	GBytes             **answer,
	GError             **error
){
	AxisHttpResponse response;
	g_autofree gchar *full = NULL;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(conn != NULL && answer != NULL, FALSE);

	if (conn->session == NULL) {
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID, "a built-in client is asked nothing");
		return FALSE;
	}
	full = prefixed(conn, path);
	ok = axis_http_session_get(conn->session, full, headers, answer, &response, &local);
	return finish(conn, ok, &response, local, error);
}

const gchar *
axis_download_conn_get_secret(AxisDownloadConn *conn)
{
	return conn->secret != NULL && conn->secret[0] != '\0' ? conn->secret : NULL;
}

const gchar *
axis_download_conn_get_username(AxisDownloadConn *conn)
{
	return conn->username != NULL && conn->username[0] != '\0' ? conn->username : NULL;
}

const gchar *
axis_download_conn_get_address(AxisDownloadConn *conn)
{
	return conn->address;
}

guint
axis_download_conn_get_last_status(AxisDownloadConn *conn)
{
	return conn->last_status;
}

const gchar *
axis_download_conn_get_last_refusal(AxisDownloadConn *conn)
{
	return conn->last_refusal;
}

const gchar *
axis_download_conn_get_last_words(AxisDownloadConn *conn)
{
	return conn->last_words;
}

static void
known_ref_free(gpointer data)
{
	AxisDownloadKnownRef *ref = data;

	g_free(ref->client_ref);
	g_free(ref);
}

gboolean
axis_download_conn_get_refs(
	AxisDownloadConn  *conn,
	GPtrArray        **refs,
	GError           **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *client_text = axis_download_int_text(conn->target->info->id);
	const gchar *params[1];
	guint i;

	*refs = NULL;
	params[0] = client_text;
	/* (One that failed and was never sent has no time of its sending.) */
	if (!axis_db_pool_exec(conn->owner->pool, "SELECT client_ref, state, id,"
	        " (extract(epoch FROM created_at) * 1000000)::bigint FROM download"
	        " WHERE client_id = $1::bigint AND client_ref IS NOT NULL"
	        " AND (state IN ('sending', 'queued', 'downloading', 'paused', 'completed')"
	        "  OR (state = 'failed' AND sent_at IS NULL AND finished_at > now() - interval '1 day'))"
	        " ORDER BY id", 1, params, &rows, error))
		return FALSE;
	*refs = g_ptr_array_new_with_free_func(known_ref_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisDownloadKnownRef *ref = g_new0(AxisDownloadKnownRef, 1);

		ref->client_ref = g_strdup(axis_db_result_get_text(rows, i, 0));
		(void)axis_download_state_from_string(axis_db_result_get_text(rows, i, 1), &ref->state);
		ref->settled = TRUE;
		if (ref->state == AXIS_DOWNLOAD_SENDING) {
			gint64 id = 0;
			gint64 created_us = 0;

			axis_db_result_get_int64(rows, i, 2, &id);
			axis_db_result_get_int64(rows, i, 3, &created_us);
			ref->settled = !axis_download_is_sending(conn->owner, id) &&
				g_get_real_time() >= axis_download_settled_at(conn->owner, conn->kind, created_us);
		}
		g_ptr_array_add(*refs, ref);
	}
	return TRUE;
}

gboolean
axis_download_conn_has_session(AxisDownloadConn *conn)
{
	return axis_http_session_n_cookies(conn->session) > 0;
}

void
axis_download_conn_forget_session(AxisDownloadConn *conn)
{
	axis_http_session_forget_cookies(conn->session);
}

const gchar *
axis_download_conn_get_label(AxisDownloadConn *conn)
{
	return conn->label;
}

void
axis_download_conn_set_sent(AxisDownloadConn *conn)
{
	conn->sent = TRUE;
}

void
axis_download_conn_set_list_partial(AxisDownloadConn *conn)
{
	conn->list_partial = TRUE;
}

const gchar *
axis_download_conn_get_category(AxisDownloadConn *conn)
{
	return conn->category;
}

/* ── With a client ──────────────────────────────────────────────── */

static gboolean
load_target(
	AxisDownloads       *self,
	gint64               id,
	AxisDownloadTarget  *target,
	GError             **error
){
	g_autoptr(GPtrArray) clients = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gint64 set_us = 0;
	gboolean ok;

	if (conn == NULL)
		return FALSE;
	ok = axis_download_store_clients(conn, id, &clients, error) &&
		(clients->len == 0 || axis_download_store_secret(conn, id, &target->secret, &set_us, error));
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return FALSE;
	if (clients->len == 0) {
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NOT_FOUND, "there is no such download client");
		return FALSE;
	}
	target->info = g_ptr_array_steal_index(clients, 0);
	target->stamp = MAX(target->info->updated_us, set_us);
	return TRUE;
}

static AxisHttpSession *
session_for(
	AxisDownloads              *self,
	const AxisDownloadTarget   *target,
	const AxisDownloadKindInfo *kind,
	guint                       limit_ms,
	GError                    **error
){
	AxisHttpOrigin origin;
	AxisHttpConfig config;
	AxisHttpSession *session;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *secret_name = g_ascii_strdown(kind->secret_label, -1);

	if (!axis_http_origin_parse(target->info->address, &origin, &problem)) {
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID, "the client's address %s",
			problem != NULL ? problem : "cannot be used");
		return NULL;
	}
	memset(&config, 0, sizeof(config));
	config.origin = &origin;
	/* The kind places the secret itself (a header, a login body); the
	 * session only needs to know it, to blank it out of messages. */
	config.token = target->secret;
	config.accept_untrusted_certificate = target->info->accept_untrusted;
	config.timeout_ms = limit_ms != 0 ? limit_ms : self->tuning.request_timeout_ms != 0 ? self->tuning.request_timeout_ms :
		AXIS_DOWNLOAD_REQUEST_TIMEOUT_MS;
	config.max_bytes = AXIS_DOWNLOAD_MAX_ANSWER_BYTES;
	config.peer = "the download client";
	config.secret_name = secret_name;
	config.user_agent = USER_AGENT;
	config.accept = "application/json";
	/* Bound only with outbound.bind_scope = all (core/axis-outbound.h). */
	config.traffic = AXIS_OUTBOUND_TRAFFIC_DOWNLOAD_CLIENT;
	session = axis_http_session_new(&config, AXIS_HTTP_PURPOSE_DOWNLOAD_CLIENT);
	if (kind->rest_api)
		axis_http_session_allow_rest(session);
	axis_http_origin_clear(&origin);
	return session;
}

/* The client's turn is let go: nothing of the slot is used until it is taken
 * again, since its session may be another call's meanwhile, or be made
 * again. */
static void
let_go(AxisDownloadConn *conn)
{
	if (conn->own_session == NULL)
		axis_http_session_set_cancellable(conn->slot->session, NULL);
	conn->session = NULL;
	g_mutex_unlock(&conn->slot->call);
}

/* The turn again, with the configuration that this call began with: the
 * slot's session while it is still that one's, else one of its own. */
static void
take_again(AxisDownloadConn *conn)
{
	AxisDownloadSlot *slot = conn->slot;

	g_mutex_lock(&slot->call);
	if (conn->own_session != NULL) {
		conn->session = conn->own_session;
	} else if (slot->session != NULL && slot->session_stamp == conn->target->stamp) {
		conn->session = slot->session;
		axis_http_session_set_cancellable(conn->session, conn->cancel);
	} else {
		/* (Its address was read just before: this cannot fail.) */
		conn->own_session = session_for(conn->owner, conn->target, conn->kind, 0, NULL);
		axis_http_session_set_cancellable(conn->own_session, conn->cancel);
		conn->session = conn->own_session;
	}
}

guint
axis_download_conn_wait_ms(
	AxisDownloadConn *conn,
	guint             usual_ms
){
	guint percent = conn->owner->tuning.peer_waits_percent;

	return percent != 0 ? MAX(1, usual_ms / 100 * percent) : usual_ms;
}

gboolean
axis_download_conn_pause(
	AxisDownloadConn  *conn,
	guint              ms,
	GError           **error
){
	GPollFD fd;
	gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
	gboolean cancelled = FALSE;

	g_return_val_if_fail(conn != NULL && conn->session != NULL, FALSE);

	let_go(conn);
	if (!g_cancellable_make_pollfd(conn->cancel, &fd)) {
		/* (No descriptor left: in short steps.) */
		while (!(cancelled = g_cancellable_is_cancelled(conn->cancel)) && g_get_monotonic_time() < end)
			g_usleep(50 * 1000);
	} else {
		while (!(cancelled = g_cancellable_is_cancelled(conn->cancel))) {
			gint64 left = end - g_get_monotonic_time();

			if (left <= 0)
				break;
			g_poll(&fd, 1, (gint)(left / 1000) + 1);
		}
		g_cancellable_release_fd(conn->cancel);
	}
	take_again(conn);
	if (!cancelled)
		return TRUE;
	g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED, "stopped while it waited");
	return FALSE;
}

const gchar *
axis_download_conn_get_downloads_folder(AxisDownloadConn *conn)
{
	return conn->target->info->downloads_folder;
}

gboolean
axis_download_conn_folder_checked(AxisDownloadConn *conn)
{
	return conn->slot->folder_stamp == conn->target->stamp &&
		conn->slot->folder_maps == g_atomic_int_get(&conn->owner->maps_changed);
}

void
axis_download_conn_set_folder_checked(AxisDownloadConn *conn)
{
	conn->slot->folder_stamp = conn->target->stamp;
	conn->slot->folder_maps = g_atomic_int_get(&conn->owner->maps_changed);
}

void
axis_download_conn_set_had_part(AxisDownloadConn *conn)
{
	conn->had_part = TRUE;
}

gboolean
axis_download_conn_post_within(
	AxisDownloadConn    *conn,
	const gchar         *path,
	const gchar         *content_type,
	GBytes              *body,
	const gchar *const  *headers,
	guint                limit_ms,
	GBytes             **answer,
	GError             **error
){
	AxisHttpSession *session;
	AxisHttpResponse response;
	g_autofree gchar *full = NULL;
	GError *local = NULL;
	gboolean ok;

	g_return_val_if_fail(conn != NULL && answer != NULL && limit_ms > 0, FALSE);

	if (conn->session == NULL) {
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID, "a built-in client is asked nothing");
		return FALSE;
	}
	session = session_for(conn->owner, conn->target, conn->kind, limit_ms, error);
	if (session == NULL)
		return FALSE;
	axis_http_session_set_cancellable(session, conn->cancel);
	full = prefixed(conn, path);

	let_go(conn);
	ok = axis_http_session_post(session, full, content_type, body, headers, answer, &response, &local);
	take_again(conn);
	axis_http_session_free(session);
	return finish(conn, ok, &response, local, error);
}

static void
on_cancel(
	GCancellable *source,
	gpointer      user_data
){
	g_cancellable_cancel(G_CANCELLABLE(user_data));
}

gboolean
axis_download_with_client(
	AxisDownloads         *self,
	gint64                 id,
	GCancellable          *cancellable,
	AxisDownloadCallFunc   func,
	gpointer               data,
	gboolean              *sent,
	GError               **error
){
	AxisDownloadTarget target;
	const AxisDownloadKindInfo *kind;
	AxisDownloadSlot *state;
	AxisDownloadConn conn;
	g_autoptr(GCancellable) call_cancel = NULL;
	gulong own_handler = 0;
	gulong caller_handler = 0;
	gboolean ok;

	if (sent != NULL)
		*sent = FALSE;
	if (g_atomic_int_get(&self->stopped)) {
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_CANCELLED, "the daemon is stopping");
		return FALSE;
	}
	memset(&target, 0, sizeof(target));
	if (!load_target(self, id, &target, error))
		return FALSE;
	kind = axis_downloads_find_kind(self, target.info->kind);
	if (kind == NULL) {
		g_set_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID,
			"this version of Axis has no download client kind called %s", target.info->kind);
		axis_download_target_clear(&target);
		return FALSE;
	}

	state = axis_download_slot_get(self, id);
	g_mutex_lock(&state->call);
	/* A built-in kind is not behind an address: it has no session, and its
	 * connection makes no request. */
	if (!kind->builtin && (state->session == NULL || state->session_stamp != target.stamp)) {
		g_clear_pointer(&state->session, axis_http_session_free);
		state->session = session_for(self, &target, kind, 0, error);
		state->session_stamp = target.stamp;
	}
	if (!kind->builtin && state->session == NULL) {
		g_mutex_unlock(&state->call);
		axis_download_slot_unref(state);
		axis_download_target_clear(&target);
		return FALSE;
	}

	/* Either the daemon stopping or the caller (a job) cancels the call. */
	call_cancel = g_cancellable_new();
	own_handler = g_cancellable_connect(self->cancel, G_CALLBACK(on_cancel), call_cancel, NULL);
	if (cancellable != NULL)
		caller_handler = g_cancellable_connect(cancellable, G_CALLBACK(on_cancel), call_cancel, NULL);
	if (state->session != NULL)
		axis_http_session_set_cancellable(state->session, call_cancel);

	memset(&conn, 0, sizeof(conn));
	conn.owner = self;
	conn.kind = kind;
	conn.session = state->session;
	conn.secret = target.secret;
	conn.label = target.info->name;
	conn.base_path = target.info->base_path;
	conn.address = target.info->address;
	conn.username = target.info->username;
	conn.category = target.info->category;
	conn.target = &target;
	conn.slot = state;
	conn.cancel = call_cancel;
	ok = func(self, &target, kind, &conn, data, error);
	if (sent != NULL)
		*sent = conn.sent;

	if (state->session != NULL)
		axis_http_session_set_cancellable(state->session, NULL);
	g_clear_pointer(&conn.own_session, axis_http_session_free);
	g_free(conn.last_words);
	g_cancellable_disconnect(self->cancel, own_handler);
	if (cancellable != NULL)
		g_cancellable_disconnect(cancellable, caller_handler);
	g_mutex_unlock(&state->call);
	axis_download_slot_unref(state);
	axis_download_target_clear(&target);
	return ok;
}
