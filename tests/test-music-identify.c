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
 * (requirement 7 of the stage's brief).  And the rules of the review of
 * pull request 207: a folder of one or two songs of an album; the edition
 * all its files fit; a Bonus folder and discs named in the album tag; an
 * album at any depth; a person's answer that links only the files that
 * fit; a file that cannot be opened and a folder MusicBrainz does not
 * answer for, which wait without stopping the others; a release id the
 * files do not fit; files rewritten in place; a folder the scan missed; a
 * compilation of Various Artists.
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

#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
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

/* One track made in @rel by the generator, @spec NUMBER:SECONDS:TITLE. */
static void
make_track(
	Fixture            *fx,
	const gchar        *rel,
	const gchar *const *options,
	const gchar        *spec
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
	g_ptr_array_add(argv, g_strdup(spec));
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
		} else if ((st.st_mode & 0444) == 0) {
			/* (A file no one may read: its mode, size and time stand for it.) */
			g_string_append(out, " unreadable\n");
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
	gint64 deluxe;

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
	/* (A release the person chose: the album still gets its folder, review
	 * finding 12.) */
	g_assert_true(axis_music_fetch_releases(fx->music, title, NULL, &error));
	g_assert_no_error(error);
	deluxe = n(fx, "SELECT id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "'");
	g_assert_true(axis_music_choose_release(fx->music, album, deluxe, "root", &error));
	g_assert_no_error(error);
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	g_assert_cmpint(n(fx, "SELECT album_id FROM music_disk_unit WHERE path = '" ALBUM_DIR "'"), ==, album);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE album_id = %" G_GINT64_FORMAT, album), ==, 12);
	kept = q(fx, "SELECT get_missing || ' ' || (profile_id = %" G_GINT64_FORMAT ") || ' ' || added_how || ' '"
		" || (chosen_release_id = %" G_GINT64_FORMAT ") || ' ' || coalesce(folder, '-') FROM music_album WHERE id = %"
		G_GINT64_FORMAT, profile, deluxe, album);
	g_assert_cmpstr(kept, ==, "true true by_hand true " ALBUM_DIR);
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

/* Spec (music): Release ids first: the folder whose files carry a release
 * id is matched first, so the one answer of 500 the stand-in gives is its
 * look-up's; it waits, with why, and the other folder goes on. */
static void
test_release_ids_first(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) units = NULL;
	const AxisMusicDiskUnit *unit;
	gint64 total = 0;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	axis_test_musicbrainz_failing(fx->mb, 1);
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "pending -");
	assert_unit(fx, "A Folder/Copperfen Nights", "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'Z Folder/Copperfen Nights'"
		" AND retry_after > now() AND attempts = 1 AND has_release_id AND problem LIKE 'MusicBrainz did not answer%%'"),
		==, 1);
	/* Shown on Music on disk, with why it waits. */
	g_assert_true(axis_music_disk_list(fx->music, "pending", 0, 0, 10, &units, &total, &error));
	g_assert_no_error(error);
	g_assert_cmpint(total, ==, 1);
	unit = g_ptr_array_index(units, 0);
	g_assert_true(unit->waits);
	g_assert_nonnull(unit->problem);
	g_assert_nonnull(strstr(unit->problem, "MusicBrainz did not answer"));

	/* Its wait over: the same album, whose songs are linked in the other
	 * folder. */
	g_free(q(fx, "UPDATE music_disk_unit SET retry_after = NULL RETURNING id"));
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 12);
	assert_nothing_sought(fx);
}

/* Spec (music): MusicBrainz away: no folder is given up on while it
 * answers none, however many runs; each waits, and the run stops after two
 * in a row. */
static void
test_musicbrainz_away(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;
	guint before;
	guint k;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "B Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	axis_test_musicbrainz_failing(fx->mb, 100000);
	report = identify(fx);
	g_assert_true(report.away);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending' AND retry_after > now()"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending' AND retry_after IS NULL"), ==, 1);
	/* Within the wait, nothing is asked again. */
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + 1);
	for (k = 0; k < AXIS_MUSIC_IDENTIFY_ATTEMPTS + 2; k++) {
		g_free(q(fx, "UPDATE music_disk_unit SET retry_after = NULL RETURNING id"));
		(void)identify(fx);
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'not_recognized'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending' AND problem IS NOT NULL"), ==, 3);
	/* (Their waits grew: MusicBrainz answering again is the test of
	 * release-ids-first, as the stand-in's provider now waits minutes.) */
	g_assert_cmpint(n(fx, "SELECT max(attempts) FROM music_disk_unit"), >, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
	axis_test_musicbrainz_failing(fx->mb, 0);
}

/* The time that a folder waits (ten minutes and more) has passed: its wait
 * is over, and so is the metadata layer's back-off after MusicBrainz's
 * failures, which that time outlasts (it lasts 10 minutes at most); the
 * failures in a row are kept.  Without the second, the next run finds
 * MusicBrainz still held back, and whether a look-up waits for the end or
 * is refused at once depends on how fast the test ran. */
static void
waits_over(Fixture *fx)
{
	g_free(q(fx, "UPDATE music_disk_unit SET retry_after = NULL RETURNING id"));
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
}

/* Review finding 6: a folder MusicBrainz never answers for waits longer
 * each time, goes after the others, never stops them, and is given up on
 * (not recognized, with why) once MusicBrainz answered for another folder
 * in the same run.  Each of its tries is a request that fails, as between
 * tries far apart. */
static void
test_one_folder_fails(Fixture *fx, gconstpointer data)
{
	static const gchar *const with_c3[] = {
		"-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", "-R", AXIS_TEST_MB_C3, NULL
	};
	g_autofree gchar *reason = NULL;
	gint64 wait = 0;
	guint asked;
	gint k;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "X Folder/Copperfen Nights", with_c3, 1, 10);
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	scan(fx);
	g_atomic_pointer_set(&fx->mb->failing_path, (gpointer)"/ws/2/release/" AXIS_TEST_MB_C3);
	(void)identify(fx);
	assert_unit(fx, "A Folder/Copperfen Nights", "sure -");
	assert_unit(fx, "X Folder/Copperfen Nights", "pending -");
	for (k = 1; k < AXIS_MUSIC_IDENTIFY_ATTEMPTS; k++) {
		gint64 now_wait = n(fx, "SELECT extract(epoch FROM retry_after - now())::bigint FROM music_disk_unit"
			" WHERE path = 'X Folder/Copperfen Nights'");

		g_assert_cmpint(n(fx, "SELECT attempts FROM music_disk_unit WHERE path = 'X Folder/Copperfen Nights'"), ==, k);
		g_assert_cmpint(now_wait, >, wait);
		wait = now_wait;
		waits_over(fx);
		asked = axis_test_musicbrainz_requests(fx->mb);
		(void)identify(fx);
		/* (Asked, and failed: not held back by the failures before.) */
		g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	}
	/* Alone, it is not given up on: nothing else was answered. */
	assert_unit(fx, "X Folder/Copperfen Nights", "pending -");
	/* With another folder answered in the same run, it is. */
	make_tracks(fx, "B Folder/Copperfen Nights", plain, 1, 12);
	scan(fx);
	waits_over(fx);
	(void)identify(fx);
	assert_unit(fx, "B Folder/Copperfen Nights", "sure second_copy");
	assert_unit(fx, "X Folder/Copperfen Nights", "not_recognized lookup_failed");
	reason = q(fx, "SELECT reason FROM music_disk_unit WHERE path = 'X Folder/Copperfen Nights'");
	g_assert_nonnull(strstr(reason, "MusicBrainz did not answer for it"));
	g_atomic_pointer_set(&fx->mb->failing_path, NULL);
	assert_nothing_sought(fx);
}

/* Review finding 6: the run stops at its time, and gives the metadata queue
 * up to a person's job after the folder it is at. */
static void
test_run_limits(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "B Folder/Copperfen Nights", plain, 1, 12);
	scan(fx);
	/* A run of no time: grouped, nothing read or asked. */
	axis_music_set_identify_run_ms(fx->music, 1);
	report = identify(fx);
	g_assert_cmpuint(report.looked, ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending'"), ==, 2);
	axis_music_set_identify_run_ms(fx->music, 0);
	/* A job of a person's waits on the metadata queue: one folder, then
	 * the run gives way. */
	g_free(q(fx, "INSERT INTO job (queue, kind, max_attempts) VALUES ('metadata', 'meta.made_up', 1) RETURNING id"));
	report = identify(fx);
	g_assert_true(report.yielded);
	g_assert_cmpuint(report.looked, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending'"), ==, 1);
	g_free(q(fx, "DELETE FROM job WHERE kind = 'meta.made_up' RETURNING id"));
	report = identify(fx);
	g_assert_false(report.yielded);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending'"), ==, 0);
}

/* Spec (music): Restart: a run cut short by its time, and then Axis started
 * again (a new module on the same database: what was done is in the
 * database only), which goes on where it was, and reads no file twice. */
static void
test_restart(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisMusic) again = NULL;
	g_autofree gchar *read_at = NULL;
	g_autofree gchar *read_later = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	AxisMusicIdentifyReport report;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "B Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "C Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	before = snapshot(fx);
	axis_music_set_identify_run_ms(fx->music, 40);
	report = identify(fx);
	g_assert_cmpuint(report.read, <=, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending'"), ==, 3);
	read_at = q(fx, "SELECT coalesce(string_agg(file_id || '@' || read_at, ',' ORDER BY file_id), '-')"
		" FROM music_disk_file");

	/* Axis again. */
	again = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	axis_music_set_probe(again, fx->probe);
	/* (Its module started, as the registry does.) */
	axis_meta_set_kind_enabled(fx->meta, AXIS_META_KIND_ALBUM, TRUE);
	g_assert_true(axis_music_identify_run(again, NULL, &report, &error));
	g_assert_no_error(error);
	g_test_message("again: grouped %u, read %u, looked %u: %u sure", report.grouped, report.read, report.looked,
		report.sure);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure'"), ==, 3);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 12);
	/* What the first run read was not read again. */
	if (g_strcmp0(read_at, "-") != 0) {
		read_later = q(fx, "SELECT string_agg(file_id || '@' || read_at, ',' ORDER BY file_id) FROM music_disk_file"
			" WHERE '%s' LIKE '%%' || file_id || '@%%'", read_at);
		g_assert_cmpstr(read_later, ==, read_at);
	}
	axis_music_stop(again);
	after = snapshot(fx);
	g_assert_cmpstr(after, ==, before);
	assert_nothing_sought(fx);
}

/* ── Partial folders, editions, layouts (the review's rules) ───────── */

/* Rule 1: one or two songs of an album, with its release id (MP3 and
 * FLAC) or with tags of album and artist only, are that album, sure: the
 * tracks without a file are no fault. */
static void
test_partial_folders(Fixture *fx, gconstpointer data)
{
	static const gchar *const flac_release[] = {
		"-a", "Bo Sample", "-A", "Copperfen Nights", "-R", AXIS_TEST_MB_C1, NULL
	};
	static const gchar *const mp3_plain[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "R1/Bo Sample -2019- Copperfen Nights", with_release, 3, 3);
	make_tracks(fx, "R2/Bo Sample -2019- Copperfen Nights", flac_release, 3, 4);
	make_tracks(fx, "P1/Bo Sample -2019- Copperfen Nights", plain, 5, 5);
	make_tracks(fx, "P2/Bo Sample -2019- Copperfen Nights", mp3_plain, 7, 8);
	make_tracks(fx, "Q2/Unsorted Things", mp3_plain, 9, 10);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "R1/Bo Sample -2019- Copperfen Nights", "sure -");
	assert_unit(fx, "R2/Bo Sample -2019- Copperfen Nights", "sure -");
	assert_unit(fx, "P1/Bo Sample -2019- Copperfen Nights", "sure -");
	assert_unit(fx, "P2/Bo Sample -2019- Copperfen Nights", "sure -");
	/* (Its folder's name says nothing, its tags agree and name it.) */
	assert_unit(fx, "Q2/Unsorted Things", "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 1);
	/* Tracks 3 and 4 once each: the second copy of track 3 is not linked. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 7);
	album = n(fx, "SELECT id FROM music_album");
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_PARTLY);
	g_assert_false(facts->get_missing);
	assert_nothing_sought(fx);
}

/* Rule 1: a song that fits the album and the single of its title track
 * alike is asked about, unless "track 1 of 12" or "of 1" settles it; a
 * second song settles it too. */
static void
test_single_or_album(Fixture *fx, gconstpointer data)
{
	static const gchar *const of12[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-T", "12", NULL };
	static const gchar *const of1[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-T", "1", NULL };
	gint64 single;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	g_atomic_int_set(&fx->mb->single, 1);
	make_tracks(fx, "One/Bo Sample -2019- Copperfen Nights", plain, 1, 1);
	make_tracks(fx, "Of12/Bo Sample -2019- Copperfen Nights", of12, 1, 1);
	make_tracks(fx, "Of1/Bo Sample -2019- Copperfen Nights", of1, 1, 1);
	make_tracks(fx, "Two/Bo Sample -2019- Copperfen Nights", plain, 1, 2);
	scan(fx);
	(void)identify(fx);
	single = n(fx, "SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_MB_B11 "'");
	album = n(fx, "SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_MB_B1 "'");
	g_assert_cmpint(single, >, 0);
	assert_unit(fx, "One/Bo Sample -2019- Copperfen Nights", "asked two_groups");
	assert_unit(fx, "Of12/Bo Sample -2019- Copperfen Nights", "sure -");
	assert_unit(fx, "Of1/Bo Sample -2019- Copperfen Nights", "sure -");
	assert_unit(fx, "Two/Bo Sample -2019- Copperfen Nights", "sure -");
	g_assert_cmpint(n(fx, "SELECT title_id FROM music_disk_unit WHERE path = 'Of12/Bo Sample -2019- Copperfen Nights'"),
		==, album);
	g_assert_cmpint(n(fx, "SELECT title_id FROM music_disk_unit WHERE path = 'Of1/Bo Sample -2019- Copperfen Nights'"),
		==, single);
	g_assert_cmpint(n(fx, "SELECT title_id FROM music_disk_unit WHERE path = 'Two/Bo Sample -2019- Copperfen Nights'"),
		==, album);
	g_atomic_int_set(&fx->mb->single, 0);
}

/* Rule 1: files that fit the album cleanly, in a folder whose name says
 * nothing, with album and artist tags on 2 of their 5 only, are asked
 * about ("It may be ..."): nothing beyond the tracks names the album.  With
 * the tags on 3 of the 5 they agree, and the folder is sure. */
static void
test_named_by_nothing(Fixture *fx, gconstpointer data)
{
	static const gchar *const titles_only[] = { "-y", "2019", NULL };

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Misc/Things", plain, 1, 2);
	make_tracks(fx, "Misc/Things", titles_only, 3, 5);
	make_tracks(fx, "Misc/Other Things", plain, 1, 3);
	make_tracks(fx, "Misc/Other Things", titles_only, 4, 5);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Misc/Things", "asked near");
	assert_unit(fx, "Misc/Other Things", "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN library_file l ON l.id = f.file_id"
		" WHERE l.rel_path LIKE 'Misc/Things/%%'"), ==, 0);
	assert_nothing_sought(fx);
}

/* Rule 2: the edition all the files fit (13 files: the deluxe edition of
 * 15, not the standard one of 12). */
static void
test_editions(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Bo Sample/Copperfen Nights Thirteen", plain, 1, 13);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Bo Sample/Copperfen Nights Thirteen", "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id"
		" WHERE r.mbid = '" AXIS_TEST_MB_C2 "'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 13);
}

/* Rule 2: between editions that fit alike (12 files fit the standard
 * edition and the deluxe one), the reference release, else the earliest,
 * else the one of the fewest tracks: the standard edition. */
static void
test_edition_standard(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id"
		" WHERE r.mbid = '" AXIS_TEST_MB_C1 "'"), ==, 1);
}

/* Rule 3: a Bonus folder, and discs whose album tags say "(Disc 1)" and
 * "[CD2]", are of the album; a folder below it that is not of it is a
 * folder of its own, and does not make the album "songs on their own". */
static void
test_album_parts(Fixture *fx, gconstpointer data)
{
	static const gchar *const d1[] = { "-a", "Bo Sample", "-A", "Copperfen Nights (Disc 1)", NULL };
	static const gchar *const d2[] = { "-a", "Bo Sample", "-A", "Copperfen Nights [CD2]", NULL };
	static const gchar *const other[] = { "-a", "Ann Example", "-A", "Tidewater Almanac", NULL };

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	make_tracks(fx, ALBUM_DIR "/Bonus", plain, 13, 15);
	make_tracks(fx, "Bo Sample/Copperfen Nights Discs/CD1", d1, 1, 6);
	make_tracks(fx, "Bo Sample/Copperfen Nights Discs/Disc 2", d2, 7, 12);
	make_tracks(fx, "Zed Example/Copperfen Nights/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Zed Example/Copperfen Nights/Live Takes", other, 1, 2);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT files FROM music_disk_unit WHERE path = '" ALBUM_DIR "'"), ==, 15);
	assert_unit(fx, ALBUM_DIR, "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id"
		" WHERE r.mbid = '" AXIS_TEST_MB_C2 "'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path LIKE 'Bo Sample/Copperfen Nights Discs%%'"),
		==, 1);
	g_assert_cmpint(n(fx, "SELECT files FROM music_disk_unit WHERE path = 'Bo Sample/Copperfen Nights Discs'"), ==, 12);
	assert_unit(fx, "Bo Sample/Copperfen Nights Discs", "sure second_copy");
	/* (Its files' album tags say the disc: the album is one.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'Bo Sample/Copperfen Nights Discs'"
		" AND read_album = 'Copperfen Nights'"), ==, 1);
	/* (Named after the album's own folder: the folder above is the
	 * album's, and its other folder is reported on its own.) */
	g_assert_cmpint(n(fx, "SELECT files FROM music_disk_unit WHERE path = 'Zed Example/Copperfen Nights/Live Takes'"),
		==, 2);
	g_assert_cmpint(n(fx, "SELECT files FROM music_disk_unit WHERE path = 'Zed Example/Copperfen Nights/Copperfen"
		" Nights'"), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE code = 'songs'"), ==, 0);
}

/* Rule 4: an album at any depth, below a genre's folder: its folder and its
 * artist's are where its files are; the genre's is no artist's. */
static void
test_deep_layout(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Rock/Bo Sample/Copperfen Nights", plain, 1, 9);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Rock/Bo Sample/Copperfen Nights", "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE folder = 'Rock/Bo Sample/Copperfen Nights'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_artist_folder WHERE folder = 'Rock/Bo Sample'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_artist_folder WHERE folder = 'Rock'"), ==, 0);
}

/* Rule 5: "It is ..." links the files that are its tracks, and leaves the
 * other named and unlinked; the album's songs are those linked. */
static void
test_answer_links_fitting(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	g_autofree gchar *reason = NULL;
	gint64 id;
	gint64 title;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, plain, 1, 11);
	make_track(fx, ALBUM_DIR, plain, "12:250:Some Other Song");
	scan(fx);
	(void)identify(fx);
	/* (Its twelfth file is track 12 by its number only.) */
	assert_unit(fx, ALBUM_DIR, "asked near");
	id = unit_id(fx, ALBUM_DIR);
	title = n(fx, "SELECT candidates[1] FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_true(axis_music_disk_answer(fx->music, id, title, "root", &error));
	g_assert_no_error(error);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure person");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 11);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.rel_path LIKE '%%Some Other Song%%'"), ==, 0);
	reason = q(fx, "SELECT reason FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_nonnull(strstr(reason, "12 - Some Other Song.flac"));
	album = n(fx, "SELECT album_id FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_no_error(error);
	g_assert_cmpint(facts->songs, ==, 11);
	g_assert_cmpint(axis_album_derive(facts, NULL), ==, AXIS_ALBUM_PARTLY);
}

/* Rule 6: a file Axis may not open is recorded with why, its folder waits
 * and is shown, and the other folders go on; after its tries, the folder
 * is matched with the files that were read. */
static void
test_unopenable_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) units = NULL;
	g_autofree gchar *locked = NULL;
	g_autofree gchar *reason = NULL;
	gint64 total = 0;
	gint k;

	(void)data;
	if (!tools(fx))
		return;
	if (geteuid() == 0) {
		g_test_skip("a file's mode does not keep root from opening it");
		return;
	}
	make_tracks(fx, "A Artist/A Album", plain, 1, 2);
	make_tracks(fx, "B Artist/Copperfen Nights", plain, 1, 12);
	locked = g_build_filename(fx->music_dir, "A Artist/A Album/01 - Copperfen Nights.flac", NULL);
	scan(fx);
	g_assert_cmpint(g_chmod(locked, 0000), ==, 0);
	(void)identify(fx);
	assert_unit(fx, "B Artist/Copperfen Nights", "sure -");
	assert_unit(fx, "A Artist/A Album", "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE problem IS NOT NULL AND NOT ok"), ==, 1);
	g_assert_true(axis_music_disk_list(fx->music, "pending", 0, 0, 10, &units, &total, &error));
	g_assert_no_error(error);
	g_assert_cmpint(total, ==, 1);
	g_assert_true(((const AxisMusicDiskUnit *)g_ptr_array_index(units, 0))->waits);
	g_assert_nonnull(strstr(((const AxisMusicDiskUnit *)g_ptr_array_index(units, 0))->problem,
		"01 - Copperfen Nights.flac"));
	for (k = 1; k < AXIS_MUSIC_IDENTIFY_ATTEMPTS; k++) {
		g_free(q(fx, "UPDATE music_disk_unit SET retry_after = NULL RETURNING id"));
		(void)identify(fx);
	}
	g_assert_cmpint(g_chmod(locked, 0644), ==, 0);
	/* (Matched with the song it could read, which its tags name.) */
	assert_unit(fx, "A Artist/A Album", "sure second_copy");
	reason = q(fx, "SELECT coalesce(reason, '-') FROM music_disk_unit WHERE path = 'A Artist/A Album'");
	g_test_message("%s", reason);
}

/* Rule 8: a release id the files do not fit (songs 13 to 15 tagged with
 * the standard edition's id): its group's other editions and the tags'
 * search are weighed, and the album is asked about, not taken. */
static void
test_release_id_not_fitting(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Bo Sample/Copperfen Extras", with_release, 13, 15);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Bo Sample/Copperfen Extras", "asked release_other");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/* Rule 7: a file rewritten in place, its size the same and its time not,
 * is read again; a folder the scan misses keeps a person's answer, and is
 * itself again when it is back. */
static void
test_changed_and_missed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = g_build_filename(fx->music_dir, ALBUM_DIR "/01 - Copperfen Nights.flac", NULL);
	g_autofree gchar *away = g_build_filename(fx->disk, "away", NULL);
	g_autofree gchar *album_dir = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *album_away = g_build_filename(fx->disk, "away", "album", NULL);
	g_autofree gchar *ann_dir = g_build_filename(fx->music_dir, "Ann Example", NULL);
	g_autofree gchar *ann_away = g_build_filename(fx->disk, "away", "ann", NULL);
	g_autofree gchar *read_at = NULL;
	g_autofree gchar *read_again = NULL;
	struct timespec times[2];
	AxisMusicIdentifyReport report;
	gint64 duo;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	g_atomic_int_set(&fx->mb->two_groups, 1);
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	make_tracks(fx, "Ann Example/Copperfen Nights", plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Ann Example/Copperfen Nights", "asked two_groups");
	/* A person's answers: "none of these" for one, "It is" for the other. */
	g_assert_true(axis_music_disk_answer(fx->music, unit_id(fx, "Ann Example/Copperfen Nights"), 0, "root", &error));
	g_assert_no_error(error);
	duo = n(fx, "SELECT id FROM meta_title WHERE provider_id = '" AXIS_TEST_MB_B10 "'");
	id = unit_id(fx, ALBUM_DIR);
	g_assert_true(axis_music_disk_answer(fx->music, id, duo, "root", &error));
	g_assert_no_error(error);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure person");

	/* Rewritten in place: the same size, another time. */
	read_at = q(fx, "SELECT read_at FROM music_disk_file m JOIN library_file f ON f.id = m.file_id"
		" WHERE f.rel_path = '" ALBUM_DIR "/01 - Copperfen Nights.flac'");
	times[0].tv_sec = 1700000000;
	times[0].tv_nsec = 0;
	times[1] = times[0];
	g_assert_cmpint(utimensat(AT_FDCWD, path, times, 0), ==, 0);
	scan(fx);
	report = identify(fx);
	g_assert_cmpuint(report.read, >=, 1);
	read_again = q(fx, "SELECT read_at FROM music_disk_file m JOIN library_file f ON f.id = m.file_id"
		" WHERE f.rel_path = '" ALBUM_DIR "/01 - Copperfen Nights.flac'");
	g_assert_cmpstr(read_again, !=, read_at);

	/* Missed by a scan: kept, out of the lists. */
	g_free(q(fx, "UPDATE music_disk_unit SET decided_by = 'root' WHERE id = %" G_GINT64_FORMAT " RETURNING id", id));
	g_assert_cmpint(g_mkdir_with_parents(away, 0755), ==, 0);
	g_assert_cmpint(g_rename(album_dir, album_away), ==, 0);
	g_assert_cmpint(g_rename(ann_dir, ann_away), ==, 0);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE gone_at IS NOT NULL"), ==, 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE code = 'none_of_these'"), ==, 1);
	/* Back. */
	g_assert_cmpint(g_rename(album_away, album_dir), ==, 0);
	g_assert_cmpint(g_rename(ann_away, ann_dir), ==, 0);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE gone_at IS NOT NULL"), ==, 0);
	assert_unit(fx, "Ann Example/Copperfen Nights", "not_recognized none_of_these");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT " AND decided_by = 'root'",
		id), ==, 1);
	g_atomic_int_set(&fx->mb->two_groups, 0);
}

/* A compilation of Various Artists: its album artist tag says so, each
 * song's artist is its own. */
static void
test_various_artists(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *artist;
		const gchar *spec;
	} songs[] = {
		{ "Bo Sample", "1:186:Tidewater" }, { "Ann Example", "2:188:Example Bay" },
		{ "Cy Placeholder", "3:189:Paper Boats" }, { "Ann Example", "4:191:Marrowfield" },
	};
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	g_atomic_int_set(&fx->mb->various, 1);
	for (i = 0; i < G_N_ELEMENTS(songs); i++) {
		const gchar *options[] = { "-f", "mp3", "-a", songs[i].artist, "-b", "VA", "-A", "Harbour Songs", NULL };

		make_track(fx, "Compilations/Harbour Songs", options, songs[i].spec);
	}
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Compilations/Harbour Songs", "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 4);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE folder = 'Compilations/Harbour Songs'"), ==, 1);
	/* (A folder of compilations is no artist's.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_artist_folder"), ==, 0);
	g_atomic_int_set(&fx->mb->various, 0);
}

/* Spec (music): Nothing written, on every path: the job, each answer on
 * Music on disk ("It is", "None of these", a search), and a run cut short
 * and taken up again (second review, finding 10: the short run is seen to
 * stop before it is done, and a file no one may read is among them). */
static void
test_nothing_written_anywhere(Fixture *fx, gconstpointer data)
{
	static const gchar *const untitled[] = { "-n", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *locked = NULL;
	AxisMusicIdentifyReport report;
	gint64 duo;

	(void)data;
	if (!tools(fx))
		return;
	g_atomic_int_set(&fx->mb->two_groups, 1);
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	make_tracks(fx, "Ann Example/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Rock/Bo Sample/Copperfen Nights", with_release, 1, 3);
	make_tracks(fx, "Unsorted/Folder 0001", untitled, 1, 12);
	make_track(fx, ALBUM_DIR, plain, "13:250:Some Other Song");
	make_file(fx, ALBUM_DIR "/folder.jpg", 64);
	make_track(fx, "Locked/Example Folder", plain, "14:251:Locked Song");
	locked = g_build_filename(fx->music_dir, "Locked/Example Folder/14 - Locked Song.flac", NULL);
	g_assert_true(g_file_test(locked, G_FILE_TEST_IS_REGULAR));
	scan(fx);
	/* (Root may read a file of mode 0000 all the same: then it is only a
	 * file like the others.) */
	g_assert_cmpint(g_chmod(locked, 0000), ==, 0);
	before = snapshot(fx);
	axis_music_set_identify_run_ms(fx->music, 40);
	report = identify(fx);
	/* (Cut short: of the four folders that can be read, some are not
	 * matched yet, and the next run takes them up.) */
	g_assert_cmpuint(report.read + report.looked, <, 8);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending'"
		" AND path <> 'Locked/Example Folder'"), >, 0);
	axis_music_set_identify_run_ms(fx->music, 0);
	report = identify(fx);
	g_assert_cmpuint(report.looked, >, 0);
	after = snapshot(fx);
	g_assert_cmpstr(after, ==, before);
	duo = n(fx, "SELECT candidates[1] FROM music_disk_unit WHERE path = '" ALBUM_DIR "'");
	g_assert_cmpint(duo, >, 0);
	g_assert_true(axis_music_disk_answer(fx->music, unit_id(fx, ALBUM_DIR), duo, "root", &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_disk_answer(fx->music, unit_id(fx, "Ann Example/Copperfen Nights"), 0, "root", &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_disk_search(fx->music, unit_id(fx, "Unsorted/Folder 0001"), "Bo Sample", "Copperfen Nights",
		"root", &error));
	g_assert_no_error(error);
	(void)identify(fx);
	g_free(after);
	after = snapshot(fx);
	g_assert_cmpstr(after, ==, before);
	assert_unit(fx, ALBUM_DIR, "sure person");
	assert_nothing_sought(fx);
	g_atomic_int_set(&fx->mb->two_groups, 0);
	g_assert_cmpint(g_chmod(locked, 0644), ==, 0);
}

/* ── The album's folder (second review, rule B) ─────────────────── */

/* The album's recorded folder, "-" when it has none. */
static gchar *
album_folder(Fixture *fx)
{
	return q(fx, "SELECT coalesce(string_agg(coalesce(folder, '-'), ','), 'no album') FROM music_album");
}

/*
 * (Rule B.)  The album's folder is recorded only when it is beyond doubt,
 * layout by layout: the folder named for the album, even beside a stray
 * song of it elsewhere; else the folder that holds most of its songs; and
 * none for a stray song alone, a folder at the top of the Music folder, two
 * folders named for it, or a folder that holds songs of other albums too.
 * A stray song is linked to the album all the same.
 */
static void
test_album_folder_choice(Fixture *fx, gconstpointer data)
{
	static const gchar *const cn[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", NULL };
	static const gchar *const ta[] = { "-f", "mp3", "-a", "Bo Sample", "-A", "Tidewater Almanac", NULL };
	const gchar *layout = data;
	g_autofree gchar *folder = NULL;
	const gchar *want = NULL;
	gint64 songs = 0;

	if (!tools(fx))
		return;
	if (strcmp(layout, "named-and-stray") == 0) {
		make_tracks(fx, "Bo Sample/Copperfen Nights", cn, 1, 6);
		make_tracks(fx, "Bo Sample/A Night Drive", cn, 9, 9);
		want = "Bo Sample/Copperfen Nights";
		songs = 7;
	} else if (strcmp(layout, "stray-only") == 0) {
		make_tracks(fx, "Bo Sample/A Night Drive", cn, 9, 9);
		want = "-";
		songs = 1;
	} else if (strcmp(layout, "most") == 0) {
		make_tracks(fx, "Bo Sample/Rips 2019", cn, 1, 8);
		make_tracks(fx, "Bo Sample/A Night Drive", cn, 9, 9);
		want = "Bo Sample/Rips 2019";
		songs = 9;
	} else if (strcmp(layout, "another-name") == 0) {
		/* (The catalogue knows the artist's other album, as after the
		 * artist's albums were fetched.) */
		g_free(q(fx, "WITH a AS (INSERT INTO meta_music_artist (mbid, name) VALUES ('" AXIS_TEST_MB_A1 "', 'Bo Sample')"
			" ON CONFLICT (mbid) DO UPDATE SET name = excluded.name RETURNING id), t AS (INSERT INTO meta_title (kind,"
			" title, provider, provider_id) VALUES ('album', 'Tidewater Almanac', 'musicbrainz', '" AXIS_TEST_MB_B2 "')"
			" RETURNING id) INSERT INTO meta_music_credit (title_id, position, artist_id) SELECT t.id, 0, a.id FROM t, a"
			" RETURNING id"));
		make_tracks(fx, "Bo Sample/Tidewater Almanac", cn, 1, 8);
		make_tracks(fx, "Bo Sample/A Night Drive", cn, 9, 9);
		want = "-";
		songs = 9;
	} else if (strcmp(layout, "two-named") == 0) {
		make_tracks(fx, "Bo Sample/Copperfen Nights", cn, 1, 3);
		make_tracks(fx, "Bo Sample/Bo Sample - Copperfen Nights", cn, 4, 6);
		want = "-";
		songs = 6;
	} else if (strcmp(layout, "top") == 0) {
		make_tracks(fx, "Copperfen Nights", cn, 1, 6);
		want = "-";
		songs = 6;
	} else if (strcmp(layout, "mixed") == 0) {
		make_tracks(fx, "Bo Sample/Copperfen Nights", cn, 1, 12);
		make_track(fx, "Bo Sample/Copperfen Nights", ta, "13:201:Example Tide");
		want = "-";
		songs = 12;
	} else {
		g_assert_not_reached();
	}
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	if (strcmp(layout, "mixed") == 0) {
		/* (Its song of another album keeps it from being sure: the person
		 * says it is the album.) */
		g_autoptr(GError) error = NULL;
		gint64 title = n(fx, "SELECT candidates[1] FROM music_disk_unit WHERE path = 'Bo Sample/Copperfen Nights'");

		g_assert_cmpint(title, >, 0);
		g_assert_true(axis_music_disk_answer(fx->music, unit_id(fx, "Bo Sample/Copperfen Nights"), title, "root",
			&error));
		g_assert_no_error(error);
		(void)identify(fx);
		assert_unit(fx, "Bo Sample/Copperfen Nights", "sure person");
		g_assert_cmpint(n(fx, "SELECT others FROM music_disk_unit WHERE path = 'Bo Sample/Copperfen Nights'"), ==, 1);
	}
	{
		g_autofree gchar *units = q(fx, "SELECT string_agg(path || ' ' || state || ' ' || coalesce(code, '-') || ' others '"
			" || others, '; ' ORDER BY path) FROM music_disk_unit");

		g_test_message("%s: %s", layout, units);
	}
	folder = album_folder(fx);
	g_assert_cmpstr(folder, ==, want);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, songs);
}

/* ── The history's kinds (second review, finding 9) ─────────────── */

/* Every kind of music_event the code writes. */
static const gchar *const event_kinds[] = {
	"abandoned", "added", "attention", "blocklisted", "changed", "completed", "copies_kept", "copy_deleted", "failed",
	"followed", "grabbed",
	"identified", "import_action", "import_blocked", "import_waiting", "imported", "not_sent", "release_chosen",
	"removal", "removed", "searched", "skipped", "unblocked", "unfollowed", "upgraded",
};

/* Whether music_event's check takes @kind: a row written and taken away. */
static gboolean
kind_taken(
	Fixture     *fx,
	const gchar *kind
){
	g_autofree gchar *said = NULL;
	GString *quoted = g_string_new(NULL);
	const gchar *p;

	for (p = kind; *p != '\0'; p++) {
		if (*p == '\'')
			g_string_append_c(quoted, '\'');
		g_string_append_c(quoted, *p);
	}
	said = q(fx, "SELECT axis_test_kind_taken('%s')::text", quoted->str);
	g_string_free(quoted, TRUE);
	return g_strcmp0(said, "true") == 0;
}

/*
 * (Finding 9.)  The check of music_event.kind takes every kind the code
 * writes, and no other; and its rebuild in this branch's migration keeps
 * every kind it had and every kind a row holds, whatever their characters
 * (a digit, a capital, a quote, a comma); and so does the rebuild of the
 * import folder's migration (stage 4's second part).
 */
static void
test_event_kinds(Fixture *fx, gconstpointer data)
{
	static const gchar *const odd[] = { "stage2_x", "Kept", "it's", "a, b" };
	static const gchar *const migrations[] = {
		"data/migrations/20261226100000_music_identify.sql", "data/migrations/20261227020000_music_import_folder.sql"
	};
	g_autofree gchar *migration = NULL;
	g_autofree gchar *block = NULL;
	g_autofree gchar *listed = NULL;
	g_autoptr(GString) want = g_string_new(NULL);
	g_autoptr(GString) all = g_string_new(NULL);
	g_autoptr(GError) error = NULL;
	const gchar *start;
	const gchar *end;
	guint i;
	guint m;

	(void)data;
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION axis_test_kind_taken(k text) RETURNS boolean LANGUAGE plpgsql AS"
		" $f$ BEGIN INSERT INTO music_event (title_label, kind, text) VALUES ('Example', k, 'Example');"
		" DELETE FROM music_event WHERE kind = k; RETURN true; EXCEPTION WHEN check_violation THEN RETURN false;"
		" END $f$");
	for (i = 0; i < G_N_ELEMENTS(event_kinds); i++) {
		g_assert_true(kind_taken(fx, event_kinds[i]));
		g_string_append_printf(want, "%s%s", i > 0 ? "," : "", event_kinds[i]);
	}
	g_assert_false(kind_taken(fx, "made_up"));
	listed = q(fx, "SELECT string_agg(k, ',' ORDER BY k COLLATE \"C\") FROM (SELECT (regexp_matches("
		"pg_get_constraintdef(c.oid), '''([^'']*)''', 'g'))[1] AS k FROM pg_constraint c"
		" WHERE c.conname = 'music_event_kind') x");
	g_assert_cmpstr(listed, ==, want->str);

	/* The rebuild, of a check with odd kinds and a row of another. */
	for (i = 0; i < G_N_ELEMENTS(event_kinds); i++)
		g_string_append_printf(all, "%s'%s'", i > 0 ? ", " : "", event_kinds[i]);
	g_string_append(all, ", 'stage2_x', 'Kept', 'it''s'");
	{
		g_autofree gchar *sql = g_strdup_printf("ALTER TABLE music_event DROP CONSTRAINT music_event_kind;"
			" ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN (%s, 'a, b'));"
			" INSERT INTO music_event (title_label, kind, text) VALUES ('Example', 'a, b', 'Example');"
			" ALTER TABLE music_event DROP CONSTRAINT music_event_kind;"
			" ALTER TABLE music_event ADD CONSTRAINT music_event_kind CHECK (kind IN (%s)) NOT VALID", all->str,
			all->str);

		axis_test_db_exec(fx->t->db, sql);
	}
	for (m = 0; m < G_N_ELEMENTS(migrations); m++) {
		g_clear_pointer(&migration, g_free);
		g_clear_pointer(&block, g_free);
		g_assert_true(g_file_get_contents(migrations[m], &migration, NULL, &error));
		g_assert_no_error(error);
		start = strstr(migration, "\nDO $$\n");
		g_assert_nonnull(start);
		end = strstr(start + 1, "\n$$;\n");
		g_assert_nonnull(end);
		block = g_strndup(start + 1, (gsize)(end - start) + 3);
		axis_test_db_exec(fx->t->db, block);
		axis_test_db_exec(fx->t->db, "ALTER TABLE music_event VALIDATE CONSTRAINT music_event_kind");
		for (i = 0; i < G_N_ELEMENTS(event_kinds); i++)
			g_assert_true(kind_taken(fx, event_kinds[i]));
		for (i = 0; i < G_N_ELEMENTS(odd); i++)
			g_assert_true(kind_taken(fx, odd[i]));
		g_assert_false(kind_taken(fx, "made_up"));
		g_assert_false(kind_taken(fx, "it"));
		g_assert_false(kind_taken(fx, "a"));
	}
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
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-ids-first", Fixture, NULL, test_release_ids_first);
	AXIS_TEST_ADD_DB_CASE("/music/identify/musicbrainz-away", Fixture, NULL, test_musicbrainz_away);
	AXIS_TEST_ADD_DB_CASE("/music/identify/one-folder-fails", Fixture, NULL, test_one_folder_fails);
	AXIS_TEST_ADD_DB_CASE("/music/identify/run-limits", Fixture, NULL, test_run_limits);
	AXIS_TEST_ADD_DB_CASE("/music/identify/restart", Fixture, NULL, test_restart);
	AXIS_TEST_ADD_DB_CASE("/music/identify/partial-folders", Fixture, NULL, test_partial_folders);
	AXIS_TEST_ADD_DB_CASE("/music/identify/single-or-album", Fixture, NULL, test_single_or_album);
	AXIS_TEST_ADD_DB_CASE("/music/identify/named-by-nothing", Fixture, NULL, test_named_by_nothing);
	AXIS_TEST_ADD_DB_CASE("/music/identify/editions", Fixture, NULL, test_editions);
	AXIS_TEST_ADD_DB_CASE("/music/identify/edition-standard", Fixture, NULL, test_edition_standard);
	AXIS_TEST_ADD_DB_CASE("/music/identify/album-parts", Fixture, NULL, test_album_parts);
	AXIS_TEST_ADD_DB_CASE("/music/identify/deep-layout", Fixture, NULL, test_deep_layout);
	AXIS_TEST_ADD_DB_CASE("/music/identify/answer-links-fitting", Fixture, NULL, test_answer_links_fitting);
	AXIS_TEST_ADD_DB_CASE("/music/identify/unopenable-file", Fixture, NULL, test_unopenable_file);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-id-not-fitting", Fixture, NULL, test_release_id_not_fitting);
	AXIS_TEST_ADD_DB_CASE("/music/identify/changed-and-missed", Fixture, NULL, test_changed_and_missed);
	AXIS_TEST_ADD_DB_CASE("/music/identify/various-artists", Fixture, NULL, test_various_artists);
	AXIS_TEST_ADD_DB_CASE("/music/identify/nothing-written-anywhere", Fixture, NULL, test_nothing_written_anywhere);
	AXIS_TEST_ADD_DB_CASE("/music/identify/missing-list", Fixture, NULL, test_missing_list);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/named-and-stray", Fixture, "named-and-stray", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/stray-only", Fixture, "stray-only", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/most", Fixture, "most", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/two-named", Fixture, "two-named", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/another-name", Fixture, "another-name", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/top", Fixture, "top", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/mixed", Fixture, "mixed", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/event-kinds", Fixture, NULL, test_event_kinds);
	return g_test_run();
}
