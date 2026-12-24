/*
 * axis-web-notify.c - the page Notices: where the Webhook notifier sends
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * What the page relies on is written at the head of plugins/webhook.c: the
 * keys of each destination's settings (name, kind, url, room, token, header
 * and events for the first; the same with "_2" to "_5" after them for the
 * others), the field "destination" of a test, the value answer:N that the
 * plugin writes after each attempt to send to destination N, the key place:N
 * that the page keeps in the plugin's store (below), the key off:N that it
 * writes to switch a destination off, and activate()'s checks,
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
 *
 * A Matrix destination can also be set up by signing in (/admin/notices/matrix
 * and below; openspec/changes/matrix-rooms-from-axis/design.md): a user name
 * and a password, or an access token typed by hand, then a room the account
 * is in or is invited to, or one Axis creates.  The token waits between the
 * steps in a sign-in of the administrator's own (Setup), in memory and
 * nowhere else; the forms carry its random id, never the token.  Nothing of
 * the destination is saved until the room is chosen, and then by save(),
 * with the form's checks and the place's id, as a destination's form saves.
 * Every call to the homeserver goes out through web/axis-matrix.h, by the
 * plugins' own request.  Only the main loop touches the sign-ins: a step
 * copies what it needs into its Work before the work goes to its thread.
 */

#include "web/axis-web-notify.h"

#include <string.h>

#include <htmx-glib.h>
#include <json-glib/json-glib.h>

#include "core/axis-error.h"
#include "web/axis-matrix.h"
#include "web/axis-secret.h"
#include "web/axis-web-action-row.h"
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
/* Matrix: the steps that wait for a homeserver at once; the sign-ins that
 * wait for a room; how long one waits after its last use. */
#define MAX_MATRIX   4
#define MAX_SETUPS   8
#define SETUP_LIFE_US (15 * G_TIME_SPAN_MINUTE)
#define MATRIX_PAGE  PAGE "/matrix"
/* The longest user name, password, room name and search a form may give. */
#define MATRIX_FIELD_BYTES 1024
#define MATRIX_FIND_CHARS  100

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
	/* Added after the first version (notice-grouping): how repeated events
	 * are grouped, the quiet time and the longest wait, in minutes. */
	PART_GROUP,
	PART_QUIET,
	PART_WAIT,
	N_PARTS
};

static const gchar *const parts[N_PARTS] = {
	"name", "kind", "url", "room", "token", "header", "events", "group", "group_quiet", "group_wait"
};

/* What a new destination hears of. */
static const gchar *const offered[] = {
	"attention.raised", "attention.ended", "download.failed", "import.needs-review", "import.finished", NULL
};

/* The events of Needs attention, first in the list of events. */
static const gchar *const first[] = { "attention.raised", "attention.ended", NULL };

/*
 * The groups of a destination's form, in the order a person thinks of what
 * Axis does (notice-event-groups): an event is in the first group one of
 * whose prefixes it begins with, and in "Other" when it is in none, so that
 * an event the catalogue gains is still offered.  A form's box group:<key>
 * chooses all of a group's events or none of them (read_events()).
 */
#define OTHER_KEY   "other"
#define OTHER_TITLE "Other"

static const struct
{
	const gchar *key;
	const gchar *title;
	const gchar *prefixes[4];
} groups[] = {
	{ "attention", "Needs attention", { "attention.", NULL } },
	{ "downloads", "Downloads", { "grab.", "download.", "client.", NULL } },
	{ "imports", "Imports", { "import.", NULL } },
	{ "library", "Library and files", { "title.", "library.", "file.", NULL } },
	{ "conversions", "Conversions", { "conversion.", "worker.", NULL } },
	{ "indexers", "Indexers", { "indexer.", NULL } },
	{ "disks", "Disks", { "disk.", NULL } },
	{ "requests", "Requests", { "request.", NULL } },
	{ "youtube", "YouTube", { "youtube.", NULL } },
	{ "axis", "Axis itself", { "system.", "settings.", "job.", NULL } }
};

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
	guint              matrix_pending;
	gboolean           stopping;
	/* The Matrix sign-ins that wait for a room, by the administrator's user
	 * name: the main loop's alone. */
	GHashTable        *setups;
	guint              sweep;   /* the timeout that forgets those not used */
};

/* A sign-in to a homeserver that waits for its room to be chosen. */
typedef struct
{
	gchar    *id;          /* random: what the forms of the later steps carry */
	gchar    *homeserver;
	gchar    *token;       /* a secret */
	gchar    *account;     /* the Matrix id the homeserver gave; nullable */
	gboolean  signed_in;   /* Axis's sign-in made the token, so Start again logs it out */
	guint     n;           /* the destination it is for; 0: a new one */
	gchar    *place;       /* that destination's id when the sign-in began */
	guint     timeout;     /* seconds each call may take, for the logout */
	gint64    used;        /* monotonic */
	gboolean  busy;        /* a step that saves runs */
} Setup;

typedef enum
{
	ACTION_SHOW,
	ACTION_FORM,   /* a destination's form; a new one's when n is 0 */
	ACTION_ASK,    /* the page that asks before a removal */
	ACTION_SAVE,
	ACTION_REMOVE,
	ACTION_TEST,
	ACTION_OFF,    /* switch a destination off: nothing is sent to it */
	ACTION_ON,
	ACTION_COMMON, /* the settings for every destination */
	/* Matrix */
	ACTION_MATRIX,          /* the page that signs in */
	ACTION_MATRIX_SIGN_IN,
	ACTION_MATRIX_TOKEN,
	ACTION_MATRIX_ROOMS,    /* the rooms to choose from */
	ACTION_MATRIX_USE,      /* one chosen */
	ACTION_MATRIX_CREATE_PAGE,
	ACTION_MATRIX_CREATE,
	ACTION_MATRIX_CANCEL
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
	/* off:N: switched off (the page's own value; the plugin only reads that it is there) */
	gboolean  off;
	gint64    off_time;  /* seconds since 1970; 0: not known */
	gchar    *off_by;    /* nullable */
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
	/* Matrix: what the step was given, from its form or its sign-in */
	gchar           *homeserver;  /* as typed, or the sign-in's */
	gchar           *mx_user;     /* the user name typed */
	gchar           *password;    /* a secret: the sign-in's step alone, wiped after its call */
	gchar           *mx_token;    /* a secret: typed, the sign-in's, or what a sign-in got */
	gchar           *account;     /* the account's Matrix id; nullable */
	gboolean         signed_in;
	gchar           *setup_id;    /* the sign-in the form was drawn for */
	gboolean         waiting;     /* a sign-in of this administrator waits (the page that signs in) */
	gchar           *room;        /* the room chosen */
	gchar           *room_name;
	gchar           *invite;
	gchar           *find;
	guint            timeout;
	/* and what it found */
	AxisMatrixRooms *rooms;
	gchar           *rooms_problem;
	GPtrArray       *people;      /* AxisMatrixPerson */
	gchar           *people_problem;
	gchar           *created;     /* the id of the room Axis created */
	gboolean         full;        /* no place for it: the page offers nothing */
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
		g_free(work->answers[i].off_by);
	}
	g_free(work->place);
	g_free(work->partly);
	g_free(work->text);
	g_free(work->problem);
	g_clear_error(&work->error);
	g_free(work->homeserver);
	g_free(work->mx_user);
	axis_secret_free(work->password);
	axis_secret_free(work->mx_token);
	g_free(work->account);
	g_free(work->setup_id);
	g_free(work->room);
	g_free(work->room_name);
	g_free(work->invite);
	g_free(work->find);
	axis_matrix_rooms_free(work->rooms);
	g_free(work->rooms_problem);
	if (work->people != NULL)
		g_ptr_array_unref(work->people);
	g_free(work->people_problem);
	g_free(work->created);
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

/* The named group @name is in, or -1 for none. */
static gint
group_of(const gchar *name)
{
	guint g;
	guint k;

	for (g = 0; g < G_N_ELEMENTS(groups); g++) {
		for (k = 0; groups[g].prefixes[k] != NULL; k++) {
			if (g_str_has_prefix(name, groups[g].prefixes[k]))
				return (gint)g;
		}
	}
	return -1;
}

static void
group_free(AxisWebNotifyGroup *group)
{
	g_ptr_array_unref(group->events);
	g_free(group);
}

static AxisWebNotifyGroup *
group_new(
	const gchar *key,
	const gchar *title
){
	AxisWebNotifyGroup *group = g_new0(AxisWebNotifyGroup, 1);

	group->key = key;
	group->title = title;
	group->events = g_ptr_array_new();
	return group;
}

GPtrArray *
axis_web_notify_event_groups(GPtrArray *events)
{
	GPtrArray *list = g_ptr_array_new_with_free_func((GDestroyNotify)group_free);
	AxisWebNotifyGroup *other = group_new(OTHER_KEY, OTHER_TITLE);
	guint g;
	guint i;
	guint k;

	for (g = 0; g < G_N_ELEMENTS(groups); g++) {
		AxisWebNotifyGroup *group = group_new(groups[g].key, groups[g].title);

		for (k = 0; groups[g].prefixes[k] != NULL; k++) {
			for (i = 0; i < events->len; i++) {
				const AxisPluginEventInfo *info = g_ptr_array_index(events, i);

				/* In the order of the group's prefixes; each event once, in
				 * its own group only. */
				if (g_str_has_prefix(info->name, groups[g].prefixes[k]) && group_of(info->name) == (gint)g &&
				    !g_ptr_array_find(group->events, info, NULL))
					g_ptr_array_add(group->events, (gpointer)info);
			}
		}
		if (group->events->len > 0)
			g_ptr_array_add(list, group);
		else
			group_free(group);
	}
	for (i = 0; i < events->len; i++) {
		const AxisPluginEventInfo *info = g_ptr_array_index(events, i);

		if (group_of(info->name) < 0)
			g_ptr_array_add(other->events, (gpointer)info);
	}
	if (other->events->len > 0)
		g_ptr_array_add(list, other);
	else
		group_free(other);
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
	/* The path as it was typed, which is what is kept and shown: the parsed
	 * one has its "." and ".." steps taken out, and whatever they stepped
	 * over with them. */
	p = strstr(text, "://");
	p = p != NULL ? strchr(p + 3, '/') : NULL;
	for (; p != NULL && *p != '\0'; p++) {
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
 * of plugins/webhook.c, word for word, which the Matrix sign-in uses too
 * (web/axis-matrix-parse.h). */
#define room_problem axis_matrix_room_problem

/* Whether @value (nullable: not on the form) is a number of minutes that
 * destination @n's @part takes: from its minimum to its maximum. */
static gboolean
minutes_fit(
	const AxisPluginView *view,
	guint                 n,
	guint                 part,
	const gchar          *value
){
	gint index = part_index(view, n, parts[part]);
	g_autofree gchar *number = value != NULL ? g_strstrip(g_strdup(value)) : NULL;
	guint64 minutes = 0;

	if (value == NULL || index < 0)
		return TRUE;
	return g_ascii_string_to_unsigned(number, 10, (guint64)MAX(view->settings[index].minimum, 0),
		(guint64)MAX(view->settings[index].maximum, 0), &minutes, NULL);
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
	if (form->values[PART_GROUP] != NULL && strcmp(form->values[PART_GROUP], "Off") != 0 &&
	    strcmp(form->values[PART_GROUP], "By title") != 0)
		return "Group repeated events must be Off or By title.";
	if (!minutes_fit(view, n, PART_QUIET, form->values[PART_QUIET]))
		return "The quiet time must be a whole number of minutes from 1 to 120.";
	if (!minutes_fit(view, n, PART_WAIT, form->values[PART_WAIT]))
		return "The longest wait must be a whole number of minutes from 1 to 1440.";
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

/* off:N, as the page wrote it: {"time": 1964995200, "by": "root"}.  Read as
 * data that may be anything: a value that is not that still means off. */
static void
read_off(
	Answer      *answer,
	const gchar *value
){
	g_autoptr(JsonParser) parser = json_parser_new();
	JsonObject *object;
	JsonNode *root;
	JsonNode *time;
	JsonNode *by;

	answer->off = TRUE;
	if (!json_parser_load_from_data(parser, value, -1, NULL))
		return;
	root = json_parser_get_root(parser);
	if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root))
		return;
	object = json_node_get_object(root);
	time = json_object_get_member(object, "time");
	by = json_object_get_member(object, "by");
	if (time != NULL && JSON_NODE_HOLDS_VALUE(time) && json_node_get_value_type(time) == G_TYPE_INT64)
		answer->off_time = json_node_get_int(time);
	if (by != NULL && JSON_NODE_HOLDS_VALUE(by) && json_node_get_value_type(by) == G_TYPE_STRING)
		answer->off_by = g_utf8_make_valid(json_node_get_string(by), -1);
}

static void
read_answers(Work *work)
{
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1] = { PLUGIN };
	guint i;

	if (!axis_db_pool_exec(work->owner->pool, "SELECT key, value FROM plugin_data WHERE plugin_id = $1 AND key IN"
	        " ('answer:1', 'answer:2', 'answer:3', 'answer:4', 'answer:5',"
	        " 'off:1', 'off:2', 'off:3', 'off:4', 'off:5')", 1, params, &rows, NULL))
		return;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *key = axis_db_result_get_text(rows, i, 0);
		gboolean off = g_str_has_prefix(key, "off:");
		guint n = (guint)(key[strlen(off ? "off:" : "answer:")] - '0');

		if (n < 1 || n > MOST)
			continue;
		if (off)
			read_off(&work->answers[n], axis_db_result_get_text(rows, i, 1));
		else if (!work->answers[n].there)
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
		if (!forget(work, "answer", n) || !forget(work, "off", n))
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
	/* Not switched off any more: the next one in this place starts on. */
	if (!forget(work, "off", n))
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

/* Switches destination @n off, or on again, by the page's own value off:N of
 * the plugin's store: the time and who, kept as they were when it is already
 * off.  A key that is there may always be written, and a new one only while
 * the plugin keeps fewer than 10,000 values, as for place:N.  Switched on,
 * the value is deleted.  The destination's settings are not touched.
 * (writing) */
static void
switch_destination(
	Work     *work,
	gboolean  off
){
	guint n = work->n;

	if (!in_use(work->view, n)) {
		work->missing = TRUE;
		return;
	}
	if (!off) {
		work->done = forget(work, "off", n);
		return;
	}
	{
		g_autoptr(AxisDbResult) rows = NULL;
		g_autoptr(JsonBuilder) builder = json_builder_new();
		g_autoptr(JsonGenerator) generator = json_generator_new();
		g_autoptr(JsonNode) root = NULL;
		g_autofree gchar *key = g_strdup_printf("off:%u", n);
		g_autofree gchar *value = NULL;
		const gchar *params[3];

		json_builder_begin_object(builder);
		json_builder_set_member_name(builder, "time");
		json_builder_add_int_value(builder, g_get_real_time() / G_USEC_PER_SEC);
		json_builder_set_member_name(builder, "by");
		json_builder_add_string_value(builder, work->user != NULL ? work->user : "");
		json_builder_end_object(builder);
		root = json_builder_get_root(builder);
		json_generator_set_root(generator, root);
		value = json_generator_to_data(generator, NULL);
		params[0] = PLUGIN;
		params[1] = key;
		params[2] = value;
		if (!axis_db_pool_exec(work->owner->pool, "INSERT INTO plugin_data (plugin_id, key, value, written_at)"
		        " SELECT $1, $2, $3, now() WHERE (SELECT count(*) FROM plugin_data WHERE plugin_id = $1) < 10000"
		        " ON CONFLICT (plugin_id, key) DO NOTHING RETURNING 1", 3, params, &rows, &work->error))
			return;
		if (axis_db_result_get_n_rows(rows) == 0) {
			g_autoptr(AxisDbResult) there = NULL;

			/* Already off keeps its time; else the store is full. */
			if (!axis_db_pool_exec(work->owner->pool, "SELECT 1 FROM plugin_data WHERE plugin_id = $1 AND key = $2", 2,
			        params, &there, &work->error))
				return;
			if (axis_db_result_get_n_rows(there) != 1) {
				g_set_error_literal(&work->error, AXIS_ERROR, AXIS_ERROR_CONFIG, "Webhook notifier already keeps as "
					"many values as a plugin may (10,000), so Axis did not switch the destination off.");
				return;
			}
		}
		work->done = TRUE;
	}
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

/* ── Matrix, on a worker thread ─────────────────────────────────── */

static gboolean
is_matrix(Action action)
{
	return action >= ACTION_MATRIX;
}

/* What each call to the homeserver may take: the Webhook notifier's own
 * "Seconds each may take", as for its messages. */
static guint
timeout_of(const AxisPluginView *view)
{
	guint64 seconds = 0;

	if (!g_ascii_string_to_unsigned(value_at(view, index_of(view, "timeout")), 10, 1, 25, &seconds, NULL))
		seconds = 15;
	return (guint)seconds;
}

/* Whether the place the step is for can take a Matrix destination now: one
 * in use for a change, the first that is free for a new one. */
static gboolean
matrix_target(Work *work)
{
	const AxisPluginView *view = work->view;
	guint n = work->n != 0 ? work->n : first_free(view);

	if (work->n != 0 && !in_use(view, work->n)) {
		work->missing = TRUE;
		return FALSE;
	}
	if (n == 0) {
		work->problem = places(view) == MOST ? g_strdup("Five destinations is the most.") :
			g_strdup_printf("This Webhook notifier has %u destinations at the most.", places(view));
		work->full = TRUE;
		return FALSE;
	}
	if (!has_rooms(view, n)) {
		work->problem = g_strdup("This Webhook notifier has no Matrix service.");
		work->full = TRUE;
		return FALSE;
	}
	return TRUE;
}

static AxisMatrixLink
link_of(const Work *work)
{
	AxisMatrixLink link;

	link.homeserver = work->homeserver;
	link.token = work->mx_token;
	link.timeout_s = work->timeout;
	return link;
}

/* The homeserver's address as typed, taken or not: a refused one is not
 * shown again, since it may hold a password. */
static gboolean
take_homeserver(Work *work)
{
	const gchar *why = NULL;
	gchar *base = axis_matrix_homeserver(work->homeserver, &why);

	g_free(work->homeserver);
	work->homeserver = base;
	if (base == NULL)
		work->problem = g_strdup(why);
	return base != NULL;
}

static void
matrix_sign_in(Work *work)
{
	g_autofree gchar *user = g_strstrip(g_strdup(work->mx_user != NULL ? work->mx_user : ""));
	g_autofree gchar *problem = NULL;
	const gchar *password = work->password != NULL ? work->password : "";

	if (!take_homeserver(work))
		return;
	if (*user == '\0' || strlen(user) > MATRIX_FIELD_BYTES || !g_utf8_validate(user, -1, NULL)) {
		work->problem = g_strdup("Enter the account's user name, such as axis or @axis:example.com.");
		return;
	}
	if (*password == '\0') {
		work->problem = g_strdup("Enter the account's password.");
		return;
	}
	if (strlen(password) > MATRIX_FIELD_BYTES || !g_utf8_validate(password, -1, NULL)) {
		work->problem = g_strdup("The password is longer than Axis takes, 1,024 bytes, or is not text.");
		return;
	}
	if (!axis_matrix_sign_in(work->homeserver, work->timeout, user, password, &work->mx_token, &work->account,
	        &problem)) {
		work->problem = g_steal_pointer(&problem);
		return;
	}
	work->signed_in = TRUE;
	work->done = TRUE;
}

static void
matrix_token(Work *work)
{
	g_autofree gchar *problem = NULL;
	AxisMatrixLink link;

	if (!take_homeserver(work))
		return;
	if (work->mx_token != NULL)
		g_strstrip(work->mx_token);
	if (work->mx_token == NULL || *work->mx_token == '\0') {
		work->problem = g_strdup("Enter the access token.");
		return;
	}
	if (!axis_matrix_token_ok(work->mx_token)) {
		work->problem = g_strdup("An access token has only letters, digits and signs of ASCII, without spaces. Copy "
			"it again from your Matrix client.");
		return;
	}
	link = link_of(work);
	if (!axis_matrix_check_token(&link, &work->account, &problem)) {
		work->problem = g_steal_pointer(&problem);
		return;
	}
	work->done = TRUE;
}

/* The destination, with the sign-in's address and token and @room, saved as
 * a destination's form saves it, under the writing lock.  A change keeps
 * the destination's name and events. */
static void
matrix_save(
	Work        *work,
	const gchar *room
){
	Form *form = &work->form;

	g_mutex_lock(&work->owner->writing);
	read_view(work);
	if (!shows_destinations(work)) {
		work->blocked = TRUE;
	} else {
		g_free(form->values[PART_KIND]);
		form->values[PART_KIND] = g_strdup("Matrix");
		axis_secret_free(form->values[PART_URL]);
		form->values[PART_URL] = g_strdup(work->homeserver);
		g_free(form->values[PART_ROOM]);
		form->values[PART_ROOM] = g_strdup(room);
		axis_secret_free(form->values[PART_TOKEN]);
		form->values[PART_TOKEN] = g_strdup(work->mx_token);
		if (work->n != 0) {
			g_clear_pointer(&form->values[PART_NAME], g_free);
			g_clear_pointer(&form->values[PART_EVENTS], g_free);
			form->events_shown = FALSE;
		}
		form->remove_token = FALSE;
		save(work);
		/* Removed since the sign-in: changed in the meantime, as a form's. */
		if (work->missing) {
			work->missing = FALSE;
			work->stale = TRUE;
		}
		if (work->done || work->error != NULL)
			read_view(work);
	}
	g_mutex_unlock(&work->owner->writing);
}

static void
matrix_rooms(Work *work)
{
	AxisMatrixLink link = link_of(work);

	axis_matrix_rooms_free(work->rooms);
	g_clear_pointer(&work->rooms_problem, g_free);
	work->rooms = axis_matrix_rooms(&link, &work->rooms_problem);
}

static void
matrix_use(Work *work)
{
	AxisMatrixLink link = link_of(work);
	g_autofree gchar *problem = NULL;
	gboolean joined = FALSE;
	const gchar *room;

	if (work->room != NULL)
		g_strstrip(work->room);
	room = work->room != NULL ? work->room : "";
	if (*room == '\0')
		work->problem = g_strdup("Choose a room.");
	else if (room_problem(room) != NULL)
		work->problem = g_strdup(room_problem(room));
	else if (!axis_matrix_enter(&link, room, &joined, &problem))
		work->problem = g_steal_pointer(&problem);
	else
		matrix_save(work, room);
	/* The rooms again, to choose another. */
	if (!work->done && !work->stale && !work->blocked)
		matrix_rooms(work);
}

static void
matrix_find(Work *work)
{
	AxisMatrixLink link = link_of(work);

	if (work->find == NULL)
		return;
	g_strstrip(work->find);
	if (*work->find == '\0')
		return;
	if (!g_utf8_validate(work->find, -1, NULL) || g_utf8_strlen(work->find, -1) > MATRIX_FIND_CHARS) {
		work->people_problem = g_strdup("Search for at most 100 characters.");
		return;
	}
	work->people = axis_matrix_find(&link, work->find, &work->people_problem);
}

static void
matrix_create(Work *work)
{
	AxisMatrixLink link = link_of(work);
	g_autofree gchar *problem = NULL;
	const gchar *name;
	const gchar *invite;

	if (work->room_name != NULL)
		g_strstrip(work->room_name);
	if (work->invite != NULL)
		g_strstrip(work->invite);
	name = work->room_name != NULL ? work->room_name : "";
	invite = work->invite != NULL ? work->invite : "";
	if (*name == '\0') {
		work->problem = g_strdup("Give the room a name, such as Axis notices.");
		return;
	}
	if (!g_utf8_validate(name, -1, NULL) || g_utf8_strlen(name, -1) > 255) {
		work->problem = g_strdup("The room's name must be text of at most 255 characters.");
		return;
	}
	if (*invite != '\0' && axis_matrix_user_problem(invite) != NULL) {
		work->problem = g_strdup(axis_matrix_user_problem(invite));
		return;
	}
	if (*invite != '\0' && g_strcmp0(invite, work->account) == 0) {
		work->problem = g_strdup("That is the account you signed in with, which is in the room from the start. Name "
			"another person, or leave the field empty.");
		return;
	}
	work->created = axis_matrix_create(&link, name, *invite != '\0' ? invite : NULL, &problem);
	if (work->created == NULL) {
		work->problem = g_steal_pointer(&problem);
		return;
	}
	matrix_save(work, work->created);
}

/* A Matrix step: what it needs from the homeserver, and for a room chosen
 * or created, the destination saved. */
static void
matrix_run(Work *work)
{
	read_view(work);
	work->timeout = timeout_of(work->view);
	if (!shows_destinations(work)) {
		work->blocked = TRUE;
		return;
	}
	if (!matrix_target(work))
		return;
	switch (work->action) {
	case ACTION_MATRIX:
		/* The id that the forms carry. */
		if (work->n != 0)
			(void)read_place(work, work->n);
		break;
	case ACTION_MATRIX_SIGN_IN:
	case ACTION_MATRIX_TOKEN:
		/* Drawn for the destination in that place now. */
		if (work->n != 0 && !same_destination(work, work->n))
			break;
		if (work->action == ACTION_MATRIX_SIGN_IN)
			matrix_sign_in(work);
		else
			matrix_token(work);
		break;
	case ACTION_MATRIX_ROOMS:
		matrix_rooms(work);
		break;
	case ACTION_MATRIX_USE:
		matrix_use(work);
		break;
	case ACTION_MATRIX_CREATE_PAGE:
		matrix_find(work);
		break;
	case ACTION_MATRIX_CREATE:
		matrix_create(work);
		break;
	default:
		break;
	}
}

static void
work_run(Work *work)
{
	gboolean changes = work->action == ACTION_SAVE || work->action == ACTION_REMOVE || work->action == ACTION_COMMON ||
		work->action == ACTION_OFF || work->action == ACTION_ON;

	if (is_matrix(work->action)) {
		matrix_run(work);
		/* The password is of the call alone. */
		axis_secret_free(g_steal_pointer(&work->password));
		read_answers(work);
		return;
	}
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
		case ACTION_OFF:
		case ACTION_ON:
			switch_destination(work, work->action == ACTION_OFF);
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
	if (g_strcmp0(key, "off") == 0)
		return "The destination is switched off. Nothing is sent to it, and what happens while it is off is not sent "
			"later. Its settings are kept.";
	if (g_strcmp0(key, "on") == 0)
		return "The destination is switched on. It gets what happens from now on.";
	if (g_strcmp0(key, "common") == 0)
		return "The settings for every destination were saved.";
	if (g_strcmp0(key, "matrix-added") == 0)
		return "The Matrix destination was added. Send a test to see that it arrives in the room.";
	if (g_strcmp0(key, "matrix-saved") == 0)
		return "The destination now sends to the room you chose. Send a test to see that it arrives.";
	if (g_strcmp0(key, "matrix-ended") == 0)
		return "Axis forgot your sign-in to Matrix, and saved nothing.";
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

/* What the table shows of a room id.  A room of the newer room versions has
 * a hash for an id, some 44 characters with no server's name in it: it says
 * nothing to a person and fills the cell, so a long id is cut.  The form of
 * a change shows it whole. */
#define ROOM_SHOWN 20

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
	if (g_utf8_validate(room, -1, NULL) && g_utf8_strlen(room, -1) > ROOM_SHOWN + 3) {
		g_autofree gchar *start = g_utf8_substring(room, 0, ROOM_SHOWN);
		g_autofree gchar *cut = g_strconcat(start, "...", NULL);

		ADD(cell, line("help", cut));
	} else {
		ADD(cell, line("help", room));
	}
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

/* How destination @n groups repeated events, in a line for its row. */
static gchar *
group_words(
	const AxisPluginView *view,
	guint                 n
){
	const gchar *group = value_at(view, part_index(view, n, "group"));

	if (strcmp(group, "Off") == 0)
		return g_strdup("Each event is sent at once.");
	return g_strdup_printf("Repeated events are grouped by title: quiet time %s minutes, longest wait %s minutes.",
		value_at(view, part_index(view, n, "group_quiet")), value_at(view, part_index(view, n, "group_wait")));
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

	if (answer->off) {
		g_autofree gchar *when = NULL;
		g_autofree gchar *by = NULL;

		/* A time from the plugin's store: not before 1970, and not in the future. */
		if (answer->off_time > 0 && answer->off_time <= now / G_USEC_PER_SEC + 60)
			when = axis_web_format_time(answer->off_time * G_USEC_PER_SEC, "");
		if (answer->off_by != NULL && *answer->off_by != '\0')
			by = g_utf8_strlen(answer->off_by, -1) > NAME_CHARS ? g_utf8_substring(answer->off_by, 0, NAME_CHARS) :
				g_strdup(answer->off_by);
		g_string_append(said, "Off");
		if (when != NULL && *when != '\0')
			g_string_append_printf(said, " since %s", when);
		if (by != NULL)
			g_string_append_printf(said, ", by %s", by);
		ADD(cell, line(NULL, said->str));
		ADD(cell, line("help", "Nothing is sent to it."));
		return;
	}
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
		{ "Last answer", AXIS_WEB_COL_WIDE },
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
		AxisWebActionRow *actions;

		if (!in_use(view, n))
			continue;
		name = name_of(view, n);
		change = g_strdup_printf(PAGE "/%u", n);
		ask = g_strdup_printf(PAGE "/%u/remove", n);
		row = htmx_tr_new();
		events = htmx_td_new();
		answer = htmx_td_new();
		controls = htmx_td_new();
		ADD(row, htmx_td_new_with_text(name));
		ADD(row, service_cell(view, n));
		events_cell(events, value_at(view, part_index(view, n, "events")));
		if (part_index(view, n, "group") >= 0) {
			g_autofree gchar *grouping = group_words(view, n);

			ADD(events, line("help", grouping));
		}
		ADD(row, events);
		answer_cell(answer, &work->answers[n]);
		ADD(row, answer);
		/* Change, then what is done to it, Remove (its confirmation page)
		 * last and apart. */
		actions = axis_web_action_row_new(work->request);
		axis_web_action_row_link(actions, AXIS_WEB_ACTION_PLAIN, change, "Change");
		if (on) {
			g_autofree gchar *action = g_strdup_printf(PAGE "/%u/test", n);

			axis_web_action_row_post(actions, AXIS_WEB_ACTION_PLAIN, action, "Send a test");
		}
		{
			g_autofree gchar *switch_to = g_strdup_printf(PAGE "/%u/%s", n, work->answers[n].off ? "on" : "off");

			axis_web_action_row_post(actions, AXIS_WEB_ACTION_PLAIN, switch_to,
				work->answers[n].off ? "Switch on" : "Switch off");
		}
		axis_web_action_row_link(actions, AXIS_WEB_ACTION_DANGER, ask, "Remove");
		ADD(controls, axis_web_action_row_end(actions));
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
	if (shown > 0)
		ADD(card, paragraph("help", "Switch off keeps a destination and its settings, and sends nothing to it. What "
			"happens while it is off is not sent when you switch it on again: it gets only what happens from then on. "
			"A test still goes to it, and says that it is off."));
	if (shown < places(view)) {
		AxisWebActionRow *add = axis_web_action_row_new(NULL);

		axis_web_action_row_link(add, AXIS_WEB_ACTION_PLAIN, PAGE "/new", "Add a destination");
		/* Matrix, by signing in rather than with a room id and a token. */
		if (has_rooms(view, first_free(view)))
			axis_web_action_row_link(add, AXIS_WEB_ACTION_PLAIN, MATRIX_PAGE, "Add a Matrix room");
		ADD(card, axis_web_action_row_end(add));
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

#define GROUPS_HELP_ID "notice-event-groups-help"

/* One group of the events: a fieldset of its own, whose legend says how many
 * of its events are chosen, with a box for the whole group first and then a
 * box for each event.  The whole group's box is ticked when every event is
 * chosen, and group-was:<key> says how it was drawn, so that read_events()
 * sees whether a person changed it.  Two lines say what saving does to a box
 * that was changed: the style sheet shows the one that applies, without
 * script, and neither is shown without a style sheet. */
static HtmxNode *
group_field(
	const AxisWebNotifyGroup *group,
	const gchar              *value,
	guint                    *next /* the number of the next event's id */
){
	HtmxFieldset *set = htmx_fieldset_new();
	HtmxLegend *legend = htmx_legend_new();
	HtmxSpan *count = htmx_span_new();
	HtmxDiv *whole = htmx_div_new();
	HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxDiv *list = htmx_div_new();
	g_autofree gchar *id = g_strdup_printf("notice-group-%s", group->key);
	g_autofree gchar *name = g_strdup_printf("group:%s", group->key);
	g_autofree gchar *was = g_strdup_printf("group-was:%s", group->key);
	g_autofree gchar *heading = g_strdup_printf("%s ", group->title);
	g_autofree gchar *counted = NULL;
	g_autofree gchar *words = g_strdup_printf("Every event in %s", group->title);
	g_autofree gchar *all_words = g_strdup_printf("When you save, all %u are chosen.", group->events->len);
	HtmxLabel *text = htmx_label_new_for(id);
	HtmxNode *note;
	guint chosen = 0;
	guint i;

	for (i = 0; i < group->events->len; i++) {
		const AxisPluginEventInfo *info = g_ptr_array_index(group->events, i);

		if (line_in(value, info->name))
			chosen++;
	}
	counted = g_strdup_printf("%u of %u chosen", chosen, group->events->len);
	htmx_element_add_class(HTMX_ELEMENT(set), "event-group");
	htmx_node_set_text_content(HTMX_NODE(legend), heading);
	htmx_element_add_class(HTMX_ELEMENT(count), "event-count");
	htmx_node_set_text_content(HTMX_NODE(count), counted);
	ADD(legend, count);
	ADD(set, legend);
	htmx_element_add_class(HTMX_ELEMENT(whole), "field-check");
	htmx_element_add_class(HTMX_ELEMENT(whole), "event-group-all");
	htmx_input_set_name(box, name);
	htmx_input_set_value(box, "yes");
	htmx_element_set_id(HTMX_ELEMENT(box), id);
	htmx_element_set_attribute(HTMX_ELEMENT(box), "aria-describedby", GROUPS_HELP_ID);
	if (chosen == group->events->len)
		htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(text), words);
	ADD(whole, box);
	ADD(whole, text);
	ADD(set, whole);
	axis_web_auth_add(set, axis_web_auth_hidden(was, chosen == group->events->len ? "yes" : "no"));
	note = paragraph("event-group-note", all_words);
	htmx_element_add_class(HTMX_ELEMENT(note), "event-group-note-all");
	htmx_element_set_attribute(HTMX_ELEMENT(note), "hidden", "hidden");
	ADD(set, note);
	note = paragraph("event-group-note", "When you save, none of them is chosen.");
	htmx_element_add_class(HTMX_ELEMENT(note), "event-group-note-none");
	htmx_element_set_attribute(HTMX_ELEMENT(note), "hidden", "hidden");
	ADD(set, note);
	htmx_element_add_class(HTMX_ELEMENT(list), "event-list");
	for (i = 0; i < group->events->len; i++) {
		const AxisPluginEventInfo *info = g_ptr_array_index(group->events, i);
		g_autofree gchar *event = g_strdup_printf("events:%s", info->name);
		g_autofree gchar *event_id = g_strdup_printf("notice-event-%u", (*next)++);
		g_autofree gchar *label = g_strdup_printf("%s (%s)", info->label, info->name);

		ADD(list, check_box(event_id, event, label, line_in(value, info->name)));
	}
	ADD(set, list);
	return HTMX_NODE(set);
}

/* The events, as the Plugins page draws a setting of events, in groups
 * (axis_web_notify_event_groups()), Needs attention first. */
static HtmxNode *
events_field(
	const AxisPluginSetting *s,
	guint                    n,
	const gchar             *value
){
	g_autoptr(GPtrArray) events = events_in_order();
	g_autoptr(GPtrArray) list = axis_web_notify_event_groups(events);
	HtmxFieldset *set = htmx_fieldset_new();
	HtmxLegend *legend = htmx_legend_new();
	HtmxNode *help;
	guint next = 0;
	guint g;

	htmx_element_add_class(HTMX_ELEMENT(set), "field");
	htmx_element_add_class(HTMX_ELEMENT(set), "event-groups");
	htmx_node_set_text_content(HTMX_NODE(legend), label_of(s, n));
	ADD(set, legend);
	/* (The plugin's own words when it has some.) */
	ADD(set, paragraph("help", s->help != NULL && *s->help != '\0' ? s->help : "The events this destination is "
		"sent. The two of Needs attention tell you when something needs you, and when it no longer does."));
	help = paragraph("help", "Tick a group's first box to choose all of its events, or clear it to choose none of "
		"them. Axis does this when you save. You can still choose events one by one.");
	htmx_element_set_id(HTMX_ELEMENT(help), GROUPS_HELP_ID);
	ADD(set, help);
	axis_web_auth_add(set, axis_web_auth_hidden("events:shown", "yes"));
	for (g = 0; g < list->len; g++)
		ADD(set, group_field(g_ptr_array_index(list, g), value, &next));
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
	if (part == PART_KIND || part == PART_GROUP) {
		g_auto(GStrv) services = part == PART_KIND ? services_of(view, n) :
			g_strsplit(s->choices != NULL ? s->choices : "Off|By title", "|", -1);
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
	/* For Matrix, signing in finds the room and the token. */
	if (has_rooms(view, n) && (adding || strcmp(value_at(view, part_index(view, n, "kind")), "Matrix") == 0)) {
		g_autofree gchar *path = adding ? g_strdup(MATRIX_PAGE) : g_strdup_printf(MATRIX_PAGE "?for=%u", n);
		HtmxP *p = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(p), "help");
		htmx_node_set_text_content(HTMX_NODE(p), adding ? "For a Matrix room, Axis can sign in to the homeserver "
			"and list the account's rooms, so that you need no room id or token: " : "Axis can sign in to the "
			"homeserver again and list the account's rooms: ");
		ADD(p, link_to(path, adding ? "Add a Matrix room" : "Choose the room by signing in", NULL));
		axis_web_auth_add(content, p);
	}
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
	AxisWebActionRow *row = axis_web_action_row_new(work->request);
	HtmxNode *post;

	/* The way back first, the removal last and apart. */
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, PAGE, "Keep it, and go back to Notices");
	post = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, action, title);
	axis_web_auth_add(post, axis_web_auth_hidden("confirm", "yes"));
	axis_web_auth_add(post, axis_web_auth_hidden("place", work->place != NULL ? work->place : ""));
	ADD(content, axis_web_action_row_end(row));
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

/* ── Matrix: the sign-ins that wait (the main loop's) ───────────── */

static void
setup_free(Setup *setup)
{
	if (setup == NULL)
		return;
	g_free(setup->id);
	g_free(setup->homeserver);
	axis_secret_free(setup->token);
	g_free(setup->account);
	g_free(setup->place);
	g_free(setup);
}

/* A token to log out, on a thread of its own. */
typedef struct
{
	AxisWebNotify *owner;
	gchar         *homeserver;
	gchar         *token;    /* a secret */
	guint          timeout;
} SignOut;

static void
sign_out_thread(
	GTask        *task,
	gpointer      source,
	gpointer      data,
	GCancellable *cancellable
){
	SignOut *out = data;
	AxisMatrixLink link;

	link.homeserver = out->homeserver;
	link.token = out->token;
	link.timeout_s = out->timeout;
	axis_matrix_sign_out(&link);
	g_task_return_boolean(task, TRUE);
}

static void
sign_out_done(
	GObject      *source,
	GAsyncResult *result,
	gpointer      data
){
	SignOut *out = data;

	out->owner->matrix_pending--;
	g_free(out->homeserver);
	axis_secret_free(out->token);
	g_free(out);
}

/* Forgets @setup and wipes its token.  A token that Axis's own sign-in made
 * and that no destination took is logged out first, so that it works no
 * more, unless the page is stopping.  Not while a step saves it: the
 * destination may be taking it. */
static void
setup_forget(
	AxisWebNotify *self,
	Setup         *setup
){
	if (setup->signed_in && !setup->busy && !self->stopping) {
		SignOut *out = g_new0(SignOut, 1);
		g_autoptr(GTask) task = g_task_new(NULL, NULL, sign_out_done, out);

		out->owner = self;
		out->homeserver = g_strdup(setup->homeserver);
		out->token = g_steal_pointer(&setup->token);
		out->timeout = setup->timeout;
		self->matrix_pending++;
		/* sign_out_done() frees it. */
		g_task_set_task_data(task, out, NULL);
		g_task_run_in_thread(task, sign_out_thread);
	}
	setup_free(setup);
}

/* Takes @user's sign-in out of the table: %NULL when there is none. */
static Setup *
setup_take(
	AxisWebNotify *self,
	const gchar   *user
){
	gpointer key = NULL;
	gpointer value = NULL;

	if (user == NULL || !g_hash_table_steal_extended(self->setups, user, &key, &value))
		return NULL;
	g_free(key);
	return value;
}

/* Forgets each sign-in that was not used for SETUP_LIFE_US. */
static void
setups_expire(AxisWebNotify *self)
{
	g_autoptr(GPtrArray) gone = g_ptr_array_new();
	gint64 now = g_get_monotonic_time();
	GHashTableIter iter;
	gpointer key;
	gpointer value;
	guint i;

	g_hash_table_iter_init(&iter, self->setups);
	while (g_hash_table_iter_next(&iter, &key, &value)) {
		Setup *setup = value;

		if (!setup->busy && now - setup->used > SETUP_LIFE_US) {
			g_hash_table_iter_steal(&iter);
			g_free(key);
			g_ptr_array_add(gone, setup);
		}
	}
	for (i = 0; i < gone->len; i++)
		setup_forget(self, g_ptr_array_index(gone, i));
}

static gboolean
on_sweep(gpointer data)
{
	AxisWebNotify *self = data;

	setups_expire(self);
	if (g_hash_table_size(self->setups) > 0)
		return G_SOURCE_CONTINUE;
	self->sweep = 0;
	return G_SOURCE_REMOVE;
}

/* @user's sign-in that waits, now used again; %NULL when there is none. */
static Setup *
setup_of(
	AxisWebNotify *self,
	const gchar   *user
){
	Setup *setup;

	setups_expire(self);
	setup = user != NULL ? g_hash_table_lookup(self->setups, user) : NULL;
	if (setup != NULL)
		setup->used = g_get_monotonic_time();
	return setup;
}

/* @setup as @user's sign-in, in place of the one before; at most
 * MAX_SETUPS, the one used least recently going first. */
static void
setup_put(
	AxisWebNotify *self,
	const gchar   *user,
	Setup         *setup
){
	Setup *before = setup_take(self, user);

	if (before != NULL)
		setup_forget(self, before);
	while (g_hash_table_size(self->setups) >= MAX_SETUPS) {
		GHashTableIter iter;
		gpointer key;
		gpointer value;
		const gchar *oldest = NULL;
		gint64 used = G_MAXINT64;

		g_hash_table_iter_init(&iter, self->setups);
		while (g_hash_table_iter_next(&iter, &key, &value)) {
			if (((Setup *)value)->used < used) {
				used = ((Setup *)value)->used;
				oldest = key;
			}
		}
		{
			g_autofree gchar *name = g_strdup(oldest);

			setup_forget(self, setup_take(self, name));
		}
	}
	g_hash_table_insert(self->setups, g_strdup(user), setup);
	if (self->sweep == 0)
		self->sweep = g_timeout_add_seconds(60, on_sweep, self);
}

/* After a sign-in: what it got, kept for @work's administrator. */
static void
setup_keep(
	AxisWebNotify *self,
	Work          *work
){
	Setup *setup = g_new0(Setup, 1);

	setup->id = axis_random_public_id();
	setup->homeserver = g_strdup(work->homeserver);
	setup->token = g_steal_pointer(&work->mx_token);
	setup->account = g_strdup(work->account);
	setup->signed_in = work->signed_in;
	setup->n = work->n;
	setup->place = work->n != 0 ? g_strdup(work->place != NULL ? work->place : "") : NULL;
	setup->timeout = work->timeout;
	setup->used = g_get_monotonic_time();
	setup_put(self, work->user, setup);
}

/* ── Matrix: the pages ──────────────────────────────────────────── */

#define MATRIX_INTRO "Sign in to your Matrix homeserver, and choose one of the account's rooms, or have Axis create " \
	"a room and invite you. Axis keeps the account's access token, never its password. Use an account made for " \
	"Axis: its token gives the same access as the account."

#define MATRIX_ENDED "Your sign-in to Matrix has ended: it was not used for 15 minutes, you signed in again since, " \
	"or Axis started again. Nothing was saved. Sign in again."

/* The page for a form of a sign-in that ended. */
static HtmxResponse *
matrix_ended(HtmxRequest *request)
{
	g_autoptr(HtmxDiv) content = page_begin("Sign in to Matrix", MATRIX_INTRO);

	axis_web_auth_add(content, axis_web_auth_notice(TRUE, MATRIX_ENDED));
	ADD(content, link_to(MATRIX_PAGE, "Sign in again", "button"));
	ADD(content, link_to(PAGE, "Back to Notices", NULL));
	return respond(request, "Sign in to Matrix", g_steal_pointer(&content), 409);
}

/* The place the pages of a step draw a new destination's fields for. */
static guint
matrix_place(const Work *work)
{
	return work->n != 0 ? work->n : first_free(work->view);
}

/* A new destination's name and events, drawn as the destination's form
 * draws them. */
static void
add_new_fields(
	HtmxNode   *post,
	const Work *work
){
	const AxisPluginView *view = work->view;
	const Form *form = &work->form;
	guint n = matrix_place(work);
	g_autofree gchar *chosen = NULL;

	if (work->n != 0 || n == 0)
		return;
	add_field(post, view, n, PART_NAME, form->values[PART_NAME], FALSE);
	if (!form->events_shown)
		chosen = g_strjoinv("\n", (gchar **)offered);
	add_field(post, view, n, PART_EVENTS, form->events_shown ? form->values[PART_EVENTS] : chosen, FALSE);
}

/* The page that signs in, with a password or with a token. */
static HtmxResponse *
matrix_start_page(
	Work        *work,
	const gchar *problem,
	guint        status
){
	gboolean adding = work->n == 0;
	g_autofree gchar *name = adding ? NULL : name_of(work->view, work->n);
	g_autofree gchar *title = adding ? g_strdup("Add a Matrix room") : g_strdup_printf("Choose the room of %s", name);
	g_autofree gchar *number = adding ? g_strdup("") : g_strdup_printf("%u", work->n);
	g_autofree gchar *by_hand = adding ? g_strdup(PAGE "/new") : g_strdup_printf(PAGE "/%u", work->n);
	g_autoptr(HtmxDiv) content = page_begin(title, MATRIX_INTRO);
	const gchar *homeserver = work->homeserver != NULL ? work->homeserver : "";
	HtmxNode *card;
	HtmxNode *post;

	if (problem != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(TRUE, problem));
	if (work->full) {
		ADD(content, link_to(PAGE, "Back to Notices", NULL));
		return respond(work->request, title, g_steal_pointer(&content), status);
	}
	if (work->waiting) {
		g_autofree gchar *said = g_strdup_printf("You are signed in to Matrix as %s, and no room is chosen yet. "
			"Choose a room, or sign in again here.", work->account != NULL ? work->account : "an account");
		AxisWebActionRow *row = axis_web_action_row_new(NULL);

		card = axis_web_settings_card("Signed in already");
		ADD(card, paragraph(NULL, said));
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, MATRIX_PAGE "/rooms", "Choose a room");
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, MATRIX_PAGE "/create", "Create a room");
		ADD(card, axis_web_action_row_end(row));
		axis_web_auth_add(content, card);
	}
	/* The whole way, for someone who has no account for Axis yet: Axis makes
	 * no account, and says where one comes from. */
	if (adding && !work->waiting) {
		static const gchar *const steps[] = {
			"Make an account for Axis on your homeserver, with a name such as axis. Make it as you make any account "
			"there: by registering in your Matrix client, or as the homeserver's administrator. Axis cannot make it "
			"for you.",
			"Sign in below with that account. Do not use your own account.",
			"Choose the room. The shortest way is to have Axis create a room and invite you. To use a room that you "
			"have, invite the account to it from your Matrix client first: the room is then in the list here. The "
			"room must not be encrypted.",
			"Send a test from the Notices page, and look for it in the room."
		};
		HtmxOl *list = htmx_ol_new();
		guint k;

		card = axis_web_settings_card("If Axis has no Matrix account yet");
		htmx_element_set_id(HTMX_ELEMENT(card), "matrix-steps");
		for (k = 0; k < G_N_ELEMENTS(steps); k++) {
			HtmxLi *item = htmx_li_new();

			htmx_node_set_text_content(HTMX_NODE(item), steps[k]);
			ADD(list, item);
		}
		ADD(card, list);
		axis_web_auth_add(content, card);
	}
	card = axis_web_settings_card("Sign in with a password");
	post = axis_web_auth_post_form(work->request, MATRIX_PAGE "/sign-in");
	axis_web_auth_add(post, axis_web_auth_hidden("for", number));
	if (!adding)
		axis_web_auth_add(post, axis_web_auth_hidden("place", work->place != NULL ? work->place : ""));
	ADD(post, field("matrix-homeserver", "Homeserver", text_input("homeserver", homeserver, FALSE), "The address "
		"that your Matrix client shows as the homeserver, such as https://matrix.example.com.", NULL));
	ADD(post, field("matrix-user", "User name", text_input("user", work->mx_user, FALSE), "The name alone, such as "
		"axis, or the whole Matrix id, such as @axis:example.com.", NULL));
	ADD(post, field("matrix-password", "Password", text_input("password", NULL, TRUE), "Sent to the homeserver once, "
		"for a token. Axis does not keep it.", NULL));
	axis_web_auth_add(post, axis_web_auth_button("Sign in", NULL));
	ADD(card, post);
	axis_web_auth_add(content, card);

	card = axis_web_settings_card("Or use an access token");
	ADD(card, paragraph("help", "For a homeserver that signs in another way, such as single sign-on. In Element, the "
		"access token is under Settings, Help & About, Advanced."));
	post = axis_web_auth_post_form(work->request, MATRIX_PAGE "/token");
	axis_web_auth_add(post, axis_web_auth_hidden("for", number));
	if (!adding)
		axis_web_auth_add(post, axis_web_auth_hidden("place", work->place != NULL ? work->place : ""));
	ADD(post, field("matrix-token-homeserver", "Homeserver", text_input("homeserver", homeserver, FALSE), NULL, NULL));
	ADD(post, field("matrix-token", "Access token", text_input("token", NULL, TRUE), NULL, NULL));
	axis_web_auth_add(post, axis_web_auth_button("Use this token", NULL));
	ADD(card, post);
	axis_web_auth_add(content, card);
	{
		HtmxP *p = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(p), "help");
		ADD(p, link_to(by_hand, "Type the room id and the token instead", NULL));
		axis_web_auth_add(content, p);
	}
	ADD(content, link_to(PAGE, "Back to Notices", NULL));
	return respond(work->request, title, g_steal_pointer(&content), status);
}

/* One room to choose: its name, and under it its id and what to know. */
static HtmxNode *
room_choice(
	const AxisMatrixRoom *room,
	guint                 index,
	gboolean              checked
){
	HtmxDiv *block = htmx_div_new();
	HtmxDiv *div = htmx_div_new();
	HtmxInput *input = htmx_input_new(HTMX_INPUT_RADIO);
	g_autofree gchar *id = g_strdup_printf("matrix-room-%u", index);
	g_autofree gchar *shown = axis_matrix_clean(room->id, AXIS_MATRIX_MAX_ID_BYTES);
	HtmxLabel *label = htmx_label_new_for(id);
	g_autoptr(GString) about = g_string_new(room->named ? shown : "No name or alias");

	htmx_element_add_class(HTMX_ELEMENT(block), "matrix-room");
	htmx_element_add_class(HTMX_ELEMENT(div), "field-check");
	htmx_input_set_name(input, "room");
	htmx_input_set_value(input, room->id);
	htmx_element_set_id(HTMX_ELEMENT(input), id);
	if (room->encrypted)
		htmx_element_set_attribute(HTMX_ELEMENT(input), "disabled", "disabled");
	else if (checked)
		htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(label), room->name);
	ADD(div, input);
	ADD(div, label);
	ADD(block, div);
	if (room->encrypted)
		g_string_append(about, ". Encrypted: Axis sends plain text, so it cannot use this room.");
	else if (room->invited)
		g_string_append(about, ". An invitation: the account joins the room when you choose it.");
	ADD(block, line("help", about->str));
	return HTMX_NODE(block);
}

/* "30 more rooms are not listed." and what to do, @what being "room" or
 * "invitation". */
static void
add_more(
	HtmxNode    *parent,
	guint        more,
	const gchar *what,
	const gchar *then
){
	g_autofree gchar *text = NULL;

	if (more == 0)
		return;
	if (more == 1)
		text = g_strdup_printf("1 more %s is not listed.%s", what, then);
	else
		text = g_strdup_printf("%u more %ss are not listed.%s", more, what, then);
	ADD(parent, paragraph("help", text));
}

/* The rooms the account is in and is invited to, to choose one. */
static HtmxResponse *
matrix_rooms_page(
	Work        *work,
	const gchar *problem,
	guint        status
){
	gboolean adding = work->n == 0;
	g_autofree gchar *name = adding ? NULL : name_of(work->view, work->n);
	g_autofree gchar *intro = g_strdup_printf("Signed in to Matrix as %s. Choose the room that Axis sends notices "
		"to. A room with encryption cannot be chosen: Axis sends plain text.", work->account != NULL ? work->account :
		"an account");
	g_autoptr(HtmxDiv) content = page_begin("Choose a room", intro);
	const AxisMatrixRooms *rooms = work->rooms;

	if (problem != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(TRUE, problem));
	if (work->full) {
		ADD(content, link_to(PAGE, "Back to Notices", NULL));
		return respond(work->request, "Choose a room", g_steal_pointer(&content), status);
	}
	if (work->rooms_problem != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(TRUE, work->rooms_problem));
	if (rooms != NULL) {
		HtmxNode *card = axis_web_settings_card(adding ? "The new destination" : name);
		HtmxNode *post = axis_web_auth_post_form(work->request, MATRIX_PAGE "/rooms");
		HtmxFieldset *set = htmx_fieldset_new();
		HtmxLegend *legend = htmx_legend_new();
		guint shown = 0;
		guint i;

		axis_web_auth_add(post, axis_web_auth_hidden("setup", work->setup_id));
		htmx_element_add_class(HTMX_ELEMENT(set), "field");
		htmx_node_set_text_content(HTMX_NODE(legend), "Room");
		ADD(set, legend);
		for (i = 0; i < rooms->joined->len; i++, shown++) {
			const AxisMatrixRoom *room = g_ptr_array_index(rooms->joined, i);

			ADD(set, room_choice(room, shown, g_strcmp0(room->id, work->room) == 0));
		}
		add_more(HTMX_NODE(set), rooms->more_joined, "room", " Axis lists 100 rooms at the most. For another "
			"room, type its id on the destination's form.");
		for (i = 0; i < rooms->invited->len; i++, shown++) {
			const AxisMatrixRoom *room = g_ptr_array_index(rooms->invited, i);

			ADD(set, room_choice(room, shown, g_strcmp0(room->id, work->room) == 0));
		}
		add_more(HTMX_NODE(set), rooms->more_invited, "invitation", "");
		if (shown == 0)
			ADD(set, paragraph(NULL, "The account is in no room yet, and has no invitation. Create a room, or invite "
				"the account to a room from your Matrix client and open this page again."));
		ADD(post, set);
		if (shown > 0) {
			add_new_fields(post, work);
			axis_web_auth_add(post, axis_web_auth_button(adding ? "Add this destination" : "Use this room", NULL));
		}
		ADD(card, post);
		axis_web_auth_add(content, card);
	}
	{
		AxisWebActionRow *row = axis_web_action_row_new(work->request);
		HtmxNode *post;

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, MATRIX_PAGE "/create", "Create a room instead");
		post = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, MATRIX_PAGE "/cancel", "Sign out and start again");
		axis_web_auth_add(post, axis_web_auth_hidden("setup", work->setup_id));
		axis_web_auth_add(content, axis_web_action_row_end(row));
	}
	ADD(content, link_to(PAGE, "Back to Notices", NULL));
	return respond(work->request, "Choose a room", g_steal_pointer(&content), status);
}

/* A room created for the notices, and the one person to invite. */
static HtmxResponse *
matrix_create_page(
	Work        *work,
	const gchar *problem,
	guint        status
){
	gboolean adding = work->n == 0;
	g_autoptr(HtmxDiv) content = page_begin("Create a room", "Axis creates a private room without encryption, with "
		"the account you signed in with in it, and invites the person you name. That person gets the same power in "
		"the room as the account, so that they can rename it and invite others.");
	HtmxNode *card;
	HtmxNode *post;

	if (problem != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(TRUE, problem));
	if (work->full) {
		ADD(content, link_to(PAGE, "Back to Notices", NULL));
		return respond(work->request, "Create a room", g_steal_pointer(&content), status);
	}
	/* The search: a plain form of this page. */
	card = axis_web_settings_card("Find the person to invite");
	{
		HtmxForm *search = htmx_form_new();

		htmx_element_set_attribute(HTMX_ELEMENT(search), "action", MATRIX_PAGE "/create");
		htmx_element_set_attribute(HTMX_ELEMENT(search), "method", "get");
		ADD(search, field("matrix-find", "Name or Matrix id", text_input("find", work->find, FALSE), "Searches the "
			"homeserver's user directory. A homeserver may list only the people who share a room with the account, "
			"or nobody.", NULL));
		axis_web_auth_add(search, axis_web_auth_button("Search", NULL));
		ADD(card, search);
	}
	if (work->people_problem != NULL) {
		axis_web_auth_add(card, axis_web_auth_notice(TRUE, work->people_problem));
	} else if (work->people != NULL && work->people->len == 0) {
		ADD(card, paragraph(NULL, "Nobody was found. Type the person's Matrix id below, such as @ann:example.com."));
	} else if (work->people != NULL) {
		guint i;

		for (i = 0; i < work->people->len; i++) {
			const AxisMatrixPerson *person = g_ptr_array_index(work->people, i);
			g_autofree gchar *escaped = g_uri_escape_string(person->id, NULL, FALSE);
			g_autofree gchar *path = g_strdup_printf(MATRIX_PAGE "/create?invite=%s", escaped);
			HtmxDiv *row = htmx_div_new();

			htmx_element_add_class(HTMX_ELEMENT(row), "matrix-person");
			ADD(row, line(NULL, *person->name != '\0' ? person->name : person->id));
			ADD(row, line("help", person->id));
			ADD(row, link_to(path, "Invite this person", NULL));
			ADD(card, row);
		}
	}
	axis_web_auth_add(content, card);

	card = axis_web_settings_card("The room");
	htmx_element_set_id(HTMX_ELEMENT(card), "matrix-create");
	post = axis_web_auth_post_form(work->request, MATRIX_PAGE "/create");
	axis_web_auth_add(post, axis_web_auth_hidden("setup", work->setup_id));
	ADD(post, field("matrix-room-name", "Room name", text_input("room_name", work->room_name != NULL ? work->room_name :
		"Axis notices", FALSE), NULL, NULL));
	ADD(post, field("matrix-invite", "Person to invite", text_input("invite", work->invite, FALSE), "Their Matrix id, "
		"such as @ann:example.com. Empty: nobody is invited, for when the account you signed in with is your own.",
		NULL));
	add_new_fields(post, work);
	axis_web_auth_add(post, axis_web_auth_button(adding ? "Create the room and add this destination" :
		"Create the room and use it", NULL));
	ADD(card, post);
	axis_web_auth_add(content, card);
	{
		AxisWebActionRow *row = axis_web_action_row_new(NULL);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, MATRIX_PAGE "/rooms", "Choose a room of the account instead");
		axis_web_auth_add(content, axis_web_action_row_end(row));
	}
	ADD(content, link_to(PAGE, "Back to Notices", NULL));
	return respond(work->request, "Create a room", g_steal_pointer(&content), status);
}

/* A line of the log for a Matrix step, with nothing of what was typed or
 * answered. */
static void
matrix_audit(
	const Work  *work,
	const gchar *word,
	gboolean     done
){
	g_autofree gchar *number = work->n > 0 ? g_strdup_printf("%u", work->n) : g_strdup("-");

	axis_web_auth_audit("notices matrix %s%s: destination=%s by=%s client=%s", word, done ? "" : " refused", number,
		work->user, axis_web_request_get_client_address(work->request));
}

static HtmxResponse *
matrix_answer(Work *work)
{
	AxisWebNotify *self = work->owner;
	const gchar *reason = work->problem != NULL ? work->problem : work->error != NULL ? work->error->message : NULL;
	gboolean saves = work->action == ACTION_MATRIX_USE || work->action == ACTION_MATRIX_CREATE;

	switch (work->action) {
	case ACTION_MATRIX_SIGN_IN:
		matrix_audit(work, "signed in", work->done);
		break;
	case ACTION_MATRIX_TOKEN:
		matrix_audit(work, "token taken", work->done);
		break;
	case ACTION_MATRIX_USE:
		audit(work, work->added ? "added" : "changed");
		break;
	case ACTION_MATRIX_CREATE:
		matrix_audit(work, "room created", work->created != NULL);
		if (work->created != NULL)
			audit(work, work->added ? "added" : "changed");
		break;
	default:
		break;
	}
	/* The sign-in the step was for: its token is the destination's now, or
	 * its destination is gone, or it waits again. */
	if (saves) {
		Setup *setup = g_hash_table_lookup(self->setups, work->user);

		if (setup != NULL && g_strcmp0(setup->id, work->setup_id) == 0) {
			setup->busy = FALSE;
			setup->used = g_get_monotonic_time();
			if (work->done || work->stale || work->missing) {
				setup = setup_take(self, work->user);
				if (work->done)
					setup->signed_in = FALSE;
				setup_forget(self, setup);
			}
		}
	}
	if (work->blocked)
		return show_page(work, NULL, FALSE, 409);
	if (work->stale || (work->missing && work->action != ACTION_MATRIX)) {
		g_autofree gchar *stale = work->created != NULL ? g_strdup_printf("Axis created the room %s, but this "
			"destination was changed or removed in the meantime, so Axis saved nothing. Open it again from the list.",
			work->created) : g_strdup_printf(STALE, "saved");

		return show_page(work, stale, TRUE, 409);
	}
	if (work->missing)
		return not_found(work->request);
	switch (work->action) {
	case ACTION_MATRIX:
		return matrix_start_page(work, work->problem, work->problem != NULL ? 409 : 200);
	case ACTION_MATRIX_SIGN_IN:
	case ACTION_MATRIX_TOKEN:
		if (!work->done)
			return matrix_start_page(work, reason, 409);
		setup_keep(self, work);
		return axis_web_place_redirect(work->request, MATRIX_PAGE "/rooms", NULL, NULL);
	case ACTION_MATRIX_ROOMS:
		return matrix_rooms_page(work, work->problem, work->problem != NULL ? 409 : 200);
	case ACTION_MATRIX_USE:
		if (!work->done)
			return matrix_rooms_page(work, reason, 409);
		return axis_web_place_redirect(work->request, PAGE, work->added ? "matrix-added" : "matrix-saved", NULL);
	case ACTION_MATRIX_CREATE_PAGE:
		return matrix_create_page(work, work->problem, work->problem != NULL ? 409 : 200);
	case ACTION_MATRIX_CREATE:
		if (!work->done) {
			g_autofree gchar *said = work->created != NULL && reason != NULL ? g_strdup_printf("Axis created the room "
				"%s, but did not save the destination: %s", work->created, reason) : g_strdup(reason);

			return matrix_create_page(work, said, 409);
		}
		return axis_web_place_redirect(work->request, PAGE, work->added ? "matrix-added" : "matrix-saved", NULL);
	default:
		return not_found(work->request);
	}
}

static HtmxResponse *
work_answer(Work *work)
{
	const gchar *reason = work->problem != NULL ? work->problem : work->error != NULL ? work->error->message : NULL;
	/* What was done before the step that failed, then why it failed. */
	g_autofree gchar *message = work->partly != NULL && !work->done && reason != NULL ?
		g_strdup_printf("%s %s", work->partly, reason) : g_strdup(reason);
	gboolean adding = work->action == ACTION_SAVE && work->added;

	if (is_matrix(work->action))
		return matrix_answer(work);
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
	case ACTION_OFF:
		audit(work, "switched off");
		break;
	case ACTION_ON:
		audit(work, "switched on");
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
	case ACTION_OFF:
	case ACTION_ON:
		if (!work->done)
			return show_page(work, message != NULL ? message : "Axis could not switch the destination.", TRUE, 409);
		return axis_web_place_redirect(work->request, PAGE, work->action == ACTION_OFF ? "off" : "on", NULL);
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

/* The steps that wait for a homeserver are counted apart. */
static gboolean
calls_out(Action action)
{
	return is_matrix(action) && action != ACTION_MATRIX;
}

static guint *
count_of(
	AxisWebNotify *self,
	Action         action
){
	if (calls_out(action))
		return &self->matrix_pending;
	return action == ACTION_TEST ? &self->tests_pending : &self->pending;
}

static guint
limit_of(Action action)
{
	if (calls_out(action))
		return MAX_MATRIX;
	return action == ACTION_TEST ? MAX_TESTS : MAX_PENDING;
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
	if (self->stopping || *count_of(self, action) >= limit_of(action)) {
		HtmxResponse *busy = axis_web_error_respond(request, 503, "Axis is busy",
			"Axis is busy. Try again in a few seconds.");

		htmx_response_add_header(busy, "Retry-After", "5");
		return busy;
	}
	work->owner = self;
	work->action = action;
	work->n = n;
	work->user = g_strdup(axis_web_request_get_username(request));
	/* A step that saves: its sign-in takes no other until it is answered. */
	if (action == ACTION_MATRIX_USE || action == ACTION_MATRIX_CREATE) {
		Setup *setup = g_hash_table_lookup(self->setups, work->user);

		if (setup != NULL)
			setup->busy = TRUE;
	}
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

/* The events a form chose, when it had them: those whose own box is ticked,
 * but for a group whose box (group:<key>) the form changed from how it was
 * drawn (group-was:<key>): all of its events when it was ticked, none when it
 * was cleared, whatever their own boxes say.  A form without the groups'
 * fields chooses by the events' own boxes alone, as before the groups.  The
 * events are written in the catalogue's order, as before the groups. */
static void
read_events(
	HtmxRequest *request,
	Form        *form
){
	g_autoptr(GString) chosen = NULL;
	g_autoptr(GPtrArray) ordered = NULL;
	g_autoptr(GPtrArray) list = NULL;
	g_autoptr(GHashTable) whole = NULL; /* an event's name: "all" or "none" */
	const AxisPluginEventInfo *events;
	guint n;
	guint g;
	guint i;

	if (htmx_request_get_form_value(request, "events:shown") == NULL)
		return;
	ordered = events_in_order();
	list = axis_web_notify_event_groups(ordered);
	whole = g_hash_table_new(g_str_hash, g_str_equal);
	for (g = 0; g < list->len; g++) {
		const AxisWebNotifyGroup *group = g_ptr_array_index(list, g);
		g_autofree gchar *box = g_strdup_printf("group:%s", group->key);
		g_autofree gchar *was = g_strdup_printf("group-was:%s", group->key);
		gboolean ticked = htmx_request_get_form_value(request, box) != NULL;
		gboolean drawn = g_strcmp0(htmx_request_get_form_value(request, was), "yes") == 0;

		if (ticked == drawn)
			continue;
		for (i = 0; i < group->events->len; i++) {
			const AxisPluginEventInfo *info = g_ptr_array_index(group->events, i);

			g_hash_table_insert(whole, (gpointer)info->name, (gpointer)(ticked ? "all" : "none"));
		}
	}
	chosen = g_string_new(NULL);
	events = axis_plugin_catalogue_events(&n);
	for (i = 0; i < n; i++) {
		g_autofree gchar *name = g_strdup_printf("events:%s", events[i].name);
		const gchar *decided = g_hash_table_lookup(whole, events[i].name);

		if (decided != NULL ? strcmp(decided, "all") == 0 : htmx_request_get_form_value(request, name) != NULL)
			g_string_append_printf(chosen, "%s\n", events[i].name);
	}
	form->events_shown = TRUE;
	form->values[PART_EVENTS] = g_string_free(g_steal_pointer(&chosen), FALSE);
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
		/* An address is not its spaces; a room id and a number have none. */
		if (i == PART_URL || i == PART_ROOM || i == PART_QUIET || i == PART_WAIT)
			g_strstrip(form->values[i]);
	}
	read_events(request, form);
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
handle_off(HtmxRequest *request, GHashTable *params, gpointer data)
{
	guint n = number_of(params);

	return n == 0 ? not_found(request) : dispatch(data, request, ACTION_OFF, n, NULL);
}

static HtmxResponse *
handle_on(HtmxRequest *request, GHashTable *params, gpointer data)
{
	guint n = number_of(params);

	return n == 0 ? not_found(request) : dispatch(data, request, ACTION_ON, n, NULL);
}

static HtmxResponse *
handle_test(HtmxRequest *request, GHashTable *params, gpointer data)
{
	guint n = number_of(params);

	return n == 0 ? not_found(request) : dispatch(data, request, ACTION_TEST, n, NULL);
}

/* ── Matrix: the handlers ───────────────────────────────────────── */

/* A destination named by "for": 1 to MOST, else 0. */
static guint
number_in(const gchar *text)
{
	if (text == NULL || text[0] < '1' || text[0] > '0' + MOST || text[1] != '\0')
		return 0;
	return (guint)(text[0] - '0');
}

/* Whether "for" is there and names no destination. */
static gboolean
bad_number(const gchar *text)
{
	return text != NULL && *text != '\0' && number_in(text) == 0;
}

static HtmxResponse *
handle_matrix(HtmxRequest *request, GHashTable *params, gpointer data)
{
	AxisWebNotify *self = data;
	const gchar *wanted = htmx_request_get_query_param(request, "for");
	g_autoptr(Work) work = NULL;
	Setup *setup;

	if (bad_number(wanted))
		return not_found(request);
	work = g_new0(Work, 1);
	setup = self->manager != NULL && !self->plugins_off ? setup_of(self, axis_web_request_get_username(request)) :
		NULL;
	if (setup != NULL) {
		work->waiting = TRUE;
		work->account = g_strdup(setup->account);
	}
	return dispatch(self, request, ACTION_MATRIX, number_in(wanted), g_steal_pointer(&work));
}

/* A sign-in, with a password (@password) or with a token. */
static HtmxResponse *
sign_in_with(HtmxRequest *request, gpointer data, gboolean password)
{
	const gchar *wanted = htmx_request_get_form_value(request, "for");
	g_autoptr(Work) work = NULL;

	if (bad_number(wanted))
		return not_found(request);
	work = g_new0(Work, 1);
	work->homeserver = g_strdup(htmx_request_get_form_value(request, "homeserver"));
	work->form.place = g_strdup(htmx_request_get_form_value(request, "place"));
	if (password) {
		work->mx_user = g_strdup(htmx_request_get_form_value(request, "user"));
		work->password = g_strdup(htmx_request_get_form_value(request, "password"));
	} else {
		work->mx_token = g_strdup(htmx_request_get_form_value(request, "token"));
	}
	return dispatch(data, request, password ? ACTION_MATRIX_SIGN_IN : ACTION_MATRIX_TOKEN, number_in(wanted),
		g_steal_pointer(&work));
}

static HtmxResponse *
handle_matrix_sign_in(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return sign_in_with(request, data, TRUE);
}

static HtmxResponse *
handle_matrix_token(HtmxRequest *request, GHashTable *params, gpointer data)
{
	return sign_in_with(request, data, FALSE);
}

/* A later step of the administrator's sign-in: its work, with what the
 * sign-in holds; %NULL with @answer when there is none, when a form names
 * another (@posted), or while it saves. */
static Work *
work_of_setup(
	AxisWebNotify  *self,
	HtmxRequest    *request,
	gboolean        posted,
	HtmxResponse  **answer
){
	Setup *setup;
	Work *work;

	*answer = NULL;
	if (self->manager == NULL || self->plugins_off) {
		*answer = not_found(request);
		return NULL;
	}
	setup = setup_of(self, axis_web_request_get_username(request));
	if (setup == NULL || (posted && g_strcmp0(htmx_request_get_form_value(request, "setup"), setup->id) != 0)) {
		*answer = posted ? matrix_ended(request) : axis_web_place_redirect(request, MATRIX_PAGE, NULL, NULL);
		return NULL;
	}
	if (posted && setup->busy) {
		*answer = axis_web_error_respond(request, 409, "Not done yet", "Axis is still saving the room you chose. "
			"Open the Notices page in a moment.");
		return NULL;
	}
	work = g_new0(Work, 1);
	work->homeserver = g_strdup(setup->homeserver);
	work->mx_token = g_strdup(setup->token);
	work->account = g_strdup(setup->account);
	work->signed_in = setup->signed_in;
	work->setup_id = g_strdup(setup->id);
	work->form.place = g_strdup(setup->place);
	work->n = setup->n;
	work->added = setup->n == 0;
	return work;
}

/* A new destination's name and events, from a form. */
static void
read_new_fields(
	HtmxRequest *request,
	Work        *work
){
	const gchar *name = htmx_request_get_form_value(request, "name");

	if (work->n != 0)
		return;
	if (name != NULL)
		work->form.values[PART_NAME] = g_strdup(name);
	read_events(request, &work->form);
}

static HtmxResponse *
handle_matrix_rooms(HtmxRequest *request, GHashTable *params, gpointer data)
{
	HtmxResponse *answer = NULL;
	Work *work = work_of_setup(data, request, FALSE, &answer);

	return work == NULL ? answer : dispatch(data, request, ACTION_MATRIX_ROOMS, work->n, work);
}

static HtmxResponse *
handle_matrix_use(HtmxRequest *request, GHashTable *params, gpointer data)
{
	HtmxResponse *answer = NULL;
	Work *work = work_of_setup(data, request, TRUE, &answer);

	if (work == NULL)
		return answer;
	work->room = g_strdup(htmx_request_get_form_value(request, "room"));
	read_new_fields(request, work);
	return dispatch(data, request, ACTION_MATRIX_USE, work->n, work);
}

static HtmxResponse *
handle_matrix_create_page(HtmxRequest *request, GHashTable *params, gpointer data)
{
	HtmxResponse *answer = NULL;
	Work *work = work_of_setup(data, request, FALSE, &answer);
	const gchar *invite;

	if (work == NULL)
		return answer;
	work->find = g_strdup(htmx_request_get_query_param(request, "find"));
	/* A person chosen from a search: only an id in form fills the field. */
	invite = htmx_request_get_query_param(request, "invite");
	if (invite != NULL && axis_matrix_user_problem(invite) == NULL)
		work->invite = g_strdup(invite);
	return dispatch(data, request, ACTION_MATRIX_CREATE_PAGE, work->n, work);
}

static HtmxResponse *
handle_matrix_create(HtmxRequest *request, GHashTable *params, gpointer data)
{
	HtmxResponse *answer = NULL;
	Work *work = work_of_setup(data, request, TRUE, &answer);

	if (work == NULL)
		return answer;
	work->room_name = g_strdup(htmx_request_get_form_value(request, "room_name"));
	work->invite = g_strdup(htmx_request_get_form_value(request, "invite"));
	read_new_fields(request, work);
	return dispatch(data, request, ACTION_MATRIX_CREATE, work->n, work);
}

/* Start again: the sign-in forgotten, its token logged out when Axis's own
 * sign-in made it.  A form of a sign-in that ended has nothing to end. */
static HtmxResponse *
handle_matrix_cancel(HtmxRequest *request, GHashTable *params, gpointer data)
{
	AxisWebNotify *self = data;
	const gchar *user = axis_web_request_get_username(request);
	Setup *setup;

	if (self->manager == NULL || self->plugins_off)
		return not_found(request);
	setup = setup_of(self, user);
	if (setup != NULL && g_strcmp0(htmx_request_get_form_value(request, "setup"), setup->id) == 0) {
		if (setup->busy)
			return axis_web_error_respond(request, 409, "Not done yet", "Axis is still saving the room you chose. "
				"Open the Notices page in a moment.");
		setup_forget(self, setup_take(self, user));
		axis_web_auth_audit("notices matrix sign-in ended: by=%s client=%s", user,
			axis_web_request_get_client_address(request));
	}
	return axis_web_place_redirect(request, PAGE, "matrix-ended", NULL);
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
		{ HTMX_METHOD_GET, MATRIX_PAGE, handle_matrix },
		{ HTMX_METHOD_POST, MATRIX_PAGE "/sign-in", handle_matrix_sign_in },
		{ HTMX_METHOD_POST, MATRIX_PAGE "/token", handle_matrix_token },
		{ HTMX_METHOD_GET, MATRIX_PAGE "/rooms", handle_matrix_rooms },
		{ HTMX_METHOD_POST, MATRIX_PAGE "/rooms", handle_matrix_use },
		{ HTMX_METHOD_GET, MATRIX_PAGE "/create", handle_matrix_create_page },
		{ HTMX_METHOD_POST, MATRIX_PAGE "/create", handle_matrix_create },
		{ HTMX_METHOD_POST, MATRIX_PAGE "/cancel", handle_matrix_cancel },
		{ HTMX_METHOD_GET, PAGE "/:n", handle_form },
		{ HTMX_METHOD_POST, PAGE "/:n", handle_save },
		{ HTMX_METHOD_GET, PAGE "/:n/remove", handle_ask },
		{ HTMX_METHOD_POST, PAGE "/:n/remove", handle_remove },
		{ HTMX_METHOD_POST, PAGE "/:n/test", handle_test },
		{ HTMX_METHOD_POST, PAGE "/:n/off", handle_off },
		{ HTMX_METHOD_POST, PAGE "/:n/on", handle_on }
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
	self->setups = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)setup_free);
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
	/* The sign-ins' tokens wiped now, none logged out. */
	g_hash_table_remove_all(self->setups);
	if (self->sweep != 0) {
		g_source_remove(self->sweep);
		self->sweep = 0;
	}
}

guint
axis_web_notify_pending(AxisWebNotify *self)
{
	return self->pending + self->tests_pending + self->matrix_pending;
}

void
axis_web_notify_age_setups(
	AxisWebNotify *self,
	gint64         us
){
	GHashTableIter iter;
	gpointer value;

	g_hash_table_iter_init(&iter, self->setups);
	while (g_hash_table_iter_next(&iter, NULL, &value))
		((Setup *)value)->used -= us;
}

void
axis_web_notify_free(AxisWebNotify *self)
{
	if (self == NULL || axis_web_notify_pending(self) > 0)
		return;
	if (self->sweep != 0)
		g_source_remove(self->sweep);
	g_hash_table_destroy(self->setups);
	g_mutex_clear(&self->writing);
	g_free(self);
}
