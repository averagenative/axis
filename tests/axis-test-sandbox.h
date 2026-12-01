/*
 * axis-test-sandbox.h - test support for the helper programs' sandbox: the
 * tests that run ffprobe, ffmpeg or a stand-in for yt-dlp run them with the
 * sandbox enforced where this machine has its required layers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_TEST_SANDBOX_H
#define AXIS_TEST_SANDBOX_H

#include <glib.h>

G_BEGIN_DECLS

/*
 * Sets the sandbox to enforce when this machine has every required layer
 * (axis-sandbox.h: AXIS_SANDBOX_REQUIRED), so that a helper whose profile
 * lacks something it needs fails the test; otherwise leaves best effort,
 * saying what is missing (g_test_message).  Returns whether it is enforced.
 * Call once, from main().
 */
gboolean
axis_test_sandbox_enforce(void);

/* What an axis-worker a test starts is told (AXIS_WORKER_SANDBOX): the same
 * choice. */
const gchar *
axis_test_sandbox_worker_mode(void);

G_END_DECLS

#endif /* AXIS_TEST_SANDBOX_H */
