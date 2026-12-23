/*
 * test-irc.c - the readers of the IRC source of books: a line and the
 * writer of one, the offer of a file, the search bot's list, a message's
 * words, a channel's names, the question for a book, and what a bot says
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Everything here reads what strangers send (irc/axis-irc-line.h,
 * irc/axis-irc-text.h, modules/books/axis-books-irc-list.h and -words.h): no
 * server, no connection and no database.  Titles, authors, nicknames and hosts are made up.
 */

#include <gio/gio.h>
#include <glib.h>
#include <string.h>

#include "import/axis-book-file.h"
#include "import/axis-book-zip-write.h"
#include "irc/axis-irc-line.h"
#include "irc/axis-irc-text.h"
#include "modules/books/axis-books-irc-list.h"
#include "modules/books/axis-books-irc-words.h"

/* ── A stream's lines ───────────────────────────────────────────── */

/* What @bytes gives, taken @step bytes at a time: the lines, " / " after
 * each. */
static gchar *
take_all(
	const gchar *bytes,
	gsize        length,
	gsize        step
){
	AxisIrcLineBuffer buffer;
	GString *out = g_string_new(NULL);
	gsize at = 0;

	memset(&buffer, 0, sizeof(buffer));
	while (at < length) {
		const gchar *p = bytes + at;
		gsize left = MIN(step, length - at);
		const gchar *line;
		gsize n;

		at += left;
		while (axis_irc_line_take(&buffer, &p, &left, &line, &n)) {
			g_assert_cmpuint(n, <, AXIS_IRC_LINE_MAX_BYTES);
			g_assert_cmpint(line[n], ==, '\0');
			g_string_append_len(out, line, (gssize)n);
			g_string_append(out, " / ");
		}
		g_assert_cmpuint(left, ==, 0);
	}
	return g_string_free(out, FALSE);
}

/* Spec: Every form of a line that Axis reads (one past 512 bytes is dropped
 * up to its end). */
static void
test_line_stream(void)
{
	static const gsize steps[] = { 1, 7, 511, 512, 513, 4096 };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(steps); i++) {
		g_autofree gchar *longest = g_strnfill(AXIS_IRC_LINE_MAX_BYTES - 2, 'a');	/* and CR LF */
		g_autofree gchar *bare = g_strnfill(AXIS_IRC_LINE_MAX_BYTES - 1, 'b');	/* and LF */
		g_autofree gchar *over = g_strnfill(AXIS_IRC_LINE_MAX_BYTES - 1, 'c');	/* and CR LF: one past */
		g_autofree gchar *far_over = g_strnfill(3000, 'd');
		g_autofree gchar *stream = g_strconcat("PING :one\r\n\r\n", longest, "\r\n", over, "\r\n", bare, "\n", far_over,
			"\r\nPING :two\n\nPING :not yet", NULL);
		g_autofree gchar *want = g_strconcat("PING :one / ", longest, " / ", bare, " / PING :two / ", NULL);
		g_autofree gchar *got = take_all(stream, strlen(stream), steps[i]);

		g_assert_cmpstr(got, ==, want);
	}
}

/* ── Reading a line ─────────────────────────────────────────────── */

/* "nick|sender|COMMAND|number|a|b" for @text, or "no line". */
static gchar *
parsed(
	const gchar *text,
	gssize       length
){
	AxisIrcLine line;
	GString *out;
	guint i;

	if (!axis_irc_line_parse(text, length < 0 ? strlen(text) : (gsize)length, &line)) {
		g_assert_cmpstr(line.sender, ==, "");
		g_assert_cmpstr(line.command, ==, "");
		g_assert_cmpuint(line.n_params, ==, 0);
		return g_strdup("no line");
	}
	out = g_string_new(NULL);
	g_string_append_printf(out, "%s|%s|%s|%u", line.nick, line.sender, line.command, line.number);
	for (i = 0; i < line.n_params; i++)
		g_string_append_printf(out, "|%s", line.params[i]);
	for (; i < AXIS_IRC_MAX_PARAMS; i++)
		g_assert_null(line.params[i]);
	return g_string_free(out, FALSE);
}

static void
assert_line(
	const gchar *text,
	const gchar *want
){
	g_autofree gchar *got = parsed(text, -1);

	if (strcmp(got, want) != 0)
		g_error("\"%s\" is read as \"%s\", not \"%s\"", text, got, want);
}

/* Spec: Every form of a line that Axis reads */
static void
test_line_forms(void)
{
	assert_line("PING :irc.example.org", "||PING|0|irc.example.org");
	assert_line("PING irc.example.org", "||PING|0|irc.example.org");
	assert_line(":irc.example.org 001 saltmere_reader :Welcome to the network", "|irc.example.org|001|1|saltmere_reader|"
		"Welcome to the network");
	assert_line(":irc.example.org 433 * saltmere_reader :Nickname is already in use.", "|irc.example.org|433|433|*|"
		"saltmere_reader|Nickname is already in use.");
	assert_line(":irc.example.org 353 saltmere_reader = #shelf :+ShelfBot @Keeper lantern", "|irc.example.org|353|353|"
		"saltmere_reader|=|#shelf|+ShelfBot @Keeper lantern");
	assert_line(":ShelfBot!shelf@bots.example.org PRIVMSG saltmere_reader :\001DCC SEND a.epub 1 2 3\001",
		"ShelfBot|ShelfBot!shelf@bots.example.org|PRIVMSG|0|saltmere_reader|\001DCC SEND a.epub 1 2 3\001");
	assert_line(":Keeper!k@staff.example.org KICK #shelf saltmere_reader :no scripts please",
		"Keeper|Keeper!k@staff.example.org|KICK|0|#shelf|saltmere_reader|no scripts please");
	assert_line(":old!u@h.example.org nick :new", "old|old!u@h.example.org|NICK|0|new");
	/* A last parameter may be empty, begin with a colon or hold spaces. */
	assert_line("NOTICE you :", "||NOTICE|0|you|");
	assert_line("NOTICE you ::: a  b ", "||NOTICE|0|you|:: a  b ");
	/* More than one space between is one, and spaces at the end are none. */
	assert_line(":s  MODE   #shelf  +v   ShelfBot  ", "|s|MODE|0|#shelf|+v|ShelfBot");
	assert_line("QUIT", "||QUIT|0");
	/* Not of UTF-8: read all the same. */
	assert_line("NOTICE you :caf\xe9", "||NOTICE|0|you|caf\xe9");

	/* A nickname only from "nickname!user@host", and only one that may be
	 * one: a server, or half of it, is no bot that was asked. */
	assert_line(":ShelfBot NOTICE you :hello", "|ShelfBot|NOTICE|0|you|hello");
	assert_line(":ShelfBot!shelf NOTICE you :hello", "|ShelfBot!shelf|NOTICE|0|you|hello");
	assert_line(":Shelf.Bot!s@h NOTICE you :hello", "|Shelf.Bot!s@h|NOTICE|0|you|hello");
	assert_line(":!s@h NOTICE you :hello", "|!s@h|NOTICE|0|you|hello");
	assert_line(":a234567890123456789012345678901!s@h NOTICE you :x", "|a234567890123456789012345678901!s@h|NOTICE|0|you|x");
	assert_line(":a23456789012345678901234567890!s@h NOTICE you :x",
		"a23456789012345678901234567890|a23456789012345678901234567890!s@h|NOTICE|0|you|x");
	assert_line(":[a]\\`_^{|}-!s@h NOTICE you :x", "[a]\\`_^{|}-|[a]\\`_^{|}-!s@h|NOTICE|0|you|x");
}

/* The bounds: 15 parameters, the last of which takes what is left; and what
 * is no line. */
static void
test_line_bounds(void)
{
	g_autofree gchar *longest = g_strnfill(AXIS_IRC_LINE_MAX_BYTES - 1, 'A');
	g_autofree gchar *over = g_strnfill(AXIS_IRC_LINE_MAX_BYTES, 'x');
	AxisIrcLine line;
	gchar *got;

	assert_line("X 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17", "||X|0|1|2|3|4|5|6|7|8|9|10|11|12|13|14|15 16 17");
	assert_line("X 1 2 3 4 5 6 7 8 9 10 11 12 13 14 :15 16", "||X|0|1|2|3|4|5|6|7|8|9|10|11|12|13|14|15 16");

	assert_line("", "no line");
	assert_line(":", "no line");
	assert_line(": PING", "no line");
	assert_line(":irc.example.org", "no line");
	assert_line(":irc.example.org ", "no line");
	assert_line(" PING :x", "no line");
	assert_line("@time=1 PING :x", "no line");
	assert_line("12 x", "no line");
	assert_line("1234 x", "no line");
	assert_line("P1NG x", "no line");
	assert_line("ABCDEFGHIJKLMNOPQRSTU x", "no line");
	assert_line("ABCDEFGHIJKLMNOPQRST x", "||ABCDEFGHIJKLMNOPQRST|0|x");
	assert_line("PING :a\rQUIT", "no line");
	assert_line("PING :a\nQUIT", "no line");
	got = parsed("PING :a\0b", 9);
	g_assert_cmpstr(got, ==, "no line");
	g_free(got);
	/* The longest that a line's end leaves room for, and one byte more. */
	memcpy(longest, "PING ", 5);
	g_assert_true(axis_irc_line_parse(longest, strlen(longest), &line));
	g_assert_cmpuint(strlen(line.params[0]), ==, AXIS_IRC_LINE_MAX_BYTES - 6);
	memcpy(over, "PING ", 5);
	g_assert_false(axis_irc_line_parse(over, strlen(over), &line));
	g_assert_false(axis_irc_line_parse(NULL, 0, &line));
}

/* ── Writing a line ─────────────────────────────────────────────── */

static gchar *
privmsg(
	const gchar *to,
	const gchar *text
){
	const gchar *params[2] = { NULL, NULL };

	params[0] = to;
	return axis_irc_line_new("PRIVMSG", params, text);
}

/* Spec: What is written has no control character, whatever it is given */
static void
test_line_write(void)
{
	static const gchar *const no_text[] = { "a\r\nQUIT", "a\nQUIT", "a\rQUIT", "\001VERSION\001", "a\002b", "a\tb", "a\x7f",
		"a\xc2\x85" "b", "a\xe9", "a" "\xe2\x80\xae" "b", "a" "\xe2\x81\xa6" "b", "a" "\xe2\x80\x8b" "b",
		"a" "\xc2\xad" "b", "a" "\xef\xbb\xbf", "a" "\xe2\x80\xa8" "b", "a" "\xe2\x80\xa9" "b",
		"a" "\xef\xbf\xb9" "b", "a" "\xf3\xa0\x81\xa2" "b", "a" "\xe2\x80\x8d" "b", NULL };
	static const gchar *const no_param[] = { "", ":x", "#a b", "#a\r\nQUIT", "#a\xff", "\001", NULL };
	static const gchar *const no_command[] = { "", "PRIV MSG", "PRIVMSG\r\nQUIT", "N0TICE", "ABCDEFGHIJKLMNOPQRSTU", NULL };
	const gchar *many[AXIS_IRC_MAX_PARAMS + 2];
	gchar *line;
	guint i;

	line = privmsg("#shelf", "!ShelfBot Ann Example - The Saltmere Ledger.epub  ::INFO:: 1.3MB");
	g_assert_cmpstr(line, ==, "PRIVMSG #shelf :!ShelfBot Ann Example - The Saltmere Ledger.epub  ::INFO:: 1.3MB\r\n");
	g_free(line);
	line = privmsg("#shelf", "");
	g_assert_cmpstr(line, ==, "PRIVMSG #shelf :\r\n");
	g_free(line);
	line = privmsg("#shelf", "Caf\xc3\xa9 Saltmere");
	g_assert_cmpstr(line, ==, "PRIVMSG #shelf :Caf\xc3\xa9 Saltmere\r\n");
	g_free(line);
	line = axis_irc_line_new("quit", NULL, NULL);
	g_assert_cmpstr(line, ==, "QUIT\r\n");
	g_free(line);

	for (i = 0; no_text[i] != NULL; i++) {
		g_assert_null(privmsg("#shelf", no_text[i]));
		g_assert_null(axis_irc_ctcp_answer_new("ShelfBot", "VERSION", no_text[i]));
	}
	for (i = 0; no_param[i] != NULL; i++)
		g_assert_null(privmsg(no_param[i], "x"));
	for (i = 0; no_command[i] != NULL; i++) {
		g_assert_null(axis_irc_line_new(no_command[i], NULL, "x"));
		g_assert_null(axis_irc_ctcp_answer_new("ShelfBot", no_command[i], "x"));
	}
	g_assert_null(axis_irc_line_new(NULL, NULL, "x"));

	/* 512 bytes with its end, and never cut: one byte more is refused. */
	{
		gsize room = AXIS_IRC_LINE_MAX_BYTES - strlen("PRIVMSG #shelf :\r\n");
		g_autofree gchar *fits = g_strnfill(room, 'a');
		g_autofree gchar *over = g_strnfill(room + 1, 'a');

		line = privmsg("#shelf", fits);
		g_assert_cmpuint(strlen(line), ==, AXIS_IRC_LINE_MAX_BYTES);
		g_free(line);
		g_assert_null(privmsg("#shelf", over));
	}
	for (i = 0; i < AXIS_IRC_MAX_PARAMS + 1; i++)
		many[i] = "x";
	many[AXIS_IRC_MAX_PARAMS + 1] = NULL;
	g_assert_null(axis_irc_line_new("X", many, NULL));
	many[AXIS_IRC_MAX_PARAMS] = NULL;
	line = axis_irc_line_new("X", many, NULL);
	g_assert_nonnull(line);
	g_free(line);
	g_assert_null(axis_irc_line_new("X", many, "x"));

	/* The answer to VERSION: the two marks are its only control characters. */
	line = axis_irc_ctcp_answer_new("ShelfBot", "version", "Axis 1.0.0 https://axis.example.org");
	g_assert_cmpstr(line, ==, "NOTICE ShelfBot :\001VERSION Axis 1.0.0 https://axis.example.org\001\r\n");
	g_free(line);
	g_assert_null(axis_irc_ctcp_answer_new("Shelf Bot", "VERSION", "x"));
	g_assert_null(axis_irc_ctcp_answer_new("#shelf", "VERSION", "x"));
	g_assert_null(axis_irc_ctcp_answer_new("a,b", "VERSION", "x"));
	g_assert_null(axis_irc_ctcp_answer_new("", "VERSION", "x"));
	/* To a server, by its name. */
	line = axis_irc_ctcp_answer_new("irc-2.example.org", "VERSION", "x");
	g_assert_cmpstr(line, ==, "NOTICE irc-2.example.org :\001VERSION x\001\r\n");
	g_free(line);
	g_assert_null(axis_irc_ctcp_answer_new("irc..example.org", "VERSION", "x"));
	g_assert_null(axis_irc_ctcp_answer_new(".example.org", "VERSION", "x"));
	g_assert_null(axis_irc_ctcp_answer_new("example.", "VERSION", "x"));
	g_assert_null(axis_irc_ctcp_answer_new("irc.example.org,#shelf", "VERSION", "x"));
	g_assert_null(axis_irc_ctcp_answer_new("irc.example.org x", "VERSION", "x"));
	{
		g_autofree gchar *label = g_strnfill(61, 'a');
		g_autofree gchar *longest = g_strconcat(label, ".b", NULL);
		g_autofree gchar *longer = g_strconcat(label, ".bc", NULL);

		line = axis_irc_ctcp_answer_new(longest, "VERSION", "x");
		g_assert_nonnull(line);
		g_free(line);
		g_assert_null(axis_irc_ctcp_answer_new(longer, "VERSION", "x"));
	}
}

/* ── CTCP and DCC ───────────────────────────────────────────────── */

static void
test_ctcp(void)
{
	static const gchar *const none[] = { "", "VERSION", "\001", "\001\001", "\001VERSION", "\001VER\001SION\001",
		"\001VERSION\001 ", " \001VERSION\001", "\001 VERSION\001", "\001VERSION9\001", "\001ABCDEFGHIJKLMNOPQRSTU\001", NULL };
	AxisIrcCtcp ctcp;
	guint i;

	g_assert_true(axis_irc_ctcp_parse("\001version\001", &ctcp));
	g_assert_cmpstr(ctcp.command, ==, "VERSION");
	g_assert_cmpuint(ctcp.length, ==, 0);
	g_assert_true(axis_irc_ctcp_parse("\001PING  12 34\001", &ctcp));
	g_assert_cmpstr(ctcp.command, ==, "PING");
	g_assert_cmpmem(ctcp.text, ctcp.length, "12 34", 5);
	for (i = 0; none[i] != NULL; i++) {
		if (axis_irc_ctcp_parse(none[i], &ctcp))
			g_error("CTCP request %u is read, and is none", i);
		g_assert_cmpstr(ctcp.command, ==, "");
		g_assert_cmpuint(ctcp.length, ==, 0);
	}
	g_assert_false(axis_irc_ctcp_parse(NULL, &ctcp));
}

/* A request whose answer does not depend on what follows it is known without
 * its closing mark too. */
static void
test_ctcp_asks(void)
{
	static const gchar *const asks[] = { "\001VERSION\001", "\001version", "\001VERSION", "\001VERSION\001 ", "\001VERSION x",
		"\001Version 1.0\001" };
	static const gchar *const not[] = { "", "\001", "VERSION", "\001VERSIO", "\001VERSIONS\001", "\001VERSION9", "\001 VERSION\001",
		" \001VERSION\001", "\001TIME\001", "\002VERSION\002", "\001\001VERSION\001" };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(asks); i++)
		g_assert_true(axis_irc_ctcp_asks(asks[i], "VERSION"));
	for (i = 0; i < G_N_ELEMENTS(not); i++)
		g_assert_false(axis_irc_ctcp_asks(not[i], "VERSION"));
	g_assert_false(axis_irc_ctcp_asks(NULL, "VERSION"));
}

/* @args after "DCC SEND ", read: "state name address port size". */
static void
assert_offer(
	const gchar       *args,
	AxisIrcOfferState  state,
	const gchar       *name,
	const gchar       *address,
	guint              port,
	gint64             size
){
	g_autofree gchar *text = g_strdup_printf("\001DCC SEND %s\001", args);
	g_autofree gchar *got = NULL;
	AxisIrcOffer offer;

	if (!axis_irc_offer_parse(text, &offer))
		g_error("\"%s\" is not read as an offer", args);
	got = axis_irc_offer_dup_address(&offer);
	if (offer.state != state || strcmp(offer.name, name) != 0 || strcmp(got, address) != 0 || offer.port != port ||
	    offer.size != size)
		g_error("\"%s\" is read as state %d, \"%s\", %s port %u, %" G_GINT64_FORMAT " bytes", args, offer.state, offer.name,
			got, offer.port, offer.size);
	g_assert_true((axis_irc_offer_state_describe(offer.state) == NULL) == (state == AXIS_IRC_OFFER_GOOD));
}

static void
assert_bad(
	const gchar       *args,
	AxisIrcOfferState  state,
	const gchar       *name
){
	assert_offer(args, state, name, "0.0.0.0", 0, 0);
}

/* Spec: An offer's name in quotation marks, with spaces, with "_" for
 * spaces */
static void
test_offer_names(void)
{
	/* (16909060 is 1.2.3.4.) */
	assert_offer("Ledger.epub 16909060 5000 1300000", AXIS_IRC_OFFER_GOOD, "Ledger.epub", "1.2.3.4", 5000, 1300000);
	assert_offer("\"Ann Example - The Saltmere Ledger.epub\" 16909060 5000 1300000", AXIS_IRC_OFFER_GOOD,
		"Ann Example - The Saltmere Ledger.epub", "1.2.3.4", 5000, 1300000);
	assert_offer("Ann Example - The Saltmere Ledger.epub 16909060 5000 1300000", AXIS_IRC_OFFER_GOOD,
		"Ann Example - The Saltmere Ledger.epub", "1.2.3.4", 5000, 1300000);
	assert_offer("Ann_Example_-_The_Saltmere_Ledger.epub 16909060 5000 1300000", AXIS_IRC_OFFER_GOOD,
		"Ann_Example_-_The_Saltmere_Ledger.epub", "1.2.3.4", 5000, 1300000);
	/* Words of the name that look like what follows it: from its end. */
	assert_offer("Saltmere 2 16909060 5000 77", AXIS_IRC_OFFER_GOOD, "Saltmere 2", "1.2.3.4", 5000, 77);
	assert_offer("Saltmere 1 2 3 4 16909060 5000 77", AXIS_IRC_OFFER_GOOD, "Saltmere 1 2 3 4", "1.2.3.4", 5000, 77);
	assert_offer("1984 16909060 5000 77", AXIS_IRC_OFFER_GOOD, "1984", "1.2.3.4", 5000, 77);
	assert_offer("Saltmere 0 16909060 5000 77", AXIS_IRC_OFFER_GOOD, "Saltmere 0", "1.2.3.4", 5000, 77);
	assert_offer("\"Saltmere 1 2 3\" 16909060 5000 77", AXIS_IRC_OFFER_GOOD, "Saltmere 1 2 3", "1.2.3.4", 5000, 77);
	assert_offer("\"The \"Copper\" Gate.epub\" 16909060 5000 77", AXIS_IRC_OFFER_GOOD, "The \"Copper\" Gate.epub", "1.2.3.4",
		5000, 77);
	assert_offer("  Ledger.epub   16909060  5000   77  ", AXIS_IRC_OFFER_GOOD, "Ledger.epub", "1.2.3.4", 5000, 77);
	/* A name that is a path, or bytes that are no UTF-8: text to compare. */
	assert_offer("../../etc/Ledger.epub 16909060 5000 77", AXIS_IRC_OFFER_GOOD, "../../etc/Ledger.epub", "1.2.3.4", 5000, 77);
	assert_offer("Caf\xe9.epub 16909060 5000 77", AXIS_IRC_OFFER_GOOD, "Caf\xe9.epub", "1.2.3.4", 5000, 77);
	/* No name, or marks that do not shut. */
	assert_bad("\"\" 16909060 5000 77", AXIS_IRC_OFFER_FORM, "");
	assert_bad("\"Ledger.epub 16909060 5000 77", AXIS_IRC_OFFER_FORM, "Ledger.epub 16909060 5000 77");
	assert_bad("\"Ledger\".epub 16909060 5000 77", AXIS_IRC_OFFER_FORM, "Ledger");
}

/* Spec: A number of 32 bits and past it; an IPv6 address, which is a bad
 * offer */
static void
test_offer_address(void)
{
	assert_offer("L.epub 0 5000 77", AXIS_IRC_OFFER_GOOD, "L.epub", "0.0.0.0", 5000, 77);	/* the connection refuses it */
	assert_offer("L.epub 2130706433 5000 77", AXIS_IRC_OFFER_GOOD, "L.epub", "127.0.0.1", 5000, 77);	/* and this */
	assert_offer("L.epub 4294967295 5000 77", AXIS_IRC_OFFER_GOOD, "L.epub", "255.255.255.255", 5000, 77);
	assert_bad("L.epub 4294967296 5000 77", AXIS_IRC_OFFER_ADDRESS, "L.epub");
	assert_bad("L.epub 99999999999999999999999 5000 77", AXIS_IRC_OFFER_ADDRESS, "L.epub");
	assert_bad("L.epub -1062731776 5000 77", AXIS_IRC_OFFER_ADDRESS, "L.epub");
	assert_bad("L.epub 016909060 5000 77", AXIS_IRC_OFFER_ADDRESS, "L.epub");
	assert_bad("L.epub 1.2.3.4 5000 77", AXIS_IRC_OFFER_ADDRESS, "L.epub");
	assert_bad("L.epub 2001:db8::7 5000 77", AXIS_IRC_OFFER_ADDRESS, "L.epub");
	assert_bad("L.epub [2001:db8::7] 5000 77", AXIS_IRC_OFFER_ADDRESS, "L.epub");
	assert_bad("\"The Ledger.epub\" 2001:db8::7 5000 77", AXIS_IRC_OFFER_ADDRESS, "The Ledger.epub");
	assert_bad("\"The Ledger.epub\" 0x01020304 5000 77", AXIS_IRC_OFFER_ADDRESS, "The Ledger.epub");
}

/* Spec: A passive offer; and a port out of its range */
static void
test_offer_port(void)
{
	assert_bad("The Ledger.epub 16909060 0 77", AXIS_IRC_OFFER_PASSIVE, "The Ledger.epub");
	assert_bad("The Ledger.epub 16909060 0 77 42", AXIS_IRC_OFFER_PASSIVE, "The Ledger.epub");
	assert_bad("\"The Ledger.epub\" 16909060 0 77 42", AXIS_IRC_OFFER_PASSIVE, "The Ledger.epub");
	assert_bad("Saltmere 2 16909060 0 77", AXIS_IRC_OFFER_PASSIVE, "Saltmere 2");
	assert_bad("\"The Ledger.epub\" 2001:db8::7 0 77", AXIS_IRC_OFFER_PASSIVE, "The Ledger.epub");
	assert_offer("L.epub 16909060 1024 77", AXIS_IRC_OFFER_GOOD, "L.epub", "1.2.3.4", 1024, 77);
	assert_offer("L.epub 16909060 65535 77", AXIS_IRC_OFFER_GOOD, "L.epub", "1.2.3.4", 65535, 77);
	assert_bad("L.epub 16909060 1023 77", AXIS_IRC_OFFER_PORT, "L.epub");
	assert_bad("L.epub 16909060 80 77", AXIS_IRC_OFFER_PORT, "L.epub");
	assert_bad("L.epub 16909060 65536 77", AXIS_IRC_OFFER_PORT, "L.epub");
	assert_bad("L.epub 16909060 4294968296 77", AXIS_IRC_OFFER_PORT, "L.epub");
	assert_bad("L.epub 16909060 05000 77", AXIS_IRC_OFFER_PORT, "L.epub");
	assert_bad("L.epub 16909060 -5000 77", AXIS_IRC_OFFER_PORT, "L.epub");
}

/* Spec: A size of 0 and one that is missing */
static void
test_offer_size(void)
{
	assert_offer("L.epub 16909060 5000 1", AXIS_IRC_OFFER_GOOD, "L.epub", "1.2.3.4", 5000, 1);
	assert_offer("L.epub 16909060 5000 9223372036854775807", AXIS_IRC_OFFER_GOOD, "L.epub", "1.2.3.4", 5000, G_MAXINT64);
	assert_bad("L.epub 16909060 5000 9223372036854775808", AXIS_IRC_OFFER_SIZE, "L.epub");
	assert_bad("L.epub 16909060 5000 0", AXIS_IRC_OFFER_SIZE, "L.epub");
	assert_bad("L.epub 16909060 5000 -1", AXIS_IRC_OFFER_SIZE, "L.epub");
	assert_bad("The Ledger.epub 16909060 5000", AXIS_IRC_OFFER_SIZE, "The Ledger.epub");
	assert_bad("\"The Ledger.epub\" 16909060 5000", AXIS_IRC_OFFER_SIZE, "The Ledger.epub");
	assert_bad("The Ledger.epub 16909060", AXIS_IRC_OFFER_FORM, "The Ledger.epub");
	assert_bad("The Ledger.epub", AXIS_IRC_OFFER_FORM, "The Ledger.epub");
	assert_bad("\"The Ledger.epub\" 16909060 5000 77 42", AXIS_IRC_OFFER_FORM, "The Ledger.epub");
	/* A size that is no whole number is the bot's, without quotation marks
	 * as with them: not another file's name. */
	assert_bad("The Ledger.epub 16909060 5000 1.5", AXIS_IRC_OFFER_SIZE, "The Ledger.epub");
	assert_bad("\"The Ledger.epub\" 16909060 5000 1.5", AXIS_IRC_OFFER_SIZE, "The Ledger.epub");
	assert_bad("The Ledger.epub 16909060 5.0 77", AXIS_IRC_OFFER_PORT, "The Ledger.epub");
}

/* What is no offer: another CTCP message, one that was cut off, and one
 * with a control character in it. */
static void
test_offer_none(void)
{
	static const gchar *const none[] = { "DCC SEND L.epub 16909060 5000 77", "\001DCC SEND L.epub 16909060 5000 77",
		"\001DCC CHAT chat 16909060 5000\001", "\001DCC RESUME L.epub 5000 77\001", "\001DCC ACCEPT L.epub 5000 77\001",
		"\001DCC\001", "\001DCC SEND\001", "\001DCC SENDS L.epub 16909060 5000 77\001", "\001VERSION\001",
		"\001DCC SEND L\002.epub 16909060 5000 77\001", "\001DCC SEND L.epub\t16909060 5000 77\001", "", NULL };
	AxisIrcOffer offer;
	guint i;

	for (i = 0; none[i] != NULL; i++) {
		if (axis_irc_offer_parse(none[i], &offer))
			g_error("message %u is read as an offer of \"%s\"", i, offer.name);
		g_assert_cmpint(offer.state, !=, AXIS_IRC_OFFER_GOOD);
		g_assert_cmpstr(offer.name, ==, "");
	}
	g_assert_false(axis_irc_offer_parse(NULL, &offer));

	/* A message of more than 512 bytes is no offer, and its name is not
	 * copied into a buffer that holds 512. */
	{
		g_autofree gchar *name = g_strnfill(605, 'a');
		g_autofree gchar *over = g_strdup_printf("\001DCC SEND %s.epub 16909060 5000 77\001", name);
		/* The text after "DCC " is 512 bytes at most: "SEND " and the rest around the
		 * name are 22 of them. */
		g_autofree gchar *fits = g_strdup_printf("\001DCC SEND %.*s 16909060 5000 77\001", 511 - 22, name);
		g_autofree gchar *edge = g_strdup_printf("\001DCC SEND %.*s 16909060 5000 77\001", 512 - 22, name);

		g_assert_false(axis_irc_offer_parse(over, &offer));
		g_assert_cmpstr(offer.name, ==, "");
		g_assert_true(axis_irc_offer_parse(fits, &offer));
		g_assert_cmpint(offer.state, ==, AXIS_IRC_OFFER_GOOD);
		g_assert_false(axis_irc_offer_parse(edge, &offer));
	}
}

/* ── The list's lines ───────────────────────────────────────────── */

#define LONG_ID "AbCdEfGhIjKlMnOpQrStUv"
#define EXAMPLE "Ann Example - The Saltmere Ledger"

/* @line, read as "bot|name|format|size", or "dropped". */
static void
assert_file(
	const gchar *line,
	const gchar *want
){
	g_autoptr(AxisBooksIrcFile) file = axis_books_irc_file_new(line, strlen(line));
	g_autofree gchar *got = NULL;

	got = file == NULL ? g_strdup("dropped") : g_strdup_printf("%s|%s|%s|%" G_GINT64_FORMAT, file->bot, file->name,
		axis_book_format_name(file->format), file->size);
	if (strcmp(got, want) != 0)
		g_error("\"%s\" is read as \"%s\", not \"%s\"", line, got, want);
	if (file != NULL) {
		g_autofree gchar *key = axis_books_irc_key(file->name, -1);

		g_assert_cmpstr(file->key, ==, key);
		g_assert_true(g_str_has_prefix(line, file->line));
	}
}

/* A line of 1 is @what after a bot and a name. */
static void
assert_end(
	const gchar *end,
	const gchar *want
){
	g_autofree gchar *line = g_strdup_printf("!ShelfBot " EXAMPLE ".epub%s", end);
	g_autofree gchar *expected = want == NULL ? g_strdup("dropped") : g_strdup_printf("ShelfBot|" EXAMPLE "|epub|%s", want);

	assert_file(line, expected);
}

/* Spec: The six forms of line in design.md; a file name's "- " and "_ " for
 * a colon; a size in each unit */
static void
test_list_lines(void)
{
	assert_file("!ShelfBot " EXAMPLE ".epub  ::INFO:: 1.3MB", "ShelfBot|" EXAMPLE "|epub|1363148");
	assert_file("!LanternServ " EXAMPLE " (Retail).epub", "LanternServ|" EXAMPLE " (Retail)|epub|0");
	assert_file("!CopperBot 0123456789ab | " EXAMPLE ".epub ::INFO:: 1.32MB", "CopperBot|" EXAMPLE "|epub|1384120");
	assert_file("!GateServ %0123456789AB% " EXAMPLE ".epub  ::INFO:: 302.09 KB", "GateServ|" EXAMPLE "|epub|309340");
	assert_file("!HarbourBot " LONG_ID " - " EXAMPLE ": A Novel [eng]  (EPUB) 5.1 MB", "HarbourBot|" EXAMPLE
		": A Novel [eng]|epub|5347737");
	assert_file("!MillBot " EXAMPLE ".epub  ::INFO:: 302KB ::HASH:: 0123456789abcdef", "MillBot|" EXAMPLE "|epub|309248");

	/* A colon, as a file's name writes it. */
	assert_file("!ShelfBot " EXAMPLE "- A Novel (2021).epub", "ShelfBot|" EXAMPLE ": A Novel (2021)|epub|0");
	assert_file("!ShelfBot " EXAMPLE "_ A Novel.epub", "ShelfBot|" EXAMPLE ": A Novel|epub|0");
	assert_file("!ShelfBot Ann_Example-The_Saltmere_Ledger.epub", "ShelfBot|Ann_Example-The_Saltmere_Ledger|epub|0");
	assert_file("!ShelfBot Ann Example - [Saltmere Cycle 03] - Copper_.epub", "ShelfBot|Ann Example - [Saltmere Cycle 03] - "
		"Copper_|epub|0");

	/* The formats, by the name's ending in any case. */
	assert_file("!ShelfBot " EXAMPLE ".kepub.epub", "ShelfBot|" EXAMPLE "|kepub|0");
	assert_file("!ShelfBot " EXAMPLE ".kepub", "ShelfBot|" EXAMPLE "|kepub|0");
	assert_file("!ShelfBot " EXAMPLE ".AZW3", "ShelfBot|" EXAMPLE "|azw3|0");
	assert_file("!ShelfBot " EXAMPLE ".azw", "ShelfBot|" EXAMPLE "|azw|0");
	assert_file("!ShelfBot " EXAMPLE ".mobi ::INFO:: 2M", "ShelfBot|" EXAMPLE "|mobi|2097152");
	assert_file("!ShelfBot " EXAMPLE ".pdf", "ShelfBot|" EXAMPLE "|pdf|0");
	/* The format in brackets, after an identifier of 22 characters alone. */
	assert_file("!HarbourBot " LONG_ID " - " EXAMPLE " (Retail) (mobi)", "HarbourBot|" EXAMPLE " (Retail)|mobi|0");
	assert_file("!HarbourBot AbCdEfGhIjKlMnOp+rS/U_ - " EXAMPLE " (PDF) 12 MB", "HarbourBot|" EXAMPLE "|pdf|12582912");
	assert_file("!HarbourBot AbCdEfGhIjKlMnOp+rS/U- - " EXAMPLE " (PDF) 12 MB", "HarbourBot|" EXAMPLE "|pdf|12582912");
	assert_file("!HarbourBot " EXAMPLE " (EPUB) 5.1 MB", "dropped");

	/* A size in each unit, with and without a space. */
	assert_end(" ::INFO:: 700B", "700");
	assert_end(" ::INFO:: 2KB", "2048");
	assert_end(" ::INFO:: 2 K", "2048");
	assert_end(" ::INFO:: 1.5 MB", "1572864");
	assert_end(" ::INFO:: 1.5M", "1572864");
	assert_end(" ::INFO:: 1GB", "1073741824");
	assert_end(" ::INFO:: 0.25 G", "268435456");
	assert_end("::INFO::1KB", "1024");
	/* Six digits after the point are read, seven are not; nine before it. */
	assert_end(" ::INFO:: 1.000001MB", "1048577");
	assert_end(" ::INFO:: 999999999B", "999999999");
	/* White space at the end goes. */
	assert_end("  ", "0");
	assert_end("\r", "0");
	assert_end(" ::INFO:: 2KB \t\r\n", "2048");
	/* An identifier's length: 8 to 40 digits. */
	assert_file("!CopperBot 01234567 | " EXAMPLE ".epub", "CopperBot|" EXAMPLE "|epub|0");
	assert_file("!CopperBot 0123456 | " EXAMPLE ".epub", "CopperBot|0123456 | " EXAMPLE "|epub|0");
	/* 40 digits are an identifier, 41 are the name's own; the same between two
	 * "%"; 22 characters are the long one, 21 and 23 are not, nor 22 with a
	 * character that is none of its. */
	assert_file("!CopperBot 0123456789abcdef0123456789abcdef01234567 | " EXAMPLE ".epub", "CopperBot|" EXAMPLE "|epub|0");
	assert_file("!CopperBot 0123456789abcdef0123456789abcdef012345678 | " EXAMPLE ".epub",
		"CopperBot|0123456789abcdef0123456789abcdef012345678 | " EXAMPLE "|epub|0");
	assert_file("!GateServ %0123456789abcdef0123456789abcdef01234567% " EXAMPLE ".epub", "GateServ|" EXAMPLE "|epub|0");
	assert_file("!GateServ %0123456789abcdef0123456789abcdef012345678% " EXAMPLE ".epub",
		"GateServ|%0123456789abcdef0123456789abcdef012345678% " EXAMPLE "|epub|0");
	assert_file("!GateServ %0123456% " EXAMPLE ".epub", "GateServ|%0123456% " EXAMPLE "|epub|0");
	assert_file("!HarbourBot AbCdEfGhIjKlMnOpQrStU - " EXAMPLE " (EPUB) 5 MB", "dropped");
	assert_file("!HarbourBot AbCdEfGhIjKlMnOpQrStUvW - " EXAMPLE " (EPUB) 5 MB", "dropped");
	assert_file("!HarbourBot AbCdEfGhIjKlMnOpQrSt=v - " EXAMPLE " (EPUB) 5 MB", "dropped");
	/* A bot of 30 characters, and one of a nickname's odd ones. */
	assert_file("!a23456789012345678901234567890 Saltmere.epub", "a23456789012345678901234567890|Saltmere|epub|0");
	assert_file("![Shelf]`_^{|}\\- Saltmere.epub", "[Shelf]`_^{|}\\-|Saltmere|epub|0");
}

/* Spec: What is dropped: an archive, audio, no format, not UTF-8, a control
 * character, 351 bytes, and a sentence after "::INFO::" or "::HASH::" */
static void
test_list_dropped(void)
{
	static const gchar *const dropped[] = {
		/* Not a line of a bot. */
		"", "!", "!ShelfBot", "!ShelfBot ", "ShelfBot " EXAMPLE ".epub", " !ShelfBot " EXAMPLE ".epub", "! " EXAMPLE ".epub",
		"!Shelf.Bot " EXAMPLE ".epub", "!#shelf " EXAMPLE ".epub", "!a234567890123456789012345678901 " EXAMPLE ".epub",
		/* Archives, audio, text, and no format at all. */
		"!ShelfBot " EXAMPLE ".zip", "!ShelfBot " EXAMPLE " (epub).rar ::INFO:: 5MB", "!ShelfBot " EXAMPLE ".epub.7z",
		"!ShelfBot " EXAMPLE ".mp3", "!ShelfBot " EXAMPLE ".m4b", "!ShelfBot " EXAMPLE ".txt", "!ShelfBot " EXAMPLE,
		"!ShelfBot " EXAMPLE " ::INFO:: 5MB", "!ShelfBot .epub", "!HarbourBot " LONG_ID " - " EXAMPLE " (ZIP) 5.1 MB",
		"!HarbourBot " LONG_ID " - " EXAMPLE ".epub", "!HarbourBot " LONG_ID " - " EXAMPLE " (EPUB",
		/* Not UTF-8, and a control character. */
		"!ShelfBot Caf\xe9 Saltmere.epub", "!ShelfBot Salt\tmere.epub", "!ShelfBot Salt\001mere.epub",
		"!ShelfBot Salt\x7fmere.epub", "!ShelfBot Salt\xc2\x85mere.epub", "!ShelfBot Salt\rmere.epub",
		/* A character that is not seen: a direction mark and isolate, a zero-width
		 * space and joiner, a soft hyphen, a byte order mark, a line and a
		 * paragraph separator, an annotation mark, tag letters. */
		"!ShelfBot Salt\xe2\x80\xae" "mere.epub", "!ShelfBot Salt\xe2\x81\xa6" "mere.epub",
		"!ShelfBot Salt\xe2\x80\x8b" "mere.epub", "!ShelfBot Salt\xe2\x80\x8d" "mere.epub",
		"!ShelfBot Salt\xc2\xad" "mere.epub", "!ShelfBot Salt\xef\xbb\xbf" "mere.epub",
		"!ShelfBot Salt\xe2\x80\xa8" "mere.epub", "!ShelfBot Salt\xe2\x80\xa9" "mere.epub",
		"!ShelfBot Salt\xef\xbf\xb9" "mere.epub", "!ShelfBot Salt\xf3\xa0\x81\xa2\xf3\xa0\x81\xb5" "mere.epub",
		"!Shelf\xe2\x80\x8b" "Bot Saltmere.epub",
		/* A name that has fewer than three letters and digits to compare. */
		"!ShelfBot It.epub", "!ShelfBot \xd0\x9a\xd0\xbd\xd0\xb8\xd0\xb3\xd0\xb0 2.epub", NULL
	};
	static const gchar *const ends[] = {
		" ::INFO::", " ::INFO:: ", " ::INFO:: 5", " ::INFO:: MB", " ::INFO:: 5 TB", " ::INFO:: 5mb", " ::INFO:: 5  MB",
		" ::INFO:: .5MB", " ::INFO:: 5.MB", " ::INFO:: 1.1234567MB", " ::INFO:: 1.99999999999999999999999999MB", " ::INFO:: 1,5MB", " ::INFO:: -5MB", " ::INFO:: 0MB", " ::INFO:: 1234567890KB",
		" ::INFO:: buy at shop.example.com", " ::INFO:: 5MB buy at shop.example.com", " ::INFO:: buy 5MB",
		" ::INFO:: 5MB ::INFO:: 5MB", " ::INFO:: 5MB ::HASH::", " ::INFO:: 5MB ::HASH:: 0123456",
		" ::INFO:: 5MB ::HASH:: 01234567 and more", " ::INFO:: 5MB ::HASH:: not a hash at all",
		" ::INFO:: 5MB ::HASH:: 01234567 ::HASH:: 01234567", " ::INFO:: ::HASH:: 01234567", " ::HASH:: 01234567",
		" ::HASH:: 01234567 ::INFO:: 5MB", " ::INFO:: 5MB ::HASH:: "
			"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0", " and a sentence", NULL
	};
	guint i;

	for (i = 0; dropped[i] != NULL; i++)
		assert_file(dropped[i], "dropped");
	for (i = 0; ends[i] != NULL; i++)
		assert_end(ends[i], NULL);
	/* What form 5 has after its size, too. */
	assert_file("!HarbourBot " LONG_ID " - " EXAMPLE " (EPUB) 5.1 MB - [Harbours, Ledgers]", "dropped");
	assert_file("!HarbourBot " LONG_ID " - " EXAMPLE " (EPUB) buy at shop.example.com", "dropped");
	/* 350 bytes, and 351; the white space at the end does not count. */
	{
		g_autofree gchar *fill = g_strnfill(AXIS_BOOKS_IRC_LINE_MAX_BYTES - strlen("!ShelfBot .epub"), 'a');
		g_autofree gchar *longest = g_strdup_printf("!ShelfBot %s.epub  \r", fill);
		g_autofree gchar *over = g_strdup_printf("!ShelfBot %sa.epub", fill);
		g_autofree gchar *want = g_strdup_printf("ShelfBot|%s|epub|0", fill);

		assert_file(longest, want);
		assert_file(over, "dropped");
	}
	/* A NUL ends no text that is read by its length. */
	g_assert_null(axis_books_irc_file_new("!ShelfBot Salt\0mere.epub", 24));
	g_assert_null(axis_books_irc_file_new(NULL, 0));
}

/* ── The list's bounds ──────────────────────────────────────────── */

typedef struct
{
	const gchar *name;
	const gchar *data;
	gsize        length;
	guint32      states;	/* the size that the directory states; 0: the right one */
} ZipPart;

static void
put16(
	GByteArray *out,
	guint       value
){
	guint8 bytes[2];

	bytes[0] = (guint8)(value & 0xff);
	bytes[1] = (guint8)(value >> 8);
	g_byte_array_append(out, bytes, 2);
}

static void
put32(
	GByteArray *out,
	guint32     value
){
	put16(out, value & 0xffff);
	put16(out, value >> 16);
}

static GByteArray *
deflated(
	const gchar *data,
	gsize        length
){
	g_autoptr(GConverter) conv = G_CONVERTER(g_zlib_compressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW, 9));
	GByteArray *out = g_byte_array_new();
	gsize done = 0;

	for (;;) {
		guint8 piece[4096];
		gsize read = 0;
		gsize written = 0;
		g_autoptr(GError) error = NULL;
		GConverterResult r = g_converter_convert(conv, data + done, length - done, piece, sizeof(piece),
			G_CONVERTER_INPUT_AT_END, &read, &written, &error);

		g_assert_no_error(error);
		done += read;
		g_byte_array_append(out, piece, (guint)written);
		if (r == G_CONVERTER_FINISHED)
			return out;
	}
}

/* A ZIP of @parts, each deflated. */
static GByteArray *
zip_of(
	const ZipPart *parts,
	guint          n
){
	GByteArray *out = g_byte_array_new();
	g_autoptr(GByteArray) dir = g_byte_array_new();
	guint32 dir_at;
	guint i;

	for (i = 0; i < n; i++) {
		g_autoptr(GByteArray) packed = deflated(parts[i].data, parts[i].length);
		guint32 crc = axis_book_zip_crc32(0, (const guint8 *)parts[i].data, parts[i].length);
		guint32 size = parts[i].states != 0 ? parts[i].states : (guint32)parts[i].length;
		guint32 at = out->len;
		guint name_length = (guint)strlen(parts[i].name);
		guint head;

		for (head = 0; head < 2; head++) {
			GByteArray *to = head == 0 ? out : dir;

			put32(to, head == 0 ? 0x04034b50 : 0x02014b50);
			if (head == 1)
				put16(to, 20);
			put16(to, 20);	/* version, flags, method, time, date */
			put16(to, 0);
			put16(to, 8);
			put16(to, 0);
			put16(to, 0x21);
			put32(to, crc);
			put32(to, packed->len);
			put32(to, size);
			put16(to, name_length);
			put16(to, 0);
			if (head == 1) {
				put16(to, 0);	/* comment, disk, attributes */
				put16(to, 0);
				put16(to, 0);
				put32(to, 0);
				put32(to, at);
			}
			g_byte_array_append(to, (const guint8 *)parts[i].name, name_length);
		}
		g_byte_array_append(out, packed->data, packed->len);
	}
	dir_at = out->len;
	g_byte_array_append(out, dir->data, dir->len);
	put32(out, 0x06054b50);
	put16(out, 0);
	put16(out, 0);
	put16(out, n);
	put16(out, n);
	put32(out, dir->len);
	put32(out, dir_at);
	put16(out, 0);
	return out;
}

/* What @bytes is read as: "lines/kept", or why it is no list. */
static void
assert_list(
	const guint8 *bytes,
	gsize         length,
	const gchar  *want
){
	g_auto(AxisBooksIrcList) list = { NULL, 0, FALSE, 0 };
	const gchar *problem = NULL;
	gboolean ok = axis_books_irc_list_read(bytes, length, &list, &problem);
	g_autofree gchar *got = ok ? g_strdup_printf("%u%s/%u", list.n_lines, list.more ? "+" : "", list.n_kept) : NULL;

	g_assert_true(ok == (problem == NULL));
	g_assert_true((list.lines == NULL) == (list.n_kept == 0));
	g_assert_cmpstr(ok ? got : problem, ==, want);
}

static void
assert_zip(
	const ZipPart *parts,
	guint          n,
	const gchar   *want
){
	g_autoptr(GByteArray) zip = zip_of(parts, n);

	assert_list(zip->data, zip->len, want);
}

/* @n lines, every one of which names a file when @good. */
static gchar *
lines_of(
	guint    n,
	gboolean good
){
	GString *text = g_string_new(NULL);
	guint i;

	for (i = 0; i < n; i++)
		g_string_append_printf(text, good ? "!ShelfBot Saltmere %u.epub\r\n" : "hello %u\r\n", i);
	return g_string_free(text, FALSE);
}

/* Spec: 17 entries, 16 MiB inflated, 20,001 lines, 2,001 kept lines, a ZIP
 * cut short, a ZIP without a text file, a plain text file */
static void
test_list_bounds(void)
{
	static const gchar text[] = "Results for: saltmere ledger example\r\n\r\n!ShelfBot " EXAMPLE ".epub  ::INFO:: 1.3MB\r\n"
		"!LanternServ " EXAMPLE " (Retail).epub\r\n!CopperBot " EXAMPLE ".rar";
	ZipPart parts[AXIS_BOOKS_IRC_LIST_MAX_ENTRIES + 1];
	g_autofree gchar *big = g_malloc0(AXIS_BOOKS_IRC_LIST_MAX_BYTES + 1);
	g_autofree gchar *huge = g_malloc0(AXIS_BOOKS_IRC_LIST_MAX_TEXT + 1);
	gchar names[AXIS_BOOKS_IRC_LIST_MAX_ENTRIES + 1][16];
	guint i;

	/* A plain text file, and the same in a ZIP: five lines, two kept. */
	assert_list((const guint8 *)text, strlen(text), "5/2");
	memset(parts, 0, sizeof(parts));
	parts[0].name = "SearchBot_results_for_saltmere_ledger_example.txt";
	parts[0].data = text;
	parts[0].length = strlen(text);
	assert_zip(parts, 1, "5/2");
	{
		g_autoptr(GByteArray) zip = zip_of(parts, 1);
		gsize cut;

		/* Cut short anywhere. */
		for (cut = 4; cut < zip->len; cut++)
			assert_list(zip->data, cut, "it is a ZIP archive that cannot be read");
	}

	/* The first whose name ends in ".txt", of at most 16; no name is used
	 * for anything, and one that leads out of the archive is refused. */
	for (i = 0; i < G_N_ELEMENTS(parts); i++) {
		g_snprintf(names[i], sizeof(names[i]), "%u.nfo", i);
		parts[i].name = names[i];
		parts[i].data = "!ShelfBot Not This One.epub";
		parts[i].length = strlen(parts[i].data);
	}
	assert_zip(parts, 16, "it is a ZIP archive without a text file");
	parts[15].name = "LIST.TXT";
	parts[15].data = text;
	parts[15].length = strlen(text);
	assert_zip(parts, 16, "5/2");
	assert_zip(parts, 17, "it is a ZIP archive of more than 16 files");
	parts[3].name = "first.txt";
	assert_zip(parts, 16, "1/1");
	parts[3].name = "../first.txt";
	assert_zip(parts, 16, "it is a ZIP archive that cannot be read");

	/* The bound of entries is compared with the directory's total before a
	 * name is read: 17 entries that are all one name, which a directory read
	 * would call broken, are still "more than 16 files". */
	for (i = 0; i < 17; i++) {
		parts[i].name = "list.txt";
		parts[i].data = text;
		parts[i].length = strlen(text);
	}
	assert_zip(parts, 17, "it is a ZIP archive of more than 16 files");
	assert_zip(parts, 16, "it is a ZIP archive that cannot be read");
	/* A text of no bytes in a ZIP is no answer, as it is none outside one. */
	parts[0].name = "list.txt";
	parts[0].data = "";
	parts[0].length = 0;
	assert_zip(parts, 1, "its text is empty");
	parts[0].data = "\n";
	parts[0].length = 1;
	assert_zip(parts, 1, "1/0");

	/* 4 MiB as received, 16 MiB inflated, whatever the directory says. */
	memset(big, 'x', AXIS_BOOKS_IRC_LIST_MAX_BYTES + 1);
	assert_list((const guint8 *)big, AXIS_BOOKS_IRC_LIST_MAX_BYTES, "1/0");
	assert_list((const guint8 *)big, AXIS_BOOKS_IRC_LIST_MAX_BYTES + 1, "it is larger than 4 MiB");
	memset(huge, 'x', AXIS_BOOKS_IRC_LIST_MAX_TEXT + 1);
	parts[0].name = "list.txt";
	parts[0].data = huge;
	parts[0].length = AXIS_BOOKS_IRC_LIST_MAX_TEXT;
	assert_zip(parts, 1, "1/0");
	parts[0].length = AXIS_BOOKS_IRC_LIST_MAX_TEXT + 1;
	assert_zip(parts, 1, "its text is larger than 16 MiB");
	parts[0].states = 100;
	assert_zip(parts, 1, "the text in its ZIP archive cannot be read");
	parts[0].states = AXIS_BOOKS_IRC_LIST_MAX_TEXT;
	assert_zip(parts, 1, "the text in its ZIP archive cannot be read");

	/* 20,000 lines are read, of which the first 2,000 are kept. */
	{
		g_autofree gchar *most = lines_of(AXIS_BOOKS_IRC_LIST_MAX_LINES, FALSE);
		g_autofree gchar *over = g_strconcat(most, "!ShelfBot Saltmere.epub\n", NULL);
		g_autofree gchar *kept = lines_of(AXIS_BOOKS_IRC_LIST_MAX_KEPT, TRUE);
		g_autofree gchar *more = lines_of(AXIS_BOOKS_IRC_LIST_MAX_KEPT + 1, TRUE);
		g_auto(AxisBooksIrcList) list = { NULL, 0, FALSE, 0 };

		assert_list((const guint8 *)most, strlen(most), "20000/0");
		assert_list((const guint8 *)over, strlen(over), "20000+/0");
		assert_list((const guint8 *)kept, strlen(kept), "2000/2000");
		assert_list((const guint8 *)more, strlen(more), "2001/2000");
		g_assert_true(axis_books_irc_list_read((const guint8 *)more, strlen(more), &list, NULL));
		g_assert_true(g_str_has_prefix(list.lines, "!ShelfBot Saltmere 0.epub\n!ShelfBot Saltmere 1.epub\n"));
		g_assert_true(g_str_has_suffix(list.lines, "!ShelfBot Saltmere 1999.epub\n"));
	}
	/* And 512 KiB of them at most: whole lines. */
	{
		g_autofree gchar *fill = g_strnfill(300, 'a');
		GString *wide = g_string_new(NULL);
		g_auto(AxisBooksIrcList) list = { NULL, 0, FALSE, 0 };

		for (i = 0; i < 1900; i++)
			g_string_append_printf(wide, "!ShelfBot %s%04u.epub\n", fill, i);	/* 320 bytes each */
		g_assert_true(axis_books_irc_list_read((const guint8 *)wide->str, wide->len, &list, NULL));
		g_assert_cmpuint(list.n_lines, ==, 1900);
		g_assert_cmpuint(list.n_kept, ==, AXIS_BOOKS_IRC_LIST_MAX_STORED / 320);
		g_assert_cmpuint(strlen(list.lines), ==, list.n_kept * 320);
		g_string_free(wide, TRUE);
	}

	/* No list at all. */
	assert_list(NULL, 0, "it is empty");
	assert_list((const guint8 *)"", 0, "it is empty");
	assert_list((const guint8 *)"PK\005\006", 4, "it is a ZIP archive that cannot be read");
	assert_list((const guint8 *)"\n", 1, "1/0");
}

/* Spec: a list that is a ZIP of 10,000 names of one hash is refused at once,
 * before its names are worked through ("Aa" and "B@" have one hash, so
 * the names of 14 such pairs have one, 16,384 of them) */
static void
test_list_colliding_names(void)
{
	static const guint n = AXIS_BOOK_FILE_MAX_ENTRIES;
	ZipPart *parts = g_new0(ZipPart, n);
	g_autofree gchar *head = g_strnfill(100, 'x');
	gchar **names = g_new0(gchar *, n);
	gint64 start;
	guint i;
	guint bit;

	for (i = 0; i < n; i++) {
		GString *name = g_string_new(head);

		for (bit = 0; bit < 14; bit++)
			g_string_append(name, (i >> bit) & 1 ? "B@" : "Aa");
		names[i] = g_string_free(name, FALSE);
		parts[i].name = names[i];
		parts[i].data = "";
	}
	{
		g_autoptr(GByteArray) zip = zip_of(parts, n);

		g_assert_cmpuint(zip->len, <, AXIS_BOOKS_IRC_LIST_MAX_BYTES);
		g_assert_cmpuint(zip->len, >, 2 * 1024 * 1024);
		start = g_get_monotonic_time();
		assert_list(zip->data, zip->len, "it is a ZIP archive of more than 16 files");
		/* (A directory that was read first took 10 seconds with a table of
		 * hashes: 2 are allowed for a slow machine.) */
		g_assert_cmpint(g_get_monotonic_time() - start, <, 2 * G_USEC_PER_SEC);
	}
	for (i = 0; i < n; i++)
		g_free(names[i]);
	g_free(names);
	g_free(parts);
}

/* Spec: a name as the line writes it, for the words of a bot's notice that
 * quotes the file */
static void
test_list_listed(void)
{
	static const gchar line[] = "!ShelfBot Ann Example - Sorry_ A Saltmere Story.epub  ::INFO:: 1.3MB";
	g_autoptr(AxisBooksIrcFile) file = axis_books_irc_file_new(line, strlen(line));

	g_assert_nonnull(file);
	g_assert_cmpstr(file->name, ==, "Ann Example - Sorry: A Saltmere Story");
	g_assert_cmpstr(file->listed, ==, "Ann Example - Sorry_ A Saltmere Story");
	g_assert_nonnull(strstr(line, file->listed));
	g_assert_cmpstr(file->listed, !=, file->name);
	{
		g_autofree gchar *key = axis_books_irc_key(file->listed, -1);

		g_assert_cmpstr(key, ==, file->key);
	}
}

/* The seeds of the list's fuzz target are what their names say. */
static void
test_list_seeds(void)
{
	static const struct
	{
		const gchar *name;
		const gchar *want;
	} seeds[] = {
		{ "text-every-form", "14/12" }, { "text-dropped", "14/0" }, { "text-350-bytes", "1/1" },
		{ "text-nine-bots", "9/9" }, { "text-2001-kept", "2001/2000" }, { "text-no-end", "1/1" },
		{ "zip-deflated", "14/12" }, { "zip-stored", "14/12" }, { "zip-second-is-text", "14/12" },
		{ "zip-16-entries", "14/12" }, { "zip-17-entries", "it is a ZIP archive of more than 16 files" },
		{ "zip-no-text", "it is a ZIP archive without a text file" },
		{ "zip-dotdot", "it is a ZIP archive that cannot be read" }, { "zip-20001-lines", "20000+/0" },
		{ "zip-past-16-mib", "its text is larger than 16 MiB" },
		{ "zip-lying", "the text in its ZIP archive cannot be read" },
		{ "zip-cut-short", "it is a ZIP archive that cannot be read" },
		{ "zip-empty", "it is a ZIP archive that cannot be read" }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(seeds); i++) {
		g_autofree gchar *path = g_build_filename("tests/fuzz/corpus/fuzz-irc-list", seeds[i].name, NULL);
		g_autofree gchar *bytes = NULL;
		g_autoptr(GError) error = NULL;
		gsize length = 0;

		g_assert_true(g_file_get_contents(path, &bytes, &length, &error));
		g_assert_no_error(error);
		assert_list((const guint8 *)bytes, length, seeds[i].want);
	}
}

/* The lines kept are the ones that came, without the white space at their
 * end, whatever else the list holds. */
static void
test_list_as_it_came(void)
{
	static const gchar text[] = "\xef\xbb\xbf" "Results\n!ShelfBot  " EXAMPLE "_ A Novel.epub  ::INFO:: 1.3MB  \r\n"
		"!CopperBot 0123456789ab | " EXAMPLE ".epub ::INFO:: 1.32MB\n";
	g_auto(AxisBooksIrcList) list = { NULL, 0, FALSE, 0 };

	g_assert_true(axis_books_irc_list_read((const guint8 *)text, strlen(text), &list, NULL));
	g_assert_cmpstr(list.lines, ==, "!ShelfBot  " EXAMPLE "_ A Novel.epub  ::INFO:: 1.3MB\n"
		"!CopperBot 0123456789ab | " EXAMPLE ".epub ::INFO:: 1.32MB\n");
	g_assert_cmpuint(list.n_kept, ==, 2);
	axis_books_irc_list_clear(&list);
	g_assert_null(list.lines);
}

/* ── Releases ───────────────────────────────────────────────────── */

static void
test_key(void)
{
	static const struct
	{
		const gchar *text;
		const gchar *key;
	} keys[] = {
		{ EXAMPLE, "annexamplethesaltmereledger" },
		{ "Ann_Example_-_The_Saltmere_Ledger", "annexamplethesaltmereledger" },
		/* An accented letter is left out, and not changed to a letter: a bot
		 * that writes "_" for it gives the same key. */
		{ "Caf\xc3\xa9 No\xc3\xabl", "cafnol" }, { "Caf_ No_l", "cafnol" }, { "\xd0\x9a\xd0\xbd 2", "2" },
		{ "Cafe Noel", "cafenoel" }, { "caf\xe9", "caf" }, { "", "" }, { "!?", "" }, { "A1z", "a1z" }
	};
	gchar *key;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(keys); i++) {
		key = axis_books_irc_key(keys[i].text, -1);
		g_assert_cmpstr(key, ==, keys[i].key);
		g_free(key);
	}
	key = axis_books_irc_key("abcdef", 3);
	g_assert_cmpstr(key, ==, "abc");
	g_free(key);
	key = axis_books_irc_key(NULL, -1);
	g_assert_cmpstr(key, ==, "");
	g_free(key);
}

static const AxisBooksIrcFile *
file_at(
	const AxisBooksIrcRelease *release,
	guint                      index
){
	g_assert_cmpuint(index, <, release->files->len);
	return g_ptr_array_index(release->files, index);
}

/* Spec: Several bots with one file are one release, a bot is in it once, and
 * its name and key are the same from another list */
static void
test_list_releases(void)
{
	static const gchar lines[] =
		"!LanternServ " EXAMPLE "_ A Novel.epub\n"
		"!ShelfBot " EXAMPLE "- A Novel.epub  ::INFO:: 1.3MB\n"
		"!CopperBot 0123456789ab | " EXAMPLE " - A Novel.epub ::INFO:: 1.32MB\n"
		"!shelfbot %0123456789AB% " EXAMPLE " A Novel.epub ::INFO:: 9MB\n"	/* ShelfBot again */
		"!ShelfBot " EXAMPLE " A Novel.mobi  ::INFO:: 2.6MB\n"
		"!ShelfBot " EXAMPLE " A Novel (Retail).epub\n";
	g_autoptr(GPtrArray) releases = axis_books_irc_releases_new(lines);
	g_autoptr(GPtrArray) again = NULL;
	g_autoptr(GPtrArray) none = NULL;
	const AxisBooksIrcRelease *first;
	const AxisBooksIrcRelease *other;
	const AxisBooksIrcRelease *retail;

	g_assert_cmpuint(releases->len, ==, 3);
	first = g_ptr_array_index(releases, 0);
	g_assert_cmpuint(first->files->len, ==, 3);
	g_assert_cmpstr(file_at(first, 0)->bot, ==, "LanternServ");
	g_assert_cmpstr(file_at(first, 1)->bot, ==, "ShelfBot");
	g_assert_cmpstr(file_at(first, 1)->line, ==, "!ShelfBot " EXAMPLE "- A Novel.epub  ::INFO:: 1.3MB");
	g_assert_cmpstr(file_at(first, 2)->bot, ==, "CopperBot");
	/* The first size that one of them states, not the ninth megabyte. */
	g_assert_cmpint(first->size, ==, 1363148);
	g_assert_cmpint(first->format, ==, AXIS_BOOK_FORMAT_EPUB);
	g_assert_cmpstr(first->title, ==, "The Saltmere Ledger: A Novel");
	g_assert_cmpstr(first->authors, ==, "Ann Example");
	g_assert_true(g_str_has_prefix(first->file_key, "id:"));
	g_assert_cmpuint(strlen(first->file_key), ==, 3 + 64);
	{
		g_autofree gchar *want = g_strdup_printf(EXAMPLE ": A Novel (epub) [irc %.8s]", first->file_key + 3);

		g_assert_cmpstr(first->name, ==, want);
	}
	other = g_ptr_array_index(releases, 1);
	g_assert_cmpint(other->format, ==, AXIS_BOOK_FORMAT_MOBI);
	g_assert_cmpstr(other->file_key, !=, first->file_key);
	retail = g_ptr_array_index(releases, 2);
	g_assert_cmpstr(retail->file_key, !=, first->file_key);
	g_assert_cmpstr(retail->title, ==, "The Saltmere Ledger A Novel");

	/* From another list, of other bots. */
	again = axis_books_irc_releases_new("!GateServ Something Else.epub\n!MillBot " EXAMPLE "- A Novel.epub ::INFO:: 5KB\n");
	g_assert_cmpuint(again->len, ==, 2);
	other = g_ptr_array_index(again, 1);
	g_assert_cmpstr(other->name, ==, first->name);
	g_assert_cmpstr(other->file_key, ==, first->file_key);
	g_assert_cmpint(other->size, ==, 5120);
	none = axis_books_irc_releases_new(NULL);
	g_assert_cmpuint(none->len, ==, 0);
}

/* The bounds of releases: eight bots, 500 releases, 300 characters with the
 * tail of the name kept; and letters with accents. */
static void
test_list_releases_bounds(void)
{
	GString *lines = g_string_new(NULL);
	g_autoptr(GPtrArray) bots = NULL;
	g_autoptr(GPtrArray) many = NULL;
	g_autoptr(GPtrArray) wide = NULL;
	g_autoptr(GPtrArray) accents = NULL;
	const AxisBooksIrcRelease *release;
	guint i;

	for (i = 0; i < AXIS_BOOKS_IRC_MAX_BOTS + 1; i++)
		g_string_append_printf(lines, "!Bot%u " EXAMPLE ".epub%s\n", i, i < 8 ? "" : " ::INFO:: 1MB");
	bots = axis_books_irc_releases_new(lines->str);
	g_assert_cmpuint(bots->len, ==, 1);
	release = g_ptr_array_index(bots, 0);
	g_assert_cmpuint(release->files->len, ==, AXIS_BOOKS_IRC_MAX_BOTS);
	g_assert_cmpstr(file_at(release, 7)->bot, ==, "Bot7");
	g_assert_cmpint(release->size, ==, 0);

	g_string_truncate(lines, 0);
	for (i = 0; i < AXIS_BOOKS_IRC_MAX_RELEASES + 1; i++)
		g_string_append_printf(lines, "!ShelfBot Saltmere %u.epub\n", i);
	g_string_append(lines, "!CopperBot Saltmere 0.epub\n");	/* joins the first all the same */
	many = axis_books_irc_releases_new(lines->str);
	g_assert_cmpuint(many->len, ==, AXIS_BOOKS_IRC_MAX_RELEASES);
	g_assert_cmpuint(((const AxisBooksIrcRelease *)g_ptr_array_index(many, 0))->files->len, ==, 2);

	/* The longest line that is kept: no author part, and a title of more than
	 * 300 characters. */
	g_string_truncate(lines, 0);
	g_string_append(lines, "!ShelfBot ");
	while (lines->len < AXIS_BOOKS_IRC_LINE_MAX_BYTES - 5)
		g_string_append_c(lines, lines->len % 7 == 0 ? ' ' : 'a');
	g_string_append(lines, ".epub\n");
	wide = axis_books_irc_releases_new(lines->str);
	g_assert_cmpuint(wide->len, ==, 1);
	release = g_ptr_array_index(wide, 0);
	g_assert_cmpuint(strlen(release->name), <=, AXIS_BOOKS_IRC_NAME_MAX_CHARS);
	g_assert_cmpuint(strlen(release->name), >=, AXIS_BOOKS_IRC_NAME_MAX_CHARS - 1);
	{
		g_autofree gchar *tail = g_strdup_printf(" (epub) [irc %.8s]", release->file_key + 3);

		g_assert_true(g_str_has_suffix(release->name, tail));
	}
	g_assert_cmpuint(strlen(release->title), <=, AXIS_BOOKS_IRC_NAME_MAX_CHARS);
	g_assert_cmpuint(strlen(file_at(release, 0)->line), ==, AXIS_BOOKS_IRC_LINE_MAX_BYTES);
	g_string_free(lines, TRUE);

	/* More lines than are kept, or more bytes, are not read here either, even
	 * when it was not the reader of a list that made them: a line after the
	 * 2,000th, or after 512 KiB, makes no release. */
	{
		GString *count = g_string_new(NULL);
		GString *size = g_string_new(NULL);
		g_autofree gchar *fill = g_strnfill(300, 'a');
		g_autoptr(GPtrArray) by_count = NULL;
		g_autoptr(GPtrArray) by_size = NULL;

		for (i = 0; i < AXIS_BOOKS_IRC_LIST_MAX_KEPT; i++)
			g_string_append(count, "!ShelfBot Saltmere.epub\n");
		g_string_append(count, "!ShelfBot Another Saltmere.epub\n");
		by_count = axis_books_irc_releases_new(count->str);
		g_assert_cmpuint(by_count->len, ==, 1);
		for (i = 0; size->len <= AXIS_BOOKS_IRC_LIST_MAX_STORED; i++)
			g_string_append_printf(size, "!ShelfBot %s.epub\n", fill);
		g_string_append(size, "!ShelfBot Another Saltmere.epub\n");
		g_assert_cmpuint(i, <, AXIS_BOOKS_IRC_LIST_MAX_KEPT);
		by_size = axis_books_irc_releases_new(size->str);
		g_assert_cmpuint(by_size->len, ==, 1);
		g_string_free(count, TRUE);
		g_string_free(size, TRUE);
	}

	/* Letters with accents are left out of the key and not changed. */
	accents = axis_books_irc_releases_new("!ShelfBot Ann Example - Caf\xc3\xa9 Saltmere.epub\n"
		"!CopperBot Ann Example - Caf_ Saltmere.epub\n!GateServ Ann Example - Cafe Saltmere.epub\n");
	g_assert_cmpuint(accents->len, ==, 2);
	release = g_ptr_array_index(accents, 0);
	g_assert_cmpuint(release->files->len, ==, 2);
	g_assert_cmpstr(release->title, ==, "Caf\xc3\xa9 Saltmere");
}

/* ── Which offers are of what was asked for ─────────────────────── */

static AxisBooksIrcOfferVerdict
judge_file(
	const gchar *line,
	const gchar *args,
	gint64       max_bytes
){
	g_autoptr(AxisBooksIrcFile) file = axis_books_irc_file_new(line, strlen(line));
	g_autofree gchar *text = g_strdup_printf("\001DCC SEND %s\001", args);
	AxisIrcOffer offer;

	g_assert_nonnull(file);
	g_assert_true(axis_irc_offer_parse(text, &offer));
	return axis_books_irc_offer_of_file(&offer, file, max_bytes);
}

static AxisBooksIrcOfferVerdict
judge_list(
	const gchar *question,
	const gchar *args
){
	g_autofree gchar *key = axis_books_irc_key(question, -1);
	g_autofree gchar *text = g_strdup_printf("\001DCC SEND %s\001", args);
	AxisIrcOffer offer;

	g_assert_true(axis_irc_offer_parse(text, &offer));
	return axis_books_irc_offer_of_list(&offer, key);
}

#define MIB (G_GINT64_CONSTANT(1024) * 1024)

static void
test_offer_of_file(void)
{
	static const gchar sized[] = "!ShelfBot " EXAMPLE ".epub  ::INFO:: 1000KB";	/* 1,024,000 bytes */
	static const gchar bare[] = "!ShelfBot " EXAMPLE ".epub";
	static const gchar bracket[] = "!HarbourBot " LONG_ID " - " EXAMPLE ": A Novel [eng]  (EPUB) 5.1 MB";

	/* The name, with "_" for a space or not. */
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 5000 1023990", 50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_file(sized, "Ann_Example_-_The_Saltmere_Ledger.EPUB 16909060 5000 1023990", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_file(bracket, "Ann_Example_-_The_Saltmere_Ledger__A_Novel_[eng].epub 16909060 5000 5300000",
		50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_TAKE);
	/* Another name or another ending is another file, whatever else it says. */
	g_assert_cmpint(judge_file(sized, "Ann_Example_-_The_Copperfen_Gate.epub 16909060 5000 1023990", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_OTHER);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".mobi\" 16909060 5000 1023990", 50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_OTHER);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub.exe\" 16909060 5000 1023990", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_OTHER);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE "\" 16909060 5000 1023990", 50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_OTHER);
	g_assert_cmpint(judge_file(sized, "Ann_Example_-_The_Copperfen_Gate.epub 16909060 0 1023990", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_OTHER);
	/* The right name, and not an offer that Axis takes. */
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 0 1023990 7", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_OFFER);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 2001:db8::7 5000 1023990", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_OFFER);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 80 1023990", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_OFFER);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 5000", 50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_BAD_OFFER);
	/* Half of the size listed, and twice. */
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 5000 512000", 50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 5000 511999", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_SIZE);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 5000 2048000", 50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 5000 2048001", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_SIZE);
	/* A line without a size leaves the profile's bound. */
	g_assert_cmpint(judge_file(bare, "\"" EXAMPLE ".epub\" 16909060 5000 1", 50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_file(bare, "\"" EXAMPLE ".epub\" 16909060 5000 52428800", 50 * MIB), ==, AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_file(bare, "\"" EXAMPLE ".epub\" 16909060 5000 52428801", 50 * MIB), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_SIZE);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 5000 2000000", MIB), ==, AXIS_BOOKS_IRC_OFFER_BAD_SIZE);
	g_assert_cmpint(judge_file(sized, "\"" EXAMPLE ".epub\" 16909060 5000 9223372036854775807", G_MAXINT64), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_SIZE);
}

static void
test_offer_of_list(void)
{
	static const gchar question[] = "saltmere ledger example";

	g_assert_cmpint(judge_list(question, "SearchBot_results_for_saltmere_ledger_example.txt.zip 16909060 5000 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_list(question, "\"SearchBot_results_for_ Saltmere Ledger Example.zip\" 16909060 5000 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_list(question, "x_results_for_saltmere_ledger_example.TXT 16909060 5000 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_TAKE);
	/* An answer to another question, a part of this one, and no list. */
	g_assert_cmpint(judge_list(question, "SearchBot_results_for_copperfen_gate_example.txt.zip 16909060 5000 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_OTHER);
	g_assert_cmpint(judge_list(question, "SearchBot_results_for_saltmere_ledger.txt.zip 16909060 5000 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_OTHER);
	g_assert_cmpint(judge_list(question, "SearchBot_results_for_saltmere_ledger_example_2.txt.zip 16909060 5000 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_OTHER);
	g_assert_cmpint(judge_list(question, "saltmere_ledger_example.txt.zip 16909060 5000 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_OTHER);
	g_assert_cmpint(judge_list(question, "x_results_for_saltmere_ledger_example.rar 16909060 5000 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_OTHER);
	/* A question that tells nothing apart is answered by nothing. */
	g_assert_cmpint(judge_list("it", "x_results_for_it.txt 16909060 5000 9000"), ==, AXIS_BOOKS_IRC_OFFER_OTHER);
	/* 1 byte to 4 MiB, and the rules of every offer. */
	g_assert_cmpint(judge_list(question, "x_results_for_saltmere_ledger_example.zip 16909060 5000 4194304"), ==,
		AXIS_BOOKS_IRC_OFFER_TAKE);
	g_assert_cmpint(judge_list(question, "x_results_for_saltmere_ledger_example.zip 16909060 5000 4194305"), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_SIZE);
	g_assert_cmpint(judge_list(question, "x_results_for_saltmere_ledger_example.zip 16909060 5000 0"), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_OFFER);
	g_assert_cmpint(judge_list(question, "x_results_for_saltmere_ledger_example.zip 16909060 0 9000"), ==,
		AXIS_BOOKS_IRC_OFFER_BAD_OFFER);
}

/* ── Messages and names ─────────────────────────────────────────── */

static void
assert_plain(
	const gchar *text,
	const gchar *want
){
	g_autofree gchar *plain = axis_irc_text_plain(text);

	g_assert_cmpstr(plain, ==, want);
}

/* A message's words, without its colours and what is not seen. */
static void
test_text_plain(void)
{
	assert_plain(NULL, "");
	assert_plain("Your search was accepted", "Your search was accepted");
	assert_plain("\x03" "04Your \x02search\x02\x03 returned \x03" "12,01" "12\x0f matches", "Your search returned 12 matches");
	/* A colour takes two digits, a comma and two more, and no others. */
	assert_plain("\x03" "04123 \x03" "4,x \x03,5 \x03" "4,5678", "123 ,x ,5 78");
	assert_plain("\x04" "ff0000" "ab \x04" "00ff00,0000ff" "cd \x04zz", "ab cd zz");
	assert_plain("\x02\x0f\x11\x16\x1d\x1e\x1f\x03\x04", "");
	/* White space and other control characters are one space, at no end. */
	assert_plain(" \t a \xc2\xa0 b\x01" "c \xe2\x80\xa8 ", "a b c");
	/* What is not seen goes, and parts no word. */
	assert_plain("so\xe2\x80\x8brry \xe2\x80\xaeyrros\xe2\x80\xac", "sorry yrros");
	assert_plain("caf\xe9", "caf\xef\xbf\xbd");
}

/* What the names of a NAMES reply are: "nick" or "nick(mark)", a space after
 * each. */
static gchar *
names_of(const gchar *text)
{
	GString *out = g_string_new(NULL);
	gchar nick[AXIS_IRC_NICK_MAX + 1];
	gchar mark;

	while (axis_irc_name_next(&text, nick, &mark)) {
		if (mark != 0)
			g_string_append_printf(out, "%s(%c) ", nick, mark);
		else
			g_string_append_printf(out, "%s ", nick);
	}
	g_assert_cmpstr(text, ==, "");
	return g_string_free(out, FALSE);
}

static void
test_text_names(void)
{
	static const gchar *const lists[][2] = {
		{ "", "" },
		{ "saltmere_reader +ShelfBot +LanternServ @Keeper", "saltmere_reader ShelfBot(+) LanternServ(+) Keeper(@) " },
		{ "%Warden &Steward ~Founder !Owner ", "Warden(%) Steward(&) Founder(~) Owner(!) " },
		/* The highest of several, whatever their order. */
		{ "+@Keeper @+Keeper2 +%&Three", "Keeper(@) Keeper2(@) Three(&) " },
		{ "@Keeper!keeper@staff.example.org +ShelfBot!shelf@bots.example.org", "Keeper(@) ShelfBot(+) " },
		/* What is no nickname is passed over. */
		{ "@ + ++ +Shelf.Bot +caf\xe9 !!!  +Last", "Last(+) " },
		{ "+[a]\\`_^{|}-", "[a]\\`_^{|}-(+) " },
		{ "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa +aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa(+) " }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(lists); i++) {
		g_autofree gchar *names = names_of(lists[i][0]);

		g_assert_cmpstr(names, ==, lists[i][1]);
	}
}

/* ── The question, and what a bot says ──────────────────────────── */

static void
assert_question(
	const gchar *title,
	const gchar *family,
	const gchar *want
){
	g_autofree gchar *question = axis_books_irc_question_new(title, family);

	g_assert_cmpstr(question, ==, want);
}

/* Spec: the question and its key: the title without its subtitle and the
 * family name, of letters, digits, spaces and apostrophes. */
static void
test_words_question(void)
{
	g_autofree gchar *longest = NULL;
	g_autofree gchar *title = g_strnfill(400, 'x');
	g_autoptr(GString) words = g_string_new(NULL);
	guint i;

	assert_question("The Saltmere Ledger", "Example", "The Saltmere Ledger Example");
	assert_question("Saltmere: Ashes", "Example", "Saltmere Example");
	assert_question("Saltmere: Embers", "Example", "Saltmere Example");
	assert_question("Keeper's \"Copper\" Gate (2nd ed.)", "O'Example", "Keeper's Copper Gate 2nd ed O'Example");
	/* A typographic apostrophe is one; one at a word's edge is none. */
	assert_question("The Keeper\xe2\x80\x99s \xe2\x80\x99Tis' Gate", "Example", "The Keeper's Tis Gate Example");
	assert_question("Caf\xc3\xa9 Saltmere", "\xc3\x89xample", "Caf\xc3\xa9 Saltmere \xc3\x89xample");
	assert_question("Caf" "e\xcc\x81" " Saltmere", "Example-Sample", "Caf\xc3\xa9 Saltmere Example Sample");
	/* Nothing that is a command, a line's end or a mark is left. */
	assert_question("Ledger\r\nQUIT :bye", "@Example\x01", "Ledger QUIT Example");
	/* Without an author, two words; and a key that tells something apart. */
	assert_question("Copper Lanterns", NULL, "Copper Lanterns");
	assert_question("Embers", NULL, NULL);
	assert_question("Embers: A Novel", "", NULL);
	assert_question("It", "\xc3\x89\xc3\xa9", NULL);
	assert_question("...", "Example", NULL);
	assert_question(NULL, "Example", NULL);
	/* 100 bytes: the title loses words, and never the family name. */
	for (i = 0; i < 30; i++)
		g_string_append(words, "ledger ");
	longest = axis_books_irc_question_new(words->str, "Example");
	g_assert_cmpuint(strlen(longest), <=, 100);
	g_assert_cmpuint(strlen(longest), >, 90);
	g_assert_true(g_str_has_suffix(longest, " ledger Example"));
	assert_question(title, "Example", NULL);
	assert_question("Ledger", title, NULL);
}

/* Spec: The words of the bots, without the question that they quote. */
static void
test_words_search(void)
{
	static const struct
	{
		const gchar      *question;
		const gchar      *said;
		AxisBooksIrcSaid  means;
	} notices[] = {
		{ "The Saltmere Ledger Example", "Your search for \"The Saltmere Ledger Example\" has been accepted. Searching...",
		  AXIS_BOOKS_IRC_SAID_HEARD },
		{ "The Saltmere Ledger Example", "Your search for \"@search the saltmere ledger example\" returned 12 matches",
		  AXIS_BOOKS_IRC_SAID_HEARD },
		{ "The Saltmere Ledger Example", "Your search for \"The_Saltmere_Ledger_Example\" returned 0 matches",
		  AXIS_BOOKS_IRC_SAID_NOTHING },
		{ "The Saltmere Ledger Example", "Your search returned 03 matches", AXIS_BOOKS_IRC_SAID_HEARD },
		{ "The Saltmere Ledger Example", "SORRY, nothing was found.", AXIS_BOOKS_IRC_SAID_NOTHING },
		{ "The Saltmere Ledger Example", "No matching files.", AXIS_BOOKS_IRC_SAID_NOTHING },
		{ "The Saltmere Ledger Example", "No results for the saltmere ledger example", AXIS_BOOKS_IRC_SAID_NOTHING },
		{ "The Saltmere Ledger Example", "Search denied: take your earlier list first", AXIS_BOOKS_IRC_SAID_NOT_NOW },
		/* Not searched at all, whatever else it says. */
		{ "The Saltmere Ledger Example", "Sorry, too many searches", AXIS_BOOKS_IRC_SAID_NOT_NOW },
		/* The question's own words are none of the bot's. */
		{ "Sorry We're Closed Sample", "Your search for \"Sorry We're Closed Sample\" has been accepted",
		  AXIS_BOOKS_IRC_SAID_HEARD },
		{ "Too Many Lanterns Sample", "Your search for Too Many Lanterns Sample has been accepted", AXIS_BOOKS_IRC_SAID_HEARD },
		{ "Access Denied Sample", "Accepted: 'access denied sample'", AXIS_BOOKS_IRC_SAID_HEARD },
		{ "Access Denied Sample", "Your search for \"Access Denied Sample\" is denied", AXIS_BOOKS_IRC_SAID_NOT_NOW },
		{ "Sorry We're Closed Sample", "Sorry, no match for sorry we're closed sample", AXIS_BOOKS_IRC_SAID_NOTHING },
		/* One that the bot cut short, where the word may be the title's. */
		{ "Too Many Lanterns Sample", "Accepted: Too Many Lant...", AXIS_BOOKS_IRC_SAID_HEARD },
		/* Accents that the bot does not have. */
		{ "Caf\xc3\xa9 Sorry \xc3\x89xample", "Your search for \"Caf_ Sorry _xample\" has been accepted", AXIS_BOOKS_IRC_SAID_HEARD },
		/* Another question: a late answer to an earlier one. */
		{ "The Saltmere Ledger Example", "Sorry, your search for \"Copper Lanterns Sample\" returned 0 matches",
		  AXIS_BOOKS_IRC_SAID_OTHER },
		{ "The Saltmere Ledger Example", "Sorry, no match for 'The Saltmere Ledger'", AXIS_BOOKS_IRC_SAID_OTHER },
		{ "The Saltmere Ledger Example", "Sorry: \xe2\x80\x9c" "Copper Lanterns\xe2\x80\x9d", AXIS_BOOKS_IRC_SAID_OTHER },
		{ "Search For", "Sorry, your search for \"copper lanterns\" found nothing", AXIS_BOOKS_IRC_SAID_OTHER },
		/* An apostrophe quotes nothing, and neither do two marks around a number. */
		{ "The Saltmere Ledger Example", "Sorry, I can't find it, and don't ask", AXIS_BOOKS_IRC_SAID_NOTHING },
		{ "The Saltmere Ledger Example", "Sorry, \"0\" files", AXIS_BOOKS_IRC_SAID_NOTHING },
		{ "The Saltmere Ledger Example", "", AXIS_BOOKS_IRC_SAID_HEARD }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(notices); i++) {
		g_test_message("%s", notices[i].said);
		g_assert_cmpint(axis_books_irc_said_of_search(notices[i].said, "search", notices[i].question), ==, notices[i].means);
	}
}

static void
test_words_file(void)
{
	static const struct
	{
		const gchar      *line;
		const gchar      *said;
		AxisBooksIrcSaid  means;
	} notices[] = {
		{ "!ShelfBot Ann Example - The Saltmere Ledger.epub", "You are number 2 in the queue.", AXIS_BOOKS_IRC_SAID_HEARD },
		{ "!ShelfBot Ann Example - The Saltmere Ledger.epub", "Sorry, I do not have that file", AXIS_BOOKS_IRC_SAID_REFUSED },
		{ "!ShelfBot Ann Example - The Saltmere Ledger.epub", "Access DENIED", AXIS_BOOKS_IRC_SAID_REFUSED },
		{ "!ShelfBot Ann Example - The Saltmere Ledger.epub", "I am full, try  another server", AXIS_BOOKS_IRC_SAID_REFUSED },
		/* As the line writes the name, its colon as it is. */
		{ "!ShelfBot Ann Example - Sorry_ Denied.epub", "Sending Ann Example - Sorry_ Denied.epub", AXIS_BOOKS_IRC_SAID_HEARD },
		{ "!ShelfBot Ann Example - Sorry_ Denied.epub", "Sending Ann_Example_-_Sorry__Denied.epub", AXIS_BOOKS_IRC_SAID_HEARD },
		{ "!ShelfBot Sorry.epub", "Sorry, I do not have Sorry.epub", AXIS_BOOKS_IRC_SAID_REFUSED },
		{ "!ShelfBot Sorry.epub", "Sorry.epub is coming", AXIS_BOOKS_IRC_SAID_HEARD }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(notices); i++) {
		g_autoptr(AxisBooksIrcFile) file = axis_books_irc_file_new(notices[i].line, strlen(notices[i].line));

		g_test_message("%s", notices[i].said);
		g_assert_nonnull(file);
		g_assert_cmpint(axis_books_irc_said_of_file(notices[i].said, file), ==, notices[i].means);
	}
}

/* What a server says as it closes the connection: the words of a kill or a ban,
 * each on its own, and nothing else. */
static void
test_words_put_out(void)
{
	static const gchar *const put_out[] = {
		"Closing Link: reader[home.example.net] (Killed (Warden (no bots please)))", "Closing Link: reader (KILLED)",
		"Closing Link: reader[home.example.net] (G-lined: programs are not allowed)", "(k-lined)", "Z-Lined", "K:Lined", "Q-line",
		"K-line active", "gline", "ZLINE: x", "klined", "glined", "User has been banned from the Example network",
		"You are BANNED.", "[AKILL ID:1234] no scripts", "autokilled", "Local kill by Warden (no bots)", "Ban evasion", "banned"
	};
	static const gchar *const lost[] = {
		"", "Closing Link: reader[home.example.net] (Ping timeout: 240 seconds)", "Closing Link: (Connection reset by peer)",
		"Closing Link: the_banned_reader[home.example.net] (Quit: Axis)", "Closing Link: killed_it[home.example.net] (Excess Flood)",
		"Closing Link: skilled[home.example.net] (Max SendQ exceeded)", "Too many connections from your address", "Throttled: try later",
		"Registration timed out", "The server is on line 3", "urban turban, banner", "line", "k-linear", "outlined", "ak-lined9", "-lined",
		"k--line", "Bann\xc3\xa9", "\xc3\xa9" "ban"
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(put_out); i++) {
		if (!axis_books_irc_says_put_out(put_out[i]))
			g_error("\"%s\" is not read as a kill or a ban", put_out[i]);
	}
	for (i = 0; i < G_N_ELEMENTS(lost); i++) {
		if (axis_books_irc_says_put_out(lost[i]))
			g_error("\"%s\" is read as a kill or a ban", lost[i]);
	}
}

/* What is kept of what a server or an operator said (add-books-module, task
 * 12.2.2): Axis's nicknames, the name after "Closing Link:" and the address
 * that the network saw are not; and what a person who is not an
 * administrator is told is Axis's own sentence alone. */
static void
test_words_kept(void)
{
	static const gchar *const nicks[] = { "saltmere_reader_1", "saltmere_reader", NULL };
	static const struct
	{
		const gchar *said;
		const gchar *kept;
	} words[] = {
		{ "Closing Link: saltmere_reader_1[~axis@198.51.100.23] (G-lined: no bots)", "Closing Link: Axis (G-lined: no bots)" },
		{ "Closing Link: c-198-51-100-23.example.net (Excess Flood)", "Closing Link: Axis (Excess Flood)" },
		{ "Closing link: 198.51.100.23", "Closing link: Axis" },
		{ "Closing link: (axis@198.51.100.23) [no bots]", "Closing link: *** [no bots]" },
		{ "Closing Link: too many connections from your address", "Closing Link: too many connections from your address" },
		{ "SALTMERE_READER is a bot, from 198.51.100.23 and 2001:db8::23.", "Axis is a bot, from *** and ***." },
		{ "banned *!*@198.51.100.23 until 12:30:45 by Warden", "banned *** until 12:30:45 by Warden" },
		{ "ip=198.51.100.23, v6 2001:0db8:0000:0000:0000:ff00:0042:8329 end", "ip=***, v6 *** end" },
		{ "Version 1.2.3 of the rules, and room 10.5", "Version 1.2.3 of the rules, and room 10.5" },
		{ "no scripts please", "no scripts please" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(words); i++) {
		g_autofree gchar *kept = axis_books_irc_words_kept(words[i].said, nicks);

		if (strcmp(kept, words[i].kept) != 0)
			g_error("\"%s\" is kept as \"%s\", not \"%s\"", words[i].said, kept, words[i].kept);
	}
	{
		static const gchar *const short_nick[] = { "ab", NULL };
		g_autofree gchar *none = axis_books_irc_words_kept("a short nick ab, and abc", short_nick);
		g_autofree gchar *put_out = axis_books_irc_refusal_plain("The network put Axis out: \"Closing Link: Axis (G-lined)\".");
		g_autofree gchar *own = axis_books_irc_refusal_plain("Axis was taken out of the channel #shelf.");

		g_assert_cmpstr(none, ==, "a short nick Axis, and abc");
		g_assert_cmpstr(put_out, ==, "The network put Axis out.");
		g_assert_cmpstr(own, ==, "Axis was taken out of the channel #shelf.");
		g_assert_null(axis_books_irc_refusal_plain(NULL));
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/irc/line/stream", test_line_stream);
	g_test_add_func("/irc/line/forms", test_line_forms);
	g_test_add_func("/irc/line/bounds", test_line_bounds);
	g_test_add_func("/irc/line/write", test_line_write);
	g_test_add_func("/irc/line/ctcp", test_ctcp);
	g_test_add_func("/irc/line/ctcp-asks", test_ctcp_asks);
	g_test_add_func("/irc/offer/names", test_offer_names);
	g_test_add_func("/irc/offer/address", test_offer_address);
	g_test_add_func("/irc/offer/port", test_offer_port);
	g_test_add_func("/irc/offer/size", test_offer_size);
	g_test_add_func("/irc/offer/none", test_offer_none);
	g_test_add_func("/irc/offer/of-file", test_offer_of_file);
	g_test_add_func("/irc/offer/of-list", test_offer_of_list);
	g_test_add_func("/irc/list/lines", test_list_lines);
	g_test_add_func("/irc/list/dropped", test_list_dropped);
	g_test_add_func("/irc/list/bounds", test_list_bounds);
	g_test_add_func("/irc/list/colliding-names", test_list_colliding_names);
	g_test_add_func("/irc/list/listed", test_list_listed);
	g_test_add_func("/irc/list/seeds", test_list_seeds);
	g_test_add_func("/irc/list/as-it-came", test_list_as_it_came);
	g_test_add_func("/irc/list/key", test_key);
	g_test_add_func("/irc/list/releases", test_list_releases);
	g_test_add_func("/irc/list/releases-bounds", test_list_releases_bounds);
	g_test_add_func("/irc/text/plain", test_text_plain);
	g_test_add_func("/irc/text/names", test_text_names);
	g_test_add_func("/irc/words/question", test_words_question);
	g_test_add_func("/irc/words/search", test_words_search);
	g_test_add_func("/irc/words/file", test_words_file);
	g_test_add_func("/irc/words/put-out", test_words_put_out);
	g_test_add_func("/irc/words/kept", test_words_kept);

	return g_test_run();
}
