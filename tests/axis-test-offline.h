/*
 * axis-test-offline.h - test support: every axisd a test starts is kept off
 * the network
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A daemon reaches out by itself once it has a reason to: a details
 * provider's key given by the environment makes Discover ready, and its
 * schedule is due at start.  A test's daemon never may.  Its outbound
 * connections are tied to an interface that does not exist, for every kind
 * of traffic (AXIS_OUTBOUND_BIND=axis-absent0, AXIS_OUTBOUND_BIND_SCOPE=all;
 * core/axis-outbound.h): no connection to an address other than loopback is
 * made, and nothing is sent, while the stand-ins on loopback are reached as
 * ever.  It does not stop a name being looked up first: a test that gives a
 * provider's key also keeps the jobs that would ask it from running.  A
 * test that sets AXIS_OUTBOUND_BIND itself (the outbound tests) has its own.
 *
 * Nor does it start a worker program of its own (built-in-worker):
 * AXIS_CONVERT_ON_THIS_SERVER=off, unless the test sets that variable.
 */

#ifndef AXIS_TEST_OFFLINE_H
#define AXIS_TEST_OFFLINE_H

#include <gio/gio.h>

G_BEGIN_DECLS

#define AXIS_TEST_OFFLINE_INTERFACE "axis-absent0"

/* Sets on @launcher the variables that keep the daemon off the network,
 * unless @env (name and value pairs ended by %NULL, nullable: what the test
 * sets after) names AXIS_OUTBOUND_BIND, and the one that keeps its own
 * worker off, unless @env names AXIS_CONVERT_ON_THIS_SERVER. */
void
axis_test_offline_launcher(
	GSubprocessLauncher *launcher,
	const gchar *const  *env
);

G_END_DECLS

#endif /* AXIS_TEST_OFFLINE_H */
