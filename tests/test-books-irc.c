/*
 * test-books-irc.c - the IRC source of Books: its visits, its searches and
 * the lists that it keeps, what is left when no visit runs, and its files
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, tasks 11.15 to 11.23.)  The network is a
 * stand-in on loopback (axis-test-irc.h), which keeps every line that Axis
 * sent with its time, so that a test says what was not sent.  Every wait of a
 * visit is shortened by a tuning, and what is counted in hours and days in the
 * database is made older; nothing here sleeps for a wait's sake, and nothing
 * reaches a network.  Titles, authors and nicknames are made up.
 */

#include <gio/gio.h>
#include <glib.h>
#include <string.h>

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

/* What the minute does. */
static void
minute(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	axis_books_irc_look(fx->s.books, &error);
	g_assert_no_error(error);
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
		{ "book_irc", "said_at" }, { "book_source_fetch", "created_at" }, { "book_source_fetch", "updated_at" } };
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
	g_autofree gchar *lines = NULL;
	g_auto(GStrv) sent = NULL;
	gint64 joined;
	guint i;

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
	g_assert_cmpint(axis_test_irc_when(fx->irc, 0, ASKED) - joined, >=, 60 * 1000);
	g_assert_cmpint(axis_test_irc_when(fx->irc, 0, "QUIT") - axis_test_irc_when(fx->irc, 0, ASKED), >=, 250 * 1000);
	/* One line in two seconds at most, here in ten milliseconds.  (When they
	 * came, so nearly.) */
	for (i = 1; i < 6; i++)
		g_assert_cmpint(axis_test_irc_when(fx->irc, i, "") - axis_test_irc_when(fx->irc, i - 1, ""), >=, 8 * 1000);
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
		"PRIVMSG #shelf :marmalade for everyone", "PRIVMSG #shelf :\001ACTION eats marmalade\001"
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
		g_autofree gchar *line = g_strdup_printf(":Keeper!keeper@staff.example.org %s", unanswered[i]);

		axis_test_irc_say(fx->irc, line);
	}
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
	assert_not_logged("marmalade");
	assert_q(fx, "0", "SELECT count(*) FROM book_irc WHERE said IS NOT NULL");
	/* Seconds later, by the clock of a minute that is over: it is answered
	 * again. */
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
}

static void
test_nickname_changed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *said = NULL;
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
	/* and the row says to choose another. */
	said = axis_test_sources_q(&fx->s, "SELECT refusal FROM book_source WHERE kind = 'irc'");
	g_assert_cmpstr(said, ==, "The network gave Axis the nickname Guest1234: the nickname " NICK " belongs to someone else "
		"there. Choose another one.");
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
	  "Axis cannot speak in the channel #shelf: \"Cannot send to channel\"." }
};

/* The source has stopped: nothing is sent, whatever time goes by, until a
 * person tries the connection. */
static void
assert_stopped(
	Fixture     *fx,
	const gchar *says
){
	g_autoptr(GError) error = NULL;
	guint i;

	assert_q(fx, "refused true", "SELECT rest_reason || ' ' || (rest_until = 'infinity') FROM book_source WHERE kind = 'irc'");
	assert_q(fx, says, "SELECT refusal FROM book_source WHERE kind = 'irc'");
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
	AxisBooksIrcSettings settings = { nickname, network, channel, search_bot, list_bot, searches, 45 };

	g_assert_false(axis_books_irc_set(fx->s.books, irc->source->revision, &settings, &error));
	g_assert_error(error, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_INVALID);
	g_assert_nonnull(strstr(error->message, says));
}

static void
test_settings(Fixture *fx, gconstpointer data)
{
	AxisBooksIrcSettings settings = { "", "", "", "", "", 45, 45 };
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

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD_CASE("/books/irc/visit", test_visit, NULL);
	ADD_CASE("/books/irc/answers", test_answers, NULL);
	ADD_CASE("/books/irc/nickname/in-use", test_nickname_in_use, NULL);
	ADD_CASE("/books/irc/nickname/in-use-three-times", test_nickname_taken, NULL);
	ADD_CASE("/books/irc/nickname/changed", test_nickname_changed, NULL);
	ADD_CASE("/books/irc/refused/kick", test_refused, GUINT_TO_POINTER(0));
	ADD_CASE("/books/irc/refused/kill", test_refused, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/refused/part", test_refused, GUINT_TO_POINTER(2));
	ADD_CASE("/books/irc/refused/channel-ban", test_refused, GUINT_TO_POINTER(3));
	ADD_CASE("/books/irc/refused/invitation", test_refused, GUINT_TO_POINTER(4));
	ADD_CASE("/books/irc/refused/registered", test_refused, GUINT_TO_POINTER(5));
	ADD_CASE("/books/irc/refused/network-ban", test_refused, GUINT_TO_POINTER(6));
	ADD_CASE("/books/irc/refused/password", test_refused, GUINT_TO_POINTER(7));
	ADD_CASE("/books/irc/nickname/refused", test_refused, GUINT_TO_POINTER(8));
	ADD_CASE("/books/irc/refused/cannot-speak", test_refused, GUINT_TO_POINTER(9));
	ADD_CASE("/books/irc/refused/turned-away", test_turned_away, NULL);
	ADD_CASE("/books/irc/reconnect", test_reconnect, NULL);
	ADD_CASE("/books/irc/silent-server", test_silent_server, NULL);
	ADD_CASE("/books/irc/not-reached-for-an-hour/rests", test_rests, NULL);
	ADD_CASE("/books/irc/restart/search", test_restart_search, NULL);
	ADD_CASE("/books/irc/restart/killed", test_restart_killed, NULL);
	ADD_CASE("/books/irc/switched-off/search", test_switched_off, NULL);
	ADD_CASE("/books/irc/switched-off/another-channel", test_switched_off, GUINT_TO_POINTER(1));
	ADD_CASE("/books/irc/certificate/unknown", test_certificate, NULL);
	ADD_CASE("/books/irc/certificate/trusted-first", test_trusted_first, NULL);
	ADD_CASE("/books/irc/settings", test_settings, NULL);



	return g_test_run();
}
