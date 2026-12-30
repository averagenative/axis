/*
 * test-books-irc.c - the IRC source of Books: its visits, its searches and
 * the lists that it keeps, what is left when no visit runs, and its files
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, tasks 11.15 to 11.37, 11.42 and 11.46.)  The network is a
 * stand-in on loopback (axis-test-irc.h), which keeps every line that Axis
 * sent with its time, so that a test says what was not sent.  Every wait of a
 * visit is shortened by a tuning, and what is counted in hours and days in the
 * database is made older; nothing here sleeps for a wait's sake, and nothing
 * reaches a network.  Titles, authors and nicknames are made up.
 */

#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/resource.h>

#include "axis-test-case.h"
#include "axis-test-epub.h"
#include "axis-version.h"
#include "axis-test-irc.h"
#include "axis-test-jobs.h"
#include "axis-test-sources.h"
#include "core/axis-outbound.h"
#include "core/axis-outbound-connect.h"
#include "jobs/axis-job-lifecycle.h"
#include "modules/books/axis-books-irc.h"
#include "storage/axis-volume-write.h"

AXIS_TEST_SOURCES_MAIN

#define NICK     "saltmere_reader"
#define QUESTION "The Saltmere Ledger Example"
#define ASKS     "PRIVMSG #shelf :@search "
#define ASKED    ASKS QUESTION
#define LIST     "SearchBot_results_for_The_Saltmere_Ledger_Example.txt.zip"
#define NAME     "Ann Example - The Saltmere Ledger"
#define WAIT     20000

typedef struct
{
	AxisTestSources  s;
	AxisTestIrc     *irc;
	gint64           source;
	gint64           book;
} Fixture;

static void
fast(AxisBooksIrcTuning *wait)
{
	memset(wait, 0, sizeof(*wait));
	wait->tick = 5;
	wait->look = 40;
	wait->line = 10;
	wait->turn = 100;
	wait->welcome = 5000;
	wait->motd = 300;
	wait->join = 3000;
	wait->first = 60;
	wait->quiet = 250;
	wait->again = 150;
	wait->list = 5000;
	wait->silent = 5000;
	wait->held = 8000;
	wait->names = 2000;
	wait->ping = 5000;
	wait->pong = 5000;
	wait->steady = 60000;
	wait->reach = 5000;
	wait->idle = 5000;
	wait->file = 20000;
	wait->apart = 1;
}

static void
tune(
	Fixture            *fx,
	AxisBooksIrcTuning *wait
){
	axis_books_irc_set_tuning(fx->s.books, wait);
}

static AxisBooksIrc *
load(Fixture *fx)
{
	AxisBooksIrc *irc = NULL;
	g_autoptr(GError) error = NULL;

	axis_books_irc_load(fx->s.books, &irc, &error);
	g_assert_no_error(error);
	return irc;
}

/* Sets the settings: those of the stand-in, but for what is given. */
static void
set(
	Fixture     *fx,
	const gchar *nickname,
	const gchar *network,
	const gchar *channel,
	const gchar *list_bot
){
	g_autoptr(AxisBooksIrc) irc = load(fx);
	g_autoptr(GError) error = NULL;
	AxisBooksIrcSettings settings;

	memset(&settings, 0, sizeof(settings));
	settings.nickname = nickname != NULL ? nickname : NICK;
	settings.network = network != NULL ? network : axis_test_irc_network(fx->irc);
	settings.channel = channel != NULL ? channel : "#shelf";
	settings.search_bot = "search";
	settings.list_bot = list_bot;
	settings.searches_day = AXIS_BOOKS_IRC_SEARCHES_DAY;
	settings.files_day = AXIS_BOOKS_IRC_FILES_DAY;
	axis_books_irc_set(fx->s.books, irc->source->revision, &settings, &error);
	g_assert_no_error(error);
}

static void
switch_to(
	Fixture  *fx,
	gboolean  on
){
	g_autoptr(GError) error = NULL;

	axis_books_sources_set_enabled(fx->s.books, fx->source, on, NULL, "root", &error);
	g_assert_no_error(error);
}

/* A monitored book, as the module would have added it: its record is stored,
 * and nobody is asked for it. */
static gint64
add_book(
	Fixture     *fx,
	const gchar *title,
	const gchar *author
){
	static gint made = 0;
	/* (A quotation mark of SQL's is written twice.) */
	g_auto(GStrv) parts = g_strsplit(title, "'", -1);
	g_autofree gchar *quoted = g_strjoinv("''", parts);
	g_autofree gchar *id = axis_test_sources_q(&fx->s, "WITH a AS (INSERT INTO meta_book_author (name) VALUES ('%s')"
		" RETURNING id), t AS (INSERT INTO meta_title (kind, title, provider, provider_id, detail_fetched_at) VALUES ('book',"
		" '%s', 'openlibrary', 'OL%dW', now()) RETURNING id), c AS (INSERT INTO meta_book_credit (title_id, position, author_id,"
		" role) SELECT t.id, 0, a.id, 'author' FROM t, a) INSERT INTO book (title_id, profile_id, root_id) SELECT t.id,"
		" (SELECT min(id) FROM book_profile), %" G_GINT64_FORMAT " FROM t RETURNING id", author, quoted, 9000 + made++,
		fx->s.books_root);

	return g_ascii_strtoll(id, NULL, 10);
}

static void
fixture_setup(
	Fixture       *fx,
	gconstpointer  data
){
	AxisBooksIrcTuning wait;

	axis_test_sources_setup(&fx->s);
	if (fx->s.t == NULL)
		return;
	fx->irc = axis_test_irc_new();
	axis_outbound_connect_set_testing(TRUE, fx->s.authority);
	fast(&wait);
	tune(fx, &wait);
	{
		g_autofree gchar *id = axis_test_sources_q(&fx->s, "SELECT id FROM book_source WHERE kind = 'irc'");

		fx->source = g_ascii_strtoll(id, NULL, 10);
	}
	set(fx, NULL, NULL, NULL, NULL);
	switch_to(fx, TRUE);
	fx->book = add_book(fx, "The Saltmere Ledger", "Ann Example");
}

static void
fixture_teardown(
	Fixture       *fx,
	gconstpointer  data
){
	axis_test_sources_teardown(&fx->s);
	axis_outbound_connect_set_testing(FALSE, NULL);
	axis_test_irc_free(fx->irc);
}

AXIS_TEST_DB_CASES(Fixture, fx->s.t != NULL)

#define ADD_CASE(path, func, data) AXIS_TEST_ADD_DB_CASE(path, Fixture, data, func)

/* ── Pieces ─────────────────────────────────────────────────────── */

#define assert_q(fx, want, ...) do { \
	g_autofree gchar *got_ = axis_test_sources_q(&(fx)->s, __VA_ARGS__); \
	g_assert_cmpstr(got_, ==, want); \
} while (0)

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

/* What the minute does. */
static void
minute(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	axis_books_irc_look(fx->s.books, &error);
	g_assert_no_error(error);
}

/* @sql answers @want, with the minute's look once a second meanwhile: a grab
 * made while a visit ends is seen to by the next look, as in the daemon. */
static gboolean
minutes_until(
	Fixture     *fx,
	const gchar *sql,
	const gchar *want
){
	guint i;

	for (i = 0; i < WAIT / 1000; i++) {
		if (axis_test_wait_query(fx->s.t->db, sql, want, 1000))
			return TRUE;
		minute(fx);
	}
	return FALSE;
}

/* No visit is queued or runs. */
static void
visit_over(Fixture *fx)
{
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT count(*) FROM job WHERE kind = 'books.irc'"
		" AND state IN ('queued', 'running')", "0", WAIT));
}

/* @seconds go by in the database, for IRC's rows too. */
static void
later(
	Fixture *fx,
	gint64   seconds
){
	static const gchar *const columns[][2] = { { "book_irc_search", "not_before" }, { "book_irc_search", "asked_at" },
		{ "book_irc_search", "ended_at" }, { "book_irc_search", "created_at" }, { "book_irc_request", "asked_at" },
		{ "book_irc_request", "ended_at" }, { "book_irc", "failing_since" }, { "book_irc", "joined_at" },
		{ "book_irc", "said_at" }, { "book_irc", "connected_at" }, { "book_source_fetch", "created_at" }, { "book_source_fetch", "updated_at" } };
	guint i;

	axis_test_sources_later(&fx->s, seconds);
	for (i = 0; i < G_N_ELEMENTS(columns); i++) {
		g_autofree gchar *sql = g_strdup_printf("UPDATE %s SET %s = %s - %" G_GINT64_FORMAT " * interval '1 second'",
			columns[i][0], columns[i][1], columns[i][1], seconds);

		axis_test_db_exec(fx->s.t->db, sql);
	}
}

static void
start(Fixture *fx)
{
	axis_test_sources_start_queue(&fx->s);
}

/* What a search of the book asks for when no answer is kept: a person's
 * manual search, or (the scheduler) one that found nothing acceptable. */
static AxisBooksIrcAsked
ask(
	Fixture  *fx,
	gint64    book,
	gboolean  person
){
	AxisBooksIrcAsked asked = AXIS_BOOKS_IRC_ASKED_NOT;
	g_autoptr(GError) error = NULL;

	axis_books_irc_ask(fx->s.books, book, person, person, FALSE, &asked, NULL, &error);
	g_assert_no_error(error);
	return asked;
}

/* A person's look at what there is for the book: its search is run here. */
static AxisAcquireSearchReport
look_for(
	Fixture     *fx,
	const gchar *cause
){
	return axis_test_sources_search(&fx->s, fx->book, cause);
}

/* The search bot answers the question with a list of @lines. */
static void
bot_lists(
	Fixture     *fx,
	const gchar *lines
){
	g_autoptr(GBytes) list = axis_test_irc_list(lines);
	AxisTestIrcOffer offer = { "search", LIST, list, 0, NULL, 0, 0, FALSE, 0 };

	axis_test_irc_offers(fx->irc, ASKS, 0, &offer);
}

/* ── The visit ──────────────────────────────────────────────────── */

/* Spec: Connected for a search. */
static void
test_visit(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcTuning wait;
	g_autofree gchar *lines = NULL;
	g_auto(GStrv) sent = NULL;
	gint64 joined;
	guint i;

	/* (Each wait below is measured where the lines arrive, and one that
	 * arrives late on a busy machine makes the next wait look shorter: so they
	 * are long enough here to tell by half.) */
	fast(&wait);
	wait.line = 100;
	wait.first = 300;
	wait.quiet = 500;
	tune(fx, &wait);
	start(fx);
	/* Nothing waits: no connection, and no job. */
	minute(fx);
	assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 0);

	bot_lists(fx, "!ShelfBot " NAME ".epub  ::INFO:: 1.3MB");
	ask(fx, fx->book, TRUE);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, ASKED, WAIT));
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "QUIT", WAIT));
	visit_over(fx);
	/* One connection; the PING before the welcome was answered; and what Axis
	 * said is this alone. */
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
	lines = axis_test_irc_lines(fx->irc);
	sent = g_strsplit(lines, "\n", -1);
	/* (The answer to a PING goes before anything else that Axis has to send.) */
	g_assert_cmpstr(sent[0], ==, "NICK " NICK);
	g_assert_cmpstr(sent[1], ==, "PONG :welcome-1234");
	g_assert_cmpstr(sent[2], ==, "USER axis 0 * :Axis");
	g_assert_cmpstr(sent[3], ==, "JOIN #shelf");
	g_assert_cmpstr(sent[4], ==, ASKED);
	g_assert_cmpstr(sent[5], ==, "QUIT :Axis");
	g_assert_cmpstr(sent[6], ==, "");
	/* It waited before its first message, and before it left. */
	joined = axis_test_irc_when(fx->irc, 0, "JOIN");
	g_assert_cmpint(axis_test_irc_when(fx->irc, 0, ASKED) - joined, >=, 200 * 1000);
	g_assert_cmpint(axis_test_irc_when(fx->irc, 0, "QUIT") - axis_test_irc_when(fx->irc, 0, ASKED), >=, 250 * 1000);
	/* One line in two seconds at most, here in a tenth of one. */
	for (i = 1; i < 6; i++)
		g_assert_cmpint(axis_test_irc_when(fx->irc, i, "") - axis_test_irc_when(fx->irc, i - 1, ""), >=, 50 * 1000);
	assert_q(fx, "listed 1", "SELECT state || ' ' || n_kept FROM book_irc_search");
	assert_q(fx, "Search with @search | Be patient", "SELECT topic FROM book_irc");
	assert_q(fx, "0", "SELECT failures FROM book_irc");
	assert_q(fx, "t", "SELECT rest_reason IS NULL FROM book_source WHERE kind = 'irc'");
}

/* In the channel, with @book's question asked and not answered. */
static void
be_asked(Fixture *fx)
{
	start(fx);
	g_assert_cmpint(ask(fx, fx->book, TRUE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, ASKED, WAIT));
}

/* Whether nothing that a stranger said is in what was logged. */
static void
assert_not_logged(const gchar *words)
{
	static const GLogLevelFlags levels[] = { G_LOG_LEVEL_WARNING, G_LOG_LEVEL_MESSAGE, G_LOG_LEVEL_INFO, G_LOG_LEVEL_DEBUG };
	g_autofree gchar *pattern = g_strdup_printf("*%s*", words);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(levels); i++)
		g_assert_cmpuint(axis_test_log_count(levels[i], pattern), ==, 0);
}

/* Spec: Asked for its version: VERSION is answered truthfully, once a minute
 * to one nickname and ten times a minute in all, and nothing else is. */
static void
test_answers(Fixture *fx, gconstpointer data)
{
	static const gchar *const unanswered[] = {
		"PRIVMSG %n :\001TIME\001", "PRIVMSG %n :\001PING 1234\001", "PRIVMSG %n :\001FINGER\001",
		"PRIVMSG %n :\001USERINFO\001", "PRIVMSG %n :\001CLIENTINFO\001", "PRIVMSG %n :\001SOURCE\001",
		"PRIVMSG %n :\001DCC CHAT chat 2130706433 5000\001", "PRIVMSG %n :marmalade, who are you?",
		"NOTICE %n :marmalade", "NOTICE %n :\001VERSION other 1.0\001", "INVITE %n :#marmalade",
		"PRIVMSG #shelf :marmalade for everyone", "PRIVMSG #shelf :\001ACTION eats marmalade\001",
		/* What others do to others, and to other channels. */
		"KICK #shelf Passer :marmalade", "KICK #marmalade %n :marmalade", "PART #shelf :marmalade", "JOIN :#marmalade",
		"KILL Passer :marmalade", "QUIT :Killed (Warden (marmalade))", "NICK :marmalade"
	};
	g_autofree gchar *lines = NULL;
	AxisBooksIrcTuning wait;
	guint i;

	fast(&wait);
	wait.quiet = 60000;
	wait.turn = 60000;
	wait.silent = wait.list = 60000;
	tune(fx, &wait);
	be_asked(fx);
	for (i = 0; i < G_N_ELEMENTS(unanswered); i++) {
		/* (Each from another: one answer to a nickname would hide the next.) */
		g_autofree gchar *line = g_strdup_printf(":Nosy%u!n@home.example.org %s", i, unanswered[i]);

		axis_test_irc_say(fx->irc, line);
	}
	/* What the search bot says to the channel is about somebody else's search,
	 * and not an answer that is kept for 30 days. */
	axis_test_irc_say(fx->irc, ":search!s@bots.example.org PRIVMSG #shelf :Sorry, your search returned 0 matches (marmalade)");
	axis_test_irc_say(fx->irc, ":search!s@bots.example.org NOTICE #shelf :Search denied (marmalade)");
	axis_test_irc_say(fx->irc, ":Keeper!keeper@staff.example.org PRIVMSG %n :\001VERSION\001");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "NOTICE Keeper :\001VERSION Axis " AXIS_VERSION
		" https://github.com/averagenative/axis\001", WAIT));
	/* Again, and in other letters: not within the minute. */
	axis_test_irc_say(fx->irc, ":Keeper!keeper@staff.example.org PRIVMSG %n :\001VERSION\001");
	axis_test_irc_say(fx->irc, ":KEEPER!keeper@staff.example.org PRIVMSG %n :\001version\001");
	/* From anyone, also to the whole channel: ten of them in all. */
	for (i = 0; i < 14; i++) {
		g_autofree gchar *line = g_strdup_printf(":Passer%u!p@home.example.org PRIVMSG %s :\001VERSION\001", i,
			i % 2 == 0 ? "%n" : "#shelf");

		axis_test_irc_say(fx->irc, line);
	}
	g_assert_true(axis_test_irc_wait(fx->irc, 10, "\001VERSION Axis", WAIT));
	/* A PING is answered in the middle of it all, and what came before it was
	 * read by then. */
	axis_test_irc_say(fx->irc, "PING :the-end");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PONG :the-end", WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "\001VERSION Axis"), ==, 10);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "Keeper"), ==, 1);
	/* Nothing else was said at all: the session, the question, the answers. */
	lines = axis_test_irc_lines(fx->irc);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ""), ==, 4 + 1 + 10 + 1);
	g_assert_null(strstr(lines, "marmalade"));
	g_assert_null(strstr(lines, "Nosy"));
	assert_not_logged("marmalade");
	assert_q(fx, "0", "SELECT count(*) FROM book_irc WHERE said IS NOT NULL");
	assert_q(fx, "asked 1", "SELECT state || ' ' || tries FROM book_irc_search");
	assert_q(fx, "t", "SELECT rest_reason IS NULL AND refusal IS NULL FROM book_source WHERE kind = 'irc'");
}

/* Spec: Asked for its version by a server's name, without the closing mark, or
 * with something behind it: it is answered, within the same limits.  Nothing
 * else that comes in such a form is. */
static void
test_answers_forms(Fixture *fx, gconstpointer data)
{
	static const gchar *const asks[][2] = {
		{ ":irc.example.org PRIVMSG %n :\001VERSION\001", "NOTICE irc.example.org :\001VERSION Axis " },
		{ ":Keeper!k@staff.example.org PRIVMSG %n :\001VERSION", "NOTICE Keeper :\001VERSION Axis " },
		{ ":Warden!w@staff.example.org PRIVMSG %n :\001VERSION\001 ", "NOTICE Warden :\001VERSION Axis " },
		{ ":Checker PRIVMSG %n :\001Version", "NOTICE Checker :\001VERSION Axis " }
	};
	static const gchar *const unanswered[] = {
		":irc.example.org PRIVMSG %n :\001TIME\001", ":irc.example.org PRIVMSG %n :\001TIME", ":irc.example.org PRIVMSG %n :hello",
		":irc.example.org NOTICE %n :\001VERSION\001", ":irc.example.org NOTICE %n :\001VERSION", ":irc.example.org PRIVMSG %n"
		" :\001VERSIONS\001", ":irc.example.org PRIVMSG %n :VERSION", ":irc.example.org PRIVMSG #another :\001VERSION\001",
		":Nosy!n@home.example.org PRIVMSG %n :\001TIME", ":a..b PRIVMSG %n :\001VERSION\001", ":#shelf PRIVMSG %n"
		" :\001VERSION\001", "PRIVMSG %n :\001VERSION\001",
		/* (An offer by a server's name is nobody's.) */
		":irc.example.org PRIVMSG %n :\001DCC SEND " LIST " 2130706433 5000 1000\001"
	};
	AxisBooksIrcTuning wait;
	guint i;

	fast(&wait);
	wait.quiet = wait.list = wait.silent = wait.turn = 60000;
	tune(fx, &wait);
	be_asked(fx);
	for (i = 0; i < G_N_ELEMENTS(unanswered); i++)
		axis_test_irc_say(fx->irc, unanswered[i]);
	for (i = 0; i < G_N_ELEMENTS(asks); i++) {
		axis_test_irc_say(fx->irc, asks[i][0]);
		/* Once a minute to one who asks, in whatever form. */
		axis_test_irc_say(fx->irc, asks[i][0]);
		g_assert_true(axis_test_irc_wait(fx->irc, 1, asks[i][1], WAIT));
	}
	axis_test_irc_say(fx->irc, "PING :the-end");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PONG :the-end", WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NOTICE"), ==, G_N_ELEMENTS(asks));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ""), ==, 4 + 1 + G_N_ELEMENTS(asks) + 1);
	g_assert_cmpuint(axis_test_irc_file_connections(fx->irc), ==, 0);
}

/* What others say again and again is written once in the time of a line, the
 * last of each. */
static void
test_written_by_others(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcTuning wait;
	gint64 began;
	gint64 lines;
	gint64 most;
	guint i;

	fast(&wait);
	wait.quiet = wait.list = wait.silent = 60000;
	wait.line = 300;
	tune(fx, &wait);
	axis_test_irc_names(fx->irc, "+Aone +Btwo +search");
	be_asked(fx);
	axis_test_db_exec(fx->s.t->db, "CREATE TABLE counted (n integer); INSERT INTO counted VALUES (0);"
		" CREATE FUNCTION count_it() RETURNS trigger LANGUAGE plpgsql AS 'BEGIN UPDATE counted SET n = n + 1; RETURN NEW; END';"
		" CREATE TRIGGER c AFTER UPDATE ON book_irc FOR EACH ROW EXECUTE FUNCTION count_it();"
		" CREATE TRIGGER c AFTER UPDATE OF refusal ON book_source FOR EACH ROW EXECUTE FUNCTION count_it()");
	began = g_get_monotonic_time();
	for (i = 0; i < 100; i++) {
		g_autofree gchar *many = g_strdup_printf(":%s!x@y.example.org PRIVMSG %%n :\001DCC SEND " LIST " 2130706433 5000 1000\001\n"
			":" AXIS_TEST_IRC_SERVER " 332 %%n #shelf :Rule %u", i % 2 == 0 ? "Aone" : "Btwo", i);

		axis_test_irc_say(fx->irc, many);
	}
	for (i = 0; i < 100; i++)
		axis_test_irc_say(fx->irc, i % 2 == 0 ? ":" NICK "!axis@home.example.net NICK :Guest1" :
			":Guest1!axis@home.example.net NICK :" NICK);
	axis_test_irc_say(fx->irc, "PING :the-end");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PONG :the-end", WAIT));
	/* Four statements in the time of a line, and one time more. */
	lines = (g_get_monotonic_time() - began) / (300 * 1000) + 2;
	{
		g_autofree gchar *n = axis_test_sources_q(&fx->s, "SELECT n FROM counted");

		most = g_ascii_strtoll(n, NULL, 10);
	}
	g_assert_cmpint(most, <=, 4 * lines);
	g_assert_cmpint(most, <, 300);
	/* The last of each is what stays. */
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT topic || ' ' || offered_by FROM book_irc", "Rule 99 Btwo", WAIT));
	/* The same topic once more is no news. */
	axis_test_pump_for(400);
	axis_test_db_exec(fx->s.t->db, "UPDATE counted SET n = 0");
	for (i = 0; i < 20; i++)
		axis_test_irc_say(fx->irc, ":" AXIS_TEST_IRC_SERVER " 332 %n #shelf :Rule 99");
	axis_test_irc_say(fx->irc, "PING :the-end-2");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PONG :the-end-2", WAIT));
	axis_test_pump_for(400);
	assert_q(fx, "0", "SELECT n FROM counted");
}

/* Spec: Nickname in use, in use three times, refused, and changed by the
 * network. */
static void
test_nickname_in_use(Fixture *fx, gconstpointer data)
{
	axis_test_irc_on_first(fx->irc, 1, "NICK " NICK, ":" AXIS_TEST_IRC_SERVER " 433 * " NICK " :Nickname is already in use.");
	bot_lists(fx, "!ShelfBot " NAME ".epub");
	be_asked(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NICK "), ==, 2);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NICK " NICK "_1"), ==, 1);
	assert_q(fx, "listed", "SELECT state FROM book_irc_search");
}

static void
test_nickname_taken(Fixture *fx, gconstpointer data)
{
	axis_test_irc_on(fx->irc, "NICK ", ":" AXIS_TEST_IRC_SERVER " 433 * x :Nickname is already in use.");
	start(fx);
	ask(fx, fx->book, TRUE);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NICK "), ==, 3);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NICK " NICK "_2"), ==, 1);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "JOIN"), ==, 0);
	/* Ten minutes, and the search still waits. */
	assert_q(fx, "no_answer 10", "SELECT rest_reason || ' ' || round(extract(epoch FROM rest_until - now()) / 60)"
		" FROM book_source WHERE kind = 'irc'");
	assert_q(fx, "waiting", "SELECT state FROM book_irc_search");
	assert_q(fx, "0", "SELECT failures FROM book_irc");
	/* (Not the nickname: what is said of the source goes beyond its card.) */
	assert_q(fx, "Axis's nickname is in use at the network, and so are its variants.",
		"SELECT refusal FROM book_source WHERE kind = 'irc'");
}

static void
test_nickname_changed(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcVisitInfo info;

	be_asked(fx);
	axis_test_irc_say(fx->irc, ":" NICK "!axis@home.example.net NICK :Guest1234");
	axis_test_irc_say(fx->irc, ":Keeper!keeper@staff.example.org PRIVMSG Guest1234 :\001VERSION\001");
	/* It goes on under the new name, */
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "NOTICE Keeper", WAIT));
	axis_books_irc_visit_info(fx->s.books, &info);
	g_assert_true(info.running);
	g_assert_cmpint(info.joined_us, >, 0);
	g_assert_cmpstr(info.nick, ==, "Guest1234");
	axis_books_irc_visit_info_clear(&info);
	/* and the row says to choose another.  (It is written after the line
	 * was read, and the answer above does not wait for that write.) */
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT refusal FROM book_source WHERE kind = 'irc'",
		"The network gave Axis another nickname: the one set here belongs to someone else there. Choose another one.",
		WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NICK "), ==, 1);
}

/* What refuses Axis for good: when the stand-in says it, and what the row says
 * then. */
typedef struct
{
	const gchar *match;	/* NULL: said once Axis has asked */
	const gchar *reply;
	const gchar *says;
} Refusal;

static const Refusal refusals[] = {
	{ NULL, ":Keeper!keeper@staff.example.org KICK #shelf %n :no \002scripts\002 please",
	  "Axis was removed from the channel #shelf by one of its operators: \"no scripts please\"." },
	{ NULL, ":Warden!w@staff.example.org KILL %n :no bots",
	  "An operator of the network ended Axis's connection: \"no bots\"." },
	{ NULL, ":%n!axis@home.example.net PART #shelf", "Axis was taken out of the channel #shelf." },
	/* The words of a kill or a ban, with which the server closes the
	 * connection, and no line before them. */
	{ NULL, "ERROR :Closing Link: %n[home.example.net] (Killed (Warden (no bots please)))",
	  "The network put Axis out: \"Closing Link: Axis (Killed (Warden (no bots please)))\"." },
	{ NULL, "ERROR :Closing Link: %n[home.example.net] (\00304G-lined\003: programs are not allowed)",
	  "The network put Axis out: \"Closing Link: Axis (G-lined: programs are not allowed)\"." },
	{ "NICK ", "ERROR :Closing Link: [home.example.net] (User has been BANNED from this network)",
	  "The network put Axis out: \"Closing Link: Axis (User has been BANNED from this network)\"." },
	{ "JOIN ", ":" AXIS_TEST_IRC_SERVER " 470 %n #shelf #overflow :Forwarding to another channel\n:%n!axis@home.example.net JOIN"
	  " :#overflow", "The network sends Axis to another channel, #overflow, and not to #shelf." },
	{ "JOIN ", ":%n!axis@home.example.net JOIN :#overflow",
	  "The network sends Axis to another channel, #overflow, and not to #shelf." },
	{ "JOIN ", ":" AXIS_TEST_IRC_SERVER " 474 %n #shelf :Cannot join channel (+b)",
	  "Axis is banned from the channel: \"Cannot join channel (+b)\"." },
	{ "JOIN ", ":" AXIS_TEST_IRC_SERVER " 473 %n #shelf :Cannot join channel (+i)",
	  "The channel does not let Axis in: \"Cannot join channel (+i)\"." },
	{ "JOIN ", ":" AXIS_TEST_IRC_SERVER " 477 %n #shelf :You need a registered nickname",
	  "The channel does not let Axis in: \"You need a registered nickname\"." },
	{ "NICK ", ":" AXIS_TEST_IRC_SERVER " 465 * :You are banned from this server",
	  "The network has banned Axis: \"You are banned from this server\"." },
	{ "NICK ", ":" AXIS_TEST_IRC_SERVER " 464 * :Password required",
	  "The network asks for a password: \"Password required\"." },
	{ "NICK ", ":" AXIS_TEST_IRC_SERVER " 432 * " NICK " :Erroneous nickname",
	  "The network refuses the nickname: \"Erroneous nickname\"." },
	{ ASKS, ":" AXIS_TEST_IRC_SERVER " 404 %n #shelf :Cannot send to channel",
	  "Axis cannot speak in the channel #shelf: \"Cannot send to channel\"." },
	/* The usual words of a ban name the nickname and the household's address
	 * (add-books-module, task 12.5): neither is kept. */
	{ NULL, "ERROR :Closing Link: %n[~axis@198.51.100.23] (G-lined: no bots from 198.51.100.23 or 2001:db8::23)",
	  "The network put Axis out: \"Closing Link: Axis (G-lined: no bots from *** or ***)\"." },
	{ NULL, ":Keeper!keeper@staff.example.org KICK #shelf %n :%n (~axis@198.51.100.23) is a bot, SALTMERE_READER",
	  "Axis was removed from the channel #shelf by one of its operators: \"Axis *** is a bot, Axis\"." }
};

/* Whether @text holds Axis's nickname (in any case), an address, or the
 * network's words, which only the card on Book sources shows. */
static void
assert_plain(const gchar *text)
{
	g_autofree gchar *small = g_ascii_strdown(text, -1);

	g_assert_null(strstr(small, NICK));
	g_assert_null(strstr(text, "198.51.100"));
	g_assert_null(strstr(text, "2001:db8"));
	g_assert_null(strstr(text, "\""));
}

/* What the people who are not administrators, and the notice, are told of
 * the stop: Axis's own sentence, the part of @says before the network's
 * words (add-books-module, task 12.5). */
static void
assert_told_plainly(
	Fixture     *fx,
	const gchar *says
){
	const gchar *words = strstr(says, ": \"");
	g_autofree gchar *own = words != NULL ? g_strdup_printf("%.*s.", (gint)(words - says), says) : g_strdup(says);
	g_autofree gchar *want = g_strdup_printf("%s See Book sources.", own);
	g_autofree gchar *why = NULL;
	g_autofree gchar *failed = NULL;
	g_autoptr(GPtrArray) items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_attention_item_free);
	g_autoptr(GError) error = NULL;
	AxisAttentionReading reading;
	AxisBooksIrcAsked asked = AXIS_BOOKS_IRC_ASKED_NOT;
	const AxisAttentionItem *item;

	g_assert_true(axis_books_irc_ask(fx->s.books, fx->book, TRUE, TRUE, FALSE, &asked, &why, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(why, ==, want);
	assert_plain(why);
	failed = axis_test_sources_q(&fx->s, "SELECT coalesce(string_agg(message, ' | '), '') FROM book_irc_search");
	assert_plain(failed);
	memset(&reading, 0, sizeof(reading));
	reading.now_us = g_get_real_time();
	reading.deadline_ms = AXIS_ATTENTION_DEADLINE_MS;
	g_assert_true(axis_books_irc_attention(fx->s.books, &reading, items, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(items->len, ==, 1);
	item = g_ptr_array_index(items, 0);
	assert_plain(item->tail);
	g_assert_nonnull(strstr(item->href, "/books/sources"));
}

/* The source has stopped: nothing is sent, whatever time goes by, until a
 * person tries the connection. */
static void
assert_stopped(
	Fixture     *fx,
	const gchar *says
){
	g_autoptr(GError) error = NULL;
	guint i;

	/* (What was sent up to the end of the connection has come.) */
	for (i = 0; i < 500 && axis_test_irc_open(fx->irc) > 0; i++)
		axis_test_pump_for(10);
	g_assert_cmpuint(axis_test_irc_open(fx->irc), ==, 0);
	/* It said goodbye, but not to a server that closed the connection. */
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "QUIT"), ==, strstr(says, "Closing Link") != NULL ? 0 : 1);

	assert_q(fx, "refused true", "SELECT rest_reason || ' ' || (rest_until = 'infinity') FROM book_source WHERE kind = 'irc'");
	assert_q(fx, says, "SELECT refusal FROM book_source WHERE kind = 'irc'");
	assert_told_plainly(fx, says);
	axis_test_irc_reset(fx->irc);
	axis_test_irc_forget(fx->irc);
	for (i = 0; i < 3; i++) {
		later(fx, 86400);
		g_assert_cmpint(ask(fx, fx->book, TRUE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
		minute(fx);
	}
	assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.irc' AND state IN ('queued', 'running')");
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 0);
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "QUIT", WAIT));
	visit_over(fx);
	/* It connected, joined and left, and said nothing in the channel. */
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "JOIN #shelf"), ==, 1);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 0);
	assert_q(fx, "t", "SELECT rest_reason IS NULL FROM book_source WHERE kind = 'irc'");
}

/* Spec: Removed from the channel, and the other refusals. */
static void
test_refused(Fixture *fx, gconstpointer data)
{
	const Refusal *refusal = &refusals[GPOINTER_TO_UINT(data)];
	guint messages;

	if (refusal->match != NULL)
		axis_test_irc_on(fx->irc, refusal->match, refusal->reply);
	start(fx);
	ask(fx, fx->book, TRUE);
	if (refusal->match == NULL) {
		g_assert_true(axis_test_irc_wait(fx->irc, 1, ASKED, WAIT));
		axis_test_irc_say(fx->irc, refusal->reply);
	}
	visit_over(fx);
	/* A message that the channel did not take is sent once more, each time
	 * counted. */
	messages = refusal->match == NULL ? 1 : strcmp(refusal->match, ASKS) == 0 ? 2 : 0;
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, messages);
	assert_q(fx, messages == 0 ? "0" : messages == 1 ? "1" : "2", "SELECT count(*) FROM book_source_use WHERE kind = 'search'");
	if (messages == 2)
		g_assert_cmpint(axis_test_irc_when(fx->irc, 1, ASKED) - axis_test_irc_when(fx->irc, 0, ASKED), >=, 150 * 1000);
	/* What waited is over, and nobody is blamed. */
	assert_q(fx, "failed", "SELECT state FROM book_irc_search");
	assert_stopped(fx, refusal->says);
}

/* A refusal of the channel that Axis does not know: said in the server's
 * words, asked again after an hour, and the third in a row stops the source. */
static const gchar *const not_let_in[][2] = {
	{ ":" AXIS_TEST_IRC_SERVER " 495 %n #shelf :You must wait after being kicked to rejoin (+J)",
	  "The channel #shelf did not let Axis in: \"You must wait after being kicked to rejoin (+J)\"." },
	{ ":" AXIS_TEST_IRC_SERVER " 448 %n #shelf :Cannot join channel: closed by the network",
	  "The channel #shelf did not let Axis in: \"Cannot join channel: closed by the network\"." },
	{ ":" AXIS_TEST_IRC_SERVER " 437 %n #shelf :Nick/channel is temporarily unavailable",
	  "The channel #shelf did not let Axis in: \"Nick/channel is temporarily unavailable\"." },
	{ ":" AXIS_TEST_IRC_SERVER " 926 %n #shelf :Channel #shelf is forbidden",
	  "The channel #shelf did not let Axis in: \"Channel #shelf is forbidden\"." }
};

static void
test_not_let_in(Fixture *fx, gconstpointer data)
{
	const gchar *const *one = not_let_in[GPOINTER_TO_UINT(data)];
	g_autofree gchar *want = g_strdup_printf("no_answer 60 %s", one[1]);
	guint i;

	axis_test_irc_on(fx->irc, "JOIN ", one[0]);
	start(fx);
	ask(fx, fx->book, TRUE);
	for (i = 0; i < 2; i++) {
		visit_over(fx);
		assert_q(fx, want, "SELECT rest_reason || ' ' || round(extract(epoch FROM rest_until - now()) / 60) || ' ' || refusal"
			" FROM book_source WHERE kind = 'irc'");
		assert_q(fx, "waiting", "SELECT state FROM book_irc_search");
		/* Not before the hour is over. */
		later(fx, 3500);
		minute(fx);
		assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.irc' AND state IN ('queued', 'running')");
		later(fx, 100);
		minute(fx);
	}
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "JOIN"), ==, 3);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 0);
	axis_test_irc_reset(fx->irc);
	/* (The stop's QUIT was counted with the others'.) */
	assert_q(fx, "refused 3", "SELECT s.rest_reason || ' ' || i.not_let_in FROM book_source s JOIN book_irc i ON i.source_id = s.id");
	assert_q(fx, one[1], "SELECT refusal FROM book_source WHERE kind = 'irc'");
	for (i = 0; i < 8; i++) {
		later(fx, 1800);
		minute(fx);
		visit_over(fx);
	}
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 0);
}

/* They are counted in a row: once Axis was let in, the count begins again. */
static void
test_not_let_in_twice(Fixture *fx, gconstpointer data)
{
	guint i;

	axis_test_irc_on_first(fx->irc, 2, "JOIN ", not_let_in[0][0]);
	axis_test_irc_on(fx->irc, ASKS, ":search!s@bots.example.org NOTICE %n :Sorry, your search returned 0 matches");
	start(fx);
	ask(fx, fx->book, TRUE);
	for (i = 0; i < 2; i++) {
		visit_over(fx);
		later(fx, 3600);
		minute(fx);
	}
	visit_over(fx);
	assert_q(fx, "nothing 0", "SELECT q.state || ' ' || i.not_let_in FROM book_irc_search q JOIN book_irc i ON i.source_id ="
		" q.source_id");
	axis_test_irc_on(fx->irc, "JOIN ", not_let_in[0][0]);
	ask(fx, add_book(fx, "Copper Lanterns", "Bo Sample"), TRUE);
	visit_over(fx);
	assert_q(fx, "no_answer 1", "SELECT s.rest_reason || ' ' || i.not_let_in FROM book_source s JOIN book_irc i ON i.source_id ="
		" s.id");
}

/* A connection that the server closes with other words was lost, also when
 * the nickname has a word of a ban in it: the visit is made again. */
static void
test_closed_in_other_words(Fixture *fx, gconstpointer data)
{
	set(fx, "the_banned_reader", NULL, NULL, NULL);
	be_asked(fx);
	axis_test_irc_say(fx->irc, "ERROR :Closing Link: %n[home.example.net] (Ping timeout: 240 seconds)");
	visit_over(fx);
	assert_q(fx, "no_answer 1 The network closed the connection: \"Closing Link: Axis (Ping timeout: 240 seconds)\".",
		"SELECT rest_reason || ' ' || round(extract(epoch FROM rest_until - now()) / 60) || ' ' || refusal FROM book_source"
		" WHERE kind = 'irc'");
	assert_q(fx, "waiting 1", "SELECT state || ' ' || tries FROM book_irc_search");
}

#define KICKED "Axis was removed from the channel #shelf by one of its operators: \"no scripts please\"."

static void
kick(Fixture *fx)
{
	axis_test_irc_say(fx->irc, ":Keeper!keeper@staff.example.org KICK #shelf %n :no scripts please");
}

/* A kick is in the database before Axis says goodbye, however long that takes:
 * Axis may die in that time.  Nothing that waited is sent after it, and nothing
 * that comes after it is answered. */
static void
test_kick_before_goodbye(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcTuning wait;
	guint sent;

	fast(&wait);
	wait.line = 1000;
	wait.quiet = wait.welcome = wait.join = wait.list = wait.silent = wait.motd = wait.ping = 60000;
	tune(fx, &wait);
	axis_test_irc_on(fx->irc, "QUIT", "");
	be_asked(fx);
	sent = axis_test_irc_count(fx->irc, "");
	axis_test_irc_say(fx->irc, ":Aone!a@home.example.org PRIVMSG %n :\001VERSION\001\n:Btwo!b@home.example.org PRIVMSG %n"
		" :\001VERSION\001\n:Cthree!c@home.example.org PRIVMSG %n :\001VERSION\001\n"
		":Keeper!keeper@staff.example.org KICK #shelf %n :no scripts please\n:Dfour!d@home.example.org PRIVMSG %n :\001VERSION\001");
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT refusal FROM book_source WHERE rest_reason = 'refused'", KICKED, WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "QUIT"), ==, 0);
	visit_over(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "QUIT", WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ""), ==, sent + 1);
}

/* A kick that comes while Axis leaves for another reason counts as any. */
static void
test_kick_while_leaving(Fixture *fx, gconstpointer data)
{
	const gchar *line = data;

	axis_test_irc_on(fx->irc, ASKS, ":search!s@bots.example.org NOTICE %n :Sorry, your search returned 0 matches");
	axis_test_irc_on(fx->irc, "QUIT", line);
	be_asked(fx);
	visit_over(fx);
	assert_q(fx, "refused true", "SELECT rest_reason || ' ' || (rest_until = 'infinity') FROM book_source WHERE kind = 'irc'");
	g_assert_cmpint(ask(fx, add_book(fx, "Copper Lanterns", "Bo Sample"), TRUE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
}

/* What was changed since the visit last looked does not lose a kick. */
static void
test_kick_changed(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcTuning wait;
	guint i;

	fast(&wait);
	wait.look = 3000;
	wait.quiet = 60000;
	tune(fx, &wait);
	be_asked(fx);
	/* (Another network: a port where nobody listens.) */
	set(fx, NULL, data, data == NULL ? "#another" : NULL, NULL);
	kick(fx);
	visit_over(fx);
	assert_q(fx, "refused " KICKED, "SELECT rest_reason || ' ' || refusal FROM book_source WHERE kind = 'irc'");
	for (i = 0; i < 3; i++) {
		g_assert_cmpint(ask(fx, fx->book, TRUE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
		later(fx, 86400);
		minute(fx);
		visit_over(fx);
	}
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
}

/* The database takes nothing as Axis is kicked: the stop is kept, and written
 * before anything else is done, whatever that is: the minute's look, a visit
 * that begins, a person who tries the connection. */
static void
test_kick_database_away(Fixture *fx, gconstpointer data)
{
	guint which = GPOINTER_TO_UINT(data);
	const gchar *name = axis_test_db_get_name(fx->s.t->db);
	g_autofree gchar *off = g_strdup_printf("ALTER DATABASE \"%s\" ALLOW_CONNECTIONS false", name);
	g_autofree gchar *on = g_strdup_printf("ALTER DATABASE \"%s\" ALLOW_CONNECTIONS true", name);
	g_autofree gchar *end = g_strdup_printf("SELECT count(pg_terminate_backend(pid)) FROM pg_stat_activity WHERE datname = '%s'",
		name);
	AxisBooksIrcVisitInfo info;
	AxisBooksIrcTuning wait;
	g_autoptr(GError) error = NULL;
	gboolean running = TRUE;
	guint i;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_log_allow(G_LOG_LEVEL_CRITICAL, "*");
	fast(&wait);
	wait.look = 1000;
	wait.quiet = 60000;
	tune(fx, &wait);
	be_asked(fx);
	axis_test_db_disconnect(fx->s.t->db);
	g_free(axis_test_db_admin_query(fx->s.t->db, off));
	g_free(axis_test_db_admin_query(fx->s.t->db, end));
	kick(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "QUIT", WAIT));
	for (i = 0; i < 2000 && running; i++) {
		axis_test_pump_for(10);
		axis_books_irc_visit_info(fx->s.books, &info);
		running = info.running;
		axis_books_irc_visit_info_clear(&info);
	}
	g_assert_false(running);
	/* While it cannot be written, no visit begins. */
	g_assert_false(axis_books_irc_visit_begin(fx->s.books, &error));
	g_clear_error(&error);
	g_free(axis_test_db_admin_query(fx->s.t->db, on));
	assert_q(fx, NULL, "SELECT rest_reason FROM book_source WHERE kind = 'irc'");
	switch (which) {
	case 0:
		minute(fx);
		break;
	case 1:
		g_assert_true(axis_books_irc_visit_begin(fx->s.books, &error));
		g_assert_no_error(error);
		assert_q(fx, "refused", "SELECT rest_reason FROM book_source WHERE kind = 'irc'");
		g_assert_true(axis_books_irc_visit_end(fx->s.books, &error));
		break;
	default:
		/* (What the person tried was a card that did not say so.) */
		g_assert_false(axis_books_irc_try(fx->s.books, &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED);
		g_assert_nonnull(strstr(error->message, KICKED));
		g_clear_error(&error);
		break;
	}
	g_assert_no_error(error);
	assert_q(fx, "refused true " KICKED, "SELECT rest_reason || ' ' || (rest_until = 'infinity') || ' ' || refusal FROM book_source"
		" WHERE kind = 'irc'");
	g_assert_cmpint(ask(fx, add_book(fx, "Copper Lanterns", "Bo Sample"), TRUE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "JOIN"), ==, 1);
	/* It is written once: a person who has seen it can end it. */
	g_assert_true(axis_books_irc_try(fx->s.books, &error));
	g_assert_no_error(error);
	minute(fx);
	assert_q(fx, "t", "SELECT rest_reason IS NULL FROM book_source WHERE kind = 'irc'");
}

/* Try the connection ends the stop after a kick, and nothing else does: not
 * trusting a server, off and on, another nickname, channel, search bot or
 * network, a search, or time. */
static void
test_what_ends_a_stop(Fixture *fx, gconstpointer data)
{
	static const gchar stopped[] = "SELECT rest_reason || ' ' || rest_until || ' ' || refusal || ' ' || (SELECT count(*) FROM job"
		" WHERE kind = 'books.irc' AND state IN ('queued', 'running')) FROM book_source WHERE kind = 'irc'";
	gint64 other = add_book(fx, "Copper Lanterns", "Bo Sample");
	g_autoptr(GError) error = NULL;
	guint i;

	be_asked(fx);
	kick(fx);
	visit_over(fx);
	for (i = 0; i < 8; i++) {
		g_test_message("step %u", i);
		switch (i) {
		case 0:
			axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_certificate (source_id, sha256, address) SELECT source_id,"
				" repeat('a', 64), '192.0.2.7' FROM book_irc");
			g_assert_true(axis_books_irc_trust(fx->s.books, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "root",
				&error));
			break;
		case 1:
			switch_to(fx, FALSE);
			minute(fx);
			switch_to(fx, TRUE);
			break;
		case 2:
			set(fx, "other_reader", NULL, NULL, NULL);
			break;
		case 3:
			set(fx, "other_reader", NULL, "#other", "ListServ");
			break;
		case 4:
			/* (Where nobody listens.) */
			set(fx, "other_reader", "127.0.0.1:1", "#other", NULL);
			break;
		case 5:
			set(fx, NULL, NULL, NULL, NULL);
			break;
		case 6:
			g_assert_cmpint(ask(fx, other, TRUE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
			g_assert_cmpint(ask(fx, other, FALSE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
			break;
		default:
			later(fx, 40 * 86400);
			break;
		}
		g_assert_no_error(error);
		minute(fx);
		visit_over(fx);
		assert_q(fx, "refused infinity " KICKED " 0", "%s", stopped);
	}
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
	g_assert_true(axis_books_irc_try(fx->s.books, &error));
	g_assert_no_error(error);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 2);
	assert_q(fx, "t", "SELECT rest_reason IS NULL FROM book_source WHERE kind = 'irc'");
}

/* Spec: an ERROR before the welcome three times in a row, half an hour
 * apart. */
static void
test_turned_away(Fixture *fx, gconstpointer data)
{
	guint i;

	axis_test_irc_on(fx->irc, "NICK ", "ERROR :Closing Link: too many connections from your address");
	start(fx);
	ask(fx, fx->book, TRUE);
	for (i = 0; i < 2; i++) {
		visit_over(fx);
		assert_q(fx, "no_answer 30", "SELECT rest_reason || ' ' || round(extract(epoch FROM rest_until - now()) / 60)"
			" FROM book_source WHERE kind = 'irc'");
		assert_q(fx, i == 0 ? "1 1" : "2 2", "SELECT refusals || ' ' || failures FROM book_irc");
		/* The search waits for the next try. */
		assert_q(fx, "waiting", "SELECT state FROM book_irc_search");
		later(fx, 1800);
		minute(fx);
	}
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 3);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NICK "), ==, 3);
	assert_stopped(fx, "The network turned Axis away: \"Closing Link: too many connections from your address\".");
}

/* Spec: The connection drops: the pauses grow, and a rest that a person must
 * end is not ended by them. */
static void
test_reconnect(Fixture *fx, gconstpointer data)
{
	static const gint pauses[] = { 1, 2, 5, 10, 30, 30 };
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_autoptr(GError) error = NULL;
	guint i;

	be_asked(fx);
	axis_test_irc_drop(fx->irc);
	visit_over(fx);
	/* (The search that was lost waits a quarter of an hour: here it is due.) */
	assert_q(fx, "waiting 1", "SELECT state || ' ' || tries FROM book_irc_search");
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET not_before = now()");
	for (i = 0; i < G_N_ELEMENTS(pauses); i++) {
		g_autofree gchar *want = g_strdup_printf("no_answer %d %u", pauses[i], i + 1);

		assert_q(fx, want, "SELECT s.rest_reason || ' ' || round(extract(epoch FROM s.rest_until - now()) / 60) || ' ' ||"
			" i.failures FROM book_source s JOIN book_irc i ON i.source_id = s.id");
		/* Not before the pause is over. */
		later(fx, pauses[i] * 60 - 20);
		minute(fx);
		assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.irc' AND state IN ('queued', 'running')");
		axis_test_irc_up(fx->irc, FALSE);
		later(fx, 20);
		minute(fx);
		visit_over(fx);
	}
	/* The network is back: the search is sent once more, and a stay in the
	 * channel that ends well ends the count. */
	axis_test_irc_up(fx->irc, TRUE);
	bot_lists(fx, "!ShelfBot " NAME ".epub");
	later(fx, 1800);
	minute(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ASKED), ==, 2);
	assert_q(fx, "listed 2", "SELECT state || ' ' || tries FROM book_irc_search");
	assert_q(fx, "0 true", "SELECT failures || ' ' || (failing_since IS NULL) FROM book_irc");

	irc = load(fx);
	g_assert_true(axis_books_irc_rest(fx->s.books, irc, "refused", 0, "Removed.", &error));
	g_assert_true(axis_books_irc_note_failure(fx->s.books, irc, FALSE, "It does not answer.", &error));
	g_assert_no_error(error);
	assert_q(fx, "refused Removed.", "SELECT rest_reason || ' ' || refusal FROM book_source WHERE kind = 'irc'");
}

/* A server that says nothing is asked, and left when it does not answer; a
 * channel that does not let Axis in, and a network that does not welcome it,
 * are connections that failed. */
static void
test_silent_server(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcTuning wait;

	fast(&wait);
	wait.ping = 200;
	wait.pong = 200;
	wait.join = 300;
	wait.welcome = 1500;
	tune(fx, &wait);
	axis_test_irc_on(fx->irc, "PING ", "");
	start(fx);
	ask(fx, fx->book, TRUE);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PING :axis"), ==, 1);
	assert_q(fx, "no_answer The network does not answer any more.", "SELECT rest_reason || ' ' || refusal FROM book_source"
		" WHERE kind = 'irc'");
	/* One that answers stays. */
	axis_test_irc_forget(fx->irc);
	axis_test_irc_reset(fx->irc);
	later(fx, 900);
	minute(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 3, "PING :axis", WAIT));
	axis_test_irc_drop(fx->irc);
	visit_over(fx);

	axis_test_irc_on(fx->irc, "JOIN ", "");
	later(fx, 900);
	minute(fx);
	visit_over(fx);
	assert_q(fx, "The channel #shelf did not let Axis in within a minute.", "SELECT refusal FROM book_source WHERE kind = 'irc'");
	axis_test_irc_on(fx->irc, "PONG ", "");
	later(fx, 900);
	minute(fx);
	visit_over(fx);
	assert_q(fx, "The network did not welcome Axis within a minute.", "SELECT refusal FROM book_source WHERE kind = 'irc'");
	/* A channel that is full is asked again half an hour later. */
	axis_test_irc_forget(fx->irc);
	axis_test_irc_on(fx->irc, "JOIN ", ":" AXIS_TEST_IRC_SERVER " 471 %n #shelf :Cannot join channel (+l)");
	later(fx, 1800);
	assert_q(fx, "4", "SELECT failures FROM book_irc");
	minute(fx);
	visit_over(fx);
	assert_q(fx, "no_answer 30 The channel #shelf cannot be joined now: \"Cannot join channel (+l)\".", "SELECT rest_reason ||"
		" ' ' || round(extract(epoch FROM rest_until - now()) / 60) || ' ' || refusal FROM book_source WHERE kind = 'irc'");
}

/* Spec: while the source rests no job is queued a minute; a person's stop of
 * the job rests the source for an hour; and Try the connection ends the
 * rest. */
static void
test_rests(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *job = NULL;
	g_autoptr(GError) error = NULL;
	AxisDbConn *conn;
	guint i;

	be_asked(fx);
	job = axis_test_sources_q(&fx->s, "SELECT id FROM job WHERE kind = 'books.irc'");
	conn = axis_db_pool_acquire(fx->s.t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_job_cancel(conn, g_ascii_strtoll(job, NULL, 10), NULL, &error));
	axis_db_pool_release(fx->s.t->pool, conn);
	visit_over(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "QUIT", WAIT));
	assert_q(fx, "cancelled", "SELECT state FROM job WHERE id = %s", job);
	assert_q(fx, "stopped 60", "SELECT rest_reason || ' ' || round(extract(epoch FROM rest_until - now()) / 60) FROM book_source"
		" WHERE kind = 'irc'");
	assert_q(fx, "waiting 1", "SELECT state || ' ' || tries FROM book_irc_search");
	/* What waits stays, and no job is made for it, minute by minute. */
	for (i = 0; i < 50; i++) {
		later(fx, 60);
		minute(fx);
	}
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
	/* A person tries: the rest is over, and what waits goes on after it. */
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 2);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 1);
	bot_lists(fx, "!ShelfBot " NAME ".epub");
	minute(fx);
	visit_over(fx);
	assert_q(fx, "listed", "SELECT state FROM book_irc_search");
	/* Off, it cannot be tried. */
	switch_to(fx, FALSE);
	g_assert_false(axis_books_irc_try(fx->s.books, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED);
}

/* Spec: Axis stops in the middle: what the next visit does with a search. */
static void
test_restart_search(Fixture *fx, gconstpointer data)
{
	guint i;

	/* It waits: nothing ran yet. */
	ask(fx, fx->book, TRUE);
	start(fx);
	for (i = 0; i < 3; i++) {
		g_autofree gchar *want = g_strdup_printf("asked %u", i + 1);

		g_assert_true(axis_test_irc_wait(fx->irc, i + 1, ASKED, WAIT));
		g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT state || ' ' || tries FROM book_irc_search", want, WAIT));
		/* Axis stops after the question, before any list: it leaves the
		 * channel, and the search waits a quarter of an hour. */
		axis_test_sources_stop_queue(&fx->s);
		g_assert_cmpuint(axis_test_irc_count(fx->irc, "QUIT"), ==, i + 1);
		assert_q(fx, i < 2 ? "waiting" : "failed", "SELECT state FROM book_irc_search");
		if (i == 2)
			break;
		assert_q(fx, "15", "SELECT round(extract(epoch FROM not_before - now()) / 60) FROM book_irc_search");
		start(fx);
		/* The queue takes the visit's job up again, which finds nothing to do
		 * yet. */
		visit_over(fx);
		minute(fx);
		visit_over(fx);
		g_assert_cmpuint(axis_test_irc_count(fx->irc, ASKED), ==, i + 1);
		later(fx, 900);
		minute(fx);
	}
	/* Three times at most. */
	start(fx);
	later(fx, 7200);
	minute(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ASKED), ==, 3);
	assert_q(fx, "1", "SELECT count(*) FROM book_event WHERE text LIKE 'IRC was asked for it three times%%'");
}

/* The same, when Axis was killed: the row says that the search is with the
 * bot, and no visit runs. */
static void
test_restart_killed(Fixture *fx, gconstpointer data)
{
	ask(fx, fx->book, TRUE);
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET state = 'asked', asked_at = now(), tries = 1");
	/* The look that finds it so settles it, once; */
	minute(fx);
	assert_q(fx, "waiting 1 15", "SELECT state || ' ' || tries || ' ' || round(extract(epoch FROM not_before - now()) / 60)"
		" FROM book_irc_search");
	/* and so does a visit that begins. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET state = 'asked', asked_at = now(), not_before = now()");
	bot_lists(fx, "!ShelfBot " NAME ".epub");
	start(fx);
	visit_over(fx);
	assert_q(fx, "waiting", "SELECT state FROM book_irc_search");
	later(fx, 900);
	minute(fx);
	visit_over(fx);
	/* The list is there with its search, or neither is. */
	assert_q(fx, "listed", "SELECT state FROM book_irc_search");
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ASKED), ==, 1);
}

/* Spec: Switched off, or with another channel, while a search is in hand:
 * nothing more is sent. */
static void
test_switched_off(Fixture *fx, gconstpointer data)
{
	gboolean off = data == NULL;
	gint64 second = add_book(fx, "Copper Lanterns", "Bo Sample");
	AxisBooksIrcTuning wait;

	fast(&wait);
	wait.turn = 400;
	tune(fx, &wait);
	ask(fx, second, TRUE);
	be_asked(fx);
	/* The next message is due in a moment: the source is looked at right
	 * before it. */
	if (off)
		switch_to(fx, FALSE);
	else
		set(fx, NULL, NULL, "#another", NULL);
	visit_over(fx);
	/* (The other book's was first.) */
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), <=, 2);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "QUIT"), ==, 1);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "#another"), ==, 0);
	assert_q(fx, "failed 2", "SELECT min(state) || ' ' || count(*) FROM book_irc_search");
	minute(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
}

/* A message is not sent when the source was switched off, changed or stopped
 * between the look and the message. */
static void
test_right_before(Fixture *fx, gconstpointer data)
{
	static const gchar *const meanwhile[] = {
		"UPDATE book_source SET enabled = false WHERE kind = 'irc'",
		"UPDATE book_source SET revision = revision + 1 WHERE kind = 'irc'",
		"UPDATE book_source SET rest_reason = 'refused', rest_until = 'infinity' WHERE kind = 'irc'"
	};
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_autoptr(AxisBooksIrcSearch) search = NULL;
	g_autoptr(GError) error = NULL;
	gboolean mine = TRUE;
	gint64 wait_us = -1;

	ask(fx, fx->book, TRUE);
	irc = load(fx);
	axis_test_db_exec(fx->s.t->db, meanwhile[GPOINTER_TO_UINT(data)]);
	g_assert_true(axis_books_irc_search_take(fx->s.books, irc, 1, &search, &error));
	g_assert_no_error(error);
	g_assert_null(search);
	g_assert_true(axis_books_irc_resend(fx->s.books, irc, TRUE, 1, &mine, &error));
	g_assert_no_error(error);
	g_assert_false(mine);
	/* Nor is the network connected to. */
	mine = TRUE;
	g_assert_true(axis_books_irc_connect_take(fx->s.books, irc, 1, &mine, &wait_us, &error));
	g_assert_no_error(error);
	g_assert_false(mine);
	g_assert_cmpint(wait_us, ==, 0);
	assert_q(fx, "0 true", "SELECT (SELECT count(*) FROM book_source_use) || ' ' || (connected_at IS NULL) FROM book_irc");
}

/* A daemon that starts again and again connects once a minute, whatever waits;
 * it leaves at once while it waits for that; and a person who tries the
 * connection is told when it will be. */
static void
test_connects_apart(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcVisitInfo info;
	AxisBooksIrcTuning wait;
	g_autoptr(GError) error = NULL;
	gint64 began;
	guint i;

	fast(&wait);
	wait.first = wait.quiet = 60000;
	wait.apart = 2000;
	tune(fx, &wait);
	ask(fx, fx->book, TRUE);
	start(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "JOIN", WAIT));
	axis_test_sources_stop_queue(&fx->s);
	for (i = 0; i < 3; i++) {
		start(fx);
		axis_test_pump_for(100);
		g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
		began = g_get_monotonic_time();
		axis_test_sources_stop_queue(&fx->s);
		g_assert_cmpint(g_get_monotonic_time() - began, <, 2 * G_USEC_PER_SEC);
	}
	/* (It says when, while it waits.) */
	start(fx);
	for (i = 0; i < 200; i++) {
		axis_books_irc_visit_info(fx->s.books, &info);
		if (info.running)
			break;
		axis_test_pump_for(5);
	}
	g_assert_true(info.running);
	axis_test_pump_for(50);
	axis_books_irc_visit_info(fx->s.books, &info);
	g_assert_cmpint(info.connects_us, >, g_get_real_time());
	g_assert_cmpint(info.connects_us, <=, g_get_real_time() + 2000 * 1000);
	g_assert_true(axis_test_irc_wait(fx->irc, 2, "JOIN", WAIT));
	g_assert_cmpint(axis_test_irc_when(fx->irc, 1, "NICK") - axis_test_irc_when(fx->irc, 0, "NICK"), >=, 1900 * 1000);
	axis_books_irc_visit_info(fx->s.books, &info);
	g_assert_cmpint(info.connects_us, ==, 0);
	axis_books_irc_visit_info_clear(&info);

	/* The same for a person's Try, and it is made when the time has come; one
	 * that is switched off meanwhile is not. */
	axis_test_irc_drop(fx->irc);
	visit_over(fx);
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	axis_test_pump_for(300);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 2);
	wait.first = 60;
	tune(fx, &wait);
	g_assert_true(axis_test_irc_wait(fx->irc, 3, "JOIN", WAIT));
	g_assert_cmpint(axis_test_irc_when(fx->irc, 2, "NICK") - axis_test_irc_when(fx->irc, 1, "NICK"), >=, 1900 * 1000);
	axis_test_irc_drop(fx->irc);
	visit_over(fx);
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	axis_test_pump_for(100);
	switch_to(fx, FALSE);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 3);
	/* A clock that was ahead holds it for a minute and no longer. */
	switch_to(fx, TRUE);
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc SET connected_at = now() + interval '3 years'");
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	g_assert_true(axis_test_irc_wait(fx->irc, 4, "JOIN", WAIT));
}

/* Spec: A server that is not known. */
static void
test_certificate(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = NULL;
	guint i;

	axis_test_irc_present(fx->irc, AXIS_TEST_IRC_OWN_CERTIFICATE, AXIS_TEST_IRC_OWN_KEY);
	bot_lists(fx, "!ShelfBot " NAME ".epub");
	start(fx);
	ask(fx, fx->book, TRUE);
	visit_over(fx);
	/* Nothing was sent, not even the nickname, and Axis waits for a person. */
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ""), ==, 0);
	assert_q(fx, "certificate true The server at 127.0.0.1 has a certificate that Axis does not know. Nothing was sent.",
		"SELECT rest_reason || ' ' || (rest_until = 'infinity') || ' ' || refusal FROM book_source WHERE kind = 'irc'");
	irc = load(fx);
	g_assert_nonnull(irc->unknown);
	g_assert_cmpstr(irc->unknown->address, ==, "127.0.0.1");
	g_assert_cmpstr(irc->unknown->subject, ==, "CN=irc.example.org");
	g_assert_cmpint(irc->unknown->ends_us / G_USEC_PER_SEC, ==, 1609459200);
	g_assert_cmpuint(strlen(irc->unknown->sha256), ==, 64);
	first = g_strdup(irc->unknown->sha256);
	/* The search waits, and no visit is made for it. */
	assert_q(fx, "waiting 0", "SELECT state || ' ' || tries FROM book_irc_search");
	later(fx, 86400);
	minute(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);

	/* Trusted: the next visit connects, and the search goes on. */
	axis_books_irc_trust(fx->s.books, first, "root", &error);
	g_assert_no_error(error);
	minute(fx);
	visit_over(fx);
	assert_q(fx, "listed", "SELECT state FROM book_irc_search");
	g_clear_pointer(&irc, axis_books_irc_free);
	irc = load(fx);
	g_assert_null(irc->unknown);
	g_assert_cmpuint(irc->trusted->len, ==, 1);
	{
		const AxisBooksIrcCertificate *one = g_ptr_array_index(irc->trusted, 0);

		g_assert_cmpstr(one->trusted_by, ==, "root");
		g_assert_cmpint(one->trusted_us, >, 0);
	}

	/* Another certificate at the same name stops it again.  One that is met
	 * after the page was drawn is not trusted by its button. */
	axis_test_irc_reset(fx->irc);
	axis_test_irc_present(fx->irc, AXIS_TEST_IRC_NEXT_CERTIFICATE, AXIS_TEST_IRC_NEXT_KEY);
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ""), ==, 0);
	assert_q(fx, "certificate", "SELECT rest_reason FROM book_source WHERE kind = 'irc'");
	g_assert_false(axis_books_irc_trust(fx->s.books, first, "root", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED);
	g_clear_error(&error);
	assert_q(fx, "certificate", "SELECT rest_reason FROM book_source WHERE kind = 'irc'");
	assert_q(fx, "1", "SELECT count(*) FROM book_irc_certificate WHERE trusted_at IS NULL");

	/* A seventeenth is refused. */
	for (i = 0; i < AXIS_BOOKS_IRC_MAX_TRUSTED - 1; i++) {
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO book_irc_certificate (source_id, sha256, address, trusted_by,"
			" trusted_at) SELECT source_id, lpad(to_hex(%u), 64, '0'), '192.0.2.7', 'root', now() FROM book_irc", i);

		axis_test_db_exec(fx->s.t->db, sql);
	}
	g_clear_pointer(&irc, axis_books_irc_free);
	irc = load(fx);
	g_assert_cmpuint(irc->trusted->len, ==, 16);
	g_assert_false(axis_books_irc_trust(fx->s.books, irc->unknown->sha256, "root", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED);
	g_assert_cmpstr(error->message, ==, "16 servers are trusted already. Remove one first.");
	g_clear_error(&error);
	/* Removed: there is room, and Axis asks again when it meets that server. */
	{
		g_autofree gchar *id = axis_test_sources_q(&fx->s, "SELECT id FROM book_irc_certificate WHERE sha256 = '%s'", first);

		g_assert_true(axis_books_irc_untrust(fx->s.books, g_ascii_strtoll(id, NULL, 10), &error));
		g_assert_false(axis_books_irc_untrust(fx->s.books, g_ascii_strtoll(id, NULL, 10), &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
		g_clear_error(&error);
	}
	g_assert_true(axis_books_irc_trust(fx->s.books, irc->unknown->sha256, "root", &error));
	axis_test_irc_present(fx->irc, AXIS_TEST_IRC_OWN_CERTIFICATE, AXIS_TEST_IRC_OWN_KEY);
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	visit_over(fx);
	assert_q(fx, "certificate", "SELECT rest_reason FROM book_source WHERE kind = 'irc'");
	assert_q(fx, first, "SELECT sha256 FROM book_irc_certificate WHERE trusted_at IS NULL");
	/* Another network forgets them all, and has not been met. */
	set(fx, NULL, "irc.example.net", NULL, NULL);
	assert_q(fx, "0", "SELECT count(*) FROM book_irc_certificate");
	assert_q(fx, "true irc.example.net:6697", "SELECT (rest_reason IS NULL) || ' ' || host FROM book_source WHERE kind = 'irc'");
}

/* Axis asks the servers that it knows first, at their addresses. */
static void
test_trusted_first(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *network = NULL;
	g_autofree gchar *sha256 = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *port = strrchr(axis_test_irc_network(fx->irc), ':') + 1;

	/* The network's name leads nowhere here: the trusted address alone does. */
	network = g_strdup_printf("nowhere.example:%s", port);
	axis_test_irc_present(fx->irc, AXIS_TEST_IRC_OWN_CERTIFICATE, AXIS_TEST_IRC_OWN_KEY);
	start(fx);
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	visit_over(fx);
	sha256 = axis_test_sources_q(&fx->s, "SELECT sha256 FROM book_irc_certificate");
	set(fx, NULL, network, NULL, NULL);
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_certificate (source_id, sha256, address, trusted_by, trusted_at)"
		" SELECT source_id, repeat('a', 64), '127.0.0.1', 'root', now() FROM book_irc");
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE book_irc_certificate SET sha256 = '%s'", sha256);

		axis_test_db_exec(fx->s.t->db, sql);
	}
	axis_test_irc_reset(fx->irc);
	axis_books_irc_try(fx->s.books, &error);
	g_assert_no_error(error);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "JOIN #shelf"), ==, 1);
	assert_q(fx, "t", "SELECT rest_reason IS NULL FROM book_source WHERE kind = 'irc'");
}

/* ── What is set ────────────────────────────────────────────────── */

static void
assert_refused(
	Fixture     *fx,
	const gchar *nickname,
	const gchar *network,
	const gchar *channel,
	const gchar *search_bot,
	const gchar *list_bot,
	gint64       searches,
	const gchar *says
){
	g_autoptr(AxisBooksIrc) irc = load(fx);
	g_autoptr(GError) error = NULL;
	AxisBooksIrcSettings settings = { nickname, network, channel, search_bot, list_bot, searches, 45, 0 };

	g_assert_false(axis_books_irc_set(fx->s.books, irc->source->revision, &settings, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, says));
}

static void
test_settings(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcSettings settings = { "", "", "", "", "", 45, 45, 0 };
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_autoptr(GError) error = NULL;

	/* While it is on, it keeps a nickname. */
	assert_refused(fx, "", "", "", "", "", 45, "needs a nickname");
	switch_to(fx, FALSE);
	irc = load(fx);
	g_assert_true(axis_books_irc_set(fx->s.books, irc->source->revision, &settings, &error));
	g_assert_no_error(error);
	/* Without one it is not switched on, and there is none by itself. */
	g_assert_false(axis_books_sources_set_enabled(fx->s.books, fx->source, TRUE, NULL, "root", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_cmpstr(error->message, ==, "Choose a nickname first.");
	g_clear_error(&error);
	/* What is not set is what the code names. */
	g_clear_pointer(&irc, axis_books_irc_free);
	irc = load(fx);
	g_assert_null(irc->nickname);
	g_assert_null(irc->list_bot);
	g_assert_false(irc->network_set || irc->channel_set || irc->search_bot_set);
	g_assert_cmpstr(irc->network, ==, AXIS_BOOKS_IRC_NETWORK);
	g_assert_cmpstr(irc->channel, ==, AXIS_BOOKS_IRC_CHANNEL);
	g_assert_cmpstr(irc->search_bot, ==, AXIS_BOOKS_IRC_SEARCH_BOT);
	g_assert_cmpuint(irc->port, ==, 6697);
	g_assert_cmpuint(irc->source->searches_day, ==, 45);
	g_assert_cmpuint(irc->source->fetches_day, ==, 45);

	/* A form that was drawn before the channel changed saves nothing. */
	g_assert_false(axis_books_irc_set(fx->s.books, irc->source->revision - 1, &settings, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED);
	g_clear_error(&error);
	assert_refused(fx, "ab", "", "", "", "", 45, "3 to 24");
	assert_refused(fx, "1reader", "", "", "", "", 45, "begins with a letter");
	assert_refused(fx, "salt mere", "", "", "", "", 45, "3 to 24");
	assert_refused(fx, "reader\r\nQUIT", "", "", "", "", 45, "3 to 24");
	assert_refused(fx, "reader", "irc", "", "", "", 45, "The network cannot be used");
	assert_refused(fx, "reader", "irc.example.org:0", "", "", "", 45, "The network cannot be used");
	assert_refused(fx, "reader", "", "#a b", "", "", 45, "The channel cannot be used");
	assert_refused(fx, "reader", "", "#a,#b", "", "", 45, "The channel cannot be used");
	assert_refused(fx, "reader", "", "#", "", "", 45, "The channel cannot be used");
	assert_refused(fx, "reader", "", "", "search bot", "", 45, "The search bot cannot be used");
	assert_refused(fx, "reader", "", "", "", "a:b", 45, "The list bot cannot be used");
	/* The two numbers go down, and never up. */
	assert_refused(fx, "reader", "", "", "", "", 46, "Axis asks the channel for no more");
	assert_refused(fx, "reader", "", "", "", "", 0, "Set 1 to 45");
	/* As a person types them. */
	settings.nickname = " Reader-9 ";
	settings.network = "IRC.Example.Org";
	settings.channel = "books";
	settings.search_bot = "@find";
	settings.list_bot = "ListServ";
	settings.searches_day = 10;
	settings.files_day = 20;
	g_assert_true(axis_books_irc_set(fx->s.books, irc->source->revision, &settings, &error));
	g_assert_no_error(error);
	g_clear_pointer(&irc, axis_books_irc_free);
	irc = load(fx);
	g_assert_cmpstr(irc->nickname, ==, "Reader-9");
	g_assert_cmpstr(irc->network, ==, "irc.example.org:6697");
	g_assert_cmpstr(irc->host, ==, "irc.example.org");
	g_assert_cmpstr(irc->channel, ==, "#books");
	g_assert_cmpstr(irc->search_bot, ==, "find");
	g_assert_cmpstr(irc->list_bot, ==, "ListServ");
	g_assert_cmpuint(irc->source->searches_day, ==, 10);
	g_assert_cmpuint(irc->source->fetches_day, ==, 20);
	/* A form that was drawn before somebody else saved any of them saves
	 * nothing, though the network, the channel and the search bot are the same. */
	{
		AxisBooksIrcSettings stale = settings;

		stale.nickname = "other_reader";
		stale.list_bot = "";
		stale.searches_day = 45;
		stale.saves = irc->saves;
		settings.saves = irc->saves;
		settings.nickname = "Reader-10";
		g_assert_true(axis_books_irc_set(fx->s.books, irc->source->revision, &settings, &error));
		g_assert_no_error(error);
		g_assert_false(axis_books_irc_set(fx->s.books, irc->source->revision, &stale, &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED);
		g_assert_cmpstr(error->message, ==, "IRC was changed since you opened this page: somebody saved its settings. Look at what they "
			"are now, and then try again.");
		g_clear_error(&error);
		assert_q(fx, "Reader-10 ListServ 10", "SELECT i.nickname || ' ' || i.list_bot || ' ' || s.searches_day FROM book_irc i JOIN"
			" book_source s ON s.id = i.source_id");
	}
	/* The engine's own ways to it are closed. */
	g_assert_false(axis_books_sources_set_host(fx->s.books, fx->source, -1, "irc.example.org", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	g_assert_false(axis_books_sources_set_key(fx->s.books, fx->source, -1, "0123456789", &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_clear_error(&error);
	{
		AxisBooksSourceLimits limits = { 0, 10000, 0, 10000, -1 };

		g_assert_false(axis_books_sources_set_limits(fx->s.books, fx->source, -1, &limits, &error));
		g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
		g_clear_error(&error);
	}
	g_assert_false(axis_books_sources_remove(fx->s.books, fx->source, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_NOT_FOUND);
	assert_q(fx, "1", "SELECT count(*) FROM book_source WHERE kind = 'irc'");
}

/* ── The searches ───────────────────────────────────────────────── */

#define SAYS_NOTHING ":search!s@bots.example.org NOTICE %n :Sorry, your search returned 0 matches"

static void
be_real(Fixture *fx)
{
	/* "The Saltmere Ledger" as the metadata's stand-in knows it: a search of it
	 * runs whole. */
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book");
	axis_test_db_exec(fx->s.t->db, "DELETE FROM meta_title");
	fx->book = axis_test_sources_book(&fx->s);
}

/* Messages to the channel, spaced: the times between two of them. */
static void
assert_spaced(
	Fixture *fx,
	guint    n,
	guint    ms
){
	guint i;

	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG #"), ==, n);
	/* (When they came, so nearly.) */
	for (i = 1; i < n; i++)
		g_assert_cmpint(axis_test_irc_when(fx->irc, i, "PRIVMSG #") - axis_test_irc_when(fx->irc, i - 1, "PRIVMSG #"), >=,
			(gint64)ms * 700);
}

/* Spec: Spaced: thirty books. */
static void
test_pace_spaced(Fixture *fx, gconstpointer data)
{
	guint i;

	axis_test_irc_on(fx->irc, ASKS, SAYS_NOTHING);
	for (i = 0; i < 30; i++) {
		g_autofree gchar *title = g_strdup_printf("Lantern Number %u", i + 100);

		g_assert_cmpint(ask(fx, add_book(fx, title, "Bo Sample"), FALSE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	}
	start(fx);
	minute(fx);
	visit_over(fx);
	/* Fewer than half of the day's: 22 of 45, and the others wait. */
	assert_spaced(fx, 22, 100);
	assert_q(fx, "8", "SELECT count(*) FROM book_irc_search WHERE state = 'waiting'");
	minute(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 1);
	/* The rest is for people, up to the 45th; and the 46th is not asked. */
	for (i = 0; i < 24; i++) {
		g_autofree gchar *title = g_strdup_printf("Copper Gate %u", i + 100);

		g_assert_cmpint(ask(fx, add_book(fx, title, "Ann Example"), TRUE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	}
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT count(*) FROM book_source_use WHERE kind = 'search'", "45", WAIT));
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "Copper Gate"), ==, 23);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG #"), ==, 45);
	{
		g_autofree gchar *why = NULL;
		g_autoptr(GError) error = NULL;
		AxisBooksIrcAsked asked = AXIS_BOOKS_IRC_ASKED_WAITS;

		axis_books_irc_ask(fx->s.books, fx->book, TRUE, TRUE, FALSE, &asked, &why, &error);
		g_assert_no_error(error);
		g_assert_cmpint(asked, ==, AXIS_BOOKS_IRC_ASKED_NOT);
		g_assert_cmpstr(why, ==, "The 45 searches of today are used up. The next is possible from 00:00 UTC.");
	}
	/* The next day what waited goes. */
	later(fx, 86400);
	minute(fx);
	visit_over(fx);
	assert_q(fx, "0", "SELECT count(*) FROM book_irc_search WHERE state = 'waiting'");
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG #"), ==, 45 + 9);
}

/* Spec: a clock that was ahead holds nothing up; and the minute between two
 * messages holds from one visit to the next. */
static void
test_pace_clock(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcTuning wait;

	axis_test_irc_on(fx->irc, ASKS, SAYS_NOTHING);
	axis_test_db_exec(fx->s.t->db, "UPDATE book_source SET next_request_at = now() + interval '3 years'");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind, used_at) SELECT s.id, k, now() + interval"
		" '3 years' FROM book_source s, unnest(ARRAY['search', 'fetch']) k, generate_series(1, 50)");
	be_asked(fx);
	visit_over(fx);
	/* Two seconds later is no minute, whatever visit it is. */
	fast(&wait);
	wait.turn = 60000;
	tune(fx, &wait);
	axis_test_db_exec(fx->s.t->db, "UPDATE book_source SET next_request_at = now() + interval '58 seconds'");
	ask(fx, add_book(fx, "Copper Lanterns", "Bo Sample"), TRUE);
	g_assert_true(axis_test_irc_wait(fx->irc, 2, "JOIN", WAIT));
	axis_test_pump_for(400);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG #"), ==, 1);
	later(fx, 60);
	g_assert_true(axis_test_irc_wait(fx->irc, 2, "PRIVMSG #", WAIT));
}

/* A clock that is put back frees neither the minute nor the day. */
static void
test_pace_clock_back(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcTuning wait;

	axis_test_irc_on(fx->irc, ASKS, SAYS_NOTHING);
	fast(&wait);
	wait.turn = 60000;
	wait.quiet = 60000;
	tune(fx, &wait);
	be_asked(fx);
	axis_test_sources_stop_queue(&fx->s);
	/* By five seconds: what is stored is five seconds later for it. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_source SET next_request_at = next_request_at + interval '5 seconds'");
	axis_test_db_exec(fx->s.t->db, "UPDATE book_source_use SET used_at = used_at + interval '5 seconds'");
	ask(fx, add_book(fx, "Copper Lanterns", "Bo Sample"), TRUE);
	start(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 2, "JOIN", WAIT));
	axis_test_pump_for(500);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 1);
	/* The turn was cut to the minute, and it is waited for. */
	assert_q(fx, "t", "SELECT next_request_at BETWEEN now() + interval '40 seconds' AND now() + interval '60 seconds' FROM book_source"
		" WHERE kind = 'irc'");
	axis_test_db_exec(fx->s.t->db, "UPDATE book_source SET next_request_at = now()");
	g_assert_true(axis_test_irc_wait(fx->irc, 2, "PRIVMSG", WAIT));
}

static void
test_pace_day_back(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_autoptr(AxisBooksIrcSearch) search = NULL;
	g_autoptr(GError) error = NULL;
	gboolean mine = TRUE;

	ask(fx, fx->book, FALSE);
	/* Half of the day's searches, some seconds ahead of the clock: the scheduler
	 * has none left, and a person has. */
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind, used_at) SELECT s.id, 'search', now() + n *"
		" interval '1 second' FROM book_source s, generate_series(1, 22) n WHERE s.kind = 'irc'");
	irc = load(fx);
	g_assert_cmpuint(irc->source->searches_today, ==, 22);
	g_assert_true(axis_books_irc_search_take(fx->s.books, irc, 1, &search, &error));
	g_assert_no_error(error);
	g_assert_null(search);
	/* All of them: nobody has. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET person = true");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind, used_at) SELECT s.id, k, now() + n *"
		" interval '1 second' FROM book_source s, generate_series(1, 45) n, unnest(ARRAY['search', 'fetch']) k WHERE s.kind = 'irc'"
		" AND (k = 'fetch' OR n <= 23)");
	g_assert_true(axis_books_irc_search_take(fx->s.books, irc, 1, &search, &error));
	g_assert_no_error(error);
	g_assert_null(search);
	g_assert_true(axis_books_irc_resend(fx->s.books, irc, TRUE, 1, &mine, &error));
	g_assert_no_error(error);
	g_assert_false(mine);
	axis_books_irc_free(g_steal_pointer(&irc));
	irc = load(fx);
	g_assert_cmpuint(irc->source->searches_today, ==, 45);
	g_assert_cmpuint(irc->source->fetches_today, ==, 45);
	g_assert_cmpint(ask(fx, add_book(fx, "Copper Lanterns", "Bo Sample"), TRUE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
}

/* Spec: Not asked twice: a kept list, and a kept "nothing", answer for 30
 * days; and three searches of a book are enough. */
static void
test_not_asked_twice(Fixture *fx, gconstpointer data)
{
	gboolean nothing = data != NULL;
	AxisBooksIrcAsked asked = AXIS_BOOKS_IRC_ASKED_NOT;
	g_autoptr(GError) error = NULL;
	guint i;

	if (nothing)
		axis_test_irc_on(fx->irc, ASKS, SAYS_NOTHING);
	else
		bot_lists(fx, "!ShelfBot " NAME ".epub");
	/* Two clicks are one search. */
	ask(fx, fx->book, TRUE);
	ask(fx, fx->book, TRUE);
	ask(fx, fx->book, FALSE);
	assert_q(fx, "1 true true true", "SELECT count(*) || ' ' || bool_and(person) || ' ' || bool_and(for_list) || ' ' ||"
		" bool_and(for_grab) FROM book_irc_search");
	start(fx);
	visit_over(fx);
	assert_q(fx, nothing ? "nothing" : "listed", "SELECT state FROM book_irc_search");
	for (i = 0; i < 2; i++) {
		g_assert_cmpint(ask(fx, fx->book, TRUE), ==, AXIS_BOOKS_IRC_ASKED_KEPT);
		g_assert_cmpint(ask(fx, fx->book, FALSE), ==, AXIS_BOOKS_IRC_ASKED_KEPT);
		later(fx, i == 0 ? 7 * 86400 : 22 * 86400);
	}
	minute(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 1);
	/* After 30 days it is asked again, by the scheduler too: three times in
	 * all, and then a person still can. */
	for (i = 0; i < 2; i++) {
		later(fx, 31 * 86400);
		g_assert_cmpint(ask(fx, fx->book, FALSE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
		later(fx, 3600);
		minute(fx);
		visit_over(fx);
		g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, i + 2);
	}
	/* (The list that is old is gone, and its row is not.) */
	assert_q(fx, "3 1", "SELECT count(*) || ' ' || count(*) FILTER (WHERE list IS NOT NULL OR state = 'nothing' AND ended_at >"
		" now() - interval '30 days') FROM book_irc_search");
	later(fx, 31 * 86400);
	g_assert_cmpint(ask(fx, fx->book, FALSE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
	g_assert_cmpint(ask(fx, fx->book, TRUE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 4);

	/* Ask the channel again: from a day after the last answer. */
	axis_books_irc_ask(fx->s.books, fx->book, TRUE, TRUE, TRUE, &asked, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpint(asked, ==, AXIS_BOOKS_IRC_ASKED_KEPT);
	later(fx, 86400);
	axis_books_irc_ask(fx->s.books, fx->book, TRUE, TRUE, TRUE, &asked, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpint(asked, ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 5);
	/* The row stays for a year. */
	later(fx, 366 * 86400);
	minute(fx);
	assert_q(fx, "0", "SELECT count(*) FROM book_irc_search");
}

/* Spec: two books of one author with one question have a row each, and the
 * second uses the answer of the first without a message. */
static void
test_one_question(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) list = axis_test_irc_list("!ShelfBot Ann Example - Saltmere- Ashes.epub\r\n"
		"!ShelfBot Ann Example - Saltmere- Embers.epub");
	AxisTestIrcOffer offer = { "search", "SearchBot_results_for_Saltmere_Example.txt.zip", list, 0, NULL, 0, 0, FALSE, 0 };
	gint64 ashes = add_book(fx, "Saltmere: Ashes", "Ann Example");
	gint64 embers = add_book(fx, "Saltmere: Embers", "Ann Example");

	axis_test_irc_offers(fx->irc, ASKS, 0, &offer);
	g_assert_cmpint(ask(fx, ashes, TRUE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	g_assert_cmpint(ask(fx, embers, TRUE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	assert_q(fx, "2 Saltmere Example", "SELECT count(*) || ' ' || min(question) FROM book_irc_search");
	start(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 1);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ASKS "Saltmere Example"), ==, 1);
	assert_q(fx, "listed 1 2,listed 0 2", "SELECT string_agg(state || ' ' || tries || ' ' || n_kept, ',' ORDER BY id)"
		" FROM book_irc_search");
	/* Each book has its search. */
	assert_q(fx, "2", "SELECT count(DISTINCT dedupe_key) FROM job WHERE kind = 'books.search'");
	assert_q(fx, "0", "SELECT count(*) FROM book_irc_search WHERE for_list OR for_grab");
	/* And the kept list is there for both. */
	g_assert_cmpint(ask(fx, embers, FALSE), ==, AXIS_BOOKS_IRC_ASKED_KEPT);
}

/* Spec: when the scheduler asks: not when another source has an acceptable
 * release, nor when no source answered; and when they found nothing. */
static void
test_scheduler(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->s.host, 20, NULL);
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub", 40000, NULL);
	gint64 books[4];
	guint i;

	be_real(fx);
	(void)axis_test_sources_install(&fx->s, text, TRUE);
	/* The shelf does not answer: that says nothing about the book. */
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "indexer_error");
	assert_q(fx, "0", "SELECT count(*) FROM book_irc_search");
	/* It has nothing: the channel is asked later, and not at once. */
	axis_test_sources_later(&fx->s, 7200);
	axis_test_sources_lists(&fx->s, "");
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "nothing_found");
	assert_q(fx, "waiting false false true", "SELECT state || ' ' || person || ' ' || for_list || ' ' || for_grab"
		" FROM book_irc_search");
	assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	/* (Nobody in the channel has seen the title yet: the history says so.) */
	assert_q(fx, "t", "SELECT how LIKE '%%; IRC not asked, it is asked later, and only when nothing else has the book' FROM book_search"
		" ORDER BY id DESC LIMIT 1");
	minute(fx);
	assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	/* Search now is a person's, and asks at once: it goes ahead. */
	g_assert_cmpstr(look_for(fx, "manual").outcome, ==, "nothing_found");
	assert_q(fx, "1 true", "SELECT count(*) || ' ' || bool_and(person) FROM book_irc_search");
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	axis_test_db_exec(fx->s.t->db, "DELETE FROM job WHERE kind = 'books.irc'");
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_irc_search");
	/* It has the book: it is taken, and nobody in the channel is asked. */
	axis_test_sources_later(&fx->s, 7200);
	axis_test_sources_lists(&fx->s, result);
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "grabbed");
	assert_q(fx, "0", "SELECT count(*) FROM book_irc_search");
	assert_q(fx, "t", "SELECT how LIKE '%%; IRC not asked, it is asked later, and only when nothing else has the book' FROM book_search"
		" ORDER BY id DESC LIMIT 1");

	/* Five of the scheduler's begin a visit, or one that has waited for an
	 * hour. */
	for (i = 0; i < G_N_ELEMENTS(books); i++) {
		g_autofree gchar *title = g_strdup_printf("Lantern Number %u", i + 100);

		books[i] = add_book(fx, title, "Bo Sample");
		ask(fx, books[i], FALSE);
	}
	minute(fx);
	assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	ask(fx, add_book(fx, "The Fifth Lantern", "Bo Sample"), FALSE);
	minute(fx);
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	axis_test_db_exec(fx->s.t->db, "DELETE FROM job WHERE kind = 'books.irc'");
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_irc_search WHERE id > (SELECT min(id) FROM book_irc_search)");
	minute(fx);
	assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	later(fx, 3600);
	minute(fx);
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
}

/* With IRC alone switched on, a search that finds nothing is one that found
 * nothing, and not one that could not be made. */
static void
test_scheduler_alone(Fixture *fx, gconstpointer data)
{
	be_real(fx);
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "nothing_found");
	assert_q(fx, "1", "SELECT count(*) FROM book_irc_search");
	assert_q(fx, "1", "SELECT searches_unfound FROM book");
	/* A manual search asks the channel at once, and lists the others'. */
	g_assert_cmpstr(look_for(fx, "list").outcome, ==, "listed");
	assert_q(fx, "1 true true true", "SELECT count(*) || ' ' || bool_and(person) || ' ' || bool_and(for_list) || ' ' ||"
		" bool_and(for_grab) FROM book_irc_search");
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	assert_q(fx, "IRC, a direct source that answers later", "SELECT how FROM book_search ORDER BY id DESC LIMIT 1");
	/* After three searches of the book that were answered, and with the day's
	 * searches used up, nobody is asked, and the history says why. */
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_irc_search");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_search (source_id, revision, book_id, question, question_key, person, state,"
		" tries, created_at, ended_at) SELECT s.id, s.revision, b.id, '" QUESTION "', 'thesaltmereledgerexample', false, 'nothing', 1,"
		" now() - n * interval '31 days', now() - n * interval '31 days' FROM book_source s, book b, generate_series(1, 3) n WHERE"
		" s.kind = 'irc'");
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "nothing_found");
	assert_q(fx, "IRC not asked, it has answered three searches of the book, and only a person's search asks it again", "SELECT how"
		" FROM book_search ORDER BY id DESC LIMIT 1");
	assert_q(fx, "3", "SELECT count(*) FROM book_irc_search");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'search' FROM book_source,"
		" generate_series(1, 45) WHERE kind = 'irc'");
	g_assert_cmpstr(look_for(fx, "manual").outcome, ==, "nothing_found");
	assert_q(fx, "IRC not asked, its searches of today are used up", "SELECT how FROM book_search ORDER BY id DESC LIMIT 1");
	assert_q(fx, "3", "SELECT count(*) FROM book_irc_search");
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_source_use");
	/* While the source is off, a search is as it is without it. */
	switch_to(fx, FALSE);
	axis_test_db_exec(fx->s.t->db, "DELETE FROM book_irc_search");
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "no_client");
	assert_q(fx, "0", "SELECT count(*) FROM book_irc_search");
}

/* What IRC kept of weeks ago is no answer of today: with every other source
 * down, a search is one that could not be made, as it is without IRC, and the
 * book does not back off for it. */
static void
test_kept_and_down(Fixture *fx, gconstpointer data)
{
	static const gchar *const kept[] = {
		NULL,
		"DELETE FROM book_irc_search; INSERT INTO book_irc_search (source_id, revision, book_id, question, question_key, person, state,"
		" tries, created_at, ended_at) SELECT s.id, s.revision, b.id, '" QUESTION "', 'thesaltmereledgerexample', false, 'nothing', 1,"
		" now() - interval '28 days', now() - interval '28 days' FROM book_source s, book b WHERE s.kind = 'irc'",
		"UPDATE book_irc_search SET state = 'listed', n_lines = 1, n_kept = 1, list = '!ShelfBot Bo Sample - Copper Lanterns.epub' ||"
		" chr(10)"
	};
	g_autofree gchar *text = axis_test_sources_definition(fx->s.host, 20, NULL);
	guint i;

	be_real(fx);
	/* (The stand-in lists nothing yet: it does not answer.) */
	(void)axis_test_sources_install(&fx->s, text, TRUE);
	for (i = 0; i < G_N_ELEMENTS(kept); i++) {
		if (kept[i] != NULL)
			axis_test_db_exec(fx->s.t->db, kept[i]);
		axis_test_db_exec(fx->s.t->db, "UPDATE book SET next_search_at = NULL, search_floor_s = 21600");
		g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "indexer_error");
		assert_q(fx, "0 21600", "SELECT searches_unfound || ' ' || search_floor_s FROM book");
		assert_q(fx, "t", "SELECT outcome_text LIKE 'The indexers could not be searched: Public Shelf%%' FROM book_search ORDER BY id"
			" DESC LIMIT 1");
		axis_test_sources_later(&fx->s, 7200);
	}
	/* It has the book in its list: that is taken, whoever is down. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET list = '!ShelfBot " NAME ".epub' || chr(10)");
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "grabbed");
}

/* Who offers a list, and which one. */
typedef struct
{
	const gchar *nick;
	const gchar *name;
	gint64       size;	/* 0: as it is */
	const gchar *list_bot;
	gboolean     taken;
	const gchar *offered_by;	/* what the row says then */
	const gchar *state;	/* of the search, and its tries */
} ListOffer;

static const ListOffer list_offers[] = {
	{ "search", "SearchBot_results_for_copper_lanterns_sample.txt.zip", 0, NULL, FALSE, NULL, "asked 1" },
	{ "ShelfBot", LIST, 0, NULL, FALSE, "ShelfBot", "asked 1" },
	{ "Passer", LIST, 0, NULL, FALSE, NULL, "asked 1" },
	{ "Nobody", LIST, 0, NULL, FALSE, NULL, "asked 1" },
	{ "ListServ", LIST, 0, "ListServ", TRUE, NULL, "listed 1" },
	{ "SEARCH", LIST, 0, NULL, TRUE, NULL, "listed 1" },
	{ "search", LIST, 4 * 1024 * 1024 + 1, NULL, FALSE, NULL, "waiting 1" }
};

/* Spec: A list from a stranger, one for an earlier question, one from the
 * List bot, and one that is too large. */
static void
test_list_offer(Fixture *fx, gconstpointer data)
{
	const ListOffer *one = &list_offers[GPOINTER_TO_UINT(data)];
	g_autoptr(GBytes) list = axis_test_irc_list("!ShelfBot " NAME ".epub");
	AxisTestIrcOffer offer = { one->nick, one->name, list, one->size, NULL, 0, 0, FALSE, 0 };

	if (one->list_bot != NULL)
		set(fx, NULL, NULL, NULL, one->list_bot);
	axis_test_irc_offers(fx->irc, ASKS, 1, &offer);
	be_asked(fx);
	if (strncmp(one->state, "asked", 5) == 0) {
		/* (What was said before it was read.) */
		axis_test_irc_say(fx->irc, "PING :the-end");
		g_assert_true(axis_test_irc_wait(fx->irc, 1, "PONG :the-end", WAIT));
	}
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT state || ' ' || tries FROM book_irc_search", one->state, WAIT));
	g_assert_cmpuint(axis_test_irc_file_connections(fx->irc), ==, one->taken ? 1 : 0);
	g_assert_cmpuint(axis_test_irc_file_received(fx->irc), ==, 0);
	/* (Who offered is written after the line was read, and the answer to
	 * the PING above does not wait for that write.) */
	if (one->offered_by != NULL)
		g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT offered_by FROM book_irc", one->offered_by, WAIT));
	else
		assert_q(fx, NULL, "SELECT offered_by FROM book_irc");
	if (g_str_has_prefix(one->state, "waiting"))
		assert_q(fx, "15 The search bot offered a list that Axis does not take: it is larger than 4 MiB.",
			"SELECT round(extract(epoch FROM not_before - now()) / 60) || ' ' || message FROM book_irc_search");
	/* It was dropped, and the bot's own is taken still. */
	if (strncmp(one->state, "asked", 5) == 0) {
		AxisTestIrcOffer good = { "search", LIST, list, 0, NULL, 0, 0, FALSE, 0 };

		axis_test_irc_offer_now(fx->irc, &good);
		g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT state FROM book_irc_search", "listed", WAIT));
	}
	/* Named as the list bot, it is not said to be a stranger any more. */
	if (one->offered_by != NULL) {
		set(fx, NULL, NULL, NULL, one->offered_by);
		assert_q(fx, NULL, "SELECT offered_by FROM book_irc");
	}
}

/* Spec: the words of the bots, without the question that they quote. */
static void
test_list_words(Fixture *fx, gconstpointer data)
{
	gint64 sorry = add_book(fx, "Sorry We're Closed", "Bo Sample");
	g_autoptr(GBytes) list = axis_test_irc_list("!ShelfBot Bo Sample - Sorry We're Closed.epub");
	AxisTestIrcOffer offer = { "search", "SearchBot_results_for_Sorry_We_re_Closed_Sample.txt.zip", list, 0, NULL, 0, 0, FALSE, 0 };
	AxisBooksIrcTuning wait;

	fast(&wait);
	wait.quiet = 60000;
	tune(fx, &wait);
	/* The bot repeats a title that has its own words, and answers late to
	 * another question. */
	start(fx);
	ask(fx, sorry, TRUE);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, ASKS "Sorry We're Closed Sample", WAIT));
	axis_test_irc_say(fx->irc, ":search!s@bots.example.org NOTICE %n :\00304Your search for \002\"Sorry We're Closed Sample\"\002 "
		"has been accepted.");
	axis_test_irc_say(fx->irc, ":search!s@bots.example.org NOTICE %n :Sorry %n, your search for \"Too Many Lanterns Sample\" returned 0 "
		"matches (from 198.51.100.23)");
	axis_test_irc_say(fx->irc, "PING :the-end");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PONG :the-end", WAIT));
	assert_q(fx, "asked", "SELECT state FROM book_irc_search");
	axis_test_irc_offer_now(fx->irc, &offer);
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT state FROM book_irc_search", "listed", WAIT));
	/* The last words are kept, clean, with whose they are, and without Axis's
	 * nickname or the address that the network saw (add-books-module, task
	 * 12.2.2). */
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT said_by || ': ' || said FROM book_irc",
		"search: Sorry Axis, your search for \"Too Many Lanterns Sample\" returned 0 matches (from ***)", WAIT));

	/* Not now: a quarter of an hour, and then once more. */
	axis_test_irc_on_first(fx->irc, 1, ASKED, ":search!s@bots.example.org NOTICE %n :Search denied. Take your earlier list first.");
	ask(fx, fx->book, TRUE);
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT state || ' ' || tries || ' ' || round(extract(epoch FROM not_before -"
		" now()) / 60) FROM book_irc_search ORDER BY id DESC LIMIT 1", "waiting 1 15", WAIT));
	bot_lists(fx, "!ShelfBot " NAME ".epub");
	later(fx, 900);
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT state || ' ' || tries FROM book_irc_search ORDER BY id DESC LIMIT 1",
		"listed 2", WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ASKED), ==, 2);
	/* Nothing was found: an answer, kept as a list is. */
	axis_test_irc_on(fx->irc, ASKS "Copper", SAYS_NOTHING);
	ask(fx, add_book(fx, "Copper Lanterns", "Bo Sample"), TRUE);
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT state FROM book_irc_search ORDER BY id DESC LIMIT 1", "nothing", WAIT));
}

/* Spec: a list that does not come in 10 minutes, whatever the bot said: an
 * hour later once more, three times, then failed; and one that does not arrive
 * whole, or cannot be read. */
static void
test_list_lost(Fixture *fx, gconstpointer data)
{
	guint which = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) list = axis_test_irc_list("!ShelfBot " NAME ".epub");
	g_autoptr(GBytes) broken = g_bytes_new_static("PK\003\004 is no list", 16);
	AxisTestIrcOffer offer = { "search", LIST, which == 3 ? broken : list, 0, NULL, 0, 40, which == 1, 0 };
	AxisBooksIrcTuning wait;
	const gchar *minutes = which == 0 || which == 1 ? "60" : "15";
	guint i;

	if (which == 3)
		offer.stop_after = 0;
	fast(&wait);
	wait.list = 400;
	tune(fx, &wait);
	/* It hears, and gives nothing; stalls; breaks off; or gives what is none. */
	axis_test_irc_on(fx->irc, ASKS, ":search!s@bots.example.org NOTICE %n :Your search has been accepted");
	if (which > 0)
		axis_test_irc_offers(fx->irc, ASKS, 0, &offer);
	start(fx);
	ask(fx, fx->book, TRUE);
	for (i = 0; i < 3; i++) {
		g_autofree gchar *want = i < 2 ? g_strdup_printf("waiting %u %s", i + 1, minutes) : g_strdup_printf("failed 3 %s",
			minutes);

		visit_over(fx);
		assert_q(fx, want, "SELECT state || ' ' || tries || ' ' || round(extract(epoch FROM not_before - now()) / 60)"
			" FROM book_irc_search");
		/* The bot spoke: it is not silent, and the source does not rest. */
		assert_q(fx, "0 true", "SELECT i.silent || ' ' || (s.rest_reason IS NULL) FROM book_irc i JOIN book_source s"
			" ON s.id = i.source_id");
		later(fx, 3600);
		minute(fx);
	}
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 3);
	assert_q(fx, "1", "SELECT count(*) FROM book_event WHERE text LIKE 'IRC was asked for it three times%%'");
}

/* Spec: Nobody answers: three searches in a row to which the search bot says
 * nothing, and the source rests for a day. */
static void
test_nobody_answers(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcTuning wait;
	guint i;

	fast(&wait);
	wait.list = 200;
	tune(fx, &wait);
	/* One that says nothing, one that is answered, and the count begins again. */
	axis_test_irc_on(fx->irc, ASKS "Answered", SAYS_NOTHING);
	for (i = 0; i < 6; i++) {
		g_autofree gchar *title = i == 1 ? g_strdup("Answered Lantern") : g_strdup_printf("Lantern Number %u", i + 100);

		ask(fx, add_book(fx, title, "Bo Sample"), TRUE);
	}
	start(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 5);
	assert_q(fx, "no_answer 24 The search bot did not answer the last three searches.", "SELECT rest_reason || ' ' ||"
		" round(extract(epoch FROM rest_until - now()) / 3600) || ' ' || refusal FROM book_source WHERE kind = 'irc'");
	/* A person is told so, and nothing more is written. */
	{
		g_autofree gchar *why = NULL;
		g_autoptr(GError) error = NULL;
		AxisBooksIrcAsked asked = AXIS_BOOKS_IRC_ASKED_WAITS;

		axis_books_irc_ask(fx->s.books, fx->book, TRUE, TRUE, FALSE, &asked, &why, &error);
		g_assert_no_error(error);
		g_assert_cmpint(asked, ==, AXIS_BOOKS_IRC_ASKED_NOT);
		g_assert_cmpstr(why, ==, "The search bot did not answer the last three searches. See Book sources.");
	}
	/* The searches wait, and go on when the day is over. */
	axis_test_irc_on(fx->irc, ASKS, SAYS_NOTHING);
	later(fx, 86400);
	minute(fx);
	visit_over(fx);
	assert_q(fx, "6", "SELECT count(*) FROM book_irc_search WHERE state = 'nothing'");
}

/* Spec: The list arrives: its releases are judged as any, and the book's
 * search is made once more; also when one of it runs as it arrives. */
static void
test_list_arrives(Fixture *fx, gconstpointer data)
{
	g_autoptr(GString) lines = g_string_new("!ShelfBot " NAME " (Retail).epub  ::INFO:: 1.3MB\r\n"
		"!LanternServ " NAME " (Retail).epub  ::INFO:: 1.31MB\r\n"
		"!ShelfBot Bo Sample - Copper Lanterns.epub  ::INFO:: 1.3MB\r\n"
		"!ShelfBot " NAME ".rar ::INFO:: 5MB\r\n");
	g_autofree gchar *longest = g_strnfill(350 - 10 - 5 - (gsize)strlen(NAME) - 3, 'x');

	be_real(fx);
	/* A line of 350 bytes makes a release whose row passes the checks. */
	g_string_append_printf(lines, "!ShelfBot " NAME " - %s.epub\r\n", longest);
	bot_lists(fx, lines->str);
	g_assert_cmpstr(look_for(fx, "list").outcome, ==, "listed");
	assert_q(fx, "0", "SELECT count(*) FROM book_candidate");
	/* The same search runs as the list arrives, and has read IRC's part. */
	axis_test_db_exec(fx->s.t->db, "INSERT INTO job (kind, queue, max_attempts, state, dedupe_key, payload, lease_token,"
		" lease_expires_at, started_at, attempts) SELECT 'books.search', 'other', 2, 'running', 'books.search:' || id || ':list',"
		" '{}', gen_random_uuid(), now() + interval '1 hour', now(), 1 FROM book");
	start(fx);
	visit_over(fx);
	assert_q(fx, "listed true 4", "SELECT state || ' ' || for_list || ' ' || n_kept FROM book_irc_search");
	minute(fx);
	assert_q(fx, "t", "SELECT for_list FROM book_irc_search");
	/* It has ended: the search is made. */
	axis_test_db_exec(fx->s.t->db, "DELETE FROM job WHERE dedupe_key LIKE 'books.search:%:list'");
	minute(fx);
	assert_q(fx, "f", "SELECT for_list FROM book_irc_search");
	assert_q(fx, "list", "SELECT payload->>'cause' FROM job WHERE kind = 'books.search' ORDER BY id DESC LIMIT 1");

	/* What it lists, judged by the profile. */
	g_assert_cmpstr(look_for(fx, "list").outcome, ==, "listed");
	assert_q(fx, "3 1 IRC direct", "SELECT count(*) || ' ' || count(*) FILTER (WHERE accepted) || ' ' || min(indexer) || ' ' ||"
		" min(protocol) FROM book_candidate WHERE search_id = (SELECT max(id) FROM book_search)");
	assert_q(fx, NAME " (Retail) (epub)", "SELECT split_part(name, ' [irc ', 1) FROM book_candidate WHERE accepted");
	assert_q(fx, "300", "SELECT max(char_length(name)) FROM book_source_release");
	/* Several bots are one release, and a use of the kind that counts for no
	 * limit. */
	assert_q(fx, "2", "SELECT count(*) FROM book_source_release r, jsonb_object_keys(r.fields) k WHERE k LIKE 'line%%'"
		" AND r.name LIKE '%%(Retail)%%'");
	assert_q(fx, "search 1,kept 1", "SELECT string_agg(kind || ' ' || n, ',' ORDER BY kind DESC) FROM (SELECT kind, count(*) AS n"
		" FROM book_source_use GROUP BY kind) k");
}

/* The same for a search that may grab: one that runs as the list arrives has
 * read IRC's part already, and another is made when it has ended. */
static void
test_list_arrives_for_grab(Fixture *fx, gconstpointer data)
{
	be_real(fx);
	bot_lists(fx, "!ShelfBot " NAME ".epub");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO job (kind, queue, max_attempts, state, dedupe_key, payload, lease_token,"
		" lease_expires_at, started_at, attempts) SELECT 'books.search', 'other', 2, 'running', 'books.search:' || id, '{}',"
		" gen_random_uuid(), now() + interval '1 hour', now(), 1 FROM book");
	g_assert_cmpint(ask(fx, fx->book, FALSE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	start(fx);
	later(fx, 3600);
	minute(fx);
	visit_over(fx);
	assert_q(fx, "listed true", "SELECT state || ' ' || for_grab FROM book_irc_search");
	minute(fx);
	assert_q(fx, "t", "SELECT for_grab FROM book_irc_search");
	axis_test_db_exec(fx->s.t->db, "DELETE FROM job WHERE kind = 'books.search'");
	minute(fx);
	assert_q(fx, "f", "SELECT for_grab FROM book_irc_search");
	assert_q(fx, "arrived", "SELECT payload->>'cause' FROM job WHERE kind = 'books.search'");
}

/* What the old channel answered is no answer of the new one: neither a list
 * nor "nothing found". */
static void
test_another_channel_answers(Fixture *fx, gconstpointer data)
{
	axis_test_irc_on(fx->irc, ASKS, SAYS_NOTHING);
	be_asked(fx);
	visit_over(fx);
	assert_q(fx, "nothing", "SELECT state FROM book_irc_search");
	g_assert_cmpint(ask(fx, fx->book, TRUE), ==, AXIS_BOOKS_IRC_ASKED_KEPT);
	set(fx, NULL, NULL, "#another", NULL);
	g_assert_cmpint(ask(fx, fx->book, TRUE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PRIVMSG #another :@search " QUESTION, WAIT));
}

/* Spec: "arrived" brings a book's next search forward and never back, and is
 * none of the twenty; and the book that has a grab by then is not searched. */
static void
test_arrived(Fixture *fx, gconstpointer data)
{
	be_real(fx);
	bot_lists(fx, "!ShelfBot Bo Sample - Copper Lanterns.epub");
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "nothing_found");
	start(fx);
	later(fx, 3600);
	minute(fx);
	visit_over(fx);
	assert_q(fx, "arrived", "SELECT payload->>'cause' FROM job WHERE kind = 'books.search' ORDER BY id DESC LIMIT 1");
	axis_test_db_exec(fx->s.t->db, "UPDATE book SET next_search_at = date_trunc('day', now()) + interval '3 days', search_floor_s ="
		" 7200, searches_unfound = 4");
	/* Nothing acceptable in it: nothing moves, and the channel is not asked for
	 * what it has answered. */
	g_assert_cmpstr(look_for(fx, "arrived").outcome, ==, "none_acceptable");
	assert_q(fx, "true 7200 4", "SELECT (next_search_at = date_trunc('day', now()) + interval '3 days') || ' ' || search_floor_s"
		" || ' ' || searches_unfound FROM book");
	assert_q(fx, "t", "SELECT text LIKE 'Search after a source''s list came. %%' FROM book_event WHERE kind = 'searched'"
		" ORDER BY id DESC LIMIT 1");
	/* One that waits for a source brings it forward: here the day's files are
	 * used up. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET list = '!ShelfBot " NAME ".epub' || chr(10), n_kept = 1");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'fetch' FROM book_source,"
		" generate_series(1, 45) WHERE kind = 'irc'");
	g_assert_cmpstr(look_for(fx, "arrived").outcome, ==, "waiting");
	assert_q(fx, "t", "SELECT next_search_at <= greatest(date_trunc('day', now() AT TIME ZONE 'UTC') + interval '1 day',"
		" (now() AT TIME ZONE 'UTC') + interval '61 minutes') AT TIME ZONE 'UTC' FROM book");
	/* Later than it is due already: it stays due. */
	axis_test_db_exec(fx->s.t->db, "UPDATE book SET next_search_at = NULL");
	g_assert_cmpstr(look_for(fx, "arrived").outcome, ==, "waiting");
	assert_q(fx, NULL, "SELECT next_search_at FROM book");
	assert_q(fx, "0", "SELECT count(*) FROM book_irc_search WHERE state = 'waiting'");
}

/* ── What is left when no visit runs ────────────────────────────── */

/* A fetch of a file from IRC that waits; its id. */
static gchar *
add_fetch(
	Fixture     *fx,
	const gchar *state
){
	return axis_test_sources_q(&fx->s, "INSERT INTO book_source_fetch (source_id, source_name, revision, release_name, file_key,"
		" max_bytes, state, fields) SELECT id, name, revision, 'Ann Example - The Saltmere Ledger (epub) [irc aaaaaaaa]',"
		" 'id:' || repeat('a', 64), 1000000, '%s', '{\"line1\": \"!ShelfBot Ann Example - The Saltmere Ledger.epub\"}'"
		" FROM book_source WHERE kind = 'irc' RETURNING id", state);
}

typedef struct
{
	const gchar *sql;	/* nullable */
	const gchar *fetch;	/* what became of it: state, fault, counted */
	const gchar *says;	/* nullable */
	const gchar *search;	/* what became of a search that waited */
} Settled;

static const Settled settled[] = {
	{ "UPDATE book_source SET enabled = false WHERE kind = 'irc'", "failed source false", "IRC was switched off meanwhile.",
	  "failed" },
	{ "UPDATE book_source SET revision = revision + 1 WHERE kind = 'irc'", "failed source false", "IRC was changed since it listed "
	  "this release: it has another network, channel or search bot. The next search asks it anew.", "failed" },
	{ "UPDATE book_source SET rest_reason = 'refused', rest_until = 'infinity', refusal = 'Removed.' WHERE kind = 'irc'",
	  "failed source false", "Removed. Nothing is sent until you act.", "failed" },
	{ "UPDATE book_source SET rest_reason = 'certificate', rest_until = 'infinity', refusal = 'Not known.' WHERE kind = 'irc'",
	  "failed source false", "Not known. Nothing is sent until you act.", "waiting" },
	{ "UPDATE book_source SET rest_reason = 'no_answer', rest_until = now() + interval '30 minutes', refusal = 'No answer.'"
	  " WHERE kind = 'irc'", "failed source false", NULL, "waiting" },
	/* A quarter of an hour is waited out. */
	{ "UPDATE book_source SET rest_reason = 'no_answer', rest_until = now() + interval '14 minutes', refusal = 'No answer.'"
	  " WHERE kind = 'irc'", "queued - false", NULL, "waiting" },
	{ "INSERT INTO book_source_use (source_id, kind) SELECT id, 'fetch' FROM book_source, generate_series(1, 45)"
	  " WHERE kind = 'irc'", "failed source false", NULL, "waiting" },
	{ "UPDATE book_source_fetch SET created_at = now() - interval '25 hours'", "failed source false",
	  "No bot of the channel gave the file within a day.", "waiting" },
	/* The outbound interface is down. */
	{ NULL, "failed here false", "Nothing was sent to IRC: the outbound interface axisnone0 does not exist.", "waiting" }
};

/* Spec: a fetch waits and no visit runs, and the source cannot give it any
 * more: it fails with the right fault, and nothing is on a blocklist. */
static void
test_settle(Fixture *fx, gconstpointer data)
{
	const Settled *one = &settled[GPOINTER_TO_UINT(data)];
	g_autofree gchar *id = add_fetch(fx, "queued");
	AxisOutboundTarget target;

	ask(fx, fx->book, TRUE);
	axis_test_db_exec(fx->s.t->db, "DELETE FROM job WHERE kind = 'books.irc'");
	if (one->sql != NULL) {
		axis_test_db_exec(fx->s.t->db, one->sql);
	} else {
		g_autofree gchar *problem = NULL;

		g_assert_true(axis_outbound_target_parse("axisnone0", &target, &problem));
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
		axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	}
	minute(fx);
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	assert_q(fx, one->fetch, "SELECT state || ' ' || coalesce(fault, '-') || ' ' || counted FROM book_source_fetch WHERE id = %s", id);
	if (one->says != NULL)
		assert_q(fx, one->says, "SELECT message FROM book_source_fetch WHERE id = %s", id);
	assert_q(fx, one->search, "SELECT state FROM book_irc_search");
	assert_q(fx, "0", "SELECT count(*) FROM book_blocklist");
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 0);
}

/* IRC's part of the minute fails, and the other sources are tidied all the
 * same. */
static void
test_tidy_without_irc(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;

	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind, used_at) SELECT id, 'search', now() - interval"
		" '9 days' FROM book_source");
	axis_test_db_exec(fx->s.t->db, "ALTER TABLE book_irc_search RENAME TO book_irc_search_gone");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	g_assert_false(axis_books_sources_tidy(fx->s.books, &error));
	g_assert_nonnull(error);
	assert_q(fx, "0", "SELECT count(*) FROM book_source_use");
}

/* Spec: IRC while the outbound interface is down: no visit begins, nothing is
 * held against anybody, and the search goes when it is up again.  (That the
 * connections themselves are refused is
 * /outbound/book-sources/irc-interface-down in test-outbound.c.) */
static void
test_interface_down(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *problem = NULL;
	AxisOutboundTarget target;

	axis_test_irc_on(fx->irc, ASKS, SAYS_NOTHING);
	g_assert_true(axis_outbound_target_parse("axisnone0", &target, &problem));
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	start(fx);
	/* A click queues a visit, which finds that nothing can be sent; and no
	 * minute queues another. */
	g_assert_cmpint(ask(fx, fx->book, TRUE), ==, AXIS_BOOKS_IRC_ASKED_WAITS);
	visit_over(fx);
	minute(fx);
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 0);
	assert_q(fx, "waiting 0", "SELECT state || ' ' || tries FROM book_irc_search");
	assert_q(fx, "0 true", "SELECT i.failures || ' ' || (s.rest_reason IS NULL) FROM book_irc i JOIN book_source s"
		" ON s.id = i.source_id");
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	minute(fx);
	visit_over(fx);
	assert_q(fx, "nothing", "SELECT state FROM book_irc_search");
}

/* Spec: a row left asked, or in hand, by a crash, with the source off. */
static void
test_settle_left(Fixture *fx, gconstpointer data)
{
	gboolean off = data != NULL;
	g_autofree gchar *id = add_fetch(fx, "fetching");

	ask(fx, fx->book, TRUE);
	axis_test_db_exec(fx->s.t->db, "DELETE FROM job WHERE kind = 'books.irc'");
	axis_test_db_exec(fx->s.t->db, "UPDATE book_irc_search SET state = 'asked', asked_at = now(), tries = 1");
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_irc_request (source_id, fetch_id, file_key, bot, line, state, offered_at,"
		" size_bytes) SELECT source_id, id, file_key, 'shelfbot', fields->>'line1', 'taking', now(), 100 FROM book_source_fetch");
	if (off)
		switch_to(fx, FALSE);
	minute(fx);
	assert_q(fx, "ended lost", "SELECT state || ' ' || outcome FROM book_irc_request");
	assert_q(fx, off ? "failed source" : "queued -", "SELECT state || ' ' || coalesce(fault, '-') FROM book_source_fetch");
	assert_q(fx, off ? "failed" : "waiting", "SELECT state FROM book_irc_search");
	/* It is held against nobody. */
	{
		g_autoptr(GError) error = NULL;
		g_autoptr(AxisBooksIrcBots) bots = axis_books_irc_bots_new(fx->s.books, fx->source, &error);

		g_assert_no_error(error);
		g_assert_true(axis_books_irc_bot_may(bots, "ShelfBot",
			"id:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NULL));
	}
}

/* What a book has that wants no search any more. */
static const gchar *const unwanted[] = {
	"DELETE FROM book",
	"INSERT INTO book_grab (book_id, release_name, protocol, name_key) SELECT id, 'x', 'torrent', 'x' FROM book",
	"WITH f AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec, ctime_nsec,"
	" inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation, last_seen_generation, changed_generation)"
	" SELECT b.root_id, r.volume_id, 'a.epub', 'book', 1000, 1, 0, 1, 0, 7001, 1, false, false, false, 1, 1, 1 FROM book b"
	" JOIN library_root r ON r.id = b.root_id RETURNING id) INSERT INTO book_file (book_id, file_id, format, size_bytes, came)"
	" SELECT b.id, f.id, 'epub', 1000, 'hand' FROM book b, f",
	"INSERT INTO book_handover (book_id, root_id, volume_id, folder, folder_name, name, format, size_bytes, inode, sha256)"
	" SELECT b.id, b.root_id, r.volume_id, 'ingest', 'Ingest', 'a.epub', 'epub', 1000, 1, repeat('a', 64) FROM book b"
	" JOIN library_root r ON r.id = b.root_id",
	"UPDATE book SET monitored = false"
};

/* Spec: A search whose book is gone, has a file, a hand-over or an open grab,
 * or is not monitored, ends without a message. */
static void
test_settle_unwanted(Fixture *fx, gconstpointer data)
{
	guint which = GPOINTER_TO_UINT(data);

	ask(fx, fx->book, FALSE);
	later(fx, 3600);
	axis_test_db_exec(fx->s.t->db, unwanted[which]);
	start(fx);
	minute(fx);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 0);
	assert_q(fx, "failed 0", "SELECT state || ' ' || tries FROM book_irc_search");
	/* And none is written for one that has it. */
	if (which > 0) {
		g_assert_cmpint(ask(fx, fx->book, FALSE), ==, AXIS_BOOKS_IRC_ASKED_NOT);
		/* A person may still look for a book that is not monitored. */
		g_assert_cmpint(ask(fx, fx->book, TRUE), ==, which == 4 ? AXIS_BOOKS_IRC_ASKED_WAITS : AXIS_BOOKS_IRC_ASKED_NOT);
	}
}

/* ── The files ──────────────────────────────────────────────────── */

#define FILE_NAME NAME ".epub"

/* A list that answers the book's question, as if it had come a moment ago. */
static void
keep_list(
	Fixture     *fx,
	const gchar *lines
){
	g_auto(GStrv) parts = g_strsplit(lines, "'", -1);
	g_autofree gchar *quoted = g_strjoinv("''", parts);
	guint n = 0;
	const gchar *p;
	g_autofree gchar *sql = NULL;

	for (p = lines; *p != '\0'; p++)
		n += *p == '\n';
	sql = g_strdup_printf("INSERT INTO book_irc_search (source_id, revision, book_id, question, question_key, person, state, tries,"
		" ended_at, list, n_lines, n_kept) SELECT s.id, s.revision, b.id, '" QUESTION "', 'thesaltmereledgerexample', true,"
		" 'listed', 1, now() - interval '1 second', '%s', %u, %u FROM book_source s, book b WHERE s.kind = 'irc'", quoted, n, n);
	axis_test_db_exec(fx->s.t->db, sql);
}

/* The book, a list in which @bots (a space between) have its file, of the
 * size that @file is, and the file grabbed: it waits for the visit. */
static void
be_grabbed(
	Fixture     *fx,
	GBytes      *file,
	const gchar *bots
){
	g_auto(GStrv) names = g_strsplit(bots, " ", -1);
	g_autoptr(GString) lines = g_string_new(NULL);
	guint i;

	be_real(fx);
	for (i = 0; names[i] != NULL; i++)
		g_string_append_printf(lines, "!%s " FILE_NAME "  ::INFO:: %.2fKB\n", names[i], (gdouble)g_bytes_get_size(file) / 1024.0);
	keep_list(fx, lines->str);
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "grabbed");
	assert_q(fx, "queued", "SELECT state FROM book_source_fetch");
}

/* @nick gives @file when it is asked, as @change (nullable) says. */
static void
bot_gives(
	Fixture                *fx,
	const gchar            *nick,
	GBytes                 *file,
	guint                   times,
	const AxisTestIrcOffer *change
){
	AxisTestIrcOffer offer = { NULL, NULL, NULL, 0, NULL, 0, 0, FALSE, 0 };
	g_autofree gchar *match = g_strdup_printf("PRIVMSG #shelf :!%s ", nick);

	if (change != NULL)
		offer = *change;
	offer.nick = nick;
	if (offer.name == NULL)
		offer.name = "Ann_Example_-_The_Saltmere_Ledger.epub";
	if (offer.file == NULL)
		offer.file = file;
	axis_test_irc_offers(fx->irc, match, times, &offer);
}

/* What was asked of whom, and what came of it: "shelfbot taken, ...". */
#define REQUESTS "SELECT string_agg(bot || ' ' || coalesce(outcome, state), ', ' ORDER BY id) FROM book_irc_request"
#define FETCH    "SELECT state || ' ' || coalesce(fault, '-') || ' ' || counted FROM book_source_fetch ORDER BY id LIMIT 1"

/* Nothing of IRC's is on a blocklist, and nothing of its is left on the
 * disk's work area. */
static void
assert_clean(Fixture *fx)
{
	g_autofree gchar *path = g_build_filename(fx->s.disk, AXIS_VOLUME_WORK_DIR, NULL);
	g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);

	assert_q(fx, "0", "SELECT count(*) FROM book_blocklist");
	assert_q(fx, "0", "SELECT count(*) FROM book_source_way");
	if (dir != NULL)
		g_assert_cmpstr(g_dir_read_name(dir), ==, NULL);
	g_assert_cmpuint(axis_test_irc_file_received(fx->irc), ==, 0);
}

/* The other sources go on as they are while IRC is on: of two equal releases
 * IRC's is the last, though its name is the first; the one from the shelf is
 * fetched over HTTP as ever, by its own job; and nobody in the channel is
 * asked. */
static void
test_beside_others(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = axis_test_sources_definition(fx->s.host, 20, NULL);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autofree gchar *result = axis_test_sources_result("The Saltmere Ledger", "Ann Example", "s1", "epub",
		(gint64)g_bytes_get_size(file), NULL);
	g_autofree gchar *line = g_strdup_printf("!ShelfBot " FILE_NAME "  ::INFO:: %.2fKB\n", (gdouble)g_bytes_get_size(file) /
		1024.0);

	be_real(fx);
	(void)axis_test_sources_install(&fx->s, text, TRUE);
	axis_test_sources_lists(&fx->s, result);
	axis_test_sources_gives(&fx->s, "s1", file, "application/epub+zip");
	keep_list(fx, line);
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "grabbed");
	assert_q(fx, "IRC,Public Shelf", "SELECT string_agg(s.name, ',' ORDER BY s.name) FROM book_source_release r JOIN book_source s"
		" ON s.id = r.source_id");
	assert_q(fx, "direct Public Shelf", "SELECT protocol || ' ' || indexer FROM book_grab");
	assert_q(fx, "1 0", "SELECT count(*) FILTER (WHERE kind = 'books.fetch') || ' ' || count(*) FILTER (WHERE kind = 'books.irc')"
		" FROM job");
	start(fx);
	axis_test_sources_settle(&fx->s);
	assert_q(fx, "fetched - false", FETCH);
	g_assert_cmpuint(axis_test_plex_count(fx->s.site, "/files/s1"), ==, 1);
	g_assert_cmpuint(axis_test_irc_connections(fx->irc), ==, 0);
}

/* Spec: From a bot to the library: the line is sent as listed, the file is
 * received, counted, checked, named from its title and authors and imported,
 * and nothing is sent on the connection to the bot. */
static void
test_file(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autoptr(GError) error = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *filed = NULL;
	g_autofree gchar *import = NULL;
	AxisImportReport report;
	AxisTestIrcOffer offer = { "ShelfBot", FILE_NAME, file, 0, NULL, 0, 0, FALSE, 0 };

	be_grabbed(fx, file, "ShelfBot LanternServ");
	/* It has no job of its own, and waits for the visit, which the grab
	 * queued. */
	assert_q(fx, "0", "SELECT count(*) FROM job WHERE kind = 'books.fetch'");
	assert_q(fx, "1", "SELECT count(*) FROM job WHERE kind = 'books.irc'");
	assert_q(fx, "direct IRC", "SELECT protocol || ' ' || indexer FROM book_grab");
	start(fx);
	line = g_strdup_printf("PRIVMSG #shelf :!ShelfBot " FILE_NAME "  ::INFO:: %.2fKB", (gdouble)g_bytes_get_size(file) / 1024.0);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, line, WAIT));
	/* The download says who was asked, and when. */
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT message LIKE 'Asked ShelfBot at __:__ UTC. A bot may keep a request"
		" in its queue for a while.' AND state = 'queued' FROM download", "t", WAIT));
	axis_test_irc_say(fx->irc, ":ShelfBot!s@bots.example.org NOTICE %n :You are number 1 in the queue");
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT spoke FROM book_irc_request", "t", WAIT));
	axis_test_irc_offer_now(fx->irc, &offer);
	axis_test_sources_settle(&fx->s);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 1);
	g_assert_cmpuint(axis_test_irc_file_connections(fx->irc), ==, 1);
	g_assert_cmpuint(axis_test_irc_file_received(fx->irc), ==, 0);
	assert_q(fx, "shelfbot taken", REQUESTS);
	assert_q(fx, "fetch", "SELECT string_agg(kind, ',') FROM book_source_use WHERE kind <> 'kept'");
	assert_q(fx, "fetched true epub true", "SELECT state || ' ' || folder || ' ' || format || ' ' || (done_bytes = size_bytes)"
		" FROM book_source_fetch");
	folder = axis_test_sources_q(&fx->s, "SELECT rel_path FROM download WHERE state = 'completed'");
	path = g_build_filename(fx->s.disk, folder, "The Saltmere Ledger - Ann Example.epub", NULL);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	import = axis_test_sources_q(&fx->s, "SELECT id FROM import WHERE module = 'books' AND state = 'waiting'");
	memset(&report, 0, sizeof(report));
	axis_import_run(fx->s.import, g_ascii_strtoll(import, NULL, 10), NULL, &report, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(report.state, ==, "imported");
	filed = g_build_filename(fx->s.disk, "books", "Ann Example", "The Saltmere Ledger",
		"The Saltmere Ledger - Ann Example.epub", NULL);
	g_assert_true(g_file_test(filed, G_FILE_TEST_IS_REGULAR));
	axis_test_sources_settle(&fx->s);
	assert_clean(fx);
}

/* From nothing acceptable to a filed book without a person: the scheduler's
 * search, the channel's list, the search that it asks for, the grab and the
 * file. */
static void
test_by_itself(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();

	be_real(fx);
	bot_lists(fx, "!GateServ " NAME " (Retail).epub\r\n!ShelfBot " NAME ".pdf ::INFO:: 4MB");
	{
		AxisTestIrcOffer change = { NULL, NAME " (Retail).epub", NULL, 0, NULL, 0, 0, FALSE, 0 };

		bot_gives(fx, "GateServ", file, 0, &change);
	}
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "nothing_found");
	later(fx, 3600);
	axis_test_sources_start_queue_searching(&fx->s);
	minute(fx);
	g_assert_true(minutes_until(fx, "SELECT state FROM book_source_fetch", "fetched"));
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 2);
	assert_q(fx, "arrived grabbed", "SELECT cause || ' ' || outcome FROM book_search ORDER BY id DESC LIMIT 1");
	assert_q(fx, "gateserv taken", REQUESTS);
}

/* Offers that nobody asked for. */
static const AxisTestIrcOffer unasked[] = {
	{ "LanternServ", FILE_NAME, NULL, 0, NULL, 0, 0, FALSE, 0 },
	{ "ShelfBot", "Ann Example - Copper Lanterns.epub", NULL, 0, NULL, 0, 0, FALSE, 0 },
	{ "ShelfBot", NAME ".mobi", NULL, 0, NULL, 0, 0, FALSE, 0 },
	{ "ShelfBot", LIST, NULL, 0, NULL, 0, 0, FALSE, 0 },
	{ "Keeper", "../../" FILE_NAME, NULL, 0, NULL, 0, 0, FALSE, 0 }
};

/* Spec: An offer not asked for: from another nickname, and of another name: no
 * answer, no connection, nothing written, and the request stays in hand; and
 * one after its time. */
static void
test_offer_not_asked(Fixture *fx, gconstpointer data)
{
	guint which = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	AxisBooksIrcTuning wait;
	guint sent;

	be_grabbed(fx, file, "ShelfBot");
	if (which == G_N_ELEMENTS(unasked)) {
		fast(&wait);
		wait.silent = 150;
		wait.quiet = 60000;
		tune(fx, &wait);
	}
	start(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PRIVMSG", WAIT));
	if (which == G_N_ELEMENTS(unasked)) {
		AxisTestIrcOffer late = { "ShelfBot", FILE_NAME, file, 0, NULL, 0, 0, FALSE, 0 };

		g_assert_true(axis_test_wait_query(fx->s.t->db, REQUESTS, "shelfbot silent", WAIT));
		axis_test_irc_offer_now(fx->irc, &late);
	} else {
		AxisTestIrcOffer offer = unasked[which];

		offer.file = file;
		axis_test_irc_offer_now(fx->irc, &offer);
	}
	sent = axis_test_irc_count(fx->irc, "");
	axis_test_irc_say(fx->irc, "PING :the-end");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PONG :the-end", WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ""), ==, sent + 1);
	g_assert_cmpuint(axis_test_irc_file_connections(fx->irc), ==, 0);
	assert_q(fx, "f", "SELECT folder FROM book_source_fetch");
	assert_clean(fx);
	if (which < G_N_ELEMENTS(unasked)) {
		AxisTestIrcOffer good = { "ShelfBot", FILE_NAME, file, 0, NULL, 0, 0, FALSE, 0 };

		assert_q(fx, "shelfbot asked", REQUESTS);
		axis_test_irc_offer_now(fx->irc, &good);
		axis_test_sources_settle(&fx->s);
		assert_q(fx, "shelfbot taken", REQUESTS);
	}
}

/* The last file of a day is with a bot: that the day's number is reached gives
 * up only what nobody was asked for. */
static void
test_last_file_of_the_day(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autoptr(AxisBooksIrc) irc = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestIrcOffer offer = { "ShelfBot", FILE_NAME, NULL, 0, NULL, 0, 0, FALSE, 0 };
	guint i;

	offer.file = file;
	axis_test_db_exec(fx->s.t->db, "INSERT INTO book_source_use (source_id, kind) SELECT id, 'fetch' FROM book_source,"
		" generate_series(1, 44) WHERE kind = 'irc'");
	be_grabbed(fx, file, "ShelfBot LanternServ");
	start(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PRIVMSG", WAIT));
	assert_q(fx, "45", "SELECT count(*) FROM book_source_use WHERE kind = 'fetch'");
	/* (Another fetch, of which no bot has a request.) */
	g_free(add_fetch(fx, "queued"));
	irc = load(fx);
	for (i = 0; i < 5; i++) {
		g_assert_true(axis_books_irc_settle(fx->s.books, irc, FALSE, &error));
		g_assert_no_error(error);
	}
	axis_test_pump_for(200);
	assert_q(fx, "queued failed", "SELECT string_agg(state, ' ' ORDER BY id) FROM book_source_fetch");
	assert_q(fx, "shelfbot asked", REQUESTS);
	axis_test_irc_offer_now(fx->irc, &offer);
	g_assert_true(axis_test_wait_query(fx->s.t->db, REQUESTS, "shelfbot taken", WAIT));
	assert_q(fx, "fetched", "SELECT state FROM book_source_fetch ORDER BY id LIMIT 1");
}

/* A second offer for one request, whatever it is: the file that is coming goes
 * on. */
static void
test_offer_twice(Fixture *fx, gconstpointer data)
{
	static const gint64 sizes[] = { 0, 4000000 };	/* as good as the first; and of another size */
	g_autoptr(GBytes) file = axis_test_sources_epub();
	AxisTestIrcOffer slow = { NULL, NULL, NULL, 0, NULL, 0, 12000, TRUE, 0 };
	guint i;

	be_grabbed(fx, file, "ShelfBot");
	bot_gives(fx, "ShelfBot", file, 1, &slow);
	start(fx);
	g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT state || ' ' || (done_bytes IS NOT NULL) FROM book_source_fetch",
		"fetching true", WAIT));
	for (i = 0; i < G_N_ELEMENTS(sizes); i++) {
		AxisTestIrcOffer again = { "ShelfBot", FILE_NAME, NULL, 0, NULL, 0, 0, FALSE, 0 };

		again.file = file;
		again.size = sizes[i];
		axis_test_irc_offer_now(fx->irc, &again);
	}
	axis_test_irc_say(fx->irc, "PING :the-end");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "PONG :the-end", WAIT));
	assert_q(fx, "shelfbot taking", REQUESTS);
	axis_test_pump_for(100);
	g_assert_cmpuint(axis_test_irc_file_connections(fx->irc), ==, 1);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 1);
}

/* An offer that Axis refuses, how the request ends, and what the row says. */
typedef struct
{
	AxisTestIrcOffer  change;
	const gchar      *outcome;
	const gchar      *says;
} BadOffer;

static const BadOffer bad_offers[] = {
	{ { NULL, NULL, NULL, 0, NULL, -1, 0, FALSE, 0 }, "bad_offer", "*passive offer*" },
	{ { NULL, NULL, NULL, 0, "167772161", 5000, 0, FALSE, 0 }, "bad_offer",
	  "ShelfBot offered the file at an address that is not public." },
	{ { NULL, NULL, NULL, 0, "2001:db8::7", 5000, 0, FALSE, 0 }, "bad_offer", "ShelfBot offered the file in a way that*" },
	{ { NULL, NULL, NULL, 0, NULL, 80, 0, FALSE, 0 }, "bad_offer", "ShelfBot offered the file in a way that*" },
	{ { NULL, NULL, NULL, -1, NULL, 0, 0, FALSE, 0 }, "bad_offer", "ShelfBot offered the file in a way that*" },
	{ { NULL, NULL, NULL, 4000000, NULL, 0, 0, FALSE, 0 }, "bad_file", "ShelfBot offered a file that is not of about*" },
	{ { NULL, NULL, NULL, G_GINT64_CONSTANT(4000000000), NULL, 0, 0, FALSE, 0 }, "bad_file",
	  "ShelfBot offered a file that is larger than the format profile takes." }
};

/* Spec: A passive offer, an address that is not public or is no number of 32
 * bits, a low port: no connection, and the next bot is asked. */
static void
test_bad_offer(Fixture *fx, gconstpointer data)
{
	const BadOffer *one = &bad_offers[GPOINTER_TO_UINT(data)];
	g_autoptr(GBytes) file = axis_test_sources_epub();
	g_autofree gchar *want = g_strdup_printf("shelfbot %s, lanternserv taken", one->outcome);
	g_autofree gchar *says = NULL;

	be_grabbed(fx, file, "ShelfBot LanternServ");
	bot_gives(fx, "ShelfBot", file, 0, &one->change);
	bot_gives(fx, "LanternServ", file, 0, NULL);
	start(fx);
	axis_test_sources_settle(&fx->s);
	visit_over(fx);
	assert_q(fx, want, REQUESTS);
	/* (One connection: to the bot that was asked next.) */
	g_assert_cmpuint(axis_test_irc_file_connections(fx->irc), ==, 1);
	says = axis_test_sources_q(&fx->s, "SELECT message FROM book_irc_request ORDER BY id LIMIT 1");
	if (!g_pattern_match_simple(one->says, says))
		g_error("the row says \"%s\"", says);
	assert_q(fx, "0", "SELECT count(*) FROM book_blocklist");
	g_assert_cmpuint(axis_test_irc_file_received(fx->irc), ==, 0);
}

/* Spec: Larger than it said: nothing past the offered size is read, and an EPUB
 * that is cut short is found before the import. */
static void
test_larger_than_said(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	gint64 size = (gint64)g_bytes_get_size(file);
	AxisTestIrcOffer more = { NULL, NULL, NULL, 0, NULL, 0, 0, FALSE, 500000 };
	AxisTestIrcOffer cut = { NULL, NULL, NULL, 0, NULL, 0, 0, FALSE, 0 };

	/* The first says less than it gives; the second goes on past what it
	 * said. */
	cut.size = size * 2 / 3;
	be_grabbed(fx, file, "ShelfBot LanternServ");
	bot_gives(fx, "ShelfBot", file, 0, &cut);
	bot_gives(fx, "LanternServ", file, 0, &more);
	start(fx);
	axis_test_sources_settle(&fx->s);
	visit_over(fx);
	assert_q(fx, "shelfbot bad_file, lanternserv taken", REQUESTS);
	assert_q(fx, "t", "SELECT message LIKE 'The file that ShelfBot gave cannot be read as EPUB: %%' FROM book_irc_request ORDER BY id"
		" LIMIT 1");
	{
		g_autofree gchar *want = int_text(size);

		assert_q(fx, want, "SELECT size_bytes FROM book_source_fetch");
	}
	assert_q(fx, "completed", "SELECT state FROM download");
}

/* Spec: A transfer that breaks, stalls or takes too long: the same bot once
 * more, five minutes later, from the start, and then the next. */
static void
test_broken_transfer(Fixture *fx, gconstpointer data)
{
	guint which = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	AxisTestIrcOffer change = { NULL, NULL, NULL, 0, NULL, 0, 12000, which > 0, 0 };
	AxisBooksIrcTuning wait;

	fast(&wait);
	if (which == 1)
		wait.idle = 200;
	if (which == 2)
		wait.file = 300;
	wait.quiet = 60000;
	tune(fx, &wait);
	/* (A port where nobody listens any more.) */
	if (which == 3)
		change.port = 1;
	be_grabbed(fx, file, "ShelfBot LanternServ");
	if (which == 3) {
		g_autoptr(GSocketListener) listener = g_socket_listener_new();
		guint16 port = g_socket_listener_add_any_inet_port(listener, NULL, NULL);

		g_socket_listener_close(listener);
		change.port = port;
	}
	bot_gives(fx, "ShelfBot", file, 0, &change);
	bot_gives(fx, "LanternServ", file, 0, NULL);
	start(fx);
	g_assert_true(axis_test_wait_query(fx->s.t->db, REQUESTS, "shelfbot broke", WAIT));
	assert_q(fx, "queued", "SELECT state FROM book_source_fetch");
	/* What came of it is gone, and nobody is asked before its time. */
	assert_clean(fx);
	axis_test_pump_for(300);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 1);
	later(fx, 300);
	g_assert_true(axis_test_wait_query(fx->s.t->db, REQUESTS, "shelfbot broke, shelfbot broke, lanternserv taken", WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 3);
	assert_q(fx, "0", "SELECT count(*) FROM book_blocklist");
}

/* Spec: every row of the two tables of faults: nothing from IRC is ever on the
 * blocklist. */
typedef enum
{
	BLAME_LOCKED,	/* every bot gives a file that a DRM locks */
	BLAME_NO_BOOK,	/* what is none, too small, and of another format */
	BLAME_SILENT,	/* nobody says anything */
	BLAME_FOUR,	/* four requests, and a fifth bot is not asked */
	BLAME_MUTE,	/* the channel does not take the message */
	BLAME_DISK,	/* the disk takes no file */
	BLAME_AWAY,	/* no bot of the list is in the channel */
	BLAME_NO_ROOM	/* the disk is gone before anyone is asked */
} Blame;

static void
test_blame(Fixture *fx, gconstpointer data)
{
	Blame which = GPOINTER_TO_UINT(data);
	static const gchar other[] = "Nothing here begins as a book does, nor as a page.";
	g_autoptr(GBytes) good = axis_test_sources_epub();
	g_autoptr(GBytes) locked = NULL;
	g_autoptr(GBytes) text = NULL;
	g_autoptr(GBytes) small = g_bytes_new_from_bytes(good, 0, 9000);
	g_autoptr(GBytes) page = NULL;
	AxisBooksIrcTuning wait;
	struct rlimit was;
	struct rlimit now;

	{
		g_autoptr(GString) filler = g_string_new(NULL);
		AxisTestEpubPart part;
		guint i;

		for (i = 0; i < 400; i++)
			g_string_append_printf(filler, "<p>Line %u of a ledger that is locked.</p>", i);
		memset(&part, 0, sizeof(part));
		part.name = "OEBPS/one.xhtml";
		part.media_type = "application/xhtml+xml";
		part.spine = TRUE;
		part.data = filler->str;
		locked = g_byte_array_free_to_bytes(axis_test_epub_build("The Saltmere Ledger", NULL, &part, 1, "META-INF/rights.xml"));
		text = g_bytes_new(other, strlen(other));
		g_string_prepend(filler, "<!DOCTYPE html><html><body>");
		page = g_bytes_new(filler->str, filler->len);
	}
	fast(&wait);
	if (which == BLAME_SILENT || which == BLAME_FOUR)
		wait.silent = 150;
	tune(fx, &wait);
	be_grabbed(fx, which == BLAME_LOCKED ? locked : which == BLAME_NO_BOOK ? page : good, which == BLAME_FOUR ?
		"ShelfBot LanternServ CopperBot GateServ MillBot" : which == BLAME_NO_BOOK ? "ShelfBot LanternServ CopperBot" :
		"ShelfBot LanternServ");
	switch (which) {
	case BLAME_LOCKED:
		bot_gives(fx, "ShelfBot", locked, 0, NULL);
		bot_gives(fx, "LanternServ", locked, 0, NULL);
		break;
	case BLAME_NO_BOOK:
		bot_gives(fx, "ShelfBot", page, 0, NULL);
		bot_gives(fx, "LanternServ", text, 0, NULL);
		bot_gives(fx, "CopperBot", small, 0, NULL);
		break;
	case BLAME_MUTE:
		axis_test_irc_on(fx->irc, "PRIVMSG", ":" AXIS_TEST_IRC_SERVER " 404 %n #shelf :Cannot send to channel");
		break;
	case BLAME_AWAY:
		axis_test_irc_names(fx->irc, "+MillBot LanternServ @Keeper");
		break;
	default:
		bot_gives(fx, "ShelfBot", good, which == BLAME_DISK ? 0 : 1, NULL);
		if (which == BLAME_SILENT || which == BLAME_FOUR)
			axis_test_irc_forget(fx->irc);
		break;
	}
	g_assert_cmpint(getrlimit(RLIMIT_FSIZE, &was), ==, 0);
	if (which == BLAME_DISK) {
		signal(SIGXFSZ, SIG_IGN);
		now = was;
		now.rlim_cur = 20000;
		g_assert_cmpint(setrlimit(RLIMIT_FSIZE, &now), ==, 0);
	}
	if (which == BLAME_NO_ROOM) {
		g_autofree gchar *marker = g_build_filename(fx->s.disk, ".axis-volume", NULL);

		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
		g_assert_cmpint(g_remove(marker), ==, 0);
	}
	start(fx);
	axis_test_sources_settle(&fx->s);
	setrlimit(RLIMIT_FSIZE, &was);
	visit_over(fx);
	switch (which) {
	case BLAME_LOCKED:
		assert_q(fx, "shelfbot bad_file, lanternserv bad_file", REQUESTS);
		assert_q(fx, "failed source true", FETCH);
		assert_q(fx, "No bot is left to ask. The file that ShelfBot gave is locked by DRM. The file that LanternServ gave is locked by"
			" DRM.", "SELECT message FROM book_source_fetch");
		break;
	case BLAME_NO_BOOK:
		assert_q(fx, "shelfbot bad_file, lanternserv bad_file, copperbot bad_file", REQUESTS);
		assert_q(fx, "failed source true", FETCH);
		break;
	case BLAME_SILENT:
		assert_q(fx, "shelfbot silent, lanternserv silent", REQUESTS);
		assert_q(fx, "failed source true", FETCH);
		/* Two silent bots, and not the source, rest. */
		assert_q(fx, "t", "SELECT rest_reason IS NULL FROM book_source WHERE kind = 'irc'");
		break;
	case BLAME_FOUR:
		assert_q(fx, "shelfbot silent, lanternserv silent, copperbot silent, gateserv silent", REQUESTS);
		assert_q(fx, "failed source true", FETCH);
		assert_q(fx, "t", "SELECT rest_reason IS NULL FROM book_source WHERE kind = 'irc'");
		break;
	case BLAME_MUTE:
		assert_q(fx, "shelfbot lost", REQUESTS);
		assert_q(fx, "failed source false", FETCH);
		assert_q(fx, "refused", "SELECT rest_reason FROM book_source WHERE kind = 'irc'");
		break;
	case BLAME_AWAY:
		assert_q(fx, NULL, REQUESTS);
		assert_q(fx, "failed source true", FETCH);
		g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 0);
		break;
	case BLAME_NO_ROOM:
		assert_q(fx, NULL, REQUESTS);
		assert_q(fx, "failed here false", FETCH);
		g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 0);
		return;
	default:
		assert_q(fx, "shelfbot stopped", REQUESTS);
		assert_q(fx, "failed here false", FETCH);
		break;
	}
	assert_q(fx, "source", "SELECT failure FROM download ORDER BY id LIMIT 1");
	assert_clean(fx);
	/* The release waits, with the reason, and is not ruled out. */
	if (which == BLAME_MUTE)
		return;
	g_assert_cmpstr(look_for(fx, "scheduled").outcome, ==, "waiting");
	assert_q(fx, "t", "SELECT reasons::text LIKE '%%source_waits%%' AND NOT blocklisted FROM book_candidate ORDER BY id DESC LIMIT 1");
}

/* What the bots did with earlier requests of a file: "bot outcome age_s",
 * and whether each may be asked now for this file and for another. */
static void
test_bot_rests(Fixture *fx, gconstpointer data)
{
	static const struct
	{
		const gchar *past[4];	/* "outcome days file" */
		gboolean     this_file;
		gboolean     another;
	} cases[] = {
		{ { NULL }, TRUE, TRUE },
		{ { "silent 0.9 a" }, FALSE, FALSE },
		{ { "silent 1.1 a" }, TRUE, TRUE },
		{ { "not_given 0.5 a" }, FALSE, FALSE },
		{ { "bad_offer 0.5 b" }, FALSE, FALSE },
		{ { "broke 0.5 a" }, TRUE, TRUE },
		{ { "broke 0.6 a", "broke 0.5 a" }, FALSE, FALSE },
		{ { "broke 0.6 a", "lost 0.55 a", "broke 0.5 b" }, FALSE, FALSE },
		{ { "broke 2 a", "taken 1.5 b", "broke 0.5 a" }, TRUE, TRUE },
		/* A file that was no book, for 30 days, and no other file. */
		{ { "bad_file 29 a" }, FALSE, TRUE },
		{ { "bad_file 31 a" }, TRUE, TRUE },
		{ { "bad_file 0.1 a" }, FALSE, TRUE },
		/* Three times within 30 days, those that were lost not counted. */
		{ { "taken 20 a", "broke 10 a", "taken 5 a" }, FALSE, TRUE },
		{ { "taken 31 a", "broke 10 a", "taken 5 a" }, TRUE, TRUE },
		{ { "lost 20 a", "lost 10 a", "lost 5 a", "lost 1 a" }, TRUE, TRUE },
		{ { "silent 0.5 a", "lost 0.4 a" }, FALSE, FALSE }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(AxisBooksIrcBots) bots = NULL;
		g_autoptr(GError) error = NULL;
		g_autofree gchar *a = g_strnfill(64, 'a');
		g_autofree gchar *b = g_strnfill(64, 'b');
		g_autofree gchar *this_file = g_strconcat("id:", a, NULL);
		g_autofree gchar *another = g_strconcat("id:", b, NULL);
		gint64 until = 0;
		guint k;

		axis_test_db_exec(fx->s.t->db, "DELETE FROM book_source_fetch");
		for (k = 0; k < G_N_ELEMENTS(cases[i].past) && cases[i].past[k] != NULL; k++) {
			g_autofree gchar *fetch = add_fetch(fx, "removed");
			g_auto(GStrv) words = g_strsplit(cases[i].past[k], " ", 3);
			g_autofree gchar *sql = g_strdup_printf("INSERT INTO book_irc_request (source_id, fetch_id, file_key, bot, line, state,"
				" outcome, ended_at) SELECT source_id, id, 'id:' || repeat('%s', 64), 'shelfbot', '!ShelfBot a.epub', 'ended', '%s',"
				" now() - %s * interval '1 day' FROM book_source_fetch WHERE id = %s", words[2], words[0], words[1], fetch);

			axis_test_db_exec(fx->s.t->db, sql);
		}
		bots = axis_books_irc_bots_new(fx->s.books, fx->source, &error);
		g_assert_no_error(error);
		g_test_message("case %u", i);
		g_assert_cmpint(axis_books_irc_bot_may(bots, "ShelfBot", this_file, &until), ==, cases[i].this_file);
		g_assert_cmpint(until > 0, ==, !cases[i].this_file);
		g_assert_cmpint(axis_books_irc_bot_may(bots, "ShelfBot", another, NULL), ==, cases[i].another);
		/* It is that bot's alone. */
		g_assert_true(axis_books_irc_bot_may(bots, "LanternServ", this_file, NULL));
	}
}

/* Spec: a bot that says "sorry" or "denied" is not waited for, and one that
 * names the file in it is not taken for one that does; one that holds a
 * request is waited for, for a while. */
static void
test_bot_says_no(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	AxisBooksIrcTuning wait;

	fast(&wait);
	wait.silent = 300;
	wait.held = 900;
	tune(fx, &wait);
	be_grabbed(fx, file, "ShelfBot LanternServ CopperBot");
	axis_test_irc_on(fx->irc, ":!ShelfBot", ":ShelfBot!s@bots.example.org NOTICE %n :\00304Sorry\003, I do not have " FILE_NAME);
	/* It holds the request, and never offers. */
	axis_test_irc_on(fx->irc, ":!LanternServ", ":LanternServ!s@bots.example.org PRIVMSG %n :You are number 7 in the queue");
	bot_gives(fx, "CopperBot", file, 0, NULL);
	start(fx);
	axis_test_sources_settle(&fx->s);
	visit_over(fx);
	assert_q(fx, "shelfbot not_given, lanternserv not_given, copperbot taken", REQUESTS);
	assert_q(fx, "ShelfBot does not give the file. LanternServ offered nothing within two hours.", "SELECT string_agg(message, ' '"
		" ORDER BY id) FROM book_irc_request");
	/* (It was waited for while it held the request, and the first was not.) */
	g_assert_cmpint(axis_test_irc_when(fx->irc, 1, "PRIVMSG") - axis_test_irc_when(fx->irc, 0, "PRIVMSG"), <, 800 * 1000);
	g_assert_cmpint(axis_test_irc_when(fx->irc, 2, "PRIVMSG") - axis_test_irc_when(fx->irc, 1, "PRIVMSG"), >=, 880 * 1000);
	assert_q(fx, "0", "SELECT count(*) FROM book_blocklist");
}

/* Spec: one bot has one request in hand, four bots four, and no fifth. */
static void
test_in_hand(Fixture *fx, gconstpointer data)
{
	static const gchar *const bots[] = { "ShelfBot", "ShelfBot", "LanternServ", "CopperBot", "GateServ", "MillBot" };
	AxisBooksIrcTuning wait;
	guint i;

	fast(&wait);
	wait.silent = wait.held = 60000;
	tune(fx, &wait);
	for (i = 0; i < G_N_ELEMENTS(bots); i++) {
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO book_source_fetch (source_id, source_name, revision, release_name,"
			" file_key, max_bytes, size_bytes, volume_id, fields) SELECT id, name, revision, 'Ledger %u (epub) [irc aaaaaaaa]', 'id:' ||"
			" lpad('%u', 64, 'a'), 1000000, 40000, %" G_GINT64_FORMAT ", '{\"line1\": \"!%s Ann Example - Ledger %u.epub\"}'"
			" FROM book_source WHERE kind = 'irc'", i, i, fx->s.volume_id, bots[i], i);

		axis_test_db_exec(fx->s.t->db, sql);
	}
	start(fx);
	minute(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 4, "PRIVMSG", WAIT));
	axis_test_pump_for(400);
	assert_q(fx, "copperbot asked, gateserv asked, lanternserv asked, shelfbot asked", "SELECT string_agg(bot || ' ' || state, ', '"
		" ORDER BY bot) FROM book_irc_request");
	assert_spaced(fx, 4, 100);
	/* A place is free when one says no, and the second file of the first bot is
	 * asked for when that is it. */
	axis_test_irc_say(fx->irc, ":GateServ!s@bots.example.org NOTICE %n :Denied");
	g_assert_true(axis_test_irc_wait(fx->irc, 1, ":!MillBot", WAIT));
	g_assert_cmpuint(axis_test_irc_count(fx->irc, ":!ShelfBot"), ==, 1);
	assert_q(fx, "4", "SELECT count(*) FROM book_irc_request WHERE state <> 'ended'");
}

/* Spec: the bots with a mark alone are asked, and who is there is asked again
 * before one is chosen. */
static void
test_names(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	AxisBooksIrcTuning wait;

	/* (What was read at the start is old when the first bot is chosen.) */
	fast(&wait);
	wait.names = 200;
	wait.first = 400;
	tune(fx, &wait);
	axis_test_irc_names(fx->irc, "ShelfBot CopperBot @Keeper");
	be_grabbed(fx, file, "ShelfBot LanternServ CopperBot");
	/* It comes while Axis is there. */
	axis_test_irc_on_first(fx->irc, 1, "NAMES", ":" AXIS_TEST_IRC_SERVER " 353 %n = #shelf :%n ShelfBot\n"
		":" AXIS_TEST_IRC_SERVER " 353 %n = #shelf :%LanternServ CopperBot @Keeper\n"
		":" AXIS_TEST_IRC_SERVER " 366 %n #shelf :End of /NAMES list.");
	bot_gives(fx, "LanternServ", file, 0, NULL);
	start(fx);
	axis_test_sources_settle(&fx->s);
	visit_over(fx);
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NAMES #shelf"), >=, 1);
	assert_q(fx, "lanternserv taken", REQUESTS);
}

/* A NAMES that the server does not answer: who is there is asked again before
 * the next bot is chosen. */
static void
test_names_lost(Fixture *fx, gconstpointer data)
{
	g_autoptr(GBytes) file = axis_test_sources_epub();
	AxisBooksIrcTuning wait;
	guint i;

	/* (What was read at the join is old when the first bot is chosen.) */
	fast(&wait);
	wait.names = 200;
	wait.first = 400;
	wait.join = 400;
	wait.quiet = wait.silent = 60000;
	tune(fx, &wait);
	axis_test_irc_names(fx->irc, "@Keeper +search");
	axis_test_irc_on_first(fx->irc, 1, "NAMES", ":" AXIS_TEST_IRC_SERVER " 263 %n NAMES :Please wait a while and try again.");
	start(fx);
	be_real(fx);
	for (i = 0; i < 2; i++) {
		g_autofree gchar *want = i == 0 ? g_strdup("failed") : g_strdup("failed queued");
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO book_source_fetch (source_id, source_name, revision, release_name,"
			" file_key, max_bytes, size_bytes, volume_id, fields) SELECT id, name, revision, 'Ledger %u (epub) [irc aaaaaaaa]', 'id:' ||"
			" lpad('%u', 64, 'a'), 10000000, 40000, %" G_GINT64_FORMAT ", '{\"line1\": \"!ShelfBot Ann Example - Ledger %u.epub\"}'"
			" FROM book_source WHERE kind = 'irc'", i, i, fx->s.volume_id, i);

		axis_test_db_exec(fx->s.t->db, sql);
		minute(fx);
		if (i == 1)
			g_assert_true(axis_test_irc_wait(fx->irc, 1, "PRIVMSG #shelf :!ShelfBot", WAIT));
		g_assert_true(axis_test_wait_query(fx->s.t->db, "SELECT string_agg(state, ' ' ORDER BY id) FROM book_source_fetch", want,
			WAIT));
		/* The bot comes after the first file was given up. */
		axis_test_irc_names(fx->irc, "@Keeper +search +ShelfBot");
		axis_test_pump_for(300);
	}
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "NAMES"), ==, 2);
}

/* The next thing that is sent waits for its time behind a NAMES, and the source
 * is switched off meanwhile; and a minute between two messages is one, though a
 * NAMES goes between them. */
static void
test_behind_names(Fixture *fx, gconstpointer data)
{
	gboolean off = data != NULL;
	g_autoptr(GBytes) file = axis_test_sources_epub();
	AxisBooksIrcTuning wait;

	fast(&wait);
	wait.line = 500;
	wait.turn = 2000;
	wait.first = 2400;
	wait.names = 2300;	/* what was read at the join is old when the first message is due */
	wait.quiet = wait.ping = wait.welcome = wait.silent = wait.list = 60000;
	if (off)
		wait.look = 2500;
	tune(fx, &wait);
	be_grabbed(fx, file, "ShelfBot");
	/* (The book's own search is not wanted, since it has a grab: another's.) */
	ask(fx, add_book(fx, "Copper Lanterns", "Bo Sample"), TRUE);
	ask(fx, add_book(fx, "Marble Harbour", "Bo Sample"), TRUE);
	start(fx);
	g_assert_true(axis_test_irc_wait(fx->irc, 1, "NAMES", WAIT));
	if (off) {
		/* (Whatever goes with that look is decided by then.) */
		axis_test_pump_for(100);
		switch_to(fx, FALSE);
		visit_over(fx);
		g_assert_true(axis_test_irc_wait(fx->irc, 1, "QUIT", WAIT));
		g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 0);
		return;
	}
	g_assert_true(axis_test_irc_wait(fx->irc, 2, "PRIVMSG", WAIT));
	g_assert_cmpint(axis_test_irc_when(fx->irc, 1, "PRIVMSG") - axis_test_irc_when(fx->irc, 0, "PRIVMSG"), >=, 1950 * 1000);
}

/* Spec: what a restart does with a file; and a file that was coming when the
 * source was switched off, changed, or its download removed gets no name. */
typedef enum
{
	MEANWHILE_STOPPED,	/* Axis stops while a bot has the request */
	MEANWHILE_STOPPED_COMING,	/* and while the file comes */
	MEANWHILE_OFF,
	MEANWHILE_CHANGED,
	MEANWHILE_REMOVED
} Meanwhile;

static void
test_meanwhile(Fixture *fx, gconstpointer data)
{
	Meanwhile which = GPOINTER_TO_UINT(data);
	g_autoptr(GBytes) file = axis_test_sources_epub();
	AxisTestIrcOffer slow = { NULL, NULL, NULL, 0, NULL, 0, 12000, TRUE, 0 };
	gint64 began;

	be_grabbed(fx, file, "ShelfBot LanternServ");
	if (which != MEANWHILE_STOPPED)
		bot_gives(fx, "ShelfBot", file, 1, &slow);
	start(fx);
	if (which == MEANWHILE_STOPPED) {
		g_assert_true(axis_test_irc_wait(fx->irc, 1, "PRIVMSG", WAIT));
	} else {
		g_assert_true(axis_test_wait_query(fx->s.t->db, REQUESTS, "shelfbot taking", WAIT));
		assert_q(fx, "fetching true", "SELECT state || ' ' || folder FROM book_source_fetch");
	}
	bot_gives(fx, "ShelfBot", file, 0, NULL);
	began = g_get_monotonic_time();
	switch (which) {
	case MEANWHILE_STOPPED:
	case MEANWHILE_STOPPED_COMING:
		axis_test_sources_stop_queue(&fx->s);
		assert_q(fx, "shelfbot lost", REQUESTS);
		assert_q(fx, "queued - false", FETCH);
		assert_clean(fx);
		/* Held against nobody: the same bot is asked once more. */
		start(fx);
		minute(fx);
		axis_test_sources_settle(&fx->s);
		visit_over(fx);
		assert_q(fx, "shelfbot lost, shelfbot taken", REQUESTS);
		return;
	case MEANWHILE_OFF:
		switch_to(fx, FALSE);
		break;
	case MEANWHILE_CHANGED:
		set(fx, NULL, NULL, "#another", NULL);
		break;
	default: {
		g_autofree gchar *id = axis_test_sources_q(&fx->s, "SELECT id FROM download");
		g_autoptr(GError) error = NULL;

		axis_downloads_remove(fx->s.downloads, g_ascii_strtoll(id, NULL, 10), TRUE, &error);
		g_assert_no_error(error);
		g_assert_true(axis_test_wait_query(fx->s.t->db, REQUESTS, "shelfbot stopped", WAIT));
		assert_q(fx, "removed - false", FETCH);
		break;
	}
	}
	visit_over(fx);
	/* Within a look, here a few hundredths of a second. */
	g_assert_cmpint(g_get_monotonic_time() - began, <, 10 * G_USEC_PER_SEC);
	if (which != MEANWHILE_REMOVED) {
		axis_test_sources_settle(&fx->s);
		assert_q(fx, "failed source false", FETCH);
		assert_q(fx, "source", "SELECT failure FROM download ORDER BY id LIMIT 1");
	}
	g_assert_cmpuint(axis_test_irc_count(fx->irc, "PRIVMSG"), ==, 1);
	minute(fx);
	assert_clean(fx);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD_CASE("/books/irc/visit", test_visit, NULL);
	ADD_CASE("/books/irc/answers", test_answers, NULL);
	ADD_CASE("/books/irc/answers-forms", test_answers_forms, NULL);
	ADD_CASE("/books/irc/written-by-others", test_written_by_others, NULL);
	ADD_CASE("/books/irc/nickname/in-use", test_nickname_in_use, NULL);
	ADD_CASE("/books/irc/nickname/in-use-three-times", test_nickname_taken, NULL);
	ADD_CASE("/books/irc/nickname/changed", test_nickname_changed, NULL);
	ADD_CASE("/books/irc/refused/kick", test_refused, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/refused/kill", test_refused, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/refused/part", test_refused, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/refused/error-killed", test_refused, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/refused/error-glined", test_refused, GUINT_TO_POINTER(4));
	ADD_CASE("/books/irc/refused/error-before-welcome", test_refused, GUINT_TO_POINTER(5));
	ADD_CASE("/books/irc/refused/forwarded", test_refused, GUINT_TO_POINTER(6));
	ADD_CASE("/books/irc/refused/put-elsewhere", test_refused, GUINT_TO_POINTER(7));
	ADD_CASE("/books/irc/refused/channel-ban", test_refused, GUINT_TO_POINTER(8));
	ADD_CASE("/books/irc/refused/invitation", test_refused, GUINT_TO_POINTER(9));
	ADD_CASE("/books/irc/refused/registered", test_refused, GUINT_TO_POINTER(10));
	ADD_CASE("/books/irc/refused/network-ban", test_refused, GUINT_TO_POINTER(11));
	ADD_CASE("/books/irc/refused/password", test_refused, GUINT_TO_POINTER(12));
	ADD_CASE("/books/irc/nickname/refused", test_refused, GUINT_TO_POINTER(13));
	ADD_CASE("/books/irc/refused/cannot-speak", test_refused, GUINT_TO_POINTER(14));
	ADD_CASE("/books/irc/refused/glined-address", test_refused, GUINT_TO_POINTER(15));
	ADD_CASE("/books/irc/refused/kick-names-axis", test_refused, GUINT_TO_POINTER(16));
	ADD_CASE("/books/irc/refused/turned-away", test_turned_away, NULL);
	ADD_CASE("/books/irc/not-let-in/rejoin", test_not_let_in, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/not-let-in/closed", test_not_let_in, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/not-let-in/unavailable", test_not_let_in, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/not-let-in/forbidden", test_not_let_in, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/not-let-in/in-a-row", test_not_let_in_twice, NULL);
	ADD_CASE("/books/irc/closed-in-other-words", test_closed_in_other_words, NULL);
	ADD_CASE("/books/irc/put-out/before-goodbye", test_kick_before_goodbye, NULL);
	ADD_CASE("/books/irc/put-out/leaving-kick", test_kick_while_leaving, ":Keeper!keeper@staff.example.org KICK #shelf %n :no scripts");
	ADD_CASE("/books/irc/put-out/leaving-kill", test_kick_while_leaving, "ERROR :Closing Link: %n[home.example.net] (Killed (Warden))");
	ADD_CASE("/books/irc/put-out/leaving-ban", test_kick_while_leaving, ":" AXIS_TEST_IRC_SERVER " 465 %n :You are banned");
	ADD_CASE("/books/irc/put-out/changed-channel", test_kick_changed, NULL);
	ADD_CASE("/books/irc/put-out/changed-network", test_kick_changed, "127.0.0.1:1");
	ADD_CASE("/books/irc/put-out/database-away-look", test_kick_database_away, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/put-out/database-away-visit", test_kick_database_away, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/put-out/database-away-try", test_kick_database_away, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/put-out/what-ends-it", test_what_ends_a_stop, NULL);
	ADD_CASE("/books/irc/reconnect", test_reconnect, NULL);
	ADD_CASE("/books/irc/silent-server", test_silent_server, NULL);
	ADD_CASE("/books/irc/not-reached-for-an-hour/rests", test_rests, NULL);
	ADD_CASE("/books/irc/restart/search", test_restart_search, NULL);
	ADD_CASE("/books/irc/restart/killed", test_restart_killed, NULL);
	ADD_CASE("/books/irc/switched-off/search", test_switched_off, NULL);
	ADD_CASE("/books/irc/switched-off/another-channel", test_switched_off, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/switched-off/right-before", test_right_before, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/switched-off/right-before-changed", test_right_before, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/switched-off/right-before-refused", test_right_before, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/switched-off/behind-names", test_behind_names, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/restart/again-and-again", test_connects_apart, NULL);
	ADD_CASE("/books/irc/certificate/unknown", test_certificate, NULL);
	ADD_CASE("/books/irc/certificate/trusted-first", test_trusted_first, NULL);
	ADD_CASE("/books/irc/settings", test_settings, NULL);

	ADD_CASE("/books/irc/pace/spaced", test_pace_spaced, NULL);
	ADD_CASE("/books/irc/pace/clock", test_pace_clock, NULL);
	ADD_CASE("/books/irc/pace/clock-put-back", test_pace_clock_back, NULL);
	ADD_CASE("/books/irc/pace/clock-put-back-day", test_pace_day_back, NULL);
	ADD_CASE("/books/irc/pace/behind-names", test_behind_names, NULL);
	ADD_CASE("/books/irc/not-asked-twice/list", test_not_asked_twice, NULL);
	ADD_CASE("/books/irc/not-asked-twice/nothing", test_not_asked_twice, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/not-asked-twice/one-question", test_one_question, NULL);
	ADD_CASE("/books/irc/scheduler/others", test_scheduler, NULL);
	ADD_CASE("/books/irc/scheduler/alone", test_scheduler_alone, NULL);
	ADD_CASE("/books/irc/scheduler/kept-and-down", test_kept_and_down, NULL);
	ADD_CASE("/books/irc/not-asked-twice/another-channel", test_another_channel_answers, NULL);
	ADD_CASE("/books/irc/list-offer/earlier-question", test_list_offer, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/list-offer/stranger-with-a-mark", test_list_offer, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/list-offer/stranger", test_list_offer, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/list-offer/not-in-the-channel", test_list_offer, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/list-offer/list-bot", test_list_offer, GUINT_TO_POINTER(4));
	ADD_CASE("/books/irc/list-offer/other-letters", test_list_offer, GUINT_TO_POINTER(5));
	ADD_CASE("/books/irc/list-offer/too-large", test_list_offer, GUINT_TO_POINTER(6));
	ADD_CASE("/books/irc/list-offer/words", test_list_words, NULL);
	ADD_CASE("/books/irc/list-offer/none-in-time", test_list_lost, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/list-offer/stalls", test_list_lost, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/list-offer/breaks-off", test_list_lost, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/list-offer/no-list", test_list_lost, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/list-arrives/judged", test_list_arrives, NULL);
	ADD_CASE("/books/irc/list-arrives/for-grab", test_list_arrives_for_grab, NULL);
	ADD_CASE("/books/irc/list-arrives/arrived", test_arrived, NULL);
	ADD_CASE("/books/irc/nobody-answers", test_nobody_answers, NULL);
	ADD_CASE("/books/irc/settle/off", test_settle, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/settle/changed", test_settle, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/settle/refused", test_settle, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/settle/certificate", test_settle, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/settle/long-rest", test_settle, GUINT_TO_POINTER(4));
	ADD_CASE("/books/irc/settle/short-rest", test_settle, GUINT_TO_POINTER(5));
	ADD_CASE("/books/irc/settle/day-spent", test_settle, GUINT_TO_POINTER(6));
	ADD_CASE("/books/irc/settle/a-day", test_settle, GUINT_TO_POINTER(7));
	ADD_CASE("/books/irc/settle/interface-down", test_settle, GUINT_TO_POINTER(8));
	ADD_CASE("/books/irc/settle/last-file-of-the-day", test_last_file_of_the_day, NULL);
	ADD_CASE("/books/irc/settle/beside-others", test_tidy_without_irc, NULL);
	ADD_CASE("/books/irc/interface-down", test_interface_down, NULL);
	ADD_CASE("/books/irc/settle/left", test_settle_left, NULL);
	ADD_CASE("/books/irc/settle/left-and-off", test_settle_left, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/settle/book-gone", test_settle_unwanted, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/settle/open-grab", test_settle_unwanted, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/settle/has-a-file", test_settle_unwanted, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/settle/handed-over", test_settle_unwanted, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/settle/not-monitored", test_settle_unwanted, GUINT_TO_POINTER(4));

	ADD_CASE("/books/irc/file", test_file, NULL);
	ADD_CASE("/books/irc/beside-others", test_beside_others, NULL);
	ADD_CASE("/books/irc/by-itself", test_by_itself, NULL);
	ADD_CASE("/books/irc/offer-not-asked/another-nickname", test_offer_not_asked, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/offer-not-asked/another-name", test_offer_not_asked, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/offer-not-asked/another-format", test_offer_not_asked, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/offer-not-asked/a-list", test_offer_not_asked, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/offer-not-asked/a-path", test_offer_not_asked, GUINT_TO_POINTER(4));
	ADD_CASE("/books/irc/offer-not-asked/after-its-time", test_offer_not_asked, GUINT_TO_POINTER(5));
	ADD_CASE("/books/irc/offer-not-asked/twice", test_offer_twice, NULL);
	ADD_CASE("/books/irc/bad-offer/passive", test_bad_offer, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/bad-offer/private-address", test_bad_offer, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/bad-offer/ipv6", test_bad_offer, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/bad-offer/low-port", test_bad_offer, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/bad-offer/no-size", test_bad_offer, GUINT_TO_POINTER(4));
	ADD_CASE("/books/irc/bad-offer/another-size", test_bad_offer, GUINT_TO_POINTER(5));
	ADD_CASE("/books/irc/bad-offer/too-large", test_bad_offer, GUINT_TO_POINTER(6));
	ADD_CASE("/books/irc/larger-than-said", test_larger_than_said, NULL);
	ADD_CASE("/books/irc/broken-transfer/breaks", test_broken_transfer, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/broken-transfer/stalls", test_broken_transfer, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/broken-transfer/too-long", test_broken_transfer, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/broken-transfer/not-reached", test_broken_transfer, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/blame/locked", test_blame, GUINT_TO_POINTER(BLAME_LOCKED));
	ADD_CASE("/books/irc/blame/no-book", test_blame, GUINT_TO_POINTER(BLAME_NO_BOOK));
	ADD_CASE("/books/irc/blame/silent", test_blame, GUINT_TO_POINTER(BLAME_SILENT));
	ADD_CASE("/books/irc/blame/four-requests", test_blame, GUINT_TO_POINTER(BLAME_FOUR));
	ADD_CASE("/books/irc/blame/mute", test_blame, GUINT_TO_POINTER(BLAME_MUTE));
	ADD_CASE("/books/irc/blame/disk", test_blame, GUINT_TO_POINTER(BLAME_DISK));
	ADD_CASE("/books/irc/blame/away", test_blame, GUINT_TO_POINTER(BLAME_AWAY));
	ADD_CASE("/books/irc/blame/no-disk", test_blame, GUINT_TO_POINTER(BLAME_NO_ROOM));
	ADD_CASE("/books/irc/bot-rests/which", test_bot_rests, NULL);
	ADD_CASE("/books/irc/bot-rests/says-no", test_bot_says_no, NULL);
	ADD_CASE("/books/irc/bot-rests/in-hand", test_in_hand, NULL);
	ADD_CASE("/books/irc/bot-rests/names", test_names, NULL);
	ADD_CASE("/books/irc/bot-rests/names-lost", test_names_lost, NULL);
	ADD_CASE("/books/irc/restart/request", test_meanwhile, GUINT_TO_POINTER(MEANWHILE_STOPPED));
	ADD_CASE("/books/irc/restart/file", test_meanwhile, GUINT_TO_POINTER(MEANWHILE_STOPPED_COMING));
	ADD_CASE("/books/irc/switched-off/file", test_meanwhile, GUINT_TO_POINTER(MEANWHILE_OFF));
	ADD_CASE("/books/irc/switched-off/file-another-channel", test_meanwhile, GUINT_TO_POINTER(MEANWHILE_CHANGED));
	ADD_CASE("/books/irc/switched-off/download-removed", test_meanwhile, GUINT_TO_POINTER(MEANWHILE_REMOVED));

	return g_test_run();
}
