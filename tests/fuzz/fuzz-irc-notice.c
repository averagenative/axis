/*
 * fuzz-irc-notice.c - libFuzzer target for the question that Axis puts to an
 * IRC search bot, and for what a bot's notice means
 * (modules/books/axis-books-irc-words.h)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The input is four parts with a line feed between: a book's title, its
 * author's family name, a line of a list, and what a bot says.  Whatever they
 * are, the code returns without crashing or reading outside them, and:
 *
 *  - a question is what book_irc_search takes: 3 to 100 bytes of letters,
 *    digits, single spaces and apostrophes, with a key of 3 to 100
 *    characters, and it can be written as a message;
 *  - a notice that only repeats the question, or the file's name, says
 *    nothing of it, whatever word is in the title or in the name;
 *  - one that says that nothing was found, or that the bot refuses, is read as
 *    that, whatever is in the title or in the name;
 *  - one that says it of another question is not of the one in hand;
 *  - the words with which a server closes the connection are those of a kill
 *    when it says "Killed", whatever is around it;
 *  - what is kept of the words (axis_books_irc_words_kept(), with the line of
 *    the list as Axis's nickname) has no "@" and is UTF-8 when they are, and
 *    Axis's own sentence of a stop (axis_books_irc_refusal_plain()) holds none
 *    of what was quoted after it (add-books-module, task 12.2.2);
 *  - and of what is kept, no word is an IPv4 address that was a word of its
 *    own in what was said, and none is Axis's nickname in any case, for a
 *    nickname of three letters, digits, "_" or "-" or more that is not part
 *    of "Axis" itself, in words of UTF-8 with no bracket (a bracket with a "@"
 *    in it is left out, which may join what was around it).
 *
 * Seeds (tests/fuzz/corpus/fuzz-irc-notice): every form of notice that
 * design.md, section 5b, names, for books whose titles have the bots' words.
 */

#include <glib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "irc/axis-irc-text.h"
#include "modules/books/axis-books-irc-words.h"

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define FAIL(why) do { fprintf(stderr, "fuzz-irc-notice: %s\n", why); abort(); } while (0)

static void
check_question(const gchar *question)
{
	static const gchar *const channel[] = { "#shelf", NULL };
	g_autofree gchar *key = axis_books_irc_key(question, -1);
	g_autofree gchar *text = g_strconcat("@search ", question, NULL);
	g_autofree gchar *line = axis_irc_line_new("PRIVMSG", channel, text);
	gunichar before = ' ';
	const gchar *p;

	if (!g_utf8_validate(question, -1, NULL))
		FAIL("a question that is no UTF-8");
	if (strlen(question) < 3 || strlen(question) > AXIS_BOOKS_IRC_QUESTION_MAX_BYTES)
		FAIL("a question out of its bounds");
	if (strlen(key) < AXIS_BOOKS_IRC_KEY_MIN || strlen(key) > 100)
		FAIL("a question whose key is out of its bounds");
	for (p = question; *p != '\0'; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);

		if (c != ' ' && c != '\'' && !g_unichar_isalnum(c) && !g_unichar_ismark(c))
			FAIL("a question with a character that is none of it");
		if (c == ' ' && before == ' ')
			FAIL("a question with a space too many");
		before = c;
	}
	if (before == ' ')
		FAIL("a question that ends with a space");
	if (line == NULL)
		FAIL("a question that cannot be sent");
}

static void
expect(
	const gchar      *format,
	const gchar      *name,
	const gchar      *question,
	AxisBooksIrcSaid  said
){
	g_auto(GStrv) parts = g_strsplit(format, "%s", 2);
	g_autofree gchar *whole = g_strconcat(parts[0], name, parts[1], NULL);
	g_autofree gchar *text = axis_irc_text_plain(whole);

	if (axis_books_irc_said_of_search(text, "search", question) != said) {
		fprintf(stderr, "of \"%s\": %s\n", question, text);
		FAIL("a notice of a search is read as something else");
	}
}

static void
check_search(
	const gchar *question,
	const gchar *notice
){
	g_autofree gchar *other = g_strconcat(question, " zz9", NULL);
	AxisBooksIrcSaid said = axis_books_irc_said_of_search(notice, "search", question);

	if ((guint)said > AXIS_BOOKS_IRC_SAID_NOT_NOW)
		FAIL("a search bot refuses no file");
	expect("Your search for \"%s\" has been accepted. Searching...", question, question, AXIS_BOOKS_IRC_SAID_HEARD);
	expect("Your search for \"@search %s\" returned 12 matches", question, question, AXIS_BOOKS_IRC_SAID_HEARD);
	expect("Your search for \"%s\" returned 0 matches", question, question, AXIS_BOOKS_IRC_SAID_NOTHING);
	expect("Sorry, your search for \"%s\" found nothing", question, question, AXIS_BOOKS_IRC_SAID_NOTHING);
	expect("Search denied: \"%s\". You have a list to collect", question, question, AXIS_BOOKS_IRC_SAID_NOT_NOW);
	expect("Sorry, your search for \"%s\" returned 0 matches", other, question, AXIS_BOOKS_IRC_SAID_OTHER);
}

static void
check_file(
	const AxisBooksIrcFile *file,
	const gchar            *notice
){
	g_autofree gchar *heard = g_strdup_printf("You are number 2 in the queue: %s.epub", file->listed);
	g_autofree gchar *refused = g_strdup_printf("Sorry, %s.epub is not here", file->listed);
	g_autofree gchar *heard_plain = axis_irc_text_plain(heard);
	g_autofree gchar *refused_plain = axis_irc_text_plain(refused);
	AxisBooksIrcSaid said = axis_books_irc_said_of_file(notice, file);

	if (said != AXIS_BOOKS_IRC_SAID_HEARD && said != AXIS_BOOKS_IRC_SAID_REFUSED)
		FAIL("a file bot says something else");
	if (axis_books_irc_said_of_file(heard_plain, file) != AXIS_BOOKS_IRC_SAID_HEARD)
		FAIL("a word of the file's name is read as the bot's");
	if (axis_books_irc_said_of_file(refused_plain, file) != AXIS_BOOKS_IRC_SAID_REFUSED)
		FAIL("a refusal is not read");
}

static void
check_put_out(const gchar *words)
{
	g_autofree gchar *killed = g_strdup_printf("%s (Killed (%s))", words, words);

	(void)axis_books_irc_says_put_out(words);
	if (!axis_books_irc_says_put_out(killed))
		FAIL("a kill is not read");
}

/* Whether @word (@n bytes) is four numbers of one to three digits with dots
 * between: an IPv4 address. */
static gboolean
ipv4_word(
	const gchar *word,
	gsize        n
){
	gsize i = 0;
	guint part;

	for (part = 0; part < 4; part++) {
		gsize digits = 0;

		while (i < n && g_ascii_isdigit(word[i]) && digits < 4) {
			i++;
			digits++;
		}
		if (digits == 0 || digits > 3)
			return FALSE;
		if (part < 3) {
			if (i >= n || word[i] != '.')
				return FALSE;
			i++;
		}
	}
	return i == n;
}

/* Whether @c is of a nickname's word (as the words kept tell one apart). */
static gboolean
nick_char(gchar c)
{
	return g_ascii_isalnum(c) || c == '_' || c == '-';
}

/* Whether @nick is one whose every place in the words is "Axis" in what is
 * kept, wherever it stands: three of a nickname's characters or more, and
 * not one that "Axis" holds or that holds "Axis" (which the words kept could
 * make of "Axis" again). */
static gboolean
nick_blanked(const gchar *nick)
{
	g_autofree gchar *lower = NULL;
	const gchar *p;

	if (nick == NULL || strlen(nick) < 3)
		return FALSE;
	for (p = nick; *p != '\0'; p++) {
		if (!nick_char(*p))
			return FALSE;
	}
	lower = g_ascii_strdown(nick, -1);
	return strstr("axis", lower) == NULL && strstr(lower, "axis") == NULL;
}

static void
check_kept(
	const gchar *words,
	const gchar *nick
){
	const gchar *nicks[2] = { nick, NULL };
	g_autofree gchar *kept = axis_books_irc_words_kept(words, nicks);
	g_autofree gchar *refusal = g_strdup_printf("The network put Axis out: \"%s\".", kept);
	g_autofree gchar *plain = axis_books_irc_refusal_plain(refusal);
	g_auto(GStrv) said = g_strsplit_set(words, " \t", -1);
	g_auto(GStrv) left = g_strsplit_set(kept, " \t", -1);
	gboolean utf8 = g_utf8_validate(words, -1, NULL);
	guint i;
	guint k;

	if (strchr(kept, '@') != NULL)
		FAIL("kept words with a \"@\"");
	if (utf8 && !g_utf8_validate(kept, -1, NULL))
		FAIL("kept words that are no UTF-8");
	if (plain == NULL || strcmp(plain, "The network put Axis out.") != 0)
		FAIL("Axis's own sentence with the network's words");
	/* An address that was a word of its own is one no more. */
	for (i = 0; said[i] != NULL; i++) {
		if (!ipv4_word(said[i], strlen(said[i])))
			continue;
		for (k = 0; left[k] != NULL; k++) {
			if (strcmp(left[k], said[i]) == 0)
				FAIL("an address kept in the words");
		}
	}
	/* Axis's nickname, in any case, is no word of what is kept. */
	if (utf8 && strchr(words, '[') == NULL && nick_blanked(nick)) {
		gsize n = strlen(nick);
		const gchar *p;

		for (p = kept; *p != '\0'; p++) {
			if ((p == kept || !nick_char(p[-1])) && g_ascii_strncasecmp(p, nick, n) == 0 && !nick_char(p[n]))
				FAIL("Axis's nickname kept in the words");
		}
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	g_autofree gchar *text = g_strndup((const gchar *)data, size);
	g_auto(GStrv) parts = g_strsplit(text, "\n", 4);
	guint n = g_strv_length(parts);
	g_autofree gchar *notice = axis_irc_text_plain(n > 3 ? parts[3] : text);
	g_autofree gchar *question = n > 1 ? axis_books_irc_question_new(parts[0], parts[1][0] != '\0' ? parts[1] : NULL) : NULL;
	g_autoptr(AxisBooksIrcFile) file = n > 2 ? axis_books_irc_file_new(parts[2], strlen(parts[2])) : NULL;

	if (question != NULL) {
		check_question(question);
		check_search(question, notice);
	}
	if (file != NULL)
		check_file(file, notice);
	check_put_out(notice);
	check_kept(notice, n > 2 ? parts[2] : NULL);
	return 0;
}
