/*
 * axis-test-soulseek.h - the fixture of the tests of Soulseek's source
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A database, a Music folder, the stand-in slskd with its downloads folder,
 * MusicBrainz's stand-in, and a Newznab stand-in where a test asks for one.
 * The source's clock is moved by the test, and its waits are cut to hundredths.
 * Included by tests/test-music-soulseek.c and tests/test-music-soulseek-fetch.c,
 * each of which uses its own part of it.  Every name here is made up.
 */

#ifndef AXIS_TEST_SOULSEEK_H
#define AXIS_TEST_SOULSEEK_H

#include <glib.h>
#include <string.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-library.h"
#include "axis-test-musicbrainz.h"
#include "axis-test-newznab.h"
#include "axis-test-slskd.h"
#include "axis-test-storage.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "download/axis-download-slskd.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-newznab.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-musicbrainz-parse.h"
#include "modules/music/axis-music.h"
#include "modules/music/axis-music-soulseek.h"
#include "probe/axis-probe.h"
#include "storage/axis-storage.h"

/* (Each program uses its part.) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"

#define KEY     "made-up-slskd-key-2f6b8c31d0"
#define NZB_KEY "fixture-key-music-9d17"
#define POST    "POST /api/v0/searches"
#define STATE   "GET /api/v0/application"
#define DROP    "DELETE /api/v0/searches/{id}"
#define CANCEL  "PUT /api/v0/searches/{id}"
#define MINUTE  60
#define HOUR    3600

#define ONE_PEER "[{\"username\":\"made-up peer\",\"hasFreeUploadSlot\":false,\"queueLength\":900,\"files\":[" \
	"{\"filename\":\"Made Up\\\\01 - One Song.flac\",\"size\":30000000}]}]"

typedef struct
{
	AxisTestLibrary      *t;
	gchar                *disk;
	gchar                *folder;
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
	AxisTestNewznab      *nzb;
	AxisTestDownloadFake *fake;
	AxisTestSlskd        *slskd;
	gint64                client_id;
	gint64                ahead;	/* seconds the source's clock is ahead */
	guint                 n_albums;
	AxisProbe            *probe;
	AxisImport           *import;
	gchar                *ffprobe[2];
	AxisMusic            *first;	/* the one the registry has, after a restart */
} Fixture;

static AxisModuleInfo meta_stand_in;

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

static gint64
add_slskd(
	Fixture     *fx,
	const gchar *name
){
	AxisDownloadClientSpec spec;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	memset(&spec, 0, sizeof(spec));
	spec.name = name;
	spec.kind = AXIS_DOWNLOAD_SLSKD_NAME;
	spec.address = fx->slskd->base;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = TRUE;
	spec.secret = KEY;
	spec.downloads_folder = "/app/downloads";
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, &id, &error));
	g_assert_no_error(error);
	return id;
}

static AxisMusic *
music_new(Fixture *fx)
{
	AxisMusic *music = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);

	axis_music_soulseek_set_waits(music, 1);
	return music;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisIndexerTuning indexer_tuning;
	AxisDownloadTuning download_tuning;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_download_slskd_forget();
	fx->t = axis_test_library_new(8);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
	fx->folder = g_build_filename(fx->disk, "slskd", NULL);
	axis_test_storage_mkdir(fx->folder);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->mb = axis_test_musicbrainz_new();
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->mb->info, &error));
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_newznab_kind(), &error));
	memset(&indexer_tuning, 0, sizeof(indexer_tuning));
	indexer_tuning.request_timeout_ms = 3000;
	indexer_tuning.wait_ms = 5000;
	axis_indexers_set_tuning(fx->indexers, &indexer_tuning);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_download_slskd_kind(), &error));
	memset(&download_tuning, 0, sizeof(download_tuning));
	download_tuning.request_timeout_ms = 1500;
	download_tuning.peer_waits_percent = 1;
	axis_downloads_set_tuning(fx->downloads, &download_tuning);
	fx->music = music_new(fx);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->ffprobe[0] = g_find_program_in_path("ffprobe");
	if (fx->ffprobe[0] != NULL) {
		AxisProbeTuning probe_tuning;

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
	fx->slskd = axis_test_slskd_new(KEY, fx->folder);
	fx->slskd->logged_in = TRUE;
	axis_test_slskd_set(&fx->slskd->search_answers, ONE_PEER);
	fx->slskd->search_responses = 1;
	fx->client_id = add_slskd(fx, "Made up slskd");
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	(void)data;
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	if (fx->first != NULL) {
		axis_music_stop(fx->music);
		axis_music_unref(fx->music);
		fx->music = fx->first;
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
	axis_test_newznab_free(fx->nzb);
	axis_test_download_fake_free(fx->fake);
	axis_test_slskd_free(fx->slskd);
	axis_meta_unref(fx->meta);
	axis_test_musicbrainz_free(fx->mb);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->ffprobe[0]);
	g_free(fx->disk);
	g_free(fx->folder);
	axis_test_library_free(fx->t);
	axis_download_slskd_forget();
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
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->t->db, sql);
}

static gint64
number(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->t->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

/* A person's yes to the account of the slskd that is chosen now, as the page gives
 * it: read first, then confirmed as it was read. */
static gboolean
confirm_account(
	AxisMusic  *music,
	GError    **error
){
	g_autoptr(AxisMusicSoulseek) shown = NULL;
	gboolean confirmed = FALSE;

	return axis_music_soulseek_get(music, &shown, error) &&
		axis_music_soulseek_confirm_account(music, shown, "root", &confirmed, error) && confirmed;
}

/* Switched on, the client chosen and its account confirmed. */
static void
ready(
	Fixture  *fx,
	gboolean  schedule
){
	g_autoptr(GError) error = NULL;

	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "true");
	if (schedule)
		set(fx, AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE, "true");
	g_assert_true(axis_music_soulseek_choose_client(fx->music, fx->client_id, &error));
	g_assert_true(confirm_account(fx->music, &error));
	g_assert_no_error(error);
}

/* A wanted album with one release, as a search of it would find it. */
static gint64
album(Fixture *fx)
{
	guint n = ++fx->n_albums;
	g_autofree gchar *id = q(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, provider, provider_id) VALUES"
		" ('album', 'Made Up Album %u', 2001, 'musicbrainz', '00000000-0000-4000-8000-%012u') RETURNING id),"
		" r AS (INSERT INTO meta_music_release (title_id, mbid, title, status, media_count, track_count)"
		"  SELECT id, '00000000-0000-4000-9000-%012u', 'Made Up Album %u', 'official', 1, 10 FROM t)"
		" INSERT INTO music_album (title_id, profile_id, root_id) SELECT t.id, (SELECT id FROM music_profile"
		"  WHERE name = 'Lossless'), %" G_GINT64_FORMAT " FROM t RETURNING id", n, n, n, n, fx->root_id);

	return g_ascii_strtoll(id, NULL, 10);
}

static void
step(
	Fixture *fx,
	gint64   seconds
){
	fx->ahead += seconds;
	axis_music_soulseek_set_clock(fx->music, fx->ahead);
}

/* The search of @album_id, of @cause, asks; whether it is asked (later), and
 * the words of why not through @why. */
static gboolean
ask_why(
	Fixture      *fx,
	gint64        album_id,
	const gchar  *cause,
	gchar       **why
){
	AxisMusicSoulseekAsked asked;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *title = q(fx, "SELECT t.title FROM music_album a JOIN meta_title t ON t.id = a.title_id WHERE a.id = %"
		G_GINT64_FORMAT, album_id);
	gboolean later;

	g_assert_true(axis_music_soulseek_ask(fx->music, album_id, "Made Up Artist", title, cause, NULL, FALSE, &asked,
		&error));
	g_assert_no_error(error);
	later = asked.later;
	if (why != NULL)
		*why = g_strdup(asked.not_asked);
	axis_music_soulseek_asked_clear(&asked);
	return later;
}

static gboolean
ask(
	Fixture     *fx,
	gint64       album_id,
	const gchar *cause
){
	return ask_why(fx, album_id, cause, NULL);
}

static gint64
turn(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gint64 next_ms = 0;

	g_assert_true(axis_music_soulseek_turn(fx->music, NULL, &next_ms, &error));
	g_assert_no_error(error);
	return next_ms;
}

static void
look(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_soulseek_look(fx->music, NULL, &error));
	g_assert_no_error(error);
}

/* @minutes of looking, once a minute, as the job does. */
static void
watch(
	Fixture *fx,
	guint    minutes
){
	guint i;

	for (i = 0; i < minutes; i++) {
		step(fx, MINUTE);
		look(fx);
	}
}

static guint
posts(Fixture *fx)
{
	return axis_test_slskd_count(fx->slskd, POST);
}

/* The state of the album's latest row at the source, with what it waits for. */
static void
assert_row(
	Fixture     *fx,
	gint64       album_id,
	const gchar *expected
){
	g_autofree gchar *now = q(fx, "SELECT coalesce((SELECT state || coalesce(' ' || waits, '') FROM music_soulseek_search"
		" WHERE album_id = %" G_GINT64_FORMAT " ORDER BY id DESC LIMIT 1), 'none')", album_id);

	g_assert_cmpstr(now, ==, expected);
}

/* The kind of the stop, "" for none. */
static void
assert_stop(
	Fixture     *fx,
	const gchar *expected
){
	g_autofree gchar *kind = q(fx, "SELECT coalesce(stop_kind, '') FROM music_soulseek_source");

	g_assert_cmpstr(kind, ==, expected);
}

/* Whether a day at half the budget began. */
static gboolean
halved(Fixture *fx)
{
	return number(fx, "SELECT (half_until IS NOT NULL)::int FROM music_soulseek_source") == 1;
}

/* A queued album search of @cause. */
static gint64
queued(
	Fixture     *fx,
	gint64       album_id,
	const gchar *cause
){
	g_autofree gchar *n = q(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "' AND state = 'queued'"
		" AND (payload->>'album')::bigint = %" G_GINT64_FORMAT " AND payload->>'cause' = '%s'", album_id, cause);

	return g_ascii_strtoll(n, NULL, 10);
}

/* Queued album searches are over (none runs here). */
static void
forget_jobs(Fixture *fx)
{
	axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE state = 'queued'");
}

/* @n searches used up, @ago seconds before the source's now. */
static void
used(
	Fixture  *fx,
	guint     n,
	gint64    ago,
	gboolean  person
){
	g_autofree gchar *sql = g_strdup_printf("INSERT INTO music_soulseek_use (kind, person, at) SELECT 'search', %s, now()"
		" + interval '1 second' * %" G_GINT64_FORMAT " FROM generate_series(1, %u)", person ? "true" : "false",
		fx->ahead - ago, n);

	axis_test_db_exec(fx->t->db, sql);
}

/* The source's clock put @seconds after the next 00:00 UTC. */
static void
after_midnight(
	Fixture *fx,
	gint64   seconds
){
	gint64 now = g_get_real_time() / G_USEC_PER_SEC + fx->ahead;

	step(fx, 86400 - now % 86400 + seconds);
}

static gchar *
resume(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	gchar *problem = NULL;

	g_assert_true(axis_music_soulseek_resume(fx->music, "root", NULL, &problem, &error));
	g_assert_no_error(error);
	return problem;
}

/* A person's search of a new album made and read, past every wait: whether it
 * went out. */
static gboolean
goes_out(Fixture *fx)
{
	guint before = posts(fx);
	gint64 id = album(fx);
	gboolean out;

	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	out = posts(fx) > before;
	if (!out)
		axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET state = 'dropped', ended_at = now(), waits = NULL,"
			" next_at = NULL WHERE state = 'queued'");
	return out;
}

/* ── An album's whole search ────────────────────────────────────── */

static const gchar music_caps[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<caps><limits max=\"100\" default=\"50\"/>"
	"<searching><search available=\"yes\" supportedParams=\"q\"/>"
	"<music-search available=\"yes\" supportedParams=\"q,artist,album\"/></searching>"
	"<categories><category id=\"3000\" name=\"Audio\"><subcat id=\"3010\" name=\"MP3\"/>"
	"<subcat id=\"3040\" name=\"Lossless\"/></category></categories></caps>\n";

/* A Usenet indexer whose one release of Copperfen Nights is of @format ("FLAC",
 * "MP3 320"), none with %NULL, and a client. */
static void
usenet(
	Fixture     *fx,
	const gchar *format
){
	gboolean flac = g_strcmp0(format, "FLAC") == 0;
	g_autoptr(GDateTime) now = g_date_time_new_now_utc();
	g_autoptr(GDateTime) then = g_date_time_add_hours(now, -5);
	g_autofree gchar *date = g_date_time_format(then, "%a, %d %b %Y %H:%M:%S +0000");
	g_autofree gchar *item = format == NULL ? g_strdup("") : g_strdup_printf("<item><title>Bo Sample - Copperfen Nights "
		"(2019) [%s]</title><guid isPermaLink=\"true\">@ORIGIN@/details/one</guid>"
		"<link>@FILES@@BASE@/api?t=get&amp;id=one&amp;apikey=@KEY@</link><pubDate>%s</pubDate>"
		"<enclosure url=\"@FILES@@BASE@/api?t=get&amp;id=one&amp;apikey=@KEY@\" length=\"%d\""
		" type=\"application/x-nzb\"/><newznab:attr name=\"category\" value=\"%d\"/>"
		"<newznab:attr name=\"size\" value=\"%d\"/></item>", format, date, flac ? 300000000 : 90000000,
		flac ? 3040 : 3010, flac ? 300000000 : 90000000);
	g_autofree gchar *feed = axis_test_newznab_feed(item, 0, 0, 0, 0);
	g_autofree gchar *base = NULL;
	g_autofree gchar *client = NULL;
	g_autoptr(GError) error = NULL;
	AxisIndexerSourceSpec spec;
	AxisDownloadClientSpec client_spec;
	gint64 id = 0;

	fx->nzb = axis_test_newznab_new(NZB_KEY, FALSE, "");
	axis_test_newznab_set_search(fx->nzb, NULL, feed);
	axis_test_newznab_set_caps(fx->nzb, music_caps);
	base = axis_test_newznab_base(fx->nzb);
	memset(&spec, 0, sizeof(spec));
	spec.name = "NewsOwl";
	spec.kind = AXIS_INDEXER_NEWZNAB_NAME;
	spec.address = base;
	spec.enabled = TRUE;
	spec.secret = NZB_KEY;
	g_assert_true(axis_indexers_save_source(fx->indexers, 0, &spec, &id, &error));
	g_assert_true(axis_indexers_test_source(fx->indexers, id, NULL, &error));
	g_assert_no_error(error);
	fx->fake = axis_test_download_fake_new(AXIS_TEST_DOWNLOAD_PASSWORD);
	client = axis_test_download_fake_base(fx->fake);
	memset(&client_spec, 0, sizeof(client_spec));
	client_spec.name = "Usenet";
	client_spec.kind = "fixturenzb";
	client_spec.address = client;
	client_spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client_spec.enabled = TRUE;
	client_spec.secret = AXIS_TEST_DOWNLOAD_PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &client_spec, &id, &error));
	g_assert_no_error(error);
}

/* Copperfen Nights by Bo Sample, from the stand-in MusicBrainz, with the
 * profile "Lossless" made to take MP3 320 without a wait. */
static gint64
copperfen(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	AxisMetaSearchAnswer answer;
	AxisMusicAdd add;
	gint64 title;
	gint64 id = 0;

	g_assert_true(axis_meta_search(fx->meta, AXIS_META_MUSICBRAINZ_NAME, AXIS_META_KIND_ALBUM, "Copperfen Nights", 0,
		5000, &answer, &error));
	g_assert_no_error(error);
	axis_meta_search_answer_clear(&answer);
	title = number(fx, "SELECT id FROM meta_title WHERE kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'");
	memset(&add, 0, sizeof(add));
	add.title_id = title;
	add.root_id = fx->root_id;
	add.profile_id = number(fx, "SELECT id FROM music_profile WHERE name = 'Lossless'");
	axis_test_db_exec(fx->t->db, "UPDATE music_profile SET wait_days = 0 WHERE name = 'Lossless'");
	g_assert_true(axis_music_add(fx->music, &add, "root", &id, &error));
	g_assert_true(axis_music_fetch_releases(fx->music, title, NULL, &error));
	g_assert_no_error(error);
	return id;
}

/* The album's whole search: its outcome. */
static gchar *
search(
	Fixture     *fx,
	gint64       id,
	const gchar *cause
){
	AxisAcquireSearchReport report;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *text = NULL;

	memset(&report, 0, sizeof(report));
	g_assert_true(axis_music_run_search(fx->music, id, cause, NULL, NULL, &report, &error));
	g_assert_no_error(error);
	text = q(fx, "SELECT coalesce((SELECT outcome_text FROM music_search ORDER BY id DESC LIMIT 1), '')");
	g_test_message("%s: %s: %s", cause, report.outcome != NULL ? report.outcome : report.skipped, text);
	return g_strdup(report.outcome != NULL ? report.outcome : report.skipped);
}

static void
assert_search(
	Fixture     *fx,
	gint64       id,
	const gchar *cause,
	const gchar *outcome
){
	g_autofree gchar *is = search(fx, id, cause);

	g_assert_cmpstr(is, ==, outcome);
}

/* Runs the album's manual search that is queued, as its job does: how many
 * there were. */
static guint
run_list_job(
	Fixture *fx,
	gint64   id
){
	guint n = (guint)queued(fx, id, "list");
	g_autofree gchar *kept = NULL;
	g_autoptr(GError) error = NULL;

	if (n == 0)
		return 0;
	kept = q(fx, "SELECT coalesce(payload->>'kept', 'false') FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "' AND state ="
		" 'queued' AND payload->>'cause' = 'list'");
	forget_jobs(fx);
	if (strcmp(kept, "true") == 0)
		g_assert_true(axis_music_run_list_again(fx->music, id, &error));
	else
		g_free(search(fx, id, "list"));
	g_assert_no_error(error);
	return n;
}

/* ── What peers answer ──────────────────────────────────────────── */

/* The songs of Copperfen Nights, each a second longer than the last. */
static const gchar *const songs[] = {
	"Copperfen Nights", "Lantern Weather", "The Saltmere Road", "A Quiet Orchard", "Harbour Clerk", "Tidewater",
	"Low Fen Light", "Example Bay", "Paper Boats", "The Ledger", "Marrowfield", "Last Ferry"
};
#define SONG_MS(i) (181000 + 1000 * (gint64)(i))

/**
 * Offer:
 * @folder: as it stands in JSON, in "Music\\\\"; %NULL: "Copperfen Nights"
 * @ext: %NULL: "flac"
 * @kbps: by the sizes; 0: 850
 * @from, @to: its songs, from 0 to before @to; @to 0: all
 * @busy: no free slot; @queue, @speed: its peer's claims
 * @stated: the rate its peer states for each, 0: none
 * @silent: its peer states no lengths
 * @discs: its songs, in so many folders "CD1", "CD2"; 0: in none
 * @extra: another file's name in it
 *
 * One peer's folder of Copperfen Nights.
 */
typedef struct
{
	const gchar *user;
	const gchar *folder;
	const gchar *ext;
	guint        kbps;
	guint        from;
	guint        to;
	gboolean     busy;
	guint        queue;
	guint        speed;
	guint        stated;
	gboolean     silent;
	guint        discs;
	const gchar *extra;
} Offer;

static gint64
song_size(
	const Offer *o,
	guint        song
){
	return SONG_MS(song) * (o->kbps != 0 ? o->kbps : 850) / 8;
}

static void
offer_files(
	GString     *json,
	const Offer *o,
	guint        from,
	guint        to,
	gboolean     with_folder
){
	guint i;

	for (i = from; i < to; i++) {
		g_string_append_printf(json, "%s{\"filename\":\"", i > from ? "," : "");
		if (with_folder)
			g_string_append_printf(json, "Music\\\\%s\\\\", o->folder != NULL ? o->folder : "Copperfen Nights");
		if (with_folder && o->discs != 0)
			g_string_append_printf(json, "CD%u\\\\", i * o->discs / (guint)G_N_ELEMENTS(songs) + 1);
		g_string_append_printf(json, "%02u - %s.%s\",\"size\":%" G_GINT64_FORMAT, i + 1, songs[i],
			o->ext != NULL ? o->ext : "flac", song_size(o, i));
		if (!o->silent)
			g_string_append_printf(json, ",\"length\":%" G_GINT64_FORMAT, SONG_MS(i) / 1000);
		if (o->stated != 0)
			g_string_append_printf(json, ",\"bitRate\":%u", o->stated);
		g_string_append_c(json, '}');
	}
	if (o->extra != NULL)
		g_string_append_printf(json, ",{\"filename\":\"%s%s%s\",\"size\":4096}", with_folder ? "Music\\\\" : "", with_folder ?
			"Copperfen Nights\\\\" : "", o->extra);
}

static void
offers(
	Fixture     *fx,
	const Offer *o,
	guint        n
){
	g_autoptr(GString) json = g_string_new("[");
	guint i;

	for (i = 0; i < n; i++) {
		g_string_append_printf(json, "%s{\"username\":\"%s\",\"hasFreeUploadSlot\":%s,\"queueLength\":%u,"
			"\"uploadSpeed\":%u,\"files\":[", i > 0 ? "," : "", o[i].user, o[i].busy ? "false" : "true", o[i].queue,
			o[i].speed);
		offer_files(json, &o[i], o[i].from, o[i].to != 0 ? o[i].to : G_N_ELEMENTS(songs), TRUE);
		g_string_append(json, "]}");
	}
	g_string_append_c(json, ']');
	axis_test_slskd_set(&fx->slskd->search_answers, json->str);
	fx->slskd->search_responses = n;
}

/* Soulseek is asked by a search of @cause, and its answer is read: the folders
 * kept. */
static gint64
answered(
	Fixture     *fx,
	gint64       id,
	const gchar *cause
){
	g_free(search(fx, id, cause));
	(void)turn(fx);
	assert_row(fx, id, "read");
	forget_jobs(fx);
	return number(fx, "SELECT count(*) FROM music_soulseek_folder");
}

/* The latest search's releases, best first: "name accepted reason codes". */
static gchar *
releases(Fixture *fx)
{
	gchar *list = q(fx, "SELECT coalesce(string_agg(concat_ws(' ', c.name, CASE WHEN c.accepted THEN 'yes' ELSE"
		" 'no' END, (SELECT string_agg(r->>'c', ',') FROM jsonb_array_elements(c.reasons) r)), '; ' ORDER BY"
		" NOT c.accepted, c.rank, c.position), '') FROM music_candidate c WHERE c.search_id = (SELECT max(id) FROM music_search)");

	g_test_message("%s", list);
	return list;
}

/* The release of the latest grab. */
static gchar *
grabbed(Fixture *fx)
{
	return q(fx, "SELECT coalesce((SELECT release_name FROM music_grab ORDER BY id DESC LIMIT 1), '')");
}

#pragma GCC diagnostic pop

#endif /* AXIS_TEST_SOULSEEK_H */
