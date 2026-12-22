/*
 * axis-books-irc-list.h - the list that an IRC search bot answers with: its
 * ZIP, its lines, the files they name, and the releases that those are; and
 * whether an offer is the one that was asked for
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, design.md, section 5b, "The search and its list".)  A
 * list comes from a stranger's bot and is hostile input: a line of it is
 * sent to the channel when its file is asked for, so a line that is kept is
 * one that may be sent as it is.
 *
 *  - axis_books_irc_list_read() takes the list as it was received, a ZIP
 *    with a text file in it or a text file, within its bounds, and keeps the
 *    lines that Axis can use, as they came.  No name in the ZIP is used for
 *    anything, and nothing is written.
 *  - axis_books_irc_releases_new() reads kept lines into releases, each time
 *    they are used, so that a better reader gets more from a list already
 *    kept.
 *  - axis_books_irc_offer_of_file() and axis_books_irc_offer_of_list() judge
 *    an offer (irc/axis-irc-line.h) by what was asked for.  Who made the
 *    offer, and whether the request is still in hand, is the caller's to
 *    ask first.
 *
 * A line names a bot and a file it has:
 *
 *   !ShelfBot Ann Example - The Saltmere Ledger.epub  ::INFO:: 1.3MB
 *   !LanternServ Ann Example - The Saltmere Ledger (Retail).epub
 *   !CopperBot 0123456789ab | Ann Example - The Saltmere Ledger.epub ::INFO:: 1.32MB
 *   !GateServ %0123456789AB% Ann Example - The Saltmere Ledger.epub  ::INFO:: 302.09 KB
 *   !HarbourBot AbCdEfGhIjKlMnOpQrStUv - Ann Example - The Saltmere Ledger: A Novel [eng]  (EPUB) 5.1 MB
 *   !MillBot Ann Example - The Saltmere Ledger.epub  ::INFO:: 302KB ::HASH:: 0123456789abcdef
 *
 * No I/O, no state, and nothing that is read is logged.  In the fuzz library
 * (tests/fuzz/fuzz-irc-list.c).
 */

#ifndef AXIS_BOOKS_IRC_LIST_H
#define AXIS_BOOKS_IRC_LIST_H

#include <glib.h>

#include "irc/axis-irc-line.h"
#include "release/axis-release-book.h"

G_BEGIN_DECLS

/* The bounds. */
#define AXIS_BOOKS_IRC_LIST_MAX_BYTES   (4 * 1024 * 1024)	/* as received */
#define AXIS_BOOKS_IRC_LIST_MAX_TEXT    (16 * 1024 * 1024)	/* its text, inflated */
#define AXIS_BOOKS_IRC_LIST_MAX_ENTRIES 16	/* of its ZIP */
#define AXIS_BOOKS_IRC_LIST_MAX_LINES   20000	/* read */
#define AXIS_BOOKS_IRC_LIST_MAX_KEPT    2000	/* lines kept */
#define AXIS_BOOKS_IRC_LIST_MAX_STORED  (512 * 1024)	/* bytes of them, line feeds included */
#define AXIS_BOOKS_IRC_LINE_MAX_BYTES   350	/* of a line, without the white space at its end */
#define AXIS_BOOKS_IRC_KEY_MIN          3	/* characters: a shorter key tells nothing apart */
#define AXIS_BOOKS_IRC_MAX_RELEASES     500	/* of a search */
#define AXIS_BOOKS_IRC_MAX_BOTS         8	/* of a release */
#define AXIS_BOOKS_IRC_NAME_MAX_CHARS   300	/* a release's name, title and authors: their columns' */

/**
 * axis_books_irc_key:
 * @length: its bytes, or -1
 *
 * What texts, lists, bots and offers are compared by: the ASCII letters and
 * digits of @text, in lower case.  Everything else is left out, an accented
 * letter included, since a bot writes "_" for a letter that is not ASCII.
 *
 * Returns: (transfer full): the key, "" when nothing is left
 */
gchar *
axis_books_irc_key(
	const gchar *text,
	gssize       length
);

/* ── A line ─────────────────────────────────────────────────────── */

/**
 * AxisBooksIrcFile:
 * @bot: the bot's nickname, as the line writes it
 * @line: the line as it came, without the white space at its end: what is
 *   sent to the channel to ask for the file.  Valid UTF-8 without a control
 *   character, at most %AXIS_BOOKS_IRC_LINE_MAX_BYTES bytes
 * @name: the file's name, without its ending, with "Ledger- A" and
 *   "Ledger_ A" read as "Ledger: A"
 * @listed: the same name as the line writes it, its colons as they are: what
 *   a bot's notice quotes ("Ledger_ A Novel", where @name has "Ledger: A
 *   Novel"), so that a notice's own words are found by it and not by @name
 * @key: axis_books_irc_key() of @name, at least %AXIS_BOOKS_IRC_KEY_MIN
 *   characters
 * @format: its format, never %AXIS_BOOK_FORMAT_NONE
 * @size: the bytes that the line states, rounded as it rounds them, or 0
 */
typedef struct
{
	gchar          *bot;
	gchar          *line;
	gchar          *name;
	gchar          *listed;
	gchar          *key;
	AxisBookFormat  format;
	gint64          size;
} AxisBooksIrcFile;

/**
 * axis_books_irc_file_new:
 * @line: a line of a list, without its line feed
 * @length: its bytes
 *
 * Reads a line by the grammar of design.md, section 5b, "The search and its
 * list".  A line that is not of it is dropped: one that is no UTF-8, has a
 * control character or is too long; one whose end is anything but nothing,
 * a size, or a size and a hash; one whose file is not of a format Axis
 * takes; one whose name has fewer than %AXIS_BOOKS_IRC_KEY_MIN letters and
 * digits.
 *
 * Returns: (transfer full) (nullable): the file, or %NULL
 */
AxisBooksIrcFile *
axis_books_irc_file_new(
	const gchar *line,
	gsize        length
);

void
axis_books_irc_file_free(AxisBooksIrcFile *file);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksIrcFile, axis_books_irc_file_free)

/* ── A list ─────────────────────────────────────────────────────── */

/**
 * AxisBooksIrcList:
 * @lines: (nullable): the lines kept, as they came, a line feed after each;
 *   %NULL when none is
 * @n_lines: how many lines were read, at most
 *   %AXIS_BOOKS_IRC_LIST_MAX_LINES
 * @more: the list has more lines than were read
 * @n_kept: how many lines @lines has
 */
typedef struct
{
	gchar    *lines;
	guint     n_lines;
	gboolean  more;
	guint     n_kept;
} AxisBooksIrcList;

/**
 * axis_books_irc_list_read:
 * @bytes: the list as it was received
 * @list: (out caller-allocates): what it says; clear it after
 * @problem: (out) (optional): why it is no list, a static sentence fragment
 *
 * Of a ZIP, the first entry whose name ends in ".txt" is read; one of more
 * than %AXIS_BOOKS_IRC_LIST_MAX_ENTRIES entries is not.  Of a text, at most
 * %AXIS_BOOKS_IRC_LIST_MAX_LINES lines are read, and the first that can be
 * used are kept.
 *
 * Returns: whether it is a list: %FALSE when it is empty, is larger than its
 *   bounds or is a ZIP that cannot be read, which is no answer; a list
 *   without a line that Axis can use is one
 */
gboolean
axis_books_irc_list_read(
	const guint8      *bytes,
	gsize              length,
	AxisBooksIrcList  *list,
	const gchar      **problem
);

void
axis_books_irc_list_clear(AxisBooksIrcList *list);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisBooksIrcList, axis_books_irc_list_clear)

/* ── Releases ───────────────────────────────────────────────────── */

/**
 * AxisBooksIrcRelease:
 * @name: its name: the file's name, "(format)" and "[irc ", the first eight
 *   digits of @file_key, "]"; at most %AXIS_BOOKS_IRC_NAME_MAX_CHARS
 *   characters, cut in the file's name alone
 * @title: the title that the book name reader found, cut to as many
 *   characters; the file's name when it found none
 * @authors: (nullable): the author that it found, cut as well
 * @file_key: "id:" and a SHA-256 of the file's key and format: the same from
 *   every list
 * @format: its format
 * @size: the first size that one of @files states, or 0
 * @files: (element-type AxisBooksIrcFile): the lines that ask for it, one of
 *   each bot, in the list's order; 1 to %AXIS_BOOKS_IRC_MAX_BOTS
 */
typedef struct
{
	gchar          *name;
	gchar          *title;
	gchar          *authors;
	gchar          *file_key;
	AxisBookFormat  format;
	gint64          size;
	GPtrArray      *files;
} AxisBooksIrcRelease;

/**
 * axis_books_irc_releases_new:
 * @lines: (nullable): the lines kept of a list
 *
 * The releases that @lines name, in their order.  Lines whose names have
 * the same key, and the same format, are one release.  The bounds of a list
 * hold here too.
 *
 * Returns: (transfer container) (element-type AxisBooksIrcRelease): at most
 *   %AXIS_BOOKS_IRC_MAX_RELEASES
 */
GPtrArray *
axis_books_irc_releases_new(const gchar *lines);

/* ── Offers ─────────────────────────────────────────────────────── */

/**
 * AxisBooksIrcOfferVerdict:
 * @AXIS_BOOKS_IRC_OFFER_OTHER: it is not of what was asked for: dropped
 *   without an answer, and the request stays in hand
 * @AXIS_BOOKS_IRC_OFFER_TAKE: it is, and may be taken.  Its address is
 *   judged by the connection
 * @AXIS_BOOKS_IRC_OFFER_BAD_OFFER: it is, and is passive, names no address
 *   of 32 bits, a low port or no size: the bot's fault
 * @AXIS_BOOKS_IRC_OFFER_BAD_SIZE: it is, and is too large, or of a size that
 *   is not about the one listed: a bad file at this bot
 */
typedef enum
{
	AXIS_BOOKS_IRC_OFFER_OTHER = 0,
	AXIS_BOOKS_IRC_OFFER_TAKE,
	AXIS_BOOKS_IRC_OFFER_BAD_OFFER,
	AXIS_BOOKS_IRC_OFFER_BAD_SIZE
} AxisBooksIrcOfferVerdict;

/**
 * axis_books_irc_offer_of_file:
 * @file: the line that the bot was asked with
 * @max_bytes: the largest file that is taken
 *
 * Whether @offer is of @file: of a name with the same key and the same
 * ending, no larger than @max_bytes and, when the line states a size,
 * between half of it and twice.
 */
AxisBooksIrcOfferVerdict
axis_books_irc_offer_of_file(
	const AxisIrcOffer     *offer,
	const AxisBooksIrcFile *file,
	gint64                  max_bytes
);

/**
 * axis_books_irc_offer_of_list:
 * @question_key: axis_books_irc_key() of the question in hand
 *
 * Whether @offer is of the list that answers the question: its name has
 * "_results_for", and what follows it, without its endings ".txt" and
 * ".zip", has the question's key.
 */
AxisBooksIrcOfferVerdict
axis_books_irc_offer_of_list(
	const AxisIrcOffer *offer,
	const gchar        *question_key
);

G_END_DECLS

#endif /* AXIS_BOOKS_IRC_LIST_H */
