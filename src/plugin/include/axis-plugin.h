/*
 * axis-plugin.h - what a plugin for Axis is written against
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A plugin is a shared object with one symbol, axis_plugin, made by
 * AXIS_PLUGIN_DEFINE().  It calls Axis through the AxisPluginHost it is
 * given and links nothing of Axis.  docs/28-write-a-plugin.md shows how to
 * write one, and docs/PLUGIN-API.md is the reference.
 *
 * Rules that hold for every function of a plugin:
 *   - It runs on a thread of Axis's choosing, possibly on two at once.
 *   - What it is given is valid until it returns, and not to be freed.
 *   - It has a deadline.  One that passes it, or faults, is disabled.
 *   - A thread it starts itself is not guarded: a fault there ends Axis.
 *   - Nothing of it may run on Axis's main loop: not g_idle_add(),
 *     g_timeout_add() or g_child_watch_add(), which always use it.  GIO's
 *     asynchronous calls attach to a context of the call's thread that
 *     nobody runs, so they never finish: use the synchronous ones, or
 *     host->http().
 */

#ifndef AXIS_PLUGIN_H
#define AXIS_PLUGIN_H

#include <string.h>

#include <glib.h>
#include <gmodule.h>

G_BEGIN_DECLS

/* Raised whenever anything below changes other than by appending.  A
 * structure that either side may grow starts with its size: a field is read
 * only when the size covers it, and one that is not there counts as zero.
 * AXIS_PLUGIN_INIT() zeroes a structure and sets its size; a plugin that
 * calls a function of the host table added later checks host->size first
 * (AXIS_PLUGIN_HOST_HAS()). */
#define AXIS_PLUGIN_ABI 1

#define AXIS_PLUGIN_INIT(s) (memset(&(s), 0, sizeof(s)), (s).size = (guint)sizeof(s))
#define AXIS_PLUGIN_HOST_HAS(host, member) \
	((host)->size >= G_STRUCT_OFFSET(AxisPluginHost, member) + sizeof((host)->member) && (host)->member != NULL)

typedef struct _AxisPluginHost AxisPluginHost;
typedef struct _AxisPluginAnswer AxisPluginAnswer;

typedef struct
{
	const gchar *name;
	const gchar *value;
} AxisPluginField;

/* An event, a decision that is asked for, or a provider's operation. */
typedef struct
{
	guint                  size;
	const gchar           *name;    /* "download.finished" */
	const gchar           *id;      /* the same at each delivery of one event */
	gint64                 time;    /* Unix time */
	/* 1 the first time, and again after Deliver again; a call that a stop
	 * cut short is made again with the same number */
	guint                  attempt;
	gboolean               test;    /* made up, from the Test button */
	guint                  n_fields;
	const AxisPluginField *fields;
} AxisPluginCall;

typedef enum
{
	AXIS_PLUGIN_ABSTAIN, /* no opinion; the same as allow */
	AXIS_PLUGIN_ALLOW,
	AXIS_PLUGIN_DENY,
	AXIS_PLUGIN_DELAY,
	AXIS_PLUGIN_CANNOT_SAY, /* as if it were not there: what it guards is held */
	/* request.decide only: approve, where an administrator lets plugins
	 * approve.  ALLOW is no opinion there, as everywhere. */
	AXIS_PLUGIN_APPROVE
} AxisPluginVerdict;

typedef enum
{
	AXIS_PLUGIN_SETTING_TEXT,
	AXIS_PLUGIN_SETTING_LINES,   /* a text of several lines */
	AXIS_PLUGIN_SETTING_SECRET,  /* never shown again */
	AXIS_PLUGIN_SETTING_BOOLEAN, /* "true" or "false" */
	AXIS_PLUGIN_SETTING_INTEGER, /* minimum to maximum */
	AXIS_PLUGIN_SETTING_CHOICE,  /* one of choices, separated by '|' */
	AXIS_PLUGIN_SETTING_EVENTS,  /* event names, one a line, picked from a list */
	AXIS_PLUGIN_SETTING_SCRIPT,  /* a file of the scripts folder */
	/* Decision hooks, one a line ("*": all it declares).  A plugin with
	 * settings of this kind is asked at, and held for when it cannot answer,
	 * the hooks they name and no other of those it declares. */
	AXIS_PLUGIN_SETTING_HOOKS
} AxisPluginSettingType;

typedef struct
{
	const gchar           *key;
	AxisPluginSettingType  type;
	const gchar           *label;
	const gchar           *help;
	const gchar           *default_value;
	gint64                 minimum;
	gint64                 maximum;
	const gchar           *choices;
} AxisPluginSetting;

/* A kind of indexer, download client or details provider.  Its operations
 * reach the plugin's provide(): see docs/PLUGIN-API.md. */
typedef struct
{
	const gchar *type; /* "indexer", "download-client", "metadata" */
	const gchar *name; /* [a-z][a-z0-9]{1,15} */
	const gchar *label;
	const gchar *protocol; /* "usenet" or "torrent"; not for metadata */
	const gchar *address_help;
	const gchar *secret_label;
} AxisPluginProvider;

typedef struct
{
	guint        size;            /* AXIS_PLUGIN_INIT() */
	const gchar *script;          /* a name in the scripts folder */
	const gchar *const *arguments; /* NULL-terminated, or NULL */
	guint        timeout_s;       /* 1 to 3600 */
	const AxisPluginCall *call;   /* its fields become the environment */
	/* Where it may write besides its own home: absolute folders,
	 * NULL-terminated, or NULL.  Ignored when it is unconfined. */
	const gchar *const *folders;
	/* Run without the sandbox: an administrator's choice, which the plugin
	 * must show where it is made.  See docs/25-run-scripts-on-events.md. */
	gboolean     unconfined;
} AxisPluginScript;

typedef struct
{
	guint    size;        /* AXIS_PLUGIN_INIT() */
	gint     exit_status; /* -1: it did not exit by itself */
	gchar   *output;      /* stdout and then stderr, capped; g_free() it */
	gchar   *first_line;  /* of stdout; g_free() it */
	gchar   *problem;     /* NULL, or why it did not run to its end; g_free() it */
} AxisPluginScriptResult;

typedef struct
{
	guint        size;        /* AXIS_PLUGIN_INIT() */
	const gchar *method;      /* "GET", "POST" or "PUT"; PUT came after the first version (an older Axis answers 0 and a reason) */
	const gchar *url;
	const gchar *content_type;
	const gchar *body;        /* NULL for none */
	const gchar *auth_header; /* with auth_value: one header, kept out of every log */
	const gchar *auth_value;
	guint        timeout_s;
} AxisPluginRequest;

struct _AxisPluginHost
{
	guint size;
	guint abi;

	void         (*log)             (const AxisPluginHost *host, GLogLevelFlags level, const gchar *text);
	/* A call's field, "" when it has none of that name. */
	const gchar *(*field)           (const AxisPluginHost *host, const AxisPluginCall *call, const gchar *name);
	/* A call as JSON; g_free() it. */
	gchar       *(*call_json)       (const AxisPluginHost *host, const AxisPluginCall *call);
	/* A setting as text, its default when not set; g_free() it. */
	gchar       *(*setting)         (const AxisPluginHost *host, const gchar *key);
	gboolean     (*setting_boolean) (const AxisPluginHost *host, const gchar *key);
	gint64       (*setting_integer) (const AxisPluginHost *host, const gchar *key);
	/* The plugin's own store; g_free() what data_get() returns. */
	gchar       *(*data_get)        (const AxisPluginHost *host, const gchar *key);
	gboolean     (*data_set)        (const AxisPluginHost *host, const gchar *key, const gchar *value);
	/* HTTP through Axis: its outbound binding holds.  The status, or 0 with
	 * *problem set (g_free() it).  *reply may be NULL. */
	guint        (*http)            (const AxisPluginHost *host, const AxisPluginRequest *request, gchar **reply,
	                                 gchar **problem);
	gboolean     (*run_script)      (const AxisPluginHost *host, const AxisPluginScript *script,
	                                 AxisPluginScriptResult *result);
	/* Asks for work, which is done later: "scan" of a library (its name), "search"
	 * of a movie or series ("movie:ITEM_ID"). */
	gboolean     (*request)         (const AxisPluginHost *host, const gchar *what, const gchar *subject);
	/* Reads: "title", "download", "conversion" or "file" by id.  JSON, or NULL; g_free() it. */
	gchar       *(*query)           (const AxisPluginHost *host, const gchar *what, gint64 id);

	/* What a decision or an operation is answered with. */
	void         (*answer_reason)   (AxisPluginAnswer *answer, const gchar *text);
	void         (*answer_set)      (AxisPluginAnswer *answer, const gchar *field, const gchar *value);
	/* The next row of a list; answer_set() then sets its fields. */
	void         (*answer_row)      (AxisPluginAnswer *answer);
	void         (*answer_delay)    (AxisPluginAnswer *answer, guint seconds);
	/* For page.block: "text", "fact" (a, b), "link" (a: words, b: a path of Axis). */
	void         (*answer_block)    (AxisPluginAnswer *answer, const gchar *kind, const gchar *a, const gchar *b);

	/* Added after the first version: check with AXIS_PLUGIN_HOST_HAS(). */

	/* Why activate() or event() returns %FALSE, copied: the way to give a
	 * reason that is made at run time.  (The reason argument of those also
	 * works for a text that lives until the function returns, a literal
	 * above all: Axis copies it and never frees it, so that one from
	 * g_strdup() is lost.) */
	void         (*reason)          (const AxisPluginHost *host, const gchar *text);
};

typedef struct
{
	guint                     abi;
	guint                     size;
	const gchar              *id;       /* [a-z][a-z0-9-]{0,39} */
	const gchar              *name;
	const gchar              *version;
	const gchar              *licence;  /* an SPDX expression */
	const gchar              *description;
	const AxisPluginSetting  *settings; /* ends with a NULL key */
	const gchar *const       *events;   /* NULL-terminated; "*" is all but download.progress */
	const gchar *const       *hooks;
	const gchar *const       *depends;
	const gchar *const       *conflicts;
	gint                      priority; /* lower is asked first; 0 by default */
	/* %FALSE, with a reason to show, when it cannot run as configured.  Also
	 * called after its settings changed, with deactivate() before it. */
	gboolean                (*activate)  (const AxisPluginHost *host, gchar **reason);
	void                    (*deactivate)(const AxisPluginHost *host);
	/* %FALSE: not handled, try again later. */
	gboolean                (*event)     (const AxisPluginHost *host, const AxisPluginCall *call, gchar **reason);
	AxisPluginVerdict       (*decide)    (const AxisPluginHost *host, const AxisPluginCall *call,
	                                      AxisPluginAnswer *answer);
	const AxisPluginProvider *providers; /* ends with a NULL type */
	gboolean                (*provide)   (const AxisPluginHost *host, const AxisPluginCall *call,
	                                      AxisPluginAnswer *answer);
	guint                     event_timeout_s;  /* 0: 30; at most 3700 */
	guint                     decide_timeout_s; /* 0: 2; at most 30: Axis waits for it */
	guint                     parallel;         /* events at once, of different things; 0: 1; at most 8 */

	/* Added after the first version: a plugin built against the first header
	 * has none, and an Axis of the first version calls none. */

	/* Called about every 30 seconds while it is active, for what a plugin does
	 * at intervals, such as sending what it held back: call->name is "tick",
	 * call->time the time now, and there are no fields.  One at a time, with
	 * the deadline of an event.  %FALSE, with a reason: it could not now,
	 * which is logged; the next comes all the same. */
	gboolean                (*tick)      (const AxisPluginHost *host, const AxisPluginCall *call, gchar **reason);
} AxisPluginInfo;

/* AXIS_PLUGIN_DEFINE({ AXIS_PLUGIN_HEAD, "my-plugin", ... }).  A plugin built
 * against a later header, with a longer description, is loaded as long as the
 * interface is the same; what Axis does not know of it is not read. */
#define AXIS_PLUGIN_HEAD AXIS_PLUGIN_ABI, sizeof(AxisPluginInfo)
#define AXIS_PLUGIN_DEFINE(...) \
	G_MODULE_EXPORT const AxisPluginInfo axis_plugin = __VA_ARGS__

G_END_DECLS

#endif /* AXIS_PLUGIN_H */
