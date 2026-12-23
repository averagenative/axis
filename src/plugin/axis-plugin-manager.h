/*
 * axis-plugin-manager.h - plugins, as the rest of Axis sees them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * There is one manager, or none (plugins are off).  The layers ask through
 * axis_plugin_ask() and axis_plugin_guard(), which cost one atomic read while
 * no plugin has the hook.  Both block, so they are called from job and worker
 * threads only, and never with a database connection or a lock held.
 */

#ifndef AXIS_PLUGIN_MANAGER_H
#define AXIS_PLUGIN_MANAGER_H

#include <gio/gio.h>

#include "db/axis-db-pool.h"
#include "plugin/axis-plugin-catalogue.h"
#include "plugin/include/axis-plugin.h"

G_BEGIN_DECLS

/* Where `make install` puts them, under the PREFIX whose bin has the daemon
 * (axis_plugin_installed()). */
#define AXIS_PLUGIN_BUILT_IN_DIR "/usr/lib/axis/plugins"
#define AXIS_PLUGIN_INCLUDE_DIR  "/usr/include/axis"

/* @path, one of the above, as it is for the program @self: beside its "bin",
 * wherever that is. */
gchar *
axis_plugin_installed(
	const gchar *self,
	const gchar *path
);

/* How long a decision may take. */
#define AXIS_PLUGIN_DECIDE_MS   2000
#define AXIS_PLUGIN_ACTIVATE_MS 10000
#define AXIS_PLUGIN_EVENT_S     30
#define AXIS_PLUGIN_PROVIDE_MS  60000
/* What a call may take beyond its own time while it waits for the database. */
#define AXIS_PLUGIN_DATABASE_MS 10000

/* How long a plugin's load may take, its trial in a child included (0:
 * %AXIS_PLUGIN_ACTIVATE_MS); for the tests, whose child is a sanitized axisd. */
void
axis_plugin_manager_set_load_timeout(guint timeout_ms);

/* Deliveries of an event before it is parked, and how long what is done is
 * kept. */
#define AXIS_PLUGIN_ATTEMPTS  6
/* How long what was delivered is kept, events and what they carry (titles,
 * paths, names, a login's address) with it, and how long scripts' runs are. */
#define AXIS_PLUGIN_KEEP_HOURS 24
#define AXIS_PLUGIN_KEEP_DAYS 7

/* Starts that ended unclean during a plugin's call, with no fault of it seen,
 * before it is put in quarantine all the same. */
#define AXIS_PLUGIN_MAX_UNCLEAN 3

typedef enum
{
	AXIS_PLUGIN_OFF,          /* a person has not enabled it */
	AXIS_PLUGIN_ACTIVE,
	AXIS_PLUGIN_NOT_STARTED,  /* its activate() said no */
	AXIS_PLUGIN_FAULTED,      /* faulted, hung or touched the signal handlers */
	AXIS_PLUGIN_QUARANTINED,  /* it ended the daemon before */
	AXIS_PLUGIN_CHANGED,      /* the file is not the one that was approved */
	AXIS_PLUGIN_BROKEN,       /* cannot be compiled, loaded or used */
	AXIS_PLUGIN_MISSING       /* known, and its file is gone */
} AxisPluginState;

typedef struct _AxisPluginManager AxisPluginManager;

typedef struct
{
	AxisDbPool   *pool;
	const gchar  *built_in_dir; /* nullable */
	/* The SHA-256 of each of Axis's own plugins as this build made them
	 * (nullable, NULL-terminated): one that was approved is approved again in
	 * the file of a newer Axis. */
	const gchar *const *own_sha256;
	const gchar  *plugin_dir;   /* nullable: an administrator's */
	const gchar  *include_dir;
	const gchar  *cc;           /* nullable: the default */
	const gchar  *checker;      /* nullable: axisd, which loads a plugin in a child first */
	gint          data_dir_fd;  /* the "plugins" folder of the data directory */
	const gchar  *data_dir;     /* its path */
	gboolean      safe;         /* load none, hold what they guard */
	gboolean      scripts_unconfined; /* a script may run unconfined when its plugin asks */
	const gchar  *safe_text;    /* why, for the pages (NULL: --no-plugins) */
	/* Asks for work, by name; nullable. */
	gboolean    (*request)(const gchar *what, const gchar *subject, gpointer data);
	gpointer      request_data;
	/* (nullable, atomic) Not 0: Axis was told to stop, before the manager was
	 * there for axis_plugin_manager_cancel(%NULL) to find; set it before that
	 * call. */
	const gint   *stop;
} AxisPluginConfig;

/* A copy for a page. */
typedef struct
{
	gchar            *id;
	gchar            *name;
	gchar            *version;
	gchar            *licence;
	gchar            *description;
	gchar            *file;
	gboolean          built_in;
	gboolean          source;     /* C, compiled here */
	gboolean          enabled;
	gboolean          loaded;
	AxisPluginState   state;
	gchar            *text;       /* why it is not active */
	gchar            *sha256;     /* of the file there now */
	gchar            *approved;   /* of the one approved */
	gchar            *approved_by;
	gchar            *fault;      /* the last one */
	guint             lost_threads; /* Axis's threads its calls that faulted or hung still hold */
	gchar           **events;
	gchar           **hooks;
	gchar           **scripts;    /* that a script setting may name */
	guint             n_settings;
	AxisPluginSetting *settings;  /* strings owned */
	gchar           **values;     /* as text; NULL for a secret */
	gboolean         *is_set;
	gboolean          provides;   /* kinds of its own: taken at a start only */
} AxisPluginView;

void
axis_plugin_view_free(AxisPluginView *view);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisPluginView, axis_plugin_view_free)

/* ── The daemon's side ──────────────────────────────────────────── */

/* What "axisd --check-plugin PATH TOKEN" does: loads it, in a process that has
 * nothing to lose.  The exit status, and why on standard error; on standard
 * output @token, when it loaded. */
gint
axis_plugin_check_object(
	const gchar *path,
	const gchar *token
);

/* Whether a plugin that is switched on has a say in what is replaced, deleted
 * or converted, by what the database knows of it: with plugins not allowed at
 * all, that is held, and the manager is made to say so. */
gboolean
axis_plugin_any_guards(
	AxisDbPool  *pool,
	gboolean    *guards,
	GError     **error
);

/* Scripts and compiles that run are ended, and none is begun; calls still
 * are.  %NULL: of the manager there is, also of one that is being made.  Before whoever waits for a call is waited for. */
void
axis_plugin_manager_cancel(AxisPluginManager *self);

/* Finds the plugins, loads the enabled ones, and becomes the manager that
 * axis_plugin_ask() asks.  Starts no thread but plugin threads. */
AxisPluginManager *
axis_plugin_manager_new(
	const AxisPluginConfig  *config,
	GError                 **error
);

/* The delivery of events begins. */
void
axis_plugin_manager_start(AxisPluginManager *self);

/* Events wait while the daemon does not hold its database lock. */
void
axis_plugin_manager_set_paused(
	AxisPluginManager *self,
	gboolean           paused
);

/* Delivers what is waiting for a moment, deactivates, and stops being the
 * manager.  Plugins are never unloaded, and @self is not freed while a call
 * that was abandoned runs. */
void
axis_plugin_manager_stop(AxisPluginManager *self);

/* Whether a delivery that began still runs; after the stop, it uses the pool. */
gboolean
axis_plugin_manager_is_busy(AxisPluginManager *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisPluginManager, axis_plugin_manager_stop)

/* With plugins off: what an earlier run subscribed to is forgotten, so that
 * nothing is recorded for plugins that will not run. */
void
axis_plugin_forget_subscriptions(AxisDbPool *pool);

/* (element-type AxisPluginView) */
GPtrArray *
axis_plugin_manager_list(AxisPluginManager *self);

AxisPluginView *
axis_plugin_manager_get(
	AxisPluginManager *self,
	const gchar       *id
);

/* Looks at the folders again. */
void
axis_plugin_manager_rescan(AxisPluginManager *self);

/* Approves the file of this hash and loads it.  %FALSE when it is another
 * one by now.  A plugin that then does not run is not an error: its state
 * says so. */
gboolean
axis_plugin_manager_enable(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *sha256,
	const gchar        *user,
	GError            **error
);

gboolean
axis_plugin_manager_disable(
	AxisPluginManager  *self,
	const gchar        *id,
	GError            **error
);

/* Clears a fault or a quarantine and tries it again. */
gboolean
axis_plugin_manager_retry(
	AxisPluginManager  *self,
	const gchar        *id,
	gboolean            recompile,
	GError            **error
);

/* @names and @values, NULL-terminated; a secret that is "" is kept. */
gboolean
axis_plugin_manager_set_settings(
	AxisPluginManager   *self,
	const gchar         *id,
	const gchar *const  *names,
	const gchar *const  *values,
	GError             **error
);

gboolean
axis_plugin_manager_clear_secret(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *key,
	GError            **error
);

/* Delivers a made-up event of the kind now; the text says how it went. */
gboolean
axis_plugin_manager_test(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *event,
	gchar             **text,
	GError            **error
);

/* As axis_plugin_manager_test(), with one field more, "destination", when
 * @destination is not %NULL; it is in no event's list of fields and comes
 * from Axis's own page alone: the number of the one place a plugin that sends
 * to several sends the test to (the Webhook notifier's, for the page
 * Notices).  @took (nullable): whether the plugin took the event, so that a
 * page can tell a refusal from a success. */
gboolean
axis_plugin_manager_test_to(
	AxisPluginManager  *self,
	const gchar        *id,
	const gchar        *event,
	const gchar        *destination,
	gboolean           *took,
	gchar             **text,
	GError            **error
);

/**
 * axis_plugin_http_send:
 * @method: "GET", "POST" or "PUT"
 * @url: the whole address, its path and query %-encoded
 * @content_type: (nullable): of @body; %NULL is "application/json"
 * @body: (nullable): of a POST or a PUT
 * @auth_header: (nullable): the header the secret goes in
 * @auth_value: (nullable): its value, blanked out of every message
 * @timeout_s: clamped to 1 to 60
 * @reply: (out) (optional) (transfer full): the body of a 2xx answer, made
 *   valid UTF-8; %NULL for any other
 * @problem: (out) (optional) (transfer full): why it was not sent or what
 *   went wrong, cleaned of the path, the host and the secret
 *
 * A request made exactly as a plugin's host->http() makes it, for Axis's own
 * page that sets up a plugin's destination (the Notices page's Matrix
 * sign-in, src/web/axis-matrix.c): the same checks, the same connection (the
 * plugins' purpose and traffic, so the outbound binding holds as for what a
 * plugin sends), the origin of @url alone, no redirect followed for a POST
 * or a PUT, an answer of at most 1 MiB.  No plugin's call is needed around
 * it.  Blocking: a worker thread.
 *
 * Returns: the status of the answer, or 0 when there was none
 */
guint
axis_plugin_http_send(
	const gchar  *method,
	const gchar  *url,
	const gchar  *content_type,
	const gchar  *body,
	const gchar  *auth_header,
	const gchar  *auth_value,
	guint         timeout_s,
	gchar       **reply,
	gchar       **problem
);

/* Why the administrator's folder was not read at the last look, or %NULL;
 * g_free() it. */
gchar *
axis_plugin_manager_get_dir_problem(AxisPluginManager *self);

/* Why this start loads no plugin (--no-plugins, plugins off while one that
 * is switched on has a say in something, a fault guard that cannot be set
 * up), or %NULL when it loads them; g_free() it. */
gchar *
axis_plugin_manager_get_safe_text(AxisPluginManager *self);

/* An event the database does not know of: best effort, from any thread. */
void
axis_plugin_note(
	const gchar *event,
	const gchar *field,
	...
);

AxisDbPool *
axis_plugin_manager_get_pool(AxisPluginManager *self);

/* One round of delivery (tests; the thread does it otherwise).  How many
 * were handled. */
guint
axis_plugin_manager_deliver(AxisPluginManager *self);

/* Calls tick() of each active plugin that has one, here and now, with @now_s
 * as the time (0: now): tests, which choose the time; the thread does it
 * every 30 seconds otherwise.  How many did their work. */
guint
axis_plugin_manager_tick(
	AxisPluginManager *self,
	gint64             now_s
);

/* ── The layers' side ───────────────────────────────────────────── */

typedef struct
{
	AxisPluginVerdict  verdict; /* ALLOW, DENY or DELAY */
	gboolean           approved; /* one said APPROVE where the hook takes it (request.decide) */
	gchar             *plugin;  /* who said so */
	gchar             *name;    /* and what it is called */
	gchar             *reason;
	guint              delay_s;
	GHashTable        *set;     /* (nullable) field -> value, as the last left it */
} AxisPluginDecision;

void
axis_plugin_decision_clear(AxisPluginDecision *decision);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisPluginDecision, axis_plugin_decision_clear)

/* Whether an object of a plugin was loaded into this process. */
gboolean
axis_plugin_any_loaded(void);

/* Whether any plugin that is on has @hook. */
gboolean
axis_plugin_has_hook(const gchar *hook);

/* Whether axis_plugin_guard() of @hook would ask anything or hold anything
 * now: %FALSE when it would pass at once.  For the work done only to ask,
 * which is not done then. */
gboolean
axis_plugin_guards(const gchar *hook);

/* Until called again with %FALSE, the guards of this thread record no hold
 * for a plugin that cannot answer: for a question whose "no" is final, where
 * a person's release could not make it go on (what stays is said otherwise). */
void
axis_plugin_guard_quietly(gboolean yes);

/* Asks every plugin with @hook, by priority, until one says no.  Fields are
 * pairs of name and value (a NULL value is left out), ended by NULL.  The
 * decision is ALLOW when none has an opinion. */
void
axis_plugin_ask(
	const gchar        *hook,
	AxisPluginDecision *decision,
	const gchar        *field,
	...
);

typedef enum
{
	AXIS_PLUGIN_GUARD_PASS,
	AXIS_PLUGIN_GUARD_DENIED,
	AXIS_PLUGIN_GUARD_HELD,
	AXIS_PLUGIN_GUARD_LATER /* only of a hook that may delay; not recorded */
} AxisPluginGuard;

/* As axis_plugin_ask(), for a hook whose policy is HOLD.  When a plugin that
 * has it cannot answer, @entity is held (recorded, and shown to a person) and
 * stays so until it is released.  When that cannot be recorded it is held all
 * the same.  @reason (out) (optional). */
AxisPluginGuard
axis_plugin_guard(
	const gchar  *hook,
	const gchar  *entity,
	const gchar  *label,
	gchar       **reason,
	const gchar  *field,
	...
);

/* The title @file_id is linked to, or %NULL; g_free() it.  Looked up only
 * while a plugin has a say in something. */
gchar *
axis_plugin_title_of_file(
	AxisDbPool *pool,
	gint64      file_id
);

/* As axis_plugin_guard(); a no of a plugin in @let (ids, NULL-terminated) is
 * passed over and the others are asked, since a person has seen that no and
 * decided otherwise.  One that cannot answer holds all the same.  @who (out)
 * (transfer full): the plugin whose answer it is. */
AxisPluginGuard
axis_plugin_guard_let(
	const gchar         *hook,
	const gchar         *entity,
	const gchar         *label,
	const gchar *const  *let,
	gchar              **who,
	gchar              **reason,
	const gchar         *field,
	...
);

/* The name (without its ending) a plugin gives import @import_id's film, or
 * %NULL: asked for once, and kept (plugin_name). */
gchar *
axis_plugin_import_name(
	gint64       import_id,
	const gchar *folder,
	const gchar *stem,
	const gchar *title,
	const gchar *release,
	const gchar *quality
);

/* (element-type AxisPluginRow): the rows a provider answered, or %NULL. */
typedef GHashTable AxisPluginRow;

/* Asks plugin @id's provide() for @operation. */
gboolean
axis_plugin_provide(
	const gchar   *id,
	const gchar   *operation,
	const gchar *const *fields,
	guint          timeout_ms,
	GPtrArray    **rows,
	GError       **error
);

/* The kinds the active plugins have: f(plugin id, provider, data). */
void
axis_plugin_manager_each_provider(
	AxisPluginManager *self,
	void             (*func)(const gchar *id, const AxisPluginProvider *provider, gpointer data),
	gpointer           data
);

typedef struct
{
	gchar *plugin;
	gchar *kind;
	gchar *a;
	gchar *b;
} AxisPluginBlock;

/* (element-type AxisPluginBlock): what the plugins put on @page. */
GPtrArray *
axis_plugin_blocks(
	const gchar *page,
	const gchar *only, /* (nullable): this plugin alone */
	const gchar *user
);

G_END_DECLS

#endif /* AXIS_PLUGIN_MANAGER_H */
