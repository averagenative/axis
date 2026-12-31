/*
 * test-music-fix-go-on.c - Fix tags: a run that ended early goes on at a
 * person's word
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (openspec/changes/add-music-module, task 8.17; design.md section 13, A run,
 * and one file's write.)  The two albums and what their songs' names hold:
 * axis-test-fix-tags.h.  "Copperfen Nights" is the first that a run comes to,
 * "Tidewater Hours" the second.
 */

#include "axis-test-fix-tags.h"

/* ── Helpers ────────────────────────────────────────────────────── */

#define RUN 1

static void
look(
	Fixture           *fx,
	AxisMusicFixGoOn  *go
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_fix_go_on_look(fx->music, RUN, go, &error));
	g_assert_no_error(error);
}

/* A person's yes that the run goes on, as the page shows it. */
static void
go_on(Fixture *fx)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;

	look(fx, &go);
	g_assert_cmpstr(go.blocked, ==, NULL);
	g_assert_true(axis_music_fix_go_on_confirm(fx->music, RUN, go.batch.digest, "bob", &error));
	g_assert_no_error(error);
}

/* One that is refused with @code, and leaves the run as it is. */
static void
refused(
	Fixture     *fx,
	const gchar *digest,
	gint         code
){
	g_autoptr(GError) error = NULL;
	const gint64 gone_on = axis_test_library_n(fx->t, "SELECT gone_on FROM music_tag_run WHERE id = 1");

	g_assert_false(axis_music_fix_go_on_confirm(fx->music, RUN, digest, "bob", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, code);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT gone_on FROM music_tag_run WHERE id = 1"), ==, gone_on);
}

static void
stop_comes(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_fix_run_stop(fx->music, RUN, &error));
	g_assert_no_error(error);
}

/* The run is stopped once its first album is begun, which is finished. */
static void
stopped(Fixture *fx)
{
	two_albums(fx);
	at(fx, "begun", NULL, stop_comes, 0, FALSE);
	run_once(fx);
	assert_q(fx, "stopped written planned", STATES);
	assert_names(fx, 1, "W - O");
}

static gchar *
second_path(
	Fixture *fx,
	guint    n
){
	return g_strdup_printf("%s/music/" SECOND_FOLDER "/0%u.mp3", fx->disk, n);
}

/* Whether the song @n of the second album has the bytes that it had. */
static gboolean
second_is_old(
	Fixture *fx,
	guint    n
){
	g_autofree gchar *path = second_path(fx, n);
	g_autoptr(GBytes) bytes = bytes_of(path);

	return g_bytes_equal(bytes, fx->bytes[n]);
}

static void
assert_second(
	Fixture  *fx,
	gboolean  old
){
	guint i;

	for (i = 1; i <= SONGS; i++)
		g_assert_cmpint(second_is_old(fx, i), ==, old);
}

/* What the first album's three files are, to see that nothing touches them. */
static void
inodes(
	Fixture *fx,
	ino_t   *inode
){
	guint i;

	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);
		struct stat st;

		g_assert_cmpint(g_stat(path, &st), ==, 0);
		inode[i] = st.st_ino;
	}
}

/* A person's yes to undo the run, or one album of it, and the job of that. */
static void
undo_run(
	Fixture *fx,
	gint64   album
){
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_music_fix_undo_look(fx->music, RUN, album, FALSE, &undo, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_undo_confirm(fx->music, RUN, album, FALSE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	run_once(fx);
}

/* ── It goes on ─────────────────────────────────────────────────── */

/*
 * Spec (music): A stopped run goes on.  The run stops after one of two albums.
 * Nothing is done until a person says so; then it is the same run that writes
 * the other album, and the first one's files stay as they are.
 */
static void
test_rest(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_auto(AxisMusicFixGoOn) after = { 0 };
	ino_t before[SONGS + 1];
	ino_t now[SONGS + 1];
	guint i;

	(void)data;
	stopped(fx);
	inodes(fx, before);
	run_once(fx);
	assert_q(fx, "stopped written planned", STATES);
	assert_second(fx, TRUE);
	look(fx, &go);
	g_assert_cmpstr(go.blocked, ==, NULL);
	g_assert_true(go.ended);
	g_assert_cmpuint(go.batch.albums, ==, 1);
	g_assert_cmpuint(go.batch.files, ==, SONGS);
	g_assert_cmpuint(go.batch.fits, ==, 1);
	g_assert_cmpuint(go.batch.disks->len, ==, 1);
	g_assert_cmpint(go.batch.bytes, ==, axis_test_library_n(fx->t, "SELECT sum(f.size) FROM music_tag_file f JOIN music_tag_album"
		" a ON a.id = f.tag_album_id WHERE a.state = 'planned'"));
	g_assert_cmpuint(go.written, ==, 1);
	g_assert_cmpuint(go.written_files, ==, SONGS);
	g_assert_cmpuint(go.again, ==, 0);
	g_assert_cmpuint(go.out, ==, 0);
	g_assert_cmpuint(go.ask.groups, ==, ALL_GROUPS);
	/* The room of the disk is measured anew. */
	sql(fx, "UPDATE music_tag_run_disk SET room = 1, paused = true");
	go_on(fx);
	assert_q(fx, "waiting written planned", STATES);
	assert_q(fx, "bob 1", "SELECT concat_ws(' ', gone_on_by, gone_on) FROM music_tag_run");
	assert_second(fx, TRUE);
	/* The second press of a double click. */
	refused(fx, go.batch.digest, AXIS_MUSIC_ERROR_IN_FLIGHT);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_run");
	assert_second(fx, FALSE);
	inodes(fx, now);
	for (i = 1; i <= SONGS; i++) {
		g_assert_true(now[i] == before[i]);
		assert_names(fx, i, "W - O");
	}
	assert_q(fx, "6", "SELECT count(*) FROM import_recycle WHERE state = 'kept'");
	assert_q(fx, "1 1", "SELECT string_agg(n::text, ' ') FROM (SELECT count(*) AS n FROM music_event WHERE kind = 'tags_written'"
		" GROUP BY album_id) x");
	/* Nothing is left, and the old yes is worth nothing. */
	look(fx, &after);
	g_assert_cmpuint(after.batch.albums, ==, 0);
	g_assert_nonnull(after.blocked);
	refused(fx, go.batch.digest, AXIS_MUSIC_ERROR_EXPIRED);
}

/* Stopped again before its job, it can go on again, with a yes of its own. */
static void
test_twice(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };

	(void)data;
	stopped(fx);
	look(fx, &go);
	go_on(fx);
	stop_comes(fx);
	run_once(fx);
	assert_q(fx, "stopped written planned", STATES);
	assert_second(fx, TRUE);
	refused(fx, go.batch.digest, AXIS_MUSIC_ERROR_EXPIRED);
	go_on(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	assert_q(fx, "2", "SELECT gone_on FROM music_tag_run");
}

/* Fix tags was switched off while the run went on, which ended it. */
static void
test_switched_off(Fixture *fx, gconstpointer data)
{
	(void)data;
	two_albums(fx);
	set_on(fx, "false");
	run_once(fx);
	assert_q(fx, "stopped planned planned", STATES);
	set_on(fx, "true");
	go_on(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
}

/* The run left an album for want of room, and the room is there again.  With
 * no room, nothing is confirmed. */
static void
test_room(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) full = { 0 };
	g_auto(AxisMusicFixGoOn) go = { 0 };

	(void)data;
	ready(fx);
	sql(fx, "INSERT INTO import_recycle (volume_id, original_path, recycle_path, size, inode, how, state, owner_module,"
		" owner_id, owner_items) SELECT f.volume_id, 'music/made-up.mp3', '.axis-recycle/made-up.mp3', 1000000000000000, 1, 'linked',"
		" 'kept', 'music', a.id, '{}' FROM library_file f, music_album a LIMIT 1;"
		"UPDATE music_tag_file SET recycle_id = (SELECT max(id) FROM import_recycle) WHERE id = (SELECT min(id) FROM"
		" music_tag_file)");
	run_once(fx);
	assert_album(fx, "not_written share_full");
	look(fx, &full);
	g_assert_cmpuint(full.batch.albums, ==, 1);
	g_assert_cmpstr(full.blocked, ==, AXIS_MUSIC_FIX_NO_ROOM);
	refused(fx, full.batch.digest, AXIS_MUSIC_ERROR_REFUSED);
	assert_album(fx, "not_written share_full");
	sql(fx, "UPDATE import_recycle SET state = 'removed'; UPDATE music_tag_file SET recycle_id = NULL");
	look(fx, &go);
	g_assert_cmpuint(go.again, ==, 1);
	g_assert_cmpuint(go.out, ==, 0);
	go_on(fx);
	run_once(fx);
	assert_written(fx);
}

/* ── What changed meanwhile ─────────────────────────────────────── */

/*
 * Spec (music): An album changed since the run stopped.  A song of it was saved
 * by another program: the run that goes on finds that before it writes, leaves
 * the whole album as it is, and says so.
 */
static void
test_changed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;

	(void)data;
	stopped(fx);
	path = second_path(fx, 2);
	append_to(path);
	go_on(fx);
	run_once(fx);
	assert_q(fx, "done written not_written", STATES);
	assert_q(fx, "changed_since_plan", "SELECT reason FROM music_tag_album WHERE state = 'not_written'");
	g_assert_true(second_is_old(fx, 1));
	g_assert_true(second_is_old(fx, 3));
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle");
	/* (It changed: no Go on brings it back.) */
	{
		g_auto(AxisMusicFixGoOn) go = { 0 };

		look(fx, &go);
		g_assert_cmpuint(go.batch.albums, ==, 0);
	}
}

/* The album was compared again: its new plan is not what was confirmed. */
static void
test_compared_again(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) before = { 0 };
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 plan_id = 0;

	(void)data;
	stopped(fx);
	look(fx, &before);
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALBUM, axis_test_library_n(fx->t, "SELECT max(id) FROM"
		" music_album"), "alice", &plan_id, &error));
	g_assert_no_error(error);
	/* (Also while the new comparison goes on.) */
	refused(fx, before.batch.digest, AXIS_MUSIC_ERROR_EXPIRED);
	g_assert_true(axis_music_fix_compare(fx->music, axis_test_library_n(fx->t, "SELECT max(id) FROM music_tag_album"), NULL,
	        &error));
	g_assert_no_error(error);
	look(fx, &go);
	g_assert_cmpuint(go.batch.albums, ==, 0);
	g_assert_cmpuint(go.out, ==, 1);
	refused(fx, before.batch.digest, AXIS_MUSIC_ERROR_EXPIRED);
	run_once(fx);
	assert_second(fx, TRUE);
}

/* Skipped, or with a field to keep, between the page and the press (@data: what
 * the person did): nothing is confirmed, and the page names the album. */
static void
test_skipped(Fixture *fx, gconstpointer data)
{
	const gchar *const *what = data;
	g_auto(AxisMusicFixGoOn) before = { 0 };
	g_auto(AxisMusicFixGoOn) go = { 0 };

	stopped(fx);
	look(fx, &before);
	sql(fx, what[0]);
	refused(fx, before.batch.digest, AXIS_MUSIC_ERROR_EXPIRED);
	look(fx, &go);
	g_assert_cmpuint(go.batch.albums, ==, 0);
	g_assert_cmpuint(go.out, ==, 1);
	g_assert_cmpuint(axis_db_result_get_n_rows(go.outs), ==, 1);
	g_assert_cmpstr(axis_db_result_get_text(go.outs, 0, 1), ==, "Tidewater Hours");
	g_assert_cmpstr(axis_db_result_get_text(go.outs, 0, 2), ==, what[1]);
	assert_second(fx, TRUE);
}

/* One of the two that are left stays out: the other is written, and the run
 * says how many did not come along, also when they could again. */
static void
test_one_out(Fixture *fx, gconstpointer data)
{
	(void)data;
	two_albums(fx);
	stop_comes(fx);
	run_once(fx);
	assert_q(fx, "stopped planned planned", STATES);
	sql(fx, "UPDATE music_album SET tags_skipped = true WHERE id = (SELECT max(id) FROM music_album)");
	go_on(fx);
	assert_q(fx, "1", "SELECT left_out FROM music_tag_run");
	sql(fx, "UPDATE music_album SET tags_skipped = false");
	run_once(fx);
	assert_q(fx, "done written planned", STATES);
	assert_names(fx, 1, "W - O");
	assert_second(fx, TRUE);
	{
		g_auto(AxisMusicFixGoOn) go = { 0 };

		look(fx, &go);
		g_assert_cmpuint(go.batch.albums, ==, 0);
	}
}

/* Another run took the album that was left. */
static void
test_taken(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_auto(AxisMusicFixGoOn) before = { 0 };
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_auto(AxisMusicFixBatch) old = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 run = 0;

	(void)data;
	stopped(fx);
	/* (A page of the plan from before the run went on is worth nothing.) */
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &all, &old, &error));
	go_on(fx);
	stop_comes(fx);
	run_once(fx);
	g_assert_false(axis_music_fix_run_confirm(fx->music, fx->plan, &all, old.digest, "alice", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	look(fx, &before);
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &all, &batch, &error));
	g_assert_true(axis_music_fix_run_confirm(fx->music, fx->plan, &all, batch.digest, "alice", &run, &error));
	g_assert_no_error(error);
	g_assert_cmpint(run, ==, 2);
	refused(fx, before.batch.digest, AXIS_MUSIC_ERROR_IN_FLIGHT);
	run_once(fx);
	look(fx, &go);
	g_assert_cmpuint(go.batch.albums, ==, 0);
	g_assert_cmpuint(go.out, ==, 1);
	refused(fx, before.batch.digest, AXIS_MUSIC_ERROR_EXPIRED);
	assert_q(fx, "6", "SELECT count(*) FROM import_recycle");
}

/* ── The guards of a new run ────────────────────────────────────── */

/* Each no: @data is what a person set, or an undo that goes on. */
static void
test_refused(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	g_auto(AxisMusicFixGoOn) before = { 0 };
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;
	gint code = AXIS_MUSIC_ERROR_REFUSED;

	stopped(fx);
	look(fx, &before);
	if (strcmp(what, "off") == 0) {
		set_on(fx, "false");
	} else if (strcmp(what, "read-only") == 0) {
		g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	} else if (strcmp(what, "retention") == 0) {
		g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "0", &error));
	} else if (strcmp(what, "look-first") == 0) {
		/* (Nobody said yet of a first album that it looks right.) */
		g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "", &error));
	} else {
		g_auto(AxisMusicFixUndo) undo = { 0 };
		gint64 id = 0;

		g_assert_true(axis_music_fix_undo_look(fx->music, RUN, 0, FALSE, &undo, &error));
		g_assert_true(axis_music_fix_undo_confirm(fx->music, RUN, 0, FALSE, undo.digest, "bob", &id, &error));
		code = AXIS_MUSIC_ERROR_IN_FLIGHT;
	}
	g_assert_no_error(error);
	refused(fx, before.batch.digest, code);
	look(fx, &go);
	g_assert_nonnull(go.blocked);
	g_assert_cmpuint(go.batch.albums, ==, 1);
	assert_second(fx, TRUE);
	assert_q(fx, "stopped written planned", STATES);
}

/* The switch goes off, or Stop comes, between the yes and the album: nothing is
 * written, and the run is over again. */
static void
off_comes(Fixture *fx)
{
	set_on(fx, "false");
}

static void
test_off_after_yes(Fixture *fx, gconstpointer data)
{
	const gboolean stop = data != NULL;

	stopped(fx);
	go_on(fx);
	at(fx, "checked", NULL, stop ? stop_comes : off_comes, 0, FALSE);
	run_once(fx);
	assert_q(fx, "stopped written planned", STATES);
	assert_second(fx, TRUE);
}

/* The first album of an installation was not begun: its run goes on although
 * nobody said that it looks right. */
static void
test_first(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	stop_comes(fx);
	run_once(fx);
	assert_names(fx, 1, "O - -");
	assert_q(fx, "stopped", "SELECT state FROM music_tag_run");
	go_on(fx);
	run_once(fx);
	assert_written(fx);
}

/* ── A crash ────────────────────────────────────────────────────── */

static const gchar *const crashes[] = { "go-on", "checked", "begun", "written", "linked", "swapped", "exchanged", "placed", "end",
	"settled" };

/* Axis ends while the run goes on: at the yes, nothing was confirmed; later, the
 * next job finishes the album, and the first one is not touched. */
static void
test_crash(Fixture *fx, gconstpointer data)
{
	const gchar *point = data;
	ino_t before[SONGS + 1];
	ino_t now[SONGS + 1];
	guint i;

	stopped(fx);
	inodes(fx, before);
	at(fx, point, NULL, NULL, 0, TRUE);
	if (strcmp(point, "go-on") == 0) {
		g_auto(AxisMusicFixGoOn) go = { 0 };

		look(fx, &go);
		refused(fx, go.batch.digest, AXIS_MUSIC_ERROR_FAILED);
		assert_q(fx, "stopped written planned", STATES);
		go_on(fx);
	} else {
		go_on(fx);
		run_until_crash(fx);
		/* No song is without a whole file under its name. */
		for (i = 1; i <= SONGS; i++) {
			g_autofree gchar *path = second_path(fx, i);
			g_autoptr(GBytes) bytes = bytes_of(path);

			g_assert_cmpuint(g_bytes_get_size(bytes), >, 1000);
		}
	}
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	assert_second(fx, FALSE);
	inodes(fx, now);
	for (i = 1; i <= SONGS; i++)
		g_assert_true(now[i] == before[i]);
	assert_q(fx, "6", "SELECT count(*) FROM import_recycle WHERE state = 'kept'");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file WHERE step <> 'settled'");
}

/* ── Its undo ───────────────────────────────────────────────────── */

/*
 * Spec (music): One undo for the whole run.  What it wrote before it was
 * stopped and what it wrote after goes back in one press, byte for byte.
 */
static void
test_undo(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) early = { 0 };
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 id = 0;
	guint i;

	(void)data;
	stopped(fx);
	g_assert_true(axis_music_fix_undo_look(fx->music, RUN, 0, FALSE, &early, &error));
	g_assert_cmpuint(early.albums, ==, 1);
	go_on(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	/* (The yes to one album is none to two.) */
	g_assert_false(axis_music_fix_undo_confirm(fx->music, RUN, 0, FALSE, early.digest, "bob", &id, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	g_assert_true(axis_music_fix_undo_look(fx->music, RUN, 0, FALSE, &undo, &error));
	g_assert_cmpuint(undo.albums, ==, 2);
	g_assert_cmpuint(undo.can, ==, 2 * SONGS);
	g_assert_true(axis_music_fix_undo_confirm(fx->music, RUN, 0, FALSE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_q(fx, "done undone undone", STATES);
	assert_second(fx, TRUE);
	for (i = 1; i <= SONGS; i++)
		assert_names(fx, i, "O - W");
}

/* Taken back while it was stopped, the whole run does not go on: a person who did
 * not want its tags does not have the rest written by one press.  Also when
 * somebody said meanwhile of another album that it looks right. */
static void
test_after_undo(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_auto(AxisMusicFixGoOn) cut = { 0 };
	g_auto(AxisMusicFixGoOn) none = { 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	stopped(fx);
	undo_run(fx, 0);
	assert_q(fx, "stopped undone planned", STATES);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	g_assert_no_error(error);
	look(fx, &go);
	g_assert_true(go.undone);
	g_assert_cmpstr(go.blocked, ==, AXIS_MUSIC_FIX_UNDONE);
	refused(fx, go.batch.digest, AXIS_MUSIC_ERROR_REFUSED);
	run_once(fx);
	assert_second(fx, TRUE);
	/* The undo was stopped after it had taken an album back: the same.  One that
	 * was stopped before says nothing. */
	sql(fx, "UPDATE music_tag_undo SET state = 'stopped'");
	look(fx, &cut);
	g_assert_true(cut.undone);
	sql(fx, "UPDATE music_tag_album SET undo_id = NULL, undo_over = NULL WHERE state = 'undone'");
	look(fx, &none);
	g_assert_false(none.undone);
}

/* One album of it was undone: the run goes on without that one, and says so.
 * Then the whole of it is undone, which is of the second part alone, and each song
 * is what it was. */
static void
test_after_album_undo(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	stopped(fx);
	undo_run(fx, fx->row);
	assert_q(fx, "stopped undone planned", STATES);
	/* (Nothing that Fix tags wrote stands, so that a person looks at one album
	 * first again.) */
	look(fx, &go);
	g_assert_false(go.undone);
	g_assert_nonnull(go.blocked);
	refused(fx, go.batch.digest, AXIS_MUSIC_ERROR_REFUSED);
	g_assert_cmpuint(go.batch.albums, ==, 1);
	g_assert_cmpuint(axis_db_result_get_n_rows(go.taken_back), ==, 1);
	g_assert_cmpstr(axis_db_result_get_text(go.taken_back, 0, 1), ==, "Copperfen Nights");
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	g_assert_no_error(error);
	go_on(fx);
	run_once(fx);
	assert_q(fx, "done undone written", STATES);
	assert_names(fx, 1, "O - W");
	assert_second(fx, FALSE);
	undo_run(fx, 0);
	assert_q(fx, "done undone undone", STATES);
	assert_names(fx, 1, "O - W");
	assert_second(fx, TRUE);
}

/* An album with a file begun is no album that the run may take again, whatever
 * its row says. */
static void
test_begun_stays_out(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_auto(AxisMusicFixGoOn) none = { 0 };

	(void)data;
	stopped(fx);
	sql(fx, "UPDATE music_tag_album SET state = 'not_written', reason = 'kept_open' WHERE state = 'written'");
	look(fx, &none);
	g_assert_cmpuint(none.again, ==, 0);
	g_assert_cmpuint(none.batch.albums, ==, 1);
	sql(fx, "UPDATE music_tag_file SET step = NULL, direction = NULL, step_boot = NULL");
	look(fx, &go);
	g_assert_cmpuint(go.again, ==, 1);
}

/* A press waits for another one that is being decided, also one of another plan:
 * they have one lock. */
static gpointer
other_press(gpointer data)
{
	Fixture *fx = data;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);

	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_music_fix_lock_presses(conn, &error));
	g_atomic_int_set(&fx->locked, 1);
	g_usleep(G_USEC_PER_SEC);
	g_atomic_int_set(&fx->locked, 2);
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	return NULL;
}

static void
test_press_waits(Fixture *fx, gconstpointer data)
{
	(void)data;
	stopped(fx);
	fx->thread = g_thread_new("press", other_press, fx);
	while (g_atomic_int_get(&fx->locked) == 0)
		g_usleep(1000);
	go_on(fx);
	g_assert_cmpint(g_atomic_int_get(&fx->locked), ==, 2);
	g_thread_join(fx->thread);
	fx->thread = NULL;
}

/* The time of the first part's originals ended while the run was stopped: Undo
 * this run says which albums it cannot put back, and touches none in part. */
static void
test_first_part_expired(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	stopped(fx);
	sql(fx, "UPDATE music_tag_file SET original_until = now() - interval '1 minute' WHERE original_until IS NOT NULL");
	g_assert_true(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_no_error(error);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE remove_after IS NOT NULL");
	{
		/* (As the cleanup leaves it.) */
		g_autofree gchar *aside = g_strconcat(fx->recycled, ".gone", NULL);

		g_assert_cmpint(g_rename(fx->recycled, aside), ==, 0);
	}
	sql(fx, "UPDATE import_recycle SET state = 'removed' WHERE remove_after IS NOT NULL");
	go_on(fx);
	run_once(fx);
	g_assert_true(axis_music_fix_undo_look(fx->music, RUN, 0, FALSE, &undo, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(undo.albums, ==, 1);
	g_assert_cmpuint(undo.can, ==, SONGS);
	g_assert_cmpuint(undo.left->len, ==, SONGS);
}

/* A song that a program kept open is let go of: the run goes on with its
 * album, and writes it once. */
static void
test_kept_open_again(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autofree gchar *path = NULL;
	guint i;

	(void)data;
	ready(fx);
	path = song_path(fx, 2);
	fx->held = open(path, O_WRONLY | O_CLOEXEC);
	for (i = 0; i < 3; i++) {
		run_once(fx);
		later(fx);
	}
	assert_album(fx, "not_written kept_open");
	close(fx->held);
	fx->held = -1;
	look(fx, &go);
	g_assert_cmpuint(go.again, ==, 1);
	go_on(fx);
	run_once(fx);
	assert_written(fx);
}

/* A run from before the migration that left one album planned, and another for
 * want of room: nothing says what it left, so that it has no Go on. */
static void
test_before_the_migration(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };

	(void)data;
	two_albums(fx);
	stop_comes(fx);
	run_once(fx);
	sql(fx, "UPDATE music_tag_album SET left_by = NULL; UPDATE music_tag_run SET left_albums = NULL; UPDATE music_tag_album SET"
		" run_id = 1, state = 'not_written', reason = 'share_full', ended_at = now() WHERE place = (SELECT min(place) FROM"
		" music_tag_album)");
	look(fx, &go);
	g_assert_cmpuint(go.batch.albums, ==, 0);
	g_assert_nonnull(go.blocked);
	refused(fx, go.batch.digest, AXIS_MUSIC_ERROR_EXPIRED);
}

/* A run wrote an album in each of two library folders, and one of the folders is
 * removed from Axis, from the page that says that its originals cannot be put
 * back.  The other album is not of that folder: "Undo this run" still puts it
 * back.  (@data: the undo of that album alone.) */
static void
test_other_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *other = g_build_filename(fx->disk, "other", NULL);
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *listed = NULL;
	gint64 volume;
	gint64 root;

	two_albums(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	g_assert_cmpint(g_mkdir(other, 0755), ==, 0);
	volume = axis_test_library_n(fx->t, "SELECT min(id) FROM volume");
	root = axis_test_library_add_root(fx->t, volume, fx->disk, "other", AXIS_MEDIA_MUSIC);
	sql(fx, "UPDATE music_tag_file SET root_id = (SELECT max(id) FROM library_root) WHERE rel_path LIKE '%/Tidewater%'; UPDATE"
		" library_file SET root_id = (SELECT max(id) FROM library_root) WHERE rel_path LIKE '%/Tidewater%'");
	listed = listed_now(fx, root, 0);
	g_assert_true(axis_storage_remove_root_told(fx->t->storage, root, TRUE, listed, &error));
	g_assert_no_error(error);
	(void)axis_music_fix_undo_look(fx->music, RUN, data != NULL ? fx->row : 0, FALSE, &undo, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(undo.albums, ==, 1);
	if (data != NULL)
		return;
	/* It says which one stays, and why. */
	g_assert_cmpuint(undo.left->len, ==, SONGS);
	g_assert_cmpstr(((const AxisMusicFixUndoLeft *)g_ptr_array_index(undo.left, 0))->title, ==, "Tidewater Hours");
	g_assert_cmpstr(((const AxisMusicFixUndoLeft *)g_ptr_array_index(undo.left, 0))->code, ==, "root_removed");
	undo_run(fx, 0);
	assert_names(fx, 1, "O - W");
	assert_q(fx, "done undone written", STATES);
}

typedef struct
{
	Fixture     *fx;
	const gchar *digest;
	gboolean     ok;
} Press;

static gpointer
press_it(gpointer data)
{
	Press *press = data;

	press->ok = axis_music_fix_go_on_confirm(press->fx->music, RUN, press->digest, "bob", NULL);
	return NULL;
}

/* Two presses at the same moment: one counts. */
static void
test_two_presses(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixGoOn) go = { 0 };
	Press a = { fx, NULL, FALSE };
	Press b = { fx, NULL, FALSE };
	GThread *one;
	GThread *two;

	(void)data;
	stopped(fx);
	look(fx, &go);
	a.digest = b.digest = go.batch.digest;
	one = g_thread_new("one", press_it, &a);
	two = g_thread_new("two", press_it, &b);
	g_thread_join(one);
	g_thread_join(two);
	g_assert_cmpint(a.ok + b.ok, ==, 1);
	assert_q(fx, "1", "SELECT gone_on FROM music_tag_run");
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	assert_q(fx, "6", "SELECT count(*) FROM import_recycle");
}

/* The undo of the whole run was asked for, and took nothing back, since a program
 * keeps a song of the one album open: every song has its new tags.  The run was
 * not undone, and can go on. */
static void
test_undone_nothing(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	gint64 id = 0;
	guint i;

	(void)data;
	stopped(fx);
	path = song_path(fx, 1);
	fx->held = open(path, O_WRONLY | O_CLOEXEC);
	g_assert_true(axis_music_fix_undo_look(fx->music, RUN, 0, FALSE, &undo, &error));
	g_assert_true(axis_music_fix_undo_confirm(fx->music, RUN, 0, FALSE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	for (i = 0; i < 3; i++) {
		later(fx);
		run_once(fx);
	}
	assert_q(fx, "done", "SELECT state FROM music_tag_undo");
	assert_q(fx, "stopped written planned", STATES);
	assert_names(fx, 1, "W - O");
	assert_names(fx, 3, "W - O");
	look(fx, &go);
	g_assert_cmpuint(go.written, ==, 1);
	g_assert_false(go.undone);
}

/* One album was undone in part: the guide says that the page of Go on names the
 * albums that it leaves out. */
static void
test_part_undone(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	gint64 id = 0;

	(void)data;
	stopped(fx);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	path = song_path(fx, 1);
	g_assert_true(g_file_set_contents(path, "another program's", -1, NULL));
	g_assert_true(axis_music_fix_undo_look(fx->music, RUN, fx->row, TRUE, &undo, &error));
	g_assert_true(axis_music_fix_undo_confirm(fx->music, RUN, fx->row, TRUE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_q(fx, "stopped part_written planned", STATES);
	look(fx, &go);
	g_assert_false(go.undone);
	g_assert_cmpuint(go.batch.albums, ==, 1);
	g_assert_cmpuint(axis_db_result_get_n_rows(go.taken_back), ==, 1);
	g_assert_cmpstr(axis_db_result_get_text(go.taken_back, 0, 2), ==, "undo_in_part");
}

/* The folder of the album that is left goes while the run is stopped: Go on
 * leaves it out, and says why. */
static void
test_folder_gone(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *other = g_build_filename(fx->disk, "other", NULL);
	g_auto(AxisMusicFixGoOn) go = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *listed = NULL;
	gint64 root;

	(void)data;
	stopped(fx);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	g_assert_cmpint(g_mkdir(other, 0755), ==, 0);
	root = axis_test_library_add_root(fx->t, axis_test_library_n(fx->t, "SELECT min(id) FROM volume"), fx->disk, "other",
		AXIS_MEDIA_MUSIC);
	sql(fx, "UPDATE music_tag_file SET root_id = (SELECT max(id) FROM library_root) WHERE rel_path LIKE '%/Tidewater%'; UPDATE"
		" library_file SET root_id = (SELECT max(id) FROM library_root) WHERE rel_path LIKE '%/Tidewater%'");
	listed = listed_now(fx, root, 0);
	g_assert_cmpstr(listed, ==, NULL);
	g_assert_true(axis_storage_remove_root_told(fx->t->storage, root, FALSE, NULL, &error));
	g_assert_no_error(error);
	look(fx, &go);
	g_assert_cmpuint(go.batch.albums, ==, 0);
	g_assert_cmpuint(go.out, ==, 1);
	g_assert_cmpstr(axis_db_result_get_text(go.outs, 0, 2), ==, "root_removed");
	g_assert_false(axis_music_fix_go_on_confirm(fx->music, RUN, go.batch.digest, "bob", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	assert_second(fx, TRUE);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_run WHERE state IN ('running', 'waiting')");
	assert_names(fx, 1, "W - O");
}

/* The folder was removed, and is added again at the same place.  Undo this run
 * still says of its album that it stays; its originals are held, and none is
 * deleted by itself. */
static void
test_folder_back(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *listed = NULL;
	guint i;

	(void)data;
	two_albums(fx);
	run_once(fx);
	listed = listed_now(fx, fx->root_id, 0);
	g_assert_true(axis_storage_remove_root_told(fx->t->storage, fx->root_id, TRUE, listed, &error));
	g_assert_no_error(error);
	fx->root_id = axis_test_library_add_root(fx->t, axis_test_library_n(fx->t, "SELECT min(id) FROM volume"), fx->disk, "music",
		AXIS_MEDIA_MUSIC);
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);

		g_assert_nonnull(scan);
	}
	sql(fx, "UPDATE music_tag_file SET original_until = now() - interval '1 minute' WHERE original_until IS NOT NULL");
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	for (i = 0; i < 2; i++)
		g_assert_true(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_no_error(error);
	assert_q(fx, "6", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL");
	g_assert_true(axis_music_fix_undo_look(fx->music, RUN, 0, TRUE, &undo, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(undo.can, ==, 0);
	g_assert_cmpuint(undo.left->len, ==, 2 * SONGS);
}

gint
main(
	gint    argc,
	gchar **argv
){
	static const gchar *const skipped[] = { "UPDATE music_album SET tags_skipped = true", "skipped" };
	static const gchar *const kept[] = { "UPDATE music_album SET tags_keep = '{date}'", "keep_changed" };
	guint i;

	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/rest", Fixture, NULL, test_rest);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/twice", Fixture, NULL, test_twice);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/switched-off", Fixture, NULL, test_switched_off);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/room", Fixture, NULL, test_room);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/changed", Fixture, NULL, test_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/compared-again", Fixture, NULL, test_compared_again);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/skipped", Fixture, skipped, test_skipped);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/keep-changed", Fixture, kept, test_skipped);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/one-out", Fixture, NULL, test_one_out);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/taken", Fixture, NULL, test_taken);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/refused-off", Fixture, "off", test_refused);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/refused-read-only", Fixture, "read-only", test_refused);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/refused-retention", Fixture, "retention", test_refused);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/refused-look-first", Fixture, "look-first", test_refused);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/refused-undo", Fixture, "undo", test_refused);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/off-after-yes", Fixture, NULL, test_off_after_yes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/stop-after-yes", Fixture, "stop", test_off_after_yes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/first-album", Fixture, NULL, test_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/undo", Fixture, NULL, test_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/after-undo", Fixture, NULL, test_after_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/after-album-undo", Fixture, NULL, test_after_album_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/begun-stays-out", Fixture, NULL, test_begun_stays_out);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/press-waits", Fixture, NULL, test_press_waits);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/two-presses", Fixture, NULL, test_two_presses);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/first-part-expired", Fixture, NULL, test_first_part_expired);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/kept-open-again", Fixture, NULL, test_kept_open_again);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/before-the-migration", Fixture, NULL, test_before_the_migration);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/other-folder", Fixture, NULL, test_other_folder);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/other-folder-one-album", Fixture, "one", test_other_folder);
	for (i = 0; i < G_N_ELEMENTS(crashes); i++)
		add_case("/music/fix/go-on/crash-", crashes[i], crashes[i], test_crash);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/undone-nothing", Fixture, NULL, test_undone_nothing);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/part-undone", Fixture, NULL, test_part_undone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/folder-gone", Fixture, NULL, test_folder_gone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/go-on/folder-back", Fixture, NULL, test_folder_back);
	return g_test_run();
}
