/*
 * axis-music-soulseek-private.h - what the files of Soulseek's source share
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   axis-music-soulseek.c        the source's row, the searches and the job
 *   axis-music-soulseek-store.c  the folders of an answer that are kept, and
 *                                whether one can be taken now
 *   axis-music-soulseek-fetch.c  the fetch of a folder for a grab
 *   axis-music-soulseek-folder.c the folders themselves (pure)
 */

#ifndef AXIS_MUSIC_SOULSEEK_PRIVATE_H
#define AXIS_MUSIC_SOULSEEK_PRIVATE_H

#include "modules/music/axis-music-private.h"
#include "modules/music/axis-music-soulseek.h"
#include "modules/music/axis-music-soulseek-folder.h"

G_BEGIN_DECLS

#define SECOND G_USEC_PER_SEC

/* A column in microseconds, and microseconds as a time. */
#define US(column) "coalesce(floor(extract(epoch FROM " column ") * 1000000)::bigint, 0)"
#define AT(param)  "(timestamptz 'epoch' + nullif(" param "::bigint, 0) * interval '1 microsecond')"

static inline gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static inline gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static inline gboolean
row_bool(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gboolean value = FALSE;

	return axis_db_result_get_boolean(result, row, column, &value) && value;
}

/* ── axis-music-soulseek.c ──────────────────────────────────────── */

void
axis_music_soulseek_set_text(
	gchar       **where,
	const gchar  *text
);

/* The source's one clock, in microseconds: the database's (by @conn, or the
 * pool's without), moved ahead by a test. */
gboolean
axis_music_soulseek_now(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gint64      *now,
	GError     **error
);

/* How far a test moved it: a time for another layer is without that. */
gint64
axis_music_soulseek_ahead(AxisMusic *self);

/* Waits, unless @cancellable ends it: %FALSE then, with the error. */
gboolean
axis_music_soulseek_pause(
	AxisMusic     *self,
	guint          usual_ms,
	GCancellable  *cancellable,
	GError       **error
);

gint64
axis_music_soulseek_limit(
	AxisMusic   *self,
	const gchar *key,
	gint64       usual
);

gboolean
axis_music_soulseek_cancelled(const GError *error);

/* 00:00 UTC of the day after @now. */
gint64
axis_music_soulseek_midnight(gint64 now);

/* The source changed under its lock: @change says what, and may use the
 * connection; %FALSE from it undoes all of it. */
typedef gboolean (*AxisMusicSoulseekFunc)(AxisMusic *self, AxisDbConn *conn, AxisMusicSoulseek *source, gint64 now,
	gpointer data, GError **error);

gboolean
axis_music_soulseek_change(
	AxisMusic              *self,
	AxisMusicSoulseekFunc   change,
	gpointer                data,
	GError                **error
);

/* slskd's state read now, whatever the switches say. */
gboolean
axis_music_soulseek_look_at(
	AxisMusic     *self,
	gint64         client_id,
	GCancellable  *cancellable,
	GError       **error
);

/* Within a change: nothing is asked any more until a person switches it on
 * again. */
void
axis_music_soulseek_stop(
	AxisMusicSoulseek *source,
	const gchar       *kind,
	gint64             now
);

/* Within a change: slskd itself failed a fetch; with @setup it is set up so that
 * it can take none.  Three failures in a row, or the one fault of its setup,
 * and no fetch is made for an hour. */
void
axis_music_soulseek_fetch_failed(
	AxisMusicSoulseek *source,
	gboolean           setup,
	gint64             now
);

/* Within a change: slskd did its part of a fetch, whatever became of it. */
void
axis_music_soulseek_fetch_went(AxisMusicSoulseek *source);

/* Why the source asks for nothing new now (a clause), %NULL when it may. */
const gchar *
axis_music_soulseek_closed(
	const AxisMusicSoulseek *source,
	gint64                   now
);

/* ── axis-music-soulseek-store.c ────────────────────────────────── */

/**
 * AxisMusicSoulseekAlbum:
 * @wanted: the releases its songs are matched to, by the import's choice of
 *   them, and the songs it has
 * @usable: its format profile can be read, and @rules are it
 * @length_ms, @discs: of the release its songs are counted against
 *
 * An album as a folder is fitted to it and judged.
 */
typedef struct
{
	AxisMusicSoulseekWanted  wanted;
	AxisMusicProfile        *profile;
	gboolean                 usable;
	AxisMusicRules           rules;
	gint64                   title_id;
	gint64                   length_ms;
	gint                     discs;
	GArray                  *releases;	/* AxisMusicSoulseekRelease */
	GPtrArray               *memory;	/* what @wanted points into */
} AxisMusicSoulseekAlbum;

void
axis_music_soulseek_album_free(AxisMusicSoulseekAlbum *album);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisMusicSoulseekAlbum, axis_music_soulseek_album_free)

/* *@album is %NULL for one that is gone. */
gboolean
axis_music_soulseek_album_load(
	AxisMusic               *self,
	gint64                   album_id,
	AxisMusicSoulseekAlbum **album,
	GError                 **error
);

/* What axis_music_soulseek_folder_judge() is given of it, without a wait. */
void
axis_music_soulseek_album_judge(
	const AxisMusicSoulseekAlbum *album,
	gint64                        now,
	AxisMusicJudge               *judge
);

/* The @folders of the answer of the search @search are stored, in the place of
 * those of the album's earlier answers, and @refused, a JSON object of how many
 * folders each rule refused. */
gboolean
axis_music_soulseek_folders_store(
	AxisDbConn       *conn,
	const gchar      *search,
	const GPtrArray  *folders,
	const gchar      *refused,
	GError          **error
);

/* What the files of the folder @key (an expression) were when it was last fetched
 * and refused for being less than it was offered as: @column of that fetch. */
#define AXIS_MUSIC_SOULSEEK_FOUND(column, key) "(SELECT o." column " FROM music_soulseek_fetch o WHERE o.folder_key = " \
	key " AND o.found_format IS NOT NULL ORDER BY o.id DESC LIMIT 1)"

/* A stored folder: %NULL when its row is not one that Axis wrote.  @row is of
 * a statement whose columns from @column on are
 * %AXIS_MUSIC_SOULSEEK_FOLDER_COLUMNS of the table f. */
#define AXIS_MUSIC_SOULSEEK_FOLDER_COLUMNS "f.id, f.username, f.folder, f.discs::text, f.files::text, f.format," \
	" coalesce(f.rate_size, 0)::double precision, coalesce(f.rate, 0)::double precision," \
	" coalesce(f.fit, 0)::double precision, f.whole, f.free_slot, f.queue_length, f.speed, f.refused," \
	" " AXIS_MUSIC_SOULSEEK_FOUND("found_format", "f.key") ", " AXIS_MUSIC_SOULSEEK_FOUND("found_kbps", "f.key")
#define AXIS_MUSIC_SOULSEEK_N_FOLDER_COLUMNS 16

AxisMusicSoulseekFolder *
axis_music_soulseek_folder_from(
	AxisDbResult *row,
	guint         index,
	guint         column
);

/**
 * AxisMusicSoulseekUsed:
 * @fetches: this half may fetch no folder more now, until @fetches_until_us
 * @listings_left: how many folders more may be listed now, a disc's folder one;
 *   the schedule may use half of them, so that the rest are a person's
 * @listings: none, until @listings_until_us; nothing at all is then fetched,
 *   since a peer that cannot be reached takes one
 */
typedef struct
{
	gboolean fetches;
	gint64   fetches_until_us;
	gint64   listings_left;
	gboolean listings;
	gint64   listings_until_us;
} AxisMusicSoulseekUsed;

/* What is used of the day's fetches and listings, and of the half budget. */
gboolean
axis_music_soulseek_used(
	AxisMusic                *self,
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	gboolean                  person,
	gint64                    now,
	AxisMusicSoulseekUsed    *used,
	GError                  **error
);

/* A listing of a folder is asked for an answer at most so often. */
#define AXIS_MUSIC_SOULSEEK_ANSWER_LISTINGS 3
#define AXIS_MUSIC_SOULSEEK_DAY_LISTINGS    30
#define AXIS_MUSIC_SOULSEEK_NO_LISTINGS     "the listings that may be asked for now are used, and a person who is" \
	" offline takes one"

/* The schedule's fetches of one album that its peers or its folders failed, in a
 * year. */
#define AXIS_MUSIC_SOULSEEK_ALBUM_FETCHES   3

/* A folder that slskd itself failed so often within a day is passed over. */
#define AXIS_MUSIC_SOULSEEK_SLSKD_FAILED    2

/* A folder of several discs that slskd was too busy for after the first of them
 * is tried so often: each time its peer is asked for that disc, and it is one of
 * the day's fetches.  Each counts as one that slskd failed. */
#define AXIS_MUSIC_SOULSEEK_PART_TRIES      2

/* A folder that so often brought less than it was fetched as is blocked. */
#define AXIS_MUSIC_SOULSEEK_LESSER          2

/* A peer that could not be reached rests so long, with this for the reason. */
#define AXIS_MUSIC_SOULSEEK_UNREACHED_S     (60 * 60)
#define AXIS_MUSIC_SOULSEEK_UNREACHED       "it could not be reached"

/* Of the table of peers as p: it banned Axis, and no one allowed it again. */
#define AXIS_MUSIC_SOULSEEK_BANNED "(p.banned_at IS NOT NULL AND (p.allowed_at IS NULL OR p.allowed_at < p.banned_at))"

/**
 * AxisMusicSoulseekKept:
 * @folder: a folder of the album's kept answer
 * @search_id: the answer's search
 * @why: (nullable): why this folder cannot be fetched now, a clause
 * @never: and it never can be
 * @blocked: it is on the album's blocklist, which a search reads itself
 * @chosen_ok: a person who chooses it can have it all the same
 */
typedef struct
{
	AxisMusicSoulseekFolder *folder;
	gint64                   search_id;
	gchar                   *why;
	gboolean                 never;
	gboolean                 blocked;
	gboolean                 chosen_ok;
} AxisMusicSoulseekKept;

/**
 * axis_music_soulseek_kept_load:
 * @by_hand: a person grabs one; else the half of the search whose answer it is
 * @kept: (out) (element-type AxisMusicSoulseekKept): in the order of their fit
 * @answered: (out): an answer stands, with folders or without
 * @shut: (out) (nullable): why no folder at all can be fetched now, a clause
 */
gboolean
axis_music_soulseek_kept_load(
	AxisMusic                *self,
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	gint64                    album_id,
	gboolean                  by_hand,
	gint64                    now,
	GPtrArray               **kept,
	gboolean                 *answered,
	gchar                   **shut,
	GError                  **error
);

/* The same for a caller without a connection, by the clock as it is. */
gboolean
axis_music_soulseek_kept_now(
	AxisMusic   *self,
	gint64       album_id,
	gboolean     by_hand,
	GPtrArray  **kept,
	gboolean    *answered,
	gchar      **shut,
	GError     **error
);

/* Whether a kept folder of a format that @album's profile prefers can be taken
 * now, or could if Soulseek itself were ready. */
gboolean
axis_music_soulseek_kept_preferred(
	const AxisMusicSoulseekAlbum *album,
	const GPtrArray              *kept,
	gint64                        now
);

/* ── axis-music-soulseek-fetch.c ────────────────────────────────── */

/* The fetches' part of a turn: those that ended settled, those that wait for
 * nothing dropped, those at slskd held to their limits, and at most one made
 * now.  *@next_us: when another can be, 0 for no such time. */
gboolean
axis_music_soulseek_fetches(
	AxisMusic     *self,
	GCancellable  *cancellable,
	gint64        *next_us,
	GError       **error
);

/* What the shared code asks of a grab of Soulseek's (AxisAcquireOwnerInfo); of
 * every other kind they say nothing. */
gboolean
axis_music_soulseek_claimed(
	gpointer                    data,
	AxisDbConn                 *conn,
	AxisAcquireWant            *want,
	const AxisAcquireGrabSpec  *grab,
	gint64                      grab_id,
	GError                    **error
);

gboolean
axis_music_soulseek_sends_later(
	gpointer                   data,
	const AxisAcquireGrabSpec *grab
);

gboolean
axis_music_soulseek_claim_waits(
	gpointer     data,
	AxisDbConn  *conn,
	gint64       grab_id,
	gboolean    *waits,
	GError     **error
);

/* A folder that its import refused for being less than it was offered as is no
 * failure: nothing is held against it, and the search goes on. */
gboolean
axis_music_soulseek_own_refusal(
	gpointer                data,
	gint64                  grab_id,
	AxisAcquireOwnFailure  *own,
	GError                **error
);

gboolean
axis_music_soulseek_own_failure(
	gpointer                   data,
	const AxisAcquireProblem  *problem,
	AxisAcquireOwnFailure     *own,
	GError                   **error
);

/* Whether any fetch is to be followed. */
#define AXIS_MUSIC_SOULSEEK_FETCHES_LEFT "EXISTS (SELECT 1 FROM music_soulseek_fetch x LEFT JOIN music_grab g" \
	" ON g.id = x.grab_id WHERE x.ended_at IS NULL OR (g.closed_at IS NULL AND g.completed_at IS NULL" \
	" AND x.grab_id IS NOT NULL))"

G_END_DECLS

#endif /* AXIS_MUSIC_SOULSEEK_PRIVATE_H */
