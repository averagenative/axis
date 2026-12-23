/*
 * axis-books-irc-words.h - the question for an IRC search bot, and what a
 * bot's words mean
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, design.md, section 5b, "The pace" and "Words of the
 * bots".)  A bot tells in a notice what it does with a request, in words that
 * are no protocol, and it repeats the request in them: a book named "Denied" or
 * "Sorry" is in the notice that says that its search was accepted.  So the
 * question, or the file's name, is taken out before any word is looked for,
 * and a notice that quotes another question says nothing of the one in hand.
 *
 * What is read is a stranger's, cleaned by axis_irc_text_plain() first.  No
 * I/O, no state, and nothing is logged.  In the fuzz library
 * (tests/fuzz/fuzz-irc-notice.c).
 */

#ifndef AXIS_BOOKS_IRC_WORDS_H
#define AXIS_BOOKS_IRC_WORDS_H

#include <glib.h>

#include "modules/books/axis-books-irc-list.h"

G_BEGIN_DECLS

#define AXIS_BOOKS_IRC_QUESTION_MAX_BYTES 100

/**
 * axis_books_irc_question_new:
 * @title: a book's title: what follows a colon in it is left out
 * @family: (nullable): its first author's family name
 *
 * The words that a book is asked for with: letters, digits, one space
 * between two words, and an apostrophe inside one.  A title that is too long
 * loses words at its end, and never the family name.
 *
 * Returns: (transfer full) (nullable): the question, or %NULL when the book
 *   is not to be asked for: without an author a title needs two words, and
 *   the question's key (axis_books_irc_key()) at least
 *   %AXIS_BOOKS_IRC_KEY_MIN characters
 */
gchar *
axis_books_irc_question_new(
	const gchar *title,
	const gchar *family
);

/**
 * AxisBooksIrcSaid:
 * @AXIS_BOOKS_IRC_SAID_OTHER: it quotes another question: nothing of the one
 *   in hand
 * @AXIS_BOOKS_IRC_SAID_HEARD: anything else: the bot heard
 * @AXIS_BOOKS_IRC_SAID_NOTHING: the search bot found nothing, which is an
 *   answer
 * @AXIS_BOOKS_IRC_SAID_NOT_NOW: the search bot takes the search later
 * @AXIS_BOOKS_IRC_SAID_REFUSED: the bot does not give the file
 */
typedef enum
{
	AXIS_BOOKS_IRC_SAID_OTHER = 0,
	AXIS_BOOKS_IRC_SAID_HEARD,
	AXIS_BOOKS_IRC_SAID_NOTHING,
	AXIS_BOOKS_IRC_SAID_NOT_NOW,
	AXIS_BOOKS_IRC_SAID_REFUSED
} AxisBooksIrcSaid;

/**
 * axis_books_irc_said_of_search:
 * @text: what the search bot said, plain (axis_irc_text_plain())
 * @search_bot: what the question is sent with ("search", without "@"), which
 *   a bot may quote too
 * @question: the question in hand
 *
 * "denied" and "too many" are looked for before "sorry": a bot that says
 * both has not searched.  A word that the question has itself counts only
 * when the question was found in the notice, and taken out: a bot may cut
 * short what it quotes.
 */
AxisBooksIrcSaid
axis_books_irc_said_of_search(
	const gchar *text,
	const gchar *search_bot,
	const gchar *question
);

/**
 * axis_books_irc_said_of_file:
 * @text: what a bot that was asked for @file said, plain
 *
 * Whether it refuses, or only heard.
 */
AxisBooksIrcSaid
axis_books_irc_said_of_file(
	const gchar            *text,
	const AxisBooksIrcFile *file
);

/**
 * axis_books_irc_says_put_out:
 * @text: the words of an ERROR, with which a server closes the connection,
 *   plain
 *
 * Whether they are those of a kill or a ban ("Killed", "banned", "G-lined"),
 * and not of a connection that was lost ("Ping timeout").  Each is a word of
 * its own, in any case: "skilled" is none.  In doubt it is one: a stop costs a
 * person a click, and to come back can cost a ban.
 */
gboolean
axis_books_irc_says_put_out(const gchar *text);

/**
 * axis_books_irc_words_kept:
 * @text: what a server or an operator said, plain
 * @nicks: (nullable) (array zero-terminated=1): Axis's nicknames: the one
 *   set, and the one that it has at the network
 *
 * What a server or an operator said, as the card on Book sources keeps it:
 * without Axis's nickname and without the household's address, which a
 * ban's words name ("Closing Link: nick[~axis@198.51.100.23] (G-lined)").
 * Each of @nicks, in any case, is "Axis"; so is the name after "Closing
 * Link:" (Axis's nickname, or the address that it came from); a bracket with
 * a "@" in it (the user and the host that the network saw) is left out; any
 * other word with a "@" in it, and an IPv4 or IPv6 address, is "***".  A host
 * name that the network found for the address is not known as one where it
 * stands alone.
 *
 * Returns: (transfer full): the words
 */
gchar *
axis_books_irc_words_kept(
	const gchar        *text,
	const gchar *const *nicks
);

/**
 * axis_books_irc_refusal_plain:
 * @refusal: (nullable): why the IRC source stopped or rests, as it is kept:
 *   Axis's own sentence, and what the network said after a colon, in
 *   quotation marks
 *
 * Axis's own sentence alone ("The network put Axis out."), for the people who
 * are not administrators and for the notices: the network's words, even
 * blanked, stay on the card on Book sources.
 *
 * Returns: (transfer full) (nullable): the sentence, %NULL for none
 */
gchar *
axis_books_irc_refusal_plain(const gchar *refusal);

G_END_DECLS

#endif /* AXIS_BOOKS_IRC_WORDS_H */
