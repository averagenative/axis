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
 * What stages 1a and 1b of add-books-module keep:
 *
 *  - The module is off until an administrator switches it on.  While it is
 *    off its pages answer 404, Books is not among the media types, no books
 *    provider is asked (axis_meta_set_kind_enabled()) and its jobs do not
 *    run.  Switching it off removes nothing.
 *  - A book's state is worked out from the facts, never stored (see
 *    AxisBookState).
 *  - A work is managed at most once (book_title_unique): adding it again,
 *    by its title or by the ISBN of another of its editions, is refused
 *    with %AXIS_BOOKS_ERROR_EXISTS and the book's id.
 *  - A wanted book is searched for through the acquisition layer, as a film
 *    is (axis-books-search.c): its releases read by the book name reader,
 *    matched by title and author, decided and ranked by its format profile,
 *    the best sent to a download client once and followed.  The scheduler
 *    (books.schedule) takes at most books.searches_per_run each run, the
 *    least recently searched first; a book searched
 *    %AXIS_BOOKS_SEARCHES_BEFORE_ATTENTION times without an acceptable
 *    release needs attention and is searched once a week.
 *  - A download that has arrived is imported (axis-books-import.c): its
 *    file is checked from inside and filed in the book's library folder as
 *    Author/Title, never over another file; a book with a file is In
 *    library and is not searched for again by itself.
 *  - Every action is recorded in the book's history with the user
 *    (book_event).
 *
 * Threads: everything that touches the database or the metadata layer
 * blocks: call it from a worker thread.  Create, register and free the
 * module on the main thread.
 */

#ifndef AXIS_BOOKS_H
#define AXIS_BOOKS_H

#include <glib.h>

#include "acquire/axis-acquire.h"
#include "core/axis-module.h"
#include "core/axis-settings.h"
#include "db/axis-db-pool.h"
#include "download/axis-download.h"
#include "identify/axis-identify.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-book.h"
#include "meta/axis-meta-list.h"
#include "meta/axis-meta-hardcover.h"
#include "storage/axis-storage.h"

G_BEGIN_DECLS

#define AXIS_BOOKS_MODULE_ID              "books"

/* The address Axis names in its requests to Open Library (with it Open
 * Library takes three requests a second, without it one), and to the hosts of a
 * direct source whose definition says that they ask for one, while that source
 * is on. */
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

/* The searches (stage 1b), and the settings the acquisition layer reads
 * through the module's keys. */
#define AXIS_BOOKS_SEARCH_KIND            "books.search"
#define AXIS_BOOKS_SEARCH_KEY_PREFIX      "books.search:"
#define AXIS_BOOKS_FOLLOW_KIND            "books.follow"
#define AXIS_BOOKS_FOLLOW_SCHEDULE        "books.follow"
#define AXIS_BOOKS_FOLLOW_INTERVAL_S      60
#define AXIS_BOOKS_SCHEDULE_KIND          "books.schedule"
#define AXIS_BOOKS_SCHEDULE_SCHEDULE      "books.schedule"
#define AXIS_BOOKS_SCHEDULE_INTERVAL_S    900
#define AXIS_BOOKS_SETTING_PER_RUN        "books.searches_per_run"
#define AXIS_BOOKS_SETTING_FLOOR          "books.search_floor"
#define AXIS_BOOKS_SETTING_FLOOR_MAX      "books.search_floor_max"
#define AXIS_BOOKS_SETTING_GIVE_UP        "books.give_up_after"
#define AXIS_BOOKS_SETTING_PROTOCOL       "books.protocol"
#define AXIS_BOOKS_SETTING_RETENTION      "books.usenet_retention"
/* (Stage 2.)  The watch of the books handed to an ingest folder, every
 * minute, and how long a file may wait there before its book needs
 * attention. */
#define AXIS_BOOKS_HANDOVER_KIND          "books.handover"
#define AXIS_BOOKS_HANDOVER_SCHEDULE      "books.handover"
#define AXIS_BOOKS_HANDOVER_INTERVAL_S    60
#define AXIS_BOOKS_SETTING_HANDOVER_WAIT  "books.handover_wait"
#define AXIS_BOOKS_HANDOVER_WAIT_DEFAULT_S 3600

/* The covers of books whose record has none (axis-books-covers.c): how many
 * works a run looks for, how many ISBNs of a work it asks for, how many times
 * in a row an ISBN may go unanswered, and after how long a work whose ISBNs
 * gave none is asked for again. */
#define AXIS_BOOKS_COVERS_KIND            "books.covers"
#define AXIS_BOOKS_COVERS_SCHEDULE        "books.covers"
#define AXIS_BOOKS_COVERS_INTERVAL_S      300
#define AXIS_BOOKS_COVERS_PER_RUN         5
#define AXIS_BOOKS_COVERS_ISBNS           3
#define AXIS_BOOKS_COVERS_TRIES           5
#define AXIS_BOOKS_COVERS_AGAIN_DAYS      30

/* Not declared: a book's languages are its format profile's. */
#define AXIS_BOOKS_SETTING_LANGUAGES      "books.languages"

/* Automatic searches in a row without an acceptable release, after which a
 * book needs attention and is searched once a week. */
#define AXIS_BOOKS_SEARCHES_BEFORE_ATTENTION 20

#define AXIS_BOOKS_ERROR (axis_books_error_quark())

/**
 * AxisBooksError:
 * @AXIS_BOOKS_ERROR_NOT_FOUND: no such book (or title)
 * @AXIS_BOOKS_ERROR_EXISTS: the work is managed already
 * @AXIS_BOOKS_ERROR_INVALID: the request cannot be made (not a book, no
 *   such profile or folder); the message names the field
 * @AXIS_BOOKS_ERROR_REFUSED: a grab refused by a rule, or one that needs a
 *   tick it did not have
 * @AXIS_BOOKS_ERROR_IN_FLIGHT: a grab of the book is in flight, or a file
 *   of an import folder is on its way to it
 * @AXIS_BOOKS_ERROR_UNUSABLE: no usable download client, or the book's
 *   folder is not online
 * @AXIS_BOOKS_ERROR_EXPIRED: the search that found the release has expired
 * @AXIS_BOOKS_ERROR_FAILED: the indexer or the client failed
 */
typedef enum
{
	AXIS_BOOKS_ERROR_NOT_FOUND,
	AXIS_BOOKS_ERROR_EXISTS,
	AXIS_BOOKS_ERROR_INVALID,
	AXIS_BOOKS_ERROR_REFUSED,
	AXIS_BOOKS_ERROR_IN_FLIGHT,
	AXIS_BOOKS_ERROR_UNUSABLE,
	AXIS_BOOKS_ERROR_EXPIRED,
	AXIS_BOOKS_ERROR_FAILED
} AxisBooksError;

GQuark
axis_books_error_quark(void);

/* ── States ─────────────────────────────────────────────────────── */

/**
 * AxisBookState:
 * @AXIS_BOOK_NOT_OUT_YET: its first publication is after today; nothing is
 *   searched for it
 * @AXIS_BOOK_WANTED: monitored, out, and no file, no grab in flight
 * @AXIS_BOOK_SEARCHING: a search of it is queued or running
 * @AXIS_BOOK_DOWNLOADING: a grab of it is in flight at a download client
 * @AXIS_BOOK_TO_IMPORT: its download has arrived, and its import checks
 *   the file and files it
 * @AXIS_BOOK_IN_LIBRARY: a file of it is in a Books folder that Axis keeps
 *   (stage 1c); it is not searched for again by itself
 * @AXIS_BOOK_HANDED_OVER: (stage 2) its file was handed to an ingest folder
 *   and the library application took it; it is not searched for again by
 *   itself
 * @AXIS_BOOK_ATTENTION: searched %AXIS_BOOKS_SEARCHES_BEFORE_ATTENTION
 *   times without an acceptable release, the import of its download is
 *   blocked, or its hand-over was not taken in time
 * @AXIS_BOOK_NOT_MONITORED: a person stopped it
 *
 * The states of stages 1a to 2.  A book whose file waits in an ingest
 * folder to be taken is To import.
 */
typedef enum
{
	AXIS_BOOK_NOT_OUT_YET,
	AXIS_BOOK_WANTED,
	AXIS_BOOK_SEARCHING,
	AXIS_BOOK_DOWNLOADING,
	AXIS_BOOK_TO_IMPORT,
	AXIS_BOOK_IN_LIBRARY,
	AXIS_BOOK_HANDED_OVER,
	AXIS_BOOK_ATTENTION,
	AXIS_BOOK_NOT_MONITORED
} AxisBookState;

#define AXIS_BOOK_N_STATES 9

/* "not_out_yet", "wanted", "searching", "downloading", "to_import",
 * "in_library", "handed_over", "attention", "not_monitored": stable
 * (addresses, classes). */
const gchar *
axis_book_state_name(AxisBookState state);

gboolean
axis_book_state_from_name(
	const gchar   *name,
	AxisBookState *state
);

/* "Not out yet", "Wanted", "Searching", "Downloading", "To import", "In
 * library", "Handed over", "Needs attention", "Not monitored". */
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
 * @added_how: "hand", "series", "author", "import_folder" or "request"
 * @added_by: (nullable): who added it
 * @added_us: when it was added (real time)
 * @searching: a search of it is queued or running (not a manual search's)
 * @grab_id: its grab in flight, 0 for none
 * @grab_release: (nullable): that grab's release
 * @grab_completed: that grab's download has arrived
 * @grab_gone: that grab's download is no longer at its client (gone, or
 *   removed)
 * @attention: (nullable): why it needs attention
 * @searches_unfound: automatic searches in a row without an acceptable
 *   release
 * @last_outcome, @last_outcome_text: (nullable): its last finished
 *   automatic search's outcome (axis-acquire.h), and in words
 * @last_search_us: when it ended, 0 for never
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
	gboolean               searching;
	gint64                 grab_id;
	gchar                 *grab_release;
	gboolean               grab_completed;
	gboolean               grab_gone;
	gchar                 *attention;
	gint                   searches_unfound;
	gchar                 *last_outcome;
	gchar                 *last_outcome_text;
	gint64                 last_search_us;
	/* (Stage 1c.)  Its file in the library, if any: the library folder's
	 * name and the file's path in it (stored form). */
	gboolean               has_file;
	gchar                 *file_root;
	gchar                 *file_path;
	/* Its latest import that is blocked and not dismissed (0: none), with
	 * why, and whether it is the import of the grab in flight. */
	gint64                 import_id;
	gchar                 *import_reason;
	gboolean               import_of_grab;
	/* (Stage 2.)  Its hand-over to an ingest folder that waits to be taken,
	 * or else the latest that was taken (0: none): its state ("handed",
	 * "not_taken", "taken"), the folder's name, the name the file was given
	 * there (for a page), and when it was handed over and seen taken (real
	 * time; 0: not yet). */
	gint64                 handover_id;
	gchar                 *handover_state;
	gchar                 *handover_folder;
	gchar                 *handover_name;
	gint64                 handover_us;
	gint64                 handover_taken_us;
	/* Its library folder is an ingest folder (stage 2). */
	gboolean               root_ingest;
	/* (Stage 3.)  A Calibre library that holds it (nullable): the library's
	 * name, the book folder's path (shown), and how it was matched ("isbn",
	 * "identifier", "title"). */
	gchar                 *calibre_library;
	gchar                 *calibre_path;
	gchar                 *calibre_how;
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

/* A moment (real time, microseconds) as "2027-03-03 14:05 UTC"; "an unknown
 * date" for none. */
gchar *
axis_book_time_text(gint64 us);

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
 * @pool, @settings, @meta, @indexers, @downloads, @storage: the layers it
 *   joins (references are taken)
 *
 * Makes the module.  Until it is started (switched on), the books provider
 * is not asked (axis_meta_set_kind_enabled()).
 */
AxisBooks *
axis_books_new(
	AxisDbPool    *pool,
	AxisSettings  *settings,
	AxisMeta      *meta,
	AxisIndexers  *indexers,
	AxisDownloads *downloads,
	AxisStorage   *storage
);

AxisBooks *
axis_books_ref(AxisBooks *self);

void
axis_books_unref(AxisBooks *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisBooks, axis_books_unref)

/* ── Hand-overs (stage 2, axis-books-handover.c) ────────────────── */

/**
 * AxisBooksHandoverReport:
 * @looked: hand-overs looked at
 * @taken: found taken (no file at the name, or another file)
 * @not_taken: found still there past books.handover_wait (now "not taken")
 * @unknown: not looked at: the disk or the folder could not be read
 * @taken_back: found in the recycle folder, moved there by a "Take it back"
 *   whose record was cut short (recorded now as taken back)
 */
typedef struct
{
	guint looked;
	guint taken;
	guint not_taken;
	guint unknown;
	guint taken_back;
} AxisBooksHandoverReport;

/* The watch's turn (books.handover): see axis-books-handover.c. */
gboolean
axis_books_watch_handovers(
	AxisBooks                 *self,
	AxisBooksHandoverReport   *report,
	GError                   **error
);

/**
 * axis_books_take_back:
 * @said: (out) (optional) (transfer full): what was done, for the page
 *
 * "Take it back": the book's file that waits in an ingest folder, when it is
 * still the one handed over (by its inode, size and SHA-256), into the
 * recycle folder of its disk; the book is wanted again.  A file that is gone
 * or is not that file was taken, and the book is Handed over.  The
 * hand-over's row is held from the look to the record, so that a second
 * "Take it back" or the watch waits for it, or passes it by.  Fails with
 * %AXIS_BOOKS_ERROR_NOT_FOUND when no file of the book waits, and with
 * %AXIS_BOOKS_ERROR_UNUSABLE (saying why) when it cannot be moved now, or
 * was moved and could not be recorded (saying where the file is; the next
 * look of the watch records it).
 */
gboolean
axis_books_take_back(
	AxisBooks    *self,
	gint64        book_id,
	const gchar  *user,
	gchar       **said,
	GError      **error
);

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

/* The contact address that is told to the services which ask programs for one
 * (Open Library, and a direct source whose definition says so); %NULL when none
 * is set, or not a valid one (transfer full). */
gchar *
axis_books_contact(AxisBooks *self);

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
 * @follow_id: (stages 4 and 5) the follow that adds it, or 0 for one added
 *   by hand; it is added as the follow's kind says ('series', 'author'),
 *   under a lock of the follow taken in the add's transaction, which also
 *   records the work as the follow's 'added' (book_follow_work); a follow
 *   that has ended adds nothing (%AXIS_BOOKS_ERROR_NOT_FOUND)
 * @how: (nullable) the words of its history's "added" line, when a follow
 *   adds it ("Added by the follow of the series Saltmere Cycle.")
 * @stored_only: add it from what is stored, asking no provider for its
 *   whole record or a cover (a follow, which keeps to its share of the
 *   provider's day; the record is fetched when its page is opened, and a
 *   cover its record lacks is looked for by books.covers)
 * @by_request: (stage 7) an approved request adds it: it is added as
 *   'request'
 */
typedef struct
{
	gint64       title_id;
	gint64       profile_id;
	gint64       root_id;
	gboolean     monitored;
	gint64       follow_id;
	const gchar *how;
	gboolean     stored_only;
	gboolean     by_request;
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

/**
 * axis_books_add_prepare:
 * @asker: the account of a person who is not an administrator and for whom
 *   the work is read (axis_meta_get_title_for()); 0 for anyone else
 *
 * The part of an add that asks the providers: the work's whole record and a
 * cover, when they answer in time.  Call it before axis_books_add_on(), with
 * no connection held.  Fails with %AXIS_BOOKS_ERROR_NOT_FOUND for no such
 * title and with %AXIS_BOOKS_ERROR_INVALID for one that is not a book.
 */
gboolean
axis_books_add_prepare(
	AxisBooks  *self,
	gint64      asker,
	gint64      title_id,
	GError    **error
);

/**
 * axis_books_add_on:
 * @conn: a connection with a transaction open, which the caller ends
 *
 * The part of an add that writes, inside the caller's transaction, so that
 * what the caller records commits with the book or not at all (stage 7: an
 * approved request).  Fails as axis_books_add(); after a refusal
 * (%AXIS_BOOKS_ERROR_INVALID, %AXIS_BOOKS_ERROR_EXISTS with @book_id set)
 * nothing was written and the transaction can go on, after any other failure
 * it must be rolled back.
 */
gboolean
axis_books_add_on(
	AxisBooks           *self,
	AxisDbConn          *conn,
	const AxisBooksAdd  *add,
	const gchar         *user,
	gint64              *book_id,
	GError             **error
);

/* Lets a managed book be looked for again, inside the caller's transaction,
 * with @text in its history: one that a person stopped is monitored, and one
 * with no library folder gets @root_id.  Nothing for one that is looked for;
 * a folder that it has stays.  Fails with %AXIS_BOOKS_ERROR_NOT_FOUND, with
 * nothing written, for a book that is not there (any more). */
gboolean
axis_books_look_again_on(
	AxisBooks    *self,
	AxisDbConn   *conn,
	gint64        book_id,
	gint64        root_id,
	const gchar  *user,
	const gchar  *text,
	GError      **error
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
 * history keeps its name.  Refused with %AXIS_BOOKS_ERROR_IN_FLIGHT, saying
 * what to wait for, while Axis moves a file of an import folder to the book,
 * or a file of it that one replaced to the recycle folder. */
gboolean
axis_books_remove(
	AxisBooks    *self,
	gint64        book_id,
	const gchar  *user,
	GError      **error
);

/**
 * axis_books_remove_bare:
 * @text: the words of its history's "removed" line
 * @removed: (out): whether it was removed
 *
 * Stops managing the book @book_id only when nothing of it is anywhere: no
 * file of it in any state, nothing handed over, none in a Calibre library,
 * no grab or download in flight, no search queued or running, no import
 * and no file of an import folder waiting for it.  The check and the
 * removal are one transaction, under the lock of the book's row that the
 * acquire layer's claim of a grab takes, so that no grab can be claimed
 * between them.  A book that has something, or that is gone, stays as it
 * is (*@removed %FALSE), without an error.
 */
gboolean
axis_books_remove_bare(
	AxisBooks    *self,
	gint64        book_id,
	const gchar  *user,
	const gchar  *text,
	gboolean     *removed,
	GError      **error
);

/* ── Reading ────────────────────────────────────────────────────── */

/**
 * axis_books_duplicates_read:
 * @rows: (out) (transfer full): the files of books that are of one work, as
 *   the Duplicates page lists them (stage 3), by group: the group's key, the
 *   file's place ("kept": a library file of a Books folder that Axis keeps;
 *   "calibre": a book folder of a Calibre library; "import": a second file
 *   of a book in an import folder), its id there, the folder's name, its
 *   path (stored form), format, size, what it says (title, authors, ISBN),
 *   its book (0: none), the files in the group, whether it has a work, and
 *   whether every file of the group gives an ISBN of its work; then the
 *   work's title and first author (nullable)
 *
 * Reads only.
 */
gboolean
axis_books_duplicates_read(
	AxisBooks     *self,
	AxisDbResult **rows,
	GError       **error
);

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

/**
 * AxisBooksListPage:
 * @facts: (element-type AxisBookFacts): the page's books, in order
 * @sizes: (element-type gint64): the size of each on disk, 0 for none known
 * @counts: how many books of that name are in each state
 * @matching: how many the list holds
 * @letters: where each letter begins, in an order by letter
 */
typedef struct
{
	GPtrArray       *facts;
	GArray          *sizes;
	guint            counts[AXIS_BOOK_N_STATES];
	guint            matching;
	AxisMetaLetters  letters;
} AxisBooksListPage;

void
axis_books_list_page_clear(AxisBooksListPage *page);

/**
 * axis_books_list_page:
 * @name: (nullable): only books whose title or people contain this
 * @filter: (nullable): what else they are narrowed to
 * @states: bit (1 << state) for each state wanted; 0 for every state
 * @sort: the order
 * @skip, @limit: the page
 * @page: (out caller-allocates): the page; clear it
 *
 * One page of the managed books, in two statements whatever their number:
 * the state of every book worked out in the database as axis_book_derive()
 * works it out, with the order, the counts and the letters
 * (axis_meta_list_cut()), then the facts of the page's books.
 */
gboolean
axis_books_list_page(
	AxisBooks          *self,
	const gchar        *name,
	const AxisMetaListFilter *filter,
	guint               states,
	AxisMetaListSort    sort,
	guint               skip,
	guint               limit,
	AxisBooksListPage  *page,
	GError            **error
);

/* The titles of the books in the library (a file in a folder Axis keeps, in a
 * Calibre library it reads, or taken by the library application) whose title
 * or people hold @words: at most @most, the one of exactly that title first,
 * then by title.  One statement. */
gboolean
axis_books_find_held(
	AxisBooks    *self,
	const gchar  *words,
	guint         most,
	GArray      **title_ids,
	GError      **error
);

/* The books of the stored works @title_ids: a table of title id (gint64 *)
 * to its book (AxisBookFacts *). */
gboolean
axis_books_find_titles(
	AxisBooks    *self,
	GArray       *title_ids,
	GHashTable  **books,
	GError      **error
);

/**
 * AxisBooksWork:
 * @title_id: a stored work
 * @book_id: its managed book, 0 for none
 * @looked_for: that book is monitored and has a library folder, without
 *   which nothing is searched for it
 * @had: a file of it is in the library or was handed over, or, for a work
 *   that is not managed, identification found a file of it in a Books folder
 *   or a Calibre library that Axis reads holds it
 * @in_flight: it is downloading, or its download or hand-over is on its way
 * @blocked: only a person can go on: its import is blocked, or its file was
 *   not taken from the ingest folder in time
 * @failed: its last grab failed, and nothing of the above holds
 * @removed: a person removed a book of it from Books at some time
 * @future, @published, @precision: its first publication is after today, and
 *   when it is (as AxisBookFacts)
 *
 * (Stage 7.)  What Books has of a work, for the requests layer.
 */
typedef struct
{
	gint64                 title_id;
	gint64                 book_id;
	gboolean               looked_for;
	gboolean               had;
	gboolean               in_flight;
	gboolean               blocked;
	gboolean               failed;
	gboolean               removed;
	gboolean               future;
	gchar                 *published;
	AxisMetaDatePrecision  precision;
} AxisBooksWork;

void
axis_books_work_free(AxisBooksWork *work);

/* What Books has of the stored works @title_ids: a table of title id
 * (gint64 *) to AxisBooksWork, one for each that is a book.  Two statements,
 * read from the tables whether the module is on or off. */
gboolean
axis_books_works(
	AxisBooks     *self,
	const GArray  *title_ids,
	GHashTable   **works,
	GError       **error
);

/**
 * AxisBooksAlike:
 * @title_id: a work that looks like the same book as another
 * @book_id: its managed book, 0 for none
 * @removed: a person removed its book from Books, and none is managed now
 * @label: "The Saltmere Ledger by Ann Example"
 */
typedef struct
{
	gint64    title_id;
	gint64    book_id;
	gboolean  removed;
	gchar    *label;
} AxisBooksAlike;

void
axis_books_alike_free(AxisBooksAlike *alike);

/**
 * axis_books_find_alike:
 * @conn: the connection to read on
 * @title_ids: (element-type gint64): the works to look for
 * @others: (nullable) (element-type gint64): works to compare with besides
 *   those that Books manages, has or had and a person removed
 * @alike: (out): title id (gint64 *) -> GPtrArray of AxisBooksAlike, the
 *   managed ones first, at most five; no entry for a work with none
 *
 * (Stage 7.)  The works that look like the same book as each of @title_ids:
 * an author's family name in common, and titles that fit
 * (axis_books_title_fits()), or the title of one is that of an edition of the
 * other (a translation listed as a work of its own).  Where one of the two
 * names no author, the titles alone decide.  Evidence for a person: two books
 * can have one title and one author.
 */
gboolean
axis_books_find_alike(
	AxisBooks     *self,
	AxisDbConn    *conn,
	const GArray  *title_ids,
	const GArray  *others,
	GHashTable   **alike,
	GError       **error
);

/**
 * axis_books_other_languages:
 * @profile_id: a format profile; 0 for none
 * @languages: (out): title id (gint64 *) -> the languages of the work's
 *   editions in words ("French", "French and German"), for each work of
 *   @title_ids whose editions are all in languages that @profile_id does not
 *   take; none when the profile takes any
 *
 * (Stage 7.)  A search with that profile finds nothing for such a work: a
 * translation, most often.
 */
gboolean
axis_books_other_languages(
	AxisBooks     *self,
	AxisDbConn    *conn,
	const GArray  *title_ids,
	gint64         profile_id,
	GHashTable   **languages,
	GError       **error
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
	gchar  *kind;		/* "added", "removed", "changed", "searched", "grabbed", ... */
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
	gchar   **languages;	/* those it takes: its own, or the installation's */
	gboolean  languages_follow;	/* it names none: they are Region and language's (add-region-rule) */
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

/* ── Searching and grabbing (axis-books-search.c, -ask.c, -follow.c) ─ */

/* The books' side of the acquisition layer. */
const AxisAcquireOwnerInfo *
axis_books_acquire_info(void);

/**
 * axis_books_run_search:
 * @cause: "manual" (Search now), "scheduled", "retry" or "list" (a manual
 *   search, which lists and grabs nothing)
 * @report: (out) (optional): what came of it
 *
 * The books.search job's work (axis_acquire_run_search()); after any search
 * but a manual one, the count of searches in a row without an acceptable
 * release, and from the %AXIS_BOOKS_SEARCHES_BEFORE_ATTENTION th on, the
 * book's need of attention and its next search a week later.
 */
gboolean
axis_books_run_search(
	AxisBooks                *self,
	gint64                    book_id,
	const gchar              *cause,
	const gchar              *user,
	GCancellable             *cancellable,
	AxisAcquireSearchReport  *report,
	GError                  **error
);

/**
 * AxisBooksAsked:
 * @AXIS_BOOKS_ASKED_QUEUED: a search was queued
 * @AXIS_BOOKS_ASKED_IN_HAND: one of its kind is queued or running already
 * @AXIS_BOOKS_ASKED_RECENT: one of its kind ended less than
 *   %AXIS_ACQUIRE_SEARCH_AGAIN_S ago: its page shows what it found
 */
typedef enum
{
	AXIS_BOOKS_ASKED_QUEUED,
	AXIS_BOOKS_ASKED_IN_HAND,
	AXIS_BOOKS_ASKED_RECENT
} AxisBooksAsked;

/* A person's Search now (@list %FALSE) or manual search (@list %TRUE). */
gboolean
axis_books_ask_search(
	AxisBooks       *self,
	gint64           book_id,
	gboolean         list,
	const gchar     *user,
	AxisBooksAsked  *asked,
	GError         **error
);

/**
 * axis_books_get_search:
 * @list: the last manual search, else the last automatic one (or Search
 *   now)
 * @search: (out) (transfer full) (nullable): that search, %NULL for none
 * @candidates: (out) (transfer full) (element-type AxisAcquireCandidate):
 *   its releases, by position, marked as the blocklist stands now
 * @running: (out) (optional): a search of that kind is queued or running
 */
gboolean
axis_books_get_search(
	AxisBooks              *self,
	gint64                  book_id,
	gboolean                list,
	AxisAcquireSearchInfo **search,
	GPtrArray             **candidates,
	gboolean               *running,
	GError                **error
);

/* What a grab by hand of a stored release would do. */
gboolean
axis_books_hand_preview(
	AxisBooks                *self,
	gint64                    book_id,
	gint64                    candidate_id,
	AxisAcquireHandPreview  **preview,
	GError                  **error
);

/* Grab this one: by hand, the format profile set aside. */
gboolean
axis_books_grab_by_hand(
	AxisBooks                   *self,
	gint64                       book_id,
	gint64                       candidate_id,
	const AxisAcquireHandTicks  *ticks,
	const gchar                 *user,
	AxisAcquireHandGrabbed      *grabbed,
	AxisAcquireGrabResult       *result,
	GError                     **error
);

/* What a grab by force would do (a pack, a name the matcher refused). */
gboolean
axis_books_force_preview(
	AxisBooks                *self,
	gint64                    book_id,
	gint64                    candidate_id,
	AxisAcquireHandPreview  **preview,
	GError                  **error
);

gboolean
axis_books_grab_by_force(
	AxisBooks                    *self,
	gint64                        book_id,
	gint64                        candidate_id,
	const AxisAcquireForceTicks  *ticks,
	const gchar                  *user,
	AxisAcquireHandGrabbed       *grabbed,
	AxisAcquireGrabResult        *result,
	GError                      **error
);

/* Block this release: on the book's blocklist, by @user. */
gboolean
axis_books_block_candidate(
	AxisBooks    *self,
	gint64        book_id,
	gint64        candidate_id,
	const gchar  *user,
	GError      **error
);

/* The follow-up (books.follow): the acquisition layer's, then an import
 * for each completed download (axis_books_request_imports()). */
gboolean
axis_books_run_follow(
	AxisBooks                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
);

/**
 * AxisBooksScheduleReport:
 * @due: wanted books whose next search time had come
 * @queued: searches queued (at most books.searches_per_run)
 */
typedef struct
{
	guint due;
	guint queued;
} AxisBooksScheduleReport;

/* The scheduler (books.schedule): the monitored books that are out, have a
 * library folder on a volume that is online, nothing in flight and no search
 * in hand, and whose next search time has come; the least recently searched
 * first (never searched first), then the earliest added. */
gboolean
axis_books_run_schedule(
	AxisBooks                *self,
	AxisBooksScheduleReport  *report,
	GError                  **error
);

/**
 * AxisBooksCoversReport:
 * @looked: books a cover was looked for (at most AXIS_BOOKS_COVERS_PER_RUN)
 * @found: of them, those that have one now
 * @failed: of them, those the provider did not answer for (the run ends at
 *   the first)
 */
typedef struct
{
	guint looked;
	guint found;
	guint failed;
} AxisBooksCoversReport;

/* The job books.covers: the books that Axis manages, found on disk or found
 * in a Calibre library, whose record another provider than Open Library made
 * and has no cover, and that have an ISBN: Open Library is asked for the
 * work of at most AXIS_BOOKS_COVERS_ISBNS of them, and its cover is the
 * book's.  Nothing is asked while Open Library is paused or backs off. */
gboolean
axis_books_covers_run(
	AxisBooks              *self,
	GCancellable           *cancellable,
	AxisBooksCoversReport  *report,
	GError                **error
);

/* The book's blocklist (AxisAcquireBlock), the latest first. */
gboolean
axis_books_blocklist(
	AxisBooks    *self,
	gint64        book_id,
	GPtrArray   **blocks,
	GError      **error
);

/* Takes one release off the book's blocklist, in its history under @user. */
gboolean
axis_books_unblock(
	AxisBooks    *self,
	gint64        book_id,
	gint64        entry_id,
	const gchar  *user,
	GError      **error
);

/* ── Identification (axis-books-identify.c, stage 3) ───────────── */

/**
 * axis_books_set_identify:
 * @identify: (nullable): the identification layer (borrowed; outlives the
 *   module)
 *
 * The books' owner of identification: each book file of a Books folder that
 * Axis keeps is read from inside and matched to its work, and a managed
 * book's files identified on disk are linked to it (task 5.1).
 */
void
axis_books_set_identify(
	AxisBooks    *self,
	AxisIdentify *identify
);

/* ── Filing (axis-books-import.c, stage 1c) ─────────────────────── */

/**
 * axis_books_set_import:
 * @import: (nullable): the import layer (borrowed; outlives the module)
 *
 * The books' owner of imports: a finished book's download is checked from
 * inside and filed into the book's library folder.  Without it a book that
 * has downloaded stays To import.
 */
void
axis_books_set_import(
	AxisBooks  *self,
	AxisImport *import
);

/* The follow-up's part (follow_more): an import for every completed grab,
 * and another look at the imports that wait. */
gboolean
axis_books_request_imports(
	AxisBooks                *self,
	AxisAcquireFollowReport  *report,
	GError                  **error
);

/* The acquisition layer of the module (nullable), for tests. */
AxisAcquire *
axis_books_get_acquire(AxisBooks *self);

G_END_DECLS

#endif /* AXIS_BOOKS_H */
