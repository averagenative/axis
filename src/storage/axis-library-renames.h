/*
 * axis-library-renames.h - the albums whose files are between their old names
 * and their new ones, and where each of those files is
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, task 8.12.)  Rename albums keeps where a file is
 * in its own rows, which go when the library folder, its disk or the album is
 * removed from Axis, and are read by nobody while Music is switched off.  So
 * whoever does one of those asks here first, and says what is found.
 */

#ifndef AXIS_LIBRARY_RENAMES_H
#define AXIS_LIBRARY_RENAMES_H

#include "db/axis-db-pool.h"

G_BEGIN_DECLS

/* (SQL about a row "a" of music_move_album, and a row "f" of music_move_file.) */

/* The file is at its temporary name, or was when it was seen last. */
#define AXIS_LIBRARY_RENAMES_TEMP "(f.at_name = 'temp' OR (f.at_name = 'lost' AND f.going = 'temp'))"

/* Moves of the album are being made or taken back. */
#define AXIS_LIBRARY_RENAMES_GOES_ON "a.state IN ('moving', 'putting_back', 'tidying')"

/* Its turn is over, and Axis still looks for a way to give each file one of its
 * names: a file is at a temporary one, a folder is not where it was, or its disk
 * is away.  Not once a later run renamed the whole album. */
#define AXIS_LIBRARY_RENAMES_LEFT "(a.state = 'part_moved' AND a.root_id IS NOT NULL AND (a.waits_for IS NOT NULL" \
	" OR EXISTS (SELECT 1 FROM music_move_file f WHERE f.move_album_id = a.id AND (" AXIS_LIBRARY_RENAMES_TEMP \
	" OR (f.at_name = 'lost' AND f.kind IN ('artist', 'album', 'disc'))))) AND NOT EXISTS (SELECT 1 FROM music_move_album l" \
	" WHERE l.album_id = a.album_id AND l.id > a.id AND l.state = 'moved'))"

#define AXIS_LIBRARY_RENAMES_OPEN "(" AXIS_LIBRARY_RENAMES_GOES_ON " OR " AXIS_LIBRARY_RENAMES_LEFT ")"

/* What is missing is not on the disk now, and may never be again: nothing is to
 * wait for it. */
#define AXIS_LIBRARY_RENAMES_LOST "(a.state = 'part_moved' AND a.reason IN ('folder_lost', 'file_lost'))"

/* One file of such an album. */
typedef struct
{
	gchar    *was;		/* its old name, as a page shows it */
	gchar    *name;		/* the name that it has, with a folder in the album's before it */
	gchar    *or_name;	/* nullable: or this one, when Axis ended between the two */
	gboolean  lost;		/* it was not there at the last look; @name is where it was */
} AxisLibraryRenamesFile;

/* An album between its old names and its new ones. */
typedef struct
{
	gint64     move_album;
	gint64     run;
	gchar     *title;
	gchar     *folder;	/* from the disk's own path, as a page shows it; below the
				 * library folder once that is no longer Axis's */
	gboolean   folder_lost;	/* it is not there now */
	gboolean   goes_on;	/* Axis finishes it or puts it back */
	gboolean   may_wait;	/* what is missing may never be there again */
	GPtrArray *files;	/* AxisLibraryRenamesFile: those not at their old names */
} AxisLibraryRename;

/**
 * axis_library_renames_list:
 * @pool: the database
 * @conn: (nullable): a connection of it to read by
 * @deadline_ms: without @conn, how long to wait for the answer; 0 as long as it
 *   takes
 * @where: SQL that chooses the albums: made of the macros above and numbers
 * @renames: (out): AxisLibraryRename, the oldest first
 */
gboolean
axis_library_renames_list(
	AxisDbPool   *pool,
	AxisDbConn   *conn,
	guint         deadline_ms,
	const gchar  *where,
	GPtrArray   **renames,
	GError      **error
);

/* "Copperfen Nights: in the folder /x/y, 01.mp3 is at .axis-partial-3, and 4
 * more."  @most: files that are named; 0: every one. */
gchar *
axis_library_renames_text(
	const AxisLibraryRename *rename,
	guint                    most,
	gboolean                 with_title
);

/* Each of them, a sentence after another, for a refusal: at most three albums. */
gchar *
axis_library_renames_said(GPtrArray *renames);

/**
 * axis_library_renames_refusal:
 * @where: the albums, as above
 * @told: the page that asked said what stays where
 * @gone: a person said that the disk is gone for good
 *
 * Why the library folder or the disk that has them cannot be removed now; *@why
 * %NULL when it can.  Inside the caller's transaction, which then calls
 * axis_library_renames_give_up().
 */
gboolean
axis_library_renames_refusal(
	AxisDbConn   *conn,
	const gchar  *where,
	gboolean      told,
	gboolean      gone,
	gchar       **why,
	GError      **error
);

/* Those albums are looked for no more: the folder that had them is removed from
 * Axis.  Their run's page still says where each file is. */
gboolean
axis_library_renames_give_up(
	AxisDbConn   *conn,
	const gchar  *where,
	GError      **error
);

G_END_DECLS

#endif /* AXIS_LIBRARY_RENAMES_H */
