/*
 * axis-music-soulseek-fetch.c - the fetch of a folder of Soulseek's for a grab
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, design.md section 15, "Downloading".)  A grab of a folder
 * is claimed with a row of music_soulseek_fetch and sent in its turn by the job
 * music.soulseek, which alone asks anything of the network:
 *
 *   queued   waits for its turn, and is dropped, its grab closed and the next
 *            best searched for, as soon as it waits for nothing
 *   sending  counted, and asked for: its listing first when the answer lacked
 *            songs, then its batches through the downloads layer
 *   sent     slskd has every file of it; its download is followed as any is,
 *            and held to the limits here
 *   dropped  never sent
 *
 * ended_at is set once, with whose fault it was (music_soulseek_strike) and the
 * words of it, in one transaction: what follows from it (the blocklist's entry,
 * the search for the next best) is worked out from those rows, so that it comes
 * out the same when a crash has it done again.
 */

#include "modules/music/axis-music-soulseek-private.h"

#include "download/axis-download-kind.h"
#include "download/axis-download-slskd.h"
#include "modules/music/axis-music-format.h"

#include <string.h>

/* What a fetch may wait for its turn, for a reason that passes. */
#define WAIT_MOST_S       (6 * 60 * 60)
/* At slskd at once. */
#define AT_ONCE           2
/* Between two requests to the network. */
#define GAP_S             30
#define GAP_MS            (GAP_S * 1000)
/* What slskd was not ready for is asked again after this, and a folder that it
 * was too busy to take after AXIS_MUSIC_SOULSEEK_BUSY_S. */
#define BUSY_S            60
/* The limits of a fetch at slskd. */
#define STALL_S           (10 * 60)
#define WHOLE_S           (12 * 60 * 60)
/* Without an answer of slskd's about a download that failed, its own words hold
 * after this. */
#define UNREAD_S          (60 * 60)
/* A peer rests after a failure, and is counted over this. */
#define REST_S            (24 * 60 * 60)
#define REST_WEEK_S       (7 * 24 * 60 * 60)
#define COUNTED_DAYS      "30 days"
#define PEER_STRIKES      3
#define FOLDER_STRIKES    2
#define BANS_STOP         3
/* Of one turn. */
#define MAX_FETCHES       200

#define WORDS_MAX         200
#define PROBLEM_MAX       1000
#define WHY_MAX           500

/* ── A fetch ────────────────────────────────────────────────────── */

typedef struct
{
	gint64    id;
	gint64    album_id;	/* 0: removed */
	gint64    grab_id;	/* 0: removed with its album */
	gint64    folder_id;	/* 0: not kept any more */
	gint64    search_id;
	gchar    *user;
	gchar    *key;
	gchar    *format;
	gboolean  person;
	gchar    *state;
	gint64    created_us;
	gint64    next_us;
	gint64    ended_us;
	gchar    *waits;
	gchar    *problem;
	gboolean  open;		/* the grab is */
	gboolean  arrived;	/* and its download came */
	gboolean  lesser;	/* its import refused it for being less than it was taken for */
	gboolean  manual;
	gchar    *close_reason;
	gint64    download_id;
	gchar    *download_state;
	gchar    *ref;
	gint64    client_id;
	gint64    sent_us;
	gint64    progress_us;
	gint64    updated_us;
	gint      part_tries;	/* that slskd was too busy for after its first disc */
} Fetch;

static void
fetch_free(Fetch *fetch)
{
	if (fetch == NULL)
		return;
	g_free(fetch->user);
	g_free(fetch->key);
	g_free(fetch->format);
	g_free(fetch->state);
	g_free(fetch->waits);
	g_free(fetch->problem);
	g_free(fetch->close_reason);
	g_free(fetch->download_state);
	g_free(fetch->ref);
	g_free(fetch);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Fetch, fetch_free)

/* The fetches (x, with the grab g and the download d) for which @where holds;
 * @param is its $1. */
static GPtrArray *
fetches_load(
	AxisMusic    *self,
	const gchar  *where,
	const gchar  *param,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GPtrArray) fetches = g_ptr_array_new_with_free_func((GDestroyNotify)fetch_free);
	g_autofree gchar *sql = g_strdup_printf("SELECT x.id, coalesce(x.album_id, 0), coalesce(x.grab_id, 0),"
		" coalesce(x.folder_id, 0), coalesce(x.search_id, 0), x.username, x.folder_key, x.format, x.person, x.state, "
		US("x.created_at") ", " US("x.next_at") ", " US("x.ended_at") ", x.waits, x.problem,"
		" g.id IS NOT NULL AND g.closed_at IS NULL, g.completed_at IS NOT NULL, coalesce(g.manual, false), g.close_reason,"
		" coalesce(g.download_id, 0), d.state, d.client_ref, coalesce(d.client_id, 0), "
		US("coalesce(d.sent_at, d.created_at)") ", " US("coalesce(d.progress_at, d.sent_at, d.created_at)") ", "
		US("d.updated_at") ", x.found_format IS NOT NULL, x.part_tries FROM music_soulseek_fetch x LEFT JOIN music_grab g ON g.id = x.grab_id"
		" LEFT JOIN download d ON d.id = g.download_id WHERE %s ORDER BY x.person DESC, x.id LIMIT %d", where, MAX_FETCHES);
	guint i;

	if (!axis_db_pool_exec(self->pool, sql, param != NULL ? 1 : 0, param != NULL ? &param : NULL, &rows, error))
		return NULL;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		Fetch *f = g_new0(Fetch, 1);

		f->id = row_int(rows, i, 0);
		f->album_id = row_int(rows, i, 1);
		f->grab_id = row_int(rows, i, 2);
		f->folder_id = row_int(rows, i, 3);
		f->search_id = row_int(rows, i, 4);
		f->user = g_strdup(axis_db_result_get_text(rows, i, 5));
		f->key = g_strdup(axis_db_result_get_text(rows, i, 6));
		f->format = g_strdup(axis_db_result_get_text(rows, i, 7));
		f->person = row_bool(rows, i, 8);
		f->state = g_strdup(axis_db_result_get_text(rows, i, 9));
		f->created_us = row_int(rows, i, 10);
		f->next_us = row_int(rows, i, 11);
		f->ended_us = row_int(rows, i, 12);
		f->waits = g_strdup(axis_db_result_get_text(rows, i, 13));
		f->problem = g_strdup(axis_db_result_get_text(rows, i, 14));
		f->open = row_bool(rows, i, 15);
		f->arrived = row_bool(rows, i, 16);
		f->manual = row_bool(rows, i, 17);
		f->close_reason = g_strdup(axis_db_result_get_text(rows, i, 18));
		f->download_id = row_int(rows, i, 19);
		f->download_state = g_strdup(axis_db_result_get_text(rows, i, 20));
		f->ref = g_strdup(axis_db_result_get_text(rows, i, 21));
		f->client_id = row_int(rows, i, 22);
		f->sent_us = row_int(rows, i, 23);
		f->progress_us = row_int(rows, i, 24);
		f->updated_us = row_int(rows, i, 25);
		f->lesser = row_bool(rows, i, 26);
		f->part_tries = (gint)row_int(rows, i, 27);
		g_ptr_array_add(fetches, f);
	}
	return g_steal_pointer(&fetches);
}

static Fetch *
fetch_of_grab(
	AxisMusic  *self,
	gint64      grab_id,
	GError    **error
){
	g_autofree gchar *id = int_text(grab_id);
	g_autoptr(GPtrArray) found = fetches_load(self, "x.grab_id = $1::bigint", id, error);

	return found != NULL && found->len > 0 ? g_ptr_array_steal_index(found, 0) : NULL;
}

static gboolean
is(
	const gchar *state,
	const gchar *wanted
){
	return g_strcmp0(state, wanted) == 0;
}

/* Its download is at slskd and has not ended. */
static gboolean
at_slskd(const Fetch *f)
{
	return is(f->download_state, "sending") || is(f->download_state, "queued") || is(f->download_state, "downloading") ||
		is(f->download_state, "paused");
}

static gchar *
when_text(gint64 us)
{
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(us / SECOND);

	return when != NULL ? g_date_time_format(when, "%Y-%m-%d %H:%M UTC") : g_strdup("an unknown time");
}

/* ── How one ends ───────────────────────────────────────────────── */

/**
 * Verdict:
 * @fault: (nullable): whose it was, a word of music_soulseek_strike's; %NULL
 *   for none, and nothing is counted
 * @what: what happened, a clause
 * @words: (nullable): the peer's own, cleaned
 * @week: a limit that holds for the week
 * @unreached: the peer could not be reached: nothing is held against it, and it
 *   is not asked for an hour
 * @cancelled: (nullable): the transfers that Axis cancels for it, by their ids
 * @came: it was fetched: slskd works
 * @unused: no one was asked for it, for certain: it takes nothing of the day's
 *   fetches
 */
typedef struct
{
	const gchar *fault;
	gchar       *what;
	gchar       *words;
	gboolean     week;
	gboolean     unreached;
	GString     *cancelled;
	gboolean     came;
	gboolean     unused;
} Verdict;

static void
verdict_clear(Verdict *verdict)
{
	g_free(verdict->what);
	g_free(verdict->words);
	if (verdict->cancelled != NULL)
		g_string_free(verdict->cancelled, TRUE);
	memset(verdict, 0, sizeof(*verdict));
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(Verdict, verdict_clear)

typedef struct
{
	const Fetch   *fetch;
	const Verdict *verdict;
} Conclusion;

/* The peer rests until then, for @why; a longer rest it has is kept. */
static gboolean
peer_rests(
	AxisDbConn   *conn,
	const gchar  *user,
	gint64        until,
	gint64        now,
	const gchar  *why,
	const gchar  *words,
	GError      **error
){
	g_autofree gchar *to = int_text(until);
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *cut = g_utf8_substring(why, 0, MIN(g_utf8_strlen(why, -1), WHY_MAX));
	const gchar *params[5] = { user, to, cut, words, at };

	return axis_db_conn_exec(conn, "INSERT INTO music_soulseek_peer AS p (username, rests_until, why, words, noted_at)"
		" VALUES ($1, " AT("$2") ", $3, $4, " AT("$5") ") ON CONFLICT (username) DO UPDATE SET"
		" why = CASE WHEN p.rests_until > EXCLUDED.rests_until THEN p.why ELSE EXCLUDED.why END,"
		" words = CASE WHEN p.rests_until > EXCLUDED.rests_until OR " AXIS_MUSIC_SOULSEEK_BANNED
		"  THEN p.words ELSE EXCLUDED.words END,"
		" rests_until = greatest(p.rests_until, EXCLUDED.rests_until), noted_at = EXCLUDED.noted_at", 5, params, NULL,
		error);
}

/* The peer banned Axis.  The third within 30 days, since a person last switched
 * a stopped source on again, stops the source. */
static gboolean
peer_banned(
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	const gchar        *user,
	gint64              now,
	const gchar        *words,
	GError            **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *since = int_text(source->resumed_us);
	const gchar *params[3] = { user, at, words };
	const gchar *counted[2] = { at, since };

	if (!axis_db_conn_exec(conn, "INSERT INTO music_soulseek_peer (username, banned_at, why, words, noted_at) VALUES ($1, "
	        AT("$2") ", 'it banned Axis', $3, " AT("$2") ") ON CONFLICT (username) DO UPDATE SET banned_at ="
	        " EXCLUDED.banned_at, why = EXCLUDED.why, words = EXCLUDED.words, noted_at = EXCLUDED.noted_at", 3, params,
	        NULL, error) ||
	    !axis_db_conn_exec(conn, "SELECT count(*) FROM music_soulseek_peer WHERE banned_at > greatest(" AT("$1")
	        " - interval '" COUNTED_DAYS "', " AT("$2") ")", 2, counted, &row, error))
		return FALSE;
	if (row_int(row, 0, 0) >= BANS_STOP && source->stopped_us == 0)
		axis_music_soulseek_stop(source, "bans", now);
	return TRUE;
}

static gint64
retry_s(AxisMusic *self)
{
	return axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_RETRY, 7) * 24 * 60 * 60;
}

/* Once: the strike, what it does to the peer or to the source, and the fetch's
 * end. */
static gboolean
conclude_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	const Conclusion *c = data;
	const Fetch *f = c->fetch;
	const Verdict *v = c->verdict;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(GString) text = g_string_new(v->what);
	g_autofree gchar *id = int_text(f->id);
	g_autofree gchar *at = int_text(now);
	g_autofree gchar *album = f->album_id != 0 ? int_text(f->album_id) : NULL;
	g_autofree gchar *list = v->cancelled != NULL ? g_strdup_printf("[%s]", v->cancelled->str) : NULL;
	g_autofree gchar *cut = NULL;
	const gchar *params[6] = { id, NULL, NULL, NULL, NULL, v->fault };
	gint64 until = 0;

	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_soulseek_fetch WHERE id = $1::bigint AND ended_at IS NULL FOR UPDATE", 1,
	        params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	if (v->words != NULL)
		g_string_append_printf(text, ", in the words \"%s\"", v->words);
	/* (What slskd itself failed is counted for the source, and held against no
	 * album, folder or peer.) */
	if (is(v->fault, "slskd"))
		axis_music_soulseek_fetch_failed(source, FALSE, now);
	/* (A peer that it says is offline is an answer too.) */
	else if (v->came || v->unreached || (v->fault != NULL && !is(v->fault, "no_one")))
		axis_music_soulseek_fetch_went(source);
	if (v->unused && !axis_db_conn_exec(conn, "UPDATE music_soulseek_use SET made = false"
	        " WHERE id = (SELECT x.use_id FROM music_soulseek_fetch x WHERE x.id = $1::bigint)", 1, params, NULL, error))
		return FALSE;
	if (v->fault != NULL && !is(v->fault, "slskd")) {
		const gchar *strike[6] = { album, f->key, f->user, f->person ? "true" : "false", v->fault, at };

		if (!axis_db_conn_exec(conn, "INSERT INTO music_soulseek_strike (album_id, folder_key, username, person, fault, at)"
		        " VALUES ((SELECT a.id FROM music_album a WHERE a.id = $1::bigint), $2, $3, $4::boolean, $5, " AT("$6") ")",
		        6, strike, NULL, error))
			return FALSE;
	}
	if (is(v->fault, "banned")) {
		if (!peer_banned(conn, source, f->user, now, v->words, error))
			return FALSE;
		g_string_append_printf(text, "; %s is not asked for anything until a person allows it again", f->user);
	} else if (is(v->fault, "limit")) {
		until = now + (gint64)(v->week ? REST_WEEK_S : REST_S) * SECOND;
		if (!peer_rests(conn, f->user, until, now, "it is at the limit that it sets", v->words, error))
			return FALSE;
	} else if (is(v->fault, "peer")) {
		g_autoptr(AxisDbResult) count = NULL;
		const gchar *of[2] = { f->user, at };

		if (!axis_db_conn_exec(conn, "SELECT count(*) FROM music_soulseek_strike WHERE username = $1 AND fault = 'peer'"
		        " AND at > " AT("$2") " - interval '" COUNTED_DAYS "'", 2, of, &count, error))
			return FALSE;
		until = now + (row_int(count, 0, 0) >= PEER_STRIKES ? retry_s(self) : REST_S) * SECOND;
		if (!peer_rests(conn, f->user, until, now, v->what, v->words, error))
			return FALSE;
	} else if (v->unreached) {
		until = now + (gint64)AXIS_MUSIC_SOULSEEK_UNREACHED_S * SECOND;
		if (!peer_rests(conn, f->user, until, now, AXIS_MUSIC_SOULSEEK_UNREACHED, NULL, error))
			return FALSE;
	}
	if (until != 0) {
		g_autofree gchar *when = when_text(until);

		g_string_append_printf(text, "; %s is not asked for anything until %s", f->user, when);
	}
	cut = g_utf8_substring(text->str, 0, MIN(g_utf8_strlen(text->str, -1), PROBLEM_MAX));
	params[1] = at;
	params[2] = cut;
	params[3] = v->cancelled != NULL ? v->what : NULL;
	params[4] = list;
	/* (The cancels are on record before any is sent: one that slskd then says
	 * was cancelled is Axis's own.) */
	return axis_db_conn_exec(conn, "UPDATE music_soulseek_fetch SET ended_at = " AT("$2") ", problem = $3, waits = NULL,"
		" next_at = NULL, state = CASE WHEN sent_at IS NULL THEN 'dropped' ELSE 'sent' END,"
		" cancelled_at = CASE WHEN $4::text IS NOT NULL THEN " AT("$2") " END, cancel_why = $4,"
		" cancelled = coalesce($5::jsonb, '[]'), fault = $6 WHERE id = $1::bigint", 6, params, NULL, error);
}

static gboolean
conclude(
	AxisMusic      *self,
	const Fetch    *fetch,
	const Verdict  *verdict,
	GError        **error
){
	Conclusion c = { fetch, verdict };

	return axis_music_soulseek_change(self, conclude_change, &c, error);
}

/* What the end of a fetch means for its folder, by its rows: whether it goes on
 * the album's blocklist and until when (0 for never, by the database's own
 * clock), and the words of its end. */
static gboolean
consequence(
	AxisMusic    *self,
	gint64        fetch_id,
	gboolean     *block,
	gint64       *until,
	gchar       **text,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(fetch_id);
	const gchar *params[1] = { id };
	const gchar *fault;
	const gchar *problem;
	gint64 ended;
	gint64 rests;

	*block = FALSE;
	*until = 0;
	*text = NULL;
	if (!axis_db_pool_exec(self->pool, "SELECT k.fault, x.problem, " US("x.ended_at") ","
	        " (SELECT count(*) FROM music_soulseek_strike o WHERE o.folder_key = x.folder_key AND o.fault = 'peer'"
	        "  AND o.at <= x.ended_at AND o.at > x.ended_at - interval '365 days'),"
	        " (SELECT count(*) FROM music_soulseek_strike o WHERE o.folder_key = x.folder_key AND o.fault ="
	        "  'no_one' AND o.at <= x.ended_at AND o.at > x.ended_at - interval '" COUNTED_DAYS "'), " US("p.rests_until")
	        " FROM music_soulseek_fetch x LEFT JOIN music_soulseek_strike k ON k.folder_key = x.folder_key"
	        "  AND k.at = x.ended_at LEFT JOIN music_soulseek_peer p ON p.username = x.username"
	        " WHERE x.id = $1::bigint AND x.ended_at IS NOT NULL ORDER BY k.id DESC LIMIT 1", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return TRUE;
	fault = axis_db_result_get_text(row, 0, 0);
	problem = axis_db_result_get_text(row, 0, 1);
	ended = row_int(row, 0, 2);
	rests = row_int(row, 0, 5);
	*text = g_strdup_printf("The fetch from Soulseek ended: %s.", problem != NULL ? problem : "it failed");
	if (is(fault, "banned")) {
		*block = TRUE;
	} else if (is(fault, "limit")) {
		*block = TRUE;
		*until = rests > ended ? rests : ended + (gint64)REST_S * SECOND;
	} else if (is(fault, "peer")) {
		*block = TRUE;
		*until = row_int(row, 0, 3) >= FOLDER_STRIKES ? 0 : ended + retry_s(self) * SECOND;
	} else if (fault != NULL) {
		*block = row_int(row, 0, 4) >= FOLDER_STRIKES;
		*until = ended + retry_s(self) * SECOND;
	}
	if (*until != 0)
		*until -= axis_music_soulseek_ahead(self);
	return TRUE;
}

static void
owner_of(
	const Fetch        *f,
	AxisAcquireTarget  *target
){
	memset(target, 0, sizeof(*target));
	target->owner_id = f->album_id;
}

/* The grab of @f, which ended, is closed by what its end means, and its
 * transfers are removed.  (What is closed already is left.) */
static gboolean
close_grab(
	AxisMusic    *self,
	const Fetch  *f,
	GError      **error
){
	AxisAcquireFailure failure;
	g_autofree gchar *text = NULL;
	gboolean block = FALSE;
	gboolean handled = FALSE;
	gint64 until = 0;

	if (!consequence(self, f->id, &block, &until, &text, error))
		return FALSE;
	memset(&failure, 0, sizeof(failure));
	failure.close_reason = "failed";
	failure.block_reason = block ? "failed" : NULL;
	failure.block_until_us = until;
	failure.text = text != NULL ? text : (gchar *)"The fetch from Soulseek ended.";
	failure.remove = TRUE;
	failure.retry = TRUE;
	return axis_acquire_handle_failure(self->acquire, f->album_id, f->grab_id, &failure, NULL, FALSE, &handled, NULL, error);
}

/* A queued fetch waits for nothing any more: its grab is closed with @why,
 * nothing is held against anyone, and the next best is searched for. */
static gboolean
drop(
	AxisMusic    *self,
	const Fetch  *f,
	const gchar  *why,
	GError      **error
){
	Verdict v = { NULL, g_strdup(why), NULL, FALSE, FALSE, NULL, FALSE, FALSE };
	AxisAcquireFailure failure;
	g_autofree gchar *text = g_strdup_printf("It was not fetched from Soulseek: %s.", why);
	gboolean handled = FALSE;
	gboolean ok;

	memset(&failure, 0, sizeof(failure));
	failure.close_reason = "not_sent";
	failure.text = text;
	failure.retry = TRUE;
	ok = (!f->open || axis_acquire_handle_failure(self->acquire, f->album_id, f->grab_id, &failure, NULL, FALSE, &handled,
		NULL, error)) && conclude(self, f, &v, error);
	verdict_clear(&v);
	return ok;
}

/* ── What slskd says of one that ended ──────────────────────────── */

typedef enum
{
	WORDS_OTHER,
	WORDS_BAN,
	WORDS_LIMIT,
	WORDS_LIMIT_WEEK
} WordsKind;

/* The peer's words of a refusal, as the peers' clients write them: what is a
 * ban, and what an ordinary limit.  (slskd puts its own prefix before them, and
 * some end with a full stop.) */
static WordsKind
words_kind(const gchar *words)
{
	static const gchar *const limits[] = { "overwhelmed with requests; try again later", "pending shutdown", "queued" };
	static const gchar prefix[] = "transfer rejected: ";
	g_autofree gchar *folded = NULL;
	gchar *text;
	gsize length;
	guint i;

	if (words == NULL)
		return WORDS_OTHER;
	folded = g_ascii_strdown(words, -1);
	text = g_strstrip(folded);
	if (g_str_has_prefix(text, prefix))
		text = g_strstrip(text + strlen(prefix));
	length = strlen(text);
	while (length > 0 && (text[length - 1] == '.' || text[length - 1] == ' '))
		text[--length] = '\0';
	if (g_str_has_prefix(text, "banned") || g_str_has_prefix(text, "blocked country"))
		return WORDS_BAN;
	if (g_str_has_prefix(text, "too many ") || g_str_has_prefix(text, "user limit of "))
		return g_str_has_suffix(text, "this week") ? WORDS_LIMIT_WEEK : WORDS_LIMIT;
	for (i = 0; i < G_N_ELEMENTS(limits); i++) {
		if (strcmp(text, limits[i]) == 0)
			return WORDS_LIMIT;
	}
	return WORDS_OTHER;
}

/* How much a transfer's end says of the whole fetch: of several that failed,
 * the highest decides. */
typedef enum
{
	SAYS_NOTHING,
	SAYS_RESTARTED,
	SAYS_CANCELLED,
	SAYS_PEER,
	SAYS_LIMIT,
	SAYS_BAN
} Says;

static Says
transfer_says(const AxisSlskdTransfer *t)
{
	if (t->restarted)
		return SAYS_RESTARTED;
	switch (t->state) {
	case AXIS_SLSKD_TRANSFER_CANCELLED:
		return SAYS_CANCELLED;
	case AXIS_SLSKD_TRANSFER_REJECTED:
		switch (words_kind(t->why)) {
		case WORDS_BAN:
			return SAYS_BAN;
		case WORDS_LIMIT:
		case WORDS_LIMIT_WEEK:
			return SAYS_LIMIT;
		default:
			return SAYS_PEER;
		}
	case AXIS_SLSKD_TRANSFER_TIMED_OUT:
	case AXIS_SLSKD_TRANSFER_ERRORED:
	case AXIS_SLSKD_TRANSFER_ABORTED:
		return SAYS_PEER;
	default:
		return SAYS_NOTHING;
	}
}

/* Whose fault the end of @f is, by its @batches, of which @files files were
 * asked for; @message is the download's own, for what they do not say. */
static void
judge_end(
	const Fetch      *f,
	const GPtrArray  *batches,
	guint             files,
	const gchar      *message,
	Verdict          *v
){
	const AxisSlskdTransfer *worst = NULL;
	Says says = SAYS_NOTHING;
	guint n = 0;
	guint i;
	guint k;

	for (i = 0; i < batches->len; i++) {
		const AxisSlskdBatch *batch = g_ptr_array_index(batches, i);

		for (k = 0; k < batch->transfers->len; k++) {
			const AxisSlskdTransfer *t = g_ptr_array_index(batch->transfers, k);
			Says one = transfer_says(t);

			n++;
			/* (Of two limits, the one for the week.) */
			if (one > says || (one == says && one == SAYS_LIMIT && words_kind(t->why) == WORDS_LIMIT_WEEK)) {
				says = one;
				worst = t;
			}
		}
	}
	if (worst != NULL && worst->why != NULL && says > SAYS_CANCELLED)
		v->words = axis_download_text_clean(worst->why, WORDS_MAX);
	switch (says) {
	case SAYS_BAN:
		v->fault = "banned";
		v->what = g_strdup_printf("%s banned Axis", f->user);
		return;
	case SAYS_LIMIT:
		v->fault = "limit";
		v->week = words_kind(worst->why) == WORDS_LIMIT_WEEK;
		v->what = g_strdup_printf("%s gives no more files for now", f->user);
		return;
	case SAYS_PEER:
		v->fault = "peer";
		v->what = g_strdup_printf("a song of it %s", worst->state == AXIS_SLSKD_TRANSFER_REJECTED ?
			"was refused by the person who shares it" : worst->state == AXIS_SLSKD_TRANSFER_TIMED_OUT ? "took too long" :
			"failed on its way from the person who shares it");
		return;
	case SAYS_CANCELLED:
		v->fault = "no_one";
		v->what = g_strdup("a song of it was cancelled at slskd, and not by Axis");
		return;
	case SAYS_RESTARTED:
		v->fault = "slskd";
		v->what = g_strdup_printf("slskd restarted during the fetch from %s; slskd may fetch these files again by itself, "
			"outside Axis's folder, and Axis leaves them", f->user);
		return;
	default:
		break;
	}
	if (batches->len == 0) {
		v->fault = "no_one";
		v->what = g_strdup("slskd no longer has it");
		return;
	}
	v->fault = "slskd";
	if (n < files)
		v->what = g_strdup_printf("slskd has %u of its %u files only", n, files);
	else
		v->what = axis_download_text_clean(message, WHY_MAX);
	if (v->what == NULL)
		v->what = g_strdup("slskd did not finish it");
}

static gboolean
passes(const GError *error)
{
	return error->domain == AXIS_DB_ERROR || axis_music_soulseek_cancelled(error);
}

gboolean
axis_music_soulseek_own_refusal(
	gpointer                data,
	gint64                  grab_id,
	AxisAcquireOwnFailure  *own,
	GError                **error
){
	AxisMusic *self = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(grab_id);
	const gchar *params[1] = { id };

	if (!axis_db_pool_exec(self->pool, "SELECT (SELECT count(*) FROM music_soulseek_fetch o WHERE o.folder_key = x.folder_key"
	        "  AND o.found_format IS NOT NULL) FROM music_soulseek_fetch x WHERE x.grab_id = $1::bigint AND x.found_format IS"
	        " NOT NULL", 1, params, &row, error))
		return FALSE;
	/* (No entry of the blocklist: the folder is ranked by what its files are, and
	 * can be taken as that.  One that then brings less again is another at each
	 * fetch, and is not fetched a third time.) */
	if (axis_db_result_get_n_rows(row) > 0) {
		own->answer = AXIS_ACQUIRE_ANSWER_GIVEN;
		own->retry = TRUE;
		if (row_int(row, 0, 0) >= AXIS_MUSIC_SOULSEEK_LESSER) {
			own->block = TRUE;
			own->reason = "refused";
			own->text = g_strdup("Its files were less than it was offered as, and less again when it was fetched as what they "
				"were. Axis does not fetch it again.");
		}
	}
	return TRUE;
}

gboolean
axis_music_soulseek_own_failure(
	gpointer                   data,
	const AxisAcquireProblem  *problem,
	AxisAcquireOwnFailure     *own,
	GError                   **error
){
	AxisMusic *self = data;
	g_autoptr(Fetch) f = NULL;
	g_autoptr(GError) local = NULL;
	g_auto(Verdict) v = { NULL, NULL, NULL, FALSE, FALSE, NULL, FALSE, FALSE };
	gint64 now = 0;

	/* (Removed by a person on Axis's Downloads page: what follows is the same
	 * for every kind.) */
	if (problem->protocol != AXIS_DOWNLOAD_SOULSEEK || is(problem->state, "removed"))
		return TRUE;
	f = fetch_of_grab(self, problem->grab_id, &local);
	if (local != NULL) {
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	if (f == NULL)
		return TRUE;
	if (f->ended_us == 0) {
		if (at_slskd(f)) {
			/* Its limits are its own (hold_to_limits()). */
			own->answer = AXIS_ACQUIRE_ANSWER_NOT_YET;
			return TRUE;
		}
		if (problem->not_sent) {
			v.fault = "slskd";
			v.what = g_strdup("Axis could not tell whether slskd took it, and slskd does not have it");
		} else if (is(problem->state, "gone")) {
			v.fault = "no_one";
			v.what = g_strdup("slskd no longer has it");
		} else {
			g_autoptr(GPtrArray) batches = NULL;
			guint files = 0;

			if (!axis_music_soulseek_now(self, NULL, &now, error))
				return FALSE;
			if (f->client_id != 0 && f->ref != NULL)
				(void)axis_slskd_fetch_read(self->downloads, f->client_id, NULL, f->ref, &batches, &files, &local);
			if (local != NULL && passes(local)) {
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			}
			if (batches == NULL && local != NULL && now - f->updated_us < (gint64)UNREAD_S * SECOND) {
				/* (slskd says whose fault it was once it answers.) */
				own->answer = AXIS_ACQUIRE_ANSWER_NOT_YET;
				return TRUE;
			}
			if (batches != NULL) {
				judge_end(f, batches, files, problem->message, &v);
			} else {
				v.fault = "slskd";
				v.what = axis_download_text_clean(problem->message, WHY_MAX);
				if (v.what == NULL)
					v.what = g_strdup("it failed at slskd");
			}
		}
		if (!conclude(self, f, &v, error))
			return FALSE;
	}
	own->answer = AXIS_ACQUIRE_ANSWER_GIVEN;
	own->retry = TRUE;
	return consequence(self, f->id, &own->block, &own->until_us, &own->text, error);
}

/* ── The claim ──────────────────────────────────────────────────── */

gboolean
axis_music_soulseek_claimed(
	gpointer                    data,
	AxisDbConn                 *conn,
	AxisAcquireWant            *want,
	const AxisAcquireGrabSpec  *grab,
	gint64                      grab_id,
	GError                    **error
){
	AxisMusic *self = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *album = NULL;
	g_autofree gchar *folder = NULL;
	g_autofree gchar *at = NULL;
	g_autofree gchar *format = NULL;
	g_autoptr(AxisDbResult) stored = NULL;
	g_autoptr(AxisMusicSoulseekFolder) kept = NULL;
	const gchar *params[6];
	gint64 now = 0;

	if (grab->protocol != AXIS_DOWNLOAD_SOULSEEK)
		return TRUE;
	if (!axis_music_soulseek_now(self, conn, &now, error))
		return FALSE;
	params[0] = id = int_text(grab_id);
	params[1] = album = int_text(want->owner_id);
	params[2] = folder = int_text(grab->release_id);
	params[3] = grab->manual ? "true" : "false";
	params[4] = at = int_text(now);
	/* (As it is ranked: by what its files were when it was fetched before.) */
	if (!axis_db_conn_exec(conn, "SELECT " AXIS_MUSIC_SOULSEEK_FOLDER_COLUMNS " FROM music_soulseek_folder f"
	        " WHERE f.id = $1::bigint", 1, &params[2], &stored, error))
		return FALSE;
	if (axis_db_result_get_n_rows(stored) > 0)
		kept = axis_music_soulseek_folder_from(stored, 0, 0);
	params[5] = format = axis_music_format_key(kept != NULL ? kept->format : AXIS_MUSIC_FORMAT_NONE);
	/* (In the half of the search whose answer it is: an album that a person
	 * asked for is fetched for them.) */
	if (!axis_db_conn_exec(conn, "INSERT INTO music_soulseek_fetch (grab_id, album_id, folder_id, search_id, username,"
	        " folder_key, person, format, created_at) SELECT $1::bigint, s.album_id, f.id, s.id, f.username, f.key,"
	        " $4::boolean OR s.person, $6, " AT("$5") " FROM music_soulseek_folder f JOIN music_soulseek_search s ON"
	        " s.id = f.search_id WHERE f.id = $3::bigint AND s.album_id = $2::bigint AND f.refused IS NULL RETURNING id", 6,
	        params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		g_free(want->refusal);
		want->refusal = g_strdup("Soulseek's answer with that folder is not kept any more");
		g_set_error_literal(error, AXIS_DB_ERROR, AXIS_DB_ERROR_UNIQUE_VIOLATION, want->refusal);
		return FALSE;
	}
	return axis_music_soulseek_wake(conn, error);
}

gboolean
axis_music_soulseek_sends_later(
	gpointer                   data,
	const AxisAcquireGrabSpec *grab
){
	(void)data;
	return grab->protocol == AXIS_DOWNLOAD_SOULSEEK;
}

gboolean
axis_music_soulseek_claim_waits(
	gpointer     data,
	AxisDbConn  *conn,
	gint64       grab_id,
	gboolean    *waits,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(grab_id);
	const gchar *params[1] = { id };

	(void)data;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_soulseek_fetch WHERE grab_id = $1::bigint AND state IN ('queued',"
	        " 'sending') AND ended_at IS NULL", 1, params, &row, error))
		return FALSE;
	*waits = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}

/* ── What was left ──────────────────────────────────────────────── */

static gboolean
set_state(
	AxisMusic    *self,
	const Fetch  *f,
	const gchar  *state,
	GError      **error
){
	g_autofree gchar *id = int_text(f->id);
	g_autofree gchar *at = NULL;
	const gchar *params[3] = { id, state, NULL };
	gint64 now = 0;

	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	params[2] = at = int_text(now);
	return axis_db_pool_exec(self->pool, "UPDATE music_soulseek_fetch SET state = $2, waits = NULL, next_at = NULL,"
		" sent_at = CASE WHEN $2 = 'sent' THEN coalesce(sent_at, " AT("$3") ") ELSE sent_at END WHERE id = $1::bigint"
		" AND ended_at IS NULL", 3, params, NULL, error);
}

/* One that Axis left while it was sent: a download that was made for it is its
 * own; without one it waits for its turn again.  (What it used stays counted.) */
static gboolean
take_up(
	AxisMusic    *self,
	const Fetch  *f,
	GError      **error
){
	AxisAcquireSending sending;
	AxisAcquireTarget target;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
	g_autofree gchar *problem = NULL;

	if (f->download_id != 0)
		return set_state(self, f, "sent", error);
	memset(&sending, 0, sizeof(sending));
	sending.adopt = TRUE;
	owner_of(f, &target);
	return axis_acquire_send_claimed(self->acquire, &target, f->grab_id, &sending, &result, &problem, error) &&
		set_state(self, f, result == AXIS_ACQUIRE_GRAB_SENT ? "sent" : "queued", error);
}

/* One whose grab is over, or gone with its album. */
static gboolean
settle(
	AxisMusic    *self,
	const Fetch  *f,
	GError      **error
){
	g_auto(Verdict) v = { NULL, NULL, NULL, FALSE, FALSE, NULL, FALSE, FALSE };
	gboolean queued = FALSE;

	if (f->grab_id == 0) {
		v.what = g_strdup("the album was removed");
		/* (Its transfers go with remove_orphans(), by its download.) */
		if (!is(f->state, "queued"))
			v.cancelled = g_string_new(NULL);
		return conclude(self, f, &v, error);
	}
	/* (Done once for a grab: a crash came between the two.) */
	if (is(f->close_reason, "not_sent") && !axis_acquire_retry_after(self->acquire, f->album_id, f->grab_id, &queued, error))
		return FALSE;
	v.came = is(f->close_reason, "imported");
	if (is(f->close_reason, "not_imported") && f->lesser) {
		v.came = TRUE;
		v.what = g_strdup("its files were less than it was offered as");
	} else if (is(f->close_reason, "not_imported") || is(f->close_reason, "fake")) {
		v.fault = "folder";
		v.what = g_strdup("its files were not the album's");
	} else {
		v.what = g_strdup(is(f->close_reason, "imported") ? "it was imported" : "its grab was closed");
	}
	return conclude(self, f, &v, error);
}

/* Of an import i: nothing but the follow-up had to do with it.  It was made by
 * itself and waits for no album, no file of it was placed or is the library's,
 * and no person did anything with it; or Axis dismissed it here, and was stopped
 * before it removed the download. */
#define UNTOUCHED "(i.owner_id IS NULL AND i.kind = 'auto' AND i.requested_by IS NULL AND (i.state IN ('waiting', 'blocked')" \
	" OR (i.state = 'dismissed' AND EXISTS (SELECT 1 FROM import_action a WHERE a.import_id = i.id AND a.action = 'dismiss'" \
	"  AND a.by_user = 'Axis')))" \
	" AND NOT EXISTS (SELECT 1 FROM import_action a WHERE a.import_id = i.id AND a.by_user IS DISTINCT FROM 'Axis')" \
	" AND NOT EXISTS (SELECT 1 FROM import_file f WHERE f.import_id = i.id AND (f.step IS NOT NULL OR f.source_state IS NOT"  \
	"  NULL OR f.library_file_id IS NOT NULL)))"

/* Of a download d of Soulseek's for Music: no album waits for it.  (A grab goes
 * with its album, so that the follow-up knows nothing of it; one that its grab
 * has not been told of yet is not one.) */
#define ORPHAN "d.protocol = 'soulseek' AND d.module = '" AXIS_MUSIC_MODULE_ID "' AND d.client_ref IS NOT NULL" \
	" AND d.sent_at IS NOT NULL AND d.state IN ('queued', 'downloading', 'paused', 'completed')" \
	" AND NOT EXISTS (SELECT 1 FROM music_grab g WHERE g.download_id = d.id)" \
	" AND NOT EXISTS (SELECT 1 FROM music_soulseek_fetch x WHERE x.state = 'sending' AND x.ended_at IS NULL)"

/* The downloads that remove_orphans() leaves say so, once, on the Downloads page:
 * those that no album is to have and no import is at work on. */
static gboolean
tell_left(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT d.id FROM download d WHERE " ORPHAN " AND d.state = 'completed'"
	        " AND d.folder_removal IS DISTINCT FROM 'left' AND EXISTS (SELECT 1 FROM import i WHERE i.download_id = d.id"
	        "  AND NOT " UNTOUCHED ") AND NOT EXISTS (SELECT 1 FROM import i WHERE i.download_id = d.id AND (i.state IN"
	        "  ('running', 'imported') OR EXISTS (SELECT 1 FROM music_album a WHERE a.id = i.owner_id)))"
	        " ORDER BY d.id LIMIT 20", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		if (!axis_downloads_note_left(self->downloads, row_int(rows, i, 0), "Its album was removed from Axis, and an import had "
		        "to do with its files already, so Axis does not delete them. To be rid of them, select Remove.", error))
			return FALSE;
		g_message("music: download %" G_GINT64_FORMAT " of a removed album is left at slskd: an import had to do with its "
			"files", row_int(rows, i, 0));
	}
	return TRUE;
}

typedef struct
{
	gint64   download_id;
	gboolean claimed;
} Orphan;

/* The last look at one, and its claim, in one step: no import of it is opened
 * from then on, and one that was opened before is seen. */
static gboolean
claim_orphan(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	Orphan *orphan = data;

	(void)self;
	return axis_downloads_claim_removal(conn, orphan->download_id, ORPHAN " AND NOT EXISTS (SELECT 1 FROM import i"
		" WHERE i.download_id = d.id AND (i.state <> 'dismissed' OR NOT " UNTOUCHED "))", &orphan->claimed, error);
}

/* The downloads of albums that were removed: nobody waits for them, and their
 * transfers and folders go.  Of one that came that is its music, so it goes only
 * when no import had to do with it; one that merely waits for an album is
 * dismissed first. */
static gboolean
remove_orphans(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	guint i;

	if (!axis_db_pool_exec(self->pool, "SELECT d.id, coalesce((SELECT max(i.id) FROM import i WHERE i.download_id = d.id AND"
	        "  i.state IN ('waiting', 'blocked')), 0) FROM download d JOIN download_client c ON c.id = d.client_id"
	        " WHERE c.enabled AND " ORPHAN
	        " AND NOT EXISTS (SELECT 1 FROM import i WHERE i.download_id = d.id AND NOT " UNTOUCHED ")"
	        " ORDER BY d.id LIMIT 20", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autoptr(GError) local = NULL;
		g_autoptr(GError) unclaimed = NULL;
		Orphan orphan = { row_int(rows, i, 0), FALSE };
		gint64 import_id = row_int(rows, i, 1);

		if (import_id != 0 && (self->import == NULL || !axis_import_act(self->import, import_id, AXIS_IMPORT_ACT_DISMISS, -1,
		        0, "Axis", NULL, &local))) {
			if (local != NULL && local->domain == AXIS_DB_ERROR) {
				g_propagate_error(error, g_steal_pointer(&local));
				return FALSE;
			}
			g_message("music: the import of a removed album's download is not dismissed yet: %s", local != NULL ?
				local->message : "imports do not run here");
			continue;
		}
		/* (A person may have given it to an album since it was read.) */
		if (!axis_music_in_transaction(self, claim_orphan, &orphan, error))
			return FALSE;
		if (!orphan.claimed)
			continue;
		if (!axis_downloads_remove(self->downloads, orphan.download_id, TRUE, &local) &&
		    !axis_downloads_unclaim(self->downloads, orphan.download_id, &unclaimed))
			/* (The claim ends by itself, after an hour.) */
			g_message("music: the download of a removed album stays claimed for now: %s", unclaimed->message);
		if (local != NULL && passes(local)) {
			g_propagate_error(error, g_steal_pointer(&local));
			return FALSE;
		}
		if (local != NULL)
			g_message("music: the download of a removed album is asked to go again: %s", local->message);
	}
	return tell_left(self, error);
}

/* ── The limits of one at slskd ─────────────────────────────────── */

typedef struct
{
	guint    here;
	guint    there;
	guint    moving;
	guint    left;
	gint64   first_us;	/* when its first file was queued */
	GString *ids;		/* of those that have not ended, as JSON */
} Progress;

static void
progress_read(
	const GPtrArray *batches,
	Progress        *p
){
	guint i;
	guint k;

	memset(p, 0, sizeof(*p));
	p->ids = g_string_new(NULL);
	for (i = 0; i < batches->len; i++) {
		const AxisSlskdBatch *batch = g_ptr_array_index(batches, i);

		for (k = 0; k < batch->transfers->len; k++) {
			const AxisSlskdTransfer *t = g_ptr_array_index(batch->transfers, k);

			if (t->enqueued_us != 0 && (p->first_us == 0 || t->enqueued_us < p->first_us))
				p->first_us = t->enqueued_us;
			if (axis_slskd_transfer_ended(t->state))
				continue;
			p->left++;
			p->here += t->state == AXIS_SLSKD_TRANSFER_QUEUED_HERE;
			p->there += t->state == AXIS_SLSKD_TRANSFER_QUEUED_THERE;
			p->moving += t->state == AXIS_SLSKD_TRANSFER_MOVING;
			if (t->id != NULL && axis_slskd_id_valid(t->id))
				g_string_append_printf(p->ids, "%s\"%s\"", p->ids->len > 0 ? "," : "", t->id);
		}
	}
}

/* Since when a file of it moves without a new byte: kept on its row, so that
 * one that starts after hours in a queue has its own ten minutes. */
static gboolean
moving_since(
	AxisMusic    *self,
	const Fetch  *f,
	gboolean      moves,
	gint64        now,
	gint64       *since,
	GError      **error
){
	g_autofree gchar *id = int_text(f->id);
	g_autofree gchar *at = NULL;
	const gchar *params[2] = { id, NULL };

	*since = moves ? (f->next_us != 0 && f->next_us <= now ? f->next_us : now) : 0;
	if (*since == f->next_us)
		return TRUE;
	params[1] = at = int_text(*since);
	return axis_db_pool_exec(self->pool, "UPDATE music_soulseek_fetch SET next_at = " AT("$2") " WHERE id = $1::bigint"
		" AND ended_at IS NULL", 2, params, NULL, error);
}

static gboolean
hold_to_limits(
	AxisMusic     *self,
	const Fetch   *f,
	GCancellable  *cancellable,
	GError       **error
){
	g_autoptr(GPtrArray) batches = NULL;
	g_autoptr(GError) local = NULL;
	g_auto(Verdict) v = { NULL, NULL, NULL, FALSE, FALSE, NULL, FALSE, FALSE };
	gint64 queue_s = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_QUEUE, 120) * 60;
	Progress p;
	gint64 since = 0;
	gint64 now = 0;
	guint files = 0;
	gboolean whole;
	gboolean ok;

	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	whole = now - f->sent_us >= (gint64)WHOLE_S * SECOND;
	(void)axis_slskd_fetch_read(self->downloads, f->client_id, cancellable, f->ref, &batches, &files, &local);
	if (local != NULL && passes(local)) {
		g_propagate_error(error, g_steal_pointer(&local));
		return FALSE;
	}
	if (batches == NULL && !whole)
		return TRUE;
	if (batches == NULL)
		batches = g_ptr_array_new();
	progress_read(batches, &p);
	if (!moving_since(self, f, p.moving > 0, now, &since, error)) {
		g_string_free(p.ids, TRUE);
		return FALSE;
	}
	if (p.left > 0 && p.there == p.left && now - MAX(p.first_us, f->progress_us) >= queue_s * SECOND) {
		v.fault = "peer";
		v.what = g_strdup_printf("its queue was too long: no song came in %" G_GINT64_FORMAT " minutes", queue_s / 60);
	} else if (p.moving > 0 && now - MAX(since, f->progress_us) >= (gint64)STALL_S * SECOND) {
		v.fault = "peer";
		v.what = g_strdup("it stalled: nothing of a song that was on its way came in 10 minutes");
	} else if (whole && (p.left > 0 || batches->len == 0)) {
		v.fault = p.there + p.moving > 0 ? "peer" : "slskd";
		v.what = g_strdup("it was not done within 12 hours");
	}
	if (v.fault == NULL) {
		g_string_free(p.ids, TRUE);
		return TRUE;
	}
	v.cancelled = p.ids;
	ok = conclude(self, f, &v, error) && close_grab(self, f, error);
	return ok;
}

/* ── Those that wait ────────────────────────────────────────────── */

/* Why the queued @f is not waited for any more, a clause; %NULL when it is. */
static gboolean
waits_for_nothing(
	AxisMusic                *self,
	AxisDbConn               *conn,
	const AxisMusicSoulseek  *source,
	const Fetch              *f,
	gint64                    now,
	gchar                   **why,
	GError                  **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *folder = int_text(f->folder_id);
	g_autofree gchar *at = int_text(now);
	const gchar *params[3] = { folder, at, f->user };
	const gchar *closed = axis_music_soulseek_closed(source, now);
	AxisMusicSoulseekUsed used;
	gboolean whole;

	*why = NULL;
	if (closed != NULL) {
		*why = g_strdup(closed);
		return TRUE;
	}
	if (!axis_music_soulseek_used(self, conn, source, f->person, now, &used, error) ||
	    !axis_db_conn_exec(conn, "SELECT f.id IS NOT NULL, f.refused, coalesce(f.whole, false),"
	        " (SELECT count(*) FROM music_soulseek_use u WHERE u.search_id = f.search_id AND u.kind = 'listing' AND u.made),"
	        " coalesce(" AXIS_MUSIC_SOULSEEK_BANNED ", false), coalesce(p.rests_until > " AT("$2") ", false), p.why,"
	        " greatest(jsonb_array_length(coalesce(f.discs, '[]')), 1)"
	        " FROM (SELECT 1) one LEFT JOIN music_soulseek_folder f ON f.id = $1::bigint"
	        " LEFT JOIN music_soulseek_peer p ON p.username = $3", 3, params, &row, error))
		return FALSE;
	whole = row_bool(row, 0, 2);
	if (!row_bool(row, 0, 0))
		*why = g_strdup("the answer that it was in is not kept any more");
	else if (!axis_db_result_is_null(row, 0, 1))
		*why = g_strdup_printf("its peer's own listing of it refused it: %s", axis_db_result_get_text(row, 0, 1));
	else if (row_bool(row, 0, 4))
		*why = g_strdup_printf("%s banned Axis", f->user);
	else if (row_bool(row, 0, 5))
		*why = g_strdup_printf("%s is asked for nothing for now: %s", f->user, axis_db_result_get_text(row, 0, 6));
	else if (!whole && row_int(row, 0, 3) >= AXIS_MUSIC_SOULSEEK_ANSWER_LISTINGS)
		*why = g_strdup_printf("some of its songs were not in the answer, and %d folders of that answer were listed already",
			AXIS_MUSIC_SOULSEEK_ANSWER_LISTINGS);
	else if (used.listings)
		*why = g_strdup(AXIS_MUSIC_SOULSEEK_NO_LISTINGS);
	else if (!whole && used.listings_left < row_int(row, 0, 7))
		*why = g_strdup("some of its songs were not in the answer, and too few of the day's listings are left");
	else if (used.fetches)
		*why = g_strdup("the folders that may be fetched from Soulseek for now were fetched");
	return TRUE;
}

/* What a fetch waited for, in words, once it is over (while it waits:
 * axis_music_soulseek_fetch_waits()). */
static const gchar *
waits_text(const gchar *waits)
{
	if (is(waits, "logged_out"))
		return "slskd was not logged in to Soulseek";
	if (is(waits, "no_answer"))
		return "slskd did not answer";
	if (is(waits, "two_running"))
		return "two other folders were fetched meanwhile";
	if (is(waits, "peer_busy"))
		return "another folder of the same person was fetched meanwhile";
	if (is(waits, "busy"))
		return "slskd was busy with other requests";
	if (is(waits, "setup"))
		return "slskd was set up so that it could not take it";
	if (is(waits, "failing"))
		return "slskd failed the folders before it";
	return "its turn did not come";
}

static gboolean
drop_queued(
	AxisMusic  *self,
	GError    **error
){
	g_autoptr(GPtrArray) queued = fetches_load(self, "x.state = 'queued' AND x.ended_at IS NULL", NULL, error);
	guint i;

	if (queued == NULL)
		return FALSE;
	for (i = 0; i < queued->len; i++) {
		const Fetch *f = g_ptr_array_index(queued, i);
		g_autoptr(AxisMusicSoulseek) source = NULL;
		g_autofree gchar *why = NULL;
		const gchar *needed = NULL;
		AxisDbConn *conn;
		gint64 now = 0;
		gboolean ok;

		if (!axis_music_soulseek_get(self, &source, error))
			return FALSE;
		conn = axis_db_pool_acquire(self->pool, error);
		if (conn == NULL)
			return FALSE;
		ok = axis_music_soulseek_now(self, conn, &now, error) && waits_for_nothing(self, conn, source, f, now, &why, error);
		axis_db_pool_release(self->pool, conn);
		if (!ok)
			return FALSE;
		if (why == NULL) {
			if (!axis_music_still_needed_for(self, f->album_id, f->grab_id, f->manual, &needed, error))
				return FALSE;
			if (needed != NULL)
				why = g_strdup(needed);
			/* (One made ahead of now: the clock was set back.) */
			else if (now - f->created_us >= (gint64)WAIT_MOST_S * SECOND)
				why = g_strdup_printf("it waited 6 hours for its turn, since %s", waits_text(f->waits));
		}
		if (why != NULL && !drop(self, f, why, error))
			return FALSE;
	}
	return TRUE;
}

/* ── The one that is made now ───────────────────────────────────── */

/**
 * Take:
 * @take: the one that is next is counted and marked as being sent
 * @fetch: (nullable): that one
 * @client_id: the slskd it is asked of
 * @use_id: its row of the budget
 * @before_us: the source's last request before the one that is made now
 * @next_us: when the next could be, 0 for no such time
 */
typedef struct
{
	gboolean   take;
	GPtrArray *queued;
	Fetch     *fetch;
	gint64     client_id;
	gint64     use_id;
	gint64     before_us;
	gint64     next_us;
} Take;

/* Why no fetch is made now, a word; *@until when that ends, 0 for no such
 * time. */
static const gchar *
not_now(
	const AxisMusicSoulseek  *source,
	gint64                    now,
	gint64                   *until
){
	gint64 gap = source->last_request_us + (gint64)GAP_S * SECOND;

	*until = 0;
	if (source->seen != AXIS_MUSIC_SOULSEEK_LOGGED_IN)
		return source->seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT ? "logged_out" : "no_answer";
	if (source->quiet_until_us > now) {
		*until = source->quiet_until_us;
		return "quiet";
	}
	if (source->fetch_failing_until_us > now) {
		*until = source->fetch_failing_until_us;
		return is(source->fetch_fault, "setup") ? "setup" : "failing";
	}
	/* (Further ahead than the gap is long: the clock was set back.) */
	gap = MIN(gap, now + (gint64)GAP_S * SECOND);
	if (source->last_request_us != 0 && gap > now) {
		*until = gap;
		return "gap";
	}
	return NULL;
}

static gboolean
take_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	Take *take = data;
	gint64 until = 0;
	const gchar *shut = not_now(source, now, &until);
	g_autofree gchar *at = int_text(now);
	guint i;

	take->fetch = NULL;
	take->client_id = source->client_id;
	take->next_us = until;
	for (i = 0; i < take->queued->len; i++) {
		Fetch *f = g_ptr_array_index(take->queued, i);
		g_autoptr(AxisDbResult) row = NULL;
		g_autoptr(AxisDbResult) used = NULL;
		g_autofree gchar *id = int_text(f->id);
		g_autofree gchar *album = int_text(f->album_id);
		g_autofree gchar *search = int_text(f->search_id);
		g_autofree gchar *why = NULL;
		const gchar *params[3] = { id, f->user, NULL };
		const gchar *use[4] = { album, search, f->person ? "true" : "false", at };
		const gchar *waits = shut;

		/* What is at slskd is counted by its downloads: one whose grab was closed
		 * is there until it was removed. */
		if (!axis_db_conn_exec(conn, "SELECT x.ended_at IS NULL AND x.state = 'queued', coalesce(f.whole, false), l.n,"
		        " l.same FROM music_soulseek_fetch x LEFT JOIN music_soulseek_folder f ON f.id = x.folder_id,"
		        " (SELECT count(*) AS n, coalesce(bool_or(o.username = $2 OR starts_with(d.release_name, $2 || ':')), false)"
		        "   AS same FROM download d LEFT JOIN music_grab g ON g.download_id = d.id LEFT JOIN music_soulseek_fetch o"
		        "   ON o.grab_id = g.id WHERE d.protocol = 'soulseek' AND d.module = '" AXIS_MUSIC_MODULE_ID "'"
		        "   AND d.state IN ('sending', 'queued', 'downloading', 'paused')) l WHERE x.id = $1::bigint", 2, params, &row,
		        error))
			return FALSE;
		if (axis_db_result_get_n_rows(row) == 0 || !row_bool(row, 0, 0))
			continue;
		if (waits == NULL && f->next_us > now && f->next_us <= now + (gint64)AXIS_MUSIC_SOULSEEK_BUSY_S * SECOND) {
			waits = "busy";
			take->next_us = take->next_us == 0 ? f->next_us : MIN(take->next_us, f->next_us);
		}
		if (waits == NULL && row_int(row, 0, 2) >= AT_ONCE)
			waits = "two_running";
		if (waits == NULL && row_bool(row, 0, 3))
			waits = "peer_busy";
		if (waits != NULL) {
			if (is(waits, f->waits))
				continue;
			params[1] = waits;
			if (!axis_db_conn_exec(conn, "UPDATE music_soulseek_fetch SET waits = $2 WHERE id = $1::bigint", 2, params, NULL,
			        error))
				return FALSE;
			continue;
		}
		/* (Dropped at the next turn.) */
		if (!waits_for_nothing(self, conn, source, f, now, &why, error))
			return FALSE;
		if (why != NULL) {
			take->next_us = now;
			continue;
		}
		take->fetch = f;
		if (!take->take)
			return TRUE;
		if (!axis_db_conn_exec(conn, "INSERT INTO music_soulseek_use (kind, album_id, search_id, person, at) VALUES ('fetch',"
		        " (SELECT a.id FROM music_album a WHERE a.id = $1::bigint), $2::bigint, $3::boolean, " AT("$4") ")"
		        " RETURNING id", 4, use, &used, error) ||
		    (!row_bool(row, 0, 1) && !axis_db_conn_exec(conn, "INSERT INTO music_soulseek_use (kind, album_id, search_id,"
		        " person, at) VALUES ('listing', (SELECT a.id FROM music_album a WHERE a.id = $1::bigint), $2::bigint,"
		        " $3::boolean, " AT("$4") ")", 4, use, NULL, error)) ||
		    (params[1] = axis_db_result_get_text(used, 0, 0)) == NULL ||
		    !axis_db_conn_exec(conn, "UPDATE music_soulseek_fetch SET state = 'sending', waits = NULL, next_at = NULL,"
		        " use_id = $2::bigint WHERE id = $1::bigint", 2, params, NULL, error))
			return FALSE;
		take->use_id = row_int(used, 0, 0);
		take->before_us = source->last_request_us;
		source->last_request_us = source->unsettled_us = now;
		return TRUE;
	}
	return TRUE;
}

/* A request goes out now: the next one waits for it. */
static gboolean
request_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	(void)self;
	(void)conn;
	(void)data;
	(void)error;
	source->last_request_us = source->unsettled_us = now;
	return TRUE;
}

typedef struct
{
	AxisMusic  *self;
	const Take *take;
	gboolean    ended;	/* asked to go on, it was not to */
	gchar      *why;	/* and why */
	gint64      before_us;	/* the source's last request before the one that it was asked for */
} GoOn;

static void
go_on_clear(GoOn *go)
{
	g_free(go->why);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(GoOn, go_on_clear)

/* The switch, the account, a stop, the client and the grab, and the mark of the
 * request that goes out when all of them let it. */
static gboolean
go_on_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	GoOn *go = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *grab = int_text(go->take->fetch->grab_id);
	const gchar *params[1] = { grab };
	const gchar *why = axis_music_soulseek_closed(source, now);

	(void)self;
	if (!axis_db_conn_exec(conn, "SELECT 1 FROM music_grab WHERE id = $1::bigint AND closed_at IS NULL", 1, params, &row,
	        error))
		return FALSE;
	if (why == NULL && source->client_id != go->take->client_id)
		why = "another slskd was chosen meanwhile";
	if (why == NULL && axis_db_result_get_n_rows(row) == 0)
		why = "its grab was closed";
	if (why != NULL) {
		go->why = g_strdup(why);
		return TRUE;
	}
	go->before_us = source->last_request_us;
	source->last_request_us = source->unsettled_us = now;
	return TRUE;
}

/* Asked before each request but the first, also before one that slskd was too
 * busy for is made again: a person's switch, a stop and the end of the grab
 * come in between.  (The login is its caller's check.) */
static gboolean
go_on(
	gpointer   data,
	gchar    **why
){
	GoOn *go = data;
	const Fetch *f = go->take->fetch;
	const gchar *needed = NULL;
	g_autoptr(GError) error = NULL;

	g_clear_pointer(&go->why, g_free);
	if (!axis_music_still_needed_for(go->self, f->album_id, f->grab_id, f->manual, &needed, &error))
		go->why = g_strdup(error->message);
	else if (needed != NULL)
		go->why = g_strdup(needed);
	else if (!axis_music_soulseek_change(go->self, go_on_change, go, &error))
		go->why = g_strdup(error->message);
	go->ended = go->why != NULL;
	*why = g_strdup(go->why);
	return !go->ended;
}

/**
 * Again:
 * @waits: what the fetch waits for, a word, and @seconds how long at least
 * @unlisted: the listing that was counted with it was not made either
 * @unasked: nothing was asked of the network since @take->before_us
 * @setup: slskd is set up so that it can take none
 * @part: discs of it were asked for before slskd was too busy: it stays counted
 */
typedef struct
{
	const Take  *take;
	const gchar *waits;
	gint64       seconds;
	gboolean     unlisted;
	gboolean     unasked;
	gboolean     setup;
	gboolean     part;
} Again;

/* The fetch waits again.  When no folder was asked for it is counted when one
 * is. */
static gboolean
again_change(
	AxisMusic          *self,
	AxisDbConn         *conn,
	AxisMusicSoulseek  *source,
	gint64              now,
	gpointer            data,
	GError            **error
){
	const Again *again = data;
	g_autofree gchar *id = int_text(again->take->fetch->id);
	g_autofree gchar *use = int_text(again->take->use_id);
	g_autofree gchar *next = int_text(now + again->seconds * SECOND);
	const gchar *uses[2] = { use, again->unlisted ? "true" : "false" };
	const gchar *params[3] = { id, again->waits, next };

	(void)self;
	if (again->unasked) {
		/* (As if it had not been its turn: no wait counts from it, and no loss of
		 * the login is laid to it.) */
		source->last_request_us = again->take->before_us;
		source->unsettled_us = 0;
	}
	if (again->setup)
		axis_music_soulseek_fetch_failed(source, TRUE, now);
	return (again->part ? axis_db_conn_exec(conn, "UPDATE music_soulseek_fetch SET part_tries = part_tries + 1"
		" WHERE id = $1::bigint", 1, params, NULL, error) :
		axis_db_conn_exec(conn, "UPDATE music_soulseek_use l SET made = false FROM music_soulseek_use u"
		" WHERE u.id = $1::bigint AND (l.id = u.id OR ($2::boolean AND l.kind = 'listing' AND l.at = u.at"
		"  AND l.search_id = u.search_id))", 2, uses, NULL, error)) &&
		(again->waits == NULL || axis_db_conn_exec(conn, "UPDATE music_soulseek_fetch SET state = 'queued', waits = $2,"
		" next_at = " AT("$3") " WHERE id = $1::bigint AND ended_at IS NULL", 3, params, NULL, error));
}

static gboolean
wait_again(
	AxisMusic    *self,
	const Take   *take,
	const gchar  *waits,
	GError      **error
){
	Again again = { take, waits, BUSY_S, FALSE, FALSE, FALSE, FALSE };

	return axis_music_soulseek_change(self, again_change, &again, error);
}

/* slskd was busy and nothing of it was asked of anyone, and then it was not to
 * go on, for @why. */
static gboolean
drop_unasked(
	AxisMusic    *self,
	const Take   *take,
	const gchar  *why,
	GError      **error
){
	Again again = { take, NULL, 0, FALSE, TRUE, FALSE, FALSE };

	return axis_music_soulseek_change(self, again_change, &again, error) && drop(self, take->fetch, why, error);
}

/* One more disc's folder is listed: one of the day's listings, and not one
 * folder more of its answer. */
static gboolean
count_listing(
	AxisMusic   *self,
	const Take  *take,
	gint64      *use_id,
	GError     **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *use = int_text(take->use_id);
	g_autofree gchar *at = NULL;
	const gchar *params[2] = { use, NULL };
	gint64 now = 0;

	*use_id = 0;
	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	params[1] = at = int_text(now);
	if (!axis_db_pool_exec(self->pool, "INSERT INTO music_soulseek_use (kind, album_id, person, at) SELECT 'listing',"
	        " u.album_id, u.person, " AT("$2") " FROM music_soulseek_use u WHERE u.id = $1::bigint RETURNING id", 2, params,
	        &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0)
		*use_id = row_int(row, 0, 0);
	return TRUE;
}

static gboolean
uncount(
	AxisMusic  *self,
	gint64      use_id,
	GError    **error
){
	g_autofree gchar *use = int_text(use_id);
	const gchar *params[1] = { use };

	return axis_db_pool_exec(self->pool, "UPDATE music_soulseek_use SET made = false WHERE id = $1::bigint", 1, params, NULL,
		error);
}

/* The peer was asked for, and not reached: one of the day's listings, and none
 * of its fetches nor of its answer's listings. */
static gboolean
count_unreached(
	AxisMusic  *self,
	gint64      use_id,
	gboolean    listing,
	GError    **error
){
	g_autofree gchar *use = int_text(use_id);
	const gchar *params[1] = { use };

	/* (The listing that was asked has its own row, made in the same moment.) */
	return axis_db_pool_exec(self->pool, listing ?
		"WITH l AS (UPDATE music_soulseek_use l SET search_id = NULL FROM music_soulseek_use u WHERE u.id = $1::bigint"
		"  AND l.kind = 'listing' AND l.at = u.at AND l.search_id = u.search_id)"
		" UPDATE music_soulseek_use SET made = false WHERE id = $1::bigint" :
		"UPDATE music_soulseek_use SET kind = 'listing', search_id = NULL WHERE id = $1::bigint", 1, params, NULL, error);
}

/* slskd's state read now: %TRUE when it is logged in; else *@waits. */
static gboolean
logged_in_now(
	AxisMusic     *self,
	gint64         client_id,
	GCancellable  *cancellable,
	const gchar  **waits,
	GError       **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;

	*waits = NULL;
	if (!axis_music_soulseek_look_at(self, client_id, cancellable, error) || !axis_music_soulseek_get(self, &source, error))
		return FALSE;
	if (source->seen != AXIS_MUSIC_SOULSEEK_LOGGED_IN)
		*waits = source->seen == AXIS_MUSIC_SOULSEEK_LOGGED_OUT ? "logged_out" : "no_answer";
	return TRUE;
}

static gboolean
refuse_folder(
	AxisMusic    *self,
	const Fetch  *f,
	const gchar  *why,
	GError      **error
){
	g_autofree gchar *id = int_text(f->folder_id);
	g_autofree gchar *cut = g_utf8_substring(why, 0, MIN(g_utf8_strlen(why, -1), PROBLEM_MAX));
	g_autofree gchar *text = g_strdup_printf("its peer's own listing of it refused it: %s", cut);
	const gchar *params[2] = { id, cut };

	return axis_db_pool_exec(self->pool, "UPDATE music_soulseek_folder SET refused = $2 WHERE id = $1::bigint", 2, params,
		NULL, error) && drop(self, f, text, error);
}

static gboolean
store_listed(
	AxisMusic                      *self,
	const AxisMusicSoulseekFolder  *folder,
	GError                        **error
){
	g_autofree gchar *id = int_text(folder->id);
	g_autofree gchar *parts = axis_music_soulseek_parts_json(folder);
	g_autofree gchar *files = axis_music_soulseek_files_json(folder);
	gchar rates[3][G_ASCII_DTOSTR_BUF_SIZE];
	const gchar *params[6] = { id, parts, files, g_ascii_dtostr(rates[0], sizeof(rates[0]), folder->rate_size),
		g_ascii_dtostr(rates[1], sizeof(rates[1]), folder->rate), g_ascii_dtostr(rates[2], sizeof(rates[2]), folder->fit) };

	return axis_db_pool_exec(self->pool, "UPDATE music_soulseek_folder SET discs = $2::jsonb, files = $3::jsonb,"
		" rate_size = $4::double precision, rate = $5::double precision, fit = $6::double precision, whole = true"
		" WHERE id = $1::bigint", 6, params, NULL, error);
}

/* How the turn of a fetch goes on after a step of it. */
typedef enum
{
	STEP_ON,
	STEP_OVER,	/* it waits again, or it ended */
	STEP_FAILED	/* with the error */
} Step;

static Step
step_over(gboolean ok)
{
	return ok ? STEP_OVER : STEP_FAILED;
}

/* The peer's own listing of each of the folder's parts, in the place of the
 * answer's files when they hold to every rule again and are of the format that
 * was grabbed. */
static Step
list_folder(
	AxisMusic                       *self,
	Take                            *take,
	const AxisMusicSoulseekAlbum    *album,
	AxisMusicSoulseekFolder        **folder,
	GCancellable                    *cancellable,
	GError                         **error
){
	const Fetch *f = take->fetch;
	g_autoptr(GPtrArray) listings = g_ptr_array_new_with_free_func((GDestroyNotify)axis_slskd_listing_free);
	g_autoptr(AxisMusicSoulseekFolder) listed = NULL;
	g_autofree gchar *format = NULL;
	g_auto(GoOn) go = { self, take, FALSE, NULL, 0 };
	guint i;

	for (i = 0; i < (*folder)->parts->len; i++) {
		const AxisMusicSoulseekPart *part = g_ptr_array_index((*folder)->parts, i);
		g_autoptr(GPtrArray) answer_folders = NULL;
		g_autoptr(GError) local = NULL;
		g_autofree gchar *why = NULL;
		const gchar *waits = NULL;
		AxisSlskdAnswer answer = AXIS_SLSKD_ANSWER_ABSENT;
		gint64 use_id = 0;
		guint k;

		if (i > 0) {
			if (!axis_music_soulseek_pause(self, GAP_MS, cancellable, error) ||
			    !logged_in_now(self, take->client_id, cancellable, &waits, error))
				return STEP_FAILED;
			if (waits != NULL)
				return step_over(wait_again(self, take, waits, error));
			if (!go_on(&go, &why))
				return step_over(drop(self, f, why, error));
			take->before_us = go.before_us;
			if (!count_listing(self, take, &use_id, error))
				return STEP_FAILED;
		}
		if (!axis_slskd_folder_list(self->downloads, take->client_id, cancellable, f->user, part->folder, &answer,
		        &answer_folders, &local)) {
			if (passes(local)) {
				g_propagate_error(error, g_steal_pointer(&local));
				return STEP_FAILED;
			}
			if (g_error_matches(local, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREADABLE))
				return step_over(refuse_folder(self, f, "it could not be read, or has too many files", error));
			return step_over(wait_again(self, take, "no_answer", error));
		}
		switch (answer) {
		case AXIS_SLSKD_ANSWER_OK:
			break;
		case AXIS_SLSKD_ANSWER_BUSY: {
			Again again = { take, "busy", BUSY_S, i == 0, TRUE, FALSE, FALSE };

			return step_over((use_id == 0 || uncount(self, use_id, error)) &&
				axis_music_soulseek_change(self, again_change, &again, error));
		}
		case AXIS_SLSKD_ANSWER_REFUSED:
			g_warning("music: slskd refused Axis's request for the list of a folder on Soulseek (400)");
			return step_over(refuse_folder(self, f, "slskd refused Axis's request for it", error));
		default: {
			g_auto(Verdict) v = { NULL, NULL, NULL, FALSE, FALSE, NULL, FALSE, FALSE };

			/* No answer at all: the peer's, unless it is slskd that is gone. */
			if (answer == AXIS_SLSKD_ANSWER_NOT_REACHED) {
				if (!logged_in_now(self, take->client_id, cancellable, &waits, error))
					return STEP_FAILED;
				if (waits != NULL)
					return step_over(wait_again(self, take, waits, error));
			}
			v.what = g_strdup_printf("%s could not be reached", f->user);
			v.unreached = TRUE;
			/* (The peer's hour first: the search that follows must not take it
			 * again.) */
			return step_over((i == 0 ? count_unreached(self, take->use_id, TRUE, error) :
				uncount(self, take->use_id, error)) && conclude(self, f, &v, error) &&
				drop(self, f, v.what, error));
		}
		}
		for (k = 0; k < answer_folders->len; k++) {
			const AxisSlskdListing *one = g_ptr_array_index(answer_folders, k);

			if (g_strcmp0(one->folder, part->folder) == 0)
				break;
		}
		/* (A folder that is not among them: another than was asked for.) */
		g_ptr_array_add(listings, k < answer_folders->len ? g_ptr_array_steal_index(answer_folders, k) :
			g_new0(AxisSlskdListing, 1));
	}
	listed = axis_music_soulseek_folder_listed(*folder, listings, &album->wanted);
	if (listed->code != NULL)
		return step_over(refuse_folder(self, f, listed->refused, error));
	format = axis_music_format_key(listed->format);
	if (!is(format, f->format)) {
		g_autofree gchar *why = g_strdup_printf("with every song it is %s, and it was taken for %s",
			axis_music_format_label(listed->format), axis_music_format_label((*folder)->format));

		return step_over(refuse_folder(self, f, why, error));
	}
	if (!store_listed(self, listed, error))
		return STEP_FAILED;
	axis_music_soulseek_folder_free(*folder);
	*folder = g_steal_pointer(&listed);
	return STEP_ON;
}

/* The folder's batches are sent, and what came of it written. */
static gboolean
send(
	AxisMusic                      *self,
	Take                           *take,
	const AxisMusicSoulseekFolder  *folder,
	GCancellable                   *cancellable,
	GError                        **error
){
	const Fetch *f = take->fetch;
	/* (No search of slskd's is named: Axis has deleted it there.) */
	g_autoptr(GBytes) description = axis_music_soulseek_folder_description(folder, NULL);
	g_autofree gchar *problem = NULL;
	g_autofree gchar *text = NULL;
	g_auto(Verdict) v = { NULL, NULL, NULL, FALSE, FALSE, NULL, FALSE, FALSE };
	g_auto(GoOn) go = { self, take, FALSE, NULL, 0 };
	AxisAcquireSending sending;
	AxisAcquireTarget target;
	AxisAcquireGrabResult result = AXIS_ACQUIRE_GRAB_IN_FLIGHT;
	gboolean refused = FALSE;
	gboolean block = FALSE;
	gboolean queued = FALSE;
	gint64 until = 0;

	memset(&sending, 0, sizeof(sending));
	sending.file = description;
	sending.client_id = take->client_id;
	sending.go_on = go_on;
	sending.go_on_data = &go;
	sending.hold = TRUE;
	owner_of(f, &target);
	if (!axis_acquire_send_claimed(self->acquire, &target, f->grab_id, &sending, &result, &problem, error))
		return FALSE;
	/* slskd did not take it, for nothing that is the folder's: it waits. */
	if (sending.failed == AXIS_DOWNLOAD_ERROR_BUSY && go.ended)
		return drop_unasked(self, take, go.why, error);
	/* (The person who shares it is asked for the first disc at each try.) */
	if (sending.failed == AXIS_DOWNLOAD_ERROR_BUSY_PART && f->part_tries + 1 >= AXIS_MUSIC_SOULSEEK_PART_TRIES) {
		Again last = { take, NULL, 0, FALSE, FALSE, FALSE, TRUE };

		v.fault = "slskd";
		v.what = g_strdup_printf("slskd was too busy for all its discs, %d times", AXIS_MUSIC_SOULSEEK_PART_TRIES);
		return axis_music_soulseek_change(self, again_change, &last, error) && conclude(self, f, &v, error) &&
			close_grab(self, f, error);
	}
	if (sending.failed == AXIS_DOWNLOAD_ERROR_BUSY || sending.failed == AXIS_DOWNLOAD_ERROR_BUSY_PART ||
	    sending.failed == AXIS_DOWNLOAD_ERROR_SETUP || sending.failed == AXIS_DOWNLOAD_ERROR_AUTH) {
		Again again = { take, "setup", 0, FALSE, TRUE, TRUE, FALSE };

		if (sending.failed == AXIS_DOWNLOAD_ERROR_BUSY || sending.failed == AXIS_DOWNLOAD_ERROR_BUSY_PART) {
			/* (Each try of the discs before is one of the day's fetches, which
			 * bounds them.) */
			again.part = sending.failed == AXIS_DOWNLOAD_ERROR_BUSY_PART;
			again.unasked = !again.part;
			again.setup = FALSE;
			if (!logged_in_now(self, take->client_id, cancellable, &again.waits, error))
				return FALSE;
			again.seconds = again.waits != NULL ? BUSY_S : AXIS_MUSIC_SOULSEEK_BUSY_S;
			if (again.waits == NULL)
				again.waits = "busy";
		}
		return axis_music_soulseek_change(self, again_change, &again, error);
	}
	/* (What it was not to go on with was no request.) */
	if (!go.ended && !axis_music_soulseek_change(self, request_change, NULL, error))
		return FALSE;
	if (result == AXIS_ACQUIRE_GRAB_SENT)
		return set_state(self, f, "sent", error);
	/* (Closed or removed meanwhile: settled at the next turn.) */
	if (sending.failed < 0)
		return TRUE;
	v.what = problem != NULL ? g_strndup(problem, strlen(problem) - (g_str_has_suffix(problem, ".") ? 1 : 0)) :
		g_strdup("slskd did not take it");
	switch (sending.failed) {
	case AXIS_DOWNLOAD_ERROR_PEER:
		v.unreached = TRUE;
		if (!count_unreached(self, take->use_id, FALSE, error))
			return FALSE;
		break;
	case AXIS_DOWNLOAD_ERROR_EXISTS:
		v.fault = "no_one";
		break;
	case AXIS_DOWNLOAD_ERROR_NO_CLIENT:
		v.unused = TRUE;
		break;
	/* A request that slskd refuses as such (a 400: it cannot read it, or a file is
	 * named twice or has a name that it takes for a path) is Axis's fault, or a
	 * change of slskd's, and never proven the folder's, which Axis's own checks let
	 * through.  The next folder's would be refused likewise: it counts as what
	 * slskd failed, and the folder is left for the retry days. */
	case AXIS_DOWNLOAD_ERROR_REFUSED:
	case AXIS_DOWNLOAD_ERROR_INVALID:
		refused = TRUE;
		v.fault = "slskd";
		/* (slskd reads a request before it asks anyone.) */
		v.unused = folder->parts->len == 1;
		break;
	default:
		/* (Ended by Axis itself, it is no one's.) */
		if (!go.ended)
			v.fault = "slskd";
		break;
	}
	if (!conclude(self, f, &v, error) || !consequence(self, f->id, &block, &until, &text, error))
		return FALSE;
	if (refused) {
		if (!axis_music_soulseek_now(self, NULL, &until, error))
			return FALSE;
		block = TRUE;
		until += retry_s(self) * SECOND - axis_music_soulseek_ahead(self);
	}
	if (block && !axis_acquire_block_closed(self->acquire, f->album_id, f->grab_id, refused ? "refused" : "failed", text, until,
	        error))
		return FALSE;
	return axis_acquire_retry_after(self->acquire, f->album_id, f->grab_id, &queued, error);
}

/* The turn of @take's fetch, which is counted. */
static gboolean
make(
	AxisMusic     *self,
	Take          *take,
	GCancellable  *cancellable,
	GError       **error
){
	const Fetch *f = take->fetch;
	g_autoptr(AxisMusicSoulseekAlbum) album = NULL;
	g_autoptr(AxisMusicSoulseekFolder) folder = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(f->folder_id);
	const gchar *params[1] = { id };

	if (!axis_db_pool_exec(self->pool, "SELECT " AXIS_MUSIC_SOULSEEK_FOLDER_COLUMNS " FROM music_soulseek_folder f"
	        " WHERE f.id = $1::bigint", 1, params, &row, error) ||
	    !axis_music_soulseek_album_load(self, f->album_id, &album, error))
		return FALSE;
	if (album == NULL)
		return TRUE;
	folder = axis_db_result_get_n_rows(row) > 0 ? axis_music_soulseek_folder_from(row, 0, 0) : NULL;
	if (folder == NULL)
		return drop(self, f, "the answer that it was in cannot be read any more", error);
	if (!folder->whole) {
		g_autofree gchar *why = NULL;
		const gchar *waits = NULL;
		g_auto(GoOn) go = { self, take, FALSE, NULL, 0 };

		switch (list_folder(self, take, album, &folder, cancellable, error)) {
		case STEP_FAILED:
			return FALSE;
		case STEP_OVER:
			return TRUE;
		default:
			break;
		}
		/* Every check of the turn again: the listing took its time. */
		if (!axis_music_soulseek_pause(self, GAP_MS, cancellable, error) ||
		    !logged_in_now(self, take->client_id, cancellable, &waits, error))
			return FALSE;
		if (waits != NULL)
			return wait_again(self, take, waits, error);
		if (!go_on(&go, &why))
			return drop(self, f, why, error);
		take->before_us = go.before_us;
	}
	return send(self, take, folder, cancellable, error);
}

/* ── The part of a turn ─────────────────────────────────────────── */

static gboolean
make_next(
	AxisMusic     *self,
	GCancellable  *cancellable,
	gint64        *next_us,
	GError       **error
){
	g_autoptr(GPtrArray) queued = fetches_load(self, "x.state = 'queued' AND x.ended_at IS NULL", NULL, error);
	Take take;

	if (queued == NULL)
		return FALSE;
	if (queued->len == 0)
		return TRUE;
	memset(&take, 0, sizeof(take));
	take.queued = queued;
	if (!axis_music_soulseek_change(self, take_change, &take, error))
		return FALSE;
	*next_us = take.next_us;
	if (take.fetch == NULL)
		return TRUE;
	/* By a read of slskd's state made now. */
	if (!axis_music_soulseek_look_at(self, take.client_id, cancellable, error))
		return FALSE;
	take.take = TRUE;
	if (!axis_music_soulseek_change(self, take_change, &take, error))
		return FALSE;
	*next_us = take.next_us;
	return take.fetch == NULL || make(self, &take, cancellable, error);
}

gboolean
axis_music_soulseek_fetches(
	AxisMusic     *self,
	GCancellable  *cancellable,
	gint64        *next_us,
	GError       **error
){
	g_autoptr(GPtrArray) left = fetches_load(self, "x.ended_at IS NULL OR (g.closed_at IS NULL AND g.completed_at IS NULL"
		" AND x.grab_id IS NOT NULL)", NULL, error);
	gboolean at_work = FALSE;
	gint64 now = 0;
	guint i;

	*next_us = 0;
	if (left == NULL)
		return FALSE;
	for (i = 0; i < left->len; i++) {
		const Fetch *f = g_ptr_array_index(left, i);
		gboolean ok = TRUE;

		if (!f->open)
			ok = f->ended_us != 0 || settle(self, f, error);
		else if (f->ended_us != 0)
			/* (It ended, and its grab was not told.) */
			ok = close_grab(self, f, error);
		else if (is(f->state, "sending"))
			ok = take_up(self, f, error);
		else if (is(f->state, "sent") && !f->arrived && at_slskd(f) && !is(f->download_state, "sending") &&
		         f->ref != NULL && f->client_id != 0) {
			at_work = TRUE;
			ok = hold_to_limits(self, f, cancellable, error);
		}
		if (!ok)
			return FALSE;
	}
	if (!remove_orphans(self, error) || !drop_queued(self, error) || !make_next(self, cancellable, next_us, error) ||
	    !axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	if (at_work && *next_us == 0)
		*next_us = now + (gint64)AXIS_MUSIC_SOULSEEK_WATCH_S * SECOND;
	return TRUE;
}

/* ── A peer that banned Axis ────────────────────────────────────── */

gboolean
axis_music_soulseek_allow_peer(
	AxisMusic    *self,
	const gchar  *username,
	const gchar  *user,
	gboolean     *allowed,
	GError      **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *at = NULL;
	const gchar *params[3] = { username, NULL, user };
	gint64 now = 0;

	*allowed = FALSE;
	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	params[1] = at = int_text(now);
	if (!axis_db_pool_exec(self->pool, "UPDATE music_soulseek_peer p SET allowed_at = " AT("$2") ", allowed_by = $3,"
	        " rests_until = NULL WHERE p.username = $1 AND " AXIS_MUSIC_SOULSEEK_BANNED " RETURNING username", 3, params,
	        &row, error))
		return FALSE;
	*allowed = axis_db_result_get_n_rows(row) > 0;
	return TRUE;
}
