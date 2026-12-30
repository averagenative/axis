/*
 * test-music-fix-undo.c - Fix tags: the originals of an album, or of a run, put
 * back at a person's word
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (openspec/changes/add-music-module, task 8.9; design.md section 13, Undo.)
 * The album and what its songs' three names hold: axis-test-fix-tags.h.  An
 * undo takes the songs last first: song 3, 2, 1.
 */

#include "axis-test-fix-tags.h"

/* ── Helpers ────────────────────────────────────────────────────── */

static gint64
the_run(Fixture *fx)
{
	return axis_test_library_n(fx->t, "SELECT run_id FROM music_tag_album WHERE id = %" G_GINT64_FORMAT, fx->row);
}

static void
look(
	Fixture           *fx,
	gboolean           partial,
	AxisMusicFixUndo  *undo
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_fix_undo_look(fx->music, the_run(fx), fx->row, partial, undo, &error));
	g_assert_no_error(error);
}

/* A person's yes to the undo of the album, as the page shows it. */
static gint64
undo_ask(
	Fixture  *fx,
	gboolean  partial
){
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	look(fx, partial, &undo);
	g_assert_true(axis_music_fix_undo_confirm(fx->music, the_run(fx), fx->row, partial, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	return id;
}

static void
refused(
	Fixture        *fx,
	const gchar    *digest,
	AxisMusicError  code
){
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_false(axis_music_fix_undo_confirm(fx->music, the_run(fx), fx->row, FALSE, digest, "bob", &id, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, (gint)code);
	g_assert_cmpint(id, ==, 0);
}

static void
written(Fixture *fx)
{
	ready(fx);
	run_once(fx);
	assert_written(fx);
}

/* The song's file is the first original, by its bytes and its inode. */
static void
assert_original(
	Fixture *fx,
	guint    n
){
	g_autofree gchar *path = song_path(fx, n);
	g_autoptr(GBytes) now = bytes_of(path);
	struct stat st;

	g_assert_cmpint(g_stat(path, &st), ==, 0);
	g_assert_true(st.st_ino == fx->inode[n]);
	g_assert_cmpuint(st.st_nlink, ==, 1);
	g_assert_true(g_bytes_equal(now, fx->bytes[n]));
}

/* The album is what it was before the run, and Axis's files are kept for a time
 * of their own. */
static void
assert_undone(Fixture *fx)
{
	guint i;

	assert_album(fx, "undone");
	for (i = 1; i <= SONGS; i++) {
		assert_original(fx, i);
		assert_names(fx, i, "O - W");
		assert_outcome(fx, i, "undone");
	}
	assert_q(fx, "done", "SELECT state FROM music_tag_undo ORDER BY id DESC LIMIT 1");
	assert_q(fx, "3", "SELECT count(*) FROM music_file m JOIN library_file f ON f.id = m.file_id JOIN music_tag_file t"
		" ON t.music_file_id = m.id WHERE m.tags IS DISTINCT FROM 'axis' AND f.inode = t.inode AND f.size = t.size"
		" AND m.sha256 = t.source_sum");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'restored' AND how = 'linked'");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle c JOIN music_tag_file t ON t.temp_inode = c.inode WHERE"
		" c.state = 'kept' AND c.how = 'moved' AND c.recycle_path = t.recycle_path"
		" AND c.remove_after > now() + interval '23 hours'");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE kind = 'tags_put_back' AND by_user = 'bob'");
}

/* One run of the job of the originals. */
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

static void
looks_right(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gboolean changed = FALSE;

	g_assert_true(axis_music_fix_looks_right(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
	        &changed, &error));
	g_assert_no_error(error);
}

static void
time_passes(Fixture *fx)
{
	sql(fx, "UPDATE music_tag_file SET original_until = now() - interval '1 minute' WHERE original_until IS NOT NULL");
}

static void
assert_let_go(
	Fixture     *fx,
	const gchar *expected
){
	assert_q(fx, expected, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after <= now()");
}

static void
cleanup(Fixture *fx)
{
	g_autoptr(AxisImport) import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_import_run_cleanup(import, 0, NULL, &error));
	g_assert_no_error(error);
}

/* ── Byte for byte ──────────────────────────────────────────────── */

/*
 * Spec (music): Within the period.  Each file is byte for byte the file it was
 * before, under its name, and Axis's files are in the recycle folder.  Fix tags
 * being off does not keep a person from it, and before the yes nothing moves.
 */
static void
test_bytes(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };

	(void)data;
	fx->flac = TRUE;
	written(fx);
	set_on(fx, "false");
	look(fx, FALSE, &undo);
	g_assert_cmpuint(undo.albums, ==, 1);
	g_assert_cmpuint(undo.can, ==, 3);
	g_assert_cmpuint(undo.left->len, ==, 0);
	g_assert_cmpint(undo.bytes, ==, axis_test_library_n(fx->t, "SELECT 2 * sum(source_size + written_size) FROM music_tag_file"));
	run_once(fx);
	assert_names(fx, 1, "W - O");
	refused(fx, "another", AXIS_MUSIC_ERROR_EXPIRED);
	(void)undo_ask(fx, FALSE);
	assert_names(fx, 1, "W - O");
	refused(fx, undo.digest, AXIS_MUSIC_ERROR_IN_FLIGHT);
	run_once(fx);
	assert_undone(fx);
	g_assert_cmpint(fx->flushes, ==, 2);
	/* The files that were taken out go at their own time, and nothing else. */
	sql(fx, "UPDATE import_recycle SET remove_after = now() WHERE remove_after IS NOT NULL");
	release(fx);
	cleanup(fx);
	assert_names(fx, 1, "O - -");
	assert_original(fx, 1);
}

/* The mode, the group, the access list, the attribute and the time of each
 * file are its own again. */
static void
test_undo_attributes(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	put_songs(fx, 12);
	give_attributes(fx);
	make_album(fx);
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_written(fx);
	/* (The write's time is the new file's.) */
	assert_attributes(fx, 1, FALSE);
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_undone(fx);
	for (i = 1; i <= SONGS; i++)
		assert_attributes(fx, i, TRUE);
}

/* A run's undo is that of its albums. */
static void
test_run(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	(void)data;
	written(fx);
	g_assert_true(axis_music_fix_undo_look(fx->music, the_run(fx), 0, FALSE, &undo, &error));
	g_assert_cmpuint(undo.albums, ==, 1);
	g_assert_cmpint(undo.album, ==, 0);
	g_assert_true(axis_music_fix_undo_confirm(fx->music, the_run(fx), 0, FALSE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_undone(fx);
	axis_music_fix_undo_clear(&undo);
	/* There is nothing left to undo, and no such run is no crash. */
	g_assert_true(axis_music_fix_undo_look(fx->music, the_run(fx), 0, FALSE, &undo, &error));
	g_assert_cmpuint(undo.albums, ==, 0);
	refused(fx, undo.digest, AXIS_MUSIC_ERROR_EXPIRED);
	axis_music_fix_undo_clear(&undo);
	g_assert_false(axis_music_fix_undo_look(fx->music, 987654, 0, FALSE, &undo, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
}

/* ── Axis ends in the middle ────────────────────────────────────── */

typedef struct
{
	const gchar *name;
	const gchar *point;
	guint        skip;	/* so many songs are over first */
	const gchar *acts;
} Crash;

static const Crash crashes[] = {
	{ "checked", "undo-checked", 0, NULL },
	{ "begun", "undo-begun", 0, NULL },
	{ "before-exchange", "undoing", 0, NULL },
	{ "before-exchange-second", "undoing", 1, NULL },
	{ "after-exchange", "undone-exchanged", 0, NULL },
	{ "after-exchange-second", "undone-exchanged", 1, NULL },
	{ "after-exchange-last", "undone-exchanged", 2, NULL },
	{ "at-the-end", "end", 0, NULL },
	{ "before-its-record", "settled", 0, NULL },
	/* And the system restarted. */
	{ "before-exchange-reboot", "undoing", 0, "B" },
	{ "after-exchange-reboot", "undone-exchanged", 1, "B" },
	{ "at-the-end-reboot", "end", 0, "B" }
};

/* The next job goes on from what the names hold, and every song is the
 * original again.  At no moment is a song without a whole file. */
static void
test_crash(Fixture *fx, gconstpointer data)
{
	const Crash *c = data;
	guint i;

	written(fx);
	(void)undo_ask(fx, FALSE);
	at(fx, c->point, c->acts, NULL, c->skip, TRUE);
	run_until_crash(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *names = names_of(fx, i);

		if (strcmp(names, "O - W") != 0)
			assert_names(fx, i, "W - O");
	}
	run_once(fx);
	assert_undone(fx);
}

/* The exchange of the names was lost with the power, though the record says that
 * the song is undone: while the album is in hand, or long after. */
static void
swap_names(
	Fixture *fx,
	guint    n
){
	g_autofree gchar *song = song_path(fx, n);
	g_autofree gchar *kept = recycle_path(fx, n);

	g_assert_cmpint(renameat2(AT_FDCWD, song, AT_FDCWD, kept, RENAME_EXCHANGE), ==, 0);
}

static void
test_lost(Fixture *fx, gconstpointer data)
{
	written(fx);
	(void)undo_ask(fx, FALSE);
	if (data == NULL) {
		crash_at(fx, "end");
		swap_names(fx, 2);
		act(fx, 'B');
		run_once(fx);
		assert_undone(fx);
		return;
	}
	run_once(fx);
	assert_undone(fx);
	swap_names(fx, 2);
	/* (Within the same start of the system, nothing is lost by itself.) */
	release(fx);
	assert_names(fx, 2, "W - O");
	act(fx, 'B');
	release(fx);
	assert_undone(fx);
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle WHERE state = 'gone'");
	/* Seen once after each start: the next job looks at nothing. */
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file WHERE proof_boot = 'another-boot'");
	swap_names(fx, 2);
	release(fx);
	assert_names(fx, 2, "W - O");
}

/* ── Other programs ─────────────────────────────────────────────── */

static void
writer_on_kept(Fixture *fx)
{
	g_autofree gchar *path = recycle_path(fx, 3);

	start_writer(fx, path);
}

/*
 * Spec (music): Opened during the undo.  The names are exchanged back, the
 * program writes into the file under the song's name, and the undo is refused.
 * Nothing of the album was put back by then, so it is written as before.
 */
static void
test_opened(Fixture *fx, gconstpointer data)
{
	written(fx);
	(void)undo_ask(fx, FALSE);
	at(fx, "undone-exchanged", NULL, writer_on_kept, 0, data != NULL);
	if (data != NULL) {
		/* Killed there: the program's write goes into Axis's file at once. */
		run_until_crash(fx);
		end_writers(fx);
		assert_names(fx, 3, "O - W+");
	}
	run_once(fx);
	end_writers(fx);
	assert_names(fx, 3, "W+ - O");
	assert_names(fx, 1, "W - O");
	assert_album(fx, "written");
	assert_q(fx, "opened_during", "SELECT undo_left FROM music_tag_album");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE text LIKE '%were not taken back%another program opened it%' OR"
		" text LIKE '%were not taken back%Another program opened it%'");
	/* The originals have the time that they had, and are kept after it, since
	 * the program's song is not theirs. */
	assert_q(fx, "3", "SELECT count(original_until) FROM music_tag_file");
	looks_right(fx);
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "0");
	assert_q(fx, "1", "SELECT count(reason) FROM music_tag_original");
}

static void
keep_open(Fixture *fx)
{
	g_autofree gchar *path = song_path(fx, 3);

	fx->held = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
	g_assert_cmpint(fx->held, >=, 0);
}

/* A program keeps a song open to write: tried three times, 10 minutes apart.
 * With @data, it opens it once the album is begun. */
static void
test_kept_open(Fixture *fx, gconstpointer data)
{
	written(fx);
	(void)undo_ask(fx, FALSE);
	if (data == NULL)
		keep_open(fx);
	else
		at(fx, data, NULL, keep_open, 0, FALSE);
	run_once(fx);
	assert_q(fx, "waiting album", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_undo");
	assert_q(fx, data == NULL ? "written" : "putting_back", "SELECT state FROM music_tag_album");
	later(fx);
	run_once(fx);
	assert_q(fx, "waiting album", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_undo");
	later(fx);
	run_once(fx);
	assert_q(fx, "done", "SELECT state FROM music_tag_undo");
	assert_album(fx, "written");
	assert_names(fx, 1, "W - O");
	assert_names(fx, 3, "W - O");
	close(fx->held);
	fx->held = -1;
	/* Asked for again, it goes. */
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_album(fx, "undone");
	assert_original(fx, 3);
}

/* Only the times are others: the bytes decide. */
static void
test_times(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	written(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *song = song_path(fx, i);
		g_autofree gchar *kept = recycle_path(fx, i);

		g_assert_cmpint(utimensat(AT_FDCWD, song, (const struct timespec[2]){ { 1000, 0 }, { 1000, 0 } }, 0), ==, 0);
		g_assert_cmpint(g_chmod(kept, 0644), ==, 0);
	}
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_undone(fx);
}

/* ── All or nothing ─────────────────────────────────────────────── */

static void
other_bytes(const gchar *path)
{
	const gint fd = open(path, O_WRONLY | O_CLOEXEC);

	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(pwrite(fd, "Another", 7, 21), ==, 7);
	close(fd);
}

/*
 * Spec (music): A file changed since.  It is listed, nothing is put over it, and
 * the others go back only when a person says so.
 */
static void
test_changed(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	g_auto(AxisMusicFixUndo) undo = { 0 };
	const AxisMusicFixUndoLeft *left;

	written(fx);
	fx->target = 2;
	act(fx, what[0]);
	look(fx, FALSE, &undo);
	g_assert_cmpuint(undo.albums, ==, 0);
	g_assert_cmpuint(undo.parts, ==, 1);
	g_assert_cmpuint(undo.left->len, ==, 1);
	left = g_ptr_array_index(undo.left, 0);
	g_assert_cmpstr(left->code, ==, what + 2);
	g_assert_nonnull(strstr(left->said, "02.mp3"));
	refused(fx, undo.digest, AXIS_MUSIC_ERROR_EXPIRED);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_undo");
	assert_names(fx, 1, "W - O");
	(void)undo_ask(fx, TRUE);
	run_once(fx);
	assert_album(fx, "part_written undo_in_part");
	assert_original(fx, 1);
	assert_original(fx, 3);
	assert_names(fx, 1, "O - W");
	assert_names(fx, 2, what[0] == 'W' ? "W+ - O" : what[0] == 'X' ? "X - O" : what[0] == 'r' ? "W - -" : "W - O+");
}

static void
other_song_2(Fixture *fx)
{
	g_autofree gchar *path = song_path(fx, 2);

	other_bytes(path);
}

/* The same, by bytes that only the whole read shows: every file is read before
 * the first changes places, so the album stays whole.  With @data, a program
 * writes just after that: the first song that fails is the last that is
 * touched. */
static void
test_changed_inside(Fixture *fx, gconstpointer data)
{
	written(fx);
	looks_right(fx);
	(void)undo_ask(fx, FALSE);
	if (data == NULL)
		other_song_2(fx);
	else
		at(fx, data, NULL, other_song_2, 0, FALSE);
	run_once(fx);
	assert_names(fx, 1, "W - O");
	assert_names(fx, 2, "W+ - O");
	if (data == NULL) {
		assert_names(fx, 3, "W - O");
		assert_album(fx, "written");
		assert_q(fx, "0", "SELECT count(*) FROM music_tag_file WHERE step <> 'settled'");
	} else {
		assert_album(fx, "part_written undo_in_part");
		assert_original(fx, 3);
		/* The rest is held until a person chooses. */
		time_passes(fx);
		release(fx);
		assert_let_go(fx, "0");
		/* Which can be the files that can be. */
		(void)undo_ask(fx, TRUE);
		run_once(fx);
		assert_original(fx, 1);
		assert_names(fx, 2, "W+ - O");
		assert_album(fx, "part_written undo_in_part");
	}
	assert_q(fx, "changed_since", "SELECT undo_left FROM music_tag_album");
}

/* The original in the recycle folder is not the one that was kept: Axis's file
 * stays. */
static void
test_original_changed(Fixture *fx, gconstpointer data)
{
	const guint n = data != NULL ? 1 : 3;
	g_autofree gchar *path = NULL;

	written(fx);
	path = recycle_path(fx, n);
	other_bytes(path);
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_names(fx, n, "W - O+");
	assert_names(fx, 2, "W - O");
	assert_album(fx, "written");
	assert_q(fx, "original_changed", "SELECT undo_left FROM music_tag_album");
}

/* ── The originals are held ─────────────────────────────────────── */

/* From the yes until the undo is over nothing lets go of them; stopped, they have
 * the time that they had. */
static void
test_holds(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id;

	(void)data;
	written(fx);
	looks_right(fx);
	id = undo_ask(fx, FALSE);
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "0");
	g_assert_true(axis_music_fix_undo_stop(fx->music, id, &error));
	run_once(fx);
	assert_q(fx, "stopped", "SELECT state FROM music_tag_undo");
	assert_names(fx, 1, "W - O");
	assert_album(fx, "written");
	g_assert_false(axis_music_fix_undo_stop(fx->music, id, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	release(fx);
	assert_let_go(fx, "3");
}

/* Those let go of a moment before the yes, and not removed yet, are held
 * again. */
static void
test_takes_back(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "3");
	(void)undo_ask(fx, FALSE);
	assert_let_go(fx, "0");
	cleanup(fx);
	release(fx);
	assert_let_go(fx, "0");
	run_once(fx);
	assert_undone(fx);
}

/* When the cleanup removed one meanwhile, nothing is confirmed. */
static void
test_removed_meanwhile(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };

	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	release(fx);
	look(fx, FALSE, &undo);
	at(fx, "undo-looked", NULL, cleanup, 0, FALSE);
	refused(fx, undo.digest, AXIS_MUSIC_ERROR_EXPIRED);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_undo");
	assert_q(fx, "0", "SELECT count(undo_id) FROM music_tag_album");
	assert_names(fx, 1, "W - -");
	/* Nothing of it can be undone any more, and the look says why. */
	axis_music_fix_undo_clear(&undo);
	look(fx, TRUE, &undo);
	g_assert_cmpuint(undo.albums, ==, 0);
	g_assert_cmpuint(undo.left->len, ==, 3);
}

/* A transaction beside the test's: what it does, then a moment later its end. */
typedef struct
{
	Fixture     *fx;
	const gchar *statements;
	gint         does;	/* (atomic) */
	gint         over;	/* (atomic) it is about to end */
} Beside;

static gpointer
beside(gpointer data)
{
	Beside *b = data;
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) statements = g_strsplit(b->statements, ";", -1);
	AxisDbConn *conn = axis_db_pool_acquire(b->fx->t->pool, &error);
	guint i;

	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	for (i = 0; statements[i] != NULL; i++) {
		if (!axis_db_conn_exec(conn, statements[i], 0, NULL, NULL, &error))
			g_error("%s", error->message);
	}
	g_atomic_int_set(&b->does, 1);
	g_usleep(400 * 1000);
	g_atomic_int_set(&b->over, 1);
	g_assert_true(axis_db_conn_commit(conn, &error));
	axis_db_pool_release(b->fx->t->pool, conn);
	return NULL;
}

/* Returns once the transaction has its locks. */
static GThread *
start_beside(Beside *b)
{
	GThread *thread = g_thread_new("beside", beside, b);

	while (!g_atomic_int_get(&b->does))
		g_usleep(1000);
	return thread;
}

/* The yes and the cleanup at the same moment: the one that comes second sees
 * what the first did. */
static void
test_cleanup_waits(Fixture *fx, gconstpointer data)
{
	Beside b = { fx, "UPDATE import_recycle SET remove_after = NULL", 0, 0 };
	GThread *thread;
	guint i;

	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	release(fx);
	thread = start_beside(&b);
	cleanup(fx);
	g_thread_join(thread);
	for (i = 1; i <= SONGS; i++)
		assert_names(fx, i, "W - O");
}

/* The same of the release pass, between its look at a song and its record. */
static Beside yes;
static GThread *yes_thread;

static void
yes_comes(Fixture *fx)
{
	yes = (Beside){ fx, "SELECT id FROM music_album FOR UPDATE;INSERT INTO music_tag_undo (albums, run_id, confirmed_by)"
		" SELECT 1, max(id), 'bob' FROM music_tag_run;UPDATE music_tag_album SET undo_id = (SELECT max(id) FROM music_tag_undo)", 0, 0 };
	yes_thread = start_beside(&yes);
}

static void
test_release_waits(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	at(fx, "releasing", NULL, yes_comes, 0, FALSE);
	release(fx);
	g_thread_join(yes_thread);
	assert_let_go(fx, "0");
}

/* And the yes waits for a release pass, or a removal, that has the album. */
static void
album_held(Fixture *fx)
{
	yes = (Beside){ fx, "SELECT id FROM music_album FOR UPDATE", 0, 0 };
	yes_thread = start_beside(&yes);
}

static void
test_confirm_waits(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	at(fx, "undo-looked", NULL, album_held, 0, FALSE);
	(void)undo_ask(fx, FALSE);
	g_assert_cmpint(g_atomic_int_get(&yes.over), ==, 1);
	g_thread_join(yes_thread);
	run_once(fx);
	assert_undone(fx);
}

/* ── Between the yes and the job ────────────────────────────────── */

/* A song that changed since the yes, in its size: the job sees it before it
 * begins, and none of the album's files goes back. */
static void
test_changed_since_yes(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	fx->target = 1;
	act(fx, 'W');
	run_once(fx);
	assert_names(fx, 1, "W+ - O");
	assert_names(fx, 2, "W - O");
	assert_names(fx, 3, "W - O");
	assert_album(fx, "written");
	assert_q(fx, "changed_since", "SELECT undo_left FROM music_tag_album");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file WHERE step <> 'settled'");
}

static void
stop_comes(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_fix_undo_stop(fx->music, axis_test_library_n(fx->t, "SELECT max(id) FROM music_tag_undo"), &error));
	g_assert_no_error(error);
}

/* Stop, before the job (@data %NULL), at the album's checks, or once the album
 * is begun: one that is not begun stays as it is, and one that is, is finished. */
static void
test_stop(Fixture *fx, gconstpointer data)
{
	const gchar *point = data;

	written(fx);
	(void)undo_ask(fx, FALSE);
	if (point == NULL)
		stop_comes(fx);
	else
		at(fx, point, NULL, stop_comes, 0, FALSE);
	run_once(fx);
	if (g_strcmp0(point, "undo-begun") == 0) {
		assert_undone(fx);
		assert_q(fx, "done", "SELECT state FROM music_tag_undo");
		return;
	}
	assert_names(fx, 1, "W - O");
	assert_names(fx, 3, "W - O");
	assert_album(fx, "written");
	assert_q(fx, "stopped", "SELECT state FROM music_tag_undo");
	assert_q(fx, "0", "SELECT count(undo_id) FROM music_tag_album");
}

/* A later write of the album that the yes did not see. */
static void
test_later_since_yes(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	sql(fx, "INSERT INTO music_tag_plan (scope, label, made_by, state) VALUES ('all', 'every album', 'alice', 'superseded');"
		"INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at, run_id, ended_at) SELECT (SELECT max(id)"
		" FROM music_tag_plan), album_id, place, 'written', now(), run_id, now() FROM music_tag_album");
	run_once(fx);
	assert_names(fx, 1, "W - O");
	assert_names(fx, 3, "W - O");
	assert_album(fx, "written");
	assert_q(fx, "later_run", "SELECT undo_left FROM music_tag_album WHERE undo_left IS NOT NULL");
}

/* ── Beside other work ──────────────────────────────────────────── */

/* No run is confirmed beside an undo, and no undo beside a run. */
static void
test_one_at_a_time(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 run = 0;

	(void)data;
	written(fx);
	looks_right(fx);
	look(fx, FALSE, &undo);
	sql(fx, "UPDATE music_tag_run SET state = 'waiting', ended_at = NULL");
	refused(fx, undo.digest, AXIS_MUSIC_ERROR_IN_FLIGHT);
	sql(fx, "UPDATE music_tag_run SET state = 'done', ended_at = now()");
	(void)undo_ask(fx, FALSE);
	sql(fx, "UPDATE music_tag_plan SET state = 'ready'");
	g_assert_false(axis_music_fix_run_confirm(fx->music, fx->plan, &all, "any", "alice", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT);
}

static void
read_only(
	Fixture     *fx,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, value, &error));
	g_assert_no_error(error);
}

/* Read-only storage: nothing is confirmed, and one that goes on waits. */
static void
test_read_only(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	read_only(fx, "true");
	refused(fx, "any", AXIS_MUSIC_ERROR_REFUSED);
	read_only(fx, "false");
	(void)undo_ask(fx, FALSE);
	read_only(fx, "true");
	run_once(fx);
	assert_q(fx, "waiting read_only", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_undo");
	assert_names(fx, 1, "W - O");
	read_only(fx, "false");
	run_once(fx);
	assert_undone(fx);
}

/* An import of the album that runs is waited for. */
static void
test_import(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	sql(fx, "INSERT INTO import (module, owner_id, title_label, source_path, state) SELECT 'music', id, 'Copperfen Nights',"
		" 'downloads/new', 'running' FROM music_album");
	run_once(fx);
	assert_q(fx, "waiting album", "SELECT concat_ws(' ', state, waits_for) FROM music_tag_undo");
	assert_names(fx, 1, "W - O");
	sql(fx, "DELETE FROM import");
	later(fx);
	run_once(fx);
	assert_undone(fx);
}

/* The disk fails in the middle: the names stay where they are, and the undo goes
 * on from there. */
static void
test_disk(Fixture *fx, gconstpointer data)
{
	written(fx);
	(void)undo_ask(fx, FALSE);
	if (data == NULL)
		fx->flush_error = EIO;
	else
		at(fx, "undone-exchanged", NULL, NULL, 2, TRUE);
	if (data == NULL) {
		run_once(fx);
		assert_q(fx, "waiting", "SELECT state FROM music_tag_undo");
		later(fx);
	} else {
		/* The disk is away when Axis comes back. */
		g_autofree gchar *away = g_strconcat(fx->folder, " away", NULL);

		run_until_crash(fx);
		g_assert_cmpint(g_rename(fx->folder, away), ==, 0);
		run_once(fx);
		assert_q(fx, "putting_back", "SELECT state FROM music_tag_album");
		g_assert_cmpint(g_rename(away, fx->folder), ==, 0);
		later(fx);
	}
	run_once(fx);
	assert_undone(fx);
}

/* The album is not removed while an undo still has to do with it, and is once it
 * is over. */
static void
test_album_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = NULL;
	gint64 album;
	gint64 id;

	(void)data;
	written(fx);
	album = axis_test_library_n(fx->t, "SELECT id FROM music_album");
	id = undo_ask(fx, FALSE);
	g_assert_false(axis_music_remove(fx->music, album, "alice", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT);
	g_clear_error(&error);
	/* (Nor are its files moved: Remove and recycle its files.) */
	g_assert_false(axis_music_moving_begin(fx->music, album, &conn, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_true(axis_music_fix_undo_stop(fx->music, id, &error));
	run_once(fx);
	g_assert_true(axis_music_remove(fx->music, album, "alice", &error));
	g_assert_no_error(error);
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_original o JOIN import_recycle c ON c.id = o.recycle_id WHERE"
		" c.state = 'kept' AND c.remove_after IS NULL AND o.until > now() + interval '23 hours'");
}

/* The folder has another name since: the original goes to where its song is. */
static void
test_renamed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *moved = NULL;
	g_autofree gchar *song = NULL;
	g_autoptr(GBytes) now = NULL;

	(void)data;
	written(fx);
	moved = g_strdup_printf("%s, renamed", fx->folder);
	song = g_build_filename(moved, "01.mp3", NULL);
	g_assert_cmpint(g_rename(fx->folder, moved), ==, 0);
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_album(fx, "undone");
	now = bytes_of(song);
	g_assert_nonnull(now);
	g_assert_true(g_bytes_equal(now, fx->bytes[1]));
}

/* ── The order, and the first album ─────────────────────────────── */

/* The album's title changed, and the album is compared, confirmed and written
 * again. */
static void
write_again(Fixture *fx)
{
	sql(fx, "UPDATE meta_title SET title = 'Copperfen Days'; UPDATE meta_music_release SET title = 'Copperfen Days'");
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
}

/*
 * Spec (music): A later run.  The earlier run's undo says that the later one is
 * undone first.  After both, the first original is there, byte for byte.
 */
static void
test_later_first(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	GBytes *first[SONGS + 1] = { NULL };
	ino_t inode[SONGS + 1];
	gint64 early;
	gint64 late;
	guint i;

	(void)data;
	written(fx);
	looks_right(fx);
	early = fx->row;
	for (i = 1; i <= SONGS; i++) {
		first[i] = g_bytes_ref(fx->bytes[i]);
		inode[i] = fx->inode[i];
	}
	write_again(fx);
	late = fx->row;
	g_assert_cmpint(late, >, early);
	fx->row = early;
	look(fx, FALSE, &undo);
	g_assert_cmpuint(undo.later, ==, 1);
	g_assert_cmpuint(undo.albums, ==, 0);
	refused(fx, undo.digest, AXIS_MUSIC_ERROR_EXPIRED);
	fx->row = late;
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_album(fx, "undone");
	assert_original(fx, 1);
	fx->row = early;
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_album(fx, "undone");
	for (i = 1; i <= SONGS; i++) {
		g_bytes_unref(fx->bytes[i]);
		fx->bytes[i] = first[i];
		fx->inode[i] = inode[i];
		assert_original(fx, i);
	}
}

/* A first album that ended part written ends the block of every other write once
 * its undo put every file back. */
static void
test_first_in_part(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 run = 0;

	(void)data;
	written(fx);
	sql(fx, "UPDATE music_tag_album SET state = 'part_written', reason = 'kept_open'; UPDATE music_tag_file SET"
		" original_until = NULL");
	sql(fx, "UPDATE meta_title SET title = 'Copperfen Days'; UPDATE meta_music_release SET title = 'Copperfen Days'");
	{
		const gint64 row = fx->row;
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);

		plan(fx);
		g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &all, &batch, &error));
		g_assert_false(axis_music_fix_run_confirm(fx->music, fx->plan, &all, batch.digest, "alice", &run, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
		g_clear_error(&error);
		fx->row = row;
	}
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_album(fx, "undone");
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	/* (The undo had each song read again, and the test's songs are shorter than
	 * the tracks they are.) */
	sql(fx, "UPDATE music_disk_file d SET duration_ms = f.length_ms FROM music_file f WHERE f.file_id = d.file_id");
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
}

/* An undo without a job gets one, as a run does. */
static void
test_wake(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	sql(fx, "DELETE FROM job");
	g_assert_true(axis_music_fix_run_wake(fx->music, &error));
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'music.tags_run'");
}

static gboolean
undo_over(gpointer data)
{
	Fixture *fx = data;

	return axis_test_library_n(fx->t, "SELECT count(*) FROM music_tag_undo WHERE state = 'done'") == 1;
}

/*
 * One case with all of it: the page of the album that Fix tags wrote leads to
 * the page that says what its undo does; opening that moves nothing; the form
 * that it has is posted; the job that the press queued runs on the real queue;
 * and each song is then, byte for byte, the file that was there first, with
 * Axis's file in the recycle folder.
 */
static void
test_press_to_file(Fixture *fx, gconstpointer data)
{
	static const gchar digest[] = "name=\"digest\" value=\"";
	static const gchar album[] = "name=\"album\" value=\"";
	const AxisJobHandlerInfo *handlers = axis_music_get_module()->job_handlers;
	g_autoptr(AxisJobRegistry) kinds = NULL;
	g_autoptr(AxisJobQueue) jobs = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(SoupSession) session = NULL;
	g_autofree gchar *body = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *run = NULL;
	g_autofree gchar *admin = NULL;
	g_autofree gchar *viewer = NULL;
	g_autoptr(GBytes) wrote = NULL;
	HtmxServer *server = htmx_server_new();
	AxisWebAuth *auth;
	AxisWeb *web;
	AxisTestReply reply;
	guint16 port;
	guint i;

	(void)data;
	written(fx);
	{
		g_autofree gchar *song = song_path(fx, 1);

		wrote = bytes_of(song);
		g_assert_false(g_bytes_equal(wrote, fx->bytes[1]));
	}
	g_assert_true(htmx_server_listen_on(server, "127.0.0.1", 0, &error));
	auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	web = axis_web_new(server, fx->registry, auth);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, TRUE, &error));
	g_assert_true(htmx_server_start(server, &error));
	g_assert_no_error(error);
	admin = axis_web_auth_open_test_session(auth, "bob", AXIS_USER_ROLE_ADMIN);
	viewer = axis_web_auth_open_test_session(auth, "vera", AXIS_USER_ROLE_USER);
	port = axis_test_web_port(server);
	session = soup_session_new_with_options("timeout", 30, NULL);

	page = g_strdup_printf("/music/tags/albums/%" G_GINT64_FORMAT, axis_test_library_n(fx->t, "SELECT id FROM music_album"));
	run = g_strdup_printf("/music/tags/runs/%" G_GINT64_FORMAT, the_run(fx));
	path = g_strdup_printf("%s/undo", run);
	form = g_strdup_printf("%s?album=%" G_GINT64_FORMAT, path, fx->row);
	reply = axis_test_web_request(session, port, "GET", page, admin, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_nonnull(strstr(reply.body, form));
	g_assert_nonnull(strstr(reply.body, ">Undo this album</a>"));
	g_assert_nonnull(strstr(reply.body, ">They look right</button>"));
	g_assert_nonnull(strstr(reply.body, "Axis asks again only when you undo all that Fix tags wrote."));
	axis_test_reply_clear(&reply);
	/* Read-only storage: what it would do, and why there is no button. */
	read_only(fx, "true");
	reply = axis_test_web_request(session, port, "GET", form, admin, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_nonnull(strstr(reply.body, "Read-only storage is on, so Axis moves no file"));
	g_assert_null(strstr(reply.body, digest));
	axis_test_reply_clear(&reply);
	read_only(fx, "false");
	reply = axis_test_web_request(session, port, "GET", form, viewer, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Two of its originals have a time that a person gave them: the page says
	 * that the undo is impossible after it. */
	sql(fx, "UPDATE import_recycle SET remove_after = now() + interval '1 day' WHERE id > (SELECT min(id) FROM import_recycle)");
	reply = axis_test_web_request(session, port, "GET", form, admin, NULL, NULL);
	g_assert_nonnull(strstr(reply.body, "A person let 2 of these originals go. Axis deletes them for good at a cleanup after "));
	g_assert_nonnull(strstr(reply.body, "and they cannot be put back then."));
	axis_test_reply_clear(&reply);
	sql(fx, "UPDATE import_recycle SET remove_after = NULL");
	reply = axis_test_web_request(session, port, "GET", form, admin, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_null(strstr(reply.body, "A person let "));
	g_assert_nonnull(strstr(reply.body, "Axis puts back 3 original files of 1 album, byte for byte, from the recycle folder."));
	g_assert_nonnull(strstr(reply.body, "Axis reads every file of an album before the first of them changes places."));
	g_assert_nonnull(strstr(reply.body, "can still stop an album in the middle."));
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_undo");
	{
		g_autofree gchar *token = axis_test_web_csrf_token(reply.body);
		g_autofree gchar *escaped = NULL;
		const gchar *at_digest = strstr(reply.body, digest);
		const gchar *at_album = strstr(reply.body, album);

		g_assert_nonnull(token);
		g_assert_nonnull(at_digest);
		g_assert_nonnull(at_album);
		escaped = g_uri_escape_string(token, NULL, TRUE);
		body = g_strdup_printf("_csrf=%s&digest=%.64s&album=%" G_GINT64_FORMAT, escaped, at_digest + strlen(digest),
			g_ascii_strtoll(at_album + strlen(album), NULL, 10));
	}
	axis_test_reply_clear(&reply);
	/* Without the session's token, and as a viewer: nothing. */
	reply = axis_test_web_request(session, port, "POST", path, admin, NULL, strchr(body, '&') + 1);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(session, port, "POST", path, viewer, NULL, body);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_undo");
	reply = axis_test_web_request(session, port, "POST", path, admin, NULL, body);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_nonnull(strstr(axis_test_reply_header(&reply, "Location"), "done=undo-started"));
	axis_test_reply_clear(&reply);
	assert_names(fx, 1, "W - O");
	/* Pressed twice: one undo, and its page. */
	reply = axis_test_web_request(session, port, "POST", path, admin, NULL, body);
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_nonnull(strstr(axis_test_reply_header(&reply, "Location"), "done=undo-goes-on"));
	axis_test_reply_clear(&reply);
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_undo");
	reply = axis_test_web_request(session, port, "GET", run, admin, NULL, NULL);
	g_assert_nonnull(strstr(reply.body, "The undo waits."));
	g_assert_nonnull(strstr(reply.body, "0 of 1 album looked after."));
	axis_test_reply_clear(&reply);
	/* Nobody is asked about an album whose undo is confirmed. */
	reply = axis_test_web_request(session, port, "GET", page, admin, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_null(strstr(reply.body, "They look right"));
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(session, port, "GET", run, admin, NULL, NULL);
	g_assert_nonnull(strstr(reply.body, ">Stop the undo</button>"));
	axis_test_reply_clear(&reply);

	sql(fx, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE kind = 'music.tags_compare'");
	kinds = axis_job_registry_new();
	for (i = 0; handlers[i].kind != NULL; i++) {
		if (strcmp(handlers[i].kind, AXIS_MUSIC_FIX_TAGS_KIND) == 0)
			g_assert_true(axis_job_registry_add(kinds, &handlers[i], fx->music, &error));
	}
	jobs = axis_job_queue_new(fx->t->pool, kinds);
	axis_job_queue_set_poll_interval(jobs, 50);
	g_assert_true(axis_job_queue_start(jobs, &error));
	g_assert_no_error(error);
	g_assert_true(axis_test_pump_until(undo_over, fx, AXIS_TEST_WAIT_MS));
	axis_job_queue_stop(jobs, 10000);
	g_assert_true(axis_job_queue_wait_threads(jobs, AXIS_TEST_WAIT_MS));
	reply = axis_test_web_request(session, port, "GET", page, admin, NULL, NULL);
	g_assert_nonnull(strstr(reply.body, "it was undone: each of its files is the original again."));
	g_assert_null(strstr(reply.body, "Undo the earlier run too"));
	axis_test_reply_clear(&reply);
	/* The later of two runs is undone: the files have the earlier one's tags,
	 * which has an undo of its own.  (Only the pages of it: the rows are not
	 * what a second run leaves.) */
	sql(fx, "INSERT INTO music_tag_plan (scope, label, made_by, state) VALUES ('all', 'every album', 'alice', 'superseded');"
		"INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at, run_id, ended_at) SELECT (SELECT max(id)"
		" FROM music_tag_plan), album_id, place, 'undone', now(), run_id, now() FROM music_tag_album;"
		"UPDATE music_tag_album SET state = 'written' WHERE id = (SELECT min(id) FROM music_tag_album);"
		"UPDATE import_recycle SET state = 'kept' WHERE how = 'linked'");
	reply = axis_test_web_request(session, port, "GET", page, admin, NULL, NULL);
	g_assert_nonnull(strstr(reply.body, "the last time was undone: its files have the tags that an earlier run wrote."));
	g_assert_null(strstr(reply.body, "each of its files is the original again."));
	g_assert_nonnull(strstr(reply.body, form));
	g_assert_nonnull(strstr(reply.body, ">Undo the earlier run too</a>"));
	axis_test_reply_clear(&reply);
	sql(fx, "UPDATE music_tag_album SET state = 'undone'; UPDATE import_recycle SET state = 'restored' WHERE how = 'linked'");

	assert_undone(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *song = song_path(fx, i);
		g_autoptr(GBytes) now = bytes_of(song);

		g_assert_true(g_bytes_equal(now, fx->bytes[i]));
	}
	{
		g_autofree gchar *song = song_path(fx, 1);
		g_autofree gchar *base = g_path_get_basename(song);
		g_autofree gchar *kept = g_build_filename(fx->recycled, base, NULL);
		g_autoptr(GBytes) taken_out = bytes_of(kept);

		g_assert_true(g_bytes_equal(taken_out, wrote));
	}
	reply = axis_test_web_request(session, port, "GET", page, admin, NULL, NULL);
	g_assert_nonnull(strstr(reply.body, "and it was undone: each of its files is the original again."));
	g_assert_null(strstr(reply.body, "Undo this album"));
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(session, port, "GET", run, admin, NULL, NULL);
	g_assert_nonnull(strstr(reply.body, "The undo is done."));
	g_assert_null(strstr(reply.body, "Undo this run"));
	g_assert_null(strstr(reply.body, "hx-get"));
	axis_test_reply_clear(&reply);

	htmx_server_stop(server);
	axis_web_stop(web);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(web);
	axis_web_auth_free(auth);
	g_object_unref(server);
}

/* ── The attacks of the review of pull request 271 ──────────────── */

static void
leave_first_alone(Fixture *fx)
{
	/* (As in an album whose other files had their tags already, or that is one
	 * song long: Fix tags wrote song 1 alone.) */
	sql(fx, "UPDATE music_tag_file SET step = NULL, direction = NULL, step_boot = NULL, temp_name = NULL, recycle_id ="
		" NULL, original_until = NULL WHERE rel_path NOT LIKE '%/01.mp3'; UPDATE import_recycle SET state = 'gone' WHERE id NOT IN"
		" (SELECT recycle_id FROM music_tag_file WHERE recycle_id IS NOT NULL)");
}

static void
yes_in_exchange(gpointer data)
{
	axis_volume_write_test_exchange_hook(NULL, NULL);
	(void)undo_ask(data, FALSE);
}

/* The yes comes while the release pass has the album in its hands and finds
 * that the disk lost bytes of the song: the pass puts the original back, and
 * the undo has nothing left to do. */
static void
test_a_turned(Fixture *fx, gconstpointer data)
{
	written(fx);
	looks_right(fx);
	leave_first_alone(fx);
	time_passes(fx);
	fx->target = 1;
	act(fx, 'd');
	act(fx, 'B');
	axis_volume_write_test_exchange_hook(yes_in_exchange, fx);
	release(fx);
	axis_volume_write_test_exchange_hook(NULL, NULL);
	assert_names(fx, 1, "O - W+");
	assert_q(fx, "put_back damaged", "SELECT concat_ws(' ', state, reason) FROM music_tag_album");
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_undo WHERE state = 'waiting'");
	/* (The pass says that the undo is over with the album; the job of an undo
	 * that was begun by a version that did not say it comes to the same end.) */
	assert_q(fx, "1", "SELECT count(undo_over) FROM music_tag_album");
	if (data != NULL)
		sql(fx, "UPDATE music_tag_album SET undo_over = NULL");
	run_once(fx);
	assert_q(fx, "done", "SELECT state FROM music_tag_undo");
	assert_q(fx, "put_back damaged", "SELECT concat_ws(' ', state, reason) FROM music_tag_album");
	assert_q(fx, "0", "SELECT count(*) FROM music_event WHERE text LIKE '%were not taken back%'");
}

/* The power goes after the exchange of an undo, and the disk loses bytes of the
 * original (its times stay): the good file is the one in the recycle folder. */
static void
test_a_original_damaged(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	struct stat st;
	gint fd;

	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	at(fx, "undone-exchanged", "B", NULL, 0, TRUE);
	run_until_crash(fx);
	path = song_path(fx, 3);
	fd = open(path, O_WRONLY | O_CLOEXEC);
	g_assert_cmpint(fstat(fd, &st), ==, 0);
	g_assert_cmpint(pwrite(fd, "\0\0\0\0\0\0\0\0", 8, 300), ==, 8);
	g_assert_cmpint(futimens(fd, (const struct timespec[2]){ st.st_atim, st.st_mtim }), ==, 0);
	close(fd);
	run_once(fx);
	/* Axis's file, the one good copy, is the song, and both files stay. */
	assert_names(fx, 3, "W - O+");
	assert_names(fx, 2, "W - O");
	assert_album(fx, "written");
	assert_q(fx, "original_damaged", "SELECT undo_left FROM music_tag_album");
	assert_q(fx, "0", "SELECT count(*) FROM music_event WHERE text LIKE '%are the original again%'");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND how = 'linked' AND remove_after IS NULL");
	looks_right(fx);
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "0");
	assert_q(fx, "original_changed", "SELECT string_agg(reason, ' ') FROM music_tag_original");
}

/* A program wrote into the original once it was the song again, and then Axis
 * ended: it is the song, and Axis says that it is not the file that it was.
 * @data: Axis's file is gone from the recycle folder besides. */
static void
test_written_since(Fixture *fx, gconstpointer data)
{
	written(fx);
	(void)undo_ask(fx, FALSE);
	at(fx, "undone-exchanged", "B", NULL, 0, TRUE);
	run_until_crash(fx);
	fx->target = 3;
	act(fx, 'O');
	if (data != NULL) {
		g_autofree gchar *kept = recycle_path(fx, 3);

		g_assert_cmpint(g_unlink(kept), ==, 0);
	}
	run_once(fx);
	assert_names(fx, 3, data != NULL ? "O+ - -" : "O+ - W");
	assert_original(fx, 1);
	assert_album(fx, "undone");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE kind = 'tags_put_back' AND text LIKE '%3 files are the original"
		" again. 03.mp3: Another program wrote into it%'");
	assert_q(fx, "written_since", "SELECT outcome FROM music_tag_file WHERE rel_path LIKE '%/03.mp3'");
}

/* The disk lost the exchange with the power, and the computer was off for
 * longer than Axis's file is kept: the hourly cleanup comes first. */
static void
test_a_lost_long_off(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_undone(fx);
	swap_names(fx, 2);
	act(fx, 'B');
	sql(fx, "UPDATE import_recycle SET remove_after = now() - interval '1 hour' WHERE how = 'moved'");
	cleanup(fx);
	assert_names(fx, 2, "W - O");
	release(fx);
	assert_names(fx, 2, "O - W");
	assert_original(fx, 2);
	assert_album(fx, "undone");
}

/* The same, and another program has the song open: the next pass takes it up,
 * though the system did not start again since. */
static void
test_lost_kept_open(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;

	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	swap_names(fx, 2);
	act(fx, 'B');
	path = song_path(fx, 2);
	fx->held = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
	g_assert_cmpint(fx->held, >=, 0);
	release(fx);
	assert_names(fx, 2, "W - O");
	assert_q(fx, "undoing", "SELECT step FROM music_tag_file WHERE rel_path LIKE '%/02.mp3'");
	close(fx->held);
	fx->held = -1;
	release(fx);
	assert_undone(fx);
}

/* The same, and the original is not the one that was kept by then: the album
 * has the new tags in one song, says so, and holds what it has. */
static void
test_lost_for_good(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;

	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	swap_names(fx, 2);
	path = recycle_path(fx, 2);
	other_bytes(path);
	act(fx, 'B');
	release(fx);
	assert_names(fx, 2, "W - O+");
	assert_album(fx, "part_written original_changed");
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND how = 'linked' AND remove_after IS NULL");
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "0");
}

static void
right_refused(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gboolean changed = TRUE;

	g_assert_false(axis_music_fix_looks_right(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"), "alice",
		&changed, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_assert_false(changed);
	g_assert_false(axis_music_fix_tags_tried(fx->music));
}

/* "They look right" of an album whose undo is confirmed, or done. */
static void
test_a_right_beside_undo(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	right_refused(fx);
	run_once(fx);
	assert_undone(fx);
	right_refused(fx);
	/* An earlier row of the album that is written is not an answer to it. */
	sql(fx, "INSERT INTO music_tag_plan (scope, label, made_by, state) VALUES ('all', 'every album', 'alice', 'superseded');"
		"INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at, run_id, ended_at) SELECT (SELECT max(id)"
		" FROM music_tag_plan), album_id, place, 'undone', now(), run_id, now() FROM music_tag_album;"
		"UPDATE music_tag_album SET state = 'written' WHERE id = (SELECT min(id) FROM music_tag_album)");
	right_refused(fx);
}

static struct
{
	GThread *thread;
	gint     over;	/* (atomic) */
} late_yes;

/* The yes of an undo and the answer at the same moment: the answer has the
 * lock, so that the undo is confirmed after it. */
static gpointer
yes_thread_of(gpointer data)
{
	(void)undo_ask(data, FALSE);
	g_atomic_int_set(&late_yes.over, 1);
	return NULL;
}

static void
yes_beside_right(Fixture *fx)
{
	late_yes.over = 0;
	late_yes.thread = g_thread_new("yes", yes_thread_of, fx);
	g_usleep(400 * 1000);
	g_assert_cmpint(g_atomic_int_get(&late_yes.over), ==, 0);
}

static void
test_right_first(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	at(fx, "looks-right", NULL, yes_beside_right, 0, FALSE);
	looks_right(fx);
	g_thread_join(late_yes.thread);
	assert_q(fx, "waiting", "SELECT state FROM music_tag_undo");
}

/* Every album that Fix tags wrote is undone: nobody has one to look at, so the
 * rule of the first album holds again.  While one stands, it does not. */
static void
test_first_again(Fixture *fx, gconstpointer data)
{
	written(fx);
	looks_right(fx);
	if (data != NULL) {
		g_autofree gchar *state = NULL;

		sql(fx, "INSERT INTO music_tag_plan (scope, label, made_by, state) VALUES ('all', 'every album', 'alice',"
			" 'superseded');"
			"INSERT INTO meta_title (kind, provider, provider_id, title) VALUES ('album', 'musicbrainz',"
			" '5e1b7f0a-0000-4000-8000-0000000000aa', 'Quillmoor Letters');"
			"INSERT INTO music_album (title_id, profile_id) SELECT (SELECT max(id) FROM meta_title), profile_id FROM music_album;"
			"INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at, run_id, ended_at) SELECT (SELECT max(id)"
			" FROM music_tag_plan), (SELECT max(id) FROM music_album), 1, 'written', now(), run_id, now() FROM music_tag_album");
		/* (Written whole, or in part: its originals wait for the same answer.) */
		state = g_strdup_printf("UPDATE music_tag_album SET state = '%s', reason = %s WHERE id = (SELECT max(id) FROM"
			" music_tag_album)", (const gchar *)data, strcmp(data, "written") == 0 ? "NULL" : "'kept_open'");
		sql(fx, state);
	}
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_q(fx, "done", "SELECT state FROM music_tag_undo");
	g_assert_true(axis_music_fix_tags_tried(fx->music) == (data != NULL));
}

/* Undone, written again, and undone again. */
static void
test_a_again(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_undone(fx);
	{
		g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);
	}
	sql(fx, "UPDATE music_disk_file d SET duration_ms = f.length_ms FROM music_file f WHERE f.file_id = d.file_id");
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_album(fx, "undone");
	for (i = 1; i <= SONGS; i++)
		assert_original(fx, i);
	assert_q(fx, "6", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND how = 'moved' AND remove_after IS NOT NULL");
}

/* Axis ended in a song's undo, a program keeps that song open to write, and a
 * person stops the undo. */
static void
test_a_stop_kept_open(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	guint i;

	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	crash_at(fx, "undoing");
	path = song_path(fx, 3);
	fx->held = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
	stop_comes(fx);
	for (i = 0; i < 8; i++) {
		later(fx);
		run_once(fx);
	}
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_undo WHERE state IN ('done', 'stopped')");
	/* Nothing of it changed places, and both files of the song are kept. */
	assert_names(fx, 3, "W - O");
	assert_names(fx, 1, "W - O");
	assert_album(fx, "part_written undo_in_part");
	assert_q(fx, "stuck", "SELECT step FROM music_tag_file WHERE rel_path LIKE '%/03.mp3'");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL");
}

/* The disk is away with an album in hand while Fix tags is off, which is no
 * person's stop of the undo: it waits for as long as it takes. */
static void
test_away_while_off(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *away = NULL;
	guint i;

	(void)data;
	written(fx);
	set_on(fx, "false");
	(void)undo_ask(fx, FALSE);
	at(fx, "undone-exchanged", NULL, NULL, 0, TRUE);
	run_until_crash(fx);
	away = g_strconcat(fx->folder, " away", NULL);
	g_assert_cmpint(g_rename(fx->folder, away), ==, 0);
	for (i = 0; i < 5; i++) {
		run_once(fx);
		later(fx);
	}
	assert_q(fx, "putting_back", "SELECT state FROM music_tag_album");
	g_assert_cmpint(g_rename(away, fx->folder), ==, 0);
	run_once(fx);
	assert_undone(fx);
}

/* A program opens the original in the recycle folder once it was read, just
 * before the names are exchanged. */
static void
test_original_opened(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	at(fx, "undoing", NULL, writer_on_kept, 0, FALSE);
	run_once(fx);
	end_writers(fx);
	assert_names(fx, 3, "W - O+");
	assert_names(fx, 1, "W - O");
	assert_album(fx, "written");
	assert_q(fx, "kept_open", "SELECT undo_left FROM music_tag_album");
}

/* A later run wrote the album between the look and the yes. */
static void
later_comes(Fixture *fx)
{
	sql(fx, "INSERT INTO music_tag_plan (scope, label, made_by, state) VALUES ('all', 'every album', 'alice', 'superseded');"
		"INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at, run_id, ended_at) SELECT (SELECT max(id)"
		" FROM music_tag_plan), album_id, place, 'written', now(), run_id, now() FROM music_tag_album");
}

static void
test_later_beside_yes(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };

	(void)data;
	written(fx);
	look(fx, FALSE, &undo);
	at(fx, "undo-looked", NULL, later_comes, 0, FALSE);
	refused(fx, undo.digest, AXIS_MUSIC_ERROR_EXPIRED);
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_undo");
}

/* ── The cleanup of the recycle folders ─────────────────────────── */

typedef struct
{
	Fixture *fx;
	GThread *thread;
	guint    times;
	gint     over;	/* (atomic) */
	gchar   *digest;
	gint64   run;
} Removing;

static gpointer
yes_refused(gpointer data)
{
	Removing *r = data;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_false(axis_music_fix_undo_confirm(r->fx->music, r->run, r->fx->row, FALSE, r->digest, "bob", &id, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_atomic_int_set(&r->over, 1);
	return NULL;
}

static void
yes_in_removal(gpointer data)
{
	Removing *r = data;

	if (r->times++ > 0)
		return;
	r->thread = g_thread_new("yes", yes_refused, r);
	g_usleep(600 * 1000);
	/* The yes waits for the row of the file that is being removed. */
	g_assert_cmpint(g_atomic_int_get(&r->over), ==, 0);
}

/* The cleanup is first: from its last look at a row until it recorded what
 * became of the file, no yes can hold the original. */
static void
test_cleanup_first(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	Removing r = { fx, NULL, 0, 0, NULL, 0 };
	guint i;

	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	release(fx);
	assert_let_go(fx, "3");
	look(fx, FALSE, &undo);
	r.digest = undo.digest;
	r.run = the_run(fx);
	axis_volume_write_test_removing_hook(yes_in_removal, &r);
	cleanup(fx);
	axis_volume_write_test_removing_hook(NULL, NULL);
	g_thread_join(r.thread);
	g_assert_cmpuint(r.times, ==, 3);
	for (i = 1; i <= SONGS; i++)
		assert_names(fx, i, "W - -");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_undo");
}

static void
session_ends(gpointer data)
{
	sql(data, "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE datname = current_database() AND state ="
		" 'idle in transaction' AND pid <> pg_backend_pid()");
}

/* The database ended the session while the file was removed, as it does with one
 * that is idle in a transaction for minutes: what became of the file is
 * recorded all the same. */
static void
test_cleanup_session(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	release(fx);
	axis_volume_write_test_removing_hook(session_ends, fx);
	cleanup(fx);
	axis_volume_write_test_removing_hook(NULL, NULL);
	assert_names(fx, 1, "W - -");
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'removed' AND note IS NULL");
}

/* A row that somebody has locked for longer than a lock is waited for is left
 * for the next cleanup, and the others go. */
static void
test_cleanup_locked(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;

	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	release(fx);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT id FROM import_recycle WHERE id = (SELECT min(id) FROM import_recycle WHERE"
	        " remove_after IS NOT NULL) FOR UPDATE", 0, NULL, NULL, &error));
	cleanup(fx);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(fx->t->pool, conn);
	assert_q(fx, "2", "SELECT count(*) FROM import_recycle WHERE state = 'removed'");
	assert_let_go(fx, "1");
	cleanup(fx);
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'removed'");
}

/* A further name of the original, or of Axis's file (a hard link by another
 * program). */
static void
test_a_hard_link(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *further = NULL;
	g_autofree gchar *path = NULL;
	guint i;

	written(fx);
	further = g_build_filename(fx->folder, "further.mp3", NULL);
	path = path_of(fx, 2, data != NULL);
	g_assert_cmpint(link(path, further), ==, 0);
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_album(fx, "undone");
	for (i = 1; i <= SONGS; i++)
		assert_names(fx, i, "O - W");
}

/* The power goes after the exchange of an undo, and another program emptied the
 * song: Axis's file is the only copy of the music, and has no end. */
static void
b_undo_emptied(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;

	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	at(fx, "undone-exchanged", "B", NULL, 0, TRUE);
	run_until_crash(fx);
	path = song_path(fx, 3);
	g_assert_cmpint(truncate(path, 0), ==, 0);
	run_once(fx);
	sql(fx, "UPDATE import_recycle SET remove_after = now() - interval '1 minute' WHERE remove_after IS NOT NULL");
	release(fx);
	cleanup(fx);
	{
		g_autofree gchar *names = names_of(fx, 3);

		g_test_message("the names: %s", names);
		g_assert_nonnull(strchr(names, 'W'));
	}
	/* It is on the page of what Axis keeps, where a person lets it go. */
	{
		g_auto(AxisMusicFixKept) kept = { 0 };
		g_auto(AxisMusicFixKept) ended = { 0 };
		g_autoptr(GError) error = NULL;

		assert_q(fx, "undone_changed", "SELECT string_agg(o.reason, ' ') FROM music_tag_original o JOIN import_recycle c ON"
			" c.id = o.recycle_id WHERE c.remove_after IS NULL AND c.how = 'moved'");
		g_assert_nonnull(axis_music_fix_file_reason_words("undone_changed"));
		g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
		g_assert_cmpuint(kept.files, ==, 1);
		g_assert_true(axis_music_fix_kept_end(fx->music, 0, kept.digest, "alice", &ended, &error));
		g_assert_no_error(error);
		sql(fx, "UPDATE import_recycle SET remove_after = now() - interval '1 minute' WHERE remove_after IS NOT NULL");
		release(fx);
		cleanup(fx);
		assert_names(fx, 3, "O+ - -");
	}
}

/* The same after a program that wrote other tags alone: the song has its audio,
 * and Axis's file has its period. */
static void
b_undo_tagged(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	at(fx, "undone-exchanged", "B", NULL, 0, TRUE);
	run_until_crash(fx);
	fx->target = 3;
	act(fx, 'p');
	run_once(fx);
	assert_names(fx, 3, "O+ - W");
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_original");
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle c JOIN music_tag_file f ON f.temp_inode = c.inode WHERE f.rel_path"
		" LIKE '%/03.mp3' AND c.remove_after > now()");
}

/* A person let the originals of a held album go.  Until they are deleted, an undo
 * can still be confirmed, says until when, and holds them again; after that
 * there is nothing to undo with, and the page says so. */
static void
b_after_let_go(Fixture *fx, gconstpointer data)
{
	const gboolean late = data != NULL;
	g_auto(AxisMusicFixKept) kept = { 0 };
	g_auto(AxisMusicFixKept) ended = { 0 };
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;

	written(fx);
	looks_right(fx);
	time_passes(fx);
	act(fx, 's');
	release(fx);
	assert_let_go(fx, "0");
	look(fx, TRUE, &undo);
	g_assert_cmpuint(undo.can, ==, 2);
	g_assert_cmpuint(undo.let, ==, 0);
	axis_music_fix_undo_clear(&undo);
	g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
	g_assert_cmpuint(kept.files, ==, 3);
	g_assert_true(axis_music_fix_kept_end(fx->music, 0, kept.digest, "alice", &ended, &error));
	g_assert_no_error(error);
	if (late) {
		sql(fx, "UPDATE import_recycle SET remove_after = now()");
		cleanup(fx);
		look(fx, TRUE, &undo);
		g_assert_cmpuint(undo.can, ==, 0);
		g_assert_cmpuint(undo.left->len, ==, 3);
		assert_names(fx, 2, "W - -");
		return;
	}
	look(fx, TRUE, &undo);
	g_assert_cmpuint(undo.can, ==, 2);
	g_assert_cmpuint(undo.let, ==, 2);
	g_assert_cmpint(undo.let_at, >, g_get_real_time() / G_USEC_PER_SEC + 23 * 3600);
	(void)undo_ask(fx, TRUE);
	/* The two that it takes, and not the one of the song that is gone. */
	assert_q(fx, "2", "SELECT count(*) FROM import_recycle WHERE how = 'linked' AND remove_after IS NULL");
	/* Nothing on the page can be let go while the undo has the album. */
	axis_music_fix_kept_clear(&kept);
	g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
	g_assert_cmpuint(kept.files, ==, 0);
	run_once(fx);
	assert_names(fx, 2, "O - W");
	assert_names(fx, 3, "O - W");
}

/* A person has the page of a held album open when its undo is confirmed: their
 * yes ends nothing, so that the undo has its originals. */
static void
b_let_go_beside_undo(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixKept) kept = { 0 };
	g_auto(AxisMusicFixKept) ended = { 0 };
	g_autoptr(GError) error = NULL;

	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	act(fx, 's');
	release(fx);
	g_assert_true(axis_music_fix_kept_load(fx->music, 0, &kept, &error));
	g_assert_cmpuint(kept.files, ==, 3);
	(void)undo_ask(fx, TRUE);
	g_assert_false(axis_music_fix_kept_end(fx->music, 0, kept.digest, "alice", &ended, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	assert_q(fx, "0", "SELECT count(remove_after) FROM import_recycle");
	run_once(fx);
	assert_names(fx, 2, "O - W");
	assert_names(fx, 3, "O - W");
}

static void
slow_removal(gpointer data)
{
	Fixture *fx = data;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;

	g_usleep(1500 * 1000);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM import_recycle WHERE state = 'kept' FOR UPDATE NOWAIT", 0, NULL, NULL,
		&error));
	g_assert_no_error(error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(fx->t->pool, conn);
}

/* A disk hangs in the middle of a removal: the row's lock and the connection's
 * transaction end after a while, and what became of the file is recorded. */
static void
b_idle_limit(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	looks_right(fx);
	time_passes(fx);
	release(fx);
	sql(fx, "UPDATE import_recycle SET remove_after = NULL WHERE id <> (SELECT min(id) FROM import_recycle)");
	axis_import_cleanup_test_idle_ms(300);
	axis_volume_write_test_removing_hook(slow_removal, fx);
	cleanup(fx);
	axis_volume_write_test_removing_hook(NULL, NULL);
	axis_import_cleanup_test_idle_ms(0);
	assert_q(fx, "1", "SELECT count(*) FROM import_recycle WHERE state = 'removed' AND note IS NULL");
}

/* After a restart, one undone album has a song without a library folder: the
 * pass goes on with the others, and is no error. */
static void
b_undone_unloadable(Fixture *fx, gconstpointer data)
{
	(void)data;
	written(fx);
	(void)undo_ask(fx, FALSE);
	run_once(fx);
	assert_undone(fx);
	act(fx, 'B');
	sql(fx, "UPDATE music_tag_file SET root_id = NULL, library_file_id = NULL WHERE rel_path LIKE '%/01.mp3'");
	release(fx);
}

int
main(int argc, char **argv)
{
	guint i;

	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-bytes", Fixture, NULL, test_bytes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-attributes", Fixture, NULL, test_undo_attributes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-run", Fixture, NULL, test_run);
	for (i = 0; i < G_N_ELEMENTS(crashes); i++)
		add_case("/music/fix/crash-undo-", crashes[i].name, &crashes[i], test_crash);
	AXIS_TEST_ADD_DB_CASE("/music/fix/crash-undo-writer-waiting", Fixture, "killed", test_opened);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-opened-during", Fixture, NULL, test_opened);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-exchange-lost-in-hand", Fixture, NULL, test_lost);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-ahead-exchange-lost", Fixture, "later", test_lost);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-kept-open", Fixture, NULL, test_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-times-only", Fixture, NULL, test_times);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-changed-file", Fixture, "W changed_since", test_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-replaced-file", Fixture, "X changed_since", test_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-original-gone", Fixture, "r original_gone", test_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-original-longer", Fixture, "O original_changed", test_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-all-or-nothing", Fixture, NULL, test_changed_inside);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-files-that-can", Fixture, "undo-begun", test_changed_inside);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-original-changed", Fixture, NULL, test_original_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-holds-originals", Fixture, NULL, test_holds);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-takes-back-release", Fixture, NULL, test_takes_back);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-removed-meanwhile", Fixture, NULL, test_removed_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-cleanup-waits", Fixture, NULL, test_cleanup_waits);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-release-waits", Fixture, NULL, test_release_waits);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-confirm-waits", Fixture, NULL, test_confirm_waits);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-changed-since-yes", Fixture, NULL, test_changed_since_yes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-stop", Fixture, NULL, test_stop);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-stop-at-checks", Fixture, "undo-checked", test_stop);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-stop-in-hand", Fixture, "undo-begun", test_stop);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-later-since-yes", Fixture, NULL, test_later_since_yes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-one-at-a-time", Fixture, NULL, test_one_at_a_time);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-read-only", Fixture, NULL, test_read_only);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-waits-for-import", Fixture, NULL, test_import);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-disk-flush", Fixture, NULL, test_disk);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-disk-away", Fixture, "away", test_disk);
	AXIS_TEST_ADD_DB_CASE("/music/fix/album-removed", Fixture, NULL, test_album_removed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-after-rename", Fixture, NULL, test_renamed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-later-run-first", Fixture, NULL, test_later_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-first-in-part", Fixture, NULL, test_first_in_part);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-press-to-file", Fixture, NULL, test_press_to_file);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/turned-beside-yes", Fixture, NULL, test_a_turned);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/original-damaged", Fixture, NULL, test_a_original_damaged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/lost-long-off", Fixture, NULL, test_a_lost_long_off);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/right-beside-undo", Fixture, NULL, test_a_right_beside_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/again", Fixture, NULL, test_a_again);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/stop-kept-open", Fixture, NULL, test_a_stop_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/original-linked", Fixture, NULL, test_a_hard_link);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/written-linked", Fixture, "W", test_a_hard_link);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-wake", Fixture, NULL, test_wake);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-kept-open-begun", Fixture, "undo-begun", test_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-original-changed-first", Fixture, "1", test_original_changed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/attack-undo/turned-by-the-job", Fixture, "job", test_a_turned);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-written-since", Fixture, NULL, test_written_since);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-written-since-gone", Fixture, "gone", test_written_since);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-lost-kept-open", Fixture, NULL, test_lost_kept_open);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-lost-for-good", Fixture, NULL, test_lost_for_good);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-beside-right", Fixture, NULL, test_right_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-first-again", Fixture, NULL, test_first_again);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-first-stands", Fixture, "written", test_first_again);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-first-stands-in-part", Fixture, "part_written", test_first_again);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-away-while-off", Fixture, NULL, test_away_while_off);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-original-opened", Fixture, NULL, test_original_opened);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-later-beside-yes", Fixture, NULL, test_later_beside_yes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-cleanup-first", Fixture, NULL, test_cleanup_first);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-cleanup-session", Fixture, NULL, test_cleanup_session);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-cleanup-locked", Fixture, NULL, test_cleanup_locked);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/undo-emptied", Fixture, NULL, b_undo_emptied);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/undone-unloadable", Fixture, NULL, b_undone_unloadable);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/undo-tagged", Fixture, NULL, b_undo_tagged);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/undo-after-let-go", Fixture, NULL, b_after_let_go);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/undo-after-let-go-late", Fixture, "late", b_after_let_go);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/let-go-beside-undo", Fixture, NULL, b_let_go_beside_undo);
	AXIS_TEST_ADD_DB_CASE("/music/fix/second/cleanup-idle-limit", Fixture, NULL, b_idle_limit);
	return g_test_run();
}
