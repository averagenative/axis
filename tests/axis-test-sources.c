/*
 * axis-test-sources.c - the Books module with the made-up direct source
 * "Public Shelf"
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "axis-test-sources.h"

#include <string.h>

#include "axis-test-download.h"
#include "axis-test-epub.h"
#include "axis-test-jobs.h"
#include "core/axis-http.h"
#include "core/axis-module-state.h"
#include "jobs/axis-job-registry.h"
#include "storage/axis-storage.h"

#define WAIT 8000

static AxisModuleInfo meta_stand_in;

void
axis_test_sources_setup(AxisTestSources *fx)
{
	g_autofree gchar *anchors = g_canonicalize_filename("tests/fixtures/compat/tls/cert.pem", NULL);
	g_autofree gchar *path = NULL;
	g_autoptr(GError) error = NULL;
	AxisBooksSourceTuning source_tuning;
	AxisMetaTuning tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	fx->settings = axis_settings_new();
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->ol = axis_test_openlibrary_new();
	/* (Not held to a request a second: nothing here is about the metadata.) */
	fx->ol->info.default_rate = 20;
	fx->ol->info.burst = 20;
	fx->ol->info.rate_without_contact = 0;
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->ol->info, &error));
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &tuning);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_TORRENT), &error));
	fx->books = axis_books_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage);
	memset(&source_tuning, 0, sizeof(source_tuning));
	source_tuning.page_ms = 5000;
	source_tuning.file_ms = 10000;
	source_tuning.idle_ms = 3000;
	axis_books_sources_set_tuning(fx->books, &source_tuning);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
	axis_books_set_import(fx->books, fx->import);

	fx->registry = axis_module_registry_new();
	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(fx->registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(fx->registry);
	g_assert_true(axis_module_registry_register(fx->registry, axis_books_get_module(), fx->books, &error));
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
	g_assert_no_error(error);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_BOOKS_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);

	fx->downloads_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "downloads", AXIS_MEDIA_DOWNLOADS);
	fx->books_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "books", AXIS_MEDIA_BOOKS);
	fx->site = axis_test_plex_new_tls("tests/fixtures/compat/tls/cert.pem", "tests/fixtures/compat/tls/key.pem");
	g_assert_nonnull(fx->site);
	fx->host = g_strdup_printf("127.0.0.1:%u", axis_test_plex_port(fx->site));
	fx->authority = g_tls_file_database_new(anchors, &error);
	g_assert_no_error(error);
	/* The one address that is not public which a test may reach. */
	axis_http_set_offsite_testing(TRUE, fx->authority);
}

void
axis_test_sources_teardown(AxisTestSources *fx)
{
	axis_http_set_offsite_testing(FALSE, NULL);
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_books_stop(fx->books);
	axis_test_sources_stop_queue(fx);
	axis_module_registry_stop_all(fx->registry);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_module_registry_free(fx->registry);
	axis_books_unref(fx->books);
	axis_import_unref(fx->import);
	axis_probe_unref(fx->probe);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_meta_unref(fx->meta);
	axis_test_openlibrary_free(fx->ol);
	axis_test_plex_free(fx->site);
	g_clear_object(&fx->authority);
	g_free(fx->host);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->disk);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

/* A job that the tests do the work of themselves (a search that a failure or
 * an add queued). */
static gboolean
no_work(
	AxisJobContext  *context,
	gpointer         user_data,
	GError         **error
){
	return TRUE;
}

static void
start_queue(
	AxisTestSources *fx,
	gboolean         searches
){
	const AxisModuleInfo *module = axis_books_get_module();
	g_autoptr(GError) error = NULL;
	guint i;

	fx->job_registry = axis_job_registry_new();
	/* (Every kind of the module's: its start queues one of them.) */
	for (i = 0; module->job_handlers[i].kind != NULL; i++) {
		AxisJobHandlerInfo info = module->job_handlers[i];

		if (!searches && strcmp(info.kind, AXIS_BOOKS_SEARCH_KIND) == 0)
			info.handler = no_work;
		g_assert_true(axis_job_registry_add(fx->job_registry, &info, fx->books, &error));
	}
	{
		/* The downloads' tracking, which a send queues: axis_test_sources_settle()
		 * looks itself. */
		static const AxisJobHandlerInfo track = { AXIS_DOWNLOAD_TRACK_KIND, AXIS_DOWNLOAD_QUEUE, 1, no_work,
			"Following the download clients", AXIS_JOB_CLASS_UPKEEP };

		g_assert_true(axis_job_registry_add(fx->job_registry, &track, NULL, &error));
	}
	fx->queue = axis_job_queue_new(fx->t->pool, fx->job_registry);
	axis_job_queue_set_poll_interval(fx->queue, 50);
	g_assert_true(axis_job_queue_start(fx->queue, &error));
	g_assert_no_error(error);
}

void
axis_test_sources_start_queue(AxisTestSources *fx)
{
	start_queue(fx, FALSE);
}

void
axis_test_sources_start_queue_searching(AxisTestSources *fx)
{
	start_queue(fx, TRUE);
}

void
axis_test_sources_stop_queue(AxisTestSources *fx)
{
	if (fx->queue == NULL)
		return;
	g_assert_true(axis_job_queue_stop(fx->queue, 10000));
	g_clear_object(&fx->queue);
	g_clear_pointer(&fx->job_registry, axis_job_registry_unref);
}

gchar *
axis_test_sources_definition(
	const gchar *host,
	guint        fetches,
	const gchar *more
){
	g_autofree gchar *hosts = host != NULL ? g_strdup_printf("hosts: ['%s']", host) : g_strdup("host: setting");

	return g_strdup_printf(
		"id: publicshelf\n"
		"name: Public Shelf\n"
		"version: 1\n"
		"source: books\n"
		"kind: public-domain\n"
		"terms:\n"
		"  address: https://shelf.example.org/terms\n"
		"  automated: permitted\n"
		"  says: Programs may read the catalogue.\n"
		"%s\n"
		"limits:\n"
		"  searches: {minute: 30, day: 100}\n"
		"  fetches: {minute: 30, day: %u}\n"
		"  wait: 0\n"
		"search:\n"
		"  paths:\n"
		"    - path: /search.json\n"
		"      response: {type: json}\n"
		"      inputs: {title: '{{ .Query.Title }}', author: '{{ .Query.Author }}', isbn: '{{ .Query.ISBN }}'}\n"
		"  rows: {selector: results, expect: results}\n"
		"  fields:\n"
		"    title: {selector: title}\n"
		"    authors: {selector: author, optional: true}\n"
		"    language: {selector: language, optional: true}\n"
		"    format: {selector: format, optional: true}\n"
		"    size: {selector: size, optional: true}\n"
		"    md5: {selector: md5, optional: true}\n"
		"    id: {selector: id}\n"
		"    ref: {selector: id}\n"
		"fetch:\n"
		"  - path: '/file/{{ .Result.ref }}'\n"
		"    response: {type: json}\n"
		"    expect: link\n"
		"    read: {link: {selector: link}}\n"
		"  - address: link\n"
		"answers:\n"
		"  - {status: 404, means: file-unknown}\n"
		"%s", hosts, fetches, more != NULL ? more : "");
}

gint64
axis_test_sources_install(
	AxisTestSources *fx,
	const gchar     *definition,
	gboolean         on
){
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	axis_books_sources_install(fx->books, definition, strlen(definition), "root", &id, &error);
	g_assert_no_error(error);
	g_assert_cmpint(id, >, 0);
	if (on) {
		axis_books_sources_set_enabled(fx->books, id, TRUE, NULL, "root", &error);
		g_assert_no_error(error);
	}
	return id;
}

AxisBooksSourceInfo *
axis_test_sources_info(
	AxisTestSources *fx,
	gint64           id
){
	AxisBooksSourceInfo *info = NULL;
	g_autoptr(GError) error = NULL;

	axis_books_sources_get(fx->books, id, &info, &error);
	g_assert_no_error(error);
	g_assert_nonnull(info);
	return info;
}

gint64
axis_test_sources_book(AxisTestSources *fx)
{
	AxisMetaSearchAnswer answer;
	g_autoptr(GError) error = NULL;
	AxisBooksAdd spec;
	gint64 book = 0;

	g_assert_true(axis_meta_find(fx->meta, "openlibrary", AXIS_META_KIND_BOOK, AXIS_META_ISBN_SCHEME,
		AXIS_TEST_BOOKS_PAPERBACK, WAIT, &answer, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(answer.titles->len, ==, 1);
	memset(&spec, 0, sizeof(spec));
	spec.title_id = ((const AxisMetaTitle *)g_ptr_array_index(answer.titles, 0))->id;
	spec.root_id = fx->books_root;
	spec.monitored = TRUE;
	axis_meta_search_answer_clear(&answer);
	axis_books_add(fx->books, &spec, "root", &book, &error);
	g_assert_no_error(error);
	return book;
}

AxisAcquireSearchReport
axis_test_sources_search(
	AxisTestSources *fx,
	gint64           book,
	const gchar     *cause
){
	AxisAcquireSearchReport report;
	g_autoptr(GError) error = NULL;

	memset(&report, 0, sizeof(report));
	axis_books_run_search(fx->books, book, cause, NULL, NULL, &report, &error);
	g_assert_no_error(error);
	return report;
}

GBytes *
axis_test_sources_epub(void)
{
	g_autoptr(GString) text = g_string_new(NULL);
	g_autofree gchar *chapter = NULL;
	GByteArray *epub;
	AxisTestEpubPart part;
	guint i;

	for (i = 0; i < 400; i++)
		g_string_append_printf(text, "<p>Line %u of a ledger that nobody at Saltmere ever kept.</p>", i);
	chapter = axis_test_epub_chapter(text->str);
	memset(&part, 0, sizeof(part));
	part.name = "OEBPS/one.xhtml";
	part.media_type = "application/xhtml+xml";
	part.spine = TRUE;
	part.data = chapter;
	epub = axis_test_epub_build("The Saltmere Ledger", NULL, &part, 1, NULL);
	return g_byte_array_free_to_bytes(epub);
}

gchar *
axis_test_sources_md5(GBytes *file)
{
	return g_compute_checksum_for_bytes(G_CHECKSUM_MD5, file);
}

gchar *
axis_test_sources_result(
	const gchar *title,
	const gchar *author,
	const gchar *ref,
	const gchar *format,
	gint64       size,
	const gchar *md5
){
	g_autofree gchar *sum = md5 != NULL ? g_strdup_printf(", \"md5\": \"%s\"", md5) : g_strdup("");

	return g_strdup_printf("{\"title\": \"%s\", \"author\": \"%s\", \"language\": \"English\", \"format\": \"%s\","
		" \"size\": %" G_GINT64_FORMAT ", \"id\": \"%s\"%s}", title, author, format, size, ref, sum);
}

static void
route_text(
	AxisTestSources *fx,
	const gchar     *path,
	const gchar     *text
){
	g_autoptr(GBytes) body = g_bytes_new(text, strlen(text));

	axis_test_plex_route_full(fx->site, path, 200, "application/json", body, NULL);
}

void
axis_test_sources_lists(
	AxisTestSources *fx,
	const gchar     *results
){
	g_autofree gchar *text = g_strdup_printf("{\"results\": [%s]}", results);

	route_text(fx, "/search.json", text);
}

void
axis_test_sources_gives(
	AxisTestSources *fx,
	const gchar     *ref,
	GBytes          *file,
	const gchar     *type
){
	g_autofree gchar *path = g_strdup_printf("/file/%s", ref);
	g_autofree gchar *at = g_strdup_printf("/files/%s", ref);
	g_autofree gchar *text = g_strdup_printf("{\"link\": \"%s?t=1\"}", at);

	route_text(fx, path, text);
	axis_test_plex_route_full(fx->site, at, 200, type, file, NULL);
}

gchar *
axis_test_sources_q(
	AxisTestSources *fx,
	const gchar     *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list args;

	va_start(args, format);
	sql = g_strdup_vprintf(format, args);
	va_end(args);
	return axis_test_db_query(fx->t->db, sql);
}

void
axis_test_sources_later(
	AxisTestSources *fx,
	gint64           seconds
){
	static const gchar *const columns[][2] = { { "book_source", "rest_until" }, { "book_source", "next_request_at" },
		{ "book_source_use", "used_at" }, { "book_source_release", "found_at" }, { "book_source_fetch", "finished_at" },
		{ "book_source_way", "ended_at" } };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(columns); i++) {
		g_autofree gchar *sql = g_strdup_printf("UPDATE %s SET %s = %s - %" G_GINT64_FORMAT " * interval '1 second'"
			" WHERE isfinite(%s)", columns[i][0], columns[i][1], columns[i][1], seconds, columns[i][1]);

		axis_test_db_exec(fx->t->db, sql);
	}
}

void
axis_test_sources_settle(AxisTestSources *fx)
{
	AxisAcquireFollowReport follow;
	g_autoptr(GError) error = NULL;
	gint64 client = 0;

	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(*) FROM book_source_fetch"
		" WHERE state IN ('queued', 'fetching')", "0", 30000));
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(*) FROM job WHERE kind = '" AXIS_BOOKS_FETCH_KIND "'"
		" AND state IN ('queued', 'running')", "0", 30000));
	g_assert_true(axis_downloads_builtin_client(fx->downloads, AXIS_BOOKS_DIRECT_KIND_NAME, &client, &error));
	g_assert_true(axis_downloads_poll_client(fx->downloads, client, NULL, NULL, &error));
	memset(&follow, 0, sizeof(follow));
	axis_books_run_follow(fx->books, &follow, &error);
	g_assert_no_error(error);
	axis_books_sources_tidy(fx->books, &error);
	g_assert_no_error(error);
}
