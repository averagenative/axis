/*
 * test-import-disc.c - a download that is a DVD disc folder, imported as one
 * film (dvd-disc-folders): its title chosen by the runtime or by a person,
 * assembled on this server or on a worker, checked, and imported as DVD;
 * and what is refused (an encrypted disc, a multi-angle title, a Blu-ray
 * folder, a disc image, a disc's VOB chosen as the film, a check that
 * fails); and what the review of the change asked for (a worker's word not
 * taken, the decode where convert.checks_where says, workers that would
 * never take a title, a dismissal that stops it, a job claimed again, names
 * of their own and never over a file, a checked file kept when it cannot be
 * moved, a film's choice made again, too many disc folders, a folder with
 * only VIDEO_TS.BUP, a title the job's reader would refuse); and a download
 * that is the disc folder itself, imported from the work area
 * (disc-download-is-the-disc: linked and moved, a run taken up again, an
 * import the earlier release blocked, read-only storage and a library
 * folder that cannot be written); and the download's folder after the
 * import: deleted with its disc folder when the import took the titles
 * chosen from it, left, saying why, for a disc it took no title from (a
 * title not placed, a second disc folder, a Blu-ray folder, a disc image)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every disc is made up (tests/axis-test-dvd.c).  The decisions run on
 * discs whose VOB files are zeros of the right size (their information
 * files are what is decided on); the assemblies on discs whose VOBs ffmpeg
 * made at test time, and skip without ffmpeg.  The download and the films'
 * root are on one volume, with hardlinks (import.take_files "hardlink"), so
 * the download is left exactly as it was and can be compared.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-dvd.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-meta-fixture.h"
#include "axis-test-sandbox.h"
#include "axis-test-storage.h"
#include "axis-test-worker.h"
#include "compat/axis-compat.h"
#include "core/axis-data-dir.h"
#include "disc/axis-disc-assemble.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "import/axis-import-disc.h"
#include "import/axis-import-private.h"
#include "indexer/axis-indexer.h"
#include "library/axis-analysis.h"
#include "library/axis-library-kind.h"
#include "meta/axis-meta.h"
#include "modules/movies/axis-movies.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality-store.h"
#include "storage/axis-file-check.h"
#include "storage/axis-volume-write.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-conversion-run.h"
#include "transcode/axis-estimator.h"
#include "transcode/axis-profile-store.h"
#include "web/axis-secret.h"

#define PASSWORD AXIS_TEST_DOWNLOAD_PASSWORD
#define RELEASE  "Hearth.1995.PAL.DVDR-GRP"

typedef struct
{
	AxisTestLibrary      *t;
	gchar                *disk;
	gint64                volume_id;
	gint64                root_id;
	gchar                *films;
	gchar                *downloads;
	AxisDataDir          *data;
	AxisSettings         *settings;
	AxisTestMetaFixture  *fa;
	AxisMeta             *meta;
	AxisIndexers         *indexers;
	AxisTestDownloadFake *fake;
	AxisDownloads        *dl;
	gint64                client_id;
	AxisQualityStore     *quality;
	AxisMovies           *movies;
	AxisProbe            *probe;
	AxisImport           *import;
	gchar                *ffprobe[2];
	/* What q() answered, kept until the test ends (so that its answers can be
	 * compared where they are asked for). */
	GPtrArray            *answers;
} Fixture;

static void
set_route(
	Fixture     *fx,
	const gchar *path,
	const gchar *json
){
	g_autoptr(GBytes) body = g_bytes_new(json, strlen(json));

	axis_test_plex_route_full(fx->fa->api, path, 200, "application/json", body, NULL);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *base = NULL;
	AxisMetaTuning meta_tuning;
	AxisDownloadTuning download_tuning;
	AxisDownloadClientSpec client;
	AxisProbeTuning probe_tuning;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	fx->answers = g_ptr_array_new_with_free_func(g_free);
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "films", AXIS_MEDIA_MOVIES);
	(void)axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "downloads", AXIS_MEDIA_DOWNLOADS);
	fx->films = g_build_filename(fx->disk, "films", NULL);
	fx->downloads = g_build_filename(fx->disk, "downloads", NULL);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;

	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->fa = axis_test_meta_fixture_new("fixture", 50.0, 10);
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->fa->info, &error));
	memset(&meta_tuning, 0, sizeof(meta_tuning));
	meta_tuning.request_timeout_ms = 3000;
	meta_tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &meta_tuning);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	fx->dl = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->dl, axis_test_download_kind(AXIS_DOWNLOAD_TORRENT), &error));
	g_assert_true(axis_downloads_add_kind(fx->dl, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	memset(&download_tuning, 0, sizeof(download_tuning));
	download_tuning.request_timeout_ms = 1500;
	axis_downloads_set_tuning(fx->dl, &download_tuning);
	fx->quality = axis_quality_store_new(fx->t->pool, fx->settings);
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_META_MODULE_ID, axis_meta_get_setting_table(fx->meta),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_INDEXER_MODULE_ID, axis_indexers_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_DOWNLOAD_MODULE_ID, axis_downloads_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_QUALITY_MODULE_ID, axis_quality_store_settings(), &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_MOVIES_MODULE_ID, axis_movies_get_module()->settings,
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_COMPAT_MODULE_ID, axis_compat_get_setting_table(), &error));
	/* (Where the checks of an assembled title are made: on this server by
	 * default.) */
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_CONVERSION_MODULE_ID, axis_conversions_get_setting_table(),
		&error));
	/* (A conversion run of the films, made by a test: left_out().) */
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_ESTIMATE_MODULE_ID, axis_estimator_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_ANALYSIS_MODULE_ID, axis_analysis_get_setting_table(),
		&error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_settings_set(fx->settings, "metadata.fixture_key", AXIS_TEST_META_KEY, &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK, &error));
	g_assert_no_error(error);

	fx->movies = axis_movies_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->dl, fx->t->storage,
		fx->quality);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	/* The real ffprobe: an assembled file is a real Matroska file. */
	fx->ffprobe[0] = g_find_program_in_path("ffprobe");
	if (fx->ffprobe[0] != NULL) {
		memset(&probe_tuning, 0, sizeof(probe_tuning));
		probe_tuning.tool_command = (const gchar *const *)fx->ffprobe;
		axis_probe_set_tuning(fx->probe, &probe_tuning);
	}
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->dl, fx->probe);
	axis_movies_set_import(fx->movies, fx->import);

	axis_test_meta_fixture_standard(fx->fa);
	/* Made-up films: one whose runtime is not known, one of 120 minutes. */
	set_route(fx, "/title/film/107", "{\"id\":\"107\",\"kind\":\"film\",\"title\":\"Hearth\",\"year\":1995,"
		"\"status\":\"released\",\"release_date\":\"1995-12-15\",\"ids\":{\"imdb\":\"tt0600001\",\"tmdb\":\"6001\"}}");
	set_route(fx, "/title/film/109", "{\"id\":\"109\",\"kind\":\"film\",\"title\":\"Colliery\",\"year\":2004,"
		"\"runtime\":120,\"status\":\"released\",\"release_date\":\"2004-08-06\",\"ids\":{\"tmdb\":\"6004\"}}");

	fx->fake = axis_test_download_fake_new(PASSWORD);
	base = axis_test_download_fake_base(fx->fake);
	memset(&client, 0, sizeof(client));
	client.name = "SABnzbd";
	client.kind = "fixturenzb";
	client.address = base;
	client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client.enabled = TRUE;
	client.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->dl, 0, &client, &fx->client_id, &error));
	g_assert_no_error(error);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	(void)data;
	g_clear_pointer(&fx->answers, g_ptr_array_unref);
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_movies_unref(fx->movies);
	axis_import_unref(fx->import);
	axis_probe_unref(fx->probe);
	axis_downloads_stop(fx->dl);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_downloads_unref(fx->dl);
	axis_indexers_unref(fx->indexers);
	axis_meta_unref(fx->meta);
	axis_quality_store_unref(fx->quality);
	axis_test_meta_fixture_free(fx->fa);
	axis_test_download_fake_free(fx->fake);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->ffprobe[0]);
	g_free(fx->disk);
	g_free(fx->films);
	g_free(fx->downloads);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static const gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

/* The answer to a query, kept with the fixture until the test ends. */
static const gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	gchar *answer;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	answer = axis_test_db_query(fx->t->db, sql);
	if (answer != NULL)
		g_ptr_array_add(fx->answers, answer);
	return answer;
}

static gint64
add_film(
	Fixture     *fx,
	const gchar *provider_id
){
	AxisMetaTitleAnswer answer;
	g_autoptr(GError) error = NULL;
	AxisMovieSpec spec;
	gint64 id = 0;

	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_lookup(fx->meta, "fixture", AXIS_META_KIND_FILM, provider_id, 5000, &answer, &error));
	g_assert_nonnull(answer.title);
	memset(&spec, 0, sizeof(spec));
	spec.title_id = answer.title->id;
	spec.root_id = fx->root_id;
	spec.monitored = TRUE;
	spec.availability = AXIS_MOVIE_RELEASED;
	spec.user = "root";
	/* Any quality: a DVD is one of its qualities (the default profile here
	 * takes HD only). */
	{
		const gchar *profile = q(fx, "SELECT id FROM quality_profile WHERE slug = 'anything'");

		g_assert_nonnull(profile);
		spec.profile_id = g_ascii_strtoll(profile, NULL, 10);
	}
	axis_meta_title_answer_clear(&answer);
	g_assert_true(axis_movies_add(fx->movies, &spec, &id, &error));
	g_assert_no_error(error);
	return id;
}

/* A completed download of @release by @protocol at downloads/@release, for
 * @movie, and its import requested: the import's id. */
static gint64
open_import_as(
	Fixture     *fx,
	gint64       movie,
	const gchar *release,
	const gchar *protocol
){
	const gchar *title = q(fx, "SELECT title_id FROM movie WHERE id = %" G_GINT64_FORMAT, movie);
	g_autofree gchar *rel = g_strconcat("downloads/", release, NULL);
	const gchar *download = NULL;
	const gchar *grab = NULL;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;
	gint64 id = 0;
	gint64 import_id = 0;
	gboolean created = FALSE;

	download = q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name,"
		" title_id, title_label, module, state, size_bytes, done_bytes, client_path, volume_id, rel_path, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'ref-%s', '%s', 'file', '%s', %s, '%s',"
		" 'movies', 'completed', 1000, 1000, '/data/%s', %" G_GINT64_FORMAT ", '%s', now(), now()) RETURNING id",
		fx->client_id, release, protocol, release, title, release, rel, fx->volume_id, rel);
	id = g_ascii_strtoll(download, NULL, 10);
	grab = q(fx, "INSERT INTO movie_grab (movie_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", '%s', '%s', lower('1:0:%s'), %" G_GINT64_FORMAT ", now(),"
		" now()) RETURNING id", movie, release, protocol, release, id);
	g_assert_nonnull(grab);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_true(axis_import_request(fx->import, conn, AXIS_MOVIES_MODULE_ID, id, &import_id, &created, &error));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_no_error(error);
	return import_id;
}

/* A completed torrent of @release (open_import_as()). */
static gint64
open_import(
	Fixture     *fx,
	gint64       movie,
	const gchar *release
){
	return open_import_as(fx, movie, release, "torrent");
}

/* This server does no heavy work: a title no worker takes is blocked. */
static void
only_on_workers(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker_only", &error));
	g_assert_no_error(error);
}

static const gchar *
run(
	Fixture *fx,
	gint64   import_id
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;

	memset(&report, 0, sizeof(report));
	if (!axis_import_run(fx->import, import_id, NULL, &report, &error))
		g_error("the import run failed: %s", error != NULL ? error->message : "?");
	if (g_strcmp0(report.state, "imported") != 0)
		g_test_message("import %" G_GINT64_FORMAT ": %s", import_id, q(fx, "SELECT state || ' ' ||"
			" coalesce(reason, '') || ': ' || coalesce(reason_text, '') || ' ' || blockers::text FROM import"
			" WHERE id = %" G_GINT64_FORMAT, import_id));
	return report.state;
}

static void
assert_state(
	Fixture     *fx,
	gint64       import_id,
	const gchar *expected
){
	const gchar *state = q(fx, "SELECT state || coalesce('/' || reason, '') FROM import WHERE id = %"
		G_GINT64_FORMAT, import_id);

	if (g_strcmp0(state, expected) != 0) {
		const gchar *text = q(fx, "SELECT coalesce(reason_text, '') || ' ' || blockers::text FROM import"
			" WHERE id = %" G_GINT64_FORMAT, import_id);

		g_error("import %" G_GINT64_FORMAT ": expected %s, got %s (%s)", import_id, expected, state, text);
	}
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	if (haystack == NULL || strstr(haystack, needle) == NULL)
		g_error("expected to find '%s' in: %s", needle, haystack != NULL ? haystack : "(null)");
}

static const gchar *
reason_text(
	Fixture *fx,
	gint64   import_id
){
	return q(fx, "SELECT reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
}

/* A disc whose VOBs are zeros: what its information files say is all the
 * import decides on.  Written at downloads/@where (the disc's files in that
 * folder). */
static gchar *
fake_disc_at(
	Fixture               *fx,
	const gchar           *where,
	const AxisTestDvdSpec *spec
){
	g_autofree gchar *folder = g_build_filename(fx->downloads, where, NULL);
	guint n = axis_test_dvd_vobus(spec->seconds);
	guint32 vobus[64];
	g_autoptr(GBytes) vmg = NULL;
	g_autoptr(GBytes) vts = NULL;
	guint parts = MAX(spec->parts, 1u);
	guint i;

	for (i = 0; i < n; i++)
		vobus[i] = i * 10;
	vmg = axis_test_dvd_vmg_bytes(spec);
	vts = axis_test_dvd_vts_bytes(spec, vobus, n, n * 10);
	axis_test_storage_mkdir(folder);
#define PUT(name, bytes) do { \
		g_autofree gchar *p = g_build_filename(folder, name, NULL); \
		g_assert_true(g_file_set_contents(p, g_bytes_get_data(bytes, NULL), (gssize)g_bytes_get_size(bytes), NULL)); \
	} while (0)
	PUT("VIDEO_TS.IFO", vmg);
	PUT("VIDEO_TS.BUP", vmg);
	PUT("VTS_01_0.IFO", vts);
	PUT("VTS_01_0.BUP", vts);
#undef PUT
	for (i = 0; i < parts; i++) {
		g_autofree gchar *name = g_strdup_printf("VTS_01_%u.VOB", i + 1);
		g_autofree gchar *p = g_build_filename(folder, name, NULL);
		gsize sectors = (gsize)(n * 10) * (i + 1) / parts - (gsize)(n * 10) * i / parts;
		g_autofree gchar *zeros = g_malloc0(sectors * 2048);

		g_assert_true(g_file_set_contents(p, zeros, (gssize)(sectors * 2048), NULL));
	}
	return g_steal_pointer(&folder);
}

/* The same at downloads/@release/VIDEO_TS. */
static gchar *
fake_disc(
	Fixture               *fx,
	const gchar           *release,
	const AxisTestDvdSpec *spec
){
	g_autofree gchar *where = g_build_filename(release, "VIDEO_TS", NULL);

	return fake_disc_at(fx, where, spec);
}

static gint
compare_names(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

/* A listing of a folder's files: names, sizes, inodes and contents. */
static gchar *
tree(const gchar *path)
{
	GString *out = g_string_new(NULL);
	GDir *dir = g_dir_open(path, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	const gchar *name;
	guint i;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(names, g_strdup(name));
	if (dir != NULL)
		g_dir_close(dir);
	g_ptr_array_sort(names, compare_names);
	for (i = 0; i < names->len; i++) {
		g_autofree gchar *child = g_build_filename(path, g_ptr_array_index(names, i), NULL);
		g_autofree gchar *contents = NULL;
		g_autofree gchar *sum = NULL;
		gsize length = 0;
		GStatBuf st;

		g_assert_cmpint(g_lstat(child, &st), ==, 0);
		g_assert_true(g_file_get_contents(child, &contents, &length, NULL));
		sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)contents, length);
		g_string_append_printf(out, "%s %" G_GINT64_FORMAT " %" G_GUINT64_FORMAT " %o %" G_GINT64_FORMAT " %s\n",
			(const gchar *)g_ptr_array_index(names, i), (gint64)st.st_size, (guint64)st.st_ino,
			(guint)(st.st_mode & 07777), (gint64)st.st_mtime, sum);
	}
	return g_string_free(out, FALSE);
}

static gint64
disc_row(
	Fixture *fx,
	gint64   import_id
){
	const gchar *id = q(fx, "SELECT id FROM import_disc_title WHERE import_id = %" G_GINT64_FORMAT
		" ORDER BY id LIMIT 1", import_id);

	return id != NULL ? g_ascii_strtoll(id, NULL, 10) : 0;
}

/* How many names in the volume's work area begin with "disc-". */
static guint
work_outputs(Fixture *fx)
{
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	GDir *dir = g_dir_open(work, 0, NULL);
	const gchar *name;
	guint n = 0;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL)
		n += g_str_has_prefix(name, "disc-") ? 1 : 0;
	if (dir != NULL)
		g_dir_close(dir);
	return n;
}

/* ── Deciding ───────────────────────────────────────────────────── */

/* One title, a film whose runtime is not known: the title is the film.  No
 * worker can read the download's disk, and nobody asked for it here: the
 * import says what to mount, and offers this server.  The VOBs are the
 * disc's (folded, not probed as films), and the page has the disc. */
static void
test_one_title_no_worker(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	const gchar *text = NULL;
	const gchar *vob = NULL;
	const gchar *discs = NULL;
	gint64 movie;
	gint64 id;

	(void)data;
	only_on_workers(fx);
	axis_test_dvd_spec_one(&spec);
	folder = fake_disc(fx, RELEASE, &spec);
	movie = add_film(fx, "107");
	id = open_import(fx, movie, RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	text = reason_text(fx, id);
	assert_contains(text, "no worker that can read the disk this download is on (Disk one) is connected");
	g_assert_cmpstr(q(fx, "SELECT title || ' ' || state || ' ' || (chosen_by IS NULL) FROM import_disc_title"
		" WHERE import_id = %" G_GINT64_FORMAT, id), ==, "1 wanted true");
	vob = q(fx, "SELECT kind || ' ' || (duration_ms IS NULL) || ' ' || (reasons->0->>'c') FROM import_file"
		" WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE '%%VTS_01_1.VOB'", id);
	g_assert_cmpstr(vob, ==, "video true disc");
	discs = q(fx, "SELECT discs->0->>'kind' || ' ' || (discs->0->'titles'->0->>'number') || ' ' ||"
		" (discs->0->'titles'->0->>'duration_ms') FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(discs, ==, "dvd 1 6000");
}

/* Two titles of about the same length: either could be the film: a person
 * chooses a title (never a VOB), and the choice is the one assembled. */
static void
test_several_then_chosen(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	const gchar *text = NULL;
	g_autoptr(GError) error = NULL;
	guint titles[1] = { 2 };
	guint two[2] = { 1, 2 };
	gint64 movie;
	gint64 id;
	guint n;

	(void)data;
	only_on_workers(fx);
	axis_test_dvd_spec_one(&spec);
	n = axis_test_dvd_vobus(spec.seconds);
	spec.n_titles = 2;
	spec.titles[1].n_cells = 1;
	spec.titles[1].cells[0].first_vobu = 0;
	spec.titles[1].cells[0].last_vobu = n - 2;
	folder = fake_disc(fx, RELEASE, &spec);
	movie = add_film(fx, "107");
	id = open_import(fx, movie, RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_choose");
	text = reason_text(fx, id);
	assert_contains(text, "2 of the DVD's titles could each be the movie");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM import_disc_title WHERE import_id = %" G_GINT64_FORMAT, id), ==, "0");

	/* A movie is one title; a folder that is not the import's is refused. */
	g_assert_false(axis_import_disc_choose(fx->import, id, "Hearth.1995.PAL.DVDR-GRP/VIDEO_TS", two, 2, "root", &error));
	g_assert_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_false(axis_import_disc_choose(fx->import, id, "elsewhere", titles, 1, "root", &error));
	g_assert_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_true(axis_import_disc_choose(fx->import, id, "VIDEO_TS", titles, 1, "root", &error));
	g_assert_no_error(error);
	assert_state(fx, id, "waiting");
	g_assert_cmpstr(q(fx, "SELECT action || ': ' || text FROM import_action WHERE import_id = %" G_GINT64_FORMAT, id), ==,
		"disc_title: Chose DVD title 2 of VIDEO_TS to assemble into one file.");
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	g_assert_cmpstr(q(fx, "SELECT title || ' ' || chosen_by FROM import_disc_title WHERE import_id = %" G_GINT64_FORMAT,
		id), ==, "2 root");
}

/* A film of 120 minutes and a disc whose only title runs six seconds: none
 * fits, and a person chooses. */
static void
test_none_fits(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	const gchar *text = NULL;
	gint64 id;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	folder = fake_disc(fx, "Colliery.2004.PAL.DVDR-GRP", &spec);
	id = open_import(fx, add_film(fx, "109"), "Colliery.2004.PAL.DVDR-GRP");
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_choose");
	text = reason_text(fx, id);
	assert_contains(text, "None of the DVD's 1 title runs as long as the movie (2 h 00 min)");
}

/* Several titles, one of the film's length: that one, by the runtime rule;
 * the extras are not. */
static void
test_one_of_several_fits(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	gint64 id;

	(void)data;
	only_on_workers(fx);
	axis_test_dvd_spec_one(&spec);
	spec.n_titles = 3;
	spec.titles[0].claimed_ms = 3 * 60 * 1000;
	spec.titles[1] = spec.titles[0];
	spec.titles[1].claimed_ms = 118 * 60 * 1000;
	spec.titles[2] = spec.titles[0];
	spec.titles[2].claimed_ms = 25 * 60 * 1000;
	folder = fake_disc(fx, "Colliery.2004.PAL.DVDR-GRP", &spec);
	id = open_import(fx, add_film(fx, "109"), "Colliery.2004.PAL.DVDR-GRP");
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	g_assert_cmpstr(q(fx, "SELECT string_agg(title::text, ',') FROM import_disc_title WHERE import_id = %"
		G_GINT64_FORMAT, id), ==, "2");
}

/* The title that fits has several angles: refused, saying why. */
static void
test_multi_angle_refused(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	const gchar *text = NULL;
	gint64 id;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	spec.titles[0].angles = 2;
	folder = fake_disc(fx, RELEASE, &spec);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_title_refused");
	text = reason_text(fx, id);
	assert_contains(text, "several angles");
}

/* A disc's VOB chosen as the film: refused; its titles are the choice. */
static void
test_vob_chosen_refused(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	const gchar *position = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	spec.n_titles = 2;
	spec.titles[1] = spec.titles[0];
	folder = fake_disc(fx, RELEASE, &spec);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	position = q(fx, "SELECT position FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%VTS_01_1.VOB'", id);
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_CHOOSE, (gint)g_ascii_strtoll(position, NULL, 10), 0,
		"root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/chosen_disc");
}

/* A Blu-ray folder and a disc image: recognised, and an honest message;
 * nothing else. */
static void
test_bluray_and_image(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *index = g_build_filename(fx->downloads, "Hearth.1995.BDMV-GRP", "BDMV", "index.bdmv", NULL);
	g_autofree gchar *stream = g_build_filename(fx->downloads, "Hearth.1995.BDMV-GRP", "BDMV", "STREAM", "00001.m2ts",
		NULL);
	g_autofree gchar *iso = g_build_filename(fx->downloads, "Hearth.1995.PAL.DVD9-GRP", "Hearth.1995.PAL.DVD9-GRP.iso",
		NULL);
	const gchar *text = NULL;
	gint64 movie;
	gint64 id;

	(void)data;
	movie = add_film(fx, "107");
	{
		g_autofree gchar *dir = g_path_get_dirname(stream);

		axis_test_storage_mkdir(dir);
	}
	axis_test_storage_write(index, "INDX0200");
	axis_test_storage_write(stream, "not a stream");
	id = open_import(fx, movie, "Hearth.1995.BDMV-GRP");
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_unsupported");
	text = reason_text(fx, id);
	assert_contains(text, "A Blu-ray disc folder (BDMV)");
	g_assert_cmpstr(q(fx, "SELECT reasons->0->>'c' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%00001.m2ts'", id), ==, "disc");
	{
		g_autofree gchar *dir = g_path_get_dirname(iso);

		axis_test_storage_mkdir(dir);
	}
	axis_test_storage_write(iso, "an image");
	/* (The first import is dismissed, so that this film's next opens.) */
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_DISMISS, -1, 0, "root", NULL, NULL));
	id = open_import(fx, movie, "Hearth.1995.PAL.DVD9-GRP");
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_unsupported");
	text = reason_text(fx, id);
	assert_contains(text, "A disc image (.iso or .img): Axis does not open disc images.");
}

/* ── A series' disc (the decision alone) ────────────────────────── */

static gboolean
match_nothing(
	gpointer                data,
	const AxisImportTarget *target,
	const AxisRelease      *parsed,
	const gchar            *file_name,
	AxisImportUnit        **unit,
	gchar                 **why
){
	(void)data;
	(void)target;
	(void)parsed;
	(void)file_name;
	*unit = NULL;
	*why = g_strdup("no episode is named");
	return FALSE;
}

static void
test_series_decision(void)
{
	AxisTestDvdSpec spec;
	guint32 vobus[64];
	guint n;
	g_autoptr(GBytes) vmg_bytes = NULL;
	g_autoptr(GBytes) vts_bytes = NULL;
	g_autoptr(GPtrArray) discs = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_disc_free);
	g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func((GDestroyNotify)axis_import_found_free);
	g_autofree gchar *problem = NULL;
	AxisDiscVts *list[1];
	AxisDiscVmg vmg;
	AxisImportOwnerInfo owner;
	AxisImportTarget target;
	AxisImportSettings settings;
	AxisImportExpect expect;
	AxisImportUnitsVerdict verdict;
	AxisImportDisc *disc;
	const gchar *names[] = { "VIDEO_TS.IFO", "VTS_01_0.IFO", "VTS_01_1.VOB", "VTS_01_2.VOB", NULL };
	guint i;

	axis_test_dvd_spec_one(&spec);
	spec.n_titles = 3;
	spec.titles[1] = spec.titles[0];
	spec.titles[2] = spec.titles[0];
	n = axis_test_dvd_vobus(spec.seconds);
	for (i = 0; i < n; i++)
		vobus[i] = i * 10;
	vmg_bytes = axis_test_dvd_vmg_bytes(&spec);
	vts_bytes = axis_test_dvd_vts_bytes(&spec, vobus, n, n * 10);
	g_assert_true(axis_disc_vmg_parse(g_bytes_get_data(vmg_bytes, NULL), g_bytes_get_size(vmg_bytes), &vmg, &problem));
	list[0] = axis_disc_vts_parse(g_bytes_get_data(vts_bytes, NULL), g_bytes_get_size(vts_bytes), &problem);
	g_assert_nonnull(list[0]);
	disc = g_new0(AxisImportDisc, 1);
	disc->kind = AXIS_DISC_KIND_DVD;
	disc->dir = g_strdup("VIDEO_TS");
	disc->stored = g_strdup("VIDEO_TS");
	disc->disc = axis_disc_build(&vmg, list, 1, NULL);
	axis_disc_vts_free(list[0]);
	g_ptr_array_add(discs, disc);
	for (i = 0; names[i] != NULL; i++) {
		AxisImportFound *f = g_new0(AxisImportFound, 1);

		f->position = (gint)i;
		f->type = AXIS_IMPORT_FOUND_FILE;
		f->kind = axis_import_file_kind(names[i], strlen(names[i]));
		f->dir = g_strdup("VIDEO_TS");
		f->name = g_strdup(names[i]);
		f->path = g_strconcat("VIDEO_TS/", names[i], NULL);
		f->size = 2048;
		f->disc = 1;
		g_ptr_array_add(found, f);
	}
	memset(&owner, 0, sizeof(owner));
	owner.module = "tv";
	owner.noun = "series";
	owner.match = match_nothing;
	memset(&target, 0, sizeof(target));
	target.title = "Hearth";
	memset(&settings, 0, sizeof(settings));
	settings.runtime_tolerance = 25;
	memset(&expect, 0, sizeof(expect));
	expect.target = &target;
	expect.owner = &owner;
	expect.settings = &settings;
	expect.chosen = -1;
	expect.discs = discs;
	axis_import_decide_units(&expect, found, 1, &verdict);
	g_assert_true(verdict.blocked);
	g_assert_cmpstr(verdict.code, ==, "disc_series");
	assert_contains(verdict.summary, "does not guess which title is which episode");
	for (i = 0; i < found->len; i++)
		g_assert_false(((AxisImportFound *)g_ptr_array_index(found, i))->accepted);
	axis_import_units_verdict_clear(&verdict);
}

/* ── Assembling ─────────────────────────────────────────────────── */

/* A disc made with ffmpeg at downloads/@release/VIDEO_TS, or %NULL (the test
 * skips) without ffmpeg. */
static gchar *
real_disc(
	Fixture               *fx,
	const gchar           *release,
	const AxisTestDvdSpec *spec
){
	g_autofree gchar *dir = g_build_filename(fx->downloads, release, NULL);

	if (fx->ffprobe[0] == NULL || !axis_test_dvd_available()) {
		g_test_skip("ffmpeg cannot make a DVD's VOBs here");
		return NULL;
	}
	axis_test_storage_mkdir(dir);
	return axis_test_dvd_write(dir, spec);
}

/* The daemon-allowed way, whole: no worker; this server assembles the title
 * by itself, with no click (and says so on the import's page); the title is assembled, measured, judged by its six checks and moved
 * beside the disc folder; the import takes that file as DVD.  The disc
 * folder is exactly as it was; the work area holds nothing of it. */
static void
test_assemble_here(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *assembled = NULL;
	const gchar *checks = NULL;
	g_autoptr(GError) error = NULL;
	GStatBuf st;
	gint64 id;
	gint64 row;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	folder = real_disc(fx, RELEASE, &spec);
	if (folder == NULL)
		return;
	before = tree(folder);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_assembling");
	assert_contains(reason_text(fx, id), "being assembled into one file on this server");
	row = disc_row(fx, id);
	{
		g_autofree gchar *want = g_strdup_printf("queued server disc-%" G_GINT64_FORMAT "-1.tmp", row);
		const gchar *have = q(fx, "SELECT state || ' ' || where_run || ' ' || output FROM import_disc_title"
			" WHERE id = %" G_GINT64_FORMAT, row);
		const gchar *jobs = q(fx, "SELECT count(*) FROM job WHERE kind = 'import.disc' AND state = 'queued'");

		g_assert_cmpstr(have, ==, want);
		g_assert_cmpstr(jobs, ==, "1");
	}

	/* The job, as the queue would run it. */
	g_assert_true(axis_import_disc_run_here(fx->import, row, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "assembled");
	g_assert_cmpuint(work_outputs(fx), ==, 1);

	g_assert_cmpstr(run(fx, id), ==, "imported");
	checks = q(fx, "SELECT string_agg((c->>'n') || ':' || (c->>'ok'), ',') FROM import_disc_title,"
		" jsonb_array_elements(checks) c WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_cmpstr(checks, ==, "1:true,2:true,3:true,4:true,5:true,6:true");
	{
		g_autofree gchar *want = g_strdup_printf("placed DVD title 01 from import %" G_GINT64_FORMAT " (assembled by Axis, %"
			G_GINT64_FORMAT ").mkv", id, row);

		g_assert_cmpstr(q(fx, "SELECT state || ' ' || placed_name FROM import_disc_title WHERE id = %" G_GINT64_FORMAT,
			row), ==, want);
	}
	/* Imported as DVD, from the assembled file. */
	{
		const gchar *quality = q(fx, "SELECT quality FROM import WHERE id = %" G_GINT64_FORMAT, id);
		const gchar *quality_text = q(fx, "SELECT quality_text FROM import WHERE id = %" G_GINT64_FORMAT, id);

		g_assert_cmpstr(quality, ==, "dvd");
		assert_contains(quality_text, "the source from the DVD it was assembled from");
	}
	g_assert_cmpstr(q(fx, "SELECT path FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND role = 'film'"
		" AND accepted", id), ==, q(fx, "SELECT placed_name FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row));
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
		" WHERE lf.rel_path LIKE 'Hearth (1995)%%.mkv' AND mf.quality = 'dvd'"), ==, "1");
	/* The disc folder untouched; the assembled file beside it, a hardlink of
	 * the library's; nothing left in the work area. */
	after = tree(folder);
	g_assert_cmpstr(after, ==, before);
	assembled = g_build_filename(fx->downloads, RELEASE, q(fx, "SELECT placed_name FROM import_disc_title WHERE id = %"
		G_GINT64_FORMAT, row), NULL);
	g_assert_cmpint(g_stat(assembled, &st), ==, 0);
	g_assert_cmpuint(st.st_nlink, ==, 2);
	g_assert_cmpuint(work_outputs(fx), ==, 0);
	/* Said as before disc-download-is-the-disc: nothing of a work area. */
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_event WHERE kind = 'imported' AND text LIKE '%%work area%%'"), ==,
		"0");
	g_assert_cmpstr(q(fx, "SELECT coalesce(reason_text, '') LIKE '%%work area%%' FROM import WHERE id = %"
		G_GINT64_FORMAT, id), ==, "f");
}

/* An information file that claims 95 minutes for six seconds of VOBs: the
 * assembled file fails check 2, nothing is imported, its output is removed,
 * the disc folder is as it was.  With check 2 switched off the same import
 * goes through: the check is what holds it back. */
static void
test_assemble_failed_check(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *before = NULL;
	const gchar *text = NULL;
	g_autoptr(GError) error = NULL;
	gint64 id;
	gint64 row;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	spec.titles[0].claimed_ms = 95 * 60 * 1000;
	folder = real_disc(fx, RELEASE, &spec);
	if (folder == NULL)
		return;
	before = tree(folder);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	row = disc_row(fx, id);
	g_assert_true(axis_import_disc_run_here(fx->import, row, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_check");
	text = reason_text(fx, id);
	assert_contains(text, "failed check 2: It runs 6.");
	assert_contains(text, "the title runs 1 h 35 min 00 s");
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "failed");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "0");
	g_assert_cmpuint(work_outputs(fx), ==, 0);
	{
		g_autofree gchar *after = tree(folder);
		g_autofree gchar *name = axis_import_disc_file_name(id, 1, row, 0);
		g_autofree gchar *beside = g_build_filename(fx->downloads, RELEASE, name, NULL);

		g_assert_cmpstr(after, ==, before);
		g_assert_false(g_file_test(beside, G_FILE_TEST_EXISTS));
	}

	/* Retried with check 2 switched off: assembled again, and imported. */
	axis_disc_test_skip_check(AXIS_DISC_CHECK_DURATION);
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "wanted");
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	g_assert_true(axis_import_disc_run_here(fx->import, row, NULL, &error));
	g_assert_cmpstr(run(fx, id), ==, "imported");
	axis_disc_test_skip_check(0);
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "1");
}

/* An encrypted disc: refused before anything is assembled. */
static void
test_protected(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	const gchar *text = NULL;
	gint64 id;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	spec.scrambled = TRUE;
	folder = real_disc(fx, RELEASE, &spec);
	if (folder == NULL)
		return;
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_protected");
	text = reason_text(fx, id);
	assert_contains(text, "encrypted (CSS): Axis does not decrypt discs");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM import_disc_title"), ==, "0");
}

/* Waits until the worker's first claim has said which kinds it runs (an
 * import counts only workers that listed disc.assemble). */
static void
wait_for_kinds(
	Fixture        *fx,
	AxisTestWorker *w
){
	gint64 deadline = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;

	while (g_strcmp0(q(fx, "SELECT count(*) FROM worker WHERE 'disc.assemble' = ANY (kinds)"), "1") != 0) {
		if (g_get_monotonic_time() > deadline)
			g_error("the worker did not claim; its log:\n%s", axis_test_worker_get_log(w));
		g_main_context_iteration(NULL, FALSE);
		g_usleep(20000);
	}
}

/* This server's check of a title a worker assembled, as the queue would run
 * it. */
static void
run_check(
	Fixture *fx,
	gint64   row
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_import_disc_check(fx->import, row, NULL, &error));
	g_assert_no_error(error);
}

/* The worker way, whole: a real axis-worker that proved the download's
 * disk takes the title (disc.assemble), assembles and measures it, and
 * reports; the daemon judges and imports.  This server assembles nothing. */
static void
test_assemble_on_worker(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	gchar *token = NULL;
	AxisTestDaemon *d;
	AxisTestWorker *w;
	AxisTestWorkerOptions options;
	const gchar *volumes[2];
	gint64 deadline;
	gint64 id;
	gint64 row;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	folder = real_disc(fx, RELEASE, &spec);
	if (folder == NULL)
		return;
	d = axis_test_daemon_new(fx->t->pool, NULL, NULL, NULL);
	axis_worker_api_set_disc(d->api, axis_import_disc_worker_hooks(), fx->import);
	token = axis_test_daemon_add_worker(d, "garage", NULL);
	volumes[0] = fx->disk;
	volumes[1] = NULL;
	memset(&options, 0, sizeof(options));
	options.url = d->url;
	options.token = token;
	options.volumes = volumes;
	w = axis_test_worker_start(&options);
	if (!axis_test_worker_wait_log(w, "1 volume(s) accepted", AXIS_TEST_WAIT_MS))
		g_error("the worker did not register; its log:\n%s", axis_test_worker_get_log(w));
	wait_for_kinds(fx, w);

	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_assembling");
	row = disc_row(fx, id);
	g_assert_cmpstr(q(fx, "SELECT where_run FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "worker");
	deadline = g_get_monotonic_time() + 180 * G_USEC_PER_SEC;
	for (;;) {
		const gchar *state = q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);

		if (g_strcmp0(state, "checking") == 0)
			break;
		/* (Its job failing is seen at the import's next run: the row stays
		 * queued until then.) */
		if (g_get_monotonic_time() > deadline || g_strcmp0(state, "failed") == 0 ||
		    g_strcmp0(q(fx, "SELECT state::text FROM job WHERE kind = 'disc.assemble'"), "failed") == 0)
			g_error("the worker did not assemble the title (%s); its log:\n%s", state, axis_test_worker_get_log(w));
		g_main_context_iteration(NULL, FALSE);
		g_usleep(20000);
	}
	g_assert_cmpstr(q(fx, "SELECT worker FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "garage");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'import.disc'"), ==, "0");
	/* Nothing of the worker's is taken yet: the import waits for this
	 * server's check, which binds the file to the worker's digests and
	 * measures it here. */
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_checking");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'import.disc.check' AND state = 'queued'"), ==, "1");
	run_check(fx, row);
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "assembled");
	g_assert_cmpstr(run(fx, id), ==, "imported");
	g_assert_cmpstr(q(fx, "SELECT quality FROM import WHERE id = %" G_GINT64_FORMAT, id), ==, "dvd");
	g_assert_cmpuint(work_outputs(fx), ==, 0);
	axis_test_worker_signal(w, SIGTERM);
	g_assert_true(axis_test_worker_wait_exit(w, AXIS_TEST_WAIT_MS));
	axis_test_worker_free(w);
	axis_test_daemon_free(d);
	axis_secret_free(token);
}

/* ── Review fixes (dvd-disc-folders) ────────────────────────────── */

/* A worker as the worker API writes one down: it proved the download's
 * disk, was heard from @seen_ago seconds ago, its last claim listed @kinds
 * (an SQL array literal, or NULL: none written), held paused or not. */
static gint64
stand_in_worker(
	Fixture     *fx,
	const gchar *name,
	const gchar *kinds,
	gboolean     paused,
	gint         seen_ago
){
	g_autofree gchar *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, name, -1);
	g_autofree gchar *kinds_sql = kinds != NULL ? g_strdup_printf("'%s'::text[]", kinds) : g_strdup("NULL");
	const gchar *id = q(fx, "INSERT INTO worker (name, token_hash, registered_at, last_seen_at, kinds, paused_at,"
		" paused_job, paused_reason) VALUES ('%s', '%s', now(), now() - interval '%d seconds', %s, %s, %s, %s)"
		" RETURNING id", name, hash, seen_ago, kinds_sql, paused ? "now()" : "NULL", paused ? "1" : "NULL",
		paused ? "'a crash'" : "NULL");

	g_assert_nonnull(id);
	g_assert_nonnull(q(fx, "INSERT INTO worker_volume (worker_id, volume_id, path) VALUES (%s, %" G_GINT64_FORMAT
		", '/mnt/disk1') RETURNING 1", id, fx->volume_id));
	return g_ascii_strtoll(id, NULL, 10);
}

#define CAPABLE "{worker.capabilities,convert.encode,convert.verify,disc.assemble}"

/* Workers that would never take the title (of an earlier release, held
 * paused, gone a while) are not counted: the import says so at once; and
 * one that stops being there after taking the title in hand is not waited
 * for past half an hour: the title is given up, wanted again, and can be
 * assembled on this server. */
static void
test_no_capable_worker(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *job;
	gint64 id;
	gint64 row;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	folder = fake_disc(fx, RELEASE, &spec);
	only_on_workers(fx);
	(void)stand_in_worker(fx, "older", "{worker.capabilities,convert.encode,convert.verify}", FALSE, 5);
	(void)stand_in_worker(fx, "paused", CAPABLE, TRUE, 5);
	(void)stand_in_worker(fx, "away", CAPABLE, FALSE, 3600);
	(void)stand_in_worker(fx, "silent", NULL, FALSE, 5);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	assert_contains(reason_text(fx, id), "a worker of an earlier release, or one held paused, does not count");
	g_assert_cmpstr(q(fx, "SELECT blockers->0->>'c' || ' ' || (blockers->0->>'o') FROM import WHERE id = %"
		G_GINT64_FORMAT, id), ==, "disc_no_worker false");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'disc.assemble'"), ==, "0");

	/* One that would: the title is handed to the workers. */
	(void)stand_in_worker(fx, "garage", CAPABLE, FALSE, 5);
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_assembling");
	row = disc_row(fx, id);
	job = q(fx, "SELECT job_id FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_cmpstr(q(fx, "SELECT state::text FROM job WHERE id = %s", job), ==, "queued");
	/* Not taken for a while: still waited for while that worker is there. */
	q(fx, "UPDATE import_disc_title SET queued_at = now() - interval '2 hours' WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	/* It goes away: given up, with the ways out. */
	q(fx, "UPDATE worker SET last_seen_at = now() - interval '1 hour' WHERE name = 'garage'");
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	assert_contains(reason_text(fx, id), "took it in the half hour it waited");
	assert_contains(reason_text(fx, id), "Mount that disk on a worker");
	g_assert_cmpstr(q(fx, "SELECT state::text FROM job WHERE id = %s", job), ==, "cancelled");
	g_assert_cmpstr(q(fx, "SELECT state || ' ' || (job_id IS NULL) FROM import_disc_title WHERE id = %" G_GINT64_FORMAT,
		row), ==, "wanted true");
	/* Where this server may assemble, a retry does it here with no click. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker", &error));
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	g_assert_cmpstr(q(fx, "SELECT where_run FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "server");
}

/* With a capable worker connected, the title is the worker's though this
 * server may assemble; when that worker goes away and none claimed the title
 * in the half hour, this server takes it with no click (where the setting
 * allows; the other way is the test above). */
static void
test_worker_first_then_here(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	gint64 id;
	gint64 row;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	folder = fake_disc(fx, RELEASE, &spec);
	(void)stand_in_worker(fx, "garage", CAPABLE, FALSE, 5);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_assembling");
	row = disc_row(fx, id);
	g_assert_cmpstr(q(fx, "SELECT where_run FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "worker");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'import.disc'"), ==, "0");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'disc.assemble'"), ==, "1");

	q(fx, "UPDATE import_disc_title SET queued_at = now() - interval '2 hours' WHERE id = %" G_GINT64_FORMAT, row);
	q(fx, "UPDATE worker SET last_seen_at = now() - interval '1 hour' WHERE name = 'garage'");
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_assembling");
	assert_contains(reason_text(fx, id), "on this server");
	g_assert_cmpstr(q(fx, "SELECT state || ' ' || where_run FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==,
		"queued server");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'import.disc' AND state = 'queued'"), ==, "1");
}

/* The tools by their paths, for the stand-in worker. */
static void
tools_of(
	Fixture       *fx,
	AxisDiscTools *tools,
	const gchar  **ffmpeg,
	const gchar   *scratch
){
	memset(tools, 0, sizeof(*tools));
	ffmpeg[0] = g_find_program_in_path("ffmpeg");
	ffmpeg[1] = NULL;
	tools->ffmpeg = ffmpeg;
	tools->ffprobe = (const gchar *const *)fx->ffprobe;
	tools->scratch = scratch;
	tools->threads = 2;
}

typedef enum
{
	WORKER_HONEST,		/* the title, its digests, its measurements */
	WORKER_JUNK,		/* bytes of the right size, their digests, the title's measurements */
	WORKER_LIES,		/* the title, the digests of other bytes */
	WORKER_BAD_DECODE,	/* the title, its digests, a decode that failed */
	WORKER_EQUAL_DTS,	/* the title, its digests, a decode that said three frames had the timestamp before
				 * and one the timestamp a step before it */
	WORKER_BACK_DTS,	/* the title, its digests, a decode that said two frames had the timestamp before
				 * and that a timestamp went back two steps */
	WORKER_MANY_DTS		/* the title, its digests, one frame with the timestamp before (or a step before
				 * it) more than check 3 allows */
} WorkerWay;

#define EQ_LINE(stream, ts) "[null @ 0x55d0c0ffee00] Application provided invalid, non monotonically increasing dts " \
	"to muxer in stream " #stream ": " #ts " >= " #ts "\n"
/* The same complaint with two numbers: @from >= @to. */
#define DTS_LINE(stream, from, to) "[null @ 0x55d0c0ffee00] Application provided invalid, non monotonically " \
	"increasing dts to muxer in stream " #stream ": " #from " >= " #to "\n"

/* @run, a decode that ended well, said @text: counted and kept as a
 * worker's measurement keeps it (axis_verify_run_said()). */
static void
decode_said(
	AxisVerifyRun *run,
	const gchar   *text
){
	axis_verify_run_clear(run);
	run->status = AXIS_PROBE_RUN_OK;
	axis_verify_run_said(run, (const guint8 *)text, strlen(text), TRUE, TRUE);
}

/*
 * The imported film's library file, once its download is gone (a scan would
 * find it alone, not pinned by the download's link), and why a conversion
 * run of the films, its list made as its job makes it, leaves it out (""
 * when it lists it).
 */
static const gchar *
left_out(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisEstimator *estimator;
	AxisConversions *conv;
	AxisConversionRuns *runs;
	const gchar *file = q(fx, "SELECT file_id FROM movie_file");
	gint64 revision;
	gint64 id = 0;

	g_assert_nonnull(file);
	q(fx, "UPDATE library_file SET nlink = 1, pinned = false, pinned_links = false WHERE id = %s", file);
	g_assert_true(axis_profile_store_sync_builtins(fx->t->pool, NULL, &error));
	g_assert_no_error(error);
	revision = g_ascii_strtoll(q(fx, "SELECT current_revision_id FROM conversion_profile WHERE slug = 'space_saver'"),
		NULL, 10);
	estimator = axis_estimator_new(fx->t->pool, fx->t->storage, fx->settings);
	conv = axis_conversions_new(fx->t->pool, fx->settings, fx->t->storage, fx->probe, estimator);
	runs = axis_conversion_runs_new(conv);
	g_assert_true(axis_conversion_runs_create(runs, AXIS_CONVERSION_RUN_MOVIES, NULL, 0, 0, revision, "root", &id,
		&error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_build_list(runs, id, NULL, &error));
	g_assert_no_error(error);
	axis_conversion_runs_unref(runs);
	axis_conversions_unref(conv);
	axis_estimator_unref(estimator);
	return q(fx, "SELECT coalesce((SELECT reason FROM conversion_run_excluded WHERE run_id = %" G_GINT64_FORMAT
		" AND file_id = %s), '')", id, file);
}

/* How many frames with the timestamp of the one before, or one step before
 * it, check 3 allows in the file assembled for @row from its cells (its
 * plan's joins and streams). */
static guint
bound_of(
	Fixture *fx,
	gint64   row
){
	const gchar *plan_json = q(fx, "SELECT plan::text FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	g_autoptr(AxisDiscPlan) plan = axis_disc_plan_parse(plan_json, strlen(plan_json), NULL);
	g_autoptr(AxisDiscEvidence) cells = axis_disc_evidence_new();

	g_assert_nonnull(plan);
	cells->method = AXIS_DISC_METHOD_CELLS;
	return axis_disc_decode_equal_dts_bound(plan, cells);
}

/* What a worker would do with the title handed out for @row: the title
 * assembled into the work area under the job's name, measured, and the
 * result reported through the worker API's hook; dishonestly, by @way. */
static void
stand_in_assembly(
	Fixture   *fx,
	gint64     row,
	WorkerWay  way
){
	const gchar *plan_json = q(fx, "SELECT plan::text FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	const gchar *output = q(fx, "SELECT output FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	const gchar *job = q(fx, "SELECT job_id FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, "VIDEO_TS", NULL);
	g_autofree gchar *work = g_build_filename(fx->disk, ".axis-work", NULL);
	g_autofree gchar *path = g_build_filename(work, output, NULL);
	g_autofree gchar *scratch = g_build_filename(fx->t->dir, "worker-scratch", NULL);
	g_autoptr(AxisDiscPlan) plan = axis_disc_plan_parse(plan_json, strlen(plan_json), NULL);
	g_autoptr(GError) error = NULL;
	AxisDiscResult result;
	AxisDiscTools tools;
	const gchar *ffmpeg[2];
	gint parts[AXIS_DISC_MAX_PARTS];
	gint dir;
	gint out;
	gint err = 0;
	guint i;
	AxisDbConn *conn;

	g_assert_nonnull(plan);
	axis_test_storage_mkdir(scratch);
	tools_of(fx, &tools, ffmpeg, scratch);
	dir = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	g_assert_cmpint(dir, >=, 0);
	for (i = 0; i < plan->parts->len; i++)
		parts[i] = openat(dir, ((AxisDiscPart *)g_ptr_array_index(plan->parts, i))->name, O_RDONLY | O_CLOEXEC);
	out = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	g_assert_cmpint(out, >=, 0);
	memset(&result, 0, sizeof(result));
	result.evidence = axis_disc_evidence_new();
	axis_disc_assemble(&tools, plan, dir, parts, plan->parts->len, out, FALSE, result.evidence);
	axis_disc_measure(&tools, plan, out, result.evidence);
	if (way == WORKER_JUNK) {
		g_autofree gchar *junk = g_malloc((gsize)result.evidence->output_size);

		memset(junk, 0x47, (gsize)result.evidence->output_size);
		g_assert_cmpint(pwrite(out, junk, (gsize)result.evidence->output_size, 0), ==, result.evidence->output_size);
	}
	if (way == WORKER_BAD_DECODE) {
		result.evidence->decode.status = AXIS_PROBE_RUN_EXITED;
		result.evidence->decode.code = 1;
		result.evidence->decode.said = g_strdup("[ac3] error decoding the audio block");
	}
	if (way == WORKER_EQUAL_DTS)
		decode_said(&result.evidence->decode, EQ_LINE(1, 63621120) EQ_LINE(1, 63621120) EQ_LINE(0, 39725)
			DTS_LINE(0, 41713, 41712));
	if (way == WORKER_BACK_DTS)
		decode_said(&result.evidence->decode, EQ_LINE(1, 63621120) EQ_LINE(1, 63621120) DTS_LINE(0, 39726, 39724));
	if (way == WORKER_MANY_DTS) {
		g_autoptr(GString) many = g_string_new(NULL);
		guint bound = axis_disc_decode_equal_dts_bound(plan, result.evidence);

		/* Every third line one step back: one count, one bound. */
		g_assert_cmpuint(bound, >, 0);
		for (i = 0; i <= bound; i++)
			g_string_append_printf(many, "[null @ 0x55d0c0ffee00] Application provided invalid, non monotonically "
				"increasing dts to muxer in stream %u: %u >= %u\n", i % 2, 4000 + i * 9 + (i % 3 == 0 ? 1 : 0),
				4000 + i * 9);
		decode_said(&result.evidence->decode, many->str);
	}
	g_assert_true(axis_file_sample_digest(out, result.evidence->output_size, &result.output_sample, &err));
	{
		gint stop = 0;

		g_assert_true(axis_file_whole_digest(out, result.evidence->output_size, &stop, &result.output_digest, &err));
	}
	if (way == WORKER_LIES) {
		g_free(result.output_sample);
		result.output_sample = g_compute_checksum_for_string(G_CHECKSUM_SHA256, "other bytes", -1);
		g_free(result.output_digest);
		result.output_digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, "other bytes", -1);
	}
	close(out);
	for (i = 0; i < plan->parts->len; i++)
		close(parts[i]);
	close(dir);
	g_free((gchar *)ffmpeg[0]);
	result.output = g_strdup(output);
	result.output_size = result.evidence->output_size;
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_nonnull(conn);
	g_assert_true(axis_db_conn_begin(conn, &error));
	g_assert_true(axis_import_disc_worker_hooks()->assembled(fx->import, conn, g_ascii_strtoll(job, NULL, 10), &result,
		"garage", &error));
	g_assert_no_error(error);
	g_assert_true(axis_db_conn_commit(conn, &error));
	axis_db_pool_release(fx->t->pool, conn);
	g_free(result.output);
	g_free(result.output_sample);
	g_free(result.output_digest);
	axis_disc_evidence_free(result.evidence);
}

/* The title handed to a worker (one stands in), for @way's test. */
static gint64
handed_to_worker(
	Fixture *fx,
	gint64  *row
){
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	gint64 id;

	axis_test_dvd_spec_one(&spec);
	folder = real_disc(fx, RELEASE, &spec);
	if (folder == NULL)
		return 0;
	(void)stand_in_worker(fx, "garage", CAPABLE, FALSE, 5);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_assembling");
	*row = disc_row(fx, id);
	g_assert_cmpstr(q(fx, "SELECT where_run FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, *row), ==, "worker");
	return id;
}

/* A worker's word is not taken: the file this server reads in the work area
 * is bound to the worker's digests, and measured here.  Bytes of the right
 * size whose digests the worker gives honestly, with the title's
 * measurements, fail this server's own reading of them (check 2); the title
 * itself, with digests of other bytes, is not taken at all; neither is
 * imported, and the output goes.  (Before, both were judged on the worker's
 * report, and the junk was imported as the film.) */
static void
test_worker_word_not_taken(Fixture *fx, gconstpointer data)
{
	gint64 id;
	gint64 row = 0;

	(void)data;
	id = handed_to_worker(fx, &row);
	if (id == 0)
		return;
	stand_in_assembly(fx, row, WORKER_JUNK);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_checking");
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "checking");
	run_check(fx, row);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_check");
	assert_contains(reason_text(fx, id), "failed check 2");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "0");
	g_assert_cmpuint(work_outputs(fx), ==, 0);

	/* The title, with digests of other bytes. */
	q(fx, "UPDATE worker SET last_seen_at = now()");
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, NULL));
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	stand_in_assembly(fx, row, WORKER_LIES);
	run_check(fx, row);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_failed");
	assert_contains(reason_text(fx, id), "are not the ones this server reads");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "0");
	g_assert_cmpuint(work_outputs(fx), ==, 0);
}

/* The whole decode is made where convert.checks_where says.  On this
 * server ("server"): a worker's decode that failed does not count, this
 * server's passes, and the title is imported.  On a worker: the worker's,
 * bound by the digests, is the one taken, and it fails check 3. */
static void
test_decode_where_checks_are(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id;
	gint64 row = 0;

	(void)data;
	id = handed_to_worker(fx, &row);
	if (id == 0)
		return;
	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker", &error));
	stand_in_assembly(fx, row, WORKER_BAD_DECODE);
	run_check(fx, row);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_contains(reason_text(fx, id), "failed check 3");

	q(fx, "UPDATE worker SET last_seen_at = now()");
	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "server", &error));
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, NULL));
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	stand_in_assembly(fx, row, WORKER_BAD_DECODE);
	run_check(fx, row);
	g_assert_cmpstr(run(fx, id), ==, "imported");
}

/* Where ffmpeg joined two of the title's cells, frames with the timestamp
 * of the one before, or one step before it, make the decode's null output
 * say so (the first real DVD folder: the sound twice, the picture once; a
 * later one: also a frame a step back at the starts of chapters).  A
 * worker's decode that said only that, up to the bound of the title's joins
 * and streams, both kinds in one count, passes check 3 here, which keeps
 * the count with the title's checks, and the title is imported; one that
 * also said a timestamp went back two steps, or said such lines once more
 * than the bound, fails check 3 and the file goes.  The worker's words come
 * through the worker API's hook and the database as a worker's report
 * does. */
static void
test_decode_equal_timestamps(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *too_many = NULL;
	g_autofree gchar *allowed = NULL;
	const gchar *text;
	guint bound;
	gint64 id;
	gint64 row = 0;

	(void)data;
	id = handed_to_worker(fx, &row);
	if (id == 0)
		return;
	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker", &error));
	/* Two cells, one join; the picture and two sound tracks. */
	bound = bound_of(fx, row);
	g_assert_cmpuint(bound, ==, 3 * AXIS_DISC_DECODE_EQUAL_DTS_PER_JOIN);
	too_many = g_strdup_printf("failed check 3: A complete decode of the picture and the sound did not end cleanly: it "
		"said %u times that a decoded frame's timestamp is the same as the one before it or one step earlier, more "
		"than the %u times allowed", bound + 1, bound);
	allowed = g_strdup_printf("ffmpeg said 4 times that a decoded frame's timestamp is the same as the one before it or "
		"one step earlier, which happens where two pieces of a title are joined; up to %u times are allowed.", bound);
	/* Two steps back: not excused. */
	stand_in_assembly(fx, row, WORKER_BACK_DTS);
	g_assert_cmpstr(q(fx, "SELECT (worker_evidence->'decode'->>'equal_dts') || ' ' || (worker_evidence->'decode'->>"
		"'other_bytes') FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "2 124");
	run_check(fx, row);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	text = reason_text(fx, id);
	assert_contains(text, "failed check 3: A complete decode of the picture and the sound did not end cleanly:");
	assert_contains(text, "stream 0: 39726 >= 39724");
	assert_contains(text, "It also said 2 times that a decoded frame's timestamp is the same as the one before it or "
		"one step earlier");
	g_assert_cmpuint(work_outputs(fx), ==, 0);

	q(fx, "UPDATE worker SET last_seen_at = now()");
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, NULL));
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	stand_in_assembly(fx, row, WORKER_MANY_DTS);
	run_check(fx, row);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_contains(reason_text(fx, id), too_many);
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "0");

	q(fx, "UPDATE worker SET last_seen_at = now()");
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, NULL));
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	/* Three on the timestamp before and one a step before it, as
	 * `39725 >= 39724` was once refused for: excused, in one count. */
	stand_in_assembly(fx, row, WORKER_EQUAL_DTS);
	g_assert_cmpstr(q(fx, "SELECT (worker_evidence->'decode'->>'equal_dts') || ' ' || (worker_evidence->'decode'->>"
		"'other_bytes') FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "4 0");
	run_check(fx, row);
	g_assert_cmpstr(run(fx, id), ==, "imported");
	g_assert_cmpstr(q(fx, "SELECT string_agg((c->>'n') || ':' || (c->>'ok'), ',') FROM import_disc_title,"
		" jsonb_array_elements(checks) c WHERE id = %" G_GINT64_FORMAT, row), ==,
		"1:true,2:true,3:true,4:true,5:true,6:true");
	assert_contains(q(fx, "SELECT c->>'t' FROM import_disc_title, jsonb_array_elements(checks) c WHERE id = %"
		G_GINT64_FORMAT " AND c->>'n' = '3'", row), allowed);
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "1");
	/* The count goes with the library file the import placed, and a
	 * conversion run leaves that file out with its reason: a conversion's
	 * check 5 allows no such frame. */
	g_assert_cmpstr(q(fx, "SELECT equal_dts FROM library_file f JOIN movie_file m ON m.file_id = f.id"), ==, "4");
	g_assert_cmpstr(left_out(fx), ==, "repeated_timestamps");
}

/* A made-up disc whose clock starts again between its two cells, assembled
 * on this server by itself and decoded here by ffmpeg: the title is imported, and
 * its check 3 says how many frames had the timestamp of the one before. */
static void
test_assemble_here_clock_restart(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *three;
	gint64 id;
	gint64 row;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	spec.n_audio = 1;
	spec.languages[1] = NULL;
	spec.restart = TRUE;
	folder = real_disc(fx, RELEASE, &spec);
	if (folder == NULL)
		return;
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	row = disc_row(fx, id);
	g_assert_true(axis_import_disc_run_here(fx->import, row, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "imported");
	three = q(fx, "SELECT c->>'t' FROM import_disc_title, jsonb_array_elements(checks) c WHERE id = %" G_GINT64_FORMAT
		" AND c->>'n' = '3'", row);
	g_test_message("check 3: %s", three);
	assert_contains(three, "decode from start to end without an error");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "1");
	/* The image's ffmpeg and Fedora's (7.1 and 8.1) say so at this join:
	 * an ffmpeg that does not has changed how it joins clocks, and the
	 * allowance is to be looked at again. */
	assert_contains(three, "that a decoded frame's timestamp is the same as the one before it or one step earlier");
	/* End to end: the count is the library file's, and a conversion run
	 * leaves the file out with its reason. */
	g_assert_cmpstr(q(fx, "SELECT (equal_dts > 0)::text FROM library_file f JOIN movie_file m ON m.file_id = f.id"), ==,
		"true");
	g_assert_cmpstr(q(fx, "SELECT equal_dts::text FROM library_file f JOIN movie_file m ON m.file_id = f.id"), ==,
		q(fx, "SELECT evidence->'decode'->>'equal_dts' FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row));
	g_assert_cmpstr(left_out(fx), ==, "repeated_timestamps");
}

/* Dismissing an import stops its title: the job is cancelled, the title
 * failed, the output removed from the work area; a result the worker
 * sends afterwards is let go. */
static void
test_dismiss_stops(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gchar *job;
	gint64 id;
	gint64 row = 0;

	(void)data;
	id = handed_to_worker(fx, &row);
	if (id == 0)
		return;
	job = q(fx, "SELECT job_id FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_DISMISS, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(q(fx, "SELECT state::text FROM job WHERE id = %s", job), ==, "cancelled");
	g_assert_cmpstr(q(fx, "SELECT state || ': ' || reason FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==,
		"failed: Stopped: the import was dismissed.");
	/* (The worker had not heard yet: its result now is let go.) */
	stand_in_assembly(fx, row, WORKER_HONEST);
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "failed");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'import.disc.check'"), ==, "0");

	(void)id;
}

/* The same, for a title a worker assembled that is being checked here. */
static void
test_dismiss_stops_check(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	const gchar *check;
	gint64 id;
	gint64 row = 0;

	(void)data;
	id = handed_to_worker(fx, &row);
	if (id == 0)
		return;
	stand_in_assembly(fx, row, WORKER_HONEST);
	g_assert_cmpuint(work_outputs(fx), ==, 1);
	check = q(fx, "SELECT job_id FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_cmpstr(q(fx, "SELECT kind FROM job WHERE id = %s", check), ==, "import.disc.check");
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_DISMISS, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(q(fx, "SELECT state::text FROM job WHERE id = %s", check), ==, "cancelled");
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "failed");
	g_assert_cmpuint(work_outputs(fx), ==, 0);
	/* The check, should it run all the same, takes nothing. */
	run_check(fx, row);
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "failed");
}

/* A title claimed again (its worker died) gets an output name of its own:
 * the one before may still be in the work area. */
static void
test_claimed_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisDiscWork) work = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *payload = NULL;
	g_autofree gchar *want = NULL;
	AxisJobClaim claim;
	gboolean permanent = FALSE;
	AxisDbConn *conn;
	gint64 id;
	gint64 row = 0;

	(void)data;
	id = handed_to_worker(fx, &row);
	if (id == 0)
		return;
	payload = g_strdup_printf("{\"disc_title\": %" G_GINT64_FORMAT "}", row);
	memset(&claim, 0, sizeof(claim));
	claim.id = g_ascii_strtoll(q(fx, "SELECT job_id FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), NULL, 10);
	claim.payload = payload;
	claim.attempt = 1;
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_true(axis_import_disc_worker_hooks()->describe(fx->import, conn, &claim, "garage", &work, &why, &permanent,
		&error));
	g_assert_nonnull(work);
	want = g_strdup_printf("disc-%" G_GINT64_FORMAT "-1.tmp", row);
	g_assert_cmpstr(work->output, ==, want);
	g_clear_pointer(&work, axis_disc_work_free);
	claim.attempt = 2;
	g_assert_true(axis_import_disc_worker_hooks()->describe(fx->import, conn, &claim, "garage", &work, &why, &permanent,
		&error));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_nonnull(work);
	g_free(want);
	want = g_strdup_printf("disc-%" G_GINT64_FORMAT "-2.tmp", row);
	g_assert_cmpstr(work->output, ==, want);
	g_assert_cmpstr(q(fx, "SELECT output FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, want);
	(void)id;
}

/* A disc made with ffmpeg whose files are in downloads/@release/@where
 * itself (no VIDEO_TS folder of its own). */
static gboolean
real_disc_at(
	Fixture               *fx,
	const gchar           *where,
	const AxisTestDvdSpec *spec
){
	g_autofree gchar *made = g_build_filename(fx->t->dir, "made", NULL);
	g_autofree gchar *target = g_build_filename(fx->downloads, RELEASE, where, NULL);
	g_autofree gchar *parent = g_path_get_dirname(target);
	g_autofree gchar *folder = NULL;

	if (fx->ffprobe[0] == NULL || !axis_test_dvd_available()) {
		g_test_skip("ffmpeg cannot make a DVD's VOBs here");
		return FALSE;
	}
	axis_test_storage_mkdir(made);
	axis_test_storage_mkdir(parent);
	folder = axis_test_dvd_write(made, spec);
	g_assert_cmpint(g_rename(folder, target), ==, 0);
	return TRUE;
}

/* Two disc folders in one folder (Box/Disc 1, Box/Disc 2), whose assembled
 * titles both go into Box: the name is the import's, the title's and the
 * row's, so a file left in Box by the other disc (here under the name every
 * title 1 had before: "DVD title 01 (assembled by Axis).mkv") is no
 * collision; and a file that has the very name Axis would give is never
 * written over: the next name is taken. */
static void
test_names(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autoptr(GError) error = NULL;
	guint one[1] = { 1 };
	g_autofree gchar *earlier = NULL;
	g_autofree gchar *taken = NULL;
	g_autofree gchar *taken_path = NULL;
	g_autofree gchar *want = NULL;
	g_autofree gchar *contents = NULL;
	gint64 id;
	gint64 row;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	if (!real_disc_at(fx, "Box/Disc 1", &spec) || !real_disc_at(fx, "Box/Disc 2", &spec))
		return;
	earlier = g_build_filename(fx->downloads, RELEASE, "Box", "DVD title 01 (assembled by Axis).mkv", NULL);
	g_assert_true(g_file_set_contents(earlier, "the other disc's title", -1, NULL));
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_choose");
	g_assert_true(axis_import_disc_choose(fx->import, id, "Box/Disc 2", one, 1, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	row = disc_row(fx, id);
	taken = axis_import_disc_file_name(id, 1, row, 0);
	taken_path = g_build_filename(fx->downloads, RELEASE, "Box", taken, NULL);
	g_assert_true(g_file_set_contents(taken_path, "someone else's", -1, NULL));
	g_assert_true(axis_import_disc_run_here(fx->import, row, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "imported");
	{
		g_autofree gchar *other = axis_import_disc_file_name(id, 1, row, 2);

		want = g_strconcat("placed Box/", other, NULL);
	}
	g_assert_cmpstr(q(fx, "SELECT state || ' ' || placed_name FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row),
		==, want);
	g_assert_true(g_file_get_contents(taken_path, &contents, NULL, NULL));
	g_assert_cmpstr(contents, ==, "someone else's");
	g_clear_pointer(&contents, g_free);
	g_assert_true(g_file_get_contents(earlier, &contents, NULL, NULL));
	g_assert_cmpstr(contents, ==, "the other disc's title");
	{
		gint64 parsed = 0;

		g_assert_true(axis_import_disc_file_name_parse(taken, &parsed));
		g_assert_cmpint(parsed, ==, row);
		g_assert_false(axis_import_disc_file_name_parse("DVD title 01 (assembled by Axis).mkv", NULL));
		g_assert_false(axis_import_disc_file_name_parse("DVD title 01 from import 07 (assembled by Axis, 3).mkv", NULL));
	}
}

/* A checked title that cannot be moved into the download (every name it
 * could have is taken there) stays checked in the work area; once the way
 * is clear, a retry moves that very file, not one assembled again. */
static void
test_place_fails_keeps(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *inode;
	gint64 id;
	gint64 row;
	guint other;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	folder = real_disc(fx, RELEASE, &spec);
	if (folder == NULL)
		return;
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	row = disc_row(fx, id);
	for (other = 0; other <= 9; other = other == 0 ? 2 : other + 1) {
		g_autofree gchar *name = axis_import_disc_file_name(id, 1, row, other);
		g_autofree gchar *path = g_build_filename(fx->downloads, RELEASE, name, NULL);

		g_assert_true(g_file_set_contents(path, "someone else's", -1, NULL));
	}
	g_assert_true(axis_import_disc_run_here(fx->import, row, NULL, &error));
	g_assert_no_error(error);
	inode = q(fx, "SELECT output_inode FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_place");
	assert_contains(reason_text(fx, id), "The checked file waits in the work area");
	/* (The sentence of a disc in a folder of its own, as it was before
	 * disc-download-is-the-disc.) */
	assert_contains(reason_text(fx, id), "by a file Axis did not put there: move those files and retry the import. The "
		"checked file waits in the work area; retry the import to move it.");
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "assembled");
	g_assert_cmpuint(work_outputs(fx), ==, 1);
	for (other = 0; other <= 9; other = other == 0 ? 2 : other + 1) {
		g_autofree gchar *name = axis_import_disc_file_name(id, 1, row, other);
		g_autofree gchar *path = g_build_filename(fx->downloads, RELEASE, name, NULL);

		g_assert_cmpint(g_unlink(path), ==, 0);
	}
	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "imported");
	g_assert_cmpstr(q(fx, "SELECT placed_inode FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, inode);
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'import.disc'"), ==, "1");
}

/* ── A download that is the disc folder itself ──────────────────── */

/* (disc-download-is-the-disc.)  What the import's page and the film's
 * history say of where the file came from. */
#define FROM_WORK "The file came from the work area of Disk one: Axis assembled DVD title 1 there from the disc " \
	"folder that is the download itself, because it writes nothing inside a disc folder."

/* What the earlier release said, and left, when it could not place such a
 * title (its import blocked with disc_place, the title assembled). */
#define EARLIER_REFUSAL "The download is the disc folder itself: Axis puts the assembled file beside the disc " \
	"folder, in the download, and never inside it. Put the disc folder in a folder of its own and retry the import."

/* The names in a folder, sorted, one a line. */
static gchar *
names_in(const gchar *path)
{
	GString *out = g_string_new(NULL);
	GDir *dir = g_dir_open(path, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	const gchar *name;
	guint i;

	while (dir != NULL && (name = g_dir_read_name(dir)) != NULL)
		g_ptr_array_add(names, g_strdup(name));
	if (dir != NULL)
		g_dir_close(dir);
	g_ptr_array_sort(names, compare_names);
	for (i = 0; i < names->len; i++)
		g_string_append_printf(out, "%s\n", (const gchar *)g_ptr_array_index(names, i));
	return g_string_free(out, FALSE);
}

/* The work area's file of the title of row @row (its first attempt), by
 * @extension. */
static gchar *
in_work(
	Fixture     *fx,
	gint64       row,
	const gchar *extension
){
	g_autofree gchar *name = g_strdup_printf("disc-%" G_GINT64_FORMAT "-1.%s", row, extension);

	return g_build_filename(fx->disk, ".axis-work", name, NULL);
}

/* A disc made with ffmpeg whose files are the download's own (VIDEO_TS.IFO
 * at the download's top), its import opened for Hearth by @protocol, run
 * once (the title handed to this server), and the title assembled and
 * measured here: FALSE (the test skips) without ffmpeg.  *@before: the
 * download's files as they were. */
static gboolean
itself_assembled(
	Fixture     *fx,
	const gchar *protocol,
	gint64      *import_id,
	gint64      *row,
	gchar      **before
){
	AxisTestDvdSpec spec;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, NULL);
	g_autofree gchar *ifo = g_build_filename(folder, "VIDEO_TS.IFO", NULL);

	axis_test_dvd_spec_one(&spec);
	if (!real_disc_at(fx, "", &spec))
		return FALSE;
	g_assert_true(g_file_test(ifo, G_FILE_TEST_IS_REGULAR));
	*before = tree(folder);
	*import_id = open_import_as(fx, add_film(fx, "107"), RELEASE, protocol);
	g_assert_cmpstr(run(fx, *import_id), ==, "waiting");
	assert_state(fx, *import_id, "waiting/disc_assembling");
	*row = disc_row(fx, *import_id);
	g_assert_cmpstr(q(fx, "SELECT '[' || folder || '] ' || output FROM import_disc_title WHERE id = %" G_GINT64_FORMAT,
		*row), ==, q(fx, "SELECT '[] disc-%" G_GINT64_FORMAT "-1.tmp'", *row));
	g_assert_true(axis_import_disc_run_here(fx->import, *row, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, *row), ==, "assembled");
	return TRUE;
}

/* Imported, from the work area: the title placed there under its .mkv
 * name, the very file checked; the film's file that one, as DVD; the
 * download exactly as it was and nothing new beside it; one assembly; the
 * import's page and the film's history say where the file came from. */
static void
assert_itself_imported(
	Fixture     *fx,
	gint64       id,
	gint64       row,
	const gchar *before
){
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, NULL);
	g_autofree gchar *after = tree(folder);
	g_autofree gchar *placed = g_strdup_printf(".axis-work/disc-%" G_GINT64_FORMAT "-1.mkv", row);
	g_autofree gchar *want = g_strconcat("placed ", placed, NULL);

	assert_state(fx, id, "imported");
	g_assert_cmpstr(q(fx, "SELECT state || ' ' || placed_name FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row),
		==, want);
	g_assert_cmpstr(q(fx, "SELECT placed_inode = output_inode FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row),
		==, "t");
	g_assert_cmpstr(q(fx, "SELECT path FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND role = 'film'"
		" AND accepted", id), ==, placed);
	g_assert_cmpstr(q(fx, "SELECT quality FROM import WHERE id = %" G_GINT64_FORMAT, id), ==, "dvd");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
		" WHERE lf.rel_path LIKE 'Hearth (1995)%%.mkv' AND mf.quality = 'dvd'"), ==, "1");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM job WHERE kind = 'import.disc'"), ==, "1");
	g_assert_cmpstr(after, ==, before);
	{
		g_autofree gchar *names = names_in(fx->downloads);

		g_assert_cmpstr(names, ==, RELEASE "\n");
	}
	assert_contains(reason_text(fx, id), FROM_WORK);
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_event WHERE kind = 'imported' AND strpos(text, '%s') > 0",
		FROM_WORK), ==, "1");
}

/* One tidying of the work areas, as the conversions' tidy job makes it:
 * whether it lists the work area's @name as a leftover of Axis's (one
 * nothing accounts for).  @due: every leftover listed before was first seen
 * longer ago than the grace time (a day), so that one still not accounted
 * for goes now. */
static gboolean
tidy_lists(
	Fixture     *fx,
	const gchar *name,
	gboolean     due
){
	g_autoptr(GError) error = NULL;
	AxisConversionTidyReport report;
	AxisEstimator *estimator;
	AxisConversions *conv;

	if (due)
		q(fx, "UPDATE conversion_leftover SET first_seen_at = now() - interval '2 days'");
	estimator = axis_estimator_new(fx->t->pool, fx->t->storage, fx->settings);
	conv = axis_conversions_new(fx->t->pool, fx->settings, fx->t->storage, fx->probe, estimator);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_conversions_tidy(conv, &report, &error));
	g_assert_no_error(error);
	axis_conversions_unref(conv);
	axis_estimator_unref(estimator);
	return g_strcmp0(q(fx, "SELECT count(*) FROM conversion_leftover WHERE name = '%s' AND ours", name), "1") == 0;
}

/* The library's file of the film, and its inode. */
static guint64
library_inode(Fixture *fx)
{
	const gchar *rel = q(fx, "SELECT lf.rel_path FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id");
	g_autofree gchar *path = NULL;
	GStatBuf st;

	g_assert_nonnull(rel);
	path = g_build_filename(fx->films, rel, NULL);
	g_assert_cmpint(g_stat(path, &st), ==, 0);
	return (guint64)st.st_ino;
}

/* A download whose top folder is the disc folder: the title is assembled
 * and checked as any, stays in the work area of the download's disk under
 * disc-<row>-<attempt>.mkv, and is imported from there (a hardlink here, so
 * the work area keeps a second name of the library's file until the tidy
 * job removes it).  Before, the import was blocked with disc_place. */
static void
test_itself(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *kept = NULL;
	GStatBuf st;
	gint64 id = 0;
	gint64 row = 0;

	(void)data;
	if (!itself_assembled(fx, "torrent", &id, &row, &before))
		return;
	g_assert_cmpstr(run(fx, id), ==, "imported");
	assert_itself_imported(fx, id, row, before);
	kept = in_work(fx, row, "mkv");
	g_assert_cmpint(g_stat(kept, &st), ==, 0);
	g_assert_cmpuint(st.st_nlink, ==, 2);
	g_assert_cmpuint((guint64)st.st_ino, ==, library_inode(fx));
	g_assert_cmpstr(q(fx, "SELECT mode FROM import WHERE id = %" G_GINT64_FORMAT, id), ==, "hardlink");
	/* The import done, the work area's name is a leftover of Axis's: the
	 * tidy job lists it, and removes it after the grace time; the library's
	 * file stays. */
	{
		g_autofree gchar *name = g_path_get_basename(kept);
		guint64 inode = library_inode(fx);

		g_assert_true(tidy_lists(fx, name, FALSE));
		g_assert_true(g_file_test(kept, G_FILE_TEST_IS_REGULAR));
		g_assert_false(tidy_lists(fx, name, TRUE));
		g_assert_false(g_file_test(kept, G_FILE_TEST_EXISTS));
		g_assert_cmpuint(library_inode(fx), ==, inode);
	}
}

/* The same with import.take_files "move" (a Usenet download): the file is
 * renamed out of the work area into the library; nothing is left there. */
static void
test_itself_moved(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *kept = NULL;
	gint64 id = 0;
	gint64 row = 0;
	const gchar *inode;

	(void)data;
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_MOVE, &error));
	g_assert_no_error(error);
	if (!itself_assembled(fx, "usenet", &id, &row, &before))
		return;
	g_assert_cmpstr(run(fx, id), ==, "imported");
	assert_itself_imported(fx, id, row, before);
	g_assert_cmpstr(q(fx, "SELECT mode || ' ' || source_state FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND role = 'film'", id), ==, "move moved");
	kept = in_work(fx, row, "mkv");
	g_assert_false(g_file_test(kept, G_FILE_TEST_EXISTS));
	g_assert_cmpuint(work_outputs(fx), ==, 0);
	inode = q(fx, "SELECT placed_inode FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_cmpuint(g_ascii_strtoull(inode, NULL, 10), ==, library_inode(fx));
}

/* A run that died after the checked file got its .mkv name in the work
 * area, before that was recorded (the title still "assembled"): the run
 * taken up again finds that very file under its new name and imports it;
 * nothing is assembled again. */
static void
test_itself_rerun(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *output = NULL;
	g_autofree gchar *named = NULL;
	gint64 id = 0;
	gint64 row = 0;

	(void)data;
	if (!itself_assembled(fx, "torrent", &id, &row, &before))
		return;
	output = in_work(fx, row, "tmp");
	named = in_work(fx, row, "mkv");
	g_assert_cmpint(g_rename(output, named), ==, 0);
	q(fx, "UPDATE import SET state = 'running' WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(run(fx, id), ==, "imported");
	assert_itself_imported(fx, id, row, before);
	g_assert_false(g_file_test(output, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(named, G_FILE_TEST_IS_REGULAR));
}

/* An import the earlier release blocked with disc_place (the download is
 * the disc folder itself), its checked file waiting in the work area: Retry
 * takes that very file from there; nothing is assembled again. */
static void
test_itself_retry_blocked(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *output = NULL;
	g_autofree gchar *earlier = NULL;
	gint64 id = 0;
	gint64 row = 0;

	(void)data;
	if (!itself_assembled(fx, "torrent", &id, &row, &before))
		return;
	/* As the earlier release left it. */
	earlier = g_strconcat(EARLIER_REFUSAL, " The checked file waits in the work area; retry the import to move it.",
		NULL);
	q(fx, "UPDATE import_disc_title SET reason = '%s' WHERE id = %" G_GINT64_FORMAT, EARLIER_REFUSAL, row);
	q(fx, "UPDATE import SET state = 'blocked', reason = 'disc_place', reason_text = '%s', blockers ="
		" jsonb_build_array(jsonb_build_object('c', 'disc_place', 'o', false, 't', '%s')) WHERE id = %" G_GINT64_FORMAT,
		earlier, earlier, id);
	assert_state(fx, id, "blocked/disc_place");
	output = in_work(fx, row, "tmp");
	g_assert_true(g_file_test(output, G_FILE_TEST_IS_REGULAR));
	{
		g_autofree gchar *name = g_path_get_basename(output);

		g_assert_false(tidy_lists(fx, name, TRUE));
		g_assert_true(g_file_test(output, G_FILE_TEST_IS_REGULAR));
	}

	g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "imported");
	assert_itself_imported(fx, id, row, before);
	g_assert_false(g_file_test(output, G_FILE_TEST_EXISTS));
}

/* Read-only storage: the import waits and writes nothing, the checked file
 * not even renamed in the work area; switched off, it is imported.  Then a
 * library folder Axis cannot write (not as root): the title is placed in
 * the work area, the film's file cannot be put in the library, and the
 * checked file stays where it is; once the folder can be written, the run
 * taken up again imports that very file, assembled once. */
static void
test_itself_read_only(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *output = NULL;
	g_autofree gchar *named = NULL;
	g_autofree gchar *folder = NULL;
	gint64 id = 0;
	gint64 row = 0;

	(void)data;
	if (!itself_assembled(fx, "torrent", &id, &row, &before))
		return;
	output = in_work(fx, row, "tmp");
	named = in_work(fx, row, "mkv");
	folder = g_build_filename(fx->downloads, RELEASE, NULL);

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/read_only");
	g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "assembled");
	g_assert_true(g_file_test(output, G_FILE_TEST_IS_REGULAR));
	g_assert_false(g_file_test(named, G_FILE_TEST_EXISTS));
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "0");
	{
		g_autofree gchar *after = tree(folder);

		g_assert_cmpstr(after, ==, before);
	}
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;

	if (geteuid() != 0) {
		g_assert_cmpint(g_chmod(fx->films, 0555), ==, 0);
		g_assert_cmpstr(run(fx, id), !=, "imported");
		g_assert_cmpint(g_chmod(fx->films, 0755), ==, 0);
		g_assert_cmpstr(q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "placed");
		g_assert_false(g_file_test(output, G_FILE_TEST_EXISTS));
		g_assert_true(g_file_test(named, G_FILE_TEST_IS_REGULAR));
		g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "0");
		/* The import's while it is open: the tidy job leaves it. */
		{
			g_autofree gchar *name = g_path_get_basename(named);

			g_assert_false(tidy_lists(fx, name, TRUE));
			g_assert_true(g_file_test(named, G_FILE_TEST_IS_REGULAR));
		}
		{
			g_autofree gchar *after = tree(folder);

			g_assert_cmpstr(after, ==, before);
		}
		if (g_strcmp0(q(fx, "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, id), "blocked") == 0) {
			g_assert_true(axis_import_act(fx->import, id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
			g_assert_no_error(error);
		}
	}
	g_assert_cmpstr(run(fx, id), ==, "imported");
	assert_itself_imported(fx, id, row, before);
}

/* The names of the work area this change adds, and the paths that are
 * one; nothing else is (disc-download-is-the-disc). */
static void
test_itself_names(void)
{
	const gchar *name = NULL;

	g_assert_true(axis_volume_write_work_name_valid("disc-12-1.tmp"));
	g_assert_true(axis_volume_write_work_name_valid("disc-12-1.mkv"));
	g_assert_true(axis_volume_write_work_name_valid("12-1.tmp"));
	g_assert_false(axis_volume_write_work_name_valid("12-1.mkv"));
	g_assert_false(axis_volume_write_work_name_valid("disc-12.mkv"));
	g_assert_false(axis_volume_write_work_name_valid("disc-012-1.mkv"));
	g_assert_false(axis_volume_write_work_name_valid("disc-12-1.mp4"));
	g_assert_false(axis_volume_write_work_name_valid("disc-12-1.mkv/x"));
	g_assert_true(axis_import_disc_work_path(".axis-work/disc-12-1.mkv", &name));
	g_assert_cmpstr(name, ==, "disc-12-1.mkv");
	g_assert_false(axis_import_disc_work_path(".axis-work/disc-12-1.tmp", NULL));
	g_assert_false(axis_import_disc_work_path("disc-12-1.mkv", NULL));
	g_assert_false(axis_import_disc_work_path("Box/disc-12-1.mkv", NULL));
	g_assert_false(axis_import_disc_work_path(".axis-work/x/disc-12-1.mkv", NULL));
	g_assert_false(axis_import_disc_work_path("a/.axis-work/disc-12-1.mkv", NULL));
	g_assert_false(axis_import_disc_work_path(".axis-work/trial-5.mkv", NULL));
	g_assert_false(axis_import_disc_work_path(NULL, NULL));
	g_assert_true(axis_import_disc_work_file(".axis-work", "disc-3-2.mkv"));
	g_assert_false(axis_import_disc_work_file("", "disc-3-2.mkv"));
	g_assert_false(axis_import_disc_work_file(".axis-work", "DVD title 01 from import 3 (assembled by Axis, 4).mkv"));
}

/* A small Matroska file made by ffmpeg at @path (what a title placed earlier
 * would be). */
static void
small_film(const gchar *path)
{
	g_autofree gchar *ffmpeg = g_find_program_in_path("ffmpeg");
	const gchar *argv[] = { ffmpeg, "-nostdin", "-v", "error", "-f", "lavfi", "-i",
		"testsrc2=size=720x576:rate=25:duration=6", "-c:v", "mpeg2video", "-f", "matroska", "-y", path, NULL };
	gint status = 0;

	g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL,
		NULL, NULL, NULL, &status, NULL));
	g_assert_true(g_spawn_check_wait_status(status, NULL));
}

/* A film's choice made again after a title was placed (the import was
 * blocked after it): the title chosen now is the film; the file of the one
 * placed before stays in the download, known by its name as Axis's, and is
 * not taken (before, it was, and the new choice was never assembled). */
static void
test_new_choice_after_placed(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *placed_path = NULL;
	g_autofree gchar *placed_name = NULL;
	g_autofree gchar *folder1 = NULL;
	g_autofree gchar *folder2 = NULL;
	guint one[1] = { 1 };
	GStatBuf st;
	gint64 id;
	gint64 first;

	(void)data;
	only_on_workers(fx);
	{
		g_autofree gchar *ffmpeg = g_find_program_in_path("ffmpeg");

		if (fx->ffprobe[0] == NULL || ffmpeg == NULL) {
			g_test_skip("no ffmpeg here");
			return;
		}
	}
	axis_test_dvd_spec_one(&spec);
	folder1 = fake_disc_at(fx, RELEASE "/Box/Disc 1", &spec);
	folder2 = fake_disc_at(fx, RELEASE "/Box/Disc 2", &spec);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_choose");
	/* Title 1 of Disc 1 was chosen, assembled and placed; the import was
	 * then held (as by a check of the file it found). */
	g_assert_true(axis_import_disc_choose(fx->import, id, "Box/Disc 1", one, 1, "root", &error));
	g_assert_no_error(error);
	first = disc_row(fx, id);
	placed_name = axis_import_disc_file_name(id, 1, first, 0);
	placed_path = g_build_filename(fx->downloads, RELEASE, "Box", placed_name, NULL);
	small_film(placed_path);
	g_assert_cmpint(g_stat(placed_path, &st), ==, 0);
	q(fx, "UPDATE import_disc_title SET state = 'placed', placed_name = 'Box/%s', placed_inode = %" G_GUINT64_FORMAT
		" WHERE id = %" G_GINT64_FORMAT, placed_name, (guint64)st.st_ino, first);
	q(fx, "UPDATE import SET state = 'blocked', reason = 'held' WHERE id = %" G_GINT64_FORMAT, id);

	/* Disc 2's title 1 now. */
	g_assert_true(axis_import_disc_choose(fx->import, id, "Box/Disc 2", one, 1, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(q(fx, "SELECT string_agg(folder || ' ' || title || ' ' || state, ', ') FROM import_disc_title"
		" WHERE import_id = %" G_GINT64_FORMAT, id), ==, "Box/Disc 2 1 wanted");
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	g_assert_cmpstr(q(fx, "SELECT reasons->0->>'c' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path = 'Box/%s'", id, placed_name), ==, "disc_assembled_other");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file"), ==, "0");
	g_assert_true(g_file_test(placed_path, G_FILE_TEST_EXISTS));
}

/* More disc folders than are read: the import is blocked as "too many disc
 * folders", with the number, and no VOB of any of them is a film of its own
 * (before, from the seventeenth on, their VOBs were candidates). */
static void
test_too_many_discs(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	gint64 id;
	guint i;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	for (i = 1; i <= AXIS_IMPORT_DISC_CAP + 1; i++) {
		g_autofree gchar *where = g_strdup_printf("%s/Disc %02u/VIDEO_TS", RELEASE, i);
		g_autofree gchar *folder = fake_disc_at(fx, where, &spec);

		(void)folder;
	}
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_too_many");
	assert_contains(reason_text(fx, id), "the download holds 17 DVD disc folders, and Axis reads at most 16");
	/* (No disc's blocker is one "Import anyway" passes.) */
	g_assert_cmpstr(q(fx, "SELECT blockers->0->>'c' || ' ' || (blockers->0->>'o') FROM import WHERE id = %"
		G_GINT64_FORMAT, id), ==, "disc_too_many false");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%.VOB' AND (reasons->0->>'c') IS DISTINCT FROM 'disc'", id), ==, "0");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%Disc 17%%.VOB'", id), ==, "2");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM import_disc_title"), ==, "0");
}

/* A disc folder with only VIDEO_TS.BUP (its information file lost) is a
 * disc all the same, as libdvdread reads it. */
static void
test_backup_only(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *ifo = NULL;
	gint64 id;

	(void)data;
	only_on_workers(fx);
	axis_test_dvd_spec_one(&spec);
	folder = fake_disc(fx, RELEASE, &spec);
	ifo = g_build_filename(folder, "VIDEO_TS.IFO", NULL);
	g_assert_cmpint(g_unlink(ifo), ==, 0);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	g_assert_cmpstr(q(fx, "SELECT reasons->0->>'c' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%VTS_01_1.VOB'", id), ==, "disc");
}

/* A title whose information files the job's reader would refuse (here a
 * chapter at or past the title's end: it claims less time than its first
 * cell takes) is refused when the disc is read, not picked and handed to a
 * job that fails for good. */
static void
test_unplannable_title(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	gint64 id;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	spec.titles[0].claimed_ms = 2000;
	folder = fake_disc(fx, RELEASE, &spec);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_title_refused");
	assert_contains(reason_text(fx, id), "cannot assemble from: its length, chapters or cells are out of range");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM import_disc_title"), ==, "0");
}

/* ── The download's folder after the import ─────────────────────── */

/* Removes a folder of the test's own, with what is in it. */
static void
remove_tree(const gchar *path)
{
	GDir *dir = g_dir_open(path, 0, NULL);
	const gchar *name;

	g_assert_nonnull(dir);
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *child = g_build_filename(path, name, NULL);

		if (g_file_test(child, G_FILE_TEST_IS_DIR) && !g_file_test(child, G_FILE_TEST_IS_SYMLINK))
			remove_tree(child);
		else
			g_assert_cmpint(g_unlink(child), ==, 0);
	}
	g_dir_close(dir);
	g_assert_cmpint(g_rmdir(path), ==, 0);
}

/* The folder step of the hourly cleanup, for import @id, as it runs for a
 * Usenet download once its client removed the job (SABnzbd keeps a
 * completed job's folder): the client keeps Axis's category in
 * /data/downloads, which its path mapping puts at the volume's downloads
 * folder.  What became of
 * the download's folder: "state: text". */
static const gchar *
folder_removal(
	Fixture *fx,
	gint64   id
){
	g_autoptr(GError) error = NULL;
	AxisImportCleanupReport report;

	if (g_strcmp0(q(fx, "SELECT count(*) FROM download_path_map WHERE client_id = %" G_GINT64_FORMAT, fx->client_id),
	        "0") == 0) {
		g_assert_true(axis_downloads_add_path_map(fx->dl, fx->client_id, "/data/downloads", fx->volume_id, "downloads",
			&error));
		g_assert_no_error(error);
	}
	axis_test_download_fake_set_category_dir(fx->fake, "/data/downloads");
	q(fx, "UPDATE import SET client_removal = 'done', client_removal_text = NULL, folder_removal = 'pending',"
		" folder_removal_text = NULL WHERE id = %" G_GINT64_FORMAT, id);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run_cleanup(fx->import, id, &report, &error));
	g_assert_no_error(error);
	return q(fx, "SELECT folder_removal || ': ' || coalesce(folder_removal_text, '') FROM import WHERE id = %"
		G_GINT64_FORMAT, id);
}

static void
assert_folder_left(
	const gchar *said,
	const gchar *words
){
	if (!g_str_has_prefix(said, "left: "))
		g_error("expected the folder left, got: %s", said);
	g_test_message("%s", said);
	assert_contains(said, words);
}

static void
assert_folder_done(const gchar *said)
{
	if (!g_str_has_prefix(said, "done: "))
		g_error("expected the folder deleted, got: %s", said);
}

/* The download is the disc folder itself, imported by a move (a Usenet
 * download): the film's file came from the work area, and nothing of the
 * import was ever in the download.  The folder step deletes the download's
 * folder, with the disc's VOBs, which are as large as a film's part (before,
 * it was left: "it holds VTS_01_1.VOB ..., a video the import looked at and
 * did not take"); the library's file stays. */
static void
test_itself_folder_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, NULL);
	const gchar *said;
	guint64 inode;
	gint64 id = 0;
	gint64 row = 0;

	(void)data;
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_MOVE, &error));
	g_assert_no_error(error);
	if (!itself_assembled(fx, "usenet", &id, &row, &before))
		return;
	g_assert_cmpstr(run(fx, id), ==, "imported");
	assert_itself_imported(fx, id, row, before);
	inode = library_inode(fx);
	said = folder_removal(fx, id);
	assert_folder_done(said);
	assert_contains(said, "Its folder at the client (/data/downloads/" RELEASE ") was deleted");
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(fx->downloads, G_FILE_TEST_IS_DIR));
	g_assert_cmpuint(library_inode(fx), ==, inode);
}

/* The same, imported by a hardlink: the folder is told as the one imported
 * from by the disc's own files, at their places with their inodes, since
 * the film's file was never in it (before, it was left: "the file Axis
 * imported from it is not in it any more"). */
static void
test_itself_folder_hardlink(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *before = NULL;
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, NULL);
	gint64 id = 0;
	gint64 row = 0;

	(void)data;
	if (!itself_assembled(fx, "usenet", &id, &row, &before))
		return;
	g_assert_cmpstr(run(fx, id), ==, "imported");
	assert_itself_imported(fx, id, row, before);
	g_assert_cmpstr(q(fx, "SELECT mode FROM import WHERE id = %" G_GINT64_FORMAT, id), ==, "hardlink");
	assert_folder_done(folder_removal(fx, id));
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	(void)library_inode(fx);
}

/* What keeps the disc folder that is the download itself: its title not
 * placed (here failed after the import), then a second title chosen from
 * it that was not taken.  The folder and the disc stay as they were, the
 * import saying why in words of a disc, not of "a video the import looked
 * at"; once every title chosen from it is placed and taken, it goes. */
static void
test_itself_folder_title_not_placed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, NULL);
	const gchar *said;
	gint64 id = 0;
	gint64 row = 0;

	(void)data;
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_MOVE, &error));
	g_assert_no_error(error);
	if (!itself_assembled(fx, "usenet", &id, &row, &before))
		return;
	g_assert_cmpstr(run(fx, id), ==, "imported");
	assert_itself_imported(fx, id, row, before);

	/* Its title not placed. */
	q(fx, "UPDATE import_disc_title SET state = 'failed' WHERE id = %" G_GINT64_FORMAT, row);
	said = folder_removal(fx, id);
	assert_folder_left(said, "Its folder was left where it is: it holds VTS_01_");
	assert_folder_left(said, "part of the DVD disc folder that is the download itself, and the import took no title "
		"from that disc");
	g_assert_null(strstr(said, "looked at and did not take"));
	{
		g_autofree gchar *after = tree(folder);

		g_assert_cmpstr(after, ==, before);
	}

	/* Placed and taken, and a second title chosen from it that was not. */
	q(fx, "UPDATE import_disc_title SET state = 'placed' WHERE id = %" G_GINT64_FORMAT, row);
	q(fx, "INSERT INTO import_disc_title (import_id, folder, title, chosen_by, state, reason) VALUES (%" G_GINT64_FORMAT
		", '', 2, 'root', 'failed', 'Failed check 2.')", id);
	said = folder_removal(fx, id);
	assert_folder_left(said, "part of the DVD disc folder that is the download itself, and the import did not take "
		"every title chosen from that disc");
	{
		g_autofree gchar *after = tree(folder);

		g_assert_cmpstr(after, ==, before);
	}

	/* Every title chosen from it placed and taken: it goes. */
	q(fx, "DELETE FROM import_disc_title WHERE import_id = %" G_GINT64_FORMAT " AND title = 2", id);
	assert_folder_done(folder_removal(fx, id));
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
}

/* The title of the disc folder already made in the download, assembled here
 * and imported by a move, the download a Usenet one: *@import_id.  @choose:
 * the disc folder a person chooses (when several are in it), or %NULL. */
static gboolean
moved_from(
	Fixture     *fx,
	const gchar *choose,
	gint64      *import_id
){
	g_autoptr(GError) error = NULL;
	gint64 row;

	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_MOVE, &error));
	g_assert_no_error(error);
	*import_id = open_import_as(fx, add_film(fx, "107"), RELEASE, "usenet");
	if (choose != NULL) {
		guint one[1] = { 1 };

		g_assert_cmpstr(run(fx, *import_id), ==, "blocked");
		assert_state(fx, *import_id, "blocked/disc_choose");
		g_assert_true(axis_import_disc_choose(fx->import, *import_id, choose, one, 1, "root", &error));
		g_assert_no_error(error);
	}
	g_assert_cmpstr(run(fx, *import_id), ==, "waiting");
	row = disc_row(fx, *import_id);
	g_assert_true(axis_import_disc_run_here(fx->import, row, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, *import_id), ==, "imported");
	/* The title's file, beside the disc folder, was moved into the library. */
	g_assert_cmpstr(q(fx, "SELECT f.source_state FROM import_file f JOIN import_disc_title t ON t.import_id ="
		" f.import_id AND t.placed_name = f.path WHERE f.import_id = %" G_GINT64_FORMAT " AND f.role = 'film'"
		" AND f.accepted AND t.state = 'placed'", *import_id), ==, "moved");
	return TRUE;
}

/* A disc folder inside the download (Hearth.../VIDEO_TS, an empty AUDIO_TS
 * beside it, as a DVD has), imported by a move: the folder step deletes the
 * download's folder with the disc folder (before, the disc's VOBs kept it). */
static void
test_disc_folder_removed(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *disc = NULL;
	g_autofree gchar *audio = g_build_filename(fx->downloads, RELEASE, "AUDIO_TS", NULL);
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, NULL);
	gint64 id = 0;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	disc = real_disc(fx, RELEASE, &spec);
	if (disc == NULL)
		return;
	axis_test_storage_mkdir(audio);
	if (!moved_from(fx, NULL, &id))
		return;
	g_assert_cmpstr(q(fx, "SELECT folder FROM import_disc_title WHERE import_id = %" G_GINT64_FORMAT, id), ==,
		"VIDEO_TS");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path IN"
		" ('VIDEO_TS/VTS_01_1.VOB', 'VIDEO_TS/VTS_01_2.VOB') AND NOT accepted AND reasons @> '[{\"c\": \"disc\"}]'",
		id), ==, "2");
	/* The disc's reason names the disc folder. */
	assert_contains(q(fx, "SELECT reasons->0->>'t' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path = 'VIDEO_TS/VTS_01_1.VOB'", id), "Part of the DVD disc folder VIDEO_TS: the film's file is "
		"assembled from the disc's title");
	assert_folder_done(folder_removal(fx, id));
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
		" WHERE lf.rel_path LIKE 'Hearth (1995)%%.mkv' AND mf.quality = 'dvd'"), ==, "1");
}

/* Two disc folders (Box/Disc 1, Box/Disc 2), a title of Disc 1 imported by a
 * move: Disc 2, from which no title was taken, keeps the folder, named; once
 * it is gone, Disc 1's files go with the folder. */
static void
test_disc_folder_second_disc(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, NULL);
	g_autofree gchar *second = g_build_filename(fx->downloads, RELEASE, "Box", "Disc 2", NULL);
	const gchar *said;
	gint64 id = 0;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	if (!real_disc_at(fx, "Box/Disc 1", &spec) || !real_disc_at(fx, "Box/Disc 2", &spec))
		return;
	if (!moved_from(fx, "Box/Disc 1", &id))
		return;
	said = folder_removal(fx, id);
	assert_folder_left(said, "it holds Box/Disc 2/VTS_01_");
	assert_folder_left(said, "part of the DVD disc folder Box/Disc 2, and the import took no title from that disc, "
		"which may be another film's or a second feature");
	g_assert_true(g_file_test(second, G_FILE_TEST_IS_DIR));

	remove_tree(second);
	assert_folder_done(folder_removal(fx, id));
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
}

/* Writes @size zero bytes at @path, its folder made. */
static void
zeros_at(
	const gchar *path,
	gsize        size
){
	g_autofree gchar *dir = g_path_get_dirname(path);
	g_autofree gchar *zeros = g_malloc0(size);

	axis_test_storage_mkdir(dir);
	g_assert_true(g_file_set_contents(path, zeros, (gssize)size, NULL));
}

/* A Blu-ray disc folder and a disc image beside the DVD whose title was
 * imported by a move: each keeps the folder, named as what it is (both are
 * a disc's files by the import's reasons, never assembled); with both gone,
 * the DVD's files go with the folder. */
static void
test_disc_folder_other_discs(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *disc = NULL;
	g_autofree gchar *folder = g_build_filename(fx->downloads, RELEASE, NULL);
	g_autofree gchar *bluray = g_build_filename(folder, "Hearth.1995.BDMV", NULL);
	g_autofree gchar *index = g_build_filename(bluray, "BDMV", "index.bdmv", NULL);
	g_autofree gchar *stream = g_build_filename(bluray, "BDMV", "STREAM", "00001.m2ts", NULL);
	g_autofree gchar *image = g_build_filename(folder, "Hearth.1995.Extras.iso", NULL);
	gsize size = 0;
	guint i;
	gint64 id = 0;

	(void)data;
	axis_test_dvd_spec_one(&spec);
	disc = real_disc(fx, RELEASE, &spec);
	if (disc == NULL)
		return;
	/* As large as the disc's VOBs together, so of feature size beside the
	 * film's file assembled from them. */
	for (i = 1; i <= 2; i++) {
		g_autofree gchar *name = g_strdup_printf("VTS_01_%u.VOB", i);
		g_autofree gchar *vob = g_build_filename(disc, name, NULL);
		GStatBuf st;

		g_assert_cmpint(g_stat(vob, &st), ==, 0);
		size += (gsize)st.st_size;
	}
	axis_test_storage_mkdir(bluray);
	zeros_at(index, 64);
	zeros_at(stream, size);
	zeros_at(image, size);
	if (!moved_from(fx, NULL, &id))
		return;
	g_assert_cmpstr(q(fx, "SELECT string_agg(reasons->0->>'c', ',' ORDER BY path) FROM import_file WHERE import_id = %"
		G_GINT64_FORMAT " AND (path LIKE '%%.m2ts' OR path LIKE '%%.iso')", id), ==, "disc,disc");
	/* The survey stops at the first such file it finds, in the folder's
	 * order: each is named in turn. */
	for (i = 0; i < 2; i++) {
		const gchar *said = folder_removal(fx, id);

		if (strstr(said, "00001.m2ts") != NULL) {
			assert_folder_left(said, "it holds Hearth.1995.BDMV/BDMV/STREAM/00001.m2ts (");
			assert_folder_left(said, "part of a Blu-ray disc folder, which Axis does not import and which may be a "
				"film of its own");
			remove_tree(bluray);
		} else {
			assert_folder_left(said, "it holds Hearth.1995.Extras.iso (");
			assert_folder_left(said, "a disc image, which Axis does not import and which may be a film of its own");
			g_assert_cmpint(g_unlink(image), ==, 0);
		}
		g_assert_true(g_file_test(disc, G_FILE_TEST_IS_DIR));
	}
	g_assert_false(g_file_test(bluray, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(image, G_FILE_TEST_EXISTS));
	assert_folder_done(folder_removal(fx, id));
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
}

/* The reason of a disc's file says where the disc folder is in a sentence,
 * also when the download is the disc folder itself. */
static void
test_itself_reason(Fixture *fx, gconstpointer data)
{
	AxisTestDvdSpec spec;
	g_autofree gchar *folder = NULL;
	gint64 id;

	(void)data;
	only_on_workers(fx);
	axis_test_dvd_spec_one(&spec);
	folder = fake_disc_at(fx, RELEASE, &spec);
	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	g_assert_cmpstr(q(fx, "SELECT reasons->0->>'t' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path = 'VTS_01_1.VOB'", id), ==, "Part of the download, which is a DVD disc folder: the film's file is "
		"assembled from the disc's title, not taken from this file.");
}

int
main(
	int    argc,
	char **argv
){
	gint status;

	g_test_init(&argc, &argv, NULL);
	/* The assemblies' ffmpeg and ffprobe sandboxed, enforced where this
	 * machine can, as its workers' are. */
	axis_test_sandbox_enforce();
#define ADD(path, func) AXIS_TEST_ADD_DB_CASE(path, Fixture, NULL, func)
	ADD("/import-disc/decide/one-title-no-worker", test_one_title_no_worker);
	ADD("/import-disc/decide/several-then-chosen", test_several_then_chosen);
	ADD("/import-disc/decide/none-fits", test_none_fits);
	ADD("/import-disc/decide/one-of-several-fits", test_one_of_several_fits);
	ADD("/import-disc/decide/multi-angle-refused", test_multi_angle_refused);
	ADD("/import-disc/decide/vob-chosen-refused", test_vob_chosen_refused);
	ADD("/import-disc/decide/bluray-and-image", test_bluray_and_image);
	g_test_add_func("/import-disc/decide/series", test_series_decision);
	ADD("/import-disc/assemble/here", test_assemble_here);
	ADD("/import-disc/assemble/worker-first-then-here", test_worker_first_then_here);
	ADD("/import-disc/assemble/failed-check", test_assemble_failed_check);
	ADD("/import-disc/assemble/protected", test_protected);
	ADD("/import-disc/assemble/on-worker", test_assemble_on_worker);
	ADD("/import-disc/worker/no-capable-worker", test_no_capable_worker);
	ADD("/import-disc/worker/word-not-taken", test_worker_word_not_taken);
	ADD("/import-disc/worker/decode-where-checks-are", test_decode_where_checks_are);
	ADD("/import-disc/worker/decode-equal-timestamps", test_decode_equal_timestamps);
	ADD("/import-disc/assemble/here-clock-restart", test_assemble_here_clock_restart);
	ADD("/import-disc/worker/dismiss-stops", test_dismiss_stops);
	ADD("/import-disc/worker/dismiss-stops-check", test_dismiss_stops_check);
	ADD("/import-disc/worker/claimed-again", test_claimed_again);
	ADD("/import-disc/assemble/names", test_names);
	ADD("/import-disc/assemble/place-fails-keeps", test_place_fails_keeps);
	ADD("/import-disc/decide/new-choice-after-placed", test_new_choice_after_placed);
	ADD("/import-disc/decide/too-many-discs", test_too_many_discs);
	ADD("/import-disc/decide/backup-only", test_backup_only);
	ADD("/import-disc/decide/unplannable-title", test_unplannable_title);
	g_test_add_func("/import-disc/itself/names", test_itself_names);
	ADD("/import-disc/itself/imported", test_itself);
	ADD("/import-disc/itself/moved", test_itself_moved);
	ADD("/import-disc/itself/rerun", test_itself_rerun);
	ADD("/import-disc/itself/retry-blocked", test_itself_retry_blocked);
	ADD("/import-disc/itself/read-only", test_itself_read_only);
	ADD("/import-disc/itself/reason", test_itself_reason);
	ADD("/import-disc/folder/itself-removed", test_itself_folder_removed);
	ADD("/import-disc/folder/itself-hardlink", test_itself_folder_hardlink);
	ADD("/import-disc/folder/itself-title-not-placed", test_itself_folder_title_not_placed);
	ADD("/import-disc/folder/disc-removed", test_disc_folder_removed);
	ADD("/import-disc/folder/second-disc", test_disc_folder_second_disc);
	ADD("/import-disc/folder/other-discs", test_disc_folder_other_discs);
#undef ADD
	status = g_test_run();
	axis_test_worker_cleanup();
	return status;
}
