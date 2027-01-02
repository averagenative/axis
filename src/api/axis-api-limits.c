/*
 * axis-api-limits.c - what an API token may add and search for in 24 hours,
 * and the title searches of a minute
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "api/axis-api-limits.h"

#include "db/axis-db-conn.h"

#define DAY_S     (G_GINT64_CONSTANT(24) * 3600)
#define MINUTE_US (G_GINT64_CONSTANT(60) * G_USEC_PER_SEC)

#define ADDS_LABEL     "Titles one API token may add in 24 hours"
#define SEARCHES_LABEL "Searches one API token may start in 24 hours"

static const AxisSettingInfo settings_table[] = {
	{ AXIS_API_SETTING_ADDS_A_DAY, AXIS_SETTING_INTEGER, ADDS_LABEL,
	  "How many movies, series, books and albums a token with the scope \"Read and add titles\" may add in any 24 "
	  "hours. Beyond it the API refuses to add another until the oldest is 24 hours old. It bounds what a script in a loop, or a "
	  "token in the wrong hands, can fetch to your disks. A title that Axis has already does not count. 0: no title "
	  "can be added through the API.", 0, G_STRINGIFY(AXIS_API_ADDS_A_DAY), 0, AXIS_API_A_DAY_MAX, 0, 0, NULL },
	{ AXIS_API_SETTING_SEARCHES_A_DAY, AXIS_SETTING_INTEGER, SEARCHES_LABEL,
	  "How many searches of your indexers the titles that a token adds may start in any 24 hours: a movie, a book or "
	  "an album starts one, and a series one for each season. Beyond it the API refuses to add what would start "
	  "more. 0: nothing that starts a search can be added through the API.", 0, G_STRINGIFY(AXIS_API_SEARCHES_A_DAY), 0, AXIS_API_A_DAY_MAX,
	  0, 0, NULL },
	{ NULL, 0, NULL, NULL, 0, NULL, 0, 0, 0, 0, NULL }
};

const AxisModuleInfo *
axis_api_get_module(void)
{
	static AxisModuleInfo info;

	if (info.id == NULL) {
		info.id = AXIS_API_MODULE_ID;
		info.name = "API";
		info.description = "The API for agents and scripts: what a token may add in 24 hours. Its tokens are on the page "
			"API access.";
		info.settings = settings_table;
		info.flags = AXIS_MODULE_REQUIRED;
	}
	return &info;
}

static gint64
ceiling(
	AxisSettings *settings,
	const gchar  *key,
	gint64        fallback
){
	return settings != NULL && axis_settings_lookup(settings, key, NULL) != NULL ?
		axis_settings_get_integer(settings, key) : fallback;
}

/* Whether @need more fits under @most, of which @used are used; @wait_s:
 * until the newest counted row that must be 24 hours old for it is.  More
 * than @most itself never fits, and no wait is given for it. */
static gboolean
fits(
	AxisApiRoom  *room,
	AxisApiLimit  limit,
	gint64        need,
	gint64        used,
	gint64        most,
	gint64        wait_s
){
	if (need == 0 || used + need <= most)
		return TRUE;
	room->limit = limit;
	room->most = most;
	room->never = need > most;
	room->wait_s = room->never ? 0 : CLAMP(wait_s, 1, DAY_S);
	return FALSE;
}

gboolean
axis_api_limits_take(
	AxisDbPool    *pool,
	AxisSettings  *settings,
	gint64         token_id,
	gint64         use_id,
	guint          titles,
	guint          searches,
	gboolean       take,
	AxisApiRoom   *room,
	GError       **error
){
	gint64 adds_most = ceiling(settings, AXIS_API_SETTING_ADDS_A_DAY, AXIS_API_ADDS_A_DAY);
	gint64 searches_most = ceiling(settings, AXIS_API_SETTING_SEARCHES_A_DAY, AXIS_API_SEARCHES_A_DAY);
	g_autofree gchar *token = g_strdup_printf("%" G_GINT64_FORMAT, token_id);
	g_autofree gchar *use = g_strdup_printf("%" G_GINT64_FORMAT, use_id);
	g_autofree gchar *titles_text = g_strdup_printf("%u", titles);
	g_autofree gchar *searches_text = g_strdup_printf("%u", searches);
	g_autofree gchar *adds_text = g_strdup_printf("%" G_GINT64_FORMAT, adds_most);
	g_autofree gchar *most_text = g_strdup_printf("%" G_GINT64_FORMAT, searches_most);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { token, use, titles_text, searches_text, adds_text, most_text };
	const gchar *row[] = { use, titles_text, searches_text };
	gint64 used[2] = { 0, 0 };
	gint64 wait[2] = { 0, 0 };
	AxisDbConn *conn;
	gboolean ok;

	g_return_val_if_fail(pool != NULL && room != NULL, FALSE);

	room->limit = AXIS_API_LIMIT_NONE;
	room->most = 0;
	room->never = FALSE;
	room->wait_s = 0;
	conn = axis_db_pool_acquire(pool, error);
	if (conn == NULL)
		return FALSE;
	/* The token's row is locked until the call's own row is written, so that
	 * the next call of the token counts it.  Newest first, the running sums
	 * say how much is left when all from a row on are 24 hours old: the
	 * newest row with which there is still no room is the one to wait for. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT 1 FROM api_token WHERE id = $1::bigint FOR NO KEY UPDATE", 1, params, NULL,
		                  error) &&
		axis_db_conn_exec(conn, "WITH used AS (SELECT started_at, titles_added, searches,"
		                  " sum(titles_added) OVER newest AS titles_run, sum(searches) OVER newest AS searches_run"
		                  " FROM api_token_use WHERE token_id = $1::bigint AND id <> $2::bigint"
		                  " AND started_at > now() - interval '24 hours' AND (titles_added > 0 OR searches > 0)"
		                  " WINDOW newest AS (ORDER BY started_at DESC, id DESC)),"
		                  " due AS (SELECT coalesce(sum(titles_added), 0) AS titles, coalesce(sum(searches), 0) AS searches,"
		                  " max(started_at) FILTER (WHERE titles_added > 0 AND titles_run + $3::bigint > $5::bigint) AS titles_at,"
		                  " max(started_at) FILTER (WHERE searches > 0 AND searches_run + $4::bigint > $6::bigint)"
		                  " AS searches_at FROM used)"
		                  " SELECT titles::bigint, searches::bigint,"
		                  " coalesce(ceil(extract(epoch FROM titles_at + interval '24 hours' - now())), 0)::bigint,"
		                  " coalesce(ceil(extract(epoch FROM searches_at + interval '24 hours' - now())), 0)::bigint"
		                  " FROM due", 6, params, &result, error);
	if (ok) {
		axis_db_result_get_int64(result, 0, 0, &used[0]);
		axis_db_result_get_int64(result, 0, 1, &used[1]);
		axis_db_result_get_int64(result, 0, 2, &wait[0]);
		axis_db_result_get_int64(result, 0, 3, &wait[1]);
		if (fits(room, AXIS_API_LIMIT_ADDS, titles, used[0], adds_most, wait[0]) &&
		    fits(room, AXIS_API_LIMIT_SEARCHES, searches, used[1], searches_most, wait[1]) && take)
			ok = axis_db_conn_exec(conn, "UPDATE api_token_use SET titles_added = $2::integer, searches = $3::integer"
				" WHERE id = $1::bigint", 3, row, NULL, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(pool, conn);
	return ok;
}

gchar *
axis_api_room_message(const AxisApiRoom *room)
{
	const gchar *label = room->limit == AXIS_API_LIMIT_ADDS ? ADDS_LABEL : SEARCHES_LABEL;

	if (room->most == 0)
		return g_strdup_printf("Nothing was added: the setting \"%s\" (Settings, API) is 0.", label);
	if (room->never)
		return g_strdup_printf("Nothing was added: this call alone would start more searches than the setting \"%s\" "
			"(Settings, API) allows, which is %" G_GINT64_FORMAT ". Name fewer seasons.", label, room->most);
	return g_strdup_printf("Nothing was added: this token has reached the setting \"%s\" (Settings, API), which is %"
		G_GINT64_FORMAT ". Call again after the wait given.", label, room->most);
}

/* ── The title searches of a minute ─────────────────────────────── */

typedef struct
{
	gint64 token_id;
	gint64 when;	/* monotonic */
} Search;

/* (At most %AXIS_API_SEARCHES_A_MINUTE of them: no more are counted.) */
struct _AxisApiSearches
{
	GQueue counted;	/* Search *, the oldest first */
};

AxisApiSearches *
axis_api_searches_new(void)
{
	AxisApiSearches *self = g_new0(AxisApiSearches, 1);

	g_queue_init(&self->counted);
	return self;
}

void
axis_api_searches_free(AxisApiSearches *self)
{
	if (self == NULL)
		return;
	g_queue_clear_full(&self->counted, g_free);
	g_free(self);
}

gint64
axis_api_searches_take(
	AxisApiSearches *self,
	gint64           token_id,
	gint64           now,
	gboolean        *all
){
	const Search *oldest;
	const Search *own = NULL;
	Search *search;
	GList *link;
	guint n = 0;
	gint64 own_wait = 0;
	gint64 all_wait = 0;

	while ((oldest = g_queue_peek_head(&self->counted)) != NULL && now - oldest->when >= MINUTE_US)
		g_free(g_queue_pop_head(&self->counted));
	for (link = self->counted.head; link != NULL; link = link->next) {
		const Search *one = link->data;

		if (one->token_id != token_id)
			continue;
		if (own == NULL)
			own = one;
		n++;
	}
	if (n >= AXIS_API_TOKEN_SEARCHES_A_MINUTE)
		own_wait = own->when + MINUTE_US - now;
	if (g_queue_get_length(&self->counted) >= AXIS_API_SEARCHES_A_MINUTE)
		all_wait = oldest->when + MINUTE_US - now;
	*all = all_wait > own_wait;
	if (own_wait > 0 || all_wait > 0)
		return MAX(own_wait, all_wait);
	search = g_new0(Search, 1);
	search->token_id = token_id;
	search->when = now;
	g_queue_push_tail(&self->counted, search);
	return 0;
}

void
axis_api_searches_give_back(
	AxisApiSearches *self,
	gint64           token_id,
	gint64           when
){
	GList *link;

	for (link = self->counted.tail; link != NULL; link = link->prev) {
		const Search *one = link->data;

		if (one->token_id == token_id && one->when == when) {
			g_free(link->data);
			g_queue_delete_link(&self->counted, link);
			return;
		}
	}
}
