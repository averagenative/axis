/*
 * test-music-import-folder.c - the import folder of Music and the
 * duplicates of music, with a real database, the real ffprobe and files
 * ffmpeg makes (add-music-module, stage 4's second part: tasks 6.6, 6.7 and
 * 6.9)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (music): An album put into the import folder is filed; An
 * album complete already; Unsure waits for an answer; Asks before a
 * person's folder; Clean up after filing; and one for each hostile case of
 * the import folder (not music, several albums, a song on its own, folders
 * too deep, an archive, a file still being written, a symbolic link, a name
 * with a control character).  Duplicates: Two copies (Delete this copy);
 * Keep both.
 *
 * The album is "Copperfen Nights" by Bo Sample from the stand-in
 * MusicBrainz (tests/axis-test-musicbrainz.h), its standard edition of 12
 * tracks.  Its files are silence made at test time by
 * tests/tools/make-music-album.sh; the tests that read audio skip without
 * ffmpeg and ffprobe.  Every name and value is made up.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-library.h"
#include "axis-test-musicbrainz.h"
#include "axis-test-tags.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "import/axis-import-watch.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta.h"
#include "modules/music/axis-music.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"

#define WAIT 5000
#define RECORDING "e1000000-0000-4000-8000-"
#define DROP "Bo Sample - Copperfen Nights (2019)"
#define ALBUM_DIR "Bo Sample/Copperfen Nights (2019)"

typedef struct
{
	AxisTestLibrary      *t;
	gchar                *disk;
	gchar                *music_dir;
	gchar                *inbox_dir;
	gint64                volume_id;
	gint64                root_id;
	gint64                inbox_id;
	AxisDataDir          *data;
	AxisSettings         *settings;
	AxisMeta             *meta;
	AxisTestMusicBrainz  *mb;
	AxisMusic            *music;
	AxisModuleRegistry   *registry;
	AxisIndexers         *indexers;
	AxisDownloads        *downloads;
	AxisProbe            *probe;
	AxisImport           *import;
	gchar                *ffprobe[2];
	gchar                *ffmpeg;
} Fixture;

static AxisModuleInfo meta_stand_in;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisMetaTuning tuning;
	AxisProbeTuning probe_tuning;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(12);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	fx->music_dir = g_build_filename(fx->disk, "music", NULL);
	fx->inbox_dir = g_build_filename(fx->disk, "inbox", NULL);
	g_assert_cmpint(g_mkdir_with_parents(fx->inbox_dir, 0755), ==, 0);
	g_assert_true(axis_storage_add_root_mode(fx->t->storage, fx->volume_id, "inbox", AXIS_MEDIA_MUSIC, "Music inbox",
		AXIS_ROOT_MODE_IMPORT, &fx->inbox_id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->mb = axis_test_musicbrainz_new();
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->mb->info, &error));
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	fx->music = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->ffprobe[0] = g_find_program_in_path("ffprobe");
	fx->ffmpeg = g_find_program_in_path("ffmpeg");
	if (fx->ffprobe[0] != NULL) {
		memset(&probe_tuning, 0, sizeof(probe_tuning));
		probe_tuning.tool_command = (const gchar *const *)fx->ffprobe;
		axis_probe_set_tuning(fx->probe, &probe_tuning);
	}
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
	axis_music_set_import(fx->music, fx->import);
	axis_music_set_probe(fx->music, fx->probe);
	/* (Two looks settle a name: no two minutes between them.) */
	axis_music_set_import_settle_ms(fx->music, 0);

	fx->registry = axis_module_registry_new();
	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(fx->registry);
	g_assert_true(axis_module_registry_register(fx->registry, axis_music_get_module(), fx->music, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_META_MODULE_ID, axis_meta_get_setting_table(fx->meta),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_INDEXER_MODULE_ID, axis_indexers_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_DOWNLOAD_MODULE_ID, axis_downloads_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MUSIC_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_music_stop(fx->music);
	axis_module_registry_stop_all(fx->registry);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_music_unref(fx->music);
	axis_import_unref(fx->import);
	axis_probe_unref(fx->probe);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_meta_unref(fx->meta);
	axis_test_musicbrainz_free(fx->mb);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->ffprobe[0]);
	g_free(fx->ffmpeg);
	g_free(fx->music_dir);
	g_free(fx->inbox_dir);
	g_free(fx->disk);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	return axis_test_db_query(fx->t->db, sql);
}

static gint64
n(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gint64
n(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *text = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	text = axis_test_db_query(fx->t->db, sql);
	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

static gboolean
tools(Fixture *fx)
{
	if (fx->ffprobe[0] != NULL && fx->ffmpeg != NULL)
		return TRUE;
	g_test_skip("ffmpeg and ffprobe are needed to make and read audio files");
	return FALSE;
}

static void
assert_contains(
	const gchar *text,
	const gchar *part
){
	if (text == NULL || strstr(text, part) == NULL)
		g_error("\"%s\" does not hold \"%s\"", text != NULL ? text : "(null)", part);
}

static const struct
{
	gint         seconds;
	const gchar *title;
} tracks[] = {
	{ 181, "Copperfen Nights" }, { 182, "Lantern Weather" }, { 183, "The Saltmere Road" },
	{ 184, "A Quiet Orchard" }, { 185, "Harbour Clerk" }, { 186, "Tidewater" }, { 187, "Low Fen Light" },
	{ 188, "Example Bay" }, { 189, "Paper Boats" }, { 190, "The Ledger" }, { 191, "Marrowfield" },
	{ 192, "Last Ferry" }
};

/* The tags MusicBrainz's tagger writes, and a person's own tagger's. */
static const gchar *const tagged[] = {
	"-a", "Bo Sample", "-A", "Copperfen Nights", "-g", AXIS_TEST_MB_B1, "-r", RECORDING, "-y", "2019", NULL
};
static const gchar *const plain[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-y", "2019", NULL };

/* Tracks @from to @to made in @dir (absolute). */
static void
make_tracks(
	const gchar        *dir,
	const gchar *const *options,
	guint               from,
	guint               to
){
	g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *err = NULL;
	gint status = 0;
	guint i;

	g_ptr_array_add(argv, g_strdup("sh"));
	g_ptr_array_add(argv, g_strdup("tests/tools/make-music-album.sh"));
	for (i = 0; options != NULL && options[i] != NULL; i++)
		g_ptr_array_add(argv, g_strdup(options[i]));
	g_ptr_array_add(argv, g_strdup(dir));
	for (i = from; i <= to; i++)
		g_ptr_array_add(argv, g_strdup_printf("%u:%d:%s", i, tracks[i - 1].seconds, tracks[i - 1].title));
	g_ptr_array_add(argv, NULL);
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err,
		&status, &error));
	g_assert_no_error(error);
	if (!g_spawn_check_wait_status(status, NULL))
		g_error("make-music-album.sh failed: %s", err);
}

/* One track made in @dir, as @spec says ("NUMBER:SECONDS:TITLE"). */
static void
make_spec(
	const gchar        *dir,
	const gchar *const *options,
	const gchar        *spec
){
	g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *err = NULL;
	gint status = 0;
	guint i;

	g_ptr_array_add(argv, g_strdup("sh"));
	g_ptr_array_add(argv, g_strdup("tests/tools/make-music-album.sh"));
	for (i = 0; options != NULL && options[i] != NULL; i++)
		g_ptr_array_add(argv, g_strdup(options[i]));
	g_ptr_array_add(argv, g_strdup(dir));
	g_ptr_array_add(argv, g_strdup(spec));
	g_ptr_array_add(argv, NULL);
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err,
		&status, &error));
	g_assert_no_error(error);
	if (!g_spawn_check_wait_status(status, NULL))
		g_error("make-music-album.sh failed: %s", err);
}

static gchar *
in_inbox(
	Fixture     *fx,
	const gchar *rel
){
	return g_build_filename(fx->inbox_dir, rel, NULL);
}

/* A file at @rel below the import folder, with @text in it (its folders
 * made). */
static void
put(
	Fixture     *fx,
	const gchar *rel,
	const gchar *text
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = in_inbox(fx, rel);
	g_autofree gchar *dir = g_path_get_dirname(path);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, text, -1, &error));
	g_assert_no_error(error);
}

static gboolean
exists(const gchar *path)
{
	return g_file_test(path, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK);
}

/* Copperfen Nights stored from the stand-in, its releases too; added with
 * the Music folder when @add: the album's id (0 when not added). */
static gint64
copperfen(
	Fixture  *fx,
	gboolean  add
){
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;
	AxisMusicAdd spec;
	gint64 title;
	gint64 album = 0;

	g_assert_true(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "Copperfen Nights", 0,
		WAIT, &answer, &error));
	g_assert_no_error(error);
	axis_meta_search_answer_clear(&answer);
	title = n(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");
	g_assert_cmpint(title, >, 0);
	if (!add)
		return 0;
	memset(&spec, 0, sizeof(spec));
	spec.title_id = title;
	spec.root_id = fx->root_id;
	spec.profile_id = n(fx, "SELECT id FROM music_profile WHERE name = 'Lossless'");
	g_assert_true(axis_music_add(fx->music, &spec, "root", &album, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fetch_releases(fx->music, title, NULL, &error));
	g_assert_no_error(error);
	return album;
}

/* The import folder's choices. */
static void
choose(
	Fixture  *fx,
	gboolean  dest,
	gboolean  add_albums,
	gboolean  cleanup
){
	g_autoptr(GError) error = NULL;
	AxisMusicImportFolderChoices choices;

	memset(&choices, 0, sizeof(choices));
	choices.dest_root_id = dest ? fx->root_id : 0;
	choices.add_albums = add_albums;
	choices.cleanup = cleanup;
	g_assert_true(axis_music_import_folder_save(fx->music, fx->inbox_id, &choices, "root", &error));
	g_assert_no_error(error);
}

/* One run of the job. */
static AxisMusicImportFolderReport
look(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisMusicImportFolderReport report;

	if (!axis_music_import_folder_run(fx->music, NULL, &report, &error))
		g_error("the run failed: %s", error != NULL ? error->message : "(no error)");
	g_test_message("import folder: %u folders, %u opened, %u filed, %u wait, %u cleaned", report.folders, report.opened,
		report.filed, report.waiting, report.cleaned);
	return report;
}

/* Two runs: the second sees each name as the first did. */
static void
settle(Fixture *fx)
{
	(void)look(fx);
	(void)look(fx);
}

/* What the row of @name says ("state code"). */
static gchar *
drop_of(
	Fixture     *fx,
	const gchar *name
){
	return q(fx, "SELECT state || ' ' || coalesce(code, '-') FROM music_drop WHERE name = '%s'", name);
}

static void
assert_drop(
	Fixture     *fx,
	const gchar *name,
	const gchar *want
){
	g_autofree gchar *got = drop_of(fx, name);

	if (g_strcmp0(got, want) != 0) {
		g_autofree gchar *reason = q(fx, "SELECT coalesce(reason, '-') FROM music_drop WHERE name = '%s'", name);

		g_error("%s is \"%s\", not \"%s\" (%s)", name, got != NULL ? got : "(none)", want,
			reason != NULL ? reason : "-");
	}
}

static gchar *
reason_of(
	Fixture     *fx,
	const gchar *name
){
	return q(fx, "SELECT reason FROM music_drop WHERE name = '%s'", name);
}

static gint64
drop_id(
	Fixture     *fx,
	const gchar *name
){
	return n(fx, "SELECT id FROM music_drop WHERE name = '%s'", name);
}

/* Runs the import of @name's row: its state and why. */
static gchar *
run_import(
	Fixture     *fx,
	const gchar *name
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;
	gint64 import_id = n(fx, "SELECT import_id FROM music_drop WHERE name = '%s'", name);
	gchar *said;

	g_assert_cmpint(import_id, >, 0);
	memset(&report, 0, sizeof(report));
	if (!axis_import_run(fx->import, import_id, NULL, &report, &error))
		g_error("the import run failed: %s", error != NULL ? error->message : "?");
	said = q(fx, "SELECT state || ' ' || coalesce(reason, '-') || ': ' || coalesce(reason_text, '') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, import_id);
	g_test_message("import %" G_GINT64_FORMAT ": %s", import_id, said);
	return said;
}

/* Settled, sent to its import, the import run, and followed: filed. */
static void
file_through(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *said = NULL;

	settle(fx);
	assert_drop(fx, name, "importing -");
	said = run_import(fx, name);
	g_assert_true(g_str_has_prefix(said, "imported"));
	(void)look(fx);
	assert_drop(fx, name, "filed -");
}

/* The token of the question the import folder's page shows for its first
 * row. */
static gchar *
question_of(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	const AxisMusicImportFolder *folder;

	g_assert_true(axis_music_import_folders(fx->music, &folders, &error));
	g_assert_no_error(error);
	folder = g_ptr_array_index(folders, 0);
	g_assert_cmpuint(folder->drops->len, >, 0);
	return g_strdup(((const AxisMusicDrop *)g_ptr_array_index(folder->drops, 0))->question);
}

static gboolean
in_music(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);

	return g_file_test(path, G_FILE_TEST_IS_REGULAR);
}

/* Whether a file named @name is anywhere below @dir. */
static gboolean
found_below(
	const gchar *dir,
	const gchar *name
){
	g_autoptr(GDir) handle = g_dir_open(dir, 0, NULL);
	const gchar *entry;

	if (handle == NULL)
		return FALSE;
	while ((entry = g_dir_read_name(handle)) != NULL) {
		g_autofree gchar *path = g_build_filename(dir, entry, NULL);

		if (strcmp(entry, name) == 0)
			return TRUE;
		if (g_file_test(path, G_FILE_TEST_IS_DIR) && !g_file_test(path, G_FILE_TEST_IS_SYMLINK) &&
		    found_below(path, name))
			return TRUE;
	}
	return FALSE;
}

/* ── The import folder ──────────────────────────────────────────── */

/* Spec (music): An album put into the import folder is filed: checked as a
 * download is, recognized, and moved into the album's folder at the names
 * the naming setting gives; its songs say they came from the import
 * folder, and nothing waits. */
static void
test_files_an_album(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 12);
	/* (The first look only sees it: it settles.) */
	(void)look(fx);
	assert_drop(fx, DROP, "settling -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 0);
	file_through(fx, DROP);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import WHERE kind = 'folder'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT
		" AND came = 'import_folder'", album), ==, 12);
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/12 - Last Ferry.flac"));
	{
		g_autofree gchar *first = g_build_filename(drop, "01 - Copperfen Nights.flac", NULL);

		g_assert_false(exists(first));
	}
	reason = reason_of(fx, DROP);
	assert_contains(reason, "Filed 12 songs of Copperfen Nights");
	/* (Clean up after filing is off: its folder stays, and nothing waits.) */
	g_assert_true(g_file_test(drop, G_FILE_TEST_IS_DIR));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE state = 'waiting'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE id = %" G_GINT64_FORMAT " AND get_missing", album),
		==, 1);
}

/* Spec (music): An album complete already: not filed, and the row says
 * why; its files stay. */
static void
test_album_complete_already(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *again = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *first = NULL;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	first = in_inbox(fx, DROP);
	make_tracks(first, tagged, 1, 12);
	file_through(fx, DROP);
	again = in_inbox(fx, "Copperfen Nights again");
	make_tracks(again, tagged, 1, 12);
	settle(fx);
	assert_drop(fx, "Copperfen Nights again", "waiting has_album");
	reason = reason_of(fx, "Copperfen Nights again");
	assert_contains(reason, "every song");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 1);
	{
		g_autofree gchar *song = g_build_filename(again, "01 - Copperfen Nights.flac", NULL);

		g_assert_true(exists(song));
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 12);
}

/* Spec (music): Unsure waits for an answer: two albums fit, so the row
 * asks which, with one notice; the answer recognizes it, an album that is
 * not in Axis then waits for Add the album and file it, and that files it. */
static void
test_waits_for_answer(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	const AxisMusicImportFolder *folder;
	const AxisMusicDrop *row;
	gint64 title;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, FALSE);
	choose(fx, TRUE, FALSE, FALSE);
	g_atomic_int_set(&fx->mb->two_groups, 1);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, plain, 1, 12);
	settle(fx);
	assert_drop(fx, DROP, "waiting asked");
	g_assert_cmpint(n(fx, "SELECT cardinality(candidates) FROM music_drop"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 0);
	g_assert_true(axis_music_import_folders(fx->music, &folders, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(folders->len, ==, 1);
	folder = g_ptr_array_index(folders, 0);
	g_assert_cmpuint(folder->drops->len, ==, 1);
	row = g_ptr_array_index(folder->drops, 0);
	g_assert_cmpuint(row->candidate_labels->len, ==, 2);
	id = drop_id(fx, DROP);
	/* Not one of its answers: refused. */
	g_assert_false(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_ANSWER, 999999, NULL, NULL, "root", &error));
	g_assert_nonnull(error);
	g_clear_error(&error);
	title = n(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_ANSWER, title, NULL, NULL, "root", &error));
	g_assert_no_error(error);
	g_atomic_int_set(&fx->mb->two_groups, 0);
	(void)look(fx);
	/* (The album is not in Axis, and the folder adds none by itself.) */
	assert_drop(fx, DROP, "waiting not_in_axis");
	reason = reason_of(fx, DROP);
	assert_contains(reason, "Add the album and file it");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_ADD, 0, NULL, NULL, "root", &error));
	g_assert_no_error(error);
	assert_drop(fx, DROP, "importing -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE added_how = 'import_folder' AND NOT get_missing"
		" AND root_id = %" G_GINT64_FORMAT, fx->root_id), ==, 1);
	{
		g_autofree gchar *said = run_import(fx, DROP);

		g_assert_true(g_str_has_prefix(said, "imported"));
	}
	(void)look(fx);
	assert_drop(fx, DROP, "filed -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'import_folder'"), ==, 12);
}

/* Spec (music): Asks before a person's folder: the album's folder holds
 * songs of the person's, so its import is held and the row asks, naming
 * what happens; File these songs beside them files the songs the folder
 * lacks, and the person's stay as they are. */
static void
test_asks_before_a_persons_folder(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *folder_path = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *own = NULL;
	const AxisMusicDrop *row;
	AxisScanResult *scan;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	g_assert_cmpint(g_mkdir_with_parents(folder_path, 0755), ==, 0);
	own = g_build_filename(folder_path, "03. The Saltmere Road.flac", NULL);
	g_assert_true(g_file_set_contents(own, "the person's own rip", -1, &error));
	g_assert_no_error(error);
	scan = axis_test_library_scan(fx->t, fx->root_id);
	axis_scan_result_free(scan);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 12);
	settle(fx);
	assert_drop(fx, DROP, "importing -");
	{
		g_autofree gchar *said = run_import(fx, DROP);

		g_assert_true(g_str_has_prefix(said, "blocked"));
	}
	(void)look(fx);
	assert_drop(fx, DROP, "waiting held");
	reason = reason_of(fx, DROP);
	assert_contains(reason, "Axis has not touched them");
	assert_contains(reason, "File these songs beside them");
	/* (It says what the files are: what was put into the import folder.) */
	assert_contains(reason, " Of these files from the import folder Music inbox, Axis ");
	g_assert_null(strstr(reason, "download"));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
	g_assert_true(axis_music_import_folders(fx->music, &folders, &error));
	g_assert_no_error(error);
	row = g_ptr_array_index(((const AxisMusicImportFolder *)g_ptr_array_index(folders, 0))->drops, 0);
	g_assert_nonnull(row->question);
	id = drop_id(fx, DROP);
	/* While its import is held, the import folder stays one. */
	g_assert_false(axis_storage_set_root_mode(fx->t->storage, fx->inbox_id, AXIS_ROOT_MODE_KEEP, &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "Axis is filing 1 album of this import folder");
	g_clear_error(&error);
	/* An answer to another question: refused. */
	g_assert_false(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_FILE, 0, "beside",
		"00000000000000000000000000000000", "root", &error));
	g_assert_nonnull(error);
	g_clear_error(&error);
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_FILE, 0, "beside", row->question, "root",
		&error));
	g_assert_no_error(error);
	assert_drop(fx, DROP, "importing -");
	{
		g_autofree gchar *said = run_import(fx, DROP);

		g_assert_true(g_str_has_prefix(said, "imported"));
		assert_contains(said, "Filed beside your songs in " ALBUM_DIR);
	}
	(void)look(fx);
	assert_drop(fx, DROP, "filed -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 11);
	{
		g_autofree gchar *text = NULL;

		g_assert_true(g_file_get_contents(own, &text, NULL, &error));
		g_assert_cmpstr(text, ==, "the person's own rip");
	}
	/* (The song the folder had stays in the import folder, and so does the
	 * row's note of it.) */
	{
		g_autofree gchar *left = g_build_filename(drop, "03 - The Saltmere Road.flac", NULL);

		g_assert_true(exists(left));
	}
}

/* Spec (music): Clean up after filing: what is left of the album's folder
 * (its cover, and what a Mac left, which the look never lists) goes to the
 * recycle folder of the disk, and the folders left empty are removed; with
 * an audio file left, nothing of it goes. */
static void
test_clean_up(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;
	g_autofree gchar *recycle = g_build_filename(fx->disk, ".axis-recycle", NULL);
	g_autofree gchar *reason = NULL;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, TRUE);
	drop = in_inbox(fx, "Bo Sample/" DROP);
	make_tracks(drop, tagged, 1, 12);
	put(fx, "Bo Sample/" DROP "/cover.jpg", "a cover");
	put(fx, "Bo Sample/" DROP "/rip.log", "a log");
	put(fx, "Bo Sample/" DROP "/.DS_Store", "a Mac's folder settings");
	put(fx, "Bo Sample/" DROP "/._cover.jpg", "a Mac's AppleDouble file");
	file_through(fx, "Bo Sample");
	(void)look(fx);
	g_assert_false(exists(drop));
	{
		g_autofree gchar *artist = in_inbox(fx, "Bo Sample");

		g_assert_false(exists(artist));
	}
	g_assert_true(found_below(recycle, "cover.jpg"));
	g_assert_true(found_below(recycle, "rip.log"));
	g_assert_true(found_below(recycle, ".DS_Store"));
	g_assert_true(found_below(recycle, "._cover.jpg"));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after > now()"), ==, 4);
	reason = reason_of(fx, "Bo Sample");
	assert_contains(reason, "Filed 12 songs of Copperfen Nights by Bo Sample.");
	assert_contains(reason, "Axis cleaned up afterwards: 4 files from this folder went to the recycle folder of the "
		"disk, and the folders left empty were removed.");
	/* Put back (were it listed under Recycled duplicates), the cover goes
	 * into the import folder, not into a folder of the library. */
	{
		g_autoptr(AxisImportRestore) restore = NULL;
		g_autoptr(GError) error = NULL;
		gint64 row = n(fx, "SELECT id FROM import_recycle WHERE original_path LIKE '%%/cover.jpg'");

		axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET label = 'Copperfen Nights by Bo Sample'");
		g_assert_true(axis_import_restore_preview(fx->import, row, &restore, &error));
		g_assert_no_error(error);
		assert_contains(restore->unlinked_why, "It goes back into the import folder it came from");
		g_assert_null(strstr(restore->unlinked_why, "links the songs"));
	}
	/* (The import folder itself stays.) */
	g_assert_true(g_file_test(fx->inbox_dir, G_FILE_TEST_IS_DIR));
}

/* With a file that does not go with an album (a booklet), the cleanup
 * takes the cover and leaves the booklet and its folder. */
static void
test_clean_up_leaves_other_files(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;
	g_autofree gchar *recycle = g_build_filename(fx->disk, ".axis-recycle", NULL);
	g_autofree gchar *reason = NULL;
	g_autofree gchar *booklet = NULL;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, TRUE);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 12);
	put(fx, DROP "/cover.jpg", "a cover");
	put(fx, DROP "/booklet.pdf", "a booklet");
	file_through(fx, DROP);
	(void)look(fx);
	g_assert_true(found_below(recycle, "cover.jpg"));
	booklet = g_build_filename(drop, "booklet.pdf", NULL);
	g_assert_true(exists(booklet));
	reason = reason_of(fx, DROP);
	assert_contains(reason, "Axis cleaned up afterwards: 1 file");
	assert_contains(reason, "Files that do not go with an album stay");
}

/* Spec (music): Missing songs only: an album with some songs gets the
 * others, with no question, and a song the album has stays in the import
 * folder; with a song left there, Clean up after filing takes nothing of
 * the folder. */
static void
test_missing_songs_only(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *reason = NULL;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, TRUE);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 6);
	file_through(fx, DROP);
	/* The rest, with two the album has, and a cover. */
	again = in_inbox(fx, "The rest");
	make_tracks(again, tagged, 5, 12);
	put(fx, "The rest/cover.jpg", "a cover");
	file_through(fx, "The rest");
	(void)look(fx);
	reason = reason_of(fx, "The rest");
	assert_contains(reason, "Filed 6 songs");
	/* (How many stay, with the switch on or off.) */
	assert_contains(reason, " 2 audio files of this folder were not filed, such as songs the album already has or "
		"files that are not tracks of it, so they stay in this folder.");
	assert_contains(reason, "so Axis cleans up nothing in it");
	{
		g_autofree gchar *cover = g_build_filename(again, "cover.jpg", NULL);
		g_autofree gchar *kept = g_build_filename(again, "05 - Harbour Clerk.flac", NULL);
		g_autofree gchar *filed = g_build_filename(again, "07 - Low Fen Light.flac", NULL);

		g_assert_true(exists(cover));
		g_assert_true(exists(kept));
		g_assert_false(exists(filed));
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import WHERE state = 'blocked'"), ==, 0);
	/* A song its import did not file taken out (as its import deletes the
	 * copies it moved to another disk): the same drop, still filed. */
	{
		g_autofree gchar *kept = g_build_filename(again, "05 - Harbour Clerk.flac", NULL);

		g_assert_cmpint(g_unlink(kept), ==, 0);
	}
	settle(fx);
	assert_drop(fx, "The rest", "filed -");
	/* An audio file its import never listed: new, taken again. */
	make_tracks(again, tagged, 7, 7);
	(void)look(fx);
	assert_drop(fx, "The rest", "settling -");
}

static gchar *
digest_of(const gchar *path)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *bytes = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(path, &bytes, &length, &error));
	g_assert_no_error(error);
	return g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)bytes, length);
}

/* Spec (music): Tags untouched, task 6.7: "Tag what this folder brings in"
 * is off by default, and while it is off the import folder writes no tag,
 * even with "Write tags at import" on: each song filed is the file put
 * there, byte for byte, its tags its own, with no note. */
static void
test_tags_untouched(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) before = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *drop = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_TAGS_AT_IMPORT, "true", &error));
	g_assert_no_error(error);
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	/* (Off by default: the choices saved never named it.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_import_folder WHERE NOT tags"), ==, 1);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 12);
	for (i = 0; i < G_N_ELEMENTS(tracks); i++) {
		g_autofree gchar *name = g_strdup_printf("%02u - %s.flac", i + 1, tracks[i].title);
		g_autofree gchar *path = g_build_filename(drop, name, NULL);

		g_ptr_array_add(before, digest_of(path));
	}
	file_through(fx, DROP);
	for (i = 0; i < G_N_ELEMENTS(tracks); i++) {
		g_autofree gchar *rel = g_strdup_printf(ALBUM_DIR "/%02u - %s.flac", i + 1, tracks[i].title);
		g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);
		g_autofree gchar *after = digest_of(path);

		g_assert_cmpstr(after, ==, g_ptr_array_index(before, i));
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE tags = 'own' AND tags_note IS NULL"), ==, 12);
}

/* The bytes of the file at @path. */
static GBytes *
bytes_at(const gchar *path)
{
	g_autoptr(GError) error = NULL;
	gchar *bytes = NULL;
	gsize length = 0;

	g_assert_true(g_file_get_contents(path, &bytes, &length, &error));
	g_assert_no_error(error);
	return g_bytes_new_take(bytes, length);
}

/* Task 6.7: with "Tag what this folder brings in" on, each song the import
 * folder files is written with the album's facts from MusicBrainz, as a
 * download's song is at its import: the audio and every tag Axis does not
 * own are the bytes put there, and the album's, the release's and the
 * song's tags are Axis's.  The folder's switch decides, so "Write tags at
 * import" is off here. */
static void
test_tags_written(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) before = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
	g_autofree gchar *drop = NULL;
	g_autofree gchar *matched = NULL;
	AxisMusicImportFolderChoices choices;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_TAGS_AT_IMPORT, "false", &error));
	g_assert_no_error(error);
	(void)copperfen(fx, TRUE);
	memset(&choices, 0, sizeof(choices));
	choices.dest_root_id = fx->root_id;
	choices.tags = TRUE;
	g_assert_true(axis_music_import_folder_save(fx->music, fx->inbox_id, &choices, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_import_folder WHERE tags"), ==, 1);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 12);
	for (i = 0; i < G_N_ELEMENTS(tracks); i++) {
		g_autofree gchar *name = g_strdup_printf("%02u - %s.flac", i + 1, tracks[i].title);
		g_autofree gchar *path = g_build_filename(drop, name, NULL);

		g_ptr_array_add(before, bytes_at(path));
	}
	file_through(fx, DROP);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis' AND tags_note IS NULL"), ==, 12);
	matched = q(fx, "SELECT r.mbid FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id");
	g_assert_nonnull(matched);
	for (i = 0; i < G_N_ELEMENTS(tracks); i++) {
		g_autofree gchar *rel = g_strdup_printf(ALBUM_DIR "/%02u - %s.flac", i + 1, tracks[i].title);
		g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);
		g_autofree gchar *number = g_strdup_printf("%u", i + 1);
		g_autoptr(GBytes) out = bytes_at(path);
		g_autoptr(AxisTestTags) t = NULL;
		const guint8 *a;
		const guint8 *b;
		gsize a_n = 0;
		gsize b_n = 0;

		a = g_bytes_get_data(g_ptr_array_index(before, i), &a_n);
		b = g_bytes_get_data(out, &b_n);
		axis_test_tags_assert_kept(a, a_n, b, b_n, FALSE);
		t = axis_test_tags_read(b, b_n);
		g_assert_nonnull(t);
		g_assert_true(t->flac);
		g_assert_cmpstr(axis_test_tags_value(t, "TITLE", NULL), ==, tracks[i].title);
		g_assert_cmpstr(axis_test_tags_value(t, "ALBUM", NULL), ==, "Copperfen Nights");
		g_assert_cmpstr(axis_test_tags_value(t, "ALBUMARTIST", NULL), ==, "Bo Sample");
		g_assert_cmpstr(axis_test_tags_value(t, "TRACKNUMBER", NULL), ==, number);
		g_assert_cmpstr(axis_test_tags_value(t, "MUSICBRAINZ_ALBUMID", NULL), ==, matched);
		g_assert_cmpstr(axis_test_tags_value(t, "MUSICBRAINZ_RELEASEGROUPID", NULL), ==, AXIS_TEST_MB_B1);
	}
}

/* The hostile cases: each waits with its code, and nothing is filed. */
static void
assert_waits(
	Fixture     *fx,
	const gchar *name,
	const gchar *code,
	const gchar *says
){
	g_autofree gchar *want = g_strdup_printf("waiting %s", code);
	g_autofree gchar *reason = NULL;

	assert_drop(fx, name, want);
	reason = reason_of(fx, name);
	assert_contains(reason, says);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/* Spec (music): Not music: a folder of pictures and text, and a text file
 * at the top. */
static void
test_not_music(Fixture *fx, gconstpointer data)
{
	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	put(fx, "Holiday pictures/one.jpg", "a picture");
	put(fx, "Holiday pictures/notes.txt", "notes");
	put(fx, "readme.txt", "notes");
	{
		g_autofree gchar *empty = in_inbox(fx, "Empty/Disc 1");

		g_assert_cmpint(g_mkdir_with_parents(empty, 0755), ==, 0);
	}
	settle(fx);
	assert_waits(fx, "Holiday pictures", "not_music", "holds no audio file");
	assert_waits(fx, "readme.txt", "not_music", "is not an audio file");
	/* (An empty folder, which a copy may be about to fill, asks nothing.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE name = 'Empty' AND state = 'waiting'"), ==, 0);
}

/* Spec (music): Several albums in one folder: it waits, naming them. */
static void
test_several_albums(Fixture *fx, gconstpointer data)
{
	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	put(fx, "Mixed/Copperfen Nights/01 - Copperfen Nights.flac", "audio");
	put(fx, "Mixed/Tidewater Almanac/01 - Almanac.flac", "audio");
	/* (Disc folders are one album's.) */
	put(fx, "Discs/CD1/01 - Copperfen Nights.flac", "audio");
	put(fx, "Discs/CD2/01 - Lantern Weather.flac", "audio");
	settle(fx);
	assert_waits(fx, "Mixed", "several", "more than one album folder");
	assert_drop(fx, "Discs", "waiting unreadable");
}

/* Spec (music): A song on its own at the top of the import folder. */
static void
test_loose_song(Fixture *fx, gconstpointer data)
{
	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	put(fx, "01 - Copperfen Nights.flac", "audio");
	settle(fx);
	assert_waits(fx, "01 - Copperfen Nights.flac", "loose", "This loose song is not in an album folder.");
}

/* Spec (music): Folders nested deeper than Axis looks: it waits; an
 * album's folder in an artist's folder is one album. */
static void
test_nested_folders(Fixture *fx, gconstpointer data)
{
	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	put(fx, "Deep/a/b/c/d/e/01 - Copperfen Nights.flac", "audio");
	settle(fx);
	assert_waits(fx, "Deep", "too_deep", "levels deep");
}

/* Spec (music): An archive: never unpacked. */
static void
test_archive(Fixture *fx, gconstpointer data)
{
	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	put(fx, "Packed/Copperfen Nights.zip", "PK");
	put(fx, "Copperfen Nights.rar", "Rar!");
	settle(fx);
	assert_waits(fx, "Packed", "archive", "does not unpack archives");
	assert_waits(fx, "Copperfen Nights.rar", "archive", "does not unpack archives");
}

/* Spec (music): A file still being written: under a name a program writes
 * to first, or open for writing; it settles and is taken once it is done. */
static void
test_still_being_written(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *done = NULL;
	g_autofree gchar *reason = NULL;
	gint fd;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 12);
	part = g_build_filename(drop, "12 - Last Ferry.flac", NULL);
	done = g_build_filename(drop, "12 - Last Ferry.flac.part", NULL);
	g_assert_cmpint(g_rename(part, done), ==, 0);
	settle(fx);
	assert_drop(fx, DROP, "settling -");
	reason = reason_of(fx, DROP);
	assert_contains(reason, "still being written");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 0);
	g_assert_cmpint(g_rename(done, part), ==, 0);
	/* Open for writing: it waits too, where the kernel can say so. */
	fd = open(part, O_WRONLY | O_APPEND | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	settle(fx);
	if (n(fx, "SELECT count(*) FROM import") == 0) {
		assert_drop(fx, DROP, "settling -");
		g_free(reason);
		reason = reason_of(fx, DROP);
		assert_contains(reason, "is still being written");
		/* (Not read again each minute meanwhile: it is tried again later,
		 * and later after each try.) */
		assert_contains(reason, "Axis waits until it is done, and looks again within 1 minute.");
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE busy_attempts = 1 AND attempts = 0 AND"
			" retry_after > now() + interval '50 seconds'"), ==, 1);
		settle(fx);
		g_assert_cmpint(n(fx, "SELECT busy_attempts FROM music_drop"), ==, 1);
	} else {
		g_test_message("the kernel gives no read lease here: the writer was not seen");
	}
	close(fd);
	if (n(fx, "SELECT count(*) FROM import") == 0) {
		axis_test_db_exec(fx->t->db, "UPDATE music_drop SET retry_after = NULL");
		settle(fx);
	}
	assert_drop(fx, DROP, "importing -");
	g_assert_cmpint(n(fx, "SELECT busy_attempts FROM music_drop"), ==, 0);
}

/* Spec (music): A symbolic link, or a path out of the import folder: never
 * followed. */
static void
test_symlink(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *outside = g_build_filename(fx->disk, "elsewhere", NULL);
	g_autofree gchar *link = in_inbox(fx, "Linked album");
	g_autofree gchar *inner = NULL;

	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	g_assert_cmpint(g_mkdir_with_parents(outside, 0755), ==, 0);
	g_assert_cmpint(symlink(outside, link), ==, 0);
	put(fx, "With a link/01 - Copperfen Nights.flac", "audio");
	inner = in_inbox(fx, "With a link/02 - Lantern Weather.flac");
	g_assert_cmpint(symlink("/etc/hostname", inner), ==, 0);
	settle(fx);
	assert_waits(fx, "Linked album", "link", "never follows a link");
	assert_waits(fx, "With a link", "link", "holds a symbolic link");
}

/* Spec (music): A name with a control character: waits, shown with the
 * character as an escape. */
static void
test_control_characters(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *stored = NULL;
	g_autofree gchar *reason = NULL;

	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	put(fx, "Bo Sample\001Copperfen/01 - Copperfen Nights.flac", "audio");
	settle(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop"), ==, 1);
	stored = q(fx, "SELECT state || ' ' || code FROM music_drop");
	g_assert_cmpstr(stored, ==, "waiting name");
	reason = q(fx, "SELECT reason FROM music_drop");
	assert_contains(reason, "holds a control character");
	g_assert_null(strchr(reason, '\001'));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 0);
}

/* Leave it there: the row asks nothing more until it changes; and a name
 * taken out of the folder loses its row. */
static void
test_leave_it_there(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;

	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	put(fx, "readme.txt", "notes");
	settle(fx);
	assert_drop(fx, "readme.txt", "waiting not_music");
	g_assert_true(axis_music_drop_act(fx->music, drop_id(fx, "readme.txt"), AXIS_MUSIC_DROP_LEAVE, 0, NULL, NULL,
		"root", &error));
	g_assert_no_error(error);
	assert_drop(fx, "readme.txt", "left -");
	settle(fx);
	assert_drop(fx, "readme.txt", "left -");
	/* Changed: it is looked at again. */
	put(fx, "readme.txt", "other notes, longer");
	settle(fx);
	assert_drop(fx, "readme.txt", "waiting not_music");
	path = in_inbox(fx, "readme.txt");
	g_assert_cmpint(g_unlink(path), ==, 0);
	(void)look(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop"), ==, 0);
}

/* No Music folder chosen: an album in Axis is filed into its own folder all
 * the same; one that is not waits for the choice. */
static void
test_no_folder_chosen(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, FALSE);
	choose(fx, FALSE, TRUE, FALSE);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 12);
	settle(fx);
	assert_drop(fx, DROP, "waiting no_folder");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
	/* Choosing one sends it on. */
	choose(fx, TRUE, TRUE, FALSE);
	file_through(fx, DROP);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE added_how = 'import_folder'"), ==, 1);
}

/* Copperfen Nights put into the import folder by plain tags, its track 5
 * six seconds longer than MusicBrainz lists it: Music on disk's loose rule
 * (title and number its track's, length within 10 seconds) is sure of the
 * album, and the import's (3 seconds) is not. */
static gchar *
near_drop(Fixture *fx)
{
	gchar *drop = in_inbox(fx, DROP);

	make_tracks(drop, plain, 1, 4);
	make_spec(drop, plain, "5:191:Harbour Clerk");
	make_tracks(drop, plain, 6, 12);
	return drop;
}

/* Settled, sent to its import, held with its question: the row waits. */
static void
held_near(Fixture *fx)
{
	g_autofree gchar *said = NULL;

	settle(fx);
	assert_drop(fx, DROP, "importing -");
	said = run_import(fx, DROP);
	if (!g_str_has_prefix(said, "blocked music_near"))
		g_error("the import was not held with music_near: %s", said);
	(void)look(fx);
	assert_drop(fx, DROP, "waiting held");
}

/* Spec (music): A track that fits only in part: recognized for sure by the
 * loose rule of Music on disk, the import holds it with its question, which
 * names the farthest file and the import folder; nothing is filed until File
 * these songs, which files them. */
static void
test_near_drop(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *question = NULL;
	g_autofree gchar *said = NULL;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	drop = near_drop(fx);
	held_near(fx);
	reason = reason_of(fx, DROP);
	assert_contains(reason, "1 of its tracks fit Copperfen Nights only in part (by length and not by title, or the "
		"other way); the farthest is 05 - Harbour Clerk.flac. File these songs if they are its, or leave these files "
		"from the import folder Music inbox where they are.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
	question = question_of(fx);
	g_assert_nonnull(question);
	g_assert_true(axis_music_drop_act(fx->music, drop_id(fx, DROP), AXIS_MUSIC_DROP_FILE, 0, NULL, question, "root",
		&error));
	g_assert_no_error(error);
	assert_drop(fx, DROP, "importing -");
	said = run_import(fx, DROP);
	g_assert_true(g_str_has_prefix(said, "imported"));
	(void)look(fx);
	assert_drop(fx, DROP, "filed -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'import_folder'"), ==, 12);
	g_assert_true(in_music(fx, ALBUM_DIR "/05 - Harbour Clerk.flac"));
}

/* Spec (music): What is in the import folder changes while its question
 * waits: a yes given to the question as it was is not applied, and the
 * import asks again about the files as they are; a change the look sees
 * ends the import and settles the drop again; and an import dismissed
 * elsewhere leaves the row saying so, not its old question. */
static void
test_near_drop_changes(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *question = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *seventh = NULL;
	gint64 import_id;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	drop = near_drop(fx);
	held_near(fx);
	id = drop_id(fx, DROP);
	question = question_of(fx);
	/* Track 7 replaced by one eight seconds longer, before the answer and
	 * before a look: the answer is to the question shown, which is not the
	 * question these files raise. */
	seventh = g_build_filename(drop, "07 - Low Fen Light.flac", NULL);
	g_assert_cmpint(g_unlink(seventh), ==, 0);
	make_spec(drop, plain, "7:195:Low Fen Light");
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_FILE, 0, NULL, question, "root", &error));
	g_assert_no_error(error);
	said = run_import(fx, DROP);
	if (!g_str_has_prefix(said, "blocked music_near"))
		g_error("the answer was applied to other files: %s", said);
	assert_contains(said, "These files changed since you answered, so Axis asks again. 2 of its tracks fit "
		"Copperfen Nights only in part");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
	(void)look(fx);
	assert_drop(fx, DROP, "waiting held");

	/* A change the look sees while the question waits: that import ends, and
	 * the drop is taken again as it is now. */
	import_id = n(fx, "SELECT import_id FROM music_drop WHERE id = %" G_GINT64_FORMAT, id);
	put(fx, DROP "/cover.jpg", "a cover");
	(void)look(fx);
	assert_drop(fx, DROP, "settling -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import WHERE id = %" G_GINT64_FORMAT " AND state = 'dismissed'",
		import_id), ==, 1);
	/* (By Axis, in the import folder's words.) */
	{
		g_autofree gchar *why = q(fx, "SELECT reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);

		g_assert_cmpstr(why, ==, "Dismissed by Axis; its files were left where they are, in the import folder.");
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_event WHERE text = 'Dismissed by Axis; its files were left"
			" where they are, in the import folder.'"), ==, 1);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_event WHERE text LIKE '%%client%%' OR text LIKE"
			" '%%by a person%%'"), ==, 0);
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE import_id IS NULL AND title_id IS NULL"), ==, 1);
	held_near(fx);

	/* Its import dismissed elsewhere (on the Imports page): the row says the
	 * import ended, and offers Look again. */
	import_id = n(fx, "SELECT import_id FROM music_drop WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_DISMISS, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	(void)look(fx);
	assert_drop(fx, DROP, "waiting ended");
	reason = reason_of(fx, DROP);
	assert_contains(reason, "The import ended without filing these files: Dismissed by a person; its files were left "
		"where they are, in the import folder.");
	assert_contains(reason, "To try again, select Look again.");
}

/* Spec (music): Files that come while the album is filed: the import files
 * what it listed, and the drop is taken again for the rest, its row saying
 * so; then those are filed too. */
static void
test_files_come_while_filing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *said = NULL;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 6);
	settle(fx);
	assert_drop(fx, DROP, "importing -");
	said = run_import(fx, DROP);
	g_assert_true(g_str_has_prefix(said, "imported"));
	/* (The rest copied in after the import listed the folder.) */
	make_tracks(drop, tagged, 7, 12);
	(void)look(fx);
	assert_drop(fx, DROP, "settling -");
	reason = reason_of(fx, DROP);
	assert_contains(reason, "Filed 6 songs of Copperfen Nights by Bo Sample. 6 more audio files came into this folder "
		"while Axis filed it, so Axis takes it again for those files once it stops changing.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 6);
	file_through(fx, DROP);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'import_folder'"), ==, 12);
}

/* Spec (music): A drop that brings only songs the album has: it waits with
 * Leave it there, its import ended, and is not looked at again until it
 * changes. */
static void
test_brings_nothing_new(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *said = NULL;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	first = in_inbox(fx, DROP);
	make_tracks(first, tagged, 1, 6);
	file_through(fx, DROP);
	again = in_inbox(fx, "The first half again");
	make_tracks(again, tagged, 1, 6);
	settle(fx);
	assert_drop(fx, "The first half again", "importing -");
	said = run_import(fx, "The first half again");
	if (!g_str_has_prefix(said, "dismissed nothing_wanted: Nothing filed: It brings none of the 6 songs Copperfen "
	    "Nights lacks. Its files were left where they are."))
		g_error("the import was not ended as bringing nothing: %s", said);
	(void)look(fx);
	assert_drop(fx, "The first half again", "waiting nothing_new");
	reason = reason_of(fx, "The first half again");
	assert_contains(reason, "These files bring none of the songs Copperfen Nights by Bo Sample lacks: the album has "
		"each song they hold already. Axis files nothing from this folder and replaces no file, and looking again "
		"would not change that.");
	settle(fx);
	assert_drop(fx, "The first half again", "waiting nothing_new");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 6);
}

/* Spec (music): A person's answer is for what they answered about: once
 * the drop changes, or with Look again, which album it is is asked anew. */
static void
test_answer_forgotten(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *drop = NULL;
	gint64 title;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	(void)copperfen(fx, FALSE);
	choose(fx, TRUE, FALSE, FALSE);
	g_atomic_int_set(&fx->mb->two_groups, 1);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, plain, 1, 12);
	settle(fx);
	assert_drop(fx, DROP, "waiting asked");
	id = drop_id(fx, DROP);
	title = n(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_ANSWER, title, NULL, NULL, "root", &error));
	g_assert_no_error(error);
	(void)look(fx);
	assert_drop(fx, DROP, "waiting not_in_axis");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE answer_title_id IS NOT NULL AND title_id IS NOT NULL"),
		==, 1);
	/* Look again: from the start. */
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_AGAIN, 0, NULL, NULL, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE answer_title_id IS NULL AND answered_by IS NULL"
		" AND title_id IS NULL AND album_id IS NULL"), ==, 1);
	settle(fx);
	assert_drop(fx, DROP, "waiting asked");
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_ANSWER, title, NULL, NULL, "root", &error));
	g_assert_no_error(error);
	(void)look(fx);
	assert_drop(fx, DROP, "waiting not_in_axis");
	/* Changed: new, and asked about anew. */
	put(fx, DROP "/cover.jpg", "a cover");
	(void)look(fx);
	assert_drop(fx, DROP, "settling -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE answer_title_id IS NULL AND answered_by IS NULL"
		" AND title_id IS NULL AND album_id IS NULL"), ==, 1);
	(void)look(fx);
	assert_drop(fx, DROP, "waiting asked");
}

/* Spec (music): A folder too big to be looked at whole: it waits, saying
 * so, and the names after it are looked at all the same, by the next looks;
 * a name taken out goes once a whole pass of the folder did not see it. */
static void
test_too_big(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *reason = NULL;
	g_autofree gchar *path = NULL;
	guint i;

	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	axis_music_set_import_look_max(fx->music, 20);
	for (i = 1; i <= 25; i++) {
		g_autofree gchar *rel = g_strdup_printf("A Big Pile/note %02u.txt", i);

		put(fx, rel, "notes");
	}
	put(fx, "readme.txt", "notes");
	(void)look(fx);
	assert_drop(fx, "A Big Pile", "waiting too_big");
	reason = reason_of(fx, "A Big Pile");
	assert_contains(reason, "This folder holds more than 20 files and folders, more than Axis reads of one folder of "
		"an import folder, so Axis takes nothing from it.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE name = 'readme.txt'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_import_folder WHERE look_cursor = 'A Big Pile'"), ==, 1);
	/* The next look goes on after it. */
	(void)look(fx);
	assert_drop(fx, "readme.txt", "settling -");
	(void)look(fx);
	(void)look(fx);
	assert_drop(fx, "readme.txt", "waiting not_music");
	assert_drop(fx, "A Big Pile", "waiting too_big");
	/* Taken out: kept until a pass from the top to the end did not see it. */
	path = in_inbox(fx, "readme.txt");
	g_assert_cmpint(g_unlink(path), ==, 0);
	(void)look(fx);
	(void)look(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE name = 'readme.txt'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE name = 'A Big Pile'"), ==, 1);
}

/* A folder that fills the look's bound with names the look lists nothing
 * for (the partial names of a copy that stalled): it waits as too big, and
 * the names after it are looked at all the same. */
static void
test_too_big_unlisted(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	(void)copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	axis_music_set_import_look_max(fx->music, 20);
	for (i = 1; i <= 25; i++) {
		g_autofree gchar *rel = g_strdup_printf("A Big Pile/song %02u.flac.part", i);

		put(fx, rel, "half a song");
	}
	put(fx, "readme.txt", "notes");
	(void)look(fx);
	assert_drop(fx, "A Big Pile", "waiting too_big");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_import_folder WHERE look_cursor = 'A Big Pile'"), ==, 1);
	(void)look(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE name = 'readme.txt'"), ==, 1);
}

/* ── Duplicates ─────────────────────────────────────────────────── */

static void
scan_and_identify(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisMusicIdentifyReport report;
	AxisScanResult *scan = axis_test_library_scan(fx->t, fx->root_id);

	axis_scan_result_free(scan);
	if (!axis_music_identify_run(fx->music, NULL, &report, &error))
		g_error("recognition failed: %s", error != NULL ? error->message : "(no error)");
}

/* Two copies of the album in the Music folder: the one recognized first is
 * its own (tracks 1 to 12), the other a second copy (tracks 1 to @last, and
 * with @bonus an audio file that is no track of the album). */
static gint64
two_copies(
	Fixture  *fx,
	guint     last,
	gboolean  bonus
){
	g_autofree gchar *a = g_build_filename(fx->music_dir, "A Folder/Copperfen Nights", NULL);
	g_autofree gchar *b = g_build_filename(fx->music_dir, "B Folder/Copperfen Nights", NULL);

	make_tracks(a, plain, 1, 12);
	make_tracks(b, plain, 1, last);
	if (bonus)
		make_spec(b, plain, "13:300:An Interview");
	scan_and_identify(fx);
	/* (With a file that is no track, recognition asks: a person says yes.) */
	if (bonus) {
		g_autoptr(GError) error = NULL;
		gint64 unit = n(fx, "SELECT id FROM music_disk_unit WHERE path = 'B Folder/Copperfen Nights' AND state ="
			" 'asked'");
		gint64 title = n(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");

		g_assert_cmpint(unit, >, 0);
		g_assert_true(axis_music_disk_answer(fx->music, unit, title, "root", &error));
		g_assert_no_error(error);
		scan_and_identify(fx);
	}
	if (n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure' AND code = 'second_copy'") != 1) {
		g_autofree gchar *units = q(fx, "SELECT string_agg(path || ': ' || state || ' ' || coalesce(code, '-') || ' '"
			" || coalesce(reason, '-'), E'\n') FROM music_disk_unit");

		g_error("no second copy: %s", units != NULL ? units : "(none)");
	}
	return n(fx, "SELECT id FROM music_album");
}

static const AxisMusicCopy *
copy_at(
	const AxisMusicCopies *copies,
	gboolean               own
){
	guint i;

	for (i = 0; i < copies->copies->len; i++) {
		const AxisMusicCopy *copy = g_ptr_array_index(copies->copies, i);

		if (copy->own == own)
			return copy;
	}
	return NULL;
}

/* Spec (music): Two copies: listed with folder, format, songs and size,
 * neither said to be better; Delete this copy on the second copy moves its
 * audio files that are tracks of the album into the recycle folder, and the
 * others stay, as does the other copy; the album is no longer listed.  A
 * copy changed since the page was shown, the album's only copy, and a
 * deletion while an import or a download of the album is open, are
 * refused. */
static void
test_two_copies(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) albums = NULL;
	g_autofree gchar *recycle = g_build_filename(fx->disk, ".axis-recycle", NULL);
	const AxisMusicCopies *copies;
	const AxisMusicCopy *second;
	const AxisMusicCopy *own;
	g_autofree gchar *key = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *own_key = NULL;
	g_autofree gchar *own_digest = NULL;
	guint moved = 0;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = two_copies(fx, 12, TRUE);
	if (!axis_music_copies_list(fx->music, 0, &albums, &error))
		g_error("the copies were not listed: %s", error != NULL ? error->message : "?");
	g_assert_cmpuint(albums->len, ==, 1);
	copies = g_ptr_array_index(albums, 0);
	g_assert_cmpint(copies->album_id, ==, album);
	g_assert_cmpuint(copies->copies->len, ==, 2);
	own = copy_at(copies, TRUE);
	second = copy_at(copies, FALSE);
	g_assert_nonnull(own);
	g_assert_nonnull(second);
	g_assert_cmpuint(own->songs, ==, 12);
	g_assert_cmpuint(own->matched, ==, 12);
	g_assert_cmpuint(second->songs, ==, 13);
	g_assert_cmpuint(second->matched, ==, 12);
	g_assert_cmpuint(second->unmatched, ==, 1);
	g_assert_cmpuint(second->names->len, ==, 12);
	g_assert_cmpstr(g_ptr_array_index(second->unmatched_names, 0), ==, "13 - An Interview.flac");
	g_assert_cmpstr(own->formats, ==, "FLAC");
	g_assert_cmpuint(second->size, >, 0);
	g_assert_cmpuint(own->unmatched, ==, 0);
	/* (Each copy holds every song: neither loses one.) */
	g_assert_cmpuint(own->lost->len, ==, 0);
	g_assert_cmpuint(second->lost->len, ==, 0);
	key = g_strdup(second->key);
	digest = g_strdup(second->digest);
	own_key = g_strdup(own->key);
	own_digest = g_strdup(own->digest);
	g_clear_pointer(&albums, g_ptr_array_unref);

	/* As the page showed it, or not at all. */
	g_assert_false(axis_music_copy_delete(fx->music, album, key, own_digest, "root", &moved, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	g_assert_cmpuint(moved, ==, 0);

	/* Not while a download of the album is open, nor an import. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_grab (album_id, release_name, protocol, name_key) SELECT id,"
		" 'Bo.Sample-Copperfen.Nights-FLAC', 'usenet', 'bo sample copperfen nights' FROM music_album");
	g_assert_false(axis_music_copy_delete(fx->music, album, key, digest, "root", &moved, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	assert_contains(error->message, "an import or a download of this album is open");
	g_clear_error(&error);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'abandoned'");
	{
		AxisImportManualSpec spec;
		gint64 import_id = 0;

		put(fx, "Waiting album/notes.txt", "notes");
		memset(&spec, 0, sizeof(spec));
		spec.module = AXIS_MUSIC_MODULE_ID;
		spec.owner_id = album;
		spec.root_id = fx->inbox_id;
		spec.path = "Waiting album";
		spec.position = -1;
		spec.user = "root";
		spec.folder = TRUE;
		g_assert_true(axis_import_manual(fx->import, &spec, &import_id, &error));
		g_assert_no_error(error);
		g_assert_false(axis_music_copy_delete(fx->music, album, key, digest, "root", &moved, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
		g_clear_error(&error);
		g_assert_cmpuint(moved, ==, 0);
		g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_DISMISS, -1, 0, "root", NULL, &error));
		g_assert_no_error(error);
	}

	/* Recognized again between page and press, the file the page said
	 * stays is a track now: its ids, inode and size are the same, and the
	 * album loses no song, but the deletion is not the page's.  Refused,
	 * and nothing moves. */
	g_assert_cmpint(n(fx, "WITH c AS (UPDATE music_disk_unit SET second_files = second_files || (SELECT lf.id FROM"
		" library_file lf WHERE lf.rel_path = 'B Folder/Copperfen Nights/13 - An Interview.flac'), second_recordings ="
		" second_recordings || second_recordings[1] WHERE code = 'second_copy' RETURNING 1) SELECT count(*) FROM c"),
		==, 1);
	g_assert_false(axis_music_copy_delete(fx->music, album, key, digest, "root", &moved, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	g_assert_cmpuint(moved, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET second_files = second_files[1:12], second_recordings ="
		" second_recordings[1:12] WHERE code = 'second_copy'");

	g_assert_true(axis_music_copy_delete(fx->music, album, key, digest, "root", &moved, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(moved, ==, 12);
	{
		g_autofree gchar *gone = g_build_filename(fx->music_dir, "B Folder/Copperfen Nights/01 - Copperfen Nights.flac",
			NULL);
		g_autofree gchar *kept = g_build_filename(fx->music_dir, "A Folder/Copperfen Nights/01 - Copperfen Nights.flac",
			NULL);
		g_autofree gchar *bonus = g_build_filename(fx->music_dir, "B Folder/Copperfen Nights/13 - An Interview.flac",
			NULL);

		g_assert_false(exists(gone));
		g_assert_true(exists(kept));
		/* (No track of the album: it stays.) */
		g_assert_true(exists(bonus));
	}
	g_assert_true(found_below(recycle, "01 - Copperfen Nights.flac"));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT, album), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_event WHERE kind = 'copy_deleted'"), ==, 1);
	/* Put back, a song of a Music folder is a file of no album, which
	 * Music on disk recognizes. */
	{
		g_autoptr(AxisImportRestore) restore = NULL;

		g_assert_true(axis_import_restore_preview(fx->import, n(fx, "SELECT min(id) FROM import_recycle"), &restore,
			&error));
		g_assert_no_error(error);
		g_assert_null(restore->link_label);
		assert_contains(restore->unlinked_why, "It goes back as a file of no album, and Axis then recognizes its "
			"folder again");
	}
	if (!axis_music_copies_list(fx->music, 0, &albums, &error))
		g_error("the copies were not listed: %s", error != NULL ? error->message : "?");
	g_assert_cmpuint(albums->len, ==, 0);
	g_clear_pointer(&albums, g_ptr_array_unref);

	/* The album's only copy: never deleted. */
	g_assert_false(axis_music_copy_delete(fx->music, album, own_key, own_digest, "root", &moved, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT, album), ==, 12);
}

/* Spec (music): Deleting the album's own copy when the other copy lacks
 * songs: the page names the songs only this copy holds, which the album no
 * longer has afterwards; a deletion after what it would lose changed is
 * refused.  Done, the other copy is recognized again before any other
 * folder, the album's search waits until it is, and then its songs are the
 * album's. */
static void
test_own_copy_deleted(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) albums = NULL;
	g_autofree gchar *key = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *folder = NULL;
	const AxisMusicCopies *copies;
	const AxisMusicCopy *own;
	AxisMusicScheduleReport schedule;
	guint moved = 0;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	/* (The other copy holds a file that is no track: a person said which
	 * album it is.) */
	album = two_copies(fx, 6, TRUE);
	g_assert_true(axis_music_copies_list(fx->music, 0, &albums, &error));
	g_assert_no_error(error);
	copies = g_ptr_array_index(albums, 0);
	own = copy_at(copies, TRUE);
	g_assert_nonnull(own);
	g_assert_cmpuint(own->lost->len, ==, 6);
	g_assert_cmpstr(g_ptr_array_index(own->lost, 0), ==, "Low Fen Light");
	g_assert_cmpstr(g_ptr_array_index(own->lost, 5), ==, "Last Ferry");
	g_assert_cmpuint(copy_at(copies, FALSE)->lost->len, ==, 0);
	key = g_strdup(own->key);
	digest = g_strdup(own->digest);
	g_clear_pointer(&albums, g_ptr_array_unref);

	/* The other copy holds a song fewer meanwhile (as its recognition
	 * again records it): this copy's own files are as they were, but it
	 * would lose one more song than the page said. */
	g_assert_cmpint(n(fx, "WITH c AS (UPDATE music_disk_unit SET second_files = second_files[1:5],"
		" second_recordings = second_recordings[1:5] WHERE code = 'second_copy' RETURNING 1) SELECT count(*) FROM c"),
		==, 1);
	g_assert_false(axis_music_copy_delete(fx->music, album, key, digest, "root", &moved, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	g_assert_cmpuint(moved, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT, album), ==, 12);
	g_assert_true(axis_music_copies_list(fx->music, 0, &albums, &error));
	g_assert_no_error(error);
	own = copy_at(g_ptr_array_index(albums, 0), TRUE);
	g_assert_cmpuint(own->lost->len, ==, 7);
	g_free(digest);
	digest = g_strdup(own->digest);
	g_clear_pointer(&albums, g_ptr_array_unref);

	g_assert_true(axis_music_copy_delete(fx->music, album, key, digest, "root", &moved, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(moved, ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT, album), ==, 0);
	/* Recognized again first, with the job queued in the same commit. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending' AND asked_at IS NOT NULL"
		" AND path = 'B Folder/Copperfen Nights'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_IDENTIFY_KIND "'"), >=, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE folder IS NULL"), ==, 1);
	/* Meanwhile its search waits, so as not to look for songs a copy holds. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = true");
	memset(&schedule, 0, sizeof(schedule));
	g_assert_true(axis_music_run_schedule(fx->music, &schedule, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(schedule.queued, ==, 0);
	scan_and_identify(fx);
	/* (By the person's answer, kept: nothing asked again.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'asked'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN library_file lf ON lf.id = f.file_id WHERE"
		" lf.rel_path LIKE 'B Folder/%%' AND f.album_id = %" G_GINT64_FORMAT, album), ==, 6);
	folder = q(fx, "SELECT folder FROM music_album");
	g_assert_cmpstr(folder, ==, "B Folder/Copperfen Nights");
	g_assert_true(axis_music_run_schedule(fx->music, &schedule, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(schedule.queued, ==, 1);
}

/* A run that stopped after the own copy's files went and before it recorded
 * what that means: the next recognition finds the second copy whose songs
 * the album no longer has, and recognizes it again. */
static void
test_second_copy_again(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *a = g_build_filename(fx->music_dir, "A Folder", NULL);
	g_autofree gchar *away = g_build_filename(fx->disk, "A Folder moved away", NULL);
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = two_copies(fx, 12, TRUE);
	/* (The own copy's files gone, with their rows in the index, as Delete
	 * this copy leaves them, and the second copy still recorded as one.) */
	g_assert_cmpint(g_rename(a, away), ==, 0);
	axis_test_db_exec(fx->t->db, "DELETE FROM library_file WHERE rel_path LIKE 'A Folder/%'");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE code = 'second_copy' AND cardinality(second_files)"
		" = 12"), ==, 1);
	scan_and_identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE code = 'second_copy'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'asked'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN library_file lf ON lf.id = f.file_id WHERE"
		" lf.state = 'present' AND lf.rel_path LIKE 'B Folder/%%' AND f.album_id = %" G_GINT64_FORMAT, album), ==, 12);
}

/* The UPDATE of the migration 20261227020000_music_import_folder that sends
 * the second copies recognized before back to recognition. */
static void
migration_update(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *migration = NULL;
	g_autofree gchar *update = NULL;
	const gchar *start;
	const gchar *end;

	g_assert_true(g_file_get_contents("data/migrations/20261227020000_music_import_folder.sql", &migration, NULL,
		&error));
	g_assert_no_error(error);
	start = strstr(migration, "\nUPDATE music_disk_unit ");
	g_assert_nonnull(start);
	end = strstr(start, ";\n");
	g_assert_nonnull(end);
	update = g_strndup(start + 1, (gsize)(end - start));
	axis_test_db_exec(fx->t->db, update);
}

/* An album a person removed from Music, of which a second copy is on disk:
 * it stays removed, by recognition and by the migration, which also keeps a
 * person's answer of a second copy it sends back. */
static void
test_removed_stays_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = two_copies(fx, 12, TRUE);
	/* The migration: the second copy, which a person answered for, back to
	 * recognition with that answer, and recognized again with no question. */
	migration_update(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending' AND answer_title_id ="
		" title_id AND path = 'B Folder/Copperfen Nights'"), ==, 1);
	scan_and_identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'asked'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure' AND code = 'second_copy'"), ==,
		1);

	g_assert_true(axis_music_remove(fx->music, album, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
	/* Neither recognition nor the migration brings it back. */
	scan_and_identify(fx);
	scan_and_identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
	/* (Nor is it asked about: the copy stays as it was.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure' AND code = 'second_copy'"
		" AND album_id IS NULL"), ==, 1);
	migration_update(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure' AND code = 'second_copy'"
		" AND album_id IS NULL"), ==, 1);
	scan_and_identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
}

/* The file at @path (data) becomes another one once the eighth file has gone
 * to the recycle folder. */
typedef struct
{
	const gchar *path;
	gint         seen;		/* (atomic) */
} ReplaceHook;

static AxisImportHookVerdict
replace_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	ReplaceHook *hook = data;

	(void)import_id;
	(void)file_id;
	if (g_strcmp0(step, "duplicate_moved") == 0 && g_atomic_int_add(&hook->seen, 1) + 1 == 8)
		g_assert_true(g_file_set_contents(hook->path, "another file", -1, NULL));
	return AXIS_IMPORT_HOOK_GO;
}

/* Spec (music): A deletion of the album's own copy that stops part-way (a
 * file was replaced on disk after the look at each of them): the history names the songs the
 * album lost so far, and the reply what went and what stays. */
static void
test_stops_part_way(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) albums = NULL;
	g_autofree gchar *key = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *ninth = NULL;
	g_autofree gchar *text = NULL;
	const AxisMusicCopy *own;
	ReplaceHook hook;
	guint moved = 0;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = two_copies(fx, 6, FALSE);
	g_assert_true(axis_music_copies_list(fx->music, 0, &albums, &error));
	g_assert_no_error(error);
	own = copy_at(g_ptr_array_index(albums, 0), TRUE);
	g_assert_nonnull(own);
	g_assert_cmpuint(own->lost->len, ==, 6);
	key = g_strdup(own->key);
	digest = g_strdup(own->digest);
	/* (Its ninth file, in the order the deletion goes by, replaced on disk
	 * meanwhile: another inode, which the index does not know.) */
	{
		g_autofree gchar *rel = q(fx, "SELECT lf.rel_path FROM library_file lf JOIN music_file f ON f.file_id = lf.id"
			" WHERE f.album_id = %" G_GINT64_FORMAT " ORDER BY lf.id OFFSET 8 LIMIT 1", album);

		g_assert_cmpstr(rel, ==, "A Folder/Copperfen Nights/09 - Paper Boats.flac");
		ninth = g_build_filename(fx->music_dir, rel, NULL);
	}
	memset(&hook, 0, sizeof(hook));
	hook.path = ninth;
	axis_import_set_hook(fx->import, replace_hook, &hook);
	g_assert_false(axis_music_copy_delete(fx->music, album, key, digest, "root", &moved, &error));
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_nonnull(error);
	g_assert_cmpuint(moved, ==, 8);
	assert_contains(error->message, "8 of the 12 audio files of this copy went to the recycle folder of the disk, and "
		"the other 4 stay where they are. 2 songs were in this copy only, so the album no longer has them: Low Fen "
		"Light and Example Bay. Get this album is off, so that Axis does not download again the songs that only this "
		"copy held. Axis stopped there: the file on disk is not the one the library records");
	g_clear_error(&error);
	text = q(fx, "SELECT text FROM music_event WHERE kind = 'copy_deleted'");
	assert_contains(text, "Deleted a copy of this album on Duplicates. 8 audio files from the folder A Folder/Copperfen "
		"Nights in ");
	assert_contains(text, " went to the recycle folder of the disk. 2 songs were in this copy only, so the album no "
		"longer has them: Low Fen Light and Example Bay. Axis stopped before the rest");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT, album), ==, 4);
}

/* Spec (music): Another import of the album open: the drop waits, saying
 * within how long Axis looks again, its tries counted apart from those of
 * MusicBrainz and from 0 again once that import ended. */
static void
test_another_import_open(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *other = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx, TRUE);
	choose(fx, TRUE, FALSE, FALSE);
	other = q(fx, "INSERT INTO import (module, owner_id, title_label, source_path, state) VALUES ('music', %"
		G_GINT64_FORMAT ", 'Copperfen Nights', 'downloads/elsewhere', 'waiting') RETURNING id", album);
	g_assert_nonnull(other);
	drop = in_inbox(fx, DROP);
	make_tracks(drop, tagged, 1, 12);
	settle(fx);
	assert_drop(fx, DROP, "settling -");
	reason = reason_of(fx, DROP);
	assert_contains(reason, "another import of the album is open, which the album's page shows. Axis looks again "
		"within 1 minute, and files these songs once that import has ended.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE busy_attempts = 1 AND attempts = 0 AND retry_after >"
		" now() + interval '50 seconds'"), ==, 1);
	/* Tried again: twice as long. */
	axis_test_db_exec(fx->t->db, "UPDATE music_drop SET retry_after = NULL");
	(void)look(fx);
	g_free(reason);
	reason = reason_of(fx, DROP);
	assert_contains(reason, "Axis looks again within 2 minutes");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE busy_attempts = 2 AND attempts = 0"), ==, 1);
	/* That import ended: filed, and counted from 0 again. */
	axis_test_db_exec(fx->t->db, "UPDATE import SET state = 'dismissed', finished_at = now()");
	axis_test_db_exec(fx->t->db, "UPDATE music_drop SET retry_after = NULL");
	(void)look(fx);
	assert_drop(fx, DROP, "importing -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_drop WHERE busy_attempts = 0 AND attempts = 0"), ==, 1);
}

/* Spec (music): Keep both: the album is no longer listed, and its copies
 * stay as they are; refused when the copies changed since. */
static void
test_keep_both(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) albums = NULL;
	g_autofree gchar *signature = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = two_copies(fx, 12, FALSE);
	if (!axis_music_copies_list(fx->music, 0, &albums, &error))
		g_error("the copies were not listed: %s", error != NULL ? error->message : "?");
	g_assert_cmpuint(albums->len, ==, 1);
	signature = g_strdup(((const AxisMusicCopies *)g_ptr_array_index(albums, 0))->signature);
	g_clear_pointer(&albums, g_ptr_array_unref);

	g_assert_false(axis_music_copies_keep(fx->music, album, "0000000000000000000000000000000000000000000000000000000000"
		"000000", "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);

	g_assert_true(axis_music_copies_keep(fx->music, album, signature, "root", &error));
	g_assert_no_error(error);
	if (!axis_music_copies_list(fx->music, 0, &albums, &error))
		g_error("the copies were not listed: %s", error != NULL ? error->message : "?");
	g_assert_cmpuint(albums->len, ==, 0);
	g_clear_pointer(&albums, g_ptr_array_unref);
	/* (Its own page still lists both: nothing was deleted.) */
	g_assert_true(axis_music_copies_list(fx->music, album, &albums, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(albums->len, ==, 1);
	g_assert_cmpuint(((const AxisMusicCopies *)g_ptr_array_index(albums, 0))->copies->len, ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_event WHERE kind = 'copies_kept'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_clear_pointer(&albums, g_ptr_array_unref);
	/* Once a file of a copy changes (as a scan records it), the album is
	 * listed again. */
	g_assert_cmpint(n(fx, "WITH c AS (UPDATE library_file SET size = size + 1 WHERE id = (SELECT min(lf.id)"
		" FROM library_file lf JOIN music_file f ON f.file_id = lf.id) RETURNING 1) SELECT count(*) FROM c"), ==, 1);
	if (!axis_music_copies_list(fx->music, 0, &albums, &error))
		g_error("the copies were not listed: %s", error != NULL ? error->message : "?");
	g_assert_cmpuint(albums->len, ==, 1);
}

/* Three songs of an album of the test's own. */
static const gchar *const own_titles[3] = { "Turbine Song", "Low Valve", "Grey Piston" };
static const gint64 own_lengths[3] = { 181000, 184000, 187000 };

static gchar *
own_drop(
	Fixture     *fx,
	const gchar *name,
	const gchar *album
){
	const gchar *options[] = { "-a", "Iron Wren", "-A", album, NULL };
	gchar *drop = in_inbox(fx, name);

	make_spec(drop, options, "1:181:Turbine Song");
	make_spec(drop, options, "2:184:Low Valve");
	make_spec(drop, options, "3:187:Grey Piston");
	return drop;
}

/* Spec (music): Another kind of release, in the import folder: an EP whose
 * songs the album of the same title has is asked about, and nothing is
 * moved. */
static void
test_another_kind(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *drop = NULL;

	(void)data;
	if (!tools(fx))
		return;
	choose(fx, TRUE, TRUE, FALSE);
	axis_test_musicbrainz_group(fx->mb, 1, "Harbour Lights", "Iron Wren");
	axis_test_musicbrainz_release(fx->mb, 1, "Official", FALSE, own_titles, own_lengths, 3);
	drop = own_drop(fx, "Iron Wren - Harbour Lights EP", "Harbour Lights EP");
	settle(fx);
	assert_drop(fx, "Iron Wren - Harbour Lights EP", "waiting asked");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 0);
}

/* Spec (music): An album found among the artist's albums, in the import
 * folder: it is asked about, as in the library, and nothing is moved.  The
 * artist is known by two albums recognized in its folder in the library. */
static void
test_among_artist(Fixture *fx, gconstpointer data)
{
	static const gchar *const kept[2] = { "Kept Album P", "Kept Album Q" };
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	choose(fx, TRUE, TRUE, FALSE);
	axis_test_musicbrainz_group(fx->mb, 1, "All Harbour Light", "Iron Wren");
	axis_test_musicbrainz_release(fx->mb, 1, "Official", FALSE, own_titles, own_lengths, 3);
	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;
		g_autoptr(GArray) found = NULL;
		g_autofree gchar *insert = NULL;

		axis_test_musicbrainz_group(fx->mb, i + 2, kept[i], "Iron Wren");
		g_assert_true(axis_meta_music_find_albums(fx->meta, "Iron Wren", kept[i], TRUE, NULL, &found, NULL, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(found->len, ==, 1);
		insert = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, name_artist, name_album, files,"
			" stamp, files_read, state, title_id, looked_at) VALUES (%" G_GINT64_FORMAT ", 'album', 'Iron Wren/%s', '%s',"
			" 'Iron Wren', '%s', 3, repeat('0', 64), true, 'sure', %" G_GINT64_FORMAT ", now())", fx->root_id, kept[i],
			kept[i], kept[i], g_array_index(found, gint64, 0));
		axis_test_db_exec(fx->t->db, insert);
	}
	drop = own_drop(fx, "Iron Wren - All Harbour Lights", "All Harbour Lights");
	settle(fx);
	assert_drop(fx, "Iron Wren - All Harbour Lights", "waiting asked");
	reason = reason_of(fx, "Iron Wren - All Harbour Lights");
	assert_contains(reason, "so Axis looked among the albums of Iron Wren and found this one, under a similar title: All "
		"Harbour Light.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM import"), ==, 0);
}

/* Spec (music): An album with only a bootleg, in the import folder: asked
 * about, never filed by itself; and after a person's yes the import says that
 * the album has no official release, and what to do. */
static void
test_only_a_bootleg(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *drop = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *said = NULL;
	gint64 title;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	choose(fx, TRUE, FALSE, FALSE);
	axis_test_musicbrainz_group(fx->mb, 1, "Turbine", "Iron Wren");
	axis_test_musicbrainz_release(fx->mb, 1, "Bootleg", FALSE, own_titles, own_lengths, 3);
	drop = own_drop(fx, "Iron Wren - Turbine", "Turbine");
	settle(fx);
	assert_drop(fx, "Iron Wren - Turbine", "waiting asked");
	reason = reason_of(fx, "Iron Wren - Turbine");
	assert_contains(reason, "MusicBrainz lists no official release of that album with sound alone.");
	id = drop_id(fx, "Iron Wren - Turbine");
	title = n(fx, "SELECT id FROM meta_title WHERE provider_id = 'b5000000-0000-4000-8000-000000000001'");
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_ANSWER, title, NULL, NULL, "root", &error));
	g_assert_no_error(error);
	(void)look(fx);
	assert_drop(fx, "Iron Wren - Turbine", "waiting not_in_axis");
	g_assert_true(axis_music_drop_act(fx->music, id, AXIS_MUSIC_DROP_ADD, 0, NULL, NULL, "root", &error));
	g_assert_no_error(error);
	said = run_import(fx, "Iron Wren - Turbine");
	g_assert_true(g_str_has_prefix(said, "blocked music_no_release"));
	assert_contains(said, "MusicBrainz lists no official release of this album with sound alone");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/music/import-folder/files-an-album", Fixture, NULL, test_files_an_album);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/album-complete-already", Fixture, NULL, test_album_complete_already);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/waits-for-answer", Fixture, NULL, test_waits_for_answer);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/asks-before-a-persons-folder", Fixture, NULL,
		test_asks_before_a_persons_folder);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/another-kind", Fixture, NULL, test_another_kind);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/among-artist", Fixture, NULL, test_among_artist);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/only-a-bootleg", Fixture, NULL, test_only_a_bootleg);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/clean-up", Fixture, NULL, test_clean_up);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/clean-up-leaves-other-files", Fixture, NULL,
		test_clean_up_leaves_other_files);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/missing-songs-only", Fixture, NULL, test_missing_songs_only);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/tags-untouched", Fixture, NULL, test_tags_untouched);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/tags-written", Fixture, NULL, test_tags_written);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/not-music", Fixture, NULL, test_not_music);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/several-albums", Fixture, NULL, test_several_albums);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/loose-song", Fixture, NULL, test_loose_song);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/nested-folders", Fixture, NULL, test_nested_folders);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/archive", Fixture, NULL, test_archive);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/still-being-written", Fixture, NULL, test_still_being_written);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/symlink", Fixture, NULL, test_symlink);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/control-characters", Fixture, NULL, test_control_characters);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/leave-it-there", Fixture, NULL, test_leave_it_there);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/no-folder-chosen", Fixture, NULL, test_no_folder_chosen);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/near-drop", Fixture, NULL, test_near_drop);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/near-drop-changes", Fixture, NULL, test_near_drop_changes);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/files-come-while-filing", Fixture, NULL,
		test_files_come_while_filing);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/brings-nothing-new", Fixture, NULL, test_brings_nothing_new);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/answer-forgotten", Fixture, NULL, test_answer_forgotten);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/too-big", Fixture, NULL, test_too_big);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/too-big-unlisted", Fixture, NULL, test_too_big_unlisted);
	AXIS_TEST_ADD_DB_CASE("/music/import-folder/another-import-open", Fixture, NULL, test_another_import_open);
	AXIS_TEST_ADD_DB_CASE("/music/duplicates/two-copies", Fixture, NULL, test_two_copies);
	AXIS_TEST_ADD_DB_CASE("/music/duplicates/own-copy-deleted", Fixture, NULL, test_own_copy_deleted);
	AXIS_TEST_ADD_DB_CASE("/music/duplicates/second-copy-again", Fixture, NULL, test_second_copy_again);
	AXIS_TEST_ADD_DB_CASE("/music/duplicates/keep-both", Fixture, NULL, test_keep_both);
	AXIS_TEST_ADD_DB_CASE("/music/duplicates/removed-stays-removed", Fixture, NULL, test_removed_stays_removed);
	AXIS_TEST_ADD_DB_CASE("/music/duplicates/stops-part-way", Fixture, NULL, test_stops_part_way);
	return g_test_run();
}
