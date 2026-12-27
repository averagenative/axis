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
 * their disk, whether an import or a download of the album is open, and a
 * digest of the files.  The page carries the digest; the action takes the
 * album's lock, reads it all again on its own transaction, and refuses when
 * the digest differs ("This album's files changed since this page was
 * drawn") before it moves anything.
 *
 * The move is axis_import_retire_duplicate(), the one way a person's
 * removal of a duplicate moves a file into the recycle folder (Duplicates
 * and Delete this copy use it): a recycle row first, a rename that never
 * replaces a name and never leaves the disk, through the volume's write
 * guard, then the record on the album's transaction.  The files go one at a
 * time, in the order of the page, with the links of the album's songs held
 * as the import holds them.  A file that is not on the disk any more is
 * gone already, which is not a failure.  A file that cannot be moved stops
 * the run there: what went stays in the recycle folder, the album stays in
 * Music with the rest of its songs, and its history and the reply ("Partly
 * recycled") say what went, what stays and why.  When nothing failed, the
 * album is removed as Remove removes it (axis_music_remove_on()), in the
 * transaction that records the files' going.  After the commit the media
 * servers are told once of each folder that files went from.  A person did
 * it, so it makes no notice.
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
 * a file that goes, or in the album's own folder (id, stored path). */
#define STAYING_SQL \
	"WITH going AS (SELECT lf.id, lf.root_id, " DIR_OF("lf.rel_path") " AS dir FROM music_file f" \
	"  JOIN library_file lf ON lf.id = f.file_id WHERE f.album_id = $1::bigint AND lf.state = 'present')," \
	" dirs AS (SELECT DISTINCT root_id, dir FROM going UNION SELECT a.root_id, a.folder FROM music_album a" \
	"  WHERE a.id = $1::bigint AND a.root_id IS NOT NULL AND a.folder IS NOT NULL)" \
	" SELECT o.id, o.rel_path FROM library_file o JOIN dirs d ON d.root_id = o.root_id" \
	"  AND " DIR_OF("o.rel_path") " = d.dir WHERE o.state = 'present'" \
	"  AND NOT EXISTS (SELECT 1 FROM going g WHERE g.id = o.id) ORDER BY o.id"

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
 * @removal (its album, title and label set by the caller): the files that
 * go and their folders, the files that stay, the files that go with another
 * name on their disk, whether an import or a download of the album is open,
 * and the digest of the files.  *@going: (optional) GOING_SQL's rows, which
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
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *album = int_text(removal->album_id);
	GChecksum *sum;
	const gchar *params[1];
	guint i;

	params[0] = album;
	if (!axis_db_conn_exec(conn, GOING_SQL, 1, params, &files, error) ||
	    !axis_db_conn_exec(conn, STAYING_SQL, 1, params, &staying, error) ||
	    !axis_db_conn_exec(conn, AXIS_MUSIC_ALBUM_OPEN_SQL, 1, params, &open, error))
		return FALSE;
	removal->busy = row_int(open, 0, 0) > 0 || row_int(open, 0, 1) > 0;
	removal->names = g_ptr_array_new_with_free_func(g_free);
	removal->folders = g_ptr_array_new_with_free_func(g_free);
	removal->stay_names = g_ptr_array_new_with_free_func(g_free);
	sum = g_checksum_new(G_CHECKSUM_SHA256);
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		const gchar *path = axis_db_result_get_text(files, i, 4);
		const gchar *dir = axis_db_result_get_text(files, i, 9);
		const gchar *root = axis_db_result_get_text(files, i, 8);
		g_autofree gchar *line = g_strdup_printf("go:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT
			":%" G_GINT64_FORMAT ":%s\n", row_int(files, i, 0), row_int(files, i, 5), row_int(files, i, 6),
			row_int(files, i, 7), path != NULL ? path : "");
		g_autofree gchar *key = g_strdup_printf("%" G_GINT64_FORMAT "/%s", row_int(files, i, 1), dir != NULL ? dir :
			"");

		g_checksum_update(sum, (const guchar *)line, -1);
		removal->files++;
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
		g_autofree gchar *line = g_strdup_printf("stay:%" G_GINT64_FORMAT "\n", row_int(staying, i, 0));

		g_checksum_update(sum, (const guchar *)line, -1);
		removal->stay++;
		g_ptr_array_add(removal->stay_names, name_shown(axis_db_result_get_text(staying, i, 1)));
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

/* What a run that stopped part-way did, for the album's history and the
 * reply: "8 of the 12 audio files of Copperfen Nights went ..., and the
 * other 4 stay where they are. ... Axis stopped there: why". */
static gchar *
stopped_words(
	const AxisMusicRecycled  *done,
	const gchar              *of,
	const GError             *why
){
	guint stay = done->going - MIN(done->going, done->moved + done->gone);
	g_autofree gchar *gone = done->gone == 0 ? g_strdup("") : g_strdup_printf(", %u %s not on the disk any more",
		done->gone, done->gone == 1 ? "was" : "were");

	return g_strdup_printf("%u of the %u audio files of %s went to the recycle folder of their disk%s, and the other "
		"%u %s. The album stays in Music. Axis stopped there: %c%s", done->moved, done->going, of, gone, stay,
		stay == 1 ? "stays where it is" : "stay where they are", g_ascii_tolower(why->message[0]), why->message + 1);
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
	g_autoptr(AxisMusicRemoval) plan = g_new0(AxisMusicRemoval, 1);
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(GHashTable) told = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[1];
	GError *local = NULL;
	AxisDbConn *conn;
	gint64 title_id = 0;
	gint64 root_id = 0;
	gboolean ok = FALSE;
	guint i;

	g_return_val_if_fail(self != NULL && done != NULL, FALSE);

	memset(done, 0, sizeof(*done));
	if (self->import == NULL)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "the import of music is not running, and only the import "
			"moves files into the recycle folder");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = album;
	plan->album_id = album_id;
	if (!axis_db_conn_begin(conn, error) ||
	    !album_row(conn, album_id, TRUE, &title_id, &plan->title, &root_id, &folder, error))
		goto out;
	if (title_id == 0) {
		refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "Axis no longer manages this album");
		goto out;
	}
	plan->label = axis_music_label_of(conn, title_id, error);
	if (plan->label == NULL || !removal_read(conn, plan, &files, error))
		goto out;
	if (plan->busy) {
		refuse(error, AXIS_MUSIC_ERROR_REFUSED, "an import or a download of this album is open, and it may be "
			"filing files into the album's folder. Let it finish, or dismiss it, then remove the album with its "
			"files. Remove, which keeps the files, works now");
		goto out;
	}
	/* (What the page said: these files go, and these stay.) */
	if (digest == NULL || strcmp(digest, plan->digest) != 0) {
		refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "this album's files changed since this page was drawn, so nothing "
			"was moved. Read what removing it with its files does now, and confirm again");
		goto out;
	}
	if (plan->files == 0) {
		refuse(error, AXIS_MUSIC_ERROR_REFUSED, "Axis has no file of this album in a library, so there is nothing "
			"to recycle. Remove does the same");
		goto out;
	}
	if (plan->linked > 0) {
		refuse(error, AXIS_MUSIC_ERROR_REFUSED, "a file of this album has another name on its disk (a hard link, as "
			"a download that still seeds has), and Axis moves no such file, so nothing was moved. Remove, which "
			"keeps the files, works now");
		goto out;
	}
	/* (The links of its songs held, as the import holds them.) */
	if (!axis_db_conn_exec(conn, "SELECT f.id FROM music_file f WHERE f.album_id = $1::bigint FOR UPDATE", 1, params,
	        NULL, error))
		goto out;
	done->going = plan->files;
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		AxisImportExisting existing;
		gboolean one = FALSE;

		memset(&existing, 0, sizeof(existing));
		existing.library_file_id = row_int(files, i, 0);
		existing.root_id = row_int(files, i, 1);
		existing.volume_id = row_int(files, i, 2);
		existing.root_path = (gchar *)axis_db_result_get_text(files, i, 3);
		existing.rel_path = (gchar *)axis_db_result_get_text(files, i, 4);
		existing.inode = row_int(files, i, 5);
		existing.size = row_int(files, i, 6);
		/* (No owner recorded, as Delete this copy records none: a file put
		 * back from Recycled duplicates comes back as a file of no album.) */
		if (!axis_import_retire_duplicate(self->import, conn, &existing, plan->label, user, NULL, 0, NULL, NULL, NULL,
		        &one, &local)) {
			/* Not there any more: gone already, nothing to move. */
			if (!one && g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
				done->gone++;
				g_clear_error(&local);
				continue;
			}
			if (one)
				done->moved++;
			break;
		}
		done->moved++;
		{
			gchar *where = told_folder(axis_db_result_get_text(files, i, 10), axis_db_result_get_text(files, i, 9),
				folder, existing.root_id == root_id);

			if (where != NULL)
				g_hash_table_add(told, where);
		}
	}
	if (local == NULL) {
		/* Every file went or was gone: the album is removed, as Remove
		 * removes it, with what became of its files. */
		g_autofree gchar *gone = done->gone == 0 ? g_strdup("") : done->moved == 0 ?
			g_strdup_printf("its %u audio file%s %s not on the disk any more, so none went to the recycle folder",
			done->gone, done->gone == 1 ? "" : "s", done->gone == 1 ? "was" : "were") :
			g_strdup_printf(", and %u %s not on the disk any more", done->gone, done->gone == 1 ? "was" : "were");

		text = done->moved > 0 ? g_strdup_printf("Removed from Music with its files: %u audio file%s went to the "
			"recycle folder of %s disk%s. Its details stay known.", done->moved, done->moved == 1 ? "" : "s",
			done->moved == 1 ? "its" : "their", gone) :
			g_strdup_printf("Removed from Music with its files: %s. Its details stay known.", gone);
		if (!axis_music_remove_on(conn, album_id, title_id, plan->label, text, user, error) ||
		    !axis_music_artists_settle(conn, error))
			goto out;
		done->removed = TRUE;
	} else if (done->moved > 0) {
		/* Stopped part-way: the album stays, and its history says what went
		 * and why. */
		g_autofree gchar *words = stopped_words(done, "this album", local);

		text = g_strdup_printf("Remove and recycle its files stopped part-way: %s", words);
		if (!axis_music_store_event(conn, album_id, title_id, plan->label, "copy_deleted", text, user, 0, 0, error))
			goto out;
	}
	if (!axis_db_conn_commit(conn, error))
		goto out;
	/* The media servers, once for each folder files went from (best
	 * effort: their own scan finds it otherwise). */
	{
		GHashTableIter iter;
		gpointer where;

		g_hash_table_iter_init(&iter, told);
		while (g_hash_table_iter_next(&iter, &where, NULL)) {
			g_autoptr(GError) servers = NULL;

			if (!axis_compat_notify_record(self->pool, self->settings, where, AXIS_COMPAT_CHANGE_MODIFIED, &servers))
				g_warning("music: the media servers could not be told which folder changed (they find it when they "
					"scan): %s", servers != NULL ? servers->message : "unknown");
		}
	}
	if (local != NULL && done->moved > 0) {
		/* (What went, what stays, and why Axis stopped.) */
		g_autofree gchar *words = stopped_words(done, plan->title, local);

		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, words);
	} else if (local != NULL) {
		/* (Nothing moved: nothing changed, and the reason is said.) */
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "nothing went to the recycle folder, and the "
			"album stays in Music: %c%s", g_ascii_tolower(local->message[0]), local->message + 1);
	} else {
		g_message("music: album %" G_GINT64_FORMAT " removed with its files by %s: %u to the recycle folder, %u gone "
			"already", album_id, user != NULL ? user : "Axis", done->moved, done->gone);
		ok = TRUE;
	}

out:
	if (local != NULL)
		g_error_free(local);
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
		ADD(content, axis_web_storage_text("notice notice-warning", "This album's files changed since this page was "
			"drawn, so nothing was moved and the album is still in Music. This is what removing it with its files "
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
			"administrator can put %s back from Recycled duplicates, as files of no album.", n, n == 1 ? "" : "s",
			r->label, size, folders, n == 1 ? "its" : "their", n == 1 ? "it" : "them", kept, n == 1 ? "it" : "them",
			n == 1 ? "it" : "them");
		ADD(card, axis_web_storage_text(NULL, what));
		list = g_strdup_printf("The file%s: %s.", n == 1 ? "" : "s", names);
		ADD(card, axis_web_storage_text(NULL, list));
		/* What stays: only the files Axis linked to the album's songs go. */
		if (r->stay > 0) {
			g_autofree gchar *others = axis_music_names_said(r->stay_names, NAMES_SHOWN);

			stays = g_strdup_printf("%u other file%s in %s stay%s where %s %s, because Axis did not match %s to this "
				"album's songs: %s. Axis moves only the files it linked to this album's songs, and the folder stays.",
				r->stay, r->stay == 1 ? "" : "s", r->folders->len == 1 ? "that folder" : "those folders",
				r->stay == 1 ? "s" : "", r->stay == 1 ? "it" : "they", r->stay == 1 ? "is" : "are",
				r->stay == 1 ? "it" : "them", others);
		} else {
			stays = g_strdup_printf("Axis moves only the files it linked to this album's songs. Nothing else is in %s, "
				"and the folder stays, even when it is left empty.", r->folders->len == 1 ? "that folder" :
				"those folders");
		}
		ADD(card, axis_web_storage_text(NULL, stays));
	}
	removed = g_strdup_printf("%s is removed from Music, as Remove removes it: Axis stops looking after it, its "
		"details stay known, its history keeps its name, and no follow of an artist adds it again. A file that is "
		"not on the disk any more is skipped. If a file cannot be moved, Axis stops there: the files it moved stay "
		"in the recycle folder, the album stays in Music with the rest, and its history says what happened.",
		r->title);
	ADD(card, axis_web_storage_text(NULL, removed));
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
			"files, %u gone already)", work->album_id, work->done.moved, work->done.gone);
		return axis_web_place_redirect(request, "/music", "removed-recycled", NULL);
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
