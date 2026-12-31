/*
 * axis-music-fix-kept.c - Fix tags: the originals that are kept without an
 * end, and how a person ends that
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.8; design.md section 13, The release of
 * originals, the room, the notices and a run's page, as built.)  The look at an
 * album's songs (axis-music-fix-release.c) keeps its originals when a song is
 * not proven to be whole, and has no end for that: the original can be the only
 * good copy.  Those of an album that is no longer in Axis are here at once,
 * since they hold their disk (axis-library-renames.c).  A person can know better, or not want the album at all.  Their
 * press, on a page that said what goes and when, gives those originals the
 * period of every replaced file; the cleanup of the recycle folders then
 * removes them, whatever their songs are.  Nothing here touches a file.
 */

#include "modules/music/axis-music-fix-private.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-private.h"

#define DAY_S 86400
#define ID    G_GINT64_FORMAT

/* The columns of axis_music_fix_kept_rows(). */
enum { K_ID, K_ALBUM, K_SIZE, K_REASON, K_SINCE, K_FROM, K_PLACE, K_DISK, K_TITLE, K_LABEL, K_THERE, K_TITLE_ID,
	K_ROOT, K_UNTIL, K_N };

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static void
kept_album_free(gpointer data)
{
	AxisMusicFixKeptAlbum *album = data;

	g_free(album->title);
	g_ptr_array_unref(album->where);
	g_ptr_array_unref(album->says);
	g_ptr_array_unref(album->places);
	g_free(album);
}

void
axis_music_fix_kept_clear(AxisMusicFixKept *kept)
{
	g_clear_pointer(&kept->albums, g_ptr_array_unref);
	g_clear_pointer(&kept->ids, g_free);
	g_clear_pointer(&kept->digest, g_free);
}

static AxisMusicFixKeptAlbum *
album_new(
	AxisDbResult *rows,
	guint         i
){
	AxisMusicFixKeptAlbum *album = g_new0(AxisMusicFixKeptAlbum, 1);
	const gchar *title = axis_db_result_get_text(rows, i, K_TITLE);

	album->album = row_int(rows, i, K_ALBUM);
	album->there = row_int(rows, i, K_THERE) > 0;
	album->title = g_strdup(title != NULL ? title : axis_db_result_get_text(rows, i, K_LABEL));
	album->title_id = row_int(rows, i, K_TITLE_ID);
	album->where = g_ptr_array_new_with_free_func(g_free);
	album->says = g_ptr_array_new_with_free_func(g_free);
	album->places = g_ptr_array_new_with_free_func(g_free);
	return album;
}

/* The original of row @i is one of @album's. */
static void
album_add(
	AxisMusicFixKeptAlbum *album,
	AxisDbResult          *rows,
	guint                  i
){
	const gchar *from = axis_db_result_get_text(rows, i, K_FROM);
	const gchar *slash = from != NULL ? strrchr(from, '/') : NULL;
	const gchar *disk = axis_db_result_get_text(rows, i, K_DISK);
	const gchar *reason = axis_db_result_get_text(rows, i, K_REASON);
	g_autofree gchar *folder = slash != NULL ? g_strndup(from, (gsize)(slash - from)) : NULL;
	const gchar *root = axis_db_result_get_text(rows, i, K_ROOT);
	g_autofree gchar *name = axis_library_name_display(slash != NULL ? slash + 1 : from != NULL ? from : "");
	g_autofree gchar *place = axis_library_name_display(axis_db_result_get_text(rows, i, K_PLACE));
	g_autofree gchar *shown = folder != NULL ? axis_library_name_display(folder) : NULL;
	g_autofree gchar *where = g_strdup_printf("%s on %s", shown != NULL ? shown : "The top folder", disk != NULL ? disk :
		"a disk that Axis does not know any more");

	album->files++;
	album->bytes += (guint64)MAX(row_int(rows, i, K_SIZE), 0);
	if (!g_ptr_array_find_with_equal_func(album->where, where, g_str_equal, NULL))
		g_ptr_array_add(album->where, g_steal_pointer(&where));
	g_ptr_array_add(album->places, g_strdup_printf("%s: %s%s%s", name, root != NULL ? root : "", root != NULL ? "/" : "", place));
	/* (No look at a song comes to these.) */
	if (g_strcmp0(reason, "root_removed") == 0 || g_strcmp0(reason, "record_gone") == 0 || g_strcmp0(reason, "undone_changed") == 0)
		album->stays = TRUE;
	else if (reason != NULL)
		album->looks = TRUE;
	else
		album->until = MAX(album->until, row_int(rows, i, K_UNTIL));
	if (reason != NULL) {
		const gchar *words = axis_music_fix_file_reason_words(reason);
		g_autofree gchar *since = axis_web_format_time(row_int(rows, i, K_SINCE) * G_USEC_PER_SEC, "");

		g_ptr_array_add(album->says, g_strdup_printf("%s, since %s: %s.", name, since, words != NULL ? words :
			"Axis kept it"));
	}
}

static gboolean
load(
	AxisMusic         *self,
	AxisDbConn        *conn,
	gint64             of,
	AxisMusicFixKept  *kept,
	GError           **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *keep = NULL;
	AxisMusicFixKeptAlbum *album = NULL;
	gint64 last = -1;
	guint i;
	guint k;

	if (!axis_music_fix_kept_rows(conn, of, &rows, error))
		return FALSE;
	kept->keep_s = MAX(axis_music_recycle_retention(self), DAY_S);
	kept->albums = g_ptr_array_new_with_free_func(kept_album_free);
	keep = g_strdup_printf("%" ID, kept->keep_s);
	g_checksum_update(sum, (const guchar *)keep, -1);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		if (row_int(rows, i, K_ALBUM) != last) {
			last = row_int(rows, i, K_ALBUM);
			album = NULL;
			if (kept->albums->len < AXIS_MUSIC_FIX_KEPT_ALBUMS) {
				album = album_new(rows, i);
				g_ptr_array_add(kept->albums, album);
			} else {
				kept->more++;
			}
		}
		if (album == NULL)
			continue;
		album_add(album, rows, i);
		kept->files++;
		kept->bytes += (guint64)MAX(row_int(rows, i, K_SIZE), 0);
		g_string_append_printf(ids, "%s%s", ids->len > 1 ? "," : "", axis_db_result_get_text(rows, i, K_ID));
		for (k = 0; k < K_N; k++) {
			const gchar *text = axis_db_result_get_text(rows, i, k);

			/* (An empty text is not a missing one, and no two columns run into
			 * each other.) */
			g_checksum_update(sum, (const guchar *)(text != NULL ? "+" : "-"), 1);
			g_checksum_update(sum, (const guchar *)(text != NULL ? text : ""), text != NULL ? (gssize)strlen(text) + 1 : 1);
		}
	}
	g_string_append_c(ids, '}');
	kept->ids = g_string_free(g_steal_pointer(&ids), FALSE);
	kept->digest = g_strdup(g_checksum_get_string(sum));
	return TRUE;
}

typedef struct
{
	AxisMusic        *self;
	gint64            album;
	const gchar      *digest;	/* %NULL: only a look */
	const gchar      *by;
	AxisMusicFixKept *kept;
} KeptWork;

static gboolean
load_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	KeptWork *work = data;

	axis_music_fix_kept_clear(work->kept);
	memset(work->kept, 0, sizeof(*work->kept));
	return load(work->self, conn, work->album, work->kept, error);
}

gboolean
axis_music_fix_kept_load(
	AxisMusic         *self,
	gint64             album,
	AxisMusicFixKept  *kept,
	GError           **error
){
	KeptWork work = { self, album, NULL, NULL, kept };

	return axis_db_pool_transact(self->pool, "the originals that Fix tags keeps", load_work, &work, error);
}

static gboolean
end_work(
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	KeptWork *work = data;
	g_autoptr(AxisDbResult) locked = NULL;
	g_autofree gchar *kept_for = NULL;
	const gchar *params[1];
	guint ended = 0;
	guint i;

	/* (An undo, a run and another press wait; so does a look that would let go
	 * of one of these, or hold it for something else.) */
	if (!axis_music_fix_lock_presses(conn, error) || !load_work(conn, work, error))
		return FALSE;
	params[0] = work->kept->ids;
	if (!axis_db_conn_exec(conn, "SELECT id FROM import_recycle WHERE id = ANY ($1::bigint[]) ORDER BY id FOR UPDATE", 1, params,
	        &locked, error) ||
	    !load_work(conn, work, error))
		return FALSE;
	if (work->kept->files == 0 || g_strcmp0(work->kept->digest, work->digest) != 0 ||
	    axis_db_result_get_n_rows(locked) != work->kept->files) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "The originals that Axis keeps changed since the "
			"page was shown.");
		return FALSE;
	}
	if (!axis_music_fix_kept_end_rows(conn, work->kept->ids, work->kept->keep_s, &ended, error))
		return FALSE;
	if (ended != work->kept->files) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED, "The originals that Axis keeps changed since the "
			"page was shown.");
		return FALSE;
	}
	kept_for = axis_music_kept_for(work->kept->keep_s);
	for (i = 0; i < work->kept->albums->len; i++) {
		const AxisMusicFixKeptAlbum *album = g_ptr_array_index(work->kept->albums, i);
		g_autofree gchar *bytes = axis_web_browser_format_size(album->bytes);
		g_autofree gchar *text = g_strdup_printf("Let %u original file%s of Fix tags go (%s): the recycle folder keeps %s for %s "
			"more, and then Axis deletes %s for good.", album->files, album->files == 1 ? "" : "s", bytes,
			album->files == 1 ? "it" : "them", kept_for, album->files == 1 ? "it" : "them");
		g_autofree gchar *label = album->there ? axis_music_label_of(conn, album->title_id, error) : g_strdup(album->title);

		if (album->there && label == NULL)
			return FALSE;
		if (label != NULL && !axis_music_store_event(conn, album->there ? album->album : 0, album->there ? album->title_id : 0,
		        label, "changed", text, work->by, 0, 0, error))
			return FALSE;
	}
	return TRUE;
}

gboolean
axis_music_fix_kept_end(
	AxisMusic         *self,
	gint64             album,
	const gchar       *digest,
	const gchar       *by,
	AxisMusicFixKept  *kept,
	GError           **error
){
	KeptWork work = { self, album, digest, by, kept };

	return axis_db_pool_transact(self->pool, "end the hold of originals of Fix tags", end_work, &work, error);
}
