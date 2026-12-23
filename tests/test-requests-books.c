/*
 * test-requests-books.c - requests for books: asking for a work, its state
 * from the Books module's records, an approval that adds the book in its own
 * transaction, the books that always wait for an administrator, and the Books
 * module off or absent
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 7, tasks 9.20 to 9.22; the `requests`
 * specification.)  What a book has in common with a movie is in
 * tests/test-requests.c.  Each test has its own database; the books are made
 * up and written straight into the store, so no provider is asked for them.
 * The calendar's clock stands still, and a test of a book not out yet uses a
 * year that is far off.
 */

#include <glib.h>
#include <string.h>

#include "axis-test-books.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-plugin.h"
#include "axis-test-requests.h"
#include "core/axis-module-state.h"
#include "requests/axis-requests-private.h"
#include "web/axis-user-store.h"

AXIS_TEST_PLUGIN_MAIN;

typedef struct
{
	AxisTestRequests *r;
} Fixture;

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	fx->r = axis_test_requests_new();
	if (fx->r == NULL)
		return;
	axis_test_requests_declare(fx->r);
	axis_test_requests_ready(fx->r);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_test_requests_free(fx->r);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->r != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

#define Q(...) axis_test_requests_q(fx->r, __VA_ARGS__)
#define N(...) axis_test_requests_n(fx->r, __VA_ARGS__)

static gint64
ledger(Fixture *fx)
{
	return axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1931);
}

static gboolean
ask_full(
	Fixture          *fx,
	gint64            user,
	gint64            title,
	AxisRequestKind   kind,
	gboolean          portal,
	AxisRequestMade  *made,
	GError          **error
){
	AxisRequestAsk ask;

	memset(&ask, 0, sizeof(ask));
	ask.user_id = user;
	ask.title_id = title;
	ask.kind = kind;
	ask.portal = portal;
	return axis_requests_ask(fx->r->requests, &ask, made, error);
}

static gboolean
ask_book(
	Fixture          *fx,
	gint64            user,
	gint64            title,
	AxisRequestMade  *made,
	GError          **error
){
	return ask_full(fx, user, title, AXIS_REQUEST_BOOK, FALSE, made, error);
}

/* A request that is made, with the decision and the reason to wait it must
 * have; its public identifier. */
static gchar *
must_ask(
	Fixture             *fx,
	gint64               user,
	gint64               title,
	AxisRequestDecision  decision,
	const gchar         *wait_reason
){
	g_autoptr(GError) error = NULL;
	AxisRequestMade made;
	gchar *id;

	g_assert_true(ask_book(fx, user, title, &made, &error));
	g_assert_no_error(error);
	g_assert_cmpint(made.outcome, ==, AXIS_REQUEST_MADE);
	g_assert_cmpint(made.decision, ==, decision);
	g_assert_cmpstr(made.wait_reason, ==, wait_reason);
	id = g_strdup(made.public_id);
	axis_request_made_clear(&made);
	return id;
}

static AxisRequestOutcome
outcome_of(
	Fixture *fx,
	gint64   user,
	gint64   title
){
	g_autoptr(GError) error = NULL;
	AxisRequestMade made;
	AxisRequestOutcome outcome;

	g_assert_true(ask_book(fx, user, title, &made, &error));
	g_assert_no_error(error);
	outcome = made.outcome;
	axis_request_made_clear(&made);
	return outcome;
}

static void
must_refuse(
	Fixture           *fx,
	gint64             user,
	gint64             title,
	AxisRequestKind    kind,
	gboolean           portal,
	AxisRequestsError  code,
	const gchar       *words
){
	g_autoptr(GError) error = NULL;
	gint64 before = N("SELECT count(*) FROM request");
	AxisRequestMade made;

	g_assert_false(ask_full(fx, user, title, kind, portal, &made, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, code);
	if (words != NULL && strstr(error->message, words) == NULL)
		g_error("expected \"%s\" in \"%s\"", words, error->message);
	axis_request_made_clear(&made);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, before);
}

#define assert_text(expected, ...) G_STMT_START { \
	g_autofree gchar *text_ = Q(__VA_ARGS__); \
	g_assert_cmpstr(text_, ==, expected); \
} G_STMT_END

#define assert_decision(id, expected) \
	assert_text(expected, "SELECT decision FROM request WHERE public_id = '%s'", id)

static AxisRequestInfo *
info_of(
	Fixture     *fx,
	const gchar *public_id
){
	g_autoptr(GError) error = NULL;
	AxisRequestInfo *info = NULL;

	g_assert_true(axis_requests_get(fx->r->requests, public_id, 0, TRUE, &info, &error));
	g_assert_no_error(error);
	return info;
}

#define assert_words(id, expected) G_STMT_START { \
	g_autoptr(AxisRequestInfo) info_ = info_of(fx, id); \
	g_autofree gchar *words_ = axis_request_info_words(info_); \
	g_assert_cmpstr(words_, ==, expected); \
} G_STMT_END

static AxisRequestState
state_of(
	Fixture *fx,
	gint64   title
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GHashTable) states = NULL;
	g_autoptr(GError) error = NULL;
	const AxisRequestTitleState *state;

	g_array_append_val(ids, title);
	g_assert_true(axis_requests_title_states(fx->r->requests, ids, &states, &error));
	g_assert_no_error(error);
	state = g_hash_table_lookup(states, &title);
	g_assert_nonnull(state);
	g_assert_cmpint(state->kind, ==, AXIS_REQUEST_BOOK);
	return state->state;
}

static void
set_books(
	Fixture  *fx,
	gint64    user,
	gboolean  auto_books,
	gint      limit
){
	g_autoptr(GError) error = NULL;
	AxisRequestPerson person;

	memset(&person, 0, sizeof(person));
	person.id = user;
	person.movies_limit = -1;
	person.seasons_limit = -1;
	person.auto_books = auto_books;
	person.books_limit = limit;
	g_assert_true(axis_requests_set_person(fx->r->requests, &person, &error));
	g_assert_no_error(error);
}

/* An administrator's approval with the folder and the first profile. */
static void
approve(
	Fixture     *fx,
	const gchar *public_id
){
	g_autoptr(GError) error = NULL;
	gboolean added = FALSE;

	g_assert_true(axis_requests_approve(fx->r->requests, public_id, "root", axis_test_requests_books_folder(fx->r),
		fx->r->book_profile, &added, &error));
	g_assert_no_error(error);
	g_assert_true(added);
}

/* An approval that must be refused, and leaves everything as it was. */
static void
must_not_approve(
	Fixture           *fx,
	const gchar       *public_id,
	gint64             root_id,
	gint64             profile_id,
	AxisRequestsError  code,
	const gchar       *words
){
	g_autoptr(GError) error = NULL;
	gint64 books = N("SELECT count(*) FROM book");
	gint64 events = N("SELECT count(*) FROM book_event");

	g_assert_false(axis_requests_approve(fx->r->requests, public_id, "root", root_id, profile_id, NULL, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, code);
	if (strstr(error->message, words) == NULL)
		g_error("expected \"%s\" in \"%s\"", words, error->message);
	assert_decision(public_id, "waiting");
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, books);
	g_assert_cmpint(N("SELECT count(*) FROM book_event"), ==, events);
}

/* ── The model ──────────────────────────────────────────────────── */

/* Scenario: A book asked for and approved. */
static void
test_approved(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, NULL);
	g_autoptr(AxisRequestInfo) waiting = info_of(fx, id);
	g_autoptr(AxisRequestInfo) info = NULL;

	/* While it waits nothing is added and nothing is searched for. */
	g_assert_cmpint(waiting->kind, ==, AXIS_REQUEST_BOOK);
	g_assert_cmpstr(waiting->authors, ==, "Ann Example");
	g_assert_cmpint(waiting->state, ==, AXIS_REQUEST_STATE_REQUESTED);
	g_assert_cmpint(state_of(fx, title), ==, AXIS_REQUEST_STATE_REQUESTED);
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM job"), ==, 0);

	approve(fx, id);
	info = info_of(fx, id);
	g_assert_cmpint(info->state, ==, AXIS_REQUEST_STATE_APPROVED);
	g_assert_cmpint(info->book_id, >, 0);
	g_assert_cmpint(info->added_us, >, 0);
	g_assert_cmpint(info->root_id, ==, fx->r->books_root);
	g_assert_cmpint(info->profile_id, ==, fx->r->book_profile);
	assert_words(id, "Approved: Axis is looking for it");
	/* The Books module's own add, recorded as a request's. */
	assert_text("request|root|t", "SELECT added_how || '|' || added_by || '|' || CASE WHEN monitored THEN 't' ELSE 'f' END"
		" FROM book WHERE id = %" G_GINT64_FORMAT " AND title_id = %" G_GINT64_FORMAT " AND root_id = %" G_GINT64_FORMAT
		" AND profile_id = %" G_GINT64_FORMAT, info->book_id, title, fx->r->books_root, fx->r->book_profile);
	/* (Everyone who sees Books reads its history: who asked is not in it.) */
	assert_text("Added by a request that root approved.",
		"SELECT text FROM book_event WHERE kind = 'added' AND book_id = %" G_GINT64_FORMAT, info->book_id);
	/* Searched for as any book added is: by the scheduler. */
	g_assert_cmpint(N("SELECT count(*) FROM job"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM book WHERE next_search_at IS NULL AND last_search_at IS NULL"), ==, 1);
	/* There is nothing to try again. */
	{
		g_autoptr(GError) error = NULL;

		g_assert_false(axis_requests_try_again(fx->r->requests, id, "root", 0, 0, NULL, &error));
		g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_DECIDED);
	}
}

/* A title of another kind is refused both ways. */
static void
test_other_kind(Fixture *fx, gconstpointer data)
{
	gint64 book = ledger(fx);
	gint64 film = axis_test_requests_title(fx->r, AXIS_META_KIND_FILM, AXIS_TEST_REQUESTS_ORCHARD);

	must_refuse(fx, fx->r->robin, film, AXIS_REQUEST_BOOK, FALSE, AXIS_REQUESTS_ERROR_INVALID, "is not a book");
	must_refuse(fx, fx->r->robin, book, AXIS_REQUEST_MOVIE, FALSE, AXIS_REQUESTS_ERROR_INVALID, "is not a movie");
	must_refuse(fx, fx->r->robin, 987654321, AXIS_REQUEST_BOOK, FALSE, AXIS_REQUESTS_ERROR_NOT_FOUND, NULL);
	/* A work whose adult mark is not known is one that does not exist. */
	N("UPDATE meta_title SET adult = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", book);
	must_refuse(fx, fx->r->robin, book, AXIS_REQUEST_BOOK, FALSE, AXIS_REQUESTS_ERROR_NOT_FOUND, "no such title");
}

/* A second person follows; the database allows one open request. */
static void
test_followed(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, NULL);
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_cmpint(outcome_of(fx, fx->r->sam, title), ==, AXIS_REQUEST_FOLLOWED);
	g_assert_cmpint(outcome_of(fx, fx->r->sam, title), ==, AXIS_REQUEST_UNCHANGED);
	g_assert_cmpint(outcome_of(fx, fx->r->robin, title), ==, AXIS_REQUEST_UNCHANGED);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 1);
	g_assert_false(axis_db_pool_exec(fx->r->t->pool, "INSERT INTO request (public_id, title_id, kind, requested_name,"
		" created_at, counted_at) SELECT 'AAAAAAAAAAAAAAAAAAAAAA', title_id, 'book', 'sam', now(), now() FROM request", 0,
		NULL, &result, &error));
	g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION);

	/* Withdrawn by the first: the follower takes it over, counted theirs. */
	{
		AxisRequestQuota quota;
		gboolean handed = FALSE;

		g_clear_error(&error);
		g_assert_true(axis_requests_withdraw(fx->r->requests, id, fx->r->robin, &handed, &error));
		g_assert_no_error(error);
		g_assert_true(handed);
		g_assert_true(axis_requests_get_quota(fx->r->requests, fx->r->sam, &quota, &error));
		g_assert_cmpuint(quota.books.used, ==, 1);
		g_assert_true(axis_requests_get_quota(fx->r->requests, fx->r->robin, &quota, &error));
		g_assert_cmpuint(quota.books.used, ==, 0);
	}
}

/* Scenario: Beyond the limit; books are counted apart. */
static void
test_limit(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisRequestQuota quota;
	guint i;

	for (i = 0; i < 5; i++) {
		g_autofree gchar *name = g_strdup_printf("Made Up Volume %c", 'A' + i);
		g_autofree gchar *author = g_strdup_printf("Person %cson", 'A' + i);
		g_autofree gchar *id = must_ask(fx, fx->r->robin, axis_test_requests_book(fx->r, name, author, 1950 + (gint)i),
			AXIS_REQUEST_WAITING, NULL);
	}
	must_refuse(fx, fx->r->robin, ledger(fx), AXIS_REQUEST_BOOK, FALSE, AXIS_REQUESTS_ERROR_QUOTA,
		"no book request is left until Monday");
	g_assert_true(axis_requests_get_quota(fx->r->requests, fx->r->robin, &quota, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(quota.books.limit, ==, 5);
	g_assert_cmpuint(quota.books.left, ==, 0);
	g_assert_cmpuint(quota.movies.left, ==, 5);
	g_assert_cmpuint(quota.seasons.left, ==, 5);
	{
		g_autofree gchar *words = axis_request_quota_words(&quota, AXIS_REQUEST_BOOK);

		g_assert_cmpstr(words, ==, "0 of 5 left this week");
	}
	/* The installation's limit, and a person's own over it. */
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_BOOKS, "6", &error));
	g_free(must_ask(fx, fx->r->robin, axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960),
		AXIS_REQUEST_WAITING, NULL));
	set_books(fx, fx->r->sam, FALSE, 0);
	must_refuse(fx, fx->r->sam, axis_test_requests_book(fx->r, "Lantern Hours", "Cy Placeholder", 1961),
		AXIS_REQUEST_BOOK, FALSE, AXIS_REQUESTS_ERROR_QUOTA, "you cannot ask for books");
	/* Nor follow one. */
	must_refuse(fx, fx->r->sam, N("SELECT min(title_id) FROM request"), AXIS_REQUEST_BOOK, FALSE,
		AXIS_REQUESTS_ERROR_QUOTA, "you cannot ask for books");
	g_assert_cmpint(N("SELECT count(*) FROM request_follower"), ==, 0);
}

/* Q4: every way in which Books has a work. */
static void
test_available(Fixture *fx, gconstpointer data)
{
	gint64 filed = ledger(fx);
	gint64 handed = axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960);
	gint64 found = axis_test_requests_book(fx->r, "Lantern Hours", "Cy Placeholder", 1961);
	gint64 calibre = axis_test_requests_book(fx->r, "Copperfen Gate", "Di Mockname", 1962);
	gint64 book = axis_test_requests_add_book(fx->r, handed);

	axis_test_requests_book_file(fx->r, axis_test_requests_add_book(fx->r, filed));
	/* Handed over and taken by the library application. */
	N("INSERT INTO book_handover (book_id, root_id, volume_id, folder, folder_name, name, format, size_bytes, inode, sha256,"
		" state, handed_at, taken_at) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'books',"
		" 'books', 'b.epub', 'epub', 20000, 1, repeat('a', 64), 'taken', now(), now()) RETURNING id", book,
		fx->r->books_root, fx->r->volume_id);
	/* Found on disk by identification, managed by nobody. */
	N("WITH f AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation, last_seen_generation,"
		" changed_generation) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Cy Placeholder/Lantern Hours/l.epub',"
		" 'book', 20000, 1, 0, 1, 0, 77001, 1, false, false, false, 1, 1, 1) RETURNING id),"
		" i AS (INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, title_id) VALUES (%"
		G_GINT64_FORMAT ", '\\x01', 'file', 'Cy Placeholder/Lantern Hours/l.epub', 'linked', %" G_GINT64_FORMAT
		") RETURNING id)"
		" INSERT INTO library_identity_file (identity_id, file_id) SELECT i.id, f.id FROM i, f RETURNING file_id",
		fx->r->books_root, fx->r->volume_id, fx->r->books_root, found);
	/* In a Calibre library that Axis reads. */
	N("INSERT INTO book_calibre_book (root_id, path, from_opf, fingerprint, state, match_state, matched_how, title_id)"
		" VALUES (%" G_GINT64_FORMAT ", 'Di Mockname/Copperfen Gate (1)', true, repeat('f', 32), 'ok', 'matched', 'title', %"
		G_GINT64_FORMAT ") RETURNING id",
		fx->r->books_root, calibre);

	g_assert_cmpint(outcome_of(fx, fx->r->robin, filed), ==, AXIS_REQUEST_ALREADY_AVAILABLE);
	g_assert_cmpint(outcome_of(fx, fx->r->robin, handed), ==, AXIS_REQUEST_ALREADY_AVAILABLE);
	g_assert_cmpint(outcome_of(fx, fx->r->robin, found), ==, AXIS_REQUEST_ALREADY_AVAILABLE);
	g_assert_cmpint(outcome_of(fx, fx->r->robin, calibre), ==, AXIS_REQUEST_ALREADY_AVAILABLE);
	g_assert_cmpint(state_of(fx, filed), ==, AXIS_REQUEST_STATE_AVAILABLE);
	g_assert_cmpint(state_of(fx, handed), ==, AXIS_REQUEST_STATE_AVAILABLE);
	g_assert_cmpint(state_of(fx, found), ==, AXIS_REQUEST_STATE_AVAILABLE);
	g_assert_cmpint(state_of(fx, calibre), ==, AXIS_REQUEST_STATE_AVAILABLE);
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 0);
}

/* Q5: managed, no file, looked for: approved at once, as a movie is. */
static void
test_managed(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	gint64 book = axis_test_requests_add_book(fx->r, title);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_APPROVED, NULL);
	g_autoptr(AxisRequestInfo) info = info_of(fx, id);
	g_autoptr(GError) error = NULL;
	AxisRequestQuota quota;

	g_assert_cmpstr(info->approved_how, ==, "existing");
	g_assert_cmpint(info->book_id, ==, book);
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 1);
	assert_text("hand", "SELECT added_how FROM book");
	g_assert_true(axis_requests_get_quota(fx->r->requests, fx->r->robin, &quota, &error));
	g_assert_cmpuint(quota.books.used, ==, 1);
}

/* Q6.  Scenario: Stopped by an administrator. */
static void
test_stopped(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	gint64 book = axis_test_requests_add_book(fx->r, title);
	g_autofree gchar *id = NULL;

	N("UPDATE book SET monitored = false RETURNING id");
	axis_test_requests_set_book_defaults(fx->r);
	/* The person's switch does not undo an administrator's stop. */
	set_books(fx, fx->r->robin, TRUE, -1);
	id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, "not_monitored");
	assert_text("false", "SELECT monitored::text FROM book");
	{
		g_autoptr(AxisRequestInfo) info = info_of(fx, id);

		g_assert_true(info->stopped);
	}
	approve(fx, id);
	assert_text("true", "SELECT monitored::text FROM book");
	assert_text("Looked for again: root approved a request for it.",
		"SELECT text FROM book_event WHERE kind = 'changed' AND book_id = %" G_GINT64_FORMAT, book);
	assert_words(id, "Approved: Axis is looking for it");
	/* Stopped once more after the approval: not said to be looked for. */
	N("UPDATE book SET monitored = false RETURNING id");
	assert_words(id, "Approved: Axis is not looking for it at the moment");

	/* A book with no library folder is not looked for either: an approval
	 * gives it the one that was chosen. */
	{
		gint64 bare = axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960);
		gint64 second = axis_test_requests_add_book(fx->r, bare);
		g_autofree gchar *other = NULL;

		N("UPDATE book SET root_id = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", second);
		other = must_ask(fx, fx->r->robin, bare, AXIS_REQUEST_WAITING, "not_monitored");
		approve(fx, other);
		g_assert_cmpint(N("SELECT root_id FROM book WHERE id = %" G_GINT64_FORMAT, second), ==, fx->r->books_root);
	}
}

/* ── Its state ──────────────────────────────────────────────────── */

static void
test_states(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, NULL);
	gint64 download;
	gint64 book;
	gint64 grab;

	approve(fx, id);
	book = N("SELECT id FROM book");
	axis_test_requests_book_grab(fx->r, book, "failed");
	assert_words(id, "Failed: A download failed. Axis is looking again.");
	grab = axis_test_requests_book_grab(fx->r, book, NULL);
	assert_words(id, "Downloading");
	g_assert_cmpint(state_of(fx, title), ==, AXIS_REQUEST_STATE_DOWNLOADING);
	download = N("INSERT INTO download (client_name, client_ref, protocol, source, release_name, state, volume_id, rel_path,"
		" completed_at) VALUES ('A made-up client', 'made-up-1', 'usenet', 'file', 'Ann Example - Made Up [epub]', 'completed', %"
		G_GINT64_FORMAT ", 'downloads/made-up', now()) RETURNING id", fx->r->volume_id);
	N("UPDATE book_grab SET completed_at = now(), download_id = %" G_GINT64_FORMAT " WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", download, grab);
	assert_words(id, "Downloading");
	N("INSERT INTO import (module, owner_id, grab_id, download_id, title_label, source_path, state, reason, reason_text)"
		" VALUES ('books', %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'A made-up book',"
		" 'downloads/made-up', 'blocked', 'no_video', 'It is another book.') RETURNING id", book, grab, download);
	assert_words(id, "Failed: A download finished and needs the administrator.");
	N("DELETE FROM import RETURNING id");
	N("UPDATE book_grab SET closed_at = now(), close_reason = 'imported' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		grab);
	axis_test_requests_book_file(fx->r, book);
	assert_words(id, "Available: in the library");
	g_assert_cmpint(N("SELECT count(*) FROM information_schema.columns WHERE table_name = 'request' AND column_name ="
		" 'state'"), ==, 0);
}

/* A book not out yet, no nearer than the provider says. */
static void
test_not_out(Fixture *fx, gconstpointer data)
{
	gint64 year = axis_test_requests_book(fx->r, "Tides to Come", "Ann Example", 2099);
	gint64 month = axis_test_requests_book(fx->r, "Winter Hours", "Bo Sample", 2099);
	gint64 day = axis_test_requests_book(fx->r, "The Last Bell", "Cy Placeholder", 2099);
	g_autofree gchar *first = must_ask(fx, fx->r->robin, year, AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *second = must_ask(fx, fx->r->robin, month, AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *third = must_ask(fx, fx->r->robin, day, AXIS_REQUEST_WAITING, NULL);

	N("UPDATE meta_title SET date_precision = 'month' WHERE id = %" G_GINT64_FORMAT " RETURNING id", month);
	N("UPDATE meta_title SET date_precision = 'day' WHERE id = %" G_GINT64_FORMAT " RETURNING id", day);
	approve(fx, first);
	approve(fx, second);
	approve(fx, third);
	assert_words(first, "Approved: Axis looks for it when it is out, expected in 2099");
	assert_words(second, "Approved: Axis looks for it when it is out, expected in March 2099");
	assert_words(third, "Approved: Axis looks for it when it is out, expected on March 1, 2099");
}

/* A book removed from Books closes its request; and it can be asked for
 * again, but not approved without a person any more. */
static void
test_removed(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = NULL;
	g_autoptr(GError) error = NULL;

	axis_test_requests_set_book_defaults(fx->r);
	set_books(fx, fx->r->robin, TRUE, -1);
	id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_APPROVED, NULL);
	g_assert_true(axis_books_remove(fx->r->books, N("SELECT id FROM book"), "root", &error));
	g_assert_no_error(error);
	assert_decision(id, "removed");
	assert_words(id, "Removed from Axis");
	g_assert_cmpint(state_of(fx, title), ==, AXIS_REQUEST_STATE_CAN);
	g_free(must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, "removed_before"));
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 0);
}

/* ── One step ───────────────────────────────────────────────────── */

/* Q8 and Q9.  Scenarios: The folder went away; An import folder. */
static void
test_not_added(Fixture *fx, gconstpointer data)
{
	gint64 folder = axis_test_requests_books_folder(fx->r);
	gint64 ingest = axis_test_library_add_root(fx->r->t, fx->r->volume_id, fx->r->disk, "drop", AXIS_MEDIA_BOOKS);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, ledger(fx), AXIS_REQUEST_WAITING, NULL);

	must_not_approve(fx, id, 0, 0, AXIS_REQUESTS_ERROR_PLACEMENT, "a format profile");
	must_not_approve(fx, id, folder, 0, AXIS_REQUESTS_ERROR_PLACEMENT, "a format profile");
	must_not_approve(fx, id, fx->r->films_root, fx->r->book_profile, AXIS_REQUESTS_ERROR_INVALID, "not one for books");
	must_not_approve(fx, id, 987654321, fx->r->book_profile, AXIS_REQUESTS_ERROR_INVALID, "not a library folder for Books");
	must_not_approve(fx, id, folder, 987654321, AXIS_REQUESTS_ERROR_INVALID, "no such format profile");
	N("UPDATE library_root SET mode = 'import' WHERE id = %" G_GINT64_FORMAT " RETURNING id", ingest);
	must_not_approve(fx, id, ingest, fx->r->book_profile, AXIS_REQUESTS_ERROR_INVALID, "not a library folder for Books");
	N("UPDATE library_root SET mode = 'calibre' WHERE id = %" G_GINT64_FORMAT " RETURNING id", ingest);
	must_not_approve(fx, id, ingest, fx->r->book_profile, AXIS_REQUESTS_ERROR_INVALID, "not a library folder for Books");
	/* One it hands over from is a place for it. */
	N("UPDATE library_root SET mode = 'handover' WHERE id = %" G_GINT64_FORMAT " RETURNING id", ingest);
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_requests_approve(fx->r->requests, id, "root", ingest, fx->r->book_profile, NULL, &error));
		g_assert_no_error(error);
	}
}

/* The add and the decision commit together: a decision that cannot be
 * written takes the book with it. */
static void
test_one_step(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *id = must_ask(fx, fx->r->robin, ledger(fx), AXIS_REQUEST_WAITING, NULL);
	g_autoptr(GError) error = NULL;

	axis_test_db_exec(fx->r->t->db, "CREATE FUNCTION made_up_fault() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN"
		" IF NOT EXISTS (SELECT 1 FROM book) THEN RAISE EXCEPTION 'the book was not added before'; END IF;"
		" RAISE EXCEPTION 'a made-up fault'; END $$");
	axis_test_db_exec(fx->r->t->db, "CREATE TRIGGER made_up BEFORE UPDATE ON request FOR EACH ROW"
		" WHEN (NEW.decision = 'approved') EXECUTE FUNCTION made_up_fault()");
	g_assert_false(axis_requests_approve(fx->r->requests, id, "root", axis_test_requests_books_folder(fx->r),
		fx->r->book_profile, NULL, &error));
	g_assert_error(error, AXIS_DB_ERROR, AXIS_DB_ERROR_QUERY);
	g_assert_nonnull(strstr(error->message, "a made-up fault"));
	assert_decision(id, "waiting");
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 0);
	g_assert_cmpint(N("SELECT count(*) FROM book_event"), ==, 0);
	axis_test_db_exec(fx->r->t->db, "DROP TRIGGER made_up ON request");
	approve(fx, id);
	/* And the database holds that an approved one has its book. */
	g_clear_error(&error);
	g_assert_false(axis_db_pool_exec(fx->r->t->pool, "UPDATE request SET added_at = NULL", 0, NULL, NULL, &error));
	g_assert_nonnull(error);
}

typedef struct
{
	Fixture             *fx;
	const gchar         *public_id;
	gint64               user;
	gint64               title;
	gint                 what;	/* 0 approve, 1 decline, 2 ask */
	gint                *go;
	gboolean             ok;
	AxisRequestOutcome   outcome;
	AxisRequestDecision  decision;
	gchar               *wait_reason;
	GError              *error;
} Racer;

static gpointer
racer_main(gpointer data)
{
	Racer *racer = data;
	Fixture *fx = racer->fx;

	while (g_atomic_int_get(racer->go) == 0)
		g_thread_yield();
	if (racer->what == 0) {
		racer->ok = axis_requests_approve(fx->r->requests, racer->public_id, "root", fx->r->books_root,
			fx->r->book_profile, NULL, &racer->error);
	} else if (racer->what == 1) {
		racer->ok = axis_requests_decline(fx->r->requests, racer->public_id, "other", "Not now", FALSE, &racer->error);
	} else {
		AxisRequestMade made;

		racer->ok = ask_book(fx, racer->user, racer->title, &made, &racer->error);
		racer->outcome = made.outcome;
		racer->decision = made.decision;
		racer->wait_reason = g_strdup(made.wait_reason);
		axis_request_made_clear(&made);
	}
	return NULL;
}

/* As race() of tests/test-requests.c, which says why: the racers are let
 * write only when each waits for a lock. */
static void
race(
	Fixture *fx,
	Racer   *racers,
	guint    n
){
	GThread *threads[4];
	gint64 waiting = 0;
	gint go = 0;
	guint tries;
	guint i;

	g_assert_cmpuint(n, <=, G_N_ELEMENTS(threads));
	axis_test_db_exec(fx->r->t->db, "BEGIN");
	axis_test_db_exec(fx->r->t->db, "LOCK TABLE request, book IN SHARE MODE");
	for (i = 0; i < n; i++) {
		racers[i].fx = fx;
		racers[i].go = &go;
		threads[i] = g_thread_new("racer", racer_main, &racers[i]);
	}
	g_atomic_int_set(&go, 1);
	for (tries = 0; tries < 6000 && waiting < n; tries++) {
		waiting = N("SELECT count(*) FROM pg_locks WHERE NOT granted AND database = (SELECT oid FROM pg_database"
			" WHERE datname = current_database())");
		if (waiting < n)
			g_usleep(10 * 1000);
	}
	axis_test_db_exec(fx->r->t->db, "COMMIT");
	for (i = 0; i < n; i++)
		g_thread_join(threads[i]);
	g_assert_cmpint(waiting, ==, n);
}

/* Two decisions at the same moment, and two people who ask. */
static void
test_at_once(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = NULL;
	const GError *lost;
	Racer askers[2];
	Racer deciders[2];

	axis_test_requests_books_folder(fx->r);
	memset(askers, 0, sizeof(askers));
	askers[0].what = askers[1].what = 2;
	askers[0].title = askers[1].title = title;
	askers[0].user = fx->r->robin;
	askers[1].user = fx->r->sam;
	race(fx, askers, 2);
	g_assert_no_error(askers[0].error);
	g_assert_no_error(askers[1].error);
	g_assert_true((askers[0].outcome == AXIS_REQUEST_MADE && askers[1].outcome == AXIS_REQUEST_FOLLOWED) ||
		(askers[1].outcome == AXIS_REQUEST_MADE && askers[0].outcome == AXIS_REQUEST_FOLLOWED));
	g_assert_cmpint(N("SELECT count(*) FROM request"), ==, 1);

	id = Q("SELECT public_id FROM request");
	memset(deciders, 0, sizeof(deciders));
	deciders[0].public_id = deciders[1].public_id = id;
	deciders[1].what = 1;
	race(fx, deciders, 2);
	g_assert_cmpint(deciders[0].ok + deciders[1].ok, ==, 1);
	lost = deciders[0].ok ? deciders[1].error : deciders[0].error;
	g_assert_error(lost, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_DECIDED);
	assert_decision(id, deciders[0].ok ? "approved" : "declined");
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, deciders[0].ok ? 1 : 0);
	g_clear_error(&deciders[0].error);
	g_clear_error(&deciders[1].error);
}

static void
test_declined(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *again = NULL;
	g_autoptr(GPtrArray) closed = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_requests_decline(fx->r->requests, id, "root", "Not for us", FALSE, &error));
	g_assert_no_error(error);
	g_assert_cmpint(state_of(fx, title), ==, AXIS_REQUEST_STATE_DECLINED);
	again = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, NULL);
	assert_decision(id, "replaced");
	g_assert_true(axis_requests_decline(fx->r->requests, again, "root", "Still not", TRUE, &error));
	g_assert_no_error(error);
	assert_text("book", "SELECT kind FROM request_closed_title");
	must_refuse(fx, fx->r->sam, title, AXIS_REQUEST_BOOK, FALSE, AXIS_REQUESTS_ERROR_CLOSED, "closed");
	g_assert_cmpint(state_of(fx, title), ==, AXIS_REQUEST_STATE_CLOSED);
	g_assert_true(axis_requests_list_closed(fx->r->requests, &closed, &error));
	g_assert_cmpuint(closed->len, ==, 1);
	g_assert_true(axis_requests_set_title_closed(fx->r->requests, title, FALSE, "root", &error));
	g_free(must_ask(fx, fx->r->sam, title, AXIS_REQUEST_WAITING, NULL));
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 0);
}

/* Two records of a work merge: one open request is left, and the approved one
 * stays over the one that waits. */
static void
test_merge(Fixture *fx, gconstpointer data)
{
	gint64 going = ledger(fx);
	gint64 kept = axis_test_requests_book(fx->r, "Saltmere Ledger, The", "A. Example-Other", 1931);
	g_autofree gchar *waits = must_ask(fx, fx->r->sam, kept, AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *approved = must_ask(fx, fx->r->robin, going, AXIS_REQUEST_WAITING, NULL);

	approve(fx, approved);
	N("UPDATE meta_external_id SET title_id = %" G_GINT64_FORMAT " WHERE title_id = %" G_GINT64_FORMAT
		" RETURNING title_id", kept, going);
	N("DELETE FROM meta_title WHERE id = %" G_GINT64_FORMAT " RETURNING id", going);
	assert_decision(approved, "approved");
	assert_decision(waits, "replaced");
	g_assert_cmpint(N("SELECT count(*) FROM request WHERE title_id = %" G_GINT64_FORMAT, kept), ==, 2);
	g_assert_cmpint(N("SELECT count(*) FROM request_follower f JOIN request r ON r.id = f.request_id WHERE r.public_id ="
		" '%s' AND f.user_id = %" G_GINT64_FORMAT, approved, fx->r->sam), ==, 1);
	assert_words(approved, "Approved: Axis is looking for it");
}

/* A kind this version does not know fails the read, and is no movie. */
static void
test_unknown_kind(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *id = must_ask(fx, fx->r->robin, ledger(fx), AXIS_REQUEST_WAITING, NULL);
	g_autoptr(GPtrArray) all = NULL;
	g_autoptr(GError) error = NULL;
	AxisRequestKind kind = AXIS_REQUEST_SERIES;

	axis_test_db_exec(fx->r->t->db, "ALTER TABLE request DROP CONSTRAINT request_kind");
	N("UPDATE request SET kind = 'album' RETURNING id");
	g_assert_false(axis_requests_list_all(fx->r->requests, 50, &all, NULL, &error));
	g_assert_nonnull(strstr(error->message, "\"album\""));
	g_clear_error(&error);
	g_assert_false(axis_requests_approve(fx->r->requests, id, "root", 1, 1, NULL, &error));
	g_assert_nonnull(strstr(error->message, "\"album\""));
	g_clear_error(&error);
	g_assert_false(axis_requests_decline(fx->r->requests, id, "root", "No", FALSE, &error));
	assert_decision(id, "waiting");
	g_assert_false(axis_request_kind_from_name("album", &kind));
	g_assert_false(axis_request_kind_from_name(NULL, &kind));
	g_assert_cmpint(kind, ==, AXIS_REQUEST_SERIES);
}

/* ── Automatic approval ─────────────────────────────────────────── */

static void
test_auto(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = NULL;
	g_autoptr(AxisRequestInfo) info = NULL;

	set_books(fx, fx->r->robin, TRUE, -1);
	/* No defaults: it waits, as a movie does, also with one Books folder. */
	axis_test_requests_books_folder(fx->r);
	g_free(must_ask(fx, fx->r->robin, axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960),
		AXIS_REQUEST_WAITING, "no_defaults"));
	axis_test_requests_set_book_defaults(fx->r);
	id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_APPROVED, NULL);
	info = info_of(fx, id);
	g_assert_cmpstr(info->approved_how, ==, "auto");
	g_assert_cmpint(info->book_id, >, 0);
	assert_words(id, "Approved automatically: Axis is looking for it");
	assert_text("Added by a request that was approved automatically.", "SELECT text FROM book_event WHERE kind = 'added'");
	/* Nor is who asked, where nobody approved it. */
	assert_text("request|nobody|nobody", "SELECT b.added_how || '|' || coalesce(b.added_by, 'nobody') || '|' ||"
		" coalesce(e.by_user, 'nobody') FROM book b JOIN book_event e ON e.book_id = b.id AND e.kind = 'added'");
	/* The switch is each person's. */
	g_free(must_ask(fx, fx->r->sam, axis_test_requests_book(fx->r, "Lantern Hours", "Cy Placeholder", 1961),
		AXIS_REQUEST_WAITING, NULL));
	/* A default folder that became an import folder is no default. */
	N("UPDATE library_root SET mode = 'import' WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->r->books_root);
	g_free(must_ask(fx, fx->r->robin, axis_test_requests_book(fx->r, "Copperfen Gate", "Di Mockname", 1962),
		AXIS_REQUEST_WAITING, "defaults_gone"));
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 1);
	{
		g_autoptr(GError) error = NULL;
		AxisRequestDefaults defaults;

		g_assert_true(axis_requests_get_defaults(fx->r->requests, &defaults, &error));
		g_assert_true(defaults.books_profile_ok);
		g_assert_false(defaults.books_root_ok);
		g_assert_false(defaults.books_ok);
	}
}

/* Scenarios: An omnibus; and the other works that are odd by themselves. */
static void
test_waits_odd(Fixture *fx, gconstpointer data)
{
	gint64 omnibus = axis_test_requests_book(fx->r, "The Saltmere Omnibus", "Ann Example", 1970);
	gint64 part = axis_test_requests_book(fx->r, "Grey Harbor, Part One", "Bo Sample", 1960);
	gint64 nobody = axis_test_requests_book(fx->r, "Lantern Hours", NULL, 1961);
	g_autofree gchar *id = NULL;
	g_autoptr(AxisRequestInfo) info = NULL;

	axis_test_requests_set_book_defaults(fx->r);
	set_books(fx, fx->r->robin, TRUE, -1);
	N("UPDATE meta_title SET compilation = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", omnibus);
	N("UPDATE meta_title SET partial_book = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", part);
	id = must_ask(fx, fx->r->robin, omnibus, AXIS_REQUEST_WAITING, "compilation");
	g_free(must_ask(fx, fx->r->robin, part, AXIS_REQUEST_WAITING, "partial_book"));
	g_free(must_ask(fx, fx->r->robin, nobody, AXIS_REQUEST_WAITING, "unknown_author"));
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 0);
	info = info_of(fx, id);
	g_assert_true(info->compilation);
	/* An administrator can have it all the same. */
	approve(fx, id);
	g_assert_cmpint(N("SELECT count(*) FROM book WHERE title_id = %" G_GINT64_FORMAT, omnibus), ==, 1);
}

/* The works that @id's row names as like it, by label, ";" between them. */
static gchar *
alike_of(
	Fixture     *fx,
	const gchar *id
){
	g_autoptr(AxisRequestInfo) info = info_of(fx, id);
	GString *text = g_string_new(NULL);
	guint i;

	for (i = 0; info->alike != NULL && i < info->alike->len; i++)
		g_string_append_printf(text, "%s%s", i > 0 ? ";" : "",
			((const AxisBooksAlike *)g_ptr_array_index(info->alike, i))->label);
	return g_string_free(text, FALSE);
}

#define assert_alike(id, expected) G_STMT_START { \
	g_autofree gchar *alike_ = alike_of(fx, id); \
	g_assert_cmpstr(alike_, ==, expected); \
} G_STMT_END

/* Q12.  Scenarios: The same book twice; A translation listed as a work of its
 * own. */
static void
test_waits_same_book(Fixture *fx, gconstpointer data)
{
	gint64 managed = ledger(fx);
	gint64 twin = axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1932);
	gint64 namesake = axis_test_requests_book(fx->r, "The Saltmere Ledger", "Bo Sample", 1950);
	gint64 asked = axis_test_requests_book(fx->r, "Grey Harbor", "Cy Placeholder", 1960);
	gint64 asked_twin = axis_test_requests_book(fx->r, "Grey Harbor: A Novel", "Cy Placeholder", 1961);
	gint64 other = axis_test_requests_book(fx->r, "Winter Hours", "Cy Placeholder", 1962);
	gint64 translated = axis_test_requests_book(fx->r, "Le registre de Saltmere", "Ann Example", 1940);
	g_autofree gchar *first = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *translation = NULL;

	axis_test_requests_set_book_defaults(fx->r);
	set_books(fx, fx->r->robin, TRUE, 50);
	set_books(fx, fx->r->sam, TRUE, 50);
	first = must_ask(fx, fx->r->robin, managed, AXIS_REQUEST_APPROVED, NULL);
	/* A second record of the book that Books manages, whoever asks. */
	id = must_ask(fx, fx->r->sam, twin, AXIS_REQUEST_WAITING, "same_book");
	assert_alike(id, "The Saltmere Ledger by Ann Example");
	/* A book of the same title by another author is another book. */
	g_free(must_ask(fx, fx->r->robin, namesake, AXIS_REQUEST_APPROVED, NULL));
	/* One that only waits: the second is not approved past it. */
	set_books(fx, fx->r->sam, FALSE, 50);
	g_free(must_ask(fx, fx->r->sam, asked, AXIS_REQUEST_WAITING, NULL));
	g_free(must_ask(fx, fx->r->robin, asked_twin, AXIS_REQUEST_WAITING, "same_book"));
	/* Another book of that author. */
	g_free(must_ask(fx, fx->r->robin, other, AXIS_REQUEST_APPROVED, NULL));
	/* A translation: the title of an edition of the book in Books. */
	axis_test_requests_edition(fx->r, managed, "Le registre de Saltmere", "fr");
	translation = must_ask(fx, fx->r->robin, translated, AXIS_REQUEST_WAITING, "same_book");
	assert_alike(translation, "The Saltmere Ledger by Ann Example");
	/* Without the switch it waits as ever, and the row says the same. */
	{
		g_autofree gchar *plain = NULL;
		gint64 third = axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1933);

		plain = must_ask(fx, fx->r->sam, third, AXIS_REQUEST_WAITING, NULL);
		assert_alike(plain, "The Saltmere Ledger by Ann Example;The Saltmere Ledger by Ann Example");
	}
	/* In a list with books of several authors, each row names its own. */
	{
		g_autoptr(GPtrArray) all = NULL;
		g_autoptr(GError) error = NULL;
		guint seen = 0;
		guint i;

		g_free(must_ask(fx, fx->r->sam, axis_test_requests_book(fx->r, "The Saltmere Ledger", "Bo Sample", 1951),
			AXIS_REQUEST_WAITING, NULL));
		g_assert_true(axis_requests_list_all(fx->r->requests, 50, &all, NULL, &error));
		g_assert_no_error(error);
		for (i = 0; i < all->len; i++) {
			const AxisRequestInfo *info = g_ptr_array_index(all, i);

			if (info->decision != AXIS_REQUEST_WAITING || g_strcmp0(info->authors, "Bo Sample") != 0)
				continue;
			g_assert_cmpuint(info->alike->len, ==, 1);
			g_assert_cmpstr(((const AxisBooksAlike *)g_ptr_array_index(info->alike, 0))->label, ==,
				"The Saltmere Ledger by Bo Sample");
			seen++;
		}
		g_assert_cmpuint(seen, ==, 1);
	}
}

/* The same book as one that is had without being managed, or that a person
 * removed. */
static void
test_waits_had_or_removed(Fixture *fx, gconstpointer data)
{
	gint64 calibre = ledger(fx);
	gint64 twin = axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1932);
	gint64 gone = axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960);
	gint64 gone_twin = axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1961);
	g_autofree gchar *id = NULL;
	g_autoptr(AxisRequestInfo) info = NULL;
	g_autoptr(GError) error = NULL;

	axis_test_requests_set_book_defaults(fx->r);
	set_books(fx, fx->r->robin, TRUE, -1);
	N("INSERT INTO book_calibre_book (root_id, path, from_opf, fingerprint, state, match_state, matched_how, title_id)"
		" VALUES (%" G_GINT64_FORMAT ", 'Ann Example/The Saltmere Ledger (1)', true, repeat('f', 32), 'ok', 'matched', 'title', %"
		G_GINT64_FORMAT ") RETURNING id",
		fx->r->books_root, calibre);
	g_free(must_ask(fx, fx->r->robin, twin, AXIS_REQUEST_WAITING, "same_book"));
	g_assert_true(axis_books_remove(fx->r->books, axis_test_requests_add_book(fx->r, gone), "root", &error));
	g_assert_no_error(error);
	id = must_ask(fx, fx->r->robin, gone_twin, AXIS_REQUEST_WAITING, "same_book");
	info = info_of(fx, id);
	g_assert_cmpuint(info->alike->len, ==, 1);
	g_assert_true(((const AxisBooksAlike *)g_ptr_array_index(info->alike, 0))->removed);
}

/* Two automatic approvals at the same moment of two works that look like one
 * book: the second sees the first, whoever is second. */
static void
test_waits_at_once(Fixture *fx, gconstpointer data)
{
	Racer racers[2];
	guint waits;

	axis_test_requests_set_book_defaults(fx->r);
	set_books(fx, fx->r->robin, TRUE, -1);
	set_books(fx, fx->r->sam, TRUE, -1);
	memset(racers, 0, sizeof(racers));
	racers[0].what = racers[1].what = 2;
	racers[0].user = fx->r->robin;
	racers[1].user = fx->r->sam;
	racers[0].title = ledger(fx);
	racers[1].title = axis_test_requests_book(fx->r, "The Saltmere Ledger", "Ann Example", 1932);
	race(fx, racers, 2);
	g_assert_no_error(racers[0].error);
	g_assert_no_error(racers[1].error);
	waits = racers[0].decision == AXIS_REQUEST_WAITING ? 0 : 1;
	g_assert_cmpint(racers[waits].decision, ==, AXIS_REQUEST_WAITING);
	g_assert_cmpstr(racers[waits].wait_reason, ==, "same_book");
	g_assert_cmpint(racers[1 - waits].decision, ==, AXIS_REQUEST_APPROVED);
	g_assert_cmpint(N("SELECT count(*) FROM book"), ==, 1);
	g_free(racers[0].wait_reason);
	g_free(racers[1].wait_reason);
}

/* A plugin's approval does no more than the person's switch could. */
static void
test_waits_plugin(Fixture *fx, gconstpointer data)
{
	gint64 omnibus = axis_test_requests_book(fx->r, "The Saltmere Omnibus", "Ann Example", 1970);
	g_autoptr(GError) error = NULL;
	AxisTestPlugins plugins;

	axis_test_requests_set_book_defaults(fx->r);
	N("UPDATE meta_title SET compilation = true WHERE id = %" G_GINT64_FORMAT " RETURNING id", omnibus);
	g_assert_true(axis_settings_set(fx->r->settings, AXIS_REQUESTS_SETTING_PLUGINS_APPROVE, "true", &error));
	axis_test_plugins_attach(&plugins, fx->r->t->db, fx->r->t->pool, "request.decide=approve");
	g_free(must_ask(fx, fx->r->robin, omnibus, AXIS_REQUEST_WAITING, "compilation"));
	g_free(must_ask(fx, fx->r->robin, ledger(fx), AXIS_REQUEST_APPROVED, NULL));
	axis_test_plugins_detach(&plugins);
}

/* Q14: a work whose editions are in no language of the default profile. */
static void
test_language(Fixture *fx, gconstpointer data)
{
	gint64 french = axis_test_requests_book(fx->r, "Les heures grises", "Ann Example", 1940);
	gint64 english = axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960);
	g_autofree gchar *one = must_ask(fx, fx->r->robin, french, AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *two = must_ask(fx, fx->r->robin, english, AXIS_REQUEST_WAITING, NULL);

	axis_test_requests_edition(fx->r, french, "Les heures grises", "fre");
	axis_test_requests_edition(fx->r, english, "Grey Harbor", "eng");
	axis_test_requests_edition(fx->r, english, "Havre gris", "fr");
	axis_test_requests_set_book_defaults(fx->r);
	{
		g_autoptr(AxisRequestInfo) info = info_of(fx, one);

		/* The built-in profile takes any language. */
		g_assert_null(info->language);
	}
	N("UPDATE book_profile SET languages = ARRAY['en'] WHERE id = %" G_GINT64_FORMAT " RETURNING id", fx->r->book_profile);
	{
		g_autoptr(AxisRequestInfo) info = info_of(fx, one);
		g_autoptr(AxisRequestInfo) taken = info_of(fx, two);

		g_assert_cmpstr(info->language, ==, "French");
		g_assert_null(taken->language);
	}
}

/* ── The defaults and the switches ──────────────────────────────── */

static void
test_defaults(Fixture *fx, gconstpointer data)
{
	gint64 drop = axis_test_library_add_root(fx->r->t, fx->r->volume_id, fx->r->disk, "drop", AXIS_MEDIA_BOOKS);
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisUser) late = NULL;
	AxisRequestDefaults defaults;

	axis_test_requests_set_defaults(fx->r);
	axis_test_requests_set_book_defaults(fx->r);
	g_assert_true(axis_requests_get_defaults(fx->r->requests, &defaults, &error));
	g_assert_true(defaults.movies_ok && defaults.series_ok && defaults.books_ok);
	g_assert_cmpint(defaults.books_root, ==, fx->r->books_root);
	/* An import folder is refused, and nothing is changed. */
	N("UPDATE library_root SET mode = 'import' WHERE id = %" G_GINT64_FORMAT " RETURNING id", drop);
	defaults.books_root = drop;
	g_assert_false(axis_requests_set_defaults(fx->r->requests, &defaults, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_INVALID);
	g_clear_error(&error);
	/* A form without the books' fields leaves them as they are. */
	defaults.books_root = 0;
	defaults.books_profile = 0;
	defaults.keep_books = TRUE;
	defaults.series_root = 0;
	g_assert_true(axis_requests_set_defaults(fx->r->requests, &defaults, &error));
	g_assert_no_error(error);
	g_assert_true(axis_requests_get_defaults(fx->r->requests, &defaults, &error));
	g_assert_true(defaults.books_ok);
	g_assert_false(defaults.series_ok);
	/* So does a person's. */
	set_books(fx, fx->r->robin, TRUE, 7);
	{
		AxisRequestPerson person;

		memset(&person, 0, sizeof(person));
		person.id = fx->r->robin;
		person.movies_limit = 3;
		person.seasons_limit = -1;
		person.keep_books = TRUE;
		g_assert_true(axis_requests_set_person(fx->r->requests, &person, &error));
		g_assert_no_error(error);
	}
	assert_text("3|true|7", "SELECT request_movies_limit || '|' || request_auto_books || '|' || request_books_limit FROM"
		" app_user WHERE username = 'robin'");
	/* What a new account starts with. */
	g_assert_true(axis_requests_set_new_account_books(fx->r->requests, TRUE, &error));
	late = axis_user_store_create(fx->r->t->pool, "late", "$argon2id$not-a-password", AXIS_USER_ROLE_USER, &error);
	g_assert_no_error(error);
	assert_text("true|false", "SELECT request_auto_books || '|' || request_auto_movies FROM app_user WHERE username ="
		" 'late'");
}

/* ── The Books module off, or not there ─────────────────────────── */

/* The registry's modules with the Books module, which starts off. */
static AxisModuleRegistry *
with_registry(Fixture *fx)
{
	static AxisModuleInfo meta_stand_in;
	AxisModuleRegistry *registry = axis_module_registry_new();
	g_autoptr(GError) error = NULL;

	meta_stand_in.id = AXIS_META_MODULE_ID;
	meta_stand_in.name = "Metadata";
	g_assert_true(axis_module_registry_register(registry, &meta_stand_in, NULL, &error));
	axis_test_books_register_dependencies(registry);
	g_assert_true(axis_module_registry_register(registry, axis_books_get_module(), fx->r->books, &error));
	g_assert_no_error(error);
	axis_requests_set_registry(fx->r->requests, registry);
	return registry;
}

static guint
listed(
	Fixture  *fx,
	gint64    user,
	gboolean  portal
){
	g_autoptr(GPtrArray) requests = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(portal ? axis_requests_list_portal(fx->r->requests, user, 50, &requests, &error) :
		axis_requests_list_mine(fx->r->requests, user, 50, &requests, &error));
	g_assert_no_error(error);
	return requests->len;
}

/* Scenarios: The module is off; On again; Declined meanwhile. */
static void
test_off(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *other = must_ask(fx, fx->r->robin, axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample", 1960),
		AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *approved = must_ask(fx, fx->r->robin, axis_test_requests_book(fx->r, "Lantern Hours",
		"Cy Placeholder", 1961), AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *followed = NULL;
	g_autoptr(AxisModuleRegistry) registry = NULL;
	g_autoptr(GPtrArray) all = NULL;
	g_autoptr(AxisRequestInfo) info = NULL;
	g_autoptr(GError) error = NULL;

	approve(fx, approved);
	g_assert_cmpint(outcome_of(fx, fx->r->sam, title), ==, AXIS_REQUEST_FOLLOWED);
	registry = with_registry(fx);
	g_assert_false(axis_requests_kind_on(fx->r->requests, AXIS_REQUEST_BOOK));

	/* None is made, also for an administrator; nobody else is told. */
	must_refuse(fx, fx->r->robin, title, AXIS_REQUEST_BOOK, FALSE, AXIS_REQUESTS_ERROR_KIND_OFF,
		"books cannot be requested here");
	g_assert_cmpuint(listed(fx, fx->r->robin, FALSE), ==, 0);
	g_assert_cmpuint(listed(fx, fx->r->sam, FALSE), ==, 0);
	g_assert_false(axis_requests_get(fx->r->requests, id, fx->r->robin, FALSE, &info, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_false(axis_requests_withdraw(fx->r->requests, id, fx->r->robin, NULL, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_NOT_FOUND);
	g_clear_error(&error);
	g_assert_false(axis_requests_unfollow(fx->r->requests, id, fx->r->sam, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_NOT_FOUND);
	g_clear_error(&error);

	/* An administrator sees them as they are. */
	g_assert_true(axis_requests_list_all(fx->r->requests, 50, &all, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(all->len, ==, 3);
	g_assert_true(((const AxisRequestInfo *)g_ptr_array_index(all, 0))->kind_off);
	assert_words(id, "Requested: waits for approval");
	assert_words(approved, "Approved");
	/* An approval is refused and changes nothing; a decline is taken. */
	must_not_approve(fx, id, fx->r->books_root, fx->r->book_profile, AXIS_REQUESTS_ERROR_KIND_OFF, "switched off");
	g_assert_true(axis_requests_decline(fx->r->requests, other, "root", "Not for us", FALSE, &error));
	g_assert_no_error(error);
	assert_decision(other, "declined");

	/* On again: as before. */
	axis_requests_set_registry(fx->r->requests, NULL);
	g_assert_cmpuint(listed(fx, fx->r->robin, FALSE), ==, 3);
	g_assert_cmpuint(listed(fx, fx->r->sam, FALSE), ==, 1);
	approve(fx, id);

	/* An account that goes takes its requests with it while Books is off. */
	followed = must_ask(fx, fx->r->sam, axis_test_requests_book(fx->r, "Copperfen Gate", "Di Mockname", 1962),
		AXIS_REQUEST_WAITING, NULL);
	axis_requests_set_registry(fx->r->requests, registry);
	N("UPDATE app_user SET disabled = true WHERE username = 'sam' RETURNING id");
	g_assert_true(axis_requests_account_gone(fx->r->requests, fx->r->sam, &error));
	g_assert_no_error(error);
	assert_decision(followed, "withdrawn");
	axis_requests_set_registry(fx->r->requests, NULL);
}

/* A layer that was given no Books module. */
static void
test_absent(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, NULL);
	g_autofree gchar *approved = must_ask(fx, fx->r->robin, axis_test_requests_book(fx->r, "Grey Harbor", "Bo Sample",
		1960), AXIS_REQUEST_WAITING, NULL);
	g_autoptr(AxisRequests) without = axis_requests_new(fx->r->t->pool, fx->r->settings, fx->r->meta, fx->r->movies,
		fx->r->tv, NULL, NULL, NULL);
	g_autoptr(GPtrArray) all = NULL;
	g_autoptr(GError) error = NULL;
	AxisRequestMade made;
	AxisRequestAsk ask;
	guint i;

	approve(fx, approved);
	memset(&ask, 0, sizeof(ask));
	ask.user_id = fx->r->sam;
	ask.title_id = title;
	ask.kind = AXIS_REQUEST_BOOK;
	g_assert_false(axis_requests_ask(without, &ask, &made, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_KIND_OFF);
	axis_request_made_clear(&made);
	g_clear_error(&error);
	g_assert_true(axis_requests_list_all(without, 50, &all, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(all->len, ==, 2);
	/* Never "removed": what became of the book is not known here. */
	for (i = 0; i < all->len; i++) {
		const AxisRequestInfo *info = g_ptr_array_index(all, i);

		g_assert_cmpint(info->state, ==, info->decision == AXIS_REQUEST_WAITING ? AXIS_REQUEST_STATE_REQUESTED :
			AXIS_REQUEST_STATE_APPROVED);
	}
	g_assert_false(axis_requests_approve(without, id, "root", 1, 1, NULL, &error));
	g_assert_error(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_KIND_OFF);
	g_clear_error(&error);
	g_assert_true(axis_requests_decline(without, id, "root", "Not for us", FALSE, &error));
	g_assert_no_error(error);
}

/* ── The portal ─────────────────────────────────────────────────── */

/* The portal knows no books yet: none is asked for or listed there, and a
 * book's number is a number never given. */
static void
test_portal(Fixture *fx, gconstpointer data)
{
	gint64 title = ledger(fx);
	gint64 film = axis_test_requests_title(fx->r, AXIS_META_KIND_FILM, AXIS_TEST_REQUESTS_ORCHARD);
	g_autofree gchar *id = must_ask(fx, fx->r->robin, title, AXIS_REQUEST_WAITING, NULL);
	g_autoptr(GError) error = NULL;
	AxisRequestMade made;
	gint64 counted = 0;
	gint64 ceiling = 0;

	must_refuse(fx, fx->r->sam, title, AXIS_REQUEST_BOOK, TRUE, AXIS_REQUESTS_ERROR_INVALID, "a movie or a series");
	must_refuse(fx, fx->r->sam, title, AXIS_REQUEST_MOVIE, TRUE, AXIS_REQUESTS_ERROR_NOT_FOUND, "no such title");
	must_refuse(fx, fx->r->sam, title, AXIS_REQUEST_SERIES, TRUE, AXIS_REQUESTS_ERROR_NOT_FOUND, "no such title");
	g_assert_true(ask_full(fx, fx->r->robin, film, AXIS_REQUEST_MOVIE, TRUE, &made, &error));
	g_assert_no_error(error);
	axis_request_made_clear(&made);
	g_assert_cmpuint(listed(fx, fx->r->robin, FALSE), ==, 2);
	g_assert_cmpuint(listed(fx, fx->r->robin, TRUE), ==, 1);
	/* When the portal learns books, one counts one of its day. */
	N("UPDATE request SET via = 'portal' RETURNING id");
	g_assert_true(axis_requests_portal_today(fx->r->requests, &counted, &ceiling, &error));
	g_assert_no_error(error);
	g_assert_cmpint(counted, ==, 2);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/requests/book/approved", Fixture, NULL, test_approved);
	AXIS_TEST_ADD_DB_CASE("/requests/book/other-kind", Fixture, NULL, test_other_kind);
	AXIS_TEST_ADD_DB_CASE("/requests/book/followed", Fixture, NULL, test_followed);
	AXIS_TEST_ADD_DB_CASE("/requests/book/limit", Fixture, NULL, test_limit);
	AXIS_TEST_ADD_DB_CASE("/requests/book/available", Fixture, NULL, test_available);
	AXIS_TEST_ADD_DB_CASE("/requests/book/managed", Fixture, NULL, test_managed);
	AXIS_TEST_ADD_DB_CASE("/requests/book/stopped", Fixture, NULL, test_stopped);
	AXIS_TEST_ADD_DB_CASE("/requests/book/states", Fixture, NULL, test_states);
	AXIS_TEST_ADD_DB_CASE("/requests/book/not-out", Fixture, NULL, test_not_out);
	AXIS_TEST_ADD_DB_CASE("/requests/book/removed", Fixture, NULL, test_removed);
	AXIS_TEST_ADD_DB_CASE("/requests/book/not-added", Fixture, NULL, test_not_added);
	AXIS_TEST_ADD_DB_CASE("/requests/book/one-step", Fixture, NULL, test_one_step);
	AXIS_TEST_ADD_DB_CASE("/requests/book/at-once", Fixture, NULL, test_at_once);
	AXIS_TEST_ADD_DB_CASE("/requests/book/declined", Fixture, NULL, test_declined);
	AXIS_TEST_ADD_DB_CASE("/requests/book/merge", Fixture, NULL, test_merge);
	AXIS_TEST_ADD_DB_CASE("/requests/book/unknown-kind", Fixture, NULL, test_unknown_kind);
	AXIS_TEST_ADD_DB_CASE("/requests/book/auto", Fixture, NULL, test_auto);
	AXIS_TEST_ADD_DB_CASE("/requests/book/waits/odd", Fixture, NULL, test_waits_odd);
	AXIS_TEST_ADD_DB_CASE("/requests/book/waits/same-book", Fixture, NULL, test_waits_same_book);
	AXIS_TEST_ADD_DB_CASE("/requests/book/waits/had-or-removed", Fixture, NULL, test_waits_had_or_removed);
	AXIS_TEST_ADD_DB_CASE("/requests/book/waits/at-once", Fixture, NULL, test_waits_at_once);
	AXIS_TEST_ADD_DB_CASE("/requests/book/waits/plugin", Fixture, NULL, test_waits_plugin);
	AXIS_TEST_ADD_DB_CASE("/requests/book/language", Fixture, NULL, test_language);
	AXIS_TEST_ADD_DB_CASE("/requests/book/defaults", Fixture, NULL, test_defaults);
	AXIS_TEST_ADD_DB_CASE("/requests/book/off/switched-off", Fixture, NULL, test_off);
	AXIS_TEST_ADD_DB_CASE("/requests/book/off/absent", Fixture, NULL, test_absent);
	AXIS_TEST_ADD_DB_CASE("/requests/book/portal", Fixture, NULL, test_portal);

	return g_test_run();
}
