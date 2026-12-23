/*
 * axis-books-irc.h - the IRC source of Books: its settings, its searches and
 * the lists that are kept, its requests for files, and its visits
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, design.md, section 5b.)  IRC is a direct source built
 * into Axis: one row of book_source, of the kind 'irc', whose settings are in
 * book_irc.  What it keeps to:
 *
 *  - Axis is in the channel only while it has something to do there.  One stay
 *    is a visit: the job books.irc (axis-books-irc-visit.c), one at a time, on
 *    a queue of its own.
 *  - One message a minute goes to the channel, whatever it is; 45 searches and
 *    45 requests for files a UTC day at most, which an administrator can lower
 *    and not raise.  The scheduler asks only while fewer than half of the day's
 *    searches are used, and no more for a book after three searches of it.
 *  - A list is kept for 30 days and answers every search of its question, and
 *    so does an answer that nothing was found.
 *  - The nickname is an administrator's choice and is kept; Axis says what it
 *    is when it is asked; and after a kick, a ban or a refusal the source stops
 *    until a person tries the connection.  Nothing here goes around that, and
 *    nothing else ends it: no other network, channel or nickname, no restart.
 *  - One connection a minute at most, whatever ended the last one.
 *  - A server is known by a certificate that verifies, or by one whose SHA-256
 *    an administrator has trusted, 16 at most.  Any other gets nothing.
 *  - A bot's failure is held against that bot.  A fetch from IRC never ends as
 *    the release's fault, and IRC writes nothing to the blocklist.
 *
 * Everything that must survive a restart is a row: the settings, the
 * certificates, every search with its list, every request, the counted uses,
 * the rest and the failures in a row.  Only the visit itself is in memory
 * (axis_books_irc_visit_info()), and a stop that the database did not take:
 * that is written before anything else is done, and no visit begins before.
 *
 * For the module's own files, and their tests.  Threads: everything here
 * blocks on the database: call it from a worker thread.
 */

#ifndef AXIS_BOOKS_IRC_H
#define AXIS_BOOKS_IRC_H

#include <gio/gio.h>
#include <glib.h>

#include "core/axis-outbound-connect.h"
#include "jobs/axis-job-context.h"
#include "modules/books/axis-books-irc-list.h"
#include "modules/books/axis-books-source-private.h"

G_BEGIN_DECLS

/* (The visit's job, %AXIS_BOOKS_IRC_KIND, is axis-books-source.h's.)  Its key:
 * there is one visit at a time. */
#define AXIS_BOOKS_IRC_KEY           "books.irc"
#define AXIS_BOOKS_IRC_MAX_ATTEMPTS  3

/* Where the source goes when no administrator has said otherwise, and the
 * network's own rules. */
#define AXIS_BOOKS_IRC_NETWORK       "irc.irchighway.net:6697"
#define AXIS_BOOKS_IRC_CHANNEL       "#ebooks"
#define AXIS_BOOKS_IRC_SEARCH_BOT    "search"
#define AXIS_BOOKS_IRC_RULES_URL     "https://irchighway.net/rules/irchighway-rules"

/* The most that Axis asks of the channel a UTC day. */
#define AXIS_BOOKS_IRC_SEARCHES_DAY  45
#define AXIS_BOOKS_IRC_FILES_DAY     45

#define AXIS_BOOKS_IRC_MAX_TRUSTED   16	/* certificates */
#define AXIS_BOOKS_IRC_MAX_TRIES     3	/* of one search */
#define AXIS_BOOKS_IRC_MAX_SILENT    3	/* searches in a row, and the source rests for a day */
#define AXIS_BOOKS_IRC_MAX_REFUSALS  3	/* in a row, before the welcome or of an unknown kind: until a person acts */
#define AXIS_BOOKS_IRC_MAX_FILES     4	/* requests in hand, each at another bot */
#define AXIS_BOOKS_IRC_MAX_REQUESTS  4	/* of one fetch */
#define AXIS_BOOKS_IRC_BOOK_SEARCHES 3	/* of one book: the scheduler asks no more after them */
#define AXIS_BOOKS_IRC_SCHEDULED     5	/* of the scheduler's searches begin a visit */

/* How long, in seconds. */
#define AXIS_BOOKS_IRC_KEEP_S        (30 * 86400)	/* a list, and a bot's bad file */
#define AXIS_BOOKS_IRC_ROWS_S        (365 * 86400)	/* a search's row */
#define AXIS_BOOKS_IRC_AGAIN_S       86400	/* after an answer, a person may ask again */
#define AXIS_BOOKS_IRC_NOT_NOW_S     900	/* a search that the bot takes later, or that was lost */
#define AXIS_BOOKS_IRC_NO_LIST_S     3600	/* a search whose list did not come */
#define AXIS_BOOKS_IRC_SCHEDULED_S   3600	/* the oldest of the scheduler's waits this long, and begins a visit */
#define AXIS_BOOKS_IRC_BOT_REST_S    86400	/* a bot whose last request failed */
#define AXIS_BOOKS_IRC_BROKE_S       300	/* before the same bot is asked once more */
#define AXIS_BOOKS_IRC_LONG_REST_S   900	/* a rest that ends the fetches that wait */
#define AXIS_BOOKS_IRC_FETCH_S       86400	/* a fetch waits no longer */
#define AXIS_BOOKS_IRC_STOPPED_S     3600	/* the rest after a person stopped the job */
#define AXIS_BOOKS_IRC_NOTICE_S      3600	/* not reached for this long: a notice */
#define AXIS_BOOKS_IRC_NOT_LET_IN_S  3600	/* the rest after a refusal of the channel that Axis does not know */
#define AXIS_BOOKS_IRC_APART_S       60	/* between two connections, at least */

/* A use of the source counts for its day when it is dated before this, in SQL:
 * one that is dated a little ahead was made before the clock was put back.
 * One of years ahead is of a clock that was wrong, and holds nothing. */
#define AXIS_BOOKS_IRC_USED_BEFORE   "now() + interval '1 day'"

/* ── The source ─────────────────────────────────────────────────── */

/**
 * AxisBooksIrcCertificate:
 * @sha256: of the certificate, 64 hexadecimal digits
 * @address: where Axis last met it
 * @subject: (nullable): whom it names: a stranger's words
 * @ends_us, @met_us: when it ends (0: it does not say), and when it was met
 * @trusted_by, @trusted_us: who trusted it, and when; %NULL and 0 for the one
 *   that Axis met and does not know
 */
typedef struct
{
	gint64  id;
	gchar  *sha256;
	gchar  *address;
	gchar  *subject;
	gint64  ends_us;
	gint64  met_us;
	gchar  *trusted_by;
	gint64  trusted_us;
} AxisBooksIrcCertificate;

/**
 * AxisBooksIrc:
 * @source: its row of book_source: the switch, the limits, the day's use, the
 *   rest and the last refusal
 * @network: "host:port", @host and @port of it
 * @channel, @search_bot: as they are used: set, or the ones the code names;
 *   @network_set, @channel_set, @search_bot_set: whether an administrator did
 * @list_bot, @nickname: (nullable)
 * @failures, @failing_us: the connections that failed one after the other, and
 *   since when (0)
 * @refusals: how often in a row the network turned Axis away
 * @silent: how many searches in a row the search bot said nothing to
 * @joined_us, @topic: when Axis was last in the channel, and its topic then
 * @said, @said_by, @said_us: the last words to Axis
 * @offered_by, @offered_us: (nullable): who offered a list and was not one of
 *   the two bots
 * @connected_us: when Axis last began to connect, 0 for never
 * @saves: how often the settings were saved, from 1: a form carries it
 * @trusted: (element-type AxisBooksIrcCertificate): the last one met first
 * @unknown: (nullable): the certificate that a person is asked about
 *
 * The source as its row and its settings say.
 */
typedef struct
{
	AxisBooksSource         *source;
	gchar                   *network;
	gchar                   *host;
	guint16                  port;
	gchar                   *channel;
	gchar                   *search_bot;
	gchar                   *list_bot;
	gchar                   *nickname;
	gboolean                 network_set;
	gboolean                 channel_set;
	gboolean                 search_bot_set;
	gint                     failures;
	gint64                   failing_us;
	gint                     refusals;
	gint                     silent;
	gint64                   joined_us;
	gchar                   *topic;
	gchar                   *said;
	gchar                   *said_by;
	gint64                   said_us;
	gchar                   *offered_by;
	gint64                   offered_us;
	gint64                   connected_us;
	gint                     saves;
	GPtrArray               *trusted;
	AxisBooksIrcCertificate *unknown;
} AxisBooksIrc;

void
axis_books_irc_free(AxisBooksIrc *irc);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksIrc, axis_books_irc_free)

gboolean
axis_books_irc_load(
	AxisBooks     *books,
	AxisBooksIrc **irc,
	GError       **error
);

/* When a visit that begins now connects: 0 for at once, else the time at which
 * the minute since the last connection is over. */
gint64
axis_books_irc_connects_at(const AxisBooksIrc *irc);

/* When the network or the channel put Axis out, 0 when the source is not
 * stopped for that. */
gint64
axis_books_irc_stopped_at(const AxisBooksIrc *irc);

/* How many of the day's searches the scheduler may use: half, rounded down. */
guint
axis_books_irc_scheduled_day(const AxisBooksSource *source);

/**
 * AxisBooksIrcSettings:
 * @saves: the settings that the person looked at (AxisBooksIrc.saves), 0 when
 *   nobody looked at any
 *
 * What an administrator sets, each as it was typed: "" (or %NULL) for the
 * network, the channel and the search bot that the code names, and for no
 * list bot; the two numbers from 1 to their most.
 */
typedef struct
{
	const gchar *nickname;
	const gchar *network;
	const gchar *channel;
	const gchar *search_bot;
	const gchar *list_bot;
	gint64       searches_day;
	gint64       files_day;
	gint64       saves;
} AxisBooksIrcSettings;

/**
 * axis_books_irc_set:
 * @revision: the source's revision as the person saw it
 *
 * Saves the settings.  Another network, channel or search bot raises the
 * source's revision: the lists that were kept are forgotten, and what is in
 * hand ends.  Another network forgets its certificates too, and ends a rest,
 * but not the stop after a kick, a ban or a refusal: nothing here ends that
 * one.  Fails with %AXIS_BOOKS_ERROR_INVALID, saying which setting is wrong,
 * and with %AXIS_BOOKS_ERROR_REFUSED when the source or any of its settings
 * was changed since the person looked.
 */
gboolean
axis_books_irc_set(
	AxisBooks                   *books,
	gint64                       revision,
	const AxisBooksIrcSettings  *settings,
	GError                     **error
);

/* Trusts the certificate of @sha256, the one that the person saw: refused when
 * it is not the one that is asked about any more, and when
 * %AXIS_BOOKS_IRC_MAX_TRUSTED are trusted already.  The source's stop for it
 * ends, and a visit is queued when something waits. */
gboolean
axis_books_irc_trust(
	AxisBooks    *books,
	const gchar  *sha256,
	const gchar  *user,
	GError      **error
);

/* Axis asks again when it meets the server. */
gboolean
axis_books_irc_untrust(
	AxisBooks  *books,
	gint64      id,
	GError    **error
);

/* Try the connection: ends any rest, and queues a visit that connects, joins,
 * reads the topic and leaves, with no message to the channel.  It connects a
 * minute after the last connection at the soonest (axis_books_irc_connects_at()).
 * Refused while the source is off, and when Axis was put out and no page could
 * say so yet. */
gboolean
axis_books_irc_try(
	AxisBooks  *books,
	GError    **error
);

/* ── The visit in hand, from memory ─────────────────────────────── */

/**
 * AxisBooksIrcVisitInfo:
 * @running: a visit runs
 * @connects_us: it waits until then before it connects, 0 when it does not wait
 * @joined_us: since when it is in the channel, 0 before that
 * @nick: (nullable): the nickname it has there
 */
typedef struct
{
	gboolean  running;
	gint64    connects_us;
	gint64    joined_us;
	gchar    *nick;
} AxisBooksIrcVisitInfo;

void
axis_books_irc_visit_info(
	AxisBooks              *books,
	AxisBooksIrcVisitInfo  *info
);

void
axis_books_irc_visit_info_clear(AxisBooksIrcVisitInfo *info);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisBooksIrcVisitInfo, axis_books_irc_visit_info_clear)

/* The visit's own: it began, joined under @nick, or ended.  A visit that
 * begins, and one that ends, settles what is left in hand; no look of the
 * minute does that in between. */
gboolean
axis_books_irc_visit_begin(
	AxisBooks  *books,
	GError    **error
);

void
axis_books_irc_visit_joined(
	AxisBooks   *books,
	const gchar *nick
);

/* It connects at @connects_us (0: now). */
void
axis_books_irc_visit_waits(
	AxisBooks *books,
	gint64     connects_us
);

gboolean
axis_books_irc_visit_end(
	AxisBooks  *books,
	GError    **error
);

/**
 * AxisBooksIrcTuning:
 *
 * How long each wait of a visit is, in milliseconds, 0 for its own (the
 * comments).  For tests.
 */
typedef struct
{
	guint tick;	/* between two looks at the clock: 500 */
	guint look;	/* between two looks in the database: 5 s */
	guint line;	/* between two lines sent to the server: 2 s */
	guint turn;	/* between two messages to the channel: a minute */
	guint welcome;	/* for the server, from the first packet to its welcome: a minute */
	guint motd;	/* after the welcome, for the end of the message of the day: 10 s */
	guint join;	/* for the channel to let Axis in: a minute */
	guint first;	/* before the first message: 10 s */
	guint quiet;	/* with nothing to do, and Axis leaves: 10 minutes */
	guint again;	/* before a message that the channel did not take is sent once more: 2 minutes */
	guint list;	/* for a list, from the question: 10 minutes */
	guint silent;	/* for the first word of a bot that was asked for a file: 10 minutes */
	guint held;	/* for the file of a bot that said something: 2 hours */
	guint names;	/* the channel's names are as they were read: 5 minutes */
	guint ping;	/* of silence, and the server is asked: 4 minutes */
	guint pong;	/* for its answer: a minute */
	guint steady;	/* in the channel without a failure ends their count: a quarter of an hour */
	guint reach;	/* for a connection to a bot: a minute */
	guint idle;	/* without a byte from it: 2 minutes */
	guint file;	/* for a file in all: an hour */
	guint apart;	/* between two connections: a minute */
} AxisBooksIrcTuning;

void
axis_books_irc_set_tuning(
	AxisBooks                 *books,
	const AxisBooksIrcTuning  *tuning
);

/* The waits in force: @tuning's, or their own. */
void
axis_books_irc_get_tuning(
	AxisBooks          *books,
	AxisBooksIrcTuning *tuning
);

/* ── What waits, and what is left ───────────────────────────────── */

/**
 * axis_books_irc_settle:
 * @left: no visit runs, so what is in hand was left there: a request is lost,
 *   which is nobody's fault, and a search waits once more, or has failed after
 *   its third try
 *
 * One pass in the database, whatever the state of the source: the fetches
 * that the source cannot give any more fail, as its fault or Axis's own, and
 * the searches that nothing can come of any more end.
 */
gboolean
axis_books_irc_settle(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             left,
	GError             **error
);

/* Whether there is something to do in the channel now, settled before: a
 * file, a person's search, or the scheduler's.  With @begin, whether that is
 * reason to go there: a few of the scheduler's searches wait for more of
 * them. */
gboolean
axis_books_irc_wanted(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             begin,
	gboolean            *wanted,
	GError             **error
);

/* Every minute, with the sources' tidy: settles when no visit runs, tries
 * again the searches that a list has asked for, queues a visit when there is
 * something to do, and removes what is old. */
gboolean
axis_books_irc_look(
	AxisBooks  *books,
	GError    **error
);

/* Tries again the searches that an answer has asked for and that could not be
 * made, since one of the same book ran. */
gboolean
axis_books_irc_follow(
	AxisBooks  *books,
	GError    **error
);

/* Queues the visit's job, once: in @conn's transaction. */
gboolean
axis_books_irc_call(
	AxisDbConn  *conn,
	gboolean     try_only,
	GError     **error
);

/* What a visit met: the source rests for @rest_s seconds (0: until a person
 * acts) for @reason, a rest of book_source, said as @text.  "refused" holds
 * whatever the source is by now, and is kept in memory when it cannot be
 * written (%FALSE): every other is of the source that @irc was loaded as. */
gboolean
axis_books_irc_rest(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *reason,
	gint64               rest_s,
	const gchar         *text,
	GError             **error
);

/* A connection failed or was lost: it is made again after a pause that grows
 * with each.  @turned_away: the network said so before its welcome; the third
 * time in a row stops the source until a person acts. */
gboolean
axis_books_irc_note_failure(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             turned_away,
	const gchar         *text,
	GError             **error
);

/* The channel did not let Axis in, with a refusal that Axis does not know: an
 * hour's rest; the third in a row stops the source until a person acts. */
gboolean
axis_books_irc_note_not_let_in(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *text,
	GError             **error
);

/**
 * axis_books_irc_connect_take:
 * @apart_ms: the wait between two connections
 * @mine: (out): Axis may connect now, and that is written
 * @wait_us: (out): else how long it waits, 0 when the source is off, was
 *   changed or rests, and nobody is to connect
 *
 * One look, right before a connection.
 */
gboolean
axis_books_irc_connect_take(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	guint                apart_ms,
	gboolean            *mine,
	gint64              *wait_us,
	GError             **error
);

/* The visit goes well: @joined, it is in the channel; else it has been for a
 * while, or has ended by itself, and no failure is counted any more. */
gboolean
axis_books_irc_note_well(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             joined,
	GError             **error
);

/* The network's welcome: it did not turn Axis away. */
gboolean
axis_books_irc_note_welcome(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	GError             **error
);

/* The channel's topic; %NULL or "" for none. */
gboolean
axis_books_irc_note_topic(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *topic,
	GError             **error
);

/* What @by said to Axis: a stranger's words, cleaned here. */
gboolean
axis_books_irc_note_said(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *by,
	const gchar         *said,
	GError             **error
);

/* The network gave Axis another nickname (@nick): said on the source's row,
 * without either nickname, since what is said of the source goes beyond its
 * card. */
gboolean
axis_books_irc_note_renamed(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *nick,
	GError             **error
);

/* @by offered a list that fits, and is neither bot. */
gboolean
axis_books_irc_note_offered(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	const gchar         *by,
	GError             **error
);

/* A server whose certificate no one knows: kept for a person to look at, and
 * the source stops. */
gboolean
axis_books_irc_note_certificate(
	AxisBooks                 *books,
	const AxisBooksIrc        *irc,
	const AxisOutboundServer  *server,
	GError                   **error
);

/* A trusted certificate met at @server's address. */
gboolean
axis_books_irc_note_met(
	AxisBooks                 *books,
	const AxisBooksIrc        *irc,
	const AxisOutboundServer  *server,
	GError                   **error
);

/* ── The searches ───────────────────────────────────────────────── */

/**
 * AxisBooksIrcAsked:
 * @AXIS_BOOKS_IRC_ASKED_WAITS: a search of it is written, or was already
 * @AXIS_BOOKS_IRC_ASKED_KEPT: a kept answer is there
 * @AXIS_BOOKS_IRC_ASKED_NOT: it is not asked: *@why
 */
typedef enum
{
	AXIS_BOOKS_IRC_ASKED_WAITS,
	AXIS_BOOKS_IRC_ASKED_KEPT,
	AXIS_BOOKS_IRC_ASKED_NOT
} AxisBooksIrcAsked;

/**
 * axis_books_irc_ask:
 * @person: a person asks, and a visit is queued at once; else the scheduler,
 *   after a search that found nothing acceptable elsewhere
 * @for_list: a manual search's page waits for it; else a search that may grab
 * @again: whatever is kept, when that is older than a day
 * @why: (out) (nullable): why the channel is not asked, a sentence that
 *   follows "IRC: not asked."
 *
 * Writes a search of the channel for @book_id, when its question is not
 * answered already and the book wants one.
 */
gboolean
axis_books_irc_ask(
	AxisBooks          *books,
	gint64              book_id,
	gboolean            person,
	gboolean            for_list,
	gboolean            again,
	AxisBooksIrcAsked  *asked,
	gchar             **why,
	GError            **error
);

/**
 * AxisBooksIrcPart:
 * @on: the source is on
 * @waiting: a search of the book waits
 * @asked_us: it was asked then, and its list is awaited; else 0
 * @answered_us: when the kept answer came, 0 for none
 * @files: how many files that answer has that Axis can use
 * @listed: that answer was a list, else the bot found nothing
 * @again: a person may ask the channel again
 * @arriving: the answer has come, and the book's search with it has not run
 * @why: (nullable): why the channel is not asked, also when a search of the
 *   book waits for what is not over soon
 *
 * Where the channel's answer about a book stands, for its manual search.
 */
typedef struct
{
	gboolean  on;
	gboolean  waiting;
	gint64    asked_us;
	gint64    answered_us;
	guint     files;
	gboolean  listed;
	gboolean  again;
	gboolean  arriving;
	gchar    *why;
} AxisBooksIrcPart;

void
axis_books_irc_part_clear(AxisBooksIrcPart *part);

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(AxisBooksIrcPart, axis_books_irc_part_clear)

gboolean
axis_books_irc_part(
	AxisBooks         *books,
	gint64             book_id,
	AxisBooksIrcPart  *part,
	GError           **error
);

/**
 * axis_books_irc_search:
 * @source: its row
 * @by_hand: a manual search, which asks the channel at once when no answer is
 *   kept
 * @person: a person's search (a manual one, or Search now)
 * @part: the source's share of the book's search: its problem, whether it
 *   answers later, or that it answered, with what it kept
 * @use_id: (out): the use whose releases are the kept list's, 0 for none
 *
 * IRC's part of a book's search: from the list that is kept, as a use of the
 * kind 'kept', which counts for no limit.
 */
gboolean
axis_books_irc_search(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  book_id,
	gboolean                by_hand,
	gboolean                person,
	AxisIndexerSearchPart  *part,
	gint64                 *use_id,
	GError                **error
);

/**
 * AxisBooksIrcSearch:
 * @question: the words, and @key their letters and digits
 *
 * A search that the visit has in hand.
 */
typedef struct
{
	gint64  id;
	gint64  book_id;
	gchar  *question;
	gchar  *key;
} AxisBooksIrcSearch;

void
axis_books_irc_search_free(AxisBooksIrcSearch *search);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksIrcSearch, axis_books_irc_search_free)

/**
 * axis_books_irc_search_take:
 * @turn_ms: the wait between two messages
 * @search: (out) (nullable): the search to send now, counted: a person's
 *   first, then the scheduler's, each kind oldest first; %NULL when none can
 *   be
 *
 * One look, right before a message.  A search whose question was answered
 * since it was written ends as that answer, with no message.
 */
gboolean
axis_books_irc_search_take(
	AxisBooks            *books,
	const AxisBooksIrc   *irc,
	guint                 turn_ms,
	AxisBooksIrcSearch  **search,
	GError              **error
);

/* The search bot's answer: @list's lines, or %NULL when it found nothing.
 * The book's search is queued in the same transaction, or tried again by the
 * looks that follow.  Nothing, when the search is not in hand any more. */
gboolean
axis_books_irc_search_answer(
	AxisBooks               *books,
	const AxisBooksIrc      *irc,
	gint64                   search_id,
	const AxisBooksIrcList  *list,
	GError                 **error
);

/* The search got no answer: it waits for @again_s seconds, or has failed when
 * this was its third try.  @silent: the search bot said nothing at all; the
 * third time in a row has the source rest for a day. */
gboolean
axis_books_irc_search_retry(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gint64               search_id,
	gint64               again_s,
	gboolean             silent,
	const gchar         *text,
	GError             **error
);

/* The search bot said something, or sent a list. */
gboolean
axis_books_irc_search_heard(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	GError             **error
);

/* Whether the search is still in hand (not ended since by a person). */
gboolean
axis_books_irc_search_still(
	AxisBooks  *books,
	gint64      search_id,
	gboolean   *still,
	GError    **error
);

/* A message that the channel did not take, once more: its turn, and one more
 * use of @file's kind or of a search's.  *@mine: it may be sent now. */
gboolean
axis_books_irc_resend(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	gboolean             file,
	guint                turn_ms,
	gboolean            *mine,
	GError             **error
);

/* ── The files ──────────────────────────────────────────────────── */

/**
 * AxisBooksIrcFetch:
 * @files: (element-type AxisBooksIrcFile): the lines that ask for it, in the
 *   list's order
 * @n_requests: how many requests were made for it
 * @last_bot, @last_outcome, @last_us: (nullable): the last of them: the bot in
 *   small letters, how it ended, and when
 *
 * A fetch that waits for its next request.
 */
typedef struct
{
	gint64          id;
	gchar          *file_key;
	AxisBookFormat  format;
	gint64          size_bytes;	/* -1: not stated */
	gint64          max_bytes;
	gint64          volume_id;
	GHashTable     *fields;
	GPtrArray      *files;
	guint           n_requests;
	gchar          *last_bot;
	gchar          *last_outcome;
	gint64          last_us;
} AxisBooksIrcFetch;

void
axis_books_irc_fetch_free(AxisBooksIrcFetch *fetch);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksIrcFetch, axis_books_irc_fetch_free)

/* The fetches that wait and have no request in hand, oldest first. */
gboolean
axis_books_irc_fetches(
	AxisBooks           *books,
	const AxisBooksIrc  *irc,
	GPtrArray          **fetches,
	GError             **error
);

/* What the bots did with the requests of the last 30 days. */
typedef struct _AxisBooksIrcBots AxisBooksIrcBots;

AxisBooksIrcBots *
axis_books_irc_bots_new(
	AxisBooks  *books,
	gint64      source_id,
	GError    **error
);

void
axis_books_irc_bots_free(AxisBooksIrcBots *bots);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksIrcBots, axis_books_irc_bots_free)

/**
 * axis_books_irc_bot_may:
 * @bot: its nickname, in any case
 * @until_us: (out) (optional): until when not
 *
 * Whether @bot may be asked for the file @file_key: not one that gave a file
 * that was no book for it, nor one that was asked for it three times, within
 * 30 days; nor, for a day and whatever the file, one that did not give what it
 * was asked for last, or whose transfer broke twice in a row.
 */
gboolean
axis_books_irc_bot_may(
	const AxisBooksIrcBots *bots,
	const gchar            *bot,
	const gchar            *file_key,
	gint64                 *until_us
);

/* Whether one of the bots of a release's lines (@fields) may be asked; if
 * not, *@why, and from when the first may be. */
gboolean
axis_books_irc_bots_ready(
	const AxisBooksIrcBots  *bots,
	const gchar             *file_key,
	GHashTable              *fields,
	gchar                  **why,
	gint64                  *until_us
);

/* How many bots a release's lines name. */
guint
axis_books_irc_bots_of(GHashTable *fields);

/**
 * axis_books_irc_request_new:
 * @request_id: (out): the request, written and counted before its line is
 *   sent; 0 when it may not be sent now
 *
 * One look, right before a message.
 */
gboolean
axis_books_irc_request_new(
	AxisBooks                *books,
	const AxisBooksIrc       *irc,
	const AxisBooksIrcFetch  *fetch,
	const AxisBooksIrcFile   *file,
	guint                     turn_ms,
	gint64                   *request_id,
	GError                  **error
);

/* The bot said something: it may hold the request in its queue. */
gboolean
axis_books_irc_request_heard(
	AxisBooks  *books,
	gint64      request_id,
	GError    **error
);

/* Its offer is taken, of @size bytes: the fetch is fetching.  *@mine %FALSE
 * when it is not in hand any more. */
gboolean
axis_books_irc_request_taking(
	AxisBooks  *books,
	gint64      request_id,
	gint64      size,
	gboolean   *mine,
	GError    **error
);

/* Ends a request as @outcome says, and its fetch waits for the next one, or
 * (@outcome "taken", with @bytes and @format) is done. */
gboolean
axis_books_irc_request_end(
	AxisBooks       *books,
	gint64           request_id,
	const gchar     *outcome,
	const gchar     *text,
	gint64           bytes,
	AxisBookFormat   format,
	GError         **error
);

/* Whether the request's fetch still wants its file: *@still %FALSE when its
 * download was removed, or settled as failed. */
gboolean
axis_books_irc_request_still(
	AxisBooks  *books,
	gint64      request_id,
	gboolean   *still,
	GError    **error
);

/* The fetch has failed: as the source's fault, which counts, or as Axis's own
 * (@here). */
gboolean
axis_books_irc_fetch_fail(
	AxisBooks    *books,
	gint64        fetch_id,
	gboolean      here,
	const gchar  *text,
	GError      **error
);

/* Why the requests of a fetch gave nothing, one sentence after the other;
 * %NULL when there was none. */
gboolean
axis_books_irc_fetch_told(
	AxisBooks  *books,
	gint64      fetch_id,
	gchar     **told,
	GError    **error
);

/* ── The visit (axis-books-irc-visit.c) ─────────────────────────── */

/* The work of the job %AXIS_BOOKS_IRC_KIND: one visit, which with "try" in its
 * payload only connects, joins and leaves.  What came of it is in the source's
 * row; the job fails only for a database error or when it was stopped. */
gboolean
axis_books_irc_run(
	AxisBooks       *books,
	AxisJobContext  *context,
	GError         **error
);

/* How the network is connected to, and a bot at the address that it offers:
 * of the traffic kind of the book sources, which the outbound interface holds,
 * and at public addresses alone.  The network's has TLS, and refuses a
 * certificate that does not verify unless the caller sets who decides
 * (AxisOutboundConnectConfig.trust).  @config borrows what it is given. */
void
axis_books_irc_reach_network(
	AxisOutboundConnectConfig *config,
	const gchar               *host,
	guint16                    port,
	const gchar *const        *first,
	guint                      timeout_ms
);

void
axis_books_irc_reach_bot(
	AxisOutboundConnectConfig *config,
	const gchar               *address,
	guint16                    port,
	guint                      timeout_ms
);

/* ── The pages and the notices (axis-books-irc-page.c) ──────────── */

/* The place of IRC on Book sources, and there the addresses of its forms:
 * "/settings", "/on", "/off", "/try", "/trust" and "/untrust", which
 * axis-books-source-page.c answers, and "/state", the part of its card that
 * follows a visit. */
#define AXIS_BOOKS_IRC_PLACE "irc"
#define AXIS_BOOKS_IRC_PATH  AXIS_BOOKS_SOURCES_PATH "/irc"

/* What the card shows, read by a worker thread. */
typedef struct _AxisBooksIrcCard AxisBooksIrcCard;

gboolean
axis_books_irc_card_read(
	AxisBooks         *books,
	AxisBooksIrcCard **card,
	GError           **error
);

void
axis_books_irc_card_free(AxisBooksIrcCard *card);

/* The card, on the main loop; @typed (nullable) is what a person typed for the
 * settings that were refused, which stays in its fields. */
HtmxNode *
axis_books_irc_card_node(
	HtmxRequest                 *request,
	const AxisBooksIrcCard      *card,
	const AxisBooksIrcSettings  *typed
);

/* The routes that are IRC's alone: the state of its card, and its part of a
 * book's manual search (GET and POST /books/:id/irc). */
void
axis_books_irc_register(
	AxisBooks *self,
	AxisWeb   *web
);

/**
 * AxisBooksIrcLook:
 * @part: where the channel's answer stands
 * @list_id: the book's last manual search that has ended, 0 for none
 * @running: one is queued or runs
 *
 * What the manual search's page shows of IRC, read by a worker thread.
 */
typedef struct
{
	AxisBooksIrcPart part;
	gint64           list_id;
	gboolean         running;
} AxisBooksIrcLook;

void
axis_books_irc_look_free(AxisBooksIrcLook *look);

gboolean
axis_books_irc_look_read(
	AxisBooks         *books,
	gint64             book_id,
	AxisBooksIrcLook **look,
	GError           **error
);

/* IRC's part of the manual search's page, which asks for itself while an
 * answer is awaited, and draws the list anew when the search with it has
 * ended: that is another one than @seen, the last that the page knows of.
 * %NULL while the source is off. */
HtmxNode *
axis_books_irc_look_node(
	HtmxRequest             *request,
	gint64                   book_id,
	const AxisBooksIrcLook  *look,
	gint64                   seen
);

/* "IRC, 4 bots" for each of @candidates (element-type AxisAcquireCandidate)
 * that is IRC's, else %NULL (element-type utf8), free with
 * g_ptr_array_unref(); %NULL when none is. */
gboolean
axis_books_irc_where(
	AxisBooks        *books,
	const GPtrArray  *candidates,
	GPtrArray       **where,
	GError          **error
);

/* IRC's notices, for "Needs attention": it was not reached for an hour while
 * something waits for it, or it has stopped until a person acts. */
gboolean
axis_books_irc_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
);

G_END_DECLS

#endif /* AXIS_BOOKS_IRC_H */
