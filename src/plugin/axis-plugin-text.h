/*
 * axis-plugin-text.h - texts that come from outside, read
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * GLib only, no I/O: read by a fuzz target too (tests/fuzz).
 */

#ifndef AXIS_PLUGIN_TEXT_H
#define AXIS_PLUGIN_TEXT_H

#include <glib.h>

G_BEGIN_DECLS

/* @text as it may be shown: valid UTF-8 of at most @max characters, with no
 * control characters and none that change the direction of writing; with
 * @lines, its line ends are kept.  "" for %NULL. */
gchar *
axis_plugin_clean(
	const gchar *text,
	gsize        max,
	gboolean     lines
);

/* Whether @name may be a plugin's or a script's file name: letters, digits
 * and "-_.", beginning with a letter or a digit, at most 100. */
gboolean
axis_plugin_trust_name_valid(const gchar *name);

/* The packages "AXIS_PLUGIN_PKGS: a b" names in @source, refused when one is
 * not on the list of those a plugin may use.  NULL-terminated. */
gchar **
axis_plugin_compile_packages(
	const gchar  *source,
	gsize         length,
	GError      **error
);

G_END_DECLS

#endif /* AXIS_PLUGIN_TEXT_H */
