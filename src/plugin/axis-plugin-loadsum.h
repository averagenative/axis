/*
 * axis-plugin-loadsum.h - the SHA-256 of what the loader loads of an object
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * GLib only, no I/O: built into axisd and into the tool that writes the sums
 * of Axis's own plugins when Axis is built (plugins/own-plugins.c).
 */

#ifndef AXIS_PLUGIN_LOADSUM_H
#define AXIS_PLUGIN_LOADSUM_H

#include <glib.h>

G_BEGIN_DECLS

/* The SHA-256, in hex, of each loadable segment of the ELF object @data, in
 * order: its address, its size in memory, its rights and its bytes in the
 * file.  What strip(1) takes away (symbols, debugging information, notes that
 * are not loaded) changes nothing of it; what is loaded and run does.  %NULL
 * when @data is not a whole object of this machine's kind. */
gchar *
axis_plugin_load_sha256(
	const guint8 *data,
	gsize         length
);

G_END_DECLS

#endif /* AXIS_PLUGIN_LOADSUM_H */
