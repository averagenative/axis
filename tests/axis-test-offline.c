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
	guint i;

	for (i = 0; env != NULL && env[i] != NULL; i += 2) {
		if (g_strcmp0(env[i], "AXIS_OUTBOUND_BIND") == 0)
			return;
	}
	g_subprocess_launcher_setenv(launcher, "AXIS_OUTBOUND_BIND", AXIS_TEST_OFFLINE_INTERFACE, TRUE);
	g_subprocess_launcher_setenv(launcher, "AXIS_OUTBOUND_BIND_SCOPE", "all", TRUE);
}
