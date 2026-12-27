/*
 * axis-music-remove.c - Remove and recycle its files: an album removed from
 * Music, and the files Axis linked to its songs moved into the recycle
 * folder of their disk
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/albums/:id/remove-files   what it does, exactly, and the
 *                                         button (administrators)
 *   POST /music/albums/:id/remove-files   do it (confirm=yes, digest=)
 *
 * (add-music-module, task 3.12; design.md section 3, "Removing an album",
 * and section 6, "As built: Remove and recycle its files".)  The second way
 * to remove an album, beside Remove, which keeps the files.  It is reached
 * from Remove's own confirmation page, by a button of the danger kind, and
 * has a confirmation page of its own that says, before anything moves, how
 * many files of which album go, that they go to the recycle folder of their
 * disk and for how long it keeps them, which files of their folders stay,
 * and that the album is removed from Music.
 *
 * What is moved, and nothing else: each present file of the library that
 * Axis linked to one of the album's songs (music_file).  A file in the same
 * folder that Axis did not match to the album's songs (a cover, a log, a
 * song of another edition, a file of another album) stays, and so does the
 * folder, even left empty, as Delete this copy leaves a copy's folder.
 *
 * One function, removal_read(), works out what the page says and what the
 * action does, on the connection of each: the files that go, the files
 * that stay, the files among those that go which have another name on
 * their disk, whether an import or a download of the album is open, the
 * second copies of the album, and a digest of all the page states as a fact,
 * the recycle folder's time included.  The page carries the digest; the
 * action takes the album's lock, reads it all again on its own transaction,
 * and refuses when the digest differs, before it moves anything.
 *
 * Before the first file moves, in this order:
 *
 *  - each file is looked at on the disk (axis_import_look_duplicate()).  One
 *    that is not where the index has it was deleted, or it or its folder was
 *    renamed or moved since the last scan, and Axis cannot tell which: it is
 *    "not found", never "gone".  Nothing moves then and the album stays; the
 *    reply says to scan the library first.
 *  - "Get this album" is switched off, in a transaction of its own that is
 *    committed (switch_off()).  From then on, whatever happens (a file that
 *    cannot be moved, a lost database, a daemon killed between two files),
 *    no search downloads again the songs that went: an album that stays is
 *    one that lacks songs, with its switch off.  (A search that began before
 *    is refused at its claim: axis-music-search.c.)  When nothing moved
 *    after all, it is switched on again.
 *
 * The move is axis_import_retire_duplicate(), the one way a person's
 * removal of a duplicate moves a file into the recycle folder (Duplicates
 * and Delete this copy use it): a recycle row first, a rename that never
 * replaces a name and never leaves the disk, through the volume's write
 * guard, then the record on the album's transaction.  The files go one at a
 * time, in the order of the page, with the links of the album's songs held
 * as the import holds them.  A file that cannot be moved stops the run
 * there: what went stays in the recycle folder, the album stays in Music
 * with the rest of its songs, and its history and the reply ("Partly
 * recycled") say what went, what stays and why.  When nothing failed, the
 * album is removed as Remove removes it (axis_music_remove_on()), in the
 * transaction that records the files' going.  When that transaction is lost
 * after files moved, the records of the files are made again, each on a
 * connection of its own, as Duplicates makes them (record_again()), the
 * album's history is told on another, and the reply says what went, what
 * did not, and what Axis finishes by itself (the clean-up job: a record
 * that could not be made then either).  Afterwards the media servers are
 * told once of each folder that files went from.  A person did it, so it
 * makes no notice.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "compat/axis-compat-notify.h"
#include "core/axis-size.h"
#include "library/axis-library-name.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add

/* At most so many names are said of the files that go and of those that
 * stay, and so many folders. */
#define NAMES_SHOWN   50
#define FOLDERS_SHOWN 5

/* The folder of a stored path, as the index stores it ("" at the top of its
 * Music folder). */
#define DIR_OF(path) "regexp_replace(" path ", '(^|/)[^/]*$', '')"

/* The files that go: each present file of the index that Axis linked to one
 * of the album's songs, in the order they go: id, root, volume, the root's
 * stored path, the file's stored path, inode, size, its names on the disk,
 * its Music folder's name, its folder (stored), and its Music folder's path
 * from the top of the system (for the media servers). */
#define GOING_SQL \
	"SELECT lf.id, lf.root_id, r.volume_id, r.rel_path, lf.rel_path, lf.inode, lf.size, lf.nlink, r.name," \
	" " DIR_OF("lf.rel_path") ", CASE WHEN r.rel_path = '' THEN v.path ELSE v.path || '/' || r.rel_path END" \
	" FROM music_file f JOIN library_file lf ON lf.id = f.file_id JOIN library_root r ON r.id = lf.root_id" \
	" JOIN volume v ON v.id = r.volume_id WHERE f.album_id = $1::bigint AND lf.state = 'present' ORDER BY lf.id"

/* The files that stay: every other present file of the index in a folder of
 * a file that goes, or in the album's own folder, or in a folder below one
 * of those (id, stored path, its path from that folder).  Of the top of a
 * Music folder, only the files right in it: the rest of the library is
 * below it. */
#define STAYING_SQL \
	"WITH going AS (SELECT lf.id, lf.root_id, " DIR_OF("lf.rel_path") " AS dir FROM music_file f" \
	"  JOIN library_file lf ON lf.id = f.file_id WHERE f.album_id = $1::bigint AND lf.state = 'present')," \
	" dirs AS (SELECT DISTINCT root_id, dir FROM going UNION SELECT a.root_id, a.folder FROM music_album a" \
	"  WHERE a.id = $1::bigint AND a.root_id IS NOT NULL AND a.folder IS NOT NULL)" \
	" SELECT o.id, o.rel_path, CASE WHEN min(length(d.dir)) = 0 THEN o.rel_path" \
	"  ELSE substr(o.rel_path, min(length(d.dir)) + 2) END FROM library_file o JOIN dirs d ON d.root_id = o.root_id" \
	"  AND (" DIR_OF("o.rel_path") " = d.dir OR (d.dir <> '' AND left(o.rel_path, length(d.dir) + 1) = d.dir || '/'))" \
	" WHERE o.state = 'present' AND NOT EXISTS (SELECT 1 FROM going g WHERE g.id = o.id)" \
	" GROUP BY o.id, o.rel_path ORDER BY o.id"

/* The other copies of the album, which stay: each folder recognized as a
 * second copy of it, or waiting to be recognized again as it (its Music
 * folder's name, its folder, stored). */
#define COPIES_SQL \
	"SELECT r.name, u.path FROM music_disk_unit u JOIN library_root r ON r.id = u.root_id" \
	" WHERE u.album_id = $1::bigint AND u.kind = 'album' AND u.gone_at IS NULL" \
	" AND ((u.state = 'sure' AND u.code = 'second_copy') OR (u.state = 'pending' AND u.asked_at IS NOT NULL))" \
	" ORDER BY u.id"

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	if (result == NULL || axis_db_result_is_null(result, row, column))
		return 0;
	axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
refuse(
	GError     **error,
	gint         code,
	const gchar *text
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, code, text);
	return FALSE;
}

void
axis_music_removal_free(AxisMusicRemoval *removal)
{
	if (removal == NULL)
		return;
	g_free(removal->title);
	g_free(removal->label);
	g_clear_pointer(&removal->names, g_ptr_array_unref);
	g_clear_pointer(&removal->folders, g_ptr_array_unref);
	g_clear_pointer(&removal->stay_names, g_ptr_array_unref);
	g_clear_pointer(&removal->copies, g_ptr_array_unref);
	g_free(removal->digest);
	g_free(removal);
}

/* The last part of a stored path, shown. */
static gchar *
name_shown(const gchar *stored)
{
	const gchar *slash = stored != NULL ? strrchr(stored, '/') : NULL;

	return axis_library_name_display(slash != NULL ? slash + 1 : stored != NULL ? stored : "");
}

/* The album @album_id on @conn (locked FOR UPDATE with @lock): its title id
 * (*@title_id 0 when Axis does not manage it), its title, its Music folder
 * and its own folder there (stored; %NULL for none). */
static gboolean
album_row(
	AxisDbConn  *conn,
	gint64       album_id,
	gboolean     lock,
	gint64      *title_id,
	gchar      **title,
	gint64      *root_id,
	gchar      **folder,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *album = int_text(album_id);
	const gchar *params[1];

	*title_id = 0;
	params[0] = album;
	if (!axis_db_conn_exec(conn, lock ? "SELECT a.title_id, t.title, a.root_id, a.folder FROM music_album a"
	        " JOIN meta_title t ON t.id = a.title_id WHERE a.id = $1::bigint FOR UPDATE OF a" :
	        "SELECT a.title_id, t.title, a.root_id, a.folder FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        " WHERE a.id = $1::bigint", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	*title_id = row_int(row, 0, 0);
	if (title != NULL)
		*title = g_strdup(axis_db_result_get_text(row, 0, 1) != NULL ? axis_db_result_get_text(row, 0, 1) : "");
	if (root_id != NULL)
		*root_id = row_int(row, 0, 2);
	if (folder != NULL)
		*folder = g_strdup(axis_db_result_get_text(row, 0, 3));
	return TRUE;
}

/*
 * What removing the album @album_id with its files does, read on @conn, into
 * @removal (its album, title, label and retention set by the caller): the
 * files that go and their folders, the files that stay, the files that go
 * with another name on their disk, whether an import or a download of the
 * album is open, its second copies, and the digest of what the page states:
 * the album's name, the recycle folder's time, the files and the copies.  *@going: (optional) GOING_SQL's rows, which
 * the action moves.  The page and the action both read it here, so that the
 * action does what the page said, or nothing.
 */
static gboolean
removal_read(
	AxisDbConn        *conn,
	AxisMusicRemoval  *removal,
	AxisDbResult     **going,
	GError           **error
){
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(AxisDbResult) staying = NULL;
	g_autoptr(AxisDbResult) open = NULL;
	g_autoptr(AxisDbResult) copies = NULL;
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *album = int_text(removal->album_id);
	GChecksum *sum;
	const gchar *params[1];
	guint i;

	params[0] = album;
	if (!axis_db_conn_exec(conn, GOING_SQL, 1, params, &files, error) ||
	    !axis_db_conn_exec(conn, STAYING_SQL, 1, params, &staying, error) ||
	    !axis_db_conn_exec(conn, COPIES_SQL, 1, params, &copies, error) ||
	    !axis_db_conn_exec(conn, AXIS_MUSIC_ALBUM_OPEN_SQL, 1, params, &open, error))
		return FALSE;
	removal->busy = row_int(open, 0, 0) > 0 || row_int(open, 0, 1) > 0;
	removal->names = g_ptr_array_new_with_free_func(g_free);
	removal->folders = g_ptr_array_new_with_free_func(g_free);
	removal->stay_names = g_ptr_array_new_with_free_func(g_free);
	removal->copies = g_ptr_array_new_with_free_func(g_free);
	sum = g_checksum_new(G_CHECKSUM_SHA256);
	{
		g_autofree gchar *line = g_strdup_printf("album:%s\nkept:%" G_GINT64_FORMAT "\n", removal->label,
			removal->retention_s);

		g_checksum_update(sum, (const guchar *)line, -1);
	}
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		const gchar *path = axis_db_result_get_text(files, i, 4);
		const gchar *dir = axis_db_result_get_text(files, i, 9);
		const gchar *root = axis_db_result_get_text(files, i, 8);
		g_autofree gchar *line = g_strdup_printf("go:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT
			":%" G_GINT64_FORMAT ":%s:%s\n", row_int(files, i, 0), row_int(files, i, 5), row_int(files, i, 6),
			row_int(files, i, 7), root != NULL ? root : "", path != NULL ? path : "");
		g_autofree gchar *key = g_strdup_printf("%" G_GINT64_FORMAT "/%s", row_int(files, i, 1), dir != NULL ? dir :
			"");

		g_checksum_update(sum, (const guchar *)line, -1);
		removal->files++;
		removal->top = removal->top || dir == NULL || dir[0] == '\0';
		removal->size += (guint64)MAX(row_int(files, i, 6), 0);
		if (row_int(files, i, 7) > 1)
			removal->linked++;
		g_ptr_array_add(removal->names, name_shown(path));
		if (!g_hash_table_contains(seen, key)) {
			g_autofree gchar *shown = axis_library_name_display(dir != NULL ? dir : "");

			g_hash_table_add(seen, g_steal_pointer(&key));
			g_ptr_array_add(removal->folders, shown[0] != '\0' ? g_strdup_printf("%s in %s", shown, root != NULL ?
				root : "its Music folder") : g_strdup_printf("the top of %s", root != NULL ? root :
				"its Music folder"));
		}
	}
	for (i = 0; i < axis_db_result_get_n_rows(staying); i++) {
		const gchar *path = axis_db_result_get_text(staying, i, 1);
		const gchar *below = axis_db_result_get_text(staying, i, 2);
		const gchar *slash = path != NULL ? strrchr(path, '/') : NULL;
		const gchar *name = slash != NULL ? slash + 1 : path != NULL ? path : "";
		g_autofree gchar *line = g_strdup_printf("stay:%" G_GINT64_FORMAT ":%s\n", row_int(staying, i, 0),
			path != NULL ? path : "");

		g_checksum_update(sum, (const guchar *)line, -1);
		removal->stay++;
		/* (As recognition tells an audio file: its folder is looked at
		 * again for these.) */
		if (axis_import_audio_extension(name, strlen(name)))
			removal->stay_audio++;
		g_ptr_array_add(removal->stay_names, axis_library_name_display(below != NULL ? below : name));
	}
	for (i = 0; i < axis_db_result_get_n_rows(copies); i++) {
		const gchar *root = axis_db_result_get_text(copies, i, 0);
		const gchar *path = axis_db_result_get_text(copies, i, 1);
		g_autofree gchar *line = g_strdup_printf("copy:%s:%s\n", root != NULL ? root : "", path != NULL ? path : "");
		g_autofree gchar *shown = axis_library_name_display(path != NULL ? path : "");

		g_checksum_update(sum, (const guchar *)line, -1);
		g_ptr_array_add(removal->copies, g_strdup_printf("%s in %s", shown, root != NULL ? root :
			"its Music folder"));
	}
	removal->digest = g_strdup(g_checksum_get_string(sum));
	g_checksum_free(sum);
	if (going != NULL)
		*going = g_steal_pointer(&files);
	return TRUE;
}

gboolean
axis_music_removal_read(
	AxisMusic          *self,
	gint64              album_id,
	AxisMusicRemoval  **removal,
	GError            **error
){
	g_autoptr(AxisMusicRemoval) out = g_new0(AxisMusicRemoval, 1);
	AxisDbConn *conn;
	gint64 title_id = 0;
	gboolean ok = FALSE;

	g_return_val_if_fail(self != NULL && removal != NULL, FALSE);

	*removal = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	out->album_id = album_id;
	out->retention_s = axis_music_recycle_retention(self);
	if (!album_row(conn, album_id, FALSE, &title_id, &out->title, NULL, NULL, error))
		goto done;
	if (title_id == 0) {
		ok = TRUE;
		goto done;
	}
	out->label = axis_music_label_of(conn, title_id, error);
	if (out->label == NULL || !removal_read(conn, out, NULL, error))
		goto done;
	*removal = g_steal_pointer(&out);
	ok = TRUE;

done:
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* The folder that the media servers are told of for a file that went from
 * @dir (stored, of the Music folder at @root, a path from the top of the
 * system): the album's own folder when @dir is in it (a disc's folder), else
 * @dir; %NULL for the top of a Music folder, which is never sent. */
static gchar *
told_folder(
	const gchar *root,
	const gchar *dir,
	const gchar *album_folder,
	gboolean     album_root
){
	g_autoptr(GString) bytes = NULL;
	const gchar *stored = dir;

	if (root == NULL || dir == NULL || dir[0] == '\0')
		return NULL;
	if (album_root && album_folder != NULL && (strcmp(dir, album_folder) == 0 ||
	    (g_str_has_prefix(dir, album_folder) && dir[strlen(album_folder)] == '/')))
		stored = album_folder;
	if (!axis_library_name_decode(stored, &bytes) || bytes->len == 0 || memchr(bytes->str, '\0', bytes->len) != NULL)
		return NULL;
	return g_strconcat(root, "/", bytes->str, NULL);
}

/* One file that goes, and what became of it. */
typedef struct
{
	AxisImportExisting  file;	/* its texts are the rows' own */
	gboolean            moved;	/* in the recycle folder */
	gboolean            unrecorded_at_move;	/* and its record could not be made then */
	gint64              recycle_row;
	gchar              *recycle_path;
} Going;

static void
going_clear(gpointer data)
{
	Going *g = data;

	g_free(g->recycle_path);
}

/* The files of GOING_SQL's rows, which must outlive them. */
static GArray *
going_of(AxisDbResult *files)
{
	GArray *going = g_array_new(FALSE, TRUE, sizeof(Going));
	guint i;

	g_array_set_clear_func(going, going_clear);
	g_array_set_size(going, axis_db_result_get_n_rows(files));
	for (i = 0; i < going->len; i++) {
		AxisImportExisting *file = &g_array_index(going, Going, i).file;

		file->library_file_id = row_int(files, i, 0);
		file->root_id = row_int(files, i, 1);
		file->volume_id = row_int(files, i, 2);
		file->root_path = (gchar *)axis_db_result_get_text(files, i, 3);
		file->rel_path = (gchar *)axis_db_result_get_text(files, i, 4);
		file->inode = row_int(files, i, 5);
		file->size = row_int(files, i, 6);
	}
	return going;
}

/* What went and what stays, for the album's history and the reply: "8 of
 * the 12 audio files of Copperfen Nights went to the recycle folder of their
 * disk, and the other 4 stay where they are. The album stays in Music, with
 * Get this album off, so that ...". */
static gchar *
went_words(
	const AxisMusicRecycled *done,
	const gchar             *of
){
	guint stay = done->going - MIN(done->going, done->moved);
	g_autofree gchar *rest = stay == 0 ? g_strdup("") : g_strdup_printf(", and the other %u %s", stay,
		stay == 1 ? "stays where it is" : "stay where they are");
	g_autofree gchar *what = stay > 0 ? g_strdup_printf("%u of the %u audio files of %s", done->moved, done->going,
		of) : done->going == 1 ? g_strdup_printf("The one audio file of %s", of) :
		g_strdup_printf("All %u audio files of %s", done->going, of);
	g_autofree gchar *later = done->unrecorded == 0 ? g_strdup("") : g_strdup_printf(" The record of %u of them could "
		"not be made, so the library still lists %s for now: the cleanup job finishes that by itself within the hour.",
		done->unrecorded, done->unrecorded == 1 ? "it" : "them");

	return g_strdup_printf("%s went to the recycle folder of %s disk%s. The album stays in Music, with Get this album "
		"off, so that Axis does not download the songs that went again.%s", what, done->going == 1 ? "its" : "their",
		rest, later);
}

/* The album, locked in a transaction begun on @conn, and what removing it
 * with its files does (@plan, its files in *@files): refused, nothing
 * changed, unless it is what @digest says and can be done now. */
static gboolean
plan_locked(
	AxisMusic         *self,
	AxisDbConn        *conn,
	const gchar       *digest,
	AxisMusicRemoval  *plan,
	AxisDbResult     **files,
	gint64            *title_id,
	gint64            *root_id,
	gchar            **folder,
	GError           **error
){
	plan->retention_s = axis_music_recycle_retention(self);
	if (!axis_db_conn_begin(conn, error) ||
	    !album_row(conn, plan->album_id, TRUE, title_id, &plan->title, root_id, folder, error))
		return FALSE;
	if (*title_id == 0)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "Axis no longer manages this album");
	plan->label = axis_music_label_of(conn, *title_id, error);
	if (plan->label == NULL || !removal_read(conn, plan, files, error))
		return FALSE;
	if (plan->busy)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "an import or a download of this album is open, and it may be "
			"filing files into the album's folder. Let it finish, or dismiss it, then remove the album with its "
			"files. Remove, which keeps the files, works now");
	/* (What the page said: these files go, for this long, and these stay.) */
	if (digest == NULL || strcmp(digest, plan->digest) != 0)
		return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "what removing this album with its files does changed since "
			"this page was drawn, so nothing was moved. Read what it does now, and confirm again");
	if (plan->files == 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Axis has no file of this album in a library, so there is "
			"nothing to recycle. Remove does the same");
	if (plan->linked > 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "a file of this album has another name on its disk (a hard "
			"link, as a download that still seeds has), and Axis moves no such file, so nothing was moved. Remove, "
			"which keeps the files, works now");
	return TRUE;
}

/* Each file looked at on the disk before the first one moves.  One that is
 * not where the index has it (it, or a folder on its way, deleted or
 * renamed): not found, and nothing is said to be gone.  Refused, nothing
 * changed, when one is not there or cannot be moved now. */
static gboolean
all_there(
	AxisMusic               *self,
	const AxisMusicRemoval  *plan,
	const GArray            *going,
	GError                 **error
){
	g_autoptr(GPtrArray) missing = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *names = NULL;
	guint i;

	for (i = 0; i < going->len; i++) {
		const Going *g = &g_array_index(going, Going, i);
		g_autoptr(GError) local = NULL;

		if (axis_import_look_duplicate(self->import, &g->file, &local))
			continue;
		if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
			g_ptr_array_add(missing, name_shown(g->file.rel_path));
			continue;
		}
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "nothing went to the recycle folder, and the "
			"album stays in Music: %c%s", g_ascii_tolower(local->message[0]), local->message + 1);
		return FALSE;
	}
	if (missing->len == 0)
		return TRUE;
	names = axis_music_names_said(missing, NAMES_SHOWN);
	g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "%u of the %u audio files of %s %s not found where "
		"Axis recorded %s: %s. A file or its folder may have been renamed, moved or deleted since the last scan. "
		"Nothing was moved, and the album stays in Music. Let Axis look at the disk again first: scan the library, "
		"then open this page again", missing->len, going->len, plan->title, missing->len == 1 ? "was" : "were",
		missing->len == 1 ? "it" : "them", names);
	return FALSE;
}

/* "Get this album" of the album, on @conn's transaction: off (*@was_on:
 * whether it was on), or on again; its history says why. */
static gboolean
switch_to(
	AxisDbConn              *conn,
	const AxisMusicRemoval  *plan,
	gint64                   title_id,
	gboolean                 on,
	const gchar             *user,
	gboolean                *changed,
	GError                 **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *album = int_text(plan->album_id);
	const gchar *params[2];

	params[0] = album;
	params[1] = on ? "true" : "false";
	if (!axis_db_conn_exec(conn, "UPDATE music_album SET get_missing = $2::boolean, updated_at = now()"
	        " WHERE id = $1::bigint AND get_missing <> $2::boolean RETURNING id", 2, params, &row, error))
		return FALSE;
	*changed = axis_db_result_get_n_rows(row) > 0;
	return !*changed || axis_music_store_event(conn, plan->album_id, title_id, plan->label, "changed", on ?
		"Get this album is on again: Remove and recycle its files moved nothing." : "Get this album was switched off "
		"by Remove and recycle its files, before it moves the first file, so that Axis does not download the songs "
		"again.", user, 0, 0, error);
}

/* Nothing moved after the switch was turned off: on again, on a connection
 * of its own (the action's may be lost).  %FALSE when it stays off. */
static gboolean
switch_back(
	AxisMusic               *self,
	const AxisMusicRemoval  *plan,
	gint64                   title_id,
	const gchar             *user
){
	g_autoptr(GError) local = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, &local);
	gboolean changed = FALSE;
	gboolean ok;

	ok = conn != NULL && axis_db_conn_begin(conn, &local) &&
		switch_to(conn, plan, title_id, TRUE, user, &changed, &local) && axis_db_conn_commit(conn, &local);
	if (conn != NULL) {
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
	}
	if (!ok)
		g_warning("music: Get this album of album %" G_GINT64_FORMAT " could not be switched on again: %s",
			plan->album_id, local != NULL ? local->message : "unknown");
	return ok;
}

/* The action's transaction is over without its commit, after files moved:
 * the records it held of them went with it.  Each is made again, on a
 * connection of its own, as Duplicates makes them again; one that cannot be
 * is the cleanup job's to finish. */
static void
record_again(
	AxisMusic               *self,
	const AxisMusicRemoval  *plan,
	GArray                  *going,
	const gchar             *user,
	AxisMusicRecycled       *done
){
	guint i;

	done->unrecorded = 0;
	for (i = 0; i < going->len; i++) {
		Going *g = &g_array_index(going, Going, i);
		g_autoptr(GError) local = NULL;

		if (!g->moved)
			continue;
		if (!axis_import_record_duplicate(self->import, NULL, g->recycle_row, g->recycle_path, &g->file, plan->label,
		        user, &local)) {
			done->unrecorded++;
			g_warning("music: a file of album %" G_GINT64_FORMAT " is in the recycle folder, and its record could not "
				"be made (the cleanup finishes it): %s", plan->album_id, local != NULL ? local->message : "unknown");
		}
	}
}

/* Whether Music no longer has the album, as far as the database can be
 * asked. */
static gboolean
is_removed(
	AxisMusic *self,
	gint64     album_id
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *album = int_text(album_id);
	const gchar *params[1];

	params[0] = album;
	return axis_db_pool_exec(self->pool, "SELECT 1 FROM music_album WHERE id = $1::bigint", 1, params, &row, NULL) &&
		axis_db_result_get_n_rows(row) == 0;
}

/* The album's history told of @text on a connection of its own. */
static void
tell_history(
	AxisMusic               *self,
	const AxisMusicRemoval  *plan,
	gint64                   title_id,
	const gchar             *text,
	const gchar             *user
){
	g_autoptr(GError) local = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, &local);

	if (conn == NULL || !axis_music_store_event(conn, plan->album_id, title_id, plan->label, "copy_deleted", text, user,
	        0, 0, &local))
		g_warning("music: the history of album %" G_GINT64_FORMAT " could not be written after files of it went to the "
			"recycle folder (%s). The event: %s", plan->album_id, local != NULL ? local->message : "unknown", text);
	if (conn != NULL)
		axis_db_pool_release(self->pool, conn);
}

/* The media servers, once for each folder files went from (best effort:
 * their own scan finds it otherwise). */
static void
tell_servers(
	AxisMusic     *self,
	AxisDbResult  *files,
	const GArray  *going,
	const gchar   *folder,
	gint64         root_id
){
	g_autoptr(GHashTable) told = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	GHashTableIter iter;
	gpointer where;
	guint i;

	for (i = 0; i < going->len; i++) {
		const Going *g = &g_array_index(going, Going, i);
		gchar *path = g->moved ? told_folder(axis_db_result_get_text(files, i, 10), axis_db_result_get_text(files, i, 9),
			folder, g->file.root_id == root_id) : NULL;

		if (path != NULL)
			g_hash_table_add(told, path);
	}
	g_hash_table_iter_init(&iter, told);
	while (g_hash_table_iter_next(&iter, &where, NULL)) {
		g_autoptr(GError) servers = NULL;

		if (!axis_compat_notify_record(self->pool, self->settings, where, AXIS_COMPAT_CHANGE_MODIFIED, &servers))
			g_warning("music: the media servers could not be told which folder changed (they find it when they scan): "
				"%s", servers != NULL ? servers->message : "unknown");
	}
}

/* The files moved one at a time, in the page's order, their records on
 * @conn's transaction.  Stops at the first that could not be moved, or
 * whose record could not be made (@error says that the cleanup job
 * finishes it). */
static gboolean
move_files(
	AxisMusic               *self,
	AxisDbConn              *conn,
	const AxisMusicRemoval  *plan,
	GArray                  *going,
	const gchar             *user,
	AxisMusicRecycled       *done,
	GError                 **error
){
	guint i;

	for (i = 0; i < going->len; i++) {
		Going *g = &g_array_index(going, Going, i);
		/* (No owner recorded, as Delete this copy records none: a file put
		 * back from Recycled duplicates comes back as a file of no album.) */
		gboolean ok = axis_import_retire_duplicate(self->import, conn, &g->file, plan->label, user, NULL, 0, NULL,
			&g->recycle_row, &g->recycle_path, &g->moved, error);

		if (g->moved)
			done->moved++;
		if (!ok) {
			g->unrecorded_at_move = g->moved;
			return FALSE;
		}
	}
	return TRUE;
}

gboolean
axis_music_remove_and_recycle(
	AxisMusic          *self,
	gint64              album_id,
	const gchar        *digest,
	const gchar        *user,
	AxisMusicRecycled  *done,
	GError            **error
){
	g_autoptr(AxisMusicRemoval) first = g_new0(AxisMusicRemoval, 1);
	g_autoptr(AxisMusicRemoval) plan = g_new0(AxisMusicRemoval, 1);
	g_autoptr(AxisDbResult) looked = NULL;
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(GArray) going = NULL;
	g_autoptr(GError) stopped = NULL;
	g_autoptr(GError) lost = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *words = NULL;
	const gchar *params[1];
	AxisDbConn *conn;
	gint64 title_id = 0;
	gint64 root_id = 0;
	gboolean was_on = FALSE;
	gboolean ok = FALSE;

	g_return_val_if_fail(self != NULL && done != NULL, FALSE);

	memset(done, 0, sizeof(*done));
	if (self->import == NULL)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "the import of music is not running, and only the import "
			"moves files into the recycle folder");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = album;
	first->album_id = album_id;
	plan->album_id = album_id;
	/* First, with nothing moved: what the page said, each file at its place,
	 * and "Get this album" off, committed. */
	if (!plan_locked(self, conn, digest, first, &looked, &title_id, NULL, NULL, error))
		goto out;
	going = going_of(looked);
	if (!all_there(self, first, going, error) ||
	    !switch_to(conn, first, title_id, FALSE, user, &was_on, error) || !axis_db_conn_commit(conn, error))
		goto out;
	/* Then the files, in a transaction that holds the album again, and only
	 * if all is still as it was.  (The links of its songs held, as the import
	 * holds them.) */
	g_clear_pointer(&going, g_array_unref);
	if (!plan_locked(self, conn, digest, plan, &files, &title_id, &root_id, &folder, error) ||
	    !axis_db_conn_exec(conn, "SELECT f.id FROM music_file f WHERE f.album_id = $1::bigint FOR UPDATE", 1, params,
	        NULL, error))
		goto nothing;
	going = going_of(files);
	done->going = plan->files;
	done->retention_s = plan->retention_s;
	(void)move_files(self, conn, plan, going, user, done, &stopped);
	if (stopped != NULL && done->moved == 0) {
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "nothing went to the recycle folder, and the "
			"album stays in Music: %c%s", g_ascii_tolower(stopped->message[0]), stopped->message + 1);
		goto nothing;
	}
	if (stopped == NULL) {
		/* Every file went: the album is removed, as Remove removes it, with
		 * what became of its files. */
		text = g_strdup_printf("Removed from Music with its files: %u audio file%s went to the recycle folder of %s "
			"disk. Its details stay known.", done->moved, done->moved == 1 ? "" : "s", done->moved == 1 ? "its" :
			"their");
		done->removed = axis_music_remove_on(conn, album_id, title_id, plan->label, text, user, &lost) &&
			axis_music_artists_settle(conn, &lost) && axis_db_conn_commit(conn, &lost);
	} else {
		/* Stopped part-way: the album stays, and its history says what went
		 * and why. */
		words = went_words(done, "this album");
		text = g_strdup_printf("Remove and recycle its files stopped part-way: %s Axis stopped there: %c%s", words,
			g_ascii_tolower(stopped->message[0]), stopped->message + 1);
		if (axis_music_store_event(conn, album_id, title_id, plan->label, "copy_deleted", text, user, 0, 0, &lost))
			(void)axis_db_conn_commit(conn, &lost);
	}
	if (lost != NULL) {
		/* The files went, whatever became of the transaction: their records
		 * again, and the history, on connections of their own (the album's
		 * lock goes first). */
		axis_db_conn_rollback(conn, NULL);
		record_again(self, plan, going, user, done);
		if (stopped == NULL && is_removed(self, album_id)) {
			/* (Only the answer to the commit was lost.) */
			done->removed = TRUE;
			goto told;
		}
		/* (Stopped because the database went: said once, below.) */
		if (g_array_index(going, Going, done->moved - 1).unrecorded_at_move)
			g_clear_error(&stopped);
		g_free(words);
		words = went_words(done, "this album");
		g_free(text);
		text = g_strdup_printf("Remove and recycle its files could not be finished: %s The database failed before the "
			"album was removed: %s", words, lost->message);
		tell_history(self, plan, title_id, text, user);
	}
told:
	tell_servers(self, files, going, folder, root_id);
	if (done->removed) {
		g_message("music: album %" G_GINT64_FORMAT " removed with its files by %s: %u to the recycle folder", album_id,
			user != NULL ? user : "Axis", done->moved);
		ok = TRUE;
		goto out;
	}
	/* (What went, what stays, and why Axis stopped.) */
	g_free(words);
	words = went_words(done, plan->title);
	if (stopped != NULL)
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "%s Axis stopped there: %c%s", words,
			g_ascii_tolower(stopped->message[0]), stopped->message + 1);
	else
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "%s The database failed before the album was "
			"removed (%s). To remove it, select Remove on its page", words, lost->message);
	goto out;

nothing:
	/* Nothing moved, so the album is as it was. */
	axis_db_conn_rollback(conn, NULL);
	if (was_on && !switch_back(self, first, title_id, user) && error != NULL && *error != NULL) {
		g_autoptr(GError) why = g_steal_pointer(error);

		g_set_error(error, why->domain, why->code, "%s%s Get this album is off now, and could not be switched on "
			"again: switch it on on the album's page", why->message, g_str_has_suffix(why->message, ".") ? "" : ".");
	}
out:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── The page, and the post ─────────────────────────────────────── */

typedef struct
{
	gint64             album_id;
	gchar             *digest;	/* the post's */
	gchar             *user;
	gboolean           post;
	AxisMusicRemoval  *removal;	/* the page's; after a refused post, as it is now */
	AxisMusicRecycled  done;
	GError            *error;
} RemoveWork;

static void
remove_work_free(gpointer data)
{
	RemoveWork *work = data;

	g_free(work->digest);
	g_free(work->user);
	g_clear_pointer(&work->removal, axis_music_removal_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
remove_run(
	AxisMusic *self,
	gpointer   data
){
	RemoveWork *work = data;

	if (!work->post) {
		(void)axis_music_removal_read(self, work->album_id, &work->removal, &work->error);
		return;
	}
	/* Refused because the files changed: the page again, as it is now. */
	if (!axis_music_remove_and_recycle(self, work->album_id, work->digest, work->user, &work->done, &work->error) &&
	    g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
		(void)axis_music_removal_read(self, work->album_id, &work->removal, NULL);
}

static gchar *
album_href(gint64 id)
{
	return g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, id);
}

/* The confirmation: what happens, exactly.  @changed: shown again after a
 * post that was refused because the files changed since. */
static HtmxResponse *
confirm_page(
	HtmxRequest             *request,
	const AxisMusicRemoval  *r,
	gboolean                 changed
){
	static const gchar title[] = "Remove this album and recycle its files?";
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *back = album_href(r->album_id);
	g_autofree gchar *action = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT "/remove-files", r->album_id);
	g_autofree gchar *kept = axis_music_kept_for(r->retention_s);
	g_autofree gchar *names = axis_music_names_said(r->names, NAMES_SHOWN);
	g_autofree gchar *folders = axis_music_names_said(r->folders, FOLDERS_SHOWN);
	g_autofree gchar *size = axis_size_format(r->size);
	g_autofree gchar *what = NULL;
	g_autofree gchar *list = NULL;
	g_autofree gchar *stays = NULL;
	g_autofree gchar *removed = NULL;
	g_autoptr(GString) again = g_string_new(NULL);
	HtmxNode *card = axis_web_storage_card("What happens");
	gboolean can = !r->busy && r->linked == 0 && r->files > 0;
	guint n = r->files;
	HtmxResponse *response;

	{
		HtmxHeading *h1 = htmx_h1_new();

		htmx_node_set_text_content(HTMX_NODE(h1), title);
		ADD(content, h1);
	}
	if (changed)
		ADD(content, axis_web_storage_text("notice notice-warning", "What removing this album with its files does "
			"changed since this page was drawn, so nothing was moved and the album is still in Music. This is what it "
			"does now. Read it again, and confirm if you still want it."));
	if (n == 0) {
		ADD(card, axis_web_storage_text(NULL, "Axis has no file of this album in a library, so there is nothing to "
			"recycle. Remove, on the page before, removes the album from Music and does the same."));
	} else {
		/* How many files, of which album, where they go, and for how long. */
		what = r->retention_s == 0 ? g_strdup_printf("Axis moves the %u audio file%s of %s (%s), from %s, to the "
			"recycle folder of %s disk, which keeps nothing now (import.recycle_retention is 0), so %s %s deleted "
			"for good at its next cleanup.", n, n == 1 ? "" : "s", r->label, size, folders, n == 1 ? "its" : "their",
			n == 1 ? "it" : "they", n == 1 ? "is" : "are") :
			g_strdup_printf("Axis moves the %u audio file%s of %s (%s), from %s, to the recycle folder of %s disk "
			"(.axis-recycle at its top). It keeps %s there for %s, then deletes %s for good. Until then, an "
			"administrator can put %s back from Recycled duplicates, as %s of no album.", n, n == 1 ? "" : "s",
			r->label, size, folders, n == 1 ? "its" : "their", n == 1 ? "it" : "them", kept, n == 1 ? "it" : "them",
			n == 1 ? "it" : "them", n == 1 ? "a file" : "files");
		ADD(card, axis_web_storage_text(NULL, what));
		list = g_strdup_printf("The file%s: %s.", n == 1 ? "" : "s", names);
		ADD(card, axis_web_storage_text(NULL, list));
		/* What stays: only the files Axis linked to the album's songs go. */
		if (r->stay > 0) {
			g_autofree gchar *others = axis_music_names_said(r->stay_names, NAMES_SHOWN);

			stays = g_strdup_printf("%u other file%s in %s stay%s where %s %s, because Axis did not link %s to this "
				"album's songs: %s. Axis moves only the files it linked to this album's songs, and the folder stays.",
				r->stay, r->stay == 1 ? "" : "s", r->folders->len == 1 ? "that folder" : "those folders",
				r->stay == 1 ? "s" : "", r->stay == 1 ? "it" : "they", r->stay == 1 ? "is" : "are",
				r->stay == 1 ? "it" : "them", others);
		} else {
			/* (Of the top of a Music folder, the folders below it were not
			 * looked at: "right in".) */
			stays = g_strdup_printf("Axis moves only the files it linked to this album's songs. As of its last scan, "
				"Axis knows of no other file %s %s, and the folder stays, even when it is left empty.", r->top ?
				"right in" : "in", r->folders->len == 1 ? "that folder" : "those folders");
		}
		ADD(card, axis_web_storage_text(NULL, stays));
	}
	removed = g_strdup_printf("%s is removed from Music, as Remove removes it: Axis stops looking after it, its "
		"details stay known, its history keeps its name, and no follow of an artist adds it again.", r->title);
	ADD(card, axis_web_storage_text(NULL, removed));
	/* When recognition adds it again: by songs of it that stay in the
	 * folder, by a second copy, by a file put back.  It is added with its
	 * switch off (link_unit()), so nothing is downloaded. */
	if (n > 0 && r->stay_audio > 0)
		g_string_append_printf(again, "%u of the files that stay %s. At the next scan Axis looks at %s folder again, "
			"and if it recognizes %s as this album, it adds the album to Music again. ", r->stay_audio,
			r->stay_audio == 1 ? "is an audio file" : "are audio files", r->stay_audio == 1 ? "its" : "their",
			r->stay_audio == 1 ? "it" : "them");
	if (n > 0 && r->copies->len > 0) {
		g_autofree gchar *where = axis_music_names_said(r->copies, FOLDERS_SHOWN);

		g_string_append_printf(again, "%s of this album stay%s, in %s. When Axis recognizes %s again, for example after "
			"a file there changes, it adds the album to Music again. ", r->copies->len == 1 ? "A second copy" :
			"Other copies", r->copies->len == 1 ? "s" : "", where, r->copies->len == 1 ? "that folder" :
			"one of those folders");
	}
	if (n > 0 && r->retention_s > 0)
		g_string_append(again, "When a file is put back from Recycled duplicates, Axis looks at its folder again, and "
			"may add the album to Music again. ");
	if (again->len > 0) {
		g_string_append(again, "An album added in one of these ways has Get this album off, so Axis downloads nothing "
			"for it.");
		ADD(card, axis_web_storage_text(NULL, again->str));
	}
	if (n > 0)
		ADD(card, axis_web_storage_text(NULL, "Before the first file moves, Axis switches Get this album off, so that "
			"it never downloads these songs again if it has to stop part-way. If a file cannot be moved, Axis stops "
			"there: the files it moved are in the recycle folder, the album stays in Music with the rest, and its "
			"history says what happened. If a file is not where Axis recorded it, nothing is moved."));
	/* Why it cannot be done now, when it cannot. */
	if (r->busy)
		ADD(card, axis_web_storage_text("notice notice-warning", "Axis cannot do this now: an import or a download of "
			"this album is open, and it may be filing files into the album's folder. Let it finish, or dismiss it on "
			"the album's page, then come back. Remove, which keeps the files, works now."));
	else if (r->linked > 0) {
		g_autofree gchar *linked = g_strdup_printf("Axis cannot do this now: %u of these files %s another name on "
			"%s disk (a hard link, as a download that still seeds has), and Axis moves no such file. Remove, which "
			"keeps the files, works now.", r->linked, r->linked == 1 ? "has" : "have", r->linked == 1 ? "its" :
			"their");

		ADD(card, axis_web_storage_text("notice notice-warning", linked));
	}
	ADD(content, card);
	{
		AxisWebActionRow *row = axis_web_action_row_new(request);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Keep the album and its files");
		if (can) {
			HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, action, r->retention_s == 0 ?
				"Remove and delete its files for good" : "Remove and recycle its files");

			axis_web_auth_add(form, axis_web_auth_hidden("confirm", "yes"));
			axis_web_auth_add(form, axis_web_auth_hidden("digest", r->digest));
		}
		ADD(content, axis_web_action_row_end(row));
	}
	response = axis_web_page_respond(request, title, HTMX_NODE(content));
	if (changed)
		htmx_response_set_status(response, 409);
	return response;
}

static HtmxResponse *
remove_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	RemoveWork *work = data;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;
		guint status;

		if (work->post && g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED) &&
		    work->removal != NULL)
			return confirm_page(request, work->removal, TRUE);
		if (work->error->domain != AXIS_MUSIC_ERROR)
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
			g_str_has_suffix(work->error->message, ".") ? "" : ".");
		status = work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ? 404 : work->error->code == AXIS_MUSIC_ERROR_INVALID ?
			400 : 409;
		/* (Stopped part-way: the message says what went and what stays.) */
		return axis_web_error_respond(request, status, work->post && work->done.moved > 0 ? "Partly recycled" :
			"Not removed", message);
	}
	if (work->post) {
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT " removed, its files into the recycle folder (%u "
			"files)", work->album_id, work->done.moved);
		return axis_web_place_redirect(request, "/music", work->done.retention_s == 0 ? "removed-deleted" :
			"removed-recycled", NULL);
	}
	if (work->removal == NULL)
		return axis_web_error_respond(request, 404, "Not found", "There is no such album in Music.");
	return confirm_page(request, work->removal, FALSE);
}

static gint64
album_of(GHashTable *params)
{
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "id") : NULL;
	guint64 value = 0;

	if (text == NULL || strlen(text) > 18 || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &value, NULL))
		return 0;
	return (gint64)value;
}

static HtmxResponse *
handle_page(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	gint64 id = album_of(params);
	RemoveWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(RemoveWork, 1);
	work->album_id = id;
	return axis_music_web_dispatch(user_data, request, remove_run, remove_done, work, remove_work_free);
}

static HtmxResponse *
handle_post(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *digest = htmx_request_get_form_value(request, "digest");
	gint64 id = album_of(params);
	RemoveWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (!axis_web_storage_form_yes(request, "confirm") || digest == NULL || strlen(digest) != 64)
		return axis_web_error_respond(request, 400, "Not removed", "Removing an album with its files is confirmed on "
			"the page that says what it does.");
	work = g_new0(RemoveWork, 1);
	work->album_id = id;
	work->post = TRUE;
	work->digest = g_strdup(digest);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, remove_run, remove_done, work, remove_work_free);
}

void
axis_music_remove_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/albums/:id/remove-files", AXIS_WEB_ROUTE_ADMIN, handle_page,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/albums/:id/remove-files", AXIS_WEB_ROUTE_ADMIN, handle_post,
		self);
}
