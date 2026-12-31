/*
 * axis-library-renames.h - the albums whose files are between their old names
 * and their new ones, or whose tags Fix tags writes, and where each of those
 * files is
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, task 8.12.)  Rename albums keeps where a file is
 * in its own rows, which go when the library folder, its disk or the album is
 * removed from Axis, and are read by nobody while Music is switched off.  So
 * whoever does one of those asks here first, and says what is found.
 *
 * (Task 8.9.)  Fix tags is the same case: while it writes an album, a song's two
 * files change names, and its own rows alone say which is which; and it holds the
 * originals of what it wrote.  axis_library_renames_place() has both, for whoever
 * removes a library folder or a disk.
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

/* A later run renamed the whole album, and with it every file that this row has
 * at a temporary name: a file that the later run did not have is there still. */
#define AXIS_LIBRARY_RENAMES_PAST "EXISTS (SELECT 1 FROM music_move_album l WHERE l.album_id = a.album_id AND l.id > a.id" \
	" AND l.state = 'moved' AND NOT EXISTS (SELECT 1 FROM music_move_file f WHERE f.move_album_id = a.id" \
	" AND f.kind IN ('song', 'lyrics') AND f.at_name = 'temp' AND NOT EXISTS (SELECT 1 FROM music_move_file n WHERE" \
	" n.move_album_id = l.id AND n.kind = f.kind AND n.at_name <> 'lost' AND (n.library_file_id = f.library_file_id" \
	" OR n.inode = f.inode))))"

/* Its turn is over, and Axis still looks for a way to give each file one of its
 * names: a file is at a temporary one, a folder is not where it was, or its disk
 * is away.  Not once it is past. */
#define AXIS_LIBRARY_RENAMES_LEFT "(a.state = 'part_moved' AND a.root_id IS NOT NULL AND (a.waits_for IS NOT NULL" \
	" OR EXISTS (SELECT 1 FROM music_move_file f WHERE f.move_album_id = a.id AND (" AXIS_LIBRARY_RENAMES_TEMP \
	" OR (f.at_name = 'lost' AND f.kind IN ('artist', 'album', 'disc'))))) AND NOT " AXIS_LIBRARY_RENAMES_PAST ")"

#define AXIS_LIBRARY_RENAMES_OPEN "(" AXIS_LIBRARY_RENAMES_GOES_ON " OR " AXIS_LIBRARY_RENAMES_LEFT ")"

/* So many looks one after another that the disk refused while it was there: its
 * folder may never be read again (music_move_album.tries). */
#define AXIS_LIBRARY_RENAMES_TRIES 3

/* What is missing is not on the disk now, or cannot be read there, and may never
 * be again: nothing is to wait for it.  Not while a file is at a temporary name
 * in a folder that is there, since Axis can still put that one right. */
#define AXIS_LIBRARY_RENAMES_LOST "(a.state = 'part_moved' AND ((a.waits_for IS NOT NULL AND a.tries >= " \
	G_STRINGIFY(AXIS_LIBRARY_RENAMES_TRIES) ") OR (EXISTS (SELECT 1 FROM music_move_file f WHERE f.move_album_id = a.id" \
	" AND f.at_name = 'lost' AND f.note IS DISTINCT FROM 'stays') AND NOT EXISTS (SELECT 1 FROM music_move_file f" \
	" WHERE f.move_album_id = a.id AND f.at_name = 'temp' AND NOT EXISTS (SELECT 1 FROM music_move_file d" \
	" WHERE d.move_album_id = a.id AND d.at_name = 'lost' AND (d.kind IN ('artist', 'album') OR d.id = f.in_from))))))"

/**
 * AxisLibraryRenameKind:
 * @AXIS_LIBRARY_RENAME_NAMES: Rename albums renamed its files only in part
 * @AXIS_LIBRARY_RENAME_TAGS: Fix tags has its files in hand, or left them where
 *   they were
 * @AXIS_LIBRARY_RENAME_ORIGINALS: Fix tags wrote it, and holds its originals
 */
typedef enum
{
	AXIS_LIBRARY_RENAME_NAMES = 0,
	AXIS_LIBRARY_RENAME_TAGS,
	AXIS_LIBRARY_RENAME_ORIGINALS
} AxisLibraryRenameKind;

/* One file of such an album. */
typedef struct
{
	gchar    *was;		/* its old name, as a page shows it; of Fix tags: the song's */
	gchar    *name;		/* the name that it has, with a folder in the album's before it; of Fix tags:
				 * the temporary name beside the song, nullable */
	gchar    *or_name;	/* nullable: or this one, when Axis ended between the two; of Fix tags: the
				 * original's place in the recycle folder */
	gboolean  lost;		/* it was not there at the last look; @name is where it was */
} AxisLibraryRenamesFile;

/* An album between its old names and its new ones. */
typedef struct
{
	AxisLibraryRenameKind kind;
	gint64     move_album;	/* of Fix tags: music_tag_album, or 0 */
	gint64     run;
	gchar     *title;
	gchar     *folder;	/* from the disk's own path, as a page shows it; below the
				 * library folder once that is no longer Axis's.  Of originals: theirs */
	gboolean   folder_lost;	/* it is not there now */
	gboolean   goes_on;	/* Axis finishes it or puts it back */
	gboolean   may_wait;	/* what is missing may never be there again */
	GPtrArray *files;	/* AxisLibraryRenamesFile: those not at their old names */
	guint      originals;	/* so many are in @folder */
	guint      going;	/* so many of these have an end, when Axis deletes them */
	guint      more;	/* of the last with originals: albums that are not listed */
	guint      elsewhere;	/* so many more of the album are of songs in other library folders */
	gchar     *all;		/* nullable: of the last with originals: which ones there are, those not listed
				 * too, as a digest */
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

/**
 * axis_library_renames_place:
 * @root: a library folder, or 0
 * @volume: a disk, or 0
 * @renames: (out): AxisLibraryRename: the albums with a file in that folder, or
 *   on that disk, that Rename albums or Fix tags has not finished, and those
 *   whose originals Fix tags holds (at most 100 of these)
 *
 * As axis_library_renames_list().
 */
gboolean
axis_library_renames_place(
	AxisDbPool  *pool,
	AxisDbConn  *conn,
	gint64       root,
	gint64       volume,
	GPtrArray  **renames,
	GError     **error
);

/* Those of @renames of @kind: not owned, for as long as @renames is. */
GPtrArray *
axis_library_renames_of_kind(
	GPtrArray             *renames,
	AxisLibraryRenameKind  kind
);

/* What a page that shows @renames lists of Fix tags, as a digest for its form:
 * another one once an original was added, let go of or given an end, or a file
 * changed its names.  %NULL when it lists nothing of Fix tags. */
gchar *
axis_library_renames_listed(GPtrArray *renames);

/* Whether one of them is not to be left behind: Axis finishes it, or puts it
 * back. */
gboolean
axis_library_renames_wait(GPtrArray *renames);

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
 * @root: the library folder that goes, or 0
 * @volume: the disk that goes, or 0
 * @told: the page that asked said what stays where
 * @listed: (nullable): what that page listed of Fix tags
 *   (axis_library_renames_listed()): a removal gives up no original, and leaves no
 *   file, that the page did not name
 * @gone: a person said that the disk is gone for good
 *
 * Why the library folder or the disk that has them cannot be removed now; *@why
 * %NULL when it can.  Inside the caller's transaction, which then calls
 * axis_library_renames_give_up().
 */
gboolean
axis_library_renames_refusal(
	AxisDbConn   *conn,
	gint64        root,
	gint64        volume,
	gboolean      told,
	const gchar  *listed,
	gboolean      gone,
	gchar       **why,
	GError      **error
);

/* Whether Music is switched off (@conn or @pool to read by), so that nothing
 * finishes an album until it is on again. */
gboolean
axis_library_renames_music_off(
	AxisDbPool  *pool,
	AxisDbConn  *conn,
	gboolean    *off,
	GError     **error
);

/* What a person can do about originals of albums that are no longer in Axis, which
 * hold their disk: once it was removed, nothing would say where they are. */
gchar *
axis_library_renames_originals_advice(gboolean music_off);

/* What a person can do about albums that are not to be left behind, for the page
 * that does not remove @what ("library folder", "disk", "album") yet and for the
 * refusal. */
gchar *
axis_library_renames_advice(
	gboolean     music_off,
	const gchar *what
);

/* The same, of albums that Fix tags has in hand. */
gchar *
axis_library_renames_tags_advice(
	gboolean     music_off,
	const gchar *what
);

/* The albums of that folder, or of that disk, are looked for no more: it is
 * removed from Axis.  Their run's page still says where each file is. */
gboolean
axis_library_renames_give_up(
	AxisDbConn  *conn,
	gint64       root,
	gint64       volume,
	GError     **error
);

G_END_DECLS

#endif /* AXIS_LIBRARY_RENAMES_H */
