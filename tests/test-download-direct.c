/*
 * test-download-direct.c - the second built-in download client: a file
 * fetched from a direct source, checked, and left for its book's import
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Spec scenarios (downloaders): Fetched and checked; A checksum that
 * differs; A torrent client is not a direct client; The source is at fault;
 * A file that fails again and again; Axis is at fault.  And around them:
 * what a file must be, whose fault a failure is and how long the release
 * waits for it, a fetch that is removed, cut short or taken up again, a
 * source that is switched off or changed during one, the folder in the work
 * area, a file behind a redirect that its source's definition expects, and
 * that no other client gets a release of a direct source.  The
 * source is "Public Shelf" of tests/axis-test-sources.h, on loopback.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/resource.h>

#include "axis-test-case.h"
#include "axis-test-download.h"
#include "axis-test-jobs.h"
#include "axis-test-sources.h"
#include "core/axis-outbound.h"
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
 * completed for the book's import, which files it and leaves nothing.  @data:
 * the library folders have no downloads folder, and the disk of the folder that
 * the book is filed in serves.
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

	if (data != NULL) {
		g_assert_true(axis_storage_remove_root(fx->t->storage, fx->downloads_root, &error));
		g_assert_no_error(error);
	}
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
	assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source WHERE kind <> 'irc'", "none");
}

/* What a file must be: by its first bytes and its size, whatever it was
 * listed as and whatever type it is said to have.  Each is the release's
 * fault. */
static void
test_not_a_book(Fixture *fx, gconstpointer data)
{
	static const gchar other[] = "Nothing here begins as a book does, nor as a page.";
	static const struct
	{
		const gchar *type;
		const gchar *format;
		const gchar *words;
	} cases[] = {
		{ "application/epub+zip", "epub", "What Public Shelf gave does not begin as EPUB does." },
		{ "application/epub+zip", "mobi", "What Public Shelf gave does not begin as MOBI does." },
		{ "application/epub+zip", "epub", "What Public Shelf gave is too small to be a book" },
		{ "application/epub+zip", "epub", "The file the source gave is not the one it listed. It is" }
	};
	guint n = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) epub = axis_test_sources_epub();
	g_autoptr(GBytes) text = g_bytes_new_static(other, strlen(other));
	g_autoptr(GBytes) small = g_bytes_new_from_bytes(epub, 0, 9000);
	GBytes *file = n == 0 ? text : n == 2 ? small : epub;
	/* (A profile that takes a MOBI file, listed as one.) */
	gint64 book = shelf(fx, file, cases[n].type, cases[n].format, n == 3 ? 400000 : 40000, NULL);
	g_autofree gchar *message = NULL;

	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	message = axis_test_sources_q(fx, "SELECT message FROM book_source_fetch");
	if (message == NULL || !g_str_has_prefix(message, cases[n].words))
		g_error("case %u: expected \"%s\", got: %s", n, cases[n].words, message);
	assert_q(fx, "SELECT fault || ' ' || counted FROM book_source_fetch", "release false");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "1");
	assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source WHERE kind <> 'irc'", "none");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
}

/* The type that a file is said to have refuses nothing: its first bytes, and
 * the checksum that was stated, say that it is the right one. */
static void
test_type_ignored(Fixture *fx, gconstpointer data)
{
	static const gchar *const types[] = { "text/plain", "text/html", "image/png" };
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 book = shelf(fx, file, types[GPOINTER_TO_UINT(data)], "epub", 0, "");

	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT state FROM book_source_fetch", "fetched");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
}

/*
 * A page, or a message, in place of the file, by its first bytes or by its
 * type: what the definition says of such an answer first, then a browser
 * challenge, and else an answer that is not the source's, which counts
 * against the release but is not its fault yet.
 */
static void
test_page_in_place(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *type;
		const gchar *text;
		const gchar *fault;	/* and whether it counts */
		const gchar *rest;
		const gchar *words;
	} cases[] = {
		{ "text/html", "<html><body><h1>This domain has been seized</h1></body></html>", "source true", "not_itself",
		  "A page came in place of the file. 127.0.0.1:" },
		{ "application/octet-stream", "\xef\xbb\xbf\n <!DOCTYPE html><html><body>Please sign in.</body></html>",
		  "source true", "not_itself", "does not answer as Public Shelf does, and may be parked or seized." },
		{ "application/octet-stream", "{\"status\": \"for sale\"}", "source true", "not_itself", "A page came in place" },
		{ "application/atom+xml", "no markup at all", "source true", "not_itself", "A page came in place" },
		{ "application/json", "{\"error\": \"No downloads left today\"}", "source false", "quota",
		  "Public Shelf has no downloads left." },
		{ "text/plain", "{\"error\": \"No such file\"}", "release false", "none", "Public Shelf does not have the file." },
		{ "text/html", "<html><head><title>Just a moment...</title></head></html>", "source false", "challenge",
		  "answered with a browser challenge" }
	};
	guint n = GPOINTER_TO_UINT(data);
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, "  - {field: error, has: no downloads left, means: "
		"quota-spent}\n  - {field: error, is: no such file, means: file-unknown}\n");
	/* (Longer than the first look, with what it says at its end.) */
	g_autofree gchar *filler = g_strnfill(3000, ' ');
	g_autofree gchar *body = n == 4 ? g_strdup_printf("{\"note\": \"%s\", %s", filler, cases[n].text + 1) :
		g_strdup(cases[n].text);
	g_autoptr(GBytes) page = g_bytes_new(body, strlen(body));
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	g_autofree gchar *message = NULL;
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	axis_test_sources_gives(fx, "s1", page, cases[n].type);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	message = axis_test_sources_q(fx, "SELECT message FROM book_source_fetch");
	if (message == NULL || strstr(message, cases[n].words) == NULL)
		g_error("case %u: expected \"%s\", got: %s", n, cases[n].words, message);
	assert_q(fx, "SELECT fault || ' ' || counted FROM book_source_fetch", cases[n].fault);
	assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source WHERE kind <> 'irc'", cases[n].rest);
	assert_q(fx, "SELECT count(*) FROM book_blocklist", n == 5 ? "1" : "0");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
}

static void
assert_lacks(
	const gchar *text,
	const gchar *words
){
	if (text != NULL && strstr(text, words) != NULL)
		g_error("\"%s\" is in: %s", words, text);
}

static void
assert_has(
	const gchar *text,
	const gchar *words
){
	if (text == NULL || strstr(text, words) == NULL)
		g_error("\"%s\" is not in: %s", words, text != NULL ? text : "(nothing)");
}

/* The stand-in answers the first step for "s1" with @status and @text. */
static void
first_step(
	Fixture            *fx,
	guint               status,
	const gchar        *text,
	const gchar *const *headers
){
	g_autoptr(GBytes) body = g_bytes_new(text, strlen(text));

	axis_test_plex_route_full(fx->site, "/file/s1", status, status == 200 ? "application/json" : "text/plain", body,
		headers);
}

/*
 * A step that expects a redirect (its file comes from a file server of
 * another name): what is wrong with one is judged as any other wrong answer.
 * That it is followed, and what the file server gets, is
 * /books/sources/libgen-own-pages in tests/test-books-sources.c; that a
 * redirect which no step expects stays refused, /books/sources/another-host.
 */
static void
test_redirect(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		guint        status;
		const gchar *location;	/* nullable */
		const gchar *body;
		const gchar *fault;	/* and whether it counts */
		const gchar *rest;
		const gchar *words;
	} cases[] = {
		{ 307, NULL, "", "source true", "not_itself", "does not answer as Public Shelf does, and may be parked or seized." },
		/* An address that the source's own redirect gave and that cannot be used is
		 * its doing, and counts, whatever release is asked for. */
		{ 307, "http://files7.example.net/d/1.epub", "", "source true", "no_answer", "its answer gave an address of the file "
		  "that is not https" },
		/* No address of a home network is asked, whoever names it: and it is the
		 * place that the source sent Axis to, which is what the words say. */
		{ 307, "https://10.0.0.1/d/1.epub", "", "source true", "no_answer", "Public Shelf sent Axis to 10.0.0.1 for the file, "
		  "which could not be reached: 10.0.0.1 is not at a public address" },
		{ 200, NULL, "<html><head><title>Just a moment...</title></head></html>", "source false", "challenge",
		  "answered with a browser challenge" },
		{ 404, NULL, "no", "release false", "none", "Public Shelf does not have the file." },
		{ 500, NULL, "no", "source true", "no_answer", "Public Shelf answered 500." }
	};
	guint n = GPOINTER_TO_UINT(data);
	g_autofree gchar *plain = axis_test_sources_definition(fx->host, 20, NULL);
	g_auto(GStrv) parts = g_strsplit(plain, "  - address: link\n", 2);
	g_autofree gchar *text = g_strconcat(parts[0], "  - {address: link, redirect: file}\n  - {address: file, any-host: true}\n",
		parts[1], NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	const gchar *headers[] = { "Location", cases[n].location, NULL };
	g_autoptr(GBytes) body = g_bytes_new_static(cases[n].body, strlen(cases[n].body));
	g_autofree gchar *message = NULL;
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	first_step(fx, 200, "{\"link\": \"/get/s1\"}", NULL);
	axis_test_plex_route_full(fx->site, "/get/s1", cases[n].status, "text/html", body, cases[n].location != NULL ? headers :
		NULL);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	message = axis_test_sources_q(fx, "SELECT message FROM book_source_fetch");
	assert_has(message, cases[n].words);
	/* (A person cannot set the host that the source sent Axis to.) */
	if (n == 2)
		assert_lacks(message, "Set another host");
	assert_q(fx, "SELECT fault || ' ' || counted FROM book_source_fetch", cases[n].fault);
	assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source WHERE kind <> 'irc'", cases[n].rest);
	/* (The source's own doing is no release's fault.) */
	if (g_str_has_prefix(cases[n].fault, "source"))
		assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/get/s1"), ==, 1);
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
}

/* One that leads to the source's own host is not followed by the request
 * either: the file is asked for as any address that an answer gave. */
static void
test_redirect_own_host(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *plain = axis_test_sources_definition(fx->host, 20, NULL);
	g_auto(GStrv) parts = g_strsplit(plain, "  - address: link\n", 2);
	g_autofree gchar *text = g_strconcat(parts[0], "  - {address: link, redirect: file}\n  - address: file\n", parts[1], NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	const gchar *headers[] = { "Location", "../kept/s1.epub?t=1", NULL };
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autoptr(GBytes) nothing = g_bytes_new_static("", 0);
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	first_step(fx, 200, "{\"link\": \"/get/s1\"}", NULL);
	axis_test_plex_route_full(fx->site, "/get/s1", 302, "text/html", nothing, headers);
	axis_test_plex_route_full(fx->site, "/kept/s1.epub", 200, "application/epub+zip", file, NULL);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT state || ' ' || coalesce(message, '-') FROM book_source_fetch", "fetched -");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/get/s1"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/kept/s1.epub"), ==, 1);
}

/* A page on the way to the file that is larger than any page of a source's is
 * not the source's, and says nothing of the file's size. */
static void
test_step_too_large(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	g_autofree gchar *large = g_strnfill(5 * 1024 * 1024, ' ');
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	first_step(fx, 200, large, NULL);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT fault || ' ' || counted || ' ' || (message LIKE '%does not answer as Public Shelf does%') FROM"
		" book_source_fetch", "source true true");
	assert_q(fx, "SELECT rest_reason FROM book_source WHERE kind <> 'irc'", "not_itself");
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
	assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source WHERE kind <> 'irc'", "none");
}

/* The latest reasons that a release of a direct source was not taken for. */
static gchar *
reasons(Fixture *fx)
{
	return axis_test_sources_q(fx, "SELECT reasons::text FROM book_candidate WHERE protocol = 'direct' AND NOT accepted"
		" ORDER BY search_id DESC, id LIMIT 1");
}

/*
 * Spec (downloaders): The source is at fault.  A challenge in place of the
 * file, an answer that is not its own, one that fails or does not come.  The
 * source rests, the release is on no blocklist, and waits: a day when the
 * failure concerned its file, else an hour.
 */
static void
test_source_fault(Fixture *fx, gconstpointer data)
{
	static const gchar *const wait[] = { "Retry-After", "120", NULL };
	static const struct
	{
		guint        status;
		const gchar *body;
		const gchar *rest;
		gboolean     counted;
		const gchar *words;
	} cases[] = {
		{ 200, "<html><head><title>Just a moment...</title></head><body></body></html>", "challenge", FALSE,
		  "answered with a browser challenge, which Axis does not pass" },
		{ 200, "{\"sold\": true}", "not_itself", TRUE, "does not answer as Public Shelf does, and may be parked or seized" },
		{ 500, "no", "no_answer", TRUE, "Public Shelf answered 500" },
		{ 403, "no", "no_answer", TRUE, "Public Shelf answered 403" },
		{ 429, "", "asked", FALSE, "asked Axis to wait (it answered 429)" },
		{ 0, "", "no_answer", FALSE, "Public Shelf could not be reached" }
	};
	guint n = GPOINTER_TO_UINT(data);
	gint64 hold = cases[n].counted ? 86400 : 3600;
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	g_autofree gchar *message = NULL;
	g_autofree gchar *facts = NULL;
	g_autofree gchar *why = NULL;
	gint64 book = axis_test_sources_book(fx);

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	first_step(fx, cases[n].status > 0 ? cases[n].status : 200, cases[n].body, n == 4 ? wait : NULL);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	/* It is gone when the fetch asks it. */
	if (cases[n].status == 0)
		g_clear_pointer(&fx->site, axis_test_plex_free);
	axis_test_sources_start_queue(fx);
	axis_test_sources_settle(fx);
	message = axis_test_sources_q(fx, "SELECT fault || ': ' || message FROM book_source_fetch");
	if (message == NULL || strstr(message, cases[n].words) == NULL || !g_str_has_prefix(message, "source: "))
		g_error("case %u: expected \"%s\", got: %s", n, cases[n].words, message);
	assert_q(fx, "SELECT counted::text FROM book_source_fetch", cases[n].counted ? "true" : "false");
	/* The way's verdict is kept, with its source. */
	assert_q(fx, "SELECT s.name || ' ' || w.fault || ' ' || w.counted FROM book_source_way w JOIN book_source s"
		" ON s.id = w.source_id", cases[n].counted ? "Public Shelf source true" : "Public Shelf source false");
	assert_q(fx, "SELECT rest_reason FROM book_source WHERE kind <> 'irc'", cases[n].rest);
	assert_q(fx, "SELECT failure FROM download", "source");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
	assert_q(fx, "SELECT close_reason FROM book_grab", "failed");
	/* The events for plugins say so too. */
	facts = axis_test_sources_q(fx, "SELECT plugin_grab_facts('books', id, now(), true)->>'blocklist' FROM book_grab");
	g_assert_cmpstr(facts, ==, "false");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
	/* The release waits for the source, and then for itself. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "waiting");
	axis_test_db_exec(fx->t->db, "UPDATE book_source SET rest_until = now() - interval '1 second' WHERE kind <> 'irc'");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "waiting");
	why = reasons(fx);
	assert_has(why, cases[n].words);
	assert_has(why, "This release is not tried again before ");
	assert_q(fx, "SELECT count(*) FROM book_source_fetch", "1");
	if (cases[n].status == 0)
		return;
	/* (It is listed anew once what a search found is old.) */
	axis_test_sources_later(fx, hold - 120);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "waiting");
	axis_test_sources_later(fx, 180);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	assert_q(fx, "SELECT count(*) FROM book_source_fetch", "2");
}

/*
 * One file that its source cannot give takes nothing else out of service:
 * the next search takes the next best, and a person can still ask for the
 * first.
 */
static void
test_next_best(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autofree gchar *first = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	g_autofree gchar *second = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s2", "epub", 41000, NULL);
	g_autofree gchar *both = g_strconcat(first, ", ", second, NULL);
	g_autoptr(GError) error = NULL;
	AxisAcquireGrabResult grabbed;
	gint64 book = axis_test_sources_book(fx);
	gint64 candidate;

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, both);
	axis_test_sources_gives(fx, "s2", file, "application/epub+zip");
	first_step(fx, 500, "no", NULL);
	axis_test_sources_start_queue(fx);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT fields->>'ref' || ' ' || fault FROM book_source_fetch", "s1 source");
	/* The source rests: a person's grab is refused with its reason. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	candidate = number(fx, "SELECT c.id FROM book_candidate c JOIN book_source_release r ON r.id = c.release_id"
		" WHERE r.fields->>'ref' = 's1' ORDER BY c.id DESC LIMIT 1");
	g_assert_false(axis_books_grab_by_hand(fx->books, book, candidate, NULL, "root", NULL, &grabbed, &error));
	assert_has(error->message, "Public Shelf answered 500. It is not asked again before ");
	g_clear_error(&error);
	axis_test_db_exec(fx->t->db, "UPDATE book_source SET rest_until = now() - interval '1 second' WHERE kind <> 'irc'");
	if (GPOINTER_TO_UINT(data) == 1) {
		/* By hand: held by the source alone, and not by the failure. */
		g_assert_true(axis_books_grab_by_hand(fx->books, book, candidate, NULL, "root", NULL, &grabbed, &error));
		g_assert_no_error(error);
		axis_test_sources_settle(fx);
		g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 2);
		return;
	}
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT fields->>'ref' || ' ' || state FROM book_source_fetch ORDER BY id DESC LIMIT 1", "s2 fetched");
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 1);
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
}

/*
 * Spec (downloaders): A file that fails again and again.  A file that the
 * source fails to give is the source's fault twice, and the third time
 * within seven days the release's, whether bytes came or not, so that it is
 * not tried for ever.
 */
static void
test_third_failure(Fixture *fx, gconstpointer data)
{
	guint n = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autoptr(GBytes) part = g_bytes_new_from_bytes(file, 0, 12000);
	const gchar *headers[] = { "Content-Length", "999999", NULL };
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 20, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	g_autofree gchar *message = NULL;
	gint64 book = axis_test_sources_book(fx);
	guint i;

	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	if (n == 0) {
		first_step(fx, 200, "{\"link\": \"/files/s1\"}", NULL);
		axis_test_plex_route_full(fx->site, "/files/s1", 200, "application/epub+zip", part, headers);
	} else if (n == 1) {
		first_step(fx, 500, "no", NULL);
	} else {
		first_step(fx, 200, "{\"note\": \"this file has no link\"}", NULL);
	}
	axis_test_sources_start_queue(fx);
	/* One of eight days ago counts no more. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT fault || ' ' || counted FROM book_source_fetch", "source true");
	axis_test_sources_later(fx, 8 * 86400);
	for (i = 1; i <= 3; i++) {
		g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
		axis_test_sources_settle(fx);
		assert_q(fx, "SELECT fault || ' ' || counted FROM book_source_fetch ORDER BY id DESC LIMIT 1", i < 3 ? "source true" :
			"release false");
		assert_q(fx, "SELECT count(*) FROM book_blocklist", i < 3 ? "0" : "1");
		axis_test_sources_later(fx, 86400 + 60);
	}
	message = axis_test_sources_q(fx, "SELECT message FROM book_source_fetch ORDER BY id DESC LIMIT 1");
	assert_has(message, n == 0 ? "The answer of Public Shelf broke off" : n == 1 ? "Public Shelf answered 500." :
		"does not answer as Public Shelf does");
	assert_has(message, "This release has now failed 3 times at Public Shelf within a week, so Axis gives up on it.");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "exhausted");
}

/* A file larger than Axis lets this process write, for a disk that fails. */
static GBytes *
large_file(void)
{
	gsize n = 400000;
	guint8 *bytes = g_malloc(n);
	gsize i;

	for (i = 0; i < n; i++)
		bytes[i] = (guint8)(i * 7);
	memcpy(bytes, "PK\x03\x04", 4);
	return g_bytes_new_take(bytes, n);
}

/*
 * Spec (downloaders): Axis is at fault.  A disk that takes no file, an
 * outbound interface that is down: nothing is held against a release or a
 * source, however often it happens; no direct release is taken for an hour,
 * whichever it is, and a person's grab is not held.  A file that was fetched
 * since ends the wait.
 */
static void
test_here(Fixture *fx, gconstpointer data)
{
	gboolean disk = GPOINTER_TO_UINT(data) == 0;
	g_autoptr(GBytes) file = large_file();
	g_autofree gchar *text = axis_test_sources_definition(fx->host, 50, NULL);
	g_autofree gchar *why = NULL;
	g_autoptr(GString) all = g_string_new(NULL);
	g_autoptr(GError) error = NULL;
	AxisAcquireGrabResult grabbed;
	AxisOutboundTarget target;
	struct rlimit was;
	struct rlimit now;
	gint64 book = axis_test_sources_book(fx);
	gint64 candidate;
	guint i;

	for (i = 1; i <= 3; i++) {
		g_autofree gchar *ref = g_strdup_printf("s%u", i);
		g_autofree gchar *one = axis_test_sources_result("The Saltmere Ledger", "Ann Example", ref, "epub", 400000, NULL);

		g_string_append_printf(all, "%s%s", i > 1 ? ", " : "", one);
		axis_test_sources_gives(fx, ref, file, "application/epub+zip");
	}
	axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, all->str);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	g_assert_cmpint(getrlimit(RLIMIT_FSIZE, &was), ==, 0);
	if (disk) {
		signal(SIGXFSZ, SIG_IGN);
		now = was;
		now.rlim_cur = 200000;
		g_assert_cmpint(setrlimit(RLIMIT_FSIZE, &now), ==, 0);
	} else {
		g_assert_true(axis_outbound_target_parse("axisnone0", &target, NULL));
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
		axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	}
	axis_test_sources_start_queue(fx);
	axis_test_sources_settle(fx);
	setrlimit(RLIMIT_FSIZE, &was);
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	assert_q(fx, "SELECT fault || ' ' || counted FROM book_source_fetch", "here false");
	assert_q(fx, "SELECT failure FROM download", "source");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
	assert_q(fx, "SELECT count(*) FROM book_source_way", "0");
	assert_q(fx, "SELECT coalesce(rest_reason, 'none') FROM book_source WHERE kind <> 'irc'", "none");
	if (!disk)
		g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 0);
	/* Every release waits, not only the one that failed. */
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "waiting");
	assert_q(fx, "SELECT count(*) FILTER (WHERE reasons::text LIKE '%source_waits%') || ' ' || count(*) FILTER (WHERE"
		" reasons::text LIKE '%No file is fetched from a direct source before %') FROM book_candidate"
		" WHERE search_id = (SELECT max(id) FROM book_search) AND NOT accepted", "3 2");
	why = reasons(fx);
	assert_has(why, disk ? "The file could not be written to the disk Disk one" : "Nothing was sent to Public Shelf: the "
		"outbound interface axisnone0 does not exist.");
	axis_test_sources_later(fx, 3500);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "waiting");
	/* By hand, another of them: it is fetched, and that ends the wait. */
	candidate = number(fx, "SELECT c.id FROM book_candidate c JOIN book_source_release r ON r.id = c.release_id"
		" WHERE c.search_id = (SELECT max(id) FROM book_search) AND r.fields->>'ref' = 's3'");
	g_assert_true(axis_books_grab_by_hand(fx->books, book, candidate, NULL, "root", NULL, &grabbed, &error));
	g_assert_no_error(error);
	axis_test_sources_settle(fx);
	assert_q(fx, "SELECT fields->>'ref' || ' ' || state FROM book_source_fetch ORDER BY id DESC LIMIT 1", "s3 fetched");
	g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
	/* (The one that failed waits its own hour.) */
	assert_q(fx, "SELECT string_agg(r.fields->>'ref', ' ' ORDER BY r.id) FROM book_candidate c JOIN book_source_release r"
		" ON r.id = c.release_id WHERE c.search_id = (SELECT max(id) FROM book_search) AND c.reasons::text LIKE"
		" '%source_waits%'", "s1");
}

/* ── A source that changes during a fetch ───────────────────────── */

typedef struct
{
	Fixture *fx;
	gint64   source;
	guint    how;	/* 0 removed, 1 switched off, 2 another definition */
	GBytes  *file;
} Change;

static void
change_source(const Change *change)
{
	g_autoptr(GError) error = NULL;

	if (change->how == 0) {
		axis_books_sources_remove(change->fx->books, change->source, &error);
	} else if (change->how == 1) {
		axis_books_sources_set_enabled(change->fx->books, change->source, FALSE, NULL, "root", &error);
	} else {
		g_autofree gchar *text = axis_test_sources_definition(change->fx->host, 19, NULL);

		axis_test_sources_install(change->fx, text, TRUE);
	}
	g_assert_no_error(error);
}

/* Gives the file, and has the source changed before the first byte of it. */
static void
give_and_change(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	const Change *change = user_data;

	answer->status = 404;
	if (strcmp(request->path, "/files/s1") != 0)
		return;
	change_source(change);
	answer->status = 200;
	answer->content_type = g_strdup("application/epub+zip");
	answer->body = g_bytes_ref(change->file);
}

/*
 * Switched off, removed or given another definition while a fetch is in
 * hand: the fetch fails, for no fault of the release.  Between two steps
 * nothing more is asked; while the file comes, it gets no name.
 */
static void
test_changed_meanwhile(Fixture *fx, gconstpointer data)
{
	guint n = GPOINTER_TO_UINT(data);
	gboolean at_file = n >= 3;
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autofree gchar *base = axis_test_sources_definition(fx->host, 20, NULL);
	g_auto(GStrv) parts = g_strsplit(base, "  wait: 0\n", 2);
	g_autofree gchar *text = g_strconcat(parts[0], at_file ? "  wait: 0\n" : "  wait: 2\n", parts[1], NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	g_autofree gchar *message = NULL;
	Change change;
	gint64 book = axis_test_sources_book(fx);

	change.fx = fx;
	change.how = n % 3;
	change.file = file;
	change.source = axis_test_sources_install(fx, text, TRUE);
	axis_test_sources_lists(fx, result);
	first_step(fx, 200, "{\"link\": \"/files/s1\"}", NULL);
	if (at_file)
		axis_test_plex_set_handler(fx->site, give_and_change, &change);
	else
		axis_test_plex_route_full(fx->site, "/files/s1", 200, "application/epub+zip", file, NULL);
	g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "grabbed");
	axis_test_db_exec(fx->t->db, "UPDATE book_source SET next_request_at = NULL WHERE kind <> 'irc'");
	axis_test_sources_start_queue(fx);
	if (!at_file) {
		gint64 end = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;

		while (axis_test_plex_count(fx->site, "/file/s1") == 0 && g_get_monotonic_time() < end)
			g_usleep(10000);
		change_source(&change);
	}
	axis_test_sources_settle(fx);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/file/s1"), ==, 1);
	g_assert_cmpuint(axis_test_plex_count(fx->site, "/files/s1"), ==, at_file ? 1 : 0);
	message = axis_test_sources_q(fx, "SELECT state || ' ' || fault || ' ' || counted || ': ' || message FROM"
		" book_source_fetch");
	g_assert_cmpstr(message, ==, change.how < 2 ? "failed source false: Public Shelf was switched off or removed "
		"meanwhile." : "failed source false: Public Shelf was changed meanwhile: it has another host or another definition.");
	assert_q(fx, "SELECT count(*) FROM book_blocklist", "0");
	assert_q(fx, "SELECT failure FROM download", "source");
	g_assert_cmpuint(entries(fx, AXIS_VOLUME_WORK_DIR), ==, 0);
}

/* With storage read-only, or without any folder whose disk could take the file,
 * nothing is asked of the source, and nothing is held against the release or a
 * client.  (A book without a folder is not searched for: the folders go between
 * the search and a person's grab.) */
static void
test_no_place(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 book = shelf(fx, file, "application/epub+zip", "epub", 0, "");
	g_autoptr(GError) error = NULL;

	if (GPOINTER_TO_UINT(data) == 0) {
		AxisAcquireGrabResult result;
		gint64 candidate;

		g_assert_cmpstr(axis_test_sources_search(fx, book, "list").outcome, ==, "listed");
		candidate = number(fx, "SELECT id FROM book_candidate WHERE protocol = 'direct' ORDER BY id LIMIT 1");
		g_assert_true(axis_storage_remove_root(fx->t->storage, fx->downloads_root, &error));
		g_assert_no_error(error);
		g_assert_true(axis_storage_remove_root(fx->t->storage, fx->books_root, &error));
		g_assert_no_error(error);
		g_assert_false(axis_books_grab_by_hand(fx->books, book, candidate, NULL, "root", NULL, &result, &error));
		g_assert_nonnull(strstr(error->message, "the book's library folder is not online"));
	} else {
		g_autofree gchar *text = NULL;

		g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
		while (g_main_context_iteration(NULL, FALSE))
			;
		g_assert_no_error(error);
		g_assert_cmpstr(axis_test_sources_search(fx, book, "scheduled").outcome, ==, "indexer_error");
		text = axis_test_sources_q(fx, "SELECT outcome_text FROM book_search ORDER BY id DESC LIMIT 1");
		g_assert_nonnull(strstr(text, "Storage is read-only"));
	}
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
			"failed here: Axis stopped while it was fetching the file.");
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
	ADD_DB("/download/direct/fetched-checked/no-downloads-folder", test_fetched_checked, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/checksum-differs", test_checksum_differs, NULL);
	ADD_DB("/download/direct/not-a-book/text", test_not_a_book, NULL);
	ADD_DB("/download/direct/not-a-book/other-format", test_not_a_book, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/not-a-book/small", test_not_a_book, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/not-a-book/other-size", test_not_a_book, GUINT_TO_POINTER(3));
	ADD_DB("/download/direct/type-ignored/text", test_type_ignored, NULL);
	ADD_DB("/download/direct/type-ignored/page", test_type_ignored, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/type-ignored/picture", test_type_ignored, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/page-in-place/html", test_page_in_place, NULL);
	ADD_DB("/download/direct/page-in-place/html-bytes", test_page_in_place, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/page-in-place/json-bytes", test_page_in_place, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/page-in-place/xml-type", test_page_in_place, GUINT_TO_POINTER(3));
	ADD_DB("/download/direct/page-in-place/quota", test_page_in_place, GUINT_TO_POINTER(4));
	ADD_DB("/download/direct/page-in-place/unknown", test_page_in_place, GUINT_TO_POINTER(5));
	ADD_DB("/download/direct/page-in-place/challenge", test_page_in_place, GUINT_TO_POINTER(6));
	ADD_DB("/download/direct/redirect/own-host", test_redirect_own_host, NULL);
	ADD_DB("/download/direct/redirect/nowhere", test_redirect, NULL);
	ADD_DB("/download/direct/redirect/not-https", test_redirect, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/redirect/private-address", test_redirect, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/redirect/challenge", test_redirect, GUINT_TO_POINTER(3));
	ADD_DB("/download/direct/redirect/unknown-file", test_redirect, GUINT_TO_POINTER(4));
	ADD_DB("/download/direct/redirect/fails", test_redirect, GUINT_TO_POINTER(5));
	ADD_DB("/download/direct/too-large", test_too_large, NULL);
	ADD_DB("/download/direct/too-large/page", test_step_too_large, NULL);
	ADD_DB("/download/direct/unknown-file", test_unknown_file, NULL);
	ADD_DB("/download/direct/source-fault/challenge", test_source_fault, NULL);
	ADD_DB("/download/direct/source-fault/not-itself", test_source_fault, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/source-fault/fails", test_source_fault, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/source-fault/forbids", test_source_fault, GUINT_TO_POINTER(3));
	ADD_DB("/download/direct/source-fault/asks-to-wait", test_source_fault, GUINT_TO_POINTER(4));
	ADD_DB("/download/direct/source-fault/no-answer", test_source_fault, GUINT_TO_POINTER(5));
	ADD_DB("/download/direct/next-best", test_next_best, NULL);
	ADD_DB("/download/direct/next-best/by-hand", test_next_best, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/third-failure/breaks-off", test_third_failure, NULL);
	ADD_DB("/download/direct/third-failure/fails", test_third_failure, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/third-failure/no-link", test_third_failure, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/here/disk", test_here, NULL);
	ADD_DB("/download/direct/here/interface", test_here, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/changed-meanwhile/removed", test_changed_meanwhile, NULL);
	ADD_DB("/download/direct/changed-meanwhile/off", test_changed_meanwhile, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/changed-meanwhile/definition", test_changed_meanwhile, GUINT_TO_POINTER(2));
	ADD_DB("/download/direct/changed-meanwhile/file/removed", test_changed_meanwhile, GUINT_TO_POINTER(3));
	ADD_DB("/download/direct/changed-meanwhile/file/off", test_changed_meanwhile, GUINT_TO_POINTER(4));
	ADD_DB("/download/direct/changed-meanwhile/file/definition", test_changed_meanwhile, GUINT_TO_POINTER(5));
	ADD_DB("/download/direct/no-place/folder", test_no_place, NULL);
	ADD_DB("/download/direct/no-place/read-only", test_no_place, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/removed/waiting", test_removed, NULL);
	ADD_DB("/download/direct/removed/fetched", test_removed, GUINT_TO_POINTER(1));
	ADD_DB("/download/direct/cut-short/again", test_cut_short, NULL);
	ADD_DB("/download/direct/cut-short/no-job", test_cut_short, GUINT_TO_POINTER(1));
	ADD_DB("/acquire/clients/direct-not-torrent", test_not_torrent, NULL);

	return g_test_run();
}
