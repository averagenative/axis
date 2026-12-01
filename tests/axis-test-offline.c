/*
 * axis-test-offline.c - test support: every axisd a test starts is kept off
 * the network
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-offline.h"

void
axis_test_offline_launcher(
	GSubprocessLauncher *launcher,
	const gchar *const  *env
){
	gboolean bind = TRUE;
	gboolean own_worker = TRUE;
	guint i;

	for (i = 0; env != NULL && env[i] != NULL; i += 2) {
		if (g_strcmp0(env[i], "AXIS_OUTBOUND_BIND") == 0)
			bind = FALSE;
		if (g_strcmp0(env[i], "AXIS_CONVERT_ON_THIS_SERVER") == 0)
			own_worker = FALSE;
	}
	if (bind) {
		g_subprocess_launcher_setenv(launcher, "AXIS_OUTBOUND_BIND", AXIS_TEST_OFFLINE_INTERFACE, TRUE);
		g_subprocess_launcher_setenv(launcher, "AXIS_OUTBOUND_BIND_SCOPE", "all", TRUE);
	}
	/* No worker program of its own unless the test asks (built-in-worker). */
	if (own_worker)
		g_subprocess_launcher_setenv(launcher, "AXIS_CONVERT_ON_THIS_SERVER", "off", TRUE);
}
