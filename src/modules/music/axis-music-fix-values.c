/*
 * axis-music-fix-values.c - Fix tags: the undo by the values
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.9; design.md section 13, Undo.)  While
 * the originals of a run are kept, its undo brings the very files back
 * (axis-music-fix-undo.c).  Once they are gone, what is left of them is what
 * the run recorded: each frame or comment of the fields that it wrote, byte
 * for byte as it was before.  An undo by the values writes those back into the
 * files as they are now, and nothing else.
 *
 * It is a plan of Fix tags like any other, whose albums name the row of the run
 * that they undo (music_tag_album.undoes): the same job compares it, a person
 * sees and confirms it on the same pages, and the same run writes it, with the
 * same checks, proofs and originals of its own.  What differs is here: which
 * albums can be undone so, and what is written into a file.
 *
 *  - A field that the file has as the run wrote it gets its old value back; one
 *    that the run added goes.
 *  - A field that a person or another program changed since is kept, unless a
 *    person chose its old value for what the file has now (music_tag_back).
 *  - A field that a later run wrote, and that is as that run wrote it, is kept
 *    until that write is undone in this file: its old value is the later run's
 *    to bring back, and this run's is from before that one.  That holds too
 *    where the later run wrote this run's old value, or somebody wrote it over
 *    the later run's: this run is not undone there, since the undo of the later
 *    one brings its value back.
 *  - A value is written as it was, or not at all: a frame of one version of
 *    ID3v2 is not made one of another, and where the run did not record a value
 *    (it was the same already, in a run from before migration
 *    20261231190751), it is taken from the file only while the field is still
 *    as the run wrote it, and has the very text that the run recorded.
 */

#include "modules/music/axis-music-fix-private.h"

#include <string.h>

/* The file is not the run's any more when its length is another by more.  That
 * is the first look; then the sum of its audio must be the one that the run
 * stored.  A run from before migration 20261231190751 stored none: of its files
 * the length alone tells, and another recording of the same length is taken for
 * the run's. */
#define LENGTH_APART_MS 2000

#define ALL_FIELDS (AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_N_FIELDS) - 1)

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

/* ── Which albums can be undone so ──────────────────────────────── */

/* The values of the run's row n are not in the files any more, since an undo by
 * the values wrote its old ones back.  An undo can be undone so too, and then
 * that undo: whichever of them was written last says how it is.  (One that was
 * undone byte for byte is "undone", and counts for nothing.) */
#define UNDONE_BY_VALUES "coalesce((WITH RECURSIVE d AS (SELECT u.id, 1 AS deep FROM music_tag_album u WHERE u.undoes = n.id" \
	"  AND u.state IN ('written', 'part_written') UNION ALL SELECT u.id, d.deep + 1 FROM d JOIN music_tag_album u" \
	"  ON u.undoes = d.id AND u.state IN ('written', 'part_written')) SELECT d.deep % 2 = 1 FROM d ORDER BY d.id DESC LIMIT 1)," \
	" false)"

/* Why the album s (music_tag_album) of a run cannot be undone by the values
 * now, a word of axis_music_fix_album_reason_words(); NULL when it can.  While
 * an original of it is kept, its undo is the one that brings the file back.
 *
 * A later run of Fix tags comes first.  An undo by the values is none, nor is the
 * run that it undid, whether it wrote all of the old values back or some: what
 * is left of that run then holds its own fields, file by file
 * (axis_music_fix_old_load()), and keeps no other from its undo. */
#define WHY_SQL "CASE WHEN s.run_id IS NULL OR s.state NOT IN ('written', 'part_written') THEN 'undo_not_written'" \
	" WHEN s.undo_over IS NULL AND EXISTS (SELECT 1 FROM music_tag_undo u WHERE u.id = s.undo_id" \
	"  AND u.state IN ('waiting', 'running')) THEN 'undo_running'" \
	" WHEN EXISTS (SELECT 1 FROM music_tag_album n WHERE n.album_id = s.album_id AND n.id > s.id AND n.run_id IS NOT NULL" \
	"  AND (n.state IN ('writing', 'putting_back') OR (n.state IN ('written', 'part_written') AND n.undoes IS NULL" \
	"  AND NOT " UNDONE_BY_VALUES "))) THEN 'undo_later_run'" \
	" WHEN EXISTS (SELECT 1 FROM music_tag_file h JOIN import_recycle c ON c.id = h.recycle_id WHERE h.tag_album_id = s.id" \
	"  AND h.step NOT IN ('undone', 'given_up') AND c.state = 'kept') THEN 'undo_held'" \
	" WHEN NOT EXISTS (SELECT 1 FROM music_tag_file h WHERE h.tag_album_id = s.id AND h.step = 'settled'" \
	"  AND h.music_file_id IS NOT NULL) THEN 'undo_nothing_left'" \
	" WHEN (SELECT m.tags_skipped FROM music_album m WHERE m.id = s.album_id) THEN 'undo_skipped' END"

/* The code of WHY_SQL as one that lives. */
static const gchar *
why_of(const gchar *text)
{
	static const gchar *const codes[] = { "undo_not_written", "undo_running", "undo_later_run", "undo_held",
		"undo_nothing_left", "undo_skipped" };
	guint i;

	for (i = 0; text != NULL && i < G_N_ELEMENTS(codes); i++) {
		if (strcmp(text, codes[i]) == 0)
			return codes[i];
	}
	return NULL;
}

gboolean
axis_music_fix_values_why(
	AxisMusic    *self,
	gint64        source,
	const gchar **code,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(source);
	const gchar *params[1] = { id };

	*code = NULL;
	if (!axis_db_pool_exec(self->pool, "SELECT " WHY_SQL " FROM music_tag_album s WHERE s.id = $1::bigint", 1, params, &row,
	        error))
		return FALSE;
	*code = axis_db_result_get_n_rows(row) == 0 ? "undo_not_written" : why_of(axis_db_result_get_text(row, 0, 0));
	return TRUE;
}

static void
left_free(gpointer data)
{
	AxisMusicFixUndoLeft *left = data;

	g_free(left->title);
	g_free(left->said);
	g_free(left);
}

void
axis_music_fix_values_clear(AxisMusicFixValues *values)
{
	g_clear_pointer(&values->left, g_ptr_array_unref);
	g_free(values->ids);
	g_free(values->label);
	memset(values, 0, sizeof(*values));
}

static gboolean
look_on(
	AxisDbConn          *conn,
	gint64               run,
	gint64               tag_album,
	AxisMusicFixValues  *values,
	GError             **error
){
	g_autoptr(AxisDbResult) of = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *run_id = int_text(run);
	g_autofree gchar *only = int_text(tag_album);
	const gchar *params[2] = { run_id, only };
	guint i;

	memset(values, 0, sizeof(*values));
	values->run = run;
	values->tag_album = tag_album;
	values->left = g_ptr_array_new_with_free_func(left_free);
	if (!axis_db_conn_exec(conn, "SELECT p.label FROM music_tag_run r JOIN music_tag_plan p ON p.id = r.plan_id"
	        " WHERE r.id = $1::bigint AND ($2::bigint = 0 OR EXISTS (SELECT 1 FROM music_tag_album a WHERE a.id = $2::bigint"
	        " AND a.run_id = r.id))", 2, params, &of, error) ||
	    !axis_db_conn_exec(conn, "SELECT s.id, s.album_id, t.title, " WHY_SQL ", x.files, x.gone FROM music_tag_album s"
	        " JOIN music_album a ON a.id = s.album_id JOIN meta_title t ON t.id = a.title_id CROSS JOIN LATERAL (SELECT"
	        " count(*) FILTER (WHERE f.music_file_id IS NOT NULL) AS files, count(*) FILTER (WHERE f.music_file_id IS NULL)"
	        " AS gone FROM music_tag_file f WHERE f.tag_album_id = s.id AND f.step = 'settled') x WHERE s.run_id = $1::bigint"
	        " AND ($2::bigint = 0 OR s.id = $2::bigint) AND (s.id = $2::bigint OR s.state IN ('written', 'part_written'))"
	        " ORDER BY s.place", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(of) == 0) {
		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND,
			"There is no such run, or it did not write this album.");
		return FALSE;
	}
	values->label = g_strdup(axis_db_result_get_text(of, 0, 0));
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *code = why_of(axis_db_result_get_text(rows, i, 3));

		if (code != NULL) {
			AxisMusicFixUndoLeft *left = g_new0(AxisMusicFixUndoLeft, 1);

			left->album = row_int(rows, i, 1);
			left->title = g_strdup(axis_db_result_get_text(rows, i, 2));
			left->code = code;
			g_ptr_array_add(values->left, left);
			values->held += strcmp(code, "undo_held") == 0 ? 1 : 0;
			continue;
		}
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, ids->len > 1 ? "," : "", row_int(rows, i, 0));
		values->albums++;
		values->files += (guint)row_int(rows, i, 4);
		values->gone += (guint)row_int(rows, i, 5);
	}
	g_string_append_c(ids, '}');
	values->ids = g_strdup(ids->str);
	return TRUE;
}

gboolean
axis_music_fix_values_look(
	AxisMusic           *self,
	gint64               run,
	gint64               tag_album,
	AxisMusicFixValues  *values,
	GError             **error
){
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && values != NULL, FALSE);

	memset(values, 0, sizeof(*values));
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = look_on(conn, run, tag_album, values, error);
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		axis_music_fix_values_clear(values);
	return ok;
}

gboolean
axis_music_fix_values_ask(
	AxisMusic          *self,
	gint64              run,
	gint64              tag_album,
	const gchar        *made_by,
	gint64             *plan,
	AxisMusicFixAsked  *asked,
	GError            **error
){
	g_auto(AxisMusicFixValues) values = { 0 };
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(self != NULL && plan != NULL && asked != NULL, FALSE);
	g_return_val_if_fail(made_by != NULL && made_by[0] != '\0', FALSE);

	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) && axis_music_fix_lock_presses(conn, error) &&
		look_on(conn, run, tag_album, &values, error);
	if (ok && values.albums == 0) {
		const AxisMusicFixUndoLeft *left = values.left->len > 0 ? g_ptr_array_index(values.left, 0) : NULL;

		g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED, left != NULL && tag_album != 0 ?
			axis_music_fix_album_reason_words(left->code) :
			"No album of this run can be undone by the values now.");
		ok = FALSE;
	}
	ok = ok && axis_music_fix_plan_undo(conn, &values, made_by, plan, asked, error) && axis_db_conn_commit(conn, error);
	if (!ok)
		axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
	return ok;
}

/* ── What the run recorded ──────────────────────────────────────── */

GBytes *
axis_music_fix_bytes_of(const gchar *hex)
{
	g_autofree guint8 *out = NULL;
	gsize n;
	gsize i;

	if (hex == NULL)
		return NULL;
	n = strlen(hex) / 2;
	out = g_malloc(n + 1);
	for (i = 0; i < n; i++)
		out[i] = (guint8)((g_ascii_xdigit_value(hex[2 * i]) << 4) | g_ascii_xdigit_value(hex[2 * i + 1]));
	return g_bytes_new_take(g_steal_pointer(&out), n);
}

void
axis_music_fix_seen_add(
	GChecksum   *sum,
	const gchar *key,
	GBytes      *bytes
){
	gsize length = 0;
	const guint8 *data = g_bytes_get_data(bytes, &length);
	g_autofree gchar *head = g_strdup_printf("%s\n%" G_GSIZE_FORMAT "\n", key, length);

	g_checksum_update(sum, (const guchar *)head, -1);
	g_checksum_update(sum, data, (gssize)length);
}

static void
old_row_free(gpointer data)
{
	AxisMusicFixOldRow *row = data;

	g_free(row->key);
	g_free(row->said);
	g_clear_pointer(&row->before, g_bytes_unref);
	g_clear_pointer(&row->after, g_bytes_unref);
	g_free(row);
}

static void
later_free(gpointer data)
{
	AxisMusicFixLater *later = data;

	axis_music_fix_old_free(later->wrote);
	g_free(later);
}

void
axis_music_fix_old_free(AxisMusicFixOld *old)
{
	if (old == NULL)
		return;
	g_ptr_array_unref(old->later);
	axis_music_tag_fields_clear(&old->fields);
	g_free(old->audio_sum);
	g_ptr_array_unref(old->rows);
	g_hash_table_unref(old->chosen);
	g_free(old);
}

/* The songs that the run's row $1 wrote and that are in another album now, each
 * where the library has it. */
static gboolean
load_moved(
	AxisMusic  *self,
	gint64      source,
	GPtrArray  *files,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(source);
	const gchar *params[1] = { id };
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT m.id, coalesce(m.track_id, 0), l.id, l.root_id, l.volume_id, l.rel_path"
	        " FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id JOIN music_file m ON m.id = f.music_file_id"
	        " JOIN library_file l ON l.id = m.file_id WHERE a.id = $1::bigint AND f.step = 'settled' AND m.album_id <>"
	        " a.album_id ORDER BY f.id", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicFixFile *file = g_new0(AxisMusicFixFile, 1);

		file->song = row_int(rows, i, 0);
		file->track = row_int(rows, i, 1);
		file->library_file = row_int(rows, i, 2);
		file->root = row_int(rows, i, 3);
		file->volume = row_int(rows, i, 4);
		file->rel_path = g_strdup(axis_db_result_get_text(rows, i, 5));
		file->length_ms = file->track_length_ms = -1;
		/* (It is not looked at: @present stays FALSE.) */
		axis_music_fix_file_leave(file, "another_album");
		g_ptr_array_add(files, file);
	}
	return TRUE;
}

/* What runs wrote into the files @ids (a bigint[] of music_tag_file as text),
 * each by its id in @olds. */
static gboolean
read_olds(
	AxisMusic    *self,
	const gchar  *ids,
	GHashTable   *olds,
	GError      **error
){
	g_autoptr(AxisDbResult) files = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1] = { ids };
	guint at = 0;
	guint i;
	guint k;

	/* (Every row of a ticked group but those that the run kept; of the fields
	 * that it did not change they are dropped below.) */
	if (!axis_db_pool_exec(self->pool, "SELECT f.id, coalesce(f.library_file_id, 0), coalesce(f.length_ms, -1), f.audio,"
	        " f.id3_version, f.fields::text, (a.undoes IS NOT NULL)::integer, f.audio_sum FROM music_tag_file f"
	        " JOIN music_tag_album a ON a.id = f.tag_album_id WHERE f.id = ANY ($1::bigint[]) ORDER BY f.id", 1, params, &files,
	        error) ||
	    !axis_db_pool_exec(self->pool, "SELECT c.tag_file_id, c.field, c.key, (c.action = 'same')::integer,"
	        " encode(c.before_bytes, 'hex'), encode(c.after_bytes, 'hex'), CASE WHEN c.action = 'same' AND c.before_bytes IS NULL"
	        " THEN c.before END FROM music_tag_file f JOIN music_tag_album a"
	        " ON a.id = f.tag_album_id JOIN music_tag_run r ON r.id = a.run_id JOIN music_tag_change c ON c.tag_file_id = f.id"
	        " AND c.field_group = ANY (r.field_groups) AND c.action <> 'kept' WHERE f.id = ANY ($1::bigint[])"
	        " ORDER BY c.tag_file_id, c.id", 1, params, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(files); i++) {
		const gint64 file_id = row_int(files, i, 0);
		const gchar *version = axis_db_result_get_text(files, i, 4);
		gint64 *key = g_new(gint64, 1);
		AxisMusicFixOld *old = g_new0(AxisMusicFixOld, 1);

		*key = file_id;
		g_hash_table_insert(olds, key, old);
		old->rows = g_ptr_array_new_with_free_func(old_row_free);
		old->chosen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
		old->later = g_ptr_array_new_with_free_func(later_free);
		old->library_file = row_int(files, i, 1);
		old->length_ms = row_int(files, i, 2);
		old->audio = g_strcmp0(axis_db_result_get_text(files, i, 3), "flac") == 0 ? "flac" : "mp3";
		old->version = g_strcmp0(version, "2.4") == 0 ? 4 : g_strcmp0(version, "2.3") == 0 ? 3 : 0;
		old->undid = row_int(files, i, 6) != 0;
		old->audio_sum = g_strdup(axis_db_result_get_text(files, i, 7));
		if (!axis_music_fix_fields_from_json(axis_db_result_get_text(files, i, 5), &old->fields)) {
			g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED, "What a run wrote cannot be read back.");
			return FALSE;
		}
		while (at < axis_db_result_get_n_rows(rows) && row_int(rows, at, 0) < file_id)
			at++;
		for (k = at; k < axis_db_result_get_n_rows(rows) && row_int(rows, k, 0) == file_id; k++) {
			if (row_int(rows, k, 3) == 0)
				old->written |= axis_music_fix_field_bits(axis_db_result_get_text(rows, k, 1));
		}
		for (; at < axis_db_result_get_n_rows(rows) && row_int(rows, at, 0) == file_id; at++) {
			const guint32 field = axis_music_fix_field_bits(axis_db_result_get_text(rows, at, 1));
			AxisMusicFixOldRow *row;

			if ((field & old->written) == 0)
				continue;
			row = g_new0(AxisMusicFixOldRow, 1);
			row->field = field;
			row->key = g_strdup(axis_db_result_get_text(rows, at, 2));
			row->same = row_int(rows, at, 3) != 0;
			row->before = axis_music_fix_bytes_of(axis_db_result_get_text(rows, at, 4));
			row->after = axis_music_fix_bytes_of(axis_db_result_get_text(rows, at, 5));
			row->said = g_strdup(axis_db_result_get_text(rows, at, 6));
			g_ptr_array_add(old->rows, row);
		}
	}
	return TRUE;
}

static GHashTable *
olds_new(void)
{
	return g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, (GDestroyNotify)axis_music_fix_old_free);
}

/* What was read of the file @id, taken out of @olds; or %NULL. */
static AxisMusicFixOld *
take_old(
	GHashTable *olds,
	gint64      id
){
	gpointer key = NULL;
	gpointer old = NULL;

	if (!g_hash_table_steal_extended(olds, &id, &key, &old))
		return NULL;
	g_free(key);
	return old;
}

/* Gives the @old of each of @files the writes that stand after the run's row
 * @source: of each field the last one.  One that undid a write from after
 * @source is none, since the two leave the field as it was. */
static gboolean
load_later(
	AxisMusic  *self,
	gint64      source,
	GPtrArray  *files,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GHashTable) olds = olds_new();
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *id = int_text(source);
	const gchar *params[1] = { id };
	guint i;
	guint k;

	if (!axis_db_pool_exec(self->pool, "WITH" AXIS_MUSIC_FIX_STANDS_SQL("SELECT music_file_id FROM music_tag_file"
	        " WHERE tag_album_id = $1::bigint AND music_file_id IS NOT NULL", "0") " SELECT l.song, l.file, string_agg(l.field,"
	        " ','), coalesce(bool_or(l.undoes = $1::bigint), false)::integer FROM (SELECT DISTINCT ON (song, field) song, field,"
	        " file, undoes FROM stands WHERE album > $1::bigint"
	        " AND (undoes IS NULL OR undoes <= $1::bigint) ORDER BY song, field, album DESC) l GROUP BY l.song, l.file"
	        " ORDER BY l.song, l.file", 1, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		g_string_append_printf(ids, "%s%s", i > 0 ? "," : "", axis_db_result_get_text(rows, i, 1));
	g_string_append_c(ids, '}');
	if (!read_olds(self, ids->str, olds, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_auto(GStrv) fields = g_strsplit(axis_db_result_get_text(rows, i, 2), ",", -1);
		AxisMusicFixOld *wrote = take_old(olds, row_int(rows, i, 1));
		AxisMusicFixLater *later;
		AxisMusicFixFile *file = NULL;

		for (k = 0; k < files->len && file == NULL; k++) {
			AxisMusicFixFile *one = g_ptr_array_index(files, k);

			if (one->song == row_int(rows, i, 0) && one->old != NULL)
				file = one;
		}
		if (wrote == NULL || file == NULL) {
			axis_music_fix_old_free(wrote);
			continue;
		}
		later = g_new0(AxisMusicFixLater, 1);
		later->wrote = wrote;
		later->its_undo = row_int(rows, i, 3) != 0;
		for (k = 0; fields[k] != NULL; k++)
			later->fields |= axis_music_fix_field_bits(fields[k]);
		g_ptr_array_add(file->old->later, later);
	}
	return TRUE;
}

gboolean
axis_music_fix_old_load(
	AxisMusic  *self,
	gint64      source,
	GPtrArray  *files,
	GError    **error
){
	g_autoptr(AxisDbResult) wrote = NULL;
	g_autoptr(AxisDbResult) chosen = NULL;
	g_autoptr(GHashTable) olds = olds_new();
	g_autoptr(GString) ids = g_string_new("{");
	g_autofree gchar *id = int_text(source);
	const gchar *params[1] = { id };
	guint next = 0;
	guint i;
	guint k;

	if (!axis_db_pool_exec(self->pool, "SELECT id, music_file_id FROM music_tag_file WHERE tag_album_id = $1::bigint"
	        " AND step = 'settled' AND music_file_id IS NOT NULL ORDER BY id", 1, params, &wrote, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT b.tag_file_id, b.field, b.seen FROM music_tag_file f JOIN music_tag_back b"
	        " ON b.tag_file_id = f.id AND b.back WHERE f.tag_album_id = $1::bigint ORDER BY b.tag_file_id", 1, params, &chosen, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(wrote); i++)
		g_string_append_printf(ids, "%s%s", i > 0 ? "," : "", axis_db_result_get_text(wrote, i, 0));
	g_string_append_c(ids, '}');
	if (!read_olds(self, ids->str, olds, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(wrote); i++) {
		const gint64 file_id = row_int(wrote, i, 0);
		AxisMusicFixFile *file = NULL;

		for (k = 0; k < files->len && file == NULL; k++) {
			AxisMusicFixFile *one = g_ptr_array_index(files, k);

			if (one->song == row_int(wrote, i, 1))
				file = one;
		}
		if (file != NULL)
			file->old = take_old(olds, file_id);
		if (file == NULL || file->old == NULL)
			continue;
		while (next < axis_db_result_get_n_rows(chosen) && row_int(chosen, next, 0) < file_id)
			next++;
		for (; next < axis_db_result_get_n_rows(chosen) && row_int(chosen, next, 0) == file_id; next++)
			g_hash_table_insert(file->old->chosen, g_strdup(axis_db_result_get_text(chosen, next, 1)),
				g_strdup(axis_db_result_get_text(chosen, next, 2)));
	}
	for (i = files->len; i > 0; i--) {
		if (((const AxisMusicFixFile *)g_ptr_array_index(files, i - 1))->old == NULL)
			g_ptr_array_remove_index(files, i - 1);
	}
	return load_later(self, source, files, error) && load_moved(self, source, files, error);
}

gboolean
axis_music_fix_old_apart(const AxisMusicFixFile *file)
{
	const AxisMusicFixOld *old = file->old;

	return old->library_file != file->library_file || g_strcmp0(old->audio, file->audio) != 0 ||
		(old->length_ms > 0 && file->length_ms > 0 && ABS(old->length_ms - file->length_ms) > LENGTH_APART_MS);
}

/* ── What goes back into a file ─────────────────────────────────── */

static GPtrArray *
items_new(void)
{
	return g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_tag_old_item_free);
}

static void
add_item(
	GPtrArray   *items,
	const gchar *key,
	GBytes      *bytes
){
	AxisMusicTagOldItem *item = g_new0(AxisMusicTagOldItem, 1);

	item->key = g_strdup(key);
	item->bytes = g_bytes_ref(bytes);
	g_ptr_array_add(items, item);
}

/* The key of @change as music_tag_change has it. */
static gchar *
key_of(const AxisMusicTagChange *change)
{
	return change->desc != NULL ? g_strdup_printf("%s:%s", change->id, change->desc) : g_strdup(change->id);
}

/* Whether the file has the very values of @change's key: the same bytes, or the
 * same text.  (To the writer "01/3" and "1/3" are one number.  Here the other
 * style says that somebody wrote it since.) */
static gboolean
exactly(const AxisMusicTagChange *change)
{
	guint i;

	if (change->before->len != change->after->len)
		return FALSE;
	for (i = 0; i < change->before->len; i++) {
		const AxisMusicTagHeld *held = g_ptr_array_index(change->before, i);
		const AxisMusicTagValue *value = g_ptr_array_index(change->after, i);

		if (value->raw != NULL && g_bytes_equal(held->bytes, value->raw))
			continue;
		if (held->value == NULL || value->value == NULL || held->length != value->length ||
		    memcmp(held->value, value->value, value->length) != 0)
			return FALSE;
	}
	return TRUE;
}

/* The fields of @old that @tags has as the run wrote them, and in *@now what
 * @tags has of all of them. */
static gboolean
as_written(
	const AxisMusicFixOld   *old,
	const AxisMusicTagFile  *tags,
	AxisMusicTagChanges    **now,
	guint32                 *same
){
	g_autoptr(AxisMusicTagPlan) plan = NULL;
	g_autofree gchar *why = NULL;
	guint i;

	if (old->undid) {
		g_autoptr(GPtrArray) items = items_new();
		AxisMusicTagOld wrote = { old->written, old->version, items };

		for (i = 0; i < old->rows->len; i++) {
			const AxisMusicFixOldRow *row = g_ptr_array_index(old->rows, i);

			if (row->after != NULL)
				add_item(items, row->key, row->after);
		}
		/* (Into a file without a tag, an undo wrote frames of the version
		 * that they were of.) */
		if (tags->kind == AXIS_MUSIC_TAG_MP3 && old->version == 0)
			wrote.version = tags->version != 0 ? tags->version : 3;
		plan = axis_music_tag_plan_old(tags, &wrote, &why);
	} else {
		plan = axis_music_tag_plan_of(tags->kind, tags->version != 0 ? tags->version : old->version, &old->fields,
			old->written);
	}
	if (plan == NULL)
		return FALSE;
	*now = axis_music_tag_compared(tags, plan);
	*same = old->written & ~(*now)->changed;
	for (i = 0; i < (*now)->keys->len; i++) {
		const AxisMusicTagChange *change = g_ptr_array_index((*now)->keys, i);

		if (!exactly(change))
			*same &= ~AXIS_MUSIC_TAG_BIT(change->field);
	}
	return TRUE;
}

/* The fields of @old that a later run wrote and that still stand: in *@held those
 * that @tags has as that run wrote them, and in *@over those that somebody
 * wrote over since.  What is in the file is no value of the run @old then, also
 * where it is the same by chance.  *@others: of both, those that are not of an
 * undo of the run @old itself, which brought its old value back. */
static void
written_later(
	const AxisMusicFixOld  *old,
	const AxisMusicTagFile *tags,
	guint32                *held,
	guint32                *over,
	guint32                *others
){
	guint i;

	*held = *over = *others = 0;
	for (i = 0; i < old->later->len; i++) {
		const AxisMusicFixLater *later = g_ptr_array_index(old->later, i);
		g_autoptr(AxisMusicTagChanges) now = NULL;
		guint32 same = 0;

		if (!as_written(later->wrote, tags, &now, &same))
			same = 0;
		*held |= later->fields & same;
		*over |= later->fields & ~same;
		*others |= later->its_undo ? 0 : later->fields;
	}
}

/* What @now has of the field @bit, summed as a person's choice names it;
 * *@large: more of it than an undo of the write could keep. */
static gchar *
seen_of(
	const AxisMusicTagChanges *now,
	guint32                    bit,
	gboolean                  *large
){
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	guint i;
	guint k;

	*large = FALSE;
	for (i = 0; i < now->keys->len; i++) {
		const AxisMusicTagChange *change = g_ptr_array_index(now->keys, i);
		g_autofree gchar *key = key_of(change);

		for (k = 0; AXIS_MUSIC_TAG_BIT(change->field) == bit && k < change->before->len; k++) {
			GBytes *bytes = ((const AxisMusicTagHeld *)g_ptr_array_index(change->before, k))->bytes;

			*large = *large || g_bytes_get_size(bytes) > AXIS_MUSIC_FIX_UNDO_ITEM_MAX;
			axis_music_fix_seen_add(sum, key, bytes);
		}
	}
	return g_strdup(g_checksum_get_string(sum));
}

/* The rows of @change: @kept is why the write leaves it, or %NULL.  Every frame
 * that is shown has its bytes: a write takes them out, and a person's choice is
 * of them. */
static void
add_rows(
	JsonBuilder              *builder,
	const AxisMusicTagChange *change,
	const gchar              *kept
){
	const guint rows = MAX(change->before->len, change->after->len);
	const gboolean stored = g_strcmp0(kept, "not_stored") != 0;
	g_autofree gchar *key = key_of(change);
	guint i;

	for (i = 0; i < rows; i++) {
		const AxisMusicTagHeld *held = i < change->before->len ? g_ptr_array_index(change->before, i) : NULL;
		const AxisMusicTagValue *value = stored && i < change->after->len ? g_ptr_array_index(change->after, i) : NULL;
		g_autofree gchar *before = held != NULL ? axis_music_fix_shown(held->value, held->length) : NULL;
		g_autofree gchar *after = value != NULL ? axis_music_fix_shown(value->value, value->length) : NULL;
		const gboolean fits = held != NULL && g_bytes_get_size(held->bytes) <= AXIS_MUSIC_FIX_UNDO_ITEM_MAX;
		const gchar *why = kept;
		const gchar *action;

		if (kept != NULL) {
			action = "kept";
		} else if (change->effect == AXIS_MUSIC_TAG_SAME) {
			action = "same";
		} else if (held == NULL) {
			action = "added";
		} else if (value == NULL) {
			action = "removed";
			why = "not_before";
		} else {
			action = axis_music_fix_changed_how(held, value, before, after);
		}
		if (held == NULL && value == NULL)
			continue;
		if (!fits && before != NULL) {
			/* (Kept as it is, and only shown.) */
			gchar *last = g_utf8_find_prev_char(before, before + MIN(strlen(before), 4096));

			*(last != NULL ? last : before) = '\0';
		}
		json_builder_begin_object(builder);
		axis_music_fix_add_text(builder, "field", axis_music_fix_field_name(change->field));
		axis_music_fix_add_text(builder, "field_group", axis_music_fix_field_group(change->field));
		axis_music_fix_add_text(builder, "key", key);
		json_builder_set_member_name(builder, "place");
		json_builder_add_int_value(builder, i);
		axis_music_fix_add_text(builder, "action", action);
		axis_music_fix_add_text(builder, "why", why);
		axis_music_fix_add_text(builder, "before", before);
		if (fits)
			axis_music_fix_add_bytes(builder, "bytes", held->bytes);
		axis_music_fix_add_text(builder, "after", after);
		if (value != NULL && value->raw != NULL)
			axis_music_fix_add_bytes(builder, "after_bytes", value->raw);
		json_builder_end_object(builder);
	}
}

void
axis_music_fix_values_work_out(
	AxisMusicFixFile       *file,
	const AxisMusicTagFile *tags,
	AxisMusicFixOutcome    *outcome
){
	const AxisMusicFixOld *old = file->old;
	static const AxisMusicTagFields none;
	g_autoptr(AxisMusicTagChanges) now = NULL;
	g_autoptr(AxisMusicTagChanges) all = NULL;
	g_autoptr(AxisMusicTagChanges) changes = NULL;
	g_autoptr(AxisMusicTagPlan) all_plan = NULL;
	g_autoptr(AxisMusicTagPlan) plan = NULL;
	g_autoptr(GPtrArray) items = items_new();
	g_autoptr(GPtrArray) wanted = items_new();
	g_autoptr(JsonBuilder) builder = json_builder_new();
	g_autofree gchar *why = NULL;
	const gboolean mp3 = tags->kind == AXIS_MUSIC_TAG_MP3;
	/* (Axis gives a file without a tag one of ID3v2.3.) */
	const guint wrote = old->version != 0 ? old->version : old->undid && tags->version != 0 ? tags->version : 3;
	AxisMusicTagOld back = { old->written, old->version, items };
	AxisMusicTagRefusal refusal = AXIS_MUSIC_TAG_REFUSAL_NONE;
	guint32 as_wrote = 0;
	guint32 lacking = 0;	/* a value of it was not recorded, and is not in the file any more */
	guint32 large = 0;
	guint32 theirs = 0;	/* a later run's still */
	guint32 over = 0;	/* a later run's, until somebody wrote it */
	guint32 others = 0;	/* both, but for an undo of this run */
	guint32 write = 0;
	guint i;
	guint k;

	/* Another file has the song's place: the old values were never its.  (Of a
	 * run that stored no sum of the audio, nothing more is known.) */
	if (axis_music_fix_old_apart(file) || (old->audio_sum != NULL && g_strcmp0(old->audio_sum, file->audio_sum) != 0)) {
		axis_music_fix_file_leave(file, "another_file");
		return;
	}
	if (mp3 && tags->version != 0 && tags->version != wrote) {
		axis_music_fix_file_leave(file, "tag_version_changed");
		return;
	}
	if (!as_written(old, tags, &now, &as_wrote)) {
		axis_music_fix_file_leave(file, "old_values_unusable");
		return;
	}
	for (i = 0; i < old->rows->len; i++) {
		const AxisMusicFixOldRow *row = g_ptr_array_index(old->rows, i);

		if (row->before != NULL)
			add_item(items, row->key, row->before);
		else if (row->same && (row->field & as_wrote) == 0)
			lacking |= row->field;
	}
	/* What the run found the same already and did not record is in the file
	 * still, where the field is as the run wrote it.  Its text must be the one
	 * recorded: where the run changed another key of the field, it wrote this one
	 * anew too, and in its own style. */
	for (i = 0; i < now->keys->len; i++) {
		const AxisMusicTagChange *change = g_ptr_array_index(now->keys, i);
		g_autofree gchar *key = key_of(change);
		guint carried = 0;
		gboolean known = TRUE;

		for (k = 0; k < old->rows->len; k++) {
			const AxisMusicFixOldRow *row = g_ptr_array_index(old->rows, k);
			const AxisMusicTagHeld *held;
			g_autofree gchar *said = NULL;

			if (!row->same || row->before != NULL || (row->field & as_wrote) == 0 || strcmp(row->key, key) != 0)
				continue;
			held = carried < change->before->len ? g_ptr_array_index(change->before, carried) : NULL;
			said = held != NULL ? axis_music_fix_shown(held->value, held->length) : NULL;
			known = known && said != NULL && g_strcmp0(said, row->said) == 0;
			carried++;
		}
		if (carried == 0)
			continue;
		if (!known || carried != change->before->len) {
			lacking |= AXIS_MUSIC_TAG_BIT(change->field);
			continue;
		}
		for (k = 0; k < change->before->len; k++)
			add_item(items, key, ((const AxisMusicTagHeld *)g_ptr_array_index(change->before, k))->bytes);
	}
	/* (Frames that were carried are of the file's own version.) */
	if (mp3 && back.version == 0 && items->len > 0)
		back.version = wrote;
	all_plan = axis_music_tag_plan_old(tags, &back, &why);
	if (all_plan == NULL) {
		axis_music_fix_file_leave(file, "old_values_unusable");
		return;
	}
	all = axis_music_tag_compared(tags, all_plan);
	written_later(old, tags, &theirs, &over, &others);

	for (i = 0; i < AXIS_MUSIC_TAG_N_FIELDS; i++) {
		const guint32 bit = AXIS_MUSIC_TAG_BIT(i);
		const gchar *name = axis_music_fix_field_name((AxisMusicTagField)i);
		g_autofree gchar *seen = NULL;
		gboolean too_large = FALSE;

		if ((all->changed & bit) == 0 || (theirs & bit) != 0)
			continue;
		seen = seen_of(all, bit, &too_large);
		if (too_large)
			large |= bit;
		else if ((lacking & bit) == 0 && ((as_wrote & ~over & bit) != 0 || g_strcmp0(g_hash_table_lookup(old->chosen, name),
		         seen) == 0))
			write |= bit;
	}
	for (i = 0; i < items->len; i++) {
		const AxisMusicTagOldItem *item = g_ptr_array_index(items, i);

		for (k = 0; k < all->keys->len; k++) {
			const AxisMusicTagChange *change = g_ptr_array_index(all->keys, k);
			g_autofree gchar *key = key_of(change);

			if (strcmp(key, item->key) == 0 && (write & AXIS_MUSIC_TAG_BIT(change->field)) != 0)
				add_item(wanted, item->key, item->bytes);
		}
	}
	back.fields = write;
	back.items = wanted;
	plan = axis_music_tag_plan_old(tags, &back, &why);
	if (plan == NULL) {
		axis_music_fix_file_leave(file, "old_values_unusable");
		return;
	}
	changes = axis_music_tag_would_change(tags, plan, &refusal, &why);
	if (changes == NULL) {
		axis_music_fix_file_leave(file, axis_music_tag_refusal_name(refusal));
		return;
	}
	if (write != 0 && !file->audio_begins) {
		axis_music_fix_file_leave(file, axis_music_tag_refusal_name(AXIS_MUSIC_TAG_REFUSAL_PROOF_AUDIO_START));
		return;
	}
	if (!axis_music_fix_undo_fits(changes)) {
		axis_music_fix_file_leave(file, "undo_too_large");
		return;
	}

	json_builder_begin_array(builder);
	for (i = 0; i < all->keys->len; i++) {
		const AxisMusicTagChange *change = g_ptr_array_index(all->keys, i);
		const guint32 bit = AXIS_MUSIC_TAG_BIT(change->field);
		const gboolean there = (all->changed & bit) == 0;

		/* (An old value that is there already is a later run's too where that
		 * one wrote the field: "same" would say that this run is undone.) */
		add_rows(builder, change, (there && (others & bit) == 0) || (write & bit) != 0 ? NULL : there || (theirs & bit) != 0 ?
			"later_run" : (large & bit) != 0 ? "now_too_large" : (lacking & bit) != 0 ? "not_stored" : "changed_since");
	}
	json_builder_end_array(builder);
	outcome->rows = axis_music_fix_builder_text(builder);
	outcome->fields = axis_music_fix_fields_to_json(&none);
	outcome->kept = ALL_FIELDS & ~write;
	outcome->verdict = write != 0 ? "changes" : "matches";
	outcome->track_by = NULL;
	outcome->track_writes = FALSE;
}
