/*
 * test-faults.c - faults as a plugin makes them, in an object of its own
 * built with the flags Axis compiles plugins with (axis-plugin-compile.c):
 * the layout the fault guard meets in a daemon.  Not a plugin: a test calls
 * these through a function of its own, as Axis calls a plugin's.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <fenv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>

void faults_null_write(void);
void faults_strlen(void);
void faults_null_call(void);
void faults_wild_call(void);
void faults_strcpy_checked(void);
void faults_tiny_recursion(void);
void faults_g_strdup(void);
void faults_flock_then_fault(void);
void faults_round_then_fault(void);
void faults_ok(void);

static gint * volatile nothing;
static volatile gint sink;

void
faults_ok(void)
{
	sink++;
}

void
faults_null_write(void)
{
	*nothing = 1;
}

void
faults_strlen(void)
{
	const gchar * volatile bad = (const gchar *)(guintptr)0x10;

	sink = (gint)strlen(bad);
}

void
faults_null_call(void)
{
	void (* volatile f)(void) = NULL;

	f();
	sink++;
}

void
faults_wild_call(void)
{
	void (* volatile f)(void) = (void (*)(void))(guintptr)0x7a11;

	f();
	sink++;
}

/* strcpy into a buffer of known size: __strcpy_chk, which calls strlen. */
void
faults_strcpy_checked(void)
{
	gchar buffer[64];
	const gchar * volatile from = (const gchar *)(guintptr)0x10;

	strcpy(buffer, from);
	sink = buffer[0];
}

/* Small frames: more of them than any count of frames would allow. */
static gint __attribute__((noinline))
tiny(gint n)
{
	gint r = tiny(n + 1);

	/* Kept a call, not turned into a loop. */
	__asm__ volatile("" : "+r"(r));
	return r;
}

void
faults_tiny_recursion(void)
{
	sink = tiny(0);
}

/* A bad pointer given to GLib: GLib's frame, so it ends the process. */
void
faults_g_strdup(void)
{
	g_free(g_strdup((const gchar *)(guintptr)0x10));
}

/* A lock of the C library held across the fault. */
void
faults_flock_then_fault(void)
{
	flockfile(stdout);
	*nothing = 1;
}

/* The floating-point environment changed, then a fault. */
void
faults_round_then_fault(void)
{
	(void)fesetround(FE_UPWARD);
	*nothing = 1;
}
