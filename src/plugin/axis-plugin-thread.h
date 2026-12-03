/*
 * axis-plugin-thread.h - the threads that plugins' code runs on
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A plugin's code runs on these threads and on no other.  They hold no lock
 * and no database connection of Axis when they enter it.  The caller waits
 * with a deadline: a call that passes it is abandoned (its thread goes on,
 * what it returns is thrown away) and never interrupted, because a signal
 * would land on any instruction.  A thread that faulted is never used again,
 * and never ends: ending would run the plugin's thread-local destructors.
 */

#ifndef AXIS_PLUGIN_THREAD_H
#define AXIS_PLUGIN_THREAD_H

#include <glib.h>

#include "plugin/axis-fault-guard.h"

G_BEGIN_DECLS

/* Faulted and abandoned threads the process may have before every further
 * call is refused. */
#define AXIS_PLUGIN_MAX_LOST 32
/* Of them, what one plugin's calls may hold: past it that plugin's calls are
 * refused, and the others' are not. */
#define AXIS_PLUGIN_MAX_LOST_EACH 12

/* How long the probe of the C library's locks may take after a fault. */
#define AXIS_PLUGIN_PROBE_MS 5000

typedef enum
{
	AXIS_PLUGIN_CALL_OK,
	AXIS_PLUGIN_CALL_FAULT,    /* see the AxisFault */
	AXIS_PLUGIN_CALL_TIMEOUT,  /* abandoned, still running */
	AXIS_PLUGIN_CALL_HANDLERS, /* returned, having replaced signal handlers (put back) */
	AXIS_PLUGIN_CALL_REFUSED,  /* not run: too many lost threads, or no guard */
	/* abandoned, still running, while one request to the database had lasted
	 * AXIS_PLUGIN_DATABASE_STALL_S or longer: the database's doing */
	AXIS_PLUGIN_CALL_STALLED
} AxisPluginCallStatus;

/* A request to the database that has lasted this long when its call's time is
 * up is a database that stalls, not a plugin that loops (whose requests are
 * each short). */
#define AXIS_PLUGIN_DATABASE_STALL_S 2

/**
 * axis_plugin_thread_call:
 * @id: the plugin, for the journal
 * @func: what to run
 * @data: (transfer full): for @func.  The call owns it: when the call is
 *   abandoned, the caller must not touch it again
 * @free_data: (nullable): frees @data
 * @code: (nullable): the plugin's code, see axis_fault_guard_set_code()
 * @code_length: its length
 * @timeout_ms: how long to wait
 * @keep: (out) (optional) (transfer full) (nullable): set to @data when @func
 *   returned in time, and then the caller's to free; %NULL otherwise
 * @fault: (out caller-allocates) (optional): what ended it
 *
 * Runs @func on a plugin thread and waits for it.  Never call it with a lock
 * or a database connection held.  A fault frees @data with @free_data in the
 * caller's thread, so @free_data must be Axis's own function and @data must
 * be valid to free however far @func came.
 *
 * Returns: how it ended
 */
AxisPluginCallStatus
axis_plugin_thread_call(
	const gchar        *id,
	AxisFaultGuardFunc  func,
	gpointer            data,
	GDestroyNotify      free_data,
	gconstpointer       code,
	gsize               code_length,
	guint               timeout_ms,
	gpointer           *keep,
	AxisFault          *fault
);

/**
 * AxisPluginCallWatch:
 * @inside: (atomic) how many of the call's requests to the database are
 *   under way now; set by the host functions it calls (see
 *   axis_plugin_call_watch_enter())
 * @abandoned: (atomic) the caller gave up waiting for it: what it asks of
 *   Axis from then on is refused
 *
 * Shared by the caller, the call and its host functions; reference counted
 * (g_atomic_rc_box).
 */
typedef struct
{
	gint inside;
	gint abandoned;
	gint since_s; /* (atomic) when the outermost request under way began, monotonic seconds */
} AxisPluginCallWatch;

AxisPluginCallWatch *
axis_plugin_call_watch_new(void);

AxisPluginCallWatch *
axis_plugin_call_watch_ref(AxisPluginCallWatch *watch);

void
axis_plugin_call_watch_unref(AxisPluginCallWatch *watch);

/* A request to the database begins, or ends. */
void
axis_plugin_call_watch_enter(AxisPluginCallWatch *watch);

void
axis_plugin_call_watch_leave(AxisPluginCallWatch *watch);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisPluginCallWatch, axis_plugin_call_watch_unref)

/**
 * axis_plugin_thread_call_watched:
 * @watch: (nullable): the call's watch
 * @database_ms: how much longer than @timeout_ms it may take in all, as long
 *   as it is inside a request to the database each time its time is up: a
 *   database that is slow is not the plugin's doing, up to that much
 *
 * As axis_plugin_thread_call(); past @timeout_ms and @database_ms, or past
 * @timeout_ms while it is not in the database, it is abandoned, and
 * @watch's abandoned is set.
 */
AxisPluginCallStatus
axis_plugin_thread_call_watched(
	const gchar          *id,
	AxisFaultGuardFunc    func,
	gpointer              data,
	GDestroyNotify        free_data,
	gconstpointer         code,
	gsize                 code_length,
	guint                 timeout_ms,
	AxisPluginCallWatch  *watch,
	guint                 database_ms,
	gpointer             *keep,
	AxisFault            *fault
);

/**
 * axis_plugin_thread_is_current:
 *
 * Returns: whether the calling thread is a plugin thread
 */
gboolean
axis_plugin_thread_is_current(void);

/**
 * axis_plugin_thread_get_lost:
 * @running: (out) (optional): those abandoned and still running
 *
 * Returns: the threads lost: faulted, or abandoned and still running
 */
guint
axis_plugin_thread_get_lost(guint *running);

/**
 * axis_plugin_thread_signals_changing:
 *
 * Axis is about to change its own handlers of SIGINT, SIGTERM, SIGHUP,
 * SIGPIPE or SIGCHLD (a g_unix_signal_add() or the removal of its source,
 * one that removes itself when it fires included).  Until the matching
 * axis_plugin_thread_signals_changed(), a call that ends finds a change that
 * may be Axis's: it is neither blamed for it nor is anything put back.
 * Pairs nest.
 */
void
axis_plugin_thread_signals_changing(void);

/**
 * axis_plugin_thread_signals_changed:
 *
 * Axis's change is made: the handlers as they are now are Axis's own, the
 * ones put back after a call that changes them.
 */
void
axis_plugin_thread_signals_changed(void);

/**
 * axis_plugin_thread_end_process:
 * @id: the plugin to blame
 *
 * A plugin's code left the C library in a state no thread can go on with.
 */
void
axis_plugin_thread_end_process(const gchar *id);

/* How many may be lost. */
guint
axis_plugin_thread_get_max_lost(void);

/* The threads lost to one plugin's calls (faulted, or abandoned and still
 * running).  Past AXIS_PLUGIN_MAX_LOST_EACH, that plugin's calls are refused
 * and the others' are not. */
guint
axis_plugin_thread_get_lost_of(const gchar *id);

guint
axis_plugin_thread_get_max_lost_each(void);

/* For tests: another limit than AXIS_PLUGIN_MAX_LOST_EACH. */
void
axis_plugin_thread_set_max_lost_each(guint max);

/* For tests: another limit than AXIS_PLUGIN_MAX_LOST. */
void
axis_plugin_thread_set_max_lost(guint max);

/* For tests: the probe, and what is done when it does not return. */
void
axis_plugin_thread_set_hooks(
	void (*probe)(void),
	guint  probe_ms,
	void (*die)(void)
);

G_END_DECLS

#endif /* AXIS_PLUGIN_THREAD_H */
