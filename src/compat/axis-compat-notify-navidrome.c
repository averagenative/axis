/*
 * axis-compat-notify-navidrome.c - telling Navidrome which folder changed,
 * and testing the connection
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Navidrome speaks the Subsonic API.  Axis makes three requests of it:
 * ping and getMusicFolders (to test the connection and to learn its music
 * libraries) and startScan with target=<library id>:<folder> (to have it
 * look at the one folder that changed).  The credential is an API key, when
 * no user name is set, or a user name and a password, which each request
 * carries as Subsonic's token (the MD5 of the password and a salt that Axis
 * picks anew each time) and never as the password itself.
 *
 * Where Navidrome offers OpenSubsonic's formPost extension (asked of
 * getOpenSubsonicExtensions, which takes no credential), a request is a POST
 * whose form body holds the credential (the pinned form request, the one
 * place that sends it, pinned in core/axis-http.c); otherwise a GET, whose
 * address holds it and is blanked out of every message the client writes.
 * Either way the credential goes to the configured address and nowhere
 * else, and is in no log line, no stored row and no message here: an error is
 * told by fixed text and the API's error code, never by what the server
 * wrote.
 *
 * A server that does not answer holds up nothing: every request has the
 * client's deadline, and a batch stops at the first request that fails for
 * the server's sake (it did not answer, or it refused the credential), so
 * that a down server costs one deadline and not one for each folder.  The
 * rows that were not tried wait for the notify layer's next attempt.
 */

#include <string.h>
#include <sys/random.h>

#include "compat/axis-compat-navidrome.h"
#include "compat/axis-compat-notify.h"
#include "compat/axis-compat-private.h"
#include "jobs/axis-job-error.h"
#include "library/axis-library-name.h"

typedef struct
{
	AxisHttpConfig                 config;
	const AxisCompatConnection    *connection;
	AxisCompatNavidromeExtensions  extensions;
	gboolean                       extensions_known;
} Session;

typedef enum
{
	CALL_OK,
	CALL_ITEM,	/* Navidrome answered, and refused this one request */
	CALL_DOWN,	/* it did not answer, or refused the credential: the rest of a batch is not tried */
	CALL_CANCELLED
} CallResult;

/* ── The request ────────────────────────────────────────────────── */

static void
session_open(
	Session                    *s,
	AxisCompat                 *self,
	const AxisCompatConnection *connection,
	GCancellable               *cancellable
){
	memset(s, 0, sizeof(*s));
	s->connection = connection;
	s->config.origin = &connection->address;
	/* The secret is in the form or the query, never in a header; it is
	 * blanked out of every message whatever the request. */
	s->config.token = connection->token;
	s->config.accept_untrusted_certificate = connection->untrusted;
	s->config.timeout_ms = self->tuning.request_timeout_ms;
	s->config.max_bytes = self->tuning.max_body_bytes;
	s->config.cancellable = cancellable;
	s->config.peer = "Navidrome";
	s->config.secret_name = "credential";
	/* Bound only with outbound.bind_scope = all (core/axis-outbound.h). */
	s->config.traffic = AXIS_OUTBOUND_TRAFFIC_MEDIA_SERVER;
}

static gchar *
random_hex(gsize bytes)
{
	guchar raw[16];
	GString *out = g_string_new(NULL);
	gsize i;

	if (bytes > sizeof(raw))
		bytes = sizeof(raw);
	if (getrandom(raw, bytes, 0) != (ssize_t)bytes) {
		for (i = 0; i < bytes; i++)
			raw[i] = (guchar)g_random_int_range(0, 256);
	}
	for (i = 0; i < bytes; i++)
		g_string_append_printf(out, "%02x", raw[i]);
	memset(raw, 0, sizeof(raw));
	return g_string_free(out, FALSE);
}

/* The credential as Subsonic's sign-in carries it: a salt, and the MD5 of
 * the password followed by it, in hexadecimal.  The password is never sent. */
static void
sign_in_token(
	const gchar  *password,
	gchar       **salt,
	gchar       **token
){
	g_autofree gchar *joined = NULL;

	*salt = random_hex(8);
	joined = g_strconcat(password, *salt, NULL);
	*token = g_compute_checksum_for_string(G_CHECKSUM_MD5, joined, -1);
	memset(joined, 0, strlen(joined));
}

static gchar *
query_field(
	const gchar *name,
	const gchar *value
){
	g_autofree gchar *escaped = g_uri_escape_string(value, NULL, FALSE);

	return g_strdup_printf("%s=%s", name, escaped);
}

static const gchar *
endpoint_path(AxisHttpSubsonicCall call)
{
	switch (call) {
	case AXIS_HTTP_SUBSONIC_PING:
		return "/rest/ping";
	case AXIS_HTTP_SUBSONIC_FOLDERS:
		return "/rest/getMusicFolders";
	default:
		return "/rest/startScan";
	}
}

static gchar *
transport_note(const GError *error)
{
	return g_strdup(error != NULL && error->message != NULL ? error->message : "Navidrome did not answer.");
}

/* One request.  *@body is Navidrome's answer on %CALL_OK; *@note says why
 * not otherwise (fixed text, or the client's, never the server's). */
static CallResult
subsonic_call(
	Session              *s,
	AxisHttpSubsonicCall  call,
	const gchar          *target,
	GBytes              **body,
	gchar               **note
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *salt = NULL;
	g_autofree gchar *token = NULL;
	AxisHttpSubsonicForm form;
	AxisCompatNavidromeReply reply;
	g_autoptr(GBytes) answer = NULL;
	gboolean ok;

	*body = NULL;
	*note = NULL;
	memset(&form, 0, sizeof(form));
	if (s->connection->user != NULL) {
		sign_in_token(s->connection->token, &salt, &token);
		form.user = s->connection->user;
		form.token = token;
		form.salt = salt;
	} else {
		form.api_key = s->connection->token;
	}
	form.target = target;
	if (s->extensions.form_post) {
		ok = axis_http_post_subsonic(&s->config, call, &form, &answer, NULL, &error);
	} else {
		g_autoptr(GString) path = g_string_new(endpoint_path(call));
		g_autofree gchar *field = NULL;
		g_autofree gchar *fixed = g_strdup("v=1.16.1&c=axis&f=json");

		g_string_append_c(path, '?');
		if (form.api_key != NULL) {
			field = query_field("apiKey", form.api_key);
			g_string_append(path, field);
		} else {
			g_autofree gchar *u = query_field("u", form.user);
			g_autofree gchar *t = query_field("t", form.token);
			g_autofree gchar *sl = query_field("s", form.salt);

			g_string_append_printf(path, "%s&%s&%s", u, t, sl);
		}
		g_string_append_c(path, '&');
		g_string_append(path, fixed);
		if (target != NULL) {
			g_autofree gchar *t = query_field("target", target);

			g_string_append_c(path, '&');
			g_string_append(path, t);
		}
		ok = axis_http_get(&s->config, path->str, NULL, &answer, &error);
		memset(path->str, 0, path->len);
	}
	if (!ok) {
		if (g_error_matches(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED))
			return CALL_CANCELLED;
		*note = transport_note(error);
		return CALL_DOWN;
	}
	{
		gsize length;
		const gchar *data = g_bytes_get_data(answer, &length);
		g_autofree gchar *problem = NULL;

		memset(&reply, 0, sizeof(reply));
		if (!axis_compat_navidrome_parse_reply(data, length, &reply, &problem)) {
			*note = g_strdup("Navidrome's answer could not be read as a Subsonic answer.");
			return CALL_DOWN;
		}
	}
	if (!reply.ok) {
		*note = axis_compat_navidrome_error_text(reply.error_code);
		ok = axis_compat_navidrome_error_is_credential(reply.error_code);
		axis_compat_navidrome_reply_clear(&reply);
		return ok ? CALL_DOWN : CALL_ITEM;
	}
	axis_compat_navidrome_reply_clear(&reply);
	*body = g_steal_pointer(&answer);
	return CALL_OK;
}

/* Asks which extensions Navidrome offers.  It takes no credential.  A server
 * that does not answer is %CALL_DOWN; one that answers without a list (an
 * older one) offers none. */
static CallResult
probe_extensions(
	Session  *s,
	gchar   **note
){
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GError) error = NULL;
	AxisHttpConfig bare = s->config;

	*note = NULL;
	bare.token = NULL;
	memset(&s->extensions, 0, sizeof(s->extensions));
	if (!axis_http_get(&bare, "/rest/getOpenSubsonicExtensions?v=1.16.1&c=axis&f=json", NULL, &body, &error)) {
		if (g_error_matches(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED))
			return CALL_CANCELLED;
		/* An answer that is not a 2xx: the server is there and does not know
		 * the extensions.  Anything else is a server that is not there. */
		if (!g_error_matches(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS)) {
			*note = transport_note(error);
			return CALL_DOWN;
		}
		return CALL_OK;
	}
	{
		gsize length;
		const gchar *data = g_bytes_get_data(body, &length);
		g_autofree gchar *problem = NULL;

		s->extensions_known = axis_compat_navidrome_parse_extensions(data, length, &s->extensions, &problem);
	}
	return CALL_OK;
}

/* ── What Axis knows about the connection ───────────────────────── */

/* Records that Navidrome answered, or did not, in the state row the notice
 * of a server that is not answering reads. */
static void
record_outcome(
	AxisCompat   *self,
	gboolean      ok,
	const gchar  *note,
	const gchar  *name,
	const gchar  *version
){
	g_autoptr(GError) local = NULL;
	const gchar *params[3];
	AxisDbConn *conn;

	if (!ok) {
		g_autoptr(GError) failure = g_error_new_literal(AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_SERVER,
			note != NULL ? note : "Navidrome did not answer.");

		axis_compat_note_failure(self, AXIS_COMPAT_KIND_NAVIDROME, failure, FALSE);
	}
	conn = axis_db_pool_acquire(self->pool, &local);
	if (conn == NULL)
		return;
	axis_compat_ensure_state(conn, AXIS_COMPAT_KIND_NAVIDROME, NULL);
	params[0] = AXIS_COMPAT_KIND_NAVIDROME;
	params[1] = name;
	params[2] = version;
	if (ok)
		axis_db_conn_exec(conn,
			"UPDATE compat_state SET started_at = coalesce(started_at, now()), last_poll_at = now(),"
			" last_poll_ok_at = now(), last_error = NULL, failures = 0,"
			" server_name = coalesce($2::text, server_name), server_version = coalesce($3::text, server_version)"
			" WHERE server_kind = $1::text", 3, params, NULL, &local);
	else
		axis_db_conn_exec(conn,
			"UPDATE compat_state SET started_at = coalesce(started_at, now()) WHERE server_kind = $1::text",
			1, params, NULL, &local);
	axis_db_pool_release(self->pool, conn);
}

/* Keeps the libraries that Navidrome lists, for the form that maps them to
 * Music folders, and forgets those it no longer lists (with the choices
 * that named them). */
static gboolean
store_libraries(
	AxisCompat *self,
	GPtrArray  *folders,
	GError    **error
){
	g_autoptr(GPtrArray) ids = g_ptr_array_new();
	g_autofree gchar *list = NULL;
	AxisDbConn *conn;
	gboolean ok;
	guint i;

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error);
	for (i = 0; ok && i < folders->len; i++) {
		const AxisCompatNavidromeFolder *folder = g_ptr_array_index(folders, i);
		const gchar *params[2] = { folder->id, folder->name };

		g_ptr_array_add(ids, folder->id);
		ok = axis_db_conn_exec(conn,
			"INSERT INTO navidrome_library (library_id, name) VALUES ($1::text, $2::text)"
			" ON CONFLICT (library_id) DO UPDATE SET name = EXCLUDED.name, seen_at = now()",
			2, params, NULL, error);
	}
	if (ok) {
		const gchar *params[1];

		list = axis_compat_array_literal(ids);
		params[0] = list;
		ok = axis_db_conn_exec(conn, "DELETE FROM navidrome_root WHERE NOT (library_id = ANY ($1::text[]))", 1,
			params, NULL, error) &&
		     axis_db_conn_exec(conn, "DELETE FROM navidrome_library WHERE NOT (library_id = ANY ($1::text[]))", 1,
			params, NULL, error);
	}
	if (ok)
		ok = axis_db_conn_commit(conn, error);
	else
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_compat_navidrome_identity(
	AxisCompat                 *self,
	const AxisCompatConnection *connection,
	GCancellable               *cancellable,
	AxisCompatIdentity         *identity,
	GError                    **error
){
	g_autoptr(GBytes) body = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *note = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *version = NULL;
	AxisCompatNavidromeReply reply;
	g_autoptr(GError) local = NULL;
	Session s;
	CallResult result;
	const gchar *data;
	gsize length;

	session_open(&s, self, connection, cancellable);
	result = probe_extensions(&s, &note);
	if (result == CALL_OK && connection->user == NULL && s.extensions_known && !s.extensions.api_key) {
		/* Nothing is sent that would only be refused. */
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_SERVER,
			"Navidrome does not offer API keys: set the user name of an administrator and use its password as the "
			"credential.");
		return FALSE;
	}
	if (result == CALL_OK)
		result = subsonic_call(&s, AXIS_HTTP_SUBSONIC_PING, NULL, &body, &note);
	if (result == CALL_CANCELLED)
		goto cancelled;
	if (result != CALL_OK) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_SERVER,
			note != NULL ? note : "Navidrome did not answer.");
		record_outcome(self, FALSE, note, NULL, NULL);
		return FALSE;
	}
	data = g_bytes_get_data(body, &length);
	memset(&reply, 0, sizeof(reply));
	if (axis_compat_navidrome_parse_reply(data, length, &reply, NULL))
		version = g_strdup(reply.server_version);
	axis_compat_navidrome_reply_clear(&reply);
	g_clear_pointer(&body, g_bytes_unref);
	result = subsonic_call(&s, AXIS_HTTP_SUBSONIC_FOLDERS, NULL, &body, &note);
	if (result == CALL_CANCELLED)
		goto cancelled;
	if (result != CALL_OK) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_SERVER,
			note != NULL ? note : "Navidrome did not answer.");
		record_outcome(self, FALSE, note, NULL, NULL);
		return FALSE;
	}
	data = g_bytes_get_data(body, &length);
	folders = axis_compat_navidrome_parse_folders(data, length, &problem);
	if (folders == NULL) {
		axis_compat_set_server_error(error, "the music folders request", problem);
		return FALSE;
	}
	if (!store_libraries(self, folders, &local)) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_FAILED,
			"Navidrome answered, but its libraries could not be kept.");
		return FALSE;
	}
	identity->name = g_strdup_printf("Navidrome, with %u music %s", folders->len,
		folders->len == 1 ? "library" : "libraries");
	identity->version = g_steal_pointer(&version);
	record_outcome(self, TRUE, NULL, "Navidrome", identity->version);
	return TRUE;
cancelled:
	g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "cancelled");
	return FALSE;
}

/* ── Telling Navidrome ──────────────────────────────────────────── */

typedef struct
{
	gchar *path;		/* the root's absolute path */
	gchar *library_id;
} RootChoice;

static void
root_choice_free(RootChoice *choice)
{
	g_free(choice->path);
	g_free(choice->library_id);
	g_free(choice);
}

/* The Music folders that have a Navidrome library chosen. */
static gboolean
load_choices(
	AxisCompat  *self,
	GPtrArray  **choices,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	*choices = g_ptr_array_new_with_free_func((GDestroyNotify)root_choice_free);
	if (!axis_db_pool_exec(self->pool,
	        "SELECT CASE WHEN r.rel_path = '' THEN v.path ELSE v.path || '/' || r.rel_path END, n.library_id"
	        " FROM navidrome_root n JOIN library_root r ON r.id = n.root_id JOIN volume v ON v.id = r.volume_id"
	        " WHERE r.media_type = 'music'", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		RootChoice *choice = g_new0(RootChoice, 1);

		choice->path = axis_compat_path_normalize(axis_db_result_get_text(rows, i, 0), NULL);
		choice->library_id = g_strdup(axis_db_result_get_text(rows, i, 1));
		if (choice->path == NULL || !axis_compat_navidrome_id_valid(choice->library_id))
			root_choice_free(choice);
		else
			g_ptr_array_add(*choices, choice);
	}
	return TRUE;
}

/* The library of the longest Music folder that holds @folder. */
static const gchar *
library_for(
	GPtrArray   *choices,
	const gchar *folder
){
	const RootChoice *best = NULL;
	guint i;

	for (i = 0; i < choices->len; i++) {
		const RootChoice *choice = g_ptr_array_index(choices, i);

		if (axis_compat_path_holds(choice->path, folder) && (best == NULL || strlen(choice->path) > strlen(best->path)))
			best = choice;
	}
	return best != NULL ? best->library_id : NULL;
}

gboolean
axis_compat_navidrome_notify(
	AxisCompat                 *self,
	const AxisCompatConnection *connection,
	GCancellable               *cancellable,
	GPtrArray                  *items,
	GError                    **error
){
	g_autoptr(GPtrArray) choices = NULL;
	g_autoptr(GError) local = NULL;
	g_autofree gchar *down = NULL;
	Session s;
	gboolean probed = FALSE;
	gboolean any_sent = FALSE;
	guint i;

	if (!load_choices(self, &choices, &local)) {
		/* The rows wait: nothing is decided about them. */
		for (i = 0; i < items->len; i++) {
			AxisCompatNotifyItem *item = g_ptr_array_index(items, i);

			item->result = AXIS_COMPAT_NOTIFY_FAILED;
			item->note = g_strdup("Axis could not read which Navidrome library holds the folder.");
		}
		return TRUE;
	}
	session_open(&s, self, connection, cancellable);
	for (i = 0; i < items->len; i++) {
		AxisCompatNotifyItem *item = g_ptr_array_index(items, i);
		const gchar *library = library_for(choices, item->folder);
		g_autofree gchar *target = NULL;
		g_autofree gchar *note = NULL;
		g_autoptr(GBytes) body = NULL;
		CallResult result;

		if (library == NULL) {
			item->result = AXIS_COMPAT_NOTIFY_UNMAPPED;
			item->note = g_strdup_printf("No Navidrome library is chosen for the Music folder that holds %s, so "
				"Navidrome was not asked. Choose one on the Media servers page.", item->folder);
			continue;
		}
		if (down != NULL) {
			item->result = AXIS_COMPAT_NOTIFY_FAILED;
			item->note = g_strdup_printf("Not tried: %s", down);
			continue;
		}
		if (!probed) {
			result = probe_extensions(&s, &note);
			probed = TRUE;
			if (result == CALL_CANCELLED)
				goto cancelled;
			if (result == CALL_DOWN) {
				down = g_strdup(note != NULL ? note : "Navidrome did not answer.");
				item->result = AXIS_COMPAT_NOTIFY_FAILED;
				item->note = g_strdup(down);
				continue;
			}
		}
		target = g_strdup_printf("%s:%s", library, item->server_folder);
		result = subsonic_call(&s, AXIS_HTTP_SUBSONIC_SCAN, target, &body, &note);
		if (target != NULL)
			memset(target, 0, strlen(target));
		if (result == CALL_CANCELLED)
			goto cancelled;
		if (result == CALL_OK) {
			item->result = AXIS_COMPAT_NOTIFY_SENT;
			any_sent = TRUE;
			continue;
		}
		item->result = AXIS_COMPAT_NOTIFY_FAILED;
		item->note = g_strdup(note != NULL ? note : "Navidrome did not take it.");
		if (result == CALL_DOWN)
			down = g_strdup(item->note);
	}
	if (down != NULL)
		record_outcome(self, FALSE, down, NULL, NULL);
	else if (any_sent)
		record_outcome(self, TRUE, NULL, NULL, NULL);
	return TRUE;
cancelled:
	g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "cancelled");
	return FALSE;
}
