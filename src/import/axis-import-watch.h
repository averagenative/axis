/*
 * axis-import-watch.h - the watch of an import folder: which files in it
 * have stopped changing, and the same file before anything is moved
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 3, design.md section 7, "The import folder".)  A
 * person puts files into an import folder, and Axis takes each once it has
 * stopped changing.  This is the part that knows nothing of books, so that
 * Movies and TV can have one later on the same rules: the bounded look at
 * the folder, the five values of a file and when they are settled, the
 * names a program writes to first, the read lease, and the comparison of a
 * file read through a descriptor with what was recorded.  A module gives
 * the names it takes (AxisImportWatchLook.wanted); its own state table, its
 * checks, the identification and the move are its own (Books:
 * src/modules/books/axis-books-import-folder.c), through the volume write
 * layer's claim (axis_volume_write_import_claim()).
 *
 * Nothing here writes, renames or deletes anything.
 */

#ifndef AXIS_IMPORT_WATCH_H
#define AXIS_IMPORT_WATCH_H

#include <glib.h>
#include <sys/stat.h>

#include "core/axis-settings.h"
#include "db/axis-db-conn.h"

G_BEGIN_DECLS

/* The bounds of one look (design.md section 7, "Bounds"). */
#define AXIS_IMPORT_WATCH_MAX_DEPTH    4	/* levels of folders below the top */
#define AXIS_IMPORT_WATCH_MAX_ENTRIES  10000	/* entries a look, the rest on the next */
#define AXIS_IMPORT_WATCH_MAX_NAMES    200000	/* names read of one folder */
#define AXIS_IMPORT_WATCH_MAX_PATH     4096	/* bytes of a stored path */

/**
 * AxisImportWatchValues:
 * @dev: its device
 * @ino: its inode
 * @size: its size in bytes
 * @mtime_ns: its modification time, in nanoseconds since the epoch
 * @ctime_ns: its change time, the same way
 *
 * The five values of a file.  A file is the same while all five are; its
 * change time is the system's own clock, which a copy cannot set.
 */
typedef struct
{
	guint64 dev;
	guint64 ino;
	guint64 size;
	gint64  mtime_ns;
	gint64  ctime_ns;
} AxisImportWatchValues;

void
axis_import_watch_values_of(
	const struct stat     *st,
	AxisImportWatchValues *values
);

gboolean
axis_import_watch_values_equal(
	const AxisImportWatchValues *a,
	const AxisImportWatchValues *b
);

/* Whether a file's name is one a program writes to first, and so is passed
 * by and not listed: it begins with a dot, or ends in "~", ".part",
 * ".partial", ".crdownload", ".download", ".tmp" or ".temp" (in any case).
 * @name is bytes. */
gboolean
axis_import_watch_name_passed_by(const gchar *name);

/**
 * axis_import_watch_settled:
 * @still_since_us: when the look that first saw the file's values as they
 *   are now was made (real time, microseconds)
 * @looks_still: how many looks have seen them so
 * @ctime_ns: the file's change time
 * @now_us: now
 * @settle_us: how long it must stay unchanged (books.import_settle)
 *
 * Rule 1: two looks at least @settle_us apart that saw the same five
 * values, the last at least that long after the file's change time by the
 * system's clock.
 */
gboolean
axis_import_watch_settled(
	gint64 still_since_us,
	guint  looks_still,
	gint64 ctime_ns,
	gint64 now_us,
	gint64 settle_us
);

/**
 * AxisImportWatchLease:
 * @AXIS_IMPORT_WATCH_LEASE_FREE: no process has the file open for writing
 * @AXIS_IMPORT_WATCH_LEASE_WRITING: a process has it open for writing
 * @AXIS_IMPORT_WATCH_LEASE_UNKNOWN: the kernel cannot say here (another
 *   owner, a network file system, leases switched off)
 */
typedef enum
{
	AXIS_IMPORT_WATCH_LEASE_FREE,
	AXIS_IMPORT_WATCH_LEASE_WRITING,
	AXIS_IMPORT_WATCH_LEASE_UNKNOWN
} AxisImportWatchLease;

/* Rule 2: asks for a read lease on @fd (open read-only), which the kernel
 * refuses with EAGAIN while any process has the file open for writing, and
 * gives it back at once.  The lease's break signal is SIGURG, whose default
 * is to be ignored, so that a writer that comes meanwhile never stops the
 * daemon. */
AxisImportWatchLease
axis_import_watch_lease(gint fd);

/**
 * AxisImportWatchKind:
 * @AXIS_IMPORT_WATCH_FILE: a regular file whose name the module takes
 * @AXIS_IMPORT_WATCH_LINK: a symbolic link: passed by, never followed
 * @AXIS_IMPORT_WATCH_NOT_FILE: neither a regular file nor a folder (a
 *   device, a socket, a FIFO), or a folder on another file system
 * @AXIS_IMPORT_WATCH_TOO_DEEP: a folder below the depth bound, not read
 * @AXIS_IMPORT_WATCH_TOO_LONG: a folder that holds a name whose stored path
 *   would be longer than AXIS_IMPORT_WATCH_MAX_PATH bytes: listed once a
 *   look, by the folder's own path, and what is at that name is not
 *   examined (a name of bytes that are not UTF-8 is stored four bytes for
 *   each, so a deep path of such names passes the bound)
 * @AXIS_IMPORT_WATCH_EMPTY: a folder below the top that holds no name at all
 *   (not even one beginning with a dot), listed in
 *   #AxisImportWatchResult.empty only
 */
typedef enum
{
	AXIS_IMPORT_WATCH_FILE,
	AXIS_IMPORT_WATCH_LINK,
	AXIS_IMPORT_WATCH_NOT_FILE,
	AXIS_IMPORT_WATCH_TOO_DEEP,
	AXIS_IMPORT_WATCH_TOO_LONG,
	AXIS_IMPORT_WATCH_EMPTY
} AxisImportWatchKind;

/**
 * AxisImportWatchEntry:
 * @kind: what it is
 * @path: its path below the folder's top, in the stored form of
 *   library/axis-library-name.h
 * @name: its name's bytes (for a folder listed as too long, or empty, its
 *   stored name)
 * @depth: how many folders it is below the top (0: at the top)
 * @values: its five values (for a file and an empty folder; zeros but @ino
 *   and @dev for the rest)
 */
typedef struct
{
	AxisImportWatchKind    kind;
	gchar                 *path;
	gchar                 *name;
	guint                  depth;
	AxisImportWatchValues  values;
} AxisImportWatchEntry;

void
axis_import_watch_entry_free(AxisImportWatchEntry *entry);

/* Whether a module takes a regular file of this name (bytes): listed as an
 * entry; otherwise it is counted as one of the other files left there. */
typedef gboolean (*AxisImportWatchWanted)(const gchar *name, gpointer data);

/**
 * AxisImportWatchLook:
 * @cursor: (nullable): the path after which this look goes on (the
 *   previous look's #AxisImportWatchResult.cursor); %NULL or "" from the top
 * @max_entries: entries this look examines at most (0: the bound)
 * @wanted: (scope call): the module's names
 */
typedef struct
{
	const gchar           *cursor;
	guint                  max_entries;
	AxisImportWatchWanted  wanted;
	gpointer               data;
} AxisImportWatchLook;

/**
 * AxisImportWatchResult:
 * @entries: (element-type AxisImportWatchEntry): what was found, in the
 *   look's order (each folder's names sorted by the bytes of their stored
 *   form, the order axis_import_watch_path_compare() and the cursor go by,
 *   its folders read where they come)
 * @others: the regular files the module does not take
 * @cursor: where the next look goes on; "" when this one reached the end
 *   (never longer than AXIS_IMPORT_WATCH_MAX_PATH bytes)
 * @reached_end: this look went on to the folder's end
 * @clean: every folder of it could be read
 * @problem: (nullable): why not, the first folder's
 * @empty: (element-type AxisImportWatchEntry): the folders below the top
 *   that this look read whole and found holding no name at all
 *   (%AXIS_IMPORT_WATCH_EMPTY, with the folder's five values: its change
 *   time is when a name in it last came or went)
 */
typedef struct
{
	GPtrArray *entries;
	guint      others;
	gchar     *cursor;
	gboolean   reached_end;
	gboolean   clean;
	gchar     *problem;
	GPtrArray *empty;
} AxisImportWatchResult;

void
axis_import_watch_result_clear(AxisImportWatchResult *result);

/**
 * axis_import_watch_look:
 * @top: the import folder, open (not consumed)
 * @look: how
 * @result: (out caller-allocates): what was found
 *
 * One bounded look at the folder: names beginning with a dot (files and
 * folders) and the names of rule 3 are passed by and not listed; folders are
 * read to AXIS_IMPORT_WATCH_MAX_DEPTH levels below the top, never through a
 * link and never onto another file system.
 *
 * Returns: %FALSE only when @top itself cannot be read
 */
gboolean
axis_import_watch_look(
	gint                        top,
	const AxisImportWatchLook  *look,
	AxisImportWatchResult      *result,
	GError                    **error
);

/* -1, 0 or 1: the order of two stored paths in a look (by their parts). */
gint
axis_import_watch_path_compare(
	const gchar *a,
	const gchar *b
);

/**
 * axis_import_watch_open:
 * @top: the import folder, open (not consumed)
 * @path: a file's stored path below it
 * @dir: (out): its folder, open, or -1
 * @name: (out) (transfer full): its name's bytes
 * @st: (out): what fstat() said of the file opened
 *
 * Opens a file of the folder to read: its folders one at a time, never
 * through a link or onto another file system, then the file itself without
 * following a link and without blocking (a FIFO planted at the name is
 * refused before any read).  %G_IO_ERROR_NOT_FOUND when it is not there,
 * %G_IO_ERROR_NOT_REGULAR_FILE for anything but a regular file.
 *
 * Returns: the file, open read-only, or -1
 */
gint
axis_import_watch_open(
	gint          top,
	const gchar  *path,
	gint         *dir,
	gchar       **name,
	struct stat  *st,
	GError      **error
);

/**
 * axis_import_watch_same:
 * @fd: a file open for reading
 * @values: what was recorded (its change time is not compared: a rename
 *   changes it)
 * @sha256: its SHA-256 as recorded
 * @same: (out): the same device, inode and size, and the same SHA-256 read
 *   from @fd now
 *
 * Returns: %FALSE only when @fd cannot be read
 */
gboolean
axis_import_watch_same(
	gint                         fd,
	const AxisImportWatchValues *values,
	const gchar                 *sha256,
	gboolean                    *same,
	GError                     **error
);

/* The SHA-256 of what @fd holds, read to @size with pread() (its offset
 * untouched); %NULL when it could not be read to its end.  As an import
 * takes a book's. */
gchar *
axis_import_watch_checksum(
	gint    fd,
	guint64 size
);

/* A file a module filed from an import folder, at @name in @dir (the
 * regular file there, looked at now), into the library's index at
 * @rel_stored of the root @root_id, in the caller's transaction, as an
 * import indexes its files. */
gboolean
axis_import_watch_index_file(
	AxisDbConn   *conn,
	gint64        root_id,
	gint64        volume_id,
	gint          dir,
	const gchar  *name,
	const gchar  *rel_stored,
	gint64       *file_id,
	GError      **error
);

/* The mode of the folders an import makes (import.directory_mode), from
 * @settings (nullable: 0755). */
guint
axis_import_watch_dir_mode(AxisSettings *settings);

G_END_DECLS

#endif /* AXIS_IMPORT_WATCH_H */
