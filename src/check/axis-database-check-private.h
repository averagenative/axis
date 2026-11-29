/*
 * axis-database-check-private.h - the parts of axisd --check-database: the
 * look at one volume (axis-database-check-disk.c) and the reading and
 * judging (axis-database-check.c)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_DATABASE_CHECK_PRIVATE_H
#define AXIS_DATABASE_CHECK_PRIVATE_H

#include <glib.h>

#include "check/axis-database-check.h"
#include "storage/axis-volume-marker.h"

G_BEGIN_DECLS

/* A library folder of a volume, to be walked for temporary files. */
typedef struct
{
	gint64  id;
	gchar  *rel_path;	/* from the volume's top, as stored ("" for the top) */
	gchar  *name;	/* what a person named it */
} AxisCheckRoot;

/* A file the look found, or is to look at again. */
typedef struct
{
	gint64   root_id;	/* a temporary file's library folder; 0: the recycle folder */
	gchar   *stored;	/* its path, stored form: from the volume's top for the
			 * recycle folder (".axis-recycle/..."), from its library
			 * folder for a temporary file */
	gint64   number;	/* a temporary file's N (".axis-partial-N") */
	guint64  inode;
	guint64  size;
	gboolean present;	/* looked at again: still there */
} AxisCheckSeen;

void
axis_check_seen_free(AxisCheckSeen *seen);

/**
 * AxisCheckTop:
 * @AXIS_CHECK_TOP_OURS: the volume's own marker is there: walked
 * @AXIS_CHECK_TOP_MISSING: no directory at the path
 * @AXIS_CHECK_TOP_NOT_DIRECTORY: the path is, or passes through, a symbolic
 *   link, or is not a directory
 * @AXIS_CHECK_TOP_UNREADABLE: the directory or its marker could not be
 *   read (errno)
 * @AXIS_CHECK_TOP_EMPTY: no marker, and an empty directory: no disk is
 *   mounted there
 * @AXIS_CHECK_TOP_NO_MARKER: no marker, and files
 * @AXIS_CHECK_TOP_BAD_MARKER: a marker that is not valid
 * @AXIS_CHECK_TOP_OTHER_MARKER: another volume's marker
 */
typedef enum
{
	AXIS_CHECK_TOP_OURS,
	AXIS_CHECK_TOP_MISSING,
	AXIS_CHECK_TOP_NOT_DIRECTORY,
	AXIS_CHECK_TOP_UNREADABLE,
	AXIS_CHECK_TOP_EMPTY,
	AXIS_CHECK_TOP_NO_MARKER,
	AXIS_CHECK_TOP_BAD_MARKER,
	AXIS_CHECK_TOP_OTHER_MARKER
} AxisCheckTop;

/*
 * One volume's look, on a helper thread.  Everything in it is its own: the
 * caller reads it only when the call returned in time.
 *
 * The first look (@again NULL) reads the marker and, when it is the
 * volume's own, walks the recycle folder and every library folder in
 * @roots.  A second look (@again set) reads the marker again and then only
 * each of @again, setting its @present and @inode.
 */
typedef struct
{
	/* In */
	gchar            *path;
	gchar            *uuid;
	GPtrArray        *roots;	/* of AxisCheckRoot* */
	GPtrArray        *again;	/* of AxisCheckSeen*; NULL: the first look */
	guint64           max_entries;
	gint64            deadline_us;	/* monotonic: the walk stops itself */

	/* Out */
	AxisCheckTop      top;
	gint              top_errno;
	AxisVolumeMarker  marker;	/* the one found, for AXIS_CHECK_TOP_OTHER_MARKER */
	GHashTable       *recycle;	/* stored path -> AxisCheckSeen* */
	gboolean          recycle_whole;
	GPtrArray        *partials;	/* of AxisCheckSeen* */
	gboolean          partials_whole;
	guint64           entries;
	gchar            *stopped;	/* (nullable) why a walk ended short */
} AxisCheckLook;

AxisCheckLook *
axis_check_look_new(
	const gchar *path,
	const gchar *uuid
);

void
axis_check_look_free(AxisCheckLook *look);

/* Runs @look (an AxisStorageProbeFunc). */
void
axis_check_look_run(gpointer look);

G_END_DECLS

#endif /* AXIS_DATABASE_CHECK_PRIVATE_H */
