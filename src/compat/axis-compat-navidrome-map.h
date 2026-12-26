/*
 * axis-compat-navidrome-map.h - which Navidrome library holds each Music
 * folder, and where Navidrome sees it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Navidrome says which libraries it has (getMusicFolders: an id and a name,
 * kept at each test of the connection) and nothing about where they are on
 * disk.  So a person chooses, for each Music library folder of Axis's, the
 * Navidrome library that holds it and the path under which Navidrome sees the
 * folder.  The first is a row of navidrome_root; the second is an entry of the
 * path map of the kind navidrome, as for Plex and Jellyfin.  A folder with no
 * choice is never sent to Navidrome.
 *
 * Every function blocks (the database): call it from a worker thread.
 */

#ifndef AXIS_COMPAT_NAVIDROME_MAP_H
#define AXIS_COMPAT_NAVIDROME_MAP_H

#include <glib.h>

#include "compat/axis-compat.h"
#include "compat/axis-compat-navidrome.h"

G_BEGIN_DECLS

/**
 * AxisCompatNavidromeRoot:
 * @root_id: the Music library folder
 * @name: its name
 * @path: where Axis has it
 * @library_id: the Navidrome library chosen for it, or %NULL
 * @server_path: where Navidrome sees it (from the path map), or %NULL
 */
typedef struct
{
	gint64  root_id;
	gchar  *name;
	gchar  *path;
	gchar  *library_id;
	gchar  *server_path;
} AxisCompatNavidromeRoot;

typedef struct
{
	GPtrArray *roots;	/* AxisCompatNavidromeRoot */
	GPtrArray *libraries;	/* AxisCompatNavidromeFolder, as of the last test of the connection */
} AxisCompatNavidromeForm;

void
axis_compat_navidrome_form_clear(AxisCompatNavidromeForm *form);

/* Reads the form's facts from the database alone: no request is made. */
gboolean
axis_compat_navidrome_load_form(
	AxisCompat               *self,
	AxisCompatNavidromeForm  *form,
	GError                  **error
);

/**
 * axis_compat_navidrome_choose:
 * @root_id: a Music library folder
 * @library_id: the Navidrome library that holds it (one listed at the last
 *   test), or "" for none, which forgets the choice and the path
 * @server_path: where Navidrome sees the folder, absolute
 * @problem: (out) (optional) (transfer full): a sentence for the person
 *
 * Makes the choice, and the folder's entry in the path map of Navidrome (the
 * folder's earlier one is replaced).  Fails with %AXIS_COMPAT_ERROR_INVALID,
 * and a problem, for a folder that is not one of Music, a library that
 * Navidrome did not list, a path that is not clean and absolute, or one that
 * is mapped to another folder already.  Everything is checked before
 * anything is written, and what is written is one transaction: a choice
 * that is refused leaves the earlier one as it was.
 */
gboolean
axis_compat_navidrome_choose(
	AxisCompat   *self,
	gint64        root_id,
	const gchar  *library_id,
	const gchar  *server_path,
	gchar       **problem,
	GError      **error
);

G_END_DECLS

#endif /* AXIS_COMPAT_NAVIDROME_MAP_H */
