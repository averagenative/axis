/*
 * axis-music-fix-choose.c - Fix tags: what a person chooses about an album
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 6, task 8.5; design.md section 13, An album's plan
 * and Keeping a field.)  "Keep as it is" adds a group of fields to those kept
 * of the album; "Skip this album" leaves it out of every run; and a person
 * may let Axis write a value of a song's own identity although the file's
 * length is not its track's; and, in an undo by the values, may have the old
 * value of a field put back although the field changed since the run.  Each can
 * be taken back.  A choice is a row of
 * the database and an entry in the album's history: no file is read or
 * written, and no comparison starts here (the pages ask for one,
 * axis-music-web-tags-choose.c).
 */

#include "modules/music/axis-music-fix-private.h"

#include <string.h>

/* What the check of music_tag_let has: the fields of a song's identity, which
 * a comparison keeps where the length is another (OWN_IDENTITY). */
static const struct
{
	const gchar       *name;
	AxisMusicTagField  field;
} own_fields[] = {
	{ "title", AXIS_MUSIC_TAG_FIELD_TITLE },
	{ "artist", AXIS_MUSIC_TAG_FIELD_ARTIST },
	{ "artist_id", AXIS_MUSIC_TAG_FIELD_ARTIST_ID },
	{ "recording_id", AXIS_MUSIC_TAG_FIELD_RECORDING_ID },
	{ "release_track_id", AXIS_MUSIC_TAG_FIELD_RELEASE_TRACK_ID }
};

guint32
axis_music_fix_own_field(const gchar *name)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(own_fields); i++) {
		if (g_strcmp0(name, own_fields[i].name) == 0)
			return AXIS_MUSIC_TAG_BIT(own_fields[i].field);
	}
	return 0;
}

/* Who chose, as it can be stored. */
static const gchar *
user_of(const gchar *user)
{
	return user != NULL && user[0] != '\0' && strlen(user) <= 200 && g_utf8_validate(user, -1, NULL) ? user :
		"an administrator";
}

static gboolean
no_such(
	const gchar  *message,
	GError      **error
){
	g_set_error_literal(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND, message);
	return FALSE;
}

/* Runs @sql ($1: @album, then @more), which changes a row or, when it is so
 * already, none (*@changed), and stores @text in the album's history when it
 * did: one transaction, under the album's lock, which a comparison takes to
 * store what it found. */
static gboolean
choose(
	AxisMusic           *self,
	gint64               album,
	const gchar         *sql,
	const gchar *const  *more,
	guint                n_more,
	const gchar         *text,
	const gchar         *user,
	gboolean            *changed,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) done = NULL;
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, album);
	const gchar *params[8] = { id };
	AxisDbConn *conn;
	gint64 title = 0;
	gboolean ok;
	guint i;

	g_return_val_if_fail(n_more < G_N_ELEMENTS(params), FALSE);

	*changed = FALSE;
	for (i = 0; i < n_more; i++)
		params[i + 1] = more[i];
	conn = axis_db_pool_acquire(self->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT title_id FROM music_album WHERE id = $1::bigint FOR UPDATE", 1, params, &row,
			error);
	if (ok && axis_db_result_get_n_rows(row) == 0)
		ok = no_such("There is no such album in Music.", error);
	ok = ok && axis_db_conn_exec(conn, sql, n_more + 1, params, &done, error);
	if (ok && axis_db_result_get_n_rows(done) > 0) {
		g_autofree gchar *label = NULL;

		(void)axis_db_result_get_int64(row, 0, 0, &title);
		label = axis_music_label_of(conn, title, error);
		ok = label != NULL && axis_music_store_event(conn, album, title, label, "changed", text, user, 0, 0, error);
		*changed = ok;
	}
	ok = ok && axis_db_conn_commit(conn, error);
	if (!ok) {
		*changed = FALSE;
		axis_db_conn_rollback(conn, NULL);
	}
	axis_db_pool_release(self->pool, conn);
	return ok;
}

gboolean
axis_music_fix_keep(
	AxisMusic          *self,
	gint64              album_id,
	AxisMusicFixGroup   group,
	gboolean            keep,
	const gchar        *user,
	gboolean           *changed,
	GError            **error
){
	g_autofree gchar *text = NULL;
	const gchar *more[1];

	g_return_val_if_fail(self != NULL && changed != NULL && (guint)group < AXIS_MUSIC_FIX_N_GROUPS, FALSE);

	more[0] = axis_music_fix_group_name(group);
	text = g_strdup_printf(keep ? "Fix tags keeps this field of the album as it is: %s." :
		"Fix tags no longer keeps this field of the album as it is: %s.", axis_music_fix_group_label(group));
	return choose(self, album_id, keep ? "UPDATE music_album SET tags_keep = array_append(tags_keep, $2::text),"
		" updated_at = now() WHERE id = $1::bigint AND NOT ($2::text = ANY (tags_keep)) RETURNING id" :
		"UPDATE music_album SET tags_keep = array_remove(tags_keep, $2::text), updated_at = now()"
		" WHERE id = $1::bigint AND $2::text = ANY (tags_keep) RETURNING id", more, 1, text, user, changed, error);
}

gboolean
axis_music_fix_skip(
	AxisMusic    *self,
	gint64        album_id,
	gboolean      skip,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
){
	const gchar *more[1];

	g_return_val_if_fail(self != NULL && changed != NULL, FALSE);

	more[0] = user_of(user);
	return choose(self, album_id, skip ? "UPDATE music_album SET tags_skipped = true, tags_skipped_by = $2,"
		" tags_skipped_at = now(), updated_at = now() WHERE id = $1::bigint AND NOT tags_skipped RETURNING id" :
		"UPDATE music_album SET tags_skipped = false, tags_skipped_by = NULL, tags_skipped_at = NULL, updated_at = now()"
		" WHERE id = $1::bigint AND tags_skipped AND $2::text IS NOT NULL RETURNING id", more, 1,
		skip ? "Fix tags skips this album." : "Fix tags no longer skips this album.", user, changed, error);
}

gboolean
axis_music_fix_let(
	AxisMusic    *self,
	gint64        album_id,
	gint64        tag_file_id,
	const gchar  *field,
	gboolean      let,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *file = g_strdup_printf("%" G_GINT64_FORMAT, tag_file_id);
	g_autofree gchar *album = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autofree gchar *song = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[2] = { file, album };
	const gchar *more[5];

	g_return_val_if_fail(self != NULL && changed != NULL, FALSE);

	*changed = FALSE;
	/* (The song, the track and the length are those that the person was shown:
	 * the plan's.  A file that was compared again since has another row, and a
	 * song can be of another album now.  A length that is not known would take
	 * any other of that kind for the same.) */
	if (axis_music_fix_own_field(field) == 0)
		return no_such("There is no such field.", error);
	if (!axis_db_pool_exec(self->pool, "SELECT f.music_file_id, f.track_id, f.length_ms, f.rel_path"
	        " FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id JOIN music_file s"
	        " ON s.id = f.music_file_id AND s.album_id = a.album_id WHERE f.id = $1::bigint AND a.album_id = $2::bigint"
	        " AND f.outlier AND f.length_ms > 0 AND f.track_id IS NOT NULL", 2, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return no_such("This plan changed since you opened the page. Open the album's plan again.", error);
	song = g_path_get_basename(axis_db_result_get_text(row, 0, 3));
	text = g_strdup_printf(let ? "Fix tags may write the %s of a song whose length is not its track's: %s." :
		"Fix tags keeps the %s of a song whose length is not its track's: %s.", axis_music_fix_field_words(field), song);
	more[0] = axis_db_result_get_text(row, 0, 0);
	more[1] = field;
	if (!let)
		return choose(self, album_id, "DELETE FROM music_tag_let l USING music_file f WHERE f.id = l.music_file_id"
			" AND f.album_id = $1::bigint AND l.music_file_id = $2::bigint AND l.field = $3 RETURNING l.field", more, 2,
			text, user, changed, error);
	more[2] = axis_db_result_get_text(row, 0, 1);
	more[3] = axis_db_result_get_text(row, 0, 2);
	more[4] = user_of(user);
	return choose(self, album_id, "INSERT INTO music_tag_let AS l (music_file_id, field, track_id, length_ms, by_user)"
		" SELECT f.id, $3, $4::bigint, $5::integer, $6 FROM music_file f WHERE f.id = $2::bigint"
		" AND f.album_id = $1::bigint ON CONFLICT (music_file_id, field) DO UPDATE SET track_id = EXCLUDED.track_id,"
		" length_ms = EXCLUDED.length_ms, by_user = EXCLUDED.by_user, created_at = now()"
		" WHERE (l.track_id, l.length_ms) <> (EXCLUDED.track_id, EXCLUDED.length_ms) RETURNING field", more, 5, text, user,
		changed, error);
}

gboolean
axis_music_fix_back(
	AxisMusic    *self,
	gint64        album_id,
	gint64        tag_file_id,
	const gchar  *field,
	gboolean      back,
	const gchar  *user,
	gboolean     *changed,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
	g_autofree gchar *file = g_strdup_printf("%" G_GINT64_FORMAT, tag_file_id);
	g_autofree gchar *album = g_strdup_printf("%" G_GINT64_FORMAT, album_id);
	g_autofree gchar *song = NULL;
	g_autofree gchar *text = NULL;
	const gchar *params[2] = { file, album };
	const gchar *more[4];
	guint i;

	g_return_val_if_fail(self != NULL && changed != NULL, FALSE);

	*changed = FALSE;
	if (axis_music_fix_field_words(field) == NULL)
		return no_such("There is no such field.", error);
	/* (The choice is of the file as the run wrote it, which stays when the plan
	 * is made anew.) */
	if (!axis_db_pool_exec(self->pool, "SELECT o.id, f.rel_path FROM music_tag_file f JOIN music_tag_album a"
	        " ON a.id = f.tag_album_id JOIN music_tag_file o ON o.tag_album_id = a.undoes AND o.music_file_id = f.music_file_id"
	        " WHERE f.id = $1::bigint AND a.album_id = $2::bigint", 2, params, &row, error))
		return FALSE;
	params[1] = field;
	if (axis_db_result_get_n_rows(row) > 0 && back && !axis_db_pool_exec(self->pool, "SELECT key, encode(before_bytes, 'hex')"
	        " FROM music_tag_change WHERE tag_file_id = $1::bigint AND field = $2 AND action = 'kept' AND why = 'changed_since'"
	        " ORDER BY id", 2, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0 || (back && axis_db_result_get_n_rows(rows) == 0))
		return no_such("This plan changed since you opened the page. Open the album's plan again.", error);
	song = g_path_get_basename(axis_db_result_get_text(row, 0, 1));
	text = g_strdup_printf(back ? "The undo of Fix tags may put the old value back although it changed since: %s of %s." :
		"The undo of Fix tags keeps a value that changed since: %s of %s.", axis_music_fix_field_words(field), song);
	more[0] = axis_db_result_get_text(row, 0, 0);
	more[1] = field;
	if (!back)
		/* (The row stays with its time: a plan from before it still has the old
		 * value, and its page says that it is from before.) */
		return choose(self, album_id, "UPDATE music_tag_back b SET back = false, created_at = now() FROM music_tag_file f,"
			" music_tag_album a WHERE b.back AND f.id = b.tag_file_id AND a.id = f.tag_album_id AND a.album_id = $1::bigint"
			" AND b.tag_file_id = $2::bigint AND b.field = $3 RETURNING b.field", more, 2, text, user, changed, error);
	/* What the person was shown that the song holds now. */
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autoptr(GBytes) bytes = axis_music_fix_bytes_of(axis_db_result_get_text(rows, i, 1));

		if (bytes != NULL)
			axis_music_fix_seen_add(sum, axis_db_result_get_text(rows, i, 0), bytes);
	}
	more[2] = g_checksum_get_string(sum);
	more[3] = user_of(user);
	return choose(self, album_id, "INSERT INTO music_tag_back AS b (tag_file_id, field, back, seen, by_user) SELECT f.id, $3, true, $4, $5"
		" FROM music_tag_file f JOIN music_tag_album a ON a.id = f.tag_album_id WHERE f.id = $2::bigint"
		" AND a.album_id = $1::bigint ON CONFLICT (tag_file_id, field) DO UPDATE SET back = true,"
		" seen = EXCLUDED.seen, by_user = EXCLUDED.by_user, created_at = now() WHERE NOT b.back OR b.seen <> EXCLUDED.seen"
		" RETURNING field", more, 4, text, user,
		changed, error);
}
