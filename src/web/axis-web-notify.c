/*
 * axis-web-notify.c - the page Notices: where the Webhook notifier sends
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * What the page relies on is written at the head of plugins/webhook.c: the
 * keys of each destination's settings (name, kind, url, room, token, header
 * and events for the first; the same with "_2" to "_5" after them for the
 * others), the field "destination" of a test, the value answer:N that the
 * plugin writes after each attempt to send to destination N, the key place:N
 * that the page keeps in the plugin's store (below), and activate()'s checks,
 * which the page makes from a copy before it saves.  What the
 * page draws of a field (its label, its help, the services to choose from)
 * is what the plugin declares, so that a service or a field it gains is on
 * the page without a change here; the Room field is drawn while one of the
 * services is Matrix, the only one that uses it.
 *
 * A destination keeps its number.  Remove clears its settings in place and
 * moves no other: an event that is tried again names the destinations that
 * are done with it by their numbers (tmp:settled:<event id>).
 *
 * So a number alone does not say which destination a form was drawn for.
 * Each destination the page adds gets an id of its own, kept in the plugin's
 * store as place:N (not under tmp:, which Axis removes after seven days) and
 * deleted when the page removes it.  The form of a change and the page that
 * asks before a removal carry it, and a post whose id is not the one of the
 * destination in that place now changes nothing: it was drawn for one that
 * was removed since, and another may hold its place, with a token of its
 * own.  A place set up on the plugin's own page has no id, and a form that
 * carries none matches it.  The plugin's page knows nothing of the id: a
 * destination replaced there keeps the id of the one before.
 *
 * An address and a token are secrets.  They go in and never come out: in no
 * page, log line, error or address.  What a destination last answered is
 * read from the plugin's store, as data that may be anything.
 *
 * Everything that calls the plugin manager or the database runs on a worker
 * thread and is answered from the main loop, as the Plugins pages do.
 */

#include "web/axis-web-notify.h"

#include <string.h>

#include <htmx-glib.h>
#include <json-glib/json-glib.h>

#include "core/axis-error.h"
#include "web/axis-secret.h"
#include "web/axis-web-activity.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-plugins.h"
#include "web/axis-web-settings-private.h"
#include "web/axis-web-table.h"

#define ADD axis_web_settings_add

#define PAGE        AXIS_WEB_NOTIFY_PAGE
#define PLUGIN      AXIS_WEB_NOTIFY_PLUGIN
#define MOST        AXIS_WEB_NOTIFY_MOST
#define PLUGIN_PAGE "/admin/plugins/" PLUGIN
#define MAX_PENDING 8
/* A test waits for its server: up to 25 seconds for each destination. */
#define MAX_TESTS   2
/* What is shown of what a server answered, and of a name. */
#define ANSWER_CHARS 300
#define NAME_CHARS   60

#define INTRO "Axis can tell you when something needs you, also when you are not looking at it: on your phone " \
	"through ntfy or Gotify, in a Discord channel or a Matrix room, or on a server of your own. Each place is a " \
	"destination, and each destination gets the events you choose. The plugin Webhook notifier sends them."

/* The settings of one destination, by the first one's keys. */
enum
{
	PART_NAME,
	PART_KIND,
	PART_URL,
	PART_ROOM,
	PART_TOKEN,
	PART_HEADER,
	PART_EVENTS,
	N_PARTS
};

static const gchar *const parts[N_PARTS] = { "name", "kind", "url", "room", "token", "header", "events" };

/* What a new destination hears of. */
static const gchar *const offered[] = {
	"attention.raised", "attention.ended", "download.failed", "import.needs-review", "import.finished", NULL
};

/* The events of Needs attention, first in the list of events. */
static const gchar *const first[] = { "attention.raised", "attention.ended", NULL };

struct _AxisWebNotify
{
	AxisPluginManager *manager;
	AxisDbPool        *pool;
	gboolean           plugins_off;
	/* One change of the destinations at a time: an added one takes the
	 * first place that is free when it is saved. */
	GMutex             writing;
	guint              pending;
	guint              tests_pending;
	gboolean           stopping;
};

typedef enum
{
	ACTION_SHOW,
	ACTION_FORM,   /* a destination's form; a new one's when n is 0 */
	ACTION_ASK,    /* the page that asks before a removal */
	ACTION_SAVE,
	ACTION_REMOVE,
	ACTION_TEST,
	ACTION_COMMON  /* the settings for every destination */
} Action;

/* What the page says first. */
typedef enum
{
	STATE_PLUGINS_OFF,
	STATE_NOT_LOADED,
	STATE_NO_NOTIFIER,
	STATE_OFF,
	STATE_CHANGED,
	STATE_NOT_STARTED,
	STATE_OUT_OF_SERVICE,
	STATE_ON
} State;

/* What a form carried: %NULL for a field it did not have. */
typedef struct
{
	gchar    *values[N_PARTS]; /* url and token are secrets */
	gboolean  events_shown;
	gboolean  remove_token;
	gchar    *place;           /* the id of the destination it was drawn for */
	gchar    *axis_address;
	gchar    *timeout;
} Form;

/* What destination N last answered, as the plugin wrote it. */
typedef struct
{
	gboolean  there;
	gboolean  readable;
	gint64    time;
	gchar    *event;
	gboolean  test;
	gchar    *text;
} Answer;

typedef struct
{
	AxisWebNotify  *owner;
	HtmxRequest    *request;
	HtmxResponse   *deferred;
	Action          action;
	guint           n;        /* the destination, 1 to MOST; 0: a new one */
	gchar          *user;
	Form            form;
	/* What was found. */
	AxisPluginView *view;
	gchar          *safe;     /* why this start loads no plugin */
	Answer          answers[MOST + 1];
	gboolean        added;    /* a new destination was asked for (n is 0 until it has its place) */
	gboolean        blocked;  /* the state did not let the action run */
	gboolean        missing;  /* no such destination */
	gboolean        done;     /* the change was made */
	gboolean        stale;    /* the form was drawn for another destination: nothing was saved */
	gchar          *place;    /* the id of the destination in place n now; "" for none */
	gchar          *partly;   /* what was done before a step failed, as the start of a sentence */
	gchar          *text;     /* what a test came to */
	gboolean        took;     /* a test: the destination took it */
	gchar          *problem;  /* a mistake of the form: nothing was saved */
	GError         *error;    /* what the plugin manager or the database refused */
} Work;

static void
form_clear(Form *form)
{
	guint i;

	for (i = 0; i < N_PARTS; i++) {
		if (i == PART_URL || i == PART_TOKEN)
			axis_secret_free(form->values[i]);
		else
			g_free(form->values[i]);
		form->values[i] = NULL;
	}
	g_clear_pointer(&form->place, g_free);
	g_clear_pointer(&form->axis_address, g_free);
	g_clear_pointer(&form->timeout, g_free);
}

static void
work_free(Work *work)
{
	guint i;

	g_clear_object(&work->request);
	g_clear_object(&work->deferred);
	g_free(work->user);
	form_clear(&work->form);
	axis_plugin_view_free(work->view);
	g_free(work->safe);
	for (i = 0; i <= MOST; i++) {
		g_free(work->answers[i].event);
		g_free(work->answers[i].text);
	}
	g_free(work->place);
	g_free(work->partly);
	g_free(work->text);
	g_free(work->problem);
	g_clear_error(&work->error);
	g_free(work);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Work, work_free)

/* ── The plugin's settings ──────────────────────────────────────── */

/* The key of destination @n's @part: the first version's for the first. */
static gchar *
key_of(
	guint        n,
	const gchar *part
){
	return n == 1 ? g_strdup(part) : g_strdup_printf("%s_%u", part, n);
}

/* The place of setting @key in @view, or -1. */
static gint
index_of(
	const AxisPluginView *view,
	const gchar          *key
){
	guint i;

	for (i = 0; view != NULL && i < view->n_settings; i++) {
		if (g_strcmp0(view->settings[i].key, key) == 0)
			return (gint)i;
	}
	return -1;
}

/* The place of destination @n's @part in @view, or -1 when the plugin has
 * no such setting. */
static gint
part_index(
	const AxisPluginView *view,
	guint                 n,
	const gchar          *part
){
	g_autofree gchar *key = key_of(n, part);

	return index_of(view, key);
}

/* Its value as text ("" for a secret, which is never read). */
static const gchar *
value_at(
	const AxisPluginView *view,
	gint                  index
){
	return index >= 0 && view->values[index] != NULL ? view->values[index] : "";
}

static gboolean
is_set(
	const AxisPluginView *view,
	guint                 n,
	const gchar          *part
){
	gint index = part_index(view, n, part);

	return index >= 0 && view->is_set[index];
}

/* Whether the plugin has a destination @n: an address, a service and its
 * events (a version of it before several destinations has the first). */
static gboolean
has_destination(
	const AxisPluginView *view,
	guint                 n
){
	return n >= 1 && n <= MOST && part_index(view, n, "url") >= 0 && part_index(view, n, "kind") >= 0 &&
		part_index(view, n, "events") >= 0;
}

/* How many destinations the plugin has: 0 while Axis does not know its
 * settings, before it ran once. */
static guint
places(const AxisPluginView *view)
{
	guint n = 0;

	while (n < MOST && has_destination(view, n + 1))
		n++;
	return n;
}

/* A destination is in use while its address is set. */
static gboolean
in_use(
	const AxisPluginView *view,
	guint                 n
){
	return has_destination(view, n) && is_set(view, n, "url");
}

static guint
first_free(const AxisPluginView *view)
{
	guint n;

	for (n = 1; n <= places(view); n++) {
		if (!in_use(view, n))
			return n;
	}
	return 0;
}

/* What destination @n is called, as the plugin calls it: its name, or
 * "Destination N". */
static gchar *
name_of(
	const AxisPluginView *view,
	guint                 n
){
	g_autofree gchar *name = g_strdup(value_at(view, part_index(view, n, "name")));

	g_strstrip(name);
	if (*name == '\0' || !g_utf8_validate(name, -1, NULL))
		return g_strdup_printf("Destination %u", n);
	if (g_utf8_strlen(name, -1) > NAME_CHARS)
		return g_utf8_substring(name, 0, NAME_CHARS);
	return g_steal_pointer(&name);
}

/* The label the plugin gives a destination's field, without "Destination N: ". */
static const gchar *
label_of(
	const AxisPluginSetting *s,
	guint                    n
){
	g_autofree gchar *prefix = g_strdup_printf("Destination %u: ", n);
	const gchar *label = s->label != NULL ? s->label : s->key;

	return g_str_has_prefix(label, prefix) ? label + strlen(prefix) : label;
}

/* The services the plugin offers for destination @n. */
static gchar **
services_of(
	const AxisPluginView *view,
	guint                 n
){
	gint index = part_index(view, n, "kind");

	if (index < 0 || view->settings[index].choices == NULL)
		return g_new0(gchar *, 1);
	return g_strsplit(view->settings[index].choices, "|", -1);
}

/* Whether the Room field is any use: one of the services is Matrix. */
static gboolean
has_rooms(
	const AxisPluginView *view,
	guint                 n
){
	g_auto(GStrv) services = services_of(view, n);

	return part_index(view, n, "room") >= 0 && g_strv_contains((const gchar *const *)services, "Matrix");
}

static gboolean
line_in(
	const gchar *text,
	const gchar *line
){
	g_auto(GStrv) lines = g_strsplit(text != NULL ? text : "", "\n", -1);
	guint i;

	for (i = 0; lines[i] != NULL; i++) {
		g_strstrip(lines[i]);
		if (strcmp(lines[i], line) == 0)
			return TRUE;
	}
	return FALSE;
}

/* The events in the order the page lists them: those of Needs attention
 * first, then the rest as the catalogue has them. */
static GPtrArray *
events_in_order(void)
{
	GPtrArray *list = g_ptr_array_new();
	const AxisPluginEventInfo *events;
	guint n;
	guint i;
	guint k;

	events = axis_plugin_catalogue_events(&n);
	for (k = 0; first[k] != NULL; k++) {
		for (i = 0; i < n; i++) {
			if (strcmp(events[i].name, first[k]) == 0)
				g_ptr_array_add(list, (gpointer)&events[i]);
		}
	}
	for (i = 0; i < n; i++) {
		if (!g_strv_contains(first, events[i].name))
			g_ptr_array_add(list, (gpointer)&events[i]);
	}
	return list;
}

/* ── The checks before anything is saved ────────────────────────── */

/*
 * The checks of activate() in plugins/webhook.c, copied word for word and
 * made before anything is saved, so that a form with a mistake changes
 * nothing and the plugin keeps running meanwhile.  A copy, since a plugin
 * links nothing of Axis and is one file: /web-notify/checks-agree runs both
 * on a table of good and bad values and fails when the page takes what
 * activate() refuses, or the other way round.  The plugin may still refuse
 * what passed here (a rule of its next version that the table does not
 * try): the page then says that it did not start, and why.
 */

/* Why @text cannot begin the links of a notice, or %NULL: address_problem()
 * of plugins/webhook.c, word for word. */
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
	uri = g_uri_parse(text, G_URI_FLAGS_ENCODED, NULL);
	if (uri == NULL)
		return begin;
	scheme = g_uri_get_scheme(uri);
	host = g_uri_get_host(uri);
	if (strcmp(scheme, "https") != 0 && strcmp(scheme, "http") != 0)
		return begin;
	if (g_uri_get_userinfo(uri) != NULL)
		return "must not hold a user name or a password: every notice would show them";
	for (p = g_uri_get_path(uri); *p != '\0'; p++) {
		if (!g_ascii_isalnum(*p) && strchr("-._~/", *p) == NULL)
			return "may have only letters, digits, -, ., _, ~ and / after its host, such as https://example.com/axis";
	}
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

/* Why a Matrix destination's room cannot be used, or %NULL: matrix_problem()
 * of plugins/webhook.c, word for word.  A room id begins with "!"; since
 * room version 12 it may have no ":server" part. */
static const gchar *
room_problem(const gchar *room)
{
	const gchar *p;

	if (room[0] != '!')
		return room[0] == '#' ? "The room must be a room id, which begins with !, such as !abc123:example.com. A room "
			"alias, which begins with #, is not taken." : "The room must be a room id, which begins with !, such as "
			"!abc123:example.com.";
	if (strlen(room) < 2 || strlen(room) > 255)
		return "The room id must have 2 to 255 characters.";
	for (p = room; *p != '\0'; p++) {
		if ((guchar)*p <= ' ' || *p == 0x7f || *p == '/')
			return "The room id must not have a space, a control character or a / in it.";
	}
	if (!g_utf8_validate(room, -1, NULL))
		return "The room id must be text.";
	return NULL;
}

/* Why destination @n, as @form would leave it, would keep the plugin from
 * starting, or %NULL.  @adding: it is not in use yet. */
static const gchar *
destination_problem(
	const AxisPluginView *view,
	guint                 n,
	gboolean              adding,
	const Form           *form
){
	const gchar *url = form->values[PART_URL] != NULL ? form->values[PART_URL] : "";
	const gchar *token = form->values[PART_TOKEN] != NULL ? form->values[PART_TOKEN] : "";
	/* What a new one does not say is not what its place held before. */
	const gchar *kind = form->values[PART_KIND] != NULL ? form->values[PART_KIND] : adding ? "" :
		value_at(view, part_index(view, n, "kind"));
	const gchar *room = form->values[PART_ROOM] != NULL ? form->values[PART_ROOM] : adding ? "" :
		value_at(view, part_index(view, n, "room"));
	gboolean token_kept = !adding && is_set(view, n, "token") && !form->remove_token;

	if (*token != '\0' && form->remove_token)
		return "Type a new token, or tick Remove the token: not both.";
	if (adding && *url == '\0')
		return "A destination needs an address, such as https://ntfy.example.com/axis.";
	if (*url != '\0' && !g_str_has_prefix(url, "https://") && !g_str_has_prefix(url, "http://"))
		return "The address must begin with https:// or http://.";
	if (strcmp(kind, "Matrix") == 0) {
		g_autofree gchar *id = g_strstrip(g_strdup(room));
		const gchar *problem = room_problem(id);

		if (problem != NULL)
			return problem;
		if (*token == '\0' && !token_kept)
			return "A Matrix destination needs an access token.";
	}
	return NULL;
}

/* ── On a worker thread ─────────────────────────────────────────── */

static void
read_answer(
	Answer      *answer,
	const gchar *value
){
	g_autoptr(JsonParser) parser = json_parser_new();
	JsonObject *object;
	JsonNode *root;
	JsonNode *time;
	JsonNode *event;
	JsonNode *test;
	JsonNode *text;

	answer->there = TRUE;
	if (!json_parser_load_from_data(parser, value, -1, NULL))
		return;
	root = json_parser_get_root(parser);
	if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root))
		return;
	object = json_node_get_object(root);
	time = json_object_get_member(object, "time");
	event = json_object_get_member(object, "event");
	test = json_object_get_member(object, "test");
	text = json_object_get_member(object, "text");
	if (time == NULL || !JSON_NODE_HOLDS_VALUE(time) || json_node_get_value_type(time) != G_TYPE_INT64 ||
	    event == NULL || !JSON_NODE_HOLDS_VALUE(event) || json_node_get_value_type(event) != G_TYPE_STRING ||
	    test == NULL || !JSON_NODE_HOLDS_VALUE(test) || json_node_get_value_type(test) != G_TYPE_BOOLEAN ||
	    text == NULL || !JSON_NODE_HOLDS_VALUE(text) || json_node_get_value_type(text) != G_TYPE_STRING)
		return;
	answer->time = json_node_get_int(time);
	answer->event = g_utf8_make_valid(json_node_get_string(event), -1);
	answer->test = json_node_get_boolean(test);
	answer->text = g_utf8_make_valid(json_node_get_string(text), -1);
	answer->readable = TRUE;
}

static void
read_answers(Work *work)
{
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1] = { PLUGIN };
	guint i;

	if (!axis_db_pool_exec(work->owner->pool, "SELECT key, value FROM plugin_data WHERE plugin_id = $1 AND key IN"
	        " ('answer:1', 'answer:2', 'answer:3', 'answer:4', 'answer:5')", 1, params, &rows, NULL))
		return;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *key = axis_db_result_get_text(rows, i, 0);
		guint n = (guint)(key[strlen("answer:")] - '0');

		if (n >= 1 && n <= MOST && !work->answers[n].there)
			read_answer(&work->answers[n], axis_db_result_get_text(rows, i, 1));
	}
}

static State
state_of(const Work *work)
{
	const AxisPluginView *view = work->view;

	if (work->owner->manager == NULL || work->owner->plugins_off)
		return STATE_PLUGINS_OFF;
	if (work->safe != NULL)
		return STATE_NOT_LOADED;
	if (view == NULL)
		return STATE_NO_NOTIFIER;
	if (!view->enabled)
		return STATE_OFF;
	switch (view->state) {
	case AXIS_PLUGIN_ACTIVE:      return STATE_ON;
	case AXIS_PLUGIN_OFF:         return STATE_OFF;
	case AXIS_PLUGIN_CHANGED:     return STATE_CHANGED;
	case AXIS_PLUGIN_NOT_STARTED: return STATE_NOT_STARTED;
	default:                      return STATE_OUT_OF_SERVICE;
	}
}

/* Whether the page shows its destinations: not while plugins are off or not
 * loaded, there is no Webhook notifier, or Axis does not know its settings
 * yet. */
static gboolean
shows_destinations(const Work *work)
{
	State state = state_of(work);

	return state != STATE_PLUGINS_OFF && state != STATE_NOT_LOADED && state != STATE_NO_NOTIFIER &&
		places(work->view) > 0;
}

static void
read_view(Work *work)
{
	axis_plugin_view_free(g_steal_pointer(&work->view));
	g_clear_pointer(&work->safe, g_free);
	work->view = axis_plugin_manager_get(work->owner->manager, PLUGIN);
	work->safe = axis_plugin_manager_get_safe_text(work->owner->manager);
}

/* Sets @names to @values (NULL-terminated, as many) through the manager. */
static gboolean
set_settings(
	Work      *work,
	GPtrArray *names,
	GPtrArray *values
){
	g_ptr_array_add(names, NULL);
	g_ptr_array_add(values, NULL);
	if (names->len == 1)
		return TRUE;
	return axis_plugin_manager_set_settings(work->owner->manager, PLUGIN, (const gchar *const *)names->pdata,
		(const gchar *const *)values->pdata, &work->error);
}

/* Clears destination @n's secret @part.  @always: also when the view read
 * under the lock says that it is not set, since the plugin's own page may
 * have set it since. */
static gboolean
clear_secret(
	Work        *work,
	guint        n,
	const gchar *part,
	gboolean     always
){
	g_autofree gchar *key = key_of(n, part);

	if (!always && !is_set(work->view, n, part))
		return TRUE;
	return axis_plugin_manager_clear_secret(work->owner->manager, PLUGIN, key, &work->error);
}

/* Deletes the value @what:@n of the plugin's store, if it is there. */
static gboolean
forget(
	Work        *work,
	const gchar *what,
	guint        n
){
	g_autofree gchar *key = g_strdup_printf("%s:%u", what, n);
	const gchar *params[2] = { PLUGIN, key };

	return axis_db_pool_exec(work->owner->pool, "DELETE FROM plugin_data WHERE plugin_id = $1 AND key = $2", 2, params,
		NULL, &work->error);
}

/* Reads the id of the destination in place @n into work->place: "" when it
 * has none. */
static gboolean
read_place(
	Work  *work,
	guint  n
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *key = g_strdup_printf("place:%u", n);
	const gchar *params[2] = { PLUGIN, key };

	g_clear_pointer(&work->place, g_free);
	if (!axis_db_pool_exec(work->owner->pool, "SELECT value FROM plugin_data WHERE plugin_id = $1 AND key = $2", 2,
	        params, &rows, &work->error))
		return FALSE;
	work->place = g_strdup(axis_db_result_get_n_rows(rows) == 1 ? axis_db_result_get_text(rows, 0, 0) : "");
	return TRUE;
}

/* Gives the destination added in place @n an id of its own, by the rules of
 * the plugin's store: a key that is there may always be written, and a new
 * one only while the plugin keeps fewer than 10,000 values.  (writing) */
static gboolean
mark_place(
	Work  *work,
	guint  n
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *key = g_strdup_printf("place:%u", n);
	g_autofree gchar *id = g_uuid_string_random();
	const gchar *params[3] = { PLUGIN, key, id };

	if (!axis_db_pool_exec(work->owner->pool, "INSERT INTO plugin_data (plugin_id, key, value, written_at)"
	        " SELECT $1, $2, $3, now() WHERE (EXISTS (SELECT 1 FROM plugin_data WHERE plugin_id = $1 AND key = $2) OR"
	        " (SELECT count(*) FROM plugin_data WHERE plugin_id = $1) < 10000)"
	        " ON CONFLICT (plugin_id, key) DO UPDATE SET value = EXCLUDED.value, written_at = EXCLUDED.written_at"
	        " RETURNING 1", 3, params, &rows, &work->error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) != 1) {
		g_set_error_literal(&work->error, AXIS_ERROR, AXIS_ERROR_CONFIG, "Webhook notifier already keeps as many "
			"values as a plugin may (10,000), so Axis did not add the destination.");
		return FALSE;
	}
	g_free(work->place);
	work->place = g_steal_pointer(&id);
	return TRUE;
}

/* Whether the form was drawn for the destination that is in place @n now: it
 * carries that destination's id, or none for a place without one.  (writing) */
static gboolean
same_destination(
	Work  *work,
	guint  n
){
	if (!read_place(work, n))
		return FALSE;
	if (strcmp(work->place, work->form.place != NULL ? work->form.place : "") != 0) {
		work->stale = TRUE;
		return FALSE;
	}
	return TRUE;
}

/* Destination @n's @part to @value, when the plugin has it; @value %NULL:
 * the setting's default. */
static void
put(
	const AxisPluginView *view,
	guint                 n,
	const gchar          *part,
	const gchar          *value,
	GPtrArray            *names,
	GPtrArray            *values
){
	gint index = part_index(view, n, part);

	if (index < 0)
		return;
	if (value == NULL)
		value = view->settings[index].default_value != NULL ? view->settings[index].default_value : "";
	g_ptr_array_add(names, g_strdup(view->settings[index].key));
	g_ptr_array_add(values, g_strdup(value));
}

/* A destination's form: what it changes, and nothing when it has a mistake.
 * (writing) */
static void
save(Work *work)
{
	const AxisPluginView *view = work->view;
	const Form *form = &work->form;
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) values = g_ptr_array_new_with_free_func((GDestroyNotify)axis_secret_free);
	gboolean adding = work->n == 0;
	const gchar *problem;
	guint n = work->n;
	guint i;

	if (adding) {
		n = first_free(view);
		if (n == 0) {
			work->problem = places(view) == MOST ? g_strdup("Five destinations is the most.") :
				g_strdup_printf("This Webhook notifier has %u destinations at the most.", places(view));
			return;
		}
		work->n = n;
	} else if (!in_use(view, n)) {
		work->missing = TRUE;
		return;
	} else if (!same_destination(work, n)) {
		return;
	}
	problem = destination_problem(view, n, adding, form);
	if (problem != NULL) {
		work->problem = g_strdup(problem);
		return;
	}
	for (i = 0; i < N_PARTS; i++) {
		const gchar *value = form->values[i];

		/* A secret left empty is kept; a field the form did not have is left
		 * as it is, but for a new destination, which has nothing of the one
		 * that had its place before. */
		if ((i == PART_URL || i == PART_TOKEN) && (value == NULL || *value == '\0'))
			continue;
		if (i == PART_EVENTS && !form->events_shown)
			value = NULL;
		if (value == NULL && !adding)
			continue;
		put(view, n, parts[i], value, names, values);
	}
	if (adding) {
		/* What the place held before is not the new one's: its answer, a
		 * token that would go to the new address (cleared whatever the view
		 * says, since the plugin's own page may have set one since it was
		 * read), and its id.  The new id before the settings, so that the
		 * new destination never has the id of another. */
		if (!forget(work, "answer", n))
			return;
		if ((form->values[PART_TOKEN] == NULL || *form->values[PART_TOKEN] == '\0') &&
		    !clear_secret(work, n, "token", TRUE))
			return;
		if (!mark_place(work, n))
			return;
	} else if (form->remove_token && is_set(view, n, "token")) {
		/* The token before the rest: with a new address, the old token is
		 * never sent there, not even between two changes. */
		if (!clear_secret(work, n, "token", FALSE))
			return;
		work->partly = g_strdup("Axis removed the token, but saved nothing else:");
	}
	if (!set_settings(work, names, values))
		return;
	work->done = TRUE;
}

/* Clears destination @n in place: its address first, so that it is out of
 * use at once, then its token, then the rest, and what it last answered.
 * The others keep their numbers.  (writing) */
static void
remove_destination(Work *work)
{
	const AxisPluginView *view = work->view;
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) values = g_ptr_array_new_with_free_func(g_free);
	guint n = work->n;
	guint i;

	if (!in_use(view, n)) {
		work->missing = TRUE;
		return;
	}
	if (!same_destination(work, n))
		return;
	/* Its id first: a form drawn for it is refused from then on. */
	if (!forget(work, "place", n) || !clear_secret(work, n, "url", FALSE))
		return;
	work->partly = g_strdup("Axis sends nothing to this destination from now on, but it could not clear all of its "
		"settings:");
	if (!clear_secret(work, n, "token", FALSE))
		return;
	for (i = 0; i < N_PARTS; i++) {
		if (i != PART_URL && i != PART_TOKEN)
			put(view, n, parts[i], NULL, names, values);
	}
	if (!set_settings(work, names, values) || !forget(work, "answer", n))
		return;
	work->done = TRUE;
}

static void
save_common(Work *work)
{
	Form *form = &work->form;
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) values = g_ptr_array_new_with_free_func(g_free);

	if (form->axis_address != NULL) {
		g_autofree gchar *address = g_strstrip(g_strdup(form->axis_address));
		const gchar *problem = *address != '\0' ? address_problem(address) : NULL;

		if (problem != NULL) {
			work->problem = g_strdup_printf("The address of this Axis, for links, %s.", problem);
			/* A refused address is not shown again, whatever refused it: it
			 * may hold a password.  The field shows what is saved. */
			g_clear_pointer(&form->axis_address, g_free);
			return;
		}
		if (index_of(work->view, "axis_address") >= 0) {
			g_ptr_array_add(names, g_strdup("axis_address"));
			g_ptr_array_add(values, g_steal_pointer(&address));
		}
	}
	if (form->timeout != NULL && index_of(work->view, "timeout") >= 0) {
		g_ptr_array_add(names, g_strdup("timeout"));
		g_ptr_array_add(values, g_strstrip(g_strdup(form->timeout)));
	}
	if (set_settings(work, names, values))
		work->done = TRUE;
}

static void
test(Work *work)
{
	g_autofree gchar *number = g_strdup_printf("%u", work->n);

	if (state_of(work) != STATE_ON) {
		work->problem = g_strdup("Webhook notifier is not on, so nothing can be sent.");
		return;
	}
	if (!in_use(work->view, work->n)) {
		work->missing = TRUE;
		return;
	}
	work->done = axis_plugin_manager_test_to(work->owner->manager, PLUGIN, "attention.raised", number, &work->took,
		&work->text, &work->error);
}

static void
work_run(Work *work)
{
	gboolean changes = work->action == ACTION_SAVE || work->action == ACTION_REMOVE || work->action == ACTION_COMMON;

	if (changes)
		g_mutex_lock(&work->owner->writing);
	read_view(work);
	if (!shows_destinations(work)) {
		work->blocked = work->action != ACTION_SHOW;
	} else {
		switch (work->action) {
		case ACTION_SAVE:
			save(work);
			break;
		case ACTION_REMOVE:
			remove_destination(work);
			break;
		case ACTION_COMMON:
			save_common(work);
			break;
		case ACTION_TEST:
			test(work);
			break;
		case ACTION_FORM:
		case ACTION_ASK:
			/* The id that the form carries. */
			if (work->n != 0)
				(void)read_place(work, work->n);
			break;
		default:
			break;
		}
		/* What the page shows next: what the change left. */
		if (changes && (work->done || work->error != NULL))
			read_view(work);
	}
	if (changes)
		g_mutex_unlock(&work->owner->writing);
	read_answers(work);
}

/* ── Pages ──────────────────────────────────────────────────────── */

static HtmxNode *
paragraph(
	const gchar *css_class,
	const gchar *text
){
	HtmxP *p = htmx_p_new();

	if (css_class != NULL)
		htmx_element_add_class(HTMX_ELEMENT(p), css_class);
	htmx_node_set_text_content(HTMX_NODE(p), text);
	return HTMX_NODE(p);
}

static HtmxNode *
line(
	const gchar *css_class,
	const gchar *text
){
	HtmxDiv *div = htmx_div_new();

	if (css_class != NULL)
		htmx_element_add_class(HTMX_ELEMENT(div), css_class);
	htmx_node_set_text_content(HTMX_NODE(div), text);
	return HTMX_NODE(div);
}

static HtmxNode *
link_to(
	const gchar *path,
	const gchar *text,
	const gchar *css_class
){
	HtmxA *a = htmx_a_new_with_href(path);

	if (css_class != NULL)
		htmx_element_add_class(HTMX_ELEMENT(a), css_class);
	htmx_node_set_text_content(HTMX_NODE(a), text);
	return HTMX_NODE(a);
}

static HtmxDiv *
page_begin(
	const gchar *title,
	const gchar *intro
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxHeading *heading = htmx_h1_new();

	htmx_node_set_text_content(HTMX_NODE(heading), title);
	ADD(content, heading);
	axis_web_auth_add(content, axis_web_page_intro(intro));
	return g_steal_pointer(&content);
}

static HtmxResponse *
respond(
	HtmxRequest *request,
	const gchar *title,
	HtmxDiv     *made,
	guint        status
){
	g_autoptr(HtmxDiv) content = made; /* (transfer full) */
	HtmxResponse *response = axis_web_page_respond(request, title, HTMX_NODE(content));

	htmx_response_set_status(response, status);
	return response;
}

static HtmxResponse *
not_found(HtmxRequest *request)
{
	return axis_web_error_respond(request, 404, "Not found",
		"There is no page at this address. The link may be old, or what it showed was removed.");
}

#define OFF_TEXT "Plugins are off in this Axis, and notices outside Axis are sent by a plugin. To turn plugins on, " \
	"set AXIS_PLUGINS_ENABLED=true where Axis runs, and start Axis again."

static HtmxResponse *
off_page(
	HtmxRequest *request,
	guint        status
){
	g_autoptr(HtmxDiv) content = page_begin("Notices", INTRO);

	axis_web_auth_add(content, paragraph("notice notice-warning", OFF_TEXT));
	return respond(request, "Notices", g_steal_pointer(&content), status);
}

static const gchar *
done_words(const gchar *key)
{
	if (g_strcmp0(key, "added") == 0)
		return "The destination was added.";
	if (g_strcmp0(key, "saved") == 0)
		return "The destination was saved.";
	if (g_strcmp0(key, "removed") == 0)
		return "The destination was removed.";
	if (g_strcmp0(key, "common") == 0)
		return "The settings for every destination were saved.";
	return NULL;
}

/* What the page says first, by the state of things, or %NULL when the
 * Webhook notifier is on. */
static HtmxNode *
state_block(const Work *work)
{
	g_autofree gchar *text = NULL;
	gboolean link = TRUE;
	HtmxDiv *block;

	switch (state_of(work)) {
	case STATE_PLUGINS_OFF:
		return paragraph("notice notice-warning", OFF_TEXT);
	case STATE_NOT_LOADED:
		text = g_strdup_printf("Axis did not load plugins when it started: %s", work->safe);
		link = FALSE;
		break;
	case STATE_NO_NOTIFIER:
		text = g_strdup("This Axis has no Webhook notifier. It comes with Axis's image.");
		link = FALSE;
		break;
	case STATE_OFF:
		text = g_strdup("Webhook notifier is off. Nothing is sent until you switch it on.");
		break;
	case STATE_CHANGED:
		text = g_strdup("Webhook notifier's file is not the one that was approved. Approve it again on its page.");
		break;
	case STATE_NOT_STARTED:
		text = g_strdup_printf("Webhook notifier did not start: %s", work->view->text != NULL ? work->view->text :
			"it gave no reason.");
		link = FALSE;
		break;
	case STATE_OUT_OF_SERVICE:
		text = g_strdup_printf("Webhook notifier is out of service: %s.",
			axis_web_plugins_state_words(work->view->state));
		break;
	case STATE_ON:
	default:
		return NULL;
	}
	block = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(block), "notice");
	htmx_element_add_class(HTMX_ELEMENT(block), "notice-warning");
	htmx_element_set_id(HTMX_ELEMENT(block), "state");
	ADD(block, paragraph(NULL, text));
	if (link)
		ADD(block, link_to(PLUGIN_PAGE, "Open Webhook notifier", NULL));
	return HTMX_NODE(block);
}

/* The service; for Matrix, the room under it (a room id is no secret). */
static HtmxTd *
service_cell(
	const AxisPluginView *view,
	guint                 n
){
	const gchar *kind = value_at(view, part_index(view, n, "kind"));
	const gchar *room = value_at(view, part_index(view, n, "room"));
	HtmxTd *cell;

	if (strcmp(kind, "Matrix") != 0 || *room == '\0')
		return htmx_td_new_with_text(kind);
	cell = htmx_td_new();
	ADD(cell, line(NULL, kind));
	ADD(cell, line("help", room));
	return cell;
}

/* "5 events", and their names on a line of their own. */
static void
events_cell(
	HtmxTd      *cell,
	const gchar *value
){
	g_autoptr(GPtrArray) events = events_in_order();
	g_autoptr(GString) names = g_string_new(NULL);
	g_autofree gchar *count = NULL;
	guint chosen = 0;
	guint i;

	for (i = 0; i < events->len; i++) {
		const AxisPluginEventInfo *info = g_ptr_array_index(events, i);

		if (line_in(value, info->name)) {
			g_string_append_printf(names, "%s%s", names->len > 0 ? ", " : "", info->label);
			chosen++;
		}
	}
	if (chosen == 0) {
		ADD(cell, line(NULL, "None"));
		ADD(cell, line("help", "Nothing is sent to it until you choose events."));
		return;
	}
	count = chosen == 1 ? g_strdup("1 event") : g_strdup_printf("%u events", chosen);
	ADD(cell, line(NULL, count));
	ADD(cell, line("help", names->str));
}

/* What it last answered and when ("The server answered 200, 3 minutes ago,
 * a test"), and of which event: read as data that may be anything. */
static void
answer_cell(
	HtmxTd       *cell,
	const Answer *answer
){
	g_autoptr(GString) said = g_string_new(NULL);
	g_autofree gchar *text = NULL;
	gint64 now = g_get_real_time();
	const AxisPluginEventInfo *info;

	if (!answer->there) {
		ADD(cell, line(NULL, "Nothing sent yet"));
		return;
	}
	if (!answer->readable) {
		ADD(cell, line(NULL, "What it last answered cannot be read."));
		return;
	}
	text = g_utf8_strlen(answer->text, -1) > ANSWER_CHARS ? g_utf8_substring(answer->text, 0, ANSWER_CHARS) :
		g_strdup(answer->text);
	g_strstrip(text);
	g_string_append(said, *text != '\0' ? text : "No answer was written down");
	while (said->len > 0 && said->str[said->len - 1] == '.')
		g_string_truncate(said, said->len - 1);
	/* A time from the plugin's store: before now, and not before 1970. */
	if (answer->time > 0 && answer->time <= now / G_USEC_PER_SEC + 60) {
		g_autofree gchar *ago = axis_web_activity_ago(answer->time * G_USEC_PER_SEC, now);

		g_string_append_printf(said, ", %s", ago);
	} else {
		g_string_append(said, ", at a time that is not known");
	}
	if (answer->test)
		g_string_append(said, ", a test");
	ADD(cell, line(NULL, said->str));
	info = axis_plugin_catalogue_event(answer->event);
	if (info != NULL)
		ADD(cell, line("help", info->label));
}

static HtmxNode *
destinations_card(Work *work)
{
	static const AxisWebColumn columns[] = {
		{ "Name", AXIS_WEB_COL_NAME },
		{ "Service", AXIS_WEB_COL_TEXT },
		{ "Events", AXIS_WEB_COL_WIDE },
		{ "What it last answered", AXIS_WEB_COL_WIDE },
		{ "", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	const AxisPluginView *view = work->view;
	HtmxNode *card = axis_web_settings_card("Destinations");
	g_autoptr(HtmxNode) table = axis_web_table_new("notice-destinations", columns);
	HtmxTbody *body = htmx_tbody_new();
	gboolean on = state_of(work) == STATE_ON;
	guint shown = 0;
	guint n;

	htmx_element_set_id(HTMX_ELEMENT(card), "destinations");
	for (n = 1; n <= places(view); n++) {
		g_autofree gchar *name = NULL;
		g_autofree gchar *change = NULL;
		g_autofree gchar *ask = NULL;
		HtmxTr *row;
		HtmxTd *events;
		HtmxTd *answer;
		HtmxTd *controls;
		HtmxDiv *actions;

		if (!in_use(view, n))
			continue;
		name = name_of(view, n);
		change = g_strdup_printf(PAGE "/%u", n);
		ask = g_strdup_printf(PAGE "/%u/remove", n);
		row = htmx_tr_new();
		events = htmx_td_new();
		answer = htmx_td_new();
		controls = htmx_td_new();
		actions = htmx_div_new();
		ADD(row, htmx_td_new_with_text(name));
		ADD(row, service_cell(view, n));
		events_cell(events, value_at(view, part_index(view, n, "events")));
		ADD(row, events);
		answer_cell(answer, &work->answers[n]);
		ADD(row, answer);
		htmx_element_add_class(HTMX_ELEMENT(actions), "actions");
		ADD(actions, link_to(change, "Change", NULL));
		if (on) {
			g_autofree gchar *action = g_strdup_printf(PAGE "/%u/test", n);
			HtmxNode *form = axis_web_auth_post_form(work->request, action);

			htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
			axis_web_auth_add(form, axis_web_auth_button("Send a test", NULL));
			ADD(actions, form);
		}
		ADD(actions, link_to(ask, "Remove", NULL));
		ADD(controls, actions);
		ADD(row, controls);
		ADD(body, row);
		shown++;
	}
	ADD(table, body);
	if (shown > 0)
		axis_web_auth_add(card, g_steal_pointer(&table));
	else
		ADD(card, paragraph(NULL, "No destination is set up yet. Add one, and choose the events it gets."));
	if (!on && shown > 0)
		ADD(card, paragraph("help", "You can send a test while Webhook notifier is on."));
	if (shown < places(view)) {
		ADD(card, link_to(PAGE "/new", "Add a destination", "button"));
	} else if (places(view) == MOST) {
		ADD(card, paragraph(NULL, "Five destinations is the most."));
	} else {
		g_autofree gchar *most = g_strdup_printf("This Webhook notifier has %u destinations at the most.", places(view));

		ADD(card, paragraph(NULL, most));
	}
	return card;
}

/* A field of a form: a label, the control, what it is for and a line under
 * it. */
static HtmxNode *
field(
	const gchar *id,
	const gchar *label,
	HtmxNode    *control, /* (transfer full) */
	const gchar *help,
	const gchar *meta
){
	HtmxDiv *div = htmx_div_new();
	HtmxLabel *text = htmx_label_new_for(id);

	htmx_element_add_class(HTMX_ELEMENT(div), "field");
	htmx_element_add_class(HTMX_ELEMENT(div), "setting");
	htmx_node_set_text_content(HTMX_NODE(text), label);
	htmx_element_set_id(HTMX_ELEMENT(control), id);
	ADD(div, text);
	ADD(div, control);
	if (help != NULL && *help != '\0')
		ADD(div, paragraph("help", help));
	if (meta != NULL)
		ADD(div, paragraph("setting-meta", meta));
	return HTMX_NODE(div);
}

static HtmxNode *
text_input(
	const gchar *name,
	const gchar *value,
	gboolean     secret
){
	HtmxInput *input = htmx_input_new(secret ? HTMX_INPUT_PASSWORD : HTMX_INPUT_TEXT);

	htmx_input_set_name(input, name);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "autocomplete", secret ? "new-password" : "off");
	/* A secret is never sent to the browser. */
	if (!secret && value != NULL)
		htmx_input_set_value(input, value);
	return HTMX_NODE(input);
}

static HtmxNode *
check_box(
	const gchar *id,
	const gchar *name,
	const gchar *label,
	gboolean     checked
){
	HtmxDiv *div = htmx_div_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *text = htmx_label_new_for(id);

	htmx_element_add_class(HTMX_ELEMENT(div), "field-check");
	htmx_input_set_name(box, name);
	htmx_input_set_value(box, "yes");
	htmx_element_set_id(HTMX_ELEMENT(box), id);
	if (checked)
		htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(text), label);
	ADD(div, box);
	ADD(div, text);
	return HTMX_NODE(div);
}

/* The events, as the Plugins page draws a setting of events, with those of
 * Needs attention first. */
static HtmxNode *
events_field(
	const AxisPluginSetting *s,
	guint                    n,
	const gchar             *value
){
	g_autoptr(GPtrArray) events = events_in_order();
	HtmxFieldset *set = htmx_fieldset_new();
	HtmxLegend *legend = htmx_legend_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(set), "field");
	htmx_node_set_text_content(HTMX_NODE(legend), label_of(s, n));
	ADD(set, legend);
	/* (The plugin's own words when it has some.) */
	ADD(set, paragraph("help", s->help != NULL && *s->help != '\0' ? s->help : "The events this destination is "
		"sent. The two of Needs attention tell you when something needs you, and when it no longer does."));
	axis_web_auth_add(set, axis_web_auth_hidden("events:shown", "yes"));
	for (i = 0; i < events->len; i++) {
		const AxisPluginEventInfo *info = g_ptr_array_index(events, i);
		g_autofree gchar *name = g_strdup_printf("events:%s", info->name);
		g_autofree gchar *id = g_strdup_printf("notice-event-%u", i);
		g_autofree gchar *words = g_strdup_printf("%s (%s)", info->label, info->name);

		ADD(set, check_box(id, name, words, line_in(value, info->name)));
	}
	return HTMX_NODE(set);
}

/* Destination @n's field of @part, or nothing when the plugin has none. */
static void
add_field(
	HtmxNode             *form,
	const AxisPluginView *view,
	guint                 n,
	guint                 part,
	const gchar          *value,
	gboolean              set
){
	gint index = part_index(view, n, parts[part]);
	g_autofree gchar *id = NULL;
	const AxisPluginSetting *s;
	HtmxNode *control;

	if (index < 0)
		return;
	s = &view->settings[index];
	id = g_strdup_printf("notice-%s", parts[part]);
	if (part == PART_EVENTS) {
		ADD(form, events_field(s, n, value));
		return;
	}
	if (part == PART_KIND) {
		g_auto(GStrv) services = services_of(view, n);
		HtmxSelect *select = htmx_select_new_with_name(parts[part]);
		guint i;

		for (i = 0; services[i] != NULL; i++) {
			HtmxOption *option = htmx_option_new_with_value(services[i], services[i]);

			htmx_option_set_selected(option, g_strcmp0(services[i], value) == 0);
			ADD(select, option);
		}
		control = HTMX_NODE(select);
	} else {
		control = text_input(parts[part], value, part == PART_URL || part == PART_TOKEN);
	}
	ADD(form, field(id, label_of(s, n), control, s->help, (part == PART_URL || part == PART_TOKEN) && set ?
		"Set. Leave empty to keep it." : NULL));
	if (part == PART_TOKEN && set)
		ADD(form, check_box("notice-remove-token", "remove_token", "Remove the token", FALSE));
}

static HtmxResponse *
form_page(
	Work        *work,
	const gchar *problem,
	guint        status
){
	const AxisPluginView *view = work->view;
	const Form *form = &work->form;
	gboolean adding = work->action == ACTION_FORM ? work->n == 0 : work->added;
	/* A new one's fields are drawn as the place it takes has them. */
	guint n = adding && work->n == 0 ? first_free(view) : work->n;
	g_autofree gchar *name = NULL;
	g_autofree gchar *title = NULL;
	g_autofree gchar *action = NULL;
	g_autoptr(HtmxDiv) content = NULL;
	HtmxNode *card;
	HtmxNode *post;
	guint i;

	if (n == 0) {
		g_autofree gchar *most = places(view) == MOST ? g_strdup("Five destinations is the most.") :
			g_strdup_printf("This Webhook notifier has %u destinations at the most.", places(view));

		content = page_begin("Add a destination", "Each destination gets the events you choose for it.");
		axis_web_auth_add(content, axis_web_auth_notice(TRUE, problem != NULL ? problem : most));
		ADD(content, link_to(PAGE, "Back to Notices", NULL));
		return respond(work->request, "Add a destination", g_steal_pointer(&content), 409);
	}
	name = name_of(view, n);
	title = adding ? g_strdup("Add a destination") : g_strdup_printf("Change %s", name);
	action = adding ? g_strdup(PAGE "/new") : g_strdup_printf(PAGE "/%u", n);
	content = page_begin(title, "Each destination gets the events you choose for it. Axis checks what you enter "
		"before it saves anything, and tells you what to correct.");
	if (problem != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(TRUE, problem));
	card = axis_web_settings_card(adding ? "The new destination" : name);
	post = axis_web_auth_post_form(work->request, action);
	/* Which destination the form is for: the one in place n now. */
	if (!adding)
		axis_web_auth_add(post, axis_web_auth_hidden("place", work->place != NULL ? work->place : ""));
	for (i = 0; i < N_PARTS; i++) {
		const gchar *value = form->values[i];

		if (i == PART_ROOM && !has_rooms(view, n))
			continue;
		if (i == PART_EVENTS) {
			g_autofree gchar *chosen = NULL;

			if (form->events_shown)
				value = form->values[i];
			else if (adding)
				value = chosen = g_strjoinv("\n", (gchar **)offered);
			else
				value = value_at(view, part_index(view, n, parts[i]));
			add_field(post, view, n, i, value, FALSE);
			continue;
		}
		if (value == NULL && !adding)
			value = value_at(view, part_index(view, n, parts[i]));
		if (value == NULL) {
			gint index = part_index(view, n, parts[i]);

			value = index >= 0 ? view->settings[index].default_value : NULL;
		}
		add_field(post, view, n, i, value, !adding && is_set(view, n, parts[i]));
	}
	axis_web_auth_add(post, axis_web_auth_button(adding ? "Add this destination" : "Save", NULL));
	ADD(card, post);
	axis_web_auth_add(content, card);
	ADD(content, link_to(PAGE, "Back to Notices", NULL));
	return respond(work->request, title, g_steal_pointer(&content), status);
}

static HtmxNode *
common_card(Work *work)
{
	const AxisPluginView *view = work->view;
	HtmxNode *card = axis_web_settings_card("For every destination");
	HtmxNode *post = axis_web_auth_post_form(work->request, PAGE "/settings");
	static const gchar *const keys[] = { "axis_address", "timeout", NULL };
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "common");
	for (i = 0; keys[i] != NULL; i++) {
		gint index = index_of(view, keys[i]);
		g_autofree gchar *id = g_strdup_printf("notice-%s", keys[i]);
		const gchar *value;

		if (index < 0)
			continue;
		value = i == 0 ? work->form.axis_address : work->form.timeout;
		if (value == NULL)
			value = value_at(view, index);
		ADD(post, field(id, view->settings[index].label, text_input(keys[i], value, FALSE), view->settings[index].help,
			NULL));
	}
	axis_web_auth_add(post, axis_web_auth_button("Save", NULL));
	ADD(card, post);
	return card;
}

static HtmxResponse *
show_page(
	Work        *work,
	const gchar *said,
	gboolean     bad,
	guint        status
){
	g_autoptr(HtmxDiv) content = page_begin("Notices", INTRO);
	const gchar *done = done_words(htmx_request_get_query_param(work->request, "done"));
	HtmxNode *state = state_block(work);

	if (said != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(bad, said));
	else if (done != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(FALSE, done));
	if (state != NULL)
		axis_web_auth_add(content, state);
	if (!shows_destinations(work)) {
		if (state_of(work) != STATE_PLUGINS_OFF && state_of(work) != STATE_NOT_LOADED &&
		    state_of(work) != STATE_NO_NOTIFIER)
			ADD(content, paragraph(NULL, "Axis learns the settings of Webhook notifier when it runs it. Switch it on "
				"once, and you can set up its destinations here."));
		return respond(work->request, "Notices", g_steal_pointer(&content), status);
	}
	axis_web_auth_add(content, destinations_card(work));
	axis_web_auth_add(content, common_card(work));
	{
		HtmxP *p = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(p), "help");
		ADD(p, link_to(PLUGIN_PAGE, "Open Webhook notifier", NULL));
		axis_web_auth_add(content, p);
		ADD(content, paragraph("help", "Its own page shows the same settings, five groups of them, and each event it "
			"sent."));
	}
	return respond(work->request, "Notices", g_steal_pointer(&content), status);
}

static HtmxResponse *
ask_page(Work *work)
{
	g_autofree gchar *name = name_of(work->view, work->n);
	g_autofree gchar *title = g_strdup_printf("Remove %s", name);
	g_autofree gchar *action = g_strdup_printf(PAGE "/%u/remove", work->n);
	g_autoptr(HtmxDiv) content = page_begin(title, "Axis forgets this destination: its address, its token, the events "
		"it gets and what it last answered. Nothing is sent to it from then on. The other destinations stay as they "
		"are.");
	HtmxNode *post = axis_web_auth_post_form(work->request, action);

	htmx_element_add_class(HTMX_ELEMENT(post), "inline-form");
	axis_web_auth_add(post, axis_web_auth_hidden("confirm", "yes"));
	axis_web_auth_add(post, axis_web_auth_hidden("place", work->place != NULL ? work->place : ""));
	axis_web_auth_add(post, axis_web_auth_button(title, "button-danger"));
	axis_web_auth_add(content, post);
	ADD(content, link_to(PAGE, "Keep it, and go back to Notices", NULL));
	return respond(work->request, title, g_steal_pointer(&content), 200);
}

/* A line of the log for each change, with nothing of what was typed: "in
 * part" when a step failed after another was done. */
static void
audit(
	const Work  *work,
	const gchar *word
){
	g_autofree gchar *number = work->n > 0 ? g_strdup_printf("%u", work->n) : g_strdup("-");

	axis_web_auth_audit("notices %s%s: destination=%s by=%s client=%s", word, work->done ? "" : work->partly != NULL ?
		" in part" : " refused", number, work->user, axis_web_request_get_client_address(work->request));
}

#define STALE "This destination was changed or removed in the meantime, so Axis %s nothing. Open it again from the " \
	"list."

static HtmxResponse *
work_answer(Work *work)
{
	const gchar *reason = work->problem != NULL ? work->problem : work->error != NULL ? work->error->message : NULL;
	/* What was done before the step that failed, then why it failed. */
	g_autofree gchar *message = work->partly != NULL && !work->done && reason != NULL ?
		g_strdup_printf("%s %s", work->partly, reason) : g_strdup(reason);
	gboolean adding = work->action == ACTION_SAVE && work->added;

	switch (work->action) {
	case ACTION_SAVE:
		audit(work, adding ? "added" : "changed");
		break;
	case ACTION_REMOVE:
		audit(work, "removed");
		break;
	case ACTION_TEST:
		audit(work, "tested");
		break;
	case ACTION_COMMON:
		audit(work, "saved");
		break;
	default:
		break;
	}
	if (work->blocked)
		return show_page(work, NULL, FALSE, 409);
	if (work->missing)
		return not_found(work->request);
	/* The list as it is now, not the form again: it would be the form of
	 * the destination in that place now. */
	if (work->stale) {
		g_autofree gchar *stale = g_strdup_printf(STALE, work->action == ACTION_REMOVE ? "removed" : "saved");

		return show_page(work, stale, TRUE, 409);
	}
	switch (work->action) {
	case ACTION_SHOW:
		return show_page(work, NULL, FALSE, 200);
	case ACTION_FORM:
		if (work->n != 0 && !in_use(work->view, work->n))
			return not_found(work->request);
		return form_page(work, NULL, 200);
	case ACTION_ASK:
		if (!in_use(work->view, work->n))
			return not_found(work->request);
		return ask_page(work);
	case ACTION_SAVE:
		if (!work->done)
			return form_page(work, message, 409);
		return axis_web_place_redirect(work->request, PAGE, adding ? "added" : "saved", NULL);
	case ACTION_REMOVE:
		if (!work->done)
			return show_page(work, message, TRUE, 409);
		return axis_web_place_redirect(work->request, PAGE, "removed", NULL);
	case ACTION_TEST:
		if (message != NULL)
			return show_page(work, message, TRUE, 409);
		/* What the destination answered: a problem when it did not take it. */
		return show_page(work, work->text, !work->took, 200);
	case ACTION_COMMON:
		if (!work->done)
			return show_page(work, message, TRUE, 409);
		return axis_web_place_redirect(work->request, PAGE, "common", NULL);
	default:
		return not_found(work->request);
	}
}

/* ── Dispatch ───────────────────────────────────────────────────── */

static void
task_thread(
	GTask        *task,
	gpointer      source,
	gpointer      data,
	GCancellable *cancellable
){
	work_run(data);
	g_task_return_boolean(task, TRUE);
}

static guint *
count_of(
	AxisWebNotify *self,
	Action         action
){
	return action == ACTION_TEST ? &self->tests_pending : &self->pending;
}

static void
task_finished(
	GObject      *source,
	GAsyncResult *result,
	gpointer      data
){
	g_autoptr(Work) work = data;
	g_autoptr(HtmxResponse) response = work_answer(work);

	(*count_of(work->owner, work->action))--;
	htmx_response_complete(work->deferred, response);
}

static HtmxResponse *
dispatch(
	AxisWebNotify *self,
	HtmxRequest   *request,
	Action         action,
	guint          n,
	Work          *given /* (transfer full) (nullable) */
){
	g_autoptr(Work) work = given != NULL ? given : g_new0(Work, 1);
	g_autoptr(HtmxResponse) returned = NULL;
	g_autoptr(GTask) task = NULL;

	if (self->manager == NULL || self->plugins_off)
		return action == ACTION_SHOW ? off_page(request, 200) : not_found(request);
	if (self->stopping || *count_of(self, action) >= (action == ACTION_TEST ? MAX_TESTS : MAX_PENDING)) {
		HtmxResponse *busy = axis_web_error_respond(request, 503, "Axis is busy",
			"Axis is busy. Try again in a few seconds.");

		htmx_response_add_header(busy, "Retry-After", "5");
		return busy;
	}
	work->owner = self;
	work->action = action;
	work->n = n;
	work->user = g_strdup(axis_web_request_get_username(request));
	work->request = g_object_ref(request);
	work->deferred = htmx_response_new_deferred();
	returned = g_object_ref(work->deferred);
	(*count_of(self, action))++;
	task = g_task_new(NULL, NULL, task_finished, work);
	/* task_finished() frees it. */
	g_task_set_task_data(task, g_steal_pointer(&work), NULL);
	g_task_run_in_thread(task, task_thread);
	return g_steal_pointer(&returned);
}

/* The destination in the address: 1 to MOST, else 0. */
static guint
number_of(GHashTable *params)
{
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "n") : NULL;

	if (text == NULL || text[0] < '1' || text[0] > '0' + MOST || text[1] != '\0')
		return 0;
	return (guint)(text[0] - '0');
}

/* What a form carries; nothing of it is trusted. */
static void
read_form(
	HtmxRequest *request,
	Form        *form
){
	guint i;

	for (i = 0; i < N_PARTS; i++) {
		const gchar *value = htmx_request_get_form_value(request, parts[i]);

		if (i == PART_EVENTS || value == NULL)
			continue;
		form->values[i] = g_strdup(value);
		/* An address is not its spaces; a room id has none. */
		if (i == PART_URL || i == PART_ROOM)
			g_strstrip(form->values[i]);
	}
	if (htmx_request_get_form_value(request, "events:shown") != NULL) {
		g_autoptr(GString) chosen = g_string_new(NULL);
		const AxisPluginEventInfo *events;
		guint n;

		events = axis_plugin_catalogue_events(&n);
		for (i = 0; i < n; i++) {
			g_autofree gchar *name = g_strdup_printf("events:%s", events[i].name);

			if (htmx_request_get_form_value(request, name) != NULL)
				g_string_append_printf(chosen, "%s\n", events[i].name);
		}
		form->events_shown = TRUE;
		form->values[PART_EVENTS] = g_string_free(g_steal_pointer(&chosen), FALSE);
	}
	form->remove_token = g_strcmp0(htmx_request_get_form_value(request, "remove_token"), "yes") == 0;
	form->place = g_strdup(htmx_request_get_form_value(request, "place"));
	form->axis_address = g_strdup(htmx_request_get_form_value(request, "axis_address"));
	form->timeout = g_strdup(htmx_request_get_form_value(request, "timeout"));
}

static HtmxResponse *
handle_show(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, ACTION_SHOW, 0, NULL);
}

static HtmxResponse *
handle_new(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return dispatch(data, request, ACTION_FORM, 0, NULL);
}

static HtmxResponse *
handle_add(HtmxRequest *request, GHashTable *params, gpointer data)
{
	g_autoptr(Work) work = g_new0(Work, 1);

	read_form(request, &work->form);
	work->added = TRUE;
	return dispatch(data, request, ACTION_SAVE, 0, g_steal_pointer(&work));
}

static HtmxResponse *
handle_common(HtmxRequest *request, GHashTable *params, gpointer data)
{
	g_autoptr(Work) work = g_new0(Work, 1);

	read_form(request, &work->form);
	return dispatch(data, request, ACTION_COMMON, 0, g_steal_pointer(&work));
}

static HtmxResponse *
handle_form(HtmxRequest *request, GHashTable *params, gpointer data)
{
	guint n = number_of(params);

	return n == 0 ? not_found(request) : dispatch(data, request, ACTION_FORM, n, NULL);
}

static HtmxResponse *
handle_save(HtmxRequest *request, GHashTable *params, gpointer data)
{
	guint n = number_of(params);
	g_autoptr(Work) work = NULL;

	if (n == 0)
		return not_found(request);
	work = g_new0(Work, 1);
	read_form(request, &work->form);
	return dispatch(data, request, ACTION_SAVE, n, g_steal_pointer(&work));
}

static HtmxResponse *
handle_ask(HtmxRequest *request, GHashTable *params, gpointer data)
{
	guint n = number_of(params);

	return n == 0 ? not_found(request) : dispatch(data, request, ACTION_ASK, n, NULL);
}

static HtmxResponse *
handle_remove(HtmxRequest *request, GHashTable *params, gpointer data)
{
	AxisWebNotify *self = data;
	guint n = number_of(params);
	g_autoptr(Work) work = NULL;

	/* While plugins are off, no address but the page's own is there. */
	if (n == 0 || self->manager == NULL || self->plugins_off)
		return not_found(request);
	/* Only from the page that asked. */
	if (g_strcmp0(htmx_request_get_form_value(request, "confirm"), "yes") != 0)
		return axis_web_error_respond(request, 400, "Not confirmed", "Remove a destination from the page that asks "
			"whether to.");
	work = g_new0(Work, 1);
	work->form.place = g_strdup(htmx_request_get_form_value(request, "place"));
	return dispatch(data, request, ACTION_REMOVE, n, g_steal_pointer(&work));
}

static HtmxResponse *
handle_test(HtmxRequest *request, GHashTable *params, gpointer data)
{
	guint n = number_of(params);

	return n == 0 ? not_found(request) : dispatch(data, request, ACTION_TEST, n, NULL);
}

/* ── The page ───────────────────────────────────────────────────── */

void
axis_web_notify_register(
	AxisWebNotify *self,
	AxisWeb       *web
){
	static const struct
	{
		HtmxMethod         method;
		const gchar       *pattern;
		HtmxRouteCallback  handler;
	} routes[] = {
		/* The fixed ones before those with a number. */
		{ HTMX_METHOD_GET, PAGE, handle_show },
		{ HTMX_METHOD_GET, PAGE "/new", handle_new },
		{ HTMX_METHOD_POST, PAGE "/new", handle_add },
		{ HTMX_METHOD_POST, PAGE "/settings", handle_common },
		{ HTMX_METHOD_GET, PAGE "/:n", handle_form },
		{ HTMX_METHOD_POST, PAGE "/:n", handle_save },
		{ HTMX_METHOD_GET, PAGE "/:n/remove", handle_ask },
		{ HTMX_METHOD_POST, PAGE "/:n/remove", handle_remove },
		{ HTMX_METHOD_POST, PAGE "/:n/test", handle_test }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(routes); i++)
		axis_web_route_full(web, routes[i].method, routes[i].pattern, AXIS_WEB_ROUTE_ADMIN, routes[i].handler, self);
}

AxisWebNotify *
axis_web_notify_new(
	AxisPluginManager *manager,
	AxisDbPool        *pool
){
	AxisWebNotify *self = g_new0(AxisWebNotify, 1);

	self->manager = manager;
	self->pool = pool;
	g_mutex_init(&self->writing);
	return self;
}

void
axis_web_notify_set_plugins_off(
	AxisWebNotify *self,
	gboolean       off
){
	self->plugins_off = off;
}

void
axis_web_notify_stopping(AxisWebNotify *self)
{
	self->stopping = TRUE;
}

guint
axis_web_notify_pending(AxisWebNotify *self)
{
	return self->pending + self->tests_pending;
}

void
axis_web_notify_free(AxisWebNotify *self)
{
	if (self == NULL || axis_web_notify_pending(self) > 0)
		return;
	g_mutex_clear(&self->writing);
	g_free(self);
}
