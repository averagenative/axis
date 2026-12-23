/*
 * axis-books-source-private.h - what the two files of the direct sources
 * share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_BOOKS_SOURCE_PRIVATE_H
#define AXIS_BOOKS_SOURCE_PRIVATE_H

#include "core/axis-http.h"
#include "modules/books/axis-books-private.h"
#include "modules/books/axis-books-source.h"

G_BEGIN_DECLS

struct _AxisBooksSources
{
	AxisDownloads         *downloads;	/* owned reference, nullable */
	AxisDownloadKindInfo   kind;	/* registered with @downloads; its data is the books */
	gboolean               registered;
	GMutex                 lock;
	AxisBooksSourceTuning  tuning;	/* (lock) */
	GCancellable          *stopping;	/* (lock) replaced at a start */
	struct _AxisBooksIrcMemory *irc;	/* owned: the visit in hand (axis-books-irc.c) */
};

struct _AxisBooksIrcMemory *
axis_books_irc_memory_new(void);

void
axis_books_irc_memory_free(struct _AxisBooksIrcMemory *memory);

/* A source as it is run: its row, its definition and its use now. */
typedef struct
{
	gint64         id;
	gchar         *definition_id;
	gchar         *name;
	gint           version;
	gboolean       irc;	/* the IRC source, built into Axis: it has no definition */
	gchar         *nickname;	/* nullable: IRC's */
	AxisDefSource *def;	/* nullable: it cannot be read any more, or is IRC */
	gchar         *problem;	/* nullable: why it cannot be used */
	gboolean       enabled;
	gchar         *enabled_by;
	gint64         enabled_us;
	gchar         *host;	/* nullable */
	gchar         *key;	/* nullable, a secret */
	gchar         *contact;	/* nullable: the contact address, of a source that asks for one */
	gint           revision;	/* of its host and its definition's text, together */
	guint          searches_minute;
	guint          searches_day;
	guint          fetches_minute;
	guint          fetches_day;
	guint          wait_s;
	guint          searches_today;
	guint          fetches_today;
	guint          fetching;	/* files being fetched, or that wait to be */
	gint64         quota_left;	/* -1: none read */
	gint64         quota_day;
	gint64         quota_read_us;
	gchar         *last_rest;	/* nullable: why it rests, or rested and has not answered since */
	gchar         *rest_reason;	/* nullable: it rests now */
	gint64         rest_until_us;	/* 0: until a person acts */
	gchar         *refusal;
	gint64         refused_us;
	gchar         *installed_by;
	gint64         installed_us;
	gint64         day_ends_us;	/* the end of this UTC day */
	gint64         now_us;	/* the database's clock */
} AxisBooksSource;

void
axis_books_source_free(AxisBooksSource *source);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksSource, axis_books_source_free)

/* Has @source rest no more once its rest is over: it answered again. */
gboolean
axis_books_source_note_answer(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	GError                **error
);

/* The sources of @where (a condition on s with $1), by name, IRC last. */
gboolean
axis_books_source_load(
	AxisBooks    *books,
	const gchar  *where,
	const gchar  *param,
	GPtrArray   **sources,
	GError      **error
);

/* Whether @source may be asked now for a search or (@fetch) a file; if not,
 * *@why (a sentence or two) and *@until_us (0: until a person acts, or not
 * known). */
gboolean
axis_books_source_ready(
	const AxisBooksSource *source,
	gboolean               fetch,
	gchar                **why,
	gint64                *until_us
);

/* Where @source's definition is run (borrowed from @source). */
void
axis_books_source_site(
	const AxisBooksSource *source,
	GCancellable          *cancellable,
	AxisDefSourceSite     *site
);

/**
 * axis_books_source_reserve:
 * @patience_ms: (inout) (nullable): how long it may wait for its turn, less
 *   what it waited; %NULL: as long as it takes
 * @use_id: (out): the row of the use
 * @why: (out): why it may not be used now, when it may not
 *
 * One use of @source, counted: a search or (@fetch) a file for @book_id.
 * Waits while its limit a minute is reached, but no longer than @patience_ms;
 * its limit a day refuses.  %FALSE only for a database error or cancellation.
 */
gboolean
axis_books_source_reserve(
	AxisBooks        *books,
	AxisBooksSource  *source,
	gboolean          fetch,
	gint64            book_id,
	gint64           *patience_ms,
	GCancellable     *cancellable,
	gint64           *use_id,
	gchar           **why,
	GError          **error
);

/**
 * AxisBooksAskFor:
 * @AXIS_BOOKS_ASK_SEARCH: a search's page
 * @AXIS_BOOKS_ASK_STEP: a step before the file: a page, or a redirect
 * @AXIS_BOOKS_ASK_FILE: the file
 *
 * What a request asks a source for: how long it may take, and what its
 * failure says.
 */
typedef enum
{
	AXIS_BOOKS_ASK_SEARCH,
	AXIS_BOOKS_ASK_STEP,
	AXIS_BOOKS_ASK_FILE
} AxisBooksAskFor;

/**
 * AxisBooksSourceAsk:
 * @what: what for
 * @host, @path: what to ask, over https
 * @bare: the address an answer gave: no redirect followed, no header sent
 * @redirect: a redirect is expected: it is not followed, and fails the
 *   request with %AXIS_HTTP_ERROR_REDIRECT and its address in the response
 * @max_bytes: the most taken
 * @take, @take_data: (nullable): takes a file's body
 * @patience_ms: (nullable): as axis_books_source_reserve()'s
 *
 * One request to a source.
 */
typedef struct
{
	AxisBooksAskFor   what;
	const gchar      *host;
	const gchar      *path;
	gboolean          bare;
	gboolean          redirect;
	gsize             max_bytes;
	AxisHttpTakeFunc  take;
	gpointer          take_data;
	gint64           *patience_ms;
} AxisBooksSourceAsk;

/* Makes one request, no sooner than the source's wait after the last one,
 * and only while the source is on and is what @source was loaded as.  A source
 * that asks for a contact address is asked only while one is set, as it is
 * then, and it is told to those of its hosts that ask for it, never to an
 * address that an answer gave (@bare).  On failure *@error is the HTTP
 * client's, or %AXIS_BOOKS_ERROR_REFUSED with a sentence when nothing was sent:
 * the source was switched off, removed or changed meanwhile, its contact
 * address was taken away, or its turn comes later than the patience lasts.  Any
 * other is the database's. */
gboolean
axis_books_source_ask(
	AxisBooks                 *books,
	const AxisBooksSource     *source,
	const AxisBooksSourceAsk  *ask,
	GCancellable              *cancellable,
	GBytes                   **body,
	AxisHttpResponse          *response,
	GError                   **error
);

/* Whether @source is on and still what it was loaded as: *@why, a sentence,
 * when it is not. */
gboolean
axis_books_source_still(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gchar                 **why,
	GError                **error
);

/**
 * AxisBooksSourceFault:
 * @release: the release is at fault, not the source
 * @here: neither is: Axis's own disk or outbound interface
 * @counts: with neither of the two: a failure of the source that concerns
 *   this file (a server error, an answer that lacks its part, a page in place
 *   of the file, a file that broke off), which counts against the release
 * @reason: (nullable) (static): the source rests for it (book_source's
 *   rest_reason)
 * @rest_s: for how long, 0 until a person acts
 * @text: what happened, a sentence
 *
 * What went wrong with an answer.
 */
typedef struct
{
	gboolean     release;
	gboolean     here;
	gboolean     counts;
	const gchar *reason;
	gint64       rest_s;
	gchar       *text;
} AxisBooksSourceFault;

void
axis_books_source_fault_clear(AxisBooksSourceFault *fault);

/* @text (transfer full) with @source's key blanked out, in any case of letters:
 * what the source said, or an address that it gave, may hold it, and no text
 * that is kept or logged does (add-books-module, 12.5). */
gchar *
axis_books_source_without_key(
	const AxisBooksSource *source,
	gchar                 *text
);

/* The same for @fault's text, in place. */
void
axis_books_source_fault_blank(
	const AxisBooksSource *source,
	AxisBooksSourceFault  *fault
);

/* What a request that failed means: for a search a redirect elsewhere, or a
 * page that is not there, is a host that is not the source's; for a file it is
 * the release's.  @reached: the source answered another request of the same
 * fetch, so that a connection that fails now says something of this file.
 * @bare: @host is an address that the source gave, which a person cannot set:
 * the words name it as the place that the source sent Axis to, and a redirect
 * from it is the source's fault. */
void
axis_books_source_fault_of(
	const AxisBooksSource   *source,
	const gchar             *host,
	const AxisHttpResponse  *response,
	const GError            *failure,
	AxisBooksAskFor          what,
	gboolean                 reached,
	gboolean                 bare,
	AxisBooksSourceFault    *fault
);

/* A redirect that the definition expects, and that gives no address that can
 * be used (@problem says why, @elsewhere names the host that is not one of the
 * source's, when that is it): the source's own answer, which counts against
 * the release and rests the source. */
void
axis_books_source_fault_of_address(
	const AxisBooksSource  *source,
	const gchar            *elsewhere,
	const gchar            *problem,
	AxisBooksSourceFault   *fault
);

/* How long a request of @what may take in all, and how long its server may
 * send nothing: a page has the whole of its time to begin, a file does not. */
void
axis_books_source_deadlines(
	AxisBooksAskFor                what,
	const AxisBooksSourceTuning   *tuning,
	guint                         *timeout_ms,
	guint                         *idle_ms
);

/* What an answer that was not read, or that means something, means.
 * %FALSE when it was read and means nothing. */
gboolean
axis_books_source_fault_of_answer(
	const AxisBooksSource  *source,
	const gchar            *host,
	AxisDefVerdict          verdict,
	AxisDefMeaning          means,
	AxisBooksSourceFault   *fault
);

/* What a page that came in place of a file means, by its start @text: what
 * the definition says of such an answer, a browser challenge, or an answer
 * that is not the source's.  @bare: from an address that the source gave. */
void
axis_books_source_fault_of_page(
	const AxisBooksSource  *source,
	const gchar            *host,
	gboolean                bare,
	const gchar            *text,
	AxisBooksSourceFault   *fault
);

/* Has @source rest for @fault, when it says so, and keeps its words as the
 * source's last refusal; but never in place of a rest in force that lasts as
 * long or longer, nor for a host or a definition it no longer has. */
gboolean
axis_books_source_note(
	AxisBooks                   *books,
	const AxisBooksSource       *source,
	const AxisBooksSourceFault  *fault,
	GError                     **error
);

/* The quota an answer gave (-1: not said); none left has the source rest
 * until it renews. */
gboolean
axis_books_source_note_quota(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  left,
	gint64                  a_day,
	GError                **error
);

/* One of @cancellable and the daemon's stop, linked: cancelled with either.
 * Free with axis_books_source_unlink(). */
typedef struct
{
	GCancellable *both;
	GCancellable *one;
	GCancellable *stopping;
	gulong        one_handler;
	gulong        stop_handler;
} AxisBooksSourceLink;

void
axis_books_source_link(
	AxisBooks            *books,
	GCancellable         *cancellable,
	AxisBooksSourceLink  *link
);

void
axis_books_source_unlink(AxisBooksSourceLink *link);

/* Waits @ms, or until @cancellable: %FALSE when it was cancelled. */
gboolean
axis_books_source_sleep(
	GCancellable *cancellable,
	gint64        ms
);

/* The functions of the built-in client (axis-books-source-fetch.c). */
void
axis_books_source_kind_fill(
	AxisDownloadKindInfo *kind,
	AxisBooks            *books
);

/* The downloads layer looks at the built-in client now, not at its next
 * turn. */
void
axis_books_source_poll(AxisBooks *books);

/**
 * AxisBooksTaking:
 *
 * A file that comes by no HTTP (from a bot of the IRC source): it goes through
 * the steps of a file of any direct source.  It is written under a temporary
 * name in the fetch's own folder, its first bytes and its size are looked at,
 * and it is read once by the reader of its format before it gets its name.
 */
typedef struct _AxisBooksTaking AxisBooksTaking;

/**
 * AxisBooksTakingFor:
 * @from: who gives it, for the words
 * @size: how large it was offered
 * @fields: "title" and "authors", which name it
 */
typedef struct
{
	gint64          fetch_id;
	gint64          volume_id;
	const gchar    *from;
	AxisBookFormat  format;
	gint64          size;
	gint64          max_bytes;
	GHashTable     *fields;
} AxisBooksTakingFor;

/* Whether the disk can take a file of @need bytes now, as it is asked before
 * anyone is asked for the file; no hold on the disk is kept. */
gboolean
axis_books_taking_prove(
	AxisBooks  *books,
	gint64      volume_id,
	gint64      need,
	gchar     **why
);

/* The volume's guard, the folder and the file; %NULL with why not, which is
 * Axis's own fault. */
AxisBooksTaking *
axis_books_taking_new(
	AxisBooks                 *books,
	const AxisBooksTakingFor  *what,
	gchar                    **why
);

/* How many bytes are still to come. */
gint64
axis_books_taking_missing(const AxisBooksTaking *taking);

/* %FALSE with why, and whether that is the disk's fault (@here) and not the
 * file's. */
gboolean
axis_books_taking_take(
	AxisBooksTaking  *taking,
	const guint8     *data,
	gsize             length,
	gchar           **why,
	gboolean         *here
);

/* The file as a whole, once it is there. */
gboolean
axis_books_taking_check(
	AxisBooksTaking  *taking,
	gchar           **why,
	gboolean         *here
);

/* It gets its name.  %FALSE with why: the disk's fault. */
gboolean
axis_books_taking_keep(
	AxisBooksTaking  *taking,
	AxisBookFormat   *format,
	gint64           *bytes,
	gchar           **why
);

/* A file that was not kept goes, with its folder. */
void
axis_books_taking_free(AxisBooksTaking *taking);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksTaking, axis_books_taking_free)

/* The columns of a release or a fetch that hold its fields, and back. */
gchar *
axis_books_source_fields_text(GHashTable *fields);

GHashTable *
axis_books_source_fields_read(const gchar *text);

/* The outbound interface's problem, a sentence fragment, when it keeps Axis
 * from sending anything to a source; or %NULL. */
gchar *
axis_books_source_interface_problem(void);

/* "2026-12-23 00:00 UTC" */
gchar *
axis_books_source_when_text(gint64 us);

/**
 * AxisBooksSourceWay:
 * @source: borrowed
 * @ready: a file can be asked of it now; if not, @why and @until_us
 *   (axis_books_source_ready())
 */
typedef struct
{
	AxisBooksSource *source;
	gboolean         ready;
	gchar           *why;
	gint64           until_us;
} AxisBooksSourceWay;

/**
 * AxisBooksSourceWays:
 * @desks: (element-type AxisBooksSource): the sources that fetch by an MD5
 *   and are on
 * @ways: (element-type AxisBooksSourceWay): those, for a file whose MD5 is
 *   known, and last the source that listed it
 * @failed: (element-type utf8 utf8): "<source> <file key>" of each way that
 *   failed by the release's fault within %AXIS_BOOKS_SOURCE_BLAME_S
 *
 * How the files that one source listed can be had now.
 */
typedef struct
{
	GPtrArray  *desks;
	GPtrArray  *ways;
	GHashTable *failed;
} AxisBooksSourceWays;

/* The ways to the files that @own (borrowed) listed: to @file_key, or to all
 * those of the search @use_id. */
AxisBooksSourceWays *
axis_books_source_ways_new(
	AxisBooks        *books,
	AxisBooksSource  *own,
	const gchar      *file_key,
	gint64            use_id,
	GError          **error
);

void
axis_books_source_ways_free(AxisBooksSourceWays *ways);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooksSourceWays, axis_books_source_ways_free)

/* Whether @way is one for @file_key: not for a file without an MD5 when it
 * takes one, and not one that failed by the release's fault, unless every
 * way did (the release is then the blocklist's to hold, and one that a person
 * took off it is asked for again). */
gboolean
axis_books_source_ways_count(
	const AxisBooksSourceWays *ways,
	guint                      way,
	const gchar               *file_key
);

/* Whether one of its ways can give @file_key now; if not, what it waits for:
 * the way that can first. */
gboolean
axis_books_source_ways_ready(
	const AxisBooksSourceWays  *ways,
	const gchar                *file_key,
	const gchar               **why,
	gint64                     *until_us
);

/* Settles what a source said of @result in Axis's words: its format's name,
 * and its language's code when Axis knows it.  %FALSE for one that states a
 * format that is no ebook's Axis takes (a comic, an audio book, an archive):
 * it is left out, like an indexer's result of another category. */
gboolean
axis_books_source_take_result(AxisDefSourceResult *result);

G_END_DECLS

#endif /* AXIS_BOOKS_SOURCE_PRIVATE_H */
