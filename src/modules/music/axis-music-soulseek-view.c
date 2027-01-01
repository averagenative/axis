/*
 * axis-music-soulseek-view.c - what the pages say of Soulseek's source
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-music-module, stage 8, task 10.15; design.md section 15, "Pages".)
 * Reads only, of the database alone: nothing here asks slskd for anything.
 * User names, folders and words of a ban are strangers' text: they are given as
 * they are, and a page puts them in text nodes.
 */

#include "modules/music/axis-music-soulseek-private.h"

#include <json-glib/json-glib.h>
#include <string.h>

#include "web/axis-web-table.h"

/* What a page lists at most. */
#define MAX_BANS 200
#define MAX_DID  300

/* ── What is used ───────────────────────────────────────────────── */

gboolean
axis_music_soulseek_today(
	AxisMusic               *self,
	AxisMusicSoulseekToday  *today,
	GError                 **error
){
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *at = NULL;
	const gchar *params[1];
	gint64 now = 0;

	memset(today, 0, sizeof(*today));
	if (!axis_music_soulseek_now(self, NULL, &now, error))
		return FALSE;
	params[0] = at = int_text(now);
	/* (As the searches and the fetches are counted before one is made.) */
	if (!axis_db_pool_exec(self->pool, "WITH u AS (SELECT kind, person, at > " AT("$1") " - interval '60 minutes' AS hour,"
	        " at >= date_trunc('day', " AT("$1") ", 'UTC') AS day FROM music_soulseek_use WHERE made"
	        " AND kind IN ('search', 'fetch') AND at < " AT("$1") " + interval '1 day')"
	        " SELECT count(*) FILTER (WHERE kind = 'search' AND hour),"
	        " count(*) FILTER (WHERE kind = 'search' AND hour AND NOT person),"
	        " count(*) FILTER (WHERE kind = 'search' AND day),"
	        " count(*) FILTER (WHERE kind = 'search' AND day AND NOT person),"
	        " count(*) FILTER (WHERE kind = 'fetch' AND day),"
	        " count(*) FILTER (WHERE kind = 'fetch' AND day AND NOT person) FROM u", 1, params, &row, error))
		return FALSE;
	today->hour = row_int(row, 0, 0);
	today->hour_schedule = row_int(row, 0, 1);
	today->day = row_int(row, 0, 2);
	today->day_schedule = row_int(row, 0, 3);
	today->fetches = row_int(row, 0, 4);
	today->fetches_schedule = row_int(row, 0, 5);
	today->per_hour = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_HOUR, 10);
	today->per_day = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_DAY, 100);
	today->per_fetches = axis_music_soulseek_limit(self, AXIS_MUSIC_SETTING_SOULSEEK_FETCHES, 10);
	return TRUE;
}

/* ── Who banned Axis ────────────────────────────────────────────── */

void
axis_music_soulseek_ban_free(AxisMusicSoulseekBan *ban)
{
	if (ban == NULL)
		return;
	g_free(ban->key);
	g_free(ban->user);
	g_free(ban->shown);
	g_free(ban->words);
	g_free(ban);
}

gboolean
axis_music_soulseek_bans(
	AxisMusic    *self,
	const gchar  *key,
	GPtrArray   **bans,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[1] = { key };
	guint i;

	*bans = NULL;
	if (!axis_db_pool_exec(self->pool, "SELECT p.username, p.words, " US("p.banned_at") " FROM music_soulseek_peer p WHERE "
	        AXIS_MUSIC_SOULSEEK_BANNED " AND ($1::text IS NULL OR encode(sha256(convert_to(p.username, 'UTF8')), 'hex') = $1::text) ORDER BY p.banned_at DESC,"
	        " p.username LIMIT " G_STRINGIFY(MAX_BANS), 1, params, &rows, error))
		return FALSE;
	*bans = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_soulseek_ban_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisMusicSoulseekBan *ban = g_new0(AxisMusicSoulseekBan, 1);

		ban->key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, axis_db_result_get_text(rows, i, 0), -1);
		ban->user = g_strdup(axis_db_result_get_text(rows, i, 0));
		/* (What reads slskd's answers lets no such character through: this is
		 * for a row that came otherwise.  The name stands in sentences.) */
		ban->shown = axis_download_text_clean(ban->user, 300);
		if (ban->shown == NULL)
			ban->shown = g_strdup("(a name that cannot be shown)");
		ban->words = axis_db_result_is_null(rows, i, 1) ? NULL : axis_download_text_clean(axis_db_result_get_text(rows, i, 1),
			1000);
		ban->banned_us = row_int(rows, i, 2);
		g_ptr_array_add(*bans, ban);
	}
	return TRUE;
}

/* ── What Axis did ──────────────────────────────────────────────── */

/* The last two names of the peer's folder @folder. */
static gchar *
tail_of(const gchar *folder)
{
	const gchar *at = folder + strlen(folder);
	guint seen = 0;

	while (at > folder) {
		if ((at[-1] == '\\' || at[-1] == '/') && ++seen == 2)
			break;
		at--;
	}
	return g_strdup(at);
}

void
axis_music_soulseek_did_free(AxisMusicSoulseekDid *did)
{
	if (did == NULL)
		return;
	g_free(did->what);
	g_free(did);
}

gboolean
axis_music_soulseek_did(
	AxisMusic   *self,
	gint64       until_us,
	GPtrArray  **did,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *at = int_text(until_us);
	const gchar *params[1] = { at };
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, error);
	gboolean ok;
	guint i;

	*did = NULL;
	if (conn == NULL)
		return FALSE;
	/* (A listing that was read for a fetch was counted in its moment, for its
	 * search.) */
	ok = axis_db_conn_exec(conn, "SELECT u.kind, u.person, " US("u.at") ", a.title_id, s.query, x.username, f.folder"
	        " FROM music_soulseek_use u LEFT JOIN music_album a ON a.id = u.album_id"
	        " LEFT JOIN music_soulseek_search s ON s.id = u.search_id AND u.kind = 'search'"
	        " LEFT JOIN LATERAL (SELECT y.username, y.folder_id FROM music_soulseek_fetch y LEFT JOIN music_soulseek_use v"
	        "  ON v.id = y.use_id WHERE u.kind <> 'search' AND (y.use_id = u.id OR (u.kind = 'listing' AND v.at = u.at"
	        "  AND y.search_id = u.search_id)) ORDER BY y.id DESC LIMIT 1) x ON true"
	        " LEFT JOIN music_soulseek_folder f ON f.id = x.folder_id"
	        " WHERE u.made AND u.at <= " AT("$1") " AND u.at > " AT("$1") " - interval '24 hours'"
	        " ORDER BY u.at DESC, u.id DESC LIMIT " G_STRINGIFY(MAX_DID), 1, params, &rows, error);
	*did = g_ptr_array_new_with_free_func((GDestroyNotify)axis_music_soulseek_did_free);
	for (i = 0; ok && i < axis_db_result_get_n_rows(rows); i++) {
		const gchar *kind = axis_db_result_get_text(rows, i, 0);
		g_autofree gchar *album = NULL;
		g_autofree gchar *tail = axis_db_result_is_null(rows, i, 6) ? NULL : tail_of(axis_db_result_get_text(rows, i, 6));
		/* (Strangers' names, in quotation marks: none reads as words of Axis's.) */
		g_autofree gchar *user = axis_db_result_is_null(rows, i, 5) ? g_strdup("a person who shares it") :
			g_strdup_printf("\"%s\"", axis_db_result_get_text(rows, i, 5));
		AxisMusicSoulseekDid *one;

		if (axis_db_result_is_null(rows, i, 3))
			album = g_strdup("an album that was removed since");
		else
			album = axis_music_label_of(conn, row_int(rows, i, 3), error);
		if (album == NULL) {
			ok = FALSE;
			break;
		}
		one = g_new0(AxisMusicSoulseekDid, 1);
		one->at_us = row_int(rows, i, 2);
		one->person = row_bool(rows, i, 1);
		if (strcmp(kind, "search") == 0)
			one->what = axis_db_result_is_null(rows, i, 4) ? g_strdup_printf("A search for %s", album) :
				g_strdup_printf("A search for %s, in the words \"%s\"", album, axis_db_result_get_text(rows, i, 4));
		else
			one->what = g_strdup_printf("%s of %s%s%s%s for %s", strcmp(kind, "listing") == 0 ? "The list of a folder asked" :
				"The songs of a folder asked", user, tail != NULL ? ", \"" : "", tail != NULL ? tail : "", tail != NULL ? "\"" : "",
				album);
		g_ptr_array_add(*did, one);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		g_clear_pointer(did, g_ptr_array_unref);
	return ok;
}

/* ── An album's part ────────────────────────────────────────────── */

/* What a search that waits waits for, a clause after "Soulseek: ". */
static gchar *
waits_words(
	const AxisMusicSoulseek *source,
	const gchar             *waits,
	gint64                   next_us,
	gint64                   drop_us
){
	g_autofree gchar *next = axis_web_format_time(next_us, "later");
	g_autofree gchar *since = axis_web_format_time(source->lost_us, "a while ago");

	if (strcmp(waits, "account") == 0)
		return g_strdup("waiting: no one has confirmed the Soulseek account that slskd uses");
	if (strcmp(waits, "stopped") == 0)
		return g_strdup("not asked: stopped until an administrator switches it on again");
	if (strcmp(waits, "resting") == 0)
		return g_strdup_printf("not asked: resting until %s after five searches with no answer", next);
	if (strcmp(waits, "failing") == 0)
		return g_strdup_printf("waiting until %s: slskd failed the searches before this one", next);
	if (strcmp(waits, "logged_out") == 0)
		return g_strdup_printf("waiting: slskd is not logged in to Soulseek since %s", since);
	if (strcmp(waits, "no_answer") == 0)
		return g_strdup_printf("waiting: slskd does not answer since %s", since);
	if (strcmp(waits, "quiet") == 0)
		return g_strdup_printf("waiting until %s, 10 minutes after slskd's login came back or a stop was ended", next);
	if (strcmp(waits, "schedule_off") == 0)
		return g_strdup("not asked: only a person's search asks Soulseek, and the schedule's switch is off");
	if (strcmp(waits, "schedule_gap") == 0)
		return g_strdup("waiting for its turn: the schedule asks Soulseek at most once every 12 minutes");
	if (strcmp(waits, "budget_hour") == 0)
		return g_strdup_printf("not asked yet: its budget for the hour is used; it can be asked again at %s", next);
	if (strcmp(waits, "budget_half") == 0)
		return g_strdup_printf("not asked yet: half a day's budget is all there is until %s, because slskd lost its login, "
			"and it is used", next);
	if (strcmp(waits, "budget_day") == 0) {
		g_autofree gchar *drop = axis_web_format_time(drop_us, "");

		return drop_us != 0 && drop_us < next_us ? g_strdup_printf("waiting: the day's budget is used until %s; this search "
			"is dropped at %s, so press Search now again after %s", next, drop, next) :
			g_strdup_printf("waiting: the day's budget is used until %s", next);
	}
	if (strcmp(waits, "busy") == 0)
		return g_strdup("waiting: slskd is busy with other searches");
	if (strcmp(waits, "client") == 0)
		return g_strdup("waiting: slskd refused its API key or cannot take it as it is set up; see its row in Download "
			"clients");
	return g_strdup("waiting for its turn: Axis asks Soulseek for one thing at a time");
}

gchar *
axis_music_soulseek_fetch_waits(
	const gchar *waits,
	gint64       next_us
){
	static const gchar *const words[][2] = {
		{ "busy", "slskd is busy with other requests" },
		{ "failing", "slskd failed the folders before it" },
		{ "logged_out", "slskd is not logged in to Soulseek" },
		{ "no_answer", "slskd does not answer" },
		{ "peer_busy", "another folder of the same person is downloading" },
		{ "quiet", "Axis waits 10 minutes after slskd's login came back or a stop was ended" },
		{ "setup", "slskd refused its API key or cannot take a download as it is set up; see its row in Download clients" },
		{ "two_running", "two other folders are downloading, which is the most at once" },
		{ NULL, "Axis asks Soulseek for one thing at a time" }
	};
	g_autofree gchar *when = NULL;
	guint i;

	for (i = 0; words[i][0] != NULL && g_strcmp0(waits, words[i][0]) != 0; i++)
		;
	if (next_us == 0)
		return g_strdup_printf("%s.", words[i][1]);
	when = axis_web_format_time(next_us, "");
	return g_strdup_printf("%s. Axis tries again at %s.", words[i][1], when);
}

/* What each rule that refuses a folder says of many (axis-music-soulseek-folder.c). */
static const gchar *
refused_words(const gchar *code)
{
	static const gchar *const words[][2] = {
		{ "beside", "with songs beside their discs' folders" },
		{ "discs", "with more discs than Axis asks for, or one disc twice" },
		{ "empty", "with an empty song" },
		{ "format", "in a format that no profile takes" },
		{ "large", "with a song larger than 2 GiB" },
		{ "locked", "locked by the person who shares them" },
		{ "many", "with too many songs" },
		{ "mixed", "with songs of two formats" },
		{ "more_songs", "with more songs than any release of the album" },
		{ "name", "with a name that Axis does not ask for" },
		{ "no_audio", "without a song" },
		{ "no_fit", "whose songs fit no release of the album" },
		{ "part", "without songs that the album lacks" },
		{ "same_name", "with two songs of one name" },
		{ NULL, NULL }
	};
	guint i;

	for (i = 0; words[i][0] != NULL; i++) {
		if (strcmp(code, words[i][0]) == 0)
			return words[i][1];
	}
	return "that Axis does not take for another reason";
}

static gchar *
left_out_words(const gchar *json)
{
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autoptr(GString) text = g_string_new(NULL);
	g_autoptr(GList) codes = NULL;
	JsonObject *object;
	gint64 all = 0;
	GList *l;

	if (json == NULL || !json_parser_load_from_data(parser, json, -1, NULL) ||
	    json_parser_get_root(parser) == NULL || !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(parser)))
		return NULL;
	object = json_node_get_object(json_parser_get_root(parser));
	codes = g_list_sort(json_object_get_members(object), (GCompareFunc)strcmp);
	for (l = codes; l != NULL; l = l->next) {
		gint64 n = json_object_get_int_member_with_default(object, l->data, 0);

		if (n <= 0)
			continue;
		all += n;
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT " %s", text->len > 0 ? "; " : "", n, refused_words(l->data));
	}
	if (all == 0)
		return NULL;
	return g_strdup_printf("Left out of its answer: %" G_GINT64_FORMAT " %s: %s.", all, all == 1 ? "folder" : "folders",
		text->str);
}

gboolean
axis_music_soulseek_says(
	AxisMusic  *self,
	gint64      album_id,
	gchar     **line,
	gboolean   *soon,
	gchar     **left_out,
	GError    **error
){
	g_autoptr(AxisMusicSoulseek) source = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	g_autofree gchar *id = int_text(album_id);
	g_autofree gchar *words = NULL;
	const gchar *params[1] = { id };
	const gchar *state;
	gint64 now = 0;

	*line = NULL;
	*left_out = NULL;
	*soon = FALSE;
	if (self->downloads == NULL)
		return TRUE;
	if (!axis_music_soulseek_get(self, &source, error) || !axis_music_soulseek_now(self, NULL, &now, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT s.state, coalesce(s.waits, ''), " US("s.next_at") ", " US("s.drop_at")
	        ", coalesce(s.responses, 0), (SELECT count(*) FROM music_soulseek_folder f WHERE f.search_id = s.id), s.problem,"
	        " s.refused::text, " US("s.kept_until") ", " US("s.ended_at") ", s.for_list FROM music_soulseek_search s"
	        " WHERE s.album_id = $1::bigint ORDER BY s.id DESC LIMIT 1", 1, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0) {
		const gchar *shut = axis_music_soulseek_closed(source, now);

		/* (Someone who never set it up is told nothing of it.) */
		if (source->on && shut != NULL)
			*line = g_strdup_printf("Soulseek: not asked: %s.", shut);
		return TRUE;
	}
	state = axis_db_result_get_text(row, 0, 0);
	if (strcmp(state, "queued") == 0) {
		const gchar *waits = axis_db_result_get_text(row, 0, 1);
		gint64 next = row_int(row, 0, 2);

		if (!source->on)
			words = g_strdup("not asked: switched off");
		else if (!source->client_on)
			words = g_strdup("not asked: its slskd client is off or gone");
		else
			words = waits_words(source, waits, next, row_int(row, 0, 3));
		*soon = source->on && source->client_on && (waits[0] == '\0' || strcmp(waits, "gap") == 0);
	} else if (strcmp(state, "posting") == 0 || strcmp(state, "open") == 0) {
		words = g_strdup("asked; the answer comes within about a minute");
		*soon = TRUE;
	} else if (strcmp(state, "read") == 0) {
		gint64 people = row_int(row, 0, 4);
		gint64 folders = row_int(row, 0, 5);
		g_autofree gchar *when = axis_web_format_time(row_int(row, 0, 9), "earlier");

		if (people == 0)
			words = g_strdup_printf("nobody answered on %s", when);
		else
			words = g_strdup_printf("%" G_GINT64_FORMAT " %s of the album, from %" G_GINT64_FORMAT " %s who answered on %s%s",
				folders, folders == 1 ? "folder" : "folders", people, people == 1 ? "person" : "people", when,
				row_int(row, 0, 8) > now ? "" : "; that answer is too old to take anything from");
		*left_out = left_out_words(axis_db_result_get_text(row, 0, 7));
	} else if (strcmp(state, "unreadable") == 0) {
		words = g_strdup("its answer was too large, or could not be read");
	} else if (strcmp(state, "dropped") == 0) {
		words = g_strdup_printf("not asked: %s; press Search now to ask", axis_db_result_is_null(row, 0, 6) ?
			"the search was dropped" : axis_db_result_get_text(row, 0, 6));
	} else {
		words = g_strdup_printf("its search has no answer: %s", axis_db_result_is_null(row, 0, 6) ? "slskd lost it" :
			axis_db_result_get_text(row, 0, 6));
	}
	*soon = *soon || (row_int(row, 0, 9) != 0 && row_bool(row, 0, 10));
	*line = g_strdup_printf("Soulseek: %s.", words);
	return TRUE;
}

/* ── What a folder is, in the list of Search by hand ────────────── */

void
axis_music_soulseek_listed_free(AxisMusicSoulseekListed *listed)
{
	if (listed == NULL)
		return;
	g_free(listed->user);
	g_free(listed->folder);
	g_free(listed->tail);
	g_free(listed->files);
	g_free(listed->claims);
	g_free(listed);
}

static AxisMusicSoulseekListed *
listed_of(const AxisMusicSoulseekFolder *folder)
{
	AxisMusicSoulseekListed *listed = g_new0(AxisMusicSoulseekListed, 1);
	g_autofree gchar *stated = NULL;
	g_autofree gchar *queue = NULL;
	g_autofree gchar *speed = g_format_size((guint64)MAX(folder->speed, 0));

	listed->id = folder->id;
	listed->user = g_strdup(folder->user);
	listed->folder = g_strdup(folder->folder);
	listed->tail = tail_of(folder->folder);
	listed->files = folder->rate_size > 0 ? g_strdup_printf("%u %s, about %.0f kbit/s by their sizes", folder->files->len,
		folder->files->len == 1 ? "file" : "files", folder->rate_size) : g_strdup_printf("%u %s", folder->files->len,
		folder->files->len == 1 ? "file" : "files");
	stated = folder->rate_stated > 0 ? g_strdup_printf("%.0f kbit/s, ", folder->rate_stated) : g_strdup("");
	queue = folder->queue_length <= 0 ? g_strdup("nobody waits in its queue") : folder->queue_length == 1 ?
		g_strdup("1 file waits in its queue") : g_strdup_printf("%" G_GINT64_FORMAT " files wait in its queue",
		folder->queue_length);
	listed->claims = g_strdup_printf("The peer says: %s%s, %s, %s a second", stated, folder->free_slot ? "a slot is free" :
		"no slot is free", queue, speed);
	return listed;
}

gboolean
axis_music_soulseek_listed(
	AxisMusic   *self,
	gint64       album_id,
	GHashTable **listed,
	GError     **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *id = int_text(album_id);
	const gchar *params[1] = { id };
	guint i;

	*listed = NULL;
	if (!axis_db_pool_exec(self->pool, "SELECT " AXIS_MUSIC_SOULSEEK_FOLDER_COLUMNS " FROM music_soulseek_folder f"
	        " JOIN music_soulseek_search s ON s.id = f.search_id WHERE s.album_id = $1::bigint ORDER BY f.id", 1, params, &rows,
	        error))
		return FALSE;
	*listed = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL,
		(GDestroyNotify)axis_music_soulseek_listed_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		g_autoptr(AxisMusicSoulseekFolder) folder = axis_music_soulseek_folder_from(rows, i, 0);
		AxisMusicSoulseekListed *one;

		if (folder == NULL)
			continue;
		one = listed_of(folder);
		g_hash_table_replace(*listed, &one->id, one);
	}
	return TRUE;
}

/* ── Switched on ────────────────────────────────────────────────── */

static gboolean
start_change(
	AxisMusic   *self,
	AxisDbConn  *conn,
	gpointer     data,
	GError     **error
){
	(void)self;
	(void)data;
	return axis_music_soulseek_wake(conn, error);
}

gboolean
axis_music_soulseek_start(
	AxisMusic  *self,
	GError    **error
){
	return axis_music_in_transaction(self, start_change, NULL, error);
}
