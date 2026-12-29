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
 * that they go to the recycle folder of the disk for the recycle period (or
 * for good when it keeps nothing), the songs only that copy holds, which
 * the album no longer has afterwards, that the other copy stays, and which
 * of the files Axis did not match to a track (of the album's own copy, they
 * go too; of a second copy, only its files matched to a track go, and the
 * others stay), and that Axis fetches none of it again.  The deletion is
 * the page's: when what it would do differs from what the page said, the
 * recycle folder's time and each file of each copy (its place, inode, size
 * and modification time) included, it is refused and the page is shown again.
 *
 * It moves files as Remove and recycle its files does, by the same steps
 * (axis-music-remove.c, axis_music_going_*()): each file of each copy is
 * looked at on the disk first, those that stay too, since the songs said to
 * be in another copy must be there, whole and readable; unless each of its
 * songs is in a copy that stays recognized for sure, "Get this album" is
 * switched off and that committed before the first file moves (once the own
 * copy is gone its second copies are recognized again, so none of them is
 * sure then); and when the transaction is lost after files moved, their records,
 * the album's history and what follows for the other copies are written
 * again on other connections, and the reply says what could not be.  Once
 * the own copy is gone, its second copies are recognized again before any
 * other folder (and, should a run stop before it records so, by the next
 * recognition: AXIS_MUSIC_COPY_STALE_SQL), and the album's search waits
 * for them.  Keep both takes the album off the list while its copies stay
 * as they are.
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

/* At most so many albums are listed, and so many names said of a copy
 * (and of the songs only it holds). */
#define ALBUMS_SHOWN 300
#define NAMES_SHOWN  50
#define SONGS_SHOWN  20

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

gchar *
axis_music_names_said(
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
 * size, codec, matched to a track of the album (linked to it, or, of a
 * second copy, fitting a song the album has elsewhere), the recording it is
 * of (of a song on no track, that song's file, less than 0:
 * AXIS_MUSIC_COPY_STALE_SQL), that song's title, its place on the album (0 when not known), its
 * modification time (FILES_MTIME), and whether it is in the copy's folder
 * (recognition lists a file that was moved away until it groups the folders
 * again). */
#define FILES_MTIME  12
#define FILES_INSIDE 14
#define FILES_SQL \
	"SELECT lf.id, lf.root_id, r.volume_id, r.rel_path AS root_path, lf.rel_path AS file_path, lf.inode, lf.size," \
	" coalesce(f.codec, m.codec) AS codec, f.id IS NOT NULL OR lf.id = ANY (u.second_files) AS matched," \
	" coalesce(f.recording_id, -f.file_id, u.second_recordings[array_position(u.second_files, lf.id)]) AS recording," \
	" coalesce(t.title, (SELECT mr.title FROM meta_music_recording mr WHERE mr.id = coalesce(f.recording_id," \
	"  u.second_recordings[array_position(u.second_files, lf.id)])), m.title) AS title," \
	" coalesce(t.medium * 1000 + t.position, 0) AS place, lf.mtime_sec, lf.mtime_nsec," \
	" u.id IS NULL OR (lf.root_id = u.root_id AND (u.path = '' OR left(lf.rel_path, length(u.path) + 1) = u.path || '/'))" \
	"  AS inside" \
	" FROM library_file lf JOIN library_root r ON r.id = lf.root_id" \
	" LEFT JOIN music_disk_unit u ON $2 <> 'a' AND u.id = substr($2, 2)::bigint AND u.album_id = $1::bigint" \
	" LEFT JOIN music_file f ON f.file_id = lf.id AND f.album_id = $1::bigint" \
	" LEFT JOIN meta_music_track t ON t.id = f.track_id" \
	" LEFT JOIN music_disk_file m ON m.file_id = lf.id WHERE lf.state = 'present' AND (CASE WHEN $2 = 'a'" \
	" THEN f.id IS NOT NULL ELSE lf.id = ANY (coalesce(u.file_ids, '{}'::bigint[])) END)"
#define FILES_ORDERED FILES_SQL " ORDER BY lf.id"

/* The songs only the copy holds: of its files matched to a track, the
 * recordings no other present file of the album is linked to and no other
 * second copy of it holds in a present file (recording, title), in the
 * album's order. */
#define LOST_SQL \
	"WITH x AS (" FILES_SQL ") SELECT l.recording, l.title FROM (SELECT DISTINCT ON (x.recording) x.recording," \
	" x.title, x.place, x.file_path FROM x WHERE x.matched AND x.recording IS NOT NULL" \
	" AND NOT EXISTS (SELECT 1 FROM music_file o JOIN library_file ol ON ol.id = o.file_id WHERE o.album_id = $1::bigint" \
	"  AND ol.state = 'present' AND coalesce(o.recording_id, -o.file_id) = x.recording AND ol.id NOT IN (SELECT y.id FROM x y))" \
	" AND NOT EXISTS (SELECT 1 FROM music_disk_unit s, unnest(s.second_files, s.second_recordings) AS sc (file_id," \
	"  recording_id) JOIN library_file sl ON sl.id = sc.file_id AND sl.state = 'present' WHERE s.album_id = $1::bigint" \
	"  AND s.state = 'sure' AND s.code = 'second_copy' AND s.gone_at IS NULL AND s.kind = 'album'" \
	"  AND sc.recording_id = x.recording AND sl.id NOT IN (SELECT y.id FROM x y))" \
	" ORDER BY x.recording, x.place, x.file_path) l ORDER BY l.place = 0, l.place, l.file_path"

/* How many of the copy's songs no copy that stays holds for sure, once this
 * one is gone ($3: it is the album's own).  For sure is a song linked in a
 * file of another folder recognized as the album's own (or, when none is, a
 * file that no folder still to be recognized or asked about holds), or,
 * unless the own copy goes, a song of another second copy: with the own copy
 * gone its second copies are recognized again (copy_settle()), and what that
 * finds is not known before.  (LOST_SQL's songs are among them.) */
#define UNSURE_SQL \
	"WITH x AS (" FILES_SQL ") SELECT count(*) FROM x WHERE x.matched AND (x.recording IS NULL OR (NOT EXISTS (SELECT 1" \
	" FROM music_file o JOIN library_file ol ON ol.id = o.file_id WHERE o.album_id = $1::bigint" \
	"  AND ol.state = 'present' AND coalesce(o.recording_id, -o.file_id) = x.recording AND ol.id NOT IN (SELECT y.id FROM x y)" \
	"  AND CASE WHEN EXISTS (SELECT 1 FROM music_disk_unit s WHERE " OWN_UNIT("s") ")" \
	"   THEN EXISTS (SELECT 1 FROM music_disk_unit s WHERE " OWN_UNIT("s") " AND ol.id = ANY (s.file_ids))" \
	"   ELSE NOT EXISTS (SELECT 1 FROM music_disk_unit s WHERE s.gone_at IS NULL AND s.state <> 'sure'" \
	"    AND ol.id = ANY (s.file_ids)) END)" \
	" AND ($3::boolean OR NOT EXISTS (SELECT 1 FROM music_disk_unit s, unnest(s.second_files, s.second_recordings)" \
	"  AS sc (file_id, recording_id) JOIN library_file sl ON sl.id = sc.file_id AND sl.state = 'present'" \
	"  WHERE s.album_id = $1::bigint AND s.state = 'sure' AND s.code = 'second_copy' AND s.gone_at IS NULL" \
	"  AND s.kind = 'album' AND sc.recording_id = x.recording AND sl.id NOT IN (SELECT y.id FROM x y)))))"
#define OWN_UNIT(s) \
	s ".album_id = $1::bigint AND " s ".state = 'sure' AND " s ".gone_at IS NULL AND " s ".kind = 'album'" \
	" AND coalesce(" s ".code, '') <> 'second_copy'"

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
	g_free(copy->files_digest);
	g_free(copy->places);
	g_free(copy->digest);
	if (copy->names != NULL)
		g_ptr_array_unref(copy->names);
	if (copy->lost != NULL)
		g_ptr_array_unref(copy->lost);
	if (copy->lost_ids != NULL)
		g_array_unref(copy->lost_ids);
	g_free(copy);
}

/* The copy @key's files read on @conn (FILES_ORDERED's rows in *@files),
 * its figures filled, whether deleting it switches "Get this album" off
 * (UNSURE_SQL), the digest of its files and of the songs only it holds
 * (LOST_SQL), and that of its files' places. */
static gboolean
copy_read(
	AxisDbConn     *conn,
	gint64          album_id,
	AxisMusicCopy  *copy,
	AxisDbResult  **files,
	GError        **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(AxisDbResult) lost = NULL;
	g_autoptr(AxisDbResult) unsure = NULL;
	g_autoptr(GArray) all = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autoptr(GPtrArray) formats = g_ptr_array_new_with_free_func(g_free);
	GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
	GChecksum *places;
	const gchar *params[3];
	guint i;

	params[0] = album;
	params[1] = copy->key;
	params[2] = copy->own ? "true" : "false";
	if (!axis_db_conn_exec(conn, FILES_ORDERED, 2, params, &rows, error) ||
	    !axis_db_conn_exec(conn, LOST_SQL, 2, params, &lost, error) ||
	    !axis_db_conn_exec(conn, UNSURE_SQL, 3, params, &unsure, error)) {
		g_checksum_free(sum);
		return FALSE;
	}
	g_clear_pointer(&copy->names, g_ptr_array_unref);
	g_clear_pointer(&copy->unmatched_names, g_ptr_array_unref);
	g_clear_pointer(&copy->lost, g_ptr_array_unref);
	g_clear_pointer(&copy->lost_ids, g_array_unref);
	g_clear_pointer(&copy->formats, g_free);
	g_clear_pointer(&copy->files_digest, g_free);
	g_clear_pointer(&copy->places, g_free);
	copy->switch_off = row_int(unsure, 0, 0) > 0;
	places = g_checksum_new(G_CHECKSUM_SHA256);
	all = axis_music_going_new();
	copy->songs = 0;
	copy->matched = 0;
	copy->unmatched = 0;
	copy->size = 0;
	copy->unmatched_names = g_ptr_array_new_with_free_func(g_free);
	copy->names = g_ptr_array_new_with_free_func(g_free);
	copy->lost = g_ptr_array_new_with_free_func(g_free);
	copy->lost_ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *path = axis_db_result_get_text(rows, i, 4);
		const gchar *codec = axis_db_result_get_text(rows, i, 7);
		gboolean matched = g_strcmp0(axis_db_result_get_text(rows, i, 8), "t") == 0;
		/* (Whether it goes, a second copy's file by its match: in the digest
		 * too.) */
		g_autofree gchar *line = g_strdup_printf("%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT ":%d:%"
			G_GINT64_FORMAT "\n", row_int(rows, i, 0), row_int(rows, i, 5), row_int(rows, i, 6), matched ? 1 : 0,
			row_int(rows, i, 9));
		const gchar *slash = path != NULL ? strrchr(path, '/') : NULL;
		gchar *shown = axis_library_name_display(slash != NULL ? slash + 1 : path != NULL ? path : "");
		gboolean known = FALSE;
		guint k;

		/* (Moved away since recognition grouped the folders: said where it
		 * is, as the page names the copy's folder.) */
		if (g_strcmp0(axis_db_result_get_text(rows, i, FILES_INSIDE), "t") != 0) {
			g_autofree gchar *whole = axis_library_name_display(path != NULL ? path : "");

			g_free(shown);
			shown = g_strdup_printf("%s (no longer in this folder)", whole);
		}
		axis_music_going_add(all, rows, i, FILES_MTIME);
		axis_music_going_digest(places, "file", &g_array_index(all, AxisMusicGoing, all->len - 1));
		g_checksum_update(sum, (const guchar *)line, -1);
		copy->songs++;
		copy->size += (guint64)MAX(row_int(rows, i, 6), 0);
		if (matched) {
			copy->matched++;
		} else {
			copy->unmatched++;
			g_ptr_array_add(copy->unmatched_names, g_strdup(shown));
		}
		/* (Of a second copy, only the files matched to a track go.) */
		if (matched || copy->own)
			g_ptr_array_add(copy->names, shown);
		else
			g_free(shown);
		if (codec != NULL) {
			g_autofree gchar *upper = g_ascii_strup(codec, -1);

			for (k = 0; k < formats->len && !known; k++)
				known = strcmp(g_ptr_array_index(formats, k), upper) == 0;
			if (!known)
				g_ptr_array_add(formats, g_steal_pointer(&upper));
		}
	}
	for (i = 0; i < axis_db_result_get_n_rows(lost); i++) {
		const gchar *title = axis_db_result_get_text(lost, i, 1);
		gint64 recording = row_int(lost, i, 0);
		g_autofree gchar *line = g_strdup_printf("lost:%" G_GINT64_FORMAT "\n", recording);

		g_checksum_update(sum, (const guchar *)line, -1);
		g_ptr_array_add(copy->lost, g_strdup(title != NULL ? title : "a song"));
		g_array_append_val(copy->lost_ids, recording);
	}
	g_ptr_array_add(formats, NULL);
	copy->formats = formats->len > 1 ? g_strjoinv(", ", (gchar **)formats->pdata) : g_strdup("");
	copy->files_digest = g_strdup(g_checksum_get_string(sum));
	g_checksum_free(sum);
	copy->places = g_strdup(g_checksum_get_string(places));
	g_checksum_free(places);
	if (files != NULL)
		*files = g_steal_pointer(&rows);
	return TRUE;
}

/* The digest of what @copy's page states as a fact, which the deletion must
 * find unchanged: the album's name, how long the recycle folder keeps a
 * file, the copy, its files, where each is and as what, and the songs only it
 * holds, whether "Get this album" goes off, and the copies that stay with
 * each of their files.  (Not part of the copies' signature: Keep both holds while the
 * copies are as they are, whatever the recycle folder's time.) */
static gchar *
page_digest(
	const AxisMusicCopies *copies,
	const AxisMusicCopy   *copy
){
	GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree gchar *head = g_strdup_printf("album:%s\nkept:%" G_GINT64_FORMAT "\ncopy:%s:%s:%s:%s\nfiles:%s\n"
		"places:%s\noff:%d\n",
		copies->label, copies->retention_s, copy->key, copy->root_name, copy->folder, copy->reason != NULL ?
		copy->reason : "", copy->files_digest, copy->places, copy->switch_off ? 1 : 0);
	gchar *digest;
	guint i;

	g_checksum_update(sum, (const guchar *)head, -1);
	for (i = 0; i < copies->copies->len; i++) {
		const AxisMusicCopy *other = g_ptr_array_index(copies->copies, i);
		g_autofree gchar *line = other == copy ? NULL : g_strdup_printf("stay:%s:%s:%s:%s\n", other->key,
			other->root_name, other->folder, other->places);

		if (line != NULL)
			g_checksum_update(sum, (const guchar *)line, -1);
	}
	digest = g_strdup(g_checksum_get_string(sum));
	g_checksum_free(sum);
	return digest;
}

/* The copies listed (@retention_s: how long the recycle folder keeps a file
 * now; @album_id 0: every album that has a second one), on @conn. */
static gboolean
copies_on(
	AxisDbConn   *conn,
	gint64        album_id,
	gint64        retention_s,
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
			current->retention_s = retention_s;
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
		/* (A copy whose files are all gone since, or none of whose files is
		 * a song of the album, is no copy.) */
		if (copy->matched == 0) {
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
			AxisMusicCopy *copy = g_ptr_array_index(c->copies, k);

			copy->digest = page_digest(c, copy);
			g_checksum_update(sum, (const guchar *)copy->key, -1);
			g_checksum_update(sum, (const guchar *)":", 1);
			g_checksum_update(sum, (const guchar *)copy->files_digest, -1);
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
	ok = copies_on(conn, album_id, axis_music_recycle_retention(self), album_id > 0, albums, error);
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

/* What Delete this copy does, read under the album's lock. */
typedef struct
{
	GPtrArray       *albums;
	AxisMusicCopies *copies;	/* of @albums */
	AxisMusicCopy   *copy;		/* of @copies */
	AxisDbResult    *files;		/* the copy's */
	GArray          *going;		/* AxisMusicGoing: of @files, those that go */
	gint64           title_id;
} CopyPlan;

static void
copy_plan_clear(CopyPlan *plan)
{
	g_clear_pointer(&plan->going, g_array_unref);
	g_clear_pointer(&plan->files, axis_db_result_free);
	g_clear_pointer(&plan->albums, g_ptr_array_unref);
	memset(plan, 0, sizeof(*plan));
}

static gboolean
copy_changed(GError **error)
{
	return refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "what deleting this copy does changed after the page was shown. Read "
		"what it does now, and confirm again");
}

/* The album, locked in a transaction begun on @conn, and what deleting its
 * copy @key does (@plan): refused, nothing changed, unless it is what
 * @digest says and can be done now. */
static gboolean
copy_plan_locked(
	AxisMusic    *self,
	AxisDbConn   *conn,
	gint64        album_id,
	const gchar  *key,
	const gchar  *digest,
	CopyPlan     *plan,
	GError      **error
){
	g_autoptr(AxisDbResult) locked = NULL;
	g_autoptr(AxisDbResult) open = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *again = NULL;
	const gchar *params[1];
	guint i;

	params[0] = album;
	if (!axis_db_conn_begin(conn, error) ||
	    !axis_db_conn_exec(conn, "SELECT title_id FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, params, &locked,
	        error))
		return FALSE;
	if (axis_db_result_get_n_rows(locked) == 0)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "Axis no longer manages this album");
	plan->title_id = row_int(locked, 0, 0);
	if (!axis_db_conn_exec(conn, AXIS_MUSIC_ALBUM_OPEN_SQL, 1, params, &open, error))
		return FALSE;
	if (row_int(open, 0, 0) > 0 || row_int(open, 0, 1) > 0)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "an import or a download of this album is open. Let it finish or "
			"dismiss it, then delete the copy");
	if (!copies_on(conn, album_id, axis_music_recycle_retention(self), TRUE, &plan->albums, error))
		return FALSE;
	plan->copies = plan->albums->len > 0 ? g_ptr_array_index(plan->albums, 0) : NULL;
	for (i = 0; plan->copies != NULL && i < plan->copies->copies->len && plan->copy == NULL; i++) {
		AxisMusicCopy *c = g_ptr_array_index(plan->copies->copies, i);

		if (strcmp(c->key, key) == 0)
			plan->copy = c;
	}
	if (plan->copy == NULL || plan->copies->copies->len < 2)
		return refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "this album no longer has a second copy there, and Axis never "
			"deletes an album's only copy");
	/* (What the page said: these files, for this long, and these songs
	 * lost, or none.) */
	if (digest == NULL || strcmp(digest, plan->copy->digest) != 0)
		return copy_changed(error);
	/* (Read again for its files: still what the page said, or nothing.) */
	if (!copy_read(conn, album_id, plan->copy, &plan->files, error))
		return FALSE;
	again = page_digest(plan->copies, plan->copy);
	if (strcmp(digest, again) != 0)
		return copy_changed(error);
	plan->going = axis_music_going_new();
	for (i = 0; i < axis_db_result_get_n_rows(plan->files); i++) {
		/* (Of a second copy, a file that is not a track of the album stays.) */
		if (!plan->copy->own && g_strcmp0(axis_db_result_get_text(plan->files, i, 8), "t") != 0)
			continue;
		/* (The page says that the files of a folder go, and this one was
		 * taken out of it.) */
		if (g_strcmp0(axis_db_result_get_text(plan->files, i, FILES_INSIDE), "t") != 0) {
			g_autofree gchar *path = axis_library_name_display(axis_db_result_get_text(plan->files, i, 4));

			g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, "a file of this copy was moved out of its "
				"folder, to %s, so nothing was deleted. Axis looks at the folder again by itself, and then lists what is "
				"left in it. Open this page again in a few minutes", path);
			return FALSE;
		}
		axis_music_going_add(plan->going, plan->files, i, FILES_MTIME);
		g_array_index(plan->going, AxisMusicGoing, plan->going->len - 1).recording = row_int(plan->files, i, 9);
	}
	return TRUE;
}

/* Each file of the copy at its place on the disk, and each song of the
 * copies that stay there too, whole and readable, as the last scan recorded
 * it: the page says that these keep the album's songs, and a folder renamed
 * or emptied since, or a disk that is not mounted, would leave none. */
static gboolean
copies_there(
	AxisMusic       *self,
	AxisDbConn      *conn,
	const CopyPlan  *plan,
	GError         **error
){
	static const gchar stays[] = "the album's copies stay as they are";
	guint i;

	if (!axis_music_going_all_there(self, plan->going, "this copy", stays, error))
		return FALSE;
	for (i = 0; i < plan->copies->copies->len; i++) {
		AxisMusicCopy *other = g_ptr_array_index(plan->copies->copies, i);
		g_autoptr(AxisDbResult) files = NULL;
		g_autoptr(GArray) staying = NULL;
		g_autofree gchar *of = NULL;
		g_autofree gchar *places = NULL;
		guint k;

		if (other == plan->copy)
			continue;
		places = g_strdup(other->places);
		if (!copy_read(conn, plan->copies->album_id, other, &files, error))
			return FALSE;
		if (strcmp(places, other->places) != 0)
			return copy_changed(error);
		staying = axis_music_going_new();
		for (k = 0; k < axis_db_result_get_n_rows(files); k++) {
			if (g_strcmp0(axis_db_result_get_text(files, k, 8), "t") != 0)
				continue;
			axis_music_going_add(staying, files, k, FILES_MTIME);
			g_array_index(staying, AxisMusicGoing, staying->len - 1).stays = TRUE;
		}
		of = g_strdup_printf("the copy that stays (%s%s%s)", other->folder, other->folder[0] != '\0' ? ", in " : "",
			other->root_name);
		if (!axis_music_going_all_there(self, staying, of, stays, error))
			return FALSE;
	}
	return TRUE;
}

/* What follows once files of the copy went, on @conn's transaction.  Its own
 * copy gone, the album's second copies are recognized again, before any
 * other folder (one of them is its folder then), with the job queued in the
 * transaction.  (A run killed after a file went and before this commits
 * leaves a second copy whose songs the album lacks: the next recognition
 * finds it, AXIS_MUSIC_COPY_STALE_SQL.)  And the album's history told of
 * @text. */
static gboolean
copy_settle(
	AxisMusic       *self,
	AxisDbConn      *conn,
	const CopyPlan  *plan,
	const gchar     *text,
	const gchar     *user,
	GError         **error
){
	g_autofree gchar *album = int_text(plan->copies->album_id);
	const gchar *params[1];

	params[0] = album;
	if (plan->copy->own &&
	    (!axis_db_conn_exec(conn, "UPDATE music_album SET folder = NULL, updated_at = now() WHERE id = $1::bigint", 1,
	        params, NULL, error) ||
	     !axis_db_conn_exec(conn, "UPDATE music_disk_unit SET state = 'pending', code = NULL, reason = NULL,"
	        " looked_at = NULL, asked_at = now(), " AXIS_MUSIC_COPY_ANSWER_SQL " WHERE album_id = $1::bigint"
	        " AND state = 'sure' AND code = 'second_copy'", 1, params, NULL, error) ||
	     !axis_music_identify_queue(self, conn, error)))
		return FALSE;
	return axis_db_conn_exec(conn, "DELETE FROM music_copies_kept WHERE album_id = $1::bigint", 1, params, NULL,
			error) &&
		axis_music_store_event(conn, plan->copies->album_id, plan->title_id, plan->copies->label, "copy_deleted", text,
			user, 0, 0, error);
}

/* The same on a connection of its own, the action's transaction lost.
 * %FALSE when it could not be. */
static gboolean
copy_settle_again(
	AxisMusic       *self,
	const CopyPlan  *plan,
	const gchar     *text,
	const gchar     *user
){
	g_autoptr(GError) local = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, &local);
	gboolean ok;

	ok = conn != NULL && axis_db_conn_begin(conn, &local) && copy_settle(self, conn, plan, text, user, &local) &&
		axis_db_conn_commit(conn, &local);
	if (conn != NULL) {
		axis_db_conn_rollback(conn, NULL);
		axis_db_pool_release(self->pool, conn);
	}
	if (!ok)
		g_warning("music: the history of album %" G_GINT64_FORMAT " could not be written after files of a copy of it "
			"went to the recycle folder (%s). The event: %s", plan->copies->album_id, local != NULL ? local->message :
			"unknown", text);
	return ok;
}

/* Whether the action's transaction was committed after all, and only the
 * answer to its commit was lost: the files' records are made on it, so the
 * first one's is there. */
static gboolean
was_committed(
	AxisMusic     *self,
	const GArray  *going
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(g_array_index(going, AxisMusicGoing, 0).recycle_row);
	const gchar *params[1];

	params[0] = id;
	return axis_db_pool_exec(self->pool, "SELECT 1 FROM import_recycle WHERE id = $1::bigint AND state = 'kept'", 1,
			params, &row, NULL) && axis_db_result_get_n_rows(row) > 0;
}

/* The songs only the copy held whose file went (all of them, unless Axis
 * stopped part-way): " 2 songs were in this copy only, ...", or "". */
static gchar *
lost_words(const CopyPlan *plan)
{
	g_autoptr(GPtrArray) gone = g_ptr_array_new();
	g_autofree gchar *songs = NULL;
	guint i;

	for (i = 0; i < plan->copy->lost->len; i++) {
		gboolean went = FALSE;
		guint k;

		for (k = 0; k < plan->going->len && !went; k++) {
			const AxisMusicGoing *g = &g_array_index(plan->going, AxisMusicGoing, k);

			went = g->moved && g->recording == g_array_index(plan->copy->lost_ids, gint64, i);
		}
		if (went)
			g_ptr_array_add(gone, g_ptr_array_index(plan->copy->lost, i));
	}
	if (gone->len == 0)
		return g_strdup("");
	songs = axis_music_names_said(gone, SONGS_SHOWN);
	return g_strdup_printf(" %u song%s %s in this copy only, so the album no longer has %s: %s.", gone->len,
		gone->len == 1 ? "" : "s", gone->len == 1 ? "was" : "were", gone->len == 1 ? "it" : "them", songs);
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
	CopyPlan first;
	CopyPlan plan;
	g_autoptr(GError) stopped = NULL;
	g_autoptr(GError) unsaved = NULL;
	g_autoptr(GString) said = NULL;
	g_autofree gchar *album = int_text(album_id);
	g_autofree gchar *text = NULL;
	g_autofree gchar *lost = NULL;
	const gchar *params[1];
	AxisDbConn *conn;
	gboolean was_on = FALSE;
	gboolean settled = TRUE;
	gboolean ok = FALSE;
	guint unrecorded = 0;
	guint going;

	g_return_val_if_fail(self != NULL && key != NULL && moved != NULL, FALSE);

	*moved = 0;
	if (self->import == NULL)
		return refuse(error, AXIS_MUSIC_ERROR_REFUSED, "the import of music is not running, and only the import "
			"moves files into the recycle folder");
	if (!axis_music_moving_begin(self, album_id, &conn, error))
		return FALSE;
	memset(&first, 0, sizeof(first));
	memset(&plan, 0, sizeof(plan));
	params[0] = album;
	/* First, with nothing moved: what the page said, each file at its place,
	 * and, unless a copy that stays holds each song for sure, "Get this album"
	 * off, committed, so that however the run ends nothing downloads the songs
	 * again. */
	if (!copy_plan_locked(self, conn, album_id, key, digest, &first, error) || !copies_there(self, conn, &first, error))
		goto out;
	/* (A commit that fails may have been made, its answer lost: the switch is
	 * put back then too.) */
	if ((first.copy->switch_off && !axis_music_get_switch(conn, album_id, first.title_id, first.copies->label, FALSE,
	        first.copy->lost->len > 0 ? "Get this album was switched off by Delete this copy, before it moves the first "
	        "file, so that Axis does not download again the songs that only this copy holds."
	        AXIS_MUSIC_SWITCHED_OFF_NOTE : "Get this album was switched off by Delete this copy, before it moves the first "
	        "file, so that Axis does not download these songs again: it is not sure yet that another copy holds each of "
	        "them." AXIS_MUSIC_SWITCHED_OFF_NOTE, user, &was_on, error)) || !axis_db_conn_commit(conn, error))
		goto nothing;
	if (self->moving_hook != NULL)
		self->moving_hook(self, album_id, self->moving_hook_data);
	/* Then the files, in a transaction that holds the album again, and only
	 * if all is still as it was.  (The links of its songs held, as the import
	 * holds them.) */
	if (!copy_plan_locked(self, conn, album_id, key, digest, &plan, error) ||
	    !axis_db_conn_exec(conn, "SELECT f.id FROM music_file f WHERE f.album_id = $1::bigint FOR UPDATE", 1, params,
	        NULL, error))
		goto nothing;
	going = plan.going->len;
	(void)axis_music_going_move(self, conn, plan.copies->label, plan.going, user, moved, &stopped);
	if (*moved == 0) {
		g_set_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "nothing went to the recycle folder, and the "
			"album's copies stay as they are: %c%s", stopped != NULL ? g_ascii_tolower(stopped->message[0]) : 'n',
			stopped != NULL ? stopped->message + 1 : "o file of this copy is left");
		goto nothing;
	}
	lost = lost_words(&plan);
	text = g_strdup_printf("Deleted a copy of this album on Duplicates. %u audio file%s from %s%s in %s went to "
		"the recycle folder of the disk.%s%s", *moved, *moved == 1 ? "" : "s", plan.copy->folder[0] != '\0' ?
		"the folder " : "the top of the folder", plan.copy->folder, plan.copy->root_name, lost, *moved < going ?
		" Axis stopped before the rest, so the copy's other files stay where they are." : "");
	if (!copy_settle(self, conn, &plan, text, user, &unsaved) || !axis_db_conn_commit(conn, &unsaved)) {
		/* The files went, whatever became of the transaction: their records
		 * again, and what follows, on connections of their own (the album's
		 * lock goes first). */
		axis_db_conn_rollback(conn, NULL);
		if (!was_committed(self, plan.going)) {
			unrecorded = axis_music_going_record_again(self, album_id, plan.copies->label, plan.going, user);
			settled = copy_settle_again(self, &plan, text, user);
		}
		/* (Stopped because the database went, or at a record made since:
		 * said once, below.) */
		if (g_array_index(plan.going, AxisMusicGoing, *moved - 1).unrecorded_at_move)
			g_clear_error(&stopped);
	}
	if (*moved == going && unrecorded == 0 && settled && stopped == NULL) {
		g_message("music: a copy of album %" G_GINT64_FORMAT " deleted by %s: %u files to the recycle folder",
			album_id, user != NULL ? user : "Axis", *moved);
		ok = TRUE;
		goto out;
	}
	/* What went, what stays, what the album lost, and why Axis stopped. */
	said = g_string_new(NULL);
	if (*moved < going)
		g_string_append_printf(said, "%u of the %u audio files of this copy went to the recycle folder of the disk, and "
			"the other %u %s.", *moved, going, going - *moved, going - *moved == 1 ? "stays where it is" :
			"stay where they are");
	else
		g_string_append_printf(said, "%s of this copy went to the recycle folder of the disk.", going == 1 ?
			"The one audio file" : "All the audio files");
	g_string_append(said, lost);
	if (plan.copy->lost->len > 0)
		g_string_append(said, " Get this album is off, so that Axis does not download again the songs that only "
			"this copy held.");
	else if (plan.copy->switch_off)
		g_string_append(said, " Get this album is off, so that Axis does not download these songs again while it is not "
			"sure that another copy holds each of them.");
	if (stopped != NULL)
		g_string_append_printf(said, " Axis stopped there: %c%s", g_ascii_tolower(stopped->message[0]),
			stopped->message + 1);
	else
		g_string_append_printf(said, " The database failed before Axis had finished (%s).", unsaved != NULL ?
			unsaved->message : "unknown");
	/* (Of a record that failed at its move, @stopped says so itself.) */
	if (unrecorded > 0) {
		if (said->str[said->len - 1] != '.')
			g_string_append_c(said, '.');
		g_string_append(said, " The library still lists some of the files that went: the cleanup job puts that right by "
			"itself within the hour.");
	}
	if (!settled) {
		if (said->str[said->len - 1] != '.')
			g_string_append_c(said, '.');
		g_string_append(said, " The album's history could not be told of this.");
	}
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, said->str);
	goto out;

nothing:
	/* This action moved nothing. */
	axis_db_conn_rollback(conn, NULL);
	if (was_on)
		axis_music_get_switch_back(self, album_id, first.title_id, first.copies->label, first.going, "Get this album is "
			"on again: Delete this copy moved nothing.", user, error);
out:
	axis_music_moving_end(self, album_id, conn);
	copy_plan_clear(&first);
	copy_plan_clear(&plan);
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
	if (!axis_db_conn_begin(conn, error) ||
	    !copies_on(conn, album_id, axis_music_recycle_retention(self), TRUE, &albums, error))
		goto out;
	copies = albums->len > 0 ? g_ptr_array_index(albums, 0) : NULL;
	if (copies == NULL) {
		refuse(error, AXIS_MUSIC_ERROR_NOT_FOUND, "this album has only one copy now");
		goto out;
	}
	if (signature == NULL || strcmp(signature, copies->signature) != 0) {
		refuse(error, AXIS_MUSIC_ERROR_EXPIRED, "the album's copies changed after the page was shown. Read it "
			"again");
		goto out;
	}
	params[0] = album;
	params[1] = copies->signature;
	params[2] = user != NULL ? user : "Axis";
	text = g_strdup_printf("Kept both copies of this album on Duplicates. The %u copies stay as they are, and "
		"Duplicates no longer lists the album until a copy changes.", copies->copies->len);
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
	g_autofree gchar *summary = g_strdup_printf("The library holds %u copies of this album. Axis does not choose "
		"between them, and each stays until you delete it.", copies->copies->len);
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
		g_autofree gchar *songs = g_strdup_printf("%u", copy->matched);
		HtmxTr *tr = htmx_tr_new();
		HtmxTd *folder = htmx_td_new();
		HtmxTd *action = htmx_td_new();

		ADD(folder, axis_web_storage_text(NULL, where));
		ADD(folder, axis_web_storage_text("range-detail", copy->own ? "The album's own copy. Its songs are linked "
			"here." : "A second copy, recognized on disk."));
		if (admin) {
			g_autofree gchar *href = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete?copy=%s",
				copies->album_id, copy->key);
			AxisWebActionRow *row = axis_web_action_row_new(request);

			/* The copy's own row of actions: what deletes, last, to its page
			 * that confirms. */
			axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, href, "Delete this copy");
			ADD(action, axis_web_action_row_end(row));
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
	ADD(part, axis_web_storage_text(NULL, "Albums that the library holds more than one copy of: the album's own "
		"copy, where its songs are linked, and each folder that Axis recognized as a second copy of it. Axis never "
		"chooses between them and removes nothing by itself. Delete this copy opens a page that says what happens "
		"before anything is deleted: which audio files of that copy go to the recycle folder of its disk, which "
		"songs only that copy holds, and what stays. Keep both takes the album off this list and leaves its copies "
		"as they are."));
	if (figures == NULL || figures->error != NULL) {
		g_autofree gchar *text = g_strdup_printf("Axis could not read the duplicates of music (%s).", figures != NULL &&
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

	if (work->keep)
		(void)axis_music_copies_keep(self, work->album_id, work->signature, work->user, &work->error);
	else if (work->post) {
		if (!axis_music_copy_delete(self, work->album_id, work->key, work->digest, work->user, &work->moved,
		        &work->error) && g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED))
			(void)axis_music_copies_list(self, work->album_id, &work->albums, NULL);
	} else
		(void)axis_music_copies_list(self, work->album_id, &work->albums, &work->error);
}

gint64
axis_music_recycle_retention(AxisMusic *self)
{
	if (self->settings != NULL && axis_settings_lookup(self->settings, AXIS_IMPORT_SETTING_RETENTION, NULL) != NULL)
		return axis_settings_get_duration(self->settings, AXIS_IMPORT_SETTING_RETENTION);
	return 2 * 86400;
}

gchar *
axis_music_kept_for(gint64 seconds)
{
	if (seconds % 86400 == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT " %s", seconds / 86400, seconds == 86400 ? "day" : "days");
	if (seconds % 3600 == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT " %s", seconds / 3600, seconds == 3600 ? "hour" : "hours");
	return g_strdup_printf("%" G_GINT64_FORMAT " seconds", seconds);
}

/* The confirmation: what happens, exactly.  @changed: shown again after a
 * deletion that was refused because what it does changed. */
static HtmxResponse *
confirm_page(
	HtmxRequest      *request,
	AxisMusicCopies  *copies,
	AxisMusicCopy    *copy,
	gboolean          changed
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *title = g_strdup_printf("Delete a copy of %s", copies->label);
	g_autofree gchar *where = folder_words(copy);
	g_autofree gchar *names = axis_music_names_said(copy->names, NAMES_SHOWN);
	g_autofree gchar *kept = axis_music_kept_for(copies->retention_s);
	g_autofree gchar *formats = copy->formats[0] != '\0' ? g_strdup_printf(" (%s)", copy->formats) : g_strdup("");
	g_autofree gchar *action = g_strdup_printf("/music/duplicates/%" G_GINT64_FORMAT "/delete", copies->album_id);
	g_autofree gchar *what = NULL;
	g_autofree gchar *others = NULL;
	/* ("of A Folder/Copperfen Nights, in music"; "that are tracks of the
	 * album, from B Folder/Copperfen Nights in music".) */
	g_autofree gchar *which = copy->own ? g_strdup_printf("of %s", where) : g_strdup_printf("that %s, from %s in %s",
		copy->names->len == 1 ? "is a track of the album" : "are tracks of the album", copy->folder[0] != '\0' ?
		copy->folder : "the top of the folder", copy->root_name);
	g_autoptr(GPtrArray) stay = g_ptr_array_new_with_free_func(g_free);
	HtmxNode *card = axis_web_storage_card("What happens");
	HtmxNode *form;
	HtmxResponse *response;
	guint going = copy->names->len;
	guint i;

	for (i = 0; i < copies->copies->len; i++) {
		const AxisMusicCopy *other = g_ptr_array_index(copies->copies, i);

		if (other != copy)
			g_ptr_array_add(stay, folder_words(other));
	}
	others = axis_music_names_said(stay, 5);
	{
		HtmxHeading *h1 = htmx_h1_new();

		htmx_node_set_text_content(HTMX_NODE(h1), title);
		ADD(content, h1);
	}
	if (changed)
		ADD(content, axis_web_storage_text("notice notice-warning", "Nothing was deleted: what deleting this copy does "
			"changed after this page was shown. This is what it does now. Read it again, and confirm if you still want "
			"it."));
	what = copies->retention_s == 0 ? g_strdup_printf("Axis deletes the %u audio file%s %s: %s go%s to the recycle "
		"folder of the disk, which keeps nothing (import.recycle_retention is 0), so %s %s deleted for good at the "
		"next cleanup.", going, going == 1 ? "" : "s", which, going == 1 ? "it" : "they", going == 1 ? "es" : "",
		going == 1 ? "it" : "they", going == 1 ? "is" : "are") :
		g_strdup_printf("Axis moves the %u audio file%s %s%s%s to the recycle folder of the disk (.axis-recycle at "
		"its top). It keeps %s there for %s, then deletes %s for good. Until then, an administrator can put %s back "
		"from Recycled duplicates, as files of no album, and Axis then recognizes their folder again.", going,
		going == 1 ? "" : "s", which, formats, copy->own ? "" : ",", going == 1 ? "it" : "them", kept,
		going == 1 ? "it" : "them", going == 1 ? "it" : "them");
	ADD(card, axis_web_storage_text(NULL, what));
	{
		g_autofree gchar *list = g_strdup_printf("The files: %s.", names);

		ADD(card, axis_web_storage_text(NULL, list));
	}
	/* The songs only this copy holds: named, and what becomes of them. */
	if (copy->lost->len > 0) {
		g_autofree gchar *songs = axis_music_names_said(copy->lost, SONGS_SHOWN);
		guint n = copy->lost->len;
		g_autofree gchar *text = g_strdup_printf("%u song%s of the album %s in this copy only: %s. No other copy "
			"holds %s, so the album will no longer have %s. %s", n, n == 1 ? "" : "s", n == 1 ? "is" : "are", songs,
			n == 1 ? "it" : "them", n == 1 ? "it" : "them", copies->retention_s == 0 ? (n == 1 ? "It is deleted for good "
			"with the other files." : "They are deleted for good with the other files.") : n == 1 ? "It goes to the "
			"recycle folder with the other files, and is deleted for good after that time." : "They go to the "
			"recycle folder with the other files, and are deleted for good after that time.");

		ADD(card, axis_web_storage_text("notice notice-warning", text));
	}
	if (copy->own && copy->unmatched > 0) {
		g_autofree gchar *unmatched = axis_music_names_said(copy->unmatched_names, NAMES_SHOWN);
		g_autofree gchar *text = g_strdup_printf("%u of them %s not matched to a track of the album: %s. %s too.",
			copy->unmatched, copy->unmatched == 1 ? "is a file Axis has" : "are files Axis has", unmatched,
			copy->unmatched == 1 ? "It goes" : "They go");

		ADD(card, axis_web_storage_text("notice notice-warning", text));
	} else if (!copy->own) {
		g_autofree gchar *text = g_strdup_printf("This is a second copy. Axis linked none of its files to the album's "
			"songs, which are linked to the other copy. What Axis found when it recognized this folder: %s",
			copy->reason != NULL ? copy->reason : "nothing more.");

		ADD(card, axis_web_storage_text("notice notice-warning", text));
		if (copy->unmatched > 0) {
			g_autofree gchar *unmatched = axis_music_names_said(copy->unmatched_names, NAMES_SHOWN);
			g_autofree gchar *stays = g_strdup_printf("%u other audio file%s of this folder %s not a track of the "
				"album, so %s: %s. Once Axis sees that the folder changed, Music on disk may ask you about %s.",
				copy->unmatched, copy->unmatched == 1 ? "" : "s", copy->unmatched == 1 ? "is" : "are",
				copy->unmatched == 1 ? "it stays" : "they stay", unmatched, copy->unmatched == 1 ? "it" : "them");

			ADD(card, axis_web_storage_text(NULL, stays));
		}
	}
	{
		g_autofree gchar *text = g_strdup_printf("%s stays as it is. The folder itself stays too, with every other "
			"file in it, such as a cover or a log.%s", others, copy->own ? " Axis then recognizes "
			"the other copy again, before the other folders it has to look at, and links to the album the songs it "
			"holds. Until then, the album's search waits, so that Get this album does not look for them." : "");

		ADD(card, axis_web_storage_text(NULL, text));
	}
	/* Whether Axis fetches any of it again, and what it does when it cannot
	 * go on. */
	if (copy->lost->len > 0) {
		g_autofree gchar *text = g_strdup_printf("Axis does not download %s again: before the first file moves, it "
			"switches Get this album off. To have %s again, %sswitch Get this album on, on the album's page.",
			copy->lost->len == 1 ? "that song" : "those songs", copy->lost->len == 1 ? "it" : "them",
			copies->retention_s == 0 ? "" : "put the files back from Recycled duplicates, or ");

		ADD(card, axis_web_storage_text(NULL, text));
	} else if (copy->switch_off) {
		ADD(card, axis_web_storage_text(NULL, "Axis is not sure yet that another copy holds each song of the album that "
			"this copy holds. So that it does not download these songs again, it switches Get this album off before the "
			"first file moves. To let Axis look for the songs that the album lacks, switch Get this album on, on the "
			"album's page, once Axis has recognized the other copy."));
	} else {
		ADD(card, axis_web_storage_text(NULL, "Another copy holds each song of the album that this copy holds, so Axis "
			"downloads nothing in place of these files, and Get this album stays as it is."));
	}
	ADD(card, axis_web_storage_text(NULL, "If a file cannot be moved, Axis stops there: the files it moved are in the "
		"recycle folder, the others stay, and the album's history says so."));
	ADD(card, axis_web_storage_text(NULL, "Before the first file moves, Axis looks for each of these files, and for each "
		"song of a copy that stays, on the disk. If a file that goes is not the one that the last scan recorded, or a song "
		"that stays is missing, empty, changed since or cannot be read, for example because its disk is not mounted, "
		"nothing is moved."));
	ADD(content, card);
	{
		g_autofree gchar *back = g_strdup_printf("/duplicates#duplicates-music-%" G_GINT64_FORMAT, copies->album_id);
		AxisWebActionRow *row = axis_web_action_row_new(request);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Keep this copy");
		form = axis_web_action_row_post(row, AXIS_WEB_ACTION_DANGER, action, copies->retention_s == 0 ?
			"Delete this copy for good" : "Delete this copy");
		axis_web_auth_add(form, axis_web_auth_hidden("copy", copy->key));
		axis_web_auth_add(form, axis_web_auth_hidden("digest", copy->digest));
		ADD(content, axis_web_action_row_end(row));
	}
	response = axis_web_page_respond(request, title, HTMX_NODE(content));
	if (changed)
		htmx_response_set_status(response, 409);
	return response;
}

/* The copy @key of the one album listed in @albums, or %NULL. */
static gboolean
copy_found(
	GPtrArray         *albums,
	const gchar       *key,
	AxisMusicCopies  **copies,
	AxisMusicCopy    **copy
){
	guint i;

	*copies = NULL;
	*copy = NULL;
	if (albums == NULL || albums->len == 0)
		return FALSE;
	*copies = g_ptr_array_index(albums, 0);
	for (i = 0; i < (*copies)->copies->len; i++) {
		AxisMusicCopy *c = g_ptr_array_index((*copies)->copies, i);

		if (strcmp(c->key, key) == 0) {
			*copy = c;
			return TRUE;
		}
	}
	return FALSE;
}

static HtmxResponse *
copy_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	CopyWork *work = data;
	AxisMusicCopies *copies = NULL;
	AxisMusicCopy *copy = NULL;

	(void)self;
	if (work->error != NULL) {
		g_autofree gchar *message = NULL;
		guint status;

		/* Refused because what it does changed: the page again, as it is
		 * now. */
		if (work->post && !work->keep && g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED) &&
		    copy_found(work->albums, work->key, &copies, &copy))
			return confirm_page(request, copies, copy, TRUE);
		if (work->error->domain != AXIS_MUSIC_ERROR && !(work->post && work->moved > 0))
			return axis_web_internal_error(request, work->error);
		message = g_strdup_printf("%c%s%s", g_ascii_toupper(work->error->message[0]), work->error->message + 1,
			g_str_has_suffix(work->error->message, ".") ? "" : ".");
		status = work->error->domain != AXIS_MUSIC_ERROR ? 500 : work->error->code == AXIS_MUSIC_ERROR_NOT_FOUND ?
			404 : work->error->code == AXIS_MUSIC_ERROR_INVALID ? 400 : 409;
		/* (Stopped part-way: the message says what went and what stays.) */
		return axis_web_error_respond(request, status, work->keep ? "Not kept" : work->post && work->moved > 0 ?
			"Partly deleted" : work->post ? "Not deleted" : "Not found", message);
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
		return axis_web_error_respond(request, 404, "Not found", "This album has only one copy now.");
	if (copy_found(work->albums, work->key, &copies, &copy))
		return confirm_page(request, copies, copy, FALSE);
	return axis_web_error_respond(request, 404, "Not found", "This album no longer has that copy.");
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
