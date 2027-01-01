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
#include "axis-test-browse.h"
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
#include "modules/music/axis-music-private.h"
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
	GSocketListener      *stalled;	/* STALLED: connected to, and never answered */
} Fixture;

/* A case whose MusicBrainz takes connections and never does a handshake. */
#define STALLED GINT_TO_POINTER(77)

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
	if (data == STALLED) {
		g_autoptr(GInetAddress) loopback = g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4);
		g_autoptr(GSocketAddress) address = g_inet_socket_address_new(loopback, 0);
		g_autoptr(GSocketAddress) bound = NULL;

		fx->stalled = g_socket_listener_new();
		g_assert_true(g_socket_listener_add_address(fx->stalled, address, G_SOCKET_TYPE_STREAM,
			G_SOCKET_PROTOCOL_TCP, NULL, &bound, NULL));
		g_free(fx->mb->api_origin);
		fx->mb->api_origin = g_strdup_printf("https://127.0.0.1:%u",
			g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(bound)));
		fx->mb->info.api_origin = fx->mb->api_origin;
	}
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
	g_clear_object(&fx->stalled);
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
	g_test_message("identify: grouped %u, read %u, looked %u: %u sure, %u asked, %u not recognized%s%s",
		report.grouped, report.read, report.looked, report.sure, report.asked, report.not_recognized, report.away ?
		", away" : "", report.busy ? ", busy" : report.slowed ? ", slowed" : "");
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

		g_assert_true(axis_music_disk_list(fx->music, states[i], 0, 0, 0, 10, &units, &total, &error));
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
	g_assert_true(axis_music_disk_list(fx->music, "asked", 0, 0, 0, 10, &units, &total, &error));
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
	g_assert_true(axis_music_disk_list(fx->music, "pending", 0, 0, 0, 10, &units, &total, &error));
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

/* The stand-in MusicBrainz's state in the metadata layer: its failures in
 * a row, and whether its back-off after them and a pause it asked for hold
 * it now. */
static guint
mb_state(
	Fixture  *fx,
	gboolean *backoff,
	gboolean *paused
){
	gint64 now = g_get_real_time();
	guint failures = G_MAXUINT;
	guint i;

	*backoff = FALSE;
	*paused = FALSE;
	for (i = 0; i < axis_meta_n_providers(fx->meta); i++) {
		AxisMetaProviderStatus status;

		if (g_strcmp0(axis_meta_provider_at(fx->meta, i)->name, fx->mb->info.name) != 0)
			continue;
		axis_meta_provider_status(fx->meta, i, &status);
		failures = status.limit.failures;
		*backoff = status.limit.backoff_until_us > now;
		*paused = status.limit.paused_until_us > now;
		axis_meta_provider_status_clear(&status);
	}
	g_assert_cmpuint(failures, !=, G_MAXUINT);
	return failures;
}

/* The folder at @path as a run that did not decide it left it: pending, no
 * try counted, no problem, no wait. */
static void
assert_untouched(
	Fixture     *fx,
	const gchar *path
){
	assert_unit(fx, path, "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = '%s' AND attempts = 0 AND problem IS NULL"
		" AND retry_after IS NULL", path), ==, 1);
}

/* Spec (music): MusicBrainz away: a real outage (a request that ran out of
 * its own time, answers of 500) counts against the folders asked about,
 * which wait, and trips the breaker after two in a row; while it holds
 * past the run's time nothing is asked and no folder is charged, however
 * many runs; after its time one answer closes it, and no folder was given
 * up on. */
static void
test_musicbrainz_away(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;
	AxisMetaTuning tuning;
	gboolean backoff = FALSE;
	gboolean paused = FALSE;
	guint before;
	guint k;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "B Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	/* (A request's own time short, so that the one that is never answered
	 * runs out of it soon.) */
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 300;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	axis_test_musicbrainz_hanging(fx->mb, 1);
	axis_test_musicbrainz_failing(fx->mb, 100000);
	report = identify(fx);
	g_assert_true(report.away);
	g_assert_false(report.slowed);
	/* Z's look-up ran out of its time and A's was answered 500: both
	 * counted, and the run stopped after two in a row. */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'Z Folder/Copperfen Nights' AND attempts = 1"
		" AND retry_after > now() AND problem LIKE '%%did not finish answering in time%%'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'A Folder/Copperfen Nights' AND attempts = 1"
		" AND retry_after > now() AND problem LIKE 'MusicBrainz did not answer for this folder%%'"), ==, 1);
	assert_untouched(fx, "B Folder/Copperfen Nights");
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 2);
	g_assert_true(backoff);
	g_assert_false(paused);

	/* The breaker holds past the run's time: nothing is asked, and no
	 * folder is charged, however many runs. */
	axis_music_set_identify_run_ms(fx->music, 600);
	before = axis_test_musicbrainz_requests(fx->mb);
	for (k = 0; k < AXIS_MUSIC_IDENTIFY_ATTEMPTS + 2; k++) {
		g_free(q(fx, "UPDATE music_disk_unit SET retry_after = NULL WHERE attempts > 0 RETURNING id"));
		report = identify(fx);
		g_assert_true(report.away);
		g_assert_cmpuint(report.looked, ==, 0);
	}
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
	g_assert_cmpint(n(fx, "SELECT max(attempts) FROM music_disk_unit"), ==, 1);
	assert_untouched(fx, "B Folder/Copperfen Nights");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'not_recognized'"), ==, 0);
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 2);
	g_assert_true(backoff);
	/* Held within the run's time but past the look-up's own: the metadata
	 * layer refuses it unsent, which is not the folder's either. */
	axis_music_set_identify_run_ms(fx->music, 0);
	tuning.background_ms = 100;
	axis_meta_set_tuning(fx->meta, &tuning);
	report = identify(fx);
	g_assert_true(report.away);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before);
	assert_untouched(fx, "B Folder/Copperfen Nights");
	g_assert_cmpint(n(fx, "SELECT max(attempts) FROM music_disk_unit"), ==, 1);
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);

	/* Its time over, and MusicBrainz back: one answer closes it, and every
	 * folder is recognized. */
	axis_test_musicbrainz_failing(fx->mb, 0);
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	report = identify(fx);
	g_assert_false(report.away);
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 0);
	g_assert_false(backoff);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure'"), ==, 3);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE problem IS NOT NULL OR attempts > 0"), ==, 0);
	assert_nothing_sought(fx);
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
	g_assert_nonnull(strstr(reason, "MusicBrainz did not answer for this folder"));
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

/* A zone of this address's: any but the service's own. */
#define ADDRESS_ZONE "a-made-up-address"

/* Spec (music): Busy during recognition: MusicBrainz turns some requests
 * away, at fixed places of a run as at random, some folders' two and three
 * times in a row.  Each is sent again at the pace, with no pause of the
 * run's own (one of a minute here, which would end it), so every folder is
 * recognized in the run, none is marked, and the run counts what was
 * answered and what was turned away. */
static void
test_busy_scattered(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *counts = NULL;
	AxisMusicIdentifyReport report;
	gboolean backoff = FALSE;
	gboolean paused = FALSE;
	guint before;
	guint sent;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "B Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	axis_music_set_identify_slow_ms(fx->music, 60000);
	axis_test_musicbrainz_busy_zone(fx->mb, "global");
	axis_test_musicbrainz_busy_pattern(fx->mb, "xx.xxx.x.xx.x.xxx.xx.");
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	sent = axis_test_musicbrainz_requests(fx->mb) - before;
	g_assert_false(report.busy);
	g_assert_false(report.slowed);
	g_assert_false(report.away);
	g_assert_cmpuint(report.looked, ==, 3);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure'"), ==, 3);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE problem IS NOT NULL OR attempts > 0"
		" OR retry_after IS NOT NULL"), ==, 0);
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 0);
	g_assert_false(backoff);
	/* The count: what the stand-in turned away, and the rest. */
	g_assert_cmpuint(report.turned_away, >=, 5);
	g_assert_cmpuint(report.turned_away, ==, (guint)g_atomic_int_get(&fx->mb->turned_away));
	g_assert_cmpuint(report.answered, ==, sent - report.turned_away);
	said = axis_music_identify_said(&report);
	counts = g_strdup_printf("; MusicBrainz's requests: %u answered, %u turned away as busy", report.answered,
		report.turned_away);
	g_assert_true(g_str_has_suffix(said, counts));
	assert_nothing_sought(fx);
	/* Every request of the run went on one connection. */
	g_assert_cmpuint(axis_test_plex_n_connections(fx->mb->api), ==, 1);
}

/* Spec (music): Busy to the run's end: every request turned away.  It is
 * sent again until the run's last part and no longer, the folder stays as it
 * was, the job's line says that MusicBrainz is busy, and the next run starts
 * with that folder. */
static void
test_busy_to_the_end(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	AxisMusicIdentifyReport report;
	gboolean backoff = FALSE;
	gboolean paused = FALSE;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	/* (Every file read first, by a run MusicBrainz asks to wait an hour.) */
	axis_test_musicbrainz_busy(fx->mb, 0, 1, 3600);
	report = identify(fx);
	g_assert_true(report.slowed);
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));

	axis_music_set_identify_slow_ms(fx->music, 60000);
	axis_test_musicbrainz_busy_zone(fx->mb, "global");
	axis_test_musicbrainz_busy(fx->mb, 0, 100000, 0);
	axis_music_set_identify_run_ms(fx->music, 900);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_true(report.busy);
	g_assert_false(report.slowed);
	g_assert_false(report.away);
	g_assert_cmpuint(report.looked, ==, 0);
	g_assert_cmpuint(report.answered, ==, 0);
	/* (More than the provider's two tries without the run's time.) */
	g_assert_cmpuint(report.turned_away, >=, 4);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + report.turned_away);
	assert_untouched(fx, "Z Folder/Copperfen Nights");
	assert_untouched(fx, "A Folder/Copperfen Nights");
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 0);
	g_assert_false(backoff);
	said = axis_music_identify_said(&report);
	g_assert_nonnull(strstr(said, " 0 answered, "));
	g_assert_nonnull(strstr(said, "; MusicBrainz is busy, so Axis asks again by itself: the next run starts with the "
		"folder it was at"));
	g_assert_null(strstr(said, "slow down"));

	/* It answers again: the next run starts with Z (one folder, as it gives
	 * the queue up to the job that waits there). */
	axis_test_musicbrainz_busy(fx->mb, 0, 0, 0);
	axis_music_set_identify_run_ms(fx->music, 0);
	g_free(q(fx, "INSERT INTO job (queue, kind, max_attempts) VALUES ('metadata', 'meta.made_up', 1) RETURNING id"));
	report = identify(fx);
	g_assert_cmpuint(report.looked, ==, 1);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure -");
	assert_untouched(fx, "A Folder/Copperfen Nights");
	assert_nothing_sought(fx);
}

/* The first hours of asking a busy MusicBrainz again (2026-12-27): requests
 * that ran out of their own time, with busy answers between them.  A busy
 * answer is an answer, so the two time-outs are not two failures in a row and
 * MusicBrainz is not held back; the run counts every request it sent; and
 * the look-up that met only busy answers is not charged. */
static void
test_timeouts_between_busy(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	AxisMusicIdentifyReport report;
	AxisMetaTuning tuning;
	gboolean backoff = FALSE;
	gboolean paused = FALSE;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "X Folder/Copperfen Nights", with_release, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 300;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	axis_test_musicbrainz_busy_zone(fx->mb, "global");
	/* X: busy, then never answered.  Z: busy twice, then never answered. */
	axis_test_musicbrainz_busy_pattern(fx->mb, "xhxxh");
	report = identify(fx);
	g_assert_cmpuint(report.sent, ==, 5);
	g_assert_cmpuint(report.answered, ==, 0);
	g_assert_cmpuint(report.turned_away, ==, 3);
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 1);
	g_assert_false(backoff);
	said = axis_music_identify_said(&report);
	g_assert_nonnull(strstr(said, "; MusicBrainz's requests: 0 answered, 3 turned away as busy, 2 failed"));
}

/* MusicBrainz's handshake is never done (its front end took 8 seconds for
 * one on 2026-12-27, and every request opened a connection): the request was
 * not sent, so nothing is counted against the folder, and the run says why. */
static void
test_handshake_too_slow(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	AxisMusicIdentifyReport report;
	AxisMetaTuning tuning;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 300;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	report = identify(fx);
	said = axis_music_identify_said(&report);
	g_assert_nonnull(strstr(said, ", 1 failed because no connection to MusicBrainz could be opened"));
	assert_untouched(fx, "Z Folder/Copperfen Nights");
}

/* MusicBrainz refuses the connection: nothing reached it, so it is not the
 * folder's either. */
static void
test_connection_refused(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	AxisMusicIdentifyReport report;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	g_socket_listener_close(fx->stalled);
	report = identify(fx);
	said = axis_music_identify_said(&report);
	g_assert_nonnull(strstr(said, ", 1 failed because no connection to MusicBrainz could be opened"));
	assert_untouched(fx, "Z Folder/Copperfen Nights");
}

/* A run whose one request was never answered still says that it sent it. */
static void
test_counts_of_a_timeout(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	AxisMusicIdentifyReport report;
	AxisMetaTuning tuning;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 300;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	axis_test_musicbrainz_busy_pattern(fx->mb, "h");
	report = identify(fx);
	said = axis_music_identify_said(&report);
	g_assert_nonnull(strstr(said, "; MusicBrainz's requests: 0 answered, 0 turned away as busy, 1 failed"));
}

/* Spec (music): The run's end inside a folder's look-ups: the release its
 * tags name is not known, which is answered past the run's last look-up, and
 * the search that would follow is not sent.  The folder is as it was. */
static void
test_run_end_between_requests(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	axis_test_musicbrainz_busy(fx->mb, 0, 1, 3600);
	report = identify(fx);
	g_assert_true(report.slowed);
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release/" AXIS_TEST_MB_C1, NULL, 404, "{\"error\": \"Not Found\"}");
	axis_music_set_identify_run_ms(fx->music, 400);
	axis_test_musicbrainz_slow(fx->mb, 1, 500);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + 1);
	g_assert_false(report.away);
	g_assert_false(report.slowed);
	assert_untouched(fx, "Z Folder/Copperfen Nights");
}

/* An album's releases, which its page waits for in the background: a busy
 * MusicBrainz is asked again, and the page is given no failure for it. */
static void
test_busy_releases_job(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;
	AxisMusicAdd add;
	gint64 album = 0;
	gint64 title;

	(void)data;
	if (!tools(fx))
		return;
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "Copperfen Nights", 0,
		WAIT, &answer, &error));
	g_assert_no_error(error);
	axis_meta_search_answer_clear(&answer);
	title = n(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");
	memset(&add, 0, sizeof(add));
	add.title_id = title;
	add.root_id = fx->root_id;
	add.profile_id = n(fx, "SELECT id FROM music_profile WHERE name = 'Lossless'");
	g_assert_true(axis_music_add(fx->music, &add, "root", &album, &error));
	g_assert_no_error(error);
	axis_test_musicbrainz_busy_zone(fx->mb, "global");
	axis_test_musicbrainz_busy_pattern(fx->mb, "xxxxxxx");
	g_assert_true(axis_music_fetch_releases(fx->music, title, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(g_atomic_int_get(&fx->mb->turned_away), ==, 7);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM meta_music_group WHERE releases_fetched_at IS NOT NULL"), ==, 1);
}

/* Spec (music): Asked to slow down, within the run: MusicBrainz answers
 * the first folder's look-up 503 with Retry-After, for a limit of this
 * address's, and again when Axis asks
 * once more after the wait; the run waits a little longer, asks again for
 * the same folder, and goes on with the rest.  No folder is charged, nothing
 * is stored as a problem, and the breaker does not count it. */
static void
test_slow_down_mid_run(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;
	gboolean backoff = FALSE;
	gboolean paused = FALSE;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "B Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	axis_music_set_identify_slow_ms(fx->music, 20);
	axis_test_musicbrainz_busy_zone(fx->mb, ADDRESS_ZONE);
	axis_test_musicbrainz_busy(fx->mb, 0, 2, 0);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_false(report.slowed);
	g_assert_false(report.away);
	/* (Z counted once.) */
	g_assert_cmpuint(report.looked, ==, 3);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure'"), ==, 3);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE problem IS NOT NULL OR attempts > 0"
		" OR retry_after IS NOT NULL"), ==, 0);
	/* Z's look-up was sent three times: twice declined, then answered. */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >=, before + 3);
	g_assert_cmpint(g_atomic_int_get(&fx->mb->busy), ==, 0);
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 0);
	g_assert_false(backoff);
	assert_nothing_sought(fx);
}

/* Spec (music): Asked to slow down to the run's end: a long wait asked for
 * (Retry-After of an hour), then repeated 503s until the run's time is up.
 * The folder stays as it was (no try counted, no problem, no wait), the
 * breaker stays closed, and the next run starts with that folder. */
static void
test_slow_down_to_the_end(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;
	gboolean backoff = FALSE;
	gboolean paused = FALSE;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	axis_music_set_identify_slow_ms(fx->music, 20);
	axis_test_musicbrainz_busy_zone(fx->mb, ADDRESS_ZONE);
	/* An hour's wait asked for: the repeat is not sent, and the run stops
	 * without a mark. */
	axis_test_musicbrainz_busy(fx->mb, 0, 1, 3600);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_true(report.slowed);
	g_assert_false(report.away);
	g_assert_cmpuint(report.looked, ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + 1);
	assert_untouched(fx, "Z Folder/Copperfen Nights");
	assert_untouched(fx, "A Folder/Copperfen Nights");
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 0);
	g_assert_false(backoff);
	g_assert_true(paused);
	/* Within that wait, nothing is asked. */
	report = identify(fx);
	g_assert_true(report.slowed);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + 1);
	assert_untouched(fx, "Z Folder/Copperfen Nights");

	/* The wait over: declined again and again, until the run's time. */
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	axis_test_musicbrainz_busy(fx->mb, 0, 100000, 0);
	axis_music_set_identify_run_ms(fx->music, 900);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_true(report.slowed);
	g_assert_false(report.away);
	g_assert_cmpuint(report.looked, ==, 0);
	/* (Asked again after each pause, the provider's repeat each time.) */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), >=, before + 4);
	assert_untouched(fx, "Z Folder/Copperfen Nights");
	assert_untouched(fx, "A Folder/Copperfen Nights");
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 0);
	g_assert_false(backoff);

	/* A job waits on the metadata queue while the run waits out a
	 * slow-down: the run gives the queue up, and Z stays as it was. */
	axis_music_set_identify_run_ms(fx->music, 0);
	g_free(q(fx, "INSERT INTO job (queue, kind, max_attempts) VALUES ('metadata', 'meta.made_up', 1) RETURNING id"));
	axis_test_musicbrainz_busy(fx->mb, 0, 2, 0);
	report = identify(fx);
	g_assert_true(report.yielded);
	g_assert_true(report.slowed);
	g_assert_cmpuint(report.looked, ==, 0);
	assert_untouched(fx, "Z Folder/Copperfen Nights");

	/* MusicBrainz answers again: the next run starts with Z (it gives the
	 * queue up after one folder to the job that waits there). */
	axis_test_musicbrainz_busy(fx->mb, 0, 0, 0);
	report = identify(fx);
	g_assert_true(report.yielded);
	g_assert_cmpuint(report.looked, ==, 1);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure -");
	assert_untouched(fx, "A Folder/Copperfen Nights");
	g_free(q(fx, "DELETE FROM job WHERE kind = 'meta.made_up' RETURNING id"));
	(void)identify(fx);
	assert_unit(fx, "A Folder/Copperfen Nights", "sure second_copy");
	assert_nothing_sought(fx);
}

/* Spec (music): The run's end: a request that is under way when the run's
 * time is up is never cut, and what it answers is used; nothing is stored
 * as a failure.  No look-up starts in the run's last part
 * (AXIS_MUSIC_IDENTIFY_ROOM_S of its AXIS_MUSIC_IDENTIFY_RUN_S). */
static void
test_run_end_during_request(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;
	gboolean backoff = FALSE;
	gboolean paused = FALSE;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	make_tracks(fx, "X Folder/Copperfen Nights", with_release, 1, 12);
	make_tracks(fx, "Z Folder/Copperfen Nights", with_release, 1, 12);
	scan(fx);
	/* (Every file read first, by a run MusicBrainz asks to wait an hour,
	 * which leaves every folder as it was.) */
	axis_music_set_identify_slow_ms(fx->music, 20);
	axis_test_musicbrainz_busy(fx->mb, 0, 1, 3600);
	report = identify(fx);
	g_assert_true(report.slowed);
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));

	/* A run of 400 ms whose first look-up is answered after 500 ms: used. */
	axis_music_set_identify_run_ms(fx->music, 400);
	axis_test_musicbrainz_slow(fx->mb, 1, 500);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_false(report.away);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + 1);
	assert_unit(fx, "X Folder/Copperfen Nights", "sure -");
	assert_untouched(fx, "Z Folder/Copperfen Nights");
	assert_untouched(fx, "A Folder/Copperfen Nights");
	g_assert_cmpuint(mb_state(fx, &backoff, &paused), ==, 0);

	/* A run of 900 ms whose first look-up is answered after 790 ms, past
	 * the last 150 ms (5 of 30 seconds): no look-up starts after it. */
	axis_music_set_identify_run_ms(fx->music, 900);
	axis_test_musicbrainz_slow(fx->mb, 1, 790);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + 1);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	assert_untouched(fx, "A Folder/Copperfen Nights");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE problem IS NOT NULL OR attempts > 0"), ==, 0);
	assert_nothing_sought(fx);
}

/* Spec (music): Release ids first, and the order of the folders that
 * failed: a folder never tried goes before any that failed, and of those
 * the one due longest goes first, whatever its name, so that one that
 * fails again goes to the back. */
static void
test_failed_order(Fixture *fx, gconstpointer data)
{
	static const gchar *const with_c2[] = {
		"-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", "-R", AXIS_TEST_MB_C2, NULL
	};
	static const gchar *const with_c3[] = {
		"-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", "-R", AXIS_TEST_MB_C3, NULL
	};
	g_autoptr(GPtrArray) requests = NULL;
	AxisMusicIdentifyReport report;
	const gchar *first = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "B Folder/Copperfen Nights", with_c3, 1, 12);
	make_tracks(fx, "C Folder/Copperfen Nights", with_c2, 1, 12);
	make_tracks(fx, "N Folder/Copperfen Nights", plain, 1, 12);
	scan(fx);
	/* (Every file read first, by a run MusicBrainz asks to wait an hour.) */
	axis_music_set_identify_slow_ms(fx->music, 20);
	axis_test_musicbrainz_busy(fx->mb, 0, 1, 3600);
	report = identify(fx);
	g_assert_true(report.slowed);
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	/* B and C failed before, C's wait over the longest. */
	g_free(q(fx, "UPDATE music_disk_unit SET attempts = 1, problem = 'A made-up problem.', retry_after = now() -"
		" interval '1 hour' WHERE path = 'B Folder/Copperfen Nights' RETURNING id"));
	g_free(q(fx, "UPDATE music_disk_unit SET attempts = 1, problem = 'A made-up problem.', retry_after = now() -"
		" interval '2 hours' WHERE path = 'C Folder/Copperfen Nights' RETURNING id"));
	/* One folder a run (it gives the queue up to the job that waits there). */
	g_free(q(fx, "INSERT INTO job (queue, kind, max_attempts) VALUES ('metadata', 'meta.made_up', 1) RETURNING id"));
	report = identify(fx);
	g_assert_cmpuint(report.looked, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'N Folder/Copperfen Nights'"
		" AND state = 'sure'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'pending' AND attempts = 1"), ==, 2);
	/* Then C, due longest, before B, whose name comes first. */
	axis_test_plex_reset_requests(fx->mb->api);
	report = identify(fx);
	g_assert_cmpuint(report.looked, ==, 1);
	requests = axis_test_plex_requests(fx->mb->api);
	for (i = 0; i < requests->len && first == NULL; i++) {
		const gchar *one = g_ptr_array_index(requests, i);

		if (g_str_has_prefix(one, "GET /ws/2/release/"))
			first = one;
	}
	g_assert_nonnull(first);
	g_assert_true(g_str_has_prefix(first, "GET /ws/2/release/" AXIS_TEST_MB_C2));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'B Folder/Copperfen Nights'"
		" AND state = 'pending' AND attempts = 1"), ==, 1);
	g_free(q(fx, "DELETE FROM job WHERE kind = 'meta.made_up' RETURNING id"));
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
	g_autoptr(GPtrArray) proposals = NULL;
	const AxisMusicDiskProposal *proposal;
	gint64 total;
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
	/* (The confirmation of many folders says beforehand how many of its files
	 * the yes below links, and that the folder is one to look at.) */
	g_assert_true(axis_music_disk_proposals(fx->music, NULL, NULL, 10, TRUE, &proposals, &total, &error));
	g_assert_no_error(error);
	g_assert_cmpint(total, ==, 1);
	proposal = g_ptr_array_index(proposals, 0);
	g_assert_cmpint(proposal->unit_id, ==, id);
	g_assert_cmpint(proposal->title_id, ==, title);
	g_assert_true(proposal->weighed);
	g_assert_true(proposal->weak);
	g_assert_cmpuint(proposal->songs, ==, 11);
	g_assert_cmpint(proposal->files, ==, 12);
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
	g_assert_true(axis_music_disk_list(fx->music, "pending", 0, 0, 0, 10, &units, &total, &error));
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
 * search are weighed, and not taken on that id's word.  Since rule 5 of
 * design.md section 11 (the owner's decision of 2026-12-27), the deluxe
 * edition of the same album, which every file fits, is taken, and the
 * reason says which edition the tags name; before, the folder was asked
 * about (release_other). */
static void
test_release_id_not_fitting(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *reason = NULL;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Bo Sample/Copperfen Extras", with_release, 13, 15);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Bo Sample/Copperfen Extras", "sure edition_other");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album a JOIN meta_music_release r ON r.id = a.matched_release_id"
		" WHERE r.mbid = '" AXIS_TEST_MB_C2 "'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 3);
	reason = q(fx, "SELECT reason FROM music_disk_unit WHERE path = 'Bo Sample/Copperfen Extras'");
	g_test_message("%s", reason);
	g_assert_true(g_str_has_prefix(reason, "3 of this folder's 3 files match tracks of Copperfen Nights (2019) by Bo "
		"Sample, "));
	g_assert_nonnull(strstr(reason, " The files' tags name another edition, which they do not fit: "));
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

/* Every kind of music_event the code writes, and those of Fix tags' runs and
 * of a replaced album (stage 6), which come with their code. */
static const gchar *const event_kinds[] = {
	"abandoned", "added", "attention", "blocklisted", "changed", "completed", "copies_kept", "copy_deleted", "failed",
	"files_replaced", "followed", "grabbed",
	"identified", "import_action", "import_blocked", "import_waiting", "imported", "not_sent", "release_chosen",
	"removal", "removed", "rename_undone", "renamed", "searched", "skipped", "soulseek", "tags_put_back", "tags_undone",
	"tags_written", "unblocked", "unfollowed", "upgraded",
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
 * import folder's migration (stage 4's second part), of Fix tags' (stage 6)
 * and of the renames'.
 */
static void
test_event_kinds(Fixture *fx, gconstpointer data)
{
	static const gchar *const odd[] = { "stage2_x", "Kept", "it's", "a, b" };
	static const gchar *const migrations[] = {
		"data/migrations/20261226100000_music_identify.sql", "data/migrations/20261227020000_music_import_folder.sql",
		"data/migrations/20261228145728_music_tags.sql", "data/migrations/20261230215922_music_moves.sql"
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


/* ── Lengths: the shapes of a real collection's first folders ───── */

/*
 * The made-up albums of these tests, all by Mira Example, answered by the
 * stand-in as each test says (axis_test_musicbrainz_answer()): Ferrowmoor
 * (2012), of 12 songs, whose limited edition of two discs (16 and 14
 * tracks) has its last song at another length; Quillmarsh (2015), whose 16
 * lengths MusicBrainz has in whole seconds; Oxbowmere (2019), whose
 * reissue of two discs (10 and 17 tracks) has one length wrong; and
 * Larchwell (2014), of two discs, one of whose files carries a recording id
 * that MusicBrainz no longer gives its track.  The shapes
 * are those of the first folders of a real collection; the names and the
 * values are made up.
 */
#define MIRA        "a1000000-0000-4000-8000-000000000030"
#define RELEASE_FMT "c3000000-0000-4000-8000-%012u"

typedef struct
{
	const gchar *group;
	const gchar *title;
	const gchar *first;	/* its first release's date */
	guint        recordings;	/* its tracks' recording ids from this number */
} Album;

typedef struct
{
	const gchar *title;
	gint64       ms;
} Song;

typedef struct
{
	guint        number;	/* its release id, RELEASE_FMT */
	const gchar *date;
	guint        media[3];	/* the tracks of each disc, ended by 0 */
	const Song  *songs;	/* every track's, in order */
} Edition;

static const Album ferrowmoor = { "b1000000-0000-4000-8000-000000000030", "Ferrowmoor", "2012-03-05", 1000 };
static const Album quillmarsh = { "b1000000-0000-4000-8000-000000000031", "Quillmarsh", "2015-06-01", 2000 };
static const Album oxbowmere = { "b1000000-0000-4000-8000-000000000032", "Oxbowmere", "2019-09-09", 3000 };
/* (Its recordings from 1, so that disc 1's track N is the generator's
 * recording id N: tests/tools/make-music-album.sh -r.) */
static const Album larchwell = { "b1000000-0000-4000-8000-000000000033", "Larchwell", "2014-04-04", 0 };

/* Ferrowmoor's 12 songs, then the limited edition's 4 more on its first
 * disc and 14 on its second. */
static const Song ferrow_songs[30] = {
	{ "Ferrowmoor", 201123 }, { "Slate Lantern", 187456 }, { "The Copper Mile", 222010 },
	{ "Wicken Stair", 195500 }, { "Lowmarsh", 176880 }, { "A Tin Compass", 240301 }, { "Reedwater", 210777 },
	{ "Example Tide", 199999 }, { "Paper Harbour", 183333 }, { "The Weir Clock", 205050 },
	{ "Hollow Ash", 190190 }, { "Glass Ferry", 168186 },
	{ "Ferrowmoor Demo", 150100 }, { "Slate Demo", 151200 }, { "Copper Demo", 152300 }, { "Wicken Demo", 153400 },
	{ "Lowmarsh Live", 160100 }, { "Compass Live", 161200 }, { "Reedwater Live", 162300 }, { "Tide Live", 163400 },
	{ "Harbour Live", 164500 }, { "Weir Live", 165600 }, { "Ash Live", 166700 }, { "Ferry Live", 167800 },
	{ "Mile Live", 168900 }, { "Stair Live", 170000 }, { "Lantern Live", 171100 }, { "Moor Live", 172200 },
	{ "Encore Example", 173300 }, { "Last Light Example", 174400 },
};

/* Quillmarsh's 16 lengths, in whole seconds, and how much longer each of
 * the folder's files is (tracks 2 and 3 are not there). */
static const Song quill_songs[16] = {
	{ "Quillmarsh", 163000 }, { "Bramble Gate", 158000 }, { "Heron Count", 288000 }, { "The Long Fen", 201000 },
	{ "Sedge Lamp", 177000 }, { "Ochre Water", 245000 }, { "Pike Hollow", 192000 }, { "Example Moss", 213000 },
	{ "A Rope Bridge", 186000 }, { "Tarn Letters", 230000 }, { "Withy Bend", 199000 }, { "Coldharbour", 171000 },
	{ "The Eel Trap", 264000 }, { "Bittern Hour", 209000 }, { "Rushlight", 183000 }, { "Quillmarsh Reprise", 140000 },
};
static const gint64 quill_longer[16] = {
	2839, 0, 0, 3120, 2950, 3614, 3001, 3260, 2905, 3404, 2870, 3333, 2990, 3150, 2999, 3500
};

/* Oxbowmere's reissue: 10 tracks on its first disc, 17 on its second; the
 * second disc's track 7 has the length of its track 3 on MusicBrainz, a slip
 * of whoever entered it.  Its other releases are the 9 songs of the first
 * disc. */
static const Song oxbow_songs[27] = {
	{ "Oxbowmere", 241000 }, { "Ferry Steps", 198500 }, { "The Mill Race", 305250 }, { "Willow Count", 222000 },
	{ "Lock Keeper", 187400 }, { "Example Reach", 263900 }, { "Silt and Salt", 211100 }, { "Towpath", 176600 },
	{ "Slow Water", 299300 }, { "Oxbow Coda", 120500 },
	{ "Mere Demo", 201000 }, { "Ferry Demo", 196000 }, { "The Third Weir", 264000 }, { "Willow Demo", 221000 },
	{ "Keeper Demo", 188000 }, { "Reach Demo", 262000 }, { "The Seventh Lock", 264000 }, { "Towpath Demo", 177000 },
	{ "Slow Demo", 298000 }, { "Coda Demo", 121000 }, { "Mere Live", 250000 }, { "Ferry Live", 205000 },
	{ "Mill Live", 310000 }, { "Willow Live", 230000 }, { "Keeper Live", 190000 }, { "Reach Live", 270000 },
	{ "Silt Live", 215000 },
};
/* How much longer each file is than its track: within 2.5 seconds, except
 * disc 2's track 7 (index 16), 1:45 longer. */
static const gint64 oxbow_longer[27] = {
	1200, -800, 2400, -2100, 300, 1900, -2450, 50, 2200, -1500,
	900, -300, 2450, 1100, -2000, 700, 104588, -1200, 1800, 400, -900, 2100, -60, 1300, -2300, 800, 1500,
};

/* Larchwell: 5 tracks on its first disc, 4 on its second. */
static const Song larch_songs[9] = {
	{ "Larchwell", 201500 }, { "Moth Lantern", 187250 }, { "The Flint Road", 233400 }, { "Example Hollow", 198800 },
	{ "Kestrel Yard", 176100 }, { "Under Larches", 244000 }, { "A Sorrel Field", 210300 }, { "Gannet Light", 189900 },
	{ "Larchwell Coda", 150700 },
};

static void
credit_json(GString *out)
{
	g_string_append(out, "[{\"name\": \"Mira Example\", \"joinphrase\": \"\", \"artist\": {\"id\": \"" MIRA "\","
		" \"name\": \"Mira Example\", \"sort-name\": \"Example, Mira\", \"disambiguation\": \"\"}}]");
}

/* @album as MusicBrainz names an album, with @more ("\"score\": 100, ")
 * before its credit. */
static void
group_json(
	GString     *out,
	const Album *album,
	const gchar *more
){
	g_string_append_printf(out, "{\"id\": \"%s\", \"title\": \"%s\", \"primary-type\": \"Album\", \"secondary-types\":"
		" [], \"first-release-date\": \"%s\", \"disambiguation\": \"\", %s\"artist-credit\": ", album->group,
		album->title, album->first, more != NULL ? more : "");
	credit_json(out);
	g_string_append_c(out, '}');
}

/* Release @e of @album as MusicBrainz answers it; a track's recording is
 * the album's song at its place across the discs. */
static void
release_json(
	GString       *out,
	const Album   *album,
	const Edition *e
){
	guint i = 0;
	guint m;

	g_string_append_printf(out, "{\"id\": \"" RELEASE_FMT "\", \"title\": \"%s\", \"status\": \"Official\", \"date\":"
		" \"%s\", \"country\": \"XE\", \"disambiguation\": \"\", \"artist-credit\": ", e->number, album->title, e->date);
	credit_json(out);
	g_string_append(out, ", \"media\": [");
	for (m = 0; e->media[m] > 0; m++) {
		guint t;

		g_string_append_printf(out, "%s{\"position\": %u, \"format\": \"CD\", \"title\": \"\", \"track-count\": %u,"
			" \"track-offset\": 0, \"tracks\": [", m > 0 ? ", " : "", m + 1, e->media[m]);
		for (t = 0; t < e->media[m]; t++, i++) {
			const Song *s = &e->songs[i];

			g_string_append_printf(out, "%s{\"id\": \"d3000000-0000-4000-8000-%06u%06u\", \"position\": %u, \"number\":"
				" \"%u\", \"title\": \"%s\", \"length\": %" G_GINT64_FORMAT ", \"artist-credit\": ", t > 0 ? ", " : "",
				e->number, i + 1, t + 1, t + 1, s->title, s->ms);
			credit_json(out);
			g_string_append_printf(out, ", \"recording\": {\"id\": \"e3000000-0000-4000-8000-%012u\", \"title\": \"%s\","
				" \"length\": %" G_GINT64_FORMAT ", \"artist-credit\": ", album->recordings + i + 1, s->title, s->ms);
			credit_json(out);
			g_string_append(out, "}}");
		}
		g_string_append(out, "]}");
	}
	g_string_append(out, "], \"release-group\": ");
	group_json(out, album, NULL);
	g_string_append_c(out, '}');
}

/* The stand-in's answers for @album and its releases @editions: a look-up
 * of each release, the browse of the album's releases, a look-up of the
 * album, and a search by its title. */
static void
answer_album(
	Fixture       *fx,
	const Album   *album,
	const Edition *editions,
	guint          n_editions
){
	g_autoptr(GString) browse = g_string_new(NULL);
	g_autoptr(GString) group = g_string_new(NULL);
	g_autoptr(GString) search = g_string_new(NULL);
	g_autofree gchar *group_path = g_strdup_printf("/ws/2/release-group/%s", album->group);
	g_autofree gchar *by_group = g_strdup_printf("release-group=%s", album->group);
	guint i;

	g_string_append_printf(browse, "{\"release-count\": %u, \"release-offset\": 0, \"releases\": [", n_editions);
	for (i = 0; i < n_editions; i++) {
		g_autoptr(GString) one = g_string_new(NULL);
		g_autofree gchar *path = g_strdup_printf("/ws/2/release/" RELEASE_FMT, editions[i].number);

		release_json(one, album, &editions[i]);
		axis_test_musicbrainz_answer(fx->mb, path, NULL, 200, one->str);
		g_string_append_printf(browse, "%s%s", i > 0 ? ", " : "", one->str);
	}
	g_string_append(browse, "]}");
	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release", by_group, 200, browse->str);
	group_json(group, album, NULL);
	axis_test_musicbrainz_answer(fx->mb, group_path, NULL, 200, group->str);
	g_string_append(search, "{\"created\": \"2026-12-24T00:00:00.000Z\", \"count\": 1, \"offset\": 0,"
		" \"release-groups\": [");
	group_json(search, album, "\"score\": 100, \"count\": 1, ");
	g_string_append(search, "]}");
	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release-group", album->title, 200, search->str);
}

/* Files made in @rel by the generator with @options, one for each of
 * @specs (NUMBER:SECONDS:TITLE). */
static void
make_specs(
	Fixture            *fx,
	const gchar        *rel,
	const gchar *const *options,
	GPtrArray          *specs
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
	for (i = 0; i < specs->len; i++)
		g_ptr_array_add(argv, g_strdup(g_ptr_array_index(specs, i)));
	g_ptr_array_add(argv, NULL);
	g_assert_true(g_spawn_sync(NULL, (gchar **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err,
		&status, &error));
	g_assert_no_error(error);
	if (!g_spawn_check_wait_status(status, NULL))
		g_error("make-music-album.sh failed: %s", err);
}

/* "N:SECONDS:TITLE" of a file of @ms. */
static gchar *
spec_of(
	guint        number,
	gint64       ms,
	const gchar *title
){
	return g_strdup_printf("%u:%" G_GINT64_FORMAT ".%03d:%s", number, ms / 1000, (gint)(ms % 1000), title);
}

static gchar *
reason_of(
	Fixture     *fx,
	const gchar *path
){
	gchar *reason = q(fx, "SELECT coalesce(reason, '-') FROM music_disk_unit WHERE root_id = %" G_GINT64_FORMAT
		" AND path = '%s'", fx->root_id, path);

	g_test_message("%s: %s", path, reason != NULL ? reason : "(none)");
	return reason;
}

/* The state of the album the folder at @path was recognized as. */
static AxisAlbumState
album_state(
	Fixture     *fx,
	const gchar *path
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisAlbumFacts) facts = NULL;
	gint64 album = n(fx, "SELECT album_id FROM music_disk_unit WHERE path = '%s'", path);

	g_assert_cmpint(album, >, 0);
	g_assert_true(axis_music_get(fx->music, album, &facts, &error));
	g_assert_no_error(error);
	axis_test_browse_album_listed(fx->music, album, axis_album_derive(facts, NULL));
	return axis_album_derive(facts, NULL);
}

/* The release the folder at @path was recognized as: its number, from its
 * id (RELEASE_FMT). */
static guint
release_of(
	Fixture     *fx,
	const gchar *path
){
	g_autofree gchar *mbid = q(fx, "SELECT r.mbid FROM music_disk_unit u JOIN meta_music_release r"
		" ON r.id = u.release_id WHERE u.path = '%s'", path);

	g_assert_nonnull(mbid);
	g_assert_true(g_str_has_prefix(mbid, "c3000000-0000-4000-8000-"));
	return (guint)g_ascii_strtoull(mbid + 24, NULL, 10);
}

/* Ferrowmoor's releases: four of its 12 songs (the first, of 2012, and
 * three later ones), and two limited editions of 30 tracks that have its
 * last song at @long_last, the first of them of @limited (a date); with
 * @reissue, also a reissue of its 12 songs (release 5, of 2021) that has
 * the last one at @long_last too. */
static void
answer_ferrowmoor_with(
	Fixture     *fx,
	gint64       long_last,
	const gchar *limited,
	gboolean     reissue
){
	static Song thirty[30];
	static Song twelve[12];
	const Edition editions[] = {
		{ 1, "2012-03-05", { 12, 0 }, ferrow_songs },
		{ 2, "2013-11-11", { 12, 0 }, ferrow_songs },
		{ 3, "2016-02-02", { 12, 0 }, ferrow_songs },
		{ 4, "2020-07-07", { 12, 0 }, ferrow_songs },
		{ 7, limited != NULL ? limited : "2013-05-05", { 16, 14, 0 }, thirty },
		{ 8, "2018-08-08", { 16, 14, 0 }, thirty },
		{ 5, "2021-09-09", { 12, 0 }, twelve },
	};

	memcpy(thirty, ferrow_songs, sizeof(thirty));
	thirty[11].ms = long_last;
	memcpy(twelve, ferrow_songs, sizeof(twelve));
	twelve[11].ms = long_last;
	answer_album(fx, &ferrowmoor, editions, G_N_ELEMENTS(editions) - (reissue ? 0 : 1));
}

static void
answer_ferrowmoor(
	Fixture     *fx,
	gint64       long_last,
	const gchar *limited
){
	answer_ferrowmoor_with(fx, long_last, limited, FALSE);
}

/* Ferrowmoor's 12 songs in @rel, tagged "N of 12" (unless @untotalled)
 * with @release (0: no release id), each 40 ms longer or 60 shorter than on
 * its first release, except the eleventh, @eleventh ms longer, and the
 * last, which is @last long. */
static void
make_ferrowmoor_as(
	Fixture     *fx,
	const gchar *rel,
	guint        release,
	gboolean     untotalled,
	gint64       eleventh,
	gint64       last
){
	g_autofree gchar *id = release > 0 ? g_strdup_printf(RELEASE_FMT, release) : NULL;
	const gchar *options[11] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	guint k = 6;
	guint i;

	if (!untotalled) {
		options[k++] = "-T";
		options[k++] = "12";
	}
	if (id != NULL) {
		options[k++] = "-R";
		options[k++] = id;
	}
	options[k] = NULL;
	for (i = 0; i < 12; i++)
		g_ptr_array_add(specs, spec_of(i + 1, i == 11 ? last : ferrow_songs[i].ms + (i == 10 ? eleventh :
			i % 2 == 0 ? 40 : -60), ferrow_songs[i].title));
	make_specs(fx, rel, options, specs);
}

static void
make_ferrowmoor(
	Fixture     *fx,
	const gchar *rel,
	guint        release,
	gint64       last
){
	make_ferrowmoor_as(fx, rel, release, FALSE, -60, last);
}

#define FERROW_DIR "Mira Example/Ferrowmoor"

/* Case 1: 12 files "of 12", tagged with the release id of the CD of 12
 * tracks, the last 4,071 ms longer than it has the song (and as long as
 * the limited edition of 30 tracks has it).  Sure on the tagged release,
 * 12 of 12, and only that release looked up. */
static void
test_lengths_hand_entered(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *reason = NULL;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 172257, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 172257);
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 1);
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE length_off_ms IS NOT NULL"), ==, 0);
	g_assert_cmpint(album_state(fx, FERROW_DIR), ==, AXIS_ALBUM_IN_LIBRARY);
	reason = reason_of(fx, FERROW_DIR);
	g_assert_true(g_str_has_prefix(reason, "12 of this folder's 12 files match tracks of Ferrowmoor (2012) by Mira "
		"Example, the 2012 CD release (12 tracks)."));
	g_assert_null(strstr(reason, "MusicBrainz lists"));
	assert_nothing_sought(fx);
}

/* The same files with no ids: of the album's releases, the CD of 12 tracks
 * that the files' "of 12" names, not the limited edition of 30 that has the
 * last song at their length (both fit every file).  @data "untotalled": the
 * files say no "of 12", and that edition is the earliest release: the CD,
 * of as many tracks as the folder has files. */
static void
test_lengths_twelve_or_thirty(Fixture *fx, gconstpointer data)
{
	gboolean untotalled = g_strcmp0(data, "untotalled") == 0;

	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 172257, untotalled ? "2011-01-01" : NULL);
	make_ferrowmoor_as(fx, FERROW_DIR, 0, untotalled, -60, 172257);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
	g_assert_cmpint(album_state(fx, FERROW_DIR), ==, AXIS_ALBUM_IN_LIBRARY);
}

/* (Rule 5, the owner's decision of 2026-12-27.)  The sentence a folder's
 * reason and its history give of the edition its tags name, which its files
 * do not fit. */
#define EDITION_SAID "The files' tags name another edition, which they do not fit: "

/*
 * (Rule 5.)  Another edition whose last song really is 16 seconds longer:
 * the files, tagged with the CD's id, fit the CD of 12 with one length off
 * (an outlier, rule 2) and the limited editions of 30 tracks with nothing
 * off.  A complete album is not taken as a part of a larger edition: sure
 * for the CD the tags name, no code, the outlier named, the album In
 * library, no question; and so again when the folder is weighed again for
 * its album (Unit.known).  @data "reissue": a reissue of 12 tracks (release
 * 5) also has the last song at that length, and the files fit it with
 * nothing off: sure for the reissue, with the code edition_other, and the
 * reason and the history say which edition the tags name and what the files
 * do not fit of it; "reissue-id-only": the same, the files with no artist
 * and album tags and their folders' names naming nothing, so that only the
 * release id names the album; "part": the last 6 of the 12 songs, so that
 * neither the CD nor the limited edition has a track for each file and no
 * more: sure for the limited edition, edition_other, as rule 5 takes it.
 */
static void
test_lengths_other_edition(Fixture *fx, gconstpointer data)
{
	gboolean reissue = g_str_has_prefix(data != NULL ? data : "", "reissue");
	gboolean id_only = g_strcmp0(data, "reissue-id-only") == 0;
	gboolean part = g_strcmp0(data, "part") == 0;
	const gchar *dir = id_only ? "Misc/Unsorted Seven" : FERROW_DIR;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *said = NULL;

	if (!tools(fx))
		return;
	answer_ferrowmoor_with(fx, 168186 + 16000, NULL, reissue);
	if (id_only) {
		g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 1u);
		const gchar *options[] = { "-y", "2012", "-T", "12", "-R", id, NULL };
		g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
		guint i;

		for (i = 0; i < 12; i++)
			g_ptr_array_add(specs, spec_of(i + 1, i == 11 ? 168186 + 16000 : ferrow_songs[i].ms + (i % 2 == 0 ? 40 :
				-60), ferrow_songs[i].title));
		make_specs(fx, dir, options, specs);
	} else if (part) {
		g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 1u);
		const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", "-R", id, NULL };
		g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
		guint i;

		for (i = 6; i < 12; i++)
			g_ptr_array_add(specs, spec_of(i + 1, i == 11 ? 168186 + 16000 : ferrow_songs[i].ms + (i % 2 == 0 ? 40 :
				-60), ferrow_songs[i].title));
		make_specs(fx, dir, options, specs);
	} else {
		make_ferrowmoor(fx, dir, 1, 168186 + 16000);
	}
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE candidates = '{}' AND asked_at IS NULL"
		" AND path = '%s'", dir), ==, 1);
	if (part) {
		assert_unit(fx, dir, "sure edition_other");
		g_assert_cmpuint(release_of(fx, dir), ==, 7);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 6);
		reason = reason_of(fx, dir);
		g_assert_cmpstr(reason, ==, "6 of this folder's 6 files match tracks of Ferrowmoor (2012) by Mira Example, the "
			"2013 CD release (30 tracks). " EDITION_SAID "track 12, Glass Ferry, is 16 seconds longer than on that "
			"edition.");
		assert_nothing_sought(fx);
		return;
	}
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
	g_assert_cmpint(album_state(fx, dir), ==, AXIS_ALBUM_IN_LIBRARY);
	reason = reason_of(fx, dir);
	said = q(fx, "SELECT text FROM music_event WHERE kind = 'identified'");
	if (!reissue) {
		assert_unit(fx, dir, "sure -");
		g_assert_cmpuint(release_of(fx, dir), ==, 1);
		g_assert_cmpstr(reason, ==, "12 of this folder's 12 files match tracks of Ferrowmoor (2012) by Mira Example, "
			"the 2012 CD release (12 tracks). Track 12, Glass Ferry, is 16 seconds longer than MusicBrainz lists it.");
		g_assert_null(strstr(said, "another edition"));
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
			" WHERE f.length_off_ms = 16000 AND t.title = 'Glass Ferry'"), ==, 1);
		/* (Weighed again for the album it was recognized as, as after a
		 * change of its files: the same.) */
		axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'pending' WHERE path = '" FERROW_DIR "'");
		(void)identify(fx);
		assert_unit(fx, dir, "sure -");
		g_assert_cmpuint(release_of(fx, dir), ==, 1);
		g_assert_cmpint(album_state(fx, dir), ==, AXIS_ALBUM_IN_LIBRARY);
		g_clear_pointer(&reason, g_free);
		reason = reason_of(fx, dir);
		g_assert_null(strstr(reason, "another edition"));
	} else {
		assert_unit(fx, dir, "sure edition_other");
		g_assert_cmpuint(release_of(fx, dir), ==, 5);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE length_off_ms IS NOT NULL"), ==, 0);
		g_assert_cmpstr(reason, ==, "12 of this folder's 12 files match tracks of Ferrowmoor (2012) by Mira Example, "
			"the 2021 CD release (12 tracks). " EDITION_SAID "track 12, Glass Ferry, is 16 seconds longer than on that "
			"edition.");
		/* (The album's history says it too.) */
		g_assert_nonnull(strstr(said, " " EDITION_SAID "track 12, Glass Ferry, is 16 seconds longer than on that "
			"edition."));
	}
	assert_nothing_sought(fx);
}

/* (Rule 5.)  13 files tagged with the CD's id, the thirteenth no track of
 * the CD of 12 and track 13 of the limited editions: the CD does not fit,
 * and the limited editions are the only ones that fit every file, so sure
 * for the earlier of them (the order of fit_better()), every file linked,
 * and the file named.  @data "later": the first limited edition is dated
 * after the second, so the second is taken. */
static void
test_lengths_edition_extra(Fixture *fx, gconstpointer data)
{
	gboolean later = g_strcmp0(data, "later") == 0;
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 1u);
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-R", id, NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *reason = NULL;
	g_autofree gchar *want = NULL;
	guint i;

	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, later ? "2019-01-01" : NULL);
	for (i = 0; i < 13; i++)
		g_ptr_array_add(specs, spec_of(i + 1, ferrow_songs[i].ms + (i % 2 == 0 ? 40 : -60), ferrow_songs[i].title));
	make_specs(fx, FERROW_DIR, options, specs);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure edition_other");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, later ? 8 : 7);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 13);
	reason = reason_of(fx, FERROW_DIR);
	want = g_strdup_printf("13 of this folder's 13 files match tracks of Ferrowmoor (2012) by Mira Example, the %s CD "
		"release (30 tracks). " EDITION_SAID "13 - Ferrowmoor Demo.flac is not a track of it.", later ? "2018" : "2013");
	g_assert_cmpstr(reason, ==, want);
}

/* (Rule 5.)  13 files tagged with the CD's id, the thirteenth no track of
 * any release of the album: no edition fits every file cleanly, so the
 * folder is asked about as before, and nothing is linked. */
static void
test_lengths_edition_none(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 1u);
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-R", id, NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *reason = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	for (i = 0; i < 12; i++)
		g_ptr_array_add(specs, spec_of(i + 1, ferrow_songs[i].ms + (i % 2 == 0 ? 40 : -60), ferrow_songs[i].title));
	g_ptr_array_add(specs, spec_of(13, 96500, "Oddment Example"));
	make_specs(fx, FERROW_DIR, options, specs);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "asked near");
	reason = reason_of(fx, FERROW_DIR);
	g_assert_true(g_str_has_prefix(reason, "This may be Ferrowmoor (2012) by Mira Example, but "));
	g_assert_nonnull(strstr(reason, "13 - Oddment Example.flac"));
	g_assert_null(strstr(reason, "another edition"));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
}

/*
 * (Rule 5.)  What the tags say of another album is still asked about.
 * @data "group": the files fit the CD their release id names, and their
 * release group id is another album's (asked, tags_other); "group-edition":
 * the same with the last song 16 seconds longer, which a reissue of 12
 * tracks fits (asked, release_other: the album their group id names is not
 * the one the files fit); "album": their release id is another album's, and
 * they fit Ferrowmoor, which their album tag names (asked, release_other).
 */
static void
test_lengths_edition_tags(Fixture *fx, gconstpointer data)
{
	const gchar *variant = data;
	const Edition quill[] = { { 20, "2015-06-01", { 16, 0 }, quill_songs } };
	gboolean album = strcmp(variant, "album") == 0;
	gint64 last = strcmp(variant, "group-edition") == 0 ? 168186 + 16000 : 168186;
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, album ? 20u : 1u);
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", "-R", id,
		album ? NULL : "-g", quillmarsh.group, NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *reason = NULL;
	guint i;

	if (!tools(fx))
		return;
	answer_ferrowmoor_with(fx, last, NULL, strcmp(variant, "group-edition") == 0);
	answer_album(fx, &quillmarsh, quill, G_N_ELEMENTS(quill));
	for (i = 0; i < 12; i++)
		g_ptr_array_add(specs, spec_of(i + 1, i == 11 ? last : ferrow_songs[i].ms + (i % 2 == 0 ? 40 : -60),
			ferrow_songs[i].title));
	make_specs(fx, FERROW_DIR, options, specs);
	scan(fx);
	(void)identify(fx);
	reason = reason_of(fx, FERROW_DIR);
	if (strcmp(variant, "group") == 0) {
		assert_unit(fx, FERROW_DIR, "asked tags_other");
		g_assert_cmpstr(reason, ==, "The files match the tracks of Ferrowmoor (2012) by Mira Example, but their tags "
			"name a different album.");
	} else {
		assert_unit(fx, FERROW_DIR, "asked release_other");
		g_assert_true(g_str_has_prefix(reason, "The files match the tracks of Ferrowmoor (2012) by Mira Example, the "));
		g_assert_nonnull(strstr(reason, ", and not the release their tags name"));
	}
	g_assert_null(strstr(reason, "another edition"));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

#define FERROW_COPY "Mira Example/Ferrowmoor (Copy)"

/*
 * (Rule 5.)  A second copy whose files fit another edition than the one
 * their tags name stays a second copy (Duplicates and the rule of a stale
 * copy read the code second_copy): Ferrowmoor's 12 songs with no ids, the
 * last 16 seconds longer, are recognized as its reissue of 12 tracks that
 * has the song at that length; the same songs tagged with the CD's id, in
 * another folder, are a second copy of it, whose reason says the edition,
 * and Duplicates lists both.  Once the album has no file of those songs any
 * more, the second copy is found and recognized again, now as the album's
 * songs, edition_other.
 */
static void
test_lengths_edition_copy(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) albums = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reason = NULL;
	AxisMusicCopies *copies;
	const AxisMusicCopy *own = NULL;
	const AxisMusicCopy *second = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor_with(fx, 168186 + 16000, NULL, TRUE);
	make_ferrowmoor_as(fx, FERROW_DIR, 0, FALSE, -60, 168186 + 16000);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 5);

	make_ferrowmoor(fx, FERROW_COPY, 1, 168186 + 16000);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_COPY, "sure second_copy");
	reason = reason_of(fx, FERROW_COPY);
	g_assert_cmpstr(reason, ==, "A second copy: the album already has files for 12 of this folder's 12 songs, in "
		"another folder. " EDITION_SAID "track 12, Glass Ferry, is 16 seconds longer than on that edition.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
	g_assert_cmpint(n(fx, "SELECT cardinality(second_files) FROM music_disk_unit WHERE path = '" FERROW_COPY "'"), ==,
		12);

	/* Duplicates: the album, its own copy and the second one. */
	if (!axis_music_copies_list(fx->music, 0, &albums, &error))
		g_error("the copies were not listed: %s", error != NULL ? error->message : "?");
	g_assert_cmpuint(albums->len, ==, 1);
	copies = g_ptr_array_index(albums, 0);
	g_assert_cmpuint(copies->copies->len, ==, 2);
	for (i = 0; i < copies->copies->len; i++) {
		const AxisMusicCopy *c = g_ptr_array_index(copies->copies, i);

		if (c->own)
			own = c;
		else
			second = c;
	}
	g_assert_nonnull(own);
	g_assert_nonnull(second);
	g_assert_cmpuint(own->matched, ==, 12);
	g_assert_cmpuint(second->matched, ==, 12);
	g_assert_nonnull(strstr(second->folder, "Ferrowmoor (Copy)"));

	/* The album's songs gone (its own copy deleted): the second copy is
	 * found by the next run and is the album's songs now. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file WHERE file_id IN (SELECT unnest(file_ids) FROM"
		" music_disk_unit WHERE path = '" FERROW_DIR "')");
	(void)identify(fx);
	if (n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = '" FERROW_COPY "' AND state = 'pending'") == 1)
		(void)identify(fx);
	assert_unit(fx, FERROW_COPY, "sure edition_other");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.rel_path LIKE '" FERROW_COPY "/%%'"), ==, 12);
	g_clear_pointer(&reason, g_free);
	reason = reason_of(fx, FERROW_COPY);
	g_assert_cmpstr(reason, ==, "12 of this folder's 12 files match tracks of Ferrowmoor (2012) by Mira Example, the "
		"2021 CD release (12 tracks). " EDITION_SAID "track 12, Glass Ferry, is 16 seconds longer than on that "
		"edition.");
}

/* Two lengths 25 seconds off of 12 files tagged with the id of a later CD
 * of 12 tracks than the first: more outliers than 12 files take, so asked,
 * about the release the tags name among the CDs alike. */
static void
test_lengths_tagged_alike(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *reason = NULL;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor_as(fx, FERROW_DIR, 3, FALSE, 25000, 168186 + 25000);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "asked near");
	reason = reason_of(fx, FERROW_DIR);
	g_assert_cmpstr(reason, ==, "This may be Ferrowmoor (2012) by Mira Example, but track 11, Hollow Ash, is 25 seconds "
		"longer than on the release the files' tags name, and track 12, Glass Ferry, is 25 seconds longer.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/* Case 2: 14 files of an album of 16 whose lengths MusicBrainz has in whole
 * seconds, each 2.8 to 3.6 seconds longer: sure on the tagged release, 14
 * of its 16 songs. */
static void
test_lengths_whole_seconds(Fixture *fx, gconstpointer data)
{
	static const gchar *const dir = "Mira Example/Quillmarsh";
	const Edition editions[] = { { 20, "2015-06-01", { 16, 0 }, quill_songs } };
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 20u);
	const gchar *options[] = { "-a", "Mira Example", "-A", "Quillmarsh", "-y", "2015", "-T", "16", "-R", id, NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	answer_album(fx, &quillmarsh, editions, G_N_ELEMENTS(editions));
	for (i = 0; i < 16; i++) {
		if (i != 1 && i != 2)
			g_ptr_array_add(specs, spec_of(i + 1, quill_songs[i].ms + quill_longer[i], quill_songs[i].title));
	}
	make_specs(fx, dir, options, specs);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, dir, "sure -");
	g_assert_cmpuint(release_of(fx, dir), ==, 20);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 14);
	g_assert_cmpint(album_state(fx, dir), ==, AXIS_ALBUM_PARTLY);
}

#define OXBOW_DIR "Mira Example/Oxbowmere (Reissue)"

/*
 * Case 3: 27 files of a reissue of two discs, tagged with its release id,
 * every title, disc and number its track's, one length (disc 2, track 7)
 * 1:45 longer than MusicBrainz has it.  @data: "one" (sure, the length
 * recorded on the song's link and said), "two" (a second outlier, 30 s on
 * disc 1's track 4: still at most one in ten, sure), "three" (a third, 45 s
 * short on disc 2's track 12: more than one in ten, asked, each named),
 * "title" (the one outlier's title not its track's either: asked).
 */
static void
test_lengths_outliers(Fixture *fx, gconstpointer data)
{
	const gchar *variant = data;
	const Edition editions[] = {
		{ 30, "2019-09-09", { 10, 17, 0 }, oxbow_songs },
		{ 31, "1998-04-04", { 9, 0 }, oxbow_songs },
		{ 32, "2001-01-01", { 9, 0 }, oxbow_songs },
	};
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 30u);
	const gchar *disc1[] = { "-a", "Mira Example", "-A", "Oxbowmere", "-y", "2019", "-d", "1", "-T", "10", "-R", id,
		NULL };
	const gchar *disc2[] = { "-a", "Mira Example", "-A", "Oxbowmere", "-y", "2019", "-d", "2", "-T", "17", "-R", id,
		NULL };
	g_autoptr(GPtrArray) one = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) two = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *reason = NULL;
	gint64 longer[27];
	guint before;
	guint i;

	if (!tools(fx))
		return;
	memcpy(longer, oxbow_longer, sizeof(longer));
	if (strcmp(variant, "two") == 0 || strcmp(variant, "three") == 0)
		longer[3] = 30000;
	if (strcmp(variant, "three") == 0)
		longer[21] = -45000;
	answer_album(fx, &oxbowmere, editions, G_N_ELEMENTS(editions));
	for (i = 0; i < 27; i++) {
		const gchar *title = i == 16 && strcmp(variant, "title") == 0 ? "Oxbow Interlude" : oxbow_songs[i].title;
		gchar *spec = spec_of(i < 10 ? i + 1 : i - 9, oxbow_songs[i].ms + longer[i], title);

		g_ptr_array_add(i < 10 ? one : two, spec);
	}
	make_specs(fx, OXBOW_DIR, disc1, one);
	make_specs(fx, OXBOW_DIR, disc2, two);
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	reason = reason_of(fx, OXBOW_DIR);
	if (strcmp(variant, "one") == 0 || strcmp(variant, "two") == 0) {
		g_autofree gchar *off = NULL;

		assert_unit(fx, OXBOW_DIR, "sure -");
		/* (The release, then the album's releases, which fit no better.) */
		g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 2);
		g_assert_cmpuint(release_of(fx, OXBOW_DIR), ==, 30);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 27);
		g_assert_cmpint(album_state(fx, OXBOW_DIR), ==, AXIS_ALBUM_IN_LIBRARY);
		g_assert_nonnull(strstr(reason, "27 of this folder's 27 files match tracks of Oxbowmere (2019) by Mira "
			"Example, the 2019 CD release (27 tracks). "));
		g_assert_nonnull(strstr(reason, " Disc 2, track 7, The Seventh Lock, is 1:45 longer than MusicBrainz lists "
			"it."));
		off = q(fx, "SELECT string_agg(f.length_off_ms::text, ',' ORDER BY f.length_off_ms) FROM music_file f"
			" WHERE f.length_off_ms IS NOT NULL");
		if (strcmp(variant, "one") == 0) {
			g_assert_cmpstr(off, ==, "104588");
		} else {
			g_assert_cmpstr(off, ==, "30000,104588");
			g_assert_nonnull(strstr(reason, " Disc 1, track 4, Willow Count, is 30 seconds longer than MusicBrainz "
				"lists it."));
		}
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
			" WHERE f.length_off_ms = 104588 AND t.title = 'The Seventh Lock'"), ==, 1);
	} else if (strcmp(variant, "three") == 0) {
		assert_unit(fx, OXBOW_DIR, "asked near");
		g_assert_true(g_str_has_prefix(reason, "This may be Oxbowmere (2019) by Mira Example, but "));
		g_assert_nonnull(strstr(reason, " than on the release the files' tags name"));
		g_assert_nonnull(strstr(reason, "disc 1, track 4, Willow Count, is 30 seconds longer"));
		g_assert_nonnull(strstr(reason, "disc 2, track 7, The Seventh Lock, is 1:45 longer"));
		g_assert_nonnull(strstr(reason, "disc 2, track 12, Ferry Live, is 45 seconds shorter"));
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
	} else {
		g_autofree gchar *state = unit_of(fx, OXBOW_DIR);

		g_assert_true(g_str_has_prefix(state, "asked "));
		g_assert_nonnull(strstr(reason, "Oxbow Interlude"));
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
	}
}

/* A folder of 3 files, one of them 25 seconds longer than its track: too
 * few for an outlier to be taken, so asked, and the track named. */
static void
test_lengths_three_files(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *reason = NULL;

	(void)data;
	if (!tools(fx))
		return;
	g_ptr_array_add(specs, spec_of(1, 181000, "Copperfen Nights"));
	g_ptr_array_add(specs, spec_of(2, 182000 + 25000, "Lantern Weather"));
	g_ptr_array_add(specs, spec_of(3, 183000, "The Saltmere Road"));
	make_specs(fx, ALBUM_DIR, plain, specs);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "asked near");
	reason = reason_of(fx, ALBUM_DIR);
	g_assert_true(g_str_has_prefix(reason, "This may be Copperfen Nights (2019) by Bo Sample, but track 2, Lantern "
		"Weather, is 25 seconds longer than on "));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/* One outlier among files with no track number: not every file is a track
 * by its number, so asked. */
static void
test_lengths_outlier_unnumbered(Fixture *fx, gconstpointer data)
{
	static const gchar *const unnumbered[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-y", "2019", "-N", NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) last = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *reason = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	for (i = 0; i < 11; i++)
		g_ptr_array_add(specs, spec_of(i + 1, tracks[i].seconds * 1000, tracks[i].title));
	make_specs(fx, ALBUM_DIR, unnumbered, specs);
	g_ptr_array_add(last, spec_of(12, (tracks[11].seconds + 40) * 1000, tracks[11].title));
	make_specs(fx, ALBUM_DIR, plain, last);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "asked near");
	reason = reason_of(fx, ALBUM_DIR);
	g_assert_nonnull(strstr(reason, "track 12, Last Ferry, is 40 seconds longer than on "));
}

/* Files with no track number keep the grace of 3 seconds: the last one, 4
 * seconds longer, is asked about. */
static void
test_lengths_no_numbers(Fixture *fx, gconstpointer data)
{
	static const gchar *const unnumbered[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-y", "2019", "-N", NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *reason = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	for (i = 0; i < 12; i++)
		g_ptr_array_add(specs, spec_of(i + 1, (tracks[i].seconds + (i == 11 ? 4 : 0)) * 1000, tracks[i].title));
	make_specs(fx, ALBUM_DIR, unnumbered, specs);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE track IS NOT NULL"), ==, 0);
	assert_unit(fx, ALBUM_DIR, "asked near");
	reason = reason_of(fx, ALBUM_DIR);
	g_assert_nonnull(strstr(reason, "track 12, Last Ferry, is 4 seconds longer than on "));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/*
 * The migration 20261227010000_music_recognize_again: every album folder
 * that waits for a person or was not recognized for a reason the new rule
 * can change, that no person answered or searched for, is pending again
 * and checked again; a person's answer or search, a folder Axis is sure
 * of, and the other reasons are left as they are.  The real folder, asked
 * under the old rule (case 1), is recognized on the next pass.  Then a file
 * recorded as unreadable (as the probe read some MP3s before migration
 * 20261226221014_probe_tagged_audio_again): its folder, though sure, is
 * pending again with its files to be read, the file is read again, and
 * the album it was recognized as is kept; a person's folder is left.
 */
static void
test_lengths_migration(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *path;
		const gchar *state;
		const gchar *code;
		const gchar *decided_by;
		const gchar *search_album;
		gboolean     again;
	} rows[] = {
		{ "X/near", "asked", "near", NULL, NULL, TRUE },
		{ "X/extra", "asked", "extra", NULL, NULL, TRUE },
		{ "X/release-other", "asked", "release_other", NULL, NULL, TRUE },
		{ "X/tags-other", "asked", "tags_other", NULL, NULL, TRUE },
		{ "X/two-groups", "asked", "two_groups", NULL, NULL, TRUE },
		{ "X/far", "not_recognized", "far", NULL, NULL, TRUE },
		{ "X/no-match", "not_recognized", "no_match", NULL, NULL, FALSE },
		{ "X/two-albums", "not_recognized", "two_albums", NULL, NULL, FALSE },
		{ "X/lookup-failed", "not_recognized", "lookup_failed", NULL, NULL, FALSE },
		{ "X/none-of-these", "not_recognized", "none_of_these", "admin", NULL, FALSE },
		{ "X/searched", "asked", "searched", "admin", "Ferrowmoor", FALSE },
		{ "X/far-searched", "not_recognized", "far", "admin", "Ferrowmoor", FALSE },
		{ "X/near-answered", "asked", "near", "admin", NULL, FALSE },
		{ "X/sure", "sure", NULL, NULL, NULL, FALSE },
	};
	g_autofree gchar *migration = NULL;
	g_autofree gchar *update = NULL;
	g_autofree gchar *reread = NULL;
	g_autofree gchar *title = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *start;
	const gchar *end;
	gint64 unit;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 172257, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 172257);
	scan(fx);
	/* (Its files read, and its look-up not answered: the folder is there,
	 * and pending.) */
	axis_test_musicbrainz_failing(fx->mb, 1);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "pending -");
	unit = unit_id(fx, FERROW_DIR);
	g_assert_cmpint(unit, >, 0);
	/* As the old rule left it: asked. */
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_disk_unit SET state = 'asked', code = 'release_other',"
			" reason = 'Its tags name a release its files do not fit.', distance = 0.05, worst = 0.3,"
			" problem = 'A made-up problem.', attempts = 1, retry_after = now() + interval '1 hour',"
			" looked_at = now() WHERE id = %" G_GINT64_FORMAT, unit);

		axis_test_db_exec(fx->t->db, sql);
	}
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files, stamp,"
			" files_read, state, code, reason, distance, worst, decided_by, search_album, asked_at, looked_at)"
			" SELECT root_id, 'album', '%s', '%s', files, stamp, true, '%s', %s%s%s, 'A made-up reason.', 0.1, 0.2,"
			" %s%s%s, %s%s%s, %s, now() FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT, rows[i].path, rows[i].path,
			rows[i].state, rows[i].code != NULL ? "'" : "", rows[i].code != NULL ? rows[i].code : "NULL",
			rows[i].code != NULL ? "'" : "", rows[i].decided_by != NULL ? "'" : "", rows[i].decided_by != NULL ?
			rows[i].decided_by : "NULL", rows[i].decided_by != NULL ? "'" : "", rows[i].search_album != NULL ? "'" : "",
			rows[i].search_album != NULL ? rows[i].search_album : "NULL", rows[i].search_album != NULL ? "'" : "",
			rows[i].decided_by != NULL ? "now()" : "NULL", unit);

		axis_test_db_exec(fx->t->db, sql);
	}
	/* A folder the index lost, kept for a person's answer: left. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET gone_at = now() WHERE path = 'X/two-groups'");

	g_assert_true(g_file_get_contents("data/migrations/20261227010000_music_recognize_again.sql", &migration, NULL,
		&error));
	g_assert_no_error(error);
	start = strstr(migration, "\nUPDATE music_disk_unit ");
	g_assert_nonnull(start);
	end = strstr(start, ";\n");
	g_assert_nonnull(end);
	update = g_strndup(start + 1, (gsize)(end - start));
	start = strstr(end, "\nWITH again AS (");
	g_assert_nonnull(start);
	end = strstr(start, ";\n");
	g_assert_nonnull(end);
	reread = g_strndup(start + 1, (gsize)(end - start));
	axis_test_db_exec(fx->t->db, update);

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		gboolean again = rows[i].again && strcmp(rows[i].path, "X/two-groups") != 0;
		g_autofree gchar *got = q(fx, "SELECT state || ' ' || coalesce(code, '-') || ' ' || coalesce(reason, '-') ||"
			" ' ' || coalesce(distance::text, '-') || ' ' || coalesce(decided_by, '-') || ' ' ||"
			" coalesce(search_album, '-') || ' ' || files_read FROM music_disk_unit WHERE path = '%s'", rows[i].path);
		g_autofree gchar *want = again ? g_strdup("pending - - - - - true") :
			g_strdup_printf("%s %s A made-up reason. 0.1 %s %s true", rows[i].state, rows[i].code != NULL ?
			rows[i].code : "-", rows[i].decided_by != NULL ? rows[i].decided_by : "-", rows[i].search_album != NULL ?
			rows[i].search_album : "-");

		g_assert_cmpstr(got, ==, want);
	}
	assert_unit(fx, FERROW_DIR, "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT " AND title_id IS NULL"
		" AND asked_at IS NULL AND candidates = '{}' AND attempts = 0 AND problem IS NULL AND retry_after IS NULL"
		" AND files_read", unit), ==, 1);

	/* The next pass: the real folder recognized.  (The made-up rows have no
	 * files of their own to read.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'not_recognized', code = 'no_match',"
		" reason = 'A made-up reason.' WHERE path LIKE 'X/%%' AND state = 'pending'");
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);

	/* A file recorded as unreadable, and a person's folder that holds it
	 * too. */
	unit = unit_id(fx, FERROW_DIR);
	title = q(fx, "SELECT title_id::text FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT, unit);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET ok = false, duration_ms = NULL, title = NULL,"
		" track = NULL, release_id = NULL WHERE file_id = (SELECT min(f) FROM music_disk_unit u, unnest(u.file_ids) f"
		" WHERE u.path = 'Mira Example/Ferrowmoor')");
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET file_ids = (SELECT file_ids FROM music_disk_unit WHERE"
		" path = 'Mira Example/Ferrowmoor'), state = 'asked', code = 'near', decided_by = 'admin',"
		" reason = 'A made-up reason.' WHERE path = 'X/near-answered'");
	axis_test_db_exec(fx->t->db, reread);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT " AND state = 'pending'"
		" AND code IS NULL AND reason IS NULL AND NOT files_read AND title_id::text = '%s'", unit, title), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE path = 'X/near-answered' AND state = 'asked'"
		" AND reason = 'A made-up reason.'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE NOT ok AND mtime_sec IS NULL"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE mtime_sec IS NULL"), ==, 1);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE NOT ok"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT " AND title_id::text ="
		" '%s'", unit, title), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
}

#define LARCH_DIR   "Mira Example/Larchwell"
#define LARCH_STALE "e3999999-0000-4000-8000-000000000004"

/* Larchwell's 9 songs in LARCH_DIR, each tagged with its release (number
 * 40), its disc and "N of" its disc's tracks, and within a tenth of a second
 * of its track: disc 1's files with their recordings' ids, except track 4,
 * whose id is one MusicBrainz no longer gives it (LARCH_STALE), and disc 2's
 * with none, as a tagger that writes none leaves them. */
static void
make_larchwell(Fixture *fx)
{
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 40u);
	const gchar *disc1[] = { "-a", "Mira Example", "-A", "Larchwell", "-y", "2014", "-d", "1", "-T", "5", "-R", id,
		"-r", "e3000000-0000-4000-8000-", NULL };
	const gchar *stale[] = { "-a", "Mira Example", "-A", "Larchwell", "-y", "2014", "-d", "1", "-T", "5", "-R", id,
		"-r", "e3999999-0000-4000-8000-", NULL };
	const gchar *disc2[] = { "-a", "Mira Example", "-A", "Larchwell", "-y", "2014", "-d", "2", "-T", "4", "-R", id,
		NULL };
	g_autoptr(GPtrArray) one = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) fourth = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) two = g_ptr_array_new_with_free_func(g_free);
	guint i;

	for (i = 0; i < 9; i++) {
		gchar *spec = spec_of(i < 5 ? i + 1 : i - 4, larch_songs[i].ms + (i % 2 == 0 ? 40 : -60), larch_songs[i].title);

		g_ptr_array_add(i == 3 ? fourth : i < 5 ? one : two, spec);
	}
	make_specs(fx, LARCH_DIR, disc1, one);
	make_specs(fx, LARCH_DIR, stale, fourth);
	make_specs(fx, LARCH_DIR, disc2, two);
}

/*
 * A folder of 9 files on two discs, tagged with their release, each its
 * track by title, disc, number and length, one of whose recording ids (disc
 * 1, track 4) is not the one MusicBrainz now gives that track (it merges
 * recordings and points tracks at others): the id is left out of that
 * file's distance, so the folder is sure for the tagged release, with every
 * file linked and the stale one as its own track's recording.  (Before, that
 * pair's distance was 10 of 16, over 0.40, and the folder not recognized,
 * "far".)
 */
static void
test_lengths_recording_stale(Fixture *fx, gconstpointer data)
{
	const Edition editions[] = { { 40, "2014-04-04", { 5, 4, 0 }, larch_songs } };
	g_autofree gchar *reason = NULL;
	g_autofree gchar *linked = NULL;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	answer_album(fx, &larchwell, editions, G_N_ELEMENTS(editions));
	make_larchwell(fx);
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	/* (The ids as read: disc 1's five, one of them stale.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE recording_id IS NOT NULL"), ==, 5);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE recording_id = '" LARCH_STALE "'"), ==, 1);
	assert_unit(fx, LARCH_DIR, "sure -");
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 1);
	g_assert_cmpuint(release_of(fx, LARCH_DIR), ==, 40);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 9);
	g_assert_cmpint(album_state(fx, LARCH_DIR), ==, AXIS_ALBUM_IN_LIBRARY);
	linked = q(fx, "SELECT rec.mbid FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
		" JOIN meta_music_recording rec ON rec.id = f.recording_id WHERE t.title = 'Example Hollow'");
	g_assert_cmpstr(linked, ==, "e3000000-0000-4000-8000-000000000004");
	reason = reason_of(fx, LARCH_DIR);
	g_assert_true(g_str_has_prefix(reason, "9 of this folder's 9 files match tracks of Larchwell (2014) by Mira "
		"Example, the 2014 CD release (9 tracks)."));
}

/* A folder far off names its files in the singular when there is one:
 * @data "one" (the folder's one file, a title that is not its track's nor
 * close to it, "Under Elms" for "Under Larches"), "two" (1 of its 2 files
 * differs).  The sentence quotes the file's title tag and the track's
 * title. */
static void
test_lengths_far_wording(Fixture *fx, gconstpointer data)
{
	const Edition editions[] = { { 40, "2014-04-04", { 5, 4, 0 }, larch_songs } };
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 40u);
	const gchar *disc2[] = { "-a", "Mira Example", "-A", "Larchwell", "-y", "2014", "-d", "2", "-T", "4", "-R", id,
		NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	gboolean two = g_strcmp0(data, "two") == 0;
	g_autofree gchar *reason = NULL;

	if (!tools(fx))
		return;
	answer_album(fx, &larchwell, editions, G_N_ELEMENTS(editions));
	g_ptr_array_add(specs, spec_of(1, larch_songs[5].ms, "Under Elms"));
	if (two)
		g_ptr_array_add(specs, spec_of(2, larch_songs[6].ms, larch_songs[6].title));
	make_specs(fx, LARCH_DIR, disc2, specs);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, LARCH_DIR, "not_recognized far");
	reason = reason_of(fx, LARCH_DIR);
	g_assert_cmpstr(reason, ==, two ? "The files do not match the tracks of Larchwell (2014) by Mira Example closely "
		"enough. 1 of the folder's 2 files differs: 01 - Under Elms.flac is titled \"Under Elms\", and disc 2, track "
		"1 is \"Under Larches\"." : "The folder's one file does not match the tracks of Larchwell (2014) by Mira "
		"Example closely enough: 01 - Under Elms.flac is titled \"Under Elms\", and disc 2, track 1 is \"Under "
		"Larches\".");
}

/*
 * The migration 20261227013000_music_recognize_far_again: every album folder
 * that waits for a person or was not recognized for a reason that a stale
 * recording id can give, that no person answered or searched for, that the
 * index has, and a file of which carries a recording id, is pending again
 * and checked again; one whose files carry none, a person's answer or
 * search, a folder Axis is sure of, one the index lost and the other reasons
 * are left as they are.  The real folder, not recognized under the old rule,
 * is recognized on the next pass, its files not read again.
 */
static void
test_lengths_recording_migration(Fixture *fx, gconstpointer data)
{
	/* A row's files: the real folder's (ALL), those of it without a
	 * recording id (NONE: disc 2's), or those and the stale one (ONE). */
	enum { ALL, NONE, ONE };
	static const struct
	{
		const gchar *path;
		const gchar *state;
		const gchar *code;
		const gchar *decided_by;
		const gchar *search_album;
		gint         files;
		gboolean     again;
	} rows[] = {
		{ "X/far", "not_recognized", "far", NULL, NULL, ALL, TRUE },
		{ "X/far-one-id", "not_recognized", "far", NULL, NULL, ONE, TRUE },
		{ "X/near", "asked", "near", NULL, NULL, ALL, TRUE },
		{ "X/extra", "asked", "extra", NULL, NULL, ALL, TRUE },
		{ "X/release-other", "asked", "release_other", NULL, NULL, ALL, TRUE },
		{ "X/tags-other", "asked", "tags_other", NULL, NULL, ALL, TRUE },
		{ "X/two-groups", "asked", "two_groups", NULL, NULL, ALL, TRUE },
		{ "X/far-no-ids", "not_recognized", "far", NULL, NULL, NONE, FALSE },
		{ "X/near-no-ids", "asked", "near", NULL, NULL, NONE, FALSE },
		{ "X/no-match", "not_recognized", "no_match", NULL, NULL, ALL, FALSE },
		{ "X/lookup-failed", "not_recognized", "lookup_failed", NULL, NULL, ALL, FALSE },
		{ "X/none-of-these", "not_recognized", "none_of_these", "admin", NULL, ALL, FALSE },
		{ "X/far-searched", "not_recognized", "far", "admin", "Larchwell", ALL, FALSE },
		{ "X/near-answered", "asked", "near", "admin", NULL, ALL, FALSE },
		{ "X/sure", "sure", NULL, NULL, NULL, ALL, FALSE },
		{ "X/far-gone", "not_recognized", "far", NULL, NULL, ALL, FALSE },
	};
	static const gchar *const files_of[] = {
		"u.file_ids",
		"(SELECT array_agg(m.file_id) FROM music_disk_file m WHERE m.file_id = ANY (u.file_ids)"
		" AND m.recording_id IS NULL)",
		"(SELECT array_agg(m.file_id) FROM music_disk_file m WHERE m.file_id = ANY (u.file_ids)"
		" AND (m.recording_id IS NULL OR m.recording_id = '" LARCH_STALE "'))",
	};
	const Edition editions[] = { { 40, "2014-04-04", { 5, 4, 0 }, larch_songs } };
	g_autofree gchar *migration = NULL;
	g_autofree gchar *update = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *start;
	const gchar *end;
	gint64 unit;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	answer_album(fx, &larchwell, editions, G_N_ELEMENTS(editions));
	make_larchwell(fx);
	scan(fx);
	/* (Its files read, and its look-up not answered: the folder is there,
	 * and pending.) */
	axis_test_musicbrainz_failing(fx->mb, 1);
	(void)identify(fx);
	assert_unit(fx, LARCH_DIR, "pending -");
	unit = unit_id(fx, LARCH_DIR);
	g_assert_cmpint(unit, >, 0);
	/* As the old rule left it: not recognized, far off. */
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_disk_unit SET state = 'not_recognized', code = 'far',"
			" reason = 'The files do not match Larchwell closely enough.', distance = 0.0175, worst = 0.625,"
			" problem = 'A made-up problem.', attempts = 1, retry_after = now() + interval '1 hour',"
			" looked_at = now() WHERE id = %" G_GINT64_FORMAT, unit);

		axis_test_db_exec(fx->t->db, sql);
	}
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files,"
			" file_ids, stamp, files_read, state, code, reason, distance, worst, decided_by, search_album, asked_at,"
			" looked_at) SELECT u.root_id, 'album', '%s', '%s', u.files, %s, u.stamp, true, '%s', %s%s%s,"
			" 'A made-up reason.', 0.1, 0.2, %s%s%s, %s%s%s, %s, now() FROM music_disk_unit u WHERE u.id = %"
			G_GINT64_FORMAT, rows[i].path, rows[i].path, files_of[rows[i].files], rows[i].state, rows[i].code != NULL ?
			"'" : "", rows[i].code != NULL ? rows[i].code : "NULL", rows[i].code != NULL ? "'" : "",
			rows[i].decided_by != NULL ? "'" : "", rows[i].decided_by != NULL ? rows[i].decided_by : "NULL",
			rows[i].decided_by != NULL ? "'" : "", rows[i].search_album != NULL ? "'" : "", rows[i].search_album != NULL ?
			rows[i].search_album : "NULL", rows[i].search_album != NULL ? "'" : "", rows[i].decided_by != NULL ? "now()" :
			"NULL", unit);

		axis_test_db_exec(fx->t->db, sql);
	}
	/* (Disc 2's 4 files carry no recording id; with the stale one, 5.) */
	g_assert_cmpint(n(fx, "SELECT cardinality(file_ids) FROM music_disk_unit WHERE path = 'X/far-no-ids'"), ==, 4);
	g_assert_cmpint(n(fx, "SELECT cardinality(file_ids) FROM music_disk_unit WHERE path = 'X/far-one-id'"), ==, 5);
	/* A folder the index lost, kept for a person's answer: left. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET gone_at = now() WHERE path = 'X/far-gone'");

	g_assert_true(g_file_get_contents("data/migrations/20261227013000_music_recognize_far_again.sql", &migration,
		NULL, &error));
	g_assert_no_error(error);
	start = strstr(migration, "\nUPDATE music_disk_unit ");
	g_assert_nonnull(start);
	end = strstr(start, ";\n");
	g_assert_nonnull(end);
	update = g_strndup(start + 1, (gsize)(end - start));
	axis_test_db_exec(fx->t->db, update);

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *got = q(fx, "SELECT state || ' ' || coalesce(code, '-') || ' ' || coalesce(reason, '-') ||"
			" ' ' || coalesce(distance::text, '-') || ' ' || coalesce(decided_by, '-') || ' ' ||"
			" coalesce(search_album, '-') || ' ' || files_read FROM music_disk_unit WHERE path = '%s'", rows[i].path);
		g_autofree gchar *want = rows[i].again ? g_strdup("pending - - - - - true") :
			g_strdup_printf("%s %s A made-up reason. 0.1 %s %s true", rows[i].state, rows[i].code != NULL ?
			rows[i].code : "-", rows[i].decided_by != NULL ? rows[i].decided_by : "-", rows[i].search_album != NULL ?
			rows[i].search_album : "-");

		g_test_message("%s: %s", rows[i].path, got);
		g_assert_cmpstr(got, ==, want);
	}
	assert_unit(fx, LARCH_DIR, "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT " AND title_id IS NULL"
		" AND asked_at IS NULL AND candidates = '{}' AND attempts = 0 AND problem IS NULL AND retry_after IS NULL"
		" AND distance IS NULL AND worst IS NULL AND files_read", unit), ==, 1);

	/* The next pass: the real folder recognized, with what its files said.
	 * (The made-up rows are set aside: they share its files.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'not_recognized', code = 'no_match',"
		" reason = 'A made-up reason.' WHERE path LIKE 'X/%%' AND state = 'pending'");
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	(void)identify(fx);
	assert_unit(fx, LARCH_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, LARCH_DIR), ==, 40);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 9);
}

/* A song of Ferrowmoor whose title tag is typed otherwise: its index (from
 * 0) and its tag. */
typedef struct
{
	guint        index;
	const gchar *title;
} Retitled;

/* Ferrowmoor's 12 songs in FERROW_DIR, tagged "N of 12" with its first
 * release, each within a tenth of a second of its track, with the title tags
 * of @retitled (ended by a NULL title) in place of their tracks' titles. */
static void
make_ferrowmoor_titled(
	Fixture        *fx,
	const Retitled *retitled
){
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 1u);
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", "-R", id, NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	guint i;
	guint k;

	for (i = 0; i < 12; i++) {
		const gchar *title = ferrow_songs[i].title;

		for (k = 0; retitled[k].title != NULL; k++) {
			if (retitled[k].index == i)
				title = retitled[k].title;
		}
		g_ptr_array_add(specs, spec_of(i + 1, ferrow_songs[i].ms + (i % 2 == 0 ? 40 : -60), title));
	}
	make_specs(fx, FERROW_DIR, options, specs);
}

/* Track 8's title tag one letter off (rule 4's shape b). */
static const Retitled tyde[] = { { 7, "Example Tyde" }, { 0, NULL } };

/*
 * (Rule 4.)  12 files tagged with their release, each its track by disc,
 * number and length, whose title tags differ slightly from MusicBrainz's
 * titles: before, asked about ("the title of 08 - Example Tyde.flac is not
 * that of track 8"), and with more than two such files not recognized.
 * Now sure for the tagged release, every file linked, and the reason says
 * it: @data "one" (one letter off, the tag quoted), "four" (spacing and
 * single letters on four files, counted).
 */
static void
test_lengths_title_close(Fixture *fx, gconstpointer data)
{
	static const Retitled four[] = {
		{ 1, "SlateLantern" }, { 4, "Low marsh" }, { 7, "Example Tyde" }, { 9, "The Weir Clok" }, { 0, NULL }
	};
	gboolean many = g_strcmp0(data, "four") == 0;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *said = NULL;
	guint before;

	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor_titled(fx, many ? four : tyde);
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 1);
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
	g_assert_cmpint(album_state(fx, FERROW_DIR), ==, AXIS_ALBUM_IN_LIBRARY);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
		" WHERE t.title = 'Example Tide' AND t.position = 8"), ==, 1);
	reason = reason_of(fx, FERROW_DIR);
	g_assert_cmpstr(reason, ==, many ? "12 of this folder's 12 files match tracks of Ferrowmoor (2012) by Mira Example, "
		"the 2012 CD release (12 tracks). The title tags of 4 files differ slightly from their tracks' titles." :
		"12 of this folder's 12 files match tracks of Ferrowmoor (2012) by Mira Example, the 2012 CD release (12 "
		"tracks). Track 8's title tag differs slightly (\"Example Tyde\").");
	/* (The album's history says it too.) */
	said = q(fx, "SELECT text FROM music_event WHERE kind = 'identified'");
	g_assert_nonnull(strstr(said, many ? " The title tags of 4 files differ slightly" :
		" Track 8's title tag differs slightly (\"Example Tyde\")."));
}

/* Tallowmere: three songs whose titles MusicBrainz writes with the
 * multiplication sign. */
static const Album tallowmere = { "b1000000-0000-4000-8000-000000000034", "Tallowmere", "2016-06-06", 4000 };
static const Song tallow_songs[3] = {
	{ "tallow \xc3\x97 amber", 201500 }, { "slate \xc3\x97 amber", 187250 }, { "fen \xc3\x97 copper", 233400 },
};

#define TALLOW_DIR "Mira Example/Tallowmere"

/*
 * (Rule 4's shape c.)  A folder of three files tagged with their release,
 * each its track by number and length, whose title tags write "x" where
 * MusicBrainz writes the multiplication sign: before, none of the three
 * fitted by title and the folder was not recognized; now the sign is the
 * letter x, the titles are their tracks' own, and the folder is sure with
 * nothing to say of its titles.
 */
static void
test_lengths_title_sign(Fixture *fx, gconstpointer data)
{
	const Edition editions[] = { { 50, "2016-06-06", { 3, 0 }, tallow_songs } };
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 50u);
	const gchar *options[] = { "-a", "Mira Example", "-A", "Tallowmere", "-y", "2016", "-T", "3", "-R", id, NULL };
	static const gchar *const tags[] = { "tallow x amber", "slate x amber", "fen x copper" };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *reason = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	answer_album(fx, &tallowmere, editions, G_N_ELEMENTS(editions));
	for (i = 0; i < 3; i++)
		g_ptr_array_add(specs, spec_of(i + 1, tallow_songs[i].ms + 300, tags[i]));
	make_specs(fx, TALLOW_DIR, options, specs);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, TALLOW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, TALLOW_DIR), ==, 50);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 3);
	reason = reason_of(fx, TALLOW_DIR);
	g_assert_cmpstr(reason, ==, "3 of this folder's 3 files match tracks of Tallowmere (2016) by Mira Example, the "
		"2016 CD release (3 tracks).");
}

/*
 * (Rule 4.)  A title tag farther from its track's than the bound (track 8,
 * "Example Tidings" for "Example Tide", 4 letters of 15), the file's number
 * and length its track's: still asked, and the question names the file, its
 * title tag and the track's title, so that a name that looks like the
 * track's is not taken for what was compared.
 */
static void
test_lengths_title_far(Fixture *fx, gconstpointer data)
{
	static const Retitled tidings[] = { { 7, "Example Tidings" }, { 0, NULL } };
	g_autofree gchar *reason = NULL;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor_titled(fx, tidings);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "asked near");
	reason = reason_of(fx, FERROW_DIR);
	g_assert_cmpstr(reason, ==, "This may be Ferrowmoor (2012) by Mira Example, but 08 - Example Tidings.flac is "
		"titled \"Example Tidings\", and track 8 is \"Example Tide\".");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 0);
}

/*
 * The migration 20261227030000_music_recognize_titles_again: every album
 * folder that waits for a person or was not recognized for a reason a title
 * close to its track's can give (extra, far, near, release_other,
 * tags_other), that no person answered or searched for and that the index
 * has, is pending again and checked again, whether its files carry
 * recording ids or not; a person's answer or search, a folder Axis is sure
 * of, one the index lost, two albums alike and the other reasons are left
 * as they are.  The real folder, asked about under the old rule, is
 * recognized on the next pass, its files not read again.
 */
static void
test_lengths_titles_migration(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *path;
		const gchar *state;
		const gchar *code;
		const gchar *decided_by;
		const gchar *search_album;
		gboolean     again;
	} rows[] = {
		{ "X/far", "not_recognized", "far", NULL, NULL, TRUE },
		{ "X/near", "asked", "near", NULL, NULL, TRUE },
		{ "X/extra", "asked", "extra", NULL, NULL, TRUE },
		{ "X/release-other", "asked", "release_other", NULL, NULL, TRUE },
		{ "X/tags-other", "asked", "tags_other", NULL, NULL, TRUE },
		{ "X/two-groups", "asked", "two_groups", NULL, NULL, FALSE },
		{ "X/no-match", "not_recognized", "no_match", NULL, NULL, FALSE },
		{ "X/lookup-failed", "not_recognized", "lookup_failed", NULL, NULL, FALSE },
		{ "X/none-of-these", "not_recognized", "none_of_these", "admin", NULL, FALSE },
		{ "X/far-searched", "not_recognized", "far", "admin", "Ferrowmoor", FALSE },
		{ "X/near-answered", "asked", "near", "admin", NULL, FALSE },
		{ "X/sure", "sure", NULL, NULL, NULL, FALSE },
		{ "X/far-gone", "not_recognized", "far", NULL, NULL, FALSE },
	};
	g_autofree gchar *migration = NULL;
	g_autofree gchar *update = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *start;
	const gchar *end;
	gint64 unit;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor_titled(fx, tyde);
	scan(fx);
	/* (Its files read, and its look-up not answered: the folder is there,
	 * and pending.) */
	axis_test_musicbrainz_failing(fx->mb, 1);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "pending -");
	unit = unit_id(fx, FERROW_DIR);
	g_assert_cmpint(unit, >, 0);
	/* (Its files carry no recording id: the migration does not ask.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE recording_id IS NOT NULL"), ==, 0);
	/* As the old rule left it: asked about, track 8's title not its own. */
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_disk_unit SET state = 'asked', code = 'near',"
			" reason = 'This may be Ferrowmoor, but a title differs.', distance = 0.0021, worst = 0.0577,"
			" problem = 'A made-up problem.', attempts = 1, retry_after = now() + interval '1 hour',"
			" asked_at = now(), looked_at = now() WHERE id = %" G_GINT64_FORMAT, unit);

		axis_test_db_exec(fx->t->db, sql);
	}
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files,"
			" file_ids, stamp, files_read, state, code, reason, distance, worst, decided_by, search_album, asked_at,"
			" looked_at) SELECT u.root_id, 'album', '%s', '%s', u.files, u.file_ids, u.stamp, true, '%s', %s%s%s,"
			" 'A made-up reason.', 0.1, 0.2, %s%s%s, %s%s%s, %s, now() FROM music_disk_unit u WHERE u.id = %"
			G_GINT64_FORMAT, rows[i].path, rows[i].path, rows[i].state, rows[i].code != NULL ? "'" : "",
			rows[i].code != NULL ? rows[i].code : "NULL", rows[i].code != NULL ? "'" : "",
			rows[i].decided_by != NULL ? "'" : "", rows[i].decided_by != NULL ? rows[i].decided_by : "NULL",
			rows[i].decided_by != NULL ? "'" : "", rows[i].search_album != NULL ? "'" : "", rows[i].search_album != NULL ?
			rows[i].search_album : "NULL", rows[i].search_album != NULL ? "'" : "", rows[i].decided_by != NULL ? "now()" :
			"NULL", unit);

		axis_test_db_exec(fx->t->db, sql);
	}
	/* A folder the index lost, kept for a person's answer: left. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET gone_at = now() WHERE path = 'X/far-gone'");

	g_assert_true(g_file_get_contents("data/migrations/20261227030000_music_recognize_titles_again.sql", &migration,
		NULL, &error));
	g_assert_no_error(error);
	start = strstr(migration, "\nUPDATE music_disk_unit ");
	g_assert_nonnull(start);
	end = strstr(start, ";\n");
	g_assert_nonnull(end);
	update = g_strndup(start + 1, (gsize)(end - start));
	axis_test_db_exec(fx->t->db, update);

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *got = q(fx, "SELECT state || ' ' || coalesce(code, '-') || ' ' || coalesce(reason, '-') ||"
			" ' ' || coalesce(distance::text, '-') || ' ' || coalesce(decided_by, '-') || ' ' ||"
			" coalesce(search_album, '-') || ' ' || files_read FROM music_disk_unit WHERE path = '%s'", rows[i].path);
		g_autofree gchar *want = rows[i].again ? g_strdup("pending - - - - - true") :
			g_strdup_printf("%s %s A made-up reason. 0.1 %s %s true", rows[i].state, rows[i].code != NULL ?
			rows[i].code : "-", rows[i].decided_by != NULL ? rows[i].decided_by : "-", rows[i].search_album != NULL ?
			rows[i].search_album : "-");

		g_test_message("%s: %s", rows[i].path, got);
		g_assert_cmpstr(got, ==, want);
	}
	assert_unit(fx, FERROW_DIR, "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT " AND title_id IS NULL"
		" AND asked_at IS NULL AND candidates = '{}' AND attempts = 0 AND problem IS NULL AND retry_after IS NULL"
		" AND distance IS NULL AND worst IS NULL AND files_read", unit), ==, 1);

	/* The next pass: the real folder recognized, with what its files said.
	 * (The made-up rows are set aside: they share its files.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'not_recognized', code = 'no_match',"
		" reason = 'A made-up reason.' WHERE path LIKE 'X/%%' AND state = 'pending'");
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
}

/*
 * The migration 20261227060000_music_recognize_editions_again (rule 5):
 * every album folder asked about with the code release_other that no
 * person answered or searched for and that the index has is pending again
 * and checked again; each guard alone keeps its folder (a person's
 * decision, answer or search, a folder the index lost, one not recognized,
 * folders of songs on their own), and the other codes, a folder Axis is
 * sure of and one already taken as another edition are left as they are.
 * The real folder, 12 songs tagged with the CD of 12 and asked about under
 * the old rule because the limited editions of 30 tracks fit its last song
 * more closely, is sure for that CD on the next pass, complete, its files
 * not read again.
 */
static void
test_lengths_editions_migration(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *path;
		const gchar *kind;
		const gchar *state;
		const gchar *code;
		const gchar *decided_by;
		gboolean     answer;
		const gchar *search_album;
		gboolean     again;
	} rows[] = {
		{ "X/release-other", "album", "asked", "release_other", NULL, FALSE, NULL, TRUE },
		{ "X/release-other-decided", "album", "asked", "release_other", "admin", FALSE, NULL, FALSE },
		{ "X/release-other-answer", "album", "asked", "release_other", NULL, TRUE, NULL, FALSE },
		{ "X/release-other-searched", "album", "asked", "release_other", NULL, FALSE, "Ferrowmoor", FALSE },
		{ "X/release-other-gone", "album", "asked", "release_other", NULL, FALSE, NULL, FALSE },
		{ "X/release-other-songs", "songs", "asked", "release_other", NULL, FALSE, NULL, FALSE },
		{ "X/release-other-not-recognized", "album", "not_recognized", "release_other", NULL, FALSE, NULL, FALSE },
		{ "X/near", "album", "asked", "near", NULL, FALSE, NULL, FALSE },
		{ "X/extra", "album", "asked", "extra", NULL, FALSE, NULL, FALSE },
		{ "X/tags-other", "album", "asked", "tags_other", NULL, FALSE, NULL, FALSE },
		{ "X/two-groups", "album", "asked", "two_groups", NULL, FALSE, NULL, FALSE },
		{ "X/far", "album", "not_recognized", "far", NULL, FALSE, NULL, FALSE },
		{ "X/sure", "album", "sure", NULL, NULL, FALSE, NULL, FALSE },
		{ "X/sure-edition", "album", "sure", "edition_other", NULL, FALSE, NULL, FALSE },
	};
	g_autofree gchar *migration = NULL;
	g_autofree gchar *update = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *start;
	const gchar *end;
	gint64 unit;
	gint64 title;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186 + 16000, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 168186 + 16000);
	scan(fx);
	/* (Its files read, and its look-up not answered: the folder is there,
	 * and pending.) */
	axis_test_musicbrainz_failing(fx->mb, 1);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "pending -");
	unit = unit_id(fx, FERROW_DIR);
	g_assert_cmpint(unit, >, 0);
	/* As the old rule left it: asked about the limited edition. */
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_disk_unit SET state = 'asked', code = 'release_other',"
			" reason = 'The files match the tracks of Ferrowmoor, and not the release their tags name.',"
			" distance = 0.0021, worst = 0.0577, problem = 'A made-up problem.', attempts = 1,"
			" retry_after = now() + interval '1 hour', asked_at = now(), looked_at = now() WHERE id = %"
			G_GINT64_FORMAT, unit);

		axis_test_db_exec(fx->t->db, sql);
	}
	/* (An album a person may have named, for the answer alone.) */
	title = n(fx, "INSERT INTO meta_title (kind, title, provider, provider_id) VALUES ('album', 'Made-up Answer',"
		" 'fixture', 'made-up-answer') RETURNING id");
	g_assert_cmpint(title, >, 0);
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *code = rows[i].code != NULL ? g_strdup_printf("'%s'", rows[i].code) : g_strdup("NULL");
		g_autofree gchar *by = rows[i].decided_by != NULL ? g_strdup_printf("'%s'", rows[i].decided_by) :
			g_strdup("NULL");
		g_autofree gchar *search = rows[i].search_album != NULL ? g_strdup_printf("'%s'", rows[i].search_album) :
			g_strdup("NULL");
		g_autofree gchar *answer = rows[i].answer ? g_strdup_printf("%" G_GINT64_FORMAT, title) : g_strdup("NULL");
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files,"
			" file_ids, stamp, files_read, state, code, reason, distance, worst, decided_by, answer_title_id,"
			" search_album, asked_at, looked_at) SELECT u.root_id, '%s', '%s', '%s', u.files, u.file_ids, u.stamp,"
			" true, '%s', %s, 'A made-up reason.', 0.1, 0.2, %s, %s, %s, %s, now() FROM music_disk_unit u"
			" WHERE u.id = %" G_GINT64_FORMAT, rows[i].kind, rows[i].path, rows[i].path, rows[i].state, code, by,
			answer, search, rows[i].decided_by != NULL || rows[i].answer ? "now()" : "NULL", unit);

		axis_test_db_exec(fx->t->db, sql);
	}
	/* A folder the index lost, kept for a person's answer: left. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET gone_at = now() WHERE path = 'X/release-other-gone'");

	g_assert_true(g_file_get_contents("data/migrations/20261227060000_music_recognize_editions_again.sql", &migration,
		NULL, &error));
	g_assert_no_error(error);
	start = strstr(migration, "\nUPDATE music_disk_unit ");
	g_assert_nonnull(start);
	end = strstr(start, ";\n");
	g_assert_nonnull(end);
	update = g_strndup(start + 1, (gsize)(end - start));
	axis_test_db_exec(fx->t->db, update);

	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *got = q(fx, "SELECT state || ' ' || coalesce(code, '-') || ' ' || coalesce(reason, '-') ||"
			" ' ' || coalesce(distance::text, '-') || ' ' || coalesce(decided_by, '-') || ' ' ||"
			" (answer_title_id IS NOT NULL) || ' ' || coalesce(search_album, '-') || ' ' || files_read"
			" FROM music_disk_unit WHERE path = '%s'", rows[i].path);
		g_autofree gchar *want = rows[i].again ? g_strdup("pending - - - - false - true") :
			g_strdup_printf("%s %s A made-up reason. 0.1 %s %s %s true", rows[i].state, rows[i].code != NULL ?
			rows[i].code : "-", rows[i].decided_by != NULL ? rows[i].decided_by : "-", rows[i].answer ? "true" :
			"false", rows[i].search_album != NULL ? rows[i].search_album : "-");

		g_test_message("%s: %s", rows[i].path, got);
		g_assert_cmpstr(got, ==, want);
	}
	assert_unit(fx, FERROW_DIR, "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE id = %" G_GINT64_FORMAT " AND title_id IS NULL"
		" AND asked_at IS NULL AND candidates = '{}' AND attempts = 0 AND problem IS NULL AND retry_after IS NULL"
		" AND distance IS NULL AND worst IS NULL AND files_read", unit), ==, 1);

	/* The next pass: the real folder sure for the CD, complete, with what
	 * its files said.  (The made-up rows are set aside: they share its
	 * files.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'not_recognized', code = 'no_match',"
		" reason = 'A made-up reason.' WHERE path LIKE 'X/%%' AND state = 'pending'");
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE came = 'identify'"), ==, 12);
	g_assert_cmpint(album_state(fx, FERROW_DIR), ==, AXIS_ALBUM_IN_LIBRARY);
}


/* ── The second tries (rule 6) ──────────────────────────────────── */

#define WREN_RELEASE "c4000000-0000-4000-8000-000000000001"
#define WREN_GROUP   "b4000000-0000-4000-8000-000000000001"

/* Three songs, and the lengths of three others of the same album's name. */
static const Song wren_songs[3] = { { "Turbine Song", 181000 }, { "Low Valve", 184000 }, { "Grey Piston", 187000 } };
static const Song wren_others[3] = { { "Quite Another", 241000 }, { "Not This One", 254000 }, { "Nor This", 267000 } };

/* The one album of a test, "@title" by @artist, a release of @songs with
 * the status @status, as the stand-in's answer to the search that is
 * @query and to no other: every other search finds nothing. */
static void
answer_second(
	Fixture     *fx,
	const gchar *query,
	const gchar *title,
	const gchar *artist,
	const gchar *status,
	const Song  *songs
){
	g_autofree gchar *param = query != NULL ? g_uri_escape_string(query, NULL, FALSE) : NULL;
	g_autofree gchar *exact = param != NULL ? g_strdup_printf("query=%s&", param) : NULL;
	g_autofree gchar *credit = NULL;
	g_autofree gchar *group = NULL;
	g_autofree gchar *found = NULL;
	g_autofree gchar *browse = NULL;
	g_autofree gchar *look = NULL;
	g_autoptr(GString) release = g_string_new(NULL);
	guint i;

	if (query != NULL) {
		credit = g_strdup_printf("[{\"name\": \"%s\", \"joinphrase\": \"\", \"artist\": {\"id\": \""
			"a4000000-0000-4000-8000-000000000001\", \"name\": \"%s\", \"sort-name\": \"%s\", \"disambiguation\": \"\"}}]",
			artist, artist, artist);
		group = g_strdup_printf("{\"id\": \"" WREN_GROUP "\", \"title\": \"%s\", \"primary-type\": \"Album\","
			" \"secondary-types\": [], \"first-release-date\": \"1986-01-01\", \"disambiguation\": \"\", \"score\": 100,"
			" \"count\": 1, \"artist-credit\": %s}", title, credit);
		found = g_strdup_printf("{\"created\": \"2026-12-24T00:00:00.000Z\", \"count\": 1, \"offset\": 0,"
			" \"release-groups\": [%s]}", group);
		g_string_append_printf(release, "{\"id\": \"" WREN_RELEASE "\", \"title\": \"%s\", \"status\": \"%s\","
			" \"date\": \"1986-01-01\", \"country\": \"XE\", \"disambiguation\": \"\", \"artist-credit\": %s, \"media\":"
			" [{\"position\": 1, \"format\": \"CD\", \"title\": \"\", \"track-count\": 3, \"track-offset\": 0, \"tracks\": [",
			title, status, credit);
		for (i = 0; i < 3; i++)
			g_string_append_printf(release, "%s{\"id\": \"d4000000-0000-4000-8000-%012u\", \"position\": %u, \"number\":"
				" \"%u\", \"title\": \"%s\", \"length\": %" G_GINT64_FORMAT ", \"artist-credit\": %s, \"recording\": {\"id\":"
				" \"e4000000-0000-4000-8000-%012u\", \"title\": \"%s\", \"length\": %" G_GINT64_FORMAT
				", \"artist-credit\": %s}}", i > 0 ? ", " : "", i + 1, i + 1, i + 1, songs[i].title, songs[i].ms, credit,
				i + 1, songs[i].title, songs[i].ms, credit);
		g_string_append(release, "]}]");
		browse = g_strdup_printf("{\"release-count\": 1, \"release-offset\": 0, \"releases\": [%s}]}", release->str);
		look = g_strdup_printf("%s, \"release-group\": %s}", release->str, group);
		axis_test_musicbrainz_answer(fx->mb, "/ws/2/release-group", exact, 200, found);
		axis_test_musicbrainz_answer(fx->mb, "/ws/2/release", "release-group=" WREN_GROUP, 200, browse);
		axis_test_musicbrainz_answer(fx->mb, "/ws/2/release/" WREN_RELEASE, NULL, 200, look);
	}
	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release-group", "query=", 200, "{\"created\":"
		" \"2026-12-24T00:00:00.000Z\", \"count\": 0, \"offset\": 0, \"release-groups\": []}");
}

/* The three songs' files in @rel, tagged @artist and @album (both %NULL: no
 * tags) and with @release (nullable). */
static void
make_wren(
	Fixture     *fx,
	const gchar *rel,
	const gchar *artist,
	const gchar *album,
	const gchar *release
){
	const gchar *options[7] = { NULL };
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	guint k = 0;
	guint i;

	if (artist == NULL) {
		options[k++] = "-n";
	} else {
		options[k++] = "-a";
		options[k++] = artist;
		options[k++] = "-A";
		options[k++] = album;
	}
	if (release != NULL) {
		options[k++] = "-R";
		options[k++] = release;
	}
	for (i = 0; i < 3; i++)
		g_ptr_array_add(specs, spec_of(i + 1, wren_songs[i].ms, wren_songs[i].title));
	make_specs(fx, rel, options, specs);
}

/* One folder of a real collection that the first search found nothing for,
 * by the way its words are written, with made-up names. */
typedef struct
{
	const gchar *path;
	const gchar *artist;	/* its tags; %NULL for none */
	const gchar *album;
	const gchar *query;	/* the one search that finds the album; %NULL: none does */
	const gchar *title;	/* what it finds */
	const gchar *by;
	gboolean     others;	/* the album found has other tracks */
	const gchar *want;
	const gchar *reason;	/* the end of the folder's reason */
	guint        requests;	/* the searches, and the look-up of the releases found */
} Second;

#define WREN "Iron Wren"

static const Second second_edition = {
	WREN "/Harbour Lights Limited", WREN, "Harbour Lights (Northland Limited Edition)",
	"releasegroup:\"Harbour Lights\" AND artist:\"Iron Wren\"", "Harbour Lights", WREN, FALSE, "sure -",
	" MusicBrainz has no album named Harbour Lights (Northland Limited Edition) by Iron Wren, so Axis searched for "
	"Harbour Lights by Iron Wren and found this one.", 4
};
static const Second second_artist = {
	"The Quiet Lanterns/The Quiet Lanterns -2003- Twin Rooms", "Lantern Joe", "Twin Rooms",
	"releasegroup:\"Twin Rooms\" AND artist:\"The Quiet Lanterns\"", "Twin Rooms", "The Quiet Lanterns", FALSE, "sure -",
	" MusicBrainz has no album named Twin Rooms by Lantern Joe, so Axis searched for Twin Rooms by The Quiet Lanterns "
	"and found this one.", 3
};
/* (The name read right is found by the first search.) */
static const Second second_noise = {
	WREN "/(1986)(320kbps) Iron Wren - Turbine", NULL, NULL,
	"releasegroup:\"Turbine\" AND artist:\"Iron Wren\"", "Turbine", WREN, FALSE, "sure -", "release (3 tracks).", 2
};
static const Second second_stops = {
	WREN "/1971 - L.A.Harbour", NULL, NULL, "releasegroup:(harbour) AND artist:(iron AND wren)", "L.A. Harbour", WREN,
	FALSE, "sure -", " MusicBrainz has no album named L.A.Harbour by Iron Wren, so Axis searched for the words in any "
	"order and found this one.", 3
};
static const Second second_cut = {
	WREN "/1999 - The Long Voyage with Captain Zimmer", WREN, "The Long Voyage with Captain Z",
	"releasegroup:\"The Long Voyage with Captain Zimmer\" AND artist:\"Iron Wren\"",
	"The Long Voyage with Captain Zimmer", WREN, FALSE, "sure -", " MusicBrainz has no album named The Long Voyage with "
	"Captain Z by Iron Wren, so Axis searched for The Long Voyage with Captain Zimmer by Iron Wren and found this one.", 3
};
/* (No name gives the whole title: a person says yes.) */
static const Second second_cut_only = {
	WREN "/Voyage Tape", WREN, "The Long Voyage with Captain Z",
	"releasegroup:((long AND voyage AND with AND captain) OR (voyage AND tape)) AND artist:(iron AND wren)",
	"The Long Voyage with Captain Zimmer", WREN, FALSE, "asked near", "and found this one.", 4
};
static const Second second_self_titled = {
	WREN "/Debut", WREN, "s/t", "releasegroup:\"Iron Wren\" AND artist:\"Iron Wren\"", WREN, WREN, FALSE, "sure -",
	" MusicBrainz has no album named s/t by Iron Wren, so Axis searched for Iron Wren by Iron Wren and found this one.", 4
};
static const Second second_spelling = {
	"Hall & Smith/Greatest Hits", "Hall & Smith", "Pt. 1: Greatest Hits",
	"releasegroup:(greatest AND hits) AND artist:(hall AND smith)", "Part One: Greatest Hits",
	"Daniel Hall & John Smith", FALSE, "asked near", " MusicBrainz has no album named Pt. 1: Greatest Hits by Hall & "
	"Smith, so Axis searched for the words in any order and found this one.", 4
};
/* Nothing by any of its words: the first search and the most others. */
static const Second second_none = {
	"Elsewhere/Another Thing", "Nobody Known", "Nothing Here (Deluxe Version)", NULL, NULL, NULL, FALSE,
	"not_recognized no_match", "MusicBrainz has no album named Nothing Here (Deluxe Version) by Nobody Known, Another "
	"Thing by Elsewhere or Nothing Here by Nobody Known, and a search for the words in any order found none.", 4
};
static const Second second_none_untagged = {
	"various/Copy of Unknown Album (01-02-2003)", NULL, NULL, NULL, NULL, NULL, FALSE, "not_recognized no_match",
	" by various, and a search for the words in any order found none.", 2
};
/* An album of the artist's that a second try finds, with other tracks. */
static const Second second_other_tracks = {
	WREN "/Harbour Lights CD", WREN, "Harbour Lights CD", "releasegroup:\"Harbour Lights\" AND artist:\"Iron Wren\"",
	"Harbour Lights", WREN, TRUE, "not_recognized far", NULL, 4
};
static const Second second_other_album = {
	WREN "/Harbour Lights", WREN, "Harbour Lights", "releasegroup:(harbour AND lights) AND artist:(iron AND wren)",
	"More Harbour Lights", WREN, TRUE, "not_recognized no_match", "MusicBrainz has no album named Harbour Lights by Iron "
	"Wren, and the files do not match the albums that a search for the words in any order found.", 3
};

/* Spec (music): the scenarios of rule 6.  Each folder ends as its row
 * says, with what found its album said, and MusicBrainz asked no more than
 * the row says. */
static void
test_second_tries(Fixture *fx, gconstpointer data)
{
	const Second *row = data;
	g_autofree gchar *reason = NULL;
	guint before;

	if (!tools(fx))
		return;
	answer_second(fx, row->query, row->title, row->by, "Official", row->others ? wren_others : wren_songs);
	make_wren(fx, row->path, row->artist, row->album, NULL);
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	assert_unit(fx, row->path, row->want);
	reason = reason_of(fx, row->path);
	if (row->reason != NULL)
		g_assert_true(g_str_has_suffix(reason, row->reason));
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, row->requests);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, g_str_has_prefix(row->want, "sure") ? 1 : 0);
	assert_nothing_sought(fx);
}

/* The songs of a test's own album in the stand-in, and lengths that are not
 * theirs. */
static const gchar *const wren_titles[3] = { "Turbine Song", "Low Valve", "Grey Piston" };
static const gint64 wren_lengths[3] = { 181000, 184000, 187000 };
static const gchar *const far_titles[3] = { "Quite Another", "Not This One", "Nor This" };
static const gint64 far_lengths[3] = { 241000, 254000, 267000 };

static void
own_album(
	Fixture     *fx,
	guint        at,
	const gchar *title,
	const gchar *artist,
	const gchar *status,
	gboolean     video,
	gboolean     fits
){
	axis_test_musicbrainz_group(fx->mb, at, title, artist);
	axis_test_musicbrainz_release(fx->mb, at, status, video, fits ? wren_titles : far_titles, fits ? wren_lengths :
		far_lengths, 3);
}

/* The folder @path scanned and recognized: it ends as @want says, after
 * @requests. */
static void
ends(
	Fixture     *fx,
	const gchar *path,
	const gchar *want,
	guint        requests
){
	guint before = axis_test_musicbrainz_requests(fx->mb);
	g_autofree gchar *reason = NULL;

	scan(fx);
	(void)identify(fx);
	reason = reason_of(fx, path);
	assert_unit(fx, path, want);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, requests);
	assert_nothing_sought(fx);
}

/* Spec (music): Another kind of release.  The folder says EP, single or the
 * like, and MusicBrainz has only an album of the same title that has its
 * songs: a person is asked. */
static void
test_second_kind(Fixture *fx, gconstpointer data)
{
	const gchar *title = data;
	g_autofree gchar *path = g_strdup_printf(WREN "/%s", title);
	guint requests = strcmp(title, "Harbour Lights EP (Deluxe Edition)") == 0 ? 4 : 3;

	if (!tools(fx))
		return;
	own_album(fx, 1, "Harbour Lights", WREN, "Official", FALSE, TRUE);
	make_wren(fx, path, WREN, title, NULL);
	ends(fx, path, "asked near", requests);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
}

/* Spec (music): The folders' names are searched for whatever another
 * spelling finds: three albums of the artist's name with other tracks do not
 * keep the album that the folder names from being found. */
static void
test_second_not_starved(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	for (i = 1; i <= 3; i++)
		own_album(fx, i, WREN, WREN, "Official", FALSE, FALSE);
	own_album(fx, 4, "Iron Wren Returns", WREN, "Official", FALSE, TRUE);
	make_wren(fx, WREN "/1994 - Iron Wren Returns", WREN, "Iron Wren CD", NULL);
	ends(fx, WREN "/1994 - Iron Wren Returns", "sure -", 3);
}

/* Nor does one of the other spellings keep the next from being made: three
 * albums without the edition, with other tracks, then the words in any
 * order.  Four searches and four albums. */
static void
test_second_each_its_own(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	for (i = 1; i <= 3; i++)
		own_album(fx, i, "Harbour Lights", WREN, "Official", FALSE, FALSE);
	own_album(fx, 4, "Harbour of Lights", WREN, "Official", FALSE, TRUE);
	make_wren(fx, WREN "/Valves Tape", WREN, "Harbour Lights CD", NULL);
	ends(fx, WREN "/Valves Tape", "asked near", 8);
}

/* A bootleg album never competes with an official one: the official album of
 * the same title and tracks is taken without a question. */
static void
test_second_bootleg_beside(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	own_album(fx, 1, "Turbine", WREN, "Bootleg", FALSE, TRUE);
	own_album(fx, 2, "Turbine", WREN, "Official", FALSE, TRUE);
	make_wren(fx, WREN "/Turbine", WREN, "Turbine", NULL);
	ends(fx, WREN "/Turbine", "sure -", 3);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u JOIN meta_title t ON t.id = u.title_id"
		" WHERE t.provider_id = 'b5000000-0000-4000-8000-000000000002'"), ==, 1);
}

/* Nor does a bootleg with an official release of the same album that has a
 * film too. */
static void
test_second_bootleg_video(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	own_album(fx, 1, "Turbine", WREN, "Bootleg", FALSE, TRUE);
	axis_test_musicbrainz_release(fx->mb, 1, "Official", TRUE, wren_titles, wren_lengths, 3);
	make_wren(fx, WREN "/Turbine", WREN, "Turbine", NULL);
	ends(fx, WREN "/Turbine", "sure -", 2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u JOIN meta_music_release r ON r.id = u.release_id"
		" WHERE r.mbid = 'c5000000-0000-4000-8000-000001000002'"), ==, 1);
}

/* An artist written as an abbreviation with full stops is one word of the
 * search in any order, as MusicBrainz has it. */
static void
test_second_abbreviation(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	own_album(fx, 1, "Lantern Row, the Songs", "Q.U.I.L.", "Official", FALSE, TRUE);
	make_wren(fx, "Q.U.I.L./Lantern Row Songs", "Q.U.I.L.", "Lantern Row Songs", NULL);
	ends(fx, "Q.U.I.L./Lantern Row Songs", "asked near", 3);
}

/* Spec (music): The run ends between two tries: the next search is not
 * sent, and the folder, which was the run's first, goes behind the others; a
 * later run makes them all. */
static void
test_second_run_end(Fixture *fx, gconstpointer data)
{
	AxisMusicIdentifyReport report;
	guint before;

	(void)data;
	if (!tools(fx))
		return;
	answer_second(fx, NULL, NULL, NULL, NULL, NULL);
	make_wren(fx, second_none.path, second_none.artist, second_none.album, NULL);
	scan(fx);
	axis_test_musicbrainz_busy(fx->mb, 0, 1, 3600);
	report = identify(fx);
	g_assert_true(report.slowed);
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	axis_music_set_identify_run_ms(fx->music, 400);
	axis_test_musicbrainz_slow(fx->mb, 1, 500);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + 1);
	g_assert_false(report.away);
	assert_unit(fx, second_none.path, "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE attempts = 1 AND retry_after > now()"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET retry_after = now()");
	axis_music_set_identify_run_ms(fx->music, 0);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	assert_unit(fx, second_none.path, second_none.want);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + second_none.requests);
}

/* An album whose one release is a bootleg: compared by it, where it was
 * said to have no tracks.  Found by its words; and by the release id of its
 * tags, which one file more does not fit. */
static void
test_second_bootleg(Fixture *fx, gconstpointer data)
{
	const gboolean id = data != NULL;

	if (!tools(fx))
		return;
	answer_second(fx, "releasegroup:\"Turbine\" AND artist:\"Iron Wren\"", "Turbine", WREN, "Bootleg", wren_songs);
	make_wren(fx, WREN "/Turbine", WREN, "Turbine", id ? WREN_RELEASE : NULL);
	if (id) {
		static const gchar *const options[] = { "-a", WREN, "-A", "Turbine", "-R", WREN_RELEASE, NULL };

		make_track(fx, WREN "/Turbine", options, "4:300:An Encore");
	}
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, WREN "/Turbine", id ? "asked extra" : "sure -");
}

/* The migration 20261228041318_music_recognize_second_tries: the folders
 * no search found an album for, and those said to have albums without
 * tracks, are pending again (with @data, the migration of that name, which
 * takes the first alone); a person's, one the index lost and every other
 * are left.  A folder's name read by an older Axis is read again, and its
 * album found. */
static void
test_second_migration(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *path;
		const gchar *kind;
		const gchar *state;
		const gchar *code;
		const gchar *more;	/* columns set besides */
		gboolean     again;
	} rows[] = {
		{ "X/no-match", "album", "not_recognized", "no_match", NULL, TRUE },
		{ "X/no-tracks", "album", "not_recognized", "far", NULL, TRUE },
		{ "X/far", "album", "not_recognized", "far", "distance = 0.5", FALSE },
		{ "X/decided", "album", "not_recognized", "no_match", "decided_by = 'admin'", FALSE },
		{ "X/answered", "album", "not_recognized", "no_match", "answer_title_id = (SELECT min(id) FROM meta_title)",
			FALSE },
		{ "X/searched", "album", "not_recognized", "no_match", "search_album = 'Turbine'", FALSE },
		{ "X/gone", "album", "not_recognized", "no_match", "gone_at = now()", FALSE },
		{ "X/songs", "songs", "not_recognized", "no_match", NULL, FALSE },
		{ "X/none-of-these", "album", "not_recognized", "none_of_these", NULL, FALSE },
		{ "X/asked", "album", "asked", "near", NULL, FALSE },
	};
	const gchar *file = data != NULL ? data : "data/migrations/20261228041318_music_recognize_second_tries.sql";
	g_autofree gchar *migration = NULL;
	g_autofree gchar *update = NULL;
	g_autofree gchar *names = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *start;
	const gchar *end;
	guint i;

	if (!tools(fx))
		return;
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_title (kind, title, provider, provider_id) VALUES ('album',"
		" 'Made-up Answer', 'fixture', 'made-up-answer')");
	answer_second(fx, NULL, NULL, NULL, NULL, NULL);
	make_wren(fx, second_noise.path, NULL, NULL, NULL);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, second_noise.path, "not_recognized no_match");
	/* (Its name as an older Axis read it.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET name_album = '(320kbps) Iron Wren - Turbine'");
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *insert = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, files,"
			" file_ids, stamp, files_read, state, code, reason, looked_at) SELECT u.root_id, '%s', '%s', '%s', u.files,"
			" u.file_ids, u.stamp, true, '%s', '%s', 'A made-up reason.', now() FROM music_disk_unit u"
			" WHERE u.name_artist = 'Iron Wren'", rows[i].kind, rows[i].path, rows[i].path, rows[i].state, rows[i].code);

		axis_test_db_exec(fx->t->db, insert);
		if (rows[i].more != NULL) {
			g_autofree gchar *more = g_strdup_printf("UPDATE music_disk_unit SET %s WHERE path = '%s'", rows[i].more,
				rows[i].path);

			axis_test_db_exec(fx->t->db, more);
		}
	}
	g_assert_true(g_file_get_contents(file, &migration, NULL, &error));
	g_assert_no_error(error);
	start = strstr(migration, "\nUPDATE music_disk_unit ");
	g_assert_nonnull(start);
	end = strstr(start, ";\n");
	g_assert_nonnull(end);
	update = g_strndup(start + 1, (gsize)(end - start));
	axis_test_db_exec(fx->t->db, update);
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *got = q(fx, "SELECT state || ' ' || coalesce(code, '-') || ' ' || coalesce(reason, '-') || ' '"
			" || files_read FROM music_disk_unit WHERE path = '%s'", rows[i].path);
		const gboolean again = rows[i].again && (data == NULL || strcmp(rows[i].code, "no_match") == 0);
		g_autofree gchar *want = again ? g_strdup("pending - - true") :
			g_strdup_printf("%s %s A made-up reason. true", rows[i].state, rows[i].code);

		g_test_message("%s: %s", rows[i].path, got);
		g_assert_cmpstr(got, ==, want);
	}
	assert_unit(fx, second_noise.path, "pending -");
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'not_recognized', code = 'no_match',"
		" reason = 'A made-up reason.' WHERE path LIKE 'X/%' AND state = 'pending'");
	axis_test_musicbrainz_answers_clear(fx->mb);
	answer_second(fx, second_noise.query, second_noise.title, second_noise.by, "Official", wren_songs);
	(void)identify(fx);
	assert_unit(fx, second_noise.path, "sure -");
	names = q(fx, "SELECT name_artist || '|' || name_album || '|' || name_year FROM music_disk_unit WHERE state = 'sure'");
	g_assert_cmpstr(names, ==, "Iron Wren|Turbine|1986");
}


/* ── The last try: among the artist's albums (rule 6) ───────────── */

/* A folder that no search of rule 6 finds an album for, with @beside albums
 * of @by recognized in the same artist's folder, and @strangers of others. */
typedef struct
{
	const gchar *path;
	const gchar *artist;	/* its tags; %NULL for none */
	const gchar *album;
	const gchar *by;	/* the artist, as MusicBrainz writes it */
	const gchar *titles[4];	/* its albums there, besides those recognized */
	guint        fits;	/* how many of the first of them the files are */
	guint        beside;
	guint        strangers;
	gboolean     listed;	/* Axis has the artist's whole list */
	const gchar *how;	/* what is off with the files, or beside them (make_among(), prepare_among()) */
	const gchar *want;
	const gchar *reason;	/* the end of the reason */
	const gchar *open;	/* what else the question says */
	guint        requests;
} Among;

#define UNDER ", under a similar title: "

/* The title is one word off, by a letter or by a word, or has a subtitle
 * more; with the artist's list stored, and without, by one search more: a
 * person is asked, always. */
static const Among among_title[] = {
	{ "Iron Wren/All Harbour Lights", "Iron Wren", "All Harbour Lights", "Iron Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, NULL, "asked near", " MusicBrainz has no album named All Harbour Lights by Iron Wren, so Axis looked among the "
	  "albums of Iron Wren and found this one" UNDER "All Harbour Light", "the files match its tracks by title and length. "
	  "MusicBrainz has", 3 },
	{ "Tin Wren/All Harbour Lights", "Tin Wren", "All Harbour Lights", "Tin Wren", { "All Harbour Light" }, 1, 2, 0,
	  FALSE, NULL, "asked near", "and found this one" UNDER "All Harbour Light", NULL, 4 },
	{ "Grey Wren/Grey Harbour Water", "Grey Wren", "Grey Harbour Water", "Grey Wren", { "Grey Water" }, 1, 2, 0, TRUE,
	  NULL, "asked near", UNDER "Grey Water", NULL, 3 },
	{ "Salt Wren/Tide Life - The Long Shore", "Salt Wren", "Tide Life: The Long Shore", "Salt Wren", { "Tide Life" }, 1,
	  2, 0, TRUE, NULL, "asked near", UNDER "Tide Life", NULL, 3 },
	{ "Low Wren/Riverton II", "Low Wren", "Riverton II", "Low Wren", { "Riverton" }, 1, 2, 0, TRUE, NULL,
	  "asked near", UNDER "Riverton", NULL, 3 },
	{ "Far Wren/Harbour Lights Remixes", "Far Wren", "Harbour Lights Remixes", "Far Wren", { "Harbour Lights" }, 1, 2,
	  0, TRUE, NULL, "asked near", UNDER "Harbour Lights", NULL, 3 },
	/* (The list is older than ARTIST_LIST_DAYS, and lacks the album.) */
	{ "Old Wren/All Harbour Lights", "Old Wren", "All Harbour Lights", "Old Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "old-list", "asked near", UNDER "All Harbour Light", NULL, 4 },
	{ NULL }
};
/* The artist is written differently, known by one album beside it; the title
 * is then the album's own, and a person is asked all the same.  In the tags,
 * the artist is one of a joint credit, or written as an album credits it. */
static const Among among_artist[] = {
	{ "7 Wrens/Tide Tables", "7 Wrens", "Tide Tables", "7Wrens", { "Tide Tables" }, 1, 1, 0, TRUE, NULL, "asked near",
	  " MusicBrainz has no album named Tide Tables by 7 Wrens, so Axis looked among the albums of 7Wrens and found this "
	  "one", NULL, 3 },
	{ "8 Wrens/L.A.Harbour", "8 Wrens", "L.A.Harbour", "8Wrens", { "L.A. Harbour" }, 1, 2, 0, TRUE, NULL, "asked near",
	  "so Axis looked among the albums of 8Wrens and found this one", NULL, 3 },
	{ "Iron Wren/All Harbour Lights", "Iron Wren feat. Grey Heron", "All Harbour Lights", "Iron Wren",
	  { "All Harbour Light" }, 1, 2, 0, TRUE, NULL, "asked near", UNDER "All Harbour Light", NULL, 4 },
	{ "Tin Wrens/All Harbour Lights", "Tin Wrens", "All Harbour Lights", "Tin Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "credited", "asked near", UNDER "All Harbour Light", NULL, 3 },
	{ NULL }
};
/* What the files leave open is said in the question. */
static const Among among_open[] = {
	{ "Iron Wren/All Harbour Lights", "Iron Wren", "All Harbour Lights", "Iron Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "missing", "asked near", NULL, " The folder has no file for 1 of the 4 tracks of All Harbour Light. ", 3 },
	{ "Tin Wren/All Harbour Lights", NULL, NULL, "Tin Wren", { "All Harbour Light" }, 1, 2, 0, TRUE, NULL,
	  "asked near", NULL, "by title and length. ", 3 },
	{ "Grey Wren/All Harbour Lights", "Grey Wren", "All Harbour Lights", "Grey Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "slip", "asked near", NULL, " The title of 1 of the files differs slightly from that on All Harbour Light. ",
	  3 },
	{ "Salt Wren/Harbour Lights Reimagined", "Salt Wren", "Harbour Lights Reimagined", "Salt Wren", { "Harbour Lights" },
	  1, 2, 0, TRUE, "longer", "asked near", UNDER "Harbour Lights", "the files match its tracks by title. 3 of the files "
	  "are more than 3 seconds longer or shorter than on Harbour Lights. ", 3 },
	{ "Low Wren/All Harbour Lights", "Low Wren", "All Harbour Lights", "Low Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "no-lengths", "asked near", NULL, "the files match its tracks by title. For 3 of the files Axis has no length "
	  "of the track on All Harbour Light to compare with. ", 3 },
	{ "Far Wren/All Harbour Lights", "Far Wren", "All Harbour Lights", "Far Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "of-twelve", "asked near", NULL, " The files' tags say that their album has 12 tracks, and this release of All "
	  "Harbour Light has 3. ", 3 },
	{ "Old Wren/All Harbour Lights", "Old Wren", "All Harbour Lights", "Old Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "unopened", "asked near", NULL, " Axis could not open 1 of the files (", 3 },
	{ "Shy Wren/All Harbour Lights", "Shy Wren", "All Harbour Lights", "Shy Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "unread", "asked near", NULL, " Axis has not read 1 of the folder's files. ", 3 },
	{ "Red Wren/All Harbour Lights", "Red Wren", "All Harbour Lights", "Red Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "bootleg", "asked near", NULL, " MusicBrainz lists no official release of All Harbour Light with sound alone. ",
	  3 },
	{ "Dun Wren/All Harbour Lights", "Dun Wren", "All Harbour Lights", "Dun Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "off", "asked near", UNDER "All Harbour Light", "This may be All Harbour Light (1986) by Dun Wren, but "
	  "track 2, Low Valve, is 20 seconds shorter than on ", 3 },
	{ NULL }
};
/* Two that the files fit, or nearly fit, are both asked about, whatever the
 * files' numbers would settle; and one of them that has only a bootleg, or
 * that the files only nearly fit, is not left out for the other. */
static const Among among_several[] = {
	{ "Iron Wren/All Harbour Lights", "Iron Wren", "All Harbour Lights", "Iron Wren",
	  { "All Harbour Light", "All Harbour Lamp" }, 2, 2, 0, TRUE, "order", "asked two_groups", NULL,
	  "MusicBrainz has no album named All Harbour Lights by Iron Wren, so Axis looked among the albums of Iron Wren. The "
	  "files match 2 with a similar title. Choose the one it is.", 4 },
	{ "7 Wrens/Harbour Lights", "7 Wrens", "Harbour Lights", "7Wrens", { "Harbour Lights", "Harbour Lights Again" }, 2,
	  2, 0, TRUE, "first-bootleg", "asked two_groups", "MusicBrainz lists no official release of Harbour Lights with sound "
	  "alone", "The files match 2 with a similar title.", 4 },
	{ "8 Wrens/Harbour Lights", "8 Wrens", "Harbour Lights", "8Wrens", { "Harbour Lights", "Harbour Lights Again" }, 2,
	  2, 0, TRUE, "first-off", "asked two_groups", NULL, "The files match or nearly match 2 with a similar title.", 4 },
	{ "Tin Wren/All Harbour Lights", "Tin Wren", "All Harbour Lights", "Tin Wren",
	  { "All Harbour Light", "All Harbour Lamp", "All Harbour Line", "All Harbour Lane" }, 1, 2, 0, TRUE, NULL,
	  "asked near", UNDER "All Harbour Light", NULL, 5 },
	{ NULL }
};
#define NONE_FOUND "and a search for the words in any order found none"
/* The artist is not known, and the try is not made: nothing recognized beside
 * it; a folder of many artists; a folder that is no artist's, though its two
 * recognized albums are by one, and the tags name that one or another; tags
 * that name another artist, all or one of them; two artists credited as
 * often. */
static const Among among_unknown[] = {
	{ "Iron Wren/All Harbour Lights", "Iron Wren", "All Harbour Lights", "Iron Wren", { "All Harbour Light" }, 1, 0, 0,
	  TRUE, NULL, "not_recognized no_match", NONE_FOUND, NULL, 2 },
	{ "Tin Wren/All Harbour Lights", "Tin Wren", "All Harbour Lights", "Tin Wren", { "All Harbour Light" }, 1, 2, 3,
	  TRUE, NULL, "not_recognized no_match", NONE_FOUND, NULL, 2 },
	{ "Jazz/Harbour Songs", "Grey Heron", "Harbour Songs", "Grey Wren", { "Harbour Song" }, 1, 2, 0, TRUE, NULL,
	  "not_recognized no_match", NONE_FOUND, NULL, 3 },
	{ "Soundtracks/All Harbour Lights", "Salt Wren", "All Harbour Lights", "Salt Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, NULL, "not_recognized no_match", NONE_FOUND, NULL, 3 },
	{ "Low Wren/All Harbour Lights", "Grey Heron", "All Harbour Lights", "Low Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, NULL, "not_recognized no_match", NONE_FOUND, NULL, 3 },
	{ "Far Wren/All Harbour Lights", "Far Wren", "All Harbour Lights", "Far Wren", { "All Harbour Light" }, 1, 2, 0,
	  TRUE, "one-other", "not_recognized no_match", NONE_FOUND, NULL, 2 },
	{ "Old Wren & Shy Wren/All Harbour Lights", "Old Wren & Shy Wren", "All Harbour Lights", "Old Wren",
	  { "All Harbour Light" }, 1, 2, 0, TRUE, "tied", "not_recognized no_match", NONE_FOUND, NULL, 2 },
	{ NULL }
};
/* Folders beside it that say nothing of the artist: compilations of Various
 * Artists, and folders that are gone.  The one album left is enough. */
static const Among among_witness[] = {
	{ "Iron Wren/All Harbour Lights", "Iron Wren", "All Harbour Lights", "Iron Wren", { "All Harbour Light" }, 1, 1, 2,
	  TRUE, "various", "asked near", UNDER "All Harbour Light", NULL, 3 },
	{ "Tin Wren/All Harbour Lights", "Tin Wren", "All Harbour Lights", "Tin Wren", { "All Harbour Light" }, 1, 1, 2,
	  TRUE, "gone", "asked near", UNDER "All Harbour Light", NULL, 3 },
	{ NULL }
};
/* Nothing to find: no request more with the artist's list stored, one
 * without, and three for three albums of a similar title. */
static const Among among_hopeless[] = {
	{ "Iron Wren/Nothing Here", "Iron Wren", "Nothing Here", "Iron Wren", { "All Harbour Light" }, 1, 2, 0, TRUE, NULL,
	  "not_recognized no_match", "MusicBrainz has no album named Nothing Here by Iron Wren, " NONE_FOUND ", and Axis found "
	  "no album of Iron Wren with a similar title", NULL, 2 },
	{ "Tin Wren/Nothing Here", "Tin Wren", "Nothing Here", "Tin Wren", { "All Harbour Light" }, 1, 2, 0, FALSE, NULL,
	  "not_recognized no_match", ", and Axis found no album of Tin Wren with a similar title", NULL, 3 },
	{ "Salt Wren/All Harbour Lights", "Salt Wren", "All Harbour Lights", "Salt Wren", { "All Harbour Light" }, 0, 2, 0,
	  TRUE, NULL, "not_recognized no_match", ", and the files do not match the album of Salt Wren with the most similar "
	  "title", NULL, 3 },
	{ "Grey Wren/All Harbour Lights", "Grey Wren", "All Harbour Lights", "Grey Wren",
	  { "All Harbour Light", "All Harbour Lamp", "All Harbour Line", "All Harbour Lane" }, 0, 2, 0, TRUE, NULL,
	  "not_recognized no_match", ", and the files do not match the 3 albums of Grey Wren with the most similar titles",
	  NULL, 5 },
	{ NULL }
};

/* The files of @row: the three songs, tagged as it says; "slip" with a letter
 * of a title wrong, "longer" each 8 seconds longer than the album has it,
 * "of-twelve" as three of 12, "one-other" with one by another artist, and
 * "unopened" and "unread" with a fourth. */
static void
make_among(
	Fixture     *fx,
	const Among *row
){
	const gboolean fourth = g_strcmp0(row->how, "unopened") == 0 || g_strcmp0(row->how, "unread") == 0;
	guint i;

	for (i = 0; i < (fourth ? 4 : 3); i++) {
		const gboolean twelve = g_strcmp0(row->how, "of-twelve") == 0;
		const gchar *options[] = { "-a", i == 1 && g_strcmp0(row->how, "one-other") == 0 ? "Grey Heron" : row->artist, "-A",
			row->album, twelve ? "-T" : NULL, "12", NULL };
		static const gchar *const none[] = { "-n", NULL };
		const gint64 length = i == 3 ? 300000 : wren_lengths[i] + (g_strcmp0(row->how, "longer") == 0 ? 8000 : 0);
		g_autofree gchar *spec = spec_of(i + 1, length, i == 3 ? "An Encore" : i == 1 && g_strcmp0(row->how, "slip") == 0 ?
			"Low Valvs" : wren_titles[i]);

		make_track(fx, row->path, row->artist == NULL ? none : options, spec);
	}
}

/* The album "@title" by @artist, which the stand-in has, recognized in the
 * folder @path: its row, as recognition leaves it. */
static void
recognized(
	Fixture     *fx,
	const gchar *path,
	const gchar *title,
	const gchar *artist
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) found = NULL;
	g_autofree gchar *up = g_path_get_dirname(path);
	g_autofree gchar *insert = NULL;

	g_assert_true(axis_meta_music_find_albums(fx->meta, artist, title, TRUE, NULL, &found, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(found->len, ==, 1);
	insert = g_strdup_printf("INSERT INTO music_disk_unit (root_id, kind, path, shown, name_artist, name_album, files,"
		" stamp, files_read, state, title_id, looked_at) VALUES (%" G_GINT64_FORMAT ", 'album', '%s', '%s', '%s', '%s', 3,"
		" repeat('0', 64), true, 'sure', %" G_GINT64_FORMAT ", now())", fx->root_id, path, path, up, title,
		g_array_index(found, gint64, 0));
	axis_test_db_exec(fx->t->db, insert);
}

/* @row's folder scanned, and grouped but not looked at; what is recognized
 * beside it; and the artist's list, when the row says so.  @at is the last
 * album the stand-in has. */
static void
prepare_among(
	Fixture     *fx,
	const Among *row,
	guint       *at
){
	static const gchar *const whole_titles[4] = { "Turbine Song", "Low Valve", "Grey Piston", "Last Rivet" };
	static const gint64 whole_lengths[4] = { 181000, 184000, 187000, 190000 };
	static const gchar *const more_titles[4] = { "Low Valve", "Turbine Song", "Grey Piston", "Last Rivet" };
	static const gint64 more_lengths[4] = { 184000, 181000, 187000, 190000 };
	g_autofree gchar *up = g_path_get_dirname(row->path);
	static const gint64 off_lengths[3] = { 181000, 204000, 187000 };
	static const gint64 no_lengths[3] = { 0, 0, 0 };
	const gboolean unopened = g_strcmp0(row->how, "unopened") == 0;
	const gboolean unread = g_strcmp0(row->how, "unread") == 0;
	const gboolean bootleg = g_strcmp0(row->how, "bootleg") == 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(row->titles) && row->titles[i] != NULL; i++) {
		axis_test_musicbrainz_group(fx->mb, ++*at, row->titles[i], row->by);
		if (g_strcmp0(row->how, "missing") == 0) {
			axis_test_musicbrainz_release(fx->mb, *at, "Official", FALSE, whole_titles, whole_lengths, 4);
			continue;
		}
		if (i == 1 && g_strcmp0(row->how, "order") == 0) {
			axis_test_musicbrainz_release(fx->mb, *at, "Official", FALSE, more_titles, more_lengths, 4);
			continue;
		}
		axis_test_musicbrainz_release(fx->mb, *at, bootleg || (i == 0 && g_strcmp0(row->how, "first-bootleg") == 0) ?
			"Bootleg" : "Official", FALSE, i >= row->fits ? far_titles : wren_titles, i >= row->fits ? far_lengths :
			g_strcmp0(row->how, "no-lengths") == 0 ? no_lengths : g_strcmp0(row->how, "off") == 0 ||
			(i == 0 && g_strcmp0(row->how, "first-off") == 0) ? off_lengths : wren_lengths, 3);
	}
	make_among(fx, row);
	scan(fx);
	/* (Without the probe a run only groups.) */
	axis_music_set_probe(fx->music, unopened || unread ? fx->probe : NULL);
	(void)identify(fx);
	axis_music_set_probe(fx->music, fx->probe);
	for (i = 0; i < row->beside + row->strangers; i++) {
		g_autofree gchar *title = g_strdup_printf("Kept Album %c", 'P' + (gchar)i);
		g_autofree gchar *path = g_strdup_printf("%s/%s", up, title);
		g_autofree gchar *artist = i < row->beside ? g_strdup(row->by) : g_strdup_printf("Stranger %u", *at);

		axis_test_musicbrainz_group(fx->mb, ++*at, title, artist);
		recognized(fx, path, title, artist);
	}
	if (row->listed && row->beside > 0) {
		g_autoptr(GError) error = NULL;
		g_autoptr(GArray) ids = NULL;
		gint64 artist = n(fx, "SELECT id FROM meta_music_artist WHERE name = '%s'", row->by);

		g_assert_true(axis_meta_music_fetch_artist_albums(fx->meta, artist, TRUE, NULL, &ids, NULL, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(ids->len, >=, row->beside + 1);
	}
	/* The albums beside it: of Various Artists, gone, credited to two artists
	 * in turn, or to the one by another name. */
	if (g_strcmp0(row->how, "various") == 0)
		axis_test_db_exec(fx->t->db, "WITH va AS (INSERT INTO meta_music_artist (mbid, name) VALUES ('"
			AXIS_META_MUSIC_VARIOUS_ARTISTS "', 'Various Artists') RETURNING id) UPDATE meta_music_credit SET artist_id ="
			" (SELECT id FROM va) WHERE artist_id IN (SELECT id FROM meta_music_artist WHERE name LIKE 'Stranger %')");
	if (g_strcmp0(row->how, "gone") == 0)
		axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET gone_at = now() WHERE title_id IN (SELECT c.title_id"
			" FROM meta_music_credit c JOIN meta_music_artist a ON a.id = c.artist_id WHERE a.name LIKE 'Stranger %')");
	if (g_strcmp0(row->how, "credited") == 0)
		axis_test_db_exec(fx->t->db, "UPDATE meta_music_credit SET credited = 'Tin Wrens' WHERE title_id IN (SELECT id"
			" FROM meta_title WHERE title = 'Kept Album P') AND artist_id = (SELECT id FROM meta_music_artist WHERE"
			" name = 'Tin Wren')");
	if (g_strcmp0(row->how, "tied") == 0) {
		axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_artist (mbid, name) VALUES"
			" ('a6000000-0000-4000-8000-000000000001', 'Shy Wren')");
		axis_test_db_exec(fx->t->db, "UPDATE meta_music_credit SET position = 1 WHERE title_id = (SELECT u.title_id FROM"
			" music_disk_unit u WHERE u.path = 'Old Wren & Shy Wren/Kept Album Q')");
		axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_credit (title_id, position, artist_id) SELECT u.title_id,"
			" CASE WHEN u.path LIKE '%Q' THEN 0 ELSE 1 END, a.id FROM music_disk_unit u, meta_music_artist a WHERE u.path"
			" LIKE 'Old Wren & Shy Wren/Kept%' AND a.name = 'Shy Wren'");
	}
	/* (Its list read before the album was in it.) */
	if (g_strcmp0(row->how, "old-list") == 0) {
		axis_test_db_exec(fx->t->db, "DELETE FROM meta_title t USING meta_music_credit c, meta_music_artist a WHERE"
			" c.title_id = t.id AND a.id = c.artist_id AND a.name = 'Old Wren' AND t.title = 'All Harbour Light'");
		axis_test_db_exec(fx->t->db, "UPDATE meta_music_artist SET groups_fetched_at = now() - interval '91 days' WHERE"
			" name = 'Old Wren'");
	}
	if (unopened || unread) {
		axis_test_db_exec(fx->t->db, unopened ? "UPDATE music_disk_file SET ok = false, problem = 'a made-up problem'"
			" WHERE title = 'An Encore'" : "DELETE FROM music_disk_file WHERE title = 'An Encore'");
		axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'pending', code = NULL, reason = NULL"
			" WHERE state = 'not_recognized'");
	}
}

/* Spec (music): the scenarios of rule 6's last try. */
static void
test_among(Fixture *fx, gconstpointer data)
{
	const Among *row;
	guint at = 0;

	if (!tools(fx))
		return;
	for (row = data; row->path != NULL; row++) {
		g_autofree gchar *reason = NULL;
		g_autofree gchar *end = NULL;
		guint before;

		prepare_among(fx, row, &at);
		before = axis_test_musicbrainz_requests(fx->mb);
		(void)identify(fx);
		reason = reason_of(fx, row->path);
		assert_unit(fx, row->path, row->want);
		g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, row->requests);
		end = g_strdup_printf("%s.", row->reason != NULL ? row->reason : "");
		if (row->reason != NULL && !g_str_has_suffix(reason, end))
			g_error("%s: \"%s\" does not end with \"%s\"", row->path, reason, end);
		if (row->open != NULL && strstr(reason, row->open) == NULL)
			g_error("%s: \"%s\" does not say \"%s\"", row->path, reason, row->open);
		/* (This try recognizes nothing by itself.) */
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE state = 'sure' AND path NOT LIKE '%%/Kept %%'"),
			==, 0);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album"), ==, 0);
		g_assert_cmpint(n(fx, "SELECT cardinality(candidates) FROM music_disk_unit WHERE path = '%s'", row->path), ==,
			g_str_has_suffix(row->want, "two_groups") ? 2 : g_str_has_prefix(row->want, "asked") ? 1 : 0);
		assert_nothing_sought(fx);
		/* (Looked at again, the albums' releases are known.) */
		if (row->requests == 5 && row->fits == 0) {
			axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET state = 'pending' WHERE path LIKE 'Grey Wren/%'"
				" AND state = 'not_recognized'");
			before = axis_test_musicbrainz_requests(fx->mb);
			(void)identify(fx);
			assert_unit(fx, row->path, row->want);
			g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 2);
		}
	}
}

/* Spec (music): The run ends before the last try: its search is not sent,
 * the folder waits behind the others, and a later run makes them all. */
static void
test_among_run_end(Fixture *fx, gconstpointer data)
{
	static const Among row = { "7 Wrens/Tables", "7 Wrens", "Tables", "7Wrens", { "Tables" }, 1, 2, 0, FALSE, NULL,
		"asked near", NULL, NULL, 4 };
	guint before;
	guint at = 0;

	(void)data;
	if (!tools(fx))
		return;
	prepare_among(fx, &row, &at);
	/* (Its files read by a run that MusicBrainz asks to slow down.) */
	axis_test_musicbrainz_busy(fx->mb, 0, 1, 3600);
	(void)identify(fx);
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	axis_music_set_identify_run_ms(fx->music, 1500);
	axis_test_musicbrainz_slow(fx->mb, 2, 1000);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + 2);
	assert_unit(fx, row.path, "pending -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE attempts = 1 AND retry_after > now()"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET retry_after = now() WHERE state = 'pending'");
	axis_music_set_identify_run_ms(fx->music, 0);
	before = axis_test_musicbrainz_requests(fx->mb);
	(void)identify(fx);
	assert_unit(fx, row.path, row.want);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, before + row.requests);
}

/* An album of test_among_after()'s stand-in: its status, whether it has a
 * film, and how the folder's songs fit it. */
typedef struct
{
	const gchar *title;
	const gchar *status;
	gboolean     video;
	const gchar *fit;	/* "fit", "off" (one track 20 seconds longer) or "far" */
} Other;

/* Spec (music): The last try comes after everything else.  A folder that is
 * sure, or asked about, without it ends the same with it: the same state,
 * code, album, candidates and reason, and no request more, though the artist
 * is known and has another album of a similar title that the files fit.
 * Without: nothing is recognized beside the folder, so the artist is not
 * known.  (The first three rows: an album found by another spelling that has
 * no official release of audio only, which is compared last of the rest.) */
static void
test_among_after(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *folder;
		const gchar *album;
		Other        others[3];
		const gchar *want;
	} rows[] = {
		{ "Harbour Lights CD", "Harbour Lights CD", { { "Harbour Lights", "Bootleg", FALSE, "fit" },
		  { "Harbour Light", "Official", FALSE, "fit" } }, "sure - Harbour Lights" },
		{ "Harbour Lights CD", "Harbour Lights CD", { { "Harbour Lights", "Official", TRUE, "fit" },
		  { "Harbour Lamps", "Official", FALSE, "fit" } }, "sure - Harbour Lights" },
		{ "Harbour Lights CD", "Harbour Lights CD", { { "Harbour Lights", "Bootleg", FALSE, "fit" },
		  { "Harbour Light", "Official", FALSE, "off" } }, "sure - Harbour Lights" },
		{ "Harbour Lights Limited", "Harbour Lights (Northland Limited Edition)", { { "Harbour Lights", "Official",
		  FALSE, "fit" }, { "Harbour Light", "Official", FALSE, "fit" } }, "sure - Harbour Lights" },
		{ "Harbour Lights CD", "Harbour Lights CD", { { "Harbour Lights", "Bootleg", FALSE, "off" },
		  { "Harbour Light", "Official", FALSE, "fit" } }, "asked near Harbour Lights" },
		{ "Harbour Lights EP", "Harbour Lights EP", { { "Harbour Lights", "Official", FALSE, "fit" },
		  { "Harbour Light", "Official", FALSE, "fit" } }, "asked near Harbour Lights" },
		{ "Lights Tape", "Harbour Lights", { { "Harbour of Lights", "Bootleg", FALSE, "fit" },
		  { "Harbour Light", "Official", FALSE, "fit" } }, "asked near Harbour of Lights" },
		{ "Tables", "Tables", { { "Tables Turned", "Official", FALSE, "fit" }, { "Tabled", "Official", FALSE, "fit" } },
		  "asked near Tables Turned" },
	};
	static const gint64 off_lengths[3] = { 181000, 204000, 187000 };
	guint at = 0;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *without = NULL;
		guint sent = 0;
		guint pass;

		for (pass = 0; pass < 2; pass++) {
			g_autofree gchar *artist = g_strdup_printf("Wren %s%c", pass == 0 ? "Un" : "Ka", 'b' + (gchar)i);
			g_autofree gchar *path = g_strdup_printf("%s/%s", artist, rows[i].folder);
			g_autofree gchar *got = NULL;
			g_autofree gchar *ended = NULL;
			g_autofree gchar *want = g_strdup_printf("%s ", rows[i].want);
			guint before;
			guint k;

			for (k = 0; k < 3 && rows[i].others[k].title != NULL; k++) {
				const Other *o = &rows[i].others[k];

				axis_test_musicbrainz_group(fx->mb, ++at, o->title, artist);
				axis_test_musicbrainz_release(fx->mb, at, o->status, o->video, wren_titles, strcmp(o->fit, "off") == 0 ?
					off_lengths : wren_lengths, 3);
			}
			make_wren(fx, path, artist, rows[i].album, NULL);
			scan(fx);
			axis_music_set_probe(fx->music, NULL);
			(void)identify(fx);
			axis_music_set_probe(fx->music, fx->probe);
			for (k = 0; pass == 1 && k < 2; k++) {
				g_autofree gchar *title = g_strdup_printf("Kept Album %c", 'P' + (gchar)k);
				g_autofree gchar *beside = g_strdup_printf("%s/%s", artist, title);

				axis_test_musicbrainz_group(fx->mb, ++at, title, artist);
				recognized(fx, beside, title, artist);
			}
			if (pass == 1) {
				g_autoptr(GError) error = NULL;
				g_autoptr(GArray) ids = NULL;

				g_assert_true(axis_meta_music_fetch_artist_albums(fx->meta, n(fx, "SELECT id FROM meta_music_artist WHERE"
					" name = '%s'", artist), TRUE, NULL, &ids, NULL, &error));
				g_assert_no_error(error);
			}
			before = axis_test_musicbrainz_requests(fx->mb);
			(void)identify(fx);
			got = q(fx, "SELECT u.state || ' ' || coalesce(u.code, '-') || ' ' || coalesce(t.title, '-') || ' ' ||"
				" cardinality(u.candidates) || ' ' || replace(coalesce(u.reason, '-'), '%s', 'the artist')"
				" FROM music_disk_unit u LEFT JOIN meta_title t ON t.id = u.title_id WHERE u.path = '%s'", artist, path);
			ended = g_strdup_printf("%s|%u", got, axis_test_musicbrainz_requests(fx->mb) - before);
			g_test_message("%s: %s", path, ended);
			if (!g_str_has_prefix(got, want))
				g_error("%s ends as \"%s\", not \"%s\"", path, got, want);
			if (pass == 0) {
				without = g_steal_pointer(&ended);
				sent = axis_test_musicbrainz_requests(fx->mb) - before;
			} else {
				g_assert_cmpstr(ended, ==, without);
				g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, sent);
			}
		}
	}
}

/* Spec (music): A recording made anew is no second copy.  The album Harbour
 * Lights is recognized; "Harbour Lights Reimagined" beside it, each song 8
 * seconds longer, is asked about, and nothing of it is on Duplicates or
 * linked until a person says so. */
static void
test_among_no_second_copy(Fixture *fx, gconstpointer data)
{
	static const gchar *const options[] = { "-a", WREN, "-A", "Harbour Lights Reimagined", NULL };
	const gchar *path = WREN "/Harbour Lights Reimagined";
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	own_album(fx, 1, "Harbour Lights", WREN, "Official", FALSE, TRUE);
	make_wren(fx, WREN "/Harbour Lights", WREN, "Harbour Lights", NULL);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, WREN "/Harbour Lights", "sure -");
	for (i = 0; i < 3; i++) {
		g_autofree gchar *spec = spec_of(i + 1, wren_lengths[i] + 8000, wren_titles[i]);

		make_track(fx, path, options, spec);
	}
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, path, "asked near");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE code = 'second_copy'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 3);
	/* (Its files changed: looked at again, and still only asked about.) */
	make_track(fx, path, options, "4:300:An Encore");
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, path, "asked extra");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE code = 'second_copy'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 3);
}

/* A title and an artist of one word each are searched for in any order too:
 * the first search keeps only an album of exactly that title, and an
 * abbreviation's stops are not in the words. */
static void
test_second_one_word(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	own_album(fx, 1, "Turbine Songs", "Lanterns", "Official", FALSE, TRUE);
	make_wren(fx, "Lanterns/Turbine", "Lanterns", "Turbine", NULL);
	ends(fx, "Lanterns/Turbine", "asked near", 3);
	own_album(fx, 2, "L.A. Harbour", "Wren", "Official", FALSE, TRUE);
	make_wren(fx, "Wren/L.A.Harbour", "Wren", "L.A.Harbour", NULL);
	ends(fx, "Wren/L.A.Harbour", "sure -", 3);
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

/* ── How the release was chosen (R9, task 6.11) ─────────────────── */

/* "HOW: N,N" of the folder at @path: how its release was chosen, and the
 * numbers (RELEASE_FMT) of the releases its files name or fit strictly. */
static gchar *
how_of(
	Fixture     *fx,
	const gchar *path
){
	gchar *how = q(fx, "SELECT coalesce(u.release_how, '-') || ': ' || coalesce((SELECT string_agg("
		"(right(r.mbid, 12)::bigint)::text, ',' ORDER BY r.mbid) FROM meta_music_release r"
		" WHERE r.id = ANY (u.release_fits)), '-') FROM music_disk_unit u WHERE u.path = '%s'", path);

	g_test_message("%s: %s", path, how != NULL ? how : "(none)");
	return how;
}

static void
assert_how(
	Fixture     *fx,
	const gchar *path,
	const gchar *want
){
	g_autofree gchar *got = how_of(fx, path);

	g_assert_cmpstr(got, ==, want);
}

/* Whether the releases kept for the folder at @path are all that its files may
 * be, and what tells the others apart: "whole year", "part -". */
static void
assert_how_more(
	Fixture     *fx,
	const gchar *path,
	const gchar *want
){
	g_autofree gchar *got = q(fx, "SELECT CASE WHEN release_fits_whole THEN 'whole ' ELSE 'part ' END"
		" || coalesce(release_apart, '-') FROM music_disk_unit WHERE path = '%s'", path);

	g_assert_cmpstr(got, ==, want);
}

/* What nothing recorded leaves in a folder's row. */
#define HOW_NONE "release_how = NULL, release_fits = '{}', release_fits_whole = false, release_apart = NULL"

/* All that recognition keeps but how a release was chosen: every folder, album, song
 * and entry of the history. */
static gchar *
recognition_kept(Fixture *fx)
{
	return q(fx, "SELECT (SELECT string_agg((to_jsonb(u) - 'release_how' - 'release_fits'"
		" - 'release_fits_whole' - 'release_apart')::text, ' ' ORDER BY u.id)"
		" FROM music_disk_unit u) || (SELECT string_agg(to_jsonb(a)::text, ' ' ORDER BY a.id) FROM music_album a)"
		" || (SELECT string_agg(to_jsonb(f)::text, ' ' ORDER BY f.id) FROM music_file f)"
		" || (SELECT string_agg(to_jsonb(e)::text, ' ' ORDER BY e.id) FROM music_event e)");
}

/* Ferrowmoor's 12 songs in FERROW_DIR with @options, each within a tenth of
 * a second of its track, except @other (from 1), of @other_ms and titled
 * @other_title (%NULL: its own). */
static void
make_ferrow_twelve(
	Fixture            *fx,
	const gchar *const *options,
	guint               other,
	gint64              other_ms,
	const gchar        *other_title
){
	g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
	guint i;

	for (i = 0; i < 12; i++)
		g_ptr_array_add(specs, spec_of(i + 1, i + 1 == other ? other_ms : ferrow_songs[i].ms + (i % 2 == 0 ? 40 : -60),
			i + 1 == other && other_title != NULL ? other_title : ferrow_songs[i].title));
	make_specs(fx, FERROW_DIR, options, specs);
}

/* The files name their release: release_id, recorded by the first run that
 * has nothing else to do, which asks once for the album's releases; the run
 * that recognizes asks what it always did, and a later one asks nothing.
 * @data "mixed": one file names another release of the album: best_fit, and
 * both are among the releases that the files name. */
static void
test_release_how_id(Fixture *fx, gconstpointer data)
{
	gboolean mixed = g_strcmp0(data, "mixed") == 0;
	AxisMusicIdentifyReport report;
	guint before;

	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 168186);
	if (mixed) {
		g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 2u);
		const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", "-R", id, NULL };
		g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);

		g_ptr_array_add(specs, spec_of(1, ferrow_songs[0].ms, ferrow_songs[0].title));
		make_specs(fx, FERROW_DIR, options, specs);
	}
	scan(fx);
	before = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	g_assert_cmpuint(report.recorded, ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 1);
	assert_how(fx, FERROW_DIR, "-: -");

	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 1);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 2);
	assert_how(fx, FERROW_DIR, mixed ? "best_fit: 1,2" : "release_id: 1");
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb) - before, ==, 2);
}

/* No ids, and one release that the files fit strictly, by the year they
 * state, though three others have the same tracks: only_fit.  @data "total":
 * by their "of 12", where the only other release, of the same year and songs,
 * has 30 tracks.  "discs": by their disc total, where the other has two
 * discs, the first of the same 12 songs.  "not-whole": Axis does not have the
 * whole list of the album's releases, so it does not say that no other fits.
 * "unheard": a file of the folder that is no audio: the files do not fit
 * strictly. */
static void
test_release_how_only_fit(Fixture *fx, gconstpointer data)
{
	const gchar *what = data != NULL ? data : "";
	gboolean total = strcmp(what, "total") == 0;
	gboolean discs = strcmp(what, "discs") == 0;
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", NULL };

	if (!tools(fx))
		return;
	if (total || discs) {
		const Edition editions[] = {
			{ 1, "2012-03-05", { 12, 0 }, ferrow_songs },
			{ 7, "2012-05-05", { total ? 16 : 12, total ? 14 : 18, 0 }, ferrow_songs },
		};

		answer_album(fx, &ferrowmoor, editions, 2);
	} else {
		answer_ferrowmoor(fx, 168186, NULL);
	}
	make_ferrow_twelve(fx, options, 0, 0, NULL);
	if (strcmp(what, "unheard") == 0)
		make_file(fx, FERROW_DIR "/13 - Example.flac", 64);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	/* (The generator writes no disc total.) */
	if (discs)
		axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET disc = 1, disc_total = 1");
	if (strcmp(what, "not-whole") == 0)
		axis_test_db_exec(fx->t->db, "UPDATE meta_music_group SET releases_whole = false");
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, strcmp(what, "not-whole") == 0 ? "best_fit: 1" : strcmp(what, "unheard") == 0 ?
		"best_fit: -" : "only_fit: 1");
	/* (A list that is not whole, or a file that was not read: another release
	 * than those kept may be the files'.) */
	assert_how_more(fx, FERROW_DIR, strcmp(what, "not-whole") == 0 || strcmp(what, "unheard") == 0 ? "part -" :
		total || discs ? "whole tags" : "whole year");
}

/* The made-up example of design.md section 13: 12 files tagged with the
 * edition of 12 tracks, the last 4 seconds longer than it has the song and as
 * long as the limited edition of 30 has it, whose first disc is the same 12
 * songs.  Recognition takes the edition of 12 on their id (rule 1): release_id;
 * the files fit the limited edition strictly, and their own edition is among
 * the two only since they name it.  @data "edition": the last 6 of them, and
 * the length 16 seconds off: recognition takes the limited edition (rule 5):
 * best_fit, both again. */
static void
test_release_how_best_fit(Fixture *fx, gconstpointer data)
{
	gboolean edition = g_strcmp0(data, "edition") == 0;
	const gint64 last = 168186 + (edition ? 16000 : 4071);
	g_autofree gchar *id = g_strdup_printf(RELEASE_FMT, 1u);
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", "-R", id, NULL };
	static Song thirty[30];
	const Edition editions[] = {
		{ 1, "2012-03-05", { 12, 0 }, ferrow_songs },
		{ 7, "2012-05-05", { 12, 18, 0 }, thirty },
	};

	if (!tools(fx))
		return;
	memcpy(thirty, ferrow_songs, sizeof(thirty));
	thirty[11].ms = last;
	answer_album(fx, &ferrowmoor, editions, 2);
	if (edition) {
		g_autoptr(GPtrArray) specs = g_ptr_array_new_with_free_func(g_free);
		guint i;

		for (i = 6; i < 12; i++)
			g_ptr_array_add(specs, spec_of(i + 1, i == 11 ? last : ferrow_songs[i].ms + 40, ferrow_songs[i].title));
		make_specs(fx, FERROW_DIR, options, specs);
	} else {
		make_ferrow_twelve(fx, options, 12, last, NULL);
	}
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, edition ? "sure edition_other" : "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, edition ? 7 : 1);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, edition ? "best_fit: 1,7" : "release_id: 1,7");
}

/* The folder in FERROW_DIR as an older rule of recognition's might have left
 * it, matched to release @number, with nothing recorded of how. */
static void
match_to(
	Fixture *fx,
	guint    number
){
	g_autofree gchar *sql = g_strdup_printf("UPDATE music_disk_unit SET " HOW_NONE ","
		" release_id = (SELECT id FROM meta_music_release WHERE mbid = '" RELEASE_FMT "') WHERE path = '" FERROW_DIR
		"'", number);

	axis_test_db_exec(fx->t->db, sql);
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, number);
}

/* The release that recognition would take today is another than the one the
 * folder is matched to.  The 12 files of the example above with no ids:
 * recognition takes the edition of 12, and the only one that they fit strictly
 * is the limited edition: best_fit; and best_fit too when the folder is
 * matched to the limited edition.  @data "tagged": 12 files named by the CD's
 * id, their last song 16 seconds longer than on it and as long as on the
 * reissue: matched to the CD, which today's rule 5 would not take: best_fit. */
static void
test_release_how_other_today(Fixture *fx, gconstpointer data)
{
	gboolean tagged = g_strcmp0(data, "tagged") == 0;
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", NULL };
	static Song thirty[30];
	const Edition editions[] = {
		{ 1, "2012-03-05", { 12, 0 }, ferrow_songs },
		{ 7, "2012-05-05", { 12, 18, 0 }, thirty },
	};

	if (!tools(fx))
		return;
	if (tagged) {
		answer_ferrowmoor_with(fx, 168186 + 16000, NULL, TRUE);
		make_ferrowmoor(fx, FERROW_DIR, 1, 168186 + 16000);
	} else {
		memcpy(thirty, ferrow_songs, sizeof(thirty));
		thirty[11].ms = 172257;
		answer_album(fx, &ferrowmoor, editions, 2);
		make_ferrow_twelve(fx, options, 12, 172257, NULL);
	}
	scan(fx);
	(void)identify(fx);
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, tagged ? 5 : 1);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, tagged ? "best_fit: 1" : "best_fit: 7");
	match_to(fx, tagged ? 1 : 7);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, tagged ? "best_fit: 1" : "best_fit: 7");
}

/* One file 3:05 long against its track's 4:00, a radio edit whose title
 * fits, in an album of one release: recognition takes it (rule 2), and the
 * release is neither the only fit nor among those the files fit.  @data
 * "four-seconds": 4 seconds off, which recognition's stretched grace takes
 * for a fit: the same.  "title": its length the track's and its title one
 * letter off, which recognition takes as typed a little otherwise (rule 4):
 * the same. */
static void
test_release_how_outlier(Fixture *fx, gconstpointer data)
{
	gboolean four = g_strcmp0(data, "four-seconds") == 0;
	gboolean title = g_strcmp0(data, "title") == 0;
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", NULL };
	const Edition editions[] = { { 1, "2012-03-05", { 12, 0 }, ferrow_songs } };

	if (!tools(fx))
		return;
	answer_album(fx, &ferrowmoor, editions, 1);
	make_ferrow_twelve(fx, options, 6, four ? 240301 + 4000 : title ? 240301 : 185000, four ? NULL : title ?
		"A Tin Compas" : "A Tin Compass (Radio Edit)");
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE length_off_ms IS NOT NULL"), ==, four || title ? 0 : 1);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, "best_fit: -");
}

/* Files with no ids and no year fit the album's four releases of 12 tracks
 * alike: best_fit, with the four.  @data "year": they state the year of the
 * third: recognition takes that one, not the group's first release, and it is
 * the only one they fit. */
static void
test_release_fits(Fixture *fx, gconstpointer data)
{
	gboolean year = g_strcmp0(data, "year") == 0;
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-T", "12", year ? "-y" : NULL, "2016", NULL };

	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrow_twelve(fx, options, 0, 0, NULL);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, year ? 3 : 1);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, year ? "only_fit: 3" : "best_fit: 1,2,3,4");
	assert_how_more(fx, FERROW_DIR, year ? "whole year" : "whole -");
}

/* Releases that lack what would tell them apart are no reason to call another
 * the only one.  Releases 2 to 4 have, on MusicBrainz, no lengths; @data
 * "tracks": no tracks; "date": no date, and the files state 2012; "medium":
 * all is there but the tracks of the limited edition's first disc, which may
 * be the files' as well. */
static void
test_release_how_lacking(Fixture *fx, gconstpointer data)
{
	const gchar *what = data != NULL ? data : "";
	gboolean date = strcmp(what, "date") == 0;
	gboolean medium = strcmp(what, "medium") == 0;
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-T", "12", date ? "-y" : NULL, "2012", NULL };
	const gchar *later = "(SELECT id FROM meta_music_release WHERE right(mbid, 12)::bigint IN (2, 3, 4))";
	g_autofree gchar *sql = NULL;

	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrow_twelve(fx, options, 0, 0, NULL);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	if (date)
		sql = g_strdup_printf("UPDATE meta_music_release SET release_date = NULL, date_precision = NULL WHERE id IN %s",
			later);
	else if (medium)
		sql = g_strdup("DELETE FROM meta_music_track WHERE medium = 1 AND release_id = (SELECT id FROM"
			" meta_music_release WHERE right(mbid, 12)::bigint = 7)");
	else if (strcmp(what, "tracks") == 0)
		sql = g_strdup_printf("DELETE FROM meta_music_track WHERE release_id IN %s", later);
	else
		sql = g_strdup_printf("UPDATE meta_music_track SET length_ms = NULL WHERE release_id IN %s", later);
	axis_test_db_exec(fx->t->db, sql);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, medium ? "best_fit: 1,2,3,4,7" : "best_fit: 1,2,3,4");
	assert_how_more(fx, FERROW_DIR, "whole -");
}

/* What tells the only fit from the album's other release of the same year, the
 * same 12 songs but for the last: 4 seconds longer ("length"), 12 seconds
 * longer or of another title ("tracks"), or no other release ("alone"). */
static void
test_release_how_apart(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", NULL };
	g_autofree gchar *want = NULL;
	static Song twelve[12];
	const Edition editions[] = {
		{ 1, "2012-03-05", { 12, 0 }, ferrow_songs },
		{ 2, "2012-08-08", { 12, 0 }, twelve },
	};

	if (!tools(fx))
		return;
	memcpy(twelve, ferrow_songs, sizeof(twelve));
	if (strcmp(what, "title") == 0)
		twelve[11].title = "Another Example Song";
	else
		twelve[11].ms += strcmp(what, "far") == 0 ? 12000 : 4000;
	answer_album(fx, &ferrowmoor, editions, strcmp(what, "alone") == 0 ? 1 : 2);
	make_ferrow_twelve(fx, options, 0, 0, NULL);
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, "only_fit: 1");
	want = g_strdup_printf("whole %s", strcmp(what, "title") == 0 || strcmp(what, "far") == 0 ? "tracks" : what);
	assert_how_more(fx, FERROW_DIR, want);
}

/* A release that recognition itself does not weigh beside an official one
 * may be the files' all the same: a promotion, a bootleg, or one with video,
 * of the same 12 songs. */
static void
test_release_how_every(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-T", "12", NULL };
	const Edition editions[] = {
		{ 1, "2012-03-05", { 12, 0 }, ferrow_songs },
		{ 2, "2012-08-08", { 12, 0 }, ferrow_songs },
	};
	g_autofree gchar *sql = g_strdup_printf("UPDATE meta_music_release SET %s%s%s WHERE right(mbid, 12)::bigint = 2",
		strcmp(what, "video") == 0 ? "audio_only = false" : "status = '", strcmp(what, "video") == 0 ? "" : what,
		strcmp(what, "video") == 0 ? "" : "'");

	if (!tools(fx))
		return;
	answer_album(fx, &ferrowmoor, editions, 2);
	make_ferrow_twelve(fx, options, 0, 0, NULL);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpuint(release_of(fx, FERROW_DIR), ==, 1);
	axis_test_db_exec(fx->t->db, sql);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, "best_fit: 1,2");
}

/* An album of 60 releases that the files fit alike: 50 are kept, and the row
 * says that they are not all. */
static void
test_release_fits_cut(Fixture *fx, gconstpointer data)
{
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-T", "12", NULL };
	Edition editions[60];
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	memset(editions, 0, sizeof(editions));
	for (i = 0; i < G_N_ELEMENTS(editions); i++) {
		editions[i].number = i + 1;
		editions[i].date = "2012-03-05";
		editions[i].media[0] = 12;
		editions[i].songs = ferrow_songs;
	}
	answer_album(fx, &ferrowmoor, editions, G_N_ELEMENTS(editions));
	make_ferrow_twelve(fx, options, 0, 0, NULL);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT cardinality(release_fits) FROM music_disk_unit WHERE release_how = 'best_fit'"), ==,
		50);
	assert_how_more(fx, FERROW_DIR, "part -");
}

/* A folder recognized before Axis recorded how: filled by a later run from
 * what is stored, with no request where the album's releases are stored, and
 * its row, album, songs and history as they were.  A folder whose files
 * changed since loses its record with its recognition, and gets it again. */
static void
test_release_how_filled_later(Fixture *fx, gconstpointer data)
{
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", NULL };
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *files = NULL;
	g_autofree gchar *files_after = NULL;
	AxisMusicIdentifyReport report;
	guint asked;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrow_twelve(fx, options, 0, 0, NULL);
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, "only_fit: 1");
	/* As the migration leaves it, and with names that an older Axis read
	 * otherwise, which stay too. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET " HOW_NONE ","
		" name_album = 'Ferrow'");
	before = recognition_kept(fx);
	files = snapshot(fx);
	asked = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 1);
	g_assert_cmpuint(report.looked, ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	assert_how(fx, FERROW_DIR, "only_fit: 1");
	after = recognition_kept(fx);
	g_assert_cmpstr(after, ==, before);
	files_after = snapshot(fx);
	g_assert_cmpstr(files_after, ==, files);

	/* Its last song made again, 4 seconds longer. */
	make_ferrow_twelve(fx, options, 12, 172257, NULL);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	assert_how(fx, FERROW_DIR, "-: -");
	(void)identify(fx);
	assert_how(fx, FERROW_DIR, "best_fit: -");
}

/* MusicBrainz no longer has the album (404): its folder is recorded all the
 * same, by the release that is stored, and is not asked about again. */
static void
test_release_how_gone(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *by_group = g_strdup_printf("release-group=%s", ferrowmoor.group);
	AxisMusicIdentifyReport report;
	guint asked;

	(void)data;
	if (!tools(fx))
		return;
	axis_test_musicbrainz_answer(fx->mb, "/ws/2/release", by_group, 404, "{\"error\": \"Not Found\"}");
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 168186);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	asked = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 1);
	assert_how(fx, FERROW_DIR, "release_id: 1");
	(void)identify(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
}

/* MusicBrainz does not answer for the album's releases: nothing is written,
 * the folder is as it was, and it is not asked about again by the next run,
 * which records a folder that needs no asking; Axis started again asks. */
static void
test_release_how_away(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisMusic) again = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	AxisMusicIdentifyReport report;
	guint asked;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 168186);
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	assert_unit(fx, ALBUM_DIR, "sure -");
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET release_how = 'best_fit' WHERE path = '" ALBUM_DIR "'");
	before = recognition_kept(fx);
	axis_test_musicbrainz_failing(fx->mb, 1);
	asked = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	assert_how(fx, FERROW_DIR, "-: -");
	after = recognition_kept(fx);
	g_assert_cmpstr(after, ==, before);

	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET release_how = NULL WHERE path = '" ALBUM_DIR "'");
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 1);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	assert_how(fx, FERROW_DIR, "-: -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE release_how IS NOT NULL AND path = '" ALBUM_DIR
		"'"), ==, 1);

	again = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	axis_music_set_probe(again, fx->probe);
	axis_meta_set_kind_enabled(fx->meta, AXIS_META_KIND_ALBUM, TRUE);
	g_assert_true(axis_music_identify_run(again, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 2);
	assert_how(fx, FERROW_DIR, "release_id: 1");
	axis_music_stop(again);
}

/* MusicBrainz busy to the run's end is not MusicBrainz away: the run says so,
 * nothing is written, and the next run asks again and records.  @data "long":
 * the album had answers and the whole run, and was not done: it is not asked
 * about in every run. */
static void
test_release_how_busy(Fixture *fx, gconstpointer data)
{
	gboolean is_long = g_strcmp0(data, "long") == 0;
	AxisMusicIdentifyReport report;
	guint asked;

	if (!tools(fx))
		return;
	if (is_long) {
		const Edition first = { 1, "2012-03-05", { 12, 0 }, ferrow_songs };
		g_autofree gchar *by_group = g_strdup_printf("release-group=%s", ferrowmoor.group);
		g_autoptr(GString) page = g_string_new("{\"release-count\": 500, \"release-offset\": 0, \"releases\": [");

		release_json(page, &ferrowmoor, &first);
		g_string_append(page, "]}");
		axis_test_musicbrainz_answer(fx->mb, "/ws/2/release", by_group, 200, page->str);
	}
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 168186);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	axis_test_musicbrainz_busy_zone(fx->mb, "global");
	axis_test_musicbrainz_busy(fx->mb, is_long ? 1 : 0, 100000, 0);
	axis_music_set_identify_run_ms(fx->music, 900);
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 0);
	g_assert_cmpuint(report.answered, ==, is_long ? 1 : 0);
	g_assert_cmpuint(report.turned_away, >=, 2);
	g_assert_true(report.busy == !is_long);
	g_assert_false(report.away);
	assert_how(fx, FERROW_DIR, "-: -");

	axis_test_musicbrainz_busy(fx->mb, 0, 0, 0);
	g_assert_true(axis_meta_skip_waits(fx->meta, fx->mb->info.name));
	axis_music_set_identify_run_ms(fx->music, 0);
	asked = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + (is_long ? 0 : 1));
	g_assert_cmpuint(report.recorded, ==, is_long ? 0 : 1);
	assert_how(fx, FERROW_DIR, is_long ? "-: -" : "release_id: 1");
}

/* The album's releases cannot be stored: that says nothing of the album, so
 * nothing is recorded, MusicBrainz is not asked again by the next run, and
 * the folder is recorded once they can be. */
static void
test_release_how_not_stored(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisMusic) again = NULL;
	AxisMusicIdentifyReport report;
	guint asked;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 168186);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	axis_test_db_exec(fx->t->db, "CREATE FUNCTION made_up_refusal() RETURNS trigger LANGUAGE plpgsql AS"
		" $$ BEGIN RAISE EXCEPTION 'a made-up refusal'; END $$");
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER made_up_refusal BEFORE INSERT ON meta_music_release FOR EACH ROW"
		" WHEN (right(NEW.mbid, 12)::bigint = 3) EXECUTE FUNCTION made_up_refusal()");
	asked = axis_test_musicbrainz_requests(fx->mb);
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);
	assert_how(fx, FERROW_DIR, "-: -");
	(void)identify(fx);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked + 1);

	axis_test_db_exec(fx->t->db, "DROP TRIGGER made_up_refusal ON meta_music_release");
	again = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	axis_music_set_probe(again, fx->probe);
	axis_meta_set_kind_enabled(fx->meta, AXIS_META_KIND_ALBUM, TRUE);
	g_assert_true(axis_music_identify_run(again, NULL, &report, &error));
	g_assert_no_error(error);
	assert_how(fx, FERROW_DIR, "release_id: 1");
	axis_music_stop(again);
}

/* The folder changes while its album's releases are asked for: what was
 * weighed is not written.  Its stamp and its files' tags, which then name
 * release 2: weighed again as it is now.  @data "release": it is matched to
 * release 2 meanwhile: the same.  "state": it is to be matched again: nothing
 * is recorded. */
static void
test_release_how_meanwhile(Fixture *fx, gconstpointer data)
{
	const gchar *what = data != NULL ? data : "";
	gboolean state = strcmp(what, "state") == 0;
	gboolean release = strcmp(what, "release") == 0;
	g_autofree gchar *function = NULL;
	AxisMusicIdentifyReport report;

	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrowmoor(fx, FERROW_DIR, 1, 168186);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	function = g_strdup_printf("CREATE FUNCTION made_up_change() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN %s"
		" RETURN NULL; END $$", state ? "UPDATE music_disk_unit SET state = 'pending';" : release ?
		"UPDATE music_disk_unit SET release_id = (SELECT id FROM meta_music_release"
		" WHERE right(mbid, 12)::bigint = 2);" :
		"UPDATE music_disk_unit SET stamp = reverse(stamp); UPDATE music_disk_file SET release_id ="
		" left(release_id, 24) || '000000000002';");
	axis_test_db_exec(fx->t->db, function);
	axis_test_db_exec(fx->t->db, "CREATE TRIGGER made_up_change AFTER INSERT OR UPDATE OF releases_fetched_at"
		" ON meta_music_group FOR EACH ROW WHEN (NEW.releases_fetched_at IS NOT NULL)"
		" EXECUTE FUNCTION made_up_change()");
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, state ? 0 : 1);
	assert_how(fx, FERROW_DIR, state ? "-: -" : release ? "best_fit: 1" : "best_fit: 1,2");
}

/* Another job waits on the metadata queue: one folder is recorded in each
 * run, and the queue given up to it. */
static void
test_release_how_gives_way(Fixture *fx, gconstpointer data)
{
	const gchar *options[] = { "-a", "Mira Example", "-A", "Ferrowmoor", "-y", "2012", "-T", "12", NULL };
	AxisMusicIdentifyReport report;

	(void)data;
	if (!tools(fx))
		return;
	answer_ferrowmoor(fx, 168186, NULL);
	make_ferrow_twelve(fx, options, 0, 0, NULL);
	make_tracks(fx, ALBUM_DIR, plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, FERROW_DIR, "sure -");
	assert_unit(fx, ALBUM_DIR, "sure -");
	g_free(q(fx, "INSERT INTO job (queue, kind, max_attempts) VALUES ('metadata', 'meta.made_up', 1) RETURNING id"));
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 1);
	g_assert_true(report.yielded);
	report = identify(fx);
	g_assert_cmpuint(report.recorded, ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit WHERE release_how IS NULL"), ==, 0);
}

/* ── A release a person chose (R10) ─────────────────────────────── */

/* Every folder's row, but the recordings of a second copy's songs. */
#define UNITS_SQL \
	"SELECT md5(string_agg((to_jsonb(u) - 'second_recordings')::text, ' ' ORDER BY u.id)) FROM music_disk_unit u"

/* Of the album's songs: each file's name to the edition (1 or 2) and place of
 * its track, "=" when its recording is the track's. */
#define SONGS_AT_SQL \
	"SELECT string_agg(substring(lf.rel_path FROM '([0-9]+) - [^/]*$') || coalesce('>' || right(r.mbid, 1) || '.' ||" \
	" t.position || CASE WHEN f.recording_id = t.recording_id THEN '=' ELSE '!' END, '>none'), ' ' ORDER BY lf.rel_path)" \
	" FROM music_file f JOIN library_file lf ON lf.id = f.file_id LEFT JOIN meta_music_track t ON t.id = f.track_id" \
	" LEFT JOIN meta_music_release r ON r.id = t.release_id"

#define ALL_ON(edition) \
	"01>" edition ".1= 02>" edition ".2= 03>" edition ".3= 04>" edition ".4= 05>" edition ".5= 06>" edition ".6= 07>" \
	edition ".7= 08>" edition ".8= 09>" edition ".9= 10>" edition ".10= 11>" edition ".11= 12>" edition ".12="

static void
assert_songs(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_db_query(fx->t->db, SONGS_AT_SQL);

	g_assert_cmpstr(got, ==, expected);
}

/* The release @mbid chosen by a person for the one album (%NULL: the choice
 * dropped).  Nothing but its songs changes by it: no folder's row, no file,
 * and MusicBrainz is asked nothing. */
static void
choose(
	Fixture     *fx,
	const gchar *mbid
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *units = axis_test_db_query(fx->t->db, UNITS_SQL);
	g_autofree gchar *files = snapshot(fx);
	g_autofree gchar *units_after = NULL;
	g_autofree gchar *files_after = NULL;
	const guint asked = axis_test_musicbrainz_requests(fx->mb);
	const gint64 album = n(fx, "SELECT id FROM music_album");
	const gint64 release = mbid != NULL ? n(fx, "SELECT id FROM meta_music_release WHERE mbid = '%s'", mbid) : 0;
	gboolean ok;

	ok = axis_music_choose_release(fx->music, album, release, "root", &error);
	g_assert_no_error(error);
	g_assert_true(ok);
	units_after = axis_test_db_query(fx->t->db, UNITS_SQL);
	g_assert_cmpstr(units_after, ==, units);
	files_after = snapshot(fx);
	g_assert_cmpstr(files_after, ==, files);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
}

/* The last words of the history's newest entry of a choice. */
static void
assert_choice_said(
	Fixture     *fx,
	const gchar *ending
){
	g_autofree gchar *said = q(fx, "SELECT text FROM music_event WHERE kind = 'release_chosen' ORDER BY id DESC LIMIT 1");

	if (!g_str_has_suffix(said, ending))
		g_error("the history says \"%s\"", said);
}

/* The history's newest entry of a choice has @words. */
static void
assert_choice_has(
	Fixture     *fx,
	const gchar *words
){
	g_autofree gchar *said = q(fx, "SELECT text FROM music_event WHERE kind = 'release_chosen' ORDER BY id DESC LIMIT 1");

	if (said == NULL || strstr(said, words) == NULL)
		g_error("the history says \"%s\"", said);
}

/* That a choice of @mbid, with @accept, is not made, by error @code whose
 * words have @words: nothing at all is changed by it.  How many tracks with a
 * song it would have left. */
static gint64
not_chosen(
	Fixture        *fx,
	const gchar    *mbid,
	gint64          accept,
	AxisMusicError  code,
	const gchar    *words
){
	static const gchar everything[] = "SELECT (SELECT md5(string_agg(f::text, ' ' ORDER BY f.id)) FROM music_file f)"
		" || (SELECT md5(string_agg(u::text, ' ' ORDER BY u.id)) FROM music_disk_unit u) || (SELECT md5(a::text)"
		" FROM music_album a) || (SELECT count(*) FROM music_event)";
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = axis_test_db_query(fx->t->db, everything);
	g_autofree gchar *after = NULL;
	gint64 songs = -1;

	g_assert_false(axis_music_choose_release_asked(fx->music, n(fx, "SELECT id FROM music_album"), mbid != NULL ? n(fx,
		"SELECT id FROM meta_music_release WHERE mbid = '%s'", mbid) : 0, accept, &songs, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, (gint)code);
	if (strstr(error->message, words) == NULL)
		g_error("the error says \"%s\"", error->message);
	after = axis_test_db_query(fx->t->db, everything);
	g_assert_cmpstr(after, ==, before);
	return songs;
}

/* The songs of the album's standard edition, in one folder, recognized; its
 * deluxe edition has recordings of its own. */
static void
standard_recognized(Fixture *fx)
{
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "A Folder/Copperfen Nights", "sure -");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "'"), ==, 1);
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_recording (mbid, title, length_ms)"
		" SELECT 'dddddddd-0000-4000-8000-0000000000' || to_char(t.position, 'FM00'), t.title, t.length_ms"
		" FROM meta_music_track t JOIN meta_music_release r ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C2 "';"
		"UPDATE meta_music_track t SET recording_id = c.id FROM meta_music_recording c, meta_music_release r"
		" WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "'"
		" AND c.mbid = 'dddddddd-0000-4000-8000-0000000000' || to_char(t.position, 'FM00')");
	assert_songs(fx, ALL_ON("1"));
}

/*
 * Spec (music): A chosen release.  The songs of an album recognized as its
 * standard edition are matched to the tracks of the deluxe one when a person
 * chooses it, also one 8 seconds off by its length.  No folder is
 * recognized again by it, then or by a later run, and a second copy stays
 * one.  Without the choice the songs are matched to the first release again.
 */
static void
test_choose_matches_songs(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	/* (Track 3 is 8 seconds longer there.) */
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET length_ms = 191000 FROM meta_music_release r"
		" WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "' AND t.position = 3");
	/* (How the releases were chosen is recorded by a run of its own.) */
	(void)identify(fx);

	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	assert_choice_said(fx, " 12 of its 12 songs in the library are matched to that release's tracks.");
	{
		g_autofree gchar *before = axis_test_db_query(fx->t->db, UNITS_SQL);
		g_autofree gchar *after = NULL;
		AxisMusicIdentifyReport report = identify(fx);

		g_assert_cmpuint(report.looked, ==, 0);
		after = axis_test_db_query(fx->t->db, UNITS_SQL);
		g_assert_cmpstr(after, ==, before);
		assert_songs(fx, ALL_ON("2"));
	}

	choose(fx, NULL);
	assert_songs(fx, ALL_ON("1"));
	assert_choice_said(fx, " 12 of its 12 songs in the library are matched to that release's tracks.");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE length_off_ms IS NOT NULL"), ==, 0);
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	assert_songs(fx, ALL_ON("1"));
}

/* The deluxe edition's first 12 tracks have the recordings of the standard
 * edition's again, as editions mostly do. */
static void
share_recordings(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET recording_id = o.recording_id FROM meta_music_track o,"
		" meta_music_release r, meta_music_release s WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "'"
		" AND s.id = o.release_id AND s.mbid = '" AXIS_TEST_MB_C1 "' AND o.position = t.position");
}

/* The songs on tracks 1 and 2 put on each other's. */
static void
cross_two(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "CREATE TEMP TABLE was AS SELECT f.id, t.position, t.release_id FROM music_file f"
		" JOIN meta_music_track t ON t.id = f.track_id WHERE t.position <= 2;"
		"UPDATE music_file SET track_id = NULL WHERE id IN (SELECT id FROM was);"
		"UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM was JOIN meta_music_track t"
		" ON t.release_id = was.release_id AND t.position = 3 - was.position WHERE f.id = was.id; DROP TABLE was");
}

/* An album whose release was chosen before Axis matched its songs by it
 * keeps them where they are, whatever runs, until a person chooses it again:
 * then also two that are on each other's track go to their own.  A choice
 * dropped changes nothing of songs that are all on the release that counts
 * after it. */
static void
test_choose_only_by_a_person(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET chosen_release_id = (SELECT id FROM meta_music_release"
		" WHERE mbid = '" AXIS_TEST_MB_C2 "')");
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	assert_songs(fx, ALL_ON("1"));
	{
		g_autofree gchar *before = NULL;

		cross_two(fx);
		before = axis_test_db_query(fx->t->db, SONGS_AT_SQL);
		g_assert_true(g_str_has_prefix(before, "01>1.2= 02>1.1= "));
		choose(fx, NULL);
		assert_songs(fx, before);
	}

	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	cross_two(fx);
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
}

/* A file that recognition has not read as it is now is known by its name and
 * by the length of the library's probe: without a length, nothing says which
 * track it is, unless Axis has it as a recording that the release has. */
static void
test_choose_by_name(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	/* (Of each file another time of change was recorded than it has, or
	 * another size.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET title = 'Another Song', track = 9, mtime_nsec ="
		" mtime_nsec + CASE WHEN mtime_nsec < 1000 THEN 1 ELSE -1 END;"
		"DELETE FROM media_info; UPDATE music_file SET length_ms = NULL");
	(void)not_chosen(fx, AXIS_TEST_MB_C2, -1, AXIS_MUSIC_ERROR_REFUSED, "none of the album's songs in the library is a track"
		" of that release, by its recording or by its title and length. Nothing was changed.");
	axis_test_db_exec(fx->t->db, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec,"
		" mtime_nsec, ctime_sec, ctime_nsec, inode, container, duration_ms) SELECT lf.id, 'ok', 1, lf.size, lf.mtime_sec,"
		" lf.mtime_nsec, 0, 0, lf.inode, 'flac', t.length_ms FROM library_file lf JOIN music_file f ON f.file_id = lf.id"
		" JOIN meta_music_track t ON t.id = f.track_id");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file m SET mtime_nsec = lf.mtime_nsec, size = m.size + 1"
		" FROM library_file lf WHERE lf.id = m.file_id");
	choose(fx, AXIS_TEST_MB_C1);
	assert_songs(fx, ALL_ON("1"));
	/* By their recordings, without a length: not with the title of another
	 * song in their tags, and with none there. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file m SET size = m.size - 1, duration_ms = NULL;"
		"DELETE FROM media_info");
	share_recordings(fx);
	(void)not_chosen(fx, AXIS_TEST_MB_C2, -1, AXIS_MUSIC_ERROR_REFUSED, "none of the album's songs");
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET title = NULL");
	/* (Nor against the number in their tags, 9 in each still.) */
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>1.1= 02>1.2= 03>1.3= 04>1.4= 05>1.5= 06>1.6= 07>1.7= 08>1.8= 09>2.9= 10>1.10= 11>1.11="
		" 12>1.12=");
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET track = NULL");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
}

/*
 * Spec (music): A song that is no track of the chosen release.  Of the deluxe
 * edition's songs 1 to 5 and 13 to 15, the standard edition of 12 has the
 * first five: they go to its tracks, and the others keep theirs, though it
 * has free tracks of about their length.  A song whose file is not there
 * keeps its own.  A song on a track that is another's gives it up.
 */
static void
test_choose_song_on_no_track(Fixture *fx, gconstpointer data)
{
	static const gchar *const deluxe[] = {
		"-f", "mp3", "-a", "Bo Sample", "-A", "Copperfen Nights", "-R", AXIS_TEST_MB_C2, "-y", "2019", NULL
	};

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, deluxe, 1, 5);
	make_tracks(fx, ALBUM_DIR, deluxe, 13, 15);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_music_fetch_releases(fx->music, n(fx, "SELECT title_id FROM music_album"), NULL, &error));
		g_assert_no_error(error);
	}
	assert_songs(fx, "01>2.1= 02>2.2= 03>2.3= 04>2.4= 05>2.5= 13>2.13= 14>2.14= 15>2.15=");
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET state = 'missing', missing_at = now(), suspected_at = now(),"
		" suspected_scan_id = 1, suspected_boot_id = 'x', suspected_boottime_us = 1 WHERE rel_path LIKE '%/05 - %'");
	choose(fx, AXIS_TEST_MB_C1);
	assert_songs(fx, "01>1.1= 02>1.2= 03>1.3= 04>1.4= 05>2.5= 13>2.13= 14>2.14= 15>2.15=");
	assert_choice_said(fx, " 4 of its 7 songs in the library are matched to that release's tracks. Nothing says which"
		" track these are: 13 - Copperfen Morning.mp3, 14 - Placeholder Waltz.mp3 and 15 - Almanac.mp3.");

	axis_test_db_exec(fx->t->db, "UPDATE music_file f SET track_id = NULL FROM library_file lf WHERE lf.id = f.file_id"
		" AND lf.rel_path LIKE '%/02 - %';"
		"UPDATE music_file f SET track_id = t.id FROM library_file lf, meta_music_track t JOIN meta_music_release r"
		" ON r.id = t.release_id WHERE lf.id = f.file_id AND lf.rel_path LIKE '%/13 - %' AND t.position = 2"
		" AND r.mbid = '" AXIS_TEST_MB_C1 "'");
	choose(fx, AXIS_TEST_MB_C1);
	assert_songs(fx, "01>1.1= 02>1.2= 03>1.3= 04>1.4= 05>2.5= 13>none 14>2.14= 15>2.15=");
	/* (Its recording went with the track.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE recording_id IS NULL"), ==, 1);
}

/* What the album is counted against, "edition songs/tracks", and whether the
 * scheduler would search for it. */
static void
assert_counted(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_db_query(fx->t->db, "SELECT (SELECT right(r.mbid, 1) FROM meta_music_release r"
		" WHERE r.id = " AXIS_MUSIC_COUNTED_SQL ") || ' ' || " AXIS_MUSIC_SONGS_SQL " || '/' || " AXIS_MUSIC_TRACKS_SQL
		" || CASE WHEN a.get_missing AND NOT " AXIS_MUSIC_WHOLE_SQL " THEN ' due' ELSE '' END FROM music_album a");

	g_assert_cmpstr(got, ==, expected);
}

/*
 * Spec (music): A song that is no track of the chosen release.  Songs of the
 * deluxe edition whose numbers, lengths and nearly whose titles are those of
 * tracks that the standard one has and the album lacks: a live take, the
 * second part, and a title of a few other letters.  Each keeps its own track
 * and is named.
 */
static void
test_choose_other_songs(Fixture *fx, gconstpointer data)
{
	static const gchar *const versions[] = {
		"Live", "Remix", "Demo", "Acoustic", "Instrumental", "Part 2", "2", NULL
	};
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	/* (The files are the deluxe edition's 1 to 4, and its 13 to 15 as 5, 10
	 * and 9.) */
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file f USING library_file lf WHERE lf.id = f.file_id"
		" AND lf.rel_path ~ '/(06|07|08|11|12) - ';"
		"UPDATE meta_music_track t SET title = x.title, length_ms = x.length FROM meta_music_release r, (VALUES"
		" (13, 'Harbour Clerk (Live)', 186000), (14, 'The Ledger, Part 2', 191000), (15, 'Paper Goats', 189000))"
		" x (position, title, length) WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "'"
		" AND t.position = x.position;"
		"UPDATE meta_music_track SET title = 'The Ledger, Part 1' WHERE position = 10;"
		"UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM library_file lf, meta_music_track t"
		" JOIN meta_music_release r ON r.id = t.release_id WHERE lf.id = f.file_id AND r.mbid = '" AXIS_TEST_MB_C2 "'"
		" AND ((lf.rel_path LIKE '%/05 - %' AND t.position = 13) OR (lf.rel_path LIKE '%/10 - %' AND t.position = 14)"
		" OR (lf.rel_path LIKE '%/09 - %' AND t.position = 15));"
		"UPDATE music_disk_file m SET title = t.title, duration_ms = t.length_ms FROM music_file f JOIN meta_music_track t"
		" ON t.id = f.track_id WHERE f.file_id = m.file_id AND t.position > 12");
	choose(fx, AXIS_TEST_MB_C1);
	assert_songs(fx, "01>1.1= 02>1.2= 03>1.3= 04>1.4= 05>2.13= 09>2.15= 10>2.14=");
	assert_choice_said(fx, " 4 of its 7 songs in the library are matched to that release's tracks. Nothing says which"
		" track these are: 05 - Harbour Clerk.flac, 09 - Paper Boats.flac and 10 - The Ledger.flac.");
	assert_counted(fx, "1 4/12");

	/* One that is on such a track already, by a match that was wrong: it is
	 * off it once the songs are matched again, by any word of a version, also
	 * when another edition has that recording. */
	for (i = 0; versions[i] != NULL; i++) {
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id"
			" FROM library_file lf, meta_music_track t JOIN meta_music_release r ON r.id = t.release_id WHERE lf.id ="
			" f.file_id AND r.mbid = '" AXIS_TEST_MB_C1 "' AND t.position = 5 AND lf.rel_path LIKE '%%/05 - %%';"
			"UPDATE music_disk_file m SET title = 'Harbour Clerk (%s)' FROM library_file lf WHERE lf.id = m.file_id"
			" AND lf.rel_path LIKE '%%/05 - %%'", versions[i]);

		if (i == 3)
			share_recordings(fx);
		axis_test_db_exec(fx->t->db, sql);
		choose(fx, AXIS_TEST_MB_C1);
		assert_songs(fx, "01>1.1= 02>1.2= 03>1.3= 04>1.4= 05>none 09>2.15= 10>2.14=");
	}
}

/*
 * A song whose file names a recording that the chosen release has is on that
 * recording's track, whatever its number: two songs of one title that the two
 * editions have in another order, one whose title tag is wrong, and one that is
 * 20 seconds longer there.  The recording that the file names counts before
 * the one that it is matched to.  A second press changes nothing.
 */
static void
test_choose_by_recording(Fixture *fx, gconstpointer data)
{
	static const gchar in_order[] = "01>2.2= 02>2.3= 03>2.10= 04>2.5= 05>2.6= 06>2.7= 07>2.8= 08>2.9= 09>2.4= 10>2.11="
		" 11>2.12= 12>2.13=";
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	share_recordings(fx);
	/* (An intro first there, so that each number is one more.) */
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track SET title = 'Interlude', length_ms = 180000 + position * 100"
		" WHERE position IN (3, 9);"
		"UPDATE music_disk_file SET title = 'Interlude', duration_ms = 180000 + track * 100 WHERE track IN (3, 9);"
		"UPDATE music_disk_file m SET title = CASE WHEN m.track = 2 THEN 'Qwx Jkv Zpy' ELSE m.title END, recording_id ="
		" c.mbid FROM music_file f JOIN meta_music_recording c ON c.id = f.recording_id WHERE f.file_id = m.file_id"
		" AND m.track IN (2, 3, 4, 9);"
		"CREATE TEMP TABLE w AS SELECT t.id, t.position, t.recording_id, t.length_ms FROM meta_music_track t"
		" JOIN meta_music_release r ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C2 "' AND t.position IN (3, 9);"
		"UPDATE meta_music_track t SET recording_id = w.recording_id, length_ms = w.length_ms FROM w"
		" WHERE t.id IN (SELECT id FROM w) AND w.position = 12 - t.position; DROP TABLE w;"
		"UPDATE meta_music_track t SET position = position + 100 FROM meta_music_release r WHERE r.id = t.release_id"
		" AND r.mbid = '" AXIS_TEST_MB_C2 "';"
		"UPDATE meta_music_track SET position = position - 99 WHERE position > 100;"
		"UPDATE meta_music_track SET length_ms = length_ms + 20000 WHERE position = 5 AND title = 'A Quiet Orchard'");
	for (i = 0; i < 2; i++) {
		choose(fx, AXIS_TEST_MB_C2);
		assert_songs(fx, in_order);
	}
	/* (As it is on a track by its title and number, how far off it is is
	 * recorded.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET track = 5 WHERE title = 'A Quiet Orchard'");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, in_order);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE length_off_ms < -10000"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET track = 4 WHERE title = 'A Quiet Orchard'");

	/* The file of the wrong title names the recording of track 13's song, the
	 * file of which is away. */
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET state = 'missing', missing_at = now(), suspected_at = now(),"
		" suspected_scan_id = 1, suspected_boot_id = 'x', suspected_boottime_us = 1 WHERE rel_path LIKE '%/12 - %';"
		"UPDATE music_disk_file m SET recording_id = c.mbid FROM meta_music_recording c JOIN meta_music_track t"
		" ON t.recording_id = c.id JOIN meta_music_release r ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C2 "'"
		" AND t.position = 13 AND m.title = 'Qwx Jkv Zpy'");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.2= 02>2.13= 03>2.10= 04>2.5= 05>2.6= 06>2.7= 07>2.8= 08>2.9= 09>2.4= 10>2.11= 11>2.12="
		" 12>none");
	/* (The one that is away gave its recording up too.) */
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE recording_id IS NULL"), ==, 1);
}

/*
 * A release that has one recording on two tracks: the number says which, and
 * where it does not, the song is on neither, however near its length is.
 */
static void
test_choose_recording_twice(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	share_recordings(fx);
	/* (Track 14 is track 2's recording again, 3 seconds longer.) */
#define TWICE "UPDATE meta_music_track t SET recording_id = o.recording_id, title = o.title, length_ms = o.length_ms + "
#define TWICE_OF " FROM meta_music_track o, meta_music_release r WHERE r.id = t.release_id AND r.mbid = '" \
	AXIS_TEST_MB_C2 "' AND o.release_id = r.id AND o.position = 2 AND t.position = 14"
	axis_test_db_exec(fx->t->db, TWICE "3000" TWICE_OF ";"
		"UPDATE music_disk_file SET track = 14 WHERE track = 2");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>2.14= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11="
		" 12>2.12=");
	choose(fx, AXIS_TEST_MB_C1);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET track = 40 WHERE track = 14");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>1.2= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11="
		" 12>2.12=");
	choose(fx, AXIS_TEST_MB_C1);
	axis_test_db_exec(fx->t->db, TWICE "100" TWICE_OF);
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>1.2= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11="
		" 12>2.12=");
	assert_choice_said(fx, " Nothing says which track this one is: 02 - Lantern Weather.flac.");
}

/*
 * Two discs, each with an "Intro" of one length as its first track: the disc
 * that the files state says which is which, and without it neither is on one,
 * also where an earlier match had them there.
 */
static void
test_choose_discs(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_medium (release_id, position, format, track_count)"
		" SELECT id, 2, 'CD', 8 FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "';"
		"UPDATE meta_music_track t SET medium = 2, position = t.position - 7 FROM meta_music_release r"
		" WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "' AND t.position > 7;"
		"UPDATE meta_music_track t SET title = 'Intro', length_ms = 181000 FROM meta_music_release r WHERE r.id = t.release_id"
		" AND r.mbid = '" AXIS_TEST_MB_C2 "' AND t.position = 1;"
		/* (By their paths the second disc's file comes first.) */
		"UPDATE music_disk_file SET disc = CASE WHEN track > 7 THEN 2 ELSE 1 END, track = CASE WHEN track > 7"
		" THEN track - 7 ELSE track END;"
		"UPDATE music_disk_file SET title = 'Intro', duration_ms = 181000, disc = 3 - disc WHERE track = 1");
	choose(fx, AXIS_TEST_MB_C2);
#define ON_DISCS "SELECT string_agg(substring(lf.rel_path FROM '([0-9]+) - [^/]*$') || '>' || right(r.mbid, 1) || '.' ||" \
	" t.medium || '.' || t.position, ' ' ORDER BY lf.rel_path) FROM music_file f JOIN library_file lf ON lf.id = f.file_id" \
	" JOIN meta_music_track t ON t.id = f.track_id JOIN meta_music_release r ON r.id = t.release_id"
	{
		g_autofree gchar *got = axis_test_db_query(fx->t->db, ON_DISCS);

		g_assert_cmpstr(got, ==, "01>2.2.1 02>2.1.2 03>2.1.3 04>2.1.4 05>2.1.5 06>2.1.6 07>2.1.7 08>2.1.1 09>2.2.2"
			" 10>2.2.3 11>2.2.4 12>2.2.5");
	}
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET disc = NULL");
	choose(fx, AXIS_TEST_MB_C2);
	assert_choice_said(fx, " 10 of its 12 songs in the library are matched to that release's tracks. Nothing says which"
		" track these are: 01 - Copperfen Nights.flac and 08 - Example Bay.flac.");
	{
		g_autofree gchar *got = axis_test_db_query(fx->t->db, ON_DISCS " WHERE lf.rel_path ~ '/0[18] - '");

		g_assert_cmpstr(got, ==, NULL);
	}
}

/*
 * A song that gives its track up gives up its recording too: file 02 says that
 * it is track 3's song now, and file 03 says nothing that fits.
 */
static void
test_choose_gives_up(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET title = 'Qqqq', duration_ms = 9000, track = 77 WHERE track = 3;"
		"UPDATE music_disk_file SET title = 'The Saltmere Road', duration_ms = 183000, track = 3 WHERE track = 2");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>2.3= 03>none 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11="
		" 12>2.12=");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE recording_id IS NULL"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT count(DISTINCT recording_id) FROM music_file"), ==, 11);
}

/*
 * A second copy that is read again after a choice, since a person's tagger
 * wrote its files, and one that is put on the disk after it (@data "new"),
 * are second copies still: no song of the album more, and none is lost.
 */
static void
test_choose_second_copy(Fixture *fx, gconstpointer data)
{
	static const gchar *const again[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-y", "2020", NULL };

	if (!tools(fx))
		return;
	if (data == NULL)
		make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	/* (And two songs of the album that a copy is known by nothing but their
	 * files: one that is on no track, and one that has kept its own.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_file f SET track_id = NULL, recording_id = NULL FROM library_file lf"
		" WHERE lf.id = f.file_id AND lf.rel_path LIKE 'A Folder/%/07 - %';"
		"UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM library_file lf, meta_music_track t"
		" JOIN meta_music_release r ON r.id = t.release_id WHERE lf.id = f.file_id AND r.mbid = '" AXIS_TEST_MB_C1 "'"
		" AND t.position = 8 AND lf.rel_path LIKE 'A Folder/%/08 - %'");
	make_tracks(fx, "Z Folder/Copperfen Nights", again, 1, 12);
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 12);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.rel_path LIKE 'Z Folder/%%'"), ==, 0);
	g_assert_cmpint(n(fx, "SELECT cardinality(second_files) FROM music_disk_unit WHERE code = 'second_copy'"), ==, 12);
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));

	/* An album whose copy was taken for songs of it: its page and its history
	 * say that they are other files of songs that it has. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_file (album_id, file_id, track_id, recording_id, format, came)"
		" SELECT a.id, lf.id, t.id, t.recording_id, 'FLAC', 'identify' FROM music_album a, library_file lf,"
		" meta_music_track t JOIN meta_music_release r ON r.id = t.release_id WHERE lf.rel_path LIKE 'Z Folder/%/01 - %'"
		" AND t.position = 1 AND r.mbid = '" AXIS_TEST_MB_C1 "'");
	choose(fx, AXIS_TEST_MB_C2);
	assert_choice_said(fx, " 12 of its 13 songs in the library are matched to that release's tracks. Another file is on"
		" the track of this one: Z Folder/Copperfen Nights/01 - Copperfen Nights.flac (A Folder/Copperfen Nights/01 -"
		" Copperfen Nights.flac is on the track).");
}

/*
 * The recordings of a second copy's files are changed each at its place, when
 * the songs of the album are: each file is recorded with its own song's.
 */
static void
test_choose_second_order(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u, unnest(u.second_files, u.second_recordings) AS s (file,"
		" recording) JOIN library_file lf ON lf.id = s.file JOIN meta_music_track t ON t.recording_id = s.recording"
		" JOIN meta_music_release r ON r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "'"
		" WHERE lf.rel_path LIKE '%%/' || to_char(t.position, 'FM00') || ' - %%'"), ==, 12);
}

/*
 * The choice dropped, when the release that the songs were matched to before
 * it is no longer listed: they go to that one's tracks all the same, and the
 * album, which is to be got, is not searched for because of it.
 */
static void
test_choose_dropped_gone(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = true");
	assert_counted(fx, "1 12/12");
	/* (A deluxe edition of the same 12 songs.) */
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_track WHERE position > 12;"
		"UPDATE meta_music_release SET track_count = 12");
	choose(fx, AXIS_TEST_MB_C2);
	assert_counted(fx, "2 12/12");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET gone = true WHERE mbid = '" AXIS_TEST_MB_C1 "'");
	choose(fx, NULL);
	assert_songs(fx, ALL_ON("1"));
	assert_counted(fx, "1 12/12");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 1);
}

/*
 * A choice dropped by which some songs fit no track of the release that counts
 * then: they are named, and Get this album is turned off, and said to be, in
 * place of a search for songs that the album has.  One by which none fits is
 * refused, and nothing changes.
 */
static void
test_choose_dropped_nothing(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_track WHERE position > 12;"
		"UPDATE meta_music_release SET track_count = 12; UPDATE music_album SET get_missing = true");
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = 'Another Song ' || chr(64 + t.position)"
		" FROM meta_music_release r WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C1 "'");
	g_assert_false(axis_music_choose_release(fx->music, n(fx, "SELECT id FROM music_album"), 0, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	assert_songs(fx, ALL_ON("2"));
	assert_counted(fx, "2 12/12");

	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = o.title FROM meta_music_track o"
		" WHERE o.release_id <> t.release_id AND o.position = t.position AND t.title LIKE 'Another%' AND t.position < 12");
	choose(fx, NULL);
	assert_songs(fx, "01>1.1= 02>1.2= 03>1.3= 04>1.4= 05>1.5= 06>1.6= 07>1.7= 08>1.8= 09>1.9= 10>1.10= 11>1.11="
		" 12>2.12=");
	assert_counted(fx, "1 11/12");
	assert_choice_said(fx, " The album lacks more songs of that release, so Get this album is off now: Axis does not look"
		" for them until you turn it on. 11 of its 12 songs in the library are matched to that release's tracks. Nothing"
		" says which track this one is: 12 - Last Ferry.flac.");
}

/* A release of more tracks than Axis matches: no song would be on it, so it
 * is not chosen, and it says why. */
static void
test_choose_too_many(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_track (mbid, release_id, medium, position, title, length_ms,"
		" recording_id) SELECT 'abababab-0000-4000-8000-' || lpad(g::text, 12, '0'), r.id, 1, g, 'Filler ' || g, 60000,"
		" (SELECT min(id) FROM meta_music_recording) FROM meta_music_release r, generate_series(16, 201) g"
		" WHERE r.mbid = '" AXIS_TEST_MB_C2 "'");
	(void)not_chosen(fx, AXIS_TEST_MB_C2, -1, AXIS_MUSIC_ERROR_REFUSED, "Axis can't match them to it: it matches at most 200"
		" songs to a release of at most 200 tracks.");
	assert_songs(fx, ALL_ON("1"));
}

/* The deluxe edition's tracks of @where (SQL, of its track t) are other songs. */
static void
other_titles(
	Fixture     *fx,
	const gchar *mbid,
	const gchar *where
){
	g_autofree gchar *sql = g_strdup_printf("UPDATE meta_music_track t SET title = 'Another Song ' || chr(64 + t.position)"
		" FROM meta_music_release r WHERE r.id = t.release_id AND r.mbid = '%s' AND %s", mbid, where);

	axis_test_db_exec(fx->t->db, sql);
}

/*
 * Spec (music): A choice that would leave fewer songs.  It is not made until
 * a person says yes to how many: then the songs that are no track of the
 * release are named and Get this album is turned off, which is said.  The
 * person goes back, and has every song on the release from before.  A choice
 * by which none of the songs would be on the release is refused, but for the
 * release that counts without a choice, so that there is always a way back.
 */
static void
test_choose_fewer(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 songs = 0;

	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = true");
	other_titles(fx, AXIS_TEST_MB_C2, "t.position BETWEEN 6 AND 12");
	g_assert_cmpint(not_chosen(fx, AXIS_TEST_MB_C2, G_MAXINT64, AXIS_MUSIC_ERROR_ASK, " (deluxe edition). The album would"
		" have songs for 5 of its 15 tracks; of the release that counts now it has them for 12 of 12. Nothing says which"
		" track these are: "), ==, 5);
	(void)not_chosen(fx, AXIS_TEST_MB_C2, G_MAXINT64, AXIS_MUSIC_ERROR_ASK, "5 of the album's 12 songs in the library would"
		" be on the tracks of the release of ");
	(void)not_chosen(fx, AXIS_TEST_MB_C2, G_MAXINT64, AXIS_MUSIC_ERROR_ASK, "Get this album would be turned off, so that Axis doesn't"
		" look for the songs that the album would lack. 5 of the album's 12 songs");
	/* (A yes to more songs than it leaves now, or fewer, is none.) */
	(void)not_chosen(fx, AXIS_TEST_MB_C2, 6, AXIS_MUSIC_ERROR_ASK, "5 of the album's 12 songs");
	(void)not_chosen(fx, AXIS_TEST_MB_C2, 4, AXIS_MUSIC_ERROR_ASK, "5 of the album's 12 songs");
	g_assert_true(axis_music_choose_release_asked(fx->music, n(fx, "SELECT id FROM music_album"), n(fx, "SELECT id FROM"
		" meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "'"), 5, &songs, "root", &error));
	g_assert_no_error(error);
	assert_counted(fx, "2 5/15");
	assert_choice_has(fx, " The album lacks more songs of that release, so Get this album is off now: Axis does not look"
		" for them until you turn it on. 5 of its 12 songs in the library are matched to that release's tracks. Nothing"
		" says which track these are: 06 - Tidewater.flac, ");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_album WHERE get_missing"), ==, 0);

	/* Back again, which leaves no fewer, so that nothing is asked. */
	g_assert_true(axis_music_choose_release_asked(fx->music, n(fx, "SELECT id FROM music_album"), 0, G_MAXINT64, &songs,
		"root", &error));
	g_assert_no_error(error);
	assert_songs(fx, ALL_ON("1"));
	assert_counted(fx, "1 12/12");

	/* None at all is refused; a deluxe edition that has every song, and 3
	 * that the album lacks, is chosen without a question, and not got. */
	other_titles(fx, AXIS_TEST_MB_C2, "t.position <= 12");
	(void)not_chosen(fx, AXIS_TEST_MB_C2, 0, AXIS_MUSIC_ERROR_REFUSED, "none of the album's songs");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = o.title FROM meta_music_track o"
		" WHERE o.release_id <> t.release_id AND o.position = t.position AND t.title LIKE 'Another%';"
		"UPDATE music_album SET get_missing = true");
	g_assert_true(axis_music_choose_release_asked(fx->music, n(fx, "SELECT id FROM music_album"), n(fx, "SELECT id FROM"
		" meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "'"), G_MAXINT64, &songs, "root", &error));
	g_assert_no_error(error);
	assert_songs(fx, ALL_ON("2"));
	assert_counted(fx, "2 12/15");

	/* The way back to a release that nothing says the songs are of any more:
	 * the choice can't be dropped, but that release can be chosen. */
	other_titles(fx, AXIS_TEST_MB_C1, "true");
	(void)not_chosen(fx, NULL, 0, AXIS_MUSIC_ERROR_REFUSED, "so the chosen release stays");
	g_assert_cmpint(not_chosen(fx, AXIS_TEST_MB_C1, G_MAXINT64, AXIS_MUSIC_ERROR_ASK, "0 of the album's 12 songs"), ==, 0);
	choose(fx, AXIS_TEST_MB_C1);
	assert_counted(fx, "1 0/12");

	/* An album with no song in the library is got as the release chosen. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file; UPDATE music_album SET get_missing = true");
	choose(fx, AXIS_TEST_MB_C2);
	assert_counted(fx, "2 0/15 due");
}

/*
 * Spec (music): Another version of a song of the chosen release.  A live take
 * whose title credits a guest before it says so, with the studio song's number
 * and length, is on no track of the standard edition; and titles that differ by
 * a remaster and its year, each 4 seconds longer, are the songs.
 */
static void
test_choose_whole_titles(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = t.title || CASE WHEN t.position % 2 = 0"
		" THEN ' (2011 Remaster)' ELSE ' - Remastered 2011' END, length_ms = t.length_ms + 4000 FROM meta_music_release r"
		" WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "'");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));

	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = 'Harbour Clerk feat. Ada Sample (Live)', length_ms ="
		" 186000 FROM meta_music_release r WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "' AND t.position = 13;"
		"UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM library_file lf, meta_music_track t"
		" JOIN meta_music_release r ON r.id = t.release_id WHERE lf.id = f.file_id AND lf.rel_path LIKE '%/05 - %'"
		" AND t.position = 13 AND r.mbid = '" AXIS_TEST_MB_C2 "';"
		"UPDATE music_disk_file SET title = 'Harbour Clerk feat. Ada Sample (Live)', duration_ms = 186000 WHERE track = 5");
	choose(fx, AXIS_TEST_MB_C1);
	assert_songs(fx, "01>1.1= 02>1.2= 03>1.3= 04>1.4= 05>2.13= 06>1.6= 07>1.7= 08>1.8= 09>1.9= 10>1.10= 11>1.11="
		" 12>1.12=");
	assert_choice_has(fx, " Nothing says which track this one is: 05 - Harbour Clerk.flac.");
}

/*
 * Spec (music): A song that its earlier match had as another.  A file that says
 * "Paper Moths" is matched to "Paper Boats", whose recording the deluxe edition
 * has too.  Where that has "Paper Moths" as another track, as long, the file
 * goes there, whatever its number; where it has not, it is on no track of it,
 * and is named with both titles.  A file without a title tag goes by the
 * earlier match, and is named where its name says something else.
 */
static void
test_choose_earlier_match(Fixture *fx, gconstpointer data)
{
	static const gchar named[] = " 11 of its 12 songs in the library are matched to that release's tracks. Nothing says"
		" which track this one is: 09 - Paper Boats.flac (its title is \"Paper Moths\", and its earlier match is"
		" \"Paper Boats\").";

	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	share_recordings(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET title = 'Paper Moths' WHERE track = 9");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>2.2= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>1.9= 10>2.10= 11>2.11="
		" 12>2.12=");
	assert_choice_said(fx, named);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = 'Paper Moths', length_ms = (SELECT duration_ms FROM"
		" music_disk_file WHERE track = 9) FROM meta_music_release r WHERE r.id = t.release_id AND r.mbid = '"
		AXIS_TEST_MB_C2 "' AND t.position = 15");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>2.2= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.15= 10>2.10= 11>2.11="
		" 12>2.12=");
	assert_choice_said(fx, " 12 of its 12 songs in the library are matched to that release's tracks.");
	choose(fx, AXIS_TEST_MB_C1);
	assert_choice_has(fx, " Nothing says which track this one is: 09 - Paper Boats.flac.");
	/* (From the first release, as a person who chooses the edition that has
	 * the song.) */
	axis_test_db_exec(fx->t->db, "UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM library_file"
		" lf, meta_music_track t JOIN meta_music_release r ON r.id = t.release_id WHERE lf.id = f.file_id AND r.mbid = '"
		AXIS_TEST_MB_C1 "' AND t.position = 9 AND lf.rel_path LIKE '%/09 - %'");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>2.2= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.15= 10>2.10= 11>2.11="
		" 12>2.12=");

	/* Without a title tag, by the recording that both editions have. */
	choose(fx, AXIS_TEST_MB_C1);
	axis_test_db_exec(fx->t->db, "UPDATE music_file f SET track_id = t.id, recording_id = t.recording_id FROM library_file"
		" lf, meta_music_track t JOIN meta_music_release r ON r.id = t.release_id WHERE lf.id = f.file_id AND r.mbid = '"
		AXIS_TEST_MB_C1 "' AND t.position = 9 AND lf.rel_path LIKE '%/09 - %';"
		"UPDATE music_disk_file SET title = NULL WHERE track = 9;"
		"UPDATE meta_music_track SET title = 'Qwx Jkv' WHERE position = 9");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	assert_choice_said(fx, " Only an earlier match says the track of this one, in whose tags Axis has read no title:"
		" 09 - Paper Boats.flac.");
}

/*
 * A second copy of an album whose songs are all on no track is recorded with
 * its files, and not looked at again while they are there; when they go, it is
 * recognized again, and its songs become the album's, on the chosen release.
 */
static void
test_choose_copy_of_no_track(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET track_id = NULL, recording_id = NULL");
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 12);
#define COPY_OF_SQL "SELECT count(*) FROM music_disk_unit u, unnest(u.second_files, u.second_recordings) AS s (file, song)" \
	" JOIN library_file z ON z.id = s.file JOIN library_file a ON a.id = -s.song" \
	" WHERE substr(z.rel_path, 2) = substr(a.rel_path, 2) AND a.rel_path LIKE 'A Folder/%%'"
	g_assert_cmpint(n(fx, COPY_OF_SQL), ==, 12);
	{
		AxisMusicIdentifyReport report = identify(fx);

		g_assert_cmpuint(report.looked, ==, 0);
	}
	/* (Duplicates: neither copy holds a song that the other has not.) */
	{
		g_autoptr(GPtrArray) albums = NULL;
		g_autoptr(GError) error = NULL;
		const AxisMusicCopies *copies;
		guint i;

		g_assert_true(axis_music_copies_list(fx->music, 0, &albums, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(albums->len, ==, 1);
		copies = g_ptr_array_index(albums, 0);
		g_assert_cmpuint(copies->copies->len, ==, 2);
		for (i = 0; i < copies->copies->len; i++)
			g_assert_cmpuint(((const AxisMusicCopy *)g_ptr_array_index(copies->copies, i))->lost->len, ==, 0);
		/* (The second one gone, the album has every song, so the switch stays.) */
		g_assert_false(((const AxisMusicCopy *)g_ptr_array_index(copies->copies, 1))->own);
		g_assert_false(((const AxisMusicCopy *)g_ptr_array_index(copies->copies, 1))->switch_off);
	}
	/* Songs that go on a track take the copy's record along, and one that
	 * comes off its track again does too, as its copy says what it says. */
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	g_assert_cmpint(n(fx, COPY_OF_SQL), ==, 0);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u, unnest(u.second_recordings) AS s (song) JOIN music_file f"
		" ON f.recording_id = s.song"), ==, 12);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track SET title = 'Qqqq' WHERE position = 3");
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track SET title = 'The Saltmere Road' WHERE position = 3");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file WHERE recording_id IS NULL"), ==, 1);
	g_assert_cmpint(n(fx, COPY_OF_SQL), ==, 1);
	{
		AxisMusicIdentifyReport report = identify(fx);

		g_assert_cmpuint(report.looked, ==, 0);
	}

	axis_test_db_exec(fx->t->db, "UPDATE music_file SET track_id = NULL, recording_id = NULL;"
		"UPDATE music_disk_unit u SET second_recordings = ARRAY(SELECT -f.file_id FROM unnest(u.second_files) WITH ORDINALITY"
		" AS s (file, place) JOIN library_file z ON z.id = s.file JOIN library_file a ON substr(z.rel_path, 2) ="
		" substr(a.rel_path, 2) AND a.rel_path LIKE 'A Folder/%' JOIN music_file f ON f.file_id = a.id ORDER BY s.place)"
		" WHERE u.code = 'second_copy'");
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	axis_test_db_exec(fx->t->db, "DELETE FROM library_file WHERE rel_path LIKE 'A Folder/%'");
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure -");
	assert_songs(fx, ALL_ON("2"));
}

/* What Duplicates says that only the album's copy in @folder holds; %NULL:
 * that it has no copy of the album to delete. */
static void
assert_lost(
	Fixture     *fx,
	const gchar *folder,
	const gchar *expected
){
	g_autoptr(GPtrArray) albums = NULL;
	g_autoptr(GError) error = NULL;
	const AxisMusicCopies *copies;
	guint i;

	g_assert_true(axis_music_copies_list(fx->music, 0, &albums, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(albums->len, ==, expected != NULL ? 1 : 0);
	if (expected == NULL)
		return;
	copies = g_ptr_array_index(albums, 0);
	for (i = 0; i < copies->copies->len; i++) {
		const AxisMusicCopy *copy = g_ptr_array_index(copies->copies, i);

		if (g_str_has_prefix(copy->folder, folder)) {
			g_autofree gchar *lost = axis_music_names_said(copy->lost, 20);

			g_assert_cmpstr(lost, ==, expected);
			return;
		}
	}
	g_error("no copy is in %s", folder);
}

/*
 * A file is a copy of an album's song on no track only when it is that song by
 * its tags and its length.  Another song of the title, 2 seconds longer, that
 * the chosen release has and the album lacks, becomes the album's: Duplicates
 * does not offer its folder, and once another copy makes it list the album's
 * folders, says that it is lost with that one, and the album's own song on no
 * track with the album's.
 */
static void
test_choose_copy_twin(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *twin = g_strdup_printf("13:%d:%s", tracks[6].seconds + 2, tracks[6].title);

	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = o.title, length_ms = o.length_ms + 2000 FROM"
		" meta_music_track o WHERE t.release_id = o.release_id AND t.position = 13 AND o.position = 7;"
		"UPDATE music_file f SET track_id = NULL, recording_id = NULL FROM library_file lf WHERE lf.id = f.file_id"
		" AND lf.rel_path LIKE 'A Folder/%/07 - %'");
	make_tracks(fx, "Y Folder/Copperfen Nights", plain, 8, 12);
	make_track(fx, "Y Folder/Copperfen Nights", plain, twin);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT t.position FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		" JOIN meta_music_track t ON t.id = f.track_id WHERE lf.rel_path LIKE 'Y Folder/%%'"), ==, 13);
	g_assert_cmpint(n(fx, "SELECT cardinality(second_files) FROM music_disk_unit WHERE path LIKE 'Y Folder/%%'"), ==, 5);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u, unnest(u.second_recordings) AS s (song) WHERE s.song < 0"),
		==, 0);
	assert_lost(fx, "Y Folder", NULL);
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 6);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	assert_lost(fx, "Y Folder", "Low Fen Light");
	assert_lost(fx, "Z Folder", "");
	assert_lost(fx, "A Folder", "Example Bay, Paper Boats, The Ledger, Marrowfield, Last Ferry and Low Fen Light");
}

/*
 * A song that a choice takes off its track (03), or puts on another (09, @data
 * "moved" that one alone), since its file says that it is another song: the
 * second copy's file of the track's own song is no copy of it, and becomes the
 * album's.
 */
static void
test_choose_copy_other_song(Fixture *fx, gconstpointer data)
{
	const gboolean moved = data != NULL;

	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file m SET title = CASE WHEN m.track = 3 THEN 'Qqqq' ELSE 'Paper Moths' END"
		" FROM library_file lf WHERE lf.id = m.file_id AND lf.rel_path ~ '^A Folder/.*/0[39] - ';"
		"UPDATE meta_music_track t SET title = 'Paper Moths', length_ms = o.length_ms FROM meta_music_track o"
		" WHERE t.release_id = o.release_id AND t.position = 15 AND o.position = 9");
	if (moved)
		axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET title = 'The Saltmere Road' WHERE track = 3");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, moved ? "01>2.1= 02>2.2= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.15= 10>2.10= 11>2.11="
		" 12>2.12=" : "01>2.1= 02>2.2= 03>none 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.15= 10>2.10= 11>2.11="
		" 12>2.12=");
	(void)identify(fx);
	(void)identify(fx);
	assert_songs(fx, moved ? "01>2.1= 02>2.2= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.15= 10>2.10= 11>2.11="
		" 12>2.12= 09>2.9=" : "01>2.1= 02>2.2= 03>none 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.15= 10>2.10= 11>2.11="
		" 12>2.12= 03>2.3= 09>2.9=");
	assert_lost(fx, "Z Folder", NULL);
}

/*
 * The chosen edition has song 3 plain, and as track 13 in another version (@data
 * is what its title has more).  The album's file is that version, and its second
 * copy the plain song: the copy does not go along to track 13, but becomes the
 * album's song on track 3, so that Duplicates never offers it as one of which
 * nothing is lost.
 */
static void
test_choose_copy_version(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *put = g_strdup_printf("UPDATE meta_music_track SET title = 'The Saltmere Road%s', length_ms = 184000"
		" WHERE position = 13; UPDATE music_disk_file m SET title = 'The Saltmere Road%s', duration_ms = 184000"
		" FROM library_file lf WHERE lf.id = m.file_id AND lf.rel_path LIKE 'A Folder/%%/03 - %%'", (const gchar *)data,
		(const gchar *)data);

	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	axis_test_db_exec(fx->t->db, put);
	choose(fx, AXIS_TEST_MB_C2);
	(void)identify(fx);
	(void)identify(fx);
	assert_songs(fx, "01>2.1= 02>2.2= 03>2.13= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11="
		" 12>2.12= 03>2.3=");
	assert_lost(fx, "Z Folder", NULL);
}

/*
 * A song on no track, and its copy, whose number is another.  The song goes on
 * one of the two tracks of their title, by its number; nothing says that of the
 * copy, which stays recorded as a copy of the song's file: Duplicates says that
 * its song is lost with it.
 */
static void
test_choose_copy_unsure(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track SET title = 'The Saltmere Road', length_ms = 183000"
		" WHERE position = 13;"
		"UPDATE music_disk_unit u SET second_recordings = ARRAY(SELECT CASE WHEN s.recording = f.recording_id THEN -f.file_id"
		"  ELSE s.recording END FROM unnest(u.second_files, u.second_recordings) WITH ORDINALITY AS s (file, recording, place),"
		"  music_file f JOIN meta_music_track t ON t.id = f.track_id WHERE t.position = 3 ORDER BY s.place)"
		" WHERE u.code = 'second_copy';"
		"UPDATE music_file f SET track_id = NULL, recording_id = NULL FROM meta_music_track t WHERE t.id = f.track_id"
		" AND t.position = 3;"
		"UPDATE music_disk_file m SET track = 40 FROM library_file lf WHERE lf.id = m.file_id"
		" AND lf.rel_path LIKE 'Z Folder/%/03 - %'");
	assert_lost(fx, "Z Folder", "");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	(void)identify(fx);
	assert_unit(fx, "Z Folder/Copperfen Nights", "sure second_copy");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u, unnest(u.second_recordings) AS s (song) WHERE s.song < 0"),
		==, 1);
	assert_lost(fx, "Z Folder", "The Saltmere Road");
}

/*
 * A folder recognized after a choice has another version (@data) of a song that
 * the album has, which is a track of the chosen edition that the album lacks,
 * while recognition takes it for the album's: it is the album's song on that
 * track, and no copy.
 */
static void
test_choose_version_after(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *put = g_strdup_printf("UPDATE meta_music_track SET title = 'The Saltmere Road%s', length_ms = 184000"
		" WHERE position = 13", (const gchar *)data);
	g_autofree gchar *version = g_strdup_printf("3:184:The Saltmere Road%s", (const gchar *)data);

	if (!tools(fx))
		return;
	standard_recognized(fx);
	share_recordings(fx);
	axis_test_db_exec(fx->t->db, put);
	choose(fx, AXIS_TEST_MB_C2);
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 2);
	make_track(fx, "Z Folder/Copperfen Nights", plain, version);
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 4, 12);
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT t.position FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		" JOIN meta_music_track t ON t.id = f.track_id WHERE lf.rel_path LIKE 'Z Folder/%%'"), ==, 13);
	g_assert_cmpint(n(fx, "SELECT cardinality(second_files) FROM music_disk_unit WHERE path LIKE 'Z Folder/%%'"), ==, 11);
	assert_lost(fx, "Z Folder", NULL);
}

/*
 * A folder recognized after a choice.  Its songs that the album lacks go on the
 * chosen release's tracks, though recognition matches the folder to another
 * release; and those that it has are known, one by its title, which only the
 * chosen release has, and one with a misspelt title by the track that recognition
 * matched it to.  Of two songs of one title, the one that is not as long as the
 * album's own, which is on no track, is a song that it lacks; and so is one as
 * long as another such song of the album, whose title is not its own.
 */
static void
test_choose_folder_after(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *wrong = g_strdup_printf("3:%d:The Saltmere Raod", tracks[2].seconds);
	g_autofree gchar *twin = g_strdup_printf("13:%d:%s", tracks[6].seconds + 2, tracks[6].title);

	(void)data;
	if (!tools(fx))
		return;
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file f USING library_file lf WHERE lf.id = f.file_id"
		" AND lf.rel_path LIKE '%/12 - %';"
		/* (Track 4 has another title on the standard edition now.) */
		"UPDATE meta_music_track t SET title = t.title || 's' FROM meta_music_release r WHERE r.id = t.release_id"
		" AND r.mbid = '" AXIS_TEST_MB_C1 "' AND t.position = 4");
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 2);
	make_track(fx, "Z Folder/Copperfen Nights", plain, wrong);
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 4, 12);
	scan(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u JOIN meta_music_release r ON r.id = u.release_id"
		" WHERE r.mbid = '" AXIS_TEST_MB_C1 "' AND u.path LIKE 'Z Folder/%%'"), ==, 1);
	assert_songs(fx, ALL_ON("2"));
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.rel_path LIKE 'Z Folder/%%'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT cardinality(second_files) FROM music_disk_unit WHERE path LIKE 'Z Folder/%%'"), ==, 11);

	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = o.title, length_ms = o.length_ms + 2000 FROM"
		" meta_music_track o WHERE t.release_id = o.release_id AND t.position = 13 AND o.position = 7;"
		"UPDATE music_file f SET track_id = NULL, recording_id = NULL FROM library_file lf WHERE lf.id = f.file_id"
		" AND (lf.rel_path LIKE 'A Folder/%/07 - %' OR lf.rel_path LIKE 'A Folder/%/05 - %');"
		"UPDATE music_disk_file m SET title = 'Unlisted Hum' FROM library_file lf WHERE lf.id = m.file_id"
		" AND lf.rel_path LIKE 'A Folder/%/05 - %'");
	make_tracks(fx, "Y Folder/Copperfen Nights", plain, 5, 11);
	make_track(fx, "Y Folder/Copperfen Nights", plain, twin);
	scan(fx);
	(void)identify(fx);
	{
		g_autofree gchar *got = q(fx, "SELECT string_agg(lf.rel_path || ' ' || t.position, ' ' ORDER BY t.position) FROM music_file f JOIN"
			" library_file lf ON lf.id = f.file_id JOIN meta_music_track t ON t.id = f.track_id"
			" WHERE lf.rel_path LIKE 'Y Folder/%%'");
		g_autofree gchar *want = g_strdup_printf("Y Folder/Copperfen Nights/05 - Harbour Clerk.flac 5"
			" Y Folder/Copperfen Nights/13 - %s.flac 13", tracks[6].title);

		g_assert_cmpstr(got, ==, want);
	}
}

/* (Files that name the deluxe edition.) */
static const gchar *const of_deluxe[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-R", AXIS_TEST_MB_C2, NULL };

/* Track 13 of the deluxe edition is song 3 in another version, whose title has
 * @note more. */
static void
version_of_three(
	Fixture     *fx,
	const gchar *note
){
	g_autofree gchar *put = g_strdup_printf("UPDATE meta_music_track SET title = 'The Saltmere Road%s', length_ms = 184000"
		" WHERE position = 13; UPDATE meta_music_recording c SET title = t.title FROM meta_music_track t"
		" WHERE t.recording_id = c.id AND t.position = 13", note);

	axis_test_db_exec(fx->t->db, put);
}

/*
 * The release that the album is matched to already is chosen.  Its file 13 is
 * titled without the note of its track, as song 3, which the album has not, or
 * with a harmless note instead (@data: the one, "|" and the other): no song goes
 * on another track, and never file 13 on song 3's.  It is on none, and the history
 * names it with both tracks, and nothing else.
 */
static void
test_choose_note_dropped(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) notes = g_strsplit(data, "|", 2);
	g_autofree gchar *put = g_strdup_printf("UPDATE music_disk_file SET title = 'The Saltmere Road%s', duration_ms = 184000"
		" WHERE track = 13", notes[1]);
	g_autofree gchar *said = g_strdup_printf(" 13 of its 14 songs in the library are matched to that release's tracks."
		" Nothing says which track this one is: 13 - Copperfen Morning.flac (its title is that of track 3, \"The Saltmere"
		" Road\", and its number that of track 13, \"The Saltmere Road%s\").", notes[0]);

	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, of_deluxe, 1, 2);
	make_tracks(fx, ALBUM_DIR, of_deluxe, 4, 15);
	scan(fx);
	(void)identify(fx);
	assert_songs(fx, "01>2.1= 02>2.2= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11= 12>2.12= 13>2.13="
		" 14>2.14= 15>2.15=");
	version_of_three(fx, notes[0]);
	axis_test_db_exec(fx->t->db, put);
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>2.2= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11= 12>2.12= 13>none"
		" 14>2.14= 15>2.15=");
	assert_choice_said(fx, said);
}

/* Track 5 of the standard edition is the deluxe one's 13, the same recording;
 * and that has no song of the standard's old track 5 any more. */
static void
five_is_thirteen(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET title = o.title, length_ms = o.length_ms,"
		" recording_id = o.recording_id FROM meta_music_track o, meta_music_release r, meta_music_release q"
		" WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C1 "' AND q.id = o.release_id"
		" AND q.mbid = '" AXIS_TEST_MB_C2 "' AND t.position = 5 AND o.position = 13;"
		"UPDATE meta_music_track t SET title = 'Harbour Clerk' FROM meta_music_release q WHERE q.id = t.release_id"
		" AND q.mbid = '" AXIS_TEST_MB_C2 "' AND t.position = 5");
}

/*
 * The album is on the deluxe edition, whose track 13 is another version (@data)
 * of song 3, which the album has not.  File 13 is titled without the note.  The
 * standard edition, which has that recording as its track 5, is chosen: the
 * number in the file is no track's there, and what is left against the title is
 * the earlier match.  The song is not put on track 3, but on none, and named with
 * both tracks.
 */
static void
test_choose_renumbered(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = g_strdup_printf("13 - Copperfen Morning.flac (its title is that of track 3, \"The Saltmere"
		" Road\", and its earlier match that of track 5, \"The Saltmere Road%s\")", (const gchar *)data);

	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, of_deluxe, 1, 2);
	make_tracks(fx, ALBUM_DIR, of_deluxe, 4, 15);
	scan(fx);
	(void)identify(fx);
	version_of_three(fx, data);
	five_is_thirteen(fx);
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_file SET title = 'The Saltmere Road', duration_ms = 184000"
		" WHERE track = 13");
	choose(fx, AXIS_TEST_MB_C1);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN meta_music_track t ON t.id = f.track_id"
		" JOIN library_file lf ON lf.id = f.file_id WHERE lf.rel_path LIKE '%%/13 - %%' AND t.position <> 13"), ==, 0);
	assert_choice_has(fx, said);
}

/*
 * The album has every song of the chosen standard edition but 5, another version
 * (@data) of song 3.  A folder of the deluxe edition recognized later has that
 * one, as its number 13 and titled without the note, and no song 3: it is no copy
 * of song 3, and Duplicates does not offer to delete the only file of it.
 */
static void
test_choose_renumbered_after(Fixture *fx, gconstpointer data)
{
	if (!tools(fx))
		return;
	standard_recognized(fx);
	share_recordings(fx);
	version_of_three(fx, data);
	five_is_thirteen(fx);
	choose(fx, AXIS_TEST_MB_C1);
	make_tracks(fx, "Y Folder/Copperfen Nights", of_deluxe, 1, 2);
	make_tracks(fx, "Y Folder/Copperfen Nights", of_deluxe, 4, 4);
	make_tracks(fx, "Y Folder/Copperfen Nights", of_deluxe, 6, 12);
	make_track(fx, "Y Folder/Copperfen Nights", of_deluxe, "13:184:The Saltmere Road");
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file f JOIN library_file lf ON lf.id = f.file_id"
		" WHERE lf.rel_path LIKE 'Y Folder/%%/13 - %%'"), ==, 1);
	g_assert_cmpint(n(fx, "SELECT cardinality(second_files) FROM music_disk_unit WHERE path LIKE 'Y Folder/%%'"), ==, 10);
	assert_lost(fx, "Y Folder", NULL);
}

/*
 * The album has every song of the chosen edition but 13, another version (@data)
 * of song 3.  A folder recognized later has that one, titled without the note,
 * and no song 3: it is the album's song on track 13, and Duplicates does not
 * offer to delete the only file of it.
 */
static void
test_choose_note_dropped_after(Fixture *fx, gconstpointer data)
{
	if (!tools(fx))
		return;
	standard_recognized(fx);
	share_recordings(fx);
	version_of_three(fx, data);
	make_tracks(fx, "A Folder/Copperfen Nights", plain, 14, 15);
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	choose(fx, AXIS_TEST_MB_C2);
	make_tracks(fx, "Y Folder/Copperfen Nights", of_deluxe, 1, 2);
	make_tracks(fx, "Y Folder/Copperfen Nights", of_deluxe, 4, 12);
	make_track(fx, "Y Folder/Copperfen Nights", of_deluxe, "13:184:The Saltmere Road");
	make_tracks(fx, "Y Folder/Copperfen Nights", of_deluxe, 14, 15);
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	assert_songs(fx, "01>2.1= 02>2.2= 03>2.3= 04>2.4= 05>2.5= 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11="
		" 12>2.12= 14>2.14= 15>2.15= 13>2.13=");
	g_assert_cmpint(n(fx, "SELECT cardinality(second_files) FROM music_disk_unit WHERE path LIKE 'Y Folder/%%'"), ==, 13);
	assert_lost(fx, "Y Folder", NULL);
}

/*
 * As test_choose_copy_version(), but the album's file is the plain song, whose
 * recording both editions have, so that the choice does not move it, and its
 * second copy is the other version (@data), which the chosen edition alone has.
 * The copy is one of track 13 from the choice on: Duplicates says at once that
 * it is lost with it, and it becomes the album's song.
 */
static void
test_choose_copy_song_stays(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *put = g_strdup_printf("UPDATE music_disk_file m SET title = 'The Saltmere Road%s', duration_ms = 184000"
		" FROM library_file lf WHERE lf.id = m.file_id AND lf.rel_path LIKE 'Z Folder/%%/03 - %%'", (const gchar *)data);
	g_autofree gchar *lost = g_strdup_printf("The Saltmere Road%s", (const gchar *)data);

	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	share_recordings(fx);
	version_of_three(fx, data);
	axis_test_db_exec(fx->t->db, put);
	assert_lost(fx, "Z Folder", "");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	assert_lost(fx, "Z Folder", lost);
	(void)identify(fx);
	(void)identify(fx);
	assert_songs(fx, ALL_ON("2") " 03>2.13=");
	assert_lost(fx, "Z Folder", NULL);
}

/*
 * Every song of the album is on its track of the chosen edition already, so that
 * choosing it again changes none; but the tags of a second copy's file, corrected
 * and scanned since, say now that it is another version (@data) of song 3, which
 * that edition has as track 13: it is a copy of that from then on.
 */
static void
test_choose_copy_corrected(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *put = g_strdup_printf("UPDATE music_disk_file m SET title = 'The Saltmere Road%s', duration_ms = 184000"
		" FROM library_file lf WHERE lf.id = m.file_id AND lf.rel_path LIKE 'Z Folder/%%/03 - %%'", (const gchar *)data);
	g_autofree gchar *lost = g_strdup_printf("The Saltmere Road%s", (const gchar *)data);

	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	share_recordings(fx);
	version_of_three(fx, data);
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	assert_lost(fx, "Z Folder", "");
	axis_test_db_exec(fx->t->db, put);
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, ALL_ON("2"));
	assert_lost(fx, "Z Folder", lost);
}

/*
 * Songs 3 and 5 say one title and nothing that tells them apart, so that neither
 * is on the one track of it; the second copy of 3 has that track's number too.
 * The copy goes along with song 3, its file being one song with it, and is not
 * recorded a second time as that track's.  Song 9 has the recording that 3 was
 * of now, by which the copy is still known as the album's.
 */
static void
test_choose_copy_once(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "Z Folder/Copperfen Nights", plain, 1, 12);
	standard_recognized(fx);
	choose(fx, AXIS_TEST_MB_C2);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_track t SET recording_id = o.recording_id FROM meta_music_track o,"
		" meta_music_release r WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "' AND o.release_id = r.id"
		" AND t.position IN (3, 9) AND o.position = 12 - t.position;"
		"UPDATE meta_music_track SET title = 'Interlude', length_ms = 181000 WHERE position = 3;"
		"UPDATE music_disk_file m SET title = 'Interlude', track = CASE WHEN lf.rel_path LIKE 'Z %' THEN 3 ELSE 40 + m.track END,"
		" duration_ms = CASE m.track WHEN 3 THEN 180000 ELSE 182000 END FROM library_file lf WHERE lf.id = m.file_id"
		" AND (lf.rel_path LIKE '%/03 - %' OR lf.rel_path LIKE 'A Folder/%/05 - %')");
	choose(fx, AXIS_TEST_MB_C2);
	assert_songs(fx, "01>2.1= 02>2.2= 03>none 04>2.4= 05>none 06>2.6= 07>2.7= 08>2.8= 09>2.9= 10>2.10= 11>2.11= 12>2.12=");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u, unnest(u.second_files, u.second_recordings)"
		" AS s (file, song) JOIN library_file z ON z.id = s.file JOIN music_file f ON f.recording_id = s.song"
		" JOIN library_file a ON a.id = f.file_id WHERE z.rel_path LIKE 'Z Folder/%%/03 - %%'"
		" AND a.rel_path LIKE 'A Folder/%%/09 - %%'"), ==, 1);
}

/*
 * The album's "Almanac" is on a track of the deluxe edition, while a person chose
 * the standard one, which has no such song.  MusicBrainz has had another recording
 * on that track since.  A folder recognized later has the same song: by the tags
 * of the two files it is a copy of the album's, and no song of its own.
 */
static void
test_choose_copy_other_release(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, "A Folder/Copperfen Nights", of_deluxe, 1, 15);
	scan(fx);
	(void)identify(fx);
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_music_fetch_releases(fx->music, n(fx, "SELECT title_id FROM music_album"), NULL, &error));
		g_assert_no_error(error);
	}
	choose(fx, AXIS_TEST_MB_C1);
	assert_songs(fx, ALL_ON("1") " 13>2.13= 14>2.14= 15>2.15=");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_recording (mbid, title, length_ms) SELECT"
		" 'dddddddd-0000-4000-8000-000000000015', title, length_ms FROM meta_music_track WHERE position = 15;"
		"UPDATE meta_music_track SET recording_id = (SELECT id FROM meta_music_recording"
		" WHERE mbid = 'dddddddd-0000-4000-8000-000000000015') WHERE position = 15");
	make_tracks(fx, "Y Folder/Copperfen Nights", of_deluxe, 1, 15);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, "Y Folder/Copperfen Nights", "sure second_copy");
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_file"), ==, 15);
	g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_unit u, unnest(u.second_files, u.second_recordings) AS s (file, song)"
		" JOIN library_file z ON z.id = s.file JOIN music_file f ON f.recording_id = s.song JOIN library_file a"
		" ON a.id = f.file_id WHERE z.rel_path LIKE 'Y Folder/%%/15 - %%' AND a.rel_path LIKE 'A Folder/%%/15 - %%'"), ==, 1);
}

/* ── What Fix tags writes (8.6, R6) ─────────────────────────────── */

/* The song @number of ALBUM_DIR as a run of Fix tags leaves it: a new file
 * with a new date, renamed over the old one, its row of the index updated,
 * and, with @tell, recognition told in the same transaction, which is taken
 * back with @back.  Whether the folder's stamp was written anew. */
static gboolean
write_song(
	Fixture  *fx,
	guint     number,
	gboolean  tell,
	gboolean  back
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisMediaInfo) info = NULL;
	g_autofree gchar *id = q(fx, "SELECT f.id FROM library_file f JOIN music_disk_file m ON m.file_id = f.id"
		" WHERE m.track = %u", number);
	g_autofree gchar *rel = q(fx, "SELECT rel_path FROM library_file WHERE id = %s", id);
	g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);
	g_autofree gchar *temp = g_strdup_printf("%s.new", path);
	g_autofree gchar *said = NULL;
	g_autofree gchar *sql = NULL;
	AxisMusicTagFields fields;
	AxisMusicTagOptions options;
	AxisMusicDiskFile was;
	AxisDbConn *conn;
	struct stat st;
	gchar *sum = NULL;
	gchar *why = NULL;
	gboolean kept = FALSE;
	gint source = open(path, O_RDONLY | O_CLOEXEC);
	gint out = open(temp, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);

	g_assert_cmpint(source, >=, 0);
	g_assert_cmpint(out, >=, 0);
	memset(&fields, 0, sizeof(fields));
	memset(&options, 0, sizeof(options));
	fields.date = g_strdup_printf("2019-04-%02u", number);
	if (!axis_music_tag_write(&options, &fields, source, out, &st, &sum, &why))
		g_error("not written: %s", why);
	g_free(sum);
	axis_music_tag_fields_clear(&fields);
	was.id = g_ascii_strtoll(id, NULL, 10);
	was.size = n(fx, "SELECT size FROM library_file WHERE id = %s", id);
	was.inode = n(fx, "SELECT inode FROM library_file WHERE id = %s", id);
	was.mtime_sec = n(fx, "SELECT mtime_sec FROM library_file WHERE id = %s", id);
	was.mtime_nsec = n(fx, "SELECT mtime_nsec FROM library_file WHERE id = %s", id);
	g_assert_cmpint(rename(temp, path), ==, 0);
	g_assert_cmpint(fstat(out, &st), ==, 0);
	g_assert_true(axis_probe_inspect_fd(fx->probe, out, st.st_size, &info, &error));
	g_assert_no_error(error);
	close(source);
	close(out);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	sql = g_strdup_printf("UPDATE library_file SET size = %" G_GINT64_FORMAT ", inode = %" G_GINT64_FORMAT
		", mtime_sec = %" G_GINT64_FORMAT ", mtime_nsec = %ld, ctime_sec = %" G_GINT64_FORMAT ", ctime_nsec = %ld,"
		" changed = true, content_changed_at = now() WHERE id = %s", (gint64)st.st_size, (gint64)st.st_ino,
		(gint64)st.st_mtim.tv_sec, (glong)st.st_mtim.tv_nsec, (gint64)st.st_ctim.tv_sec, (glong)st.st_ctim.tv_nsec, id);
	g_assert_true(axis_db_conn_exec(conn, sql, 0, NULL, NULL, &error));
	if (tell)
		g_assert_true(axis_music_disk_written(conn, &was, info, &kept, &error));
	g_assert_no_error(error);
	if (back)
		axis_db_conn_rollback(conn, NULL);
	else
		g_assert_true(axis_db_conn_commit(conn, &error));
	axis_db_pool_release(fx->t->pool, conn);
	said = q(fx, "SELECT coalesce(m.date, '-') || ' ' || (m.size = f.size AND m.inode = f.inode AND m.mtime_sec ="
		" f.mtime_sec AND m.mtime_nsec = f.mtime_nsec) FROM music_disk_file m JOIN library_file f ON f.id = m.file_id"
		" WHERE f.id = %s", id);
	if (tell && !back) {
		g_autofree gchar *want = g_strdup_printf("2019-04-%02u true", number);

		g_assert_cmpstr(said, ==, want);
	} else {
		g_assert_false(g_str_has_prefix(said, "2019-04"));
	}
	return kept;
}

/* A scan, then recognition: how many folders it read. */
static guint
read_after_scan(Fixture *fx)
{
	AxisMusicIdentifyReport report;

	scan(fx);
	report = identify(fx);
	g_assert_cmpuint(report.grouped, ==, 1);
	assert_unit(fx, ALBUM_DIR, "sure -");
	return report.read;
}

/*
 * (Task 8.6, R6.)  Songs that Axis wrote, with recognition told in the
 * transaction that records them: the next scan and run read no file, match
 * no folder and ask MusicBrainz nothing, and the folder is as it was.  Not
 * told, taken back, or with another song changed by a program meanwhile, the
 * folder is looked at again.
 */
static void
test_fix_stamp_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *other = NULL;
	struct timespec times[2] = { { 0, UTIME_OMIT }, { 1500000000, 5 } };
	guint asked;

	(void)data;
	if (!tools(fx))
		return;
	/* (One of the discs' folders is its album's.) */
	make_tracks(fx, ALBUM_DIR "/CD1", with_release, 1, 6);
	make_tracks(fx, ALBUM_DIR "/CD2", with_release, 7, 12);
	scan(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");
	/* (A run with nothing to look at records how the release was chosen, for
	 * which it asks once.) */
	(void)identify(fx);
#define UNIT_NOW "SELECT to_jsonb(u) - 'stamp' FROM music_disk_unit u WHERE path = '" ALBUM_DIR "'"
	before = q(fx, UNIT_NOW);
	asked = axis_test_musicbrainz_requests(fx->mb);

	/* Two songs, one transaction each. */
	g_assert_true(write_song(fx, 3, TRUE, FALSE));
	g_assert_true(write_song(fx, 9, TRUE, FALSE));
	g_assert_cmpuint(read_after_scan(fx), ==, 0);
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), ==, asked);
	after = q(fx, UNIT_NOW);
	g_assert_cmpstr(after, ==, before);

	/* Not told: looked at again, as for any program's change. */
	g_assert_false(write_song(fx, 4, FALSE, FALSE));
	g_assert_cmpuint(read_after_scan(fx), ==, 1);

	/* Told, but the record was taken back: looked at again. */
	g_assert_true(write_song(fx, 5, TRUE, TRUE));
	g_assert_cmpuint(read_after_scan(fx), ==, 1);

	/* Another program changed a song, which a scan has and recognition not
	 * yet: Axis's song does not hide it. */
	other = q(fx, "SELECT '%s/' || f.rel_path FROM library_file f JOIN music_disk_file m ON m.file_id = f.id"
		" WHERE m.track = 7", fx->music_dir);
	g_assert_cmpint(utimensat(AT_FDCWD, other, times, 0), ==, 0);
	scan(fx);
	g_assert_false(write_song(fx, 6, TRUE, FALSE));
	g_assert_cmpuint(read_after_scan(fx), ==, 1);

	/* A song in no folder that recognition reads. */
	axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET file_ids = '{}'");
	{
		g_autoptr(GError) error = NULL;
		AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
		AxisMusicDiskFile was = { n(fx, "SELECT min(id) FROM library_file"), 1, 1, 1, 1 };
		AxisMediaInfo *none = NULL;
		gboolean kept = TRUE;

		g_assert_true(axis_music_disk_written(conn, &was, none, &kept, &error));
		g_assert_no_error(error);
		g_assert_false(kept);
		axis_db_pool_release(fx->t->pool, conn);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file WHERE NOT ok"), ==, 0);
	}
#undef UNIT_NOW
}

/* Recognition, in another connection: it marks the folder to be looked at, and
 * commits once the writer waits for the folder's row. */
typedef struct
{
	Fixture     *fx;
	GAsyncQueue *marked;	/* given something once the row is marked */
	gboolean     waited;	/* the writer waited for it */
} Marker;

static gpointer
mark_pending(gpointer data)
{
	Marker *marker = data;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(marker->fx->t->pool, &error);
	guint i;

	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "UPDATE music_disk_unit SET state = 'pending'", 0, NULL, NULL, &error));
	g_assert_no_error(error);
	g_async_queue_push(marker->marked, marker);
	for (i = 0; !marker->waited && i < 1000; i++) {
		g_autoptr(AxisDbResult) waits = NULL;

		g_assert_true(axis_db_conn_exec(conn, "SELECT 1 FROM pg_locks WHERE NOT granted AND locktype = 'transactionid'"
			" AND transactionid::text = pg_current_xact_id()::xid::text", 0, NULL, &waits, &error));
		g_assert_no_error(error);
		marker->waited = axis_db_result_get_n_rows(waits) > 0;
		if (!marker->waited)
			g_usleep(10000);
	}
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(marker->fx->t->pool, conn);
	return NULL;
}

/*
 * (Task 8.6, R6; the review's M3 and L5.)  A folder that recognition is still
 * to read, or is reading, keeps its old stamp when Axis writes a song in it:
 * recognition may store what it read of the file before, over what Axis
 * recorded, and only another look at the folder puts that right.  Also when
 * recognition marks the folder at the same moment, since the folder's row is
 * locked before it is looked at.
 */
static void
test_fix_stamp_reading(Fixture *fx, gconstpointer data)
{
	static const gchar *const marks[] = {
		/* A scan found it changed: its files are to be read, or being read. */
		"UPDATE music_disk_unit SET state = 'pending', files_read = false",
		/* Read, and still to be matched. */
		"UPDATE music_disk_unit SET state = 'pending'",
		/* Matched, with a file that is to be read again. */
		"UPDATE music_disk_unit SET files_read = false"
	};
	Marker marker = { fx, NULL, FALSE };
	GThread *thread;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	make_tracks(fx, ALBUM_DIR, with_release, 1, 12);
	scan(fx);
	(void)identify(fx);
	(void)identify(fx);
	assert_unit(fx, ALBUM_DIR, "sure -");

	for (i = 0; i < G_N_ELEMENTS(marks); i++) {
		axis_test_db_exec(fx->t->db, "DROP TABLE IF EXISTS read_before");
		axis_test_db_exec(fx->t->db, "CREATE TABLE read_before AS SELECT * FROM music_disk_file");
		axis_test_db_exec(fx->t->db, marks[i]);
		g_test_message("%s", marks[i]);
		g_assert_false(write_song(fx, 3 + i, TRUE, FALSE));
		/* Recognition then stores what it read of the song before that, and
		 * ends its look at the folder. */
		axis_test_db_exec(fx->t->db, "UPDATE music_disk_file m SET size = o.size, inode = o.inode,"
			" mtime_sec = o.mtime_sec, mtime_nsec = o.mtime_nsec, date = o.date FROM read_before o"
			" WHERE o.file_id = m.file_id");
		axis_test_db_exec(fx->t->db, "UPDATE music_disk_unit SET files_read = true, state = 'sure'");
		/* The next scan's look reads the song that is there. */
		g_assert_cmpuint(read_after_scan(fx), ==, 1);
		g_assert_cmpint(n(fx, "SELECT count(*) FROM music_disk_file m JOIN library_file f ON f.id = m.file_id"
			" WHERE m.size = f.size AND m.inode = f.inode AND m.mtime_nsec = f.mtime_nsec"), ==, 12);
	}

	/* At the same moment. */
	marker.marked = g_async_queue_new();
	thread = g_thread_new("mark", mark_pending, &marker);
	(void)g_async_queue_pop(marker.marked);
	g_assert_false(write_song(fx, 8, TRUE, FALSE));
	(void)g_thread_join(thread);
	g_async_queue_unref(marker.marked);
	g_assert_true(marker.waited);
	g_assert_cmpuint(read_after_scan(fx), ==, 1);
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);
	AXIS_TEST_ADD_DB_CASE("/music/fix/stamp-kept", Fixture, NULL, test_fix_stamp_kept);
	AXIS_TEST_ADD_DB_CASE("/music/fix/stamp-reading", Fixture, NULL, test_fix_stamp_reading);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-id", Fixture, NULL, test_release_id);
	AXIS_TEST_ADD_DB_CASE("/music/identify/nothing-written", Fixture, NULL, test_nothing_written);
	AXIS_TEST_ADD_DB_CASE("/music/identify/switch-off", Fixture, NULL, test_switch_off);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/matches-songs", Fixture, NULL, test_choose_matches_songs);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/only-by-a-person", Fixture, NULL, test_choose_only_by_a_person);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/by-name", Fixture, NULL, test_choose_by_name);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/song-on-no-track", Fixture, NULL, test_choose_song_on_no_track);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/other-songs", Fixture, NULL, test_choose_other_songs);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/by-recording", Fixture, NULL, test_choose_by_recording);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/recording-twice", Fixture, NULL, test_choose_recording_twice);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/discs", Fixture, NULL, test_choose_discs);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/gives-up", Fixture, NULL, test_choose_gives_up);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/second-copy", Fixture, NULL, test_choose_second_copy);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/second-copy-new", Fixture, "new", test_choose_second_copy);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/second-copy-order", Fixture, NULL, test_choose_second_order);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/dropped-gone", Fixture, NULL, test_choose_dropped_gone);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/dropped-fits-nothing", Fixture, NULL, test_choose_dropped_nothing);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/too-many", Fixture, NULL, test_choose_too_many);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/fewer", Fixture, NULL, test_choose_fewer);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/whole-titles", Fixture, NULL, test_choose_whole_titles);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/earlier-match", Fixture, NULL, test_choose_earlier_match);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-of-no-track", Fixture, NULL, test_choose_copy_of_no_track);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-twin", Fixture, NULL, test_choose_copy_twin);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-other-song", Fixture, NULL, test_choose_copy_other_song);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-moved-song", Fixture, "moved", test_choose_copy_other_song);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-guest", Fixture, " (feat. Ann Example)", test_choose_copy_version);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-remaster", Fixture, " (2011 Remaster)", test_choose_copy_version);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-unsure", Fixture, NULL, test_choose_copy_unsure);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/note-dropped", Fixture, " (Explicit)|", test_choose_note_dropped);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/note-swapped", Fixture, " (Live)| (2011 Remaster)", test_choose_note_dropped);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/renumbered", Fixture, " (Explicit)", test_choose_renumbered);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/renumbered-after", Fixture, " (Explicit)", test_choose_renumbered_after);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-corrected", Fixture, " (feat. Ann Example)",
		test_choose_copy_corrected);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-once", Fixture, NULL, test_choose_copy_once);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/note-dropped-after", Fixture, " (Explicit)", test_choose_note_dropped_after);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-song-stays", Fixture, " (feat. Ann Example)",
		test_choose_copy_song_stays);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/copy-other-release", Fixture, NULL, test_choose_copy_other_release);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/folder-after", Fixture, NULL, test_choose_folder_after);
	AXIS_TEST_ADD_DB_CASE("/music/choose-release/folder-after-guest", Fixture, " (feat. Ann Example)",
		test_choose_version_after);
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
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/busy-scattered", Fixture, NULL, test_busy_scattered);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/busy-to-the-end", Fixture, NULL, test_busy_to_the_end);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/timeouts-between-busy", Fixture, NULL, test_timeouts_between_busy);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/handshake-too-slow", Fixture, STALLED, test_handshake_too_slow);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/connection-refused", Fixture, STALLED, test_connection_refused);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/counts-of-a-timeout", Fixture, NULL, test_counts_of_a_timeout);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/run-end-between-requests", Fixture, NULL,
		test_run_end_between_requests);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/busy-releases-job", Fixture, NULL, test_busy_releases_job);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/slow-down-mid-run", Fixture, NULL, test_slow_down_mid_run);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/slow-down-to-the-end", Fixture, NULL, test_slow_down_to_the_end);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/run-end-during-request", Fixture, NULL, test_run_end_during_request);
	AXIS_TEST_ADD_DB_CASE("/music/identify/pace/failed-order", Fixture, NULL, test_failed_order);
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
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/hand-entered", Fixture, NULL, test_lengths_hand_entered);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/twelve-or-thirty", Fixture, NULL, test_lengths_twelve_or_thirty);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/twelve-or-thirty-untotalled", Fixture, "untotalled",
		test_lengths_twelve_or_thirty);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/tagged-alike", Fixture, NULL, test_lengths_tagged_alike);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/other-edition", Fixture, NULL, test_lengths_other_edition);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/other-edition-reissue", Fixture, "reissue",
		test_lengths_other_edition);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/other-edition-reissue-id-only", Fixture, "reissue-id-only",
		test_lengths_other_edition);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/other-edition-part", Fixture, "part", test_lengths_other_edition);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/edition-extra", Fixture, NULL, test_lengths_edition_extra);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/edition-extra-later", Fixture, "later", test_lengths_edition_extra);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/edition-none", Fixture, NULL, test_lengths_edition_none);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/edition-tags-group", Fixture, "group", test_lengths_edition_tags);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/edition-tags-group-edition", Fixture, "group-edition",
		test_lengths_edition_tags);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/edition-tags-album", Fixture, "album", test_lengths_edition_tags);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/edition-copy", Fixture, NULL, test_lengths_edition_copy);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/whole-seconds", Fixture, NULL, test_lengths_whole_seconds);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/outlier-one", Fixture, "one", test_lengths_outliers);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/outlier-two", Fixture, "two", test_lengths_outliers);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/outlier-three", Fixture, "three", test_lengths_outliers);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/outlier-title", Fixture, "title", test_lengths_outliers);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/three-files", Fixture, NULL, test_lengths_three_files);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/no-numbers", Fixture, NULL, test_lengths_no_numbers);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/outlier-unnumbered", Fixture, NULL, test_lengths_outlier_unnumbered);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/migration", Fixture, NULL, test_lengths_migration);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/recording-stale", Fixture, NULL, test_lengths_recording_stale);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/recording-migration", Fixture, NULL,
		test_lengths_recording_migration);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/far-one-file", Fixture, "one", test_lengths_far_wording);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/far-two-files", Fixture, "two", test_lengths_far_wording);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/title-close", Fixture, "one", test_lengths_title_close);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/title-close-four", Fixture, "four", test_lengths_title_close);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/title-sign", Fixture, NULL, test_lengths_title_sign);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/title-far", Fixture, NULL, test_lengths_title_far);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/titles-migration", Fixture, NULL, test_lengths_titles_migration);
	AXIS_TEST_ADD_DB_CASE("/music/identify/lengths/editions-migration", Fixture, NULL, test_lengths_editions_migration);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/edition", Fixture, &second_edition, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/artist", Fixture, &second_artist, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/noise", Fixture, &second_noise, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/full-stops", Fixture, &second_stops, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/cut-off", Fixture, &second_cut, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/cut-off-only", Fixture, &second_cut_only, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/self-titled", Fixture, &second_self_titled, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/spelling", Fixture, &second_spelling, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/none", Fixture, &second_none, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/none-untagged", Fixture, &second_none_untagged, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/other-tracks", Fixture, &second_other_tracks, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/other-album", Fixture, &second_other_album, test_second_tries);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/kind-ep", Fixture, "Harbour Lights EP", test_second_kind);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/kind-remastered-single", Fixture, "Harbour Lights (Remastered Single)",
		test_second_kind);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/kind-ep-edition", Fixture, "Harbour Lights EP (Deluxe Edition)",
		test_second_kind);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/kind-single", Fixture, "Harbour Lights (Single)", test_second_kind);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/not-starved", Fixture, NULL, test_second_not_starved);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/each-its-own", Fixture, NULL, test_second_each_its_own);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/bootleg-beside-official", Fixture, NULL, test_second_bootleg_beside);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/bootleg-or-video", Fixture, NULL, test_second_bootleg_video);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/one-word", Fixture, NULL, test_second_one_word);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/abbreviation", Fixture, NULL, test_second_abbreviation);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/run-end", Fixture, NULL, test_second_run_end);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/bootleg", Fixture, NULL, test_second_bootleg);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/bootleg-release-id", Fixture, "id", test_second_bootleg);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/migration", Fixture, NULL, test_second_migration);
	AXIS_TEST_ADD_DB_CASE("/music/identify/second/migration-among", Fixture,
		"data/migrations/20261228073714_music_recognize_among_artist.sql", test_second_migration);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/title", Fixture, among_title, test_among);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/artist", Fixture, among_artist, test_among);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/open", Fixture, among_open, test_among);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/several", Fixture, among_several, test_among);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/unknown-artist", Fixture, among_unknown, test_among);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/witness", Fixture, among_witness, test_among);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/hopeless", Fixture, among_hopeless, test_among);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/after", Fixture, NULL, test_among_after);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/no-second-copy", Fixture, NULL, test_among_no_second_copy);
	AXIS_TEST_ADD_DB_CASE("/music/identify/among/run-end", Fixture, NULL, test_among_run_end);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/named-and-stray", Fixture, "named-and-stray", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/stray-only", Fixture, "stray-only", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/most", Fixture, "most", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/two-named", Fixture, "two-named", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/another-name", Fixture, "another-name", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/top", Fixture, "top", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/folder/mixed", Fixture, "mixed", test_album_folder_choice);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-id", Fixture, NULL, test_release_how_id);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-id-mixed", Fixture, "mixed", test_release_how_id);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-only-fit", Fixture, NULL, test_release_how_only_fit);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-only-fit-total", Fixture, "total", test_release_how_only_fit);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-only-fit-discs", Fixture, "discs", test_release_how_only_fit);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-only-fit-not-whole", Fixture, "not-whole",
		test_release_how_only_fit);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-only-fit-unheard", Fixture, "unheard",
		test_release_how_only_fit);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-best-fit", Fixture, NULL, test_release_how_best_fit);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-best-fit-edition", Fixture, "edition",
		test_release_how_best_fit);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-other-today", Fixture, NULL, test_release_how_other_today);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-other-today-tagged", Fixture, "tagged",
		test_release_how_other_today);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-outlier", Fixture, NULL, test_release_how_outlier);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-outlier-four-seconds", Fixture, "four-seconds",
		test_release_how_outlier);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-outlier-title", Fixture, "title", test_release_how_outlier);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-fits", Fixture, NULL, test_release_fits);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-fits-year", Fixture, "year", test_release_fits);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-filled-later", Fixture, NULL, test_release_how_filled_later);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-gone", Fixture, NULL, test_release_how_gone);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-away", Fixture, NULL, test_release_how_away);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-lacking-lengths", Fixture, NULL, test_release_how_lacking);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-lacking-tracks", Fixture, "tracks", test_release_how_lacking);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-lacking-date", Fixture, "date", test_release_how_lacking);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-lacking-medium", Fixture, "medium", test_release_how_lacking);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-apart-alone", Fixture, "alone", test_release_how_apart);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-apart-length", Fixture, "length", test_release_how_apart);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-apart-far", Fixture, "far", test_release_how_apart);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-apart-title", Fixture, "title", test_release_how_apart);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-every-promotion", Fixture, "promotion", test_release_how_every);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-every-bootleg", Fixture, "bootleg", test_release_how_every);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-every-video", Fixture, "video", test_release_how_every);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-fits-cut", Fixture, NULL, test_release_fits_cut);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-busy", Fixture, NULL, test_release_how_busy);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-busy-long", Fixture, "long", test_release_how_busy);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-not-stored", Fixture, NULL, test_release_how_not_stored);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-meanwhile", Fixture, NULL, test_release_how_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-meanwhile-release", Fixture, "release",
		test_release_how_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-meanwhile-state", Fixture, "state", test_release_how_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/music/identify/release-how-gives-way", Fixture, NULL, test_release_how_gives_way);
	AXIS_TEST_ADD_DB_CASE("/music/identify/event-kinds", Fixture, NULL, test_event_kinds);
	return g_test_run();
}
