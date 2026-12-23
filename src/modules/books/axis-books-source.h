/*
 * axis-books-source.h - the direct sources of Books: the sites that Axis
 * searches and fetches a file from itself
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stage 6: design.md section 5, "Direct sources".)  A
 * direct source is a definition that an administrator installs, read as data
 * (indexer/def/axis-def-source.h).  What this keeps to:
 *
 *  - A source is off until an administrator switches it on, which records
 *    who and when.  One whose host is a setting is not switched on while the
 *    host is not set, nor one that takes a key without its key, nor one that
 *    asks programs for a contact address while none is set, nor one
 *    whose terms do not permit automated clients, or do not say, without a
 *    confirmation that names it.  While it is off nothing is asked of it; with none on, a
 *    book's search, its grabs and its imports are as they are without
 *    direct sources.
 *  - Every request goes through core/axis-http.h as the traffic kind of book
 *    sources: https, a verified certificate, a public address, no redirect to
 *    another host, and only to the hosts of the definition (or the one that
 *    was set).  Its key is sent to those alone, and is in no message.
 *  - Of a person, a source is told the contact address (books.contact), and
 *    that only when its definition says that it asks for one: those of its own
 *    hosts that the definition names get it, in the User-Agent, and no other
 *    host.  When it is taken away, the source stays on and is asked nothing.
 *  - Its limits a minute and a day are counted from the rows of
 *    book_source_use, a day being a UTC day, and two requests are kept apart
 *    by its wait.
 *  - A browser challenge is never passed: the source rests for an hour and
 *    says so.  So does one whose answer is not of the shape its definition
 *    reads (its host may be parked or seized), and one that does not answer
 *    a fetch; none of these is ever "nothing found".  A key refused stops it
 *    until its key is set again, and a quota spent until it renews.  A rest
 *    never takes the place of a longer one.
 *  - A fetch fails by one of three faults: the release's, which puts it on
 *    the blocklist; the source's; or Axis's own (its disk, its outbound
 *    interface).  A failure of the source that concerns the file (an error, an
 *    answer that lacks its part, a page in place of the file, a file that
 *    broke off) counts: the release waits a day, and the third at the same
 *    source within seven days is the release's fault.  After any other the
 *    release waits an hour, and after one of Axis's own every direct release
 *    does.  A search lists it as waiting; a person may still grab it.
 *  - Whatever was found, or failed, at a host or by a definition that the
 *    source no longer has is no longer its: its revision goes up with either.
 *  - A file is fetched by the second built-in download client, into a folder
 *    of its own in the work area of the volume of a downloads folder
 *    (".axis-work/direct-<id>"), under a temporary name.  It gets its name
 *    once its size, its first bytes and the checksum that the source stated
 *    have passed, and waits there for the book's import, which takes it as
 *    any completed download.
 *
 * Threads: everything here blocks: call it from a worker thread.
 */

#ifndef AXIS_BOOKS_SOURCE_H
#define AXIS_BOOKS_SOURCE_H

#include <gio/gio.h>
#include <glib.h>

#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "indexer/def/axis-def-source.h"
#include "jobs/axis-job-context.h"
#include "modules/books/axis-books.h"
#include "web/axis-web.h"
#include "web/axis-web-attention.h"

G_BEGIN_DECLS

/* The built-in client, and its fetches' job, on a queue of its own (a fetch
 * waits for its source's limits, and nothing else waits for it). */
#define AXIS_BOOKS_DIRECT_KIND_NAME   "direct"
#define AXIS_BOOKS_DIRECT_KIND_LABEL  "Direct sources"
#define AXIS_BOOKS_FETCH_KIND         "books.fetch"
#define AXIS_BOOKS_FETCH_QUEUE        "books.fetch"
#define AXIS_BOOKS_FETCH_MAX_ATTEMPTS 3

/* The visit to the channel of the IRC source (axis-books-irc.h), on a queue of
 * its own too: it may wait for hours in a bot's queue. */
#define AXIS_BOOKS_IRC_KIND           "books.irc"
#define AXIS_BOOKS_IRC_QUEUE          "books.irc"

/* What the id of a source that is built into Axis begins with (IRC's, stage
 * 6b): no definition is installed under such an id.  What the id of a
 * definition that Axis ships begins with: a file is installed under such an
 * id only when its text is the shipped one, in any case of letters. */
#define AXIS_BOOKS_SOURCE_OWN_PREFIX  "axis."
#define AXIS_BOOKS_SOURCE_SHIPPED_PREFIX "axis-"

/* At most this many sources are installed. */
#define AXIS_BOOKS_MAX_SOURCES        32

/* How long a source rests after a challenge, an answer that is not its own
 * or none, and after one that was only too slow, which a site that is slow at
 * times gives every so often; and how long what its search found is kept, and
 * reused by the same book's next search. */
#define AXIS_BOOKS_SOURCE_REST_S      3600
#define AXIS_BOOKS_SOURCE_SLOW_S      600
#define AXIS_BOOKS_SOURCE_KEEP_S      86400
#define AXIS_BOOKS_SOURCE_REUSE_S     900

/* How long a release waits after a failure that counts against it, and after
 * another that was not its fault; how many that count are its fault, and
 * within what time (as long as a way that failed by its fault is remembered). */
#define AXIS_BOOKS_SOURCE_COUNTED_S   86400
#define AXIS_BOOKS_SOURCE_HOLD_S      3600
#define AXIS_BOOKS_SOURCE_MAX_COUNTED 3
#define AXIS_BOOKS_SOURCE_BLAME_S     (7 * 86400)

/* How long a book's search waits for its turn at a source before it passes
 * it over: other searches, movies' and series' too, wait for it. */
#define AXIS_BOOKS_SOURCE_PATIENCE_MS 30000

/* The smallest file that can be a book, and the largest taken for a profile
 * that has no limit. */
#define AXIS_BOOKS_FETCH_MIN_BYTES    10240
#define AXIS_BOOKS_FETCH_MAX_BYTES    (300 * 1024 * 1024)

/* The deadline of a search's page, and of a page or a redirect on the way to a
 * file: a site of this kind has taken more than 40 seconds for a download page.
 * A search is held shorter: the searches of movies and series wait behind it,
 * and behind a fetch waits nothing but the next fetch.  Then a file's, and how
 * long its server may send nothing: that bounds a file alone, a page may take
 * the whole of its own deadline to begin. */
#define AXIS_BOOKS_SOURCE_SEARCH_MS   30000
#define AXIS_BOOKS_SOURCE_STEP_MS     120000
#define AXIS_BOOKS_SOURCE_FILE_MS     (30 * 60 * 1000)
#define AXIS_BOOKS_SOURCE_IDLE_MS     60000

/* What a file that is not the one its source listed fails with. */
#define AXIS_BOOKS_FETCH_NOT_LISTED   "The file the source gave is not the one it listed."

typedef struct _AxisBooksSources AxisBooksSources;

/* The sources of @books, with their built-in client registered at
 * @downloads (nullable: none is registered, and nothing is fetched). */
AxisBooksSources *
axis_books_sources_new(
	AxisBooks     *books,
	AxisDownloads *downloads
);

void
axis_books_sources_free(AxisBooksSources *self);

/* The daemon is stopping: requests in flight end.  Any thread. */
void
axis_books_sources_stop(AxisBooks *books);

/* The module was started: requests may be made again (after a stop). */
void
axis_books_sources_started(AxisBooks *books);

/**
 * AxisBooksSourceTuning:
 * @page_ms, @file_ms, @idle_ms: the deadlines (0: the defaults)
 *
 * For tests.
 */
typedef struct
{
	guint page_ms;
	guint file_ms;
	guint idle_ms;
} AxisBooksSourceTuning;

void
axis_books_sources_set_tuning(
	AxisBooks                    *books,
	const AxisBooksSourceTuning  *tuning
);

/* ── The installed sources ──────────────────────────────────────── */

/**
 * AxisBooksSourceLimits:
 *
 * Limits an administrator sets, 0 for the definition's own (@wait_s: -1).
 * One above the definition's holds the definition's.  A longer wait is
 * refused past the one with which a search still ends in good time
 * (axis_def_source_longest_wait()).
 */
typedef struct
{
	guint searches_minute;
	guint searches_day;
	guint fetches_minute;
	guint fetches_day;
	gint  wait_s;
} AxisBooksSourceLimits;

/**
 * AxisBooksSourceInfo:
 * @id: its row; 0 for a source that Axis ships and that is not installed
 * @definition_id, @name, @version, @description: its definition's
 *   (@description nullable)
 * @shipped_version: the version of the definition that this Axis ships of it,
 *   0 when it ships none; @newer: that one is later than the installed one
 * @usable, @problem: whether this version of Axis can use the definition,
 *   and (nullable) why not
 * @kind, @terms, @terms_address, @terms_says: what it is, and its terms;
 *   the last two (nullable); a terms address that is a path is on the host
 *   that was set, and %NULL while none is
 * @hosts: the hosts it may reach, ", " between them ("" when none is set)
 * @host_setting: its host is a setting, @host (nullable) what it is set to,
 *   @host_help (nullable) how a person finds it, and @host_status,
 *   @host_status_says (nullable) the page of somebody else that shows which
 *   hosts answer, and what to know of it
 * @needs: (nullable): what keeps it from being switched on, a sentence or two
 * @needs_word: it is switched on only with its name confirmed
 * @takes_key: it takes a key; @key_set: one is stored (never what it is);
 *   @key_label, @key_address: (nullable): what it is called, and the page of
 *   the source where a person finds theirs; @key_paid: a paid membership is
 *   needed for it
 * @contact_hosts: (nullable): those of its hosts that ask for a contact
 *   address, " and " or ", " between them; %NULL when none does
 * @contact: (nullable): with @contact_hosts: the address that they are told, as
 *   it is set now, %NULL for none
 * @takes_md5: it is not searched, and fetches what other sources list
 * @search_requests: how many requests one search of it makes
 * @enabled, @enabled_by, @enabled_us: switched on, and by whom and when
 * @searches_minute, @searches_day, @fetches_minute, @fetches_day, @wait_s:
 *   its limits in force
 * @own: the definition's own, which are the most an administrator can set
 *   (the least for the wait, whose longest is @longest_wait_s)
 * @searches_today, @fetches_today: its use this UTC day
 * @fetching: how many of its files are being fetched, or wait to be
 * @quota_left, @quota_day, @quota_read_us: the quota last read (-1 and 0
 *   when none was)
 * @trouble: (nullable): why it is not asked now although it is on, a
 *   sentence or two
 * @trouble_until_us: until when, 0 for until a person acts
 * @refusal, @refused_us: (nullable): its last refusal, and when
 * @installed_by, @installed_us: who installed it, and when
 * @read: its definition could be read, so that its kind, its terms and the
 *   rest that comes of them are known
 * @revision: up by one with another host or another text of its definition
 */
typedef struct
{
	gint64              id;
	gchar              *definition_id;
	gchar              *name;
	gint                version;
	gchar              *description;
	gint                shipped_version;
	gboolean            newer;
	gboolean            usable;
	gboolean            read;
	gchar              *problem;
	AxisDefSourceKind   kind;
	AxisDefSourceTerms  terms;
	gchar              *terms_address;
	gchar              *terms_says;
	gchar              *hosts;
	gboolean            host_setting;
	gchar              *host;
	gchar              *host_help;
	gchar              *host_status;
	gchar              *host_status_says;
	gchar              *needs;
	gboolean            needs_word;
	gboolean            takes_key;
	gboolean            key_set;
	gchar              *key_label;
	gchar              *key_address;
	gboolean            key_paid;
	gchar              *contact_hosts;
	gchar              *contact;
	gboolean            takes_md5;
	guint               search_requests;
	gboolean            enabled;
	gchar              *enabled_by;
	gint64              enabled_us;
	guint               searches_minute;
	guint               searches_day;
	guint               fetches_minute;
	guint               fetches_day;
	guint               wait_s;
	AxisBooksSourceLimits own;
	guint               longest_wait_s;
	guint               searches_today;
	guint               fetches_today;
	guint               fetching;
	gint64              quota_left;
	gint64              quota_day;
	gint64              quota_read_us;
	gchar              *trouble;
	gint64              trouble_until_us;
	gchar              *refusal;
	gint64              refused_us;
	gchar              *installed_by;
	gint64              installed_us;
	gint                revision;
} AxisBooksSourceInfo;

void
axis_books_source_info_free(AxisBooksSourceInfo *info);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksSourceInfo, axis_books_source_info_free)

/* Every installed source, by name (element-type AxisBooksSourceInfo): not IRC,
 * which is built into Axis (axis-books-irc.h). */
gboolean
axis_books_sources_list(
	AxisBooks  *books,
	GPtrArray **sources,
	GError    **error
);

/* The definitions that Axis ships and that are not installed, by name
 * (element-type AxisBooksSourceInfo): each with what its definition says, and
 * nothing more. */
gboolean
axis_books_sources_list_shipped(
	AxisBooks  *books,
	GPtrArray **sources,
	GError    **error
);

/* The text of the definition @definition_id that Axis ships, for
 * axis_books_sources_install(); %NULL for none.  Static. */
const gchar *
axis_books_sources_shipped_text(const gchar *definition_id);

/* Fails with %AXIS_BOOKS_ERROR_NOT_FOUND. */
gboolean
axis_books_sources_get(
	AxisBooks            *books,
	gint64                id,
	AxisBooksSourceInfo **source,
	GError              **error
);

/**
 * axis_books_sources_install:
 * @data: the definition's text
 * @user: (nullable): who
 * @id: (out) (optional): its row
 *
 * Installs a definition, or replaces the installed one of the same id with
 * it.  An installed source is off: replacing its definition with another
 * text switches it off, since what was confirmed is not what it says now;
 * its host and its limits stay, and so does its key unless the hosts that it
 * would be sent to are other ones (the hosts listed, or listed against a
 * setting).  What it found before is forgotten.  Fails with
 * %AXIS_BOOKS_ERROR_INVALID when it is not a definition, not one this
 * version of Axis can use, or one whose id begins with
 * %AXIS_BOOKS_SOURCE_OWN_PREFIX, or with %AXIS_BOOKS_SOURCE_SHIPPED_PREFIX
 * and is not the text that Axis ships under that id, saying why.
 */
gboolean
axis_books_sources_install(
	AxisBooks    *books,
	const gchar  *data,
	gsize         length,
	const gchar  *user,
	gint64       *id,
	GError      **error
);

/* Removes a source, its key and what it found; a fetch of it in hand
 * fails, as one does when the source is switched off or changed. */
gboolean
axis_books_sources_remove(
	AxisBooks  *books,
	gint64      id,
	GError    **error
);

/* Sets the host of a source whose definition leaves it to a setting
 * (axis_def_source_host_clean()); "" or %NULL empties it, which switches the
 * source off.  A new host is asked at once: a rest ends, and what was found
 * at the old one is forgotten.  The same host again changes nothing of that.
 * The key stays: the administrator typed the host.
 *
 * @revision: the source's revision as the person saw it (-1: none looked):
 * of another one, nothing is set and %AXIS_BOOKS_ERROR_REFUSED says that the
 * source was changed meanwhile.  The same of axis_books_sources_set_key() and
 * axis_books_sources_set_limits(). */
gboolean
axis_books_sources_set_host(
	AxisBooks    *books,
	gint64        id,
	gint64        revision,
	const gchar  *host,
	GError      **error
);

/* Sets the key of a source that takes one: 1 to 200 printable characters
 * without a space; "" or %NULL removes it, which switches the source off.  A
 * new key ends the stop after a refused one. */
gboolean
axis_books_sources_set_key(
	AxisBooks    *books,
	gint64        id,
	gint64        revision,
	const gchar  *key,
	GError      **error
);

gboolean
axis_books_sources_set_limits(
	AxisBooks                    *books,
	gint64                        id,
	gint64                        revision,
	const AxisBooksSourceLimits  *limits,
	GError                      **error
);

/**
 * axis_books_sources_set_enabled:
 * @confirmed: (nullable): the source's name as a person confirmed it: needed
 *   to switch on a source whose terms do not permit automated clients, or do
 *   not say (axis_books_source_terms_need_word())
 * @user: (nullable): who
 *
 * Switches a source on, recording who and when, or off.  Fails with
 * %AXIS_BOOKS_ERROR_INVALID, and leaves it off, while its host, its key or the
 * contact address that it asks for is not set or its definition cannot be used,
 * and with
 * %AXIS_BOOKS_ERROR_REFUSED without the confirmation it needs.
 */
gboolean
axis_books_sources_set_enabled(
	AxisBooks    *books,
	gint64        id,
	gboolean      enabled,
	const gchar  *confirmed,
	const gchar  *user,
	GError      **error
);

/* Whether a source of such terms is switched on only with its name
 * confirmed. */
gboolean
axis_books_source_terms_need_word(AxisDefSourceTerms terms);

/* ── A book's search, and a release (axis-books-search.c) ───────── */

/**
 * AxisBooksSourceFacts:
 * @title, @authors, @format, @language: as the source states them
 *   (@authors, @language nullable; the language as an ISO 639-1 code where
 *   Axis knows it)
 * @waits: (nullable): why its file is not fetched now: no source can give it,
 *   or it failed a while ago
 * @waits_until_us: with @waits: from when it is, 0 when that is not known
 *
 * What a direct source says of a release, by its id.
 */
typedef struct
{
	gchar          *title;
	gchar          *authors;
	AxisBookFormat  format;
	gchar          *language;
	gchar          *waits;
	gint64          waits_until_us;
} AxisBooksSourceFacts;

/* Whether a source that is searched is on. */
gboolean
axis_books_sources_usable(
	AxisBooks  *books,
	gboolean   *usable,
	GError    **error
);

/**
 * axis_books_sources_search:
 * @title, @author, @isbn: the book's (@author and @isbn nullable)
 * @by_hand: a manual search: IRC's channel is asked at once when no list is
 *   kept, and answers later (AxisIndexerSearchPart.later)
 * @person: a person's search (a manual one, or Search now)
 * @result: (out): a part for each source that is on, and the releases
 * @facts: (out): (element-type gint64 AxisBooksSourceFacts): what the
 *   sources say of each release
 *
 * Asks every source that is on, one after the other, within its limits; one
 * that rests, whose limit for the day is reached, or whose turn would come
 * later than %AXIS_BOOKS_SOURCE_PATIENCE_MS, is passed over with the reason.
 * %FALSE only for a database error or cancellation.
 */
gboolean
axis_books_sources_search(
	AxisBooks                 *books,
	gint64                     book_id,
	const gchar               *title,
	const gchar               *author,
	const gchar               *isbn,
	gboolean                   by_hand,
	gboolean                   person,
	GCancellable              *cancellable,
	AxisIndexerSearchResult  **result,
	GHashTable               **facts,
	GError                   **error
);

/* AxisAcquireOwnSources.reference() and live().  A reference is refused for
 * what the sources say, and not for a wait after a failure: a search keeps to
 * that, and a person who grabs the release does not have to. */
gboolean
axis_books_sources_reference(
	AxisBooks  *books,
	gint64      release_id,
	gchar     **reference,
	gboolean   *expired,
	gchar     **problem,
	GError    **error
);

gboolean
axis_books_sources_live(
	AxisBooks     *books,
	const GArray  *ids,
	GHashTable   **live,
	GError       **error
);

/* ── The fetch (axis-books-source-fetch.c) ──────────────────────── */

/* The work of the job %AXIS_BOOKS_FETCH_KIND: the fetch its payload names
 * ("fetch").  How it ended is on its row, whatever it was; the job fails
 * only for a database error or when it was stopped. */
gboolean
axis_books_sources_run_fetch(
	AxisBooks       *books,
	AxisJobContext  *context,
	GError         **error
);

/* Every minute, with the follow-up: fetches that no job will finish fail;
 * the folders of fetches whose download is done with are removed; what
 * searches found and counted long ago is forgotten. */
gboolean
axis_books_sources_tidy(
	AxisBooks  *books,
	GError    **error
);

/* ── The page and the notices (axis-books-source-page.c) ────────── */

/* Book sources, for administrators; a source's place on it is
 * "source-<id>". */
#define AXIS_BOOKS_SOURCES_PATH "/books/sources"

void
axis_books_sources_register(
	AxisBooks *self,
	AxisWeb   *web
);

/*
 * The sources that need a person, for "Needs attention": one that is on and
 * refused its key, answered with a browser challenge, or whose host does not
 * answer as it does, until it answers again (or is switched off, removed or
 * changed); and one whose files or searches of the day, or whose quota, are
 * used up, while a book waits for it.  One notice for each source, which links
 * to its place on the page.
 */
gboolean
axis_books_sources_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
);

G_END_DECLS

#endif /* AXIS_BOOKS_SOURCE_H */
