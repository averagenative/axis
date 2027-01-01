/*
 * axis-music-soulseek.h - Soulseek as a source of albums, through the slskd
 * that a person runs: when it is asked, how often, and when it stops
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8; design.md section 15.)  Axis acts under a
 * person's own account on a network whose rules ban accounts that ask too
 * much, and cannot tell a ban from an outage.  So:
 *
 *  - Two switches, both off as Axis ships.  Without the schedule's, nothing
 *    but a person's press of Search now or Search by hand ever asks.  Nothing
 *    is asked before a person confirmed the account.
 *  - One job (music.soulseek) makes every request that reaches the network,
 *    one at a time, 30 seconds apart at least, the schedule's searches 12
 *    minutes apart, within an hour's and a day's budget of which the schedule
 *    has half.  A request is a row, counted in the transaction that takes it,
 *    before it is made.
 *  - slskd's state is read once a minute and before each request.  While its
 *    login is gone, nothing is asked; gone for longer than an hour, lost twice
 *    within a day, or lost after each of three requests in a row, and the
 *    source stops until a person has looked.  So it does when nobody at all
 *    answers six searches in a row.
 *  - An slskd that fails three searches in a row itself is asked for none for
 *    an hour, and those count for nothing of an album's.
 *
 * The job is the only caller of the downloads layer's calls of a search
 * (download/axis-download-slskd.h), which hold the key.  No name of a peer and
 * no name of the account is stored or logged here.
 *
 * Every function blocks on the database, and the turn on slskd.
 */

#ifndef AXIS_MUSIC_SOULSEEK_H
#define AXIS_MUSIC_SOULSEEK_H

#include "modules/music/axis-music.h"

G_BEGIN_DECLS

/* The pace. */
#define AXIS_MUSIC_SOULSEEK_GAP_S            30
#define AXIS_MUSIC_SOULSEEK_SCHEDULED_GAP_S  (12 * 60)	/* the wishlist's, of an account without privileges */

/* One search: read this often, cancelled at, and given up after. */
#define AXIS_MUSIC_SOULSEEK_POLL_MS          (5 * 1000)
#define AXIS_MUSIC_SOULSEEK_SEARCH_MS        (60 * 1000)
#define AXIS_MUSIC_SOULSEEK_GRACE_MS         (30 * 1000)
/* slskd is at another search: waited for, this many times, and then for. */
#define AXIS_MUSIC_SOULSEEK_BUSY_MS          (30 * 1000)
#define AXIS_MUSIC_SOULSEEK_BUSY_TRIES       2
#define AXIS_MUSIC_SOULSEEK_BUSY_S           (15 * 60)

/* So many searches, or fetches, in a row that slskd itself failed: none for so
 * long, and so again after each one more. */
#define AXIS_MUSIC_SOULSEEK_FAILURES         3
#define AXIS_MUSIC_SOULSEEK_FAILING_S        (60 * 60)

/* A search that slskd fails to delete is tried again after, and given up
 * after; one that waits to be made again is given up sooner. */
#define AXIS_MUSIC_SOULSEEK_DELETE_WAIT_S    (10 * 60)
#define AXIS_MUSIC_SOULSEEK_DELETE_S         (7 * 24 * 60 * 60)
#define AXIS_MUSIC_SOULSEEK_DELETE_QUEUED_S  (60 * 60)

/* slskd's state. */
#define AXIS_MUSIC_SOULSEEK_WATCH_S          60
#define AXIS_MUSIC_SOULSEEK_LOSS_SHORT_S     (5 * 60)	/* shorter than this is no loss */
#define AXIS_MUSIC_SOULSEEK_LOSS_LONG_S      (60 * 60)	/* longer than this stops */
#define AXIS_MUSIC_SOULSEEK_QUIET_S          (10 * 60)	/* after a loss, or a person's press */
#define AXIS_MUSIC_SOULSEEK_HALF_S           (24 * 60 * 60)
#define AXIS_MUSIC_SOULSEEK_LOST_REQUESTS    3
#define AXIS_MUSIC_SOULSEEK_LOST_WITHIN_S    (6 * 60 * 60)
/* No state was read for so long: Axis was not looking (it did not run, or
 * the machine slept), and that time is no loss it saw. */
#define AXIS_MUSIC_SOULSEEK_UNSEEN_S         (10 * 60)

/* Silence: so many searches that nobody answered rest it, one more stops it. */
#define AXIS_MUSIC_SOULSEEK_SILENT           5
#define AXIS_MUSIC_SOULSEEK_REST_S           (24 * 60 * 60)

/* An album's search takes nothing that is not preferred for so long. */
#define AXIS_MUSIC_SOULSEEK_HOLD_S           (60 * 60)
/* A person's search that could not be sent is dropped. */
#define AXIS_MUSIC_SOULSEEK_DROP_S           (6 * 60 * 60)
/* The schedule's searches of one album that were answered, in a year. */
#define AXIS_MUSIC_SOULSEEK_ALBUM_SEARCHES   3
/* An answer stands for the album's searches: the profile's wait and a day. */
#define AXIS_MUSIC_SOULSEEK_KEPT_DAYS        8

#define AXIS_MUSIC_SOULSEEK_QUERY_MAX        200	/* bytes */

/* What slskd's login was at the last read. */
typedef enum
{
	AXIS_MUSIC_SOULSEEK_NOT_READ,
	AXIS_MUSIC_SOULSEEK_NO_ANSWER,
	AXIS_MUSIC_SOULSEEK_LOGGED_OUT,
	AXIS_MUSIC_SOULSEEK_LOGGED_IN
} AxisMusicSoulseekSeen;

/**
 * AxisMusicSoulseek:
 * @on, @on_schedule: the two switches
 * @client_id: the slskd it asks, 0 for none; @client_on: it is switched on
 * @client_address, @client_path, @client_key_us: (nullable) where it is, and
 *   when its key was set
 * @confirmed: a person confirmed the account, for that client as it is: its
 *   address, its base path and its key are still those it had then
 *
 * The source as it stands.  Times are microseconds since 1970, 0 for none.
 */
typedef struct
{
	gboolean               on;
	gboolean               on_schedule;
	gint64                 client_id;
	gboolean               client_on;
	gchar                 *client_address;
	gchar                 *client_path;
	gint64                 client_key_us;
	gboolean               confirmed;
	gint64                 confirmed_us;
	gchar                 *confirmed_by;
	gint64                 last_request_us;
	gint64                 last_scheduled_us;
	gint64                 quiet_until_us;
	gint64                 half_until_us;
	gint64                 state_read_us;
	AxisMusicSoulseekSeen  seen;
	gchar                 *state_words;	/* slskd's flags of its connection */
	gchar                 *watchdog;	/* "off", "on", "trying" or "vpn" */
	gint64                 next_attempt_us;
	gint64                 shared_folders;	/* -1: not known */
	gint64                 shared_files;
	gint64                 good_us;
	gint64                 lost_us;		/* since when slskd is not known to be logged in */
	gboolean               lost_silent;	/* what was seen since: no answer */
	gboolean               lost_out;	/* not logged in */
	gint64                 earlier_loss_us;
	gint64                 unsettled_us;	/* the last request, until a read says what followed */
	gint64                 lost_after[AXIS_MUSIC_SOULSEEK_LOST_REQUESTS];
	guint                  n_lost_after;
	guint                  silent;
	gint64                 rest_until_us;
	guint                  failures;	/* searches in a row that slskd itself failed */
	gint64                 failing_until_us;
	guint                  fetch_failures;	/* fetches in a row that slskd itself failed */
	gint64                 fetch_failing_until_us;
	gchar                 *fetch_fault;	/* why none is made until then: "failing" or "setup" */
	gint64                 stopped_us;
	gchar                 *stop_kind;	/* "lost", "lost_twice", "lost_after_requests", "bans" or "silent" */
	gint64                 stop_since_us;
	gchar                 *stop_seen;	/* "no_answer", "logged_out" or "both" */
	gint64                 stop_good_us;
	GArray                *stop_times;	/* gint64 */
	gint64                 resumed_us;
	gchar                 *resumed_by;
} AxisMusicSoulseek;

void
axis_music_soulseek_free(AxisMusicSoulseek *source);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicSoulseek, axis_music_soulseek_free)

gboolean
axis_music_soulseek_get(
	AxisMusic          *self,
	AxisMusicSoulseek **source,
	GError            **error
);

/* The slskd client it asks (0: none).  Another one asks for the account to be
 * confirmed again, and so does the same one with another address, base path or
 * key. */
gboolean
axis_music_soulseek_choose_client(
	AxisMusic  *self,
	gint64      client_id,
	GError    **error
);

/* @user confirms the account that the chosen client uses, as @shown was read
 * before the account was: *@confirmed only when the client that is chosen now,
 * its address, its base path and the time of its key are still those, which the
 * statement that writes it looks at.  The account's name is not stored: the page
 * that asks reads it by axis_slskd_get_account(). */
gboolean
axis_music_soulseek_confirm_account(
	AxisMusic                *self,
	const AxisMusicSoulseek  *shown,
	const gchar              *user,
	gboolean                 *confirmed,
	GError                  **error
);

/* slskd's state read now, and what it means for the source written.  Nothing
 * of it reaches the network, and it never ends a stop. */
gboolean
axis_music_soulseek_look(
	AxisMusic     *self,
	GCancellable  *cancellable,
	GError       **error
);

/* @user switches a stopped source on again: slskd's state is read once more,
 * and only when it is logged in is the stop ended, with the loss and the run of
 * silence cleared, 10 minutes of quiet and a day at half the budget.
 * *@problem (a sentence) when it was refused. */
gboolean
axis_music_soulseek_resume(
	AxisMusic     *self,
	const gchar   *user,
	GCancellable  *cancellable,
	gchar        **problem,
	GError       **error
);

/* @user lets Axis use the folders of @username again, and ask for them, after
 * that person banned it: *@allowed is %FALSE when no such ban stands. */
gboolean
axis_music_soulseek_allow_peer(
	AxisMusic    *self,
	const gchar  *username,
	const gchar  *user,
	gboolean     *allowed,
	GError      **error
);

/* ── Asking ─────────────────────────────────────────────────────── */

/* The one query of an album, by MusicBrainz's words: folded to letters, digits
 * and spaces, without words of one character, at most
 * %AXIS_MUSIC_SOULSEEK_QUERY_MAX bytes.  @artist is %NULL for a compilation of
 * various artists.  %NULL when no word of the title is left. */
gchar *
axis_music_soulseek_query(
	const gchar *artist,
	const gchar *title
);

/**
 * AxisMusicSoulseekAsked:
 * @later: a search of it waits or is open: it answers later
 * @not_asked: (nullable): why it is not asked, a clause
 * @kept: an answer that was kept stands for this search
 * @hold_until_us: until when a release that is not preferred is not taken, by
 *   the daemon's clock; 0: no hold
 */
typedef struct
{
	gboolean  later;
	gchar    *not_asked;
	gboolean  kept;
	gint64    hold_until_us;
} AxisMusicSoulseekAsked;

void
axis_music_soulseek_asked_clear(AxisMusicSoulseekAsked *asked);

/* Whether the source can be asked at all: switched on, with a client that is. */
gboolean
axis_music_soulseek_usable(
	AxisMusic  *self,
	gboolean   *usable,
	GError    **error
);

/* A search of the album @album_id, of @cause, asks Soulseek for it, by the
 * table of causes: a row is made or joined, and the job told.  @have_preferred:
 * an indexer's release of a preferred format can be taken now, so that it is
 * not asked. */
gboolean
axis_music_soulseek_ask(
	AxisMusic               *self,
	gint64                   album_id,
	const gchar             *artist,
	const gchar             *title,
	const gchar             *cause,
	const gchar             *user,
	gboolean                 have_preferred,
	AxisMusicSoulseekAsked  *asked,
	GError                 **error
);

/* ── The job ────────────────────────────────────────────────────── */

/* One turn: what was left open finished, slskd's state read when it is due, at
 * most one search made and read to its end, the albums whose answer came
 * searched again, and slskd's list tidied.  *@next_ms is when the next turn is
 * wanted, -1 when none is (the source is off). */
gboolean
axis_music_soulseek_turn(
	AxisMusic     *self,
	GCancellable  *cancellable,
	gint64        *next_ms,
	GError       **error
);

/* The job's work: a turn, and the next one queued. */
gboolean
axis_music_soulseek_run(
	AxisMusic     *self,
	guint          turn,
	GCancellable  *cancellable,
	GError       **error
);

/* Starts the job again when the source is on, or something is left to finish,
 * and no turn is queued. */
gboolean
axis_music_soulseek_sweep(
	AxisMusic  *self,
	GError    **error
);

/* A turn is wanted now: the job queued, or brought forward (in @conn's
 * transaction). */
gboolean
axis_music_soulseek_wake(
	AxisDbConn  *conn,
	GError     **error
);

/* ── For the pages (axis-music-soulseek-view.c) ─────────────────── */

/**
 * AxisMusicSoulseekToday:
 * @hour, @hour_schedule: the searches of the last 60 minutes, and the
 *   schedule's of them
 * @day, @day_schedule: those of today (UTC)
 * @fetches, @fetches_schedule: the folders asked for today
 * @per_hour, @per_day, @per_fetches: the limits as they are set
 */
typedef struct
{
	gint64 hour;
	gint64 hour_schedule;
	gint64 day;
	gint64 day_schedule;
	gint64 fetches;
	gint64 fetches_schedule;
	gint64 per_hour;
	gint64 per_day;
	gint64 per_fetches;
} AxisMusicSoulseekToday;

gboolean
axis_music_soulseek_today(
	AxisMusic               *self,
	AxisMusicSoulseekToday  *today,
	GError                 **error
);

/* A person who banned Axis, with the words that they gave (nullable).  Both are
 * a stranger's text. */
typedef struct
{
	gchar  *key;	/* what an address names them by: nothing of their name */
	gchar  *user;
	gchar  *shown;	/* their name for a page: no character that turns the text around it */
	gchar  *words;	/* as shown */
	gint64  banned_us;
} AxisMusicSoulseekBan;

void
axis_music_soulseek_ban_free(AxisMusicSoulseekBan *ban);

/* The bans that stand, the newest first; with @key that person's alone.
 * @bans: (element-type AxisMusicSoulseekBan) */
gboolean
axis_music_soulseek_bans(
	AxisMusic    *self,
	const gchar  *key,
	GPtrArray   **bans,
	GError      **error
);

/* One request of Axis's that reached the network, in words: what, for which
 * album, and of whom (a stranger's text). */
typedef struct
{
	gint64    at_us;
	gboolean  person;	/* of a person's half */
	gchar    *what;
} AxisMusicSoulseekDid;

void
axis_music_soulseek_did_free(AxisMusicSoulseekDid *did);

/* What was asked in the 24 hours before @until_us, the newest first
 * (element-type AxisMusicSoulseekDid). */
gboolean
axis_music_soulseek_did(
	AxisMusic   *self,
	gint64       until_us,
	GPtrArray  **did,
	GError     **error
);

/* What a folder that was grabbed and is not at slskd yet waits for:
 * @waits as it is stored (nullable), and until when (0: no such time).  A clause
 * with its full stop, and a sentence after it for a time. */
gchar *
axis_music_soulseek_fetch_waits(
	const gchar *waits,
	gint64       next_us
);

/**
 * axis_music_soulseek_says:
 * @line: (out) (nullable): how Soulseek's part of the album's searches stands,
 *   a sentence; %NULL when there is nothing to say
 * @soon: (out): its answer is on its way, within a minute or so, or is there and
 *   not in the album's list yet
 * @left_out: (out) (nullable): the folders of its answer that were refused, as
 *   counts with their reasons, a sentence
 */
gboolean
axis_music_soulseek_says(
	AxisMusic  *self,
	gint64      album_id,
	gchar     **line,
	gboolean   *soon,
	gchar     **left_out,
	GError    **error
);

/* What the folder @id is, for the list of Search by hand: a stranger's text. */
typedef struct
{
	gint64  id;
	gchar  *user;
	gchar  *folder;	/* whole */
	gchar  *tail;	/* its last two names */
	gchar  *files;	/* how many files, and their rate by size */
	gchar  *claims;	/* what its peer says of it */
} AxisMusicSoulseekListed;

void
axis_music_soulseek_listed_free(AxisMusicSoulseekListed *listed);

/* The stored folders of the album, by their ids (gint64 to
 * AxisMusicSoulseekListed). */
gboolean
axis_music_soulseek_listed(
	AxisMusic   *self,
	gint64       album_id,
	GHashTable **listed,
	GError     **error
);

/* Brings the job's next turn forward: a person switched the source on. */
gboolean
axis_music_soulseek_start(
	AxisMusic  *self,
	GError    **error
);

/* ── For tests ──────────────────────────────────────────────────── */

/* Moves the source's clock this far ahead of the database's. */
void
axis_music_soulseek_set_clock(
	AxisMusic *self,
	gint64     ahead_s
);

/* The waits of a search in hundredths (0: as they are). */
void
axis_music_soulseek_set_waits(
	AxisMusic *self,
	guint      percent
);

/* As after a start of Axis: it has not read slskd's state yet. */
void
axis_music_soulseek_set_started(AxisMusic *self);

G_END_DECLS

#endif /* AXIS_MUSIC_SOULSEEK_H */
