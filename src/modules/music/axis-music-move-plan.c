/*
 * axis-music-move-plan.c - the plans of renames: their rows, the job that makes
 * them, and what a person says yes to
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, task 8.12; design.md section 13, Names and
 * folders.)  A plan is made at a person's asking, whatever "Rename albums"
 * says: it reads folders (axis-music-move-look.c) and writes its own rows.
 */

#include "modules/music/axis-music-move.h"

#include <string.h>

#include "jobs/axis-job-queue.h"
#include "library/axis-library-name.h"

/* An album whose disk is away is looked at again so soon. */
#define PLAN_ATTEMPTS 5

static const gchar *const scope_names[AXIS_MUSIC_MOVE_N_SCOPES] = { "album", "artist", "folder", "all" };
static const gchar *const kind_names[AXIS_MUSIC_MOVE_N_KINDS] = { "artist", "album", "disc", "song", "lyrics",
	"beside" };
static const gchar *const at_names[AXIS_MUSIC_MOVE_N_AT] = { "none", "from", "temp", "to", "lost", "gone" };

/* Why an album is left as it is, or its folder. */
static const struct
{
	const gchar *code;
	const gchar *text;
} reasons[] = {
	{ "no_songs", "It has no songs on disk." },
	{ "import_running", "An import of this album is running. Make a new plan when it has ended." },
	{ AXIS_MUSIC_REPLACING_CODE, "Its files are being replaced with those of a download. Axis changes none of its names until "
	  "that import has ended, or until you dismiss it. Come back then." },
	{ "folder_not_sure", "Axis is not sure that this folder is this album. Settle that in Music on disk first." },
	{ "several_releases", "Its songs are matched to several releases, so there is no one set of names." },
	{ "chosen_not_matched", "You chose another release than the one that its songs are matched to." },
	{ "no_track", "A song is matched to no track, so Axis has no name for it." },
	{ "not_there", "A song's file was not found. Scan the library, then make a new plan." },
	{ "library_mode", "Its library folder is not one that Axis keeps." },
	{ "downloads", "A song is in the folder of a download program." },
	{ "converting", "A song is being converted." },
	{ "hard_link", "A song has another name elsewhere on the disk (a hard link), such as one that is still shared." },
	{ "several_folders", "Its songs are in several folders. Axis moves no song from one album folder to another." },
	{ "no_folder", "Its songs are in the library folder itself, not in a folder of their own." },
	{ "filesystem", "Axis cannot rename on this disk without the risk of replacing a file." },
	{ "disk_away", "Its disk could not be read." },
	{ "no_noreplace", "This disk cannot rename without replacing." },
	{ "other_disk", "Its new folder is on another disk." },
	{ "folder_is_link", "A folder that it is in, or that it would go into, is a symbolic link, which Axis does not follow." },
	{ "mount_below", "Another disk or folder is mounted inside its folder." },
	{ "folder_unreadable", "Axis cannot read its folder whole." },
	{ "folder_not_writable", "Axis may not change its folder." },
	{ "axis_name", "Its folder holds a file or folder of Axis's own, left by another action. See the database check." },
	{ "too_many_files", "Its folder holds more than 2,000 files and folders." },
	{ "changed_since_scan", "A file changed since the last scan. Scan the library, then make a new plan." },
	{ "same_name", "Two files would get the same name." },
	{ "taken", "Another file or folder has a name that is needed, or one that differs only in capital letters or "
	  "accents' spelling." },
	{ "folder_taken", "Another folder has the album's new name, or one that differs only in capital letters or "
	  "accents' spelling." },
	{ "folder_wanted_twice", "Two albums of this plan would get the same folder." },
	{ "index_has_name", "The library still lists a file or folder at a new name that is not on the disk. Scan the "
	  "library, then make a new plan." },
	{ "name_too_long", "A new name or path is too long." },
	/* (Why a folder stays.) */
	{ "other_songs", "Its folder also holds songs that are not this album's, so the folder is not moved." },
	{ "other_album", "Its folder also holds another album's folder, so the folder is not moved." },
	{ "is_artist_folder", "Its songs are in the artist's own folder, so the folder is not moved." },
	/* (What a run finds.) */
	{ "changed_since_plan", "Something in it is not as the plan showed. Make a new plan." },
	{ "stopped", "The run was stopped before this album was done." },
	{ "switched_off", "Rename albums was switched off before this album." },
	{ "name_taken", "Another program made a file or folder at a name that was needed." },
	{ "rename_failed", "The disk refused a new name." },
	{ "file_lost", "A file was at neither its old name nor its new one." },
	{ "folder_lost", "Its folder, with its files in it, was at neither its old name nor its new one." },
	{ "file_changed", "Another program wrote into a file before Axis had renamed it." },
	{ "root_removed", "Its library folder was removed from Axis before every file had a name of its own again." },
	{ "not_recorded", "Axis could not store the new names." },
	{ "not_reached", "Its files could not be reached." },
	{ "renamed_since", "It was renamed again since. Undo that run first." },
	{ "replaced_since", "None of the files that this run renamed is in the album's folder now: they were replaced, moved or "
	  "removed since. The files in it keep the names and the folder that they have. To name them otherwise, make a new plan." },
};

/* ── Names of things ────────────────────────────────────────────── */

const gchar *
axis_music_move_scope_name(AxisMusicMoveScope scope)
{
	g_return_val_if_fail((guint)scope < AXIS_MUSIC_MOVE_N_SCOPES, scope_names[0]);

	return scope_names[scope];
}

gboolean
axis_music_move_scope_from_name(
	const gchar        *name,
	AxisMusicMoveScope *scope
){
	guint i;

	for (i = 0; name != NULL && i < AXIS_MUSIC_MOVE_N_SCOPES; i++) {
		if (strcmp(name, scope_names[i]) == 0) {
			*scope = (AxisMusicMoveScope)i;
			return TRUE;
		}
	}
	return FALSE;
}

const gchar *
axis_music_move_kind_name(AxisMusicMoveKind kind)
{
	g_return_val_if_fail((guint)kind < AXIS_MUSIC_MOVE_N_KINDS, kind_names[0]);

	return kind_names[kind];
}

const gchar *
axis_music_move_at_name(AxisMusicMoveAt at)
{
	g_return_val_if_fail((guint)at < AXIS_MUSIC_MOVE_N_AT, at_names[0]);

	return at_names[at];
}

static gint
index_of(
	const gchar *const *names,
	guint               n,
	const gchar        *name
){
	guint i;

	for (i = 0; name != NULL && i < n; i++) {
		if (strcmp(names[i], name) == 0)
			return (gint)i;
	}
	return -1;
}

const gchar *
axis_music_move_reason_text(const gchar *reason)
{
	guint i;

	for (i = 0; reason != NULL && i < G_N_ELEMENTS(reasons); i++) {
		if (strcmp(reasons[i].code, reason) == 0)
			return reasons[i].text;
	}
	return reason;
}

/* ── Things ─────────────────────────────────────────────────────── */

void
axis_music_move_thing_free(AxisMusicMoveThing *thing)
{
	if (thing == NULL)
		return;
	g_free(thing->name_from);
	g_free(thing->name_to);
	g_free(thing->temp);
	g_free(thing->note);
	g_free(thing);
}

gboolean
axis_music_move_kind_is_folder(AxisMusicMoveKind kind)
{
	return kind == AXIS_MUSIC_MOVE_ARTIST || kind == AXIS_MUSIC_MOVE_ALBUM || kind == AXIS_MUSIC_MOVE_DISC;
}

gboolean
axis_music_move_thing_moves(const AxisMusicMoveThing *thing)
{
	return !thing->made && (thing->in_from != thing->in_to || strcmp(thing->name_from, thing->name_to) != 0);
}

gchar *
axis_music_move_path(
	GPtrArray *things,
	gint       index,
	gboolean   after
){
	const AxisMusicMoveThing *thing;
	g_autofree gchar *in = NULL;
	gint parent;

	g_return_val_if_fail(index >= 0 && (guint)index < things->len, NULL);

	thing = g_ptr_array_index(things, index);
	parent = after ? thing->in_to : thing->in_from;
	/* (Each folder comes before what is in it.) */
	if (parent >= 0 && parent < index)
		in = axis_music_move_path(things, parent, after);
	return in != NULL ? g_strconcat(in, "/", after ? thing->name_to : thing->name_from, NULL) :
		g_strdup(after ? thing->name_to : thing->name_from);
}

void
axis_music_move_look_free(AxisMusicMoveLook *look)
{
	if (look == NULL)
		return;
	g_free(look->reason);
	g_free(look->said);
	g_free(look->root_path);
	g_free(look->folder_from);
	g_free(look->folder_to);
	g_ptr_array_unref(look->things);
	g_free(look);
}

gboolean
axis_music_move_things_same(
	GPtrArray *a,
	GPtrArray *b
){
	guint i;

	if (a->len != b->len)
		return FALSE;
	for (i = 0; i < a->len; i++) {
		const AxisMusicMoveThing *x = g_ptr_array_index(a, i);
		const AxisMusicMoveThing *y = g_ptr_array_index(b, i);

		/* (The folder that the album goes into may be there by now: the run made
		 * it for an album before.) */
		const gboolean made_since = x->kind == AXIS_MUSIC_MOVE_ARTIST && x->made && !y->made;

		if (x->kind != y->kind || x->in_from != y->in_from || x->in_to != y->in_to || (x->made != y->made && !made_since) ||
		    (x->inode != y->inode && !made_since) || x->empties != y->empties || x->by_temp != y->by_temp || x->library_file != y->library_file ||
		    x->song != y->song || x->size != y->size || x->mtime_ns != y->mtime_ns ||
		    strcmp(x->name_from, y->name_from) != 0 || strcmp(x->name_to, y->name_to) != 0)
			return FALSE;
	}
	return TRUE;
}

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

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	return axis_db_result_get_boolean(result, row, column, &value) && value;
}

GPtrArray *
axis_music_move_things_load(
	AxisDbConn  *conn,
	gint64       move_album,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) things = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_move_thing_free);
	g_autofree gchar *id = int_text(move_album);
	const gchar *params[1] = { id };
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT f.id, f.kind, coalesce(a.place, -1), coalesce(b.place, -1), f.name_from,"
	        " f.name_to, coalesce(f.library_file_id, 0), coalesce(f.music_file_id, 0), f.made, f.empties, f.by_temp,"
	        " f.temp_name, coalesce(f.inode, 0), coalesce(f.size, -1), coalesce(f.mtime_ns, -1), f.at_name, f.going,"
	        " f.note, f.place FROM music_move_file f LEFT JOIN music_move_file a ON a.id = f.in_from"
	        " LEFT JOIN music_move_file b ON b.id = f.in_to WHERE f.move_album_id = $1::bigint ORDER BY f.place", 1, params,
	        &rows, error))
		return NULL;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicMoveThing *thing = g_new0(AxisMusicMoveThing, 1);
		const gint kind = index_of(kind_names, AXIS_MUSIC_MOVE_N_KINDS, axis_db_result_get_text(rows, i, 1));
		const gint at = index_of(at_names, AXIS_MUSIC_MOVE_N_AT, axis_db_result_get_text(rows, i, 15));

		g_ptr_array_add(things, thing);
		thing->id = row_int(rows, i, 0);
		thing->kind = (AxisMusicMoveKind)kind;
		thing->in_from = (gint)row_int(rows, i, 2);
		thing->in_to = (gint)row_int(rows, i, 3);
		thing->name_from = g_strdup(axis_db_result_get_text(rows, i, 4));
		thing->name_to = g_strdup(axis_db_result_get_text(rows, i, 5));
		thing->library_file = row_int(rows, i, 6);
		thing->song = row_int(rows, i, 7);
		thing->made = row_bool(rows, i, 8);
		thing->empties = row_bool(rows, i, 9);
		thing->by_temp = row_bool(rows, i, 10);
		thing->temp = g_strdup(axis_db_result_get_text(rows, i, 11));
		thing->inode = (guint64)row_int(rows, i, 12);
		thing->size = row_int(rows, i, 13);
		thing->mtime_ns = row_int(rows, i, 14);
		thing->at = (AxisMusicMoveAt)at;
		thing->going = index_of(at_names, AXIS_MUSIC_MOVE_N_AT, axis_db_result_get_text(rows, i, 16));
		thing->note = g_strdup(axis_db_result_get_text(rows, i, 17));
		if (kind < 0 || at < 0 || row_int(rows, i, 18) != (gint64)i || thing->in_from >= (gint)i ||
		    thing->in_to >= (gint)i) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED,
				"The record of an album's renames cannot be read.");
			return NULL;
		}
	}
	return g_steal_pointer(&things);
}

gboolean
axis_music_move_things_store(
	AxisDbConn  *conn,
	gint64       move_album,
	GPtrArray   *things,
	GError     **error
){
	g_autofree gchar *id = int_text(move_album);
	guint i;

	for (i = 0; i < things->len; i++) {
		AxisMusicMoveThing *thing = g_ptr_array_index(things, i);
		g_autoptr(AxisDbResult) row = NULL;
		g_autofree gchar *place = int_text(i);
		g_autofree gchar *in_from = thing->in_from >= 0 ?
			int_text(((const AxisMusicMoveThing *)g_ptr_array_index(things, thing->in_from))->id) : NULL;
		g_autofree gchar *in_to = thing->in_to >= 0 ?
			int_text(((const AxisMusicMoveThing *)g_ptr_array_index(things, thing->in_to))->id) : NULL;
		g_autofree gchar *file = thing->library_file > 0 ? int_text(thing->library_file) : NULL;
		g_autofree gchar *song = thing->song > 0 ? int_text(thing->song) : NULL;
		g_autofree gchar *inode = thing->inode != 0 ? int_text((gint64)thing->inode) : NULL;
		g_autofree gchar *size = thing->size >= 0 ? int_text(thing->size) : NULL;
		g_autofree gchar *mtime = thing->size >= 0 ? int_text(thing->mtime_ns) : NULL;
		const gchar *params[17] = { id, kind_names[thing->kind], place, in_from, in_to, thing->name_from, thing->name_to,
			file, song, thing->made ? "true" : "false", thing->empties ? "true" : "false",
			thing->by_temp ? "true" : "false", inode, size, mtime, at_names[thing->at], thing->note };

		if (!axis_db_conn_exec(conn, "INSERT INTO music_move_file (move_album_id, kind, place, in_from, in_to, name_from,"
		        " name_to, library_file_id, music_file_id, made, empties, by_temp, inode, size, mtime_ns, at_name, note)"
		        " VALUES ($1::bigint, $2, $3::integer, $4::bigint, $5::bigint, $6, $7, $8::bigint, $9::bigint,"
		        " $10::boolean, $11::boolean, $12::boolean, $13::bigint, $14::bigint, $15::bigint, $16, $17)"
		        " RETURNING id, temp_name", 17, params, &row, error))
			return FALSE;
		thing->id = row_int(row, 0, 0);
		g_free(thing->temp);
		thing->temp = g_strdup(axis_db_result_get_text(row, 0, 1));
	}
	return TRUE;
}

/* ── The switch ─────────────────────────────────────────────────── */

gboolean
axis_music_move_on(AxisMusic *self)
{
	return self->settings != NULL && axis_settings_lookup(self->settings, AXIS_MUSIC_SETTING_RENAME_ALBUMS, NULL) != NULL &&
		axis_settings_get_boolean(self->settings, AXIS_MUSIC_SETTING_RENAME_ALBUMS);
}

gboolean
axis_music_move_may(
	AxisMusic  *self,
	GError    **error
){
	g_return_val_if_fail(self != NULL, FALSE);

	if (!axis_music_move_on(self)) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED,
			"Rename albums is off. An administrator switches it on in Music settings.");
		return FALSE;
	}
	if (axis_storage_is_read_only_mode(self->storage)) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED,
			"Read-only storage is on, so Axis renames nothing.");
		return FALSE;
	}
	return TRUE;
}

/* ── Making a plan ──────────────────────────────────────────────── */

static gboolean
queue_plan(
	AxisDbConn  *conn,
	gint64       plan,
	GError     **error
){
	g_autoptr(JsonObject) payload = json_object_new();
	g_autofree gchar *key = g_strdup_printf(AXIS_MUSIC_MOVE_PLAN_KIND ":%" G_GINT64_FORMAT, plan);
	AxisJobSpec spec;

	json_object_set_int_member(payload, "plan", plan);
	memset(&spec, 0, sizeof(spec));
	spec.kind = AXIS_MUSIC_MOVE_PLAN_KIND;
	spec.queue = AXIS_MUSIC_FIX_TAGS_QUEUE;
	spec.payload = payload;
	spec.dedupe_key = key;
	spec.max_attempts = PLAN_ATTEMPTS;
	return axis_job_enqueue(conn, &spec, NULL, NULL, error);
}

static gboolean
make_rows(
	AxisDbConn   *conn,
	const gchar  *scope,
	const gchar  *id,
	const gchar  *made_by,
	const gchar  *naming,
	gint64       *plan,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) albums = NULL;
	g_autofree gchar *plan_text = NULL;
	const gchar *params[4] = { scope, id, made_by, naming };

	if (!axis_db_conn_exec(conn, "INSERT INTO music_move_plan (scope, album_id, artist_id, root_id, label, made_by, naming)"
	        " SELECT $1::text, CASE $1::text WHEN 'album' THEN $2::bigint END, CASE $1::text WHEN 'artist' THEN $2::bigint"
	        " END, CASE $1::text WHEN 'folder' THEN $2::bigint END, left(x.label, 600), left($3, 200), $4 FROM ("
	        "SELECT t.title AS label FROM music_album a JOIN meta_title t ON t.id = a.title_id"
	        "  WHERE $1::text = 'album' AND a.id = $2::bigint"
	        " UNION ALL SELECT name FROM meta_music_artist WHERE $1::text = 'artist' AND id = $2::bigint"
	        " UNION ALL SELECT name FROM library_root WHERE $1::text = 'folder' AND id = $2::bigint"
	        "  AND media_type = 'music'"
	        " UNION ALL SELECT 'Every album' WHERE $1::text = 'all') x RETURNING id", 4, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, "There is no such album, artist or "
			"library folder.");
		return FALSE;
	}
	*plan = row_int(row, 0, 0);
	plan_text = int_text(*plan);
	params[2] = plan_text;
	if (!axis_db_conn_exec(conn, "INSERT INTO music_move_album (plan_id, album_id, place)"
	        " SELECT $3::bigint, y.id, row_number() OVER (ORDER BY y.root, y.path, y.id) - 1 FROM ("
	        "SELECT a.id, min(lf.root_id) AS root, min(lf.rel_path) AS path FROM music_album a"
	        " LEFT JOIN music_file f ON f.album_id = a.id LEFT JOIN library_file lf ON lf.id = f.file_id"
	        " WHERE CASE $1::text WHEN 'album' THEN a.id = $2::bigint WHEN 'artist' THEN EXISTS (SELECT 1"
	        "  FROM meta_music_credit c WHERE c.title_id = a.title_id AND c.artist_id = $2::bigint)"
	        "  WHEN 'folder' THEN EXISTS (SELECT 1 FROM music_file g JOIN library_file h ON h.id = g.file_id"
	        "  WHERE g.album_id = a.id AND h.root_id = $2::bigint) ELSE true END"
	        " GROUP BY a.id HAVING $1::text = 'album' OR count(f.id) > 0) y ORDER BY y.id RETURNING id", 3, params,
	        &albums, error))
		return FALSE;
	if (axis_db_result_get_n_rows(albums) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND,
			"No album there has a song on disk, so there is nothing to rename.");
		return FALSE;
	}
	return queue_plan(conn, *plan, error);
}

gboolean
axis_music_move_plan(
	AxisMusic           *self,
	AxisMusicMoveScope   scope,
	gint64               id,
	const gchar         *made_by,
	gint64              *plan,
	GError             **error
){
	g_autofree gchar *text = int_text(id);
	AxisDbConn *conn;
	gint64 made = 0;
	gboolean ok;

	g_return_val_if_fail(self != NULL && (guint)scope < AXIS_MUSIC_MOVE_N_SCOPES, FALSE);
	g_return_val_if_fail(made_by != NULL && made_by[0] != '\0', FALSE);

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && make_rows(conn, scope_names[scope], text, made_by,
		axis_music_naming_value(axis_music_naming_get(self)), &made, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	if (ok && plan != NULL)
		*plan = made;
	return ok;
}

/* The look at an album, stored, in the transaction of @conn. */
static gboolean
store_look(
	AxisDbConn         *conn,
	gint64              row,
	AxisMusicMoveLook  *look,
	GError            **error
){
	g_autofree gchar *id = int_text(row);
	g_autofree gchar *root = look->root > 0 ? int_text(look->root) : NULL;
	g_autofree gchar *volume = look->volume > 0 ? int_text(look->volume) : NULL;
	const gchar *state = look->reason != NULL ? "left" : look->same ? "same" : "planned";
	const gchar *params[10] = { id, state, look->reason, look->said, root, volume, look->folder_from, look->folder_to,
		look->folder_stays, look->follows >= 0 ? axis_music_naming_value((AxisMusicNaming)look->follows) : NULL };

	/* (The things of an album that is left are not stored: nothing of it is
	 * moved.) */
	return axis_db_conn_exec(conn, "UPDATE music_move_album SET state = $2, reason = $3, said = nullif(left($4, 1000), ''),"
		" root_id = $5::bigint, volume_id = $6::bigint, folder_from = $7, folder_to = $8, folder_stays = $9,"
		" follows = $10, looked_at = now() WHERE id = $1::bigint AND state = 'to_look'", 10, params, NULL, error) &&
		(strcmp(state, "planned") != 0 || axis_music_move_things_store(conn, row, look->things, error));
}

/* Two albums of the plan that would get one folder are both left as they are:
 * the names are compared with their letters' case and Unicode form set aside. */
static gboolean
leave_wanted_twice(
	AxisDbConn   *conn,
	const gchar  *plan,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GHashTable) wanted = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	const gchar *params[3] = { plan };
	guint i;

	if (!axis_db_conn_exec(conn, "SELECT id, root_id, folder_to, folder_from FROM music_move_album"
	        " WHERE plan_id = $1::bigint AND state = 'planned' AND run_id IS NULL AND folder_from <> folder_to ORDER BY id",
	        1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autofree gchar *plain = g_utf8_normalize(axis_db_result_get_text(rows, i, 2), -1, G_NORMALIZE_NFD);
		g_autofree gchar *folded = plain != NULL ? g_utf8_casefold(plain, -1) : g_strdup("");
		g_autofree gchar *key = g_strdup_printf("%s/%s", axis_db_result_get_text(rows, i, 1), folded);
		gpointer other = NULL;
		guint both[2];
		guint k;

		if (!g_hash_table_lookup_extended(wanted, key, NULL, &other)) {
			g_hash_table_insert(wanted, g_steal_pointer(&key), GUINT_TO_POINTER(i));
			continue;
		}
		both[0] = GPOINTER_TO_UINT(other);
		both[1] = i;
		for (k = 0; k < 2; k++) {
			g_autofree gchar *folder = axis_library_name_display(axis_db_result_get_text(rows, both[1 - k], 3));

			params[0] = axis_db_result_get_text(rows, both[k], 0);
			params[1] = "folder_wanted_twice";
			params[2] = folder;
			if (!axis_db_conn_exec(conn, "UPDATE music_move_album SET state = 'left', reason = $2, said = left($3, 1000)"
			        " WHERE id = $1::bigint AND state = 'planned'", 3, params, NULL, error))
				return FALSE;
		}
	}
	return TRUE;
}

/* One album of the plan, looked at and stored.  *@more: whether there was one. */
static gboolean
look_next(
	AxisMusic        *self,
	const gchar      *plan,
	AxisMusicNaming   naming,
	gboolean         *more,
	GError          **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisMusicMoveLook) look = NULL;
	const gchar *params[1] = { plan };
	AxisDbConn *conn;
	gboolean ok;

	*more = FALSE;
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_exec(conn, "SELECT id, album_id FROM music_move_album WHERE plan_id = $1::bigint"
		" AND state = 'to_look' ORDER BY place LIMIT 1", 1, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) > 0) {
		*more = TRUE;
		look = axis_music_move_look(self, conn, NULL, row_int(row, 0, 1), naming, error);
		ok = look != NULL && axis_db_conn_begin(conn, error);
		if (ok) {
			ok = store_look(conn, row_int(row, 0, 0), look, error) && axis_db_conn_commit(conn, error);
			if (!ok)
				axis_db_conn_rollback(conn, NULL);
		}
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_move_plan_make(
	AxisMusic     *self,
	GCancellable  *cancellable,
	gint64         plan,
	GError       **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(plan);
	const gchar *params[1] = { id };
	AxisMusicNaming naming = AXIS_MUSIC_NAMING_ALBUM_YEAR;
	AxisDbConn *conn;
	gboolean more = TRUE;
	gboolean ok;
	guint i;

	g_return_val_if_fail(self != NULL, FALSE);

	if (!axis_db_pool_exec(self->pool, "SELECT naming FROM music_move_plan WHERE id = $1::bigint AND state = 'making'", 1,
	        params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	/* (The choice of when the person asked, which its page names.) */
	for (i = 0; i < AXIS_MUSIC_N_NAMINGS; i++) {
		if (g_strcmp0(axis_db_result_get_text(row, 0, 0), axis_music_naming_value((AxisMusicNaming)i)) == 0)
			naming = (AxisMusicNaming)i;
	}
	while (more) {
		if (g_cancellable_set_error_if_cancelled(cancellable, error) || !look_next(self, id, naming, &more, error))
			return FALSE;
	}
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && leave_wanted_twice(conn, id, error) &&
		axis_db_conn_exec(conn, "UPDATE music_move_plan SET state = 'ready', ready_at = now() WHERE id = $1::bigint"
			" AND state = 'making'", 1, params, NULL, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_move_plan_job(
	AxisMusic       *self,
	AxisJobContext  *context,
	GError         **error
){
	JsonObject *payload = axis_job_context_get_payload(context);
	const gint64 plan = payload != NULL ? json_object_get_int_member_with_default(payload, "plan", 0) : 0;

	return axis_music_move_plan_make(self, axis_job_context_get_cancellable(context), plan, error);
}

/* ── What a yes covers ──────────────────────────────────────────── */

void
axis_music_move_batch_clear(AxisMusicMoveBatch *batch)
{
	g_clear_pointer(&batch->ids, g_array_unref);
	g_clear_pointer(&batch->digest, g_free);
	memset(batch, 0, sizeof(*batch));
}

gboolean
axis_music_move_batch(
	AxisDbConn          *conn,
	gint64               plan,
	gint                 from,
	AxisMusicMoveBatch  *batch,
	GError             **error
){
	g_autoptr(AxisDbResult) albums = NULL;
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree gchar *id = int_text(plan);
	g_autofree gchar *first = int_text(from);
	g_autofree gchar *most = int_text(AXIS_MUSIC_MOVE_BATCH + 1);
	const gchar *params[3] = { id, most, first };
	guint i;
	guint c;

	axis_music_move_batch_clear(batch);
	batch->next = -1;
	batch->ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (!axis_db_conn_exec(conn, "SELECT a.id, a.album_id, a.root_id, a.volume_id, a.folder_from, a.folder_to,"
	        " a.folder_stays, p.naming, p.id, a.place FROM music_move_album a JOIN music_move_plan p ON p.id = a.plan_id"
	        " WHERE a.plan_id = $1::bigint AND a.state = 'planned' AND a.run_id IS NULL AND p.state = 'ready'"
	        " AND a.place >= $3::integer ORDER BY a.place LIMIT $2::integer", 3, params, &albums, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(albums); i++) {
		g_autoptr(GPtrArray) things = NULL;
		const gint64 row = row_int(albums, i, 0);
		const gboolean moves = g_strcmp0(axis_db_result_get_text(albums, i, 4), axis_db_result_get_text(albums, i, 5)) != 0;
		guint t;

		things = axis_music_move_things_load(conn, row, error);
		if (things == NULL)
			return FALSE;
		/* (A page shows each of them, so it covers no more than so many.) */
		if (batch->albums == AXIS_MUSIC_MOVE_BATCH ||
		    (batch->albums > 0 && batch->things + things->len > AXIS_MUSIC_MOVE_ENTRIES)) {
			batch->next = (gint)row_int(albums, i, 9);
			break;
		}
		batch->things += things->len;
		for (c = 0; c < 9; c++) {
			const gchar *value = axis_db_result_get_text(albums, i, c);

			/* (With its NUL, so that no two rows run together.) */
			g_checksum_update(sum, (const guchar *)(value != NULL ? value : "-"), (gssize)strlen(value != NULL ? value : "-") + 1);
		}
		g_array_append_val(batch->ids, row);
		batch->albums++;
		batch->folders += moves ? 1 : 0;
		for (t = 0; t < things->len; t++) {
			const AxisMusicMoveThing *thing = g_ptr_array_index(things, t);
			g_autofree gchar *line = g_strdup_printf("%" G_GINT64_FORMAT "|%d|%d|%d|%d|%d|%d|%" G_GINT64_FORMAT "|%"
				G_GUINT64_FORMAT "|%" G_GINT64_FORMAT "|%" G_GINT64_FORMAT, thing->id, (gint)thing->kind, thing->in_from,
				thing->in_to, thing->made, thing->empties, (gint)thing->at, thing->library_file, thing->inode, thing->size,
				thing->mtime_ns);
			g_autofree gchar *before = axis_music_move_path(things, (gint)t, FALSE);
			g_autofree gchar *after = axis_music_move_path(things, (gint)t, TRUE);

			g_checksum_update(sum, (const guchar *)line, (gssize)strlen(line) + 1);
			g_checksum_update(sum, (const guchar *)before, (gssize)strlen(before) + 1);
			g_checksum_update(sum, (const guchar *)after, (gssize)strlen(after) + 1);
			if (axis_music_move_kind_is_folder(thing->kind))
				continue;
			batch->files += strcmp(before, after) != 0 ? 1 : 0;
			batch->renamed += axis_music_move_thing_moves(thing) ? 1 : 0;
		}
	}
	batch->digest = g_strdup(g_checksum_get_string(sum));
	return TRUE;
}
