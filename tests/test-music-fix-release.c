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
#include "storage/axis-library-renames.h"
#include "storage/axis-storage-error.h"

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
	const gchar *kept;	/* why all of them are, or NULL */
} Found;

static const Found found[] = {
	/* The removal of the temporary name was lost with the power. */
	{ "temp-left", "T", FALSE, "3", "W - O", "written", NULL },
	/* A chmod of the original: read again, and its bytes are the same. */
	{ "original-chmod", "c", FALSE, "3", "W - O", "written", NULL },
	{ "after-reboot", "B", FALSE, "3", "W - O", "written", NULL },
	/* The disk lost the new file: the original comes back, whole. */
	{ "after-reboot-damaged", "dB", FALSE, "0", "O - W+", "part_written damaged", NULL },
	/* The same without a restart: nobody wrote into it, and it is not whole. */
	{ "damaged", "d", FALSE, "0", "W+ - O", "written", "song_damaged" },
	/* The exchange itself was lost with the power. */
	{ "names-changed", "Tx", FALSE, "0", "O - -", "part_written names_changed", NULL },
	/* The original may be the song's only copy. */
	{ "song-gone", "s", FALSE, "0", "- - O", "written", "song_gone" },
	/* Another program's file: its song is the one with the original's audio. */
	{ "song-replaced-unknown", "R", FALSE, "0", "X - O", "written", "song_unknown" },
	{ "song-replaced", "R", TRUE, "3", "X - O", "written", NULL },
	{ "song-replaced-no-song", "X", TRUE, "0", "X - O", "written", "song_changed" },
	{ "song-replaced-temp-left", "TR", TRUE, "3", "X - O", "written", NULL },
	/* The original is proven before the name beside it goes. */
	{ "song-replaced-temp-left-changed", "oTR", TRUE, "0", "X O+ O+", "written", "original_changed" },
	{ "song-replaced-original-changed", "oR", TRUE, "0", "X - O+", "written", "original_changed" },
	/* It is in the recycle folder no more: the cleanup says so in its row. */
	{ "original-gone", "r", FALSE, "3", "W - -", "written", NULL },
	/* Something wrote into the recycle folder: both files stay where they are. */
	{ "original-changed", "O", FALSE, "0", "W - O+", "written", "original_changed" },
	{ "original-changed-in-place", "o", FALSE, "0", "W - O+", "written", "original_changed" },
	{ "original-changed-after-reboot", "oB", FALSE, "0", "W - O+", "written", "original_changed" },
	/* A person's tagger wrote into the song: that is the song now. */
	{ "song-edited", "p", FALSE, "3", "W+ - O", "written", NULL },
	{ "song-edited-after-reboot", "pB", FALSE, "3", "W+ - O", "written", NULL },
	/* And what follows the audio is no tag. */
	{ "song-longer", "W", FALSE, "0", "W+ - O", "written", "song_changed" },
	{ "song-longer-after-reboot", "WB", FALSE, "0", "W+ - O", "written", "song_changed" }
};

#define KEPT_EVENTS "SELECT count(*) FROM music_event WHERE text LIKE 'Axis keeps the originals of this album%'"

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
	assert_q(fx, f->kept, "SELECT string_agg(reason, ' ') FROM music_tag_original");
	if (f->kept != NULL) {
		g_assert_nonnull(axis_music_fix_file_reason_words(f->kept));
		/* Said once, and not looked at again before a day has passed. */
		assert_q(fx, "1", KEPT_EVENTS);
		sql(fx, "UPDATE music_tag_original SET since = now() - interval '2 days'");
		release(fx);
		assert_q(fx, "f", "SELECT looked_at < now() - interval '1 minute' FROM music_tag_original");
		sql(fx, "UPDATE music_tag_original SET looked_at = now() - interval '25 hours'");
		release(fx);
		assert_q(fx, "t", "SELECT looked_at > now() - interval '1 minute' AND since < now() - interval '1 day' FROM"
			" music_tag_original");
		assert_q(fx, "1", KEPT_EVENTS);
		assert_let_go(fx, "0");
	}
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
	at(fx, "releasing", NULL, NULL, 0, TRUE);
	g_assert_false(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_nonnull(error);
	assert_let_go(fx, "0");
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
 * Spec (music): An album that is removed from Axis leaves its originals with what
 * a look at its songs needs, since its rows of music_tag_file go with it.  They
 * go once their time is over and every song is whole, and none before.
 */
static void
test_album_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gboolean by_hand = g_strcmp0(data, "by hand") == 0;
	const gchar *a;

	ready(fx);
	run_once(fx);
	assert_written(fx);
	if (by_hand) {
		/* The rows went some other way: nothing says which songs to look at. */
		sql(fx, "DELETE FROM music_tag_run; DELETE FROM music_tag_plan");
		assert_q(fx, "0", "SELECT count(*) FROM music_tag_file");
		release(fx);
		assert_q(fx, "3", "SELECT count(*) FROM music_tag_original WHERE reason = 'record_gone'");
		assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE remove_after IS NULL");
		return;
	}
	/* (One that Axis left for a person, its names as they should be, or the
	 * original in the song's place.) */
	sql(fx, "UPDATE music_tag_file SET step = 'stuck' WHERE rel_path LIKE '%/01.mp3'");
	for (a = data; a != NULL && *a != '\0'; a++)
		act(fx, *a);
	g_assert_true(axis_music_remove(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file");
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_original WHERE until > now() + interval '23 hours' AND"
		" until < now() + interval '49 hours'");
	release(fx);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE remove_after IS NULL");
	sql(fx, "UPDATE music_tag_original SET until = now()");
	release(fx);
	assert_let_go(fx, data != NULL ? "0" : "3");
	assert_q(fx, data != NULL ? "names_changed" : NULL, "SELECT string_agg(reason, ' ') FROM music_tag_original");
	cleanup(fx);
	{
		g_autofree gchar *kept = g_build_filename(fx->recycled, "02.mp3", NULL);
		g_autofree gchar *song = song_path(fx, 2);

		g_assert_true(g_file_test(kept, G_FILE_TEST_EXISTS) == (data != NULL));
		g_assert_true(g_file_test(song, G_FILE_TEST_EXISTS));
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
		" original_until = NULL; UPDATE music_tag_file SET step = 'stuck' WHERE rel_path LIKE '%/01.mp3'");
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
	/* Those of the file that Axis left for a person too: its song is whole. */
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "6");
}

/* A song that was away is back: the look of a later day lets the originals go. */
static void
test_song_back(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *song = NULL;
	g_autofree gchar *aside = NULL;

	(void)data;
	due(fx);
	song = song_path(fx, 3);
	aside = g_strconcat(song, ".aside", NULL);
	g_assert_cmpint(g_rename(song, aside), ==, 0);
	release(fx);
	assert_let_go(fx, "0");
	g_assert_cmpint(g_rename(aside, song), ==, 0);
	release(fx);
	assert_let_go(fx, "0");
	sql(fx, "UPDATE music_tag_original SET looked_at = now() - interval '25 hours'");
	release(fx);
	assert_let_go(fx, "3");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_original");
}

/* Song 1 changes after every song was read, and before any original goes. */
static void
spoil_first(Fixture *fx)
{
	act(fx, 'W');
}

static void
test_changed_at_last(Fixture *fx, gconstpointer data)
{
	(void)data;
	due(fx);
	at(fx, "releasing", NULL, spoil_first, 0, FALSE);
	release(fx);
	assert_let_go(fx, "0");
}

/* A FLAC file with other tags is the song; one whose start no player can read is
 * not, though its audio is there. */
static void
test_flac(Fixture *fx, gconstpointer data)
{
	const gboolean broken = g_strcmp0(data, "broken") == 0;

	fx->flac = TRUE;
	due(fx);
	fx->target = 3;
	act(fx, 'R');
	if (broken) {
		g_autofree gchar *song = song_path(fx, 3);
		const gint fd = open(song, O_WRONLY | O_CLOEXEC);

		g_assert_cmpint(pwrite(fd, "none", 4, 0), ==, 4);
		close(fd);
	}
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	release(fx);
	assert_let_go(fx, broken ? "0" : "3");
	assert_q(fx, broken ? "song_changed" : NULL, "SELECT reason FROM music_tag_original");
}

/* Song 1 is on another disk now, which this look at the album does not have. */
static void
test_other_disk(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = axis_test_library_disk(fx->t, "disk-two");
	g_autofree gchar *statement = NULL;
	gint64 volume;

	(void)data;
	due(fx);
	volume = axis_test_library_add_volume_beside(fx->t, path, "Disk two");
	statement = g_strdup_printf("UPDATE library_file SET root_id = %" G_GINT64_FORMAT " WHERE rel_path LIKE '%%/01.mp3'",
		axis_test_library_add_root(fx->t, volume, path, "music", AXIS_MEDIA_MUSIC));
	sql(fx, statement);
	release(fx);
	assert_let_go(fx, "0");
	assert_q(fx, "song_elsewhere", "SELECT reason FROM music_tag_original");
	assert_names(fx, 1, "W - O");
}

/* A person's press holds the originals at the last moment: it has the album's
 * row, and is not over yet. */
static gint pressing;

static gpointer
press_works(gpointer data)
{
	AxisDbPool *pool = data;
	AxisDbConn *conn = axis_db_pool_acquire(pool, NULL);

	g_assert_true(axis_db_conn_begin(conn, NULL));
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM music_album FOR UPDATE", 0, NULL, NULL, NULL));
	g_assert_true(axis_db_conn_exec(conn, "UPDATE music_tag_file SET original_until = NULL", 0, NULL, NULL, NULL));
	g_atomic_int_set(&pressing, 1);
	g_usleep(700 * 1000);
	g_assert_true(axis_db_conn_commit(conn, NULL));
	axis_db_pool_release(pool, conn);
	return NULL;
}

static GThread *press;

static void
press_begins(Fixture *fx)
{
	press = g_thread_new("press", press_works, fx->t->pool);
	while (g_atomic_int_get(&pressing) == 0)
		g_usleep(1000);
}

static void
test_press_at_last(Fixture *fx, gconstpointer data)
{
	(void)data;
	due(fx);
	at(fx, "still", NULL, press_begins, 0, FALSE);
	release(fx);
	g_assert_nonnull(press);
	g_thread_join(press);
	assert_let_go(fx, "0");
}

/* An album that was removed from Axis: its time is a day, whatever Keep replaced
 * files says, and its songs are looked at before its originals go. */
static void
test_removed_least(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	due(fx);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "0", &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_remove(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_original WHERE until > now() + interval '23 hours'");
	release(fx);
	assert_let_go(fx, "0");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE remove_after IS NULL");
}

/* ── Attacks (review of pull request 270) ───────────────────────── */

/* An in-place tagger died in the middle: the song is empty, in the same boot.
 * The original is then the only copy of the music. */
static void
test_attack_emptied(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *song = NULL;

	due(fx);
	song = song_path(fx, 1);
	if (g_strcmp0(data, "saved") == 0) {
		g_autofree gchar *other = g_build_filename(fx->folder, "saved.new", NULL);

		g_assert_true(g_file_set_contents(other, "", 0, NULL));
		g_assert_cmpint(g_rename(other, song), ==, 0);
	} else
		g_assert_cmpint(truncate(song, 0), ==, 0);
	if (data != NULL) {
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	release(fx);
	cleanup(fx);
	assert_names(fx, 1, g_strcmp0(data, "saved") == 0 ? "X - O" : "W+ - O");
	{
		g_autofree gchar *kept = g_build_filename(fx->recycled, "01.mp3", NULL);

		g_assert_true(g_file_test(kept, G_FILE_TEST_EXISTS));
	}
}

/* The last song of the album is damaged: "its other originals are held". */
static void
test_attack_last_damaged(Fixture *fx, gconstpointer data)
{
	(void)data;
	due(fx);
	fx->target = 3;
	act(fx, 'd');
	act(fx, 'B');
	release(fx);
	assert_names(fx, 3, "O - W+");
	assert_album(fx, "part_written damaged");
	assert_let_go(fx, "0");
}

/* Axis ends after the damaged song's original came back, and before the album
 * says so. */
static void
test_attack_cut_short(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	due(fx);
	act(fx, 'd');
	act(fx, 'B');
	if (data != NULL) {
		/* Or after the exchange back, before its record. */
		sql(fx, "CREATE FUNCTION attack() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'Axis ends'; END $$;"
			"CREATE TRIGGER attack BEFORE UPDATE ON music_tag_file FOR EACH ROW WHEN (NEW.step = 'undone') EXECUTE FUNCTION"
			" attack()");
		g_assert_false(axis_music_fix_release(fx->music, NULL, &error));
		g_assert_nonnull(error);
		assert_names(fx, 1, "O - W+");
		sql(fx, "DROP TRIGGER attack ON music_tag_file");
		release(fx);
		assert_names(fx, 1, "O - W+");
		assert_album(fx, "part_written damaged");
		assert_let_go(fx, "0");
		return;
	}
	sql(fx, "CREATE FUNCTION attack() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'Axis ends'; END $$;"
		"CREATE TRIGGER attack BEFORE UPDATE ON music_tag_album FOR EACH ROW EXECUTE FUNCTION attack()");
	g_assert_false(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_nonnull(error);
	sql(fx, "DROP TRIGGER attack ON music_tag_album");
	assert_names(fx, 1, "O - W+");
	release(fx);
	assert_album(fx, "part_written damaged");
	assert_let_go(fx, "0");
}

/* The album is removed from Axis, on a page that says "nothing is deleted",
 * while song 1 is gone from the disk, or was damaged by a power cut. */
static void
test_attack_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *kept = NULL;
	const gchar *a;

	due(fx);
	kept = g_build_filename(fx->recycled, "01.mp3", NULL);
	for (a = data; *a != '\0'; a++)
		act(fx, *a);
	if (strcmp(data, "s") == 0) {
		/* (The pass itself keeps it.) */
		release(fx);
		assert_let_go(fx, "0");
	}
	g_assert_true(axis_music_remove(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	g_assert_no_error(error);
	release(fx);
	/* Its period passes. */
	sql(fx, "UPDATE import_recycle SET remove_after = now() WHERE remove_after IS NOT NULL;"
		"UPDATE music_tag_original SET until = now()");
	release(fx);
	assert_let_go(fx, "0");
	assert_q(fx, strcmp(data, "s") == 0 ? "song_gone" : "song_damaged", "SELECT reason FROM music_tag_original WHERE reason"
		" IS NOT NULL");
	cleanup(fx);
	g_assert_true(g_file_test(kept, G_FILE_TEST_EXISTS));
}

/* A later run has the album in hand, or left it part written: the original of
 * the first run is the only file that Axis never wrote. */
static void
test_attack_later_run(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *statement = g_strdup_printf("INSERT INTO music_tag_plan (scope, album_id, label, state, made_by,"
		" compared_at) SELECT scope, album_id, label, state, made_by, now() FROM music_tag_plan;"
		"INSERT INTO music_tag_run (plan_id, state, field_groups, room_share, confirmed_by) SELECT max(id), 'waiting',"
		" '{release}', 50, 'alice' FROM music_tag_plan;"
		"INSERT INTO music_tag_album (plan_id, album_id, place, state, reason, compared_at, run_id) SELECT (SELECT max(id) FROM"
		" music_tag_plan), album_id, place, '%s', %s, now(), (SELECT max(id) FROM music_tag_run) FROM music_tag_album",
		(const gchar *)data, strcmp(data, "writing") == 0 ? "NULL" : "'kept_open'");

	due(fx);
	sql(fx, statement);
	release(fx);
	assert_let_go(fx, "0");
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

/* A run that waits for room for hours is stopped, and another is confirmed:
 * that one has a job that can run now. */
static void
test_attack_stale_job(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	ready(fx);
	sql(fx, HELD);
	sql(fx, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE kind = 'music.tags_run'");
	/* (The second job of the run, whose next is the first's again.) */
	g_assert_true(axis_music_fix_tags_run(fx->music, NULL, 1, &error));
	assert_q(fx, "waiting room", WAITS);
	g_assert_true(axis_music_fix_run_stop(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_tag_run"), &error));
	run_once(fx);
	assert_q(fx, "stopped", WAITS);
	sql(fx, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE dedupe_key = 'music.tags_run:2'");
	sql(fx, "DELETE FROM import_recycle");
	confirm(fx, NULL);
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'music.tags_run' AND state = 'queued' AND run_at <= now()");
}

/* Fix tags is switched off while a run waits for room for hours: the page's
 * switch stores the setting, and the upkeep looks for a run without a job. */
static void
test_attack_off_waiting(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	ready(fx);
	sql(fx, HELD);
	sql(fx, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE kind = 'music.tags_run'");
	run_once(fx);
	assert_q(fx, "waiting room", WAITS);
	set_on(fx, "false");
	g_assert_true(axis_music_fix_run_wake(fx->music, &error));
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'music.tags_run' AND state = 'queued' AND run_at <= now()"
		" + interval '10 minutes'");
}

/* ── Two albums of one run ──────────────────────────────────────── */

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

/* The large album waits for room, and the small one that comes after it would
 * have some: it does not take what the large one waits for. */
static void
test_large_first(Fixture *fx, gconstpointer data)
{
	(void)data;
	two_albums(fx);
	sql(fx, HELD);
	/* (In songs' sizes: the share is 60, 45 are held, 30 and 3 are asked for.) */
	sql(fx, "UPDATE import_recycle SET size = 45000000; UPDATE music_tag_file f SET size = CASE a.place WHEN (SELECT min(place)"
		" FROM music_tag_album) THEN 10000000 ELSE 1000000 END FROM music_tag_album a WHERE a.id = f.tag_album_id;"
		"INSERT INTO music_tag_run_disk (run_id, volume_id, room) SELECT r.id, v.id, 120000000 FROM music_tag_run r, volume v");
	run_once(fx);
	assert_q(fx, "waiting room planned planned", STATES);
	assert_q(fx, "2", "SELECT count(*) FROM music_tag_album WHERE said LIKE 'Fix tags keeps as many%'");
}

/* An original whose time passed days ago and that is still there, since Axis
 * keeps it, gives no room back: the run does not wait for it. */
static void
test_held_for_good(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	sql(fx, HELD);
	sql(fx, "UPDATE import_recycle SET remove_after = now() - interval '25 hours'");
	run_once(fx);
	assert_album(fx, "not_written share_full");
	assert_q(fx, "done", "SELECT state FROM music_tag_run");
}

/* A song of the first album has no library folder any more: the album is kept,
 * and the one after it is let go. */
static void
test_unloadable(Fixture *fx, gconstpointer data)
{
	(void)data;
	two_albums(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	time_passes(fx);
	sql(fx, "UPDATE music_tag_file SET root_id = NULL, library_file_id = NULL WHERE id = (SELECT min(id) FROM music_tag_file);"
		"UPDATE music_tag_file SET original_until = original_until - interval '1 minute' WHERE tag_album_id = (SELECT"
		" tag_album_id FROM music_tag_file ORDER BY id LIMIT 1)");
	release(fx);
	assert_let_go(fx, "3");
	assert_q(fx, "3 song_elsewhere", "SELECT concat_ws(' ', count(*), min(reason)) FROM music_tag_original");
}

/* Fix tags is switched off on its page: the run is over at its next job, which
 * comes now, and its yes does not come back with the switch. */
static void
test_switched_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	ready(fx);
	g_assert_true(axis_music_fix_run_stop_any(fx->music, &error));
	g_assert_no_error(error);
	assert_q(fx, "t", "SELECT stop_asked FROM music_tag_run");
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE dedupe_key = 'music.tags_run:2' AND state = 'queued' AND run_at <= now()");
	run_once(fx);
	assert_q(fx, "stopped", WAITS);
	assert_names(fx, 1, "O - -");
	g_assert_true(axis_music_fix_run_stop_any(fx->music, &error));
	g_assert_no_error(error);
}

/* ── Attacks on the fix pass (second review of 270 and 271) ─────── */

/* Song @n's bytes at @at are written over, as by a program that broke it. */
static void
b_over(Fixture *fx, guint n, goffset at, const void *bytes, gsize length)
{
	g_autofree gchar *song = song_path(fx, n);
	const gint fd = open(song, O_WRONLY | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(pwrite(fd, bytes, length, at), ==, (gssize)length);
	close(fd);
}

static void
b_cut(Fixture *fx, guint n, goffset length)
{
	g_autofree gchar *song = song_path(fx, n);

	g_assert_cmpint(truncate(song, length), ==, 0);
}

static void
b_scan(Fixture *fx)
{
	g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
}

/* The folder of one album cannot be opened: the other album of the disk goes
 * on. */
static void
b_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *moved = NULL;
	const gboolean denied = g_strcmp0(data, "denied") == 0;

	if (denied && geteuid() == 0) {
		g_test_skip("root may open every folder");
		return;
	}
	two_albums(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	time_passes(fx);
	sql(fx, "UPDATE music_tag_file SET original_until = original_until - interval '1 minute' WHERE tag_album_id = (SELECT id"
		" FROM music_tag_album ORDER BY place LIMIT 1)");
	moved = g_strdup_printf("%s, elsewhere", fx->folder);
	if (denied) {
		g_assert_cmpint(g_chmod(fx->folder, 0), ==, 0);
	} else {
		g_assert_cmpint(g_rename(fx->folder, moved), ==, 0);
		g_assert_cmpint(symlink(moved, fx->folder), ==, 0);
	}
	release(fx);
	release(fx);
	if (denied)
		g_assert_cmpint(g_chmod(fx->folder, 0755), ==, 0);
	assert_let_go(fx, "3");
	/* The one that could not be looked at says so, and since when; once. */
	assert_q(fx, "3 3", "SELECT count(*) FILTER (WHERE o.reason = 'not_opened' AND o.since > now() - interval '1 minute') || ' '"
		" || count(*) FROM music_tag_original o JOIN music_tag_file f ON f.recycle_id = o.recycle_id WHERE f.tag_album_id ="
		" (SELECT id FROM music_tag_album ORDER BY place LIMIT 1)");
	assert_q(fx, "1", KEPT_EVENTS);
	g_assert_nonnull(axis_music_fix_file_reason_words("not_opened"));
	/* A day later the folder is as it was: its originals go too. */
	if (!denied) {
		g_assert_cmpint(g_unlink(fx->folder), ==, 0);
		g_assert_cmpint(g_rename(moved, fx->folder), ==, 0);
	}
	sql(fx, "UPDATE music_tag_original SET looked_at = now() - interval '25 hours'");
	release(fx);
	assert_let_go(fx, "6");
}

/* Whether song @n and its original are there, of an album whose rows may be gone. */
static void
b_there(Fixture *fx, guint n, gboolean song, gboolean original)
{
	g_autofree gchar *path = song_path(fx, n);
	g_autofree gchar *kept = recycle_path(fx, n);

	g_assert_true(g_file_test(path, G_FILE_TEST_EXISTS) == song);
	g_assert_true(g_file_test(kept, G_FILE_TEST_EXISTS) == original);
}

/* Where the blocks of a FLAC file lead. */
static goffset
b_flac_audio(const guint8 *file, gsize size)
{
	gsize at = 4;
	gboolean last = FALSE;

	while (!last && at + 4 <= size) {
		last = (file[at] & 0x80) != 0;
		at += 4 + ((gsize)file[at + 1] << 16 | (gsize)file[at + 2] << 8 | (gsize)file[at + 3]);
	}
	return (goffset)at;
}

/* The system gives no lease on the album's files any more: it says so, and is
 * no wait without a word. */
static void
b_no_lease(Fixture *fx, gconstpointer data)
{
	(void)data;
	due(fx);
	fx->hooks.no_lease = TRUE;
	release(fx);
	assert_let_go(fx, "0");
	assert_q(fx, "no_lease", "SELECT DISTINCT reason FROM music_tag_original");
	assert_q(fx, "1", KEPT_EVENTS);
	fx->hooks.no_lease = FALSE;
	sql(fx, "UPDATE music_tag_original SET looked_at = now() - interval '25 hours'");
	release(fx);
	assert_let_go(fx, "3");
}

/* The frames of a FLAC file are there, and the block that says how to play them
 * is not. */
static void
b_streaminfo(Fixture *fx, gconstpointer data)
{
	static const guint8 none[18] = { 0 };

	(void)data;
	fx->flac = TRUE;
	due(fx);
	fx->target = 3;
	act(fx, 'R');
	b_over(fx, 3, 8, none, sizeof(none));
	b_scan(fx);
	release(fx);
	assert_let_go(fx, "0");
}

/* An MP3 whose tag says that it is longer than the file: players skip all. */
static void
b_tag_size(Fixture *fx, gconstpointer data)
{
	(void)data;
	due(fx);
	b_over(fx, 1, 6, "\x7f\x7f\x7f\x7f", 4);
	release(fx);
	assert_let_go(fx, "0");
}

/* A person deleted the song, and then its original by hand: nothing is left to
 * hold, and its room is nobody's. */
static void
b_both_gone(Fixture *fx, gconstpointer data)
{
	(void)data;
	due(fx);
	act(fx, 's');
	release(fx);
	assert_q(fx, "song_gone", "SELECT reason FROM music_tag_original");
	act(fx, 'r');
	sql(fx, "UPDATE music_tag_original SET looked_at = now() - interval '25 hours'");
	release(fx);
	cleanup(fx);
	assert_q(fx, "gone", "SELECT c.state FROM import_recycle c JOIN music_tag_file f ON f.recycle_id = c.id WHERE f.rel_path"
		" LIKE '%/01.mp3'");
	/* And nothing holds the others of its album: their songs are whole. */
	assert_q(fx, "removed removed", "SELECT string_agg(c.state, ' ') FROM import_recycle c JOIN music_tag_file f ON"
		" f.recycle_id = c.id WHERE f.rel_path NOT LIKE '%/01.mp3'");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_original");
}

/* The song is emptied between the pass and the cleanup; with its album removed
 * from Axis too. */
static void
b_between(Fixture *fx, gconstpointer data)
{
	const gboolean removed = data != NULL;
	g_autoptr(GError) error = NULL;

	due(fx);
	if (removed) {
		g_assert_true(axis_music_remove(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
		        &error));
		sql(fx, "UPDATE music_tag_original SET until = now()");
	}
	release(fx);
	assert_let_go(fx, "3");
	if (removed)
		assert_q(fx, "3", "SELECT count(*) FROM music_tag_original WHERE reason IS NULL AND label IS NOT NULL");
	b_cut(fx, 1, 0);
	cleanup(fx);
	b_there(fx, 1, TRUE, TRUE);
	b_there(fx, 2, TRUE, FALSE);
	/* It has no end again, and the next look says why. */
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL AND num_nonnulls("
		"stands_path, stands_inode, stands_size, stands_mtime_ns, stands_ctime_ns) = 0");
	release(fx);
	cleanup(fx);
	b_there(fx, 1, TRUE, TRUE);
	assert_q(fx, "song_changed", "SELECT reason FROM music_tag_original WHERE reason IS NOT NULL");
}

/* Other ways to lose a song than the ones of the first review; with the album
 * removed from Axis too. */
static void
b_broken(Fixture *fx, gconstpointer data)
{
	const gchar *how = data;
	const gboolean removed = g_str_has_suffix(how, "-removed");
	g_autoptr(GError) error = NULL;
	struct stat st;
	g_autofree gchar *song = NULL;

	fx->flac = TRUE;
	due(fx);
	song = song_path(fx, 3);
	g_assert_cmpint(g_stat(song, &st), ==, 0);
	if (g_str_has_prefix(how, "half"))
		b_cut(fx, 3, st.st_size / 2);
	else if (g_str_has_prefix(how, "byte"))
		b_over(fx, 3, st.st_size - 1, "\0\0", 1);
	else if (g_str_has_prefix(how, "empty"))
		b_cut(fx, 3, 0);
	else
		b_over(fx, 1, st.st_size / 2, "xyzzy", 5);
	if (strstr(how, "boot") != NULL)
		act(fx, 'B');
	b_scan(fx);
	if (removed) {
		g_assert_true(axis_music_remove(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
		        &error));
		sql(fx, "UPDATE music_tag_original SET until = now()");
	}
	release(fx);
	assert_let_go(fx, "0");
	cleanup(fx);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept'");
	assert_q(fx, "song_changed", "SELECT string_agg(reason, ' ') FROM music_tag_original WHERE reason IS NOT NULL");
}

/* The disk of the file that made an original needless is away when the cleanup
 * comes: the original has its end still, and goes when the disk is back. */
static void
b_stands_away(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *away = g_strconcat(fx->disk, ".away", NULL);

	(void)data;
	due(fx);
	release(fx);
	g_assert_cmpint(g_rename(fx->disk, away), ==, 0);
	cleanup(fx);
	g_assert_cmpint(g_rename(away, fx->disk), ==, 0);
	assert_let_go(fx, "3");
	assert_names(fx, 1, "W - O");
	cleanup(fx);
	assert_names(fx, 1, "W - -");
}

/* Song 3, a FLAC file, with a block more: put after its first one, which has
 * 4 + 34 bytes and follows the 4 of the mark. */
static void
b_picture(Fixture *fx, gconstpointer data)
{
	const gchar *how = data;
	/* A front cover, "image/png", without a description, of four bytes. */
	static const guint8 cover[] = "\6\0\0\55" "\0\0\0\3" "\0\0\0\11image/png" "\0\0\0\0" "\0\0\0\1\0\0\0\1\0\0\0\30\0\0\0\0"
		"\0\0\0\4" "abcd";
	guint8 block[sizeof(cover) - 1];
	g_autofree gchar *song = NULL;
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GByteArray) b = g_byte_array_new();
	const guint8 *old;
	gsize size;

	fx->flac = TRUE;
	due(fx);
	song = song_path(fx, 3);
	bytes = bytes_of(song);
	old = g_bytes_get_data(bytes, &size);
	memcpy(block, cover, sizeof(block));
	G_STATIC_ASSERT(sizeof(block) == 4 + 45);
	if (strcmp(how, "broken") == 0)
		block[sizeof(block) - 5] = 0x7f;
	else if (strcmp(how, "application") == 0)
		block[0] = 2;
	if (strcmp(how, "sync") == 0) {
		/* Bytes that look like a frame, before the first one: the blocks lead
		 * there. */
		const goffset at = b_flac_audio(old, size);

		g_byte_array_append(b, old, (guint)at);
		g_byte_array_append(b, (const guint8 *)"\xff\xf8\x55\x55\x55\x55\x55\x55", 8);
		g_byte_array_append(b, old + at, (guint)(size - (gsize)at));
	} else {
		g_byte_array_append(b, old, 42);
		g_byte_array_append(b, block, sizeof(block));
		g_byte_array_append(b, old + 42, (guint)(size - 42));
	}
	g_assert_true(g_file_set_contents(song, (const gchar *)b->data, (gssize)b->len, NULL));
	b_scan(fx);
	release(fx);
	assert_let_go(fx, strcmp(how, "whole") == 0 ? "3" : "0");
	assert_q(fx, strcmp(how, "whole") == 0 ? NULL : "song_changed", "SELECT reason FROM music_tag_original WHERE reason IS NOT"
		" NULL");
}

/* The song's tag ends where it says, and its audio begins only after zeros,
 * which the reader lets pass and the original did not have. */
static void
b_zeros(Fixture *fx, gconstpointer data)
{
	static const guint8 none[64] = { 0 };
	g_autofree gchar *song = NULL;
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GByteArray) b = g_byte_array_new();
	const guint8 *old;
	gsize size;
	gsize audio;

	(void)data;
	due(fx);
	song = song_path(fx, 1);
	bytes = bytes_of(song);
	old = g_bytes_get_data(bytes, &size);
	audio = 10 + ((gsize)old[6] << 21 | (gsize)old[7] << 14 | (gsize)old[8] << 7 | (gsize)old[9]);
	/* A tag of the 2.2 kind, which the reader refuses, and which says that it is
	 * shorter than the way to the audio. */
	g_byte_array_append(b, (const guint8 *)"ID3\2\0\0\0\0\0\12" "TT2\0\0\4\0Abc", 20);
	g_byte_array_append(b, none, sizeof(none));
	g_byte_array_append(b, old + audio, (guint)(size - audio));
	g_assert_true(g_file_set_contents(song, (const gchar *)b->data, (gssize)b->len, NULL));
	b_scan(fx);
	release(fx);
	assert_let_go(fx, "0");
	assert_q(fx, "song_changed", "SELECT reason FROM music_tag_original WHERE reason IS NOT NULL");
}

/* The song, or its original, changes while the two are compared: no look says
 * that they are the same, and a later one finds that they are. */
static void
b_chmod_song(Fixture *fx)
{
	g_autofree gchar *path = song_path(fx, 1);

	g_assert_cmpint(g_chmod(path, 0640), ==, 0);
}

static void
b_chmod_original(Fixture *fx)
{
	g_autofree gchar *path = recycle_path(fx, 1);

	g_assert_cmpint(g_chmod(path, 0640), ==, 0);
}

static void
b_while(Fixture *fx, gconstpointer data)
{
	due(fx);
	act(fx, 'p');
	at(fx, "compared", NULL, strcmp(data, "song") == 0 ? b_chmod_song : b_chmod_original, 0, FALSE);
	release(fx);
	g_assert_null(strstr(fx->points->str, "releasing"));
	assert_let_go(fx, "0");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_original");
	at(fx, "", NULL, NULL, 0, FALSE);
	release(fx);
	assert_let_go(fx, "3");
}

/* One song of a due album is lost; the album then stays, is removed from Axis, or
 * its rows went some other way. */
static void
b_held_album(Fixture *fx, const gchar *how)
{
	g_autoptr(GError) error = NULL;

	due(fx);
	act(fx, 's');
	if (g_strcmp0(how, "removed") == 0) {
		g_assert_true(axis_music_remove(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
		        &error));
		sql(fx, "UPDATE music_tag_original SET until = now()");
	} else if (g_strcmp0(how, "forgotten") == 0) {
		sql(fx, "DELETE FROM music_tag_run; DELETE FROM music_tag_plan");
	}
	release(fx);
	assert_let_go(fx, "0");
}

/*
 * A person ends the hold: only of what the page showed, once, for the period of
 * the recycle folder; then the originals go, whatever the songs are.
 */
static void
b_person_ends(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixKept) kept = { 0 };
	g_auto(AxisMusicFixKept) again = { 0 };
	g_auto(AxisMusicFixKept) ended = { 0 };
	g_autoptr(GError) error = NULL;
	const AxisMusicFixKeptAlbum *album;

	b_held_album(fx, data);
	g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(kept.albums->len, ==, 1);
	g_assert_cmpuint(kept.files, ==, 3);
	g_assert_cmpint(kept.keep_s, >=, 86400);
	album = g_ptr_array_index(kept.albums, 0);
	g_assert_true(album->there == (g_strcmp0(data, "removed") != 0));
	g_assert_nonnull(album->title);
	g_assert_cmpuint(album->says->len, ==, g_strcmp0(data, "forgotten") == 0 ? 3 : 1);
	/* Of another album, or of what is not so any more: nothing. */
	g_assert_true(axis_music_fix_kept_load(fx->music, album->album + 1, &again, &error));
	g_assert_cmpuint(again.files, ==, 0);
	sql(fx, "UPDATE music_tag_original SET since = since - interval '5 minutes'");
	g_assert_false(axis_music_fix_kept_end(fx->music, 0, kept.digest, "alice", &ended, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	assert_q(fx, "0", "SELECT count(remove_after) FROM import_recycle");
	axis_music_fix_kept_clear(&again);
	g_assert_true(axis_music_fix_kept_load(fx->music, album->album, &again, &error));
	g_assert_true(axis_music_fix_kept_end(fx->music, album->album, again.digest, "alice", &ended, &error));
	g_assert_no_error(error);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after > now() + interval '23 hours'"
		" AND stands_path IS NULL");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE text LIKE 'Let 3 original files of Fix tags go%'");
	/* The second press of a double click. */
	g_assert_false(axis_music_fix_kept_end(fx->music, album->album, again.digest, "alice", &ended, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	/* Neither a look nor the cleanup comes before the period is over, and no
	 * look takes the person's word back. */
	sql(fx, "UPDATE music_tag_original SET looked_at = now() - interval '25 hours'");
	release(fx);
	cleanup(fx);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after > now() + interval '23 hours'");
	b_there(fx, 1, FALSE, TRUE);
	sql(fx, "UPDATE import_recycle SET remove_after = now()");
	cleanup(fx);
	b_there(fx, 1, FALSE, FALSE);
	b_there(fx, 2, TRUE, FALSE);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'removed'");
}

/* Somebody empties the recycle folder by hand: the record follows, whatever
 * held the originals. */
static void
b_all_gone(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixKept) kept = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *away = g_strconcat(fx->disk, ".away", NULL);
	guint64 held = 0;
	guint i;

	b_held_album(fx, data);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = recycle_path(fx, i);

		g_assert_cmpint(g_unlink(path), ==, 0);
	}
	sql(fx, "UPDATE music_tag_original SET looked_at = now() - interval '25 hours'");
	/* (A disk that is away does not say that they are gone.) */
	g_assert_cmpint(g_rename(fx->disk, away), ==, 0);
	release(fx);
	g_assert_cmpint(g_rename(away, fx->disk), ==, 0);
	assert_q(fx, "0", "SELECT count(remove_after) FROM import_recycle");
	release(fx);
	cleanup(fx);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'gone'");
	g_assert_true(axis_music_fix_held_all(fx->music, &held, &error));
	g_assert_cmpuint(held, ==, 0);
	g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
	g_assert_cmpuint(kept.files, ==, 0);
}

/* The migration gives the originals that are there already two days, and none
 * less than it had: its own last statement, as the file has it. */
static void
b_migration(Fixture *fx, gconstpointer data)
{
	static const gchar path[] = "data/migrations/20261230150000_music_tag_release.sql";
	g_autofree gchar *text = NULL;
	const gchar *last;

	(void)data;
	due(fx);
	sql(fx, "UPDATE music_tag_file SET original_until = now() + interval '9 days' WHERE rel_path LIKE '%/02.mp3'; UPDATE"
		" music_tag_file SET original_until = NULL WHERE rel_path LIKE '%/03.mp3'");
	g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
	last = strstr(text, "UPDATE music_tag_file SET original_until = greatest");
	g_assert_nonnull(last);
	sql(fx, last);
	assert_q(fx, "2 9 none", "SELECT string_agg(coalesce(round(extract(epoch FROM original_until - now()) / 86400)::text,"
		" 'none'), ' ' ORDER BY rel_path) FROM music_tag_file");
	release(fx);
	assert_let_go(fx, "0");
}

/* What taggers do to a good song. */
static void
b_tagged(Fixture *fx, gconstpointer data)
{
	const gchar *how = data;
	g_autofree gchar *song = NULL;
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GByteArray) b = g_byte_array_new();
	const guint8 *old;
	gsize audio;

	due(fx);
	song = song_path(fx, 1);
	bytes = bytes_of(song);
	old = g_bytes_get_data(bytes, NULL);
	audio = 10 + ((gsize)old[6] << 21 | (gsize)old[7] << 14 | (gsize)old[8] << 7 | (gsize)old[9]);
	if (strcmp(how, "v22") == 0)
		g_byte_array_append(b, (const guint8 *)"ID3\2\0\0\0\0\0\12" "TT2\0\0\4\0Abc", 20);
	g_byte_array_append(b, old + audio, (guint)(g_bytes_get_size(bytes) - audio));
	if (strcmp(how, "ape") == 0) {
		/* One item, header and footer, and an ID3v1 tag after them. */
		static const guint8 item[] = "\3\0\0\0\0\0\0\0Title\0Abc";
		guint8 mark[32] = "APETAGEX\xd0\7\0\0\x31\0\0\0\1\0\0\0\0\0\0\xa0";
		guint8 end[128] = "TAGAbc";

		mark[12] = 17 + 32;
		g_byte_array_append(b, mark, 32);
		g_byte_array_append(b, item, 17);
		mark[23] = 0x80;
		g_byte_array_append(b, mark, 32);
		g_byte_array_append(b, end, 128);
	}
	g_assert_true(g_file_set_contents(song, (const gchar *)b->data, (gssize)b->len, NULL));
	b_scan(fx);
	release(fx);
	assert_let_go(fx, "3");
}

/* A program has the last song open to write: no original of the album goes. */
static void
b_kept_open(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;

	due(fx);
	if (data != NULL)
		act(fx, 'B');
	path = data != NULL ? recycle_path(fx, 3) : song_path(fx, 3);
	fx->held = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
	release(fx);
	assert_let_go(fx, "0");
	close(fx->held);
	fx->held = -1;
	release(fx);
	assert_let_go(fx, "3");
}

/* One of the album's originals is not due any more at the last moment: none
 * goes. */
static void
b_hold_one(Fixture *fx)
{
	sql(fx, "UPDATE music_tag_file SET original_until = NULL WHERE rel_path LIKE '%/02.mp3'");
}

static void
b_one_held(Fixture *fx, gconstpointer data)
{
	(void)data;
	due(fx);
	at(fx, "still", NULL, b_hold_one, 0, FALSE);
	release(fx);
	assert_let_go(fx, "0");
}

/* Fix tags was never switched on: nothing in the recycle folders gets an end,
 * and nothing is held or said. */
static void
b_never_on(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	static const gchar *const all = "SELECT string_agg(c::text, '|' ORDER BY id) FROM import_recycle c";

	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	sql(fx, "INSERT INTO import_recycle (volume_id, original_path, recycle_path, inode, size, how, state, remove_after, label)"
		" SELECT v.id, 'music/a' || n, '.axis-recycle/music/a' || n, n, 5, h, 'kept', e, l FROM volume v, (VALUES"
		" (901, 'moved', now() + interval '1 day', NULL), (902, 'linked', NULL::timestamptz, 'Kept'),"
		" (903, 'moved', NULL, NULL)) x (n, h, e, l)");
	before = axis_test_db_query(fx->t->db, all);
	g_assert_true(axis_music_fix_run_wake(fx->music, NULL));
	release(fx);
	cleanup(fx);
	after = axis_test_db_query(fx->t->db, all);
	g_assert_cmpstr(before, ==, after);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_original");
	g_assert_cmpstr(fx->points->str, ==, "");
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

/* ── The library folder, or its disk, goes ──────────────────────── */

static gint64
the_volume(Fixture *fx)
{
	return axis_test_library_n(fx->t, "SELECT volume_id FROM library_root WHERE id = %" G_GINT64_FORMAT, fx->root_id);
}

/* Neither the library folder nor its disk goes now, although the page said what
 * stays (@told); the refusal says @what (nullable). */
static void
assert_stays(
	Fixture     *fx,
	gboolean     told,
	const gchar *what
){
	guint i;

	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *listed = told ? listed_now(fx, i == 0 ? fx->root_id : 0, the_volume(fx)) : NULL;

		g_assert_false(i == 0 ? axis_storage_remove_root_told(fx->t->storage, fx->root_id, told, listed, &error) :
			axis_storage_remove_volume_told(fx->t->storage, the_volume(fx), FALSE, told, listed, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
		if (what != NULL && strstr(error->message, what) == NULL)
			g_error("'%s' is not in: %s", what, error->message);
	}
}

static void
root_goes(Fixture *fx)
{
	g_autofree gchar *listed = listed_now(fx, fx->root_id, 0);
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, listed, &error));
	g_assert_no_error(error);
}

static void
stop_run(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_fix_run_stop_any(fx->music, &error));
	g_assert_no_error(error);
}

/*
 * Spec (music): A library folder with an album in hand stays.  Axis ended while
 * Fix tags wrote an album: neither its library folder nor its disk is removed,
 * whatever the page said, and the refusal says where each file is.  Once Axis
 * finished the album, the folder goes, and no file with it.
 */
static void
test_root_in_hand(Fixture *fx, gconstpointer data)
{
	const gchar *point = data;
	g_autofree gchar *beside = NULL;
	guint i;

	ready(fx);
	crash_at(fx, point);
	beside = g_strdup_printf("Copperfen Nights: in the folder %s/music/" FOLDER, fx->disk);
	assert_stays(fx, FALSE, beside);
	assert_stays(fx, TRUE, "Let Axis finish the album.");
	if (strcmp(point, "exchanged") == 0) {
		g_autofree gchar *original = recycle_path(fx, 1);

		assert_stays(fx, TRUE, "01.mp3, with .axis-partial-2");
		assert_stays(fx, TRUE, original);
	}
	run_once(fx);
	assert_written(fx);
	/* Now it holds originals: a page has to say so first. */
	assert_stays(fx, FALSE, "Fix tags holds the original files of albums in it, for an undo: Copperfen Nights: 3 original files in");
	assert_stays(fx, FALSE, fx->recycled);
	root_goes(fx);
	for (i = 1; i <= SONGS; i++)
		assert_names(fx, i, "W - O");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL");
	{
		g_autofree gchar *said = g_strdup_printf("The library folder was %s/music.", fx->disk);

		assert_q(fx, said, "SELECT said FROM music_tag_album");
	}
	/* Nor does Axis delete one later, when their time is over; and a person can
	 * let them go. */
	for (i = 0; i < 2; i++) {
		g_auto(AxisMusicFixKept) kept = { 0 };
		g_auto(AxisMusicFixKept) ended = { 0 };
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(kept.files, ==, SONGS);
		time_passes(fx);
		release(fx);
		cleanup(fx);
		assert_names(fx, 1, "W - O");
		assert_names(fx, 3, "W - O");
		if (i == 1) {
			g_assert_true(axis_music_fix_kept_end(fx->music, 0, kept.digest, "alice", &ended, &error));
			g_assert_no_error(error);
			assert_q(fx, "3", "SELECT count(remove_after) FROM import_recycle");
		}
	}
}

/*
 * Spec (music): There is always a way out.  The album's folder cannot be reached
 * any more: after Stop and three tries Axis leaves the album where it is, and then
 * the library folder goes, with a page that said what stays.
 */
static void
test_root_way_out(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *aside = g_strconcat(fx->folder, ".away", NULL);
	guint i;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	g_assert_cmpint(g_rename(fx->folder, aside), ==, 0);
	stop_run(fx);
	for (i = 0; i < 3; i++) {
		assert_stays(fx, TRUE, NULL);
		later(fx);
		run_once(fx);
	}
	assert_album(fx, "part_written not_reached");
	assert_stays(fx, FALSE, "Fix tags left files of albums in it where they were");
	g_assert_cmpint(g_rename(aside, fx->folder), ==, 0);
	root_goes(fx);
	assert_names(fx, 1, "W O O");
	assert_names(fx, 2, "O - -");
	assert_album(fx, "part_written root_removed");
}

/* The disk is gone for good: it goes with an album in hand once the page said
 * so, and the album's row keeps where each file was.  A disk that is there is not
 * gone for good, whatever a form says. */
static void
test_disk_gone(Fixture *fx, gconstpointer data)
{
	const gint64 volume = the_volume(fx);
	g_autofree gchar *aside = g_strconcat(fx->disk, ".away", NULL);
	g_autofree gchar *listed = NULL;
	g_autoptr(GError) error = NULL;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	listed = listed_now(fx, 0, volume);
	g_assert_false(axis_storage_remove_volume_told(fx->t->storage, volume, TRUE, TRUE, listed, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_cmpint(g_rename(fx->disk, aside), ==, 0);
	g_assert_false(axis_storage_remove_volume_told(fx->t->storage, volume, TRUE, FALSE, NULL, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_true(axis_storage_remove_volume_told(fx->t->storage, volume, TRUE, TRUE, listed, &error));
	g_assert_no_error(error);
	assert_album(fx, "part_written root_removed");
	assert_q(fx, "t", "SELECT said LIKE 'Look at %/music/" FOLDER "/01.mp3, at .axis-partial-2% beside it, and at"
		" %/.axis-recycle/music/%/01.mp3. Axis left them as they are.' FROM music_tag_file WHERE step = 'stuck'");
	/* The run is over with it, and holds nothing. */
	run_once(fx);
	assert_q(fx, "done", "SELECT state FROM music_tag_run");
	g_assert_cmpint(g_rename(aside, fx->disk), ==, 0);
	assert_names(fx, 1, "W O O");
}

/* The library folder goes between the album's checks and its begin (@data: the
 * point), or before the run comes to it: nothing is written, and the run ends. */
static void
test_root_first(Fixture *fx, gconstpointer data)
{
	const gchar *point = data;

	ready(fx);
	if (point != NULL)
		at(fx, point, NULL, root_goes, 0, FALSE);
	else
		root_goes(fx);
	run_once(fx);
	assert_names(fx, 1, "O - -");
	assert_names(fx, 3, "O - -");
	assert_album(fx, "not_written root_removed");
	assert_q(fx, "done", "SELECT state FROM music_tag_run");
}

/* The same of an undo that a person confirmed: it ends, and says why. */
static void
test_root_undo(Fixture *fx, gconstpointer data)
{
	const gchar *point = data;
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	ready(fx);
	run_once(fx);
	g_assert_true(axis_music_fix_undo_look(fx->music, 1, 0, FALSE, &undo, &error));
	g_assert_true(axis_music_fix_undo_confirm(fx->music, 1, 0, FALSE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	if (g_strcmp0(point, "undoing") == 0) {
		/* (In hand: it stays.) */
		crash_at(fx, point);
		assert_stays(fx, TRUE, "stop the run or the undo");
		run_once(fx);
		assert_album(fx, "undone");
		root_goes(fx);
		assert_names(fx, 1, "O - W");
		return;
	}
	if (point != NULL)
		at(fx, point, NULL, root_goes, 0, FALSE);
	else
		root_goes(fx);
	run_once(fx);
	assert_names(fx, 1, "W - O");
	assert_album(fx, "written");
	assert_q(fx, "root_removed done", "SELECT concat_ws(' ', a.undo_left, u.state) FROM music_tag_album a, music_tag_undo u");
}

/* A removal waits for a begin that has the library folder's row, and then finds
 * the album in hand. */
static gpointer
begins_later(gpointer data)
{
	Fixture *fx = data;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);

	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM library_root FOR KEY SHARE", 0, NULL, NULL, &error));
	g_atomic_int_set(&fx->locked, 1);
	g_usleep(G_USEC_PER_SEC);
	g_assert_true(axis_db_conn_exec(conn, "UPDATE music_tag_album SET state = 'writing'", 0, NULL, NULL, &error));
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	return NULL;
}

static void
test_root_race(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	ready(fx);
	fx->thread = g_thread_new("begin", begins_later, fx);
	while (g_atomic_int_get(&fx->locked) == 0)
		g_usleep(1000);
	g_assert_false(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, NULL, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_thread_join(fx->thread);
	fx->thread = NULL;
}

/* Fix tags was never on: nothing is said, and the folder goes as it always
 * went. */
static void
test_root_never_on(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) none = NULL;
	g_autoptr(GError) error = NULL;

	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	/* (Another module's file in a recycle folder is none of its.) */
	sql(fx, "INSERT INTO import_recycle (volume_id, original_path, recycle_path, size, inode, how, state) SELECT id, 'x.mp3',"
		" '.axis-recycle/x.mp3', 1, 1, 'linked', 'kept' FROM volume");
	g_assert_true(axis_library_renames_place(fx->t->pool, NULL, 0, the_volume(fx), &none, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(none->len, ==, 0);
	g_assert_true(axis_storage_remove_root(fx->t->storage, fx->root_id, &error));
	g_assert_no_error(error);
	assert_names(fx, 1, "O - -");
}

/* Stop pressed, and @n jobs more, each once its wait is over. */
static void
stop_and_wait(
	Fixture *fx,
	guint    n
){
	guint i;

	stop_run(fx);
	for (i = 0; i < n; i++) {
		later(fx);
		run_once(fx);
	}
}

/* Axis ended in the middle of a song (@data: where), and a program keeps that
 * song open.  A person stops the run: the page says that Axis tries three times
 * and leaves the files where they are, and that the folder can go then. */
static void
test_stop_kept_open(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	guint i;

	ready(fx);
	crash_at(fx, data);
	path = song_path(fx, 1);
	fx->held = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
	g_assert_cmpint(fx->held, >=, 0);
	/* (Before the two names were exchanged, the song is the original still, and is
	 * let be at once.) */
	if (strcmp(data, "linked") == 0) {
		stop_and_wait(fx, 1);
		assert_q(fx, "planned stopped", "SELECT concat_ws(' ', a.state, a.reason, r.state) FROM music_tag_album a,"
			" music_tag_run r");
		assert_others_back(fx);
		assert_names(fx, 1, "O - -");
		root_goes(fx);
		return;
	}
	/* (As long as nobody stops it, it waits.) */
	for (i = 0; i < 4; i++) {
		later(fx);
		run_once(fx);
	}
	assert_stays(fx, TRUE, NULL);
	stop_and_wait(fx, 2);
	assert_stays(fx, TRUE, NULL);
	later(fx);
	run_once(fx);
	assert_album(fx, "part_written kept_open");
	assert_q(fx, "stopped", "SELECT state FROM music_tag_run");
	/* The others have their originals, and each file is there. */
	assert_others_back(fx);
	assert_names(fx, 1, "W O O");
	root_goes(fx);
}

/* The form says that the disk is gone for good.  It is back, and an album is
 * begun between the look at the albums and the locks of the removal. */
static void
test_disk_race(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gboolean gone;

	(void)data;
	ready(fx);
	fx->thread = g_thread_new("begin", begins_later, fx);
	while (g_atomic_int_get(&fx->locked) == 0)
		g_usleep(1000);
	gone = axis_storage_remove_volume_told(fx->t->storage, the_volume(fx), TRUE, TRUE, NULL, &error);
	g_thread_join(fx->thread);
	fx->thread = NULL;
	g_assert_false(gone);
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	/* (Since the disk is there, not since the page did not list it.) */
	g_assert_nonnull(strstr(error->message, "Fix tags has the files of an album in it in hand"));
}

/* The same disk is not there at the look, but the job of the run has its files'
 * lock: it works there, and the disk is not gone. */
static void
test_disk_in_use(Fixture *fx, gconstpointer data)
{
	const gint64 volume = the_volume(fx);
	g_autofree gchar *aside = g_strconcat(fx->disk, ".away", NULL);
	g_autofree gchar *listed = NULL;
	g_autofree gchar *lock = g_strdup_printf("SELECT 1 FROM (SELECT pg_advisory_xact_lock_shared(hashtext('axis.library.volume'),"
		" %" G_GINT64_FORMAT ")) x", volume);
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	listed = listed_now(fx, 0, volume);
	g_assert_cmpint(g_rename(fx->disk, aside), ==, 0);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, lock, 0, NULL, NULL, &error));
	g_assert_false(axis_storage_remove_volume_told(fx->t->storage, volume, TRUE, TRUE, listed, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_clear_error(&error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_true(axis_storage_remove_volume_told(fx->t->storage, volume, TRUE, TRUE, listed, &error));
	g_assert_no_error(error);
	g_assert_cmpint(g_rename(aside, fx->disk), ==, 0);
}

/* The album is no longer in Axis, and its originals are on the disk: nothing but
 * the record that goes with the disk says where, so that a disk that is there
 * stays until they are let go. */
static void
test_disk_holds_alone(Fixture *fx, gconstpointer data)
{
	const gint64 volume = the_volume(fx);
	g_autofree gchar *aside = g_strconcat(fx->disk, ".away", NULL);
	g_autofree gchar *listed = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	ready(fx);
	run_once(fx);
	sql(fx, "DELETE FROM music_tag_plan");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL");
	listed = listed_now(fx, 0, volume);
	/* (Whatever the form says of the disk.) */
	for (i = 0; i < 2; i++) {
		g_assert_false(axis_storage_remove_volume_told(fx->t->storage, volume, i == 1, TRUE, listed, &error));
		g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
		g_assert_nonnull(strstr(error->message, "albums that are no longer in Axis"));
		g_clear_error(&error);
	}
	g_assert_cmpint(g_rename(fx->disk, aside), ==, 0);
	g_assert_true(axis_storage_remove_volume_told(fx->t->storage, volume, TRUE, TRUE, listed, &error));
	g_assert_no_error(error);
	g_assert_cmpint(g_rename(aside, fx->disk), ==, 0);
}

/* A run wrote another album after the page was shown: its originals are named
 * before a person gives them up. */
static void
test_listed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	two_albums(fx);
	at(fx, "begun", NULL, stop_run, 0, FALSE);
	run_once(fx);
	before = listed_now(fx, fx->root_id, 0);
	now = listed_now(fx, fx->root_id, 0);
	g_assert_cmpstr(before, ==, now);
	g_assert_true(axis_music_fix_go_on_look(fx->music, 1, &go, &error));
	g_assert_true(axis_music_fix_go_on_confirm(fx->music, 1, go.batch.digest, "bob", &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	g_assert_false(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, before, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "This changed since the page was shown"));
	g_assert_nonnull(strstr(error->message, "Tidewater Hours: 3 original files in"));
	g_clear_error(&error);
	g_assert_false(axis_storage_remove_volume_told(fx->t->storage, the_volume(fx), FALSE, TRUE, before, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_original WHERE reason IS NOT NULL");
	root_goes(fx);
}

/* Axis ended in the middle of a song's undo, and a program keeps another song of
 * the album open, which the undo did not come to yet: the undo ends after three
 * tries, with the others put back, and holds nothing.  (With the song that was cut
 * short held open: test_undo_cut().) */
static void
test_undo_kept_open(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	gint64 id = 0;
	guint i;

	(void)data;
	ready(fx);
	run_once(fx);
	g_assert_true(axis_music_fix_undo_look(fx->music, 1, 0, FALSE, &undo, &error));
	g_assert_true(axis_music_fix_undo_confirm(fx->music, 1, 0, FALSE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	crash_at(fx, "undoing");
	path = song_path(fx, 1);
	fx->held = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
	g_assert_cmpint(fx->held, >=, 0);
	for (i = 0; i < 3; i++) {
		assert_stays(fx, TRUE, NULL);
		later(fx);
		run_once(fx);
	}
	assert_album(fx, "part_written undo_in_part");
	assert_names(fx, 1, "W - O");
	assert_names(fx, 2, "O - W");
	assert_q(fx, "done", "SELECT state FROM music_tag_undo");
	root_goes(fx);
}

/* A removal has the library folder's row, and the job comes to the begin of an
 * album in it: the begin waits, and then writes nothing. */
static gpointer
root_leaves(gpointer data)
{
	Fixture *fx = data;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);

	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM library_root FOR UPDATE", 0, NULL, NULL, &error));
	g_atomic_int_set(&fx->locked, 1);
	g_usleep(G_USEC_PER_SEC);
	g_assert_true(axis_db_conn_exec(conn, "UPDATE music_tag_file SET root_id = NULL", 0, NULL, NULL, &error));
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	return NULL;
}

static void
root_leaves_now(Fixture *fx)
{
	fx->thread = g_thread_new("removal", root_leaves, fx);
	while (g_atomic_int_get(&fx->locked) == 0)
		g_usleep(1000);
}

static void
test_begin_waits(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	at(fx, "checked", NULL, root_leaves_now, 0, FALSE);
	run_once(fx);
	g_thread_join(fx->thread);
	fx->thread = NULL;
	assert_album(fx, "not_written root_removed");
	assert_names(fx, 1, "O - -");
	assert_names(fx, 3, "O - -");
}

/* The original of a file that was left with two names: once the library folder
 * is gone, a person can let it go as the others. */
static void
test_stuck_let_go(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *aside = g_strconcat(fx->folder, ".away", NULL);
	g_auto(AxisMusicFixKept) kept = { 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	g_assert_cmpint(g_rename(fx->folder, aside), ==, 0);
	stop_and_wait(fx, 4);
	g_assert_cmpint(g_rename(aside, fx->folder), ==, 0);
	root_goes(fx);
	time_passes(fx);
	release(fx);
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL");
	g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(kept.files, ==, 1);
}

/* An album with songs in two library folders of one disk: the page of the one
 * that goes says that no original of the album can be put back any more. */
static void
test_two_folders(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *other = g_build_filename(fx->disk, "other", NULL);
	g_autoptr(GPtrArray) places = NULL;
	g_autofree gchar *listed = NULL;
	g_auto(AxisMusicFixUndo) whole = { 0 };
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	const AxisLibraryRename *held;
	gint64 root = 0;
	gint64 id = 0;

	(void)data;
	ready(fx);
	run_once(fx);
	assert_written(fx);
	g_assert_cmpint(g_mkdir(other, 0755), ==, 0);
	root = axis_test_library_add_root(fx->t, the_volume(fx), fx->disk, "other", AXIS_MEDIA_MUSIC);
	sql(fx, "UPDATE music_tag_file SET root_id = (SELECT max(id) FROM library_root) WHERE rel_path LIKE '%/03.mp3'; UPDATE"
		" library_file SET root_id = (SELECT max(id) FROM library_root) WHERE rel_path LIKE '%/03.mp3'");
	g_assert_true(axis_library_renames_place(fx->t->pool, NULL, root, 0, &places, &error));
	g_assert_cmpuint(places->len, ==, 1);
	held = g_ptr_array_index(places, 0);
	g_assert_cmpuint(held->originals, ==, 1);
	g_assert_cmpuint(held->elsewhere, ==, 2);
	listed = axis_library_renames_listed(places);
	g_assert_true(axis_storage_remove_root_told(fx->t->storage, root, TRUE, listed, &error));
	g_assert_no_error(error);
	/* The album does not go back whole any more; the two others can. */
	g_assert_true(axis_music_fix_undo_look(fx->music, 1, 0, FALSE, &whole, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(whole.albums, ==, 0);
	g_assert_cmpuint(whole.parts, ==, 1);
	g_assert_true(axis_music_fix_undo_look(fx->music, 1, 0, TRUE, &undo, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(undo.can, ==, 2);
	g_assert_cmpuint(undo.left->len, ==, 1);
	g_assert_true(axis_music_fix_undo_confirm(fx->music, 1, 0, TRUE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_names(fx, 1, "O - W");
	assert_names(fx, 2, "O - W");
	assert_album(fx, "part_written undo_in_part");
	assert_q(fx, "root_removed done", "SELECT concat_ws(' ', a.undo_left, u.state) FROM music_tag_album a, music_tag_undo u");
}

/* Every row of the tables that Fix tags, its originals and Rename albums have,
 * without the columns that the migration brings. */
static gchar *
rows(Fixture *fx)
{
	static const gchar *const tables[] = { "music_tag_plan", "music_tag_run", "music_tag_album", "music_tag_file", "music_tag_undo",
		"music_tag_original", "music_tag_run_disk", "import_recycle", "music_move_run", "music_move_album", "music_move_file",
		"music_album", "music_file", "library_file" };
	GString *all = g_string_new(NULL);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(tables); i++) {
		g_autofree gchar *ask = g_strdup_printf("SELECT coalesce(md5(string_agg(t.x, '|' ORDER BY t.x)), '-') || count(*) FROM (SELECT"
			" (to_jsonb(r) - '{gone_on,gone_on_by,gone_on_at,left_albums,left_out,left_by}'::text[])::text AS x FROM %s r) t", tables[i]);
		g_autoptr(AxisDbResult) row = NULL;
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_db_pool_exec(fx->t->pool, ask, 0, NULL, &row, &error));
		g_assert_no_error(error);
		g_string_append_printf(all, "%s %s\n", tables[i], axis_db_result_get_text(row, 0, 0));
	}
	return g_string_free(all, FALSE);
}

/* The migration on a database with a run that was stopped, held originals and
 * a run in hand (@data): no row changes, and the run ends as it did. */
static void
test_migration(Fixture *fx, gconstpointer data)
{
	static const gchar path[] = "data/migrations/20261231063951_music_tag_go_on.sql";
	g_autofree gchar *text = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	two_albums(fx);
	if (data != NULL) {
		crash_at(fx, data);
	} else {
		at(fx, "begun", NULL, stop_run, 0, FALSE);
		run_once(fx);
	}
	sql(fx, "ALTER TABLE music_tag_album DROP COLUMN left_by; ALTER TABLE music_tag_run DROP COLUMN gone_on, DROP COLUMN gone_on_by,"
		" DROP COLUMN gone_on_at, DROP COLUMN left_albums, DROP COLUMN left_out");
	before = rows(fx);
	g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
	sql(fx, text);
	after = rows(fx);
	g_assert_cmpstr(before, ==, after);
	run_once(fx);
	if (data != NULL) {
		assert_q(fx, "done written written", STATES);
	} else {
		g_auto(AxisMusicFixGoOn) go = { 0 };
		g_autoptr(GError) error = NULL;

		assert_q(fx, "stopped written planned", STATES);
		g_assert_true(axis_music_fix_go_on_look(fx->music, 1, &go, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(go.batch.albums, ==, 0);
	}
}

/* Fix tags was never on, and there is a plan: every job and look of it, and the
 * removal of another library folder, leave each row and each file as it is. */
static void
test_root_all_never_on(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *other = g_build_filename(fx->disk, "other", NULL);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 root;

	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	g_assert_cmpint(g_mkdir(other, 0755), ==, 0);
	root = axis_test_library_add_root(fx->t, the_volume(fx), fx->disk, "other", AXIS_MEDIA_MUSIC);
	sql(fx, "INSERT INTO import_recycle (volume_id, original_path, recycle_path, size, inode, how, state) SELECT id, 'x.mp3',"
		" '.axis-recycle/x.mp3', 1, 1, 'linked', 'kept' FROM volume");
	before = rows(fx);
	run_once(fx);
	release(fx);
	g_assert_false(axis_music_fix_go_on_look(fx->music, 1, &go, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_false(axis_music_fix_go_on_confirm(fx->music, 1, "x", "bob", &error));
	g_clear_error(&error);
	g_assert_true(axis_storage_remove_root(fx->t->storage, root, &error));
	g_assert_no_error(error);
	after = rows(fx);
	g_assert_cmpstr(before, ==, after);
	assert_names(fx, 1, "O - -");
	assert_names(fx, 3, "O - -");
}

static void
undo_said(Fixture *fx, gboolean partial)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_music_fix_undo_look(fx->music, 1, 0, partial, &undo, &error));
	g_assert_true(axis_music_fix_undo_confirm(fx->music, 1, 0, partial, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
}

static void
holds(Fixture *fx, guint n)
{
	g_autofree gchar *path = song_path(fx, n);

	fx->held = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
	g_assert_cmpint(fx->held, >=, 0);
}

/* Axis ended in the middle of the undo of a song (the last, which is the first
 * to go back), and a program keeps that song open.  Its names must be read before
 * they are let be, so the undo waits for it until a person stops it; from then on
 * three tries end it. */
static void
test_undo_cut(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	ready(fx);
	run_once(fx);
	undo_said(fx, FALSE);
	crash_at(fx, "undoing");
	assert_q(fx, "undoing", "SELECT step FROM music_tag_file WHERE rel_path LIKE '%/03.%'");
	holds(fx, 3);
	for (i = 0; i < 4; i++) {
		later(fx);
		run_once(fx);
	}
	assert_stays(fx, TRUE, "stop the run or the undo");
	g_assert_true(axis_music_fix_undo_stop(fx->music, 1, &error));
	g_assert_no_error(error);
	for (i = 0; i < 3; i++) {
		assert_q(fx, "1", "SELECT count(*) FROM music_tag_album WHERE state = 'putting_back'");
		later(fx);
		run_once(fx);
	}
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_album WHERE state = 'putting_back'");
	assert_names(fx, 3, "W - O");
	root_goes(fx);
}

/* Two songs are kept open, each by a program, after Axis ended at the album's
 * end; the run is stopped. */
static void
test_stop_two_open(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	gint other;

	(void)data;
	ready(fx);
	crash_at(fx, "end");
	holds(fx, 1);
	path = song_path(fx, 3);
	other = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
	stop_and_wait(fx, 3);
	assert_album(fx, "part_written kept_open");
	assert_names(fx, 1, "W O O");
	assert_names(fx, 2, "O - W");
	assert_names(fx, 3, "W O O");
	assert_q(fx, "stopped", "SELECT state FROM music_tag_run");
	close(other);
	root_goes(fx);
}

/* Two tries are counted, and then the program closes the song: nothing is left
 * with two names, and the album is whole, one way or the other. */
static void
test_closed_in_time(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	holds(fx, 1);
	stop_and_wait(fx, 2);
	close(fx->held);
	fx->held = -1;
	later(fx);
	run_once(fx);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file WHERE step = 'stuck'");
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_album WHERE state IN ('written', 'put_back')");
}

/* The song that was left with both names: its original is never let go of while
 * nobody decided, whatever time passes, and the page says where the files are. */
static void
test_left_is_held(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	holds(fx, 1);
	stop_and_wait(fx, 3);
	assert_album(fx, "part_written kept_open");
	close(fx->held);
	fx->held = -1;
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	for (i = 0; i < 3; i++) {
		time_passes(fx);
		release(fx);
		cleanup(fx);
	}
	assert_names(fx, 1, "W O O");
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_file f JOIN import_recycle c ON c.id = f.recycle_id WHERE c.state = 'kept' AND"
		" c.remove_after IS NULL AND f.step = 'stuck' AND f.said LIKE '%which Axis left as they are%'");
}

/* A person tried again: a new comparison and run write the album whole, with the
 * song that was left.  Then the time passes: each song is whole. */
static void
test_left_then_written(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	holds(fx, 1);
	stop_and_wait(fx, 3);
	close(fx->held);
	fx->held = -1;
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);

		g_assert_nonnull(scan);
	}
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t,
		"SELECT id FROM music_album"), "alice", &fx->plan, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_compare(fx->music, axis_test_library_n(fx->t, "SELECT max(id) FROM music_tag_album"), NULL,
		&error));
	g_assert_no_error(error);
	confirm(fx, NULL);
	run_once(fx);
	assert_q(fx, "part_written written", "SELECT string_agg(state, ' ' ORDER BY id) FROM music_tag_album");
	for (i = 0; i < 2; i++) {
		time_passes(fx);
		release(fx);
	}
	/* No song is lost: each has a file under its name. */
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);

		g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	}
}

/* An album was removed from Axis as a person removes it. */
static void
album_removed(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	ready(fx);
	run_once(fx);
	g_assert_true(axis_music_remove(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice", &error));
	g_assert_no_error(error);
}

/* The disk that is there is refused, and the first way that the refusal names is
 * one that a person can go now: the page has each original, with its place, and
 * once they let them go there, the disk can go.  No file is deleted. */
static void
lets_go(Fixture *fx)
{
	const gint64 volume = the_volume(fx);
	g_autofree gchar *listed = listed_now(fx, 0, volume);
	g_autofree gchar *after = NULL;
	g_auto(AxisMusicFixKept) kept = { 0 };
	g_auto(AxisMusicFixKept) ended = { 0 };
	g_autoptr(GError) error = NULL;
	const AxisMusicFixKeptAlbum *album;
	guint i;

	g_assert_false(axis_storage_remove_volume_told(fx->t->storage, volume, FALSE, TRUE, listed, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "Open Originals that Axis keeps, under Music, Tag plans, and let them go there"));
	g_assert_nonnull(strstr(error->message, "remove the disk as gone for good"));
	g_clear_error(&error);
	g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(kept.files, ==, SONGS);
	g_assert_cmpuint(kept.albums->len, ==, 1);
	album = g_ptr_array_index(kept.albums, 0);
	g_assert_false(album->there);
	g_assert_cmpint(album->until, >, 0);
	g_assert_cmpuint(album->places->len, ==, SONGS);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = recycle_path(fx, i);
		g_autofree gchar *place = g_strdup_printf("%02u.mp3: %s", i, path);

		g_assert_cmpstr(g_ptr_array_index(album->places, i - 1), ==, place);
	}
	g_assert_true(axis_music_fix_kept_end(fx->music, 0, kept.digest, "alice", &ended, &error));
	g_assert_no_error(error);
	after = listed_now(fx, 0, volume);
	g_assert_true(axis_storage_remove_volume_told(fx->t->storage, volume, FALSE, TRUE, after, &error));
	g_assert_no_error(error);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = recycle_path(fx, i);

		g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	}
}

static void
test_disk_let_go(Fixture *fx, gconstpointer data)
{
	(void)data;
	album_removed(fx);
	lets_go(fx);
}

/* The same, and the time passes: the disk can go then, and there is no state
 * without a way out.  (@data: the songs are gone from the folder too.) */
static void
test_disk_time_over(Fixture *fx, gconstpointer data)
{
	const gint64 volume = the_volume(fx);
	g_autofree gchar *listed = NULL;
	g_autoptr(GError) error = NULL;

	album_removed(fx);
	if (data != NULL) {
		g_autofree gchar *aside = g_strconcat(fx->folder, ".away", NULL);

		g_assert_cmpint(g_rename(fx->folder, aside), ==, 0);
	}
	sql(fx, "UPDATE music_tag_original SET until = now() - interval '1 minute' WHERE until IS NOT NULL");
	release(fx);
	if (data != NULL) {
		g_auto(AxisMusicFixKept) kept = { 0 };
		g_auto(AxisMusicFixKept) done = { 0 };

		g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(kept.files, ==, SONGS);
		g_assert_true(axis_music_fix_kept_end(fx->music, 0, kept.digest, "alice", &done, &error));
		g_assert_no_error(error);
	}
	listed = listed_now(fx, 0, volume);
	g_assert_true(axis_storage_remove_volume_told(fx->t->storage, volume, FALSE, TRUE, listed, &error));
	g_assert_no_error(error);
}

/* The same, and the disk is there but may only be read, as a failing disk that the
 * system mounted again so: no look comes to the originals, however long it takes.
 * (Read-only storage stands for it here: the job asks for the same.) */
static void
test_disk_read_only(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	album_removed(fx);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	for (i = 0; i < 3; i++) {
		sql(fx, "UPDATE music_tag_original SET until = now() - interval '1 minute' WHERE until IS NOT NULL");
		release(fx);
	}
	lets_go(fx);
}

static gint64 the_other;

static void
other_goes(Fixture *fx)
{
	g_autofree gchar *listed = listed_now(fx, the_other, 0);
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_storage_remove_root_told(fx->t->storage, the_other, TRUE, listed, &error));
	g_assert_no_error(error);
}

static void
two_roots(Fixture *fx)
{
	g_autofree gchar *other = g_build_filename(fx->disk, "other", NULL);

	ready(fx);
	run_once(fx);
	g_assert_cmpint(g_mkdir(other, 0755), ==, 0);
	the_other = axis_test_library_add_root(fx->t, the_volume(fx), fx->disk, "other", AXIS_MEDIA_MUSIC);
	sql(fx, "UPDATE music_tag_file SET root_id = (SELECT max(id) FROM library_root) WHERE rel_path LIKE '%/03.mp3'; UPDATE"
		" library_file SET root_id = (SELECT max(id) FROM library_root) WHERE rel_path LIKE '%/03.mp3'");
}

/* The folder of one of the songs goes between the undo's look and its begin.
 * (@data: "Put back the files that can be" was ticked.) */
static void
test_folder_in_undo(Fixture *fx, gconstpointer data)
{
	two_roots(fx);
	{
		g_autofree gchar *to = g_build_filename(fx->disk, "other", FOLDER, NULL);
		g_autofree gchar *from = song_path(fx, 3);
		g_autofree gchar *song = g_build_filename(to, "03.mp3", NULL);

		g_assert_cmpint(g_mkdir_with_parents(to, 0755), ==, 0);
		g_assert_cmpint(g_rename(from, song), ==, 0);
	}
	undo_said(fx, data != NULL);
	at(fx, data != NULL ? "undo-checked" : "undo-proven", NULL, other_goes, 0, FALSE);
	run_once(fx);
	assert_q(fx, "root_removed done", "SELECT concat_ws(' ', a.undo_left, u.state) FROM music_tag_album a, music_tag_undo u");
	assert_names(fx, 1, data != NULL ? "O - W" : "W - O");
	assert_names(fx, 2, data != NULL ? "O - W" : "W - O");
	/* The original of the one that stays is held. */
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_file f JOIN import_recycle c ON c.id = f.recycle_id WHERE f.rel_path LIKE"
		" '%/03.mp3' AND c.state = 'kept' AND c.remove_after IS NULL");
}

/* One of an album's two library folders goes, and the time of the originals
 * passes: none is let go of by itself, and a person can let each go. */
static void
test_two_folders_time(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixKept) kept = { 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	two_roots(fx);
	other_goes(fx);
	looks_right(fx);
	time_passes(fx);
	release(fx);
	release(fx);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL");
	g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(kept.files, ==, SONGS);
}

/* One original got an end after the page was shown: the page did not say that it
 * would be deleted. */
static void
test_listed_ends(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autoptr(GError) error = NULL;

	(void)data;
	ready(fx);
	run_once(fx);
	before = listed_now(fx, fx->root_id, 0);
	sql(fx, "UPDATE import_recycle SET remove_after = now() + interval '1 day' WHERE id = 1");
	g_assert_false(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, before, &error));
	g_assert_error(error, AXIS_STORAGE_ERROR, AXIS_STORAGE_ERROR_REFUSED);
	root_goes(fx);
}

/* An album with songs in two library folders, one of which was removed, was undone
 * in part.  Then the power went, and the disk lost the exchange of a song's names,
 * whose record says that it is made.  The hourly job makes it again, as it does for
 * an album in one folder.  (@data: the album is in one.) */
static void
test_power_after_part(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *song = NULL;
	g_autofree gchar *kept = NULL;
	g_autofree gchar *aside = NULL;

	two_roots(fx);
	if (data == NULL)
		other_goes(fx);
	else
		sql(fx, "UPDATE music_tag_file SET root_id = (SELECT min(id) FROM library_root); UPDATE library_file SET root_id ="
			" (SELECT min(id) FROM library_root)");
	undo_said(fx, TRUE);
	run_once(fx);
	assert_names(fx, 1, "O - W");
	song = song_path(fx, 1);
	kept = recycle_path(fx, 1);
	aside = g_strconcat(kept, ".aside", NULL);
	g_assert_cmpint(g_rename(song, aside), ==, 0);
	g_assert_cmpint(g_rename(kept, song), ==, 0);
	g_assert_cmpint(g_rename(aside, kept), ==, 0);
	assert_names(fx, 1, "W - O");
	sql(fx, "UPDATE music_tag_file SET step_boot = 'before', proof_boot = 'before' WHERE step = 'undone'");
	release(fx);
	assert_names(fx, 1, "O - W");
	sql(fx, "UPDATE import_recycle SET remove_after = now() - interval '1 minute' WHERE remove_after IS NOT NULL");
	cleanup(fx);
	release(fx);
	assert_names(fx, 1, "O - -");
}

/* The run was not stopped; Fix tags was switched off: the same end. */
static void
test_switched_off_kept_open(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	ready(fx);
	crash_at(fx, "exchanged");
	holds(fx, 1);
	set_on(fx, "false");
	for (i = 0; i < 3; i++) {
		later(fx);
		run_once(fx);
	}
	assert_album(fx, "part_written kept_open");
	assert_names(fx, 1, "W O O");
	assert_others_back(fx);
	root_goes(fx);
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
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-album-removed-put-back", Fixture, "Tx", test_album_removed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-album-forgotten", Fixture, "by hand", test_album_removed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/part-written-held", Fixture, NULL, test_part_written);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-comes-back", Fixture, NULL, test_room_comes_back);
	AXIS_TEST_ADD_DB_CASE("/music/fix/retention-each-album", Fixture, NULL, test_each_album);
	AXIS_TEST_ADD_DB_CASE("/music/fix/writer-error-goes-on", Fixture, NULL, test_writer_error);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-share-wait", Fixture, NULL, test_share_wait);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-paused-for-import", Fixture, NULL, test_import_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-noted-at-go-on", Fixture, NULL, test_room_taken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-song-back", Fixture, NULL, test_song_back);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-changed-at-last", Fixture, NULL, test_changed_at_last);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-flac", Fixture, NULL, test_flac);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-flac-broken", Fixture, "broken", test_flac);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-other-disk", Fixture, NULL, test_other_disk);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-press-at-last", Fixture, NULL, test_press_at_last);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-removed-least", Fixture, NULL, test_removed_least);
	AXIS_TEST_ADD_DB_CASE("/music/fix/release-pass-unloadable", Fixture, NULL, test_unloadable);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-large-first", Fixture, NULL, test_large_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/room-held-for-good", Fixture, NULL, test_held_for_good);
	AXIS_TEST_ADD_DB_CASE("/music/fix/switched-off-stops", Fixture, NULL, test_switched_off);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/release-cut-short-exchanged", Fixture, "file", test_attack_cut_short);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/release-emptied", Fixture, NULL, test_attack_emptied);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/release-emptied-scanned", Fixture, "scanned", test_attack_emptied);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/release-emptied-saved", Fixture, "saved", test_attack_emptied);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/release-last-damaged", Fixture, NULL, test_attack_last_damaged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/release-cut-short", Fixture, NULL, test_attack_cut_short);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/remove-song-gone", Fixture, "s", test_attack_removed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/remove-damaged", Fixture, "dB", test_attack_removed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/release-later-run-writing", Fixture, "writing", test_attack_later_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/release-later-run-part", Fixture, "part_written", test_attack_later_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/off-while-waiting", Fixture, NULL, test_attack_off_waiting);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack/stop-stale-job", Fixture, NULL, test_attack_stale_job);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/folder-link", Fixture, NULL, b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/folder-denied", Fixture, "denied", b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/no-lease", Fixture, NULL, b_no_lease);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/flac-streaminfo", Fixture, NULL, b_streaminfo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/mp3-tag-size", Fixture, NULL, b_tag_size);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/both-gone", Fixture, NULL, b_both_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/emptied-before-cleanup", Fixture, NULL, b_between);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/emptied-before-cleanup-removed", Fixture, "removed", b_between);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/stands-disk-away", Fixture, NULL, b_stands_away);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/picture-broken", Fixture, "broken", b_picture);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/picture-whole", Fixture, "whole", b_picture);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/block-added", Fixture, "application", b_picture);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/audio-hidden-flac", Fixture, "sync", b_picture);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/audio-hidden-mp3", Fixture, NULL, b_zeros);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/changed-while-compared", Fixture, "song", b_while);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/original-while-compared", Fixture, "original", b_while);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/person-ends", Fixture, NULL, b_person_ends);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/person-ends-removed", Fixture, "removed", b_person_ends);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/person-ends-forgotten", Fixture, "forgotten", b_person_ends);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/deleted-by-hand", Fixture, NULL, b_all_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/deleted-by-hand-removed", Fixture, "removed", b_all_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/deleted-by-hand-forgotten", Fixture, "forgotten", b_all_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/migration-end", Fixture, NULL, b_migration);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/never-on", Fixture, NULL, b_never_on);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-half", Fixture, "half", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-byte", Fixture, "byte", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-byte-boot", Fixture, "byte-boot", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-empty-boot", Fixture, "empty-boot", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-mp3", Fixture, "mp3", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-half-removed", Fixture, "half-removed", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-byte-removed", Fixture, "byte-removed", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-empty-removed", Fixture, "empty-removed", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/broken-mp3-boot-removed", Fixture, "mp3-boot-removed", b_broken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/tagged-none", Fixture, "none", b_tagged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/tagged-v22", Fixture, "v22", b_tagged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/tagged-ape", Fixture, "ape", b_tagged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/kept-open", Fixture, NULL, b_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/kept-open-original", Fixture, "B", b_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/one-held", Fixture, NULL, b_one_held);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/in-hand", Fixture, "exchanged", test_root_in_hand);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/in-hand-begun", Fixture, "begun", test_root_in_hand);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/way-out", Fixture, NULL, test_root_way_out);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/disk-gone", Fixture, NULL, test_disk_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/before-the-run", Fixture, NULL, test_root_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/at-the-checks", Fixture, "checked", test_root_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/before-the-undo", Fixture, NULL, test_root_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/at-the-undo", Fixture, "undo-proven", test_root_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/undo-in-hand", Fixture, "undoing", test_root_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/beside-a-begin", Fixture, NULL, test_root_race);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/never-on", Fixture, NULL, test_root_never_on);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/stop-kept-open", Fixture, "exchanged", test_stop_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/stop-kept-open-linked", Fixture, "linked", test_stop_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/stop-kept-open-end", Fixture, "end", test_stop_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/undo-kept-open", Fixture, NULL, test_undo_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/disk-race", Fixture, NULL, test_disk_race);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/disk-in-use", Fixture, NULL, test_disk_in_use);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/disk-holds-alone", Fixture, NULL, test_disk_holds_alone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/begin-waits", Fixture, NULL, test_begin_waits);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/stuck-let-go", Fixture, NULL, test_stuck_let_go);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/two-folders", Fixture, NULL, test_two_folders);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/listed", Fixture, NULL, test_listed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/all-never-on", Fixture, NULL, test_root_all_never_on);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on-migration/stopped", Fixture, NULL, test_migration);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on-migration/in-hand", Fixture, "exchanged", test_migration);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/undo-cut-kept-open", Fixture, NULL, test_undo_cut);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/stop-two-open", Fixture, NULL, test_stop_two_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/closed-in-time", Fixture, NULL, test_closed_in_time);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/left-is-held", Fixture, NULL, test_left_is_held);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/left-then-written", Fixture, NULL, test_left_then_written);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/disk-let-go", Fixture, NULL, test_disk_let_go);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/disk-time-over", Fixture, NULL, test_disk_time_over);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/disk-time-over-no-songs", Fixture, "gone", test_disk_time_over);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/disk-read-only", Fixture, NULL, test_disk_read_only);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/folder-in-undo", Fixture, NULL, test_folder_in_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/folder-in-undo-part", Fixture, "part", test_folder_in_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/two-folders-time", Fixture, NULL, test_two_folders_time);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/listed-ends", Fixture, NULL, test_listed_ends);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/power-after-part", Fixture, NULL, test_power_after_part);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/power-after-part-one-folder", Fixture, "one", test_power_after_part);
	AXIS_TEST_ADD_DB_CASE("/music/fix/root/switched-off-kept-open", Fixture, NULL, test_switched_off_kept_open);
	return g_test_run();
}
