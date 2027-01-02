/*
 * test-tv.c - the TV module against the metadata test provider, the fake
 * Prowlarr and the fixture download client together, on a real database
 * and a real volume, with real jobs and real imports
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The series is Harbour Lights (tests/fixtures/meta, 202): specials, two
 * seasons, a two-part episode aired on one day, an episode that airs next
 * week, one with no air date.  The module's clock stands at 2026-11-14
 * 12:00 UTC.
 *
 * Tasks of add-tv-module:
 *   6.1 end to end: added, an aired episode found, grabbed, followed,
 *       imported and named; a season pack fills a season
 *   6.2 the monitoring choices on add; a new episode from a refresh takes
 *       its season's monitoring; specials unmonitored; renumbered episodes
 *       keep their rows; episodes known by their place
 *   6.3 a pack only when it fits; the fallback to episodes; a double
 *       episode satisfies both
 *   6.4 numbered beyond the series' data: rejected and counted; absolute
 *       only: rejected; another series (or one of the same name) never
 *       grabbed; the identifier the indexer states settles a name two
 *       series fit, or rules the release out (match-by-stated-identifier)
 *   6.5 overlapping releases: one grab; two searches at once: one grab
 *   6.6 not searched before air date plus delay; no air date: never
 *       automatically
 *   6.7 the import, file by file: each file to its episodes, an extra
 *       wanted episode imported, unmatched files left, an upgrade of one
 *       episode leaves the others; a failure on one file (partly imported,
 *       retried), a run that dies (each file once); Usenet removed only
 *       when every wanted file is in; a blocked download does not hold up
 *       another of the series
 *   6.8 the names (the name builder's own cases are in test-import-name)
 *   3.4 the scheduler: recent first, the backlog, pacing, the caps; a
 *       failed grab blocklisted and sought again
 *   6.10 (half) every action in the series' history with the user
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-sandbox.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-plugin.h"
#include "axis-test-download.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-meta-fixture.h"
#include "axis-test-newznab.h"
#include "axis-test-prowlarr.h"
#include "axis-test-storage.h"
#include "axis-test-strand.h"
#include "core/axis-data-dir.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "import/axis-import-private.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-newznab.h"
#include "indexer/axis-indexer-prowlarr.h"
#include "jobs/axis-job-queue.h"
#include "jobs/axis-job-registry.h"
#include "meta/axis-meta.h"
#include "modules/tv/axis-tv.h"
#include "plugin/axis-plugin-requests.h"
#include "modules/tv/axis-tv-private.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality-store.h"

#define KEY      "prowlarr-key-for-series-5e2a9c13"
/* add-indexer-newznab: a native Newznab indexer, and no Prowlarr. */
#define NATIVE_ONLY 1
#define NZB_KEY  "nzb-key-for-series-0d7b2e44"
#define PASSWORD AXIS_TEST_DOWNLOAD_PASSWORD
#define TOOL     "tests/fixtures/import/fake-ffprobe.sh"

#define EPISODE_LINE "AXISFAKE duration=2700 width=1920 height=1080 vcodec=h264 acodec=eac3 channels=6"
#define SAMPLE_LINE  "AXISFAKE duration=50 width=1920 height=1080 vcodec=h264"

/* 2026-11-14 12:00:00 UTC. */
#define NOW_US ((gint64)1794657600 * G_USEC_PER_SEC)
#define HOUR_US ((gint64)3600 * G_USEC_PER_SEC)

#define SERIES_FOLDER "Harbour Lights (2024) {tvdb-360002}"

typedef struct _Fixture Fixture;

/* The import's test hook: @verdict at the @nth (1-based; 0: every) step
 * named @at, of a file whose path holds @path_has (when set). */
typedef struct
{
	Fixture               *fx;
	const gchar           *at;
	const gchar           *path_has;
	AxisImportHookVerdict  verdict;
	guint                  nth;
	guint                  seen;
	guint                  fired;
	/* (nullable) Done when it fires, before the run goes on. */
	void                 (*then)(Fixture *fx, gpointer data);
	gpointer               then_data;
} Hook;

struct _Fixture
{
	AxisTestLibrary      *t;
	gchar                *disk;
	gint64                volume_id;
	gint64                root_id;
	gint64                films_root;
	gint64                downloads_root;
	gchar                *shows;
	gchar                *downloads;
	AxisDataDir          *data;
	AxisSettings         *settings;
	AxisTestMetaFixture  *fa;
	AxisMeta             *meta;
	AxisTestProwlarr     *prowlarr;
	AxisTestNewznab      *nzb;
	AxisIndexers         *indexers;
	gint64                source_id;
	AxisTestDownloadFake *fake;
	AxisDownloads        *dl;
	gint64                client_id;
	AxisQualityStore     *quality;
	AxisProbe            *probe;
	AxisImport           *import;
	AxisTv               *tv;
	gchar                *tool[3];
	Hook                  hook;
	AxisJobRegistry      *registry;
	AxisJobQueue         *queue;
};

/* ── Setting up ─────────────────────────────────────────────────── */

static void
set_route(
	Fixture     *fx,
	const gchar *path,
	const gchar *json
){
	g_autoptr(GBytes) body = g_bytes_new(json, strlen(json));

	axis_test_plex_route_full(fx->fa->api, path, 200, "application/json", body, NULL);
}

static AxisImportHookVerdict hook_fn(const gchar *step, gint64 import_id, gint64 file_id, gpointer data);

#define SEARCH_SERIES "{\"results\":[{\"id\":\"202\",\"kind\":\"series\",\"title\":\"Harbour Lights\",\"year\":2024," \
	"\"ids\":{\"tvdb\":\"360002\"}},{\"id\":\"201\",\"kind\":\"series\",\"title\":\"Fixture Street\",\"year\":2021," \
	"\"ids\":{\"tvdb\":\"350001\"}}]}"

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *base = NULL;
	AxisMetaTuning meta_tuning;
	AxisIndexerTuning indexer_tuning;
	AxisDownloadTuning download_tuning;
	AxisIndexerSourceSpec source;
	AxisDownloadClientSpec client;
	AxisProbeTuning probe_tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "series", AXIS_MEDIA_TV);
	fx->films_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "films", AXIS_MEDIA_MOVIES);
	fx->downloads_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "downloads", AXIS_MEDIA_DOWNLOADS);
	fx->shows = g_build_filename(fx->disk, "series", NULL);
	fx->downloads = g_build_filename(fx->disk, "downloads", NULL);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	/* Writing is allowed in these tests (the default is read-only). */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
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
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_newznab_kind(), &error));
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_prowlarr_kind(), &error));
	memset(&indexer_tuning, 0, sizeof(indexer_tuning));
	indexer_tuning.request_timeout_ms = 3000;
	indexer_tuning.wait_ms = 5000;
	axis_indexers_set_tuning(fx->indexers, &indexer_tuning);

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
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_TV_MODULE_ID, axis_tv_get_module()->settings, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	/* These tests are of the quality profiles' upgrade rules: Better releases lets
	 * the profiles decide (brought-over-not-kept tests its default, never, by
	 * itself). */
	g_assert_true(axis_settings_set(fx->settings, "quality.upgrades", "profile", &error));
	g_assert_true(axis_settings_set(fx->settings, "metadata.fixture_key", AXIS_TEST_META_KEY, &error));
	g_assert_no_error(error);

	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->tool[0] = g_strdup("/bin/sh");
	fx->tool[1] = g_canonicalize_filename(TOOL, NULL);
	fx->tool[2] = NULL;
	memset(&probe_tuning, 0, sizeof(probe_tuning));
	probe_tuning.tool_command = (const gchar *const *)fx->tool;
	axis_probe_set_tuning(fx->probe, &probe_tuning);
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->dl, fx->probe);
	fx->hook.fx = fx;
	axis_import_set_hook(fx->import, hook_fn, &fx->hook);

	fx->tv = axis_tv_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->dl, fx->t->storage, fx->quality);
	axis_tv_set_import(fx->tv, fx->import);
	axis_tv_set_clock(fx->tv, NOW_US);

	/* The standard titles, Harbour Lights, and a search for series that
	 * finds it and Fixture Street (the fake answers with the route added
	 * last). */
	axis_test_meta_fixture_standard(fx->fa);
	axis_test_plex_route_file(fx->fa->api, "/title/series/202", -1, "tests/fixtures/meta/title-series-202.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/0", -1, "tests/fixtures/meta/season-202-0.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/1", -1, "tests/fixtures/meta/season-202-1.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/2", -1, "tests/fixtures/meta/season-202-2.json");
	set_route(fx, "/search/series", SEARCH_SERIES);

	fx->prowlarr = axis_test_prowlarr_new(KEY, "");
	if (GPOINTER_TO_UINT(data) == NATIVE_ONLY) {
		fx->nzb = axis_test_newznab_new(NZB_KEY, FALSE, "");
		base = axis_test_newznab_base(fx->nzb);
		memset(&source, 0, sizeof(source));
		source.name = "NewsOwl";
		source.kind = AXIS_INDEXER_NEWZNAB_NAME;
		source.address = base;
		source.enabled = TRUE;
		source.secret = NZB_KEY;
	} else {
		base = axis_test_prowlarr_base(fx->prowlarr);
		memset(&source, 0, sizeof(source));
		source.name = "Prowlarr";
		source.kind = AXIS_INDEXER_PROWLARR_NAME;
		source.address = base;
		source.enabled = TRUE;
		source.secret = KEY;
	}
	g_assert_true(axis_indexers_save_source(fx->indexers, 0, &source, &fx->source_id, &error));
	g_assert_no_error(error);
	g_clear_pointer(&base, g_free);

	fx->fake = axis_test_download_fake_new(PASSWORD);
	/* As Deluge and qBittorrent do: a removal of a torrent the client does
	 * not have says so (a torrent's client lets go of it before its files are
	 * moved, and is asked until it says it no longer has it). */
	axis_test_download_fake_say_gone(fx->fake, TRUE);
	base = axis_test_download_fake_base(fx->fake);
	memset(&client, 0, sizeof(client));
	client.name = "Usenet";
	client.kind = "fixturenzb";
	client.address = base;
	client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client.enabled = TRUE;
	client.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->dl, 0, &client, &fx->client_id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(fx->dl, fx->client_id, "/data/downloads", fx->volume_id, "downloads",
		&error));
	g_assert_no_error(error);
}

static void
stop_queue(Fixture *fx)
{
	if (fx->queue == NULL)
		return;
	axis_job_queue_stop(fx->queue, 5000);
	g_clear_object(&fx->queue);
	g_clear_pointer(&fx->registry, axis_job_registry_unref);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	stop_queue(fx);
	axis_tv_set_claim_hook(fx->tv, NULL, NULL);
	axis_import_set_hook(fx->import, NULL, NULL);
	axis_tv_unref(fx->tv);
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
	axis_test_prowlarr_free(fx->prowlarr);
	axis_test_newznab_free(fx->nzb);
	axis_test_download_fake_free(fx->fake);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->tool[0]);
	g_free(fx->tool[1]);
	g_free(fx->disk);
	g_free(fx->shows);
	g_free(fx->downloads);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* The module's own jobs on a real queue. */
static void
start_queue(Fixture *fx)
{
	const AxisJobHandlerInfo *handler;
	g_autoptr(GError) error = NULL;

	fx->registry = axis_job_registry_new();
	for (handler = axis_tv_get_module()->job_handlers; handler->kind != NULL; handler++)
		g_assert_true(axis_job_registry_add(fx->registry, handler, fx->tv, &error));
	fx->queue = axis_job_queue_new(fx->t->pool, fx->registry);
	axis_job_queue_set_poll_interval(fx->queue, 50);
	g_assert_true(axis_job_queue_start(fx->queue, &error));
	g_assert_no_error(error);
}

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
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->t->db, sql);
}

static gint64
qi(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gint64
qi(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *value = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	value = axis_test_db_query(fx->t->db, sql);
	if (value == NULL)
		g_error("%s: no value", sql);
	return g_ascii_strtoll(value, NULL, 10);
}

static void
exec(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
exec(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	axis_test_db_exec(fx->t->db, sql);
}

static void
assert_qf(
	Fixture     *fx,
	const gchar *expected,
	const gchar *format,
	...
) G_GNUC_PRINTF(3, 4);

static void
assert_qf(
	Fixture     *fx,
	const gchar *expected,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *value = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	value = axis_test_db_query(fx->t->db, sql);
	if (g_strcmp0(value, expected) != 0)
		g_error("%s: expected %s, got %s", sql, expected != NULL ? expected : "NULL", value != NULL ? value : "NULL");
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	if (haystack == NULL || strstr(haystack, needle) == NULL)
		g_error("expected to find '%s' in: %s", needle, haystack != NULL ? haystack : "(null)");
}

static void
set(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, key, value, &error));
	g_assert_no_error(error);
}

/* A season search of a season partly on disk, as the tests of what a search
 * refuses and of a person's one click saw it before season-pack-fills-holes:
 * fills off, so that the pack is refused for the files it would replace.  (A
 * search that takes it to fill the season is tested under /tv/fill/.) */
static void
fills_off(Fixture *fx)
{
	set(fx, AXIS_TV_SETTING_PACK_FILL, "0");
}

static gint64
title_of(
	Fixture       *fx,
	AxisMetaKind   kind,
	const gchar   *provider_id
){
	AxisMetaTitleAnswer answer;
	g_autoptr(GError) error = NULL;
	gint64 id;

	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_lookup(fx->meta, "fixture", kind, provider_id, 5000, &answer, &error));
	g_assert_no_error(error);
	g_assert_nonnull(answer.title);
	id = answer.title->id;
	axis_meta_title_answer_clear(&answer);
	return id;
}

static gint64
add_series_full(
	Fixture       *fx,
	const gchar   *provider_id,
	AxisTvMonitor  monitor,
	gboolean       specials,
	gboolean       search_now
){
	AxisTvSpec spec;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	memset(&spec, 0, sizeof(spec));
	spec.title_id = title_of(fx, AXIS_META_KIND_SERIES, provider_id);
	spec.root_id = fx->root_id;
	spec.monitor = monitor;
	spec.specials = specials;
	spec.search_now = search_now;
	spec.user = "root";
	g_assert_true(axis_tv_add(fx->tv, &spec, &id, &error));
	g_assert_no_error(error);
	g_assert_cmpint(id, >, 0);
	return id;
}

static gint64
add_series(Fixture *fx)
{
	return add_series_full(fx, "202", AXIS_TV_MONITOR_ALL, FALSE, FALSE);
}

static gint64
episode_id(
	Fixture *fx,
	gint64   series,
	gint     season,
	gint     number
){
	return qi(fx, "SELECT id FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " AND season_number = %d"
		" AND number = %d AND gone_at IS NULL", series, season, number);
}

/* The monitored episodes, "S01E01,S01E02", or NULL for none. */
static gchar *
monitored(
	Fixture *fx,
	gint64   series
){
	return q(fx, "SELECT string_agg('S' || lpad(season_number::text, 2, '0') || 'E' || lpad(number::text, 2, '0'), ','"
		" ORDER BY season_number, number) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT
		" AND monitored AND gone_at IS NULL", series);
}

static AxisTvState
state_of(
	Fixture  *fx,
	gint64    series_id,
	gint      season,
	gint      number,
	gchar   **reason
){
	g_autoptr(AxisTvSeries) series = NULL;
	g_autoptr(GPtrArray) episodes = NULL;
	g_autoptr(GError) error = NULL;
	AxisTvRules rules;
	guint i;

	g_assert_true(axis_tv_get(fx->tv, series_id, &series, &episodes, &error));
	g_assert_no_error(error);
	axis_tv_get_rules(fx->tv, &rules);
	for (i = 0; i < episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(episodes, i);

		if (e->season == season && e->number == number && !e->gone)
			return axis_tv_episode_derive(e, series, &rules, reason);
	}
	g_error("no episode S%02dE%02d", season, number);
	return AXIS_TV_WANTED;
}

static void
assert_ep(
	Fixture     *fx,
	gint64       series,
	gint         season,
	gint         number,
	AxisTvState  expected,
	const gchar *in_reason
){
	g_autofree gchar *reason = NULL;
	AxisTvState state = state_of(fx, series, season, number, &reason);

	if (state != expected)
		g_error("S%02dE%02d: expected %s, got %s (%s)", season, number, axis_tv_state_name(expected),
			axis_tv_state_name(state), reason != NULL ? reason : "");
	if (in_reason != NULL)
		assert_contains(reason, in_reason);
}

typedef struct
{
	const gchar *title;
	gint64       size;
} Rel;

/* What the fake Prowlarr answers to every search (of @type: "tvsearch",
 * "search"; NULL: every type) from now on: Usenet releases, each with the
 * TheTVDB identifier @tvdb gives it (nullable: Harbour Lights' own, 360002,
 * for every one; 0 for none). */
static void
set_releases_ids(
	Fixture      *fx,
	const gchar  *type,
	const Rel    *rels,
	const gint64 *tvdb,
	guint         n
){
	g_autofree gchar *origin = axis_test_prowlarr_base(fx->prowlarr);
	g_autoptr(GString) body = g_string_new("[");
	guint i;

	for (i = 0; i < n; i++)
		g_string_append_printf(body, "%s{\"guid\":\"https://indexer.example/%u\",\"title\":\"%s\",\"size\":%"
			G_GINT64_FORMAT ",\"indexerId\":3,\"indexer\":\"NewsOwl\",\"publishDate\":\"2026-11-13T10:00:00Z\","
			"\"downloadUrl\":\"%s/3/download?apikey=%s&link=L%u&file=hearth-nzb\",\"magnetUrl\":null,\"protocol\":"
			"\"usenet\",\"tvdbId\":%" G_GINT64_FORMAT ",\"seeders\":null,\"leechers\":null,\"categories\":"
			"[{\"id\":5040}]}", i > 0 ? "," : "", i, rels[i].title, rels[i].size, origin, KEY, i,
			tvdb != NULL ? tvdb[i] : 360002);
	g_string_append_c(body, ']');
	axis_test_prowlarr_set_search(fx->prowlarr, type, body->str);
	/* A new answer: what the layer kept of the old one is forgotten. */
	axis_test_db_exec(fx->t->db, "UPDATE indexer_search SET expires_at = now() - interval '1 second'");
}

static void
set_releases_of(
	Fixture     *fx,
	const gchar *type,
	const Rel   *rels,
	guint        n
){
	set_releases_ids(fx, type, rels, NULL, n);
}

static void
set_releases(
	Fixture   *fx,
	const Rel *rels,
	guint      n
){
	set_releases_of(fx, NULL, rels, n);
}

static AxisAcquireSearchReport
search(
	Fixture     *fx,
	gint64       series,
	AxisTvScope  scope,
	gint64       item
){
	AxisAcquireSearchReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_tv_run_search(fx->tv, series, scope, item, "manual", "root", NULL, &report, &error));
	g_assert_no_error(error);
	return report;
}

static void
poll(Fixture *fx)
{
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_poll_client(fx->dl, fx->client_id, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_true(report.reached);
}

static AxisAcquireFollowReport
follow(Fixture *fx)
{
	AxisAcquireFollowReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_tv_run_follow(fx->tv, &report, &error));
	g_assert_no_error(error);
	return report;
}

static AxisTvScheduleReport
schedule(Fixture *fx)
{
	AxisTvScheduleReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_tv_run_schedule(fx->tv, &report, &error));
	g_assert_no_error(error);
	return report;
}

static guint
n_adds(Fixture *fx)
{
	return axis_test_download_fake_count(fx->fake, "add", NULL);
}

/* Whether the candidate named @name of the latest search has a reason
 * coded @code. */
static void
assert_reason(
	Fixture     *fx,
	const gchar *name,
	const gchar *code
){
	assert_qf(fx, "1", "SELECT count(*) FROM series_candidate c WHERE c.name = '%s' AND c.search_id = (SELECT max(id)"
		" FROM series_search) AND NOT c.accepted AND EXISTS (SELECT 1 FROM jsonb_array_elements(c.reasons) r"
		" WHERE r->>'c' = '%s')", name, code);
}

/* The queued searches, by their keys without the series: "episode:12",
 * "season:1", "series", in the order queued. */
static gchar *
queued_searches(
	Fixture *fx,
	gint64   series
){
	return q(fx, "SELECT string_agg(substr(dedupe_key, length('tv.search:%" G_GINT64_FORMAT ":') + 1), ',' ORDER BY id)"
		" FROM job WHERE kind = 'tv.search' AND state = 'queued'", series);
}

static gchar *
episode_key(
	Fixture *fx,
	gint64   series,
	gint     season,
	gint     number
){
	return g_strdup_printf("episode:%" G_GINT64_FORMAT, episode_id(fx, series, season, number));
}

/* ── Files ──────────────────────────────────────────────────────── */

/* A test file: @line first (what the fake ffprobe reads), then @size bytes
 * in all of a pattern @seed chooses. */
static void
write_media(
	const gchar *path,
	const gchar *line,
	gsize        size,
	guint        seed
){
	g_autofree gchar *dir = g_path_get_dirname(path);
	g_autofree guchar *bytes = g_malloc(MAX(size, strlen(line) + 1));
	gsize n = strlen(line);
	gsize i;
	g_autoptr(GError) error = NULL;

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	memcpy(bytes, line, n);
	bytes[n] = '\n';
	for (i = n + 1; i < size; i++)
		bytes[i] = (guchar)((i * 31 + seed * 7) & 0xff);
	g_assert_true(g_file_set_contents(path, (const gchar *)bytes, (gssize)MAX(size, n + 1), &error));
	g_assert_no_error(error);
}

static void
write_text(
	const gchar *path,
	const gchar *text
){
	g_autofree gchar *dir = g_path_get_dirname(path);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, text, -1, NULL));
}

/* The folder of a download in the downloads root, with a video for each
 * of @videos (a name ending .srt or .nfo is written as text). */
static void
write_download(
	Fixture            *fx,
	const gchar        *release,
	const gchar *const *names
){
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		g_autofree gchar *path = g_build_filename(fx->downloads, release, names[i], NULL);

		if (g_str_has_suffix(names[i], ".srt"))
			write_text(path, "1\n00:00:01,000 --> 00:00:02,000\nHello.\n");
		else if (g_str_has_suffix(names[i], ".nfo"))
			write_text(path, "an nfo\n");
		else if (strstr(names[i], "sample") != NULL)
			write_media(path, SAMPLE_LINE, 8 * 1024, i + 1);
		else
			write_media(path, EPISODE_LINE, 256 * 1024, i + 1);
	}
}

static gint
compare_names(
	gconstpointer a,
	gconstpointer b
){
	return g_strcmp0(*(const gchar *const *)a, *(const gchar *const *)b);
}

/* The video files of @dir (not hidden ones), sorted, joined by "|". */
static gchar *
videos_in(const gchar *dir)
{
	g_autoptr(GDir) d = g_dir_open(dir, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GString) out = g_string_new(NULL);
	const gchar *name;
	guint i;

	if (d == NULL)
		return g_strdup("");
	while ((name = g_dir_read_name(d)) != NULL) {
		if (name[0] != '.' && g_str_has_suffix(name, ".mkv"))
			g_ptr_array_add(names, g_strdup(name));
	}
	g_ptr_array_sort(names, compare_names);
	for (i = 0; i < names->len; i++)
		g_string_append_printf(out, "%s%s", i > 0 ? "|" : "", (const gchar *)g_ptr_array_index(names, i));
	return g_string_free(g_steal_pointer(&out), FALSE);
}

static guint
count_hidden(const gchar *dir)
{
	g_autoptr(GDir) d = g_dir_open(dir, 0, NULL);
	const gchar *name;
	guint n = 0;

	while (d != NULL && (name = g_dir_read_name(d)) != NULL) {
		g_autofree gchar *child = g_build_filename(dir, name, NULL);

		if (g_str_has_prefix(name, ".axis-"))
			n++;
		if (g_file_test(child, G_FILE_TEST_IS_DIR))
			n += count_hidden(child);
	}
	return n;
}

static gchar *
season_dir(
	Fixture *fx,
	gint     season
){
	g_autofree gchar *folder = g_strdup_printf("Season %02d", season);

	return g_build_filename(fx->shows, SERIES_FOLDER, folder, NULL);
}

/* A completed download of @release for the episodes @episodes ("{1,2}"),
 * with its open grab, as a search would have left it; its id. */
static gint64
add_download(
	Fixture     *fx,
	gint64       series,
	const gchar *release,
	const gchar *ref,
	const gchar *episodes
){
	g_autofree gchar *title = q(fx, "SELECT title_id FROM series WHERE id = %" G_GINT64_FORMAT, series);
	gint64 download;
	gint64 grab;

	download = qi(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name,"
		" title_id, title_label, module, state, size_bytes, done_bytes, client_path, volume_id, rel_path, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", 'Usenet', '%s', 'usenet', 'file', '%s', %s,"
		" 'Harbour Lights (2024)', 'tv', 'completed', 1000, 1000, '/data/downloads/%s', %" G_GINT64_FORMAT ","
		" 'downloads/%s', now(), now()) RETURNING id", fx->client_id, ref, release, title, release, fx->volume_id,
		release);
	grab = qi(fx, "INSERT INTO series_grab (series_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at, scope, episode_id) VALUES (%" G_GINT64_FORMAT ", '%s', 'usenet', lower('1:0:%s'), %"
		G_GINT64_FORMAT ", now(), now(), 'episode', ('%s'::bigint[])[1]) RETURNING id", series, release, release,
		download, episodes);
	exec(fx, "INSERT INTO series_grab_episode (grab_id, episode_id) SELECT %" G_GINT64_FORMAT ", unnest('%s'::bigint[])",
		grab, episodes);
	/* The client holds it, so that a removal can be seen. */
	{
		g_autofree gchar *path = g_strdup_printf("/data/downloads/%s", release);

		axis_test_download_fake_put(fx->fake, ref, release, "axis", NULL, "completed", 1000, 1000, path, NULL);
	}
	return download;
}

static gint64
request_import(
	Fixture *fx,
	gint64   download
){
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	gint64 id = 0;
	gboolean created = FALSE;

	g_assert_no_error(error);
	g_assert_true(axis_import_request(fx->import, conn, AXIS_TV_MODULE_ID, download, &id, &created, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	g_assert_cmpint(id, >, 0);
	return id;
}

/* One run of the import; its state and reason afterwards ("imported",
 * "waiting/place_failed", "partial/partly_imported"). */
static gchar *
run_import(
	Fixture *fx,
	gint64   import_id
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;

	memset(&report, 0, sizeof(report));
	if (!axis_import_run(fx->import, import_id, NULL, &report, &error))
		g_error("the import run failed: %s", error != NULL ? error->message : "?");
	return q(fx, "SELECT state || coalesce('/' || reason, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
}

static void
assert_import(
	Fixture     *fx,
	gint64       import_id,
	const gchar *expected
){
	g_autofree gchar *state = run_import(fx, import_id);

	if (g_strcmp0(state, expected) != 0) {
		g_autofree gchar *text = q(fx, "SELECT coalesce(reason_text, '') || ' ' || blockers::text || ' / ' ||"
			" (SELECT string_agg(path || ': ' || coalesce(role, '-') || ' ' || reasons::text || ' ' ||"
			" coalesce(note, ''), '; ') FROM import_file WHERE import_id = i.id) FROM import i WHERE id = %"
			G_GINT64_FORMAT, import_id);

		g_error("import %" G_GINT64_FORMAT ": expected %s, got %s (%s)", import_id, expected, state, text);
	}
}

/* A run that dies (the hook's crash); the error's message. */
static gchar *
run_import_failing(
	Fixture *fx,
	gint64   import_id
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;

	memset(&report, 0, sizeof(report));
	g_assert_false(axis_import_run(fx->import, import_id, NULL, &report, &error));
	g_assert_nonnull(error);
	return g_strdup(error->message);
}

static void
hook_set(
	Fixture               *fx,
	const gchar           *at,
	const gchar           *path_has,
	AxisImportHookVerdict  verdict,
	guint                  nth
){
	fx->hook.at = at;
	fx->hook.path_has = path_has;
	fx->hook.verdict = verdict;
	fx->hook.nth = nth;
	fx->hook.seen = 0;
	fx->hook.fired = 0;
	fx->hook.then = NULL;
	fx->hook.then_data = NULL;
}

static AxisImportHookVerdict
hook_fn(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	Hook *hook = data;

	if (hook->at == NULL || strcmp(step, hook->at) != 0)
		return AXIS_IMPORT_HOOK_GO;
	if (hook->path_has != NULL) {
		g_autofree gchar *path = NULL;

		if (file_id <= 0)
			return AXIS_IMPORT_HOOK_GO;
		path = q(hook->fx, "SELECT path FROM import_file WHERE id = %" G_GINT64_FORMAT, file_id);
		if (path == NULL || strstr(path, hook->path_has) == NULL)
			return AXIS_IMPORT_HOOK_GO;
	}
	hook->seen++;
	if (hook->nth == 0 || hook->seen == hook->nth) {
		hook->fired++;
		if (hook->then != NULL)
			hook->then(hook->fx, hook->then_data);
		return hook->verdict;
	}
	return AXIS_IMPORT_HOOK_GO;
}

/* ── 6.2 Adding, and what is monitored ──────────────────────────── */

#define ALL_REGULAR "S01E01,S01E02,S01E03,S01E04,S02E01,S02E02,S02E03,S02E04"

static void
test_add(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		AxisTvMonitor  monitor;
		gboolean       specials;
		const gchar   *expected;
	} choices[] = {
		{ AXIS_TV_MONITOR_ALL, TRUE, "S00E01," ALL_REGULAR },
		/* Not aired yet (S02E02 aired yesterday; S02E04 has no date). */
		{ AXIS_TV_MONITOR_FUTURE, FALSE, "S02E03,S02E04" },
		{ AXIS_TV_MONITOR_LATEST, FALSE, "S02E01,S02E02,S02E03,S02E04" },
		{ AXIS_TV_MONITOR_FIRST, FALSE, "S01E01,S01E02,S01E03,S01E04" },
		{ AXIS_TV_MONITOR_NONE, FALSE, NULL }
	};
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) list = NULL;
	g_autofree gchar *on = NULL;
	AxisTvSpec spec;
	AxisTvSummary *summary;
	gint64 series = add_series(fx);
	gint64 id = 0;
	guint i;

	/* Every season and episode as the metadata has them; the specials
	 * not monitored; each episode with the provider's own id. */
	assert_qf(fx, "0,1,2", "SELECT string_agg(number::text, ',' ORDER BY number) FROM series_season WHERE series_id = %"
		G_GINT64_FORMAT, series);
	assert_qf(fx, "1,2", "SELECT string_agg(number::text, ',' ORDER BY number) FROM series_season WHERE series_id = %"
		G_GINT64_FORMAT " AND monitored", series);
	assert_qf(fx, "9", "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT, series);
	assert_qf(fx, "9102", "SELECT provider_id FROM series_episode WHERE id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 2));
	on = monitored(fx, series);
	g_assert_cmpstr(on, ==, ALL_REGULAR);

	/* Their states. */
	assert_ep(fx, series, 1, 1, AXIS_TV_WANTED, "Aired on 2024-03-01");
	assert_ep(fx, series, 2, 2, AXIS_TV_WANTED, "Aired on 2026-11-13");
	assert_ep(fx, series, 2, 3, AXIS_TV_NOT_AIRED, "Airs on 2026-11-20.");
	assert_ep(fx, series, 2, 4, AXIS_TV_NOT_AIRED, "No air date is known");
	assert_ep(fx, series, 0, 1, AXIS_TV_UNMONITORED, NULL);
	g_assert_true(axis_tv_list(fx->tv, &list, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(list->len, ==, 1);
	summary = g_ptr_array_index(list, 0);
	g_assert_cmpuint(summary->episodes, ==, 9);
	g_assert_cmpuint(summary->aired_monitored, ==, 6);
	g_assert_cmpuint(summary->in_library, ==, 0);
	g_assert_cmpuint(summary->counts[AXIS_TV_WANTED], ==, 6);
	g_assert_cmpuint(summary->counts[AXIS_TV_NOT_AIRED], ==, 2);
	g_assert_cmpuint(summary->counts[AXIS_TV_UNMONITORED], ==, 1);
	g_assert_cmpint(summary->state, ==, AXIS_TV_WANTED);
	g_assert_cmpstr(summary->next_air_date, ==, "2026-11-20");
	g_assert_cmpstr(summary->series->tvdb_id, ==, "360002");
	g_assert_cmpuint(summary->series->n_by_place, ==, 0);

	/* The history says who. */
	assert_qf(fx, "added|root", "SELECT kind || '|' || by_user FROM series_event WHERE series_id = %" G_GINT64_FORMAT
		" ORDER BY id LIMIT 1", series);

	/* Twice: refused. */
	memset(&spec, 0, sizeof(spec));
	spec.title_id = title_of(fx, AXIS_META_KIND_SERIES, "202");
	spec.root_id = fx->root_id;
	spec.user = "root";
	g_assert_false(axis_tv_add(fx->tv, &spec, &id, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_EXISTS);
	g_clear_error(&error);
	/* Not a library root for series: refused. */
	spec.title_id = title_of(fx, AXIS_META_KIND_SERIES, "201");
	spec.root_id = fx->films_root;
	g_assert_false(axis_tv_add(fx->tv, &spec, &id, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID);
	g_clear_error(&error);
	/* Not a series: refused. */
	spec.title_id = title_of(fx, AXIS_META_KIND_FILM, "101");
	spec.root_id = fx->root_id;
	g_assert_false(axis_tv_add(fx->tv, &spec, &id, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID);
	g_clear_error(&error);
	assert_qf(fx, "1", "SELECT count(*) FROM series");

	/* Removed: its rows go, its history stays. */
	g_assert_true(axis_tv_remove(fx->tv, series, "root", &error));
	g_assert_no_error(error);
	assert_qf(fx, "0", "SELECT count(*) FROM series");
	assert_qf(fx, "0", "SELECT count(*) FROM series_episode");
	assert_qf(fx, "removed|root", "SELECT kind || '|' || by_user FROM series_event ORDER BY id DESC LIMIT 1");
	assert_qf(fx, "2", "SELECT count(*) FROM series_event WHERE series_id IS NULL");

	/* Each choice. */
	for (i = 0; i < G_N_ELEMENTS(choices); i++) {
		g_autofree gchar *got = NULL;

		series = add_series_full(fx, "202", choices[i].monitor, choices[i].specials, FALSE);
		got = monitored(fx, series);
		if (g_strcmp0(got, choices[i].expected) != 0)
			g_error("%s: expected %s, got %s", axis_tv_monitor_name(choices[i].monitor),
				choices[i].expected != NULL ? choices[i].expected : "nothing", got != NULL ? got : "nothing");
		g_assert_true(axis_tv_remove(fx->tv, series, "root", &error));
		g_assert_no_error(error);
	}

	/* Monitoring changed by hand: a season with its episodes, and one
	 * episode; each recorded with the user. */
	series = add_series_full(fx, "202", AXIS_TV_MONITOR_NONE, FALSE, FALSE);
	g_assert_true(axis_tv_set_season_monitored(fx->tv, series, 1, TRUE, "root", &error));
	g_assert_no_error(error);
	g_assert_true(axis_tv_set_episode_monitored(fx->tv, series, episode_id(fx, series, 1, 2), FALSE, "root", &error));
	g_assert_no_error(error);
	g_clear_pointer(&on, g_free);
	on = monitored(fx, series);
	g_assert_cmpstr(on, ==, "S01E01,S01E03,S01E04");
	assert_qf(fx, "2", "SELECT count(*) FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'monitored'"
		" AND by_user = 'root'", series);
	g_assert_false(axis_tv_set_season_monitored(fx->tv, series, 7, TRUE, "root", &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND);
}

/* ── The monitoring of a whole series (series-monitoring-control) ── */

/* A file of the library on every episode of @series that @where chooses
 * ("e.season_number > 0"), at the cutoff of its profile. */
static void
files_on(
	Fixture     *fx,
	gint64       series,
	const gchar *where
){
	exec(fx, "WITH lf AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation) SELECT %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ","
		" 'Harbour Lights (2024)/whole/' || e.id || '.mkv', 'video', 700000000 + e.id, 1, 0, 1, 0, 7000000 + e.id, 1,"
		" false, false, false, 1, 1, 1 FROM series_episode e WHERE e.series_id = %" G_GINT64_FORMAT " AND %s"
		" RETURNING id, rel_path),"
		" m AS (SELECT lf.id AS file_id, split_part(split_part(lf.rel_path, '/', 3), '.', 1)::bigint AS episode_id FROM lf),"
		" sf AS (INSERT INTO series_file (file_id, series_id, quality, release_name) SELECT m.file_id, %" G_GINT64_FORMAT ","
		" 'bluray_1080p', 'Harbour.Lights.S01E01.1080p.BluRay-GRP' FROM m RETURNING file_id)"
		" INSERT INTO series_file_episode (file_id, episode_id) SELECT m.file_id, m.episode_id FROM m", fx->root_id,
		fx->volume_id, series, where, series);
}

/* The files of the library and which episode each is linked to. */
static gchar *
links_fingerprint(Fixture *fx)
{
	return q(fx, "SELECT (SELECT count(*) FROM library_file) || '|' || (SELECT count(*) FROM series_file) || '|' ||"
		" (SELECT string_agg(file_id || ':' || episode_id, ',' ORDER BY file_id, episode_id) FROM series_file_episode)");
}

/* The one series' state and sentence, which the list counted by the
 * database and the one from every episode's facts must both give. */
static AxisTvState
whole_state(
	Fixture  *fx,
	gchar   **reason
){
	g_autoptr(GPtrArray) derived = NULL;
	g_autoptr(GPtrArray) counted = NULL;
	g_autoptr(GError) error = NULL;
	const AxisTvSummary *d;
	const AxisTvSummary *c;

	g_assert_true(axis_tv_list(fx->tv, &derived, &error));
	g_assert_no_error(error);
	g_assert_true(axis_tv_list_counted(fx->tv, TRUE, &counted, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(derived->len, ==, 1);
	g_assert_cmpuint(counted->len, ==, 1);
	d = g_ptr_array_index(derived, 0);
	c = g_ptr_array_index(counted, 0);
	g_assert_cmpint(c->state, ==, d->state);
	g_assert_cmpstr(c->reason, ==, d->reason);
	g_assert_cmpuint(c->monitored, ==, d->monitored);
	if (reason != NULL)
		*reason = g_strdup(d->reason);
	return d->state;
}

static gboolean
whole_change(
	Fixture              *fx,
	gint64                series,
	gboolean              seasons,
	AxisTvMonitor         monitor,
	gboolean              specials,
	gboolean              monitor_new,
	AxisTvWholeMonitored *done
){
	g_autoptr(GError) error = NULL;
	AxisTvWholeMonitoring change;

	memset(&change, 0, sizeof(change));
	change.seasons = seasons;
	change.monitor = monitor;
	change.specials = specials;
	change.monitor_new = monitor_new;
	change.user = "root";
	g_assert_true(axis_tv_set_series_monitoring(fx->tv, series, &change, done, &error));
	g_assert_no_error(error);
	return done->changed;
}

/*
 * Spec (tv, series-monitoring-control): the series' own state, and the
 * monitoring of a whole series in one change.  The series that read "Not
 * monitored": every season monitored and in the library, the specials not
 * monitored, new seasons monitored.
 */
static void
test_whole_monitoring(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *links = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *on = NULL;
	g_autofree gchar *now = NULL;
	gint64 series = add_series(fx);
	AxisTvWholeMonitoring change;
	AxisTvWholeMonitored done;

	/* Every episode of the two seasons has aired and is in the library; the
	 * one special has no file and is not monitored. */
	exec(fx, "UPDATE series_episode SET air_date = DATE '2024-05-01' WHERE series_id = %" G_GINT64_FORMAT
		" AND season_number = 2 AND number > 2", series);
	files_on(fx, series, "e.season_number > 0");
	links = links_fingerprint(fx);
	assert_qf(fx, "all|true", "SELECT monitor_choice || '|' || monitor_new FROM series WHERE id = %" G_GINT64_FORMAT,
		series);
	assert_ep(fx, series, 0, 1, AXIS_TV_UNMONITORED, NULL);
	g_assert_cmpint(whole_state(fx, &reason), ==, AXIS_TV_IN_LIBRARY);
	assert_contains(reason, "Every monitored episode that has aired is in the library.");
	assert_contains(reason, "New seasons and episodes are monitored as they are announced.");
	g_clear_pointer(&reason, g_free);

	/* One season left out, the rest complete: in the library still. */
	g_assert_true(axis_tv_set_season_monitored(fx->tv, series, 1, FALSE, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(whole_state(fx, &reason), ==, AXIS_TV_IN_LIBRARY);
	assert_contains(reason, "is in the library.");
	g_clear_pointer(&reason, g_free);

	/* No season, and new seasons neither: only then is it not monitored.
	 * Its files stay, each on its episode. */
	g_assert_true(whole_change(fx, series, TRUE, AXIS_TV_MONITOR_NONE, FALSE, FALSE, &done));
	g_assert_cmpuint(done.seasons, ==, 1);
	g_assert_cmpuint(done.episodes, ==, 4);
	g_assert_true(done.new_changed);
	on = monitored(fx, series);
	g_assert_null(on);
	assert_qf(fx, "0", "SELECT count(*) FROM series_season WHERE series_id = %" G_GINT64_FORMAT " AND monitored", series);
	assert_qf(fx, "none|false", "SELECT monitor_choice || '|' || monitor_new FROM series WHERE id = %" G_GINT64_FORMAT,
		series);
	g_assert_cmpint(whole_state(fx, &reason), ==, AXIS_TV_UNMONITORED);
	assert_contains(reason, "No season is monitored, and new seasons are not");
	assert_contains(reason, "8 episodes are in the library.");
	g_clear_pointer(&reason, g_free);
	now = links_fingerprint(fx);
	g_assert_cmpstr(now, ==, links);
	g_clear_pointer(&now, g_free);
	/* The history says who, what, and that no file was touched. */
	assert_qf(fx, "root", "SELECT by_user FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'monitored'"
		" AND text LIKE 'No season monitored any more, the specials neither by root (1 season and 4 episodes changed).%%'"
		" AND text LIKE '%%What to monitor was \"Every episode\" until now.%%'"
		" AND text LIKE '%%New seasons are no longer monitored when they are announced.%%'"
		" AND text LIKE '%%No file was touched, and nothing was searched for at once.'", series);

	/* New seasons alone: the seasons, the episodes and the choice stay; a
	 * series that will monitor what comes is not "not monitored". */
	g_assert_true(whole_change(fx, series, FALSE, AXIS_TV_MONITOR_ALL, TRUE, TRUE, &done));
	g_assert_cmpuint(done.seasons, ==, 0);
	g_assert_cmpuint(done.episodes, ==, 0);
	g_assert_true(done.new_changed);
	assert_qf(fx, "none|true", "SELECT monitor_choice || '|' || monitor_new FROM series WHERE id = %" G_GINT64_FORMAT,
		series);
	assert_qf(fx, "0", "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " AND monitored", series);
	g_assert_cmpint(whole_state(fx, &reason), ==, AXIS_TV_IN_LIBRARY);
	assert_contains(reason, "New seasons and episodes are monitored as they are announced.");
	g_clear_pointer(&reason, g_free);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'monitored'"
		" AND text LIKE 'New seasons are monitored when they are announced from now on by root.%%'", series);
	/* The same again: nothing changed, and nothing is written. */
	{
		gint64 events = qi(fx, "SELECT count(*) FROM series_event WHERE series_id = %" G_GINT64_FORMAT, series);

		g_assert_false(whole_change(fx, series, FALSE, AXIS_TV_MONITOR_ALL, FALSE, TRUE, &done));
		g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_event WHERE series_id = %" G_GINT64_FORMAT, series), ==,
			events);
	}

	/* The latest season only, as the Add form's choice. */
	g_assert_true(whole_change(fx, series, TRUE, AXIS_TV_MONITOR_LATEST, FALSE, TRUE, &done));
	g_assert_cmpuint(done.seasons, ==, 1);
	g_assert_cmpuint(done.episodes, ==, 4);
	g_assert_false(done.new_changed);
	on = monitored(fx, series);
	g_assert_cmpstr(on, ==, "S02E01,S02E02,S02E03,S02E04");
	g_clear_pointer(&on, g_free);
	assert_qf(fx, "2", "SELECT string_agg(number::text, ',' ORDER BY number) FROM series_season WHERE series_id = %"
		G_GINT64_FORMAT " AND monitored", series);
	assert_qf(fx, "latest", "SELECT monitor_choice FROM series WHERE id = %" G_GINT64_FORMAT, series);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'monitored'"
		" AND text LIKE 'Only the latest season (season 2) monitored by root (1 season and 4 episodes changed).%%'", series);
	g_assert_cmpint(whole_state(fx, NULL), ==, AXIS_TV_IN_LIBRARY);

	/* Every season: the specials stay as they are; a series brought over
	 * says what a person chose from then on. */
	exec(fx, "UPDATE series SET monitor_choice = 'brought' WHERE id = %" G_GINT64_FORMAT, series);
	g_assert_true(whole_change(fx, series, TRUE, AXIS_TV_MONITOR_ALL, FALSE, TRUE, &done));
	g_assert_cmpuint(done.seasons, ==, 1);
	g_assert_cmpuint(done.episodes, ==, 4);
	on = monitored(fx, series);
	g_assert_cmpstr(on, ==, ALL_REGULAR);
	g_clear_pointer(&on, g_free);
	assert_qf(fx, "all", "SELECT monitor_choice FROM series WHERE id = %" G_GINT64_FORMAT, series);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'monitored'"
		" AND text LIKE 'Every season monitored, the specials left as they were by root (1 season and 4 episodes"
		" changed).%%' AND text LIKE '%%What to monitor was \"As in Sonarr\" until now.%%'", series);
	g_assert_cmpint(whole_state(fx, NULL), ==, AXIS_TV_IN_LIBRARY);

	/* With the specials: the one without a file is wanted from now on, its
	 * wait cleared for the next automatic search; nothing is queued at once. */
	exec(fx, "UPDATE series_episode SET air_date = DATE '2024-02-01', next_search_at = now() + interval '1 day'"
		" WHERE series_id = %" G_GINT64_FORMAT " AND season_number = 0", series);
	g_assert_true(whole_change(fx, series, TRUE, AXIS_TV_MONITOR_ALL, TRUE, TRUE, &done));
	g_assert_cmpuint(done.seasons, ==, 1);
	g_assert_cmpuint(done.episodes, ==, 1);
	on = monitored(fx, series);
	g_assert_cmpstr(on, ==, "S00E01," ALL_REGULAR);
	g_clear_pointer(&on, g_free);
	assert_qf(fx, "0", "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT
		" AND next_search_at IS NOT NULL", series);
	assert_ep(fx, series, 0, 1, AXIS_TV_WANTED, NULL);
	g_assert_cmpint(whole_state(fx, NULL), ==, AXIS_TV_WANTED);
	on = queued_searches(fx, series);
	g_assert_null(on);
	/* Every season again, without the specials' box: they are left monitored. */
	g_assert_false(whole_change(fx, series, TRUE, AXIS_TV_MONITOR_ALL, FALSE, TRUE, &done));
	assert_qf(fx, "0,1,2", "SELECT string_agg(number::text, ',' ORDER BY number) FROM series_season WHERE series_id = %"
		G_GINT64_FORMAT " AND monitored", series);

	/* Through all of it, not one file or link changed. */
	now = links_fingerprint(fx);
	g_assert_cmpstr(now, ==, links);

	/* A choice that is not a whole series' (the episodes not aired yet), and
	 * a series that is not there: refused, nothing written. */
	memset(&change, 0, sizeof(change));
	change.seasons = TRUE;
	change.monitor = AXIS_TV_MONITOR_FUTURE;
	change.user = "root";
	g_assert_false(axis_tv_set_series_monitoring(fx->tv, series, &change, &done, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_INVALID);
	g_clear_error(&error);
	change.monitor = AXIS_TV_MONITOR_NONE;
	g_assert_false(axis_tv_set_series_monitoring(fx->tv, series + 4242, &change, &done, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND);
	g_clear_error(&error);
	on = monitored(fx, series);
	g_assert_cmpstr(on, ==, "S00E01," ALL_REGULAR);
}

/* ── 6.2 Following the metadata ─────────────────────────────────── */

static void
refetch_season(
	Fixture     *fx,
	gint64       series,
	gint         season,
	const gchar *json
){
	g_autofree gchar *route = g_strdup_printf("/title/series/202/season/%d", season);
	g_autofree gchar *title = q(fx, "SELECT title_id FROM series WHERE id = %" G_GINT64_FORMAT, series);
	g_autoptr(GError) error = NULL;
	AxisMetaSeasonAnswer answer;

	set_route(fx, route, json);
	exec(fx, "UPDATE meta_season SET episodes_fetched_at = now() - interval '400 days' WHERE title_id = %s AND"
		" number = %d", title, season);
	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_get_season(fx->meta, g_ascii_strtoll(title, NULL, 10), season, 5000, &answer, &error));
	g_assert_no_error(error);
	axis_meta_season_answer_clear(&answer);
}

static guint
sync_series(
	Fixture *fx,
	gint64   series
){
	g_autoptr(GError) error = NULL;
	guint changes = 0;

	g_assert_true(axis_tv_sync(fx->tv, series, FALSE, &changes, &error));
	g_assert_no_error(error);
	return changes;
}

static void
test_metadata(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *on = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 storm = episode_id(fx, series, 2, 2);
	gint64 tba = episode_id(fx, series, 2, 4);
	gint64 street;

	/* Season 1 not monitored any more. */
	g_assert_true(axis_tv_set_season_monitored(fx->tv, series, 1, FALSE, "root", &error));
	g_assert_no_error(error);
	/* Something that refers to S01E02: its row must stay with it. */
	exec(fx, "INSERT INTO series_event (series_id, title_label, episode_id, kind, text) VALUES (%" G_GINT64_FORMAT ","
		" 'Harbour Lights (2024)', %" G_GINT64_FORMAT ", 'searched', 'A search of it.')", series, low_tide);

	/* Nothing changed: nothing to say, and not one row is written again
	 * (scale-database-first-batch): every episode's row, and the identity it
	 * holds, is the version it was, where it was. */
	{
		g_autofree gchar *rows = q(fx, "SELECT string_agg(ctid::text || xmin::text, ',' ORDER BY id) FROM series_episode"
			" WHERE series_id = %" G_GINT64_FORMAT, series);
		g_autofree gchar *identities = q(fx, "SELECT string_agg(i.ctid::text || i.xmin::text, ',' ORDER BY i.episode_id)"
			" FROM series_episode_identity i JOIN series_episode e ON e.id = i.episode_id WHERE e.series_id = %"
			G_GINT64_FORMAT, series);
		g_autofree gchar *rows_after = NULL;
		g_autofree gchar *identities_after = NULL;

		g_assert_nonnull(rows);
		g_assert_nonnull(identities);
		g_assert_cmpuint(sync_series(fx, series), ==, 0);
		rows_after = q(fx, "SELECT string_agg(ctid::text || xmin::text, ',' ORDER BY id) FROM series_episode"
			" WHERE series_id = %" G_GINT64_FORMAT, series);
		identities_after = q(fx, "SELECT string_agg(i.ctid::text || i.xmin::text, ',' ORDER BY i.episode_id)"
			" FROM series_episode_identity i JOIN series_episode e ON e.id = i.episode_id WHERE e.series_id = %"
			G_GINT64_FORMAT, series);
		g_assert_cmpstr(rows_after, ==, rows);
		g_assert_cmpstr(identities_after, ==, identities);
	}

	/* A refresh brings a new episode to each season, and season 1 is
	 * numbered anew (S01E02 is now S01E04, the two-part shifts up). */
	refetch_season(fx, series, 1, "{\"number\":1,\"name\":\"Season 1\",\"episodes\":["
		"{\"number\":1,\"id\":\"9101\",\"name\":\"Arrival\",\"air_date\":\"2024-03-01\"},"
		"{\"number\":2,\"id\":\"9103\",\"name\":\"High Water (1)\",\"air_date\":\"2024-03-15\"},"
		"{\"number\":3,\"id\":\"9104\",\"name\":\"High Water (2)\",\"air_date\":\"2024-03-15\"},"
		"{\"number\":4,\"id\":\"9102\",\"name\":\"Low Tide\",\"air_date\":\"2024-03-08\"},"
		"{\"number\":5,\"id\":\"9105\",\"name\":\"Found Footage\",\"air_date\":\"2024-03-22\"}]}");
	/* Season 2: a new episode; the one with no date is dropped. */
	refetch_season(fx, series, 2, "{\"number\":2,\"name\":\"Season 2\",\"episodes\":["
		"{\"number\":1,\"id\":\"9201\",\"name\":\"Return\",\"air_date\":\"2026-11-06\"},"
		"{\"number\":2,\"id\":\"9202\",\"name\":\"Storm\",\"air_date\":\"2026-11-13\"},"
		"{\"number\":3,\"id\":\"9203\",\"name\":\"Undertow\",\"air_date\":\"2026-11-20\"},"
		"{\"number\":5,\"id\":\"9205\",\"name\":\"Lighthouse\",\"air_date\":\"2026-11-27\"}]}");
	g_assert_cmpuint(sync_series(fx, series), >=, 5);

	/* Renumbered: the same row, at its new place, with what refers to it. */
	assert_qf(fx, "1|4|Low Tide", "SELECT season_number || '|' || number || '|' || title FROM series_episode WHERE id = %"
		G_GINT64_FORMAT, low_tide);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE episode_id = %" G_GINT64_FORMAT, low_tide);
	assert_qf(fx, "2", "SELECT number FROM series_episode WHERE provider_id = '9103' AND series_id = %" G_GINT64_FORMAT,
		series);
	g_assert_cmpint(episode_id(fx, series, 2, 2), ==, storm);
	/* New: monitored as its season is. */
	g_clear_pointer(&on, g_free);
	on = monitored(fx, series);
	g_assert_cmpstr(on, ==, "S02E01,S02E02,S02E03,S02E05");
	assert_ep(fx, series, 2, 5, AXIS_TV_NOT_AIRED, "Airs on 2026-11-27.");
	assert_ep(fx, series, 1, 5, AXIS_TV_UNMONITORED, NULL);
	/* Dropped: kept, marked gone, said so. */
	assert_qf(fx, "t", "SELECT gone_at IS NOT NULL FROM series_episode WHERE id = %" G_GINT64_FORMAT, tba);
	text = q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'episodes'"
		" ORDER BY id DESC LIMIT 1", series);
	assert_contains(text, "2 new episodes");
	assert_contains(text, "S01E02 is now S01E04");
	assert_contains(text, "each keeps its grabs, files and history");
	assert_contains(text, "No longer listed: S02E04");

	/* Listed again: it comes back, the same row. */
	refetch_season(fx, series, 2, "{\"number\":2,\"name\":\"Season 2\",\"episodes\":["
		"{\"number\":1,\"id\":\"9201\",\"name\":\"Return\",\"air_date\":\"2026-11-06\"},"
		"{\"number\":2,\"id\":\"9202\",\"name\":\"Storm\",\"air_date\":\"2026-11-13\"},"
		"{\"number\":3,\"id\":\"9203\",\"name\":\"Undertow\",\"air_date\":\"2026-11-20\"},"
		"{\"number\":4,\"id\":\"9204\",\"name\":\"To Be Announced\"},"
		"{\"number\":5,\"id\":\"9205\",\"name\":\"Lighthouse\",\"air_date\":\"2026-11-27\"}]}");
	g_assert_cmpuint(sync_series(fx, series), >=, 1);
	g_assert_cmpint(episode_id(fx, series, 2, 4), ==, tba);

	/* A provider that gives no episode ids: episodes known by their place,
	 * counted on the series' page. */
	street = add_series_full(fx, "201", AXIS_TV_MONITOR_ALL, FALSE, FALSE);
	{
		g_autoptr(AxisTvSeries) s = NULL;
		g_autoptr(GPtrArray) episodes = NULL;

		g_assert_true(axis_tv_get(fx->tv, street, &s, &episodes, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(episodes->len, ==, 5);
		g_assert_cmpuint(s->n_by_place, ==, 5);
	}
	g_assert_cmpuint(sync_series(fx, street), ==, 0);

	/* The scheduler follows the metadata for a series whose seasons were
	 * fetched since. */
	exec(fx, "UPDATE series SET synced_at = now() - interval '1 hour'");
	exec(fx, "UPDATE meta_season SET episodes_fetched_at = now()");
	g_assert_cmpuint(schedule(fx).synced, ==, 2);
}

/* ── 6.1 End to end, on the job queue ───────────────────────────── */

#define STORM_WEBDL  "Harbour.Lights.S02E02.1080p.WEB-DL.DDP5.1.H.264-NTb"
#define STORM_HDTV   "Harbour.Lights.S02E02.720p.HDTV.x264-KILLERS"
#define RETURN_WEBDL "Harbour.Lights.S02E01.1080p.WEB-DL.DDP5.1.H.264-NTb"
#define STREET_WEBDL "Fixture.Street.S02E02.1080p.WEB-DL.DDP5.1.H.264-NTb"

static const Rel storm_releases[] = {
	{ STORM_HDTV, 900000000 },
	{ STORM_WEBDL, 1500000000 },
	{ RETURN_WEBDL, 1500000000 },
	{ STREET_WEBDL, 1500000000 }
};

static void
test_end_to_end(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		STORM_WEBDL ".mkv", STORM_WEBDL ".en.srt", "harbour.lights.s02e02.sample.mkv", STORM_WEBDL ".nfo", NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *dir = season_dir(fx, 2);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *kinds = NULL;
	gboolean created = FALSE;
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	gint64 download;
	gint64 import_id;

	set_releases(fx, storm_releases, G_N_ELEMENTS(storm_releases));
	start_queue(fx);
	/* Asked for: the job searches, and grabs. */
	g_assert_true(axis_tv_request_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, storm, "manual", "root", &created,
		&error));
	g_assert_no_error(error);
	g_assert_true(created);
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(*) FROM series_grab WHERE download_id IS NOT NULL", "1",
		20000));
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state ="
		" 'succeeded'", "1", 10000));
	stop_queue(fx);
	/* The one acceptable for that episode, of this series. */
	assert_qf(fx, STORM_WEBDL "|S02E02", "SELECT release_name || '|' || holds FROM series_grab");
	assert_qf(fx, "1", "SELECT count(*) FROM series_grab_episode WHERE open AND episode_id = %" G_GINT64_FORMAT, storm);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_qf(fx, "tv", "SELECT module FROM download");
	assert_qf(fx, "grabbed|4|1|episode", "SELECT outcome || '|' || n_found || '|' || n_accepted || '|' || scope"
		" FROM series_search");
	assert_reason(fx, STORM_HDTV, "not_allowed");
	assert_reason(fx, RETURN_WEBDL, "other_episode");
	assert_qf(fx, "none", "SELECT match FROM series_candidate WHERE name = '" STREET_WEBDL "'");
	assert_ep(fx, series, 2, 2, AXIS_TV_DOWNLOADING, STORM_WEBDL);
	/* Nothing else of the series is touched. */
	assert_ep(fx, series, 2, 1, AXIS_TV_WANTED, NULL);

	/* Progress, then completed where the downloads root is. */
	ref = q(fx, "SELECT client_ref FROM download");
	axis_test_download_fake_set(fx->fake, ref, "downloading", 1600000000, NULL, NULL);
	poll(fx);
	assert_ep(fx, series, 2, 2, AXIS_TV_DOWNLOADING, "40%");
	write_download(fx, STORM_WEBDL, files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 1500000000, "/data/downloads/" STORM_WEBDL, NULL);
	poll(fx);
	/* The follow-up records it and asks for its import. */
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	assert_ep(fx, series, 2, 2, AXIS_TV_TO_IMPORT, STORM_WEBDL);
	download = qi(fx, "SELECT id FROM download");
	import_id = qi(fx, "SELECT id FROM import WHERE download_id = %" G_GINT64_FORMAT, download);

	/* Imported, named, linked; the Usenet download removed. */
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S02E02 - Storm [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, storm);
	assert_qf(fx, "webdl_1080p|" STORM_WEBDL, "SELECT quality || '|' || release_name FROM series_file");
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab");
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE open");
	assert_qf(fx, "done", "SELECT client_removal FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", ref), ==, 1);
	assert_qf(fx, "sample", "SELECT reasons->0->>'c' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%sample.mkv'", import_id);
	/* Its subtitle beside it. */
	{
		g_autofree gchar *sub = g_build_filename(dir, "Harbour Lights (2024) - S02E02 - Storm [WEB-DL 1080p][EAC3 5.1]"
			"[x264]-NTb.en.srt", NULL);

		g_assert_true(g_file_test(sub, G_FILE_TEST_IS_REGULAR));
	}
	/* In the library, below the profile's cutoff (Balanced: BluRay). */
	assert_ep(fx, series, 2, 2, AXIS_TV_UPGRADE_WANTED, "In the library as");

	/* The history tells it. */
	kinds = q(fx, "SELECT string_agg(DISTINCT kind, ',') FROM series_event WHERE series_id = %" G_GINT64_FORMAT, series);
	g_assert_cmpstr(kinds, ==, "added,completed,grabbed,imported,searched");
	assert_qf(fx, "root", "SELECT by_user FROM series_event WHERE kind = 'searched' ORDER BY id LIMIT 1");
}

/* add-indexer-newznab task 4.7; spec: Without Prowlarr: a native Usenet
 * indexer alone finds the episode by its TVDB identifier, season and
 * number, and the release is fetched from it and sent */
static void
test_end_to_end_native(Fixture *fx, gconstpointer data)
{
	g_autoptr(GString) items = g_string_new(NULL);
	g_autofree gchar *feed = NULL;
	g_autofree gchar *query = NULL;
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	AxisAcquireSearchReport report;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(storm_releases); i++)
		g_string_append_printf(items, "<item><title>%s</title><guid>@ORIGIN@/details/s%u</guid>"
			"<pubDate>Fri, 13 Nov 2026 10:00:00 +0000</pubDate>"
			"<enclosure url=\"@FILES@@BASE@/api?t=get&amp;id=nzb-s%u&amp;apikey=@KEY@\" length=\"%" G_GINT64_FORMAT
			"\" type=\"application/x-nzb\"/><newznab:attr name=\"category\" value=\"5040\"/>"
			"<newznab:attr name=\"size\" value=\"%" G_GINT64_FORMAT "\"/><newznab:attr name=\"tvdbid\" value=\"360002\"/>"
			"</item>", storm_releases[i].title, i, i, storm_releases[i].size, storm_releases[i].size);
	feed = axis_test_newznab_feed(items->str, 0, 0, 0, 0);
	axis_test_newznab_set_search(fx->nzb, NULL, feed);
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, storm);
	g_assert_true(report.searched);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, STORM_WEBDL "|S02E02", "SELECT release_name || '|' || holds FROM series_grab");
	assert_qf(fx, "grabbed|4|1|episode", "SELECT outcome || '|' || n_found || '|' || n_accepted || '|' || scope"
		" FROM series_search");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	/* By its TVDB identifier, season and number, in its TV categories; the
	 * file from the indexer; Prowlarr asked nothing. */
	query = axis_test_newznab_last_search(fx->nzb);
	g_assert_cmpstr(query, ==, "t=tvsearch&tvdbid=360002&season=2&ep=2&cat=5000&extended=1&limit=100&offset=0&apikey="
		NZB_KEY);
	g_assert_cmpuint(axis_test_newznab_n_files(fx->nzb), ==, 1);
	g_assert_cmpuint(axis_test_newznab_n_bad(fx->nzb), ==, 0);
	g_assert_cmpuint(axis_test_prowlarr_n_requests(fx->prowlarr), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_search WHERE coalesce(how, '') LIKE '%%" NZB_KEY "%%'");
	assert_ep(fx, series, 2, 2, AXIS_TV_DOWNLOADING, STORM_WEBDL);
}

/* ── 6.1, 6.3 A season pack ─────────────────────────────────────── */

#define PACK_S01      "Harbour.Lights.S01.1080p.BluRay.x264-DEMAND"
#define PACK_S01_S02  "Harbour.Lights.S01-S02.1080p.BluRay.x264-DEMAND"
#define PACK_S02      "Harbour.Lights.S02.1080p.WEB-DL.DDP5.1.H.264-NTb"
#define ARRIVAL_WEBDL "Harbour.Lights.S01E01.1080p.WEB-DL.DDP5.1.H.264-NTb"

static void
test_season_pack(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ ARRIVAL_WEBDL, 1500000000 },
		{ PACK_S01, 12000000000 },
		{ PACK_S01_S02, 20000000000 }
	};
	static const gchar *const files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-DEMAND.mkv",
		"Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-DEMAND.mkv",
		"Harbour.Lights.S01.Making.Of.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01.1080p.BluRay.x264-DEMAND.nfo",
		NULL
	};
	g_autofree gchar *ref = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	gint64 series = add_series(fx);
	gint64 import_id;
	AxisAcquireSearchReport report;
	gint i;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	/* The whole season, and nothing that is not. */
	assert_qf(fx, PACK_S01 "|S01|season|1", "SELECT release_name || '|' || holds || '|' || scope || '|' || season_number"
		" FROM series_grab");
	assert_reason(fx, ARRIVAL_WEBDL, "not_season");
	assert_reason(fx, PACK_S01_S02, "not_season");
	assert_qf(fx, "4", "SELECT count(*) FROM series_grab_episode WHERE open");
	for (i = 1; i <= 4; i++)
		assert_ep(fx, series, 1, i, AXIS_TV_DOWNLOADING, PACK_S01);
	assert_ep(fx, series, 2, 1, AXIS_TV_WANTED, NULL);
	assert_qf(fx, "season", "SELECT scope FROM series_search");
	/* Spec: Overlap: the pack in flight, a single episode of it is not
	 * grabbed (not even searched for). */
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 1, 1));
	g_assert_cmpstr(report.skipped, ==, "a grab of it is in flight");
	g_assert_cmpuint(n_adds(fx), ==, 1);

	/* It arrives with the season's four files, an extra and an .nfo. */
	ref = q(fx, "SELECT client_ref FROM download");
	write_download(fx, PACK_S01, files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 12000000000, "/data/downloads/" PACK_S01, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT id FROM import");
	assert_import(fx, import_id, "imported");

	/* Each file to its episode, in the season's folder; the extra left. */
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E02 - Low Tide [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E03 - High Water (1) [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E04 - High Water (2) [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv");
	for (i = 1; i <= 4; i++) {
		assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
			episode_id(fx, series, 1, i));
		assert_ep(fx, series, 1, i, AXIS_TV_IN_LIBRARY, "In the library as");
	}
	assert_qf(fx, "4", "SELECT count(*) FROM series_file");
	assert_qf(fx, "unmatched", "SELECT reasons->0->>'c' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%Making.Of%%'", import_id);
	assert_qf(fx, "f", "SELECT accepted FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%Making.Of%%'", import_id);
	/* Every wanted file is in: the grab is done, the download removed. */
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", ref), ==, 1);
	assert_qf(fx, "imported", "SELECT state FROM download");
}

/* ── A part of a season, several seasons, a list (parsing, A1) ──── */

#define PART_S02_1 "Harbour.Lights.S02.Part.1.1080p.WEB-DL.DD5.1.x264-GROUP"
#define PART_S02_2 "Harbour.Lights.S02.Part.2.1080p.WEB-DL.DD5.1.x264-GROUP"

/*
 * release-parsing-closer-to-the-arrs, task 2.23; tv scenario A part of a
 * season: a search of season 2 that finds only its two parts takes neither,
 * claims nothing, seeks the season's wanted episodes one by one, and the
 * series' page counts nothing for them.
 */
static void
test_season_parts(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ PART_S02_1, 3000000000 },
		{ PART_S02_2, 3000000000 }
	};
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisTvSeries) s = NULL;
	g_autoptr(GPtrArray) episodes = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *e1 = NULL;
	g_autofree gchar *e2 = NULL;
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 2);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode");
	/* Refused by a fixed rule about the name, with its words. */
	assert_reason(fx, PART_S02_1, "no_match");
	assert_reason(fx, PART_S02_2, "no_match");
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" PART_S02_1 "'");
	assert_contains(text, "it is part 1 of season 2, and its name does not say which episodes that is");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" PART_S02_2 "'");
	assert_contains(text, "it is part 2 of season 2, and its name does not say which episodes that is");
	/* Not a numbering the data lacks: nothing counted, on the search or the
	 * series. */
	assert_qf(fx, "0", "SELECT n_mismatched FROM series_search");
	assert_qf(fx, "0", "SELECT count(*) FROM series_candidate WHERE mismatched");
	g_assert_true(axis_tv_get(fx->tv, series, &s, &episodes, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(s->n_mismatched, ==, 0);
	/* The season's wanted episodes, sought one by one, the latest aired
	 * first. */
	e1 = episode_key(fx, series, 2, 1);
	e2 = episode_key(fx, series, 2, 2);
	expected = g_strdup_printf("%s,%s", e2, e1);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, expected);
}

/*
 * A search of season 1 offered every shape that was once read as season 1
 * (a part, a volume, a joined part, several seasons written apart, several
 * said to be complete, a list): none is taken as season 1, nothing is
 * claimed, and the season's episodes are sought one by one.  The decision of
 * the search itself, not only of the parser (release-parsing-closer-to-the-
 * arrs, A1).
 */
static void
test_season_shapes_search(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *name;
		const gchar *code;
		const gchar *words;
	} shapes[] = {
		{ "Harbour.Lights.S01.Part.1.1080p.WEB-DL.DD5.1.x264-GROUP", "no_match", "it is part 1 of season 1" },
		{ "Harbour.Lights.S01.Vol.1.1080p.WEBRip.x264-GROUP", "no_match", "it is part 1 of season 1" },
		{ "Harbour.Lights.S01.P1.1080p.BluRay.x265-GROUP", "no_match", "it is part 1 of season 1" },
		{ "Harbour Lights S01 Part 2 1080p WEB-DL x264-GROUP", "no_match", "it is part 2 of season 1" },
		{ "Harbour Lights S01 - S07 BluRay 1080p x264-GROUP", "no_match", "it is a pack of season 3, and the episode "
		  "list has no such season" },
		{ "Harbour Lights Season 01 - Season 07 BluRay 1080p x264-GROUP", "no_match", "it is a pack of season 3" },
		{ "Harbour Lights Complete Series S01 S04 1080p BluRay x265-GROUP", "no_match", "it is a pack of season 3" },
		{ "Harbour.Lights.S01.S02.S03.1080p.BluRay.x264-GROUP", "no_match", "it is a pack of season 3" },
		{ "Harbour Lights S01 - S02 BluRay 1080p x264-GROUP", "not_season", "it holds seasons 1 to 2" },
		{ "Harbour Lights S01 S02 S04 1080p BluRay-GROUP", "no_match", "it names seasons 1, 2 and 4 and does not say" }
	};
	Rel rels[G_N_ELEMENTS(shapes)];
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(shapes); i++) {
		rels[i].title = shapes[i].name;
		rels[i].size = 8000000000;
	}
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");
	assert_qf(fx, "0", "SELECT count(*) FROM series_candidate WHERE accepted");
	/* Season 1 is taken from none of them. */
	assert_qf(fx, "0", "SELECT count(*) FROM series_candidate WHERE holds = 'S01'");
	assert_qf(fx, "10", "SELECT count(*) FROM series_candidate WHERE search_id = (SELECT max(id) FROM"
		" series_search)");
	for (i = 0; i < G_N_ELEMENTS(shapes); i++) {
		g_autofree gchar *text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '%s'", shapes[i].name);

		assert_reason(fx, shapes[i].name, shapes[i].code);
		assert_contains(text, shapes[i].words);
	}
	/* The season's four episodes, one by one. */
	assert_qf(fx, "4", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued' AND dedupe_key LIKE"
		" '%%:episode:%%'");
}

/* ── Only releases of something else ────────────────────────────── */

#define LOW_TIDE_WEBDL "Harbour.Lights.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb"

/*
 * An indexer that answers a search of S02E02 with other episodes of the
 * series only (as one does that lists a series' every episode for its
 * identifier): nothing of it was found, the profile judged nothing.  The
 * search ends as one that found nothing, says what the indexers answered,
 * and the episode is wanted, not Needs attention.
 */
static void
test_search_other_episodes_only(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ RETURN_WEBDL, 1500000000 },
		{ ARRIVAL_WEBDL, 1500000000 },
		{ LOW_TIDE_WEBDL, 1500000000 }
	};
	g_autofree gchar *why = NULL;
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 2, 2));
	g_assert_cmpstr(report.outcome, ==, "nothing_found");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "nothing_found|3|0", "SELECT outcome || '|' || n_found || '|' || n_accepted FROM series_search");
	assert_qf(fx, "No release of it was found. The indexers answered with 3 releases of something else: other "
		"episodes (3).", "SELECT outcome_text FROM series_search");
	/* Each release kept with its reason, for the releases page. */
	assert_reason(fx, RETURN_WEBDL, "other_episode");
	assert_reason(fx, ARRIVAL_WEBDL, "other_episode");
	assert_qf(fx, "3", "SELECT count(*) FROM series_candidate");
	g_assert_cmpint(state_of(fx, series, 2, 2, &why), ==, AXIS_TV_WANTED);
	assert_contains(why, "The last search found no release of it.");
}

/*
 * Only another series' releases, which their indexer says are another
 * series: nothing of it was found.  The same release that its indexer says
 * is this series is not certainly something else (indexers file a series
 * under another name), and the search ends as before.
 */
static void
test_search_other_title_only(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ STREET_WEBDL, 1500000000 },
		{ "Fixture.Street.S02E01.720p.HDTV.x264-KILLERS", 900000000 }
	};
	static const gint64 other[] = { 371234, 371234 };
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	AxisAcquireSearchReport report;

	set_releases_ids(fx, NULL, rels, other, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, storm);
	g_assert_cmpstr(report.outcome, ==, "nothing_found");
	assert_qf(fx, "No release of it was found. The indexers answered with 2 releases of something else: not this "
		"series (2).", "SELECT outcome_text FROM series_search");
	assert_qf(fx, "none", "SELECT match FROM series_candidate WHERE name = '" STREET_WEBDL "'");

	/* Said to be this series by its indexer. */
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, storm);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
}

/*
 * Other episodes, and one release of S02E02 that the profile does not allow:
 * the profile judged what was searched for, and the search ends as one whose
 * every release was rejected, with every reason.
 */
static void
test_search_other_episodes_and_rejected(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ STORM_HDTV, 900000000 },
		{ RETURN_WEBDL, 1500000000 },
		{ ARRIVAL_WEBDL, 1500000000 }
	};
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 2, 2));
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, STORM_HDTV, "not_allowed");
	text = q(fx, "SELECT outcome_text FROM series_search");
	assert_contains(text, "3 releases were found and the profile");
	assert_contains(text, "other episodes (2)");
	g_assert_null(strstr(text, "something else"));
}

/*
 * A search of season 1 that finds single episodes of it only (no whole
 * season): nothing of what it asked for was found.  It ends as one that
 * found nothing, and the season's episodes are sought one by one as after
 * any season search that took nothing.
 */
static void
test_search_season_episodes_only(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ ARRIVAL_WEBDL, 1500000000 },
		{ LOW_TIDE_WEBDL, 1500000000 }
	};
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "nothing_found");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, ARRIVAL_WEBDL, "not_season");
	assert_reason(fx, LOW_TIDE_WEBDL, "not_season");
	assert_qf(fx, "No release of it was found. The indexers answered with 2 releases of something else: not the "
		"whole season (2).", "SELECT outcome_text FROM series_search");
	/* The season's four episodes, one by one. */
	assert_qf(fx, "4", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued' AND dedupe_key LIKE"
		" '%%:episode:%%'");
}

/* ── 6.3 A pack only when it fits; the fallback ─────────────────── */

static void
test_pack_fits(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ RETURN_WEBDL, 1500000000 },
		{ STORM_WEBDL, 1500000000 },
		{ PACK_S02, 6000000000 }
	};
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *e1 = NULL;
	g_autofree gchar *e2 = NULL;
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;

	/* Season 2: two aired, wanted; the pack also holds S02E03, which airs
	 * next week (monitored, not wanted): not taken.  The episodes are not
	 * a whole season either.  It runs as the queue runs it, its own job
	 * running meanwhile: that job does not stand for the episodes it falls
	 * back to (it did, and nothing followed). */
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, attempts, dedupe_key, lease_token, lease_expires_at,"
		" started_at) VALUES ('tv.search', 'searches', 'running', 2, 1, 'tv.search:%" G_GINT64_FORMAT ":season:2',"
		" gen_random_uuid(), now() + interval '5 minutes', now())", series);
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 2);
	exec(fx, "DELETE FROM job WHERE state = 'running'");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, PACK_S02, "holds_unwanted");
	assert_reason(fx, RETURN_WEBDL, "not_season");
	assert_reason(fx, STORM_WEBDL, "not_season");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	/* So each wanted episode of the season is sought by itself, the latest
	 * aired first. */
	e1 = episode_key(fx, series, 2, 1);
	e2 = episode_key(fx, series, 2, 2);
	expected = g_strdup_printf("%s,%s", e2, e1);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, expected);
	assert_qf(fx, "manual,manual", "SELECT string_agg(payload->>'cause', ',') FROM job WHERE kind = 'tv.search'");

	/* Asked by a person again, with the series' search queued (it takes
	 * packs only) and the scheduler's search of S02E01 queued behind its
	 * backlog: S02E02 is searched for all the same, and S02E01's search is
	 * raised to a person's priority. */
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, dedupe_key) VALUES ('tv.search', 'searches', 'queued', 2,"
		" 'tv.search:%" G_GINT64_FORMAT ":series')", series);
	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, priority, dedupe_key) VALUES ('tv.search', 'searches',"
		" 'queued', 2, 0, 'tv.search:%" G_GINT64_FORMAT ":%s')", series, e1);
	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, attempts, dedupe_key, lease_token, lease_expires_at,"
		" started_at) VALUES ('tv.search', 'searches', 'running', 2, 1, 'tv.search:%" G_GINT64_FORMAT ":season:2',"
		" gen_random_uuid(), now() + interval '5 minutes', now())", series);
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 2);
	exec(fx, "DELETE FROM job WHERE state = 'running'");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	{
		g_autofree gchar *raised = g_strdup_printf("SELECT priority::text FROM job WHERE dedupe_key = 'tv.search:%"
			G_GINT64_FORMAT ":%s'", series, e1);
		g_autofree gchar *queued_e2 = g_strdup_printf("SELECT count(*)::text FROM job WHERE state = 'queued' AND"
			" dedupe_key = 'tv.search:%" G_GINT64_FORMAT ":%s'", series, e2);

		assert_qf(fx, "10", "%s", raised);
		assert_qf(fx, "1", "%s", queued_e2);
		/* A person's search that meets the scheduler's in the queue's
		 * de-duplication (the scheduler queued it between a look and the
		 * insert) raises it too. */
		exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
		{
			g_autoptr(GError) local = NULL;
			gboolean created = FALSE;

			g_assert_true(axis_tv_request_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 2, 1),
				"scheduled", NULL, &created, &local));
			g_assert_true(created);
			assert_qf(fx, "0", "%s", raised);
			g_assert_true(axis_tv_request_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 2, 1),
				"manual", "root", &created, &local));
			g_assert_no_error(local);
			g_assert_false(created);
			assert_qf(fx, "10", "%s", raised);
		}
	}
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");

	/* Not monitored, S02E03 no longer stands in the way. */
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_tv_set_episode_monitored(fx->tv, series, episode_id(fx, series, 2, 3), FALSE, "root",
			&error));
		g_assert_true(axis_tv_set_episode_monitored(fx->tv, series, episode_id(fx, series, 2, 4), FALSE, "root",
			&error));
		g_assert_no_error(error);
	}
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 2);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, PACK_S02, "SELECT release_name FROM series_grab");
	/* It holds the two it is not monitored for as well. */
	assert_qf(fx, "4", "SELECT count(*) FROM series_grab_episode WHERE open");
}

/* The scheduler's choice between a season and its episodes. */
static void
test_pack_threshold(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *queued = NULL;
	g_autofree gchar *e1 = NULL;
	g_autofree gchar *e3 = NULL;
	g_autofree gchar *e4 = NULL;
	g_autofree gchar *expected = NULL;
	gint64 series = add_series(fx);
	AxisTvScheduleReport report;

	/* Everything wanted, nothing of it in the library: a search of the whole
	 * series first, when asked for at once. */
	{
		g_autoptr(GError) error = NULL;
		gboolean created = FALSE;

		g_assert_true(axis_tv_request_search(fx->tv, series, AXIS_TV_SCOPE_SERIES, 0, "manual", "root", &created,
			&error));
		g_assert_no_error(error);
		g_assert_true(created);
		queued = queued_searches(fx, series);
		g_assert_cmpstr(queued, ==, "series");
		exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	}

	/* The scheduler: a season with every aired episode wanted is one
	 * search, the latest aired first. */
	report = schedule(fx);
	g_assert_cmpuint(report.considered, ==, 6);
	g_assert_cmpuint(report.due, ==, 6);
	g_assert_cmpuint(report.queued, ==, 2);
	g_assert_cmpuint(report.seasons, ==, 2);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:2,season:1");
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");

	/* One of season 1 searched a while ago and waiting: three of four is
	 * below a threshold of 100 %, so each episode by itself; at most three
	 * searches of one series a run. */
	set(fx, AXIS_TV_SETTING_PACK_SHARE, "100");
	exec(fx, "UPDATE series_episode SET next_search_at = to_timestamp(%" G_GINT64_FORMAT ") + interval '1 hour',"
		" last_search_at = to_timestamp(%" G_GINT64_FORMAT ") - interval '1 hour' WHERE id = %" G_GINT64_FORMAT,
		NOW_US / G_USEC_PER_SEC, NOW_US / G_USEC_PER_SEC, episode_id(fx, series, 1, 2));
	report = schedule(fx);
	g_assert_cmpuint(report.due, ==, 5);
	g_assert_cmpuint(report.queued, ==, 3);
	g_assert_cmpuint(report.seasons, ==, 1);
	e3 = episode_key(fx, series, 1, 3);
	e4 = episode_key(fx, series, 1, 4);
	e1 = episode_key(fx, series, 1, 1);
	expected = g_strdup_printf("season:2,%s,%s", e3, e4);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, expected);
	/* Queued already: not twice. */
	report = schedule(fx);
	g_assert_cmpuint(report.queued, ==, 1);
	g_clear_pointer(&queued, g_free);
	queued = q(fx, "SELECT substr(dedupe_key, length('tv.search:%" G_GINT64_FORMAT ":') + 1) FROM job"
		" WHERE kind = 'tv.search' ORDER BY id DESC LIMIT 1", series);
	g_assert_cmpstr(queued, ==, e1);

	/* At most tv.searches_per_run a run. */
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	set(fx, AXIS_TV_SETTING_PER_RUN, "1");
	report = schedule(fx);
	g_assert_cmpuint(report.queued, ==, 1);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:2");
}

/* ── A pack and the profile's limit for any release ─────────────── */

#define GIB           G_GINT64_CONSTANT(1073741824)
#define KEEPERS_PACK  "Harbour.Lights.S01.1080p.BluRay.x264-KEEPERS"
#define KEEPERS_E01   "Harbour.Lights.S01E01.1080p.WEB-DL.DDP5.1.H.264-KEEPERS"
#define KEEPERS_E02   "Harbour.Lights.S01E02.1080p.WEB-DL.DDP5.1.H.264-KEEPERS"
#define KEEPERS_E03   "Harbour.Lights.S01E03.1080p.WEB-DL.DDP5.1.H.264-KEEPERS"
#define KEEPERS_E04   "Harbour.Lights.S01E04.1080p.WEB-DL.DDP5.1.H.264-KEEPERS"
#define KEEPERS_EDGE  "Harbour.Lights.S01E01.1080p.BluRay.x264-EDGE"
#define KEEPERS_ABOVE "Harbour.Lights.S01E01.1080p.BluRay.x264-ABOVE"

/* The built-in profiles in the database as the code defines them, as the
 * daemon writes them at its start (the migration's Balanced 1080p is of
 * 25000 MiB for any release, the code's of 24 GiB), with the limit checked. */
static void
builtins_as_the_code(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_quality_store_sync_builtins(fx->t->pool, NULL, &error));
	g_assert_no_error(error);
	assert_qf(fx, "24576", "SELECT definition::jsonb->>'max_size_mb' FROM quality_profile WHERE slug = 'balanced'");
}

/*
 * Spec: Season pack.  Season 1 of four episodes, every one aired and wanted,
 * under the built-in Balanced 1080p (24 GiB for any release; the series
 * states no runtime, so that limit is the only one): a pack of 30 GiB is the
 * size of its four episodes one by one and is grabbed by the season search,
 * and no episode is searched for by itself.  It was refused as over the
 * limit, and the season then came episode by episode.
 */
static void
test_pack_over_one_release_limit(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ KEEPERS_E01, 2000000000 },
		{ KEEPERS_E02, 2000000000 },
		{ KEEPERS_PACK, 30 * GIB },
		{ KEEPERS_E03, 2000000000 },
		{ KEEPERS_E04, 2000000000 }
	};
	g_autofree gchar *queued = NULL;
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;

	builtins_as_the_code(fx);
	assert_qf(fx, "balanced", "SELECT p.slug FROM series s JOIN quality_profile p ON p.id = s.quality_profile_id"
		" WHERE s.id = %" G_GINT64_FORMAT, series);
	assert_qf(fx, "0", "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT
		" AND coalesce(runtime_minutes, 0) > 0", series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, KEEPERS_PACK "|S01|season", "SELECT release_name || '|' || holds || '|' || scope FROM series_grab");
	assert_qf(fx, "true|", "SELECT accepted || '|' || coalesce((SELECT string_agg(r->>'c', ',') FROM"
		" jsonb_array_elements(reasons) r), '') FROM series_candidate WHERE name = '" KEEPERS_PACK "'");
	assert_reason(fx, KEEPERS_E01, "not_season");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_qf(fx, "4", "SELECT count(*) FROM series_grab_episode WHERE open");
	/* No fallback: no episode of the season is searched for by itself. */
	queued = queued_searches(fx, series);
	g_assert_null(queued);
	assert_ep(fx, series, 1, 1, AXIS_TV_DOWNLOADING, KEEPERS_PACK);
	assert_ep(fx, series, 1, 4, AXIS_TV_DOWNLOADING, KEEPERS_PACK);
}

/*
 * The same season, with a pack above four times the limit: refused as over
 * the limit, in words that give the limit for each episode and for the four,
 * and the season falls back to its episodes, as before.  Another profile
 * tried on what the search found ("which profile would take them") counts
 * the four episodes too.  A single episode keeps the limit once, to the
 * byte and in the words it had.
 */
static void
test_pack_over_four_times_the_limit(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ KEEPERS_PACK, 100 * GIB }
	};
	static const Rel singles[] = {
		{ KEEPERS_ABOVE, 24 * GIB + 1048576 },
		{ KEEPERS_EDGE, 24 * GIB }
	};
	g_autoptr(AxisTvReleases) releases = NULL;
	g_autoptr(GPtrArray) tries = NULL;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *single_text = NULL;
	gint64 series = add_series(fx);
	gint64 profile;
	const AxisAcquireProfileTry *attempt;
	AxisAcquireSearchReport report;

	builtins_as_the_code(fx);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, KEEPERS_PACK, "over_limit");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
		KEEPERS_PACK "' AND r->>'c' = 'over_limit'");
	g_assert_cmpstr(text, ==, "100\302\240GiB is above this profile's limit for any release, 24\302\240GiB for each "
		"episode: 96\302\240GiB for the 4 episodes it holds");
	/* Each wanted episode of the season is sought by itself. */
	assert_qf(fx, "4", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued'"
		" AND dedupe_key LIKE 'tv.search:%" G_GINT64_FORMAT ":episode:%%'", series);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND dedupe_key NOT LIKE '%%:episode:%%'");

	/* Which profile would take them: Best 1080p's 60 GiB, four times, is
	 * 240 GiB; Balanced's 96 GiB is not enough, and says so. */
	g_assert_true(axis_tv_get_releases(fx->tv, series, 0, 1, &releases, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(releases->candidates->len, ==, 1);
	profile = qi(fx, "SELECT id FROM quality_profile WHERE slug = 'best_1080p'");
	g_array_append_val(ids, profile);
	profile = qi(fx, "SELECT id FROM quality_profile WHERE slug = 'balanced'");
	g_array_append_val(ids, profile);
	g_assert_true(axis_tv_try_profiles(fx->tv, series, releases->search->id, releases->candidates, ids, &tries,
		&error));
	g_assert_no_error(error);
	g_assert_cmpuint(tries->len, ==, 2);
	attempt = g_ptr_array_index(tries, 0);
	g_assert_cmpuint(attempt->n_accepted, ==, 1);
	attempt = g_ptr_array_index(tries, 1);
	g_assert_cmpuint(attempt->n_accepted, ==, 0);
	g_assert_cmpstr(attempt->reason, ==, text);

	/* The fallback's search of S01E01: a single episode at the limit is
	 * taken, one a mebibyte above it is not, in the words of old. */
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	set_releases(fx, singles, G_N_ELEMENTS(singles));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 1, 1));
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, KEEPERS_EDGE "|S01E01", "SELECT release_name || '|' || holds FROM series_grab");
	assert_reason(fx, KEEPERS_ABOVE, "over_limit");
	single_text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
		KEEPERS_ABOVE "' AND r->>'c' = 'over_limit'");
	g_assert_cmpstr(single_text, ==, "24.001\302\240GiB is above this profile's 24\302\240GiB limit for any release");
}

/* ── A new profile, and the searches queued with the old one ──── */

#define REPLAN_PACK "Harbour.Lights.S01.1080p.WEB-DL.DDP5.1.H.264-REPLANNED"

/* Only season 1 of the series wanted (the other seasons not monitored), under
 * 4K, which allows no 1080p, and the indexer answers with a 1080p pack of
 * it, which Balanced takes. */
static void
replan_setup(
	Fixture *fx,
	gint64   series
){
	static const Rel rels[] = { { REPLAN_PACK, 8000000000 } };

	exec(fx, "UPDATE series_episode SET monitored = false WHERE series_id = %" G_GINT64_FORMAT
		" AND season_number <> 1", series);
	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE slug = 'uhd') WHERE id = %"
		G_GINT64_FORMAT, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
}

/* The series' quality profile changed by root to the profile @slug, as the
 * series' settings card does. */
static AxisTvEdited
edit_profile(
	Fixture     *fx,
	gint64       series,
	const gchar *slug
){
	g_autoptr(GError) error = NULL;
	AxisTvEdited edited;
	AxisTvSpec spec;

	memset(&spec, 0, sizeof(spec));
	memset(&edited, 0, sizeof(edited));
	spec.profile_id = qi(fx, "SELECT id FROM quality_profile WHERE slug = '%s'", slug);
	spec.root_id = fx->root_id;
	spec.monitor = AXIS_TV_MONITOR_ALL;
	spec.user = "root";
	g_assert_true(axis_tv_edit_full(fx->tv, series, &spec, 0, -1, &edited, &error));
	g_assert_no_error(error);
	g_assert_true(edited.profile_changed);
	return edited;
}

/* The history line of the series' latest change of profile. */
static gchar *
changed_text(
	Fixture *fx,
	gint64   series
){
	return q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'changed'"
		" ORDER BY id DESC LIMIT 1", series);
}

static gchar *
profile_name(
	Fixture     *fx,
	const gchar *slug
){
	return q(fx, "SELECT name FROM quality_profile WHERE slug = '%s'", slug);
}

/*
 * Spec: A new quality profile searches again, scenario Searches queued with
 * the old profile.  The series' first search, of season 1, finds a pack
 * that 4K refuses and queues each episode by itself; Balanced a moment later
 * withdraws those four, searches the season whole again, and the history
 * counts what is queued.  That search takes the pack.
 */
static void
test_profile_change_season_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;
	AxisTvEdited edited;

	replan_setup(fx, series);
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "added", "root", NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, REPLAN_PACK, "not_allowed");
	assert_qf(fx, "4|added", "SELECT count(*) || '|' || string_agg(DISTINCT payload->>'cause', ',') FROM job"
		" WHERE kind = 'tv.search' AND state = 'queued' AND dedupe_key LIKE '%%:episode:%%'");
	assert_qf(fx, "season|1", "SELECT DISTINCT (payload->>'from_scope') || '|' || (payload->>'from_item') FROM job"
		" WHERE kind = 'tv.search' AND state = 'queued'");

	edited = edit_profile(fx, series, "balanced");
	g_assert_cmpuint(edited.searches, ==, 1);
	g_assert_cmpuint(edited.withdrawn, ==, 4);
	g_assert_cmpuint(edited.waiting, ==, 0);
	g_assert_cmpuint(edited.running, ==, 0);
	/* The four withdrawn, the season queued whole with the new profile. */
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	assert_qf(fx, "profile|root", "SELECT (payload->>'cause') || '|' || (payload->>'user') FROM job"
		" WHERE kind = 'tv.search' AND state = 'queued'");
	assert_qf(fx, "4", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'cancelled'"
		" AND dedupe_key LIKE '%%:episode:%%'");
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. 1 search is queued for its wanted episodes "
		"with it, in place of 4 queued with the old one.", balanced);
	g_assert_cmpstr(text, ==, expected);

	/* That search (its job's work): the pack, with Balanced. */
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "profile", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, REPLAN_PACK "|S01|season", "SELECT release_name || '|' || holds || '|' || scope FROM series_grab");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	/* (Its job, run here by hand, is still queued.)  No episode by itself. */
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
}

/*
 * Spec: the same requirement, scenario A person's own searches.  root's
 * Search now of season 1 finds the pack that 4K refuses and queues each
 * episode by itself; root also asks for S02E01 by itself.  Balanced then
 * withdraws the four and asks for root's search of the season again, as
 * root's; S02E01 stays queued, and the history says it runs with the new
 * profile.  Back to 4K, nothing new is queued, and the history says that two
 * searches are queued already, never that nothing is wanted.
 */
static void
test_profile_change_person(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *e201 = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	g_autofree gchar *uhd = profile_name(fx, "uhd");
	gint64 series = add_series(fx);
	gint64 s02e01;
	AxisAcquireSearchReport report;
	AxisTvEdited edited;
	gboolean created = FALSE;

	replan_setup(fx, series);
	s02e01 = episode_id(fx, series, 2, 1);
	exec(fx, "UPDATE series_episode SET monitored = true WHERE id = %" G_GINT64_FORMAT, s02e01);
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_qf(fx, "4|manual|season", "SELECT count(*) || '|' || string_agg(DISTINCT payload->>'cause', ',') || '|' ||"
		" string_agg(DISTINCT payload->>'from_scope', ',') FROM job WHERE kind = 'tv.search' AND state = 'queued'");
	g_assert_true(axis_tv_request_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, s02e01, "manual", "root", &created,
		&error));
	g_assert_no_error(error);
	g_assert_true(created);

	edited = edit_profile(fx, series, "balanced");
	g_assert_cmpuint(edited.searches, ==, 1);
	g_assert_cmpuint(edited.withdrawn, ==, 4);
	g_assert_cmpuint(edited.waiting, ==, 1);
	g_assert_cmpuint(edited.running, ==, 0);
	e201 = episode_key(fx, series, 2, 1);
	expected = g_strdup_printf("%s,season:1", e201);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, expected);
	/* root's search of the season again, as root's: it passes a held
	 * series' hold as the first did. */
	assert_qf(fx, "manual|root", "SELECT (payload->>'cause') || '|' || (payload->>'user') FROM job"
		" WHERE kind = 'tv.search' AND state = 'queued' AND dedupe_key LIKE '%%:season:1'");
	text = changed_text(fx, series);
	g_free(expected);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. 1 search is queued for its wanted episodes "
		"with it, in place of 4 queued with the old one. 1 search for it was queued already, and runs with it.",
		balanced);
	g_assert_cmpstr(text, ==, expected);

	/* Back to 4K: both are a person's own now, and stay; nothing is new. */
	edited = edit_profile(fx, series, "uhd");
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.withdrawn, ==, 0);
	g_assert_cmpuint(edited.waiting, ==, 2);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_free(expected);
	expected = g_strdup_printf("%s,season:1", e201);
	g_assert_cmpstr(queued, ==, expected);
	g_free(text);
	text = changed_text(fx, series);
	g_free(expected);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. No new search is queued. 2 searches for it "
		"were queued already, and run with it.", uhd);
	g_assert_cmpstr(text, ==, expected);
}

/* The fake Prowlarr was asked one more search than @data's count. */
typedef struct
{
	Fixture *fx;
	guint    before;
} Asked;

static gboolean
asked(gpointer data)
{
	Asked *a = data;

	return axis_test_prowlarr_n_searches(a->fx->prowlarr) > a->before;
}

/* The indexer is waited for longer than by default, and answers the
 * searches after the next one only when the test lets them go
 * (axis_test_prowlarr_set_answered()): a change is made while a search
 * waits for its answer.  The count of searches so far. */
static guint
hold_searches(Fixture *fx)
{
	AxisIndexerTuning tuning;
	guint before = axis_test_prowlarr_n_searches(fx->prowlarr);

	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 30000;
	tuning.wait_ms = 30000;
	axis_indexers_set_tuning(fx->indexers, &tuning);
	axis_test_prowlarr_set_answered(fx->prowlarr, (gint)before);
	/* The next search asks the indexer: what the layer kept is forgotten. */
	axis_test_db_exec(fx->t->db, "UPDATE indexer_search SET expires_at = now() - interval '1 second'");
	return before;
}

/*
 * Spec: the same requirement, scenario A search running.  The season's
 * search runs (its job holds it) with 4K when the profile becomes Balanced:
 * nothing new is queued, the history says the running search searches
 * again; it ends with the pack refused, searches the season again at once
 * with Balanced, and takes the pack, and no episode is searched for by
 * itself.
 */
static void
test_profile_change_running(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	gint64 series = add_series(fx);
	AxisTvEdited edited;
	gboolean created = FALSE;
	Asked a;

	replan_setup(fx, series);
	/* The change is made while the search waits for the indexer. */
	a.fx = fx;
	a.before = hold_searches(fx);
	start_queue(fx);
	g_assert_true(axis_tv_request_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "added", "root", &created, &error));
	g_assert_no_error(error);
	g_assert_true(created);
	g_assert_true(axis_test_pump_until(asked, &a, AXIS_TEST_WAIT_MS));
	assert_qf(fx, "running", "SELECT state FROM job WHERE kind = 'tv.search'");

	edited = edit_profile(fx, series, "balanced");
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.withdrawn, ==, 0);
	g_assert_cmpuint(edited.waiting, ==, 0);
	g_assert_cmpuint(edited.running, ==, 1);
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. No new search is queued. 1 search for it "
		"is running, begun with the old profile; it searches again with the new one if the old one accepts nothing "
		"it found.", balanced);
	g_assert_cmpstr(text, ==, expected);

	axis_test_prowlarr_set_answered(fx->prowlarr, -1);
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT state FROM job WHERE kind = 'tv.search'", "succeeded",
		20000));
	stop_queue(fx);
	assert_qf(fx, "season|added|none_acceptable,season|profile|grabbed", "SELECT string_agg(scope || '|' || cause || '|'"
		" || outcome, ',' ORDER BY id) FROM series_search");
	assert_qf(fx, REPLAN_PACK "|S01|season", "SELECT release_name || '|' || holds || '|' || scope FROM series_grab");
	assert_qf(fx, "1", "SELECT count(*) FROM job WHERE kind = 'tv.search'");
	/* Its job says that it searched again: it does not search a third time. */
	assert_qf(fx, "true", "SELECT payload->>'searched_again' FROM job WHERE kind = 'tv.search'");
	g_assert_cmpuint(n_adds(fx), ==, 1);
}

#define REPLAN_EPISODE "Harbour.Lights.S01E01.1080p.HDTV.x264-REPLANNED"

/* The search floor of an episode, and how long after its last search the
 * next one is due ("NULL" when it is due at once). */
static gchar *
pace_of(
	Fixture *fx,
	gint64   episode
){
	return q(fx, "SELECT search_floor_s || '|' || coalesce(extract(epoch FROM next_search_at - last_search_at)::bigint"
		"::text, 'NULL') FROM series_episode WHERE id = %" G_GINT64_FORMAT, episode);
}

/*
 * A search that searches again with a new profile, and both profiles refuse
 * what it found: the first profile's verdict, given after the change, earns
 * no wait, so the episode waits one floor and the floor is doubled once, as
 * after the change's own search.  Then a second change while it searches
 * again (or after an earlier attempt of its job did): it does not search
 * again, the history of that change says so, and the episode is due at
 * once, for the scheduler to search with the newest profile.
 *
 * S01E01 is the only wanted episode; the indexer answers with an HDTV
 * 1080p release of it, which 4K and Small 1080p refuse and Balanced takes.
 */
static void
test_profile_change_again_once(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { REPLAN_EPISODE, 2000000000 } };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *pace = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *e101 = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	gint64 series = add_series(fx);
	gint64 s01e01 = episode_id(fx, series, 1, 1);
	AxisTvScheduleReport scheduled;
	AxisTvEdited edited;
	gboolean created = FALSE;
	Asked a;

	exec(fx, "UPDATE series_episode SET monitored = (id = %" G_GINT64_FORMAT ") WHERE series_id = %" G_GINT64_FORMAT,
		s01e01, series);
	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE slug = 'uhd') WHERE id = %"
		G_GINT64_FORMAT, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));

	/* 4K, then Small 1080p while it searches: it searches again, refused
	 * again, and paced once from the base floor of six hours. */
	a.fx = fx;
	a.before = hold_searches(fx);
	start_queue(fx);
	g_assert_true(axis_tv_request_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, s01e01, "added", "root", &created,
		&error));
	g_assert_no_error(error);
	g_assert_true(created);
	g_assert_true(axis_test_pump_until(asked, &a, AXIS_TEST_WAIT_MS));
	edited = edit_profile(fx, series, "space_saver");
	g_assert_cmpuint(edited.running, ==, 1);
	g_assert_cmpuint(edited.running_again, ==, 0);
	axis_test_prowlarr_set_answered(fx->prowlarr, -1);
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT state FROM job WHERE kind = 'tv.search'", "succeeded",
		20000));
	assert_qf(fx, "episode|added|none_acceptable,episode|profile|none_acceptable", "SELECT string_agg(scope || '|' ||"
		" cause || '|' || outcome, ',' ORDER BY id) FROM series_search");
	pace = pace_of(fx, s01e01);
	g_assert_cmpstr(pace, ==, "43200|21600");

	/* A job that searched again already (its payload says so, as the job
	 * above now does, or as after a first attempt that did), with Small
	 * 1080p, and Balanced while it searches.  (A search again is answered
	 * from the indexer layer's store of the first one's answer, so it is not
	 * held at the indexer: this job stands for one searching again.) */
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	a.before = hold_searches(fx);
	exec(fx, "INSERT INTO job (kind, queue, payload, priority, max_attempts, dedupe_key) VALUES ('tv.search', 'searches',"
		" jsonb_build_object('series', %" G_GINT64_FORMAT ", 'scope', 'episode', 'item', %" G_GINT64_FORMAT ", 'cause',"
		" 'added', 'user', 'root', 'searched_again', true), 10, 2, 'tv.search:%" G_GINT64_FORMAT ":episode:%"
		G_GINT64_FORMAT "')", series, s01e01, series, s01e01);
	g_assert_true(axis_test_pump_until(asked, &a, AXIS_TEST_WAIT_MS));
	edited = edit_profile(fx, series, "balanced");
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.running, ==, 1);
	g_assert_cmpuint(edited.running_again, ==, 1);
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. No new search is queued. 1 search for it "
		"searched again already, after an earlier change of profile, and does not search again.", balanced);
	g_assert_cmpstr(text, ==, expected);
	axis_test_prowlarr_set_answered(fx->prowlarr, -1);
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT state FROM job WHERE kind = 'tv.search'", "succeeded",
		20000));
	stop_queue(fx);
	/* It did not search again with Balanced; Small 1080p's verdict, given
	 * after the change, earns no wait: due at once, at the base floor. */
	assert_qf(fx, "episode|added|none_acceptable,episode|profile|none_acceptable,episode|added|none_acceptable",
		"SELECT string_agg(scope || '|' || cause || '|' || outcome, ',' ORDER BY id) FROM series_search");
	g_free(pace);
	pace = pace_of(fx, s01e01);
	g_assert_cmpstr(pace, ==, "21600|NULL");
	g_assert_true(axis_tv_run_schedule(fx->tv, &scheduled, &error));
	g_assert_no_error(error);
	queued = queued_searches(fx, series);
	e101 = episode_key(fx, series, 1, 1);
	g_assert_cmpstr(queued, ==, e101);
	g_assert_cmpuint(n_adds(fx), ==, 0);
}

/*
 * Finding of a review: a held (migrated) series, and root's search of season
 * 1 that queued its episodes one by one is still running (its job, put
 * there by hand, as a change saved after its last look finds it).  A new
 * profile keeps root's four episode searches: that search cannot be asked
 * for again while it runs, and nothing else searches a held series.  Once
 * it has ended, the next change withdraws them and asks for root's search
 * of the season again, and the history says that the hold is why Axis
 * queued nothing of its own.
 */
static void
test_profile_change_held_running(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	g_autofree gchar *uhd = profile_name(fx, "uhd");
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;
	AxisTvEdited edited;

	replan_setup(fx, series);
	exec(fx, "UPDATE series SET search_hold = 'brought' WHERE id = %" G_GINT64_FORMAT, series);
	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, attempts, dedupe_key, lease_token, lease_expires_at,"
		" started_at, payload) VALUES ('tv.search', 'searches', 'running', 2, 1, 'tv.search:%" G_GINT64_FORMAT
		":season:1', gen_random_uuid(), now() + interval '5 minutes', now(), '{\"cause\": \"manual\","
		" \"user\": \"root\"}')", series);
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_qf(fx, "4|manual|season", "SELECT count(*) || '|' || string_agg(DISTINCT payload->>'cause', ',') || '|' ||"
		" string_agg(DISTINCT payload->>'from_scope', ',') FROM job WHERE kind = 'tv.search' AND state = 'queued'");

	edited = edit_profile(fx, series, "balanced");
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.asked_again, ==, 0);
	g_assert_cmpuint(edited.withdrawn, ==, 0);
	g_assert_cmpuint(edited.waiting, ==, 4);
	g_assert_cmpuint(edited.running, ==, 1);
	g_assert_false(edited.cannot_search);
	assert_qf(fx, "4|0", "SELECT count(*) FILTER (WHERE state = 'queued') || '|' || count(*) FILTER (WHERE state ="
		" 'cancelled') FROM job WHERE kind = 'tv.search'");
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. The series was migrated and is held, so "
		"Axis queues no search of its own. 4 searches for it were queued already, and run with it.", balanced);
	g_assert_true(g_str_has_prefix(text, expected));

	/* root's search of the season has ended. */
	exec(fx, "DELETE FROM job WHERE state = 'running'");
	edited = edit_profile(fx, series, "uhd");
	g_assert_cmpuint(edited.searches, ==, 1);
	g_assert_cmpuint(edited.asked_again, ==, 1);
	g_assert_cmpuint(edited.withdrawn, ==, 4);
	g_assert_cmpuint(edited.waiting, ==, 0);
	g_assert_cmpuint(edited.running, ==, 0);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	assert_qf(fx, "manual|root", "SELECT (payload->>'cause') || '|' || (payload->>'user') FROM job"
		" WHERE kind = 'tv.search' AND state = 'queued'");
	g_free(text);
	text = changed_text(fx, series);
	g_free(expected);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. The series was migrated and is held, so "
		"Axis queues no search of its own. 1 search that someone asked for is queued again with it. The 4 searches "
		"queued with the old one were withdrawn.", uhd);
	g_assert_cmpstr(text, ==, expected);
}

/*
 * Finding of a review: the series' destination is offline when its profile
 * changes.  The four episode searches that 4K queued are withdrawn all the
 * same (run now, each would fail and put its episode off by the floor),
 * nothing of Axis's own is queued, and the history says why and when Axis
 * searches, never that nothing is wanted.  Once the destination is back,
 * the scheduler searches the season whole.
 */
static void
test_profile_change_offline(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	g_autofree gchar *root = q(fx, "SELECT name FROM library_root WHERE id = %" G_GINT64_FORMAT, fx->root_id);
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;
	AxisTvScheduleReport scheduled;
	AxisTvEdited edited;

	replan_setup(fx, series);
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "added", "root", NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_qf(fx, "4|added", "SELECT count(*) || '|' || string_agg(DISTINCT payload->>'cause', ',') FROM job"
		" WHERE kind = 'tv.search' AND state = 'queued'");

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline*");
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
	edited = edit_profile(fx, series, "balanced");
	g_assert_true(edited.cannot_search);
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.withdrawn, ==, 4);
	g_assert_cmpuint(edited.waiting, ==, 0);
	g_assert_cmpuint(edited.running, ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued'");
	assert_qf(fx, "4", "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " AND season_number = 1"
		" AND next_search_at IS NULL", series);
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. Its destination, %s, is on Disk one, which "
		"is not online, so Axis queues no search of its own now: it searches for the series' wanted episodes once "
		"the destination is back. The 4 searches queued with the old one were withdrawn.", balanced, root);
	g_assert_cmpstr(text, ==, expected);

	/* Back: the scheduler searches the season whole, with Balanced. */
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(axis_tv_run_schedule(fx->tv, &scheduled, &error));
	g_assert_no_error(error);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	assert_qf(fx, "scheduled", "SELECT payload->>'cause' FROM job WHERE kind = 'tv.search' AND state = 'queued'");
}

/* A search of season 1 run by itself in a thread (its job, put there by
 * hand, holds the key), while the test changes the profile. */
typedef struct
{
	Fixture                 *fx;
	gint64                   series;
	const gchar             *cause;
	const gchar             *user;
	AxisAcquireSearchReport  report;
	gboolean                 ok;
} Searching;

static gpointer
searching_thread(gpointer data)
{
	Searching *s = data;
	g_autoptr(GError) error = NULL;

	s->ok = axis_tv_run_search(s->fx->tv, s->series, AXIS_TV_SCOPE_SEASON, 1, s->cause, s->user, NULL, &s->report,
		&error);
	if (error != NULL)
		g_printerr("the search of season 1: %s\n", error->message);
	return NULL;
}

/* Season 1's search, whose job (cause @job_cause, by @user: "root" or
 * %NULL) searched again already after an earlier change, searches again
 * with 4K (as @cause) when root changes the profile to Balanced, which takes
 * the pack; then its job ends.  What the change said. */
static AxisTvEdited
second_change(
	Fixture      *fx,
	gint64        series,
	const gchar  *job_cause,
	const gchar  *cause,
	const gchar  *user
){
	AxisTvEdited edited;
	Searching s;
	GThread *t;
	Asked a;

	exec(fx, "INSERT INTO job (kind, queue, state, max_attempts, attempts, dedupe_key, lease_token, lease_expires_at,"
		" started_at, payload) VALUES ('tv.search', 'searches', 'running', 2, 1, 'tv.search:%" G_GINT64_FORMAT
		":season:1', gen_random_uuid(), now() + interval '5 minutes', now(), jsonb_strip_nulls(jsonb_build_object("
		"'series', %" G_GINT64_FORMAT ", 'scope', 'season', 'item', 1, 'cause', '%s', 'user', %s, 'searched_again',"
		" true)))", series, series, job_cause, user != NULL ? "'root'" : "NULL::text");
	a.fx = fx;
	a.before = hold_searches(fx);
	memset(&s, 0, sizeof(s));
	s.fx = fx;
	s.series = series;
	s.cause = cause;
	s.user = user;
	t = g_thread_new("searching", searching_thread, &s);
	g_assert_true(axis_test_pump_until(asked, &a, AXIS_TEST_WAIT_MS));
	edited = edit_profile(fx, series, "balanced");
	axis_test_prowlarr_set_answered(fx->prowlarr, -1);
	g_thread_join(t);
	g_assert_true(s.ok);
	g_assert_cmpstr(s.report.outcome, ==, "none_acceptable");
	/* It did not search a third time. */
	assert_qf(fx, "1", "SELECT count(*) FROM series_search");
	exec(fx, "UPDATE job SET state = 'succeeded', finished_at = now(), lease_token = NULL, lease_expires_at = NULL"
		" WHERE state = 'running'");
	return edited;
}

/*
 * Finding of a second review: a season's search searches again already
 * after a first change, and root changes the profile again, to Balanced,
 * while it does.  It does not search a third time, and it queues no episode
 * search: queued, they would hold the episodes from every plan, and the
 * season would be searched for episode by episode under Balanced.  Its four
 * episodes are due at once, and once its job has ended the scheduler
 * searches the season whole.
 */
static void
test_profile_change_second_change(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	gint64 series = add_series(fx);
	AxisTvScheduleReport scheduled;
	AxisTvEdited edited;

	replan_setup(fx, series);
	edited = second_change(fx, series, "added", "profile", NULL);
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.running, ==, 1);
	g_assert_cmpuint(edited.running_again, ==, 1);
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. No new search is queued. 1 search for it "
		"searched again already, after an earlier change of profile, and does not search again.", balanced);
	g_assert_cmpstr(text, ==, expected);
	assert_qf(fx, "season|profile|none_acceptable", "SELECT scope || '|' || cause || '|' || outcome FROM series_search");
	queued = queued_searches(fx, series);
	g_assert_null(queued);
	assert_qf(fx, "4|4", "SELECT count(*) FILTER (WHERE next_search_at IS NULL) || '|' || count(*) FROM series_episode"
		" WHERE series_id = %" G_GINT64_FORMAT " AND season_number = 1", series);

	g_assert_true(axis_tv_run_schedule(fx->tv, &scheduled, &error));
	g_assert_no_error(error);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	assert_qf(fx, "scheduled", "SELECT payload->>'cause' FROM job WHERE kind = 'tv.search' AND state = 'queued'");
	g_assert_cmpuint(n_adds(fx), ==, 0);
}

/*
 * The same for root's own search of season 1 on a held series: nothing else
 * searches a held series, so its four episode searches are queued all the
 * same, as root's, and run with Balanced; the history says that the hold is
 * why Axis queued nothing of its own.
 */
static void
test_profile_change_second_change_held(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	gint64 series = add_series(fx);
	AxisTvEdited edited;

	replan_setup(fx, series);
	exec(fx, "UPDATE series SET search_hold = 'brought' WHERE id = %" G_GINT64_FORMAT, series);
	edited = second_change(fx, series, "manual", "manual", "root");
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.running, ==, 1);
	g_assert_cmpuint(edited.running_again, ==, 1);
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. The series was migrated and is held, so "
		"Axis queues no search of its own. 1 search for it searched again already, after an earlier change of "
		"profile, and does not search again.", balanced);
	g_assert_cmpstr(text, ==, expected);
	assert_qf(fx, "4|manual|root|season", "SELECT count(*) || '|' || string_agg(DISTINCT payload->>'cause', ',') || '|'"
		" || string_agg(DISTINCT payload->>'user', ',') || '|' || string_agg(DISTINCT payload->>'from_scope', ',')"
		" FROM job WHERE kind = 'tv.search' AND state = 'queued' AND dedupe_key LIKE '%%:episode:%%'");
	g_assert_cmpuint(n_adds(fx), ==, 0);
}

/*
 * Finding of a second review: root's Search now of season 1 found the pack
 * that 4K refuses and queued the four episodes one by one, and the
 * destination is offline when root changes the profile.  The four are
 * withdrawn, and root's search of the season is not queued again: it would
 * fail at once and put the episodes off by the floor.  They stay due, and
 * once the destination is back the scheduler searches the season whole.
 */
static void
test_profile_change_offline_person(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	g_autofree gchar *root = q(fx, "SELECT name FROM library_root WHERE id = %" G_GINT64_FORMAT, fx->root_id);
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;
	AxisTvScheduleReport scheduled;
	AxisTvEdited edited;

	replan_setup(fx, series);
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_qf(fx, "4|manual", "SELECT count(*) || '|' || string_agg(DISTINCT payload->>'cause', ',') FROM job"
		" WHERE kind = 'tv.search' AND state = 'queued'");

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline*");
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
	edited = edit_profile(fx, series, "balanced");
	g_assert_true(edited.cannot_search);
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.asked_again, ==, 0);
	g_assert_cmpuint(edited.not_asked, ==, 1);
	g_assert_cmpuint(edited.withdrawn, ==, 4);
	g_assert_cmpuint(edited.waiting, ==, 0);
	queued = queued_searches(fx, series);
	g_assert_null(queued);
	assert_qf(fx, "4", "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " AND season_number = 1"
		" AND next_search_at IS NULL", series);
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. Its destination, %s, is on Disk one, which "
		"is not online, so Axis queues no search of its own now: it searches for the series' wanted episodes once "
		"the destination is back. The 4 searches queued with the old one were withdrawn.", balanced, root);
	g_assert_cmpstr(text, ==, expected);

	axis_test_library_plug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(axis_tv_run_schedule(fx->tv, &scheduled, &error));
	g_assert_no_error(error);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	assert_qf(fx, "scheduled", "SELECT payload->>'cause' FROM job WHERE kind = 'tv.search' AND state = 'queued'");
}

/*
 * The same on a held series, which nothing searches by itself: root's
 * search is not queued again either (it would only fail), and the history
 * says that the hold is why Axis queued nothing of its own, why root's
 * search is not queued again, and that root has to search again once the
 * destination is back.  Back, the scheduler queues nothing.
 */
static void
test_profile_change_offline_held(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *balanced = profile_name(fx, "balanced");
	g_autofree gchar *root = q(fx, "SELECT name FROM library_root WHERE id = %" G_GINT64_FORMAT, fx->root_id);
	gint64 series = add_series(fx);
	AxisAcquireSearchReport report;
	AxisTvScheduleReport scheduled;
	AxisTvEdited edited;

	replan_setup(fx, series);
	exec(fx, "UPDATE series SET search_hold = 'brought' WHERE id = %" G_GINT64_FORMAT, series);
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_qf(fx, "4|manual", "SELECT count(*) || '|' || string_agg(DISTINCT payload->>'cause', ',') FROM job"
		" WHERE kind = 'tv.search' AND state = 'queued'");

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline*");
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
	edited = edit_profile(fx, series, "balanced");
	g_assert_true(edited.cannot_search);
	g_assert_cmpuint(edited.searches, ==, 0);
	g_assert_cmpuint(edited.asked_again, ==, 0);
	g_assert_cmpuint(edited.not_asked, ==, 1);
	g_assert_cmpuint(edited.withdrawn, ==, 4);
	queued = queued_searches(fx, series);
	g_assert_null(queued);
	text = changed_text(fx, series);
	expected = g_strdup_printf("Changed by root: the quality profile to %s. The series was migrated and is held, so "
		"Axis queues no search of its own. Its destination, %s, is on Disk one, which is not online, so 1 search "
		"that someone asked for is not queued again: search again once the destination is back. The 4 searches "
		"queued with the old one were withdrawn.", balanced, root);
	g_assert_cmpstr(text, ==, expected);

	axis_test_library_plug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(axis_tv_run_schedule(fx->tv, &scheduled, &error));
	g_assert_no_error(error);
	queued = queued_searches(fx, series);
	g_assert_null(queued);
}

/* ── A plugin's search (host->request("search", "series:ID")) ───── */

/* As one of Axis's own, scheduled searches: a series with no monitored
 * episode due is not searched, one with one is searched as a whole series
 * by the scheduled kind of job, asking again adds nothing, and the series'
 * hold stays. */
static void
test_plugin_search(Fixture *fx, gconstpointer data)
{
	AxisPluginRequests to;
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 2, 2);
	g_autofree gchar *subject = g_strdup_printf("series:%" G_GINT64_FORMAT, series);
	g_autofree gchar *queued = NULL;

	memset(&to, 0, sizeof(to));
	to.pool = fx->t->pool;
	to.tv = fx->tv;
	axis_test_db_exec(fx->t->db, "DELETE FROM job WHERE kind = 'tv.search'");

	exec(fx, "UPDATE series_episode SET next_search_at = now() + interval '1 day' WHERE series_id = %" G_GINT64_FORMAT,
		series);
	g_assert_false(axis_plugin_requests_ask("search", subject, &to));
	/* Due, but not monitored. */
	exec(fx, "UPDATE series_episode SET next_search_at = NULL, monitored = false WHERE id = %" G_GINT64_FORMAT, episode);
	g_assert_false(axis_plugin_requests_ask("search", subject, &to));
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search'");

	/* Due, and the series held as a migrated one: asked for as the
	 * scheduler would, which leaves a held series alone; the hold stays. */
	exec(fx, "UPDATE series_episode SET monitored = true WHERE id = %" G_GINT64_FORMAT, episode);
	exec(fx, "UPDATE series SET search_hold = 'brought' WHERE id = %" G_GINT64_FORMAT, series);
	g_assert_true(axis_plugin_requests_ask("search", subject, &to));
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search'");
	assert_qf(fx, "brought", "SELECT search_hold FROM series WHERE id = %" G_GINT64_FORMAT, series);
	assert_qf(fx, "0", "SELECT count(*) FROM series_event WHERE kind = 'searched'");

	/* Not held: what is due is queued, as scheduled searches; again, nothing more. */
	exec(fx, "UPDATE series SET search_hold = NULL WHERE id = %" G_GINT64_FORMAT, series);
	g_assert_true(axis_plugin_requests_ask("search", subject, &to));
	queued = queued_searches(fx, series);
	g_assert_nonnull(queued);
	g_assert_true(axis_plugin_requests_ask("search", subject, &to));
	{
		g_autofree gchar *again = queued_searches(fx, series);

		g_assert_cmpstr(again, ==, queued);
	}
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND (payload->>'cause' <> 'scheduled'"
		" OR priority <> 0)");
	assert_qf(fx, "0", "SELECT count(*) FROM series_event WHERE kind = 'searched'");

	g_assert_false(axis_plugin_requests_ask("search", "series:-4", &to));
	axis_plugin_requests_end(&to);
	axis_test_db_exec(fx->t->db, "DELETE FROM job WHERE kind = 'tv.search'");
	g_assert_false(axis_plugin_requests_ask("search", subject, &to));
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search'");
}

/* ── The scheduler reads what can be due, a page at a time ──────── */

/* @n series made by the database, of one season of four episodes that aired
 * long ago, monitored, in the root and of the profile "balanced" (which
 * upgrades): "Generated Series 1" and on.  The first one's id. */
static gint64
generate_series(
	Fixture *fx,
	guint    n
){
	exec(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id)"
		" SELECT 'series', 'Generated Series ' || i, 2019, 'ended', 'fixture', 'z' || i FROM generate_series(1, %u) i"
		" RETURNING id), s AS (INSERT INTO series (title_id, quality_profile_id, root_id, synced_at) SELECT id,"
		" (SELECT id FROM quality_profile WHERE slug = 'balanced'), %" G_GINT64_FORMAT ", now() FROM t RETURNING id),"
		" n AS (INSERT INTO series_season (series_id, number, monitored) SELECT s.id, 1, true FROM s RETURNING 1)"
		" INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" SELECT s.id, 1, e, 'Part ' || e, DATE '2019-03-04' + e, true FROM s, generate_series(1, 4) e", n, fx->root_id);
	return qi(fx, "SELECT min(s.id) FROM series s JOIN meta_title t ON t.id = s.title_id WHERE t.provider_id LIKE 'z%%'");
}

/* A file of @quality (SQL: a literal or NULL) for every episode of @series. */
static void
generate_files(
	Fixture     *fx,
	gint64       series,
	const gchar *quality
){
	exec(fx, "WITH lf AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation) SELECT %" G_GINT64_FORMAT ", (SELECT volume_id FROM library_root"
		" WHERE id = %" G_GINT64_FORMAT "), 'generated/' || e.id || '.mkv', 'video', 700000000 + e.id, 1, 0, 1, 0,"
		" 5000000 + e.id, 1, false, false, false, 1, 1, 1 FROM series_episode e WHERE e.series_id = %" G_GINT64_FORMAT
		" RETURNING id, rel_path),"
		" m AS (SELECT lf.id AS file_id, split_part(split_part(lf.rel_path, '/', 2), '.', 1)::bigint AS episode_id FROM lf),"
		" sf AS (INSERT INTO series_file (file_id, series_id, quality, release_name) SELECT m.file_id, %"
		G_GINT64_FORMAT ", %s, 'Generated.Series.S01E01.1080p.WEB-DL-GRP' FROM m RETURNING file_id)"
		" INSERT INTO series_file_episode (file_id, episode_id) SELECT m.file_id, m.episode_id FROM m", fx->root_id,
		fx->root_id, series, series, quality);
}

/* The searches queued, "series:what" by series and what, "," between. */
static gchar *
all_queued(Fixture *fx)
{
	return q(fx, "SELECT string_agg(substr(dedupe_key, length('tv.search:') + 1), ',' ORDER BY dedupe_key) FROM job"
		" WHERE kind = 'tv.search'");
}

/*
 * The database names the series with an episode that can be due and the
 * scheduler reads those only: not one whose episodes wait for their next
 * search, are in the library at a quality the profile does not upgrade from,
 * are not monitored or have not aired.  A file that the database cannot
 * settle (of no known quality, or a conversion's) has its series read, and
 * the rule decides as before.  What is queued does not depend on how many
 * series a page holds.
 */
static void
test_schedule_reads_what_can_be_due(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *top = g_strdup_printf("'%s'", axis_quality_name(AXIS_QUALITY_DISC));
	g_autofree gchar *by_one = NULL;
	g_autofree gchar *by_many = NULL;
	g_autofree gchar *expected = NULL;
	gint64 first = generate_series(fx, 9);
	AxisTvScheduleReport report;

	set(fx, AXIS_TV_SETTING_PER_RUN, "50");
	/* first: nothing of it in the library, everything due: read, one season
	 * search.  first + 1: the same, every episode waiting for its time. */
	exec(fx, "UPDATE series_episode SET next_search_at = to_timestamp(%" G_GINT64_FORMAT ") + interval '1 hour'"
		" WHERE series_id = %" G_GINT64_FORMAT, NOW_US / G_USEC_PER_SEC, first + 1);
	/* first + 2: in the library at the top of the ladder: settled. */
	generate_files(fx, first + 2, top);
	/* first + 3: in the library below the cutoff: wanted for an upgrade. */
	generate_files(fx, first + 3, "'hdtv_720p'");
	/* first + 4: not monitored.  first + 5: not aired. */
	exec(fx, "UPDATE series_episode SET monitored = false WHERE series_id = %" G_GINT64_FORMAT, first + 4);
	exec(fx, "UPDATE series_episode SET air_date = DATE '2030-01-01' WHERE series_id = %" G_GINT64_FORMAT, first + 5);
	/* first + 6: files of no known quality: read, and the rule leaves them
	 * (nothing says a release would be better). */
	generate_files(fx, first + 6, "NULL");
	/* first + 7: at the top of the ladder, one of them made by a conversion
	 * (it counts as its source's quality, which the database does not
	 * judge): read. */
	generate_files(fx, first + 7, top);
	exec(fx, "INSERT INTO conversion (file_id, volume_id, root_id, root_path, rel_path, new_rel_path, container,"
		" revision_id, outcome, state, requested_by, verdict, src_size, src_mtime_sec, src_mtime_nsec, src_ctime_sec,"
		" src_ctime_nsec, src_inode, src_nlink, output_inode, output_size, output_mtime_sec, output_mtime_nsec,"
		" source_quality, finished_at) SELECT f.id, f.volume_id, f.root_id, 'series', f.rel_path, f.rel_path, 'mkv',"
		" (SELECT current_revision_id FROM conversion_profile ORDER BY id LIMIT 1), 'replace', 'done', 'root', 'safe',"
		" f.size * 3, f.mtime_sec, f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode + 100000, 1, f.inode, f.size,"
		" f.mtime_sec, f.mtime_nsec, 'hdtv_720p', now() FROM library_file f JOIN series_file sf ON sf.file_id = f.id"
		" WHERE sf.series_id = %" G_GINT64_FORMAT " ORDER BY f.id LIMIT 1", first + 7);
	/* first + 8: gone from the metadata. */
	exec(fx, "UPDATE series_episode SET gone_at = now() WHERE series_id = %" G_GINT64_FORMAT, first + 8);

	axis_tv_set_schedule_page(fx->tv, 1);
	report = schedule(fx);
	g_assert_cmpuint(report.series_read, ==, 4);
	/* Four without a file, four below the cutoff, and the one whose file a
	 * conversion made from a source below it. */
	g_assert_cmpuint(report.due, ==, 9);
	g_assert_cmpuint(report.considered, ==, 9);
	by_one = all_queued(fx);
	expected = g_strdup_printf("%" G_GINT64_FORMAT ":season:1,%" G_GINT64_FORMAT ":season:1,%" G_GINT64_FORMAT
		":episode:%" G_GINT64_FORMAT, first, first + 3, first + 7, episode_id(fx, first + 7, 1, 1));
	g_assert_cmpstr(by_one, ==, expected);

	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	axis_tv_set_schedule_page(fx->tv, 0);
	report = schedule(fx);
	g_assert_cmpuint(report.series_read, ==, 4);
	g_assert_cmpuint(report.due, ==, 9);
	by_many = all_queued(fx);
	g_assert_cmpstr(by_many, ==, by_one);

	/* The one that waited is read once its time has come. */
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	exec(fx, "UPDATE series_episode SET next_search_at = to_timestamp(%" G_GINT64_FORMAT ") WHERE series_id = %"
		G_GINT64_FORMAT, NOW_US / G_USEC_PER_SEC, first + 1);
	report = schedule(fx);
	g_assert_cmpuint(report.series_read, ==, 5);
	g_assert_cmpuint(report.due, ==, 13);
}

/*
 * More is planned than a run queues, in more pages than one: the run queues
 * the same searches as if it had kept every plan (the least recently
 * searched first), and holds no more of them than it can queue.
 */
static void
test_schedule_keeps_the_best(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	gint64 first = generate_series(fx, 60);
	AxisTvScheduleReport report;

	/* Series k was searched k hours ago: the last two were searched longest
	 * ago. */
	exec(fx, "UPDATE series_episode SET last_search_at = to_timestamp(%" G_GINT64_FORMAT ") - (series_id - %"
		G_GINT64_FORMAT " + 1) * interval '1 hour' WHERE series_id >= %" G_GINT64_FORMAT, NOW_US / G_USEC_PER_SEC,
		first, first);
	set(fx, AXIS_TV_SETTING_PER_RUN, "2");
	axis_tv_set_schedule_page(fx->tv, 7);
	report = schedule(fx);
	g_assert_cmpuint(report.series_read, ==, 60);
	g_assert_cmpuint(report.due, ==, 240);
	g_assert_cmpuint(report.queued, ==, 2);
	g_assert_cmpuint(report.seasons, ==, 2);
	queued = all_queued(fx);
	expected = g_strdup_printf("%" G_GINT64_FORMAT ":season:1,%" G_GINT64_FORMAT ":season:1", first + 58, first + 59);
	g_assert_cmpstr(queued, ==, expected);
}

/* The series that follow the metadata each run: as many as go round all of
 * them in six hours, at least five, never more than the most. */
static void
test_sync_batch(void)
{
	g_assert_cmpuint(axis_tv_sync_batch(0), ==, AXIS_TV_SYNC_MIN);
	g_assert_cmpuint(axis_tv_sync_batch(100), ==, 5);
	g_assert_cmpuint(axis_tv_sync_batch(120), ==, 5);
	g_assert_cmpuint(axis_tv_sync_batch(121), ==, 6);
	g_assert_cmpuint(axis_tv_sync_batch(5000), ==, 209);
	g_assert_cmpuint(axis_tv_sync_batch(12000), ==, 500);
	g_assert_cmpuint(axis_tv_sync_batch(1000000), ==, AXIS_TV_SYNC_MAX);
	/* Every series is reached within the cycle, up to the most a run takes. */
	g_assert_cmpuint(axis_tv_sync_batch(5000) * (AXIS_TV_SYNC_CYCLE_S / AXIS_TV_SCHEDULE_INTERVAL_S), >=, 5000);
}

/* Every series behind the metadata, after a start: a run takes its share,
 * the longest behind first, and the next run the next. */
static void
test_sync_paced(Fixture *fx, gconstpointer data)
{
	gint64 first = generate_series(fx, 12);
	AxisTvScheduleReport report;

	exec(fx, "UPDATE series SET synced_at = now() - (20 - (id - %" G_GINT64_FORMAT ")) * interval '1 hour'", first);
	report = schedule(fx);
	g_assert_cmpuint(report.synced, ==, AXIS_TV_SYNC_MIN);
	assert_qf(fx, "5", "SELECT count(*) FROM series WHERE synced_at > now() - interval '1 minute'");
	/* The five longest behind are the first five. */
	assert_qf(fx, "5", "SELECT count(*) FROM series WHERE synced_at > now() - interval '1 minute' AND id < %"
		G_GINT64_FORMAT, first + 5);
	report = schedule(fx);
	g_assert_cmpuint(report.synced, ==, AXIS_TV_SYNC_MIN);
	assert_qf(fx, "10", "SELECT count(*) FROM series WHERE synced_at > now() - interval '1 minute'");
	report = schedule(fx);
	g_assert_cmpuint(report.synced, ==, 2);
	report = schedule(fx);
	g_assert_cmpuint(report.synced, ==, 0);
}

/* ── Old searches ───────────────────────────────────────────────── */

/* Spec (history-retention): an episode's latest automatic search that
 * grabbed nothing is kept whatever its age, beyond the series' latest five,
 * since the episode's state is read from it; once it grabbed, the grab
 * explains the episode, and only the series' latest five stay. */
static void
test_prune_keeps_episode_latest(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 series = add_series(fx);
	gint64 n = qi(fx, "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT, series);
	guint deleted = 0;

	g_assert_cmpint(n, >, AXIS_ACQUIRE_SEARCHES_KEPT);
	/* Two old automatic searches of each episode, found nothing, the older
	 * of each first; and an old manual look at the series. */
	exec(fx, "INSERT INTO series_search (series_id, cause, started_at, finished_at, outcome, scope, episode_id)"
		" SELECT series_id, 'scheduled', now() - interval '12 days', now() - interval '12 days', 'nothing_found',"
		" 'episode', id FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " ORDER BY id", series);
	exec(fx, "INSERT INTO series_search (series_id, cause, started_at, finished_at, outcome, scope, episode_id)"
		" SELECT series_id, 'scheduled', now() - interval '10 days', now() - interval '10 days', 'none_acceptable',"
		" 'episode', id FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " ORDER BY id", series);
	exec(fx, "INSERT INTO series_search (series_id, cause, started_at, finished_at, outcome, scope)"
		" VALUES (%" G_GINT64_FORMAT ", 'list', now() - interval '20 days', now() - interval '20 days',"
		" 'nothing_found', 'series')", series);

	g_assert_true(axis_tv_prune_searches(fx->tv, &deleted, &error));
	g_assert_no_error(error);
	/* The older search of each episode goes; the latest of each stays, and
	 * so does the manual look, the latest of its kind. */
	g_assert_cmpint((gint64)deleted, ==, n);
	assert_qf(fx, "0", "SELECT count(*) FROM series_search WHERE outcome = 'nothing_found' AND cause <> 'list'"
		" AND series_id = %" G_GINT64_FORMAT, series);
	g_assert_cmpint(qi(fx, "SELECT count(DISTINCT episode_id) FROM series_search WHERE cause <> 'list'"
		" AND series_id = %" G_GINT64_FORMAT, series), ==, n);
	assert_qf(fx, "1", "SELECT count(*) FROM series_search WHERE cause = 'list' AND series_id = %" G_GINT64_FORMAT,
		series);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_INFO, "deleted * old searches of series, with the releases each "
		"considered*"), ==, 1);

	/* They grabbed: the series' latest five stay, the rest go. */
	exec(fx, "UPDATE series_search SET outcome = 'grabbed' WHERE cause <> 'list' AND series_id = %" G_GINT64_FORMAT,
		series);
	g_assert_true(axis_tv_prune_searches(fx->tv, &deleted, &error));
	g_assert_no_error(error);
	g_assert_cmpint((gint64)deleted, ==, n - AXIS_ACQUIRE_SEARCHES_KEPT);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_search WHERE cause <> 'list' AND series_id = %"
		G_GINT64_FORMAT " AND id > (SELECT max(id) - 5 FROM series_search WHERE cause <> 'list')", series), ==,
		AXIS_ACQUIRE_SEARCHES_KEPT);
}

/* ── 6.3, 6.5 A double episode; overlapping releases ────────────── */

#define HIGH_WATER_1   "Harbour.Lights.S01E03.1080p.WEB-DL.DDP5.1.H.264-NTb"
#define HIGH_WATER_1_2 "Harbour.Lights.S01E03E04.1080p.BluRay.x264-DEMAND"
#define HIGH_WATER_2   "Harbour.Lights.S01E04.1080p.WEB-DL.DDP5.1.H.264-NTb"

static void
test_double_episode(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ HIGH_WATER_1, 1500000000 },
		{ HIGH_WATER_1_2, 6000000000 },
		{ HIGH_WATER_2, 1500000000 }
	};
	static const gchar *const files[] = { HIGH_WATER_1_2 ".mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	gint64 series = add_series(fx);
	gint64 part1 = episode_id(fx, series, 1, 3);
	gint64 part2 = episode_id(fx, series, 1, 4);
	gint64 grab = 0;
	gint64 other;
	gint64 import_id;
	AxisAcquireSearchReport report;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	/* A search for the first part: the better release holds both. */
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, part1);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, HIGH_WATER_1_2 "|S01E03-E04", "SELECT release_name || '|' || holds FROM series_grab");
	assert_reason(fx, HIGH_WATER_2, "other_episode");
	assert_qf(fx, "2", "SELECT count(*) FROM series_grab_episode WHERE open");
	assert_ep(fx, series, 1, 3, AXIS_TV_DOWNLOADING, HIGH_WATER_1_2);
	assert_ep(fx, series, 1, 4, AXIS_TV_DOWNLOADING, HIGH_WATER_1_2);

	/* The second part is in flight with it: not searched, and the indexer
	 * not asked. */
	{
		guint searches = axis_test_prowlarr_n_searches(fx->prowlarr);

		report = search(fx, series, AXIS_TV_SCOPE_EPISODE, part2);
		g_assert_cmpstr(report.skipped, ==, "a grab of it is in flight");
		g_assert_cmpuint(axis_test_prowlarr_n_searches(fx->prowlarr), ==, searches);
	}
	/* The first part's own release, grabbed by hand: it holds an episode in
	 * flight, refused; one grab, one download. */
	other = qi(fx, "SELECT id FROM series_candidate WHERE name = '" HIGH_WATER_1 "'");
	g_assert_false(axis_tv_grab(fx->tv, series, other, "root", &grab, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_IN_FLIGHT);
	g_clear_error(&error);
	assert_qf(fx, "1", "SELECT count(*) FROM series_grab");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	/* A season search does not take a pack that holds them either. */
	{
		static const Rel pack[] = { { PACK_S01, 12000000000 } };

		set_releases(fx, pack, G_N_ELEMENTS(pack));
		report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
		g_assert_cmpstr(report.outcome, ==, "none_acceptable");
		assert_reason(fx, PACK_S01, "in_flight");
	}
	/* The database's own guard: an episode in two open grabs is refused. */
	{
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, series);
		g_autofree gchar *episode = g_strdup_printf("%" G_GINT64_FORMAT, part2);
		const gchar *params[2];
		g_autoptr(AxisDbResult) row = NULL;
		gint64 second = 0;

		params[0] = id;
		g_assert_true(axis_db_pool_exec(fx->t->pool, "INSERT INTO series_grab (series_id, release_name, protocol,"
			" name_key) VALUES ($1::bigint, 'x', 'usenet', 'x') RETURNING id", 1, params, &row, &error));
		g_assert_no_error(error);
		axis_db_result_get_int64(row, 0, 0, &second);
		params[0] = g_strdup_printf("%" G_GINT64_FORMAT, second);
		params[1] = episode;
		g_assert_false(axis_db_pool_exec(fx->t->pool, "INSERT INTO series_grab_episode (grab_id, episode_id) VALUES"
			" ($1::bigint, $2::bigint)", 2, params, NULL, &error));
		g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION);
		g_clear_error(&error);
		g_free((gchar *)params[0]);
		exec(fx, "DELETE FROM series_grab WHERE id = %" G_GINT64_FORMAT, second);
	}

	/* Imported: one file, both episodes. */
	ref = q(fx, "SELECT client_ref FROM download");
	write_download(fx, HIGH_WATER_1_2, files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 6000000000, "/data/downloads/" HIGH_WATER_1_2, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT id FROM import");
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E03-E04 - High Water (1) [BluRay 1080p][EAC3 5.1][x264]"
		"-DEMAND.mkv");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file");
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode");
	assert_qf(fx, "1", "SELECT count(DISTINCT file_id) FROM series_file_episode WHERE episode_id IN (%" G_GINT64_FORMAT
		", %" G_GINT64_FORMAT ")", part1, part2);
	assert_ep(fx, series, 1, 3, AXIS_TV_IN_LIBRARY, NULL);
	assert_ep(fx, series, 1, 4, AXIS_TV_IN_LIBRARY, NULL);
}

#define WIDE_DOUBLE "Harbour.Lights.S01E03E04.1080p.BluRay.x264-KEEPERS"
#define WIDE_SINGLE "Harbour.Lights.S01E03.1080p.BluRay.x264-KEEPERS"

/*
 * A double episode in one file has the profile's limit for any release once
 * for each of its two episodes, in its search and in its import alike: under
 * a copy of Balanced 1080p whose limit is 1 MiB, a file of 1.5 MiB that holds
 * S01E03 and S01E04 is grabbed and imported, while a release of S01E03 alone
 * of that size is over the limit.  (The search took it and the import
 * refused it, before the import counted the episodes too.)
 */
static void
test_double_episode_over_one_release_limit(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ WIDE_SINGLE, 1572864 },
		{ WIDE_DOUBLE, 1572864 }
	};
	AxisQualityProfile p;
	g_autofree gchar *definition = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *video = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	gint64 series = add_series(fx);
	gint64 import_id;
	AxisAcquireSearchReport report;

	g_assert_true(axis_quality_builtin_profile("balanced", &p));
	p.max_size_mb = 1;
	g_assert_true(axis_quality_profile_check(&p, NULL));
	definition = axis_quality_profile_canonical(&p);
	exec(fx, "WITH n AS (SELECT nextval(pg_get_serial_sequence('quality_profile', 'id')) AS id)"
		" INSERT INTO quality_profile (id, slug, name, built_in, format, definition) OVERRIDING SYSTEM VALUE"
		" SELECT id, 'custom_' || id, 'One mebibyte', false, 1, '%s' FROM n", definition);
	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE name = 'One mebibyte')"
		" WHERE id = %" G_GINT64_FORMAT, series);

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 1, 3));
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, WIDE_DOUBLE "|S01E03-E04", "SELECT release_name || '|' || holds FROM series_grab");
	assert_reason(fx, WIDE_SINGLE, "over_limit");

	/* Its one file, 1.5 MiB, placed on both episodes. */
	ref = q(fx, "SELECT client_ref FROM download");
	video = g_build_filename(fx->downloads, WIDE_DOUBLE, WIDE_DOUBLE ".mkv", NULL);
	write_media(video, EPISODE_LINE, 1572864, 1);
	axis_test_download_fake_set(fx->fake, ref, "completed", 1572864, "/data/downloads/" WIDE_DOUBLE, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT id FROM import");
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E03-E04 - High Water (1) [BluRay 1080p][EAC3 5.1][x264]"
		"-KEEPERS.mkv");
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode");
}

/* ── 6.5 Two searches at once ───────────────────────────────────── */

typedef struct
{
	GMutex lock;
	GCond  cond;
	guint  arrived;
} Barrier;

/* Both searches wait for each other just before the claim, so that the two
 * claim transactions really race. */
static void
claim_barrier(
	gint64   series_id,
	gpointer data
){
	Barrier *barrier = data;
	gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

	g_mutex_lock(&barrier->lock);
	barrier->arrived++;
	g_cond_broadcast(&barrier->cond);
	while (barrier->arrived < 2 && g_cond_wait_until(&barrier->cond, &barrier->lock, end))
		;
	g_mutex_unlock(&barrier->lock);
}

typedef struct
{
	Fixture                 *fx;
	gint64                   series;
	gint64                   episode;
	AxisAcquireSearchReport  report;
	gboolean                 ok;
} Racer;

static gpointer
race(gpointer data)
{
	Racer *racer = data;
	g_autoptr(GError) error = NULL;

	racer->ok = axis_tv_run_search(racer->fx->tv, racer->series, AXIS_TV_SCOPE_EPISODE, racer->episode, "manual",
		"root", NULL, &racer->report, &error);
	if (error != NULL)
		g_printerr("race: %s\n", error->message);
	return NULL;
}

static void
test_race(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { HIGH_WATER_1_2, 6000000000 } };
	Barrier barrier;
	Racer a;
	Racer b;
	GThread *ta;
	GThread *tb;
	gint64 series = add_series(fx);

	/* Searches for each part at once; the one release holds both. */
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	memset(&barrier, 0, sizeof(barrier));
	g_mutex_init(&barrier.lock);
	g_cond_init(&barrier.cond);
	axis_tv_set_claim_hook(fx->tv, claim_barrier, &barrier);
	memset(&a, 0, sizeof(a));
	memset(&b, 0, sizeof(b));
	a.fx = b.fx = fx;
	a.series = b.series = series;
	a.episode = episode_id(fx, series, 1, 3);
	b.episode = episode_id(fx, series, 1, 4);
	ta = g_thread_new("racer-a", race, &a);
	tb = g_thread_new("racer-b", race, &b);
	g_thread_join(ta);
	g_thread_join(tb);
	axis_tv_set_claim_hook(fx->tv, NULL, NULL);
	g_assert_true(a.ok);
	g_assert_true(b.ok);
	g_assert_cmpuint(barrier.arrived, ==, 2);
	/* One grab, one download, one release at the client. */
	assert_qf(fx, "1", "SELECT count(*) FROM series_grab");
	assert_qf(fx, "1", "SELECT count(*) FROM download");
	assert_qf(fx, "2", "SELECT count(*) FROM series_grab_episode WHERE open");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	g_assert_true(g_strcmp0(a.report.outcome, "grabbed") == 0 || g_strcmp0(b.report.outcome, "grabbed") == 0);
	g_assert_true(g_strcmp0(a.report.outcome, "in_flight") == 0 || g_strcmp0(b.report.outcome, "in_flight") == 0);
	g_mutex_clear(&barrier.lock);
	g_cond_clear(&barrier.cond);
}

/* ── 6.4 Never another episode, never another series ────────────── */

#define BEYOND      "Harbour.Lights.S01E09.1080p.WEB-DL.DDP5.1.H.264-NTb"
#define ABSOLUTE    "[SubGroup] Harbour Lights - 102 [1080p]"
#define STREET_LOW  "Fixture.Street.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb"
#define NO_EPISODE  "Harbour.Lights.1080p.WEB-DL.DDP5.1.H.264-NTb"

static void
test_mismatch(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ BEYOND, 1500000000 },
		{ ABSOLUTE, 1500000000 },
		{ STREET_LOW, 1500000000 },
		{ NO_EPISODE, 1500000000 }
	};
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisTvSeries) s = NULL;
	g_autoptr(GPtrArray) episodes = NULL;
	g_autoptr(AxisTvReleases) releases = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 grab = 0;
	gint64 beyond;
	AxisAcquireSearchReport report;
	guint i;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");
	/* Every one kept with why, by a fixed rule (safety): none can be
	 * grabbed by hand. */
	assert_qf(fx, "4", "SELECT count(*) FROM series_candidate WHERE NOT accepted AND safety AND match = 'none'");
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" BEYOND "'");
	assert_contains(text, "numbered S01E09, and there is no such episode in the episode list");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" ABSOLUTE "'");
	assert_contains(text, "only an absolute episode number (102)");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" STREET_LOW "'");
	assert_contains(text, "Fixture Street");
	/* The numbering trap is counted: on the search, on the series. */
	assert_qf(fx, "1", "SELECT n_mismatched FROM series_search");
	/* A release numbered for no episode of the data at all is nobody's to
	 * grab with one click: not counted as a person's (add-attention-notices,
	 * N2). */
	assert_qf(fx, "0", "SELECT n_person_only FROM series_search");
	assert_qf(fx, "t", "SELECT mismatched FROM series_candidate WHERE name = '" BEYOND "'");
	g_assert_true(axis_tv_get(fx->tv, series, &s, &episodes, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(s->n_mismatched, ==, 1);
	/* The episode's releases say what each holds, and which are mismatched. */
	g_assert_true(axis_tv_get_releases(fx->tv, series, low_tide, -1, &releases, &error));
	g_assert_no_error(error);
	g_assert_nonnull(releases->search);
	g_assert_cmpuint(releases->candidates->len, ==, 4);
	for (i = 0; i < releases->candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(releases->candidates, i);

		g_assert_cmpint(g_array_index(releases->mismatched, gboolean, i), ==, strcmp(c->name, BEYOND) == 0);
	}

	/* By hand: refused, a fixed rule. */
	beyond = qi(fx, "SELECT id FROM series_candidate WHERE name = '" BEYOND "'");
	g_assert_false(axis_tv_grab(fx->tv, series, beyond, "root", &grab, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_REFUSED);
	g_clear_error(&error);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_ep(fx, series, 1, 2, AXIS_TV_ATTENTION, NULL);
}

/* A series of the same name: a release name without a year is not
 * certainly this one (when its indexer states no identifier of the series:
 * test_same_name_identifier()); with the other's year, it is the other's. */
static void
test_same_name(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ "Harbour.Lights.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb", 1500000000 },
		{ "Harbour.Lights.1998.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb", 1500000000 },
		{ "Harbour.Lights.2024.S01E02.720p.WEB-DL.DDP5.1.H.264-NTb", 1500000000 },
		{ "Harbour.Lights.2024.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb", 1500000000 }
	};
	static const gint64 tvdb[] = { 0, 360002, 360002, 360002 };
	gint64 series;
	AxisAcquireSearchReport report;

	set_route(fx, "/search/series", "{\"results\":[{\"id\":\"202\",\"kind\":\"series\",\"title\":\"Harbour Lights\","
		"\"year\":2024},{\"id\":\"203\",\"kind\":\"series\",\"title\":\"Harbour Lights\",\"year\":1998}]}");
	set_route(fx, "/title/series/203", "{\"id\":\"203\",\"kind\":\"series\",\"title\":\"Harbour Lights\",\"year\":1998,"
		"\"status\":\"ended\",\"seasons\":[]}");
	series = add_series(fx);
	set_releases_ids(fx, NULL, rels, tvdb, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 1, 2));
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, "Harbour.Lights.2024.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb", "SELECT release_name FROM series_grab");
	assert_qf(fx, "ambiguous", "SELECT match FROM series_candidate WHERE name ="
		" 'Harbour.Lights.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb'");
	/* (The series' own identifier on it does not make the other's name
	 * this series'.) */
	assert_qf(fx, "none", "SELECT match FROM series_candidate WHERE name ="
		" 'Harbour.Lights.1998.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb'");
	g_assert_cmpuint(n_adds(fx), ==, 1);
}

#define LIGHTS_SAME   "Harbour.Lights.2024.S01E02.1080p.WEB-DL.DDP5.1.H.264-SAME"
#define LIGHTS_NOYEAR "Harbour.Lights.S01E02.720p.WEB-DL.DDP5.1.H.264-NOYEAR"
#define LIGHTS_OTHER  "Harbour.Lights.2024.S01E02.1080p.WEB-DL.DDP5.1.H.264-OTHER"
#define LIGHTS_NONE   "Harbour.Lights.2024.S01E02.1080p.WEB-DL.DDP5.1.H.264-NONE"
#define LIGHTS_ODD    "Harbour.Lights.2024.S01E02.1080p.WEB-DL.DDP5.1.H.264-ODD"
#define LIGHTS_OLD    "Harbour.Lights.1998.S01E02.1080p.WEB-DL.DDP5.1.H.264-OLD"
#define LIGHTS_TWO    "Harbour.Lights.2024.S01E03.1080p.WEB-DL.DDP5.1.H.264-SAME"

/*
 * match-by-stated-identifier, for a series.  Spec (release-parsing): "An
 * identifier the indexer states on a release settles its title", scenarios
 * "Two series of one name and year" and "Not a number".  Another series of
 * the same name and year (and one of 1998), known by its TheTVDB identifier
 * from a title search: the series' own TheTVDB identifier on a release
 * settles the name, with or without a year in it, and the release is judged
 * as any of the series' (the episode it holds); the other series'
 * identifier rules it out, naming that series; none, or one that does not
 * read as a number, leaves it ambiguous; and it never makes the 1998
 * series' name this series'.
 */
static void
test_same_name_identifier(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ LIGHTS_SAME, 1500000000 },
		{ LIGHTS_NOYEAR, 900000000 },
		{ LIGHTS_OTHER, 1500000000 },
		{ LIGHTS_NONE, 1500000000 },
		{ LIGHTS_ODD, 1500000000 },
		{ LIGHTS_OLD, 1500000000 },
		{ LIGHTS_TWO, 1500000000 }
	};
	/* (A negative number is not an identifier: Prowlarr's reader drops it.) */
	static const gint64 tvdb[] = { 360002, 360002, 345678, 0, -360002, 360002, 360002 };
	g_autofree gchar *text = NULL;
	gint64 series;
	AxisAcquireSearchReport report;

	G_STATIC_ASSERT(G_N_ELEMENTS(tvdb) == G_N_ELEMENTS(rels));
	set_route(fx, "/search/series", "{\"results\":[{\"id\":\"202\",\"kind\":\"series\",\"title\":\"Harbour Lights\","
		"\"year\":2024,\"ids\":{\"tvdb\":\"360002\"}},{\"id\":\"204\",\"kind\":\"series\",\"title\":\"Harbour Lights\","
		"\"year\":2024,\"ids\":{\"tvdb\":\"345678\"}},{\"id\":\"203\",\"kind\":\"series\",\"title\":\"Harbour Lights\","
		"\"year\":1998}]}");
	series = add_series(fx);
	set_releases_ids(fx, NULL, rels, tvdb, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 1, 2));
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, LIGHTS_SAME, "SELECT release_name FROM series_grab");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_qf(fx, "3", "SELECT n_compared FROM series_search");

	/* The series' own: this series, said so, and judged as its. */
	assert_qf(fx, "match|true", "SELECT match || '|' || accepted FROM series_candidate WHERE name = '" LIGHTS_SAME "'");
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" LIGHTS_SAME "'");
	g_assert_cmpstr(text, ==, "2 titles fit: 'Harbour Lights' (2024), 'Harbour Lights' (2024); its indexer says it is "
		"this series (TheTVDB 360002), and that decided it; it holds S01E02");
	g_clear_pointer(&text, g_free);
	assert_qf(fx, "match", "SELECT match FROM series_candidate WHERE name = '" LIGHTS_NOYEAR "'");
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" LIGHTS_NOYEAR "'");
	assert_contains(text, "3 titles fit");
	assert_contains(text, "its indexer says it is this series (TheTVDB 360002), and that decided it");
	g_clear_pointer(&text, g_free);
	assert_reason(fx, LIGHTS_TWO, "other_episode");

	/* The other series': not this series, that one named. */
	assert_qf(fx, "none|false|true", "SELECT match || '|' || accepted || '|' || safety FROM series_candidate WHERE name = '"
		LIGHTS_OTHER "'");
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" LIGHTS_OTHER "'");
	g_assert_cmpstr(text, ==, "its indexer says it is TheTVDB 345678, which is 'Harbour Lights' (2024), another series "
		"than this one (TheTVDB 360002)");
	g_clear_pointer(&text, g_free);
	assert_reason(fx, LIGHTS_OTHER, "no_match");

	/* None, or not a number: ambiguous, as before. */
	assert_qf(fx, "ambiguous", "SELECT match FROM series_candidate WHERE name = '" LIGHTS_NONE "'");
	assert_qf(fx, "ambiguous", "SELECT match FROM series_candidate WHERE name = '" LIGHTS_ODD "'");
	assert_reason(fx, LIGHTS_NONE, "ambiguous");

	/* The 1998 series' name stays that series'. */
	assert_qf(fx, "none", "SELECT match FROM series_candidate WHERE name = '" LIGHTS_OLD "'");
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" LIGHTS_OLD "'");
	assert_contains(text, "another series: it matches 'Harbour Lights' (1998)");
}

#define LIGHTS_YEAR "Harbour.Lights.2024.S01E02.1080p.WEB-DL.DDP5.1.H.264-YEAR"

/*
 * match-by-stated-identifier, scenario "A series filed under an older one of
 * its name".  An indexer that files this series under an older one of its
 * name (the 1998 series' TheTVDB identifier on every release): a name that
 * fits this series alone and states its year is still this series, and
 * says why; one without the year, or with the other's, is still ruled out.
 */
static void
test_same_name_year_outweighs_identifier(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ LIGHTS_YEAR, 1500000000 },
		{ LIGHTS_NOYEAR, 900000000 },
		{ LIGHTS_OLD, 1500000000 }
	};
	static const gint64 tvdb[] = { 345678, 345678, 345678 };
	g_autofree gchar *text = NULL;
	gint64 series;
	AxisAcquireSearchReport report;

	G_STATIC_ASSERT(G_N_ELEMENTS(tvdb) == G_N_ELEMENTS(rels));
	set_route(fx, "/search/series", "{\"results\":[{\"id\":\"202\",\"kind\":\"series\",\"title\":\"Harbour Lights\","
		"\"year\":2024,\"ids\":{\"tvdb\":\"360002\"}},{\"id\":\"203\",\"kind\":\"series\",\"title\":\"Harbour Lights\","
		"\"year\":1998,\"ids\":{\"tvdb\":\"345678\"}}]}");
	series = add_series(fx);
	set_releases_ids(fx, NULL, rels, tvdb, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 1, 2));
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, LIGHTS_YEAR, "SELECT release_name FROM series_grab");
	assert_qf(fx, "match|true", "SELECT match || '|' || accepted FROM series_candidate WHERE name = '" LIGHTS_YEAR "'");
	text = q(fx, "SELECT match_text FROM series_candidate WHERE name = '" LIGHTS_YEAR "'");
	assert_contains(text, "its indexer says it is TheTVDB 345678, which is 'Harbour Lights' (1998), another series "
		"than this one (TheTVDB 360002), but its name and year are this series'");
	g_clear_pointer(&text, g_free);
	assert_qf(fx, "none", "SELECT match FROM series_candidate WHERE name = '" LIGHTS_NOYEAR "'");
	assert_reason(fx, LIGHTS_NOYEAR, "no_match");
	assert_qf(fx, "none", "SELECT match FROM series_candidate WHERE name = '" LIGHTS_OLD "'");
	g_assert_cmpuint(n_adds(fx), ==, 1);
}

/* ── 6.6 The air date and its delay ─────────────────────────────── */

static void
test_air_delay(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *e1 = NULL;
	gint64 series = add_series(fx);
	gint64 tba = episode_id(fx, series, 2, 4);
	AxisTvScheduleReport report;

	/* 2026-11-13 00:30 UTC: S02E02 airs today, the hour has not passed. */
	axis_tv_set_clock(fx->tv, NOW_US - 35 * HOUR_US - HOUR_US / 2);
	assert_ep(fx, series, 2, 2, AXIS_TV_NOT_AIRED, "searched for from 2026-11-13 01:00 UTC");
	report = schedule(fx);
	g_assert_cmpuint(report.considered, ==, 5);
	/* Season 1 whole; S02E01 alone (one of season 2 has aired). */
	e1 = episode_key(fx, series, 2, 1);
	expected = g_strdup_printf("%s,season:1", e1);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, expected);
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");

	/* An hour later: aired, and season 2 is sought whole. */
	axis_tv_set_clock(fx->tv, NOW_US - 35 * HOUR_US + HOUR_US / 2);
	assert_ep(fx, series, 2, 2, AXIS_TV_WANTED, NULL);
	report = schedule(fx);
	g_assert_cmpuint(report.considered, ==, 6);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:2,season:1");

	/* No air date: never by the scheduler, however late. */
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	exec(fx, "UPDATE series_episode SET monitored = (id = %" G_GINT64_FORMAT ") WHERE series_id = %" G_GINT64_FORMAT,
		tba, series);
	axis_tv_set_clock(fx->tv, NOW_US + 400 * 24 * HOUR_US);
	report = schedule(fx);
	g_assert_cmpuint(report.considered, ==, 0);
	g_assert_cmpuint(report.queued, ==, 0);
	assert_ep(fx, series, 2, 4, AXIS_TV_NOT_AIRED, "No air date is known");
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search'");
	/* A person may still ask for it. */
	{
		g_autoptr(GError) error = NULL;
		gboolean created = FALSE;

		g_assert_true(axis_tv_request_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, tba, "manual", "root", &created,
			&error));
		g_assert_no_error(error);
		g_assert_true(created);
	}
}

/* ── Waiting for a better quality, then settling ──────────────── */

/* A profile of the series' own that takes WEB-DL 2160p at once, WEB-DL 1080p
 * after 14 days and HDTV 720p after 45, set as @series' (and its slug). */
static gchar *
use_waiting_profile(
	Fixture *fx,
	gint64   series
){
	AxisQualityProfile p;
	g_autofree gchar *text = NULL;

	axis_quality_profile_init(&p);
	p.allowed[0] = AXIS_QUALITY_WEBDL_2160P;
	p.allowed[1] = AXIS_QUALITY_WEBDL_1080P;
	p.tier[1] = 1;
	p.allowed[2] = AXIS_QUALITY_HDTV_720P;
	p.tier[2] = 2;
	p.n_allowed = 3;
	p.cutoff = AXIS_QUALITY_WEBDL_2160P;
	p.wait_days[1] = 14;
	p.wait_days[2] = 45;
	g_assert_true(axis_quality_profile_check(&p, NULL));
	text = axis_quality_profile_canonical(&p);
	/* (A profile of a person's own is custom_ and its id.) */
	exec(fx, "WITH n AS (SELECT nextval(pg_get_serial_sequence('quality_profile', 'id')) AS id)"
		" INSERT INTO quality_profile (id, slug, name, built_in, format, definition) OVERRIDING SYSTEM VALUE"
		" SELECT id, 'custom_' || id, 'Wait for 4K', false, 1, '%s' FROM n", text);
	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE name = 'Wait for 4K')"
		" WHERE id = %" G_GINT64_FORMAT, series);
	return q(fx, "SELECT slug FROM quality_profile WHERE name = 'Wait for 4K'");
}

/*
 * Spec: Wait for a better quality, then settle, for an episode.  A profile
 * of 2160p at once, 1080p after 14 days, 720p after 45: ten days after the
 * episode became wanted (long after it aired), its 1080p and 720p releases
 * are rejected with the day each is accepted from, nothing is grabbed, the
 * episode is wanted and says what it waits for, and its next search is the
 * first step's moment rather than the week its floor says; fifteen days in,
 * the 1080p is grabbed and the 720p still waits.  Its monitoring switched
 * off and on starts the wait over.
 */
static void
test_wait_episode(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ STORM_HDTV, 900000000 },
		{ STORM_WEBDL, 1500000000 }
	};
	g_autoptr(GError) error = NULL;
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	gint64 other = episode_id(fx, series, 2, 1);
	AxisAcquireSearchReport report;

	/* The module's clock is the database's here: the waits count from rows
	 * written by now(). */
	axis_tv_set_clock(fx->tv, g_get_real_time());
	g_free(use_waiting_profile(fx, series));
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	exec(fx, "UPDATE series_episode SET wanted_at = now() - interval '10 days', search_floor_s = 604800 WHERE id = %"
		G_GINT64_FORMAT, storm);

	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, storm, "scheduled", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "waiting");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, STORM_WEBDL, "wait");
	assert_reason(fx, STORM_HDTV, "wait");
	assert_qf(fx, "1", "SELECT count(*) FROM series_candidate WHERE name = '" STORM_WEBDL "' AND reasons::text LIKE"
		" '%%this profile waits 14 days for 2160p first%%'");
	assert_qf(fx, "t", "SELECT abs(extract(epoch FROM next_search_at - ((date_trunc('day',"
		" (wanted_at + interval '14 days' - interval '1 microsecond') AT TIME ZONE 'UTC') + interval '1 day')"
		" AT TIME ZONE 'UTC'))) < 1"
		" FROM series_episode WHERE id = %" G_GINT64_FORMAT, storm);
	assert_qf(fx, "604800", "SELECT search_floor_s FROM series_episode WHERE id = %" G_GINT64_FORMAT, storm);
	assert_ep(fx, series, 2, 2, AXIS_TV_WANTED, "Waiting for 2160p: 1080p is accepted from ");

	/* Fifteen days in: the 1080p, and not the 720p that still waits. */
	exec(fx, "UPDATE series_episode SET wanted_at = now() - interval '15 days' WHERE id = %" G_GINT64_FORMAT, storm);
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, storm, "scheduled", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, STORM_WEBDL, "SELECT release_name FROM series_grab");
	assert_reason(fx, STORM_HDTV, "wait");

	/* Switched off and on: wanted from now; on when already on: as it was. */
	exec(fx, "UPDATE series_episode SET wanted_at = now() - interval '20 days' WHERE id = %" G_GINT64_FORMAT, other);
	exec(fx, "UPDATE series_episode SET monitored = true WHERE id = %" G_GINT64_FORMAT, other);
	assert_qf(fx, "t", "SELECT wanted_at < now() - interval '19 days' FROM series_episode WHERE id = %" G_GINT64_FORMAT,
		other);
	exec(fx, "UPDATE series_episode SET monitored = false WHERE id = %" G_GINT64_FORMAT, other);
	exec(fx, "UPDATE series_episode SET monitored = true WHERE id = %" G_GINT64_FORMAT, other);
	assert_qf(fx, "t", "SELECT wanted_at > now() - interval '1 minute' FROM series_episode WHERE id = %" G_GINT64_FORMAT,
		other);
}

/*
 * What waits is searched again by the waits as they are now.  A profile
 * saved with shorter waits brings forward the next search of the episodes
 * that wait under it (and of no other); an air date that moves does the same
 * for the episode whose date moved, and no other.
 */
static void
test_wait_repaced(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ STORM_HDTV, 900000000 },
		{ STORM_WEBDL, 1500000000 }
	};
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) problems = axis_quality_problems_new();
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	gint64 other = episode_id(fx, series, 2, 1);
	g_autofree gchar *slug = NULL;
	g_autoptr(AxisQualityStored) stored = NULL;
	AxisAcquireSearchReport report;
	AxisQualityProfile p;
	gboolean changed = FALSE;

	axis_tv_set_clock(fx->tv, g_get_real_time());
	slug = use_waiting_profile(fx, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	exec(fx, "UPDATE series_episode SET wanted_at = now() - interval '10 days', search_floor_s = 604800 WHERE id = %"
		G_GINT64_FORMAT, storm);
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, storm, "scheduled", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "waiting");
	assert_qf(fx, "t", "SELECT next_search_at > now() + interval '3 days' FROM series_episode WHERE id = %"
		G_GINT64_FORMAT, storm);
	/* Another episode, not waiting, scheduled far on. */
	exec(fx, "UPDATE series_episode SET next_search_at = now() + interval '3 days' WHERE id = %" G_GINT64_FORMAT,
		other);

	/* An air date that moves: the episode that waits is due now, the other
	 * (which does not wait, and whose date is as it was) is as it was. */
	refetch_season(fx, series, 2, "{\"number\":2,\"name\":\"Season 2\",\"episodes\":["
		"{\"number\":1,\"id\":\"9201\",\"name\":\"Return\",\"air_date\":\"2026-11-06\"},"
		"{\"number\":2,\"id\":\"9202\",\"name\":\"Storm\",\"air_date\":\"2026-11-12\"},"
		"{\"number\":3,\"id\":\"9203\",\"name\":\"Undertow\",\"air_date\":\"2026-11-20\"},"
		"{\"number\":4,\"id\":\"9204\",\"name\":\"To Be Announced\"},"
		"{\"number\":5,\"id\":\"9205\",\"name\":\"Lighthouse\",\"air_date\":\"2026-11-27\"}]}");
	g_assert_cmpuint(sync_series(fx, series), >=, 1);
	assert_qf(fx, "2026-11-12", "SELECT air_date::text FROM series_episode WHERE id = %" G_GINT64_FORMAT, storm);
	assert_qf(fx, "t", "SELECT next_search_at IS NULL FROM series_episode WHERE id = %" G_GINT64_FORMAT, storm);
	assert_qf(fx, "t", "SELECT next_search_at > now() + interval '2 days' FROM series_episode WHERE id = %"
		G_GINT64_FORMAT, other);
	/* Put back as the search left it. */
	exec(fx, "UPDATE series_episode SET next_search_at = now() + interval '4 days' WHERE id = %" G_GINT64_FORMAT,
		storm);

	/* The same profile saved again, nothing changed: nothing is brought
	 * forward. */
	g_assert_true(axis_quality_store_get(fx->quality, slug, &stored, &error));
	g_assert_no_error(error);
	p = stored->profile;
	g_assert_true(axis_quality_store_save(fx->quality, slug, stored->revision, "Wait for 4K", &p, "root", &changed,
		problems, &error));
	g_assert_no_error(error);
	g_assert_false(changed);
	assert_qf(fx, "t", "SELECT next_search_at > now() + interval '3 days' FROM series_episode WHERE id = %"
		G_GINT64_FORMAT, storm);

	/* Shorter waits: the waiting episode is due now, to be paced by the new
	 * ones; the other is as it was. */
	p.wait_days[1] = 3;
	p.wait_days[2] = 6;
	g_assert_true(axis_quality_store_save(fx->quality, slug, stored->revision, "Wait for 4K", &p, "root", &changed,
		problems, &error));
	g_assert_no_error(error);
	g_assert_true(changed);
	assert_qf(fx, "t", "SELECT next_search_at IS NULL FROM series_episode WHERE id = %" G_GINT64_FORMAT, storm);
	assert_qf(fx, "t", "SELECT next_search_at > now() + interval '2 days' FROM series_episode WHERE id = %"
		G_GINT64_FORMAT, other);

	/* Searched again, it waits by the new waits: its first step has lifted
	 * (ten days in), so the 1080p is taken. */
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, storm, "scheduled", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
}

/* ── 3.4 A failed grab ──────────────────────────────────────────── */

static void
test_failure(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ STORM_WEBDL, 1500000000 },
		{ "Harbour.Lights.S02E02.1080p.WEB-DL.DDP5.1.H.264-OTHER", 1400000000 }
	};
	g_autofree gchar *ref = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	AxisAcquireSearchReport report;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, storm);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	ref = q(fx, "SELECT client_ref FROM download");
	axis_test_download_fake_set(fx->fake, ref, "failed", 0, NULL, "CRC error");
	poll(fx);
	g_assert_cmpuint(follow(fx).failed, ==, 1);
	/* Blocklisted, closed, and the episode sought again. */
	assert_qf(fx, "1", "SELECT count(*) FROM series_blocklist");
	assert_qf(fx, "failed", "SELECT close_reason FROM series_grab");
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE open");
	assert_qf(fx, "retry", "SELECT payload->>'cause' FROM job WHERE kind = 'tv.search' AND state = 'queued'");
	{
		g_autofree gchar *key = episode_key(fx, series, 2, 2);
		g_autofree gchar *queued = queued_searches(fx, series);

		g_assert_cmpstr(queued, ==, key);
	}
	/* The next best goes. */
	first = q(fx, "SELECT release_name FROM series_grab");
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, storm);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	second = q(fx, "SELECT release_name FROM series_grab WHERE closed_at IS NULL");
	g_assert_nonnull(second);
	g_assert_cmpstr(second, !=, first);
	assert_qf(fx, "t", "SELECT blocklisted FROM series_candidate WHERE name = (SELECT release_name FROM series_grab"
		" WHERE closed_at IS NOT NULL) AND search_id = (SELECT max(id) FROM series_search)");
	/* The history has it. */
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'failed' AND text LIKE '%%series'' blocklist"
		" now.%%'");
}

/* ── 6.7 The import, file by file ───────────────────────────────── */

#define ARRIVAL_FILE  "Harbour.Lights.S01E01.1080p.WEB-DL.DDP5.1.H.264-NTb.mkv"
#define LOW_TIDE_FILE "Harbour.Lights.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb.mkv"

/* A grab of S01E01 whose download holds S01E02 too, the special, an
 * episode the data does not have, and another series' episode. */
static void
test_import_extra(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		ARRIVAL_FILE, LOW_TIDE_FILE, "Harbour.Lights.S00E01.1080p.WEB-DL.DDP5.1.H.264-NTb.mkv",
		"Harbour.Lights.S01E09.1080p.WEB-DL.DDP5.1.H.264-NTb.mkv", "Fixture.Street.S01E01.1080p.WEB-DL-NTb.mkv",
		"Harbour.Lights.S01E01.1080p.WEB-DL.DDP5.1.H.264-NTb.en.srt", NULL
	};
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *episodes = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 import_id;

	episodes = g_strdup_printf("{%" G_GINT64_FORMAT "}", arrival);
	write_download(fx, "Harbour.Lights.S01E01.Extra", files);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01.Extra", "nzo_extra", episodes));
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv|"
		"Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	{
		g_autofree gchar *specials = season_dir(fx, 0);
		g_autofree gchar *none = videos_in(specials);

		g_assert_cmpstr(none, ==, "");
	}
	assert_qf(fx, "2", "SELECT count(*) FROM series_file");
	assert_ep(fx, series, 1, 1, AXIS_TV_UPGRADE_WANTED, NULL);
	assert_ep(fx, series, 1, 2, AXIS_TV_UPGRADE_WANTED, NULL);
	assert_ep(fx, series, 0, 1, AXIS_TV_UNMONITORED, NULL);
	/* Each left file says why. */
	text = q(fx, "SELECT reasons->0->>'t' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%S00E01%%'", import_id);
	assert_contains(text, "not wanted");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT reasons->0->>'t' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%S01E09%%'", import_id);
	assert_contains(text, "no such episode in the episode list");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT reasons->0->>'t' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%Fixture.Street%%'", import_id);
	assert_contains(text, "not Harbour Lights (2024)");
	assert_qf(fx, "3", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND reasons->0->>'c' = 'unmatched'", import_id);
	/* The subtitle beside its episode. */
	{
		g_autofree gchar *sub = g_build_filename(dir, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1]"
			"[x264]-NTb.en.srt", NULL);

		g_assert_true(g_file_test(sub, G_FILE_TEST_IS_REGULAR));
	}
	/* What the grab was for is in: done; the download removed. */
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", "nzo_extra"), ==, 1);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'imported'");
}

/* An episode's file from a Usenet job's folder: a file beside it that the import
 * did not take, which would keep an album's folder, goes with the episode's:
 * a large file, the episode hardlinked, or (@data: how files are taken) a small
 * archive, or (@data "bare") a file without an extension, the episode
 * hardlinked. */
static void
test_import_folder_large_file(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { ARRIVAL_FILE, NULL };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *folder = g_build_filename(fx->downloads, "Harbour.Lights.S01E01.Large", NULL);
	gboolean bare = g_strcmp0(data, "bare") == 0;
	g_autofree gchar *beside = g_build_filename(folder, bare ? "b1946ac92492d2347c6235b4d2611184" : data != NULL ?
		"Bonus disc.part01.rar" : "Bonus disc.iso", NULL);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *episodes = NULL;
	gint64 series = add_series(fx);
	const gchar *take = data != NULL && !bare ? data : AXIS_IMPORT_TAKE_HARDLINK;
	g_autofree gchar *done = g_strconcat(take, "/done", NULL);
	gint64 import_id;

	set(fx, AXIS_IMPORT_SETTING_TAKE, take);
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	axis_test_download_fake_set_category_dir(fx->fake, "/data/downloads");
	episodes = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 1));
	write_download(fx, "Harbour.Lights.S01E01.Large", files);
	write_media(beside, "not media", 1024, 4);
	if (data == NULL)
		g_assert_cmpint(truncate(beside, (off_t)600 * 1024 * 1024), ==, 0);
	else if (bare)
		g_assert_cmpint(truncate(beside, (off_t)1024 * 1024), ==, 0);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01.Large", "nzo_large", episodes));
	assert_import(fx, import_id, "imported");
	assert_qf(fx, done, "SELECT mode || '/' || folder_removal FROM import WHERE id = %" G_GINT64_FORMAT,
		import_id);
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
}

/* A scene's own file names, the grabbed release's group and a hyphen in
 * front of the series' name (issue 40): read once more without that group,
 * compared without case.  A file with another group in front is left, as
 * before, although its episode is wanted. */
static void
test_import_group_prefixed(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		"ntb-harbour.lights.s01e01.1080p.mkv", "grp-harbour.lights.s01e02.1080p.mkv", NULL
	};
	const gchar *release = "Harbour.Lights.S01E01.1080p.WEB-DL.DDP5.1.H.264-NTb";
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *episodes = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 import_id;

	episodes = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 1));
	write_download(fx, release, files);
	import_id = request_import(fx, add_download(fx, series, release, "nzo_group", episodes));
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	assert_ep(fx, series, 1, 1, AXIS_TV_UPGRADE_WANTED, NULL);
	assert_ep(fx, series, 1, 2, AXIS_TV_WANTED, NULL);
	text = q(fx, "SELECT reasons->0->>'c' || ': ' || (reasons->0->>'t') FROM import_file WHERE import_id = %"
		G_GINT64_FORMAT " AND path LIKE '%%grp-harbour%%'", import_id);
	assert_contains(text, "unmatched: ");
	assert_contains(text, "\"grp-harbour lights\"");
}

/* A download that holds nothing wanted is blocked, for a person; another
 * download of the series is imported meanwhile. */
static void
test_import_blocked(Fixture *fx, gconstpointer data)
{
	static const gchar *const nothing[] = { "Harbour.Lights.Behind.The.Scenes.1080p.WEB-DL-NTb.mkv", NULL };
	static const gchar *const arrival[] = { ARRIVAL_FILE, NULL };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *other = NULL;
	gint64 series = add_series(fx);
	gint64 blocked;
	gint64 import_id;

	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 2, 1));
	write_download(fx, "Harbour.Lights.S02E01.1080p.WEB-DL-NTb", nothing);
	blocked = request_import(fx, add_download(fx, series, "Harbour.Lights.S02E01.1080p.WEB-DL-NTb", "nzo_nothing",
		one));
	assert_import(fx, blocked, "blocked/nothing_wanted");
	assert_ep(fx, series, 2, 1, AXIS_TV_ATTENTION, "needs a person");

	other = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 1));
	write_download(fx, "Harbour.Lights.S01E01.WEB-DL", arrival);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01.WEB-DL", "nzo_arrival", other));
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	/* The blocked one is as it was. */
	assert_qf(fx, "blocked", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, blocked);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", "nzo_nothing"), ==, 0);
	/* Two of one series are never placing at once (the database's guard). */
	{
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, import_id);
		g_autoptr(GError) error = NULL;
		const gchar *params[1];

		exec(fx, "UPDATE import SET state = 'running' WHERE id = %" G_GINT64_FORMAT, blocked);
		params[0] = id;
		g_assert_false(axis_db_pool_exec(fx->t->pool, "UPDATE import SET state = 'running', finished_at = NULL"
			" WHERE id = $1::bigint", 1, params, NULL, &error));
		g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION);
	}
}

#define FAKE_EPISODE "Harbour.Lights.S02E02.1080p.WEB.h264-GRP"

/* Spec (block-fake-releases): a download of an episode that holds a program
 * (the episode's name with .exe), beside a video in a folder, a real-looking
 * episode, its subtitle and an .nfo.  Nothing of it is imported, and the
 * import does not wait for a person: it ends "Fake release".  The follow-up
 * puts the release on the series' blocklist by its name, closes the grab,
 * asks the client to remove it with its files, and queues a search for the
 * episode, as after a failed download; the history says so.  Once.  The next
 * search takes another release: the fake is refused from any indexer. */
static void
test_import_fake_release(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		FAKE_EPISODE ".exe", "readme/readme.mkv", FAKE_EPISODE ".mkv", FAKE_EPISODE ".en.srt", FAKE_EPISODE ".nfo",
		NULL
	};
	static const Rel rels[] = {
		{ FAKE_EPISODE, 1500000000 },
		{ STORM_WEBDL, 1400000000 }
	};
	g_autofree gchar *dir = season_dir(fx, 2);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *episodes = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *key = NULL;
	g_autofree gchar *name_key = axis_acquire_name_key(1, 0, NULL, FAKE_EPISODE);
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	gint64 download;
	gint64 import_id;

	episodes = g_strdup_printf("{%" G_GINT64_FORMAT "}", storm);
	write_download(fx, FAKE_EPISODE, files);
	download = add_download(fx, series, FAKE_EPISODE, "nzo_fake", episodes);
	exec(fx, "UPDATE series_grab SET name_key = '%s' WHERE download_id = %" G_GINT64_FORMAT, name_key, download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "dismissed/fake_release");
	text = q(fx, "SELECT reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_contains(text, "Fake release: the download held a program (" FAKE_EPISODE ".exe).");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file");
	assert_qf(fx, "0", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND role IS NOT NULL",
		import_id);
	assert_qf(fx, "program", "SELECT reasons->0->>'c' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path = '" FAKE_EPISODE ".exe'", import_id);
	assert_qf(fx, "fake_release", "SELECT reasons->0->>'c' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path = 'readme/readme.mkv'", import_id);
	assert_qf(fx, "0", "SELECT count(*) FROM series_event WHERE kind = 'import_blocked'");

	g_assert_cmpuint(follow(fx).failed, ==, 1);
	assert_qf(fx, "fake", "SELECT close_reason FROM series_grab");
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE open");
	assert_qf(fx, "fake|" FAKE_EPISODE "|Fake release: the download held a program: " FAKE_EPISODE ".exe. Axis imported "
		"nothing from it.", "SELECT reason || '|' || release_name || '|' || reason_text FROM series_blocklist");
	assert_qf(fx, "1", "SELECT count(*) FROM series_blocklist WHERE key = 'name:' || name_key AND info_hash IS NULL");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", "nzo_fake"), ==, 1);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove-data", "nzo_fake"), ==, 1);
	assert_qf(fx, "removed", "SELECT state FROM download WHERE id = %" G_GINT64_FORMAT, download);
	assert_qf(fx, "retry", "SELECT payload->>'cause' FROM job WHERE kind = 'tv.search' AND state = 'queued'");
	key = episode_key(fx, series, 2, 2);
	{
		g_autofree gchar *queued = queued_searches(fx, series);

		g_assert_cmpstr(queued, ==, key);
	}
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'blocklisted' AND text LIKE"
		" '%%Fake release: the download held a program: " FAKE_EPISODE ".exe.%%series'' blocklist now.%%'");
	assert_ep(fx, series, 2, 2, AXIS_TV_SEARCHING, "A search that holds it is queued.");
	/* Once. */
	g_assert_cmpuint(follow(fx).failed, ==, 0);
	assert_import(fx, import_id, "dismissed/fake_release");
	follow(fx);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", "nzo_fake"), ==, 1);
	assert_qf(fx, "1", "SELECT count(*) FROM series_blocklist");
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'blocklisted'");
	assert_qf(fx, "1", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued'");

	/* The next search: the same release from another indexer is refused, as
	 * on the blocklist, and the other one is taken. */
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	g_assert_cmpstr(search(fx, series, AXIS_TV_SCOPE_EPISODE, storm).outcome, ==, "grabbed");
	assert_qf(fx, STORM_WEBDL, "SELECT release_name FROM series_grab WHERE closed_at IS NULL");
	assert_qf(fx, "t", "SELECT blocklisted FROM series_candidate WHERE name = '" FAKE_EPISODE "' AND search_id ="
		" (SELECT max(id) FROM series_search)");
}

/* Spec (block-fake-releases): a small program of another name beside a good
 * episode, the dummy "RARBG_DO_NOT_MIRROR.exe" of a few hundred kilobytes, is
 * left alone: the episode is imported with its subtitle, the program is not,
 * the import's page says so, the release is not blocked and its download is
 * not given up on. */
static void
test_import_program_marker(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		"RARBG_DO_NOT_MIRROR.exe", FAKE_EPISODE ".mkv", FAKE_EPISODE ".en.srt", FAKE_EPISODE ".nfo", NULL
	};
	g_autofree gchar *dir = season_dir(fx, 2);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *episodes = NULL;
	g_autofree gchar *name_key = axis_acquire_name_key(1, 0, NULL, FAKE_EPISODE);
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	gint64 download;
	gint64 import_id;

	episodes = g_strdup_printf("{%" G_GINT64_FORMAT "}", storm);
	write_download(fx, FAKE_EPISODE, files);
	download = add_download(fx, series, FAKE_EPISODE, "nzo_marker", episodes);
	exec(fx, "UPDATE series_grab SET name_key = '%s' WHERE download_id = %" G_GINT64_FORMAT, name_key, download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpuint(strlen(placed), >, 0);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file");
	assert_qf(fx, "1", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path ="
		" 'RARBG_DO_NOT_MIRROR.exe' AND role IS NULL AND NOT accepted AND reasons @> '[{\"c\": \"program\"}]'"
		" AND reasons::text LIKE '%%RARBG_DO_NOT_MIRROR.exe: a program, not imported%%'", import_id);
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab");
	assert_qf(fx, "0", "SELECT count(*) FROM series_blocklist");
	assert_qf(fx, "0", "SELECT count(*) FROM series_event WHERE kind = 'blocklisted'");
	follow(fx);
	assert_qf(fx, "0", "SELECT count(*) FROM series_blocklist");
}

/* Spec (block-fake-releases): the case that was seen.  A large program named
 * as the release beside a short video in a folder that the import already
 * refuses: a fake, whatever else it holds. */
static void
test_import_program_lure(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { FAKE_EPISODE ".exe", "readme/readme.mkv", NULL };
	g_autofree gchar *program = NULL;
	g_autofree gchar *episodes = NULL;
	g_autofree gchar *name_key = axis_acquire_name_key(1, 0, NULL, FAKE_EPISODE);
	gint64 series = add_series(fx);
	gint64 storm = episode_id(fx, series, 2, 2);
	gint64 download;
	gint64 import_id;

	episodes = g_strdup_printf("{%" G_GINT64_FORMAT "}", storm);
	write_download(fx, FAKE_EPISODE, files);
	program = g_build_filename(fx->downloads, FAKE_EPISODE, FAKE_EPISODE ".exe", NULL);
	g_assert_cmpint(truncate(program, (off_t)(1100ull * 1024 * 1024)), ==, 0);
	download = add_download(fx, series, FAKE_EPISODE, "nzo_lure", episodes);
	exec(fx, "UPDATE series_grab SET name_key = '%s' WHERE download_id = %" G_GINT64_FORMAT, name_key, download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "dismissed/fake_release");
	assert_qf(fx, "1", "SELECT count(*) FROM import WHERE id = %" G_GINT64_FORMAT " AND reason_text LIKE"
		"'%%The program is large (1.1%%'", import_id);
	g_assert_cmpuint(follow(fx).failed, ==, 1);
	assert_qf(fx, "fake", "SELECT close_reason FROM series_grab");
}

/* The runtime check of an episode's file (each file here runs 45 minutes):
 * longer than the episode but at most 3 times as long is imported with a
 * note on the file; more than 3 times as long is blocked; shorter is held
 * to the setting, as before.  (The files are small: the profile's size per
 * minute, which a known runtime brings in, is overridden on each.) */
static void
test_import_runtime_episode(Fixture *fx, gconstpointer data)
{
	static const gchar *const arrival[] = { ARRIVAL_FILE, NULL };
	static const gchar *const low_tide[] = { LOW_TIDE_FILE, NULL };
	static const gchar *const second[] = { "Harbour.Lights.S02E01.1080p.WEB-DL.DDP5.1.H.264-NTb.mkv", NULL };
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *three = NULL;
	g_autofree gchar *note = NULL;
	g_autofree gchar *why = NULL;
	gint64 series = add_series(fx);
	gint64 import_id;

	exec(fx, "UPDATE series_episode SET runtime_minutes = CASE WHEN season_number = 1 AND number = 1 THEN 20"
		" WHEN season_number = 1 AND number = 2 THEN 10 WHEN season_number = 2 AND number = 1 THEN 90 END"
		" WHERE series_id = %" G_GINT64_FORMAT " AND ((season_number = 1 AND number IN (1, 2)) OR (season_number = 2"
		" AND number = 1))", series);

	/* 45 minutes for 20: past 25 percent and 10 minutes, not 3 times. */
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 1));
	write_download(fx, "Harbour.Lights.S01E01.WEB-DL", arrival);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01.WEB-DL", "nzo_long", one));
	exec(fx, "UPDATE import SET override_codes = '{quality}' WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_import(fx, import_id, "imported");
	assert_ep(fx, series, 1, 1, AXIS_TV_UPGRADE_WANTED, NULL);
	note = q(fx, "SELECT string_agg(r->>'c' || '/' || (r->>'o') || ': ' || (r->>'t'), ' | ') FROM import_file f,"
		" jsonb_array_elements(f.reasons) r WHERE f.import_id = %" G_GINT64_FORMAT " AND f.accepted", import_id);
	assert_contains(note, "episode/false: Holds S01E01 (Arrival): imported.");
	assert_contains(note, "runtime_long/false: Longer than expected: the file runs 45 min and S01E01 runs 20 min. A "
		"longer episode file is blocked only when it runs more than 3 times as long, so it was not held for this.");
	assert_qf(fx, "0", "SELECT jsonb_array_length(blockers)::text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);

	/* 45 minutes for 10: more than 3 times as long. */
	two = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 2));
	write_download(fx, "Harbour.Lights.S01E02.WEB-DL", low_tide);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E02.WEB-DL", "nzo_three", two));
	exec(fx, "UPDATE import SET override_codes = '{quality}' WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_import(fx, import_id, "blocked/runtime");
	why = q(fx, "SELECT blockers->0->>'t' FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpstr(why, ==, "The file runs 45 min; S01E02 runs 10 min: more than 3 times as long. A longer episode "
		"file is blocked only then (Settings, Imports, \"Runtime difference that blocks an import\").");
	assert_qf(fx, "true", "SELECT (blockers->0->>'o')::boolean::text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_clear_pointer(&why, g_free);

	/* 45 minutes for 90: shorter, by the setting as before. */
	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 2, 1));
	write_download(fx, "Harbour.Lights.S02E01.WEB-DL", second);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S02E01.WEB-DL", "nzo_short", three));
	exec(fx, "UPDATE import SET override_codes = '{quality}' WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_import(fx, import_id, "blocked/runtime");
	why = q(fx, "SELECT blockers->0->>'t' FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_contains(why, "The file runs 45 min; S02E01 runs 1 h 30 min: more than \"Runtime difference that blocks an "
		"import\" allows (25 percent, and at least 10 minutes; Settings, Imports).");
}

/* An upgrade of one episode leaves the other's file as it is. */
static void
test_import_upgrade(Fixture *fx, gconstpointer data)
{
	static const gchar *const first[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	static const gchar *const better[] = { "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND.mkv", NULL };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *pair = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *low_tide_path = NULL;
	GStatBuf before;
	GStatBuf after;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 import_id;
	gint64 low_tide_file;

	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", first);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "nzo_first", pair));
	assert_import(fx, import_id, "imported");
	low_tide_path = g_build_filename(dir, "Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]"
		"-NTb.mkv", NULL);
	g_assert_cmpint(g_lstat(low_tide_path, &before), ==, 0);
	low_tide_file = qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, low_tide);

	/* A BluRay of S01E01: it replaces S01E01's file only. */
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", arrival);
	write_download(fx, "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND", better);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND",
		"nzo_better", one));
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	assert_qf(fx, "t", "SELECT upgrade FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "bluray_1080p", "SELECT sf.quality FROM series_file sf JOIN series_file_episode e ON e.file_id ="
		" sf.file_id JOIN library_file lf ON lf.id = sf.file_id WHERE e.episode_id = %" G_GINT64_FORMAT
		" AND lf.state = 'present'", arrival);
	assert_ep(fx, series, 1, 1, AXIS_TV_IN_LIBRARY, NULL);
	/* The other episode's file: the same file, still linked. */
	g_assert_cmpint(g_lstat(low_tide_path, &after), ==, 0);
	g_assert_cmpuint((guint64)after.st_ino, ==, (guint64)before.st_ino);
	g_assert_cmpint((gint64)after.st_mtime, ==, (gint64)before.st_mtime);
	assert_qf(fx, "present", "SELECT state FROM library_file WHERE id = %" G_GINT64_FORMAT, low_tide_file);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, low_tide, low_tide_file);
	assert_ep(fx, series, 1, 2, AXIS_TV_UPGRADE_WANTED, NULL);
	/* The replaced file is in the recycle folder, not gone. */
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
}

/* A plugin that says no to an episode's replacement only when its new file is
 * ready: the import waits for a person, as a film's does, and nothing of the
 * old file is lost; let go, it is imported. */
static void
test_import_upgrade_refused_late(Fixture *fx, gconstpointer data)
{
	static const gchar *const first[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	static const gchar *const better[] = { "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND.mkv", NULL };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *pair = NULL;
	g_autofree gchar *one = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 import_id;
	AxisTestPlugins plugins;

	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", first);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "nzo_first", pair));
	assert_import(fx, import_id, "imported");
	axis_test_plugins_attach(&plugins, fx->t->db, fx->t->pool, "replace.before=deny-again");
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", arrival);
	write_download(fx, "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND", better);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND",
		"nzo_better", one));
	/* Waits for a person (not partly imported with the episode failed). */
	assert_import(fx, import_id, "blocked/plugin");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv|"
		"Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	/* Let go: imported. */
	axis_test_plugins_detach(&plugins);
	exec(fx, "UPDATE import SET state = 'waiting', reason = NULL, reason_text = NULL, blockers = '[]' WHERE id = %"
		G_GINT64_FORMAT, import_id);
	assert_import(fx, import_id, "imported");
	g_free(placed);
	placed = videos_in(dir);
	g_assert_nonnull(strstr(placed, "Arrival [BluRay 1080p]"));
}

/* add-manual-search: a manual search lists, grabs nothing and moves no
 * schedule; a release the profile rejects, grabbed by hand, is imported with
 * the profile set aside (and Grab it anyway's too); a file a hand grab is
 * not better than is replaced only with the tick. */
#define BETTER_ARRIVAL "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND"
#define WORSE_ARRIVAL  "Harbour.Lights.S01E01.1080p.WEB-DL.DDP5.1.H.264-NTb"

static void
test_hand_grab_import(Fixture *fx, gconstpointer data)
{
	static const Rel storm[] = { { STORM_WEBDL, 1500000000 } };
	static const Rel back[] = { { RETURN_WEBDL, 1500000000 } };
	static const gchar *const storm_files[] = { STORM_WEBDL ".mkv", NULL };
	static const gchar *const back_files[] = { RETURN_WEBDL ".mkv", NULL };
	static const gchar *const better_files[] = { BETTER_ARRIVAL ".mkv", NULL };
	static const gchar *const worse_files[] = { WORSE_ARRIVAL ".mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	gint64 series = add_series(fx);
	gint64 storm_id = episode_id(fx, series, 2, 2);
	gint64 back_id = episode_id(fx, series, 2, 1);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 candidate;
	gint64 grab = 0;
	gint64 download;
	gint64 import_id;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireSearchReport report;
	AxisAcquireHandTicks ticks = { FALSE, FALSE, NULL, NULL };
	AxisAcquireHandGrabbed grabbed;

	/* Not better than the file in the library: a BluRay of S01E01 first. */
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", arrival);
	write_download(fx, BETTER_ARRIVAL, better_files);
	import_id = request_import(fx, add_download(fx, series, BETTER_ARRIVAL, "nzo_better", one));
	assert_import(fx, import_id, "imported");
	/* A WEB-DL grabbed by hand without the tick: not imported over it. */
	write_download(fx, WORSE_ARRIVAL, worse_files);
	download = add_download(fx, series, WORSE_ARRIVAL, "nzo_worse", one);
	exec(fx, "UPDATE series_grab SET manual = true, set_aside = 'hand' WHERE download_id = %" G_GINT64_FORMAT,
		download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/not_upgrade");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv");
	/* With the tick, for that very file at the quality shown, it replaces
	 * it. */
	exec(fx, "UPDATE series_grab SET replaces_files = jsonb_build_array(jsonb_build_object('f', (SELECT file_id FROM"
		" series_file_episode WHERE episode_id = %" G_GINT64_FORMAT "), 'q', 'bluray_1080p', 'r', null))"
		" WHERE download_id = %" G_GINT64_FORMAT, arrival, download);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "imported");
	g_clear_pointer(&placed, g_free);
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	assert_qf(fx, "t", "SELECT upgrade FROM import WHERE id = %" G_GINT64_FORMAT, import_id);

	/* A profile that allows no 1080p. */
	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE slug = 'uhd') WHERE id = %"
		G_GINT64_FORMAT, series);

	/* A manual search: every release kept, nothing grabbed, no schedule
	 * moved, no state changed. */
	set_releases(fx, storm, G_N_ELEMENTS(storm));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, storm_id, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "listed");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab WHERE release_name = '" STORM_WEBDL "'");
	assert_qf(fx, "t", "SELECT last_search_at IS NULL AND next_search_at IS NULL AND search_floor_s = 21600"
		" FROM series_episode WHERE id = %" G_GINT64_FORMAT, storm_id);
	assert_qf(fx, "list|listed", "SELECT cause || '|' || outcome FROM series_search ORDER BY id DESC LIMIT 1");
	assert_reason(fx, STORM_WEBDL, "not_allowed");
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search'");
	assert_ep(fx, series, 2, 2, AXIS_TV_WANTED, NULL);

	/* Grab this one: sent by hand, the profile set aside. */
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" STORM_WEBDL "'");
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_SENT);
	grab = grabbed.grab_id;
	g_assert_cmpint(grab, >, 0);
	assert_qf(fx, "true|hand|[]|false", "SELECT manual::text || '|' || set_aside || '|' || replaces_files::text || '|'"
		" || numbering_ok::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "root", "SELECT grabbed_by FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "1", "SELECT count(*) FROM series_grab WHERE id = %" G_GINT64_FORMAT " AND why LIKE"
		" 'Chosen by root by hand from a manual search, the quality profile 4K set aside%%'", grab);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'grabbed' AND text LIKE 'Grabbed by hand %%'"
		" AND grab_id = %" G_GINT64_FORMAT, grab);
	assert_ep(fx, series, 2, 2, AXIS_TV_DOWNLOADING, STORM_WEBDL);
	/* Its import: the profile rejects the file, and it is imported. */
	ref = q(fx, "SELECT client_ref FROM download d JOIN series_grab g ON g.download_id = d.id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	write_download(fx, STORM_WEBDL, storm_files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 1500000000, "/data/downloads/" STORM_WEBDL, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT i.id FROM import i JOIN series_grab g ON g.download_id = i.download_id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, storm_id);

	/* Grab it anyway, from an automatic search: its import too. */
	set_releases(fx, back, G_N_ELEMENTS(back));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, back_id);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" RETURN_WEBDL "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	assert_qf(fx, "anyway", "SELECT set_aside FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	g_clear_pointer(&ref, g_free);
	ref = q(fx, "SELECT client_ref FROM download d JOIN series_grab g ON g.download_id = d.id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	write_download(fx, RETURN_WEBDL, back_files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 1500000000, "/data/downloads/" RETURN_WEBDL, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT i.id FROM import i JOIN series_grab g ON g.download_id = i.download_id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, back_id);
}

/* add-manual-search (review): what a person set aside is for the episodes
 * their grab claimed.  A download grabbed by hand for S01E01 that holds
 * S01E02 too: S01E01's file is imported with the profile set aside, and
 * S01E02's is judged as any import's (the profile allows no 1080p). */
static void
test_hand_grab_claimed(Fixture *fx, gconstpointer data)
{
	static const gchar *const both[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	g_autofree gchar *one = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 download;
	gint64 import_id;

	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE slug = 'uhd') WHERE id = %"
		G_GINT64_FORMAT, series);
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", arrival);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", both);
	download = add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "nzo_claimed", one);
	exec(fx, "UPDATE series_grab SET manual = true, set_aside = 'hand' WHERE download_id = %" G_GINT64_FORMAT,
		download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, arrival);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, low_tide);
	assert_qf(fx, "t", "SELECT accepted FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%S01E01%%'", import_id);
	assert_qf(fx, "f", "SELECT accepted FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%S01E02%%'", import_id);
}

/* add-manual-search (review): a release that numbers its episodes
 * differently from the series' data (S01E04E05: there is no S01E05) is
 * never taken with one click; Grab this one warns, needs a tick of its own,
 * and its import does what the warning said (the file is placed for S01E04
 * alone, the other number noted).  A grab by hand whose import can take no
 * file lets go of its episodes and says so in the history. */
#define NUMBERED       "Harbour.Lights.S01E04E05.1080p.WEB-DL.DDP5.1.H.264-NTb"
#define NUMBERED_STUCK "Harbour.Lights.S01E03E05.1080p.WEB-DL.DDP5.1.H.264-NTb"

/* add-attention-notices, after the N2 review (S5): a release numbered beyond
 * the series' data in part is counted as one that waits for a person
 * (series_search.n_person_only) only when taking it would give the search
 * what it looked for.  One that holds another episode than the one searched
 * for is left for that reason first; it is stored as numbered beyond the data
 * all the same (no one click takes it), and is not counted. */
static void
test_person_only_beside(Fixture *fx, gconstpointer data)
{
	static const Rel numbered[] = { { NUMBERED, 2900000000 } };
	gint64 series = add_series(fx);
	gint64 slack = episode_id(fx, series, 1, 4);
	gint64 high = episode_id(fx, series, 1, 3);
	g_autofree gchar *text = NULL;
	AxisAcquireSearchReport report;

	set_releases(fx, numbered, G_N_ELEMENTS(numbered));
	/* S01E04E05, searched for S01E04: a person's Grab this one fills it. */
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, slack);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	assert_qf(fx, "1", "SELECT n_person_only FROM series_search WHERE episode_id = %" G_GINT64_FORMAT, slack);

	/* The same release, searched for S01E03: it holds other episodes. */
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, high);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	text = q(fx, "SELECT c.reasons::text FROM series_candidate c JOIN series_search s ON s.id = c.search_id"
		" WHERE s.episode_id = %" G_GINT64_FORMAT, high);
	assert_contains(text, "not S01E03 that was searched for");
	assert_contains(text, "only Grab this one, from a manual search, takes it");
	assert_qf(fx, "0", "SELECT n_person_only FROM series_search WHERE episode_id = %" G_GINT64_FORMAT, high);
}

static void
test_hand_grab_numbering(Fixture *fx, gconstpointer data)
{
	static const Rel numbered[] = { { NUMBERED, 2900000000 } };
	static const gchar *const numbered_files[] = { NUMBERED ".mkv", NULL };
	static const gchar *const stuck_files[] = { NUMBERED_STUCK ".mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisAcquireHandPreview) preview = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *three = NULL;
	gint64 series = add_series(fx);
	gint64 slack = episode_id(fx, series, 1, 4);
	gint64 high = episode_id(fx, series, 1, 3);
	gint64 candidate;
	gint64 grab = 0;
	gint64 download;
	gint64 import_id;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireSearchReport report;
	AxisAcquireHandTicks ticks = { FALSE, FALSE, NULL, NULL };
	AxisAcquireHandGrabbed grabbed;

	/* An automatic search never takes it, and no one click does. */
	set_releases(fx, numbered, G_N_ELEMENTS(numbered));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, slack);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" NUMBERED "' ORDER BY id DESC LIMIT 1");
	g_assert_false(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_REFUSED);
	g_assert_nonnull(strstr(error->message, "only Grab this one, from a manual search, takes it"));
	g_clear_error(&error);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");
	g_assert_cmpuint(n_adds(fx), ==, 0);

	/* A manual search lists it; Grab this one warns, as the confirmation
	 * shows it. */
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, slack, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" NUMBERED "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_hand_preview(fx->tv, series, candidate, &preview, &error));
	g_assert_no_error(error);
	g_assert_null(preview->refused);
	g_assert_cmpstr(preview->missing, ==, "S01E05");
	g_assert_nonnull(preview->numbering);
	g_assert_true(g_str_has_prefix(preview->numbering, "This release numbers its episodes differently from the "
		"series' data (it names S01E05, which the data does not have). Files are placed by number, so they may land "
		"on the wrong episodes."));
	/* Without its tick: nothing sent. */
	g_assert_false(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_REFUSED);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_NEEDS_TICK);
	g_clear_error(&error);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");
	/* With it: sent, the tick recorded. */
	ticks.numbering = TRUE;
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_SENT);
	g_assert_true(grabbed.numbering);
	grab = grabbed.grab_id;
	assert_qf(fx, "hand|t", "SELECT set_aside || '|' || CASE WHEN numbering_ok THEN 't' ELSE 'f' END FROM series_grab"
		" WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "1", "SELECT count(*) FROM series_grab WHERE id = %" G_GINT64_FORMAT " AND why LIKE"
		" '%%; numbered differently from the data, as ticked.'", grab);
	/* Its import: the file placed for S01E04 alone, the other number noted. */
	ref = q(fx, "SELECT client_ref FROM download d JOIN series_grab g ON g.download_id = d.id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	write_download(fx, NUMBERED, numbered_files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 2900000000, "/data/downloads/" NUMBERED, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT i.id FROM import i JOIN series_grab g ON g.download_id = i.download_id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, slack);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode");
	assert_qf(fx, "1", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND accepted AND"
		" reasons::text LIKE '%%Its name also says S01E05, which the series'' data does not have: it is placed for"
		" S01E04 alone.%%'", import_id);
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);

	/* A grab by hand whose import can take no file (it was not ticked):
	 * blocked, and its episodes let go, said in the history. */
	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", high);
	write_download(fx, NUMBERED_STUCK, stuck_files);
	download = add_download(fx, series, NUMBERED_STUCK, "nzo_stuck", three);
	exec(fx, "UPDATE series_grab SET manual = true, set_aside = 'hand' WHERE download_id = %" G_GINT64_FORMAT,
		download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "not_imported", "SELECT close_reason FROM series_grab WHERE download_id = %" G_GINT64_FORMAT,
		download);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE open AND episode_id = %" G_GINT64_FORMAT, high);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'abandoned' AND text LIKE 'The grab by hand of "
		NUMBERED_STUCK " is let go: its import could take no file of the download.%%S01E03 may be searched for"
		" again; the download is left with its client.'");
	/* Not a grab by hand: it stays open, for a person (as before). */
	g_clear_pointer(&three, g_free);
	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", high);
	download = add_download(fx, series, NUMBERED_STUCK, "nzo_stuck_auto", three);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "t", "SELECT closed_at IS NULL FROM series_grab WHERE download_id = %" G_GINT64_FORMAT, download);
}

/* add-manual-search (review): an administrator's accepted Grab sets nothing
 * aside (marked manual, its import judged by the profile); a grab by hand
 * that fails is followed by no automatic search (the history says to choose
 * again), where an automatic one's is. */
static void
test_hand_grab_follow(Fixture *fx, gconstpointer data)
{
	static const Rel storm[] = { { STORM_WEBDL, 1500000000 } };
	static const Rel back[] = { { RETURN_WEBDL, 1500000000 } };
	static const gchar *const storm_files[] = { STORM_WEBDL ".mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ref = NULL;
	gint64 series = add_series(fx);
	gint64 storm_id = episode_id(fx, series, 2, 2);
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireSearchReport report;
	AxisAcquireHandTicks ticks = { FALSE, FALSE, NULL, NULL };
	AxisAcquireHandGrabbed grabbed;

	/* Grab, on a release the profile accepts: manual, nothing set aside. */
	set_releases(fx, storm, G_N_ELEMENTS(storm));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, storm_id, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" STORM_WEBDL "' AND accepted");
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	assert_qf(fx, "t", "SELECT manual AND set_aside IS NULL FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	/* Its import is the profile's: with one that allows no 1080p now, it is
	 * not imported. */
	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE slug = 'uhd') WHERE id = %"
		G_GINT64_FORMAT, series);
	ref = q(fx, "SELECT client_ref FROM download d JOIN series_grab g ON g.download_id = d.id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	write_download(fx, STORM_WEBDL, storm_files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 1500000000, "/data/downloads/" STORM_WEBDL, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT i.id FROM import i JOIN series_grab g ON g.download_id = i.download_id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	{
		g_autofree gchar *state = run_import(fx, import_id);

		if (!g_str_has_prefix(state, "blocked"))
			g_error("the import of an accepted grab under a profile that allows no 1080p: %s", state);
	}
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, storm_id);

	/* Grab this one from a manual search of the whole series, then its
	 * download fails: no search follows it, and the history says why. */
	set_releases(fx, back, G_N_ELEMENTS(back));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SERIES, 0, "list", "root", NULL, &report, &error));
	g_assert_no_error(error);
	candidate = qi(fx, "SELECT c.id FROM series_candidate c JOIN series_search s ON s.id = c.search_id WHERE c.name = '"
		RETURN_WEBDL "' AND s.scope = 'series'");
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	grab = grabbed.grab_id;
	assert_qf(fx, "series", "SELECT scope FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	g_clear_pointer(&ref, g_free);
	ref = q(fx, "SELECT client_ref FROM download d JOIN series_grab g ON g.download_id = d.id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	axis_test_download_fake_set(fx->fake, ref, "failed", 0, NULL, "CRC error");
	poll(fx);
	g_assert_cmpuint(follow(fx).failed, ==, 1);
	assert_qf(fx, "failed", "SELECT close_reason FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search'");
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'skipped' AND grab_id = %" G_GINT64_FORMAT
		" AND text = 'No search follows the failed grab by hand of " RETURN_WEBDL ": it was chosen from a manual"
		" search, so the next release is chosen by hand too. Use Manual search again, or wait for the scheduled"
		" search.'", grab);
}

/* A failure on one file: what was imported stays; the failed episode is
 * left as it was; tried again, then partly imported; retried by hand. */
static void
import_partial(
	Fixture  *fx,
	gboolean  torrent
){
	static const gchar *const files[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *pair = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 download;
	gint64 import_id;

	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", files);
	download = add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "nzo_pair", pair);
	if (torrent)
		exec(fx, "UPDATE download SET protocol = 'torrent' WHERE id = %" G_GINT64_FORMAT, download);
	import_id = request_import(fx, download);
	/* S01E02's copy fails, every time. */
	hook_set(fx, "temp", "S01E02", AXIS_IMPORT_HOOK_FAIL, 0);
	assert_import(fx, import_id, "waiting/place_failed");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, arrival);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, low_tide);
	text = q(fx, "SELECT note FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE '%%S01E02%%'"
		" AND role = 'episode'", import_id);
	g_assert_nonnull(text);
	assert_import(fx, import_id, "waiting/place_failed");
	assert_import(fx, import_id, "partial/partly_imported");
	g_assert_cmpuint(fx->hook.fired, ==, 3);
	/* Imported once; the other episode untouched; said so. */
	g_clear_pointer(&placed, g_free);
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file");
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT reason_text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_contains(text, "Partly imported: 1 of 2 files are in the library");
	assert_contains(text, "S01E02");
	assert_ep(fx, series, 1, 2, AXIS_TV_ATTENTION, "Partly imported");
	assert_ep(fx, series, 1, 1, AXIS_TV_UPGRADE_WANTED, NULL);
	/* Not every wanted file is in: the download stays at its client, the
	 * grab stays open. */
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
	assert_qf(fx, "completed", "SELECT state FROM download WHERE id = %" G_GINT64_FORMAT, download);
	assert_qf(fx, "t", "SELECT closed_at IS NULL FROM series_grab");
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'import_blocked'");

	/* Put right, and retried: the rest goes, the first is not placed again. */
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "imported");
	g_clear_pointer(&placed, g_free);
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv|"
		"Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	assert_qf(fx, "2", "SELECT count(*) FROM series_file");
	assert_qf(fx, "2", "SELECT count(*) FROM library_file WHERE root_id = %" G_GINT64_FORMAT " AND kind = 'video'",
		fx->root_id);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", "nzo_pair"), ==, 1);
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab");
	assert_ep(fx, series, 1, 2, AXIS_TV_UPGRADE_WANTED, NULL);
	if (torrent)
		/* The torrent goes with its data once every wanted file is in. */
		g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove-data", "nzo_pair"), ==, 1);
}

static void
test_import_partial(Fixture *fx, gconstpointer data)
{
	import_partial(fx, FALSE);
}

/*
 * A season pack of which three episodes could each be neither given their names
 * nor put back.  All three stay recorded, also by a next run that finds them so:
 * each may be the only copy.  Once there is room, the whole season is in.
 */
static void
test_import_three_stranded(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-DEMAND.mkv",
		"Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-DEMAND.mkv", NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *folder = g_build_filename(fx->downloads, PACK_S01, NULL);
	AxisTestStrand strand = { fx->t->db, folder, fx->shows, 0, 3, 0 };
	gint64 series = add_series(fx);
	g_autofree gchar *ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%"
		G_GINT64_FORMAT "}", episode_id(fx, series, 1, 1), episode_id(fx, series, 1, 2), episode_id(fx, series, 1, 3),
		episode_id(fx, series, 1, 4));
	gint64 import_id;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*a moved file could not be put back in the download*");
	write_download(fx, PACK_S01, files);
	import_id = request_import(fx, add_download(fx, series, PACK_S01, "nzo_stranded", ids));
	axis_import_set_hook(fx->import, axis_test_strand_hook, &strand);
	assert_import(fx, import_id, "blocked/moved_file_kept");
	axis_import_set_hook(fx->import, hook_fn, &fx->hook);
	axis_test_strand_assert(&strand);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "blocked/moved_file_kept");
	axis_test_strand_assert(&strand);
	axis_test_strand_make_room(&strand);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "4", "SELECT count(*) FROM series_file_episode");
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
}

/* The same for a torrent hardlinked (import.take_files hardlink), which is
 * removed with its data only when every wanted file of the pack is in. */
static void
test_import_partial_torrent(Fixture *fx, gconstpointer data)
{
	set(fx, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK);
	import_partial(fx, TRUE);
}

/* Spec (import): A partly imported pack whose download is deleted ("Delete
 * this download"): the episodes placed keep their files and their links, the
 * grab is closed, and the other episodes it held are wanted again.  And A
 * file that is also in the library: the confirmation says that it stays, the
 * download's name goes, the library's file keeps its inode. */
static void
test_delete_download_partial_pack(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisImportDeletePreview) preview = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *folder = g_build_filename(fx->downloads, "Harbour.Lights.S01E01-E02.WEB-DL", NULL);
	g_autofree gchar *placed = g_build_filename(dir,
		"Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv", NULL);
	g_autofree gchar *pair = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	AxisImportDeleteOutcome outcome = AXIS_IMPORT_DELETE_WAITING;
	GStatBuf before;
	GStatBuf now;
	gint64 download;
	gint64 import_id;

	/* A torrent of two episodes, hardlinked; the second cannot be placed. */
	set(fx, AXIS_IMPORT_SETTING_TAKE, AXIS_IMPORT_TAKE_HARDLINK);
	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", files);
	download = add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "torrent_pair", pair);
	exec(fx, "UPDATE download SET protocol = 'torrent' WHERE id = %" G_GINT64_FORMAT, download);
	/* Its client deletes a torrent's files when it removes it with them. */
	axis_test_download_fake_set_data_dir(fx->fake, fx->downloads);
	import_id = request_import(fx, download);
	hook_set(fx, "temp", "S01E02", AXIS_IMPORT_HOOK_FAIL, 0);
	assert_import(fx, import_id, "waiting/place_failed");
	assert_import(fx, import_id, "waiting/place_failed");
	assert_import(fx, import_id, "partial/partly_imported");
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	g_assert_cmpint(g_lstat(placed, &before), ==, 0);
	g_assert_cmpuint((guint)before.st_nlink, ==, 2);
	assert_qf(fx, "t", "SELECT closed_at IS NULL FROM series_grab");

	/* The confirmation: the client deletes; what was placed stays, and is
	 * another name of a file of the download. */
	g_assert_true(axis_import_delete_preview(fx->import, import_id, &preview, &error));
	g_assert_no_error(error);
	if (!preview->allowed)
		g_error("the partly imported pack's download may not be deleted: %s", preview->refusal);
	g_assert_cmpstr(preview->state, ==, "partial");
	g_assert_cmpint(preview->by, ==, AXIS_IMPORT_DELETE_BY_CLIENT);
	g_assert_cmpuint(preview->n_files, ==, 2);
	g_assert_cmpuint(preview->placed->len, ==, 1);
	assert_contains(g_ptr_array_index(preview->placed, 0), "S01E01 - Arrival");
	g_assert_cmpuint(preview->n_linked, ==, 1);
	g_assert_true(preview->has_grab);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);

	g_assert_true(axis_import_delete_download(fx->import, import_id, preview->digest, FALSE, "ada", &outcome, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_DELETE_DELETED);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove-data", "torrent_pair"), ==, 1);
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	/* The episode placed keeps its file (the same inode, one name now) and
	 * its link. */
	g_assert_cmpint(g_lstat(placed, &now), ==, 0);
	g_assert_cmpuint((guint64)now.st_ino, ==, (guint64)before.st_ino);
	g_assert_cmpuint((guint)now.st_nlink, ==, 1);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, arrival);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file");
	assert_ep(fx, series, 1, 1, AXIS_TV_UPGRADE_WANTED, NULL);
	/* The grab closed, the other episode wanted again, no search queued. */
	assert_qf(fx, "deleted/-", "SELECT close_reason || '/' || coalesce(removal, '-') FROM series_grab");
	assert_ep(fx, series, 1, 2, AXIS_TV_WANTED, NULL);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search'");
	assert_qf(fx, "dismissed/download_deleted", "SELECT state || '/' || reason FROM import WHERE id = %"
		G_GINT64_FORMAT, import_id);
	text = q(fx, "SELECT text FROM series_event WHERE kind = 'removal' AND by_user = 'ada'");
	assert_contains(text, "its download was deleted by ada from the import's page");
	assert_qf(fx, "0", "SELECT count(*) FROM series_blocklist");
}

/* Spec (import): a torrent whose files are moved (the default) is let go of
 * by its client, without its files, before the first of them is moved; a
 * file that cannot be placed stays in the torrent's folder, the import ends
 * partly imported, and a retry moves it once the client says again that it
 * does not have the torrent (nothing more is removed). */
static void
test_import_partial_torrent_moved(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *pair = NULL;
	g_autofree gchar *arrival_source = g_build_filename(fx->downloads, "Harbour.Lights.S01E01-E02.WEB-DL", ARRIVAL_FILE,
		NULL);
	g_autofree gchar *low_tide_source = g_build_filename(fx->downloads, "Harbour.Lights.S01E01-E02.WEB-DL",
		LOW_TIDE_FILE, NULL);
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 download;
	gint64 import_id;

	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", files);
	download = add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "tor_pair", pair);
	exec(fx, "UPDATE download SET protocol = 'torrent' WHERE id = %" G_GINT64_FORMAT, download);
	import_id = request_import(fx, download);
	hook_set(fx, "temp", "S01E02", AXIS_IMPORT_HOOK_FAIL, 0);
	assert_import(fx, import_id, "waiting/place_failed");
	/* Let go of first, without its files: removed, then asked again until the
	 * client said it no longer has it. */
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", "tor_pair"), ==, 2);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove-data", NULL), ==, 0);
	g_assert_false(axis_test_download_fake_has(fx->fake, "tor_pair"));
	assert_qf(fx, "done", "SELECT client_removal FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	/* S01E01 moved out of the download; S01E02 where it was. */
	g_assert_false(g_file_test(arrival_source, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(low_tide_source, G_FILE_TEST_IS_REGULAR));
	assert_import(fx, import_id, "waiting/place_failed");
	assert_import(fx, import_id, "partial/partly_imported");
	g_assert_true(g_file_test(low_tide_source, G_FILE_TEST_IS_REGULAR));
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");

	/* Retried: the client is asked again whether it has the torrent (it says
	 * it does not: nothing more is removed, and what was recorded stands), and
	 * the rest is moved. */
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "imported");
	g_clear_pointer(&placed, g_free);
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv|"
		"Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	g_assert_false(g_file_test(low_tide_source, G_FILE_TEST_EXISTS));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove-data", NULL), ==, 0);
	g_assert_false(axis_test_download_fake_has(fx->fake, "tor_pair"));
	assert_qf(fx, "done", "SELECT client_removal FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "move", "SELECT mode FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "moved|moved", "SELECT string_agg(source_state, '|' ORDER BY position) FROM import_file"
		" WHERE import_id = %" G_GINT64_FORMAT " AND role = 'episode'", import_id);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file");
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab");
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
}

/* A run that dies at each step, and the next: each file imported once. */
static void
test_import_crash(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *step;
		guint        nth;
	} crashes[] = {
		{ "decided", 1 }, { "folder", 1 }, { "temp", 1 }, { "copied", 1 }, { "published", 1 }, { "linked", 1 },
		/* The second file, the first done. */
		{ "temp", 2 }, { "published", 2 }, { "linked", 2 }, { "recorded", 1 }
	};
	static const gchar *const files[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(crashes); i++) {
		g_autofree gchar *release = g_strdup_printf("Harbour.Lights.S01E01-E02.WEB-DL.Run%u", i);
		g_autofree gchar *ref = g_strdup_printf("nzo_run%u", i);
		g_autofree gchar *message = NULL;
		g_autofree gchar *placed = NULL;
		gint64 import_id;

		write_download(fx, release, files);
		import_id = request_import(fx, add_download(fx, series, release, ref, pair));
		hook_set(fx, crashes[i].step, NULL, AXIS_IMPORT_HOOK_CRASH, crashes[i].nth);
		message = run_import_failing(fx, import_id);
		assert_contains(message, crashes[i].step);
		/* The next run carries on from what is on disk. */
		hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
		assert_import(fx, import_id, "imported");
		placed = videos_in(dir);
		g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv|"
			"Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
		g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
		/* Once: one file each, one link each, one event. */
		assert_qf(fx, "2", "SELECT count(*) FROM series_file");
		assert_qf(fx, "2", "SELECT count(*) FROM library_file WHERE root_id = %" G_GINT64_FORMAT " AND kind = 'video'"
			" AND state = 'present'", fx->root_id);
		assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, arrival);
		assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, low_tide);
		assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'imported' AND grab_id = (SELECT id FROM"
			" series_grab WHERE download_id = (SELECT download_id FROM import WHERE id = %" G_GINT64_FORMAT "))",
			import_id);
		assert_qf(fx, "imported", "SELECT state FROM download WHERE client_ref = '%s'", ref);
		/* For the next round: the library as it was. */
		{
			g_autofree gchar *series_dir = g_build_filename(fx->shows, SERIES_FOLDER, NULL);
			g_autofree gchar *a = g_build_filename(dir, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p]"
				"[EAC3 5.1][x264]-NTb.mkv", NULL);
			g_autofree gchar *b = g_build_filename(dir, "Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p]"
				"[EAC3 5.1][x264]-NTb.mkv", NULL);

			g_assert_cmpint(g_unlink(a), ==, 0);
			g_assert_cmpint(g_unlink(b), ==, 0);
			g_assert_cmpint(g_rmdir(dir), ==, 0);
			g_assert_cmpint(g_rmdir(series_dir), ==, 0);
			exec(fx, "DELETE FROM series_file");
			exec(fx, "DELETE FROM library_file WHERE root_id = %" G_GINT64_FORMAT, fx->root_id);
		}
	}
}

/* Second review, item 3: a series' import taken up again after its first
 * episode was moved, given its name and linked, its season's folder renamed
 * meanwhile (a person): the episode already in the library does not block the
 * import; the other is placed. */
static void
test_import_season_folder_renamed(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *renamed = g_strconcat(dir, " (renamed)", NULL);
	g_autofree gchar *pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	g_autofree gchar *message = NULL;
	g_autofree gchar *placed = NULL;
	gint64 import_id;

	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL.Renamed", files);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL.Renamed", "nzo_renamed",
		pair));
	/* Dies with the first episode moved and linked, the second not begun. */
	hook_set(fx, "temp", NULL, AXIS_IMPORT_HOOK_CRASH, 2);
	message = run_import_failing(fx, import_id);
	assert_contains(message, "temp");
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file");
	g_assert_cmpint(g_rename(dir, renamed), ==, 0);
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv");
	assert_qf(fx, "2", "SELECT count(*) FROM series_file");
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
}

/* ── Grab by force (add-force-grab-and-assign, F2) ──────────────── */

#define FORCED_ONE    "Lamp.Room.Part.Three.1080p.WEB-DL.x264-GRP"
#define FORCED_PACK   "Quay.Stories.Second.Year.1080p.WEB-DL.x264-GRP"
#define FORCED_BLIND  "Quay.Stories.Two.Parts.1080p.WEB-DL.x264-GRP"
#define BETTER_THIRD  "Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND"
#define BETTER_LOW    "Harbour.Lights.S01E02.1080p.BluRay.x264-DEMAND"

/* The grab of @download as a grab by force by root leaves it: by hand, bound,
 * for a whole season (@season, -1: for the episodes it claims). */
static void
forced_by_root(
	Fixture *fx,
	gint64   download,
	gint     season
){
	exec(fx, "UPDATE series_grab SET manual = true, set_aside = 'hand', bound = true, grabbed_by = 'root',"
		" forced = '[{\"k\": \"safety\", \"c\": \"no_match\", \"t\": \"It is not this series.\"}]'::jsonb,"
		" bound_season = nullif(%d, -1) WHERE download_id = %" G_GINT64_FORMAT, season, download);
}

/* "forced|root|t" for the present file of @episode ("" when it has none). */
static gchar *
hand_of(
	Fixture *fx,
	gint64   episode
){
	g_autofree gchar *found = q(fx, "SELECT string_agg(coalesce(sf.hand_how, '-') || '|' || coalesce(sf.hand_by, '-')"
		" || '|' || sf.kept::text, ',') FROM series_file sf JOIN series_file_episode x ON x.file_id = sf.file_id"
		" JOIN library_file lf ON lf.id = sf.file_id WHERE x.episode_id = %" G_GINT64_FORMAT " AND lf.state = 'present'",
		episode);

	return g_strdup(found != NULL ? found : "");
}

/*
 * add-force-grab-and-assign, F2: the import of a grab by force.  The import
 * delta's scenarios "One file for the episode named", "A forced pack whose
 * files say their episodes" and "A file that cannot be mapped"; and a file
 * kept by hand is not replaced without the tick for that very file, by a
 * grab by hand or by force.
 */
static void
test_forced_import(Fixture *fx, gconstpointer data)
{
	static const gchar *const one_file[] = { "lamp.room.part.three.mkv", NULL };
	static const gchar *const better_file[] = { BETTER_THIRD ".mkv", NULL };
	static const gchar *const pack_files[] = {
		"Quay.Stories.S07E01.1080p.WEB-DL.x264-GRP.mkv",
		"Quay.Stories.S07E02.1080p.WEB-DL.x264-GRP.mkv",
		"Quay.Stories.The.Long.One.1080p.WEB-DL.x264-GRP.mkv",
		NULL
	};
	static const gchar *const blind_files[] = {
		"Quay.Stories.First.Half.1080p.WEB-DL.x264-GRP.mkv",
		"Quay.Stories.Other.Half.1080p.WEB-DL.x264-GRP.mkv",
		NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ids = NULL;
	g_autofree gchar *hand = NULL;
	gint64 series = add_series(fx);
	gint64 third = episode_id(fx, series, 1, 3);
	gint64 download;
	gint64 import_id;

	/* Scenario: One file for the episode named.  The download's one video
	 * file is the episode the person named, whatever its name says; it is
	 * linked as forced by that person, and kept by hand. */
	ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", third);
	write_download(fx, FORCED_ONE, one_file);
	download = add_download(fx, series, FORCED_ONE, "nzo_forced_one", ids);
	forced_by_root(fx, download, -1);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "imported");
	hand = hand_of(fx, third);
	g_assert_cmpstr(hand, ==, "forced|root|true");
	assert_ep(fx, series, 1, 3, AXIS_TV_IN_LIBRARY, "Kept by hand by root: not upgraded by itself.");
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab WHERE download_id = %" G_GINT64_FORMAT, download);

	/* A file kept by hand is replaced only with the tick for that very file.
	 * A better release grabbed by hand without it: held. */
	write_download(fx, BETTER_THIRD, better_file);
	download = add_download(fx, series, BETTER_THIRD, "nzo_better_third", ids);
	exec(fx, "UPDATE series_grab SET manual = true, set_aside = 'hand', grabbed_by = 'root' WHERE download_id = %"
		G_GINT64_FORMAT, download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/kept_by_hand");
	/* The same by force, the file not ticked on its confirmation: held. */
	forced_by_root(fx, download, -1);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "blocked/not_upgrade");
	g_clear_pointer(&hand, g_free);
	hand = hand_of(fx, third);
	g_assert_cmpstr(hand, ==, "forced|root|true");
	assert_qf(fx, "", "SELECT coalesce(string_agg(sf.release_name, ','), '') FROM series_file sf"
		" JOIN series_file_episode x ON x.file_id = sf.file_id JOIN library_file lf ON lf.id = sf.file_id"
		" WHERE x.episode_id = %" G_GINT64_FORMAT " AND lf.state = 'present' AND sf.release_name LIKE '%%BluRay%%'",
		third);
	/* With its tick, at the quality the confirmation showed: replaced. */
	exec(fx, "UPDATE series_grab SET replaces_files = (SELECT jsonb_build_array(jsonb_build_object('f', sf.file_id,"
		" 'q', sf.quality, 'r', null)) FROM series_file sf JOIN series_file_episode x ON x.file_id = sf.file_id"
		" JOIN library_file lf ON lf.id = sf.file_id WHERE x.episode_id = %" G_GINT64_FORMAT " AND lf.state = 'present')"
		" WHERE download_id = %" G_GINT64_FORMAT, third, download);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "bluray_1080p", "SELECT sf.quality FROM series_file sf JOIN series_file_episode x ON x.file_id ="
		" sf.file_id JOIN library_file lf ON lf.id = sf.file_id WHERE x.episode_id = %" G_GINT64_FORMAT
		" AND lf.state = 'present'", third);

	/* Scenarios: A forced pack whose files say their episodes, and A file
	 * that cannot be mapped.  Bound to season 2: each file is placed by the
	 * episode number in its own name within season 2 (the series' name in it
	 * is not judged, nor the season it states); the file whose name gives no
	 * episode is left and listed, and nothing is guessed for it. */
	g_free(ids);
	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}",
		episode_id(fx, series, 2, 1), episode_id(fx, series, 2, 2), episode_id(fx, series, 2, 3),
		episode_id(fx, series, 2, 4));
	write_download(fx, FORCED_PACK, pack_files);
	download = add_download(fx, series, FORCED_PACK, "nzo_forced_pack", ids);
	forced_by_root(fx, download, 2);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "imported");
	g_clear_pointer(&hand, g_free);
	hand = hand_of(fx, episode_id(fx, series, 2, 1));
	g_assert_cmpstr(hand, ==, "forced|root|true");
	g_clear_pointer(&hand, g_free);
	hand = hand_of(fx, episode_id(fx, series, 2, 2));
	g_assert_cmpstr(hand, ==, "forced|root|true");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 2 AND e.number IN (3, 4)", series);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 2", series);
	assert_qf(fx, "1", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%The.Long.One%%' AND NOT accepted AND reasons::text LIKE '%%assign it by hand%%'", import_id);
	/* What it could place is in the library, so the grab is done with as any
	 * pack's is; the file left stays in the download, listed on the import,
	 * and the episodes that got none are free again. */
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab WHERE download_id = %" G_GINT64_FORMAT, download);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE open");

	/* No file can be placed on what the person named (two files, neither
	 * naming an episode, for two episodes): held with the reason "assign",
	 * the grab open, nothing guessed. */
	g_free(ids);
	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 1),
		episode_id(fx, series, 1, 2));
	write_download(fx, FORCED_BLIND, blind_files);
	download = add_download(fx, series, FORCED_BLIND, "nzo_forced_blind", ids);
	forced_by_root(fx, download, -1);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/assign");
	assert_qf(fx, "t", "SELECT closed_at IS NULL FROM series_grab WHERE download_id = %" G_GINT64_FORMAT, download);
	assert_qf(fx, "t", "SELECT reason_text LIKE '%%nothing was guessed%%' FROM import WHERE id = %" G_GINT64_FORMAT,
		import_id);
	assert_qf(fx, "2", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND reasons::text LIKE '%%assign it by hand%%'", import_id);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 1 AND e.number IN (1, 2)", series);
}

/*
 * One video file for two episodes picked one by one (the other file a sample,
 * or gone on a rerun): it is both only when its own name states them or the
 * person ticked that one file holds them; otherwise the import waits.
 */
static void
test_forced_one_file(Fixture *fx, gconstpointer data)
{
	static const gchar *const one_file[] = { "lamp.room.part.three.mkv", NULL };
	g_autofree gchar *ids = NULL;
	gint64 series = add_series(fx);
	gint64 third = episode_id(fx, series, 1, 3);
	gint64 fourth = episode_id(fx, series, 1, 4);
	gint64 download;
	gint64 import_id;

	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", third, fourth);
	write_download(fx, FORCED_ONE, one_file);
	download = add_download(fx, series, FORCED_ONE, "nzo_one_file", ids);
	forced_by_root(fx, download, -1);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/assign");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT, series);
	/* The person ticked that one file holds both. */
	exec(fx, "UPDATE series_grab SET forced = forced || '[{\"k\": \"choice\", \"c\": \"one_file\", \"t\": \"x\"}]'::jsonb"
		" WHERE download_id = %" G_GINT64_FORMAT, download);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, NULL));
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 1 AND e.number IN (3, 4)", series);
}

/*
 * Review item 7: a bound grab whose import waits for assigning keeps the
 * series busy (no numbering switch, no other grab), the download's clean-up
 * leaves the files it left, and dismissing the import closes the grab and
 * frees its episodes.
 */
static void
test_forced_assign_wait(Fixture *fx, gconstpointer data)
{
	static const gchar *const blind_files[] = {
		"Quay.Stories.First.Half.1080p.WEB-DL.x264-GRP.mkv",
		"Quay.Stories.Other.Half.1080p.WEB-DL.x264-GRP.mkv",
		NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ids = NULL;
	g_autofree gchar *first = NULL;
	AxisImportCleanupReport report;
	gint64 series = add_series(fx);
	gint64 download;
	gint64 import_id;

	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 1),
		episode_id(fx, series, 1, 2));
	write_download(fx, FORCED_BLIND, blind_files);
	download = add_download(fx, series, FORCED_BLIND, "nzo_wait", ids);
	forced_by_root(fx, download, -1);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/assign");
	/* The numbering stamp of any grab is on a bound one. */
	assert_qf(fx, "t", "SELECT source IS NOT NULL AND source = (SELECT episode_source FROM series WHERE id = %"
		G_GINT64_FORMAT ") FROM series_grab WHERE download_id = %" G_GINT64_FORMAT, series, download);
	/* The grab is open and the series is busy: the numbering is not switched. */
	assert_qf(fx, "t", "SELECT closed_at IS NULL FROM series_grab WHERE download_id = %" G_GINT64_FORMAT, download);
	/* (A numbering switch is refused for any open grab: test-tv-numbering.) */
	/* The clean-up leaves the files that were left. */
	first = g_build_filename(fx->downloads, FORCED_BLIND, blind_files[0], NULL);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_folder_removals(fx->import, import_id, &report, &error));
	g_assert_no_error(error);
	g_assert_true(g_file_test(first, G_FILE_TEST_EXISTS));
	/* Dismissed: the grab is closed and its episodes are free. */
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_DISMISS, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_qf(fx, "dismissed", "SELECT close_reason FROM series_grab WHERE download_id = %" G_GINT64_FORMAT, download);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE open");
	assert_import(fx, import_id, "dismissed/dismissed");
	g_assert_true(g_file_test(first, G_FILE_TEST_EXISTS));
}

#define MULTI_PACK "Quay.Stories.Complete.1080p.WEB-DL.x264-GRP"

static const gchar *const multi_pack_files[] = {
	"Quay.Stories.S01E01.1080p.WEB-DL.x264-GRP.mkv",
	"Quay.Stories.S01E02.1080p.WEB-DL.x264-GRP.mkv",
	"Quay.Stories.S01E03.1080p.WEB-DL.x264-GRP.mkv",
	"Quay.Stories.S01E04.1080p.WEB-DL.x264-GRP.mkv",
	"Quay.Stories.S01E05.1080p.WEB-DL.x264-GRP.mkv",
	"Quay.Stories.S02E01.1080p.WEB-DL.x264-GRP.mkv",
	"Quay.Stories.S02E02.1080p.WEB-DL.x264-GRP.mkv",
	NULL
};

/*
 * A multi-season pack forced for a whole season: a file that resolves to real
 * episodes of another season of the series is another season's, left and
 * listed; it is never re-read within the season bound, and the pack's own
 * files of the bound season are placed.
 */
static void
test_forced_multi_season(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ids = NULL;
	gint64 series = add_series(fx);
	gint64 download;
	gint64 import_id;

	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}",
		episode_id(fx, series, 2, 1), episode_id(fx, series, 2, 2), episode_id(fx, series, 2, 3),
		episode_id(fx, series, 2, 4));
	write_download(fx, MULTI_PACK, multi_pack_files);
	download = add_download(fx, series, MULTI_PACK, "nzo_multi_pack", ids);
	forced_by_root(fx, download, 2);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 1", series);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 2 AND e.number IN (1, 2)", series);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 2 AND e.number IN (3, 4)", series);
	assert_qf(fx, "5", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%S01E0%%' AND NOT accepted", import_id);
	/* The download's clean-up leaves the files that were left (item 7). */
	{
		g_autoptr(GError) error = NULL;
		g_autofree gchar *left = g_build_filename(fx->downloads, MULTI_PACK, multi_pack_files[0], NULL);
		AxisImportCleanupReport report;

		memset(&report, 0, sizeof(report));
		g_assert_true(axis_import_folder_removals(fx->import, import_id, &report, &error));
		g_assert_no_error(error);
		g_assert_true(g_file_test(left, G_FILE_TEST_EXISTS));
	}
}

/* Several seasons the series lacks (or none stated beside one): the re-reading
 * is decided once for the download, so none is re-read and all are listed. */
static void
test_forced_mixed_foreign(Fixture *fx, gconstpointer data)
{
	static const gchar *const two_foreign[] = {
		"Quay.Stories.S03E01.1080p.WEB-DL.x264-GRP.mkv", "Quay.Stories.S03E02.1080p.WEB-DL.x264-GRP.mkv",
		"Quay.Stories.S04E03.1080p.WEB-DL.x264-GRP.mkv", "Quay.Stories.S04E04.1080p.WEB-DL.x264-GRP.mkv", NULL
	};
	static const gchar *const with_zero[] = {
		"Quay.Stories.S05E01.1080p.WEB-DL.x264-GRP.mkv", "Quay.Stories.S03E02.1080p.WEB-DL.x264-GRP.mkv", NULL
	};
	static const gchar *const *const sets[] = { two_foreign, with_zero };
	gint64 series = add_series(fx);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(sets); i++) {
		g_autofree gchar *ids = NULL;
		g_autofree gchar *release = g_strdup_printf("Quay.Stories.Mixed.%u.1080p.WEB-DL.x264-GRP", i);
		g_autofree gchar *ref = g_strdup_printf("nzo_mixed%u", i);
		gint64 download;
		gint64 import_id;

		ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 1),
			episode_id(fx, series, 1, 2));
		write_download(fx, release, sets[i]);
		download = add_download(fx, series, release, ref, ids);
		forced_by_root(fx, download, 1);
		import_id = request_import(fx, download);
		assert_import(fx, import_id, "blocked/assign");
		assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
			" WHERE e.series_id = %" G_GINT64_FORMAT, series);
		exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");
	}
}

/* The same, the grab bound to single episodes of the season. */
static void
test_forced_multi_season_picks(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		"Quay.Stories.S01E03.1080p.WEB-DL.x264-GRP.mkv",
		"Quay.Stories.S01E04.1080p.WEB-DL.x264-GRP.mkv",
		"Quay.Stories.S02E01.1080p.WEB-DL.x264-GRP.mkv",
		NULL
	};
	g_autofree gchar *ids = NULL;
	gint64 series = add_series(fx);
	gint64 download;
	gint64 import_id;

	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 2, 3),
		episode_id(fx, series, 2, 4));
	write_download(fx, MULTI_PACK, files);
	download = add_download(fx, series, MULTI_PACK, "nzo_multi_picks", ids);
	forced_by_root(fx, download, -1);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/assign");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT, series);
}

/*
 * add-force-grab-and-assign, F2: an episode's file kept by hand.  The tv
 * delta's scenarios "Below the cutoff" (nothing is grabbed for it, alone or
 * under a pack, and no one click replaces it) and "Let go" (it is wanted for
 * an upgrade again); and a person's own grab replaces it only with the tick
 * that names it.
 */
static void
test_kept_by_hand(Fixture *fx, gconstpointer data)
{
	static const gchar *const first[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	static const Rel better[] = { { BETTER_LOW, 1500000000 }, { PACK_S01, 6000000000 } };
	static const Rel arrival_better[] = { { BETTER_ARRIVAL, 1500000000 } };
	g_autoptr(GError) error = NULL;
	g_autoptr(GArray) named = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autofree gchar *pair = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 arrival_file;
	gint64 low_tide_file;
	gint64 candidate;
	gint64 grab = 0;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireSearchReport report;
	AxisAcquireHandTicks ticks = { FALSE, FALSE, NULL, NULL };
	AxisAcquireHandGrabbed grabbed;

	fills_off(fx);
	/* Two WEB-DL files, below the profile's cutoff: an upgrade is wanted. */
	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", first);
	assert_import(fx, request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "nzo_first",
		pair)), "imported");
	assert_ep(fx, series, 1, 2, AXIS_TV_UPGRADE_WANTED, NULL);
	arrival_file = qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, arrival);
	low_tide_file = qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, low_tide);
	/* They came from a grab by force by root: kept by hand. */
	exec(fx, "UPDATE series_file SET hand_how = 'forced', hand_by = 'root', hand_at = now(), kept = true"
		" WHERE series_id = %" G_GINT64_FORMAT, series);

	/* Scenario: Below the cutoff.  Not wanted for an upgrade, and said. */
	assert_ep(fx, series, 1, 2, AXIS_TV_IN_LIBRARY, "Kept by hand by root: not upgraded by itself.");
	/* A search of it finds a better release and grabs nothing. */
	set_releases(fx, better, G_N_ELEMENTS(better));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, BETTER_LOW, "kept_by_hand");
	/* add-attention-notices, N2: a release only a person can grab is counted
	 * on its search, for the line "Needs attention" has about them. */
	assert_qf(fx, "t", "SELECT n_person_only >= 1 FROM series_search ORDER BY id DESC LIMIT 1");
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab WHERE closed_at IS NULL AND release_name = '" BETTER_LOW "'");
	/* A pack that would replace it is rejected with that reason. */
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, PACK_S01, "kept_by_hand");
	/* No one click replaces it either. */
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" BETTER_LOW "' ORDER BY id LIMIT 1");
	g_assert_false(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "kept by hand");
	g_clear_error(&error);
	g_assert_cmpuint(n_adds(fx), ==, 0);

	/* Scenario: Let go.  Wanted for an upgrade by the ordinary rules again,
	 * said in the history; the link still says how it was made. */
	g_assert_true(axis_tv_set_kept(fx->tv, series, low_tide_file, FALSE, "root", &error));
	g_assert_no_error(error);
	assert_ep(fx, series, 1, 2, AXIS_TV_UPGRADE_WANTED, NULL);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind ="
		" 'hand_link' AND by_user = 'root' AND text LIKE 'The file of S01E02 is no longer kept by hand%%'", series);
	assert_qf(fx, "forced|false", "SELECT hand_how || '|' || kept::text FROM series_file WHERE file_id = %" G_GINT64_FORMAT,
		low_tide_file);
	g_assert_false(axis_tv_set_kept(fx->tv, series, 999999999, TRUE, "root", &error));
	g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND);
	g_clear_error(&error);
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_ep(fx, series, 1, 2, AXIS_TV_DOWNLOADING, BETTER_LOW);

	/* A person's own grab from a manual search, of a better release for the
	 * episode whose file is still kept: only with the tick that names the
	 * file, which is recorded for it. */
	set_releases(fx, arrival_better, G_N_ELEMENTS(arrival_better));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, arrival, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" BETTER_ARRIVAL "' ORDER BY id DESC LIMIT 1");
	g_assert_false(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "kept by hand by root: tick the box that names it");
	g_clear_error(&error);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_NEEDS_TICK);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	g_array_append_val(named, arrival_file);
	ticks.replace = named;
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_SENT);
	{
		g_autofree gchar *expected = g_strdup_printf("%" G_GINT64_FORMAT, arrival_file);

		assert_qf(fx, expected, "SELECT replaces_files->0->>'f' FROM series_grab WHERE id = %" G_GINT64_FORMAT,
			grabbed.grab_id);
	}
}

/*
 * brought-over-not-kept.  Two files below a profile that upgrades.
 *  - Brought over (Better releases at "As each quality profile says"): not
 *    wanted for an upgrade, said with no person; a search of the episode,
 *    and a pack, are rejected for it; no one click replaces it; letting it go
 *    makes it wanted again.
 *  - Better releases at never: no episode with a file is wanted for an
 *    upgrade, whatever its profile says; a search of it and a pack holding
 *    it are rejected with the setting's reason, which only a person's grab
 *    passes; no one click replaces it; the import of a release Axis did not
 *    grab with the profile set aside does not replace it; an episode without
 *    a file is still searched for and grabbed; a person's Grab this one from
 *    a manual search is sent.
 */
static void
test_brought_and_never(Fixture *fx, gconstpointer data)
{
	static const gchar *const first[] = { ARRIVAL_FILE, LOW_TIDE_FILE, NULL };
	static const Rel better[] = { { BETTER_LOW, 1500000000 }, { PACK_S01, 6000000000 } };
	static const Rel arrival_better[] = { { BETTER_ARRIVAL, 1500000000 } };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *pair = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 low_tide_file;
	gint64 candidate;
	gint64 grab = 0;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireSearchReport report;
	AxisAcquireHandTicks ticks = { FALSE, FALSE, NULL, NULL };
	AxisAcquireHandGrabbed grabbed;

	fills_off(fx);
	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", first);
	assert_import(fx, request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "nzo_first",
		pair)), "imported");
	assert_ep(fx, series, 1, 2, AXIS_TV_UPGRADE_WANTED, NULL);
	low_tide_file = qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, low_tide);

	/* Brought over from Sonarr (as a run links it). */
	exec(fx, "UPDATE series_file SET hand_how = 'brought', hand_by = 'root', hand_at = now(), kept = true,"
		" kept_how = 'brought' WHERE series_id = %" G_GINT64_FORMAT, series);
	assert_ep(fx, series, 1, 2, AXIS_TV_IN_LIBRARY, "Brought over from Sonarr: not upgraded automatically.");
	set_releases(fx, better, G_N_ELEMENTS(better));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, BETTER_LOW, "kept_by_hand");
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, PACK_S01, "kept_by_hand");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" BETTER_LOW "' ORDER BY id LIMIT 1");
	g_assert_false(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "brought over from Sonarr and not upgraded automatically");
	g_clear_error(&error);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	/* Let go: not kept, and wanted for an upgrade by the ordinary rules. */
	exec(fx, "UPDATE series_file SET kept = false, kept_how = NULL WHERE series_id = %" G_GINT64_FORMAT, series);
	assert_ep(fx, series, 1, 2, AXIS_TV_UPGRADE_WANTED, NULL);

	/* Better releases at never: the same files, ordinary, below the cutoff
	 * of a profile that upgrades. */
	g_assert_true(axis_settings_set(fx->settings, "quality.upgrades", "never", &error));
	g_assert_no_error(error);
	assert_ep(fx, series, 1, 2, AXIS_TV_IN_LIBRARY, "In the library as");
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, BETTER_LOW, "upgrades_never");
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, PACK_S01, "upgrades_never");
	/* The scheduler: nothing due for an episode with a file (S01E01 and
	 * S01E02 are not among what it queues). */
	{
		AxisTvRules rules;
		g_autofree gchar *queued = NULL;

		axis_tv_get_rules(fx->tv, &rules);
		g_assert_true(rules.upgrades_never);
		schedule(fx);
		queued = queued_searches(fx, series);
		if (queued == NULL)
			queued = g_strdup("");
		{
			g_autofree gchar *one = g_strdup_printf("episode:%" G_GINT64_FORMAT, arrival);
			g_autofree gchar *two = g_strdup_printf("episode:%" G_GINT64_FORMAT, low_tide);

			g_assert_null(strstr(queued, one));
			g_assert_null(strstr(queued, two));
		}
	}
	/* No one click. */
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" BETTER_LOW "' ORDER BY id DESC LIMIT 1");
	g_assert_false(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "Axis never replaces a file it has with another release (Settings, Better "
		"releases)");
	g_clear_error(&error);
	g_assert_cmpuint(n_adds(fx), ==, 0);

	/* A person's own grab from a manual search is sent: it replaces a file
	 * that is not kept with no tick, the confirmation naming it. */
	set_releases(fx, arrival_better, G_N_ELEMENTS(arrival_better));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, arrival, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	assert_reason(fx, BETTER_ARRIVAL, "upgrades_never");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" BETTER_ARRIVAL "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_SENT);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_qf(fx, "hand", "SELECT set_aside FROM series_grab WHERE id = %" G_GINT64_FORMAT, grabbed.grab_id);
	(void)low_tide_file;
}

/* ── Assign by hand (add-force-grab-and-assign, slice B) ────────── */

#define ASSIGN_PACK   "Harbour.Evenings.Four.Parts.1080p.WEB-DL.x264-GRP"
#define ASSIGN_HAND   "Harbour.Nights.One.Part.1080p.WEB-DL.x264-GRP"
#define ASSIGN_OLD    "Harbour.Mornings.One.Part.1080p.WEB-DL.x264-GRP"

/* The file of @import_id whose path has @part is said to hold @said. */
static void
ask_file(
	Fixture             *fx,
	AxisImportAssignAsk *ask,
	gint64               import_id,
	const gchar         *part,
	const gchar         *said
){
	gint position = (gint)qi(fx, "SELECT position FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%%s%%'", import_id, part);

	g_array_append_val(ask->positions, position);
	g_ptr_array_add(ask->said, g_strdup(said));
}

/* The review of @ask, then its apply by root with the review's digest (with
 * @tick, every tick the review asks for is given first): whether it was
 * applied; *@changed and *@out as axis_import_assign() gives them. */
static gboolean
assign_as_reviewed(
	Fixture               *fx,
	gint64                 import_id,
	AxisImportAssignAsk   *ask,
	gboolean               tick,
	gboolean              *changed,
	AxisImportAssignment **out
){
	g_autoptr(AxisImportAssignment) review = NULL;
	g_autoptr(GError) error = NULL;
	gboolean applied = FALSE;
	gboolean stale = FALSE;
	guint i;
	guint k;

	g_assert_true(axis_import_assign_preview(fx->import, import_id, ask, &review, &error));
	g_assert_no_error(error);
	for (i = 0; tick && i < review->files->len; i++) {
		const AxisImportAssignFile *file = g_ptr_array_index(review->files, i);

		if (file->chosen && file->runtime_off)
			g_array_append_val(ask->runtime_ok, file->position);
		for (k = 0; file->chosen && k < file->replaces->len; k++) {
			const AxisImportAssignReplace *r = g_ptr_array_index(file->replaces, k);

			g_array_append_val(ask->replace, r->file_id);
		}
	}
	g_assert_true(axis_import_assign(fx->import, import_id, ask, review->digest != NULL ? review->digest : "none",
		"root", &applied, &stale, out, &error));
	g_assert_no_error(error);
	if (changed != NULL)
		*changed = stale;
	return applied;
}

/* The present files of @episode, each as its inode and the import that
 * linked it ("inode:import"), joined by ",". */
static gchar *
release_files_of(
	Fixture *fx,
	gint64   episode
){
	g_autofree gchar *found = q(fx, "SELECT string_agg(lf.inode::text || ':' || coalesce(sf.import_id::text, '-'), ','"
		" ORDER BY lf.id) FROM series_file sf"
		" JOIN series_file_episode x ON x.file_id = sf.file_id JOIN library_file lf ON lf.id = sf.file_id"
		" WHERE x.episode_id = %" G_GINT64_FORMAT " AND lf.state = 'present'", episode);

	return g_strdup(found != NULL ? found : "");
}

/*
 * add-force-grab-and-assign, slice B: the files of a series' download
 * assigned by hand.  The import delta's scenarios "A pack none of whose
 * files matched", "A grab let go as not imported", "Grabbed under another
 * numbering", "It would replace a file", "Not a video" and "Out of date";
 * and a file that was not ticked is not replaced even when the import is
 * told to import anyway, and an episode another grab claims is refused.
 */
static void
test_assign_import(Fixture *fx, gconstpointer data)
{
	static const gchar *const pack_files[] = {
		"evening.part.one.mkv",
		"evening.part.two.mkv",
		"evening.part.three.mkv",
		"evening.part.four.mkv",
		"evening.parts.rar",
		NULL
	};
	static const gchar *const hand_files[] = { "night.the.only.part.mkv", NULL };
	static const gchar *const old_files[] = { "morning.the.only.part.mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisImportAssignAsk) ask = NULL;
	g_autoptr(AxisImportAssignment) out = NULL;
	g_autofree gchar *ids = NULL;
	g_autofree gchar *hand = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 series = add_series(fx);
	gint64 first = episode_id(fx, series, 1, 1);
	gint64 second = episode_id(fx, series, 1, 2);
	gint64 third = episode_id(fx, series, 1, 3);
	gint64 download;
	gint64 other;
	gint64 import_id;
	gboolean changed = FALSE;

	/* Scenario: A pack none of whose files matched.  No name gives an
	 * episode of the series: the import is blocked, nothing is guessed. */
	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", first, second);
	write_download(fx, ASSIGN_PACK, pack_files);
	download = add_download(fx, series, ASSIGN_PACK, "nzo_assign_pack", ids);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/nothing_wanted");

	/* Scenario: Not a video.  A post that assigns the archive is refused. */
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "evening.parts.rar", "S01E01");
	g_assert_false(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	g_assert_nonnull(out->refused);
	g_assert_nonnull(strstr(out->refused, "not a video file"));
	assert_qf(fx, "0", "SELECT count(*) FROM import_assignment");
	g_clear_pointer(&ask, axis_import_assign_ask_free);
	g_clear_pointer(&out, axis_import_assignment_free);

	/* Two files cannot be given the same episode, and an episode the series
	 * does not have is not one. */
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "part.one", "S01E01");
	ask_file(fx, ask, import_id, "part.two", "S01E01");
	ask_file(fx, ask, import_id, "part.three", "S09E77");
	g_assert_false(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	g_assert_false(out->ready);
	assert_qf(fx, "0", "SELECT count(*) FROM import_assignment");
	g_clear_pointer(&ask, axis_import_assign_ask_free);
	g_clear_pointer(&out, axis_import_assignment_free);

	/* Scenario: Out of date.  The review is shown, then the import changes
	 * (here: it is no longer the same files' review, as the digest is of
	 * another assignment): nothing is applied. */
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "part.one", "S01E01");
	{
		g_autoptr(AxisImportAssignment) review = NULL;
		g_autoptr(AxisImportAssignment) now = NULL;
		gboolean applied = TRUE;

		g_assert_true(axis_import_assign_preview(fx->import, import_id, ask, &review, &error));
		g_assert_no_error(error);
		g_assert_true(review->ready);
		ask_file(fx, ask, import_id, "part.two", "S01E02");
		g_assert_true(axis_import_assign(fx->import, import_id, ask, review->digest, "root", &applied, &changed, &now,
			&error));
		g_assert_no_error(error);
		g_assert_false(applied);
		g_assert_true(changed);
	}
	assert_qf(fx, "0", "SELECT count(*) FROM import_assignment");
	assert_qf(fx, "blocked", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_clear_pointer(&ask, axis_import_assign_ask_free);

	/* Two of the four are assigned and applied: those two are imported as
	 * S01E01 and S01E02, by that person and kept by hand; the other two are
	 * left in the download, saying so; the import ends imported. */
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "part.one", "S01E01");
	ask_file(fx, ask, import_id, "part.two", "s01e02");
	g_assert_true(assign_as_reviewed(fx, import_id, ask, FALSE, &changed, &out));
	assert_qf(fx, "waiting", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "assign_files/root", "SELECT action || '/' || by_user FROM import_action WHERE import_id = %"
		G_GINT64_FORMAT " ORDER BY id DESC LIMIT 1", import_id);
	assert_import(fx, import_id, "imported");
	hand = hand_of(fx, first);
	g_assert_cmpstr(hand, ==, "assigned|root|true");
	g_clear_pointer(&hand, g_free);
	hand = hand_of(fx, second);
	g_assert_cmpstr(hand, ==, "assigned|root|true");
	assert_qf(fx, "2", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND kind = 'video'"
		" AND NOT accepted AND reasons::text LIKE '%%Left alone when the files were assigned by hand%%'", import_id);
	assert_qf(fx, "2", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND library_file_id IS NOT NULL", import_id);
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab WHERE download_id = %" G_GINT64_FORMAT, download);
	/* The files left alone are still in the download, and the download is
	 * left with its client: nothing of it is deleted. */
	{
		g_autofree gchar *left = g_build_filename(fx->downloads, ASSIGN_PACK, "evening.part.three.mkv", NULL);
		g_autofree gchar *taken = g_build_filename(fx->downloads, ASSIGN_PACK, "evening.part.four.mkv", NULL);

		g_assert_true(g_file_test(left, G_FILE_TEST_EXISTS));
		g_assert_true(g_file_test(taken, G_FILE_TEST_EXISTS));
	}
	assert_qf(fx, "kept/", "SELECT coalesce(client_removal, '') || '/' || coalesce(folder_removal, '') FROM import"
		" WHERE id = %" G_GINT64_FORMAT, import_id);
	g_clear_pointer(&ask, axis_import_assign_ask_free);
	g_clear_pointer(&out, axis_import_assignment_free);

	/* Scenario: A grab let go as not imported.  A grab by hand whose import
	 * could take no file is closed; a file of that import assigned to an
	 * episode is imported for it. */
	g_free(ids);
	ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", third);
	write_download(fx, ASSIGN_HAND, hand_files);
	download = add_download(fx, series, ASSIGN_HAND, "nzo_assign_hand", ids);
	exec(fx, "UPDATE series_grab SET manual = true, set_aside = 'hand', grabbed_by = 'root' WHERE download_id = %"
		G_GINT64_FORMAT, download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "not_imported", "SELECT close_reason FROM series_grab WHERE download_id = %" G_GINT64_FORMAT,
		download);
	/* An episode another grab holds is that grab's. */
	other = qi(fx, "INSERT INTO series_grab (series_id, release_name, protocol, name_key, sent_at, scope, episode_id)"
		" VALUES (%" G_GINT64_FORMAT ", 'Harbour.Lights.S01E03.720p.WEB-DL.x264-OTHER', 'usenet', 'other:third', now(),"
		" 'episode', %" G_GINT64_FORMAT ") RETURNING id", series, third);
	exec(fx, "INSERT INTO series_grab_episode (grab_id, episode_id) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")",
		other, third);
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "night.the.only.part", "S01E03");
	g_assert_false(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	g_assert_nonnull(out->refused);
	g_assert_nonnull(strstr(out->refused, "another grab"));
	assert_qf(fx, "0", "SELECT count(*) FROM import_assignment WHERE import_id = %" G_GINT64_FORMAT, import_id);
	g_clear_pointer(&ask, axis_import_assign_ask_free);
	g_clear_pointer(&out, axis_import_assignment_free);
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE id = %" G_GINT64_FORMAT, other);
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "night.the.only.part", "S01E03");
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	assert_import(fx, import_id, "imported");
	g_clear_pointer(&hand, g_free);
	hand = hand_of(fx, third);
	g_assert_cmpstr(hand, ==, "assigned|root|true");
	g_clear_pointer(&ask, axis_import_assign_ask_free);
	g_clear_pointer(&out, axis_import_assignment_free);

	/* Scenarios: Grabbed under another numbering, and It would replace a
	 * file.  A download grabbed while the series followed another numbering
	 * is held; assigned to S01E03 (which has a file now) without the tick,
	 * nothing is applied and the review says which tick is missing. */
	write_download(fx, ASSIGN_OLD, old_files);
	download = add_download(fx, series, ASSIGN_OLD, "nzo_assign_old", ids);
	exec(fx, "UPDATE series_grab SET source = CASE WHEN source = 'tvdb' THEN 'tmdb' ELSE 'tvdb' END"
		" WHERE download_id = %" G_GINT64_FORMAT, download);
	import_id = request_import(fx, download);
	assert_import(fx, import_id, "blocked/no_title");
	assert_qf(fx, "t", "SELECT reason_text LIKE '%%Assign by hand%%' FROM import WHERE id = %" G_GINT64_FORMAT,
		import_id);
	before = release_files_of(fx, third);
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "morning.the.only.part", "S01E03");
	g_assert_false(assign_as_reviewed(fx, import_id, ask, FALSE, &changed, &out));
	g_assert_false(changed);
	g_assert_nonnull(out->missing);
	g_assert_nonnull(strstr(out->missing, "Tick replacing"));
	assert_qf(fx, "0", "SELECT count(*) FROM import_assignment WHERE import_id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "blocked", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_clear_pointer(&out, axis_import_assignment_free);

	/* An assignment recorded without the tick (as none can be through the
	 * review) does not replace the file either: the import is blocked, and
	 * "import anyway" does not override it. */
	exec(fx, "INSERT INTO import_assignment (import_id, position, path, episode_ids, by_user) SELECT %" G_GINT64_FORMAT
		", position, path, '{%" G_GINT64_FORMAT "}', 'root' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND kind = 'video'", import_id, third, import_id);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "blocked/assign");
	g_assert_false(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_ANYWAY, -1, 0, "root", NULL, &error));
	g_assert_error(error, AXIS_IMPORT_ERROR, AXIS_IMPORT_ERROR_REFUSED);
	g_clear_error(&error);
	after = release_files_of(fx, third);
	g_assert_cmpstr(after, ==, before);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);

	/* With its tick: imported as S01E03 in the numbering the series follows
	 * now, the old file retired to the recycle folder, not deleted. */
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	assert_import(fx, import_id, "imported");
	g_clear_pointer(&after, g_free);
	after = release_files_of(fx, third);
	g_assert_cmpstr(after, !=, before);
	g_assert_null(strchr(after, ','));
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT " AND state = 'kept'",
		import_id);
	g_clear_pointer(&hand, g_free);
	hand = hand_of(fx, third);
	g_assert_cmpstr(hand, ==, "assigned|root|true");
	assert_qf(fx, "t", "SELECT sf.read_source = s.episode_source FROM series_file sf JOIN series s ON s.id = sf.series_id"
		" JOIN series_file_episode x ON x.file_id = sf.file_id JOIN library_file lf ON lf.id = sf.file_id"
		" WHERE x.episode_id = %" G_GINT64_FORMAT " AND lf.state = 'present'", third);
}

static gboolean
episode_has_file(
	Fixture *fx,
	gint64   episode
){
	g_autofree gchar *files = release_files_of(fx, episode);

	return files[0] != '\0';
}

/* An import of two files (S01E01 and S01E02 by name) that ends partly imported:
 * the second file's copy fails.  The first is placed; a third file ("part
 * three") matches nothing.  With @have_third, S01E03 has a file first. */
static gint64
partial_pair_import(
	Fixture  *fx,
	gint64    series,
	gboolean  have_third
){
	static const gchar *const have[] = { "Harbour.Lights.S01E03.1080p.WEB-DL.DDP5.1.H.264-NTb.mkv", NULL };
	static const gchar *const files[] = { ARRIVAL_FILE, LOW_TIDE_FILE, "evening.part.three.mkv", NULL };
	g_autofree gchar *ids = NULL;
	g_autofree gchar *st = NULL;
	gint64 download;
	gint64 import_id;
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);

	if (have_third) {
		ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", e3);
		write_download(fx, "Harbour.Lights.S01E03.WEB-DL", have);
		download = add_download(fx, series, "Harbour.Lights.S01E03.WEB-DL", "nzo_have3", ids);
		assert_import(fx, request_import(fx, download), "imported");
		g_clear_pointer(&ids, g_free);
	}
	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e1, e2);
	write_download(fx, "Harbour.Lights.S01E01-E02.WEB-DL", files);
	download = add_download(fx, series, "Harbour.Lights.S01E01-E02.WEB-DL", "nzo_pair", ids);
	import_id = request_import(fx, download);
	hook_set(fx, "temp", "S01E02", AXIS_IMPORT_HOOK_FAIL, 0);
	st = run_import(fx, import_id);
	g_free(st);
	st = run_import(fx, import_id);
	g_free(st);
	st = run_import(fx, import_id);
	g_assert_cmpstr(st, ==, "partial/partly_imported");
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	return import_id;
}

/* A file an assigned import placed, then the import assigned again: the
 * episode that has a file of its own and was not part of the assignment keeps
 * it, and the placed file's row stays. */
static void
test_assign_again_keeps_placed(Fixture *fx, gconstpointer data)
{
	static const gchar *const have[] = { LOW_TIDE_FILE, NULL };
	static const gchar *const pack[] = { "Harbour.Lights.S01E02.1080p.WEB-DL.x264-GRP.mkv", "evening.part.four.mkv", NULL };
	g_autoptr(AxisImportAssignAsk) ask = NULL;
	g_autoptr(AxisImportAssignment) out = NULL;
	g_autofree gchar *ids = NULL;
	g_autofree gchar *st = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 series = add_series(fx);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 download;
	gint64 import_id;
	gboolean changed = FALSE;

	ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", e2);
	write_download(fx, "Harbour.Lights.S01E02.WEB-DL", have);
	download = add_download(fx, series, "Harbour.Lights.S01E02.WEB-DL", "nzo_have", ids);
	assert_import(fx, request_import(fx, download), "imported");
	before = release_files_of(fx, e2);
	g_assert_cmpstr(before, !=, "");

	/* A pack held under another numbering claims E02 to E04. */
	g_free(ids);
	ids = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e2, e3, e4);
	write_download(fx, "Harbour.Evenings.Pack.1080p.WEB-DL.x264-GRP", pack);
	download = add_download(fx, series, "Harbour.Evenings.Pack.1080p.WEB-DL.x264-GRP", "nzo_k1", ids);
	exec(fx, "UPDATE series_grab SET source = CASE WHEN source = 'tvdb' THEN 'tmdb' ELSE 'tvdb' END"
		" WHERE download_id = %" G_GINT64_FORMAT, download);
	import_id = request_import(fx, download);
	st = run_import(fx, import_id);

	/* The file named S01E02 is S01E03, the other S01E04; the other's copy fails. */
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "S01E02", "S01E03");
	ask_file(fx, ask, import_id, "part.four", "S01E04");
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	hook_set(fx, "temp", "part.four", AXIS_IMPORT_HOOK_FAIL, 0);
	g_free(st);
	st = run_import(fx, import_id);
	g_free(st);
	st = run_import(fx, import_id);
	g_free(st);
	st = run_import(fx, import_id);
	g_assert_cmpstr(st, ==, "partial/partly_imported");
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	g_clear_pointer(&ask, axis_import_assign_ask_free);
	g_clear_pointer(&out, axis_import_assignment_free);

	/* Assigned again: only the file still to place is chosen. */
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "part.four", "S01E04");
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	/* The placed file's row stands. */
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_assignment WHERE import_id = %" G_GINT64_FORMAT, import_id), ==, 2);
	g_free(st);
	st = run_import(fx, import_id);
	g_assert_cmpstr(st, ==, "imported");
	after = release_files_of(fx, e2);
	g_assert_cmpstr(after, ==, before);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id), ==, 0);
	g_assert_true(episode_has_file(fx, e3));
	g_assert_true(episode_has_file(fx, e4));
}

/* An import partly imported, then assigned: a file it did not say is left
 * alone, not imported by its name. */
static void
test_assign_left_alone_not_imported(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportAssignAsk) ask = NULL;
	g_autoptr(AxisImportAssignment) out = NULL;
	g_autofree gchar *st = NULL;
	gint64 series = add_series(fx);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 import_id = partial_pair_import(fx, series, FALSE);
	gboolean changed = FALSE;

	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "part.three", "S01E03");	/* S01E02's file is left alone */
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	st = run_import(fx, import_id);
	g_assert_cmpstr(st, ==, "imported");
	g_assert_false(episode_has_file(fx, e2));
	g_assert_true(episode_has_file(fx, e3));
}

/* A tick holds for the file it was given for: the ticked file changed, so it
 * is not replaced, and the import blocks asking for the tick again. */
static void
test_assign_tick_stale_blocks(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportAssignAsk) ask = NULL;
	g_autoptr(AxisImportAssignment) out = NULL;
	g_autofree gchar *st = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 import_id = partial_pair_import(fx, series, TRUE);
	gboolean changed = FALSE;

	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "S01E02", "S01E03");	/* onto E03, which has a file */
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	g_assert_cmpint(qi(fx, "SELECT cardinality(replaces) FROM import_assignment WHERE import_id = %" G_GINT64_FORMAT
		" AND episode_ids = ARRAY[%" G_GINT64_FORMAT "]::bigint[]", import_id, e3), ==, 1);
	/* The ticked file changes before the run. */
	exec(fx, "UPDATE series_file SET quality = 'webdl_720p' WHERE file_id IN (SELECT file_id FROM series_file_episode"
		" WHERE episode_id = %" G_GINT64_FORMAT ")", e3);
	before = release_files_of(fx, e3);
	st = run_import(fx, import_id);
	after = release_files_of(fx, e3);
	g_assert_cmpstr(after, ==, before);
	/* Blocked, asking for the files to be assigned again (and ticked again). */
	g_assert_cmpstr(st, ==, "blocked/assign");
}

/* A file published and not yet linked counts as placed: assigning again keeps
 * its row. */
static void
test_assign_again_keeps_published(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportAssignAsk) ask = NULL;
	g_autoptr(AxisImportAssignment) out = NULL;
	gint64 series = add_series(fx);
	gint64 import_id = partial_pair_import(fx, series, FALSE);
	gboolean changed = FALSE;

	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "S01E02", "S01E02");
	ask_file(fx, ask, import_id, "part.three", "S01E03");
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	g_clear_pointer(&ask, axis_import_assign_ask_free);
	g_clear_pointer(&out, axis_import_assignment_free);
	exec(fx, "UPDATE import_file SET step = 'published', library_file_id = NULL WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%S01E02%%'", import_id);
	/* The import stopped there, partly imported. */
	exec(fx, "UPDATE import SET state = 'partial', reason = 'partly_imported', finished_at = now() WHERE id = %" G_GINT64_FORMAT, import_id);
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "part.three", "S01E03");
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_assignment WHERE import_id = %" G_GINT64_FORMAT, import_id), ==, 2);
}

/* An override given earlier does not cover a file assigned by hand. */
static void
test_assign_clears_overrides(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportAssignAsk) ask = NULL;
	g_autoptr(AxisImportAssignment) out = NULL;
	gint64 series = add_series(fx);
	gint64 import_id = partial_pair_import(fx, series, FALSE);
	gboolean changed = FALSE;

	exec(fx, "UPDATE import SET override_codes = '{not_upgrade,runtime}' WHERE id = %" G_GINT64_FORMAT, import_id);
	ask = axis_import_assign_ask_new();
	ask_file(fx, ask, import_id, "part.three", "S01E03");
	g_assert_true(assign_as_reviewed(fx, import_id, ask, TRUE, &changed, &out));
	g_assert_cmpint(qi(fx, "SELECT cardinality(override_codes) FROM import WHERE id = %" G_GINT64_FORMAT, import_id), ==, 0);
}

/* ── Duplicates (add-force-grab-and-assign, slice D) ────────────── */

/* A video file in season 1's folder, found by a scan and linked to
 * @episodes ("{12,13}"); its library file id. */
static gint64
linked_file(
	Fixture     *fx,
	gint64       series,
	const gchar *name,
	gsize        size,
	guint        seed,
	const gchar *quality,
	const gchar *episodes
){
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	gint64 id;

	write_media(path, EPISODE_LINE, size, seed);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	id = qi(fx, "SELECT id FROM library_file WHERE rel_path LIKE '%%/%s'", name);
	g_assert_cmpint(id, >, 0);
	exec(fx, "INSERT INTO series_file (file_id, series_id, quality, release_name) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", '%s', '%s')", id, series, quality, name);
	exec(fx, "INSERT INTO series_file_episode (file_id, episode_id) SELECT %" G_GINT64_FORMAT ", unnest('%s'::bigint[])",
		id, episodes);
	/* Analysed as it is, 45 minutes: without that the page recommends
	 * nothing, and the file may not be the one an episode is left with. */
	exec(fx, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, container, duration_ms, resolution_class) SELECT f.id, 'ok', 1, f.size, f.mtime_sec,"
		" f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 'matroska', 45 * 60000, '1080p' FROM library_file f"
		" WHERE f.id = %" G_GINT64_FORMAT " ON CONFLICT (file_id) DO NOTHING", id);
	return id;
}

/* ── Upgrades over files brought over (import-from-arr, slice S2) ─ */

/* The link of @file as bringing a series over from Sonarr makes it (no
 * import, no identity, the mark "brought", read under the series' numbering)
 * and as it is once a person let it go with "Let Axis upgrade these files":
 * not kept.  (Bringing over records it kept, as decided on
 * 2026-11-21: tests/test-web-sonarr-run.c, run/kept.) */
static void
mark_brought(
	Fixture *fx,
	gint64   file
){
	exec(fx, "UPDATE series_file sf SET hand_how = 'brought', hand_by = 'root', hand_at = now(), kept = false,"
		" read_source = (SELECT s.episode_source FROM series s WHERE s.id = sf.series_id) WHERE sf.file_id = %"
		G_GINT64_FORMAT, file);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT " AND hand_how = 'brought'"
		" AND import_id IS NULL AND identity_id IS NULL AND NOT kept", file);
}

#define SONARR_E01 "Harbour Lights - S01E01 - Arrival WEBDL-1080p.mkv"
#define SONARR_E02 "Harbour Lights - S01E02 - Low Tide WEBDL-1080p.mkv"
#define SONARR_E03 "Harbour Lights - S01E03-E04 - High Water WEBDL-1080p.mkv"

/*
 * What an upgrade does with an episode file brought over from Sonarr, named
 * as Sonarr named it, once a person let it go: it is judged for upgrades as
 * any file, and the better release replaces it through the ordinary retirement:
 * the very file goes to the recycle folder of its disk, nothing is deleted
 * outright, the episode is never left with two copies, and the other brought
 * files are not touched.
 */
static void
test_upgrade_of_brought(Fixture *fx, gconstpointer data)
{
	static const gchar *const better[] = { "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND.mkv", NULL };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *old_path = g_build_filename(dir, SONARR_E01, NULL);
	g_autofree gchar *other_path = g_build_filename(dir, SONARR_E02, NULL);
	g_autofree gchar *recycled = g_build_filename(fx->disk, ".axis-recycle", "series", SERIES_FOLDER, "Season 01",
		SONARR_E01, NULL);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	GStatBuf old_st;
	GStatBuf now_st;
	gint64 old_file;
	gint64 other_file;
	gint64 import_id;

	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", arrival);
	two = g_strdup_printf("{%" G_GINT64_FORMAT "}", low_tide);
	old_file = linked_file(fx, series, SONARR_E01, 64 * 1024, 3, "webdl_1080p", one);
	other_file = linked_file(fx, series, SONARR_E02, 64 * 1024, 4, "webdl_1080p", two);
	mark_brought(fx, old_file);
	mark_brought(fx, other_file);
	g_assert_cmpint(g_lstat(old_path, &old_st), ==, 0);
	/* Not kept: wanted for an upgrade by the ordinary rules. */
	assert_ep(fx, series, 1, 1, AXIS_TV_UPGRADE_WANTED, NULL);

	write_download(fx, "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND", better);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND",
		"nzo_over_brought", one));
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "t", "SELECT upgrade FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	/* The new file under Axis's name beside Sonarr's other file; Sonarr's
	 * file of the episode is not there any more, and not a second copy. */
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		SONARR_E02);
	g_assert_false(g_file_test(old_path, G_FILE_TEST_EXISTS));
	/* Retired, the same file, to the recycle folder: not deleted. */
	g_assert_cmpint(g_lstat(recycled, &now_st), ==, 0);
	g_assert_cmpuint((guint64)now_st.st_ino, ==, (guint64)old_st.st_ino);
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT " AND state = 'kept'",
		import_id);
	/* One file on the episode: the import's, with no mark of bringing over. */
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode sfe JOIN series_file sf ON sf.file_id = sfe.file_id"
		" JOIN library_file lf ON lf.id = sf.file_id WHERE sfe.episode_id = %" G_GINT64_FORMAT " AND lf.state = 'present'"
		" AND sf.import_id IS NOT NULL AND sf.hand_how IS NULL AND NOT sf.kept AND sf.quality = 'bluray_1080p'", arrival);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode sfe JOIN library_file lf ON lf.id = sfe.file_id"
		" WHERE sfe.file_id = %" G_GINT64_FORMAT " AND lf.state = 'present'", old_file);
	assert_ep(fx, series, 1, 1, AXIS_TV_IN_LIBRARY, NULL);
	/* The other brought file: where it was, linked as it was. */
	g_assert_true(g_file_test(other_path, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "brought", "SELECT sf.hand_how FROM series_file sf JOIN series_file_episode sfe ON sfe.file_id ="
		" sf.file_id WHERE sfe.episode_id = %" G_GINT64_FORMAT, low_tide);
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
}

/* A season pack over several brought files, one of them a double episode:
 * each is retired to the recycle folder as its episodes get their new files,
 * none is deleted outright, and no episode is left with two. */
static void
test_pack_over_brought(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-DEMAND.mkv",
		"Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-DEMAND.mkv", NULL
	};
	static const gchar *const olds[] = { SONARR_E01, SONARR_E02, SONARR_E03 };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *all = NULL;
	gint64 series = add_series(fx);
	guint64 inodes[G_N_ELEMENTS(olds)];
	gint64 import_id;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(olds); i++) {
		g_autofree gchar *path = g_build_filename(dir, olds[i], NULL);
		g_autofree gchar *on = i < 2 ? g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, (gint)i + 1)) :
			g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 3),
				episode_id(fx, series, 1, 4));
		GStatBuf st;

		mark_brought(fx, linked_file(fx, series, olds[i], 64 * 1024, 10 + i, "webdl_1080p", on));
		g_assert_cmpint(g_lstat(path, &st), ==, 0);
		inodes[i] = (guint64)st.st_ino;
	}
	all = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}",
		episode_id(fx, series, 1, 1), episode_id(fx, series, 1, 2), episode_id(fx, series, 1, 3),
		episode_id(fx, series, 1, 4));
	write_download(fx, "Harbour.Lights.S01.1080p.BluRay.x264-DEMAND", files);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01.1080p.BluRay.x264-DEMAND",
		"nzo_pack_over_brought", all));
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "t", "SELECT upgrade FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	/* The season's folder holds the four new files and none of Sonarr's. */
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E02 - Low Tide [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E03 - High Water (1) [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E04 - High Water (2) [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv");
	/* Each of Sonarr's three is in the recycle folder, the very file. */
	for (i = 0; i < G_N_ELEMENTS(olds); i++) {
		g_autofree gchar *recycled = g_build_filename(fx->disk, ".axis-recycle", "series", SERIES_FOLDER, "Season 01",
			olds[i], NULL);
		GStatBuf st;

		g_assert_cmpint(g_lstat(recycled, &st), ==, 0);
		g_assert_cmpuint((guint64)st.st_ino, ==, inodes[i]);
	}
	assert_qf(fx, "3", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT " AND state = 'kept'",
		import_id);
	/* One present file an episode, the import's; no brought link is left. */
	for (i = 1; i <= 4; i++) {
		assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode sfe JOIN library_file lf ON lf.id = sfe.file_id"
			" WHERE sfe.episode_id = %" G_GINT64_FORMAT " AND lf.state = 'present'", episode_id(fx, series, 1, (gint)i));
		assert_ep(fx, series, 1, (gint)i, AXIS_TV_IN_LIBRARY, NULL);
	}
	assert_qf(fx, "0", "SELECT count(*) FROM series_file sf JOIN library_file lf ON lf.id = sf.file_id"
		" WHERE lf.state = 'present' AND sf.hand_how = 'brought'");
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
}

/* The groups as the Duplicates page lists them: "label:n,label:n". */
static gchar *
dup_groups(Fixture *fx)
{
	g_autoptr(GPtrArray) groups = NULL;
	g_autoptr(GError) error = NULL;
	GString *out = g_string_new(NULL);
	guint i;

	g_assert_true(axis_import_duplicates_list(fx->import, &groups, &error));
	g_assert_no_error(error);
	for (i = 0; i < groups->len; i++) {
		const AxisImportDupGroup *g = g_ptr_array_index(groups, i);

		g_string_append_printf(out, "%s%s:%u", i > 0 ? "," : "", g->label, g->files->len);
	}
	return g_string_free(out, FALSE);
}

static const AxisImportDupFile *
dup_file_of(
	const AxisImportDupGroup *group,
	gint64                    id
){
	guint i;

	for (i = 0; i < group->files->len; i++) {
		const AxisImportDupFile *f = g_ptr_array_index(group->files, i);

		if (f->file->library_file_id == id)
			return f;
	}
	g_error("file %" G_GINT64_FORMAT " is not in the group %s", id, group->label);
	return NULL;
}

/* A removal of @files (ended by 0) of @episode's group, made from a review
 * just taken; the outcome, and why it was refused. */
static AxisImportDupOutcome
dup_remove(
	Fixture       *fx,
	gint64         series,
	gint64         episode,
	const gint64  *files,
	gchar        **refusal
){
	g_autoptr(AxisImportDupGroup) review = NULL;
	g_autoptr(AxisImportDupGroup) judged = NULL;
	g_autoptr(GArray) remove = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) error = NULL;
	AxisImportDupOutcome outcome = AXIS_IMPORT_DUP_GONE;
	guint i;

	*refusal = NULL;
	g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, episode, &review, &error));
	g_assert_no_error(error);
	g_assert_nonnull(review);
	for (i = 0; files[i] != 0; i++)
		g_array_append_val(remove, files[i]);
	g_assert_true(axis_import_duplicates_remove(fx->import, AXIS_TV_MODULE_ID, series, episode, remove, review->digest,
		"root", &outcome, refusal, &judged, &error));
	g_assert_no_error(error);
	return outcome;
}

static guint64
inode_at(const gchar *path)
{
	GStatBuf st;

	g_assert_cmpint(g_stat(path, &st), ==, 0);
	return (guint64)st.st_ino;
}

/*
 * add-force-grab-and-assign, slice D, for a series.  The import delta's
 * scenarios "A double episode" (one file on two episodes is no duplicate),
 * "An episode with two files", "The recommended file removed", "Every file
 * ticked" and the grab in flight; and what only a series has: a file that
 * is the only file of another episode is never offered, and no removal
 * leaves an episode without a file.
 */
static void
test_duplicates(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportDupGroup) group = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *listed = NULL;
	g_autofree gchar *refusal = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *good_path = g_build_filename(dir, "Harbour Lights (2024) - S01E03 [WEB-DL 1080p].mkv", NULL);
	g_autofree gchar *poor_path = g_build_filename(dir, "Harbour Lights (2024) - S01E03 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *double_path = g_build_filename(dir, "Harbour Lights (2024) - S01E01-E02 [WEB-DL 1080p].mkv", NULL);
	g_autofree gchar *single_path = g_build_filename(dir, "Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *recycled = g_build_filename(fx->disk, ".axis-recycle", "series", SERIES_FOLDER, "Season 01",
		"Harbour Lights (2024) - S01E03 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *one_two = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *three = NULL;
	gint64 series = add_series(fx);
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 twin_a, twin_b, single, good, poor;
	gint64 files[3] = { 0, 0, 0 };
	guint64 good_inode;
	gsize before_size = 0;
	gsize after_size = 0;

	one_two = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e1, e2);
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", e1);
	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", e3);

	/* Scenario: A double episode.  One file on S01E01 and S01E02, and no
	 * other file on either: nothing is listed. */
	twin_a = linked_file(fx, series, "Harbour Lights (2024) - S01E01-E02 [WEB-DL 1080p].mkv", 128 * 1024, 1,
		"webdl_1080p", one_two);
	listed = dup_groups(fx);
	g_assert_cmpstr(listed, ==, "");
	g_clear_pointer(&listed, g_free);

	/* Scenario: An episode with two files. */
	good = linked_file(fx, series, "Harbour Lights (2024) - S01E03 [WEB-DL 1080p].mkv", 128 * 1024, 2, "webdl_1080p",
		three);
	poor = linked_file(fx, series, "Harbour Lights (2024) - S01E03 [WEB-DL 720p].mkv", 64 * 1024, 3, "webdl_720p", three);
	listed = dup_groups(fx);
	g_assert_cmpstr(listed, ==, "Harbour Lights (2024) S01E03:2");
	g_clear_pointer(&listed, g_free);
	g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, e3, &group, &error));
	g_assert_no_error(error);
	g_assert_nonnull(group);
	g_assert_null(group->busy);
	g_assert_cmpint(dup_file_of(group, good)->advice, ==, AXIS_IMPORT_DUP_KEEP);
	g_assert_cmpint(dup_file_of(group, poor)->advice, ==, AXIS_IMPORT_DUP_REMOVE);
	g_assert_true(dup_file_of(group, poor)->ticked);
	g_clear_pointer(&group, axis_import_dup_group_free);

	/* A second file on S01E01 alone: S01E01 has two, and the double file is
	 * held, as it is the only file of S01E02. */
	single = linked_file(fx, series, "Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", 64 * 1024, 4, "webdl_720p", one);
	listed = dup_groups(fx);
	g_assert_cmpstr(listed, ==, "Harbour Lights (2024) S01E01:2,Harbour Lights (2024) S01E03:2");
	g_clear_pointer(&listed, g_free);
	g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, e1, &group, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(dup_file_of(group, twin_a)->held, ==, "it is the only file of S01E02 that is on a disk Axis can "
		"read now");
	g_assert_cmpint(dup_file_of(group, twin_a)->advice, ==, AXIS_IMPORT_DUP_STAYS);
	g_assert_nonnull(strstr(dup_file_of(group, twin_a)->also, "It also holds S01E02"));
	g_assert_cmpint(dup_file_of(group, single)->advice, ==, AXIS_IMPORT_DUP_REMOVE);
	g_clear_pointer(&group, axis_import_dup_group_free);
	files[0] = twin_a;
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "cannot be removed here: it is the only file of S01E02"));
	g_clear_pointer(&refusal, g_free);
	g_assert_true(g_file_test(double_path, G_FILE_TEST_IS_REGULAR));

	/* A second double file: neither is the only file of S01E02 now, so both
	 * are offered; but removing both, keeping the single file of S01E01,
	 * would leave S01E02 without a file. */
	twin_b = linked_file(fx, series, "Harbour Lights (2024) - S01E01-E02 [WEB-DL 1080p] [2].mkv", 96 * 1024, 5,
		"webdl_1080p", one_two);
	listed = dup_groups(fx);
	g_assert_cmpstr(listed, ==, "Harbour Lights (2024) S01E01:3,Harbour Lights (2024) S01E02:2,"
		"Harbour Lights (2024) S01E03:2");
	g_clear_pointer(&listed, g_free);
	files[0] = twin_a;
	files[1] = twin_b;
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "would leave S01E02 without a file"));
	g_clear_pointer(&refusal, g_free);
	/* Scenario: Every file ticked. */
	files[0] = good;
	files[1] = poor;
	g_assert_cmpint(dup_remove(fx, series, e3, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "One must stay"));
	g_clear_pointer(&refusal, g_free);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file"), ==, 5);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_true(g_file_test(double_path, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(poor_path, G_FILE_TEST_IS_REGULAR));

	/* Scenario: The recommended file removed.  It is in the recycle folder
	 * and off the episode; the other is the very file it was. */
	good_inode = inode_at(good_path);
	g_assert_true(g_file_get_contents(good_path, &before, &before_size, NULL));
	files[0] = poor;
	files[1] = 0;
	g_assert_cmpint(dup_remove(fx, series, e3, files, &refusal), ==, AXIS_IMPORT_DUP_DONE);
	g_assert_null(refusal);
	g_assert_false(g_file_test(poor_path, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpuint(inode_at(good_path), ==, good_inode);
	g_assert_true(g_file_get_contents(good_path, &after, &after_size, NULL));
	g_assert_cmpmem(before, before_size, after, after_size);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3), ==, good);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, poor), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file"), ==, 4);
	assert_qf(fx, "kept|true", "SELECT state || '|' || (import_id IS NULL AND remove_after IS NOT NULL)::text"
		" FROM import_recycle");
	assert_qf(fx, "root", "SELECT by_user FROM series_event WHERE kind = 'hand_link' AND series_id = %" G_GINT64_FORMAT,
		series);
	assert_qf(fx, "true", "SELECT (text LIKE '%%Harbour Lights (2024) S01E03%%' AND text LIKE '%%[WEB-DL 720p].mkv%%')"
		"::text FROM series_event WHERE kind = 'hand_link'");
	/* Nothing else moved. */
	g_assert_true(g_file_test(double_path, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(single_path, G_FILE_TEST_IS_REGULAR));
	listed = dup_groups(fx);
	g_assert_cmpstr(listed, ==, "Harbour Lights (2024) S01E01:3,Harbour Lights (2024) S01E02:2");
	g_clear_pointer(&listed, g_free);

	/* A grab in flight for S01E02, which the double files also hold: nothing
	 * of S01E01 is removed beside it. */
	{
		g_autofree gchar *two = g_strdup_printf("{%" G_GINT64_FORMAT "}", e2);

		add_download(fx, series, "Harbour.Lights.S01E02.1080p.BluRay.x264-GRP", "ref-dup", two);
	}
	g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, e1, &group, &error));
	g_assert_no_error(error);
	g_assert_nonnull(strstr(group->busy, "A download for S01E02 is on the way"));
	g_clear_pointer(&group, axis_import_dup_group_free);
	files[0] = single;
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "is on the way"));
	g_assert_true(g_file_test(single_path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_recycle"), ==, 1);
}

/*
 * add-force-grab-and-assign, slice D, the review's blocker B1: an episode
 * must not lose its only real file through a file it shares with another
 * episode.  S01E01 has A (S01E01-E02) and B; S01E02 has A and C.  Ticking A
 * on S01E01 is fine while C is a file S01E02 can be left with; it is refused
 * when C is only a row of the index: gone from its disk, unreadable, or not
 * analysed.  And A is not even offered when C is on a disk that is offline.
 */
static void
test_duplicates_shared_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportDupGroup) group = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refusal = NULL;
	g_autofree gchar *listed = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *a_path = g_build_filename(dir, "Harbour Lights (2024) - S01E01-E02 [WEB-DL 1080p].mkv", NULL);
	g_autofree gchar *c_path = g_build_filename(dir, "Harbour Lights (2024) - S01E02 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *one_two = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	gint64 series = add_series(fx);
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 a, b, c;
	gint64 other_volume;
	gint64 files[2] = { 0, 0 };

	one_two = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e1, e2);
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", e1);
	two = g_strdup_printf("{%" G_GINT64_FORMAT "}", e2);
	a = linked_file(fx, series, "Harbour Lights (2024) - S01E01-E02 [WEB-DL 1080p].mkv", 128 * 1024, 1, "webdl_1080p",
		one_two);
	b = linked_file(fx, series, "Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", 64 * 1024, 2, "webdl_720p", one);
	c = linked_file(fx, series, "Harbour Lights (2024) - S01E02 [WEB-DL 720p].mkv", 64 * 1024, 3, "webdl_720p", two);
	listed = dup_groups(fx);
	g_assert_cmpstr(listed, ==, "Harbour Lights (2024) S01E01:2,Harbour Lights (2024) S01E02:2");
	files[0] = a;

	/* C is whole: A is offered on S01E01, and nothing holds it. */
	g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, e1, &group, &error));
	g_assert_no_error(error);
	g_assert_null(dup_file_of(group, a)->held);
	g_assert_null(dup_file_of(group, a)->fixed);
	g_clear_pointer(&group, axis_import_dup_group_free);

	/* C could not be read when it was analysed: S01E02 would be left with a
	 * file that may be cut short. */
	exec(fx, "UPDATE media_info SET status = 'failed', error = 'cut short', duration_ms = NULL, container = NULL,"
		" resolution_class = NULL WHERE file_id = %" G_GINT64_FORMAT, c);
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "would leave S01E02 without a file Axis can see on its disk and read now"));
	g_assert_nonnull(strstr(refusal, "[WEB-DL 720p].mkv could not be read as a video"));
	g_clear_pointer(&refusal, g_free);
	/* C was never analysed. */
	exec(fx, "DELETE FROM media_info WHERE file_id = %" G_GINT64_FORMAT, c);
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "has not been analysed"));
	g_clear_pointer(&refusal, g_free);
	exec(fx, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, container, duration_ms, resolution_class) SELECT f.id, 'ok', 1, f.size, f.mtime_sec,"
		" f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 'matroska', 45 * 60000, '1080p' FROM library_file f"
		" WHERE f.id = %" G_GINT64_FORMAT, c);

	/* C is recorded on a disk that is offline: A is the only file of S01E02
	 * on a disk Axis can read, so it is held and has no tick at all. */
	exec(fx, "INSERT INTO volume (uuid, name, path, mount_root, state, marker_created_at) VALUES"
		" ('6f1d2c3e-0000-4000-8000-00000000d152', 'Disk two', '/nowhere/disk2', false, 'offline', now())");
	other_volume = qi(fx, "SELECT id FROM volume WHERE name = 'Disk two'");
	exec(fx, "UPDATE library_file SET volume_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT, other_volume, c);
	g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, e1, &group, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(dup_file_of(group, a)->held, ==, "it is the only file of S01E02 that is on a disk Axis can read "
		"now");
	g_assert_cmpint(dup_file_of(group, a)->advice, ==, AXIS_IMPORT_DUP_STAYS);
	g_clear_pointer(&group, axis_import_dup_group_free);
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "cannot be removed here: it is the only file of S01E02"));
	g_clear_pointer(&refusal, g_free);
	exec(fx, "UPDATE library_file SET volume_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT, fx->volume_id, c);

	/* C is gone from its disk, and the library has not been scanned since:
	 * its row still says present.  S01E02 would be left with a file that is
	 * not there. */
	g_assert_cmpint(g_unlink(c_path), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT " AND state = 'present'",
		c), ==, 1);
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(strstr(refusal, "would leave S01E02 without a file Axis can see on its disk and read now"));
	g_assert_nonnull(strstr(refusal, "is not on its disk where the library records it"));
	g_clear_pointer(&refusal, g_free);
	g_assert_true(g_file_test(a_path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file"), ==, 3);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e2), ==, 2);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_recycle"), ==, 0);

	/* The file that holds S01E01 alone may still go: A stays for both. */
	files[0] = b;
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_DONE);
	g_assert_null(refusal);
	g_assert_true(g_file_test(a_path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e1), ==, 1);
	assert_qf(fx, "Harbour Lights (2024) S01E01|root", "SELECT label || '|' || by_user FROM import_recycle");
}

/* What another session does while a removal is under way: @sql, run once
 * when the removal reaches @step (on this thread: the removal is called
 * here). */
typedef struct
{
	Fixture     *fx;
	const gchar *step;
	gchar       *sql;
	guint        ran;
} Meanwhile;

static AxisImportHookVerdict
meanwhile_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	Meanwhile *m = data;

	if (g_strcmp0(step, m->step) == 0 && m->ran == 0) {
		m->ran++;
		exec(m->fx, "%s", m->sql);
	}
	return AXIS_IMPORT_HOOK_GO;
}

/*
 * add-force-grab-and-assign, slice D, the re-review's R1 and R2.  A ticked
 * file whose link changes while the removal is under way (identification, or
 * a person on the links page, in another session) is another episode's file
 * by then: it is not moved.  And a file whose recycle row is gone when its
 * move ends (the move took so long that the cleanup forgot the row) gets its
 * row again: it stays listed, and is deleted in time.
 */
static void
test_duplicates_relinked(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportDupGroup) review = NULL;
	g_autoptr(AxisImportDupGroup) judged = NULL;
	g_autoptr(GArray) remove = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) error = NULL;
	g_autofree gchar *refusal = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *q_path = g_build_filename(dir, "Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *one = NULL;
	g_autofree gchar *three = NULL;
	gint64 series = add_series(fx);
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 q;
	gint64 files[2] = { 0, 0 };
	AxisImportDupOutcome outcome = AXIS_IMPORT_DUP_GONE;
	Meanwhile meanwhile;

	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", e1);
	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", e3);
	linked_file(fx, series, "Harbour Lights (2024) - S01E01 [WEB-DL 1080p].mkv", 128 * 1024, 1, "webdl_1080p", one);
	q = linked_file(fx, series, "Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", 64 * 1024, 2, "webdl_720p", one);
	linked_file(fx, series, "Harbour Lights (2024) - S01E03 [WEB-DL 1080p].mkv", 128 * 1024, 3, "webdl_1080p", three);
	files[0] = q;
	g_array_append_val(remove, q);

	/* Between the review and the post: the file is S01E03's by the time of
	 * the post, and S01E01 has one file.  Nothing is removed. */
	g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, e1, &review, &error));
	g_assert_no_error(error);
	g_assert_nonnull(review);
	exec(fx, "UPDATE series_file_episode SET episode_id = %" G_GINT64_FORMAT " WHERE file_id = %" G_GINT64_FORMAT, e3, q);
	g_assert_true(axis_import_duplicates_remove(fx->import, AXIS_TV_MODULE_ID, series, e1, remove, review->digest, "root",
		&outcome, &refusal, &judged, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, !=, AXIS_IMPORT_DUP_DONE);
	g_assert_true(g_file_test(q_path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_clear_pointer(&refusal, g_free);
	exec(fx, "UPDATE series_file_episode SET episode_id = %" G_GINT64_FORMAT " WHERE file_id = %" G_GINT64_FORMAT, e1, q);

	/* Between the checks and the move: the group was read, the digest held
	 * and the ticks were accepted, and only then is the file linked to
	 * S01E03, which has another good file.  The owner locks the links and
	 * reads them again: the file is no longer S01E01's, and it is not moved. */
	memset(&meanwhile, 0, sizeof(meanwhile));
	meanwhile.fx = fx;
	meanwhile.step = "duplicate_checked";
	meanwhile.sql = g_strdup_printf("UPDATE series_file_episode SET episode_id = %" G_GINT64_FORMAT " WHERE file_id = %"
		G_GINT64_FORMAT, e3, q);
	axis_import_set_hook(fx->import, meanwhile_hook, &meanwhile);
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_cmpuint(meanwhile.ran, ==, 1);
	g_assert_nonnull(strstr(refusal, "A ticked file is no longer linked to this episode"));
	g_clear_pointer(&refusal, g_free);
	g_assert_true(g_file_test(q_path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, q, e3), ==, 1);
	g_clear_pointer(&meanwhile.sql, g_free);
	exec(fx, "UPDATE series_file_episode SET episode_id = %" G_GINT64_FORMAT " WHERE file_id = %" G_GINT64_FORMAT, e1, q);

	/* The recycle row is gone when the move ends: it is written again, kept,
	 * with what the file was and when it is deleted. */
	memset(&meanwhile, 0, sizeof(meanwhile));
	meanwhile.fx = fx;
	meanwhile.step = "duplicate_moved";
	meanwhile.sql = g_strdup("DELETE FROM import_recycle WHERE state = 'moving'");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*duplicates: the recycle row of a file that was moved was gone*");
	g_assert_cmpint(dup_remove(fx, series, e1, files, &refusal), ==, AXIS_IMPORT_DUP_DONE);
	g_assert_cmpuint(meanwhile.ran, ==, 1);
	g_assert_null(refusal);
	g_assert_false(g_file_test(q_path, G_FILE_TEST_EXISTS));
	assert_qf(fx, "kept|Harbour Lights (2024) S01E01|root|true", "SELECT state || '|' || label || '|' || by_user || '|'"
		" || (remove_after > now() AND recycle_path LIKE '.axis-recycle/%%[WEB-DL 720p].mkv')::text FROM import_recycle");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, q), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e1), ==, 1);
	g_clear_pointer(&meanwhile.sql, g_free);
	axis_import_set_hook(fx->import, NULL, NULL);
}

/* ── add-anime-support, slice A2: names numbered absolutely ─────── */

#define AN_02        "[KumoSubs] Harbour Lights - 02 [WEB 1080p]"
#define AN_02_BARE   "[KumoSubs] Harbour Lights 02 [WEB 1080p]"
#define AN_S2_05     "[Tsuki] Harbour Lights S2 - 05 [WEB 1080p]"
#define AN_300       "[Tsuki] Harbour Lights - 300 [WEB 1080p]"
#define AN_07        "[Tsuki] Harbour Lights - 07 [WEB 1080p]"
#define AN_TITLE_2   "[Tsuki] Harbour Lights 2 - 05 [WEB 1080p]"
#define AN_BATCH     "[Tsuki] Harbour Lights - 01-03 [WEB 1080p]"
#define AN_03        "[Tsuki] Harbour Lights - 03 [WEB 1080p]"
#define AN_03_V2     "[Tsuki] Harbour Lights - 03v2 [WEB 1080p]"
#define AN_BOTH      "[NekoFansub] Harbour Lights - S01E02 - 003 [WEB 1080p]"
#define AN_OVA       "[Tsuki] Harbour Lights - OVA 1 [WEB 1080p]"
#define AN_04_BARE   "[KumoSubs] Harbour Lights 04 [WEB 1080p]"

/* Of the latest search alone. */
#define LATEST " AND search_id = (SELECT max(id) FROM series_search)"

/* The series marked as anime, following TheTVDB's aired order, its episodes
 * numbered 1 to 8 across the two seasons (the special has no number).  As a
 * change of numbering and a sync would leave it; nothing here asks TheTVDB. */
static void
make_anime(
	Fixture *fx,
	gint64   series
){
	exec(fx, "UPDATE series SET kind = 'anime', episode_source = 'tvdb' WHERE id = %" G_GINT64_FORMAT, series);
	exec(fx, "UPDATE series_episode SET source = 'tvdb', absolute_number = CASE WHEN season_number = 1 THEN number"
		" WHEN season_number = 2 THEN 4 + number END WHERE series_id = %" G_GINT64_FORMAT, series);
}

static gchar *
match_of(
	Fixture     *fx,
	const gchar *name
){
	return q(fx, "SELECT match || ': ' || coalesce(match_text, '') FROM series_candidate WHERE name = '%s'"
		" ORDER BY id DESC LIMIT 1", name);
}

static void
assert_match(
	Fixture     *fx,
	const gchar *name,
	const gchar *match,
	const gchar *says
){
	g_autofree gchar *text = match_of(fx, name);
	g_autofree gchar *prefix = g_strdup_printf("%s: ", match);

	if (text == NULL || !g_str_has_prefix(text, prefix))
		g_error("%s: expected %s, got %s", name, match, text != NULL ? text : "no candidate");
	if (says != NULL)
		assert_contains(text, says);
}

/*
 * A manual search of a series marked as anime lists a release numbered
 * absolutely with what it holds and the number it came from, and each
 * doubtful form with its own reason; the same releases for the same series
 * not marked are refused as they always were.  A person grabs one; its file,
 * named by the absolute number, is imported onto that episode; the history
 * names both numbers at the grab and at the import.  A "v2" is a revision.
 * Spec (tv delta): Mapped; Not an anime series; A season and a bare number;
 * Not aired; Both numberings disagree; Imported.
 */
static void
test_anime_search(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ AN_02, 1500000000 }, { AN_02_BARE, 1500000000 }, { AN_S2_05, 1500000000 }, { AN_300, 1500000000 },
		{ AN_07, 1500000000 }, { AN_TITLE_2, 1500000000 }, { AN_BATCH, 1500000000 }, { AN_03, 1500000000 },
		{ AN_BOTH, 1500000000 }, { AN_OVA, 1500000000 }
	};
	static const Rel revisions[] = { { AN_03, 1500000000 }, { AN_03_V2, 1500000000 } };
	static const Rel bare_only[] = { { AN_04_BARE, 1500000000 } };
	static const gchar *const files[] = { AN_02 ".mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 third = episode_id(fx, series, 1, 3);
	gint64 fourth = episode_id(fx, series, 1, 4);
	gint64 candidate;
	gint64 import_id;
	guint adds;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireSearchReport report;
	AxisAcquireHandTicks ticks = { FALSE, FALSE, NULL, NULL };
	AxisAcquireHandGrabbed grabbed;
	guint i;

	/* Not marked: every one refused, as before this slice. */
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, low_tide, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	/* (Two state a season and an episode, and are matched by them as for any
	 * series: "S01E02 - 003", whose other number nothing reads, and "OVA 1",
	 * which reading a name by itself gives as S00E01.) */
	assert_qf(fx, AN_BOTH "|" AN_OVA, "SELECT string_agg(name, '|' ORDER BY name) FROM series_candidate"
		" WHERE match = 'match'" LATEST);
	text = match_of(fx, AN_02);
	g_assert_cmpstr(text, ==, "none: it states only an absolute episode number (2), which is not matched to a season and "
		"an episode");
	g_clear_pointer(&text, g_free);
	text = match_of(fx, AN_02_BARE);
	g_assert_cmpstr(text, ==, "none: no title of that name");
	g_clear_pointer(&text, g_free);
	text = match_of(fx, AN_S2_05);
	g_assert_cmpstr(text, ==, "none: it states a season and an absolute episode number (5), which is not matched");
	g_clear_pointer(&text, g_free);
	before = q(fx, "SELECT string_agg(name || '=' || match || ':' || coalesce(match_text, ''), '|' ORDER BY name)"
		" FROM series_candidate WHERE true" LATEST);
	assert_qf(fx, "0", "SELECT count(*) FROM series_event WHERE text LIKE '%%absolute number%%'");

	/* Marked as anime, and its numbers not usable (it follows the numbering
	 * of any series): nothing is matched through them, and each says why. */
	exec(fx, "UPDATE series SET kind = 'anime' WHERE id = %" G_GINT64_FORMAT, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, low_tide, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	/* (The name with both numberings is matched by its season and episode:
	 * there are no numbers to hold its other number against.  The special
	 * named by a word is not read as S00E01 for an anime series.) */
	assert_qf(fx, AN_BOTH, "SELECT string_agg(name, '|' ORDER BY name) FROM series_candidate WHERE match = 'match'"
		LATEST);
	assert_match(fx, AN_OVA, "none", "it names a special by a word");
	assert_match(fx, AN_02, "none", "TheTVDB's absolute numbers for this series cannot be used: the series does not "
		"follow TheTVDB's aired order");
	assert_match(fx, AN_02_BARE, "none", "no title of that name");

	/* Marked, and usable. */
	make_anime(fx, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, low_tide, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "listed");
	assert_match(fx, AN_02, "match", "it holds S01E02 (absolute 2 is S01E02 by TheTVDB)");
	assert_match(fx, AN_02_BARE, "match", "it begins with the series' name and goes on with a number, and the series is "
		"marked as anime; it holds S01E02 (absolute 2 is S01E02 by TheTVDB)");
	assert_match(fx, AN_S2_05, "none", "it states a season and an absolute episode number (season 2, 5), which is not "
		"matched");
	assert_match(fx, AN_300, "none", "no episode of the series has the absolute number 300 (the highest TheTVDB gives is "
		"8)");
	assert_match(fx, AN_07, "none", "absolute 7 is S02E03, which has not aired");
	assert_match(fx, AN_TITLE_2, "none", "it begins with the series' name, but two numbers follow the series' name");
	/* (Since slice A3 a batch is the episodes it maps to: /tv/anime/batch.) */
	assert_match(fx, AN_BATCH, "match", "it holds S01E01 to S01E03 (absolute 1 to 3 are S01E01 to S01E03 by TheTVDB): a "
		"batch of 3 episodes");
	assert_match(fx, AN_BOTH, "none", "it says S01E02 and absolute 3, which is S01E03 by TheTVDB");
	assert_match(fx, AN_OVA, "none", "it names a special by a word");
	/* Another episode than the one searched for: matched, and not asked for. */
	assert_match(fx, AN_03, "match", "it holds S01E03 (absolute 3 is S01E03 by TheTVDB)");
	assert_reason(fx, AN_03, "other_episode");
	/* What it claims is the episode, by id. */
	assert_qf(fx, "t", "SELECT episode_ids = ARRAY[%" G_GINT64_FORMAT "]::bigint[] FROM series_candidate WHERE name = '"
		AN_02 "'" LATEST, low_tide);
	assert_qf(fx, "t", "SELECT accepted FROM series_candidate WHERE name = '" AN_02 "'" LATEST);
	/* Read only by the number after the series' name: listed with what it
	 * holds, and a person's to grab, never a search's. */
	assert_qf(fx, "f", "SELECT accepted FROM series_candidate WHERE name = '" AN_02_BARE "'" LATEST);
	assert_reason(fx, AN_02_BARE, "bare_number");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	/* add-attention-notices, N2: counted on its search as a person's to grab. */
	assert_qf(fx, "t", "SELECT n_person_only >= 1 FROM series_search ORDER BY id DESC LIMIT 1");

	/* A person grabs it. */
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" AN_02 "'" LATEST);
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_SENT);
	assert_qf(fx, "t", "SELECT array_agg(episode_id) = ARRAY[%" G_GINT64_FORMAT "]::bigint[] FROM series_grab_episode"
		" WHERE grab_id = %" G_GINT64_FORMAT, low_tide, grabbed.grab_id);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'changed' AND by_user = 'root' AND text LIKE"
		" 'The release " AN_02 " was matched by its absolute number: 2 is S01E02 by TheTVDB (TheTVDB''s numbering as of"
		" 2026-11-14). It is grabbed for S01E02.'");
	assert_ep(fx, series, 1, 2, AXIS_TV_DOWNLOADING, AN_02);

	/* Its file, named by the absolute number, lands on S01E02. */
	ref = q(fx, "SELECT client_ref FROM download d JOIN series_grab g ON g.download_id = d.id WHERE g.id = %"
		G_GINT64_FORMAT, grabbed.grab_id);
	write_download(fx, AN_02, files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 1500000000, "/data/downloads/" AN_02, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT i.id FROM import i JOIN series_grab g ON g.download_id = i.download_id WHERE g.id = %"
		G_GINT64_FORMAT, grabbed.grab_id);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, low_tide);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode");
	placed = videos_in(dir);
	assert_contains(placed, "Harbour Lights (2024) - S01E02 - Low Tide");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT reasons->0->>'t' FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND kind = 'video'",
		import_id);
	assert_contains(text, "Read by its absolute number: 2 is S01E02 by TheTVDB (TheTVDB's numbering as of 2026-11-14).");
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'changed' AND episode_id = %" G_GINT64_FORMAT
		" AND text LIKE '%%was placed on S01E02. Read by its absolute number: 2 is S01E02 by TheTVDB%%'", low_tide);

	/* A search that grabs by itself takes one too; of a "v2" and the same
	 * release without it, the revision. */
	set_releases(fx, revisions, G_N_ELEMENTS(revisions));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, third);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, AN_03_V2, "SELECT release_name FROM series_grab ORDER BY id DESC LIMIT 1");
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'changed' AND text LIKE"
		" 'The release " AN_03_V2 " was matched by its absolute number: 3 is S01E03 by TheTVDB%%'");

	/* The review's blocker B2.  A release whose only reading is the number
	 * that follows the series' name ("Harbour Lights 04": by itself, a title
	 * "Harbour Lights 04") is the one wanted episode's only release, the
	 * profile takes it, and a search that grabs by itself does not: another
	 * title's name can be the very same.  It is listed with what it holds. */
	set_releases(fx, bare_only, G_N_ELEMENTS(bare_only));
	adds = n_adds(fx);
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, fourth);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, adds);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab WHERE release_name = '" AN_04_BARE "'");
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE episode_id = %" G_GINT64_FORMAT, fourth);
	assert_match(fx, AN_04_BARE, "match", "it begins with the series' name and goes on with a number, and the series is "
		"marked as anime; it holds S01E04 (absolute 4 is S01E04 by TheTVDB)");
	assert_reason(fx, AN_04_BARE, "bare_number");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '" AN_04_BARE
		"' AND r->>'c' = 'bare_number' AND c.search_id = (SELECT max(id) FROM series_search)");
	g_assert_cmpstr(text, ==, "Its name was read as the series' name followed by an episode number, a form another "
		"title's name can have too: no search takes it. Only Grab this one, from a manual search, takes it for S01E04.");
	/* The same release with a hyphen states its number by itself, and is a
	 * search's to take as before (seen above for S01E03). */

	/* A person takes it.  The history line of the match is a report on the
	 * claim and cannot fail it (the review's L4): with the line refused by
	 * the database, the grab is made all the same. */
	exec(fx, "CREATE FUNCTION refuse_absolute_line() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN"
		" IF NEW.text LIKE '%%was matched by its absolute number%%' THEN RAISE EXCEPTION 'no line today'; END IF;"
		" RETURN NEW; END $$");
	exec(fx, "CREATE TRIGGER refuse_absolute_line BEFORE INSERT ON series_event FOR EACH ROW"
		" EXECUTE FUNCTION refuse_absolute_line()");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" AN_04_BARE "'" LATEST);
	result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_SENT);
	g_assert_cmpuint(n_adds(fx), ==, adds + 1);
	assert_qf(fx, "t", "SELECT array_agg(episode_id) = ARRAY[%" G_GINT64_FORMAT "]::bigint[] FROM series_grab_episode"
		" WHERE grab_id = %" G_GINT64_FORMAT, fourth, grabbed.grab_id);
	assert_qf(fx, "0", "SELECT count(*) FROM series_event WHERE text LIKE 'The release " AN_04_BARE " was matched%%'");
	exec(fx, "DROP TRIGGER refuse_absolute_line ON series_event");
	exec(fx, "DROP FUNCTION refuse_absolute_line()");

	/* Unmarked again: the very same answers as before it was ever marked. */
	exec(fx, "UPDATE series SET kind = 'standard' WHERE id = %" G_GINT64_FORMAT, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, low_tide, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	again = q(fx, "SELECT string_agg(name || '=' || match || ':' || coalesce(match_text, ''), '|' ORDER BY name)"
		" FROM series_candidate WHERE true" LATEST);
	g_assert_cmpstr(again, ==, before);
	for (i = 0; i < G_N_ELEMENTS(rels); i++) {
		if (strcmp(rels[i].title, AN_BOTH) != 0 && strcmp(rels[i].title, AN_OVA) != 0)
			assert_match(fx, rels[i].title, "none", NULL);
	}
}

static gchar *
file_reason(
	Fixture     *fx,
	gint64       import_id,
	const gchar *path_has
){
	return q(fx, "SELECT reasons->0->>'t' FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE '%%%s%%' AND kind = 'video'", import_id, path_has);
}

/*
 * Imports of files named by absolute number, for an anime series: several
 * files each onto its episode; a download with one file that cannot be placed
 * (an episode the grab did not claim, a number no episode has) places none of
 * its files read by an absolute number; numbers that are not usable place
 * nothing; a file that maps to an episode that has a file follows the
 * ordinary rules; and for a series not marked the file is left as before.
 * Spec (tv delta): Imported; Outside the claim.
 */
static void
test_anime_import(Fixture *fx, gconstpointer data)
{
	static const gchar *const standard_files[] = { "[KumoSubs] Harbour Lights - 05 [WEB 1080p].mkv", NULL };
	static const gchar *const two_files[] = {
		"[KumoSubs] Harbour Lights - 01 [WEB 1080p].mkv", "[KumoSubs] Harbour Lights 02 [WEB 1080p].mkv",
		"[KumoSubs] Harbour Lights - NCOP 01 [WEB 1080p].mkv", NULL
	};
	static const gchar *const outside_files[] = {
		"[KumoSubs] Harbour Lights - 03 [WEB 1080p].mkv", "[KumoSubs] Harbour Lights - 04 [WEB 1080p].mkv", NULL
	};
	static const gchar *const unknown_files[] = {
		"[Tsuki] Harbour Lights - 03 [WEB 1080p].mkv", "[Tsuki] Harbour Lights - 300 [WEB 1080p].mkv", NULL
	};
	static const gchar *const two_number_files[] = {
		"[Hikari-Raws] Harbour Lights - 03 [WEB 1080p].mkv", "[Hikari-Raws] Harbour Lights 2 - 04 [WEB 1080p].mkv", NULL
	};
	static const gchar *const again_files[] = { "[Hikari-Raws] Harbour Lights - 01 [WEB 1080p].mkv", NULL };
	static const gchar *const unusable_files[] = { "[NekoFansub] Harbour Lights - 03 [WEB 1080p].mkv", NULL };
	g_autofree gchar *one = NULL;
	g_autofree gchar *both = NULL;
	g_autofree gchar *three = NULL;
	g_autofree gchar *three_four = NULL;
	g_autofree gchar *five = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *state = NULL;
	gint64 series = add_series(fx);
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 e5 = episode_id(fx, series, 2, 1);
	gint64 file_one;
	gint64 import_id;

	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", e1);
	both = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e1, e2);
	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", e3);
	three_four = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e3, e4);
	five = g_strdup_printf("{%" G_GINT64_FORMAT "}", e5);

	/* Not marked: left, with the reason it always had. */
	write_download(fx, "Standard.Five", standard_files);
	import_id = request_import(fx, add_download(fx, series, "Standard.Five", "nzo_standard", five));
	assert_import(fx, import_id, "blocked/nothing_wanted");
	text = file_reason(fx, import_id, "- 05");
	g_assert_cmpstr(text, ==, "Not imported: it states only an absolute episode number (5), which is not matched to a "
		"season and an episode.");
	g_clear_pointer(&text, g_free);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file");

	make_anime(fx, series);

	/* Two files, each onto its own episode (one by a bare number); an extra
	 * named by a word is left and stands in nobody's way. */
	write_download(fx, "Anime.Two", two_files);
	import_id = request_import(fx, add_download(fx, series, "Anime.Two", "nzo_two", both));
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e1);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e2);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file");
	assert_qf(fx, "2", "SELECT count(*) FROM series_event WHERE kind = 'changed' AND text LIKE"
		" '%%Read by its absolute number: %% by TheTVDB (TheTVDB''s numbering as of 2026-11-14).'");
	text = file_reason(fx, import_id, "NCOP");
	assert_contains(text, "it names a special, an extra or a film by a word");
	g_clear_pointer(&text, g_free);
	/* An import's own link: not made by hand, not kept. */
	assert_qf(fx, "0", "SELECT count(*) FROM series_file WHERE kept OR hand_how IS NOT NULL");
	file_one = qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e1);

	/* One file maps to an episode the grab did not claim: none is placed. */
	write_download(fx, "Anime.Outside", outside_files);
	import_id = request_import(fx, add_download(fx, series, "Anime.Outside", "nzo_outside", three));
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", e3, e4);
	text = file_reason(fx, import_id, "- 04");
	assert_contains(text, "its name gives S01E04 by its absolute number (4 is S01E04 by TheTVDB), and this download was "
		"not grabbed for that episode");
	assert_contains(text, "Assign it by hand");
	g_clear_pointer(&text, g_free);
	text = file_reason(fx, import_id, "- 03");
	assert_contains(text, "its name gives S01E03 by its absolute number (3 is S01E03 by TheTVDB), but another file of "
		"this download");
	assert_contains(text, "placed whole or not at all");
	g_clear_pointer(&text, g_free);
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");

	/* One file's number is on no episode: none is placed. */
	write_download(fx, "Anime.Unknown", unknown_files);
	import_id = request_import(fx, add_download(fx, series, "Anime.Unknown", "nzo_unknown", three_four));
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", e3, e4);
	text = file_reason(fx, import_id, "- 300");
	assert_contains(text, "no episode of the series has the absolute number 300");
	g_clear_pointer(&text, g_free);
	text = file_reason(fx, import_id, "- 03");
	assert_contains(text, "is numbered absolutely and cannot be placed: no episode of the series has the absolute number "
		"300");
	g_clear_pointer(&text, g_free);
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");

	/* One file begins with the series' name and is not read (two numbers
	 * follow it: this series' fourth, or another title's?): it is left, and
	 * so is the other, as for any file of the lot that cannot be placed (the
	 * review's L3: the lot was judged by the matcher alone, which reads "- 04"
	 * as the claimed S01E04, and the other file was placed). */
	write_download(fx, "Anime.TwoNumbers", two_number_files);
	import_id = request_import(fx, add_download(fx, series, "Anime.TwoNumbers", "nzo_twonumbers", three_four));
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", e3, e4);
	text = file_reason(fx, import_id, "2 - 04");
	assert_contains(text, "its name begins with the series' name, but two numbers follow the series' name");
	g_clear_pointer(&text, g_free);
	text = file_reason(fx, import_id, "- 03");
	assert_contains(text, "begins with the series' name and is not read: two numbers follow the series' name");
	assert_contains(text, "placed whole or not at all");
	g_clear_pointer(&text, g_free);
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");

	/* An episode that has a file: the ordinary rules (no better, so not
	 * imported over it); the file there stays. */
	write_download(fx, "Anime.Again", again_files);
	import_id = request_import(fx, add_download(fx, series, "Anime.Again", "nzo_again", one));
	state = run_import(fx, import_id);
	g_assert_cmpstr(state, !=, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, e1, file_one);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e1);
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");

	/* TheTVDB gives two episodes one number: nothing is matched through the
	 * numbers until that is put right. */
	exec(fx, "UPDATE series_episode SET absolute_number = 3 WHERE id = %" G_GINT64_FORMAT, e4);
	write_download(fx, "Anime.Unusable", unusable_files);
	import_id = request_import(fx, add_download(fx, series, "Anime.Unusable", "nzo_unusable", three));
	assert_import(fx, import_id, "blocked/nothing_wanted");
	text = file_reason(fx, import_id, "- 03");
	assert_contains(text, "TheTVDB's absolute numbers for this series cannot be used: two episodes share a number");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
}

/*
 * Place by its name reads an anime series' files through TheTVDB's numbers as
 * they are now: a file named by absolute number 3 that an import put on
 * S01E03 is listed once TheTVDB gives 3 to S01E04, and nothing moves until a
 * person places it.  For a series not marked it is never listed.
 * Spec (tv delta): TheTVDB moves a number.
 */
static void
test_anime_place_by_name(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { "[KumoSubs] Harbour Lights - 03 [WEB 1080p].mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) list = NULL;
	g_autofree gchar *three = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *placed_files = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 import_id;
	gint64 file;
	const AxisTvMisplaced *m;
	guint placed = 0;
	gboolean changed = FALSE;

	make_anime(fx, series);
	/* The import keeps the file's own name. */
	set(fx, AXIS_IMPORT_SETTING_RENAME, "false");
	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", e3);
	write_download(fx, "Anime.Three", files);
	import_id = request_import(fx, add_download(fx, series, "Anime.Three", "nzo_three", three));
	assert_import(fx, import_id, "imported");
	placed_files = videos_in(dir);
	g_assert_cmpstr(placed_files, ==, "[KumoSubs] Harbour Lights - 03 [WEB 1080p].mkv");
	file = qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);

	/* Its name says the episode it is on. */
	g_assert_true(axis_tv_list_misplaced(fx->tv, series, 0, &list, NULL, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(list->len, ==, 0);
	g_clear_pointer(&list, g_ptr_array_unref);

	/* TheTVDB moves the number 3 to S01E04. */
	exec(fx, "UPDATE series_episode SET absolute_number = NULL WHERE id = %" G_GINT64_FORMAT, e3);
	exec(fx, "UPDATE series_episode SET absolute_number = 3 WHERE id = %" G_GINT64_FORMAT, e4);

	/* Not marked: its name is not read by its number, and it is not listed. */
	exec(fx, "UPDATE series SET kind = 'standard' WHERE id = %" G_GINT64_FORMAT, series);
	g_assert_true(axis_tv_list_misplaced(fx->tv, series, 0, &list, NULL, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(list->len, ==, 0);
	g_clear_pointer(&list, g_ptr_array_unref);
	exec(fx, "UPDATE series SET kind = 'anime' WHERE id = %" G_GINT64_FORMAT, series);

	/* Listed, apart (an import placed it), and not moved by itself. */
	g_assert_true(axis_tv_list_misplaced(fx->tv, series, 0, &list, NULL, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(list->len, ==, 1);
	m = g_ptr_array_index(list, 0);
	g_assert_cmpint(m->file_id, ==, file);
	g_assert_cmpint(m->season, ==, 1);
	g_assert_cmpint(m->number, ==, 3);
	g_assert_cmpint(m->name_season, ==, 1);
	g_assert_cmpint(m->name_number, ==, 4);
	g_assert_cmpint(m->to_episode_id, ==, e4);
	g_assert_true(m->earlier);
	g_assert_true(m->by_import);
	g_clear_pointer(&list, g_ptr_array_unref);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, e3, file);
	/* "Place all" never takes it. */
	g_assert_true(axis_tv_place_by_name(fx->tv, series, 0, NULL, "root", &placed, &changed, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(placed, ==, 0);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, e3, file);

	/* A person places that one file: only the link moves. */
	g_assert_true(axis_tv_list_misplaced(fx->tv, series, file, &list, NULL, &digest, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(list->len, ==, 1);
	g_assert_true(axis_tv_place_by_name(fx->tv, series, file, digest, "root", &placed, &changed, &error));
	g_assert_no_error(error);
	g_assert_false(changed);
	g_assert_cmpuint(placed, ==, 1);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT
		" AND file_id = %" G_GINT64_FORMAT, e4, file);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	g_clear_pointer(&placed_files, g_free);
	placed_files = videos_in(dir);
	g_assert_cmpstr(placed_files, ==, "[KumoSubs] Harbour Lights - 03 [WEB 1080p].mkv");
}

/* ── add-anime-support, slice A3: what a search asks, and batches ── */

#define AN_B_03_06   "[Tsuki] Harbour Lights - 03-06 [BluRay 1080p]"
#define AN_B_02_03   "[Tsuki] Harbour Lights - 02-03 [WEB 1080p]"
#define AN_B_BARE    "[Tsuki] Harbour Lights 01-02 [WEB 1080p]"
#define AN_B_05_07   "[Tsuki] Harbour Lights - 05-07 [WEB 1080p]"
#define AN_B_S2      "[Tsuki] Harbour Lights S2 - 01-02 [WEB 1080p]"
#define AN_05        "[Tsuki] Harbour Lights - 05 [WEB 1080p]"
#define AN_SECOND_02 "[Tsuki] Minato no Akari - 02 [WEB 1080p]"
#define ANIME_CATS   "&categories=5000&categories=5070"

/* The queries of the fake Prowlarr's searches from the @from-th on, one to a
 * line. */
static gchar *
prowlarr_queries(
	Fixture *fx,
	guint    from
){
	GString *all = g_string_new(NULL);
	guint n = axis_test_prowlarr_n_searches(fx->prowlarr);
	guint i;

	for (i = from; i < n; i++) {
		g_autofree gchar *query = axis_test_prowlarr_search_query(fx->prowlarr, i);

		g_string_append_printf(all, "%s%s", i > from ? "\n" : "", query != NULL ? query : "");
	}
	return g_string_free(all, FALSE);
}

static gchar *
latest_how(Fixture *fx)
{
	return q(fx, "SELECT coalesce(how, '') FROM series_search ORDER BY id DESC LIMIT 1");
}

/*
 * What a search asks an indexer (through Prowlarr).  A series that is not
 * marked as anime: the one request it always made, byte for byte, in TV alone,
 * and the search's record as it was.  Marked, its numbers usable: the same
 * request in TV and Anime, the words of its title and the absolute number, and
 * the same words under one more name when its details give a romanised one:
 * three requests at most.  An episode whose only release comes back for the
 * words is grabbed; a release two requests return is listed once; the
 * search's record names the requests.  Numbers that cannot be used: by season
 * and episode alone, and the record says why.  A season is also asked for by
 * the series' name, the very request a search of the whole series makes: the
 * second of the two is answered from what the layer kept.
 * Spec (indexers delta): The words; Found twice; No absolute number; A
 * standard series.  Spec (tv delta): Found by its number.
 */
static void
test_anime_asks(Fixture *fx, gconstpointer data)
{
	static const Rel none[] = { { "Nothing.Of.This.Series.S09E09.1080p.WEB.H264-GRP", 1500000000 } };
	static const Rel by_number[] = { { AN_02, 1500000000 } };
	static const Rel by_second[] = { { AN_SECOND_02, 1500000000 }, { AN_05, 1500000000 } };
	g_autofree gchar *asked = NULL;
	g_autofree gchar *how = NULL;
	g_autofree gchar *standard_how = NULL;
	g_autofree gchar *expected = NULL;
	gint64 series = add_series(fx);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 arrival = episode_id(fx, series, 1, 1);
	AxisAcquireSearchReport report;
	guint from;

	/* Not marked: the one request of any series, in TV, and nothing said of
	 * how it was asked beyond what was always said.  (Prowlarr is asked
	 * twice for that one request, as it always was: by the identifier, and
	 * by the title for its indexer that takes no identifier.) */
	set_releases(fx, none, G_N_ELEMENTS(none));
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_true(report.searched);
	asked = prowlarr_queries(fx, from);
	g_assert_cmpstr(asked, ==, "query=%7BTvdbId%3A360002%7D%7BSeason%3A1%7D%7BEpisode%3A2%7D&type=tvsearch&categories=5000"
		"&limit=1000\n"
		"query=Harbour%20Lights%20S01E02&type=search&categories=5000&indexerIds=5&limit=1000");
	g_clear_pointer(&asked, g_free);
	how = latest_how(fx);
	g_assert_true(g_str_has_prefix(how, "Prowlarr by "));
	g_assert_null(strstr(how, "Asked"));
	g_assert_null(strstr(how, "Anime"));
	standard_how = g_steal_pointer(&how);
	/* Its season and the whole series, as they were asked before. */
	set_releases(fx, none, G_N_ELEMENTS(none));
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	search(fx, series, AXIS_TV_SCOPE_SERIES, 0);
	asked = prowlarr_queries(fx, from);
	g_assert_cmpstr(asked, ==, "query=%7BTvdbId%3A360002%7D%7BSeason%3A1%7D&type=tvsearch&categories=5000&limit=1000\n"
		"query=Harbour%20Lights%20S01&type=search&categories=5000&indexerIds=5&limit=1000\n"
		"query=Harbour%20Lights&type=search&limit=1000");
	g_clear_pointer(&asked, g_free);

	/* What the indexer layer keeps of an answer is kept apart for the two:
	 * an episode asked for as an anime series' is not answered from what was
	 * kept of the same episode asked for as any series', and asked for as any
	 * series' again it is answered from that, with no request to the indexer
	 * (the key of a request that is not an anime series' is what it was). */
	set_releases(fx, none, G_N_ELEMENTS(none));
	search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	exec(fx, "UPDATE series SET kind = 'anime' WHERE id = %" G_GINT64_FORMAT, series);
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpuint(axis_test_prowlarr_n_searches(fx->prowlarr), ==, from + 2);
	exec(fx, "UPDATE series SET kind = 'standard' WHERE id = %" G_GINT64_FORMAT, series);
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpuint(axis_test_prowlarr_n_searches(fx->prowlarr), ==, from);

	/* Marked as anime, its numbers not usable (it does not follow TheTVDB's
	 * aired order): by season and episode alone, in TV and Anime, and the
	 * record says why no absolute number was asked for. */
	exec(fx, "UPDATE series SET kind = 'anime' WHERE id = %" G_GINT64_FORMAT, series);
	set_releases(fx, none, G_N_ELEMENTS(none));
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	asked = prowlarr_queries(fx, from);
	g_assert_cmpstr(asked, ==, "query=%7BTvdbId%3A360002%7D%7BSeason%3A1%7D%7BEpisode%3A2%7D&type=tvsearch" ANIME_CATS
		"&limit=1000\n"
		"query=Harbour%20Lights%20S01E02&type=search" ANIME_CATS "&indexerIds=5&limit=1000");
	g_clear_pointer(&asked, g_free);
	how = latest_how(fx);
	expected = g_strdup_printf("Asked by season 1 episode 2, in TV and Anime (not by an absolute number: the series does "
		"not follow TheTVDB's aired order, which is where they come from): %s", standard_how);
	g_assert_cmpstr(how, ==, expected);
	g_clear_pointer(&how, g_free);
	g_clear_pointer(&expected, g_free);

	/* Usable: the request of any series, and the words. */
	make_anime(fx, series);
	set_releases(fx, none, G_N_ELEMENTS(none));
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	asked = prowlarr_queries(fx, from);
	g_assert_cmpstr(asked, ==, "query=%7BTvdbId%3A360002%7D%7BSeason%3A1%7D%7BEpisode%3A2%7D&type=tvsearch" ANIME_CATS
		"&limit=1000\n"
		"query=Harbour%20Lights%20S01E02&type=search" ANIME_CATS "&indexerIds=5&limit=1000\n"
		"query=Harbour%20Lights%2002&type=search" ANIME_CATS "&limit=1000");
	g_clear_pointer(&asked, g_free);
	how = latest_how(fx);
	expected = g_strdup_printf("Asked by season 1 episode 2, in TV and Anime: %s. Asked by the words \"Harbour Lights "
		"02\", in TV and Anime: Prowlarr by the title and year: 1 release", standard_how);
	g_assert_cmpstr(how, ==, expected);
	g_clear_pointer(&how, g_free);
	g_clear_pointer(&expected, g_free);
	/* (Both requests returned the one release: it is listed once.) */
	assert_qf(fx, "1", "SELECT count(*) FROM series_candidate WHERE true" LATEST);
	assert_qf(fx, "1", "SELECT n_found FROM series_search ORDER BY id DESC LIMIT 1");

	/* A series whose numbers reach 100 is asked for with three digits. */
	exec(fx, "UPDATE series_episode SET absolute_number = 104 WHERE series_id = %" G_GINT64_FORMAT
		" AND season_number = 2 AND number = 4", series);
	set_releases(fx, none, G_N_ELEMENTS(none));
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	asked = prowlarr_queries(fx, from);
	assert_contains(asked, "\nquery=Harbour%20Lights%20002&type=search" ANIME_CATS "&limit=1000");
	g_clear_pointer(&asked, g_free);
	make_anime(fx, series);

	/* Found by its words: the request by the identifier returns nothing of
	 * the episode, and the search grabs what the words returned.  (Found by
	 * the words alone, with nothing else asked by words: /tv/anime/asks-native.)
	 * Spec: Found by its number. */
	set_releases_of(fx, "tvsearch", none, G_N_ELEMENTS(none));
	set_releases_of(fx, "search", by_number, G_N_ELEMENTS(by_number));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, AN_02 "|S01E02", "SELECT release_name || '|' || holds FROM series_grab ORDER BY id DESC LIMIT 1");
	assert_qf(fx, "t", "SELECT array_agg(episode_id) = ARRAY[%" G_GINT64_FORMAT "]::bigint[] FROM series_grab_episode"
		" WHERE open", low_tide);
	assert_qf(fx, "2", "SELECT n_found FROM series_search ORDER BY id DESC LIMIT 1");

	/* One more name, when the details give a romanised one: three requests
	 * of Axis's, and no more (the first is two at Prowlarr, as for any
	 * series).  A release under that name is this series' (the name is its
	 * original title), and one for another episode is not what was asked for,
	 * however it was found. */
	exec(fx, "UPDATE meta_title SET original_title = 'Minato no Akari' WHERE id = (SELECT title_id FROM series WHERE id = %"
		G_GINT64_FORMAT ")", series);
	set_releases_of(fx, "tvsearch", none, G_N_ELEMENTS(none));
	set_releases_of(fx, "search", by_second, G_N_ELEMENTS(by_second));
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, arrival, "list", "root", NULL, &report, NULL));
	g_assert_cmpuint(axis_test_prowlarr_n_searches(fx->prowlarr), ==, from + 4);
	asked = prowlarr_queries(fx, from);
	g_assert_cmpstr(asked, ==, "query=%7BTvdbId%3A360002%7D%7BSeason%3A1%7D%7BEpisode%3A1%7D&type=tvsearch" ANIME_CATS
		"&limit=1000\n"
		"query=Harbour%20Lights%20S01E01&type=search" ANIME_CATS "&indexerIds=5&limit=1000\n"
		"query=Harbour%20Lights%2001&type=search" ANIME_CATS "&limit=1000\n"
		"query=Minato%20no%20Akari%2001&type=search" ANIME_CATS "&limit=1000");
	g_clear_pointer(&asked, g_free);
	how = latest_how(fx);
	assert_contains(how, "Asked by the words \"Minato no Akari 01\", in TV and Anime: Prowlarr by the title and year");
	g_clear_pointer(&how, g_free);
	/* (The two word requests returned the same two releases: each once.) */
	assert_qf(fx, "3", "SELECT count(*) FROM series_candidate WHERE true" LATEST);
	assert_match(fx, AN_SECOND_02, "match", "it holds S01E02 (absolute 2 is S01E02 by TheTVDB)");
	assert_reason(fx, AN_SECOND_02, "other_episode");
	assert_match(fx, AN_05, "match", "it holds S02E01 (absolute 5 is S02E01 by TheTVDB)");
	assert_reason(fx, AN_05, "other_episode");

	/* A season: its own request, and the series' name in TV and Anime, which
	 * is how a batch is found.  A search of the whole series asks that very
	 * request, and is answered from what the layer kept: nothing more goes
	 * to the indexer. */
	set_releases(fx, none, G_N_ELEMENTS(none));
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	search(fx, series, AXIS_TV_SCOPE_SEASON, 2);
	asked = prowlarr_queries(fx, from);
	g_assert_cmpstr(asked, ==, "query=%7BTvdbId%3A360002%7D%7BSeason%3A2%7D&type=tvsearch" ANIME_CATS "&limit=1000\n"
		"query=Harbour%20Lights%20S02&type=search" ANIME_CATS "&indexerIds=5&limit=1000\n"
		"query=Harbour%20Lights&type=search" ANIME_CATS "&limit=1000");
	g_clear_pointer(&asked, g_free);
	how = latest_how(fx);
	assert_contains(how, "Asked by season 2, in TV and Anime: Prowlarr by ");
	assert_contains(how, ". Asked by the series' name, in TV and Anime, for batches: Prowlarr by the title and year");
	g_clear_pointer(&how, g_free);
	from = axis_test_prowlarr_n_searches(fx->prowlarr);
	search(fx, series, AXIS_TV_SCOPE_SERIES, 0);
	g_assert_cmpuint(axis_test_prowlarr_n_searches(fx->prowlarr), ==, from);
	how = latest_how(fx);
	assert_contains(how, "Asked by the series' name, in TV and Anime: Prowlarr by the title and year, from a search a "
		"moment ago");
	g_assert_cmpuint(axis_test_prowlarr_n_bad(fx->prowlarr), ==, 0);
}

/*
 * The same against a native Newznab indexer: a series that is not marked is
 * asked for by its identifier, season and number in the indexer's TV
 * categories, as it always was; marked as anime it is asked for in those and
 * in 5070, and by the words in the same categories.
 * Spec (indexers delta): A Newznab indexer; A standard series.
 */
static void
test_anime_asks_native(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *feed = NULL;
	g_autofree gchar *empty = NULL;
	g_autofree gchar *how = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *item = g_strdup("<item><title>" AN_02 "</title><guid>@ORIGIN@/details/a2</guid>"
		"<pubDate>Fri, 13 Nov 2026 10:00:00 +0000</pubDate>"
		"<enclosure url=\"@FILES@@BASE@/api?t=get&amp;id=nzb-a2&amp;apikey=@KEY@\" length=\"1500000000\""
		" type=\"application/x-nzb\"/><newznab:attr name=\"category\" value=\"5070\"/>"
		"<newznab:attr name=\"size\" value=\"1500000000\"/></item>");
	gint64 series = add_series(fx);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	AxisAcquireSearchReport report;
	guint searches;
	guint i;

	/* The indexer has the episode's release under its absolute number, and
	 * gives it for words only: by the identifier, season and number it has
	 * nothing. */
	feed = axis_test_newznab_feed(item, 0, 0, 0, 0);
	empty = axis_test_newznab_feed("", 0, 0, 0, 0);
	axis_test_newznab_set_search(fx->nzb, "search", feed);
	axis_test_newznab_set_search(fx->nzb, "tvsearch", empty);
	/* Not marked: one request, as it always was, and so nothing found. */
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	g_assert_cmpstr(report.outcome, ==, "nothing_found");
	g_assert_cmpuint(axis_test_newznab_n_searches(fx->nzb), ==, 1);
	first = axis_test_newznab_last_search(fx->nzb);
	g_assert_cmpstr(first, ==, "t=tvsearch&tvdbid=360002&season=1&ep=2&cat=5000&extended=1&limit=100&offset=0&apikey="
		NZB_KEY);
	g_clear_pointer(&first, g_free);
	g_assert_cmpuint(n_adds(fx), ==, 0);

	make_anime(fx, series);
	exec(fx, "UPDATE indexer_search SET expires_at = now() - interval '1 second'");
	searches = axis_test_newznab_n_searches(fx->nzb);
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, low_tide);
	/* Two requests where a series makes one. */
	g_assert_cmpuint(axis_test_newznab_n_searches(fx->nzb), ==, searches + 2);
	/* (Nothing before this asked by words, or in 5070.) */
	for (i = 0; i < axis_test_newznab_n_requests(fx->nzb); i++) {
		gchar *query = axis_test_newznab_query(fx->nzb, i);

		if (query != NULL && g_str_has_prefix(query, "t=tvsearch") && strstr(query, "5070") != NULL) {
			g_free(first);
			first = query;
		} else if (query != NULL && g_str_has_prefix(query, "t=search")) {
			g_free(second);
			second = query;
		} else {
			g_free(query);
		}
	}
	g_assert_cmpstr(first, ==, "t=tvsearch&tvdbid=360002&season=1&ep=2&cat=5000%2C5070&extended=1&limit=100&offset=0"
		"&apikey=" NZB_KEY);
	g_assert_cmpstr(second, ==, "t=search&q=Harbour%20Lights%2002&cat=5000%2C5070&extended=1&limit=100&offset=0&apikey="
		NZB_KEY);
	/* Found by its words alone, and grabbed for the episode.
	 * Spec (tv delta): Found by its number. */
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	assert_qf(fx, "1", "SELECT count(*) FROM series_candidate WHERE true" LATEST);
	assert_qf(fx, AN_02 "|S01E02", "SELECT release_name || '|' || holds FROM series_grab");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	how = latest_how(fx);
	assert_contains(how, "Asked by season 1 episode 2, in TV and Anime: NewsOwl by ");
	assert_contains(how, ": 0 releases. Asked by the words \"Harbour Lights 02\", in TV and Anime: NewsOwl by the title and "
		"year: 1 release");
	g_assert_cmpuint(axis_test_newznab_n_bad(fx->nzb), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_search WHERE coalesce(how, '') LIKE '%%" NZB_KEY "%%'");
}

/*
 * A batch: a release that holds a run of absolute numbers which is not whole
 * seasons is judged as exactly the episodes its numbers map to.  A season
 * search takes one that holds a wanted episode of the season, across two
 * seasons, and its grab claims those episodes by id; one that holds an episode
 * in flight, or one in the library that is not wanted, is not taken, and the
 * reason names the episode; one with a number on an episode that has not
 * aired is refused; what A2 left to a person (a range read only because it
 * follows the series' name) is listed and not grabbed; a season with a range
 * is refused.  At the import each file is placed by its own name on an
 * episode the grab claimed, in that episode's own season folder, by an
 * ordinary link (not by hand, not kept); a file whose name says nothing is
 * left.  The same releases for the same series not marked are refused as
 * they always were.
 * Spec (tv delta): A batch across seasons; A batch that holds an episode not
 * wanted; A number that does not map.
 */
static void
test_anime_batch(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ AN_B_03_06, 6000000000 }, { AN_B_BARE, 3000000000 }, { AN_B_05_07, 4500000000 }, { AN_B_S2, 3000000000 }
	};
	static const Rel after[] = { { AN_B_02_03, 3000000000 } };
	static const gchar *const files[] = {
		"[Tsuki] Harbour Lights - 03 [BluRay 1080p].mkv", "[Tsuki] Harbour Lights - 04 [BluRay 1080p].mkv",
		"[Tsuki] Harbour Lights - 06 [BluRay 1080p].mkv", NULL
	};
	g_autofree gchar *before = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *first_dir = season_dir(fx, 1);
	g_autofree gchar *second_dir = season_dir(fx, 2);
	g_autofree gchar *placed = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 e5 = episode_id(fx, series, 2, 1);
	gint64 e6 = episode_id(fx, series, 2, 2);
	gint64 import_id;
	gint64 grab;
	AxisAcquireSearchReport report;

	/* Not marked: none is this series' episodes, as before this slice. */
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_candidate WHERE match = 'match'" LATEST);
	before = q(fx, "SELECT string_agg(name || '=' || match || ':' || coalesce(match_text, ''), '|' ORDER BY name)"
		" FROM series_candidate WHERE true" LATEST);
	assert_contains(before, AN_B_03_06 "=none:it states only an absolute episode number (3), which is not matched to a "
		"season and an episode");

	/* Marked, its numbers usable. */
	make_anime(fx, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_match(fx, AN_B_03_06, "match", "it holds S01E03 to S02E02 (absolute 3 to 6 are S01E03 to S02E02 by TheTVDB): a "
		"batch of 4 episodes");
	assert_qf(fx, AN_B_03_06 "|S01E03-S02E02|season|1", "SELECT release_name || '|' || holds || '|' || scope || '|' ||"
		" season_number FROM series_grab");
	grab = qi(fx, "SELECT id FROM series_grab");
	/* Bound to exactly those four, by id; an ordinary grab, not one by force. */
	assert_qf(fx, "t", "SELECT array_agg(episode_id ORDER BY episode_id) = (SELECT array_agg(x ORDER BY x) FROM unnest("
		"ARRAY[%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT "]::bigint[]) x)"
		" FROM series_grab_episode WHERE grab_id = %" G_GINT64_FORMAT, e3, e4, e5, e6, grab);
	assert_qf(fx, "f", "SELECT bound FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE kind = 'changed' AND text = 'The release " AN_B_03_06
		" was matched by its absolute number: 3 to 6 are S01E03 to S02E02 by TheTVDB (TheTVDB''s numbering as of"
		" 2026-11-14). It is grabbed for S01E03-S02E02. It is a batch: each of its files is placed only on one of these"
		" episodes, by the number in the file''s own name.'");
	/* A range read only because it follows the series' name: listed with
	 * what it holds, a person's to grab (A2's rule, for a range as for one
	 * number). */
	assert_match(fx, AN_B_BARE, "match", "it holds S01E01 to S01E02 (absolute 1 to 2 are S01E01 to S01E02 by TheTVDB): a "
		"batch of 2 episodes");
	assert_reason(fx, AN_B_BARE, "bare_number");
	/* One number on an episode that has not aired refuses the whole batch. */
	assert_match(fx, AN_B_05_07, "none", "absolute 7 is S02E03, which has not aired");
	/* A season with a range is a group's season, as with one number. */
	assert_match(fx, AN_B_S2, "none", NULL);
	assert_ep(fx, series, 1, 3, AXIS_TV_DOWNLOADING, AN_B_03_06);
	assert_ep(fx, series, 2, 2, AXIS_TV_DOWNLOADING, AN_B_03_06);
	/* Nothing it does not hold is claimed. */
	assert_qf(fx, "4", "SELECT count(*) FROM series_grab_episode");
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE episode_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", episode_id(fx, series, 1, 1), episode_id(fx, series, 1, 2));

	/* While it is in flight, another batch that holds one of its episodes is
	 * not taken, and says which. */
	set_releases(fx, after, G_N_ELEMENTS(after));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_reason(fx, AN_B_02_03, "in_flight");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '" AN_B_02_03
		"' AND r->>'c' = 'in_flight'" LATEST);
	assert_contains(text, "It holds S01E03, whose grab is in flight.");

	/* It arrives with three files named by their numbers, and none for the
	 * fifth.  Each goes onto its own episode, in that episode's season folder.
	 * (With a file that does not say which episode it is, nothing is placed:
	 * /tv/anime/batch-files.) */
	ref = q(fx, "SELECT client_ref FROM download d JOIN series_grab g ON g.download_id = d.id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	write_download(fx, AN_B_03_06, files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 6000000000, "/data/downloads/" AN_B_03_06, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	import_id = qi(fx, "SELECT i.id FROM import i JOIN series_grab g ON g.download_id = i.download_id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e5);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e6);
	assert_qf(fx, "3", "SELECT count(*) FROM series_file_episode");
	placed = videos_in(first_dir);
	assert_contains(placed, "Harbour Lights (2024) - S01E03 - ");
	assert_contains(placed, "Harbour Lights (2024) - S01E04 - ");
	g_assert_null(strstr(placed, "S02E"));
	g_clear_pointer(&placed, g_free);
	placed = videos_in(second_dir);
	assert_contains(placed, "Harbour Lights (2024) - S02E02 - ");
	g_assert_null(strstr(placed, "S01E"));
	g_assert_null(strstr(placed, "S02E01"));
	/* An import's own links: not made by hand, not kept, so each is upgraded
	 * by the ordinary rules. */
	assert_qf(fx, "0", "SELECT count(*) FROM series_file WHERE kept OR hand_how IS NOT NULL");
	assert_qf(fx, "3", "SELECT count(*) FROM series_event WHERE kind = 'changed' AND text LIKE"
		" '%%Read by its absolute number: %% by TheTVDB (TheTVDB''s numbering as of 2026-11-14).'");
	g_clear_pointer(&text, g_free);
	/* The episode it was grabbed for and got no file for is not left looking
	 * as if it had one: the grab's record and the history say so, and no
	 * search grabs the same release again for it. */
	g_assert_cmpint(state_of(fx, series, 2, 1, NULL), !=, AXIS_TV_IN_LIBRARY);
	assert_qf(fx, "imported|Imported, with no file for: S02E01", "SELECT close_reason || '|' || close_text FROM"
		" series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE text LIKE 'The download of " AN_B_03_06 " was imported,"
		" and S02E01, which it was grabbed for, got no file from it%%'");
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, e5);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_reason(fx, AN_B_03_06, "had_before");
	/* add-attention-notices, N2: counted on its search as a person's to grab. */
	assert_qf(fx, "t", "SELECT n_person_only >= 1 FROM series_search ORDER BY id DESC LIMIT 1");

	/* A batch that holds an episode in the library that is not wanted (S01E03
	 * has its file now, at the profile's cutoff) is not taken, though it also
	 * holds one that is wanted, and the reason names the episode.
	 * Spec: A batch that holds an episode not wanted. */
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	assert_ep(fx, series, 1, 3, AXIS_TV_IN_LIBRARY, NULL);
	assert_ep(fx, series, 1, 2, AXIS_TV_WANTED, NULL);
	set_releases(fx, after, G_N_ELEMENTS(after));
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_match(fx, AN_B_02_03, "match", "it holds S01E02 to S01E03 (absolute 2 to 3 are S01E02 to S01E03 by TheTVDB): a "
		"batch of 2 episodes");
	assert_reason(fx, AN_B_02_03, "holds_unwanted");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '" AN_B_02_03
		"' AND r->>'c' = 'holds_unwanted'" LATEST);
	assert_contains(text, "It holds S01E03, which is monitored and not wanted");

	/* Unmarked again: the answers it had before it was ever marked. */
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");
	exec(fx, "UPDATE series SET kind = 'standard' WHERE id = %" G_GINT64_FORMAT, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "list", "root", NULL, &report, NULL));
	again = q(fx, "SELECT string_agg(name || '=' || match || ':' || coalesce(match_text, ''), '|' ORDER BY name)"
		" FROM series_candidate WHERE true" LATEST);
	g_assert_cmpstr(again, ==, before);
}

#define BF_UNCLAIMED "[Tsuki] Harbour Lights - 03-04 [WEB 1080p]"
#define BF_MIXED     "[KumoSubs] Harbour Lights - 03-04 [WEB 1080p]"
#define BF_WITHIN    "[NekoFansub] Harbour Lights - 03-04 [WEB 1080p]"
#define BF_ORDINARY  "Harbour.Lights.S01E01.1080p.WEB.H264-GRP"
#define BF_STRAY     "[Hikari-Raws] Harbour Lights - 05-06 [WEB 1080p]"
#define BF_SHORT     "[Tsuki] Harbour Lights - 05-06 [BluRay 1080p]"
#define BF_FIRST     "[Tsuki] Harbour Lights - 01-02 [WEB 1080p]"

/*
 * The review of slice A3: the files of a download that was grabbed by
 * absolute numbers.
 *
 * The blocker: such a grab claims the episodes its numbers map to, and a file
 * of it that states a season and an episode the grab never claimed was placed
 * on that episode all the same (the claim was checked only for a file read by
 * an absolute number).  Now a file outside the claim is not placed, however
 * its name states its episode, and none of the download's files is: the lot
 * waits for a person.  A file that states a season and an episode the grab
 * did claim is placed.  A grab that was not made by absolute numbers imports
 * as it always did.
 *
 * And a download that cannot account for every episode it was grabbed for
 * while one of its files does not say which episode it is places nothing (so
 * that it is not "imported" with a hole, removed, and the same release grabbed
 * again); one that simply lacks a file is imported, its history says which
 * episode got nothing, and no search grabs that release again for the hole.
 */
static void
test_anime_batch_files(Fixture *fx, gconstpointer data)
{
	static const gchar *const unclaimed_files[] = {
		"Harbour.Lights.S02E01.1080p.WEB.H264-GRP.mkv", "Harbour.Lights.S02E02.1080p.WEB.H264-GRP.mkv", NULL
	};
	static const gchar *const mixed_files[] = {
		"[KumoSubs] Harbour Lights - 03 [WEB 1080p].mkv", "Harbour.Lights.S02E01.1080p.WEB.H264-GRP.mkv", NULL
	};
	static const gchar *const within_files[] = {
		"[NekoFansub] Harbour Lights - 03 [WEB 1080p].mkv", "Harbour.Lights.S01E04.1080p.WEB.H264-GRP.mkv", NULL
	};
	static const gchar *const ordinary_files[] = {
		"Harbour.Lights.S01E01.1080p.WEB.H264-GRP.mkv", "Harbour.Lights.S01E02.1080p.WEB.H264-GRP.mkv", NULL
	};
	static const gchar *const stray_files[] = { "[Hikari-Raws] Harbour Lights - 05 [WEB 1080p].mkv", "06.mkv", NULL };
	static const gchar *const short_files[] = { "[Tsuki] Harbour Lights - 05 [BluRay 1080p].mkv", NULL };
	static const Rel again[] = { { BF_SHORT, 3000000000 } };
	static const Rel of_first[] = { { BF_FIRST, 3000000000 } };
	g_autofree gchar *three_four = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *five_six = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 e5 = episode_id(fx, series, 2, 1);
	gint64 e6 = episode_id(fx, series, 2, 2);
	gint64 import_id;
	AxisAcquireSearchReport report;

	three_four = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e3, e4);
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", e1);
	five_six = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e5, e6);
	make_anime(fx, series);

	/* A batch fits a season search only when it holds a wanted episode of
	 * that season: one of S01E01 and S01E02 is no answer to a search of
	 * season 2, and is one to a search of season 1. */
	set_releases(fx, of_first, G_N_ELEMENTS(of_first));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 2, "list", "root", NULL, &report, NULL));
	assert_match(fx, BF_FIRST, "match", "it holds S01E01 to S01E02");
	assert_reason(fx, BF_FIRST, "not_season");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '" BF_FIRST
		"' AND r->>'c' = 'not_season'" LATEST);
	assert_contains(text, "nothing it holds of season 2 is wanted");
	g_clear_pointer(&text, g_free);
	set_releases(fx, of_first, G_N_ELEMENTS(of_first));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "list", "root", NULL, &report, NULL));
	assert_qf(fx, "t", "SELECT accepted FROM series_candidate WHERE name = '" BF_FIRST "'" LATEST);

	/* Grabbed for S01E03 and S01E04 by their absolute numbers; its files say
	 * S02E01 and S02E02, which are wanted and were never claimed. */
	write_download(fx, BF_UNCLAIMED, unclaimed_files);
	import_id = request_import(fx, add_download(fx, series, BF_UNCLAIMED, "nzo_unclaimed", three_four));
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file");
	text = file_reason(fx, import_id, "S02E01");
	assert_contains(text, "it holds S02E01, and this download was grabbed by absolute numbers for other episodes");
	assert_contains(text, "Assign it by hand");
	g_clear_pointer(&text, g_free);
	/* The grab keeps its episodes: nothing lets them be grabbed again. */
	assert_qf(fx, "1", "SELECT count(*) FROM series_grab WHERE closed_at IS NULL");
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");

	/* One file inside the claim and one outside: neither is placed. */
	write_download(fx, BF_MIXED, mixed_files);
	import_id = request_import(fx, add_download(fx, series, BF_MIXED, "nzo_mixed", three_four));
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode");
	text = file_reason(fx, import_id, "- 03");
	assert_contains(text, "its name gives S01E03 by its absolute number (3 is S01E03 by TheTVDB), but another file of "
		"this download");
	assert_contains(text, "gives S02E01, which this download was not grabbed for");
	g_clear_pointer(&text, g_free);
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");

	/* A file that states a season and an episode the grab did claim is placed
	 * with the one named by its number. */
	write_download(fx, BF_WITHIN, within_files);
	import_id = request_import(fx, add_download(fx, series, BF_WITHIN, "nzo_within", three_four));
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode");
	assert_qf(fx, "0", "SELECT count(*) FROM series_event WHERE text LIKE '%%got no file%%'");

	/* A grab that was not made by absolute numbers, of the same series: a
	 * second file that holds another wanted episode is placed, as it always
	 * was. */
	write_download(fx, BF_ORDINARY, ordinary_files);
	import_id = request_import(fx, add_download(fx, series, BF_ORDINARY, "nzo_ordinary", one));
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e1);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e2);

	/* Grabbed for S02E01 and S02E02; one file says which it is, and one says
	 * nothing: the names do not account for both episodes, so nothing is
	 * placed and the import waits for a person, with the grab still open. */
	write_download(fx, BF_STRAY, stray_files);
	import_id = request_import(fx, add_download(fx, series, BF_STRAY, "nzo_stray", five_six));
	assert_import(fx, import_id, "blocked/nothing_wanted");
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", e5, e6);
	text = file_reason(fx, import_id, "- 05");
	assert_contains(text, "another file of this download, 06.mkv, does not say which episode it is");
	assert_contains(text, "1 of the 2 episodes");
	g_clear_pointer(&text, g_free);
	assert_qf(fx, "1", "SELECT count(*) FROM series_grab WHERE closed_at IS NULL");
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed' WHERE closed_at IS NULL");

	/* Grabbed for both, and it holds one file: that one is placed, the
	 * history says which episode got nothing, and no search grabs the same
	 * release again for it. */
	write_download(fx, BF_SHORT, short_files);
	import_id = request_import(fx, add_download(fx, series, BF_SHORT, "nzo_short", five_six));
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e5);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e6);
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE text LIKE 'The download of " BF_SHORT " was imported, and"
		" S02E02, which it was grabbed for, got no file from it%%'");
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	set_releases(fx, again, G_N_ELEMENTS(again));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, e6);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_match(fx, BF_SHORT, "match", NULL);
	assert_reason(fx, BF_SHORT, "had_before");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '" BF_SHORT
		"' AND r->>'c' = 'had_before'" LATEST);
	assert_contains(text, "was downloaded before and S02E02 got no file from it");
}

/* ── A download no grab follows ─────────────────────────────────── */

#define STRAY_E01 ARRIVAL_WEBDL
#define STRAY_E02 "Harbour.Lights.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb"

/* The release named @name, listed by a manual search of @scope and @item. */
static gint64
listed_candidate(
	Fixture     *fx,
	gint64       series,
	AxisTvScope  scope,
	gint64       item,
	const gchar *name
){
	AxisAcquireSearchReport report;
	g_autoptr(GError) error = NULL;

	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, scope, item, "list", "root", NULL, &report, &error));
	g_assert_no_error(error);
	return qi(fx, "SELECT id FROM series_candidate WHERE name = '%s' ORDER BY id DESC LIMIT 1", name);
}

/*
 * Spec (tv): "A download that no grab follows stops a replace", as it does for
 * a film: another download of the series still at a client, which no grab
 * follows, is named, and nothing is ended.  A season pack's one download is
 * followed by its one grab, however many episodes it serves: it is no stray.
 */
static void
test_replace_stray(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ STRAY_E01, 1500000000 },
		{ STRAY_E02, 1500000000 },
		{ PACK_S01, 12000000000 }
	};
	g_autoptr(AxisAcquireHandPreview) preview = NULL;
	g_autoptr(AxisAcquireHandPreview) alone = NULL;
	g_autoptr(GError) error = NULL;
	AxisAcquireHandTicks none = { FALSE, FALSE, NULL, NULL };
	AxisAcquireHandTicks ticks;
	AxisAcquireReplaceTicks swap;
	AxisAcquireHandGrabbed grabbed;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	const AxisAcquireStanding *standing;
	gint64 series = add_series(fx);
	gint64 e01 = episode_id(fx, series, 1, 1);
	gint64 e02 = episode_id(fx, series, 1, 2);
	gint64 first;
	gint64 pack;
	gint64 other;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	first = listed_candidate(fx, series, AXIS_TV_SCOPE_EPISODE, e01, STRAY_E01);
	pack = listed_candidate(fx, series, AXIS_TV_SCOPE_SEASON, 1, PACK_S01);
	other = listed_candidate(fx, series, AXIS_TV_SCOPE_EPISODE, e02, STRAY_E02);
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, first, &none, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	/* Its grab is closed with nothing left to remove, as far as Axis knows,
	 * while its download is at the client still; then the pack is grabbed. */
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'given_up', removal = 'done'");
	exec(fx, "UPDATE series_grab_episode SET open = false");
	exec(fx, "UPDATE download SET state = 'failed'");
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, pack, &none, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	assert_qf(fx, "4", "SELECT count(*) FROM series_grab_episode WHERE open");

	/* The pack alone serves four episodes and is one download: no stray.  It
	 * is offered the replace as before. */
	exec(fx, "UPDATE download SET state = 'downloading' WHERE release_name = '" PACK_S01 "'");
	g_assert_true(axis_tv_hand_preview(fx->tv, series, other, &alone, &error));
	g_assert_no_error(error);
	g_assert_true(alone->in_flight);
	g_assert_true(alone->replaceable);
	g_assert_nonnull(alone->replace_digest);

	/* The first download is at its client still: no replace is offered. */
	exec(fx, "UPDATE download SET state = 'downloading' WHERE release_name = '" STRAY_E01 "'");
	g_assert_true(axis_tv_hand_preview(fx->tv, series, other, &preview, &error));
	g_assert_no_error(error);
	g_assert_true(preview->in_flight);
	g_assert_false(preview->replaceable);
	g_assert_null(preview->replace_digest);
	assert_contains(preview->refused, PACK_S01 " is downloading");
	assert_contains(preview->refused, "another download of the series is still at a download client (" STRAY_E01);
	assert_contains(preview->refused, "Remove it on the Downloads page first");
	g_assert_true(preview->standing_downloads);
	g_assert_cmpuint(preview->standing->len, ==, 1);
	standing = g_ptr_array_index(preview->standing, 0);

	/* A post that asks for the replace all the same: nothing is ended. */
	memset(&swap, 0, sizeof(swap));
	memset(&ticks, 0, sizeof(ticks));
	swap.grab_id = standing->grab_id;
	swap.ok = TRUE;
	swap.digest = "0123456789abcdef0123456789abcdef";
	ticks.in_flight = &swap;
	g_assert_false(axis_tv_grab_by_hand(fx->tv, series, other, &ticks, "root", &grabbed, &result, &error));
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_CHANGED);
	assert_contains(error->message, "Nothing was ended and nothing was sent");
	g_clear_error(&error);
	assert_qf(fx, PACK_S01, "SELECT release_name FROM series_grab WHERE closed_at IS NULL");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
	g_assert_cmpuint(n_adds(fx), ==, 2);

	/* With the pack gone too, the first download is all that is left: it
	 * stops a grab of the series, and the page says so. */
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'given_up', removal = 'done'"
		" WHERE closed_at IS NULL");
	exec(fx, "UPDATE series_grab_episode SET open = false");
	exec(fx, "UPDATE download SET state = 'failed' WHERE release_name = '" PACK_S01 "'");
	g_clear_pointer(&preview, axis_acquire_hand_preview_free);
	g_assert_true(axis_tv_hand_preview(fx->tv, series, other, &preview, &error));
	g_assert_no_error(error);
	g_assert_true(preview->in_flight);
	g_assert_false(preview->replaceable);
	assert_contains(preview->refused, "A download of the series is still at a download client (" STRAY_E01);
	assert_contains(preview->refused, "Remove it on the Downloads page first");
	g_assert_false(axis_tv_grab_by_hand(fx->tv, series, other, &none, "root", &grabbed, &result, &error));
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_IN_FLIGHT);
	g_clear_error(&error);
	g_assert_cmpuint(n_adds(fx), ==, 2);
}

/*
 * A series removed while a download of it was live and added again has a
 * download at its client that no grab follows: the claim refuses every grab
 * of the series, so the scheduler and the search's load step leave it alone
 * (and its page says why), rather than ask the indexers in vain at every run.
 */
static void
test_stray_download_not_searched(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { STRAY_E01, 1500000000 }, { STRAY_E02, 1500000000 } };
	AxisAcquireSearchReport found;
	g_autoptr(AxisTvSeries) shown = NULL;
	g_autoptr(GError) error = NULL;
	AxisTvScheduleReport report;
	gint64 series = add_series(fx);
	gint64 e01 = episode_id(fx, series, 1, 1);
	gint64 e02 = episode_id(fx, series, 1, 2);
	guint searches;

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	found = search(fx, series, AXIS_TV_SCOPE_EPISODE, e01);
	g_assert_cmpstr(found.outcome, ==, "grabbed");
	/* The series is removed and added again: the grab goes, the download stays. */
	exec(fx, "DELETE FROM series_grab");
	exec(fx, "UPDATE series_episode SET next_search_at = NULL, last_search_at = NULL");
	assert_qf(fx, "1", "SELECT count(*) FROM download WHERE state IN ('sending', 'queued', 'downloading', 'paused')");

	report = schedule(fx);
	g_assert_cmpuint(report.queued, ==, 0);
	g_assert_cmpuint(report.due, ==, 0);
	/* A search that is queued anyway (before the grab went) asks nobody. */
	searches = axis_test_prowlarr_n_searches(fx->prowlarr);
	found = search(fx, series, AXIS_TV_SCOPE_EPISODE, e02);
	g_assert_cmpstr(found.skipped, ==, "a download of it that no grab follows is still at its download client");
	g_assert_cmpuint(axis_test_prowlarr_n_searches(fx->prowlarr), ==, searches);
	/* The page says why (its notice reads this count). */
	g_assert_true(axis_tv_get(fx->tv, series, &shown, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(shown->other_live, ==, 1);

	/* The download is gone from its client: searched again. */
	exec(fx, "UPDATE download SET state = 'removed'");
	exec(fx, "UPDATE series_episode SET next_search_at = NULL, last_search_at = NULL");
	report = schedule(fx);
	g_assert_cmpuint(report.queued, >, 0);
}

static void
hook_episode_file(
	gint64   series_id,
	gpointer data
){
	files_on(data, series_id, "e.season_number = 1 AND e.number = 1");
}

/* A file that arrived while the indexers were asked is not grabbed over. */
static void
test_file_arrives_during_search(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { STRAY_E01, 1500000000 } };
	AxisAcquireSearchReport found;
	gint64 series = add_series(fx);
	gint64 e01 = episode_id(fx, series, 1, 1);

	set_releases(fx, rels, G_N_ELEMENTS(rels));
	axis_tv_set_claim_hook(fx->tv, hook_episode_file, fx);
	found = search(fx, series, AXIS_TV_SCOPE_EPISODE, e01);
	axis_tv_set_claim_hook(fx->tv, NULL, NULL);
	g_assert_cmpstr(found.outcome, ==, "in_flight");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");
	assert_qf(fx, "t", "SELECT next_search_at > now() FROM series_episode WHERE id = %" G_GINT64_FORMAT, e01);
}

/* ── A file that holds another episode (hunt-disk-safety, finding 1) ─ */

#define DOUBLE_FILE "Harbour Lights (2024) - S01E01-E02 [WEB-DL 1080p].mkv"

/*
 * Spec (import, An import never retires a file that holds another episode;
 * tv, No search seeks to replace a file that holds another episode): the
 * library has one file for S01E01 and S01E02, below the cutoff.  A search of
 * S01E01 does not take a release of S01E01 alone for it.  An import of such
 * a release (grabbed before, or by a person) places the new file and leaves
 * the double file where it is, linked to both episodes, and says so: S01E02
 * keeps its only file.
 */
static void
test_import_keeps_double(Fixture *fx, gconstpointer data)
{
	static const gchar *const better[] = { "Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND.mkv", NULL };
	static const Rel arrival_better[] = { { BETTER_ARRIVAL, 1500000000 } };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *double_path = g_build_filename(dir, DOUBLE_FILE, NULL);
	g_autofree gchar *pair = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *placed = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	gint64 low_tide = episode_id(fx, series, 1, 2);
	gint64 twin;
	gint64 import_id;
	guint64 twin_inode;

	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", arrival, low_tide);
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", arrival);
	twin = linked_file(fx, series, DOUBLE_FILE, 128 * 1024, 1, "webdl_1080p", pair);
	twin_inode = inode_at(double_path);
	assert_ep(fx, series, 1, 1, AXIS_TV_UPGRADE_WANTED, NULL);

	/* The search: a release of S01E01 alone is not sought to replace it. */
	set_releases(fx, arrival_better, G_N_ELEMENTS(arrival_better));
	search(fx, series, AXIS_TV_SCOPE_EPISODE, arrival);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, BETTER_ARRIVAL, "also_holds");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
		BETTER_ARRIVAL "' AND r->>'c' = 'also_holds' ORDER BY c.id DESC LIMIT 1");
	g_assert_nonnull(text);
	assert_contains(text, "also holds S01E02");
	g_clear_pointer(&text, g_free);

	/* The import of S01E01 alone: the new file is placed, and the double
	 * file stays, the very file, linked to both episodes. */
	write_download(fx, BETTER_ARRIVAL, better);
	import_id = request_import(fx, add_download(fx, series, BETTER_ARRIVAL, "nzo_better", one));
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E01 - Arrival [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		DOUBLE_FILE);
	g_assert_cmpuint(inode_at(double_path), ==, twin_inode);
	assert_qf(fx, "present", "SELECT state FROM library_file WHERE id = %" G_GINT64_FORMAT, twin);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, twin, low_tide);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, twin, arrival);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	/* Said, in the Duplicates page's words. */
	text = q(fx, "SELECT coalesce(reason_text, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_contains(text, "it also holds S01E02");
	assert_contains(text, "Duplicates page");
	/* S01E02 has its file still; S01E01 has both, and the Duplicates page
	 * holds the double file as S01E02's only one. */
	assert_ep(fx, series, 1, 2, AXIS_TV_UPGRADE_WANTED, NULL);
	{
		g_autoptr(AxisImportDupGroup) group = NULL;
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, arrival, &group, &error));
		g_assert_no_error(error);
		g_assert_nonnull(group);
		g_assert_nonnull(strstr(dup_file_of(group, twin)->also, "It also holds S01E02"));
		g_assert_nonnull(dup_file_of(group, twin)->held);
	}
}

/*
 * Spec (import, A run taken up again retires only what its decision named;
 * hunt-disk-safety, finding 2), for a series: an import whose episode file
 * was published (rounds 0, 2) or linked (rounds 1, 3, 4) by a run that then
 * stopped is taken up again.  Meanwhile a person linked another file to the
 * episode (rounds 0, 1), the old file it was to replace became kept by hand
 * (round 3), or the import was decided before Axis recorded what it replaces
 * (round 4).  None of those is retired: each stays, the very file, linked,
 * and the import says why.  Round 2 is the control: the old file the
 * decision named is retired as before.
 */
static void
test_import_resume_retires_what_was_decided(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *step;
		gboolean     old_before;
		const gchar *said;	/* NULL: the old file is retired */
	} rounds[] = {
		{ "published", FALSE, "after this import was decided" },
		{ "linked", FALSE, "after this import was decided" },
		{ "published", TRUE, NULL },
		{ "linked", TRUE, "is kept by hand now" },
		{ "linked", TRUE, "decided by an earlier version of Axis" }
	};
	static const gchar *const files[] = { ARRIVAL_FILE, NULL };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *series_dir = g_build_filename(fx->shows, SERIES_FOLDER, NULL);
	g_autofree gchar *placed = g_build_filename(dir, "Harbour Lights (2024) - S01E01 - Arrival [WEB-DL 1080p][EAC3 5.1]"
		"[x264]-NTb.mkv", NULL);
	g_autofree gchar *old_path = g_build_filename(dir, "Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *recycled = g_build_filename(fx->disk, ".axis-recycle", "series", SERIES_FOLDER, "Season 01",
		"Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", NULL);
	gint64 series = add_series(fx);
	gint64 arrival = episode_id(fx, series, 1, 1);
	g_autofree gchar *one = g_strdup_printf("{%" G_GINT64_FORMAT "}", arrival);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rounds); i++) {
		g_autofree gchar *release = g_strdup_printf("Harbour.Lights.S01E01.WEB-DL.Resume%u", i);
		g_autofree gchar *ref = g_strdup_printf("nzo_resume%u", i);
		g_autofree gchar *text = NULL;
		gint64 old = 0;
		gint64 import_id;
		guint64 old_ino;

		g_test_message("round %u: stopped at %s", i, rounds[i].step);
		if (rounds[i].old_before)
			old = linked_file(fx, series, "Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", 64 * 1024, 7,
				"webdl_720p", one);
		write_download(fx, release, files);
		import_id = request_import(fx, add_download(fx, series, release, ref, one));
		hook_set(fx, rounds[i].step, NULL, AXIS_IMPORT_HOOK_CRASH, 1);
		g_free(run_import_failing(fx, import_id));
		hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
		g_assert_true(g_file_test(placed, G_FILE_TEST_IS_REGULAR));
		/* Meanwhile. */
		if (!rounds[i].old_before)
			old = linked_file(fx, series, "Harbour Lights (2024) - S01E01 [WEB-DL 720p].mkv", 64 * 1024, 7,
				"webdl_720p", one);
		if (i == 0 || i == 1)
			exec(fx, "UPDATE series_file SET hand_how = 'linked', hand_by = 'root', hand_at = now() WHERE file_id = %"
				G_GINT64_FORMAT, old);
		if (i == 3)
			exec(fx, "UPDATE series_file SET kept = true, hand_how = 'linked', hand_by = 'root', hand_at = now()"
				" WHERE file_id = %" G_GINT64_FORMAT, old);
		if (i == 4)
			exec(fx, "UPDATE import_file SET replaces = NULL WHERE import_id = %" G_GINT64_FORMAT, import_id);
		old_ino = inode_at(old_path);

		assert_import(fx, import_id, "imported");
		g_assert_true(g_file_test(placed, G_FILE_TEST_IS_REGULAR));
		text = q(fx, "SELECT coalesce(reason_text, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
		if (rounds[i].said == NULL) {
			/* What the decision named is retired, as before. */
			g_assert_false(g_file_test(old_path, G_FILE_TEST_EXISTS));
			g_assert_cmpuint(inode_at(recycled), ==, old_ino);
			assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT
				" AND state = 'kept'", import_id);
			assert_qf(fx, "0", "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT, old);
			g_assert_cmpint(g_unlink(recycled), ==, 0);
		} else {
			/* Where it was, the very file, linked to the episode. */
			g_assert_cmpuint(inode_at(old_path), ==, old_ino);
			assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
				" AND episode_id = %" G_GINT64_FORMAT, old, arrival);
			assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
			assert_contains(text, rounds[i].said);
			assert_contains(text, "Duplicates page");
			g_assert_cmpint(g_unlink(old_path), ==, 0);
		}
		g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
		/* For the next round: the library as it was. */
		g_assert_cmpint(g_unlink(placed), ==, 0);
		g_assert_cmpint(g_rmdir(dir), ==, 0);
		g_assert_cmpint(g_rmdir(series_dir), ==, 0);
		exec(fx, "DELETE FROM import_recycle");
		exec(fx, "DELETE FROM series_file");
		exec(fx, "DELETE FROM library_file WHERE root_id = %" G_GINT64_FORMAT, fx->root_id);
	}
}

/*
 * Spec (import, A duplicate being converted is not removed; hunt-disk-safety,
 * finding 3): S01E03 has two files, and a conversion of the one ticked is
 * being placed.  Its removal is refused, saying why, and nothing moves; once
 * the conversion has ended, the same removal goes through.
 */
static void
test_duplicates_converting(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *refusal = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *poor_path = g_build_filename(dir, "Harbour Lights (2024) - S01E03 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *three = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 files[2] = { 0, 0 };
	gint64 good;
	gint64 poor;
	gint64 conversion;

	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", e3);
	good = linked_file(fx, series, "Harbour Lights (2024) - S01E03 [WEB-DL 1080p].mkv", 128 * 1024, 2, "webdl_1080p",
		three);
	poor = linked_file(fx, series, "Harbour Lights (2024) - S01E03 [WEB-DL 720p].mkv", 64 * 1024, 3, "webdl_720p", three);
	conversion = qi(fx, "INSERT INTO conversion (file_id, volume_id, root_id, root_path, rel_path, new_rel_path,"
		" container, revision_id, outcome, state, step, requested_by, verdict, src_size, src_mtime_sec, src_mtime_nsec,"
		" src_ctime_sec, src_ctime_nsec, src_inode, src_nlink) SELECT f.id, f.volume_id, f.root_id, 'series',"
		" f.rel_path, regexp_replace(f.rel_path, '\\.mkv$', '.mp4'), 'mp4',"
		" (SELECT current_revision_id FROM conversion_profile ORDER BY id LIMIT 1), 'replace', 'placing', 'published',"
		" 'root', 'safe', f.size, f.mtime_sec, f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 1 FROM library_file f"
		" WHERE f.id = %" G_GINT64_FORMAT " RETURNING id", poor);
	files[0] = poor;
	g_assert_cmpint(dup_remove(fx, series, e3, files, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
	g_assert_nonnull(refusal);
	assert_contains(refusal, "a conversion of it is under way");
	g_clear_pointer(&refusal, g_free);
	g_assert_true(g_file_test(poor_path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import_recycle"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3), ==, 2);

	/* Ended: removed as any duplicate. */
	exec(fx, "UPDATE conversion SET state = 'failed', step = NULL WHERE id = %" G_GINT64_FORMAT, conversion);
	g_assert_cmpint(dup_remove(fx, series, e3, files, &refusal), ==, AXIS_IMPORT_DUP_DONE);
	g_assert_null(refusal);
	g_assert_false(g_file_test(poor_path, G_FILE_TEST_EXISTS));
	g_assert_cmpint(qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3), ==, good);
}

/*
 * Spec (import, An import never retires a file that holds another episode):
 * the library has one file for S01E03 and S01E04, and an import places a
 * file for each.  While the file of S01E04 cannot be placed, the double file
 * stays (S01E04 would be left with nothing); once it is, the double file is
 * retired into the recycle folder, the very file.
 */
static void
test_import_double_waits_for_all(Fixture *fx, gconstpointer data)
{
	static const gchar *const both[] = {
		"Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-DEMAND.mkv", NULL
	};
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *double_path = g_build_filename(dir, "Harbour Lights (2024) - S01E03-E04 [WEB-DL 1080p].mkv", NULL);
	g_autofree gchar *recycled = g_build_filename(fx->disk, ".axis-recycle", "series", SERIES_FOLDER, "Season 01",
		"Harbour Lights (2024) - S01E03-E04 [WEB-DL 1080p].mkv", NULL);
	g_autofree gchar *pair = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 twin;
	gint64 import_id;
	guint64 twin_inode;

	pair = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", e3, e4);
	twin = linked_file(fx, series, "Harbour Lights (2024) - S01E03-E04 [WEB-DL 1080p].mkv", 128 * 1024, 1,
		"webdl_1080p", pair);
	twin_inode = inode_at(double_path);
	write_download(fx, "Harbour.Lights.S01E03-E04.1080p.BluRay.x264-DEMAND", both);
	import_id = request_import(fx, add_download(fx, series, "Harbour.Lights.S01E03-E04.1080p.BluRay.x264-DEMAND",
		"nzo_both", pair));

	/* S01E04's file cannot be placed: S01E03's is, and the double file
	 * stays, linked to both. */
	hook_set(fx, "temp", "S01E04", AXIS_IMPORT_HOOK_FAIL, 1);
	assert_import(fx, import_id, "waiting/place_failed");
	g_assert_cmpuint(inode_at(double_path), ==, twin_inode);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT, twin);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);

	/* Placed: the double file goes into the recycle folder. */
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	assert_import(fx, import_id, "imported");
	g_assert_false(g_file_test(double_path, G_FILE_TEST_EXISTS));
	g_assert_cmpuint(inode_at(recycled), ==, twin_inode);
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT " AND state = 'kept'",
		import_id);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT, twin);
	assert_ep(fx, series, 1, 3, AXIS_TV_IN_LIBRARY, NULL);
	assert_ep(fx, series, 1, 4, AXIS_TV_IN_LIBRARY, NULL);
	text = q(fx, "SELECT coalesce(reason_text, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_assert_null(strstr(text, "stays"));
}

/* ── One click for a missing episode (grab-fills-missing-episode) ─── */

#define FILL_DOUBLE "Harbour.Lights.S01E03E04.720p.WEB-DL.DDP5.1.H.264-FILL"
#define FILL_KEPT   "Harbour Lights - S01E04 - High Water (2) WEBDL-1080p.mkv"
#define FILL_KEPT_3 "Harbour Lights - S01E03 - High Water (1) WEBDL-1080p.mkv"
#define FILL_PACK   "Harbour.Lights.S01.1080p.BluRay.x264-FILL"

/* The link of @file as bringing a series over from Sonarr makes it: kept, as
 * a run records it since 2026-11-21. */
static void
mark_brought_kept(
	Fixture *fx,
	gint64   file
){
	exec(fx, "UPDATE series_file sf SET hand_how = 'brought', hand_by = 'root', hand_at = now(), kept = true,"
		" kept_how = 'brought', read_source = (SELECT s.episode_source FROM series s WHERE s.id = sf.series_id)"
		" WHERE sf.file_id = %" G_GINT64_FORMAT, file);
}

/* The download of the grab @grab completes at its client holding @files,
 * and the follow-up opens its import; the import's id. */
static gint64
complete_grab(
	Fixture            *fx,
	gint64              grab,
	const gchar        *release,
	const gchar *const *files
){
	g_autofree gchar *ref = q(fx, "SELECT client_ref FROM download d JOIN series_grab g ON g.download_id = d.id"
		" WHERE g.id = %" G_GINT64_FORMAT, grab);
	g_autofree gchar *path = g_strdup_printf("/data/downloads/%s", release);

	write_download(fx, release, files);
	axis_test_download_fake_set(fx->fake, ref, "completed", 1500000000, path, NULL);
	poll(fx);
	g_assert_cmpuint(follow(fx).imports, ==, 1);
	return qi(fx, "SELECT i.id FROM import i JOIN series_grab g ON g.download_id = i.download_id WHERE g.id = %"
		G_GINT64_FORMAT, grab);
}

/*
 * The owner's case (grab-fills-missing-episode).  Better releases is
 * "Never", S01E04's file was brought over from Sonarr, S01E03 has no file,
 * and the only release is the double episode S01E03E04.
 *  - No search takes it by itself, a scheduled one included: only a person.
 *  - Grab it anyway takes it for S01E03 and replaces nothing: the grab
 *    records that S01E04's file stays, and says so in the history.
 *  - Its import places the new file on both episodes and keeps the old one:
 *    the very file, where it was, linked to S01E04 and brought over still,
 *    nothing in the recycle folder; the import ends imported and says that
 *    S01E04 has two files now and where they are dealt with.
 *  - The Duplicates page lists S01E04 with both, and holds the new file, the
 *    only file of S01E03: it is not offered, and a post to remove it is
 *    refused.
 */
static void
test_anyway_fills_missing(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { FILL_DOUBLE, 1500000000 } };
	static const gchar *const files[] = { FILL_DOUBLE ".mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *kept_path = g_build_filename(dir, FILL_KEPT, NULL);
	g_autofree gchar *four = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 kept;
	gint64 placed;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;
	guint64 kept_inode;
	AxisAcquireSearchReport report;

	g_assert_true(axis_settings_set(fx->settings, "quality.upgrades", "never", &error));
	g_assert_no_error(error);
	four = g_strdup_printf("{%" G_GINT64_FORMAT "}", e4);
	kept = linked_file(fx, series, FILL_KEPT, 64 * 1024, 21, "webdl_1080p", four);
	mark_brought_kept(fx, kept);
	kept_inode = inode_at(kept_path);

	/* Scenario: No search takes it by itself. */
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, e3, "scheduled", NULL, NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_true(report.searched);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, FILL_DOUBLE, "upgrades_never");
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, e3);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");

	/* Scenario: Grab it anyway takes it for the missing episode. */
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" FILL_DOUBLE "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	g_assert_cmpint(grab, >, 0);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	expected = g_strdup_printf("anyway|[{\"keep\": %" G_GINT64_FORMAT "}]", kept);
	assert_qf(fx, expected, "SELECT set_aside || '|' || replaces_files::text FROM series_grab WHERE id = %"
		G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "It is taken for S01E03, and nothing is replaced: S01E04 keeps its file, and will then have "
		"two files if one file of the release holds both.");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT text FROM series_event WHERE kind = 'grabbed' AND grab_id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "S01E04 keeps its file");
	g_clear_pointer(&text, g_free);
	assert_ep(fx, series, 1, 3, AXIS_TV_DOWNLOADING, FILL_DOUBLE);

	/* Scenario: The import places the file and keeps the old one. */
	import_id = complete_grab(fx, grab, FILL_DOUBLE, files);
	assert_import(fx, import_id, "imported");
	placed = qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	g_assert_cmpint(placed, !=, kept);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, placed, e4);
	/* The old file: the very file, where it was, linked as it was. */
	g_assert_cmpuint(inode_at(kept_path), ==, kept_inode);
	assert_qf(fx, "present|true|brought", "SELECT lf.state || '|' || sf.kept::text || '|' || sf.kept_how"
		" FROM library_file lf JOIN series_file sf ON sf.file_id = lf.id WHERE lf.id = %" G_GINT64_FORMAT, kept);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, kept, e4);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
	assert_qf(fx, "false", "SELECT upgrade::text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_ep(fx, series, 1, 3, AXIS_TV_IN_LIBRARY, NULL);
	assert_ep(fx, series, 1, 4, AXIS_TV_IN_LIBRARY, NULL);
	/* Said: on the file, in the import and in the series' history. */
	text = q(fx, "SELECT reasons::text FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND accepted",
		import_id);
	assert_contains(text, "S01E04 keeps its file too, which this file does not replace: it has two files then.");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT coalesce(reason_text, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_contains(text, "S01E04 keeps its file beside the new one, as the grab said when it took this release for "
		"the episodes that had none: its file was not replaced, so it has two files now. The Duplicates page lists "
		"both");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT text FROM series_event WHERE kind = 'imported' AND series_id = %" G_GINT64_FORMAT
		" ORDER BY id DESC LIMIT 1", series);
	assert_contains(text, "S01E04 keeps its file beside the new one");
	g_clear_pointer(&text, g_free);

	/* Scenario: The Duplicates page cannot remove the new file while it is
	 * S01E03's only one. */
	{
		g_autoptr(AxisImportDupGroup) group = NULL;
		g_autofree gchar *refusal = NULL;
		g_autofree gchar *listed = dup_groups(fx);
		gint64 remove[2] = { 0, 0 };

		g_assert_cmpstr(listed, ==, "Harbour Lights (2024) S01E04:2");
		g_assert_true(axis_import_duplicates_review(fx->import, AXIS_TV_MODULE_ID, series, e4, &group, &error));
		g_assert_no_error(error);
		g_assert_nonnull(group);
		g_assert_null(group->busy);
		g_assert_cmpstr(dup_file_of(group, placed)->held, ==, "it is the only file of S01E03 that is on a disk Axis "
			"can read now");
		g_assert_cmpint(dup_file_of(group, placed)->advice, ==, AXIS_IMPORT_DUP_STAYS);
		g_assert_false(dup_file_of(group, placed)->ticked);
		g_assert_nonnull(strstr(dup_file_of(group, placed)->also, "It also holds S01E03"));
		g_assert_false(dup_file_of(group, kept)->ticked);
		remove[0] = placed;
		g_assert_cmpint(dup_remove(fx, series, e4, remove, &refusal), ==, AXIS_IMPORT_DUP_REFUSED);
		g_assert_nonnull(strstr(refusal, "cannot be removed here: it is the only file of S01E03"));
		assert_qf(fx, "present", "SELECT state FROM library_file WHERE id = %" G_GINT64_FORMAT, placed);
		assert_qf(fx, "0", "SELECT count(*) FROM import_recycle");
	}
}

/*
 * A release that fills nothing new (grab-fills-missing-episode): S01E03 and
 * S01E04 both have a file brought over.  Grab it anyway is refused with its
 * sentence, sends nothing and records no grab.
 */
static void
test_anyway_fills_nothing(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { FILL_DOUBLE, 1500000000 } };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *three = NULL;
	g_autofree gchar *four = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 candidate;
	gint64 grab = 0;

	three = g_strdup_printf("{%" G_GINT64_FORMAT "}", e3);
	four = g_strdup_printf("{%" G_GINT64_FORMAT "}", e4);
	mark_brought_kept(fx, linked_file(fx, series, FILL_KEPT_3, 64 * 1024, 22, "webdl_1080p", three));
	mark_brought_kept(fx, linked_file(fx, series, FILL_KEPT, 64 * 1024, 23, "webdl_1080p", four));
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	search(fx, series, AXIS_TV_SCOPE_EPISODE, e3);
	assert_reason(fx, FILL_DOUBLE, "kept_by_hand");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" FILL_DOUBLE "' ORDER BY id DESC LIMIT 1");
	g_assert_false(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "brought over from Sonarr");
	assert_contains(error->message, "so no single click replaces it. Use Manual search: it asks you to confirm "
		"replacing that file. Nothing was sent");
	g_clear_error(&error);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");
}

/*
 * A season pack that fills some missing episodes and holds others whose
 * files are brought over (grab-fills-missing-episode): S01E01 and S01E02
 * brought over, S01E03 and S01E04 missing.  Grab it anyway takes it for the
 * missing ones and records that both files stay.  Its download holds S01E01
 * alone, S01E02E03 and S01E04: S01E01's file is left in the download (it
 * would only be a second copy), S01E02E03 is placed beside S01E02's file,
 * and S01E04 is placed; nothing is retired and the import ends imported,
 * though "import anyway" was chosen.
 */
static void
test_anyway_pack(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { FILL_PACK, 12000000000 } };
	static const gchar *const files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-FILL.mkv", "Harbour.Lights.S01E02E03.1080p.BluRay.x264-FILL.mkv",
		"Harbour.Lights.S01E04.1080p.BluRay.x264-FILL.mkv", NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	gint64 series = add_series(fx);
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 old1;
	gint64 old2;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;

	fills_off(fx);
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", e1);
	two = g_strdup_printf("{%" G_GINT64_FORMAT "}", e2);
	old1 = linked_file(fx, series, SONARR_E01, 64 * 1024, 31, "webdl_1080p", one);
	old2 = linked_file(fx, series, SONARR_E02, 64 * 1024, 32, "webdl_1080p", two);
	mark_brought_kept(fx, old1);
	mark_brought_kept(fx, old2);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, FILL_PACK, "kept_by_hand");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" FILL_PACK "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	expected = g_strdup_printf("[{\"keep\": %" G_GINT64_FORMAT "}, {\"keep\": %" G_GINT64_FORMAT "}]", MIN(old1, old2),
		MAX(old1, old2));
	assert_qf(fx, expected, "SELECT jsonb_agg(x ORDER BY (x->>'keep')::bigint)::text FROM series_grab g,"
		" jsonb_array_elements(g.replaces_files) x WHERE g.id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "It is taken for S01E03 and S01E04, and nothing is replaced: S01E01 and S01E02 keep their "
		"files.");
	g_clear_pointer(&text, g_free);

	import_id = complete_grab(fx, grab, FILL_PACK, files);
	/* As if a person had chosen "import anyway", every objection it may
	 * override: it reaches no file the grab recorded as staying. */
	exec(fx, "UPDATE import SET override_codes = '{kept_by_hand,not_upgrade,quality,runtime}' WHERE id = %"
		G_GINT64_FORMAT, import_id);
	assert_import(fx, import_id, "imported");
	/* S01E01's file of the pack stays in the download, with its reason. */
	text = q(fx, "SELECT coalesce(accepted::text, '-') || ' ' || reasons::text FROM import_file WHERE import_id = %"
		G_GINT64_FORMAT " AND path LIKE '%%S01E01.%%'", import_id);
	g_assert_true(g_str_has_prefix(text, "false "));
	assert_contains(text, "it holds S01E01, and that episode has a file already: this download was grabbed with one "
		"click for the episodes that had no file, and it replaces nothing, so a file that holds only episodes that "
		"have files is not placed");
	g_clear_pointer(&text, g_free);
	/* The new files: S01E02E03 on both, S01E04 on its own; the old ones where
	 * they were, linked, kept; nothing retired. */
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e2);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e1);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode a JOIN series_file_episode b ON b.file_id = a.file_id"
		" WHERE a.episode_id = %" G_GINT64_FORMAT " AND b.episode_id = %" G_GINT64_FORMAT, e2, e3);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file sf JOIN library_file lf ON lf.id = sf.file_id"
		" WHERE lf.state = 'present' AND sf.kept AND sf.kept_how = 'brought'");
	{
		g_autofree gchar *p1 = g_build_filename(dir, SONARR_E01, NULL);
		g_autofree gchar *p2 = g_build_filename(dir, SONARR_E02, NULL);

		g_assert_true(g_file_test(p1, G_FILE_TEST_IS_REGULAR));
		g_assert_true(g_file_test(p2, G_FILE_TEST_IS_REGULAR));
	}
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	text = q(fx, "SELECT coalesce(reason_text, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_contains(text, "S01E02 keeps its file beside the new one");
	g_assert_null(strstr(text, "S01E01 keeps its file beside"));
	g_clear_pointer(&text, g_free);
	assert_qf(fx, "imported", "SELECT close_reason FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
}

/*
 * Better releases at "As each quality profile says", and a file that no
 * mark protects (grab-fills-missing-episode): nothing changes.  The double
 * episode over S01E04's WEB-DL 720p file and the missing S01E03, a remux the
 * series' profile does not allow, is left by the search; Grab it anyway
 * takes it with nothing recorded to stay, and its import replaces the old
 * file through the recycle folder, as before.
 */
#define FILL_REMUX "Harbour.Lights.S01E03E04.1080p.BluRay.REMUX.AVC.DTS-HD.MA.5.1-FILL"

static void
test_anyway_profile_unchanged(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { FILL_REMUX, 6000000000 } };
	static const gchar *const files[] = { FILL_REMUX ".mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *old_path = g_build_filename(dir, "Harbour Lights (2024) - S01E04 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *four = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 old;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;

	four = g_strdup_printf("{%" G_GINT64_FORMAT "}", e4);
	old = linked_file(fx, series, "Harbour Lights (2024) - S01E04 [WEB-DL 720p].mkv", 64 * 1024, 41, "webdl_720p",
		four);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	search(fx, series, AXIS_TV_SCOPE_EPISODE, e3);
	/* The search leaves it: only the click takes it. */
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, FILL_REMUX, "not_allowed");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" FILL_REMUX "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_qf(fx, "anyway|[]", "SELECT set_aside || '|' || replaces_files::text FROM series_grab WHERE id = %"
		G_GINT64_FORMAT, grab);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab WHERE id = %" G_GINT64_FORMAT " AND why LIKE '%%nothing is"
		" replaced%%'", grab);
	import_id = complete_grab(fx, grab, FILL_REMUX, files);
	assert_import(fx, import_id, "imported");
	g_assert_false(g_file_test(old_path, G_FILE_TEST_EXISTS));
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT " AND state = 'kept'",
		import_id);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT, old);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
}

/*
 * A release a search accepted, taken with Grab after a file it holds became
 * kept by hand (grab-fills-missing-episode): the click takes it for the
 * missing S01E03 with the profile kept, records that S01E04's file stays,
 * and its import places the new file beside that file.
 */
static void
test_anyway_accepted_then_kept(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { "Harbour.Lights.S01E03E04.1080p.WEB-DL.DDP5.1.H.264-FILL", 3000000000 } };
	static const gchar *const files[] = { "Harbour.Lights.S01E03E04.1080p.WEB-DL.DDP5.1.H.264-FILL.mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *old_path = g_build_filename(dir, "Harbour Lights (2024) - S01E04 [WEB-DL 720p].mkv", NULL);
	g_autofree gchar *four = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 old;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;
	AxisAcquireSearchReport report;

	four = g_strdup_printf("{%" G_GINT64_FORMAT "}", e4);
	old = linked_file(fx, series, "Harbour Lights (2024) - S01E04 [WEB-DL 720p].mkv", 64 * 1024, 51, "webdl_720p",
		four);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, e3, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name LIKE '%%-FILL' AND accepted ORDER BY id DESC"
		" LIMIT 1");
	g_assert_cmpint(candidate, >, 0);
	exec(fx, "UPDATE series_file SET hand_how = 'linked', hand_by = 'root', hand_at = now(), kept = true"
		" WHERE file_id = %" G_GINT64_FORMAT, old);
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	expected = g_strdup_printf("-|[{\"keep\": %" G_GINT64_FORMAT "}]", old);
	assert_qf(fx, expected, "SELECT coalesce(set_aside, '-') || '|' || replaces_files::text FROM series_grab"
		" WHERE id = %" G_GINT64_FORMAT, grab);
	import_id = complete_grab(fx, grab, "Harbour.Lights.S01E03E04.1080p.WEB-DL.DDP5.1.H.264-FILL", files);
	assert_import(fx, import_id, "imported");
	g_assert_true(g_file_test(old_path, G_FILE_TEST_IS_REGULAR));
	/* The old file: by its id, still S01E04's, still kept by hand. */
	assert_qf(fx, "present|true|linked", "SELECT lf.state || '|' || sf.kept::text || '|' || sf.hand_how"
		" FROM library_file lf JOIN series_file sf ON sf.file_id = lf.id WHERE lf.id = %" G_GINT64_FORMAT, old);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, old, e4);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	text = q(fx, "SELECT coalesce(reason_text, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_contains(text, "S01E04 keeps its file beside the new one");
}

/*
 * More files than one click looks at (grab-fills-missing-episode): Better
 * releases is "Never", S01E03 has no file and S01E04 has 201.  The grab
 * reads 200 of them and cannot record the rest as staying, so Grab it anyway
 * is refused with its sentence, sends nothing and records no grab.  With
 * 200, every one is read: taken, each recorded as staying.
 */
static void
test_anyway_more_files(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { FILL_DOUBLE, 1500000000 } };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *four = NULL;
	gint64 series = add_series(fx);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 first;
	gint64 candidate;
	gint64 grab = 0;

	g_assert_true(axis_settings_set(fx->settings, "quality.upgrades", "never", &error));
	g_assert_no_error(error);
	four = g_strdup_printf("{%" G_GINT64_FORMAT "}", e4);
	first = linked_file(fx, series, FILL_KEPT, 64 * 1024, 61, "webdl_1080p", four);
	/* 200 more of S01E04's files, as rows only: a grab reads no disk. */
	exec(fx, "WITH f AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation) SELECT root_id, volume_id, 'made-up/' || n || '.mkv', 'video',"
		" 1000, 1, 0, 1, 0, 800000 + n, 1, false, false, false, 1, 1, 1 FROM library_file, generate_series(1, 200) n"
		" WHERE id = %" G_GINT64_FORMAT " RETURNING id),"
		" s AS (INSERT INTO series_file (file_id, series_id, quality) SELECT id, %" G_GINT64_FORMAT ", 'webdl_1080p'"
		" FROM f RETURNING file_id)"
		" INSERT INTO series_file_episode (file_id, episode_id) SELECT file_id, %" G_GINT64_FORMAT " FROM s", first,
		series, e4);
	assert_qf(fx, "201", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	search(fx, series, AXIS_TV_SCOPE_EPISODE, e3);
	assert_reason(fx, FILL_DOUBLE, "upgrades_never");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" FILL_DOUBLE "' ORDER BY id DESC LIMIT 1");
	g_assert_false(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "What it holds has more than 200 files in the library, more than one click looks "
		"at, so no single click takes it. Use Manual search: Grab this one shows what it replaces. Nothing was sent");
	g_clear_error(&error);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab");

	/* One fewer: all read, and taken. */
	exec(fx, "DELETE FROM series_file WHERE file_id = (SELECT max(file_id) FROM series_file_episode"
		" WHERE episode_id = %" G_GINT64_FORMAT ")", e4);
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_qf(fx, "200|200", "SELECT jsonb_array_length(replaces_files) || '|' || (SELECT count(*) FROM"
		" jsonb_array_elements(replaces_files) x WHERE x ? 'keep') FROM series_grab WHERE id = %" G_GINT64_FORMAT,
		grab);
}

/*
 * A file that arrives between the grab and its import
 * (grab-fills-missing-episode): Better releases is "Never", S01E01's file
 * was brought over, S01E02 to S01E04 are missing, and Grab it anyway takes
 * the season pack, recording that S01E01's file stays.  Before the download
 * completes, S01E02 gets a file no mark protects (a scan, or an import by
 * hand).  The grab replaces nothing at all: that file stays too, the pack's
 * S01E02 is left in the download like its S01E01, and only S01E03 and S01E04
 * are placed.
 */
static void
test_anyway_file_arrives(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { FILL_PACK, 12000000000 } };
	static const gchar *const files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-FILL.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-FILL.mkv",
		"Harbour.Lights.S01E03.1080p.BluRay.x264-FILL.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-FILL.mkv", NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *arrived_path = g_build_filename(dir, SONARR_E02, NULL);
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	gint64 series = add_series(fx);
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 old1;
	gint64 arrived;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;

	fills_off(fx);
	g_assert_true(axis_settings_set(fx->settings, "quality.upgrades", "never", &error));
	g_assert_no_error(error);
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", e1);
	two = g_strdup_printf("{%" G_GINT64_FORMAT "}", e2);
	old1 = linked_file(fx, series, SONARR_E01, 64 * 1024, 71, "webdl_1080p", one);
	mark_brought_kept(fx, old1);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" FILL_PACK "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	expected = g_strdup_printf("[{\"keep\": %" G_GINT64_FORMAT "}]", old1);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);

	/* S01E02 gets a file after the grab: no mark, not recorded. */
	arrived = linked_file(fx, series, SONARR_E02, 64 * 1024, 72, "webdl_720p", two);
	import_id = complete_grab(fx, grab, FILL_PACK, files);
	exec(fx, "UPDATE import SET override_codes = '{kept_by_hand,not_upgrade,quality,runtime}' WHERE id = %"
		G_GINT64_FORMAT, import_id);
	assert_import(fx, import_id, "imported");
	/* The file that arrived: the very one, where it was, S01E02's alone. */
	g_assert_true(g_file_test(arrived_path, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "present", "SELECT state FROM library_file WHERE id = %" G_GINT64_FORMAT, arrived);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, arrived, e2);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e2);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e1);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	text = q(fx, "SELECT coalesce(accepted::text, '-') || ' ' || reasons::text FROM import_file WHERE import_id = %"
		G_GINT64_FORMAT " AND path LIKE '%%S01E02.%%'", import_id);
	g_assert_true(g_str_has_prefix(text, "false "));
	assert_contains(text, "it holds S01E02, and that episode has a file already");
}

/*
 * Better releases at "As each quality profile says", and a season pack over
 * S01E01's file brought over, S01E02's ordinary WEB-DL 720p file and the
 * missing S01E03 and S01E04 (grab-fills-missing-episode).  A one-click grab
 * that keeps a file replaces nothing at all, so its words name S01E02 too,
 * and its import keeps S01E02's file, though the profile would have replaced
 * it: the pack's S01E01 and S01E02 are left in the download.
 */
static void
test_anyway_profile_keeps_all(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { FILL_PACK, 12000000000 } };
	static const gchar *const files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-FILL.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-FILL.mkv",
		"Harbour.Lights.S01E03.1080p.BluRay.x264-FILL.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-FILL.mkv", NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *old2_path = g_build_filename(dir, SONARR_E02, NULL);
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	gint64 series = add_series(fx);
	gint64 e1 = episode_id(fx, series, 1, 1);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 old1;
	gint64 old2;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;

	fills_off(fx);
	one = g_strdup_printf("{%" G_GINT64_FORMAT "}", e1);
	two = g_strdup_printf("{%" G_GINT64_FORMAT "}", e2);
	old1 = linked_file(fx, series, SONARR_E01, 64 * 1024, 81, "webdl_1080p", one);
	old2 = linked_file(fx, series, SONARR_E02, 64 * 1024, 82, "webdl_720p", two);
	mark_brought_kept(fx, old1);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, FILL_PACK, "kept_by_hand");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" FILL_PACK "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	/* Recorded: the kept file.  Said: every file stays. */
	expected = g_strdup_printf("[{\"keep\": %" G_GINT64_FORMAT "}]", old1);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "It is taken for S01E03 and S01E04, and nothing is replaced: S01E01 and S01E02 keep their "
		"files.");
	g_clear_pointer(&text, g_free);

	import_id = complete_grab(fx, grab, FILL_PACK, files);
	assert_import(fx, import_id, "imported");
	/* S01E02's ordinary file: the very one, where it was, linked. */
	g_assert_true(g_file_test(old2_path, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "present", "SELECT state FROM library_file WHERE id = %" G_GINT64_FORMAT, old2);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, old2, e2);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e2);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "false", "SELECT upgrade::text FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	text = q(fx, "SELECT coalesce(accepted::text, '-') || ' ' || reasons::text FROM import_file WHERE import_id = %"
		G_GINT64_FORMAT " AND path LIKE '%%S01E02.%%'", import_id);
	g_assert_true(g_str_has_prefix(text, "false "));
	assert_contains(text, "it holds S01E02, and that episode has a file already");
}

/*
 * A file of the download that holds an episode the grab did not claim
 * (grab-fills-missing-episode): Better releases is "Never", S01E04's file
 * was brought over, S01E02 and S01E03 are missing, and Grab it anyway takes
 * the double episode S01E03E04, recording that S01E04's file stays.  The
 * download's file is named S01E02E03E04.  Even with "import anyway" chosen
 * for every objection, S01E04's file stays: the new file is placed beside
 * it, on all three episodes.
 */
static void
test_anyway_unclaimed_episode(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { FILL_DOUBLE, 1500000000 } };
	static const gchar *const files[] = { "Harbour.Lights.S01E02E03E04.720p.WEB-DL.DDP5.1.H.264-FILL.mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *kept_path = g_build_filename(dir, FILL_KEPT, NULL);
	g_autofree gchar *four = NULL;
	g_autofree gchar *expected = NULL;
	gint64 series = add_series(fx);
	gint64 e2 = episode_id(fx, series, 1, 2);
	gint64 e3 = episode_id(fx, series, 1, 3);
	gint64 e4 = episode_id(fx, series, 1, 4);
	gint64 kept;
	gint64 placed;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;

	g_assert_true(axis_settings_set(fx->settings, "quality.upgrades", "never", &error));
	g_assert_no_error(error);
	four = g_strdup_printf("{%" G_GINT64_FORMAT "}", e4);
	kept = linked_file(fx, series, FILL_KEPT, 64 * 1024, 91, "webdl_1080p", four);
	mark_brought_kept(fx, kept);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	search(fx, series, AXIS_TV_SCOPE_EPISODE, e3);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" FILL_DOUBLE "' ORDER BY id DESC LIMIT 1");
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	expected = g_strdup_printf("[{\"keep\": %" G_GINT64_FORMAT "}]", kept);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab_episode WHERE grab_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, grab, e2);

	import_id = complete_grab(fx, grab, FILL_DOUBLE, files);
	exec(fx, "UPDATE import SET override_codes = '{kept_by_hand,not_upgrade,quality,runtime}' WHERE id = %"
		G_GINT64_FORMAT, import_id);
	assert_import(fx, import_id, "imported");
	/* The kept file: the very one, where it was, linked and kept as it was. */
	g_assert_true(g_file_test(kept_path, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "present|true|brought", "SELECT lf.state || '|' || sf.kept::text || '|' || sf.kept_how"
		" FROM library_file lf JOIN series_file sf ON sf.file_id = lf.id WHERE lf.id = %" G_GINT64_FORMAT, kept);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT
		" AND episode_id = %" G_GINT64_FORMAT, kept, e4);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	/* The new file: on all three. */
	placed = qi(fx, "SELECT file_id FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e3);
	g_assert_cmpint(placed, !=, kept);
	assert_qf(fx, "3", "SELECT count(*) FROM series_file_episode WHERE file_id = %" G_GINT64_FORMAT, placed);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, e4);
}

/* What a one-click grab fills and keeps, in words: by season and number,
 * the first six named and the rest counted, under either setting.  Every
 * episode that has a file keeps it, protected or not: such a grab replaces
 * nothing at all. */
static void
test_keeps_words(void)
{
	g_autoptr(GPtrArray) held = g_ptr_array_new_with_free_func(g_free);
	g_autoptr(GPtrArray) pair = g_ptr_array_new();
	g_autofree gchar *text = NULL;
	AxisTvKeeps keeps;
	gint i;

	/* Twenty episodes, out of order: S01E01 to S01E08 kept by hand, S01E09
	 * with a file no mark protects, the rest without a file. */
	for (i = 20; i >= 1; i--) {
		AxisTvEpisode *e = g_new0(AxisTvEpisode, 1);

		e->season = 1;
		e->number = i;
		if (i <= 9)
			e->n_files = 1;
		if (i <= 8)
			e->kept_by = (gchar *)"root";
		g_ptr_array_add(held, e);
	}
	axis_tv_keeps_read(held, FALSE, &keeps);
	g_assert_cmpuint(keeps.n_kept, ==, 8);
	g_assert_cmpuint(keeps.n_files, ==, 9);
	g_assert_cmpuint(keeps.n_holes, ==, 11);
	g_assert_cmpstr(keeps.kept, ==, "S01E01, S01E02, S01E03, S01E04, S01E05, S01E06 and 2 more");
	g_assert_cmpstr(keeps.files, ==, "S01E01, S01E02, S01E03, S01E04, S01E05, S01E06 and 3 more");
	g_assert_cmpstr(keeps.holes, ==, "S01E10, S01E11, S01E12, S01E13, S01E14, S01E15 and 5 more");
	text = axis_tv_keeps_text(&keeps);
	assert_contains(text, "It is taken for S01E10, S01E11, S01E12, S01E13, S01E14, S01E15 and 5 more, and nothing is "
		"replaced: S01E01, S01E02, S01E03, S01E04, S01E05, S01E06 and 3 more keep their files.");
	g_clear_pointer(&text, g_free);
	axis_tv_keeps_clear(&keeps);
	/* Under never, the file no mark protects is kept too. */
	axis_tv_keeps_read(held, TRUE, &keeps);
	g_assert_cmpuint(keeps.n_kept, ==, 9);
	axis_tv_keeps_clear(&keeps);
	/* One of each: the double episode. */
	g_ptr_array_add(pair, g_ptr_array_index(held, 17));
	g_ptr_array_add(pair, g_ptr_array_index(held, 10));
	axis_tv_keeps_read(pair, FALSE, &keeps);
	text = axis_tv_keeps_text(&keeps);
	g_assert_cmpstr(text, ==, "It is taken for S01E10, and nothing is replaced: S01E03 keeps its file, and will then "
		"have two files if one file of the release holds both.");
	g_clear_pointer(&text, g_free);
	axis_tv_keeps_clear(&keeps);
	/* A file no mark protects beside a kept one: named too, since it stays. */
	g_ptr_array_add(pair, g_ptr_array_index(held, 11));
	axis_tv_keeps_read(pair, FALSE, &keeps);
	text = axis_tv_keeps_text(&keeps);
	g_assert_cmpstr(text, ==, "It is taken for S01E10, and nothing is replaced: S01E03 and S01E09 keep their files. "
		"Each will then have two files where one file of the release holds it with an episode that has none; a file "
		"of the release that holds only such episodes is left in the download.");
	g_clear_pointer(&text, g_free);
	axis_tv_keeps_clear(&keeps);
	/* Without the kept one, the profile decides: no sentence. */
	g_ptr_array_remove_index(pair, 0);
	axis_tv_keeps_read(pair, FALSE, &keeps);
	g_assert_null(axis_tv_keeps_text(&keeps));
	g_assert_cmpuint(keeps.n_files, ==, 1);
	axis_tv_keeps_clear(&keeps);
	/* Nothing kept: no sentence. */
	g_ptr_array_set_size(pair, 0);
	g_ptr_array_add(pair, g_ptr_array_index(held, 0));
	axis_tv_keeps_read(pair, FALSE, &keeps);
	g_assert_null(axis_tv_keeps_text(&keeps));
	g_assert_null(keeps.kept);
	axis_tv_keeps_clear(&keeps);
}

/* ── A season partly on disk: a pack fills it ───────────────────── */

/*
 * season-pack-fills-holes.  Season 1 as its data says once it has more
 * episodes than the fixture's four (made up as the rest), a week apart; a
 * season pack of it, and the files a search finds in that pack.
 */
#define GAPS_PACK "Harbour.Lights.S01.1080p.BluRay.x264-GAPS"

static const gchar *const gaps_titles[] = {
	"Arrival", "Low Tide", "High Water", "Undertow", "Fog Bank", "Lamplight", "Breakwater", "Last Light", "Slack Water",
	"Moorings"
};

static const gchar *const gaps_files[] = {
	"Harbour.Lights.S01E01.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-GAPS.mkv",
	"Harbour.Lights.S01E03.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-GAPS.mkv",
	"Harbour.Lights.S01E05.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E06.1080p.BluRay.x264-GAPS.mkv",
	"Harbour.Lights.S01E07.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E08.1080p.BluRay.x264-GAPS.mkv", NULL
};

/* The name of the file episode @number of season 1 has on disk. */
static gchar *
gaps_name(gint number)
{
	return g_strdup_printf("Harbour Lights - S01E%02d - %s WEBDL-1080p.mkv", number, gaps_titles[number - 1]);
}

/* The series with season 1 of @n episodes (at most ten), only season 1
 * followed, and episodes 1 to @with_files with a WEB-DL 1080p file each,
 * whose library file ids go to @files. */
static gint64
gaps_series(
	Fixture *fx,
	gint     n,
	gint     with_files,
	gint64  *files
){
	g_autoptr(GString) json = g_string_new("{\"number\": 1, \"name\": \"Season 1\", \"air_date\": \"2024-03-01\","
		" \"episodes\": [");
	g_autoptr(GDateTime) first = g_date_time_new_utc(2024, 3, 1, 0, 0, 0);
	g_autofree gchar *count = g_strdup_printf("%d", n);
	gint64 series;
	gint i;

	g_assert_cmpint(n, <=, (gint)G_N_ELEMENTS(gaps_titles));
	for (i = 1; i <= n; i++) {
		g_autoptr(GDateTime) day = g_date_time_add_days(first, 7 * (i - 1));
		g_autofree gchar *date = g_date_time_format(day, "%Y-%m-%d");

		g_string_append_printf(json, "%s{\"number\": %d, \"id\": \"%d\", \"absolute\": %d, \"name\": \"%s\","
			" \"air_date\": \"%s\"}", i > 1 ? ", " : "", i, 9150 + i, i, gaps_titles[i - 1], date);
	}
	g_string_append(json, "]}");
	set_route(fx, "/title/series/202/season/1", json->str);
	series = add_series(fx);
	assert_qf(fx, count, "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT
		" AND season_number = 1 AND gone_at IS NULL", series);
	exec(fx, "UPDATE series_episode SET monitored = false WHERE series_id = %" G_GINT64_FORMAT
		" AND season_number <> 1", series);
	for (i = 1; i <= with_files; i++) {
		g_autofree gchar *name = gaps_name(i);
		g_autofree gchar *ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, i));

		files[i - 1] = linked_file(fx, series, name, 64 * 1024, 40 + i, "webdl_1080p", ids);
	}
	return series;
}

/* What a fill's grab records: the episodes it fills, S01E@first to S01E@last
 * ({"fill": [ids]}), then the files that stay, {"keep": id} each, in order
 * of their ids (as @files are). */
static gchar *
gaps_keeps(
	Fixture      *fx,
	gint64        series,
	gint          first,
	gint          last,
	const gint64 *files,
	gint          n
){
	GString *out = g_string_new("[{\"fill\": [");
	gint i;

	for (i = first; i <= last; i++)
		g_string_append_printf(out, "%s%" G_GINT64_FORMAT, i > first ? ", " : "", episode_id(fx, series, 1, i));
	g_string_append(out, "]}");
	for (i = 0; i < n; i++)
		g_string_append_printf(out, ", {\"keep\": %" G_GINT64_FORMAT "}", files[i]);
	g_string_append_c(out, ']');
	return g_string_free(out, FALSE);
}

/* A search of season 1 as the scheduler's job runs it. */
static AxisAcquireSearchReport
scheduled_season(
	Fixture *fx,
	gint64   series
){
	AxisAcquireSearchReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "scheduled", NULL, NULL, &report,
		&error));
	g_assert_no_error(error);
	return report;
}

/* Nothing queued, and every episode due at once again. */
static void
gaps_afresh(Fixture *fx)
{
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	exec(fx, "UPDATE series_episode SET next_search_at = NULL, last_search_at = NULL");
}

/* What the series' profile, and Space saver, make of the releases of the
 * latest search of season 1: how many each accepts, and the reason of the
 * series' own. */
static guint
gaps_try(
	Fixture  *fx,
	gint64    series,
	gchar   **reason
){
	g_autoptr(AxisTvReleases) releases = NULL;
	g_autoptr(GPtrArray) tries = NULL;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GError) error = NULL;
	const AxisAcquireProfileTry *attempt;
	gint64 profile = qi(fx, "SELECT quality_profile_id FROM series WHERE id = %" G_GINT64_FORMAT, series);

	g_assert_true(axis_tv_get_releases(fx->tv, series, 0, 1, &releases, &error));
	g_assert_no_error(error);
	g_array_append_val(ids, profile);
	g_assert_true(axis_tv_try_profiles(fx->tv, series, releases->search->id, releases->candidates, ids, &tries,
		&error));
	g_assert_no_error(error);
	g_assert_cmpuint(tries->len, ==, 1);
	attempt = g_ptr_array_index(tries, 0);
	if (reason != NULL)
		*reason = g_strdup(attempt->reason);
	return attempt->n_accepted;
}

/*
 * Spec: A season search fills a season that is partly on disk, scenario
 * Missing episodes filled from a pack.  Season 1 has eight episodes, five
 * with a file; Better releases is never.  Three missing are 37 percent of
 * the season: below tv.pack_threshold (50), at least tv.pack_fill_threshold
 * (25).
 *  - The scheduler plans one search of the season, not three of episodes.
 *  - That search takes the season pack to fill the three, and its grab
 *    records the five files as staying; its reason and the series' history
 *    say what it fills and how many files it keeps.
 *  - The import places the three.  Each of the five keeps its very file,
 *    where it was (the same inode); the pack's copies of them are left in
 *    the download, each with its reason; nothing goes to the recycle
 *    folder, and the download is removed from its client.
 */
static void
test_fill_season(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	gint64 files[5];
	guint64 inodes[5];
	gint64 series;
	gint64 grab;
	gint64 import_id;
	AxisAcquireSearchReport report;
	gint i;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	for (i = 0; i < 5; i++) {
		g_autofree gchar *name = gaps_name(i + 1);
		g_autofree gchar *path = g_build_filename(dir, name, NULL);

		inodes[i] = inode_at(path);
	}

	/* The scheduler: one search of the season. */
	schedule(fx);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");

	/* Its job: the pack, to fill the three. */
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	assert_qf(fx, GAPS_PACK "|S01|season|false", "SELECT release_name || '|' || holds || '|' || scope || '|' ||"
		" manual::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	expected = gaps_keeps(fx, series, 6, 8, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "it is the whole of season 1; it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and "
		"nothing is replaced: 5 files are kept, those of S01E01, S01E02, S01E03, S01E04 and S01E05.");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'grabbed'", series);
	assert_contains(text, "Grabbed " GAPS_PACK);
	assert_contains(text, "it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced: 5 files are kept");
	g_clear_pointer(&text, g_free);
	assert_ep(fx, series, 1, 6, AXIS_TV_DOWNLOADING, GAPS_PACK);

	/* The import. */
	import_id = complete_grab(fx, grab, GAPS_PACK, gaps_files);
	assert_import(fx, import_id, "imported");
	for (i = 6; i <= 8; i++) {
		assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
			episode_id(fx, series, 1, i));
		assert_ep(fx, series, 1, i, AXIS_TV_IN_LIBRARY, NULL);
	}
	for (i = 1; i <= 5; i++) {
		g_autofree gchar *name = gaps_name(i);
		g_autofree gchar *path = g_build_filename(dir, name, NULL);
		g_autofree gchar *one = g_strdup_printf("%" G_GINT64_FORMAT, files[i - 1]);

		assert_qf(fx, one, "SELECT string_agg(file_id::text, ',') FROM series_file_episode WHERE episode_id = %"
			G_GINT64_FORMAT, episode_id(fx, series, 1, i));
		assert_qf(fx, "present", "SELECT state FROM library_file WHERE id = %" G_GINT64_FORMAT, files[i - 1]);
		g_assert_cmpuint(inode_at(path), ==, inodes[i - 1]);
		assert_ep(fx, series, 1, i, AXIS_TV_IN_LIBRARY, NULL);
	}
	assert_qf(fx, "8", "SELECT count(*) FROM series_file WHERE series_id = %" G_GINT64_FORMAT, series);
	/* The pack's copies of the five: left in the download, with the reason. */
	assert_qf(fx, "5", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND NOT accepted"
		" AND reasons::text LIKE '%%this download was taken by a search to fill a season for the episodes that had no"
		" file, and it replaces nothing%%'", import_id);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(count_hidden(fx->shows), ==, 0);
	/* Done with: closed as imported, and removed from its client. */
	assert_qf(fx, "imported|Imported into the library.", "SELECT close_reason || '|' || close_text FROM series_grab"
		" WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "done", "SELECT client_removal FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 1);
	/* And nothing of the season is searched for any more. */
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_null(queued);
}

/*
 * Spec: the same requirement, scenario One missing episode.  One hole of
 * four: the scheduler searches the episode by itself, and a season search
 * still refuses the pack for the files it holds.
 */
static void
test_fill_one_hole(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 8000000000 } };
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	gint64 files[3];
	gint64 series;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 4, 3, files);
	schedule(fx);
	queued = queued_searches(fx, series);
	expected = episode_key(fx, series, 1, 4);
	g_assert_cmpstr(queued, ==, expected);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "upgrades_never");
	g_assert_cmpuint(n_adds(fx), ==, 0);
}

/*
 * Spec: the same requirement, scenario A small share missing.  Two holes of
 * ten (20 percent): below 25 percent, each is searched by itself, and a
 * season search refuses the pack; at 20 percent (tv.pack_fill_threshold set
 * so) the season is sought whole and the pack taken to fill the two, eight
 * files kept.
 */
static void
test_fill_share(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 20000000000 } };
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	gint64 files[8];
	gint64 series;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	series = gaps_series(fx, 10, 8, files);
	schedule(fx);
	queued = queued_searches(fx, series);
	{
		g_autofree gchar *e9 = episode_key(fx, series, 1, 9);
		g_autofree gchar *e10 = episode_key(fx, series, 1, 10);

		expected = g_strdup_printf("%s,%s", e10, e9);
	}
	g_assert_cmpstr(queued, ==, expected);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "upgrades_never");
	g_assert_cmpuint(n_adds(fx), ==, 0);

	/* At 20 percent. */
	set(fx, AXIS_TV_SETTING_PACK_FILL, "20");
	gaps_afresh(fx);
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_clear_pointer(&expected, g_free);
	expected = gaps_keeps(fx, series, 9, 10, files, 8);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE closed_at IS NULL");
	text = q(fx, "SELECT why FROM series_grab WHERE closed_at IS NULL");
	assert_contains(text, "it is taken to fill 2 episodes with no file (S01E09 and S01E10), and nothing is replaced: 8 "
		"files are kept, those of S01E01, S01E02, S01E03, S01E04, S01E05, S01E06 and 2 more");
}

/*
 * Spec: the same requirement, scenario Fills turned off.  At 0 the
 * scheduler searches the three by themselves and a season search refuses the
 * pack, as before fills; which profile would take it says so too.  Set to 25
 * again, the same search's releases are taken by the series' profile, and
 * the season search takes the pack.
 */
static void
test_fill_off(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *reason = NULL;
	gint64 files[5];
	gint64 series;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	set(fx, AXIS_TV_SETTING_PACK_FILL, "0");
	series = gaps_series(fx, 8, 5, files);
	schedule(fx);
	queued = queued_searches(fx, series);
	{
		g_autofree gchar *e6 = episode_key(fx, series, 1, 6);
		g_autofree gchar *e7 = episode_key(fx, series, 1, 7);
		g_autofree gchar *e8 = episode_key(fx, series, 1, 8);

		expected = g_strdup_printf("%s,%s,%s", e8, e7, e6);
	}
	g_assert_cmpstr(queued, ==, expected);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "upgrades_never");
	g_assert_cmpuint(gaps_try(fx, series, &reason), ==, 0);
	assert_contains(reason, "and Axis never replaces a file it has with another release");
	g_assert_cmpuint(n_adds(fx), ==, 0);

	/* On again. */
	set(fx, AXIS_TV_SETTING_PACK_FILL, "25");
	g_assert_cmpuint(gaps_try(fx, series, NULL), ==, 1);
	gaps_afresh(fx);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_clear_pointer(&expected, g_free);
	expected = gaps_keeps(fx, series, 6, 8, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE closed_at IS NULL");
}

/*
 * Spec: the same requirement, scenario What is kept stays.  Better releases
 * "As each quality profile says", every file below the profile's cutoff:
 * S01E01's kept by hand, S01E02's brought over and kept, S01E03's brought
 * over and let go, S01E04's and S01E05's Axis's own.  The pack fills the
 * three and replaces none of the five, those below the cutoff included:
 * each keeps its very file, link and mark.
 */
static void
test_fill_keeps_every_file(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autofree gchar *dir = season_dir(fx, 1);
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	gint64 files[5];
	guint64 inodes[5];
	gint64 series;
	gint64 grab;
	gint64 import_id;
	AxisAcquireSearchReport report;
	gint i;

	series = gaps_series(fx, 8, 5, files);
	exec(fx, "UPDATE series_file SET hand_how = 'forced', hand_by = 'root', hand_at = now(), kept = true"
		" WHERE file_id = %" G_GINT64_FORMAT, files[0]);
	mark_brought_kept(fx, files[1]);
	mark_brought(fx, files[2]);
	for (i = 0; i < 5; i++) {
		g_autofree gchar *name = gaps_name(i + 1);
		g_autofree gchar *path = g_build_filename(dir, name, NULL);

		inodes[i] = inode_at(path);
	}
	assert_ep(fx, series, 1, 4, AXIS_TV_UPGRADE_WANTED, NULL);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	expected = gaps_keeps(fx, series, 6, 8, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced: 5 files are kept");

	import_id = complete_grab(fx, grab, GAPS_PACK, gaps_files);
	assert_import(fx, import_id, "imported");
	for (i = 1; i <= 5; i++) {
		g_autofree gchar *name = gaps_name(i);
		g_autofree gchar *path = g_build_filename(dir, name, NULL);
		g_autofree gchar *one = g_strdup_printf("%" G_GINT64_FORMAT, files[i - 1]);

		assert_qf(fx, one, "SELECT string_agg(file_id::text, ',') FROM series_file_episode WHERE episode_id = %"
			G_GINT64_FORMAT, episode_id(fx, series, 1, i));
		g_assert_cmpuint(inode_at(path), ==, inodes[i - 1]);
	}
	assert_qf(fx, "forced|root|true", "SELECT hand_how || '|' || hand_by || '|' || kept::text FROM series_file"
		" WHERE file_id = %" G_GINT64_FORMAT, files[0]);
	assert_qf(fx, "brought|true|brought", "SELECT hand_how || '|' || kept::text || '|' || kept_how FROM series_file"
		" WHERE file_id = %" G_GINT64_FORMAT, files[1]);
	assert_qf(fx, "brought|false", "SELECT hand_how || '|' || kept::text FROM series_file WHERE file_id = %"
		G_GINT64_FORMAT, files[2]);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	for (i = 6; i <= 8; i++)
		assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
			episode_id(fx, series, 1, i));
	/* Below the cutoff still: wanted for an upgrade, which only a search of
	 * the episode by itself (or a person) may take. */
	assert_ep(fx, series, 1, 4, AXIS_TV_UPGRADE_WANTED, NULL);
}

/*
 * Spec: the same requirement, scenario What still refuses a pack.  Eight
 * episodes, five with a file, Better releases never; each time, the
 * scheduler searches the missing ones by themselves, and a season search
 * refuses the pack with the reason:
 *  - S01E07 held (migrated, Sonarr's file unseen): it is not filled;
 *  - the same S01E07 held and not monitored: still not filled, and the pack
 *    refused (the review's finding 1);
 *  - S01E08 not aired yet;
 *  - S01E06 in flight, a release of it alone grabbed.
 */
static void
test_fill_refused(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	static const Rel lone[] = { { "Harbour.Lights.S01E06.1080p.WEB-DL.DDP5.1.H.264-GAPS", 1500000000 } };
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *e6 = NULL;
	g_autofree gchar *e7 = NULL;
	g_autofree gchar *e8 = NULL;
	gint64 files[5];
	gint64 series;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	e6 = episode_key(fx, series, 1, 6);
	e7 = episode_key(fx, series, 1, 7);
	e8 = episode_key(fx, series, 1, 8);
	set_releases(fx, rels, G_N_ELEMENTS(rels));

	/* Held. */
	exec(fx, "UPDATE series_episode SET search_hold = '" AXIS_TV_HOLD_FILE_UNSEEN "' WHERE id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 7));
	schedule(fx);
	queued = queued_searches(fx, series);
	expected = g_strdup_printf("%s,%s", e8, e6);
	g_assert_cmpstr(queued, ==, expected);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "holds_unwanted");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
		GAPS_PACK "' AND r->>'c' = 'holds_unwanted' ORDER BY c.id DESC LIMIT 1");
	g_assert_cmpstr(text, ==, "It holds S01E07, which has no file and is held after the migration from Sonarr, which has "
		"a file for it that Axis does not see: no search takes a release that would give it a second copy. Grab it "
		"anyway leaves the file of S01E07 in the download; only Grab this one, from a manual search, places it.");
	g_clear_pointer(&text, g_free);
	gaps_afresh(fx);

	/* Held and not monitored (the review's finding 1): the same.  S01E06 and
	 * S01E08 are two of seven monitored episodes, so the pack would fill them
	 * but for S01E07, whose file Sonarr has. */
	exec(fx, "UPDATE series_episode SET monitored = false WHERE id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 7));
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, expected);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "holds_unwanted");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
		GAPS_PACK "' AND r->>'c' = 'holds_unwanted' ORDER BY c.id DESC LIMIT 1");
	assert_contains(text, "It holds S01E07, which has no file and is held after the migration from Sonarr");
	g_clear_pointer(&text, g_free);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	exec(fx, "UPDATE series_episode SET search_hold = NULL, monitored = true WHERE id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 7));
	gaps_afresh(fx);

	/* Not aired. */
	exec(fx, "UPDATE series_episode SET air_date = DATE '2026-12-01' WHERE id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 8));
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	g_clear_pointer(&expected, g_free);
	queued = queued_searches(fx, series);
	expected = g_strdup_printf("%s,%s", e7, e6);
	g_assert_cmpstr(queued, ==, expected);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "holds_unwanted");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
		GAPS_PACK "' AND r->>'c' = 'holds_unwanted' ORDER BY c.id DESC LIMIT 1");
	g_assert_cmpstr(text, ==, "It holds S01E08, which is monitored, has no file and has not aired yet: a season pack "
		"fills a season that is partly on disk only when no episode of it with no file is held or has not aired yet.");
	exec(fx, "UPDATE series_episode SET air_date = DATE '2024-04-19' WHERE id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 8));
	gaps_afresh(fx);

	/* In flight. */
	set_releases(fx, lone, G_N_ELEMENTS(lone));
	report = search(fx, series, AXIS_TV_SCOPE_EPISODE, episode_id(fx, series, 1, 6));
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	gaps_afresh(fx);
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	g_clear_pointer(&expected, g_free);
	queued = queued_searches(fx, series);
	expected = g_strdup_printf("%s,%s", e8, e7);
	g_assert_cmpstr(queued, ==, expected);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "in_flight");
	g_assert_cmpuint(n_adds(fx), ==, 1);
}

/*
 * Spec: the same requirement, scenarios A file of the pack holds an episode
 * with a file and one without, and An episode not monitored.  S01E08 is not
 * monitored and has no file; S01E06 and S01E07 are two of seven monitored
 * episodes, so the pack is taken to fill them, and its words and its grab
 * name those two alone.  The pack's S01E05E06 is one file: its import does
 * not place it (S01E05 would have two files), places S01E07, leaves S01E08's
 * file (it was not taken to fill S01E08), and records that S01E06 got no
 * file; a season search refuses the same pack again, naming S01E06 alone
 * (the review's finding 6), and the scheduler searches S01E06 by itself.
 * Once S01E06 is not monitored, that record no longer refuses the pack;
 * nor for S01E08, monitored again, which the pack was not taken to fill.
 */
static void
test_fill_double(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	static const gchar *const double_files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-GAPS.mkv",
		"Harbour.Lights.S01E03.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-GAPS.mkv",
		"Harbour.Lights.S01E05E06.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E07.1080p.BluRay.x264-GAPS.mkv",
		"Harbour.Lights.S01E08.1080p.BluRay.x264-GAPS.mkv", NULL
	};
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	gint64 files[5];
	gint64 series;
	gint64 grab;
	gint64 import_id;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	exec(fx, "UPDATE series_episode SET monitored = false WHERE id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 8));
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	expected = gaps_keeps(fx, series, 6, 7, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	g_clear_pointer(&expected, g_free);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "it is taken to fill 2 episodes with no file (S01E06 and S01E07), and nothing is replaced: 5 "
		"files are kept, those of S01E01, S01E02, S01E03, S01E04 and S01E05.");
	g_clear_pointer(&text, g_free);
	import_id = complete_grab(fx, grab, GAPS_PACK, double_files);
	assert_import(fx, import_id, "imported");
	text = q(fx, "SELECT coalesce(accepted::text, '-') || ' ' || reasons::text FROM import_file WHERE import_id = %"
		G_GINT64_FORMAT " AND path LIKE '%%S01E05E06.%%'", import_id);
	g_assert_true(g_str_has_prefix(text, "false "));
	assert_contains(text, ", and S01E05 has a file already: this download was taken by a search to fill a season for "
		"the episodes that had no file, and it replaces nothing, so a file that also holds an episode with a file is "
		"not placed, which would give that episode a second copy. The episode with no file is searched for again");
	g_clear_pointer(&text, g_free);
	/* Not monitored: no file from a fill. */
	text = q(fx, "SELECT coalesce(accepted::text, '-') || ' ' || reasons::text FROM import_file WHERE import_id = %"
		G_GINT64_FORMAT " AND path LIKE '%%S01E08.%%'", import_id);
	g_assert_true(g_str_has_prefix(text, "false "));
	assert_contains(text, "it holds S01E08, which it was not taken to fill: this download was taken by a search to fill "
		"a season, and it places a file only on an episode it was taken to fill that is still monitored, not held and "
		"without a file, so the file is not placed");
	g_clear_pointer(&text, g_free);
	{
		g_autofree gchar *one = g_strdup_printf("%" G_GINT64_FORMAT, files[4]);

		assert_qf(fx, one, "SELECT string_agg(file_id::text, ',') FROM series_file_episode WHERE episode_id = %"
			G_GINT64_FORMAT, episode_id(fx, series, 1, 5));
	}
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 6));
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 7));
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 8));
	assert_qf(fx, "imported|" AXIS_TV_GRAB_LEFT_HOLES " S01E06", "SELECT close_reason || '|' || close_text"
		" FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'changed'"
		" ORDER BY id DESC LIMIT 1", series);
	g_assert_cmpstr(text, ==, "The download of " GAPS_PACK " was imported, and S01E06, which it was taken to fill, got "
		"no file from it: it has no file for that alone, or the import left that file in the download and says why. No "
		"search takes this release again for it; another release is searched for.");
	g_clear_pointer(&text, g_free);

	/* Not taken again, for S01E06 alone; S01E06 by itself. */
	gaps_afresh(fx);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "had_before");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
		GAPS_PACK "' AND r->>'c' = 'had_before' ORDER BY c.id DESC LIMIT 1");
	/* (Not a fill now: one hole of seven.  What Grab it anyway does with it:
	 * Better releases is never, so it keeps every file.) */
	assert_contains(text, "This release was downloaded before and S01E06 got no file from it: no search grabs it again. "
		"Grab it anyway takes it again for the episodes with no file, and replaces nothing.");
	g_clear_pointer(&text, g_free);
	g_assert_cmpuint(n_adds(fx), ==, 1);
	gaps_afresh(fx);
	schedule(fx);
	queued = queued_searches(fx, series);
	expected = episode_key(fx, series, 1, 6);
	g_assert_cmpstr(queued, ==, expected);

	/* S01E06 no longer monitored: the record no longer stands in the way of
	 * the pack, searched for S01E01, whose file is gone (it is refused for
	 * the files it would replace). */
	exec(fx, "UPDATE series_episode SET monitored = false WHERE id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 6));
	exec(fx, "UPDATE library_file SET state = 'missing', suspected_at = now(), suspected_scan_id = (SELECT max(id)"
		" FROM library_scan), missing_at = now() WHERE id = %" G_GINT64_FORMAT, files[0]);
	gaps_afresh(fx);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_qf(fx, "0", "SELECT count(*) FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.id ="
		" (SELECT max(id) FROM series_candidate WHERE name = '" GAPS_PACK "') AND r->>'c' = 'had_before'");

	/* S01E08 monitored again: the pack was never taken to fill it, so the
	 * record does not stand in its way either, and the pack is taken to
	 * fill S01E01 and S01E08. */
	exec(fx, "UPDATE series_episode SET monitored = true WHERE id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 8));
	gaps_afresh(fx);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	text = q(fx, "SELECT why FROM series_grab WHERE closed_at IS NULL");
	assert_contains(text, "it is taken to fill 2 episodes with no file (S01E01 and S01E08)");
}

/*
 * Spec: the same requirement, scenario No pack found.  The scheduler's
 * search of the season finds no pack: each missing episode is searched for
 * by itself at once, and the season's search waits as any search that found
 * nothing (the floor, doubled), so it neither runs every round nor holds the
 * episodes' searches up; once due again, it is the season's again.
 */
static void
test_fill_falls_back(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { "Harbour.Lights.S01E01.1080p.WEB-DL.DDP5.1.H.264-GAPS", 1500000000 } };
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *pace = NULL;
	gint64 files[5];
	gint64 series;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	schedule(fx);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	report = scheduled_season(fx, series);
	/* (A single episode only, not the season: nothing of it was found.) */
	g_assert_cmpstr(report.outcome, ==, "nothing_found");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	{
		g_autofree gchar *e6 = episode_key(fx, series, 1, 6);
		g_autofree gchar *e7 = episode_key(fx, series, 1, 7);
		g_autofree gchar *e8 = episode_key(fx, series, 1, 8);

		expected = g_strdup_printf("%s,%s,%s", e8, e7, e6);
	}
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, expected);
	pace = pace_of(fx, episode_id(fx, series, 1, 6));
	g_assert_cmpstr(pace, ==, "43200|21600");

	/* The next rounds: not due, nothing more. */
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_null(queued);
	/* Due again: the season's search. */
	exec(fx, "UPDATE series_episode SET next_search_at = to_timestamp(%" G_GINT64_FORMAT ") - interval '1 hour'"
		" WHERE series_id = %" G_GINT64_FORMAT " AND next_search_at IS NOT NULL", NOW_US / G_USEC_PER_SEC, series);
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
}

/*
 * Spec: the same requirement, scenarios A person's search and A new quality
 * profile.  A change of the series' profile queues the season's search, not
 * the episodes'; so does a person's Search now of the whole series; and a
 * person's Search now of the season takes the pack to fill it as a
 * scheduled search does.
 */
static void
test_fill_person_and_profile(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *text = NULL;
	gint64 files[5];
	gint64 series;
	AxisAcquireSearchReport report;
	AxisTvEdited edited;
	AxisTvAsked asked = AXIS_TV_ASKED_NOTHING;
	guint n_queued = 0;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	set_releases(fx, rels, G_N_ELEMENTS(rels));

	/* A new profile. */
	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE slug = 'uhd') WHERE id = %"
		G_GINT64_FORMAT, series);
	edited = edit_profile(fx, series, "balanced");
	g_assert_cmpuint(edited.searches, ==, 1);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	gaps_afresh(fx);

	/* Search now, the whole series. */
	g_assert_true(axis_tv_ask_search(fx->tv, series, AXIS_TV_SCOPE_SERIES, 0, FALSE, "root", &asked, &n_queued,
		&error));
	g_assert_no_error(error);
	g_assert_cmpint(asked, ==, AXIS_TV_ASKED_QUEUED);
	g_assert_cmpuint(n_queued, ==, 1);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	gaps_afresh(fx);

	/* Search now, the season: its search takes the pack to fill it. */
	report = search(fx, series, AXIS_TV_SCOPE_SEASON, 1);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	expected = gaps_keeps(fx, series, 6, 8, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE closed_at IS NULL");
	text = q(fx, "SELECT why FROM series_grab WHERE closed_at IS NULL");
	assert_contains(text, "it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08)");
}

/* The file id each episode of season 1, from S01E01 to S01E@n, has in the
 * library ("-" for none, "a+b" for two), in the order of their numbers. */
static gchar *
gaps_links(
	Fixture *fx,
	gint64   series,
	gint     n
){
	return q(fx, "SELECT string_agg(coalesce((SELECT string_agg(s.file_id::text, '+' ORDER BY s.file_id) FROM"
		" series_file_episode s WHERE s.episode_id = e.id), '-'), ',' ORDER BY e.number) FROM series_episode e"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 1 AND e.number <= %d", series, n);
}

/*
 * The review's finding 1, at the import: a fill places a file only on an
 * episode it was taken to fill that is still monitored and not held.  The
 * pack is taken to fill S01E06 to S01E08; before its download arrives,
 * S01E07 is held (Sonarr has a file for it that Axis does not see) and
 * S01E08 is no longer monitored.  The import places S01E06 alone, leaves the
 * two others' files with their reasons, replaces nothing, and records
 * neither as left without a file.
 */
static void
test_fill_import_wanted(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autofree gchar *text = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 files[5];
	gint64 series;
	gint64 grab;
	gint64 import_id;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	exec(fx, "UPDATE series_episode SET search_hold = '" AXIS_TV_HOLD_FILE_UNSEEN "' WHERE id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 7));
	exec(fx, "UPDATE series_episode SET monitored = false WHERE id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 8));
	before = gaps_links(fx, series, 5);
	import_id = complete_grab(fx, grab, GAPS_PACK, gaps_files);
	assert_import(fx, import_id, "imported");
	after = gaps_links(fx, series, 5);
	g_assert_cmpstr(after, ==, before);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 6));
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", episode_id(fx, series, 1, 7), episode_id(fx, series, 1, 8));
	text = q(fx, "SELECT reasons::text FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%S01E07.%%'", import_id);
	/* (Refused before a fill's own rule: no grab but Grab this one places a
	 * file on an episode held after a migration, the second review's
	 * finding 6.) */
	assert_contains(text, "it holds S01E07, which is held after the migration from Sonarr, which has a file for it "
		"that Axis does not see: only Grab this one, from a manual search, places a file on it, so that it does not "
		"end with two copies");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT reasons::text FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%S01E08.%%'", import_id);
	assert_contains(text, "it holds S01E08, which is not monitored now: this download was taken by a search to fill a "
		"season");
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "imported|Imported into the library.", "SELECT close_reason || '|' || close_text FROM series_grab"
		" WHERE id = %" G_GINT64_FORMAT, grab);
}

/*
 * The review's finding 2.  Better releases "As each quality profile says"
 * (the fixture's): S01E01, S01E02, S01E04 and S01E05 have ordinary WEB-DL
 * files below the cutoff, none kept or brought over, and S01E03's file is at
 * the cutoff.  A person's manual search of season 1 lists the pack as
 * accepted, taken to fill the three missing episodes.  Grab on it does what
 * that says: the grab records the fill and every file as staying, its reason
 * says so, and its import places the three and replaces none of the five,
 * the one at the cutoff included (no "not an upgrade" to wait on).  Once the
 * three have files, Grab on the same release sends nothing.
 */
static void
test_fill_one_click(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 files[5];
	gint64 series;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;
	AxisAcquireSearchReport report;

	series = gaps_series(fx, 8, 5, files);
	exec(fx, "UPDATE series_file SET quality = 'bluray_1080p' WHERE file_id = %" G_GINT64_FORMAT, files[2]);
	assert_ep(fx, series, 1, 3, AXIS_TV_IN_LIBRARY, NULL);
	assert_ep(fx, series, 1, 4, AXIS_TV_UPGRADE_WANTED, NULL);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "list", "root", NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n_adds(fx), ==, 0);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" GAPS_PACK "' ORDER BY id DESC LIMIT 1");
	assert_qf(fx, "true", "SELECT accepted::text FROM series_candidate WHERE id = %" G_GINT64_FORMAT, candidate);
	text = match_of(fx, GAPS_PACK);
	assert_contains(text, "; it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced: 5 files are kept");
	g_clear_pointer(&text, g_free);

	before = gaps_links(fx, series, 5);
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	expected = gaps_keeps(fx, series, 6, 8, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	g_assert_cmpstr(text, ==, "Chosen by root; the profile ranked it 1. It is taken to fill 3 episodes with no file "
		"(S01E06, S01E07 and S01E08), and nothing is replaced: 5 files are kept, those of S01E01, S01E02, S01E03, "
		"S01E04 and S01E05.");
	g_clear_pointer(&text, g_free);
	import_id = complete_grab(fx, grab, GAPS_PACK, gaps_files);
	assert_import(fx, import_id, "imported");
	after = gaps_links(fx, series, 5);
	g_assert_cmpstr(after, ==, before);
	assert_qf(fx, "3", "SELECT count(*) FROM series_file_episode sfe JOIN series_episode e ON e.id = sfe.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 1 AND e.number BETWEEN 6 AND 8", series);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "5", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND NOT accepted"
		" AND reasons::text LIKE '%%this download was grabbed with one click to fill a season for the episodes that"
		" had no file, and it replaces nothing%%'", import_id);
	assert_qf(fx, "imported|Imported into the library.", "SELECT close_reason || '|' || close_text FROM series_grab"
		" WHERE id = %" G_GINT64_FORMAT, grab);

	/* Nothing left to fill: Grab sends nothing. */
	grab = 0;
	g_assert_false(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "What it was found to fill has files now, or is not wanted, and it replaces "
		"nothing, so no single click takes it.");
	g_assert_cmpuint(n_adds(fx), ==, 1);
}

/*
 * The review's finding 4: the grab says itself that it is a fill.  Better
 * releases "As each quality profile says", five WEB-DL files below the
 * cutoff.  The claim of the fill found no file to keep (every one was gone a
 * moment before, or not seen by a scan) and recorded the fill alone; the
 * files are back by the import.  Its import is a fill all the same: it
 * places the three and replaces none of the five.  And the record is read
 * strictly: only an object whose "fill" is an array, and of it the whole
 * numbers.
 */
static void
test_fill_marked(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autofree gchar *fill = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 files[5];
	gint64 series;
	gint64 grab;
	gint64 import_id;
	AxisAcquireSearchReport report;

	series = gaps_series(fx, 8, 5, files);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	fill = gaps_keeps(fx, series, 6, 8, files, 0);
	exec(fx, "UPDATE series_grab SET replaces_files = '%s'::jsonb WHERE id = %" G_GINT64_FORMAT, fill, grab);
	before = gaps_links(fx, series, 5);
	import_id = complete_grab(fx, grab, GAPS_PACK, gaps_files);
	assert_import(fx, import_id, "imported");
	after = gaps_links(fx, series, 5);
	g_assert_cmpstr(after, ==, before);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "3", "SELECT count(*) FROM series_file_episode sfe JOIN series_episode e ON e.id = sfe.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 1 AND e.number BETWEEN 6 AND 8", series);

	/* Read strictly. */
	assert_qf(fx, "true:1,2|false:|false:|false:|true:3|false:", "SELECT string_agg(" AXIS_TV_GRAB_IS_FILL("g") "::text || ':' ||"
		" coalesce(array_to_string(ARRAY" AXIS_TV_GRAB_FILLS("g") ", ','), ''), '|' ORDER BY n) FROM (VALUES"
		" (1, '[{\"fill\": [1, 2]}, {\"keep\": 3}]'::jsonb), (2, '[{\"fill\": true}]'), (3, '[{\"keep\": 1}]'),"
		" (4, '[]'), (5, '[{\"fill\": [1.5, \"2\", 3, -4]}]'), (6, '[[{\"fill\": [1]}], 7, \"fill\"]')) g(n,"
		" replaces_files)");
}

/*
 * The first review's finding 5 and the second's finding 1: an episode whose
 * linked file a scan did not see lately ("suspected": it may be seen again)
 * is neither a hole a fill fills nor a file it keeps.  Better releases
 * "Never", eight episodes, five with a file.
 *  - S01E06's and S01E07's files are suspected, S01E08 has none: one hole,
 *    so no pack is planned or taken; each is searched for by itself, as
 *    the ordinary rules do.
 *  - S01E07's file is confirmed missing: two holes, and the pack is taken to
 *    fill S01E07 and S01E08 (not S01E06).  Before its import a scan misses
 *    S01E03's file too.  The import places S01E07 and S01E08 only, and
 *    leaves the pack's S01E03 and S01E06 with the reason.
 *  - The next round (the second review's attack): no season search is
 *    planned, one forced refuses the same pack, nothing is downloaded again,
 *    and no import waits for a person.
 *  - S01E06's file seen again, S01E03's confirmed missing: S01E06 is in the
 *    library with that one file, and S01E03 is searched for by itself.
 */
static void
test_fill_suspected(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autofree gchar *text = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *e3 = NULL;
	g_autofree gchar *e6 = NULL;
	g_autofree gchar *e7 = NULL;
	g_autofree gchar *e8 = NULL;
	gint64 files[5];
	gint64 suspected[2];
	gint64 series;
	gint64 grab;
	gint64 import_id;
	gint n;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	e3 = episode_key(fx, series, 1, 3);
	e6 = episode_key(fx, series, 1, 6);
	e7 = episode_key(fx, series, 1, 7);
	e8 = episode_key(fx, series, 1, 8);
	for (n = 6; n <= 7; n++) {
		g_autofree gchar *name = gaps_name(n);
		g_autofree gchar *ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, n));

		suspected[n - 6] = linked_file(fx, series, name, 64 * 1024, 40 + n, "webdl_1080p", ids);
	}
	exec(fx, "UPDATE library_file SET state = 'suspected', suspected_at = now(), suspected_scan_id = (SELECT max(id)"
		" FROM library_scan) WHERE id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")", suspected[0], suspected[1]);
	set_releases(fx, rels, G_N_ELEMENTS(rels));

	/* One hole: each by itself, and no pack. */
	gaps_afresh(fx);
	schedule(fx);
	queued = queued_searches(fx, series);
	expected = g_strdup_printf("%s,%s,%s", e8, e7, e6);
	g_assert_cmpstr(queued, ==, expected);
	g_clear_pointer(&expected, g_free);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "upgrades_never");
	g_assert_cmpuint(n_adds(fx), ==, 0);

	/* S01E07's file confirmed missing: a fill of S01E07 and S01E08. */
	exec(fx, "UPDATE library_file SET state = 'missing', missing_at = now() WHERE id = %" G_GINT64_FORMAT, suspected[1]);
	gaps_afresh(fx);
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, "season:1");
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	expected = gaps_keeps(fx, series, 7, 8, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	g_clear_pointer(&expected, g_free);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "it is taken to fill 2 episodes with no file (S01E07 and S01E08), and nothing is replaced: 5 "
		"files are kept, those of S01E01, S01E02, S01E03, S01E04 and S01E05");
	g_clear_pointer(&text, g_free);
	exec(fx, "UPDATE library_file SET state = 'suspected', suspected_at = now(), suspected_scan_id = (SELECT max(id)"
		" FROM library_scan) WHERE id = %" G_GINT64_FORMAT, files[2]);
	import_id = complete_grab(fx, grab, GAPS_PACK, gaps_files);
	assert_import(fx, import_id, "imported");
	{
		g_autofree gchar *links = gaps_links(fx, series, 8);

		/* S01E07: its missing file's link, and the new one. */
		expected = g_strdup_printf("%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT
			",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "+", files[0], files[1], files[2], files[3],
			files[4], suspected[0], suspected[1]);
		g_assert_true(g_str_has_prefix(links, expected));
		g_assert_null(strchr(links + strlen(expected), '+'));
		g_assert_null(strchr(links + strlen(expected), '-'));
		g_clear_pointer(&expected, g_free);
	}
	text = q(fx, "SELECT reasons::text FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%S01E06.%%'", import_id);
	assert_contains(text, "it holds S01E06, whose file a scan of the library did not see lately and may see again: this "
		"download was taken by a search to fill a season, and it gives no episode a second copy, so the file is not "
		"placed");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT reasons::text FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%S01E03.%%'", import_id);
	assert_contains(text, "it holds S01E03, whose file a scan of the library did not see lately and may see again");
	g_clear_pointer(&text, g_free);
	assert_qf(fx, "imported|Imported into the library.", "SELECT close_reason || '|' || close_text FROM series_grab"
		" WHERE id = %" G_GINT64_FORMAT, grab);

	/* The next round: each by itself, and the same pack not again. */
	gaps_afresh(fx);
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	expected = g_strdup_printf("%s,%s", e6, e3);
	g_assert_cmpstr(queued, ==, expected);
	g_clear_pointer(&expected, g_free);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "upgrades_never");
	g_assert_cmpuint(n_adds(fx), ==, 1);
	assert_qf(fx, "0", "SELECT count(*) FROM series_grab WHERE closed_at IS NULL");
	assert_qf(fx, "imported", "SELECT string_agg(state, ',') FROM import");

	/* Seen again; and gone. */
	exec(fx, "UPDATE library_file SET state = 'present', suspected_at = NULL, suspected_scan_id = NULL WHERE id = %"
		G_GINT64_FORMAT, suspected[0]);
	exec(fx, "UPDATE library_file SET state = 'missing', missing_at = now() WHERE id = %" G_GINT64_FORMAT, files[2]);
	gaps_afresh(fx);
	assert_ep(fx, series, 1, 6, AXIS_TV_IN_LIBRARY, NULL);
	assert_ep(fx, series, 1, 3, AXIS_TV_WANTED, NULL);
	schedule(fx);
	g_clear_pointer(&queued, g_free);
	queued = queued_searches(fx, series);
	g_assert_cmpstr(queued, ==, e3);
}

/*
 * The review's finding 3: an anime series' range of absolute numbers that
 * is exactly season 1 is a season pack, and is taken to fill it.  Season 1's
 * eight episodes are absolute 1 to 8 (season 2's follow); S01E01 to S01E05
 * have files, S01E08 is not monitored.  The range 01-08 is taken to fill
 * S01E06 and S01E07, and says so by season and episode; its download has no
 * file 07.  The import places 06, leaves 01 to 05 and 08 (not monitored),
 * replaces nothing, and
 * records that S01E07, which it was taken to fill, got no file, in a fill's
 * words; not S01E08.
 */
static void
test_fill_anime_range(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { "[Tsuki] Harbour Lights - 01-08 [BluRay 1080p]", 16000000000 } };
	static const gchar *const pack_files[] = {
		"[Tsuki] Harbour Lights - 01 [BluRay 1080p].mkv", "[Tsuki] Harbour Lights - 02 [BluRay 1080p].mkv",
		"[Tsuki] Harbour Lights - 03 [BluRay 1080p].mkv", "[Tsuki] Harbour Lights - 04 [BluRay 1080p].mkv",
		"[Tsuki] Harbour Lights - 05 [BluRay 1080p].mkv", "[Tsuki] Harbour Lights - 06 [BluRay 1080p].mkv",
		"[Tsuki] Harbour Lights - 08 [BluRay 1080p].mkv", NULL
	};
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 files[5];
	gint64 series;
	gint64 grab;
	gint64 import_id;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	make_anime(fx, series);
	exec(fx, "UPDATE series_episode SET absolute_number = 8 + number WHERE series_id = %" G_GINT64_FORMAT
		" AND season_number = 2", series);
	exec(fx, "UPDATE series_episode SET monitored = false WHERE id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 8));
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	expected = gaps_keeps(fx, series, 6, 7, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "it is taken to fill 2 episodes with no file (S01E06 and S01E07), and nothing is replaced: 5 "
		"files are kept");
	g_clear_pointer(&text, g_free);
	before = gaps_links(fx, series, 5);
	import_id = complete_grab(fx, grab, "[Tsuki] Harbour Lights - 01-08 [BluRay 1080p]", pack_files);
	assert_import(fx, import_id, "imported");
	after = gaps_links(fx, series, 5);
	g_assert_cmpstr(after, ==, before);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 6));
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", episode_id(fx, series, 1, 7), episode_id(fx, series, 1, 8));
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "imported|" AXIS_TV_GRAB_LEFT_HOLES " S01E07", "SELECT close_reason || '|' || close_text"
		" FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'changed' AND text"
		" LIKE 'The download of %%' ORDER BY id DESC LIMIT 1", series);
	g_assert_cmpstr(text, ==, "The download of [Tsuki] Harbour Lights - 01-08 [BluRay 1080p] was imported, and S01E07, "
		"which it was taken to fill, got no file from it: it has no file for that alone, or the import left that file "
		"in the download and says why. No search takes this release again for it; another release is searched for.");
}

/* A profile that takes BluRay 2160p at once, BluRay 1080p after 14 days and
 * WEB-DL 1080p after 45, for @series, whose episodes became wanted a day
 * ago: the five WEB-DL files of gaps_series() are below its cutoff, and a
 * BluRay 1080p pack waits. */
static void
fill_waiting_profile(
	Fixture *fx,
	gint64   series
){
	g_autofree gchar *definition = NULL;
	AxisQualityProfile p;

	axis_tv_set_clock(fx->tv, g_get_real_time());
	axis_quality_profile_init(&p);
	p.allowed[0] = AXIS_QUALITY_BLURAY_2160P;
	p.allowed[1] = AXIS_QUALITY_BLURAY_1080P;
	p.tier[1] = 1;
	p.allowed[2] = AXIS_QUALITY_WEBDL_1080P;
	p.tier[2] = 2;
	p.n_allowed = 3;
	p.cutoff = AXIS_QUALITY_BLURAY_2160P;
	p.wait_days[1] = 14;
	p.wait_days[2] = 45;
	g_assert_true(axis_quality_profile_check(&p, NULL));
	definition = axis_quality_profile_canonical(&p);
	exec(fx, "WITH n AS (SELECT nextval(pg_get_serial_sequence('quality_profile', 'id')) AS id)"
		" INSERT INTO quality_profile (id, slug, name, built_in, format, definition) OVERRIDING SYSTEM VALUE"
		" SELECT id, 'custom_' || id, 'Wait for 4K', false, 1, '%s' FROM n", definition);
	exec(fx, "UPDATE series SET quality_profile_id = (SELECT id FROM quality_profile WHERE name = 'Wait for 4K')"
		" WHERE id = %" G_GINT64_FORMAT, series);
	exec(fx, "UPDATE series_episode SET wanted_at = now() - interval '1 day' WHERE series_id = %" G_GINT64_FORMAT,
		series);
}

/*
 * The second review's finding 2: a pack its search judged a fill that the
 * profile makes wait.  The scheduled season search ends "waiting" and stores
 * the pack rejected, with the episodes it fills.  A person's one click on it
 * (Grab it anyway) is a fill too, in either Better releases mode: it keeps
 * every file, says so in its reason and the history, and its import places
 * S01E06 to S01E08 and replaces none of the five.
 */
static void
fill_waiting(
	Fixture     *fx,
	const gchar *upgrades
){
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 files[5];
	gint64 series;
	gint64 candidate;
	gint64 grab = 0;
	gint64 import_id;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", upgrades);
	series = gaps_series(fx, 8, 5, files);
	fill_waiting_profile(fx, series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "waiting");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" GAPS_PACK "' ORDER BY id DESC LIMIT 1");
	expected = g_strdup_printf("false|{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}",
		episode_id(fx, series, 1, 6), episode_id(fx, series, 1, 7), episode_id(fx, series, 1, 8));
	assert_qf(fx, expected, "SELECT accepted::text || '|' || fill_ids::text FROM series_candidate WHERE id = %"
		G_GINT64_FORMAT, candidate);
	g_clear_pointer(&expected, g_free);
	assert_qf(fx, "1", "SELECT count(*) FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.id = %"
		G_GINT64_FORMAT " AND r->>'k' = 'profile'", candidate);

	before = gaps_links(fx, series, 5);
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	expected = gaps_keeps(fx, series, 6, 8, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "anyway", "SELECT set_aside FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	g_assert_cmpstr(text, ==, "Chosen by root although the profile rejected it. It is taken to fill 3 episodes with no "
		"file (S01E06, S01E07 and S01E08), and nothing is replaced: 5 files are kept, those of S01E01, S01E02, S01E03, "
		"S01E04 and S01E05.");
	g_clear_pointer(&text, g_free);
	text = q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'grabbed' ORDER BY id"
		" DESC LIMIT 1", series);
	assert_contains(text, "It is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced: 5 files are kept");
	g_clear_pointer(&text, g_free);
	import_id = complete_grab(fx, grab, GAPS_PACK, gaps_files);
	assert_import(fx, import_id, "imported");
	after = gaps_links(fx, series, 5);
	g_assert_cmpstr(after, ==, before);
	assert_qf(fx, "3", "SELECT count(*) FROM series_file_episode sfe JOIN series_episode e ON e.id = sfe.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 1 AND e.number BETWEEN 6 AND 8", series);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
}

static void
test_fill_waiting(Fixture *fx, gconstpointer data)
{
	fill_waiting(fx, "profile");
}

static void
test_fill_waiting_never(Fixture *fx, gconstpointer data)
{
	fill_waiting(fx, "never");
}

/*
 * The second review's finding 4: what was judged a fill is stored with the
 * release (series_candidate.fill_ids), and a one click reads that, never the
 * words.  Better releases "As each quality profile says", five WEB-DL files
 * below the cutoff.  The pack is stored with the episodes it fills; a release
 * of one episode, not a fill, with none.  The same words with no stored mark
 * (a release stored before the column) are an ordinary one click, which
 * keeps nothing here; an empty mark (one whose words said so) is a fill of
 * what a fill fills now.  S01E05's file, which a scan missed since the
 * search, is not one of them (the second review's finding 1, for a one
 * click: axis_tv_fill_hole()).
 */
static void
test_fill_stored(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = {
		{ GAPS_PACK, 16000000000 }, { "Harbour.Lights.S01E06.1080p.BluRay.x264-GAPS", 2000000000 }
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	gint64 files[5];
	gint64 series;
	gint64 candidate;
	gint64 grab = 0;
	AxisAcquireSearchReport report;

	series = gaps_series(fx, 8, 5, files);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "list", "root", NULL, &report, &error));
	g_assert_no_error(error);
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '" GAPS_PACK "' ORDER BY id DESC LIMIT 1");
	expected = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}",
		episode_id(fx, series, 1, 6), episode_id(fx, series, 1, 7), episode_id(fx, series, 1, 8));
	assert_qf(fx, expected, "SELECT fill_ids::text FROM series_candidate WHERE id = %" G_GINT64_FORMAT, candidate);
	g_clear_pointer(&expected, g_free);
	assert_qf(fx, "t", "SELECT fill_ids IS NULL FROM series_candidate WHERE name = 'Harbour.Lights.S01E06.1080p.BluRay"
		".x264-GAPS' ORDER BY id DESC LIMIT 1");

	/* The words alone: an ordinary one click. */
	exec(fx, "UPDATE series_candidate SET fill_ids = NULL WHERE id = %" G_GINT64_FORMAT, candidate);
	text = match_of(fx, GAPS_PACK);
	assert_contains(text, "; it is taken to fill 3 episodes with no file");
	g_clear_pointer(&text, g_free);
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	assert_qf(fx, "[]", "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_qf(fx, "Chosen by root; the profile ranked it 1.", "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT,
		grab);
	/* (Its grab closed, its download gone from the client.) */
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'given_up', removal = 'done' WHERE id = %"
		G_GINT64_FORMAT, grab);
	exec(fx, "UPDATE series_grab_episode SET open = false WHERE grab_id = %" G_GINT64_FORMAT, grab);
	exec(fx, "UPDATE download SET state = 'failed'");

	/* An empty mark: a fill of what a fill fills now. */
	exec(fx, "UPDATE series_candidate SET fill_ids = '{}' WHERE id = %" G_GINT64_FORMAT, candidate);
	grab = 0;
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	expected = gaps_keeps(fx, series, 6, 8, files, 5);
	assert_qf(fx, expected, "SELECT replaces_files::text FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	g_clear_pointer(&expected, g_free);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "It is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced: 5 files are kept");
	g_clear_pointer(&text, g_free);
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'given_up', removal = 'done' WHERE id = %"
		G_GINT64_FORMAT, grab);
	exec(fx, "UPDATE series_grab_episode SET open = false WHERE grab_id = %" G_GINT64_FORMAT, grab);
	exec(fx, "UPDATE download SET state = 'failed'");

	/* S01E05's file missed by a scan since: neither filled nor named. */
	exec(fx, "UPDATE library_file SET state = 'suspected', suspected_at = now(), suspected_scan_id = (SELECT max(id)"
		" FROM library_scan) WHERE id = %" G_GINT64_FORMAT, files[4]);
	grab = 0;
	g_assert_true(axis_tv_grab(fx->tv, series, candidate, "root", &grab, &error));
	g_assert_no_error(error);
	expected = g_strdup_printf("[%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT "]",
		episode_id(fx, series, 1, 6), episode_id(fx, series, 1, 7), episode_id(fx, series, 1, 8));
	assert_qf(fx, expected, "SELECT (replaces_files->0->'fill')::text FROM series_grab WHERE id = %" G_GINT64_FORMAT,
		grab);
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "It is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced");
}

/*
 * The second review's finding 5: a pack downloaded before to fill a season,
 * which left S01E06 without a file, is taken again when it would fill
 * another episode now.  Better releases "Never", S01E08 not monitored; the
 * pack's S01E05E06 is one file, which the import does not place.  S01E01's
 * file is gone since: the pack fills S01E01 and S01E06 now, and a season
 * search takes it again; its import places S01E01.
 */
static void
test_fill_had_before_fills_now(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { GAPS_PACK, 16000000000 } };
	static const gchar *const double_files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-GAPS.mkv",
		"Harbour.Lights.S01E03.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-GAPS.mkv",
		"Harbour.Lights.S01E05E06.1080p.BluRay.x264-GAPS.mkv", "Harbour.Lights.S01E07.1080p.BluRay.x264-GAPS.mkv",
		"Harbour.Lights.S01E08.1080p.BluRay.x264-GAPS.mkv", NULL
	};
	g_autofree gchar *text = NULL;
	gint64 files[5];
	gint64 series;
	gint64 grab;
	gint64 import_id;
	AxisAcquireSearchReport report;

	set(fx, "quality.upgrades", "never");
	series = gaps_series(fx, 8, 5, files);
	exec(fx, "UPDATE series_episode SET monitored = false WHERE id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 8));
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	import_id = complete_grab(fx, grab, GAPS_PACK, double_files);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "imported|" AXIS_TV_GRAB_LEFT_HOLES " S01E06", "SELECT close_reason || '|' || close_text"
		" FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);

	/* S01E01's file gone: the pack fills S01E01 now, and is taken again. */
	exec(fx, "UPDATE library_file SET state = 'missing', suspected_at = now(), suspected_scan_id = (SELECT max(id)"
		" FROM library_scan), missing_at = now() WHERE id = %" G_GINT64_FORMAT, files[0]);
	gaps_afresh(fx);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 2);
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	text = q(fx, "SELECT why FROM series_grab WHERE id = %" G_GINT64_FORMAT, grab);
	assert_contains(text, "it is taken to fill 2 episodes with no file (S01E01 and S01E06), and nothing is replaced");
	g_clear_pointer(&text, g_free);
	import_id = complete_grab(fx, grab, GAPS_PACK, double_files);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode sfe JOIN library_file lf ON lf.id = sfe.file_id"
		" AND lf.state = 'present' WHERE sfe.episode_id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 1));

	/* S01E06 alone again: refused, as before. */
	gaps_afresh(fx);
	report = scheduled_season(fx, series);
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	assert_reason(fx, GAPS_PACK, "had_before");
}

/*
 * The second review's attack on a pack of several seasons, searched for the
 * whole series by a person.  S01E01 and S01E02 have files; S02E03 and S02E04
 * (not aired) and the specials are not monitored; S02E01 is not monitored
 * and held after migration.  The S01-S02 pack is refused for S02E01, named.
 * Without the hold it fills S01E03, S01E04 and S02E02, and not S02E01, which
 * is not monitored.
 */
static void
test_fill_series_scope_held(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { PACK_S01_S02, 20000000000 } };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *expected = NULL;
	gint64 series = add_series(fx);
	gint64 held = episode_id(fx, series, 2, 1);
	AxisAcquireSearchReport report;
	gint i;

	for (i = 1; i <= 2; i++) {
		g_autofree gchar *name = g_strdup_printf("Harbour Lights - S01E%02d - Episode WEBDL-1080p.mkv", i);
		g_autofree gchar *ids = g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, i));

		linked_file(fx, series, name, 64 * 1024, 60 + i, "webdl_1080p", ids);
	}
	exec(fx, "UPDATE series_episode SET monitored = false WHERE series_id = %" G_GINT64_FORMAT " AND season_number = 2"
		" AND number IN (3, 4)", series);
	exec(fx, "UPDATE series_episode SET monitored = false WHERE series_id = %" G_GINT64_FORMAT " AND season_number = 0",
		series);
	exec(fx, "UPDATE series_episode SET monitored = false, search_hold = '" AXIS_TV_HOLD_FILE_UNSEEN "' WHERE id = %"
		G_GINT64_FORMAT, held);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SERIES, 0, "manual", "root", NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, !=, "grabbed");
	g_assert_cmpuint(n_adds(fx), ==, 0);
	assert_reason(fx, PACK_S01_S02, "holds_unwanted");
	text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
		PACK_S01_S02 "' AND r->>'c' = 'holds_unwanted' ORDER BY c.id DESC LIMIT 1");
	assert_contains(text, "It holds S02E01, which has no file and is held after the migration from Sonarr");
	g_clear_pointer(&text, g_free);

	exec(fx, "UPDATE series_episode SET search_hold = NULL WHERE id = %" G_GINT64_FORMAT, held);
	exec(fx, "DELETE FROM job WHERE kind = 'tv.search'");
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SERIES, 0, "manual", "root", NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	expected = g_strdup_printf("[%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT "]",
		episode_id(fx, series, 1, 3), episode_id(fx, series, 1, 4), episode_id(fx, series, 2, 2));
	assert_qf(fx, expected, "SELECT (replaces_files->0->'fill')::text FROM series_grab WHERE closed_at IS NULL");
	text = q(fx, "SELECT why FROM series_grab WHERE closed_at IS NULL");
	assert_contains(text, "(S01E03, S01E04 and S02E02)");
}

/*
 * Spec: A migrated series is not searched for until a person starts it,
 * scenario A season pack holds an episode held after the migration (the
 * second review of season-pack-fills-holes, finding 6).  Season 1 has no
 * file, so no pack is a fill; S01E03 is held: Sonarr has a file for it that
 * Axis does not see.
 *  - A season search refuses the ordinary pack, naming S01E03, whether
 *    S01E03 is monitored or not.
 *  - A pack grabbed before S01E03 was held: its import leaves S01E03's file
 *    in the download with the reason and places the others, S01E04 too,
 *    which is not monitored and not held and has no file: that file is its
 *    only copy, as before.
 *  - Grab this one, from a manual search, places a file on it all the same:
 *    a person's choice.
 */
static void
test_season_pack_held(Fixture *fx, gconstpointer data)
{
	static const Rel rels[] = { { PACK_S01, 12000000000 } };
	static const Rel lone[] = { { "Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND", 1500000000 } };
	static const gchar *const files[] = {
		"Harbour.Lights.S01E01.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E02.1080p.BluRay.x264-DEMAND.mkv",
		"Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E04.1080p.BluRay.x264-DEMAND.mkv",
		NULL
	};
	static const gchar *const lone_files[] = { "Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND.mkv", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;
	gint64 series = add_series(fx);
	gint64 three = episode_id(fx, series, 1, 3);
	gint64 grab;
	gint64 import_id;
	gint64 candidate;
	gint monitored;
	AxisAcquireSearchReport report;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireHandTicks ticks = { FALSE, FALSE, NULL, NULL };
	AxisAcquireHandGrabbed grabbed;

	exec(fx, "UPDATE series_episode SET monitored = false WHERE series_id = %" G_GINT64_FORMAT " AND season_number <> 1",
		series);
	set_releases(fx, rels, G_N_ELEMENTS(rels));
	for (monitored = 0; monitored <= 1; monitored++) {
		exec(fx, "UPDATE series_episode SET monitored = %s, search_hold = '" AXIS_TV_HOLD_FILE_UNSEEN "' WHERE id = %"
			G_GINT64_FORMAT, monitored ? "true" : "false", three);
		gaps_afresh(fx);
		memset(&report, 0, sizeof(report));
		g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "scheduled", NULL, NULL, &report,
			&error));
		g_assert_no_error(error);
		g_assert_cmpstr(report.outcome, ==, "none_acceptable");
		assert_reason(fx, PACK_S01, "holds_unwanted");
		text = q(fx, "SELECT r->>'t' FROM series_candidate c, jsonb_array_elements(c.reasons) r WHERE c.name = '"
			PACK_S01 "' AND r->>'c' = 'holds_unwanted' ORDER BY c.id DESC LIMIT 1");
		g_assert_cmpstr(text, ==, "It holds S01E03, which has no file and is held after the migration from Sonarr, "
			"which has a file for it that Axis does not see: no search takes a release that would give it a second copy. "
			"Grab it anyway leaves the file of S01E03 in the download; only Grab this one, from a manual search, places "
			"it.");
		g_clear_pointer(&text, g_free);
		g_assert_cmpuint(n_adds(fx), ==, 0);
	}

	/* Held after the pack was grabbed: its import leaves S01E03's file. */
	exec(fx, "UPDATE series_episode SET search_hold = NULL WHERE id = %" G_GINT64_FORMAT, three);
	exec(fx, "UPDATE series_episode SET monitored = false WHERE id = %" G_GINT64_FORMAT, episode_id(fx, series, 1, 4));
	gaps_afresh(fx);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_SEASON, 1, "scheduled", NULL, NULL, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = qi(fx, "SELECT id FROM series_grab WHERE closed_at IS NULL");
	exec(fx, "UPDATE series_episode SET search_hold = '" AXIS_TV_HOLD_FILE_UNSEEN "' WHERE id = %" G_GINT64_FORMAT,
		three);
	import_id = complete_grab(fx, grab, PACK_S01, files);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1,1,0,1", "SELECT string_agg((SELECT count(*) FROM series_file_episode s WHERE s.episode_id ="
		" e.id)::text, ',' ORDER BY e.number) FROM series_episode e WHERE e.series_id = %" G_GINT64_FORMAT
		" AND e.season_number = 1", series);
	text = q(fx, "SELECT reasons::text FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE"
		" '%%S01E03.%%'", import_id);
	assert_contains(text, "Not imported: it holds S01E03, which is held after the migration from Sonarr, which has a "
		"file for it that Axis does not see: only Grab this one, from a manual search, places a file on it, so that it "
		"does not end with two copies.");
	g_clear_pointer(&text, g_free);

	/* Grab this one: a person's choice. */
	set_releases(fx, lone, G_N_ELEMENTS(lone));
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, three, "list", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpstr(report.outcome, ==, "listed");
	candidate = qi(fx, "SELECT id FROM series_candidate WHERE name = '%s' ORDER BY id DESC LIMIT 1", lone[0].title);
	assert_qf(fx, "f", "SELECT accepted FROM series_candidate WHERE id = %" G_GINT64_FORMAT, candidate);
	memset(&grabbed, 0, sizeof(grabbed));
	g_assert_true(axis_tv_grab_by_hand(fx->tv, series, candidate, &ticks, "root", &grabbed, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_SENT);
	import_id = complete_grab(fx, grabbed.grab_id, lone[0].title, lone_files);
	assert_import(fx, import_id, "imported");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT, three);
}

/* The rule of a fill, and its words (season-pack-fills-holes). */
static void
test_fill_words(void)
{
	g_autoptr(GPtrArray) held = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *text = NULL;
	AxisTvKeeps keeps;
	gint i;

	/* At least two holes, at least the share, a file on disk, nothing in the
	 * way; 0 is off. */
	g_assert_true(axis_tv_fills(25, TRUE, TRUE, 2, 8));
	g_assert_false(axis_tv_fills(25, TRUE, TRUE, 1, 4));
	g_assert_false(axis_tv_fills(25, TRUE, TRUE, 2, 10));
	g_assert_true(axis_tv_fills(20, TRUE, TRUE, 2, 10));
	g_assert_false(axis_tv_fills(0, TRUE, TRUE, 8, 8));
	g_assert_false(axis_tv_fills(25, FALSE, TRUE, 8, 8));
	g_assert_false(axis_tv_fills(25, TRUE, FALSE, 3, 8));
	g_assert_true(axis_tv_fills(100, TRUE, TRUE, 3, 3));

	/* Eight episodes, five with a file. */
	for (i = 1; i <= 8; i++) {
		AxisTvEpisode *e = g_new0(AxisTvEpisode, 1);

		e->season = 1;
		e->number = i;
		e->n_files = i <= 5 ? 1 : 0;
		g_ptr_array_add(held, e);
	}
	axis_tv_keeps_read(held, TRUE, &keeps);
	text = axis_tv_fill_text(&keeps, 5);
	g_assert_cmpstr(text, ==, "it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced: 5 files are kept, those of S01E01, S01E02, S01E03, S01E04 and S01E05");
	g_clear_pointer(&text, g_free);
	/* A double episode's one file, counted once. */
	text = axis_tv_fill_text(&keeps, 4);
	assert_contains(text, ": 4 files are kept, those of S01E01, S01E02, S01E03, S01E04 and S01E05");
	g_clear_pointer(&text, g_free);
	/* The files not counted (the releases page, which does not read them):
	 * every file of the episodes that have one. */
	text = axis_tv_fill_text(&keeps, 0);
	g_assert_cmpstr(text, ==, "it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced: every file of S01E01, S01E02, S01E03, S01E04 and S01E05 stays");
	g_clear_pointer(&text, g_free);
	axis_tv_keeps_clear(&keeps);
	/* One file. */
	g_ptr_array_remove_range(held, 1, 4);
	axis_tv_keeps_read(held, TRUE, &keeps);
	text = axis_tv_fill_text(&keeps, 1);
	g_assert_cmpstr(text, ==, "it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is "
		"replaced: 1 file is kept, that of S01E01");
	g_clear_pointer(&text, g_free);
	axis_tv_keeps_clear(&keeps);
	/* No file: no fill. */
	g_ptr_array_remove_index(held, 0);
	axis_tv_keeps_read(held, TRUE, &keeps);
	g_assert_null(axis_tv_fill_text(&keeps, 0));
	axis_tv_keeps_clear(&keeps);
}

/* ── Into the series' own folder (series-existing-folder) ──────── */

#define STORM_NAME "Harbour Lights (2024) - S02E02 - Storm [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv"

/* A video file of @series at @rel in the library folder @root, whose folder
 * on disk is @top (any bytes, '/' between folders), modified at @mtime (0:
 * now), found by a scan and linked to @episodes ("{12}"; NULL: to none); its
 * library file id. */
static gint64
own_file_at(
	Fixture     *fx,
	gint64       root,
	const gchar *top,
	gint64       series,
	const gchar *rel,
	gint64       mtime,
	const gchar *episodes
){
	g_autofree gchar *path = g_build_filename(top, rel, NULL);
	g_autofree gchar *base = g_path_get_basename(rel);
	static guint seed = 40;
	gint64 id;

	write_media(path, EPISODE_LINE, 64 * 1024, seed++);
	if (mtime > 0)
		axis_test_set_mtime(path, mtime, 0);
	axis_scan_result_free(axis_test_library_scan(fx->t, root));
	id = qi(fx, "SELECT id FROM library_file WHERE root_id = %" G_GINT64_FORMAT " AND (rel_path = '%s' OR rel_path"
		" LIKE '%%/%s')", root, base, base);
	exec(fx, "INSERT INTO series_file (file_id, series_id, quality, release_name) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'webdl_1080p', '%s')", id, series, base);
	if (episodes != NULL)
		exec(fx, "INSERT INTO series_file_episode (file_id, episode_id) SELECT %" G_GINT64_FORMAT ","
			" unnest('%s'::bigint[])", id, episodes);
	return id;
}

/* A video file of @series at @rel in the series' library folder. */
static gint64
own_file(
	Fixture     *fx,
	gint64       series,
	const gchar *rel,
	gint64       mtime,
	const gchar *episodes
){
	return own_file_at(fx, fx->root_id, fx->shows, series, rel, mtime, episodes);
}

static gchar *
ids_of(
	Fixture *fx,
	gint64   series,
	gint     season,
	gint     number
){
	return g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, season, number));
}

/* A download of S02E02 (one file), imported; the import. */
static gint64
import_storm(
	Fixture *fx,
	gint64   series
){
	static const gchar *const files[] = { STORM_WEBDL ".mkv", NULL };
	g_autofree gchar *storm = ids_of(fx, series, 2, 2);
	gint64 import_id;

	write_download(fx, STORM_WEBDL, files);
	import_id = request_import(fx, add_download(fx, series, STORM_WEBDL, "nzo_storm", storm));
	assert_import(fx, import_id, "imported");
	return import_id;
}

static gchar *
reason_of(
	Fixture *fx,
	gint64   import_id
){
	return q(fx, "SELECT coalesce(reason_text, '') FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
}

/* A file at @rel (in the series' library folder) is a regular file. */
static void
assert_placed(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *path = g_build_filename(fx->shows, rel, NULL);

	if (!g_file_test(path, G_FILE_TEST_IS_REGULAR))
		g_error("expected a file at %s", rel);
}

static void
assert_no_folder(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *path = g_build_filename(fx->shows, rel, NULL);

	if (g_file_test(path, G_FILE_TEST_EXISTS))
		g_error("expected nothing at %s", rel);
}

/* Spec: No folder yet: Axis's own name, as before, and nothing said. */
static void
test_own_folder_none(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 import_id = import_storm(fx, series);
	g_autofree gchar *reason = reason_of(fx, import_id);

	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	g_assert_cmpstr(reason, ==, "");
	assert_qf(fx, SERIES_FOLDER, "SELECT dest_dir FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
}

/* Spec: One folder of its own: the new episode goes into it, in a season
 * folder Axis makes there; the file keeps the name Axis gives it; the
 * import says so, and so does the history. */
static void
test_own_folder_one(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *arrival = ids_of(fx, series, 1, 1);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, arrival);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	assert_no_folder(fx, SERIES_FOLDER);
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights, where its other episodes are.");
	assert_qf(fx, "Harbour Lights", "SELECT dest_dir FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	/* Linked to the episode, at that place. */
	assert_qf(fx, "Harbour Lights/Season 02/" STORM_NAME, "SELECT lf.rel_path FROM series_file_episode sfe"
		" JOIN library_file lf ON lf.id = sfe.file_id WHERE sfe.episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 2, 2));
	assert_qf(fx, "1", "SELECT count(*) FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'imported'"
		" AND text LIKE '%%own folder Harbour Lights, where its other episodes are.%%'", series);
	/* The old file is where it was. */
	assert_placed(fx, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv");
}

/* Spec: A season's folder under another spelling: the one that holds the
 * season's files; with two, the one with most. */
static void
test_own_folder_season_spelling(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e201 = ids_of(fx, series, 2, 1);
	g_autofree gchar *e203 = ids_of(fx, series, 2, 3);
	g_autofree gchar *e204 = ids_of(fx, series, 2, 4);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 1/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights/S02/Harbour Lights - 2x01.mkv", 0, e201);
	own_file(fx, series, "Harbour Lights/S02/Harbour Lights - 2x03.mkv", 0, e203);
	own_file(fx, series, "Harbour Lights/Season 2/Harbour Lights - 2x04.mkv", 0, e204);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/S02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights/Season 02");
	assert_no_folder(fx, SERIES_FOLDER);
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights, where its other episodes are.");
}

/* Spec: Several folders: the one with the most files, and the import says
 * how the files lie. */
static void
test_own_folder_most_files(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);
	g_autofree gchar *e103 = ids_of(fx, series, 1, 3);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, SERIES_FOLDER "/Season 01/Harbour Lights - 1x03.mkv", 0, e103);
	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x02.mkv", 0, e102);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	assert_no_folder(fx, SERIES_FOLDER "/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights, which holds 2 of its 3 episode "
		"files on disk; the others are in 1 other place.");
	/* Nothing already in the library moved. */
	assert_placed(fx, SERIES_FOLDER "/Season 01/Harbour Lights - 1x03.mkv");
}

/* Spec: A tie between Axis's own folder and another: the other. */
static void
test_own_folder_tie_not_axis(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);

	/* Axis's own folder has the newer file: the name decides first. */
	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 1700000000, e101);
	own_file(fx, series, SERIES_FOLDER "/Season 01/Harbour Lights - 1x02.mkv", 1750000000, e102);
	import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	assert_no_folder(fx, SERIES_FOLDER "/Season 02");
}

/* Spec: A tie between two folders that are not in Axis's own form: the one
 * whose newest file is newest. */
static void
test_own_folder_tie_newest(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);
	g_autofree gchar *e103 = ids_of(fx, series, 1, 3);
	gint64 import_id;
	g_autofree gchar *reason = NULL;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 1700000000, e101);
	own_file(fx, series, "Harbour Lights (old)/Season 01/Harbour Lights - 1x02.mkv", 1750000000, e102);
	/* And one in Axis's own folder: tied too, so not exactly one is not
	 * Axis's; the newest decides, and that is not Axis's. */
	own_file(fx, series, SERIES_FOLDER "/Season 01/Harbour Lights - 1x03.mkv", 1720000000, e103);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights (old)/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights (old), which holds 1 of its 3 "
		"episode files on disk; the others are in 2 other places.");
}

/* Spec: A folder shared with another series is not adopted. */
static void
test_own_folder_shared(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 street = add_series_full(fx, "201", AXIS_TV_MONITOR_ALL, FALSE, FALSE);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Drama/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, street, "Drama/Fixture Street - 1x01.mkv", 0, NULL);
	import_id = import_storm(fx, series);
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Drama/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into Axis's own folder for the series, " SERIES_FOLDER ": the folder its "
		"other episode files are in, Drama, also holds files of another title, so Axis does not put this series' files "
		"there.");
}

/* Spec: A folder that identification linked to another title is shared
 * too; a series with files in a shared folder and in one of its own takes
 * its own. */
static void
test_own_folder_shared_identified(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);
	g_autofree gchar *e103 = ids_of(fx, series, 1, 3);
	gint64 street = title_of(fx, AXIS_META_KIND_SERIES, "201");

	own_file(fx, series, "Drama/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Drama/Harbour Lights - 1x02.mkv", 0, e102);
	own_file(fx, series, "Harbour Lights/Harbour Lights - 1x03.mkv", 0, e103);
	exec(fx, "INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, title_id, linked_how)"
		" VALUES (%" G_GINT64_FORMAT ", '\\x00', 'folder', 'Drama/Fixture Street', 'linked', %" G_GINT64_FORMAT ","
		" 'auto')", fx->root_id, street);
	import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Drama/Season 02");
}

/* Spec: Files directly in the library folder: Axis's own name. */
static void
test_own_folder_loose(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights - 1x01.mkv", 0, e101);
	import_id = import_storm(fx, series);
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into Axis's own folder for the series, " SERIES_FOLDER ": its other episode "
		"files lie directly in the library folder, in no folder of their own.");
}

/* Spec: A folder's name that is not valid UTF-8 is not adopted. */
static void
test_own_folder_not_utf8(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights \xff/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	assert_qf(fx, "t", "SELECT name_invalid_utf8 FROM library_file WHERE rel_path LIKE '%%1x01.mkv'");
	import_id = import_storm(fx, series);
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights \xff/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into Axis's own folder for the series, " SERIES_FOLDER ": the name of the "
		"folder its other episode files are in, Harbour Lights \\xFF, is not valid UTF-8, and Axis uses a folder's name "
		"only when it can write it exactly.");
}

/* Spec: A season pack: each file into the series' own folder, in the
 * season's folder it has. */
static void
test_own_folder_season_pack(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		"Harbour.Lights.S01E02.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND.mkv",
		"Harbour.Lights.S01E04.1080p.BluRay.x264-DEMAND.mkv", NULL
	};
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *rest = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}",
		episode_id(fx, series, 1, 2), episode_id(fx, series, 1, 3), episode_id(fx, series, 1, 4));
	g_autofree gchar *dir = g_build_filename(fx->shows, "Harbour Lights", "Season 1", NULL);
	g_autofree gchar *placed = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 1/Harbour Lights - 1x01.mkv", 0, e101);
	write_download(fx, PACK_S01, files);
	import_id = request_import(fx, add_download(fx, series, PACK_S01, "nzo_pack", rest));
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S01E02 - Low Tide [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E03 - High Water (1) [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights (2024) - S01E04 - High Water (2) [BluRay 1080p][EAC3 5.1][x264]-DEMAND.mkv|"
		"Harbour Lights - 1x01.mkv");
	assert_no_folder(fx, SERIES_FOLDER);
	assert_no_folder(fx, "Harbour Lights/Season 01");
}

/* Spec: A file that holds two episodes goes into the series' own folder
 * too, named for both. */
static void
test_own_folder_double_episode(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { HIGH_WATER_1_2 ".mkv", NULL };
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *both = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 3),
		episode_id(fx, series, 1, 4));
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	write_download(fx, HIGH_WATER_1_2, files);
	import_id = request_import(fx, add_download(fx, series, HIGH_WATER_1_2, "nzo_double", both));
	assert_import(fx, import_id, "imported");
	assert_placed(fx, "Harbour Lights/Season 01/Harbour Lights (2024) - S01E03-E04 - High Water (1) [BluRay 1080p]"
		"[EAC3 5.1][x264]-DEMAND.mkv");
	assert_no_folder(fx, SERIES_FOLDER);
	assert_qf(fx, "2", "SELECT count(*) FROM series_file_episode sfe JOIN library_file lf ON lf.id = sfe.file_id"
		" WHERE lf.rel_path LIKE 'Harbour Lights/Season 01/%%S01E03-E04%%'");
}

/* A run that dies with the file given its name in the series' own folder
 * is finished there by the next. */
static void
test_own_folder_resumed(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { STORM_WEBDL ".mkv", NULL };
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *storm = ids_of(fx, series, 2, 2);
	g_autofree gchar *message = NULL;
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	write_download(fx, STORM_WEBDL, files);
	import_id = request_import(fx, add_download(fx, series, STORM_WEBDL, "nzo_storm", storm));
	hook_set(fx, "published", NULL, AXIS_IMPORT_HOOK_CRASH, 1);
	message = run_import_failing(fx, import_id);
	assert_contains(message, "published");
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	assert_import(fx, import_id, "imported");
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	assert_no_folder(fx, SERIES_FOLDER);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 2, 2));
	/* Where the files are, as the earlier run put them. */
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' folder Harbour Lights, where an earlier run of this import "
		"began placing its files.");
}

/* A folder of the series that turns up while a run that died had begun
 * placing the files in Axis's own folder: the next run finishes there, and
 * says why. */
static void
test_own_folder_resumed_elsewhere(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { STORM_WEBDL ".mkv", NULL };
	gint64 series = add_series(fx);
	g_autofree gchar *storm = ids_of(fx, series, 2, 2);
	g_autofree gchar *message = NULL;
	g_autofree gchar *reason = NULL;
	gint64 import_id;
	gint64 file;

	/* On disk and found before the import; the series' only after the run
	 * died. */
	file = own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, NULL);
	exec(fx, "DELETE FROM series_file WHERE file_id = %" G_GINT64_FORMAT, file);
	write_download(fx, STORM_WEBDL, files);
	import_id = request_import(fx, add_download(fx, series, STORM_WEBDL, "nzo_storm", storm));
	hook_set(fx, "published", NULL, AXIS_IMPORT_HOOK_CRASH, 1);
	message = run_import_failing(fx, import_id);
	assert_contains(message, "published");
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	exec(fx, "INSERT INTO series_file (file_id, series_id, quality, release_name) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'webdl_1080p', 'Harbour Lights - 1x01.mkv')", file, series);
	assert_import(fx, import_id, "imported");
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights/Season 02");
	reason = reason_of(fx, import_id);
	assert_contains(reason, "Imported into Axis's own folder for the series, " SERIES_FOLDER ", in ");
	assert_contains(reason, ", where an earlier run of this import began placing its files.");
}

/* Spec: Nothing is moved, and a replacement still retires the file it
 * replaces wherever that is: the old file of S02E02, in the folder Axis
 * names, goes into the recycle folder of its disk, and the new one into the
 * series' own folder; the other files stay as they are. */
static void
test_own_folder_replace_across(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);
	g_autofree gchar *e202 = ids_of(fx, series, 2, 2);
	g_autofree gchar *reason = NULL;
	gint64 old;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x02.mkv", 0, e102);
	old = own_file(fx, series, SERIES_FOLDER "/Season 02/Harbour Lights - 2x02 SDTV.mkv", 0, e202);
	exec(fx, "UPDATE series_file SET quality = 'sdtv' WHERE file_id = %" G_GINT64_FORMAT, old);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	assert_no_folder(fx, SERIES_FOLDER "/Season 02/Harbour Lights - 2x02 SDTV.mkv");
	assert_qf(fx, "t", "SELECT volume_id = %" G_GINT64_FORMAT " FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT
		" AND original_path = 'series/" SERIES_FOLDER "/Season 02/Harbour Lights - 2x02 SDTV.mkv'", fx->volume_id,
		import_id);
	assert_qf(fx, "Harbour Lights/Season 02/" STORM_NAME, "SELECT string_agg(lf.rel_path, '|') FROM series_file_episode"
		" sfe JOIN library_file lf ON lf.id = sfe.file_id WHERE sfe.episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 2, 2));
	assert_placed(fx, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv");
	assert_placed(fx, "Harbour Lights/Season 01/Harbour Lights - 1x02.mkv");
	reason = reason_of(fx, import_id);
	assert_contains(reason, "Imported into the series' own folder Harbour Lights, which holds 2 of its 3 episode files "
		"on disk; the others are in 1 other place.");
}

/* The series' folder became a symbolic link since the library was
 * scanned: no file is placed through it; the folder Axis names, saying
 * which folder and why. */
static void
test_own_folder_symlink(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *top = g_build_filename(fx->shows, "Harbour Lights", NULL);
	g_autofree gchar *moved = g_build_filename(fx->shows, "Elsewhere", NULL);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	g_assert_cmpint(rename(top, moved), ==, 0);
	g_assert_cmpint(symlink("Elsewhere", top), ==, 0);
	import_id = import_storm(fx, series);
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Elsewhere/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into Axis's own folder for the series, " SERIES_FOLDER ": the folder Harbour "
		"Lights is a symbolic link now, and Axis does not place files through one.");
}

/* The series' folder is gone from the disk, and the library has not been
 * scanned since (its files still recorded present): not made again under
 * its old name; the folder Axis names, saying why. */
static void
test_own_folder_gone(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *top = g_build_filename(fx->shows, "Harbour Lights", NULL);
	g_autofree gchar *file = g_build_filename(top, "Season 01", "Harbour Lights - 1x01.mkv", NULL);
	g_autofree gchar *season = g_build_filename(top, "Season 01", NULL);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	g_assert_cmpint(g_unlink(file), ==, 0);
	g_assert_cmpint(g_rmdir(season), ==, 0);
	g_assert_cmpint(g_rmdir(top), ==, 0);
	import_id = import_storm(fx, series);
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into Axis's own folder for the series, " SERIES_FOLDER ": the folder Harbour "
		"Lights, where its other episode files were found, is not on the disk any more (the next scan of series marks "
		"those files missing), and Axis does not make it again.");
}

/* The series' files are in the folder Axis names, which also holds a file
 * of another series: the episode goes there, as it did before this change,
 * and the import says what is true. */
static void
test_own_folder_shared_axis_folder(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 street = add_series_full(fx, "201", AXIS_TV_MONITOR_ALL, FALSE, FALSE);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, SERIES_FOLDER "/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, street, SERIES_FOLDER "/Fixture Street - 1x01.mkv", 0, NULL);
	import_id = import_storm(fx, series);
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into Axis's own folder for the series, " SERIES_FOLDER ", where its other "
		"episode files are; that folder also holds files of another title, which may be linked to the wrong title: look "
		"at them.");
}

/* Two more files of the series in "Harbour Lights (old)", recorded by
 * another import of it while this one waited to hold the series. */
static void
two_more_files(
	Fixture  *fx,
	gpointer  data
){
	gint64 series = *(const gint64 *)data;
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);

	own_file(fx, series, "Harbour Lights (old)/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights (old)/Season 01/Harbour Lights - 1x02.mkv", 0, e102);
}

/* The folder is chosen once the run holds the series (no other import of
 * it runs then), from the series' files as they are at that moment. */
static void
test_own_folder_chosen_when_held(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e103 = ids_of(fx, series, 1, 3);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x03.mkv", 0, e103);
	hook_set(fx, "running", NULL, AXIS_IMPORT_HOOK_GO, 1);
	fx->hook.then = two_more_files;
	fx->hook.then_data = &series;
	import_id = import_storm(fx, series);
	g_assert_cmpuint(fx->hook.fired, ==, 1);
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	assert_placed(fx, "Harbour Lights (old)/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights (old), which holds 2 of its 3 "
		"episode files on disk; the others are in 1 other place.");
}

#define TWO_SEASONS "Harbour.Lights.S01E02.S02E02.1080p.WEB-DL.DDP5.1.H.264-NTb"
#define LOW_TIDE_NAME "Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][EAC3 5.1][x264]-NTb.mkv"

/* A run that died once it had placed the season 1 file of a download in the
 * series' own folder, and another folder that holds more of the series'
 * files since: the next run keeps the folder of the first file, and puts
 * the season 2 file in the folder there that holds season 2 (S02), not in a
 * "Season 02" of its own. */
static void
test_own_folder_resumed_season_folder(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		"Harbour.Lights.S01E02.1080p.WEB-DL.DDP5.1.H.264-NTb.mkv", "Harbour.Lights.S02E02.1080p.WEB-DL.DDP5.1.H.264-NTb.mkv",
		NULL
	};
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e201 = ids_of(fx, series, 2, 1);
	g_autofree gchar *both = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 2),
		episode_id(fx, series, 2, 2));
	g_autofree gchar *message = NULL;
	g_autofree gchar *reason = NULL;
	gint64 import_id;
	guint i;

	own_file(fx, series, "Harbour Lights/Season 1/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights/S02/Harbour Lights - 2x01.mkv", 0, e201);
	write_download(fx, TWO_SEASONS, files);
	import_id = request_import(fx, add_download(fx, series, TWO_SEASONS, "nzo_two", both));
	hook_set(fx, "published", "S01E02", AXIS_IMPORT_HOOK_CRASH, 1);
	message = run_import_failing(fx, import_id);
	assert_contains(message, "published");
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	assert_placed(fx, "Harbour Lights/Season 1/" LOW_TIDE_NAME);
	/* Since: three files of the series in another folder. */
	for (i = 1; i <= 3; i++) {
		g_autofree gchar *rel = g_strdup_printf("Harbour Lights (old)/Season 01/Harbour Lights - extra %u.mkv", i);

		own_file(fx, series, rel, 0, NULL);
	}
	assert_import(fx, import_id, "imported");
	assert_placed(fx, "Harbour Lights/Season 1/" LOW_TIDE_NAME);
	assert_placed(fx, "Harbour Lights/S02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights/Season 02");
	assert_no_folder(fx, "Harbour Lights (old)/Season 02");
	assert_no_folder(fx, SERIES_FOLDER);
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' folder Harbour Lights, where an earlier run of this import "
		"began placing its files.");
}

/* Spec: A folder whose name carries the identifier of another title is not
 * adopted, even when the series' files are in it. */
static void
test_own_folder_foreign_id(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights {tvdb-350001}/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	import_id = import_storm(fx, series);
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights {tvdb-350001}/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into Axis's own folder for the series, " SERIES_FOLDER ": the folder its other "
		"episode files are in, Harbour Lights {tvdb-350001}, has the identifier of another title in its name (TVDB "
		"350001), so Axis does not put this series' files there.");
}

/* Spec: The series' folder that holds fewer of its files is taken when the
 * one that holds most carries another title's identifier; its own
 * identifier is no reason not to take a folder. */
static void
test_own_folder_foreign_id_other(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);
	g_autofree gchar *e103 = ids_of(fx, series, 1, 3);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights {imdb-tt0000002}/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights {imdb-tt0000002}/Harbour Lights - 1x02.mkv", 0, e102);
	own_file(fx, series, "Harbour Lights [tvdbid-360002]/Season 01/Harbour Lights - 1x03.mkv", 0, e103);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights [tvdbid-360002]/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights {imdb-tt0000002}/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights [tvdbid-360002], which holds 1 of "
		"its 3 episode files on disk; the others are in 1 other place.");
}

/* Spec: The folder that holds most of the series' files has a name Axis
 * cannot write exactly: the next one is taken. */
static void
test_own_folder_next_candidate(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);
	g_autofree gchar *e103 = ids_of(fx, series, 1, 3);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights \xff/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights \xff/Season 01/Harbour Lights - 1x02.mkv", 0, e102);
	own_file(fx, series, "Harbour Lights (old)/Season 01/Harbour Lights - 1x03.mkv", 0, e103);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights (old)/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights \xff/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights (old), which holds 1 of its 3 "
		"episode files on disk; the others are in 1 other place.");
}

/* Spec: A tie that nothing else settles goes to the folder in the library
 * folder of the lowest id, even when the other is in the series' own
 * library folder. */
static void
test_own_folder_tie_root(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 shows = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "shows", AXIS_MEDIA_TV);
	g_autofree gchar *top = g_build_filename(fx->disk, "shows", NULL);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	g_assert_cmpint(shows, >, fx->root_id);
	exec(fx, "UPDATE series SET root_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT, shows, series);
	own_file_at(fx, shows, top, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 1700000000, e101);
	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x02.mkv", 1700000000, e102);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	assert_qf(fx, "t", "SELECT root_id = %" G_GINT64_FORMAT " FROM import WHERE id = %" G_GINT64_FORMAT, fx->root_id,
		import_id);
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights in series (not in shows, the "
		"series' library folder), which holds 1 of its 2 episode files on disk; the others are in 1 other place.");
}

/* Spec: Then the name, byte-wise ('B' before 'a'). */
static void
test_own_folder_tie_name(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);

	own_file(fx, series, "Harbour Lights a/Season 01/Harbour Lights - 1x01.mkv", 1700000000, e101);
	own_file(fx, series, "Harbour Lights B/Season 01/Harbour Lights - 1x02.mkv", 1700000000, e102);
	import_storm(fx, series);
	assert_placed(fx, "Harbour Lights B/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Harbour Lights a/Season 02");
}

/* Spec: A folder that holds a movie's file is shared too. */
static void
test_own_folder_shared_movie(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *film = g_build_filename(fx->shows, "Drama", "Hearth (1995).mkv", NULL);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	write_media(film, EPISODE_LINE, 64 * 1024, 7);
	own_file(fx, series, "Drama/Harbour Lights - 1x01.mkv", 0, e101);
	exec(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES ('film',"
		" 'Hearth', 1995, 'released', 'fixture', 'hearth') RETURNING id), m AS (INSERT INTO movie (title_id,"
		" quality_profile_id, root_id) SELECT t.id, q.id, %" G_GINT64_FORMAT " FROM t, quality_profile q WHERE q.slug ="
		" 'balanced' RETURNING id) INSERT INTO movie_file (file_id, movie_id) SELECT f.id, m.id FROM m, library_file f"
		" WHERE f.rel_path = 'Drama/Hearth (1995).mkv'", fx->films_root);
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file");
	import_id = import_storm(fx, series);
	assert_placed(fx, SERIES_FOLDER "/Season 02/" STORM_NAME);
	assert_no_folder(fx, "Drama/Season 02");
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into Axis's own folder for the series, " SERIES_FOLDER ": the folder its "
		"other episode files are in, Drama, also holds files of another title, so Axis does not put this series' files "
		"there.");
}

#define SPECIAL_WEBDL "Harbour.Lights.S00E01.1080p.WEB-DL.DDP5.1.H.264-NTb"

/* Spec: A special goes into the folder of season 0 the series' folder has,
 * "Specials" here (which holds the lesser file of that special), not into a
 * "Season 00" of Axis's. */
static void
test_own_folder_specials(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = { SPECIAL_WEBDL ".mkv", NULL };
	gint64 series = add_series_full(fx, "202", AXIS_TV_MONITOR_ALL, TRUE, FALSE);
	g_autofree gchar *e001 = ids_of(fx, series, 0, 1);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *dir = g_build_filename(fx->shows, "Harbour Lights", "Specials", NULL);
	g_autofree gchar *placed = NULL;
	gint64 import_id;
	gint64 old;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	old = own_file(fx, series, "Harbour Lights/Specials/Harbour Lights - Behind the Harbour.mkv", 0, e001);
	exec(fx, "UPDATE series_file SET quality = 'sdtv' WHERE file_id = %" G_GINT64_FORMAT, old);
	write_download(fx, SPECIAL_WEBDL, files);
	import_id = request_import(fx, add_download(fx, series, SPECIAL_WEBDL, "nzo_special", e001));
	assert_import(fx, import_id, "imported");
	placed = videos_in(dir);
	g_assert_cmpstr(placed, ==, "Harbour Lights (2024) - S00E01 - Behind the Harbour [WEB-DL 1080p][EAC3 5.1][x264]"
		"-NTb.mkv");
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	assert_no_folder(fx, "Harbour Lights/Season 00");
	assert_no_folder(fx, SERIES_FOLDER);
}

/* Spec: The folder sentence is said only when a file went in: an import
 * none of whose files could be placed says nothing of a folder, and once one
 * is placed, the partial import says which folder it used. */
static void
test_own_folder_partial(Fixture *fx, gconstpointer data)
{
	static const gchar *const files[] = {
		"Harbour.Lights.S01E02.1080p.BluRay.x264-DEMAND.mkv", "Harbour.Lights.S01E03.1080p.BluRay.x264-DEMAND.mkv", NULL
	};
	g_autoptr(GError) error = NULL;
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *rest = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 2),
		episode_id(fx, series, 1, 3));
	g_autofree gchar *reason = NULL;
	gint64 import_id;
	guint i;

	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	write_download(fx, PACK_S01, files);
	import_id = request_import(fx, add_download(fx, series, PACK_S01, "nzo_pack", rest));
	/* Every copy fails, up to "0 of 2": no folder said, at any run. */
	hook_set(fx, "temp", NULL, AXIS_IMPORT_HOOK_FAIL, 0);
	for (i = 0; i < 3; i++) {
		assert_import(fx, import_id, i < 2 ? "waiting/place_failed" : "partial/partly_imported");
		reason = reason_of(fx, import_id);
		g_assert_null(strstr(reason, "Imported into"));
		g_clear_pointer(&reason, g_free);
	}
	assert_qf(fx, "0", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 1, 2));
	/* Retried, one of the two placed: said, with the folder. */
	hook_set(fx, "temp", "S01E03", AXIS_IMPORT_HOOK_FAIL, 0);
	g_assert_true(axis_import_act(fx->import, import_id, AXIS_IMPORT_ACT_RETRY, -1, 0, "root", NULL, &error));
	g_assert_no_error(error);
	assert_import(fx, import_id, "waiting/place_failed");
	assert_placed(fx, "Harbour Lights/Season 01/Harbour Lights (2024) - S01E02 - Low Tide [BluRay 1080p][EAC3 5.1][x264]"
		"-DEMAND.mkv");
	assert_import(fx, import_id, "waiting/place_failed");
	assert_import(fx, import_id, "partial/partly_imported");
	hook_set(fx, NULL, NULL, AXIS_IMPORT_HOOK_GO, 0);
	reason = reason_of(fx, import_id);
	assert_contains(reason, "Partly imported: 1 of 2 files are in the library");
	assert_contains(reason, "Imported into the series' folder Harbour Lights, where an earlier run of this import began "
		"placing its files.");
	assert_no_folder(fx, SERIES_FOLDER);
}

/* Spec: The real owner and the core across two library folders on two
 * disks: the series' library folder is on disk two, its own folder (with
 * most of its files) on disk one, where the download is.  The new file is
 * moved into the series' own folder; the file it replaces, in the folder
 * Axis names on disk two, goes into the recycle folder of disk two; nothing
 * else is replaced. */
static void
test_own_folder_two_disks(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *disk2 = axis_test_library_disk(fx->t, "disk2");
	gint64 volume2 = axis_test_library_add_volume_beside(fx->t, disk2, "Disk two");
	gint64 shows = axis_test_library_add_root(fx->t, volume2, disk2, "shows", AXIS_MEDIA_TV);
	g_autofree gchar *top = g_build_filename(disk2, "shows", NULL);
	g_autofree gchar *old_path = g_build_filename(top, SERIES_FOLDER, "Season 02", "Harbour Lights - 2x02 SDTV.mkv",
		NULL);
	g_autofree gchar *kept = g_build_filename(top, SERIES_FOLDER, "Season 02", "Harbour Lights - 2x01.mkv", NULL);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *e102 = ids_of(fx, series, 1, 2);
	g_autofree gchar *e201 = ids_of(fx, series, 2, 1);
	g_autofree gchar *e202 = ids_of(fx, series, 2, 2);
	g_autofree gchar *reason = NULL;
	gint64 old;
	gint64 import_id;

	exec(fx, "UPDATE series SET root_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT, shows, series);
	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x02.mkv", 0, e102);
	old = own_file_at(fx, shows, top, series, SERIES_FOLDER "/Season 02/Harbour Lights - 2x02 SDTV.mkv", 0, e202);
	exec(fx, "UPDATE series_file SET quality = 'sdtv' WHERE file_id = %" G_GINT64_FORMAT, old);
	own_file_at(fx, shows, top, series, SERIES_FOLDER "/Season 02/Harbour Lights - 2x01.mkv", 0, e201);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	g_assert_false(g_file_test(old_path, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(kept, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "t", "SELECT volume_id = %" G_GINT64_FORMAT " FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT
		" AND original_path = 'shows/" SERIES_FOLDER "/Season 02/Harbour Lights - 2x02 SDTV.mkv'", volume2, import_id);
	/* (A rename, on the download's own disk.) */
	assert_qf(fx, "t", "SELECT root_id = %" G_GINT64_FORMAT " AND mode = 'move' FROM import WHERE id = %"
		G_GINT64_FORMAT, fx->root_id, import_id);
	assert_qf(fx, "Harbour Lights/Season 02/" STORM_NAME, "SELECT string_agg(lf.rel_path, '|') FROM series_file_episode"
		" sfe JOIN library_file lf ON lf.id = sfe.file_id WHERE sfe.episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 2, 2));
	assert_qf(fx, "1", "SELECT count(*) FROM series_file_episode WHERE episode_id = %" G_GINT64_FORMAT,
		episode_id(fx, series, 2, 1));
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights in series (not in shows, the "
		"series' library folder), which holds 2 of its 4 episode files on disk; the others are in 1 other place.");
}

/* Spec: Past the 20,000 files read, the choice is made from the first
 * 20,000 in library file order, and the import says "at least". */
static void
test_own_folder_capped(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	g_autofree gchar *e101 = ids_of(fx, series, 1, 1);
	g_autofree gchar *reason = NULL;
	gint64 import_id;

	own_file(fx, series, "Harbour Lights (old)/Season 01/Harbour Lights - 1x01.mkv", 0, e101);
	own_file(fx, series, "Harbour Lights/Season 01/Harbour Lights - 1x02.mkv", 0, NULL);
	/* 19,999 more recorded in Harbour Lights (a scan would find them
	 * missing; the import does not scan). */
	exec(fx, "WITH lf AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec,"
		" ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation) SELECT %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ","
		" 'Harbour Lights/Season 01/extra ' || i || '.mkv', 'video', 1000, 1, 0, 1, 0, 9000000 + i, 1, false, false,"
		" false, 1, 1, 1 FROM generate_series(1, 19999) i RETURNING id)"
		" INSERT INTO series_file (file_id, series_id, quality, release_name) SELECT id, %" G_GINT64_FORMAT ","
		" 'webdl_1080p', 'extra' FROM lf", fx->root_id, fx->volume_id, series);
	import_id = import_storm(fx, series);
	assert_placed(fx, "Harbour Lights/Season 02/" STORM_NAME);
	reason = reason_of(fx, import_id);
	g_assert_cmpstr(reason, ==, "Imported into the series' own folder Harbour Lights, which holds at least 19999 of its "
		"more than 20000 episode files on disk.");
}

/* ── A series' files deleted (delete-with-files) ───────────────── */

#define FILES_E01 "Harbour Lights (2024) - S01E01 - Arrival [WEBDL-1080p].mkv"
#define FILES_E01_SUB "Harbour Lights (2024) - S01E01 - Arrival [WEBDL-1080p].en.srt"
#define FILES_E02 "Harbour Lights (2024) - S01E02 - Low Tide [WEBDL-1080p].mkv"
#define FILES_S02E01 "Harbour Lights (2024) - S02E01 - Breakwater [WEBDL-1080p].mkv"
#define FILES_SUB_TEXT "1\n00:00:01,000 --> 00:00:02,000\nAhoy.\n"

/* "{id}" of an episode. */
static gchar *
episode_set(
	Fixture *fx,
	gint64   series,
	gint     season,
	gint     number
){
	return g_strdup_printf("{%" G_GINT64_FORMAT "}", episode_id(fx, series, season, number));
}

/* A video file in @season's folder, found by a scan and linked to @episodes
 * ("{12,13}"); its library file id. */
static gint64
linked_in(
	Fixture     *fx,
	gint64       series,
	gint         season,
	const gchar *name,
	guint        seed,
	const gchar *episodes
){
	g_autofree gchar *dir = season_dir(fx, season);
	g_autofree gchar *path = g_build_filename(dir, name, NULL);
	gint64 id;

	write_media(path, EPISODE_LINE, 64 * 1024, seed);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	id = qi(fx, "SELECT id FROM library_file WHERE root_id = %" G_GINT64_FORMAT " AND base_name = '%s'", fx->root_id,
		name);
	exec(fx, "INSERT INTO series_file (file_id, series_id, quality, release_name) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", 'webdl_1080p', '%s')", id, series, name);
	exec(fx, "INSERT INTO series_file_episode (file_id, episode_id) SELECT %" G_GINT64_FORMAT ", unnest('%s'::bigint[])",
		id, episodes);
	return id;
}

static gchar *
in_season(
	Fixture     *fx,
	gint         season,
	const gchar *name
){
	g_autofree gchar *dir = season_dir(fx, season);

	return g_build_filename(dir, name, NULL);
}

static gchar *
recycled_at(
	Fixture     *fx,
	gint         season,
	const gchar *name
){
	g_autofree gchar *folder = g_strdup_printf("Season %02d", season);

	return g_build_filename(fx->disk, ".axis-recycle", "series", SERIES_FOLDER, folder, name, NULL);
}

static AxisImportTitleFiles *
files_review(
	Fixture *fx,
	gint64   series,
	gint     season
){
	AxisImportTitleFiles *plan = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_tv_files_review(fx->tv, series, season, &plan, &error));
	g_assert_no_error(error);
	g_assert_nonnull(plan);
	return plan;
}

/* The deletion as reviewed now; its job. */
static gint64
files_delete(
	Fixture  *fx,
	gint64    series,
	gint      season,
	gboolean  stop
){
	g_autoptr(AxisImportTitleFiles) review = files_review(fx, series, season);
	g_autoptr(AxisImportTitleFiles) plan = NULL;
	g_autoptr(GError) error = NULL;
	gboolean stale = TRUE;

	g_assert_null(review->busy);
	g_assert_true(axis_tv_files_delete(fx->tv, series, season, review->digest, stop, "root", &plan, &stale, &error));
	g_assert_no_error(error);
	g_assert_false(stale);
	g_assert_null(plan->busy);
	g_assert_cmpint(plan->job_id, >, 0);
	return plan->job_id;
}

/* The job's run, as its handler makes it, from its payload; the job marked
 * as ended. */
static void
files_run(
	Fixture                     *fx,
	gint64                       job,
	AxisImportTitleFilesReport  *report
){
	g_autofree gchar *text = q(fx, "SELECT payload::text FROM job WHERE id = %" G_GINT64_FORMAT, job);
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autoptr(GError) error = NULL;

	g_assert_nonnull(text);
	g_assert_true(json_parser_load_from_data(parser, text, -1, &error));
	g_assert_no_error(error);
	g_assert_true(axis_import_title_files_run(fx->import, json_node_get_object(json_parser_get_root(parser)), NULL,
		report, &error));
	g_assert_no_error(error);
	exec(fx, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE id = %" G_GINT64_FORMAT
		" AND state = 'queued'", job);
}

/*
 * delete-with-files, a season: its videos and their subtitles go into the
 * recycle folder of their disk, the very files; what else is in the folder
 * (an .nfo) stays and keeps the folder; the index drops what went at once;
 * the season is not monitored any more; the other season is not touched;
 * the history says who, how many, how big, and what stayed.
 */
static void
test_files_season(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportTitleFiles) plan = NULL;
	g_autofree gchar *e01 = in_season(fx, 1, FILES_E01);
	g_autofree gchar *sub = in_season(fx, 1, FILES_E01_SUB);
	g_autofree gchar *e02 = in_season(fx, 1, FILES_E02);
	g_autofree gchar *nfo = in_season(fx, 1, "season.nfo");
	g_autofree gchar *other = in_season(fx, 2, FILES_S02E01);
	g_autofree gchar *set1 = NULL;
	g_autofree gchar *set2 = NULL;
	g_autofree gchar *set3 = NULL;
	g_autofree gchar *event = NULL;
	gint64 series = add_series(fx);
	AxisImportTitleFilesReport report;
	guint64 inode;
	gint64 job;
	gint64 f1;
	gint64 f2;
	gint64 f3;

	set1 = episode_set(fx, series, 1, 1);
	set2 = episode_set(fx, series, 1, 2);
	set3 = episode_set(fx, series, 2, 1);
	write_text(sub, FILES_SUB_TEXT);
	write_text(nfo, "<season/>\n");
	f1 = linked_in(fx, series, 1, FILES_E01, 1, set1);
	f2 = linked_in(fx, series, 1, FILES_E02, 2, set2);
	f3 = linked_in(fx, series, 2, FILES_S02E01, 3, set3);
	inode = inode_at(e01);

	/* The review: two videos and a subtitle; the .nfo stays and is said. */
	plan = files_review(fx, series, 1);
	g_assert_null(plan->busy);
	g_assert_cmpuint(plan->take->len, ==, 3);
	g_assert_cmpuint(plan->n_videos, ==, 2);
	g_assert_cmpuint(plan->left->len, ==, 0);
	g_assert_cmpuint(plan->n_others, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(plan->others, 0), ==, SERIES_FOLDER "/Season 01/season.nfo");
	g_assert_cmpuint(plan->n_folders, ==, 1);
	g_assert_cmpstr(g_ptr_array_index(plan->folders, 0), ==, SERIES_FOLDER "/Season 01 in series");
	g_assert_cmpstr(plan->label, ==, "season 1 of Harbour Lights (2024)");
	g_assert_cmpuint(plan->disks->len, ==, 1);
	g_assert_cmpuint(((AxisImportTitleDisk *)g_ptr_array_index(plan->disks, 0))->files, ==, 3);
	g_assert_cmpint(plan->retention_s, >, 0);
	g_assert_cmpuint(strlen(plan->digest), ==, 32);
	/* Nothing was written by the review. */
	g_assert_true(g_file_test(e01, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = '" AXIS_IMPORT_TITLE_FILES_KIND "'");

	job = files_delete(fx, series, 1, TRUE);
	/* Queued, the season not monitored now; nothing moved yet. */
	assert_qf(fx, "queued|maintenance|import.title_files:tv:" , "SELECT state || '|' || queue || '|' ||"
		" left(dedupe_key, 22) FROM job WHERE id = %" G_GINT64_FORMAT, job);
	assert_qf(fx, "0", "SELECT count(*) FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " AND season_number = 1"
		" AND monitored", series);
	assert_qf(fx, "f", "SELECT monitored FROM series_season WHERE series_id = %" G_GINT64_FORMAT " AND number = 1", series);
	g_assert_true(g_file_test(e01, G_FILE_TEST_IS_REGULAR));
	/* A second review finds the deletion under way. */
	{
		g_autoptr(AxisImportTitleFiles) again = files_review(fx, series, 1);

		g_assert_nonnull(again->busy);
		assert_contains(again->busy, "under way already");
		g_assert_cmpint(again->job_id, ==, job);
	}

	memset(&report, 0, sizeof(report));
	files_run(fx, job, &report);
	g_assert_cmpuint(report.moved, ==, 3);
	g_assert_cmpuint(report.left, ==, 0);
	g_assert_false(report.stopped);
	g_assert_cmpuint(report.folders_removed, ==, 0);
	/* The very file in the recycle folder; its subtitle too; the .nfo and the
	 * folder stay; season 2 is untouched. */
	g_assert_false(g_file_test(e01, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(e02, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(sub, G_FILE_TEST_EXISTS));
	{
		g_autofree gchar *moved = recycled_at(fx, 1, FILES_E01);
		g_autofree gchar *moved_sub = recycled_at(fx, 1, FILES_E01_SUB);

		g_assert_cmpuint(inode_at(moved), ==, inode);
		g_assert_true(g_file_test(moved_sub, G_FILE_TEST_IS_REGULAR));
	}
	g_assert_true(g_file_test(nfo, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(other, G_FILE_TEST_IS_REGULAR));
	/* The index at once: no row for what went, so no "not found by the last
	 * scan"; the links with them; season 2's as it was. */
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")",
		f1, f2);
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE base_name = '" FILES_E01_SUB "'");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT, f3);
	assert_qf(fx, "0", "SELECT count(*) FROM series_file WHERE file_id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")",
		f1, f2);
	/* Recycled as a duplicate removed by hand is: kept, by root, with what it
	 * was a file of, to be put back (linked again) from Recycled duplicates. */
	assert_qf(fx, "3|3|3", "SELECT count(*) || '|' || count(*) FILTER (WHERE state = 'kept' AND by_user = 'root')"
		" || '|' || count(*) FILTER (WHERE remove_after > now()) FROM import_recycle WHERE import_id IS NULL");
	assert_qf(fx, "Harbour Lights (2024) S01E01", "SELECT label FROM import_recycle WHERE original_path LIKE"
		" '%%/" FILES_E01 "'");
	assert_qf(fx, "tv", "SELECT owner_module FROM import_recycle WHERE original_path LIKE '%%/" FILES_E01 "'");
	/* The history: who, how many, how big, where. */
	event = q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'hand_link'"
		" AND by_user = 'root' ORDER BY id DESC LIMIT 1", series);
	assert_contains(event, "The files of season 1 of Harbour Lights (2024) were deleted by root.");
	assert_contains(event, "3 files (");
	assert_contains(event, "went into the recycle folder of Disk one");
	assert_contains(event, "Folders that stay: " SERIES_FOLDER "/Season 01, which still holds 1 file (season.nfo)");
	assert_contains(report.text, "Recycled duplicates");
	axis_import_title_files_report_clear(&report);
	/* Season 2 can still be deleted; season 1 has nothing left to delete. */
	{
		g_autoptr(AxisImportTitleFiles) none = files_review(fx, series, 1);

		g_assert_cmpuint(none->take->len, ==, 0);
	}
}

/*
 * delete-with-files, a whole series: removed as Remove removes it, and all
 * its files go; each folder they were in goes once it is empty (the season
 * folders, then the series' folder), and never the library folder itself.
 */
static void
test_files_series(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *set1 = NULL;
	g_autofree gchar *set2 = NULL;
	g_autofree gchar *series_dir = g_build_filename(fx->shows, SERIES_FOLDER, NULL);
	g_autofree gchar *removed = NULL;
	g_autofree gchar *event = NULL;
	gint64 series = add_series(fx);
	gint64 title = qi(fx, "SELECT title_id FROM series WHERE id = %" G_GINT64_FORMAT, series);
	AxisImportTitleFilesReport report;
	gint64 job;

	set1 = episode_set(fx, series, 1, 1);
	set2 = episode_set(fx, series, 2, 1);
	linked_in(fx, series, 1, FILES_E01, 1, set1);
	linked_in(fx, series, 2, FILES_S02E01, 3, set2);
	job = files_delete(fx, series, -1, FALSE);
	/* The series is gone at once, as Remove leaves it; its event says so. */
	assert_qf(fx, "0", "SELECT count(*) FROM series WHERE id = %" G_GINT64_FORMAT, series);
	removed = q(fx, "SELECT text FROM series_event WHERE title_id = %" G_GINT64_FORMAT " AND kind = 'removed'"
		" ORDER BY id DESC LIMIT 1", title);
	assert_contains(removed, "Removed by root, with its files: 2 files (");

	memset(&report, 0, sizeof(report));
	files_run(fx, job, &report);
	g_assert_cmpuint(report.moved, ==, 2);
	g_assert_cmpuint(report.folders_removed, ==, 3);
	g_assert_false(g_file_test(series_dir, G_FILE_TEST_EXISTS));
	/* The library folder stays, even empty. */
	g_assert_true(g_file_test(fx->shows, G_FILE_TEST_IS_DIR));
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE root_id = %" G_GINT64_FORMAT, fx->root_id);
	/* Put back, a removed series' file goes back unlinked. */
	assert_qf(fx, "2|0", "SELECT count(*) || '|' || count(owner_module) FROM import_recycle WHERE import_id IS NULL");
	event = q(fx, "SELECT text FROM series_event WHERE title_id = %" G_GINT64_FORMAT " AND series_id IS NULL"
		" AND kind = 'removed' ORDER BY id DESC LIMIT 1", title);
	assert_contains(event, "The files of Harbour Lights (2024) were deleted by root. 2 files");
	assert_contains(event, "3 empty folders were removed.");
	axis_import_title_files_report_clear(&report);
}

/* A link with an extra name: a hard link from @path to a file beside the
 * library folder. */
static void
hard_link(
	Fixture     *fx,
	const gchar *path,
	const gchar *name
){
	g_autofree gchar *other = g_build_filename(fx->disk, name, NULL);

	g_assert_cmpint(link(path, other), ==, 0);
}

/*
 * delete-with-files: what is never taken.  A file that also holds an episode
 * of another season, a file with a second name on its disk (a hard link),
 * and a symbolic link named as a subtitle are left and named; a subtitle of
 * a video that stays stays; the folder that still holds them stays.
 */
static void
test_files_left(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportTitleFiles) plan = NULL;
	g_autofree gchar *set1 = NULL;
	g_autofree gchar *set2 = NULL;
	g_autofree gchar *both = NULL;
	g_autofree gchar *e01 = in_season(fx, 1, FILES_E01);
	g_autofree gchar *e02 = in_season(fx, 1, FILES_E02);
	g_autofree gchar *e04 = in_season(fx, 1, "Harbour Lights (2024) - S01E04-S02E01 [WEBDL-1080p].mkv");
	g_autofree gchar *e02_sub = in_season(fx, 1, "Harbour Lights (2024) - S01E02 - Low Tide [WEBDL-1080p].en.srt");
	g_autofree gchar *outside = g_build_filename(fx->disk, "outside.srt", NULL);
	g_autofree gchar *link_path = in_season(fx, 1, "Harbour Lights (2024) - S01E01 - Arrival [WEBDL-1080p].de.srt");
	g_autofree gchar *season = season_dir(fx, 1);
	g_autofree gchar *event = NULL;
	gint64 series = add_series(fx);
	AxisImportTitleFilesReport report;
	gint64 job;
	guint i;
	gboolean said_double = FALSE;
	gboolean said_link = FALSE;

	set1 = episode_set(fx, series, 1, 1);
	set2 = episode_set(fx, series, 1, 2);
	both = g_strdup_printf("{%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT "}", episode_id(fx, series, 1, 4),
		episode_id(fx, series, 2, 1));
	write_text(outside, FILES_SUB_TEXT);
	write_text(e02_sub, FILES_SUB_TEXT);
	g_assert_cmpint(g_mkdir_with_parents(season, 0755), ==, 0);
	g_assert_cmpint(symlink(outside, link_path), ==, 0);
	linked_in(fx, series, 1, FILES_E01, 1, set1);
	linked_in(fx, series, 1, FILES_E02, 2, set2);
	linked_in(fx, series, 1, "Harbour Lights (2024) - S01E04-S02E01 [WEBDL-1080p].mkv", 5, both);
	/* E02 gets a second name, as a download that still seeds has; the scan
	 * records it. */
	hard_link(fx, e02, "second-name.mkv");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	assert_qf(fx, "2", "SELECT nlink FROM library_file WHERE base_name = '" FILES_E02 "'");

	plan = files_review(fx, series, 1);
	g_assert_null(plan->busy);
	/* E01 alone goes (the link named as its subtitle is no subtitle). */
	g_assert_cmpuint(plan->take->len, ==, 1);
	g_assert_cmpuint(plan->left->len, ==, 2);
	for (i = 0; i < plan->left->len; i++) {
		const AxisImportTitleFile *f = g_ptr_array_index(plan->left, i);

		if (strstr(f->rel_path, "S01E04") != NULL) {
			g_assert_cmpstr(f->left, ==, "it also holds S02E01, which is not in this season");
			said_double = TRUE;
		} else if (strstr(f->rel_path, "S01E02") != NULL) {
			assert_contains(f->left, "another name on its disk (a hard link");
			said_link = TRUE;
		}
	}
	g_assert_true(said_double && said_link);
	/* E02's subtitle, the link and the double are what else is there. */
	g_assert_cmpuint(plan->n_others, ==, 2);

	job = files_delete(fx, series, 1, FALSE);
	/* Not stopped from monitoring: said in the history. */
	assert_qf(fx, "t", "SELECT monitored FROM series_season WHERE series_id = %" G_GINT64_FORMAT " AND number = 1", series);
	memset(&report, 0, sizeof(report));
	files_run(fx, job, &report);
	g_assert_cmpuint(report.moved, ==, 1);
	g_assert_false(g_file_test(e01, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(e02, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(e02_sub, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(e04, G_FILE_TEST_IS_REGULAR));
	/* The link is where it was, and not followed: its target is untouched. */
	g_assert_true(g_file_test(link_path, G_FILE_TEST_IS_SYMLINK));
	g_assert_true(g_file_test(outside, G_FILE_TEST_IS_REGULAR));
	event = q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'hand_link'"
		" AND text LIKE 'The files of%%' ORDER BY id DESC LIMIT 1", series);
	assert_contains(event, "1 file (");
	assert_contains(event, "Left by the review: ");
	assert_contains(event, "S01E04-S02E01 [WEBDL-1080p].mkv (it also holds S02E01, which is not in this season)");
	assert_contains(event, "a hard link");
	assert_contains(event, "Folders that stay: " SERIES_FOLDER "/Season 01, which still holds 4 files");
	axis_import_title_files_report_clear(&report);
}

/*
 * delete-with-files: nothing is deleted while a disk is away or storage is
 * read-only (the review says why, and a deletion asked for then does
 * nothing), while a download for the season is on the way, or when what was
 * reviewed changed (a new file of the season).
 */
static void
test_files_refused(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisImportTitleFiles) plan = NULL;
	g_autoptr(AxisImportTitleFiles) after = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *set1 = NULL;
	g_autofree gchar *set2 = NULL;
	g_autofree gchar *e01 = in_season(fx, 1, FILES_E01);
	g_autofree gchar *digest = NULL;
	gint64 series = add_series(fx);
	gboolean stale = FALSE;

	set1 = episode_set(fx, series, 1, 1);
	set2 = episode_set(fx, series, 1, 2);
	linked_in(fx, series, 1, FILES_E01, 1, set1);
	plan = files_review(fx, series, 1);
	g_assert_null(plan->busy);
	digest = g_strdup(plan->digest);
	g_clear_pointer(&plan, axis_import_title_files_free);

	/* Read-only storage. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	plan = files_review(fx, series, 1);
	assert_contains(plan->busy, "Read-only storage is on");
	g_assert_true(axis_tv_files_delete(fx->tv, series, 1, digest, TRUE, "root", &after, &stale, &error));
	g_assert_no_error(error);
	g_assert_false(stale);
	assert_contains(after->busy, "Read-only storage is on");
	g_clear_pointer(&after, axis_import_title_files_free);
	g_clear_pointer(&plan, axis_import_title_files_free);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;

	/* The disk away. */
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline*");
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
	plan = files_review(fx, series, 1);
	assert_contains(plan->busy, "The disk Disk one is offline");
	g_assert_true(axis_tv_files_delete(fx->tv, series, 1, digest, TRUE, "root", &after, &stale, &error));
	g_assert_no_error(error);
	assert_contains(after->busy, "offline");
	g_clear_pointer(&after, axis_import_title_files_free);
	g_clear_pointer(&plan, axis_import_title_files_free);
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);

	/* A download on the way for an episode of the season. */
	add_download(fx, series, "Harbour.Lights.S01E02.1080p.WEB-DL-GRP", "nzo_files_refused", set2);
	plan = files_review(fx, series, 1);
	assert_contains(plan->busy, "A download for S01E02 is on the way");
	g_clear_pointer(&plan, axis_import_title_files_free);
	exec(fx, "UPDATE series_grab SET closed_at = now(), close_reason = 'imported' WHERE series_id = %" G_GINT64_FORMAT,
		series);

	/* What was reviewed changed: a new file of the season. */
	linked_in(fx, series, 1, FILES_E02, 2, set2);
	g_assert_true(axis_tv_files_delete(fx->tv, series, 1, digest, TRUE, "root", &after, &stale, &error));
	g_assert_no_error(error);
	g_assert_true(stale);
	g_assert_cmpuint(after->take->len, ==, 2);
	/* Nothing done by any of them. */
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = '" AXIS_IMPORT_TITLE_FILES_KIND "'");
	assert_qf(fx, "t", "SELECT monitored FROM series_season WHERE series_id = %" G_GINT64_FORMAT " AND number = 1", series);
	g_assert_true(g_file_test(e01, G_FILE_TEST_IS_REGULAR));
}

static void
unplug_now(
	Fixture  *fx,
	gpointer  data
){
	g_autoptr(GError) error = NULL;

	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
}

/*
 * delete-with-files: a run that stops half-way (its disk goes away after the
 * first file) leaves a correct index (what went is gone from it, what stayed
 * is in it as it was), removes no folder, and says what remains; run again
 * once the disk is back, it takes the rest and only the rest.
 */
static void
test_files_midway(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *set1 = NULL;
	g_autofree gchar *set2 = NULL;
	g_autofree gchar *e01 = in_season(fx, 1, FILES_E01);
	g_autofree gchar *e02 = in_season(fx, 1, FILES_E02);
	g_autofree gchar *season = season_dir(fx, 1);
	g_autofree gchar *event = NULL;
	g_autoptr(GError) error = NULL;
	gint64 series = add_series(fx);
	AxisImportTitleFilesReport report;
	gint64 job;
	gint64 f2;

	set1 = episode_set(fx, series, 1, 1);
	set2 = episode_set(fx, series, 1, 2);
	linked_in(fx, series, 1, FILES_E01, 1, set1);
	f2 = linked_in(fx, series, 1, FILES_E02, 2, set2);
	job = files_delete(fx, series, 1, TRUE);

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline*");
	fx->hook.at = "title_files_moved";
	fx->hook.nth = 1;
	fx->hook.verdict = AXIS_IMPORT_HOOK_GO;
	fx->hook.then = unplug_now;
	memset(&report, 0, sizeof(report));
	files_run(fx, job, &report);
	g_assert_true(report.stopped);
	g_assert_cmpuint(report.moved, ==, 1);
	g_assert_cmpuint(report.remaining, ==, 1);
	g_assert_cmpuint(report.folders_removed, ==, 0);
	assert_contains(report.text, "stopped: the disk Disk one cannot be written now");
	assert_contains(report.text, "1 file was not looked at and stays where it was: retry the job");
	axis_import_title_files_report_clear(&report);
	fx->hook.at = NULL;
	fx->hook.then = NULL;
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	g_assert_true(axis_storage_check_volume(fx->t->storage, fx->volume_id, NULL, &error));
	g_assert_no_error(error);
	/* The index as the disk is: E01 gone from it, E02 in it, linked. */
	g_assert_false(g_file_test(e01, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(e02, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE base_name = '" FILES_E01 "'");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT, f2);
	event = q(fx, "SELECT text FROM series_event WHERE series_id = %" G_GINT64_FORMAT " AND kind = 'hand_link'"
		" AND text LIKE 'The deletion%%' ORDER BY id DESC LIMIT 1", series);
	assert_contains(event, "stopped");

	/* Again (as a retry runs the same job): the rest, and the empty folder. */
	exec(fx, "UPDATE job SET state = 'queued', finished_at = NULL WHERE id = %" G_GINT64_FORMAT, job);
	memset(&report, 0, sizeof(report));
	files_run(fx, job, &report);
	g_assert_false(report.stopped);
	g_assert_cmpuint(report.moved, ==, 1);
	g_assert_cmpuint(report.gone, ==, 1);
	g_assert_cmpuint(report.folders_removed, ==, 1);
	g_assert_false(g_file_test(e02, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(season, G_FILE_TEST_EXISTS));
	axis_import_title_files_report_clear(&report);
}

/* delete-with-files: a file linked again elsewhere after the review stays
 * (it holds an episode of another season by the time the job looks). */
static void
test_files_relinked(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *set1 = NULL;
	g_autofree gchar *e01 = in_season(fx, 1, FILES_E01);
	gint64 series = add_series(fx);
	AxisImportTitleFilesReport report;
	gint64 job;
	gint64 f1;

	set1 = episode_set(fx, series, 1, 1);
	f1 = linked_in(fx, series, 1, FILES_E01, 1, set1);
	job = files_delete(fx, series, 1, FALSE);
	exec(fx, "INSERT INTO series_file_episode (file_id, episode_id) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")",
		f1, episode_id(fx, series, 2, 1));
	memset(&report, 0, sizeof(report));
	files_run(fx, job, &report);
	g_assert_cmpuint(report.moved, ==, 0);
	g_assert_cmpuint(report.left, ==, 1);
	assert_contains(report.text, "(it holds an episode of another season now)");
	g_assert_true(g_file_test(e01, G_FILE_TEST_IS_REGULAR));
	axis_import_title_files_report_clear(&report);
}

/* A video at @rel in the TV folder, found by a scan, that identification
 * ties to @title in the unit at @unit (made if it is not there) and places
 * on no episode; its library file id. */
static gint64
tied_file(
	Fixture     *fx,
	gint64       title,
	const gchar *unit,
	const gchar *rel,
	guint        seed
){
	g_autofree gchar *path = g_build_filename(fx->shows, rel, NULL);
	gint64 file;
	gint64 identity;

	write_media(path, EPISODE_LINE, 64 * 1024, seed);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	file = qi(fx, "SELECT id FROM library_file WHERE root_id = %" G_GINT64_FORMAT " AND rel_path = '%s'", fx->root_id,
		rel);
	identity = qi(fx, "SELECT coalesce((SELECT id FROM library_identity WHERE root_id = %" G_GINT64_FORMAT
		" AND rel_path = '%s'), 0)", fx->root_id, unit);
	if (identity == 0)
		identity = qi(fx, "INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, title_id,"
			" linked_how) VALUES (%" G_GINT64_FORMAT ", '\\x00', 'folder', '%s', 'linked', %" G_GINT64_FORMAT ", 'auto')"
			" RETURNING id", fx->root_id, unit, title);
	exec(fx, "INSERT INTO library_identity_file (file_id, identity_id) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		")", file, identity);
	return file;
}

/*
 * fixes-1.0.1: a series removed with its files also takes the files that
 * identification ties to it and places on no episode (the series' page's
 * "Files on disk on no episode"), with the subtitle beside one; a season's
 * deletion leaves them and counts them; the job takes one only while
 * identification still ties it to the series, and so leaves one that was
 * tied to another title meanwhile.
 */
static void
test_files_no_episode(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *set1 = NULL;
	g_autofree gchar *extra = g_build_filename(fx->shows, SERIES_FOLDER, "Harbour Lights - Behind the Scenes.mkv",
		NULL);
	g_autofree gchar *extra_sub = g_build_filename(fx->shows, SERIES_FOLDER, "Harbour Lights - Behind the Scenes.en.srt",
		NULL);
	g_autofree gchar *blooper = g_build_filename(fx->shows, SERIES_FOLDER, "Harbour Lights - Bloopers.mkv", NULL);
	gint64 series = add_series(fx);
	gint64 title = qi(fx, "SELECT title_id FROM series WHERE id = %" G_GINT64_FORMAT, series);
	gint64 street = title_of(fx, AXIS_META_KIND_SERIES, "201");
	AxisImportTitleFilesReport report;
	guint count = 99;
	gint64 job;
	gint64 f_extra;
	gint64 f_blooper;
	guint i;
	guint no_item = 0;
	gboolean extra_taken = FALSE;
	g_autoptr(GError) error = NULL;

	set1 = episode_set(fx, series, 1, 1);
	linked_in(fx, series, 1, FILES_E01, 1, set1);
	write_text(extra_sub, FILES_SUB_TEXT);
	f_extra = tied_file(fx, title, SERIES_FOLDER, SERIES_FOLDER "/Harbour Lights - Behind the Scenes.mkv", 7);
	f_blooper = tied_file(fx, title, SERIES_FOLDER, SERIES_FOLDER "/Harbour Lights - Bloopers.mkv", 8);

	/* A season's deletion leaves them, and says how many there are. */
	{
		g_autoptr(AxisImportTitleFiles) season = files_review(fx, series, 1);

		for (i = 0; i < season->take->len; i++)
			g_assert_cmpint(((AxisImportTitleFile *)g_ptr_array_index(season->take, i))->library_file_id, !=, f_extra);
		g_assert_cmpuint(season->take->len, ==, 1);
	}
	g_assert_true(axis_tv_files_no_episode(fx->tv, series, &count, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(count, ==, 2);

	/* The whole series takes them, each marked as on no episode and as tied
	 * to the title, and the subtitle beside one with it. */
	{
		g_autoptr(AxisImportTitleFiles) plan = files_review(fx, series, -1);

		g_assert_null(plan->busy);
		g_assert_cmpuint(plan->take->len, ==, 4);
		g_assert_cmpuint(plan->n_videos, ==, 3);
		for (i = 0; i < plan->take->len; i++) {
			const AxisImportTitleFile *f = g_ptr_array_index(plan->take, i);

			no_item += f->no_item ? 1 : 0;
			if (f->library_file_id == f_extra) {
				extra_taken = TRUE;
				g_assert_cmpint(f->tied_title_id, ==, title);
			}
		}
		g_assert_true(extra_taken);
		g_assert_cmpuint(no_item, ==, 3);
	}
	job = files_delete(fx, series, -1, FALSE);
	assert_qf(fx, "t", "SELECT (payload->'files') @> '[{\"no_item\": true, \"tied\": %" G_GINT64_FORMAT "}]'"
		" FROM job WHERE id = %" G_GINT64_FORMAT, title, job);
	/* Meanwhile identification ties the bloopers to another title. */
	exec(fx, "WITH n AS (INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, title_id,"
		" linked_how) VALUES (%" G_GINT64_FORMAT ", '\\x01', 'file', '%s', 'linked', %" G_GINT64_FORMAT ", 'chosen')"
		" RETURNING id) UPDATE library_identity_file SET identity_id = (SELECT id FROM n) WHERE file_id = %"
		G_GINT64_FORMAT, fx->root_id, SERIES_FOLDER "/Harbour Lights - Bloopers.mkv", street, f_blooper);

	memset(&report, 0, sizeof(report));
	files_run(fx, job, &report);
	g_assert_cmpuint(report.moved, ==, 3);
	g_assert_cmpuint(report.left, ==, 1);
	assert_contains(report.text, "(Identify no longer ties it to this title)");
	g_assert_false(g_file_test(extra, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(extra_sub, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(blooper, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, f_extra);
	axis_import_title_files_report_clear(&report);
}

/*
 * fixes-1.0.1: the files of a series on disk that Axis does not manage, by
 * its title: every video identification ties to it goes, with no series in
 * Axis to remove; one that a series managed meanwhile links stays.
 */
static void
test_files_on_disk(Fixture *fx, gconstpointer data)
{
	gint64 street = title_of(fx, AXIS_META_KIND_SERIES, "201");
	g_autoptr(AxisImportTitleFiles) review = NULL;
	g_autoptr(AxisImportTitleFiles) plan = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = g_build_filename(fx->shows, "Fixture Street (2021)/Season 01/Fixture Street - S01E01.mkv",
		NULL);
	g_autofree gchar *second = g_build_filename(fx->shows, "Fixture Street (2021)/Season 01/Fixture Street - S01E02.mkv",
		NULL);
	AxisImportTitleFilesReport report;
	gboolean stale = TRUE;
	gint64 f2;

	tied_file(fx, street, "Fixture Street (2021)", "Fixture Street (2021)/Season 01/Fixture Street - S01E01.mkv", 11);
	f2 = tied_file(fx, street, "Fixture Street (2021)", "Fixture Street (2021)/Season 01/Fixture Street - S01E02.mkv",
		12);
	g_assert_true(axis_tv_disk_files_review(fx->tv, street, &review, &error));
	g_assert_no_error(error);
	g_assert_null(review->busy);
	g_assert_cmpuint(review->take->len, ==, 2);
	g_assert_cmpint(review->owner_id, ==, 0);
	g_assert_cmpint(review->title_id, ==, street);
	g_assert_true(axis_tv_disk_files_delete(fx->tv, street, review->digest, "root", &plan, &stale, &error));
	g_assert_no_error(error);
	g_assert_false(stale);
	g_assert_cmpint(plan->job_id, >, 0);
	{
		g_autofree gchar *key = g_strdup_printf("import.title_files:tv:title-%" G_GINT64_FORMAT, street);

		assert_qf(fx, key, "SELECT dedupe_key FROM job WHERE id = %" G_GINT64_FORMAT, plan->job_id);
	}
	/* A second review finds the deletion under way. */
	{
		g_autoptr(AxisImportTitleFiles) again = NULL;

		g_assert_true(axis_tv_disk_files_review(fx->tv, street, &again, &error));
		g_assert_nonnull(again->busy);
	}
	/* Managed meanwhile, its second file linked to the series: it stays. */
	{
		gint64 managed = add_series_full(fx, "201", AXIS_TV_MONITOR_NONE, FALSE, FALSE);

		exec(fx, "INSERT INTO series_file (file_id, series_id, quality, release_name) VALUES (%" G_GINT64_FORMAT ", %"
			G_GINT64_FORMAT ", 'webdl_1080p', 'Fixture Street - S01E02')", f2, managed);
	}
	memset(&report, 0, sizeof(report));
	files_run(fx, plan->job_id, &report);
	g_assert_cmpuint(report.moved, ==, 1);
	g_assert_cmpuint(report.left, ==, 1);
	assert_contains(report.text, "it is a file of Fixture Street");
	g_assert_false(g_file_test(first, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(second, G_FILE_TEST_IS_REGULAR));
	axis_import_title_files_report_clear(&report);
	/* Not a series on disk: a managed series' title. */
	{
		g_autoptr(AxisImportTitleFiles) none = NULL;

		g_assert_false(axis_tv_disk_files_review(fx->tv, street, &none, &error));
		g_assert_error(error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND);
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	axis_test_sandbox_enforce();
#define ADD(path, func) AXIS_TEST_ADD_DB_CASE(path, Fixture, NULL, func)
	ADD("/tv/anime/batch-files", test_anime_batch_files);
	ADD("/tv/anime/asks", test_anime_asks);
	AXIS_TEST_ADD_DB_CASE("/tv/anime/asks-native", Fixture, GUINT_TO_POINTER(NATIVE_ONLY), test_anime_asks_native);
	ADD("/tv/anime/batch", test_anime_batch);
	ADD("/tv/anime/search", test_anime_search);
	ADD("/tv/anime/import", test_anime_import);
	ADD("/tv/anime/place-by-name", test_anime_place_by_name);
	ADD("/tv/duplicates", test_duplicates);
	ADD("/tv/duplicates-shared-file", test_duplicates_shared_file);
	ADD("/tv/duplicates-relinked", test_duplicates_relinked);
	ADD("/tv/duplicates-converting", test_duplicates_converting);
	ADD("/tv/files/season", test_files_season);
	ADD("/tv/files/series", test_files_series);
	ADD("/tv/files/left", test_files_left);
	ADD("/tv/files/refused", test_files_refused);
	ADD("/tv/files/midway", test_files_midway);
	ADD("/tv/files/relinked", test_files_relinked);
	ADD("/tv/files/no-episode", test_files_no_episode);
	ADD("/tv/files/on-disk", test_files_on_disk);
	ADD("/tv/assign-import", test_assign_import);
	ADD("/tv/assign-again-keeps-placed", test_assign_again_keeps_placed);
	ADD("/tv/assign-left-alone-not-imported", test_assign_left_alone_not_imported);
	ADD("/tv/assign-tick-stale-blocks", test_assign_tick_stale_blocks);
	ADD("/tv/assign-clears-overrides", test_assign_clears_overrides);
	ADD("/tv/assign-again-keeps-published", test_assign_again_keeps_published);
	ADD("/tv/add", test_add);
	ADD("/tv/plugin-search", test_plugin_search);
	ADD("/tv/whole-monitoring", test_whole_monitoring);
	ADD("/tv/metadata", test_metadata);
	ADD("/tv/end-to-end", test_end_to_end);
	AXIS_TEST_ADD_DB_CASE("/tv/end-to-end-native", Fixture, GUINT_TO_POINTER(NATIVE_ONLY), test_end_to_end_native);
	ADD("/tv/season-pack", test_season_pack);
	ADD("/tv/season-pack/parts", test_season_parts);
	ADD("/tv/season-pack/shapes-not-season", test_season_shapes_search);
	ADD("/tv/search/other-episodes-only", test_search_other_episodes_only);
	ADD("/tv/search/other-title-only", test_search_other_title_only);
	ADD("/tv/search/other-episodes-and-rejected", test_search_other_episodes_and_rejected);
	ADD("/tv/search/season-episodes-only", test_search_season_episodes_only);
	ADD("/tv/pack-fits", test_pack_fits);
	ADD("/tv/pack-threshold", test_pack_threshold);
	ADD("/tv/pack-over-one-release-limit", test_pack_over_one_release_limit);
	ADD("/tv/pack-over-four-times-the-limit", test_pack_over_four_times_the_limit);
	ADD("/tv/profile-change/season-again", test_profile_change_season_again);
	ADD("/tv/profile-change/person", test_profile_change_person);
	ADD("/tv/profile-change/running", test_profile_change_running);
	ADD("/tv/profile-change/again-once", test_profile_change_again_once);
	ADD("/tv/profile-change/held-running", test_profile_change_held_running);
	ADD("/tv/profile-change/offline", test_profile_change_offline);
	ADD("/tv/profile-change/second-change", test_profile_change_second_change);
	ADD("/tv/profile-change/second-change-held", test_profile_change_second_change_held);
	ADD("/tv/profile-change/offline-person", test_profile_change_offline_person);
	ADD("/tv/profile-change/offline-held", test_profile_change_offline_held);
	ADD("/tv/schedule/reads-what-can-be-due", test_schedule_reads_what_can_be_due);
	ADD("/tv/prune-keeps-episode-latest", test_prune_keeps_episode_latest);
	ADD("/tv/schedule/keeps-the-best", test_schedule_keeps_the_best);
	g_test_add_func("/tv/schedule/sync-batch", test_sync_batch);
	ADD("/tv/schedule/sync-paced", test_sync_paced);
	ADD("/tv/double-episode", test_double_episode);
	ADD("/tv/double-episode-over-one-release-limit", test_double_episode_over_one_release_limit);
	ADD("/tv/race", test_race);
	ADD("/tv/mismatch", test_mismatch);
	ADD("/tv/same-name", test_same_name);
	ADD("/tv/same-name-identifier", test_same_name_identifier);
	ADD("/tv/same-name-year-outweighs-identifier", test_same_name_year_outweighs_identifier);
	ADD("/tv/air-delay", test_air_delay);
	ADD("/tv/wait/episode", test_wait_episode);
	ADD("/tv/wait/repaced", test_wait_repaced);
	ADD("/tv/failure", test_failure);
	ADD("/tv/import/extra", test_import_extra);
	ADD("/tv/import/folder-large-file", test_import_folder_large_file);
	AXIS_TEST_ADD_DB_CASE("/tv/import/folder-bare-file", Fixture, "bare", test_import_folder_large_file);
	AXIS_TEST_ADD_DB_CASE("/tv/import/folder-archive-hardlink", Fixture, AXIS_IMPORT_TAKE_HARDLINK,
		test_import_folder_large_file);
	AXIS_TEST_ADD_DB_CASE("/tv/import/folder-archive-move", Fixture, AXIS_IMPORT_TAKE_MOVE,
		test_import_folder_large_file);
	ADD("/tv/import/group-prefixed", test_import_group_prefixed);
	ADD("/tv/import/blocked", test_import_blocked);
	ADD("/tv/import/fake-release", test_import_fake_release);
	ADD("/tv/import/program-marker", test_import_program_marker);
	ADD("/tv/import/program-lure", test_import_program_lure);
	ADD("/tv/import/runtime-episode", test_import_runtime_episode);
	ADD("/tv/import/upgrade", test_import_upgrade);
	ADD("/tv/import/upgrade-refused-late", test_import_upgrade_refused_late);
	ADD("/tv/import/keeps-double", test_import_keeps_double);
	ADD("/tv/import/double-waits-for-all", test_import_double_waits_for_all);
	ADD("/tv/import/resume-retires-what-was-decided", test_import_resume_retires_what_was_decided);
	ADD("/tv/import/upgrade-of-a-brought-file", test_upgrade_of_brought);
	ADD("/tv/import/pack-over-brought-files", test_pack_over_brought);
	ADD("/tv/hand-grab-import", test_hand_grab_import);
	ADD("/tv/hand-grab-claimed", test_hand_grab_claimed);
	ADD("/tv/hand-grab-numbering", test_hand_grab_numbering);
	ADD("/tv/person-only-beside", test_person_only_beside);
	ADD("/tv/hand-grab-follow", test_hand_grab_follow);
	ADD("/tv/import/partial", test_import_partial);
	ADD("/tv/import/three-stranded", test_import_three_stranded);
	ADD("/tv/import/partial-torrent", test_import_partial_torrent);
	ADD("/tv/import/partial-torrent-moved", test_import_partial_torrent_moved);
	ADD("/tv/delete-download", test_delete_download_partial_pack);
	ADD("/tv/import/season-folder-renamed", test_import_season_folder_renamed);
	ADD("/tv/import/crash", test_import_crash);
	ADD("/tv/forced-import", test_forced_import);
	ADD("/tv/forced-one-file", test_forced_one_file);
	ADD("/tv/forced-mixed-foreign", test_forced_mixed_foreign);
	ADD("/tv/forced-assign-wait", test_forced_assign_wait);
	ADD("/tv/forced-multi-season", test_forced_multi_season);
	ADD("/tv/forced-multi-season-picks", test_forced_multi_season_picks);
	ADD("/tv/kept-by-hand", test_kept_by_hand);
	ADD("/tv/brought-and-never", test_brought_and_never);
	ADD("/tv/replace-stray-download", test_replace_stray);
	ADD("/tv/stray-download-not-searched", test_stray_download_not_searched);
	ADD("/tv/file-arrives-during-search", test_file_arrives_during_search);
	ADD("/tv/anyway/fills-missing-episode", test_anyway_fills_missing);
	ADD("/tv/anyway/fills-nothing-new", test_anyway_fills_nothing);
	ADD("/tv/anyway/pack", test_anyway_pack);
	ADD("/tv/anyway/profile-unchanged", test_anyway_profile_unchanged);
	ADD("/tv/anyway/accepted-then-kept", test_anyway_accepted_then_kept);
	ADD("/tv/anyway/more-files-than-read", test_anyway_more_files);
	ADD("/tv/anyway/file-arrives-after-grab", test_anyway_file_arrives);
	ADD("/tv/anyway/profile-keeps-every-file", test_anyway_profile_keeps_all);
	ADD("/tv/anyway/unclaimed-episode", test_anyway_unclaimed_episode);
	ADD("/tv/fill/season", test_fill_season);
	ADD("/tv/fill/one-hole", test_fill_one_hole);
	ADD("/tv/fill/share", test_fill_share);
	ADD("/tv/fill/off", test_fill_off);
	ADD("/tv/fill/keeps-every-file", test_fill_keeps_every_file);
	ADD("/tv/fill/refused", test_fill_refused);
	ADD("/tv/fill/double-episode", test_fill_double);
	ADD("/tv/fill/falls-back", test_fill_falls_back);
	ADD("/tv/fill/person-and-profile", test_fill_person_and_profile);
	ADD("/tv/fill/import-wanted", test_fill_import_wanted);
	ADD("/tv/fill/one-click", test_fill_one_click);
	ADD("/tv/fill/marked", test_fill_marked);
	ADD("/tv/fill/suspected", test_fill_suspected);
	ADD("/tv/fill/waiting", test_fill_waiting);
	ADD("/tv/fill/waiting-never", test_fill_waiting_never);
	ADD("/tv/fill/stored", test_fill_stored);
	ADD("/tv/fill/had-before-fills-now", test_fill_had_before_fills_now);
	ADD("/tv/fill/series-scope-held", test_fill_series_scope_held);
	ADD("/tv/season-pack/held", test_season_pack_held);
	ADD("/tv/fill/anime-range", test_fill_anime_range);
	ADD("/tv/own-folder/none", test_own_folder_none);
	ADD("/tv/own-folder/one", test_own_folder_one);
	ADD("/tv/own-folder/season-spelling", test_own_folder_season_spelling);
	ADD("/tv/own-folder/most-files", test_own_folder_most_files);
	ADD("/tv/own-folder/tie-not-axis", test_own_folder_tie_not_axis);
	ADD("/tv/own-folder/tie-newest", test_own_folder_tie_newest);
	ADD("/tv/own-folder/shared", test_own_folder_shared);
	ADD("/tv/own-folder/shared-identified", test_own_folder_shared_identified);
	ADD("/tv/own-folder/loose", test_own_folder_loose);
	ADD("/tv/own-folder/not-utf8", test_own_folder_not_utf8);
	ADD("/tv/own-folder/season-pack", test_own_folder_season_pack);
	ADD("/tv/own-folder/double-episode", test_own_folder_double_episode);
	ADD("/tv/own-folder/resumed", test_own_folder_resumed);
	ADD("/tv/own-folder/resumed-elsewhere", test_own_folder_resumed_elsewhere);
	ADD("/tv/own-folder/replace-across", test_own_folder_replace_across);
	ADD("/tv/own-folder/symlink", test_own_folder_symlink);
	ADD("/tv/own-folder/gone", test_own_folder_gone);
	ADD("/tv/own-folder/shared-axis-folder", test_own_folder_shared_axis_folder);
	ADD("/tv/own-folder/chosen-when-held", test_own_folder_chosen_when_held);
	ADD("/tv/own-folder/resumed-season-folder", test_own_folder_resumed_season_folder);
	ADD("/tv/own-folder/foreign-id", test_own_folder_foreign_id);
	ADD("/tv/own-folder/foreign-id-other", test_own_folder_foreign_id_other);
	ADD("/tv/own-folder/next-candidate", test_own_folder_next_candidate);
	ADD("/tv/own-folder/tie-root", test_own_folder_tie_root);
	ADD("/tv/own-folder/tie-name", test_own_folder_tie_name);
	ADD("/tv/own-folder/shared-movie", test_own_folder_shared_movie);
	ADD("/tv/own-folder/specials", test_own_folder_specials);
	ADD("/tv/own-folder/partial", test_own_folder_partial);
	ADD("/tv/own-folder/two-disks", test_own_folder_two_disks);
	ADD("/tv/own-folder/capped", test_own_folder_capped);
	g_test_add_func("/tv/unit/keeps-words", test_keeps_words);
	g_test_add_func("/tv/unit/fill-words", test_fill_words);
#undef ADD
	return g_test_run();
}
