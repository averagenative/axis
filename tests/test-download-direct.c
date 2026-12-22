/*
 * test-download-direct.c - the second built-in download client: a file
 * fetched from a direct source, checked, and left for its book's import
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (downloaders): Fetched and checked; A checksum that
 * differs; A torrent client is not a direct client.  And around them: what
 * a file must be, whose fault a failure is, a fetch that is removed, cut
 * short or taken up again, the folder in the work area, and that no other
 * client gets a release of a direct source.  The source is "Public Shelf"
 * of tests/axis-test-sources.h, on loopback.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-download.h"
#include "axis-test-jobs.h"
#include "axis-test-sources.h"
#include "import/axis-book-file.h"
#include "storage/axis-volume-write.h"

typedef AxisTestSources Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	axis_test_sources_setup(fx);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_sources_teardown(fx);
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

#define ADD_DB(path, func, data) AXIS_TEST_ADD_DB_CASE(path, Fixture, data, func)

static void
assert_q(
	Fixture     *fx,
	const gchar *sql,
	const gchar *expected
){
	g_autofree gchar *got = axis_test_db_query(fx->t->db, sql);

	if (g_strcmp0(got, expected) != 0)
		g_error("%s\n  gave: %s\n  expected: %s", sql, got != NULL ? got : "(null)", expected != NULL ? expected : "(null)");
}

/* The entries under @rel on the disk. */
static guint
entries(
	Fixture     *fx,
	const gchar *rel
){
	g_autofree gchar *path = g_build_filename(fx->disk, rel, NULL);
	g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
	guint n = 0;

	while (dir != NULL && g_dir_read_name(dir) != NULL)
		n++;
	return n;
}

/* The shelf lists "The Saltmere Ledger" as @format of @size (0: the file's)
 * with @md5 ("" for the file's own, NULL for none), and gives @file as
 * @type; the source is on. */
static gint64
shelf(
	Fixture     *fx,
	GBytes      *file,
	const gchar *type,
	const gchar *format,
	gint64       size,
	const gchar *md5
){
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autofree gchar *own = axis_test_sources_md5(file);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", format,
		size > 0 ? size : (gint64)g_bytes_get_size(file), md5 != NULL && md5[0] == '\0' ? own : md5);
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	axis_test_sources_gives(fx, "s1", file, type);
	return book;
}

static gint64
number(
	Fixture     *fx,
	const gchar *sql
){
	g_autofree gchar *text = axis_test_db_query(fx->t->db, sql);

	return text != NULL ? g_ascii_strtoll(text, NULL, 10) : -1;
}

/*
 * Spec (downloaders): Fetched and checked.  The release is grabbed and sent
 * to the built-in client, recorded before the fetch; the file is written in
 * the work area, gets its name when its checks pass, and the download is
 * completed for the book's import, which files it and leaves nothing.
 */
static void
test_fetched_checked(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 0, "");
	g_autofree gchar *folder = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *at = NULL;
	g_autofree gchar *got = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisBookFacts) facts = NULL;
	AxisImportReport report;
	gsize length = 0;
	gint64 import;

	/* Recorded before anything is fetched: no job runs yet. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	assert_q(fx, "SELECT protocol || ' ' || source || ' ' || state || ' ' || client_name || ' ' || module || ' ' ||"
		" (client_ref = (SELECT id::text FROM book_source_fetch)) FROM download",
		"direct address queued Direct sources books true");
	assert_q(fx, "SELECT protocol || ' ' || indexer || ' ' || quality FROM book_grab", "direct Public Shelf epub");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/files/s1"), ==, 0);

	axis_test_sources_start_queue(fx);
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT state || ' ' || folder || ' ' || format || ' ' || (done_bytes = size_bytes) FROM book_source_fetch",
		"fetched true epub true");
	assert_q(fx, "SELECT state FROM download", "completed");
	folder = axis_test_sources_q(fx, "SELECT rel_path FROM download");
	g_assert_true(g_str_has_prefix(folder, AXIS_VOLUME_WORK_DIR "/" AXIS_VOLUME_DIRECT_PREFIX));
	g_assert_cmpuint(entries(fx, folder), ==, 1);
	path = g_build_filename(fx->disk, folder, "The Saltmere Ledger - Ann Example.epub", NULL);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/files/s1"), ==, 1);

	/* The import: moved, not copied, though import.take_files says nothing
	 * of it; and its folder goes. */
	import = number(fx, "SELECT id FROM import WHERE module = 'books' AND state = 'waiting' AND protocol = 'direct'");
	g_assert_cmpint(import, >, 0);
	memset(&report, 0, sizeof(report));
	axis_import_run(fx->import, import, NULL, &report, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(report.state, ==, "imported");
	filed = g_build_filename(fx->disk, "books", "Ann Example", "The Saltmere Ledger",
		"The Saltmere Ledger - Ann Example.epub", NULL);
	g_assert_true(g_file_get_contents(filed, &got, &length, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(length, ==, g_bytes_get_size(file));
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	/* Nothing is asked of a client about it. */
	assert_q(fx, "SELECT state || ' ' || coalesce(client_removal, 'none') FROM import", "imported none");
	assert_q(fx, "SELECT state FROM download", "imported");
	axis_test_sources_settle(fx);
	at = g_build_filename(fx->disk, folder, NULL);
	g_assert_false(g_file_test(at, G_FILE_TEST_EXISTS));
	assert_q(fx, "SELECT folder::text FROM book_source_fetch", "false");
	g_assert_true(axis_books_get(fx->books, book, &facts, &error));
	g_assert_cmpint(axis_book_derive(facts, NULL), ==, AXIS_BOOK_IN_LIBRARY);
}

/*
 * Spec (downloaders): A checksum that differs.  The file is not the one that
 * was listed: it is removed, the download fails with the reason, and the
 * release is put on the blocklist.
 */
static void
test_checksum_differs(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 0, "00000000000000000000000000000001");

	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	/* (Failed, and then removed from the built-in client by the follow-up.) */
	assert_q(fx, "SELECT message || ' ' || failure FROM download", "The file the source gave is not the one it listed. "
		"other");
	assert_q(fx, "SELECT state || ' ' || fault FROM book_source_fetch", "failed release");
	assert_q(fx, "SELECT count(*) FROM book_blocklist WHERE reason = 'failed' AND release_name LIKE 'Ann Example - The "
		"Saltmere Ledger%[publicshelf 00000000]'", "1");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
	/* The next search does not take it again; the source is asked as ever. */
	axis_test_db_exec(fx->t->db, "UPDATE book_source_use SET used_at = now() - interval '1 hour'");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "exhausted");
	assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source", "none");
}

/* What a file must be: by its type, its first bytes and its size, whatever
 * it was listed as.  Each is the release's fault. */
static void
test_not_a_book(Fixture *fx, gconstpointer data)
{
	static const gchar page[] = "<html><body>Please sign in to download this file.</body></html>";
	static const struct
	{
		const gchar *type;
		const gchar *format;
		const gchar *words;
	} cases[] = {
		{ "text/html", "epub", "What Public Shelf gave does not begin as EPUB does." },
		{ "application/octet-stream", "epub", "What Public Shelf gave does not begin as EPUB does." },
		{ "application/epub+zip", "mobi", "What Public Shelf gave does not begin as MOBI does." },
		{ "image/png", "epub", "What Public Shelf gave does not begin as EPUB does." },
		{ "application/epub+zip", "epub", "What Public Shelf gave is too small to be a book" },
		{ "application/epub+zip", "epub", "The file the source gave is not the one it listed. It is" }
	};
	guint n = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) epub = axis_test_sources_epub();
	g_autoptr(GBytes) html = g_bytes_new_static(page, strlen(page));
	g_autoptr(GBytes) small = g_bytes_new_from_bytes(epub, 0, 9000);
	GBytes *file = n < 2 ? html : n == 4 ? small : epub;
	/* (A profile that takes a MOBI file, listed as one.) */
	gint64 book = shelf(fx, file, cases[n].type, cases[n].format, n == 5 ? 400000 : 40000, NULL);
	g_autofree gchar *message = NULL;

	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	message = axis_test_sources_q(fx, "SELECT message FROM book_source_fetch");
	if (message == NULL || !g_str_has_prefix(message, cases[n].words))
		g_error("case %u: expected \"%s\", got: %s", n, cases[n].words, message);
	assert_q(fx, "SELECT fault FROM book_source_fetch", "release");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "1");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
}

/* One larger than the format profile takes is not fetched to its end. */
static void
test_too_large(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 12000, NULL);

	axis_test_db_exec(fx->t->db, "UPDATE book_profile SET max_bytes = 20000");
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT fault || ': ' || message FROM book_source_fetch",
		"release: The file is larger than the format profile takes.");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
}

/* A file the source does not have (its definition says what a 404 means). */
static void
test_unknown_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "gone", "epub", 40000, NULL);
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT fault || ': ' || message FROM book_source_fetch", "release: Public Shelf does not have the file.");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "1");
	assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source", "none");
}

/*
 * What is the source's fault: a challenge in place of the file, an answer
 * that is not its own, one that fails or does not come.  The source rests,
 * the release is on no blocklist, and waits.
 */
static void
test_source_fault(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *rest;
		const gchar *words;
	} cases[] = {
		{ "challenge", "answered with a browser challenge, which Axis does not pass" },
		{ "not_itself", "does not answer as Public Shelf does, and may be parked or seized" },
		{ "no_answer", "Public Shelf answered 500" },
		{ "no_answer", "Public Shelf could not be reached" }
	};
	static const gchar challenge[] = "<html><head><title>Just a moment...</title></head><body></body></html>";
	guint n = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autoptr(GBytes) page = g_bytes_new_static(challenge, strlen(challenge));
	g_autoptr(GBytes) other = g_bytes_new_static("{\"sold\": true}", 14);
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 0, "");
	g_autofree gchar *message = NULL;
	g_autofree gchar *facts = NULL;

	if (n == 0)
		axis_test_plex_clear_routes(fx->site);
	switch (n) {
	case 0: {
		g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);

		axis_test_sources_lists(fx, result);
		axis_test_sources_gives(fx, "s1", page, "text/html");
		break;
	}
	case 1:
		axis_test_plex_clear_routes(fx->site);
		{
			g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000,
				NULL);

			axis_test_sources_lists(fx, result);
			axis_test_plex_route_full(fx->site, "/file/s1", 200, "application/json", other, NULL);
		}
		break;
	case 2:
		axis_test_plex_clear_routes(fx->site);
		{
			g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000,
				NULL);

			axis_test_sources_lists(fx, result);
			axis_test_plex_route_full(fx->site, "/file/s1", 500, "text/plain", other, NULL);
		}
		break;
	default:
		break;
	}
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	/* It is gone when the fetch asks it. */
	if (n == 3)
		g_clear_pointer(&fx->site, axis_test_plex_free);
	axis_test_sources_start_queue(fx);
	axis_test_sources_settle(fx);
	message = axis_test_sources_q(fx, "SELECT fault || ': ' || message FROM book_source_fetch");
	if (message == NULL || strstr(message, cases[n].words) == NULL || !g_str_has_prefix(message, "source: "))
		g_error("case %u: expected \"%s\", got: %s", n, cases[n].words, message);
	assert_q(fx, "SELECT rest_reason FROM book_source", cases[n].rest);
	assert_q(fx, "SELECT failure FROM download", "source");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
	assert_q(fx, "SELECT close_reason FROM book_grab", "failed");
	/* The events for plugins say so too. */
	facts = axis_test_sources_q(fx, "SELECT plugin_grab_facts('books', id, now(), true)->>'blocklist' FROM book_grab");
	g_assert_cmpstr(facts, ==, "false");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
	/* The release waits for the source. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "waiting");
	assert_q(fx, "SELECT count(*) FROM book_source_fetch", "1");
}

/* A file that breaks off is the source's fault twice, and then the
 * release's, so that it is not tried for ever. */
static void
test_breaks_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autoptr(GBytes) part = g_bytes_new_from_bytes(file, 0, 12000);
	const gchar *headers[] = { "Content-Length", "999999", NULL };
	guint i;
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 0, "");

	axis_test_plex_clear_routes(fx->site);
	{
		g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
		g_autoptr(GBytes) link = g_bytes_new_static("{\"link\": \"/files/s1\"}", 21);

		axis_test_sources_lists(fx, result);
		axis_test_plex_route_full(fx->site, "/file/s1", 200, "application/json", link, NULL);
		axis_test_plex_route_full(fx->site, "/files/s1", 200, "application/epub+zip", part, headers);
	}
	axis_test_sources_start_queue(fx);
	for (i = 1; i <= 3; i++) {
		g_autofree gchar *fault = NULL;

		axis_test_db_exec(fx->t->db, "UPDATE book_source SET rest_until = now() - interval '1 second'"
			" WHERE rest_until IS NOT NULL");
		g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
		axis_test_sources_settle(fx);
		fault = axis_test_sources_q(fx, "SELECT fault FROM book_source_fetch ORDER BY id DESC LIMIT 1");
		g_assert_cmpstr(fault, ==, i < 3 ? "source" : "release");
		assert_q(fx, "SELECT count(*) FROM book_blocklist", i < 3 ? "0" : "1");
	}
}

/* Without a downloads folder, or with storage read-only, nothing is asked of
 * the source, and nothing is held against the release or a client. */
static void
test_no_place(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 0, "");
	g_autofree gchar *text = NULL;
	g_autoptr(GError) error = NULL;

	if (GPOINTER_TO_UINT(data) == 0) {
		g_assert_true(axis_storage_remove_root(fx->t->storage, fx->downloads_root, &error));
	} else {
		g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
		while (g_main_context_iteration(NULL, FALSE))
			;
	}
	g_assert_no_error(error);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "indexer_error");
	text = axis_test_sources_q(fx, "SELECT outcome_text FROM book_search ORDER BY id DESC LIMIT 1");
	g_assert_nonnull(strstr(text, GPOINTER_TO_UINT(data) == 0 ? "There is no downloads folder" : "Storage is read-only"));
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
	assert_q(fx, "SELECT count(*) FROM book_source_fetch", "0");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 0);
}

/* Removed while it waits or once it was fetched: its job ends, its folder
 * goes, and the book is wanted again. */
static void
test_removed(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 0, "");
	gboolean fetched = GPOINTER_TO_UINT(data) == 1;
	g_autoptr(GError) error = NULL;
	gint64 download;

	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	if (fetched) {
		axis_test_sources_start_queue(fx);
		axis_test_sources_settle(fx);
		g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 1);
	}
	download = number(fx, "SELECT id FROM download");
	g_assert_true(axis_downloads_remove(fx->downloads, download, TRUE, &error));
	g_assert_no_error(error);
	assert_q(fx, "SELECT state FROM download", "removed");
	assert_q(fx, "SELECT count(*) FROM job WHERE kind = 'books.fetch' AND state IN ('queued', 'running')", "0");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
	assert_q(fx, "SELECT folder::text FROM book_source_fetch", "false");
	if (!fetched)
		assert_q(fx, "SELECT state FROM book_source_fetch", "removed");
	/* There is nothing more to remove. */
	g_assert_false(axis_downloads_remove(fx->downloads, download, TRUE, &error));
}

/* A run that a killed daemon left: the job is taken up again from the start,
 * over what it had written; a fetch whose job is gone fails, saying so. */
static void
test_cut_short(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 0, "");
	g_autofree gchar *folder = NULL;
	g_autofree gchar *left = NULL;

	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	if (GPOINTER_TO_UINT(data) == 1) {
		axis_test_db_exec(fx->t->db, "UPDATE book_source_fetch SET state = 'fetching'");
		axis_test_db_exec(fx->t->db, "DELETE FROM job WHERE kind = 'books.fetch'");
		{
			g_autoptr(GError) error = NULL;
			gint64 client = number(fx, "SELECT client_id FROM download");

			/* As the tracking does. */
			g_assert_true(axis_downloads_poll_client(fx->downloads, client, NULL, NULL, &error));
		}
		axis_test_sources_settle(fx);
		assert_q(fx, "SELECT state || ' ' || fault || ': ' || message FROM book_source_fetch",
			"failed source: Axis stopped while it was fetching the file.");
		assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
		return;
	}
	folder = axis_test_sources_q(fx, "SELECT '" AXIS_VOLUME_WORK_DIR "/direct-' || id FROM book_source_fetch");
	left = g_build_filename(fx->disk, folder, NULL);
	g_assert_cmpint(g_mkdir_with_parents(left, 0700), ==, 0);
	{
		g_autofree gchar *partial = g_build_filename(left, ".axis-partial-77", NULL);

		g_assert_true(g_file_set_contents(partial, "half a book", -1, NULL));
	}
	axis_test_db_exec(fx->t->db, "UPDATE book_source_fetch SET state = 'fetching', folder = true");
	axis_test_sources_start_queue(fx);
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT state FROM book_source_fetch", "fetched");
	g_assert_cmpuint(entries(fx, folder), ==, 1);
}

/*
 * Spec (downloaders): A torrent client is not a direct client.  With the
 * built-in client there and a direct source on, a torrent has no client;
 * with a torrent client and no direct source, a release of one has none.
 */
static void
test_not_torrent(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) clients = NULL;
	g_autoptr(GError) error = NULL;
	AxisDownloadRequest request;
	gint64 client = 0;
	guint count = 99;
	gint64 book = axis_test_sources_book(fx);
	gint64 id = 0;

	g_assert_true(axis_downloads_builtin_client(fx->downloads, AXIS_BOOKS_DIRECT_KIND_NAME, &client, &error));
	g_assert_cmpint(client, >, 0);
	/* Not a configured client. */
	g_assert_true(axis_downloads_count_clients(fx->downloads, &count, &error));
	g_assert_cmpuint(count, ==, 0);
	g_assert_true(axis_downloads_list_clients(fx->downloads, &clients, &error));
	g_assert_cmpuint(clients->len, ==, 0);
	/* The built-in client alone is nothing to search for: no source is on. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "manual").outcome, ==, "no_client");
	/* Nothing but its own protocol goes to it, and its own nowhere else. */
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_TORRENT;
	request.magnet = "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567";
	request.release_name = "Ann Example - The Saltmere Ledger (epub)";
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_NO_CLIENT);
	g_clear_error(&error);
	memset(&request, 0, sizeof(request));
	request.protocol = AXIS_DOWNLOAD_DIRECT;
	request.release_name = "Ann Example - The Saltmere Ledger (epub)";
	request.address = "https://shelf.example.org/files/s1";
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&error);
	request.address = "book-41";
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_nonnull(strstr(error->message, "its search has expired"));
	g_clear_error(&error);
	request.protocol = AXIS_DOWNLOAD_USENET;
	g_assert_false(axis_downloads_add(fx->downloads, &request, &id, &error));
	g_assert_error(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_INVALID);
	g_clear_error(&error);

	/* A torrent client set up, a direct source's release found before the
	 * source was switched off: no client takes it. */
	{
		g_autoptr(GBytes) file = axis_test_sources_epub();
		g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
		g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
		g_autofree gchar *base = NULL;
		AxisTestDownloadFake *fake = axis_test_download_fake_new(AXIS_TEST_DOWNLOAD_PASSWORD);
		AxisDownloadClientSpec spec;
		AxisAcquireGrabResult grabbed;
		gint64 source = axis_test_sources_install(fx, text, TRUE);

		base = axis_test_download_fake_base(fake);
		memset(&spec, 0, sizeof(spec));
		spec.name = "Torrents";
		spec.kind = "fixture";
		spec.address = base;
		spec.enabled = TRUE;
		spec.secret = AXIS_TEST_DOWNLOAD_PASSWORD;
		g_assert_true(axis_downloads_save_client(fx->downloads, 0, &spec, NULL, &error));
		g_assert_no_error(error);
		axis_test_sources_lists(fx, result);
		g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
		g_assert_true(axis_books_sources_set_enabled(fx->books, source, FALSE, NULL, "root", &error));
		g_assert_false(axis_books_grab_by_hand(fx->books, book, number(fx, "SELECT id FROM book_candidate"), NULL, "root",
			NULL, &grabbed, &error));
		g_assert_nonnull(strstr(error->message, "Public Shelf is switched off"));
		g_assert_cmpuint(axis_test_download_fake_count(fake, "add", NULL), ==, 0);
		assert_q(fx, "SELECT count(*) FROM download WHERE state <> 'failed'", "0");
		axis_test_download_fake_free(fake);
	}
}

/* The preferred kind of source breaks a tie, and nothing more. */
static void
test_names(void)
{
	AxisDownloadProtocol protocol;

	g_assert_cmpstr(axis_download_protocol_to_string(AXIS_DOWNLOAD_DIRECT), ==, "direct");
	g_assert_cmpstr(axis_download_protocol_label(AXIS_DOWNLOAD_DIRECT), ==, "Direct");
	g_assert_true(axis_download_protocol_from_string("direct", &protocol));
	g_assert_cmpint(protocol, ==, AXIS_DOWNLOAD_DIRECT);
	g_assert_true(axis_download_protocol_is_builtin(AXIS_DOWNLOAD_DIRECT));
	g_assert_true(axis_download_protocol_is_builtin(AXIS_DOWNLOAD_YOUTUBE));
	g_assert_false(axis_download_protocol_is_builtin(AXIS_DOWNLOAD_USENET));
	g_assert_false(axis_download_protocol_is_builtin(AXIS_DOWNLOAD_TORRENT));
	g_assert_true(axis_download_direct_ref_valid("book-12"));
	g_assert_false(axis_download_direct_ref_valid("book 12"));
	g_assert_false(axis_download_direct_ref_valid("https://shelf.example.org/"));
	g_assert_false(axis_download_direct_ref_valid(""));
	g_assert_false(axis_download_direct_ref_valid(NULL));
	g_assert_true(axis_volume_write_direct_name_valid("direct-1"));
	g_assert_false(axis_volume_write_direct_name_valid("direct-01"));
	g_assert_false(axis_volume_write_direct_name_valid("direct-"));
	g_assert_false(axis_volume_write_direct_name_valid("direct-1/x"));
}

/* The first bytes: an EPUB is known by its archive alone, whatever its first
 * entry is; the import looks inside. */
static void
test_first_bytes(void)
{
	g_autoptr(GBytes) epub = axis_test_sources_epub();
	guint8 mobi[80];
	gsize length = 0;
	const guint8 *bytes = g_bytes_get_data(epub, &length);

	g_assert_cmpint(axis_book_file_first_bytes(bytes, 1024, AXIS_BOOK_FORMAT_NONE), ==, AXIS_BOOK_FORMAT_EPUB);
	g_assert_cmpint(axis_book_file_first_bytes(bytes, 1024, AXIS_BOOK_FORMAT_KEPUB), ==, AXIS_BOOK_FORMAT_KEPUB);
	g_assert_cmpint(axis_book_file_first_bytes(bytes, 1024, AXIS_BOOK_FORMAT_PDF), ==, AXIS_BOOK_FORMAT_NONE);
	g_assert_cmpint(axis_book_file_first_bytes((const guint8 *)"PK\x03\x04.....chapter.xhtml", 22, AXIS_BOOK_FORMAT_EPUB), ==,
		AXIS_BOOK_FORMAT_EPUB);
	g_assert_cmpint(axis_book_file_first_bytes((const guint8 *)"PK", 2, AXIS_BOOK_FORMAT_EPUB), ==, AXIS_BOOK_FORMAT_NONE);
	memset(mobi, 0, sizeof(mobi));
	memcpy(mobi + 60, "BOOKMOBI", 8);
	g_assert_cmpint(axis_book_file_first_bytes(mobi, sizeof(mobi), AXIS_BOOK_FORMAT_AZW3), ==, AXIS_BOOK_FORMAT_AZW3);
	g_assert_cmpint(axis_book_file_first_bytes(mobi, sizeof(mobi), AXIS_BOOK_FORMAT_NONE), ==, AXIS_BOOK_FORMAT_MOBI);
	g_assert_cmpint(axis_book_file_first_bytes(mobi, 66, AXIS_BOOK_FORMAT_NONE), ==, AXIS_BOOK_FORMAT_NONE);
	g_assert_cmpint(axis_book_file_first_bytes((const guint8 *)"\n\n%PDF-1.7", 10, AXIS_BOOK_FORMAT_NONE), ==,
		AXIS_BOOK_FORMAT_PDF);
	g_assert_cmpint(axis_book_file_first_bytes((const guint8 *)"<html>", 6, AXIS_BOOK_FORMAT_NONE), ==,
		AXIS_BOOK_FORMAT_NONE);
	g_assert_cmpint(axis_book_file_first_bytes((const guint8 *)"", 0, AXIS_BOOK_FORMAT_NONE), ==, AXIS_BOOK_FORMAT_NONE);
}

AXIS_TEST_SOURCES_MAIN

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/download/direct/names", test_names);
	g_test_add_func("/book-file/download-first-bytes", test_first_bytes);
	ADD_DB("/download/direct/fetched-checked", test_fetched_checked, NULL);
	ADD_DB("/download/direct/checksum-differs", test_checksum_differs, NULL);
	ADD_DB("/download/direct/not-a-book/page", test_not_a_book, NULL);
	ADD_DB("/download/direct/not-a-book/page-as-file", test_not_a_book, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/not-a-book/other-format", test_not_a_book, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/not-a-book/type", test_not_a_book, GUINT_TO_POINTER(3));
	ADD_DB("/download/direct/not-a-book/small", test_not_a_book, GUINT_TO_POINTER(4));
	ADD_DB("/download/direct/not-a-book/other-size", test_not_a_book, GUINT_TO_POINTER(5));
	ADD_DB("/download/direct/too-large", test_too_large, NULL);
	ADD_DB("/download/direct/unknown-file", test_unknown_file, NULL);
	ADD_DB("/download/direct/source-fault/challenge", test_source_fault, NULL);
	ADD_DB("/download/direct/source-fault/not-itself", test_source_fault, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/source-fault/fails", test_source_fault, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/source-fault/no-answer", test_source_fault, GUINT_TO_POINTER(3));
	ADD_DB("/download/direct/breaks-off", test_breaks_off, NULL);
	ADD_DB("/download/direct/no-place/folder", test_no_place, NULL);
	ADD_DB("/download/direct/no-place/read-only", test_no_place, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/removed/waiting", test_removed, NULL);
	ADD_DB("/download/direct/removed/fetched", test_removed, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/cut-short/again", test_cut_short, NULL);
	ADD_DB("/download/direct/cut-short/no-job", test_cut_short, GUINT_TO_POINTER(1));
	ADD_DB("/acquire/clients/direct-not-torrent", test_not_torrent, NULL);

	return g_test_run();
}
