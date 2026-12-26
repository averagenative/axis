/*
 * test-music-identify.c - the recognition of the music already in a Music
 * folder (add-music-module, stage 4), with a real database, the real
 * ffprobe and files ffmpeg makes
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (music): Nothing written; Switch off; An album Axis
 * manages already; Read once; Disc folders; Two albums in one folder; Songs
 * on their own; Thousands of files; Release id; Tags without ids; Odd tags;
 * Two groups; An answer; None of these; Release ids first; Restart;
 * MusicBrainz away; and an album added again after it was recognized
 * (requirement 7 of the stage's brief).
 *
 * The album is "Copperfen Nights" by Bo Sample from the stand-in
 * MusicBrainz (tests/axis-test-musicbrainz.h): its standard edition of 12
 * tracks (181 to 192 seconds) and its deluxe edition of 15.  Its files are
 * silence made at test time by tests/tools/make-music-album.sh; the tests
 * skip without ffmpeg and ffprobe.  Every name and value is made up.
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
#include "axis-test-library.h"
#include "axis-test-musicbrainz.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta.h"
#include "modules/music/axis-music.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"

#define WAIT 5000
#define RECORDING "e1000000-0000-4000-8000-"
#define ALBUM_DIR "Bo Sample/Bo Sample -2019- Copperfen Nights"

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
	/* (Writes allowed, so that what the test proves is that recognition
	 * writes nothing, not that the storage refused.) */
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
	axis_music_set_probe(fx->music, fx->probe);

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

/* Tags as a person's own tagger left them: artist and album, no ids. */
static const gchar *const plain[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-y", "2019", NULL };

/* Tags with the standard edition's release id, as MP3s carry it. */
static const gchar *const with_release[] = {
	"-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", "-R", AXIS_TEST_MB_C1, "-y", "2019", NULL
};

/* Tracks @from to @to (from 1) made in @rel (under the Music folder) by
 * the generator with @options (NULL-terminated, before the directory). */
static void
make_tracks(
	Fixture            *fx,
	const gchar        *rel,
	const gchar *const *options,
	guint               from,
	guint               to
){
	g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *err = NULL;
	g_autofree gchar *dir = g_build_filename(fx->music_dir, rel, NULL);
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

/* A file of @bytes made-up bytes at @rel under the Music folder. */
static void
make_file(
	Fixture     *fx,
	const gchar *rel,
	gsize        bytes
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);
	g_autofree gchar *dir = g_path_get_dirname(path);
	g_autofree gchar *data = g_malloc0(bytes);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, data, (gssize)bytes, &error));
	g_assert_no_error(error);
}

static void
scan(Fixture *fx)
{
	AxisScanResult *result = axis_test_library_scan(fx->t, fx->root_id);

	axis_scan_result_free(result);
}

/* One run of the job. */
static AxisMusicIdentifyReport
identify(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisMusicIdentifyReport report;

	if (!axis_music_identify_run(fx->music, NULL, &report, &error))
		g_error("the run failed: %s", error != NULL ? error->message : "(no error)");
	g_test_message("identify: grouped %u, read %u, looked %u: %u sure, %u asked, %u not recognized%s", report.grouped,
		report.read, report.looked, report.sure, report.asked, report.not_recognized, report.away ? ", away" : "");
	return report;
}

/* The state and code of the folder at @path ("state code"). */
static gchar *
unit_of(
	Fixture     *fx,
	const gchar *path
){
	return q(fx, "SELECT state || ' ' || coalesce(code, '-') FROM music_disk_unit WHERE root_id = %" G_GINT64_FORMAT
		" AND path = '%s'", fx->root_id, path);
}

static void
assert_unit(
	Fixture     *fx,
	const gchar *path,
	const gchar *want
){
	g_autofree gchar *got = unit_of(fx, path);

	if (g_strcmp0(got, want) != 0) {
		g_autofree gchar *reason = q(fx, "SELECT coalesce(reason, '-') FROM music_disk_unit WHERE path = '%s'", path);

		g_error("the folder %s is \"%s\", not \"%s\" (%s)", path, got != NULL ? got : "(none)", want,
			reason != NULL ? reason : "-");
	}
}

static gint64
unit_id(
	Fixture     *fx,
	const gchar *path
){
	return n(fx, "SELECT id FROM music_disk_unit WHERE root_id = %" G_GINT64_FORMAT " AND path = '%s'", fx->root_id,
		path);
}

static gint
name_cmp(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

/* What every file and folder under the Music folder is: names, sizes,
 * modification times and contents. */
static void
snapshot_into(
	const gchar *dir,
	const gchar *rel,
	GString     *out
){
	g_autoptr(GDir) handle = g_dir_open(dir, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	const gchar *name;
	guint i;

	g_assert_nonnull(handle);
	while ((name = g_dir_read_name(handle)) != NULL)
		g_ptr_array_add(names, g_strdup(name));
	g_ptr_array_sort(names, name_cmp);
	for (i = 0; i < names->len; i++) {
		const gchar *one = g_ptr_array_index(names, i);
		g_autofree gchar *path = g_build_filename(dir, one, NULL);
		g_autofree gchar *sub = rel[0] != '\0' ? g_strdup_printf("%s/%s", rel, one) : g_strdup(one);
		struct stat st;

		g_assert_cmpint(lstat(path, &st), ==, 0);
		g_string_append_printf(out, "%s %o %" G_GINT64_FORMAT " %" G_GINT64_FORMAT ".%09ld", sub, (guint)st.st_mode,
			(gint64)st.st_size, (gint64)st.st_mtim.tv_sec, (glong)st.st_mtim.tv_nsec);
		if (S_ISDIR(st.st_mode)) {
			g_string_append_c(out, '\n');
			snapshot_into(path, sub, out);
		} else {
			g_autofree gchar *data = NULL;
			g_autofree gchar *sum = NULL;
			gsize length = 0;

			g_assert_true(g_file_get_contents(path, &data, &length, NULL));
			sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)data, length);
			g_string_append_printf(out, " %s\n", sum);
		}
	}
}

static gchar *
snapshot(Fixture *fx)
{
	GString *out = g_string_new(NULL);

	snapshot_into(fx->music_dir, "", out);
	return g_string_free(out, FALSE);
}

/* No search, grab or job of an album was queued: what the switch off
 * means. */
static void
assert_nothing_sought(Fixture *fx)
{
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE kind LIKE 'music.%%' AND kind NOT IN ('music.identify',"
		" 'music.schedule')"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_search"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 0);
}

/* ── Recognized ─────────────────────────────────────────────────── */

/* Spec (music): Release id; and requirement 7: adding it again shows it in
 * the library. */
static void
test_release_id(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autofree gchar *how = NULL;
	AxisMusicAdd add;
	gint64 album;
	gint64 title;
	gint64 again = 0;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, with_release, 1, 12);
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	/* One look-up, of that release. */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 1);
	album = n(fx, "SELECT album_id FROM music_disk_unit WHERE path = '" ALBUM_DIR "'");
	g_assert_cmpint(album, >, 0);
	how = q(fx, "SELECT added_how || ' ' || get_missing || ' ' || coalesce(folder, '-') FROM music_album WHERE id = %"
		G_GINT64_FORMAT, album);
	g_assert_cmpstr(how, ==, "on_disk false " ALBUM_DIR);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id"
		" WHERE a.id = %" G_GINT64_FORMAT " AND r.mbid = '" AXIS_TEST_MB_C1 "'", album), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT " AND came = 'identify'"
		" AND tags = 'own' AND format LIKE 'MP3%%'", album), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_artist_folder WHERE folder = 'Bo Sample'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_event WHERE album_id = %" G_GINT64_FORMAT
		" AND kind = 'identified'", album), ==, 1);
	assert_nothing_sought(fx);
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_no_error(error);
	g_assert_nonnull(facts);
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_IN_LIBRARY);

	/* Added again: refused, with the album that is in the library. */
	title = n(fx, "SELECT title_id FROM music_album WHERE id = %" G_GINT64_FORMAT, album);
	memset(&add, 0, sizeof(add));
	add.title_id = title;
	add.root_id = fx->root_id;
	g_assert_false(axis_music_add(fx->music, &add, "root", &again, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXISTS);
	g_assert_cmpint(again, ==, album);
	assert_nothing_sought(fx);
}

/* Spec (music): Nothing written; Tags without ids; Read once. */
static void
test_nothing_written(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *read_at = NULL;
	g_autofree gchar *read_again = NULL;
	AxisMusicIdentifyReport report;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	make_tracks(fx, "Bo Sample/Loose", plain, 1, 2);
	make_file(fx, ALBUM_DIR "/folder.jpg", 64);
	scan(fx);
	before = snapshot(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	/* (Two songs, one of which fits only in part: not asked about.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'asked'"), ==, 0);
	after = snapshot(fx);
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
	assert_nothing_sought(fx);

	/* A scan again, nothing changed: no file is read again. */
	read_at = q(fx, "SELECT max(read_at) FROM music_disk_file");
	scan(fx);
	report = identify(fx);
	g_assert_cmpuint(report.read, ==, 0);
	read_again = q(fx, "SELECT max(read_at) FROM music_disk_file");
	g_assert_cmpstr(read_again, ==, read_at);
	assert_unit(fx, ALBUM_DIR, "sure -");
	g_free(after);
	after = snapshot(fx);
	g_assert_cmpstr(after, ==, before);
}

/* Spec (music): Switch off. */
static void
test_switch_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, plain, 1, 9);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	album = n(fx, "SELECT album_id FROM music_disk_unit WHERE path = '" ALBUM_DIR "'");
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_PARTLY);
	g_assert_false(facts->get_missing);
	g_assert_cmpint(facts->songs, ==, 9);
	assert_nothing_sought(fx);
}

/* Spec (music): An album Axis manages already. */
static void
test_managed_already(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;
	AxisMusicAdd add;
	g_autofree gchar *kept = NULL;
	gint64 title;
	gint64 album = 0;
	gint64 profile;

	(void)data;
	if (!tools(fx))
		return;
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "Copperfen Nights", 0,
		WAIT, &answer, &error));
	g_assert_no_error(error);
	axis_meta_search_answer_clear(&answer);
	title = n(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");
	profile = n(fx, "SELECT id FROM music_profile WHERE name = 'Lossless'");
	memset(&add, 0, sizeof(add));
	add.title_id = title;
	add.root_id = fx->root_id;
	add.profile_id = profile;
	g_assert_true(axis_music_add(fx->music, &add, "root", &album, &error));
	g_assert_no_error(error);
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	g_assert_cmpint(n(fx, "SELECT album_id FROM music_disk_unit WHERE path = '" ALBUM_DIR "'"), ==, album);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT, album), ==, 12);
	kept = q(fx, "SELECT get_missing || ' ' || (profile_id = %" G_GINT64_FORMAT ") || ' ' || added_how FROM"
		" music_album WHERE id = %" G_GINT64_FORMAT, profile, album);
	g_assert_cmpstr(kept, ==, "true true by_hand");
}

/* ── Folders ────────────────────────────────────────────────────── */

/* Spec (music): Disc folders. */
static void
test_disc_folders(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Bo Sample/Copperfen Nights/CD1", plain, 1, 6);
	make_tracks(fx, "Bo Sample/Copperfen Nights/CD2", plain, 7, 12);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT files FROM music_disk_unit WHERE path = 'Bo Sample/Copperfen Nights'"), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending'"), ==, 0);
}

/* Spec (music): Two albums in one folder. */
static void
test_two_albums(Fixture *fx, gconstpointer data)
{
	static const gchar *const other[] = { "-a", "Bo Sample", "-A", "Tidewater Almanac", NULL };
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Bo Sample/Mixed", plain, 1, 6);
	make_tracks(fx, "Bo Sample/Mixed", other, 7, 12);
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	assert_unit(fx, "Bo Sample/Mixed", "not_recognized two_albums");
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'asked'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
}

/* Spec (music): Songs on their own. */
static void
test_songs_on_their_own(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	make_tracks(fx, "Bo Sample", plain, 13, 15);
	make_tracks(fx, "", plain, 1, 1);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Bo Sample", "not_recognized songs");
	assert_unit(fx, "", "not_recognized songs");
	g_assert_cmpint(n(fx, "SELECT files FROM music_disk_unit WHERE path = 'Bo Sample'"), ==, 3);
	assert_unit(fx, ALBUM_DIR, "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'asked'"), ==, 0);
	/* (Songs on their own are not read.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file"), ==, 12);
}

/* Spec (music): Thousands of files (above the limit of 200, made up as
 * files that are not audio: none is read). */
static void
test_too_many(Fixture *fx, gconstpointer data)
{
	guint before;
	guint i;

	(void)data;
	for (i = 1; i <= 201; i++) {
		g_autofree gchar *rel = g_strdup_printf("Bo Sample/Everything/%03u - Song.mp3", i);

		make_file(fx, rel, 16);
	}
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	assert_unit(fx, "Bo Sample/Everything", "not_recognized too_many");
	g_assert_cmpint(n(fx, "SELECT files FROM music_disk_unit WHERE path = 'Bo Sample/Everything'"), ==, 201);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file"), ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
}

/* Spec (music): Odd tags: a title of 5,000 bytes, a newline, bytes that are
 * not UTF-8, in tags and in a folder's name. */
static void
test_odd_tags(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *long_title = g_strnfill(5000, 'x');
	const gchar *odd[] = { "-a", "Bo \xff Sample", "-A", "Copperfen\nNights", "-t", long_title, NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) units = NULL;
	gint64 total = 0;
	guint i;
	guint k;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Bo Sample/Copperfen\nNights \xfe", odd, 1, 12);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE kind = 'album'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending'"), ==, 0);
	/* The long value left out, the others valid text without control
	 * characters. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE ok"), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE title IS NOT NULL"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE album ~ '[[:cntrl:]]' OR artist ~"
		" '[[:cntrl:]]'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE shown ~ '[[:cntrl:]]' OR reason ~"
		" '[[:cntrl:]]' OR read_album ~ '[[:cntrl:]]' OR name_album ~ '[[:cntrl:]]'"), ==, 0);
	for (i = 0; i < 4; i++) {
		static const gchar *const states[] = { "sure", "asked", "not_recognized", "pending" };

		g_assert_true(axis_music_disk_list(fx->music, states[i], 0, 0, 10, &units, &total, &error));
		g_assert_no_error(error);
		for (k = 0; k < units->len; k++) {
			const AxisMusicDiskUnit *unit = g_ptr_array_index(units, k);

			g_assert_true(g_utf8_validate(unit->shown, -1, NULL));
			g_assert_null(strchr(unit->shown, '\n'));
			g_assert_true(unit->reason == NULL || g_utf8_validate(unit->reason, -1, NULL));
		}
		g_clear_pointer(&units, g_ptr_array_unref);
	}
}

/* ── Asked ──────────────────────────────────────────────────────── */

/* Spec (music): Two groups; An answer. */
static void
test_two_groups_asked(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) units = NULL;
	const AxisMusicDiskUnit *unit;
	gint64 total = 0;
	gint64 duo;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	g_atomic_int_set(&fx->mb->two_groups, 1);
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "asked two_groups");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
	id = unit_id(fx, ALBUM_DIR);
	g_assert_true(axis_music_disk_list(fx->music, "asked", 0, 0, 10, &units, &total, &error));
	g_assert_no_error(error);
	g_assert_cmpint(total, ==, 1);
	unit = g_ptr_array_index(units, 0);
	g_assert_cmpuint(unit->candidates->len, ==, 2);

	/* Not one of its answers: refused. */
	g_assert_false(axis_music_disk_answer(fx->music, id, 999999, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID);
	g_clear_error(&error);

	/* "It is" the duo's: written, and the job queued; the page acts on
	 * nothing. */
	duo = n(fx, "SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_MB_B10 "'");
	g_assert_true(axis_music_disk_answer(fx->music, id, duo, "root", &error));
	g_assert_no_error(error);
	assert_unit(fx, ALBUM_DIR, "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM job WHERE kind = 'music.identify' AND state = 'queued'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure person");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE title_id = %" G_GINT64_FORMAT " AND NOT get_missing",
		duo), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN music_album a ON a.id = f.album_id"
		" WHERE a.title_id = %" G_GINT64_FORMAT, duo), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_event WHERE kind = 'identified' AND by_user = 'root'"), ==, 1);
	assert_nothing_sought(fx);
}

/* Spec (music): None of these. */
static void
test_none_of_these(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	g_atomic_int_set(&fx->mb->two_groups, 1);
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "asked two_groups");
	id = unit_id(fx, ALBUM_DIR);
	g_assert_true(axis_music_disk_answer(fx->music, id, 0, "root", &error));
	g_assert_no_error(error);
	assert_unit(fx, ALBUM_DIR, "not_recognized none_of_these");
	/* Answered once: a second answer is refused. */
	g_assert_false(axis_music_disk_answer(fx->music, id, 0, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	/* Later runs, and a scan of a changed folder, leave it so. */
	(void)identify(fx);
	make_tracks(fx, ALBUM_DIR, plain, 13, 13);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "not_recognized none_of_these");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
}

/* "Search for its album": a person's search, ahead of the others. */
static void
test_person_search(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	static const gchar *const untitled[] = { "-n", NULL };
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	/* No tags, and a folder's name that says nothing. */
	make_tracks(fx, "Unsorted/Folder 0001", untitled, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Unsorted/Folder 0001", "not_recognized no_match");
	id = unit_id(fx, "Unsorted/Folder 0001");
	g_assert_false(axis_music_disk_search(fx->music, id, "Bo Sample", "", "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_true(axis_music_disk_search(fx->music, id, "Bo Sample", "Copperfen Nights", "root", &error));
	g_assert_no_error(error);
	assert_unit(fx, "Unsorted/Folder 0001", "pending -");
	(void)identify(fx);
	assert_unit(fx, "Unsorted/Folder 0001", "sure person");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 12);
	assert_nothing_sought(fx);
}

/* ── Pace ───────────────────────────────────────────────────────── */

/* Spec (music): Release ids first; MusicBrainz away; Restart: a run that
 * MusicBrainz does not answer leaves both folders as they were, the one
 * whose files carry a release id tried first; the run after it (as after a
 * restart: what was done is in the database only) takes them both. */
static void
test_release_ids_first(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	axis_test_musicbrainz_failing(fx->mb, 1000);
	report = identify(fx);
	g_assert_true(report.away);
	assert_unit(fx, "A Folder/Copperfen Nights", "pending -");
	assert_unit(fx, "Z Folder/Copperfen Nights", "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'Z Folder/Copperfen Nights'"
		" AND retry_after IS NOT NULL AND has_release_id"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'A Folder/Copperfen Nights'"
		" AND retry_after IS NULL"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'not_recognized'"), ==, 0);
	/* Within the wait, nothing is asked again. */
	report = identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "pending -");

	g_atomic_int_set(&fx->mb->failing, 0);
	g_free(q(fx, "UPDATE music_disk_unit SET retry_after = NULL RETURNING id"));
	report = identify(fx);
	g_assert_false(report.away);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure -");
	/* (The other is the same album: a second copy, linked to none of its
	 * songs.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 12);
}

/* ── Missing songs ──────────────────────────────────────────────── */

/* Spec (music): The list. */
static void
test_missing_list(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) albums = NULL;
	gint64 total = 0;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, plain, 1, 10);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	g_assert_true(axis_music_missing_list(fx->music, 3, NULL, 0, 10, &albums, &total, &error));
	g_assert_no_error(error);
	g_assert_cmpint(total, ==, 1);
	g_assert_cmpint(((const AxisMusicMissing *)g_ptr_array_index(albums, 0))->songs, ==, 10);
	g_assert_cmpint(((const AxisMusicMissing *)g_ptr_array_index(albums, 0))->tracks, ==, 12);
	g_clear_pointer(&albums, g_ptr_array_unref);
	g_assert_true(axis_music_missing_list(fx->music, 1, NULL, 0, 10, &albums, &total, &error));
	g_assert_no_error(error);
	g_assert_cmpint(total, ==, 0);
	g_clear_pointer(&albums, g_ptr_array_unref);
	g_assert_true(axis_music_missing_list(fx->music, 0, NULL, 0, 10, &albums, &total, &error));
	g_assert_no_error(error);
	g_assert_cmpint(total, ==, 1);
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-id", Fixture, NULL, test_release_id);
	AXIS_TEST_ADD_DB_CASE("/music/identify/nothing-written", Fixture, NULL, test_nothing_written);
	AXIS_TEST_ADD_DB_CASE("/music/identify/switch-off", Fixture, NULL, test_switch_off);
	AXIS_TEST_ADD_DB_CASE("/music/identify/managed-already", Fixture, NULL, test_managed_already);
	AXIS_TEST_ADD_DB_CASE("/music/identify/disc-folders", Fixture, NULL, test_disc_folders);
	AXIS_TEST_ADD_DB_CASE("/music/identify/two-albums", Fixture, NULL, test_two_albums);
	AXIS_TEST_ADD_DB_CASE("/music/identify/songs-on-their-own", Fixture, NULL, test_songs_on_their_own);
	AXIS_TEST_ADD_DB_CASE("/music/identify/too-many", Fixture, NULL, test_too_many);
	AXIS_TEST_ADD_DB_CASE("/music/identify/odd-tags", Fixture, NULL, test_odd_tags);
	AXIS_TEST_ADD_DB_CASE("/music/identify/two-groups-asked", Fixture, NULL, test_two_groups_asked);
	AXIS_TEST_ADD_DB_CASE("/music/identify/none-of-these", Fixture, NULL, test_none_of_these);
	AXIS_TEST_ADD_DB_CASE("/music/identify/person-search", Fixture, NULL, test_person_search);
	AXIS_TEST_ADD_DB_CASE("/music/identify/restart", Fixture, NULL, test_release_ids_first);
	AXIS_TEST_ADD_DB_CASE("/music/identify/missing-list", Fixture, NULL, test_missing_list);
	return g_test_run();
}
