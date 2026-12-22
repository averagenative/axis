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
};

/* A source as it is run: its row, its definition and its use now. */
typedef struct
{
	gint64         id;
	gchar         *definition_id;
	gchar         *name;
	gint           version;
	AxisDefSource *def;	/* nullable: it cannot be read any more */
	gchar         *problem;	/* nullable: why it cannot be used */
	gboolean       enabled;
	gchar         *enabled_by;
	gint64         enabled_us;
	gchar         *host;	/* nullable */
	gchar         *key;	/* nullable, a secret */
	guint          searches_minute;
	guint          searches_day;
	guint          fetches_minute;
	guint          fetches_day;
	guint          wait_s;
	guint          searches_today;
	guint          fetches_today;
	gint64         quota_left;	/* -1: none read */
	gint64         quota_day;
	gint64         quota_read_us;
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

/* The sources of @where (a condition on s with $1), by name. */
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
 * @use_id: (out): the row of the use
 * @why: (out): why it may not be used now, when it may not
 *
 * One use of @source, counted: a search or (@fetch) a file for @book_id.
 * Waits while its limit a minute is reached; its limit a day refuses.
 * %FALSE only for a database error or cancellation.
 */
gboolean
axis_books_source_reserve(
	AxisBooks        *books,
	AxisBooksSource  *source,
	gboolean          fetch,
	gint64            book_id,
	GCancellable     *cancellable,
	gint64           *use_id,
	gchar           **why,
	GError          **error
);

/**
 * AxisBooksSourceAsk:
 * @host, @path: what to ask, over https
 * @bare: the address an answer gave: no redirect followed, no header sent
 * @max_bytes: the most taken
 * @take, @take_data: (nullable): takes a file's body
 * @file: the file's deadlines, not a page's
 *
 * One request to a source.
 */
typedef struct
{
	const gchar      *host;
	const gchar      *path;
	gboolean          bare;
	gboolean          file;
	gsize             max_bytes;
	AxisHttpTakeFunc  take;
	gpointer          take_data;
} AxisBooksSourceAsk;

/* Makes one request, no sooner than the source's wait after the last one.
 * On failure *@error is the HTTP client's. */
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

/**
 * AxisBooksSourceFault:
 * @release: the release is at fault, not the source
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
	const gchar *reason;
	gint64       rest_s;
	gchar       *text;
} AxisBooksSourceFault;

void
axis_books_source_fault_clear(AxisBooksSourceFault *fault);

/* What a request that failed means: for a @search a redirect elsewhere is a
 * host that is not the source's; for a file it is the release's. */
void
axis_books_source_fault_of(
	const AxisBooksSource   *source,
	const gchar             *host,
	const AxisHttpResponse  *response,
	const GError            *failure,
	gboolean                 search,
	AxisBooksSourceFault    *fault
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

/* Has @source rest for @fault, when it says so, and keeps its words as the
 * source's last refusal. */
gboolean
axis_books_source_note(
	AxisBooks                   *books,
	gint64                       source_id,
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

/* The columns of a release or a fetch that hold its fields, and back. */
gchar *
axis_books_source_fields_text(GHashTable *fields);

GHashTable *
axis_books_source_fields_read(const gchar *text);

/* A source that fetches by an MD5 and can now, or %NULL: how a file whose
 * MD5 another source listed is had first. */
gboolean
axis_books_source_by_md5(
	AxisBooks        *books,
	AxisBooksSource **source,
	GError          **error
);

/* Settles what a source said of @result in Axis's words: its format's name,
 * and its language's code when Axis knows it.  %FALSE for one that states a
 * format that is no ebook's Axis takes (a comic, an audio book, an archive):
 * it is left out, like an indexer's result of another category. */
gboolean
axis_books_source_take_result(AxisDefSourceResult *result);

G_END_DECLS

#endif /* AXIS_BOOKS_SOURCE_PRIVATE_H */
