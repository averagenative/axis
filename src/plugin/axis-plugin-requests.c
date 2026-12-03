/*
 * axis-plugin-requests.c - what a plugin may ask Axis to do (host->request())
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "plugin/axis-plugin-requests.h"

#include <string.h>

/* Whether @sql finds the title @id due for a search. */
static gboolean
search_due(
	AxisPluginRequests *to,
	const gchar        *sql,
	gint64              id
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT, id);
	const gchar *params[1] = { text };

	return axis_db_pool_exec(to->pool, sql, 1, params, &rows, NULL) && axis_db_result_get_n_rows(rows) > 0;
}

gboolean
axis_plugin_requests_ask(
	const gchar *what,
	const gchar *subject,
	gpointer     data
){
	AxisPluginRequests *to = data;
	g_autoptr(GMutexLocker) locker = NULL;
	gint64 id;

	if (to == NULL || what == NULL || subject == NULL)
		return FALSE;
	locker = g_mutex_locker_new(&to->lock);
	if (to->pool == NULL)
		return FALSE;
	if (strcmp(what, "scan") == 0) {
		g_autoptr(AxisDbResult) rows = NULL;
		const gchar *params[1];

		params[0] = subject;
		return to->library != NULL &&
			axis_db_pool_exec(to->pool, "SELECT id FROM library_root WHERE name = $1", 1, params, &rows, NULL) &&
			axis_db_result_get_n_rows(rows) == 1 && axis_db_result_get_int64(rows, 0, 0, &id) &&
			axis_library_request_scan(to->library, id, NULL, NULL);
	}
	if (strcmp(what, "search") != 0)
		return FALSE;
	if (g_str_has_prefix(subject, "movie:"))
		return (id = g_ascii_strtoll(subject + 6, NULL, 10)) > 0 && to->movies != NULL &&
			search_due(to, "SELECT 1 FROM movie WHERE id = $1::bigint AND monitored AND (next_search_at IS NULL OR"
				" next_search_at <= now())", id) &&
			axis_movies_request_search(to->movies, id, "scheduled", NULL, NULL, NULL);
	if (g_str_has_prefix(subject, "series:"))
		return (id = g_ascii_strtoll(subject + 7, NULL, 10)) > 0 && to->tv != NULL &&
			search_due(to, "SELECT 1 FROM series_episode WHERE series_id = $1::bigint AND monitored AND"
				" (next_search_at IS NULL OR next_search_at <= now()) LIMIT 1", id) &&
			axis_tv_request_search(to->tv, id, AXIS_TV_SCOPE_SERIES, 0, "scheduled", NULL, NULL, NULL);
	return FALSE;
}

void
axis_plugin_requests_end(AxisPluginRequests *to)
{
	g_mutex_lock(&to->lock);
	to->library = NULL;
	to->movies = NULL;
	to->tv = NULL;
	g_mutex_unlock(&to->lock);
}
