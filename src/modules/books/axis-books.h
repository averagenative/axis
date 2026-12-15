/*
 * axis-books.h - the Books module: the books Axis manages for a person,
 * their state, their history and their format profiles
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A book is a work of the metadata layer (meta_title of the kind book, with
 * its people and its editions, meta/axis-meta-book.h) that an administrator
 * added with a format profile and, when there is one, a library folder for
 * Books (the migration books_catalogue).  Its editions are evidence for
 * matching a file later; a book is never an edition, and adding by an ISBN
 * adds the work of that edition (add-books-module, design.md "Adding and
 * following").
 *
 * What stage 1a of add-books-module keeps:
 *
 *  - The module is off until an administrator switches it on.  While it is
 *    off its pages answer 404, Books is not among the media types, and no
 *    books provider is asked (axis_meta_set_kind_enabled()).  Switching it
 *    off removes nothing.
 *  - A book's state is worked out from the facts, never stored: Not out yet
 *    (its first publication is after today), Wanted, or Not monitored.  The
 *    states of a search, a download and an import come with the stages that
 *    search and download (1b and 1c); until then the page says that Axis
 *    does not look for books yet.
 *  - A work is managed at most once (book_title_unique): adding it again,
 *    by its title or by the ISBN of another of its editions, is refused
 *    with %AXIS_BOOKS_ERROR_EXISTS and the book's id.
 *  - Every action is an administrator's, recorded in the book's history
 *    with the user (book_event).
 *  - Nothing in this module downloads anything.
 *
 * Threads: everything that touches the database or the metadata layer
 * blocks: call it from a worker thread.  Create, register and free the
 * module on the main thread.
 */

#ifndef AXIS_BOOKS_H
#define AXIS_BOOKS_H

#include <glib.h>

#include "core/axis-module.h"
#include "core/axis-settings.h"
#include "db/axis-db-pool.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-book.h"
#include "meta/axis-meta-hardcover.h"
#include "storage/axis-storage.h"

G_BEGIN_DECLS

#define AXIS_BOOKS_MODULE_ID              "books"

/* The address Axis names in its requests to Open Library (with it Open
 * Library takes three requests a second, without it one). */
#define AXIS_BOOKS_SETTING_CONTACT        "books.contact"

/* The Hardcover client: the id of the Axis project's own client at
 * Hardcover, built in (AXIS_BOOKS_HARDCOVER_CLIENT_ID, in
 * meta/axis-meta-hardcover.h, which a build may blank), which an
 * administrator may replace in Settings.  With no id built in and none set,
 * Hardcover's sign-in is not offered and Open Library answers for books. */
#define AXIS_BOOKS_SETTING_HARDCOVER_CLIENT AXIS_META_HARDCOVER_CLIENT_SETTING

/* The one scope Axis asks Hardcover for: it reads the catalogue, and no
 * list or anything of the person's. */
#define AXIS_BOOKS_HARDCOVER_SCOPE        AXIS_META_HARDCOVER_SCOPE

/* How long a page waits for the metadata provider. */
#define AXIS_BOOKS_META_WAIT_MS           4000

#define AXIS_BOOKS_ERROR (axis_books_error_quark())

/**
 * AxisBooksError:
 * @AXIS_BOOKS_ERROR_NOT_FOUND: no such book (or title)
 * @AXIS_BOOKS_ERROR_EXISTS: the work is managed already
 * @AXIS_BOOKS_ERROR_INVALID: the request cannot be made (not a book, no
 *   such profile or folder); the message names the field
 */
typedef enum
{
	AXIS_BOOKS_ERROR_NOT_FOUND,
	AXIS_BOOKS_ERROR_EXISTS,
	AXIS_BOOKS_ERROR_INVALID
} AxisBooksError;

GQuark
axis_books_error_quark(void);

/* ── States ─────────────────────────────────────────────────────── */

/**
 * AxisBookState:
 * @AXIS_BOOK_NOT_OUT_YET: its first publication is after today; nothing is
 *   searched for it
 * @AXIS_BOOK_WANTED: monitored, out, and no file
 * @AXIS_BOOK_NOT_MONITORED: a person stopped it
 *
 * The states of stage 1a.  Searching, Downloading, To import, In library,
 * Handed over and Needs attention come with the stages that search,
 * download and file books.
 */
typedef enum
{
	AXIS_BOOK_NOT_OUT_YET,
	AXIS_BOOK_WANTED,
	AXIS_BOOK_NOT_MONITORED
} AxisBookState;

#define AXIS_BOOK_N_STATES 3

/* "not_out_yet", "wanted", "not_monitored": stable (addresses, classes). */
const gchar *
axis_book_state_name(AxisBookState state);

gboolean
axis_book_state_from_name(
	const gchar   *name,
	AxisBookState *state
);

/* "Not out yet", "Wanted", "Not monitored". */
const gchar *
axis_book_state_label(AxisBookState state);

/**
 * AxisBookFacts:
 * @id: the book's id
 * @title_id: its work in the metadata layer
 * @title, @subtitle: the work's title, and its subtitle when it has one
 * @authors: (nullable): its people as one line ("Ann Example and Bo
 *   Sample"), authors first
 * @year: the year of its first publication, 0 when unknown
 * @published: (nullable): its first publication, YYYY-MM-DD, the first day
 *   of what @precision says
 * @precision: how much of @published is known
 * @future: @published is after today
 * @provider, @poster_ref: the record's provider and its cover
 * @poster_provider: whose cover @poster_ref is (Open Library's for a work
 *   whose record is Hardcover's): the provider to fetch it from
 * @monitored: whether Axis looks for it
 * @profile_id, @profile: its format profile
 * @root_id, @root: (nullable): its library folder, 0 and %NULL for none
 * @added_how: "hand" (later stages: "series", "author", "request")
 * @added_by: (nullable): who added it
 * @added_us: when it was added (real time)
 *
 * What a book's state and pages are worked out from.
 */
typedef struct
{
	gint64                 id;
	gint64                 title_id;
	gchar                 *title;
	gchar                 *subtitle;
	gchar                 *authors;
	gint                   year;
	gchar                 *published;
	AxisMetaDatePrecision  precision;
	gboolean               future;
	gchar                 *provider;
	gchar                 *poster_ref;
	gboolean               monitored;
	gint64                 profile_id;
	gchar                 *profile;
	gint64                 root_id;
	gchar                 *root;
	gchar                 *added_how;
	gchar                 *added_by;
	gint64                 added_us;
	gchar                 *poster_provider;
} AxisBookFacts;

void
axis_book_facts_free(AxisBookFacts *facts);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBookFacts, axis_book_facts_free)

/**
 * axis_book_derive:
 * @facts: the book's facts
 * @reason: (out) (optional) (transfer full): one or two sentences: why it
 *   is in its state ("It is out on March 2027. Nothing is searched for it
 *   before then.")
 *
 * Returns: the book's state
 */
AxisBookState
axis_book_derive(
	const AxisBookFacts  *facts,
	gchar               **reason
);

/* A date at its precision, in words: "March 3, 2027", "March 2027",
 * "2027"; %NULL for none. */
gchar *
axis_book_date_text(
	const gchar           *date,
	AxisMetaDatePrecision  precision
);

/* ── The module ─────────────────────────────────────────────────── */

typedef struct _AxisBooks AxisBooks;

/**
 * axis_books_new:
 * @pool, @settings, @meta, @storage: the layers it joins (references are
 *   taken)
 *
 * Makes the module.  Until it is started (switched on), the books provider
 * is not asked (axis_meta_set_kind_enabled()).
 */
AxisBooks *
axis_books_new(
	AxisDbPool   *pool,
	AxisSettings *settings,
	AxisMeta     *meta,
	AxisStorage  *storage
);

AxisBooks *
axis_books_ref(AxisBooks *self);

void
axis_books_unref(AxisBooks *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooks, axis_books_unref)

/* Waits for the pages' work in flight (main loop). */
void
axis_books_stop(AxisBooks *self);

/* The module's description, for axis_module_registry_register() with the
 * module as user data. */
const AxisModuleInfo *
axis_books_get_module(void);

AxisMeta *
axis_books_get_meta(AxisBooks *self);

AxisDbPool *
axis_books_get_pool(AxisBooks *self);

/* The Hardcover client id: the setting's when one is set, else the built-in
 * one; %NULL when there is none.  Transfer full. */
gchar *
axis_books_hardcover_client_id(AxisBooks *self);

/* The choice behind axis_books_hardcover_client_id(): @set (the setting's
 * value) when it is not empty, else @built_in when it is not empty, else
 * %NULL.  Transfer full. */
gchar *
axis_books_hardcover_client_choose(
	const gchar *set,
	const gchar *built_in
);

/* Whether a contact for Open Library is set. */
gboolean
axis_books_contact_set(AxisBooks *self);

/* The provider books are looked up with: the first that serves books and
 * is able to answer (Hardcover while Axis is signed in to it with budget
 * left, else Open Library); %NULL when none is. */
const AxisMetaProviderInfo *
axis_books_provider(AxisBooks *self);

/* The provider to ask when @provider, one a person signs in to, did not
 * answer (Open Library after Hardcover); %NULL for any other. */
const AxisMetaProviderInfo *
axis_books_fallback(
	AxisBooks                  *self,
	const AxisMetaProviderInfo *provider
);

/* The books provider a person signs Axis in to (Hardcover), or %NULL. */
const AxisMetaProviderInfo *
axis_books_signin_provider(AxisBooks *self);

/* The books provider that needs no sign-in (Open Library): the one asked
 * for a cover of a work another provider's record made. */
const AxisMetaProviderInfo *
axis_books_cover_provider(AxisBooks *self);

/* ── Adding, changing, removing ─────────────────────────────────── */

/**
 * AxisBooksAdd:
 * @title_id: the work (a stored title of the kind book)
 * @profile_id: its format profile; 0 for the first built-in one
 * @root_id: its library folder for Books; 0 for none
 * @monitored: whether Axis looks for it
 */
typedef struct
{
	gint64   title_id;
	gint64   profile_id;
	gint64   root_id;
	gboolean monitored;
} AxisBooksAdd;

/**
 * axis_books_add:
 * @add: what to add
 * @user: (nullable): who adds it, for its history
 * @book_id: (out): the book; when it was managed already, that book
 *
 * Adds a work, after reading its whole record (its people and editions)
 * from its provider when the provider answers in time.  Refused with
 * %AXIS_BOOKS_ERROR_INVALID for a title that is not a book, a profile that
 * does not exist or a folder that is not one for Books, and with
 * %AXIS_BOOKS_ERROR_EXISTS (and @book_id set) for a work managed already.
 */
gboolean
axis_books_add(
	AxisBooks           *self,
	const AxisBooksAdd  *add,
	const gchar         *user,
	gint64              *book_id,
	GError             **error
);

/* Changes a book's profile, folder (0: none) and monitoring; recorded in
 * its history when anything changed. */
gboolean
axis_books_edit(
	AxisBooks    *self,
	gint64        book_id,
	gint64        profile_id,
	gint64        root_id,
	gboolean      monitored,
	const gchar  *user,
	GError      **error
);

/* Stops managing a book (its work stays in the metadata layer); its
 * history keeps its name. */
gboolean
axis_books_remove(
	AxisBooks    *self,
	gint64        book_id,
	const gchar  *user,
	GError      **error
);

/* ── Reading ────────────────────────────────────────────────────── */

/**
 * axis_books_get:
 * @facts: (out) (transfer full): the book's facts; %NULL when there is no
 *   such book
 */
gboolean
axis_books_get(
	AxisBooks      *self,
	gint64          book_id,
	AxisBookFacts **facts,
	GError        **error
);

/**
 * axis_books_list:
 * @name: (nullable): only books whose title or people contain this
 * @facts: (out) (transfer full) (element-type AxisBookFacts): every managed
 *   book, by title
 */
gboolean
axis_books_list(
	AxisBooks    *self,
	const gchar  *name,
	GPtrArray   **facts,
	GError      **error
);

/* The books of the stored works @title_ids: a table of title id (gint64 *)
 * to book id (gint64 *). */
gboolean
axis_books_find_titles(
	AxisBooks    *self,
	GArray       *title_ids,
	GHashTable  **books,
	GError      **error
);

/**
 * AxisBookEvent:
 * One line of a book's history.
 */
typedef struct
{
	gint64  id;
	gint64  book_id;	/* 0: the book was removed */
	gchar  *title;
	gchar  *kind;		/* "added", "removed", "changed" */
	gchar  *text;
	gchar  *by_user;	/* nullable */
	gint64  created_us;
} AxisBookEvent;

void
axis_book_event_free(AxisBookEvent *event);

/* The latest @limit events, newer than none before @before (0: the latest);
 * of one book when @book_id is not 0. */
gboolean
axis_books_history(
	AxisBooks    *self,
	gint64        book_id,
	gint64        before,
	guint         limit,
	GPtrArray   **events,
	GError      **error
);

/**
 * AxisBookProfile:
 * A format profile, as the Format profiles page shows it.
 */
typedef struct
{
	gint64    id;
	gchar    *name;
	gchar   **formats;
	gboolean  unstated_ok;
	gchar   **languages;
	gint64    max_bytes;
	gboolean  prefer_retail;
	gchar   **refused_words;
	gboolean  built_in;
	gint64    books;	/* how many books use it */
} AxisBookProfile;

void
axis_book_profile_free(AxisBookProfile *profile);

gboolean
axis_books_profiles(
	AxisBooks    *self,
	GPtrArray   **profiles,
	GError      **error
);

/* The library folders for Books, as (id, "name, on volume") pairs:
 * AxisBooksFolder. */
typedef struct
{
	gint64  id;
	gchar  *label;
} AxisBooksFolder;

void
axis_books_folder_free(AxisBooksFolder *folder);

gboolean
axis_books_folders(
	AxisBooks    *self,
	GPtrArray   **folders,
	GError      **error
);

/* How many books there are, in each state (indexed by AxisBookState). */
gboolean
axis_books_count(
	AxisBooks  *self,
	guint       counts[AXIS_BOOK_N_STATES],
	GError    **error
);

G_END_DECLS

#endif /* AXIS_BOOKS_H */
