/*
 * axis-plugin-private.h - what the files of the plugin layer share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_PLUGIN_PRIVATE_H
#define AXIS_PLUGIN_PRIVATE_H

#include "plugin/axis-plugin-text.h"
#include "plugin/axis-fault-guard.h"
#include "plugin/axis-plugin-compile.h"
#include "plugin/axis-plugin-manager.h"
#include "plugin/axis-plugin-thread.h"

/* The description's size in the first version of the interface: never
 * shorter, whatever is added. */
#define AXIS_PLUGIN_INFO_SIZE_1 (G_STRUCT_OFFSET(AxisPluginInfo, parallel) + sizeof(guint))

G_BEGIN_DECLS

#define AXIS_PLUGIN_MAX_SETTINGS   100
#define AXIS_PLUGIN_MAX_VALUE      65536
#define AXIS_PLUGIN_MAX_FIELD      65536
#define AXIS_PLUGIN_MAX_FILE       (48 * 1024 * 1024) /* the field "file": a release's, as base64 */
#define AXIS_PLUGIN_MAX_ROWS       2000
#define AXIS_PLUGIN_MAX_BLOCKS     20
#define AXIS_PLUGIN_MAX_REASON     500

typedef struct _Plugin Plugin;

/* Plugins are made and never freed: a call that was abandoned may still use
 * its host. */
struct _Plugin
{
	AxisPluginHost         host; /* first: the host functions find the rest from it */
	AxisPluginManager     *manager;
	gchar                 *id;
	/* (manager->lock) */
	gchar                 *file;
	gboolean               built_in;
	gboolean               source;
	gchar                 *sha256;
	gchar                 *approved;
	gchar                 *approved_by;
	gboolean               enabled;
	gboolean               quarantined;
	gint                   unclean;
	gchar                 *fault;
	AxisPluginState        state;
	gchar                 *text;
	GHashTable            *values;     /* key -> value as text */
	gchar                **guards;     /* hooks it had when last loaded */
	/* Set when it is loaded, and then only replaced by another load. */
	const AxisPluginInfo  *info;
	gchar                 *loaded_sha256;
	gchar                 *object_key;    /* (manager->lock) what a source was compiled to last, and its hash */
	gchar                 *object_sha256;
	gboolean               activating;    /* (manager->lock) activate() runs */
	gboolean               activated;     /* (manager->lock) its deactivate() is owed */
	gchar                 *name;
	gchar                 *version;
	gchar                 *licence;
	gchar                 *description;
	AxisPluginSetting     *settings;   /* copies; NULL-terminated */
	guint                  n_settings;
	gchar                **events;
	gchar                **hooks;
	gchar                **depends;
	gchar                **conflicts;
	gint                   priority;
	GArray                *providers;  /* AxisPluginProvider, strings interned */
	guint                  event_timeout_s;
	guint                  decide_timeout_s;
	guint                  parallel;
	gint                   running;    /* atomic: calls in flight, abandoned ones too */
	guint                  epoch;      /* (manager->lock) grows at each start and stop: a call's of an earlier one is not this one's */
	GCancellable          *cancellable; /* (manager->lock) its scripts end when it is stopped */
	gboolean               ticking;    /* (manager->lock) its tick() runs */
	gconstpointer          code;       /* of info */
	gsize                  code_length;
};

struct _AxisPluginManager
{
	GMutex              lock;
	GMutex              change; /* one change of a plugin's state at a time */
	GPtrArray          *plugins; /* Plugin, sorted by id */
	AxisDbPool         *pool;
	gchar              *built_in_dir;
	gchar             **own_sha256;   /* of Axis's own plugins, as this build made them */
	gchar              *plugin_dir;
	gchar              *dir_problem;
	gchar              *data_dir;
	gint                data_dir_fd;
	gboolean            safe;
	gboolean            scripts_unconfined;
	gchar              *checker;
	AxisPluginCompiler *compiler;
	gchar              *compiler_problem;
	gboolean          (*request)(const gchar *what, const gchar *subject, gpointer data);
	gpointer            request_data;
	/* Delivery. */
	GThread            *thread;
	GCond               wake;
	gboolean            stopping;
	gboolean            paused;
	GQueue              notes; /* (lock) Note */
	GHashTable         *in_flight; /* (lock) "plugin entity" of each delivery being made */
	guint               deliverers; /* (lock) threads that make one */
	GCancellable       *cancellable; /* scripts end when Axis does */
	gint                hook_bits; /* atomic; written under lock.  Bits of the hooks an active plugin has, and above
	                                * them of those an enabled one that is not active has: one word, so that nobody
	                                * reads the one before a change and the other after it */
	gchar              *safe_text; /* why none is loaded */
	gint                n_holds;   /* atomic: whether anything may be held */
	gboolean            stopped;   /* (change) */
	gint64              start_until; /* (change) when the start has taken long enough; 0 after it */
};

#define AXIS_PLUGIN_HELD_SHIFT 16

/* Calls of one plugin at a time, abandoned ones too.  Beyond, they are
 * refused: one that hangs must not use up what all have (AXIS_PLUGIN_MAX_LOST). */
#define AXIS_PLUGIN_MAX_RUNNING 10

extern AxisPluginManager *axis_plugin_current; /* read with g_atomic_pointer_get() */

typedef enum
{
	OP_ACTIVATE,
	OP_DEACTIVATE,
	OP_EVENT,
	OP_DECIDE,
	OP_PROVIDE,
	OP_TICK
} Operation;

/* A call on its way, owned by the plugin thread while it runs.  What a
 * plugin changes in it, it changes through host functions, so it is whole
 * wherever the plugin faults. */
struct _AxisPluginAnswer
{
	gchar     *reason;
	guint      delay_s;
	GPtrArray *rows;   /* GHashTable; the first is the answer itself */
	GPtrArray *blocks; /* AxisPluginBlock */
};

typedef struct
{
	Plugin                *plugin;
	const AxisPluginInfo  *info;
	guint                  epoch;
	gboolean               counted;  /* in plugin->running */
	Operation              operation;
	AxisPluginCall         call;
	AxisPluginField       *fields;  /* owned, and their strings */
	gchar                 *name;
	gchar                 *event_id;
	AxisPluginAnswer       answer;
	AxisPluginVerdict      verdict;
	gboolean               ok;
	gboolean               cut;     /* a script of it was ended by a stop */
	AxisPluginCallWatch   *watch;   /* the caller's too: its time in the database, abandoned */
	gboolean               refused; /* a host function refused it once, and said so */
	gchar                 *said;    /* host->reason(): its reason, copied and cleaned */
	gchar                 *reason;  /* the plugin's own, copied */
} Invocation;

Invocation *
axis_plugin_invocation_new(
	Plugin      *plugin,
	Operation    operation,
	const gchar *name
);

void
axis_plugin_invocation_add(
	Invocation  *self,
	const gchar *field,
	const gchar *value
);

void
axis_plugin_invocation_free(gpointer data);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Invocation, axis_plugin_invocation_free)

/* Runs it (transfer full), and takes the plugin out of service when it misbehaves.  The
 * invocation back, or %NULL with @problem (transfer full) set.  It is not run
 * when the plugin was stopped, or started anew, since the invocation was made
 * (axis_plugin_invocation_new()). */
Invocation *
axis_plugin_invoke(
	Invocation  *invocation,
	guint        timeout_ms,
	gchar      **problem
);

/* As axis_plugin_invoke(), and how the call ended in @status: FAULT, TIMEOUT
 * and HANDLERS are the call's own failure; REFUSED when it was not made. */
Invocation *
axis_plugin_invoke_status(
	Invocation            *invocation,
	guint                  timeout_ms,
	gchar                **problem,
	AxisPluginCallStatus  *status
);

void
axis_plugin_host_fill(AxisPluginHost *host);

/* The active plugins, by priority and then id. */
GPtrArray *
axis_plugin_snapshot(AxisPluginManager *self);

Plugin *
axis_plugin_find(
	AxisPluginManager *self,
	const gchar       *id
);

gchar *
axis_plugin_value(
	Plugin      *plugin,
	const gchar *key
);

const AxisPluginSetting *
axis_plugin_setting(
	Plugin      *plugin,
	const gchar *key
);

/* A folder's scripts, or an empty list. */
gchar **
axis_plugin_list_scripts(AxisPluginManager *self);

gint
axis_plugin_hook_bit(const gchar *hook);

/* Whether a call that came back empty was not made, and says nothing of the
 * plugin. */
gboolean
axis_plugin_is_refused(
	Plugin      *plugin,
	const gchar *problem
);

/* A script of the call that this thread runs was ended by a stop. */
void
axis_plugin_mark_cut(void);

/* On a plugin thread, in a host function: the call's requests to the
 * database begin and end (their time is the database's, up to a point). */
void
axis_plugin_database_begin(void);

/* On a plugin thread, in host->reason(): the call's reason. */
void
axis_plugin_set_reason(const gchar *text);

void
axis_plugin_database_end(void);

/* On a plugin thread, in a host function: whether the call may still act
 * on Axis.  Not once it was abandoned, nor once its plugin was switched off
 * or on again, nor while plugins are paused.  The first refusal
 * of a call is logged with @what. */
gboolean
axis_plugin_may_act(const gchar *what);

extern gint axis_plugin_stopped_bits;

gpointer
axis_plugin_deliver_main(gpointer data);

/* Removes what is kept no longer (the deliverer does it each hour). */
void
axis_plugin_deliver_prune(AxisPluginManager *self);

/* Writes the notes that wait. */
void
axis_plugin_write_notes(AxisPluginManager *self);

gchar *
axis_plugin_call_to_json(const AxisPluginCall *call);

G_END_DECLS

#endif /* AXIS_PLUGIN_PRIVATE_H */
