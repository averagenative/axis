/*
 * test-music-import.c - the import of music with a real database, the real
 * ffprobe and files ffmpeg makes (add-music-module, stage 1c): an album's
 * download checked, matched to a release and filed into the Music folder,
 * held for a person, or refused; the names it is filed at; the album's
 * state after it; and the follow-up's part
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (music): A complete album; Another edition; A file that
 * does not decode; A lossless claim over a lossy stream; An image with a
 * cue sheet; An archive; An album with some songs; Every song already;
 * Part of an album; File these songs; Refuse this download; One disc; A
 * name that is taken; An artist's folder that exists; Partly in library is
 * quiet; In library; A chosen release; and the grab of a download removed
 * at its client (task 3.15) and the scheduler's rule (3.16).  And what the
 * review of stage 1c asked for: a run taken up again, a grab set aside by
 * a person, the album's folder with a person's songs in it, an import held
 * whose grab was closed, names taken in other letters or Unicode forms, the
 * cover, two discs, and a refusal and a removal that touch no file of the
 * library.
 *
 * The album is "Copperfen Nights" by Bo Sample from the stand-in
 * MusicBrainz (tests/axis-test-musicbrainz.h): its standard edition of 12
 * tracks (181 to 192 seconds) and its deluxe edition of 15.  Its files are
 * silence made at test time by tests/tools/make-music-album.sh; the tests
 * skip without ffmpeg and ffprobe.  A download is a row of the fake
 * download client's (tests/axis-test-download.h) and a completed grab of
 * the album, made here.  Every name and value is made up.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-library.h"
#include "axis-test-musicbrainz.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta.h"
#include "modules/music/axis-music.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"

#define WAIT 5000
#define PASSWORD AXIS_TEST_DOWNLOAD_PASSWORD
#define RECORDING "e1000000-0000-4000-8000-"
#define FLAC "Bo Sample - Copperfen Nights (2019) [FLAC]"
#define ALBUM_DIR "Bo Sample/Copperfen Nights (2019)"

typedef struct
{
	AxisTestLibrary      *t;
	gchar                *disk;
	gchar                *music_dir;
	gint64                volume_id;
	gint64                root_id;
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
	AxisTestDownloadFake *fake;
	gint64                client;
	gchar                *ffprobe[2];
	gchar                *ffmpeg;
	guint                 downloads_made;
} Fixture;

static AxisModuleInfo meta_stand_in;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *base = NULL;
	AxisMetaTuning tuning;
	AxisDownloadTuning download_tuning;
	AxisProbeTuning probe_tuning;
	AxisDownloadClientSpec spec;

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
	(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "downloads", AXIS_MEDIA_DOWNLOADS);
	fx->music_dir = g_build_filename(fx->disk, "music", NULL);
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
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	memset(&download_tuning, 0, sizeof(download_tuning));
	download_tuning.request_timeout_ms = 1500;
	axis_downloads_set_tuning(fx->downloads, &download_tuning);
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

	fx->fake = axis_test_download_fake_new(PASSWORD);
	/* (Its downloads are in downloads/ of the disk, which it says.) */
	axis_test_download_fake_set_category_dir(fx->fake, "/data/downloads");
	{
		g_autofree gchar *where = g_build_filename(fx->disk, "downloads", NULL);

		axis_test_download_fake_set_data_dir(fx->fake, where);
	}
	base = axis_test_download_fake_base(fx->fake);
	memset(&spec, 0, sizeof(spec));
	spec.name = "Usenet";
	spec.kind = "fixturenzb";
	spec.address = base;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = TRUE;
	spec.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, &fx->client, &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, fx->client, "/data/downloads", fx->volume_id,
		"downloads", &error));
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
	axis_test_download_fake_free(fx->fake);
	axis_meta_unref(fx->meta);
	axis_test_musicbrainz_free(fx->mb);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->ffprobe[0]);
	g_free(fx->ffmpeg);
	g_free(fx->music_dir);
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
query_int(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->t->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

/* Whether the tools are here; the test is skipped otherwise. */
static gboolean
tools(Fixture *fx)
{
	if (fx->ffprobe[0] != NULL && fx->ffmpeg != NULL)
		return TRUE;
	g_test_skip("ffmpeg and ffprobe are needed to make and read audio files");
	return FALSE;
}

/* The deluxe edition's tracks: the standard one's are the first 12. */
static const struct
{
	gint         seconds;
	const gchar *title;
} tracks[] = {
	{ 181, "Copperfen Nights" }, { 182, "Lantern Weather" }, { 183, "The Saltmere Road" },
	{ 184, "A Quiet Orchard" }, { 185, "Harbour Clerk" }, { 186, "Tidewater" }, { 187, "Low Fen Light" },
	{ 188, "Example Bay" }, { 189, "Paper Boats" }, { 190, "The Ledger" }, { 191, "Marrowfield" },
	{ 192, "Last Ferry" }, { 193, "Copperfen Morning" }, { 194, "Placeholder Waltz" }, { 195, "Almanac" }
};

/* The tags the album's files have as MusicBrainz's tagger writes them. */
static const gchar *const tagged[] = {
	"-a", "Bo Sample", "-A", "Copperfen Nights", "-g", AXIS_TEST_MB_B1, "-r", RECORDING, "-y", "2019", NULL
};

/* Tracks @from to @to (from 1) made in @dir by the generator with
 * @options (NULL-terminated, before the directory). */
static void
make_tracks(
	Fixture            *fx,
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

/* The folder of a download of @release on the disk. */
static gchar *
download_dir(
	Fixture     *fx,
	const gchar *release
){
	return g_build_filename(fx->disk, "downloads", release, NULL);
}

/* Copperfen Nights stored from the stand-in, its releases too, and added
 * with the Music folder and the profile "Lossless": the album's id. */
static gint64
copperfen(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;
	AxisMusicAdd add;
	gint64 title;
	gint64 album = 0;

	g_assert_true(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "Copperfen Nights", 0,
		WAIT, &answer, &error));
	g_assert_no_error(error);
	axis_meta_search_answer_clear(&answer);
	title = query_int(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");
	g_assert_cmpint(title, >, 0);
	memset(&add, 0, sizeof(add));
	add.title_id = title;
	add.root_id = fx->root_id;
	add.profile_id = query_int(fx, "SELECT id FROM music_profile WHERE name = 'Lossless'");
	g_assert_true(axis_music_add(fx->music, &add, "root", &album, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fetch_releases(fx->music, title, NULL, &error));
	g_assert_no_error(error);
	return album;
}

/* A completed Usenet download of @release at downloads/@release, held by
 * the fake client, and the album's completed grab of it: the download's
 * id. */
static gint64
download(
	Fixture     *fx,
	gint64       album,
	const gchar *release
){
	g_autofree gchar *ref = g_strdup_printf("music-ref-%u", ++fx->downloads_made);
	g_autofree gchar *client_path = g_strdup_printf("/data/downloads/%s", release);
	g_autofree gchar *id = NULL;
	g_autofree gchar *grab = NULL;

	id = q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, module,"
		" state, size_bytes, done_bytes, client_path, volume_id, rel_path, sent_at, completed_at)"
		" VALUES (%" G_GINT64_FORMAT ", 'Usenet', '%s', 'usenet', 'file', '%s', 'music', 'completed', 1000, 1000,"
		" '%s', %" G_GINT64_FORMAT ", 'downloads/%s', now(), now()) RETURNING id", fx->client, ref, release,
		client_path, fx->volume_id, release);
	g_assert_nonnull(id);
	grab = q(fx, "INSERT INTO music_grab (album_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", '%s', 'usenet', lower('%s'), %s, now(), now()) RETURNING id",
		album, release, release, id);
	g_assert_nonnull(grab);
	axis_test_download_fake_put(fx->fake, ref, release, "axis", NULL, "completed", 1000, 1000, client_path, NULL);
	/* (What was at the place when it completed, as tracking records it.) */
	{
		g_autofree gchar *dir = download_dir(fx, release);
		GStatBuf st;

		if (g_stat(dir, &st) == 0)
			g_free(q(fx, "UPDATE download SET location_inode = %" G_GUINT64_FORMAT " WHERE id = %s RETURNING id",
				(guint64)st.st_ino, id));
	}
	return g_ascii_strtoll(id, NULL, 10);
}

/* The follow-up of music: an import for each completed download, refused
 * ones handed on. */
static void
follow(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisAcquireFollowReport report;

	g_assert_true(axis_music_run_follow(fx->music, &report, &error));
	g_assert_no_error(error);
}

/* The import of download @download, requested by the follow-up. */
static gint64
import_of(
	Fixture *fx,
	gint64   download
){
	g_autofree gchar *id = NULL;

	follow(fx);
	id = q(fx, "SELECT max(id) FROM import WHERE download_id = %" G_GINT64_FORMAT, download);
	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

/* Runs import @import_id: its state, and why. */
static gchar *
run(
	Fixture *fx,
	gint64   import_id
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;
	gchar *said;

	memset(&report, 0, sizeof(report));
	if (!axis_import_run(fx->import, import_id, NULL, &report, &error))
		g_error("the import run failed: %s", error != NULL ? error->message : "?");
	said = q(fx, "SELECT state || ' ' || coalesce(reason, '-') || ': ' || coalesce(reason_text, '') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, import_id);
	g_test_message("import %" G_GINT64_FORMAT ": %s", import_id, said);
	return said;
}

static void
assert_starts(
	const gchar *text,
	const gchar *start
){
	if (text == NULL || !g_str_has_prefix(text, start))
		g_error("\"%s\" does not start \"%s\"", text != NULL ? text : "(null)", start);
}

static void
assert_contains(
	const gchar *text,
	const gchar *part
){
	if (text == NULL || strstr(text, part) == NULL)
		g_error("\"%s\" does not hold \"%s\"", text != NULL ? text : "(null)", part);
}

static void
assert_not_contains(
	const gchar *text,
	const gchar *part
){
	if (text == NULL || strstr(text, part) != NULL)
		g_error("\"%s\" holds \"%s\"", text != NULL ? text : "(null)", part);
}

static AxisAlbumState
state_of(
	Fixture  *fx,
	gint64    album,
	gchar   **reason
){
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_nonnull(facts);
	return axis_album_derive(facts, reason);
}

/* The album's songs in the library, as its page counts them. */
static gint
songs_of(
	Fixture *fx,
	gint64   album
){
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_nonnull(facts);
	return facts->songs;
}

static gboolean
in_music(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);

	return g_file_test(path, G_FILE_TEST_IS_REGULAR);
}

/* The token of import @import_id's question, as the album's page shows it
 * and posts it back. */
static gchar *
question_of(
	Fixture *fx,
	gint64   import_id
){
	g_autofree gchar *reason = q(fx, "SELECT coalesce(reason, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_autofree gchar *text = q(fx, "SELECT coalesce(reason_text, '') FROM import WHERE id = %" G_GINT64_FORMAT,
		import_id);

	return axis_import_question_token(reason, text);
}

/* (Stage 4.)  How the question of filing among a person's own songs
 * begins, and that of the album's folder when it holds their songs. */
#define FOLDER_SAYS "Your library already has songs of this album that Axis did not file, in "
#define FOLDER_HELD "blocked music_folder_songs: " FOLDER_SAYS "1 folder: " ALBUM_DIR " ("

/* Import @import_id's question answered @how ("beside", "own"; NULL for a
 * question of another kind) as the album's page posts it: its state and
 * why once it has run again. */
static gchar *
answer(
	Fixture     *fx,
	gint64       album,
	gint64       import_id,
	const gchar *how
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *question = question_of(fx, import_id);

	g_assert_true(axis_music_file_held(fx->music, album, import_id, question, how, "root", &error));
	g_assert_no_error(error);
	return run(fx, import_id);
}

/* @said is import @import_id held before it files among a person's own
 * songs: answered File these songs beside them, it runs again.  Its state
 * and why then (@said is freed). */
static gchar *
file_beside(
	Fixture *fx,
	gint64   album,
	gint64   import_id,
	gchar   *said
){
	assert_starts(said, "blocked music_folder_");
	g_free(said);
	return answer(fx, album, import_id, "beside");
}

/* That answering import @import_id's question @how is refused, as one the
 * question does not offer. */
static void
assert_answer_refused(
	Fixture     *fx,
	gint64       album,
	gint64       import_id,
	const gchar *how
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *question = question_of(fx, import_id);

	g_assert_false(axis_music_file_held(fx->music, album, import_id, question, how, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
}

/* A file a person puts into the Music folder while an import runs: written
 * when the run first reaches its "folder" step, after it has read the
 * album's folder (a copy of the person's that comes meanwhile). */
static struct
{
	const gchar *paths[3];
	gboolean     done;
} puts_now;

static void
person_puts(const gchar *step)
{
	guint i;

	if (puts_now.done || strcmp(step, "folder") != 0 || puts_now.paths[0] == NULL)
		return;
	puts_now.done = TRUE;
	for (i = 0; i < G_N_ELEMENTS(puts_now.paths) && puts_now.paths[i] != NULL; i++) {
		g_autofree gchar *dir = g_path_get_dirname(puts_now.paths[i]);

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		g_assert_true(g_file_set_contents(puts_now.paths[i], i == 0 ? "a person's own file" :
			"another of the person's files", -1, NULL));
	}
}

static AxisImportHookVerdict
puts_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	(void)import_id;
	(void)file_id;
	(void)data;
	person_puts(step);
	return AXIS_IMPORT_HOOK_GO;
}

/* The person's files at @first and @second (nullable) to be put
 * meanwhile. */
static void
puts_set(
	const gchar *first,
	const gchar *second
){
	memset(&puts_now, 0, sizeof(puts_now));
	puts_now.paths[0] = first;
	puts_now.paths[1] = second;
}

/* The same, by a hook of their own. */
static void
puts_meanwhile(
	Fixture     *fx,
	const gchar *first,
	const gchar *second
){
	puts_set(first, second);
	axis_import_set_hook(fx->import, puts_hook, NULL);
}

/* The contents of @rel under the Music folder, or NULL. */
static gchar *
music_text(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);
	gchar *text = NULL;

	if (!g_file_get_contents(path, &text, NULL, NULL))
		return NULL;
	return text;
}

/* Every file under the Music folder, its path and its size, sorted: what a
 * test compares before and after to see that nothing in it changed. */
static void
list_tree(
	GString     *out,
	const gchar *root,
	const gchar *rel
){
	g_autofree gchar *path = rel[0] != '\0' ? g_build_filename(root, rel, NULL) : g_strdup(root);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	GDir *dir = g_dir_open(path, 0, NULL);
	const gchar *name;
	guint i;

	if (dir == NULL)
		return;
	while ((name = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(names, g_strdup(name));
	g_dir_close(dir);
	g_ptr_array_sort_values(names, (GCompareFunc)g_strcmp0);
	for (i = 0; i < names->len; i++) {
		g_autofree gchar *sub = rel[0] != '\0' ? g_build_filename(rel, g_ptr_array_index(names, i), NULL) :
			g_strdup(g_ptr_array_index(names, i));
		g_autofree gchar *full = g_build_filename(root, sub, NULL);
		GStatBuf st;

		if (g_lstat(full, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			g_string_append_printf(out, "%s/\n", sub);
			list_tree(out, root, sub);
		} else {
			g_string_append_printf(out, "%s %" G_GINT64_FORMAT " %" G_GUINT64_FORMAT "\n", sub, (gint64)st.st_size,
				(guint64)st.st_ino);
		}
	}
}

static gchar *
music_tree(Fixture *fx)
{
	GString *out = g_string_new(NULL);

	list_tree(out, fx->music_dir, "");
	return g_string_free(out, FALSE);
}

/* A download of the album's tracks @from to @to with @options, imported: the
 * import's state and why. */
static gchar *
import_tracks(
	Fixture            *fx,
	gint64              album,
	const gchar        *release,
	const gchar *const *options,
	guint               from,
	guint               to,
	gint64             *import_id
){
	g_autofree gchar *dir = download_dir(fx, release);
	gint64 id;

	make_tracks(fx, dir, options, from, to);
	id = import_of(fx, download(fx, album, release));
	if (import_id != NULL)
		*import_id = id;
	return run(fx, id);
}

/* ── Filed (3.20, 3.21, 3.32, 3.39) ─────────────────────────────── */

/*
 * Spec (music): A complete album; One disc; In library.  Twelve FLAC files
 * with the tagger's tags are matched to the standard edition and filed at
 * "Bo Sample/Copperfen Nights (2019)/NN - Title.flac"; the album records
 * each song and the release, its folder and its artist's, is In library,
 * and its grab is closed as imported.  The history says what matched.
 */
static void
test_complete(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *matched = NULL;
	g_autofree gchar *record = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/12 - Last Ferry.flac"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE format = 'FLAC' AND codec = 'flac'"
		" AND track_id IS NOT NULL AND tags = 'pending' AND came = 'import'"), ==, 12);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_cmpint(state_of(fx, album, &reason), ==, AXIS_ALBUM_IN_LIBRARY);
	matched = q(fx, "SELECT r.mbid FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id"
		" WHERE a.id = %" G_GINT64_FORMAT, album);
	g_assert_cmpstr(matched, ==, AXIS_TEST_MB_C1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE folder IS NOT NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_artist_folder"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE close_reason = 'imported'"), ==, 1);
	record = q(fx, "SELECT string_agg(text, ' | ' ORDER BY id) FROM music_event WHERE album_id = %" G_GINT64_FORMAT
		" AND kind = 'imported'", album);
	assert_contains(record, "Matched to the release of 2019 on CD (12 tracks)");
	assert_contains(record, "every track within a second");
	/* Nothing waits for a person. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state = 'blocked'"), ==, 0);
}

/*
 * Spec (music): A stale recording id.  Twelve FLAC files with the tagger's
 * tags, one of which (track 5) carries a recording id that MusicBrainz no
 * longer gives its track, every title, number and length its track's: the
 * id is left out of that file's distance, so the download is filed as a
 * complete album, and nothing waits for a person.  (Before, that file's
 * distance was 10 of 16, over 0.40, and the download was held.)
 */
static void
test_stale_recording(Fixture *fx, gconstpointer data)
{
	static const gchar *const stale[] = {
		"-a", "Bo Sample", "-A", "Copperfen Nights", "-g", AXIS_TEST_MB_B1, "-r", "e1999999-0000-4000-8000-", "-y",
		"2019", NULL
	};
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *matched = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 4);
	make_tracks(fx, dir, stale, 5, 5);
	make_tracks(fx, dir, tagged, 6, 12);
	said = run(fx, import_of(fx, download(fx, album, FLAC)));
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/05 - Harbour Clerk.flac"));
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);
	matched = q(fx, "SELECT r.mbid FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id"
		" WHERE a.id = %" G_GINT64_FORMAT, album);
	g_assert_cmpstr(matched, ==, AXIS_TEST_MB_C1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state = 'blocked'"), ==, 0);
}

/*
 * Spec (music): Another edition.  Fifteen files are the deluxe edition's:
 * all are filed, and the album's songs are counted against it.
 */
static void
test_other_edition(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *matched = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, "Bo Sample - Copperfen Nights (2019) [Deluxe] [FLAC]", tagged, 1, 15, NULL);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/15 - Almanac.flac"));
	matched = q(fx, "SELECT r.mbid FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id");
	g_assert_cmpstr(matched, ==, AXIS_TEST_MB_C2);
	g_assert_cmpint(songs_of(fx, album), ==, 15);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);
}

/* ── Refused (3.22 to 3.25) ─────────────────────────────────────── */

/* The download of @release was refused with @words: nothing filed, the
 * grab closed, the release on the album's blocklist, the download asked
 * to go with its files, and the album searched again. */
static void
assert_refused(
	Fixture     *fx,
	gint64       album,
	const gchar *said,
	const gchar *words
){
	g_autofree gchar *blocked = NULL;

	assert_starts(said, "dismissed refused: Refused: ");
	assert_contains(said, words);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	follow(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE close_reason = 'not_imported'"), ==, 1);
	blocked = q(fx, "SELECT reason || ': ' || coalesce(reason_text, '') FROM music_blocklist WHERE album_id = %"
		G_GINT64_FORMAT, album);
	assert_starts(blocked, "refused: ");
	assert_contains(blocked, words);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE removal IS NOT NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 1);
	/* No notice: a refusal waits for nobody. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state = 'blocked'"), ==, 0);
	g_assert_cmpint(state_of(fx, album, NULL), !=, AXIS_ALBUM_WAITING);
}

/* Spec (music): A file that does not decode. */
static void
test_does_not_decode(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *bad = g_build_filename(dir, "05 - Harbour Clerk.flac", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_tracks(fx, dir, tagged, 1, 12);
	g_assert_true(g_file_set_contents(bad, "fLaC but nothing after it", -1, &error));
	said = run(fx, import_of(fx, download(fx, album, FLAC)));
	assert_refused(fx, album, said, "05 - Harbour Clerk.flac does not decode");
}

/* Spec (music): A lossless claim over a lossy stream. */
static void
test_lossless_claim(Fixture *fx, gconstpointer data)
{
	static const gchar *const mp3_as_flac[] = { "-f", "mp3", "-e", "flac", "-a", "Bo Sample", "-A",
		"Copperfen Nights", NULL };
	g_autofree gchar *said = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, mp3_as_flac, 1, 12, NULL);
	assert_refused(fx, album, said, "is named as lossless, and holds MP3, which is lossy");
}

/* Spec (music): An image with a cue sheet. */
static void
test_cue_image(Fixture *fx, gconstpointer data)
{
	static const gchar *const plain[] = { "-n", NULL };
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *cue = g_build_filename(dir, "Copperfen Nights.cue", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_tracks(fx, dir, plain, 1, 1);
	g_assert_true(g_file_set_contents(cue, "FILE \"01 - Copperfen Nights.flac\" WAVE\n  TRACK 01 AUDIO\n", -1, &error));
	said = run(fx, import_of(fx, download(fx, album, FLAC)));
	assert_refused(fx, album, said, "one long file with a cue sheet");
}

/* Spec (music): An archive. */
static void
test_archive(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *zip = g_build_filename(dir, "Copperfen Nights.zip", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(zip, "PK not really an archive", -1, &error));
	said = run(fx, import_of(fx, download(fx, album, FLAC)));
	assert_refused(fx, album, said, "inside an archive (Copperfen Nights.zip)");
}

/*
 * The format profile, at the import as at the grab: "MP3 for players" takes
 * MP3 at 140 kbit/s and more (its lowest format, MP3 V2), so MP3 at 64
 * kbit/s is refused, by its bit rate and not by its family.
 */
static void
test_profile_bitrate(Fixture *fx, gconstpointer data)
{
	static const gchar *const low[] = {
		"-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", "-g", AXIS_TEST_MB_B1, "-y", "2019", NULL
	};
	g_autofree gchar *said = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 for players')");
	said = import_tracks(fx, album, "Bo Sample - Copperfen Nights (2019) [MP3]", low, 1, 12, NULL);
	assert_refused(fx, album, said, "Its files are MP3 at 64 kbit/s, less than the 140 kbit/s it takes of MP3,"
		" which the format profile MP3 for players does not take.");
}

/*
 * A person's Grab it anyway (the grab's set_aside): what the person set
 * aside at the grab stays set aside at the import.  FLAC for an album whose
 * profile is "MP3 for players" is filed, and its release is not put on the
 * blocklist; a file that does not decode is still refused, which nobody
 * can set aside.
 */
static void
test_set_aside(Fixture *fx, gconstpointer data)
{
	const gchar *release = "Bo Sample - Copperfen Nights (2019) [FLAC] [Anyway]";
	g_autofree gchar *said = NULL;
	g_autofree gchar *grab = NULL;
	gint64 album;
	gint64 download_id;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 for players')");
	{
		g_autofree gchar *dir = download_dir(fx, release);

		make_tracks(fx, dir, tagged, 1, 12);
	}
	download_id = download(fx, album, release);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET set_aside = 'anyway', manual = true, grabbed_by = 'root'");
	said = run(fx, import_of(fx, download_id));
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	follow(fx);
	grab = q(fx, "SELECT close_reason FROM music_grab");
	g_assert_cmpstr(grab, ==, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 0);
}

static void
test_set_aside_still_refuses(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *bad = g_build_filename(dir, "05 - Harbour Clerk.flac", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;
	gint64 download_id;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_tracks(fx, dir, tagged, 1, 12);
	g_assert_true(g_file_set_contents(bad, "fLaC but nothing after it", -1, &error));
	download_id = download(fx, album, FLAC);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET set_aside = 'hand', manual = true, grabbed_by = 'root'");
	said = run(fx, import_of(fx, download_id));
	assert_starts(said, "dismissed refused: Refused: 05 - Harbour Clerk.flac does not decode");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	/* (Its release goes on the blocklist; a release chosen by hand is not
	 * followed by a search of Axis's own.) */
	follow(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE close_reason = 'not_imported'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 1);
	g_assert_cmpint(state_of(fx, album, NULL), !=, AXIS_ALBUM_WAITING);
}

/*
 * A release of two discs: each disc's songs in a folder of its own ("Disc 1",
 * "Disc 2") under the album's folder, which the album records.
 */
static void
test_two_discs(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *folder = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET media_count = 2 WHERE mbid = '" AXIS_TEST_MB_C1 "'");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_medium m SET track_count = 6 FROM meta_music_release r"
		" WHERE r.mbid = '" AXIS_TEST_MB_C1 "' AND m.release_id = r.id");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_medium (release_id, position, format, track_count)"
		" SELECT id, 2, 'CD', 6 FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C1 "'");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET medium = 2, position = t.position - 6"
		" FROM meta_music_release r WHERE r.mbid = '" AXIS_TEST_MB_C1 "' AND t.release_id = r.id AND t.position > 6");
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/Disc 1/01 - Copperfen Nights.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/Disc 1/06 - Tidewater.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/Disc 2/01 - Low Fen Light.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/Disc 2/06 - Last Ferry.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	folder = q(fx, "SELECT folder FROM music_album WHERE id = %" G_GINT64_FORMAT, album);
	g_assert_cmpstr(folder, ==, ALBUM_DIR);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);
}

/* ── The cover (3.34) ───────────────────────────────────────────── */

/* The album's front cover as the stand-in's artwork: a tiny made-up JPEG. */
static void
put_cover(Fixture *fx)
{
	static const guint8 jpeg[] = { 0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
		0xff, 0xd9 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *hash = g_compute_checksum_for_data(G_CHECKSUM_SHA256, jpeg, sizeof(jpeg));
	g_autofree gchar *path = g_build_filename(fx->t->dir, "data", "artwork", hash, NULL);
	g_autofree gchar *sql = NULL;

	g_assert_true(g_file_set_contents(path, (const gchar *)jpeg, sizeof(jpeg), &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET poster_ref = '/test/front.jpg' WHERE provider_id = '"
		AXIS_TEST_MB_B1 "'");
	sql = g_strdup_printf("INSERT INTO meta_artwork (provider, source_ref, size, sha256, content_type, bytes, width,"
		" height, fetched_at, last_used_at) SELECT provider, '/test/front.jpg', 'poster', '%s', 'image/jpeg', %u,"
		" 1, 1, now(), now() FROM meta_title WHERE provider_id = '" AXIS_TEST_MB_B1 "'", hash, (guint)sizeof(jpeg));
	axis_test_db_exec(fx->t->db, sql);
}

/* No cover in the album's folder: cover.jpg is written, and no temporary
 * name is left. */
static void
test_cover_written(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *tree = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	put_cover(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/cover.jpg"));
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
}

/* No cover known: none is written. */
static void
test_cover_none(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_false(in_music(fx, ALBUM_DIR "/cover.jpg"));
}

/* A cover the person has stays as it is, whatever its case or name
 * (cover.jpg, Cover.jpg, folder.png): no second one is written beside it. */
static void
cover_kept(
	Fixture     *fx,
	const gchar *theirs
){
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *cover = g_build_filename(folder, theirs, NULL);
	g_autofree gchar *rel = g_build_filename(ALBUM_DIR, theirs, NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *now = NULL;
	g_autoptr(GError) error = NULL;
	gint64 album;

	if (!tools(fx))
		return;
	album = copperfen(fx);
	put_cover(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	g_assert_true(g_file_set_contents(cover, "the person's cover", -1, &error));
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	now = music_text(fx, rel);
	g_assert_cmpstr(now, ==, "the person's cover");
	if (strcmp(theirs, "cover.jpg") != 0)
		g_assert_false(in_music(fx, ALBUM_DIR "/cover.jpg"));
}

static void
test_cover_kept(Fixture *fx, gconstpointer data)
{
	(void)data;
	cover_kept(fx, "cover.jpg");
}

static void
test_cover_kept_case(Fixture *fx, gconstpointer data)
{
	(void)data;
	cover_kept(fx, "Cover.jpg");
}

static void
test_cover_kept_folder(Fixture *fx, gconstpointer data)
{
	(void)data;
	cover_kept(fx, "folder.png");
}

/* A temporary name of the cover an earlier run of the import left (it
 * stopped between writing it and naming it): removed, and cover.jpg
 * written. */
static void
test_cover_temp_left(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *temp = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;
	gint64 import_id;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	put_cover(fx);
	make_tracks(fx, dir, tagged, 1, 12);
	import_id = import_of(fx, download(fx, album, FLAC));
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	temp = g_strdup_printf("%s/.axis-partial-1%019" G_GINT64_FORMAT, folder, import_id);
	g_assert_true(g_file_set_contents(temp, "half a cover", -1, &error));
	said = run(fx, import_id);
	assert_starts(said, "imported");
	g_assert_false(g_file_test(temp, G_FILE_TEST_EXISTS));
	g_assert_true(in_music(fx, ALBUM_DIR "/cover.jpg"));
}

/* ── Held (3.26 to 3.30, 3.38, 3.40) ────────────────────────────── */

/*
 * Spec (music): Part of an album; File these songs; An album with some
 * songs; Partly in library is quiet.  A download of 9 of the 12 songs is
 * held: the album is Waiting for you, and the import asks.  File these
 * songs files the 9.  A later download of all 12 files only the 3 it
 * lacks, and leaves the 9 it has with the download: no file is replaced.
 * Switched off with 9 songs, the album is Partly in library, which waits
 * for nobody.
 */
static void
test_part_then_rest(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *again = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *question = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 9, &import_id);
	assert_starts(said, "blocked music_part: The download brings 9 of the 12 songs Copperfen Nights lacks.");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	g_assert_cmpint(state_of(fx, album, &reason), ==, AXIS_ALBUM_WAITING);
	assert_contains(reason, "its import waits for you");
	/* (It stays held: the grab is open, and no search starts.) */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 1);

	question = question_of(fx, import_id);
	g_assert_false(axis_music_file_held(fx->music, album, import_id + 1, question, NULL, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	/* A yes to another question (the page was older) answers nothing. */
	g_assert_false(axis_music_file_held(fx->music, album, import_id, "0123456789abcdef0123456789abcdef", NULL, "root",
		&error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state = 'blocked'"
		" AND coalesce(cardinality(override_codes), 0) = 0"), ==, 1);
	g_assert_true(axis_music_file_held(fx->music, album, import_id, question, NULL, "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 9);
	g_assert_true(in_music(fx, ALBUM_DIR "/09 - Paper Boats.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/10 - The Ledger.flac"));
	g_assert_cmpint(songs_of(fx, album), ==, 9);
	g_free(reason);
	reason = NULL;
	g_assert_cmpint(state_of(fx, album, &reason), ==, AXIS_ALBUM_WANTED);
	assert_contains(reason, "It has 9 of its 12 songs; Axis is to get the other 3.");

	/* All twelve: only the 3 it lacks are filed. */
	first = g_build_filename(fx->music_dir, ALBUM_DIR, "01 - Copperfen Nights.flac", NULL);
	before = q(fx, "SELECT string_agg(file_id::text || ':' || coalesce(sha256, ''), ',' ORDER BY file_id)"
		" FROM music_file");
	again = import_tracks(fx, album, "Bo Sample - Copperfen Nights (2019) [FLAC] [Second]", tagged, 1, 12, NULL);
	assert_starts(again, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 12);
	g_assert_true(in_music(fx, ALBUM_DIR "/12 - Last Ferry.flac"));
	after = q(fx, "SELECT string_agg(file_id::text || ':' || coalesce(sha256, ''), ',' ORDER BY file_id)"
		" FROM music_file WHERE file_id IN (SELECT file_id FROM music_file ORDER BY file_id LIMIT 9)");
	g_assert_cmpstr(before, ==, after);
	/* (Moved out are only the files filed: a song the album had stays with
	 * the download, which its client then removes with its data as after any
	 * import of Usenet; the library's file is the first download's.) */
	g_assert_true(g_file_test(first, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE import_id = (SELECT max(id) FROM import)"
		" AND kind = 'audio' AND NOT accepted AND reasons @> '[{\"c\": \"album_has\"}]'"), ==, 9);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE import_id = (SELECT max(id) FROM import)"
		" AND kind = 'audio' AND accepted AND role = 'track'"), ==, 3);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);

	/* Partly in library is quiet: switched off with 9 songs. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file WHERE file_id IN (SELECT file_id FROM music_file"
		" ORDER BY file_id DESC LIMIT 3)");
	g_assert_true(axis_music_set_switch(fx->music, album, FALSE, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_PARTLY);
}

/*
 * Spec (music): Refuse this download.  A held download refused by a
 * person: its release goes on the album's blocklist, the download is
 * deleted with its files, the grab closed, and the album searched again;
 * nothing is filed.
 */
static void
test_refuse_held(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportDeletePreview) preview = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	AxisImportDeleteOutcome outcome;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 9, &import_id);
	assert_starts(said, "blocked music_part:");
	g_assert_true(axis_import_delete_preview(fx->import, import_id, &preview, &error));
	g_assert_no_error(error);
	g_assert_true(preview->allowed);
	g_assert_true(axis_import_delete_download(fx->import, import_id, preview->digest, TRUE, "root", &outcome, &error));
	g_assert_no_error(error);
	/* (Its client removes it with its data: deleted, or gone by the time
	 * Axis looks.) */
	g_assert_cmpint(outcome, !=, AXIS_IMPORT_DELETE_LEFT);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 1);
	g_assert_cmpint(state_of(fx, album, NULL), !=, AXIS_ALBUM_WAITING);
	{
		g_autofree gchar *dir = download_dir(fx, FLAC);

		g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
	}
}

/*
 * Spec (music): A chosen release.  With the deluxe edition chosen, the 12
 * files of the standard one are matched against it alone: 12 of its 15
 * songs, held.
 */
static void
test_chosen_release_only(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;
	gint64 deluxe;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	deluxe = query_int(fx, "SELECT id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "'");
	g_assert_true(axis_music_choose_release(fx->music, album, deluxe, "root", &error));
	g_assert_no_error(error);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "blocked music_part: The download brings 12 of the 15 songs Copperfen Nights lacks.");
}

/*
 * Spec (music): Every song already.  A second download of an album that has
 * every song files nothing: the import is closed (dismissed, nothing
 * wanted), its grab is closed, its release is not put on the blocklist, the
 * download is left with its client, and no file is replaced.  Nothing waits
 * for a person.  When the album lacks songs again later (the person chose
 * the deluxe edition), the next download's import runs: the closed one does
 * not keep it waiting.
 */
static void
test_every_song_already(Fixture *fx, gconstpointer data)
{
	const gchar *second = "Bo Sample - Copperfen Nights (2019) [FLAC] [Again]";
	g_autofree gchar *second_dir = download_dir(fx, second);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *third = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 album;
	gint64 deluxe;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	before = q(fx, "SELECT string_agg(file_id::text, ',' ORDER BY file_id) FROM music_file");
	again = import_tracks(fx, album, second, tagged, 1, 12, NULL);
	assert_starts(again, "dismissed nothing_wanted: Nothing filed: Copperfen Nights has every song of this download"
		" already");
	assert_contains(again, "The download was left with its client, and its release is not put on the blocklist.");
	after = q(fx, "SELECT string_agg(file_id::text, ',' ORDER BY file_id) FROM music_file");
	g_assert_cmpstr(before, ==, after);
	follow(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE removal IS NOT NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 0);
	g_assert_true(g_file_test(second_dir, G_FILE_TEST_IS_DIR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE state IN ('blocked', 'waiting')"), ==, 0);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);

	/* The album lacks 3 songs again: the next download is imported. */
	deluxe = query_int(fx, "SELECT id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "'");
	g_assert_true(axis_music_choose_release(fx->music, album, deluxe, "root", &error));
	g_assert_no_error(error);
	third = import_tracks(fx, album, "Bo Sample - Copperfen Nights (2019) [Deluxe] [FLAC]", tagged, 1, 15, NULL);
	assert_starts(third, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 15);
	g_assert_true(in_music(fx, ALBUM_DIR "/15 - Almanac.flac"));
}

/*
 * An import held for a person whose grab was closed since (here by hand, as
 * a removal at the client or a person would): nothing waits for it any
 * more, so the follow-up closes it, saying why, and the album's next
 * download is imported and does not wait behind it.
 */
static void
test_held_grab_closed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *closed = NULL;
	g_autofree gchar *next = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 9, &import_id);
	assert_starts(said, "blocked music_part:");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'removed',"
		" close_text = 'The download was removed at its client.'");
	follow(fx);
	closed = q(fx, "SELECT state || ' ' || reason || ': ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT,
		import_id);
	assert_starts(closed, "dismissed grab_closed: Its grab was closed (The download was removed at its client), so"
		" nothing waits for this import any more");
	assert_contains(closed, "its release is not put on the blocklist");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 0);
	g_assert_cmpint(state_of(fx, album, NULL), !=, AXIS_ALBUM_WAITING);
	next = import_tracks(fx, album, "Bo Sample - Copperfen Nights (2019) [FLAC] [Next]", tagged, 1, 12, NULL);
	assert_starts(next, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/* ── Names and folders (3.35, 3.36) ─────────────────────────────── */

/*
 * Spec (music): A name that is taken.  A file a person puts at the name of
 * track 3 while the import runs stays as it is; the other 11 are filed
 * (moved out of the Usenet download), and the import waits to try the one
 * again.  Tried again while the file is there, it is held (stage 4: a song
 * in the album's folder that Axis has not read), files nothing, and
 * neither refuses the download nor puts its release on the blocklist.
 * Once the name is free, the next try files the twelfth.
 */
static void
test_name_taken(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *theirs = g_build_filename(folder, "03 - The Saltmere Road.flac", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *last = NULL;
	g_autofree gchar *now = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	puts_meanwhile(fx, theirs, NULL);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	axis_import_set_hook(fx->import, NULL, NULL);
	/* (Tried again later, as any file that could not be placed, and then
	 * partly done.) */
	assert_starts(said, "waiting place_failed: 11 of 12 files are in the library");
	assert_contains(said, "Axis does not replace it");
	g_assert_true(g_file_get_contents(theirs, &now, NULL, &error));
	g_assert_cmpstr(now, ==, "a person's own file");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 11);
	g_assert_cmpint(songs_of(fx, album), ==, 11);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE source_state = 'moved'"), ==, 11);

	/* Tried again, the name still taken: the file is a song in the album's
	 * folder that Axis has not read, so nothing is filed. */
	again = run(fx, import_id);
	assert_starts(again, "blocked music_folder_unread: Your library already has a folder for this album with songs"
		" Axis has not read yet: " ALBUM_DIR " (03 - The Saltmere Road.flac).");
	g_free(now);
	now = NULL;
	g_assert_true(g_file_get_contents(theirs, &now, NULL, &error));
	g_assert_cmpstr(now, ==, "a person's own file");
	follow(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 11);

	/* The person moved their file away: the twelfth is filed. */
	g_assert_cmpint(g_unlink(theirs), ==, 0);
	g_assert_true(axis_music_retry_held(fx->music, album, import_id, "root", &error));
	g_assert_no_error(error);
	last = run(fx, import_id);
	assert_starts(last, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 12);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_true(in_music(fx, ALBUM_DIR "/03 - The Saltmere Road.flac"));
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 0);
}

/*
 * A run taken up again that refuses what is left (here the album's profile
 * was changed between the runs, so it no longer takes FLAC): the 11 songs
 * it filed stay, and the import ends partly imported, with its grab closed
 * as imported; the release is not put on the blocklist and the download is
 * not deleted.  And should an import of a download that filed songs ever be
 * dismissed as refused (an older row, a hand), the follow-up neither puts
 * its release on the blocklist nor asks its client to delete it.
 */
static void
test_resumed_refusal(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *theirs = g_build_filename(folder, "03 - The Saltmere Road.flac", NULL);
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *grab = NULL;
	g_autofree gchar *tree = NULL;
	g_autofree gchar *tree_after = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	(void)folder;
	puts_meanwhile(fx, theirs, NULL);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	axis_import_set_hook(fx->import, NULL, NULL);
	assert_starts(said, "waiting place_failed: 11 of 12 files are in the library");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'MP3 for players')");
	again = run(fx, import_id);
	assert_starts(again, "partial partly_imported: Partly imported: 11 songs of this download are in the library.");
	assert_contains(again, "Its files are FLAC, which the format profile MP3 for players does not take.");
	assert_contains(again, "its release is not put on the blocklist");
	follow(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE removal IS NOT NULL"), ==, 0);
	grab = q(fx, "SELECT close_reason FROM music_grab");
	g_assert_cmpstr(grab, ==, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 11);
	g_assert_true(g_file_test(dir, G_FILE_TEST_IS_DIR));

	/* A refused import of a download that filed songs, its grab open. */
	tree = music_tree(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = NULL, close_reason = NULL, close_text = NULL");
	axis_test_db_exec(fx->t->db, "UPDATE import SET state = 'dismissed', reason = 'refused',"
		" reason_text = 'Refused: made up for the test.'");
	follow(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE removal IS NOT NULL"), ==, 0);
	grab = (g_free(grab), q(fx, "SELECT close_reason || ': ' || close_text FROM music_grab"));
	assert_starts(grab, "not_imported: Its import refused the rest of it; files of it are in the library");
	g_assert_true(g_file_test(dir, G_FILE_TEST_IS_DIR));
	tree_after = music_tree(fx);
	g_assert_cmpstr(tree, ==, tree_after);
}

/*
 * A name taken in other letters ("03 - THE SALTMERE ROAD.flac") or in
 * another Unicode form (the title with a precomposed letter, the person's
 * file with a combining accent), the person's files put while the import
 * runs: neither song is filed beside the person's file, which would look
 * like the same name; both wait to be tried again, and the person's files
 * stay as they are.
 */
static void
test_name_taken_folded(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *upper = g_build_filename(folder, "03 - THE SALTMERE ROAD.flac", NULL);
	/* "A Quiet Orch" + "a" + a combining acute + "rd": the NFD form. */
	g_autofree gchar *decomposed = g_build_filename(folder, "04 - A Quiet Orcha\xcc\x81rd.flac", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *now = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	/* (The release's title of track 4 with a precomposed a-acute.) */
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = 'A Quiet Orch\xc3\xa1rd'"
		" FROM meta_music_release r WHERE r.mbid IN ('" AXIS_TEST_MB_C1 "', '" AXIS_TEST_MB_C2 "')"
		" AND t.release_id = r.id AND t.position = 4");
	(void)folder;
	puts_meanwhile(fx, upper, decomposed);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	if (g_str_has_prefix(said, "blocked music_near")) {
		g_free(said);
		said = answer(fx, album, import_id, NULL);
	}
	axis_import_set_hook(fx->import, NULL, NULL);
	assert_starts(said, "waiting place_failed: 10 of 12 files are in the library");
	assert_contains(said, "the same name in other letters or another Unicode form");
	g_assert_false(in_music(fx, ALBUM_DIR "/03 - The Saltmere Road.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/04 - A Quiet Orch\xc3\xa1rd.flac"));
	g_assert_true(g_file_get_contents(upper, &now, NULL, &error));
	g_assert_cmpstr(now, ==, "a person's own file");
	g_free(now);
	now = NULL;
	g_assert_true(g_file_get_contents(decomposed, &now, NULL, &error));
	g_assert_cmpstr(now, ==, "another of the person's files");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 10);
}

/*
 * (Stage 4, spec (import): A folder named otherwise.)  A folder of the
 * Music folder that is not the album's by its name, "Bo Sample/Old Rips/
 * Copperfen", holds the person's files of the album, which recognition
 * found and has not linked: the folder waits for a person with the album
 * among its answers, and then has not been looked at yet but its tags name
 * the album.  Either way the import asks before it files, naming that
 * folder, and touches nothing; a folder recognized as another album does
 * not hold it.
 */
static void
test_recognized_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, "Bo Sample", "Old Rips", "Copperfen", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *title = NULL;
	AxisScanResult *scan;
	gint64 album;
	gint64 import_id = 0;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	for (i = 0; i < 9; i++) {
		g_autofree gchar *name = g_strdup_printf("%s/track%02u.flac", folder, i + 1);

		g_assert_true(g_file_set_contents(name, "the person's own rip", -1, &error));
	}
	scan = axis_test_library_scan(fx->t, fx->root_id);
	axis_scan_result_free(scan);
	title = q(fx, "SELECT title_id FROM music_album WHERE id = %" G_GINT64_FORMAT, album);
	/* As recognition leaves it: waiting, the album one of its answers. */
	g_free(q(fx, "INSERT INTO music_disk_unit (root_id, kind, path, shown, files, file_ids, stamp, files_read, state,"
		" code, candidates) SELECT %" G_GINT64_FORMAT ", 'album', 'Bo Sample/Old Rips/Copperfen',"
		" 'Bo Sample/Old Rips/Copperfen', count(*), array_agg(id), repeat('0', 64), true, 'asked', 'near',"
		" ARRAY[%s::bigint] FROM library_file WHERE rel_path LIKE 'Bo Sample/Old Rips/Copperfen/%%' RETURNING id",
		fx->root_id, title));
	before = music_tree(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	/* (Its files' names give their numbers: the nine are the album's first
	 * nine, which are skipped.) */
	assert_starts(said, "blocked music_folder_either: " FOLDER_SAYS "1 folder: Bo Sample/Old Rips/Copperfen (9 of its"
		" songs). Axis has not touched them. Of this download, Axis skips the 9 songs you have already (Copperfen"
		" Nights, Lantern Weather,");
	assert_contains(said, "and files the 3 songs the album lacks (The Ledger, Marrowfield and Last Ferry). File these"
		" songs beside them puts those songs into your folder Bo Sample/Old Rips/Copperfen, at the names the naming"
		" setting gives them. File the album in its own folder puts those songs into the album's own folder, "
		ALBUM_DIR ", which Axis makes when it is not there, and leaves your folders as they are.");
	{
		g_autofree gchar *after = music_tree(fx);

		g_assert_cmpstr(before, ==, after);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);

	/* Not looked at yet, its tags naming the album: held the same. */
	g_free(q(fx, "UPDATE music_disk_unit SET state = 'pending', code = NULL, candidates = '{}',"
		" read_artist = 'Bo Sample', read_album = 'Copperfen Nights' RETURNING id"));
	g_assert_true(axis_music_retry_held(fx->music, album, import_id, "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "blocked music_folder_either: " FOLDER_SAYS "1 folder: Bo Sample/Old Rips/Copperfen (9 of its"
		" songs).");

	/* Of another title: not this album's, and the import files the
	 * songs. */
	g_free(q(fx, "UPDATE music_disk_unit SET read_album = 'Tidewater Almanac' RETURNING id"));
	g_assert_true(axis_music_retry_held(fx->music, album, import_id, "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * The album's folder exists in the library, with the person's own songs of
 * it at their own names, which Axis did not file (no song of it is the
 * album's): the import is held and touches nothing, and says which folder
 * it files into and which songs it skips.  File these songs beside them
 * files the download's other songs there, at the names Axis gives, and no
 * second copy of the person's two; theirs stay as they are.  (Review of
 * pull request 207, rule 4.)
 */
static void
test_folder_with_songs(Fixture *fx, gconstpointer data)
{
	static const guint kept[] = { 3, 7 };
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *question = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *reason = NULL;
	AxisScanResult *scan;
	gint64 album;
	gint64 import_id = 0;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	for (i = 0; i < G_N_ELEMENTS(kept); i++) {
		g_autofree gchar *name = g_strdup_printf("%s/%02u. %s.flac", folder, kept[i], tracks[kept[i] - 1].title);

		g_assert_true(g_file_set_contents(name, "the person's own rip", -1, &error));
	}
	scan = axis_test_library_scan(fx->t, fx->root_id);
	axis_scan_result_free(scan);
	before = music_tree(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, FOLDER_HELD "2 of its songs). Axis has not touched them. Of this download, Axis skips the 2"
		" songs you have already (The Saltmere Road and Low Fen Light) and files the 10 songs the album lacks"
		" (Copperfen Nights, Lantern Weather, A Quiet Orchard, Harbour Clerk, Tidewater, Example Bay, Paper Boats, The"
		" Ledger, Marrowfield and Last Ferry). File these songs beside them puts those songs into your folder "
		ALBUM_DIR ", at the names the naming setting gives them. To make your songs the album's, say which album"
		" their folder is on Music on disk.");
	/* (The folder Axis would make is the person's: only the one answer.) */
	assert_answer_refused(fx, album, import_id, "own");
	{
		g_autofree gchar *after = music_tree(fx);

		g_assert_cmpstr(before, ==, after);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	g_assert_cmpint(state_of(fx, album, &reason), ==, AXIS_ALBUM_WAITING);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 1);

	question = question_of(fx, import_id);
	g_assert_true(axis_music_file_held(fx->music, album, import_id, question, "beside", "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "imported");
	assert_contains(said, "Filed beside your songs in " ALBUM_DIR ", as a person said. Skipped, as your folders have"
		" them: The Saltmere Road and Low Fen Light.");
	g_assert_cmpint(songs_of(fx, album), ==, 10);
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/12 - Last Ferry.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/03 - The Saltmere Road.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/07 - Low Fen Light.flac"));
	for (i = 0; i < G_N_ELEMENTS(kept); i++) {
		g_autofree gchar *rel = g_strdup_printf("%s/%02u. %s.flac", ALBUM_DIR, kept[i], tracks[kept[i] - 1].title);
		g_autofree gchar *now = music_text(fx, rel);

		g_assert_cmpstr(now, ==, "the person's own rip");
	}
}

/* The person's folder has every song of the download: held all the same,
 * saying so (the album is not looked for again and again), with no answer
 * that files: the person says which album the songs are, or refuses the
 * download. */
static void
test_folder_with_every_song(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	AxisScanResult *scan;
	gint64 album;
	gint64 import_id = 0;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	for (i = 0; i < 12; i++) {
		g_autofree gchar *name = g_strdup_printf("%s/%02u. %s.flac", folder, i + 1, tracks[i].title);

		g_assert_true(g_file_set_contents(name, "the person's own rip", -1, &error));
	}
	scan = axis_test_library_scan(fx->t, fx->root_id);
	axis_scan_result_free(scan);
	before = music_tree(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "blocked music_folder_has: " FOLDER_SAYS "1 folder: " ALBUM_DIR " (12 of its songs). Axis has"
		" not touched them. Of this download, Axis skips the 12 songs you have already (Copperfen Nights, Lantern"
		" Weather,");
	assert_contains(said, ": it files nothing. To make your songs the album's, say which album their folder is on Music"
		" on disk.");
	{
		g_autofree gchar *question = question_of(fx, import_id);

		g_assert_false(axis_music_file_held(fx->music, album, import_id, question, NULL, "root", &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
		g_clear_error(&error);
	}
	assert_answer_refused(fx, album, import_id, "beside");
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "blocked music_folder_has");
	after = music_tree(fx);
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/* One run of recognition (stage 4), the module's probe set. */
static void
recognize(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisMusicIdentifyReport report;

	axis_music_set_probe(fx->music, fx->probe);
	if (!axis_music_identify_run(fx->music, NULL, &report, &error))
		g_error("the recognition run failed: %s", error != NULL ? error->message : "?");
}

/*
 * (Review of pull request 207, rule 4, through the real path.)  The
 * person keeps two songs of the album below a genre's folder, "Rock/Bo
 * Sample/Copperfen Nights": recognition links them, and records that
 * folder for the album and "Rock/Bo Sample" for its artist.  A download of
 * the album is then held (second review, rule A: the folder is the
 * person's), naming the folder and the two songs it skips, and files
 * nothing; once File these songs beside them is said, the ten are filed in
 * that folder and nothing goes to "Bo Sample/Copperfen Nights (2019)".
 */
static void
test_recognized_deep(Fixture *fx, gconstpointer data)
{
	static const gchar *const plain[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	const gchar *rel = "Rock/Bo Sample/Copperfen Nights";
	g_autofree gchar *folder = g_build_filename(fx->music_dir, rel, NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *mine = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_tracks(fx, folder, plain, 3, 3);
	make_tracks(fx, folder, plain, 7, 7);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure'"), ==, 1);
	g_assert_cmpint(songs_of(fx, album), ==, 2);
	mine = q(fx, "SELECT coalesce(folder, '-') FROM music_album WHERE id = %" G_GINT64_FORMAT, album);
	g_assert_cmpstr(mine, ==, rel);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_artist_folder WHERE folder = 'Rock/Bo Sample'"), ==, 1);

	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "blocked music_folder_songs: " FOLDER_SAYS "1 folder: Rock/Bo Sample/Copperfen Nights (2 of its"
		" songs). Axis has not touched them. Of this download, Axis skips the 2 songs you have already (The Saltmere"
		" Road and Low Fen Light) and files the 10 songs the album lacks");
	assert_contains(said, "File these songs beside them puts those songs into your folder Rock/Bo Sample/Copperfen"
		" Nights,");
	assert_not_contains(said, "File the album in its own folder");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file f JOIN library_file l ON l.id = f.file_id"
		" WHERE l.rel_path LIKE '%%.flac'"), ==, 0);
	assert_answer_refused(fx, album, import_id, "own");
	g_free(said);
	said = answer(fx, album, import_id, "beside");
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_true(in_music(fx, "Rock/Bo Sample/Copperfen Nights/01 - Copperfen Nights.flac"));
	g_assert_true(in_music(fx, "Rock/Bo Sample/Copperfen Nights/12 - Last Ferry.flac"));
	g_assert_true(in_music(fx, "Rock/Bo Sample/Copperfen Nights/03 - The Saltmere Road.mp3"));
	g_assert_false(in_music(fx, "Rock/Bo Sample/Copperfen Nights/03 - The Saltmere Road.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_artist_folder"), ==, 1);
}

/*
 * (Rule 4.)  The person's two songs below a genre's folder fit two albums
 * alike, so recognition asks and links none; the album's import is held,
 * naming that folder and the two songs it skips, and File these songs
 * beside them files the other ten there, wherever it is.
 */
static void
test_beside_deep(Fixture *fx, gconstpointer data)
{
	static const gchar *const plain[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	const gchar *rel = "Rock/Bo Sample/Copperfen Nights";
	g_autofree gchar *folder = g_build_filename(fx->music_dir, rel, NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *question = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_atomic_int_set(&fx->mb->two_groups, 1);
	make_tracks(fx, folder, plain, 3, 3);
	make_tracks(fx, folder, plain, 7, 7);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'asked' AND code = 'two_groups'"),
		==, 1);
	g_assert_cmpint(songs_of(fx, album), ==, 0);
	before = music_tree(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "blocked music_folder_either: " FOLDER_SAYS "1 folder: Rock/Bo Sample/Copperfen Nights (2 of its"
		" songs). Axis has not touched them. Of this download, Axis skips the 2 songs you have already (The Saltmere"
		" Road and Low Fen Light) and files the 10 songs the album lacks");
	assert_contains(said, "File these songs beside them puts those songs into your folder Rock/Bo Sample/Copperfen"
		" Nights, at the names the naming setting gives them. File the album in its own folder puts those songs into"
		" the album's own folder, " ALBUM_DIR ",");
	after = music_tree(fx);
	g_assert_cmpstr(before, ==, after);
	question = question_of(fx, import_id);
	g_assert_true(axis_music_file_held(fx->music, album, import_id, question, "beside", "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 10);
	g_assert_true(in_music(fx, "Rock/Bo Sample/Copperfen Nights/01 - Copperfen Nights.flac"));
	g_assert_false(in_music(fx, "Rock/Bo Sample/Copperfen Nights/03 - The Saltmere Road.flac"));
	g_assert_true(in_music(fx, "Rock/Bo Sample/Copperfen Nights/03 - The Saltmere Road.mp3"));
	g_assert_false(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	/* (The genre's folder is not the artist's, and the artist's below it
	 * is recorded.) */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_artist_folder WHERE folder = 'Rock'"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_artist_folder WHERE folder = 'Rock/Bo Sample'"), ==, 1);
	g_atomic_int_set(&fx->mb->two_groups, 0);
}

/*
 * (Rule 9.)  A folder recognition found holds the import only on a real
 * likeness, its album's title and its artist both, whole names: a folder
 * of "Sample", one named after the title alone, and one a person said is
 * none of the albums Axis asked about hold nothing.
 */
static void
test_guard_likeness(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *path;
		const gchar *artist;
		const gchar *code;
	} folders[] = {
		{ "Sample/Copperfen Nights", "'Sample'", "'far'" },
		{ "Copperfen Nights", "NULL", "'far'" },
		{ "Bo Sample/Copperfen Nights Rips", "'Bo Sample'", "'none_of_these'" },
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	for (i = 0; i < G_N_ELEMENTS(folders); i++) {
		g_autofree gchar *dir = g_build_filename(fx->music_dir, folders[i].path, NULL);
		g_autofree gchar *name = g_build_filename(dir, "01 - Something Else.mp3", NULL);

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		g_assert_true(g_file_set_contents(name, "another artist's song", -1, &error));
	}
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	for (i = 0; i < G_N_ELEMENTS(folders); i++)
		g_free(q(fx, "INSERT INTO music_disk_unit (root_id, kind, path, shown, name_artist, name_album, files, file_ids,"
			" stamp, files_read, state, code, read_artist, read_album) SELECT %" G_GINT64_FORMAT ", 'album', '%s',"
			" '%s', %s, 'Copperfen Nights', count(*), array_agg(id), repeat('0', 64), true, 'not_recognized', %s, %s,"
			" 'Copperfen Nights' FROM library_file WHERE rel_path LIKE '%s/%%' RETURNING id", fx->root_id,
			folders[i].path, folders[i].path, folders[i].artist, folders[i].code, folders[i].artist, folders[i].path));
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
}

/*
 * The album's folder holds the person's own copy on disk, in a disc's
 * folder, and the library's index has not seen it (the Music folder was
 * added and not scanned yet): Axis reads the folder itself before it files
 * into it, cannot tell which songs they are, and files nothing (second
 * review, finding 4: no second copies), with no answer that files.  Once
 * the next scan has read them and the import is retried, it is held as
 * when the index knows the songs: the person has every one, so nothing is
 * filed then either.
 */
static void
test_folder_with_songs_unscanned(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *disc = g_build_filename(folder, "CD1", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 album;
	gint64 import_id = 0;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(disc, 0755), ==, 0);
	for (i = 0; i < 12; i++) {
		g_autofree gchar *name = g_strdup_printf("%s/%02u %s.flac", disc, i + 1, tracks[i].title);

		g_assert_true(g_file_set_contents(name, "the person's own rip", -1, &error));
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file"), ==, 0);
	before = music_tree(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "blocked music_folder_unread: Your library already has a folder for this album with songs Axis"
		" has not read yet: " ALBUM_DIR " (01 Copperfen Nights.flac, 02 Lantern Weather.flac,");
	assert_contains(said, "and 7 more). Axis cannot tell which songs they are, so it files nothing into that folder,"
		" and has not touched it. Once the Music folder's next scan has read them, select Retry the import, and Axis"
		" asks again with them.");
	after = music_tree(fx);
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_WAITING);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 1);
	{
		g_autofree gchar *question = question_of(fx, import_id);

		g_assert_false(axis_music_file_held(fx->music, album, import_id, question, "beside", "root", &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
		g_clear_error(&error);
	}
	/* Scanned and retried: the person has every song. */
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	g_assert_true(axis_music_retry_held(fx->music, album, import_id, "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "blocked music_folder_has: " FOLDER_SAYS "1 folder: " ALBUM_DIR " (12 of its songs).");
	g_free(after);
	after = music_tree(fx);
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	for (i = 0; i < 12; i++) {
		g_autofree gchar *rel = g_strdup_printf("%s/CD1/%02u %s.flac", ALBUM_DIR, i + 1, tracks[i].title);
		g_autofree gchar *now = music_text(fx, rel);

		g_assert_cmpstr(now, ==, "the person's own rip");
	}
}

/* The album's folder holds only a symbolic link of an audio name, to a file
 * outside it: the link is not followed, so it holds nothing, the album is
 * filed beside it, and the link and its file stay as they are. */
static void
test_folder_link_only(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *elsewhere = g_build_filename(fx->disk, "elsewhere.flac", NULL);
	g_autofree gchar *link = g_build_filename(folder, "00 - Elsewhere.flac", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *now = NULL;
	g_autofree gchar *target = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	g_assert_true(g_file_set_contents(elsewhere, "a file outside the folder", -1, &error));
	g_assert_cmpint(symlink(elsewhere, link), ==, 0);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	target = g_file_read_link(link, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(target, ==, elsewhere);
	g_assert_true(g_file_get_contents(elsewhere, &now, NULL, &error));
	g_assert_cmpstr(now, ==, "a file outside the folder");
}

/* The album's folder exists, empty or with no audio file in it (a note of
 * the person's): it is filed into as any other, and the note stays. */
static void
test_folder_without_songs(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *note = g_build_filename(folder, "notes.txt", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *now = NULL;
	AxisScanResult *scan;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	g_assert_true(g_file_set_contents(note, "a note of the person's", -1, &error));
	scan = axis_test_library_scan(fx->t, fx->root_id);
	axis_scan_result_free(scan);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	now = music_text(fx, ALBUM_DIR "/notes.txt");
	g_assert_cmpstr(now, ==, "a note of the person's");
}

/*
 * Refuse this download, and the album's removal, never touch a file of the
 * library: the album has 9 songs filed; a second download, of 2 of the 3 it
 * lacks, is held and refused (its release on the blocklist, the download
 * deleted with its files); then the album is removed.  The Music folder is
 * as it was at each step, file by file.
 */
static void
test_refuse_and_remove_keep_library(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportDeletePreview) preview = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *question = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *removed = NULL;
	AxisImportDeleteOutcome outcome;
	gint64 album;
	gint64 import_id = 0;
	gint64 second_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 9, &import_id);
	assert_starts(said, "blocked music_part:");
	question = question_of(fx, import_id);
	g_assert_true(axis_music_file_held(fx->music, album, import_id, question, NULL, "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "imported");
	follow(fx);
	before = music_tree(fx);
	g_assert_nonnull(strstr(before, "09 - Paper Boats.flac"));

	second = import_tracks(fx, album, "Bo Sample - Copperfen Nights (2019) [FLAC] [Two]", tagged, 10, 11,
		&second_id);
	assert_starts(second, "blocked music_part: The download brings 2 of the 3 songs Copperfen Nights lacks.");
	g_assert_true(axis_import_delete_preview(fx->import, second_id, &preview, &error));
	g_assert_no_error(error);
	g_assert_true(preview->allowed);
	g_assert_true(axis_import_delete_download(fx->import, second_id, preview->digest, TRUE, "root", &outcome,
		&error));
	g_assert_no_error(error);
	follow(fx);
	after = music_tree(fx);
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 9);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 1);

	g_assert_true(axis_music_remove(fx->music, album, "root", &error));
	g_assert_no_error(error);
	follow(fx);
	removed = music_tree(fx);
	g_assert_cmpstr(before, ==, removed);
}

/*
 * Spec (music): An artist's folder that exists.  The Music folder has
 * "bo sample", which Axis did not make, with an album of its own: the
 * album is filed in it, and what was there is left as it was.
 */
static void
test_artist_folder(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *theirs = g_build_filename(fx->music_dir, "bo sample", "Older Songs", "01 - Old.flac", NULL);
	g_autofree gchar *dir = g_path_get_dirname(theirs);
	g_autofree gchar *made = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *now = NULL;
	AxisScanResult *scan;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(theirs, "kept as it is", -1, &error));
	scan = axis_test_library_scan(fx->t, fx->root_id);
	axis_scan_result_free(scan);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, "bo sample/Copperfen Nights (2019)/01 - Copperfen Nights.flac"));
	made = g_build_filename(fx->music_dir, "Bo Sample", NULL);
	g_assert_false(g_file_test(made, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_get_contents(theirs, &now, NULL, &error));
	g_assert_cmpstr(now, ==, "kept as it is");
}

/* ── Across disks ───────────────────────────────────────────────── */

/* What the import's hook saw of a run, and the step it makes fail. */
static struct
{
	Fixture     *fx;
	gchar       *source_dir;	/* the download's folder */
	const gchar *fail_at;		/* (nullable) the step that fails */
	guint        fail_nth;		/* the file it fails for, from 1 */
	guint        seen;
	guint        published;		/* files given their names in the library */
	guint        unverified;	/* of them, with no checksum, or whose download file was gone by then */
} watch;

static AxisImportHookVerdict
watch_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	(void)import_id;
	(void)data;
	person_puts(step);
	if (file_id <= 0)
		return AXIS_IMPORT_HOOK_GO;
	if (strcmp(step, "published") == 0) {
		g_autofree gchar *checked = q(watch.fx, "SELECT (checksum IS NOT NULL)::text FROM import_file WHERE id = %"
			G_GINT64_FORMAT, file_id);
		g_autofree gchar *path = q(watch.fx, "SELECT path FROM import_file WHERE id = %" G_GINT64_FORMAT, file_id);
		g_autofree gchar *source = g_build_filename(watch.source_dir, path, NULL);

		watch.published++;
		if (g_strcmp0(checked, "true") != 0 || !g_file_test(source, G_FILE_TEST_IS_REGULAR))
			watch.unverified++;
	}
	if (watch.fail_at != NULL && strcmp(step, watch.fail_at) == 0 && ++watch.seen == watch.fail_nth)
		return AXIS_IMPORT_HOOK_FAIL;
	return AXIS_IMPORT_HOOK_GO;
}

/* The album's Music folder moved to a second volume ("Disk two", beside the
 * first on the scratch filesystem, which Axis takes for another disk), and
 * the hook set: the Usenet download on disk one is then copied, verified
 * and its files removed once the import is recorded ("move_copy").  The
 * album's folder on disk two. */
static gchar *
across_disks(
	Fixture     *fx,
	const gchar *fail_at,
	guint        fail_nth
){
	g_autofree gchar *disk2 = axis_test_library_disk(fx->t, "disk2");
	gint64 volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	gint64 root2 = axis_test_library_add_root(fx->t, volume2, disk2, "music", AXIS_MEDIA_MUSIC);
	g_autofree gchar *sql = g_strdup_printf("UPDATE music_album SET root_id = %" G_GINT64_FORMAT, root2);

	axis_test_db_exec(fx->t->db, sql);
	memset(&watch, 0, sizeof(watch));
	memset(&puts_now, 0, sizeof(puts_now));
	watch.fx = fx;
	watch.source_dir = download_dir(fx, FLAC);
	watch.fail_at = fail_at;
	watch.fail_nth = fail_nth;
	axis_import_set_hook(fx->import, watch_hook, NULL);
	return g_build_filename(disk2, "music", ALBUM_DIR, NULL);
}

static void
across_disks_done(Fixture *fx)
{
	axis_import_set_hook(fx->import, NULL, NULL);
	g_clear_pointer(&watch.source_dir, g_free);
}

/* Every name in @folder (not below it), sorted, one a line. */
static gchar *
names_in(const gchar *folder)
{
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	GString *out = g_string_new(NULL);
	GDir *dir = g_dir_open(folder, 0, NULL);
	const gchar *name;
	guint i;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(names, g_strdup(name));
	if (dir != NULL)
		g_dir_close(dir);
	g_ptr_array_sort_values(names, (GCompareFunc)g_strcmp0);
	for (i = 0; i < names->len; i++)
		g_string_append_printf(out, "%s\n", (const gchar *)g_ptr_array_index(names, i));
	return g_string_free(out, FALSE);
}

/*
 * The download on one disk and the Music folder on another: each song is
 * copied, read back and compared (its SHA-256 recorded) before it gets its
 * name in the album's folder, and the download's file is still there then;
 * the download's files are removed only once the import is recorded.  The
 * copies hold what the download held.
 */
static void
test_across_disks(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *first = g_build_filename(dir, "01 - Copperfen Nights.flac", NULL);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *copied = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *mode = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autoptr(GError) error = NULL;
	gchar *bytes = NULL;
	gsize length = 0;
	gint64 album;
	gint64 import_id;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	folder = across_disks(fx, NULL, 0);
	make_tracks(fx, dir, tagged, 1, 12);
	g_assert_true(g_file_get_contents(first, &bytes, &length, &error));
	before = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)bytes, length);
	g_free(bytes);
	import_id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, import_id);
	assert_starts(said, "imported");
	mode = q(fx, "SELECT mode FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpstr(mode, ==, "move_copy");
	g_assert_cmpuint(watch.published, ==, 12);
	g_assert_cmpuint(watch.unverified, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND role = 'track'"
		" AND checksum ~ '^[0-9a-f]{64}$'"), ==, 12);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	copied = g_build_filename(folder, "01 - Copperfen Nights.flac", NULL);
	g_assert_true(g_file_get_contents(copied, &bytes, &length, &error));
	after = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)bytes, length);
	g_free(bytes);
	g_assert_cmpstr(before, ==, after);
	/* (The download's files go once the import is recorded.) */
	g_assert_false(g_file_test(first, G_FILE_TEST_EXISTS));
	{
		g_autofree gchar *names = names_in(folder);

		g_assert_null(strstr(names, ".axis-partial-"));
	}
	across_disks_done(fx);
}

/*
 * Across disks, a name that is taken: the person's file put at track 3's
 * name while the import runs stays as it is, the other 11 are copied in,
 * and track 3's file stays in the download; no temporary name is left in
 * the album's folder.
 */
static void
test_across_disks_name_taken(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *source = g_build_filename(dir, "03 - The Saltmere Road.flac", NULL);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *theirs = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *now = NULL;
	g_autofree gchar *names = NULL;
	g_autoptr(GError) error = NULL;
	gint64 album;
	gint64 import_id;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	folder = across_disks(fx, NULL, 0);
	theirs = g_build_filename(folder, "03 - The Saltmere Road.flac", NULL);
	puts_set(theirs, NULL);
	make_tracks(fx, dir, tagged, 1, 12);
	import_id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, import_id);
	assert_starts(said, "waiting place_failed: 11 of 12 files are in the library");
	assert_contains(said, "Axis does not replace it");
	g_assert_true(g_file_get_contents(theirs, &now, NULL, &error));
	g_assert_cmpstr(now, ==, "a person's own file");
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 11);
	names = names_in(folder);
	g_assert_null(strstr(names, ".axis-partial-"));
	across_disks_done(fx);
}

/*
 * Across disks, a copy that fails part-way (the fifth song's, while it is
 * written under its temporary name): its temporary name is removed, nothing
 * is at its name, its file stays in the download, and the other songs are
 * filed; the import waits to try it again.
 */
static void
test_across_disks_copy_fails(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *source = g_build_filename(dir, "05 - Harbour Clerk.flac", NULL);
	g_autofree gchar *folder = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *names = NULL;
	gint64 album;
	gint64 import_id;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	folder = across_disks(fx, "copying", 5);
	make_tracks(fx, dir, tagged, 1, 12);
	import_id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, import_id);
	g_assert_cmpuint(watch.seen, >=, 5);
	assert_starts(said, "waiting place_failed: 11 of 12 files are in the library");
	assert_contains(said, "A failure was injected at the step \"copying\"");
	names = names_in(folder);
	g_assert_null(strstr(names, ".axis-partial-"));
	g_assert_cmpuint(watch.unverified, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 11);
	/* (The one that failed: not in the album's folder, still in the
	 * download.) */
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
	{
		g_autofree gchar *rows = q(fx, "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT
			" AND role = 'track' AND library_file_id IS NULL", import_id);

		g_assert_cmpstr(rows, ==, "1");
	}
	g_assert_null(strstr(names, "05 - Harbour Clerk.flac"));
	across_disks_done(fx);
}

/* ── The follow-up and the scheduler (3.15, 3.16) ───────────────── */

/*
 * Task 3.15: a grab that waits To import, whose download was removed at
 * its client before any import was opened, closes, and the album is
 * searched again.
 */
static void
test_download_removed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *closed = NULL;
	gint64 album;
	gint64 id;

	(void)data;
	album = copperfen(fx);
	id = download(fx, album, FLAC);
	axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'removed'");
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_TO_IMPORT);
	follow(fx);
	closed = q(fx, "SELECT close_reason FROM music_grab WHERE download_id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(closed, ==, "removed");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 1);
	g_assert_cmpint(state_of(fx, album, NULL), !=, AXIS_ALBUM_TO_IMPORT);
}

/*
 * Task 3.16: the scheduler leaves out an album whose every song is filed.
 */
static void
test_schedule_leaves_whole(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	AxisMusicScheduleReport report;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	axis_test_db_exec(fx->t->db, "DELETE FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET next_search_at = NULL, last_search_at = NULL");
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_music_run_schedule(fx->music, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.due, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 0);
	/* One song not the album's any more: it is due again. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file WHERE file_id = (SELECT min(file_id) FROM music_file)");
	g_assert_true(axis_music_run_schedule(fx->music, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.due, ==, 1);
}


/* ── A person's own folders (stage 4, second review) ───────────── */

/* Song @number of the album made by the tagger at @dir. */
static void
make_track(
	Fixture            *fx,
	const gchar        *dir,
	const gchar *const *options,
	guint               number
){
	make_tracks(fx, dir, options, number, number);
}

/* A song of another album made by the tagger at @dir, of @spec
 * ("N:SECONDS:TITLE"). */
static void
make_spec(
	Fixture            *fx,
	const gchar        *dir,
	const gchar *const *options,
	const gchar        *spec
){
	g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *err = NULL;
	gint status = 0;
	guint i;

	(void)fx;
	g_ptr_array_add(argv, g_strdup("sh"));
	g_ptr_array_add(argv, g_strdup("tests/tools/make-music-album.sh"));
	for (i = 0; options[i] != NULL; i++)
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

/* A file of the person's at @rel/@name that Axis cannot read as audio. */
static void
person_fake(
	Fixture     *fx,
	const gchar *rel,
	const gchar *name
){
	g_autofree gchar *dir = g_build_filename(fx->music_dir, rel, NULL);
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	g_autoptr(GError) error = NULL;

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, "the person's own rip", -1, &error));
	g_assert_no_error(error);
}

/* The album's recorded folder, "-" when it has none. */
static gchar *
album_folder(
	Fixture *fx,
	gint64   album
){
	return q(fx, "SELECT coalesce(folder, '-') FROM music_album WHERE id = %" G_GINT64_FORMAT, album);
}

/* How many files of the Music folder's tree end in @suffix. */
static guint
tree_count(
	Fixture     *fx,
	const gchar *suffix
){
	g_autofree gchar *tree = music_tree(fx);
	g_auto(GStrv) lines = g_strsplit(tree, "\n", -1);
	guint n = 0;
	guint i;

	for (i = 0; lines[i] != NULL; i++) {
		if (strstr(lines[i], suffix) != NULL)
			n++;
	}
	return n;
}

/*
 * (Second review, findings 1, 5 and 10; rules A and B.)  A stray song of
 * the album, tagged with it, in a folder of the artist's that is no album's
 * ("Bo Sample/A Night Drive", which sorts first), and its first six songs
 * in "Bo Sample/Copperfen Nights".  Recognition links both; the album's
 * folder is the one named for it, never the stray's.  The album's import
 * then files nothing until the person's yes, run after run, and the hold
 * names both folders, the seven songs it skips and the five it files; once
 * File these songs beside them is said, the five go into the album's
 * folder, and no second copy of the stray song is made anywhere.  With the
 * stray song in a folder named for another album of the artist's ("Bo
 * Sample/Tidewater Almanac", tagged with the release's id), the same.
 */
static void
test_stray_song(Fixture *fx, gconstpointer data)
{
	static const gchar *const cn[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	static const gchar *const id[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", "-R", AXIS_TEST_MB_C1,
		NULL };
	gboolean another = g_strcmp0(data, "another") == 0;
	const gchar *stray_rel = another ? "Bo Sample/Tidewater Almanac" : "Bo Sample/A Night Drive";
	g_autofree gchar *stray = g_build_filename(fx->music_dir, stray_rel, NULL);
	g_autofree gchar *own = g_build_filename(fx->music_dir, "Bo Sample/Copperfen Nights", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *stray_before = NULL;
	g_autofree gchar *stray_after = NULL;
	g_autofree gchar *start = NULL;
	gint64 album;
	gint64 import_id = 0;

	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_track(fx, stray, another ? id : cn, 9);
	make_tracks(fx, own, cn, 1, 6);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	recognize(fx);
	g_assert_cmpint(songs_of(fx, album), ==, 7);
	folder = album_folder(fx, album);
	g_assert_cmpstr(folder, ==, "Bo Sample/Copperfen Nights");
	stray_before = names_in(stray);

	before = music_tree(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	start = g_strdup_printf("blocked music_folder_songs: " FOLDER_SAYS "2 folders: %s and %s. Axis has not touched them. Of this download, Axis skips the 7 songs you have"
		" already (Copperfen Nights, Lantern Weather, The Saltmere Road, A Quiet Orchard, Harbour Clerk, Tidewater and"
		" Paper Boats) and files the 5 songs the album lacks (Low Fen Light, Example Bay, The Ledger, Marrowfield and"
		" Last Ferry). File these songs beside them puts those songs into your folder Bo Sample/Copperfen Nights, at"
		" the names the naming setting gives them.", another ? "Bo Sample/Copperfen Nights (6 of its songs)" :
		"Bo Sample/A Night Drive (1 of its songs)", another ? "Bo Sample/Tidewater Almanac (1 of its songs)" :
		"Bo Sample/Copperfen Nights (6 of its songs)");
	assert_starts(said, start);
	assert_not_contains(said, "File the album in its own folder");
	/* Rule A: nothing is filed among the person's songs, run after run,
	 * until the person's yes. */
	again = run(fx, import_id);
	assert_starts(again, start);
	after = music_tree(fx);
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 0);
	g_assert_cmpint(songs_of(fx, album), ==, 7);

	g_free(said);
	said = answer(fx, album, import_id, "beside");
	assert_starts(said, "imported");
	assert_contains(said, "Filed beside your songs in Bo Sample/Copperfen Nights, as a person said.");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_true(in_music(fx, "Bo Sample/Copperfen Nights/07 - Low Fen Light.flac"));
	g_assert_true(in_music(fx, "Bo Sample/Copperfen Nights/08 - Example Bay.flac"));
	g_assert_true(in_music(fx, "Bo Sample/Copperfen Nights/10 - The Ledger.flac"));
	g_assert_true(in_music(fx, "Bo Sample/Copperfen Nights/12 - Last Ferry.flac"));
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 5);
	g_assert_cmpuint(tree_count(fx, "Paper Boats"), ==, 1);
	{
		g_autofree gchar *made = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);

		g_assert_false(g_file_test(made, G_FILE_TEST_EXISTS));
	}
	stray_after = names_in(stray);
	g_assert_cmpstr(stray_before, ==, stray_after);
	g_free(folder);
	folder = album_folder(fx, album);
	g_assert_cmpstr(folder, ==, "Bo Sample/Copperfen Nights");
	/* (The answer was for that download: it is gone once it is done.) */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_beside"), ==, 0);
}

/*
 * (Rule B, finding 5.)  The person's only song of the album is a stray one
 * in a folder of the artist's that is no album's: it is linked to the
 * album, which has no folder of its own then.  The import asks, offering
 * only File the album in its own folder, which files the other eleven into
 * the album's own folder and leaves the stray folder as it is.
 */
static void
test_stray_song_only(Fixture *fx, gconstpointer data)
{
	static const gchar *const cn[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	g_autofree gchar *stray = g_build_filename(fx->music_dir, "Bo Sample/A Night Drive", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *stray_before = NULL;
	g_autofree gchar *stray_after = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_track(fx, stray, cn, 9);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	recognize(fx);
	g_assert_cmpint(songs_of(fx, album), ==, 1);
	folder = album_folder(fx, album);
	g_assert_cmpstr(folder, ==, "-");
	stray_before = names_in(stray);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "blocked music_folder_own: " FOLDER_SAYS "1 folder: Bo Sample/A Night Drive (1 of its songs)."
		" Axis has not touched them. Of this download, Axis skips the 1 song you have already (Paper Boats) and files"
		" the 11 songs the album lacks");
	assert_contains(said, "File the album in its own folder puts those songs into the album's own folder, " ALBUM_DIR
		", which Axis makes when it is not there, and leaves your folders as they are.");
	assert_not_contains(said, "File these songs beside them");
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 0);
	assert_answer_refused(fx, album, import_id, "beside");
	g_free(said);
	said = answer(fx, album, import_id, "own");
	assert_starts(said, "imported");
	assert_contains(said, "Filed in the album's own folder, as a person said. Skipped, as your folders have them: Paper"
		" Boats.");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/09 - Paper Boats.flac"));
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 11);
	stray_after = names_in(stray);
	g_assert_cmpstr(stray_before, ==, stray_after);
	g_free(folder);
	folder = album_folder(fx, album);
	g_assert_cmpstr(folder, ==, ALBUM_DIR);
}

/*
 * (Rule B, finding 5.)  Three songs of the album among six of three albums
 * in "Bo Sample/Greatest Hits": that folder is never the album's, and
 * nothing is filed into it.  The import skips the three and asks, offering
 * File the album in its own folder only.
 */
static void
test_greatest_hits(Fixture *fx, gconstpointer data)
{
	static const gchar *const cn[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	static const gchar *const ta[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Tidewater Almanac", NULL };
	static const gchar *const ol[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Orchard Lanterns", NULL };
	g_autofree gchar *dir = g_build_filename(fx->music_dir, "Bo Sample/Greatest Hits", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *hits_before = NULL;
	g_autofree gchar *hits_after = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_track(fx, dir, cn, 3);
	make_track(fx, dir, cn, 5);
	make_track(fx, dir, cn, 7);
	make_spec(fx, dir, ta, "2:201:Example Tide");
	make_spec(fx, dir, ol, "4:210:Orchard Song");
	make_spec(fx, dir, ta, "6:211:Almanac Song");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	recognize(fx);
	{
		g_autofree gchar *units = q(fx, "SELECT string_agg(path || ' ' || state || ' ' || coalesce(code, '-')"
			" || ' others ' || others, '; ') FROM music_disk_unit");

		g_test_message("greatest hits: units %s", units);
	}
	folder = album_folder(fx, album);
	g_assert_cmpstr(folder, ==, "-");
	hits_before = names_in(dir);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	g_test_message("greatest hits: %s", said);
	assert_starts(said, "blocked music_folder_own: " FOLDER_SAYS "1 folder: Bo Sample/Greatest Hits (3 of its songs"
		" and songs of other albums). Axis has not touched them. Of this download, Axis skips the 3 songs you have already"
		" (The Saltmere Road, Harbour Clerk and Low Fen Light) and files the 9 songs the album lacks");
	assert_not_contains(said, "File these songs beside them");
	assert_answer_refused(fx, album, import_id, "beside");
	g_free(said);
	said = answer(fx, album, import_id, "own");
	assert_starts(said, "imported");
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 9);
	g_assert_false(in_music(fx, ALBUM_DIR "/03 - The Saltmere Road.flac"));
	hits_after = names_in(dir);
	g_assert_cmpstr(hits_before, ==, hits_after);
	g_free(folder);
	folder = album_folder(fx, album);
	g_assert_cmpstr(folder, ==, ALBUM_DIR);
}

/*
 * (Rule C, finding 2.)  Two folders of the person's for the one album,
 * neither linked, both read: the folder Axis files the album into holds
 * tracks 3 and 7, and "Bo Sample/Bo Sample - Copperfen Nights" tracks 5
 * and 9.  The hold names both folders and skips all four songs, wherever
 * they are; File these songs beside them files the other eight, and no
 * second copy of any of the four.
 */
static void
test_two_folders(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	person_fake(fx, ALBUM_DIR, "03 - The Saltmere Road.flac");
	person_fake(fx, ALBUM_DIR, "07 - Low Fen Light.flac");
	person_fake(fx, "Bo Sample/Bo Sample - Copperfen Nights", "05 - Harbour Clerk.flac");
	person_fake(fx, "Bo Sample/Bo Sample - Copperfen Nights", "09 - Paper Boats.flac");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	recognize(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "blocked music_folder_songs: " FOLDER_SAYS "2 folders: ");
	assert_contains(said, ALBUM_DIR " (2 of its songs)");
	assert_contains(said, "Bo Sample/Bo Sample - Copperfen Nights (2 of its songs)");
	assert_contains(said, "Of this download, Axis skips the 4 songs you have already (The Saltmere Road, Harbour Clerk,"
		" Low Fen Light and Paper Boats) and files the 8 songs the album lacks");
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 4);
	said = file_beside(fx, album, import_id, g_steal_pointer(&said));
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 8);
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 12);
	g_assert_cmpuint(tree_count(fx, "Harbour Clerk"), ==, 1);
	g_assert_cmpuint(tree_count(fx, "Paper Boats"), ==, 1);
}

/*
 * (Rule C, finding 3.)  The person's files of the album at names that give
 * only their numbers, "Track 03.flac" and "track07.flac", which Axis cannot
 * read: taken for tracks 3 and 7, so they are skipped, as the hold says.
 */
static void
test_track_names(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	person_fake(fx, ALBUM_DIR, "Track 03.flac");
	person_fake(fx, ALBUM_DIR, "track07.flac");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, FOLDER_HELD "2 of its songs). Axis has not touched them. Of this download, Axis skips the 2"
		" songs you have already (The Saltmere Road and Low Fen Light) and files the 10 songs the album lacks");
	said = file_beside(fx, album, import_id, g_steal_pointer(&said));
	assert_starts(said, "imported");
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 12);
	g_assert_false(in_music(fx, ALBUM_DIR "/03 - The Saltmere Road.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/07 - Low Fen Light.flac"));
	g_assert_cmpint(songs_of(fx, album), ==, 10);
}

/*
 * (Rule C, finding 3.)  A file of the person's whose song Axis cannot tell
 * ("Untitled.flac", unreadable, no number in its name): never taken for
 * absent.  The hold says so in plain words and names it, and nothing that
 * it could be is filed, so nothing at all here; no answer files.  Once the
 * person has moved it away and the next scan has seen that, the import
 * asks again and files the rest.
 */
static void
test_cannot_tell(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *untitled = g_build_filename(fx->music_dir, ALBUM_DIR, "Untitled.flac", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	person_fake(fx, ALBUM_DIR, "03 - The Saltmere Road.flac");
	person_fake(fx, ALBUM_DIR, "Untitled.flac");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	before = music_tree(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "blocked music_folder_has: " FOLDER_SAYS "1 folder: " ALBUM_DIR " (1 of its songs and 1 file"
		" Axis cannot tell). Axis has not touched them. Axis cannot tell which song one file is, as it has not read it or"
		" it says nothing of its song: Untitled.flac. Of this download, Axis skips the 1 song you have already (The"
		" Saltmere Road) and files none of the 11 songs that a file it cannot tell could be");
	assert_contains(said, ": it files nothing.");
	assert_contains(said, "Once the Music folder's next scan has read the files Axis cannot tell, select Retry the"
		" import.");
	{
		g_autofree gchar *question = question_of(fx, import_id);

		g_assert_false(axis_music_file_held(fx->music, album, import_id, question, "beside", "root", &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
		g_clear_error(&error);
	}
	after = music_tree(fx);
	g_assert_cmpstr(before, ==, after);

	g_assert_cmpint(g_unlink(untitled), ==, 0);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	g_assert_true(axis_music_retry_held(fx->music, album, import_id, "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, FOLDER_HELD "1 of its songs).");
	said = file_beside(fx, album, import_id, g_steal_pointer(&said));
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 11);
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 12);
	{
		g_autofree gchar *theirs = music_text(fx, ALBUM_DIR "/03 - The Saltmere Road.flac");

		g_assert_cmpstr(theirs, ==, "the person's own rip");
	}
}

/*
 * (Rule E, finding 6.)  The person renames their folder after the import
 * asked and before they answer: the import files nothing, makes no folder
 * at the old path, and holds again saying why.  A new, empty folder made
 * at the old path is not the folder the person agreed to either: held
 * again, nothing put into it.
 */
static void
test_folder_renamed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *moved = g_build_filename(fx->music_dir, "Bo Sample/Copperfen (mine)", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *names = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	person_fake(fx, ALBUM_DIR, "03 - The Saltmere Road.flac");
	person_fake(fx, ALBUM_DIR, "07 - Low Fen Light.flac");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, FOLDER_HELD "2 of its songs).");
	g_assert_cmpint(g_rename(folder, moved), ==, 0);
	g_free(said);
	said = answer(fx, album, import_id, "beside");
	assert_starts(said, "blocked music_folder_unread: Your folder " ALBUM_DIR ", which these songs were to be filed"
		" beside, is not there as it was when Axis asked");
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 1);

	/* A new folder at the old path, empty. */
	g_assert_cmpint(g_mkdir(folder, 0755), ==, 0);
	g_assert_true(axis_music_retry_held(fx->music, album, import_id, "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "blocked music_folder_unread: Your folder " ALBUM_DIR ", which these songs were to be filed"
		" beside, holds none of the songs Axis counted in it when it asked");
	names = names_in(folder);
	g_assert_cmpstr(names, ==, "");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/*
 * (Rule E.)  The person's folder replaced by a symbolic link to a folder
 * outside the Music folder after the import asked: the link is not
 * followed, nothing is written outside, and the import holds again.
 */
static void
test_folder_symlinked(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *outside = g_build_filename(fx->disk, "outside-rips", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *names = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	person_fake(fx, ALBUM_DIR, "03 - The Saltmere Road.flac");
	person_fake(fx, ALBUM_DIR, "07 - Low Fen Light.flac");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, FOLDER_HELD "2 of its songs).");
	g_assert_cmpint(g_rename(folder, outside), ==, 0);
	g_assert_cmpint(symlink(outside, folder), ==, 0);
	g_free(said);
	said = answer(fx, album, import_id, "beside");
	assert_starts(said, "blocked music_folder_unread: ");
	names = names_in(outside);
	g_assert_cmpstr(names, ==, "03 - The Saltmere Road.flac\n07 - Low Fen Light.flac\n");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/* The daemon dies at the step @crash_at.at of the @crash_at.nth file. */
static struct
{
	const gchar *at;
	guint        nth;
	guint        seen;
} crash_at;

static AxisImportHookVerdict
crash_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	(void)import_id;
	(void)data;
	if (file_id <= 0 || crash_at.at == NULL)
		return AXIS_IMPORT_HOOK_GO;
	if (strcmp(step, crash_at.at) == 0 && ++crash_at.seen == crash_at.nth)
		return AXIS_IMPORT_HOOK_CRASH;
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * (Rule F, finding 7.)  Filing beside the person's two songs, the daemon
 * dies after the fourth song got its name and before it was recorded; the
 * library is scanned (as the daemon's start does) and the import taken up
 * again.  The song it placed is not counted as the person's: the question
 * stays the one answered, the import finishes, and every song is there
 * once.
 */
static void
test_crash_then_scan(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	AxisImportReport report;
	gint64 album;
	gint64 import_id = 0;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	person_fake(fx, ALBUM_DIR, "03 - The Saltmere Road.flac");
	person_fake(fx, ALBUM_DIR, "07 - Low Fen Light.flac");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, FOLDER_HELD "2 of its songs).");
	{
		g_autofree gchar *question = question_of(fx, import_id);

		g_assert_true(axis_music_file_held(fx->music, album, import_id, question, "beside", "root", &error));
		g_assert_no_error(error);
	}
	memset(&crash_at, 0, sizeof(crash_at));
	crash_at.at = "published";
	crash_at.nth = 4;
	axis_import_set_hook(fx->import, crash_hook, NULL);
	memset(&report, 0, sizeof(report));
	(void)axis_import_run(fx->import, import_id, NULL, &report, NULL);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(crash_at.seen, ==, 4);
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 6);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 10);
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 12);
	for (i = 0; i < 12; i++) {
		g_autofree gchar *title = g_strdup_printf(" %s.flac", tracks[i].title);

		g_assert_cmpuint(tree_count(fx, title), ==, 1);
	}
}

/*
 * (Finding 8.)  The person's songs of the album in a folder at the top of
 * the Music folder, "Copperfen Nights", with no artist's folder: never
 * filed into (it is no album's folder by its place), so the hold offers
 * File the album in its own folder only, and says where that is.
 */
static void
test_top_folder(Fixture *fx, gconstpointer data)
{
	static const gchar *const cn[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	g_autofree gchar *top = g_build_filename(fx->music_dir, "Copperfen Nights", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *top_before = NULL;
	g_autofree gchar *top_after = NULL;
	gint64 album;
	gint64 import_id = 0;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_track(fx, top, cn, 3);
	make_track(fx, top, cn, 7);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	folder = album_folder(fx, album);
	g_test_message("top folder: album folder %s; songs %d", folder, songs_of(fx, album));
	g_assert_cmpstr(folder, ==, "-");
	top_before = names_in(top);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "blocked music_folder_own: " FOLDER_SAYS "1 folder: Copperfen Nights (2 of its songs).");
	assert_contains(said, "File the album in its own folder puts those songs into the album's own folder, " ALBUM_DIR
		",");
	assert_not_contains(said, "File these songs beside them");
	g_free(said);
	said = answer(fx, album, import_id, "own");
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	top_after = names_in(top);
	g_assert_cmpstr(top_before, ==, top_after);
}

/*
 * (Rule A, the second yes.)  "Get the missing songs" confirmed on a page
 * that named the album's folder, which holds the person's two songs: the
 * album's next import files the ten it lacks beside them without asking.
 * Confirmed with the token of folders that are not those any more, it is
 * refused.  And once a folder of the person's with a song of it comes that
 * the page did not name, the import asks again.
 */
static void
test_missing_consent(Fixture *fx, gconstpointer data)
{
	static const gchar *const cn[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	g_autofree gchar *own = g_build_filename(fx->music_dir, "Bo Sample/Copperfen Nights", NULL);
	g_autofree gchar *stray = g_build_filename(fx->music_dir, "Bo Sample/A Night Drive", NULL);
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GPtrArray) albums = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *token = NULL;
	const AxisMusicMissing *missing;
	gint64 total = 0;
	gint64 album;
	gint64 import_id = 0;

	if (!tools(fx))
		return;
	album = copperfen(fx);
	make_track(fx, own, cn, 3);
	make_track(fx, own, cn, 7);
	if (g_strcmp0(data, "stray") == 0)
		make_track(fx, stray, cn, 9);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	recognize(fx);
	g_array_append_val(ids, album);
	g_assert_true(axis_music_missing_list(fx->music, 0, ids, 0, 10, &albums, &total, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(albums->len, ==, 1);
	missing = g_ptr_array_index(albums, 0);
	g_assert_cmpstr(missing->folder, ==, "Bo Sample/Copperfen Nights");
	g_assert_true(missing->folder_person);
	g_assert_nonnull(missing->token);
	token = g_strdup(missing->token);
	g_assert_false(axis_music_missing_consent(fx->music, album, "0123456789abcdef0123456789abcdef", "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE missing_folders IS NOT NULL"), ==, 0);
	g_assert_true(axis_music_missing_consent(fx->music, album, token, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE missing_by = 'root'"), ==, 1);

	if (g_strcmp0(data, "stray") != 0) {
		/* A song of it comes in a folder the page did not name. */
		make_track(fx, stray, cn, 9);
		axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
		recognize(fx);
		recognize(fx);
		g_assert_cmpint(songs_of(fx, album), ==, 3);
		said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
		assert_starts(said, "blocked music_folder_songs: " FOLDER_SAYS "2 folders: Bo Sample/A Night Drive (1 of its"
			" songs) and Bo Sample/Copperfen Nights (2 of its songs).");
		g_assert_cmpuint(tree_count(fx, ".flac"), ==, 0);
		return;
	}
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	assert_starts(said, "imported");
	assert_contains(said, "Filed beside your songs in Bo Sample/Copperfen Nights, as Get the missing songs asked.");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_cmpuint(tree_count(fx, ".flac"), ==, 9);
	g_assert_true(in_music(fx, "Bo Sample/Copperfen Nights/01 - Copperfen Nights.flac"));
	g_assert_false(in_music(fx, "Bo Sample/Copperfen Nights/09 - Paper Boats.flac"));
}

/*
 * (Stage 4, rule 4.)  A download whose track 8 is tagged "Example Bey" for
 * "Example Bay", with no recording id, its number and length the track's:
 * recognition takes such a title as its track's, and the import does not.
 * It is held "music_near" as before, nothing filed, and the question names
 * the file, its title tag and the track's title, so that a file's name that
 * looks like the track's title is not taken for what differs.
 */
static void
test_title_close_held(Fixture *fx, gconstpointer data)
{
	static const gchar *const no_ids[] = {
		"-a", "Bo Sample", "-A", "Copperfen Nights", "-g", AXIS_TEST_MB_B1, "-y", "2019", NULL
	};
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 7);
	make_spec(fx, dir, no_ids, "8:188:Example Bey");
	make_tracks(fx, dir, tagged, 9, 12);
	said = run(fx, import_of(fx, download(fx, album, FLAC)));
	assert_starts(said, "blocked music_near: 1 of its tracks fit Copperfen Nights only in part (by length and not by "
		"title, or the other way); the farthest is 08 - Example Bey.flac, which is titled \"Example Bey\", and track 8 "
		"is \"Example Bay\". File these songs if they are its, or refuse this download.");
	g_assert_cmpint(songs_of(fx, album), ==, 0);
	g_assert_false(in_music(fx, ALBUM_DIR "/08 - Example Bey.flac"));
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/music/import/complete", Fixture, NULL, test_complete);
	AXIS_TEST_ADD_DB_CASE("/music/import/stale-recording-id", Fixture, NULL, test_stale_recording);
	AXIS_TEST_ADD_DB_CASE("/music/import/title-close-held", Fixture, NULL, test_title_close_held);
	AXIS_TEST_ADD_DB_CASE("/music/import/recognized-folder", Fixture, NULL, test_recognized_folder);
	AXIS_TEST_ADD_DB_CASE("/music/import/other-edition", Fixture, NULL, test_other_edition);
	AXIS_TEST_ADD_DB_CASE("/music/import/does-not-decode", Fixture, NULL, test_does_not_decode);
	AXIS_TEST_ADD_DB_CASE("/music/import/lossless-claim", Fixture, NULL, test_lossless_claim);
	AXIS_TEST_ADD_DB_CASE("/music/import/cue-image", Fixture, NULL, test_cue_image);
	AXIS_TEST_ADD_DB_CASE("/music/import/archive", Fixture, NULL, test_archive);
	AXIS_TEST_ADD_DB_CASE("/music/import/every-song-already", Fixture, NULL, test_every_song_already);
	AXIS_TEST_ADD_DB_CASE("/music/import/chosen-release-only", Fixture, NULL, test_chosen_release_only);
	AXIS_TEST_ADD_DB_CASE("/music/hold/part", Fixture, NULL, test_part_then_rest);
	AXIS_TEST_ADD_DB_CASE("/music/hold/refuse", Fixture, NULL, test_refuse_held);
	AXIS_TEST_ADD_DB_CASE("/music/names/taken", Fixture, NULL, test_name_taken);
	AXIS_TEST_ADD_DB_CASE("/music/names/taken-folded", Fixture, NULL, test_name_taken_folded);
	AXIS_TEST_ADD_DB_CASE("/music/import/resumed-refusal", Fixture, NULL, test_resumed_refusal);
	AXIS_TEST_ADD_DB_CASE("/music/folder/with-songs", Fixture, NULL, test_folder_with_songs);
	AXIS_TEST_ADD_DB_CASE("/music/folder/with-every-song", Fixture, NULL, test_folder_with_every_song);
	AXIS_TEST_ADD_DB_CASE("/music/folder/recognized-deep", Fixture, NULL, test_recognized_deep);
	AXIS_TEST_ADD_DB_CASE("/music/folder/beside-deep", Fixture, NULL, test_beside_deep);
	AXIS_TEST_ADD_DB_CASE("/music/folder/guard-likeness", Fixture, NULL, test_guard_likeness);
	AXIS_TEST_ADD_DB_CASE("/music/folder/with-songs-unscanned", Fixture, NULL, test_folder_with_songs_unscanned);
	AXIS_TEST_ADD_DB_CASE("/music/folder/link-only", Fixture, NULL, test_folder_link_only);
	AXIS_TEST_ADD_DB_CASE("/music/folder/without-songs", Fixture, NULL, test_folder_without_songs);
	AXIS_TEST_ADD_DB_CASE("/music/folder/stray-song", Fixture, "stray", test_stray_song);
	AXIS_TEST_ADD_DB_CASE("/music/folder/stray-song-another", Fixture, "another", test_stray_song);
	AXIS_TEST_ADD_DB_CASE("/music/folder/stray-song-only", Fixture, NULL, test_stray_song_only);
	AXIS_TEST_ADD_DB_CASE("/music/folder/greatest-hits", Fixture, NULL, test_greatest_hits);
	AXIS_TEST_ADD_DB_CASE("/music/folder/two-folders", Fixture, NULL, test_two_folders);
	AXIS_TEST_ADD_DB_CASE("/music/folder/track-names", Fixture, NULL, test_track_names);
	AXIS_TEST_ADD_DB_CASE("/music/folder/cannot-tell", Fixture, NULL, test_cannot_tell);
	AXIS_TEST_ADD_DB_CASE("/music/folder/renamed", Fixture, NULL, test_folder_renamed);
	AXIS_TEST_ADD_DB_CASE("/music/folder/symlinked", Fixture, NULL, test_folder_symlinked);
	AXIS_TEST_ADD_DB_CASE("/music/folder/crash-then-scan", Fixture, NULL, test_crash_then_scan);
	AXIS_TEST_ADD_DB_CASE("/music/folder/top-folder", Fixture, NULL, test_top_folder);
	AXIS_TEST_ADD_DB_CASE("/music/folder/missing-consent", Fixture, "stray", test_missing_consent);
	AXIS_TEST_ADD_DB_CASE("/music/folder/missing-consent-new-folder", Fixture, NULL, test_missing_consent);
	AXIS_TEST_ADD_DB_CASE("/music/hold/refuse-and-remove-keep-library", Fixture, NULL,
		test_refuse_and_remove_keep_library);
	AXIS_TEST_ADD_DB_CASE("/music/hold/grab-closed", Fixture, NULL, test_held_grab_closed);
	AXIS_TEST_ADD_DB_CASE("/music/import/profile-bitrate", Fixture, NULL, test_profile_bitrate);
	AXIS_TEST_ADD_DB_CASE("/music/import/set-aside", Fixture, NULL, test_set_aside);
	AXIS_TEST_ADD_DB_CASE("/music/import/set-aside-still-refuses", Fixture, NULL, test_set_aside_still_refuses);
	AXIS_TEST_ADD_DB_CASE("/music/names/two-discs", Fixture, NULL, test_two_discs);
	AXIS_TEST_ADD_DB_CASE("/music/cover/written", Fixture, NULL, test_cover_written);
	AXIS_TEST_ADD_DB_CASE("/music/cover/none", Fixture, NULL, test_cover_none);
	AXIS_TEST_ADD_DB_CASE("/music/cover/kept", Fixture, NULL, test_cover_kept);
	AXIS_TEST_ADD_DB_CASE("/music/cover/kept-case", Fixture, NULL, test_cover_kept_case);
	AXIS_TEST_ADD_DB_CASE("/music/cover/kept-folder", Fixture, NULL, test_cover_kept_folder);
	AXIS_TEST_ADD_DB_CASE("/music/cover/temp-left", Fixture, NULL, test_cover_temp_left);
	AXIS_TEST_ADD_DB_CASE("/music/names/artist-folder", Fixture, NULL, test_artist_folder);
	AXIS_TEST_ADD_DB_CASE("/music/across/copied", Fixture, NULL, test_across_disks);
	AXIS_TEST_ADD_DB_CASE("/music/across/name-taken", Fixture, NULL, test_across_disks_name_taken);
	AXIS_TEST_ADD_DB_CASE("/music/across/copy-fails", Fixture, NULL, test_across_disks_copy_fails);
	AXIS_TEST_ADD_DB_CASE("/music/follow/download-removed", Fixture, NULL, test_download_removed);
	AXIS_TEST_ADD_DB_CASE("/music/schedule/leaves-whole", Fixture, NULL, test_schedule_leaves_whole);
	return g_test_run();
}
