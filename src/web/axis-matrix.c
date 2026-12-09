/*
 * axis-matrix.c - the calls the Notices page makes to a Matrix homeserver to
 * set up a destination
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-matrix.h"

#include <string.h>

#include "plugin/axis-plugin-manager.h"
#include "web/axis-secret.h"

#define CLIENT "/_matrix/client/v3"

/* The state events that name a room, and the one that says it is encrypted:
 * all a list of rooms needs of a sync.  The timeline has the same types and
 * at most one event, so that a state event that is the room's last event is
 * read too; nothing else of the account is asked for. */
#define SYNC_FILTER "{\"presence\":{\"not_types\":[\"*\"]},\"account_data\":{\"not_types\":[\"*\"]}," \
	"\"room\":{\"account_data\":{\"not_types\":[\"*\"]},\"ephemeral\":{\"not_types\":[\"*\"]}," \
	"\"state\":{\"types\":[\"m.room.name\",\"m.room.canonical_alias\",\"m.room.encryption\"]}," \
	"\"timeline\":{\"limit\":1,\"types\":[\"m.room.name\",\"m.room.canonical_alias\",\"m.room.encryption\"]}}}"

#define REACH "Axis could not reach the homeserver: %s"
#define TOKEN_GONE "The homeserver no longer takes the access token (it answered 401). Sign in again."
#define SLOW_DOWN "The homeserver asks Axis to wait (it answered 429). Try again in a minute."

/* @text as a JSON string, with its quotation marks. */
static void
append_json(
	GString     *out,
	const gchar *text
){
	const gchar *p;

	g_string_append_c(out, '"');
	for (p = text; *p != '\0'; p++) {
		if (*p == '"' || *p == '\\')
			g_string_append_printf(out, "\\%c", *p);
		else if ((guchar)*p < 0x20)
			g_string_append_printf(out, "\\u%04x", (guint)(guchar)*p);
		else
			g_string_append_c(out, *p);
	}
	g_string_append_c(out, '"');
}

/* "the server cannot be reached: ..." as the end of a sentence. */
static gchar *
reason_of(const gchar *problem)
{
	GString *out = g_string_new(problem != NULL && *problem != '\0' ? problem : "it did not answer");

	g_strchomp(out->str);
	g_string_set_size(out, strlen(out->str));
	if (out->len == 0 || strchr(".!?", out->str[out->len - 1]) == NULL)
		g_string_append_c(out, '.');
	return g_string_free(out, FALSE);
}

/* One call: its status, and in @reply the body of a 2xx answer.  @path
 * begins with "/", its parts %-encoded. */
static guint
call(
	const gchar  *homeserver,
	const gchar  *token,
	guint         timeout_s,
	const gchar  *method,
	const gchar  *path,
	const gchar  *body,
	gchar       **reply,
	gchar       **problem
){
	g_autofree gchar *url = g_strconcat(homeserver, path, NULL);
	g_autofree gchar *bearer = token != NULL ? g_strdup_printf("Bearer %s", token) : NULL;
	guint status;

	status = axis_plugin_http_send(method, url, "application/json", body, bearer != NULL ? "Authorization" : NULL,
		bearer, timeout_s, reply, problem);
	axis_secret_free(g_steal_pointer(&bearer));
	return status;
}

static gboolean
ok(guint status)
{
	return status >= 200 && status < 300;
}

/* What a call that did not work says, by its status: 0, no answer (@got,
 * cleaned); 401 and 429 alike for every call; else @what, a sentence about
 * the homeserver without its full stop, and the status. */
static gchar *
failed(
	guint        status,
	const gchar *got,
	const gchar *what
){
	g_autofree gchar *reason = NULL;

	if (status == 0) {
		reason = reason_of(got);
		return g_strdup_printf(REACH, reason);
	}
	if (status == 401)
		return g_strdup(TOKEN_GONE);
	if (status == 429)
		return g_strdup(SLOW_DOWN);
	return g_strdup_printf("%s (it answered %u).", what, status);
}

gboolean
axis_matrix_sign_in(
	const gchar  *homeserver,
	guint         timeout_s,
	const gchar  *user,
	const gchar  *password,
	gchar       **token,
	gchar       **account,
	gchar       **problem
){
	g_autofree gchar *reply = NULL;
	g_autofree gchar *got = NULL;
	GString *body;
	AxisMatrixFlows flows;
	guint status;
	gboolean taken;

	*token = NULL;
	*account = NULL;
	*problem = NULL;
	status = call(homeserver, NULL, timeout_s, "GET", CLIENT "/login", NULL, &reply, &got);
	if (status == 0) {
		*problem = failed(0, got, NULL);
		return FALSE;
	}
	flows = ok(status) ? axis_matrix_parse_flows(reply, strlen(reply)) : AXIS_MATRIX_FLOWS_UNREADABLE;
	if (flows == AXIS_MATRIX_FLOWS_UNREADABLE) {
		*problem = ok(status) ? g_strdup("Axis found no Matrix homeserver at this address: its answer is not a "
			"homeserver's. Use the address that your Matrix client shows as the homeserver.") :
			g_strdup_printf("Axis found no Matrix homeserver at this address (it answered %u). Use the address that "
			"your Matrix client shows as the homeserver.", status);
		return FALSE;
	}
	if (flows == AXIS_MATRIX_FLOWS_OTHER) {
		*problem = g_strdup("This homeserver does not take a password from Axis: it signs in another way, such as "
			"single sign-on. Get an access token from your Matrix client, and use it below instead.");
		return FALSE;
	}
	g_clear_pointer(&reply, g_free);
	g_clear_pointer(&got, g_free);
	/* Written by hand, in a buffer large enough that it never moves, and
	 * wiped: the password is in it. */
	body = g_string_sized_new(256 + 6 * (strlen(user) + strlen(password)));
	g_string_append(body, "{\"type\":\"m.login.password\",\"identifier\":{\"type\":\"m.id.user\",\"user\":");
	append_json(body, user);
	g_string_append(body, "},\"password\":");
	append_json(body, password);
	g_string_append(body, ",\"initial_device_display_name\":");
	append_json(body, AXIS_MATRIX_DEVICE_NAME);
	g_string_append_c(body, '}');
	status = call(homeserver, NULL, timeout_s, "POST", CLIENT "/login", body->str, &reply, &got);
	memset(body->str, 0, body->allocated_len);
	g_string_free(body, TRUE);
	if (!ok(status)) {
		if (status == 403 || status == 401)
			*problem = g_strdup_printf("The homeserver refused the user name or the password (it answered %u).",
				status);
		else if (status == 400)
			*problem = g_strdup("The homeserver did not take the sign-in (it answered 400). Check the user name: "
				"the name alone, such as axis, or the whole Matrix id, such as @axis:example.com.");
		else
			*problem = failed(status, got, "The homeserver did not sign in");
		return FALSE;
	}
	taken = axis_matrix_parse_login(reply, strlen(reply), token, account);
	axis_secret_free(g_steal_pointer(&reply));
	if (!taken) {
		*problem = g_strdup("The homeserver's answer to the sign-in held no access token.");
		return FALSE;
	}
	if (*account == NULL) {
		AxisMatrixLink link = { homeserver, *token, timeout_s };
		g_autofree gchar *ignored = NULL;

		(void)axis_matrix_check_token(&link, account, &ignored);
	}
	return TRUE;
}

gboolean
axis_matrix_check_token(
	const AxisMatrixLink  *link,
	gchar                **account,
	gchar                **problem
){
	g_autofree gchar *reply = NULL;
	g_autofree gchar *got = NULL;
	guint status = call(link->homeserver, link->token, link->timeout_s, "GET", CLIENT "/account/whoami", NULL, &reply,
		&got);

	*account = NULL;
	*problem = NULL;
	if (status == 401) {
		*problem = g_strdup("The homeserver did not take the access token (it answered 401).");
		return FALSE;
	}
	if (status == 404) {
		*problem = g_strdup("Axis found no Matrix homeserver at this address (it answered 404). Use the address that "
			"your Matrix client shows as the homeserver.");
		return FALSE;
	}
	if (!ok(status)) {
		*problem = failed(status, got, "The homeserver did not check the access token");
		return FALSE;
	}
	*account = axis_matrix_parse_whoami(reply, strlen(reply));
	if (*account == NULL) {
		*problem = g_strdup("The homeserver's answer did not name the account. Use the address that your Matrix client "
			"shows as the homeserver.");
		return FALSE;
	}
	return TRUE;
}

AxisMatrixRooms *
axis_matrix_rooms(
	const AxisMatrixLink  *link,
	gchar                **problem
){
	g_autofree gchar *filter = g_uri_escape_string(SYNC_FILTER, NULL, FALSE);
	g_autofree gchar *path = NULL;
	g_autofree gchar *reply = NULL;
	g_autofree gchar *got = NULL;
	AxisMatrixRooms *rooms;
	guint status;

	*problem = NULL;
	/* A timeout of its own at each request, under a second: an initial sync
	 * returns at once whatever it is, and a homeserver that keeps a sync's
	 * answer for the same request a while answers anew. */
	path = g_strdup_printf(CLIENT "/sync?filter=%s&set_presence=offline&timeout=%u", filter,
		(guint)(g_get_monotonic_time() / 1000 % 1000));
	status = call(link->homeserver, link->token, link->timeout_s, "GET", path, NULL, &reply, &got);
	if (status == 0) {
		g_autofree gchar *reason = reason_of(got);

		*problem = g_strdup_printf("Axis could not list the rooms: %s Type the room id on the destination's form "
			"instead.", reason);
		return NULL;
	}
	if (!ok(status)) {
		*problem = failed(status, got, "The homeserver did not list the rooms");
		return NULL;
	}
	rooms = axis_matrix_parse_sync(reply, strlen(reply));
	if (rooms == NULL)
		*problem = g_strdup("The homeserver's list of rooms could not be read. Type the room id on the destination's "
			"form instead.");
	return rooms;
}

/* Whether @room is encrypted: TRUE only when the homeserver said so. */
static gboolean
encrypted(
	const AxisMatrixLink *link,
	const gchar          *room
){
	g_autofree gchar *part = g_uri_escape_string(room, NULL, FALSE);
	g_autofree gchar *path = g_strdup_printf(CLIENT "/rooms/%s/state/m.room.encryption/", part);
	g_autofree gchar *reply = NULL;
	g_autofree gchar *got = NULL;

	/* 404: no such state, so not encrypted.  Anything else that is not a
	 * 200 says nothing either way. */
	return ok(call(link->homeserver, link->token, link->timeout_s, "GET", path, NULL, &reply, &got));
}

gboolean
axis_matrix_enter(
	const AxisMatrixLink  *link,
	const gchar           *room,
	gboolean              *joined,
	gchar                **problem
){
	g_autofree gchar *reply = NULL;
	g_autofree gchar *got = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *path = NULL;
	gboolean readable = FALSE;
	guint status;

	*joined = FALSE;
	*problem = NULL;
	status = call(link->homeserver, link->token, link->timeout_s, "GET", CLIENT "/joined_rooms", NULL, &reply, &got);
	if (!ok(status)) {
		*problem = failed(status, got, "The homeserver did not say which rooms the account is in");
		return FALSE;
	}
	if (axis_matrix_parse_joined(reply, strlen(reply), room, &readable)) {
		/* The list of rooms said so too; this is for a form that did not
		 * come from it. */
		if (encrypted(link, room)) {
			*problem = g_strdup("The room is encrypted, and Axis sends plain text. Choose another room.");
			return FALSE;
		}
		return TRUE;
	}
	if (!readable) {
		*problem = g_strdup("The homeserver's list of the rooms the account is in could not be read.");
		return FALSE;
	}
	g_clear_pointer(&reply, g_free);
	g_clear_pointer(&got, g_free);
	part = g_uri_escape_string(room, NULL, FALSE);
	path = g_strdup_printf(CLIENT "/join/%s", part);
	status = call(link->homeserver, link->token, link->timeout_s, "POST", path, "{}", &reply, &got);
	if (!ok(status)) {
		*problem = status == 403 || status == 404 ? g_strdup_printf("The account could not join the room (the homeserver "
			"answered %u): the invitation may have been withdrawn. Choose another room.", status) :
			failed(status, got, "The homeserver did not let the account join the room");
		return FALSE;
	}
	*joined = TRUE;
	if (encrypted(link, room)) {
		*problem = g_strdup("The room is encrypted, and Axis sends plain text. The account joined it, but Axis does "
			"not use it. Choose another room.");
		return FALSE;
	}
	return TRUE;
}

gchar *
axis_matrix_create(
	const AxisMatrixLink  *link,
	const gchar           *name,
	const gchar           *invite,
	gchar                **problem
){
	g_autoptr(GString) body = g_string_new("{\"name\":");
	g_autofree gchar *reply = NULL;
	g_autofree gchar *got = NULL;
	g_autofree gchar *room = NULL;
	guint status;

	*problem = NULL;
	append_json(body, name);
	g_string_append(body, ",\"topic\":");
	append_json(body, AXIS_MATRIX_ROOM_TOPIC);
	g_string_append(body, ",\"preset\":\"trusted_private_chat\",\"visibility\":\"private\"");
	if (invite != NULL && *invite != '\0') {
		g_string_append(body, ",\"invite\":[");
		append_json(body, invite);
		g_string_append_c(body, ']');
	}
	g_string_append_c(body, '}');
	status = call(link->homeserver, link->token, link->timeout_s, "POST", CLIENT "/createRoom", body->str, &reply,
		&got);
	if (!ok(status)) {
		if (status == 403)
			*problem = g_strdup("The homeserver does not let this account create rooms, or invite that person (it "
				"answered 403).");
		else if (status == 400 || status == 404)
			*problem = g_strdup_printf("The homeserver did not create the room (it answered %u). Check the person's "
				"Matrix id.", status);
		else
			*problem = failed(status, got, "The homeserver did not create the room");
		return NULL;
	}
	room = axis_matrix_parse_room_id(reply, strlen(reply));
	if (room == NULL) {
		*problem = g_strdup("The homeserver's answer did not hold the new room's id in a form Axis takes.");
		return NULL;
	}
	if (encrypted(link, room)) {
		*problem = g_strdup_printf("Axis created the room %s, but the homeserver made it encrypted by its own setting, "
			"and Axis sends plain text, so Axis does not use it. Leave or remove that room in your Matrix client, and "
			"choose a room without encryption.", room);
		return NULL;
	}
	return g_steal_pointer(&room);
}

GPtrArray *
axis_matrix_find(
	const AxisMatrixLink  *link,
	const gchar           *term,
	gchar                **problem
){
	g_autoptr(GString) body = g_string_new("{\"search_term\":");
	g_autofree gchar *reply = NULL;
	g_autofree gchar *got = NULL;
	GPtrArray *people;
	guint status;

	*problem = NULL;
	append_json(body, term);
	g_string_append_printf(body, ",\"limit\":%u}", AXIS_MATRIX_MAX_PEOPLE);
	status = call(link->homeserver, link->token, link->timeout_s, "POST", CLIENT "/user_directory/search", body->str,
		&reply, &got);
	if (!ok(status)) {
		g_autofree gchar *said = failed(status, got, "The homeserver did not search its user directory");

		*problem = g_strdup_printf("%s Type the person's Matrix id instead, such as @ann:example.com.", said);
		return NULL;
	}
	people = axis_matrix_parse_people(reply, strlen(reply));
	if (people == NULL)
		*problem = g_strdup("The homeserver's answer to the search could not be read. Type the person's Matrix id "
			"instead, such as @ann:example.com.");
	return people;
}

void
axis_matrix_sign_out(const AxisMatrixLink *link)
{
	g_autofree gchar *got = NULL;

	(void)call(link->homeserver, link->token, link->timeout_s, "POST", CLIENT "/logout", "{}", NULL, &got);
}
