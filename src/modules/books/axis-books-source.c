/*
 * axis-books-source.c - the direct sources of Books: the installed
 * definitions, their switch and limits, asking them, and a book's search
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-books-source.h for what this keeps to.  The built-in download
 * client that fetches a file is axis-books-source-fetch.c.
 */

#include "modules/books/axis-books-source-private.h"
#include "modules/books/axis-books-calibre.h"
#include "modules/books/axis-books-irc.h"
#include "modules/books/axis-books-irc-words.h"

#include <json-glib/json-glib.h>
#include <string.h>

#include "core/axis-outbound.h"
#include "indexer/axis-indexer-shipped.h"

/* A time column as microseconds since 1970; "infinity" (until a person
 * acts) and none as 0. */
#define US(column) \
	"CASE WHEN isfinite(" column ") THEN (extract(epoch FROM " column ") * 1000000)::bigint ELSE 0 END"

/* The start of this UTC day. */
#define TODAY "(date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC')"

static gchar *
int_text(gint64 value)
{
	return g_strdup_printf("%" G_GINT64_FORMAT, value);
}

static gint64
row_int(
	AxisDbResult *result,
	guint         row,
	guint         column,
	gint64        fallback
){
	gint64 value = fallback;

	if (axis_db_result_get_text(result, row, column) == NULL)
		return fallback;
	(void)axis_db_result_get_int64(result, row, column, &value);
	return value;
}

static gboolean
fail(
	GError         **error,
	AxisBooksError   code,
	const gchar     *format,
	...
) G_GNUC_PRINTF(3, 4);

static gboolean
fail(
	GError         **error,
	AxisBooksError   code,
	const gchar     *format,
	...
){
	g_autofree gchar *text = NULL;
	va_list args;

	va_start(args, format);
	text = g_strdup_vprintf(format, args);
	va_end(args);
	g_set_error_literal(error, AXIS_BOOKS_ERROR, code, text);
	return FALSE;
}

/* A moment within the hour, to the second. */
static gchar *
moment_text(gint64 us)
{
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(us / G_USEC_PER_SEC);

	return when != NULL ? g_date_time_format(when, "%Y-%m-%d %H:%M:%S UTC") : g_strdup("an unknown time");
}

gchar *
axis_books_source_when_text(gint64 us)
{
	g_autoptr(GDateTime) when = g_date_time_new_from_unix_utc(us / G_USEC_PER_SEC);

	return when != NULL ? g_date_time_format(when, "%Y-%m-%d %H:%M UTC") : g_strdup("an unknown time");
}

/* ── Making and stopping ────────────────────────────────────────── */

AxisBooksSources *
axis_books_sources_new(
	AxisBooks     *books,
	AxisDownloads *downloads
){
	AxisBooksSources *self = g_new0(AxisBooksSources, 1);
	g_autoptr(GError) error = NULL;

	g_mutex_init(&self->lock);
	self->stopping = g_cancellable_new();
	self->irc = axis_books_irc_memory_new();
	if (downloads == NULL)
		return self;
	self->downloads = axis_downloads_ref(downloads);
	axis_books_source_kind_fill(&self->kind, books);
	self->registered = axis_downloads_add_kind(downloads, &self->kind, &error);
	if (!self->registered)
		g_warning("books: the built-in client of the direct sources could not be made: %s", error->message);
	return self;
}

void
axis_books_sources_free(AxisBooksSources *self)
{
	if (self == NULL)
		return;
	/* (The downloads layer may outlive the module, in a test.) */
	if (self->registered)
		axis_downloads_drop_kind(self->downloads, &self->kind);
	g_clear_pointer(&self->downloads, axis_downloads_unref);
	g_object_unref(self->stopping);
	axis_books_irc_memory_free(self->irc);
	g_mutex_clear(&self->lock);
	g_free(self);
}

void
axis_books_sources_stop(AxisBooks *books)
{
	g_mutex_lock(&books->sources->lock);
	g_cancellable_cancel(books->sources->stopping);
	g_mutex_unlock(&books->sources->lock);
}

void
axis_books_sources_started(AxisBooks *books)
{
	g_mutex_lock(&books->sources->lock);
	if (g_cancellable_is_cancelled(books->sources->stopping)) {
		g_object_unref(books->sources->stopping);
		books->sources->stopping = g_cancellable_new();
	}
	g_mutex_unlock(&books->sources->lock);
}

void
axis_books_sources_set_tuning(
	AxisBooks                    *books,
	const AxisBooksSourceTuning  *tuning
){
	g_mutex_lock(&books->sources->lock);
	books->sources->tuning = *tuning;
	g_mutex_unlock(&books->sources->lock);
}

static void
on_cancelled(
	GCancellable *cancellable,
	gpointer      user_data
){
	g_cancellable_cancel(user_data);
}

void
axis_books_source_link(
	AxisBooks            *books,
	GCancellable         *cancellable,
	AxisBooksSourceLink  *link
){
	memset(link, 0, sizeof(*link));
	link->both = g_cancellable_new();
	link->one = cancellable != NULL ? g_object_ref(cancellable) : NULL;
	g_mutex_lock(&books->sources->lock);
	link->stopping = g_object_ref(books->sources->stopping);
	g_mutex_unlock(&books->sources->lock);
	link->one_handler = link->one != NULL ? g_cancellable_connect(link->one, G_CALLBACK(on_cancelled), link->both, NULL) :
		0;
	link->stop_handler = g_cancellable_connect(link->stopping, G_CALLBACK(on_cancelled), link->both, NULL);
}

void
axis_books_source_unlink(AxisBooksSourceLink *link)
{
	if (link->one != NULL)
		g_cancellable_disconnect(link->one, link->one_handler);
	g_cancellable_disconnect(link->stopping, link->stop_handler);
	g_clear_object(&link->one);
	g_clear_object(&link->stopping);
	g_clear_object(&link->both);
}

gboolean
axis_books_source_sleep(
	GCancellable *cancellable,
	gint64        ms
){
	gint64 end = g_get_monotonic_time() + ms * 1000;

	while (!g_cancellable_is_cancelled(cancellable)) {
		gint64 left = end - g_get_monotonic_time();

		if (left <= 0)
			return TRUE;
		g_usleep((gulong)MIN(left, 100000));
	}
	return FALSE;
}

/* ── Reading a source ───────────────────────────────────────────── */

void
axis_books_source_free(AxisBooksSource *source)
{
	if (source == NULL)
		return;
	g_free(source->definition_id);
	g_free(source->name);
	axis_def_source_free(source->def);
	g_free(source->problem);
	g_free(source->enabled_by);
	g_free(source->host);
	if (source->key != NULL)
		memset(source->key, 0, strlen(source->key));
	g_free(source->key);
	g_free(source->contact);
	g_free(source->last_rest);
	g_free(source->rest_reason);
	g_free(source->refusal);
	g_free(source->installed_by);
	g_free(source->nickname);
	g_free(source);
}

/* The limit in force: the definition's, or a lower one that was set. */
static guint
limit_of(
	guint  own,
	gint64 set
){
	return set >= 0 && set < (gint64)own ? (guint)set : own;
}

/* axis_books_source_load(), which waits for the database no longer than
 * @deadline_ms when that is not 0 (@param is then %NULL). */
static gboolean
source_load(
	AxisBooks    *books,
	const gchar  *where,
	const gchar  *param,
	guint         deadline_ms,
	GPtrArray   **sources,
	GError      **error
){
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *sql = g_strconcat("SELECT s.id, s.definition_id, s.name, s.version, s.definition, s.enabled,"
		" s.enabled_by, " US("s.enabled_at") ", s.host, s.secret, s.searches_minute, s.searches_day, s.fetches_minute,"
		" s.fetches_day, s.wait_s, s.quota_left, s.quota_day, " US("s.quota_read_at") ","
		" CASE WHEN s.rest_until > now() THEN s.rest_reason END, " US("s.rest_until") ", s.refusal, "
		US("s.refused_at") ", s.installed_by, " US("s.installed_at") ", " US(TODAY " + interval '1 day'") ", " US("now()") ","
		/* (A use dated in the future was written while the clock was ahead: it
		 * holds nothing.  But of IRC one that is dated less than a day ahead
		 * counts, as it does before a message.) */
		" (SELECT count(*) FROM book_source_use u WHERE u.source_id = s.id AND u.kind = 'search' AND u.used_at >= " TODAY
		"  AND (u.used_at <= now() OR (s.kind = 'irc' AND u.used_at < " AXIS_BOOKS_IRC_USED_BEFORE "))),"
		" (SELECT count(*) FROM book_source_use u WHERE u.source_id = s.id AND u.kind = 'fetch' AND u.used_at >= " TODAY
		"  AND (u.used_at <= now() OR (s.kind = 'irc' AND u.used_at < " AXIS_BOOKS_IRC_USED_BEFORE "))), s.revision, s.rest_reason, (SELECT count(*) FROM book_source_fetch f"
		"  WHERE f.source_id = s.id AND f.state IN ('queued', 'fetching')), s.kind = 'irc', i.nickname"
		" FROM book_source s LEFT JOIN book_irc i ON i.source_id = s.id WHERE ", where,
		/* (IRC last: of two releases that are equal in everything, one of an
		 * HTTPS source is taken, and no message is sent.) */
		" ORDER BY s.kind = 'irc', lower(s.name), s.id", NULL);
	const gchar *params[1];
	guint i;

	*sources = NULL;
	params[0] = param;
	if (deadline_ms > 0 ? !axis_db_pool_query_bounded(books->pool, sql, deadline_ms, &rows, error) :
	    !axis_db_pool_exec(books->pool, sql, param != NULL ? 1 : 0, param != NULL ? params : NULL, &rows, error))
		return FALSE;
	*sources = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_source_free);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisBooksSource *source = g_new0(AxisBooksSource, 1);
		const gchar *text = axis_db_result_get_text(rows, i, 4);

		source->id = row_int(rows, i, 0, 0);
		source->definition_id = g_strdup(axis_db_result_get_text(rows, i, 1));
		source->name = g_strdup(axis_db_result_get_text(rows, i, 2));
		source->version = (gint)row_int(rows, i, 3, 0);
		axis_db_result_get_boolean(rows, i, 31, &source->irc);
		source->nickname = g_strdup(axis_db_result_get_text(rows, i, 32));
		/* (IRC is built into Axis, and has no definition.) */
		if (!source->irc)
			source->def = axis_def_source_load(text, strlen(text), &source->problem);
		if (source->def != NULL)
			source->problem = axis_def_problem(source->def->def);
		axis_db_result_get_boolean(rows, i, 5, &source->enabled);
		source->enabled_by = g_strdup(axis_db_result_get_text(rows, i, 6));
		source->enabled_us = row_int(rows, i, 7, 0);
		source->host = g_strdup(axis_db_result_get_text(rows, i, 8));
		source->key = g_strdup(axis_db_result_get_text(rows, i, 9));
		if (source->def != NULL && axis_def_source_tells_contact(source->def, NULL))
			source->contact = axis_books_contact(books);
		if (source->def != NULL) {
			source->searches_minute = limit_of(source->def->searches_minute, row_int(rows, i, 10, -1));
			source->searches_day = limit_of(source->def->searches_day, row_int(rows, i, 11, -1));
			source->fetches_minute = limit_of(source->def->fetches_minute, row_int(rows, i, 12, -1));
			source->fetches_day = limit_of(source->def->fetches_day, row_int(rows, i, 13, -1));
			/* (A longer wait is the stricter one, as far as a search still ends
			 * in good time with it.) */
			source->wait_s = MAX(source->def->wait_s, MIN((guint)MAX(row_int(rows, i, 14, 0), 0),
				axis_def_source_longest_wait(source->def)));
		} else if (source->irc) {
			source->searches_day = limit_of(AXIS_BOOKS_IRC_SEARCHES_DAY, row_int(rows, i, 11, -1));
			source->fetches_day = limit_of(AXIS_BOOKS_IRC_FILES_DAY, row_int(rows, i, 13, -1));
		}
		source->quota_left = row_int(rows, i, 15, -1);
		source->quota_day = row_int(rows, i, 16, -1);
		source->quota_read_us = row_int(rows, i, 17, 0);
		source->rest_reason = g_strdup(axis_db_result_get_text(rows, i, 18));
		source->rest_until_us = source->rest_reason != NULL ? row_int(rows, i, 19, 0) : 0;
		source->refusal = g_strdup(axis_db_result_get_text(rows, i, 20));
		source->refused_us = row_int(rows, i, 21, 0);
		source->installed_by = g_strdup(axis_db_result_get_text(rows, i, 22));
		source->installed_us = row_int(rows, i, 23, 0);
		source->day_ends_us = row_int(rows, i, 24, 0);
		source->now_us = row_int(rows, i, 25, 0);
		source->searches_today = (guint)row_int(rows, i, 26, 0);
		source->fetches_today = (guint)row_int(rows, i, 27, 0);
		source->revision = (gint)row_int(rows, i, 28, 0);
		source->last_rest = g_strdup(axis_db_result_get_text(rows, i, 29));
		source->fetching = (guint)row_int(rows, i, 30, 0);
		g_ptr_array_add(*sources, source);
	}
	return TRUE;
}

gboolean
axis_books_source_load(
	AxisBooks    *books,
	const gchar  *where,
	const gchar  *param,
	GPtrArray   **sources,
	GError      **error
){
	return source_load(books, where, param, 0, sources, error);
}

/* One source, or %NULL with *@error unset when there is none. */
static gboolean
load_one(
	AxisBooks        *books,
	gint64            id,
	AxisBooksSource **source,
	GError          **error
){
	g_autoptr(GPtrArray) sources = NULL;
	g_autofree gchar *text = int_text(id);

	*source = NULL;
	if (!axis_books_source_load(books, "s.id = $1::bigint", text, &sources, error))
		return FALSE;
	if (sources->len > 0) {
		*source = g_ptr_array_index(sources, 0);
		sources->pdata[0] = NULL;
	}
	return TRUE;
}

static gboolean
load_known(
	AxisBooks        *books,
	gint64            id,
	AxisBooksSource **source,
	GError          **error
){
	if (!load_one(books, id, source, error))
		return FALSE;
	return *source != NULL || fail(error, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such direct source");
}

/* (core/axis-outbound.h) */
gchar *
axis_books_source_interface_problem(void)
{
	AxisOutboundTarget target;
	AxisOutboundScope scope;
	AxisOutboundState state;

	if (!axis_outbound_may_apply(AXIS_OUTBOUND_TRAFFIC_BOOK_SOURCE))
		return NULL;
	axis_outbound_get_config(&target, &scope);
	axis_outbound_read(&state);
	return axis_outbound_describe_problem(&target, &state);
}

/* "1 file", "5 searches". */
static gchar *
count_of(
	guint     n,
	gboolean  fetch
){
	return g_strdup_printf("%u %s", n, fetch ? (n == 1 ? "file" : "files") : (n == 1 ? "search" : "searches"));
}

static gchar *
no_contact(const AxisBooksSource *source)
{
	return g_strdup_printf("%s asks programs for a contact address, and none is set. Set yours in Settings: until then, "
		"Axis asks %s nothing.", source->name, source->name);
}

/* What keeps a source from being switched on, or (nothing) %NULL. */
static gchar *
not_set_up(const AxisBooksSource *source)
{
	if (source->problem != NULL)
		return g_strdup_printf("Its definition cannot be used by this version of Axis: %s", source->problem);
	if (source->irc)
		return source->nickname == NULL ? g_strdup("Choose a nickname first.") : NULL;
	if (source->def->host_setting && source->host == NULL)
		return g_strdup_printf("Its host is not set. Set the host of %s first: Axis has no default for it, since it "
			"moves.", source->name);
	if (source->def->takes_key && source->key == NULL)
		return g_strdup_printf("It needs a key (%s), and none is set.", source->def->key_label);
	if (axis_def_source_tells_contact(source->def, NULL) && source->contact == NULL)
		return no_contact(source);
	return NULL;
}

gboolean
axis_books_source_ready(
	const AxisBooksSource *source,
	gboolean               fetch,
	gchar                **why,
	gint64                *until_us
){
	g_autofree gchar *problem = NULL;

	*why = NULL;
	*until_us = 0;
	if (!source->enabled) {
		*why = g_strdup_printf("%s is switched off.", source->name);
		return FALSE;
	}
	*why = not_set_up(source);
	if (*why != NULL)
		return FALSE;
	if (source->rest_reason != NULL) {
		g_autofree gchar *when = source->rest_until_us > 0 ? axis_books_source_when_text(source->rest_until_us) : NULL;
		/* (Of IRC, Axis's own words: what the network said is its card's alone.) */
		g_autofree gchar *plain = source->irc ? axis_books_irc_refusal_plain(source->refusal) : NULL;
		const gchar *said = plain != NULL ? plain : source->refusal != NULL && !source->irc ? source->refusal : "It refused.";

		*until_us = source->rest_until_us;
		if (source->irc && source->rest_until_us == 0)
			*why = g_strdup_printf("%s Nothing is sent until you act.", said);
		else if (source->irc)
			*why = g_strdup_printf("%s Axis asks nothing until %s.", said, when);
		else if (strcmp(source->rest_reason, "key") == 0)
			*why = g_strdup_printf("%s It is not asked again until its key is set again.", said);
		else
			*why = g_strdup_printf("%s It is not asked again before %s.", said, when != NULL ? when : "a person says so");
		return FALSE;
	}
	if (fetch ? source->fetches_today >= source->fetches_day : source->searches_today >= source->searches_day) {
		g_autofree gchar *when = axis_books_source_when_text(source->day_ends_us);

		g_autofree gchar *count = count_of(fetch ? source->fetches_day : source->searches_day, fetch);

		*until_us = source->day_ends_us;
		*why = g_strdup_printf("%s has given its %s of the day: it is asked again from %s.", source->name, count, when);
		return FALSE;
	}
	problem = axis_books_source_interface_problem();
	if (problem != NULL) {
		/* "the outbound interface tun0 is down" */
		problem[0] = g_ascii_toupper(problem[0]);
		*why = g_strdup_printf("%s: nothing is sent to %s until it is back.", problem, source->name);
		return FALSE;
	}
	return TRUE;
}

void
axis_books_source_site(
	const AxisBooksSource *source,
	GCancellable          *cancellable,
	AxisDefSourceSite     *site
){
	memset(site, 0, sizeof(*site));
	site->source = source->def;
	site->host = source->host;
	site->key = source->key;
	site->now_us = source->now_us;
	site->cancellable = cancellable;
}

/* ── The definitions that Axis ships ────────────────────────────── */

#define SHIPPED_DIR "/axis/book-sources/"

typedef struct
{
	gchar         *text;
	AxisDefSource *def;
} Shipped;

static gint
shipped_by_name(
	gconstpointer a,
	gconstpointer b
){
	return g_ascii_strcasecmp((*(const Shipped *const *)a)->def->def->name, (*(const Shipped *const *)b)->def->def->name);
}

/* Every one, by its name; read once, and kept for the process. */
static const GPtrArray *
shipped_all(void)
{
	static gsize loaded = 0;
	static GPtrArray *all;

	if (g_once_init_enter(&loaded)) {
		GResource *resource = axis_indexer_shipped_resource();
		g_auto(GStrv) children = g_resource_enumerate_children(resource, SHIPPED_DIR, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
		guint i;

		all = g_ptr_array_new();
		for (i = 0; children != NULL && children[i] != NULL; i++) {
			g_autofree gchar *path = g_strconcat(SHIPPED_DIR, children[i], NULL);
			g_autofree gchar *file = NULL;
			g_autoptr(GBytes) bytes = g_resource_lookup_data(resource, path, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
			g_autoptr(AxisDefSource) def = NULL;
			gconstpointer data;
			gsize length = 0;
			Shipped *one;

			if (bytes == NULL)
				continue;
			data = g_bytes_get_data(bytes, &length);
			def = axis_def_source_load(data, length, NULL);
			file = def != NULL ? g_strconcat(def->def->id, ".yml", NULL) : NULL;
			/* (The tests make sure that none is.) */
			if (def == NULL || !axis_def_usable(def->def) || def->def->version < 1 || strcmp(file, children[i]) != 0) {
				g_warning("books: the definition %s that Axis ships is left out: it cannot be used", children[i]);
				continue;
			}
			one = g_new0(Shipped, 1);
			one->text = g_strndup(data, length);
			one->def = g_steal_pointer(&def);
			g_ptr_array_add(all, one);
		}
		g_ptr_array_sort(all, shipped_by_name);
		g_once_init_leave(&loaded, 1);
	}
	return all;
}

static const Shipped *
shipped_find(const gchar *definition_id)
{
	const GPtrArray *all = shipped_all();
	guint i;

	for (i = 0; definition_id != NULL && i < all->len; i++) {
		const Shipped *one = g_ptr_array_index(all, i);

		if (strcmp(one->def->def->id, definition_id) == 0)
			return one;
	}
	return NULL;
}

const gchar *
axis_books_sources_shipped_text(const gchar *definition_id)
{
	const Shipped *one = shipped_find(definition_id);

	return one != NULL ? one->text : NULL;
}

/* ── For the pages ──────────────────────────────────────────────── */

void
axis_books_source_info_free(AxisBooksSourceInfo *info)
{
	if (info == NULL)
		return;
	g_free(info->definition_id);
	g_free(info->name);
	g_free(info->description);
	g_free(info->problem);
	g_free(info->terms_address);
	g_free(info->terms_says);
	g_free(info->hosts);
	g_free(info->host);
	g_free(info->host_help);
	g_free(info->host_status);
	g_free(info->host_status_says);
	g_free(info->needs);
	g_free(info->key_label);
	g_free(info->key_address);
	g_free(info->contact_hosts);
	g_free(info->contact);
	g_free(info->enabled_by);
	g_free(info->trouble);
	g_free(info->refusal);
	g_free(info->installed_by);
	g_free(info);
}

/* A page of the source's: an address as it is, or a path on its first host;
 * %NULL while that is not set. */
static gchar *
page_address(
	const GPtrArray *hosts,
	const gchar     *page
){
	if (page == NULL || page[0] != '/')
		return g_strdup(page);
	return hosts->len > 0 ? g_strdup_printf("https://%s%s", (const gchar *)g_ptr_array_index(hosts, 0), page) : NULL;
}

/* "a.example.org", "a.example.org and b.example.org", "a, b and c". */
static gchar *
hosts_words(const GPtrArray *hosts)
{
	GString *words = g_string_new(NULL);
	guint i;

	for (i = 0; i < hosts->len; i++)
		g_string_append_printf(words, "%s%s", i == 0 ? "" : i + 1 < hosts->len ? ", " : " and ",
			(const gchar *)g_ptr_array_index(hosts, i));
	return g_string_free(words, FALSE);
}

static AxisBooksSourceInfo *
info_of(const AxisBooksSource *source)
{
	AxisBooksSourceInfo *info = g_new0(AxisBooksSourceInfo, 1);

	info->id = source->id;
	info->definition_id = g_strdup(source->definition_id);
	info->name = g_strdup(source->name);
	info->version = source->version;
	info->problem = g_strdup(source->problem);
	info->usable = source->problem == NULL;
	info->read = source->def != NULL;
	info->enabled = source->enabled;
	info->enabled_by = g_strdup(source->enabled_by);
	info->enabled_us = source->enabled_us;
	info->host = g_strdup(source->host);
	info->key_set = source->key != NULL;
	info->searches_minute = source->searches_minute;
	info->searches_day = source->searches_day;
	info->fetches_minute = source->fetches_minute;
	info->fetches_day = source->fetches_day;
	info->wait_s = source->wait_s;
	info->searches_today = source->searches_today;
	info->fetches_today = source->fetches_today;
	info->fetching = source->fetching;
	info->needs = not_set_up(source);
	{
		const Shipped *shipped = shipped_find(source->definition_id);
		const AxisDefSource *latest = shipped != NULL ? shipped->def : source->def;

		info->shipped_version = shipped != NULL ? shipped->def->def->version : 0;
		info->newer = info->shipped_version > source->version;
		/* (A link for a person, and nothing that Axis asks or reads by: that of
		 * the definition that comes with Axis shows without an update, which
		 * would switch the source off.) */
		if (latest != NULL) {
			info->host_status = g_strdup(latest->host_status);
			info->host_status_says = g_strdup(latest->host_status_says);
		}
	}
	info->quota_left = source->quota_left;
	info->quota_day = source->quota_day;
	info->quota_read_us = source->quota_read_us;
	info->refusal = g_strdup(source->refusal);
	info->refused_us = source->refused_us;
	info->installed_by = g_strdup(source->installed_by);
	info->installed_us = source->installed_us;
	info->revision = source->revision;
	if (source->def != NULL) {
		AxisDefSourceSite site;
		g_autoptr(GPtrArray) hosts = NULL;

		axis_books_source_site(source, NULL, &site);
		hosts = axis_def_source_site_hosts(&site);
		info->description = g_strdup(source->def->def->description);
		info->kind = source->def->kind;
		info->terms = source->def->terms;
		info->needs_word = axis_books_source_terms_need_word(source->def->terms);
		info->terms_address = page_address(hosts, source->def->terms_address);
		info->terms_says = g_strdup(source->def->terms_says);
		info->host_setting = source->def->host_setting;
		info->host_help = g_strdup(source->def->host_help);
		info->own.searches_minute = source->def->searches_minute;
		info->own.searches_day = source->def->searches_day;
		info->own.fetches_minute = source->def->fetches_minute;
		info->own.fetches_day = source->def->fetches_day;
		info->own.wait_s = (gint)source->def->wait_s;
		info->longest_wait_s = axis_def_source_longest_wait(source->def);
		info->takes_key = source->def->takes_key;
		info->key_label = g_strdup(source->def->key_label);
		info->key_address = page_address(hosts, source->def->key_page);
		info->key_paid = source->def->key_paid;
		if (axis_def_source_tells_contact(source->def, NULL)) {
			info->contact_hosts = hosts_words(source->def->contacts);
			info->contact = g_strdup(source->contact);
		}
		info->takes_md5 = source->def->takes_md5;
		info->search_requests = source->def->def->paths != NULL ? source->def->def->paths->len : 1;
		g_ptr_array_add(hosts, NULL);
		info->hosts = g_strjoinv(", ", (gchar **)hosts->pdata);
	}
	if (info->hosts == NULL)
		info->hosts = g_strdup("");
	/* On, and still not asked: for a search (one that is not searched, for a
	 * file), or for a file alone. */
	if (source->enabled && (info->takes_md5 || axis_books_source_ready(source, FALSE, &info->trouble,
	    &info->trouble_until_us)))
		(void)axis_books_source_ready(source, TRUE, &info->trouble, &info->trouble_until_us);
	return info;
}

gboolean
axis_books_sources_list(
	AxisBooks  *books,
	GPtrArray **sources,
	GError    **error
){
	g_autoptr(GPtrArray) rows = NULL;
	guint i;

	*sources = NULL;
	/* (IRC has a card of its own: axis-books-irc-page.c.) */
	if (!axis_books_source_load(books, "s.kind <> 'irc'", NULL, &rows, error))
		return FALSE;
	*sources = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_source_info_free);
	for (i = 0; i < rows->len; i++)
		g_ptr_array_add(*sources, info_of(g_ptr_array_index(rows, i)));
	return TRUE;
}

gboolean
axis_books_sources_list_shipped(
	AxisBooks  *books,
	GPtrArray **sources,
	GError    **error
){
	const GPtrArray *all = shipped_all();
	g_autofree gchar *contact = axis_books_contact(books);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autoptr(GHashTable) installed = g_hash_table_new(g_str_hash, g_str_equal);
	guint i;

	*sources = NULL;
	if (!axis_db_pool_exec(books->pool, "SELECT definition_id FROM book_source", 0, NULL, &rows, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		g_hash_table_add(installed, (gpointer)axis_db_result_get_text(rows, i, 0));
	*sources = g_ptr_array_new_with_free_func((GDestroyNotify)axis_books_source_info_free);
	for (i = 0; i < all->len; i++) {
		const Shipped *one = g_ptr_array_index(all, i);
		AxisBooksSource source;

		if (g_hash_table_contains(installed, one->def->def->id))
			continue;
		/* (As a row of it would be, all of it borrowed.) */
		memset(&source, 0, sizeof(source));
		source.definition_id = one->def->def->id;
		source.name = one->def->def->name;
		source.version = one->def->def->version;
		source.def = one->def;
		source.contact = axis_def_source_tells_contact(one->def, NULL) ? contact : NULL;
		source.searches_minute = one->def->searches_minute;
		source.searches_day = one->def->searches_day;
		source.fetches_minute = one->def->fetches_minute;
		source.fetches_day = one->def->fetches_day;
		source.wait_s = one->def->wait_s;
		source.quota_left = source.quota_day = -1;
		g_ptr_array_add(*sources, info_of(&source));
	}
	return TRUE;
}

gboolean
axis_books_sources_get(
	AxisBooks            *books,
	gint64                id,
	AxisBooksSourceInfo **info,
	GError              **error
){
	g_autoptr(AxisBooksSource) source = NULL;

	*info = NULL;
	if (!load_known(books, id, &source, error))
		return FALSE;
	*info = info_of(source);
	return TRUE;
}

/* ── The notices ────────────────────────────────────────────────── */

/* A book that is wanted: monitored, with no file, nothing in flight, not
 * handed over and in no Calibre library that Axis reads; "q" is its last
 * search. */
#define WANTED_SQL \
	" FROM book b JOIN LATERAL (SELECT x.id, x.finished_at, x.outcome FROM book_search x WHERE x.book_id = b.id" \
	"  AND x.cause <> 'list' AND x.finished_at IS NOT NULL ORDER BY x.id DESC LIMIT 1) q ON true" \
	" WHERE b.monitored AND NOT EXISTS (SELECT 1 FROM book_grab g WHERE g.book_id = b.id AND g.closed_at IS NULL)" \
	" AND NOT EXISTS (SELECT 1 FROM book_file f JOIN library_file lf ON lf.id = f.file_id WHERE f.book_id = b.id" \
	"  AND lf.state = 'present')" \
	" AND NOT EXISTS (SELECT 1 FROM book_handover h WHERE h.book_id = b.id AND h.state IN ('handed', 'not_taken', 'taken'))" \
	" AND NOT " AXIS_BOOKS_IN_CALIBRE_SQL("b")

/* How many wanted books wait for @source's next file (what their profile
 * accepts is there alone, and it cannot give it), or for its next search (they
 * were searched for since it was asked last today, and it was not asked for
 * them today). */
static gboolean
count_waiting(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gboolean                fetch,
	guint                   deadline_ms,
	guint                  *n,
	GError                **error
){
	g_autofree gchar *sql = fetch ? g_strdup_printf("SELECT count(*)" WANTED_SQL " AND q.outcome = 'waiting' AND EXISTS"
		" (SELECT 1 FROM book_candidate c JOIN book_source s ON s.name = c.indexer WHERE c.search_id = q.id AND s.id = %"
		G_GINT64_FORMAT " AND c.protocol = 'direct' AND c.reasons @> '[{\"c\": \"" AXIS_ACQUIRE_REASON_SOURCE_WAITS
		"\"}]')", source->id) : g_strdup_printf("SELECT count(*)" WANTED_SQL " AND q.outcome NOT IN ('grabbed', 'in_flight')"
		" AND q.finished_at > (SELECT max(u.used_at) FROM book_source_use u WHERE u.source_id = %" G_GINT64_FORMAT
		"  AND u.kind = 'search' AND u.used_at <= now())"
		" AND NOT EXISTS (SELECT 1 FROM book_source_use u WHERE u.source_id = %" G_GINT64_FORMAT " AND u.kind = 'search'"
		"  AND u.book_id = b.id AND u.used_at >= " TODAY " AND u.used_at <= now())", source->id, source->id);
	g_autoptr(AxisDbResult) row = NULL;

	*n = 0;
	if (!axis_db_pool_query_bounded(books->pool, sql, deadline_ms, &row, error))
		return FALSE;
	*n = (guint)row_int(row, 0, 0, 0);
	return TRUE;
}

/* " has no downloads left." of "Public Shelf has no downloads left.": said
 * after the source's name. */
static gchar *
after_name(
	const AxisBooksSource *source,
	const gchar           *text
){
	gsize n = strlen(source->name);

	return g_str_has_prefix(text, source->name) && text[n] == ' ' ? g_strdup(text + n) : g_strdup_printf(": %s", text);
}

/* What a person should know of @source, after its name; %NULL for nothing.
 * *@newest tells one occurrence from the next. */
static gboolean
notice_of(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	guint                   deadline_ms,
	gchar                 **tail,
	gboolean               *person,
	gint64                 *newest,
	gboolean               *used,
	GError                **error
){
	const gchar *rest = source->last_rest != NULL ? source->last_rest : "";
	gboolean files = source->fetches_today >= source->fetches_day;
	gboolean searches = !source->def->takes_md5 && source->searches_today >= source->searches_day;
	gboolean quota = g_strcmp0(source->rest_reason, "quota") == 0;
	guint waiting = 0;

	*tail = NULL;
	*person = FALSE;
	*newest = source->revision;
	*used = FALSE;
	if (strcmp(rest, "key") == 0) {
		g_autofree gchar *said = after_name(source, source->refusal != NULL ? source->refusal : "It refused its key.");

		*person = TRUE;
		*tail = g_strdup_printf("%s Nothing is asked of it until you set its key again.", said);
		return TRUE;
	}
	/* Until it answers again, and not for the hour of its rest alone: nothing
	 * says that it is mended. */
	if (strcmp(rest, "challenge") == 0 || strcmp(rest, "not_itself") == 0) {
		g_autofree gchar *said = after_name(source, source->refusal != NULL ? source->refusal : "It refused.");
		g_autofree gchar *when = source->rest_reason != NULL ? axis_books_source_when_text(source->rest_until_us) : NULL;

		*tail = when != NULL ? g_strdup_printf("%s Axis does not ask it again before %s.", said, when) :
			g_strdup_printf("%s The next search asks it again.", said);
		return TRUE;
	}
	/* What is used up comes back by itself: a notice only while a book waits
	 * for it. */
	if (quota || files || searches) {
		g_autofree gchar *why = NULL;
		gint64 until = 0;

		if ((quota || files) && !count_waiting(books, source, TRUE, deadline_ms, &waiting, error))
			return FALSE;
		if (waiting == 0 && !quota && searches) {
			files = FALSE;
			if (!count_waiting(books, source, FALSE, deadline_ms, &waiting, error))
				return FALSE;
		}
		if (waiting == 0 || axis_books_source_ready(source, quota || files, &why, &until))
			return TRUE;
		{
			g_autofree gchar *said = after_name(source, why);

			*tail = g_strdup_printf("%s %u %s for it.", said, waiting, waiting == 1 ? "book waits" : "books wait");
			*newest = until / G_USEC_PER_SEC;
			/* Its own kind: a person who dismissed this still sees a challenge. */
			*used = TRUE;
		}
	}
	return TRUE;
}

gboolean
axis_books_sources_attention(
	AxisBooks                   *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(GPtrArray) sources = NULL;
	guint i;

	/* (IRC's own are axis_books_irc_attention()'s.) */
	if (!source_load(self, "s.enabled AND s.kind <> 'irc'", NULL, reading->deadline_ms, &sources, error))
		return FALSE;
	for (i = 0; i < sources->len; i++) {
		const AxisBooksSource *source = g_ptr_array_index(sources, i);
		g_autofree gchar *subject = int_text(source->id);
		g_autofree gchar *href = g_strdup_printf(AXIS_BOOKS_SOURCES_PATH "#source-%s", subject);
		g_autofree gchar *tail = NULL;
		AxisAttentionItem *item;
		gboolean used = FALSE;
		gboolean person = FALSE;
		gint64 newest = 0;

		if (source->problem != NULL)
			continue;
		if (!notice_of(self, source, reading->deadline_ms, &tail, &person, &newest, &used, error))
			return FALSE;
		if (tail == NULL)
			continue;
		/* (What is used up has a kind of its own: dismissing it hides nothing else.) */
		if (used)
			item = axis_attention_item_new("books.source_used", subject, AXIS_ATTENTION_LOOK, 1, newest);
		else
			item = axis_attention_item_new("books.source", subject, person ? AXIS_ATTENTION_WAITING : AXIS_ATTENTION_LOOK, 1,
				newest);
		axis_attention_item_say(item, "The book source ", source->name, tail);
		axis_attention_item_link(item, href, "Open Book sources");
		item->since_us = source->last_rest != NULL ? source->refused_us : 0;
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* ── Installing and setting ─────────────────────────────────────── */

/* What was found with the host or the definition that the source had until
 * now is no longer its: its releases go, and no search is answered from one
 * that was made before.  (What failed then says nothing either: the rows of
 * its fetches carry the revision.) */
static gboolean
forget_found(
	AxisDbConn   *conn,
	const gchar  *id,
	GError      **error
){
	const gchar *params[1];

	params[0] = id;
	return axis_db_conn_exec(conn, "DELETE FROM book_source_release WHERE source_id = $1::bigint", 1, params, NULL,
			error) &&
		axis_db_conn_exec(conn, "UPDATE book_source_use SET answered = false WHERE source_id = $1::bigint AND answered", 1,
			params, NULL, error);
}

gboolean
axis_books_sources_install(
	AxisBooks    *books,
	const gchar  *data,
	gsize         length,
	const gchar  *user,
	gint64       *id,
	GError      **error
){
	g_autofree gchar *problem = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *version = NULL;
	g_autofree gchar *most = NULL;
	g_autoptr(AxisDefSource) def = axis_def_source_load(data, length, &problem);
	g_autoptr(AxisDbResult) was = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[7];
	const gchar *before = NULL;
	gboolean same_hosts = FALSE;
	AxisDbConn *conn;
	gboolean ok;

	if (id != NULL)
		*id = 0;
	if (def == NULL)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "%s", problem);
	problem = axis_def_problem(def->def);
	if (problem != NULL)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "This definition cannot be used by this version of Axis: %s", problem);
	/* (In any case: ids that differ in it alone would be taken for one.) */
	if (g_ascii_strncasecmp(def->def->id, AXIS_BOOKS_SOURCE_OWN_PREFIX, strlen(AXIS_BOOKS_SOURCE_OWN_PREFIX)) == 0)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "Its id, %s, begins with \"" AXIS_BOOKS_SOURCE_OWN_PREFIX "\", which is "
			"kept for the sources that are built into Axis. Give the definition another id.", def->def->id);
	/* The same for the id of a definition that Axis ships: another text could
	 * take its place, and Axis's own would no longer be offered. */
	if (g_ascii_strncasecmp(def->def->id, AXIS_BOOKS_SOURCE_SHIPPED_PREFIX, strlen(AXIS_BOOKS_SOURCE_SHIPPED_PREFIX)) == 0) {
		const gchar *shipped = axis_books_sources_shipped_text(def->def->id);

		if (shipped == NULL || strlen(shipped) != length || memcmp(shipped, data, length) != 0)
			return fail(error, AXIS_BOOKS_ERROR_INVALID, "Its id, %s, begins with \"" AXIS_BOOKS_SOURCE_SHIPPED_PREFIX "\", "
				"which is kept for the definitions that come with Axis. Give the definition another id.", def->def->id);
	}
	text = g_strndup(data, length);
	version = int_text(def->def->version);
	most = int_text(AXIS_BOOKS_MAX_SOURCES);
	params[0] = def->def->id;
	params[1] = def->def->name;
	params[2] = version;
	params[3] = text;
	params[4] = user;
	params[5] = most;
	conn = axis_db_pool_acquire(books->pool, error);
	if (conn == NULL)
		return FALSE;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT definition FROM book_source WHERE definition_id = $1 FOR UPDATE", 1, params, &was,
			error);
	if (ok && axis_db_result_get_n_rows(was) > 0) {
		g_autoptr(AxisDefSource) old = NULL;

		/* The key was given for the hosts that the installed text named. */
		before = axis_db_result_get_text(was, 0, 0);
		old = axis_def_source_load(before, strlen(before), NULL);
		same_hosts = old != NULL && axis_def_source_same_hosts(old, def);
	}
	params[6] = same_hosts ? "true" : "false";
	/* Off when it is new or says something else than what was confirmed. */
	ok = ok && axis_db_conn_exec(conn, "INSERT INTO book_source AS s (definition_id, name, version, definition,"
		" installed_by) SELECT $1::text, $2::text, $3::integer, $4::text, $5::text"
		" WHERE (SELECT count(*) FROM book_source WHERE kind <> 'irc') < $6::integer"
		" OR EXISTS (SELECT 1 FROM book_source WHERE definition_id = $1::text)"
		" ON CONFLICT (definition_id) DO UPDATE SET enabled = s.enabled AND s.definition = EXCLUDED.definition,"
		" name = EXCLUDED.name, version = EXCLUDED.version, definition = EXCLUDED.definition,"
		" installed_by = EXCLUDED.installed_by, installed_at = now(), updated_at = now(),"
		" revision = s.revision + CASE WHEN s.definition = EXCLUDED.definition THEN 0 ELSE 1 END,"
		" secret = CASE WHEN $7::boolean THEN s.secret END,"
		" rest_reason = CASE WHEN s.definition = EXCLUDED.definition THEN s.rest_reason END,"
		" rest_until = CASE WHEN s.definition = EXCLUDED.definition THEN s.rest_until END"
		" RETURNING s.id", 7, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) > 0 && g_strcmp0(before, text) != 0)
		ok = forget_found(conn, axis_db_result_get_text(row, 0, 0), error);
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	if (!ok)
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "At most %d direct sources can be installed.", AXIS_BOOKS_MAX_SOURCES);
	if (id != NULL)
		*id = row_int(row, 0, 0, 0);
	return TRUE;
}

/* One change of a source's row; NOT_FOUND when there is none. */
static gboolean
change(
	AxisBooks           *books,
	const gchar         *sql,
	guint                n,
	const gchar *const  *params,
	GError             **error
){
	g_autoptr(AxisDbResult) row = NULL;

	if (!axis_db_pool_exec(books->pool, sql, n, params, &row, error))
		return FALSE;
	return axis_db_result_get_n_rows(row) > 0 || fail(error, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such direct source");
}

/* What a person who looked at revision @revision of a source (-1: no look) is
 * told when it is not that now: another host, or another definition. */
static gboolean
changed_since(
	const AxisBooksSource  *source,
	GError                **error
){
	return fail(error, AXIS_BOOKS_ERROR_REFUSED, "%s was changed since you opened this page: it has another host or another "
		"definition. Look at its card again, and then try again.", source->name);
}

/* As change(), for what was set from a page that showed @revision (-1: none
 * did): the row is changed only while it is that. */
static gboolean
change_at(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  revision,
	const gchar            *sql,
	guint                   n,
	const gchar *const     *params,
	GError                **error
){
	g_autoptr(AxisDbResult) row = NULL;

	if (!axis_db_pool_exec(books->pool, sql, n, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0)
		return TRUE;
	/* Gone, or not what was looked at. */
	if (revision >= 0) {
		g_autofree gchar *text = int_text(source->id);
		g_autoptr(AxisDbResult) there = NULL;
		const gchar *one[1] = { text };

		if (!axis_db_pool_exec(books->pool, "SELECT 1 FROM book_source WHERE id = $1::bigint", 1, one, &there, error))
			return FALSE;
		if (axis_db_result_get_n_rows(there) > 0)
			return changed_since(source, error);
	}
	return fail(error, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such direct source");
}

gboolean
axis_books_sources_remove(
	AxisBooks  *books,
	gint64      id,
	GError    **error
){
	g_autofree gchar *text = int_text(id);
	const gchar *params[1];

	params[0] = text;
	return change(books, "DELETE FROM book_source WHERE id = $1::bigint AND kind <> 'irc' RETURNING id", 1, params, error);
}

gboolean
axis_books_sources_set_host(
	AxisBooks    *books,
	gint64        id,
	gint64        revision,
	const gchar  *host,
	GError      **error
){
	g_autoptr(AxisBooksSource) source = NULL;
	g_autofree gchar *text = int_text(id);
	g_autofree gchar *looked = revision >= 0 ? int_text(revision) : NULL;
	g_autofree gchar *clean = NULL;
	g_autofree gchar *why = NULL;
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[3];
	gboolean other = FALSE;
	AxisDbConn *conn;
	gboolean ok;

	if (!load_known(books, id, &source, error))
		return FALSE;
	if (revision >= 0 && revision != source->revision)
		return changed_since(source, error);
	if (source->irc)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "The network of %s is one of its own settings.", source->name);
	if (source->def == NULL || !source->def->host_setting)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "The hosts of %s are in its definition, and not a setting.",
			source->name);
	if (host != NULL && host[0] != '\0') {
		clean = axis_def_source_host_clean(host, &why);
		if (clean == NULL)
			return fail(error, AXIS_BOOKS_ERROR_INVALID, "The host %s.", why);
	}
	params[0] = text;
	params[1] = clean;
	params[2] = looked;
	conn = axis_db_pool_acquire(books->pool, error);
	if (conn == NULL)
		return FALSE;
	/* A new host has done nothing yet: a rest ends, but for a refused key.  The
	 * same host again changes nothing: a rest that the site asked for goes on. */
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "WITH was AS (SELECT id, host IS DISTINCT FROM $2::text AS other FROM book_source"
			" WHERE id = $1::bigint AND ($3::integer IS NULL OR revision = $3::integer) FOR UPDATE)"
			" UPDATE book_source s SET host = $2, enabled = s.enabled AND $2::text IS NOT NULL,"
			" revision = s.revision + CASE WHEN was.other THEN 1 ELSE 0 END,"
			" rest_until = CASE WHEN s.rest_reason = 'key' OR NOT was.other THEN s.rest_until END,"
			" rest_reason = CASE WHEN s.rest_reason = 'key' OR NOT was.other THEN s.rest_reason END,"
			" refusal = CASE WHEN was.other THEN NULL ELSE s.refusal END,"
			" refused_at = CASE WHEN was.other THEN NULL ELSE s.refused_at END,"
			" updated_at = now() FROM was WHERE s.id = was.id RETURNING was.other", 3, params, &row, error);
	if (ok && axis_db_result_get_n_rows(row) > 0)
		axis_db_result_get_boolean(row, 0, 0, &other);
	ok = ok && (!other || forget_found(conn, text, error)) && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	if (!ok)
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0 && revision >= 0)
		return changed_since(source, error);
	return axis_db_result_get_n_rows(row) > 0 || fail(error, AXIS_BOOKS_ERROR_NOT_FOUND, "there is no such direct source");
}

gboolean
axis_books_sources_set_key(
	AxisBooks    *books,
	gint64        id,
	gint64        revision,
	const gchar  *key,
	GError      **error
){
	g_autoptr(AxisBooksSource) source = NULL;
	g_autofree gchar *text = int_text(id);
	g_autofree gchar *looked = revision >= 0 ? int_text(revision) : NULL;
	const gchar *params[3];
	const gchar *p;

	if (!load_known(books, id, &source, error))
		return FALSE;
	if (revision >= 0 && revision != source->revision)
		return changed_since(source, error);
	if (source->def == NULL || !source->def->takes_key)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "%s takes no key.", source->name);
	if (key != NULL && key[0] == '\0')
		key = NULL;
	for (p = key != NULL ? key : ""; *p != '\0'; p++) {
		if ((guchar)*p <= 0x20 || (guchar)*p >= 0x7f || p - key >= 200)
			return fail(error, AXIS_BOOKS_ERROR_INVALID, "A key is at most 200 letters, digits and signs, without a space.");
	}
	/* (One shorter than what the HTTP client blanks out of a message.) */
	if (key != NULL && strlen(key) < 4)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "That is too short to be a key.");
	params[0] = text;
	params[1] = key;
	params[2] = looked;
	return change_at(books, source, revision, "UPDATE book_source SET secret = $2, enabled = enabled AND $2::text IS NOT NULL,"
		" rest_until = CASE WHEN rest_reason IS DISTINCT FROM 'key' THEN rest_until END,"
		" rest_reason = CASE WHEN rest_reason IS DISTINCT FROM 'key' THEN rest_reason END, updated_at = now()"
		" WHERE id = $1::bigint AND ($3::integer IS NULL OR revision = $3::integer) RETURNING id", 3, params, error);
}

gboolean
axis_books_sources_set_limits(
	AxisBooks                    *books,
	gint64                        id,
	gint64                        revision,
	const AxisBooksSourceLimits  *limits,
	GError                      **error
){
	g_autoptr(AxisBooksSource) source = NULL;
	g_autofree gchar *text = int_text(id);
	g_autofree gchar *looked = revision >= 0 ? int_text(revision) : NULL;
	g_autofree gchar *searches_minute = int_text(limits->searches_minute);
	g_autofree gchar *searches_day = int_text(limits->searches_day);
	g_autofree gchar *fetches_minute = int_text(limits->fetches_minute);
	g_autofree gchar *fetches_day = int_text(limits->fetches_day);
	g_autofree gchar *wait = int_text(limits->wait_s);
	const gchar *params[7];

	if (limits->searches_minute > AXIS_DEF_SOURCE_MAX_MINUTE || limits->fetches_minute > AXIS_DEF_SOURCE_MAX_MINUTE ||
	    limits->searches_day > AXIS_DEF_SOURCE_MAX_DAY || limits->fetches_day > AXIS_DEF_SOURCE_MAX_DAY ||
	    limits->wait_s > AXIS_DEF_SOURCE_MAX_WAIT_S || limits->wait_s < -1)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "At most %d a minute, %d a day and %d seconds between two requests.",
			AXIS_DEF_SOURCE_MAX_MINUTE, AXIS_DEF_SOURCE_MAX_DAY, AXIS_DEF_SOURCE_MAX_WAIT_S);
	if (!load_known(books, id, &source, error))
		return FALSE;
	if (revision >= 0 && revision != source->revision)
		return changed_since(source, error);
	/* (Its two numbers are set with its other settings, and never raised.) */
	if (source->irc)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "The limits of %s are among its own settings.", source->name);
	if (source->def != NULL && limits->wait_s > (gint)axis_def_source_longest_wait(source->def))
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "A search of %s makes %u requests, which may wait for each other for at "
			"most %d seconds in all: set at most %u seconds between two requests.", source->name, source->def->def->paths->len,
			AXIS_DEF_SOURCE_MAX_SLEEP_S, axis_def_source_longest_wait(source->def));
	params[0] = text;
	params[1] = searches_minute;
	params[2] = searches_day;
	params[3] = fetches_minute;
	params[4] = fetches_day;
	params[5] = wait;
	params[6] = looked;
	return change_at(books, source, revision, "UPDATE book_source SET searches_minute = nullif($2::integer, 0),"
		" searches_day = nullif($3::integer, 0), fetches_minute = nullif($4::integer, 0),"
		" fetches_day = nullif($5::integer, 0), wait_s = nullif($6::integer, -1), updated_at = now()"
		" WHERE id = $1::bigint AND ($7::integer IS NULL OR revision = $7::integer) RETURNING id", 7, params, error);
}

gboolean
axis_books_source_terms_need_word(AxisDefSourceTerms terms)
{
	return terms == AXIS_DEF_SOURCE_NOT_PERMITTED || terms == AXIS_DEF_SOURCE_NOT_STATED;
}

gboolean
axis_books_sources_set_enabled(
	AxisBooks    *books,
	gint64        id,
	gboolean      enabled,
	const gchar  *confirmed,
	const gchar  *user,
	GError      **error
){
	g_autoptr(AxisBooksSource) source = NULL;
	g_autofree gchar *text = int_text(id);
	g_autofree gchar *revision = NULL;
	g_autofree gchar *why = NULL;
	const gchar *params[3];

	if (!load_known(books, id, &source, error))
		return FALSE;
	params[0] = text;
	if (!enabled)
		return change(books, "UPDATE book_source SET enabled = false, updated_at = now() WHERE id = $1::bigint RETURNING id",
			1, params, error);
	why = not_set_up(source);
	if (why != NULL)
		return fail(error, AXIS_BOOKS_ERROR_INVALID, "%s", why);
	/* A second confirmation, which names it. */
	if (!source->irc && axis_books_source_terms_need_word(source->def->terms) && g_strcmp0(confirmed, source->name) != 0)
		return fail(error, AXIS_BOOKS_ERROR_REFUSED, source->def->terms == AXIS_DEF_SOURCE_NOT_PERMITTED ? "The terms of %s "
			"do not permit automated clients. It is switched on only when you confirm it by its name." : "The terms of %s "
			"do not say whether automated clients are permitted. It is switched on only when you confirm it by its name.",
			source->name);
	params[1] = user;
	revision = int_text(source->revision);
	params[2] = revision;
	/* (Its host and its definition as they were looked at: one changed or
	 * emptied meanwhile stays off.) */
	return change(books, "UPDATE book_source SET enabled_by = CASE WHEN enabled THEN enabled_by ELSE $2 END,"
		" enabled_at = CASE WHEN enabled THEN enabled_at ELSE now() END, enabled = true, updated_at = now()"
		" WHERE id = $1::bigint AND revision = $3::integer RETURNING id", 3, params, error);
}

/* ── Its limits ─────────────────────────────────────────────────── */

/* Why @source is not what it was loaded as: from its row's enabled and
 * revision in @row, which has none when it was removed; or %NULL. */
static gchar *
gone_text(
	const AxisBooksSource *source,
	AxisDbResult          *row
){
	gboolean enabled = FALSE;

	/* (A new definition switches it off too: said as what it is.) */
	if (axis_db_result_get_n_rows(row) > 0 && row_int(row, 0, 1, 0) != source->revision)
		return g_strdup_printf(source->irc ? "%s was changed meanwhile: it has another network, channel or search bot." :
			"%s was changed meanwhile: it has another host or another definition.", source->name);
	if (axis_db_result_get_n_rows(row) > 0)
		axis_db_result_get_boolean(row, 0, 0, &enabled);
	return enabled ? NULL : g_strdup_printf("%s was switched off or removed meanwhile.", source->name);
}

gboolean
axis_books_source_still(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gchar                 **why,
	GError                **error
){
	g_autofree gchar *id = int_text(source->id);
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[1];

	*why = NULL;
	params[0] = id;
	if (!axis_db_pool_exec(books->pool, "SELECT enabled, revision FROM book_source WHERE id = $1::bigint", 1, params, &row,
	        error))
		return FALSE;
	*why = gone_text(source, row);
	return TRUE;
}

/* One look at the limits, with the source's row held: a use is written
 * (*@use_id), or a day's limit is reached (*@why), or the minute's, and it
 * is looked at again after *@wait_ms. */
static gboolean
reserve_once(
	AxisBooks             *books,
	const AxisBooksSource *source,
	gboolean               fetch,
	gint64                 book_id,
	gint64                *use_id,
	gint64                *wait_ms,
	gchar                **why,
	GError               **error
){
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *book = book_id > 0 ? int_text(book_id) : NULL;
	const gchar *kind = fetch ? "fetch" : "search";
	g_autoptr(AxisDbResult) held = NULL;
	g_autoptr(AxisDbResult) used = NULL;
	g_autoptr(AxisDbResult) made = NULL;
	const gchar *params[3];
	AxisDbConn *conn;
	gboolean ok;

	*use_id = 0;
	*wait_ms = 0;
	conn = axis_db_pool_acquire(books->pool, error);
	if (conn == NULL)
		return FALSE;
	params[0] = id;
	params[1] = kind;
	params[2] = book;
	ok = axis_db_conn_begin(conn, error) &&
		axis_db_conn_exec(conn, "SELECT enabled, revision FROM book_source WHERE id = $1::bigint FOR UPDATE", 1, params,
			&held, error) &&
		axis_db_conn_exec(conn, "SELECT count(*) FILTER (WHERE used_at >= " TODAY "),"
			" count(*) FILTER (WHERE used_at > now() - interval '1 minute'),"
			" (extract(epoch FROM min(used_at) FILTER (WHERE used_at > now() - interval '1 minute') + interval '1 minute'"
			"  - now()) * 1000)::bigint"
			" FROM book_source_use WHERE source_id = $1::bigint AND kind = $2 AND used_at > now() - interval '25 hours'"
			" AND used_at <= now()", 2, params, &used, error);
	if (ok)
		*why = gone_text(source, held);
	if (!ok || *why != NULL) {
		/* Nothing is counted. */
	} else if (row_int(used, 0, 0, 0) >= (gint64)(fetch ? source->fetches_day : source->searches_day)) {
		g_autofree gchar *when = axis_books_source_when_text(source->day_ends_us);
		g_autofree gchar *count = count_of(fetch ? source->fetches_day : source->searches_day, fetch);

		*why = g_strdup_printf("%s has given its %s of the day: it is asked again from %s.", source->name, count, when);
	} else if (row_int(used, 0, 1, 0) >= (gint64)(fetch ? source->fetches_minute : source->searches_minute)) {
		*wait_ms = CLAMP(row_int(used, 0, 2, 1000), 100, 60000);
	} else {
		ok = axis_db_conn_exec(conn, "INSERT INTO book_source_use (source_id, kind, book_id) VALUES ($1::bigint, $2,"
			" $3::bigint) RETURNING id", 3, params, &made, error);
		if (ok)
			*use_id = row_int(made, 0, 0, 0);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	return ok;
}

static gboolean
cancelled(GError **error)
{
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "stopped");
	return FALSE;
}

gboolean
axis_books_source_reserve(
	AxisBooks        *books,
	AxisBooksSource  *source,
	gboolean          fetch,
	gint64            book_id,
	gint64           *patience_ms,
	GCancellable     *cancellable,
	gint64           *use_id,
	gchar           **why,
	GError          **error
){
	*use_id = 0;
	*why = NULL;
	for (;;) {
		gint64 wait_ms = 0;

		if (!reserve_once(books, source, fetch, book_id, use_id, &wait_ms, why, error))
			return FALSE;
		if (*use_id > 0 || *why != NULL)
			return TRUE;
		if (patience_ms != NULL && wait_ms > *patience_ms) {
			g_autofree gchar *when = moment_text(g_get_real_time() + wait_ms * 1000);
			g_autofree gchar *count = count_of(fetch ? source->fetches_minute : source->searches_minute, fetch);

			*why = g_strdup_printf("%s has given its %s of this minute: it is asked again from %s.", source->name, count, when);
			return TRUE;
		}
		if (!axis_books_source_sleep(cancellable, wait_ms))
			return cancelled(error);
		if (patience_ms != NULL)
			*patience_ms -= wait_ms;
	}
}

/* ── One request ────────────────────────────────────────────────── */

/* Waits for @source's turn, the wait after the last request to it, whoever
 * made it, and takes it: only while the source is on and what it was loaded
 * as, looked at when the turn comes and not when the wait for it began. */
static gboolean
take_turn(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                 *patience_ms,
	GCancellable           *cancellable,
	GError                **error
){
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *wait = int_text(source->wait_s);
	g_autofree gchar *revision = int_text(source->revision);
	const gchar *params[3];

	params[0] = id;
	params[1] = wait;
	params[2] = revision;
	for (;;) {
		g_autoptr(AxisDbResult) row = NULL;
		gboolean mine = FALSE;
		gint64 ms;

		/* A turn is taken when it has come, so none is ever stored further
		 * ahead than the wait: one that is comes from a clock that was ahead,
		 * and counts as now and the wait. */
		if (!axis_db_pool_exec(books->pool, "WITH was AS (SELECT id, greatest(now(), least(coalesce(next_request_at, now()),"
		        " now() + $2::integer * interval '1 second')) AS turn FROM book_source WHERE id = $1::bigint AND enabled"
		        " AND revision = $3::integer FOR UPDATE)"
		        " UPDATE book_source s SET next_request_at = CASE WHEN was.turn <= now() THEN now() + $2::integer *"
		        " interval '1 second' ELSE was.turn END FROM was WHERE s.id = was.id RETURNING was.turn <= now(),"
		        " ceil(extract(epoch FROM was.turn - now()) * 1000)::bigint", 3, params, &row, error))
			return FALSE;
		if (axis_db_result_get_n_rows(row) == 0) {
			g_autofree gchar *why = NULL;

			if (!axis_books_source_still(books, source, &why, error))
				return FALSE;
			/* (Switched on again since: once more.) */
			if (why == NULL)
				continue;
			return fail(error, AXIS_BOOKS_ERROR_REFUSED, "%s", why);
		}
		axis_db_result_get_boolean(row, 0, 0, &mine);
		if (mine)
			return TRUE;
		ms = MAX(row_int(row, 0, 1, 0), 1);
		if (patience_ms != NULL && ms > *patience_ms) {
			g_autofree gchar *when = moment_text(g_get_real_time() + ms * 1000);

			return fail(error, AXIS_BOOKS_ERROR_REFUSED, "%s is asked one request every %u seconds, and its next turn is at "
				"%s.", source->name, source->wait_s, when);
		}
		if (!axis_books_source_sleep(cancellable, ms)) {
			g_set_error_literal(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED, "cancelled");
			return FALSE;
		}
		if (patience_ms != NULL)
			*patience_ms -= ms;
	}
}

gboolean
axis_books_source_ask(
	AxisBooks                 *books,
	const AxisBooksSource     *source,
	const AxisBooksSourceAsk  *ask,
	GCancellable              *cancellable,
	GBytes                   **body,
	AxisHttpResponse          *response,
	GError                   **error
){
	g_autofree gchar *address = g_strconcat("https://", ask->host, NULL);
	g_autofree gchar *agent = NULL;
	AxisBooksSourceTuning tuning;
	AxisHttpOrigin origin;
	AxisHttpConfig config;
	gboolean ok;

	*body = NULL;
	memset(response, 0, sizeof(*response));
	if (!take_turn(books, source, ask->patience_ms, cancellable, error))
		return FALSE;
	/* As it is set now, and not when the source was loaded: without one, none of
	 * its hosts is asked anything; with one, those that ask for it are told. */
	if (axis_def_source_tells_contact(source->def, NULL)) {
		g_autofree gchar *contact = axis_books_contact(books);

		if (contact == NULL) {
			g_autofree gchar *why = no_contact(source);

			return fail(error, AXIS_BOOKS_ERROR_REFUSED, "%s", why);
		}
		if (!ask->bare && axis_def_source_tells_contact(source->def, ask->host))
			agent = axis_meta_contact_agent(contact);
	}
	if (!axis_http_origin_parse(address, &origin, NULL)) {
		g_set_error_literal(error, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CONFIG, "its host cannot be asked");
		return FALSE;
	}
	g_mutex_lock(&books->sources->lock);
	tuning = books->sources->tuning;
	g_mutex_unlock(&books->sources->lock);
	memset(&config, 0, sizeof(config));
	config.origin = &origin;
	config.traffic = AXIS_OUTBOUND_TRAFFIC_BOOK_SOURCE;
	config.public_only = TRUE;
	config.no_redirect = ask->bare || ask->redirect;
	/* It says what it is, and never that it is a browser. */
	config.user_agent = agent != NULL ? agent : "Axis";
	config.accept = ask->bare ? "" : "*/*";
	/* An address that the source gave is a place of its own: what is said of it
	 * is not said of the host that a person set. */
	config.peer = ask->bare ? ask->host : source->name;
	config.secret_name = "key";
	/* Never sent by this: it is blanked out of what is said. */
	config.token = source->key;
	config.cancellable = cancellable;
	config.max_bytes = ask->max_bytes;
	config.take = ask->take;
	config.take_data = ask->take_data;
	axis_books_source_deadlines(ask->what, &tuning, &config.timeout_ms, &config.idle_ms);
	ok = axis_http_get_full(&config, ask->path, NULL, body, response, error);
	axis_http_origin_clear(&origin);
	return ok;
}

/* ── What an answer means ───────────────────────────────────────── */

void
axis_books_source_fault_clear(AxisBooksSourceFault *fault)
{
	g_free(fault->text);
	memset(fault, 0, sizeof(*fault));
}

void
axis_books_source_fault_blank(
	const AxisBooksSource *source,
	AxisBooksSourceFault  *fault
){
	if (source != NULL && fault->text != NULL)
		fault->text = axis_books_source_without_key(source, fault->text);
}

gchar *
axis_books_source_without_key(
	const AxisBooksSource *source,
	gchar                 *text
){
	/* In any case of letters: a host that the source made of it is written
	 * small. */
	return source != NULL ? axis_http_blank_secret(text, source->key, 0, TRUE) : text;
}

static void
fault_set(
	AxisBooksSourceFault  *fault,
	const AxisBooksSource *source,
	const gchar           *reason,
	gint64                 rest_s,
	gchar                 *text
){
	g_free(fault->text);
	fault->release = reason == NULL && rest_s < 0;
	fault->here = FALSE;
	fault->counts = FALSE;
	fault->reason = reason;
	fault->rest_s = MAX(rest_s, 0);
	/* What the source said, or an address that it gave, may hold its key: it
	 * is in no text that is kept or logged. */
	fault->text = axis_books_source_without_key(source, text);
}

/* The release's own fault. */
#define RELEASE_FAULT NULL, -1

static gchar *
not_itself(
	const AxisBooksSource *source,
	const gchar           *host
){
	return g_strdup_printf("%s does not answer as %s does, and may be parked or seized.%s", host, source->name,
		source->def->host_setting ? " Set another host for it." : "");
}

/* What an answer to a search means: it asks for no file, so there is none
 * that could be unknown, whatever the definition says of such an answer to a
 * fetch. */
static AxisDefMeaning
search_means(AxisDefMeaning means)
{
	return means == AXIS_DEF_MEANS_FILE_UNKNOWN ? AXIS_DEF_MEANS_NOTHING : means;
}

/* The words of a meaning that the definition gives an answer. */
static gboolean
fault_of_meaning(
	const AxisBooksSource *source,
	AxisDefMeaning         means,
	AxisBooksSourceFault  *fault
){
	switch (means) {
	case AXIS_DEF_MEANS_KEY_REFUSED:
		fault_set(fault, source, "key", 0, g_strdup_printf("%s refused its key.%s", source->name, source->def->key_paid ?
			" It takes the key of a paid membership." : ""));
		return TRUE;
	case AXIS_DEF_MEANS_QUOTA_SPENT:
		fault_set(fault, source, "quota", source->def->quota_renews_s, g_strdup_printf("%s has no downloads left.", source->name));
		return TRUE;
	case AXIS_DEF_MEANS_FILE_UNKNOWN:
		fault_set(fault, source, RELEASE_FAULT, g_strdup_printf("%s does not have the file.", source->name));
		return TRUE;
	default:
		return FALSE;
	}
}

gboolean
axis_books_source_fault_of_answer(
	const AxisBooksSource  *source,
	const gchar            *host,
	AxisDefVerdict          verdict,
	AxisDefMeaning          means,
	AxisBooksSourceFault   *fault
){
	if (fault_of_meaning(source, means, fault))
		return TRUE;
	switch (verdict) {
	case AXIS_DEF_ANSWER_READ:
		return FALSE;
	case AXIS_DEF_ANSWER_CHALLENGE:
		fault_set(fault, source, "challenge", AXIS_BOOKS_SOURCE_REST_S, g_strdup_printf("%s answered with a browser challenge, "
			"which Axis does not pass.", source->name));
		return TRUE;
	default:
		fault_set(fault, source, "not_itself", AXIS_BOOKS_SOURCE_REST_S, not_itself(source, host));
		fault->counts = TRUE;
		return TRUE;
	}
}

void
axis_books_source_fault_of_page(
	const AxisBooksSource  *source,
	const gchar            *host,
	gboolean                bare,
	const gchar            *text,
	AxisBooksSourceFault   *fault
){
	AxisDefSourceSite site;
	g_autofree gchar *whose = NULL;

	axis_books_source_site(source, NULL, &site);
	if (fault_of_meaning(source, axis_def_source_meaning(&site, 200, text), fault))
		return;
	if (axis_def_is_challenge(text)) {
		(void)axis_books_source_fault_of_answer(source, host, AXIS_DEF_ANSWER_CHALLENGE, AXIS_DEF_MEANS_NOTHING, fault);
		return;
	}
	/* (An address that the source gave is not one that a person can set.) */
	whose = bare ? g_strdup_printf("%s sent Axis to %s for it.", source->name, host) : not_itself(source, host);
	fault_set(fault, source, "not_itself", AXIS_BOOKS_SOURCE_REST_S, g_strdup_printf("A page came in place of the file. %s", whose));
	fault->counts = TRUE;
}

void
axis_books_source_fault_of(
	const AxisBooksSource   *source,
	const gchar             *host,
	const AxisHttpResponse  *response,
	const GError            *failure,
	AxisBooksAskFor          what,
	gboolean                 reached,
	gboolean                 bare,
	AxisBooksSourceFault    *fault
){
	gboolean search = what == AXIS_BOOKS_ASK_SEARCH;
	AxisDefSourceSite site;
	g_autofree gchar *said = axis_http_scrub(failure->message, source->key, 300);
	guint status = g_error_matches(failure, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_STATUS) ? response->status : 0;

	axis_books_source_site(source, NULL, &site);
	if (response->challenged || (response->refusal != NULL && axis_def_is_challenge(response->refusal))) {
		(void)axis_books_source_fault_of_answer(source, host, AXIS_DEF_ANSWER_CHALLENGE, AXIS_DEF_MEANS_NOTHING, fault);
		return;
	}
	if (status > 0) {
		g_autofree gchar *start = response->refusal != NULL ? g_utf8_make_valid(response->refusal, -1) : NULL;
		AxisDefMeaning means = axis_def_source_meaning(&site, status, start);

		if (search)
			means = search_means(means);
		if (fault_of_meaning(source, means, fault))
			return;
	}
	if (status == 429 || (status == 503 && response->retry_after_s >= 0)) {
		fault_set(fault, source, "asked", CLAMP(response->retry_after_s >= 0 ? response->retry_after_s : AXIS_BOOKS_SOURCE_REST_S, 60,
			86400), g_strdup_printf("%s asked Axis to wait (it answered %u).", source->name, status));
	} else if (search && (status == 404 || status == 410)) {
		/* The page that every search asks for is not there: another site's. */
		fault_set(fault, source, "not_itself", AXIS_BOOKS_SOURCE_REST_S, not_itself(source, host));
	} else if (status == 404 || status == 410) {
		fault_set(fault, source, RELEASE_FAULT, g_strdup_printf("%s does not have the file (it answered %u).", source->name,
			status));
	} else if (status > 0) {
		fault_set(fault, source, "no_answer", AXIS_BOOKS_SOURCE_REST_S, bare ? g_strdup_printf("%s sent Axis to %s for the file, which "
			"answered %u.", source->name, host, status) : g_strdup_printf("%s answered %u.", source->name, status));
		fault->counts = TRUE;
	} else if (g_error_matches(failure, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_REDIRECT) && bare && !search) {
		/* The file server of the source's own choosing sends it on: that is its
		 * doing, and no other release would fare better. */
		g_autoptr(GUri) uri = response->location != NULL ? g_uri_parse(response->location, G_URI_FLAGS_PARSE_RELAXED, NULL) :
			NULL;
		g_autofree gchar *other = uri != NULL && g_uri_get_host(uri) != NULL ?
			axis_def_source_host_clean(g_uri_get_host(uri), NULL) : NULL;

		fault_set(fault, source, "no_answer", AXIS_BOOKS_SOURCE_REST_S, other != NULL ? g_strdup_printf("%s sent Axis to %s for the "
			"file, which sends it on to %s. Axis does not follow that, and nothing was fetched from there.", source->name, host,
			other) : g_strdup_printf("%s sent Axis to %s for the file, which sends it on elsewhere. Axis does not follow "
			"that, and nothing was fetched from there.", source->name, host));
		fault->counts = TRUE;
	} else if (g_error_matches(failure, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_REDIRECT)) {
		g_autoptr(GUri) uri = response->location != NULL ? g_uri_parse(response->location, G_URI_FLAGS_PARSE_RELAXED, NULL) :
			NULL;
		g_autofree gchar *other = uri != NULL && g_uri_get_host(uri) != NULL ?
			axis_def_source_host_clean(g_uri_get_host(uri), NULL) : NULL;

		if (search)
			fault_set(fault, source, "not_itself", AXIS_BOOKS_SOURCE_REST_S, not_itself(source, host));
		else
			fault_set(fault, source, RELEASE_FAULT, other != NULL ? g_strdup_printf("%s leads to %s, which is not one of its hosts. "
				"Nothing was fetched from there.", source->name, other) : g_strdup_printf("%s leads elsewhere, which Axis does "
				"not follow. Nothing was fetched from there.", source->name));
	} else if (g_error_matches(failure, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_TOO_LARGE)) {
		if (what == AXIS_BOOKS_ASK_FILE) {
			fault_set(fault, source, RELEASE_FAULT, g_strdup("The file is larger than the format profile takes."));
		} else {
			fault_set(fault, source, "not_itself", AXIS_BOOKS_SOURCE_REST_S, not_itself(source, host));
			fault->counts = !search;
		}
	} else {
		g_autofree gchar *down = axis_books_source_interface_problem();

		/* The outbound interface went down: Axis's own, and the source has
		 * done nothing. */
		if (down != NULL) {
			fault_set(fault, source, NULL, 0, response->status > 0 ? g_strdup_printf("The answer of %s broke off: %s.", source->name,
				down) : g_strdup_printf("Nothing was sent to %s: %s.", source->name, down));
			fault->here = TRUE;
			return;
		}
		/* An answer that broke off, or none to a request that it got, says
		 * something of what was asked for; a source that could not be reached
		 * at all says nothing. */
		g_autofree gchar *named = bare ? g_strdup_printf("%s sent Axis to %s for the file, ", source->name, host) : NULL;

		fault_set(fault, source, "no_answer", g_error_matches(failure, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_TIMEOUT) ?
			AXIS_BOOKS_SOURCE_SLOW_S : AXIS_BOOKS_SOURCE_REST_S, named != NULL ? g_strdup_printf(response->status > 0 ?
			"%sand its answer broke off: %s%s" : "%swhich could not be reached: %s%s", named, said,
			g_str_has_suffix(said, ".") ? "" : ".") : g_strdup_printf(response->status > 0 ?
			"The answer of %s broke off: %s%s" : "%s could not be reached: %s%s", source->name, said,
			g_str_has_suffix(said, ".") ? "" : "."));
		fault->counts = reached || response->sent || response->status > 0;
	}
}

void
axis_books_source_fault_of_address(
	const AxisBooksSource  *source,
	const gchar            *elsewhere,
	const gchar            *problem,
	AxisBooksSourceFault   *fault
){
	/* (What the source's own host answered: not what a person set.) */
	fault_set(fault, source, "no_answer", AXIS_BOOKS_SOURCE_REST_S, elsewhere != NULL ? g_strdup_printf("%s leads to %s, which is not "
		"one of its hosts. Nothing was fetched from there.", source->name, elsewhere) : g_strdup_printf("%s answered, and %s.",
		source->name, problem != NULL ? problem : "its answer gave an address of the file that cannot be used"));
	fault->counts = TRUE;
}

void
axis_books_source_deadlines(
	AxisBooksAskFor                what,
	const AxisBooksSourceTuning   *tuning,
	guint                         *timeout_ms,
	guint                         *idle_ms
){
	if (what == AXIS_BOOKS_ASK_FILE)
		*timeout_ms = tuning->file_ms > 0 ? tuning->file_ms : AXIS_BOOKS_SOURCE_FILE_MS;
	else
		*timeout_ms = tuning->page_ms > 0 ? tuning->page_ms : what == AXIS_BOOKS_ASK_SEARCH ? AXIS_BOOKS_SOURCE_SEARCH_MS :
			AXIS_BOOKS_SOURCE_STEP_MS;
	/* A page may take the whole of its time to begin; a file's server may be
	 * silent for a while only. */
	*idle_ms = tuning->idle_ms > 0 ? tuning->idle_ms : what == AXIS_BOOKS_ASK_FILE ? AXIS_BOOKS_SOURCE_IDLE_MS : *timeout_ms;
}

gboolean
axis_books_source_note(
	AxisBooks                   *books,
	const AxisBooksSource       *source,
	const AxisBooksSourceFault  *fault,
	GError                     **error
){
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *revision = int_text(source->revision);
	g_autofree gchar *rest = int_text(fault->rest_s);
	g_autofree gchar *text = axis_books_source_without_key(source, axis_download_text_clean(fault->text, 500));
	const gchar *params[5];

	/* Only what the source itself did: not the release's fault, the disk's or
	 * the outbound interface's. */
	if (fault->release || fault->here || fault->reason == NULL || text == NULL)
		return TRUE;
	params[0] = id;
	params[1] = fault->reason;
	params[2] = rest;
	params[3] = text;
	params[4] = revision;
	/* A rest in force that lasts as long, or without an end (a person's to
	 * end), stays, with its reason. */
	return axis_db_pool_exec(books->pool, "WITH rest AS (SELECT CASE WHEN $3::bigint = 0 THEN 'infinity'::timestamptz"
		" ELSE now() + $3::bigint * interval '1 second' END AS until)"
		" UPDATE book_source s SET rest_reason = $2::text, rest_until = rest.until, refusal = $4, refused_at = now(),"
		" updated_at = now() FROM rest WHERE s.id = $1::bigint AND s.revision = $5::integer"
		" AND (s.rest_until IS NULL OR s.rest_until <= now() OR s.rest_until < rest.until)", 5, params, NULL, error);
}

gboolean
axis_books_source_note_answer(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	GError                **error
){
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *revision = int_text(source->revision);
	const gchar *params[2];

	params[0] = id;
	params[1] = revision;
	return axis_db_pool_exec(books->pool, "UPDATE book_source SET rest_reason = NULL, rest_until = NULL"
		" WHERE id = $1::bigint AND revision = $2::integer AND rest_until <= now()", 2, params, NULL, error);
}

gboolean
axis_books_source_note_quota(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  left,
	gint64                  a_day,
	GError                **error
){
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *left_text = left >= 0 ? int_text(left) : NULL;
	g_autofree gchar *day_text = a_day >= 0 ? int_text(a_day) : NULL;
	g_autofree gchar *revision = int_text(source->revision);
	const gchar *params[4];

	if (left < 0 && a_day < 0)
		return TRUE;
	params[0] = id;
	params[1] = left_text;
	params[2] = day_text;
	params[3] = revision;
	if (!axis_db_pool_exec(books->pool, "UPDATE book_source SET quota_left = coalesce($2::integer, quota_left),"
	        " quota_day = coalesce($3::integer, quota_day), quota_read_at = now(), updated_at = now()"
	        " WHERE id = $1::bigint AND revision = $4::integer", 4, params, NULL, error))
		return FALSE;
	/* The last one of the day was given: no more is asked until it renews. */
	if (left == 0) {
		AxisBooksSourceFault fault;
		gboolean ok;

		memset(&fault, 0, sizeof(fault));
		(void)fault_of_meaning(source, AXIS_DEF_MEANS_QUOTA_SPENT, &fault);
		ok = axis_books_source_note(books, source, &fault, error);
		axis_books_source_fault_clear(&fault);
		return ok;
	}
	return TRUE;
}

/* ── A result's fields, as stored ───────────────────────────────── */

gchar *
axis_books_source_fields_text(GHashTable *fields)
{
	g_autoptr(JsonObject) object = json_object_new();
	g_autoptr(JsonNode) node = json_node_new(JSON_NODE_OBJECT);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	g_hash_table_iter_init(&iter, fields);
	while (g_hash_table_iter_next(&iter, &key, &value))
		json_object_set_string_member(object, key, value);
	json_node_set_object(node, object);
	return json_to_string(node, FALSE);
}

GHashTable *
axis_books_source_fields_read(const gchar *text)
{
	GHashTable *fields = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_autoptr(JsonNode) node = text != NULL ? json_from_string(text, NULL) : NULL;
	JsonObjectIter iter;
	const gchar *name;
	JsonNode *value;

	if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node))
		return fields;
	json_object_iter_init(&iter, json_node_get_object(node));
	while (json_object_iter_next(&iter, &name, &value)) {
		if (JSON_NODE_HOLDS_VALUE(value) && json_node_get_value_type(value) == G_TYPE_STRING)
			g_hash_table_replace(fields, g_strdup(name), g_strdup(json_node_get_string(value)));
	}
	return fields;
}

/* ── A book's search ────────────────────────────────────────────── */

static void
facts_free(AxisBooksSourceFacts *facts)
{
	g_free(facts->title);
	g_free(facts->authors);
	g_free(facts->language);
	g_free(facts->waits);
	g_free(facts);
}

gboolean
axis_books_sources_usable(
	AxisBooks  *books,
	gboolean   *usable,
	GError    **error
){
	g_autoptr(AxisDbResult) row = NULL;

	*usable = FALSE;
	/* (A source that only fetches by an MD5 is on, and finds nothing by
	 * itself: the search then has no part for it.) */
	if (!books->sources->registered)
		return TRUE;
	if (!axis_db_pool_exec(books->pool, "SELECT EXISTS (SELECT 1 FROM book_source WHERE enabled)", 0, NULL, &row, error))
		return FALSE;
	axis_db_result_get_boolean(row, 0, 0, usable);
	return TRUE;
}

/* ── The ways to a file ─────────────────────────────────────────── */

static void
way_free(AxisBooksSourceWay *way)
{
	g_free(way->why);
	g_free(way);
}

void
axis_books_source_ways_free(AxisBooksSourceWays *ways)
{
	if (ways == NULL)
		return;
	g_clear_pointer(&ways->ways, g_ptr_array_unref);
	g_clear_pointer(&ways->desks, g_ptr_array_unref);
	g_clear_pointer(&ways->failed, g_hash_table_unref);
	g_free(ways);
}

static void
add_way(
	AxisBooksSourceWays *ways,
	AxisBooksSource     *source
){
	AxisBooksSourceWay *way = g_new0(AxisBooksSourceWay, 1);

	way->source = source;
	way->ready = axis_books_source_ready(source, TRUE, &way->why, &way->until_us);
	g_ptr_array_add(ways->ways, way);
}

static gchar *
failed_key(
	gint64       source_id,
	const gchar *file_key
){
	return g_strdup_printf("%" G_GINT64_FORMAT " %s", source_id, file_key);
}

AxisBooksSourceWays *
axis_books_source_ways_new(
	AxisBooks        *books,
	AxisBooksSource  *own,
	const gchar      *file_key,
	gint64            use_id,
	GError          **error
){
	g_autoptr(AxisBooksSourceWays) ways = g_new0(AxisBooksSourceWays, 1);
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *use = int_text(use_id);
	g_autofree gchar *life = int_text(AXIS_BOOKS_SOURCE_BLAME_S);
	const gchar *params[3];
	guint i;

	ways->ways = g_ptr_array_new_with_free_func((GDestroyNotify)way_free);
	ways->failed = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	if (!axis_books_source_load(books, "s.enabled", NULL, &ways->desks, error))
		return NULL;
	for (i = 0; i < ways->desks->len; i++) {
		AxisBooksSource *desk = g_ptr_array_index(ways->desks, i);

		/* (One that cannot be used is no way at all, and IRC takes no MD5.) */
		if (desk->problem == NULL && desk->def != NULL && desk->def->takes_md5)
			add_way(ways, desk);
	}
	add_way(ways, own);
	params[0] = file_key;
	params[1] = use;
	params[2] = life;
	if (!axis_db_pool_exec(books->pool, "SELECT DISTINCT w.source_id, w.file_key FROM book_source_way w JOIN book_source s"
	        " ON s.id = w.source_id AND s.revision = w.revision WHERE w.fault = 'release'"
	        " AND w.ended_at > now() - $3::integer * interval '1 second' AND w.ended_at <= now()"
	        " AND (w.file_key = $1::text OR w.file_key IN (SELECT file_key FROM book_source_release"
	        "  WHERE use_id = $2::bigint))", 3, params, &rows, error))
		return NULL;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++)
		g_hash_table_add(ways->failed, failed_key(row_int(rows, i, 0, 0), axis_db_result_get_text(rows, i, 1)));
	return g_steal_pointer(&ways);
}

/* Whether the @i-th way takes @file_key at all, and (*@failed) whether it
 * failed by the release's fault. */
static gboolean
way_takes(
	const AxisBooksSourceWays *ways,
	guint                      i,
	const gchar               *file_key,
	gboolean                  *failed
){
	const AxisBooksSourceWay *way = g_ptr_array_index(ways->ways, i);
	g_autofree gchar *key = failed_key(way->source->id, file_key);

	*failed = g_hash_table_contains(ways->failed, key);
	return i + 1 == ways->ways->len || g_str_has_prefix(file_key, "md5:");
}

gboolean
axis_books_source_ways_count(
	const AxisBooksSourceWays *ways,
	guint                      way,
	const gchar               *file_key
){
	gboolean failed = FALSE;
	gboolean other = FALSE;
	guint i;

	if (!way_takes(ways, way, file_key, &failed))
		return FALSE;
	for (i = 0; failed && i < ways->ways->len; i++) {
		gboolean too = FALSE;

		if (way_takes(ways, i, file_key, &too) && !too)
			other = TRUE;
	}
	return !other;
}

gboolean
axis_books_source_ways_ready(
	const AxisBooksSourceWays  *ways,
	const gchar                *file_key,
	const gchar               **why,
	gint64                     *until_us
){
	const AxisBooksSourceWay *first = NULL;
	guint i;

	*why = NULL;
	*until_us = 0;
	for (i = 0; i < ways->ways->len; i++) {
		const AxisBooksSourceWay *way = g_ptr_array_index(ways->ways, i);

		if (!axis_books_source_ways_count(ways, i, file_key))
			continue;
		if (way->ready)
			return TRUE;
		/* The one that can first; the source's own word when none says when. */
		if (first == NULL || (way->until_us > 0 ? first->until_us == 0 || way->until_us < first->until_us :
		    first->until_us == 0))
			first = way;
	}
	if (first != NULL) {
		*why = first->why;
		*until_us = first->until_us;
	}
	return FALSE;
}

/* What tells @result's file from another of the source's, at every search:
 * a checksum that the source states, or one of its own lasting name of it.
 * Never of anything else it says, which may change from search to search. */
static gchar *
file_key_of(const AxisDefSourceResult *result)
{
	g_autofree gchar *sum = NULL;

	if (result->md5 != NULL)
		return g_strconcat("md5:", result->md5, NULL);
	if (result->sha1 != NULL)
		return g_strconcat("sha1:", result->sha1, NULL);
	if (result->sha256 != NULL)
		return g_strconcat("sha256:", result->sha256, NULL);
	sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, result->id != NULL ? result->id : "", -1);
	return g_strconcat("id:", sum, NULL);
}

gboolean
axis_books_source_take_result(AxisDefSourceResult *result)
{
	if (result->format != NULL) {
		AxisBookFormat format = AXIS_BOOK_FORMAT_NONE;

		if (!axis_book_format_from_name(result->format, &format))
			return FALSE;
		g_free(result->format);
		result->format = g_strdup(axis_book_format_name(format));
	}
	if (result->language != NULL && axis_release_book_language(result->language) != NULL) {
		const gchar *code = axis_release_book_language(result->language);

		g_free(result->language);
		result->language = g_strdup(code);
	}
	return TRUE;
}

/* What a search found, stored for its use, in one transaction; *@problem
 * when the source was switched off or changed since it was asked: what an
 * old host or definition found is not kept. */
static gboolean
store_results(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  use_id,
	const GPtrArray        *results,
	gchar                 **problem,
	GError                **error
){
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *use = int_text(use_id);
	g_autoptr(GHashTable) kept = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(AxisDbResult) held = NULL;
	AxisDbConn *conn = axis_db_pool_acquire(books->pool, error);
	const gchar *lock[1];
	gboolean ok;
	guint i;

	if (conn == NULL)
		return FALSE;
	lock[0] = id;
	ok = axis_db_conn_begin(conn, error) && axis_db_conn_exec(conn, "SELECT enabled, revision FROM book_source"
		" WHERE id = $1::bigint FOR UPDATE", 1, lock, &held, error);
	if (ok)
		*problem = gone_text(source, held);
	for (i = 0; ok && *problem == NULL && i < results->len; i++) {
		AxisDefSourceResult *result = g_ptr_array_index(results, i);
		g_autofree gchar *file_key = file_key_of(result);
		g_autofree gchar *tail = NULL;
		g_autofree gchar *name = NULL;
		g_autofree gchar *year = result->year > 0 ? int_text(result->year) : NULL;
		g_autofree gchar *size = result->size_bytes >= 0 ? int_text(result->size_bytes) : NULL;
		g_autofree gchar *fields = axis_books_source_fields_text(result->fields);
		const gchar *params[15];

		if (!axis_books_source_take_result(result))
			continue;
		/* (Two requests of one search, by words and by ISBN, find a file
		 * twice.) */
		if (!g_hash_table_add(kept, g_strdup(file_key)))
			continue;
		tail = g_strdup_printf("%.40s %.8s", source->definition_id, strchr(file_key, ':') + 1);
		name = axis_def_source_result_name(result, tail);
		params[0] = id;
		params[1] = use;
		params[2] = name;
		params[3] = result->title;
		params[4] = result->authors;
		params[5] = year;
		params[6] = result->language;
		params[7] = result->format;
		params[8] = size;
		params[9] = result->md5;
		params[10] = result->sha1;
		params[11] = result->sha256;
		params[12] = result->isbn;
		params[13] = fields;
		params[14] = file_key;
		ok = axis_db_conn_exec(conn, "INSERT INTO book_source_release (source_id, use_id, name, title, authors, year,"
			" language, format, size_bytes, md5, sha1, sha256, isbn, fields, file_key) VALUES ($1::bigint, $2::bigint, $3, $4,"
			" $5, $6::integer, $7, $8, $9::bigint, $10, $11, $12, $13, $14::jsonb, $15)", 15, params, NULL, error);
	}
	if (ok && *problem == NULL) {
		const gchar *params[2];

		params[0] = use;
		params[1] = id;
		ok = axis_db_conn_exec(conn, "UPDATE book_source_use SET answered = true WHERE id = $1::bigint", 1, params, NULL,
			error) &&
			/* It answers again. */
			axis_db_conn_exec(conn, "UPDATE book_source SET rest_reason = NULL, rest_until = NULL WHERE id = $1::bigint"
				" AND rest_until <= now()", 1, params + 1, NULL, error);
	}
	ok = ok && axis_db_conn_commit(conn, error);
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(books->pool, conn);
	return ok;
}

/* After a failure of Axis's own (its disk, its outbound interface) every
 * release of a direct source waits an hour, unless one was fetched since:
 * *@waits (nullable) with the reason and *@until_us. */
static gboolean
held_here(
	AxisBooks  *books,
	gchar     **waits,
	gint64     *until_us,
	GError    **error
){
	g_autofree gchar *hold = int_text(AXIS_BOOKS_SOURCE_HOLD_S);
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[1];

	*waits = NULL;
	*until_us = 0;
	params[0] = hold;
	if (!axis_db_pool_exec(books->pool, "SELECT h.message, " US("h.finished_at + $1::integer * interval '1 second'")
	        " FROM book_source_fetch h WHERE h.fault = 'here' AND h.finished_at > now() - $1::integer * interval '1 second'"
	        " AND h.finished_at <= now() AND NOT EXISTS (SELECT 1 FROM book_source_fetch f WHERE f.state = 'fetched'"
	        "  AND f.finished_at > h.finished_at AND f.finished_at <= now()) ORDER BY h.finished_at DESC LIMIT 1", 1, params,
	        &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0) {
		g_autofree gchar *when = NULL;

		*until_us = row_int(row, 0, 1, 0);
		when = axis_books_source_when_text(*until_us);
		*waits = g_strdup_printf("%s No file is fetched from a direct source before %s.", axis_db_result_get_text(row, 0, 0),
			when);
	}
	return TRUE;
}

/* Has @fact wait for @text until @until_us (0: not known), when that is
 * later than what it waits for already. */
static void
fact_waits(
	AxisBooksSourceFacts *fact,
	const gchar          *text,
	gint64                until_us
){
	if (fact->waits != NULL && (fact->waits_until_us == 0 || (until_us > 0 && until_us <= fact->waits_until_us)))
		return;
	g_free(fact->waits);
	fact->waits = g_strdup(text);
	fact->waits_until_us = until_us;
}

/* The releases of one use, into @result and @facts. */
static gboolean
load_results(
	AxisBooks                *books,
	AxisBooksSource          *source,
	gint64                    use_id,
	AxisIndexerSearchResult  *result,
	GHashTable               *facts,
	guint                    *n,
	GError                  **error
){
	g_autofree gchar *use = int_text(use_id);
	g_autofree gchar *counted = int_text(AXIS_BOOKS_SOURCE_COUNTED_S);
	g_autofree gchar *hold = int_text(AXIS_BOOKS_SOURCE_HOLD_S);
	g_autofree gchar *here = NULL;
	g_autofree gchar *rests = NULL;
	g_autoptr(AxisBooksSourceWays) ways = NULL;
	g_autoptr(AxisBooksIrcBots) bots = NULL;
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[3];
	gint64 here_until = 0;
	gint64 rests_until = 0;
	gboolean ready = TRUE;
	guint i;

	*n = 0;
	params[0] = use;
	params[1] = counted;
	params[2] = hold;
	/* With how its last fetch ended, whichever way that went: a release
	 * whose file was not to be had a while ago waits. */
	if (!axis_db_pool_exec(books->pool, "SELECT r.id, r.name, r.title, r.authors, r.language, r.format, r.size_bytes, r.isbn,"
	        " r.file_key, l.message, " US("l.until") ", r.fields::text FROM book_source_release r JOIN book_source s ON s.id = r.source_id"
	        " LEFT JOIN LATERAL (SELECT f.fault, f.message, f.finished_at + CASE WHEN f.counted THEN $2::integer"
	        "  ELSE $3::integer END * interval '1 second' AS until FROM book_source_fetch f WHERE f.source_id = r.source_id"
	        "  AND f.file_key = r.file_key AND f.revision = s.revision AND f.state IN ('fetched', 'failed')"
	        "  AND f.finished_at <= now() ORDER BY f.finished_at DESC, f.id DESC LIMIT 1) l"
	        " ON l.fault IN ('source', 'here') AND l.until > now()"
	        " WHERE r.use_id = $1::bigint ORDER BY r.id", 3, params, &rows, error))
		return FALSE;
	if (axis_db_result_get_n_rows(rows) == 0)
		return TRUE;
	/* An HTTPS source's files by their ways, IRC's by the bots that list them. */
	if (source->irc) {
		bots = axis_books_irc_bots_new(books, source->id, error);
		ready = axis_books_source_ready(source, TRUE, &rests, &rests_until);
	} else {
		ways = axis_books_source_ways_new(books, source, NULL, use_id, error);
	}
	if ((ways == NULL && bots == NULL) || !held_here(books, &here, &here_until, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		AxisIndexerRelease *release = axis_indexer_release_new();
		AxisBooksSourceFacts *fact = g_new0(AxisBooksSourceFacts, 1);
		gint64 *key = g_new0(gint64, 1);
		const gchar *failed = axis_db_result_get_text(rows, i, 9);
		const gchar *why = NULL;
		gint64 until = 0;

		*key = row_int(rows, i, 0, 0);
		release->id = *key;
		release->name = g_strdup(axis_db_result_get_text(rows, i, 1));
		release->size_bytes = row_int(rows, i, 6, -1);
		release->protocol = AXIS_DOWNLOAD_DIRECT;
		release->indexer_name = g_strdup(source->name);
		release->seeders = -1;
		release->leechers = -1;
		release->grabs = -1;
		/* Every result of a source of books is one. */
		release->n_categories = 1;
		release->categories[0] = AXIS_INDEXER_CATEGORY_EBOOKS;
		release->isbn = g_strdup(axis_db_result_get_text(rows, i, 7));
		g_ptr_array_add(result->releases, release);
		fact->title = g_strdup(axis_db_result_get_text(rows, i, 2));
		fact->authors = g_strdup(axis_db_result_get_text(rows, i, 3));
		fact->language = g_strdup(axis_db_result_get_text(rows, i, 4));
		(void)axis_book_format_from_name(axis_db_result_get_text(rows, i, 5) != NULL ?
			axis_db_result_get_text(rows, i, 5) : "", &fact->format);
		/* What it waits for: the one that lasts longest. */
		if (ways != NULL && !axis_books_source_ways_ready(ways, axis_db_result_get_text(rows, i, 8), &why, &until))
			fact_waits(fact, why != NULL ? why : "no source can give it.", until);
		if (!ready)
			fact_waits(fact, rests, rests_until);
		if (bots != NULL) {
			g_autoptr(GHashTable) fields = axis_books_source_fields_read(axis_db_result_get_text(rows, i, 11));
			g_autofree gchar *held = NULL;

			if (!axis_books_irc_bots_ready(bots, axis_db_result_get_text(rows, i, 8), fields, &held, &until))
				fact_waits(fact, held, until);
		}
		if (failed != NULL) {
			gint64 again = row_int(rows, i, 10, 0);
			g_autofree gchar *when = axis_books_source_when_text(again);
			g_autofree gchar *text = g_strdup_printf("%s This release is not tried again before %s.", failed, when);

			fact_waits(fact, text, again);
		}
		if (here != NULL)
			fact_waits(fact, here, here_until);
		g_hash_table_replace(facts, key, fact);
		(*n)++;
	}
	return TRUE;
}

/* A search of this book at @source a moment ago, whose releases are still
 * there. */
static gboolean
recent_use(
	AxisBooks              *books,
	const AxisBooksSource  *source,
	gint64                  book_id,
	gint64                 *use_id,
	GError                **error
){
	g_autofree gchar *id = int_text(source->id);
	g_autofree gchar *book = int_text(book_id);
	g_autofree gchar *life = int_text(AXIS_BOOKS_SOURCE_REUSE_S);
	g_autoptr(AxisDbResult) row = NULL;
	const gchar *params[3];

	*use_id = 0;
	params[0] = id;
	params[1] = book;
	params[2] = life;
	if (!axis_db_pool_exec(books->pool, "SELECT u.id FROM book_source_use u"
	        " WHERE u.source_id = $1::bigint AND u.kind = 'search' AND u.answered AND u.book_id = $2::bigint"
	        " AND u.used_at > now() - $3::integer * interval '1 second' AND u.used_at <= now()"
	        " ORDER BY u.id DESC LIMIT 1", 3, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) > 0)
		*use_id = row_int(row, 0, 0, 0);
	return TRUE;
}

/* A use that came to nothing: no request was sent. */
static gboolean
give_back(
	AxisBooks  *books,
	gint64      use_id,
	GError    **error
){
	g_autofree gchar *use = int_text(use_id);
	const gchar *params[1];

	params[0] = use;
	return axis_db_pool_exec(books->pool, "DELETE FROM book_source_use WHERE id = $1::bigint", 1, params, NULL, error);
}

/* Asks @source, and stores what it found for @use_id; *@problem when it
 * gave nothing that can be read, or was passed over.  @patience_ms: how long
 * the search may still wait for others; what its own requests wait for each
 * other is beside it. */
static gboolean
ask_source(
	AxisBooks        *books,
	AxisBooksSource  *source,
	gint64            use_id,
	const gchar      *title,
	const gchar      *author,
	const gchar      *isbn,
	gint64            patience_ms,
	GCancellable     *cancellable,
	gchar           **problem,
	GError          **error
){
	g_autoptr(GPtrArray) results = g_ptr_array_new_with_free_func((GDestroyNotify)axis_def_source_result_free);
	g_autoptr(AxisDefSourceSearch) search = NULL;
	g_autoptr(GPtrArray) hosts = NULL;
	AxisBooksSourceFault fault;
	AxisDefSourceSite site;
	gboolean bad = FALSE;
	gboolean ok = TRUE;
	guint i;

	memset(&fault, 0, sizeof(fault));
	axis_books_source_site(source, cancellable, &site);
	hosts = axis_def_source_site_hosts(&site);
	search = axis_def_source_search_new(&site, title, author, isbn, problem);
	if (search == NULL)
		return TRUE;
	for (i = 0; !bad && i < axis_def_source_search_n_requests(search); i++) {
		g_autoptr(GBytes) body = NULL;
		g_autoptr(GError) failure = NULL;
		g_autofree gchar *why = NULL;
		AxisDefMeaning means = AXIS_DEF_MEANS_NOTHING;
		AxisHttpResponse response;
		AxisBooksSourceAsk ask;
		AxisDefVerdict verdict;
		const gchar *host = g_ptr_array_index(hosts, 0);

		memset(&ask, 0, sizeof(ask));
		ask.what = AXIS_BOOKS_ASK_SEARCH;
		ask.host = host;
		ask.path = axis_def_source_search_path(search, i);
		ask.max_bytes = AXIS_HTTP_DEFAULT_MAX_BYTES;
		if (i > 0)
			patience_ms += (gint64)source->wait_s * 1000;
		ask.patience_ms = &patience_ms;
		if (!axis_books_source_ask(books, source, &ask, cancellable, &body, &response, &failure)) {
			if (g_error_matches(failure, AXIS_BOOKS_ERROR, AXIS_BOOKS_ERROR_REFUSED)) {
				/* Its turn comes too late, or it is not to be asked any more. */
				axis_http_response_clear(&response);
				*problem = g_strdup(failure->message);
				return i > 0 || give_back(books, use_id, error);
			}
			if (g_error_matches(failure, AXIS_HTTP_ERROR, AXIS_HTTP_ERROR_CANCELLED)) {
				axis_http_response_clear(&response);
				return cancelled(error);
			}
			if (failure->domain != AXIS_HTTP_ERROR) {
				axis_http_response_clear(&response);
				g_propagate_error(error, g_steal_pointer(&failure));
				return FALSE;
			}
			axis_books_source_fault_of(source, host, &response, failure, AXIS_BOOKS_ASK_SEARCH, i > 0, FALSE, &fault);
			bad = TRUE;
		} else {
			verdict = axis_def_source_search_read(search, i, g_bytes_get_data(body, NULL), g_bytes_get_size(body), results,
				&means, &why);
			if (why != NULL) {
				g_autofree gchar *said = axis_books_source_without_key(source, g_strdup(why));

				g_debug("books: %s: %s", source->name, said);
			}
			bad = axis_books_source_fault_of_answer(source, host, verdict, search_means(means), &fault);
		}
		axis_http_response_clear(&response);
	}
	if (bad) {
		/* Never "nothing found". */
		*problem = g_strdup(fault.text);
		g_message("books: the direct source %s: %s", source->name, fault.text);
		ok = axis_books_source_note(books, source, &fault, error);
	} else {
		ok = store_results(books, source, use_id, results, problem, error);
	}
	axis_books_source_fault_clear(&fault);
	return ok;
}

/* "Public Shelf: ..." without its name in front again: a part of a search
 * is said after the source's name. */
static gchar *
part_problem(
	const AxisBooksSource *source,
	const gchar           *text
){
	gsize n = strlen(source->name);
	const gchar *rest = g_str_has_prefix(text, source->name) && text[n] == ' ' ? text + n + 1 : text;
	gchar *said = g_strdup(rest);

	if (g_str_has_suffix(said, "."))
		said[strlen(said) - 1] = '\0';
	return said;
}

gboolean
axis_books_sources_search(
	AxisBooks                 *books,
	gint64                     book_id,
	const gchar               *title,
	const gchar               *author,
	const gchar               *isbn,
	gboolean                   by_hand,
	gboolean                   person,
	GCancellable              *cancellable,
	AxisIndexerSearchResult  **result_out,
	GHashTable               **facts_out,
	GError                   **error
){
	g_autoptr(AxisIndexerSearchResult) result = g_new0(AxisIndexerSearchResult, 1);
	g_autoptr(GHashTable) facts = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, (GDestroyNotify)facts_free);
	g_autoptr(GPtrArray) sources = NULL;
	AxisBooksSourceLink link;
	gboolean ok = TRUE;
	guint i;

	*result_out = NULL;
	*facts_out = NULL;
	result->releases = g_ptr_array_new_with_free_func((GDestroyNotify)axis_indexer_release_free);
	result->parts = g_ptr_array_new_with_free_func((GDestroyNotify)axis_indexer_search_part_free);
	result->n_indexers = -1;
	if (!axis_books_source_load(books, "s.enabled", NULL, &sources, error))
		return FALSE;
	axis_books_source_link(books, cancellable, &link);
	for (i = 0; ok && i < sources->len; i++) {
		AxisBooksSource *source = g_ptr_array_index(sources, i);
		AxisIndexerSearchPart *part;
		g_autofree gchar *why = NULL;
		gint64 until = 0;
		gint64 use_id = 0;

		if (source->def != NULL && source->def->takes_md5)
			continue;
		part = g_new0(AxisIndexerSearchPart, 1);
		part->name = g_strdup(source->name);
		part->kind = g_strdup(AXIS_BOOKS_DIRECT_KIND_NAME);
		part->mode = AXIS_INDEXER_BY_TEXT;
		g_ptr_array_add(result->parts, part);
		/* IRC is asked in the background, and answers from the list it kept. */
		if (source->irc) {
			ok = axis_books_irc_search(books, source, book_id, by_hand, person, part, &use_id, error) &&
				(use_id == 0 || load_results(books, source, use_id, result, facts, &part->n_releases, error));
			continue;
		}
		ok = recent_use(books, source, book_id, &use_id, error);
		if (!ok)
			break;
		if (use_id > 0) {
			part->cached = TRUE;
		} else if (!axis_books_source_ready(source, FALSE, &why, &until)) {
			part->problem = part_problem(source, why);
			continue;
		} else {
			g_autofree gchar *problem = NULL;
			gint64 patience_ms = AXIS_BOOKS_SOURCE_PATIENCE_MS;

			ok = axis_books_source_reserve(books, source, FALSE, book_id, &patience_ms, link.both, &use_id, &why, error) &&
				(why != NULL || ask_source(books, source, use_id, title, author, isbn, patience_ms, link.both, &problem,
				error));
			if (!ok)
				break;
			if (why != NULL || problem != NULL) {
				part->problem = part_problem(source, why != NULL ? why : problem);
				continue;
			}
		}
		part->asked = TRUE;
		ok = load_results(books, source, use_id, result, facts, &part->n_releases, error);
	}
	axis_books_source_unlink(&link);
	if (!ok)
		return FALSE;
	*result_out = g_steal_pointer(&result);
	*facts_out = g_steal_pointer(&facts);
	return TRUE;
}

/* ── A release ──────────────────────────────────────────────────── */

gboolean
axis_books_sources_reference(
	AxisBooks  *books,
	gint64      release_id,
	gchar     **reference,
	gboolean   *expired,
	gchar     **problem,
	GError    **error
){
	g_autofree gchar *id = int_text(release_id);
	g_autofree gchar *life = int_text(AXIS_BOOKS_SOURCE_KEEP_S);
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisBooksSource) source = NULL;
	g_autoptr(AxisBooksSourceWays) ways = NULL;
	const gchar *file_key;
	const gchar *why = NULL;
	const gchar *params[2];
	gint64 until = 0;

	*reference = NULL;
	*expired = FALSE;
	*problem = NULL;
	params[0] = id;
	params[1] = life;
	if (!axis_db_pool_exec(books->pool, "SELECT source_id, file_key, fields::text FROM book_source_release WHERE id = $1::bigint"
	        " AND found_at > now() - $2::integer * interval '1 second'", 2, params, &row, error))
		return FALSE;
	if (axis_db_result_get_n_rows(row) == 0 || !load_one(books, row_int(row, 0, 0, 0), &source, error)) {
		if (error != NULL && *error != NULL)
			return FALSE;
		*expired = TRUE;
		*problem = g_strdup("its search has expired: search again.");
		return TRUE;
	}
	if (source == NULL) {
		*expired = TRUE;
		*problem = g_strdup("its direct source was removed.");
		return TRUE;
	}
	/* What a source that is off listed is not fetched, not even by its MD5
	 * from another. */
	if (!source->enabled)
		return !axis_books_source_ready(source, TRUE, problem, &until);
	file_key = axis_db_result_get_text(row, 0, 1);
	/* A file of IRC's: while the source can ask for one, and one of its bots may
	 * be asked. */
	if (source->irc) {
		g_autoptr(AxisBooksIrcBots) bots = NULL;
		g_autoptr(GHashTable) fields = axis_books_source_fields_read(axis_db_result_get_text(row, 0, 2));

		if (!axis_books_source_ready(source, TRUE, problem, &until))
			return TRUE;
		bots = axis_books_irc_bots_new(books, source->id, error);
		if (bots == NULL)
			return FALSE;
		if (axis_books_irc_bots_ready(bots, file_key, fields, problem, &until))
			*reference = g_strdup_printf("book-%" G_GINT64_FORMAT, release_id);
		return TRUE;
	}
	/* By its MD5 through another source first, when one can; else its own. */
	ways = axis_books_source_ways_new(books, source, file_key, 0, error);
	if (ways == NULL)
		return FALSE;
	if (axis_books_source_ways_ready(ways, file_key, &why, &until))
		*reference = g_strdup_printf("book-%" G_GINT64_FORMAT, release_id);
	else
		*problem = g_strdup(why != NULL ? why : "no source can give it now.");
	return TRUE;
}

gboolean
axis_books_sources_live(
	AxisBooks     *books,
	const GArray  *ids,
	GHashTable   **live,
	GError       **error
){
	g_autoptr(GString) list = g_string_new("{");
	g_autofree gchar *life = int_text(AXIS_BOOKS_SOURCE_KEEP_S);
	g_autoptr(AxisDbResult) rows = NULL;
	const gchar *params[2];
	guint i;

	*live = NULL;
	for (i = 0; i < ids->len; i++)
		g_string_append_printf(list, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(list, '}');
	params[0] = list->str;
	params[1] = life;
	if (!axis_db_pool_exec(books->pool, "SELECT r.id FROM book_source_release r JOIN book_source s ON s.id = r.source_id"
	        " WHERE r.id = ANY ($1::bigint[]) AND s.enabled AND r.found_at > now() - $2::integer * interval '1 second'", 2,
	        params, &rows, error))
		return FALSE;
	*live = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	for (i = 0; i < axis_db_result_get_n_rows(rows); i++) {
		gint64 *id = g_new0(gint64, 1);

		*id = row_int(rows, i, 0, 0);
		g_hash_table_add(*live, id);
	}
	return TRUE;
}
