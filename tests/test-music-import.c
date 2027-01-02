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
 * library.  And the tags Axis writes into each song as it files it (tasks
 * 3.43 to 3.46, 3.53, 3.78): MP3 and FLAC albums filed with them in each
 * way files are taken, checked byte for byte by the tests' own reader
 * (tests/axis-test-tags.c), a written file whose proof fails, a stop, and a
 * format Axis does not write.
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

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdarg.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "axis-test-books.h"
#include "axis-test-browse.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-library.h"
#include "axis-test-musicbrainz.h"
#include "axis-test-strand.h"
#include "axis-test-tags.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "jobs/axis-job-context.h"
#include "jobs/axis-job-private.h"
#include "meta/axis-meta.h"
#include "modules/music/axis-music.h"
#include "modules/music/axis-music-fix-write.h"
#include "modules/music/axis-music-move.h"
#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-tag.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"
#include "storage/axis-volume-write.h"

/* The program test-music-replace is this one with some cases of its own
 * (test-music-replace.c): together they take longer than one may. */
#ifndef ONLY_REPLACE
#define ONLY_REPLACE FALSE
#endif
/* And test-music-leftovers (test-music-leftovers.c). */
#ifndef ONLY_LEFTOVERS
#define ONLY_LEFTOVERS FALSE
#endif

#define WAIT 5000
#define PASSWORD AXIS_TEST_DOWNLOAD_PASSWORD
#define RECORDING "e1000000-0000-4000-8000-"
#define FLAC "Bo Sample - Copperfen Nights (2019) [FLAC]"
#define MP3_RELEASE "Bo Sample - Copperfen Nights (2019) [MP3]"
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
	/* (The tag tests.)  The step at which the import's hook stops the run
	 * as a daemon that died there would, once; NULL: none. */
	const gchar          *crash_at;
	gboolean              crashed;
	/* (Or fails the run there, once, as a full disk would.) */
	gboolean              fail;
	/* The row it stopped at, and its written file under its temporary
	 * name then (0: none). */
	gchar                *crash_path;
	guint64               crash_ino;
	gint64                crash_mtime_ns;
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
	/* The tags are written by the tests of them: the others file the songs
	 * as they came, the download's very files. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_TAGS_AT_IMPORT, "false", &error));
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
	g_free(fx->crash_path);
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
	/* (The list, which works the state out in the database, has the same.) */
	axis_test_browse_album_listed(fx->music, album, axis_album_derive(facts, NULL));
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

/* The setting "Write tags at import". */
static void
tags_on(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_TAGS_AT_IMPORT, on ? "true" : "false", &error));
	g_assert_no_error(error);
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
	tags_on(fx, TRUE);
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/12 - Last Ferry.flac"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE format = 'FLAC' AND codec = 'flac'"
		" AND track_id IS NOT NULL AND tags = 'axis' AND tags_note IS NULL AND came = 'import'"), ==, 12);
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

static gchar *
lane_folder(const AxisDownloadKindInfo *self, const gchar *client_ref)
{
	return g_strdup(FLAC);
}

/*
 * A download of the protocol soulseek is filed as a Usenet one is: its songs
 * are moved, it is removed from its client, and its folder, which a client of
 * this kind deletes nothing of, is removed by Axis with what was left in it.
 */
static void
test_soulseek_folder(Fixture *fx, gconstpointer data)
{
	static AxisDownloadKindInfo kind;
	static const struct {
		const gchar *sql;
		gboolean     read_only;
		gboolean     stays;
		const gchar *says;
	} later[] = {
		{ NULL, TRUE, TRUE, "failed Not finished yet: its client let go of it, but its folder there could not be deleted "
		  "yet, and Axis tries again every hour: " },
		{ NULL, FALSE, FALSE, "gone Its client no longer has the download, and Axis deleted its folder there." },
		{ "UPDATE download_client SET downloads_folder = NULL", FALSE, TRUE, "gone Its client no longer had it. Its files "
		  "were left where they are: Axis does not know the client's downloads folder." },
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *beside = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *removal = NULL;
	gint64 album;
	gint64 made;
	gint64 id;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	kind = *axis_test_download_kind(AXIS_DOWNLOAD_USENET);
	kind.name = "testlane";
	kind.label = "Test lane";
	kind.protocol = AXIS_DOWNLOAD_SOULSEEK;
	kind.folder_name = lane_folder;
	g_assert_true(axis_downloads_add_kind(fx->downloads, &kind, &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET kind = 'testlane', downloads_folder = '/data',"
		" category = 'downloads'");
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	beside = download_dir(fx, "another");
	make_tracks(fx, dir, tagged, 1, 12);
	axis_test_write_named(dir, "notes.txt", "made up");
	g_assert_cmpint(g_mkdir_with_parents(beside, 0755), ==, 0);
	made = download(fx, album, FLAC);
	/* (In the client's category, which is the folder's parent here; and it
	 * deletes no files.) */
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	axis_test_download_fake_put(fx->fake, "music-ref-1", FLAC, "downloads", NULL, "completed", 1000, 1000,
		"/data/downloads/" FLAC, NULL);
	axis_test_db_exec(fx->t->db, "UPDATE download SET protocol = 'soulseek'");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'soulseek'");
	id = import_of(fx, made);
	said = run(fx, id);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	removal = q(fx, "SELECT protocol || ' ' || client_removal || ' ' || coalesce(folder_removal, '-') || ' ' ||"
		" coalesce(client_removal_text, '-') FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(removal, ==, "soulseek done - The download was removed from its client, and Axis deleted its folder "
		"there.");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 1);
	g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(beside, G_FILE_TEST_IS_DIR));

	/* The same removal when nothing on disk may be changed, and an hour later,
	 * when its client has forgotten it: what the page says is what happened. */
	axis_test_download_fake_say_gone(fx->fake, TRUE);
	for (i = 0; i < G_N_ELEMENTS(later); i++) {
		AxisImportCleanupReport report;
		g_autofree gchar *now = NULL;

		g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
		if (later[i].sql != NULL)
			axis_test_db_exec(fx->t->db, later[i].sql);
		axis_test_db_exec(fx->t->db, "UPDATE import SET client_removal = 'pending'");
		g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, later[i].read_only ? "true" :
			"false", &error));
		g_assert_true(axis_import_run_cleanup(fx->import, id, &report, &error));
		g_assert_no_error(error);
		now = q(fx, "SELECT client_removal || ' ' || coalesce(client_removal_text, '-') FROM import WHERE id = %"
			G_GINT64_FORMAT, id);
		g_test_message("%s", now);
		g_assert_true(g_str_has_prefix(now, later[i].says));
		g_assert_cmpint(g_file_test(dir, G_FILE_TEST_EXISTS), ==, later[i].stays);
	}

	/* One removed outside an import, whose folder waits: the hourly cleanup has
	 * the downloads layer try it again, and judges it by no rule of its own. */
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET downloads_folder = '/data'");
	axis_test_db_exec(fx->t->db, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name,"
		" state, finished_at, folder_removal) SELECT id, name, 'made-up-ref', 'soulseek', 'file', 'Made up', 'removed',"
		" now(), 'pending' FROM download_client WHERE kind = 'testlane'");
	{
		AxisImportCleanupReport report;
		g_autofree gchar *now = NULL;

		g_assert_true(axis_import_run_cleanup(fx->import, 0, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.folders, ==, 1);
		now = q(fx, "SELECT folder_removal || ' ' || folder_removal_text FROM download WHERE client_ref = 'made-up-ref'");
		g_assert_cmpstr(now, ==, "done Axis deleted it.");
		g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
		g_assert_true(g_file_test(beside, G_FILE_TEST_IS_DIR));
	}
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

/* The deluxe edition chosen as the @at-th song is written. */
typedef struct
{
	AxisMusic *music;
	gint64     album;
	gint64     release;
	guint      at;
	guint      seen;
	gboolean   chosen;
} ChooseAt;

static AxisImportHookVerdict
choose_at_hook(
	const gchar *step_name,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	ChooseAt *c = data;

	(void)import_id;
	(void)file_id;
	if (g_strcmp0(step_name, "linked") == 0 && ++c->seen == c->at) {
		g_autoptr(GError) error = NULL;

		c->chosen = axis_music_choose_release(c->music, c->album, c->release, "root", &error);
		g_assert_no_error(error);
	}
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * A person chooses another release, whose recordings are its own, while an
 * import files the album's songs: those filed before go to its tracks, and
 * none after is recorded as a song of the release from before, by which the
 * album could have it twice.  The run ends saying why, and the next one
 * files the rest by the chosen release.  A choice ("same") of the release that
 * the songs are filed by changes nothing for them: the run goes on.
 */
#define ON_C2 "SELECT count(DISTINCT f.track_id) FROM music_file f JOIN meta_music_track t ON t.id = f.track_id" \
	" JOIN meta_music_release r ON r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "'" \
	" WHERE f.recording_id = t.recording_id"
static void
test_chosen_while_filing(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	AxisImportReport report;
	ChooseAt choose;
	gint64 import_id;

	if (!tools(fx))
		return;
	memset(&choose, 0, sizeof(choose));
	choose.music = fx->music;
	choose.album = copperfen(fx);
	choose.release = query_int(fx, "SELECT id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "'");
	choose.at = 5;
	/* (A deluxe edition of the same 12 songs.) */
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_track WHERE position > 12;"
		"UPDATE meta_music_release SET track_count = 12");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_recording (mbid, title, length_ms)"
		" SELECT 'dddddddd-0000-4000-8000-0000000000' || to_char(t.position, 'FM00'), t.title, t.length_ms"
		" FROM meta_music_track t JOIN meta_music_release r ON r.id = t.release_id WHERE r.mbid = '" AXIS_TEST_MB_C2 "';"
		"UPDATE meta_music_track t SET recording_id = c.id FROM meta_music_recording c, meta_music_release r"
		" WHERE r.id = t.release_id AND r.mbid = '" AXIS_TEST_MB_C2 "'"
		" AND c.mbid = 'dddddddd-0000-4000-8000-0000000000' || to_char(t.position, 'FM00')");
	axis_import_set_hook(fx->import, choose_at_hook, &choose);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	import_id = import_of(fx, download(fx, choose.album, FLAC));
	if (data != NULL) {
		choose.release = query_int(fx, "SELECT id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C1 "'");
		said = run(fx, import_id);
		axis_import_set_hook(fx->import, NULL, NULL);
		g_assert_true(choose.chosen);
		assert_starts(said, "imported");
		g_assert_cmpint(songs_of(fx, choose.album), ==, 12);
		g_assert_cmpint(query_int(fx, ON_C2), ==, 0);
		return;
	}
	/* (The run ends with an error, as its job does, which is run again.) */
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_import_run(fx->import, import_id, NULL, &report, &error));
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_true(choose.chosen);
	g_assert_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED);
	assert_starts(error->message, "the release that Copperfen Nights by Bo Sample is counted against was changed");
	g_assert_cmpint(songs_of(fx, choose.album), ==, 5);
	g_assert_cmpint(query_int(fx, ON_C2), ==, 5);
	said = run(fx, import_id);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, choose.album), ==, 12);
	g_assert_cmpint(query_int(fx, ON_C2), ==, 12);
}

/* A run of Fix tags that begins the album, as task 8.7's does: under the
 * album's row lock.  It holds the lock while the import looks. */
typedef struct
{
	Fixture     *fx;
	gint64       import_id;
	GThread     *thread;
	GAsyncQueue *locked;		/* given something once it has the lock */
	gchar       *import_state;	/* as the run sees it then */
} BeginAlbum;

static gpointer
begin_album(gpointer data)
{
	BeginAlbum *b = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDbResult) state = NULL;
	g_autofree gchar *sql = g_strdup_printf("SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, b->import_id);
	AxisDbConn *conn = axis_db_pool_acquire(b->fx->t->pool, &error);

	g_assert_no_error(error);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_db_conn_exec(conn, "SELECT id FROM music_album FOR UPDATE", 0, NULL, NULL, &error));
	g_assert_true(axis_db_conn_exec(conn, sql, 0, NULL, &state, &error));
	b->import_state = g_strdup(axis_db_result_get_text(state, 0, 0));
	g_assert_true(axis_db_conn_exec(conn, "UPDATE music_tag_album SET state = 'writing'", 0, NULL, NULL, &error));
	g_assert_no_error(error);
	g_async_queue_push(b->locked, b);
	/* (Long enough for the import to look, and to wait on the lock.) */
	g_usleep(G_USEC_PER_SEC);
	g_assert_true(axis_db_conn_commit(conn, &error));
	g_assert_no_error(error);
	axis_db_pool_release(b->fx->t->pool, conn);
	return NULL;
}

static AxisImportHookVerdict
begin_album_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	BeginAlbum *b = data;

	(void)file_id;
	if (strcmp(step, "running") == 0 && b->thread == NULL) {
		b->import_id = import_id;
		b->thread = g_thread_new("begin", begin_album, b);
		(void)g_async_queue_pop(b->locked);
	}
	return AXIS_IMPORT_HOOK_GO;
}

/* Something of Axis's that holds the album's row until the import's run has
 * ended (the removal of a copy, on a slow disk). */
typedef struct
{
	Fixture    *fx;
	AxisDbConn *conn;
} HoldAlbum;

static AxisImportHookVerdict
hold_album_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	HoldAlbum *hold = data;
	AxisDbConn *conns[32];
	guint n_conns = 0;
	guint i;

	(void)import_id;
	(void)file_id;
	if (strcmp(step, "running") != 0 || hold->conn != NULL)
		return AXIS_IMPORT_HOOK_GO;
	/* Each connection that the import may be given waits half a second for a
	 * lock, not 15. */
	while (n_conns < G_N_ELEMENTS(conns) && n_conns < axis_db_pool_get_size(hold->fx->t->pool)) {
		g_autoptr(GError) error = NULL;

		conns[n_conns] = axis_db_pool_acquire(hold->fx->t->pool, &error);
		g_assert_no_error(error);
		g_assert_true(axis_db_conn_exec(conns[n_conns], "SELECT set_config('lock_timeout', '500', false)", 0, NULL, NULL,
			&error));
		g_assert_no_error(error);
		n_conns++;
	}
	g_assert_cmpuint(n_conns, >=, 2);
	for (i = 1; i < n_conns; i++)
		axis_db_pool_release(hold->fx->t->pool, conns[i]);
	hold->conn = conns[0];
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_db_conn_begin(hold->conn, &error));
		g_assert_true(axis_db_conn_exec(hold->conn, "SELECT id FROM music_album FOR UPDATE", 0, NULL, NULL, &error));
		g_assert_no_error(error);
	}
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * (Task 8.6, I1; the review's L4.)  The album's row stays locked for longer
 * than a connection waits for a lock: the import does not stay "running" with
 * no reason, but waits a minute and says why, nothing filed and no try
 * counted; and is imported once the row is free.
 */
static void
test_album_locked(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *after = NULL;
	HoldAlbum hold = { fx, NULL };
	gint64 album;
	gint64 import_id;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	import_id = import_of(fx, download(fx, album, FLAC));
	axis_import_set_hook(fx->import, hold_album_hook, &hold);
	said = run(fx, import_id);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_nonnull(hold.conn);
	axis_db_conn_rollback(hold.conn, NULL);
	axis_db_pool_release(fx->t->pool, hold.conn);
	assert_starts(said, "waiting title_in_use: Axis is changing something else of this album");
	g_assert_cmpint(songs_of(fx, album), ==, 0);
	g_assert_false(in_music(fx, "Bo Sample"));
	g_assert_cmpint(query_int(fx, "SELECT attempts FROM import"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE retry_after BETWEEN now() + interval '50 seconds'"
		" AND now() + interval '60 seconds'"), ==, 1);
	/* (No line in the history, whose writing would wait for the same row; a
	 * warning that it could not be written would end this test.) */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'import_waiting'"), ==, 0);

	after = run(fx, import_id);
	assert_starts(after, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * (Task 8.6, I1.)  Spec (music): An import waits for a run.  An import of an
 * album whose files a run of Fix tags writes, or puts back, waits with its
 * reason: nothing is filed, no try is counted, it is looked at again after 10
 * minutes and its history says so once.  Once the album is written it is
 * imported.  A run that writes another album, and a plan of this one that is
 * not written, hold nothing up.  A run that begins the album at the very
 * moment the import does is seen, by the album's row lock; and the import is
 * then "running" for the run to see.
 */
static void
test_fix_waits(Fixture *fx, gconstpointer data)
{
	static const gchar *const states[] = { "writing", "putting_back" };
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	BeginAlbum begin;
	gint64 album;
	gint64 import_id;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	import_id = import_of(fx, download(fx, album, FLAC));
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_plan (scope, album_id, label, made_by, state, compared_at)"
		" SELECT 'album', id, 'Copperfen Nights', 'root', 'ready', now() FROM music_album");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at)"
		" SELECT p.id, p.album_id, 1, 'planned', now() FROM music_tag_plan p");

	for (i = 0; i < G_N_ELEMENTS(states); i++) {
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_tag_album SET state = '%s'", states[i]);
		g_autofree gchar *waits = NULL;

		axis_test_db_exec(fx->t->db, sql);
		waits = run(fx, import_id);
		assert_starts(waits, "waiting music_fix_running: Fix tags is writing the tags of this album's songs.");
		g_assert_cmpint(songs_of(fx, album), ==, 0);
		g_assert_false(in_music(fx, "Bo Sample"));
		g_assert_cmpint(query_int(fx, "SELECT attempts FROM import"), ==, 0);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE retry_after BETWEEN now() + interval '590 seconds'"
			" AND now() + interval '600 seconds'"), ==, 1);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'import_waiting'"), ==, 1);
	}

	/* The run begins at the same moment. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'planned'");
	memset(&begin, 0, sizeof(begin));
	begin.fx = fx;
	begin.locked = g_async_queue_new();
	axis_import_set_hook(fx->import, begin_album_hook, &begin);
	said = run(fx, import_id);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_nonnull(begin.thread);
	(void)g_thread_join(begin.thread);
	g_async_queue_unref(begin.locked);
	assert_starts(said, "waiting music_fix_running");
	g_assert_cmpstr(begin.import_state, ==, "running");
	g_free(begin.import_state);
	g_assert_cmpint(songs_of(fx, album), ==, 0);

	/* Not written now, while another album is. */
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET state = 'planned'");
	axis_test_db_exec(fx->t->db, "WITH t AS (INSERT INTO meta_title (kind, provider, provider_id, title)"
		" VALUES ('album', 'musicbrainz', 'b1999999-0000-4000-8000-000000000001', 'Tidewater Almanac') RETURNING id),"
		" a AS (INSERT INTO music_album (title_id, root_id, profile_id, added_how) SELECT t.id, m.root_id, m.profile_id,"
		" m.added_how FROM t, music_album m RETURNING id)"
		" INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at)"
		" SELECT p.id, a.id, 2, 'writing', now() FROM music_tag_plan p, a");
	g_free(said);
	said = run(fx, import_id);
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/* A run of Rename albums that has the album in hand, one song under a temporary
 * name. */
static void
rename_in_hand(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "INSERT INTO music_move_plan (scope, label, naming, made_by, state, ready_at)"
		" VALUES ('all', 'x', 'album', 'root', 'ready', now());"
		"INSERT INTO music_move_run (plan_id, confirmed_by) SELECT id, 'root' FROM music_move_plan;"
		"INSERT INTO music_move_album (plan_id, run_id, album_id, place, state, root_id, folder_from, folder_to)"
		" SELECT r.plan_id, r.id, a.id, 0, 'moving', (SELECT max(id) FROM library_root), 'Old/Nights', 'New/Nights'"
		" FROM music_move_run r, music_album a;"
		"INSERT INTO music_move_file (move_album_id, kind, place, name_from, name_to, inode) SELECT id, 'album', 0, 'Nights',"
		" 'Nights', 1 FROM music_move_album;"
		"INSERT INTO music_move_file (move_album_id, kind, place, in_from, in_to, name_from, name_to, inode, at_name)"
		" SELECT move_album_id, 'song', 1, id, id, '01.mp3', '01 - Lantern Song.mp3', 2, 'temp' FROM music_move_file");
}

/* The same of Rename albums.  An import is told that the album is being renamed
 * while it is; that it is renamed in part, and which file is where, when a file
 * has none of its names; and it goes on when the album's folder is gone, which
 * nothing waits for. */
static void
test_rename_waits(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *renaming = NULL;
	g_autofree gchar *part = NULL;
	g_autofree gchar *said = NULL;
	gint64 album;
	gint64 import_id;

	(void)data;
	if (!tools(fx))
		return;
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	import_id = import_of(fx, download(fx, album, FLAC));
	rename_in_hand(fx);
	renaming = run(fx, import_id);
	assert_starts(renaming, "waiting music_renaming: Axis is renaming this album's files.");
	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET state = 'part_moved', reason = 'name_taken', ended_at = now()");
	part = run(fx, import_id);
	assert_starts(part, "waiting music_renaming: Axis renamed this album's files only in part: in the folder ");
	g_assert_nonnull(strstr(part, "/Nights, 01.mp3 is at .axis-partial-"));
	g_assert_cmpint(songs_of(fx, album), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET reason = 'folder_lost';"
		"UPDATE music_move_file SET at_name = 'lost' WHERE kind = 'album'");
	said = run(fx, import_id);
	assert_starts(said, "imported");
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

/* ── Tags (3.43 to 3.46) ────────────────────────────────────────── */

/* The bytes of @path. */
static GBytes *
bytes_of(const gchar *path)
{
	g_autoptr(GError) error = NULL;
	gchar *data = NULL;
	gsize length = 0;

	if (!g_file_get_contents(path, &data, &length, &error))
		g_error("%s: %s", path, error->message);
	return g_bytes_new_take(data, length);
}

/* Why a written file whose audio was changed is not filed. */
#define AUDIO_CHANGED "the written file''s audio is not the download''s, byte for byte"

/* The SHA-256 of the whole file at @path. */
static gchar *
file_hash(const gchar *path)
{
	g_autofree gchar *bytes = NULL;
	gsize length = 0;

	if (!g_file_get_contents(path, &bytes, &length, NULL))
		return NULL;
	return g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)bytes, length);
}

/* The download's track @n (from 1) of @release, a file of @ext. */
static gchar *
track_file(
	Fixture     *fx,
	const gchar *release,
	guint        n,
	const gchar *ext
){
	g_autofree gchar *dir = download_dir(fx, release);
	g_autofree gchar *name = g_strdup_printf("%02u - %s.%s", n, tracks[n - 1].title, ext);

	return g_build_filename(dir, name, NULL);
}

/* The download's FLAC track @n (from 1) of @release. */
static gchar *
download_track(
	Fixture     *fx,
	const gchar *release,
	guint        n
){
	return track_file(fx, release, n, "flac");
}

/* The setting @key of the import set to @value. */
static void
import_set(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, key, value, &error));
	g_assert_no_error(error);
}

/* The Music folder on a second disk for @album: a move there is a verified
 * copy, the download's file deleted after. */
static void
second_disk(
	Fixture *fx,
	gint64   album
){
	g_autofree gchar *disk2 = axis_test_library_disk(fx->t, "disk2");
	gint64 volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	gint64 root2 = axis_test_library_add_root(fx->t, volume2, disk2, "music", AXIS_MEDIA_MUSIC);

	g_free(q(fx, "UPDATE music_album SET root_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		root2, album));
	g_free(fx->music_dir);
	fx->music_dir = g_build_filename(disk2, "music", NULL);
}

/* What a rip leaves beside its songs, put into the download folder @dir: a
 * cover larger than any of the generator's songs, a log, and a folder of
 * scans. */
static void
leave_beside(const gchar *dir)
{
	g_autofree gchar *scans = g_build_filename(dir, "Scans", NULL);
	g_autofree gchar *cover = g_strnfill(3 * 1024 * 1024, 'c');

	g_assert_cmpint(g_mkdir_with_parents(scans, 0755), ==, 0);
	axis_test_write_named(dir, "cover.jpg", cover);
	axis_test_write_named(dir, "rip.log", "made up");
	axis_test_write_named(scans, "back.jpg", "made up");
}

/*
 * What an album's download leaves goes with its folder, as a film's does.
 * The client behaves as SABnzbd: it keeps the folder of a completed job it
 * removes.  @data: the protocol, how files are taken, and what else there is:
 *
 *  - "tags": the songs are filed with Axis's tags, as new files;
 *  - "title": the torrent is listed by another name than its folder's, and
 *    nothing says that the folder is its own: it stays;
 *  - "deluge": the same, and its client is Deluge, which makes a torrent's
 *    place of the torrent's own name: the folder goes;
 *  - "seed": torrents are left seeding, so nothing of the download goes;
 *  - "song": a song that no import knows is put into the folder while the
 *    album is filed: the folder stays, with everything in it;
 *  - "has": the album has nine of the songs, which stay in the download, and
 *    so does the folder.
 *
 * The library's songs, and another folder beside the download's, are never
 * touched.
 */
static void
test_leftovers(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) how = g_strsplit(data, "/", 3);
	gboolean torrent = strcmp(how[0], "torrent") == 0;
	gboolean seed = g_strcmp0(how[2], "seed") == 0;
	gboolean song = g_strcmp0(how[2], "song") == 0;
	gboolean has = g_strcmp0(how[2], "has") == 0;
	gboolean title = g_strcmp0(how[2], "title") == 0;
	gboolean deluge = g_strcmp0(how[2], "deluge") == 0;
	gboolean stays = seed || song || has || title;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *beside = download_dir(fx, "another");
	g_autofree gchar *cover = g_build_filename(dir, "cover.jpg", NULL);
	g_autofree gchar *theirs = g_build_filename(dir, "theirs.flac", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *removal = NULL;
	g_autofree gchar *text = NULL;
	AxisImportCleanupReport report;
	gint64 album;
	gint64 made;
	gint64 id = 0;

	if (!tools(fx))
		return;
	tags_on(fx, g_strcmp0(how[2], "tags") == 0);
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, how[1]);
	if (seed)
		import_set(fx, AXIS_IMPORT_SETTING_TORRENTS, "seed");
	album = copperfen(fx);
	if (has) {
		said = import_tracks(fx, album, FLAC " [First]", tagged, 1, 9, &id);
		assert_starts(said, "blocked music_part");
		g_free(said);
		said = answer(fx, album, id, NULL);
		assert_starts(said, "imported");
		g_clear_pointer(&said, g_free);
	}
	if (torrent) {
		static AxisDownloadKindInfo named;

		/* (The fixture's kind, by Deluge's name for "deluge".) */
		named = *axis_test_download_kind(AXIS_DOWNLOAD_TORRENT);
		if (deluge)
			named.name = "deluge";
		g_assert_true(axis_downloads_add_kind(fx->downloads, &named, &error));
		g_assert_no_error(error);
		axis_test_db_exec(fx->t->db, deluge ? "UPDATE download_client SET kind = 'deluge'" :
			"UPDATE download_client SET kind = 'fixture'");
		/* (Asked again, it says that it let go of the torrent.) */
		axis_test_download_fake_say_gone(fx->fake, TRUE);
	}
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	make_tracks(fx, dir, tagged, 1, 12);
	leave_beside(dir);
	g_assert_cmpint(g_mkdir_with_parents(beside, 0755), ==, 0);
	made = download(fx, album, FLAC);
	if (torrent) {
		axis_test_db_exec(fx->t->db, "UPDATE download SET protocol = 'torrent'");
		axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'torrent'");
	}
	if (title || deluge)
		axis_test_db_exec(fx->t->db, "UPDATE download SET release_name = 'Copperfen Nights, as the indexer lists it'");
	if (song)
		puts_meanwhile(fx, theirs, NULL);
	id = import_of(fx, made);
	said = run(fx, id);
	axis_import_set_hook(fx->import, NULL, NULL);
	assert_starts(said, "imported");
	/* (The hourly cleanup changes nothing of what was decided.) */
	g_assert_true(axis_import_run_cleanup(fx->import, 0, &report, &error));
	g_assert_no_error(error);
	removal = q(fx, "SELECT coalesce(client_removal, '-') || ' ' || coalesce(folder_removal, '-') FROM import WHERE id = %"
		G_GINT64_FORMAT, id);
	text = q(fx, "SELECT coalesce(folder_removal_text, '-') FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("%s: %s", removal, text);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/12 - Last Ferry.flac"));
	g_assert_true(g_file_test(beside, G_FILE_TEST_IS_DIR));
	g_assert_cmpstr(removal, ==, seed ? "kept -" : stays ? "done left" : "done done");
	g_assert_cmpint(g_file_test(dir, G_FILE_TEST_EXISTS), ==, stays);
	g_assert_cmpint(g_file_test(cover, G_FILE_TEST_EXISTS), ==, stays);
	if (song) {
		g_assert_true(g_file_test(theirs, G_FILE_TEST_IS_REGULAR));
		assert_contains(text, "it holds a song the import did not take (theirs.flac");
	}
	if (title)
		assert_contains(text, "it is not named as the download is (Copperfen Nights, as the indexer lists it)");
	if (has) {
		g_autofree gchar *first = download_track(fx, FLAC, 1);

		g_assert_true(g_file_test(first, G_FILE_TEST_IS_REGULAR));
		assert_contains(text, "it holds a song the import did not take (");
	}
	/* The files of a torrent left seeding, deleted by something else: what
	 * the page says of the library's songs is so. */
	if (seed) {
		g_autofree gchar *away = download_dir(fx, "moved away");

		g_assert_cmpint(g_rename(dir, away), ==, 0);
		g_assert_true(axis_import_run_cleanup(fx->import, 0, &report, &error));
		g_assert_no_error(error);
		g_free(text);
		text = q(fx, "SELECT coalesce(folder_removal_text, '-') FROM import WHERE id = %" G_GINT64_FORMAT, id);
		assert_contains(text, "The library's files are separate names of them and are in place.");
	}
}

/* ── What keeps an album's download (the review of pull request 293) ── */

/* What happens between the import's record and the removal of what is left of
 * its download: @data of test_review_leftovers() and test_review_one_file(). */
static struct
{
	const gchar *what;
	gchar       *disk;	/* the library's disk, for "unplugged" */
} meanwhile;

static AxisImportHookVerdict
review_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	Fixture *fx = data;
	guint i;

	(void)file_id;
	if (g_strcmp0(step, "recorded") != 0)
		return AXIS_IMPORT_HOOK_GO;
	if (strcmp(meanwhile.what, "gone") == 0) {
		for (i = 1; i <= 12; i++) {
			g_autofree gchar *rel = g_strdup_printf(ALBUM_DIR "/%02u - %s.flac", i, tracks[i - 1].title);
			g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);

			if (g_file_test(path, G_FILE_TEST_EXISTS))
				g_assert_cmpint(g_unlink(path), ==, 0);
		}
	} else if (strcmp(meanwhile.what, "forgotten") == 0) {
		g_free(q(fx, "WITH u AS (UPDATE import_file SET library_file_id = NULL WHERE import_id = %" G_GINT64_FORMAT
			" RETURNING 1) SELECT count(*) FROM u", import_id));
	} else if (strcmp(meanwhile.what, "large-songs") == 0) {
		g_free(q(fx, "WITH u AS (UPDATE import_file SET size = 400000000 WHERE import_id = %" G_GINT64_FORMAT
			" AND role = 'track' RETURNING 1) SELECT count(*) FROM u", import_id));
	} else if (strcmp(meanwhile.what, "unplugged") == 0) {
		axis_test_library_unplug(fx->t, meanwhile.disk, "disk2");
	} else if (strcmp(meanwhile.what, "category") == 0) {
		axis_test_download_fake_set_category_dir(fx->fake, "/data/downloads");
	}
	return AXIS_IMPORT_HOOK_GO;
}

static void
review_meanwhile(
	Fixture     *fx,
	const gchar *what
){
	meanwhile.what = what;
	axis_import_set_hook(fx->import, review_hook, fx);
}

static void
review_sparse(const gchar *path, goffset size)
{
	gint fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);

	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(ftruncate(fd, size), ==, 0);
	close(fd);
}

/*
 * @data: how files are taken ("copy": linked, and the library on another disk,
 * so copied), then what else is in the folder, or what happens once the import
 * is recorded.  The folder stays, whole, but for:
 *
 *  - "edge": a scan of 20 MiB to the byte goes with it ("large" has one byte
 *    more, and stays);
 *  - "unplugged": the library's disk is away, so it waits, and goes once the
 *    disk is back.
 *
 * "large-songs": the songs are recorded as of 400 MB each, which changes
 * nothing of the limit for other files; those still in the download are then
 * not the files that the import recorded.  "forgotten": the index has no row of
 * the songs any more.
 */
static void
test_review_leftovers(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) how = g_strsplit(data, "/", 2);
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *extra = NULL;
	g_autofree gchar *outside = download_dir(fx, "outside.flac");
	g_autofree gchar *said = NULL;
	g_autofree gchar *what = NULL;
	gboolean copy = strcmp(how[0], "copy") == 0;
	const gchar *says = NULL;
	gint64 album;
	gint64 id;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, copy ? AXIS_IMPORT_TAKE_HARDLINK : how[0]);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	if (copy)
		second_disk(fx, album);
	make_tracks(fx, dir, tagged, 1, 12);
	leave_beside(dir);
	if (strcmp(how[1], "dots") == 0) {
		extra = g_build_filename(dir, "...And the Tide.flac", NULL);
		review_sparse(extra, 25 * 1024 * 1024);
		says = "it holds a song the import did not take (...And the Tide.flac";
	} else if (strcmp(how[1], "dots-small") == 0) {
		extra = g_build_filename(dir, "...And the Tide.flac", NULL);
		review_sparse(extra, 15 * 1024 * 1024);
		says = "it holds a song the import did not take (...And the Tide.flac";
	} else if (strcmp(how[1], "dsf") == 0) {
		extra = g_build_filename(dir, "13 - Bonus.dsf", NULL);
		review_sparse(extra, 60 * 1024 * 1024);
		says = "it holds a file the import did not take (13 - Bonus.dsf";
	} else if (strcmp(how[1], "iso") == 0) {
		extra = g_build_filename(dir, "Bonus disc.iso", NULL);
		review_sparse(extra, 600 * 1024 * 1024);
		says = "it holds a file the import did not take (Bonus disc.iso";
	} else if (strcmp(how[1], "edge") == 0 || strcmp(how[1], "large") == 0) {
		extra = g_build_filename(dir, "booklet.TIF", NULL);
		review_sparse(extra, 20 * 1024 * 1024 + (how[1][0] == 'l' ? 1 : 0));
		says = "it holds a file larger than 20 MiB that the import did not take (booklet.TIF";
	} else if (strcmp(how[1], "large-songs") == 0) {
		extra = g_build_filename(dir, "booklet.tif", NULL);
		review_sparse(extra, 30 * 1024 * 1024);
		review_meanwhile(fx, how[1]);
		says = strcmp(how[0], "move") == 0 ? "it holds a file larger than 20 MiB that the import did not take (booklet.tif" :
			"it holds a song the import did not take (01 - Copperfen Nights.flac";
	} else if (strcmp(how[1], "link") == 0) {
		extra = g_build_filename(dir, "linked.flac", NULL);
		axis_test_write_named(fx->music_dir, "outside.flac", "made up");
		g_free(outside);
		outside = g_build_filename(fx->music_dir, "outside.flac", NULL);
		g_assert_cmpint(symlink(outside, extra), ==, 0);
		says = "it holds a symbolic link (linked.flac)";
	} else if (strcmp(how[1], "nested") == 0) {
		extra = g_build_filename(dir, "CD2", "01 - Other.flac", NULL);
		puts_meanwhile(fx, extra, NULL);
	} else if (strcmp(how[1], "gone") == 0) {
		extra = download_track(fx, FLAC, 1);
		review_meanwhile(fx, how[1]);
		says = "is not there as it was filed";
	} else if (strcmp(how[1], "forgotten") == 0) {
		extra = download_track(fx, FLAC, 1);
		review_meanwhile(fx, how[1]);
		says = "it holds a song that the library does not have from this import";
	} else if (strcmp(how[1], "unplugged") == 0) {
		extra = download_track(fx, FLAC, 1);
		g_clear_pointer(&meanwhile.disk, g_free);
		meanwhile.disk = g_path_get_dirname(fx->music_dir);
		review_meanwhile(fx, how[1]);
	}
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("%s: %s", (const gchar *)data, what);
	assert_starts(said, "imported");
	if (copy)
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE mode = 'copy'"), ==, 1);
	if (strcmp(how[1], "edge") == 0) {
		assert_starts(what, "done: ");
		g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
		return;
	}
	if (strcmp(how[1], "unplugged") == 0) {
		assert_starts(what, "waiting: ");
		assert_contains(what, "the library cannot be looked at");
		g_assert_true(g_file_test(extra, G_FILE_TEST_IS_REGULAR));
		axis_test_library_plug(fx->t, meanwhile.disk, "disk2");
		g_clear_pointer(&meanwhile.disk, g_free);
		g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
		g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
		g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
		return;
	}
	if (strcmp(how[1], "link") == 0) {
		g_assert_true(g_file_test(outside, G_FILE_TEST_IS_REGULAR));
		g_assert_true(g_file_test(extra, G_FILE_TEST_IS_SYMLINK));
	}
	g_assert_true(g_file_test(strcmp(data, "move/gone") == 0 ? dir : extra, G_FILE_TEST_EXISTS));
	assert_starts(what, "left: ");
	if (says != NULL)
		assert_contains(what, says);
}

/*
 * A Usenet job that its client reports by its one file, the one song of a
 * single, which is hardlinked.  @data: where the file is, and what happens once the import is
 * recorded:
 *
 *  - "folder/category": in the job's folder, a cover beside it, and the client
 *    says only then where it keeps Axis's category, so that the import took
 *    the file alone: the folder stays, for the import saw nothing of it;
 *  - "loose/nothing": straight in the category's folder: the file goes;
 *  - "loose/gone": the same, and the library's song is gone: it stays;
 *  - "loose/unflushed": written with its tags, and the library's folder cannot
 *    be flushed: it stays, and the page says why.
 */
static void
test_review_one_file(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) how = g_strsplit(data, "/", 2);
	gboolean folder = strcmp(how[0], "folder") == 0;
	gboolean unflushed = strcmp(how[1], "unflushed") == 0;
	gboolean gone = strcmp(how[1], "gone") == 0 || unflushed;
	const gchar *release = folder ? FLAC "/01 - Copperfen Nights.flac" : "01 - Copperfen Nights.flac";
	g_autofree gchar *dir = download_dir(fx, folder ? FLAC : "");
	g_autofree gchar *song = download_dir(fx, release);
	g_autofree gchar *said = NULL;
	g_autofree gchar *what = NULL;
	gint64 album;
	gint64 id;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	/* (The album is a single, of its first song.) */
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_track WHERE medium <> 1 OR position <> 1");
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_medium WHERE position <> 1");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_medium SET track_count = 1");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET track_count = 1, media_count = 1");
	if (folder)
		axis_test_download_fake_set_category_dir(fx->fake, NULL);
	make_tracks(fx, dir, tagged, 1, 1);
	if (folder)
		leave_beside(dir);
	id = import_of(fx, download(fx, album, release));
	if (unflushed) {
		tags_on(fx, TRUE);
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*could not be flushed*");
		axis_volume_write_test_fail_publish_sync(TRUE);
	} else {
		review_meanwhile(fx, how[1]);
	}
	said = run(fx, id);
	axis_volume_write_test_fail_publish_sync(FALSE);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	axis_import_set_hook(fx->import, NULL, NULL);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE path = '' AND library_file_id IS NOT NULL"),
		==, 1);
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("%s: %s", (const gchar *)data, what);
	assert_starts(what, folder ? "left: Its folder was left" : gone ? "left: Its file was left" : "done: ");
	g_assert_cmpint(g_file_test(song, G_FILE_TEST_EXISTS), ==, folder || gone);
	if (unflushed)
		assert_contains(what, "could not confirm that the song's copy in the library was written safely to the disk");
	if (folder) {
		g_autofree gchar *cover = g_build_filename(dir, "cover.jpg", NULL);

		g_assert_true(g_file_test(cover, G_FILE_TEST_IS_REGULAR));
		assert_contains(what, "the import took the one file its client reported, not the job's folder around it");
	}
}

/* A song an earlier run was to file and could not, which the album then no
 * longer wants: the run that finishes the import does not take it. */
static void
test_review_stale(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *third = g_build_filename(folder, "03 - The Saltmere Road.flac", NULL);
	g_autofree gchar *last = g_build_filename(folder, "15 - Almanac.flac", NULL);
	g_autofree gchar *unfiled = download_track(fx, FLAC, 15);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *what = NULL;
	gint64 album;
	gint64 id = 0;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, data);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	g_assert_true(axis_music_choose_release(fx->music, album, query_int(fx,
		"SELECT id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C2 "'"), "root", &error));
	g_assert_no_error(error);
	puts_meanwhile(fx, third, last);
	said = import_tracks(fx, album, FLAC, tagged, 1, 15, &id);
	axis_import_set_hook(fx->import, NULL, NULL);
	assert_starts(said, "waiting place_failed: 13 of 15");
	g_assert_cmpint(g_unlink(third), ==, 0);
	g_assert_cmpint(g_unlink(last), ==, 0);
	g_assert_true(axis_music_choose_release(fx->music, album, query_int(fx,
		"SELECT id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C1 "'"), "root", &error));
	g_assert_no_error(error);
	again = run(fx, id);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') || ' rows: ' ||"
		" (SELECT string_agg(f.path || '=' || f.accepted || '/' || coalesce(f.role, '-') || '/' || coalesce(f.step, '-'),"
		" ', ') FROM import_file f WHERE f.import_id = i.id AND f.library_file_id IS NULL) FROM import i WHERE id = %"
		G_GINT64_FORMAT, id);
	g_test_message("%s | %s", again, what);
	g_assert_false(in_music(fx, ALBUM_DIR "/15 - Almanac.flac"));
	g_assert_true(g_file_test(unfiled, G_FILE_TEST_IS_REGULAR));
}

static void recognize(Fixture *fx);

/* Songs 3 and 12 cannot be filed at first: a person's files have their names.
 * Then song 3 is the album's by the person's own file, which a scan and the
 * recognition link, and the other name is free.  The run that finishes the
 * import leaves the download's song 3, and its folder is to stay for it. */
static void
test_review_linked_since(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autofree gchar *third = g_build_filename(folder, "03 - The Saltmere Road.flac", NULL);
	g_autofree gchar *last = g_build_filename(folder, "12 - Last Ferry.flac", NULL);
	g_autofree gchar *unfiled = download_track(fx, FLAC, 3);
	g_autofree gchar *own = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *what = NULL;
	gsize own_n = 0;
	gint64 album;
	gint64 id = 0;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, data);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	puts_meanwhile(fx, third, last);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &id);
	axis_import_set_hook(fx->import, NULL, NULL);
	assert_starts(said, "waiting place_failed: 10 of 12");
	g_assert_true(g_file_get_contents(unfiled, &own, &own_n, NULL));
	g_assert_true(g_file_set_contents(third, own, (gssize)own_n, NULL));
	g_assert_cmpint(g_unlink(last), ==, 0);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	recognize(fx);
	g_test_message("songs after recognition: %u", (guint)songs_of(fx, album));
	again = file_beside(fx, album, id, run(fx, id));
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') || ' rows: ' ||"
		" coalesce((SELECT string_agg(f.path || '=' || f.accepted || '/' || coalesce(f.role, '-') || '/' ||"
		" coalesce(f.step, '-'), ', ') FROM import_file f WHERE f.import_id = i.id AND f.library_file_id IS NULL), '-')"
		" FROM import i WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("%s | %s", again, what);
	assert_starts(again, "imported");
	g_assert_true(g_file_test(unfiled, G_FILE_TEST_IS_REGULAR));
	assert_starts(what, "left: Its folder was left where it is: it holds a song ");
	assert_contains(what, "(03 - The Saltmere Road.flac");
}

/* ── The review of the fixes of pull request 293 ────────────────── */

static const gchar *review_b;	/* what review_b_hook() does once the import is recorded */

static AxisImportHookVerdict
review_b_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	Fixture *fx = data;
	g_autofree gchar *first = g_build_filename(fx->music_dir, ALBUM_DIR "/01 - Copperfen Nights.flac", NULL);
	g_autofree gchar *other = g_build_filename(fx->music_dir, ALBUM_DIR "/renamed.flac", NULL);

	(void)import_id;
	(void)file_id;
	if (g_strcmp0(step, "recorded") != 0)
		return AXIS_IMPORT_HOOK_GO;
	if (strcmp(review_b, "category") == 0) {
		axis_test_download_fake_set_category_dir(fx->fake, "/data/downloads");
	} else if (strcmp(review_b, "rewritten") == 0) {
		g_autofree gchar *bytes = NULL;
		gsize n = 0;

		/* (Another inode at the same name, as Fix tags leaves.) */
		g_assert_true(g_file_get_contents(first, &bytes, &n, NULL));
		g_assert_true(g_file_set_contents(other, bytes, (gssize)n, NULL));
		g_assert_cmpint(g_rename(other, first), ==, 0);
	} else if (strcmp(review_b, "renamed") == 0) {
		g_assert_cmpint(g_rename(first, other), ==, 0);
	}
	return AXIS_IMPORT_HOOK_GO;
}

/* @data: how files are taken, then what there is beside the songs or happens
 * once the import is recorded.  The folder is expected to stay, but with
 * "repair" and "other-gone". */
static void
test_review_b(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) how = g_strsplit(data, "/", 2);
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *said = NULL;
	g_autofree gchar *what = NULL;
	const gchar *says = NULL;
	gboolean stays = TRUE;
	gint64 album;
	gint64 id;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, how[0]);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	make_tracks(fx, dir, tagged, 1, 12);
	if (strcmp(how[1], "volumes") == 0) {
		guint i;

		/* A second disc of 300 MB, still packed in volumes of 15 MB. */
		for (i = 1; i <= 20; i++) {
			g_autofree gchar *name = g_strdup_printf("Bonus disc.part%02u.rar", i);
			g_autofree gchar *path = g_build_filename(dir, name, NULL);

			review_sparse(path, 15000000);
		}
		says = "it holds a file the import did not take (Bonus disc.part01.rar";
	} else if (strcmp(how[1], "small-zip") == 0) {
		g_autofree gchar *path = g_build_filename(dir, "...Bonus.zip", NULL);

		review_sparse(path, 1000);
		says = "it holds a file the import did not take (...Bonus.zip";
	} else if (strcmp(how[1], "repair") == 0) {
		static const gchar *const names[] = { "songs.par2", "songs.vol00+01.par2", "songs.sfv", "songs.nfo", "songs.nzb" };
		guint i;

		/* What repairs, checks or names a download keeps nothing. */
		for (i = 0; i < G_N_ELEMENTS(names); i++) {
			g_autofree gchar *path = g_build_filename(dir, names[i], NULL);

			review_sparse(path, 15000000);
		}
		stays = FALSE;
	} else if (strcmp(how[1], "other") == 0 || strcmp(how[1], "other-gone") == 0) {
		/* Another download of Axis's, given up, was recorded in the folder. */
		g_free(q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, module,"
			" state, volume_id, rel_path, finished_at, folder_removal) VALUES (%" G_GINT64_FORMAT ", 'Usenet', 'other-ref',"
			" 'usenet', 'file', 'Made.Up.Other', 'books', 'removed', %" G_GINT64_FORMAT ", 'downloads/" FLAC "/other',"
			" now(), '%s') RETURNING id", fx->client, fx->volume_id, strcmp(how[1], "other") == 0 ? "left" : "done"));
		stays = strcmp(how[1], "other") == 0;
		says = "another download of Axis's (Made.Up.Other) had its files in it";
	}
	review_b = how[1];
	axis_import_set_hook(fx->import, review_b_hook, fx);
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("%s: %s", (const gchar *)data, what);
	assert_starts(said, "imported");
	g_assert_cmpint(g_file_test(dir, G_FILE_TEST_IS_DIR), ==, stays);
	assert_starts(what, stays ? "left: " : "done: ");
	if (stays && says != NULL)
		assert_contains(what, says);
}

/* A single's one file straight in the client's folder for Axis, hardlinked;
 * the client's category then becomes the folder above, before what is left is
 * looked at.  What else is in the folder is not the download's, and is to
 * stay. */
static void
test_review_b_shared(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *shelf = download_dir(fx, "Shelf");
	g_autofree gchar *theirs = download_dir(fx, "Shelf/The Saltmere Ledger");
	g_autofree gchar *book = g_build_filename(theirs, "The Saltmere Ledger.epub", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *what = NULL;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	axis_test_download_fake_set_category_dir(fx->fake, "/data/downloads/Shelf");
	album = copperfen(fx);
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_track WHERE medium <> 1 OR position <> 1");
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_medium WHERE position <> 1");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_medium SET track_count = 1");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET track_count = 1, media_count = 1");
	make_tracks(fx, shelf, tagged, 1, 1);
	g_assert_cmpint(g_mkdir_with_parents(theirs, 0755), ==, 0);
	review_sparse(book, 3 * 1024 * 1024);
	id = import_of(fx, download(fx, album, "Shelf/01 - Copperfen Nights.flac"));
	review_b = "category";
	axis_import_set_hook(fx->import, review_b_hook, fx);
	said = run(fx, id);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("shared: %s", what);
	assert_starts(said, "imported");
	g_assert_true(g_file_test(book, G_FILE_TEST_IS_REGULAR));
	assert_contains(what, "the import took the one file its client reported, not the job's folder around it");
}

/*
 * The folder above the songs is one that other downloads share, by what the
 * client says: @data is how files are taken, then how it came to that:
 *
 *  - "before": the job's one file is straight in the client's folder for Axis,
 *    which became the folder above before the import: the import takes the
 *    shared folder for the job's and looks through it;
 *  - "reported": the same, and the client reported that folder itself;
 *  - "sorted": the client sorts its jobs into an artist's folder, and reports
 *    the file in it;
 *  - "named" and "numbered": the folder has the release's name as SABnzbd
 *    writes one, without and with the number it adds: it is the job's own, and
 *    goes.
 *
 * The picture beside the song, of a kind that goes with an album's folder, is
 * not the download's when the folder is not, and stays then.
 */
static void
test_review_b_folder(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) how = g_strsplit(data, "/", 2);
	gboolean own = strcmp(how[1], "named") == 0 || strcmp(how[1], "numbered") == 0;
	gboolean reported = own || strcmp(how[1], "reported") == 0;
	const gchar *release = "Dunmore Vale: Copperfen Nights? [FLAC]";
	const gchar *name = strcmp(how[1], "named") == 0 ? "Dunmore_Vale_Copperfen_Nights_[FLAC]" :
		strcmp(how[1], "numbered") == 0 ? "Dunmore Vale- Copperfen Nights! [FLAC].2" : strcmp(how[1], "sorted") == 0 ?
		"Dunmore Vale" : "Shelf";
	g_autofree gchar *place = reported ? g_strdup(name) : g_strconcat(name, "/01 - Copperfen Nights.flac", NULL);
	g_autofree gchar *dir = download_dir(fx, name);
	g_autofree gchar *picture = g_build_filename(dir, "The Saltmere Ledger.jpg", NULL);
	g_autofree gchar *said = NULL;
	g_autofree gchar *what = NULL;
	gint64 album;
	gint64 made;
	gint64 id;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, how[0]);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_track WHERE medium <> 1 OR position <> 1");
	axis_test_db_exec(fx->t->db, "DELETE FROM meta_music_medium WHERE position <> 1");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_medium SET track_count = 1");
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET track_count = 1, media_count = 1");
	make_tracks(fx, dir, tagged, 1, 1);
	review_sparse(picture, 3 * 1024 * 1024);
	made = download(fx, album, place);
	g_free(q(fx, "UPDATE download SET release_name = '%s' WHERE id = %" G_GINT64_FORMAT " RETURNING id", release, made));
	id = import_of(fx, made);
	said = run(fx, id);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("%s: %s", (const gchar *)data, what);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	/* (The import looked through the folder: it did not take the file alone.) */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import WHERE right(source_path, 5) = '.flac'"), ==, 0);
	g_assert_cmpint(g_file_test(picture, G_FILE_TEST_IS_REGULAR), ==, !own);
	g_assert_cmpint(g_file_test(dir, G_FILE_TEST_EXISTS), ==, !own);
	assert_starts(what, own ? "done: " : "left: ");
	if (!own)
		assert_contains(what, "it is not named as the download is (Dunmore Vale: Copperfen Nights? [FLAC])");
}

/* As /music/leftovers/torrent-move-seed, with Axis's tags written at import:
 * the library's songs are in place, and the page is to say so. */
static void
test_review_b_seed_tags(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *away = download_dir(fx, "moved away");
	g_autofree gchar *said = NULL;
	g_autofree gchar *text = NULL;
	gint64 album;
	gint64 made;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	import_set(fx, AXIS_IMPORT_SETTING_TORRENTS, "seed");
	album = copperfen(fx);
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_TORRENT), &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET kind = 'fixture'");
	make_tracks(fx, dir, tagged, 1, 12);
	made = download(fx, album, FLAC);
	axis_test_db_exec(fx->t->db, "UPDATE download SET protocol = 'torrent'");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'torrent'");
	id = import_of(fx, made);
	said = run(fx, id);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
	g_assert_cmpint(g_rename(dir, away), ==, 0);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, &error));
	g_assert_no_error(error);
	text = q(fx, "SELECT coalesce(folder_removal_text, '-') FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("seed-tags: %s", text);
	assert_contains(text, "The library's files are files of their own and are in place.");
}

/* ── The third review of pull request 293 ───────────────────────── */

/* How many more times each of these fails, as a disk or a process that has too
 * many files open would make it: the opening of a folder "Bonus" and of the
 * album's folder in the library, the look at a file "unseen.jpg", and the reading of a folder "Bonus" (told by its inode). */
static gint fail_open;
static gint fail_library;
static gint fail_look;
static gint fail_read;
static guint64 fail_read_ino;

/* (These take the place of the C library's in this program.) */
int
openat(int dir, const char *name, int flags, ...)
{
	int mode = 0;

	if ((flags & (O_CREAT | O_TMPFILE)) != 0) {
		va_list list;

		va_start(list, flags);
		mode = va_arg(list, int);
		va_end(list);
	}
	if (strcmp(name, "Bonus") == 0 && g_atomic_int_get(&fail_open) > 0) {
		g_atomic_int_add(&fail_open, -1);
		errno = EMFILE;
		return -1;
	}
	if (strcmp(name, "Copperfen Nights (2019)") == 0 && g_atomic_int_get(&fail_library) > 0) {
		g_atomic_int_add(&fail_library, -1);
		errno = EMFILE;
		return -1;
	}
	return (int)syscall(SYS_openat, dir, name, flags, mode);
}

int
fstatat(int dir, const char *name, struct stat *st, int flags)
{
	static gsize real;

	if (strcmp(name, "unseen.jpg") == 0 && g_atomic_int_get(&fail_look) > 0) {
		g_atomic_int_add(&fail_look, -1);
		errno = EIO;
		return -1;
	}
	if (g_once_init_enter(&real))
		g_once_init_leave(&real, (gsize)dlsym(RTLD_NEXT, "fstatat"));
	return ((int (*)(int, const char *, struct stat *, int))real)(dir, name, st, flags);
}

struct dirent *
readdir(DIR *stream)
{
	static gsize real;
	struct stat st;

	if (g_atomic_int_get(&fail_read) > 0 && fstat(dirfd(stream), &st) == 0 && (guint64)st.st_ino == fail_read_ino) {
		g_atomic_int_add(&fail_read, -1);
		errno = EIO;
		return NULL;
	}
	if (g_once_init_enter(&real))
		g_once_init_leave(&real, (gsize)dlsym(RTLD_NEXT, "readdir"));
	return ((struct dirent *(*)(DIR *))real)(stream);
}

static struct
{
	const gchar *what;
	gchar       *dir;	/* the download's folder */
} review_c;

static AxisImportHookVerdict
review_c_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	g_autofree gchar *bonus = g_build_filename(review_c.dir, "Bonus", NULL);
	g_autofree gchar *cover = g_build_filename(review_c.dir, "cover.jpg", NULL);
	g_autofree gchar *other = g_build_filename(review_c.dir, "other.jpg", NULL);

	(void)file_id;
	if (g_strcmp0(step, "recorded") == 0) {
		struct stat st;

		if (strcmp(review_c.what, "open-once") == 0 || strcmp(review_c.what, "open-once-goes") == 0) {
			g_atomic_int_set(&fail_open, 1);
		} else if (strcmp(review_c.what, "look-once-goes") == 0) {
			g_atomic_int_set(&fail_look, 1);
		} else if (strcmp(review_c.what, "library-once-goes") == 0) {
			g_atomic_int_set(&fail_library, 1);
		} else if (strcmp(review_c.what, "read-once") == 0) {
			g_assert_cmpint(stat(bonus, &st), ==, 0);
			fail_read_ino = (guint64)st.st_ino;
			g_atomic_int_set(&fail_read, 1);
		} else if (strcmp(review_c.what, "replaced") == 0) {
			g_autofree gchar *away = g_strconcat(review_c.dir, " (away)", NULL);

			g_assert_cmpint(g_rename(review_c.dir, away), ==, 0);
			g_assert_cmpint(g_mkdir(review_c.dir, 0755), ==, 0);
			axis_test_write_named(review_c.dir, "cover.jpg", "another's");
		} else if (strcmp(review_c.what, "put-back") == 0) {
			g_autofree gchar *filed = g_build_filename(((Fixture *)data)->music_dir, ALBUM_DIR
				"/01 - Copperfen Nights.flac", NULL);
			g_autofree gchar *back = g_build_filename(review_c.dir, "01 - Copperfen Nights.flac", NULL);

			g_assert_cmpint(link(filed, back), ==, 0);
		} else if (strcmp(review_c.what, "other-inode") == 0) {
			g_free(q(data, "UPDATE import_file SET inode = inode + 1 WHERE import_id = %" G_GINT64_FORMAT
				" AND role = 'track' AND path LIKE '01%%' RETURNING id", import_id));
		}
	}
	/* Everything in the folder is accounted for, and it is about to go. */
	if (g_strcmp0(step, "album_surveyed") == 0) {
		if (strcmp(review_c.what, "arrives") == 0) {
			axis_test_write_named(review_c.dir, "arrived.jpg", "another's");
		} else if (strcmp(review_c.what, "arrives-below") == 0) {
			axis_test_write_named(bonus, "arrived.jpg", "another's");
		} else if (strcmp(review_c.what, "swapped") == 0) {
			/* (Of the same size, another file.) */
			axis_test_write_named(review_c.dir, "other.jpg", "made up");
			g_assert_cmpint(g_rename(other, cover), ==, 0);
		} else if (strcmp(review_c.what, "grown") == 0) {
			g_assert_cmpint(truncate(cover, 4096), ==, 0);
		}
	}
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * @data: how files are taken, then what is in the folder, or happens to it.
 * What is named in @extra stays, and so does the folder, but with "*-goes":
 * something in the folder could not be looked at once, so it waits, and it goes
 * at the next run.
 */
static void
test_review_c(Fixture *fx, gconstpointer data)
{
	/* A file of a kind that is not accounted for keeps the folder, however
	 * small it is. */
	static const struct
	{
		const gchar *what;
		const gchar *name;
		goffset      size;
	} kept[] = {
		{ "mp4", "13 - Bonus.mp4", 8 * 1024 * 1024 },
		{ "pdf", "booklet.pdf", 1000 },
		{ "zip", "Bonus.zip", 1000 },
		{ "unknown", "12 - Last Ferry.flac.bak", 1000 },
		{ "bare", "b1946ac92492d2347c6235b4d2611184", 1000 },
	};
	g_auto(GStrv) how = g_strsplit(data, "/", 2);
	gboolean stripped = strcmp(how[1], "stripped") == 0;
	gboolean opens = g_str_has_prefix(how[1], "open") || strcmp(how[1], "read-once") == 0;
	gboolean once = strstr(how[1], "-once") != NULL;
	gboolean goes = g_str_has_suffix(how[1], "-goes");
	const gchar *name = stripped ? "FLAC" : FLAC;
	g_autofree gchar *dir = download_dir(fx, name);
	g_autofree gchar *bonus = g_build_filename(dir, "Bonus", NULL);
	g_autofree gchar *extra = NULL;
	g_autofree gchar *says = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *what = NULL;
	gint64 album;
	gint64 made;
	gint64 id;
	guint i;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, how[0]);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	if (stripped)
		axis_test_download_fake_say_gone(fx->fake, TRUE);
	album = copperfen(fx);
	make_tracks(fx, dir, tagged, 1, 12);
	axis_test_write_named(dir, "cover.jpg", "made up");
	for (i = 0; i < G_N_ELEMENTS(kept); i++) {
		if (strcmp(how[1], kept[i].what) == 0) {
			extra = g_build_filename(dir, kept[i].name, NULL);
			review_sparse(extra, kept[i].size);
			says = g_strdup_printf("left: Its folder was left where it is: it holds a file the import did not take (%s, ",
				kept[i].name);
		}
	}
	if (strcmp(how[1], "missing") == 0) {
		g_autofree gchar *last = download_track(fx, FLAC, 12);

		/* The last song of the album itself, its name never put right. */
		extra = g_build_filename(dir, "b1946ac92492d2347c6235b4d2611184", NULL);
		g_assert_cmpint(g_rename(last, extra), ==, 0);
		says = g_strdup("it holds a file the import did not take (b1946ac92492d2347c6235b4d2611184");
	} else if (strcmp(how[1], "no-extension") == 0 || (opens && !goes)) {
		g_autofree gchar *one = download_track(fx, FLAC, 1);
		g_autofree gchar *bytes = NULL;
		gsize n = 0;

		/* A real song: one whose name on Usenet was never put right, or one in
		 * a folder that cannot be opened or read once. */
		if (opens) {
			g_assert_cmpint(g_mkdir_with_parents(bonus, 0755), ==, 0);
			extra = g_build_filename(bonus, "...Bonus.flac", NULL);
			says = g_strdup("it holds a song the import did not take (Bonus/...Bonus.flac");
		} else {
			extra = g_build_filename(dir, "b1946ac92492d2347c6235b4d2611184", NULL);
			says = g_strdup("it holds a file the import did not take (b1946ac92492d2347c6235b4d2611184");
		}
		g_assert_true(g_file_get_contents(one, &bytes, &n, NULL));
		g_assert_true(g_file_set_contents(extra, bytes, (gssize)n, NULL));
	} else if (goes || strcmp(how[1], "arrives-below") == 0) {
		g_assert_cmpint(g_mkdir_with_parents(bonus, 0755), ==, 0);
		axis_test_write_named(bonus, "unseen.jpg", "made up");
		extra = g_build_filename(bonus, goes ? "unseen.jpg" : "arrived.jpg", NULL);
		if (!goes)
			says = g_strdup("something arrived in the folder while Axis deleted what it had accounted for "
				"(Bonus/arrived.jpg)");
	} else if (strcmp(how[1], "arrives") == 0) {
		extra = g_build_filename(dir, "arrived.jpg", NULL);
		says = g_strdup("something arrived in the folder while Axis deleted what it had accounted for (arrived.jpg)");
	} else if (strcmp(how[1], "swapped") == 0 || strcmp(how[1], "grown") == 0) {
		extra = g_build_filename(dir, "cover.jpg", NULL);
		says = g_strdup("something in the folder changed while Axis deleted what it had accounted for (cover.jpg)");
	} else if (strcmp(how[1], "replaced") == 0) {
		/* (Another folder of that name, with a picture.) */
		extra = g_build_filename(dir, "cover.jpg", NULL);
		says = g_strdup(strcmp(how[0], "move") == 0 ? "it is not the folder the import walked" :
			"the songs Axis imported from it are not in it any more");
	} else if (strcmp(how[1], "put-back") == 0) {
		/* (A song at the place of one that the import moved out is not the
		 * import's, whatever its inode.) */
		extra = g_build_filename(dir, "01 - Copperfen Nights.flac", NULL);
		says = g_strdup("it holds a song the import did not take (01 - Copperfen Nights.flac");
	} else if (strcmp(how[1], "other-inode") == 0) {
		/* (A song the import renamed has the very inode the download's had.) */
		extra = g_build_filename(dir, "cover.jpg", NULL);
		says = g_strdup("is not there as it was filed");
	} else if (stripped) {
		/* What a torrent of a person's own, no longer at the client, left: the
		 * folder's name alone tells that it is not the download's, for the
		 * picture is of a kind that goes with an album's. */
		extra = g_build_filename(dir, "The Saltmere Ledger.jpg", NULL);
		review_sparse(extra, 3 * 1024 * 1024);
		says = g_strdup("it is not named as the download is (" FLAC ")");
	}
	g_assert_nonnull(extra);
	if (stripped) {
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_TORRENT), &error));
		g_assert_no_error(error);
		axis_test_db_exec(fx->t->db, "UPDATE download_client SET kind = 'fixture'");
	}
	made = download(fx, album, name);
	if (stripped) {
		axis_test_db_exec(fx->t->db, "UPDATE download SET protocol = 'torrent', release_name = '" FLAC "'");
		axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'torrent'");
	}
	id = import_of(fx, made);
	review_c.what = how[1];
	review_c.dir = dir;
	axis_import_set_hook(fx->import, review_c_hook, fx);
	said = run(fx, id);
	if (strcmp(how[1], "missing") == 0) {
		assert_starts(said, "blocked music_part");
		g_free(said);
		said = answer(fx, album, id, NULL);
	}
	first = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	axis_import_set_hook(fx->import, NULL, NULL);
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("%s: %s | %s", (const gchar *)data, first, what);
	assert_starts(said, "imported");
	g_assert_cmpint(g_atomic_int_get(&fail_open) + g_atomic_int_get(&fail_look) + g_atomic_int_get(&fail_read) +
		g_atomic_int_get(&fail_library), ==, 0);
	if (once) {
		assert_starts(first, "waiting: ");
		assert_contains(first, strcmp(how[1], "library-once-goes") == 0 ? "the library cannot be looked at" :
			"not everything in it could be looked at");
	}
	g_assert_cmpint(g_file_test(extra, G_FILE_TEST_IS_REGULAR), ==, !goes);
	g_assert_cmpint(g_file_test(dir, G_FILE_TEST_IS_DIR), ==, !goes);
	assert_starts(what, goes ? "done: " : "left: ");
	if (!goes)
		assert_contains(what, says);
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));
}

/* ── The fourth review of pull request 293 ─────────────────────── */

static struct
{
	const gchar *what;
	gchar       *dir;
	gboolean     crashed;
} review_d;

static AxisImportHookVerdict
review_d_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	Fixture *fx = data;
	g_autofree gchar *first = g_build_filename(fx->music_dir, ALBUM_DIR "/01 - Copperfen Nights.flac", NULL);

	(void)import_id;
	(void)file_id;
	if (strcmp(review_d.what, "recovered") == 0) {
		if (g_strcmp0(step, "published") == 0 && !review_d.crashed) {
			review_d.crashed = TRUE;
			return AXIS_IMPORT_HOOK_CRASH;
		}
		/* (The first song's folder was flushed, or not, by now: the others' are.) */
		if (g_strcmp0(step, "temp") == 0)
			axis_volume_write_test_fail_folder_sync(FALSE);
	}
	if (g_strcmp0(step, "recorded") == 0) {
		/* The library's file, written over in place: the same name and inode. */
		if (strcmp(review_d.what, "emptied") == 0)
			g_assert_cmpint(truncate(first, 0), ==, 0);
		else if (strcmp(review_d.what, "cut") == 0)
			g_assert_cmpint(truncate(first, 5000), ==, 0);
	}
	if (g_strcmp0(step, "album_surveyed") == 0) {
		g_autofree gchar *away = download_dir(fx, "rescued");
		g_autofree gchar *scans = g_build_filename(review_d.dir, "Scans", NULL);

		if (strcmp(review_d.what, "moved-away") == 0)
			g_assert_cmpint(g_rename(review_d.dir, away), ==, 0);
		else if (strcmp(review_d.what, "scans-away") == 0)
			g_assert_cmpint(g_rename(scans, away), ==, 0);
	}
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * @data: how files are taken, whether tags are written, then what happens.  The
 * download's folder stays, with what is named in @extra, but for "control":
 *
 *  - "emptied", "cut": the library's file of the first song is written over in
 *    place, so that it has its inode still and not its size;
 *  - "unflushed": the library's folder cannot be flushed after a song got its
 *    name there;
 *  - "recovered": the run dies once the first song has its name, and the next
 *    run cannot flush that song's folder;
 *  - "moved-away", "scans-away": a person moves the download's folder, or one in
 *    it, somewhere else once everything in it is accounted for;
 *  - "double": a file as a Mac names its own, far larger than one of those;
 *    "double-edge" has one byte more than one of those may have.
 */
static void
test_review_d(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) how = g_strsplit(data, "/", 3);
	const gchar *w = how[2];
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *away = download_dir(fx, "rescued");
	g_autofree gchar *first = download_track(fx, FLAC, 1);
	g_autofree gchar *extra = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *what = NULL;
	gint64 album;
	gint64 id;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, how[0]);
	tags_on(fx, strcmp(how[1], "tags") == 0);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	make_tracks(fx, dir, tagged, 1, 12);
	leave_beside(dir);
	if (strcmp(w, "double") == 0) {
		extra = g_build_filename(dir, "._Bonus disc.rar", NULL);
		review_sparse(extra, 15 * 1024 * 1024);
	} else if (strcmp(w, "double-edge") == 0) {
		g_autofree gchar *most = g_build_filename(dir, "._cover.jpg", NULL);

		/* (Named first if it were not accounted for.) */
		review_sparse(most, 64 * 1024);
		extra = g_build_filename(dir, "._rip.log", NULL);
		review_sparse(extra, 64 * 1024 + 1);
	} else if (strcmp(w, "moved-away") == 0) {
		extra = g_build_filename(away, "cover.jpg", NULL);
	} else if (strcmp(w, "scans-away") == 0) {
		extra = g_build_filename(away, "back.jpg", NULL);
	} else {
		extra = g_strdup(first);
	}
	review_d.what = w;
	review_d.dir = dir;
	review_d.crashed = FALSE;
	axis_import_set_hook(fx->import, review_d_hook, fx);
	if (strcmp(w, "unflushed") == 0) {
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*could not be flushed*");
		axis_volume_write_test_fail_publish_sync(TRUE);
	}
	id = import_of(fx, download(fx, album, FLAC));
	if (strcmp(w, "recovered") == 0) {
		g_autoptr(GError) error = NULL;
		AxisImportReport report;

		memset(&report, 0, sizeof(report));
		g_assert_false(axis_import_run(fx->import, id, NULL, &report, &error));
		g_assert_true(review_d.crashed);
		axis_test_db_exec(fx->t->db, "UPDATE import SET retry_after = NULL");
		axis_volume_write_test_fail_folder_sync(TRUE);
	}
	said = run(fx, id);
	axis_volume_write_test_fail_folder_sync(FALSE);
	axis_volume_write_test_fail_publish_sync(FALSE);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	axis_import_set_hook(fx->import, NULL, NULL);
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') || ' modes: ' ||"
		" coalesce((SELECT string_agg(DISTINCT coalesce(f.mode, '-') || '/' || coalesce(f.source_state, '-'), ', ')"
		" FROM import_file f WHERE f.import_id = i.id), '-') FROM import i WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("%s: %s | extra there: %d", (const gchar *)data, what, g_file_test(extra, G_FILE_TEST_EXISTS));
	assert_starts(said, "imported");
	if (strcmp(w, "control") == 0) {
		assert_starts(what, "done: ");
		g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
		return;
	}
	g_assert_true(g_file_test(extra, G_FILE_TEST_IS_REGULAR));
	assert_starts(what, "left: ");
	if (strcmp(w, "unflushed") == 0 || strcmp(w, "recovered") == 0) {
		/* (The library has every song: the page does not say that it lacks one.) */
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE source_state = 'kept'"), ==,
			strcmp(w, "unflushed") == 0 ? 12 : 1);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE library_file_id IS NOT NULL"), ==, 12);
		assert_contains(what, "it holds a song (01 - Copperfen Nights.flac");
		assert_contains(what, "whose copy in the library Axis could not confirm was written safely to the disk");
	}
	if (strcmp(w, "double") == 0)
		assert_contains(what, "it holds a file the import did not take (._Bonus disc.rar");
	else if (strcmp(w, "double-edge") == 0)
		assert_contains(what, "it holds a file the import did not take (._rip.log");
}

static guint review_e_published;

/* The library's folder cannot be flushed from the second song on, and the run
 * dies once that song has its name, before the library knows of it. */
static AxisImportHookVerdict
review_e_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	(void)import_id;
	(void)file_id;
	(void)data;
	if (g_strcmp0(step, "published") != 0)
		return AXIS_IMPORT_HOOK_GO;
	axis_volume_write_test_fail_publish_sync(TRUE);
	return ++review_e_published == 2 ? AXIS_IMPORT_HOOK_CRASH : AXIS_IMPORT_HOOK_GO;
}

/*
 * The second song is kept (its copy's folder could not be flushed), and its run
 * dies.  @data, what the next run finds:
 *
 *  - "refiled": the song's library file is gone, so it is filed again, and
 *    flushed well: it is not kept any more, and the folder goes;
 *  - "refiled-unflushed": the same, and the flush fails again: it stays kept;
 *  - "resumed": its library file is there, and is not written again: it stays
 *    kept, though every flush goes well.
 */
static void
test_review_e(Fixture *fx, gconstpointer data)
{
	const gchar *w = data;
	gboolean good = strcmp(w, "refiled") == 0;
	g_autofree gchar *dir = download_dir(fx, FLAC);
	g_autofree gchar *second = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *what = NULL;
	g_autoptr(GError) error = NULL;
	AxisImportReport report;
	gint64 album;
	gint64 id;
	gint64 row;

	if (!tools(fx))
		return;
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK);
	tags_on(fx, TRUE);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	make_tracks(fx, dir, tagged, 1, 12);
	leave_beside(dir);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*could not be flushed*");
	id = import_of(fx, download(fx, album, FLAC));
	review_e_published = 0;
	axis_import_set_hook(fx->import, review_e_hook, fx);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_import_run(fx->import, id, NULL, &report, &error));
	axis_import_set_hook(fx->import, NULL, NULL);
	axis_volume_write_test_fail_publish_sync(strcmp(w, "refiled-unflushed") == 0);
	axis_test_db_exec(fx->t->db, "UPDATE import SET retry_after = NULL");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE source_state = 'kept'"), ==, 1);
	row = query_int(fx, "SELECT id FROM import_file WHERE source_state = 'kept' AND library_file_id IS NULL");
	second = q(fx, "SELECT dest_name FROM import_file WHERE id = %" G_GINT64_FORMAT, row);
	if (strcmp(w, "resumed") != 0) {
		g_autofree gchar *file = g_build_filename(fx->music_dir, ALBUM_DIR, second, NULL);

		g_assert_cmpint(g_unlink(file), ==, 0);
	}
	said = run(fx, id);
	axis_volume_write_test_fail_publish_sync(FALSE);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, NULL, NULL));
	what = q(fx, "SELECT coalesce(folder_removal, '-') || ': ' || coalesce(folder_removal_text, '-') || ' row: ' ||"
		" (SELECT coalesce(source_state, '-') FROM import_file WHERE id = %" G_GINT64_FORMAT ") FROM import", row);
	g_test_message("%s: %s", w, what);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE library_file_id IS NOT NULL"), ==, 12);
	assert_contains(what, good ? " row: -" : " row: kept");
	assert_starts(what, good ? "done: " : "left: ");
	g_assert_cmpint(g_file_test(dir, G_FILE_TEST_EXISTS), ==, !good);
	if (!good)
		assert_contains(what, "could not confirm was written safely to the disk");
}

/* An MP3 album as a store sells it: CBR at 160 kbit/s (which the profile
 * "MP3 for players" takes), an ID3v2.3 tag with the generator's frames. */
static const gchar *const tagged_mp3[] = {
	"-f", "mp3-160", "-a", "Bo Sample", "-A", "Copperfen Nights", "-g", AXIS_TEST_MB_B1, "-y", "2019", NULL
};

/*
 * Spec (music): An album is tagged (task 3.53).  Twelve MP3 or FLAC files
 * (@data: the format, then the way files are taken: "move", "hardlink", or
 * "copy", a move to a Music folder on a second disk) are filed with Axis's
 * tags: each track's title, the album's title and artist, the numbers and
 * totals, and MusicBrainz's ids of the release, the group and the
 * recording, read back by the tests' own reader.  Every other byte of each
 * download's file (its audio, the generator's frames or comments that Axis
 * does not own, such as the encoder's) is in the filed one, compared by the
 * tests byte for byte, never by the writer's proof.  Each song is a new
 * file, recorded as written with Axis's tags; the download's files are
 * deleted after a move (as after any move across disks), and as they came
 * after a link.
 */
static void
test_tags_filed(Fixture *fx, gconstpointer data)
{
	const gchar *how = data;
	gboolean mp3 = g_str_has_prefix(how, "mp3/");
	const gchar *take = strchr(how, '/') + 1;
	gboolean link = g_strcmp0(take, "hardlink") == 0;
	const gchar *release = mp3 ? MP3_RELEASE : FLAC;
	const gchar *ext = mp3 ? "mp3" : "flac";
	g_autoptr(GPtrArray) sources = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
	g_autoptr(GArray) inodes = g_array_new(FALSE, FALSE, sizeof(guint64));
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *mode = NULL;
	gint64 album;
	gint64 id;
	guint i;

	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	/* (The client keeps a completed job's files: Axis deletes them.) */
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	if (link) {
		import_set(fx, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK);
		/* (A client that names no folder for Axis keeps the download's
		 * folder, which this test then looks at.) */
		axis_test_download_fake_set_category_dir(fx->fake, NULL);
	}
	album = copperfen(fx);
	if (mp3)
		axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
			" 'MP3 for players')");
	if (g_strcmp0(take, "copy") == 0)
		second_disk(fx, album);
	dir = download_dir(fx, release);
	make_tracks(fx, dir, mp3 ? tagged_mp3 : tagged, 1, 12);
	for (i = 1; i <= 12; i++) {
		g_autofree gchar *source = track_file(fx, release, i, ext);
		GStatBuf st;

		g_ptr_array_add(sources, bytes_of(source));
		g_assert_cmpint(g_stat(source, &st), ==, 0);
		g_array_append_val(inodes, st.st_ino);
	}
	id = import_of(fx, download(fx, album, release));
	said = run(fx, id);
	assert_starts(said, "imported");
	mode = q(fx, "SELECT mode FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("the import's mode: %s", mode);
	g_assert_cmpstr(mode, ==, link ? "hardlink" : g_strcmp0(take, "copy") == 0 ? "move_copy" : "move");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis' AND tags_note IS NULL"), ==,
		12);
	/* A copy that moves where the import moves, a copy where it links. */
	{
		g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM import_file WHERE kind = 'audio' AND tagged"
			" AND untagged IS NULL AND dest_size > 0 AND mode = '%s'", link ? "copy" : "move_copy");

		g_assert_cmpint(query_int(fx, sql), ==, 12);
	}
	if (!link)
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio'"
			" AND source_state = 'deleted'"), ==, 12);
	for (i = 1; i <= 12; i++) {
		GBytes *in = g_ptr_array_index(sources, i - 1);
		g_autofree gchar *source = track_file(fx, release, i, ext);
		g_autofree gchar *rel = g_strdup_printf(ALBUM_DIR "/%02u - %s.%s", i, tracks[i - 1].title, ext);
		g_autofree gchar *filed = g_build_filename(fx->music_dir, rel, NULL);
		g_autofree gchar *recording = g_strdup_printf(RECORDING "%012u", i);
		g_autofree gchar *number = g_strdup_printf(mp3 ? "%u/12" : "%u", i);
		g_autoptr(GBytes) out = bytes_of(filed);
		g_autoptr(AxisTestTags) t = NULL;
		const guint8 *a;
		const guint8 *b;
		gsize a_n = 0;
		gsize b_n = 0;
		GStatBuf st;

		a = g_bytes_get_data(in, &a_n);
		b = g_bytes_get_data(out, &b_n);
		axis_test_tags_assert_kept(a, a_n, b, b_n, FALSE);
		t = axis_test_tags_read(b, b_n);
		g_assert_nonnull(t);
		g_assert_cmpint(g_stat(filed, &st), ==, 0);
		g_assert_cmpuint((guint64)st.st_ino, !=, g_array_index(inodes, guint64, i - 1));
		if (mp3) {
			g_assert_false(t->flac);
			g_assert_cmpuint(t->version, ==, 3);
			g_assert_cmpstr(axis_test_tags_value(t, "TIT2", NULL), ==, tracks[i - 1].title);
			g_assert_cmpstr(axis_test_tags_value(t, "TALB", NULL), ==, "Copperfen Nights");
			g_assert_cmpstr(axis_test_tags_value(t, "TPE1", NULL), ==, "Bo Sample");
			g_assert_cmpstr(axis_test_tags_value(t, "TPE2", NULL), ==, "Bo Sample");
			g_assert_cmpstr(axis_test_tags_value(t, "TRCK", NULL), ==, number);
			g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Album Id"), ==, AXIS_TEST_MB_C1);
			g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Release Group Id"), ==, AXIS_TEST_MB_B1);
			g_assert_cmpuint(axis_test_tags_count(t, "TXXX", "MusicBrainz Release Group Id"), ==, 1);
			g_assert_cmpstr(axis_test_tags_value(t, "UFID", "http://musicbrainz.org"), ==, recording);
			g_assert_cmpstr(axis_test_tags_value(t, "TXXX", "MusicBrainz Track Id"), ==, recording);
			/* The encoder's frame, the generator's, kept. */
			g_assert_true(g_str_has_prefix(axis_test_tags_value(t, "TSSE", NULL), "Lavf"));
		} else {
			g_assert_true(t->flac);
			g_assert_cmpstr(axis_test_tags_value(t, "TITLE", NULL), ==, tracks[i - 1].title);
			g_assert_cmpuint(axis_test_tags_count(t, "TITLE", NULL), ==, 1);
			g_assert_cmpstr(axis_test_tags_value(t, "ALBUM", NULL), ==, "Copperfen Nights");
			g_assert_cmpstr(axis_test_tags_value(t, "ARTIST", NULL), ==, "Bo Sample");
			g_assert_cmpstr(axis_test_tags_value(t, "ALBUMARTIST", NULL), ==, "Bo Sample");
			g_assert_cmpstr(axis_test_tags_value(t, "TRACKNUMBER", NULL), ==, number);
			g_assert_cmpstr(axis_test_tags_value(t, "TRACKTOTAL", NULL), ==, "12");
			g_assert_cmpstr(axis_test_tags_value(t, "MUSICBRAINZ_ALBUMID", NULL), ==, AXIS_TEST_MB_C1);
			g_assert_cmpstr(axis_test_tags_value(t, "MUSICBRAINZ_RELEASEGROUPID", NULL), ==, AXIS_TEST_MB_B1);
			g_assert_cmpuint(axis_test_tags_count(t, "MUSICBRAINZ_RELEASEGROUPID", NULL), ==, 1);
			g_assert_cmpstr(axis_test_tags_value(t, "MUSICBRAINZ_TRACKID", NULL), ==, recording);
			g_assert_cmpuint(axis_test_tags_count(t, "MUSICBRAINZ_TRACKID", NULL), ==, 1);
			g_assert_true(g_str_has_prefix(axis_test_tags_value(t, "ENCODER", NULL), "Lavf"));
		}
		/* The download's file: deleted after a move, as it came after a
		 * link. */
		if (link) {
			g_autoptr(GBytes) now = bytes_of(source);

			g_assert_true(g_bytes_equal(now, in));
		} else {
			g_assert_false(g_file_test(source, G_FILE_TEST_EXISTS));
		}
	}
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * Spec (music): The audio changed.  With the writer made to change one byte
 * of each written file's audio (the tests' hook), the proof refuses every
 * written file: every song is filed as it came (the download's very bytes),
 * its tags its own and why on its row, and no temporary file is left in
 * the album's folder.
 */
static void
test_tags_audio_changed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *source_hash = NULL;
	g_autofree gchar *filed_hash = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *tree = NULL;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE, NULL, NULL);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	source = download_track(fx, FLAC, 4);
	source_hash = file_hash(source);
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'own'"
		" AND tags_note = '" AUDIO_CHANGED "'"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE NOT tagged AND untagged IS NOT NULL"), ==,
		12);
	filed = g_build_filename(fx->music_dir, ALBUM_DIR "/04 - A Quiet Orchard.flac", NULL);
	filed_hash = file_hash(filed);
	g_assert_cmpstr(filed_hash, ==, source_hash);
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * Spec (music): The file read back is not the file proven.  With one byte
 * of each written file changed after the writer's proof, before its fstat()
 * (the tests' hook: no inode, size or time shows it, as with a fault of the
 * memory or the disk), the volume layer's reading back finds another
 * checksum than the one proven: every song is filed as it came by the
 * import's move (the download's very bytes), why on its row, no checksum
 * recorded of a written file, and no temporary file left.
 */
static void
test_tags_read_back_differs(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *source_hash = NULL;
	g_autofree gchar *filed_hash = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *tree = NULL;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_AFTER_PROOF, NULL, NULL);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	source = download_track(fx, FLAC, 4);
	source_hash = file_hash(source);
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'own'"
		" AND tags_note LIKE '%its checksum differs'"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND NOT tagged"
		" AND untagged LIKE '%read back from the disk is not the file that was proven%' AND mode = 'move'"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE tagged"), ==, 0);
	filed = g_build_filename(fx->music_dir, ALBUM_DIR "/04 - A Quiet Orchard.flac", NULL);
	filed_hash = file_hash(filed);
	g_assert_cmpstr(filed_hash, ==, source_hash);
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

static AxisImportHookVerdict
crash_hook(
	const gchar *step_name,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	Fixture *fx = data;

	(void)import_id;
	if (fx->crash_at != NULL && !fx->crashed && g_strcmp0(step_name, fx->crash_at) == 0) {
		g_autofree gchar *name = g_strdup_printf(".axis-partial-%" G_GINT64_FORMAT, file_id);
		g_autofree gchar *temp = g_build_filename(fx->music_dir, ALBUM_DIR, name, NULL);
		GStatBuf st;

		fx->crashed = TRUE;
		g_free(fx->crash_path);
		fx->crash_path = q(fx, "SELECT path FROM import_file WHERE id = %" G_GINT64_FORMAT, file_id);
		/* The written file under its temporary name, as the run left it. */
		fx->crash_ino = 0;
		fx->crash_mtime_ns = 0;
		if (g_stat(temp, &st) == 0) {
			fx->crash_ino = (guint64)st.st_ino;
			fx->crash_mtime_ns = (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec;
		}
		return fx->fail ? AXIS_IMPORT_HOOK_FAIL : AXIS_IMPORT_HOOK_CRASH;
	}
	return AXIS_IMPORT_HOOK_GO;
}

/* The file of the download at @path (as import_file records it) in the
 * library, under its name: its inode, its modification time and its size;
 * FALSE when it is not there.  (A run taken up again walks the download
 * anew: its rows are new ones.) */
static gboolean
filed_row(
	Fixture     *fx,
	const gchar *path_in_download,
	guint64     *ino,
	gint64      *mtime_ns,
	gint64      *size
){
	g_autofree gchar *name = q(fx, "SELECT dest_name FROM import_file WHERE path = '%s' ORDER BY id DESC LIMIT 1",
		path_in_download);
	g_autofree gchar *path = name != NULL ? g_build_filename(fx->music_dir, ALBUM_DIR, name, NULL) : NULL;
	GStatBuf st;

	if (path == NULL || g_stat(path, &st) != 0)
		return FALSE;
	*ino = (guint64)st.st_ino;
	*mtime_ns = (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec;
	*size = (gint64)st.st_size;
	return TRUE;
}

/* Runs import @id until the hook crashes it at @step: the path of the
 * download's file it crashed at. */
static const gchar *
crash_at(
	Fixture     *fx,
	gint64       id,
	const gchar *step
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;

	fx->crash_at = step;
	fx->crashed = FALSE;
	axis_import_set_hook(fx->import, crash_hook, fx);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_import_run(fx->import, id, NULL, &report, &error));
	g_assert_nonnull(error);
	g_assert_true(fx->crashed);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_nonnull(fx->crash_path);
	return fx->crash_path;
}

/*
 * Spec (music): A credit of several artists.  A track credited to two
 * artists, of a live album: its file has both artists' ids in the credit's
 * order, one comment each (as MusicBrainz Picard writes them in FLAC), and
 * the release's types, the primary first, in lower case; a track of one
 * artist has its one id.
 */
static void
test_tags_credits(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *track = NULL;
	g_autofree gchar *primary = NULL;
	g_autofree gchar *four = NULL;
	g_autofree gchar *five = NULL;
	g_autofree gchar *ids = NULL;
	g_autofree gchar *types = NULL;
	g_autofree gchar *expected_ids = NULL;
	g_autofree gchar *expected_types = NULL;
	g_autoptr(GBytes) b4 = NULL;
	g_autoptr(GBytes) b5 = NULL;
	g_autoptr(AxisTestTags) t4 = NULL;
	g_autoptr(AxisTestTags) t5 = NULL;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	album = copperfen(fx);
	first = q(fx, "SELECT ar.mbid FROM meta_music_credit c JOIN meta_music_artist ar ON ar.id = c.artist_id"
		" JOIN meta_music_release rel ON rel.title_id = c.title_id WHERE rel.mbid = '" AXIS_TEST_MB_C1 "'"
		" ORDER BY c.position LIMIT 1");
	g_assert_nonnull(first);
	track = q(fx, "SELECT t.id FROM meta_music_track t JOIN meta_music_release rel ON rel.id = t.release_id"
		" WHERE rel.mbid = '" AXIS_TEST_MB_C1 "' AND t.medium = 1 AND t.position = 4");
	g_assert_nonnull(track);
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_artist (mbid, name) VALUES"
		" ('a7000000-0000-4000-8000-000000000002', 'Ada Example')");
	{
		g_autofree gchar *one = g_strdup_printf("INSERT INTO meta_music_credit (track_id, position, artist_id,"
			" join_phrase) SELECT %s, 0, ar.id, ' feat. ' FROM meta_music_artist ar WHERE ar.mbid = '%s'", track,
			first);
		g_autofree gchar *two = g_strdup_printf("INSERT INTO meta_music_credit (track_id, position, artist_id)"
			" SELECT %s, 1, ar.id FROM meta_music_artist ar WHERE ar.mbid = 'a7000000-0000-4000-8000-000000000002'",
			track);

		axis_test_db_exec(fx->t->db, one);
		axis_test_db_exec(fx->t->db, two);
	}
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_group SET secondary_types = '{live}' WHERE title_id ="
		" (SELECT title_id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C1 "')");
	primary = q(fx, "SELECT g.primary_type FROM meta_music_group g JOIN meta_music_release rel"
		" ON rel.title_id = g.title_id WHERE rel.mbid = '" AXIS_TEST_MB_C1 "'");
	g_assert_nonnull(primary);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 12);
	four = q(fx, "SELECT dest_name FROM import_file WHERE kind = 'audio' AND dest_name LIKE '04 %%'");
	five = q(fx, "SELECT dest_name FROM import_file WHERE kind = 'audio' AND dest_name LIKE '05 %%'");
	g_assert_nonnull(four);
	g_assert_nonnull(five);
	{
		g_autofree gchar *p4 = g_build_filename(fx->music_dir, ALBUM_DIR, four, NULL);
		g_autofree gchar *p5 = g_build_filename(fx->music_dir, ALBUM_DIR, five, NULL);

		b4 = bytes_of(p4);
		b5 = bytes_of(p5);
	}
	t4 = axis_test_tags_read(g_bytes_get_data(b4, NULL), g_bytes_get_size(b4));
	t5 = axis_test_tags_read(g_bytes_get_data(b5, NULL), g_bytes_get_size(b5));
	ids = axis_test_tags_values(t4, "MUSICBRAINZ_ARTISTID", NULL);
	expected_ids = g_strconcat(first, "|a7000000-0000-4000-8000-000000000002", NULL);
	g_assert_cmpstr(ids, ==, expected_ids);
	g_assert_cmpuint(axis_test_tags_count(t4, "MUSICBRAINZ_ARTISTID", NULL), ==, 2);
	g_assert_nonnull(strstr(axis_test_tags_value(t4, "ARTIST", NULL), " feat. Ada Example"));
	g_assert_cmpstr(axis_test_tags_value(t5, "MUSICBRAINZ_ARTISTID", NULL), ==, first);
	g_assert_cmpuint(axis_test_tags_count(t5, "MUSICBRAINZ_ARTISTID", NULL), ==, 1);
	types = axis_test_tags_values(t5, "RELEASETYPE", NULL);
	expected_types = g_strconcat(primary, "|live", NULL);
	g_assert_cmpstr(types, ==, expected_types);
	g_assert_cmpuint(axis_test_tags_count(t5, "RELEASETYPE", NULL), ==, 2);
}

/*
 * (Task 8.2, R5.)  The fields of a song read from the database are those the
 * import gave the writer: the download's bytes, written with them again, are
 * the filed file's, byte for byte, for each song of an album, one of which
 * is credited to two artists; and of an album credited to Various Artists
 * (@data "various").  Reading them changes nothing; a song without a track,
 * and one that is gone, give none and say why.
 */
static void
test_tags_fields_from_database(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *day;
		const gchar *precision;
		const gchar *expected;
	} firsts[] = { { "'2018-11-02'", "'day'", "2018-11-02" }, { "'2018-11-01'", "'month'", "2018-11" },
		{ "'2018-01-01'", "'year'", "2018" }, { "NULL", "NULL", "2018" } };
	gboolean various = g_strcmp0(data, "various") == 0;
	gboolean mp3 = g_strcmp0(data, "mp3") == 0;
	const gchar *release = mp3 ? MP3_RELEASE : FLAC;
	const gchar *ext = mp3 ? "mp3" : "flac";
	g_autoptr(GPtrArray) sources = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *why = NULL;
	AxisMusicTagFields f;
	gint64 album;
	gint64 song = 0;
	guint i;

	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	if (mp3)
		axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
			" 'MP3 for players')");
	if (various)
		axis_test_db_exec(fx->t->db, "UPDATE meta_music_credit SET credited = 'Various Artists' WHERE title_id ="
			" (SELECT title_id FROM meta_music_release WHERE mbid = '" AXIS_TEST_MB_C1 "')");
	/* Track 4 by two artists. */
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_artist (mbid, name) VALUES"
		" ('a7000000-0000-4000-8000-000000000002', 'Ada Example')");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_music_credit (track_id, position, artist_id, join_phrase)"
		" SELECT t.id, p.n, ar.id, CASE p.n WHEN 0 THEN ' feat. ' END FROM meta_music_track t"
		" JOIN meta_music_release rel ON rel.id = t.release_id CROSS JOIN (VALUES (0), (1)) p (n)"
		" JOIN meta_music_artist ar ON ar.mbid = CASE p.n WHEN 1 THEN 'a7000000-0000-4000-8000-000000000002'"
		" ELSE (SELECT a.mbid FROM meta_music_credit c JOIN meta_music_artist a ON a.id = c.artist_id"
		"  WHERE c.title_id = rel.title_id ORDER BY c.position LIMIT 1) END"
		" WHERE rel.mbid = '" AXIS_TEST_MB_C1 "' AND t.medium = 1 AND t.position = 4");
	dir = download_dir(fx, release);
	make_tracks(fx, dir, mp3 ? tagged_mp3 : tagged, 1, 12);
	for (i = 1; i <= 12; i++) {
		g_autofree gchar *source = track_file(fx, release, i, ext);

		g_ptr_array_add(sources, bytes_of(source));
	}
	said = run(fx, import_of(fx, download(fx, album, release)));
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 12);
	before = q(fx, "SELECT string_agg(f::text, '' ORDER BY f.id) FROM music_file f");
	for (i = 1; i <= 12; i++) {
		GBytes *in = g_ptr_array_index(sources, i - 1);
		g_autofree gchar *sql = g_strdup_printf("SELECT f.id FROM music_file f JOIN meta_music_track t"
			" ON t.id = f.track_id WHERE t.position = %u", i);
		g_autofree gchar *rel = g_strdup_printf("%s/%02u - %s.%s", various ?
			"Various Artists/Copperfen Nights (2019)" : ALBUM_DIR, i, tracks[i - 1].title, ext);
		g_autofree gchar *filed = g_build_filename(fx->music_dir, rel, NULL);
		g_autofree gchar *copy = g_build_filename(fx->disk, "song-in", NULL);
		g_autofree gchar *again = g_build_filename(fx->disk, "song-out", NULL);
		g_autofree gchar *sum = NULL;
		g_autoptr(GBytes) out = NULL;
		g_autoptr(GBytes) wanted = NULL;
		struct stat proven;
		gint source;
		gint target;

		song = query_int(fx, sql);
		if (!axis_music_file_tag_fields(fx->music, song, &f, &why, NULL))
			g_error("track %u: %s", i, why);
		g_assert_null(why);
		g_assert_cmpstr(f.title, ==, tracks[i - 1].title);
		g_assert_cmpstr(f.album_artist, ==, various ? "Various Artists" : "Bo Sample");
		g_assert_true(f.compilation == various);
		g_assert_cmpuint(g_strv_length(f.artist_ids), ==, i == 4 ? 2 : 1);
		g_assert_true(g_file_set_contents(copy, g_bytes_get_data(in, NULL), (gssize)g_bytes_get_size(in), NULL));
		source = open(copy, O_RDONLY | O_CLOEXEC);
		target = open(again, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		g_assert_cmpint(source, >=, 0);
		g_assert_cmpint(target, >=, 0);
		if (!axis_music_tag_write(NULL, &f, source, target, &proven, &sum, &why))
			g_error("track %u: %s", i, why);
		close(source);
		close(target);
		out = bytes_of(again);
		wanted = bytes_of(filed);
		if (!g_bytes_equal(out, wanted))
			g_error("track %u is not the file the import filed", i);
		axis_music_tag_fields_clear(&f);
	}
	after = q(fx, "SELECT string_agg(f::text, '' ORDER BY f.id) FROM music_file f");
	g_assert_cmpstr(after, ==, before);
	/* The album's first release date is as precise as Axis has it, and the
	 * date its year, whatever the edition's (2019) is; neither where Axis
	 * does not know it. */
	for (i = 0; i < G_N_ELEMENTS(firsts); i++) {
		g_autofree gchar *sql = g_strdup_printf("UPDATE meta_title SET year = 2018, release_date = %s, date_precision = %s"
			" WHERE id = (SELECT title_id FROM music_album WHERE id = %" G_GINT64_FORMAT ")", firsts[i].day,
			firsts[i].precision, album);

		axis_test_db_exec(fx->t->db, sql);
		if (!axis_music_file_tag_fields(fx->music, song, &f, &why, NULL))
			g_error("%s: %s", firsts[i].expected, why);
		g_assert_cmpstr(f.original_date, ==, firsts[i].expected);
		g_assert_cmpstr(f.date, ==, "2018");
		axis_music_tag_fields_clear(&f);
	}
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET year = NULL, release_date = NULL, date_precision = NULL");
	if (!axis_music_file_tag_fields(fx->music, song, &f, &why, NULL))
		g_error("no first release: %s", why);
	g_assert_null(f.original_date);
	g_assert_null(f.date);
	axis_music_tag_fields_clear(&f);
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE music_file SET track_id = NULL WHERE id = %" G_GINT64_FORMAT,
			song);

		axis_test_db_exec(fx->t->db, sql);
	}
	g_assert_false(axis_music_file_tag_fields(fx->music, song, &f, &why, NULL));
	g_assert_cmpstr(why, ==, "it is not matched to a track");
	g_assert_null(f.title);
	g_clear_pointer(&why, g_free);
	g_assert_false(axis_music_file_tag_fields(fx->music, G_GINT64_CONSTANT(987654321), &f, &why, NULL));
	g_assert_cmpstr(why, ==, "it is no song of an album any more");
	g_assert_null(f.title);
}

/*
 * Spec (music): The date is the album's first year.  An edition of 2019 of an
 * album that first came out on 2018-10-08: each file that the import writes
 * has the date 2018 and the whole first date as its original date (ID3v2.3
 * holds its year), and a comparison of the album then plans no date.
 */
static void
test_tags_first_year(Fixture *fx, gconstpointer data)
{
	const gboolean mp3 = g_strcmp0(data, "mp3") == 0;
	const gchar *release = mp3 ? MP3_RELEASE : FLAC;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *planned = NULL;
	g_autoptr(GError) error = NULL;
	gint64 album;
	gint64 plan = 0;
	guint i;

	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	album = copperfen(fx);
	if (mp3)
		axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
			" 'MP3 for players')");
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET year = 2018, release_date = '2018-10-08',"
		" date_precision = 'day' WHERE provider_id = '" AXIS_TEST_MB_B1 "'");
	g_assert_cmpint(query_int(fx, "SELECT extract(year FROM release_date)::integer FROM meta_music_release"
		" WHERE mbid = '" AXIS_TEST_MB_C1 "'"), ==, 2019);
	dir = download_dir(fx, release);
	make_tracks(fx, dir, mp3 ? tagged_mp3 : tagged, 1, 12);
	said = run(fx, import_of(fx, download(fx, album, release)));
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 12);
	for (i = 1; i <= 12; i++) {
		g_autofree gchar *rel = g_strdup_printf("Bo Sample/Copperfen Nights (2018)/%02u - %s.%s", i,
			tracks[i - 1].title, mp3 ? "mp3" : "flac");
		g_autofree gchar *filed = g_build_filename(fx->music_dir, rel, NULL);
		g_autoptr(GBytes) out = bytes_of(filed);
		g_autoptr(AxisTestTags) t = axis_test_tags_read(g_bytes_get_data(out, NULL), g_bytes_get_size(out));

		g_assert_nonnull(t);
		g_assert_cmpstr(axis_test_tags_value(t, mp3 ? "TYER" : "DATE", NULL), ==, "2018");
		g_assert_cmpuint(axis_test_tags_count(t, "TDAT", NULL), ==, 0);
		g_assert_cmpstr(axis_test_tags_value(t, mp3 ? "TORY" : "ORIGINALDATE", NULL), ==, mp3 ? "2018" : "2018-10-08");
	}
	/* Compared, with the release certain. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET chosen_release_id = (SELECT id FROM meta_music_release"
		" WHERE mbid = '" AXIS_TEST_MB_C1 "')");
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALBUM, album, "alice", &plan, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_compare(fx->music, query_int(fx, "SELECT id FROM music_tag_album"), NULL, &error));
	g_assert_no_error(error);
	state = q(fx, "SELECT concat_ws(' ', state, reason, certain_by) FROM music_tag_album");
	g_assert_cmpstr(state, ==, "planned person");
	planned = q(fx, "SELECT string_agg(DISTINCT concat_ws(' ', field, action, before, after), ',') FROM music_tag_change"
		" WHERE field = 'date'");
	g_assert_cmpstr(planned, ==, "date same 2018 2018");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_change WHERE field IN ('date', 'original_date')"
		" AND action <> 'same'"), ==, 0);
}

/*
 * A copy whose checksum was never recorded (as a row of a written file left
 * before its reading back was compared): the download's file of it is not
 * deleted after a move, by the hourly cleanup either, whatever the inode and
 * the size of the library's file say; the others, compared, are.
 */
static void
test_tags_unverified_kept(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *note = NULL;
	AxisImportCleanupReport report;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	/* (The client keeps a completed job's files: Axis deletes them.) */
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	source = download_track(fx, FLAC, 4);
	id = import_of(fx, download(fx, album, FLAC));
	/* The run dies once the import is recorded, before the download's
	 * files are deleted. */
	{
		AxisImportReport run_report;

		fx->crash_at = "recorded";
		fx->crashed = FALSE;
		axis_import_set_hook(fx->import, crash_hook, fx);
		memset(&run_report, 0, sizeof(run_report));
		g_assert_false(axis_import_run(fx->import, id, NULL, &run_report, &error));
		g_assert_true(fx->crashed);
		g_clear_error(&error);
		axis_import_set_hook(fx->import, NULL, NULL);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND tagged"
		" AND checksum IS NOT NULL AND source_state = 'pending'"), ==, 12);
	axis_test_db_exec(fx->t->db, "UPDATE import_file SET checksum = NULL WHERE kind = 'audio' AND path LIKE '%04 %'");
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(fx->import, 0, &report, &error));
	g_assert_no_error(error);
	{
		g_autofree gchar *states = q(fx, "SELECT string_agg(coalesce(f.source_state, '-') || ' ' || i.state || ' ' ||"
			" coalesce(i.client_removal, '-'), ', ') FROM import_file f JOIN import i ON i.id = f.import_id"
			" WHERE f.kind = 'audio'");

		g_test_message("after the cleanup: %s", states);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio'"
		" AND source_state = 'deleted'"), ==, 11);
	note = q(fx, "SELECT note FROM import_file WHERE kind = 'audio' AND source_state = 'kept'");
	g_assert_nonnull(note);
	g_assert_nonnull(strstr(note, "never recorded as read back from the disk"));
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * A run that dies while a song's written file is under its temporary name
 * (@data "tagged": after the write, before its checksum is recorded), or
 * as the write begins ("tagging"): the run taken up again leaves no
 * temporary file, and files every song with Axis's tags.  The written file
 * left at "tagged" was never read back and found whole, and the download
 * still has the song: it is removed and the song written again (a file of
 * its own, written after the crash), never given its name as it was found.
 */
static void
test_tags_part_way(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *tree = NULL;
	const gchar *row;
	gint64 album;
	gint64 id;

	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	id = import_of(fx, download(fx, album, FLAC));
	row = crash_at(fx, id, data);
	if (g_strcmp0(data, "tagged") == 0)
		g_assert_cmpuint(fx->crash_ino, >, 0);
	said = run(fx, id);
	assert_starts(said, "imported");
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 12);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	if (g_strcmp0(data, "tagged") == 0) {
		guint64 ino = 0;
		gint64 mtime = 0;
		gint64 size = 0;

		g_assert_true(filed_row(fx, row, &ino, &mtime, &size));
		/* Written again: not the file left (whose inode a new file may be
		 * given again, so its time too). */
		g_assert_true(ino != fx->crash_ino || mtime != fx->crash_mtime_ns);
		g_assert_cmpint(mtime, >, fx->crash_mtime_ns);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE tagged AND dest_size > 0"), ==, 12);
	}
}

/*
 * A run that dies after a song's written file was read back and its
 * checksum recorded ("copied"), its download's file then deleted by
 * someone: the written file is the song's only copy, and a whole one.
 * The run taken up again gives it its name as it was found (the very file
 * the crashed run wrote, its inode and its time), never removes it, and
 * leaves no temporary file; the download brings the other 11 songs, which
 * the import asks about and, told yes, files with Axis's tags.  (The song
 * given its name is not linked to the album by the import: the decision of
 * the units goes by the download's files, and its file is gone; a scan of
 * the library finds it.)
 */
static void
test_tags_verified_download_gone(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *tree = NULL;
	g_autofree gchar *question = NULL;
	const gchar *row;
	gint64 album;
	gint64 id;
	guint64 ino = 0;
	gint64 mtime = 0;
	gint64 size = 0;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	id = import_of(fx, download(fx, album, FLAC));
	row = crash_at(fx, id, "copied");
	g_assert_cmpuint(fx->crash_ino, >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE checksum IS NOT NULL AND tagged"
		" AND dest_size > 0"), ==, 1);
	{
		g_autofree gchar *source = g_build_filename(dir, row, NULL);

		g_assert_cmpint(g_unlink(source), ==, 0);
	}
	said = run(fx, id);
	assert_starts(said, "blocked music_part: The download brings 11 of the 12 songs Copperfen Nights lacks.");
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
	g_assert_true(filed_row(fx, row, &ino, &mtime, &size));
	/* The very file the crashed run wrote and read back. */
	g_assert_cmpuint(ino, ==, fx->crash_ino);
	g_assert_cmpint(mtime, ==, fx->crash_mtime_ns);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE step = 'published' AND tagged"), ==, 1);
	question = question_of(fx, id);
	g_assert_true(axis_music_file_held(fx->music, album, id, question, NULL, "root", &error));
	g_assert_no_error(error);
	g_free(said);
	said = run(fx, id);
	assert_starts(said, "imported");
	g_free(tree);
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 11);
	g_assert_true(filed_row(fx, row, &ino, &mtime, &size));
	g_assert_cmpuint(ino, ==, fx->crash_ino);
	g_assert_cmpint(mtime, ==, fx->crash_mtime_ns);
}

/*
 * The deletion after a run taken up again: a run that dies once a song
 * was given its name ("published"), its download's file not yet deleted;
 * the run taken up again files the rest, and every download's file is
 * deleted after the import, each against the size of the written file
 * recorded for it (none kept for a size of the download's).
 */
static void
test_tags_deleted_after_recovery(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *mode = NULL;
	gint64 album;
	gint64 id;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	/* (The client keeps a completed job's files when it removes the job, as
	 * SABnzbd does: Axis deletes them.) */
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	id = import_of(fx, download(fx, album, FLAC));
	(void)crash_at(fx, id, "published");
	said = run(fx, id);
	assert_starts(said, "imported");
	mode = q(fx, "SELECT mode FROM import WHERE id = %" G_GINT64_FORMAT, id);
	if (g_strcmp0(mode, "move") != 0) {
		g_test_skip("the import does not move its files here");
		return;
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND mode = 'move_copy'"
		" AND source_state = 'deleted'"), ==, 12);
	for (i = 1; i <= 12; i++) {
		g_autofree gchar *source = download_track(fx, FLAC, i);
		g_autofree gchar *path = g_path_get_basename(source);
		guint64 ino = 0;
		gint64 mtime = 0;
		gint64 size = 0;
		gint64 recorded;
		g_autofree gchar *sql = NULL;

		g_assert_false(g_file_test(source, G_FILE_TEST_EXISTS));
		g_assert_true(filed_row(fx, path, &ino, &mtime, &size));
		sql = g_strdup_printf("SELECT dest_size FROM import_file WHERE path = '%s' ORDER BY id DESC LIMIT 1", path);
		recorded = query_int(fx, sql);
		g_assert_cmpint(recorded, ==, size);
	}
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * Nothing of an earlier filing stays on a song's row: a song written with
 * its tags whose filing then fails (after its checksum and size were
 * recorded, "copied") is tried again by the next run with "Write tags at
 * import" off; filed as it came, its row says it was not written with tags
 * and records no size of a written file, and its song in the album says
 * its tags are its own.  The other songs were filed with Axis's tags.
 */
static void
test_tags_refiled_untagged(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autoptr(GError) error = NULL;
	AxisImportReport report;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	id = import_of(fx, download(fx, album, FLAC));
	fx->crash_at = "copied";
	fx->crashed = FALSE;
	fx->fail = TRUE;
	axis_import_set_hook(fx->import, crash_hook, fx);
	memset(&report, 0, sizeof(report));
	(void)axis_import_run(fx->import, id, NULL, &report, &error);
	g_clear_error(&error);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_true(fx->crashed);
	said = q(fx, "SELECT state || ' ' || coalesce(reason, '-') FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("after the failure: %s", said);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE tagged AND dest_size > 0"
		" AND library_file_id IS NULL"), ==, 1);
	tags_on(fx, FALSE);
	g_free(said);
	said = run(fx, id);
	assert_starts(said, "imported");
	/* The other 11 were filed with their tags by the first run. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND library_file_id IS NOT NULL"
		" AND tagged AND dest_size > 0"), ==, 11);
	{
		g_autofree gchar *row = q(fx, "SELECT (NOT tagged AND untagged IS NULL AND dest_size IS NULL"
			" AND library_file_id IS NOT NULL)::text FROM import_file WHERE path = '%s' ORDER BY id DESC LIMIT 1",
			fx->crash_path);

		g_assert_cmpstr(row, ==, "true");
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'own' AND tags_note IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 11);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * An empty file is no copy: a run that dies once a song was given its name
 * ("published"); then its file in the library is found empty, and so is
 * the size recorded of it.  The run taken up again files the rest, and the
 * download's file of that song is kept (the library's is no copy of it),
 * saying why; the others are deleted.
 */
static void
test_tags_empty_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *mode = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *state = NULL;
	const gchar *row;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	id = import_of(fx, download(fx, album, FLAC));
	row = crash_at(fx, id, "published");
	mode = q(fx, "SELECT mode FROM import_file WHERE path = '%s'", row);
	if (g_strcmp0(mode, "move_copy") != 0) {
		g_test_skip("the import does not move its files here");
		return;
	}
	name = q(fx, "SELECT dest_name FROM import_file WHERE path = '%s'", row);
	filed = g_build_filename(fx->music_dir, ALBUM_DIR, name, NULL);
	/* (Cut in place: the same file, the inode recorded.) */
	g_assert_cmpint(truncate(filed, 0), ==, 0);
	g_free(q(fx, "UPDATE import_file SET dest_size = 0 WHERE path = '%s' RETURNING id", row));
	said = run(fx, id);
	assert_starts(said, "imported");
	source = g_build_filename(dir, row, NULL);
	g_assert_true(g_file_test(source, G_FILE_TEST_IS_REGULAR));
	state = q(fx, "SELECT source_state || ': ' || coalesce(note, '') FROM import_file WHERE path = '%s'"
		" ORDER BY id DESC LIMIT 1", row);
	assert_starts(state, "kept: The download's file was kept: the file in the library was recorded as empty");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND source_state = 'deleted'"),
		==, 11);
}

/*
 * Spec (music): Filed without tags, by links.  With "hardlink" as the way
 * files are taken (on one disk), and the writer made to change one byte of
 * each written file's audio: every song is filed as it came by a hard link (the
 * download's very file, its inode), saying why, and the download keeps its
 * files.
 */
static void
test_tags_untagged_hardlink(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *filed = NULL;
	GStatBuf src_st;
	GStatBuf filed_st;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK);
	/* (So the download's folder stays, to be looked at.) */
	axis_test_download_fake_set_category_dir(fx->fake, NULL);
	axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE, NULL, NULL);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	source = download_track(fx, FLAC, 4);
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND mode = 'hardlink'"
		" AND NOT tagged AND untagged IS NOT NULL AND dest_size IS NULL"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'own'"
		" AND tags_note = '" AUDIO_CHANGED "'"), ==, 12);
	filed = g_build_filename(fx->music_dir, ALBUM_DIR "/04 - A Quiet Orchard.flac", NULL);
	g_assert_cmpint(g_stat(source, &src_st), ==, 0);
	g_assert_cmpint(g_stat(filed, &filed_st), ==, 0);
	g_assert_cmpuint((guint64)filed_st.st_ino, ==, (guint64)src_st.st_ino);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * Spec (music): Filed without tags, by copies.  The Music folder on a
 * second disk (a move is a verified copy, and the download's file deleted
 * after): with the writer made to change one byte of each written file's
 * audio, every song is filed as it came by a byte copy (the download's very bytes),
 * saying why, no size of a written file recorded for it, and the
 * download's files deleted after the import as after any move across
 * disks.
 */
static void
test_tags_untagged_copy(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *source_hash = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *filed_hash = NULL;
	g_autofree gchar *mode = NULL;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_AUDIO_BYTE, NULL, NULL);
	album = copperfen(fx);
	second_disk(fx, album);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	source = download_track(fx, FLAC, 4);
	source_hash = file_hash(source);
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	assert_starts(said, "imported");
	mode = q(fx, "SELECT mode FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_test_message("the import's mode: %s", mode);
	g_assert_true(g_strcmp0(mode, "move_copy") == 0 || g_strcmp0(mode, "copy") == 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND mode = (SELECT i.mode FROM import i WHERE i.id = import_file.import_id)"
		" AND NOT tagged AND untagged IS NOT NULL AND dest_size IS NULL"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'own'"
		" AND tags_note = '" AUDIO_CHANGED "'"), ==, 12);
	filed = g_build_filename(fx->music_dir, ALBUM_DIR "/04 - A Quiet Orchard.flac", NULL);
	filed_hash = file_hash(filed);
	g_assert_cmpstr(filed_hash, ==, source_hash);
	if (g_strcmp0(mode, "move_copy") == 0) {
		g_assert_false(g_file_test(source, G_FILE_TEST_EXISTS));
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio'"
			" AND source_state = 'deleted'"), ==, 12);
	}
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/*
 * Spec (music): No room for the tagged copies.  On one disk a song written
 * with its tags is a copy where it would be moved: with more free space to
 * keep than the disk has ("Free space to keep when copying"), the album is
 * filed as it came, each song moved (its inode the download's), the disk
 * not filled, and each song's row saying why.
 */
static void
test_tags_no_room(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *mode = NULL;
	GStatBuf src_st;
	GStatBuf filed_st;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	import_set(fx, AXIS_IMPORT_SETTING_FREE_FLOOR, "8000000GiB");
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	source = download_track(fx, FLAC, 4);
	g_assert_cmpint(g_stat(source, &src_st), ==, 0);
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	assert_starts(said, "imported");
	mode = q(fx, "SELECT mode FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_true(g_strcmp0(mode, "move") == 0 || g_strcmp0(mode, "hardlink") == 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND mode = (SELECT i.mode FROM import i WHERE i.id = import_file.import_id)"
		" AND NOT tagged AND dest_size IS NULL AND untagged LIKE 'there was no room on % for the copies that"
		" writing the tags makes (%Free space to keep when copying%'"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'own'"
		" AND tags_note LIKE 'there was no room on %'"), ==, 12);
	filed = g_build_filename(fx->music_dir, ALBUM_DIR "/04 - A Quiet Orchard.flac", NULL);
	g_assert_cmpint(g_stat(filed, &filed_st), ==, 0);
	g_assert_cmpuint((guint64)filed_st.st_ino, ==, (guint64)src_st.st_ino);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
}

/* A job for a run of the import, which a test stops. */
static AxisJobContext *
job_context(Fixture *fx)
{
	g_autoptr(JsonObject) payload = json_object_new();
	AxisJobClaim claim;

	memset(&claim, 0, sizeof(claim));
	claim.id = 1;
	claim.kind = (gchar *)"import.run";
	claim.queue = (gchar *)"default";
	claim.payload = (gchar *)"{}";
	claim.attempt = 1;
	claim.max_attempts = 1;
	claim.lease_token = (gchar *)"00000000-0000-0000-0000-000000000000";
	return axis_job_context_new(&claim, payload, fx->t->pool, NULL, NULL, NULL);
}

typedef struct
{
	AxisJobContext *context;
	const gchar    *at;
	gboolean        stopped;
} StopAt;

/* The writer's step @at of the first song (its progress, the tests' hook):
 * the job stopped there, as Axis shutting down stops it. */
static void
stop_at_step(
	gpointer     data,
	const gchar *step
){
	StopAt *s = data;

	if (!s->stopped && g_strcmp0(step, s->at) == 0) {
		s->stopped = TRUE;
		axis_job_context_stop(s->context, AXIS_JOB_STOP_SHUTDOWN);
	}
}

/* The import's step @at of the first song (its hook), likewise. */
static AxisImportHookVerdict
stop_at_hook(
	const gchar *step_name,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	(void)import_id;
	(void)file_id;
	stop_at_step(data, step_name);
	return AXIS_IMPORT_HOOK_GO;
}

/* How many lines of @tree name a file ending in @suffix (a space, then
 * its size, follows a file's name). */
static guint
files_in(
	const gchar *tree,
	const gchar *suffix
){
	g_autofree gchar *needle = g_strdup_printf("%s ", suffix);
	const gchar *p = tree;
	guint n = 0;

	while ((p = strstr(p, needle)) != NULL) {
		n++;
		p += strlen(needle);
	}
	return n;
}

/*
 * Spec (music): Axis stops while a song is written.  The job of the
 * import is stopped (Axis shutting down) as the writer writes the first
 * song (@data "write"), as it proves it ("proof"), or once it is proven,
 * as the written file is to be read back ("proven"): the run ends there,
 * stopped; that song is not filed, as it came or otherwise, and no
 * temporary file is left.  A stop that comes while the written file is
 * read back is seen once it is (the import's step "tagged", which nothing
 * between them looks for a stop before): the song is filed with its tags
 * and recorded so, and the run ends after it.  Either way each song in the
 * Music folder is one its row records as filed, none is recorded as filed
 * without tags, and the run taken up again files every song with Axis's
 * tags.  (The stop must be the job's: without the import's look for it,
 * the stopped write is a refusal, and its song filed as it came.)
 */
static void
test_tags_stopped(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gchar *at = data;
	gboolean read_back = g_strcmp0(at, "tagged") == 0;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *tree = NULL;
	AxisImportReport report;
	AxisJobContext *context;
	StopAt stop;
	gint64 album;
	gint64 id;
	gint64 published;

	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	id = import_of(fx, download(fx, album, FLAC));
	context = job_context(fx);
	memset(&stop, 0, sizeof(stop));
	stop.context = context;
	stop.at = at;
	if (read_back)
		axis_import_set_hook(fx->import, stop_at_hook, &stop);
	else
		axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_NONE, stop_at_step, &stop);
	memset(&report, 0, sizeof(report));
	g_assert_false(axis_import_run(fx->import, id, context, &report, &error));
	axis_import_set_hook(fx->import, NULL, NULL);
	axis_music_set_tag_hooks_for_test(fx->music, AXIS_MUSIC_TAG_TAMPER_NONE, NULL, NULL);
	axis_job_context_unref(context);
	g_assert_true(stop.stopped);
	g_test_message("the run stopped: %s", error != NULL ? error->message : "?");
	g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
	g_clear_error(&error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE untagged IS NOT NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags <> 'axis'"), ==, 0);
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
	published = query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND step = 'published'"
		" AND tagged");
	g_test_message("songs filed before the stop: %" G_GINT64_FORMAT, published);
	g_assert_cmpint((gint64)files_in(tree, ".flac"), ==, published);
	if (read_back)
		g_assert_cmpint(published, >=, 1);
	else
		g_assert_cmpint(published, ==, 0);
	/* Taken up again. */
	said = run(fx, id);
	assert_starts(said, "imported");
	g_free(tree);
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
	g_assert_cmpuint(files_in(tree, ".flac"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE untagged IS NOT NULL"), ==, 0);
}

/*
 * Spec (music): An Ogg, Opus or M4A album.  Axis writes tags into MP3 and
 * FLAC files only: an album of Opus files (for a profile that takes Opus)
 * is filed as it came, the download's very bytes, each song's row saying
 * why; the album is in the library.
 */
static void
test_tags_other_format(Fixture *fx, gconstpointer data)
{
	static const gchar *const opus[] = { "-f", "opus-96", "-a", "Bo Sample", "-A", "Copperfen Nights", "-g",
		AXIS_TEST_MB_B1, "-r", RECORDING, "-y", "2019", NULL };
	const gchar *release = "Bo Sample - Copperfen Nights (2019) [Opus]";
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *source_hash = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *filed_hash = NULL;
	gint64 album;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	import_set(fx, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK);
	album = copperfen(fx);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_profile (name, formats, preferred, kept_as) VALUES ('Opus',"
		" ARRAY['Opus'], 1, ARRAY['fetched'])");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
		" 'Opus')");
	dir = download_dir(fx, release);
	make_tracks(fx, dir, opus, 1, 12);
	source = track_file(fx, release, 4, "opus");
	source_hash = file_hash(source);
	said = run(fx, import_of(fx, download(fx, album, release)));
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'own'"
		" AND tags_note = '" AXIS_MUSIC_TAG_NOT_WRITTEN "'"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE kind = 'audio' AND NOT tagged"
		" AND untagged = '" AXIS_MUSIC_TAG_NOT_WRITTEN "' AND mode = 'hardlink'"), ==, 12);
	filed = g_build_filename(fx->music_dir, ALBUM_DIR "/04 - A Quiet Orchard.opus", NULL);
	filed_hash = file_hash(filed);
	g_assert_cmpstr(filed_hash, ==, source_hash);
	g_assert_cmpint(state_of(fx, album, &reason), ==, AXIS_ALBUM_IN_LIBRARY);
}

/*
 * Spec (music): Files already in a library.  The album's folder holds a
 * person's songs; filed beside them with Axis's tags, the new songs are
 * written and the person's files are not (the same names, sizes and
 * inodes).  The three songs the person has are skipped (stage 4's File
 * these songs beside them), so nine are written.
 */
static void
test_tags_library_untouched(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = g_build_filename(fx->music_dir, ALBUM_DIR, NULL);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autoptr(GString) theirs = g_string_new(NULL);
	AxisScanResult *scan;
	gint64 album;
	gint64 import_id = 0;
	gchar **lines;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	album = copperfen(fx);
	g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);
	for (i = 0; i < 3; i++) {
		g_autofree gchar *name = g_strdup_printf("%s/%02u. %s.flac", folder, i + 1, tracks[i].title);

		g_assert_true(g_file_set_contents(name, "the person's own rip", -1, &error));
	}
	scan = axis_test_library_scan(fx->t, fx->root_id);
	axis_scan_result_free(scan);
	before = music_tree(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &import_id);
	said = file_beside(fx, album, import_id, said);
	assert_starts(said, "imported");
	assert_contains(said, "Skipped, as your folders have them: Copperfen Nights, Lantern Weather and The Saltmere"
		" Road.");
	after = music_tree(fx);
	/* Each line of the person's files (name, size, inode) is the same. */
	lines = g_strsplit(before, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		if (strstr(lines[i], ". ") != NULL && g_str_has_suffix(lines[i], "/") == FALSE && lines[i][0] != '\0') {
			g_string_append_printf(theirs, "%s\n", lines[i]);
			g_assert_nonnull(strstr(after, lines[i]));
		}
	}
	g_strfreev(lines);
	g_assert_cmpuint(theirs->len, >, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 9);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 9);
}

/*
 * Spec (music): The setting off.  The songs are filed as they came (the
 * download's very bytes), their tags their own, with no reason given.
 */
static void
test_tags_setting_off(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *source_hash = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *filed_hash = NULL;
	gint64 album;
	gint64 id;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, FALSE);
	album = copperfen(fx);
	dir = download_dir(fx, FLAC);
	make_tracks(fx, dir, tagged, 1, 12);
	source = download_track(fx, FLAC, 4);
	source_hash = file_hash(source);
	id = import_of(fx, download(fx, album, FLAC));
	said = run(fx, id);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'own' AND tags_note IS NULL"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE tagged OR untagged IS NOT NULL"), ==, 0);
	filed = g_build_filename(fx->music_dir, ALBUM_DIR "/04 - A Quiet Orchard.flac", NULL);
	filed_hash = file_hash(filed);
	g_assert_cmpstr(filed_hash, ==, source_hash);
}

/*
 * (Stage 4 meets the tags.)  An album that Axis filed with its own tags
 * (@data: "mp3" or "flac") is read by recognition's next runs, after a
 * scan, as the album it was imported as: its one folder is sure and linked
 * to that album, the release id each file was read with is the one Axis
 * wrote, no second album and no song of recognition's own are added,
 * nothing waits for a person, and every filed file has the same bytes,
 * inode and modification time after the runs as before them.  A run after
 * those finds the folder's stamp the same and leaves it as it is.
 */
static void
test_tags_then_recognized(Fixture *fx, gconstpointer data)
{
	gboolean mp3 = g_strcmp0(data, "mp3") == 0;
	const gchar *release = mp3 ? MP3_RELEASE : FLAC;
	const gchar *ext = mp3 ? "mp3" : "flac";
	g_autoptr(GPtrArray) filed = g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
	g_autoptr(GArray) stats = g_array_new(FALSE, FALSE, sizeof(GStatBuf));
	g_autofree gchar *dir = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *unit = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *stamp = NULL;
	g_autofree gchar *stamp_after = NULL;
	gint64 album;
	gint64 id;
	guint i;

	if (!tools(fx))
		return;
	tags_on(fx, TRUE);
	album = copperfen(fx);
	if (mp3)
		axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
			" 'MP3 for players')");
	dir = download_dir(fx, release);
	make_tracks(fx, dir, mp3 ? tagged_mp3 : tagged, 1, 12);
	id = import_of(fx, download(fx, album, release));
	said = run(fx, id);
	assert_starts(said, "imported");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis' AND came = 'import'"), ==, 12);
	for (i = 1; i <= 12; i++) {
		g_autofree gchar *rel = g_strdup_printf(ALBUM_DIR "/%02u - %s.%s", i, tracks[i - 1].title, ext);
		g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);
		GStatBuf st;

		g_ptr_array_add(filed, bytes_of(path));
		g_assert_cmpint(g_stat(path, &st), ==, 0);
		g_array_append_val(stats, st);
	}

	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	recognize(fx);
	unit = q(fx, "SELECT path || ' ' || state || ' ' || coalesce(album_id::text, '-') || ' ' || coalesce(code, '-')"
		" || ' ' || files_read || ' ' || coalesce(read_release_id, '-') FROM music_disk_unit");
	expected = g_strdup_printf(ALBUM_DIR " sure %" G_GINT64_FORMAT " - true " AXIS_TEST_MB_C1, album);
	g_test_message("the folder: %s", unit);
	g_assert_cmpstr(unit, ==, expected);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_unit"), ==, 1);
	/* Each file read with the release id Axis wrote into it. */
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_disk_file WHERE ok AND release_id = '" AXIS_TEST_MB_C1
		"' AND problem IS NULL"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE came = 'import' AND tags = 'axis'"), ==, 12);
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_beside"), ==, 0);

	stamp = q(fx, "SELECT stamp FROM music_disk_unit");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	recognize(fx);
	stamp_after = q(fx, "SELECT stamp FROM music_disk_unit");
	g_assert_cmpstr(stamp_after, ==, stamp);
	g_free(unit);
	unit = q(fx, "SELECT path || ' ' || state || ' ' || coalesce(album_id::text, '-') || ' ' || coalesce(code, '-')"
		" || ' ' || files_read || ' ' || coalesce(read_release_id, '-') FROM music_disk_unit");
	g_assert_cmpstr(unit, ==, expected);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file"), ==, 12);

	for (i = 1; i <= 12; i++) {
		g_autofree gchar *rel = g_strdup_printf(ALBUM_DIR "/%02u - %s.%s", i, tracks[i - 1].title, ext);
		g_autofree gchar *path = g_build_filename(fx->music_dir, rel, NULL);
		g_autoptr(GBytes) now = bytes_of(path);
		const GStatBuf *before = &g_array_index(stats, GStatBuf, i - 1);
		GStatBuf st;

		g_assert_true(g_bytes_equal(now, g_ptr_array_index(filed, i - 1)));
		g_assert_cmpint(g_stat(path, &st), ==, 0);
		g_assert_cmpuint((guint64)st.st_ino, ==, (guint64)before->st_ino);
		g_assert_cmpint((gint64)st.st_mtim.tv_sec, ==, (gint64)before->st_mtim.tv_sec);
		g_assert_cmpint((gint64)st.st_mtim.tv_nsec, ==, (gint64)before->st_mtim.tv_nsec);
	}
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

/* The daemon dies at the step @nth_crash.at of the @nth_crash.nth file. */
static struct
{
	const gchar *at;
	guint        nth;
	guint        seen;
} nth_crash;

static AxisImportHookVerdict
nth_crash_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	(void)import_id;
	(void)data;
	if (file_id <= 0 || nth_crash.at == NULL)
		return AXIS_IMPORT_HOOK_GO;
	if (strcmp(step, nth_crash.at) == 0 && ++nth_crash.seen == nth_crash.nth)
		return AXIS_IMPORT_HOOK_CRASH;
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * (Rule F, finding 7.)  Filing beside the person's two songs, the daemon
 * dies after the fourth song got its name and before it was recorded; the
 * library is scanned (as the daemon's start does) and the import taken up
 * again.  The song it placed is not counted as the person's: the question
 * stays the one answered, the import finishes, and every song is there
 * once.  With @data "tags", each song is written with Axis's tags (stage
 * 1c's tags): the song it placed is the file the writer wrote, a new
 * inode, and is still not counted as the person's.
 */
static void
test_crash_then_scan(Fixture *fx, gconstpointer data)
{
	gboolean tags = g_strcmp0(data, "tags") == 0;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	AxisImportReport report;
	gint64 album;
	gint64 import_id = 0;
	guint i;

	if (!tools(fx))
		return;
	tags_on(fx, tags);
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
	memset(&nth_crash, 0, sizeof(nth_crash));
	nth_crash.at = "published";
	nth_crash.nth = 4;
	axis_import_set_hook(fx->import, nth_crash_hook, NULL);
	memset(&report, 0, sizeof(report));
	(void)axis_import_run(fx->import, import_id, NULL, &report, NULL);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(nth_crash.seen, ==, 4);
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
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE came = 'import' AND tags = 'axis'"), ==,
		tags ? 10 : 0);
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

/* ── Two albums (3.31, 3.37) ────────────────────────────────────── */

/* The duo's Copperfen Nights, of the same title and tracks as the singer's
 * (the stand-in's B10), added with the Music folder and the profile
 * "Lossless", its releases fetched: the album's id. */
static gint64
duo_album(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;
	AxisMusicAdd add;
	gint64 title;
	gint64 album = 0;

	g_atomic_int_set(&fx->mb->two_groups, 1);
	g_assert_true(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "Copperfen Nights", 0,
		WAIT, &answer, &error));
	g_assert_no_error(error);
	axis_meta_search_answer_clear(&answer);
	g_atomic_int_set(&fx->mb->two_groups, 0);
	title = query_int(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B10 "'");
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

/* The tags of the duo's album's files, as MusicBrainz's tagger writes them. */
static const gchar *const duo_tagged[] = {
	"-a", "Bo Sample", "-A", "Copperfen Nights", "-g", AXIS_TEST_MB_B10, "-r", "e2000000-0000-4000-8000-", "-y", "2019",
	NULL
};

#define DUO_FLAC "Bo Sample - Copperfen Nights (2019) [FLAC] [duo]"

/*
 * Task 3.31, spec (music): Other work goes on.  One album's download is
 * held for a person's answer; another album's download finishes meanwhile
 * and is imported, without waiting for that answer, which is still asked.
 */
static void
test_other_work_goes_on(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *still = NULL;
	gint64 album;
	gint64 duo;
	gint64 held = 0;

	(void)data;
	if (!tools(fx))
		return;
	/* (The duo's first: the search that finds it finds the singer's too.) */
	duo = duo_album(fx);
	album = copperfen(fx);
	g_assert_cmpint(duo, !=, album);
	said = import_tracks(fx, album, FLAC, tagged, 1, 9, &held);
	assert_starts(said, "blocked music_part: The download brings 9 of the 12 songs Copperfen Nights lacks.");
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_WAITING);

	/* The other album's download, while the first waits: imported. */
	other = import_tracks(fx, duo, DUO_FLAC, duo_tagged, 1, 12, NULL);
	assert_starts(other, "imported");
	g_assert_cmpint(songs_of(fx, duo), ==, 12);
	g_assert_cmpint(state_of(fx, duo, NULL), ==, AXIS_ALBUM_IN_LIBRARY);
	g_assert_true(in_music(fx, ALBUM_DIR "/01 - Copperfen Nights.flac"));

	/* The first still waits for its answer, nothing of it filed. */
	still = q(fx, "SELECT state || ' ' || coalesce(reason, '-') FROM import WHERE id = %" G_GINT64_FORMAT, held);
	g_assert_cmpstr(still, ==, "blocked music_part");
	g_assert_cmpint(songs_of(fx, album), ==, 0);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_WAITING);
	{
		g_autofree gchar *open = q(fx, "SELECT count(*) FROM music_grab WHERE album_id = %" G_GINT64_FORMAT
			" AND closed_at IS NULL", album);

		g_assert_cmpstr(open, ==, "1");
	}
}

/*
 * Task 3.37, spec (music): The choice changed.  An album is filed by the
 * first naming choice; the choice is changed while it is in the library:
 * none of its files is renamed or moved, and the next album Axis files is
 * named by the new choice.
 */
static void
test_naming_changed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *between = NULL;
	g_autofree gchar *folder = NULL;
	gint64 album;
	gint64 duo;

	(void)data;
	if (!tools(fx))
		return;
	/* (The duo's first: the search that finds it finds the singer's too.) */
	duo = duo_album(fx);
	album = copperfen(fx);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, ALBUM_DIR "/03 - The Saltmere Road.flac"));
	before = music_tree(fx);

	/* The choice changed: nothing in the library moves. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_NAMING, "year-album", &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_music_naming_get(fx->music), ==, AXIS_MUSIC_NAMING_YEAR_ALBUM);
	between = music_tree(fx);
	g_assert_cmpstr(between, ==, before);
	folder = q(fx, "SELECT folder FROM music_album WHERE id = %" G_GINT64_FORMAT, album);
	g_assert_cmpstr(folder, ==, ALBUM_DIR);

	/* The next album filed is named by the new choice; the first stays. */
	g_free(said);
	said = import_tracks(fx, duo, DUO_FLAC, duo_tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	g_assert_true(in_music(fx, "Bo Sample/2019 - Copperfen Nights/03 - The Saltmere Road.flac"));
	g_assert_true(in_music(fx, ALBUM_DIR "/03 - The Saltmere Road.flac"));
	g_assert_false(in_music(fx, "Bo Sample/2019 - Copperfen Nights (2019)/03 - The Saltmere Road.flac"));
	g_free(folder);
	folder = q(fx, "SELECT folder FROM music_album WHERE id = %" G_GINT64_FORMAT, album);
	g_assert_cmpstr(folder, ==, ALBUM_DIR);
	g_free(folder);
	folder = q(fx, "SELECT folder FROM music_album WHERE id = %" G_GINT64_FORMAT, duo);
	g_assert_cmpstr(folder, ==, "Bo Sample/2019 - Copperfen Nights");
}

/* ── Replace this album's files with these (8.15, 8.18) ─────────── */

#define AGAIN "Bo Sample - Copperfen Nights (2019) [FLAC] [Again]"

/* What the tests of replacing stand on: the album with its 12 songs, and a
 * second download of it that a person grabbed, whose import ended because the
 * album has every song. */
typedef struct
{
	gint64  album;
	gint64  import;
	gchar  *rows;	/* the songs' rows: their ids with their tracks */
	gchar  *tree;	/* the Music folder before */
	gchar  *files;	/* the files' rows before */
} Offer;

static void
offer_clear(Offer *o)
{
	g_free(o->rows);
	g_free(o->tree);
	g_free(o->files);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Offer, offer_clear)

#define SONG_ROWS "SELECT string_agg(id::text || ':' || track_id::text || ':' || recording_id::text, ',' ORDER BY id)" \
	" FROM music_file"
#define FILE_ROWS "SELECT string_agg(m.id::text || ':' || f.inode::text || ':' || f.rel_path, ',' ORDER BY m.id)" \
	" FROM music_file m JOIN library_file f ON f.id = m.file_id"

/* The latest grab is a person's. */
static void
by_hand(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET manual = true, grabbed_by = 'root' WHERE id = (SELECT max(id)"
		" FROM music_grab)");
}

/* @release imported (tracks @from to @to made with @options), its grab by
 * hand or, with @automatic, one that Axis made. */
static gchar *
second_download(
	Fixture            *fx,
	Offer              *o,
	const gchar        *release,
	const gchar *const *options,
	guint               from,
	guint               to,
	gboolean            automatic
){
	g_autofree gchar *dir = download_dir(fx, release);
	gint64 got;

	make_tracks(fx, dir, options, from, to);
	got = download(fx, o->album, release);
	if (!automatic)
		by_hand(fx);
	o->import = import_of(fx, got);
	return run(fx, o->import);
}

/* @had: the options of the files that the album has first (nullable: FLAC). */
static void
offer_make(
	Fixture            *fx,
	Offer              *o,
	const gchar *const *had
){
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;

	memset(o, 0, sizeof(*o));
	o->album = copperfen(fx);
	if (had != NULL)
		axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
			" 'MP3 for players')");
	said = import_tracks(fx, o->album, had != NULL ? MP3_RELEASE : FLAC, had != NULL ? had : tagged, 1, 12, NULL);
	assert_starts(said, "imported");
	if (had != NULL)
		axis_test_db_exec(fx->t->db, "UPDATE music_album SET profile_id = (SELECT id FROM music_profile WHERE name ="
			" 'Lossless')");
	again = second_download(fx, o, AGAIN, tagged, 1, 12, FALSE);
	assert_starts(again, "dismissed nothing_wanted");
	o->rows = q(fx, SONG_ROWS);
	o->files = q(fx, FILE_ROWS);
	o->tree = music_tree(fx);
}

/* What the import's page says of replacing: its reason why not, "" when it is
 * offered, NULL when the page says nothing. */
static gchar *
offered(
	Fixture  *fx,
	gint64    import_id,
	gchar   **digest
){
	g_autoptr(AxisImportReplaceOffer) offer = NULL;
	g_autoptr(AxisMusicReplace) plan = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_import_replace_offer(fx->import, "music", import_id, &offer, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_replace_read(fx->music, import_id, &plan, &error));
	g_assert_no_error(error);
	g_assert_true((offer != NULL) == (plan != NULL));
	if (plan == NULL)
		return NULL;
	/* (A button only where it can be done.) */
	g_assert_true((offer->href != NULL) == (plan->why == NULL));
	g_assert_true((plan->digest != NULL) == (plan->why == NULL));
	if (digest != NULL)
		*digest = g_strdup(plan->digest);
	return g_strdup(plan->why != NULL ? plan->why : "");
}

/* A person's press on the confirmation page as it is now. */
static void
confirm(
	Fixture *fx,
	gint64   import_id
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *why = offered(fx, import_id, &digest);

	g_assert_cmpstr(why, ==, "");
	g_assert_true(axis_music_replace_confirm(fx->music, import_id, digest, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace_file"), ==, 12);
}

/* Every song has its one file, on its disk, as the index has it, and there are no
 * others. */
static void
assert_songs_there(
	Fixture     *fx,
	const Offer *o,
	const gchar *ext
){
	g_autofree gchar *rows = q(fx, SONG_ROWS);
	g_autofree gchar *tree = music_tree(fx);
	guint i;

	g_assert_cmpstr(rows, ==, o->rows);
	g_assert_cmpint(songs_of(fx, o->album), ==, 12);
	for (i = 1; i <= 12; i++) {
		g_autofree gchar *sql = g_strdup_printf("SELECT f.rel_path || '|' || f.inode || '|' || f.size FROM music_file m"
			" JOIN library_file f ON f.id = m.file_id AND f.state = 'present' JOIN meta_music_track t ON t.id = m.track_id"
			" WHERE t.position = %u", i);
		g_autofree gchar *said = q(fx, "%s", sql);
		g_auto(GStrv) parts = NULL;
		g_autofree gchar *path = NULL;
		GStatBuf st;

		g_assert_nonnull(said);
		parts = g_strsplit(said, "|", 3);
		if (ext != NULL)
			g_assert_true(g_str_has_suffix(parts[0], ext));
		path = g_build_filename(fx->music_dir, parts[0], NULL);
		g_assert_cmpint(g_stat(path, &st), ==, 0);
		g_assert_cmpuint((guint64)st.st_ino, ==, g_ascii_strtoull(parts[1], NULL, 10));
		g_assert_cmpuint((guint64)st.st_size, ==, g_ascii_strtoull(parts[2], NULL, 10));
	}
	{
		g_auto(GStrv) lines = g_strsplit(tree, "\n", -1);
		guint songs = 0;

		for (i = 0; lines[i] != NULL; i++)
			songs += strstr(lines[i], ".flac ") != NULL || strstr(lines[i], ".mp3 ") != NULL;
		g_assert_cmpuint(songs, ==, 12);
	}
}

/* And nothing waits under a temporary name. */
static void
assert_songs_whole(
	Fixture     *fx,
	const Offer *o,
	const gchar *ext
){
	g_autofree gchar *tree = music_tree(fx);

	assert_songs_there(fx, o, ext);
	g_assert_null(strstr(tree, ".axis-partial-"));
}

/* The 12 old files are in the recycle folder, each the very file, kept until a
 * time that is set (import.recycle_retention, 2 days). */
static void
assert_old_kept(
	Fixture     *fx,
	const Offer *o,
	gint         count
){
	g_autoptr(GString) inodes = g_string_new(NULL);
	g_autofree gchar *paths = q(fx, "SELECT string_agg(inode || '|' || recycle_path, E'\n' ORDER BY id) FROM import_recycle"
		" WHERE state = 'kept'");
	g_auto(GStrv) lines = g_strsplit(paths != NULL ? paths : "", "\n", -1);
	guint i;

	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, count);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after BETWEEN now() +"
		" interval '47 hours' AND now() + interval '49 hours'"), ==, count);
	g_assert_cmpuint(count == 0 ? 0 : g_strv_length(lines), ==, (guint)count);
	for (i = 0; count > 0 && lines[i] != NULL; i++) {
		g_auto(GStrv) parts = g_strsplit(lines[i], "|", 2);
		g_autofree gchar *path = g_build_filename(fx->disk, parts[1], NULL);
		g_autofree gchar *mark = g_strdup_printf(":%s:", parts[0]);
		GStatBuf st;

		g_assert_nonnull(strstr(o->files, mark));
		g_assert_cmpint(g_stat(path, &st), ==, 0);
		g_assert_cmpuint((guint64)st.st_ino, ==, g_ascii_strtoull(parts[0], NULL, 10));
		g_assert_cmpuint((guint64)st.st_nlink, ==, 1);
	}
}

/* Nothing of the album changed. */
static void
assert_untouched(
	Fixture     *fx,
	const Offer *o
){
	g_autofree gchar *files = q(fx, FILE_ROWS);
	g_autofree gchar *tree = music_tree(fx);

	g_assert_cmpstr(files, ==, o->files);
	g_assert_cmpstr(tree, ==, o->tree);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
}

/*
 * Tasks 8.15 and 8.18; spec (music): A song keeps its record when its file is
 * replaced.  A person has the files of a download that they grabbed replace
 * the album's: each song's row stays, with its id, its track and what hangs on
 * it (here a "leave this file" of Fix tags), and names the new file and its
 * facts; the old files are in the recycle folder for the time that the page
 * said; the grab and the import are closed as imported.  @data: the files that
 * go have the names of those that come (NULL, their names swapped), or are
 * MP3s of other names ("mp3"); "tags": Axis writes its tags into the new ones.
 */
static void
test_replace_rows_kept(Fixture *fx, gconstpointer data)
{
	const gboolean mp3 = g_strcmp0(data, "mp3") == 0;
	const gboolean tags = g_strcmp0(data, "tags") == 0;
	g_auto(Offer) o = { 0 };
	g_autofree gchar *said = NULL;
	g_autofree gchar *files = NULL;

	if (!tools(fx))
		return;
	offer_make(fx, &o, mp3 ? tagged_mp3 : NULL);
	if (tags)
		tags_on(fx, TRUE);
	axis_test_db_exec(fx->t->db, "UPDATE music_file SET filed_at = now() - interval '9 days', sha256 = repeat('a', 64)");
	confirm(fx, o.import);
	/* (The old files are kept as long as the page said, whatever the setting is
	 * by then.) */
	if (mp3)
		import_set(fx, AXIS_IMPORT_SETTING_RETENTION, "0");
	said = run(fx, o.import);
	assert_starts(said, "imported");
	assert_songs_whole(fx, &o, ".flac");
	assert_old_kept(fx, &o, 12);
	files = q(fx, FILE_ROWS);
	g_assert_cmpstr(files, !=, o.files);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present' AND rel_path LIKE"
		" 'Bo Sample/%'"), ==, 12);
	{
		g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM music_file WHERE format = 'FLAC' AND lossless AND"
			" codec = 'flac' AND sha256 IS NULL AND filed_at > now() - interval '1 hour' AND import_id = %" G_GINT64_FORMAT
			" AND release_name = '" AGAIN "' AND tags = '%s'", o.import, tags ? "axis" : "own");

		g_assert_cmpint(query_int(fx, sql), ==, 12);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE manual AND close_reason = 'imported'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
	g_assert_cmpint(state_of(fx, o.album, NULL), ==, AXIS_ALBUM_IN_LIBRARY);
	/* (What was done is not offered again.) */
	g_assert_null(offered(fx, o.import, NULL));
}

/*
 * Task 8.15.  Not offered, and nothing is replaced: a download without every
 * song of the album; one with a song that does not surely fit; an album that
 * lacks a song (which is filled as ever); a file that has a second name on its
 * disk; while the recycle folder keeps nothing, storage is read-only, or Fix
 * tags or another download has the album in hand.  And a press on a page that
 * has changed since is refused.
 */
static void
test_replace_not_offered(Fixture *fx, gconstpointer data)
{
	/* The first two rows' songs change places. */
	static const gchar swap[] = "CREATE TEMP TABLE was AS SELECT id, track_id, recording_id, row_number() OVER (ORDER BY id)"
		" AS n FROM music_file; UPDATE music_file SET track_id = NULL, recording_id = NULL WHERE id IN (SELECT id FROM was"
		" WHERE n < 3); UPDATE music_file m SET track_id = b.track_id, recording_id = b.recording_id FROM was a, was b"
		" WHERE m.id = a.id AND a.n + b.n = 3; DROP TABLE was";
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *song = NULL;
	g_autofree gchar *second = NULL;
	gint64 whole;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	whole = o.import;
	/* A part of the album. */
	said = second_download(fx, &o, "Bo Sample - Copperfen Nights (2019) [FLAC] [Part]", tagged, 1, 9, FALSE);
	assert_starts(said, "dismissed nothing_wanted");
	why = offered(fx, o.import, NULL);
	g_assert_cmpstr(why, ==, "The download does not have every song of Copperfen Nights.");
	/* A song twice. */
	{
		const gchar *release = "Bo Sample - Copperfen Nights (2019) [FLAC] [Twice]";
		g_autofree gchar *dir = download_dir(fx, release);
		g_autofree gchar *again = g_build_filename(dir, "03 - The Saltmere Road (2).flac", NULL);
		g_autofree gchar *once = g_build_filename(dir, "03 - The Saltmere Road.flac", NULL);
		g_autoptr(GBytes) bytes = NULL;
		gint64 got;

		make_tracks(fx, dir, tagged, 1, 12);
		bytes = bytes_of(once);
		g_assert_true(g_file_set_contents(again, g_bytes_get_data(bytes, NULL), (gssize)g_bytes_get_size(bytes), &error));
		got = download(fx, o.album, release);
		by_hand(fx);
		o.import = import_of(fx, got);
		g_free(said);
		said = run(fx, o.import);
		assert_starts(said, "dismissed refused");
		g_assert_null(offered(fx, o.import, NULL));
		axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'not_imported' WHERE closed_at"
			" IS NULL");
	}

	/* The kept-files setting, read-only storage, and what has the album in
	 * hand. */
	g_free(why);
	why = offered(fx, whole, &digest);
	g_assert_cmpstr(why, ==, "");
	import_set(fx, AXIS_IMPORT_SETTING_RETENTION, "0");
	g_free(why);
	why = offered(fx, whole, NULL);
	assert_contains(why, "is 0 (Settings, Imports; import.recycle_retention)");
	g_assert_false(axis_music_replace_confirm(fx->music, whole, digest, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	/* (Another time than the page said: it is read again.) */
	import_set(fx, AXIS_IMPORT_SETTING_RETENTION, "86400");
	g_assert_false(axis_music_replace_confirm(fx->music, whole, digest, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_EXPIRED);
	g_clear_error(&error);
	import_set(fx, AXIS_IMPORT_SETTING_RETENTION, "172800");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	g_free(why);
	why = offered(fx, whole, NULL);
	assert_starts(why, "Read-only storage is on");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_plan (scope, album_id, label, made_by, state, compared_at)"
		" SELECT 'album', id, 'Copperfen Nights', 'root', 'ready', now() FROM music_album");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at)"
		" SELECT p.id, p.album_id, 1, 'writing', now() FROM music_tag_plan p");
	g_free(why);
	why = offered(fx, whole, NULL);
	assert_starts(why, "Fix tags is writing or putting back this album's files.");
	g_assert_false(axis_music_replace_confirm(fx->music, whole, digest, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_album; DELETE FROM music_tag_plan");
	rename_in_hand(fx);
	g_free(why);
	why = offered(fx, whole, NULL);
	assert_starts(why, "Axis is renaming this album's files, or renamed them only in part.");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_move_file WHERE in_from IS NOT NULL; DELETE FROM music_move_file;"
		" DELETE FROM music_move_album; DELETE FROM music_move_run; DELETE FROM music_move_plan");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_grab (album_id, release_name, protocol, name_key, sent_at) SELECT id,"
		" 'Bo Sample - Another', 'usenet', 'bo sample another', now() FROM music_album");
	g_free(why);
	why = offered(fx, whole, NULL);
	assert_starts(why, "Another download or import of this album is open.");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_grab WHERE release_name = 'Bo Sample - Another'");

	/* The download is gone from the disk. */
	{
		g_autofree gchar *dir = download_dir(fx, AGAIN);
		g_autofree gchar *away = g_strconcat(dir, " away", NULL);

		g_assert_cmpint(g_rename(dir, away), ==, 0);
		g_free(why);
		why = offered(fx, whole, NULL);
		g_assert_cmpstr(why, ==, "The download's files are not on the disk any more.");
		g_assert_cmpint(g_rename(away, dir), ==, 0);
	}
	/* The files of two songs have each other's names: a new file would get the
	 * name of another song's. */
	axis_test_db_exec(fx->t->db, swap);
	g_free(why);
	why = offered(fx, whole, NULL);
	assert_contains(why, "would get the name of another song's file");
	axis_test_db_exec(fx->t->db, swap);
	/* A file that is no song of the album has the name in other letters. */
	{
		g_autofree gchar *other = g_build_filename(fx->music_dir, ALBUM_DIR, "03 - THE SALTMERE ROAD.flac", NULL);

		g_assert_true(g_file_set_contents(other, "another", -1, &error));
		axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
		g_free(why);
		why = offered(fx, whole, NULL);
		assert_contains(why, "which is no song of this album. Move that file away first.");
		g_assert_cmpint(g_unlink(other), ==, 0);
		axis_test_db_exec(fx->t->db, "DELETE FROM library_file WHERE rel_path LIKE '%/03 - THE SALTMERE ROAD.flac'");
	}

	/* A second name on its disk, which the index has not seen. */
	song = g_build_filename(fx->music_dir, ALBUM_DIR, "03 - The Saltmere Road.flac", NULL);
	second = g_build_filename(fx->disk, "seeds.flac", NULL);
	g_assert_cmpint(link(song, second), ==, 0);
	g_free(why);
	why = offered(fx, whole, NULL);
	assert_contains(why, "03 - The Saltmere Road.flac cannot be replaced now");
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET nlink = 2 WHERE rel_path LIKE '%/03 - The Saltmere Road.flac'");
	g_free(why);
	why = offered(fx, whole, NULL);
	assert_contains(why, "03 - The Saltmere Road.flac has another name on its disk");
	g_assert_cmpint(g_unlink(second), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET nlink = 1");
	assert_untouched(fx, &o);

	/* The album lacks a song: its page says nothing of replacing. */
	axis_test_db_exec(fx->t->db, "DELETE FROM music_file WHERE id = (SELECT min(id) FROM music_file)");
	g_free(why);
	why = offered(fx, whole, NULL);
	g_assert_null(why);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
}

/* A song's title and length that are not the album's: not sure, not offered. */
static void
test_replace_not_sure(Fixture *fx, gconstpointer data)
{
	static const gchar *const other[] = { "-a", "Bo Sample", "-A", "Copperfen Nights", "-y", "2019", "-t",
		"Quite Another Tune", NULL };
	g_auto(Offer) o = { 0 };
	g_autofree gchar *said = NULL;
	g_autofree gchar *why = NULL;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	/* (One song has its track's length and another title.) */
	{
		const gchar *release = "Bo Sample - Copperfen Nights (2019) [FLAC] [Unsure]";
		g_autofree gchar *dir = download_dir(fx, release);
		g_autofree gchar *from = g_build_filename(dir, "05 - Harbour Clerk.flac", NULL);
		g_autofree gchar *to = g_build_filename(dir, "05 - Quite Another Tune.flac", NULL);
		gint64 got;

		make_tracks(fx, dir, tagged, 1, 4);
		make_tracks(fx, dir, other, 5, 5);
		make_tracks(fx, dir, tagged, 6, 12);
		g_assert_cmpint(g_rename(from, to), ==, 0);
		got = download(fx, o.album, release);
		by_hand(fx);
		o.import = import_of(fx, got);
		said = run(fx, o.import);
	}
	g_test_message("%s", said);
	axis_test_db_exec(fx->t->db, "UPDATE import SET state = 'dismissed', reason = 'nothing_wanted', finished_at ="
		" coalesce(finished_at, now()) WHERE state <> 'imported'");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'not_imported' WHERE closed_at IS NULL");
	why = offered(fx, o.import, NULL);
	g_assert_nonnull(why);
	assert_contains(why, "do not all surely fit the songs of Copperfen Nights");
	assert_untouched(fx, &o);
}

/*
 * Task 8.15: "No upgrades, ever" stays.  A download that Axis grabbed by
 * itself, of better files than the album has, replaces nothing: its import
 * ends, its page offers nothing, and a press with the very digest that a
 * person's grab had is refused.  Nor does a row that says a person confirmed
 * it count for such a grab, and a person's own grab replaces nothing until
 * they press, however often its import runs.
 */
static void
test_replace_never_automatic(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *none = NULL;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	assert_untouched(fx, &o);
	/* The person's own, not pressed: the follow-up and another run of its
	 * import leave it. */
	why = offered(fx, o.import, &digest);
	g_assert_cmpstr(why, ==, "");
	follow(fx);
	axis_test_db_exec(fx->t->db, "UPDATE import SET state = 'waiting', reason = NULL, finished_at = NULL WHERE state ="
		" 'dismissed'");
	said = run(fx, o.import);
	assert_starts(said, "dismissed nothing_wanted");
	assert_untouched(fx, &o);

	/* The same grab, had Axis made it. */
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET manual = false, grabbed_by = NULL");
	g_assert_null(offered(fx, o.import, NULL));
	g_assert_false(axis_music_replace_confirm(fx->music, o.import, digest, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);

	/* Nor without a person who presses. */
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET manual = true, grabbed_by = 'root'");
	g_assert_false(axis_music_replace_confirm(fx->music, o.import, digest, NULL, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_INVALID);
	g_clear_error(&error);

	/* Even a row of a person's yes is not read for a grab that is not theirs. */
	confirm(fx, o.import);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET manual = false, grabbed_by = NULL");
	again = run(fx, o.import);
	assert_starts(again, "dismissed nothing_wanted");
	assert_untouched(fx, &o);
}

/* The hook of the tests of an end in the middle: at the @nth time of @at. */
typedef struct
{
	Fixture               *fx;
	const gchar           *at;
	guint                  nth;
	guint                  seen;
	AxisImportHookVerdict  verdict;
	gboolean               unplug;
} EndAt;

static AxisImportHookVerdict
end_at_hook(
	const gchar *step_name,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	EndAt *s = data;

	(void)import_id;
	(void)file_id;
	if (strcmp(step_name, s->at) != 0 || ++s->seen != s->nth)
		return AXIS_IMPORT_HOOK_GO;
	if (s->unplug)
		axis_test_library_unplug(s->fx->t, s->fx->disk, "away");
	return s->verdict;
}

/* Each song has a whole file under a name of the album's, whatever step the
 * run ended at. */
static void
assert_no_song_lost(Fixture *fx)
{
	guint i;

	for (i = 0; i < 12; i++) {
		g_autofree gchar *flac = g_strdup_printf(ALBUM_DIR "/%02u - %s.flac", i + 1, tracks[i].title);
		g_autofree gchar *mp3 = g_strdup_printf(ALBUM_DIR "/%02u - %s.mp3", i + 1, tracks[i].title);

		g_assert_true(in_music(fx, flac) || in_music(fx, mp3));
	}
}

/*
 * Task 8.15: a crash in the middle.  @data is "<files>:<step>": the run dies
 * at that step, of the 5th song where the step is a song's.  Before the first
 * song is replaced, the album is as it was, and the next run replaces it
 * whole; after it, no song is without a file, and the next run finishes.  Each
 * song's row stays, and the old files are kept once each.
 */
static void
test_replace_crash(Fixture *fx, gconstpointer data)
{
	const gboolean mp3 = g_str_has_prefix(data, "mp3:");
	const gchar *at = strchr(data, ':') + 1;
	const gboolean before = strcmp(at, "staged") == 0 || strcmp(at, "copied") == 0;
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	AxisImportReport report;
	EndAt stop;

	if (!tools(fx))
		return;
	offer_make(fx, &o, mp3 ? tagged_mp3 : NULL);
	tags_on(fx, TRUE);
	confirm(fx, o.import);
	memset(&stop, 0, sizeof(stop));
	stop.fx = fx;
	stop.at = at;
	stop.nth = strcmp(at, "staged") == 0 || strcmp(at, "recorded") == 0 ? 1 : 5;
	stop.verdict = AXIS_IMPORT_HOOK_CRASH;
	axis_import_set_hook(fx->import, end_at_hook, &stop);
	memset(&report, 0, sizeof(report));
	if (strcmp(at, "retire_moved") == 0)
		g_test_expect_message("axis", G_LOG_LEVEL_WARNING, "*was moved into the recycle folder, but that could not be"
			" recorded*");
	g_assert_false(axis_import_run(fx->import, o.import, NULL, &report, &error));
	g_test_assert_expected_messages();
	g_assert_nonnull(error);
	g_assert_cmpuint(stop.seen, ==, stop.nth);
	axis_import_set_hook(fx->import, NULL, NULL);
	assert_no_song_lost(fx);
	if (before) {
		g_autofree gchar *files = q(fx, FILE_ROWS);

		g_assert_cmpstr(files, ==, o.files);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	}
	said = run(fx, o.import);
	assert_starts(said, "imported");
	assert_songs_whole(fx, &o, ".flac");
	assert_old_kept(fx, &o, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE tags = 'axis'"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
}

/*
 * Task 8.15: all or nothing.  One new file cannot be made ready (as on a full
 * disk): no file of the album is replaced, nothing is left beside them, and the
 * import tries again, then asks.  Dismissed then, the album is as it was, and
 * the row of the person's yes is gone.
 */
static void
test_replace_fails_before(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	tags_on(fx, TRUE);
	confirm(fx, o.import);
	for (i = 0; i < AXIS_IMPORT_PLACE_ATTEMPTS; i++) {
		g_autofree gchar *said = NULL;
		EndAt stop;

		memset(&stop, 0, sizeof(stop));
		stop.fx = fx;
		stop.at = "copied";
		stop.nth = 7;
		stop.verdict = AXIS_IMPORT_HOOK_FAIL;
		axis_import_set_hook(fx->import, end_at_hook, &stop);
		axis_test_db_exec(fx->t->db, "UPDATE import SET retry_after = NULL");
		said = run(fx, o.import);
		axis_import_set_hook(fx->import, NULL, NULL);
		g_assert_cmpuint(stop.seen, >=, 7);
		assert_starts(said, i + 1 < AXIS_IMPORT_PLACE_ATTEMPTS ? "waiting place_failed: Replacing the album's files stopped" :
			"blocked place_failed: Replacing the album's files stopped");
		assert_contains(said, "No file of the album was replaced yet.");
		assert_untouched(fx, &o);
	}
	g_assert_true(axis_import_act(fx->import, o.import, AXIS_IMPORT_ACT_DISMISS, 0, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
	assert_untouched(fx, &o);
}

/*
 * Task 8.15: the disk goes away after the 4th song is replaced.  Four songs
 * have their new file and eight their old one, and the import waits for the
 * disk, saying so; once it is back, the next run finishes.
 */
static void
test_replace_disk_away(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *said = NULL;
	g_autofree gchar *after = NULL;
	EndAt stop;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	confirm(fx, o.import);
	memset(&stop, 0, sizeof(stop));
	stop.fx = fx;
	stop.at = "replacing";
	stop.nth = 5;
	stop.verdict = AXIS_IMPORT_HOOK_GO;
	stop.unplug = TRUE;
	axis_import_set_hook(fx->import, end_at_hook, &stop);
	said = run(fx, o.import);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(stop.seen, ==, 5);
	assert_starts(said, "waiting volume_offline: A disk went away");
	assert_contains(said, "4 of the album's 12 songs have their new file, and the other 8 still have their old one.");
	axis_test_library_plug(fx->t, fx->disk, "away");
	assert_no_song_lost(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE format = 'FLAC'"), ==, 4);
	axis_test_db_exec(fx->t->db, "UPDATE import SET retry_after = NULL");
	after = run(fx, o.import);
	assert_starts(after, "imported");
	assert_songs_whole(fx, &o, ".flac");
	assert_old_kept(fx, &o, 12);
}

/*
 * Task 8.15: a file that is to go is another once the first songs are replaced
 * (Fix tags wrote it while the import waited): it is not the file that the
 * person said may go, so no more is replaced, no song gets two files, and the
 * import asks.  Dismissed, the album stays as it is, and the old files that went
 * are kept as long as the page said.
 */
static void
test_replace_changed_part_way(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *path = NULL;
	EndAt stop;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	confirm(fx, o.import);
	memset(&stop, 0, sizeof(stop));
	stop.fx = fx;
	stop.at = "replacing";
	stop.nth = 5;
	stop.verdict = AXIS_IMPORT_HOOK_FAIL;
	axis_import_set_hook(fx->import, end_at_hook, &stop);
	said = run(fx, o.import);
	axis_import_set_hook(fx->import, NULL, NULL);
	assert_starts(said, "waiting place_failed");
	assert_contains(said, "4 of the album's 12 songs have their new file");
	path = q(fx, "SELECT f.rel_path FROM music_file m JOIN library_file f ON f.id = m.file_id WHERE m.format <> 'FLAC'"
		" ORDER BY m.id DESC LIMIT 1");
	{
		g_autofree gchar *full = g_build_filename(fx->music_dir, path, NULL);
		g_autoptr(GBytes) bytes = bytes_of(full);
		GStatBuf st;

		g_assert_true(g_file_set_contents(full, g_bytes_get_data(bytes, NULL), (gssize)g_bytes_get_size(bytes), &error));
		g_assert_no_error(error);
		g_assert_cmpint(g_stat(full, &st), ==, 0);
		g_free(q(fx, "UPDATE library_file SET inode = %" G_GUINT64_FORMAT " WHERE rel_path = '%s' RETURNING id",
			(guint64)st.st_ino, path));
	}
	axis_test_db_exec(fx->t->db, "UPDATE import SET retry_after = NULL");
	after = run(fx, o.import);
	assert_starts(after, "partial partly_imported: 4 of the album's songs have the file of this download now, and"
		" Axis replaces no more: The album's file of ");
	assert_contains(after, "is not the one that was there when you confirmed");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE format = 'FLAC'"), ==, 4);
	assert_songs_whole(fx, &o, NULL);
	g_assert_true(axis_import_act(fx->import, o.import, AXIS_IMPORT_ACT_DISMISS, 0, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_songs_whole(fx, &o, NULL);
	assert_old_kept(fx, &o, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
}

/*
 * Task 8.15: replacing fails at the 5th song each time.  The import asks, and
 * says how many songs have which file; dismissed then, the album stays so, each
 * song with one whole file, and the 4 old files that went are kept as long as
 * the page said and no longer.
 */
static void
test_replace_dismissed_part_way(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	confirm(fx, o.import);
	for (i = 0; i < AXIS_IMPORT_PLACE_ATTEMPTS; i++) {
		EndAt stop;

		memset(&stop, 0, sizeof(stop));
		stop.fx = fx;
		stop.at = "replacing";
		stop.nth = i == 0 ? 5 : 1;
		stop.verdict = AXIS_IMPORT_HOOK_FAIL;
		axis_import_set_hook(fx->import, end_at_hook, &stop);
		axis_test_db_exec(fx->t->db, "UPDATE import SET retry_after = NULL");
		g_free(said);
		said = run(fx, o.import);
		axis_import_set_hook(fx->import, NULL, NULL);
	}
	assert_starts(said, "blocked place_failed: Replacing the album's files stopped 3 times");
	assert_contains(said, "4 of the album's 12 songs have their new file, and the other 8 still have their old one.");
	g_assert_true(axis_import_act(fx->import, o.import, AXIS_IMPORT_ACT_DISMISS, 0, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_songs_whole(fx, &o, NULL);
	assert_old_kept(fx, &o, 4);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
}

/*
 * Task 8.15: the import checks again what the person confirmed.  A file of the
 * album that is another by then, a run of Fix tags that began meanwhile: the
 * first ends the import with nothing replaced, saying why, and it is offered
 * anew; the second makes it wait, as any import waits.
 */
static void
test_replace_changed(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *waits = NULL;
	g_autofree gchar *song = g_build_filename(fx->music_dir != NULL ? fx->music_dir : "", ALBUM_DIR,
		"05 - Harbour Clerk.flac", NULL);
	g_autofree gchar *why = NULL;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	/* The setting for tags, of which the page spoke. */
	confirm(fx, o.import);
	tags_on(fx, TRUE);
	said = run(fx, o.import);
	assert_starts(said, "dismissed nothing_wanted: No file of the album was replaced. What replacing does is not what the"
		" page said when you confirmed.");
	assert_untouched(fx, &o);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
	g_clear_pointer(&said, g_free);
	tags_on(fx, FALSE);
	confirm(fx, o.import);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_plan (scope, album_id, label, made_by, state, compared_at)"
		" SELECT 'album', id, 'Copperfen Nights', 'root', 'ready', now() FROM music_album");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_tag_album (plan_id, album_id, place, state, compared_at)"
		" SELECT p.id, p.album_id, 1, 'writing', now() FROM music_tag_plan p");
	waits = run(fx, o.import);
	assert_starts(waits, "waiting music_fix_running");
	assert_untouched(fx, &o);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_tag_album; DELETE FROM music_tag_plan; UPDATE import SET retry_after = NULL");

	/* Another file of that name. */
	g_assert_true(g_file_set_contents(song, "another file", -1, &error));
	g_assert_no_error(error);
	g_free(o.tree);
	o.tree = music_tree(fx);
	said = run(fx, o.import);
	assert_starts(said, "dismissed nothing_wanted: No file of the album was replaced.");
	assert_contains(said, "05 - Harbour Clerk.flac is not the file that was there when you confirmed.");
	assert_untouched(fx, &o);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 0);
	why = offered(fx, o.import, NULL);
	assert_contains(why, "05 - Harbour Clerk.flac");

}

/* ── Replacing, Rename albums, Fix tags and scans ───────────────── */

/* A run of the import that is stopped at the @nth @at with @verdict; what the
 * import says then (%NULL when the run crashed). */
static gchar *
run_stopped(
	Fixture               *fx,
	gint64                 import_id,
	const gchar           *at,
	guint                  nth,
	AxisImportHookVerdict  verdict
){
	g_autoptr(GError) error = NULL;
	gchar *said = NULL;
	AxisImportReport report;
	EndAt stop;

	memset(&stop, 0, sizeof(stop));
	stop.fx = fx;
	stop.at = at;
	stop.nth = nth;
	stop.verdict = verdict;
	memset(&report, 0, sizeof(report));
	axis_import_set_hook(fx->import, end_at_hook, &stop);
	if (verdict == AXIS_IMPORT_HOOK_CRASH)
		g_assert_false(axis_import_run(fx->import, import_id, NULL, &report, &error));
	else
		said = run(fx, import_id);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(stop.seen, >=, nth);
	axis_test_db_exec(fx->t->db, "UPDATE import SET retry_after = NULL");
	return said;
}

/* The replacing that was confirmed stops after @done songs: until the next run
 * goes on, or with @blocked until a person retries or dismisses the import. */
static void
stop_after(
	Fixture     *fx,
	const Offer *o,
	guint        done,
	gboolean     blocked
){
	guint i;

	for (i = 0; i < (blocked ? AXIS_IMPORT_PLACE_ATTEMPTS : 1); i++) {
		g_autofree gchar *said = run_stopped(fx, o->import, "replacing", i == 0 ? done + 1 : 1, AXIS_IMPORT_HOOK_FAIL);

		assert_starts(said, i + 1 == AXIS_IMPORT_PLACE_ATTEMPTS ? "blocked place_failed" : "waiting place_failed");
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file m JOIN music_replace a ON a.import_id = m.import_id"), ==,
		done);
}

static void
act(
	Fixture         *fx,
	const Offer     *o,
	AxisImportAction action
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_import_act(fx->import, o->import, action, 0, 0, "root", NULL, &error));
	g_assert_no_error(error);
}

/* The import goes on, and every song has its new file, in one folder. */
static void
goes_on(
	Fixture     *fx,
	const Offer *o
){
	g_autofree gchar *said = run(fx, o->import);

	assert_starts(said, "imported");
	assert_songs_whole(fx, o, ".flac");
	g_assert_cmpint(query_int(fx, "SELECT count(DISTINCT regexp_replace(f.rel_path, '/[^/]*$', '')) FROM music_file m"
		" JOIN library_file f ON f.id = m.file_id"), ==, 1);
}

static void
scan_music(Fixture *fx)
{
	g_autoptr(AxisScanResult) scan = axis_test_library_scan(fx->t, fx->root_id);

	(void)scan;
}

/*
 * Task 8.15: a crash at a step of the @nth song, and the scan of the disk that
 * the next start makes before the import goes on when asked; the new files are
 * written with tags, or are the download's very files (which are moved).
 * @data: "same|mp3:tags|move:scan|none:nth:step"; the step "exchanged" is a
 * crash after the two names were exchanged and before the row says so.
 */
static void
test_replace_crash_at(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) how = g_strsplit(data, ":", 5);
	const gboolean mp3 = strcmp(how[0], "mp3") == 0;
	const gboolean exchanged = strcmp(how[4], "exchanged") == 0;
	g_auto(Offer) o = { 0 };

	if (!tools(fx))
		return;
	offer_make(fx, &o, mp3 ? tagged_mp3 : NULL);
	tags_on(fx, strcmp(how[1], "tags") == 0);
	confirm(fx, o.import);
	if (strcmp(how[4], "retire_moved") == 0)
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*was moved into the recycle folder, but that could not be recorded*");
	g_assert_null(run_stopped(fx, o.import, exchanged ? "named" : how[4], (guint)atoi(how[3]), AXIS_IMPORT_HOOK_CRASH));
	if (exchanged) {
		axis_test_db_exec(fx->t->db, "UPDATE import_file SET step = 'temp', dest_inode = NULL WHERE step = 'swapped'");
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_file WHERE step = 'swapped'"), ==, 0);
	}
	assert_no_song_lost(fx);
	if (strcmp(how[2], "scan") == 0)
		scan_music(fx);
	goes_on(fx, &o);
	assert_old_kept(fx, &o, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE format = 'FLAC' AND lossless"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file m JOIN import i ON i.id = m.import_id WHERE i.id ="
		" (SELECT max(id) FROM import)"), ==, 12);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
}

static AxisMusicFixHooks replace_hooks;

/* The names' choice changed, so that the album's folder gets another name. */
static void
names_otherwise(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	memset(&replace_hooks, 0, sizeof(replace_hooks));
	replace_hooks.fs_type = 0xef53;
	axis_music_fix_set_hooks(fx->music, &replace_hooks);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_NAMING, "year-album", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_RENAME_ALBUMS, "true", &error));
	g_assert_no_error(error);
}

/* A plan of Rename albums of everything. */
static gint64
rename_plan(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gint64 plan = 0;

	g_assert_true(axis_music_move_plan(fx->music, AXIS_MUSIC_MOVE_SCOPE_ALL, 0, "root", &plan, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_move_plan_make(fx->music, NULL, plan, &error));
	g_assert_no_error(error);
	return plan;
}

/* A person's yes to @plan: the run. */
static gint64
rename_yes(
	Fixture *fx,
	gint64   plan
){
	g_auto(AxisMusicMoveBatch) batch = { 0 };
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	gint64 id = 0;

	g_assert_no_error(error);
	g_assert_true(axis_music_move_batch(conn, plan, 0, &batch, &error));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_true(axis_music_move_confirm(fx->music, plan, 0, batch.digest, "root", &id, &error));
	g_assert_no_error(error);
	return id;
}

/* What the undo of the run @id says of its one album: why it stays, "" when it
 * can go back.  With @yes, a person's yes to it, which is refused when it
 * stays. */
static gchar *
rename_undo(
	Fixture  *fx,
	gint64    id,
	gboolean  yes
){
	g_auto(AxisMusicMoveUndo) back = { 0 };
	g_autoptr(GError) error = NULL;
	const AxisMusicMoveUndoAlbum *a;
	gint64 undo = 0;

	g_assert_true(axis_music_move_undo_look(fx->music, id, 0, &back, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(back.albums->len, ==, 1);
	a = g_ptr_array_index(back.albums, 0);
	g_assert_cmpuint(back.can, ==, a->code == NULL ? 1 : 0);
	if (yes && a->code == NULL) {
		g_assert_true(axis_music_move_undo_confirm(fx->music, id, 0, back.digest, "root", &undo, &error));
		g_assert_no_error(error);
	} else if (yes) {
		g_assert_false(axis_music_move_undo_confirm(fx->music, id, 0, back.digest, "root", &undo, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	}
	return g_strdup(a->code != NULL ? a->code : "");
}

/* The job of Rename albums; the state of the last album of a run then. */
static gchar *
rename_go(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	axis_test_db_exec(fx->t->db, "UPDATE music_move_album SET try_at = NULL");
	g_assert_true(axis_music_move_run(fx->music, NULL, 0, &error));
	g_assert_no_error(error);
	return q(fx, "SELECT concat_ws(' ', state, reason, waits_for) FROM music_move_album ORDER BY id DESC LIMIT 1");
}

/*
 * Task 8.15.  The album is replaced in part, its import waits or (@data
 * "blocked") a person has to look: a plan of Rename albums made then leaves the
 * album out and says why, and the replacing finishes in one folder.
 */
static void
test_replace_rename_part_way(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *state = NULL;

	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	confirm(fx, o.import);
	stop_after(fx, &o, 4, data != NULL);
	names_otherwise(fx);
	(void)rename_plan(fx);
	state = q(fx, "SELECT concat_ws(' ', state, reason) FROM music_move_album ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(state, ==, "left being_replaced");
	g_assert_nonnull(strstr(axis_music_move_reason_text("being_replaced"), "are being replaced"));
	if (data != NULL)
		act(fx, &o, AXIS_IMPORT_ACT_RETRY);
	goes_on(fx, &o);
	/* (Once it is over, the album can be renamed.) */
	(void)rename_plan(fx);
	g_free(state);
	state = q(fx, "SELECT state FROM music_move_album ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(state, ==, "planned");
}

/* A run of Rename albums that a person confirmed before they had the files
 * replaced waits for that, and finds the album another one then. */
static void
test_replace_rename_waits(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *state = NULL;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	names_otherwise(fx);
	(void)rename_yes(fx, rename_plan(fx));
	confirm(fx, o.import);
	stop_after(fx, &o, 0, FALSE);
	state = rename_go(fx);
	g_assert_cmpstr(state, ==, "planned " AXIS_MUSIC_REPLACING_WAITS);
	goes_on(fx, &o);
	g_free(state);
	state = rename_go(fx);
	g_assert_cmpstr(state, ==, "not_moved changed_since_plan");
	assert_songs_whole(fx, &o, ".flac");
}

/*
 * Task 8.15.  An album that was renamed and then replaced.  With new files of
 * the same names the undo of the rename gives them the old folder back; with
 * others ("mp3") none of the files that the run knows is there, and the undo
 * says so and leaves the album.  Either way each song has its file, also after
 * the scans of the next days.
 */
static void
test_replace_rename_undo_after(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *state = NULL;
	g_autofree gchar *code = NULL;
	gint64 id;
	guint i;

	if (!tools(fx))
		return;
	offer_make(fx, &o, data != NULL ? tagged_mp3 : NULL);
	names_otherwise(fx);
	id = rename_yes(fx, rename_plan(fx));
	state = rename_go(fx);
	assert_starts(state, "moved");
	confirm(fx, o.import);
	goes_on(fx, &o);
	code = rename_undo(fx, id, TRUE);
	g_free(state);
	state = rename_go(fx);
	assert_starts(state, "moved");
	for (i = 0; i < 4; i++)
		scan_music(fx);
	assert_songs_whole(fx, &o, ".flac");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 12);
	g_assert_cmpstr(code, ==, data != NULL ? "replaced_since" : "");
	g_assert_true(g_str_has_prefix(axis_music_move_reason_text("replaced_since"), "None of the files that this run renamed"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file WHERE state = 'present' AND rel_path LIKE '" ALBUM_DIR
		"/%'"), ==, data != NULL ? 0 : 12);
}

/*
 * The undo of a rename of an album that is replaced in part (4 of its 12 songs)
 * by files of the same names.  Asked for then (no @data), it says why the album
 * stays; confirmed before, it waits ("waits"), leaves the album out when a
 * person has to look at the import ("blocked"), and once the import was
 * dismissed ("dismissed") it gives all 12 files the old folder back.
 */
static void
test_replace_rename_undo_part_way(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *state = NULL;
	g_autofree gchar *code = NULL;
	gint64 id;

	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	names_otherwise(fx);
	id = rename_yes(fx, rename_plan(fx));
	state = rename_go(fx);
	assert_starts(state, "moved");
	if (data != NULL) {
		code = rename_undo(fx, id, TRUE);
		g_assert_cmpstr(code, ==, "");
	}
	confirm(fx, o.import);
	stop_after(fx, &o, 4, g_strcmp0(data, "blocked") == 0 || g_strcmp0(data, "dismissed") == 0);
	if (data == NULL) {
		code = rename_undo(fx, id, TRUE);
		g_assert_cmpstr(code, ==, "being_replaced");
	}
	if (g_strcmp0(data, "dismissed") == 0) {
		act(fx, &o, AXIS_IMPORT_ACT_DISMISS);
		g_free(state);
		state = rename_go(fx);
		assert_starts(state, "moved");
		assert_songs_whole(fx, &o, ".flac");
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM library_file f JOIN music_file m ON m.file_id = f.id WHERE"
			" f.rel_path LIKE '" ALBUM_DIR "/%'"), ==, 12);
		return;
	}
	if (data != NULL) {
		const gboolean blocked = strcmp(data, "blocked") == 0;

		g_free(state);
		state = rename_go(fx);
		g_assert_cmpstr(state, ==, blocked ? "not_moved being_replaced" : "planned " AXIS_MUSIC_REPLACING_WAITS);
		if (blocked)
			act(fx, &o, AXIS_IMPORT_ACT_RETRY);
	}
	goes_on(fx, &o);
	if (g_strcmp0(data, "waits") == 0) {
		g_free(state);
		state = rename_go(fx);
		g_assert_cmpstr(state, ==, "not_moved replaced_since");
		assert_songs_whole(fx, &o, ".flac");
	}
}

/* A comparison of the album by Fix tags: its plan; *@state: what came of it. */
static gint64
fix_compare(
	Fixture  *fx,
	gint64    album,
	gchar   **state
){
	g_autoptr(GError) error = NULL;
	gint64 plan = 0;

	names_otherwise(fx);
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_NAMING, "album-year", &error));
	axis_music_set_probe(fx->music, fx->probe);
	g_assert_true(axis_settings_set(fx->settings, "music.fix_tags", "true", &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_plan(fx->music, AXIS_MUSIC_FIX_SCOPE_ALBUM, album, "root", &plan, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_compare(fx->music, query_int(fx, "SELECT max(id) FROM music_tag_album"), NULL, &error));
	g_assert_no_error(error);
	*state = q(fx, "SELECT concat_ws(' ', state, reason) FROM music_tag_album ORDER BY id DESC LIMIT 1");
	return plan;
}

/* A person's yes to @plan: the run. */
static gint64
fix_yes(
	Fixture *fx,
	gint64   plan
){
	static const AxisMusicFixAsk all = { (1u << AXIS_MUSIC_FIX_N_GROUPS) - 1, TRUE, FALSE, -1, -1 };
	g_auto(AxisMusicFixBatch) batch = { 0 };
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	g_assert_true(axis_music_fix_batch(fx->music, plan, &all, &batch, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_run_confirm(fx->music, plan, &all, batch.digest, "root", &id, &error));
	g_assert_no_error(error);
	return id;
}

/* The job of Fix tags; the state of the album then, and why its undo left it. */
static gchar *
fix_go(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET run_try_at = NULL");
	g_assert_true(axis_music_fix_tags_run(fx->music, NULL, 0, &error));
	g_assert_no_error(error);
	return q(fx, "SELECT concat_ws(' ', state, reason, undo_left, said) FROM music_tag_album ORDER BY id DESC LIMIT 1");
}

/* The album's tags written by a run of Fix tags, and @o's files as they are
 * then. */
static gint64
fix_tags(
	Fixture *fx,
	Offer   *o
){
	g_autofree gchar *state = NULL;
	gint64 id = fix_yes(fx, fix_compare(fx, o->album, &state));

	assert_starts(state, "planned");
	g_free(state);
	state = fix_go(fx);
	assert_starts(state, "written");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_file WHERE step = 'settled'"), ==, 12);
	g_free(o->files);
	o->files = q(fx, FILE_ROWS);
	return id;
}

/* Fix tags compares the album while it is replaced in part: it leaves the album
 * out and says why, and the replacing finishes. */
static void
test_replace_fix_part_way(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *state = NULL;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	confirm(fx, o.import);
	stop_after(fx, &o, 4, FALSE);
	(void)fix_compare(fx, o.album, &state);
	g_assert_cmpstr(state, ==, "left being_replaced");
	goes_on(fx, &o);
	g_free(state);
	(void)fix_compare(fx, o.album, &state);
	assert_starts(state, "planned");
}

/* A run of Fix tags that a person confirmed before they had the files replaced
 * waits for that; one of a replacing that a person has to look at ("blocked")
 * ends without the album. */
static void
test_replace_fix_waits(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *state = NULL;

	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	(void)fix_yes(fx, fix_compare(fx, o.album, &state));
	confirm(fx, o.import);
	stop_after(fx, &o, 4, data != NULL);
	g_free(state);
	state = fix_go(fx);
	g_assert_cmpstr(state, ==, data != NULL ? "not_written being_replaced" : "planned " AXIS_MUSIC_REPLACING_WAITS);
	if (data != NULL)
		act(fx, &o, AXIS_IMPORT_ACT_RETRY);
	goes_on(fx, &o);
	if (data == NULL) {
		g_free(state);
		state = fix_go(fx);
		assert_starts(state, "not_written changed_since_plan");
		assert_songs_whole(fx, &o, ".flac");
	}
}

/*
 * The undo of Fix tags of an album that is replaced in part.  Asked for then
 * (no @data), it says why the album stays.  Confirmed before, no replacing can
 * be confirmed until it is over; and had one been all the same, the undo waits
 * for it ("waits"), and leaves the album out when a person has to look at the
 * import ("blocked").  The replacing finishes.
 */
static void
test_replace_fix_undo_part_way(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *state = NULL;
	gint64 undo_id = 0;
	gint64 id;

	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	id = fix_tags(fx, &o);
	if (data != NULL) {
		g_assert_true(axis_music_fix_undo_look(fx->music, id, 0, TRUE, &undo, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(undo.can, ==, 12);
		g_assert_true(axis_music_fix_undo_confirm(fx->music, id, 0, TRUE, undo.digest, "root", &undo_id, &error));
		g_assert_no_error(error);
		{
			g_autofree gchar *digest = NULL;
			g_autofree gchar *why = offered(fx, o.import, &digest);

			g_assert_cmpstr(why, ==, "");
			g_assert_false(axis_music_replace_confirm(fx->music, o.import, digest, "root", &error));
			g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
			g_clear_error(&error);
		}
		axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET undo_over = now() WHERE undo_id IS NOT NULL");
	}
	confirm(fx, o.import);
	if (data != NULL)
		axis_test_db_exec(fx->t->db, "UPDATE music_tag_album SET undo_over = NULL WHERE undo_id IS NOT NULL");
	stop_after(fx, &o, 4, g_strcmp0(data, "blocked") == 0);
	if (data == NULL) {
		const AxisMusicFixUndoLeft *left;

		g_assert_true(axis_music_fix_undo_look(fx->music, id, 0, TRUE, &undo, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(undo.can, ==, 0);
		g_assert_cmpuint(undo.left->len, ==, 1);
		left = g_ptr_array_index(undo.left, 0);
		g_assert_cmpstr(left->code, ==, "being_replaced");
		assert_contains(left->said, "are being replaced");
		g_assert_false(axis_music_fix_undo_confirm(fx->music, id, 0, TRUE, undo.digest, "root", &undo_id, &error));
		g_clear_error(&error);
	} else {
		const gboolean blocked = strcmp(data, "blocked") == 0;

		state = fix_go(fx);
		if (blocked)
			assert_starts(state, "written being_replaced");
		else
			assert_starts(state, "written " AXIS_MUSIC_REPLACING_WAITS);
		if (blocked)
			act(fx, &o, AXIS_IMPORT_ACT_RETRY);
	}
	goes_on(fx, &o);
	if (g_strcmp0(data, "waits") == 0) {
		g_free(state);
		state = fix_go(fx);
		assert_songs_whole(fx, &o, ".flac");
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_undo WHERE state IN ('waiting', 'running')"), ==, 0);
	}
}

/* The originals of Fix tags with an end that is about two days from now. */
#define ORIGINALS_END "SELECT count(*) FROM import_recycle WHERE import_id IS NULL AND how = 'linked' AND state = 'kept'" \
	" AND remove_after BETWEEN now() + interval '47 hours' AND now() + interval '49 hours'"

/*
 * Fix tags wrote the album, then a person had its files replaced.  The undo of
 * that run puts no original over a new file.  The originals of the songs that
 * were replaced get an end, not before the time that the page said, whatever
 * the new files are called; those of the 8 songs that keep their files when the
 * import is dismissed part-way ("dismissed") stay with Fix tags, and go when
 * their period is over.
 */
static void
test_replace_fix_originals(Fixture *fx, gconstpointer data)
{
	const gboolean part = g_strcmp0(data, "dismissed") == 0;
	const gint done = part ? 4 : 12;
	g_auto(Offer) o = { 0 };
	g_auto(AxisMusicFixUndo) undo = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *held = NULL;
	gboolean changed = FALSE;
	gint64 id;

	if (!tools(fx))
		return;
	offer_make(fx, &o, data != NULL ? tagged_mp3 : NULL);
	id = fix_tags(fx, &o);
	{
		g_autoptr(AxisMusicReplace) plan = NULL;

		g_assert_true(axis_music_replace_read(fx->music, o.import, &plan, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(plan->originals, ==, 12);
	}
	confirm(fx, o.import);
	g_assert_cmpint(query_int(fx, ORIGINALS_END), ==, 0);
	if (part) {
		stop_after(fx, &o, 4, TRUE);
		g_assert_cmpint(query_int(fx, ORIGINALS_END), ==, 0);
		act(fx, &o, AXIS_IMPORT_ACT_DISMISS);
		assert_songs_whole(fx, &o, NULL);
	} else {
		goes_on(fx, &o);
	}
	g_assert_cmpint(query_int(fx, ORIGINALS_END), ==, done);
	g_assert_true(axis_music_fix_undo_look(fx->music, id, 0, TRUE, &undo, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(undo.can, ==, 12 - done);
	/* The originals' time is over. */
	g_assert_true(axis_music_fix_looks_right(fx->music, o.album, "root", &changed, &error));
	g_assert_no_error(error);
	axis_test_db_exec(fx->t->db, "UPDATE music_tag_file SET original_until = now() - interval '1 hour'");
	g_assert_true(axis_music_fix_release(fx->music, NULL, &error));
	g_assert_no_error(error);
	held = q(fx, "SELECT string_agg(DISTINCT coalesce(reason, 'none'), ',') FROM music_tag_original");
	g_assert_cmpstr(held, ==, NULL);
	g_assert_cmpint(query_int(fx, ORIGINALS_END), ==, done);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND remove_after IS NULL"), ==, 0);
}

/* The cleanup while the album is replaced in part removes nothing, and what is
 * replaced after the setting was changed is kept as long as the page said. */
static void
test_replace_cleanup_part_way(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	AxisImportCleanupReport report;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	confirm(fx, o.import);
	stop_after(fx, &o, 4, FALSE);
	import_set(fx, AXIS_IMPORT_SETTING_RETENTION, "0");
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(fx->import, 0, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 4);
	goes_on(fx, &o);
	g_assert_true(axis_import_run_cleanup(fx->import, 0, &report, &error));
	g_assert_no_error(error);
	assert_songs_whole(fx, &o, ".flac");
	assert_old_kept(fx, &o, 12);
}

/*
 * The album's old files are on another disk than its Music folder: they go to
 * the recycle folder of their own disk; and that disk away after the 5th song
 * ("away") makes the import wait, and it finishes once it is back.
 */
static void
test_replace_other_disk(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *disk2 = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *home = NULL;
	gint64 volume;
	gint64 root;
	guint i;

	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	disk2 = axis_test_library_disk(fx->t, "disk2");
	volume = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	root = axis_test_library_add_root(fx->t, volume, disk2, "music", AXIS_MEDIA_MUSIC);
	g_free(q(fx, "UPDATE music_album SET root_id = %" G_GINT64_FORMAT " RETURNING id", root));
	confirm(fx, o.import);
	if (data != NULL) {
		EndAt stop;

		memset(&stop, 0, sizeof(stop));
		stop.fx = fx;
		stop.at = "linked";
		stop.nth = 5;
		stop.unplug = TRUE;
		axis_import_set_hook(fx->import, end_at_hook, &stop);
		said = run(fx, o.import);
		axis_import_set_hook(fx->import, NULL, NULL);
		assert_starts(said, "waiting ");
		axis_test_library_plug(fx->t, fx->disk, "away");
		axis_test_db_exec(fx->t->db, "UPDATE import SET retry_after = NULL");
	}
	after = run(fx, o.import);
	assert_starts(after, "imported");
	assert_old_kept(fx, &o, 12);
	home = fx->music_dir;
	fx->music_dir = g_build_filename(disk2, "music", NULL);
	assert_songs_whole(fx, &o, ".flac");
	for (i = 0; i < 12; i++) {
		g_autofree gchar *old = g_strdup_printf("%s/" ALBUM_DIR "/%02u - %s.mp3", home, i + 1, tracks[i].title);

		g_assert_false(g_file_test(old, G_FILE_TEST_EXISTS));
	}
}

/* An old name in other capital letters: the new file takes it, and there are
 * never two that differ by letters only. */
static void
test_replace_letters(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *from = NULL;
	g_autofree gchar *to = NULL;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	from = g_build_filename(fx->music_dir, ALBUM_DIR "/05 - Harbour Clerk.flac", NULL);
	to = g_build_filename(fx->music_dir, ALBUM_DIR "/05 - harbour CLERK.flac", NULL);
	g_assert_cmpint(g_rename(from, to), ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE library_file SET rel_path = '" ALBUM_DIR "/05 - harbour CLERK.flac'"
		" WHERE rel_path = '" ALBUM_DIR "/05 - Harbour Clerk.flac'");
	confirm(fx, o.import);
	goes_on(fx, &o);
	assert_old_kept(fx, &o, 12);
	g_assert_true(in_music(fx, ALBUM_DIR "/05 - harbour CLERK.flac"));
	g_assert_false(in_music(fx, ALBUM_DIR "/05 - Harbour Clerk.flac"));
}

/*
 * Axis dies when all new files are ready and none is in its place, and the
 * download is gone at the next start.  No song is replaced, and none gets a
 * second file: the import says where the new files are, which may be the only
 * copies, and a person can dismiss it, after which they are still there and
 * nothing opens the import again; or put the download back and retry.  @data:
 * "same|mp3:tags|move" as in test_replace_crash_at().
 */
static void
test_replace_download_gone(Fixture *fx, gconstpointer data)
{
	const gboolean mp3 = g_str_has_prefix(data, "mp3:");
	const gboolean tags = g_str_has_suffix(data, ":tags");
	g_auto(Offer) o = { 0 };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *away = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *state = NULL;
	AxisImportCleanupReport report;
	guint round;

	if (!tools(fx))
		return;
	offer_make(fx, &o, mp3 ? tagged_mp3 : NULL);
	tags_on(fx, tags);
	confirm(fx, o.import);
	g_assert_null(run_stopped(fx, o.import, "staged", 1, AXIS_IMPORT_HOOK_CRASH));
	dir = download_dir(fx, AGAIN);
	away = g_strconcat(fx->t->dir, "/gone", NULL);
	g_assert_cmpint(g_rename(dir, away), ==, 0);
	/* (A retry says the same, and loses none of them.) */
	for (round = 0; round < 2; round++) {
		g_auto(GStrv) parts = NULL;
		g_autofree gchar *tree = NULL;

		if (round > 0)
			act(fx, &o, AXIS_IMPORT_ACT_RETRY);
		g_free(said);
		said = run(fx, o.import);
		assert_starts(said, "blocked new_files_kept: No file of the album was replaced. Axis had made 12 new files ready");
		assert_songs_there(fx, &o, mp3 ? ".mp3" : ".flac");
		tree = music_tree(fx);
		parts = g_strsplit(tree, ".axis-partial-", -1);
		g_assert_cmpuint(g_strv_length(parts), ==, 13);
	}
	if (mp3 && tags) {
		/* The download is back: the album is replaced after all. */
		g_assert_cmpint(g_rename(away, dir), ==, 0);
		act(fx, &o, AXIS_IMPORT_ACT_RETRY);
		goes_on(fx, &o);
		assert_old_kept(fx, &o, 12);
		return;
	}
	act(fx, &o, AXIS_IMPORT_ACT_DISMISS);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(fx->import, 0, &report, &error));
	g_assert_no_error(error);
	state = q(fx, "SELECT state || ' ' || reason_text FROM import WHERE id = %" G_GINT64_FORMAT, o.import);
	assert_starts(state, "dismissed Dismissed by a person");
	assert_contains(state, "The new files that Axis had made ready stay in the album's folder");
	assert_songs_there(fx, &o, mp3 ? ".mp3" : ".flac");
	{
		g_autofree gchar *tree = music_tree(fx);
		g_autofree gchar *files = q(fx, FILE_ROWS);
		g_auto(GStrv) parts = g_strsplit(tree, ".axis-partial-", -1);

		g_assert_cmpuint(g_strv_length(parts), ==, 13);
		g_assert_cmpstr(files, ==, o.files);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
}

/*
 * The same after 4 songs were replaced: each song has one whole file, the old one
 * or the new one, and the other 8 new files stay under their temporary names,
 * also after a dismissal; and with the download back the rest is replaced.
 * @data: as in test_replace_download_gone().
 */
static void
test_replace_download_gone_part_way(Fixture *fx, gconstpointer data)
{
	const gboolean mp3 = g_str_has_prefix(data, "mp3:");
	g_auto(Offer) o = { 0 };
	g_autofree gchar *dir = NULL;
	g_autofree gchar *away = NULL;
	g_autofree gchar *said = NULL;

	if (!tools(fx))
		return;
	offer_make(fx, &o, mp3 ? tagged_mp3 : NULL);
	tags_on(fx, g_str_has_suffix(data, ":tags"));
	confirm(fx, o.import);
	g_assert_null(run_stopped(fx, o.import, "replacing", 5, AXIS_IMPORT_HOOK_CRASH));
	dir = download_dir(fx, AGAIN);
	away = g_strconcat(fx->t->dir, "/gone", NULL);
	g_assert_cmpint(g_rename(dir, away), ==, 0);
	said = run(fx, o.import);
	assert_starts(said, "blocked new_files_kept: The album is replaced in part");
	assert_contains(said, "Axis had made 8 other new files ready");
	assert_no_song_lost(fx);
	scan_music(fx);
	assert_songs_there(fx, &o, NULL);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle WHERE state = 'kept'"), ==, 4);
	if (g_str_has_prefix(data, "same:")) {
		g_assert_cmpint(g_rename(away, dir), ==, 0);
		act(fx, &o, AXIS_IMPORT_ACT_RETRY);
		goes_on(fx, &o);
		assert_old_kept(fx, &o, 12);
		return;
	}
	act(fx, &o, AXIS_IMPORT_ACT_DISMISS);
	assert_songs_there(fx, &o, NULL);
	assert_old_kept(fx, &o, 4);
	{
		g_autofree gchar *tree = music_tree(fx);
		g_auto(GStrv) parts = g_strsplit(tree, ".axis-partial-", -1);

		g_assert_cmpuint(g_strv_length(parts), ==, 9);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
}

/* The album has a file of no song: the download has none for it, and nothing is
 * offered that would leave it beside the new ones. */
static void
test_replace_extra_file(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *from = NULL;
	g_autofree gchar *to = NULL;
	g_autofree gchar *bytes = NULL;
	g_autofree gchar *why = NULL;
	gsize length = 0;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	from = g_build_filename(fx->music_dir, ALBUM_DIR "/12 - Last Ferry.mp3", NULL);
	to = g_build_filename(fx->music_dir, ALBUM_DIR "/13 - Pier Lights.mp3", NULL);
	g_assert_true(g_file_get_contents(from, &bytes, &length, NULL));
	g_assert_true(g_file_set_contents(to, bytes, (gssize)length, NULL));
	scan_music(fx);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_file (album_id, file_id, format) SELECT a.id, f.id, 'MP3' FROM music_album a,"
		" library_file f WHERE f.rel_path LIKE '%13 - Pier Lights.mp3' ON CONFLICT DO NOTHING");
	why = offered(fx, o.import, NULL);
	g_assert_nonnull(why);
	g_assert_nonnull(strstr(why, "The album also has"));
}

/* An import of an album as any other (nothing is replaced).  Two songs could
 * each be neither given their names nor put back.  Both stay recorded, also by a
 * next run that finds them so: each may be the only copy.  Once there is room,
 * the album is whole. */
static void
test_two_stranded(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *folder = download_dir(fx, FLAC);
	AxisTestStrand strand = { fx->t->db, folder, fx->music_dir, 0, 2, 0 };
	g_autofree gchar *said = NULL;
	g_autofree gchar *tree = NULL;
	gint64 album;
	gint64 id = 0;
	guint i;

	(void)data;
	if (!tools(fx))
		return;
	tags_on(fx, FALSE);
	album = copperfen(fx);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*a moved file could not be put back in the download*");
	axis_import_set_hook(fx->import, axis_test_strand_hook, &strand);
	said = import_tracks(fx, album, FLAC, tagged, 1, 12, &id);
	axis_import_set_hook(fx->import, NULL, NULL);
	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;

		assert_starts(said, "blocked moved_file_kept");
		axis_test_strand_assert(&strand);
		if (i == 1)
			axis_test_strand_make_room(&strand);
		g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, 0, 0, "root", NULL, &error));
		g_assert_no_error(error);
		g_free(said);
		said = run(fx, id);
	}
	assert_starts(said, "imported");
	g_assert_cmpint(songs_of(fx, album), ==, 12);
	tree = music_tree(fx);
	g_assert_null(strstr(tree, ".axis-partial-"));
}

/* Replacing: what a crash, a person or a run does meanwhile. */

/* Every song's row names a file that is there, with that inode and size, and no
 * two rows name one. */
static void
assert_rows_true(Fixture *fx)
{
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	g_assert_true(axis_db_pool_exec(fx->t->pool, "SELECT f.rel_path, f.inode, f.size, f.state FROM music_file m"
		" JOIN library_file f ON f.id = m.file_id ORDER BY m.id", 0, NULL, &rows, &error));
	g_assert_no_error(error);
	g_assert_cmpint(axis_db_result_get_n_rows(rows), ==, 12);
	for (i = 0; i < 12; i++) {
		g_autofree gchar *path = g_build_filename(fx->music_dir, axis_db_result_get_text(rows, i, 0), NULL);
		GStatBuf st;

		g_assert_cmpstr(axis_db_result_get_text(rows, i, 3), ==, "present");
		if (g_stat(path, &st) != 0)
			g_error("the row names %s, which is not there", path);
		g_assert_cmpint((gint64)st.st_ino, ==, g_ascii_strtoll(axis_db_result_get_text(rows, i, 1), NULL, 10));
		g_assert_cmpint((gint64)st.st_size, ==, g_ascii_strtoll(axis_db_result_get_text(rows, i, 2), NULL, 10));
	}
	g_assert_cmpint(query_int(fx, "SELECT count(DISTINCT file_id) FROM music_file"), ==, 12);
}

/* The scans and the recognition that follow a person's work in the folders. */
static void
settled(Fixture *fx)
{
	guint i;

	for (i = 0; i < 4; i++)
		scan_music(fx);
	recognize(fx);
	for (i = 0; i < 4; i++)
		scan_music(fx);
	/* (Recognition chooses the names that it finds.) */
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_NAMING, "year-album", NULL));
}

/*
 * The album is renamed; then 4 of its 12 songs are replaced by files of other
 * names, and a person dismisses the rest.  Then the undo of the rename.  @data
 * NULL: the 8 songs that kept their files take the folder back, and the new
 * files go with it.  A person who moves those 8 out leaves only files in the
 * folder that the run never saw, so it stays as it is, and the page of the undo
 * says so ("before") or its run does, when they were moved after the yes
 * ("after"; "after-scan": and a scan saw it).  Every row is true at once,
 * without a scan.
 */
static void
test_replace_rename_undo_moved_out(Fixture *fx, gconstpointer data)
{
	const gboolean before = g_strcmp0(data, "before") == 0;
	const gboolean scan = before || g_strcmp0(data, "after-scan") == 0;
	g_auto(Offer) o = { 0 };
	g_autofree gchar *state = NULL;
	g_autofree gchar *code = NULL;
	g_autofree gchar *tree = NULL;
	g_autofree gchar *rows = NULL;
	g_autofree gchar *now = NULL;
	gint64 id;

	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	names_otherwise(fx);
	id = rename_yes(fx, rename_plan(fx));
	state = rename_go(fx);
	assert_starts(state, "moved");
	confirm(fx, o.import);
	stop_after(fx, &o, 4, TRUE);
	act(fx, &o, AXIS_IMPORT_ACT_DISMISS);
	assert_rows_true(fx);
	scan_music(fx);
	if (!before) {
		code = rename_undo(fx, id, TRUE);
		g_assert_cmpstr(code, ==, "");
	}
	if (data != NULL) {
		g_autofree gchar *folder = q(fx, "SELECT regexp_replace(f.rel_path, '/[^/]*$', '') FROM music_file m"
			" JOIN library_file f ON f.id = m.file_id LIMIT 1");
		g_autofree gchar *elsewhere = g_build_filename(fx->music_dir, "Bo Sample", "Kept apart", NULL);
		guint moved = 0;
		guint i;

		g_assert_cmpint(g_mkdir_with_parents(elsewhere, 0755), ==, 0);
		for (i = 0; i < 12; i++) {
			g_autofree gchar *name = g_strdup_printf("%02u - %s.mp3", i + 1, tracks[i].title);
			g_autofree gchar *from = g_build_filename(fx->music_dir, folder, name, NULL);
			g_autofree gchar *to = g_build_filename(elsewhere, name, NULL);

			if (!g_file_test(from, G_FILE_TEST_EXISTS))
				continue;
			g_assert_cmpint(g_rename(from, to), ==, 0);
			moved++;
		}
		g_assert_cmpuint(moved, ==, 8);
		if (scan) {
			settled(fx);
			assert_rows_true(fx);
		}
	}
	tree = music_tree(fx);
	rows = q(fx, FILE_ROWS);
	if (before) {
		code = rename_undo(fx, id, TRUE);
		g_assert_cmpstr(code, ==, "replaced_since");
	} else {
		g_free(state);
		state = rename_go(fx);
		g_assert_cmpstr(state, ==, data != NULL ? "not_moved replaced_since" : "moved");
	}
	now = music_tree(fx);
	if (data != NULL) {
		g_autofree gchar *rows_now = q(fx, FILE_ROWS);

		g_assert_cmpstr(now, ==, tree);
		g_assert_cmpstr(rows_now, ==, rows);
	}
	/* (The 8 that were moved with no scan since: the person's doing.) */
	if (data != NULL && !scan)
		settled(fx);
	assert_rows_true(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_file WHERE format = 'FLAC'"), ==, 4);
}

static struct
{
	Fixture  *fx;
	gint64    import;
	gboolean  done;
	gchar    *said;
} press;

static gboolean
press_point(
	gpointer     data,
	const gchar *point
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *why = NULL;

	(void)data;
	if (strcmp(point, "checked") != 0 || press.done)
		return TRUE;
	press.done = TRUE;
	why = offered(press.fx, press.import, &digest);
	g_assert_cmpstr(why, ==, "");
	g_assert_false(axis_music_replace_confirm(press.fx->music, press.import, digest, "root", &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	press.said = g_strdup(error->message);
	return TRUE;
}

/*
 * A person presses Replace between a run's checks of the album and its
 * beginning: the run has the album's claim, so the press is refused with the
 * run's name as the reason, and leaves nothing, and the run does its work.
 * @data "rename": the undo of a rename; "fix": a run of Fix tags.
 */
static void
test_replace_press_during(Fixture *fx, gconstpointer data)
{
	const gboolean fix = strcmp(data, "fix") == 0;
	g_auto(Offer) o = { 0 };
	g_autofree gchar *state = NULL;

	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	names_otherwise(fx);
	if (fix) {
		(void)fix_yes(fx, fix_compare(fx, o.album, &state));
	} else {
		g_autofree gchar *code = NULL;
		gint64 id = rename_yes(fx, rename_plan(fx));

		state = rename_go(fx);
		assert_starts(state, "moved");
		code = rename_undo(fx, id, TRUE);
		g_assert_cmpstr(code, ==, "");
	}
	g_free(state);
	memset(&press, 0, sizeof(press));
	press.fx = fx;
	press.import = o.import;
	replace_hooks.point = press_point;
	state = fix ? fix_go(fx) : rename_go(fx);
	replace_hooks.point = NULL;
	g_assert_true(press.done);
	assert_starts(press.said, fix ? "A run of Fix tags has this album's files to do, so nothing was done" :
		"A run of Rename albums has this album's files to do, so nothing was done");
	g_clear_pointer(&press.said, g_free);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
	assert_starts(state, fix ? "written" : "moved");
	scan_music(fx);
	assert_rows_true(fx);
}

/*
 * 4 songs are replaced, and the 12th song's old file is another one by then:
 * the import ends partly imported, and says to retry once that is put right.
 * Until then Rename albums leaves the album out; the old file put back, a retry
 * replaces the rest.
 */
static void
test_replace_partial_retry(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *said = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *place = NULL;
	g_autofree gchar *aside = NULL;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	scan_music(fx);
	confirm(fx, o.import);
	stop_after(fx, &o, 4, FALSE);
	place = g_build_filename(fx->music_dir, ALBUM_DIR "/12 - Last Ferry.mp3", NULL);
	aside = g_strconcat(fx->t->dir, "/aside.mp3", NULL);
	g_assert_cmpint(g_rename(place, aside), ==, 0);
	g_assert_true(g_file_set_contents(place, "another file of a person's", -1, NULL));
	scan_music(fx);
	said = run(fx, o.import);
	assert_starts(said, "partial partly_imported");
	names_otherwise(fx);
	(void)rename_plan(fx);
	state = q(fx, "SELECT concat_ws(' ', state, reason) FROM music_move_album ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(state, ==, "left being_replaced");
	g_assert_cmpint(g_rename(aside, place), ==, 0);
	scan_music(fx);
	act(fx, &o, AXIS_IMPORT_ACT_RETRY);
	goes_on(fx, &o);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_replace"), ==, 0);
}

/*
 * A crash between the old file's second name in the recycle folder and the
 * record of it (the row still says "moving"), then a scan, which counts both
 * names; with @data "stranger", another program's name of the 7th song's file
 * too.
 */
static void
test_replace_link_unrecorded(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *said = NULL;

	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	confirm(fx, o.import);
	g_assert_null(run_stopped(fx, o.import, "old_linked", 1, AXIS_IMPORT_HOOK_CRASH));
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET state = 'moving', recycle_path = NULL, remove_after = NULL"
		" WHERE import_id IS NOT NULL");
	if (g_strcmp0(data, "stranger") == 0) {
		g_autofree gchar *from = g_build_filename(fx->music_dir, ALBUM_DIR "/07 - Low Fen Light.flac", NULL);
		g_autofree gchar *to = g_build_filename(fx->disk, "seeds-still.flac", NULL);

		g_assert_cmpint(link(from, to), ==, 0);
	}
	scan_music(fx);
	if (data == NULL) {
		goes_on(fx, &o);
		assert_old_kept(fx, &o, 12);
		return;
	}
	said = run(fx, o.import);
	assert_starts(said, "dismissed nothing_wanted");
	assert_contains(said, "hard link");
	assert_songs_whole(fx, &o, ".flac");
	{
		g_autofree gchar *files = q(fx, FILE_ROWS);

		g_assert_cmpstr(files, ==, o.files);
	}
}

/*
 * What each page promised, with the setting for kept files changed between.
 * @data "FIX:PAGE:RUN" in days: at Fix tags, at the confirmation, at the run.
 * Each original goes no earlier than Fix tags' own time and than the
 * confirmation's from now, and each has an end.
 */
static void
test_replace_originals_promise(Fixture *fx, gconstpointer data)
{
	g_auto(GStrv) days = g_strsplit(data, ":", 3);
	g_auto(Offer) o = { 0 };
	g_autofree gchar *sql = NULL;
	const gint fix = atoi(days[0]);
	const gint page = atoi(days[1]);
	guint i;

	if (!tools(fx))
		return;
	offer_make(fx, &o, tagged_mp3);
	for (i = 0; i < 3; i++) {
		g_autofree gchar *value = g_strcmp0(days[i], "0") == 0 ? g_strdup("0") : g_strdup_printf("%sd", days[i]);

		import_set(fx, AXIS_IMPORT_SETTING_RETENTION, value);
		if (i == 0)
			(void)fix_tags(fx, &o);
		else if (i == 1)
			confirm(fx, o.import);
		else
			goes_on(fx, &o);
	}
	sql = g_strdup_printf("SELECT count(*) FROM import_recycle WHERE import_id IS NULL AND state = 'kept' AND remove_after"
		" >= now() + interval '%d days' - interval '10 minutes'", MAX(MAX(fix, page), 1));
	g_assert_cmpint(query_int(fx, sql), ==, 12);
	g_free(sql);
	sql = g_strdup_printf("SELECT count(*) FROM import_recycle WHERE import_id IS NOT NULL AND state = 'kept' AND remove_after"
		" >= now() + interval '%d days' - interval '10 minutes'", page);
	g_assert_cmpint(query_int(fx, sql), ==, 12);
}

/*
 * Every new file is ready under its temporary name when Axis stops, and nothing
 * is replaced yet.  A person then takes the 7th song's file away and gives the
 * new one its name, and a scan sees it.  Axis did not replace that song: its old
 * file is not in the recycle folder.  So the album is not as it was confirmed,
 * nothing of it is replaced, and the person's work stays.
 */
static void
test_replace_named_by_hand(Fixture *fx, gconstpointer data)
{
	g_auto(Offer) o = { 0 };
	g_autofree gchar *place = NULL;
	g_autofree gchar *aside = NULL;
	g_autofree gchar *temp = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *said = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	(void)data;
	if (!tools(fx))
		return;
	offer_make(fx, &o, NULL);
	tags_on(fx, TRUE);
	scan_music(fx);
	confirm(fx, o.import);
	g_assert_null(run_stopped(fx, o.import, "staged", 1, AXIS_IMPORT_HOOK_CRASH));
	name = q(fx, "SELECT temp_name FROM import_file WHERE step = 'temp' AND path LIKE '%%07 - %%' ORDER BY id DESC LIMIT 1");
	g_assert_nonnull(name);
	temp = g_build_filename(fx->music_dir, ALBUM_DIR, name, NULL);
	place = g_build_filename(fx->music_dir, ALBUM_DIR "/07 - Low Fen Light.flac", NULL);
	aside = g_strconcat(fx->t->dir, "/aside.flac", NULL);
	g_assert_cmpint(g_rename(place, aside), ==, 0);
	g_assert_cmpint(g_rename(temp, place), ==, 0);
	scan_music(fx);
	before = q(fx, FILE_ROWS);
	g_assert_cmpstr(before, !=, o.files);
	said = run(fx, o.import);
	assert_starts(said, "blocked half_placed: What replacing does is not what the page said when you confirmed.");
	act(fx, &o, AXIS_IMPORT_ACT_DISMISS);
	after = q(fx, FILE_ROWS);
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	assert_songs_there(fx, &o, ".flac");
}

/* The cases of test-music-replace: the replacing beside a scan, Rename albums,
 * Fix tags, a person's hand and a download that is gone. */
static void
add_replace_cases(void)
{
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-tags-scan-1-old-linked", Fixture, "same:tags:scan:1:old_linked",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-tags-scan-1-exchanged", Fixture, "same:tags:scan:1:exchanged",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-tags-scan-1-named", Fixture, "same:tags:scan:1:named",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-tags-scan-1-published", Fixture, "same:tags:scan:1:published",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-tags-scan-5-exchanged", Fixture, "same:tags:scan:5:exchanged",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-tags-scan-5-named", Fixture, "same:tags:scan:5:named",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-tags-scan-5-published", Fixture, "same:tags:scan:5:published",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-move-5-named", Fixture, "same:move:none:5:named",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-move-scan-1-old-linked", Fixture, "same:move:scan:1:old_linked",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-move-scan-1-named", Fixture, "same:move:scan:1:named",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-move-scan-1-published", Fixture, "same:move:scan:1:published",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-move-scan-5-named", Fixture, "same:move:scan:5:named",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-move-scan-5-published", Fixture, "same:move:scan:5:published",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-move-scan-5-linked", Fixture, "same:move:scan:5:linked",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-tags-scan-5-retire-moved", Fixture, "mp3:tags:scan:5:retire_moved",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-move-5-retired", Fixture, "mp3:move:none:5:retired",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-move-scan-1-named", Fixture, "mp3:move:scan:1:named",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-move-scan-5-published", Fixture, "mp3:move:scan:5:published",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-move-1-staged", Fixture, "mp3:move:none:1:staged",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-move-scan-1-staged", Fixture, "same:move:scan:1:staged",
		test_replace_crash_at);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-left-out-part-way", Fixture, NULL, test_replace_rename_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-left-out-blocked", Fixture, "blocked", test_replace_rename_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-waits", Fixture, NULL, test_replace_rename_waits);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-same", Fixture, NULL, test_replace_rename_undo_after);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-other-names", Fixture, "mp3", test_replace_rename_undo_after);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-part-way", Fixture, NULL, test_replace_rename_undo_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-waits", Fixture, "waits", test_replace_rename_undo_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-blocked", Fixture, "blocked", test_replace_rename_undo_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-dismissed", Fixture, "dismissed", test_replace_rename_undo_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-left-out-part-way", Fixture, NULL, test_replace_fix_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-waits", Fixture, NULL, test_replace_fix_waits);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-left-out-blocked", Fixture, "blocked", test_replace_fix_waits);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-undo-part-way", Fixture, NULL, test_replace_fix_undo_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-undo-waits", Fixture, "waits", test_replace_fix_undo_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-undo-blocked", Fixture, "blocked", test_replace_fix_undo_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-originals-same", Fixture, NULL, test_replace_fix_originals);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-originals-other-names", Fixture, "mp3", test_replace_fix_originals);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fix-originals-dismissed", Fixture, "dismissed", test_replace_fix_originals);
	AXIS_TEST_ADD_DB_CASE("/music/replace/cleanup-part-way", Fixture, NULL, test_replace_cleanup_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/other-disk", Fixture, NULL, test_replace_other_disk);
	AXIS_TEST_ADD_DB_CASE("/music/replace/other-disk-away", Fixture, "away", test_replace_other_disk);
	AXIS_TEST_ADD_DB_CASE("/music/replace/letters", Fixture, NULL, test_replace_letters);
	AXIS_TEST_ADD_DB_CASE("/music/replace/download-gone-same", Fixture, "same:tags", test_replace_download_gone);
	AXIS_TEST_ADD_DB_CASE("/music/replace/download-gone-other-names", Fixture, "mp3:tags", test_replace_download_gone);
	AXIS_TEST_ADD_DB_CASE("/music/replace/download-gone-moved", Fixture, "mp3:move", test_replace_download_gone);
	AXIS_TEST_ADD_DB_CASE("/music/replace/download-gone-part-way-same", Fixture, "same:tags",
		test_replace_download_gone_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/download-gone-part-way-other-names", Fixture, "mp3:tags",
		test_replace_download_gone_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/download-gone-part-way-moved", Fixture, "same:move",
		test_replace_download_gone_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/extra-file", Fixture, NULL, test_replace_extra_file);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-mixed", Fixture, NULL, test_replace_rename_undo_moved_out);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-moved-out", Fixture, "before", test_replace_rename_undo_moved_out);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-moved-out-after", Fixture, "after",
		test_replace_rename_undo_moved_out);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rename-undo-moved-out-after-scan", Fixture, "after-scan",
		test_replace_rename_undo_moved_out);
	AXIS_TEST_ADD_DB_CASE("/music/replace/press-during-rename", Fixture, "rename", test_replace_press_during);
	AXIS_TEST_ADD_DB_CASE("/music/replace/press-during-fix", Fixture, "fix", test_replace_press_during);
	AXIS_TEST_ADD_DB_CASE("/music/replace/partial-retry", Fixture, NULL, test_replace_partial_retry);
	AXIS_TEST_ADD_DB_CASE("/music/replace/link-unrecorded", Fixture, NULL, test_replace_link_unrecorded);
	AXIS_TEST_ADD_DB_CASE("/music/replace/link-unrecorded-stranger", Fixture, "stranger", test_replace_link_unrecorded);
	AXIS_TEST_ADD_DB_CASE("/music/replace/named-by-hand", Fixture, NULL, test_replace_named_by_hand);
	AXIS_TEST_ADD_DB_CASE("/music/replace/originals-promise", Fixture, "30:2:2", test_replace_originals_promise);
}

/* The cases of test-music-leftovers: what becomes of an album's download at its
 * client. */
static void
add_leftover_cases(void)
{
	AXIS_TEST_ADD_DB_CASE("/music/review293e/refiled", Fixture, "refiled", test_review_e);
	AXIS_TEST_ADD_DB_CASE("/music/review293e/refiled-unflushed", Fixture, "refiled-unflushed", test_review_e);
	AXIS_TEST_ADD_DB_CASE("/music/review293e/resumed", Fixture, "resumed", test_review_e);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/hardlink-tags-control", Fixture, "hardlink/tags/control", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/hardlink-tags-emptied", Fixture, "hardlink/tags/emptied", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/hardlink-tags-cut", Fixture, "hardlink/tags/cut", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/hardlink-tags-unflushed", Fixture, "hardlink/tags/unflushed", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/hardlink-tags-recovered", Fixture, "hardlink/tags/recovered", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/move-tags-unflushed", Fixture, "move/tags/unflushed", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/hardlink-plain-emptied", Fixture, "hardlink/plain/emptied", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/hardlink-plain-moved-away", Fixture, "hardlink/plain/moved-away", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/move-plain-moved-away", Fixture, "move/plain/moved-away", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/move-plain-scans-away", Fixture, "move/plain/scans-away", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/move-plain-double", Fixture, "move/plain/double", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293d/move-plain-double-edge", Fixture, "move/plain/double-edge", test_review_d);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-dots", Fixture, "move/dots", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-dsf", Fixture, "move/dsf", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-iso", Fixture, "move/iso", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-link", Fixture, "move/link", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-nested", Fixture, "move/nested", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-gone", Fixture, "move/gone", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-stale", Fixture, "move", test_review_stale);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-dots", Fixture, "hardlink/dots", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-dsf", Fixture, "hardlink/dsf", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-iso", Fixture, "hardlink/iso", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-link", Fixture, "hardlink/link", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-nested", Fixture, "hardlink/nested", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-gone", Fixture, "hardlink/gone", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-stale", Fixture, "hardlink", test_review_stale);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-linked-since", Fixture, "move", test_review_linked_since);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-linked-since", Fixture, "hardlink", test_review_linked_since);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-dots-small", Fixture, "move/dots-small", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-dots-small", Fixture, "hardlink/dots-small", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-edge", Fixture, "hardlink/edge", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-large", Fixture, "hardlink/large", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-large-songs", Fixture, "hardlink/large-songs", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/hardlink-forgotten", Fixture, "hardlink/forgotten", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/copy-iso", Fixture, "copy/iso", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/copy-unplugged", Fixture, "copy/unplugged", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-edge", Fixture, "move/edge", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-large", Fixture, "move/large", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/move-large-songs", Fixture, "move/large-songs", test_review_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/review293/one-file-folder-category", Fixture, "folder/category", test_review_one_file);
	AXIS_TEST_ADD_DB_CASE("/music/review293/one-file-loose-nothing", Fixture, "loose/nothing", test_review_one_file);
	AXIS_TEST_ADD_DB_CASE("/music/review293/one-file-loose-gone", Fixture, "loose/gone", test_review_one_file);
	AXIS_TEST_ADD_DB_CASE("/music/review293/one-file-loose-unflushed", Fixture, "loose/unflushed", test_review_one_file);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/hardlink-volumes", Fixture, "hardlink/volumes", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/move-volumes", Fixture, "move/volumes", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/hardlink-rewritten", Fixture, "hardlink/rewritten", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/move-rewritten", Fixture, "move/rewritten", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/hardlink-renamed", Fixture, "hardlink/renamed", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/hardlink-small-zip", Fixture, "hardlink/small-zip", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/hardlink-repair", Fixture, "hardlink/repair", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/hardlink-other", Fixture, "hardlink/other", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/hardlink-other-gone", Fixture, "hardlink/other-gone", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/hardlink-before", Fixture, "hardlink/before", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/hardlink-reported", Fixture, "hardlink/reported", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/hardlink-sorted", Fixture, "hardlink/sorted", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/hardlink-named", Fixture, "hardlink/named", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/hardlink-numbered", Fixture, "hardlink/numbered", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/move-small-zip", Fixture, "move/small-zip", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/move-repair", Fixture, "move/repair", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/move-other", Fixture, "move/other", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/move-other-gone", Fixture, "move/other-gone", test_review_b);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/move-before", Fixture, "move/before", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/move-reported", Fixture, "move/reported", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/move-sorted", Fixture, "move/sorted", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/move-named", Fixture, "move/named", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/folder/move-numbered", Fixture, "move/numbered", test_review_b_folder);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/shared", Fixture, NULL, test_review_b_shared);
	AXIS_TEST_ADD_DB_CASE("/music/review293b/seed-tags", Fixture, NULL, test_review_b_seed_tags);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-no-extension", Fixture, "move/no-extension", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-no-extension", Fixture, "hardlink/no-extension", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-mp4", Fixture, "move/mp4", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-mp4", Fixture, "hardlink/mp4", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-missing", Fixture, "move/missing", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-missing", Fixture, "hardlink/missing", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-stripped", Fixture, "move/stripped", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-open", Fixture, "move/open", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-open", Fixture, "hardlink/open", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-open-once", Fixture, "move/open-once", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-open-once", Fixture, "hardlink/open-once", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-pdf", Fixture, "move/pdf", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-pdf", Fixture, "hardlink/pdf", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-zip", Fixture, "move/zip", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-zip", Fixture, "hardlink/zip", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-unknown", Fixture, "move/unknown", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-unknown", Fixture, "hardlink/unknown", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-bare", Fixture, "move/bare", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-bare", Fixture, "hardlink/bare", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-open-once-goes", Fixture, "move/open-once-goes", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-open-once-goes", Fixture, "hardlink/open-once-goes", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-look-once-goes", Fixture, "move/look-once-goes", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-look-once-goes", Fixture, "hardlink/look-once-goes", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-library-once-goes", Fixture, "move/library-once-goes", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-library-once-goes", Fixture, "hardlink/library-once-goes",
		test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-read-once", Fixture, "move/read-once", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-read-once", Fixture, "hardlink/read-once", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-arrives", Fixture, "move/arrives", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-arrives", Fixture, "hardlink/arrives", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-arrives-below", Fixture, "move/arrives-below", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-arrives-below", Fixture, "hardlink/arrives-below", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-swapped", Fixture, "move/swapped", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-swapped", Fixture, "hardlink/swapped", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-replaced", Fixture, "move/replaced", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-replaced", Fixture, "hardlink/replaced", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-put-back", Fixture, "move/put-back", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-other-inode", Fixture, "move/other-inode", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/move-grown", Fixture, "move/grown", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/review293c/hardlink-grown", Fixture, "hardlink/grown", test_review_c);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/usenet-move", Fixture, "usenet/move", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/usenet-move-tags", Fixture, "usenet/move/tags", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/usenet-move-song", Fixture, "usenet/move/song", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/usenet-move-has", Fixture, "usenet/move/has", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/usenet-hardlink", Fixture, "usenet/hardlink", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/usenet-hardlink-tags", Fixture, "usenet/hardlink/tags", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/usenet-hardlink-song", Fixture, "usenet/hardlink/song", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/torrent-move", Fixture, "torrent/move", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/torrent-move-title", Fixture, "torrent/move/title", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/torrent-move-seed", Fixture, "torrent/move/seed", test_leftovers);
	AXIS_TEST_ADD_DB_CASE("/music/leftovers/torrent-move-deluge", Fixture, "torrent/move/deluge", test_leftovers);
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	if (ONLY_REPLACE) {
		add_replace_cases();
		return g_test_run();
	}
	if (ONLY_LEFTOVERS) {
		add_leftover_cases();
		return g_test_run();
	}
	AXIS_TEST_ADD_DB_CASE("/import/music-fix-waits", Fixture, NULL, test_fix_waits);
	AXIS_TEST_ADD_DB_CASE("/import/music-rename-waits", Fixture, NULL, test_rename_waits);
	AXIS_TEST_ADD_DB_CASE("/import/music-album-locked", Fixture, NULL, test_album_locked);
	AXIS_TEST_ADD_DB_CASE("/music/import/complete", Fixture, NULL, test_complete);
	AXIS_TEST_ADD_DB_CASE("/music/import/two-stranded", Fixture, NULL, test_two_stranded);
	AXIS_TEST_ADD_DB_CASE("/music/import/soulseek-folder", Fixture, NULL, test_soulseek_folder);
	AXIS_TEST_ADD_DB_CASE("/music/import/stale-recording-id", Fixture, NULL, test_stale_recording);
	AXIS_TEST_ADD_DB_CASE("/music/import/title-close-held", Fixture, NULL, test_title_close_held);
	AXIS_TEST_ADD_DB_CASE("/music/import/recognized-folder", Fixture, NULL, test_recognized_folder);
	AXIS_TEST_ADD_DB_CASE("/music/import/other-edition", Fixture, NULL, test_other_edition);
	AXIS_TEST_ADD_DB_CASE("/music/import/does-not-decode", Fixture, NULL, test_does_not_decode);
	AXIS_TEST_ADD_DB_CASE("/music/import/lossless-claim", Fixture, NULL, test_lossless_claim);
	AXIS_TEST_ADD_DB_CASE("/music/import/cue-image", Fixture, NULL, test_cue_image);
	AXIS_TEST_ADD_DB_CASE("/music/import/archive", Fixture, NULL, test_archive);
	AXIS_TEST_ADD_DB_CASE("/music/import/every-song-already", Fixture, NULL, test_every_song_already);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rows-kept", Fixture, NULL, test_replace_rows_kept);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rows-kept-other-names", Fixture, "mp3", test_replace_rows_kept);
	AXIS_TEST_ADD_DB_CASE("/music/replace/rows-kept-tags", Fixture, "tags", test_replace_rows_kept);
	AXIS_TEST_ADD_DB_CASE("/music/replace/not-offered", Fixture, NULL, test_replace_not_offered);
	AXIS_TEST_ADD_DB_CASE("/music/replace/not-sure", Fixture, NULL, test_replace_not_sure);
	AXIS_TEST_ADD_DB_CASE("/music/replace/never-automatic", Fixture, NULL, test_replace_never_automatic);
	AXIS_TEST_ADD_DB_CASE("/music/replace/changed", Fixture, NULL, test_replace_changed);
	AXIS_TEST_ADD_DB_CASE("/music/replace/changed-part-way", Fixture, NULL, test_replace_changed_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/dismissed-part-way", Fixture, NULL, test_replace_dismissed_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/replace/fails-before", Fixture, NULL, test_replace_fails_before);
	AXIS_TEST_ADD_DB_CASE("/music/replace/disk-away", Fixture, NULL, test_replace_disk_away);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-copied", Fixture, "same:copied",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-staged", Fixture, "same:staged",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-replacing", Fixture, "same:replacing",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-old-linked", Fixture, "same:old_linked",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-named", Fixture, "same:named",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-published", Fixture, "same:published",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-same-recorded", Fixture, "same:recorded",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-named", Fixture, "mp3:named",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-published", Fixture, "mp3:published",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-recorded", Fixture, "mp3:recorded",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-retire-moved", Fixture, "mp3:retire_moved",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/replace/crash-mp3-retired", Fixture, "mp3:retired",
		test_replace_crash);
	AXIS_TEST_ADD_DB_CASE("/music/import/chosen-release-only", Fixture, NULL, test_chosen_release_only);
	AXIS_TEST_ADD_DB_CASE("/music/import/chosen-while-filing", Fixture, NULL, test_chosen_while_filing);
	AXIS_TEST_ADD_DB_CASE("/music/import/chosen-same-while-filing", Fixture, "same", test_chosen_while_filing);
	AXIS_TEST_ADD_DB_CASE("/music/hold/part", Fixture, NULL, test_part_then_rest);
	AXIS_TEST_ADD_DB_CASE("/music/hold/other-work-goes-on", Fixture, NULL, test_other_work_goes_on);
	AXIS_TEST_ADD_DB_CASE("/music/setup/naming-changed", Fixture, NULL, test_naming_changed);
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
	AXIS_TEST_ADD_DB_CASE("/music/folder/crash-then-scan/tags", Fixture, "tags", test_crash_then_scan);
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
	AXIS_TEST_ADD_DB_CASE("/music/tags/mp3/move", Fixture, "mp3/move", test_tags_filed);
	AXIS_TEST_ADD_DB_CASE("/music/tags/mp3/hardlink", Fixture, "mp3/hardlink", test_tags_filed);
	AXIS_TEST_ADD_DB_CASE("/music/tags/mp3/copy", Fixture, "mp3/copy", test_tags_filed);
	AXIS_TEST_ADD_DB_CASE("/music/tags/flac/move", Fixture, "flac/move", test_tags_filed);
	AXIS_TEST_ADD_DB_CASE("/music/tags/flac/hardlink", Fixture, "flac/hardlink", test_tags_filed);
	AXIS_TEST_ADD_DB_CASE("/music/tags/flac/copy", Fixture, "flac/copy", test_tags_filed);
	AXIS_TEST_ADD_DB_CASE("/music/tags/audio-changed", Fixture, NULL, test_tags_audio_changed);
	AXIS_TEST_ADD_DB_CASE("/music/tags/read-back-differs", Fixture, NULL, test_tags_read_back_differs);
	AXIS_TEST_ADD_DB_CASE("/music/tags/credits", Fixture, NULL, test_tags_credits);
	AXIS_TEST_ADD_DB_CASE("/music/tag/fields-from-database/flac", Fixture, "flac",
		test_tags_fields_from_database);
	AXIS_TEST_ADD_DB_CASE("/music/tag/fields-from-database/mp3", Fixture, "mp3",
		test_tags_fields_from_database);
	AXIS_TEST_ADD_DB_CASE("/music/tag/fields-from-database/various", Fixture, "various",
		test_tags_fields_from_database);
	AXIS_TEST_ADD_DB_CASE("/music/tag/first-year/flac", Fixture, "flac", test_tags_first_year);
	AXIS_TEST_ADD_DB_CASE("/music/tag/first-year/mp3", Fixture, "mp3", test_tags_first_year);
	AXIS_TEST_ADD_DB_CASE("/music/tags/unverified-kept", Fixture, NULL, test_tags_unverified_kept);
	AXIS_TEST_ADD_DB_CASE("/music/tags/part-way/tagged", Fixture, "tagged", test_tags_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/tags/part-way/tagging", Fixture, "tagging", test_tags_part_way);
	AXIS_TEST_ADD_DB_CASE("/music/tags/part-way/verified-download-gone", Fixture, NULL,
		test_tags_verified_download_gone);
	AXIS_TEST_ADD_DB_CASE("/music/tags/part-way/deleted-after", Fixture, NULL, test_tags_deleted_after_recovery);
	AXIS_TEST_ADD_DB_CASE("/music/tags/part-way/empty-kept", Fixture, NULL, test_tags_empty_kept);
	AXIS_TEST_ADD_DB_CASE("/music/tags/untagged/refiled", Fixture, NULL, test_tags_refiled_untagged);
	AXIS_TEST_ADD_DB_CASE("/music/tags/untagged/hardlink", Fixture, NULL, test_tags_untagged_hardlink);
	AXIS_TEST_ADD_DB_CASE("/music/tags/untagged/copy", Fixture, NULL, test_tags_untagged_copy);
	AXIS_TEST_ADD_DB_CASE("/music/tags/no-room", Fixture, NULL, test_tags_no_room);
	AXIS_TEST_ADD_DB_CASE("/music/tags/stopped/write", Fixture, "write", test_tags_stopped);
	AXIS_TEST_ADD_DB_CASE("/music/tags/stopped/proof", Fixture, "proof", test_tags_stopped);
	AXIS_TEST_ADD_DB_CASE("/music/tags/stopped/proven", Fixture, "proven", test_tags_stopped);
	AXIS_TEST_ADD_DB_CASE("/music/tags/stopped/read-back", Fixture, "tagged", test_tags_stopped);
	AXIS_TEST_ADD_DB_CASE("/music/tags/other-format", Fixture, NULL, test_tags_other_format);
	AXIS_TEST_ADD_DB_CASE("/music/tags/library-files-untouched", Fixture, NULL, test_tags_library_untouched);
	AXIS_TEST_ADD_DB_CASE("/music/tags/setting-off", Fixture, NULL, test_tags_setting_off);
	AXIS_TEST_ADD_DB_CASE("/music/tags/recognized/mp3", Fixture, "mp3", test_tags_then_recognized);
	AXIS_TEST_ADD_DB_CASE("/music/tags/recognized/flac", Fixture, "flac", test_tags_then_recognized);
	return g_test_run();
}
