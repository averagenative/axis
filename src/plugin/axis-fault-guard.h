/*
 * axis-fault-guard.h - a fault in a plugin's code unwound to where it was called
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Adapted from gowl's gowl-fault-guard (Copyright (C) 2026 Zach Podbielniak,
 * AGPL-3.0-or-later).  What differs from it, and why:
 *
 *   - There is no watchdog that unwinds a call which runs too long.  Such a
 *     signal lands on any instruction, malloc's and a mutex's among them, and
 *     a daemon of many threads does not survive what it leaves locked.  A
 *     call that runs too long is abandoned (axis-plugin-thread.h).
 *   - A fault inside Axis's own code is never recovered, also when a plugin
 *     called it: that code may hold a lock.  See axis_fault_guard_host_enter().
 *   - A call the C library ended because the heap or a stack was damaged is
 *     never recovered either.  glibc reports a double free while it holds
 *     the arena's lock: unwound, the next allocation of any thread that uses
 *     that arena waits for ever (tests/test-fault-guard.c shows it).  The
 *     process ends, and is started again.
 *   - What a fault may have left locked is asked for: see
 *     axis_fault_guard_probe().
 *   - SIGTRAP (g_error()) and SIGSYS are guarded; a forked child is not.
 *
 * This is containment and not a sandbox.  It releases nothing the call held,
 * and code that damaged memory which is used later, elsewhere, is beyond any
 * remedy inside the process.
 */

#ifndef AXIS_FAULT_GUARD_H
#define AXIS_FAULT_GUARD_H

#include <glib.h>

G_BEGIN_DECLS

/**
 * AxisFaultGuardFunc:
 * @user_data: what axis_fault_guard_call() was given
 */
typedef void (*AxisFaultGuardFunc)(gpointer user_data);

/**
 * AxisFault:
 * @signo: the signal
 * @address: the address it names (0 when it was sent, not raised by a fault)
 * @pc: the instruction (0 when not known on this architecture)
 *
 * What ended a guarded call.
 */
typedef struct
{
	gint     signo;
	guintptr address;
	guintptr pc;
} AxisFault;

/**
 * axis_fault_guard_init:
 *
 * Installs the handlers, once.  Call it after axis_crash_report_install():
 * what is not the guard's goes to the handlers that were there before.
 *
 * Returns: whether the guard works; with %FALSE no handler was left changed
 */
gboolean
axis_fault_guard_init(void);

/**
 * axis_fault_guard_call:
 * @func: what to run
 * @user_data: for @func
 * @fault: (out caller-allocates) (optional): what ended the call
 *
 * Runs @func.  A fatal signal it raises in this thread unwinds to here.
 * Nothing is logged and nothing allocated after a fault: that is for the
 * caller, once it knows that it can.
 *
 * Returns: whether @func returned.  %FALSE also, without running it and with
 *   @fault zero, when the guard is not installed or a guarded call is already
 *   running in this thread (an inner guard would take the outer's fault).
 */
gboolean
axis_fault_guard_call(
	AxisFaultGuardFunc  func,
	gpointer            user_data,
	AxisFault          *fault
);

/**
 * axis_fault_guard_set_note:
 * @note: (nullable): set to 1 by the handler when a signal that arrives in
 *   this thread during its guarded call ends the process
 */
void
axis_fault_guard_set_note(volatile guint8 *note);

/**
 * axis_fault_guard_set_code:
 * @start: the first byte of the code this thread's next calls run
 * @length: its length; 0 is none, and then no fault is unwound
 *
 * A fault is unwound only when every frame between it and the call lies in
 * this code, or is the function that was given to axis_fault_guard_call();
 * the innermost may also be a function of the C library that reads or writes
 * memory and does nothing else (strlen() and the like).  Any other may hold a
 * lock of its library, which would never be let go: such a fault ends the
 * process.
 */
void
axis_fault_guard_set_code(
	gconstpointer start,
	gsize         length
);

/**
 * axis_fault_guard_find_code:
 * @inside: anything of a loaded object
 * @start: (out): where the object's code begins
 * @length: (out): how long it is
 *
 * Returns: whether there is such an object
 */
gboolean
axis_fault_guard_find_code(
	gconstpointer   inside,
	gconstpointer  *start,
	gsize          *length
);

/**
 * axis_fault_guard_host_enter:
 *
 * A plugin's call has reached Axis's own code.  Until the matching
 * axis_fault_guard_host_leave(), a fault in this thread is Axis's, and ends
 * the process with its report.  Nests.
 */
void
axis_fault_guard_host_enter(void);

void
axis_fault_guard_host_leave(void);

/**
 * axis_fault_guard_probe:
 *
 * Takes and lets go each lock of the C library that a fault may have left
 * held: of every malloc arena, the loader, and the standard streams.  After
 * a fault, in a thread that had none (the loader's and the streams' locks let
 * the thread that holds them in again, so the one that faulted would notice
 * nothing), while another waits with a deadline: when this does not return,
 * the process must be ended.
 */
void
axis_fault_guard_probe(void);

/* The thread that faulted (its pthread_self()), whose hold on a stream is
 * the one the probe looks for; %NULL for any. */
void
axis_fault_guard_probe_set_parked(gpointer thread);

/**
 * axis_fault_guard_is_armed:
 *
 * Returns: whether a guarded call runs in this thread
 */
gboolean
axis_fault_guard_is_armed(void);

/* Why the guard cannot be set up on this machine (axis_fault_guard_init()
 * returned %FALSE for it), or %NULL. */
const gchar *
axis_fault_guard_get_problem(void);

/* In the function that calls the plugin (the one given to
 * axis_fault_guard_call()), around a copy of what the plugin returned: a
 * fault there is the plugin's, though no frame of its is on the stack. */
void
axis_fault_guard_set_copying(gboolean yes);

/**
 * axis_fault_guard_restore:
 *
 * Puts the guard's handlers back where other code replaced them.
 *
 * Returns: how many signals had another handler
 */
guint
axis_fault_guard_restore(void);

/**
 * axis_fault_guard_get_count:
 *
 * Returns: how many faults were unwound since the start
 */
guint
axis_fault_guard_get_count(void);

/**
 * axis_fault_signal_name:
 *
 * Returns: (transfer none): "SIGSEGV" and the like
 */
const gchar *
axis_fault_signal_name(gint signo);

G_END_DECLS

#endif /* AXIS_FAULT_GUARD_H */
