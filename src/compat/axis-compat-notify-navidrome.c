/*
 * axis-compat-notify-navidrome.c - telling Navidrome which folders changed,
 * and testing the connection
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Navidrome speaks the Subsonic API.  Axis asks it: getOpenSubsonicExtensions
 * (which takes no credential: which version and extensions it has), ping,
 * getUser (and tokenInfo, for an API key: whether the user is an
 * administrator), getMusicFolders (its libraries), getScanStatus (whether a
 * scan runs) and startScan with a target=<library id>:<folder> for each
 * folder that changed.  The credential is an API key, when no user name is
 * set, or a user name and a password, which each request carries as
 * Subsonic's token (the MD5 of the password and a salt that Axis picks anew
 * each time) and never as the password itself.
 *
 * What a real Navidrome does, measured on 0.66.0 and 0.58.0 (design.md,
 * section 10):
 *
 *  - startScan answers "ok" while a scan runs, and drops the request: the
 *    folders it named are never scanned.  So the folders of a run go in one
 *    request (Navidrome takes "target" more than once), after getScanStatus
 *    says that no scan runs, and a next request waits for that scan to end.
 *  - Navidrome before 0.59.0 ignores "target" and scans every library: Axis
 *    asks nothing of a server that does not say it is Navidrome 0.59.0 or
 *    later (its version is in the answer about the extensions).
 *  - startScan is for administrators: another user gets error 50, which is a
 *    fault of the connection, not of a folder.
 *
 * Where Navidrome offers OpenSubsonic's formPost extension, a request is a
 * POST whose form body holds the credential (the pinned form request, the
 * one place that sends it, pinned in core/axis-http.c).  Without formPost
 * an API key is never sent (it would have to go in an address); a user name
 * and the token of the password go as a GET, whose address is blanked out of
 * every message the client writes.  Either way the credential goes to the
 * configured address and nowhere else, and is in no log line, no stored row
 * and no message here: an error is told by fixed text and the API's error
 * code, never by what the server wrote.
 *
 * A server that does not answer holds up nothing: every request has the
 * client's deadline, and a run stops at the first request that fails for the
 * server's sake (it did not answer, or it refused the credential or the
 * user), so that a down server costs one deadline and not one for each
 * folder.  A folder that Navidrome refuses counts against that folder, and
 * the run goes on, unless several folders in a row are refused.  A run
 * spends at most the tuning's budget on Navidrome; what it did not send waits
 * for the next run.
 */

#include <string.h>
#include <sys/random.h>

#include "compat/axis-compat-navidrome.h"
#include "compat/axis-compat-notify.h"
#include "compat/axis-compat-private.h"
#include "jobs/axis-job-error.h"
#include "library/axis-library-name.h"

/* This many folders refused one after another make the server failing. */
#define REFUSED_IN_A_ROW 3

typedef struct
{
	AxisHttpConfig                 config;
	const AxisCompatConnection    *connection;
	GCancellable                  *cancellable;
	AxisCompatNavidromeExtensions  extensions;
	gboolean                       extensions_known;
	gchar                         *server_type;	/* as the extensions' answer says, cleaned */
	gchar                         *server_version;
} Session;

typedef enum
{
	CALL_OK,
	CALL_ITEM,	/* Navidrome answered, and refused or garbled this one request */
	CALL_DOWN,	/* it did not answer, or refused the credential or the user: nothing else is tried */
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
	s->cancellable = cancellable;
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

static void
session_close(Session *s)
{
	g_clear_pointer(&s->server_type, g_free);
	g_clear_pointer(&s->server_version, g_free);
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

static void
wipe_free(gchar *text)
{
	if (text == NULL)
		return;
	memset(text, 0, strlen(text));
	g_free(text);
}

/* A string that holds the credential or what is made of it: wiped when
 * freed. */
typedef gchar *WipedText;
G_DEFINE_AUTO_CLEANUP_FREE_FUNC(WipedText, wipe_free, NULL)

/* "name=value", the value escaped, appended to @path after "?" or "&". */
static void
query_field(
	GString     *path,
	const gchar *name,
	const gchar *value
){
	g_auto(WipedText) escaped = g_uri_escape_string(value, NULL, FALSE);

	g_string_append_c(path, strchr(path->str, '?') != NULL ? '&' : '?');
	g_string_append(path, name);
	g_string_append_c(path, '=');
	g_string_append(path, escaped);
}

static const gchar *
endpoint_path(AxisHttpSubsonicCall call)
{
	switch (call) {
	case AXIS_HTTP_SUBSONIC_PING:
		return AXIS_HTTP_SUBSONIC_PING_PATH;
	case AXIS_HTTP_SUBSONIC_FOLDERS:
		return AXIS_HTTP_SUBSONIC_FOLDERS_PATH;
	case AXIS_HTTP_SUBSONIC_SCAN_STATUS:
		return AXIS_HTTP_SUBSONIC_STATUS_PATH;
	case AXIS_HTTP_SUBSONIC_USER:
		return AXIS_HTTP_SUBSONIC_USER_PATH;
	case AXIS_HTTP_SUBSONIC_TOKEN_INFO:
		return AXIS_HTTP_SUBSONIC_TOKEN_INFO_PATH;
	default:
		return AXIS_HTTP_SUBSONIC_SCAN_PATH;
	}
}

static gchar *
transport_note(const GError *error)
{
	return g_strdup(error != NULL && error->message != NULL ? error->message : "Navidrome did not answer.");
}

/* Whether a failure of the client means that the server did not answer (or
 * would not take the request at all), rather than that it answered this one
 * request with an error. */
static gboolean
not_answered(const GError *error)
{
	return !g_error_matches(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS) &&
	       !g_error_matches(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_TOO_LARGE) &&
	       !g_error_matches(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG);
}

/* One request.  *@body is Navidrome's answer on %CALL_OK; *@note says why
 * not otherwise (fixed text, or the client's, never the server's), and
 * *@code is the API's error code when it answered with one (else 0).
 * @targets is for the scan, @username for getUser. */
static CallResult
subsonic_call(
	Session              *s,
	AxisHttpSubsonicCall  call,
	const gchar *const   *targets,
	const gchar          *username,
	GBytes              **body,
	gchar               **note,
	gint                 *code
){
	g_autoptr(GError) error = NULL;
	g_auto(WipedText) salt = NULL;
	g_auto(WipedText) token = NULL;
	AxisHttpSubsonicForm form;
	AxisCompatNavidromeReply reply;
	g_autoptr(GBytes) answer = NULL;
	gboolean ok;
	guint i;

	*body = NULL;
	*note = NULL;
	if (code != NULL)
		*code = 0;
	memset(&form, 0, sizeof(form));
	if (s->connection->user != NULL) {
		sign_in_token(s->connection->token, &salt, &token);
		form.user = s->connection->user;
		form.token = token;
		form.salt = salt;
	} else {
		form.api_key = s->connection->token;
	}
	form.targets = targets;
	form.username = username;
	if (s->extensions.form_post) {
		ok = axis_http_post_subsonic(&s->config, call, &form, &answer, NULL, &error);
	} else if (form.api_key != NULL) {
		/* An API key would have to go in an address, where Navidrome's log and
		 * a proxy's keep it: it is never sent so.  (The guard of the test and
		 * of the job says so before; this is the last line.) */
		*note = g_strdup("This Navidrome does not take requests as a form, so Axis does not send it the API key.");
		return CALL_DOWN;
	} else {
		/* The user name and the token alone, as Subsonic's sign-in defines it;
		 * the password itself never.  The address is blanked out of every
		 * message the client writes, and wiped here. */
		g_autoptr(GString) path = g_string_new(endpoint_path(call));

		query_field(path, "u", form.user);
		query_field(path, "t", form.token);
		query_field(path, "s", form.salt);
		query_field(path, "v", "1.16.1");
		query_field(path, "c", "axis");
		query_field(path, "f", "json");
		for (i = 0; targets != NULL && targets[i] != NULL; i++)
			query_field(path, "target", targets[i]);
		if (username != NULL)
			query_field(path, "username", username);
		ok = axis_http_get(&s->config, path->str, NULL, &answer, &error);
		memset(path->str, 0, path->len);
	}
	if (!ok) {
		if (g_error_matches(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED))
			return CALL_CANCELLED;
		*note = transport_note(error);
		return not_answered(error) ? CALL_DOWN : CALL_ITEM;
	}
	{
		gsize length;
		const gchar *data = g_bytes_get_data(answer, &length);
		g_autofree gchar *problem = NULL;

		memset(&reply, 0, sizeof(reply));
		if (!axis_compat_navidrome_parse_reply(data, length, &reply, &problem)) {
			*note = g_strdup("Navidrome's answer could not be read as a Subsonic answer.");
			return CALL_ITEM;
		}
	}
	if (!reply.ok) {
		gint failed = reply.error_code;

		*note = axis_compat_navidrome_error_text(failed);
		if (code != NULL)
			*code = failed;
		axis_compat_navidrome_reply_clear(&reply);
		/* A refused credential, or a user who may not do this, fails every
		 * request alike: the connection is at fault, not one folder. */
		return axis_compat_navidrome_error_is_credential(failed) || failed == 50 ? CALL_DOWN : CALL_ITEM;
	}
	axis_compat_navidrome_reply_clear(&reply);
	*body = g_steal_pointer(&answer);
	return CALL_OK;
}

/* Asks which version and which extensions Navidrome has.  It takes no
 * credential.  A server that does not answer is %CALL_DOWN; one that answers
 * without a list (an older one) offers none, and says no version. */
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
	s->extensions_known = FALSE;
	g_clear_pointer(&s->server_type, g_free);
	g_clear_pointer(&s->server_version, g_free);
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
		AxisCompatNavidromeReply reply;

		s->extensions_known = axis_compat_navidrome_parse_extensions(data, length, &s->extensions, &problem);
		memset(&reply, 0, sizeof(reply));
		if (axis_compat_navidrome_parse_reply(data, length, &reply, NULL)) {
			s->server_type = g_steal_pointer(&reply.server_type);
			s->server_version = g_steal_pointer(&reply.server_version);
		}
		axis_compat_navidrome_reply_clear(&reply);
	}
	return CALL_OK;
}

/* What makes Axis send nothing with the credential to this server: a
 * sentence for the person, or %NULL when it may be asked.  The same guard
 * for the test of the connection and for the job. */
static gchar *
connection_guard(const Session *s)
{
	guint numbers[3];

	if (g_strcmp0(s->server_type, "navidrome") != 0)
		return g_strdup("This server does not say that it is Navidrome, so Axis does not know how it takes a scan of "
			"one folder, and asks it nothing. Check the address.");
	if (!axis_compat_navidrome_version_parse(s->server_version, numbers))
		return g_strdup("Navidrome did not say which version it is. Axis needs Navidrome "
			AXIS_COMPAT_NAVIDROME_MIN_VERSION " or later, the first that scans one folder when asked.");
	if (!axis_compat_navidrome_version_ok(s->server_type, s->server_version))
		return g_strdup_printf("This Navidrome is version %u.%u.%u, which scans every library when it is asked for "
			"one folder. Axis needs Navidrome " AXIS_COMPAT_NAVIDROME_MIN_VERSION " or later: update Navidrome, then "
			"test again.", numbers[0], numbers[1], numbers[2]);
	if (s->connection->user == NULL && !s->extensions.api_key)
		return g_strdup("Navidrome does not offer API keys: set the user name of an administrator and use its "
			"password as the credential.");
	if (s->connection->user == NULL && !s->extensions.form_post)
		return g_strdup("This Navidrome does not take requests as a form, so its API key would have to go in an "
			"address, where its log and a proxy's keep it. Update Navidrome, or set the user name of an "
			"administrator and use its password, which Axis sends only as Subsonic's token.");
	return NULL;
}

/* ── What Axis knows about the connection ───────────────────────── */

/* Records that Navidrome answered, or did not, in the state row the notice
 * of a server that is not answering reads: a failure keeps when the failures
 * in a row began (failing_since), which the notice measures from. */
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
			" last_poll_ok_at = now(), last_error = NULL, failures = 0, failing_since = NULL,"
			" server_name = coalesce($2::text, server_name), server_version = coalesce($3::text, server_version)"
			" WHERE server_kind = $1::text", 3, params, NULL, &local);
	else
		axis_db_conn_exec(conn,
			"UPDATE compat_state SET started_at = coalesce(started_at, now()),"
			" failing_since = coalesce(failing_since, now()) WHERE server_kind = $1::text",
			1, params, NULL, &local);
	axis_db_pool_release(self->pool, conn);
}

/* Keeps the libraries that Navidrome lists (never none: the parser refuses
 * an answer without them), for the form that maps them to Music folders, and
 * forgets those it no longer lists (with the choices that named them). */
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

	g_return_val_if_fail(folders->len > 0, FALSE);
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

/* Whether the user Axis signs in as is an administrator, as startScan needs:
 * getUser of the configured user, or, for an API key, of the user that
 * tokenInfo names.  %CALL_ITEM, with *@note, when it is not (or Navidrome
 * does not say). */
static CallResult
check_administrator(
	Session  *s,
	gchar   **note
){
	g_autoptr(GBytes) body = NULL;
	g_autofree gchar *owner = NULL;
	g_autofree gchar *problem = NULL;
	CallResult result;
	gboolean admin = FALSE;
	const gchar *data;
	gsize length;

	*note = NULL;
	if (s->connection->user == NULL) {
		result = subsonic_call(s, AXIS_HTTP_SUBSONIC_TOKEN_INFO, NULL, NULL, &body, note, NULL);
		if (result != CALL_OK)
			return result;
		data = g_bytes_get_data(body, &length);
		if (!axis_compat_navidrome_parse_token_info(data, length, &owner, &problem)) {
			*note = g_strdup("Navidrome did not say whose API key it is, so Axis cannot tell whether that user is an "
				"administrator.");
			return CALL_ITEM;
		}
		g_clear_pointer(&body, g_bytes_unref);
	}
	result = subsonic_call(s, AXIS_HTTP_SUBSONIC_USER, NULL, owner != NULL ? owner : s->connection->user, &body, note,
		NULL);
	if (result != CALL_OK)
		return result;
	data = g_bytes_get_data(body, &length);
	if (!axis_compat_navidrome_parse_user(data, length, &admin, &problem)) {
		*note = g_strdup("Navidrome did not say whether the user Axis signs in as is an administrator.");
		return CALL_ITEM;
	}
	if (admin)
		return CALL_OK;
	/* The user's name is Axis's own setting, never the server's text. */
	if (s->connection->user != NULL)
		*note = g_strdup_printf("Navidrome's user %s is not an administrator, so Navidrome would refuse every scan. In "
			"Navidrome, open Users, turn on that user's administrator switch, then test again.", s->connection->user);
	else
		*note = g_strdup("The user that this API key belongs to is not an administrator in Navidrome, so Navidrome "
			"would refuse every scan. In Navidrome, open Users, turn on that user's administrator switch, then test "
			"again.");
	return CALL_ITEM;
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
	g_autoptr(GError) local = NULL;
	Session s;
	CallResult result;
	const gchar *data;
	gsize length;

	session_open(&s, self, connection, cancellable);
	result = probe_extensions(&s, &note);
	if (result == CALL_OK) {
		/* Nothing with the credential goes to a server that cannot be used:
		 * too old, not Navidrome, or one that would need the key in an
		 * address. */
		note = connection_guard(&s);
		if (note != NULL)
			result = CALL_DOWN;
	}
	if (result == CALL_OK) {
		version = g_strdup(s.server_version);
		result = subsonic_call(&s, AXIS_HTTP_SUBSONIC_PING, NULL, NULL, &body, &note, NULL);
	}
	g_clear_pointer(&body, g_bytes_unref);
	/* startScan is for administrators: a user who is not one fails here,
	 * plainly, and not later at every scan. */
	if (result == CALL_OK)
		result = check_administrator(&s, &note);
	if (result == CALL_OK)
		result = subsonic_call(&s, AXIS_HTTP_SUBSONIC_FOLDERS, NULL, NULL, &body, &note, NULL);
	if (result == CALL_OK) {
		data = g_bytes_get_data(body, &length);
		folders = axis_compat_navidrome_parse_folders(data, length, &problem);
		/* An "ok" without a list is not a server with no libraries: the
		 * choices made for them stay. */
		if (folders == NULL) {
			note = g_strdup("Navidrome answered without its libraries.");
			result = CALL_ITEM;
		}
	}
	session_close(&s);
	if (result == CALL_CANCELLED) {
		g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "cancelled");
		return FALSE;
	}
	if (result != CALL_OK) {
		g_set_error_literal(error, AXIS_COMPAT_ERROR, AXIS_COMPAT_ERROR_SERVER,
			note != NULL ? note : "Navidrome did not answer.");
		record_outcome(self, FALSE, note, NULL, NULL);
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

typedef enum
{
	IDLE_YES,
	IDLE_BUSY,	/* still scanning when the time was up */
	IDLE_DOWN,
	IDLE_CANCELLED
} IdleResult;

/* Sleeps @ms, or less when cancelled.  %FALSE when cancelled. */
static gboolean
nap(
	GCancellable *cancellable,
	guint         ms
){
	while (ms > 0) {
		guint step = MIN(ms, 50u);

		if (cancellable != NULL && g_cancellable_is_cancelled(cancellable))
			return FALSE;
		g_usleep((gulong)step * 1000);
		ms -= step;
	}
	return cancellable == NULL || !g_cancellable_is_cancelled(cancellable);
}

/* Waits until Navidrome says that no scan runs, at the latest until @until
 * (monotonic): a startScan sent while one runs would be dropped.  It asks
 * again after 100 ms, then twice as long each time, up to @poll_ms. */
static IdleResult
wait_until_idle(
	Session  *s,
	gint64    until,
	guint     poll_ms,
	gchar   **note
){
	guint wait = MIN(100u, poll_ms);

	*note = NULL;
	for (;;) {
		g_autoptr(GBytes) body = NULL;
		g_autofree gchar *problem = NULL;
		CallResult result = subsonic_call(s, AXIS_HTTP_SUBSONIC_SCAN_STATUS, NULL, NULL, &body, note, NULL);
		gboolean scanning = FALSE;
		gsize length;
		const gchar *data;
		gint64 left;

		if (result == CALL_CANCELLED)
			return IDLE_CANCELLED;
		/* No folder to blame: whatever stops the question stops the run. */
		if (result != CALL_OK)
			return IDLE_DOWN;
		data = g_bytes_get_data(body, &length);
		if (!axis_compat_navidrome_parse_scan_status(data, length, &scanning, &problem)) {
			*note = g_strdup("Navidrome did not say whether it is scanning.");
			return IDLE_DOWN;
		}
		if (!scanning)
			return IDLE_YES;
		left = (until - g_get_monotonic_time()) / 1000;
		if (left <= 0)
			return IDLE_BUSY;
		if (!nap(s->cancellable, (guint)MIN((gint64)wait, left)))
			return IDLE_CANCELLED;
		wait = MIN(wait * 2, poll_ms);
	}
}

typedef struct
{
	AxisCompatNotifyItem *item;
	gchar                *target;	/* "<library id>:<folder as Navidrome sees it>" */
} Pending;

static void
pending_clear(Pending *p)
{
	wipe_free(p->target);
	p->target = NULL;
}

static void
mark(
	AxisCompatNotifyItem   *item,
	AxisCompatNotifyResult  result,
	const gchar            *note
){
	item->result = result;
	g_free(item->note);
	item->note = note != NULL ? g_strdup(note) : NULL;
}

/* What a folder that Navidrome refused is told. */
static gchar *
refusal_note(
	gint         code,
	const gchar *note
){
	if (code == 70)
		return g_strdup("Navidrome has no library of the one chosen for this folder's Music folder. On the Media "
			"servers page, test the connection, then choose its library again.");
	return g_strdup(note != NULL ? note : "Navidrome did not take it.");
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
	g_autoptr(GArray) pending = g_array_new(FALSE, TRUE, sizeof(Pending));
	g_autofree gchar *down = NULL;
	g_autofree gchar *note = NULL;
	Session s;
	CallResult result;
	gint64 started = g_get_monotonic_time();
	gint64 budget_end = started + (gint64)self->tuning.navidrome_budget_ms * 1000;
	gboolean any_sent = FALSE;
	gboolean one_at_a_time = FALSE;
	gboolean first_wait = TRUE;
	gboolean tried = FALSE;
	guint refused = 0;
	guint next = 0;
	guint i;

	g_array_set_clear_func(pending, (GDestroyNotify)pending_clear);
	if (!load_choices(self, &choices, &local)) {
		/* The rows wait: nothing is decided about them. */
		for (i = 0; i < items->len; i++)
			mark(g_ptr_array_index(items, i), AXIS_COMPAT_NOTIFY_FAILED,
				"Axis could not read which Navidrome library holds the folder.");
		return TRUE;
	}
	for (i = 0; i < items->len; i++) {
		AxisCompatNotifyItem *item = g_ptr_array_index(items, i);
		const gchar *library = library_for(choices, item->folder);
		Pending p;

		if (library == NULL) {
			g_autofree gchar *text = g_strdup_printf("No Navidrome library is chosen for the Music folder that holds "
				"%s, so Navidrome was not asked. Choose one on the Media servers page.", item->folder);

			mark(item, AXIS_COMPAT_NOTIFY_UNMAPPED, text);
			continue;
		}
		p.item = item;
		p.target = g_strdup_printf("%s:%s", library, item->server_folder);
		g_array_append_val(pending, p);
	}
	if (pending->len == 0)
		return TRUE;

	session_open(&s, self, connection, cancellable);
	result = probe_extensions(&s, &note);
	if (result == CALL_CANCELLED)
		goto cancelled;
	if (result == CALL_OK) {
		/* The test of the connection's guard: nothing goes to a server that
		 * cannot be used. */
		g_free(note);
		note = connection_guard(&s);
	}
	if (note != NULL)
		down = g_steal_pointer(&note);

	while (down == NULL && next < pending->len) {
		const gchar *targets[AXIS_HTTP_SUBSONIC_MAX_TARGETS + 1];
		g_autoptr(GBytes) body = NULL;
		IdleResult idle;
		gint code = 0;
		guint n;

		if (g_get_monotonic_time() >= budget_end) {
			for (; next < pending->len; next++)
				mark(g_array_index(pending, Pending, next).item, AXIS_COMPAT_NOTIFY_DEFERRED,
					"Not sent in this run: the time Axis gives Navidrome in one run was up. It is sent at a "
					"later run.");
			break;
		}
		/* A startScan sent while a scan runs is dropped by Navidrome, with an
		 * "ok": wait for no scan.  A scan that ran when the run began is not
		 * Axis's, and may be long: it is waited for briefly. */
		idle = wait_until_idle(&s, first_wait ? MIN(budget_end, started +
			(gint64)self->tuning.navidrome_busy_wait_ms * 1000) : budget_end, self->tuning.navidrome_poll_ms, &note);
		first_wait = FALSE;
		if (idle == IDLE_CANCELLED)
			goto cancelled;
		if (idle == IDLE_DOWN) {
			down = g_strdup(note != NULL ? note : "Navidrome did not answer.");
			break;
		}
		g_clear_pointer(&note, g_free);
		if (idle == IDLE_BUSY) {
			for (; next < pending->len; next++)
				mark(g_array_index(pending, Pending, next).item, AXIS_COMPAT_NOTIFY_DEFERRED,
					"Not sent yet: Navidrome was scanning, and it drops a request for a scan while one runs. It "
					"is sent at a later run.");
			break;
		}
		/* The folders that are left, in one request where Navidrome took the
		 * last one; one at a time once it refused a request of several, so
		 * that a refusal counts against its own folder. */
		n = one_at_a_time ? 1 : MIN(pending->len - next, (guint)AXIS_HTTP_SUBSONIC_MAX_TARGETS);
		for (i = 0; i < n; i++)
			targets[i] = g_array_index(pending, Pending, next + i).target;
		targets[n] = NULL;
		result = subsonic_call(&s, AXIS_HTTP_SUBSONIC_SCAN, targets, NULL, &body, &note, &code);
		if (result == CALL_CANCELLED)
			goto cancelled;
		if (result == CALL_OK) {
			for (i = 0; i < n; i++)
				mark(g_array_index(pending, Pending, next + i).item, AXIS_COMPAT_NOTIFY_SENT, NULL);
			next += n;
			any_sent = TRUE;
			refused = 0;
			g_clear_pointer(&note, g_free);
			continue;
		}
		if (result == CALL_DOWN) {
			/* The folders of this request were tried, and failed with it. */
			down = g_steal_pointer(&note);
			for (i = 0; i < n; i++)
				mark(g_array_index(pending, Pending, next + i).item, AXIS_COMPAT_NOTIFY_FAILED, down);
			next += n;
			tried = TRUE;
			break;
		}
		/* Refused.  A request of several folders is sent again a folder at a
		 * time (no try counted): which folder it was is not known. */
		if (n > 1) {
			one_at_a_time = TRUE;
			g_clear_pointer(&note, g_free);
			continue;
		}
		{
			g_autofree gchar *why = refusal_note(code, note);

			mark(g_array_index(pending, Pending, next).item, AXIS_COMPAT_NOTIFY_FAILED, why);
			next++;
			if (++refused >= REFUSED_IN_A_ROW) {
				down = g_strdup_printf("Navidrome refused %u folders in a row: %s", refused, why);
				tried = TRUE;
			}
		}
		g_clear_pointer(&note, g_free);
	}
	if (down != NULL) {
		/* When no scan was tried, the first folder says why; the others (all
		 * of them, when the failure came with a scan) were not tried. */
		g_autofree gchar *not_tried = g_strdup_printf("Not tried: %s", down);

		for (; next < pending->len; next++) {
			mark(g_array_index(pending, Pending, next).item, AXIS_COMPAT_NOTIFY_FAILED, tried ? not_tried : down);
			tried = TRUE;
		}
		record_outcome(self, FALSE, down, NULL, NULL);
	} else if (any_sent) {
		record_outcome(self, TRUE, NULL, NULL, NULL);
	}
	session_close(&s);
	return TRUE;
cancelled:
	session_close(&s);
	g_set_error_literal(error, AXIS_JOB_ERROR, AXIS_JOB_ERROR_CANCELLED, "cancelled");
	return FALSE;
}
