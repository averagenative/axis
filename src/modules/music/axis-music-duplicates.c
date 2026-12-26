/*
 * axis-music-duplicates.c - two copies of one album, on the Duplicates page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 4's second part, task 6.6; design.md section
 * 11, "Duplicates".)  Music's part of /duplicates: an album of which the
 * library holds more than one copy, its own (the folder its songs are
 * linked in) and each folder that recognition found to be a second copy of
 * it (music_disk_unit, sure, code second_copy).  Each copy is listed with
 * its folder, its formats, how many audio files it has and their size.
 *
 * Nothing is ever chosen for a person, and no copy is said to be the
 * better one (Axis replaces no file, ever).  Delete this copy opens a page
 * that says exactly what happens: which folder, how many files and which,
 * that they go to the recycle folder of the disk for the recycle period,
 * that the other copy stays, and which of the files Axis did not match to a
 * track.  Keep both takes the album off the list while its copies stay as
 * they are.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "core/axis-size.h"
#include "library/axis-library-name.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"

#define ADD axis_web_storage_add

/* At most so many albums are listed, and so many names said of a copy. */
#define ALBUMS_SHOWN 300
#define NAMES_SHOWN  50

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

/* The copies of the albums that have a second one (or of @album only):
 * album, key, own, root name, folder (stored), reason, title label.  The
 * album's own copy is each folder recognized as it that is not a second
 * copy; when there is none, its linked songs. */
#define COPIES_SQL \
	"WITH a AS (SELECT a.id, a.title_id, a.folder FROM music_album a WHERE ($1::bigint = 0 OR a.id = $1::bigint)" \
	"  AND EXISTS (SELECT 1 FROM music_disk_unit s WHERE s.album_id = a.id AND s.state = 'sure'" \
	"   AND s.code = 'second_copy' AND s.gone_at IS NULL AND s.kind = 'album') ORDER BY a.id LIMIT " \
	G_STRINGIFY(ALBUMS_SHOWN) ")" \
	" SELECT a.id, 'u' || u.id, coalesce(u.code, '') <> 'second_copy', r.name, u.path, u.reason, a.title_id" \
	" FROM a JOIN music_disk_unit u ON u.album_id = a.id AND u.state = 'sure' AND u.gone_at IS NULL" \
	"  AND u.kind = 'album' JOIN library_root r ON r.id = u.root_id" \
	" UNION ALL SELECT a.id, 'a', true, (SELECT r.name FROM music_album m JOIN library_root r ON r.id = m.root_id" \
	"  WHERE m.id = a.id), coalesce(a.folder, ''), NULL, a.title_id FROM a" \
	" WHERE NOT EXISTS (SELECT 1 FROM music_disk_unit u WHERE u.album_id = a.id AND u.state = 'sure'" \
	"  AND u.gone_at IS NULL AND u.kind = 'album' AND coalesce(u.code, '') <> 'second_copy')" \
	"  AND EXISTS (SELECT 1 FROM music_file f JOIN library_file lf ON lf.id = f.file_id WHERE f.album_id = a.id" \
	"   AND lf.state = 'present')" \
	" ORDER BY 1, 3 DESC, 2"

/* The audio files of one copy: id, root, volume, root path, path, inode,
 * size, codec, matched to a track of the album. */
#define FILES_SQL \
	"SELECT lf.id, lf.root_id, r.volume_id, r.rel_path, lf.rel_path, lf.inode, lf.size," \
	" coalesce(f.codec, m.codec), f.id IS NOT NULL FROM library_file lf JOIN library_root r ON r.id = lf.root_id" \
	" LEFT JOIN music_file f ON f.file_id = lf.id AND f.album_id = $1::bigint" \
	" LEFT JOIN music_disk_file m ON m.file_id = lf.id WHERE lf.state = 'present' AND (CASE WHEN $2 = 'a'" \
	" THEN EXISTS (SELECT 1 FROM music_file o WHERE o.file_id = lf.id AND o.album_id = $1::bigint)" \
	" ELSE lf.id = ANY (coalesce((SELECT u.file_ids FROM music_disk_unit u WHERE u.id = substr($2, 2)::bigint" \
	"  AND u.album_id = $1::bigint), '{}'::bigint[])) END) ORDER BY lf.id"

void
axis_music_copies_free(AxisMusicCopies *copies)
{
	if (copies == NULL)
		return;
	g_free(copies->label);
	g_free(copies->signature);
	if (copies->copies != NULL)
		g_ptr_array_unref(copies->copies);
	g_free(copies);
}

static void
copy_free(AxisMusicCopy *copy)
{
	g_free(copy->key);
	g_free(copy->root_name);
	g_free(copy->folder);
	g_free(copy->formats);
	if (copy->unmatched_names != NULL)
		g_ptr_array_unref(copy->unmatched_names);
	g_free(copy->reason);
	g_free(copy->digest);
	if (copy->names != NULL)
		g_ptr_array_unref(copy->names);
	g_free(copy);
}

/* The copy @key's files read on @conn, its figures and digest filled. */
static gboolean
copy_read(
	AxisDbConn     *conn,
	gint64          album_id,
	AxisMusicCopy  *copy,
	AxisDbResult  **files,
	GError        **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autoptr(GPtrArray) formats = g_ptr_array_new_with_free_func(g_free);
	GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
	const gchar *params[2];
	guint i;

	params[0] = album;
	params[1] = copy->key;
	if (!axis_db_conn_exec(conn, FILES_SQL, 2, params, &rows, error)) {
		g_checksum_free(sum);
		return FALSE;
	}
	copy->unmatched_names = g_ptr_array_new_with_free_func(g_free);
	copy->names = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *path = axis_db_result_get_text(rows, i, 4);
		const gchar *codec = axis_db_result_get_text(rows, i, 7);
		g_autofree gchar *line = g_strdup_printf("%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT "\n",
			row_int(rows, i, 0), row_int(rows, i, 5), row_int(rows, i, 6));
		const gchar *slash = path != NULL ? strrchr(path, '/') : NULL;
		gchar *shown = axis_library_name_display(slash != NULL ? slash + 1 : path != NULL ? path : "");
		gboolean known = FALSE;
		guint k;

		g_checksum_update(sum, (const guchar *)line, -1);
		copy->songs++;
		copy->size += (guint64)MAX(row_int(rows, i, 6), 0);
		if (g_strcmp0(axis_db_result_get_text(rows, i, 8), "t") != 0 && copy->own) {
			copy->unmatched++;
			g_ptr_array_add(copy->unmatched_names, g_strdup(shown));
		}
		g_ptr_array_add(copy->names, shown);
		if (codec != NULL) {
			g_autofree gchar *upper = g_ascii_strup(codec, -1);

			for (k = 0; k < formats->len && !known; k++)
				known = strcmp(g_ptr_array_index(formats, k), upper) == 0;
			if (!known)
				g_ptr_array_add(formats, g_steal_pointer(&upper));
		}
	}
	g_ptr_array_add(formats, NULL);
	copy->formats = formats->len > 1 ? g_strjoinv(", ", (gchar **)formats->pdata) : g_strdup("");
	copy->digest = g_strdup(g_checksum_get_string(sum));
	g_checksum_free(sum);
	if (files != NULL)
		*files = g_steal_pointer(&rows);
	return TRUE;
}

/* The copies listed (@album_id 0: every album that has a second one), on
 * @conn. */
static gboolean
copies_on(
	AxisDbConn   *conn,
	gint64        album_id,
	gboolean      kept_too,
	GPtrArray   **albums,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) out = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_copies_free);
	g_autofree gchar *album = int_text(album_id);
	AxisMusicCopies *current = NULL;
	const gchar *params[1];
	guint i;

	params[0] = album;
	if (!axis_db_conn_exec(conn, COPIES_SQL, 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 id = row_int(rows, i, 0);
		AxisMusicCopy *copy = g_new0(AxisMusicCopy, 1);
		const gchar *folder = axis_db_result_get_text(rows, i, 4);

		if (current == NULL || current->album_id != id) {
			current = g_new0(AxisMusicCopies, 1);
			current->album_id = id;
			current->label = axis_music_label_of(conn, row_int(rows, i, 6), NULL);
			if (current->label == NULL)
				current->label = g_strdup("An album");
			current->copies = g_ptr_array_new_with_free_func((GDestroyNotify)copy_free);
			g_ptr_array_add(out, current);
		}
		copy->key = g_strdup(axis_db_result_get_text(rows, i, 1));
		copy->own = g_strcmp0(axis_db_result_get_text(rows, i, 2), "t") == 0;
		copy->root_name = g_strdup(axis_db_result_get_text(rows, i, 3) != NULL ? axis_db_result_get_text(rows, i, 3) :
			"its Music folder");
		copy->folder = axis_library_name_display(folder != NULL ? folder : "");
		copy->reason = g_strdup(axis_db_result_get_text(rows, i, 5));
		if (!copy_read(conn, id, copy, NULL, error)) {
			copy_free(copy);
			return FALSE;
		}
		/* (A copy whose files are all gone since is no copy.) */
		if (copy->songs == 0) {
			copy_free(copy);
			continue;
		}
		g_ptr_array_add(current->copies, copy);
	}
	/* Two copies or more, and not kept both of as they are now. */
	for (i = out->len; i > 0; i--) {
		AxisMusicCopies *c = g_ptr_array_index(out, i - 1);
		GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
		g_autoptr(AxisDbResult) kept = NULL;
		g_autofree gchar *id = int_text(c->album_id);
		guint k;

		for (k = 0; k < c->copies->len; k++) {
			const AxisMusicCopy *copy = g_ptr_array_index(c->copies, k);

			g_checksum_update(sum, (const guchar *)copy->key, -1);
			g_checksum_update(sum, (const guchar *)":", 1);
			g_checksum_update(sum, (const guchar *)copy->digest, -1);
			g_checksum_update(sum, (const guchar *)"\n", 1);
		}
		c->signature = g_strdup(g_checksum_get_string(sum));
		g_checksum_free(sum);
		params[0] = id;
		if (!axis_db_conn_exec(conn, "SELECT copies FROM music_copies_kept WHERE album_id = $1::bigint", 1, params,
		        &kept, error))
			return FALSE;
		if (c->copies->len < 2 || (!kept_too && axis_db_result_get_n_rows(kept) > 0 &&
		    g_strcmp0(axis_db_result_get_text(kept, 0, 0), c->signature) == 0))
			g_ptr_array_remove_index(out, i - 1);
	}
	*albums = g_steal_pointer(&out);
	return TRUE;
}

gboolean
axis_music_copies_list(
	AxisMusic   *self,
	gint64       album_id,
	GPtrArray  **albums,
	GError     **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && albums != NULL, FALSE);

	*albums = NULL;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = copies_on(conn, album_id, album_id > 0, albums, error);
	axis_db_pool_release(self->pool, conn);
	return ok;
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

gboolean
axis_music_copy_delete(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *key,
	const gchar  *digest,
	const gchar  *user,
	guint        *moved,
	GError      **error
){
	g_autoptr(AxisDbResult) locked = NULL;
	g_autoptr(AxisDbResult) open = NULL;
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(GPtrArray) albums = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *text = NULL;
	AxisMusicCopies *copies;
	AxisMusicCopy *copy = NULL;
	const gchar *params[3];
	GError *local = NULL;
	AxisDbConn *conn;
	gboolean ok = FALSE;
	guint i;

	g_return_val_if_fail(self != NULL && key != NULL && moved != NULL, FALSE);

	*moved = 0;
	if (self->import == NULL)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "the import of music is not running, and it is what moves a "
			"file into the recycle folder");
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = album;
	if (!axis_db_conn_begin(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT title_id, folder, root_id FROM music_album WHERE id = $1::bigint FOR UPDATE", 1,
	        params, &locked, error))
		goto out;
	if (axis_db_result_get_n_rows(locked) == 0) {
		refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "Axis does not manage that album any more");
		goto out;
	}
	if (!axis_db_conn_exec(conn, "SELECT (SELECT count(*) FROM import WHERE module = 'music' AND owner_id = $1::bigint"
	        " AND state IN ('waiting', 'running', 'blocked')), (SELECT count(*) FROM music_grab WHERE album_id ="
	        " $1::bigint AND closed_at IS NULL)", 1, params, &open, error))
		goto out;
	if (row_int(open, 0, 0) > 0 || row_int(open, 0, 1) > 0) {
		refuse(error, AXIS_MUSIC_ERROR_REFUSED, "an import or a download of this album is open: let it finish, or "
			"dismiss it, then delete the copy");
		goto out;
	}
	if (!copies_on(conn, album_id, TRUE, &albums, error))
		goto out;
	copies = albums->len > 0 ? g_ptr_array_index(albums, 0) : NULL;
	for (i = 0; copies != NULL && i < copies->copies->len && copy == NULL; i++) {
		AxisMusicCopy *c = g_ptr_array_index(copies->copies, i);

		if (strcmp(c->key, key) == 0)
			copy = c;
	}
	if (copy == NULL || copies->copies->len < 2) {
		refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "the album has no second copy there any more: its other copy is "
			"the only one, and Axis deletes no album's only copy");
		goto out;
	}
	if (digest == NULL || strcmp(digest, copy->digest) != 0) {
		refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "the copy changed since the page was shown: read it again");
		goto out;
	}
	g_clear_pointer(&copy->names, g_ptr_array_unref);
	g_clear_pointer(&copy->unmatched_names, g_ptr_array_unref);
	copy->songs = 0;
	copy->size = 0;
	copy->unmatched = 0;
	g_free(copy->formats);
	g_free(copy->digest);
	copy->formats = NULL;
	copy->digest = NULL;
	if (!copy_read(conn, album_id, copy, &files, error))
		goto out;
	/* (The links of its songs held, as the import holds them.) */
	params[1] = key;
	if (!axis_db_conn_exec(conn, "SELECT f.id FROM music_file f WHERE f.album_id = $1::bigint FOR UPDATE", 1, params,
	        NULL, error))
		goto out;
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
		/* (No owner recorded: a file put back from Recycled duplicates comes
		 * back as a file of no album, and recognition looks at its folder
		 * again; the import's link of a song needs the match of its run.) */
		if (!axis_import_retire_duplicate(self->import, conn, &existing, copies->label, user, NULL, 0, NULL, NULL,
		        NULL, &one, &local)) {
			if (one)
				(*moved)++;
			break;
		}
		(*moved)++;
	}
	/* What is left of the album: its own copy gone, the second copies are
	 * recognized again (one of them is its folder then). */
	if (copy->own && *moved > 0 &&
	    (!axis_db_conn_exec(conn, "UPDATE music_album SET folder = NULL, updated_at = now() WHERE id = $1::bigint", 1,
	        params, NULL, error) ||
	     !axis_db_conn_exec(conn, "UPDATE music_disk_unit SET state = 'pending', code = NULL, looked_at = NULL"
	        " WHERE album_id = $1::bigint AND state = 'sure' AND code = 'second_copy'", 1, params, NULL, error)))
		goto out;
	if (*moved > 0) {
		text = g_strdup_printf("Deleted a copy of the album from Duplicates: %u audio file%s of %s, in %s, went to the "
			"recycle folder of %s disk.%s", *moved, *moved == 1 ? "" : "s", copy->folder[0] != '\0' ? copy->folder :
			"its folder", copy->root_name, *moved == 1 ? "its" : "their", local != NULL ?
			" Axis stopped before the rest: the copy's other files stay where they are." : "");
		if (!axis_db_conn_exec(conn, "DELETE FROM music_copies_kept WHERE album_id = $1::bigint", 1, params, NULL,
		        error) ||
		    !axis_music_store_event(conn, album_id, row_int(locked, 0, 0), copies->label, "copy_deleted", text, user, 0,
		        0, error))
			goto out;
	}
	if (!axis_db_conn_commit(conn, error))
		goto out;
	if (local != NULL) {
		g_propagate_prefixed_error(error, local, "%u of the copy's files went to the recycle folder, then: ", *moved);
		local = NULL;
		ok = FALSE;
	} else {
		g_message("music: a copy of album %" G_GINT64_FORMAT " deleted by %s: %u files to the recycle folder",
			album_id, user != NULL ? user : "Axis", *moved);
		ok = TRUE;
	}

out:
	if (local != NULL)
		g_error_free(local);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_copies_keep(
	AxisMusic    *self,
	gint64        album_id,
	const gchar  *signature,
	const gchar  *user,
	GError      **error
){
	g_autoptr(GPtrArray) albums = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *text = NULL;
	AxisMusicCopies *copies;
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok = FALSE;

	g_return_val_if_fail(self != NULL, FALSE);

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	if (!axis_db_conn_begin(conn, error) || !copies_on(conn, album_id, TRUE, &albums, error))
		goto out;
	copies = albums->len > 0 ? g_ptr_array_index(albums, 0) : NULL;
	if (copies == NULL) {
		refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "the album has one copy now");
		goto out;
	}
	if (signature == NULL || strcmp(signature, copies->signature) != 0) {
		refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "its copies changed since the page was shown: read it again");
		goto out;
	}
	params[0] = album;
	params[1] = copies->signature;
	params[2] = user != NULL ? user : "Axis";
	text = g_strdup_printf("Kept both copies of the album (Duplicates): %u copies stay as they are, and the album is "
		"no longer listed there until a copy changes.", copies->copies->len);
	if (!axis_db_conn_exec(conn, "INSERT INTO music_copies_kept (album_id, copies, kept_by) VALUES ($1::bigint, $2, $3)"
	        " ON CONFLICT (album_id) DO UPDATE SET copies = EXCLUDED.copies, kept_by = EXCLUDED.kept_by,"
	        " kept_at = now()", 3, params, NULL, error))
		goto out;
	{
		g_autoptr(AxisDbResult) title = NULL;

		if (!axis_db_conn_exec(conn, "SELECT title_id FROM music_album WHERE id = $1::bigint", 1, params, &title,
		        error) ||
		    !axis_music_store_event(conn, album_id, row_int(title, 0, 0), copies->label, "copies_kept", text, user, 0, 0,
		        error))
			goto out;
	}
	ok = axis_db_conn_commit(conn, error);

out:
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── The Duplicates page's part ─────────────────────────────────── */

typedef struct
{
	GPtrArray *albums;
	GError    *error;
} Figures;

static void
figures_free(gpointer data)
{
	Figures *figures = data;

	if (figures == NULL)
		return;
	if (figures->albums != NULL)
		g_ptr_array_unref(figures->albums);
	g_clear_error(&figures->error);
	g_free(figures);
}

/* (Worker thread.) */
static gpointer
collect(gpointer user_data)
{
	Figures *figures = g_new0(Figures, 1);

	(void)axis_music_copies_list(user_data, 0, &figures->albums, &figures->error);
	return figures;
}

static gchar *
folder_words(const AxisMusicCopy *copy)
{
	return g_strdup_printf("%s, in %s", copy->folder[0] != '\0' ? copy->folder : "The top of the folder",
		copy->root_name);
}

static HtmxNode *
album_card(
	HtmxRequest            *request,
	const AxisMusicCopies  *copies,
	gboolean                admin
){
	static const AxisWebColumn columns[] = {
		{ "Folder", AXIS_WEB_COL_WIDE },
		{ "Format", AXIS_WEB_COL_TEXT },
		{ "Songs", AXIS_WEB_COL_COUNT },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "", AXIS_WEB_COL_TEXT },
		{ NULL, 0 }
	};
	g_autofree gchar *table_id = g_strdup_printf("duplicates-music-%" G_GINT64_FORMAT, copies->album_id);
	g_autofree gchar *summary = g_strdup_printf("%u copies of this album are in the library. Axis does not choose "
		"between them: each stays until you delete it.", copies->copies->len);
	g_autofree gchar *album_href = g_strdup_printf("/music/albums/%" G_GINT64_FORMAT, copies->album_id);
	HtmxNode *card = axis_web_storage_card(copies->label);
	HtmxNode *table = axis_web_table_new(table_id, columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), table_id);
	ADD(card, axis_web_storage_text(NULL, summary));
	for (i = 0; i < copies->copies->len; i++) {
		const AxisMusicCopy *copy = g_ptr_array_index(copies->copies, i);
		g_autofree gchar *where = folder_words(copy);
		g_autofree gchar *size = axis_size_format(copy->size);
		g_autofree gchar *songs = g_strdup_printf("%u", copy->songs);
		HtmxTr *tr = htmx_tr_new();
		HtmxTd *folder = htmx_td_new();
		HtmxTd *action = htmx_td_new();

		ADD(folder, axis_web_storage_text(NULL, where));
		ADD(folder, axis_web_storage_text("range-detail", copy->own ? "The album's own copy: its songs are linked "
			"here." : "A second copy, recognized on disk."));
		if (admin) {
			g_autofree gchar *href = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=%s",
				copies->album_id, copy->key);

			/* Its page confirms: drawn as what deletes. */
			ADD(action, axis_web_action_link_new(AXIS_WEB_ACTION_DANGER, href, "Delete this copy"));
		}
		ADD(tr, folder);
		ADD(tr, htmx_td_new_with_text(copy->formats[0] != '\0' ? copy->formats : "Not read"));
		ADD(tr, htmx_td_new_with_text(songs));
		ADD(tr, htmx_td_new_with_text(size));
		ADD(tr, action);
		ADD(body, tr);
	}
	ADD(table, body);
	ADD(card, table);
	{
		AxisWebActionRow *row = axis_web_action_row_new(request);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, album_href, "Open the album");
		if (admin) {
			g_autofree gchar *keep = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/keep", copies->album_id);
			HtmxNode *form = axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, keep, "Keep both");

			axis_web_auth_add(form, axis_web_auth_hidden("copies", copies->signature));
		}
		ADD(card, axis_web_action_row_end(row));
	}
	return card;
}

/* (Main loop.) */
static HtmxNode *
render(
	HtmxRequest *request,
	gpointer     data,
	gpointer     user_data
){
	Figures *figures = data;
	HtmxDiv *part = htmx_div_new();
	HtmxHeading *h2 = htmx_h2_new();
	gboolean admin = axis_web_request_is_admin(request);
	guint i;

	(void)user_data;
	htmx_element_set_id(HTMX_ELEMENT(part), "music");
	htmx_node_set_text_content(HTMX_NODE(h2), "Music");
	ADD(part, h2);
	ADD(part, axis_web_storage_text(NULL, "Albums of which the library holds more than one copy: the album's own, "
		"where its songs are linked, and each folder that recognition found to be a second copy of it. Axis never "
		"chooses between them, and removes nothing by itself. Delete this copy opens a page that says what happens "
		"before anything is deleted: every audio file of that copy goes to the recycle folder of its disk, and the "
		"other copy stays. Keep both takes the album off this list while its copies stay as they are."));
	if (figures == NULL || figures->error != NULL) {
		g_autofree gchar *text = g_strdup_printf("The duplicates of music could not be read: %s.", figures != NULL &&
			figures->error != NULL ? figures->error->message : "unknown");

		ADD(part, axis_web_storage_text("notice notice-warning", text));
		return HTMX_NODE(part);
	}
	if (figures->albums->len == 0)
		ADD(part, axis_web_storage_text(NULL, "No album has two copies in the library."));
	for (i = 0; i < figures->albums->len; i++)
		ADD(part, album_card(request, g_ptr_array_index(figures->albums, i), admin));
	if (figures->albums->len >= ALBUMS_SHOWN)
		ADD(part, axis_web_storage_text("help", "Only the first 300 albums with two copies are listed."));
	return HTMX_NODE(part);
}

/* ── Delete this copy, and Keep both ────────────────────────────── */

typedef struct
{
	gint64     album_id;
	gchar     *key;
	gchar     *digest;
	gchar     *signature;
	gchar     *user;
	gboolean   post;
	gboolean   keep;
	gint64     retention_s;
	GPtrArray *albums;
	guint      moved;
	GError    *error;
} CopyWork;

static void
copy_work_free(gpointer data)
{
	CopyWork *work = data;

	g_free(work->key);
	g_free(work->digest);
	g_free(work->signature);
	g_free(work->user);
	if (work->albums != NULL)
		g_ptr_array_unref(work->albums);
	g_clear_error(&work->error);
	g_free(work);
}

static void
copy_run(
	AxisMusic *self,
	gpointer   data
){
	CopyWork *work = data;

	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_IMPORT_SETTING_RETENTION, NULL) != NULL)
		work->retention_s = axis_settings_get_duration(self->settings, AXIS_IMPORT_SETTING_RETENTION);
	else
		work->retention_s = 2 * 86400;
	if (work->keep)
		(void)axis_music_copies_keep(self, work->album_id, work->signature, work->user, &work->error);
	else if (work->post)
		(void)axis_music_copy_delete(self, work->album_id, work->key, work->digest, work->user, &work->moved,
			&work->error);
	else
		(void)axis_music_copies_list(self, work->album_id, &work->albums, &work->error);
}

static gchar *
kept_for(gint64 seconds)
{
	if (seconds % 86400 == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT " %s", seconds / 86400, seconds == 86400 ? "day" : "days");
	if (seconds % 3600 == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT " %s", seconds / 3600, seconds == 3600 ? "hour" : "hours");
	return g_strdup_printf("%" G_GINT64_FORMAT " seconds", seconds);
}

static gchar *
names_said(
	GPtrArray *names,
	guint      most
){
	g_autoptr(GString) out = g_string_new(NULL);
	guint i;

	for (i = 0; i < names->len && i < most; i++) {
		if (i > 0)
			g_string_append(out, i + 1 == names->len ? " and " : ", ");
		g_string_append(out, g_ptr_array_index(names, i));
	}
	if (names->len > most)
		g_string_append_printf(out, " and %u more", names->len - most);
	return g_string_free(g_steal_pointer(&out), FALSE);
}

/* The confirmation: what happens, exactly. */
static HtmxResponse *
confirm_page(
	HtmxRequest      *request,
	CopyWork         *work,
	AxisMusicCopies  *copies,
	AxisMusicCopy    *copy
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *title = g_strdup_printf("Delete a copy of %s", copies->label);
	g_autofree gchar *where = folder_words(copy);
	g_autofree gchar *names = names_said(copy->names, NAMES_SHOWN);
	g_autofree gchar *kept = kept_for(work->retention_s);
	g_autofree gchar *formats = copy->formats[0] != '\0' ? g_strdup_printf(" (%s)", copy->formats) : g_strdup("");
	g_autofree gchar *action = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete", copies->album_id);
	g_autofree gchar *what = NULL;
	g_autofree gchar *others = NULL;
	g_autoptr(GPtrArray) stay = g_ptr_array_new_with_free_func(g_free);
	HtmxNode *card = axis_web_storage_card("What happens");
	HtmxNode *form;
	guint i;

	for (i = 0; i < copies->copies->len; i++) {
		const AxisMusicCopy *other = g_ptr_array_index(copies->copies, i);

		if (other != copy)
			g_ptr_array_add(stay, folder_words(other));
	}
	others = names_said(stay, 5);
	{
		HtmxHeading *h1 = htmx_h1_new();

		htmx_node_set_text_content(HTMX_NODE(h1), title);
		ADD(content, h1);
	}
	what = work->retention_s == 0 ? g_strdup_printf("The %u audio file%s of %s %s deleted: %s go%s to the recycle "
		"folder of %s disk, and the recycle folder keeps nothing (import.recycle_retention is 0), so %s %s deleted "
		"for good at its next cleanup.", copy->songs, copy->songs == 1 ? "" : "s", where, copy->songs == 1 ? "is" :
		"are", copy->songs == 1 ? "it" : "they", copy->songs == 1 ? "es" : "", copy->songs == 1 ? "its" : "their",
		copy->songs == 1 ? "it" : "they", copy->songs == 1 ? "is" : "are") :
		g_strdup_printf("The %u audio file%s of %s%s %s moved into the recycle folder of %s disk (.axis-recycle at "
		"its top). Axis keeps %s there for %s, then deletes %s for good; until then an administrator can put %s back "
		"from Recycled duplicates, as files of no album, and Axis recognizes their folder again.", copy->songs, copy->songs == 1 ? "" : "s", where, formats, copy->songs == 1 ?
		"is" : "are", copy->songs == 1 ? "its" : "their", copy->songs == 1 ? "it" : "them", kept, copy->songs == 1 ?
		"it" : "them", copy->songs == 1 ? "it" : "them");
	ADD(card, axis_web_storage_text(NULL, what));
	{
		g_autofree gchar *list = g_strdup_printf("The files: %s.", names);

		ADD(card, axis_web_storage_text(NULL, list));
	}
	if (copy->own && copy->unmatched > 0) {
		g_autofree gchar *unmatched = names_said(copy->unmatched_names, NAMES_SHOWN);
		g_autofree gchar *text = g_strdup_printf("%u of them %s not matched to a track of the album: %s. They go too.",
			copy->unmatched, copy->unmatched == 1 ? "is a file Axis has" : "are files Axis has", unmatched);

		ADD(card, axis_web_storage_text("notice notice-warning", text));
	} else if (!copy->own) {
		g_autofree gchar *text = g_strdup_printf("This is a second copy: Axis matched none of its files to the album's "
			"songs, which are linked in the other copy. Every audio file of the folder goes, a file that is no track "
			"of the album too. What recognition said of it: %s", copy->reason != NULL ? copy->reason :
			"nothing more.");

		ADD(card, axis_web_storage_text("notice notice-warning", text));
	}
	{
		g_autofree gchar *text = g_strdup_printf("%s stays as it is. The folder itself, and any file in it that is no "
			"audio file (a cover, a log), stay too.%s", others, copy->own ? " The album's songs are linked to the "
			"other copy once Axis recognizes it again, within minutes." : "");

		ADD(card, axis_web_storage_text(NULL, text));
	}
	ADD(content, card);
	{
		g_autofree gchar *back = g_strdup_printf("/duplicates#duplicates-music-%" G_GINT64_FORMAT, copies->album_id);
		AxisWebActionRow *row = axis_web_action_row_new(request);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Keep this copy");
		form = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, action, work->retention_s == 0 ?
			"Delete this copy for good" : "Delete this copy");
		axis_web_auth_add(form, axis_web_auth_hidden("copy", copy->key));
		axis_web_auth_add(form, axis_web_auth_hidden("digest", copy->digest));
		ADD(content, axis_web_action_row_end(row));
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
copy_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	CopyWork *work = data;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;
		guint status;

		if (work->error->domain != AXIS_MUSIC_ERROR && !(work->post && work->moved > 0))
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s.", g_ascii_toupper(work->error->message[0]), work->error->message + 1);
		status = work->error->domain != AXIS_MUSIC_ERROR ? 500 : work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ?
			404 : work->error->code == AXIS_MUSIC_ERROR_INVALID ? 400 : 409;
		return axis_web_error_respond(request, status, work->keep ? "Not kept" : work->post ? "Not deleted" :
			"Not found", message);
	}
	if (work->keep) {
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT ": both copies kept", work->album_id);
		return axis_web_place_redirect(request, "/duplicates", "music-kept", "music");
	}
	if (work->post) {
		axis_web_storage_audit(request, "album %" G_GINT64_FORMAT ": a copy deleted into the recycle folder (%u files)",
			work->album_id, work->moved);
		return axis_web_place_redirect(request, "/duplicates", "music-deleted", "music");
	}
	if (work->albums == NULL || work->albums->len == 0)
		return axis_web_error_respond(request, 404, "Not found", "The album has one copy now.");
	{
		AxisMusicCopies *copies = g_ptr_array_index(work->albums, 0);
		guint i;

		for (i = 0; i < copies->copies->len; i++) {
			AxisMusicCopy *copy = g_ptr_array_index(copies->copies, i);

			if (strcmp(copy->key, work->key) == 0)
				return confirm_page(request, work, copies, copy);
		}
	}
	return axis_web_error_respond(request, 404, "Not found", "There is no such copy of the album now.");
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

static gboolean
key_valid(const gchar *key)
{
	guint i;

	if (key == NULL)
		return FALSE;
	if (strcmp(key, "a") == 0)
		return TRUE;
	if (key[0] != 'u' || key[1] == '\0' || strlen(key) > 19)
		return FALSE;
	for (i = 1; key[i] != '\0'; i++) {
		if (!g_ascii_isdigit(key[i]))
			return FALSE;
	}
	return TRUE;
}

static HtmxResponse *
handle_confirm(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *key = htmx_request_get_query_param(request, "copy");
	gint64 id = album_of(params);
	CopyWork *work;

	if (id <= 0 || !key_valid(key))
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(CopyWork, 1);
	work->album_id = id;
	work->key = g_strdup(key);
	return axis_music_web_dispatch(user_data, request, copy_run, copy_done, work, copy_work_free);
}

static HtmxResponse *
handle_delete(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *key = htmx_request_get_form_value(request, "copy");
	const gchar *digest = htmx_request_get_form_value(request, "digest");
	gint64 id = album_of(params);
	CopyWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (!key_valid(key) || digest == NULL || strlen(digest) != 64)
		return axis_web_error_respond(request, 400, "Not deleted", "Open the copy's page again, and confirm there.");
	work = g_new0(CopyWork, 1);
	work->album_id = id;
	work->post = TRUE;
	work->key = g_strdup(key);
	work->digest = g_strdup(digest);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, copy_run, copy_done, work, copy_work_free);
}

static HtmxResponse *
handle_keep(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *signature = htmx_request_get_form_value(request, "copies");
	gint64 id = album_of(params);
	CopyWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	if (signature == NULL || strlen(signature) != 64)
		return axis_web_error_respond(request, 400, "Not kept", "Open Duplicates again, and choose there.");
	work = g_new0(CopyWork, 1);
	work->album_id = id;
	work->post = TRUE;
	work->keep = TRUE;
	work->signature = g_strdup(signature);
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_music_web_dispatch(user_data, request, copy_run, copy_done, work, copy_work_free);
}

void
axis_music_duplicates_register(
	AxisMusic *self,
	AxisWeb   *web
){
	AxisWebDuplicatesPart part;

	memset(&part, 0, sizeof(part));
	part.collect = collect;
	part.render = render;
	part.free_figures = figures_free;
	part.user_data = self;
	axis_web_add_duplicates_part(web, &part);
	axis_web_route_full(web, HTMX_METHOD_GET, "/music/duplicates/:id/delete", AXIS_WEB_ROUTE_ADMIN, handle_confirm,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/duplicates/:id/delete", AXIS_WEB_ROUTE_ADMIN, handle_delete,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/music/duplicates/:id/keep", AXIS_WEB_ROUTE_ADMIN, handle_keep, self);
}
