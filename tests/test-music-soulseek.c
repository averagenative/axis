/*
 * test-music-soulseek.c - Soulseek as a source of albums, with a real database
 * and a stand-in slskd (add-music-module, stage 8; design.md section 15): who
 * may ask it, how often, when it stops, and what follows from its answers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The stand-in (tests/axis-test-slskd.h) has no network behind it.  The
 * source's clock is moved by the test, and its waits are cut to hundredths.
 * Most tests ask for made-up albums straight through the source; those on the
 * answer that comes later run the album's whole search, with a Newznab
 * stand-in, as tests/test-music.c does.  Every name here is made up.
 */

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
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-newznab.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-musicbrainz-parse.h"
#include "modules/music/axis-music.h"
#include "modules/music/axis-music-soulseek.h"
#include "storage/axis-storage.h"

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
	axis_music_stop(fx->music);
	axis_module_registry_stop_all(fx->registry);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_music_unref(fx->music);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_test_newznab_free(fx->nzb);
	axis_test_download_fake_free(fx->fake);
	axis_test_slskd_free(fx->slskd);
	axis_meta_unref(fx->meta);
	axis_test_musicbrainz_free(fx->mb);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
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
	g_assert_true(axis_music_soulseek_confirm_account(fx->music, "root", &error));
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

/* ── The tables ─────────────────────────────────────────────────── */

static void
test_schema_checks(Fixture *fx, gconstpointer data)
{
	static const gchar *const wrong[] = {
		"INSERT INTO music_soulseek_source (id) VALUES (2)",
		"INSERT INTO music_soulseek_source (id) VALUES (1)",
		"UPDATE music_soulseek_source SET account_confirmed_at = now()",
		"UPDATE music_soulseek_source SET account_confirmed_at = now(), account_confirmed_by = 'root'",
		"UPDATE music_soulseek_source SET failures = -1",
		"UPDATE music_soulseek_source SET state_seen = 'logged_in'",
		"UPDATE music_soulseek_source SET state_seen = 'maybe', state_read_at = now()",
		"UPDATE music_soulseek_source SET state_words = 'Connected to 203.0.113.9'",
		"UPDATE music_soulseek_source SET watchdog = 'asleep'",
		"UPDATE music_soulseek_source SET shared_files = -1",
		"UPDATE music_soulseek_source SET login_lost_at = now()",
		"UPDATE music_soulseek_source SET login_lost_seen = 'logged_in', login_lost_at = now()",
		"UPDATE music_soulseek_source SET lost_after_requests = ARRAY[now(), now(), now(), now()]",
		"UPDATE music_soulseek_source SET silent = -1",
		"UPDATE music_soulseek_source SET stopped_at = now()",
		"UPDATE music_soulseek_source SET stopped_at = now(), stop_kind = 'tired'",
		"UPDATE music_soulseek_source SET resumed_at = now()",
		"INSERT INTO music_soulseek_search (query, cause, person) VALUES ('made up', 'arrived', false)",
		"INSERT INTO music_soulseek_search (query, cause, person) VALUES ('made up', 'scheduled', true)",
		"INSERT INTO music_soulseek_search (query, cause, person) VALUES ('', 'manual', true)",
		"INSERT INTO music_soulseek_search (query, cause, person) VALUES (repeat('a', 201), 'manual', true)",
		"INSERT INTO music_soulseek_search (query, cause, person) VALUES (E'a\\nb', 'manual', true)",
		"INSERT INTO music_soulseek_search (query, cause, person, state) VALUES ('a', 'manual', true, 'open')",
		"INSERT INTO music_soulseek_search (query, cause, person, state) VALUES ('a', 'manual', true, 'dropped')",
		"INSERT INTO music_soulseek_search (query, cause, person, ended_at) VALUES ('a', 'manual', true, now())",
		"INSERT INTO music_soulseek_search (query, cause, person, kept_until) VALUES ('a', 'manual', true, now())",
		"INSERT INTO music_soulseek_search (query, cause, person, waits) VALUES ('a', 'manual', true, 'For a while')",
		"INSERT INTO music_soulseek_use (kind, person) VALUES ('look', true)",
	};
	gint64 id = album(fx);
	g_autofree gchar *row = g_strdup_printf("INSERT INTO music_soulseek_search (album_id, query, cause, person) VALUES (%"
		G_GINT64_FORMAT ", 'made up', 'manual', true)", id);
	guint i;

	(void)data;
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_source"), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(wrong); i++) {
		g_autoptr(GError) error = NULL;

		if (axis_db_pool_exec(fx->t->pool, wrong[i], 0, NULL, NULL, &error))
			g_error("taken: %s", wrong[i]);
		if (strstr(error->message, "constraint") == NULL)
			g_error("%s: %s", wrong[i], error->message);
	}
	/* One of an album waits at a time. */
	axis_test_db_exec(fx->t->db, row);
	g_assert_false(axis_db_pool_exec(fx->t->pool, row, 0, NULL, NULL, NULL));
}

static void
test_schema_album_removed(Fixture *fx, gconstpointer data)
{
	static const gchar *const tables[] = { "search", "use", "fetch", "strike" };
	gint64 id = album(fx);
	guint i;

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE album_id IS NOT NULL"), ==, 1);
	for (i = 0; i < G_N_ELEMENTS(tables); i++) {
		g_autofree gchar *rule = q(fx, "SELECT count(*) FROM pg_constraint WHERE contype = 'f' AND confdeltype = 'n'"
			" AND conrelid = 'music_soulseek_%s'::regclass AND confrelid = 'music_album'::regclass", tables[i]);

		g_assert_cmpstr(rule, ==, "1");
	}
	axis_test_db_exec(fx->t->db, "DELETE FROM music_album");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search WHERE album_id IS NULL"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE album_id IS NULL"), ==, 1);
	(void)turn(fx);
}

/* ── The switches and the causes ────────────────────────────────── */

static void
test_off_by_default(Fixture *fx, gconstpointer data)
{
	static const gchar *const causes[] = { "manual", "list", "scheduled", "retry", "arrived" };
	g_autoptr(GError) error = NULL;
	gboolean usable = TRUE;
	gint64 id = album(fx);
	guint i;

	(void)data;
	g_assert_false(axis_settings_get_boolean(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK));
	g_assert_false(axis_settings_get_boolean(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE));
	g_assert_true(axis_music_soulseek_choose_client(fx->music, fx->client_id, &error));
	g_assert_true(axis_music_soulseek_confirm_account(fx->music, "root", &error));
	g_assert_true(axis_music_soulseek_usable(fx->music, &usable, &error));
	g_assert_false(usable);
	for (i = 0; i < G_N_ELEMENTS(causes); i++)
		g_assert_false(ask(fx, id, causes[i]));
	g_assert_cmpint(turn(fx), ==, -1);
	g_assert_true(axis_music_soulseek_sweep(fx->music, &error));
	g_assert_no_error(error);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SOULSEEK_KIND "'"), ==, 0);
	/* Not even its state is read. */
	g_assert_cmpuint(fx->slskd->calls->len, ==, 0);
}

static void
test_schedule_off_by_default(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *why = NULL;
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_false(ask_why(fx, id, "scheduled", &why));
	g_assert_cmpstr(why, ==, "Search Soulseek on the schedule is off");
	g_assert_false(ask(fx, id, "retry"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 0);
	g_assert_true(ask(fx, id, "manual"));

	/* Switched off while the schedule's search waits: it is not made. */
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE, "true");
	id = album(fx);
	g_assert_true(ask(fx, id, "scheduled"));
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE, "false");
	(void)turn(fx);	/* the person's */
	step(fx, HOUR);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, id, "queued schedule_off");
}

static void
test_account_first(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *why = NULL;
	gint64 id = album(fx);

	(void)data;
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "true");
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE, "true");
	g_assert_false(axis_music_soulseek_confirm_account(fx->music, "root", NULL));	/* of which client? */
	g_assert_true(axis_music_soulseek_choose_client(fx->music, fx->client_id, &error));
	g_assert_false(ask_why(fx, id, "manual", &why));
	g_assert_nonnull(strstr(why, "confirmed"));
	/* A row that is there all the same is not sent either. */
	axis_test_db_exec(fx->t->db, "INSERT INTO music_soulseek_search (album_id, query, cause, person, for_grab) SELECT id,"
		" 'made up', 'manual', true, true FROM music_album");
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 0);
	assert_row(fx, id, "queued account");
	g_assert_true(axis_music_soulseek_confirm_account(fx->music, "root", &error));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
}

static void
test_account_other_client(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 first = album(fx);
	gint64 second = album(fx);
	gint64 other;

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, first, "manual"));
	other = add_slskd(fx, "Another made up slskd");
	g_assert_true(axis_music_soulseek_choose_client(fx->music, other, &error));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 0);
	g_assert_false(ask(fx, second, "manual"));
	g_assert_false(axis_music_soulseek_choose_client(fx->music, 987654, NULL));
	g_assert_true(axis_music_soulseek_confirm_account(fx->music, "root", &error));
	g_assert_true(ask(fx, second, "manual"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	g_assert_no_error(error);
}

/* Each row of the table of causes. */
static void
test_causes(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *cause;
		gboolean     person_only;	/* with the schedule's switch off */
		gboolean     both;
		const gchar *row;	/* cause, half, for_list, for_grab */
	} rows[] = {
		{ "manual", TRUE, TRUE, "manual t f t" },
		{ "list", TRUE, TRUE, "list t t f" },
		{ "scheduled", FALSE, TRUE, "scheduled f f t" },
		{ "retry", FALSE, TRUE, "retry f f t" },
		{ "arrived", FALSE, FALSE, NULL }
	};
	guint i;

	(void)data;
	ready(fx, FALSE);
	for (i = 0; i < G_N_ELEMENTS(rows); i++)
		g_assert_cmpint(ask(fx, album(fx), rows[i].cause), ==, rows[i].person_only);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_SCHEDULE, "true");
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		gint64 id = album(fx);
		g_autofree gchar *row = NULL;

		g_assert_cmpint(ask(fx, id, rows[i].cause), ==, rows[i].both);
		if (rows[i].row == NULL)
			continue;
		row = q(fx, "SELECT concat_ws(' ', cause, person, for_list, for_grab) FROM music_soulseek_search WHERE album_id = %"
			G_GINT64_FORMAT, id);
		g_assert_cmpstr(row, ==, rows[i].row);
	}
	/* A person's press makes the schedule's waiting row the person's, and the
	 * schedule takes nothing from a person's. */
	{
		gint64 id = album(fx);
		g_autofree gchar *row = NULL;

		g_assert_true(ask(fx, id, "scheduled"));
		g_assert_true(ask(fx, id, "list"));
		g_assert_true(ask(fx, id, "scheduled"));
		row = q(fx, "SELECT concat_ws(' ', count(*), min(cause), bool_and(person), bool_and(for_list), bool_and(for_grab),"
			" count(drop_at)) FROM music_soulseek_search WHERE album_id = %" G_GINT64_FORMAT, id);
		g_assert_cmpstr(row, ==, "1 list t t t 1");
	}
}

static void
test_retry_never_searches(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	step(fx, 60 * 86400);
	g_assert_false(ask(fx, id, "retry"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
}

static void
test_person_search_six_hours(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	fx->slskd->logged_in = FALSE;
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	step(fx, 6 * HOUR - 30);
	look(fx);
	(void)turn(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search WHERE state = 'queued'"), ==, 1);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 1);	/* the hold ended */
	forget_jobs(fx);
	step(fx, 31);
	(void)turn(fx);
	assert_row(fx, id, "dropped");
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 0);	/* (followed already) */
	g_assert_cmpuint(posts(fx), ==, 0);
}

/* ── The search ─────────────────────────────────────────────────── */

static void
test_query_words(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *artist;
		const gchar *title;
		const gchar *query;
	} rows[] = {
		{ "Bo Sample", "Copperfen Nights", "bo sample copperfen nights" },
		{ "The Made-Up Band", "Made \"Up\" & *Found*", NULL },
		{ "M\303\244de \303\234p", "S\303\266ngs", NULL },
		{ NULL, "Copperfen Nights", "copperfen nights" },
		{ "Bo Sample", "Copperfen Nights (Deluxe Edition)", "bo sample copperfen nights" },
		{ "Bo Sample", "!", NULL },
	};
	g_autofree gchar *long_title = g_strnfill(150, 'a');
	g_autofree gchar *two = g_strconcat(long_title, " ", long_title, NULL);
	g_autofree gchar *cut = axis_music_soulseek_query("Bo Sample", two);
	g_autofree gchar *none = axis_music_soulseek_query("Bo Sample", "!");
	guint i;
	gsize k;

	(void)fx;
	(void)data;
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		g_autofree gchar *query = axis_music_soulseek_query(rows[i].artist, rows[i].title);

		g_test_message("%s / %s: %s", rows[i].artist, rows[i].title, query);
		if (rows[i].query != NULL)
			g_assert_cmpstr(query, ==, rows[i].query);
		for (k = 0; query != NULL && query[k] != '\0'; k++)
			g_assert_true(g_ascii_isalnum(query[k]) || query[k] == ' ' || (guchar)query[k] >= 0x80);
	}
	g_assert_null(none);
	g_assert_cmpuint(strlen(cut), <=, AXIS_MUSIC_SOULSEEK_QUERY_MAX);
	g_assert_true(g_str_has_prefix(cut, "bo sample aaa"));
}

static void
test_one_query(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, id, "manual"));
	g_assert_true(ask(fx, id, "list"));
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	step(fx, HOUR);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	g_assert_nonnull(strstr(axis_test_slskd_last_body(fx->slskd, POST), "\"searchText\":\"made up artist made up album\""));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT responses FROM music_soulseek_search"), ==, 1);
	assert_row(fx, id, "read");
}

static void
test_one_at_a_time(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, first, "manual"));
	g_assert_true(ask(fx, second, "manual"));
	/* (By the order of the calls: the second's POST comes after the first's
	 * was read and deleted.) */
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 1);
	g_assert_cmpuint(fx->slskd->searches->len, ==, 0);
	assert_row(fx, first, "read");
	assert_row(fx, second, "queued");
	step(fx, 31);
	(void)turn(fx);
	assert_row(fx, second, "read");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 2);
}

static void
test_gap(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);
	gint64 next;

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, first, "manual"));
	g_assert_true(ask(fx, second, "manual"));
	(void)turn(fx);
	step(fx, 20);
	next = turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, second, "queued gap");
	g_assert_cmpint(next, >, 0);
	g_assert_cmpint(next, <=, 10 * 1000 + 1);
	step(fx, 10);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 2);
}

static void
test_schedule_gap(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);
	gint64 third = album(fx);

	(void)data;
	ready(fx, TRUE);
	g_assert_true(ask(fx, first, "scheduled"));
	g_assert_true(ask(fx, second, "scheduled"));
	(void)turn(fx);
	step(fx, 11 * MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, second, "queued schedule_gap");
	/* A person's does not wait for it, and comes first. */
	g_assert_true(ask(fx, third, "manual"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 2);
	assert_row(fx, third, "read");
	step(fx, MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 3);
	assert_row(fx, second, "read");
}

static void
test_clock_set_back(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, first, "manual"));
	(void)turn(fx);
	/* A day back: the next waits the gap and no day, and the use still counts. */
	step(fx, -20 * HOUR);
	g_assert_true(ask(fx, second, "manual"));
	g_assert_cmpint(turn(fx), <=, 30 * 1000 + 1);
	g_assert_cmpuint(posts(fx), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_source SET last_request_at = NULL");
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_HOUR, "1");
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, second, "queued budget_hour");
}

static void
test_budget_hour(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	after_midnight(fx, 5 * HOUR);
	used(fx, 9, 50 * MINUTE, TRUE);
	g_assert_true(goes_out(fx));
	step(fx, MINUTE);
	g_assert_false(goes_out(fx));
	/* The nine leave the hour; the tenth is in it still. */
	step(fx, 10 * MINUTE);
	g_assert_true(goes_out(fx));
}

static void
test_budget_day(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	after_midnight(fx, 20 * HOUR);
	used(fx, 99, 5 * HOUR, TRUE);
	g_assert_true(goes_out(fx));
	step(fx, MINUTE);
	g_assert_false(goes_out(fx));
	after_midnight(fx, MINUTE);
	g_assert_true(goes_out(fx));
}

static void
test_budget_half_for_schedule(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);
	gint64 other = album(fx);

	(void)data;
	ready(fx, TRUE);
	after_midnight(fx, 20 * HOUR);
	used(fx, 49, 5 * HOUR, FALSE);
	g_assert_true(ask(fx, id, "scheduled"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	step(fx, 20 * MINUTE);
	g_assert_true(ask(fx, other, "scheduled"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, other, "queued budget_day");
	g_assert_true(goes_out(fx));	/* a person's other half */
	/* Rounded down: of 3 in a day, the schedule has one. */
	after_midnight(fx, HOUR);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_DAY, "3");
	(void)turn(fx);
	assert_row(fx, other, "read");
	g_assert_true(ask(fx, album(fx), "scheduled"));
	step(fx, HOUR);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 3);
}

static void
test_budget_ceiling(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	(void)data;
	g_assert_cmpint(axis_settings_get_integer(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_HOUR), ==, 10);
	g_assert_cmpint(axis_settings_get_integer(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_DAY), ==, 100);
	g_assert_cmpint(axis_settings_get_integer(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_FETCHES), ==, 10);
	g_assert_false(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_HOUR, "21", &error));
	g_clear_error(&error);
	g_assert_false(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_DAY, "201", &error));
	g_clear_error(&error);
	g_assert_false(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_SOULSEEK_FETCHES, "21", &error));
	g_assert_nonnull(error);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_HOUR, "20");
}

/* Another Axis on the same database knows what was used and when. */
static void
test_budget_survives_restart(Fixture *fx, gconstpointer data)
{
	AxisMusic *first = fx->music;
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	after_midnight(fx, 5 * HOUR);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK_HOUR, "1");
	g_assert_true(goes_out(fx));
	fx->music = music_new(fx);
	step(fx, 10);
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	assert_row(fx, id, "queued gap");
	step(fx, MINUTE);
	(void)turn(fx);
	assert_row(fx, id, "queued budget_hour");
	g_assert_cmpuint(posts(fx), ==, 1);
	axis_music_stop(fx->music);
	axis_music_unref(fx->music);
	fx->music = first;
}

static void
test_budget_in_the_job(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);

	(void)data;
	ready(fx, FALSE);
	after_midnight(fx, 5 * HOUR);
	used(fx, 9, MINUTE, TRUE);
	g_assert_true(ask(fx, first, "manual"));
	g_assert_true(ask(fx, second, "manual"));
	(void)turn(fx);
	step(fx, MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, second, "queued budget_hour");
}

static void
test_album_cap(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *why = NULL;
	gint64 id = album(fx);
	guint i;

	(void)data;
	ready(fx, TRUE);
	for (i = 0; i < 3; i++) {
		g_assert_true(ask(fx, id, i == 1 ? "retry" : "scheduled"));
		(void)turn(fx);
		g_assert_cmpuint(posts(fx), ==, i + 1);
		/* (Its answer stands meanwhile.) */
		g_assert_false(ask(fx, id, "scheduled"));
		step(fx, 9 * 86400);
	}
	g_assert_false(ask_why(fx, id, "scheduled", &why));
	g_assert_nonnull(strstr(why, "3 times"));
	g_assert_true(ask(fx, id, "manual"));
}

static void
test_search_bounded(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);

	(void)data;
	ready(fx, FALSE);
	/* One that does not end by itself is cancelled, and read. */
	fx->slskd->search_polls = -1;
	g_assert_true(ask(fx, first, "manual"));
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, CANCEL), ==, 1);
	assert_row(fx, first, "read");
	/* One that a cancel does not end either is given up, with nothing read. */
	fx->slskd->search_stuck = TRUE;
	step(fx, MINUTE);
	g_assert_true(ask(fx, second, "manual"));
	(void)turn(fx);
	assert_row(fx, second, "lost");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, CANCEL), ==, 2);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, "GET /api/v0/searches/{id}/responses"), ==, 1);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 2);
	g_assert_cmpint(number(fx, "SELECT silent FROM music_soulseek_source"), ==, 0);
}

static void
test_busy(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	/* Twice, and then it is free. */
	fx->slskd->search_busy = 2;
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 3);
	assert_row(fx, id, "read");
	/* Longer: it waits a quarter of an hour, and counts for nothing. */
	step(fx, MINUTE);
	id = album(fx);
	fx->slskd->search_busy = 100;
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 6);
	assert_row(fx, id, "queued busy");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE made"), ==, 1);
	step(fx, 14 * MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 6);
	fx->slskd->search_busy = 0;
	step(fx, MINUTE);
	(void)turn(fx);
	assert_row(fx, id, "read");
}

static void
silence(
	Fixture *fx,
	guint    n
){
	guint i;

	axis_test_slskd_set(&fx->slskd->search_answers, "[]");
	fx->slskd->search_responses = 0;
	for (i = 0; i < n; i++) {
		g_assert_true(goes_out(fx));
		step(fx, MINUTE);
	}
}

static void
test_silence_rests(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *why = NULL;
	gint64 waiting = album(fx);

	(void)data;
	ready(fx, FALSE);
	silence(fx, 4);
	/* The fifth, and one that was queued before the rest. */
	g_assert_true(ask(fx, album(fx), "manual"));
	g_assert_true(ask(fx, waiting, "manual"));
	(void)turn(fx);
	step(fx, MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 5);
	assert_row(fx, waiting, "queued resting");
	g_assert_false(ask_why(fx, album(fx), "manual", &why));
	g_assert_nonnull(strstr(why, "rests"));
	assert_stop(fx, "");
	step(fx, 23 * HOUR);
	look(fx);
	g_assert_false(ask(fx, album(fx), "manual"));
	/* An answer after the rest ends the run. */
	step(fx, HOUR);
	axis_test_slskd_set(&fx->slskd->search_answers, ONE_PEER);
	fx->slskd->search_responses = 1;
	g_assert_true(goes_out(fx));
	g_assert_cmpint(number(fx, "SELECT silent FROM music_soulseek_source"), ==, 0);
	g_assert_cmpuint(posts(fx), ==, 6);
}

static void
test_silence_stops(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	silence(fx, 5);
	step(fx, 24 * HOUR);
	g_assert_true(goes_out(fx));
	assert_stop(fx, "silent");
	step(fx, 48 * HOUR);
	look(fx);
	g_assert_false(ask(fx, album(fx), "manual"));
	g_assert_cmpuint(posts(fx), ==, 6);
}

/* One song, a long queue, and answers that are all left out: somebody. */
static void
test_few_files_not_silent(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	ready(fx, FALSE);
	for (i = 0; i < 6; i++) {
		if (i == 3)
			axis_test_slskd_set(&fx->slskd->search_answers, "[{\"username\":\"bad/name\",\"files\":[]}]");
		g_assert_true(goes_out(fx));
		step(fx, MINUTE);
	}
	g_assert_cmpint(number(fx, "SELECT silent FROM music_soulseek_source"), ==, 0);
	g_assert_cmpint(number(fx, "SELECT (rest_until IS NULL)::int FROM music_soulseek_source"), ==, 1);
}

/* ── The stops ──────────────────────────────────────────────────── */

static void
test_not_logged_in(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	fx->slskd->logged_in = FALSE;
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	assert_row(fx, id, "queued logged_out");
	g_assert_cmpuint(posts(fx), ==, 0);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use"), ==, 0);
	/* Lost between the read and the request: not made, its record deleted,
	 * and it waits for the login. */
	fx->slskd->logged_in = TRUE;
	fx->slskd->search_status = 409;
	fx->slskd->search_logs_out = TRUE;
	step(fx, MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE made"), ==, 0);
	assert_row(fx, id, "queued logged_out");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 1);
	g_assert_cmpint(number(fx, "SELECT failures FROM music_soulseek_source"), ==, 0);
	fx->slskd->search_status = 0;
	fx->slskd->logged_in = TRUE;
	step(fx, MINUTE);
	(void)turn(fx);
	assert_row(fx, id, "read");
}

/* A key that slskd refuses for a search: none was made, so it does not count,
 * and it is asked again a quarter of an hour later. */
static void
test_key_refused(Fixture *fx, gconstpointer data)
{
	static const guint status[] = { 401, 403 };
	guint i;

	(void)data;
	ready(fx, TRUE);
	for (i = 0; i < G_N_ELEMENTS(status); i++) {
		gint64 id = album(fx);

		step(fx, HOUR);
		fx->slskd->search_status = status[i];
		axis_test_slskd_forget_calls(fx->slskd);
		g_assert_true(ask(fx, id, "scheduled"));
		(void)turn(fx);
		g_assert_cmpuint(posts(fx), ==, 1);
		assert_row(fx, id, "queued client");
		g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE made"), ==, i);
		step(fx, 14 * MINUTE);
		(void)turn(fx);
		g_assert_cmpuint(posts(fx), ==, 1);
		fx->slskd->search_status = 0;
		step(fx, MINUTE);
		(void)turn(fx);
		assert_row(fx, id, "read");
	}
}

static void
test_login_lost_under_five(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	look(fx);
	fx->slskd->logged_in = FALSE;
	watch(fx, 4);
	fx->slskd->logged_in = TRUE;
	watch(fx, 1);	/* 4 minutes after the first read without it */
	g_assert_false(halved(fx));
	g_assert_true(goes_out(fx));
	/* No part of "twice": a loss of 6 minutes after it is the first. */
	fx->slskd->logged_in = FALSE;
	watch(fx, 7);
	fx->slskd->logged_in = TRUE;
	watch(fx, 1);
	assert_stop(fx, "");
	g_assert_true(halved(fx));
}

/* A request, and the login lost for 2 minutes right after it. */
static void
request_and_loss(Fixture *fx)
{
	g_assert_true(goes_out(fx));
	fx->slskd->logged_in = FALSE;
	watch(fx, 2);
	fx->slskd->logged_in = TRUE;
	watch(fx, 1);
}

static void
test_login_lost_after_requests(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	ready(fx, FALSE);
	/* Short losses with no request before them. */
	for (i = 0; i < 4; i++) {
		watch(fx, 2);
		fx->slskd->logged_in = FALSE;
		watch(fx, 2);
		fx->slskd->logged_in = TRUE;
	}
	watch(fx, 1);
	assert_stop(fx, "");
	/* Two, then a request after which it is there, then two. */
	request_and_loss(fx);
	request_and_loss(fx);
	g_assert_true(goes_out(fx));
	watch(fx, 1);
	request_and_loss(fx);
	request_and_loss(fx);
	assert_stop(fx, "");
	g_assert_true(goes_out(fx));
	watch(fx, 1);
	/* Three over seven hours. */
	request_and_loss(fx);
	step(fx, 3 * HOUR + 30 * MINUTE);
	look(fx);
	request_and_loss(fx);
	step(fx, 3 * HOUR + 30 * MINUTE);
	look(fx);
	request_and_loss(fx);
	assert_stop(fx, "");
	/* The third within six hours of the first. */
	request_and_loss(fx);
	assert_stop(fx, "lost_after_requests");
	g_assert_cmpint(number(fx, "SELECT cardinality(stop_times) FROM music_soulseek_source"), ==, 3);
}

static void
test_login_lost_short(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	after_midnight(fx, 10 * HOUR);
	look(fx);
	fx->slskd->logged_in = FALSE;
	watch(fx, 41);
	g_assert_true(ask(fx, id, "manual"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 0);
	fx->slskd->logged_in = TRUE;
	watch(fx, 1);
	assert_stop(fx, "");
	(void)turn(fx);
	assert_row(fx, id, "queued quiet");
	watch(fx, 9);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 0);
	watch(fx, 1);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	/* Half of the day's 100, from then on. */
	step(fx, 2 * HOUR);
	used(fx, 49, HOUR + 10, TRUE);
	look(fx);
	g_assert_false(goes_out(fx));
	step(fx, 22 * HOUR);
	look(fx);
	g_assert_true(goes_out(fx));
}

static void
test_half_budget_over_midnight(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, TRUE);
	after_midnight(fx, 18 * HOUR);
	look(fx);
	used(fx, 40, 2 * HOUR, TRUE);	/* before it: no part of the half */
	fx->slskd->logged_in = FALSE;
	watch(fx, 10);
	fx->slskd->logged_in = TRUE;
	watch(fx, 1);
	g_assert_true(halved(fx));
	step(fx, 3 * HOUR);
	used(fx, 24, 2 * HOUR, FALSE);
	look(fx);
	g_assert_true(ask(fx, id, "scheduled"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	after_midnight(fx, HOUR);
	id = album(fx);
	look(fx);
	g_assert_true(ask(fx, id, "scheduled"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, id, "queued budget_half");
	g_assert_true(goes_out(fx));
}

static void
test_login_lost_long(Fixture *fx, gconstpointer data)
{
	gint64 waiting = album(fx);

	(void)data;
	ready(fx, FALSE);
	watch(fx, 2);
	fx->slskd->logged_in = FALSE;
	watch(fx, 60);
	assert_stop(fx, "");	/* 59 minutes after the first read */
	g_assert_true(ask(fx, waiting, "manual"));
	watch(fx, 1);
	assert_stop(fx, "lost");
	fx->slskd->logged_in = TRUE;
	watch(fx, 2);
	assert_stop(fx, "lost");
	g_assert_false(ask(fx, album(fx), "manual"));
	/* Nor is one sent that was queued before the stop. */
	(void)turn(fx);
	assert_row(fx, waiting, "queued stopped");
	g_assert_cmpuint(posts(fx), ==, 0);
	g_assert_cmpint(number(fx, "SELECT (login_lost_at IS NULL AND stop_since IS NOT NULL AND stop_seen = 'logged_out')::int"
		" FROM music_soulseek_source"), ==, 1);
}

static void
lose_for(
	Fixture *fx,
	guint    minutes
){
	fx->slskd->logged_in = FALSE;
	watch(fx, minutes + 1);
	fx->slskd->logged_in = TRUE;
	watch(fx, 1);
}

static void
test_login_lost_twice(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	look(fx);
	lose_for(fx, 6);
	assert_stop(fx, "");
	/* Of 3 minutes: not.  After 25 hours: not. */
	step(fx, HOUR);
	look(fx);
	lose_for(fx, 3);
	assert_stop(fx, "");
	step(fx, 25 * HOUR);
	look(fx);
	lose_for(fx, 6);
	assert_stop(fx, "");
	step(fx, 20 * HOUR);
	look(fx);
	fx->slskd->logged_in = FALSE;
	watch(fx, 7);
	assert_stop(fx, "lost_twice");	/* while it is still lost */
	fx->slskd->logged_in = TRUE;
	look(fx);
	assert_stop(fx, "lost_twice");
	g_assert_cmpint(number(fx, "SELECT cardinality(stop_times) FROM music_soulseek_source"), ==, 2);
	/* Also when nothing looked between its first minute and its end. */
	g_free(resume(fx));
	step(fx, 20 * HOUR);
	look(fx);
	fx->slskd->logged_in = FALSE;
	watch(fx, 1);
	assert_stop(fx, "");
	step(fx, 6 * MINUTE);
	fx->slskd->logged_in = TRUE;
	look(fx);
	assert_stop(fx, "lost_twice");
}

/* Stopped, and switched on again by a person. */
static void
stopped_and_resumed(Fixture *fx)
{
	g_autofree gchar *problem = NULL;

	fx->slskd->logged_in = FALSE;
	watch(fx, 62);
	assert_stop(fx, "lost");
	problem = resume(fx);
	g_assert_nonnull(strstr(problem, "not logged in"));
	g_clear_pointer(&problem, g_free);
	assert_stop(fx, "lost");
	fx->slskd->logged_in = TRUE;
	problem = resume(fx);
	g_assert_null(problem);
	assert_stop(fx, "");
}

static void
test_login_lost_after_press(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	look(fx);
	stopped_and_resumed(fx);
	step(fx, 20 * HOUR);
	look(fx);
	lose_for(fx, 6);
	assert_stop(fx, "lost_twice");
}

static void
test_login_lost_three_days(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *problem = NULL;
	gint64 id;
	guint i;

	(void)data;
	ready(fx, TRUE);
	after_midnight(fx, 12 * HOUR);
	look(fx);
	fx->slskd->logged_in = FALSE;
	watch(fx, 62);
	assert_stop(fx, "lost");
	for (i = 0; i < 71; i++) {
		step(fx, HOUR);
		look(fx);
	}
	fx->slskd->logged_in = TRUE;
	for (i = 0; i < 6; i++) {	/* back at noon; nothing is sent till 18:00 */
		step(fx, HOUR);
		(void)turn(fx);
		g_assert_false(ask(fx, album(fx), "scheduled"));
	}
	g_assert_cmpuint(posts(fx), ==, 0);
	problem = resume(fx);
	g_assert_null(problem);
	id = album(fx);
	g_assert_true(ask(fx, id, "scheduled"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 0);	/* ten minutes more */
	assert_row(fx, id, "queued quiet");
	step(fx, 10 * MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	/* 24 more, and midnight brings no other. */
	used(fx, 24, 0, FALSE);
	after_midnight(fx, HOUR);
	id = album(fx);
	g_assert_true(ask(fx, id, "scheduled"));
	(void)turn(fx);
	assert_row(fx, id, "queued budget_half");
	step(fx, 18 * HOUR);	/* past 18:00 of Saturday */
	(void)turn(fx);
	assert_row(fx, id, "read");
}

static void
test_login_lost_restart(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	look(fx);
	/* Seen not logged in: it goes on while Axis is off. */
	fx->slskd->logged_in = FALSE;
	watch(fx, 1);
	step(fx, 2 * HOUR);
	axis_music_soulseek_set_started(fx->music);
	fx->slskd->logged_in = TRUE;
	look(fx);
	assert_stop(fx, "lost");
	g_free(resume(fx));
	assert_stop(fx, "");
	/* And while the source is off. */
	step(fx, 25 * HOUR);
	look(fx);
	fx->slskd->logged_in = FALSE;
	watch(fx, 1);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "false");
	look(fx);
	step(fx, 2 * HOUR);
	look(fx);
	assert_stop(fx, "");
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "true");
	look(fx);
	assert_stop(fx, "lost");
}

static void
test_login_lost_no_answer(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	look(fx);
	fx->slskd->fail_state = 503;
	watch(fx, 60);
	assert_stop(fx, "");
	watch(fx, 1);
	assert_stop(fx, "lost");
	g_assert_cmpint(number(fx, "SELECT (stop_seen = 'no_answer')::int FROM music_soulseek_source"), ==, 1);
}

static void
test_login_lost_mixed(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	look(fx);
	fx->slskd->fail_state = 503;
	watch(fx, 55);
	fx->slskd->fail_state = 0;
	fx->slskd->logged_in = FALSE;
	watch(fx, 5);
	assert_stop(fx, "");
	watch(fx, 1);
	assert_stop(fx, "lost");
	g_assert_cmpint(number(fx, "SELECT (stop_seen = 'both')::int FROM music_soulseek_source"), ==, 1);
}

static void
test_server_off_overnight(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	look(fx);
	/* slskd goes first, and comes back last. */
	fx->slskd->fail_state = 503;
	watch(fx, 1);
	step(fx, 8 * HOUR);
	axis_music_soulseek_set_started(fx->music);
	watch(fx, 2);
	fx->slskd->fail_state = 0;
	watch(fx, 1);
	assert_stop(fx, "");
	g_assert_false(halved(fx));
	g_assert_true(goes_out(fx));
}

static void
test_login_watch(Fixture *fx, gconstpointer data)
{
	guint before;
	gint64 next;

	(void)data;
	ready(fx, FALSE);
	next = turn(fx);
	g_assert_cmpint(next, ==, 60 * 1000);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, STATE), ==, 1);
	(void)turn(fx);	/* (a turn sooner reads nothing) */
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, STATE), ==, 1);
	step(fx, MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, STATE), ==, 2);
	/* Before a request, however lately it was read. */
	before = axis_test_slskd_count(fx->slskd, STATE);
	g_assert_true(goes_out(fx));
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, STATE), ==, before + 1);
	/* Of a stopped source too. */
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_source SET stopped_at = now(), stop_kind = 'lost'");
	step(fx, MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, STATE), ==, before + 2);
	/* Of a client that is off, never. */
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET enabled = false");
	step(fx, MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, STATE), ==, before + 2);
}

static void
test_stop_survives_restart(Fixture *fx, gconstpointer data)
{
	AxisMusic *first = fx->music;

	(void)data;
	ready(fx, FALSE);
	look(fx);
	fx->slskd->logged_in = FALSE;
	watch(fx, 62);
	fx->slskd->logged_in = TRUE;
	fx->music = music_new(fx);
	step(fx, HOUR);
	look(fx);
	assert_stop(fx, "lost");
	g_assert_false(ask(fx, album(fx), "manual"));
	axis_music_stop(fx->music);
	axis_music_unref(fx->music);
	fx->music = first;
}

static void
test_stop_needs_review(Fixture *fx, gconstpointer data)
{
	AxisDownloadTestResult result;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *problem = NULL;

	(void)data;
	ready(fx, FALSE);
	look(fx);
	fx->slskd->logged_in = FALSE;
	watch(fx, 62);
	fx->slskd->logged_in = TRUE;
	/* Off and on, and Try the connection: still stopped. */
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "false");
	(void)turn(fx);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "true");
	(void)turn(fx);
	assert_stop(fx, "lost");
	g_assert_true(axis_downloads_test_client(fx->downloads, fx->client_id, &result, &error));
	axis_download_test_result_clear(&result);
	assert_stop(fx, "lost");
	g_assert_false(ask(fx, album(fx), "manual"));
	problem = resume(fx);
	g_assert_null(problem);
	g_assert_cmpint(number(fx, "SELECT (resumed_by = 'root' AND resumed_at IS NOT NULL)::int FROM music_soulseek_source"),
		==, 1);
	problem = resume(fx);
	g_assert_nonnull(problem);
}

static void
test_press_clears_loss(Fixture *fx, gconstpointer data)
{
	(void)data;
	ready(fx, FALSE);
	look(fx);
	stopped_and_resumed(fx);
	watch(fx, 5);
	assert_stop(fx, "");
	g_assert_cmpint(number(fx, "SELECT (login_lost_at IS NULL AND lost_after_requests = '{}')::int FROM"
		" music_soulseek_source"), ==, 1);
	g_assert_false(goes_out(fx));	/* ten minutes */
	watch(fx, 5);
	g_assert_true(goes_out(fx));
}

static void
test_press_clears_silence(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *problem = NULL;

	(void)data;
	ready(fx, FALSE);
	silence(fx, 5);
	step(fx, 24 * HOUR);
	silence(fx, 1);
	assert_stop(fx, "silent");
	problem = resume(fx);
	g_assert_null(problem);
	g_assert_cmpint(number(fx, "SELECT silent FROM music_soulseek_source"), ==, 0);
	step(fx, 10 * MINUTE);
	silence(fx, 4);
	assert_stop(fx, "");
	g_assert_cmpint(number(fx, "SELECT (rest_until IS NULL)::int FROM music_soulseek_source"), ==, 1);
}

static void
test_sentinel_state(Fixture *fx, gconstpointer data)
{
	static const gchar *const secret[] = { AXIS_TEST_SLSKD_ACCOUNT, AXIS_TEST_SLSKD_VPN, KEY, "made-up peer" };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *account = NULL;
	g_autofree gchar *tables = NULL;
	g_auto(GStrv) names = NULL;
	guint i;
	guint k;

	(void)data;
	ready(fx, FALSE);
	fx->slskd->watchdog = fx->slskd->watchdog_vpn = TRUE;
	g_assert_true(goes_out(fx));
	fx->slskd->logged_in = FALSE;
	watch(fx, 62);
	assert_stop(fx, "lost");
	g_assert_true(axis_slskd_get_account(fx->downloads, fx->client_id, NULL, &account, &error));
	g_assert_cmpstr(account, ==, AXIS_TEST_SLSKD_ACCOUNT);
	tables = q(fx, "SELECT string_agg(quote_ident(table_name), ' ') FROM information_schema.tables WHERE table_schema ="
		" current_schema() AND table_type = 'BASE TABLE'");
	names = g_strsplit(tables, " ", -1);
	g_assert_cmpuint(g_strv_length(names), >, 50);
	for (i = 0; i < G_N_ELEMENTS(secret); i++) {
		g_autofree gchar *pattern = g_strdup_printf("*%s*", secret[i]);

		g_assert_cmpuint(axis_test_log_count((GLogLevelFlags)G_LOG_LEVEL_MASK, pattern), ==, 0);
		for (k = 0; names[k] != NULL; k++) {
			g_autofree gchar *n = NULL;

			/* (Where the key is kept, and nowhere else.) */
			if (strcmp(names[k], "download_client_secret") == 0)
				continue;
			n = q(fx, "SELECT count(*) FROM %s t WHERE to_jsonb(t)::text LIKE '%%%s%%'", names[k],
				secret[i]);

			if (strcmp(n, "0") != 0)
				g_error("%s holds %s", names[k], secret[i]);
		}
	}
}

/* ── The answer that comes later ────────────────────────────────── */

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

static void
test_answers_later(Fixture *fx, gconstpointer data)
{
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, TRUE);
	/* The MP3 would be taken; a better format is asked for first. */
	assert_search(fx, id, "scheduled", "waiting");
	g_assert_cmpuint(posts(fx), ==, 0);	/* (not by the search itself) */
	assert_row(fx, id, "queued");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SOULSEEK_KIND "' AND state = 'queued'"),
		==, 1);
	(void)turn(fx);
	assert_row(fx, id, "read");
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 1);
	g_assert_nonnull(strstr(axis_test_slskd_last_body(fx->slskd, POST), "\"bo sample copperfen nights\""));
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_event WHERE kind = 'soulseek'"), ==, 1);
	/* The search that the answer queued takes what there is, and asks no one. */
	forget_jobs(fx);
	assert_search(fx, id, "arrived", "grabbed");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search"), ==, 1);
	g_assert_cmpuint(posts(fx), ==, 1);
}

static void
test_hold_ends(Fixture *fx, gconstpointer data)
{
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, FALSE);
	/* Nothing can be sent: an hour later the album is searched, and takes it. */
	fx->slskd->logged_in = FALSE;
	assert_search(fx, id, "manual", "waiting");
	(void)turn(fx);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 0);
	assert_search(fx, id, "arrived", "waiting");	/* (within the hour, not) */
	step(fx, HOUR);
	(void)turn(fx);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 1);
	forget_jobs(fx);
	(void)turn(fx);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 0);	/* once */
	assert_search(fx, id, "arrived", "grabbed");
}

/* A lost search, and one that was not made, end the hold at once. */
static void
test_hold_ends_unmade(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, first, "manual"));
	fx->slskd->search_status = 500;
	(void)turn(fx);
	assert_row(fx, first, "lost");
	g_assert_cmpint(queued(fx, first, "arrived"), ==, 1);
	step(fx, MINUTE);
	g_assert_true(ask(fx, second, "manual"));
	fx->slskd->search_status = 400;
	(void)turn(fx);
	assert_row(fx, second, "not_made");
	g_assert_cmpint(queued(fx, second, "arrived"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE made"), ==, 1);
}

static void
test_hold_swallows_nothing(Fixture *fx, gconstpointer data)
{
	AxisMusicAsked asked;
	g_autoptr(GError) error = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, TRUE);
	assert_search(fx, id, "scheduled", "waiting");
	/* Search now during the hold is queued at once. */
	axis_test_db_exec(fx->t->db, "UPDATE music_search SET finished_at = finished_at - interval '1 hour', started_at ="
		" started_at - interval '1 hour'");
	g_assert_true(axis_music_ask_search(fx->music, id, FALSE, "root", &asked, &error));
	g_assert_no_error(error);
	g_assert_cmpint(asked, ==, AXIS_MUSIC_ASKED_QUEUED);
	/* While that one is in hand, the answer's own is not lost. */
	(void)turn(fx);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 0);
	g_assert_cmpint(number(fx, "SELECT for_grab::int FROM music_soulseek_search"), ==, 1);
	forget_jobs(fx);
	(void)turn(fx);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT for_grab::int FROM music_soulseek_search"), ==, 0);
}

static void
test_preferred_not_asked(Fixture *fx, gconstpointer data)
{
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "FLAC");
	ready(fx, TRUE);
	assert_search(fx, id, "manual", "grabbed");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search"), ==, 0);
}

static void
test_list_grabs_nothing(Fixture *fx, gconstpointer data)
{
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, FALSE);
	g_free(search(fx, id, "list"));
	(void)turn(fx);
	assert_row(fx, id, "read");
	g_assert_cmpint(queued(fx, id, "list"), ==, 1);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 0);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 0);
}

static void
test_no_candidate_release(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *why = NULL;
	gint64 id = album(fx);

	(void)data;
	ready(fx, TRUE);
	axis_test_db_exec(fx->t->db, "UPDATE meta_music_release SET status = 'bootleg'");
	g_assert_false(ask_why(fx, id, "manual", &why));
	g_assert_nonnull(strstr(why, "MusicBrainz lists no release"));
	g_assert_false(ask(fx, id, "scheduled"));
	/* One that a person chose is one. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET chosen_release_id = (SELECT id FROM meta_music_release)");
	g_assert_true(ask(fx, id, "manual"));
}

static void
test_dropped_when_not_needed(Fixture *fx, gconstpointer data)
{
	gint64 off = album(fx);
	gint64 removed = album(fx);
	gint64 by_hand = album(fx);
	g_autofree gchar *sql = NULL;

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, off, "manual"));
	g_assert_true(ask(fx, removed, "manual"));
	g_assert_true(ask(fx, by_hand, "list"));
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = false");
	sql = g_strdup_printf("DELETE FROM music_album WHERE id = %" G_GINT64_FORMAT, removed);
	axis_test_db_exec(fx->t->db, sql);
	(void)turn(fx);
	assert_row(fx, off, "dropped");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search WHERE album_id IS NULL AND state = 'dropped'"), ==,
		1);
	assert_row(fx, by_hand, "read");	/* whatever the switch says */
	g_assert_cmpuint(posts(fx), ==, 1);

	/* The source switched off: what waits is dropped. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = true");
	g_assert_true(ask(fx, off, "manual"));
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "false");
	g_assert_cmpint(turn(fx), ==, -1);
	assert_row(fx, off, "dropped");
	g_assert_cmpint(queued(fx, off, "arrived"), ==, 1);
}

/* ── What a crash leaves ────────────────────────────────────────── */

static void
test_crash_queued(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, id, "manual"));
	axis_test_db_exec(fx->t->db, "DELETE FROM job");
	g_assert_true(axis_music_soulseek_sweep(fx->music, &error));
	g_assert_true(axis_music_soulseek_sweep(fx->music, &error));
	g_assert_no_error(error);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SOULSEEK_KIND "' AND state = 'queued'"),
		==, 1);
	/* The job queues its own next turn, under its other key. */
	forget_jobs(fx);
	g_assert_true(axis_music_soulseek_run(fx->music, 0, NULL, &error));
	g_assert_no_error(error);
	assert_row(fx, id, "read");
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE dedupe_key = '" AXIS_MUSIC_SOULSEEK_KIND ":1' AND state ="
		" 'queued'"), ==, 1);
}

/* A row left as a crash leaves it: @state, with the id of a search that slskd
 * has (@made) or not. */
static void
left_at(
	Fixture     *fx,
	gint64       id,
	const gchar *state,
	gboolean     made
){
	static const gchar uuid[] = "3f0c8a4e-5b7d-4c21-9e6a-0d1f2a3b4c5d";
	g_autofree gchar *sql = g_strdup_printf("UPDATE music_soulseek_search SET state = '%s', slskd_id = '%s', posted_at ="
		" now() + interval '1 second' * %" G_GINT64_FORMAT " WHERE album_id = %" G_GINT64_FORMAT, state, uuid, fx->ahead,
		id);

	axis_test_db_exec(fx->t->db, sql);
	used(fx, 1, 0, TRUE);
	if (made) {
		g_autoptr(GError) error = NULL;
		AxisSlskdAnswer answer;

		g_assert_true(axis_slskd_search_start(fx->downloads, fx->client_id, NULL, uuid, "made up", &answer, &error));
		g_assert_no_error(error);
	}
}

static void
test_crash_posting(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, first, "manual"));
	left_at(fx, first, "posting", FALSE);
	(void)turn(fx);
	assert_row(fx, first, "not_made");
	g_assert_cmpuint(posts(fx), ==, 0);	/* never sent again */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE made"), ==, 1);
	g_assert_cmpint(queued(fx, first, "arrived"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET slskd_id = gen_random_uuid()");
	g_assert_true(ask(fx, second, "manual"));
	left_at(fx, second, "posting", TRUE);
	(void)turn(fx);
	assert_row(fx, second, "read");
	g_assert_cmpuint(posts(fx), ==, 1);
}

static void
test_crash_open(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);

	(void)data;
	ready(fx, FALSE);
	/* Past its 60 seconds: cancelled, and read. */
	fx->slskd->search_polls = -1;
	g_assert_true(ask(fx, first, "manual"));
	left_at(fx, first, "open", TRUE);
	step(fx, 10 * MINUTE);
	(void)turn(fx);
	assert_row(fx, first, "read");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, CANCEL), ==, 1);
	/* Found after the source was switched off: cancelled and deleted. */
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET slskd_id = gen_random_uuid()");
	g_assert_true(ask(fx, second, "manual"));
	left_at(fx, second, "open", TRUE);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "false");
	(void)turn(fx);
	assert_row(fx, second, "lost");
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, CANCEL), ==, 2);
	g_assert_cmpuint(fx->slskd->searches->len, ==, 0);
}

static void
test_slskd_restart_during_search(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, id, "manual"));
	left_at(fx, id, "open", TRUE);
	axis_test_slskd_restart(fx->slskd);
	axis_test_slskd_login(fx->slskd);
	((AxisTestSlskdSearch *)g_ptr_array_index(fx->slskd->searches, 0))->responses = 0;
	(void)turn(fx);
	assert_row(fx, id, "lost");
	g_assert_cmpint(number(fx, "SELECT silent FROM music_soulseek_source"), ==, 0);
	g_assert_cmpint(number(fx, "SELECT (problem LIKE 'slskd restarted%')::int FROM music_soulseek_search"), ==, 1);
	g_assert_cmpint(queued(fx, id, "arrived"), ==, 1);
}

static void
test_crash_before_delete(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, id, "manual"));
	left_at(fx, id, "open", TRUE);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET state = 'read', ended_at = now(), for_grab = false");
	(void)turn(fx);
	g_assert_cmpuint(fx->slskd->searches->len, ==, 0);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search WHERE deleted_at IS NOT NULL"), ==, 1);
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 1);
}

/* ── One press, one slskd, its failures ─────────────────────────── */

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

/* One press of Search by hand is one search of Soulseek and of each indexer:
 * the queued look that follows its answer asks nobody anew. */
static void
test_list_once(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *how = NULL;
	gint64 id = copperfen(fx);
	guint n_again = 0;
	guint asked;
	guint i;

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, FALSE);
	g_free(search(fx, id, "list"));
	asked = axis_test_newznab_n_searches(fx->nzb);
	g_assert_cmpuint(asked, >, 0);
	for (i = 0; i < 8; i++) {
		(void)turn(fx);
		step(fx, MINUTE);
		/* (Past what the indexers' answers are reused for.) */
		axis_test_db_exec(fx->t->db, "UPDATE indexer_search SET created_at = now() - interval '2 hours', expires_at = now() -"
			" interval '1 hour'");
		n_again += run_list_job(fx, id);
	}
	g_assert_cmpuint(n_again, ==, 1);
	g_assert_cmpuint(posts(fx), ==, 1);
	g_assert_cmpuint(axis_test_newznab_n_searches(fx->nzb), ==, asked);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search"), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	/* The list still has what the indexers said, and how it came. */
	how = q(fx, "SELECT concat_ws(' ', outcome, (SELECT count(*) FROM music_candidate c WHERE c.search_id = s.id), how) FROM"
		" music_search s ORDER BY id DESC LIMIT 1");
	g_test_message("%s", how);
	g_assert_true(g_str_has_prefix(how, "listed 1 NewsOwl"));
	g_assert_nonnull(strstr(how, ": 1 release; Soulseek: 1 person answered"));
	g_assert_null(strstr(how, "answers later"));
	/* It is the list of the press, and no second one. */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_search"), ==, 1);
}

/* A person's press while the list waits to be shown again asks. */
static void
test_list_pressed_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisMusicAsked asked;
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, FALSE);
	g_free(search(fx, id, "list"));
	(void)turn(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE state = 'queued' AND (payload->>'kept')::boolean"), ==, 1);
	g_assert_true(axis_music_ask_search(fx->music, id, TRUE, "root", &asked, &error));
	g_assert_no_error(error);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM job WHERE state = 'queued' AND payload ? 'kept'"), ==, 0);
	step(fx, MINUTE);
	g_assert_cmpuint(run_list_job(fx, id), ==, 1);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 2);
}

static gpointer
switch_off(gpointer data)
{
	Fixture *fx = data;

	while (posts(fx) == 0)
		g_usleep(5 * 1000);
	set(fx, AXIS_MUSIC_SETTING_SOULSEEK, "false");
	return GUINT_TO_POINTER(posts(fx));
}

/* Switched off while a busy slskd is waited for: it is not asked again. */
static void
test_busy_switched_off(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);
	GThread *thread;
	guint at_off;

	(void)data;
	ready(fx, FALSE);
	fx->slskd->search_busy = 2;
	g_assert_true(ask(fx, id, "manual"));
	thread = g_thread_new("off", switch_off, fx);
	(void)turn(fx);
	at_off = GPOINTER_TO_UINT(g_thread_join(thread));
	g_assert_cmpuint(posts(fx), ==, at_off);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE made"), ==, 0);
	(void)turn(fx);
	assert_row(fx, id, "dropped");
}

static gpointer
half_a_minute(gpointer data)
{
	Fixture *fx = data;

	while (posts(fx) == 0)
		g_usleep(5 * 1000);
	step(fx, 30);
	return NULL;
}

/* The waits count from the request that slskd took, not from the one that it
 * refused as busy. */
static void
test_busy_gap(Fixture *fx, gconstpointer data)
{
	GThread *thread;
	gint64 second;
	gint64 third;

	(void)data;
	ready(fx, TRUE);
	fx->slskd->search_busy = 1;
	g_assert_true(ask(fx, album(fx), "scheduled"));
	thread = g_thread_new("clock", half_a_minute, fx);
	(void)turn(fx);
	g_thread_join(thread);
	g_assert_cmpuint(posts(fx), ==, 2);
	second = album(fx);
	g_assert_true(ask(fx, second, "manual"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 2);
	assert_row(fx, second, "queued gap");
	step(fx, 30);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 3);
	/* And the schedule's 12 minutes. */
	third = album(fx);
	g_assert_true(ask(fx, third, "scheduled"));
	step(fx, 12 * MINUTE - 40);
	(void)turn(fx);
	assert_row(fx, third, "queued schedule_gap");
	step(fx, 15);
	(void)turn(fx);
	assert_row(fx, third, "read");
	/* One use each, though one of them was asked for twice. */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE made"), ==, 3);
}

static gpointer
log_out(gpointer data)
{
	Fixture *fx = data;

	while (posts(fx) == 0)
		g_usleep(5 * 1000);
	fx->slskd->logged_in = FALSE;
	return NULL;
}

/* Nor while the login went meanwhile; the next turn with it makes the search. */
static void
test_busy_logged_out(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);
	GThread *thread;

	(void)data;
	ready(fx, FALSE);
	fx->slskd->search_busy = 1;
	g_assert_true(ask(fx, id, "manual"));
	thread = g_thread_new("login", log_out, fx);
	(void)turn(fx);
	g_thread_join(thread);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, id, "queued logged_out");
	g_assert_cmpint(number(fx, "SELECT cardinality(lost_after_requests) FROM music_soulseek_source"), ==, 0);
	fx->slskd->logged_in = TRUE;
	step(fx, MINUTE);
	(void)turn(fx);
	assert_row(fx, id, "read");
}

/* A search that one slskd cannot delete does not keep another's. */
static void
test_delete_blocked(Fixture *fx, gconstpointer data)
{
	AxisTestSlskd *now = fx->slskd;
	AxisTestSlskd *old = axis_test_slskd_new(KEY, fx->folder);
	gint64 current = fx->client_id;
	guint i;

	(void)data;
	old->logged_in = TRUE;
	axis_test_slskd_set(&old->search_answers, ONE_PEER);
	old->search_responses = 1;
	fx->slskd = old;
	fx->client_id = add_slskd(fx, "The old one");
	ready(fx, FALSE);
	g_assert_true(ask(fx, album(fx), "manual"));
	(void)turn(fx);
	/* It went away before the search was deleted there. */
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET deleted_at = NULL");
	old->down = TRUE;
	fx->slskd = now;
	fx->client_id = current;
	ready(fx, FALSE);
	for (i = 0; i < 3; i++) {
		step(fx, MINUTE);
		g_assert_true(ask(fx, album(fx), "manual"));
		(void)turn(fx);
	}
	g_assert_cmpuint(now->searches->len, ==, 0);
	g_assert_cmpuint(axis_test_slskd_count(now, DROP), ==, 3);
	/* The old one's is tried again, and given up after a week. */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search WHERE deleted_at IS NULL"), ==, 1);
	step(fx, 7 * 24 * HOUR);
	(void)turn(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search WHERE deleted_at IS NULL"), ==, 0);
	axis_test_slskd_free(old);
}

/* One that waits to be made again, and whose old record slskd will not delete,
 * is made all the same after an hour. */
static void
test_delete_waiting(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);

	(void)data;
	ready(fx, FALSE);
	g_assert_true(ask(fx, id, "manual"));
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET slskd_id = gen_random_uuid()");
	fx->slskd->delete_status = 500;
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 1);
	step(fx, 5 * MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 1);
	g_assert_cmpuint(posts(fx), ==, 0);
	step(fx, HOUR);
	(void)turn(fx);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, id, "read");
}

/* slskd's own failures do not use up an album's searches for a year. */
static void
test_cap_failed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *why = NULL;
	gint64 id = album(fx);
	guint i;

	(void)data;
	ready(fx, TRUE);
	fx->slskd->search_status = 500;
	for (i = 0; i < 3; i++) {
		g_assert_true(ask(fx, id, "scheduled"));
		(void)turn(fx);
		assert_row(fx, id, "lost");
		step(fx, 13 * MINUTE);
	}
	fx->slskd->search_status = 0;
	step(fx, 30 * 24 * HOUR);
	(void)ask_why(fx, id, "scheduled", &why);
	g_assert_null(why);
	(void)turn(fx);
	assert_row(fx, id, "read");
	g_assert_cmpint(number(fx, "SELECT failures FROM music_soulseek_source"), ==, 0);
}

/* An slskd that fails each search is asked for one an hour, a person's too,
 * after the third in a row. */
static void
test_failing(Fixture *fx, gconstpointer data)
{
	static const guint status[] = { 500, 400, 403 };
	gint64 id = 0;
	guint i;

	(void)data;
	ready(fx, TRUE);
	for (i = 0; i < 3; i++) {
		fx->slskd->search_status = status[i];
		id = album(fx);
		g_assert_true(ask(fx, id, "scheduled"));
		(void)turn(fx);
		step(fx, 13 * MINUTE);
	}
	g_assert_cmpuint(posts(fx), ==, 3);
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET state = 'dropped', ended_at = now() WHERE state = 'queued'");
	fx->slskd->search_status = 500;
	for (i = 0; i < 12; i++) {
		id = album(fx);
		g_assert_true(ask(fx, id, i % 2 == 0 ? "manual" : "scheduled"));
	}
	(void)turn(fx);
	assert_row(fx, id, "queued failing");
	for (i = 0; i < 4 * 60; i++) {
		step(fx, MINUTE);
		(void)turn(fx);
	}
	g_assert_cmpuint(posts(fx), >=, 6);
	g_assert_cmpuint(posts(fx), <=, 8);
	/* One that succeeds ends it. */
	fx->slskd->search_status = 0;
	step(fx, HOUR);
	(void)turn(fx);
	step(fx, MINUTE);
	i = posts(fx);
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, i + 1);
	g_assert_cmpint(number(fx, "SELECT (failures = 0 AND failing_until IS NULL)::int FROM music_soulseek_source"), ==, 1);
}

/* As above, for a request that slskd refused (400), which counts for nothing. */
static void
test_cap_not_made(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *why = NULL;
	gint64 id = album(fx);
	guint i;

	(void)data;
	ready(fx, TRUE);
	fx->slskd->search_status = 400;
	for (i = 0; i < 3; i++) {
		g_assert_true(ask(fx, id, "scheduled"));
		(void)turn(fx);
		assert_row(fx, id, "not_made");
		step(fx, 13 * MINUTE);
	}
	fx->slskd->search_status = 0;
	(void)ask_why(fx, id, "scheduled", &why);
	g_assert_null(why);
}

/* The client saved again, with what is given of it. */
static void
save_slskd(
	Fixture     *fx,
	const gchar *address,
	const gchar *base_path,
	const gchar *key,
	gint         priority
){
	g_autoptr(GError) error = NULL;
	AxisDownloadClientSpec spec;
	gint64 id = 0;

	memset(&spec, 0, sizeof(spec));
	spec.name = "Made up slskd, renamed";
	spec.kind = AXIS_DOWNLOAD_SLSKD_NAME;
	spec.address = address;
	spec.base_path = base_path;
	spec.priority = priority;
	spec.enabled = TRUE;
	spec.secret = key;
	g_assert_true(axis_downloads_save_client(fx->downloads, fx->client_id, &spec, &id, &error));
	g_assert_no_error(error);
}

static gboolean
confirmed(Fixture *fx)
{
	g_autoptr(AxisMusicSoulseek) source = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_soulseek_get(fx->music, &source, &error));
	g_assert_no_error(error);
	return source->confirmed;
}

/* The same client with another address, base path or key may be another slskd,
 * with another account: nothing is sent before that is confirmed. */
static void
test_client_changed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisTestSlskd *other = axis_test_slskd_new(KEY, fx->folder);
	gint64 id = album(fx);
	guint there;

	(void)data;
	other->logged_in = TRUE;
	ready(fx, FALSE);
	/* Its name and priority say nothing of which slskd it is. */
	save_slskd(fx, fx->slskd->base, NULL, NULL, AXIS_DOWNLOAD_PRIORITY_HIGH);
	g_assert_true(confirmed(fx));
	/* A search that waited from before is not sent there either. */
	g_assert_true(ask(fx, id, "manual"));
	save_slskd(fx, other->base, NULL, NULL, AXIS_DOWNLOAD_PRIORITY_NORMAL);
	g_assert_false(confirmed(fx));
	(void)turn(fx);
	there = axis_test_slskd_count(other, POST);
	g_assert_false(ask(fx, album(fx), "manual"));
	assert_row(fx, id, "queued account");
	g_assert_true(axis_music_soulseek_confirm_account(fx->music, "root", &error));
	g_assert_no_error(error);
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(other, POST), ==, 1);
	save_slskd(fx, other->base, "/made-up", NULL, AXIS_DOWNLOAD_PRIORITY_NORMAL);
	g_assert_false(confirmed(fx));
	g_assert_true(axis_music_soulseek_confirm_account(fx->music, "root", &error));
	g_assert_true(confirmed(fx));
	save_slskd(fx, other->base, "/made-up", "another-made-up-key-55", AXIS_DOWNLOAD_PRIORITY_NORMAL);
	g_assert_false(confirmed(fx));
	axis_test_slskd_free(other);
	g_assert_cmpuint(there, ==, 0);
	g_assert_cmpuint(posts(fx), ==, 0);
}

/* 409 though slskd's state says logged in: how often it is asked in an hour. */
static void
test_conflict_repeats(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	ready(fx, FALSE);
	fx->slskd->search_status = 409;
	g_assert_true(ask(fx, album(fx), "manual"));
	for (i = 0; i < 60; i++) {
		(void)turn(fx);
		step(fx, MINUTE);
	}
	g_assert_cmpuint(posts(fx), ==, 3);	/* at once, and after 15 and 30 minutes: then it is failing */
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_use WHERE made"), ==, 0);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 3);
}

/* ── A late answer, and what a restart or a busy slskd leaves ───── */

/* How many releases the page of Search by hand lists, and its words. */
static gint64
listed(Fixture *fx)
{
	g_autofree gchar *text = q(fx, "SELECT outcome || ': ' || outcome_text || ' / ' || how FROM music_search"
		" WHERE cause = 'list' ORDER BY id DESC LIMIT 1");

	g_test_message("%s", text);
	return number(fx, "SELECT count(*) FROM music_candidate WHERE search_id = (SELECT max(id) FROM music_search"
		" WHERE cause = 'list')");
}

/* Soulseek's answer comes after the indexers' answers expired (15 minutes) and
 * the job that removes them ran (every 5): the list keeps what it had. */
static void
test_list_expired(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 id = copperfen(fx);
	guint n = 0;

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, FALSE);
	g_free(search(fx, id, "list"));
	g_assert_cmpint(listed(fx), ==, 1);
	step(fx, 20 * MINUTE);
	axis_test_db_exec(fx->t->db, "UPDATE indexer_search SET created_at = now() - interval '20 minutes', expires_at = now() -"
		" interval '5 minutes'");
	g_assert_true(axis_indexers_expire(fx->indexers, &n, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n, ==, 1);
	(void)turn(fx);
	assert_row(fx, id, "read");
	g_assert_cmpuint(run_list_job(fx, id), ==, 1);
	g_assert_cmpint(listed(fx), ==, 1);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_search WHERE outcome = 'listed' AND how LIKE '%Soulseek: 1 person"
		" answered' AND outcome_text LIKE '1 release was found%'"), ==, 1);
}

/* A newer press waits for an answer of its own: the earlier one's is not said
 * to be it. */
static void
test_list_newer_waits(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *waits = NULL;
	g_autofree gchar *told = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, FALSE);
	g_free(search(fx, id, "list"));
	(void)turn(fx);
	assert_row(fx, id, "read");
	forget_jobs(fx);
	g_free(search(fx, id, "list"));
	assert_row(fx, id, "queued");
	g_assert_true(axis_music_run_list_again(fx->music, id, &error));
	g_assert_no_error(error);
	waits = q(fx, "SELECT how FROM music_search ORDER BY id DESC LIMIT 1");
	g_assert_true(g_str_has_suffix(waits, "; Soulseek, which answers later"));
	step(fx, MINUTE);
	(void)turn(fx);
	g_assert_cmpuint(run_list_job(fx, id), ==, 1);
	told = q(fx, "SELECT how FROM music_search ORDER BY id DESC LIMIT 1");
	g_assert_true(g_str_has_suffix(told, ": 1 release; Soulseek: 1 person answered"));
}

/* With slskd and no indexer, a search that slskd failed is not said to be for
 * want of an indexer. */
static void
test_list_lost_no_indexer(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = NULL;
	g_autofree gchar *outcome = NULL;
	g_autofree gchar *how = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	ready(fx, FALSE);
	fx->slskd->search_status = 500;
	first = search(fx, id, "list");
	g_assert_cmpstr(first, ==, "listed");
	(void)turn(fx);
	assert_row(fx, id, "lost");
	g_assert_cmpuint(run_list_job(fx, id), ==, 1);
	(void)listed(fx);
	outcome = q(fx, "SELECT outcome FROM music_search ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(outcome, ==, "listed");
	how = q(fx, "SELECT how FROM music_search ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(how, ==, "Soulseek: its search has no answer: slskd failed to make it");
}

/* An indexer that failed the press gave no answer: the list goes on saying
 * why, once Soulseek's came. */
static void
test_list_indexer_failed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *how = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	gint64 id = copperfen(fx);

	(void)data;
	usenet(fx, "MP3 320");
	ready(fx, FALSE);
	axis_test_newznab_free(fx->nzb);
	fx->nzb = NULL;
	g_free(search(fx, id, "list"));
	before = q(fx, "SELECT outcome || ': ' || outcome_text FROM music_search ORDER BY id DESC LIMIT 1");
	g_assert_nonnull(strstr(before, "could not get an answer from the indexer"));
	(void)turn(fx);
	g_assert_cmpuint(run_list_job(fx, id), ==, 1);
	after = q(fx, "SELECT outcome || ': ' || outcome_text FROM music_search ORDER BY id DESC LIMIT 1");
	g_assert_cmpstr(after, ==, before);
	how = q(fx, "SELECT how FROM music_search ORDER BY id DESC LIMIT 1");
	g_assert_true(g_str_has_suffix(how, "Soulseek: 1 person answered"));
}

/* Each search that cannot be deleted is tried once in the one turn, and a key
 * that is refused is every search's: one call. */
static void
test_delete_same_turn(Fixture *fx, gconstpointer data)
{
	guint i;

	(void)data;
	ready(fx, FALSE);
	for (i = 0; i < 3; i++) {
		step(fx, MINUTE);
		g_assert_true(ask(fx, album(fx), "manual"));
		(void)turn(fx);
	}
	axis_test_slskd_forget_calls(fx->slskd);
	/* Each alone fails: every one is tried in the one turn. */
	axis_test_db_exec(fx->t->db, "UPDATE music_soulseek_search SET deleted_at = NULL");
	fx->slskd->delete_status = 500;
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 3);
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 3);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search WHERE delete_next_at IS NOT NULL"), ==, 3);
	step(fx, 11 * MINUTE);
	fx->slskd->delete_status = 401;
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 4);
	(void)turn(fx);
	g_assert_cmpuint(axis_test_slskd_count(fx->slskd, DROP), ==, 4);
	step(fx, 11 * MINUTE);
	fx->slskd->delete_status = 0;
	(void)turn(fx);
	g_assert_cmpint(number(fx, "SELECT count(*) FROM music_soulseek_search WHERE deleted_at IS NULL OR delete_failed_at IS"
		" NOT NULL OR delete_next_at IS NOT NULL"), ==, 0);
}

/* The run of failures and its wait are the same after a restart. */
static void
test_failing_restart(Fixture *fx, gconstpointer data)
{
	gint64 id = 0;
	guint i;

	(void)data;
	ready(fx, FALSE);
	fx->slskd->search_status = 500;
	for (i = 0; i < 3; i++) {
		id = album(fx);
		g_assert_true(ask(fx, id, "manual"));
		(void)turn(fx);
		step(fx, MINUTE);
		axis_music_soulseek_set_started(fx->music);
	}
	g_assert_cmpint(number(fx, "SELECT failures FROM music_soulseek_source"), ==, 3);
	id = album(fx);
	g_assert_true(ask(fx, id, "manual"));
	axis_music_soulseek_set_started(fx->music);
	(void)turn(fx);
	assert_row(fx, id, "queued failing");
	g_assert_cmpuint(posts(fx), ==, 3);
	fx->slskd->search_status = 0;
	step(fx, HOUR);
	(void)turn(fx);
	assert_row(fx, id, "read");
}

/* slskd was busy at each of the three tries: no request was made, so no wait
 * of another search counts from one. */
static void
test_busy_to_the_end(Fixture *fx, gconstpointer data)
{
	gint64 first = album(fx);
	gint64 second = album(fx);

	(void)data;
	ready(fx, TRUE);
	fx->slskd->search_busy = 3;
	g_assert_true(ask(fx, first, "scheduled"));
	(void)turn(fx);
	g_assert_cmpuint(posts(fx), ==, 3);
	assert_row(fx, first, "queued busy");
	g_assert_true(ask(fx, second, "scheduled"));
	step(fx, MINUTE);
	(void)turn(fx);
	assert_row(fx, second, "read");
}

static gpointer
change_address(gpointer data)
{
	Fixture *fx = data;

	while (posts(fx) == 0)
		g_usleep(5 * 1000);
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET base_path = '/made-up' WHERE kind = '" AXIS_DOWNLOAD_SLSKD_NAME "'");
	return NULL;
}

/* The client becomes another slskd while a busy one is waited for. */
static void
test_busy_client_changed(Fixture *fx, gconstpointer data)
{
	gint64 id = album(fx);
	GThread *thread;

	(void)data;
	ready(fx, FALSE);
	fx->slskd->search_busy = 2;
	g_assert_true(ask(fx, id, "manual"));
	thread = g_thread_new("address", change_address, fx);
	(void)turn(fx);
	g_thread_join(thread);
	g_assert_cmpuint(posts(fx), ==, 1);
	assert_row(fx, id, "queued account");
}

#define ADD(name, func) AXIS_TEST_ADD_DB_CASE("/music/soulseek/" name, Fixture, NULL, func)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	ADD("schema-checks", test_schema_checks);
	ADD("schema-album-removed", test_schema_album_removed);
	ADD("off-by-default", test_off_by_default);
	ADD("schedule-off-by-default", test_schedule_off_by_default);
	ADD("account-first", test_account_first);
	ADD("account-other-client", test_account_other_client);
	ADD("client-changed", test_client_changed);
	ADD("causes", test_causes);
	ADD("retry-never-searches", test_retry_never_searches);
	ADD("person-search-six-hours", test_person_search_six_hours);
	ADD("query-words", test_query_words);
	ADD("one-query", test_one_query);
	ADD("one-at-a-time", test_one_at_a_time);
	ADD("gap", test_gap);
	ADD("schedule-gap", test_schedule_gap);
	ADD("clock-set-back", test_clock_set_back);
	ADD("budget-hour", test_budget_hour);
	ADD("budget-day", test_budget_day);
	ADD("budget-half-for-schedule", test_budget_half_for_schedule);
	ADD("budget-ceiling", test_budget_ceiling);
	ADD("budget-survives-restart", test_budget_survives_restart);
	ADD("budget-in-the-job", test_budget_in_the_job);
	ADD("album-cap", test_album_cap);
	ADD("cap-failed", test_cap_failed);
	ADD("cap-not-made", test_cap_not_made);
	ADD("failing", test_failing);
	ADD("search-bounded", test_search_bounded);
	ADD("busy", test_busy);
	ADD("busy-switched-off", test_busy_switched_off);
	ADD("busy-logged-out", test_busy_logged_out);
	ADD("busy-gap", test_busy_gap);
	ADD("silence-rests", test_silence_rests);
	ADD("silence-stops", test_silence_stops);
	ADD("few-files-not-silent", test_few_files_not_silent);
	ADD("not-logged-in", test_not_logged_in);
	ADD("conflict-repeats", test_conflict_repeats);
	ADD("key-refused", test_key_refused);
	ADD("login-lost-under-five", test_login_lost_under_five);
	ADD("login-lost-after-requests", test_login_lost_after_requests);
	ADD("login-lost-short", test_login_lost_short);
	ADD("half-budget-over-midnight", test_half_budget_over_midnight);
	ADD("login-lost-long", test_login_lost_long);
	ADD("login-lost-twice", test_login_lost_twice);
	ADD("login-lost-after-press", test_login_lost_after_press);
	ADD("login-lost-three-days", test_login_lost_three_days);
	ADD("login-lost-restart", test_login_lost_restart);
	ADD("login-lost-no-answer", test_login_lost_no_answer);
	ADD("login-lost-mixed", test_login_lost_mixed);
	ADD("server-off-overnight", test_server_off_overnight);
	ADD("login-watch", test_login_watch);
	ADD("stop-survives-restart", test_stop_survives_restart);
	ADD("stop-needs-review", test_stop_needs_review);
	ADD("press-clears-loss", test_press_clears_loss);
	ADD("press-clears-silence", test_press_clears_silence);
	ADD("sentinel-state", test_sentinel_state);
	ADD("answers-later", test_answers_later);
	ADD("hold-ends", test_hold_ends);
	ADD("hold-ends-unmade", test_hold_ends_unmade);
	ADD("hold-swallows-nothing", test_hold_swallows_nothing);
	ADD("preferred-not-asked", test_preferred_not_asked);
	ADD("list-grabs-nothing", test_list_grabs_nothing);
	ADD("list-once", test_list_once);
	ADD("list-pressed-again", test_list_pressed_again);
	ADD("no-candidate-release", test_no_candidate_release);
	ADD("dropped-when-not-needed", test_dropped_when_not_needed);
	ADD("crash-queued", test_crash_queued);
	ADD("crash-posting", test_crash_posting);
	ADD("crash-open", test_crash_open);
	ADD("slskd-restart-during-search", test_slskd_restart_during_search);
	ADD("crash-before-delete", test_crash_before_delete);
	ADD("delete-blocked", test_delete_blocked);
	ADD("delete-waiting", test_delete_waiting);
	ADD("list-expired", test_list_expired);
	ADD("list-newer-waits", test_list_newer_waits);
	ADD("list-lost-no-indexer", test_list_lost_no_indexer);
	ADD("list-indexer-failed", test_list_indexer_failed);
	ADD("delete-same-turn", test_delete_same_turn);
	ADD("failing-restart", test_failing_restart);
	ADD("busy-to-the-end", test_busy_to_the_end);
	ADD("busy-client-changed", test_busy_client_changed);
	return g_test_run();
}
