/*
 * axis-plugin-provider.c - indexers, download clients and details providers
 * that plugins bring
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Each is a kind of its layer whose functions ask the plugin, with text alone
 * going either way.  What comes back is read as anything from outside is: a
 * row that is not whole is left out and counted, and the layer's own checks
 * come after.
 */

#include "plugin/axis-plugin-provider.h"

#include <string.h>

#include "indexer/axis-indexer-model.h"
#include "plugin/axis-plugin-private.h"

#define ADDRESS "https://plugin.invalid"
#define FETCH   "/axis-plugin/"

typedef struct
{
	gchar                *plugin;
	gchar                *name;
	AxisDownloadProtocol  protocol;
	AxisDownloadKindInfo  download;
	AxisIndexerKindInfo   indexer;
	AxisMetaProviderInfo  meta;
} Provider;

/* How long an operation may take. */
static gint provide_ms = AXIS_PLUGIN_PROVIDE_MS;

void
axis_plugin_providers_set_timeout(guint timeout_ms)
{
	g_atomic_int_set(&provide_ms, timeout_ms != 0 ? (gint)timeout_ms : AXIS_PLUGIN_PROVIDE_MS);
}

static const gchar *
get(
	GHashTable  *row,
	const gchar *field
){
	const gchar *value = g_hash_table_lookup(row, field);

	return value != NULL && *value != '\0' ? value : NULL;
}

/* A number, or @otherwise when there is none or it is not one. */
static gint64
number(
	GHashTable  *row,
	const gchar *field,
	gint64       otherwise
){
	const gchar *text = get(row, field);
	gchar *end = NULL;
	gint64 n;

	if (text == NULL)
		return otherwise;
	n = g_ascii_strtoll(text, &end, 10);
	return *end == '\0' && n >= 0 && n < G_MAXINT64 / 4 ? n : otherwise;
}

static gboolean
ask(
	const Provider      *provider,
	const gchar         *operation,
	const gchar *const  *fields,
	GPtrArray          **rows,
	gchar              **problem,
	gint                *how
){
	g_autoptr(GError) error = NULL;

	if (axis_plugin_provide(provider->plugin, operation, fields, (guint)g_atomic_int_get(&provide_ms), rows, &error))
		return TRUE;
	if (how != NULL)
		*how = error->code;
	*problem = axis_plugin_clean(error->message, 280, FALSE);
	return FALSE;
}

/* ── Download clients ───────────────────────────────────────────── */

static gboolean
download_failed(
	GError      **error,
	const gchar  *problem
){
	g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREACHABLE, problem);
	return FALSE;
}

#define DOWNLOAD_FIELDS "kind", provider->name, "address", axis_download_conn_get_address(conn), "username", \
	axis_download_conn_get_username(conn), "secret", axis_download_conn_get_secret(conn)

/* Pairs ended by NULL, without those whose value is NULL. */
static gchar **
pairs(
	const gchar *name,
	...
) G_GNUC_NULL_TERMINATED;

static gchar **
pairs(
	const gchar *name,
	...
){
	g_autoptr(GPtrArray) list = g_ptr_array_new();
	va_list args;

	va_start(args, name);
	while (name != NULL) {
		const gchar *value = va_arg(args, const gchar *);

		g_ptr_array_add(list, g_strdup(name));
		g_ptr_array_add(list, g_strdup(value != NULL ? value : ""));
		name = va_arg(args, const gchar *);
	}
	va_end(args);
	g_ptr_array_add(list, NULL);
	return (gchar **)g_ptr_array_steal(list, NULL);
}

static gboolean
download_test(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *category,
	AxisDownloadTestResult      *result,
	GError                     **error
){
	const Provider *provider = self->data;
	g_auto(GStrv) fields = pairs(DOWNLOAD_FIELDS, "category", category, NULL);
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;

	if (!ask(provider, "test", (const gchar *const *)fields, &rows, &problem, NULL))
		return download_failed(error, problem);
	result->version = axis_plugin_clean(get(g_ptr_array_index(rows, 0), "version") != NULL ?
		get(g_ptr_array_index(rows, 0), "version") : "1", 60, FALSE);
	result->category_exists = -1;
	return TRUE;
}

static gboolean
download_add(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const AxisDownloadRelease   *release,
	const gchar                 *category,
	AxisDownloadPriority         priority,
	gchar                      **client_ref,
	GError                     **error
){
	const Provider *provider = self->data;
	g_autofree gchar *file = NULL;
	g_auto(GStrv) fields = NULL;
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;
	const gchar *ref;
	gint how = 0;

	if (release->file != NULL) {
		gsize length = 0;
		const guchar *data = g_bytes_get_data(release->file, &length);

		file = g_base64_encode(data, length);
		if (strlen(file) > AXIS_PLUGIN_MAX_FILE)
			return download_failed(error, "the release's file is too large for a plugin");
	}
	fields = pairs(DOWNLOAD_FIELDS, "category", category, "name", release->name, "magnet", release->magnet, "info_hash",
		release->info_hash, "file_name", release->file_name, "file", file, NULL);
	axis_download_conn_set_sent(conn);
	if (!ask(provider, "add", (const gchar *const *)fields, &rows, &problem, &how)) {
		/* One that is not on was not asked, and one that says no did not
		 * take it.  Otherwise whether it was taken is not known: a plugin
		 * that fell silent may have handed it on. */
		if (how == G_IO_ERROR_NOT_FOUND || how == G_IO_ERROR_PERMISSION_DENIED) {
			g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_REFUSED, problem);
			return FALSE;
		}
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN, problem);
		return FALSE;
	}
	ref = get(g_ptr_array_index(rows, 0), "ref");
	if (ref == NULL || strlen(ref) > 200 || strpbrk(ref, "\r\n\t") != NULL) {
		g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNCERTAIN,
			"the plugin did not say what its client calls the download");
		return FALSE;
	}
	*client_ref = g_strdup(ref);
	return TRUE;
}

static gboolean
download_list(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *category,
	GPtrArray                  **items,
	GError                     **error
){
	static const struct
	{
		const gchar           *text;
		AxisDownloadItemState  state;
	} states[] = {
		{ "queued", AXIS_DOWNLOAD_ITEM_QUEUED }, { "downloading", AXIS_DOWNLOAD_ITEM_DOWNLOADING },
		{ "paused", AXIS_DOWNLOAD_ITEM_PAUSED }, { "completed", AXIS_DOWNLOAD_ITEM_COMPLETED },
		{ "failed", AXIS_DOWNLOAD_ITEM_FAILED }
	};
	const Provider *provider = self->data;
	g_auto(GStrv) fields = pairs(DOWNLOAD_FIELDS, "category", category, NULL);
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;
	guint i;
	guint k;

	if (!ask(provider, "list", (const gchar *const *)fields, &rows, &problem, NULL))
		return download_failed(error, problem);
	*items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_download_item_free);
	for (i = 1; i < rows->len; i++) {
		GHashTable *row = g_ptr_array_index(rows, i);
		const gchar *state = get(row, "state");
		AxisDownloadItem *item;

		for (k = 0; k < G_N_ELEMENTS(states) && g_strcmp0(states[k].text, state) != 0; k++)
			;
		if (k == G_N_ELEMENTS(states) || get(row, "ref") == NULL || strlen(get(row, "ref")) > 200) {
			/* A download that is not listed is taken for gone: an answer with
			 * a row Axis cannot read is no answer. */
			g_clear_pointer(items, g_ptr_array_unref);
			g_set_error_literal(error, AXIS_DOWNLOAD_ERROR, AXIS_DOWNLOAD_ERROR_UNREADABLE,
				"the plugin's list has a download without an id or a state");
			return FALSE;
		}
		item = axis_download_item_new();
		item->client_ref = g_strdup(get(row, "ref"));
		item->name = axis_plugin_clean(get(row, "name"), 500, FALSE);
		item->category = g_strdup(get(row, "category") != NULL ? get(row, "category") : category);
		item->state = states[k].state;
		item->size_bytes = number(row, "size", -1);
		item->done_bytes = number(row, "done", -1);
		item->rate_bps = number(row, "rate", -1);
		item->eta_s = number(row, "eta", -1);
		item->path = g_strdup(get(row, "path"));
		if (get(row, "message") != NULL)
			item->message = axis_plugin_clean(get(row, "message"), 280, FALSE);
		if (get(row, "info_hash") != NULL && axis_download_hash_valid(get(row, "info_hash")))
			item->info_hash = g_ascii_strdown(get(row, "info_hash"), -1);
		g_ptr_array_add(*items, item);
	}
	return TRUE;
}

static gboolean
download_remove(
	const AxisDownloadKindInfo  *self,
	AxisDownloadConn            *conn,
	const gchar                 *client_ref,
	gboolean                     delete_data,
	GError                     **error
){
	const Provider *provider = self->data;
	g_auto(GStrv) fields = pairs(DOWNLOAD_FIELDS, "ref", client_ref, "delete_data", delete_data ? "true" : "false", NULL);
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;

	return ask(provider, "remove", (const gchar *const *)fields, &rows, &problem, NULL) || download_failed(error, problem);
}

/* ── Indexers ───────────────────────────────────────────────────── */

static gboolean
indexer_failed(
	GError      **error,
	const gchar  *problem
){
	g_set_error_literal(error, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_UNREACHABLE, problem);
	return FALSE;
}

static gboolean
indexer_test(
	const AxisIndexerKindInfo  *self,
	AxisIndexerConn            *conn,
	gchar                     **version,
	GError                    **error
){
	const Provider *provider = self->data;
	g_auto(GStrv) fields = pairs("kind", provider->name, NULL);
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;

	if (!ask(provider, "test", (const gchar *const *)fields, &rows, &problem, NULL))
		return indexer_failed(error, problem);
	if (version != NULL)
		*version = axis_plugin_clean(get(g_ptr_array_index(rows, 0), "version") != NULL ?
			get(g_ptr_array_index(rows, 0), "version") : "1", 60, FALSE);
	return TRUE;
}

/* A source of one indexer: itself. */
static gboolean
indexer_indexers(
	const AxisIndexerKindInfo  *self,
	AxisIndexerConn            *conn,
	GPtrArray                 **indexers,
	GError                    **error
){
	const Provider *provider = self->data;
	AxisIndexerInfo *info = axis_indexer_info_new();

	info->id = 1;
	info->name = g_strdup(self->label);
	info->protocol = provider->protocol;
	info->enabled = TRUE;
	*indexers = g_ptr_array_new_with_free_func((GDestroyNotify)axis_indexer_info_free);
	g_ptr_array_add(*indexers, info);
	return TRUE;
}

static gboolean
indexer_search(
	const AxisIndexerKindInfo  *self,
	AxisIndexerConn            *conn,
	const AxisIndexerRequest   *request,
	AxisIndexerOutcome         *outcome,
	GError                    **error
){
	const Provider *provider = self->data;
	g_autofree gchar *year = g_strdup_printf("%d", request->year);
	g_autofree gchar *season = request->season >= 0 ? g_strdup_printf("%d", request->season) : NULL;
	g_autofree gchar *episode = request->episode >= 0 ? g_strdup_printf("%d", request->episode) : NULL;
	g_autofree gchar *tmdb = g_strdup_printf("%" G_GINT64_FORMAT, request->tmdb_id);
	g_autofree gchar *tvdb = g_strdup_printf("%" G_GINT64_FORMAT, request->tvdb_id);
	g_auto(GStrv) fields = pairs("kind", provider->name, "query_kind", request->kind == AXIS_INDEXER_QUERY_FILM ? "movie" :
		request->kind == AXIS_INDEXER_QUERY_EPISODE ? "episode" : request->kind == AXIS_INDEXER_QUERY_SEASON ? "season" :
		"text", "query", request->title, "year", year, "imdb_id", request->imdb_id, "tmdb_id", tmdb, "tvdb_id", tvdb, "season",
		season, "episode", episode, NULL);
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;
	guint i;

	if (!ask(provider, "search", (const gchar *const *)fields, &rows, &problem, NULL))
		return indexer_failed(error, problem);
	outcome->mode = AXIS_INDEXER_BY_TEXT;
	outcome->items = g_ptr_array_new_with_free_func((GDestroyNotify)axis_indexer_found_free);
	for (i = 1; i < rows->len && outcome->items->len < AXIS_INDEXER_MAX_RESULTS; i++) {
		GHashTable *row = g_ptr_array_index(rows, i);
		const gchar *magnet = get(row, "link");
		const gchar *id = get(row, "id");
		g_autofree gchar *hash = NULL;
		g_autofree gchar *name = axis_plugin_clean(get(row, "name"), 500, FALSE);
		AxisIndexerFound *found;

		/* A magnet link, or an id to fetch a file by; and never an address. */
		if (*name == '\0' || (magnet == NULL && (id == NULL || strlen(id) > 500)) ||
		    (magnet != NULL && (provider->protocol != AXIS_DOWNLOAD_TORRENT ||
		     !axis_download_magnet_parse(magnet, &hash, NULL)))) {
			outcome->n_unusable++;
			continue;
		}
		found = g_new0(AxisIndexerFound, 1);
		found->release = axis_indexer_release_new();
		found->release->name = g_steal_pointer(&name);
		found->release->protocol = provider->protocol;
		found->release->size_bytes = number(row, "size", -1);
		found->release->indexer_id = 1;
		found->release->indexer_name = g_strdup(self->label);
		found->release->published_us = MIN(number(row, "published", 0), G_GINT64_CONSTANT(4102444800)) * G_USEC_PER_SEC;
		found->release->seeders = (gint)MIN(number(row, "seeders", -1), G_MAXINT);
		found->release->leechers = (gint)MIN(number(row, "leechers", -1), G_MAXINT);
		found->release->info_hash = g_steal_pointer(&hash);
		found->release->has_magnet = magnet != NULL;
		if (magnet != NULL) {
			found->magnet = g_strdup(magnet);
		} else {
			g_autoptr(GString) path = g_string_new(axis_indexer_conn_get_base_path(conn));
			const gchar *p;

			g_string_append(path, FETCH);
			for (p = id; *p != '\0'; p++)
				g_string_append_printf(path, "%02x", (guint)(guchar)*p);
			found->fetch_path = g_string_free(g_steal_pointer(&path), FALSE);
		}
		g_ptr_array_add(outcome->items, found);
	}
	outcome->n_listed = rows->len - 1;
	return TRUE;
}

static gboolean
indexer_fetch(
	const AxisIndexerKindInfo      *self,
	AxisIndexerConn                *conn,
	const AxisIndexerFetchRequest  *request,
	AxisIndexerFetched             *fetched,
	GError                        **error
){
	const Provider *provider = self->data;
	g_autoptr(GString) id = g_string_new(NULL);
	g_auto(GStrv) fields = NULL;
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *hash = NULL;
	g_autofree guchar *file = NULL;
	const gchar *magnet = request->magnet;
	const gchar *p;
	gsize length = 0;

	fetched->protocol = provider->protocol;
	if (magnet == NULL && request->fetch_path != NULL && (p = strstr(request->fetch_path, FETCH)) != NULL) {
		for (p += strlen(FETCH); g_ascii_isxdigit(p[0]) && g_ascii_isxdigit(p[1]); p += 2)
			g_string_append_c(id, (gchar)(g_ascii_xdigit_value(p[0]) * 16 + g_ascii_xdigit_value(p[1])));
		fields = pairs("kind", provider->name, "id", id->str, "name", request->name, NULL);
		if (!ask(provider, "fetch", (const gchar *const *)fields, &rows, &problem, NULL))
			return indexer_failed(error, problem);
		magnet = get(g_ptr_array_index(rows, 0), "link");
		if (get(g_ptr_array_index(rows, 0), "file") != NULL)
			file = g_base64_decode(get(g_ptr_array_index(rows, 0), "file"), &length);
	}
	if (file != NULL && length > 0 && length <= 32 * 1024 * 1024) {
		gboolean torrent = length > 10 && file[0] == 'd' && memchr(file, ':', MIN(length, 20)) != NULL;
		gboolean nzb = g_strstr_len((const gchar *)file, (gssize)MIN(length, 4096), "<nzb") != NULL;

		/* By its bytes, whatever the plugin says. */
		if (provider->protocol == AXIS_DOWNLOAD_TORRENT ? !torrent : !nzb) {
			g_set_error_literal(error, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_REFUSED,
				"what the plugin gave is neither a torrent nor an NZB file of its kind");
			return FALSE;
		}
		fetched->file = g_bytes_new(file, length);
		fetched->file_name = g_strdup(torrent ? "release.torrent" : "release.nzb");
		fetched->info_hash = g_strdup(request->info_hash);
		return TRUE;
	}
	if (magnet == NULL || provider->protocol != AXIS_DOWNLOAD_TORRENT || !axis_download_magnet_parse(magnet, &hash, NULL) ||
	    (request->info_hash != NULL && g_ascii_strcasecmp(request->info_hash, hash) != 0)) {
		g_set_error_literal(error, AXIS_INDEXER_ERROR, AXIS_INDEXER_ERROR_REFUSED,
			"the plugin gave no file and no link that can be used");
		return FALSE;
	}
	fetched->magnet = g_strdup(magnet);
	fetched->info_hash = g_steal_pointer(&hash);
	return TRUE;
}

/* ── Details providers ──────────────────────────────────────────── */

static gboolean
meta_failed(
	GError      **error,
	const gchar  *problem
){
	g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_UNAVAILABLE, problem);
	return FALSE;
}

/* What is not a title Axis can keep is left out by the layer's own check. */
static AxisMetaTitle *
read_title(
	const Provider *provider,
	GHashTable     *row,
	AxisMetaKind    kind,
	gboolean        detail
){
	g_autoptr(AxisMetaTitle) title = NULL;

	if (get(row, "id") == NULL || get(row, "title") == NULL)
		return NULL;
	title = axis_meta_title_new(kind);
	title->provider = g_strdup(provider->name);
	title->provider_id = g_strdup(get(row, "id"));
	(void)axis_meta_title_add_id(title, provider->name, get(row, "id"));
	title->title = axis_meta_clean_text(get(row, "title"), AXIS_META_TITLE_MAX_CHARS);
	title->original_title = axis_meta_clean_text(get(row, "original_title"), AXIS_META_TITLE_MAX_CHARS);
	title->year = (gint)MIN(number(row, "year", 0), 9999);
	title->overview = axis_meta_clean_text(get(row, "overview"), AXIS_META_OVERVIEW_MAX_CHARS);
	title->runtime = (gint)MIN(number(row, "runtime", 0), 10000);
	title->release_date = kind == AXIS_META_KIND_FILM ? g_strdup(get(row, "date")) : NULL;
	title->first_air_date = kind == AXIS_META_KIND_SERIES ? g_strdup(get(row, "date")) : NULL;
	title->detail = detail;
	if (!axis_meta_title_check(title, provider->name, NULL)) {
		return NULL;
	}
	return g_steal_pointer(&title);
}

static const gchar *
kind_text(AxisMetaKind kind)
{
	return kind == AXIS_META_KIND_SERIES ? "series" : "movie";
}

static gboolean
meta_titles(
	const AxisMetaProviderInfo  *self,
	const gchar                 *operation,
	gchar                      **fields,
	AxisMetaKind                 kind,
	GPtrArray                  **results,
	GError                     **error
){
	const Provider *provider = self->data;
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;
	guint i;

	if (!ask(provider, operation, (const gchar *const *)fields, &rows, &problem, NULL))
		return meta_failed(error, problem);
	*results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	for (i = 1; i < rows->len && (*results)->len < AXIS_META_MAX_RESULTS; i++) {
		AxisMetaTitle *title = read_title(provider, g_ptr_array_index(rows, i), kind, FALSE);

		if (title != NULL)
			g_ptr_array_add(*results, title);
	}
	return TRUE;
}

static gboolean
meta_search(
	const AxisMetaProviderInfo  *self,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *text,
	gint                         year,
	guint                        page,
	GPtrArray                  **results,
	GError                     **error
){
	g_autofree gchar *year_text = g_strdup_printf("%d", year);
	g_autofree gchar *page_text = g_strdup_printf("%u", page);
	g_auto(GStrv) fields = pairs("kind", ((const Provider *)self->data)->name, "title_kind", kind_text(kind), "query", text,
		"year", year_text, "page", page_text, NULL);

	return meta_titles(self, "search", fields, kind, results, error);
}

static gboolean
meta_find(
	const AxisMetaProviderInfo  *self,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *scheme,
	const gchar                 *value,
	GPtrArray                  **results,
	GError                     **error
){
	g_auto(GStrv) fields = pairs("kind", ((const Provider *)self->data)->name, "title_kind", kind_text(kind), "scheme", scheme,
		"value", value, NULL);

	return meta_titles(self, "find", fields, kind, results, error);
}

static gboolean
meta_title(
	const AxisMetaProviderInfo  *self,
	AxisMetaFetch               *fetch,
	AxisMetaKind                 kind,
	const gchar                 *id,
	AxisMetaTitle              **title,
	GError                     **error
){
	const Provider *provider = self->data;
	g_auto(GStrv) fields = pairs("kind", provider->name, "title_kind", kind_text(kind), "id", id, NULL);
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;

	if (!ask(provider, "title", (const gchar *const *)fields, &rows, &problem, NULL))
		return meta_failed(error, problem);
	*title = read_title(provider, g_ptr_array_index(rows, 0), kind, TRUE);
	if (*title != NULL)
		return TRUE;
	g_set_error_literal(error, AXIS_META_ERROR, AXIS_META_ERROR_UNREADABLE, "the plugin gave no title that can be kept");
	return FALSE;
}

static gboolean
meta_season(
	const AxisMetaProviderInfo  *self,
	AxisMetaFetch               *fetch,
	const gchar                 *series_id,
	gint                         season_number,
	AxisMetaSeason             **season,
	GError                     **error
){
	const Provider *provider = self->data;
	g_autofree gchar *text = g_strdup_printf("%d", season_number);
	g_auto(GStrv) fields = pairs("kind", provider->name, "id", series_id, "season", text, NULL);
	g_autoptr(GPtrArray) rows = NULL;
	g_autofree gchar *problem = NULL;
	guint i;

	if (!ask(provider, "season", (const gchar *const *)fields, &rows, &problem, NULL))
		return meta_failed(error, problem);
	*season = axis_meta_season_new(season_number);
	if ((*season)->episodes == NULL)
		(*season)->episodes = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_episode_free);
	for (i = 1; i < rows->len; i++) {
		GHashTable *row = g_ptr_array_index(rows, i);
		gint64 n = number(row, "episode", -1);
		AxisMetaEpisode *episode;

		if (n < 0 || n > 100000)
			continue;
		episode = axis_meta_episode_new();
		episode->season_number = season_number;
		episode->number = (gint)n;
		episode->name = axis_meta_clean_text(get(row, "name"), AXIS_META_TITLE_MAX_CHARS);
		episode->air_date = g_strdup(get(row, "date"));
		episode->runtime = (gint)MIN(number(row, "runtime", 0), 10000);
		g_ptr_array_add((*season)->episodes, episode);
	}
	(*season)->episode_count = (gint)(*season)->episodes->len;
	return TRUE;
}

static gchar *
meta_image(
	const AxisMetaProviderInfo *self,
	const gchar                *ref,
	AxisMetaArtSize             size
){
	return NULL;
}

/* ── Taking them ────────────────────────────────────────────────── */

typedef struct
{
	void     (*download)(const AxisDownloadKindInfo *info, gpointer data);
	void     (*indexer)(const AxisIndexerKindInfo *info, gpointer data);
	void     (*meta)(const AxisMetaProviderInfo *info, gpointer data);
	gpointer   data;
} Takers;

static void
take(
	const gchar              *id,
	const AxisPluginProvider *from,
	gpointer                  data
){
	static GPtrArray *all; /* for as long as the process */
	const Takers *takers = data;
	Provider *provider = g_new0(Provider, 1);

	if (all == NULL)
		all = g_ptr_array_new();
	g_ptr_array_add(all, provider);
	provider->plugin = g_strdup(id);
	provider->name = g_strdup(from->name);
	provider->protocol = g_strcmp0(from->protocol, "usenet") == 0 ? AXIS_DOWNLOAD_USENET : AXIS_DOWNLOAD_TORRENT;
	if (strcmp(from->type, "download-client") == 0) {
		AxisDownloadKindInfo *info = &provider->download;

		info->name = provider->name;
		info->label = from->label;
		info->protocol = provider->protocol;
		info->secret_label = from->secret_label != NULL ? from->secret_label : "Password";
		info->category_label = "Category";
		info->address_help = from->address_help;
		info->username_label = "Username";
		info->test = download_test;
		info->add = download_add;
		info->list = download_list;
		info->remove = download_remove;
		info->data = provider;
		takers->download(info, takers->data);
	} else if (strcmp(from->type, "indexer") == 0) {
		AxisIndexerKindInfo *info = &provider->indexer;

		info->name = provider->name;
		info->label = from->label;
		info->secret_label = from->secret_label != NULL ? from->secret_label : "Key";
		info->address_help = from->address_help;
		info->key_header = "X-Axis-Plugin-Key";
		info->test = indexer_test;
		info->indexers = indexer_indexers;
		info->search = indexer_search;
		info->fetch = indexer_fetch;
		info->data = provider;
		takers->indexer(info, takers->data);
	} else {
		AxisMetaProviderInfo *info = &provider->meta;

		info->name = provider->name;
		info->label = from->label;
		info->kinds = AXIS_META_KIND_BIT(AXIS_META_KIND_FILM) | AXIS_META_KIND_BIT(AXIS_META_KIND_SERIES);
		info->attribution = from->label;
		/* Never asked: the plugin sends what it sends itself. */
		info->api_origin = ADDRESS;
		info->image_origin = ADDRESS;
		info->default_rate = 5.0;
		info->burst = 5;
		info->search = meta_search;
		info->title = meta_title;
		info->season = meta_season;
		info->find_by_external = meta_find;
		info->image_path = meta_image;
		info->secondary = TRUE;
		info->data = provider;
		takers->meta(info, takers->data);
	}
}

void
axis_plugin_providers_add(
	AxisPluginManager  *manager,
	void              (*add_download)(const AxisDownloadKindInfo *info, gpointer data),
	void              (*add_indexer)(const AxisIndexerKindInfo *info, gpointer data),
	void              (*add_meta)(const AxisMetaProviderInfo *info, gpointer data),
	gpointer            data
){
	Takers takers;

	takers.download = add_download;
	takers.indexer = add_indexer;
	takers.meta = add_meta;
	takers.data = data;
	axis_plugin_manager_each_provider(manager, take, &takers);
}
