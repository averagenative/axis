/*
 * test-plugin-providers.c - kinds that plugins bring, in the real layers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include <glib.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-download.h"
#include "axis-test-library.h"
#include "axis-test-plugin.h"
#include "core/axis-data-dir.h"
#include "core/axis-settings.h"
#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta.h"
#include "plugin/axis-plugin-provider.h"

AXIS_TEST_PLUGIN_MAIN;

#define ID     "test-provides"
#define SECRET "client-secret-91c4"
#define MAGNET "magnet:?xt=urn:btih:cccccccccccccccccccccccccccccccccccccccc"
#define WAIT   8000

typedef struct
{
	AxisTestLibrary            *t;
	AxisTestPlugins             plugins;
	AxisDownloads              *downloads;
	AxisIndexers               *indexers;
	AxisSettings               *settings;
	const AxisMetaProviderInfo *meta;
	guint                       n_refused;
	gint64                      client;
	gint64                      source;
} Fixture;

static void
add_download(const AxisDownloadKindInfo *info, gpointer data)
{
	if (!axis_downloads_add_kind(((Fixture *)data)->downloads, info, NULL))
		((Fixture *)data)->n_refused++;
}

static void
add_indexer(const AxisIndexerKindInfo *info, gpointer data)
{
	if (!axis_indexers_add_kind(((Fixture *)data)->indexers, info, NULL))
		((Fixture *)data)->n_refused++;
}

static void
add_meta(const AxisMetaProviderInfo *info, gpointer data)
{
	((Fixture *)data)->meta = info;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	AxisDownloadClientSpec client;
	AxisIndexerSourceSpec source;
	g_autoptr(GError) error = NULL;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(8);
	if (fx->t == NULL)
		return;
	axis_test_plugins_attach(&fx->plugins, fx->t->db, fx->t->pool, "");
	axis_test_plugins_put(&fx->plugins, ID);
	axis_plugin_manager_rescan(fx->plugins.manager);
	g_assert_cmpint(axis_test_plugins_enable(&fx->plugins, ID), ==, AXIS_PLUGIN_ACTIVE);
	fx->settings = axis_settings_new();
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_INDEXER_MODULE_ID, axis_indexers_get_setting_table(), &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, NULL);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	axis_plugin_providers_set_timeout(1500);
	axis_plugin_providers_add(fx->plugins.manager, add_download, add_indexer, add_meta, fx);
	memset(&client, 0, sizeof(client));
	client.name = "Mine";
	client.kind = "testclient";
	client.address = "http://127.0.0.1:9";
	client.priority = AXIS_DOWNLOAD_PRIORITY_HIGH;
	client.enabled = TRUE;
	client.secret = SECRET;
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &client, &fx->client, &error));
	g_assert_no_error(error);
	memset(&source, 0, sizeof(source));
	source.name = "Mine";
	source.kind = "testindexer";
	source.address = "http://127.0.0.1:9";
	source.base_path = "/base";
	source.secret = "indexer-secret-77d1";
	source.enabled = TRUE;
	axis_indexers_save_source(fx->indexers, 0, &source, &fx->source, &error);
	g_assert_no_error(error);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL)
		return;
	axis_plugin_providers_set_timeout(0);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_test_plugins_detach(&fx->plugins);
	axis_settings_unref(fx->settings);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

static void
assert_q(Fixture *fx, const gchar *expected, const gchar *sql)
{
	g_autofree gchar *value = axis_test_db_query(fx->t->db, sql);

	if (g_strcmp0(value, expected) != 0)
		g_error("%s: expected %s, got %s", sql, expected, value != NULL ? value : "NULL");
}

static void
set(Fixture *fx, const gchar *what)
{
	axis_test_plugins_set(&fx->plugins, ID, "do", what);
}

static gboolean
add(Fixture *fx, GError **error)
{
	AxisDownloadRequest request;
	gint64 id = 0;

	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.magnet = MAGNET;
	request.release_name = "The.Lantern.Keepers.2031.1080p.WEB-DL.x264-TEST";
	request.title_label = "The Lantern Keepers (2031)";
	request.module = "movies";
	return axis_downloads_add(fx->downloads, &request, &id, error);
}

static AxisDownloadPollReport
poll(Fixture *fx)
{
	AxisDownloadPollReport report;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_poll_client(fx->downloads, fx->client, NULL, &report, &error));
	g_assert_no_error(error);
	return report;
}

static void
test_download(Fixture *fx, gconstpointer data)
{
	AxisDownloadTestResult result;
	g_autoptr(GError) error = NULL;

	/* (As every kind but slskd's: no PUT, no DELETE, no folder to remove.) */
	axis_test_download_assert_plain_kind(axis_downloads_find_kind(fx->downloads, "testclient"));
	g_assert_true(axis_downloads_test_client(fx->downloads, fx->client, &result, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(result.version, ==, "1");
	axis_download_test_result_clear(&result);
	g_assert_true(add(fx, &error));
	g_assert_no_error(error);
	assert_q(fx, "ref-1", "SELECT client_ref FROM download");
	(void)poll(fx);
	assert_q(fx, "downloading", "SELECT state FROM download");
}

/* Whether the client has it is not known: the record stays, and nothing sends
 * the release a second time. */
static void
test_add_uncertain(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GError) again = NULL;

	set(fx, data);
	g_assert_false(add(fx, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN);
	g_assert_null(strstr(error->message, SECRET));
	assert_q(fx, "1", "SELECT count(*) FROM download");
	g_assert_false(add(fx, &again));
	assert_q(fx, "1", "SELECT count(*) FROM download");
}

/* One that says no, and one that was not asked, have nothing: it can be sent
 * again. */
static void
test_add_not_sent(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	if (strcmp(data, "off") == 0)
		g_assert_true(axis_plugin_manager_disable(fx->plugins.manager, ID, NULL));
	else
		set(fx, data);
	g_assert_false(add(fx, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED);
	g_clear_error(&error);
	assert_q(fx, "failed", "SELECT state FROM download");
	if (strcmp(data, "off") != 0) {
		set(fx, "");
		g_assert_true(add(fx, &error));
		g_assert_no_error(error);
	}
}

/* A list that cannot be read, a fault, a hang and a plugin switched off are
 * each a client that does not answer: no download is taken for gone. */
static void
test_list_failed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	guint i;

	g_assert_true(add(fx, &error));
	(void)poll(fx);
	if (strcmp(data, "off") == 0)
		g_assert_true(axis_plugin_manager_disable(fx->plugins.manager, ID, NULL));
	else
		set(fx, data);
	for (i = 0; i < 5; i++)
		(void)poll(fx);
	assert_q(fx, "downloading", "SELECT state FROM download");
	assert_q(fx, "0", "SELECT count(*) FROM download WHERE state IN ('gone', 'failed', 'removed')");
	if (strcmp(data, "bad-state") == 0) {
		set(fx, "");
		(void)poll(fx);
		assert_q(fx, "downloading", "SELECT state FROM download");
	}
}

static AxisIndexerSearchResult *
search(Fixture *fx, GError **error)
{
	AxisIndexerRequest request;
	AxisIndexerSearchResult *result = NULL;

	axis_indexer_request_init(&request, AXIS_INDEXER_QUERY_FILM);
	request.title = "The Lantern Keepers";
	request.year = 2031;
	(void)axis_indexers_search(fx->indexers, fx->source, &request, NULL, &result, error);
	return result;
}

static void
test_indexer(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisIndexerSearchResult *result = search(fx, &error);
	const AxisIndexerRelease *release;
	AxisIndexerFetched fetched;

	g_assert_no_error(error);
	g_assert_cmpuint(result->releases->len, >=, 1);
	release = g_ptr_array_index(result->releases, 0);
	g_assert_cmpstr(release->name, ==, "The.Lantern.Keepers.2031.1080p.WEB-DL.x264-TEST");
	g_assert_cmpint(release->size_bytes, ==, 4294967296);
	g_assert_true(axis_indexers_fetch(fx->indexers, release->id, NULL, &fetched, &error));
	g_assert_no_error(error);
	g_assert_nonnull(fetched.magnet);
	axis_indexer_fetched_clear(&fetched);
	axis_indexer_search_result_free(result);
}

static void
test_indexer_hostile(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisIndexerSearchResult *result;

	set(fx, "hostile");
	result = search(fx, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(result->releases->len, ==, 0);
	axis_indexer_search_result_free(result);
	set(fx, "many");
	result = search(fx, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(result->releases->len, <=, AXIS_INDEXER_MAX_RESULTS);
	axis_indexer_search_result_free(result);
}

static void
test_indexer_failed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisIndexerSearchResult *result;

	set(fx, data);
	result = search(fx, &error);
	g_assert_null(result);
	g_assert_nonnull(error);
	g_assert_null(strstr(error->message, "indexer-secret"));
}

/* By an id of the plugin's own, whatever is in it; what comes back is read
 * by its bytes. */
static void
test_indexer_fetch(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	gboolean good = strcmp(what, "fetch-torrent") == 0 || strcmp(what, "fetch-magnet") == 0;
	g_autoptr(GError) error = NULL;
	AxisIndexerSearchResult *result;
	AxisIndexerFetched fetched;
	gboolean ok;

	set(fx, what);
	result = search(fx, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(result->releases->len, ==, 1);
	ok = axis_indexers_fetch(fx->indexers, ((const AxisIndexerRelease *)g_ptr_array_index(result->releases, 0))->id, NULL,
		&fetched, &error);
	g_assert_cmpint(ok, ==, good);
	if (ok) {
		g_assert_true((fetched.file == NULL) != (fetched.magnet == NULL));
		axis_indexer_fetched_clear(&fetched);
	} else {
		g_assert_error(error, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_REFUSED);
	}
	axis_indexer_search_result_free(result);
}

static void
test_meta(Fixture *fx, gconstpointer data)
{
	const gchar *what = data;
	g_autoptr(GPtrArray) results = NULL;
	g_autoptr(GError) error = NULL;
	AxisMetaTitle *title = NULL;
	AxisMetaSeason *season = NULL;

	g_assert_nonnull(fx->meta);
	/* Asked only where it is named: it never becomes the provider by itself. */
	g_assert_true(fx->meta->secondary);
	set(fx, what);
	if (strcmp(what, "segv") == 0 || strcmp(what, "hang") == 0 || strcmp(what, "refuse") == 0) {
		g_assert_false(fx->meta->search(fx->meta, NULL, AXIS_META_KIND_FILM, "Lantern", 0, 1, &results, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE);
		return;
	}
	g_assert_true(fx->meta->search(fx->meta, NULL, AXIS_META_KIND_FILM, "Lantern", 0, 1, &results, &error));
	g_assert_no_error(error);
	if (strcmp(what, "") != 0) {
		g_assert_cmpuint(results->len, ==, 0);
		g_assert_false(fx->meta->title(fx->meta, NULL, AXIS_META_KIND_FILM, "77", &title, &error));
		g_assert_error(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE);
		g_clear_error(&error);
		g_assert_true(fx->meta->season(fx->meta, NULL, "77", 1, &season, &error));
		g_assert_cmpuint(season->episodes->len, ==, 0);
		axis_meta_season_free(season);
		return;
	}
	g_assert_cmpuint(results->len, ==, 1);
	g_assert_cmpstr(((AxisMetaTitle *)g_ptr_array_index(results, 0))->title, ==, "The Lantern Keepers");
	g_assert_true(fx->meta->title(fx->meta, NULL, AXIS_META_KIND_SERIES, "77", &title, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(title->provider, ==, "testmeta");
	g_assert_cmpstr(title->overview, ==, "Keepers of lanterns.");
	g_assert_cmpint(title->year, ==, 2031);
	axis_meta_title_free(title);
	g_assert_true(fx->meta->season(fx->meta, NULL, "77", 1, &season, &error));
	g_assert_true(axis_meta_season_check(season, NULL));
	g_assert_cmpuint(season->episodes->len, ==, 1);
	g_assert_cmpstr(((AxisMetaEpisode *)g_ptr_array_index(season->episodes, 0))->name, ==, "The First Lamp");
	axis_meta_season_free(season);
	g_assert_null(fx->meta->image_path(fx->meta, "x", 0));
}

/* A kind of a name that is there already is left out, and the one that was
 * there stays. */
static void
test_twice(Fixture *fx, gconstpointer data)
{
	g_assert_cmpuint(fx->n_refused, ==, 0);
	axis_plugin_providers_add(fx->plugins.manager, add_download, add_indexer, add_meta, fx);
	g_assert_cmpuint(fx->n_refused, ==, 2);
}

/* Only those of plugins that are on. */
static void
test_off(Fixture *fx, gconstpointer data)
{
	g_assert_true(axis_plugin_manager_disable(fx->plugins.manager, ID, NULL));
	fx->meta = NULL;
	axis_plugin_providers_add(fx->plugins.manager, add_download, add_indexer, add_meta, fx);
	g_assert_cmpuint(fx->n_refused, ==, 0);
	g_assert_null(fx->meta);
}

#define ADD(path, what, func) AXIS_TEST_ADD_DB_CASE("/plugin-providers/" path, Fixture, what, func)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	ADD("download", NULL, test_download);
	ADD("add/no-ref", "no-ref", test_add_uncertain);
	ADD("add/two-lines", "no-ref-lines", test_add_uncertain);
	ADD("add/refuse", "refuse", test_add_not_sent);
	ADD("add/off", "off", test_add_not_sent);
	ADD("add/fault", "segv", test_add_uncertain);
	ADD("add/hang", "hang", test_add_uncertain);
	ADD("list/bad-state", "bad-state", test_list_failed);
	ADD("list/refuse", "refuse", test_list_failed);
	ADD("list/fault", "segv", test_list_failed);
	ADD("list/hang", "hang", test_list_failed);
	ADD("list/off", "off", test_list_failed);
	ADD("indexer", NULL, test_indexer);
	ADD("indexer/hostile", NULL, test_indexer_hostile);
	ADD("indexer/refuse", "refuse", test_indexer_failed);
	ADD("indexer/fault", "segv", test_indexer_failed);
	ADD("indexer/hang", "hang", test_indexer_failed);
	ADD("fetch/torrent", "fetch-torrent", test_indexer_fetch);
	ADD("fetch/magnet", "fetch-magnet", test_indexer_fetch);
	ADD("fetch/html", "fetch-html", test_indexer_fetch);
	ADD("fetch/address", "fetch-link", test_indexer_fetch);
	ADD("fetch/empty", "fetch-empty", test_indexer_fetch);
	ADD("meta", "", test_meta);
	ADD("meta/hostile", "hostile", test_meta);
	ADD("meta/empty", "empty", test_meta);
	ADD("meta/refuse", "refuse", test_meta);
	ADD("meta/fault", "segv", test_meta);
	ADD("meta/hang", "hang", test_meta);
	ADD("twice", NULL, test_twice);
	ADD("off", NULL, test_off);
	return g_test_run();
}
