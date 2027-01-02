/*
 * axis-meta-private.h - shared by the files of the metadata layer
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_META_PRIVATE_H
#define AXIS_META_PRIVATE_H

#include "core/axis-http.h"
#include "core/axis-http-origin.h"
#include "db/axis-db-conn.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-share.h"

G_BEGIN_DECLS

/* A fetch nobody waits for may wait this long for its provider's budget. */
#define AXIS_META_BACKGROUND_MS 60000

/* A person's look-up of the music part, which a page waits for, waits at
 * most this long for each request's turn at the provider; a pause the
 * provider asked for that lasts longer fails it at once, and is not waited
 * out on the page's thread (stage 1a's review, task 1.73). */
#define AXIS_META_MUSIC_PERSON_WAIT_MS AXIS_META_DEFAULT_WAIT_MS

/* How many empty answers, on refreshes spread over a day, make an emptied
 * season a real one (0058_empty_seasons.sql). */
#define AXIS_META_EMPTY_ANSWERS 3

/* Fetch threads per provider: so many for questions, and as many of their own
 * for pictures. */
#define AXIS_META_FETCH_THREADS 2

/* So long a picture leaves half of the provider's burst to questions; then it
 * takes its turn as they do, so that pictures come while a job keeps the
 * budget low. */
#define AXIS_META_ART_PATIENCE_MS 8000

/* One transaction-level advisory lock serialises the writes of titles (so
 * that two answers about one title cannot both insert it), and another the
 * artwork files' arrival and removal. */
#define AXIS_META_TITLE_LOCK   G_GINT64_CONSTANT(0x617869734d455401)
#define AXIS_META_ART_LOCK     G_GINT64_CONSTANT(0x617869734d455402)

typedef struct
{
	const AxisMetaProviderInfo *info;
	AxisHttpOrigin              api;
	AxisHttpOrigin              image;
	AxisMetaLimiter            *limiter;
	AxisHttpKept               *kept;	/* nullable (info->keep_connection) */
	GThreadPool                *threads;	/* questions */
	GThreadPool                *art_threads;	/* pictures: one that waits holds no question up */
	const gchar                *key_setting;	/* interned */
	const gchar                *rate_setting;	/* interned */
	const gchar                *pin_setting;	/* interned, nullable */
	/* A managed series follows one of its sources (axis_meta_set_followed()). */
	gint                        followed;	/* atomic */

	/* A provider that logs in (info->login): its token, in memory only.  One
	 * login at a time: the others wait for it, no longer than its deadline. */
	GMutex                      token_lock;
	GCond                       login_done;	/* (token_lock) a login ended */
	gboolean                    logging_in;	/* (token_lock) */
	gchar                      *token;		/* (token_lock) SECRET, wiped */
	gchar                      *token_for;	/* (token_lock) the fingerprint of the key and PIN it was got with */
	gint64                      token_us;	/* (token_lock) monotonic: when it was got */
	gchar                      *refused;	/* (token_lock) the fingerprint of a key and PIN a login refused */
	gchar                      *test_text;	/* (token_lock) what the latest "Test the key" said */
	gboolean                    test_ok;	/* (token_lock) */
	gint64                      test_us;	/* (token_lock) real time */
	/* When the provider's last answer to a search, a title or a lookup could
	 * not be read; 0 when the last one could (token_lock).  Beside it: why
	 * (cleaned, short), how many such answers in a row, with none readable
	 * between, and when its last readable one came. */
	gint64                      unreadable_us;	/* (token_lock) real time */
	gchar                      *unreadable_why;	/* (token_lock) nullable */
	guint                       unreadable_runs;	/* (token_lock) */
	gint64                      readable_us;	/* (token_lock) real time, 0: none since the start */
	/* A provider a person signs in to (info->signin): its refresh token's
	 * setting (SECRET, internal) and its sign-in (axis-meta-signin.c). */
	const gchar                *refresh_setting;	/* interned, nullable */
	struct _AxisMetaSignin     *signin;		/* nullable */
} AxisMetaProviderEntry;

typedef struct
{
	gchar *name;
	gchar *sql;
} AxisMetaReference;

struct _AxisMeta
{
	gint           refs;		/* atomic */
	AxisDbPool    *pool;
	AxisSettings  *settings;	/* owned reference, nullable */
	AxisDataDir   *data;		/* owned reference, nullable */
	gint           art_fd;		/* owned by @data; -1 without one */
	GPtrArray     *providers;	/* AxisMetaProviderEntry */
	GPtrArray     *references;	/* AxisMetaReference */
	AxisMetaTuning tuning;
	GCancellable  *cancel;		/* cancelled by axis_meta_stop() */
	gint           enabled;		/* atomic */
	gint           stopped;		/* atomic */
	guint          kinds_off;	/* atomic: AXIS_META_KIND_BIT()s of the kinds whose module is off */

	GMutex         lock;
	GCond          done;		/* (lock) a pending fetch ended */
	GHashTable    *inflight;	/* (lock) key -> AxisMetaPending */
	GHashTable    *answered;	/* (lock) key -> when it was last answered (monotonic us, boxed) */
	AxisMetaShare *share;		/* (lock) what people who are not administrators may ask about books */
	AxisMetaShare *music_share;	/* (lock) and about music, of the provider of music */
	gint64         share_clock_us;	/* (lock) tests: where the share's clocks stand; 0: they run */
	/* The fetches of an album's releases under way, one an album
	 * (axis_meta_music_fetch_releases()): title id (gint64 *, the flight's
	 * own) -> its flight, which a second caller waits for and shares. */
	GHashTable    *release_flights;	/* (lock) */
	GCond          flight_done;	/* (lock) a fetch of an album's releases ended */
	/* What pages ask of the provider of music (axis-meta-music-ask.c): key
	 * -> AxisMetaMusicAsk. */
	GHashTable    *asks;		/* (lock) */
	GCond          asked;		/* (lock) a round of one ended */
	GThreadPool   *ask_threads;	/* (lock) %NULL once stopped */
	GThreadPool   *ask_last_threads;	/* (lock) the same, of the asks that go last */
};

/* The asks (axis-meta-music-ask.c): made with the layer; ended, with their
 * threads awaited, once the layer's cancellable is cancelled; freed. */
void
axis_meta_music_asks_init(AxisMeta *self);

void
axis_meta_music_asks_stop(AxisMeta *self);

void
axis_meta_music_asks_clear(AxisMeta *self);

/* For tests: how many callers wait for the fetch of @title_id's releases
 * under way (axis_meta_music_fetch_releases()), 0 when none is. */
guint
axis_meta_music_release_waiters(
	AxisMeta *self,
	gint64    title_id
);

/* Whether every kind @entry serves is switched off
 * (axis_meta_set_kind_enabled()): it is then not asked at all. */
gboolean
axis_meta_provider_switched_off(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *entry
);

/* Sets @error, with @code, to "Open Library is not asked while the Books
 * module is off". */
void
axis_meta_set_switched_off(
	const AxisMetaProviderEntry  *entry,
	AxisMetaError                 code,
	GError                      **error
);

/* ── Fetching (axis-meta-fetch.c) ───────────────────────────────── */

typedef enum
{
	AXIS_META_ASK_SEARCH,
	AXIS_META_ASK_FIND,
	AXIS_META_ASK_TITLE,
	AXIS_META_ASK_SEASON,
	AXIS_META_ASK_ART,
	AXIS_META_ASK_ORDER
} AxisMetaAsk;

/* One question to one provider, and its outcome. */
typedef struct
{
	gint                   refs;		/* (meta lock) */
	gchar                 *key;
	AxisMetaAsk            ask;
	AxisMetaProviderEntry *provider;
	gint64                 began_us;	/* monotonic: when the caller began looking (before it read the store) */
	gint64                 asker;		/* the account of a person who is not an administrator and causes it; 0: anyone else */
	AxisMetaKind           kind;
	gchar                 *text;		/* search: what is sent; title, season, order: the provider's id; find: the scheme */
	gchar                 *query;		/* search: the saved search's key; find: the value; season, order: the source */
	gint                   number;		/* search: the year; season: its number */
	guint                  page;		/* search: the page of the answer (0 is 1) */
	AxisMetaArtSize        size;		/* art; text is the reference */
	gboolean               finished;	/* (meta lock) */
	gboolean               ok;		/* (meta lock) */
	GError                *error;		/* (meta lock) */
	/* A search or a find whose answer was read with books left out
	 * (axis_meta_fetch_note_partly()): how many, and why the first was;
	 * written before finished is, read after it (meta lock). */
	guint                  partly;
	gchar                 *partly_why;
	/* A person waits for the answer (axis_meta_ask_partly() with a wait):
	 * set before it is queued, read by its thread only. */
	gboolean               first;
	gboolean               last;		/* AxisMetaFetch's */
	/* How it went, for axis_meta_ask_here() (AxisMetaFetch's of the same
	 * names): written by the thread that ran it. */
	guint                  requests;
	gboolean               busy;
	gboolean               unconnected;
} AxisMetaPending;

struct _AxisMetaFetch
{
	AxisMeta              *meta;
	AxisMetaProviderEntry *provider;
	gint64                 deadline_us;	/* monotonic */
	GCancellable          *cancellable;
	/* During a login only (axis_meta_fetch_login()). */
	const gchar           *login_key;	/* SECRET, borrowed */
	const gchar           *login_pin;	/* SECRET, borrowed, nullable */
	gboolean               login_refused;	/* the login was answered 401 or 403 */
	/* During a search: what the provider said of the whole answer
	 * (axis_meta_fetch_set_found()); -1 and %FALSE when it said nothing. */
	gint64                 found_total;
	gboolean               found_more;
	/* The most questions of the provider's day that the questions asked
	 * with a share may take together (the refresh of follows, stages 4 and
	 * 5); 0 for a person's question, which has no share. */
	gint64                 share_limit;
	/* The most requests this fetch may send, and how many it has (every
	 * token taken counts: a retry too); 0 for no limit.  The refresh of
	 * followed artists (the Music module, stage 5) keeps within its share of
	 * the provider's hour with it (axis_meta_music_fetch_artist_albums_within()). */
	guint                  request_cap;
	guint                  requests;
	/* The status of the provider's last answer that was an error (a 4xx or
	 * a 5xx, axis_meta_fetch_report_failure()), 0 when none was: the
	 * refresh tells a question the provider refused from a provider that
	 * did not answer by it. */
	guint                  failed_status;
	/* Beside it, what that answer said of the limit that refused it: its
	 * Retry-After in seconds, -1 for none, and its X-RateLimit-Zone
	 * (AxisHttpResponse.ratelimit_zone).  MusicBrainz's provider tells a
	 * busy service from a limit on this address by them. */
	gint64                 failed_wait_s;
	gchar                  failed_zone[AXIS_HTTP_RATELIMIT_ZONE_BYTES];
	/* MusicBrainz's provider alone (axis-meta-musicbrainz.c, get()).  Until
	 * when (monotonic) a request turned away because the service is busy
	 * may be sent again; 0: a person's a few times, the background's once.
	 * Then the requests answered and those turned away so, and whether the
	 * last look-up failed for it. */
	gint64                 busy_until_us;
	/* No request starts at or after this (monotonic; 0: no such end), and
	 * whether the last look-up ended for that. */
	gint64                 end_us;
	gboolean               late;
	/* The last request failed for want of a connection
	 * (AxisHttpResponse.unconnected). */
	gboolean               unconnected;
	/* For a provider that is sent one request at a time
	 * (info->keep_connection), monotonic: until when the request may wait
	 * for the one that is out (0: for its own turn's time), and by when its
	 * connection must be open (0: the limit for that alone); then when a
	 * request of it was last sent. */
	gint64                 free_by_us;
	gint64                 connect_by_us;
	gint64                 sent_us;
	guint                  answered;
	guint                  turned_away;
	gboolean               busy;
	/* Works the provider's answers held that its reader left out
	 * (axis_meta_fetch_note_left_out()): a list of works is then not
	 * whole. */
	guint                  left_out;
	/* Books a search's or a find's answers held that its reader left out
	 * (axis_meta_fetch_note_partly()), and why the first was (owned): the
	 * lookup is then not whole, and is not kept as a fresh one. */
	guint                  partly;
	gchar                 *partly_why;
	/* A person waits for this request: its token goes before the
	 * background's (axis_meta_limiter_acquire_first()). */
	gboolean               first;
	/* Its token goes after everybody's, the background's too
	 * (axis_meta_limiter_acquire_alone_last()); only at a provider that is
	 * sent one request at a time. */
	gboolean               last;
};

/* Wipes and frees a provider's token state (axis-meta.c's entry_free()). */
void
axis_meta_fetch_clear_provider(AxisMetaProviderEntry *provider);

/* The login fields of @status: refused, a token held, the latest test. */
void
axis_meta_fetch_login_status(
	AxisMeta               *self,
	AxisMetaProviderEntry  *provider,
	AxisMetaProviderStatus *status
);

AxisMetaPending *
axis_meta_pending_new(
	AxisMetaAsk            ask,
	AxisMetaProviderEntry *provider
);

/* Runs @pending on a fetch thread of its provider unless the same question
 * is being fetched already, and waits for it at most @wait_ms (0: does not
 * wait at all).  Takes @pending.  Returns: %TRUE if it ended in time with
 * success; otherwise *@error says why (also "not answered in time"). */
gboolean
axis_meta_ask(
	AxisMeta         *self,
	AxisMetaPending  *pending,
	guint             wait_ms,
	GError          **error
);

/* axis_meta_ask(), and on success what the answer of a search or a find
 * left out (AxisMetaPending.partly and .partly_why, copied; 0 and %NULL
 * when it left nothing out, or when the store held the answer already). */
gboolean
axis_meta_ask_partly(
	AxisMeta         *self,
	AxisMetaPending  *pending,
	guint             wait_ms,
	guint            *partly,
	gchar           **partly_why,
	GError          **error
);

/* Runs @pending here and now (for the refresh job), storing what it gets. */
gboolean
axis_meta_ask_now(
	AxisMeta         *self,
	AxisMetaPending  *pending,
	GCancellable     *cancellable,
	GError          **error
);

/* Runs @pending here and now for a person who waits for it, storing what it
 * gets: before the background's requests, its turn waited for at most
 * AXIS_META_MUSIC_PERSON_WAIT_MS, until @cancellable is cancelled; with
 * @read's .last, after them, its turn waited for as long as theirs.  What the
 * answer left out as axis_meta_ask_partly(), and how it went into @read
 * (its requests, busy and unconnected). */
gboolean
axis_meta_ask_here(
	AxisMeta           *self,
	AxisMetaPending    *pending,
	GCancellable       *cancellable,
	guint              *partly,
	gchar             **partly_why,
	AxisMetaMusicRead  *read,
	GError            **error
);

void
axis_meta_pending_unref(
	AxisMeta        *self,
	AxisMetaPending *pending
);

/* Creates the fetch threads of a provider (axis-meta.c calls it). */
void
axis_meta_fetch_init_provider(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider
);

/* The provider's key, or %NULL; free with axis_meta_secret_free(). */
gchar *
axis_meta_provider_key(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
);

void
axis_meta_secret_free(gchar *secret);

/* The requests a second the provider is held to now: its rate setting, and
 * its limit without a contact while none is set. */
gdouble
axis_meta_provider_rate(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
);

/* How long opening a kept connection may take (AXIS_META_CONNECT_TIMEOUT_MS,
 * or the tests' limit). */
guint
axis_meta_fetch_connect_ms(const AxisMetaFetch *fetch);

/* Waits for the provider's budget, as long as @fetch may. */
gboolean
axis_meta_fetch_take_token(
	AxisMetaFetch  *fetch,
	GError        **error
);

/* What a failed request means for the provider (its limiter) and the
 * caller (an %AXIS_META_ERROR). */
void
axis_meta_fetch_report_failure(
	AxisMetaFetch          *fetch,
	const AxisHttpResponse *response,
	const GError           *local,
	GError                **error
);

/* The connection to @fetch's provider: its API origin (or its image origin,
 * which gets no credential), with @auth in its key header and @secret
 * blanked out of every message. */
AxisHttpConfig
axis_meta_fetch_config(
	AxisMetaFetch  *fetch,
	gboolean        image,
	const gchar    *auth,
	const gchar    *secret,
	const gchar    *agent
);

/* The User-Agent for @provider (transfer full). */
gchar *
axis_meta_fetch_user_agent(
	AxisMeta                    *self,
	const AxisMetaProviderEntry *provider
);

/* Marks @provider's answers readable, or not (@why: the error, an
 * %AXIS_META_ERROR_UNREADABLE), for AxisMetaProviderStatus.unreadable_us,
 * .unreadable_why, .unreadable_runs and .readable_us. */
void
axis_meta_fetch_mark_readable(
	AxisMetaProviderEntry *provider,
	gboolean               readable,
	const GError          *why
);

/* The reason of an %AXIS_META_ERROR_UNREADABLE @error in short, safe to
 * show: its message without "<label>'s answer cannot be read: " or "the
 * answer cannot be used: " before it, cleaned and cut to
 * %AXIS_META_UNREADABLE_WHY_MAX_CHARS. */
gchar *
axis_meta_fetch_unreadable_why(
	const GError                *error,
	const AxisMetaProviderInfo  *info
);

/* ── Signing in (axis-meta-signin.c) ────────────────────────────── */

/* A provider's sign-in, made by axis_meta_add_provider() for a provider
 * with info->signin. */
struct _AxisMetaSignin *
axis_meta_signin_new(void);

/* Ends a sign-in waiting for a person and waits for its thread (from
 * axis_meta_stop(); the sign-in can be started again after). */
void
axis_meta_signin_stop(AxisMetaProviderEntry *provider);

/* Wipes and frees (axis-meta.c's entry_free(), after the stop). */
void
axis_meta_signin_free(struct _AxisMetaSignin *signin);

/* Whether Axis holds a sign-in to @provider now (a client id and a token);
 * its images are fetched only then. */
gboolean
axis_meta_signin_held(
	AxisMeta              *self,
	AxisMetaProviderEntry *provider
);

/* The sign-in's part of @status. */
void
axis_meta_signin_fill_status(
	AxisMeta               *self,
	AxisMetaProviderEntry  *provider,
	AxisMetaProviderStatus *status
);

/* A GET on the image origin (no key), within the budget. */
gboolean
axis_meta_fetch_image(
	AxisMetaFetch  *fetch,
	const gchar    *path,
	GBytes        **body,
	gchar         **content_type,
	GError        **error
);

AxisMetaProviderEntry *
axis_meta_entry_find(
	AxisMeta    *self,
	const gchar *name
);

/* ── The music catalogue (axis-meta-music-store.c) ─────────────── */

/* An album's part of @title (stored as the title @id_text in the same
 * transaction): its types and credit when @record, and its cover. */
gboolean
axis_meta_music_store_album(
	AxisDbConn           *conn,
	const gchar          *id_text,
	const AxisMetaTitle  *title,
	gboolean              record,
	GError              **error
);

/* The album parts of the albums among @titles (stored ones), loaded. */
gboolean
axis_meta_music_store_load_albums(
	AxisDbConn  *conn,
	GPtrArray   *titles,
	GError     **error
);

/* @artist stored in its own transaction: found by its id (or, when @asked
 * names another id, the one MusicBrainz merged into it, kept among its
 * former ids) and updated, or added. */
gboolean
axis_meta_music_store_artist(
	AxisDbConn                 *conn,
	const AxisMetaMusicArtist  *artist,
	const gchar                *asked,
	gint64                     *id,
	GError                    **error
);

/* The artist's release groups were just read, the whole list or not. */
gboolean
axis_meta_music_store_artist_groups(
	AxisDbConn   *conn,
	gint64        artist_id,
	gboolean      whole,
	GError      **error
);

/* The artist @id, else the one of @mbid (its own or a former id). */
gboolean
axis_meta_music_store_load_artist(
	AxisDbConn            *conn,
	gint64                 id,
	const gchar           *mbid,
	AxisMetaMusicArtist  **artist,
	GError               **error
);

/* The artists @ids, in that order (missing ones left out). */
gboolean
axis_meta_music_store_load_artists(
	AxisDbConn  *conn,
	GArray      *ids,
	GPtrArray  **artists,
	GError     **error
);

/* The albums whose credit names the artist. */
gboolean
axis_meta_music_store_artist_albums(
	AxisDbConn  *conn,
	gint64       artist_id,
	GArray     **title_ids,
	GError     **error
);

/* The stored artists whose name contains @words, case aside: those named
 * @words first, at most @most. */
gboolean
axis_meta_music_store_find_artists(
	AxisDbConn   *conn,
	const gchar  *words,
	guint         most,
	GArray      **artist_ids,
	GError      **error
);

/* The stored albums whose title contains @words, case aside, or whose credit
 * names an artist whose name does: those of that title first, then the
 * latest, at most @most. */
gboolean
axis_meta_music_store_find_albums(
	AxisDbConn   *conn,
	const gchar  *words,
	guint         most,
	GArray      **title_ids,
	GError      **error
);

/* @releases of the album @title_id stored with their media, tracks,
 * recordings and credits, a group of them in each transaction (so that the
 * title lock is held for one group at a time), until
 * %AXIS_META_MUSIC_MAX_ALBUM_TRACKS tracks: the releases past them are left
 * out (*@left_out, nullable), and the list is then not whole.  Then, in a
 * transaction of its own: when @listing (a list of the album's releases),
 * the time it was read and whether it was @whole, which alone marks the
 * releases it did not name gone (an empty list is not whole while the album
 * has releases stored); the album's reference release for @region, and its
 * cover.  *@taken_whole (nullable) is whether the list was taken as whole.
 * A failure part of the way keeps the groups stored before it, and the time
 * the list was read stays as it was. */
gboolean
axis_meta_music_store_releases(
	AxisDbConn       *conn,
	gint64            title_id,
	const GPtrArray  *releases,
	gboolean          listing,
	gboolean          whole,
	const gchar      *region,
	gboolean         *taken_whole,
	guint            *left_out,
	GError          **error
);

/* The stored releases of the album @title_id, with their media and, with
 * @tracks, their tracks and credits. */
gboolean
axis_meta_music_store_load_releases(
	AxisDbConn   *conn,
	gint64        title_id,
	gboolean      tracks,
	GPtrArray   **releases,
	GError      **error
);

/* ── The store (axis-meta-store.c) ──────────────────────────────── */

/* Stores @title (its provider's answer) in one transaction: found by any of
 * its identifiers and updated in place, or added; two records that turn
 * out to be one title are merged.  A field the answer lacks keeps what was
 * stored. */
gboolean
axis_meta_store_title(
	AxisDbConn           *conn,
	const AxisMetaTitle  *title,
	gint64               *id,
	GError              **error
);

/* As axis_meta_store_title(), for an answer of a @secondary provider: one
 * about a title another provider's record made adds its identifiers, other
 * names and own seasons only.  Every store follows the cross-id rule: a claim
 * about another scheme's identifier never merges two titles that each hold
 * their own provider's record (meta_id_claim keeps it). */
gboolean
axis_meta_store_title_from(
	AxisDbConn           *conn,
	const AxisMetaTitle  *title,
	gboolean              secondary,
	gint64               *id,
	GError              **error
);

/* (add-books-module, stage 4.)  The series of @list as @provider listed it
 * (its name and count updated, or added under its key), and its members:
 * the works @ids (stored already, parallel to @list->places) at their
 * places, and, unless the answer was cut (@list->cut), no other work of it.
 * A work's places in other series stay. */
gboolean
axis_meta_store_series_members(
	AxisDbConn                *conn,
	const gchar               *provider,
	const AxisMetaSeriesList  *list,
	GArray                    *ids,
	gint64                    *series_id,
	GError                   **error
);

/* The stored title @id: with its ids, and when @full its other names and
 * seasons; *@title %NULL when there is none. */
gboolean
axis_meta_store_load_title(
	AxisDbConn     *conn,
	gint64          id,
	gboolean        full,
	AxisMetaTitle **title,
	GError        **error
);

/* The brief records of @ids, in that order (missing ones left out). */
gboolean
axis_meta_store_load_titles(
	AxisDbConn  *conn,
	GArray      *ids,
	GPtrArray  **titles,
	GError     **error
);

/* The stored title of @kind with identifier @scheme:@value, or 0. */
gboolean
axis_meta_store_find_id(
	AxisDbConn   *conn,
	AxisMetaKind  kind,
	const gchar  *scheme,
	const gchar  *value,
	gint64       *id,
	GError      **error
);

/* A saved lookup: *@found, its result ids and when it was fetched (0 for
 * one saved partly read: never fresh); and, for a page of a search,
 * *@total (nullable: -1 when the provider did not say) and *@more
 * (nullable). */
gboolean
axis_meta_store_get_lookup(
	AxisDbConn   *conn,
	const gchar  *provider,
	AxisMetaKind  kind,
	const gchar  *lookup,
	const gchar  *query,
	gint          year,
	gboolean     *found,
	GArray      **ids,
	gint64       *fetched_us,
	gint64       *total,
	gboolean     *more,
	GError      **error
);

/* Saves a lookup; @total is -1 when the provider did not say.  A lookup
 * whose answer was read with books left out (@partly) is saved as fetched
 * at the epoch: shown, but never fresh, so that the next ask goes to the
 * provider again. */
gboolean
axis_meta_store_put_lookup(
	AxisDbConn   *conn,
	const gchar  *provider,
	AxisMetaKind  kind,
	const gchar  *lookup,
	const gchar  *query,
	gint          year,
	GArray       *ids,
	gint64        total,
	gboolean      more,
	gboolean      partly,
	GError      **error
);

/* The lookup that keeps page @page of a search: "search", "search2", ...
 * (transfer full). */
gchar *
axis_meta_search_lookup_name(guint page);

/* Stores a season of @source with its episodes (replacing the episodes
 * stored for that source). */
gboolean
axis_meta_store_season(
	AxisDbConn            *conn,
	gint64                 title_id,
	const gchar           *source,
	const AxisMetaSeason  *season,
	GError               **error
);

/* Stores every season of @source with its episodes in one transaction, the
 * seasons of @source it lacks removed; no other source's season changes. */
gboolean
axis_meta_store_order(
	AxisDbConn       *conn,
	gint64            title_id,
	const gchar      *source,
	const GPtrArray  *seasons,
	GError          **error
);

/* The stored season of @source with its episodes; *@season %NULL when there
 * is none.  *@is_current: it is the source's latest season. */
gboolean
axis_meta_store_load_season(
	AxisDbConn      *conn,
	gint64           title_id,
	const gchar     *source,
	gint             number,
	AxisMetaSeason **season,
	gboolean        *is_current,
	GError         **error
);

/* The title was shown on a page now (written at most hourly). */
gboolean
axis_meta_store_mark_viewed(
	AxisDbConn  *conn,
	gint64       id,
	GError     **error
);

/* Today's date by the database's clock, "YYYY-MM-DD". */
gchar *
axis_meta_store_today(
	AxisDbConn  *conn,
	GError     **error
);

/* ── Artwork (axis-meta-art.c) ──────────────────────────────────── */

/* Runs an artwork question (a pending fetch of kind ART). */
gboolean
axis_meta_art_fetch_now(
	AxisMeta         *self,
	AxisMetaFetch    *fetch,
	const gchar      *ref,
	AxisMetaArtSize   size,
	gchar           **hash,
	GError          **error
);

/* ── Helpers ────────────────────────────────────────────────────── */

/* The text form of a PostgreSQL text[] holding @items. */
gchar *
axis_meta_sql_text_array(GPtrArray *items);

/* The text form of a bigint[]. */
gchar *
axis_meta_sql_int_array(GArray *ids);

/* Store and database errors as the layer's (the message kept). */
void
axis_meta_set_failed(
	GError      **error,
	const GError *cause
);

G_END_DECLS

#endif /* AXIS_META_PRIVATE_H */
