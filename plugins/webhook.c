/*
 * webhook.c - tells up to five destinations when something happens
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The requests are made by Axis, so that its outbound binding holds.  The
 * addresses and the tokens are secrets: a Discord address is a password.
 *
 * Axis's page Notices (src/web/axis-web-notify.c) is a front for this
 * plugin, and relies on the following.  Change none of it without the page.
 *   - The settings' keys.  Destination 1 has the keys of the first version,
 *     name, kind, url, room, token, header and events; destinations 2 to 5
 *     have the same keys with "_2" to "_5" after them.  timeout and
 *     axis_address are for every destination.  A destination is in use while
 *     its url is set.
 *   - The field "destination" of a test (axis_plugin_manager_test_to()): the
 *     number of the one destination the test goes to.  No event has that
 *     field.  A test without it goes to every destination in use.
 *   - After each attempt to send to destination N, the value answer:N of the
 *     plugin's store, written whole each time:
 *       {"time": 1964995200, "event": "attention.raised", "test": false,
 *        "text": "The server answered 200."}
 *     with the time of the attempt in seconds since 1970.  The page deletes
 *     it when it removes the destination.
 *   - place:N in the plugin's store is the page's, not the plugin's: the id
 *     the page gives the destination it adds in place N, which it deletes
 *     when it removes that destination.  The plugin neither reads nor writes
 *     a key that begins with "place:".
 *   - The checks of activate(), with address_problem() and matrix_problem():
 *     the page makes the same checks, word for word, before it saves, from a
 *     copy of its own (a plugin links nothing of Axis).  A check changed or
 *     added here is changed or added there too; /web-notify/checks-agree runs
 *     both on a table of good and bad values, so a value added to that table
 *     for the new check shows a copy that was forgotten.
 *   - A Matrix destination (kind Matrix) has the homeserver's address in url,
 *     the room id in room and the access token in token.  The call is a PUT
 *     to <url>/_matrix/client/v3/rooms/<room>/send/m.room.message/<id> with
 *     the token after "Bearer "; the id is axis-<event id>-<n> (the same at
 *     every attempt, so that a homeserver keeps one), and for a test
 *     axis-test-<microseconds>-<n>.  header is not used.  When the send is
 *     answered 403 (the account is not in the room; a refused token is 401),
 *     the plugin tries once to join, with a POST of {} to
 *     <url>/_matrix/client/v3/join/<room>, and sends again with the same id if
 *     that is answered 2xx.  A 403 that stays says the account is not in the
 *     room and could not join it, not that the token was refused.  Nothing is
 *     stored: every send that is answered 403 tries the join.
 * And for itself alone: tmp:settled:<event id> lists the destinations that
 * are done with an event, written as each is done while another still wants
 * the event, so that a retry sends to the others alone.  "1,3:404": 1 took
 * it, 3 gave it up when its server answered 404.  A retry of Axis's own sends
 * to neither; the first attempt, which "Deliver again" makes once more, sends
 * to one that gave up too, since an administrator may have corrected it.  A
 * list of the first version has numbers alone, each one that took it.  Axis
 * removes a value under tmp: seven days after it was last written.
 */

#include <string.h>

#include "axis-plugin.h"

#define DESTINATIONS 5

/* The reason Axis keeps for an event is cut there. */
#define REASON_CHARS 500

/* Why it cannot go on, for Axis to show (host->reason() copies it). */
static void G_GNUC_PRINTF(2, 3)
say(
	const AxisPluginHost *host,
	const gchar          *format,
	...
){
	g_autofree gchar *text = NULL;
	va_list args;

	va_start(args, format);
	text = g_strdup_vprintf(format, args);
	va_end(args);
	host->reason(host, text);
}

static gboolean
has_line(
	const gchar *list,
	const gchar *text
){
	g_auto(GStrv) lines = g_strsplit(list, "\n", -1);
	gboolean found = FALSE;
	guint i;

	for (i = 0; lines[i] != NULL; i++)
		found = found || strcmp(g_strstrip(lines[i]), text) == 0;
	return found;
}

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
		else if (*p == '\n')
			g_string_append(out, "\\n");
		else if ((guchar)*p < 0x20)
			g_string_append_printf(out, "\\u%04x", (guint)(guchar)*p);
		else
			g_string_append_c(out, *p);
	}
	g_string_append_c(out, '"');
}

/* ── The destinations ───────────────────────────────────────────── */

/* Destination @n's setting @base: the key of the first version for the
 * first, "@base_N" for the others. */
static gchar *
setting_of(
	const AxisPluginHost *host,
	const gchar          *base,
	guint                 n
){
	g_autofree gchar *key = n == 1 ? g_strdup(base) : g_strdup_printf("%s_%u", base, n);

	return host->setting(host, key);
}

static gboolean
in_use(
	const AxisPluginHost *host,
	guint                 n
){
	g_autofree gchar *url = setting_of(host, "url", n);

	return *url != '\0';
}

/* What destination @n is called where the plugin says what happened: its
 * name, or "Destination N". */
static gchar *
name_of(
	const AxisPluginHost *host,
	guint                 n
){
	g_autofree gchar *name = setting_of(host, "name", n);

	g_strstrip(name);
	if (*name == '\0')
		return g_strdup_printf("Destination %u", n);
	if (g_utf8_strlen(name, -1) > 60)
		return g_utf8_substring(name, 0, 60);
	return g_steal_pointer(&name);
}

/* ── The message ────────────────────────────────────────────────── */

static gboolean
is_notice(const AxisPluginCall *call)
{
	return strcmp(call->name, "attention.raised") == 0 || strcmp(call->name, "attention.ended") == 0;
}

/* A notice's level, as the bell says it. */
static const gchar *
level_words(const gchar *state)
{
	if (strcmp(state, "not-working") == 0)
		return "Not working: ";
	if (strcmp(state, "waiting-for-you") == 0)
		return "Waiting for you: ";
	if (strcmp(state, "worth-a-look") == 0)
		return "Worth a look: ";
	return "Needs attention: ";
}

/* "Download finished: The Lantern Keepers (2031)", "Not working: The disk
 * Attic has been offline for 25 minutes." and the like.  A notice that ended
 * says why: "Resolved: The disk Attic is online again, after 25 minutes
 * offline." when the reason stands alone (it names what the notice was
 * about), and otherwise what the notice said after it: "Resolved: The disk
 * was removed from Axis. Earlier: The disk Attic has been offline for 25
 * minutes."; one told ended without a reason, "No longer needs attention: "
 * and what it said. */
static gchar *
sentence(
	const AxisPluginHost *host,
	const AxisPluginCall *call
){
	static const gchar *const subjects[] = {
		"title", "release", "file_path", "disk", "indexer", "client", "library", "worker", "job", "setting", "user", NULL
	};
	g_autoptr(GString) text = g_string_new(call->test ? "Test: " : "");

	if (is_notice(call)) {
		const gchar *said = host->field(host, call, "text");
		const gchar *what = *said != '\0' ? said : host->field(host, call, "notice");
		gboolean ended = strcmp(call->name, "attention.ended") == 0;
		const gchar *reason = ended ? host->field(host, call, "reason") : "";
		gboolean alone = ended && strcmp(host->field(host, call, "reason_stands_alone"), "true") == 0;

		if (*reason != '\0' && alone)
			g_string_append_printf(text, "Resolved: %s", reason);
		else if (*reason != '\0')
			g_string_append_printf(text, "Resolved: %s Earlier: %s", reason, what);
		else
			g_string_append_printf(text, "%s%s", ended ? "No longer needs attention: " :
				level_words(host->field(host, call, "state")), what);
	} else {
		const gchar *subject = "";
		const gchar *error = host->field(host, call, "error");
		g_autofree gchar *name = g_strdup(call->name);
		guint i;

		g_strdelimit(name, ".-", ' ');
		if (name[0] != '\0')
			name[0] = g_ascii_toupper(name[0]);
		g_string_append(text, name);
		for (i = 0; subjects[i] != NULL && *subject == '\0'; i++)
			subject = host->field(host, call, subjects[i]);
		if (*subject != '\0')
			g_string_append_printf(text, ": %s", subject);
		if (*host->field(host, call, "year") != '\0')
			g_string_append_printf(text, " (%s)", host->field(host, call, "year"));
		if (*error != '\0')
			g_string_append_printf(text, ". %s", error);
	}
	/* One line, whatever a name from outside has in it. */
	{
		g_autoptr(GString) line = g_string_new(NULL);
		const gchar *p;

		for (p = text->str; *p != '\0'; p = g_utf8_next_char(p)) {
			gunichar c = g_utf8_get_char(p);
			GUnicodeType type = g_unichar_type(c);

			if (type == G_UNICODE_CONTROL || type == G_UNICODE_FORMAT || type == G_UNICODE_LINE_SEPARATOR ||
			    type == G_UNICODE_PARAGRAPH_SEPARATOR)
				g_string_append_c(line, ' ');
			else
				g_string_append_unichar(line, c);
		}
		g_string_assign(text, line->str);
	}
	if (text->len > 1500) {
		g_autofree gchar *cut = g_utf8_substring(text->str, 0, MIN(g_utf8_strlen(text->str, -1), 700));

		g_string_assign(text, cut);
	}
	return g_string_free(g_steal_pointer(&text), FALSE);
}

/* The address of a notice's page in this Axis, or %NULL: only for a notice,
 * when "Address of this Axis, for links" is set, and for a path that stays a
 * link as it is (a path of Axis has nothing else in it). */
static gchar *
link_of(
	const AxisPluginHost *host,
	const AxisPluginCall *call
){
	g_autofree gchar *address = host->setting(host, "axis_address");
	const gchar *path = host->field(host, call, "link");
	gsize length;
	const gchar *p;

	if (!is_notice(call) || path[0] != '/')
		return NULL;
	g_strstrip(address);
	length = strlen(address);
	while (length > 0 && address[length - 1] == '/')
		length--;
	if (length == 0)
		return NULL;
	for (p = path; *p != '\0'; p++) {
		if (!g_ascii_isgraph(*p) || strchr("<>[]()`\"'\\|*{}^", *p) != NULL)
			return NULL;
	}
	return g_strdup_printf("%.*s%s", (gint)length, address, path);
}

/* A name from outside makes no link and no heading in Axis's own message. */
static gchar *
no_markdown(const gchar *text)
{
	g_autoptr(GString) out = g_string_new(NULL);
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (strchr("\\*_~`|[]<>", *p) != NULL)
			g_string_append_c(out, '\\');
		g_string_append_c(out, *p);
	}
	return g_string_free(g_steal_pointer(&out), FALSE);
}

static gchar *
body_for(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	const gchar          *kind
){
	g_autofree gchar *text = sentence(host, call);
	g_autofree gchar *link = link_of(host, call);
	g_autoptr(GString) out = g_string_new(NULL);

	if (strcmp(kind, "Discord") == 0) {
		g_autofree gchar *plain = no_markdown(text);
		/* The link after the escape, so that it stays one: the address an
		 * administrator set, and a path of Axis. */
		g_autofree gchar *line = link != NULL ? g_strconcat(plain, " ", link, NULL) : g_strdup(plain);

		g_string_append(out, "{\"content\":");
		append_json(out, line);
		/* A title that says @everyone calls nobody. */
		g_string_append(out, ",\"allowed_mentions\":{\"parse\":[]},\"flags\":4}");
	} else if (strcmp(kind, "ntfy") == 0) {
		g_string_append(out, text);
		if (link != NULL)
			g_string_append_printf(out, " %s", link);
	} else if (strcmp(kind, "Matrix") == 0) {
		g_autofree gchar *line = link != NULL ? g_strconcat(text, " ", link, NULL) : g_strdup(text);

		/* Plain text: no formatted body, so a title makes no markup.  An empty
		 * m.mentions turns off the legacy rules that ring a room for "@room"
		 * in a body, and names nobody. */
		g_string_append(out, "{\"msgtype\":\"m.text\",\"body\":");
		append_json(out, line);
		g_string_append(out, ",\"m.mentions\":{}}");
	} else if (strcmp(kind, "Gotify") == 0) {
		g_autofree gchar *line = link != NULL ? g_strconcat(text, " ", link, NULL) : g_strdup(text);

		/* A priority of its own: without one the message takes the
		 * application's default, 0 unless it was changed, and Gotify's phone
		 * app shows a message of priority 0 without a notification.  5 is
		 * the middle band: a notification with its sound. */
		g_string_append(out, "{\"title\":\"Axis\",\"priority\":5,\"message\":");
		append_json(out, line);
		g_string_append_c(out, '}');
	} else {
		g_autofree gchar *json = host->call_json(host, call);

		g_string_append(out, json);
	}
	return g_string_free(g_steal_pointer(&out), FALSE);
}

/* ── Sending ────────────────────────────────────────────────────── */

/* "the server answered 500" as "The server answered 500.", to follow a
 * destination's name. */
static gchar *
as_sentence(const gchar *text)
{
	GString *out = g_string_new(text);

	g_strchomp(out->str);
	g_string_set_size(out, strlen(out->str));
	if (out->len > 0 && g_ascii_islower(out->str[0]))
		out->str[0] = g_ascii_toupper(out->str[0]);
	if (out->len == 0 || strchr(".!?", out->str[out->len - 1]) == NULL)
		g_string_append_c(out, '.');
	return g_string_free(out, FALSE);
}

/* @text, which as_sentence() made, with ", given up." at its end. */
static gchar *
given_up(const gchar *text)
{
	gsize length = strlen(text);

	if (length > 0 && text[length - 1] == '.')
		length--;
	return g_strdup_printf("%.*s, given up.", (gint)length, text);
}

/* Sends @call to destination @n: the status, or 0, and in @text what came of
 * it. */
static guint
send_to(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	guint                  n,
	gchar                **text
){
	g_autofree gchar *join_url = NULL;
	gboolean is_matrix;
	g_autofree gchar *url = setting_of(host, "url", n);
	g_autofree gchar *kind = setting_of(host, "kind", n);
	g_autofree gchar *token = setting_of(host, "token", n);
	g_autofree gchar *header = setting_of(host, "header", n);
	g_autofree gchar *body = body_for(host, call, kind);
	g_autofree gchar *problem = NULL;
	g_autofree gchar *call_url = NULL;
	g_autofree gchar *bearer = NULL;
	AxisPluginRequest request;
	guint status;

	AXIS_PLUGIN_INIT(request);
	request.method = "POST";
	request.url = url;
	request.content_type = strcmp(kind, "ntfy") == 0 ? "text/plain" : "application/json";
	request.body = body;
	if (strcmp(kind, "Matrix") == 0) {
		g_autofree gchar *room = setting_of(host, "room", n);
		g_autofree gchar *base = g_strstrip(g_strdup(url));
		g_autofree gchar *room_part = g_uri_escape_string(g_strstrip(room), NULL, FALSE);
		g_autofree gchar *txn = NULL;
		g_autofree gchar *txn_part = NULL;
		gsize length = strlen(base);

		/* The same id for the same event and destination at every attempt, so
		 * that a homeserver that took it once sends nothing more; a test is
		 * its own each time. */
		txn = call->test ? g_strdup_printf("axis-test-%" G_GINT64_FORMAT "-%u", g_get_real_time(), n) :
			g_strdup_printf("axis-%s-%u", call->id, n);
		txn_part = g_uri_escape_string(txn, NULL, FALSE);
		while (length > 0 && base[length - 1] == '/')
			length--;
		call_url = g_strdup_printf("%.*s/_matrix/client/v3/rooms/%s/send/m.room.message/%s", (gint)length, base,
			room_part, txn_part);
		join_url = g_strdup_printf("%.*s/_matrix/client/v3/join/%s", (gint)length, base, room_part);
		bearer = g_strdup_printf("Bearer %s", token);
		request.method = "PUT";
		request.url = call_url;
		request.auth_header = "Authorization";
		request.auth_value = bearer;
	} else if (*token != '\0') {
		request.auth_header = *header != '\0' ? header : "Authorization";
		request.auth_value = token;
	}
	request.timeout_s = (guint)host->setting_integer(host, "timeout");
	is_matrix = strcmp(kind, "Matrix") == 0;
	status = host->http(host, &request, NULL, &problem);
	if (is_matrix && status == 403) {
		/* Matrix answers 403 when the account is not in the room, and the token
		 * is fine (a refused token is 401).  Join once, and send again with
		 * the same transaction id. */
		AxisPluginRequest join;
		g_autofree gchar *join_problem = NULL;
		guint join_status;

		AXIS_PLUGIN_INIT(join);
		join.method = "POST";
		join.url = join_url;
		join.content_type = "application/json";
		join.body = "{}";
		join.auth_header = "Authorization";
		join.auth_value = bearer;
		join.timeout_s = request.timeout_s;
		join_status = host->http(host, &join, NULL, &join_problem);
		if (join_status >= 200 && join_status <= 299) {
			g_clear_pointer(&problem, g_free);
			status = host->http(host, &request, NULL, &problem);
			if (status >= 200 && status <= 299) {
				*text = g_strdup_printf("The account joined the room. The server answered %u.", status);
				return status;
			}
		}
		if (status == 403) {
			*text = g_strdup("The homeserver answered 403: the account is not in the room and could not join it "
				"(invite it, or choose a room it can join), or it may not write there.");
			return status;
		}
	}
	if (problem != NULL)
		*text = as_sentence(problem);
	else if (status == 0)
		*text = g_strdup("The server did not answer.");
	else
		*text = g_strdup_printf("The server answered %u.", status);
	return status;
}

/* answer:N, for the page Notices: what destination @n last answered. */
static void
remember_answer(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	guint                 n,
	const gchar          *text
){
	g_autofree gchar *key = g_strdup_printf("answer:%u", n);
	g_autoptr(GString) value = g_string_new(NULL);

	g_string_append_printf(value, "{\"time\": %" G_GINT64_FORMAT ", \"event\": ", g_get_real_time() / G_USEC_PER_SEC);
	append_json(value, call->name);
	g_string_append_printf(value, ", \"test\": %s, \"text\": ", call->test ? "true" : "false");
	append_json(value, text);
	g_string_append_c(value, '}');
	(void)host->data_set(host, key, value->str);
}

/* Who is done with an event, as bits 1 to 5. */
typedef struct
{
	guint took;
	guint gave_up;
	guint status[DESTINATIONS + 1]; /* what each that gave up was answered */
} Settled;

/* The list "1,3:404" (see the head of this file).  Read strictly: a part of
 * neither form is left out, and its destination is sent the event again. */
static void
settled_from(
	const gchar *list,
	Settled     *settled
){
	g_auto(GStrv) parts = g_strsplit(list, ",", -1);
	guint i;

	memset(settled, 0, sizeof(*settled));
	for (i = 0; parts[i] != NULL; i++) {
		gchar *part = g_strstrip(parts[i]);
		gchar *colon = strchr(part, ':');
		guint64 n = 0;
		guint64 status = 0;

		if (colon != NULL)
			*colon = '\0';
		if (!g_ascii_string_to_unsigned(part, 10, 1, DESTINATIONS, &n, NULL))
			continue;
		if (colon == NULL) {
			settled->took |= 1u << n;
		} else if (g_ascii_string_to_unsigned(colon + 1, 10, 100, 599, &status, NULL)) {
			settled->gave_up |= 1u << n;
			settled->status[n] = (guint)status;
		}
	}
	/* One that took it is never sent it again. */
	settled->gave_up &= ~settled->took;
}

static gchar *
settled_list(const Settled *settled)
{
	g_autoptr(GString) list = g_string_new(NULL);
	guint n;

	for (n = 1; n <= DESTINATIONS; n++) {
		if ((settled->took & (1u << n)) != 0)
			g_string_append_printf(list, "%s%u", list->len > 0 ? "," : "", n);
		else if ((settled->gave_up & (1u << n)) != 0)
			g_string_append_printf(list, "%s%u:%u", list->len > 0 ? "," : "", n, settled->status[n]);
	}
	return g_string_free(g_steal_pointer(&list), FALSE);
}

/* What each destination answered, as one reason of at most REASON_CHARS, so
 * that every name is in it: a part shorter than an equal share is kept
 * whole, and what it leaves goes to the longer ones, which are cut to an
 * equal share of it. */
static void
tell(
	const AxisPluginHost *host,
	GPtrArray            *parts
){
	g_autoptr(GString) reason = g_string_new(NULL);
	g_autofree glong *lengths = NULL;
	g_autofree gboolean *whole = NULL;
	gboolean more = TRUE;
	glong room;
	glong share = 0;
	guint left;
	guint i;

	if (parts->len == 0)
		return;
	lengths = g_new(glong, parts->len);
	whole = g_new0(gboolean, parts->len);
	for (i = 0; i < parts->len; i++)
		lengths[i] = g_utf8_strlen(g_ptr_array_index(parts, i), -1);
	/* The spaces between the parts first. */
	room = REASON_CHARS - (glong)(parts->len - 1);
	left = parts->len;
	while (more && left > 0) {
		more = FALSE;
		share = room / (glong)left;
		for (i = 0; i < parts->len; i++) {
			if (!whole[i] && lengths[i] <= share) {
				whole[i] = TRUE;
				room -= lengths[i];
				left--;
				more = TRUE;
			}
		}
	}
	for (i = 0; i < parts->len; i++) {
		const gchar *part = g_ptr_array_index(parts, i);
		g_autofree gchar *cut = g_utf8_substring(part, 0, whole[i] ? lengths[i] : share);

		g_string_append_printf(reason, "%s%s", i > 0 ? " " : "", cut);
	}
	host->reason(host, reason->str);
}

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	const gchar *only = call->test ? host->field(host, call, "destination") : "";
	g_autofree gchar *list_key = g_strdup_printf("tmp:settled:%s", call->id);
	g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);
	/* At the first attempt, which "Deliver again" makes once more, one that
	 * gave the event up is sent it again; at a retry of Axis's own, not. */
	gboolean again_to_given_up = call->attempt <= 1;
	gboolean listed = FALSE;
	gboolean all_took = TRUE;
	Settled settled;
	guint wanted = 0;
	guint n;

	/* 1. Who wants it: a test, the one it names, or every destination in
	 * use; an event, those in use whose events name it. */
	if (*only != '\0') {
		guint64 number = 0;

		if (!g_ascii_string_to_unsigned(only, 10, 1, DESTINATIONS, &number, NULL)) {
			say(host, "There is no destination %.10s.", only);
			return FALSE;
		}
		if (!in_use(host, (guint)number)) {
			g_autofree gchar *name = name_of(host, (guint)number);

			say(host, "%s has no address.", name);
			return FALSE;
		}
		wanted = 1u << number;
	}
	for (n = 1; n <= DESTINATIONS && *only == '\0'; n++) {
		g_autofree gchar *chosen = setting_of(host, "events", n);

		if (in_use(host, n) && (call->test || has_line(chosen, call->name)))
			wanted |= 1u << n;
	}
	if (wanted == 0) {
		if (call->test)
			host->reason(host, "No address is set.");
		return TRUE;
	}
	/* 2. Who is done with it, from an attempt before.  A test keeps no list.
	 * (data_get() answers NULL also when the database did not: the event is
	 * then sent to all again, at least once as ever.) */
	memset(&settled, 0, sizeof(settled));
	if (!call->test) {
		g_autofree gchar *list = host->data_get(host, list_key);

		if (list != NULL) {
			settled_from(list, &settled);
			listed = TRUE;
		}
	}
	/* 3. Each of the others in turn. */
	for (n = 1; n <= DESTINATIONS; n++) {
		g_autofree gchar *name = NULL;
		g_autofree gchar *text = NULL;
		g_autofree gchar *before = NULL;
		gboolean took;
		gboolean final;
		guint status;

		if ((wanted & (1u << n)) == 0)
			continue;
		name = name_of(host, n);
		if ((settled.took & (1u << n)) != 0) {
			g_ptr_array_add(parts, g_strdup_printf("%s: Done at an earlier attempt.", name));
			continue;
		}
		if ((settled.gave_up & (1u << n)) != 0 && !again_to_given_up) {
			g_ptr_array_add(parts, g_strdup_printf("%s: Given up at an earlier attempt, when the server answered %u.",
				name, settled.status[n]));
			continue;
		}
		before = settled_list(&settled);
		status = send_to(host, call, n, &text);
		took = status >= 200 && status < 300;
		/* It will not take it later either: not worth an hour of trying. */
		final = took || status == 400 || status == 401 || status == 403 || status == 404 || status == 410;
		all_took = all_took && took;
		settled.took &= ~(1u << n);
		settled.gave_up &= ~(1u << n);
		if (took) {
			settled.took |= 1u << n;
		} else if (final) {
			settled.gave_up |= 1u << n;
			settled.status[n] = status;
		}
		/* At once, before the next is tried, while another still wants it:
		 * a retry does not send it here again (or, after "Deliver again",
		 * does, if it now answers something that may change). */
		if (!call->test && (wanted & ~(settled.took | settled.gave_up)) != 0) {
			g_autofree gchar *after = settled_list(&settled);

			if (strcmp(before, after) != 0)
				listed = host->data_set(host, list_key, *after != '\0' ? after : NULL) || listed;
		}
		remember_answer(host, call, n, text);
		if (!call->test && final && !took) {
			g_autofree gchar *ended = given_up(text);

			g_ptr_array_add(parts, g_strdup_printf("%s: %s", name, ended));
		} else {
			g_ptr_array_add(parts, g_strdup_printf("%s: %s", name, text));
		}
	}
	tell(host, parts);
	/* 4. Done when every destination that wants it is. */
	if (call->test)
		return all_took;
	if ((wanted & ~(settled.took | settled.gave_up)) != 0)
		return FALSE;
	if (listed)
		(void)host->data_set(host, list_key, NULL);
	return TRUE;
}

/* Why @text cannot begin the links of a notice, or %NULL: it is an http or
 * https address of a host, and has nothing that every reader of a notice
 * would see or that would break the link.  The checks of Axis's own
 * axis_http_origin_parse(), which a plugin cannot call, but for a path. */
static const gchar *
address_problem(const gchar *text)
{
	static const gchar *const begin = "must begin with https:// or http://, such as https://axis.example.com";
	g_autoptr(GUri) uri = NULL;
	const gchar *scheme;
	const gchar *host;
	const gchar *p;

	for (p = text; *p != '\0'; p++) {
		if (!g_ascii_isgraph(*p))
			return begin;
	}
	if (strpbrk(text, "?#") != NULL)
		return "must not have a ? or a #: the path of each notice's page goes after it";
	/* The path as it was typed, %-encoding and all. */
	uri = g_uri_parse(text, G_URI_FLAGS_ENCODED, NULL);
	if (uri == NULL)
		return begin;
	scheme = g_uri_get_scheme(uri);
	host = g_uri_get_host(uri);
	if (strcmp(scheme, "https") != 0 && strcmp(scheme, "http") != 0)
		return begin;
	if (g_uri_get_userinfo(uri) != NULL)
		return "must not hold a user name or a password: every notice would show them";
	/* The path as it was typed, which is what is kept and shown: the parsed
	 * one has its "." and ".." steps taken out, and whatever they stepped
	 * over with them. */
	p = strstr(text, "://");
	p = p != NULL ? strchr(p + 3, '/') : NULL;
	for (; p != NULL && *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr("-._~/", *p) == NULL)
			return "may have only letters, digits, -, ., _, ~ and / after its host, such as https://example.com/axis";
	}
	/* A host as typed: an encoded character would be decoded into one that
	 * is not in the link, and a colon is an IPv6 address's alone. */
	if (host == NULL || *host == '\0' || strchr(text, '%') != NULL ||
	    (strchr(host, ':') != NULL && !g_hostname_is_ip_address(host)))
		return "must name a host, such as https://axis.example.com";
	for (p = host; *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr(".-_:", *p) == NULL)
			return "must name a host, such as https://axis.example.com";
	}
	if (g_uri_get_port(uri) == 0)
		return "must have a port from 1 to 65535, or none";
	return NULL;
}

/* Why destination @n, if it is a Matrix one, cannot be used, or %NULL.  A room
 * id begins with "!"; since room version 12 it has no ":server" part, so that
 * is not asked for.  The specification allows almost any character in one,
 * but Axis takes none that cannot be read in a settings page: no space, no
 * control character and no "/". */
static const gchar *
matrix_problem(
	const AxisPluginHost *host,
	guint                 n
){
	g_autofree gchar *kind = setting_of(host, "kind", n);
	g_autofree gchar *room = setting_of(host, "room", n);
	g_autofree gchar *token = setting_of(host, "token", n);
	const gchar *p;

	if (strcmp(kind, "Matrix") != 0)
		return NULL;
	g_strstrip(room);
	if (room[0] != '!') {
		return room[0] == '#' ? "The room must be a room id, which begins with !, such as !abc123:example.com. "
			"A room alias, which begins with #, is not taken." :
			"The room must be a room id, which begins with !, such as !abc123:example.com.";
	}
	if (strlen(room) < 2 || strlen(room) > 255)
		return "The room id must have 2 to 255 characters.";
	for (p = room; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || *p == 0x7f || *p == '/')
			return "The room id must not have a space, a control character or a / in it.";
	}
	if (!g_utf8_validate(room, -1, NULL))
		return "The room id must be text.";
	if (*token == '\0')
		return "A Matrix destination needs an access token.";
	return NULL;
}

static gboolean
activate(
	const AxisPluginHost  *host,
	gchar                **reason
){
	g_autofree gchar *address = host->setting(host, "axis_address");
	const gchar *problem;
	guint n;

	for (n = 1; n <= DESTINATIONS; n++) {
		g_autofree gchar *url = setting_of(host, "url", n);

		if (*url != '\0' && !g_str_has_prefix(url, "https://") && !g_str_has_prefix(url, "http://")) {
			g_autofree gchar *name = name_of(host, n);

			say(host, "%s: The address must begin with https:// or http://.", name);
			return FALSE;
		}
		if (*url != '\0' && matrix_problem(host, n) != NULL) {
			g_autofree gchar *name = name_of(host, n);

			say(host, "%s: %s", name, matrix_problem(host, n));
			return FALSE;
		}
	}
	g_strstrip(address);
	problem = *address != '\0' ? address_problem(address) : NULL;
	if (problem != NULL) {
		say(host, "The address of this Axis, for links, %s.", problem);
		return FALSE;
	}
	return TRUE;
}

/* The settings of destination N; S is "" for the first, "_N" for the others. */
#define DESTINATION(N, S) \
	{ "name" S, AXIS_PLUGIN_SETTING_TEXT, "Destination " #N ": Name", "Names the destination in what the plugin says " \
	  "of each event. Empty: Destination " #N ".", "", 0, 0, NULL }, \
	{ "kind" S, AXIS_PLUGIN_SETTING_CHOICE, "Destination " #N ": Service", "JSON sends the whole event, as " \
	  "docs/PLUGIN-EVENTS.md describes it.", "JSON", 0, 0, "JSON|Discord|ntfy|Gotify|Matrix" }, \
	{ "url" S, AXIS_PLUGIN_SETTING_SECRET, "Destination " #N ": Address", "Kept like a password, because a Discord " \
	  "address is one. For ntfy, the address of the topic; for Gotify, the one that ends in /message; for Matrix, the " \
	  "homeserver's, such as https://matrix.example.com. The destination is in use while it has an address.", NULL, \
	  0, 0, NULL }, \
	{ "room" S, AXIS_PLUGIN_SETTING_TEXT, "Destination " #N ": Room", "Matrix only: the room id, which begins with " \
	  "!, such as !abc123:example.com. Not a room alias.", "", 0, 0, NULL }, \
	{ "token" S, AXIS_PLUGIN_SETTING_SECRET, "Destination " #N ": Token", "Sent in a header, when there is one. For " \
	  "ntfy, \"Bearer \" and the token; for Gotify, the application's token; for Matrix, the account's access token, " \
	  "which Axis sends after \"Bearer \".", NULL, 0, 0, NULL }, \
	{ "header" S, AXIS_PLUGIN_SETTING_TEXT, "Destination " #N ": Header the token is sent in", "Empty: Authorization. " \
	  "For Gotify: X-Gotify-Key. Not used for Matrix.", "", 0, 0, NULL }, \
	{ "events" S, AXIS_PLUGIN_SETTING_EVENTS, "Destination " #N ": Events", NULL, "", 0, 0, NULL }

static const AxisPluginSetting settings[] = {
	DESTINATION(1, ""),
	DESTINATION(2, "_2"),
	DESTINATION(3, "_3"),
	DESTINATION(4, "_4"),
	DESTINATION(5, "_5"),
	{ "timeout", AXIS_PLUGIN_SETTING_INTEGER, "Seconds each may take", "How long each destination may take to answer. "
	  "They are sent to one after another.", "15", 1, 25, NULL },
	{ "axis_address", AXIS_PLUGIN_SETTING_TEXT, "Address of this Axis, for links", "Such as https://axis.example.com, "
	  "with no user name, password, ? or #. With it, a notice sent to Discord, ntfy, Gotify or Matrix ends with a "
	  "link to its page in Axis. Empty: no link.", "", 0, 0, NULL },
	{ NULL, 0, NULL, NULL, NULL, 0, 0, NULL }
};

static const gchar *const events[] = { "*", "download.progress", NULL };

/* Five destinations of at most 25 seconds each, and the writes between them. */
AXIS_PLUGIN_DEFINE({
	AXIS_PLUGIN_HEAD, "webhook", "Webhook notifier", "1.0", "AGPL-3.0-or-later",
	"Tells an address when something happens: Discord, ntfy, Gotify, a Matrix room, or a server of yours that takes "
	"JSON.",
	settings, events, NULL, NULL, NULL, 0, activate, NULL, event, NULL, NULL, NULL, 150, 0, 2
});
