/*
 * axis-plugin-trust.h - which files are read as plugins or scripts
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A folder and what is in it are trusted when nobody but root and the
 * daemon's own user can write them: that is what makes "an administrator of
 * the machine put it there" true.
 */

#ifndef AXIS_PLUGIN_TRUST_H
#define AXIS_PLUGIN_TRUST_H

#include <glib.h>

#include "plugin/axis-plugin-text.h"

G_BEGIN_DECLS

#define AXIS_PLUGIN_MAX_BYTES (16 * 1024 * 1024)
#define AXIS_PLUGIN_MAX_FILES 200

/* The folder's descriptor, or -1.  It must be an absolute path, and every
 * folder on it must be one that others cannot change. */
gint
axis_plugin_trust_open_dir(
	const gchar  *path,
	GError      **error
);

/* The same for the folder of scripts, which are run as they are and not as
 * an approved SHA-256: no folder on the way may be written by its group,
 * Axis's own groups among them. */
gint
axis_plugin_trust_open_scripts_dir(
	const gchar  *path,
	GError      **error
);

/* The names in @dir_fd that end in one of @suffixes and may be plugins' or
 * scripts' names, sorted.  %NULL-terminated. */
gchar **
axis_plugin_trust_list(
	gint                dir_fd,
	const gchar *const *suffixes,
	GError            **error
);

/* Opens @name in @dir_fd: a plain file, one link, not writable by others.
 * Its descriptor, or -1. */
gint
axis_plugin_trust_open(
	gint          dir_fd,
	const gchar  *name,
	GError      **error
);

/* Reads it whole; @sha256 is of the very bytes returned. */
GBytes *
axis_plugin_trust_read(
	gint          dir_fd,
	const gchar  *name,
	gchar       **sha256,
	GError      **error
);

/* A script, read whole as axis_plugin_trust_read() reads a plugin, but not
 * writable by its group, whichever it is. */
GBytes *
axis_plugin_trust_read_script(
	gint          dir_fd,
	const gchar  *name,
	GError      **error
);

G_END_DECLS

#endif /* AXIS_PLUGIN_TRUST_H */
