/*
 * test-music.c - the Music module's search with a real database
 * (add-music-module, stage 1b): an album's search at the indexers, the
 * decision of its format profile and of the matching rules on what they
 * answer, the grab through a download client and the album's state after
 * it, the scheduler's pacing and the twenty searches, and the order of
 * sources
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (music): FLAC before MP3; A lower format after the wait;
 * Another album of the same artist; A single in an album's search; A
 * remaster; Pacing; Twenty searches; Usenet before torrents; A better
 * format from a later source.  The album is "Copperfen Nights" by Bo
 * Sample, stored from a stand-in MusicBrainz on loopback
 * (tests/axis-test-musicbrainz.h, whose fixtures are made up); a search
 * asks it nothing.  The indexers are a Newznab stand-in (Usenet) and a
 * Torznab one (torrents) that offer a music search (tests/axis-test-
 * newznab.h), the download clients fakes (tests/axis-test-download.h).
 * Every release name, group and size is made up.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <string.h>

#include "axis-test-books.h"
#include "axis-test-browse.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-library.h"
#include "axis-test-musicbrainz.h"
#include "axis-test-newznab.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "core/axis-error.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-newznab.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-musicbrainz-parse.h"
#include "modules/music/axis-music.h"
#include "storage/axis-storage.h"

#define WAIT 5000
#define NZB_KEY "fixture-key-music-3b81"
#define TORZNAB_KEY "fixture-key-music-torrents-55c2"

/* Sizes that fit the album's 37 minutes: FLAC about 1,070 kbit/s, MP3 320
 * and V0 within their floors. */
#define FLAC_BYTES   300000000
#define FLAC24_BYTES 900000000
#define MP3_BYTES     90000000
#define V0_BYTES      70000000

typedef struct
{
	AxisTestLibrary      *t;
	gchar                *disk;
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
	AxisTestNewznab      *torznab;
	AxisTestDownloadFake *fake;
	gint64                nzb_client;
	gint64                torrent_client;
} Fixture;

static AxisModuleInfo meta_stand_in;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisMetaTuning tuning;
	AxisIndexerTuning indexer_tuning;
	AxisDownloadTuning download_tuning;

	(void)data;
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(8);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "music", AXIS_MEDIA_MUSIC);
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
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_newznab_kind(), &error));
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_torznab_kind(), &error));
	memset(&indexer_tuning, 0, sizeof(indexer_tuning));
	indexer_tuning.request_timeout_ms = 3000;
	indexer_tuning.wait_ms = 5000;
	axis_indexers_set_tuning(fx->indexers, &indexer_tuning);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_TORRENT), &error));
	memset(&download_tuning, 0, sizeof(download_tuning));
	download_tuning.request_timeout_ms = 1500;
	axis_downloads_set_tuning(fx->downloads, &download_tuning);
	fx->music = axis_music_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);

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
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_test_newznab_free(fx->nzb);
	axis_test_newznab_free(fx->torznab);
	axis_test_download_fake_free(fx->fake);
	axis_meta_unref(fx->meta);
	axis_test_musicbrainz_free(fx->mb);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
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

static const gchar music_caps[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<caps><limits max=\"100\" default=\"50\"/>"
	"<searching><search available=\"yes\" supportedParams=\"q\"/>"
	"<movie-search available=\"yes\" supportedParams=\"q,imdbid\"/>"
	"<music-search available=\"yes\" supportedParams=\"q,artist,album\"/></searching>"
	"<categories><category id=\"2000\" name=\"Movies\"><subcat id=\"2040\" name=\"HD\"/></category>"
	"<category id=\"3000\" name=\"Audio\"><subcat id=\"3010\" name=\"MP3\"/><subcat id=\"3030\" name=\"Audiobook\"/>"
	"<subcat id=\"3040\" name=\"Lossless\"/></category>"
	"</categories></caps>\n";

/* One release's <item> for Usenet, @hours old, in @category. */
static gchar *
nzb_item(
	const gchar *title,
	const gchar *guid,
	gint         hours,
	gint         category,
	gint64       size
){
	g_autoptr(GDateTime) now = g_date_time_new_now_utc();
	g_autoptr(GDateTime) then = g_date_time_add_hours(now, -hours);
	g_autofree gchar *date = g_date_time_format(then, "%a, %d %b %Y %H:%M:%S +0000");

	return g_strdup_printf("<item><title>%s</title><guid isPermaLink=\"true\">@ORIGIN@/details/%s</guid>"
		"<link>@FILES@@BASE@/api?t=get&amp;id=%s&amp;apikey=@KEY@</link><pubDate>%s</pubDate>"
		"<enclosure url=\"@FILES@@BASE@/api?t=get&amp;id=%s&amp;apikey=@KEY@\" length=\"%" G_GINT64_FORMAT "\""
		" type=\"application/x-nzb\"/><newznab:attr name=\"category\" value=\"%d\"/>"
		"<newznab:attr name=\"size\" value=\"%" G_GINT64_FORMAT "\"/></item>", title, guid, guid, date, guid, size,
		category, size);
}

/* One release's <item> for torrents (a magnet, so that nothing is fetched),
 * @hours old, with @seeders. */
static gchar *
torrent_item(
	const gchar *title,
	const gchar *hash,
	gint         hours,
	gint         category,
	gint64       size,
	gint         seeders
){
	g_autoptr(GDateTime) now = g_date_time_new_now_utc();
	g_autoptr(GDateTime) then = g_date_time_add_hours(now, -hours);
	g_autofree gchar *date = g_date_time_format(then, "%a, %d %b %Y %H:%M:%S +0000");

	return g_strdup_printf("<item><title>%s</title><guid>%s</guid><pubDate>%s</pubDate>"
		"<size>%" G_GINT64_FORMAT "</size><link>magnet:?xt=urn:btih:%s&amp;dn=album</link>"
		"<torznab:attr name=\"category\" value=\"%d\"/><torznab:attr name=\"seeders\" value=\"%d\"/>"
		"<torznab:attr name=\"infohash\" value=\"%s\"/></item>", title, hash, date, size, hash, category, seeders, hash);
}

static gchar *
torrent_feed(const gchar *items)
{
	return g_strdup_printf("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<rss version=\"2.0\" "
		"xmlns:torznab=\"http://torznab.com/schemas/2015/feed\"><channel><title>Stand-in</title>"
		"<torznab:response offset=\"0\" total=\"1\"/>%s</channel></rss>\n", items);
}

/* An indexer source of @kind at @nzb's address, switched on and tested. */
static void
add_source(
	Fixture         *fx,
	AxisTestNewznab *nzb,
	const gchar     *kind,
	const gchar     *name,
	const gchar     *key
){
	g_autofree gchar *base = axis_test_newznab_base(nzb);
	g_autoptr(GError) error = NULL;
	AxisIndexerSourceSpec spec;
	gint64 source_id = 0;

	axis_test_newznab_set_caps(nzb, music_caps);
	memset(&spec, 0, sizeof(spec));
	spec.name = name;
	spec.kind = kind;
	spec.address = base;
	spec.enabled = TRUE;
	spec.secret = key;
	g_assert_true(axis_indexers_save_source(fx->indexers, 0, &spec, &source_id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_indexers_test_source(fx->indexers, source_id, NULL, &error));
	g_assert_no_error(error);
}

/* A download client of @kind on the fake. */
static gint64
add_client(
	Fixture     *fx,
	const gchar *kind,
	const gchar *name
){
	g_autofree gchar *client = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadClientSpec spec;
	gint64 id = 0;

	if (fx->fake == NULL)
		fx->fake = axis_test_download_fake_new(AXIS_TEST_DOWNLOAD_PASSWORD);
	client = axis_test_download_fake_base(fx->fake);
	memset(&spec, 0, sizeof(spec));
	spec.name = name;
	spec.kind = kind;
	spec.address = client;
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = TRUE;
	spec.secret = AXIS_TEST_DOWNLOAD_PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, &id, &error));
	g_assert_no_error(error);
	return id;
}

/* A Usenet indexer that offers a music search, answering every search with
 * @items (made by nzb_item()), and a Usenet client. */
static void
usenet(
	Fixture     *fx,
	const gchar *items
){
	g_autofree gchar *feed = axis_test_newznab_feed(items, 0, 0, 0, 0);

	fx->nzb = axis_test_newznab_new(NZB_KEY, FALSE, "");
	axis_test_newznab_set_search(fx->nzb, NULL, feed);
	add_source(fx, fx->nzb, AXIS_INDEXER_NEWZNAB_NAME, "NewsOwl", NZB_KEY);
	fx->nzb_client = add_client(fx, "fixturenzb", "Usenet");
}

/* A torrent indexer answering with @items (made by torrent_item()), and a
 * torrent client. */
static void
torrents(
	Fixture     *fx,
	const gchar *items
){
	g_autofree gchar *feed = torrent_feed(items);

	fx->torznab = axis_test_newznab_new(TORZNAB_KEY, TRUE, "");
	axis_test_newznab_set_search(fx->torznab, NULL, feed);
	add_source(fx, fx->torznab, AXIS_INDEXER_TORZNAB_NAME, "Tidepool", TORZNAB_KEY);
	fx->torrent_client = add_client(fx, "fixture", "Torrents");
}

/* Copperfen Nights by Bo Sample stored from the stand-in MusicBrainz, its
 * releases too, and added with the Music folder and the format profile
 * @profile (0: the one new albums take, MP3 first): the album's id.
 * Nothing is searched at the add. */
static gint64
copperfen_as(
	Fixture *fx,
	gint64   profile
){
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
	add.profile_id = profile;
	g_assert_true(axis_music_add(fx->music, &add, "root", &album, &error));
	g_assert_no_error(error);
	g_assert_cmpint(album, >, 0);
	g_assert_true(axis_music_fetch_releases(fx->music, title, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 0);
	return album;
}

/* Copperfen Nights added with the profile "Lossless", which most of these
 * tests are about. */
static gint64
copperfen(Fixture *fx)
{
	return copperfen_as(fx, query_int(fx, "SELECT id FROM music_profile WHERE name = 'Lossless'"));
}

static AxisAcquireSearchReport
search(
	Fixture     *fx,
	gint64       album,
	const gchar *cause
){
	AxisAcquireSearchReport report;
	g_autoptr(GError) error = NULL;

	memset(&report, 0, sizeof(report));
	g_assert_true(axis_music_run_search(fx->music, album, cause, NULL, NULL, &report, &error));
	g_assert_no_error(error);
	g_test_message("search (%s): %s", cause, report.outcome != NULL ? report.outcome : report.skipped);
	return report;
}

/* The releases of the album's last search, automatic or (@list) by hand. */
static GPtrArray *
releases(
	Fixture  *fx,
	gint64    album,
	gboolean  list
){
	AxisAcquireSearchInfo *info = NULL;
	g_autoptr(GError) error = NULL;
	GPtrArray *candidates = NULL;

	g_assert_true(axis_music_get_search(fx->music, album, list, &info, &candidates, NULL, &error));
	g_assert_no_error(error);
	g_assert_nonnull(info);
	axis_acquire_search_info_free(info);
	return candidates;
}

static const AxisAcquireCandidate *
release_named(
	GPtrArray   *candidates,
	const gchar *name
){
	guint i;

	for (i = 0; i < candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(candidates, i);

		if (strcmp(c->name, name) == 0)
			return c;
	}
	g_error("no release %s", name);
	return NULL;
}

/* Whether @c has a reason of @code whose text holds @words. */
static gboolean
has_reason(
	const AxisAcquireCandidate *c,
	const gchar                *code,
	const gchar                *words
){
	guint i;

	for (i = 0; c->reasons != NULL && i < c->reasons->len; i++) {
		const AxisAcquireReason *r = g_ptr_array_index(c->reasons, i);

		if (g_strcmp0(r->code, code) == 0 && (words == NULL || (r->text != NULL && strstr(r->text, words) != NULL)))
			return TRUE;
	}
	for (i = 0; c->reasons != NULL && i < c->reasons->len; i++) {
		const AxisAcquireReason *r = g_ptr_array_index(c->reasons, i);

		g_test_message("%s: %s: %s", c->name, r->code, r->text);
	}
	return FALSE;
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

static gchar *
grabbed(
	Fixture *fx,
	gint64   album
){
	return q(fx, "SELECT release_name || '|' || quality || '|' || protocol FROM music_grab WHERE album_id = %"
		G_GINT64_FORMAT " AND closed_at IS NULL", album);
}

#define FLAC "Bo Sample - Copperfen Nights (2019) [FLAC]"
#define MP3_320 "Bo Sample - Copperfen Nights (2019) [MP3 320]"
#define MP3_V0 "Bo Sample - Copperfen Nights (2019) [MP3 V0]"

/* The album's open grab, a Usenet one of @release, finishes at its client:
 * its files are put where the client says, and the downloads are polled
 * and followed.  The client's reference of the download. */
static gchar *
finish_grab(
	Fixture     *fx,
	gint64       album,
	const gchar *release,
	gint64       bytes
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *place = g_build_filename(fx->disk, "downloads", "complete", release, NULL);
	g_autofree gchar *file = g_build_filename(place, "01 - Example Song.flac", NULL);
	g_autofree gchar *path = g_strdup_printf("/data/downloads/complete/%s", release);
	AxisAcquireFollowReport follow;
	AxisDownloadPollReport poll;
	gchar *ref = q(fx, "SELECT d.client_ref FROM music_grab g JOIN download d ON d.id = g.download_id"
		" WHERE g.album_id = %" G_GINT64_FORMAT " AND g.closed_at IS NULL", album);

	g_assert_nonnull(ref);
	g_assert_cmpint(g_mkdir_with_parents(place, 0755), ==, 0);
	g_assert_true(g_file_set_contents(file, "not really audio", -1, &error));
	g_assert_true(axis_downloads_add_path_map(fx->downloads, fx->nzb_client, "/data/downloads", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);
	axis_test_download_fake_set(fx->fake, ref, "completed", bytes, path, NULL);
	g_assert_true(axis_downloads_poll_client(fx->downloads, fx->nzb_client, NULL, &poll, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_run_follow(fx->music, &follow, &error));
	g_assert_no_error(error);
	return ref;
}

/* ── The format profile (2.10, 2.11) ────────────────────────────── */

/*
 * Spec (music): FLAC before MP3.  Under "Lossless" the FLAC release is
 * grabbed; the MP3 320 one waits for the profile's wait.  The album is
 * asked for by artist and album, with t=music; the download is followed,
 * and once it has finished the album is To import, the download left where
 * the client put it, and nothing more is searched.
 */
static void
test_flac_before_mp3(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *mp3 = nzb_item(MP3_320, "m1", 1, 3010, MP3_BYTES);
	g_autofree gchar *flac = nzb_item(FLAC, "f1", 2, 3040, FLAC_BYTES);
	g_autofree gchar *items = g_strconcat(mp3, flac, NULL);
	g_autoptr(GPtrArray) found = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *query = NULL;
	g_autofree gchar *grab = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *reason = NULL;
	g_autofree gchar *kinds = NULL;
	AxisAcquireSearchReport report;
	AxisAcquireFollowReport follow;
	const AxisAcquireCandidate *c;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	usenet(fx, items);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_WANTED);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	query = axis_test_newznab_last_search(fx->nzb);
	g_test_message("asked: %s", query);
	g_assert_nonnull(strstr(query, "t=music"));
	g_assert_nonnull(strstr(query, "artist=Bo%20Sample"));
	g_assert_nonnull(strstr(query, "album=Copperfen%20Nights"));
	found = releases(fx, album, FALSE);
	g_assert_cmpuint(found->len, ==, 2);
	c = release_named(found, FLAC);
	g_assert_true(c->accepted);
	g_assert_cmpuint(c->rank, ==, 1);
	g_assert_cmpstr(c->quality, ==, "FLAC");
	g_assert_cmpint(c->match, ==, AXIS_RELEASE_MATCH_YES);
	c = release_named(found, MP3_320);
	g_assert_false(c->accepted);
	g_assert_false(c->safety);
	g_assert_cmpstr(c->quality, ==, "MP3 320");
	g_assert_true(has_reason(c, "wait", NULL));
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, FLAC "|FLAC|usenet");
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_DOWNLOADING);
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM music_album"), ==, 0);
	/* While it is in flight a search is skipped. */
	{
		AxisAcquireSearchReport again = search(fx, album, "scheduled");

		g_assert_nonnull(again.skipped);
	}

	/* It finishes: To import, the grab open and marked completed, the
	 * download at its client. */
	ref = finish_grab(fx, album, FLAC, FLAC_BYTES);
	g_assert_cmpint(state_of(fx, album, &reason), ==, AXIS_ALBUM_TO_IMPORT);
	g_assert_nonnull(strstr(reason, "finished downloading. Axis checks its files"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL AND completed_at IS NOT"
		" NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM download WHERE module = 'music' AND state = 'completed'"), ==,
		1);
	/* Nothing is imported, removed or searched by itself. */
	g_assert_true(axis_music_run_follow(fx->music, &follow, &error));
	g_assert_true(axis_test_download_fake_has(fx->fake, ref));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM import"), ==, 0);
	{
		AxisMusicScheduleReport schedule;

		axis_test_db_exec(fx->t->db, "UPDATE music_album SET next_search_at = NULL");
		g_assert_true(axis_music_run_schedule(fx->music, &schedule, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(schedule.queued, ==, 0);
	}
	kinds = q(fx, "SELECT string_agg(kind, ',' ORDER BY id) FROM music_event WHERE album_id = %" G_GINT64_FORMAT,
		album);
	g_test_message("events: %s", kinds);
	g_assert_nonnull(strstr(kinds, "grabbed"));
	g_assert_nonnull(strstr(kinds, "completed"));
	/* MusicBrainz was asked nothing by the searches: only the search and
	 * the releases of the add. */
	g_assert_cmpuint(axis_test_musicbrainz_requests(fx->mb), <=, 3);
}

/*
 * Spec (music): A lower format after the wait.  An album of "Lossless" with
 * only an MP3 V0 release waits for 7 days, listed as waiting for a
 * preferred format, and its next search comes no later than the wait's end;
 * once the wait is over the MP3 V0 release is grabbed.
 */
static void
test_lower_after_wait(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *items = nzb_item(MP3_V0, "v1", 3, 3010, V0_BYTES);
	g_autoptr(GPtrArray) found = NULL;
	g_autofree gchar *grab = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *c;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	usenet(fx, items);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "waiting");
	found = releases(fx, album, FALSE);
	c = release_named(found, MP3_V0);
	g_assert_false(c->accepted);
	g_assert_cmpstr(c->quality, ==, "MP3 V0");
	g_assert_true(has_reason(c, "wait", NULL));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE waiting_since IS NOT NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE next_search_at <= waiting_since"
		" + interval '7 days'"), ==, 1);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_WANTED);
	/* Seven days on. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET waiting_since = now() - interval '7 days 1 hour',"
		" next_search_at = NULL");
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, MP3_V0 "|MP3 V0|usenet");
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_DOWNLOADING);
}

/*
 * The owner's decision of 2026-12-25: new albums take "MP3 first".  An
 * album added with no profile named takes it.  Of an MP3 V0, an MP3 320 and
 * a FLAC release, the MP3 V0 one is grabbed at once, the MP3 320 one is
 * accepted after it, and the FLAC one waits for the profile's wait.
 */
static void
test_mp3_first(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *v0 = nzb_item(MP3_V0, "v1", 1, 3010, V0_BYTES);
	g_autofree gchar *mp3 = nzb_item(MP3_320, "m1", 2, 3010, MP3_BYTES);
	g_autofree gchar *flac = nzb_item(FLAC, "f1", 3, 3040, FLAC_BYTES);
	g_autofree gchar *items = g_strconcat(flac, mp3, v0, NULL);
	g_autofree gchar *profile = NULL;
	g_autofree gchar *grab = NULL;
	g_autoptr(GPtrArray) found = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *c;
	gint64 album;

	(void)data;
	album = copperfen_as(fx, 0);
	profile = q(fx, "SELECT p.name FROM music_album a JOIN music_profile p ON p.id = a.profile_id WHERE a.id = %"
		G_GINT64_FORMAT, album);
	g_assert_cmpstr(profile, ==, "MP3 first");
	usenet(fx, items);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	found = releases(fx, album, FALSE);
	g_assert_cmpuint(found->len, ==, 3);
	c = release_named(found, MP3_V0);
	g_assert_true(c->accepted);
	g_assert_cmpuint(c->rank, ==, 1);
	c = release_named(found, MP3_320);
	g_assert_true(c->accepted);
	g_assert_cmpuint(c->rank, ==, 2);
	c = release_named(found, FLAC);
	g_assert_false(c->accepted);
	g_assert_false(c->safety);
	g_assert_true(has_reason(c, "wait", "waits 1 day for MP3 V0, MP3 320"));
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, MP3_V0 "|MP3 V0|usenet");
}

/*
 * "MP3 first" with a FLAC release alone: it waits for the profile's wait of
 * 1 day, and then the FLAC release is grabbed.  Once it has finished, an MP3 V0
 * release found later is not taken, by the scheduler or by Search now:
 * nothing Axis has is replaced.
 */
static void
test_mp3_first_flac_after_wait(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *flac = nzb_item(FLAC, "f1", 3, 3040, FLAC_BYTES);
	g_autofree gchar *v0 = nzb_item(MP3_V0, "v1", 1, 3010, V0_BYTES);
	g_autofree gchar *both = g_strconcat(flac, v0, NULL);
	g_autofree gchar *grab = NULL;
	g_autofree gchar *ref = NULL;
	g_autoptr(GError) error = NULL;
	AxisAcquireSearchReport report;
	AxisMusicScheduleReport schedule;
	gint64 album;

	(void)data;
	album = copperfen_as(fx, 0);
	usenet(fx, flac);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "waiting");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_WANTED);
	/* Its wait of 1 day (the owner, 2026-12-25: "wait 1 day for flac"), and
	 * its next search no later than the wait's end. */
	g_assert_cmpint(query_int(fx, "SELECT wait_days FROM music_profile WHERE name = 'MP3 first'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE next_search_at <= waiting_since"
		" + interval '1 day'"), ==, 1);
	/* Twenty-three hours on: it still waits. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET waiting_since = now() - interval '23 hours',"
		" next_search_at = NULL");
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "waiting");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	/* A day on, still no MP3: the FLAC one. */
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET waiting_since = now() - interval '1 day 1 hour',"
		" next_search_at = NULL");
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, FLAC "|FLAC|usenet");
	ref = finish_grab(fx, album, FLAC, FLAC_BYTES);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_TO_IMPORT);

	/* An MP3 V0 release comes later: nothing takes it. */
	{
		g_autofree gchar *feed = axis_test_newznab_feed(both, 0, 0, 0, 0);

		axis_test_newznab_set_search(fx->nzb, NULL, feed);
	}
	report = search(fx, album, "scheduled");
	g_assert_nonnull(report.skipped);
	report = search(fx, album, "manual");
	g_assert_nonnull(report.skipped);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET next_search_at = NULL");
	g_assert_true(axis_music_run_schedule(fx->music, &schedule, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(schedule.queued, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 1);
	g_assert_true(axis_test_download_fake_has(fx->fake, ref));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
}

/* ── The matching rules (2.14 to 2.16) ──────────────────────────── */

/* Bo Sample's (the folk singer's) other album @title of @year, as an
 * artist's list stores it. */
static void
store_other_album(
	Fixture     *fx,
	const gchar *title,
	const gchar *mbid,
	gint         year
){
	g_autofree gchar *sql = g_strdup_printf("WITH t AS (INSERT INTO meta_title (kind, title, provider, provider_id,"
		" year, fetched_at) VALUES ('album', '%s', 'musicbrainz', '%s', %d, now()) RETURNING id)"
		" INSERT INTO meta_music_credit (title_id, position, artist_id) SELECT t.id, 0, a.id FROM t,"
		" meta_music_artist a WHERE a.mbid = '" AXIS_TEST_MB_A1 "'", title, mbid, year);

	axis_test_db_exec(fx->t->db, sql);
}

/*
 * Spec (music): Another album of the same artist.  "Copperfen Nights Live"
 * is not "Copperfen Nights": the whole title tells them apart, and the
 * verdict names the rule.  And by rule 4, a release of another album of the
 * artist that the store holds is refused as that album, and with a second
 * album of the same title by the artist a release of that title is
 * ambiguous, never taken by itself.
 */
static void
test_other_album_same_artist(Fixture *fx, gconstpointer data)
{
	static const gchar live[] = "Bo Sample - Copperfen Nights Live (2021) [FLAC]";
	static const gchar tidewater[] = "Bo Sample - Tidewater Almanac (2021) [FLAC]";
	g_autofree gchar *one = nzb_item(live, "l1", 1, 3040, FLAC_BYTES);
	g_autofree gchar *two = nzb_item(tidewater, "t1", 2, 3040, FLAC_BYTES);
	g_autofree gchar *three = nzb_item(FLAC, "f1", 3, 3040, FLAC_BYTES);
	g_autofree gchar *items = g_strconcat(one, two, three, NULL);
	g_autoptr(GPtrArray) found = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *c;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	store_other_album(fx, "Tidewater Almanac", "b1000000-0000-4000-8000-000000000002", 2021);
	/* And a second album of the same title by the artist: every release of
	 * that title could be either. */
	store_other_album(fx, "Copperfen Nights", "b1000000-0000-4000-8000-000000000077", 2023);
	usenet(fx, items);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	found = releases(fx, album, FALSE);
	c = release_named(found, live);
	g_test_message("%s: %s", live, c->match_text);
	g_assert_false(c->accepted);
	g_assert_true(c->safety);
	g_assert_cmpint(c->match, ==, AXIS_RELEASE_MATCH_NONE);
	g_assert_true(has_reason(c, "no_match", "it is another album: Copperfen Nights Live, not Copperfen Nights"));
	c = release_named(found, tidewater);
	g_assert_true(c->safety);
	g_assert_true(has_reason(c, "no_match", "it is another album of Bo Sample: Tidewater Almanac"));
	c = release_named(found, FLAC);
	g_assert_cmpint(c->match, ==, AXIS_RELEASE_MATCH_AMBIGUOUS);
	g_assert_false(c->accepted);
	g_assert_true(has_reason(c, "ambiguous", "it fits Copperfen Nights (2023) as well, another album of that title by "
		"Bo Sample"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
}

/*
 * Spec (music): A single in an album's search.  A release of the artist and
 * the title that carries the mark SINGLE is refused as another kind of
 * release; it may be grabbed by force (a fixed rule a person can set
 * aside), from Search by hand.
 */
static void
test_single(Fixture *fx, gconstpointer data)
{
	static const gchar single[] = "Bo_Sample-Copperfen_Nights-SINGLE-WEB-2019-GRP";
	g_autofree gchar *items = nzb_item(single, "s1", 1, 3010, MP3_BYTES);
	g_autoptr(GPtrArray) found = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *c;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	usenet(fx, items);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	found = releases(fx, album, FALSE);
	c = release_named(found, single);
	g_assert_false(c->accepted);
	g_assert_true(c->safety);
	g_assert_cmpint(c->match, ==, AXIS_RELEASE_MATCH_YES);
	g_assert_true(has_reason(c, "music_kind", "it is another kind of release: its name marks a single, and Copperfen "
		"Nights is an album"));
	g_assert_true(axis_acquire_force_allowed(c, NULL));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);

	/* Search by hand lists it with its verdict; its grab by force says what
	 * becomes of the download, and is made. */
	report = search(fx, album, "list");
	g_assert_cmpstr(report.outcome, ==, "listed");
	{
		g_autoptr(GPtrArray) listed = releases(fx, album, TRUE);
		g_autoptr(AxisAcquireHandPreview) preview = NULL;
		g_autoptr(GError) error = NULL;
		g_autofree gchar *grab = NULL;
		AxisAcquireForceTicks ticks;
		AxisAcquireHandGrabbed done;
		const AxisAcquireCandidate *one = release_named(listed, single);

		g_assert_true(axis_music_force_preview(fx->music, album, one->id, &preview, &error));
		g_assert_no_error(error);
		g_assert_null(preview->refused);
		g_assert_nonnull(preview->import_text);
		g_test_message("import: %s", preview->import_text);
		g_assert_nonnull(strstr(preview->import_text, "files the songs the album lacks"));
		memset(&ticks, 0, sizeof(ticks));
		ticks.checked = TRUE;
		ticks.digest = preview->digest;
		memset(&done, 0, sizeof(done));
		g_assert_true(axis_music_grab_by_force(fx->music, album, one->id, &ticks, "root", &done, NULL, &error));
		g_assert_no_error(error);
		grab = q(fx, "SELECT release_name || '|' || manual || '|' || coalesce(set_aside, '') FROM music_grab"
			" WHERE album_id = %" G_GINT64_FORMAT, album);
		g_assert_cmpstr(grab, ==, "Bo_Sample-Copperfen_Nights-SINGLE-WEB-2019-GRP|true|hand");
		g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_DOWNLOADING);
	}
}

/*
 * Spec (music): A remaster.  A release of 2024 marked Remastered of an album
 * first out in 2019 is a match, and taken; one whose name gives a year
 * before the album came out is refused, with the rule.
 */
static void
test_remaster(Fixture *fx, gconstpointer data)
{
	static const gchar remaster[] = "Bo_Sample-Copperfen_Nights-REMASTERED-24BIT-96KHZ-WEB-FLAC-2024-GRP";
	static const gchar early[] = "Bo Sample - Copperfen Nights (2015) [FLAC]";
	g_autofree gchar *one = nzb_item(remaster, "r1", 1, 3040, FLAC24_BYTES);
	g_autofree gchar *two = nzb_item(early, "e1", 2, 3040, FLAC_BYTES);
	g_autofree gchar *items = g_strconcat(one, two, NULL);
	g_autoptr(GPtrArray) found = NULL;
	g_autofree gchar *grab = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *c;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	usenet(fx, items);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	found = releases(fx, album, FALSE);
	c = release_named(found, remaster);
	g_assert_cmpint(c->match, ==, AXIS_RELEASE_MATCH_YES);
	g_assert_true(c->accepted);
	g_assert_cmpstr(c->quality, ==, "FLAC 24-bit");
	c = release_named(found, early);
	g_assert_false(c->accepted);
	g_assert_true(has_reason(c, "music_year", "its name gives the year 2015, before the album first came out, in "
		"2019"));
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, "Bo_Sample-Copperfen_Nights-REMASTERED-24BIT-96KHZ-WEB-FLAC-2024-GRP|FLAC 24-bit|usenet");
}

/* ── The schedule (2.17, 2.18) ──────────────────────────────────── */

/*
 * Spec (music): Pacing.  Thirty albums added at once: none is searched at
 * the add, and each run of the schedule queues at most 5, those searched
 * least recently (never searched first), at the scheduler's priority; the
 * next run the next 5.  An album that is not out yet, switched off or with
 * a grab in flight is not due.
 */
static void
test_pacing(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *queued = NULL;
	g_autofree gchar *sql = NULL;
	AxisMusicScheduleReport report;

	(void)data;
	(void)copperfen(fx);
	usenet(fx, "");
	axis_test_db_exec(fx->t->db, "INSERT INTO meta_title (kind, title, provider, provider_id, year, fetched_at)"
		" SELECT 'album', 'A Made-up Album ' || n, 'musicbrainz', 'b2000000-0000-4000-8000-' || lpad(n::text, 12, '0'),"
		" 2020, now() FROM generate_series(1, 30) n");
	/* Album n was searched n hours ago, and is due; Copperfen Nights was never
	 * searched. */
	sql = g_strdup_printf("INSERT INTO music_album (title_id, profile_id, root_id, last_search_at)"
		" SELECT t.id, (SELECT id FROM music_profile WHERE name = 'Lossless'), %" G_GINT64_FORMAT ","
		" now() - substr(t.title, 17)::integer * interval '1 hour' FROM meta_title t"
		" WHERE t.title LIKE 'A Made-up Album %%'", fx->root_id);
	axis_test_db_exec(fx->t->db, sql);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album"), ==, 31);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 0);
	/* Not due: one not out yet, one switched off, one in flight. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET release_date = current_date + 30 WHERE title = 'A Made-up"
		" Album 30'");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = false WHERE title_id = (SELECT id FROM"
		" meta_title WHERE title = 'A Made-up Album 29')");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_grab (album_id, release_name, protocol, name_key)"
		" SELECT a.id, 'A.Made-up.Album.28.FLAC-GRP', 'usenet', 'a made up album 28' FROM music_album a"
		" JOIN meta_title t ON t.id = a.title_id WHERE t.title = 'A Made-up Album 28'");
	g_assert_true(axis_music_run_schedule(fx->music, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.due, ==, 28);
	g_assert_cmpuint(report.queued, ==, 5);
	queued = q(fx, "SELECT string_agg(CASE WHEN t.title LIKE 'A Made-up Album %%' THEN substr(t.title, 17)"
		" ELSE t.title END, ',' ORDER BY j.id) FROM job j"
		" JOIN music_album a ON j.dedupe_key = '" AXIS_MUSIC_SEARCH_KEY_PREFIX "' || a.id::text"
		" JOIN meta_title t ON t.id = a.title_id WHERE j.kind = '" AXIS_MUSIC_SEARCH_KIND "' AND j.state = 'queued'");
	g_assert_cmpstr(queued, ==, "Copperfen Nights,27,26,25,24");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"
		" AND priority = 0"), ==, 5);
	/* Searching: its state says so. */
	{
		gint64 first = query_int(fx, "SELECT a.id FROM music_album a JOIN meta_title t ON t.id = a.title_id"
			" WHERE t.title = 'Copperfen Nights'");

		g_assert_cmpint(state_of(fx, first, NULL), ==, AXIS_ALBUM_SEARCHING);
	}
	/* Those in hand are not queued twice: the next run takes the next five. */
	g_assert_true(axis_music_run_schedule(fx->music, &report, &error));
	g_assert_cmpuint(report.due, ==, 23);
	g_assert_cmpuint(report.queued, ==, 5);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"), ==, 10);
	/* With music.searches_per_run at 2, two. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_PER_RUN, "2", &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_run_schedule(fx->music, &report, &error));
	g_assert_cmpuint(report.queued, ==, 2);
}

/*
 * Spec (music): Twenty searches.  The twentieth automatic search with
 * nothing acceptable makes the album need attention, with the reason, said
 * once in its history, and its next search a week later; a search by hand
 * counts for nothing; another format profile starts over.
 */
static void
test_twenty_searches(Fixture *fx, gconstpointer data)
{
	static const gchar aac[] = "Bo Sample - Copperfen Nights (2019) [AAC 256]";
	g_autofree gchar *items = nzb_item(aac, "a1", 1, 3010, MP3_BYTES);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *reason = NULL;
	AxisAcquireSearchReport report;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	usenet(fx, items);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM music_album"), ==, 1);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_WANTED);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET searches_unfound = 19");
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM music_album"), ==, 20);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE next_search_at > now()"
		" + interval '6 days 23 hours'"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'attention'"), ==, 1);
	g_assert_cmpint(state_of(fx, album, &reason), ==, AXIS_ALBUM_ATTENTION);
	g_assert_nonnull(strstr(reason, "Searched 20 times without an acceptable release"));
	g_assert_nonnull(strstr(reason, "once a week"));
	{
		AxisMusicScheduleReport schedule;

		g_assert_true(axis_music_run_schedule(fx->music, &schedule, &error));
		g_assert_cmpuint(schedule.due, ==, 0);
	}
	/* A search by hand is a person's look. */
	report = search(fx, album, "list");
	g_assert_cmpstr(report.outcome, ==, "listed");
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM music_album"), ==, 20);
	/* The twenty-first: the attention said once. */
	report = search(fx, album, "scheduled");
	g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM music_album"), ==, 21);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'attention'"), ==, 1);
	/* Another format profile: counted again from nothing, due at once. */
	{
		gint64 other = query_int(fx, "SELECT id FROM music_profile WHERE name = 'MP3 for players'");

		g_assert_true(axis_music_edit(fx->music, album, other, fx->root_id, "root", &error));
		g_assert_no_error(error);
		g_assert_cmpint(query_int(fx, "SELECT searches_unfound FROM music_album"), ==, 0);
		g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE next_search_at IS NULL"), ==, 1);
		g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_WANTED);
	}
}

/* ── The order of sources (2.19, 2.20) ──────────────────────────── */

#define HASH_A "a1a2a3a4a1a2a3a4a1a2a3a4a1a2a3a4a1a2a3a4"
#define HASH_B "b1b2b3b4b1b2b3b4b1b2b3b4b1b2b3b4b1b2b3b4"
#define TORRENT_FLAC "Bo.Sample.Copperfen.Nights.2019.FLAC-GRP"

/*
 * Spec (music): Usenet before torrents.  A FLAC release on Usenet and one on
 * a torrent indexer: the Usenet one is grabbed (Usenet, then torrent, by
 * default).  With music.protocol the other way, the torrent one is ranked
 * first.
 */
static void
test_usenet_first(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *nzb = nzb_item(FLAC, "f1", 5, 3040, FLAC_BYTES);
	g_autofree gchar *torrent = torrent_item(TORRENT_FLAC, HASH_A, 1, 3040, FLAC_BYTES, 40);
	g_autoptr(GPtrArray) listed = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *grab = NULL;
	AxisAcquireSearchReport report;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	usenet(fx, nzb);
	torrents(fx, torrent);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, FLAC "|FLAC|usenet");
	/* The other way: a search by hand ranks the torrent first. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_PROTOCOL, "torrent-usenet", &error));
	g_assert_no_error(error);
	report = search(fx, album, "list");
	g_assert_cmpstr(report.outcome, ==, "listed");
	listed = releases(fx, album, TRUE);
	g_assert_cmpuint(release_named(listed, TORRENT_FLAC)->rank, <, release_named(listed, FLAC)->rank);
}

/*
 * Spec (music): A better format from a later source.  An MP3 320 release on
 * Usenet and a FLAC one on a torrent indexer, for an album of "Lossless":
 * the FLAC one is grabbed; the order of sources never takes a lower format.
 */
static void
test_format_before_source(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *nzb = nzb_item(MP3_320, "m1", 1, 3010, MP3_BYTES);
	g_autofree gchar *torrent = torrent_item(TORRENT_FLAC, HASH_B, 5, 3040, FLAC_BYTES, 3);
	g_autofree gchar *grab = NULL;
	AxisAcquireSearchReport report;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	usenet(fx, nzb);
	torrents(fx, torrent);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, TORRENT_FLAC "|FLAC|torrent");
}

/* -- The profile's wait starts with a search that asked (review of pull
 * request 195, M2) -- */

/* Whether the album's wait for a preferred format has started. */
static gboolean
wait_started(Fixture *fx)
{
	return query_int(fx, "SELECT count(*) FROM music_album WHERE waiting_since IS NOT NULL") == 1;
}

#define COPPERFEN_WHERE "kind = 'album' AND provider_id = '" AXIS_TEST_MB_B1 "'"

/*
 * A Search now that is skipped starts no wait.  An album of "MP3 first" that
 * is not out yet, then one with no Music folder, is skipped without asking
 * an indexer, and its wait is not started; once it is out and has its
 * folder, a month later, its first search that asks waits for its 1 day
 * before it takes the FLAC release, as any first search does.
 */
static void
test_wait_not_started_by_skip(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *flac = nzb_item(FLAC, "f1", 3, 3040, FLAC_BYTES);
	g_autofree gchar *sql = NULL;
	AxisAcquireSearchReport report;
	guint asked;
	gint64 album;

	(void)data;
	album = copperfen_as(fx, 0);
	usenet(fx, flac);
	/* (The indexer's test at its setup counts as one.) */
	asked = axis_test_newznab_n_searches(fx->nzb);
	/* Not out yet. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET release_date = current_date + 30 WHERE " COPPERFEN_WHERE);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_NOT_OUT_YET);
	report = search(fx, album, "manual");
	g_assert_cmpstr(report.skipped, ==, "it is not out yet");
	g_assert_false(report.answered);
	g_assert_false(wait_started(fx));
	/* Out, and no Music folder. */
	axis_test_db_exec(fx->t->db, "UPDATE meta_title SET release_date = current_date - 1 WHERE " COPPERFEN_WHERE);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET root_id = NULL");
	report = search(fx, album, "manual");
	g_assert_nonnull(report.skipped);
	g_assert_nonnull(strstr(report.skipped, "it has no Music folder"));
	g_assert_false(report.answered);
	g_assert_false(wait_started(fx));
	g_assert_cmpuint(axis_test_newznab_n_searches(fx->nzb), ==, asked);
	/* With its folder: the first search that asks starts the wait, and the
	 * FLAC release waits for it. */
	sql = g_strdup_printf("UPDATE music_album SET root_id = %" G_GINT64_FORMAT ", next_search_at = NULL",
		fx->root_id);
	axis_test_db_exec(fx->t->db, sql);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "waiting");
	g_assert_true(report.answered);
	g_assert_true(wait_started(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE waiting_since > now() - interval '1 hour'"),
		==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
}

/*
 * A search that ended only in the indexers' errors starts no wait: what it
 * would have found was not judged.
 */
static void
test_wait_not_started_by_errors(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *flac = nzb_item(FLAC, "f1", 3, 3040, FLAC_BYTES);
	AxisAcquireSearchReport report;
	gint64 album;

	(void)data;
	album = copperfen_as(fx, 0);
	usenet(fx, flac);
	axis_test_newznab_set_mode(fx->nzb, AXIS_TEST_NEWZNAB_BROKEN);
	report = search(fx, album, "manual");
	g_assert_cmpstr(report.outcome, ==, "indexer_error");
	g_assert_false(report.answered);
	g_assert_false(wait_started(fx));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
}

/*
 * Another format profile waits from its own first search.  An album of
 * "MP3 first" whose wait began a month ago (as a search of it would have
 * begun it) is given "Lossless" in Album settings: the wait is cleared, and
 * its MP3 V0 release, which Lossless takes only after 7 days, waits from
 * the next search instead of being taken at once on the old date.
 */
static void
test_wait_new_profile(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *v0 = nzb_item(MP3_V0, "v1", 3, 3010, V0_BYTES);
	g_autoptr(GError) error = NULL;
	AxisAcquireSearchReport report;
	gint64 album;

	(void)data;
	album = copperfen_as(fx, 0);
	usenet(fx, v0);
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET waiting_since = now() - interval '30 days'");
	g_assert_true(axis_music_edit(fx->music, album, query_int(fx, "SELECT id FROM music_profile WHERE name ="
		" 'Lossless'"), fx->root_id, "root", &error));
	g_assert_no_error(error);
	g_assert_false(wait_started(fx));
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "waiting");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE waiting_since > now() - interval '1 hour'"),
		==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	/* (Its own profile again changes nothing.) */
	g_assert_true(axis_music_edit(fx->music, album, query_int(fx, "SELECT id FROM music_profile WHERE name ="
		" 'Lossless'"), fx->root_id, "root", &error));
	g_assert_true(wait_started(fx));
}

/* -- Categories, refusals by force, failures (review of pull request 195)
 * -- */

/* One release's <item> for Usenet in two categories, as many indexers file
 * an item: the parent and a child. */
static gchar *
nzb_item_in_two(
	const gchar *title,
	const gchar *guid,
	gint         parent,
	gint         child,
	gint64       size
){
	g_autoptr(GDateTime) now = g_date_time_new_now_utc();
	g_autoptr(GDateTime) then = g_date_time_add_hours(now, -1);
	g_autofree gchar *date = g_date_time_format(then, "%a, %d %b %Y %H:%M:%S +0000");

	return g_strdup_printf("<item><title>%s</title><guid isPermaLink=\"true\">@ORIGIN@/details/%s</guid>"
		"<link>@FILES@@BASE@/api?t=get&amp;id=%s&amp;apikey=@KEY@</link><pubDate>%s</pubDate>"
		"<enclosure url=\"@FILES@@BASE@/api?t=get&amp;id=%s&amp;apikey=@KEY@\" length=\"%" G_GINT64_FORMAT "\""
		" type=\"application/x-nzb\"/><newznab:attr name=\"category\" value=\"%d\"/>"
		"<newznab:attr name=\"category\" value=\"%d\"/>"
		"<newznab:attr name=\"size\" value=\"%" G_GINT64_FORMAT "\"/></item>", title, guid, guid, date, guid, size,
		parent, child, size);
}

/*
 * F1: an item filed under Audio (3000) and Audiobook (3030) is an audiobook,
 * whatever the parent says: refused by its category, and not grabbed.
 */
static void
test_audiobook_under_parent(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *items = nzb_item_in_two(MP3_V0, "a1", 3000, 3030, V0_BYTES);
	g_autoptr(GPtrArray) found = NULL;
	AxisAcquireSearchReport report;
	const AxisAcquireCandidate *c;
	gint64 album;

	(void)data;
	album = copperfen_as(fx, 0);
	usenet(fx, items);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "none_acceptable");
	found = releases(fx, album, FALSE);
	c = release_named(found, MP3_V0);
	g_assert_false(c->accepted);
	g_assert_true(c->safety);
	g_assert_true(has_reason(c, "music_category", "its indexer files it as an audiobook"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
}

/*
 * Grab by force is refused for a discography, an image of each disc with a
 * cue sheet, a name that ends in a program's extension and (F5) a name the
 * music reader cannot read, here one longer than 512 bytes: each by a fixed
 * rule no one sets aside, which the confirmation says, and nothing is sent.
 */
static void
test_force_refused(Fixture *fx, gconstpointer data)
{
	static const gchar discography[] = "Bo Sample - Discography 2010-2020 [FLAC]";
	static const gchar image[] = "(Folk) [CD] Bo Sample - Copperfen Nights - 2019, FLAC (image+.cue), lossless";
	static const gchar program[] = "Bo Sample - Copperfen Nights (2019) [FLAC].exe";
	g_autoptr(GString) long_name = g_string_new("Bo Sample - Copperfen Nights (2019) [FLAC] ");
	g_autoptr(GString) items = g_string_new(NULL);
	g_autoptr(GPtrArray) listed = NULL;
	AxisAcquireSearchReport report;
	const gchar *names[4];
	const gchar *codes[] = { "music_discography", "music_image", "executable", "music_unreadable" };
	gint64 album;
	guint i;

	(void)data;
	/* Two hundred characters, over 512 bytes: a made-up three-byte letter
	 * repeated. */
	while (long_name->len <= 520)
		g_string_append(long_name, "\xe3\x83\x8e");
	g_assert_cmpuint(g_utf8_strlen(long_name->str, -1), <, 300);
	names[0] = discography;
	names[1] = image;
	names[2] = program;
	names[3] = long_name->str;
	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		g_autofree gchar *guid = g_strdup_printf("x%u", i);
		g_autofree gchar *item = nzb_item(names[i], guid, (gint)i + 1, 3040, FLAC_BYTES);

		g_string_append(items, item);
	}
	album = copperfen(fx);
	usenet(fx, items->str);
	report = search(fx, album, "list");
	g_assert_cmpstr(report.outcome, ==, "listed");
	listed = releases(fx, album, TRUE);
	g_assert_cmpuint(listed->len, ==, G_N_ELEMENTS(names));
	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		const AxisAcquireCandidate *c = release_named(listed, names[i]);
		g_autoptr(AxisAcquireHandPreview) preview = NULL;
		g_autoptr(GError) error = NULL;
		g_autofree gchar *kept = NULL;
		AxisAcquireForceTicks ticks;
		AxisAcquireHandGrabbed done;

		g_test_message("%s: %s", names[i], codes[i]);
		g_assert_false(c->accepted);
		g_assert_true(c->safety);
		g_assert_true(has_reason(c, codes[i], NULL));
		g_assert_false(axis_acquire_force_allowed(c, &kept));
		g_assert_nonnull(kept);
		g_assert_true(axis_music_force_preview(fx->music, album, c->id, &preview, &error));
		g_assert_no_error(error);
		g_assert_nonnull(preview->refused);
		g_assert_nonnull(strstr(preview->refused, "no one may grab it"));
		memset(&ticks, 0, sizeof(ticks));
		ticks.checked = TRUE;
		ticks.digest = preview->digest;
		memset(&done, 0, sizeof(done));
		g_assert_false(axis_music_grab_by_force(fx->music, album, c->id, &ticks, "root", &done, NULL, &error));
		g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_REFUSED);
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 0);
}

#define FLAC_OTHER "Bo.Sample.Copperfen.Nights.2019.FLAC-GRP"

/* Two FLAC releases on Usenet, FLAC the newer (ranked first). */
static void
two_flacs(Fixture *fx)
{
	g_autofree gchar *one = nzb_item(FLAC, "f1", 1, 3040, FLAC_BYTES);
	g_autofree gchar *two = nzb_item(FLAC_OTHER, "f2", 30, 3040, FLAC_BYTES);
	g_autofree gchar *items = g_strconcat(one, two, NULL);

	usenet(fx, items);
}

/*
 * A failed download: its grab is closed, its release blocklisted, and a
 * search queued for the next best, which takes the other release and passes
 * over the blocklisted one.
 */
static void
test_failed_next_best(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) found = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *grab = NULL;
	g_autofree gchar *ref = NULL;
	g_autofree gchar *blocked = NULL;
	AxisAcquireSearchReport report;
	AxisAcquireFollowReport follow;
	AxisDownloadPollReport poll;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	two_flacs(fx);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, FLAC "|FLAC|usenet");
	ref = q(fx, "SELECT d.client_ref FROM music_grab g JOIN download d ON d.id = g.download_id"
		" WHERE g.closed_at IS NULL");
	g_assert_nonnull(ref);
	axis_test_download_fake_set(fx->fake, ref, "failed", 100, NULL, "Out of disk space");
	g_assert_true(axis_downloads_poll_client(fx->downloads, fx->nzb_client, NULL, &poll, &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_run_follow(fx->music, &follow, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(follow.failed, ==, 1);
	g_assert_cmpuint(follow.retries, ==, 1);
	blocked = q(fx, "SELECT reason || '|' || release_name FROM music_blocklist");
	g_assert_cmpstr(blocked, ==, "failed|" FLAC);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'"
		" AND state = 'queued' AND payload->>'cause' = 'retry'"), ==, 1);
	g_assert_cmpint(state_of(fx, album, NULL), ==, AXIS_ALBUM_SEARCHING);
	/* The search queued for the next best. */
	report = search(fx, album, "retry");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_clear_pointer(&grab, g_free);
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, FLAC_OTHER "|FLAC|usenet");
	found = releases(fx, album, FALSE);
	g_assert_true(release_named(found, FLAC)->blocklisted);
	g_assert_false(release_named(found, FLAC_OTHER)->blocklisted);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 2);
}

/*
 * A release a person put on the blocklist is not taken by the automatic
 * search: it takes the next best.
 */
static void
test_blocklisted_passed_over(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) listed = NULL;
	g_autoptr(GPtrArray) found = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *grab = NULL;
	AxisAcquireSearchReport report;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	two_flacs(fx);
	report = search(fx, album, "list");
	g_assert_cmpstr(report.outcome, ==, "listed");
	listed = releases(fx, album, TRUE);
	g_assert_true(axis_music_block_candidate(fx->music, album, release_named(listed, FLAC)->id, "root", &error));
	g_assert_no_error(error);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist"), ==, 1);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = grabbed(fx, album);
	g_assert_cmpstr(grab, ==, FLAC_OTHER "|FLAC|usenet");
	found = releases(fx, album, FALSE);
	g_assert_true(release_named(found, FLAC)->blocklisted);
}

/*
 * A grab by hand is refused while a grab of the album is in flight: nothing
 * Axis has is replaced, and only one download of an album is sent.
 */
static void
test_hand_grab_in_flight(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) listed = NULL;
	g_autoptr(GError) error = NULL;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SENT;
	AxisAcquireSearchReport report;
	AxisAcquireHandTicks ticks;
	AxisAcquireHandGrabbed done;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	two_flacs(fx);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	report = search(fx, album, "list");
	g_assert_cmpstr(report.outcome, ==, "listed");
	listed = releases(fx, album, TRUE);
	memset(&ticks, 0, sizeof(ticks));
	memset(&done, 0, sizeof(done));
	g_assert_false(axis_music_grab_by_hand(fx->music, album, release_named(listed, FLAC_OTHER)->id, &ticks, "root",
		&done, &result, &error));
	g_assert_error(error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_IN_FLIGHT);
	g_assert_cmpint(result, ==, AXIS_ACQUIRE_GRAB_IN_FLIGHT);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 1);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);
}

/* (The search's thread.)  Get this album switched off just before the
 * search claims the album for its grab, as Remove and recycle its files
 * switches it off before it moves the first song. */
static void
switch_off_now(gint64 owner_id, gpointer data)
{
	Fixture *fx = data;
	g_autofree gchar *sql = g_strdup_printf("UPDATE music_album SET get_missing = false WHERE id = %" G_GINT64_FORMAT,
		owner_id);
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_db_pool_exec(fx->t->pool, sql, 0, NULL, NULL, &error));
	g_assert_no_error(error);
}

/*
 * (Review of pull request 226, finding 1.)  A search of Axis's own that
 * began while "Get this album" was on and has found a release grabs nothing
 * once the switch is off, and says why; with the switch on, the same search
 * grabs it.
 */
static void
test_switched_off_meanwhile(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *items = nzb_item(FLAC, "f1", 2, 3040, FLAC_BYTES);
	g_autofree gchar *said = NULL;
	AxisAcquireSearchReport report;
	gint64 album;

	(void)data;
	album = copperfen(fx);
	usenet(fx, items);
	axis_acquire_set_claim_hook(axis_music_get_acquire(fx->music), switch_off_now, fx);
	report = search(fx, album, "scheduled");
	axis_acquire_set_claim_hook(axis_music_get_acquire(fx->music), NULL, NULL);
	g_assert_cmpstr(report.outcome, ==, "in_flight");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab"), ==, 0);
	said = q(fx, "SELECT outcome_text FROM music_search WHERE outcome = 'in_flight'");
	g_assert_cmpstr(said, ==, "Nothing was grabbed: Get this album was switched off meanwhile.");
	axis_test_db_exec(fx->t->db, "UPDATE music_album SET get_missing = true, next_search_at = NULL");
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "grabbed");
}

/* ── Fix tags (stage 6, task 8.3) ───────────────────────────────── */

/* Whether the database refuses @sql. */
static gboolean
refused(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gboolean
refused(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autoptr(GError) error = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	return !axis_db_pool_exec(fx->t->pool, sql, 0, NULL, NULL, &error);
}

/*
 * Spec (music): Off by default (task 8.3).  On a new installation Fix tags is
 * off, keeps no group, and may take half of a disk's free room; it is off,
 * too, when the module's settings cannot be read; the environment cannot
 * switch it on; and no album is kept or skipped, and no plan exists.  Each
 * setting refuses what it does not take.
 */
static void
test_fix_off_by_default(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad[][2] = {
		{ AXIS_MUSIC_SETTING_FIX_TAGS_ROOM_SHARE, "9" }, { AXIS_MUSIC_SETTING_FIX_TAGS_ROOM_SHARE, "91" },
		{ AXIS_MUSIC_SETTING_FIX_TAGS_KEEP, "title\ngenre" }, { AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "ann" }
	};
	g_autoptr(AxisSettings) empty = axis_settings_new();
	g_autoptr(GError) error = NULL;
	AxisMusic *without;
	guint i;

	(void)data;
	g_assert_false(axis_music_fix_tags(fx->music));
	g_assert_cmpuint(axis_music_fix_tags_keep(fx->music), ==, 0);
	g_assert_cmpuint(axis_music_fix_tags_room_share(fx->music), ==, 50);
	g_assert_false(axis_settings_is_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS));
	(void)copperfen(fx);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_album WHERE tags_keep = '{}' AND NOT tags_skipped"), ==,
		1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_plan"), ==, 0);

	g_assert_false(axis_settings_give(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS, "true", "AXIS_EXAMPLE", &error));
	g_assert_error(error, AXIS_ERROR, AXIS_ERROR_SETTING);
	g_clear_error(&error);
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_assert_false(axis_settings_set(fx->settings, bad[i][0], bad[i][1], &error));
		g_assert_error(error, AXIS_ERROR, AXIS_ERROR_SETTING);
		g_clear_error(&error);
	}

	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS, "true", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_KEEP, "title\nrelease", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_ROOM_SHARE, "90", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_MUSIC_SETTING_FIX_TAGS_TRIED, "12 1767225600 ann b", &error));
	g_assert_no_error(error);
	g_assert_true(axis_music_fix_tags(fx->music));
	g_assert_cmpuint(axis_music_fix_tags_keep(fx->music), ==, 1u << AXIS_MUSIC_FIX_GROUP_TITLE |
		1u << AXIS_MUSIC_FIX_GROUP_RELEASE);
	g_assert_cmpuint(axis_music_fix_tags_room_share(fx->music), ==, 90);

	/* The same database, and a store that does not know the setting. */
	without = axis_music_new(fx->t->pool, empty, fx->meta, NULL, NULL, fx->t->storage);
	g_assert_false(axis_music_fix_tags(without));
	axis_music_stop(without);
	axis_music_unref(without);
}

/*
 * (Task 8.3.)  Each field that Axis owns is in one group and one only, and
 * the migration's checks take the names of the groups that the code has,
 * wherever one is stored, and no other.
 */
static void
test_fix_groups(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *names = NULL;
	GString *list = g_string_new(NULL);
	guint32 all = 0;
	guint i;

	(void)data;
	(void)copperfen(fx);
	for (i = 0; i < AXIS_MUSIC_FIX_N_GROUPS; i++) {
		guint32 fields = axis_music_fix_group_fields(i);

		g_assert_cmpuint(fields, !=, 0);
		g_assert_cmpuint(all & fields, ==, 0);
		all |= fields;
		g_string_append_printf(list, "%s%s", i > 0 ? "," : "", axis_music_fix_group_name(i));
	}
	g_assert_cmpuint(all, ==, AXIS_MUSIC_TAG_BIT(AXIS_MUSIC_TAG_N_FIELDS) - 1);
	names = g_string_free(list, FALSE);

	g_free(q(fx, "UPDATE music_album SET tags_keep = '{%s}' RETURNING id", names));
	g_free(q(fx, "INSERT INTO music_tag_plan (scope, label, made_by, keep) VALUES ('all', 'Every album', 'ann', '{%s}')"
		" RETURNING id", names));
	g_free(q(fx, "INSERT INTO music_tag_album (plan_id, album_id, place, keep) SELECT p.id, a.id, 0, '{%s}'"
		" FROM music_tag_plan p, music_album a RETURNING id", names));
	g_free(q(fx, "INSERT INTO music_tag_file (tag_album_id, rel_path, verdict, reason) SELECT id, 'a.mp3', 'left',"
		" 'id3v22' FROM music_tag_album RETURNING id"));
	g_free(q(fx, "INSERT INTO music_tag_change (tag_file_id, field, field_group, key, action, after) SELECT f.id, 'x', g,"
		" 'key ' || g, 'added', 'x' FROM music_tag_file f, unnest('{%s}'::text[]) g RETURNING id", names));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_change"), ==, AXIS_MUSIC_FIX_N_GROUPS);
	g_assert_true(refused(fx, "UPDATE music_album SET tags_keep = '{genre}'"));
	g_assert_true(refused(fx, "UPDATE music_tag_plan SET keep = '{genre}'"));
	g_assert_true(refused(fx, "UPDATE music_tag_album SET keep = '{genre}'"));
	g_assert_true(refused(fx, "UPDATE music_tag_change SET field_group = 'genre'"));
}

/*
 * (Task 8.3.)  A plan's rows: a file to write needs all that a run checks it
 * by, and one left as it is needs its reason; what a write takes out needs
 * its bytes, at most 16 KiB of them; a song deleted leaves its row, without
 * its song; and an album that is removed takes its rows with it, the plan of
 * that album alone too, and leaves the plan of many.
 */
static void
test_fix_plan_rows(Fixture *fx, gconstpointer data)
{
	static const gchar change[] = "INSERT INTO music_tag_change (tag_file_id, field, field_group, key, place, action,"
		" before, before_bytes, after) SELECT id, 'title', 'title', 'TIT2', %s FROM music_tag_file";
	static const gchar *const wrong[] = {
		"1, 'added', 'a', '\\x01'::bytea, 'b'", "1, 'added', NULL, NULL, NULL", "1, 'removed', 'a', NULL, NULL",
		"1, 'removed', 'a', '\\x01'::bytea, 'b'", "1, 'changed', 'a', NULL, 'b'", "1, 'changed', NULL, NULL, NULL",
		"1, 'changed', NULL, NULL, 'b'", "1, 'changed', 'a', '\\x01'::bytea, NULL",
		"1, 'style', NULL, '\\x01'::bytea, 'b'", "1, 'made_up', 'a', '\\x01'::bytea, 'b'",
		"1, 'changed', 'a', convert_to(repeat('x', 16385), 'UTF8'), 'b'", "0, 'added', NULL, NULL, 'twice'"
	};
	gint64 album = copperfen(fx);
	guint i;

	(void)data;
	g_free(q(fx, "INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, state, first_seen_generation,"
		" last_seen_generation, changed_generation, changed) SELECT r.id, r.volume_id, 'Bo Sample/Example.mp3',"
		" 'audio', 1, 1, 0, 1, 0, 987661, 1, false, false, false, 'present', 1, 1, 1, false FROM library_root r"
		" WHERE r.id = %" G_GINT64_FORMAT " RETURNING id", fx->root_id));
	g_free(q(fx, "INSERT INTO music_file (album_id, file_id, format) SELECT %" G_GINT64_FORMAT ", id, 'MP3'"
		" FROM library_file RETURNING id", album));
	g_free(q(fx, "INSERT INTO music_tag_plan (scope, album_id, label, made_by) VALUES ('album', %" G_GINT64_FORMAT
		", 'Copperfen Nights', 'ann'), ('all', NULL, 'Every album', 'ann') RETURNING id", album));
	g_assert_true(refused(fx, "INSERT INTO music_tag_plan (scope, label, made_by) VALUES ('album', 'None', 'ann')"));
	g_assert_true(refused(fx, "UPDATE music_tag_plan SET state = 'ready'"));
	g_free(q(fx, "INSERT INTO music_tag_album (plan_id, album_id, place) SELECT id, %" G_GINT64_FORMAT ", 0"
		" FROM music_tag_plan RETURNING id", album));
	g_assert_true(refused(fx, "UPDATE music_tag_album SET state = 'planned'"));
	g_assert_true(refused(fx, "UPDATE music_tag_album SET state = 'left', compared_at = now()"));

	/* Written only with everything a run checks it by. */
	g_assert_true(refused(fx, "INSERT INTO music_tag_file (tag_album_id, rel_path, verdict) SELECT id, 'a.mp3',"
		" 'changes' FROM music_tag_album"));
	g_assert_true(refused(fx, "INSERT INTO music_tag_file (tag_album_id, rel_path, verdict) SELECT id, 'a.mp3',"
		" 'left' FROM music_tag_album"));
	g_free(q(fx, "INSERT INTO music_tag_file (tag_album_id, music_file_id, library_file_id, root_id, rel_path, verdict,"
		" inode, size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec, nlink, mode, uid, gid, region_sum, audio,"
		" id3_version, fields) SELECT a.id, m.id, m.file_id, %" G_GINT64_FORMAT ", 'Bo Sample/Example.mp3', 'changes',"
		" -1, 1, 1, 0, 1, 0, 1, 420, 1000, 4294967294, repeat('0', 64), 'mp3', '2.3', '{}' FROM music_tag_album a,"
		" music_file m RETURNING id", fx->root_id));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_file"), ==, 2);
	g_assert_true(refused(fx, "UPDATE music_tag_file SET region_sum = NULL"));
	g_assert_true(refused(fx, "UPDATE music_tag_file SET fields = NULL"));
	g_assert_true(refused(fx, "UPDATE music_tag_file SET audio = 'flac'"));

	g_assert_false(refused(fx, change, "0, 'changed', 'a', '\\x01'::bytea, 'b'"));
	for (i = 0; i < G_N_ELEMENTS(wrong); i++) {
		if (!refused(fx, change, wrong[i]))
			g_error("the row (%s) was taken", wrong[i]);
	}
	g_assert_false(refused(fx, change, "1, 'removed', NULL, '\\x01'::bytea, NULL"));
	/* One that cannot be decoded is replaced, with its bytes alone. */
	g_assert_false(refused(fx, change, "2, 'changed', NULL, '\\x01'::bytea, 'b'"));

	/* The song goes, its row stays. */
	g_assert_false(refused(fx, "DELETE FROM library_file"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_file WHERE music_file_id IS NULL"
		" AND library_file_id IS NULL"), ==, 2);
	g_assert_false(refused(fx, "DELETE FROM music_album"));
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_album"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_file"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_change"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_plan"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_tag_plan WHERE scope = 'all'"), ==, 1);
}

/* ── What the shared code asks of Music (stage 8, its first part) ── */

/*
 * A kind of download client for the protocol soulseek that asks the network
 * nothing, and an owner that is Music but for the answers below: what comes
 * with the table of Soulseek's fetches is played by these.
 */
static struct
{
	guint              n_added;
	void             (*during)(Fixture *fx);	/* run while a release is being sent */
	Fixture           *fx;
	gboolean           later;	/* sends_later()'s answer */
	gint64             not_waiting;	/* claim_waits(): every claim waits but this one */
	guint              n_waits;
	AxisAcquireOwnFailure answer;	/* own_failure()'s, but for its text */
	const gchar       *text;
	gint64             only;	/* own_failure(): "not yet" for every grab but this, 0 for none */
	guint              n_problems;
	AxisAcquireProblem problem;	/* the last one (its texts below) */
	gchar              state[32];
	gchar              message[64];
	AxisAcquire       *acquire;
	gint64             album;
} lane;

static gboolean
lane_test(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const gchar *category,
	AxisDownloadTestResult *result, GError **error)
{
	result->version = g_strdup("1");
	return TRUE;
}

static gchar *
lane_ref_of(const AxisDownloadKindInfo *self, const AxisDownloadRelease *release, GError **error)
{
	return g_strdup_printf("lane-%u", lane.n_added);
}

static gboolean
lane_add(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const AxisDownloadRelease *release,
	const gchar *category, AxisDownloadPriority priority, gchar **client_ref, GError **error)
{
	*client_ref = lane_ref_of(self, release, NULL);
	lane.n_added++;
	if (lane.during != NULL)
		lane.during(lane.fx);
	return TRUE;
}

static gboolean
lane_list(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const gchar *category, GPtrArray **items,
	GError **error)
{
	*items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_download_item_free);
	return TRUE;
}

static gboolean
lane_remove(const AxisDownloadKindInfo *self, AxisDownloadConn *conn, const gchar *client_ref, gboolean delete_data,
	GError **error)
{
	return TRUE;
}

static const AxisDownloadKindInfo lane_kind = {
	"testlane", "Test lane", AXIS_DOWNLOAD_SOULSEEK, "API key", "Folder", NULL,
	lane_test, lane_add, lane_list, lane_remove, NULL, NULL, NULL, NULL, FALSE, NULL, NULL, FALSE,
	TRUE, lane_ref_of, 600, TRUE, NULL
};

static gboolean
lane_sends_later(gpointer data, const AxisAcquireGrabSpec *grab)
{
	return lane.later;
}

static gboolean
lane_claim_waits(gpointer data, AxisDbConn *conn, gint64 grab_id, gboolean *waits, GError **error)
{
	lane.n_waits++;
	*waits = grab_id != lane.not_waiting;
	return TRUE;
}

static gboolean
lane_own_failure(gpointer data, const AxisAcquireProblem *problem, AxisAcquireOwnFailure *own, GError **error)
{
	lane.n_problems++;
	lane.problem = *problem;
	g_strlcpy(lane.state, problem->state, sizeof(lane.state));
	g_strlcpy(lane.message, problem->message != NULL ? problem->message : "", sizeof(lane.message));
	if (lane.only != 0 && problem->grab_id != lane.only) {
		own->answer = AXIS_ACQUIRE_ANSWER_NOT_YET;
		return TRUE;
	}
	*own = lane.answer;
	own->text = g_strdup(lane.text);
	return TRUE;
}

/* The album of the tests, and @info, Music's owner for each to change. */
static void
lane_begin(
	Fixture              *fx,
	AxisAcquireOwnerInfo *info
){
	AxisDownloadClientSpec spec;
	g_autoptr(GError) error = NULL;

	memset(&lane, 0, sizeof(lane));
	lane.fx = fx;
	*info = *axis_music_acquire_info();
	/* (Music's own answers are those of its fetches from Soulseek.) */
	g_assert_true(info->takes_soulseek && info->blocks_end);
	g_assert_true(info->sends_later != NULL && info->claim_waits != NULL && info->own_failure != NULL);
	info->claimed = NULL;
	info->sends_later = NULL;
	info->claim_waits = NULL;
	info->own_failure = NULL;
	g_assert_true(axis_downloads_add_kind(fx->downloads, &lane_kind, &error));
	memset(&spec, 0, sizeof(spec));
	spec.name = "Lane";
	spec.kind = "testlane";
	spec.address = "http://127.0.0.1:9";
	spec.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	spec.enabled = TRUE;
	spec.secret = "made-up-key-0001";
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, NULL, &error));
	g_assert_no_error(error);
}

static AxisAcquire *
lane_acquire(
	Fixture                    *fx,
	const AxisAcquireOwnerInfo *info
){
	return axis_acquire_new(fx->t->pool, fx->settings, fx->indexers, fx->downloads, fx->t->storage, info, fx->music);
}

static AxisAcquireSearchReport
lane_search(
	AxisAcquire *acquire,
	gint64       album
){
	AxisAcquireSearchReport report;
	AxisAcquireTarget target;
	g_autoptr(GError) error = NULL;

	memset(&target, 0, sizeof(target));
	target.owner_id = album;
	g_assert_true(axis_acquire_run_search(acquire, &target, "scheduled", NULL, NULL, &report, &error));
	g_assert_no_error(error);
	return report;
}

static AxisAcquireFollowReport
lane_follow(AxisAcquire *acquire)
{
	AxisAcquireFollowReport report;
	g_autoptr(GError) error = NULL;

	memset(&report, 0, sizeof(report));
	g_assert_true(axis_acquire_run_follow(acquire, &report, &error));
	g_assert_no_error(error);
	return report;
}

static AxisAcquireGrabResult
lane_send(
	AxisAcquire  *acquire,
	gint64        album,
	gint64        grab,
	gchar       **problem
){
	g_autoptr(GBytes) file = g_bytes_new_static("<?xml version=\"1.0\"?><nzb/>", 27);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *words = NULL;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_SOURCE_ERROR;
	AxisAcquireSending sending;
	AxisAcquireTarget target;

	memset(&sending, 0, sizeof(sending));
	sending.file = file;
	memset(&target, 0, sizeof(target));
	target.owner_id = album;
	g_assert_true(axis_acquire_send_claimed(acquire, &target, grab, &sending, &result, &words, &error));
	g_assert_no_error(error);
	if (problem != NULL)
		*problem = g_steal_pointer(&words);
	return result;
}

/* @n albums more, each with an open grab claimed an hour ago, and with
 * @downloads a download of it that failed. */
static void
many_grabs(
	Fixture  *fx,
	guint     n,
	gboolean  downloads
){
	g_autofree gchar *titles = g_strdup_printf("INSERT INTO meta_title (kind, title, provider, provider_id)"
		" SELECT 'album', 'Made up ' || n, 'testmany', 'many-' || n FROM generate_series(1, %u) n", n);

	axis_test_db_exec(fx->t->db, titles);
	axis_test_db_exec(fx->t->db, "INSERT INTO music_album (title_id, profile_id) SELECT id, (SELECT min(id) FROM"
		" music_profile) FROM meta_title WHERE provider = 'testmany' ORDER BY id");
	if (downloads)
		axis_test_db_exec(fx->t->db, "INSERT INTO download (client_id, client_name, protocol, source, release_name,"
			" module, title_id, client_ref, state, sent_at, finished_at) SELECT (SELECT id FROM download_client WHERE"
			" kind = 'testlane'), 'Lane', 'soulseek', 'file', t.title, 'music', t.id, 'many-' || t.id, 'failed', now(),"
			" now() FROM meta_title t WHERE t.provider = 'testmany'");
	axis_test_db_exec(fx->t->db, "INSERT INTO music_grab (album_id, release_name, protocol, name_key, created_at,"
		" download_id) SELECT a.id, t.title, 'soulseek', t.title, now() - interval '1 hour', (SELECT d.id FROM download d"
		" WHERE d.title_id = t.id) FROM music_album a JOIN meta_title t ON t.id = a.title_id WHERE t.provider ="
		" 'testmany' ORDER BY a.id");
}

/* A claim that the module says waits stays open however old it is, keeps no
 * other from being settled, and is settled once it waits no more. */
static void
test_claim_waits(Fixture *fx, gconstpointer data)
{
	AxisAcquireOwnerInfo info;
	AxisAcquireSearchReport report;
	AxisAcquireFollowReport follow;
	AxisAcquire *acquire;
	g_autofree gchar *why = NULL;
	gint64 album;

	(void)data;
	lane_begin(fx, &info);
	album = copperfen(fx);
	two_flacs(fx);
	info.sends_later = lane_sends_later;
	info.claim_waits = lane_claim_waits;
	acquire = lane_acquire(fx, &info);
	lane.later = TRUE;
	report = lane_search(acquire, album);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_assert_cmpint(report.grab_id, >, 0);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 0);
	/* A young one is not asked about. */
	lane_follow(acquire);
	g_assert_cmpuint(lane.n_waits, ==, 0);

	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET created_at = now() - interval '3 hours'");
	follow = lane_follow(acquire);
	g_assert_cmpuint(lane.n_waits, ==, 1);
	g_assert_cmpuint(follow.settled, ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'not_sent'"), ==, 0);

	/* More that wait than one look takes, before one that does not. */
	many_grabs(fx, 130, FALSE);
	lane.not_waiting = query_int(fx, "SELECT max(id) FROM music_grab");
	follow = lane_follow(acquire);
	g_assert_cmpuint(follow.settled, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 130);
	g_assert_cmpint(query_int(fx, "SELECT max(id) FROM music_grab WHERE close_reason = 'abandoned'"), ==,
		lane.not_waiting);

	/* It waits no more: closed as any claim is. */
	lane.not_waiting = report.grab_id;
	follow = lane_follow(acquire);
	g_assert_cmpuint(follow.settled, ==, 1);
	why = q(fx, "SELECT close_reason FROM music_grab WHERE id = %" G_GINT64_FORMAT, report.grab_id);
	g_assert_cmpstr(why, ==, "abandoned");

	/* An owner that is not asked (every other): one page, all settled. */
	info.claim_waits = NULL;
	axis_acquire_free(acquire);
	acquire = lane_acquire(fx, &info);
	follow = lane_follow(acquire);
	g_assert_cmpuint(follow.settled, ==, 100);
	axis_acquire_free(acquire);
}

/* While the release is being sent: nobody sends it again or settles it, and
 * (the album is given up) its grab is closed. */
static void
during_send(Fixture *fx)
{
	g_autofree gchar *problem = NULL;
	gint64 grab = query_int(fx, "SELECT max(id) FROM music_grab");
	AxisAcquireFollowReport follow;

	lane.during = NULL;
	g_assert_cmpint(lane_send(lane.acquire, lane.album, grab, &problem), ==, AXIS_ACQUIRE_GRAB_IN_FLIGHT);
	g_assert_nonnull(strstr(problem, "being sent"));
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET created_at = now() - interval '3 hours'");
	lane.not_waiting = grab;
	follow = lane_follow(lane.acquire);
	g_assert_cmpuint(follow.settled, ==, 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'given_up'");
}

/* A claim sent later, by another job: once, with its outcome recorded then. */
static void
test_sent_later(Fixture *fx, gconstpointer data)
{
	AxisAcquireOwnerInfo info;
	AxisAcquireSearchReport report;
	AxisAcquireFollowReport follow;
	AxisAcquire *acquire;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *row = NULL;
	gint64 album;
	gint64 grab;

	(void)data;
	lane_begin(fx, &info);
	album = copperfen(fx);
	two_flacs(fx);
	info.sends_later = lane_sends_later;
	info.claim_waits = lane_claim_waits;
	acquire = lane_acquire(fx, &info);
	lane.acquire = acquire;
	lane.album = album;

	/* One that the module does not send later goes at once. */
	report = lane_search(acquire, album);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE download_id IS NOT NULL"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'given_up'");
	axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'removed', finished_at = now()");
	axis_test_db_exec(fx->t->db, "DELETE FROM music_event");

	/* Claimed: in flight, with nothing sent and nothing said of a client. */
	lane.later = TRUE;
	report = lane_search(acquire, album);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	grab = report.grab_id;
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL AND download_id IS NULL"
		" AND sent_at IS NULL"), ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE text LIKE '%sent it to%'"), ==, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_search WHERE outcome_text LIKE '%when its turn comes%'"),
		==, 1);

	/* Sent, once.  (The earlier download of the same name, a moment old, is
	 * its own grab's and not taken for this one's.) */
	g_assert_cmpint(lane_send(acquire, album, grab, NULL), ==, AXIS_ACQUIRE_GRAB_SENT);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 2);
	row = q(fx, "SELECT (g.sent_at IS NOT NULL) || d.state || d.module FROM music_grab g JOIN download d ON d.id ="
		" g.download_id WHERE g.id = %" G_GINT64_FORMAT, grab);
	g_assert_cmpstr(row, ==, "truequeuedmusic");
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_event WHERE kind = 'grabbed' AND text LIKE"
		" '%sent it to Usenet%'"), ==, 1);
	g_assert_cmpint(lane_send(acquire, album, grab, &problem), ==, AXIS_ACQUIRE_GRAB_IN_FLIGHT);
	g_assert_nonnull(strstr(problem, "sent already"));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 2);

	/* The daemon stopped between the sending and the record: the download is
	 * taken over, and nothing is sent again. */
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET download_id = NULL, sent_at = NULL WHERE closed_at IS NULL");
	g_assert_cmpint(lane_send(acquire, album, grab, NULL), ==, AXIS_ACQUIRE_GRAB_SENT);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 2);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL AND download_id IS NOT"
		" NULL"), ==, 1);

	/* A client that refuses it: closed and on the blocklist, as ever. */
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'given_up' WHERE closed_at IS"
		" NULL");
	axis_test_db_exec(fx->t->db, "UPDATE download SET state = 'removed', finished_at = now()");
	report = lane_search(acquire, album);
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_ADD_REFUSED);
	g_assert_cmpint(lane_send(acquire, album, report.grab_id, NULL), ==, AXIS_ACQUIRE_GRAB_BAD_RELEASE);
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_NORMAL);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'refused' AND expires_at IS"
		" NULL"), ==, 1);

	/* Closed while it was being sent: it stays closed, and what was sent is
	 * removed from its client by the follow-up. */
	report = lane_search(acquire, album);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'soulseek' WHERE closed_at IS NULL");
	lane.during = during_send;
	g_assert_cmpint(lane_send(acquire, album, report.grab_id, NULL), ==, AXIS_ACQUIRE_GRAB_SENT);
	g_assert_cmpuint(lane.n_added, ==, 1);
	g_clear_pointer(&row, g_free);
	row = q(fx, "SELECT close_reason || removal || d.protocol FROM music_grab g JOIN download d ON d.id = g.download_id"
		" WHERE g.id = %" G_GINT64_FORMAT, report.grab_id);
	g_assert_cmpstr(row, ==, "given_uppendingsoulseek");
	follow = lane_follow(acquire);
	g_assert_cmpuint(follow.removed, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM download WHERE protocol = 'soulseek' AND state = 'removed'"), ==,
		1);

	/* No such grab, and no such album. */
	g_assert_cmpint(lane_send(acquire, album, 999999, NULL), ==, AXIS_ACQUIRE_GRAB_IN_FLIGHT);
	g_assert_cmpint(lane_send(acquire, 999999, grab, NULL), ==, AXIS_ACQUIRE_GRAB_GONE);
	axis_acquire_free(acquire);
}

/* (Review of 285.)  The daemon stopped between the sending and the record, and
 * the release's name has two spaces in a row, as a peer's folder may. */
static void
test_sent_once(Fixture *fx, gconstpointer data)
{
	AxisAcquireOwnerInfo info;
	AxisAcquireSearchReport report;
	AxisAcquire *acquire;
	gint64 album;

	(void)data;
	lane_begin(fx, &info);
	album = copperfen(fx);
	two_flacs(fx);
	info.sends_later = lane_sends_later;
	info.claim_waits = lane_claim_waits;
	acquire = lane_acquire(fx, &info);
	lane.later = TRUE;
	report = lane_search(acquire, album);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'soulseek', release_name = 'Made Up  (2031)  FLAC'");
	g_assert_cmpint(lane_send(acquire, album, report.grab_id, NULL), ==, AXIS_ACQUIRE_GRAB_SENT);
	g_assert_cmpuint(lane.n_added, ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET download_id = NULL, sent_at = NULL");
	lane_send(acquire, album, report.grab_id, NULL);
	g_assert_cmpuint(lane.n_added, ==, 1);
	axis_acquire_free(acquire);
}

/* A grab of Copperfen Nights whose Soulseek download failed (@sent: after
 * its client took it), as the downloads layer records it. */
static gint64
failed_grab(
	Fixture     *fx,
	AxisAcquire *acquire,
	gint64       album,
	gboolean     sent
){
	AxisAcquireSearchReport report;

	axis_test_db_exec(fx->t->db, "DELETE FROM music_blocklist");
	axis_test_db_exec(fx->t->db, "DELETE FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET closed_at = now(), close_reason = 'given_up', removal = NULL"
		" WHERE closed_at IS NULL");
	lane.later = TRUE;
	report = lane_search(acquire, album);
	g_assert_cmpstr(report.outcome, ==, "grabbed");
	axis_test_db_exec(fx->t->db, "UPDATE music_grab SET protocol = 'soulseek' WHERE closed_at IS NULL");
	g_assert_cmpint(lane_send(acquire, album, report.grab_id, NULL), ==, AXIS_ACQUIRE_GRAB_SENT);
	axis_test_db_exec(fx->t->db, sent ?
		"UPDATE download SET state = 'failed', finished_at = now(), message = 'Made up' WHERE state = 'queued'" :
		"UPDATE download SET state = 'failed', finished_at = now(), sent_at = NULL WHERE state = 'queued'");
	return report.grab_id;
}

static gchar *
outcome_of(
	Fixture *fx,
	gint64   grab
){
	return q(fx, "SELECT coalesce(g.close_reason, 'open') || '|' || coalesce((SELECT b.reason || ' ' || CASE WHEN"
		" b.expires_at IS NULL THEN 'for ever' ELSE 'until' END FROM music_blocklist b), 'none') || '|' || (SELECT"
		" count(*) FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "') FROM music_grab g WHERE g.id = %" G_GINT64_FORMAT,
		grab);
}

static gchar *
lane_folder_name(const AxisDownloadKindInfo *self, const gchar *client_ref)
{
	return g_strdup(client_ref);
}

/* A failed download's folder that could not be deleted yet, because nothing on
 * disk may be changed: its client has nothing of it any more, so the grab's
 * removal is done, and the grab and the download both say that the folder is
 * still to go, which the downloads layer tries again. */
static void
test_folder_waits(Fixture *fx, gconstpointer data)
{
	static AxisDownloadKindInfo kind;
	AxisAcquireOwnerInfo info;
	AxisAcquire *acquire;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = g_build_filename(fx->disk, "lane", NULL);
	g_autofree gchar *now = NULL;
	gint64 album;
	gint64 client;
	gint64 grab;

	(void)data;
	lane_begin(fx, &info);
	kind = lane_kind;
	kind.name = "testlanefolder";
	kind.folder_name = lane_folder_name;
	g_assert_true(axis_downloads_add_kind(fx->downloads, &kind, &error));
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET kind = 'testlanefolder', downloads_folder = '/lane'"
		" WHERE kind = 'testlane'");
	client = query_int(fx, "SELECT id FROM download_client WHERE kind = 'testlanefolder'");
	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, client, "/lane", fx->volume_id, "lane", &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	album = copperfen(fx);
	two_flacs(fx);
	info.sends_later = lane_sends_later;
	info.claim_waits = lane_claim_waits;
	acquire = lane_acquire(fx, &info);
	grab = failed_grab(fx, acquire, album, TRUE);
	lane_follow(acquire);
	now = q(fx, "SELECT g.removal || ' ' || d.state || ' ' || d.folder_removal || ' ' || g.removal_text FROM music_grab g"
		" JOIN download d ON d.id = g.download_id WHERE g.id = %" G_GINT64_FORMAT, grab);
	g_test_message("%s", now);
	g_assert_true(g_str_has_prefix(now, "done removed pending Its client let go of it, but its folder there, /lane/"));
	axis_acquire_free(acquire);
}

/* The module says what a failure means, or that it is not to act yet; with
 * no answer, and for a module that is not asked, it goes as ever. */
static void
test_failure_asked(Fixture *fx, gconstpointer data)
{
	AxisAcquireOwnerInfo info;
	AxisAcquireFollowReport follow;
	AxisAcquire *acquire;
	gint64 album;
	gint64 grab;
	guint i;

	(void)data;
	lane_begin(fx, &info);
	album = copperfen(fx);
	two_flacs(fx);
	info.sends_later = lane_sends_later;
	info.claim_waits = lane_claim_waits;
	info.own_failure = lane_own_failure;
	acquire = lane_acquire(fx, &info);

	/* Not yet: nothing happens, and it is asked again each time. */
	grab = failed_grab(fx, acquire, album, TRUE);
	lane.answer.answer = AXIS_ACQUIRE_ANSWER_NOT_YET;
	for (i = 0; i < 2; i++) {
		g_autofree gchar *now = NULL;

		follow = lane_follow(acquire);
		g_assert_cmpuint(follow.failed, ==, 0);
		now = outcome_of(fx, grab);
		g_assert_cmpstr(now, ==, "open|none|0");
	}
	g_assert_cmpuint(lane.n_problems, ==, 2);
	g_assert_cmpint(lane.problem.grab_id, ==, grab);
	g_assert_cmpint(lane.problem.owner_id, ==, album);
	g_assert_cmpint(lane.problem.download_id, >, 0);
	g_assert_cmpint(lane.problem.protocol, ==, AXIS_DOWNLOAD_SOULSEEK);
	g_assert_cmpstr(lane.state, ==, "failed");
	g_assert_false(lane.problem.not_sent);

	/* An answer: each of its parts. */
	{
		static const struct {
			gboolean block;
			const gchar *reason;
			gint64 in_s;
			gboolean retry;
			gboolean sent;
			const gchar *outcome;
		} cases[] = {
			{ FALSE, NULL, 0, FALSE, TRUE, "failed|none|0" },
			{ FALSE, NULL, 0, TRUE, TRUE, "failed|none|1" },
			{ TRUE, NULL, 0, TRUE, TRUE, "failed|failed for ever|1" },
			{ TRUE, "stalled", 86400, FALSE, TRUE, "failed|stalled until|0" },
			{ TRUE, NULL, 86400, TRUE, FALSE, "not_taken|not_taken until|1" },
			{ FALSE, NULL, 0, FALSE, FALSE, "not_taken|none|0" },
		};

		for (i = 0; i < G_N_ELEMENTS(cases); i++) {
			g_autofree gchar *now = NULL;
			g_autofree gchar *text = NULL;

			lane.answer.answer = AXIS_ACQUIRE_ANSWER_NOT_YET;
			grab = failed_grab(fx, acquire, album, cases[i].sent);
			memset(&lane.answer, 0, sizeof(lane.answer));
			lane.answer.answer = AXIS_ACQUIRE_ANSWER_GIVEN;
			lane.answer.block = cases[i].block;
			lane.answer.reason = cases[i].reason;
			lane.answer.until_us = cases[i].in_s > 0 ? g_get_real_time() + cases[i].in_s * G_USEC_PER_SEC : 0;
			lane.answer.retry = cases[i].retry;
			lane.text = "The peer went away.";
			follow = lane_follow(acquire);
			g_assert_cmpuint(follow.failed, ==, 1);
			g_assert_true(lane.problem.not_sent == !cases[i].sent);
			now = outcome_of(fx, grab);
			g_assert_cmpstr(now, ==, cases[i].outcome);
			text = q(fx, "SELECT close_text FROM music_grab WHERE id = %" G_GINT64_FORMAT, grab);
			g_assert_cmpstr(text, ==, "The peer went away.");
		}
	}

	/* No answer, and a module that is not asked: as ever, never an end. */
	for (i = 0; i < 2; i++) {
		g_autofree gchar *now = NULL;
		g_autofree gchar *text = NULL;
		g_autoptr(GError) error = NULL;

		grab = failed_grab(fx, acquire, album, TRUE);
		memset(&lane.answer, 0, sizeof(lane.answer));
		lane.text = NULL;
		lane.n_problems = 0;
		if (i == 0) {
			lane_follow(acquire);
		} else {
			g_assert_true(axis_music_run_follow(fx->music, &follow, &error));
			g_assert_no_error(error);
		}
		g_assert_cmpuint(lane.n_problems, ==, i == 0 ? 1 : 0);
		now = outcome_of(fx, grab);
		g_assert_cmpstr(now, ==, "failed|failed for ever|1");
		text = q(fx, "SELECT close_text FROM music_grab WHERE id = %" G_GINT64_FORMAT, grab);
		g_assert_nonnull(strstr(text, "The download failed at Lane"));
	}

	/* More that are not to be acted on yet than one look takes. */
	many_grabs(fx, 210, TRUE);
	lane.only = query_int(fx, "SELECT max(id) FROM music_grab");
	lane.answer.answer = AXIS_ACQUIRE_ANSWER_GIVEN;
	follow = lane_follow(acquire);
	g_assert_cmpuint(follow.failed, ==, 1);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_grab WHERE closed_at IS NULL"), ==, 209);
	axis_acquire_free(acquire);
}

/* The keys that stand in the album's way, in order, as a search reads them. */
static gchar *
keys_of(
	Fixture     *fx,
	AxisAcquire *acquire,
	gint64       album
){
	g_autoptr(GPtrArray) keys = NULL;
	g_autoptr(GPtrArray) blocks = NULL;
	g_autoptr(GError) error = NULL;
	GString *all = g_string_new(NULL);
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	guint i;

	g_assert_true(axis_acquire_store_block_keys(acquire, conn, album, &keys, &error));
	g_assert_true(axis_acquire_store_blocklist(acquire, conn, album, &blocks, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	/* The album's page lists the same. */
	g_assert_cmpuint(keys->len, ==, blocks->len);
	for (i = 0; i < keys->len; i++)
		g_string_append_printf(all, "%s%s", i > 0 ? " " : "", ((AxisAcquireBlockKey *)g_ptr_array_index(keys, i))->key);
	return g_string_free(all, FALSE);
}

static void
block(
	Fixture     *fx,
	AxisAcquire *acquire,
	gint64       album,
	const gchar *name_key,
	const gchar *reason,
	gint64       in_s
){
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);
	gint64 until = in_s != 0 ? g_get_real_time() + in_s * G_USEC_PER_SEC : 0;

	g_assert_true(in_s != 0 ? axis_acquire_store_block_until(acquire, conn, album, name_key, NULL, "Made up", "Tidepool",
		reason, "Made up words.", 0, NULL, until, &error) : axis_acquire_store_block(acquire, conn, album, name_key,
		NULL, "Made up", "Tidepool", reason, "Made up words.", 0, NULL, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
}

#define PEER_KEY "soulseek:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

/* An entry with an end counts until then; one that lasts longer takes its
 * place, and nothing that has no end is ever given one. */
static void
test_blocklist_ends(Fixture *fx, gconstpointer data)
{
	AxisAcquireOwnerInfo info;
	AxisAcquire *acquire;
	gint64 album;
	guint i;

	(void)data;
	lane_begin(fx, &info);
	album = copperfen(fx);
	acquire = lane_acquire(fx, &info);

	block(fx, acquire, album, PEER_KEY, "failed", 86400);
	block(fx, acquire, album, "1:2:made up", "failed", -60);
	block(fx, acquire, album, "1:2:for ever", "failed", 0);
	{
		g_autofree gchar *keys = keys_of(fx, acquire, album);

		/* A folder's key is its own; the past one counts for nothing. */
		g_assert_cmpstr(keys, ==, PEER_KEY " name:1:2:for ever");
	}
	/* Sooner changes nothing, later does, and the one that has passed counts
	 * again when it is blocked again. */
	block(fx, acquire, album, PEER_KEY, "stalled", 3600);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'failed' AND key LIKE"
		" 'soulseek:%' AND expires_at > now() + interval '20 hours'"), ==, 1);
	block(fx, acquire, album, PEER_KEY, "stalled", 7 * 86400);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'stalled' AND key LIKE"
		" 'soulseek:%' AND expires_at > now() + interval '6 days'"), ==, 1);
	block(fx, acquire, album, "1:2:made up", "failed", 3600);
	block(fx, acquire, album, "1:2:for ever", "stalled", 3600);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'failed' AND key ="
		" 'name:1:2:for ever' AND expires_at IS NULL"), ==, 1);
	{
		g_autofree gchar *keys = keys_of(fx, acquire, album);

		g_assert_cmpstr(keys, ==, PEER_KEY " name:1:2:made up name:1:2:for ever");
	}
	/* Nor does another failure with no end take the place of the first. */
	block(fx, acquire, album, "1:2:for ever", "stalled", 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'failed' AND key ="
		" 'name:1:2:for ever' AND expires_at IS NULL"), ==, 1);
	/* A person's has no end, and keeps none. */
	block(fx, acquire, album, PEER_KEY, AXIS_ACQUIRE_BLOCK_PERSON, 0);
	block(fx, acquire, album, PEER_KEY, "failed", 3600);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'blocked' AND key LIKE"
		" 'soulseek:%' AND expires_at IS NULL"), ==, 1);
	axis_acquire_free(acquire);

	/* An owner whose table has no end (films, series and books): every row
	 * counts, and the first entry of a key stays. */
	info.blocks_end = FALSE;
	acquire = lane_acquire(fx, &info);
	axis_test_db_exec(fx->t->db, "DELETE FROM music_blocklist");
	for (i = 0; i < 2; i++)
		block(fx, acquire, album, "1:2:made up", i == 0 ? "failed" : "stalled", 0);
	axis_test_db_exec(fx->t->db, "UPDATE music_blocklist SET expires_at = now() - interval '1 day'");
	{
		g_autofree gchar *keys = keys_of(fx, acquire, album);

		g_assert_cmpstr(keys, ==, "name:1:2:made up");
	}
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'failed'"), ==, 1);
	block(fx, acquire, album, "1:2:made up", AXIS_ACQUIRE_BLOCK_PERSON, 0);
	g_assert_cmpint(query_int(fx, "SELECT count(*) FROM music_blocklist WHERE reason = 'blocked' AND reason_text LIKE"
		" '%Before: Made up words.'"), ==, 1);
	axis_acquire_free(acquire);
}

/* A household whose only client takes Soulseek's releases is searched for, in
 * Music alone; and the order of sources holds Soulseek when it names it. */
static void
test_soulseek_only_client(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *items = nzb_item(FLAC, "f1", 1, 3040, FLAC_BYTES);
	g_autofree gchar *feed = axis_test_newznab_feed(items, 0, 0, 0, 0);
	g_autofree gchar *text = NULL;
	AxisAcquireKindOrder order;
	AxisAcquireOwnerInfo info;
	AxisAcquireSearchReport report;
	AxisAcquire *acquire;
	gint64 album;
	guint asked;

	(void)data;
	album = copperfen(fx);
	fx->nzb = axis_test_newznab_new(NZB_KEY, FALSE, "");
	axis_test_newznab_set_search(fx->nzb, NULL, feed);
	add_source(fx, fx->nzb, AXIS_INDEXER_NEWZNAB_NAME, "NewsOwl", NZB_KEY);
	asked = axis_test_newznab_n_searches(fx->nzb);	/* (by the test of the source) */

	/* No client at all: nobody is asked. */
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "no_client");
	g_assert_false(report.answered);
	g_assert_cmpuint(axis_test_newznab_n_searches(fx->nzb), ==, asked);

	/* One for Soulseek: the indexers are asked, and what they have cannot be
	 * sent anywhere. */
	lane_begin(fx, &info);
	report = search(fx, album, "scheduled");
	g_assert_cmpstr(report.outcome, ==, "no_client");
	g_assert_true(report.answered);
	g_assert_cmpuint(axis_test_newznab_n_searches(fx->nzb), ==, asked + 1);
	text = q(fx, "SELECT outcome_text FROM music_search ORDER BY id DESC LIMIT 1");
	g_assert_nonnull(strstr(text, "no usable download client takes it: set up or switch on a client for Usenet"));
	g_assert_cmpuint(lane.n_added, ==, 0);

	/* An owner that takes none of its releases has no client, as before. */
	info.takes_soulseek = FALSE;
	acquire = lane_acquire(fx, &info);
	report = lane_search(acquire, album);
	g_assert_cmpstr(report.outcome, ==, "no_client");
	g_assert_false(report.answered);
	g_assert_cmpuint(axis_test_newznab_n_searches(fx->nzb), ==, asked + 1);
	axis_acquire_free(acquire);

	/* Switched off: no client for Music either. */
	axis_test_db_exec(fx->t->db, "UPDATE download_client SET enabled = false");
	report = search(fx, album, "scheduled");
	g_assert_false(report.answered);

	g_assert_true(axis_acquire_kind_order_read("usenet-torrent", &order));
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_USENET), ==, 3);
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_DIRECT), ==, 1);
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_SOULSEEK), ==, 0);
	g_assert_true(axis_acquire_kind_order_read("soulseek-torrent", &order));
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_SOULSEEK), >,
		axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_TORRENT));
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_TORRENT), >,
		axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_USENET));
	g_assert_true(axis_acquire_kind_order_read("usenet-torrent-direct-soulseek", &order));
	g_assert_cmpuint(axis_acquire_kind_order_rank(&order, AXIS_DOWNLOAD_SOULSEEK), ==, 1);
	g_assert_false(axis_acquire_kind_order_read("soulseek-soulseek", &order));
}

static gchar *
search_job(Fixture *fx)
{
	return q(fx, "SELECT string_agg(state || '|' || priority || '|' || (payload->>'cause') || '|' ||"
		" coalesce(payload->>'user', '-') || '|' || (payload->>'album' IS NOT NULL), ' ' ORDER BY id) FROM job"
		" WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'");
}

static void
ask(
	Fixture     *fx,
	gint64       album,
	gboolean     list,
	const gchar *user
){
	AxisMusicAsked asked = AXIS_MUSIC_ASKED_RECENT;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_music_ask_search(fx->music, album, list, user, &asked, &error));
	g_assert_no_error(error);
	g_assert_cmpint(asked, !=, AXIS_MUSIC_ASKED_RECENT);
}

/* Search now while the schedule's search of the album is queued: that one
 * becomes the person's.  One that runs, and another person's, stay. */
static void
test_now_over_scheduled(Fixture *fx, gconstpointer data)
{
	AxisMusicScheduleReport schedule;
	g_autoptr(GError) error = NULL;
	gint64 album;
	guint i;

	(void)data;
	album = copperfen(fx);
	for (i = 0; i < 2; i++) {
		g_autofree gchar *queued = NULL;
		g_autofree gchar *now = NULL;
		g_autofree gchar *later = NULL;

		axis_test_db_exec(fx->t->db, "DELETE FROM job WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'");
		axis_test_db_exec(fx->t->db, "UPDATE music_album SET next_search_at = NULL");
		g_assert_true(axis_music_run_schedule(fx->music, &schedule, &error));
		g_assert_no_error(error);
		queued = search_job(fx);
		g_assert_cmpstr(queued, ==, "queued|0|scheduled|-|true");
		if (i == 1) {
			/* It runs: what it began as it ends as. */
			axis_test_db_exec(fx->t->db, "UPDATE job SET state = 'running', lease_token = gen_random_uuid(),"
				" lease_expires_at = now() + interval '1 hour', worker_id = 'w', started_at = now(), heartbeat_at = now(),"
				" attempts = 1 WHERE kind = '" AXIS_MUSIC_SEARCH_KIND "'");
			ask(fx, album, FALSE, "alma");
			now = search_job(fx);
			g_assert_cmpstr(now, ==, "running|0|scheduled|-|true");
			break;
		}
		ask(fx, album, FALSE, "alma");
		now = search_job(fx);
		g_assert_cmpstr(now, ==, "queued|10|manual|alma|true");
		ask(fx, album, FALSE, "bruno");
		later = search_job(fx);
		g_assert_cmpstr(later, ==, now);
		/* Search by hand is a job of its own. */
		ask(fx, album, TRUE, "bruno");
		g_free(later);
		later = search_job(fx);
		g_assert_cmpstr(later, ==, "queued|10|manual|alma|true queued|10|list|bruno|true");
	}
}

/* Each condition under which an album is searched for, asked from elsewhere:
 * the answer is the one that a search itself goes by. */
static void
test_still_needed(Fixture *fx, gconstpointer data)
{
	static const struct {
		const gchar *set;
		const gchar *reset;
		const gchar *why;
		gboolean     hand;	/* also for a person's own look */
	} cases[] = {
		{ "UPDATE music_album SET get_missing = false", "UPDATE music_album SET get_missing = true",
		  "Get this album is off for it", FALSE },
		{ "UPDATE meta_title SET release_date = current_date + 30 WHERE kind = 'album'",
		  "UPDATE meta_title SET release_date = NULL WHERE kind = 'album'", "it is not out yet", FALSE },
		{ "INSERT INTO music_grab (album_id, release_name, protocol, name_key) SELECT id, 'Made up', 'usenet', 'made up'"
		  " FROM music_album", "DELETE FROM music_grab", "a grab of it is in flight", FALSE },
		{ "UPDATE music_album SET root_id = NULL", "UPDATE music_album SET root_id = (SELECT id FROM library_root)",
		  "it has no Music folder: choose one under Album settings on its page", TRUE },
	};
	g_autoptr(GError) error = NULL;
	const gchar *why = NULL;
	gint64 album;
	guint i;

	(void)data;
	album = copperfen(fx);
	g_assert_true(axis_music_still_needed(fx->music, album, FALSE, &why, &error));
	g_assert_no_error(error);
	g_assert_null(why);
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		AxisAcquireSearchReport report;

		axis_test_db_exec(fx->t->db, cases[i].set);
		g_assert_true(axis_music_still_needed(fx->music, album, FALSE, &why, &error));
		g_assert_no_error(error);
		g_assert_cmpstr(why, ==, cases[i].why);
		report = search(fx, album, "scheduled");
		g_assert_cmpstr(report.skipped, ==, cases[i].why);
		g_assert_true(axis_music_still_needed(fx->music, album, TRUE, &why, &error));
		g_assert_cmpstr(why, ==, cases[i].hand ? cases[i].why : NULL);
		axis_test_db_exec(fx->t->db, cases[i].reset);
		g_assert_true(axis_music_still_needed(fx->music, album, FALSE, &why, &error));
		g_assert_null(why);
	}
	g_assert_true(axis_music_still_needed(fx->music, 999999, FALSE, &why, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(why, ==, "the album was removed");
}

int
main(int argc, char *argv[])
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/music/profile/flac-before-mp3", Fixture, NULL, test_flac_before_mp3);
	AXIS_TEST_ADD_DB_CASE("/music/profile/lower-after-wait", Fixture, NULL, test_lower_after_wait);
	AXIS_TEST_ADD_DB_CASE("/music/profile/mp3-first", Fixture, NULL, test_mp3_first);
	AXIS_TEST_ADD_DB_CASE("/music/profile/mp3-first-flac-after-wait", Fixture, NULL, test_mp3_first_flac_after_wait);
	AXIS_TEST_ADD_DB_CASE("/music/match/other-album-same-artist", Fixture, NULL, test_other_album_same_artist);
	AXIS_TEST_ADD_DB_CASE("/music/match/single", Fixture, NULL, test_single);
	AXIS_TEST_ADD_DB_CASE("/music/match/remaster", Fixture, NULL, test_remaster);
	AXIS_TEST_ADD_DB_CASE("/music/schedule/pacing", Fixture, NULL, test_pacing);
	AXIS_TEST_ADD_DB_CASE("/music/schedule/twenty-searches", Fixture, NULL, test_twenty_searches);
	AXIS_TEST_ADD_DB_CASE("/music/sources/usenet-first", Fixture, NULL, test_usenet_first);
	AXIS_TEST_ADD_DB_CASE("/music/sources/format-before-source", Fixture, NULL, test_format_before_source);
	AXIS_TEST_ADD_DB_CASE("/music/wait/not-started-by-skip", Fixture, NULL, test_wait_not_started_by_skip);
	AXIS_TEST_ADD_DB_CASE("/music/wait/not-started-by-errors", Fixture, NULL, test_wait_not_started_by_errors);
	AXIS_TEST_ADD_DB_CASE("/music/wait/new-profile", Fixture, NULL, test_wait_new_profile);
	AXIS_TEST_ADD_DB_CASE("/music/match/audiobook-under-parent", Fixture, NULL, test_audiobook_under_parent);
	AXIS_TEST_ADD_DB_CASE("/music/force/refused", Fixture, NULL, test_force_refused);
	AXIS_TEST_ADD_DB_CASE("/music/grab/failed-next-best", Fixture, NULL, test_failed_next_best);
	AXIS_TEST_ADD_DB_CASE("/music/grab/blocklisted-passed-over", Fixture, NULL, test_blocklisted_passed_over);
	AXIS_TEST_ADD_DB_CASE("/music/grab/by-hand-in-flight", Fixture, NULL, test_hand_grab_in_flight);
	AXIS_TEST_ADD_DB_CASE("/music/grab/switched-off-meanwhile", Fixture, NULL, test_switched_off_meanwhile);
	AXIS_TEST_ADD_DB_CASE("/music/grab/claim-waits", Fixture, NULL, test_claim_waits);
	AXIS_TEST_ADD_DB_CASE("/music/grab/sent-later", Fixture, NULL, test_sent_later);
	AXIS_TEST_ADD_DB_CASE("/music/grab/sent-once", Fixture, NULL, test_sent_once);
	AXIS_TEST_ADD_DB_CASE("/music/grab/folder-waits", Fixture, NULL, test_folder_waits);
	AXIS_TEST_ADD_DB_CASE("/music/grab/failure-asked", Fixture, NULL, test_failure_asked);
	AXIS_TEST_ADD_DB_CASE("/music/blocklist/ends", Fixture, NULL, test_blocklist_ends);
	AXIS_TEST_ADD_DB_CASE("/music/search/soulseek-only-client", Fixture, NULL, test_soulseek_only_client);
	AXIS_TEST_ADD_DB_CASE("/music/search/now-over-scheduled", Fixture, NULL, test_now_over_scheduled);
	AXIS_TEST_ADD_DB_CASE("/music/search/still-needed", Fixture, NULL, test_still_needed);
	AXIS_TEST_ADD_DB_CASE("/music/fix/off-by-default", Fixture, NULL, test_fix_off_by_default);
	AXIS_TEST_ADD_DB_CASE("/music/fix/groups", Fixture, NULL, test_fix_groups);
	AXIS_TEST_ADD_DB_CASE("/music/fix/plan-rows", Fixture, NULL, test_fix_plan_rows);
	return g_test_run();
}
