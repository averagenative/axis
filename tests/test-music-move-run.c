/*
 * test-music-move-run.c - albums' files and folders moved, put back after an
 * error or a crash, and an undo
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, task 8.12.)  What the disk has is told as a text
 * of a line for each file, with its inode, size, time and a sum of its bytes:
 * a run changes the paths in it and nothing else.
 */

#include "axis-test-music-move.h"

#include "compat/axis-compat.h"
#include "library/axis-library.h"

#define TO "Bo Sample/Bo Sample -2019- Copperfen Nights"

/* ── What the disk and the index have ───────────────────────────── */

static void
walk(
	const gchar *top,
	const gchar *path,
	gboolean     paths,
	GPtrArray   *lines
){
	g_autofree gchar *whole = g_build_filename(top, path, NULL);
	g_autoptr(GDir) dir = g_dir_open(whole, 0, NULL);
	const gchar *name;

	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *below = path[0] != '\0' ? g_strconcat(path, "/", name, NULL) : g_strdup(name);
		g_autofree gchar *file = g_build_filename(top, below, NULL);
		struct stat st;

		g_assert_cmpint(lstat(file, &st), ==, 0);
		if (S_ISDIR(st.st_mode)) {
			if (paths)
				g_ptr_array_add(lines, g_strdup_printf("%s/", below));
			walk(top, below, paths, lines);
		} else {
			g_autofree gchar *data = NULL;
			g_autofree gchar *sum = NULL;
			gsize n = 0;

			g_assert_true(g_file_get_contents(file, &data, &n, NULL));
			sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)data, n);
			g_ptr_array_add(lines, g_strdup_printf("%s%s%" G_GUINT64_FORMAT " %" G_GINT64_FORMAT " %" G_GINT64_FORMAT ".%ld %o"
				" %.16s", paths ? below : "", paths ? " " : "", (guint64)st.st_ino, (gint64)st.st_size, (gint64)st.st_mtim.tv_sec,
				st.st_mtim.tv_nsec, st.st_mode, sum));
		}
	}
}

static gint
by_text(gconstpointer a, gconstpointer b)
{
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

/* Every file of the library folder, and with @paths where it is, and the
 * folders too. */
static gchar *
disk_text(
	Fixture  *fx,
	gboolean  paths
){
	g_autoptr(GPtrArray) lines = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *top = g_build_filename(fx->disk, "music", NULL);

	walk(top, "", paths, lines);
	g_ptr_array_sort(lines, by_text);
	g_ptr_array_add(lines, NULL);
	return g_strjoinv("\n", (gchar **)lines->pdata);
}

static gboolean
there(
	Fixture     *fx,
	const gchar *path
){
	g_autofree gchar *whole = g_build_filename(fx->disk, "music", path, NULL);
	struct stat st;

	return lstat(whole, &st) == 0;
}

/* Every present row of the index is of the file at its path. */
static void
assert_index(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	g_assert_true(axis_db_pool_exec(fx->t->pool, "SELECT rel_path, inode, ctime_sec, ctime_nsec FROM library_file"
		" WHERE state = 'present'", 0, NULL, &rows, &error));
	g_assert_no_error(error);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autofree gchar *path = g_build_filename(fx->disk, "music", axis_db_result_get_text(rows, i, 0), NULL);
		gint64 inode = 0;
		gint64 sec = 0;
		gint64 nsec = 0;
		struct stat st;

		if (lstat(path, &st) != 0)
			g_error("the index has %s, which is not there", path);
		g_assert_true(axis_db_result_get_int64(rows, i, 1, &inode) && axis_db_result_get_int64(rows, i, 2, &sec) &&
			axis_db_result_get_int64(rows, i, 3, &nsec));
		g_assert_cmpint(inode, ==, (gint64)st.st_ino);
		g_assert_cmpint(sec, ==, (gint64)st.st_ctim.tv_sec);
		g_assert_cmpint(nsec, ==, (gint64)st.st_ctim.tv_nsec);
	}
}

/* The rows of the album's songs, which are the same ones through it all. */
static gchar *
rows_text(Fixture *fx)
{
	return axis_test_db_query(fx->t->db, "SELECT string_agg(concat_ws(' ', m.id, m.file_id, m.track_id, m.filed_at, f.id,"
		" f.inode, f.size), ' | ' ORDER BY m.id) FROM music_file m JOIN library_file f ON f.id = m.file_id");
}

/* ── A run ──────────────────────────────────────────────────────── */

static void
renames(
	Fixture     *fx,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_RENAME_ALBUMS, value, &error));
	g_assert_no_error(error);
}

/* A plan of everything, made, and a person's yes to its first page. */
static gint64
say_yes(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveBatch) batch = { 0 };
	AxisDbConn *conn;
	gint64 plan = 0;
	gint64 run = 0;

	g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALL, 0, "alice", &plan, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_move_plan_make(fx->music, NULL, plan, &error));
	g_assert_no_error(error);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_music_move_batch(conn, plan, 0, &batch, &error));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_true(axis_music_move_confirm(fx->music, plan, 0, batch.digest, "alice", &run, &error));
	g_assert_no_error(error);
	return run;
}

static void
run_moves(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_string_truncate(fx->points, 0);
	sql(fx, "UPDATE music_move_album SET try_at = NULL");
	g_assert_true(axis_music_move_run(fx->music, NULL, 0, &error));
	g_assert_no_error(error);
}

static void
run_ends_at(
	Fixture     *fx,
	const gchar *point,
	guint        skip
){
	g_autoptr(GError) error = NULL;

	g_string_truncate(fx->points, 0);
	sql(fx, "UPDATE music_move_album SET try_at = NULL");
	at(fx, point, NULL, NULL, skip, TRUE);
	if (axis_music_move_run(fx->music, NULL, 0, &error))
		g_error("the run did not come to %s: %s", point, fx->points->str);
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED);
}

static void
assert_moves(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_db_query(fx->t->db, "SELECT concat_ws(' ', state, reason) FROM music_move_album"
		" ORDER BY id DESC LIMIT 1");
	g_autofree gchar *said = axis_test_db_query(fx->t->db, "SELECT said FROM music_move_album ORDER BY id DESC LIMIT 1");

	if (g_strcmp0(got, expected) != 0)
		g_error("the album is %s (%s), not %s; the points: %s", got, said, expected, fx->points->str);
}

/* The last run's undo, confirmed. */
static void
say_undo(
	Fixture *fx,
	gint64   run
){
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	gint64 id = 0;

	g_assert_true(axis_music_move_undo_look(fx->music, run, 0, &undo, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(undo.can, ==, 1);
	g_assert_true(axis_music_move_undo_confirm(fx->music, run, 0, undo.digest, "alice", &id, &error));
	g_assert_no_error(error);
}

/* What goes with the album, and its lyrics. */
static void
an_album_with_all(Fixture *fx)
{
	an_album(fx);
	put_file(fx, FOLDER "/cover.jpg", "a cover");
	put_file(fx, FOLDER "/album.cue", "a cue sheet");
	put_file(fx, FOLDER "/Scans/back.jpg", "a scan");
	put_file(fx, FOLDER "/02.lrc", "the words");
	name_by(fx, "artist-year-album");
	renames(fx, "true");
}

/* In the folder "Unsorted", which nothing else is in, with two discs: folders
 * are made and emptied, others renamed. */
static void
an_album_of_discs(Fixture *fx)
{
	an_album(fx);
	sql(fx, "UPDATE meta_music_release SET media_count = 2;"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 2, 'CD', 1"
		" FROM meta_music_release;"
		"UPDATE meta_music_track SET medium = 2, position = 1 WHERE position = 3");
	move_file(fx, FOLDER "/01.mp3", "Unsorted/x/CD1/01.mp3");
	move_file(fx, FOLDER "/02.mp3", "Unsorted/x/CD1/02.mp3");
	move_file(fx, FOLDER "/03.mp3", "Unsorted/x/03.mp3");
	put_file(fx, "Unsorted/x/CD1/rip.log", "a log");
	g_assert_cmpint(g_rmdir(fx->folder), ==, 0);
	{
		g_autofree gchar *artist = g_path_get_dirname(fx->folder);

		g_assert_cmpint(g_rmdir(artist), ==, 0);
	}
	scan(fx);
	sql(fx, "INSERT INTO music_artist (artist_id) SELECT id FROM meta_music_artist;"
		"UPDATE music_disk_unit SET path = 'Unsorted/x'; UPDATE music_album SET folder = 'Unsorted/x'");
	renames(fx, "true");
}

/* ── From the yes to the new names, and back ────────────────────── */

/* Spec (music, "Axis moves an album's files only in a run that a person
 * confirmed"): every byte of every file is the same, in the same file; each
 * song's row is the same row; and an undo brings each back to its name. */
static void
test_there_and_back(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *files = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *unit = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *files_after = NULL;
	g_autofree gchar *rows_after = NULL;
	gint64 run;

	(void)data;
	an_album_with_all(fx);
	sql(fx, "UPDATE music_album SET folder = '" FOLDER "'");
	before = disk_text(fx, TRUE);
	files = disk_text(fx, FALSE);
	rows = rows_text(fx);
	unit = axis_test_db_query(fx->t->db, "SELECT concat_ws(' ', id, stamp, state, title_id) FROM music_disk_unit");
	run = say_yes(fx);
	/* (Nothing moved yet.) */
	{
		g_autofree gchar *now = disk_text(fx, TRUE);

		g_assert_cmpstr(now, ==, before);
	}
	run_moves(fx);
	assert_moves(fx, "moved");
	assert_q(fx, "done", "SELECT state FROM music_move_run");
	files_after = disk_text(fx, FALSE);
	g_assert_cmpstr(files_after, ==, files);
	g_assert_true(there(fx, TO "/01 - Lantern Song.mp3"));
	g_assert_true(there(fx, TO "/02 - Paper Harbour.mp3"));
	g_assert_true(there(fx, TO "/02 - Paper Harbour.lrc"));
	g_assert_true(there(fx, TO "/03 - Quiet Engine.mp3"));
	g_assert_true(there(fx, TO "/cover.jpg"));
	g_assert_true(there(fx, TO "/album.cue"));
	g_assert_true(there(fx, TO "/Scans/back.jpg"));
	g_assert_false(there(fx, FOLDER));
	assert_index(fx);
	rows_after = rows_text(fx);
	g_assert_cmpstr(rows_after, ==, rows);
	assert_q(fx, TO, "SELECT folder FROM music_album");
	/* R7: recognition's answer goes along, and nothing is looked at again. */
	{
		g_autofree gchar *now = axis_test_db_query(fx->t->db, "SELECT concat_ws(' ', id, stamp, state, title_id)"
			" FROM music_disk_unit");

		g_assert_cmpstr(now, ==, unit);
		assert_q(fx, TO " | " TO, "SELECT concat_ws(' | ', path, shown) FROM music_disk_unit");
	}
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE kind = 'renamed' AND by_user = 'alice'");
	/* A scan finds nothing new, and nothing gone. */
	scan(fx);
	assert_index(fx);
	{
		g_autofree gchar *now = rows_text(fx);

		g_assert_cmpstr(now, ==, rows);
	}
	assert_q(fx, "0", "SELECT count(*) FROM library_file WHERE state <> 'present'");

	/* Back, while "Rename albums" is off again. */
	renames(fx, "false");
	say_undo(fx, run);
	run_moves(fx);
	assert_moves(fx, "moved");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	assert_index(fx);
	{
		g_autofree gchar *now = rows_text(fx);

		g_assert_cmpstr(now, ==, rows);
	}
	assert_q(fx, FOLDER, "SELECT folder FROM music_album");
	assert_q(fx, FOLDER, "SELECT path FROM music_disk_unit");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE kind = 'rename_undone'");
	/* (It is undone: there is nothing to undo.) */
	{
		g_autoptr(GError) error = NULL;
		g_auto(AxisMusicMoveUndo) undo = { 0 };

		g_assert_true(axis_music_move_undo_look(fx->music, run, 0, &undo, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(undo.can, ==, 0);
	}
}

/* Folders made and emptied: the ones made go again at an undo, the one emptied
 * goes and is made again. */
static void
test_folders(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *files = NULL;
	g_autofree gchar *files_after = NULL;
	g_autofree gchar *after = NULL;
	gint64 run;

	(void)data;
	an_album_of_discs(fx);
	before = disk_text(fx, TRUE);
	files = disk_text(fx, FALSE);
	run = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	files_after = disk_text(fx, FALSE);
	g_assert_cmpstr(files_after, ==, files);
	g_assert_true(there(fx, FOLDER "/Disc 1/01 - Lantern Song.mp3"));
	g_assert_true(there(fx, FOLDER "/Disc 1/rip.log"));
	g_assert_true(there(fx, FOLDER "/Disc 2/01 - Quiet Engine.mp3"));
	g_assert_false(there(fx, "Unsorted"));
	assert_index(fx);
	assert_q(fx, "Bo Sample", "SELECT folder FROM music_artist_folder");
	say_undo(fx, run);
	run_moves(fx);
	assert_moves(fx, "moved");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	assert_index(fx);
	assert_q(fx, "0", "SELECT count(*) FROM music_artist_folder");
}

/* Axis ends at every point of a run in turn, and goes on at the next start; and
 * the same of its undo; and of a run that is switched off meanwhile, which
 * takes every name back, and again while it does that.  No file is ever anywhere
 * but at one of its names. */
static void
test_crash_everywhere(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *files = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *moved = NULL;
	guint skip;
	guint phase;

	if (data == NULL)
		an_album_with_all(fx);
	else
		an_album_of_discs(fx);
	before = disk_text(fx, TRUE);
	files = disk_text(fx, FALSE);
	rows = rows_text(fx);
	for (phase = 0; phase < 4; phase++) {
		static const gchar *const points[] = { "checked", "begun", "going", "moved", "noted", "made", "removed",
			"before-record", "recorded", "told" };
		guint crashes = 0;
		guint p;

		for (p = 0; p < G_N_ELEMENTS(points); p++) {
			for (skip = 0; ; skip++) {
				g_autoptr(GError) error = NULL;
				g_autofree gchar *now = NULL;
				g_autofree gchar *bytes = NULL;
				g_autofree gchar *same = NULL;
				gboolean ended;
				gint64 run;

				renames(fx, "true");
				run = say_yes(fx);
				if (phase == 1) {
					run_moves(fx);
					assert_moves(fx, "moved");
					say_undo(fx, run);
				}
				if (phase == 3) {
					run_ends_at(fx, "before-record", 0);
					renames(fx, "false");
				}
				g_string_truncate(fx->points, 0);
				at(fx, points[p], NULL, NULL, skip, TRUE);
				ended = !axis_music_move_run(fx->music, NULL, 0, &error);
				if (ended)
					g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_FAILED);
				else
					memset(fx->events, 0, sizeof(fx->events));
				crashes += ended ? 1 : 0;
				bytes = disk_text(fx, FALSE);
				g_assert_cmpstr(bytes, ==, files);
				if (phase == 2)
					renames(fx, "false");
				/* (The next start: what the job left is found by the schedule.) */
				run_moves(fx);
				assert_q(fx, "0", "SELECT count(*) FROM music_move_run WHERE state = 'active'");
				assert_q(fx, "0", "SELECT count(*) FROM music_move_file WHERE at_name IN ('temp', 'lost') OR going IS NOT NULL");
				assert_index(fx);
				same = rows_text(fx);
				g_assert_cmpstr(same, ==, rows);
				now = disk_text(fx, TRUE);
				if (phase == 0 || (phase == 2 && strcmp(now, before) != 0)) {
					if (phase == 0 || !ended || strcmp(points[p], "recorded") == 0 || strcmp(points[p], "told") == 0 ||
					    strcmp(points[p], "removed") == 0)
						assert_moves(fx, "moved");
					else
						g_error("%s %u: not put back: %s", points[p], skip, now);
					if (moved == NULL)
						moved = g_strdup(now);
					g_assert_cmpstr(now, ==, moved);
					if (g_test_verbose())
						g_test_message("%s %u", points[p], skip);
					say_undo(fx, run);
					run_moves(fx);
					g_free(now);
					now = disk_text(fx, TRUE);
				}
				if (strcmp(now, before) != 0)
					g_error("phase %u, %s %u: %s\nis not\n%s", phase, points[p], skip, now, before);
				if (!ended)
					break;
			}
		}
		g_test_message("phase %u: ended %u times", phase, crashes);
		g_assert_cmpuint(crashes, >, 20);
	}
}

/* ── Errors ─────────────────────────────────────────────────────── */

static void
take_a_name(Fixture *fx)
{
	put_file(fx, FOLDER "/03 - Quiet Engine.mp3", "a file that another program made");
}

static void
take_an_old_name(Fixture *fx)
{
	put_file(fx, FOLDER "/01.mp3", "a file that another program made");
}

/* A name that something has by now stops that album, and each file goes back;
 * nothing is replaced. */
static void
test_error_puts_back(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *files = NULL;
	g_autofree gchar *now = NULL;
	guint i;

	(void)data;
	an_album_with_all(fx);
	files = disk_text(fx, FALSE);
	(void)say_yes(fx);
	at(fx, "begun", NULL, take_a_name, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "put_back name_taken");
	assert_q(fx, "done", "SELECT state FROM music_move_run");
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *song = g_strdup_printf(FOLDER "/0%u.mp3", i);

		g_assert_true(there(fx, song));
	}
	{
		g_autofree gchar *path = g_build_filename(fx->folder, "03 - Quiet Engine.mp3", NULL);
		g_autofree gchar *text = NULL;

		g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
		g_assert_cmpstr(text, ==, "a file that another program made");
		g_assert_cmpint(g_unlink(path), ==, 0);
	}
	now = disk_text(fx, FALSE);
	g_assert_cmpstr(now, ==, files);
	assert_index(fx);
	assert_q(fx, "0", "SELECT count(*) FROM music_event WHERE kind = 'renamed'");
	/* No undo is offered of what was not moved. */
	assert_q(fx, "0", "SELECT count(*) FROM music_move_album WHERE state = 'moved'");
}

/* On the way back an old name has something too: the file gets its new name, or
 * stays at the temporary one until one of them is free, and the page can say
 * where. */
static void
test_put_back_name_taken(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *rows = NULL;
	g_autofree gchar *now = NULL;

	an_album_with_all(fx);
	rows = rows_text(fx);
	(void)say_yes(fx);
	at(fx, "begun", NULL, take_a_name, 0, FALSE);
	if (data == NULL)
		at(fx, "going-back", NULL, take_an_old_name, 0, FALSE);
	if (data != NULL) {
		/* (Its new name is taken as well, so that song 1 has none.) */
		run_ends_at(fx, "going-back", 0);
		put_file(fx, FOLDER "/01.mp3", "a file that another program made");
		{
			g_autofree gchar *path = g_build_filename(fx->folder, "01 - Lantern Song.mp3", NULL);
			g_autofree gchar *temp = axis_test_db_query(fx->t->db, "SELECT temp_name FROM music_move_file WHERE kind = 'song'"
				" AND place = (SELECT min(place) FROM music_move_file WHERE kind = 'song')");
			g_autofree gchar *whole = g_build_filename(fx->folder, temp, NULL);

			/* (As a crash before the move was on the disk leaves it.) */
			g_assert_cmpint(g_rename(path, whole), ==, 0);
			put_file(fx, FOLDER "/01 - Lantern Song.mp3", "another");
		}
		run_moves(fx);
		assert_moves(fx, "part_moved name_taken");
		assert_q(fx, "temp", "SELECT at_name FROM music_move_file WHERE name_from = '01.mp3'");
		/* The person makes room, and "Rename albums" is off: it goes back. */
		renames(fx, "false");
		{
			g_autofree gchar *path = g_build_filename(fx->folder, "01.mp3", NULL);

			g_assert_cmpint(g_unlink(path), ==, 0);
		}
		run_moves(fx);
		assert_moves(fx, "put_back name_taken");
		g_assert_true(there(fx, FOLDER "/01.mp3"));
		assert_index(fx);
		return;
	}
	run_moves(fx);
	assert_moves(fx, "part_moved name_taken");
	assert_q(fx, "to from from", "SELECT string_agg(at_name, ' ' ORDER BY place) FROM music_move_file WHERE kind = 'song'");
	assert_q(fx, FOLDER "/01 - Lantern Song.mp3", "SELECT rel_path FROM library_file f JOIN music_move_file m"
		" ON m.library_file_id = f.id WHERE m.name_from = '01.mp3'");
	now = rows_text(fx);
	g_assert_cmpstr(now, ==, rows);
}

/* Two songs that have each other's names: each comes to its own, and back. */
static void
test_swapped_numbers(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	struct stat first;
	gint64 run;

	(void)data;
	an_album(fx);
	{
		g_autofree gchar *path = song_path(fx, 1);

		g_assert_cmpint(lstat(path, &first), ==, 0);
	}
	move_file(fx, FOLDER "/01.mp3", FOLDER "/02 - Paper Harbour.mp3");
	move_file(fx, FOLDER "/02.mp3", FOLDER "/01 - Lantern Song.mp3");
	move_file(fx, FOLDER "/03.mp3", FOLDER "/03 - quiet engine.mp3");
	scan(fx);
	renames(fx, "true");
	before = disk_text(fx, TRUE);
	run = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	assert_index(fx);
	{
		g_autofree gchar *one = g_build_filename(fx->folder, "01 - Lantern Song.mp3", NULL);
		struct stat st;

		g_assert_cmpint(lstat(one, &st), ==, 0);
		g_assert_true(st.st_ino == first.st_ino);
	}
	/* (A name that differs in its letters' case alone.) */
	g_assert_true(there(fx, FOLDER "/03 - Quiet Engine.mp3"));
	g_assert_false(there(fx, FOLDER "/03 - quiet engine.mp3"));
	say_undo(fx, run);
	run_moves(fx);
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	assert_index(fx);
}

/* A disk that has no rename that replaces nothing: nothing is moved. */
static void
test_no_noreplace(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	(void)data;
	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	(void)say_yes(fx);
	axis_volume_write_test_move_no_noreplace(TRUE);
	run_moves(fx);
	axis_volume_write_test_move_no_noreplace(FALSE);
	assert_moves(fx, "put_back no_noreplace");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
}

/* A song changed or a file added between the yes and the album's turn. */
static void
test_changed_since(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *after = NULL;
	g_autofree gchar *before = NULL;

	an_album_with_all(fx);
	(void)say_yes(fx);
	if (data == NULL)
		put_file(fx, FOLDER "/booklet.pdf", "a booklet");
	else
		sql(fx, "UPDATE meta_music_track SET title = 'Lantern Songs' WHERE position = 1");
	before = disk_text(fx, TRUE);
	run_moves(fx);
	assert_moves(fx, "not_moved changed_since_plan");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
}

/* ── What a crash and a disk leave ──────────────────────────────── */

/* The power failed: the database has a move that the disk does not.  The
 * inode, not the row, says where the file is. */
static void
test_ahead_move_lost(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *temp = NULL;
	g_autofree gchar *files = NULL;
	g_autofree gchar *now = NULL;

	(void)data;
	an_album_with_all(fx);
	files = disk_text(fx, FALSE);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	assert_q(fx, "2", "SELECT count(*) FROM music_move_file WHERE at_name = 'temp'");
	temp = axis_test_db_query(fx->t->db, "SELECT '" FOLDER "/' || temp_name FROM music_move_file WHERE name_from = '02.mp3'");
	move_file(fx, temp, FOLDER "/02.mp3");
	run_moves(fx);
	assert_moves(fx, "moved");
	now = disk_text(fx, FALSE);
	g_assert_cmpstr(now, ==, files);
	assert_index(fx);
}

/* A file is at none of its names: nothing goes on, the others go back, and its
 * path is told.  A new file with the inode of one that is gone is not it. */
static void
test_file_lost(Fixture *fx, gconstpointer data)
{
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 0);
	if (data == NULL) {
		move_file(fx, FOLDER "/03.mp3", "Elsewhere/03.mp3");
	} else {
		g_autofree gchar *path = song_path(fx, 3);
		const struct timespec old[2] = { { 1500000000, 0 }, { 1500000000, 123456789 } };

		g_assert_cmpint(utimensat(AT_FDCWD, path, old, 0), ==, 0);
	}
	run_moves(fx);
	if (data != NULL) {
		/* (The song itself, written into, looks the same: it is where it was, so
		 * that nothing is lost, and the album goes back.) */
		assert_moves(fx, "put_back file_changed");
		assert_q(fx, FOLDER "/03.mp3", "SELECT said FROM music_move_album");
		g_assert_true(there(fx, FOLDER "/01.mp3"));
		g_assert_true(there(fx, FOLDER "/03.mp3"));
		return;
	}
	assert_moves(fx, "part_moved file_lost");
	assert_q(fx, FOLDER "/03.mp3", "SELECT said FROM music_move_album");
	assert_q(fx, "from from lost", "SELECT string_agg(at_name, ' ' ORDER BY place) FROM music_move_file WHERE kind = 'song'");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
	g_assert_true(there(fx, FOLDER "/02.mp3"));
	g_assert_true(there(fx, "Elsewhere/03.mp3"));
	/* It is over: nothing is tried again. */
	run_moves(fx);
	g_assert_cmpstr(fx->points->str, ==, "");
}

/* The whole folder is gone from both its names: nothing is moved, and no path
 * of the index is made up. */
static void
test_folder_lost(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 0);
	move_file(fx, FOLDER, "Elsewhere/x");
	run_moves(fx);
	assert_moves(fx, "part_moved folder_lost");
	assert_q(fx, "3", "SELECT count(*) FROM library_file WHERE rel_path ~ '^" ARTIST_FOLDER "/Copperfen Nights .2019./0[123]"
		"[.]mp3$'");
}

/* The database refuses the record three times: the names go back. */
static void
test_not_recorded(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	guint i;

	(void)data;
	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	(void)say_yes(fx);
	for (i = 0; i < 3; i++)
		run_ends_at(fx, "before-record", 0);
	run_moves(fx);
	assert_moves(fx, "put_back not_recorded");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
}

/* The disk does not say that the names are on it: no record is made of them. */
static void
test_flush(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	fx->flush_error = EIO;
	run_moves(fx);
	assert_moves(fx, "moving");
	assert_q(fx, "3", "SELECT count(*) FROM library_file WHERE rel_path LIKE '" FOLDER "/%.mp3'");
	run_moves(fx);
	assert_moves(fx, "moved");
	assert_index(fx);
}

/* A scan between a crash and the record finds the files at their new names: the
 * songs' own rows stay. */
static void
test_scanned_between(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *rows = NULL;
	g_autofree gchar *now = NULL;

	(void)data;
	an_album_with_all(fx);
	rows = rows_text(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "before-record", 0);
	sql(fx, "INSERT INTO library_file (root_id, volume_id, rel_path, size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, kind, pinned, pinned_links, pinned_downloads, first_seen_generation, last_seen_generation, changed_generation, state) SELECT"
		" root_id, volume_id, '" TO "/01 - Lantern Song.mp3', size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, kind, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation, 'present'"
		" FROM library_file WHERE rel_path = '" FOLDER "/01.mp3'");
	run_moves(fx);
	assert_moves(fx, "moved");
	now = rows_text(fx);
	g_assert_cmpstr(now, ==, rows);
	assert_q(fx, "1", "SELECT count(*) FROM library_file WHERE rel_path LIKE '%01 - Lantern Song.mp3'");
	assert_index(fx);
}

/* ── What a run may not do ──────────────────────────────────────── */

static void
switch_off(Fixture *fx)
{
	renames(fx, "false");
}

static void
stop_it(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gboolean stopped = FALSE;

	g_assert_true(axis_music_move_stop(fx->music, 0, "bob", &stopped, &error));
	g_assert_no_error(error);
	g_assert_true(stopped);
}

/* Without the setting, a yes, or while storage is read-only, nothing moves; and
 * a yes is to the names that its page showed. */
static void
test_may_not(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveBatch) batch = { 0 };
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	AxisDbConn *conn;
	gint64 plan = 0;
	gint64 run = 0;

	(void)data;
	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALL, 0, "alice", &plan, &error));
	g_assert_true(axis_music_move_plan_make(fx->music, NULL, plan, &error));
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_true(axis_music_move_batch(conn, plan, 0, &batch, &error));
	axis_db_pool_release(fx->t->pool, conn);
	/* A plan that nobody confirmed. */
	run_moves(fx);
	assert_q(fx, "planned", "SELECT state FROM music_move_album");
	renames(fx, "false");
	g_assert_false(axis_music_move_confirm(fx->music, plan, 0, batch.digest, "alice", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	renames(fx, "true");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_false(axis_music_move_confirm(fx->music, plan, 0, batch.digest, "alice", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_false(axis_music_move_confirm(fx->music, plan, 0, "another", "alice", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	assert_q(fx, "0", "SELECT count(*) FROM music_move_run");
	g_assert_true(axis_music_move_confirm(fx->music, plan, 0, batch.digest, "alice", &run, &error));
	g_assert_no_error(error);
	g_assert_false(axis_music_move_confirm(fx->music, plan, 0, batch.digest, "alice", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT);
	/* Switched off, or stopped, or read-only, after the yes. */
	at(fx, "checked", NULL, switch_off, 0, FALSE);
	run_moves(fx);
	assert_q(fx, "stopped planned", "SELECT concat_ws(' ', (SELECT state FROM music_move_run), (SELECT state FROM"
		" music_move_album))");
	renames(fx, "true");
	(void)say_yes(fx);
	at(fx, "checked", NULL, stop_it, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "planned");
	assert_q(fx, "0", "SELECT count(*) FROM music_move_run WHERE state = 'active'");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
}

/* A stop after the first move: the album in hand is finished, and no other. */
static void
test_stop(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	at(fx, "noted", NULL, stop_it, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "moved");
	assert_q(fx, "stopped", "SELECT state FROM music_move_run");
}

/* Its files are in another action's hands: a scan of the folder, an import, and
 * a run of Fix tags; and an album that is being renamed is in this one's. */
static void
test_waits(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	AxisDbConn *conn;
	gboolean writes = FALSE;

	(void)data;
	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	(void)say_yes(fx);
	sql(fx, "INSERT INTO music_tag_plan (scope, label, made_by) VALUES ('all', 'x', 'alice')");
	sql(fx, "INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at) SELECT p.id, a.id, 0, 'planned', now()"
		" FROM music_tag_plan p, music_album a");
	sql(fx, "INSERT INTO music_tag_run (plan_id, field_groups, room_share, confirmed_by) SELECT id, '{title}', 50, 'alice' FROM music_tag_plan");
	sql(fx, "UPDATE music_tag_album SET run_id = (SELECT id FROM music_tag_run), state = 'writing'");
	run_moves(fx);
	assert_moves(fx, "planned");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	assert_q(fx, "active", "SELECT state FROM music_move_run");
	sql(fx, "UPDATE music_tag_album SET state = 'planned', run_id = NULL");
	run_ends_at(fx, "noted", 0);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_true(axis_music_fix_album_written(conn, the_album(fx), &writes, &error));
	g_assert_no_error(error);
	g_assert_true(writes);
	run_moves(fx);
	g_assert_true(axis_music_fix_album_written(conn, the_album(fx), &writes, &error));
	g_assert_false(writes);
	axis_db_pool_release(fx->t->pool, conn);
	assert_moves(fx, "moved");
}

/* An undo after the person moved one song by hand: that one stays, the others
 * go back, and the page's list has it. */
static void
test_undo_part(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	const AxisMusicMoveUndoAlbum *album;
	gint64 run;

	(void)data;
	an_album_with_all(fx);
	run = say_yes(fx);
	run_moves(fx);
	move_file(fx, TO "/03 - Quiet Engine.mp3", "Bo Sample/mine.mp3");
	scan(fx);
	g_assert_true(axis_music_move_undo_look(fx->music, run, 0, &undo, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(undo.can, ==, 1);
	album = g_ptr_array_index(undo.albums, 0);
	g_assert_cmpuint(album->left->len, ==, 1);
	say_undo(fx, run);
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_true(there(fx, "Bo Sample/mine.mp3"));
	g_assert_true(there(fx, FOLDER "/01.mp3"));
	g_assert_true(there(fx, FOLDER "/02.mp3"));
	assert_index(fx);
}

/* The scan of the disk goes first, and an import of the album does too: it
 * waits, with nothing touched, and is taken up after. */
static void
test_scan_lock(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *volume = NULL;
	const gchar *params[1];
	AxisDbConn *conn;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	volume = axis_test_library_q(fx->t, "SELECT id FROM volume");
	params[0] = volume;
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_true(axis_db_conn_exec(conn, "SELECT pg_advisory_lock(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1, params, NULL,
		&error));
	axis_db_conn_note_session_lock(conn);
	run_moves(fx);
	assert_moves(fx, "planned");
	g_assert_cmpstr(fx->points->str, ==, "");
	assert_q(fx, "active", "SELECT state FROM music_move_run");
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE dedupe_key = 'music.move_run:1' AND state = 'queued'"
		" AND run_at > now() + interval '5 minutes'");
	g_assert_true(axis_db_conn_unlock(conn, "SELECT pg_advisory_unlock(" AXIS_LIBRARY_VOLUME_LOCK_KEY ")", 1, params,
		&error));
	axis_db_pool_release(fx->t->pool, conn);
	run_moves(fx);
	assert_moves(fx, "moved");
}

/* The disk goes away between two moves: the album waits as it is, and goes on
 * once the disk is there; and one that does not come back after a stop is let
 * go of, and put back when it is. */
static gchar *
away_path(Fixture *fx)
{
	return g_strconcat(fx->disk, "-away", NULL);
}

static void
take_disk(Fixture *fx)
{
	g_autofree gchar *away = away_path(fx);

	g_assert_cmpint(g_rename(fx->disk, away), ==, 0);
	g_assert_cmpint(g_mkdir(fx->disk, 0755), ==, 0);
}

static void
give_disk(Fixture *fx)
{
	g_autofree gchar *away = away_path(fx);

	g_assert_cmpint(g_rmdir(fx->disk), ==, 0);
	g_assert_cmpint(g_rename(away, fx->disk), ==, 0);
}

static void
test_disk_away(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	guint i;

	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	take_disk(fx);
	run_moves(fx);
	assert_moves(fx, "moving");
	if (data == NULL) {
		give_disk(fx);
		run_moves(fx);
		assert_moves(fx, "moved");
		assert_index(fx);
		return;
	}
	stop_it(fx);
	for (i = 0; i < 3; i++)
		run_moves(fx);
	assert_moves(fx, "part_moved not_reached");
	assert_q(fx, "stopped", "SELECT state FROM music_move_run");
	give_disk(fx);
	run_moves(fx);
	assert_moves(fx, "put_back stopped");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	assert_index(fx);
}

/* The media servers are told of the new folder and of the one that it left,
 * once each, however many files got a name. */
static void
test_servers_told(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	an_album_of_discs(fx);
	put_file(fx, "Unsorted/notes.txt", "a person's notes");
	g_assert_true(axis_settings_set(fx->settings, AXIS_COMPAT_SETTING_ADDRESS, "http://plex.example:32400", &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_set(fx->settings, AXIS_COMPAT_SETTING_TOKEN, "made-up", &error));
	g_assert_no_error(error);
	(void)say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	assert_q(fx, FOLDER " created 1 | Unsorted modified 1", "SELECT string_agg(split_part(folder, '/music/', 2) || ' ' ||"
		" change || ' ' || events, ' | ' ORDER BY folder) FROM compat_notify");
}

/* The check of the database tells a rename in hand from a temporary name that
 * nothing knows, and says of that one where the index has it. */
static guint
check_finds(
	Fixture     *fx,
	const gchar *part
){
	g_autoptr(AxisDatabaseCheckReport) report = axis_database_check_run(fx->t->pool, NULL);
	const GPtrArray *listed = report->listed[AXIS_DATABASE_CHECK_PARTIAL_FILE_UNRECORDED];
	guint i;

	g_assert_null(report->not_run);
	for (i = 0; i < listed->len; i++) {
		if (strstr(g_ptr_array_index(listed, i), part) == NULL)
			g_error("the check says: %s", (const gchar *)g_ptr_array_index(listed, i));
	}
	return listed->len;
}

static void
test_check(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 0);
	g_assert_cmpuint(check_finds(fx, ""), ==, 0);
	/* (The index has the song no more, and the album is taken for one that is
	 * over: the rename's own row says which file it is.) */
	sql(fx, "UPDATE library_file SET inode = inode + 5000000; UPDATE music_move_album SET state = 'put_back',"
		" reason = 'name_taken', ended_at = now()");
	g_assert_cmpuint(check_finds(fx, "Do not remove it. Axis knows it as " FOLDER "/01.mp3, so give it that name back"),
		==, 1);
	sql(fx, "UPDATE library_file SET inode = inode - 5000000");
	/* (A database that was put back from before the rename.) */
	sql(fx, "DELETE FROM music_move_plan");
	g_assert_cmpuint(check_finds(fx, "Do not remove it. Axis knows it as " FOLDER "/01.mp3, so give it that name back"),
		==, 1);
}

/* ── Between the yes and the move ───────────────────────────────── */

static void
storage_read_only(
	Fixture     *fx,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, value, &error));
	g_assert_no_error(error);
}

static void
now_read_only(Fixture *fx)
{
	storage_read_only(fx, "true");
}

/* Read-only storage switched on after the last check: nothing is begun; and
 * nothing of an undo either. */
static void
test_read_only_since(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	gint64 run;
	gint64 id = 0;

	(void)data;
	an_album_with_all(fx);
	run = say_yes(fx);
	at(fx, "checked", NULL, now_read_only, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "planned");
	g_assert_null(strstr(fx->points->str, "begun"));
	assert_q(fx, "active", "SELECT state FROM music_move_run");
	storage_read_only(fx, "false");
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_true(axis_music_move_undo_look(fx->music, run, 0, &undo, &error));
	storage_read_only(fx, "true");
	g_assert_false(axis_music_move_undo_confirm(fx->music, run, 0, undo.digest, "alice", &id, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	storage_read_only(fx, "false");
	/* (Nor by a digest of something else.) */
	g_assert_false(axis_music_move_undo_confirm(fx->music, run, 0, "another", "alice", &id, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	assert_q(fx, "1", "SELECT count(*) FROM music_move_run");
}

/* A name that is taken between the plan and the album's turn is found by the
 * look before the first move. */
static void
test_taken_since(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	put_file(fx, TO "/x.txt", "another folder");
	run_moves(fx);
	assert_moves(fx, "not_moved folder_taken");
	g_assert_cmpstr(fx->points->str, ==, "claimed ");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
}

/* The same of an undo, which does not ask for the setting. */
static void
test_undo_read_only_since(Fixture *fx, gconstpointer data)
{
	gint64 run;

	(void)data;
	an_album_with_all(fx);
	run = say_yes(fx);
	run_moves(fx);
	say_undo(fx, run);
	at(fx, "checked", NULL, now_read_only, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "planned");
	g_assert_null(strstr(fx->points->str, "begun"));
	storage_read_only(fx, "false");
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
}

/* The old name is free, and one that differs from it in its letters' case alone
 * is there: the file does not go beside it. */
static void
take_a_like_name(Fixture *fx)
{
	put_file(fx, FOLDER "/01.MP3", "a file that another program made");
}

static void
test_put_back_lookalike(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	at(fx, "begun", NULL, take_a_name, 0, FALSE);
	at(fx, "going-back", NULL, take_a_like_name, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "part_moved name_taken");
	g_assert_false(there(fx, FOLDER "/01.mp3"));
	g_assert_true(there(fx, FOLDER "/01.MP3"));
	g_assert_true(there(fx, FOLDER "/01 - Lantern Song.mp3"));
}

/* The disk goes away just as the names go back: no file is taken for lost. */
static void
test_disk_away_going_back(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	at(fx, "begun", NULL, take_a_name, 0, FALSE);
	at(fx, "going-back", NULL, take_disk, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "putting_back name_taken");
	give_disk(fx);
	run_moves(fx);
	assert_moves(fx, "put_back name_taken");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
	assert_index(fx);
}

/* An import of the album goes first, whether it runs already or begins just
 * before the first move. */
static void
import_runs(Fixture *fx)
{
	sql(fx, "INSERT INTO import (module, owner_id, title_label, source_path, state) SELECT 'music', id, 'Copperfen Nights',"
		" 'downloads/x', 'running' FROM music_album");
}

static void
test_import(Fixture *fx, gconstpointer data)
{
	an_album_with_all(fx);
	(void)say_yes(fx);
	if (data == NULL)
		import_runs(fx);
	else
		at(fx, "checked", NULL, import_runs, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "planned");
	g_assert_null(strstr(fx->points->str, "begun"));
	sql(fx, "DELETE FROM import");
	run_moves(fx);
	assert_moves(fx, "moved");
}

static void
make_disc(Fixture *fx)
{
	put_file(fx, FOLDER "/Disc 1/theirs.txt", "a file of another program's");
}

/* A disc's folder that another program makes in the meantime is not used: the
 * album goes back, and that folder stays. */
static void
test_disc_folder(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album(fx);
	sql(fx, "UPDATE meta_music_release SET media_count = 2;"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 2, 'CD', 1"
		" FROM meta_music_release;"
		"UPDATE meta_music_track SET medium = 2, position = 1 WHERE position = 3");
	renames(fx, "true");
	(void)say_yes(fx);
	at(fx, "begun", NULL, make_disc, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "put_back name_taken");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
	g_assert_true(there(fx, FOLDER "/03.mp3"));
	g_assert_true(there(fx, FOLDER "/Disc 1/theirs.txt"));
	assert_index(fx);
}

/* Another folder at the album's path after a crash: nothing in it is touched,
 * whatever its files' names are. */
static void
test_folder_swapped(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 0);
	move_file(fx, FOLDER, "Elsewhere/x");
	put_file(fx, FOLDER "/02.mp3", "another's");
	run_moves(fx);
	assert_moves(fx, "part_moved folder_lost");
	g_assert_true(there(fx, FOLDER "/02.mp3"));
	g_assert_true(there(fx, "Elsewhere/x/02.mp3"));
}

/* Renamed twice: the first run goes back only after the second. */
static void
test_undo_after_another(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 first;
	gint64 second;

	(void)data;
	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	first = say_yes(fx);
	run_moves(fx);
	name_by(fx, "album");
	second = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_true(there(fx, "Bo Sample/Copperfen Nights/01 - Lantern Song.mp3"));
	g_assert_true(axis_music_move_undo_look(fx->music, first, 0, &undo, &error));
	g_assert_cmpuint(undo.can, ==, 0);
	g_assert_cmpstr(((const AxisMusicMoveUndoAlbum *)g_ptr_array_index(undo.albums, 0))->code, ==, "renamed_since");
	say_undo(fx, second);
	run_moves(fx);
	say_undo(fx, first);
	run_moves(fx);
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	assert_index(fx);
}

/* ── With Fix tags ──────────────────────────────────────────────── */

static void
servers(Fixture *fx)
{
	static const gchar *const values[][2] = { { AXIS_COMPAT_NAVIDROME_ADDRESS, "http://navidrome.example:4533" },
		{ AXIS_COMPAT_NAVIDROME_USER, "alice" }, { AXIS_COMPAT_NAVIDROME_TOKEN, "made-up" } };
	g_autoptr(GError) error = NULL;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(values); i++) {
		g_assert_true(axis_settings_set(fx->settings, values[i][0], values[i][1], &error));
		g_assert_no_error(error);
	}
}

static void
run_tags(Fixture *fx)
{
	sql(fx, "UPDATE music_tag_album SET run_try_at = NULL");
	run_once(fx);
}

static void
assert_tags(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_db_query(fx->t->db, "SELECT concat_ws(' ', state, reason) FROM music_tag_album ORDER BY id DESC LIMIT 1");
	g_autofree gchar *said = axis_test_db_query(fx->t->db, "SELECT said FROM music_tag_album ORDER BY id DESC LIMIT 1");

	if (g_strcmp0(got, expected) != 0)
		g_error("the album's tags are %s (%s), not %s; the points: %s", got, said, expected, fx->points->str);
}

static void
undo_tags(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicFixUndo) undo = { 0 };
	const gint64 run = axis_test_library_n(fx->t, "SELECT max(id) FROM music_tag_run");
	gint64 id = 0;

	g_assert_true(axis_music_fix_undo_look(fx->music, run, fx->row, FALSE, &undo, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_undo_confirm(fx->music, run, fx->row, FALSE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
}

static gchar *
told(Fixture *fx)
{
	return axis_test_db_query(fx->t->db, "SELECT string_agg(split_part(folder, '/music/', 2) || ' ' || change || ' ' || events"
		" || ' ' || state, ' | ' ORDER BY id) FROM compat_notify WHERE server_kind = 'navidrome'");
}

/* The tags, or their undo, that a person said yes to go first.  The files are
 * others then, so that the plan is of no use any more, and says so. */
static void
test_waits_for_tags(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	an_album_with_all(fx);
	plan(fx);
	confirm(fx, NULL);
	if (data != NULL) {
		run_tags(fx);
		assert_tags(fx, "written");
		undo_tags(fx);
	}
	before = disk_text(fx, TRUE);
	(void)say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "planned");
	g_assert_null(strstr(fx->points->str, "begun"));
	assert_q(fx, "A run of Fix tags has this album to do first.", "SELECT waits_for FROM music_move_album");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	run_tags(fx);
	assert_tags(fx, data != NULL ? "undone" : "written");
	run_moves(fx);
	assert_moves(fx, "not_moved changed_since_plan");
	(void)say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	assert_index(fx);
}

/* Navidrome is told of the folder once after the tags; the rename waits until
 * that was sent and is quiet; and it is told of the new folder and the artist's
 * once after it. */
static void
test_rescan_order(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *tags = NULL;
	g_autofree gchar *names = NULL;

	(void)data;
	an_album_with_all(fx);
	servers(fx);
	plan(fx);
	confirm(fx, NULL);
	run_tags(fx);
	assert_tags(fx, "written");
	tags = told(fx);
	g_assert_cmpstr(tags, ==, FOLDER " modified 1 pending");
	(void)say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "planned");
	assert_q(fx, "The media servers are told of the last change in its folder first.", "SELECT waits_for FROM music_move_album");
	sql(fx, "UPDATE compat_notify SET state = 'sent', done_at = now()");
	run_moves(fx);
	assert_moves(fx, "planned");
	g_assert_null(strstr(fx->points->str, "begun"));
	sql(fx, "UPDATE compat_notify SET done_at = now() - interval '31 seconds'");
	run_moves(fx);
	assert_moves(fx, "moved");
	names = told(fx);
	g_assert_cmpstr(names, ==, FOLDER " modified 1 sent | " TO " created 1 pending | " ARTIST_FOLDER " modified 1 pending");
}

/* A plan of the album's tags where it is now, and a person's yes. */
static void
tags_again(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	const gint64 album = the_album(fx);

	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALBUM, album, "alice", &fx->plan, &error));
	g_assert_no_error(error);
	fx->row = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE plan_id = %" G_GINT64_FORMAT, fx->plan);
	g_assert_true(axis_music_fix_compare(fx->music, fx->row, NULL, &error));
	g_assert_no_error(error);
	confirm(fx, NULL);
}

/* An album whose names are in between is not written; and once it is renamed,
 * its tags, or their undo, wait until Navidrome knows of the names. */
static void
test_tags_wait(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	const gchar *state = data != NULL ? "written" : "planned";

	an_album_with_all(fx);
	plan(fx);
	confirm(fx, NULL);
	if (data != NULL) {
		run_tags(fx);
		undo_tags(fx);
	}
	/* (As though the yes to the tags came after the rename began.) */
	sql(fx, "CREATE TABLE test_kept AS SELECT id, run_id, undo_id FROM music_tag_album");
	sql(fx, "UPDATE music_tag_undo SET state = 'stopped', ended_at = now()");
	sql(fx, "UPDATE music_tag_run SET state = 'stopped', ended_at = now() WHERE state IN ('waiting', 'running')");
	servers(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "moved", 3);
	if (data != NULL)
		sql(fx, "UPDATE music_tag_undo SET state = 'waiting', ended_at = NULL");
	else
		sql(fx, "UPDATE music_tag_run SET state = 'waiting', ended_at = NULL");
	before = disk_text(fx, TRUE);
	run_tags(fx);
	assert_tags(fx, state);
	assert_q(fx, "Rename albums has its files in hand.", "SELECT said FROM music_tag_album");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	run_moves(fx);
	assert_moves(fx, "moved");
	if (data == NULL) {
		/* (That plan was of the files at their old names; so is the helper's
		 * folder.) */
		run_tags(fx);
		assert_tags(fx, "not_written changed_since_plan");
		sql(fx, "UPDATE music_disk_file d SET duration_ms = f.length_ms FROM music_file f WHERE f.file_id = d.file_id");
		tags_again(fx);
	}
	run_tags(fx);
	assert_tags(fx, state);
	assert_q(fx, "The media servers are told of its new names first.", "SELECT said FROM music_tag_album ORDER BY id DESC LIMIT 1");
	sql(fx, "UPDATE compat_notify SET state = 'sent', done_at = now() - interval '31 seconds'");
	run_tags(fx);
	assert_tags(fx, data != NULL ? "undone" : "written");
	assert_index(fx);
}

/* A song keeps a temporary name, since both its names stay taken: a run of Fix
 * tags, or its undo, waits for the album some times, and then leaves it out, says
 * why, and ends. */
static void
test_tags_not_for_ever(Fixture *fx, gconstpointer data)
{
	guint i;

	an_album_with_all(fx);
	plan(fx);
	confirm(fx, NULL);
	if (data != NULL) {
		run_tags(fx);
		undo_tags(fx);
	}
	sql(fx, "UPDATE music_tag_undo SET state = 'stopped', ended_at = now()");
	sql(fx, "UPDATE music_tag_run SET state = 'stopped', ended_at = now() WHERE state IN ('waiting', 'running')");
	sql(fx, "CREATE TABLE test_kept AS SELECT id, run_id, undo_id FROM music_tag_album;"
		"UPDATE music_tag_album SET undo_over = now() WHERE undo_id IS NOT NULL");
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 0);
	put_file(fx, FOLDER "/01.mp3", "another's");
	put_file(fx, FOLDER "/01 - Lantern Song.mp3", "another's too");
	run_moves(fx);
	assert_moves(fx, "part_moved name_taken");
	if (data != NULL)
		sql(fx, "UPDATE music_tag_undo SET state = 'waiting', ended_at = NULL;"
			"UPDATE music_tag_album SET undo_over = NULL WHERE undo_id IS NOT NULL");
	else
		sql(fx, "UPDATE music_tag_run SET state = 'waiting', ended_at = NULL");
	for (i = 0; i < 2; i++) {
		run_tags(fx);
		assert_tags(fx, data != NULL ? "written" : "planned");
		assert_q(fx, "Rename albums renamed its files only in part, and tries again.", "SELECT said FROM music_tag_album");
	}
	for (i = 0; i < 2; i++)
		run_tags(fx);
	if (data != NULL) {
		assert_q(fx, "written renamed_in_part t", "SELECT concat_ws(' ', state, undo_left, undo_over IS NOT NULL) FROM"
			" music_tag_album");
		assert_q(fx, "0", "SELECT count(*) FROM music_tag_undo WHERE state IN ('waiting', 'running')");
	} else {
		assert_tags(fx, "not_written renamed_in_part");
		assert_q(fx, "0", "SELECT count(*) FROM music_tag_run WHERE state IN ('waiting', 'running')");
		assert_q(fx, "t", "SELECT said LIKE 'in the folder %, 01.mp3 is at .axis-partial-%' FROM music_tag_album");
	}
}

/* Tags and names, and their two undos in either order: the album is what it was,
 * byte for byte, inode for inode. */
static void
test_two_undos(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *now = NULL;
	gint64 run;

	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	rows = rows_text(fx);
	plan(fx);
	confirm(fx, NULL);
	run_tags(fx);
	assert_tags(fx, "written");
	run = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	if (data == NULL) {
		undo_tags(fx);
		run_tags(fx);
		assert_tags(fx, "undone");
		g_assert_true(there(fx, TO "/01 - Lantern Song.mp3"));
		assert_index(fx);
	}
	say_undo(fx, run);
	run_moves(fx);
	assert_moves(fx, "moved");
	if (data != NULL) {
		undo_tags(fx);
		run_tags(fx);
		assert_tags(fx, "undone");
	}
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	now = rows_text(fx);
	g_assert_cmpstr(now, ==, rows);
	assert_index(fx);
}

/* The originals of the tags go at their period's end when the album was renamed
 * since; and none of its songs is taken for missing while it is in between. */
static void
test_originals(Fixture *fx, gconstpointer data)
{
	static const gchar let_go[] = "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after <= now()";
	g_autoptr(GError) error = NULL;
	gboolean changed = FALSE;

	(void)data;
	an_album_with_all(fx);
	plan(fx);
	confirm(fx, NULL);
	run_tags(fx);
	assert_tags(fx, "written");
	g_assert_true(axis_music_fix_looks_right(fx->music, the_album(fx), "alice", &changed, &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE music_tag_file SET original_until = now() - interval '1 minute'");
	(void)say_yes(fx);
	run_ends_at(fx, "moved", 3);
	g_assert_true(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_no_error(error);
	assert_q(fx, "0", let_go);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_original");
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_true(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_no_error(error);
	assert_q(fx, "3", let_go);
}

/* ── From the press to the folder ───────────────────────────────── */

static gboolean
runs_over(gpointer data)
{
	Fixture *fx = data;

	return axis_test_library_n(fx->t, "SELECT count(*) FROM music_move_run WHERE state = 'active'") == 0;
}

/* The page @page is opened, which renames nothing; its form is posted to @post;
 * the job that the press queued runs on the real queue. */
static void
press(
	Fixture     *fx,
	const gchar *page,
	const gchar *post,
	const gchar *button,
	const gchar *more
){
	static const gchar digest[] = "name=\"digest\" value=\"";
	const AxisJobHandlerInfo *handlers = axis_music_get_module()->job_handlers;
	g_autoptr(AxisJobRegistry) kinds = axis_job_registry_new();
	g_autoptr(AxisJobQueue) jobs = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(SoupSession) session = NULL;
	g_autofree gchar *admin = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *before = disk_text(fx, TRUE);
	g_autofree gchar *opened = NULL;
	HtmxServer *server = htmx_server_new();
	AxisWebAuth *auth;
	AxisWeb *web;
	AxisTestReply reply;
	guint16 port;
	guint i;

	g_assert_true(htmx_server_listen_on(server, "127.0.0.1", 0, &error));
	auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	web = axis_web_new(server, fx->registry, auth);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, TRUE, &error));
	g_assert_true(htmx_server_start(server, &error));
	g_assert_no_error(error);
	admin = axis_web_auth_open_test_session(auth, "bob", AXIS_USER_ROLE_ADMIN);
	port = axis_test_web_port(server);
	session = soup_session_new_with_options("timeout", 30, NULL);

	reply = axis_test_web_request(session, port, "GET", page, admin, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_nonnull(strstr(reply.body, button));
	{
		g_autofree gchar *token = axis_test_web_csrf_token(reply.body);
		g_autofree gchar *escaped = NULL;
		const gchar *at_digest = strstr(reply.body, digest);

		g_assert_nonnull(token);
		g_assert_nonnull(at_digest);
		escaped = g_uri_escape_string(token, NULL, TRUE);
		body = g_strdup_printf("_csrf=%s&digest=%.64s%s", escaped, at_digest + strlen(digest), more);
	}
	axis_test_reply_clear(&reply);
	opened = disk_text(fx, TRUE);
	g_assert_cmpstr(opened, ==, before);
	reply = axis_test_web_request(session, port, "POST", post, admin, NULL, body);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_nonnull(strstr(axis_test_reply_header(&reply, "Location"), "-started"));
	axis_test_reply_clear(&reply);

	for (i = 0; handlers[i].kind != NULL; i++) {
		if (strcmp(handlers[i].kind, AXIS_MUSIC_MOVE_RUN_KIND) == 0)
			g_assert_true(axis_job_registry_add(kinds, &handlers[i], fx->music, &error));
	}
	jobs = axis_job_queue_new(fx->t->pool, kinds);
	axis_job_queue_set_poll_interval(jobs, 50);
	g_assert_true(axis_job_queue_start(jobs, &error));
	g_assert_no_error(error);
	g_assert_true(axis_test_pump_until(runs_over, fx, AXIS_TEST_WAIT_MS));
	axis_job_queue_stop(jobs, 10000);
	g_assert_true(axis_job_queue_wait_threads(jobs, AXIS_TEST_WAIT_MS));

	htmx_server_stop(server);
	axis_web_stop(web);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(web);
	axis_web_auth_free(auth);
	g_object_unref(server);
}

/* The one press takes the folder to its new place, and the other back, with
 * every byte, inode, mode and time of every file the same. */
static void
test_press(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *files = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	gint64 plan = 0;

	an_album_with_all(fx);
	files = disk_text(fx, FALSE);
	before = disk_text(fx, TRUE);
	if (data == NULL) {
		g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALL, 0, "alice", &plan, &error));
		g_assert_true(axis_music_move_plan_make(fx->music, NULL, plan, &error));
		g_assert_no_error(error);
		sql(fx, "UPDATE job SET state = 'succeeded', finished_at = now()");
		press(fx, "/music/names/plans/1", "/music/names/plans/1/run", ">Rename these files</button>", "&from=0");
		assert_moves(fx, "moved");
		now = disk_text(fx, FALSE);
		g_assert_cmpstr(now, ==, files);
		g_assert_false(there(fx, FOLDER));
		g_assert_true(there(fx, TO "/01 - Lantern Song.mp3"));
		g_assert_true(there(fx, TO "/02 - Paper Harbour.lrc"));
		g_assert_true(there(fx, TO "/Scans/back.jpg"));
	} else {
		(void)say_yes(fx);
		run_moves(fx);
		g_assert_true(there(fx, TO "/01 - Lantern Song.mp3"));
		sql(fx, "UPDATE job SET state = 'succeeded', finished_at = now()");
		press(fx, "/music/names/runs/1/undo", "/music/names/runs/1/undo", ">Undo this run</button>", "");
		assert_moves(fx, "moved");
		now = disk_text(fx, TRUE);
		g_assert_cmpstr(now, ==, before);
	}
	assert_index(fx);
}

/* ── What is out of reach, and comes back ───────────────────────── */

static gchar *
line_of(Fixture *fx)
{
	return axis_test_db_query(fx->t->db, "SELECT concat_ws(' ', state, reason, said) FROM music_move_album ORDER BY id DESC"
		" LIMIT 1");
}

static gboolean
is_in_hand(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	gboolean in_hand = FALSE;

	g_assert_no_error(error);
	g_assert_true(axis_music_move_in_hand(conn, the_album(fx), &in_hand, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	return in_hand;
}

static GPtrArray *
parts_of(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	GPtrArray *parts = NULL;

	g_assert_true(axis_library_renames_list(fx->t->pool, NULL, 0, "a.state = 'part_moved'", &parts, &error));
	g_assert_no_error(error);
	return parts;
}

static void
remove_folder(
	Fixture     *fx,
	const gchar *path
){
	g_autofree gchar *whole = g_build_filename(fx->disk, "music", path, NULL);

	g_assert_cmpint(g_rmdir(whole), ==, 0);
}

static void
take_folder(Fixture *fx)
{
	move_file(fx, FOLDER, "Elsewhere/x");
}

/* A person moves the album's folder while songs are at temporary names.  While
 * it is away nothing is moved, each row keeps where its song is, Axis says the
 * folder and the names, and nothing else waits for it.  Once it is back at its
 * path, the songs get their old names. */
static void
test_folder_away(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	guint i;

	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	(void)say_yes(fx);
	if (data == NULL) {
		run_ends_at(fx, "noted", 1);
		take_folder(fx);
	} else {
		at(fx, "noted", NULL, take_folder, 1, FALSE);
	}
	run_moves(fx);
	for (i = 0; i < 2; i++) {
		g_autoptr(GPtrArray) parts = parts_of(fx);
		const AxisLibraryRename *part = g_ptr_array_index(parts, 0);
		g_autofree gchar *text = axis_library_renames_text(part, 0, TRUE);
		g_autofree gchar *folder = g_strconcat("the folder ", fx->disk, "/music/" FOLDER " was not there", NULL);

		assert_moves(fx, "part_moved folder_lost");
		assert_q(fx, "temp temp from", "SELECT string_agg(at_name, ' ' ORDER BY place) FROM music_move_file WHERE kind = 'song'");
		g_assert_true(part->folder_lost);
		g_assert_nonnull(strstr(text, folder));
		g_assert_nonnull(strstr(text, "01.mp3 is at .axis-partial-"));
		g_assert_nonnull(strstr(text, "02.mp3 is at .axis-partial-"));
		g_assert_false(is_in_hand(fx));
		run_moves(fx);
		g_assert_null(strstr(fx->points->str, "going"));
	}
	move_file(fx, "Elsewhere/x", FOLDER);
	remove_folder(fx, "Elsewhere");
	run_moves(fx);
	assert_moves(fx, "put_back folder_lost");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	assert_index(fx);
}

/* The same of an album with folders for its discs, which are in the folder that
 * is away: they and their songs keep their rows too, wherever Axis ended. */
static void
test_discs_away(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	guint skip;

	(void)data;
	an_album_of_discs(fx);
	before = disk_text(fx, TRUE);
	for (skip = 0; skip < 7; skip++) {
		g_autofree gchar *after = NULL;
		g_autofree gchar *where = NULL;
		g_autofree gchar *now = NULL;

		(void)say_yes(fx);
		run_ends_at(fx, "noted", skip);
		if (!there(fx, "Unsorted/x"))
			break;
		move_file(fx, "Unsorted/x", "Elsewhere/x");
		where = axis_test_db_query(fx->t->db, "SELECT string_agg(concat_ws(' ', name_from, at_name), ', ' ORDER BY place) FROM"
			" music_move_file WHERE kind <> 'album' AND move_album_id = (SELECT max(id) FROM music_move_album)");
		run_moves(fx);
		assert_moves(fx, "part_moved folder_lost");
		now = axis_test_db_query(fx->t->db, "SELECT string_agg(concat_ws(' ', name_from, at_name), ', ' ORDER BY place) FROM"
			" music_move_file WHERE kind <> 'album' AND move_album_id = (SELECT max(id) FROM music_move_album)");
		g_assert_cmpstr(now, ==, where);
		move_file(fx, "Elsewhere/x", "Unsorted/x");
		remove_folder(fx, "Elsewhere");
		run_moves(fx);
		assert_moves(fx, "put_back folder_lost");
		after = disk_text(fx, TRUE);
		g_assert_cmpstr(after, ==, before);
		scan(fx);
	}
	g_assert_cmpuint(skip, >, 3);
}

static void
hide_artist(Fixture *fx)
{
	g_autofree gchar *artist = g_path_get_dirname(fx->folder);

	g_assert_cmpint(g_chmod(artist, 0), ==, 0);
}

/* Something keeps Axis from reading a folder just as it looks where the files
 * are: that says of no file that it is gone.  (With @data: the disk goes.) */
static void
test_cannot_look(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	if (data == NULL && geteuid() == 0) {
		g_test_skip("the superuser reads every folder");
		return;
	}
	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	at(fx, "locating", NULL, data != NULL ? take_disk : hide_artist, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "moving");
	assert_q(fx, "0", "SELECT count(*) FROM music_move_file WHERE at_name = 'lost'");
	assert_q(fx, "t", "SELECT waits_for IS NOT NULL AND said IS NULL FROM music_move_album");
	if (data != NULL) {
		give_disk(fx);
	} else {
		g_autofree gchar *artist = g_path_get_dirname(fx->folder);

		g_assert_cmpint(g_chmod(artist, 0755), ==, 0);
	}
	renames(fx, "false");
	run_moves(fx);
	assert_q(fx, "put_back", "SELECT state FROM music_move_album");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
}

/* A song disappears in the middle of an album, and Axis ends at each point of
 * the way back: the others have their old names in the end, and the album says
 * which song it was.  (With @data: at the point where the loss was just
 * written; or the disk is away once in between.) */
static void
test_lost_crash(Fixture *fx, gconstpointer data)
{
	static const gchar *const points[] = { "going-back", "going", "moved", "noted", "before-record", "recorded" };
	const gboolean located = g_strcmp0(data, "located") == 0;
	const guint n = located ? 1 : G_N_ELEMENTS(points);
	guint crashes = 0;
	guint skip;
	guint p;

	an_album_with_all(fx);
	for (p = 0; p < n; p++) {
		const gchar *point = located ? "located" : points[p];

		for (skip = 0; ; skip++) {
			g_autoptr(GError) error = NULL;
			g_autofree gchar *names = NULL;
			g_autofree gchar *line = NULL;
			gboolean ended;

			(void)say_yes(fx);
			run_ends_at(fx, "noted", 1);
			move_file(fx, FOLDER "/03.mp3", "Elsewhere/03.mp3");
			sql(fx, "UPDATE music_move_album SET try_at = NULL");
			at(fx, point, NULL, NULL, skip, TRUE);
			ended = !axis_music_move_run(fx->music, NULL, 0, &error);
			memset(fx->events, 0, sizeof(fx->events));
			if (ended && g_strcmp0(data, "away") == 0 && strcmp(point, "recorded") != 0) {
				take_disk(fx);
				run_moves(fx);
				give_disk(fx);
			}
			run_moves(fx);
			names = disk_text(fx, TRUE);
			line = line_of(fx);
			if (strstr(names, ".axis-") != NULL || !there(fx, FOLDER "/01.mp3") || !there(fx, FOLDER "/02.mp3"))
				g_error("%s %u: %s\n%s", point, skip, line, names);
			if (strcmp(line, "part_moved file_lost " FOLDER "/03.mp3") != 0)
				g_error("%s %u: the line is: %s", point, skip, line);
			crashes += ended ? 1 : 0;
			move_file(fx, "Elsewhere/03.mp3", FOLDER "/03.mp3");
			remove_folder(fx, "Elsewhere");
			scan(fx);
			if (!ended)
				break;
		}
	}
	g_assert_cmpuint(crashes, >, located ? 0 : 8);
}

/* A song that was at a temporary name is gone, and comes back under it: it gets
 * its name, however much later. */
static void
test_temp_lost(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *temp = NULL;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	temp = axis_test_db_query(fx->t->db, "SELECT '" FOLDER "/' || temp_name FROM music_move_file WHERE name_from = '02.mp3'");
	move_file(fx, temp, "Elsewhere/02");
	run_moves(fx);
	assert_moves(fx, "part_moved file_lost");
	assert_q(fx, "from lost from", "SELECT string_agg(at_name, ' ' ORDER BY place) FROM music_move_file WHERE kind = 'song'");
	{
		g_autoptr(GPtrArray) parts = parts_of(fx);
		g_autofree gchar *text = axis_library_renames_text(g_ptr_array_index(parts, 0), 0, FALSE);

		g_assert_nonnull(strstr(text, "02.mp3 was not found (it was last at .axis-partial-"));
	}
	move_file(fx, "Elsewhere/02", temp);
	run_moves(fx);
	assert_moves(fx, "put_back file_lost");
	g_assert_true(there(fx, FOLDER "/02.mp3"));
	assert_index(fx);
}

/* Between the last rename and the record a song goes: the album is not said to
 * be renamed. */
static void
take_a_new_name(Fixture *fx)
{
	move_file(fx, TO "/02 - Paper Harbour.mp3", "Elsewhere/02.mp3");
}

static void
test_proved_before_record(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	/* (The second look is the proof.) */
	run_ends_at(fx, "before-record", 0);
	at(fx, "locating", NULL, take_a_new_name, 1, FALSE);
	run_moves(fx);
	assert_moves(fx, "part_moved file_lost");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
	g_assert_true(there(fx, FOLDER "/03.mp3"));
	assert_q(fx, "Axis could not finish the new names, and could not put every old name back: " FOLDER "/02.mp3. The run's page"
		" under Music, Album names says which file is where.", "SELECT text FROM music_event WHERE kind = 'renamed'");
}

/* A program writes into a song at its new name before a crash: the song is where
 * Axis put it, and its row goes there. */
static void
test_written_in_place(Fixture *fx, gconstpointer data)
{
	const struct timespec now[2] = { { 1700000000, 0 }, { 1700000000, 5 } };
	g_autofree gchar *path = NULL;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "before-record", 0);
	path = g_build_filename(fx->disk, "music", TO "/01 - Lantern Song.mp3", NULL);
	g_assert_cmpint(utimensat(AT_FDCWD, path, now, 0), ==, 0);
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_true(there(fx, TO "/01 - Lantern Song.mp3"));
	assert_q(fx, TO "/01 - Lantern Song.mp3", "SELECT f.rel_path FROM library_file f JOIN music_move_file m ON"
		" m.library_file_id = f.id WHERE m.name_from = '01.mp3'");
	assert_index(fx);
}

/* ── Undo undoes ────────────────────────────────────────────────── */

static void
undo_all(
	Fixture *fx,
	gint64   run,
	gint64   album
){
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	gint64 id = 0;

	g_assert_true(axis_music_move_undo_look(fx->music, run, album, &undo, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_move_undo_confirm(fx->music, run, album, undo.digest, "alice", &id, &error));
	g_assert_no_error(error);
	run_moves(fx);
	assert_moves(fx, "moved");
}

/* The album's three songs in @folder, and nothing under the artist's name. */
static void
an_album_in(
	Fixture     *fx,
	const gchar *folder
){
	g_autofree gchar *statement = g_strdup_printf("UPDATE music_disk_unit SET path = '%s'; UPDATE music_album SET folder = '%s'",
		folder, folder);
	guint i;

	an_album(fx);
	for (i = 1; i <= 3; i++) {
		g_autofree gchar *from = g_strdup_printf(FOLDER "/%02u.mp3", i);
		g_autofree gchar *to = g_strdup_printf("%s/%02u.mp3", folder, i);

		move_file(fx, from, to);
	}
	remove_folder(fx, FOLDER);
	remove_folder(fx, ARTIST_FOLDER);
	scan(fx);
	sql(fx, "INSERT INTO music_artist (artist_id) SELECT id FROM meta_music_artist");
	sql(fx, statement);
	renames(fx, "true");
}

/* Two or three albums of one artist leave one folder, which goes: whichever is
 * undone first makes it again, the others use it, and the last one takes the
 * artist's new folder away.  @data: the order, by the albums' places; "all" is
 * the run at once. */
static void
test_undo_many(Fixture *fx, gconstpointer data)
{
	static const gchar *const orders[] = { "all", "012", "021", "102", "120", "201", "210" };
	const gboolean three = data != NULL;
	g_autofree gchar *before = NULL;
	guint o;

	an_album_in(fx, "Unsorted/x");
	second_album(fx, "Unsorted/y", "Paper Tides");
	if (three)
		third_album(fx, "Unsorted/z", "Glass Orchard");
	before = disk_text(fx, TRUE);
	for (o = 0; o < G_N_ELEMENTS(orders); o++) {
		g_autofree gchar *after = NULL;
		const gint64 run = say_yes(fx);
		guint i;

		run_moves(fx);
		assert_moves(fx, "moved");
		g_assert_false(there(fx, "Unsorted"));
		assert_index(fx);
		if (strcmp(orders[o], "all") == 0) {
			undo_all(fx, run, 0);
		} else {
			for (i = 0; orders[o][i] != '\0'; i++) {
				if (!three && orders[o][i] == '2')
					continue;
				undo_all(fx, run, axis_test_library_n(fx->t, "SELECT id FROM music_move_album WHERE run_id = %" G_GINT64_FORMAT
					" AND place = %c", run, orders[o][i]));
				assert_index(fx);
			}
		}
		after = disk_text(fx, TRUE);
		if (strcmp(after, before) != 0)
			g_error("%s:\n%s\nand not\n%s", orders[o], after, before);
	}
}

/* The folder that the album left was two deep, and the run removed both. */
static void
test_undo_nested(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 run;

	(void)data;
	an_album_in(fx, "Crates/Unsorted/x");
	before = disk_text(fx, TRUE);
	run = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_false(there(fx, "Crates/Unsorted"));
	/* (The run removes the folder that the album was in, and none above it.  A
	 * person clears that one away too.) */
	if (there(fx, "Crates"))
		remove_folder(fx, "Crates");
	undo_all(fx, run, 0);
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	assert_index(fx);
}

/* The folder that the album left held another, which a person moved, and then
 * they removed the folder. */
static void
test_undo_parent_removed(Fixture *fx, gconstpointer data)
{
	gint64 run;

	(void)data;
	an_album_in(fx, "Unsorted/x");
	put_file(fx, "Unsorted/y/notes.txt", "a person's");
	run = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_true(there(fx, "Unsorted/y/notes.txt"));
	move_file(fx, "Unsorted/y", "Elsewhere/y");
	remove_folder(fx, "Unsorted");
	undo_all(fx, run, 0);
	g_assert_true(there(fx, "Unsorted/x/01.mp3"));
	assert_index(fx);
}

/* ── What another program has there ─────────────────────────────── */

static void
two_discs(Fixture *fx)
{
	an_album(fx);
	sql(fx, "UPDATE meta_music_release SET media_count = 2;"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT id, 2, 'CD', 1"
		" FROM meta_music_release;"
		"UPDATE meta_music_track SET medium = 2, position = 1 WHERE position = 3");
	renames(fx, "true");
}

static void
make_empty_disc(Fixture *fx)
{
	g_autofree gchar *path = g_build_filename(fx->folder, "Disc 1", NULL);

	g_assert_cmpint(g_mkdir(path, 0755), ==, 0);
}

/* Another's folder at the name of one that the run was to make stays, empty as
 * it is; and one with something in it that is met after a crash between the
 * intention and the making. */
static void
test_not_ours(Fixture *fx, gconstpointer data)
{
	two_discs(fx);
	(void)say_yes(fx);
	if (data == NULL) {
		at(fx, "begun", NULL, make_empty_disc, 0, FALSE);
		run_moves(fx);
		assert_moves(fx, "put_back name_taken");
		g_assert_true(there(fx, FOLDER "/Disc 1"));
		return;
	}
	run_ends_at(fx, "going", 0);
	assert_q(fx, "disc none to", "SELECT concat_ws(' ', kind, at_name, going) FROM music_move_file WHERE going IS NOT NULL");
	put_file(fx, FOLDER "/Disc 1/theirs.txt", "a file of another program's");
	renames(fx, "false");
	run_moves(fx);
	assert_q(fx, "put_back", "SELECT state FROM music_move_album");
	assert_q(fx, "0", "SELECT count(*) FROM music_move_file WHERE made AND kind = 'disc' AND inode > 0");
	g_assert_true(there(fx, FOLDER "/Disc 1/theirs.txt"));
}

/* The folder of the album is another one with the same files in it, by hard
 * links, so that each file's inode is right and the folder's is not. */
static void
swap_folder_of_links(Fixture *fx)
{
	guint i;

	move_file(fx, FOLDER, "Elsewhere/x");
	g_assert_cmpint(g_mkdir(fx->folder, 0755), ==, 0);
	for (i = 1; i <= 3; i++) {
		g_autofree gchar *from = g_strdup_printf("%s/music/Elsewhere/x/%02u.mp3", fx->disk, i);
		g_autofree gchar *to = g_strdup_printf("%s/%02u.mp3", fx->folder, i);

		g_assert_cmpint(link(from, to), ==, 0);
	}
}

static void
test_folder_of_links(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	at(fx, "begun", NULL, swap_folder_of_links, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "part_moved folder_lost");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
	g_assert_true(there(fx, "Elsewhere/x/01.mp3"));
}

/* The index has another file at a song's new path by the time of the record: that
 * row stays, and the names go back.  (With @data: a scan found this very song
 * there, and recognition made it a song of its own: that row stays too.) */
static void
test_row_in_the_way(Fixture *fx, gconstpointer data)
{
	guint i;

	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "before-record", 0);
	sql(fx, data == NULL ? "INSERT INTO library_file (root_id, volume_id, rel_path, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, kind, pinned, pinned_links, pinned_downloads, first_seen_generation, last_seen_generation,"
		" changed_generation, state) SELECT root_id, volume_id, '" TO "/01 - Lantern Song.mp3', size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode + 1000000, nlink, kind, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation, 'present' FROM library_file WHERE rel_path = '" FOLDER "/01.mp3'" :
		"WITH f AS (INSERT INTO library_file (root_id, volume_id, rel_path, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, kind, pinned, pinned_links, pinned_downloads, first_seen_generation, last_seen_generation,"
		" changed_generation, state) SELECT root_id, volume_id, '" TO "/01 - Lantern Song.mp3', size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, kind, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation, 'present' FROM library_file WHERE rel_path = '" FOLDER "/01.mp3'"
		" RETURNING id) INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec, came)"
		" SELECT m.album_id, f.id, NULL, m.recording_id, m.format, m.codec, 'import' FROM f, music_file m"
		" JOIN library_file l ON l.id = m.file_id WHERE l.rel_path = '" FOLDER "/01.mp3'");
	for (i = 0; i < 6; i++) {
		g_autoptr(GError) error = NULL;

		sql(fx, "UPDATE music_move_album SET try_at = NULL");
		(void)axis_music_move_run(fx->music, NULL, 0, &error);
	}
	assert_moves(fx, "put_back not_recorded");
	/* (The row goes back with the folder that it is in.) */
	assert_q(fx, "2", data == NULL ? "SELECT count(*) FROM library_file f JOIN music_move_file m ON f.inode IN (m.inode,"
		" m.inode + 1000000) WHERE m.name_from = '01.mp3'" : "SELECT count(*) FROM library_file f JOIN music_move_file m"
		" ON f.inode = m.inode WHERE m.name_from = '01.mp3'");
	assert_q(fx, data == NULL ? "3" : "4", "SELECT count(*) FROM music_file");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
}

/* Another file in a song's place, of its name, size and time, is not the one
 * that the person said yes to. */
static void
test_another_file_since(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *copy = NULL;
	g_autofree gchar *bytes = NULL;
	struct timespec times[2];
	struct stat st;
	gsize n = 0;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	path = song_path(fx, 2);
	copy = g_strconcat(path, ".copy", NULL);
	g_assert_cmpint(lstat(path, &st), ==, 0);
	g_assert_true(g_file_get_contents(path, &bytes, &n, NULL));
	bytes[n - 1] ^= 1;
	g_assert_true(g_file_set_contents(copy, bytes, (gssize)n, NULL));
	times[0] = st.st_atim;
	times[1] = st.st_mtim;
	g_assert_cmpint(utimensat(AT_FDCWD, copy, times, 0), ==, 0);
	g_assert_cmpint(g_rename(copy, path), ==, 0);
	/* (The index knows it, so that the look has nothing against it.) */
	scan(fx);
	run_moves(fx);
	assert_moves(fx, "not_moved changed_since_plan");
	g_assert_true(there(fx, FOLDER "/02.mp3"));
}

/* Albums that a run covered are not covered again: those that a stopped run did
 * not come to are given back, and only those. */
static void
test_batch_leaves_covered(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveBatch) batch = { 0 };
	AxisDbConn *conn;

	(void)data;
	an_album_in(fx, "Unsorted/x");
	second_album(fx, "Unsorted/y", "Paper Tides");
	(void)say_yes(fx);
	sql(fx, "UPDATE music_move_album SET run_id = NULL WHERE place = 1");
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_music_move_batch(conn, axis_test_library_n(fx->t, "SELECT max(id) FROM music_move_plan"), 0, &batch,
		&error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_cmpuint(batch.albums, ==, 1);
	g_assert_cmpint(g_array_index(batch.ids, gint64, 0), ==, axis_test_library_n(fx->t, "SELECT id FROM music_move_album"
		" WHERE place = 1"));
}

/* Another job put the album back between this one's reading its row and its
 * having it: it is not taken for one whose moves go on. */
static void
other_job_was_first(Fixture *fx)
{
	sql(fx, "UPDATE music_move_album SET state = 'put_back', reason = 'name_taken', ended_at = now()");
}

static void
test_state_after_claim(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "begun", 0);
	at(fx, "claimed", NULL, other_job_was_first, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "put_back name_taken");
	g_assert_null(strstr(fx->points->str, "going"));
	g_assert_true(there(fx, FOLDER "/01.mp3"));
}

/* ── The library folder, its disk and the album ─────────────────── */

/* A library folder is not taken out of Axis while files of an album in it are at
 * temporary names, whatever the page said; nor is its disk, unless the disk is
 * gone for good and the page said what stays. */
static void
test_root_stays(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gint64 volume = axis_test_library_n(fx->t, "SELECT volume_id FROM library_root WHERE id = %" G_GINT64_FORMAT,
		fx->root_id);

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	g_assert_false(axis_storage_remove_root(fx->t->storage, fx->root_id, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "Copperfen Nights: in the folder "));
	g_assert_nonnull(strstr(error->message, FOLDER ", 01.mp3 is at .axis-partial-"));
	g_clear_error(&error);
	g_assert_false(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, NULL, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_false(axis_storage_remove_volume_told(fx->t->storage, volume, FALSE, TRUE, NULL, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	take_disk(fx);
	g_assert_false(axis_storage_remove_volume_told(fx->t->storage, volume, TRUE, FALSE, NULL, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_true(axis_storage_remove_volume_told(fx->t->storage, volume, TRUE, TRUE, NULL, &error));
	g_assert_no_error(error);
	assert_moves(fx, "part_moved root_removed");
	run_moves(fx);
	g_assert_cmpstr(fx->points->str, ==, "");
	assert_moves(fx, "part_moved root_removed");
	{
		g_autoptr(GPtrArray) parts = parts_of(fx);
		g_autofree gchar *text = axis_library_renames_text(g_ptr_array_index(parts, 0), 0, FALSE);

		g_assert_nonnull(strstr(text, "in the folder " FOLDER ", 01.mp3 is at .axis-partial-"));
	}
	give_disk(fx);
}

/* An album whose own folder is not there any more holds the library folder only
 * until the page said so. */
static void
test_root_told(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	take_folder(fx);
	run_moves(fx);
	g_assert_false(axis_storage_remove_root(fx->t->storage, fx->root_id, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_true(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, NULL, &error));
	g_assert_no_error(error);
	assert_moves(fx, "part_moved root_removed");
	said = g_strdup_printf("The library folder was %s/music.", fx->disk);
	assert_q(fx, said, "SELECT said FROM music_move_album");
}

/* The names of a song stay taken: an import and a person who removes the album
 * are told which file is where, and not that Axis is at it. */
static void
test_told_the_truth(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 0);
	put_file(fx, FOLDER "/01.mp3", "another's");
	put_file(fx, FOLDER "/01 - Lantern Song.mp3", "another's too");
	run_moves(fx);
	assert_moves(fx, "part_moved name_taken");
	g_assert_true(is_in_hand(fx));
	g_assert_false(axis_music_remove(fx->music, the_album(fx), "alice", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT);
	g_assert_nonnull(strstr(error->message, "only in part"));
	g_assert_nonnull(strstr(error->message, "01.mp3 is at .axis-partial-"));
}

/* ── The hourly look, and what a person does meanwhile ──────────── */

static gint
open_count(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) left = NULL;

	g_assert_true(axis_library_renames_list(fx->t->pool, NULL, 0, AXIS_LIBRARY_RENAMES_OPEN, &left, &error));
	g_assert_no_error(error);
	return (gint)left->len;
}

/* The files are at names of their own again, all the old ones: else what they
 * came to. */
static void
assert_all_back(
	Fixture     *fx,
	const gchar *before,
	const gchar *where
){
	g_autofree gchar *after = disk_text(fx, TRUE);
	g_autofree gchar *line = line_of(fx);

	if (strcmp(after, before) != 0)
		g_error("%s: %s\n%s\nand not\n%s", where, line, after, before);
}

/* A folder was away while some songs were at new names and some at temporary
 * ones; it is back, and Axis ends at each point of the hourly look.  (With
 * @data: at the point where it was just found; or that, with every song at its
 * new name, so that the folder's row alone says that something is not over.) */
static void
test_hourly_crash(Fixture *fx, gconstpointer data)
{
	static const gchar *const points[] = { "claimed", "locating", "located", "going-back", "going", "moved", "noted",
		"before-record", "recorded" };
	const gboolean only = data != NULL;
	const guint moves = g_strcmp0(data, "named") == 0 ? 7 : 5;
	g_autofree gchar *before = NULL;
	guint p;
	guint skip;

	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	for (p = 0; p < G_N_ELEMENTS(points); p++) {
		if (only != (strcmp(points[p], "located") == 0))
			continue;
		for (skip = 0; ; skip++) {
			g_autoptr(GError) error = NULL;
			g_autofree gchar *where = g_strdup_printf("%s %u", points[p], skip);
			gboolean ended;

			(void)say_yes(fx);
			run_ends_at(fx, "noted", moves);
			if (moves == 7)
				assert_q(fx, "0", "SELECT count(*) FROM music_move_file WHERE at_name = 'temp'");
			take_folder(fx);
			run_moves(fx);
			assert_moves(fx, "part_moved folder_lost");
			move_file(fx, "Elsewhere/x", FOLDER);
			remove_folder(fx, "Elsewhere");
			sql(fx, "UPDATE music_move_album SET try_at = NULL");
			at(fx, points[p], NULL, NULL, skip, TRUE);
			ended = !axis_music_move_run(fx->music, NULL, 0, &error);
			memset(fx->events, 0, sizeof(fx->events));
			run_moves(fx);
			run_moves(fx);
			assert_all_back(fx, before, where);
			scan(fx);
			if (!ended)
				break;
		}
	}
}

/* The files of the folder @from, and not what is in folders of it, go into the
 * folder @to, which is made. */
static void
move_files(
	Fixture     *fx,
	const gchar *from,
	const gchar *to
){
	g_autofree gchar *top = g_build_filename(fx->disk, "music", from, NULL);
	g_autofree gchar *into = g_build_filename(fx->disk, "music", to, NULL);
	g_autoptr(GDir) dir = g_dir_open(top, 0, NULL);
	const gchar *name;

	g_assert_nonnull(dir);
	g_assert_cmpint(g_mkdir_with_parents(into, 0755), ==, 0);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *a = g_strconcat(from, "/", name, NULL);
		g_autofree gchar *b = g_strconcat(to, "/", name, NULL);
		g_autofree gchar *whole = g_build_filename(top, name, NULL);

		if (!g_file_test(whole, G_FILE_TEST_IS_DIR))
			move_file(fx, a, b);
	}
}

/* The folder that was away is made again by hand, and the songs, the same files,
 * are put into it: that is the album's folder from then on, and each song gets its
 * old name.  (With @data: the artist's folder is made again too; or the album has
 * folders for its discs, and all of them are.) */
static void
test_new_folder(Fixture *fx, gconstpointer data)
{
	const gboolean discs = g_strcmp0(data, "discs") == 0;
	const gchar *folder = discs ? "Unsorted/x" : FOLDER;
	const gchar *top = discs ? "Unsorted" : ARTIST_FOLDER;
	g_autofree gchar *before = NULL;
	guint skip;

	if (discs)
		an_album_of_discs(fx);
	else
		an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	/* (Wherever Axis ended, up to the move of the album's folder.) */
	for (skip = 1; skip < 7; skip += discs ? 1 : 2) {
		g_autofree gchar *where = g_strdup_printf("noted %u", skip);
		static const gchar *const inner[] = { "CD1", "Disc 1", "Disc 2", "Scans" };
		g_autofree gchar *disc_temp = NULL;
		guint i;

		(void)say_yes(fx);
		run_ends_at(fx, "noted", skip);
		if (!there(fx, folder))
			break;
		disc_temp = axis_test_db_query(fx->t->db, "SELECT coalesce((SELECT max(temp_name) FROM music_move_file WHERE kind = 'disc'"
			" AND at_name = 'temp'), 'none')");
		move_file(fx, data != NULL ? top : folder, data != NULL ? "Elsewhere" : "Elsewhere/x");
		run_moves(fx);
		assert_moves(fx, "part_moved folder_lost");
		{
			g_autofree gchar *from = g_strconcat("Elsewhere/", data != NULL ? strchr(folder, '/') + 1 : "x", NULL);

			move_files(fx, from, folder);
			for (i = 0; i <= G_N_ELEMENTS(inner); i++) {
				const gchar *name = i < G_N_ELEMENTS(inner) ? inner[i] : disc_temp;
				g_autofree gchar *a = g_strconcat(from, "/", name, NULL);
				g_autofree gchar *b = g_strconcat(folder, "/", name, NULL);

				g_autofree gchar *whole = g_build_filename(fx->disk, "music", a, NULL);

				/* (Nobody makes one again that holds nothing.) */
				if (!there(fx, a) || g_rmdir(whole) == 0)
					continue;
				move_files(fx, a, b);
				remove_folder(fx, a);
			}
			remove_folder(fx, from);
			if (there(fx, "Elsewhere"))
				remove_folder(fx, "Elsewhere");
		}
		run_moves(fx);
		assert_q(fx, "put_back", "SELECT state FROM music_move_album ORDER BY id DESC LIMIT 1");
		assert_all_back(fx, before, where);
		g_assert_cmpint(open_count(fx), ==, 0);
		/* (The person's own moves are a change that a scan finds.) */
		scan(fx);
		assert_index(fx);
	}
	g_assert_cmpuint(skip, >, 2);
}

/* A folder at the album's path that has copies of the songs in it, also with
 * their size and time, or one of the songs changed, is not the album's: nothing in
 * it is renamed, and the library folder can be removed from the page that says
 * what stays. */
static void
test_new_folder_of_others(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	guint i;

	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	take_folder(fx);
	run_moves(fx);
	if (g_strcmp0(data, "changed") == 0) {
		g_autofree gchar *temp = axis_test_db_query(fx->t->db, "SELECT temp_name FROM music_move_file WHERE name_from ="
			" '01.mp3'");
		g_autofree gchar *path = g_build_filename(fx->folder, temp, NULL);
		const struct timespec now[2] = { { 1700000000, 0 }, { 1700000000, 5 } };

		move_files(fx, "Elsewhere/x", FOLDER);
		g_assert_cmpint(utimensat(AT_FDCWD, path, now, 0), ==, 0);
	} else {
		g_autofree gchar *top = g_build_filename(fx->disk, "music", "Elsewhere", "x", NULL);
		g_autoptr(GDir) dir = g_dir_open(top, 0, NULL);
		const gchar *name;

		g_assert_cmpint(g_mkdir(fx->folder, 0755), ==, 0);
		while ((name = g_dir_read_name(dir)) != NULL) {
			g_autofree gchar *from = g_build_filename(top, name, NULL);
			g_autofree gchar *to = g_build_filename(fx->folder, name, NULL);
			g_autofree gchar *bytes = NULL;
			struct timespec times[2];
			struct stat st;
			gsize n = 0;

			g_assert_cmpint(lstat(from, &st), ==, 0);
			if (!S_ISREG(st.st_mode))
				continue;
			g_assert_true(g_file_get_contents(from, &bytes, &n, NULL));
			g_assert_true(g_file_set_contents(to, bytes, (gssize)n, NULL));
			times[0] = st.st_atim;
			times[1] = st.st_mtim;
			g_assert_cmpint(utimensat(AT_FDCWD, to, times, 0), ==, 0);
		}
	}
	before = disk_text(fx, TRUE);
	for (i = 0; i < 3; i++)
		run_moves(fx);
	assert_moves(fx, "part_moved folder_lost");
	after = disk_text(fx, TRUE);
	g_assert_cmpstr(after, ==, before);
	g_assert_false(is_in_hand(fx));
	g_assert_true(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, NULL, &error));
	g_assert_no_error(error);
}

/* As before, and then the person gives each song its old name by hand: Axis has
 * nothing to look for any more, and says so. */
static void
test_new_folder_by_hand(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	guint i;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	one = axis_test_db_query(fx->t->db, "SELECT 'Elsewhere/x/' || temp_name FROM music_move_file WHERE name_from = '01.mp3'");
	two = axis_test_db_query(fx->t->db, "SELECT 'Elsewhere/x/' || temp_name FROM music_move_file WHERE name_from = '02.mp3'");
	take_folder(fx);
	run_moves(fx);
	move_file(fx, one, FOLDER "/01.mp3");
	move_file(fx, two, FOLDER "/02.mp3");
	move_file(fx, "Elsewhere/x/03.mp3", FOLDER "/03.mp3");
	scan(fx);
	for (i = 0; i < 3; i++)
		run_moves(fx);
	if (open_count(fx) != 0) {
		g_autofree gchar *line = line_of(fx);
		g_autofree gchar *names = disk_text(fx, TRUE);

		g_error("Axis still looks: %s\n%s", line, names);
	}
}

/* The folder above the album's is what goes away and comes back. */
static void
test_artist_away(Fixture *fx, gconstpointer data)
{
	const gchar *artist = data == NULL ? ARTIST_FOLDER : "Unsorted";
	g_autofree gchar *before = NULL;
	guint skip;

	if (data == NULL)
		an_album_with_all(fx);
	else
		an_album_of_discs(fx);
	before = disk_text(fx, TRUE);
	for (skip = 0; skip < 20; skip++) {
		g_autofree gchar *where = g_strdup_printf("noted %u", skip);
		g_autoptr(GError) error = NULL;

		(void)say_yes(fx);
		at(fx, "noted", NULL, NULL, skip, TRUE);
		if (axis_music_move_run(fx->music, NULL, 0, &error) || !there(fx, data == NULL ? FOLDER : "Unsorted/x"))
			break;
		memset(fx->events, 0, sizeof(fx->events));
		move_file(fx, artist, "Away");
		run_moves(fx);
		run_moves(fx);
		if (there(fx, artist)) {
			g_autofree gchar *line = line_of(fx);

			g_error("%s: a folder was made at the old place: %s", where, line);
		}
		move_file(fx, "Away", artist);
		run_moves(fx);
		run_moves(fx);
		assert_all_back(fx, before, where);
		scan(fx);
	}
	g_test_message("%u points", skip);
	g_assert_cmpuint(skip, >, 3);
}

/* The album's folder, at its new name, is deleted; a person makes one of that
 * name for other files, and the disk gives it the same inode. */
static void
test_folder_inode_reused(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = g_build_filename(fx->disk, "music", TO, NULL);
	g_autofree gchar *statement = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *names = NULL;
	struct stat st;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "before-record", 0);
	move_file(fx, TO, "Elsewhere/x");
	run_moves(fx);
	assert_moves(fx, "part_moved folder_lost");
	put_file(fx, TO "/theirs.mp3", "another rip");
	g_assert_cmpint(lstat(path, &st), ==, 0);
	statement = g_strdup_printf("UPDATE music_move_file SET inode = %" G_GUINT64_FORMAT " WHERE kind = 'album'", (guint64)st.st_ino);
	sql(fx, statement);
	run_moves(fx);
	run_moves(fx);
	line = line_of(fx);
	names = disk_text(fx, TRUE);
	if (!there(fx, TO "/theirs.mp3"))
		g_error("%s\n%s", line, names);
}

/* An album whose song's names are taken: the disk is away a few times. */
static void
test_history_once(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 0);
	put_file(fx, FOLDER "/01.mp3", "another's");
	{
		g_autofree gchar *to = axis_test_db_query(fx->t->db, "SELECT '" FOLDER "/' || name_to FROM music_move_file WHERE"
			" name_from = '01.mp3'");

		put_file(fx, to, "another's too");
	}
	run_moves(fx);
	assert_moves(fx, "part_moved name_taken");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE kind = 'renamed'");
	for (i = 0; i < 3; i++) {
		take_disk(fx);
		run_moves(fx);
		give_disk(fx);
		run_moves(fx);
	}
	assert_moves(fx, "part_moved name_taken");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE kind = 'renamed'");
}

/* Every move is made and recorded, the emptied folder is gone, and the disk goes
 * away while a person stops the run. */
static void
test_tidying_stop(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *names = NULL;
	gboolean stopped = FALSE;
	guint i;

	an_album_of_discs(fx);
	(void)say_yes(fx);
	run_ends_at(fx, data == NULL ? "recorded" : "removed", 0);
	take_disk(fx);
	g_assert_true(axis_music_move_stop(fx->music, 0, "alice", &stopped, &error));
	g_assert_no_error(error);
	for (i = 0; i < 4; i++)
		run_moves(fx);
	give_disk(fx);
	for (i = 0; i < 3; i++)
		run_moves(fx);
	line = line_of(fx);
	names = disk_text(fx, TRUE);
	g_test_message("%s\n%s", line, names);
	assert_index(fx);
	if (!g_str_has_prefix(line, "moved") && !g_str_has_prefix(line, "put_back"))
		g_error("%s\n%s", line, names);
}

/* What the album left is something else by the time of the undo. */
static void
test_undo_parent_is_other(Fixture *fx, gconstpointer data)
{
	const gboolean nested = g_strcmp0(data, "nested") == 0;
	const gchar *top = nested ? "Crates" : "Unsorted";
	g_autofree gchar *whole = g_build_filename(fx->disk, "music", top, NULL);
	g_autofree gchar *other = g_build_filename(fx->disk, "music", "Other", NULL);
	g_autofree gchar *line = NULL;
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	gint64 id = 0;
	gint64 run;

	an_album_in(fx, nested ? "Crates/Unsorted/x" : "Unsorted/x");
	run = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	if (there(fx, top))
		remove_folder(fx, top);
	g_assert_cmpint(g_mkdir(other, 0755), ==, 0);
	if (g_strcmp0(data, "file") == 0)
		put_file(fx, top, "a file");
	else
		g_assert_cmpint(symlink("Other", whole), ==, 0);
	g_assert_true(axis_music_move_undo_look(fx->music, run, 0, &undo, &error));
	g_assert_true(axis_music_move_undo_confirm(fx->music, run, 0, undo.digest, "alice", &id, &error));
	g_assert_no_error(error);
	run_moves(fx);
	line = line_of(fx);
	g_test_message("%s", line);
	/* (Nothing went through the link, and every song has the name it had.) */
	g_assert_cmpint(g_rmdir(other), ==, 0);
	g_assert_true(there(fx, FOLDER "/01 - Lantern Song.mp3") && there(fx, FOLDER "/02 - Paper Harbour.mp3") &&
		there(fx, FOLDER "/03 - Quiet Engine.mp3"));
	assert_index(fx);
}

/* Two albums go back into one folder, and Axis ends at every point of it. */
static void
test_undo_two_crash(Fixture *fx, gconstpointer data)
{
	static const gchar *const points[] = { "checked", "begun", "going", "made", "moved", "noted", "before-record", "recorded",
		"removed", "told" };
	g_autofree gchar *before = NULL;
	guint crashes = 0;
	guint p;
	guint skip;

	(void)data;
	an_album_in(fx, "Unsorted/x");
	second_album(fx, "Unsorted/y", "Paper Tides");
	before = disk_text(fx, TRUE);
	for (p = 0; p < G_N_ELEMENTS(points); p++) {
		for (skip = 0; ; skip++) {
			g_autoptr(GError) error = NULL;
			g_autofree gchar *where = g_strdup_printf("%s %u", points[p], skip);
			g_auto(AxisMusicMoveUndo) undo = { 0 };
			gboolean ended;
			gint64 id = 0;
			const gint64 run = say_yes(fx);

			run_moves(fx);
			assert_moves(fx, "moved");
			g_assert_true(axis_music_move_undo_look(fx->music, run, 0, &undo, &error));
			g_assert_true(axis_music_move_undo_confirm(fx->music, run, 0, undo.digest, "alice", &id, &error));
			g_assert_no_error(error);
			sql(fx, "UPDATE music_move_album SET try_at = NULL");
			at(fx, points[p], NULL, NULL, skip, TRUE);
			ended = !axis_music_move_run(fx->music, NULL, 0, &error);
			memset(fx->events, 0, sizeof(fx->events));
			run_moves(fx);
			assert_all_back(fx, before, where);
			assert_index(fx);
			crashes += ended ? 1 : 0;
			if (!ended)
				break;
		}
	}
	g_assert_cmpuint(crashes, >, 20);
}

/* Three albums go back, and the song of the middle one went after the yes. */
static void
test_undo_middle_lost(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	g_autofree gchar *path = NULL;
	g_autofree gchar *states = NULL;
	g_autofree gchar *names = NULL;
	gint64 id = 0;
	gint64 run;

	(void)data;
	an_album_in(fx, "Unsorted/x");
	second_album(fx, "Unsorted/y", "Paper Tides");
	third_album(fx, "Unsorted/z", "Glass Orchard");
	run = say_yes(fx);
	run_moves(fx);
	path = axis_test_db_query(fx->t->db, "SELECT f.rel_path FROM library_file f JOIN music_move_file m ON m.library_file_id ="
		" f.id JOIN music_move_album a ON a.id = m.move_album_id WHERE a.place = 1");
	g_assert_true(axis_music_move_undo_look(fx->music, run, 0, &undo, &error));
	g_assert_true(axis_music_move_undo_confirm(fx->music, run, 0, undo.digest, "alice", &id, &error));
	g_assert_no_error(error);
	move_file(fx, path, "Elsewhere/song.mp3");
	run_moves(fx);
	states = axis_test_db_query(fx->t->db, "SELECT string_agg(concat_ws(' ', state, reason, said), ' | ' ORDER BY place) FROM"
		" music_move_album WHERE undo_of IS NOT NULL");
	names = disk_text(fx, TRUE);
	g_test_message("%s\n%s", states, names);
	if (!there(fx, "Unsorted/x/01.mp3") || !there(fx, "Unsorted/z/01.mp3") || !there(fx, "Elsewhere/song.mp3") ||
	    strstr(names, ".axis-") != NULL)
		g_error("%s\n%s", states, names);
}

/* An album renamed whole once, and in part by a second run: one song is gone, and
 * another is at a temporary name, both its names taken.  The person undoes the
 * first run.  Axis still knows the song that is at a temporary name, and gives it
 * a name once one is free. */
static void
test_hidden_part(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) left = NULL;
	g_auto(AxisMusicMoveUndo) undo = { 0 };
	g_autofree gchar *first = NULL;
	g_autofree gchar *from = NULL;
	g_autofree gchar *to = NULL;
	g_autofree gchar *third = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *names = NULL;
	gint64 id = 0;
	gint64 run;

	(void)data;
	an_album_with_all(fx);
	run = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	first = axis_test_db_query(fx->t->db, "SELECT rel_path FROM library_file WHERE rel_path LIKE '%%/01 - %%'");
	third = axis_test_db_query(fx->t->db, "SELECT rel_path FROM library_file WHERE rel_path LIKE '%%/03 - %%'");
	/* (Other files' names, so that a second run renames the songs again.) */
	sql(fx, "UPDATE meta_music_track SET title = title || ' Again'");
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	from = axis_test_db_query(fx->t->db, "SELECT '" TO "/' || name_from FROM music_move_file WHERE kind = 'song' AND at_name = 'temp'"
		" ORDER BY id DESC LIMIT 1");
	to = axis_test_db_query(fx->t->db, "SELECT '" TO "/' || name_to FROM music_move_file WHERE kind = 'song' AND at_name = 'temp'"
		" ORDER BY id DESC LIMIT 1");
	put_file(fx, from, "another's");
	put_file(fx, to, "another's too");
	move_file(fx, third, "Elsewhere/03.mp3");
	run_moves(fx);
	line = line_of(fx);
	g_test_message("the second run: %s", line);
	names = disk_text(fx, TRUE);
	g_assert_nonnull(strstr(names, ".axis-partial-"));
	g_assert_true(axis_music_move_undo_look(fx->music, run, 0, &undo, &error));
	g_assert_no_error(error);
	g_test_message("the undo can: %u", undo.can);
	/* (Song 1 can still be put right: other work waits for the album.) */
	g_assert_true(is_in_hand(fx));
	g_assert_true(axis_music_move_undo_confirm(fx->music, run, 0, undo.digest, "alice", &id, &error));
	g_assert_no_error(error);
	run_moves(fx);
	g_clear_pointer(&line, g_free);
	line = axis_test_db_query(fx->t->db, "SELECT string_agg(concat_ws(' ', id, undo_of, state, reason, said), ' | ' ORDER BY id)"
		" FROM music_move_album");
	g_assert_true(axis_library_renames_list(fx->t->pool, NULL, 0, AXIS_LIBRARY_RENAMES_OPEN, &left, &error));
	g_assert_no_error(error);
	g_clear_pointer(&names, g_free);
	names = disk_text(fx, TRUE);
	if (strstr(names, ".axis-partial-") != NULL && left->len == 0)
		g_error("Axis looks for no album now, and a song is at a temporary name: %s\n%s", line, names);
	/* The undo of the first run has the other songs alone; and song 1, which it
	 * does not have, gets its name once that is free. */
	sql(fx, "UPDATE music_move_album SET state = 'moved', ended_at = now(), reason = NULL WHERE undo_of IS NOT NULL");
	sql(fx, "UPDATE music_move_file SET at_name = 'lost', note = 'stays' WHERE name_to = '01.mp3' AND move_album_id ="
		" (SELECT max(id) FROM music_move_album)");
	g_assert_cmpint(open_count(fx), ==, 1);
	move_file(fx, from, "Elsewhere/theirs");
	run_moves(fx);
	g_assert_true(there(fx, from));
	g_free(names);
	names = disk_text(fx, TRUE);
	g_assert_null(strstr(names, ".axis-partial-"));
}

/* A folder on a disk that works can never be read again: a person can still take
 * the library folder or the disk out of Axis. */
static void
test_unreadable(Fixture *fx, gconstpointer data)
{
	const gint64 volume = axis_test_library_n(fx->t, "SELECT volume_id FROM library_root WHERE id = %" G_GINT64_FORMAT,
		fx->root_id);
	g_autoptr(GError) error = NULL;
	g_autoptr(GError) disk_error = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *artist = NULL;
	gboolean stopped = FALSE;
	gboolean root;
	gboolean disk;
	guint i;

	(void)data;
	if (geteuid() == 0) {
		g_test_skip("the superuser reads every folder");
		return;
	}
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	hide_artist(fx);
	g_assert_true(axis_music_move_stop(fx->music, 0, "alice", &stopped, &error));
	for (i = 0; i < 2; i++)
		run_moves(fx);
	/* (Not before the last try.) */
	g_assert_true(is_in_hand(fx));
	g_assert_false(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, NULL, &error));
	g_clear_error(&error);
	for (i = 0; i < 3; i++)
		run_moves(fx);
	line = axis_test_db_query(fx->t->db, "SELECT concat_ws(' ', state, reason, waits_for) FROM music_move_album");
	assert_q(fx, "temp temp from", "SELECT string_agg(at_name, ' ' ORDER BY place) FROM music_move_file WHERE kind = 'song'");
	g_assert_cmpint(open_count(fx), ==, 1);
	g_assert_false(is_in_hand(fx));
	if (data != NULL) {
		if (!axis_music_remove(fx->music, the_album(fx), "alice", &error))
			g_error("the album: %s", error->message);
		artist = g_path_get_dirname(fx->folder);
		g_assert_cmpint(g_chmod(artist, 0755), ==, 0);
		g_assert_true(there(fx, FOLDER "/03.mp3"));
		return;
	}
	g_assert_false(axis_storage_remove_root(fx->t->storage, fx->root_id, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	disk = axis_storage_remove_volume_told(fx->t->storage, volume, FALSE, TRUE, NULL, &disk_error);
	root = !disk && axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, NULL, &error);
	artist = g_path_get_dirname(fx->folder);
	g_assert_cmpint(g_chmod(artist, 0755), ==, 0);
	if (!disk && !root)
		g_error("%s\nthe folder: %s\nthe disk: %s", line, error->message, disk_error->message);
}

/* While the folder is away, a person gives one of its songs a name of their
 * own, and another its old one. */
static void
test_renamed_by_hand(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *names = NULL;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 2);
	one = axis_test_db_query(fx->t->db, "SELECT 'Elsewhere/x/' || temp_name FROM music_move_file WHERE name_from = '01.mp3'");
	two = axis_test_db_query(fx->t->db, "SELECT 'Elsewhere/x/' || temp_name FROM music_move_file WHERE name_from = '02.mp3'");
	take_folder(fx);
	run_moves(fx);
	move_file(fx, one, "Elsewhere/x/My Lantern.mp3");
	move_file(fx, two, "Elsewhere/x/02.mp3");
	move_file(fx, "Elsewhere/x", FOLDER);
	run_moves(fx);
	run_moves(fx);
	names = disk_text(fx, TRUE);
	line = line_of(fx);
	if (!there(fx, FOLDER "/My Lantern.mp3") || !there(fx, FOLDER "/02.mp3") || !there(fx, FOLDER "/03.mp3") ||
	    strstr(names, ".axis-") != NULL)
		g_error("%s\n%s", line, names);
	/* (The folder is there: that is not what the album says.) */
	if (strstr(line, "folder_lost") != NULL)
		g_error("the folder is there, and the album says: %s", line);
}

static gchar *
every_row(Fixture *fx)
{
	return axis_test_db_query(fx->t->db, "SELECT md5(string_agg(x, '|' ORDER BY x)) FROM ("
		"SELECT 'l' || l::text AS x FROM library_file l UNION ALL SELECT 'f' || f::text FROM music_file f"
		" UNION ALL SELECT 'a' || a::text FROM music_album a UNION ALL SELECT 'd' || d::text FROM music_disk_unit d"
		" UNION ALL SELECT 'm' || m::text FROM music_move_album m UNION ALL SELECT 't' || t::text FROM music_move_file t"
		" UNION ALL SELECT 'p' || p::text FROM music_move_plan p UNION ALL SELECT 'e' || e::text FROM music_event e"
		" UNION ALL SELECT 'r' || r::text FROM library_root r UNION ALL SELECT 'j' || j::text FROM job j"
		" UNION ALL SELECT 'n' || n::text FROM compat_notify n UNION ALL SELECT 's' || s::text FROM music_artist_folder s) q");
}

/* The switch was never on, and there is a plan: what comes with the schedule
 * changes no row and no name, and neither does the job itself. */
static void
test_never_on(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *disk = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *disk_after = NULL;
	g_autofree gchar *rows_after = NULL;
	gint64 plan = 0;
	guint i;

	(void)data;
	an_album(fx);
	g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALL, 0, "alice", &plan, &error));
	g_assert_true(axis_music_move_plan_make(fx->music, NULL, plan, &error));
	g_assert_no_error(error);
	disk = disk_text(fx, TRUE);
	rows = every_row(fx);
	for (i = 0; i < 3; i++) {
		g_assert_true(axis_music_move_wake(fx->music, &error));
		g_assert_no_error(error);
		g_assert_true(axis_music_move_run(fx->music, NULL, 0, &error));
		g_assert_no_error(error);
	}
	disk_after = disk_text(fx, TRUE);
	rows_after = every_row(fx);
	g_assert_cmpstr(disk_after, ==, disk);
	g_assert_cmpstr(rows_after, ==, rows);
	g_assert_cmpint(open_count(fx), ==, 0);
}

/* The migration on a database that has a plan from before it. */
static void
test_waits_migration(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *file = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *after = NULL;
	g_autoptr(GError) error = NULL;
	gint64 plan = 0;

	(void)data;
	an_album(fx);
	g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALL, 0, "alice", &plan, &error));
	g_assert_true(axis_music_move_plan_make(fx->music, NULL, plan, &error));
	g_assert_no_error(error);
	sql(fx, "ALTER TABLE music_move_album DROP COLUMN waits_for");
	rows = axis_test_db_query(fx->t->db, "SELECT count(*) || md5(string_agg((to_jsonb(a) - 'waits_for')::text, '|' ORDER BY id))"
		" FROM music_move_album a");
	g_assert_true(g_file_get_contents("data/migrations/20261231015435_music_move_waits.sql", &file, NULL, &error));
	g_assert_no_error(error);
	sql(fx, file);
	after = axis_test_db_query(fx->t->db, "SELECT count(*) || md5(string_agg((to_jsonb(a) - 'waits_for')::text, '|' ORDER BY id))"
		" FROM music_move_album a");
	g_assert_cmpstr(after, ==, rows);
	g_assert_true(g_str_has_prefix(rows, "1"));
	assert_q(fx, "0", "SELECT count(waits_for) FROM music_move_album");
}

/* A tag editor writes a song by a new file that it renames over the old one,
 * while the song is at its new name and Axis is not running. */
static void
test_song_replaced(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *line = NULL;
	g_autofree gchar *names = NULL;
	guint i;

	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "before-record", 0);
	put_file(fx, "Elsewhere/new", "the song with a rating in it");
	move_file(fx, "Elsewhere/new", TO "/01 - Lantern Song.mp3");
	for (i = 0; i < 3; i++)
		run_moves(fx);
	line = line_of(fx);
	names = disk_text(fx, TRUE);
	g_test_message("%s\n%s", line, names);
	if (strstr(names, ".axis-partial-") != NULL)
		g_error("%s\n%s", line, names);
	g_assert_cmpint(open_count(fx), ==, 0);
}

/* A program writes into a song between the proof and the record. */
static void
write_a_rating(Fixture *fx)
{
	g_autofree gchar *path = g_build_filename(fx->disk, "music", TO, "01 - Lantern Song.mp3", NULL);
	FILE *file = fopen(path, "ab");

	g_assert_nonnull(file);
	g_assert_cmpint(fputs("a rating", file), >=, 0);
	g_assert_cmpint(fclose(file), ==, 0);
}

static void
test_written_late(Fixture *fx, gconstpointer data)
{
	(void)data;
	an_album_with_all(fx);
	(void)say_yes(fx);
	at(fx, "before-record", NULL, write_a_rating, 0, FALSE);
	run_moves(fx);
	assert_moves(fx, "moved");
	scan(fx);
	assert_index(fx);
	assert_q(fx, "3 3", "SELECT count(*) || ' ' || count(DISTINCT m.id) FROM music_file m JOIN library_file f ON f.id = m.file_id"
		" WHERE f.state = 'present'");
}

/* The same folder can be read again for a moment, so that Axis begins to put the
 * album back, and then not: the run is over, and nothing is left to stop. */
static void
test_unreadable_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *artist = NULL;
	gboolean stopped = FALSE;
	guint i;

	(void)data;
	if (geteuid() == 0) {
		g_test_skip("the superuser reads every folder");
		return;
	}
	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	hide_artist(fx);
	g_assert_true(axis_music_move_stop(fx->music, 0, "alice", &stopped, &error));
	for (i = 0; i < 5; i++)
		run_moves(fx);
	assert_q(fx, "part_moved", "SELECT state FROM music_move_album");
	artist = g_path_get_dirname(fx->folder);
	g_assert_cmpint(g_chmod(artist, 0755), ==, 0);
	at(fx, "going-back", NULL, hide_artist, 0, FALSE);
	for (i = 0; i < 6; i++)
		run_moves(fx);
	line = axis_test_db_query(fx->t->db, "SELECT concat_ws(' ', a.state, a.reason, a.waits_for, r.state) FROM music_move_album a"
		" JOIN music_move_run r ON r.id = a.run_id");
	g_assert_cmpint(g_chmod(artist, 0755), ==, 0);
	if (!g_str_has_prefix(line, "part_moved"))
		g_error("%s", line);
}

/* Both names of a song were taken, and one is free: Axis ends at each point of the
 * look that finds that, and the song has its name and its row in the end. */
static void
test_free_name_crash(Fixture *fx, gconstpointer data)
{
	static const gchar *const points[] = { "claimed", "locating", "located", "going-back", "going", "moved", "noted",
		"before-record", "recorded" };
	g_autofree gchar *before = NULL;
	guint crashes = 0;
	guint p;
	guint skip;

	(void)data;
	an_album_with_all(fx);
	before = disk_text(fx, TRUE);
	for (p = 0; p < G_N_ELEMENTS(points); p++) {
		for (skip = 0; ; skip++) {
			g_autoptr(GError) error = NULL;
			g_autofree gchar *where = g_strdup_printf("%s %u", points[p], skip);
			gboolean ended;

			(void)say_yes(fx);
			run_ends_at(fx, "noted", 0);
			put_file(fx, FOLDER "/01.mp3", "another's");
			put_file(fx, FOLDER "/01 - Lantern Song.mp3", "another's too");
			run_moves(fx);
			assert_moves(fx, "part_moved name_taken");
			{
				g_autofree gchar *one = g_build_filename(fx->folder, "01.mp3", NULL);
				g_autofree gchar *two = g_build_filename(fx->folder, "01 - Lantern Song.mp3", NULL);

				g_assert_cmpint(g_unlink(one), ==, 0);
				g_assert_cmpint(g_unlink(two), ==, 0);
			}
			sql(fx, "UPDATE music_move_album SET try_at = NULL");
			at(fx, points[p], NULL, NULL, skip, TRUE);
			ended = !axis_music_move_run(fx->music, NULL, 0, &error);
			memset(fx->events, 0, sizeof(fx->events));
			run_moves(fx);
			assert_q(fx, "put_back", "SELECT state FROM music_move_album ORDER BY id DESC LIMIT 1");
			assert_all_back(fx, before, where);
			assert_index(fx);
			crashes += ended ? 1 : 0;
			scan(fx);
			if (!ended)
				break;
		}
	}
	g_assert_cmpuint(crashes, >, 6);
}

/* An hourly look that finds everything as it was flushes no disk and records
 * nothing: neither of a folder that is gone, nor of a song whose names stay
 * taken, nor after a scan. */
static void
test_quiet_look(Fixture *fx, gconstpointer data)
{
	guint i;

	an_album_with_all(fx);
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 0);
	if (data == NULL) {
		take_folder(fx);
	} else {
		put_file(fx, FOLDER "/01.mp3", "another's");
		put_file(fx, FOLDER "/01 - Lantern Song.mp3", "another's too");
	}
	run_moves(fx);
	fx->flushes = 0;
	for (i = 0; i < 3; i++) {
		run_moves(fx);
		g_assert_null(strstr(fx->points->str, "before-record"));
		assert_q(fx, "t", "SELECT try_at > now() + interval '50 minutes' FROM music_move_album");
	}
	g_assert_cmpint(fx->flushes, ==, 0);
	g_assert_cmpint(open_count(fx), ==, 1);
}

/* A song goes after the yes to an undo: the undo leaves that one, and the album's
 * others go back. */
static void
test_undo_song_gone(Fixture *fx, gconstpointer data)
{
	gint64 run;

	(void)data;
	an_album_with_all(fx);
	run = say_yes(fx);
	run_moves(fx);
	assert_moves(fx, "moved");
	say_undo(fx, run);
	move_file(fx, TO "/02 - Paper Harbour.mp3", "Elsewhere/song.mp3");
	run_moves(fx);
	assert_moves(fx, "moved");
	g_assert_true(there(fx, FOLDER "/01.mp3"));
	g_assert_true(there(fx, FOLDER "/03.mp3"));
	g_assert_true(there(fx, FOLDER "/cover.jpg"));
	g_assert_true(there(fx, "Elsewhere/song.mp3"));
	g_assert_false(there(fx, TO));
	assert_q(fx, "stays", "SELECT note FROM music_move_file WHERE name_to = '02.mp3' AND at_name = 'lost'");
	g_assert_cmpint(open_count(fx), ==, 0);
}

/* Fix tags comes to an album that is renamed in part, and waits; the name is
 * freed before its last try.  Every song is written then.  (With @data: its undo
 * is left out for good, and a person asks for it again once the names are
 * right: every original goes back.) */
static void
test_tags_after_part(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	guint i;

	an_album_with_all(fx);
	before = disk_text(fx, FALSE);
	plan(fx);
	confirm(fx, NULL);
	if (data != NULL) {
		run_tags(fx);
		assert_tags(fx, "written");
		undo_tags(fx);
	}
	sql(fx, "UPDATE music_tag_undo SET state = 'stopped', ended_at = now()");
	sql(fx, "UPDATE music_tag_run SET state = 'stopped', ended_at = now() WHERE state IN ('waiting', 'running')");
	sql(fx, "UPDATE music_tag_album SET undo_over = now() WHERE undo_id IS NOT NULL");
	(void)say_yes(fx);
	run_ends_at(fx, "noted", 1);
	put_file(fx, FOLDER "/01.mp3", "another's");
	put_file(fx, FOLDER "/01 - Lantern Song.mp3", "another's too");
	run_moves(fx);
	assert_moves(fx, "part_moved name_taken");
	if (data != NULL)
		sql(fx, "UPDATE music_tag_undo SET state = 'waiting', ended_at = NULL;"
			"UPDATE music_tag_album SET undo_over = NULL WHERE undo_id IS NOT NULL");
	else
		sql(fx, "UPDATE music_tag_run SET state = 'waiting', ended_at = NULL");
	for (i = 0; i < (data != NULL ? 4 : 2); i++)
		run_tags(fx);
	move_file(fx, FOLDER "/01.mp3", "Elsewhere/a");
	move_file(fx, FOLDER "/01 - Lantern Song.mp3", "Elsewhere/b");
	run_moves(fx);
	assert_q(fx, "put_back", "SELECT state FROM music_move_album");
	if (data != NULL)
		undo_tags(fx);
	run_tags(fx);
	run_tags(fx);
	assert_tags(fx, data != NULL ? "undone" : "written");
	if (data == NULL) {
		assert_q(fx, "3 settled", "SELECT string_agg(n || ' ' || step, ', ') FROM (SELECT step, count(*) AS n FROM music_tag_file GROUP BY step) q");
		return;
	}
	after = disk_text(fx, FALSE);
	for (i = 0; i < 1; i++) {
		g_auto(GStrv) lines = g_strsplit(before, "\n", -1);
		guint k;

		for (k = 0; lines[k] != NULL; k++) {
			if (strstr(after, lines[k]) == NULL)
				g_error("not back: %s\n%s", lines[k], after);
		}
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo", Fixture, NULL, test_there_and_back);
	AXIS_TEST_ADD_DB_CASE("/music/rename/made-folders-removed", Fixture, NULL, test_folders);
	AXIS_TEST_ADD_DB_CASE("/music/rename/crash-everywhere", Fixture, NULL, test_crash_everywhere);
	AXIS_TEST_ADD_DB_CASE("/music/rename/crash-everywhere-folders", Fixture, "discs", test_crash_everywhere);
	AXIS_TEST_ADD_DB_CASE("/music/rename/error-puts-back", Fixture, NULL, test_error_puts_back);
	AXIS_TEST_ADD_DB_CASE("/music/rename/put-back-name-taken", Fixture, NULL, test_put_back_name_taken);
	AXIS_TEST_ADD_DB_CASE("/music/rename/stuck-temp-retried-while-off", Fixture, "temp", test_put_back_name_taken);
	AXIS_TEST_ADD_DB_CASE("/music/rename/swapped-numbers", Fixture, NULL, test_swapped_numbers);
	AXIS_TEST_ADD_DB_CASE("/music/rename/no-noreplace-left", Fixture, NULL, test_no_noreplace);
	AXIS_TEST_ADD_DB_CASE("/music/rename/file-added-since", Fixture, NULL, test_changed_since);
	AXIS_TEST_ADD_DB_CASE("/music/rename/title-changed-since", Fixture, "title", test_changed_since);
	AXIS_TEST_ADD_DB_CASE("/music/rename/crash-ahead-move-lost", Fixture, NULL, test_ahead_move_lost);
	AXIS_TEST_ADD_DB_CASE("/music/rename/crash-file-lost", Fixture, NULL, test_file_lost);
	AXIS_TEST_ADD_DB_CASE("/music/rename/inode-reused", Fixture, "inode", test_file_lost);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-lost", Fixture, NULL, test_folder_lost);
	AXIS_TEST_ADD_DB_CASE("/music/rename/not-recorded", Fixture, NULL, test_not_recorded);
	AXIS_TEST_ADD_DB_CASE("/music/rename/flush-before-record", Fixture, NULL, test_flush);
	AXIS_TEST_ADD_DB_CASE("/music/rename/keeps-song-row", Fixture, NULL, test_scanned_between);
	AXIS_TEST_ADD_DB_CASE("/music/rename/only-at-a-yes", Fixture, NULL, test_may_not);
	AXIS_TEST_ADD_DB_CASE("/music/rename/stop", Fixture, NULL, test_stop);
	AXIS_TEST_ADD_DB_CASE("/music/rename/waits-for-others", Fixture, NULL, test_waits);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-part", Fixture, NULL, test_undo_part);
	AXIS_TEST_ADD_DB_CASE("/music/rename/scan-lock", Fixture, NULL, test_scan_lock);
	AXIS_TEST_ADD_DB_CASE("/music/rename/disk-away", Fixture, NULL, test_disk_away);
	AXIS_TEST_ADD_DB_CASE("/music/rename/disk-away-at-stop", Fixture, "stop", test_disk_away);
	AXIS_TEST_ADD_DB_CASE("/music/rename/servers-told-once", Fixture, NULL, test_servers_told);
	AXIS_TEST_ADD_DB_CASE("/music/rename/read-only-since", Fixture, NULL, test_read_only_since);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-read-only-since", Fixture, NULL, test_undo_read_only_since);
	AXIS_TEST_ADD_DB_CASE("/music/rename/put-back-lookalike", Fixture, NULL, test_put_back_lookalike);
	AXIS_TEST_ADD_DB_CASE("/music/rename/disk-away-going-back", Fixture, NULL, test_disk_away_going_back);
	AXIS_TEST_ADD_DB_CASE("/music/rename/taken-since", Fixture, NULL, test_taken_since);
	AXIS_TEST_ADD_DB_CASE("/music/rename/waits-for-import", Fixture, NULL, test_import);
	AXIS_TEST_ADD_DB_CASE("/music/rename/waits-for-import-late", Fixture, "late", test_import);
	AXIS_TEST_ADD_DB_CASE("/music/rename/disc-folder-made-since", Fixture, NULL, test_disc_folder);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-swapped", Fixture, NULL, test_folder_swapped);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-after-another", Fixture, NULL, test_undo_after_another);
	AXIS_TEST_ADD_DB_CASE("/music/rename/waits-for-tags", Fixture, NULL, test_waits_for_tags);
	AXIS_TEST_ADD_DB_CASE("/music/rename/waits-for-tags-undo", Fixture, "undo", test_waits_for_tags);
	AXIS_TEST_ADD_DB_CASE("/music/rename/rescan-order", Fixture, NULL, test_rescan_order);
	AXIS_TEST_ADD_DB_CASE("/music/fix/waits-for-rename", Fixture, NULL, test_tags_wait);
	AXIS_TEST_ADD_DB_CASE("/music/fix/not-for-ever-for-rename", Fixture, NULL, test_tags_not_for_ever);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-not-for-ever-for-rename", Fixture, "undo", test_tags_not_for_ever);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-waits-for-rename", Fixture, "undo", test_tags_wait);
	AXIS_TEST_ADD_DB_CASE("/music/fix/originals-of-a-renamed-album", Fixture, NULL, test_originals);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-after-tags-undo", Fixture, NULL, test_two_undos);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-after-rename-undo", Fixture, "names first", test_two_undos);
	AXIS_TEST_ADD_DB_CASE("/music/rename/press-to-folder", Fixture, NULL, test_press);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-press-to-folder", Fixture, "undo", test_press);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-away-crash", Fixture, NULL, test_folder_away);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-away-live", Fixture, "live", test_folder_away);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-of-discs-away", Fixture, NULL, test_discs_away);
	AXIS_TEST_ADD_DB_CASE("/music/rename/cannot-look", Fixture, NULL, test_cannot_look);
	AXIS_TEST_ADD_DB_CASE("/music/rename/disk-away-at-look", Fixture, "disk", test_cannot_look);
	AXIS_TEST_ADD_DB_CASE("/music/rename/lost-crash", Fixture, NULL, test_lost_crash);
	AXIS_TEST_ADD_DB_CASE("/music/rename/lost-crash-located", Fixture, "located", test_lost_crash);
	AXIS_TEST_ADD_DB_CASE("/music/rename/lost-crash-disk-away", Fixture, "away", test_lost_crash);
	AXIS_TEST_ADD_DB_CASE("/music/rename/temp-lost-and-back", Fixture, NULL, test_temp_lost);
	AXIS_TEST_ADD_DB_CASE("/music/rename/proved-before-record", Fixture, NULL, test_proved_before_record);
	AXIS_TEST_ADD_DB_CASE("/music/rename/written-in-place", Fixture, NULL, test_written_in_place);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-two-albums", Fixture, NULL, test_undo_many);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-three-albums", Fixture, "three", test_undo_many);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-nested", Fixture, NULL, test_undo_nested);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-parent-removed", Fixture, NULL, test_undo_parent_removed);
	AXIS_TEST_ADD_DB_CASE("/music/rename/empty-disc-stays", Fixture, NULL, test_not_ours);
	AXIS_TEST_ADD_DB_CASE("/music/rename/crash-disc-made-since", Fixture, "crash", test_not_ours);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-of-links", Fixture, NULL, test_folder_of_links);
	AXIS_TEST_ADD_DB_CASE("/music/rename/row-of-another-file", Fixture, NULL, test_row_in_the_way);
	AXIS_TEST_ADD_DB_CASE("/music/rename/row-of-another-song", Fixture, "song", test_row_in_the_way);
	AXIS_TEST_ADD_DB_CASE("/music/rename/another-file-since", Fixture, NULL, test_another_file_since);
	AXIS_TEST_ADD_DB_CASE("/music/rename/batch-leaves-covered", Fixture, NULL, test_batch_leaves_covered);
	AXIS_TEST_ADD_DB_CASE("/music/rename/state-after-claim", Fixture, NULL, test_state_after_claim);
	AXIS_TEST_ADD_DB_CASE("/music/rename/root-stays", Fixture, NULL, test_root_stays);
	AXIS_TEST_ADD_DB_CASE("/music/rename/root-removed-told", Fixture, NULL, test_root_told);
	AXIS_TEST_ADD_DB_CASE("/music/rename/part-is-told", Fixture, NULL, test_told_the_truth);
	AXIS_TEST_ADD_DB_CASE("/music/rename/hourly-crash", Fixture, NULL, test_hourly_crash);
	AXIS_TEST_ADD_DB_CASE("/music/rename/hourly-crash-located", Fixture, "located", test_hourly_crash);
	AXIS_TEST_ADD_DB_CASE("/music/rename/hourly-crash-located-named", Fixture, "named", test_hourly_crash);
	AXIS_TEST_ADD_DB_CASE("/music/rename/new-folder", Fixture, NULL, test_new_folder);
	AXIS_TEST_ADD_DB_CASE("/music/rename/new-folder-of-artist", Fixture, "artist", test_new_folder);
	AXIS_TEST_ADD_DB_CASE("/music/rename/new-folders-of-discs", Fixture, "discs", test_new_folder);
	AXIS_TEST_ADD_DB_CASE("/music/rename/new-folder-of-copies", Fixture, NULL, test_new_folder_of_others);
	AXIS_TEST_ADD_DB_CASE("/music/rename/new-folder-song-changed", Fixture, "changed", test_new_folder_of_others);
	AXIS_TEST_ADD_DB_CASE("/music/rename/free-name-crash", Fixture, NULL, test_free_name_crash);
	AXIS_TEST_ADD_DB_CASE("/music/rename/quiet-look-folder-away", Fixture, NULL, test_quiet_look);
	AXIS_TEST_ADD_DB_CASE("/music/rename/quiet-look-names-taken", Fixture, "taken", test_quiet_look);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-song-gone-since", Fixture, NULL, test_undo_song_gone);
	AXIS_TEST_ADD_DB_CASE("/music/rename/new-folder-by-hand", Fixture, NULL, test_new_folder_by_hand);
	AXIS_TEST_ADD_DB_CASE("/music/rename/unreadable-again", Fixture, NULL, test_unreadable_again);
	AXIS_TEST_ADD_DB_CASE("/music/rename/artist-away", Fixture, NULL, test_artist_away);
	AXIS_TEST_ADD_DB_CASE("/music/rename/artist-away-emptied", Fixture, "discs", test_artist_away);
	AXIS_TEST_ADD_DB_CASE("/music/rename/folder-inode-reused", Fixture, NULL, test_folder_inode_reused);
	AXIS_TEST_ADD_DB_CASE("/music/rename/history-once", Fixture, NULL, test_history_once);
	AXIS_TEST_ADD_DB_CASE("/music/rename/tidying-stop", Fixture, NULL, test_tidying_stop);
	AXIS_TEST_ADD_DB_CASE("/music/rename/tidying-stop-removed", Fixture, "removed", test_tidying_stop);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-parent-link", Fixture, "link", test_undo_parent_is_other);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-parent-link-nested", Fixture, "nested", test_undo_parent_is_other);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-parent-file", Fixture, "file", test_undo_parent_is_other);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-two-crash", Fixture, NULL, test_undo_two_crash);
	AXIS_TEST_ADD_DB_CASE("/music/rename/undo-middle-lost", Fixture, NULL, test_undo_middle_lost);
	AXIS_TEST_ADD_DB_CASE("/music/rename/hidden-part", Fixture, NULL, test_hidden_part);
	AXIS_TEST_ADD_DB_CASE("/music/rename/unreadable", Fixture, NULL, test_unreadable);
	AXIS_TEST_ADD_DB_CASE("/music/rename/unreadable-album-removed", Fixture, "album", test_unreadable);
	AXIS_TEST_ADD_DB_CASE("/music/rename/renamed-by-hand", Fixture, NULL, test_renamed_by_hand);
	AXIS_TEST_ADD_DB_CASE("/music/rename/never-on", Fixture, NULL, test_never_on);
	AXIS_TEST_ADD_DB_CASE("/music/rename/waits-migration", Fixture, NULL, test_waits_migration);
	AXIS_TEST_ADD_DB_CASE("/music/rename/song-replaced", Fixture, NULL, test_song_replaced);
	AXIS_TEST_ADD_DB_CASE("/music/rename/written-late", Fixture, NULL, test_written_late);
	AXIS_TEST_ADD_DB_CASE("/music/rename/tags-after-part", Fixture, NULL, test_tags_after_part);
	AXIS_TEST_ADD_DB_CASE("/music/rename/tags-undo-again", Fixture, "undo", test_tags_after_part);
	AXIS_TEST_ADD_DB_CASE("/check/database/move-temp-names", Fixture, NULL, test_check);
	return g_test_run();
}
