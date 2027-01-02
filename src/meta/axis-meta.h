/*
 * axis-meta.h - the metadata layer: what exists (films, series, their
 * seasons and episodes, their identifiers), from providers, kept locally
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Providers (meta/axis-meta-provider.h) are spoken to directly with the
 * user's own keys.  Every answer used is kept (0018_metadata.sql), and
 * pages and jobs ask this layer, which answers from the store and says how
 * old the answer is:
 *
 *  - An answer missing or older than its freshness limit is fetched again:
 *    the question is queued for that provider's own fetch threads, and the
 *    caller waits for it at most @wait_ms (an interactive search: a few
 *    seconds), then gets what the store has, with the reason the provider
 *    did not answer.  A provider being down is never an error here: the
 *    saved answer is shown, with the time it was fetched.  A fetch that
 *    outlives its waiter goes on and is stored when it ends.
 *  - The same question asked twice at once is one fetch.
 *  - Identity is the external identifier, never the text: the same title
 *    found by a search and by an identifier is one record, and a title
 *    fetched again is updated in place.  An answer that cannot be read is
 *    a failure of that request and changes nothing stored.
 *  - Freshness (settings, metadata.fresh_*): searches a day; a film not yet
 *    released or a series still running a day; a released film thirty
 *    days; an ended series ninety; the current season's episodes a day
 *    (other seasons' as a released film); negative answers a day.
 *  - The refresh job (meta.refresh, every 15 minutes) works through what is
 *    stale, oldest first, within each provider's rate limit, only for
 *    titles something refers to: viewed within metadata.viewed_window, or
 *    named by a reference a module added (axis_meta_add_reference()).
 *  - Artwork is fetched once from the provider's image origin, checked
 *    (meta/axis-meta-image.h: JPEG, PNG or WebP, within the size and
 *    dimension limits, its declared type the one its bytes show), stored in
 *    the data directory under its content hash and served by the daemon at
 *    /art/<hash>.  A cleanup job (meta.artwork.cleanup, hourly) removes what
 *    no title refers to and keeps the total under metadata.artwork_cap,
 *    least recently used first.
 *
 * What leaves the machine: the search text or a title's identifier, the
 * key (in a header, to its provider's API origin only) and a user agent
 * naming Axis and its version, and for a provider that asks for one the
 * contact address an administrator set (books.contact, for Open Library; the
 * Books module's direct sources that ask for one get it too).
 * Search text is never logged.
 *
 * Threads: the reads, the jobs and the artwork functions block on the
 * database and the network: call them from a worker thread.  Create, start
 * and stop the layer on the main thread.
 */

#ifndef AXIS_META_H
#define AXIS_META_H

#include <glib.h>

#include "core/axis-data-dir.h"
#include "core/axis-settings.h"
#include "db/axis-db-pool.h"
#include "jobs/axis-job-context.h"
#include "meta/axis-meta-limit.h"
#include "meta/axis-meta-model.h"
#include "meta/axis-meta-provider.h"

G_BEGIN_DECLS

#define AXIS_META_MODULE_ID           "metadata"
#define AXIS_META_QUEUE               "metadata"
#define AXIS_META_REFRESH_KIND        "meta.refresh"
#define AXIS_META_CLEANUP_KIND        "meta.artwork.cleanup"
#define AXIS_META_REFRESH_SCHEDULE    "meta.refresh"
#define AXIS_META_CLEANUP_SCHEDULE    "meta.artwork.cleanup"
#define AXIS_META_REFRESH_INTERVAL_S  900
#define AXIS_META_CLEANUP_INTERVAL_S  3600

#define AXIS_META_SETTING_FRESH_SEARCH     "metadata.fresh_search"
#define AXIS_META_SETTING_FRESH_UNRELEASED "metadata.fresh_unreleased"
#define AXIS_META_SETTING_FRESH_RELEASED   "metadata.fresh_released"
#define AXIS_META_SETTING_FRESH_ENDED      "metadata.fresh_ended"
#define AXIS_META_SETTING_FRESH_SEASON     "metadata.fresh_current_season"
#define AXIS_META_SETTING_FRESH_NEGATIVE   "metadata.fresh_negative"
#define AXIS_META_SETTING_VIEWED_WINDOW    "metadata.viewed_window"
#define AXIS_META_SETTING_ARTWORK_CAP      "metadata.artwork_cap"

/* How long an interactive question waits for its provider by default. */
#define AXIS_META_DEFAULT_WAIT_MS     4000

/* One request's deadline at the provider. */
#define AXIS_META_REQUEST_TIMEOUT_MS  10000
/* And one for opening the connection, before it, of a provider whose
 * connection is kept (AxisMetaProviderInfo.keep_connection). */
#define AXIS_META_CONNECT_TIMEOUT_MS  30000

/* The largest answer read from a provider's API. */
#define AXIS_META_MAX_ANSWER_BYTES    (2 * 1024 * 1024)

/* Artwork is refused beyond these. */
#define AXIS_META_ART_MAX_BYTES       (4 * 1024 * 1024)
#define AXIS_META_ART_MAX_SIDE        10000
#define AXIS_META_ART_MAX_PIXELS      40000000

/* At most this many titles and seasons of one provider per refresh run. */
#define AXIS_META_REFRESH_BATCH       200

/* Saved searches are dropped this long after they were fetched. */
#define AXIS_META_SEARCH_KEEP_S       (30 * 24 * 3600)

typedef struct _AxisMeta AxisMeta;

/**
 * axis_meta_new:
 * @pool: the database, which must outlive the layer
 * @settings: (nullable): the settings store (%NULL: defaults, and no
 *   provider has a key)
 * @data: (nullable): the data directory; %NULL keeps no artwork
 * @error: (nullable): an %AXIS_ERROR_DATA_DIR when the artwork directory
 *   cannot be made in @data (the message names it)
 *
 * Returns: (transfer full) (nullable): the layer, reference counted; it has
 *   no provider yet
 */
AxisMeta *
axis_meta_new(
	AxisDbPool    *pool,
	AxisSettings  *settings,
	AxisDataDir   *data,
	GError       **error
);

AxisMeta *
axis_meta_ref(AxisMeta *self);

void
axis_meta_unref(AxisMeta *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMeta, axis_meta_unref)

/**
 * axis_meta_add_provider:
 * @info: (transfer none): the provider; it must outlive the layer (a static
 *   table, normally)
 *
 * Adds a provider, before the module is registered (its key and rate
 * settings are part of the module's settings).  Fails with
 * %AXIS_META_ERROR_INVALID when its name or an origin is not valid, it
 * serves no kind, lacks a function, or a provider of that name exists.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_meta_add_provider(
	AxisMeta                    *self,
	const AxisMetaProviderInfo  *info,
	GError                     **error
);

/**
 * axis_meta_add_reference:
 * @name: what refers to titles ("wanted", "library"), for messages
 * @sql: one SELECT statement (no ';') whose only column is the id of a
 *   meta_title that is referred to; a constant of the module's own code,
 *   never built from input
 *
 * Something that refers to titles, so that the refresh job keeps them
 * current (a wanted list, the library's identified files).  Before the
 * layer is used.  Returns: %FALSE (and a critical) for a statement that is
 * not of that form.
 */
gboolean
axis_meta_add_reference(
	AxisMeta    *self,
	const gchar *name,
	const gchar *sql
);

/**
 * axis_meta_get_setting_table:
 *
 * The module's settings: freshness, the artwork cap, and each provider's
 * key ("metadata.<name>_key", a secret) and rate ("metadata.<name>_rate").
 * The table lives as long as the process.
 *
 * Returns: (transfer none): settings ended by an entry whose key is %NULL
 */
const AxisSettingInfo *
axis_meta_get_setting_table(AxisMeta *self);

/**
 * AxisMetaTuning:
 * @request_timeout_ms: one request's deadline (0: the default)
 * @background_ms: how long a fetch nobody waits for may wait for its
 *   provider's budget (0: a minute)
 * @art_patience_ms: how long a picture leaves half of the budget to questions
 *   (0: AXIS_META_ART_PATIENCE_MS)
 * @signin_poll_ms: a sign-in's polls are this far apart, and slow_down adds
 *   this (0: as the provider says)
 *
 * For tests.
 */
typedef struct
{
	guint request_timeout_ms;
	guint background_ms;
	guint token_renew_s;	/* a login's token is renewed after this (0: AXIS_META_TOKEN_RENEW_S) */
	guint signin_poll_ms;
	guint art_patience_ms;
	guint person_busy_ms;	/* 0: AXIS_META_MUSICBRAINZ_PERSON_BUSY_MS */
	guint music_ask_pause_ms;	/* 0: AXIS_META_MUSIC_ASK_PAUSE_MS */
	guint music_ask_bound_ms;	/* 0: AXIS_META_MUSIC_ASK_BOUND_MS */
} AxisMetaTuning;

void
axis_meta_set_tuning(
	AxisMeta             *self,
	const AxisMetaTuning *tuning
);

/* The module's switch (its start and stop hooks). */
void
axis_meta_set_enabled(
	AxisMeta *self,
	gboolean  enabled
);

/**
 * axis_meta_set_kind_enabled:
 * @kind: the kind a media module is about (%AXIS_META_KIND_BOOK)
 * @enabled: whether that module is on
 *
 * A provider that serves only kinds that are switched off is not asked at
 * all: no search, lookup, refresh or image goes to it, and a request of it
 * fails with %AXIS_META_ERROR_UNAVAILABLE ("Open Library is not asked while
 * the Books module is off").  What is stored is still read and shown.
 * Every kind is on until its module says otherwise: the module calls this
 * when it is made, started and stopped.  Any thread.
 */
void
axis_meta_set_kind_enabled(
	AxisMeta     *self,
	AxisMetaKind  kind,
	gboolean      enabled
);

gboolean
axis_meta_is_enabled(AxisMeta *self);

/**
 * axis_meta_stop:
 *
 * Cancels what is being fetched and waits for the fetch threads.  Call it
 * after the job queue has stopped (its jobs use the layer); the layer
 * answers from the store only from then on.
 */
void
axis_meta_stop(AxisMeta *self);

AxisDbPool *
axis_meta_get_pool(AxisMeta *self);

/* ── Name keys ──────────────────────────────────────────────────── */

/**
 * axis_meta_name_keys:
 * @title: (nullable): a title's name
 * @original_title: (nullable): its original name
 * @other_names: (nullable) (array zero-terminated=1): its other names
 *
 * What meta_title.name_keys holds (0029_title_lists.sql): the comparison key
 * (axis_release_title_key()) of each name, once each, joined by '|'.  A list
 * filters by name by looking for the key of what was typed in it, so case,
 * accents, punctuation and roman numerals do not matter.
 *
 * Returns: (transfer full): the keys ("" when no name has one)
 */
gchar *
axis_meta_name_keys(
	const gchar        *title,
	const gchar        *original_title,
	const gchar *const *other_names
);

/**
 * axis_meta_fill_name_keys:
 * @limit: at most this many titles
 * @filled: (out) (optional): how many were filled
 *
 * Fills in name_keys for titles stored before it existed (every title
 * stored since gets them with it).  Cheap when there are none (an index of
 * the missing).  Blocks: a worker thread.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_meta_fill_name_keys(
	AxisMeta  *self,
	guint      limit,
	guint     *filled,
	GError   **error
);

/**
 * axis_meta_fill_every_name_key:
 * @pool: the database, migrated
 *
 * Fills in every missing name_keys, in batches, until none is missing: the
 * daemon's start, after the migrations and before anything reads them, so
 * that a migration that empties keys made by an earlier comparison
 * (0052_identify_hunt_fixes.sql) leaves no time in which a page or the
 * view of episode files reads them empty.  Blocks.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_meta_fill_every_name_key(
	AxisDbPool  *pool,
	GError     **error
);

/* ── Providers ──────────────────────────────────────────────────── */

guint
axis_meta_n_providers(AxisMeta *self);

const AxisMetaProviderInfo *
axis_meta_provider_at(
	AxisMeta *self,
	guint     index
);

/* Returns: (nullable): the provider called @name */
const AxisMetaProviderInfo *
axis_meta_provider_find(
	AxisMeta    *self,
	const gchar *name
);

/**
 * AxisMetaProviderStatus:
 * @info: the provider
 * @needs_key: it takes a key
 * @key_set: one is set (never what it is): stored on the Settings page, or
 *   given by the environment
 * @key_given_by: (nullable): what gave it when the environment did
 *   ("AXIS_TVDB_KEY_FILE"; axis_settings_give()): the page then names it and
 *   offers no way to change the key
 * @pin_given_by: (nullable): the same for the PIN its login sends beside the
 *   key (TheTVDB's, "AXIS_TVDB_PIN_FILE")
 * @limit: its budget and its state
 * @logs_in: its key is exchanged for a token (AxisMetaProviderInfo.login)
 * @key_refused: its login refused the key and PIN set now: nothing is sent
 *   to it until they change
 * @answered: it answered a request since the daemon started (a refusal is
 *   an answer): until it has, whether it refuses the key set now is not
 *   known, since a refusal is known in memory only
 * @has_token: a token is held (never what it is)
 * @test_text: (nullable): what the latest "Test the key" said, safe to show
 * @test_ok: whether it worked
 * @test_us: when (real time), 0 if never
 * @signs_in: a person signs Axis in to it (AxisMetaProviderInfo.signin)
 * @signed_in: Axis is signed in to it now
 * @day_spent: its budget for the day is spent: nothing is sent to it until
 *   the day renews
 * @unreadable_us: when its last answer to a search, a title or a lookup
 *   could not be read (real time); 0 when the last one could
 * @unreadable_why: (nullable): why that answer could not be read, in short
 *   and safe to show (at most %AXIS_META_UNREADABLE_WHY_MAX_CHARS); %NULL
 *   when the last one could
 * @unreadable_runs: how many of its answers in a row could not be read,
 *   with none that could between; 0 when the last one could
 * @readable_us: when its last answer that could be read came (real time);
 *   0 when none came since the daemon started
 *
 * axis_meta_provider_ready() says whether it can be asked.  An answer that
 * did not come (a time-out, a 5xx, a GraphQL error that is not about the
 * question's shape) changes none of the last four.
 */
typedef struct
{
	const AxisMetaProviderInfo *info;
	gboolean                    needs_key;
	gboolean                    key_set;
	AxisMetaLimitStatus         limit;
	gboolean                    logs_in;
	gboolean                    key_refused;
	gboolean                    answered;
	gboolean                    has_token;
	gchar                      *test_text;
	gboolean                    test_ok;
	gint64                      test_us;
	gchar                      *key_given_by;
	gchar                      *pin_given_by;
	gboolean                    signs_in;
	gboolean                    signed_in;
	gboolean                    day_spent;
	gint64                      unreadable_us;
	gchar                      *unreadable_why;
	guint                       unreadable_runs;
	gint64                      readable_us;
} AxisMetaProviderStatus;

/* The most characters of AxisMetaProviderStatus.unreadable_why. */
#define AXIS_META_UNREADABLE_WHY_MAX_CHARS 300

void
axis_meta_provider_status(
	AxisMeta               *self,
	guint                   index,
	AxisMetaProviderStatus *status
);

void
axis_meta_provider_status_clear(AxisMetaProviderStatus *status);

/* Whether the provider of @status can be asked now: it needs no key or has
 * one, and it needs no sign-in or Axis is signed in with budget left. */
gboolean
axis_meta_provider_ready(const AxisMetaProviderStatus *status);

/**
 * axis_meta_provider_for_kind:
 * @after: (nullable): a provider: only those after it are considered
 *
 * The first provider (in the order they were added) that serves @kind, is
 * not secondary and can be asked now (axis_meta_provider_ready()); with
 * @after, the next such one after it (the one to fall back to).
 *
 * Returns: (nullable): the provider
 */
const AxisMetaProviderInfo *
axis_meta_provider_for_kind(
	AxisMeta                   *self,
	AxisMetaKind                kind,
	const AxisMetaProviderInfo *after
);

/* ── Signing in (axis-meta-signin.c) ────────────────────────────── */

/**
 * AxisMetaSigninState:
 * @AXIS_META_SIGNIN_UNAVAILABLE: the provider has no sign-in, or no client
 *   id is set (a build without one, or the setting emptied)
 * @AXIS_META_SIGNIN_SIGNED_OUT: not signed in
 * @AXIS_META_SIGNIN_WAITING: a code is shown, waiting for a person to
 *   approve Axis at the provider
 * @AXIS_META_SIGNIN_SIGNED_IN: signed in
 * @AXIS_META_SIGNIN_REFUSED: the provider refused the refresh token: the
 *   sign-in ended, and nothing is sent until a person signs in again
 * @AXIS_META_SIGNIN_LOST: the answer to a renewal of the refresh token was
 *   lost (the daemon stopped, or the network failed, after it was sent):
 *   the token may have been spent, so it is not sent again, and a person
 *   signs in again
 */
typedef enum
{
	AXIS_META_SIGNIN_UNAVAILABLE,
	AXIS_META_SIGNIN_SIGNED_OUT,
	AXIS_META_SIGNIN_WAITING,
	AXIS_META_SIGNIN_SIGNED_IN,
	AXIS_META_SIGNIN_REFUSED,
	AXIS_META_SIGNIN_LOST
} AxisMetaSigninState;

/**
 * AxisMetaSigninStatus:
 * @state: where the sign-in is
 * @user_code: (nullable): while waiting, the code a person types
 * @link: (nullable): while waiting, where they type it
 * @link_complete: (nullable): while waiting, the address with the code in
 *   it, when the provider gave one on its own host
 * @expires_us: while waiting, when the code expires (real time)
 * @signed_in_us: signed in: since when (real time)
 * @ended_us: refused or lost: when (real time)
 * @problem: (nullable): what ended the last attempt to sign in, safe to
 *   show ("The code expired before Axis was approved.")
 * @budget_limit: the day's requests
 * @budget_used: how many of them are used
 * @budget_reset_us: when the day renews (real time), 0 if not known
 * @budget_from_provider: the figures are the provider's own (its RateLimit
 *   headers); otherwise Axis counted its own requests since midnight UTC
 * @share_used: of today's requests, how many were asked with a share (the
 *   refresh of follows, axis_meta_fetch_series_works()), counted by Axis
 *   since midnight UTC
 *
 * Never a token, a device code or anything the provider could use as one.
 */
typedef struct
{
	AxisMetaSigninState  state;
	gchar               *user_code;
	gchar               *link;
	gchar               *link_complete;
	gint64               expires_us;
	gint64               signed_in_us;
	gint64               ended_us;
	gchar               *problem;
	gint64               budget_limit;
	gint64               budget_used;
	gint64               budget_reset_us;
	gboolean             budget_from_provider;
	gint64               share_used;
} AxisMetaSigninStatus;

/* The sign-in of the provider @name (reads the store). */
void
axis_meta_signin_get_status(
	AxisMeta             *self,
	const gchar          *name,
	AxisMetaSigninStatus *status
);

void
axis_meta_signin_status_clear(AxisMetaSigninStatus *status);

/* Of today's requests to the provider @name, how many were asked with a
 * share (the refresh of follows), as AxisMetaSigninStatus.share_used, read
 * from memory only; 0 for a provider with no sign-in. */
gint64
axis_meta_signin_share_used(
	AxisMeta    *self,
	const gchar *name
);

/**
 * axis_meta_signin_start:
 *
 * Starts a sign-in to the provider @name: asks it for a code (one request,
 * which may block for its deadline), then asks every interval, on a thread
 * of its own, whether a person approved Axis, until they do, refuse, the
 * code expires, axis_meta_signin_cancel() or the daemon stops.  A sign-in
 * already waiting is kept.  While Axis is signed in it is refused
 * (AXIS_META_ERROR_INVALID): sign out first.
 *
 * Returns: %TRUE if a code is shown now; otherwise *@error says why
 */
gboolean
axis_meta_signin_start(
	AxisMeta     *self,
	const gchar  *name,
	GError      **error
);

/* Stops waiting for a person (the code is forgotten). */
void
axis_meta_signin_cancel(
	AxisMeta    *self,
	const gchar *name
);

/**
 * axis_meta_signin_sign_out:
 * @revoked: (out) (optional): the provider confirmed it revoked the token
 *
 * Signs out of the provider @name: revokes the refresh token at the
 * provider (which ends its access token too), then forgets both tokens and
 * the sign-in, whatever the revocation answered.  When it was not
 * confirmed, the person removes Axis at the provider
 * (AxisMetaSigninInfo.account_url).
 *
 * Returns: %FALSE only if the store could not forget the sign-in
 */
gboolean
axis_meta_signin_sign_out(
	AxisMeta     *self,
	const gchar  *name,
	gboolean     *revoked,
	GError      **error
);

/* Whether @info may be offered: it is not secondary, or its key is set
 * (a provider that needs none is always offered). */
gboolean
axis_meta_provider_offered(
	AxisMeta                   *self,
	const AxisMetaProviderInfo *info
);

/**
 * axis_meta_set_followed:
 * @sources: (array zero-terminated=1) (nullable): the sources of numbering
 *   that managed series follow now ("tmdb", "tvdb", ...)
 *
 * Says which providers' numbering managed series follow (the TV module
 * tells it, at its start and after each change of a series' numbering):
 * a provider is followed while one of @sources is its own.  A followed
 * provider's notice is shown on every page even without its key
 * (add-metadata-tvdb).  Any thread.
 */
void
axis_meta_set_followed(
	AxisMeta           *self,
	const gchar *const *sources
);

/* Whether a managed series follows one of @info's sources of numbering. */
gboolean
axis_meta_provider_followed(
	AxisMeta                   *self,
	const AxisMetaProviderInfo *info
);

/**
 * axis_meta_test_key:
 * @provider: a provider's name
 * @cancellable: (nullable): the caller's
 * @summary: (out) (transfer full): what came back, safe to show
 *
 * "Test the key": for a provider that offers a test (AxisMetaProviderInfo.test),
 * drops the token held, logs in anew and asks the provider's test question,
 * which is about no title and nothing of the library.  The outcome is kept
 * (AxisMetaProviderStatus.test_text) for the Metadata page.  A key refused
 * before is not sent again: the test says so.  Blocks: a worker thread.
 *
 * Returns: %TRUE when the provider answered; otherwise *@error says why
 *   (also in *@summary)
 */
gboolean
axis_meta_test_key(
	AxisMeta      *self,
	const gchar   *provider,
	GCancellable  *cancellable,
	gchar        **summary,
	GError       **error
);

/* ── Freshness ──────────────────────────────────────────────────── */

/*
 * The freshness limits in effect, in seconds, and @home_watch_days: for how
 * many days after its first release a film whose date to buy, rent or
 * stream has not come is refreshed as an unreleased one (the Movies
 * module's movies.released_after, read by name; 90 days without it, 0 for
 * none).
 */
typedef struct
{
	gint64 search;
	gint64 unreleased;
	gint64 released;
	gint64 ended;
	gint64 current_season;
	gint64 negative;
	gint64 viewed;
	gint64 home_watch_days;
} AxisMetaFreshness;

void
axis_meta_get_freshness(
	AxisMeta          *self,
	AxisMetaFreshness *freshness
);

/**
 * axis_meta_title_period:
 * @title: a stored title
 * @freshness: the limits
 * @today: "YYYY-MM-DD"
 *
 * How long @title's record stays fresh: a released film (released, or of
 * unknown state with a release date before @today) as released, unless its
 * first release was less than @freshness's home_watch_days ago and no date
 * to buy, rent or stream on or before @today is known: until then its record
 * is read again as an unreleased one's, so that a home release TMDb adds is
 * seen within a day (home-release-date); any other film as unreleased; an
 * ended series as ended; any other series as unreleased (still running).
 *
 * Returns: seconds
 */
gint64
axis_meta_title_period(
	const AxisMetaTitle     *title,
	const AxisMetaFreshness *freshness,
	const gchar             *today
);

/* ── Reads ──────────────────────────────────────────────────────── */

/**
 * AxisMetaSearchAnswer:
 * @provider: who was asked (its attribution goes wherever this is shown)
 * @titles: (element-type AxisMetaTitle): the stored titles, in the
 *   provider's order (brief records: no seasons, no other names)
 * @fetched_us: when the answer shown was fetched; 0 if there is none
 * @stale: it is older than its freshness limit
 * @saved: the provider did not answer this time (in time): what is shown is
 *   what was saved before (or nothing, when @fetched_us is 0)
 * @problem: (nullable): why the provider did not answer, safe to show
 * @total: how many results the provider counts for the whole search, all
 *   pages; -1 when it does not say (a search of books says it)
 * @more: the provider has a page after this one (a search of books)
 * @unreadable: (nullable): with @saved, the provider did answer, but its
 *   answer could not be read: why, in short and safe to show (as
 *   AxisMetaProviderStatus.unreadable_why); %NULL when it did not answer
 * @held: with @saved, nothing was sent: the person who asks has used their
 *   share of look-ups of books (axis_meta_search_page_for()), and no other
 *   provider is to be asked in its place
 * @asked: what is saved was not fresh, so the provider was asked (or another
 *   caller's same question joined), whether it answered or not; %FALSE with
 *   @held
 * @partly: the answer shown was read with books left out of it (of a shape
 *   Axis does not read): @titles are not all the provider gave, and no
 *   "nothing fits" may be concluded from them.  Such an answer is stored,
 *   but never as a fresh one: the next ask goes to the provider again.
 * @left_out: with @partly, how many books (or editions) were left out; 0
 *   when that is not known (the answer was stored by another caller's ask)
 * @left_out_why: (nullable): with @partly, why the first one was, in short
 *   and safe to show
 */
typedef struct
{
	const AxisMetaProviderInfo *provider;
	GPtrArray                  *titles;
	gint64                      fetched_us;
	gboolean                    stale;
	gboolean                    saved;
	gchar                      *problem;
	gint64                      total;
	gboolean                    more;
	gchar                      *unreadable;
	gboolean                    held;
	gboolean                    asked;
	gboolean                    partly;
	guint                       left_out;
	gchar                      *left_out_why;
} AxisMetaSearchAnswer;

/* The last page of a search of books that is asked for (of a film or a
 * series: 2). */
#define AXIS_META_BOOK_SEARCH_MAX_PAGE 100

/* The most results a provider's count is kept as (meta_search.total). */
#define AXIS_META_SEARCH_MAX_TOTAL 1000000000

void
axis_meta_search_answer_clear(AxisMetaSearchAnswer *answer);

/**
 * axis_meta_search:
 * @provider: a provider's name
 * @kind: what is looked for
 * @text: what was typed
 * @year: the year, or 0
 * @wait_ms: how long to wait for the provider when the store has no fresh
 *   answer (0: do not ask it; answer from the store)
 * @answer: (out): the answer; clear it with axis_meta_search_answer_clear()
 *
 * Fails only with %AXIS_META_ERROR_INVALID (no such provider, a kind it
 * does not serve, nothing to look for) or a database error.  A provider
 * that does not answer is not a failure (see @answer->saved).
 *
 * Returns: %TRUE when @answer is filled
 */
gboolean
axis_meta_search(
	AxisMeta              *self,
	const gchar           *provider,
	AxisMetaKind           kind,
	const gchar           *text,
	gint                   year,
	guint                  wait_ms,
	AxisMetaSearchAnswer  *answer,
	GError               **error
);

/* As axis_meta_search(), for page @page of the provider's answer (1 or 2
 * of a film or a series, 1 to %AXIS_META_BOOK_SEARCH_MAX_PAGE of a book);
 * every page after the first is kept as a lookup of its own. */
gboolean
axis_meta_search_page(
	AxisMeta              *self,
	const gchar           *provider,
	AxisMetaKind           kind,
	const gchar           *text,
	gint                   year,
	guint                  page,
	guint                  wait_ms,
	AxisMetaSearchAnswer  *answer,
	GError               **error
);

/**
 * axis_meta_search_page_for:
 * @asker: the account of a person who is not an administrator and for whom
 *   the search is made; 0 for an administrator or a job
 *
 * As axis_meta_search_page().  A search of books for such a person is held to
 * a share of the books providers' budget (meta/axis-meta-share.h): beyond it
 * nothing is sent, and @answer is what the store holds, with @saved, @held and
 * the words to show in @problem.  An answer that is fresh in the store costs
 * nothing.  Films and series are not held to it.
 */
gboolean
axis_meta_search_page_for(
	AxisMeta              *self,
	gint64                 asker,
	const gchar           *provider,
	AxisMetaKind           kind,
	const gchar           *text,
	gint                   year,
	guint                  page,
	guint                  wait_ms,
	AxisMetaSearchAnswer  *answer,
	GError               **error
);

/* As axis_meta_search(), for the titles @provider knows under @scheme:@value
 * (an IMDb id, say). */
gboolean
axis_meta_find(
	AxisMeta              *self,
	const gchar           *provider,
	AxisMetaKind           kind,
	const gchar           *scheme,
	const gchar           *value,
	guint                  wait_ms,
	AxisMetaSearchAnswer  *answer,
	GError               **error
);

/* Gives the stored book @title_id the cover @ref of @provider, when it has
 * none; a cover it has stays.  Nothing is asked. */
gboolean
axis_meta_lend_cover(
	AxisMeta     *self,
	gint64        title_id,
	const gchar  *provider,
	const gchar  *ref,
	GError      **error
);

/**
 * axis_meta_find_book_by_isbn:
 * @isbn: an ISBN-13 (axis_meta_isbn13_of())
 * @title_id: (out): the stored work that holds an edition of it, 0 for none
 *
 * Reads the store only: a book Axis has already been told of, whatever
 * provider told it (add-books-module: a work found twice).
 *
 * Returns: %FALSE only when the store could not be read
 */
gboolean
axis_meta_find_book_by_isbn(
	AxisMeta     *self,
	const gchar  *isbn,
	gint64       *title_id,
	GError      **error
);

/**
 * AxisMetaTitleAnswer:
 * @title: (nullable): the stored title with its ids, other names and
 *   seasons; %NULL when there is none
 * @not_found: the provider said it has no such title (an answer kept for
 *   metadata.fresh_negative)
 * @fetched_us, @stale, @saved, @problem, @held: as in AxisMetaSearchAnswer,
 *   for the title's full record
 */
typedef struct
{
	const AxisMetaProviderInfo *provider;
	AxisMetaTitle              *title;
	gboolean                    not_found;
	gint64                      fetched_us;
	gboolean                    stale;
	gboolean                    saved;
	gchar                      *problem;
	gboolean                    held;
} AxisMetaTitleAnswer;

void
axis_meta_title_answer_clear(AxisMetaTitleAnswer *answer);

/**
 * axis_meta_lookup:
 * @id: the provider's own identifier of the title
 *
 * A title's full record, by the provider's id, as axis_meta_search() for
 * waiting and failing.  It counts as viewed.
 */
gboolean
axis_meta_lookup(
	AxisMeta             *self,
	const gchar          *provider,
	AxisMetaKind          kind,
	const gchar          *id,
	guint                 wait_ms,
	AxisMetaTitleAnswer  *answer,
	GError              **error
);

/* As axis_meta_lookup(), by the store's id (fails with
 * %AXIS_META_ERROR_NOT_FOUND when there is no such stored title). */
gboolean
axis_meta_get_title(
	AxisMeta             *self,
	gint64                title_id,
	guint                 wait_ms,
	AxisMetaTitleAnswer  *answer,
	GError              **error
);

/* As axis_meta_get_title(), for a person: @asker as for
 * axis_meta_search_page_for() (a book's record that must be asked for counts
 * in their share).  A book that a person who is not an administrator opens
 * does not count as viewed.  An album that such a person opens is what is
 * stored: no provider is asked, and it does not count as viewed. */
gboolean
axis_meta_get_title_for(
	AxisMeta             *self,
	gint64                asker,
	gint64                title_id,
	guint                 wait_ms,
	AxisMetaTitleAnswer  *answer,
	GError              **error
);

/* How long until a search of books for @asker (as for
 * axis_meta_search_page_for()) is within their share: what to say to a person
 * whose search was held.  Microseconds, 0 for now; takes nothing. */
gint64
axis_meta_share_wait_for_search(
	AxisMeta *self,
	gint64    asker
);

/* For tests: the clocks of the people's share of look-ups of books stand at
 * @at_us (microseconds since 1970); 0: they run. */
void
axis_meta_share_set_clock(
	AxisMeta *self,
	gint64    at_us
);

/* For tests: the waits of the provider named @provider (a pause it asked
 * for, the back-off after its failures) are over, as if their time had
 * passed; its failures in a row are kept (axis_meta_limiter_skip_waits()).
 * FALSE when there is no such provider. */
gboolean
axis_meta_skip_waits(
	AxisMeta    *self,
	const gchar *provider
);

typedef struct
{
	AxisMetaSeason *season;		/* (nullable) with its episodes */
	gint64          fetched_us;
	gboolean        stale;
	gboolean        saved;
	gboolean        not_found;
	gchar          *problem;
} AxisMetaSeasonAnswer;

void
axis_meta_season_answer_clear(AxisMetaSeasonAnswer *answer);

/**
 * axis_meta_get_source_season:
 * @source: (nullable): a source of numbering (axis_meta_source_valid():
 *   "tmdb", "tvdb", "tvdb-dvd"); %NULL for the record provider's own
 *
 * Season @number of @source of the stored series @title_id with its
 * episodes, as axis_meta_get_title() for waiting and failing.  Each source's
 * seasons are kept apart (0057_episode_sources.sql) and fetched from the
 * source's own provider, with that provider's identifier of the series (none
 * held: what is stored is all): a provider that numbers a series in several
 * orders (TheTVDB) is asked for the whole order, every page, stored in one
 * transaction; another for the one season.  No other source's season is
 * changed.
 */
gboolean
axis_meta_get_source_season(
	AxisMeta              *self,
	gint64                 title_id,
	const gchar           *source,
	gint                   number,
	guint                  wait_ms,
	AxisMetaSeasonAnswer  *answer,
	GError               **error
);

/**
 * axis_meta_load_source_seasons:
 * @source: (nullable): a source of numbering; %NULL for the one the title is
 *   followed in (its managed series' source, else its record provider's own)
 * @shown: (out) (transfer full): the source of the seasons given
 * @followed: (out) (optional) (transfer full): the source the title is
 *   followed in (its managed series', else its record provider's own)
 * @series_id: (out) (optional): its managed series, 0 for none
 * @seasons: (out) (transfer full) (element-type AxisMetaSeason): its seasons
 *   by number, without their episodes
 *
 * What the store holds of a series' seasons in one source; no provider is
 * asked.  Blocks: a worker thread.
 */
gboolean
axis_meta_load_source_seasons(
	AxisMeta     *self,
	gint64        title_id,
	const gchar  *source,
	gchar       **shown,
	gchar       **followed,
	gint64       *series_id,
	GPtrArray   **seasons,
	GError      **error
);

/* Season @number of the stored series @title_id with its episodes, as
 * axis_meta_get_title() for waiting and failing: the record provider's own
 * seasons (axis_meta_get_source_season() with no source named). */
gboolean
axis_meta_get_season(
	AxisMeta              *self,
	gint64                 title_id,
	gint                   number,
	guint                  wait_ms,
	AxisMetaSeasonAnswer  *answer,
	GError               **error
);

/**
 * axis_meta_load_titles:
 * @ids: (element-type gint64): stored titles' ids
 * @titles: (out) (transfer full) (element-type AxisMetaTitle): their brief
 *   records with their identifiers, in the order of @ids, those not stored
 *   left out
 *
 * What the store holds, nothing more: no provider is asked and no title
 * counts as viewed.  Blocks: a worker thread.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_meta_load_titles(
	AxisMeta    *self,
	GArray      *ids,
	GPtrArray  **titles,
	GError     **error
);

/**
 * axis_meta_referenced_sql:
 *
 * One SELECT statement (no ';') whose only column, id, is every title a
 * module refers to (axis_meta_add_reference(): a wanted list, the library),
 * for use as a subquery.  Built from the modules' constant statements only.
 *
 * Returns: (transfer full): the statement
 */
gchar *
axis_meta_referenced_sql(AxisMeta *self);

/* ── Lists ──────────────────────────────────────────────────────── */

/* The lists @info offers for @kind (AXIS_META_LIST_BIT()), 0 for none. */
guint
axis_meta_provider_lists(
	const AxisMetaProviderInfo *info,
	AxisMetaKind                kind
);

/**
 * axis_meta_fetch_series_works:
 * @provider: a provider's name ("hardcover")
 * @key: the provider's own key of the series
 * @share: for the refresh of follows, the most questions of the provider's
 *   day that the questions asked with a share may take together
 *   (books.provider_budget); 0 for a question a person asked, which has no
 *   share and is held to the day's budget alone
 * @cancellable: (nullable): the job's
 * @series_id: (out): the series as stored (meta_book_series)
 * @complete: (out) (optional): the whole list was read: the answer was not
 *   cut at the most Axis asks for, and no work of it was left out (of a
 *   shape Axis does not read).  Only then is a work the store does not hold
 *   as a member gone from the series.
 *
 * (add-books-module, stage 4.)  Asks the provider here and now, on the
 * caller's thread, for the works of its series @key (one question), stores
 * each as a brief record, and stores the series' members as the answer
 * lists them: a work it no longer lists is no longer a member, unless the
 * answer was cut at the most Axis asks for or left a work out.  Fails with
 * %AXIS_META_ERROR_INVALID when the provider has no series' works, with
 * %AXIS_META_ERROR_RATE_LIMITED when @share or the day is used up (nothing
 * is sent then), and otherwise as the provider's functions fail.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_meta_fetch_series_works(
	AxisMeta      *self,
	const gchar   *provider,
	const gchar   *key,
	gint64         share,
	GCancellable  *cancellable,
	gint64        *series_id,
	gboolean      *complete,
	GError       **error
);

/**
 * axis_meta_fetch_author_works:
 * @provider: a provider's name ("hardcover")
 * @key: the provider's own key of the author
 * @share: as for axis_meta_fetch_series_works()
 * @cancellable: (nullable): the job's
 * @title_ids: (out) (transfer full) (element-type gint64): the works the
 *   author wrote, as stored, each once, in the provider's order (the newest
 *   first)
 * @complete: (out) (optional): the whole list was read: a page that was not
 *   full ended it.  A full page at the most pages Axis reads, or a page
 *   after the first that adds no work not listed before, cuts it.
 *
 * (Stage 5.)  Asks the provider, page by page (a question each), for the
 * works its author @key wrote, and stores each as a brief record with the
 * languages of its editions.  Fails as axis_meta_fetch_series_works(); a
 * failure after the first page fails the whole.
 *
 * Returns: %TRUE on success
 */
gboolean
axis_meta_fetch_author_works(
	AxisMeta      *self,
	const gchar   *provider,
	const gchar   *key,
	gint64         share,
	GCancellable  *cancellable,
	GArray       **title_ids,
	gboolean      *complete,
	GError       **error
);

/**
 * axis_meta_fetch_list:
 * @provider: a provider's name
 * @kind: films or series
 * @list: which list
 * @id: (nullable): for %AXIS_META_LIST_RECOMMENDED, the provider's own
 *   identifier of the title whose recommendations are asked for; %NULL
 *   otherwise
 * @page: 1 to %AXIS_META_LIST_MAX_PAGE
 * @cancellable: (nullable): the job's
 * @out: (out) (transfer full): the page; every entry's title is stored
 *   (a brief record) and carries the store's id
 *
 * Asks the provider here and now, on the caller's thread (a job's), within
 * its rate limit (waiting for its budget at most a minute), with its key, at
 * its own origin.  The answer is checked whole (axis_meta_list_page_check())
 * before anything of it is stored.  Fails with %AXIS_META_ERROR_INVALID when
 * there is no such provider, it does not offer @list for @kind, @page is out
 * of range or @id is missing or not one of its identifiers; otherwise as the
 * provider's functions fail (%AXIS_META_ERROR_NO_KEY, _UNAVAILABLE,
 * _RATE_LIMITED, _NOT_FOUND, _UNREADABLE, _CANCELLED).
 *
 * Returns: %TRUE on success
 */
gboolean
axis_meta_fetch_list(
	AxisMeta           *self,
	const gchar        *provider,
	AxisMetaKind        kind,
	AxisMetaList        list,
	const gchar        *id,
	guint               page,
	GCancellable       *cancellable,
	AxisMetaListPage  **out,
	GError            **error
);

/* As axis_meta_fetch_list(), for the provider's genres of @kind
 * (AxisMetaGenre, checked with axis_meta_genres_check()).  Nothing is
 * stored. */
gboolean
axis_meta_fetch_genres(
	AxisMeta      *self,
	const gchar   *provider,
	AxisMetaKind   kind,
	GCancellable  *cancellable,
	GPtrArray    **genres,
	GError       **error
);

/* ── Artwork ────────────────────────────────────────────────────── */

/* Whether @hash is a content hash as artwork is named: 64 lower-case
 * hexadecimal digits. */
gboolean
axis_meta_artwork_hash_valid(const gchar *hash);

/**
 * axis_meta_artwork_find:
 * @provider: the provider whose title carries @ref
 * @ref: (nullable): the title's poster or backdrop reference
 * @fetch: when it is not stored (or was refused long enough ago), queue it
 *   for fetching (in the background: this does not wait)
 *
 * Returns: (transfer full) (nullable): the content hash of the stored
 *   image, for /art/<hash>; %NULL when there is none yet
 */
gchar *
axis_meta_artwork_find(
	AxisMeta        *self,
	const gchar     *provider,
	const gchar     *ref,
	AxisMetaArtSize  size,
	gboolean         fetch
);

/**
 * axis_meta_artwork_find_shown:
 * @fetch: when it is neither stored nor refused, queue it for fetching (in
 *   the background), provided a stored title shows @ref
 * @refused: (out) (optional): set when the provider refused the image lately
 *   (it has no such image, or not one Axis keeps): asking again brings
 *   nothing until that refusal is older than metadata.fresh_negative
 *
 * axis_meta_artwork_find() for a page's placeholder that asks for its image
 * (/search/poster): the address comes from the request, so it is fetched
 * only when a stored title shows it, as its poster or its backdrop (what the
 * cleanup keeps); any other address is looked up and never fetched.
 *
 * Returns: (transfer full) (nullable): as axis_meta_artwork_find()
 */
gchar *
axis_meta_artwork_find_shown(
	AxisMeta        *self,
	const gchar     *provider,
	const gchar     *ref,
	AxisMetaArtSize  size,
	gboolean         fetch,
	gboolean        *refused
);

/**
 * axis_meta_artwork_find_many:
 * @providers: (array length=n): each title's provider
 * @refs: (array length=n): each title's reference (nullable)
 * @hashes: (out caller-allocates) (array length=n): each one's content hash
 *   (transfer full, nullable), as axis_meta_artwork_find() has it
 *
 * axis_meta_artwork_find() for a page of titles at once: one statement
 * reads every one's stored row, and one marks those found as used, whatever
 * @n.  Those not stored are queued for fetching as there (with @fetch).
 */
void
axis_meta_artwork_find_many(
	AxisMeta           *self,
	const gchar *const *providers,
	const gchar *const *refs,
	guint               n,
	AxisMetaArtSize     size,
	gboolean            fetch,
	gchar             **hashes
);

/**
 * axis_meta_artwork_fetch:
 * @hash: (out) (optional) (transfer full): the stored image's hash
 *
 * Fetches and keeps @ref at @size now, unless it is stored already.  An
 * image that is not kept fails with %AXIS_META_ERROR_REFUSED (it is
 * remembered as refused, with the reason, for metadata.fresh_negative).
 *
 * Returns: %TRUE when the image is stored
 */
gboolean
axis_meta_artwork_fetch(
	AxisMeta         *self,
	const gchar      *provider,
	const gchar      *ref,
	AxisMetaArtSize   size,
	gchar           **hash,
	GError          **error
);

/**
 * axis_meta_artwork_read:
 * @hash: a content hash (refused unless axis_meta_artwork_hash_valid())
 * @data: (out) (transfer full): the image as it was received
 * @content_type: (out) (transfer full): its stored type
 *
 * The file is opened by its hash beneath the artwork directory's
 * descriptor, never by a path made from anything else, and only if it is a
 * regular file of the stored size.  Fails with %AXIS_META_ERROR_NOT_FOUND.
 * It counts as used (for the cap).
 *
 * Returns: %TRUE on success
 */
gboolean
axis_meta_artwork_read(
	AxisMeta     *self,
	const gchar  *hash,
	GBytes      **data,
	gchar       **content_type,
	GError      **error
);

/* ── Jobs ───────────────────────────────────────────────────────── */

typedef struct
{
	guint titles;		/* titles fetched again */
	guint seasons;		/* seasons fetched again */
	guint failed;		/* fetches that failed */
	guint providers_skipped;	/* paused, backing off or without a key */
	guint searches_pruned;
} AxisMetaRefreshReport;

/**
 * axis_meta_run_refresh:
 * @context: (nullable): the job, for progress and cancellation
 * @report: (out) (optional): what was done
 *
 * One refresh run: for each provider, its stale referenced titles and
 * seasons, oldest first, at most %AXIS_META_REFRESH_BATCH of each, within
 * its rate limit; a provider that stops answering is left for the next
 * run.  Then saved searches older than %AXIS_META_SEARCH_KEEP_S are dropped.
 *
 * Returns: %FALSE only for a database error or cancellation
 */
gboolean
axis_meta_run_refresh(
	AxisMeta               *self,
	AxisJobContext         *context,
	AxisMetaRefreshReport  *report,
	GError                **error
);

typedef struct
{
	guint   unreferenced;	/* images no stored title refers to, dropped */
	guint   over_cap;	/* images dropped to keep under the cap */
	guint   files_removed;
	guint   missing;	/* rows whose file was gone, dropped */
	guint   strays_removed;	/* files nothing knew of, and leftovers */
	guint64 bytes_kept;
} AxisMetaCleanupReport;

gboolean
axis_meta_run_cleanup(
	AxisMeta               *self,
	AxisJobContext         *context,
	AxisMetaCleanupReport  *report,
	GError                **error
);

/* Queues a refresh now ("refresh now"), or finds the one queued. */
gboolean
axis_meta_request_refresh(
	AxisMeta  *self,
	gint64    *job_id,
	gboolean  *created,
	GError   **error
);

/* ── The page's figures ─────────────────────────────────────────── */

typedef struct
{
	gint64  films;
	gint64  series;
	gint64  ids;
	gint64  alt_titles;
	gint64  seasons;
	gint64  episodes;
	gint64  searches;
	gint64  artwork;
	gint64  artwork_bytes;
	gint64  artwork_refused;
	gint64  artwork_cap;
	gint64  store_bytes;		/* the tables and their indexes */
	gchar  *refresh_state;		/* the latest refresh job's state, or NULL */
	gint64  refresh_finished_us;
	gchar  *refresh_error;
} AxisMetaFigures;

void
axis_meta_figures_clear(AxisMetaFigures *figures);

gboolean
axis_meta_load_figures(
	AxisMeta         *self,
	AxisMetaFigures  *figures,
	GError          **error
);

/* (nullable) The data directory's path, for the page. */
const gchar *
axis_meta_get_data_dir_path(AxisMeta *self);

/* ── Music (add-music-module) ───────────────────────────────────── */

/* The most pages of one artist's release groups, or of one album's
 * releases, read in one go (100 each). */
#define AXIS_META_MUSIC_MAX_PAGES 20

/**
 * AxisMetaMusicRead:
 * @left_out: how many entries the answers held that were left out (of a
 *   shape Axis does not read, or past the most Axis keeps of one page)
 * @why: (nullable): why the first was, with its id, safe to show
 * @requests: how many requests it sent, whether it worked or not
 * @status: when it failed on the provider's answer of an error status (a
 *   4xx or a 5xx), that status; 0 when it worked, or failed with no such
 *   answer (not reached, too slow, an answer that could not be read)
 * @answered: of the requests, those MusicBrainz answered (that it knows no
 *   such thing is an answer)
 * @turned_away: of them, those it turned away because it was busy
 * @busy: it failed because MusicBrainz was busy to the end of the time or
 *   the tries it had (a limit of the whole service, never of this address)
 * @busy_until_us: (in): until when (g_get_monotonic_time()) a request that
 *   MusicBrainz turns away because it is busy may be sent again, at the
 *   provider's pace; 0 for the default, a person's
 *   %AXIS_META_MUSICBRAINZ_PERSON_TRIES times in all and the background's
 *   twice.  axis_meta_music_read_clear() leaves it as it is
 * @end_us: (in): no request starts at or after this time
 *   (g_get_monotonic_time()); 0 for no such end.  Left as it is too
 * @last: (in): for axis_meta_music_search_albums() alone: its request goes
 *   after every other, the background's too, and waits for its turn as long
 *   as the background's may (add-title-search-api).  Left as it is too
 * @unconnected: it failed for want of a connection (none open in time,
 *   refused, or dropped as it opened), so MusicBrainz answered nothing
 * @late: it failed because that time came before it was done
 * @whole: the list was read to its end, the count the answers give reached
 *   by the entries they listed and by distinct ones (or, without a count, a
 *   page short of a full one), none of it left out, and no more than Axis
 *   keeps of one list (%AXIS_META_MUSIC_MAX_GROUPS, or
 *   %AXIS_META_MUSIC_MAX_RELEASES); an empty list of an album with releases
 *   stored is not whole.  Only a whole list says that anything stored is
 *   gone from it
 *
 * What a fetch of the music part read, for its page.
 */
typedef struct
{
	guint     left_out;
	gchar    *why;
	gboolean  whole;
	guint     requests;
	guint     status;
	guint     answered;
	guint     turned_away;
	gboolean  busy;
	gint64    busy_until_us;
	gint64    end_us;
	gboolean  last;
	gboolean  late;
	gboolean  unconnected;
} AxisMetaMusicRead;

void
axis_meta_music_read_clear(AxisMetaMusicRead *read);

/* Each function below asks the provider of music (the provider whose kinds
 * hold %AXIS_META_KIND_ALBUM; MusicBrainz) on the calling thread, which it
 * blocks, through its one queue at its rate: with @person (a person waits
 * for the answer, as on the Add page), its requests go before the
 * background's, and each waits for its turn a few seconds at most
 * (%AXIS_META_DEFAULT_WAIT_MS), so that a long pause the provider asked for
 * fails it at once rather than holding the page; one turned away because
 * the provider is busy is sent again a few times (AxisMetaMusicRead.busy_until_us).
 * They are for an
 * administrator's pages and for jobs; what a person who is not an
 * administrator causes goes through a function that names them
 * (axis_meta_music_find_artists_for()), within their share of the
 * provider.  What it reads is stored; pages read the store with the loads
 * at the end.  It fails as axis_meta_search() does, with
 * %AXIS_META_ERROR_UNREADABLE for an answer whose frame cannot be read (the
 * store then stays as it was, and the provider's status counts it). */

/* The artists whose name matches @text, best first, stored, each with its
 * store id and its score. */
gboolean
axis_meta_music_find_artists(
	AxisMeta           *self,
	const gchar        *text,
	gboolean            person,
	GCancellable       *cancellable,
	GPtrArray         **artists,
	AxisMetaMusicRead  *read,
	GError            **error
);

/* axis_meta_music_find_artists() for @asker, a person who waits for the
 * answer: the account of one who is not an administrator, whose share of
 * the provider of music (meta/axis-meta-share.h) the request takes, or
 * fails with %AXIS_META_ERROR_SHARE; 0 for an administrator. */
gboolean
axis_meta_music_find_artists_for(
	AxisMeta           *self,
	gint64              asker,
	const gchar        *text,
	GCancellable       *cancellable,
	GPtrArray         **artists,
	AxisMetaMusicRead  *read,
	GError            **error
);

/* The artist @mbid looked up and stored (one merged into another is that
 * one, keeping the old id); *@artist_id is its store id. */
gboolean
axis_meta_music_fetch_artist(
	AxisMeta      *self,
	const gchar   *mbid,
	gboolean       person,
	GCancellable  *cancellable,
	gint64        *artist_id,
	GError       **error
);

/**
 * axis_meta_music_fetch_artist_albums:
 * @title_ids: (out) (transfer full): the albums read, as stored, in the
 *   answers' order
 *
 * Every release group credited to the stored artist @artist_id, page by page
 * until the count the answer gives is reached (at most
 * %AXIS_META_MUSIC_MAX_PAGES pages and %AXIS_META_MUSIC_MAX_GROUPS albums),
 * each stored as an album with its types and credit; every page is read
 * before anything is stored, so that a failure stores nothing.  The artist
 * keeps when its list was read and whether it was whole.
 */
gboolean
axis_meta_music_fetch_artist_albums(
	AxisMeta           *self,
	gint64              artist_id,
	gboolean            person,
	GCancellable       *cancellable,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
);

/**
 * axis_meta_music_fetch_artist_albums_within:
 * @max_requests: the most requests the read may send (1 or more)
 *
 * axis_meta_music_fetch_artist_albums() in the background lane, for the
 * refresh of followed artists (stage 5): it sends at most @max_requests, and
 * when the list needs more it stops with %AXIS_META_ERROR_SHARE, having
 * stored nothing.  @read says, with the error or without, how many requests
 * it sent (AxisMetaMusicRead.requests), which the caller counts against its
 * share of the provider's hour.
 */
gboolean
axis_meta_music_fetch_artist_albums_within(
	AxisMeta           *self,
	gint64              artist_id,
	GCancellable       *cancellable,
	guint               max_requests,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
);

/**
 * axis_meta_music_fetch_releases:
 *
 * The releases of the stored album @title_id, page by page to the count the
 * answer gives (at most %AXIS_META_MUSIC_MAX_RELEASES), each with its media,
 * tracks, recordings and credits, stored a group of releases in each
 * transaction to %AXIS_META_MUSIC_MAX_ALBUM_TRACKS tracks in all (those past
 * it are left out, and counted in @read), then the album's reference
 * release (axis_meta_music_reference(), for the region setting) and its
 * cover.  A whole list marks the releases it no longer names gone.
 *
 * An album has one such fetch at a time: a call while another for the same
 * album is under way asks nothing, waits for it (until @cancellable or the
 * stop ends the wait, %AXIS_META_ERROR_CANCELLED) and returns its outcome,
 * so that no two lists of one album are stored between each other and an
 * older one cannot mark a newer release gone; @read's requests are then 0.
 */
gboolean
axis_meta_music_fetch_releases(
	AxisMeta           *self,
	gint64              title_id,
	gboolean            person,
	GCancellable       *cancellable,
	AxisMetaMusicRead  *read,
	GError            **error
);

/* The release @mbid with its album, both stored; *@title_id is the album's
 * store id.  @read (nullable) says how many requests it sent (0 when it
 * failed before one reached the provider: held back, or switched off), as
 * for the three below. */
gboolean
axis_meta_music_fetch_release(
	AxisMeta           *self,
	const gchar        *mbid,
	gboolean            person,
	GCancellable       *cancellable,
	gint64             *title_id,
	AxisMetaMusicRead  *read,
	GError            **error
);

/**
 * axis_meta_music_find_albums:
 * @artist: (nullable): the album's artist as a file's tags or a folder's
 *   name give it
 * @album: its title
 * @title_ids: (out) (transfer full): the albums (release groups) found, as
 *   stored, in the answer's order (its first page)
 *
 * A search of release groups for the recognition of a Music folder (stage
 * 4), with each album found stored.  Without @person it is in the
 * background lane, after every person's request.
 */
gboolean
axis_meta_music_find_albums(
	AxisMeta           *self,
	const gchar        *artist,
	const gchar        *album,
	gboolean            person,
	GCancellable       *cancellable,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
);

/**
 * axis_meta_music_search_albums:
 * @provider: the provider of music
 * @text: what a person typed
 * @cancellable: (nullable): ends it early
 * @answer: (out): as axis_meta_search_page()'s, its first page
 * @read: (out): its requests, and whether it failed because MusicBrainz was
 *   busy (.busy) or for want of a connection (.unconnected)
 *
 * As axis_meta_search_page() of albums, from the saved search while that is
 * fresh, but asked on the calling thread, which it blocks until the look-up
 * itself ends: at most the time for its turn, for the connection and for
 * one answer (%AXIS_META_DEFAULT_WAIT_MS, %AXIS_META_CONNECT_TIMEOUT_MS and
 * %AXIS_META_REQUEST_TIMEOUT_MS: 44 seconds).  For the Music module's own
 * look-ups, which no page waits for to their end and which join two
 * people's one question (axis-music-lookup.c).
 *
 * Returns: %FALSE for words that cannot be looked for, or a fault of
 *   Axis's own; a provider that did not answer is @answer's .saved and
 *   .problem, with %TRUE
 */
gboolean
axis_meta_music_search_albums(
	AxisMeta              *self,
	const gchar           *provider,
	const gchar           *text,
	GCancellable          *cancellable,
	AxisMetaSearchAnswer  *answer,
	AxisMetaMusicRead     *read,
	GError               **error
);

/**
 * axis_meta_music_find_albums_of_words:
 * @artists: (array zero-terminated=1): the artists the album may be by, each
 *   some words with a space between them
 * @albums: (array zero-terminated=1): the titles it may have, written so
 *
 * As axis_meta_music_find_albums(), of a search that is no phrase: the
 * release groups that hold every word of one of @albums, by a credit that
 * holds every word of one of @artists, in any order.  In the background
 * lane.  What it finds may be another album; the caller compares.
 */
gboolean
axis_meta_music_find_albums_of_words(
	AxisMeta            *self,
	const gchar *const  *artists,
	const gchar *const  *albums,
	GCancellable        *cancellable,
	GArray             **title_ids,
	AxisMetaMusicRead   *read,
	GError             **error
);

/**
 * axis_meta_music_find_artist_albums_of_words:
 * @artist_mbid: the MusicBrainz id of the artist
 * @words: some words with a space between them
 *
 * As axis_meta_music_find_albums_of_words(), among the albums credited to one
 * artist: those whose title holds any of @words, the ones with the most of
 * them first (the first page).
 */
gboolean
axis_meta_music_find_artist_albums_of_words(
	AxisMeta           *self,
	const gchar        *artist_mbid,
	const gchar        *words,
	GCancellable       *cancellable,
	GArray            **title_ids,
	AxisMetaMusicRead  *read,
	GError            **error
);

/* The album (release group) @mbid looked up and stored, as the
 * recognition of a Music folder takes one its files' tags name; *@title_id
 * is its store id. */
gboolean
axis_meta_music_fetch_album(
	AxisMeta           *self,
	const gchar        *mbid,
	gboolean            person,
	GCancellable       *cancellable,
	gint64             *title_id,
	AxisMetaMusicRead  *read,
	GError            **error
);

/* The recordings of the title @title (by @artist, nullable), not stored
 * (stage 9 takes them). */
gboolean
axis_meta_music_find_recordings(
	AxisMeta           *self,
	const gchar        *title,
	const gchar        *artist,
	gboolean            person,
	GCancellable       *cancellable,
	GPtrArray         **recordings,
	AxisMetaMusicRead  *read,
	GError            **error
);

/* The stored artist @artist_id, else the one of @mbid (nullable); *@artist
 * %NULL when there is none. */
gboolean
axis_meta_music_load_artist(
	AxisMeta              *self,
	gint64                 artist_id,
	const gchar           *mbid,
	AxisMetaMusicArtist  **artist,
	GError               **error
);

/* The stored albums whose credit names the artist @artist_id, the first out
 * first, as brief records with their album part. */
gboolean
axis_meta_music_load_artist_albums(
	AxisMeta    *self,
	gint64       artist_id,
	GPtrArray  **titles,
	GError     **error
);

/* The stored artists whose name contains @text (case aside), those of
 * that name first, at most @most (1 to 100): the store alone is read, and no
 * provider is asked or queued.  For a page that must not ask, such as a
 * viewer's search or one typed and not yet sent. */
gboolean
axis_meta_music_find_stored_artists(
	AxisMeta     *self,
	const gchar  *text,
	guint         most,
	GPtrArray   **artists,
	GError      **error
);

/* The stored albums whose title contains @text (case aside), or whose
 * credit names an artist whose name does, those of that title first and
 * then the latest, at most @most (1 to 100), as brief records with their
 * album part: the store alone is read, as above. */
gboolean
axis_meta_music_find_stored_albums(
	AxisMeta     *self,
	const gchar  *text,
	guint         most,
	GPtrArray   **titles,
	GError      **error
);

/* The stored releases of the album @title_id, its reference release first
 * and then the earliest, each with its media and, with @tracks, its tracks
 * and credits. */
gboolean
axis_meta_music_load_releases(
	AxisMeta    *self,
	gint64       title_id,
	gboolean     tracks,
	GPtrArray  **releases,
	GError     **error
);

G_END_DECLS

#endif /* AXIS_META_H */
