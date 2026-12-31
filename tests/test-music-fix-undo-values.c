/*
 * test-music-fix-undo-values.c - Fix tags: the old values of an album, or of a
 * run, written back once the originals are gone
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (openspec/changes/add-music-module, task 8.9; design.md section 13, Undo.)
 * The album and what its songs' three names hold: axis-test-fix-tags.h.  What
 * a file has of tags is read here from its bytes, by a reader of the tests'
 * own.
 */

#include "axis-test-fix-tags.h"

/* ── What a file has ────────────────────────────────────────────── */

static gint
by_text(gconstpointer a, gconstpointer b)
{
	return strcmp(*(gchar *const *)a, *(gchar *const *)b);
}

static guint32
get32(const guint8 *p)
{
	return ((guint32)p[0] << 24) | ((guint32)p[1] << 16) | ((guint32)p[2] << 8) | p[3];
}

static guint32
get32le(const guint8 *p)
{
	return ((guint32)p[3] << 24) | ((guint32)p[2] << 16) | ((guint32)p[1] << 8) | p[0];
}

static guint32
get_safe(const guint8 *p)
{
	return ((guint32)p[0] << 21) | ((guint32)p[1] << 14) | ((guint32)p[2] << 7) | p[3];
}

/* One frame or comment, its bytes as text. */
static gchar *
shown(
	const guint8 *data,
	gsize         n
){
	GString *out = g_string_new(NULL);
	gsize i;

	for (i = 0; i < n; i++) {
		if (data[i] >= 0x20 && data[i] < 0x7f)
			g_string_append_c(out, (gchar)data[i]);
		else
			g_string_append_printf(out, "<%02x>", data[i]);
	}
	return g_string_free(out, FALSE);
}

/* Every frame of the ID3v2 tag at the start of @bytes, or every comment of a
 * FLAC file, byte for byte and in no order. */
static gchar *
tags_in(GBytes *bytes)
{
	g_autoptr(GPtrArray) all = g_ptr_array_new_with_free_func(g_free);
	gsize n = 0;
	const guint8 *p = g_bytes_get_data(bytes, &n);
	gsize at = 4;

	if (memcmp(p, "ID3", 3) == 0) {
		const gsize end = 10 + get_safe(p + 6);
		const guint version = p[3];

		for (at = 10; at + 10 <= end && p[at] != 0;) {
			const gsize length = version == 4 ? get_safe(p + at + 4) : get32(p + at + 4);

			g_ptr_array_add(all, shown(p + at, 10 + length));
			at += 10 + length;
		}
	} else if (memcmp(p, "fLaC", 4) == 0) {
		for (;;) {
			const guint8 type = p[at];
			const gsize length = get32(p + at) & 0xffffff;

			if ((type & 0x7f) == 4) {
				const guint8 *c = p + at + 4;
				guint32 left;

				c += 4 + get32le(c);
				for (left = get32le(c), c += 4; left > 0; left--) {
					const guint32 size = get32le(c);

					g_ptr_array_add(all, shown(c + 4, size));
					c += 4 + size;
				}
			}
			at += 4 + length;
			if ((type & 0x80) != 0)
				break;
		}
	}
	g_ptr_array_sort(all, by_text);
	g_ptr_array_add(all, NULL);
	return g_strjoinv("\n", (gchar **)all->pdata);
}

static gchar *
tags_of(
	Fixture *fx,
	guint    n
){
	g_autofree gchar *path = song_path(fx, n);
	g_autoptr(GBytes) bytes = bytes_of(path);

	g_assert_nonnull(bytes);
	return tags_in(bytes);
}

/* The SHA-256 of the song @n behind its ID3v2 tag, or behind a FLAC file's
 * blocks: the made-up songs have no tag at their end. */
static gchar *
audio_sum(
	Fixture *fx,
	guint    n
){
	g_autofree gchar *path = song_path(fx, n);
	g_autoptr(GBytes) bytes = bytes_of(path);
	gsize length = 0;
	const guint8 *p = g_bytes_get_data(bytes, &length);
	gsize at = 0;

	if (memcmp(p, "ID3", 3) == 0) {
		at = 10 + get_safe(p + 6);
	} else if (memcmp(p, "fLaC", 4) == 0) {
		gboolean last = FALSE;

		for (at = 4; !last; at += 4 + (get32(p + at) & 0xffffff))
			last = (p[at] & 0x80) != 0;
	}
	return g_compute_checksum_for_data(G_CHECKSUM_SHA256, p + at, length - at);
}

/* What follows the tag at the start of an MP3 file. */
static void
assert_audio(
	GBytes *one,
	GBytes *two
){
	gsize n[2];
	const guint8 *p[2] = { g_bytes_get_data(one, &n[0]), g_bytes_get_data(two, &n[1]) };
	guint i;

	for (i = 0; i < 2; i++) {
		const gsize tag = memcmp(p[i], "ID3", 3) == 0 ? 10 + get_safe(p[i] + 6) : 0;

		p[i] += tag;
		n[i] -= tag;
	}
	g_assert_cmpmem(p[0], n[0], p[1], n[1]);
}

/* The song @n is saved anew by another program, as the made-up tag @frames of
 * @version in front of the same audio. */
static void
save_with(
	Fixture    *fx,
	guint       n,
	guint       version,
	GByteArray *frames
){
	g_autofree gchar *path = song_path(fx, n);
	g_autoptr(GBytes) bytes = bytes_of(path);
	g_autoptr(GByteArray) out = g_byte_array_new();
	gsize length = 0;
	const guint8 *p = g_bytes_get_data(bytes, &length);
	const gsize tag = memcmp(p, "ID3", 3) == 0 ? 10 + get_safe(p + 6) : 0;

	id3(out, version, 0, frames);
	g_byte_array_append(out, p + tag, (guint)(length - tag));
	g_assert_true(g_file_set_contents(path, (const gchar *)out->data, (gssize)out->len, NULL));
	g_assert_cmpint(g_chmod(path, 0644), ==, 0);
}

/* A person gives the frame @id of the song @n another value, and changes
 * nothing else; %NULL takes it out. */
static void
edit(
	Fixture     *fx,
	guint        n,
	const gchar *id,
	const gchar *value
){
	g_autofree gchar *path = song_path(fx, n);
	g_autoptr(GBytes) bytes = bytes_of(path);
	g_autoptr(GByteArray) frames = g_byte_array_new();
	const guint8 *p = g_bytes_get_data(bytes, NULL);
	const gsize end = 10 + get_safe(p + 6);
	const guint version = p[3];
	gsize at;

	for (at = 10; at + 10 <= end && p[at] != 0;) {
		const gsize length = 10 + (version == 4 ? get_safe(p + at + 4) : get32(p + at + 4));

		if (memcmp(p + at, id, 4) != 0)
			g_byte_array_append(frames, p + at, (guint)length);
		at += length;
	}
	if (value != NULL)
		text(frames, version, id, 0, value);
	save_with(fx, n, version, frames);
}

/* ── The undo by the values ─────────────────────────────────────── */

static void
scan(Fixture *fx)
{
	g_autoptr(AxisScanResult) result = axis_test_library_scan(fx->t, fx->root_id);

	g_assert_nonnull(result);
}

static gint64
run_of(
	Fixture *fx,
	gint64   row
){
	return axis_test_library_n(fx->t, "SELECT run_id FROM music_tag_album WHERE id = %" G_GINT64_FORMAT, row);
}

/* The originals of every album are let go in their time, as they are on a
 * server: the job of the originals, and then the cleanup. */
static void
originals_go(Fixture *fx)
{
	g_autoptr(AxisImport) import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
	g_autoptr(GError) error = NULL;
	gboolean changed = FALSE;

	g_assert_true(axis_music_fix_looks_right(fx->music, axis_test_library_n(fx->t, "SELECT min(id) FROM music_album"),
	        "alice", &changed, &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE music_tag_file SET original_until = now() - interval '1 minute' WHERE original_until IS NOT NULL");
	g_assert_true(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE import_recycle SET remove_after = now() WHERE remove_after IS NOT NULL");
	g_assert_true(axis_import_run_cleanup(import, 0, NULL, &error));
	g_assert_no_error(error);
}

/* The album is written, and its originals are gone. */
static void
written_long_ago(Fixture *fx)
{
	make_album(fx);
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_written(fx);
	originals_go(fx);
	assert_names(fx, 1, "W - -");
	assert_q(fx, "0", "SELECT count(*) FROM import_recycle WHERE state = 'kept'");
}

static void
look(
	Fixture             *fx,
	gint64               source,
	AxisMusicFixValues  *values
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_fix_values_look(fx->music, run_of(fx, source), source, values, &error));
	g_assert_no_error(error);
}

/* A person asks for the undo of @source, which is refused for @code. */
static void
refused(
	Fixture     *fx,
	gint64       source,
	const gchar *code
){
	g_auto(AxisMusicFixValues) values = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *count = axis_test_db_query(fx->t->db, "SELECT count(*) FROM music_tag_plan");
	AxisMusicFixAsked asked;
	gint64 made = 0;

	look(fx, source, &values);
	g_assert_cmpuint(values.albums, ==, 0);
	g_assert_cmpuint(values.left->len, ==, 1);
	g_assert_cmpstr(((const AxisMusicFixUndoLeft *)g_ptr_array_index(values.left, 0))->code, ==, code);
	g_assert_cmpuint(values.held, ==, strcmp(code, "undo_held") == 0 ? 1 : 0);
	g_assert_false(axis_music_fix_values_ask(fx->music, run_of(fx, source), source, "bob", &made, &asked, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_assert_cmpstr(error->message, ==, axis_music_fix_album_reason_words(code));
	assert_q(fx, count, "SELECT count(*) FROM music_tag_plan");
}

/* What music_file says that the tags of the album's songs are. */
#define TAGS_ARE "SELECT string_agg(m.tags, ' ' ORDER BY f.rel_path) FROM music_file m JOIN library_file f ON f.id = m.file_id"

/* The names of the songs are of the album fx->row from now on, as its plan has
 * them. */
static void
as_planned(Fixture *fx)
{
	guint i;

	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *path = song_path(fx, i);

		g_clear_pointer(&fx->bytes[i], g_bytes_unref);
		if (g_stat(path, &fx->st[i]) != 0)
			continue;
		fx->inode[i] = fx->st[i].st_ino;
		fx->bytes[i] = bytes_of(path);
	}
}

/* A probe of the made-up audio finds a fraction of a second.  Here it finds what
 * music_file has, as in a library. */
static void
lengths(Fixture *fx)
{
	sql(fx, "UPDATE media_info p SET duration_ms = m.length_ms FROM music_file m WHERE m.file_id = p.file_id;"
		"UPDATE music_disk_file p SET duration_ms = m.length_ms FROM music_file m WHERE m.file_id = p.file_id");
}

/* The plan that writes the old values of @source back, compared. */
static void
values_plan(
	Fixture *fx,
	gint64   source
){
	g_autoptr(GError) error = NULL;
	AxisMusicFixAsked asked;

	lengths(fx);
	g_assert_true(axis_music_fix_values_ask(fx->music, run_of(fx, source), source, "bob", &fx->plan, &asked, &error));
	g_assert_no_error(error);
	g_assert_cmpint(asked, ==, AXIS_MUSIC_FIX_ASKED_STARTED);
	fx->row = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE plan_id = %" G_GINT64_FORMAT, fx->plan);
	g_assert_true(axis_music_fix_compare(fx->music, fx->row, NULL, &error));
	g_assert_no_error(error);
	as_planned(fx);
}

/* What the plan does with the field @field of the song @n: its rows' actions
 * and reasons. */
static void
assert_field(
	Fixture     *fx,
	guint        n,
	const gchar *field,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_library_q(fx->t, "SELECT string_agg(concat_ws(' ', c.action, c.why), ', ' ORDER BY c.id)"
		" FROM music_tag_change c JOIN music_tag_file f ON f.id = c.tag_file_id WHERE f.tag_album_id = %" G_GINT64_FORMAT
		" AND f." ROW " AND c.field = '%s'", fx->row, n, field);

	if (g_strcmp0(got, expected) != 0) {
		g_autofree gchar *all = axis_test_library_q(fx->t, "SELECT concat_ws(' ', a.state, a.reason, (SELECT string_agg("
			"concat_ws(' ', f.rel_path, f.verdict, f.reason, (SELECT string_agg(concat_ws(' ', c.key, c.action, c.why), ', ')"
			" FROM music_tag_change c WHERE c.tag_file_id = f.id)), ' | ') FROM music_tag_file f WHERE f.tag_album_id = a.id))"
			" FROM music_tag_album a WHERE a.id = %" G_GINT64_FORMAT, fx->row);

		g_test_message("the files: %s", all);
	}
	g_assert_cmpstr(got, ==, expected);
}

static void
assert_verdict(
	Fixture     *fx,
	guint        n,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_library_q(fx->t, "SELECT concat_ws(' ', verdict, reason) FROM music_tag_file WHERE"
		" tag_album_id = %" G_GINT64_FORMAT " AND " ROW, fx->row, n);

	g_assert_cmpstr(got, ==, expected);
}

/*
 * Spec (music): Undo once the originals are gone.  Each field that the run
 * wrote has its old value again, byte for byte, in an MP3 and in a FLAC file;
 * the audio is the same.  To ask and to compare needs no switch and writes
 * nothing; a write needs the switch.  It has originals of its own.
 */
static void
test_values(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_auto(AxisMusicFixValues) values = { 0 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(GError) error = NULL;
	g_autoptr(GBytes) old = NULL;
	gchar *before[SONGS + 1] = { NULL };
	gint64 source;
	gint64 run = 0;
	guint i;

	(void)data;
	fx->flac = TRUE;
	put_songs(fx, 12);
	for (i = 1; i <= SONGS; i++)
		before[i] = tags_of(fx, i);
	written_long_ago(fx);
	assert_q(fx, "axis axis axis", TAGS_ARE);
	/* (The sum of the audio alone, by which another recording is told.) */
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *sum = audio_sum(fx, i);
		g_autofree gchar *stored = axis_test_library_q(fx->t, "SELECT audio_sum FROM music_tag_file WHERE " ROW, i);

		g_assert_cmpstr(stored, ==, sum);
	}
	old = g_bytes_ref(fx->bytes[1]);
	source = fx->row;
	look(fx, source, &values);
	g_assert_cmpuint(values.albums, ==, 1);
	g_assert_cmpuint(values.files, ==, 3);
	g_assert_cmpuint(values.held + values.gone + values.left->len, ==, 0);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *now = tags_of(fx, i);

		g_assert_cmpstr(now, !=, before[i]);
	}

	set_on(fx, "false");
	values_plan(fx, source);
	assert_album(fx, "planned");
	assert_field(fx, 1, "album", "changed");
	assert_field(fx, 1, "release_id", "removed not_before");
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &all, &batch, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(batch.files, ==, 3);
	g_assert_false(axis_music_fix_run_confirm(fx->music, fx->plan, &all, batch.digest, "bob", &run, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	run_once(fx);
	assert_names(fx, 1, "O - -");

	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *now = tags_of(fx, i);

		assert_names(fx, i, "W - O");
		assert_outcome(fx, i, "settled");
		g_assert_cmpstr(now, ==, before[i]);
		g_free(before[i]);
	}
	{
		g_autofree gchar *path = song_path(fx, 1);
		g_autoptr(GBytes) now = bytes_of(path);

		assert_audio(old, now);
	}
	assert_q(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL");
	assert_q(fx, "3", "SELECT count(*) FROM music_file m JOIN library_file f ON f.id = m.file_id JOIN music_tag_file t ON"
		" t.music_file_id = m.id WHERE f.inode = t.temp_inode AND f.size = t.written_size AND m.sha256 = t.written_sum");
	assert_q(fx, "1", "SELECT count(*) FROM music_event WHERE text LIKE 'Fix tags wrote the old values of an earlier run%'");
	/* What music_file said of the tags before the run is right again. */
	assert_q(fx, "pending pending pending", TAGS_ARE);
	/* The run can be asked for again, and has nothing left to undo. */
	values_plan(fx, source);
	for (i = 1; i <= SONGS; i++)
		assert_verdict(fx, i, "matches");
}

/* The field @field of the song @n goes back all the same, or not. */
static gboolean
choose(
	Fixture     *fx,
	guint        n,
	const gchar *field,
	gboolean     back
){
	g_autoptr(GError) error = NULL;
	gboolean changed = FALSE;

	g_assert_true(axis_music_fix_back(fx->music, axis_test_library_n(fx->t, "SELECT album_id FROM music_tag_album WHERE id = %"
	        G_GINT64_FORMAT, fx->row), file_n(fx, n, "id"), field, back, "bob", &changed, &error));
	g_assert_no_error(error);
	return changed;
}

/*
 * Spec (music): A field that a person changed after the run.  It is kept, and
 * the others go back.  When a person chooses its old value, that goes back
 * too; but one that changes again after the choice is kept again.
 */
static void
test_later_edit(Fixture *fx, gconstpointer data)
{
	const gboolean again = g_strcmp0(data, "again") == 0;
	const gboolean chosen = data != NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	gint64 source;

	put_songs(fx, 12);
	before = tags_of(fx, 1);
	written_long_ago(fx);
	source = fx->row;
	edit(fx, 1, "TALB", "Harbour Demos");
	scan(fx);
	values_plan(fx, source);
	assert_field(fx, 1, "album", "kept changed_since");
	assert_field(fx, 2, "album", "changed");
	/* The page shows both values. */
	assert_q(fx, "Harbour Demos > Old Album", "SELECT concat_ws(' > ', before, after) FROM music_tag_change WHERE why ="
		" 'changed_since'");
	if (chosen) {
		g_autoptr(GError) error = NULL;
		gboolean changed = FALSE;

		g_assert_true(choose(fx, 1, "album", TRUE));
		g_assert_false(choose(fx, 1, "album", TRUE));
		g_assert_true(choose(fx, 1, "album", FALSE));
		g_assert_true(choose(fx, 1, "album", TRUE));
		g_assert_false(axis_music_fix_back(fx->music, axis_test_library_n(fx->t, "SELECT album_id FROM music_tag_album"
		        " LIMIT 1"), file_n(fx, 1, "id"), "no_such_field", TRUE, "bob", &changed, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
		if (again) {
			edit(fx, 1, "TALB", "Harbour Demos, second");
			scan(fx);
		}
		values_plan(fx, source);
		assert_field(fx, 1, "album", again ? "kept changed_since" : "changed");
	}
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 1);
	if (chosen && !again) {
		g_assert_cmpstr(now, ==, before);
	} else {
		g_assert_nonnull(strstr(now, again ? "Harbour Demos, second" : "Harbour Demos"));
		g_assert_null(strstr(now, "Old Album"));
		/* (Every other field went back.) */
		g_assert_nonnull(strstr(now, "1/9"));
		g_assert_null(strstr(now, "MusicBrainz"));
	}
}

/* A person changed a song between the comparison and the write: as in any run
 * of Fix tags, the album is not written. */
static void
test_edit_before_write(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *now = NULL;

	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	values_plan(fx, fx->row);
	confirm(fx, NULL);
	edit(fx, 1, "TALB", "Harbour Demos");
	run_once(fx);
	assert_q(fx, "not_written", "SELECT state FROM music_tag_album ORDER BY id DESC LIMIT 1");
	now = tags_of(fx, 1);
	g_assert_nonnull(strstr(now, "Harbour Demos"));
	assert_names(fx, 2, "O - -");
}

/*
 * Another file has the song's place since: the old values are not its.  With
 * "file", the library knows another file; with "length", the same name holds a
 * recording of another length, and with "kind" the run wrote a FLAC file.  The other songs go back when a person asks for
 * the files that can be.
 */
static void
test_replaced(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk partial = { ALL_GROUPS, TRUE, FALSE, -1, -1 };
	static const AxisMusicFixAsk whole = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	g_autofree gchar *mine = NULL;
	g_autofree gchar *still = NULL;

	put_songs(fx, 12);
	before = tags_of(fx, 1);
	written_long_ago(fx);
	mine = tags_of(fx, 2);
	if (strcmp(data, "file") == 0) {
		/* (As Replace this album's files leaves it: the song has another file of
		 * the library, and the one that the run wrote is none any more.) */
		sql(fx, "UPDATE music_tag_file SET library_file_id = NULL WHERE rel_path LIKE '%/02.mp3'");
	} else if (strcmp(data, "kind") == 0) {
		sql(fx, "UPDATE music_tag_file SET audio = 'flac', id3_version = NULL WHERE rel_path LIKE '%/02.mp3'");
	} else {
		/* (Just above the limit of two seconds; /length-near is below it.) */
		sql(fx, "UPDATE music_file SET length_ms = length_ms + 2100 WHERE file_id = (SELECT id FROM library_file WHERE rel_path"
			" LIKE '%/02.mp3')");
	}
	values_plan(fx, fx->row);
	assert_verdict(fx, 1, "changes");
	assert_verdict(fx, 2, "left another_file");
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &whole, &batch, &error));
	g_assert_cmpuint(batch.albums, ==, 0);
	confirm(fx, &partial);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 1);
	still = tags_of(fx, 2);
	g_assert_cmpstr(now, ==, before);
	g_assert_cmpstr(still, ==, mine);
}

/* The album's folder has another name since. */
static void
test_renamed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	g_autofree gchar *moved = NULL;
	gint64 source;

	(void)data;
	put_songs(fx, 12);
	before = tags_of(fx, 1);
	written_long_ago(fx);
	source = fx->row;
	moved = g_strdup_printf("%s, renamed", fx->folder);
	g_assert_cmpint(g_rename(fx->folder, moved), ==, 0);
	g_free(fx->folder);
	fx->folder = g_steal_pointer(&moved);
	scan(fx);
	values_plan(fx, source);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 1);
	g_assert_cmpstr(now, ==, before);
}

/* A program writes into the end of song 2, and what it wrote stands. */
static void
other_song_2(Fixture *fx)
{
	fx->target = 2;
	act(fx, 'R');
	fx->target = 1;
}

/*
 * An album partly undone byte for byte, since a person had changed one song.
 * The originals that went back are the files themselves, and the undo by the
 * values has only the song that stayed.
 */
static void
test_partly(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_auto(AxisMusicFixValues) values = { 0 };
	g_autoptr(GBytes) original = NULL;
	g_autoptr(GBytes) now = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *tags = NULL;
	gint64 source;
	gint64 id = 0;

	(void)data;
	put_songs(fx, 12);
	make_album(fx);
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_written(fx);
	source = fx->row;
	original = g_bytes_ref(fx->bytes[1]);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "1 1798500000 alice", &error));
	other_song_2(fx);
	g_assert_true(axis_music_fix_undo_look(fx->music, run_of(fx, source), source, TRUE, &undo, &error));
	g_assert_true(axis_music_fix_undo_confirm(fx->music, run_of(fx, source), source, TRUE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_names(fx, 1, "O - W");
	assert_names(fx, 3, "O - W");
	/* The original of song 2 is held, and the other undo is still its. */
	refused(fx, source, "undo_held");
	scan(fx);
	/* (That one goes when a later run writes the album whole, or a person
	 * deletes what is in the recycle folder.) */
	fx->target = 2;
	act(fx, 'r');
	fx->target = 1;
	sql(fx, "UPDATE import_recycle SET state = 'gone', removed_at = now(), remove_after = NULL WHERE state = 'kept' AND how ="
		" 'linked'");
	look(fx, source, &values);
	g_assert_cmpuint(values.albums, ==, 1);
	g_assert_cmpuint(values.files, ==, 1);
	values_plan(fx, source);
	assert_q(fx, "1", "SELECT count(*) FROM music_tag_file WHERE tag_album_id = (SELECT max(id) FROM music_tag_album)");
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	path = song_path(fx, 1);
	now = bytes_of(path);
	g_assert_true(g_bytes_equal(now, original));
	tags = tags_of(fx, 2);
	g_assert_nonnull(strstr(tags, "Old Album"));
	g_assert_nonnull(strstr(tags, "Quiet evening"));
}

typedef struct
{
	const gchar *name;
	const gchar *point;
	guint        skip;
	const gchar *acts;
} Crash;

static const Crash crashes[] = {
	{ "begun", "begun", 0, NULL },
	{ "written", "written", 1, NULL },
	{ "swapped", "swapped", 0, NULL },
	{ "swapped-reboot", "swapped", 1, "B" },
	{ "placed-second", "placed", 1, NULL },
	{ "at-the-end", "end", 0, NULL }
};

/* Axis ends in the middle.  No song is without a whole file, and the next job
 * finishes the undo. */
static void
test_crash(Fixture *fx, gconstpointer data)
{
	const Crash *c = data;
	gchar *before[SONGS + 1] = { NULL };
	guint i;

	put_songs(fx, 12);
	for (i = 1; i <= SONGS; i++)
		before[i] = tags_of(fx, i);
	written_long_ago(fx);
	values_plan(fx, fx->row);
	confirm(fx, NULL);
	at(fx, c->point, c->acts, NULL, c->skip, TRUE);
	run_until_crash(fx);
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *names = names_of(fx, i);

		g_assert_true(names[0] == 'O' || names[0] == 'W');
		g_assert_cmpint(names[1], ==, ' ');
	}
	run_once(fx);
	assert_album(fx, "written");
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *now = tags_of(fx, i);

		assert_names(fx, i, "W - O");
		g_assert_cmpstr(now, ==, before[i]);
		g_free(before[i]);
	}
	/* (Of each file, also of one that was written before the crash.) */
	assert_q(fx, "0", "SELECT count(*) FROM music_tag_file WHERE step = 'settled' AND audio_sum IS NULL");
}

/*
 * The undo can be undone: byte for byte while its own originals are kept, and
 * by the values after that.  Each brings back what the run wrote, and the run
 * can then be undone by the values once more.
 */
static void
test_undone(Fixture *fx, gconstpointer data)
{
	const gboolean by_values = data != NULL;
	gchar *wrote[SONGS + 1] = { NULL };
	gint64 source;
	gint64 undo_row;
	guint i;

	put_songs(fx, 12);
	written_long_ago(fx);
	source = fx->row;
	for (i = 1; i <= SONGS; i++)
		wrote[i] = tags_of(fx, i);
	values_plan(fx, source);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	undo_row = fx->row;
	refused(fx, undo_row, "undo_held");
	if (by_values) {
		originals_go(fx);
		values_plan(fx, undo_row);
		assert_field(fx, 1, "album", "changed");
		assert_field(fx, 1, "release_id", "added");
		confirm(fx, NULL);
		run_once(fx);
		assert_album(fx, "written");
	} else {
		g_auto(AxisMusicFixUndo) undo = { 0 };
		g_autoptr(GError) error = NULL;
		gint64 id = 0;

		g_assert_true(axis_music_fix_undo_look(fx->music, run_of(fx, undo_row), undo_row, FALSE, &undo, &error));
		g_assert_true(axis_music_fix_undo_confirm(fx->music, run_of(fx, undo_row), undo_row, FALSE, undo.digest, "bob", &id,
		        &error));
		g_assert_no_error(error);
		run_once(fx);
		assert_album(fx, "undone");
	}
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *now = tags_of(fx, i);

		g_assert_cmpstr(now, ==, wrote[i]);
		g_free(wrote[i]);
	}
	assert_q(fx, "axis axis axis", TAGS_ARE);
	if (by_values)
		originals_go(fx);
	values_plan(fx, source);
	assert_field(fx, 1, "album", "changed");
	assert_verdict(fx, 2, "changes");
}

/* While an original is kept, whatever for, the undo that brings the file back
 * is the album's, and there is no other. */
static void
test_held(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx);
	refused(fx, fx->row, "undo_not_written");
	run_once(fx);
	assert_written(fx);
	refused(fx, fx->row, "undo_held");
	/* One of three is enough. */
	sql(fx, "UPDATE import_recycle SET state = 'removed' WHERE id <> (SELECT min(id) FROM import_recycle)");
	refused(fx, fx->row, "undo_held");
}

/* A person skips the album. */
static void
test_skipped(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	sql(fx, "UPDATE music_album SET tags_skipped = true");
	refused(fx, fx->row, "undo_skipped");
}

/* An undo of the album is confirmed and not over, and then none of its songs is
 * there any more. */
static void
test_not_now(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixValues) values = { 0 };

	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	sql(fx, "INSERT INTO music_tag_undo (run_id, tag_album_id, albums, confirmed_by) SELECT run_id, id, 1, 'bob' FROM"
		" music_tag_album WHERE run_id IS NOT NULL;"
		"UPDATE music_tag_album SET undo_id = (SELECT max(id) FROM music_tag_undo) WHERE run_id IS NOT NULL");
	refused(fx, fx->row, "undo_running");
	sql(fx, "UPDATE music_tag_undo SET state = 'done', ended_at = now()");
	look(fx, fx->row, &values);
	g_assert_cmpuint(values.albums, ==, 1);
	sql(fx, "UPDATE music_tag_file SET music_file_id = NULL");
	refused(fx, fx->row, "undo_nothing_left");
}

/*
 * What another program had written: two values of one name, a text that cannot
 * be decoded, and a tag of ID3v2.4 with a value of more than one part.  Each
 * comes back byte for byte.
 */
static void
test_odd_values(Fixture *fx, gconstpointer data)
{
	static const guint8 broken[] = { 3, 'O', 'l', 'd', 0xff, 0xc0, 'A' };
	static const guint8 parts[] = "\3Old Album\0Old Album, again";
	g_autoptr(GByteArray) one = g_byte_array_new();
	g_autoptr(GByteArray) two = g_byte_array_new();
	gchar *before[3] = { NULL };
	guint i;

	(void)data;
	put_songs(fx, 12);
	text(one, 3, "TIT2", 0, "Lantern Song");
	text(one, 3, "TRCK", 0, "1/9");
	frame(one, 3, "TALB", broken, sizeof(broken));
	txxx(one, 3, "MusicBrainz Album Id", "99999999-0000-4000-8000-000000000001");
	txxx(one, 3, "MusicBrainz Album Id", "99999999-0000-4000-8000-000000000002");
	save_with(fx, 1, 3, one);
	text(two, 4, "TIT2", 3, "Paper Harbour");
	text(two, 4, "TRCK", 3, "2/9");
	frame(two, 4, "TALB", parts, sizeof(parts) - 1);
	text(two, 4, "TDRC", 3, "1999");
	save_with(fx, 2, 4, two);
	for (i = 1; i <= 2; i++)
		before[i] = tags_of(fx, i);
	written_long_ago(fx);
	values_plan(fx, fx->row);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	for (i = 1; i <= 2; i++) {
		g_autofree gchar *now = tags_of(fx, i);

		g_assert_cmpstr(now, ==, before[i]);
		g_free(before[i]);
	}
}

/* Another program made the tag one of another version since.  Axis does not
 * make an old frame one of that version, and leaves the file. */
static void
test_version(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) f = g_byte_array_new();

	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	text(f, 4, "TALB", 3, "Copperfen Nights");
	save_with(fx, 1, 4, f);
	scan(fx);
	values_plan(fx, fx->row);
	assert_verdict(fx, 1, "left tag_version_changed");
	assert_verdict(fx, 2, "changes");
}

/*
 * A run from before the old values were stored whole: of a value that it found
 * right already, in a field that it changed, it has the text alone.  That value
 * is in the file as long as the field is as the run wrote it, and is taken from
 * there; once the field changed ("edited"), the field is kept, and the page
 * says that the old value is not known whole.
 */
static void
test_not_stored(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	g_autofree gchar *same = NULL;

	put_songs(fx, 12);
	/* (One of the two frames of the first year is right already, and the other is
	 * missing: the field changes, and that frame does not.) */
	edit(fx, 1, "TORY", "2019");
	before = tags_of(fx, 1);
	written_long_ago(fx);
	same = axis_test_library_q(fx->t, "SELECT string_agg(c.key, ' ') FROM music_tag_change c JOIN music_tag_file f ON f.id ="
		" c.tag_file_id WHERE f.rel_path LIKE '%%/01.mp3' AND c.field = 'original_date' AND c.action = 'same' AND c.before_bytes"
		" IS NOT NULL");
	g_assert_cmpstr(same, ==, "TORY");
	sql(fx, "UPDATE music_tag_change SET before_bytes = NULL WHERE action = 'same'");
	if (data != NULL) {
		edit(fx, 1, "TORY", "1999");
		scan(fx);
	}
	values_plan(fx, fx->row);
	if (data != NULL) {
		assert_q(fx, "true", "SELECT bool_and(c.action = 'kept' AND c.why = 'not_stored')::text FROM music_tag_change c JOIN"
			" music_tag_file f ON f.id = c.tag_file_id WHERE f.tag_album_id = (SELECT max(id) FROM music_tag_album) AND"
			" f.rel_path LIKE '%/01.mp3' AND c.field = 'original_date'");
		/* (Nor can a person choose what is not known.) */
		return;
	}
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 1);
	g_assert_cmpstr(now, ==, before);
}

/* A run's undo is that of its albums, in one plan. */
static void
test_run(Fixture *fx, gconstpointer data)
{
	g_auto(AxisMusicFixValues) values = { 0 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_auto(AxisMusicFixGoOn) first = { 0 };
	g_auto(AxisMusicFixGoOn) then = { 0 };
	g_autoptr(GError) error = NULL;
	static const AxisMusicFixAsk all = { ALL_GROUPS, FALSE, FALSE, -1, -1 };
	AxisMusicFixAsked asked;
	gint64 source;
	gint64 run = 0;
	guint i;

	(void)data;
	two_albums(fx);
	run_once(fx);
	assert_q(fx, "done written written", STATES);
	source = fx->row;
	g_assert_true(axis_music_fix_values_look(fx->music, run_of(fx, source), 0, &values, &error));
	g_assert_cmpuint(values.held, ==, 2);
	axis_music_fix_values_clear(&values);
	g_assert_true(axis_music_fix_go_on_look(fx->music, run_of(fx, source), &first, &error));
	g_assert_no_error(error);
	g_assert_false(first.undone);
	originals_go(fx);
	g_assert_true(axis_music_fix_values_look(fx->music, run_of(fx, source), 0, &values, &error));
	g_assert_cmpuint(values.albums, ==, 2);
	g_assert_cmpuint(values.files, ==, 6);
	g_assert_true(axis_music_fix_values_ask(fx->music, run_of(fx, source), 0, "bob", &fx->plan, &asked, &error));
	g_assert_no_error(error);
	assert_q(fx, "run", "SELECT scope FROM music_tag_plan ORDER BY id DESC LIMIT 1");
	lengths(fx);
	for (i = 0; i < 2; i++) {
		g_assert_true(axis_music_fix_compare(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE state ="
		        " 'to_compare' ORDER BY id LIMIT 1"), NULL, &error));
		g_assert_no_error(error);
	}
	/* (Asked again while it is there, nothing is lost.) */
	g_assert_true(axis_music_fix_batch(fx->music, fx->plan, &all, &batch, &error));
	g_assert_cmpuint(batch.albums, ==, 2);
	g_assert_cmpuint(batch.files, ==, 6);
	g_assert_true(axis_music_fix_run_confirm(fx->music, fx->plan, &all, batch.digest, "bob", &run, &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_q(fx, "2", "SELECT count(*) FROM music_tag_album WHERE undoes IS NOT NULL AND state = 'written'");
	for (i = 1; i <= SONGS; i++) {
		g_autofree gchar *now = tags_of(fx, i);
		g_autofree gchar *path = g_strdup_printf("%s/music/" SECOND_FOLDER "/0%u.mp3", fx->disk, i);
		g_autoptr(GBytes) bytes = bytes_of(path);
		g_autofree gchar *second = tags_in(bytes);

		g_assert_nonnull(strstr(now, "Old Album"));
		g_assert_nonnull(strstr(second, "Old Album"));
	}
	/* The run was undone as a whole, and does not go on. */
	g_assert_true(axis_music_fix_go_on_look(fx->music, run_of(fx, source), &then, &error));
	g_assert_no_error(error);
	g_assert_true(then.undone);
	g_assert_cmpstr(then.blocked, ==, AXIS_MUSIC_FIX_UNDONE);
	/* And no such run is no crash. */
	axis_music_fix_values_clear(&values);
	g_assert_false(axis_music_fix_values_look(fx->music, 987654, 0, &values, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
}

/* What a person keeps from Axis's values is no reason to keep them. */
static void
test_kept_group(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *now = NULL;
	gboolean changed = FALSE;

	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	g_assert_true(axis_music_fix_keep(fx->music, axis_test_library_n(fx->t, "SELECT id FROM music_album"),
	        AXIS_MUSIC_FIX_GROUP_ALBUM, TRUE, "bob", &changed, &error));
	g_assert_no_error(error);
	values_plan(fx, fx->row);
	assert_field(fx, 1, "album", "changed");
	/* Its row does not say that a group is kept, which it is not. */
	assert_q(fx, "{}", "SELECT keep::text FROM music_tag_album WHERE id = (SELECT max(id) FROM music_tag_album)");
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 1);
	g_assert_nonnull(strstr(now, "Old Album"));
}

/* A field without a tick in the run was never written, and is not touched. */
static void
test_ticks(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk numbers = { 1u << AXIS_MUSIC_FIX_GROUP_TRACK, FALSE, FALSE, -1, -1 };
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;

	(void)data;
	put_songs(fx, 12);
	before = tags_of(fx, 1);
	make_album(fx);
	plan(fx);
	confirm(fx, &numbers);
	run_once(fx);
	assert_written(fx);
	originals_go(fx);
	values_plan(fx, fx->row);
	assert_field(fx, 1, "album", NULL);
	assert_field(fx, 1, "track", "changed");
	confirm(fx, NULL);
	run_once(fx);
	now = tags_of(fx, 1);
	g_assert_cmpstr(now, ==, before);
}

/* ── Which runs, and which files ─────────────────────────────────── */

static const AxisMusicFixAsk only_track = { 1u << AXIS_MUSIC_FIX_GROUP_TRACK, FALSE, FALSE, -1, -1 };
static const AxisMusicFixAsk only_album = { 1u << AXIS_MUSIC_FIX_GROUP_ALBUM, FALSE, FALSE, -1, -1 };

/* The plan of the page, confirmed and written; its originals go in their
 * time. */
static void
write_and_wait(
	Fixture               *fx,
	const AxisMusicFixAsk *ask
){
	confirm(fx, ask);
	run_once(fx);
	assert_album(fx, "written");
	originals_go(fx);
}

/* The undo by the values of @source can be asked for. */
static void
offered(
	Fixture *fx,
	gint64   source
){
	g_auto(AxisMusicFixValues) values = { 0 };

	look(fx, source, &values);
	if (values.left->len > 0)
		g_test_message("not offered: %s", ((const AxisMusicFixUndoLeft *)g_ptr_array_index(values.left, 0))->code);
	g_assert_cmpuint(values.albums, ==, 1);
}

/* The undo fx->row is itself undone byte for byte. */
static void
undo_bytes(Fixture *fx)
{
	const gint64 row = fx->row;
	const gint64 run = run_of(fx, row);
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_music_fix_undo_look(fx->music, run, row, FALSE, &undo, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_undo_confirm(fx->music, run, row, FALSE, undo.digest, "bob", &id, &error));
	g_assert_no_error(error);
	run_once(fx);
	assert_album(fx, "undone");
}

/*
 * Two runs, both without originals.  The later one is undone by the values, as
 * the page asks for, and then the earlier one has its undo.  When the undo of
 * the later one is itself undone, byte for byte ("bytes") or by the values
 * ("values"), the later run's values are in the files again, and it comes first
 * again.
 */
static void
test_earlier_run(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	gint64 first;
	gint64 second;

	put_songs(fx, 12);
	before = tags_of(fx, 1);
	make_album(fx);
	plan(fx);
	write_and_wait(fx, &only_track);
	first = fx->row;
	offered(fx, first);
	lengths(fx);
	plan(fx);
	write_and_wait(fx, &only_album);
	second = fx->row;
	refused(fx, first, "undo_later_run");
	values_plan(fx, second);
	if (data == NULL) {
		write_and_wait(fx, NULL);
	} else {
		if (strcmp(data, "bytes") == 0) {
			confirm(fx, NULL);
			run_once(fx);
			assert_album(fx, "written");
			offered(fx, first);
			undo_bytes(fx);
		} else {
			write_and_wait(fx, NULL);
			offered(fx, first);
			values_plan(fx, fx->row);
			write_and_wait(fx, NULL);
		}
		refused(fx, first, "undo_later_run");
		offered(fx, second);
		values_plan(fx, second);
		assert_field(fx, 1, "album", "changed");
		write_and_wait(fx, NULL);
	}
	offered(fx, first);
	values_plan(fx, first);
	assert_field(fx, 1, "track", "changed");
	write_and_wait(fx, NULL);
	now = tags_of(fx, 1);
	g_assert_cmpstr(now, ==, before);
}

/* Fix tags writes the album once more after the undo of a run: that is a later
 * run, whose undo comes first. */
static void
test_later_run(Fixture *fx, gconstpointer data)
{
	gint64 source;
	gint64 undo_row;

	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	source = fx->row;
	values_plan(fx, source);
	write_and_wait(fx, NULL);
	undo_row = fx->row;
	offered(fx, source);
	lengths(fx);
	plan(fx);
	write_and_wait(fx, NULL);
	refused(fx, source, "undo_later_run");
	refused(fx, undo_row, "undo_later_run");
	offered(fx, fx->row);
}

/* An undo of one field, and later that of the others.  Until then, not all of
 * the tags are the song's own again. */
static void
test_rest(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	gint64 source;

	(void)data;
	put_songs(fx, 12);
	before = tags_of(fx, 1);
	written_long_ago(fx);
	source = fx->row;
	values_plan(fx, source);
	write_and_wait(fx, &only_track);
	assert_q(fx, "axis axis axis", TAGS_ARE);
	offered(fx, source);
	values_plan(fx, source);
	assert_field(fx, 1, "track", "same");
	assert_field(fx, 1, "album", "changed");
	write_and_wait(fx, NULL);
	now = tags_of(fx, 1);
	g_assert_cmpstr(now, ==, before);
	assert_q(fx, "pending pending pending", TAGS_ARE);
}

/* A value that the first undo kept, since a person had changed it, goes back
 * when the person wants its old one after all. */
static void
test_rest_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	gint64 source;

	(void)data;
	put_songs(fx, 12);
	before = tags_of(fx, 1);
	written_long_ago(fx);
	source = fx->row;
	edit(fx, 1, "TALB", "Harbour Demos");
	scan(fx);
	values_plan(fx, source);
	write_and_wait(fx, NULL);
	assert_q(fx, "axis pending pending", TAGS_ARE);
	values_plan(fx, source);
	assert_field(fx, 1, "album", "kept changed_since");
	assert_verdict(fx, 1, "matches");
	g_assert_true(choose(fx, 1, "album", TRUE));
	values_plan(fx, source);
	write_and_wait(fx, NULL);
	now = tags_of(fx, 1);
	g_assert_cmpstr(now, ==, before);
	assert_q(fx, "pending pending pending", TAGS_ARE);
}

/* A file that the first undo left out has its own once it can be written. */
static void
test_rest_file(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk partial = { ALL_GROUPS, TRUE, FALSE, -1, -1 };
	g_autofree gchar *path = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	gint64 source;

	(void)data;
	put_songs(fx, 12);
	path = song_path(fx, 2);
	before = tags_of(fx, 2);
	written_long_ago(fx);
	source = fx->row;
	g_assert_cmpint(g_chmod(path, 0444), ==, 0);
	values_plan(fx, source);
	assert_verdict(fx, 2, "left read_only");
	write_and_wait(fx, &partial);
	g_assert_cmpint(g_chmod(path, 0644), ==, 0);
	values_plan(fx, source);
	assert_verdict(fx, 1, "matches");
	assert_verdict(fx, 2, "changes");
	write_and_wait(fx, NULL);
	now = tags_of(fx, 2);
	g_assert_cmpstr(now, ==, before);
}

/* A person writes the number in another style after the run. */
static void
test_style(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	edit(fx, 1, "TRCK", "01/3");
	scan(fx);
	values_plan(fx, fx->row);
	assert_field(fx, 1, "track", "kept changed_since");
}

/* A song without any tag before the run: what is left can still be read. */
static void
test_no_tag(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) b = g_byte_array_new();
	g_autofree gchar *path = song_path(fx, 1);
	g_autofree gchar *now = NULL;
	g_autoptr(GBytes) bytes = NULL;

	(void)data;
	put_songs(fx, 12);
	mpeg_frames(b, 12, 5);
	g_assert_true(g_file_set_contents(path, (const gchar *)b->data, (gssize)b->len, NULL));
	g_assert_cmpint(g_chmod(path, 0644), ==, 0);
	make_album(fx);
	/* (Nothing says that it is its track: the fields of the album alone.) */
	sql(fx, "UPDATE music_album SET tags_keep = '{title,artist,track,disc,release}'");
	plan(fx);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	originals_go(fx);
	values_plan(fx, fx->row);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 1);
	g_test_message("left in the tag: '%s'", now);
	g_assert_cmpstr(now, ==, "");
	bytes = bytes_of(path);
	{
		g_autoptr(GBytes) old = g_bytes_new(b->data, b->len);

		assert_audio(old, bytes);
	}
	lengths(fx);
	plan(fx);
	assert_verdict(fx, 1, "changes");
}

/*
 * Another recording of the same length under the same name, tagged by its
 * maker as the run had: the old values are of the file before it.  A run from
 * before the sum of the audio was stored ("before") cannot tell.
 */
static void
test_other_recording(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = song_path(fx, 1);
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GByteArray) b = g_byte_array_new();
	const guint8 *p;

	put_songs(fx, 12);
	written_long_ago(fx);
	bytes = bytes_of(path);
	p = g_bytes_get_data(bytes, NULL);
	g_byte_array_append(b, p, 10 + get_safe(p + 6));
	mpeg_frames(b, 20, 4242);
	g_assert_true(g_file_set_contents(path, (const gchar *)b->data, (gssize)b->len, NULL));
	g_assert_cmpint(g_chmod(path, 0644), ==, 0);
	scan(fx);
	if (data != NULL)
		sql(fx, "UPDATE music_tag_file SET audio_sum = NULL");
	values_plan(fx, fx->row);
	assert_verdict(fx, 1, data != NULL ? "changes" : "left another_file");
	assert_verdict(fx, 2, "changes");
}

/* Another program adds an APEv2 and an ID3v1 tag behind the audio, and later
 * takes the first out again: the song is the same recording. */
static void
test_old_tags_added(Fixture *fx, gconstpointer data)
{
	static const guint8 item[] = "\4\0\0\0\0\0\0\0Mood\0Calm";
	g_autofree gchar *path = song_path(fx, 1);
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	guint i;

	(void)data;
	put_songs(fx, 12);
	before = tags_of(fx, 1);
	written_long_ago(fx);
	for (i = 0; i < 2; i++) {
		g_autoptr(GBytes) bytes = bytes_of(path);
		g_autoptr(GByteArray) b = g_byte_array_new();
		guint8 v1[128] = "TAGLantern Song";
		guint8 mark[32] = "APETAGEX";
		gsize length = 0;
		const guint8 *p = g_bytes_get_data(bytes, &length);

		/* (Its items and the mark at its end count; the one before them has the
		 * bit that says so.) */
		mark[8] = 0xd0;
		mark[9] = 0x07;
		mark[12] = sizeof(item) - 1 + sizeof(mark);
		mark[16] = 1;
		mark[23] = 0xa0;
		if (i == 1)
			length -= sizeof(v1) + 2 * sizeof(mark) + sizeof(item) - 1;
		g_byte_array_append(b, p, (guint)length);
		if (i == 0) {
			g_byte_array_append(b, mark, sizeof(mark));
			g_byte_array_append(b, item, sizeof(item) - 1);
			mark[23] = 0x80;
			g_byte_array_append(b, mark, sizeof(mark));
		}
		g_byte_array_append(b, v1, sizeof(v1));
		g_assert_true(g_file_set_contents(path, (const gchar *)b->data, (gssize)b->len, NULL));
		g_assert_cmpint(g_chmod(path, 0644), ==, 0);
		scan(fx);
		values_plan(fx, i == 0 ? fx->row : axis_test_library_n(fx->t, "SELECT min(id) FROM music_tag_album"));
		assert_verdict(fx, 1, "changes");
	}
	write_and_wait(fx, NULL);
	now = tags_of(fx, 1);
	g_assert_cmpstr(now, ==, before);
}

/* A length just below the limit of two seconds is still the file's. */
static void
test_length_near(Fixture *fx, gconstpointer data)
{
	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	sql(fx, "UPDATE music_file SET length_ms = length_ms + 1900 WHERE file_id = (SELECT id FROM library_file WHERE rel_path"
		" LIKE '%/02.mp3')");
	values_plan(fx, fx->row);
	assert_verdict(fx, 2, "changes");
}

/* A person moved a song to another album since: the undo of this one says so,
 * and leaves it. */
static void
test_moved(Fixture *fx, gconstpointer data)
{
	static const AxisMusicFixAsk partial = { ALL_GROUPS, TRUE, FALSE, -1, -1 };
	g_auto(AxisMusicFixValues) values = { 0 };
	g_autofree gchar *before = NULL;
	g_autofree gchar *mine = NULL;
	g_autofree gchar *now = NULL;
	g_autofree gchar *still = NULL;

	(void)data;
	put_songs(fx, 12);
	before = tags_of(fx, 1);
	written_long_ago(fx);
	mine = tags_of(fx, 2);
	sql(fx, "INSERT INTO meta_title (kind, provider, provider_id, title, year) VALUES ('album', 'musicbrainz',"
		" '22222222-0000-4000-8000-000000000002', 'Tidewater Hours', 2020);"
		"INSERT INTO meta_music_group (title_id, primary_type, releases_fetched_at, releases_whole) SELECT max(id), 'album',"
		" now(), true FROM meta_title;"
		"INSERT INTO music_album (title_id, profile_id) SELECT (SELECT max(id) FROM meta_title), (SELECT min(id) FROM"
		" music_profile);"
		"UPDATE music_file SET album_id = (SELECT max(id) FROM music_album) WHERE file_id = (SELECT id FROM library_file WHERE"
		" rel_path LIKE '%/02.mp3')");
	look(fx, fx->row, &values);
	g_assert_cmpuint(values.files, ==, 3);
	values_plan(fx, fx->row);
	assert_q(fx, "3", "SELECT count(*) FROM music_tag_file WHERE tag_album_id = (SELECT max(id) FROM music_tag_album)");
	assert_verdict(fx, 1, "changes");
	assert_verdict(fx, 2, "left another_album");
	confirm(fx, &partial);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 1);
	still = tags_of(fx, 2);
	g_assert_cmpstr(now, ==, before);
	g_assert_cmpstr(still, ==, mine);
}

/* A person gave a field more than an undo of the undo could keep: it stays, and
 * the others go back. */
static void
test_too_large(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *large = g_strnfill(17 * 1024, 'a');
	g_autofree gchar *now = NULL;

	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	edit(fx, 1, "TALB", large);
	scan(fx);
	values_plan(fx, fx->row);
	assert_field(fx, 1, "album", "kept now_too_large");
	assert_field(fx, 1, "track", "changed");
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 1);
	g_assert_nonnull(strstr(now, large));
	g_assert_nonnull(strstr(now, "1/9"));
}

/* The other way round of /another-version: a tag of ID3v2.4 that another
 * program made one of ID3v2.3. */
static void
test_version_down(Fixture *fx, gconstpointer data)
{
	g_autoptr(GByteArray) four = g_byte_array_new();
	g_autoptr(GByteArray) three = g_byte_array_new();

	(void)data;
	put_songs(fx, 12);
	text(four, 4, "TIT2", 3, "Lantern Song");
	text(four, 4, "TRCK", 3, "1/9");
	text(four, 4, "TALB", 3, "Old Album");
	save_with(fx, 1, 4, four);
	written_long_ago(fx);
	text(three, 3, "TALB", 0, "Copperfen Nights");
	save_with(fx, 1, 3, three);
	scan(fx);
	values_plan(fx, fx->row);
	assert_verdict(fx, 1, "left tag_version_changed");
	assert_verdict(fx, 2, "changes");
}

/* A total that the run wrote in another style, of a run that did not store its
 * bytes ("before"), or did. */
static void
test_total(Fixture *fx, gconstpointer data)
{
	static const gchar *const entries[] = { "TITLE=Quiet Engine", "ARTIST=Bo Sample", "ALBUM=Old Album",
		"TRACKNUMBER=3", "TRACKTOTAL=03", NULL };
	g_autoptr(GPtrArray) blocks = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
	g_autoptr(GByteArray) b = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *now = NULL;
	g_autofree gchar *said = NULL;

	fx->flac = TRUE;
	put_songs(fx, 12);
	path = song_path(fx, 3);
	g_ptr_array_add(blocks, comments_of("Example encoder 1.0", entries));
	b = flac_of(blocks);
	g_assert_true(g_file_set_contents(path, (const gchar *)b->data, (gssize)b->len, NULL));
	g_assert_cmpint(g_chmod(path, 0644), ==, 0);
	before = tags_of(fx, 3);
	written_long_ago(fx);
	if (data != NULL)
		sql(fx, "UPDATE music_tag_change SET before_bytes = NULL WHERE action = 'same'");
	values_plan(fx, fx->row);
	said = axis_test_library_q(fx->t, "SELECT string_agg(concat_ws(' ', c.key, c.action, c.why, c.before, c.after), ', ' ORDER BY"
		" c.id) FROM music_tag_change c JOIN music_tag_file f ON f.id = c.tag_file_id WHERE f.rel_path LIKE '%%.flac' AND"
		" c.field = 'track_total'");
	g_test_message("both plans: %s", said);
	if (data != NULL) {
		/* (The text of the run says "03", and the file has "3" now: neither is
		 * taken for the other.) */
		assert_field(fx, 3, "track_total", "kept not_stored, kept not_stored");
		confirm(fx, NULL);
		run_once(fx);
		assert_album(fx, "written");
		now = tags_of(fx, 3);
		g_assert_nonnull(strstr(now, "TRACKTOTAL=3"));
		return;
	}
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	now = tags_of(fx, 3);
	g_assert_cmpstr(now, ==, before);
}

/* A person chooses the old value between the yes and the write: what was not
 * in the plan that they confirmed is not written. */
static void
test_choice_after_yes(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *now = NULL;

	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	edit(fx, 1, "TALB", "Harbour Demos");
	scan(fx);
	values_plan(fx, fx->row);
	confirm(fx, NULL);
	g_assert_true(choose(fx, 1, "album", TRUE));
	run_once(fx);
	assert_q(fx, "not_written", "SELECT state FROM music_tag_album ORDER BY id DESC LIMIT 1");
	now = tags_of(fx, 1);
	g_assert_nonnull(strstr(now, "Harbour Demos"));
}

/* A later run writes the album between the press and the comparison: the undo
 * of the earlier one is not made. */
static void
test_later_meanwhile(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMusicFixAsked asked;
	gint64 source;
	gint64 undo_plan = 0;
	gint64 undo_row;

	(void)data;
	put_songs(fx, 12);
	written_long_ago(fx);
	source = fx->row;
	edit(fx, 1, "TALB", "Harbour Demos");
	scan(fx);
	lengths(fx);
	plan(fx);
	g_assert_true(axis_music_fix_values_ask(fx->music, run_of(fx, source), source, "bob", &undo_plan, &asked, &error));
	g_assert_no_error(error);
	undo_row = axis_test_library_n(fx->t, "SELECT id FROM music_tag_album WHERE plan_id = %" G_GINT64_FORMAT, undo_plan);
	confirm(fx, NULL);
	run_once(fx);
	assert_album(fx, "written");
	g_assert_true(axis_music_fix_compare(fx->music, undo_row, NULL, &error));
	g_assert_no_error(error);
	assert_q(fx, "left undo_later_run", "SELECT concat_ws(' ', state, reason) FROM music_tag_album ORDER BY id DESC LIMIT 1");
}

int
main(int argc, char **argv)
{
	guint i;

	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/written", Fixture, NULL, test_values);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/later-edit", Fixture, NULL, test_later_edit);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/later-edit-chosen", Fixture, "chosen", test_later_edit);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/later-edit-again", Fixture, "again", test_later_edit);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/edit-before-write", Fixture, NULL, test_edit_before_write);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/replaced", Fixture, "file", test_replaced);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/another-length", Fixture, "length", test_replaced);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/another-kind", Fixture, "kind", test_replaced);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/renamed", Fixture, NULL, test_renamed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/partly-undone", Fixture, NULL, test_partly);
	for (i = 0; i < G_N_ELEMENTS(crashes); i++)
		add_case("/music/fix/undo-values/crash-", crashes[i].name, &crashes[i], test_crash);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/undone", Fixture, NULL, test_undone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/undone-by-values", Fixture, "values", test_undone);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/held", Fixture, NULL, test_held);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/skipped", Fixture, NULL, test_skipped);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/not-now", Fixture, NULL, test_not_now);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/odd-values", Fixture, NULL, test_odd_values);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/another-version", Fixture, NULL, test_version);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/not-stored", Fixture, NULL, test_not_stored);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/not-stored-edited", Fixture, "edited", test_not_stored);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/run", Fixture, NULL, test_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/kept-field", Fixture, NULL, test_kept_group);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/only-what-was-ticked", Fixture, NULL, test_ticks);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/earlier-run", Fixture, NULL, test_earlier_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/earlier-run-undone", Fixture, "bytes", test_earlier_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/earlier-run-undone-by-values", Fixture, "values", test_earlier_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/later-run", Fixture, NULL, test_later_run);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/rest", Fixture, NULL, test_rest);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/rest-kept", Fixture, NULL, test_rest_kept);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/rest-file", Fixture, NULL, test_rest_file);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/style", Fixture, NULL, test_style);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/no-tag", Fixture, NULL, test_no_tag);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/other-recording", Fixture, NULL, test_other_recording);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/other-recording-not-stored", Fixture, "before", test_other_recording);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/old-tags-added", Fixture, NULL, test_old_tags_added);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/length-near", Fixture, NULL, test_length_near);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/moved-song", Fixture, NULL, test_moved);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/now-too-large", Fixture, NULL, test_too_large);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/another-version-down", Fixture, NULL, test_version_down);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/total-stored", Fixture, NULL, test_total);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/total-not-stored", Fixture, "before", test_total);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/choice-after-yes", Fixture, NULL, test_choice_after_yes);
	AXIS_TEST_ADD_DB_CASE("/music/fix/undo-values/later-meanwhile", Fixture, NULL, test_later_meanwhile);
	return g_test_run();
}
