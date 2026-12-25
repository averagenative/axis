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
 * at its client (task 3.15) and the scheduler's rule (3.16).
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

	g_assert_false(axis_music_file_held(fx->music, album, import_id + 1, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_true(axis_music_file_held(fx->music, album, import_id, "root", &error));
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
 * every song files nothing: the import is blocked with nothing wanted, its
 * grab is closed, and no file is replaced.  A grab by hand of it is
 * refused.
 */
static void
test_every_song_already(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	before = q(fx, "SELECT string_agg(file_id::text, ',' ORDER BY file_id) FROM music_file");
	again = import_tracks(fx, album, "Bo Sample - Copperfen Nights (2019) [FLAC] [Again]", tagged, 1, 12, NULL);
	assert_starts(again, "blocked nothing_wanted: Copperfen Nights has every song of this download already");
	after = q(fx, "SELECT string_agg(file_id::text, ',' ORDER BY file_id) FROM music_file");
	g_assert_cmpstr(before, ==, after);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);
}

/* ── Names and folders (3.35, 3.36) ─────────────────────────────── */

/*
 * Spec (music): A name that is taken.  A file a person put at the name of
 * track 3 stays as it is; the other 11 are filed, and the import waits to
 * try the one again.
 */
static void
test_name_taken(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *theirs = g_build_filename(folder, "03 - The Saltmere Road.flac", NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *now = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	g_assert_true(g_file_set_contents(theirs, "a person's own file", -1, &error));
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	/* (Tried again later, as any file that could not be placed, and then
	 * partly done.) */
	assert_starts(said, "waiting place_failed: 11 of 12 files are in the library");
	assert_contains(said, "Axis does not replace it");
	g_assert_true(g_file_get_contents(theirs, &now, NULL, &error));
	g_assert_cmpstr(now, ==, "a person's own file");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 11);
	g_assert_cmpint(songs_of(fx, album), ==, 11);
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

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/music/import/complete", Fixture, NULL, test_complete);
	AXIS_TEST_ADD_DB_CASE("/music/import/other-edition", Fixture, NULL, test_other_edition);
	AXIS_TEST_ADD_DB_CASE("/music/import/does-not-decode", Fixture, NULL, test_does_not_decode);
	AXIS_TEST_ADD_DB_CASE("/music/import/lossless-claim", Fixture, NULL, test_lossless_claim);
	AXIS_TEST_ADD_DB_CASE("/music/import/cue-image", Fixture, NULL, test_cue_image);
	AXIS_TEST_ADD_DB_CASE("/music/import/archive", Fixture, NULL, test_archive);
	AXIS_TEST_ADD_DB_CASE("/music/import/every-song-already", Fixture, NULL, test_every_song_already);
	AXIS_TEST_ADD_DB_CASE("/music/import/chosen-release-only", Fixture, NULL, test_chosen_release_only);
	AXIS_TEST_ADD_DB_CASE("/music/hold/part-file-these-and-the-rest", Fixture, NULL, test_part_then_rest);
	AXIS_TEST_ADD_DB_CASE("/music/hold/refuse", Fixture, NULL, test_refuse_held);
	AXIS_TEST_ADD_DB_CASE("/music/names/taken", Fixture, NULL, test_name_taken);
	AXIS_TEST_ADD_DB_CASE("/music/names/artist-folder", Fixture, NULL, test_artist_folder);
	AXIS_TEST_ADD_DB_CASE("/music/follow/download-removed", Fixture, NULL, test_download_removed);
	AXIS_TEST_ADD_DB_CASE("/music/schedule/leaves-whole", Fixture, NULL, test_schedule_leaves_whole);
	return g_test_run();
}
