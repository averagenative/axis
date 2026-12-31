/*
 * axis-library-renames.c - the albums whose files are between their old names
 * and their new ones, or whose tags Fix tags writes, and where each of those
 * files is
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, task 8.12; see axis-library-renames.h.)  It reads
 * the rows of Rename albums and of Fix tags, and no disk.
 */

#include "storage/axis-library-renames.h"

#include <string.h>

#include "library/axis-library-name.h"
#include "storage/axis-storage.h"

static void
file_free(gpointer data)
{
	AxisLibraryRenamesFile *file = data;

	g_free(file->was);
	g_free(file->name);
	g_free(file->or_name);
	g_free(file);
}

static void
rename_free(gpointer data)
{
	AxisLibraryRename *rename = data;

	g_free(rename->title);
	g_free(rename->folder);
	g_free(rename->all);
	g_ptr_array_unref(rename->files);
	g_free(rename);
}

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

/* The name of the thing "%1$s" now, and the folder that it is in. */
#define NAME_NOW(t) "CASE WHEN " t ".at_name IN ('to', 'none') THEN " t ".name_to WHEN " t ".at_name = 'temp' OR (" t \
	".at_name = 'lost' AND " t ".going = 'temp') THEN " t ".temp_name ELSE " t ".name_from END"
#define IN_NOW(t) "CASE WHEN " t ".at_name IN ('to', 'none') THEN " t ".in_to ELSE " t ".in_from END"

enum { C_ROW, C_RUN, C_TITLE, C_TOP, C_FOLDER, C_FOLDER_LOST, C_GOES_ON, C_MAY_WAIT, C_WAS, C_NAME, C_OR, C_LOST };

gboolean
axis_library_renames_list(
	AxisDbPool   *pool,
	AxisDbConn   *conn,
	guint         deadline_ms,
	const gchar  *where,
	GPtrArray   **renames,
	GError      **error
){
	g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func(rename_free);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *sql = NULL;
	AxisLibraryRename *last = NULL;
	gboolean ok;
	guint i;

	/* (At most three folders are above a file: the disc's, the album's and the
	 * artist's.  A folder is lost when one above it is.) */
	sql = g_strconcat("WITH picked AS (SELECT a.* FROM music_move_album a WHERE ", where, "),"
		" things AS (SELECT f.id, f.move_album_id, f.kind, f.place, f.at_name, f.going, f.name_from, f.name_to, f.temp_name, "
		NAME_NOW("f") " AS name, " IN_NOW("f") " AS inside, f.note FROM music_move_file f JOIN picked a ON a.id ="
		" f.move_album_id),"
		" folders AS (SELECT t.id, t.move_album_id, concat_ws('/', p.name, t.name) AS path, t.at_name = 'lost' OR"
		" coalesce(p.at_name = 'lost', false) AS lost FROM things t LEFT JOIN things p ON p.id = t.inside WHERE t.kind ="
		" 'album'),"
		" files AS (SELECT t.move_album_id, t.place, t.name_from AS was, concat_ws('/', CASE WHEN d.kind = 'disc' THEN"
		" d.name END, t.name) AS name, CASE WHEN t.at_name <> 'lost' AND t.going IS DISTINCT FROM t.at_name THEN CASE t.going"
		" WHEN 'temp' THEN t.temp_name WHEN 'to' THEN t.name_to WHEN 'from' THEN t.name_from END END AS or_name,"
		" t.at_name = 'lost' OR coalesce(d.kind = 'disc' AND d.at_name = 'lost', false) AS lost FROM things t LEFT JOIN things d"
		" ON d.id = t.inside WHERE t.kind IN ('song', 'lyrics') AND t.note IS DISTINCT FROM 'stays' AND (t.at_name IN"
		" ('temp', 'lost', 'to') OR (t.going IS NOT NULL AND t.going <>"
		" t.at_name) OR coalesce(d.kind = 'disc' AND d.at_name <> 'from', false)))"
		" SELECT a.id, a.run_id, m.title, CASE WHEN r.id IS NOT NULL THEN concat_ws('/', nullif(rtrim(v.path, '/'), ''),"
		" nullif(r.rel_path, '')) END, coalesce(d.path, a.folder_from), coalesce(d.lost, false)::integer, (" AXIS_LIBRARY_RENAMES_GOES_ON
		")::integer, " AXIS_LIBRARY_RENAMES_LOST "::integer, f.was, f.name, f.or_name, f.lost::integer"
		" FROM picked a JOIN music_album b ON b.id = a.album_id JOIN meta_title m ON m.id = b.title_id"
		" LEFT JOIN library_root r ON r.id = a.root_id LEFT JOIN volume v ON v.id = r.volume_id"
		" LEFT JOIN folders d ON d.move_album_id = a.id LEFT JOIN files f ON f.move_album_id = a.id"
		" ORDER BY a.id, f.place", NULL);
	if (conn != NULL)
		ok = axis_db_conn_exec(conn, sql, 0, NULL, &rows, error);
	else if (deadline_ms > 0)
		ok = axis_db_pool_query_bounded(pool, sql, deadline_ms, &rows, error);
	else
		ok = axis_db_pool_exec(pool, sql, 0, NULL, &rows, error);
	if (!ok)
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisLibraryRenamesFile *file;

		if (last == NULL || last->move_album != int_at(rows, i, C_ROW)) {
			const gchar *top = axis_db_result_get_text(rows, i, C_TOP);
			g_autofree gchar *folder = axis_library_name_display(axis_db_result_get_text(rows, i, C_FOLDER));

			last = g_new0(AxisLibraryRename, 1);
			last->move_album = int_at(rows, i, C_ROW);
			last->run = int_at(rows, i, C_RUN);
			last->title = g_strdup(axis_db_result_get_text(rows, i, C_TITLE));
			last->folder = top != NULL ? g_strconcat(top, "/", folder, NULL) : g_strdup(folder);
			last->folder_lost = int_at(rows, i, C_FOLDER_LOST) != 0;
			last->goes_on = int_at(rows, i, C_GOES_ON) != 0;
			last->may_wait = int_at(rows, i, C_MAY_WAIT) != 0;
			last->files = g_ptr_array_new_with_free_func(file_free);
			g_ptr_array_add(found, last);
		}
		if (axis_db_result_get_text(rows, i, C_WAS) == NULL)
			continue;
		file = g_new0(AxisLibraryRenamesFile, 1);
		file->was = axis_library_name_display(axis_db_result_get_text(rows, i, C_WAS));
		file->name = axis_library_name_display(axis_db_result_get_text(rows, i, C_NAME));
		if (axis_db_result_get_text(rows, i, C_OR) != NULL)
			file->or_name = axis_library_name_display(axis_db_result_get_text(rows, i, C_OR));
		file->lost = int_at(rows, i, C_LOST) != 0;
		g_ptr_array_add(last->files, file);
	}
	*renames = g_steal_pointer(&found);
	return TRUE;
}

/* ── Of Fix tags ────────────────────────────────────────────────── */

/* So many albums whose originals are held are named. */
#define ORIGINALS_MOST 100

/* (SQL about a row "a" of music_tag_album.)  A run or an undo has it in hand; or
 * its turn is over, and Axis left some of its files where they were, and no later
 * run had it since. */
#define TAGS_IN_HAND "a.state IN ('writing', 'putting_back')"
#define TAGS_LEFT "(a.state = 'part_written' AND EXISTS (SELECT 1 FROM music_tag_file s WHERE s.tag_album_id = a.id AND" \
	" s.step = 'stuck') AND NOT EXISTS (SELECT 1 FROM music_tag_album n WHERE n.album_id = a.album_id AND n.id > a.id" \
	" AND n.state IN ('written', 'undone')))"

/* An original of Fix tags that is in a recycle folder: c of import_recycle (as
 * AN_ORIGINAL of modules/music/axis-music-fix-release.c). */
#define TAGS_ORIGINAL "(c.owner_module = 'music' AND c.how = 'linked' AND c.import_id IS NULL AND c.label IS NULL" \
	" AND c.state = 'kept')"

static gboolean
read_by(
	AxisDbPool    *pool,
	AxisDbConn    *conn,
	const gchar   *sql,
	AxisDbResult **rows,
	GError       **error
){
	return conn != NULL ? axis_db_conn_exec(conn, sql, 0, NULL, rows, error) : axis_db_pool_exec(pool, sql, 0, NULL, rows,
		error);
}

/* The library folders that go, for SQL. */
static gchar *
roots_of(
	gint64 root,
	gint64 volume
){
	return root > 0 ? g_strdup_printf("r.id = %" G_GINT64_FORMAT, root) : g_strdup_printf("r.volume_id = %" G_GINT64_FORMAT,
		volume);
}

static AxisLibraryRename *
add_album(
	GPtrArray             *found,
	AxisLibraryRenameKind  kind,
	AxisDbResult          *rows,
	guint                  row
){
	AxisLibraryRename *album = g_new0(AxisLibraryRename, 1);

	album->kind = kind;
	album->move_album = int_at(rows, row, 0);
	album->run = int_at(rows, row, 1);
	album->title = g_strdup(axis_db_result_get_text(rows, row, 2));
	album->files = g_ptr_array_new_with_free_func(file_free);
	g_ptr_array_add(found, album);
	return album;
}

/* The albums in hand, or left where they were, with each file that has more
 * than one name. */
static gboolean
add_tags(
	AxisDbPool   *pool,
	AxisDbConn   *conn,
	const gchar  *roots,
	GPtrArray    *found,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *sql = g_strconcat("SELECT a.id, coalesce(a.run_id, 0), t.title, (" TAGS_IN_HAND ")::integer,"
		" rtrim(v.path, '/'), r.rel_path, f.rel_path, f.temp_name, f.recycle_path, f.step FROM music_tag_album a"
		" JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id JOIN music_tag_file f"
		" ON f.tag_album_id = a.id JOIN library_root r ON r.id = f.root_id JOIN volume v ON v.id = r.volume_id"
		" WHERE f.verdict <> 'left' AND (" TAGS_IN_HAND " OR " TAGS_LEFT ") AND ", roots, " ORDER BY a.id, f.rel_path", NULL);
	AxisLibraryRename *last = NULL;
	g_autofree gchar *inside = NULL;	/* the album's folder, as it is stored */
	guint i;

	if (!read_by(pool, conn, sql, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *path = axis_db_result_get_text(rows, i, 6);
		const gchar *step = axis_db_result_get_text(rows, i, 9);
		const gchar *recycled = axis_db_result_get_text(rows, i, 8);
		const gchar *disk = axis_db_result_get_text(rows, i, 4);
		AxisLibraryRenamesFile *file;

		if (last == NULL || last->move_album != int_at(rows, i, 0)) {
			const gchar *slash = strrchr(path, '/');
			const gchar *top = axis_db_result_get_text(rows, i, 5);
			g_autofree gchar *shown = NULL;

			g_free(inside);
			inside = slash != NULL ? g_strndup(path, (gsize)(slash - path)) : g_strdup("");
			shown = axis_library_name_display(inside);
			last = add_album(found, AXIS_LIBRARY_RENAME_TAGS, rows, i);
			last->goes_on = int_at(rows, i, 3) != 0;
			last->may_wait = !last->goes_on;
			last->folder = g_strconcat(disk, top[0] != '\0' ? "/" : "", top, shown[0] != '\0' ? "/" : "", shown, NULL);
		}
		/* (Not begun, or one file under its own name again.  One that is settled
		 * has its original in the recycle folder alone.) */
		if (step == NULL || strcmp(step, "given_up") == 0 || strcmp(step, "undone") == 0 ||
		    (!last->goes_on && strcmp(step, "stuck") != 0))
			continue;
		if (inside[0] != '\0' && g_str_has_prefix(path, inside) && path[strlen(inside)] == '/')
			path += strlen(inside) + 1;
		file = g_new0(AxisLibraryRenamesFile, 1);
		file->was = axis_library_name_display(path);
		if (strcmp(step, "settled") != 0)
			file->name = g_strdup(axis_db_result_get_text(rows, i, 7));
		if (recycled != NULL) {
			g_autofree gchar *shown = axis_library_name_display(recycled);

			file->or_name = g_strconcat(disk, "/", shown, NULL);
		}
		g_ptr_array_add(last->files, file);
	}
	return TRUE;
}

/* The originals that Fix tags holds of songs there, by album and folder.  (Those
 * of an album in hand are above.) */
static gboolean
add_originals(
	AxisDbPool  *pool,
	AxisDbConn  *conn,
	gint64       root,
	gint64       volume,
	GPtrArray   *found,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *place = root > 0 ? g_strdup_printf("(f.root_id = %" G_GINT64_FORMAT " OR (f.id IS NULL AND o.root_id = %"
		G_GINT64_FORMAT "))", root, root) : g_strdup_printf("c.volume_id = %" G_GINT64_FORMAT, volume);
	/* (The other originals of an album with a song in the folder that goes: they
	 * are not given up, but the album cannot go back whole.) */
	g_autofree gchar *elsewhere = root > 0 ? g_strdup_printf("(SELECT count(*) FROM music_tag_file g JOIN import_recycle c ON"
		" c.id = g.recycle_id WHERE g.tag_album_id = x.id AND g.step = 'settled' AND g.root_id <> %" G_GINT64_FORMAT " AND "
		TAGS_ORIGINAL ")", root) : g_strdup("0");
	g_autofree gchar *sql = g_strconcat("SELECT x.*, count(*) OVER (), md5(string_agg(x.ids, ';') OVER (ORDER BY title, folder,"
		" run, id ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING)), ", elsewhere, " FROM (SELECT coalesce(a.id, 0) AS"
		" id, coalesce(a.run_id, 0) AS"
		" run, coalesce(t.title, o.label, 'An album that is no longer in Axis') AS title, rtrim(v.path, '/') AS disk,"
		" regexp_replace(c.recycle_path, '/[^/]*$', '') AS folder, count(*) AS n, count(c.remove_after) AS going,"
		" string_agg(c.id || CASE WHEN c.remove_after IS NULL THEN '' ELSE ' ends' END, ',' ORDER BY c.id) AS ids FROM import_recycle c JOIN volume v"
		" ON v.id = c.volume_id LEFT JOIN music_tag_file f ON f.recycle_id = c.id LEFT JOIN music_tag_album a"
		" ON a.id = f.tag_album_id LEFT JOIN music_album m ON m.id = a.album_id LEFT JOIN meta_title t ON t.id = m.title_id"
		" LEFT JOIN music_tag_original o ON o.recycle_id = c.id WHERE " TAGS_ORIGINAL " AND (a.id IS NULL OR NOT "
		TAGS_IN_HAND ") AND ", place, " GROUP BY 1, 2, 3, 4, 5) x ORDER BY title, folder, run, id LIMIT "
		G_STRINGIFY(ORIGINALS_MOST), NULL);
	guint i;

	if (!read_by(pool, conn, sql, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisLibraryRename *album = add_album(found, AXIS_LIBRARY_RENAME_ORIGINALS, rows, i);
		g_autofree gchar *folder = axis_library_name_display(axis_db_result_get_text(rows, i, 4));

		album->folder = g_strconcat(axis_db_result_get_text(rows, i, 3), "/", folder, NULL);
		album->originals = (guint)int_at(rows, i, 5);
		album->going = (guint)int_at(rows, i, 6);
		/* (The record goes with the disk.  Of an album in Axis its run says where
		 * each original is; of one that is no longer in Axis nothing does.) */
		album->may_wait = root > 0 || album->move_album != 0 || album->going == album->originals;
		album->elsewhere = (guint)int_at(rows, i, 10);
		if (i + 1 == axis_db_result_get_n_rows(rows)) {
			album->more = (guint)MAX(int_at(rows, i, 8) - (gint64)i - 1, 0);
			album->all = g_strdup(axis_db_result_get_text(rows, i, 9));
		}
	}
	return TRUE;
}

/* The rows a of music_move_album of the library folders that go. */
static gchar *
moves_in(const gchar *roots)
{
	return g_strdup_printf("a.root_id IN (SELECT r.id FROM library_root r WHERE %s)", roots);
}

gboolean
axis_library_renames_place(
	AxisDbPool  *pool,
	AxisDbConn  *conn,
	gint64       root,
	gint64       volume,
	GPtrArray  **renames,
	GError     **error
){
	g_autoptr(GPtrArray) found = NULL;
	g_autofree gchar *roots = roots_of(root, volume);
	g_autofree gchar *moves = moves_in(roots);
	g_autofree gchar *open = g_strconcat(moves, " AND " AXIS_LIBRARY_RENAMES_OPEN, NULL);

	if (!axis_library_renames_list(pool, conn, 0, open, &found, error) ||
	    !add_tags(pool, conn, roots, found, error) || !add_originals(pool, conn, root, volume, found, error))
		return FALSE;
	*renames = g_steal_pointer(&found);
	return TRUE;
}

GPtrArray *
axis_library_renames_of_kind(
	GPtrArray             *renames,
	AxisLibraryRenameKind  kind
){
	GPtrArray *some = g_ptr_array_new();
	guint i;

	for (i = 0; i < renames->len; i++) {
		AxisLibraryRename *rename = g_ptr_array_index(renames, i);

		if (rename->kind == kind)
			g_ptr_array_add(some, rename);
	}
	return some;
}

/* (No text runs into the next one, and an empty one is not a missing one.) */
static void
add_text(
	GChecksum   *sum,
	const gchar *text
){
	g_checksum_update(sum, (const guchar *)(text != NULL ? "+" : "-"), 1);
	g_checksum_update(sum, (const guchar *)(text != NULL ? text : ""), text != NULL ? (gssize)strlen(text) + 1 : 1);
}

gchar *
axis_library_renames_listed(GPtrArray *renames)
{
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	gboolean any = FALSE;
	guint i;
	guint k;

	for (i = 0; i < renames->len; i++) {
		const AxisLibraryRename *album = g_ptr_array_index(renames, i);
		g_autofree gchar *head = NULL;

		if (album->kind == AXIS_LIBRARY_RENAME_NAMES)
			continue;
		any = TRUE;
		head = g_strdup_printf("%d %" G_GINT64_FORMAT " %d %u", (gint)album->kind, album->move_album, album->goes_on, album->originals);
		add_text(sum, head);
		add_text(sum, album->folder);
		add_text(sum, album->all);
		for (k = 0; k < album->files->len; k++) {
			const AxisLibraryRenamesFile *file = g_ptr_array_index(album->files, k);

			add_text(sum, file->was);
			add_text(sum, file->name);
			add_text(sum, file->or_name);
		}
	}
	return any ? g_strdup(g_checksum_get_string(sum)) : NULL;
}

gboolean
axis_library_renames_wait(GPtrArray *renames)
{
	guint i;

	for (i = 0; i < renames->len; i++) {
		if (!((const AxisLibraryRename *)g_ptr_array_index(renames, i))->may_wait)
			return TRUE;
	}
	return FALSE;
}

gchar *
axis_library_renames_originals_advice(gboolean music_off)
{
	return g_strdup_printf("%sOpen Originals that Axis keeps, under Music, Tag plans, and let them go there: the page says where each "
		"file is. After that you can remove the disk. If you want to keep the files, disconnect the disk, open the page that "
		"removes it again, and remove the disk as gone for good. That page says in which folders the files stay. After a disk is removed, Axis "
		"deletes nothing on it.", music_off ? "Music is switched off: switch it on first, under System, "
		"Modules. " : "");
}

/* ── In words ───────────────────────────────────────────────────── */

/* "in /x/y: 01.mp3, with .axis-partial-2... beside it, and its original at /x/z" */
static void
tags_text(
	GString                 *text,
	const AxisLibraryRename *album,
	guint                    most
){
	guint i;

	if (album->kind == AXIS_LIBRARY_RENAME_ORIGINALS) {
		g_string_append_printf(text, "%u original %s in %s", album->originals, album->originals == 1 ? "file" : "files",
			album->folder);
		return;
	}
	g_string_append_printf(text, "in the folder %s", album->folder);
	for (i = 0; i < album->files->len && (most == 0 || i < most); i++) {
		const AxisLibraryRenamesFile *file = g_ptr_array_index(album->files, i);

		g_string_append_printf(text, "%s %s", i > 0 ? ";" : ",", file->was);
		if (file->name != NULL)
			g_string_append_printf(text, ", with %s beside it", file->name);
		if (file->or_name != NULL)
			g_string_append_printf(text, "%s its original at %s", file->name != NULL ? " and" : ", with", file->or_name);
	}
	if (album->files->len > i)
		g_string_append_printf(text, "; and %u more", album->files->len - i);
	else if (album->files->len == 0)
		g_string_append(text, ", no file has changed yet");
}

gchar *
axis_library_renames_text(
	const AxisLibraryRename *rename,
	guint                    most,
	gboolean                 with_title
){
	GString *text = g_string_new(NULL);
	guint i;

	if (with_title)
		g_string_append_printf(text, "%s: ", rename->title);
	if (rename->kind != AXIS_LIBRARY_RENAME_NAMES) {
		tags_text(text, rename, most);
		g_string_append_c(text, '.');
		return g_string_free(text, FALSE);
	}
	g_string_append_printf(text, "%s folder %s%s", rename->folder_lost ? "the" : "in the", rename->folder,
		rename->folder_lost ? " was not there at the last look" : "");
	if (rename->folder_lost && rename->files->len > 0)
		g_string_append(text, ". In it");
	for (i = 0; i < rename->files->len && (most == 0 || i < most); i++) {
		const AxisLibraryRenamesFile *file = g_ptr_array_index(rename->files, i);

		if (file->lost)
			g_string_append_printf(text, ", %s was not found (it was last at %s)", file->was, file->name);
		else
			g_string_append_printf(text, ", %s is at %s%s%s", file->was, file->name, file->or_name != NULL ? " or " : "",
				file->or_name != NULL ? file->or_name : "");
	}
	if (rename->files->len > i)
		g_string_append_printf(text, ", and %u more", rename->files->len - i);
	else if (rename->files->len == 0 && !rename->folder_lost)
		g_string_append(text, ", each file has the name that it had");
	g_string_append_c(text, '.');
	return g_string_free(text, FALSE);
}

gchar *
axis_library_renames_said(GPtrArray *renames)
{
	GString *text = g_string_new(NULL);
	guint i;

	for (i = 0; i < renames->len && i < 3; i++) {
		g_autofree gchar *one = axis_library_renames_text(g_ptr_array_index(renames, i), 5, TRUE);

		g_string_append_printf(text, "%s%s", i > 0 ? " " : "", one);
	}
	if (renames->len > i)
		g_string_append_printf(text, " And %u more.", renames->len - i + ((const AxisLibraryRename *)g_ptr_array_index(renames,
			renames->len - 1))->more);
	return g_string_free(text, FALSE);
}

gboolean
axis_library_renames_music_off(
	AxisDbPool  *pool,
	AxisDbConn  *conn,
	gboolean    *off,
	GError     **error
){
	/* (A module without a row is on.) */
	static const gchar sql[] = "SELECT 1 FROM module_state WHERE module_id = 'music' AND NOT enabled";
	g_autoptr(AxisDbResult) row = NULL;

	*off = FALSE;
	if (conn != NULL ? !axis_db_conn_exec(conn, sql, 0, NULL, &row, error) : !axis_db_pool_exec(pool, sql, 0, NULL, &row,
	        error))
		return FALSE;
	*off = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

gchar *
axis_library_renames_advice(
	gboolean     music_off,
	const gchar *what
){
	if (music_off)
		return g_strdup_printf("Music is switched off, so Axis does not finish this now. Switch Music on under Modules, "
			"let Axis finish, and then remove the %s.", what);
	return g_strdup_printf("Let Axis finish, or make one of a file's two names free. If Axis cannot read the folder, stop the "
		"run if it goes on. Axis then tries %d times, 10 minutes apart, and after that you can remove the %s.",
		AXIS_LIBRARY_RENAMES_TRIES, what);
}

gchar *
axis_library_renames_tags_advice(
	gboolean     music_off,
	const gchar *what
){
	if (music_off)
		return axis_library_renames_advice(TRUE, what);
	return g_strdup_printf("Let Axis finish the album. If Axis cannot reach its files, open its run under Music, Tag plans, and "
		"stop the run or the undo. Read-only storage must be off. Axis then tries %d times, 10 minutes apart, and leaves the "
		"files where they are. After that you can remove the %s. No file is deleted.", AXIS_LIBRARY_RENAMES_TRIES, what);
}

/* Why those of one kind hold the folder: @waits: until Axis is done with them;
 * else until the page said what stays. */
static gchar *
why_of(
	GPtrArray             *some,
	AxisLibraryRenameKind  kind,
	gboolean               waits,
	gboolean               music_off
){
	static const gchar again[] = "Open the page that removes it again: it says so, and you can remove it there.";
	static const gchar what[] = "library folder or the disk";
	g_autofree gchar *said = NULL;
	g_autofree gchar *advice = NULL;

	if (kind == AXIS_LIBRARY_RENAME_ORIGINALS && waits) {
		g_autoptr(GPtrArray) alone = g_ptr_array_new();
		guint i;

		for (i = 0; i < some->len; i++) {
			if (!((const AxisLibraryRename *)g_ptr_array_index(some, i))->may_wait)
				g_ptr_array_add(alone, g_ptr_array_index(some, i));
		}
		said = axis_library_renames_said(alone);
		advice = axis_library_renames_originals_advice(music_off);
		return g_strdup_printf("Fix tags holds the original files of albums that are no longer in Axis on it, and only Axis's own "
			"record says where they are: %s %s", said, advice);
	}
	said = axis_library_renames_said(some);
	if (kind == AXIS_LIBRARY_RENAME_ORIGINALS)
		return g_strdup_printf("Fix tags holds the original files of albums in it, for an undo: %s Once it is removed, Axis "
			"cannot put them back. %s", said, again);
	if (!waits)
		return g_strdup_printf(kind == AXIS_LIBRARY_RENAME_TAGS ? "Fix tags left files of albums in it where they were, and "
			"Axis's own record says which file is which: %s %s" : "Files in it still have temporary names of Rename albums, and "
			"Axis's own record says which file is which: %s %s", said, again);
	advice = kind == AXIS_LIBRARY_RENAME_TAGS ? axis_library_renames_tags_advice(music_off, what) :
		axis_library_renames_advice(music_off, what);
	return g_strdup_printf(kind == AXIS_LIBRARY_RENAME_TAGS ? "Fix tags has the files of an album in it in hand, and its own "
		"record says which file is which: %s %s" : "Axis renamed the files of an album in it only in part, and its own record "
		"says which file is which: %s %s", said, advice);
}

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
){
	g_autoptr(GPtrArray) renames = NULL;
	g_autofree gchar *now = NULL;
	gboolean waits;
	gboolean off = FALSE;
	guint kind;

	*why = NULL;
	if (!axis_library_renames_place(NULL, conn, root, volume, &renames, error))
		return FALSE;
	waits = !gone && axis_library_renames_wait(renames);
	now = axis_library_renames_listed(renames);
	if (renames->len == 0 || (told && !waits && (now == NULL || g_strcmp0(now, listed) == 0)))
		return TRUE;
	if (waits && !axis_library_renames_music_off(NULL, conn, &off, error))
		return FALSE;
	/* (What a person has to wait for comes alone: the page says the rest.) */
	for (kind = AXIS_LIBRARY_RENAME_NAMES; kind <= AXIS_LIBRARY_RENAME_ORIGINALS && *why == NULL; kind++) {
		g_autoptr(GPtrArray) some = axis_library_renames_of_kind(renames, (AxisLibraryRenameKind)kind);

		/* (Of what Rename albums left, the page said enough.) */
		if (some->len == 0 || (waits && !axis_library_renames_wait(some)) ||
		    (told && !waits && kind == AXIS_LIBRARY_RENAME_NAMES))
			continue;
		*why = why_of(some, (AxisLibraryRenameKind)kind, waits, off);
		if (told && !waits && listed != NULL) {
			gchar *text = g_strdup_printf("This changed since the page was shown, so nothing was removed. %s", *why);

			g_free(*why);
			*why = text;
		}
	}
	return TRUE;
}

gboolean
axis_library_renames_give_up(
	AxisDbConn  *conn,
	gint64       root,
	gint64       volume,
	GError     **error
){
	g_autofree gchar *roots = roots_of(root, volume);
	g_autofree gchar *moves = moves_in(roots);
	/* (The disk's path goes with the folder, so the row keeps it.) */
	g_autofree gchar *sql = g_strconcat("UPDATE music_move_album a SET state = 'part_moved', reason = 'root_removed',"
		" said = left('The library folder was ' || concat_ws('/', nullif(rtrim(v.path, '/'), ''), nullif(r.rel_path, ''))"
		" || '.', 1000), waits_for = NULL, try_at = NULL, ended_at = coalesce(a.ended_at, now()) FROM library_root r"
		" JOIN volume v ON v.id = r.volume_id WHERE r.id = a.root_id AND ", moves, " AND " AXIS_LIBRARY_RENAMES_OPEN, NULL);
	/* An album of Fix tags: the same.  A file with two names says itself which
	 * they are.  An undo that had it in hand is over with it. */
	g_autofree gchar *files = g_strconcat("UPDATE music_tag_file f SET step = 'stuck', outcome = 'root_removed', said ="
		" left(concat('Look at ', concat_ws('/', rtrim(v.path, '/'), nullif(r.rel_path, ''), f.rel_path), ', at ', f.temp_name,"
		" ' beside it', ', and at ' || rtrim(v.path, '/') || '/' || f.recycle_path, '. Axis left them as they are.'), 2000)"
		" FROM music_tag_album a, library_root r JOIN volume v ON v.id = r.volume_id WHERE a.id = f.tag_album_id AND "
		TAGS_IN_HAND " AND r.id = f.root_id AND f.step NOT IN ('settled', 'undone', 'given_up', 'stuck') AND ", roots, NULL);
	g_autofree gchar *albums = g_strconcat("UPDATE music_tag_album a SET state = 'part_written', reason = 'root_removed',"
		" said = left('The library folder was ' || concat_ws('/', rtrim(v.path, '/'), nullif(r.rel_path, '')) || '.', 1000),"
		" run_try_at = NULL, ended_at = coalesce(a.ended_at, now()), undo_over = CASE WHEN a.undo_id IS NOT NULL THEN"
		" coalesce(a.undo_over, now()) END, undo_left = CASE WHEN a.undo_id IS NOT NULL AND a.undo_over IS NULL THEN"
		" 'root_removed' ELSE a.undo_left END FROM library_root r JOIN volume v ON v.id = r.volume_id WHERE r.id = (SELECT"
		" min(f.root_id) FROM music_tag_file f WHERE f.tag_album_id = a.id AND f.verdict <> 'left') AND (" TAGS_IN_HAND " OR "
		TAGS_LEFT ") AND ", roots, NULL);
	/* And one whose originals stay: the run's page says where. */
	g_autofree gchar *held = g_strconcat("UPDATE music_tag_album a SET said = left('The library folder was ' || concat_ws('/',"
		" rtrim(v.path, '/'), nullif(r.rel_path, '')) || '.', 1000) FROM library_root r JOIN volume v ON v.id = r.volume_id"
		" WHERE a.state = 'written' AND a.undo_left IS NULL AND r.id = (SELECT min(f.root_id) FROM music_tag_file f JOIN"
		" import_recycle c ON c.id = f.recycle_id WHERE f.tag_album_id = a.id AND " TAGS_ORIGINAL ") AND ", roots, NULL);
	/* No look finds their songs again, so nothing gives them an end: a person
	 * does, on the page of the originals that Axis keeps.  Also of a file that was
	 * left with two names, whose album's page still says which they are. */
	g_autofree gchar *kept = g_strconcat("INSERT INTO music_tag_original (recycle_id, reason) SELECT DISTINCT c.id,"
		" 'root_removed' FROM import_recycle c LEFT JOIN music_tag_file f ON f.recycle_id = c.id LEFT JOIN music_tag_original o"
		" ON o.recycle_id = c.id JOIN library_root r ON r.id = coalesce(f.root_id, o.root_id) WHERE " TAGS_ORIGINAL
		" AND c.remove_after IS NULL AND (f.id IS NULL OR f.step IN ('settled', 'stuck')) AND ", roots, " ON CONFLICT (recycle_id)"
		" DO UPDATE SET reason = EXCLUDED.reason, since = now()", NULL);

	return axis_db_conn_exec(conn, kept, 0, NULL, NULL, error) &&
		axis_db_conn_exec(conn, sql, 0, NULL, NULL, error) && axis_db_conn_exec(conn, files, 0, NULL, NULL, error) &&
		axis_db_conn_exec(conn, albums, 0, NULL, NULL, error) && axis_db_conn_exec(conn, held, 0, NULL, NULL, error);
}
