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
 *   - off:N in the plugin's store is the page's, like place:N: while it is
 *     there (a JSON object with "time" and "by", which the plugin does not
 *     read), destination N is switched off.  Nothing is sent to it and no
 *     event is held back for it, so that when it is switched on again it gets
 *     only what happens from then on.  What the grouping holds for it is
 *     dropped at the next tick.  A test to it that names it is still sent,
 *     and says that it is off; a test to every destination leaves it out and
 *     says so.  The page deletes the value when it switches the destination
 *     on or removes it.  The plugin neither writes nor deletes it.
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
 *   - group, group_quiet and group_wait (and "_2" to "_5"), added after the
 *     first version: "Off" or "By title", and two numbers of minutes
 *     (notice-grouping).  A destination whose group is not set groups by
 *     title, as the default says.
 * And for itself alone: tmp:settled:<event id> lists the destinations that
 * are done with an event, written as each is done while another still wants
 * the event, so that a retry sends to the others alone.  "1,3:404": 1 took
 * it, 3 gave it up when its server answered 404.  A retry of Axis's own sends
 * to neither; the first attempt, which "Deliver again" makes once more, sends
 * to one that gave up too, since an administrator may have corrected it.  A
 * list of the first version has numbers alone, each one that took it.  An
 * event held back for a destination is done for it, as one it took.  Axis
 * removes a value under tmp: seven days after it was last written.
 *
 * Grouping (notice-grouping).  For a destination that groups by title, the
 * events of a title's grabs, downloads and imports (and file.linked) that no
 * person asked for (their field by_hand is not "true"), but for an import
 * that needs a person or took some of the files only, are collected in a
 * window of the destination, the event's name and the title: the first is
 * sent at once and opens it, and the next ones are held back.  What is held
 * is sent as one summary by tick() when the title has been quiet for the
 * quiet time since the last one, or at the longest wait since the first one
 * held; a summary of one event is that event, sent as it would have been.  A
 * window that was quiet for the quiet time with nothing held is closed, and
 * the next event opens a new one.  tmp:group:<N> is destination N's list of
 * windows with their times (a key file, a group "<event> <title id>" each),
 * and tmp:hold:<N>:<event>:<title id> a window's whole state; both are
 * written again whenever the window changes, so a value is never seven days
 * old while it holds anything.  What is held survives a stop of Axis.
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

/* Whether the page switched destination @n off (off:N of the store).  An
 * answer that data_get() cannot give is "not off": the destination is sent
 * the event, as it was before the switch existed. */
static gboolean
is_off(
	const AxisPluginHost *host,
	guint                 n
){
	g_autofree gchar *key = g_strdup_printf("off:%u", n);
	g_autofree gchar *value = host->data_get(host, key);

	return value != NULL;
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
is_notice(const gchar *event)
{
	return strcmp(event, "attention.raised") == 0 || strcmp(event, "attention.ended") == 0;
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

/* What Axis does about a download that failed or is gone, from the fields
 * blocklist and retry; %NULL for another event, or one without them. */
static const gchar *
next_step(
	const AxisPluginHost *host,
	const AxisPluginCall *call
){
	const gchar *blocklist = host->field(host, call, "blocklist");
	const gchar *retry = host->field(host, call, "retry");
	gboolean blocked = strcmp(blocklist, "true") == 0;
	gboolean again = strcmp(retry, "true") == 0;

	if ((strcmp(call->name, "download.failed") != 0 && strcmp(call->name, "download.gone") != 0) ||
	    (*blocklist == '\0' && *retry == '\0'))
		return NULL;
	if (blocked && again)
		return "Axis puts the release on the blocklist and looks for another one.";
	if (blocked)
		return "Axis puts the release on the blocklist. It was chosen by hand, so Axis does not look for another: "
			"choose one in a manual search.";
	if (again)
		return "Axis looks for another release.";
	return "It was chosen by hand, so Axis does not look for another.";
}

/* @text on one line, whatever a name from outside has in it, and of a length
 * that every service takes. */
static gchar *
one_line(GString *text)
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
	if (line->len > 1500) {
		g_autofree gchar *cut = g_utf8_substring(line->str, 0, MIN(g_utf8_strlen(line->str, -1), 700));

		g_string_assign(line, cut);
	}
	return g_string_free(g_steal_pointer(&line), FALSE);
}

/* "Download failed: The Lantern Keepers (2031) S05E03,
 * The.Lantern.Keepers.S05E03.1080p.WEB-DL-GRP. It could not be repaired. Axis puts the release on the
 * blocklist and looks for another one.", "Not working: The disk Attic has
 * been offline for 25 minutes." and the like: the event's words, what it is
 * about (the title, its episodes, and for a grab or a download the release),
 * why, and what Axis does next.  A notice that ended says why: "Resolved:
 * The disk Attic is online again, after 25 minutes offline." when the reason
 * stands alone (it names what the notice was about), and otherwise what the
 * notice said after it: "Resolved: The disk was removed from Axis. Earlier:
 * The disk Attic has been offline for 25 minutes."; one told ended without a
 * reason, "No longer needs attention: " and what it said. */
static gchar *
sentence(
	const AxisPluginHost *host,
	const AxisPluginCall *call
){
	static const gchar *const subjects[] = {
		"title", "release", "file_path", "disk", "indexer", "client", "library", "worker", "job", "setting", "user", NULL
	};
	g_autoptr(GString) text = g_string_new(call->test ? "Test: " : "");

	if (is_notice(call->name)) {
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
		const gchar *episodes = host->field(host, call, "episodes");
		const gchar *release = host->field(host, call, "release");
		const gchar *next = next_step(host, call);
		g_autofree gchar *name = g_strdup(call->name);
		gboolean of_title = *host->field(host, call, "title") != '\0';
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
		/* Which of the title's episodes, and which release of it: the one
		 * thing the event is about. */
		if (of_title && *episodes != '\0')
			g_string_append_printf(text, " %s", episodes);
		if (of_title && *release != '\0' && (g_str_has_prefix(call->name, "grab.") ||
		    g_str_has_prefix(call->name, "download.")))
			g_string_append_printf(text, ", %s", release);
		if (*error != '\0')
			g_string_append_printf(text, ". %s", error);
		if (next != NULL)
			g_string_append_printf(text, "%s %s", *error != '\0' && strchr(".!?", error[strlen(error) - 1]) != NULL ?
				"" : ".", next);
	}
	return one_line(text);
}

/* @path, a page of Axis, as a link: %NULL when "Address of this Axis, for
 * links" is not set, or the path is not one that stays a link as it is (a
 * path of Axis has nothing else in it). */
static gchar *
absolute_link(
	const AxisPluginHost *host,
	const gchar          *path
){
	g_autofree gchar *address = host->setting(host, "axis_address");
	gsize length;
	const gchar *p;

	if (path == NULL || path[0] != '/')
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

/* What is sent to a destination of @kind: @text and @link (nullable) in the
 * service's form, and @json whole for JSON. */
static gchar *
body_for(
	const gchar *kind,
	const gchar *text,
	const gchar *link,
	const gchar *json
){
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
		g_string_append(out, json != NULL ? json : "{}");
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

/* Sends @text and @link (nullable), or @json for a JSON destination, to
 * destination @n: the status, or 0, and in @answer what came of it.  @txn is
 * the Matrix transaction's id, the same at every attempt; %NULL for a test,
 * which is its own each time. */
static guint
send_body(
	const AxisPluginHost  *host,
	guint                  n,
	const gchar           *txn,
	const gchar           *text,
	const gchar           *link,
	const gchar           *json,
	gchar                **answer
){
	g_autofree gchar *join_url = NULL;
	gboolean is_matrix;
	g_autofree gchar *url = setting_of(host, "url", n);
	g_autofree gchar *kind = setting_of(host, "kind", n);
	g_autofree gchar *token = setting_of(host, "token", n);
	g_autofree gchar *header = setting_of(host, "header", n);
	g_autofree gchar *body = body_for(kind, text, link, json);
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
		g_autofree gchar *made = NULL;
		g_autofree gchar *txn_part = NULL;
		gsize length = strlen(base);

		/* The same id for the same event and destination at every attempt, so
		 * that a homeserver that took it once sends nothing more; a test is
		 * its own each time. */
		made = txn != NULL ? g_strdup(txn) : g_strdup_printf("axis-test-%" G_GINT64_FORMAT "-%u", g_get_real_time(), n);
		txn_part = g_uri_escape_string(made, NULL, FALSE);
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
				*answer = g_strdup_printf("The account joined the room. The server answered %u.", status);
				return status;
			}
		}
		if (status == 403) {
			*answer = g_strdup("The homeserver answered 403: the account is not in the room and could not join it "
				"(invite it, or choose a room it can join), or it may not write there.");
			return status;
		}
	}
	if (problem != NULL)
		*answer = as_sentence(problem);
	else if (status == 0)
		*answer = g_strdup("The server did not answer.");
	else
		*answer = g_strdup_printf("The server answered %u.", status);
	return status;
}

/* Sends @call to destination @n: the status, or 0, and in @answer what came
 * of it. */
static guint
send_to(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	guint                  n,
	gchar                **answer
){
	g_autofree gchar *kind = setting_of(host, "kind", n);
	g_autofree gchar *text = sentence(host, call);
	g_autofree gchar *link = absolute_link(host, host->field(host, call, "link"));
	gboolean words = strcmp(kind, "Discord") == 0 || strcmp(kind, "ntfy") == 0 || strcmp(kind, "Matrix") == 0 ||
		strcmp(kind, "Gotify") == 0;
	g_autofree gchar *json = words ? NULL : host->call_json(host, call);
	g_autofree gchar *txn = call->test ? NULL : g_strdup_printf("axis-%s-%u", call->id, n);

	return send_body(host, n, txn, text, link, json, answer);
}

/* answer:N, for the page Notices: what destination @n last answered, of
 * @event. */
static void
remember_answer(
	const AxisPluginHost *host,
	const gchar          *event,
	gboolean              test,
	guint                 n,
	const gchar          *text
){
	g_autofree gchar *key = g_strdup_printf("answer:%u", n);
	g_autoptr(GString) value = g_string_new(NULL);

	g_string_append_printf(value, "{\"time\": %" G_GINT64_FORMAT ", \"event\": ", g_get_real_time() / G_USEC_PER_SEC);
	append_json(value, event);
	g_string_append_printf(value, ", \"test\": %s, \"text\": ", test ? "true" : "false");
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

/* ── Grouping repeated events ───────────────────────────────────── */

/* The kinds of a download's failure (the field failure), in the words of a
 * count of them. */
static const struct
{
	const gchar *kind;
	const gchar *words;
} failure_words[] = {
	{ "incomplete", "incomplete on Usenet" },
	{ "retention", "too old for the Usenet servers" },
	{ "repair", "could not be repaired" },
	{ "password", "locked with a password" },
	{ "unpack", "could not be unpacked" },
	{ "space", "could not be written" },
	{ "refused", "refused by the download client" },
	{ "aborted", "stopped by the download client" },
	{ "fetch", "could not be fetched" },
	{ "files", "lost at the download client" },
	{ "source", "for a reason that is not the release's" },
	{ "other", "for another reason" }
};

#define FAILURE_KINDS G_N_ELEMENTS(failure_words)

/* What a summary says of the events it stands for, one and more. */
static const struct
{
	const gchar *event;
	const gchar *one;
	const gchar *many;
} phrases[] = {
	{ "grab.decided", "release was chosen", "releases were chosen" },
	{ "grab.sent", "release was sent to a download client", "releases were sent to a download client" },
	{ "grab.failed", "grab failed", "grabs failed" },
	{ "grab.replaced", "grab was replaced by another", "grabs were replaced by others" },
	{ "download.started", "download started", "downloads started" },
	{ "download.finished", "download finished", "downloads finished" },
	{ "download.failed", "download failed", "downloads failed" },
	{ "download.removed", "download was removed", "downloads were removed" },
	{ "download.gone", "download is gone from its client", "downloads are gone from their client" },
	{ "download.stalled", "download stalled", "downloads stalled" },
	{ "import.started", "import started", "imports started" },
	{ "import.finished", "import finished", "imports finished" },
	{ "import.upgraded", "import replaced a file with a better one", "imports replaced a file with a better one" },
	{ "import.partial", "import took some of the files", "imports took some of the files" },
	{ "import.waiting", "import waits", "imports wait" },
	{ "import.dismissed", "import was dismissed", "imports were dismissed" },
	{ "file.linked", "file was taken into the library", "files were taken into the library" }
};

/* Windows of one destination at most: an event that would open one more is
 * sent at once.  The episodes' words a window keeps, and the ids of events it
 * held (so that one delivered again is not counted twice). */
#define MAX_WINDOWS 100
#define MAX_LABELS  200
#define MAX_IDS     50
/* The distinct episodes a window counts, and the season packs it notes.
 * Past either, the count is unknown and a summary does not state one. */
#define MAX_EPISODES 1000
#define MAX_PACKS    200
/* The most episodes one label may span ("S05E03-E40"). */
#define MAX_SPAN     100
/* How many labels a window of an older version kept at most. */
#define OLD_MAX_LABELS 40

/* Tries of a summary that its destination did not take, 1, 4, 16 and 64
 * minutes apart and so on; and the seconds a tick sends for, so that it
 * stays well within its deadline. */
#define SUMMARY_TRIES 6
#define TICK_BUDGET_S 60

/* Every window of every destination; and the windows whose summary is being
 * sent, "N <event> <title id>", which an event does not join meanwhile. */
static GMutex holding;
static GHashTable *flushing;

typedef struct
{
	gchar     *event;
	gchar     *title_id;
	gchar     *opener;    /* the id of the event that opened it */
	gint64     last;      /* the time of the last event in it */
	guint      held;
	gint64     first;     /* of the first held, and of the last */
	gint64     lasth;
	gchar     *first_id;
	guint      tries;     /* of its summary */
	gint64     retry;
	gchar     *title;
	gchar     *year;
	gchar     *title_kind;
	gchar     *page;      /* the title's own page in Axis */
	gint       season;    /* of all held: -1 none yet, -2 several or unknown */
	gboolean   known;     /* the episodes could all be counted (episodes, packs) */
	GPtrArray *episodes;  /* the distinct single episodes held, "5:3" (season:episode) */
	GPtrArray *packs;     /* the season packs held, "5:22" (season:episodes of it) */
	gboolean   cut;       /* a label was left out of labels: it was full or too long */
	GPtrArray *labels;
	guint      failures[FAILURE_KINDS];
	guint      facts;     /* held ones that said what Axis does next */
	guint      blocked;
	guint      retried;
	gchar     *missing;
	GPtrArray *ids;
	/* The one held, while it is the only one: as it is sent alone. */
	gchar     *one_id;
	gchar     *one_text;
	gchar     *one_link;
	gchar     *one_json;
} Window;

static void
window_free(Window *w)
{
	if (w == NULL)
		return;
	g_free(w->event);
	g_free(w->title_id);
	g_free(w->opener);
	g_free(w->first_id);
	g_free(w->title);
	g_free(w->year);
	g_free(w->title_kind);
	g_free(w->page);
	g_ptr_array_unref(w->episodes);
	g_ptr_array_unref(w->packs);
	g_ptr_array_unref(w->labels);
	g_free(w->missing);
	g_ptr_array_unref(w->ids);
	g_free(w->one_id);
	g_free(w->one_text);
	g_free(w->one_link);
	g_free(w->one_json);
	g_free(w);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Window, window_free)

/* What it holds goes; what it is and the ids it held stay. */
static void
window_empty(Window *w)
{
	w->held = 0;
	w->first = 0;
	w->lasth = 0;
	g_clear_pointer(&w->first_id, g_free);
	w->tries = 0;
	w->retry = 0;
	w->season = -1;
	w->known = TRUE;
	w->cut = FALSE;
	g_ptr_array_set_size(w->episodes, 0);
	g_ptr_array_set_size(w->packs, 0);
	g_ptr_array_set_size(w->labels, 0);
	memset(w->failures, 0, sizeof(w->failures));
	w->facts = 0;
	w->blocked = 0;
	w->retried = 0;
	g_clear_pointer(&w->missing, g_free);
	g_clear_pointer(&w->one_id, g_free);
	g_clear_pointer(&w->one_text, g_free);
	g_clear_pointer(&w->one_link, g_free);
	g_clear_pointer(&w->one_json, g_free);
}

static Window *
window_new(
	const gchar *event,
	const gchar *title_id
){
	Window *w = g_new0(Window, 1);

	w->event = g_strdup(event);
	w->title_id = g_strdup(title_id);
	w->episodes = g_ptr_array_new_with_free_func(g_free);
	w->packs = g_ptr_array_new_with_free_func(g_free);
	w->labels = g_ptr_array_new_with_free_func(g_free);
	w->ids = g_ptr_array_new_with_free_func(g_free);
	window_empty(w);
	return w;
}

static gchar *
window_key(
	guint        n,
	const gchar *event,
	const gchar *title_id
){
	return g_strdup_printf("tmp:hold:%u:%s:%s", n, event, title_id);
}

static gchar *
list_key(guint n)
{
	return g_strdup_printf("tmp:group:%u", n);
}

static gchar *
text_of(
	GKeyFile    *file,
	const gchar *key
){
	return g_key_file_get_string(file, "window", key, NULL);
}

static gint64
number_of(
	GKeyFile    *file,
	const gchar *group,
	const gchar *key
){
	return g_key_file_get_int64(file, group, key, NULL);
}

static void
list_into(
	GKeyFile    *file,
	const gchar *key,
	GPtrArray   *list
){
	g_auto(GStrv) items = g_key_file_get_string_list(file, "window", key, NULL, NULL);
	guint i;

	for (i = 0; items != NULL && items[i] != NULL; i++)
		g_ptr_array_add(list, g_strdup(items[i]));
}

/* The window under @key, or %NULL. */
static Window *
window_read(
	const AxisPluginHost *host,
	const gchar          *key
){
	g_autofree gchar *text = host->data_get(host, key);
	g_autoptr(GKeyFile) file = g_key_file_new();
	g_autofree gchar *event = NULL;
	g_autofree gchar *title_id = NULL;
	g_autofree gint *counts = NULL;
	gsize n_counts = 0;
	Window *w;
	guint i;

	if (text == NULL || !g_key_file_load_from_data(file, text, (gsize)-1, G_KEY_FILE_NONE, NULL))
		return NULL;
	event = text_of(file, "event");
	title_id = text_of(file, "title_id");
	if (event == NULL || title_id == NULL)
		return NULL;
	w = window_new(event, title_id);
	w->opener = text_of(file, "opener");
	w->last = number_of(file, "window", "last");
	w->held = (guint)number_of(file, "window", "held");
	w->first = number_of(file, "window", "first");
	w->lasth = number_of(file, "window", "lasth");
	w->first_id = text_of(file, "first_id");
	w->tries = (guint)number_of(file, "window", "tries");
	w->retry = number_of(file, "window", "retry");
	w->title = text_of(file, "title");
	w->year = text_of(file, "year");
	w->title_kind = text_of(file, "title_kind");
	w->page = text_of(file, "page");
	w->season = (gint)number_of(file, "window", "season");
	list_into(file, "labels", w->labels);
	/* A window an older version wrote has no distinct episodes: what it
	 * summed counted an episode once for each event, so its count is not
	 * known, and its labels were cut at OLD_MAX_LABELS. */
	if (g_key_file_has_key(file, "window", "counted", NULL)) {
		w->known = g_key_file_get_boolean(file, "window", "counted", NULL);
		w->cut = g_key_file_get_boolean(file, "window", "cut", NULL);
		list_into(file, "eps", w->episodes);
		list_into(file, "packs", w->packs);
	} else {
		w->known = FALSE;
		w->cut = w->labels->len >= OLD_MAX_LABELS;
	}
	counts = g_key_file_get_integer_list(file, "window", "failures", &n_counts, NULL);
	for (i = 0; counts != NULL && i < n_counts && i < FAILURE_KINDS; i++)
		w->failures[i] = (guint)MAX(counts[i], 0);
	w->facts = (guint)number_of(file, "window", "facts");
	w->blocked = (guint)number_of(file, "window", "blocked");
	w->retried = (guint)number_of(file, "window", "retried");
	w->missing = text_of(file, "missing");
	list_into(file, "ids", w->ids);
	w->one_id = text_of(file, "one_id");
	w->one_text = text_of(file, "one_text");
	w->one_link = text_of(file, "one_link");
	w->one_json = text_of(file, "one_json");
	if (w->opener == NULL)
		w->opener = g_strdup("");
	return w;
}

static void
put_text(
	GKeyFile    *file,
	const gchar *key,
	const gchar *value
){
	if (value != NULL)
		g_key_file_set_string(file, "window", key, value);
}

/* @w under @key, and its line in destination @n's list @list (written too).
 * Whether both were written. */
static gboolean
window_write(
	const AxisPluginHost *host,
	guint                 n,
	GKeyFile             *list,
	const gchar          *key,
	const Window         *w
){
	g_autoptr(GKeyFile) file = g_key_file_new();
	g_autofree gchar *group = g_strdup_printf("%s %s", w->event, w->title_id);
	g_autofree gchar *text = NULL;
	g_autofree gchar *lines = NULL;
	g_autofree gchar *where = list_key(n);
	gint counts[FAILURE_KINDS];
	guint i;

	put_text(file, "event", w->event);
	put_text(file, "title_id", w->title_id);
	put_text(file, "opener", w->opener);
	g_key_file_set_int64(file, "window", "last", w->last);
	g_key_file_set_int64(file, "window", "held", w->held);
	g_key_file_set_int64(file, "window", "first", w->first);
	g_key_file_set_int64(file, "window", "lasth", w->lasth);
	put_text(file, "first_id", w->first_id);
	g_key_file_set_int64(file, "window", "tries", w->tries);
	g_key_file_set_int64(file, "window", "retry", w->retry);
	put_text(file, "title", w->title);
	put_text(file, "year", w->year);
	put_text(file, "title_kind", w->title_kind);
	put_text(file, "page", w->page);
	g_key_file_set_int64(file, "window", "season", w->season);
	g_key_file_set_boolean(file, "window", "counted", w->known);
	g_key_file_set_boolean(file, "window", "cut", w->cut);
	if (w->episodes->len > 0)
		g_key_file_set_string_list(file, "window", "eps", (const gchar *const *)w->episodes->pdata,
			w->episodes->len);
	if (w->packs->len > 0)
		g_key_file_set_string_list(file, "window", "packs", (const gchar *const *)w->packs->pdata, w->packs->len);
	if (w->labels->len > 0)
		g_key_file_set_string_list(file, "window", "labels", (const gchar *const *)w->labels->pdata, w->labels->len);
	for (i = 0; i < FAILURE_KINDS; i++)
		counts[i] = (gint)w->failures[i];
	g_key_file_set_integer_list(file, "window", "failures", counts, FAILURE_KINDS);
	g_key_file_set_int64(file, "window", "facts", w->facts);
	g_key_file_set_int64(file, "window", "blocked", w->blocked);
	g_key_file_set_int64(file, "window", "retried", w->retried);
	put_text(file, "missing", w->missing);
	if (w->ids->len > 0)
		g_key_file_set_string_list(file, "window", "ids", (const gchar *const *)w->ids->pdata, w->ids->len);
	put_text(file, "one_id", w->one_id);
	put_text(file, "one_text", w->one_text);
	put_text(file, "one_link", w->one_link);
	put_text(file, "one_json", w->one_json);
	text = g_key_file_to_data(file, NULL, NULL);
	/* The list first: a window it does not name is never sent, and one it
	 * names that is not there is taken off it. */
	g_key_file_set_int64(list, group, "last", w->last);
	g_key_file_set_int64(list, group, "held", w->held);
	g_key_file_set_int64(list, group, "first", w->first);
	g_key_file_set_int64(list, group, "lasth", w->lasth);
	g_key_file_set_int64(list, group, "retry", w->retry);
	lines = g_key_file_to_data(list, NULL, NULL);
	return host->data_set(host, where, lines) && host->data_set(host, key, text);
}

/* The window @group of destination @n gone, from its list @list too. */
static void
window_drop(
	const AxisPluginHost *host,
	guint                 n,
	GKeyFile             *list,
	const gchar          *group
){
	g_autofree gchar *where = list_key(n);
	g_autofree gchar *event = g_strdup(group);
	gchar *space = strrchr(event, ' ');
	gsize count = 0;
	g_auto(GStrv) left = NULL;

	if (space != NULL) {
		g_autofree gchar *key = NULL;

		*space = '\0';
		key = window_key(n, event, space + 1);
		(void)host->data_set(host, key, NULL);
	}
	(void)g_key_file_remove_group(list, group, NULL);
	left = g_key_file_get_groups(list, &count);
	if (count == 0) {
		(void)host->data_set(host, where, NULL);
	} else {
		g_autofree gchar *lines = g_key_file_to_data(list, NULL, NULL);

		(void)host->data_set(host, where, lines);
	}
}

/* Destination @n's list of windows; empty when there is none. */
static GKeyFile *
list_read(
	const AxisPluginHost *host,
	guint                 n
){
	g_autofree gchar *key = list_key(n);
	g_autofree gchar *text = host->data_get(host, key);
	GKeyFile *file = g_key_file_new();

	if (text != NULL && !g_key_file_load_from_data(file, text, (gsize)-1, G_KEY_FILE_NONE, NULL)) {
		g_key_file_free(file);
		file = g_key_file_new();
	}
	return file;
}

static gboolean
groups_by_title(
	const AxisPluginHost *host,
	guint                 n
){
	g_autofree gchar *group = setting_of(host, "group", n);

	return strcmp(group, "By title") == 0;
}

/* Destination @n's setting @base, in minutes, as seconds. */
static gint64
seconds_of(
	const AxisPluginHost *host,
	const gchar          *base,
	guint                 n
){
	g_autofree gchar *key = n == 1 ? g_strdup(base) : g_strdup_printf("%s_%u", base, n);

	return MAX(host->setting_integer(host, key), 1) * 60;
}

/* Whether @call may be held back to be sent with others of its kind: an
 * event of a title's grab, download or import that no person asked for, and
 * not one that waits for a person (an import that needs one, or that took
 * some of the files only). */
static gboolean
may_be_held(
	const AxisPluginHost *host,
	const AxisPluginCall *call
){
	const gchar *title_id = host->field(host, call, "title_id");
	const gchar *p;

	if (call->test || strcmp(host->field(host, call, "by_hand"), "true") == 0 ||
	    strcmp(call->name, "import.needs-review") == 0 || strcmp(call->name, "import.partial") == 0)
		return FALSE;
	if (*title_id == '\0' || strlen(title_id) > 20)
		return FALSE;
	for (p = title_id; *p != '\0'; p++) {
		if (!g_ascii_isdigit(*p))
			return FALSE;
	}
	return g_str_has_prefix(call->name, "grab.") || g_str_has_prefix(call->name, "download.") ||
		g_str_has_prefix(call->name, "import.") || strcmp(call->name, "file.linked") == 0;
}

/* The title's own page, from a page of it: "/series/7" of
 * "/series/7/releases?episode=88", "/films/3" of "/films/3"; the Imports page
 * of an import's. */
static gchar *
title_page(const gchar *link)
{
	const gchar *p;

	if (g_str_has_prefix(link, "/imports/"))
		return g_strdup("/imports");
	if (!g_str_has_prefix(link, "/series/") && !g_str_has_prefix(link, "/films/"))
		return NULL;
	p = strchr(link + 1, '/') + 1;
	while (g_ascii_isdigit(*p))
		p++;
	return g_strndup(link, (gsize)(p - link));
}

/* Digits at @p, 1 to 4 of them, as a number (at least 0), and @p after
 * them; %FALSE when there are none or too many. */
static gboolean
label_number(
	const gchar **p,
	guint        *number
){
	guint digits = 0;

	*number = 0;
	while (g_ascii_isdigit(**p)) {
		if (++digits > 4)
			return FALSE;
		*number = *number * 10 + (guint)(**p - '0');
		(*p)++;
	}
	return digits > 0;
}

/* The words of the episodes of an event as what they stand for: "S05E03" is
 * one episode, "S05E03-E04" a short run of them, and "S05" a season pack.
 * Whether @label is of these forms: with @first and @last (both 0 for a
 * pack, which has no single episodes). */
static gboolean
label_parse(
	const gchar *label,
	guint       *season,
	guint       *first,
	guint       *last
){
	const gchar *p = label;

	*first = 0;
	*last = 0;
	if (*p++ != 'S' || !label_number(&p, season))
		return FALSE;
	if (*p == '\0')
		return TRUE;
	if (*p++ != 'E' || !label_number(&p, first))
		return FALSE;
	*last = *first;
	if (*p == '-') {
		p++;
		if (*p++ != 'E' || !label_number(&p, last) || *last < *first || *last - *first >= MAX_SPAN)
			return FALSE;
	}
	return *p == '\0' && *first > 0;
}

static gboolean
list_has(
	GPtrArray   *list,
	const gchar *item
){
	guint i;

	for (i = 0; i < list->len; i++) {
		if (strcmp(g_ptr_array_index(list, i), item) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The episodes of one event, from its words @label and its @count (as the
 * event gave them), added to what @w counts.  An episode is counted once
 * however many events name it; what cannot be counted, or does not fit,
 * makes the count of @w unknown. */
static void
window_count(
	Window      *w,
	const gchar *label,
	const gchar *count
){
	guint64 number = 0;
	gboolean have = g_ascii_string_to_unsigned(count, 10, 0, 100000, &number, NULL);
	guint season;
	guint first;
	guint last;
	guint e;

	if (!w->known)
		return;
	if (*label == '\0') {
		/* A movie's event, or a series' that did not say which: only a
		 * count above 0 means episodes that were not named. */
		w->known = !have || number == 0;
		return;
	}
	if (!label_parse(label, &season, &first, &last)) {
		w->known = FALSE;
		return;
	}
	if (first == 0) {
		/* A season pack: as many as the event said, of that season. */
		g_autofree gchar *prefix = g_strdup_printf("%u:", season);
		guint i;

		if (!have || number == 0) {
			w->known = FALSE;
			return;
		}
		for (i = 0; i < w->packs->len; i++) {
			const gchar *held = g_ptr_array_index(w->packs, i);

			if (g_str_has_prefix(held, prefix)) {
				guint64 before = g_ascii_strtoull(held + strlen(prefix), NULL, 10);

				if (number > before) {
					g_free(g_ptr_array_index(w->packs, i));
					w->packs->pdata[i] = g_strdup_printf("%u:%" G_GUINT64_FORMAT, season, number);
				}
				return;
			}
		}
		if (w->packs->len >= MAX_PACKS) {
			w->known = FALSE;
			return;
		}
		g_ptr_array_add(w->packs, g_strdup_printf("%u:%" G_GUINT64_FORMAT, season, number));
		return;
	}
	for (e = first; e <= last; e++) {
		g_autofree gchar *key = g_strdup_printf("%u:%u", season, e);

		if (list_has(w->episodes, key))
			continue;
		if (w->episodes->len >= MAX_EPISODES) {
			w->known = FALSE;
			return;
		}
		g_ptr_array_add(w->episodes, g_steal_pointer(&key));
	}
}

/* How many distinct episodes @w holds, in @count: those named one by one,
 * and for a season that has a pack, whichever is more of the pack's and the
 * ones named of it.  %FALSE when that is not known. */
static gboolean
window_episode_count(
	const Window *w,
	guint        *count
){
	g_autoptr(GHashTable) seasons = g_hash_table_new(g_direct_hash, g_direct_equal);
	GHashTableIter iter;
	gpointer value;
	guint i;

	*count = 0;
	if (!w->known)
		return FALSE;
	/* Each season's single episodes, then raised to its pack. */
	for (i = 0; i < w->episodes->len; i++) {
		guint season = (guint)g_ascii_strtoull(g_ptr_array_index(w->episodes, i), NULL, 10);

		g_hash_table_insert(seasons, GUINT_TO_POINTER(season), GUINT_TO_POINTER(
			GPOINTER_TO_UINT(g_hash_table_lookup(seasons, GUINT_TO_POINTER(season))) + 1));
	}
	for (i = 0; i < w->packs->len; i++) {
		const gchar *pack = g_ptr_array_index(w->packs, i);
		guint season = (guint)g_ascii_strtoull(pack, NULL, 10);
		guint size = (guint)g_ascii_strtoull(strchr(pack, ':') != NULL ? strchr(pack, ':') + 1 : "0", NULL, 10);

		if (size > GPOINTER_TO_UINT(g_hash_table_lookup(seasons, GUINT_TO_POINTER(season))))
			g_hash_table_insert(seasons, GUINT_TO_POINTER(season), GUINT_TO_POINTER(size));
	}
	g_hash_table_iter_init(&iter, seasons);
	while (g_hash_table_iter_next(&iter, NULL, &value))
		*count += GPOINTER_TO_UINT(value);
	return TRUE;
}

/* @call, held in @w: its facts counted, and kept whole while it is the only
 * one (@text, @link and @json: as it would have been sent). */
static void
window_add(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	Window               *w,
	const gchar          *text,
	const gchar          *link,
	const gchar          *json
){
	const gchar *season = host->field(host, call, "season");
	const gchar *count = host->field(host, call, "episode_count");
	const gchar *label = host->field(host, call, "episodes");
	const gchar *missing = host->field(host, call, "missing");
	const gchar *blocklist = host->field(host, call, "blocklist");
	const gchar *retry = host->field(host, call, "retry");
	g_autofree gchar *page = title_page(host->field(host, call, "link"));
	guint64 number = 0;
	guint i;

	w->held++;
	if (w->held == 1) {
		w->first = call->time;
		w->lasth = call->time;
		w->first_id = g_strdup(call->id);
		w->one_id = g_strdup(call->id);
		w->one_text = g_strdup(text);
		w->one_link = g_strdup(link);
		w->one_json = g_strdup(json);
	} else {
		g_clear_pointer(&w->one_id, g_free);
		g_clear_pointer(&w->one_text, g_free);
		g_clear_pointer(&w->one_link, g_free);
		g_clear_pointer(&w->one_json, g_free);
	}
	w->first = MIN(w->first, call->time);
	w->lasth = MAX(w->lasth, call->time);
	w->last = MAX(w->last, call->time);
	g_free(w->title);
	w->title = g_strdup(host->field(host, call, "title"));
	g_free(w->year);
	w->year = g_strdup(host->field(host, call, "year"));
	g_free(w->title_kind);
	w->title_kind = g_strdup(host->field(host, call, "title_kind"));
	if (page != NULL) {
		g_free(w->page);
		w->page = g_steal_pointer(&page);
	}
	if (!g_ascii_string_to_unsigned(season, 10, 0, 100000, &number, NULL))
		w->season = -2;
	else if (w->season == -1)
		w->season = (gint)number;
	else if (w->season != (gint)number)
		w->season = -2;
	window_count(w, label, count);
	if (*label != '\0' && !list_has(w->labels, label)) {
		if (w->labels->len < MAX_LABELS && strlen(label) <= 40)
			g_ptr_array_add(w->labels, g_strdup(label));
		else
			w->cut = TRUE;
	}
	if (strcmp(call->name, "download.failed") == 0) {
		const gchar *kind = host->field(host, call, "failure");
		guint found = FAILURE_KINDS - 1;

		for (i = 0; i < FAILURE_KINDS; i++) {
			if (strcmp(failure_words[i].kind, kind) == 0)
				found = i;
		}
		w->failures[found]++;
	}
	if (*blocklist != '\0' || *retry != '\0') {
		w->facts++;
		w->blocked += strcmp(blocklist, "true") == 0;
		w->retried += strcmp(retry, "true") == 0;
	}
	if (*missing != '\0') {
		g_free(w->missing);
		w->missing = g_strdup(missing);
	}
	g_ptr_array_add(w->ids, g_strdup(call->id));
	while (w->ids->len > MAX_IDS)
		g_ptr_array_remove_index(w->ids, 0);
}

/* Whether @call is held back for destination @n, to be sent with others of
 * its kind for its title; it is recorded so.  %FALSE: it is sent now, as the
 * first of its kind for the title (it opens a window) or as one that cannot
 * be held.  @text, @link and @json are the call as it would be sent. */
static gboolean
hold(
	const AxisPluginHost *host,
	const AxisPluginCall *call,
	guint                 n,
	const gchar          *text,
	const gchar          *link,
	const gchar          *json
){
	const gchar *title_id = host->field(host, call, "title_id");
	gint64 quiet = seconds_of(host, "group_quiet", n);
	g_autofree gchar *key = window_key(n, call->name, title_id);
	g_autofree gchar *group = g_strdup_printf("%s %s", call->name, title_id);
	g_autofree gchar *busy = g_strdup_printf("%u %s", n, group);
	g_autoptr(GKeyFile) list = NULL;
	g_autoptr(Window) w = NULL;
	gboolean held = FALSE;
	guint i;

	g_mutex_lock(&holding);
	if (flushing != NULL && g_hash_table_contains(flushing, busy)) {
		g_mutex_unlock(&holding);
		return FALSE;
	}
	list = list_read(host, n);
	if (g_key_file_has_group(list, group))
		w = window_read(host, key);
	/* Quiet for the quiet time with nothing held: closed, and this one opens
	 * a new window. */
	if (w != NULL && w->held == 0 && call->time - w->last >= quiet && strcmp(w->opener, call->id) != 0)
		g_clear_pointer(&w, window_free);
	if (w == NULL) {
		gsize count = 0;
		g_auto(GStrv) groups = g_key_file_get_groups(list, &count);

		/* Sent at once; and with no room for its window, nothing is held
		 * after it either. */
		if (count < MAX_WINDOWS || g_key_file_has_group(list, group)) {
			w = window_new(call->name, title_id);
			g_free(w->opener);
			w->opener = g_strdup(call->id);
			w->last = call->time;
			(void)window_write(host, n, list, key, w);
		}
	} else if (strcmp(w->opener, call->id) == 0) {
		/* The one that opened it, again: sent. */
	} else {
		for (i = 0; i < w->ids->len && !held; i++)
			held = strcmp(g_ptr_array_index(w->ids, i), call->id) == 0;
		if (!held) {
			window_add(host, call, w, text, link, json);
			held = window_write(host, n, list, key, w);
		}
	}
	g_mutex_unlock(&holding);
	return held;
}

/* "in the last 25 minutes", "in the last 3 hours": since @from, at @now. */
static gchar *
span_words(
	gint64 from,
	gint64 now
){
	gint64 minutes = MAX((now - from + 59) / 60, 1);

	if (minutes >= 120)
		return g_strdup_printf("in the last %" G_GINT64_FORMAT " hours", (minutes + 30) / 60);
	return g_strdup_printf("in the last %" G_GINT64_FORMAT " minute%s", minutes, minutes == 1 ? "" : "s");
}

/* "The Lantern Keepers (2031): 14 more downloads failed in the last 30 minutes (13
 * incomplete on Usenet, 1 could not be repaired). Axis put them on the
 * blocklist and is looking for other releases. Episodes: S05E03, S05E04 and
 * 12 more. 9 episodes still have no file." and the like: what @w holds, at
 * @now. */
static gchar *
summary_text(
	const Window *w,
	gint64        now
){
	g_autoptr(GString) text = g_string_new(w->title != NULL && *w->title != '\0' ? w->title : "A title");
	g_autofree gchar *span = span_words(w->first, now);
	const gchar *one = NULL;
	const gchar *many = NULL;
	g_autofree gchar *for_episodes = NULL;
	guint distinct = 0;
	guint i;

	if (w->year != NULL && *w->year != '\0')
		g_string_append_printf(text, " (%s)", w->year);
	if (window_episode_count(w, &distinct) && distinct > 0)
		for_episodes = g_strdup_printf(" for %u episode%s", distinct, distinct == 1 ? "" : "s");
	for (i = 0; i < G_N_ELEMENTS(phrases); i++) {
		if (strcmp(phrases[i].event, w->event) == 0) {
			one = phrases[i].one;
			many = phrases[i].many;
		}
	}
	if (strcmp(w->event, "import.finished") == 0 && distinct > 0 && for_episodes != NULL)
		g_string_append_printf(text, ": %u more episode%s imported %s", distinct, distinct == 1 ? " was" :
			"s were", span);
	else if (one != NULL)
		g_string_append_printf(text, ": %u more %s%s %s", w->held, w->held == 1 ? one : many,
			for_episodes != NULL ? for_episodes : "", span);
	else
		g_string_append_printf(text, ": %u more events %s%s %s", w->held, w->event,
			for_episodes != NULL ? for_episodes : "", span);
	if (strcmp(w->event, "download.failed") == 0) {
		gboolean first = TRUE;

		g_string_append(text, " (");
		for (i = 0; i < FAILURE_KINDS; i++) {
			if (w->failures[i] == 0)
				continue;
			g_string_append_printf(text, "%s%u %s", first ? "" : ", ", w->failures[i], failure_words[i].words);
			first = FALSE;
		}
		g_string_append(text, ")");
		if (first)
			g_string_truncate(text, text->len - 3);
	}
	g_string_append_c(text, '.');
	/* What Axis does about them, when each said so. */
	if (w->facts == w->held && w->facts > 0) {
		if (w->blocked == w->held && w->retried == w->held)
			g_string_append(text, " Axis put them on the blocklist and is looking for other releases.");
		else if (w->blocked == w->held && w->retried == 0)
			g_string_append(text, " Axis put them on the blocklist. They were chosen by hand, so Axis does not look "
				"for others.");
		else if (w->blocked == w->held)
			g_string_append_printf(text, " Axis put them on the blocklist and is looking for other releases for %u of "
				"them.", w->retried);
		else if (w->blocked == 0 && w->retried == w->held)
			g_string_append(text, " Axis is looking for other releases.");
		else if (w->blocked > 0 || w->retried > 0)
			g_string_append_printf(text, " Axis put %u of them on the blocklist and is looking for other releases for "
				"%u.", w->blocked, w->retried);
	}
	if (w->labels->len > 0) {
		guint shown = MIN(w->labels->len, 10);
		guint more = w->labels->len - shown;

		/* Whole when nothing was left out of the list; else the ones that
		 * were kept and shown, and how many more were kept (or more than
		 * that, when the list was full and some were dropped). */
		g_string_append(text, w->labels->len == 1 && !w->cut ? " Episode: " : " Episodes: ");
		for (i = 0; i < shown; i++)
			g_string_append_printf(text, "%s%s", i == 0 ? "" : i + 1 == shown && more == 0 && !w->cut ? " and " :
				", ", (const gchar *)g_ptr_array_index(w->labels, i));
		if (w->cut && more > 0)
			g_string_append_printf(text, " and more than %u more", more);
		else if (w->cut)
			g_string_append(text, " and more");
		else if (more > 0)
			g_string_append_printf(text, " and %u more", more);
		g_string_append_c(text, '.');
	}
	if (w->missing != NULL && strcmp(w->missing, "0") != 0 && *w->missing != '\0')
		g_string_append_printf(text, " %s episode%s still %s no file.", w->missing, strcmp(w->missing, "1") == 0 ? "" :
			"s", strcmp(w->missing, "1") == 0 ? "has" : "have");
	return one_line(text);
}

/* The page a summary of @w links to: the title's, at the season when every
 * one held was of one. */
static gchar *
summary_path(const Window *w)
{
	if (w->page == NULL || *w->page == '\0')
		return NULL;
	if (g_str_has_prefix(w->page, "/series/") && w->season >= 0)
		return g_strdup_printf("%s?season=%d", w->page, w->season);
	return g_strdup(w->page);
}

static void
json_field(
	GString     *out,
	const gchar *name,
	const gchar *value,
	gboolean    *first
){
	if (value == NULL || *value == '\0')
		return;
	g_string_append(out, *first ? "" : ",");
	append_json(out, name);
	g_string_append_c(out, ':');
	append_json(out, value);
	*first = FALSE;
}

/* The summary of @w as a JSON destination is sent it: an event "summary"
 * whose fields say what it stands for (docs/26-get-notices-outside-axis.md). */
static gchar *
summary_json(
	const Window *w,
	gint64        now,
	guint         attempt,
	const gchar  *text,
	const gchar  *path
){
	g_autoptr(GString) out = g_string_new("{\"event\":\"summary\",\"id\":");
	g_autoptr(GString) failures = g_string_new(NULL);
	g_autofree gchar *id = g_strdup_printf("group-%s", w->first_id != NULL ? w->first_id : "0");
	g_autofree gchar *count = g_strdup_printf("%u", w->held);
	g_autofree gchar *first_time = g_strdup_printf("%" G_GINT64_FORMAT, w->first);
	g_autofree gchar *last_time = g_strdup_printf("%" G_GINT64_FORMAT, w->lasth);
	g_autofree gchar *episodes = NULL;
	guint distinct = 0;
	g_autofree gchar *season = w->season >= 0 ? g_strdup_printf("%d", w->season) : NULL;
	g_autofree gchar *labels = NULL;
	gboolean first = TRUE;
	guint i;

	if (window_episode_count(w, &distinct) && distinct > 0)
		episodes = g_strdup_printf("%u", distinct);
	for (i = 0; i < FAILURE_KINDS; i++) {
		if (w->failures[i] > 0)
			g_string_append_printf(failures, "%s%s=%u", failures->len > 0 ? "," : "", failure_words[i].kind,
				w->failures[i]);
	}
	for (i = 0; i < w->labels->len; i++) {
		gchar *joined = g_strconcat(labels != NULL ? labels : "", labels != NULL ? ", " : "",
			(const gchar *)g_ptr_array_index(w->labels, i), NULL);

		g_free(labels);
		labels = joined;
	}
	append_json(out, id);
	g_string_append_printf(out, ",\"time\":%" G_GINT64_FORMAT ",\"attempt\":%u,\"test\":false,\"fields\":{", now,
		attempt);
	json_field(out, "summary_of", w->event, &first);
	json_field(out, "title", w->title, &first);
	json_field(out, "title_id", w->title_id, &first);
	json_field(out, "title_kind", w->title_kind, &first);
	json_field(out, "year", w->year, &first);
	json_field(out, "count", count, &first);
	json_field(out, "first", first_time, &first);
	json_field(out, "last", last_time, &first);
	json_field(out, "failures", failures->str, &first);
	json_field(out, "episodes", labels, &first);
	json_field(out, "episode_count", episodes, &first);
	json_field(out, "season", season, &first);
	json_field(out, "missing", w->missing, &first);
	json_field(out, "link", path, &first);
	json_field(out, "text", text, &first);
	g_string_append(out, "}}");
	return g_string_free(g_steal_pointer(&out), FALSE);
}

static void
flushing_set(
	const gchar *busy,
	gboolean     on
){
	if (flushing == NULL)
		flushing = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	if (on)
		g_hash_table_add(flushing, g_strdup(busy));
	else
		g_hash_table_remove(flushing, busy);
}

/* Sends what window @group of destination @n holds, at @now: alone when it
 * is one event, as one summary otherwise.  Taken, given up or tried for the
 * last time, it is emptied, and closed when the title is quiet; else it is
 * tried again later. */
static void
flush_window(
	const AxisPluginHost *host,
	guint                 n,
	const gchar          *group,
	gint64                now
){
	g_autofree gchar *event = g_strdup(group);
	g_autofree gchar *busy = g_strdup_printf("%u %s", n, group);
	g_autofree gchar *key = NULL;
	g_autofree gchar *name = name_of(host, n);
	g_autofree gchar *text = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *link = NULL;
	g_autofree gchar *json = NULL;
	g_autofree gchar *txn = NULL;
	g_autofree gchar *answer = NULL;
	g_autoptr(GKeyFile) list = NULL;
	g_autoptr(Window) w = NULL;
	gchar *space = strrchr(event, ' ');
	gint64 quiet = seconds_of(host, "group_quiet", n);
	gboolean grouped = groups_by_title(host, n);
	gboolean took;
	gboolean final;
	guint status;
	guint held;

	if (space == NULL)
		return;
	*space = '\0';
	key = window_key(n, event, space + 1);
	g_mutex_lock(&holding);
	list = list_read(host, n);
	w = g_key_file_has_group(list, group) ? window_read(host, key) : NULL;
	if (w == NULL || w->held == 0) {
		/* Nothing to send: a list that said otherwise is put right. */
		if (w == NULL)
			window_drop(host, n, list, group);
		else
			(void)window_write(host, n, list, key, w);
		flushing_set(busy, FALSE);
		g_mutex_unlock(&holding);
		return;
	}
	g_mutex_unlock(&holding);
	/* (Nobody adds to it meanwhile: it is flushing.) */
	if (w->held == 1 && w->one_text != NULL) {
		text = g_strdup(w->one_text);
		path = g_strdup(w->one_link);
		json = g_strdup(w->one_json);
		txn = g_strdup_printf("axis-%s-%u", w->one_id, n);
	} else {
		text = summary_text(w, now);
		path = summary_path(w);
		json = summary_json(w, now, w->tries + 1, text, path);
		txn = g_strdup_printf("axis-group-%s-%u", w->first_id != NULL ? w->first_id : "0", n);
	}
	link = absolute_link(host, path);
	status = send_body(host, n, txn, text, link, json, &answer);
	took = status >= 200 && status < 300;
	final = took || status == 400 || status == 401 || status == 403 || status == 404 || status == 410 ||
		w->tries + 1 >= SUMMARY_TRIES;
	held = w->held;
	g_mutex_lock(&holding);
	g_clear_pointer(&list, g_key_file_free);
	list = list_read(host, n);
	if (final) {
		gboolean closed = !grouped || now - w->lasth >= quiet;

		w->last = MAX(w->last, w->lasth);
		window_empty(w);
		if (closed)
			window_drop(host, n, list, group);
		else
			(void)window_write(host, n, list, key, w);
	} else {
		w->tries++;
		w->retry = now + (G_GINT64_CONSTANT(60) << (2 * (w->tries - 1)));
		(void)window_write(host, n, list, key, w);
	}
	flushing_set(busy, FALSE);
	g_mutex_unlock(&holding);
	if (!took) {
		g_autofree gchar *said = g_strdup_printf("%s: what was held back of %u event%s %s could not be sent%s: %s", name,
			held, held == 1 ? "" : "s", event, final ? ", and was given up" : " and is tried again later", answer);

		host->log(host, G_LOG_LEVEL_MESSAGE, said);
	}
	if (final && !took) {
		g_autofree gchar *ended = given_up(answer);

		remember_answer(host, event, FALSE, n, ended);
	} else {
		remember_answer(host, event, FALSE, n, answer);
	}
}

/* What destination @n holds that is due, sent; and the windows that are
 * closed, removed.  All of it at once when the destination no longer groups,
 * and none of it, with a word in the log, when it has no address any more or
 * is switched off.
 * %FALSE when the time of the tick ran out. */
static gboolean
flush_destination(
	const AxisPluginHost *host,
	guint                 n,
	gint64                now,
	gint64                until
){
	g_autoptr(GKeyFile) list = NULL;
	g_autoptr(GPtrArray) due = g_ptr_array_new_with_free_func(g_free);
	g_auto(GStrv) groups = NULL;
	gint64 quiet = seconds_of(host, "group_quiet", n);
	gint64 longest = seconds_of(host, "group_wait", n);
	gboolean grouped = groups_by_title(host, n);
	gboolean gone = FALSE;
	gsize count = 0;
	guint dropped = 0;
	guint i;

	g_mutex_lock(&holding);
	list = list_read(host, n);
	groups = g_key_file_get_groups(list, &count);
	if (count > 0)
		gone = !in_use(host, n) || is_off(host, n);
	if (gone) {
		for (i = 0; groups[i] != NULL; i++) {
			dropped += (guint)number_of(list, groups[i], "held");
			window_drop(host, n, list, groups[i]);
		}
		g_mutex_unlock(&holding);
		if (dropped > 0) {
			g_autofree gchar *said = g_strdup_printf("destination %u has no address any more or is switched off: "
				"%u event%s held back for it %s dropped", n, dropped, dropped == 1 ? "" : "s", dropped == 1 ? "was" : "were");

			host->log(host, G_LOG_LEVEL_MESSAGE, said);
		}
		return TRUE;
	}
	for (i = 0; groups != NULL && groups[i] != NULL; i++) {
		g_autofree gchar *busy = g_strdup_printf("%u %s", n, groups[i]);
		gint64 last = number_of(list, groups[i], "last");
		gint64 held = number_of(list, groups[i], "held");
		gint64 first = number_of(list, groups[i], "first");
		gint64 lasth = number_of(list, groups[i], "lasth");
		gint64 retry = number_of(list, groups[i], "retry");

		if (flushing != NULL && g_hash_table_contains(flushing, busy))
			continue;
		if (held == 0) {
			if (now - last >= quiet || !grouped)
				window_drop(host, n, list, groups[i]);
			continue;
		}
		if (now >= retry && (!grouped || now - lasth >= quiet || now - first >= longest)) {
			flushing_set(busy, TRUE);
			g_ptr_array_add(due, g_strdup(groups[i]));
		}
	}
	g_mutex_unlock(&holding);
	for (i = 0; i < due->len; i++) {
		if (g_get_monotonic_time() < until) {
			flush_window(host, n, g_ptr_array_index(due, i), now);
		} else {
			g_autofree gchar *busy = g_strdup_printf("%u %s", n, (const gchar *)g_ptr_array_index(due, i));

			g_mutex_lock(&holding);
			flushing_set(busy, FALSE);
			g_mutex_unlock(&holding);
		}
	}
	return g_get_monotonic_time() < until;
}

static gboolean
tick(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	gint64 until = g_get_monotonic_time() + TICK_BUDGET_S * G_USEC_PER_SEC;
	guint n;

	for (n = 1; n <= DESTINATIONS; n++)
		(void)flush_destination(host, n, call->time, until);
	return TRUE;
}

static gboolean
event(
	const AxisPluginHost  *host,
	const AxisPluginCall  *call,
	gchar                **reason
){
	const gchar *only = call->test ? host->field(host, call, "destination") : "";
	g_autofree gchar *settled_key = g_strdup_printf("tmp:settled:%s", call->id);
	g_autoptr(GPtrArray) parts = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *single = NULL;
	g_autofree gchar *single_json = NULL;
	/* At the first attempt, which "Deliver again" makes once more, one that
	 * gave the event up is sent it again; at a retry of Axis's own, not. */
	gboolean again_to_given_up = call->attempt <= 1;
	gboolean holdable = may_be_held(host, call);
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

		if (!in_use(host, n) || !(call->test || has_line(chosen, call->name)))
			continue;
		/* One that is switched off is sent nothing, and nothing is kept for
		 * it: it is done with the event as one that is not there. */
		if (is_off(host, n)) {
			if (call->test) {
				g_autofree gchar *name = name_of(host, n);

				g_ptr_array_add(parts, g_strdup_printf("%s: Off, so no test was sent.", name));
			}
			continue;
		}
		wanted |= 1u << n;
	}
	if (wanted == 0) {
		if (call->test && parts->len > 0)
			tell(host, parts);
		else if (call->test)
			host->reason(host, "No address is set.");
		return TRUE;
	}
	/* 2. Who is done with it, from an attempt before.  A test keeps no list.
	 * (data_get() answers NULL also when the database did not: the event is
	 * then sent to all again, at least once as ever.) */
	memset(&settled, 0, sizeof(settled));
	if (!call->test) {
		g_autofree gchar *list = host->data_get(host, settled_key);

		if (list != NULL) {
			settled_from(list, &settled);
			listed = TRUE;
		}
	}
	/* 3. Each of the others in turn: held back, or sent. */
	for (n = 1; n <= DESTINATIONS; n++) {
		g_autofree gchar *name = NULL;
		g_autofree gchar *text = NULL;
		g_autofree gchar *before = NULL;
		gboolean took;
		gboolean final;
		gboolean held = FALSE;
		guint status = 0;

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
		if (holdable && groups_by_title(host, n)) {
			if (single == NULL) {
				single = sentence(host, call);
				single_json = host->call_json(host, call);
			}
			held = hold(host, call, n, single, host->field(host, call, "link"), single_json);
		}
		if (held) {
			took = TRUE;
			final = TRUE;
			text = g_strdup("Held back, to be sent with the others of its kind for the title.");
		} else {
			status = send_to(host, call, n, &text);
			took = status >= 200 && status < 300;
			/* It will not take it later either: not worth an hour of trying. */
			final = took || status == 400 || status == 401 || status == 403 || status == 404 || status == 410;
		}
		/* A test that names a destination that is off is sent, and says so. */
		if (call->test && *only != '\0' && is_off(host, n)) {
			g_autofree gchar *said = g_strdup_printf("%s This destination is off, so only this test was sent.", text);

			g_free(text);
			text = g_steal_pointer(&said);
		}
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
				listed = host->data_set(host, settled_key, *after != '\0' ? after : NULL) || listed;
		}
		if (!held)
			remember_answer(host, call->name, call->test, n, text);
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
		(void)host->data_set(host, settled_key, NULL);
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
	{ "events" S, AXIS_PLUGIN_SETTING_EVENTS, "Destination " #N ": Events", NULL, "", 0, 0, NULL }, \
	{ "group" S, AXIS_PLUGIN_SETTING_CHOICE, "Destination " #N ": Group repeated events", "By title: the first " \
	  "event of a kind for a title is sent at once, and the next ones of that kind for it are held back and sent " \
	  "together, when the title has been quiet for the quiet time or at the longest wait. What a person asked for, " \
	  "Needs attention and an import that needs a person or took some of the files only are always sent at once. " \
	  "Off: every event at once.", \
	  "By title", 0, 0, "Off|By title" }, \
	{ "group_quiet" S, AXIS_PLUGIN_SETTING_INTEGER, "Destination " #N ": Quiet time, in minutes", "What is held " \
	  "back for a title is sent when no event of its kind came for it for this long.", "5", 1, 120, NULL }, \
	{ "group_wait" S, AXIS_PLUGIN_SETTING_INTEGER, "Destination " #N ": Longest wait, in minutes", "What is held " \
	  "back for a title is sent at the latest this long after the first of it, however many more come.", "30", 1, \
	  1440, NULL }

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
	settings, events, NULL, NULL, NULL, 0, activate, NULL, event, NULL, NULL, NULL, 150, 0, 2, tick
});
