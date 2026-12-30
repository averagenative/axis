/*
 * test-music-fix-release.c - Fix tags: the originals that it kept go once their
 * period is over, and a run waits for the room that they give back
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (openspec/changes/add-music-module, task 8.8; design.md section 13, Fix tags'
 * originals, and their release, and Room on the disk.)  The album and what
 * its songs' three names hold: axis-test-fix-tags.h.
 */

#include "axis-test-fix-tags.h"

/* ── Helpers ────────────────────────────────────────────────────── */

/* One run of the job. */
static void
release(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gboolean ok;

	g_string_truncate(fx->points, 0);
	ok = axis_music_fix_release(fx->music, NULL, &error);
	g_assert_no_error(error);
	g_assert_true(ok);
}

/* The person's answer for the first album. */
static void
looks_right(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gboolean changed = FALSE;

	g_assert_true(axis_music_fix_looks_right(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
	        &changed, &error));
	g_assert_no_error(error);
	g_assert_true(changed);
}

/* The period of every album is over. */
static void
time_passes(Fixture *fx)
{
	sql(fx, "UPDATE music_tag_file SET original_until = now() - interval '1 minute' WHERE original_until IS NOT NULL");
}

/* The album is written, a person said that it looks right, and its period is
 * over. */
static void
due(Fixture *fx)
{
	ready(fx);
	run_once(fx);
	assert_written(fx);
	looks_right(fx);
	time_passes(fx);
}

/* So many originals may be removed by the cleanup now. */
static void
assert_let_go(
	Fixture     *fx,
	const gchar *expected
){
	assert_q(fx, expected, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after <= now()");
}

/* The cleanup of the recycle folders, as its job runs each hour. */
static void
cleanup(Fixture *fx)
{
	g_autoptr(AxisImport) import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_import_run_cleanup(import, 0, NULL, &error));
	g_assert_no_error(error);
}

/* ── The originals ──────────────────────────────────────────────── */

/*
 * Spec (music): The originals that Fix tags kept go through the recycle folder
 * at the end of their period.  Not before it, not by this job itself, and the
 * song stays what it is.
 */
static void
test_pass(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	ready(fx);
	run_once(fx);
	assert_written(fx);
	/* The first album: held until the person's answer, however long. */
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "0");
	sql(fx, "UPDATE music_tag_file SET original_until = now() + interval '1 hour'");
	looks_right(fx);
	release(fx);
	cleanup(fx);
	assert_let_go(fx, "0");
	assert_names(fx, 1, "W - O");
	/* Whatever the switch says. */
	set_on(fx, "false");
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "3");
	for (i = 1; i <= SONGS; i++)
		assert_names(fx, i, "W - O");
	cleanup(fx);
	for (i = 1; i <= SONGS; i++)
		assert_names(fx, i, "W - -");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'removed'");
	assert_album(fx, "written");
	/* And nothing is left to do. */
	release(fx);
	g_assert_cmpstr(fx->points->str, ==, "");
}

/* What the job finds on the disk for song 1, the other two as they were left. */
typedef struct
{
	const gchar *name;
	const gchar *acts;
	gboolean     scanned;	/* the index knows of it */
	const gchar *let_go;	/* of the three originals */
	const gchar *names;	/* of song 1 after it */
	const gchar *album;
} Found;

static const Found found[] = {
	/* The removal of the temporary name was lost with the power. */
	{ "temp-left", "T", FALSE, "3", "W - O", "written" },
	/* A chmod of the original: read again, and its bytes are the same. */
	{ "original-chmod", "c", FALSE, "3", "W - O", "written" },
	{ "after-reboot", "B", FALSE, "3", "W - O", "written" },
	/* The disk lost the new file: the original comes back, whole. */
	{ "after-reboot-damaged", "dB", FALSE, "0", "O - W+", "part_written damaged" },
	/* The exchange itself was lost with the power. */
	{ "names-changed", "Tx", FALSE, "0", "O - -", "part_written names_changed" },
	/* The original may be the song's only copy. */
	{ "song-gone", "s", FALSE, "2", "- - O", "written" },
	{ "song-replaced-unknown", "X", FALSE, "2", "X - O", "written" },
	{ "song-replaced", "X", TRUE, "3", "X - O", "written" },
	{ "song-replaced-temp-left", "TX", TRUE, "3", "X - O", "written" },
	/* It is in the recycle folder no more: the cleanup says so in its row. */
	{ "original-gone", "r", FALSE, "3", "W - -", "written" },
	/* A program that had it open wrote into it, and took it for the song: it
	 * is the song again. */
	{ "original-changed", "O", FALSE, "0", "O+ - W", "part_written original_written" },
	{ "original-changed-in-place", "o", FALSE, "0", "O+ - W", "part_written original_written" },
	/* A person's tagger wrote into the song: that is the song now. */
	{ "song-edited", "W", FALSE, "3", "W+ - O", "written" },
	{ "song-edited-after-reboot", "WB", FALSE, "3", "W+ - O", "written" }
};

static void
test_found(Fixture *fx, gconstpointer data)
{
	const Found *f = data;
	const gchar *a;

	due(fx);
	for (a = f->acts; *a != '\0'; a++)
		act(fx, *a);
	if (f->scanned) {
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	release(fx);
	assert_names(fx, 1, f->names);
	assert_names(fx, 2, "W - O");
	assert_names(fx, 3, "W - O");
	assert_album(fx, f->album);
	assert_let_go(fx, f->let_go);
	if (g_str_has_prefix(f->album, "part")) {
		/* The others are held for a person's choice. */
		assert_q(fx, "0", "SELECT count(original_until) FROM music_tag_file");
		assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE text LIKE 'Before Axis let go of an original%'");
		release(fx);
		assert_let_go(fx, "0");
	}
	cleanup(fx);
	assert_names(fx, 2, strcmp(f->let_go, "0") == 0 ? "W - O" : "W - -");
}

/* Axis ends between the look at a song and the record: nothing is let go that
 * the next run would not let go again. */
static void
test_crash(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	due(fx);
	at(fx, "releasing", NULL, NULL, 1, TRUE);
	g_assert_false(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_nonnull(error);
	assert_let_go(fx, "1");
	release(fx);
	assert_let_go(fx, "3");
}

/* A person's hold that comes between the look and the record wins. */
static void
hold_all(Fixture *fx)
{
	sql(fx, "UPDATE music_tag_file SET original_until = NULL");
}

static void
test_held_at_last(Fixture *fx, gconstpointer data)
{
	(void)data;
	due(fx);
	at(fx, "releasing", NULL, hold_all, 0, FALSE);
	release(fx);
	assert_let_go(fx, "0");
}

/* The folder has another name since: the song is found by the index, and the
 * original where it was put. */
static void
test_renamed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *moved = g_strdup_printf("%s, renamed", fx->folder);
	g_autofree gchar *song = g_build_filename(moved, "01.mp3", NULL);
	struct stat st;

	due(fx);
	if (data != NULL) {
		act(fx, 'd');
		act(fx, 'B');
	}
	g_assert_cmpint(g_rename(fx->folder, moved), ==, 0);
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	if (axis_test_library_n(fx->t, "SELECT count(*) FROM music_tag_file t JOIN library_file f ON f.id = t.library_file_id"
	        " WHERE f.rel_path LIKE '%%, renamed/%%'") != SONGS)
		g_error("the index does not follow the rename");
	release(fx);
	if (data != NULL) {
		/* The song in its new folder is damaged: its original is found where it
		 * was put, and is the song again. */
		assert_let_go(fx, "0");
		g_assert_cmpint(g_stat(song, &st), ==, 0);
		g_assert_true(st.st_ino == fx->inode[1]);
		assert_album(fx, "part_written damaged");
		return;
	}
	assert_let_go(fx, "3");
	cleanup(fx);
	g_assert_true(g_file_test(song, G_FILE_TEST_EXISTS));
	assert_names(fx, 1, "- - -");
}

/* Its locks are taken: the album is left for the next run, and nothing of it
 * is touched. */
static void
test_busy(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;
	gboolean got = FALSE;

	(void)data;
	due(fx);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_music_moving_try(conn, axis_test_library_n(fx->t, "SELECT id FROM music_album"), &got, &error));
	g_assert_true(got);
	release(fx);
	assert_let_go(fx, "0");
	axis_music_moving_leave(conn, axis_test_library_n(fx->t, "SELECT id FROM music_album"));
	axis_db_pool_release(fx->t->pool, conn);
	release(fx);
	assert_let_go(fx, "3");
}

/* Storage is read-only: nothing is let go, and it is no error. */
static void
test_read_only(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	due(fx);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	release(fx);
	assert_let_go(fx, "0");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	release(fx);
	assert_let_go(fx, "3");
}

/*
 * Spec (music): An album that is removed from Axis leaves no original without an
 * end (finding L10).  Its rows of music_tag_file go with it, so its removal gives
 * each original its period.  One that Axis left for a person has none.
 */
static void
test_album_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gboolean by_hand = data != NULL;

	ready(fx);
	run_once(fx);
	assert_written(fx);
	if (by_hand) {
		/* The rows went some other way: the job finds what nothing names. */
		sql(fx, "DELETE FROM music_tag_run; DELETE FROM music_tag_plan");
		assert_q(fx, "0", "SELECT count(*) FROM music_tag_file");
		release(fx);
		assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE remove_after > now() + interval '23 hours'");
		return;
	}
	sql(fx, "UPDATE music_tag_file SET step = 'stuck' WHERE rel_path LIKE '%/01.mp3'");
	g_assert_true(axis_music_remove(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file");
	assert_q(fx, "2", "SELECT count(*) FROM import_recycle WHERE remove_after > now() + interval '23 hours' AND"
		" remove_after < now() + interval '49 hours'");
	assert_q(fx, "t", "SELECT note LIKE '%for a person to look at%' FROM import_recycle WHERE remove_after IS NULL");
	/* The job keeps to that. */
	release(fx);
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle WHERE remove_after IS NULL");
	sql(fx, "UPDATE import_recycle SET remove_after = now() WHERE remove_after IS NOT NULL");
	cleanup(fx);
	{
		g_autofree gchar *kept = g_build_filename(fx->recycled, "01.mp3", NULL);
		g_autofree gchar *gone = g_build_filename(fx->recycled, "02.mp3", NULL);

		g_assert_true(g_file_test(kept, G_FILE_TEST_EXISTS));
		g_assert_false(g_file_test(gone, G_FILE_TEST_EXISTS));
	}
}

/* An album of a run that is part written keeps its originals for as long as it
 * is; a later run that writes it whole ends that. */
static void
test_part_written(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	run_once(fx);
	assert_written(fx);
	looks_right(fx);
	sql(fx, "UPDATE music_tag_album SET state = 'part_written', reason = 'kept_open'; UPDATE music_tag_file SET"
		" original_until = NULL");
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "0");
	/* The title changed: the album is compared and written again. */
	sql(fx, "UPDATE meta_title SET title = 'Copperfen Days'; UPDATE meta_music_release SET title = 'Copperfen Days'");
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	assert_q(fx, "6", "SELECT count(*) FROM music_tag_file WHERE original_until > now() + interval '23 hours'");
}

/* ── The room ───────────────────────────────────────────────────── */

/* What an earlier run holds on the disk: far more than a disk has. */
#define HELD "INSERT INTO import_recycle (volume_id, original_path, recycle_path, size, inode, how, state, owner_module," \
	" owner_id, owner_items, remove_after) SELECT f.volume_id, 'music/made-up.mp3', '.axis-recycle/made-up.mp3'," \
	" 1000000000000000, 1, 'linked', 'kept', 'music', a.id, '{}', now() + interval '5 hours' FROM library_file f," \
	" music_album a LIMIT 1"
#define WAITS "SELECT concat_ws(' ', state, waits_for) FROM music_tag_run"

/* The run ended its job, wrote nothing, and has one more job for later. */
static void
assert_waits(
	Fixture     *fx,
	const gchar *said,
	const gchar *hours
){
	g_autofree gchar *words = g_strdup_printf("SELECT said LIKE '%s' FROM music_tag_album", said);
	g_autofree gchar *until = g_strdup_printf("SELECT waits_until BETWEEN now() + interval '%s' - interval '2 minutes' AND now()"
		" + interval '%s' FROM music_tag_run", hours, hours);

	assert_q(fx, "waiting room", WAITS);
	assert_q(fx, "t", words);
	assert_q(fx, "t", until);
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'music.tags_run' AND state = 'queued' AND run_at > now()");
	assert_names(fx, 1, "O - -");
	assert_album(fx, "planned");
}

/*
 * Spec (music): A run whose share of the disk is all held waits until an
 * original's period ends, without a job that stands still, and goes on then.
 */
static void
test_share_wait(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	sql(fx, HELD);
	run_once(fx);
	assert_waits(fx, "Fix tags keeps as many originals on Disk one as it may.%", "5 hours");
	assert_q(fx, "f", "SELECT paused FROM music_tag_run_disk");
	/* It is gone, by this pass and the cleanup. */
	sql(fx, "UPDATE import_recycle SET state = 'removed', removed_at = now()");
	sql(fx, "UPDATE music_tag_run_disk SET room = 1000000000");
	later(fx);
	run_once(fx);
	assert_written(fx);
}

/* An import that waits for room on the disk goes first. */
static void
test_import_first(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state, reason, reason_text, dest_volume_id) SELECT 'movies',"
		" 'Made-up Title (2001)', 'dl/Made-up', 'waiting', 'no_space', 'There is no room.', id FROM volume");
	run_once(fx);
	assert_waits(fx, "An import waits for room on Disk one,%", "10 minutes");
	assert_q(fx, "t", "SELECT paused FROM music_tag_run_disk");
	sql(fx, "DELETE FROM import");
	later(fx);
	run_once(fx);
	assert_written(fx);
	assert_q(fx, "f", "SELECT paused FROM music_tag_run_disk");
}

/* Others took the room that the run found when it first came to the disk: what
 * is left is not its own to take. */
static void
test_room_taken(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	sql(fx, "INSERT INTO music_tag_run_disk (run_id, volume_id, room) SELECT r.id, v.id, 1000000000000000 FROM music_tag_run r,"
		" volume v");
	run_once(fx);
	assert_waits(fx, "Disk one needs its room for imports:%", "10 minutes");
	assert_q(fx, "t", "SELECT paused AND room = 1000000000000000 FROM music_tag_run_disk");
	/* Stop ends a run that waits. */
	sql(fx, "UPDATE music_tag_run SET stop_asked = true");
	later(fx);
	run_once(fx);
	assert_q(fx, "stopped", WAITS);
	assert_album(fx, "planned");
}

/* ── Two albums of one run ──────────────────────────────────────── */

#define SECOND_FOLDER ARTIST_FOLDER "/Tidewater Hours (2020)"

/* A second album, "Tidewater Hours", with the same three songs of its own
 * release; a plan of both, and a person's yes to it. */
static void
two_albums(Fixture *fx)
{
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_autofree gchar *folder = g_build_filename(fx->disk, "music", SECOND_FOLDER, NULL);
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(AxisScanResult) scan = NULL;
	g_autoptr(GError) error = NULL;
	gint64 run = 0;
	guint i;

	put_songs(fx, 12);
	make_album(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *from = song_path(fx, i);
		g_autofree gchar *name = g_strdup_printf("0%u.mp3", i);
		g_autofree gchar *to = g_build_filename(folder, name, NULL);
		g_autoptr(GBytes) bytes = bytes_of(from);

		g_assert_true(g_file_set_contents(to, g_bytes_get_data(bytes, NULL), (gssize)g_bytes_get_size(bytes), NULL));
		g_assert_cmpint(g_chmod(to, 0644), ==, 0);
	}
	scan = axis_test_library_scan(fx->t, fx->root_id);
	sql(fx, "INSERT INTO meta_title (kind, provider, provider_id, title, year) VALUES ('album', 'musicbrainz',"
		" '22222222-0000-4000-8000-000000000002', 'Tidewater Hours', 2020);"
		"INSERT INTO meta_music_group (title_id, primary_type, releases_fetched_at, releases_whole) SELECT max(id), 'album',"
		" now(), true FROM meta_title;"
		"INSERT INTO meta_music_credit (title_id, artist_id, position) SELECT (SELECT max(id) FROM meta_title), id, 0 FROM"
		" meta_music_artist;"
		"INSERT INTO meta_music_release (title_id, mbid, title, status, release_date, date_precision, country, barcode, label,"
		" catalogue, media_count, track_count) SELECT max(id), '11111111-0000-4000-8000-000000000002', 'Tidewater Hours',"
		" 'official', date '2020-03-01', 'day', 'GB', '0000000000024', 'Example Records', 'EX 2', 1, 3 FROM meta_title;"
		"INSERT INTO meta_music_medium (release_id, position, format, track_count) SELECT max(id), 1, 'CD', 3 FROM"
		" meta_music_release;"
		"INSERT INTO meta_music_recording (mbid, title, length_ms) SELECT '44444444-0000-4000-8000-00000000001' ||"
		" right(mbid, 1), title, length_ms FROM meta_music_recording;"
		"INSERT INTO meta_music_track (release_id, medium, position, mbid, title, length_ms, recording_id) SELECT (SELECT"
		" max(id) FROM meta_music_release), 1, t.position, '55555555-0000-4000-8000-00000000001' || t.position, t.title,"
		" t.length_ms, c.id FROM meta_music_track t JOIN meta_music_recording c ON c.mbid ="
		" '44444444-0000-4000-8000-00000000001' || t.position;"
		"INSERT INTO music_album (title_id, profile_id, chosen_release_id) SELECT (SELECT max(id) FROM meta_title), (SELECT"
		" min(id) FROM music_profile), (SELECT max(id) FROM meta_music_release);"
		"INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, codec, length_ms, came, sha256) SELECT"
		" (SELECT max(id) FROM music_album), f.id, t.id, t.recording_id, 'mp3', 'mp3', t.length_ms + 40, 'identify',"
		" repeat('a', 64) FROM library_file f JOIN meta_music_track t ON t.position::text = substring(f.rel_path FROM"
		" '0([1-9])[.][a-z0-9]+$') WHERE f.rel_path LIKE '" SECOND_FOLDER "/%' AND t.release_id = (SELECT max(id) FROM"
		" meta_music_release);"
		"INSERT INTO music_disk_file (file_id, size, mtime_sec, mtime_nsec, inode, ok, codec, duration_ms, title, artist,"
		" album_artist, album, track, track_total) SELECT f.id, f.size, f.mtime_sec, f.mtime_nsec, f.inode, true, m.codec,"
		" m.length_ms, t.title, 'Bo Sample', 'Bo Sample', 'Old Album', t.position, 9 FROM music_file m JOIN library_file f"
		" ON f.id = m.file_id JOIN meta_music_track t ON t.id = m.track_id WHERE f.rel_path LIKE '" SECOND_FOLDER "/%';"
		"INSERT INTO music_disk_unit (root_id, path, shown, stamp, kind, files, file_ids, files_read, state, album_id,"
		" title_id, release_id, release_how, release_fits, release_fits_whole) SELECT f.root_id, '" SECOND_FOLDER "', '"
		SECOND_FOLDER "', repeat('1', 64), 'album', count(*), array_agg(f.id), true, 'sure', a.id, a.title_id,"
		" a.chosen_release_id, 'best_fit', ARRAY[a.chosen_release_id], true FROM library_file f, music_album a WHERE f.rel_path"
		" LIKE '" SECOND_FOLDER "/%' AND a.id = (SELECT max(id) FROM music_album) GROUP BY f.root_id, a.id");
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALL, 0, "alice", &fx->plan, &error));
	g_assert_no_error(error);
	for (i = 0; i < 2; i++) {
		const gint64 row = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE state = 'to_compare' ORDER BY id"
			" LIMIT 1");

		g_assert_true(axis_music_fix_compare(fx->music, row, NULL, &error));
		g_assert_no_error(error);
	}
	fx->row = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album ORDER BY place LIMIT 1");
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);

		g_assert_cmpint(g_stat(path, &fx->st[i]), ==, 0);
		fx->inode[i] = fx->st[i].st_ino;
		fx->bytes[i] = bytes_of(path);
	}
	set_on(fx, "true");
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &all, &batch, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(batch.albums, ==, 2);
	g_assert_true(axis_music_fix_run_confirm(fx->music, fx->plan, &all, batch.digest, "alice", &run, &error));
	g_assert_no_error(error);
	/* (The one whose songs the names of the tests are of comes first.) */
	assert_q(fx, "Copperfen Nights", "SELECT t.title FROM music_tag_album a JOIN music_album m ON m.id = a.album_id JOIN"
		" meta_title t ON t.id = m.title_id ORDER BY a.place LIMIT 1");
}

/* The states of the run and of its albums, in their order. */
#define STATES "SELECT concat_ws(' ', (SELECT concat_ws(' ', state, waits_for) FROM music_tag_run), string_agg(state, ' '" \
	" ORDER BY place)) FROM music_tag_album"

/*
 * Spec (music): The room comes back.  The disk's share has room for one of two
 * albums: the first is written, the second waits, and its originals' time ends;
 * this job lets them go, the cleanup removes them, and the second is written.
 */
static void
test_room_comes_back(Fixture *fx, gconstpointer data)
{
	(void)data;
	two_albums(fx);
	/* (A share of half of three albums' room: one and a half.) */
	sql(fx, "INSERT INTO music_tag_run_disk (run_id, volume_id, room) SELECT r.id, v.id, (SELECT sum(size) * 3 / 2 FROM"
		" music_tag_file) FROM music_tag_run r, volume v");
	run_once(fx);
	assert_q(fx, "waiting room written planned", STATES);
	assert_q(fx, "t", "SELECT waits_until > now() + interval '23 hours' FROM music_tag_run");
	/* Looked at before that: it still waits. */
	later(fx);
	run_once(fx);
	assert_q(fx, "waiting room written planned", STATES);
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "3");
	cleanup(fx);
	later(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	assert_names(fx, 1, "W - -");
	/* Each album has its own time: only the second's originals are held. */
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file f JOIN import_recycle c ON c.id = f.recycle_id WHERE c.state ="
		" 'kept' AND f.original_until > now() + interval '23 hours'");
}

/* The originals of one album go at its time, those of the other stay. */
static void
test_each_album(Fixture *fx, gconstpointer data)
{
	(void)data;
	two_albums(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	sql(fx, "UPDATE music_tag_file SET original_until = now() WHERE tag_album_id = (SELECT id FROM music_tag_album ORDER BY"
		" place LIMIT 1)");
	release(fx);
	assert_let_go(fx, "3");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL");
	cleanup(fx);
	assert_names(fx, 1, "W - -");
}

static void
honest(Fixture *fx)
{
	axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_NONE, NULL, NULL);
}

/* A file that fails its proof puts its album back, and the next one of the same
 * disk is written. */
static void
test_writer_error(Fixture *fx, gconstpointer data)
{
	(void)data;
	two_albums(fx);
	axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE, NULL, NULL);
	at(fx, "begun", NULL, honest, 1, FALSE);
	run_once(fx);
	assert_q(fx, "done put_back written", STATES);
	assert_q(fx, "proof_audio", "SELECT reason FROM music_tag_album WHERE state = 'put_back'");
	assert_names(fx, 1, "O - -");
}

/* ── The job ────────────────────────────────────────────────────── */

/* It runs each hour while Music is on, on the queue of the runs. */
static void
test_schedule(void)
{
	const AxisModuleInfo *module = axis_music_get_module();
	const AxisJobHandlerInfo *h;
	const AxisJobScheduleInfo *s;

	for (h = module->job_handlers; h->kind != NULL && strcmp(h->kind, AXIS_MUSIC_FIX_RELEASE_KIND) != 0; h++)
		;
	g_assert_cmpstr(h->queue, ==, AXIS_MUSIC_FIX_TAGS_QUEUE);
	for (s = module->job_schedules; s->name != NULL && strcmp(s->name, AXIS_MUSIC_FIX_RELEASE_SCHEDULE) != 0; s++)
		;
	g_assert_cmpstr(s->kind, ==, AXIS_MUSIC_FIX_RELEASE_KIND);
	g_assert_cmpint(s->interval_seconds, ==, 3600);
}

int
main(int argc, char **argv)
{
	guint i;

	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/music/fix/release-pass-schedule", test_schedule);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass", Fixture, NULL, test_pass);
	for (i = 0; i < G_N_ELEMENTS(found); i++)
		add_case("/music/fix/release-pass-", found[i].name, &found[i], test_found);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-crash", Fixture, NULL, test_crash);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-held-at-last", Fixture, NULL, test_held_at_last);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-after-rename", Fixture, NULL, test_renamed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-after-rename-damaged", Fixture, "damaged", test_renamed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-busy", Fixture, NULL, test_busy);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-read-only", Fixture, NULL, test_read_only);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-album-removed", Fixture, NULL, test_album_removed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-album-forgotten", Fixture, "by hand", test_album_removed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/part-written-held", Fixture, NULL, test_part_written);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-comes-back", Fixture, NULL, test_room_comes_back);
	AXIS_TEST_ADD_DB_CASE("/music/fix/retention-each-album", Fixture, NULL, test_each_album);
	AXIS_TEST_ADD_DB_CASE("/music/fix/writer-error-goes-on", Fixture, NULL, test_writer_error);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-share-wait", Fixture, NULL, test_share_wait);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-paused-for-import", Fixture, NULL, test_import_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-noted-at-go-on", Fixture, NULL, test_room_taken);
	return g_test_run();
}
