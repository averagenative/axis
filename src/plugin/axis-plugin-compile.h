/*
 * axis-plugin-compile.h - a plugin's C source made into a shared object
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Through crispy's compiler interface and its cache, with a backend of
 * Axis's own: crispy's runs a command line without a limit on time or output,
 * in the daemon's environment.
 */

#ifndef AXIS_PLUGIN_COMPILE_H
#define AXIS_PLUGIN_COMPILE_H

#include <gio/gio.h>

#include "plugin/axis-plugin-text.h"

G_BEGIN_DECLS

typedef struct _AxisPluginCompiler AxisPluginCompiler;

/* @cc: the compiler (NULL: /usr/bin/gcc); @include_dir: where axis-plugin.h
 * is; @cache_dir: where objects are kept, for the key alone.  %NULL when there is no compiler. */
AxisPluginCompiler *
axis_plugin_compiler_new(
	const gchar  *cc,
	const gchar  *include_dir,
	const gchar  *cache_dir,
	GError      **error
);

void
axis_plugin_compiler_free(AxisPluginCompiler *self);

/* What @source compiles to is known by: its bytes, the compiler, the
 * interface and the libraries. */
gchar *
axis_plugin_compiler_get_key(
	AxisPluginCompiler  *self,
	GBytes              *source,
	GCancellable        *cancellable,
	GError             **error
);

/* Compiles @source in a folder of its own that nobody else can write in, and
 * returns the object.  The error's message has the compiler's own words,
 * capped; it is G_IO_ERROR_TIMED_OUT when it took too long.  @timeout_ms: 0
 * for the usual. */
GBytes *
axis_plugin_compiler_build(
	AxisPluginCompiler  *self,
	const gchar         *name,
	GBytes              *source,
	guint                timeout_ms,
	GCancellable        *cancellable,
	GError             **error
);

/* For tests: the deadline of a compile. */
void
axis_plugin_compiler_set_timeout(
	AxisPluginCompiler *self,
	guint               timeout_ms
);

/* For tests: the usual deadline, as it is when no build runs. */
guint
axis_plugin_compiler_get_timeout(AxisPluginCompiler *self);

G_END_DECLS

#endif /* AXIS_PLUGIN_COMPILE_H */
