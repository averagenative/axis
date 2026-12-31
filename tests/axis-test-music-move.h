/*
 * axis-test-music-move.h - what the tests of albums' new names share: an
 * album, its plan, and files put and moved beside it
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (Included once by each of these programs: test-music-move.c, the plan;
 * test-music-move-run.c, the moves.  The album is that of axis-test-fix-tags.h,
 * three songs 01.mp3 to 03.mp3 in "Bo Sample/Copperfen Nights (2019)".)
 */

#ifndef AXIS_TEST_MUSIC_MOVE_H
#define AXIS_TEST_MUSIC_MOVE_H

#include "axis-test-fix-tags.h"

#include "modules/music/axis-music-move.h"

/* ── The album and its plan ─────────────────────────────────────── */

static void
name_by(
	Fixture     *fx,
	const gchar *naming
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_NAMING, naming, &error));
	g_assert_no_error(error);
}

static gint64
the_album(Fixture *fx)
{
	return axis_test_library_n(fx->t, "SELECT min(id) FROM music_album");
}

static AxisMusicMoveLook *
look_at_album(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	AxisMusicMoveLook *look;

	g_assert_no_error(error);
	look = axis_music_move_look(fx->music, conn, NULL, the_album(fx), axis_music_naming_get(fx->music), &error);
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	return look;
}

/* Each thing of @look that has another path after, or is made or emptied, a
 * line each; and with @all every thing. */
static gchar *
things_text(
	const AxisMusicMoveLook *look,
	gboolean                 all
){
	GString *out = g_string_new(NULL);
	guint i;

	for (i = 0; i < look->things->len; i++) {
		const AxisMusicMoveThing *thing = g_ptr_array_index(look->things, i);
		g_autofree gchar *before = axis_music_move_path(look->things, (gint)i, FALSE);
		g_autofree gchar *after = axis_music_move_path(look->things, (gint)i, TRUE);

		if (!all && !axis_music_move_thing_moves(thing) && !thing->made && !thing->empties)
			continue;
		g_string_append_printf(out, "%s %s -> %s%s%s%s%s\n", axis_music_move_kind_name(thing->kind),
			thing->made ? "(made)" : before, after, thing->by_temp ? " by temp" : "", thing->empties ? " empties" : "",
			thing->note != NULL ? " " : "", thing->note != NULL ? thing->note : "");
	}
	return g_string_free(out, FALSE);
}

static void
assert_things(
	Fixture     *fx,
	gboolean     all,
	const gchar *expected
){
	g_autoptr(AxisMusicMoveLook) look = look_at_album(fx);
	g_autofree gchar *text = things_text(look, all);

	g_assert_cmpstr(look->reason, ==, NULL);
	g_assert_cmpstr(text, ==, expected);
}

static void
assert_left(
	Fixture     *fx,
	const gchar *reason,
	const gchar *said
){
	g_autoptr(AxisMusicMoveLook) look = look_at_album(fx);

	if (g_strcmp0(look->reason, reason) != 0)
		g_test_message("said: %s", look->said);
	g_assert_cmpstr(look->reason, ==, reason);
	if (said != NULL)
		g_assert_cmpstr(look->said, ==, said);
}

static void
put_file(
	Fixture     *fx,
	const gchar *path,
	const gchar *text
){
	g_autofree gchar *whole = g_build_filename(fx->disk, "music", path, NULL);
	g_autofree gchar *dir = g_path_get_dirname(whole);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(whole, text, -1, NULL));
}

static void
move_file(
	Fixture     *fx,
	const gchar *from,
	const gchar *to
){
	g_autofree gchar *a = g_build_filename(fx->disk, "music", from, NULL);
	g_autofree gchar *b = g_build_filename(fx->disk, "music", to, NULL);
	g_autofree gchar *dir = g_path_get_dirname(b);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_cmpint(g_rename(a, b), ==, 0);
}

static void
scan(Fixture *fx)
{
	g_autoptr(AxisScanResult) result = axis_test_library_scan(fx->t, fx->root_id);

	g_assert_nonnull(result);
}

static void
an_album(Fixture *fx)
{
	put_songs(fx, 12);
	make_album(fx);
}

/* Another album of the artist, the @n-th, of one song, in @folder. */
static void
further_album(
	Fixture     *fx,
	guint        n,
	const gchar *folder,
	const gchar *title
){
	g_autofree gchar *path = g_strconcat(folder, "/01.mp3", NULL);
	g_autofree gchar *statement = NULL;

	put_file(fx, path, "another album's one song");
	scan(fx);
	statement = g_strdup_printf("WITH t AS (INSERT INTO meta_title (kind, provider, provider_id, title, year) VALUES"
		" ('album', 'musicbrainz', '22222222-0000-4000-8000-%012u', '%s', 2019) RETURNING id),"
		" g AS (INSERT INTO meta_music_group (title_id, primary_type, releases_fetched_at, releases_whole)"
		" SELECT id, 'album', now(), true FROM t),"
		" c AS (INSERT INTO meta_music_credit (title_id, artist_id, position) SELECT t.id, a.id, 0 FROM t, meta_music_artist a),"
		" r AS (INSERT INTO meta_music_release (title_id, mbid, title, status, media_count, track_count) SELECT id,"
		" '11111111-0000-4000-8000-%012u', '%s', 'official', 1, 1 FROM t RETURNING id),"
		" m AS (INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 1, 'CD', 1 FROM r),"
		" k AS (INSERT INTO meta_music_track (release_id, medium, position, mbid, title, recording_id) SELECT r.id, 1, 1,"
		" '55555555-0000-4000-8000-%012u', 'Paper Harbour', (SELECT min(id) FROM meta_music_recording) FROM r"
		" RETURNING id, recording_id),"
		" a AS (INSERT INTO music_album (title_id, profile_id) SELECT t.id, (SELECT min(id) FROM music_profile) FROM t"
		" RETURNING id)"
		" INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec, came)"
		" SELECT a.id, f.id, k.id, k.recording_id, 'mp3', 'mp3', 'import' FROM a, k, library_file f WHERE f.rel_path = '%s'",
		n, title, n, title, n + 7, path);
	sql(fx, statement);
}

static void G_GNUC_UNUSED
second_album(
	Fixture     *fx,
	const gchar *folder,
	const gchar *title
){
	further_album(fx, 2, folder, title);
}

static void G_GNUC_UNUSED
third_album(
	Fixture     *fx,
	const gchar *folder,
	const gchar *title
){
	further_album(fx, 3, folder, title);
}

#endif /* AXIS_TEST_MUSIC_MOVE_H */
