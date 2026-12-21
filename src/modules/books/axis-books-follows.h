/*
 * axis-books-follows.h - a followed series and a followed author: what a
 * follow adds now and later, and the Series and Authors pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-books-module, stages 4 and 5, design.md section 2, tasks 6.1, 6.2
 * and 7.1.)  Not the follow-up of a book's downloads, which is
 * axis-books-follow.c.
 *
 * A follow is a row of book_follow, kept by Hardcover's key of its series
 * or author (the only provider that lists a series' works and an author's):
 *  - A series: following it adds each main book of it (a whole-number place,
 *    not a compilation, not a part of a book, the first and most read at its
 *    place) that Axis does not manage, with the follow's format profile and
 *    library folder; with "Only main books" off, every work of it.  Every
 *    work it met is a row of book_follow_work, with what it did and why, so
 *    that it never adds a book twice and never adds again a book a person
 *    removed or stopped.  A work left out for a reason that may change (it
 *    is skipped, or waits for its date) is weighed again at each read; what
 *    was taken, managed already, first published before the follow, or left
 *    unticked by a person is final.  No follow adds a work that a person
 *    removed from Books, nor one that is the same book (by its title and
 *    author) as a book Axis manages or one a person removed.
 *  - An author: "Only new books" adds nothing at once; "All books" adds
 *    what a person left ticked in the review (axis_books_author_review()).
 *    After that both add, as a refresh finds them, the author's works first
 *    published on or after the day of the follow, in a language the profile
 *    takes (or, with a profile that takes any, the author's own language),
 *    that are neither a compilation, a part of a book, a summary or a
 *    guide, nor in the library already.  A work whose date does not yet say
 *    whether it is before or after that day waits for it.
 *  - A follow is kept, with the person's choice, before its start adds
 *    anything: a start cut short (an error, a restart) is finished as
 *    chosen by the next refresh, Read it again now, or following again.
 *  - The refresh (the job books.refresh-follows, every hour, for at most a
 *    minute a run) reads each follow once a day (books.refresh_follows),
 *    the least recently read first, and asks Hardcover within a share of its
 *    day (books.provider_budget), which caps the refresh only: when the
 *    share is used up the follows left wait for the next day, and one that
 *    needed more than was left waits for the next UTC day without holding
 *    up the others.  A follow whose own read failed three times in a row
 *    (its series or author not found, or a failure while Hardcover answered
 *    other follows) is a notice that links to its page; a failure that is
 *    Hardcover's for every follow (no sign-in, switched off, down) is not.
 *  - A work the provider no longer lists stays managed; its page says so.
 *    Removing a follow removes no book, unless the person ticks "Also
 *    remove the books it added that have no file".
 */

#ifndef AXIS_BOOKS_FOLLOWS_H
#define AXIS_BOOKS_FOLLOWS_H

#include <gio/gio.h>

#include "modules/books/axis-books.h"
#include "web/axis-web.h"
#include "web/axis-web-attention.h"

G_BEGIN_DECLS

#define AXIS_BOOKS_FOLLOWS_KIND            "books.refresh-follows"
#define AXIS_BOOKS_FOLLOWS_SCHEDULE        "books.refresh-follows"
#define AXIS_BOOKS_FOLLOWS_INTERVAL_S      3600

/* The longest a run of the refresh reads follows; the follows left are
 * read by the next run. */
#define AXIS_BOOKS_FOLLOWS_RUN_BUDGET_S    60

/* The share of Hardcover's day for the refresh of follows, and how often a
 * follow is read again. */
#define AXIS_BOOKS_SETTING_PROVIDER_BUDGET "books.provider_budget"
#define AXIS_BOOKS_SETTING_REFRESH_FOLLOWS "books.refresh_follows"

#define AXIS_BOOKS_SERIES_PATH             "/books/series"
#define AXIS_BOOKS_AUTHORS_PATH            "/books/authors"

/* A follow's own page: /books/follows/<id>, where its notice and its books'
 * pages link. */
#define AXIS_BOOKS_FOLLOW_PATH             "/books/follows"

/* Refreshes that failed in a row before the follow is a notice. */
#define AXIS_BOOKS_FOLLOW_NOTICE_AFTER     3

/* The most follows of one kind the Series or Authors page shows with
 * their books (the others are listed by name, each linking to its own
 * page), the most it lists at all, and the works of a follow shown. */
#define AXIS_BOOKS_FOLLOWS_SHOWN           200
#define AXIS_BOOKS_FOLLOWS_LISTED          10000
#define AXIS_BOOKS_FOLLOW_WORKS_SHOWN      500

typedef enum
{
	AXIS_BOOKS_FOLLOW_SERIES,
	AXIS_BOOKS_FOLLOW_AUTHOR
} AxisBooksFollowKind;

/**
 * AxisBooksFollowSpec:
 * @kind: a series or an author
 * @target_id: the series (meta_book_series) or the author (meta_book_author)
 * @all: (an author) "All books": @picked are added now
 * @main_only: (a series) "Only main books"
 * @profile_id: the format profile of the books it adds; 0 for the first
 * @root_id: their library folder; 0 for none
 * @listed: (nullable) (element-type gint64): with @all, the works the
 *   review listed (each must be one the store credits to the author)
 * @picked: (nullable) (element-type gint64): with @all, the works a person
 *   left ticked in the review; each must be listed and not managed
 */
typedef struct
{
	AxisBooksFollowKind  kind;
	gint64               target_id;
	gboolean             all;
	gboolean             main_only;
	gint64               profile_id;
	gint64               root_id;
	GArray              *listed;
	GArray              *picked;
} AxisBooksFollowSpec;

/**
 * axis_books_follow_start:
 * @user: who follows (for History)
 * @follow_id: (out): the new follow
 * @added: (out): how many books it added now
 *
 * A person follows: Hardcover is asked now (a person's question, outside the
 * refresh's share), the follow is kept with the person's choice in one
 * transaction, and what it takes is added.  Fails with
 * %AXIS_BOOKS_ERROR_EXISTS when it is followed already,
 * %AXIS_BOOKS_ERROR_INVALID when Hardcover has no key of it or a choice is
 * not one there is, and as the metadata layer fails (not signed in, the
 * day's budget used up, an answer that cannot be read): nothing is kept
 * then.  A failure while its books are added leaves the follow kept
 * (*@follow_id set), its start to be finished as chosen by the next
 * refresh, Read it again now, or following it again, which then finishes
 * it instead of failing as followed already.
 */
gboolean
axis_books_follow_start(
	AxisBooks                  *self,
	const AxisBooksFollowSpec  *spec,
	const gchar                *user,
	gint64                     *follow_id,
	guint                      *added,
	GError                    **error
);

/**
 * axis_books_follow_remove:
 * @remove_books: also remove the books it added that have nothing anywhere
 *   (axis_books_remove_bare(): no file in any state, none in a Calibre
 *   library, nothing handed over, no download, search or import under way)
 *   and that no other follow met
 * @removed: (out) (optional): how many books were removed
 *
 * Ends a follow.  The books it added stay managed unless @remove_books.
 */
gboolean
axis_books_follow_remove(
	AxisBooks    *self,
	gint64        follow_id,
	gboolean      remove_books,
	const gchar  *user,
	guint        *removed,
	GError      **error
);

/* A person's "Read it again now": the follow @follow_id is read now,
 * outside the refresh's share, and what it takes is added. */
gboolean
axis_books_follow_refresh_now(
	AxisBooks    *self,
	gint64        follow_id,
	const gchar  *user,
	guint        *added,
	GError      **error
);

typedef struct
{
	guint refreshed;	/* follows read */
	guint failed;		/* follows whose read failed */
	guint added;		/* books added */
	guint waiting;		/* follows due that wait for the next day's share */
	guint left;		/* follows due left to the next run (its time used up) */
} AxisBooksFollowsReport;

/* The job's work: the follows that are due, the least recently read
 * first, within the share of the provider's day and the run's time. */
gboolean
axis_books_follows_refresh(
	AxisBooks               *self,
	GCancellable            *cancellable,
	AxisBooksFollowsReport  *report,
	GError                 **error
);

/* For a test: the run's time in microseconds instead of
 * AXIS_BOOKS_FOLLOWS_RUN_BUDGET_S (a negative value: that). */
void
axis_books_follows_test_budget(gint64 budget_us);

/**
 * AxisBooksFollowWork:
 * A work a follow met, or one of the review of "All books".
 * @title_id: the work
 * @title: its title
 * @year: its first year, 0 when not known
 * @future: its first publication is after today
 * @position: (nullable) (a series) its place
 * @book_id: the managed book of it, 0 for none
 * @state: (nullable) what the follow did: "added", "managed", "skipped",
 *   "before", "unticked", "waiting"; %NULL in a review
 * @reason: (nullable) why it is left out (unticked in a review)
 * @gone: the provider no longer lists it
 * @removed: a person removed its book from Books, and none is managed now
 * @book_state: the managed book's state, when @book_id
 */
typedef struct
{
	gint64         title_id;
	gchar         *title;
	gint           year;
	gboolean       future;
	gchar         *position;
	gint64         book_id;
	gchar         *state;
	gchar         *reason;
	gboolean       gone;
	gboolean       removed;
	AxisBookState  book_state;
} AxisBooksFollowWork;

void
axis_books_follow_work_free(AxisBooksFollowWork *work);

/**
 * axis_books_author_review:
 * @author_id: the author (meta_book_author)
 * @profile_id: the format profile the books would have; 0 for the first
 * @name: (out) (transfer full): the author's name
 * @works: (out) (transfer full) (element-type AxisBooksFollowWork): every
 *   work of the author's that Hardcover lists, newest first, with a reason
 *   beside each one Axis would leave out (it is unticked)
 *
 * "All books", before anything is added: Hardcover is asked now (a
 * person's question); nothing is kept but its answer.
 */
gboolean
axis_books_author_review(
	AxisBooks    *self,
	gint64        author_id,
	gint64        profile_id,
	gchar       **name,
	GPtrArray   **works,
	GError      **error
);

/**
 * AxisBooksFollowInfo:
 * A follow as its page shows it.
 */
typedef struct
{
	gint64               id;
	AxisBooksFollowKind  kind;
	gint64               target_id;
	gchar               *name;
	gboolean             all;
	gboolean             main_only;
	gchar               *profile;
	gchar               *root;
	gchar               *followed_by;
	gint64               followed_us;
	gint64               refreshed_us;
	gint64               next_us;
	gint                 failures;
	gchar               *last_error;
	gboolean             started;	/* its start finished */
	GPtrArray           *works;	/* AxisBooksFollowWork: a series' in order, an author's newest first; %NULL
					 * for a follow listed by name only */
	guint                earlier;	/* (an author) works from before the follow, not listed in @works */
} AxisBooksFollowInfo;

void
axis_books_follow_info_free(AxisBooksFollowInfo *info);

/* The follows of @kind, by name: the first AXIS_BOOKS_FOLLOWS_SHOWN each
 * with its works, the others (up to AXIS_BOOKS_FOLLOWS_LISTED) with none
 * (@works %NULL). */
gboolean
axis_books_follows_list(
	AxisBooks            *self,
	AxisBooksFollowKind   kind,
	GPtrArray           **follows,
	GError              **error
);

/* The follow @id with its works, for its own page; *@info %NULL when there
 * is none. */
gboolean
axis_books_follow_get(
	AxisBooks             *self,
	gint64                 id,
	AxisBooksFollowInfo  **info,
	GError               **error
);

/**
 * AxisBooksFollowTarget:
 * A series or an author that may be followed.
 * @id: the series or the author
 * @name: its name
 * @key: (nullable): Hardcover's key of it; %NULL: it cannot be followed
 * @follow_id: its follow, 0 when not followed
 * @books: how many books Axis manages of it
 */
typedef struct
{
	gint64  id;
	gchar  *name;
	gchar  *key;
	gint64  follow_id;
	guint   books;
} AxisBooksFollowTarget;

void
axis_books_follow_target_free(AxisBooksFollowTarget *target);

/* The series (or authors) of the books Axis manages that no follow
 * follows, the most books first: those the page offers to follow. */
gboolean
axis_books_follow_candidates(
	AxisBooks            *self,
	AxisBooksFollowKind   kind,
	GPtrArray           **targets,
	GError              **error
);

/* One series or author, for the form that follows it; *@target %NULL when
 * there is none. */
gboolean
axis_books_follow_target(
	AxisBooks               *self,
	AxisBooksFollowKind      kind,
	gint64                   id,
	AxisBooksFollowTarget  **target,
	GError                 **error
);

/**
 * AxisBooksBookFollows:
 * What a book's page says of follows.
 * @series: (element-type AxisBooksFollowTarget): its series
 * @authors: (element-type AxisBooksFollowTarget): its authors
 * @added_by: (nullable): "the series Saltmere Cycle", the follow that added
 *   it, when it still is
 * @added_by_id: that follow, 0 for none
 * @added_by_kind: its kind
 * @gone: (nullable): the series whose follow met it and that Hardcover no
 *   longer lists it in ("Saltmere Cycle")
 */
typedef struct
{
	GPtrArray           *series;
	GPtrArray           *authors;
	gchar               *added_by;
	gint64               added_by_id;
	AxisBooksFollowKind  added_by_kind;
	gchar               *gone;
} AxisBooksBookFollows;

void
axis_books_book_follows_clear(AxisBooksBookFollows *follows);

gboolean
axis_books_book_follows(
	AxisBooks             *self,
	gint64                 book_id,
	gint64                 title_id,
	AxisBooksBookFollows  *follows,
	GError               **error
);

/* The follows whose refresh failed three times in a row, for "Needs
 * attention". */
gboolean
axis_books_follows_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
);

/* The Series and Authors pages (axis-books-follows-page.c). */
void
axis_books_follows_register(
	AxisBooks *self,
	AxisWeb   *web
);

G_END_DECLS

#endif /* AXIS_BOOKS_FOLLOWS_H */
