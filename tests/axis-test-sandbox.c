/*
 * axis-test-sandbox.c - test support for the helper programs' sandbox
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-sandbox.h"

#include "probe/axis-sandbox.h"

static gboolean
complete(void)
{
	return axis_sandbox_get_missing_required() == 0;
}

gboolean
axis_test_sandbox_enforce(void)
{
	g_autofree gchar *line = NULL;

	if (complete())
		axis_sandbox_set_mode(AXIS_SANDBOX_ENFORCE);
	line = axis_sandbox_describe();
	if (!complete())
		g_printerr("# the helper programs' sandbox is not enforced in this test: %s\n", line);
	return complete();
}

const gchar *
axis_test_sandbox_worker_mode(void)
{
	return complete() ? "enforce" : "best_effort";
}
