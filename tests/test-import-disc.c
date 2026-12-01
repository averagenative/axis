/*
 * test-import-disc.c - a download that is a DVD disc folder, imported as one
 * film (dvd-disc-folders): its title chosen by the runtime or by a person,
 * assembled on this server or on a worker, checked, and imported as DVD;
 * and what is refused (an encrypted disc, a multi-angle title, a Blu-ray
 * folder, a disc image, a disc's VOB chosen as the film, a check that
 * fails)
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
#include "library/axis-library-kind.h"
#include "meta/axis-meta.h"
#include "modules/movies/axis-movies.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality-store.h"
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
	/* Best available: a DVD is one of its qualities (the default profile here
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

/* A completed torrent of @release at downloads/@release, for @movie, and its
 * import requested: the import's id. */
static gint64
open_import(
	Fixture     *fx,
	gint64       movie,
	const gchar *release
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
		" completed_at) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'ref-%s', 'torrent', 'file', '%s', %s, '%s',"
		" 'movies', 'completed', 1000, 1000, '/data/%s', %" G_GINT64_FORMAT ", '%s', now(), now()) RETURNING id",
		fx->client_id, release, release, title, release, rel, fx->volume_id, rel);
	id = g_ascii_strtoll(download, NULL, 10);
	grab = q(fx, "INSERT INTO movie_grab (movie_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", '%s', 'torrent', lower('1:0:%s'), %" G_GINT64_FORMAT ", now(),"
		" now()) RETURNING id", movie, release, release, id);
	g_assert_nonnull(grab);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_true(axis_import_request(fx->import, conn, AXIS_MOVIES_MODULE_ID, id, &import_id, &created, &error));
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_no_error(error);
	return import_id;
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
 * import decides on.  Written at downloads/@release/VIDEO_TS. */
static gchar *
fake_disc(
	Fixture               *fx,
	const gchar           *release,
	const AxisTestDvdSpec *spec
){
	g_autofree gchar *folder = g_build_filename(fx->downloads, release, "VIDEO_TS", NULL);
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
	axis_test_dvd_spec_one(&spec);
	folder = fake_disc(fx, RELEASE, &spec);
	movie = add_film(fx, "107");
	id = open_import(fx, movie, RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	text = reason_text(fx, id);
	assert_contains(text, "no worker can read the disk this download is on (Disk one)");
	assert_contains(text, "assemble it on this server");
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

/* The daemon-allowed way, whole: no worker; a person asks for this server;
 * the title is assembled, measured, judged by its six checks and moved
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
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	assert_state(fx, id, "blocked/disc_no_worker");
	g_assert_true(axis_import_disc_here(fx->import, id, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_assembling");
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
	g_assert_cmpstr(q(fx, "SELECT state || ' ' || placed_name FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row),
		==, "placed DVD title 01 (assembled by Axis).mkv");
	/* Imported as DVD, from the assembled file. */
	{
		const gchar *quality = q(fx, "SELECT quality FROM import WHERE id = %" G_GINT64_FORMAT, id);
		const gchar *quality_text = q(fx, "SELECT quality_text FROM import WHERE id = %" G_GINT64_FORMAT, id);

		g_assert_cmpstr(quality, ==, "dvd");
		assert_contains(quality_text, "the source from the DVD it was assembled from");
	}
	g_assert_cmpstr(q(fx, "SELECT path FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND role = 'film'"
		" AND accepted", id), ==, "DVD title 01 (assembled by Axis).mkv");
	g_assert_cmpstr(q(fx, "SELECT count(*) FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
		" WHERE lf.rel_path LIKE 'Hearth (1995)%%.mkv' AND mf.quality = 'dvd'"), ==, "1");
	/* The disc folder untouched; the assembled file beside it, a hardlink of
	 * the library's; nothing left in the work area. */
	after = tree(folder);
	g_assert_cmpstr(after, ==, before);
	assembled = g_build_filename(fx->downloads, RELEASE, "DVD title 01 (assembled by Axis).mkv", NULL);
	g_assert_cmpint(g_stat(assembled, &st), ==, 0);
	g_assert_cmpuint(st.st_nlink, ==, 2);
	g_assert_cmpuint(work_outputs(fx), ==, 0);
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
	g_assert_cmpstr(run(fx, id), ==, "blocked");
	g_assert_true(axis_import_disc_here(fx->import, id, "root", &error));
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
		g_autofree gchar *beside = g_build_filename(fx->downloads, RELEASE, "DVD title 01 (assembled by Axis).mkv",
			NULL);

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

	id = open_import(fx, add_film(fx, "107"), RELEASE);
	g_assert_cmpstr(run(fx, id), ==, "waiting");
	assert_state(fx, id, "waiting/disc_assembling");
	row = disc_row(fx, id);
	g_assert_cmpstr(q(fx, "SELECT where_run FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row), ==, "worker");
	deadline = g_get_monotonic_time() + 180 * G_USEC_PER_SEC;
	for (;;) {
		const gchar *state = q(fx, "SELECT state FROM import_disc_title WHERE id = %" G_GINT64_FORMAT, row);

		if (g_strcmp0(state, "assembled") == 0)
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
	g_assert_cmpstr(run(fx, id), ==, "imported");
	g_assert_cmpstr(q(fx, "SELECT quality FROM import WHERE id = %" G_GINT64_FORMAT, id), ==, "dvd");
	g_assert_cmpuint(work_outputs(fx), ==, 0);
	axis_test_worker_signal(w, SIGTERM);
	g_assert_true(axis_test_worker_wait_exit(w, AXIS_TEST_WAIT_MS));
	axis_test_worker_free(w);
	axis_test_daemon_free(d);
	axis_secret_free(token);
}

int
main(
	int    argc,
	char **argv
){
	gint status;

	g_test_init(&argc, &argv, NULL);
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
	ADD("/import-disc/assemble/failed-check", test_assemble_failed_check);
	ADD("/import-disc/assemble/protected", test_protected);
	ADD("/import-disc/assemble/on-worker", test_assemble_on_worker);
#undef ADD
	status = g_test_run();
	axis_test_worker_cleanup();
	return status;
}
