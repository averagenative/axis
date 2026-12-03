/*
 * axis-plugin-thread.c - the threads that plugins' code runs on
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything the caller needs to wait for a faulted thread was made before
 * the call: until the probe has returned, nothing here allocates, since an
 * arena may be locked for ever.
 */

#include "plugin/axis-plugin-thread.h"
#include "plugin/axis-plugin-journal.h"

#include <fenv.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

typedef enum
{
	CALL_WAITING,
	CALL_RUNNING,
	CALL_FAULTED,  /* the probe runs */
	CALL_ENDED
} CallState;

typedef struct _Call Call;
struct _Call
{
	gint                slot;   /* atomic: its journal slot while it runs, else -1 */
	gint                refs;
	GMutex              lock;
	GCond               changed;
	CallState           state;
	gboolean            abandoned;
	gboolean            returned;
	AxisFaultGuardFunc  func;
	gpointer            data;
	GDestroyNotify      free_data;
	gconstpointer       code;
	gsize               code_length;
	AxisFault           fault;
	guint               handlers;
	gboolean            crowded; /* (pool_lock) another plugin's call ran beside it, given up or not */
	gchar               id[AXIS_PLUGIN_JOURNAL_ID];
	Call               *next;   /* of in_flight */
};

/* One thread.  Those that are idle wait on their own condition. */
typedef struct _Worker Worker;
struct _Worker
{
	GCond   wake;
	Call   *call;
	Worker *next;
};

static GMutex pool_lock;
static Worker *idle;
static guint lost_faulted;
static guint lost_running;
static guint max_lost = AXIS_PLUGIN_MAX_LOST;
static guint max_lost_each = AXIS_PLUGIN_MAX_LOST_EACH;
/* (pool_lock) Each plugin's share of them: one plugin does not use up what
 * all have.  id -> count. */
static GHashTable *lost_by;

/* (pool_lock) */
static void
count_lost(
	const gchar *id,
	gint         by
){
	guint now;

	if (lost_by == NULL)
		lost_by = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	now = GPOINTER_TO_UINT(g_hash_table_lookup(lost_by, id));
	now = by < 0 && now == 0 ? 0 : (guint)((gint)now + by);
	g_hash_table_replace(lost_by, g_strdup(id), GUINT_TO_POINTER(now));
}

/* (pool_lock) */
static guint
lost_of(const gchar *id)
{
	return lost_by != NULL ? GPOINTER_TO_UINT(g_hash_table_lookup(lost_by, id)) : 0;
}
static void (*probe_func)(void) = axis_fault_guard_probe;
static guint probe_ms = AXIS_PLUGIN_PROBE_MS;
static void (*die_func)(void);
static __thread gboolean is_plugin_thread;
static Call *in_flight;     /* (pool_lock) calls that run */
static guint handlers_lost; /* times the handlers were found replaced */

/* Of these, any change a call makes is put back (Axis changes them only
 * between axis_plugin_thread_signals_changing() and _changed()), but a
 * handler set for SIGCHLD where there was none: GLib sets one itself, the
 * first time it watches a child. */
static const gint kept_signals[] = { SIGCHLD, SIGTERM, SIGINT, SIGHUP, SIGPIPE };
/* (pool_lock) Axis's own, what is put back: as they were before the first
 * call, and as Axis left them after each change of its own (_changed()).
 * Never what is found after a call began, which may be a call's doing, given
 * up or not. */
static struct sigaction axis_kept[G_N_ELEMENTS(kept_signals)];
static gboolean axis_kept_taken;
/* (pool_lock) Axis's own changes under way (signals_changing()): meanwhile
 * whatever a call finds is not its doing, and nothing is put back. */
static gint axis_changing;

static gboolean
same_action(
	const struct sigaction *a,
	const struct sigaction *b
){
	if (((a->sa_flags ^ b->sa_flags) & SA_SIGINFO) != 0)
		return FALSE;
	return (a->sa_flags & SA_SIGINFO) != 0 ? a->sa_sigaction == b->sa_sigaction : a->sa_handler == b->sa_handler;
}

static gboolean
has_handler(const struct sigaction *a)
{
	return (a->sa_flags & SA_SIGINFO) != 0 || (a->sa_handler != SIG_DFL && a->sa_handler != SIG_IGN);
}

/* (pool_lock) Axis's own handler of another of them: GLib's, which is one
 * function for every signal it watches, SIGCHLD too. */
static gboolean
axis_handler(const struct sigaction *a)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(kept_signals); i++) {
		if (kept_signals[i] != SIGCHLD && has_handler(&axis_kept[i]) && same_action(a, &axis_kept[i]))
			return TRUE;
	}
	return FALSE;
}
static const gint fatal_signals[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP, SIGSYS };

/* The thread that probes: made before the first call, for after a fault
 * nothing may be made. */
static GMutex probe_lock;
static GCond probe_changed;
static guint probe_asked;
static guint probe_done;
static guint probe_waiting;
static gsize probe_once;

static gpointer
probe_main(gpointer data)
{
	for (;;) {
		void (*probe)(void);
		guint n;

		g_mutex_lock(&probe_lock);
		while (probe_done == probe_asked)
			g_cond_wait(&probe_changed, &probe_lock);
		n = probe_asked;
		probe = probe_func;
		g_mutex_unlock(&probe_lock);
		probe();
		g_mutex_lock(&probe_lock);
		probe_done = n;
		g_cond_broadcast(&probe_changed);
		g_mutex_unlock(&probe_lock);
	}
	return NULL;
}

/* Asks for a probe and waits for one that began after it was asked for.  The
 * thread that faulted waits itself: of a call that was abandoned, nobody else
 * does. */
static void
probe_wait(const gchar *id)
{
	gint64 until;
	guint n;

	g_mutex_lock(&probe_lock);
	until = g_get_monotonic_time() + (gint64)probe_ms * 1000;
	/* Two faults at once: either's hold counts. */
	probe_waiting++;
	axis_fault_guard_probe_set_parked(probe_waiting == 1 ? (gpointer)pthread_self() : NULL);
	n = ++probe_asked;
	g_cond_broadcast(&probe_changed);
	while ((gint)(probe_done - n) < 0) {
		if (g_cond_wait_until(&probe_changed, &probe_lock, until) || (gint)(probe_done - n) >= 0)
			continue;
		axis_plugin_thread_end_process(id);
		/* (Only a test's gets here.) */
		until = G_MAXINT64;
	}
	probe_waiting--;
	g_mutex_unlock(&probe_lock);
}

static void
call_unref(Call *call)
{
	if (!g_atomic_int_dec_and_test(&call->refs))
		return;
	if (call->data != NULL && call->free_data != NULL)
		call->free_data(call->data);
	g_mutex_clear(&call->lock);
	g_cond_clear(&call->changed);
	g_free(call);
}

/* A lock of the C library is held for ever.  No allocation, no exit
 * handlers; the journal is memory that outlives the process. */
static void
die(void)
{
	static const char text[] = "axis: after a plugin's fault, a lock of the C library could not be proved free in time "
		"(the plugin's fault may have left it held); the process ends\n";
	struct sigaction dfl;

	if (die_func != NULL) {
		die_func();
		return;
	}
	if (write(STDERR_FILENO, text, sizeof(text) - 1) < 0)
		(void)0;
	memset(&dfl, 0, sizeof(dfl));
	dfl.sa_handler = SIG_DFL;
	sigemptyset(&dfl.sa_mask);
	(void)sigaction(SIGABRT, &dfl, NULL);
	(void)raise(SIGABRT);
	_exit(128 + SIGABRT);
}

void
axis_plugin_thread_end_process(const gchar *id)
{
	axis_plugin_journal_mark(id);
	die();
}

static void
set_state(
	Call      *call,
	CallState  state
){
	g_mutex_lock(&call->lock);
	call->state = state;
	g_cond_broadcast(&call->changed);
	g_mutex_unlock(&call->lock);
}

/* (A worker's own; never freed, as the worker.) */
static __thread GMainContext *own_context;

/* Runs @call; %FALSE when this thread must not be used again. */
static gboolean
run_call(Call *call)
{
	gint slot = axis_plugin_journal_enter(call->id);

	g_atomic_int_set(&call->slot, slot);
	gboolean ok;
	gboolean was_abandoned;
	gboolean alone;
	Call **at;
	Call *other;
	sigset_t before;
	sigset_t after;
	struct sigaction now;
	fenv_t floats;
	gint cancel;
	gint i;

	/* What an earlier call did to the handlers is not this one's doing. */
	g_mutex_lock(&pool_lock);
	if (axis_fault_guard_restore() > 0)
		handlers_lost++;
	/* Before the first call they are all Axis's.  (Axis in a change of its
	 * own: _changed() takes them.) */
	if (!axis_kept_taken && axis_changing == 0) {
		for (i = 0; i < (gint)G_N_ELEMENTS(kept_signals); i++)
			(void)sigaction(kept_signals[i], NULL, &axis_kept[i]);
		axis_kept_taken = TRUE;
	}
	/* Whose doing a change is, is known only of a call that no other
	 * plugin's call ran beside at any time: one given up runs on. */
	for (other = in_flight; other != NULL; other = other->next) {
		if (strcmp(other->id, call->id) != 0) {
			other->crowded = TRUE;
			call->crowded = TRUE;
		}
	}
	call->next = in_flight;
	in_flight = call;
	g_mutex_unlock(&pool_lock);
	(void)pthread_sigmask(SIG_SETMASK, NULL, &before);
	(void)fegetenv(&floats);
	axis_fault_guard_set_code(call->code, call->code_length);
	axis_fault_guard_set_note(axis_plugin_journal_note(slot));
	/* GIO's asynchronous calls attach to the thread's default context:
	 * one of the thread's own, which nobody runs, so that a plugin's never
	 * reaches Axis's main loop, unguarded and with no deadline.  (g_idle_add()
	 * and g_timeout_add() always take the global one: docs/PLUGIN-API.md
	 * forbids them.) */
	if (own_context == NULL)
		own_context = g_main_context_new();
	g_main_context_push_thread_default(own_context);
	ok = axis_fault_guard_call(call->func, call->data, &call->fault);
	g_main_context_pop_thread_default(own_context);
	axis_fault_guard_set_note(NULL);
	axis_fault_guard_set_code(NULL, 0);
	if (!ok) {
		set_state(call, CALL_FAULTED);
		probe_wait(call->id);
	}
	/* The next call of this thread may be another plugin's: what this one
	 * did to the thread must not be its end. */
	(void)pthread_sigmask(SIG_SETMASK, &before, &after);
	(void)fesetenv(&floats);
	(void)pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &cancel);
	for (i = 0; ok && i < (gint)G_N_ELEMENTS(fatal_signals); i++) {
		if (sigismember(&after, fatal_signals[i]) != sigismember(&before, fatal_signals[i]))
			call->handlers++;
	}
	g_mutex_lock(&pool_lock);
	for (at = &in_flight; *at != call; at = &(*at)->next)
		;
	*at = call->next;
	alone = !call->crowded;
	/* Changed, Axis could not be stopped in order, would end on a closed
	 * pipe, or would learn of no child's end: Axis's are put back.  Whose
	 * doing it was is known only of a call that ran alone. */
	for (i = 0; axis_changing == 0 && i < (gint)G_N_ELEMENTS(kept_signals); i++) {
		if (sigaction(kept_signals[i], NULL, &now) != 0 || same_action(&now, &axis_kept[i]))
			continue;
		/* (Ignored where Axis had the default: GLib ignores SIGPIPE when the
		 * first socket is made.  Ignored, it does Axis no harm, whoever did
		 * it: it is Axis's from then on, and the default is what a call is
		 * blamed for.) */
		if (kept_signals[i] == SIGPIPE && (axis_kept[i].sa_flags & SA_SIGINFO) == 0 &&
		    axis_kept[i].sa_handler == SIG_DFL && (now.sa_flags & SA_SIGINFO) == 0 && now.sa_handler == SIG_IGN) {
			axis_kept[i] = now;
			continue;
		}
		/* (A handler where there was none: GLib's own, likely, which is
		 * Axis's from then on when it is the one GLib set for a signal
		 * Axis watches.  Another is left, and never taken as Axis's.) */
		if (kept_signals[i] == SIGCHLD && !has_handler(&axis_kept[i]) && has_handler(&now)) {
			if (axis_handler(&now))
				axis_kept[i] = now;
			continue;
		}
		(void)sigaction(kept_signals[i], &axis_kept[i], NULL);
		if (ok && alone)
			call->handlers++;
		else if (ok)
			handlers_lost++;
	}
	/* Which of several plugins replaced them is not known: they are put
	 * back, and nobody is blamed.  (One that hangs was taken out of service
	 * long ago, and is not looked for here.) */
	if (axis_fault_guard_restore() > 0) {
		handlers_lost++;
		if (alone)
			call->handlers++;
	}
	g_atomic_int_set(&call->slot, -1);
	axis_plugin_journal_leave(slot);
	g_mutex_lock(&call->lock);
	call->returned = ok;
	call->state = CALL_ENDED;
	was_abandoned = call->abandoned;
	if (was_abandoned) {
		lost_running--;
		count_lost(call->id, -1);
	}
	if (!ok) {
		lost_faulted++;
		count_lost(call->id, 1);
	}
	g_cond_broadcast(&call->changed);
	g_mutex_unlock(&call->lock);
	g_mutex_unlock(&pool_lock);
	return ok;
}

static gpointer
worker_main(gpointer data)
{
	Worker *self = data;

	is_plugin_thread = TRUE;
	for (;;) {
		Call *call;
		gboolean ok;

		g_mutex_lock(&pool_lock);
		while (self->call == NULL)
			g_cond_wait(&self->wake, &pool_lock);
		call = self->call;
		g_mutex_unlock(&pool_lock);

		ok = run_call(call);
		g_mutex_lock(&pool_lock);
		self->call = NULL;
		if (ok) {
			self->next = idle;
			idle = self;
		}
		g_mutex_unlock(&pool_lock);
		call_unref(call);
		/* Parked: see the header. */
		while (!ok)
			pause();
	}
	return NULL;
}

static gboolean
give(Call *call)
{
	Worker *worker;
	GThread *thread;

	g_mutex_lock(&pool_lock);
	if (lost_faulted + lost_running >= max_lost || lost_of(call->id) >= max_lost_each) {
		g_mutex_unlock(&pool_lock);
		return FALSE;
	}
	g_atomic_int_inc(&call->refs);
	worker = idle;
	if (worker != NULL) {
		idle = worker->next;
		worker->next = NULL;
		worker->call = call;
		g_cond_signal(&worker->wake);
		g_mutex_unlock(&pool_lock);
		return TRUE;
	}
	g_mutex_unlock(&pool_lock);
	worker = g_new0(Worker, 1);
	g_cond_init(&worker->wake);
	worker->call = call;
	thread = g_thread_try_new("axis-plugin", worker_main, worker, NULL);
	if (thread == NULL) {
		g_cond_clear(&worker->wake);
		g_free(worker);
		call_unref(call);
		return FALSE;
	}
	g_thread_unref(thread);
	return TRUE;
}

AxisPluginCallWatch *
axis_plugin_call_watch_new(void)
{
	return g_atomic_rc_box_new0(AxisPluginCallWatch);
}

void
axis_plugin_thread_signals_changing(void)
{
	g_mutex_lock(&pool_lock);
	axis_changing++;
	g_mutex_unlock(&pool_lock);
}

void
axis_plugin_thread_signals_changed(void)
{
	gint i;

	g_mutex_lock(&pool_lock);
	if (axis_changing > 0)
		axis_changing--;
	for (i = 0; axis_changing == 0 && i < (gint)G_N_ELEMENTS(kept_signals); i++)
		(void)sigaction(kept_signals[i], NULL, &axis_kept[i]);
	axis_kept_taken = axis_kept_taken || axis_changing == 0;
	g_mutex_unlock(&pool_lock);
}

void
axis_plugin_call_watch_enter(AxisPluginCallWatch *watch)
{
	gint now = (gint)(g_get_monotonic_time() / G_USEC_PER_SEC);

	if (watch == NULL)
		return;
	/* (Set before it counts: the caller reads the count first.) */
	if (g_atomic_int_get(&watch->inside) == 0)
		g_atomic_int_set(&watch->since_s, now);
	g_atomic_int_inc(&watch->inside);
}

void
axis_plugin_call_watch_leave(AxisPluginCallWatch *watch)
{
	if (watch != NULL)
		(void)g_atomic_int_add(&watch->inside, -1);
}

AxisPluginCallWatch *
axis_plugin_call_watch_ref(AxisPluginCallWatch *watch)
{
	return g_atomic_rc_box_acquire(watch);
}

void
axis_plugin_call_watch_unref(AxisPluginCallWatch *watch)
{
	if (watch != NULL)
		g_atomic_rc_box_release(watch);
}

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
){
	return axis_plugin_thread_call_watched(id, func, data, free_data, code, code_length, timeout_ms, NULL, 0, keep,
		fault);
}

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
){
	AxisPluginCallStatus status = AXIS_PLUGIN_CALL_OK;
	gint64 until = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
	gint64 last = until + (gint64)database_ms * 1000;
	Call *call = g_new0(Call, 1);

	if (keep != NULL)
		*keep = NULL;
	if (fault != NULL)
		memset(fault, 0, sizeof(*fault));
	call->refs = 1;
	call->slot = -1;
	call->func = func;
	call->data = data;
	call->free_data = free_data;
	call->code = code;
	call->code_length = code_length;
	g_strlcpy(call->id, id, sizeof(call->id));
	g_mutex_init(&call->lock);
	g_cond_init(&call->changed);

	if (g_once_init_enter(&probe_once)) {
		g_thread_unref(g_thread_new("axis-plugin-probe", probe_main, NULL));
		g_once_init_leave(&probe_once, 1);
	}
	/* A plugin that calls back into a plugin would wait on itself. */
	if (is_plugin_thread || !axis_fault_guard_init() || !give(call)) {
		call_unref(call);
		return AXIS_PLUGIN_CALL_REFUSED;
	}

	g_mutex_lock(&pool_lock);
	g_mutex_lock(&call->lock);
	g_mutex_unlock(&pool_lock);
	while (call->state != CALL_ENDED && call->state != CALL_FAULTED) {
		if (g_cond_wait_until(&call->changed, &call->lock, until))
			continue;
		if (call->state == CALL_ENDED || call->state == CALL_FAULTED)
			break;
		/* In the database when its time is up: it waits for that, a little
		 * at a time, up to the call's own allowance and no further. */
		if (watch != NULL && g_atomic_int_get(&watch->inside) > 0 && until < last) {
			until = MIN(until + 250 * 1000, last);
			continue;
		}
		/* Lock order: the pool's, then the call's. */
		g_mutex_unlock(&call->lock);
		g_mutex_lock(&pool_lock);
		g_mutex_lock(&call->lock);
		if (call->state != CALL_ENDED && call->state != CALL_FAULTED) {
			gint now = (gint)(g_get_monotonic_time() / G_USEC_PER_SEC);

			call->abandoned = TRUE;
			status = AXIS_PLUGIN_CALL_TIMEOUT;
			if (watch != NULL) {
				g_atomic_int_set(&watch->abandoned, 1);
				if (g_atomic_int_get(&watch->inside) > 0 &&
				    now - g_atomic_int_get(&watch->since_s) >= AXIS_PLUGIN_DATABASE_STALL_S)
					status = AXIS_PLUGIN_CALL_STALLED;
			}
			axis_plugin_journal_abandon(g_atomic_int_get(&call->slot));
			lost_running++;
			count_lost(call->id, 1);
		}
		g_mutex_unlock(&pool_lock);
		break;
	}
	if (status == AXIS_PLUGIN_CALL_OK) {
		/* The thread that faulted watches the probe. */
		while (call->state != CALL_ENDED)
			g_cond_wait(&call->changed, &call->lock);
		if (fault != NULL)
			*fault = call->fault;
		if (!call->returned)
			status = AXIS_PLUGIN_CALL_FAULT;
		else if (call->handlers > 0)
			status = AXIS_PLUGIN_CALL_HANDLERS;
		if (call->returned && keep != NULL) {
			*keep = call->data;
			call->data = NULL;
		}
	}
	g_mutex_unlock(&call->lock);
	call_unref(call);
	return status;
}

gboolean
axis_plugin_thread_is_current(void)
{
	return is_plugin_thread;
}

guint
axis_plugin_thread_get_lost(guint *running)
{
	guint lost;

	g_mutex_lock(&pool_lock);
	lost = lost_faulted + lost_running;
	if (running != NULL)
		*running = lost_running;
	g_mutex_unlock(&pool_lock);
	return lost;
}

guint
axis_plugin_thread_get_lost_of(const gchar *id)
{
	guint lost;

	g_mutex_lock(&pool_lock);
	lost = lost_of(id);
	g_mutex_unlock(&pool_lock);
	return lost;
}

guint
axis_plugin_thread_get_max_lost_each(void)
{
	return max_lost_each;
}

void
axis_plugin_thread_set_max_lost_each(guint max)
{
	max_lost_each = max;
}

guint
axis_plugin_thread_get_max_lost(void)
{
	return max_lost;
}

void
axis_plugin_thread_set_max_lost(guint max)
{
	max_lost = max;
}

void
axis_plugin_thread_set_hooks(
	void (*probe)(void),
	guint  ms,
	void (*die_)(void)
){
	/* (A test's: the probe's thread may be running.) */
	g_mutex_lock(&probe_lock);
	probe_func = probe != NULL ? probe : axis_fault_guard_probe;
	probe_ms = ms != 0 ? ms : AXIS_PLUGIN_PROBE_MS;
	die_func = die_;
	g_mutex_unlock(&probe_lock);
}
