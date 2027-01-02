/*
 * axis-requests-private.h - shared by the files of the requests layer
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_REQUESTS_PRIVATE_H
#define AXIS_REQUESTS_PRIVATE_H

#include "requests/axis-requests.h"

#include "db/axis-db-conn.h"

G_BEGIN_DECLS

/* Defined in web/axis-web.h. */
typedef struct _AxisWeb AxisWeb;

/* At most this many requests' pages work at a time; beyond it a request is
 * answered 503. */
#define AXIS_REQUESTS_MAX_PENDING 32

struct _AxisRequests
{
	gatomicrefcount     ref;
	AxisDbPool         *pool;
	AxisSettings       *settings;
	AxisMeta           *meta;
	AxisMovies         *movies;
	AxisTv             *tv;
	AxisBooks          *books;
	AxisMusic          *music;	/* (nullable) axis_requests_set_music() */
	AxisStorage        *storage;
	AxisQualityStore   *quality;
	AxisModuleRegistry *registry;
	gint64              clock_us;	/* tests: 0 for the real time */
	GTimeZone          *zone;
	/* The page "Request portal" (web/axis-web-portal.c): the portal's
	 * tokens (borrowed; NULL: this daemon has no portal API) and the port of
	 * its listener (0: off). */
	AxisPortalTokens   *portal_tokens;
	guint               portal_port;
	/* When each of the portal's ceilings was reached, the newest last
	 * (axis_requests_portal_limit_reached()): in memory, any thread. */
	GMutex              portal_limit_lock;
	gint64              portal_limit_at[AXIS_REQUESTS_PORTAL_LIMITS][AXIS_REQUESTS_PORTAL_LIMIT_KEPT];
	guint               portal_limit_n[AXIS_REQUESTS_PORTAL_LIMITS];
	/* The accounts' side of the portal API, for the same page (borrowed, set
	 * when the pages are registered; NULL in a test without them). */
	struct _AxisWebAuth *auth;
	/* The pages (main loop). */
	guint               pending;
	gboolean            stopping;
};

/*
 * What differs by kind, in one row for each.  Every question "is it a movie
 * or a series" is asked of this table or in a switch with a case for each
 * kind: a kind that has no row is an error where it is met, never another
 * kind.
 */
typedef struct
{
	AxisRequestKind  kind;
	const gchar     *name;		/* stored and posted: "movie" */
	const gchar     *meta_kind;	/* meta_title.kind: "film" */
	AxisMetaKind     meta;
	const gchar     *module_id;
	const gchar     *module_name;	/* "Movies" */
	const gchar     *media;		/* library_root.media_type */
	const gchar     *table;		/* what the module manages: "movie" */
	const gchar     *a;		/* "a movie" */
	const gchar     *many;		/* "movies" */
	const gchar     *limit_setting;
	const gchar     *root_setting;
	const gchar     *profile_setting;
} AxisRequestsKindInfo;

/* %NULL, with a critical message, for a kind there is not. */
const AxisRequestsKindInfo *
axis_requests_kind_info(AxisRequestKind kind);

/* The folder and the profile that @defaults has for @kind; returns whether
 * both are set and exist. */
gboolean
axis_requests_default_of(
	const AxisRequestDefaults *defaults,
	AxisRequestKind            kind,
	gint64                    *root_id,
	gint64                    *profile_id
);

/* The kind @name of a row; FALSE with @error for one this version does not
 * know, which is never taken for another. */
gboolean
axis_requests_kind_of_row(
	const gchar      *name,
	AxisRequestKind  *kind,
	GError          **error
);

/* The time (the test clock when one is set). */
gint64
axis_requests_now(AxisRequests *self);

/* "YYYY-MM-DD", UTC, of axis_requests_now(): what has aired. */
void
axis_requests_today(
	AxisRequests *self,
	gchar         today[11]
);

gint64
axis_requests_setting_int(
	AxisRequests *self,
	const gchar  *key,
	gint64        fallback
);

AxisRequestWindow
axis_requests_window(AxisRequests *self);

/* Orders the automatic approvals of books, and the books that the API adds,
 * so that of two works that look like the same book the second sees the
 * first.  A transaction advisory lock, taken after the title's, the person's
 * and the portal's. */
gboolean
axis_requests_lock_books(
	AxisDbConn  *conn,
	GError     **error
);

/* A decimal number as text (transfer full). */
gchar *
axis_requests_int_text(gint64 value);

/* "{1,2,3}" (transfer full). */
gchar *
axis_requests_array_text(const GArray *ids);

/* "1,2,3" into gint (or gint64 with @wide) values, appended to @out. */
void
axis_requests_parse_list(
	const gchar *text,
	gboolean     wide,
	GArray      *out
);

/* SQL for a timestamptz from microseconds since 1970 in parameter @n, and
 * for microseconds from a timestamptz expression. */
#define AXIS_REQUESTS_TS(n)  "('epoch'::timestamptz + $" #n "::bigint * interval '1 microsecond')"
#define AXIS_REQUESTS_US(x)  "coalesce((extract(epoch FROM " x ") * 1000000)::bigint, 0)"

/* The locks every change takes, in this order: the title's, then a
 * person's.  Transaction advisory locks. */
gboolean
axis_requests_lock_title(
	AxisDbConn  *conn,
	gint64       title_id,
	GError     **error
);

gboolean
axis_requests_lock_person(
	AxisDbConn  *conn,
	gint64       user_id,
	GError     **error
);

/*
 * The lock on placing a title (axis_requests_place()): a session advisory
 * lock, of a class of its own, held on a connection of the pool that does
 * nothing else until axis_requests_unlock_placing() lets go of it and gives
 * it back.  Two placings of one title wait for each other; nothing else does.
 * It is not the title's lock: placing calls the movies and TV modules, which
 * may store the title's record, and a merge of the title's records takes the
 * title's lock (0083_requests.sql) on a connection the placing waits for.
 * Returns: (transfer full) (nullable): the connection, %NULL with @error.
 */
AxisDbConn *
axis_requests_lock_placing(
	AxisRequests  *self,
	gint64         title_id,
	GError       **error
);

void
axis_requests_unlock_placing(
	AxisRequests *self,
	AxisDbConn   *conn,
	gint64        title_id
);

/* The "Search from" a movie added by an approval gets
 * (movies.default_min_availability). */
AxisMovieAvailability
axis_requests_movie_availability(AxisRequests *self);

/* ── What the engine's records say (axis-requests-read.c) ───────── */

/* Of a title that is asked for whole: a movie or a book. */
typedef struct
{
	gint64          managed_id;	/* the movie or the book; 0: not managed */
	gboolean        on_disk;	/* a file is in the library (managed or not) */
	gboolean        in_flight;
	gboolean        blocked;	/* downloaded, and its import needs a person */
	gboolean        failed;		/* its last grab failed and nothing is in flight */
	/* Neither on disk nor in flight, and not out yet by its own "Search
	 * from" (not managed: the one a new movie gets): from which day Axis
	 * looks for it ("" with UNKNOWN). */
	AxisRequestOut  out;
	gchar           looks_from[11];
	AxisMetaDatePrecision looks_precision;	/* a book's */
	gboolean        stopped;	/* a book that is managed and not looked for: stopped, or with no folder */
} AxisRequestsWholeFact;

typedef struct
{
	gint     season;
	gboolean monitored;
	guint    aired;
	guint    have;
	gboolean in_flight;
	gboolean blocked;
	gboolean failed;
} AxisRequestsSeasonFact;

typedef struct
{
	gint64  series_id;
	GArray *seasons;	/* AxisRequestsSeasonFact, by number */
} AxisRequestsSeriesFact;

typedef struct
{
	GHashTable *movies;	/* title id -> AxisRequestsWholeFact */
	GHashTable *series;	/* title id -> AxisRequestsSeriesFact */
	GHashTable *books;	/* title id -> AxisRequestsWholeFact; %NULL without the Books module */
} AxisRequestsFacts;

/* The fact of a movie or of a book, %NULL for none. */
const AxisRequestsWholeFact *
axis_requests_whole_fact(
	const AxisRequestsFacts *facts,
	AxisRequestKind          kind,
	gint64                   title_id
);

void
axis_requests_facts_clear(AxisRequestsFacts *facts);

/*
 * What the movies, TV and Books modules' records say about these titles
 * (@films, @series, @books: gint64 title ids, each may be empty): a bounded
 * number of statements, on connections of their own (hold none while
 * calling).
 */
gboolean
axis_requests_facts_load(
	AxisRequests       *self,
	const GArray       *films,
	const GArray       *series,
	const GArray       *books,
	AxisRequestsFacts  *facts,
	GError            **error
);

const AxisRequestsSeasonFact *
axis_requests_season_fact(
	const AxisRequestsSeriesFact *series,
	gint                          season
);

/* Whether every aired episode of a season is in the library. */
gboolean
axis_requests_season_available(const AxisRequestsSeasonFact *fact);

/* ── Placing an approved request's title (axis-requests-decide.c) ── */

/*
 * Adds (or finds) the title of the approved request @request_id with the
 * folder and profile recorded on it, monitors its seasons and queues its
 * search; records the title, or the engine's reason when it could not be
 * added (*@added %FALSE, and %TRUE returned).  Fails only for a database
 * error.  Hold no connection.
 */
gboolean
axis_requests_place(
	AxisRequests  *self,
	gint64         request_id,
	gboolean      *added,
	GError       **error
);

/* As axis_requests_place(), a series added with @numbering ("tmdb"; %NULL:
 * the default for new series). */
gboolean
axis_requests_place_numbered(
	AxisRequests  *self,
	gint64         request_id,
	const gchar   *numbering,
	gboolean      *added,
	GError       **error
);

/*
 * A book, inside the caller's transaction (its title locked): adds it as a
 * request does, or finds it, looked for again when it was not.  @admin
 * approved, or %NULL for the person's switch.  Its history does not name who
 * asked: everyone reads it, and requests.show_who_asked may say no.  Fails with
 * %AXIS_REQUESTS_ERROR_INVALID and the Books module's reason when it cannot
 * be added, with nothing written; any other failure ends the transaction.
 * Without @admin a book that Books manages is refused so too, with *@book_id
 * set: the caller looked before, and what was done to the book since is an
 * administrator's.
 */
gboolean
axis_requests_add_book_on(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gint64         title_id,
	gint64         root_id,
	gint64         profile_id,
	const gchar   *admin,
	gint64        *book_id,
	GError       **error
);

/* The works other than @title_id that a request for a book is compared with
 * besides those of the Books module: those with an open request, and those
 * that are closed to requests.  gint64 title ids (transfer full). */
gboolean
axis_requests_compared_books(
	AxisDbConn  *conn,
	gint64       title_id,
	GArray     **title_ids,
	GError     **error
);

/* Starts reading the whole record of the book @title_id from its provider,
 * when the store does not have it fresh, and waits for nothing.  @asker: the
 * account of the person whose share of look-ups it counts in, 0 for an
 * administrator's.  Hold no connection. */
void
axis_requests_read_record(
	AxisRequests *self,
	gint64        asker,
	gint64        title_id
);

/* Withdraws the waiting request @request_id of @title_id, or hands it to its
 * earliest follower, inside the caller's transaction with the title locked
 * and the request's row locked. */
gboolean
axis_requests_withdraw_locked(
	AxisRequests  *self,
	AxisDbConn    *conn,
	gint64         request_id,
	AxisRequestKind kind,
	gboolean      *handed_over,
	GError       **error
);

/* The quota of the account @user_id read on @conn (inside a transaction, the
 * person locked, when it guards an insert).  @found: (out): the account
 * exists and is enabled. */
gboolean
axis_requests_quota_on(
	AxisRequests      *self,
	AxisDbConn        *conn,
	gint64             user_id,
	AxisRequestQuota  *quota,
	gboolean          *found,
	GError           **error
);

/* The defaults read on the pool, with whether they still exist. */
gboolean
axis_requests_defaults_read(
	AxisRequests         *self,
	AxisDbConn           *conn,
	AxisRequestDefaults  *defaults,
	GError              **error
);

/* The accounts that are not administrators and whose limit for movies
 * (@no_movies), for seasons (@no_series) or for books (@no_books) is 0, by
 * their own limit or the
 * installation's: gint64 ids.  One statement over the accounts that are. */
gboolean
axis_requests_people_without(
	AxisRequests  *self,
	GArray       **no_movies,
	GArray       **no_series,
	GArray       **no_books,
	GError       **error
);

/* The page "Request portal" (web/axis-web-portal.c), with the pages below. */
void
axis_web_portal_register(
	AxisRequests *self,
	AxisWeb      *web
);

/* The pages (web/axis-web-requests.c). */
void
axis_web_requests_register(
	AxisRequests *self,
	AxisWeb      *web
);

G_END_DECLS

#endif /* AXIS_REQUESTS_PRIVATE_H */
