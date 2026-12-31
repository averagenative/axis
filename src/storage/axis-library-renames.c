/*
 * axis-library-renames.c - the albums whose files are between their old names
 * and their new ones, and where each of those files is
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, task 8.12; see axis-library-renames.h.)  It reads
 * the rows of Rename albums and no disk.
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
		g_string_append_printf(text, " And %u more.", renames->len - i);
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

gboolean
axis_library_renames_refusal(
	AxisDbConn   *conn,
	const gchar  *where,
	gboolean      told,
	gboolean      gone,
	gchar       **why,
	GError      **error
){
	g_autoptr(GPtrArray) renames = NULL;
	g_autofree gchar *all = g_strdup_printf("(%s) AND " AXIS_LIBRARY_RENAMES_OPEN, where);
	g_autofree gchar *said = NULL;
	gboolean waits = FALSE;
	guint i;

	*why = NULL;
	if (!axis_library_renames_list(NULL, conn, 0, all, &renames, error))
		return FALSE;
	for (i = 0; i < renames->len; i++)
		waits = waits || !((const AxisLibraryRename *)g_ptr_array_index(renames, i))->may_wait;
	if (renames->len == 0 || (told && (gone || !waits)))
		return TRUE;
	said = axis_library_renames_said(renames);
	/* (What a person can do about it, and that their page did not say it.) */
	if (waits && !gone) {
		g_autofree gchar *advice = NULL;
		gboolean off = FALSE;

		if (!axis_library_renames_music_off(NULL, conn, &off, error))
			return FALSE;
		advice = axis_library_renames_advice(off, "library folder or the disk");
		*why = g_strdup_printf("Axis renamed the files of an album in it only in part, and its own record says which file is "
			"which: %s %s", said, advice);
	} else {
		*why = g_strdup_printf("Files in it still have temporary names of Rename albums, and Axis's own record says which "
			"file is which: %s Open the page that removes it again: it says so, and you can remove it there.", said);
	}
	return TRUE;
}

gboolean
axis_library_renames_give_up(
	AxisDbConn   *conn,
	const gchar  *where,
	GError      **error
){
	/* (The disk's path goes with the folder, so the row keeps it.) */
	g_autofree gchar *sql = g_strconcat("UPDATE music_move_album a SET state = 'part_moved', reason = 'root_removed',"
		" said = left('The library folder was ' || concat_ws('/', nullif(rtrim(v.path, '/'), ''), nullif(r.rel_path, ''))"
		" || '.', 1000), waits_for = NULL, try_at = NULL, ended_at = coalesce(a.ended_at, now()) FROM library_root r"
		" JOIN volume v ON v.id = r.volume_id WHERE r.id = a.root_id AND (", where, ") AND " AXIS_LIBRARY_RENAMES_OPEN, NULL);

	return axis_db_conn_exec(conn, sql, 0, NULL, NULL, error);
}
