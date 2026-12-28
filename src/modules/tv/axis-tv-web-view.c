/*
 * axis-tv-web-view.c - the TV module's pages
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET /series                 the series as posters, each with how
 *                               complete it is and its worst state
 *                               (?state=<name> filters)
 *   GET /series/:id             a series: its facts, its seasons (each a
 *                               <details> with its monitoring and counts),
 *                               the episodes of the one that is open, its
 *                               history (?season=N opens that season,
 *                               ?episode=ID the one that holds it; else the
 *                               latest)
 *   GET /series/:id/season/:n   a season's episodes, fetched by htmx when it
 *                               is opened (else the page with it open)
 *   GET /series/:id/releases    the latest search of an episode
 *                               (?episode=ID) or a season (?season=N): every
 *                               release with its verdict, its reasons and
 *                               what it holds; the blocklist
 *   GET /series/calendar        the episodes of the last week and the next
 *                               two, by the day they air
 *   GET /series/wanted          the episodes wanted or needing attention
 *                               (?state=attention, &reason=<kind>: one
 *                               reason's; ?series=ID: one series'; ?q=:
 *                               the series whose name contains it)
 *   POST /series/wanted/unmonitor  stop monitoring the ticked episodes, or
 *                               every one of a reason the page listed (an
 *                               administrator's; axis-web-unmonitor.h)
 *   GET /series/history         what happened to every series
 *
 * Everything that came from a provider, an indexer or a client is set as
 * text.  Every form posts with the session's CSRF field and is drawn for
 * administrators only.
 */

#include "modules/tv/axis-tv-web.h"

#include <string.h>

#include "web/axis-web-arr.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-back.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-manual.h"
#include "web/axis-web-meta-private.h"
#include "web/axis-web-notice.h"
#include "web/axis-web-picks.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-titles.h"
#include "web/axis-web-title-files.h"
#include "web/axis-web-unmonitor.h"
#include "web/axis-web-action-row.h"
#include "core/axis-size.h"
#include "release/axis-release.h"

#define ADD axis_web_storage_add

/* ── Small pieces ───────────────────────────────────────────────── */

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxHeading *h = level == 1 ? htmx_h1_new() : level == 2 ? htmx_h2_new() : htmx_h3_new();

	htmx_node_set_text_content(HTMX_NODE(h), text);
	return HTMX_NODE(h);
}

static HtmxNode *
cell_text(const gchar *text)
{
	return HTMX_NODE(htmx_td_new_with_text(text != NULL ? text : ""));
}

static HtmxNode *
cell_node(HtmxNode *node)
{
	HtmxTd *cell = htmx_td_new();

	if (node != NULL)
		ADD(cell, node);
	return HTMX_NODE(cell);
}

static HtmxNode *
cell_time(gint64 us)
{
	g_autofree gchar *text = axis_web_format_time(us, "");

	return cell_text(text);
}

static HtmxNode *
bdi_text(const gchar *text)
{
	HtmxBdi *bdi = htmx_bdi_new();

	htmx_node_set_text_content(HTMX_NODE(bdi), text != NULL ? text : "");
	return HTMX_NODE(bdi);
}

static HtmxNode *
link_text(
	const gchar *href,
	const gchar *text
){
	HtmxA *link = htmx_a_new_with_href(href);

	ADD(link, bdi_text(text));
	return HTMX_NODE(link);
}

/* A one-button form posting to @action with hidden fields (name, value
 * pairs ended by %NULL). */
static HtmxNode *
button_form(
	HtmxRequest *request,
	const gchar *action,
	const gchar *label,
	const gchar *css,
	...
) G_GNUC_NULL_TERMINATED;

static HtmxNode *
button_form(
	HtmxRequest *request,
	const gchar *action,
	const gchar *label,
	const gchar *css,
	...
){
	HtmxNode *form = axis_web_auth_post_form(request, action);
	const gchar *name;
	va_list ap;

	htmx_element_add_class(HTMX_ELEMENT(form), "film-button");
	va_start(ap, css);
	while ((name = va_arg(ap, const gchar *)) != NULL) {
		const gchar *value = va_arg(ap, const gchar *);

		ADD(form, axis_web_auth_hidden(name, value));
	}
	va_end(ap);
	ADD(form, axis_web_auth_button(label, css));
	return form;
}

static HtmxNode *
check_field(
	const gchar *id,
	const gchar *label_text,
	const gchar *name,
	gboolean     checked
){
	HtmxDiv *div = htmx_div_new();
	HtmxInput *input = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *label = htmx_label_new_for(id);

	htmx_element_add_class(HTMX_ELEMENT(div), "field-check");
	htmx_input_set_name(input, name);
	htmx_input_set_value(input, "yes");
	htmx_element_set_id(HTMX_ELEMENT(input), id);
	if (checked)
		htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(label), label_text);
	ADD(div, input);
	ADD(div, label);
	return HTMX_NODE(div);
}

static HtmxNode *
tab_item(
	const gchar *href,
	const gchar *label,
	guint        count,
	gboolean     current
){
	HtmxLi *item = htmx_li_new();
	HtmxA *link = htmx_a_new_with_href(href);
	HtmxSpan *text = htmx_span_new();
	HtmxSpan *figure = htmx_span_new();
	g_autofree gchar *number = g_strdup_printf("%u", count);

	if (current) {
		htmx_element_add_class(HTMX_ELEMENT(link), "current");
		htmx_element_set_attribute(HTMX_ELEMENT(link), "aria-current", "page");
	}
	htmx_node_set_text_content(HTMX_NODE(text), label);
	htmx_element_add_class(HTMX_ELEMENT(figure), "tab-count");
	htmx_node_set_text_content(HTMX_NODE(figure), number);
	ADD(link, text);
	ADD(link, figure);
	ADD(item, link);
	return HTMX_NODE(item);
}

/* An episode's quality, its size on disk and its copies: "WEB-DL 1080p,
 * 1.2 GiB", "Unknown, 2 copies". */
static gchar *
quality_text(const AxisTvEpisode *e)
{
	GString *text;

	if (e->n_files == 0)
		return g_strdup("");
	text = g_string_new(e->file_quality != AXIS_QUALITY_UNKNOWN ? axis_quality_label(e->file_quality) :
		e->file_resolution != AXIS_RELEASE_RESOLUTION_NONE ? axis_quality_unknown_source_label(e->file_resolution) :
		"Unknown");
	if (e->files_size > 0) {
		g_autofree gchar *size = axis_size_format((guint64)e->files_size);

		g_string_append_printf(text, ", %s", size);
	}
	if (e->n_files > 1)
		g_string_append_printf(text, ", %u copies", e->n_files);
	return g_string_free(text, FALSE);
}

static HtmxNode *
unplaced_card(const AxisTvDiskDetail *detail);

static HtmxNode *
folders_card(const AxisTvDiskDetail *detail);

/* ── Reading every series with its episodes ─────────────────────── */

typedef struct
{
	GPtrArray   *series;	/* AxisTvSeries */
	GPtrArray   *episodes;	/* AxisTvEpisode */
	GPtrArray   *summaries;	/* AxisTvSummary (the grid) */
	GPtrArray   *posters;	/* gchar *, per summary */
	AxisTvRules  rules;
	gboolean     filtered;
	AxisTvState  filter;
	guint        counts[AXIS_TV_N_STATES];
	gchar       *done;
	GError      *error;
	/* The list (the grid's page of it). */
	gint64       user_id;
	gchar       *name;
	gchar       *sort;
	gchar       *view_asked;
	gchar       *after;
	gchar       *before;
	guint        page;	/* the page asked for by its number, from 1 */
	AxisWebView  view;
	GArray      *sizes;	/* gint64, per summary */
	guint        matching;
	gchar       *next;
	gchar       *previous;
	/* The library roots for TV, by name ("Shows on Disk one"), for the words
	 * of an empty list. */
	GPtrArray   *tv_roots;	/* gchar * */
	/* The page's entries in order: a managed series (its summary, in
	 * @summaries) or a series on disk (in @disks); each entry's poster. */
	GPtrArray   *disks;	/* AxisTvOnDisk, the page's series on disk */
	GArray      *entries;	/* Entry */
	guint        on_disk;	/* series on disk in all (counted as in the library) */
	guint        review;	/* folders identification holds for a person */
	guint        waiting;	/* and for the provider */
	gboolean     identify_on;
	/* Wanted, state=held: only the episodes whose last search found a
	 * release only a person can grab. */
	gboolean     held;
	/* Wanted: how many episodes are wanted in all (the tab All). */
	guint        total;
	/* Wanted: one series' episodes (0: every series'), those that need
	 * attention for one reason, by why; and for an administrator, the
	 * episodes the button for every one of a reason stops (at most
	 * AXIS_WEB_UNMONITOR_MAX of @n_stoppable). */
	gint64                series_filter;
	gboolean              by_reason;
	AxisAcquireAttention  reason;
	guint                 kinds[AXIS_ACQUIRE_ATTENTION_FAILED + 1];
	gboolean              admin;
	GString              *all_ids;
	guint                 n_all;
	guint                 n_stoppable;
	/* Wanted: what the box Series holds (?q=), and whether it filters (at
	 * least WANTED_SEARCH_MIN characters): the series whose name contains
	 * it, case ignored. */
	gchar                *search;
	gboolean              searching;
	/* After a removal with files (done=removed_files&job=): the deletion's
	 * job, for the notice. */
	gint64                    files_job_id;
	AxisImportTitleFilesJob  *files_job;
} AllWork;

/* An entry of a page: index into @summaries or @disks. */
typedef struct
{
	gboolean disk;
	guint    index;
	gint64   size;
	gchar   *poster;
} Entry;

static void
all_work_free(gpointer data)
{
	AllWork *work = data;

	g_clear_pointer(&work->series, g_ptr_array_unref);
	g_clear_pointer(&work->episodes, g_ptr_array_unref);
	g_clear_pointer(&work->summaries, g_ptr_array_unref);
	g_clear_pointer(&work->posters, g_ptr_array_unref);
	g_free(work->done);
	g_clear_error(&work->error);
	g_free(work->name);
	g_free(work->sort);
	g_free(work->view_asked);
	g_free(work->after);
	g_free(work->before);
	g_clear_pointer(&work->sizes, g_array_unref);
	g_free(work->next);
	g_free(work->previous);
	g_clear_pointer(&work->tv_roots, g_ptr_array_unref);
	g_clear_pointer(&work->disks, g_ptr_array_unref);
	axis_import_title_files_job_free(work->files_job);
	g_free(work->search);
	if (work->all_ids != NULL)
		g_string_free(work->all_ids, TRUE);
	if (work->entries != NULL) {
		guint i;

		for (i = 0; i < work->entries->len; i++)
			g_free(g_array_index(work->entries, Entry, i).poster);
		g_array_unref(work->entries);
	}
	g_free(work);
}

static const AxisTvSeries *
series_of(
	const AllWork *work,
	gint64         id
){
	guint i;

	for (i = 0; i < work->series->len; i++) {
		const AxisTvSeries *s = g_ptr_array_index(work->series, i);

		if (s->id == id)
			return s;
	}
	return NULL;
}

/* ── The grid ───────────────────────────────────────────────────── */

/* A series as the list orders it: a managed one's summary, or a series on
 * disk; its size on disk. */
typedef struct
{
	AxisTvSummary *summary;	/* (nullable) */
	AxisTvOnDisk  *disk;	/* (nullable) */
	gint64         size;
} Listed;

static const gchar *
listed_title(const Listed *l)
{
	const gchar *title = l->summary != NULL ? l->summary->series->title : l->disk->title;

	return title != NULL ? title : "";
}

static gint
listed_year(const Listed *l)
{
	return l->summary != NULL ? l->summary->series->year : l->disk->year;
}

static gint64
listed_added(const Listed *l)
{
	return l->summary != NULL ? l->summary->series->added_us : l->disk->found_us;
}

/* An entry's key, unique: a managed series' id, a series on disk's title
 * id negated. */
static gint64
listed_id(const Listed *l)
{
	return l->summary != NULL ? l->summary->series->id : -l->disk->title_id;
}

static gint
compare_listed(
	gconstpointer a,
	gconstpointer b,
	gpointer      data
){
	const Listed *x = a;
	const Listed *y = b;
	const gchar *sort = data;
	gint64 ix = listed_id(x);
	gint64 iy = listed_id(y);
	g_autofree gchar *tx = NULL;
	g_autofree gchar *ty = NULL;
	gint c;

	if (g_strcmp0(sort, "size") == 0 && x->size != y->size)
		return x->size > y->size ? -1 : 1;
	if (g_strcmp0(sort, "year") == 0 && listed_year(x) != listed_year(y))
		return listed_year(x) > listed_year(y) ? -1 : 1;
	if (g_strcmp0(sort, "title") == 0 || g_strcmp0(sort, "year") == 0) {
		tx = g_utf8_casefold(listed_title(x), -1);
		ty = g_utf8_casefold(listed_title(y), -1);
		c = g_utf8_collate(tx, ty);
		if (c != 0)
			return c;
		if (listed_year(x) != listed_year(y))
			return listed_year(x) < listed_year(y) ? -1 : 1;
		return ix < iy ? -1 : ix > iy;
	}
	if (listed_added(x) != listed_added(y) && g_strcmp0(sort, "size") != 0)
		return listed_added(x) > listed_added(y) ? -1 : 1;
	return ix > iy ? -1 : ix < iy;
}

/* A page's cursor: a series' id, or a series on disk's title id negated;
 * 0 for none. */
static gint64
cursor_id(const gchar *text)
{
	gint64 value = 0;

	if (text == NULL || !g_ascii_string_to_signed(text, 10, -G_MAXINT64, G_MAXINT64, &value, NULL))
		return 0;
	return value;
}

static void
listed_free(Listed *l)
{
	axis_tv_summary_free(l->summary);
	axis_tv_on_disk_free(l->disk);
	l->summary = NULL;
	l->disk = NULL;
}

/*
 * A page of the series: the managed ones and the series on disk.  A managed
 * series' state is the worst of its episodes', so the tabs' counts need every
 * managed series' state: the episodes are counted by the database, by what
 * a state is derived from, and no episode is read (axis_tv_store_overview():
 * two statements whatever the library's size), with every series' size and
 * whether its name fits what was typed (one statement); the series on disk
 * are read in one pass over identification's linked units
 * (axis_tv_store_on_disk()), each counted as in the library.  Then
 * everything is ordered and cut to the page, and only the page's are read
 * further: its posters (one statement), the episodes of its series that need
 * attention (one statement, for what is wrong and where it is put right) and
 * its series on disk's episodes (one statement).  The folders identification
 * holds for a person are counted in one more.
 */
static void
grid_run(
	AxisTv   *self,
	gpointer  data
){
	AllWork *work = data;
	AxisDbConn *conn;
	g_autoptr(GPtrArray) all = NULL;
	g_autoptr(GPtrArray) disks = NULL;
	g_autoptr(GArray) listed = g_array_new(FALSE, FALSE, sizeof(Listed));
	g_autoptr(GHashTable) facts = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *key = work->name != NULL ? axis_release_title_key(work->name) : NULL;
	g_autofree const gchar **providers = NULL;
	g_autofree const gchar **refs = NULL;
	g_autofree gchar **hashes = NULL;
	gboolean disk_listed = !work->filtered || work->filter == AXIS_TV_IN_LIBRARY;
	guint limit;
	guint start = 0;
	guint end;
	gint64 after = cursor_id(work->after);
	gint64 before = after == 0 ? cursor_id(work->before) : 0;
	gboolean ok;
	guint n;
	guint i;

	axis_tv_get_rules(self, &work->rules);
	axis_web_view_choose(self->pool, work->user_id, "series", work->view_asked, &work->view);
	limit = axis_web_view_page_size(work->view);
	/* The deletion a removal with files queued, for its notice (one row). */
	if (work->files_job_id > 0 && self->import != NULL) {
		g_autoptr(GError) local = NULL;

		if (!axis_import_title_files_job_get(self->import, work->files_job_id, AXIS_TV_MODULE_ID, &work->files_job,
		        &local))
			g_debug("series: the deletion's job could not be read: %s", local->message);
	}
	if (key != NULL && key[0] == '\0')
		g_clear_pointer(&key, g_free);
	if (key != NULL) {
		guint filled = 0;

		do {
			if (!axis_meta_fill_name_keys(self->meta, 2000, &filled, &work->error))
				return;
		} while (filled == 2000);
	}
	conn = axis_db_pool_acquire(self->pool, &work->error);
	if (conn == NULL)
		return;
	{
		const gchar *params[1] = { key };

		/* Counted by the database, no episode read (axis_tv_store_overview());
		 * every series' size on disk in one pass over the series' files. */
		ok = axis_tv_store_overview(self, conn, NULL, AXIS_TV_MEMBERS_OF_NONE, &all, NULL, NULL, &work->error) &&
			axis_db_conn_exec(conn, "SELECT s.id, coalesce(z.size, 0),"
				" $1::text IS NULL OR t.name_keys LIKE '%' || $1::text || '%'"
				" FROM series s JOIN meta_title t ON t.id = s.title_id"
				" LEFT JOIN (SELECT sf.series_id, sum(lf.size)::bigint AS size FROM series_file sf"
				"  JOIN library_file lf ON lf.id = sf.file_id WHERE lf.state = 'present' GROUP BY sf.series_id) z"
				"  ON z.series_id = s.id", 1, params, &result, &work->error) &&
			axis_tv_store_on_disk(conn, NULL, key, &disks, &work->error) &&
			axis_tv_store_held(conn, &work->review, &work->waiting, &work->error);
	}
	axis_db_pool_release(self->pool, conn);
	if (!ok)
		return;
	/* The roots for TV, for the words of an empty list. */
	{
		g_autoptr(GPtrArray) roots = NULL;
		g_autoptr(GError) local = NULL;

		work->tv_roots = g_ptr_array_new_with_free_func(g_free);
		if (axis_storage_list_roots(self->storage, 0, &roots, &local)) {
			for (i = 0; i < roots->len; i++) {
				const AxisRootInfo *root = g_ptr_array_index(roots, i);

				if (root->media_type == AXIS_MEDIA_TV)
					g_ptr_array_add(work->tv_roots, g_strdup(root->name));
			}
		} else {
			g_debug("series: the roots could not be read: %s", local->message);
		}
	}
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 *id = g_new(gint64, 1);
		gint64 *size = g_new(gint64, 2);
		gboolean match = FALSE;

		axis_db_result_get_int64(result, i, 0, id);
		axis_db_result_get_int64(result, i, 1, &size[0]);
		axis_db_result_get_boolean(result, i, 2, &match);
		size[1] = match;
		g_hash_table_insert(facts, id, size);
	}
	work->summaries = g_ptr_array_new_with_free_func((GDestroyNotify)axis_tv_summary_free);
	work->disks = g_ptr_array_new_with_free_func((GDestroyNotify)axis_tv_on_disk_free);
	work->entries = g_array_new(FALSE, TRUE, sizeof(Entry));
	while (all->len > 0) {
		AxisTvSummary *summary = g_ptr_array_steal_index(all, 0);
		const gint64 *found = g_hash_table_lookup(facts, &summary->series->id);
		Listed item;

		/* Not of the name typed: not counted. */
		if (found == NULL || found[1] == 0) {
			axis_tv_summary_free(summary);
			continue;
		}
		work->counts[summary->state]++;
		if (work->filtered && summary->state != work->filter) {
			axis_tv_summary_free(summary);
			continue;
		}
		memset(&item, 0, sizeof(item));
		item.summary = summary;
		item.size = found[0];
		g_array_append_val(listed, item);
	}
	/* The series on disk: each in the library, never in another state. */
	work->on_disk = disks->len;
	work->counts[AXIS_TV_IN_LIBRARY] += disks->len;
	while (disks->len > 0) {
		AxisTvOnDisk *disk = g_ptr_array_steal_index(disks, 0);
		Listed item;

		if (!disk_listed) {
			axis_tv_on_disk_free(disk);
			continue;
		}
		memset(&item, 0, sizeof(item));
		item.disk = disk;
		item.size = disk->size;
		g_array_append_val(listed, item);
	}
	g_array_sort_with_data(listed, compare_listed, work->sort != NULL ? work->sort : "added");
	work->matching = listed->len;

	/* The page: after an entry, before one, or the first (an entry no longer
	 * listed: the first). */
	end = MIN(limit, listed->len);
	/* By its number, unless the address names a cursor (a page past the end
	 * is empty). */
	if (after == 0 && before == 0 && work->page > 1) {
		start = (guint)MIN((guint64)(work->page - 1) * limit, listed->len);
		end = MIN(start + limit, listed->len);
	}
	for (i = 0; i < listed->len; i++) {
		gint64 id = listed_id(&g_array_index(listed, Listed, i));

		if (after != 0 && id == after) {
			start = i + 1;
			end = MIN(start + limit, listed->len);
		} else if (before != 0 && id == before) {
			end = i;
			start = end > limit ? end - limit : 0;
		}
	}
	if (end < listed->len && end > start)
		work->next = g_strdup_printf("%" G_GINT64_FORMAT, listed_id(&g_array_index(listed, Listed, end - 1)));
	if (start > 0 && end > start)
		work->previous = g_strdup_printf("%" G_GINT64_FORMAT, listed_id(&g_array_index(listed, Listed, start)));
	n = end > start ? end - start : 0;
	providers = g_new0(const gchar *, MAX(n, 1));
	refs = g_new0(const gchar *, MAX(n, 1));
	hashes = g_new0(gchar *, MAX(n, 1));
	for (i = 0; i < listed->len; i++) {
		Listed *item = &g_array_index(listed, Listed, i);
		Entry entry;

		if (i < start || i >= end) {
			listed_free(item);
			continue;
		}
		memset(&entry, 0, sizeof(entry));
		entry.disk = item->disk != NULL;
		entry.size = item->size;
		if (item->disk != NULL) {
			entry.index = work->disks->len;
			providers[i - start] = item->disk->provider;
			refs[i - start] = item->disk->poster_ref;
			g_ptr_array_add(work->disks, item->disk);
		} else {
			entry.index = work->summaries->len;
			providers[i - start] = item->summary->series->provider;
			refs[i - start] = item->summary->series->poster_ref;
			g_ptr_array_add(work->summaries, item->summary);
		}
		g_array_append_val(work->entries, entry);
	}
	/* The page's posters at once, and its series on disk's episodes. */
	if (n > 0)
		axis_meta_artwork_find_many(self->meta, providers, refs, n, AXIS_META_ART_POSTER_SMALL, TRUE, hashes);
	for (i = 0; i < work->entries->len; i++)
		g_array_index(work->entries, Entry, i).poster = hashes[i];
	/* Only the page's are read further: the episodes of its series that need
	 * attention, for what is wrong with each and where it is put right (one
	 * statement for all of them), and its series on disk's episodes. */
	for (i = 0, n = 0; i < work->summaries->len; i++) {
		const AxisTvSummary *summary = g_ptr_array_index(work->summaries, i);

		n += summary->counts[AXIS_TV_ATTENTION] > 0 ? 1 : 0;
	}
	if (work->disks->len == 0 && n == 0)
		return;
	conn = axis_db_pool_acquire(self->pool, &work->error);
	if (conn == NULL)
		return;
	if (axis_tv_store_overview_attention(self, conn, work->summaries, 0, work->summaries->len, &work->error) &&
	    work->disks->len > 0)
		axis_tv_store_on_disk_counts(conn, work->disks, work->rules.today, &work->error);
	axis_db_pool_release(self->pool, conn);
}

/* What identification holds back, and where to see it: the series folders
 * on disk that are not in the list yet. */
static HtmxNode *
review_line(
	guint    review,
	guint    waiting,
	gboolean identify_on
){
	HtmxP *line = htmx_p_new();
	GString *text = g_string_new(NULL);

	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	htmx_element_add_class(HTMX_ELEMENT(line), "film-review");
	if (review > 0) {
		g_autofree gchar *count = axis_web_count(review, "series folder or file on disk is", "series folders and files "
			"on disk are");

		g_string_append_printf(text, "%s not listed yet: identification was not sure which series %s, and waits for "
			"a person to say. ", count, review == 1 ? "it is" : "each is");
	}
	if (waiting > 0) {
		g_autofree gchar *count = review > 0 ? axis_web_count(waiting, "more waits", "more wait") :
			axis_web_count(waiting, "series folder or file on disk waits", "series folders and files on disk wait");

		g_string_append_printf(text, "%s for TMDb, which did not answer; Identify asks again "
			"by itself. ", count);
	}
	if (identify_on) {
		htmx_node_set_text_content(HTMX_NODE(line), text->str);
		ADD(line, axis_web_browser_link("/identify", review > 0 ? "Review the waiting folders on the Identify page" :
			"See the waiting folders on the Identify page"));
	} else {
		g_string_append(text, "Identify is switched off: an administrator can switch it on under Modules.");
		htmx_node_set_text_content(HTMX_NODE(line), text->str);
	}
	g_string_free(text, TRUE);
	return HTMX_NODE(line);
}

static const AxisTvState grid_order[] = {
	AXIS_TV_ATTENTION, AXIS_TV_WANTED, AXIS_TV_TO_IMPORT, AXIS_TV_SEARCHING, AXIS_TV_DOWNLOADING,
	AXIS_TV_UPGRADE_WANTED, AXIS_TV_IN_LIBRARY, AXIS_TV_NOT_AIRED, AXIS_TV_UNMONITORED
};

static HtmxResponse *
grid_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	AllWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNav *tabs;
	HtmxUl *list;
	const gchar *done;
	guint total = 0;
	guint i;

	static const gchar *const sorts[] = { "added", "title", "year", "size", NULL };
	static const gchar *const sort_labels[] = { "Added", "Title", "Year", "Size", NULL };
	AxisWebListAddress address;
	guint n;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	for (i = 0; i < AXIS_TV_N_STATES; i++)
		total += work->counts[i];
	memset(&address, 0, sizeof(address));
	address.path = "/series";
	address.state = work->filtered ? axis_tv_state_name(work->filter) : NULL;
	address.name = work->name;
	address.sort = work->sort;
	address.default_sort = "added";
	address.view = work->view;
	address.after = work->after;
	address.before = work->before;
	if (cursor_id(work->after) == 0 && cursor_id(work->before) == 0) {
		address.page = work->page;
		address.per_page = axis_web_view_page_size(work->view);
	}
	ADD(content, heading(1, "All series"));
	done = axis_tv_web_done_message(work->done);
	/* A removal with files: what became of them, from the deletion's job. */
	if (g_strcmp0(work->done, "removed_files") == 0)
		ADD(content, axis_web_title_files_removed_notice(work->files_job, work->files_job_id, "series"));
	else if (done != NULL)
		ADD(content, axis_web_auth_notice(FALSE, done));
	tabs = htmx_nav_new();
	htmx_element_add_class(HTMX_ELEMENT(tabs), "kind-tabs");
	htmx_element_set_attribute(HTMX_ELEMENT(tabs), "aria-label", "TV by state");
	list = htmx_ul_new();
	ADD(list, axis_web_list_tab_new(&address, NULL, "All", total));
	for (i = 0; i < G_N_ELEMENTS(grid_order); i++) {
		AxisTvState state = grid_order[i];

		if (work->counts[state] == 0 && !(work->filtered && work->filter == state))
			continue;
		ADD(list, axis_web_list_tab_new(&address, axis_tv_state_name(state), axis_tv_state_label(state),
			work->counts[state]));
	}
	ADD(tabs, list);
	ADD(content, tabs);
	ADD(content, axis_web_list_bar_new(&address, "series", sorts, sort_labels));
	if (work->review > 0 || work->waiting > 0)
		ADD(content, review_line(work->review, work->waiting, work->identify_on));
	n = work->entries->len;
	if (n == 0 && total == 0 && work->name == NULL && work->tv_roots != NULL && work->tv_roots->len > 0) {
		/* There are roots for TV, and nothing of them is listed: say why,
		 * not "none". */
		g_autofree gchar *roots = NULL;
		g_autofree gchar *text = NULL;

		g_ptr_array_add(work->tv_roots, NULL);
		roots = g_strjoinv(", ", (gchar **)work->tv_roots->pdata);
		g_ptr_array_remove_index(work->tv_roots, work->tv_roots->len - 1);
		if (work->identify_on)
			text = g_strdup_printf("No series are listed yet. Identify looks at the series folders in %s %s after "
				"each scan and lists here every series it recognises, with what of it is on disk; a folder it is not "
				"sure about waits on the Identify page. A series you add here is listed too.",
				work->tv_roots->len == 1 ? "the TV library folder" : "the TV library folders", roots);
		else
			text = g_strdup_printf("No series are listed yet. Identify is switched off, so the series in %s %s are "
				"not recognised: an administrator can switch it on under Modules. A series you add here is listed "
				"too.", work->tv_roots->len == 1 ? "the TV library folder" : "the TV library folders", roots);
		ADD(content, axis_web_storage_text("no-results", text));
	} else if (n == 0) {
		ADD(content, axis_web_storage_text("no-results", total == 0 && work->name == NULL ? "No series yet. Find one "
			"with the search box above and add it from its page." : work->name != NULL ? "No series' name matches." :
			"No series is in this state. Choose All to see every series."));
	}
	/* An empty library may be one Sonarr manages: the way to migrate it, for
	 * an administrator while Migrate is on. */
	if (n == 0 && total == 0 && work->name == NULL) {
		HtmxNode *hint = axis_web_arr_migrate_hint(request, TRUE);

		if (hint != NULL)
			ADD(content, hint);
	}
	if (n > 0) {
		g_autoptr(GPtrArray) owned = g_ptr_array_new_with_free_func(g_free);
		AxisWebTitleRow *rows = g_new0(AxisWebTitleRow, n);

		for (i = 0; i < n; i++) {
			const Entry *entry = &g_array_index(work->entries, Entry, i);
			gint64 size = entry->size;
			GString *facts;
			gchar *href;
			gchar *episodes;

			if (entry->disk) {
				const AxisTvOnDisk *d = g_ptr_array_index(work->disks, entry->index);
				gchar *reason = axis_tv_web_disk_reason(d);

				href = g_strdup_printf("/series/on-disk/%" G_GINT64_FORMAT, d->title_id);
				episodes = axis_tv_on_disk_episodes_text(d);
				facts = g_string_new("On disk, not managed by Axis");
				g_string_append_printf(facts, ", %s", episodes);
				if (d->n_folders > 1)
					g_string_append_printf(facts, ", in %u folders", d->n_folders);
				if (d->n_away > 0)
					g_string_append(facts, ", a disk offline");
				g_ptr_array_add(owned, reason);
				rows[i].title = d->title;
				rows[i].year = d->year;
				rows[i].provider = d->provider;
				rows[i].poster_ref = d->poster_ref;
				rows[i].mark = axis_tv_web_mark(AXIS_TV_IN_LIBRARY);
				rows[i].state = axis_tv_state_label(AXIS_TV_IN_LIBRARY);
				rows[i].reason = reason;
				rows[i].added_us = d->found_us;
				rows[i].extra = axis_tv_web_disk_completeness(d);
			} else {
				const AxisTvSummary *summary = g_ptr_array_index(work->summaries, entry->index);
				const AxisTvSeries *s = summary->series;

				href = g_strdup_printf("/series/%" G_GINT64_FORMAT, s->id);
				episodes = g_strdup_printf("%u of %u aired %s", summary->in_library, summary->aired_monitored,
					summary->aired_monitored == 1 ? "episode" : "episodes");
				facts = g_string_new(NULL);
				if (s->profile_name != NULL)
					g_string_append_printf(facts, "Quality profile %s", s->profile_name);
				g_string_append_printf(facts, "%s%s", facts->len > 0 ? ", " : "", episodes);
				rows[i].title = s->title;
				rows[i].year = s->year;
				rows[i].provider = s->provider;
				rows[i].poster_ref = s->poster_ref;
				rows[i].mark = axis_tv_web_mark(summary->state);
				rows[i].state = axis_tv_state_label(summary->state);
				rows[i].reason = summary->reason;
				rows[i].attention = summary->state == AXIS_TV_ATTENTION;
				/* What needs attention links to where it is put right. */
				if (rows[i].attention) {
					gchar *where = axis_tv_web_summary_href(summary);

					g_ptr_array_add(owned, where);
					rows[i].reason_href = where;
				}
				rows[i].added_us = s->added_us;
				rows[i].extra = axis_tv_web_completeness(summary);
			}
			if (size > 0) {
				g_autofree gchar *text = axis_size_format((guint64)size);

				g_string_append_printf(facts, ", %s", text);
			}
			g_ptr_array_add(owned, href);
			g_ptr_array_add(owned, episodes);
			g_ptr_array_add(owned, g_string_free(facts, FALSE));
			rows[i].href = href;
			rows[i].kind = AXIS_META_KIND_SERIES;
			rows[i].poster = entry->poster;
			rows[i].facts = g_ptr_array_index(owned, owned->len - 1);
			rows[i].quality = episodes;
			rows[i].size = size > 0 ? size : -1;
		}
		ADD(content, axis_web_titles_new(work->view, "Series", "Episodes", rows, n));
		for (i = 0; i < n; i++)
			axis_web_title_row_clear(&rows[i]);
		g_free(rows);
	}
	ADD(content, axis_web_list_foot_new(&address, work->matching, n, "series", "series", work->next,
		work->previous));
	if (work->on_disk > 0)
		ADD(content, axis_web_storage_text("help", "A series marked On disk, not managed by Axis is one Identify "
			"recognised in a TV library folder: Axis never searches for, downloads, renames or moves anything of it. "
			"Open one and choose Manage this series to have Axis look after it; its episodes on disk then count as "
			"in the library."));
	return axis_web_page_respond(request, "All series", HTMX_NODE(content));
}

/* A query value as it may be used: valid UTF-8 of at most @max bytes and
 * not empty, else %NULL. */
static gchar *
query_value(
	HtmxRequest *request,
	const gchar *name,
	gsize        max
){
	const gchar *value = htmx_request_get_query_param(request, name);
	g_autofree gchar *stripped = NULL;

	if (value == NULL || strlen(value) > max || !g_utf8_validate(value, -1, NULL))
		return NULL;
	stripped = g_strstrip(g_strdup(value));
	return stripped[0] != '\0' ? g_steal_pointer(&stripped) : NULL;
}

static HtmxResponse *
handle_grid(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AllWork *work = g_new0(AllWork, 1);
	const AxisAuthState *auth = axis_web_auth_state(request);
	const gchar *state = htmx_request_get_query_param(request, "state");
	const gchar *done = htmx_request_get_query_param(request, "done");
	g_autofree gchar *sort = query_value(request, "sort", 16);
	g_autofree gchar *view = query_value(request, "view", 16);
	AxisWebView viewed;

	work->filtered = state != NULL && axis_tv_state_from_name(state, &work->filter);
	if (axis_tv_web_done_message(done) != NULL)
		work->done = g_strdup(done);
	/* The job of a removal with files, read for its notice; an administrator's
	 * alone (the job's page is theirs too). */
	if (g_strcmp0(done, "removed_files") == 0 && axis_web_request_is_admin(request)) {
		const gchar *job = htmx_request_get_query_param(request, "job");
		guint64 id = 0;

		if (job != NULL && g_ascii_string_to_unsigned(job, 10, 1, G_MAXINT64, &id, NULL))
			work->files_job_id = (gint64)id;
	}
	work->user_id = auth != NULL ? auth->user_id : 0;
	if (sort != NULL && (strcmp(sort, "title") == 0 || strcmp(sort, "year") == 0 || strcmp(sort, "size") == 0 ||
	                     strcmp(sort, "added") == 0))
		work->sort = g_steal_pointer(&sort);
	if (view != NULL && axis_web_view_from_name(view, &viewed))
		work->view_asked = g_steal_pointer(&view);
	work->name = query_value(request, "q", 300);
	work->after = query_value(request, "after", 24);
	work->before = query_value(request, "before", 24);
	work->page = axis_web_list_page_asked(request);
	{
		AxisWeb *web = axis_web_from_request(request);
		AxisModuleRegistry *registry = web != NULL ? axis_web_get_registry(web) : NULL;

		work->identify_on = registry != NULL && axis_module_registry_is_enabled(registry, AXIS_IDENTIFY_MODULE_ID);
	}
	return axis_tv_web_dispatch(user_data, request, grid_run, grid_done, work, all_work_free);
}

/* ── A series' page ─────────────────────────────────────────────── */

typedef struct
{
	gint64          series_id;
	gint            open_season;	/* -1: the default */
	gboolean        season_asked;	/* ?season=N named it, whether the series has it or not */
	gint64          open_episode;	/* ?episode=ID, or the row a post came back to: its season opens */
	gint            season_only;	/* GET /series/:id/season/:n: that season's rows alone; -1 otherwise */
	gchar          *done;
	AxisTvSeries   *series;	/* the figures' (their summary owns it), or the season's own */
	AxisTvFigures   figures;	/* what the page says of every season, its episodes not read */
	AxisTvSummary  *summary;	/* the figures' */
	GArray         *shown;	/* gint: the seasons whose rows are drawn, or that the live page has */
	GPtrArray      *episodes;	/* (nullable) the listed episodes of those seasons, and no others */
	GPtrArray      *lacked;	/* (nullable) the episodes a change of numbering kept */
	GPtrArray      *places;	/* (nullable) an anime series' listed episodes: their absolute numbers */
	GPtrArray      *events;
	gchar          *poster;
	AxisTvChoices   choices;
	gboolean        choices_read;
	AxisTvRules     rules;
	AxisTvDiskDetail *disk;	/* (nullable) what Identify found of it on disk */
	AxisTvWork     *work;	/* its searches in hand and lately ended */
	gboolean        lines_only;	/* the live fragment of its lines */
	gboolean        start_only;	/* the confirmation of "Let Axis search for it" */
	AxisWebNotice  *notice;	/* (nullable) the page's, while it is drawn */
	/* Its numbering (add-metadata-tvdb): the other source it may follow, and
	 * why the one it follows is not refreshed. */
	gchar          *numbering_to;	/* (nullable) */
	gchar          *not_refreshed;	/* (nullable) */
	GPtrArray      *misplaced;	/* (nullable) AxisTvMisplaced: files whose names say another episode */
	gboolean        tvdb_key;	/* Axis has a TheTVDB key (what an anime series without numbers is told) */
	/* An episode may be given a YouTube video (youtube-episode): the YouTube
	 * module is on (asked on the main loop), and YouTube is switched on
	 * (asked in the run, for an administrator only). */
	gboolean        youtube_module;
	gboolean        youtube_on;
	/* (nullable) The deletion of files of it that is under way or ended in
	 * the last hour (delete-with-files). */
	AxisImportTitleFilesJob *files_job;
	GError         *error;
} SeriesWork;

static SeriesWork *
series_work_new(gint64 series_id)
{
	SeriesWork *work = g_new0(SeriesWork, 1);

	work->series_id = series_id;
	work->open_season = -1;
	work->season_only = -1;
	work->shown = g_array_new(FALSE, FALSE, sizeof(gint));
	return work;
}

static void
series_work_free(gpointer data)
{
	SeriesWork *work = data;

	g_clear_pointer(&work->misplaced, g_ptr_array_unref);
	g_free(work->numbering_to);
	g_free(work->not_refreshed);

	/* The figures' summary owns the series; a season's rows alone read it
	 * by itself. */
	if (work->figures.summary != NULL)
		axis_tv_figures_clear(&work->figures);
	else
		axis_tv_series_free(work->series);
	g_clear_pointer(&work->shown, g_array_unref);
	g_clear_pointer(&work->episodes, g_ptr_array_unref);
	g_clear_pointer(&work->lacked, g_ptr_array_unref);
	g_clear_pointer(&work->places, g_ptr_array_unref);
	g_clear_pointer(&work->events, g_ptr_array_unref);
	axis_tv_work_free(work->work);
	g_free(work->poster);
	g_free(work->done);
	axis_tv_choices_clear(&work->choices);
	axis_tv_disk_detail_free(work->disk);
	axis_import_title_files_job_free(work->files_job);
	g_clear_error(&work->error);
	g_free(work);
}

/* Whether YouTube is switched on, for an administrator's page: one
 * statement, no program. */
static void
youtube_read(
	AxisTv     *self,
	SeriesWork *work
){
	g_autoptr(GError) local = NULL;

	if (work->youtube_module && self->youtube != NULL &&
	    !axis_youtube_switched_on(self->youtube, &work->youtube_on, &local))
		g_debug("series: whether YouTube is switched on could not be read: %s", local->message);
}

/* Which season the page opens: the one ?season=N names (none when the
 * series has no such season), else the one that holds ?episode=ID or the
 * row a post came back to, else the latest (never the specials), as it
 * always was.  Its number goes in @work->shown when the series has it. */
static void
series_open(
	AxisTv     *self,
	SeriesWork *work
){
	g_autoptr(GError) local = NULL;
	gint open = work->season_asked ? work->open_season : -1;
	guint i;

	if (!work->season_asked && work->open_episode > 0 &&
	    !axis_tv_get_season_of(self, work->series_id, work->open_episode, &open, &local))
		g_debug("series: the season of an episode could not be read: %s", local->message);
	for (i = 0; open < 0 && !work->season_asked && i < work->figures.seasons->len; i++) {
		const AxisTvSeasonFigures *f = &g_array_index(work->figures.seasons, AxisTvSeasonFigures,
			work->figures.seasons->len - 1 - i);

		if (f->season > 0)
			open = f->season;
	}
	work->open_season = open;
	for (i = 0; i < work->figures.seasons->len; i++) {
		if (g_array_index(work->figures.seasons, AxisTvSeasonFigures, i).season == open)
			g_array_append_val(work->shown, open);
	}
}

/* GET /series/:id/season/:n: the series, its work in hand, and that
 * season's listed episodes; %AXIS_TV_ERROR_NOT_FOUND when it has none. */
static void
season_run(
	AxisTv     *self,
	SeriesWork *work
){
	if (!axis_tv_get(self, work->series_id, &work->series, NULL, &work->error))
		return;
	g_array_append_val(work->shown, work->season_only);
	if (!axis_tv_get_seasons(self, work->series_id, work->shown, &work->episodes, &work->error))
		return;
	if (work->episodes->len == 0) {
		g_set_error_literal(&work->error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "there is no such season");
		return;
	}
	if (!axis_tv_get_work(self, work->series_id, AXIS_WEB_ACTIVITY_OUTCOME_S, &work->work, &work->error))
		return;
	youtube_read(self, work);
}

static void
series_run(
	AxisTv   *self,
	gpointer  data
){
	SeriesWork *work = data;
	g_autoptr(GError) local = NULL;

	axis_tv_get_rules(self, &work->rules);
	if (work->season_only >= 0) {
		season_run(self, work);
		return;
	}
	/*
	 * The series and its episodes counted by the database, by season, not
	 * one episode's facts read (season-on-open); for the page, the episodes
	 * that need attention too, to name them at its top.
	 */
	if (!axis_tv_get_figures(self, work->series_id, !work->lines_only && !work->start_only, &work->figures,
	        &work->error))
		return;
	work->summary = work->figures.summary;
	work->series = work->summary->series;
	/* Its searches in hand and lately ended: two statements for every line. */
	if (!axis_tv_get_work(self, work->series_id, AXIS_WEB_ACTIVITY_OUTCOME_S, &work->work, &work->error))
		return;
	/* The confirmation needs nothing more. */
	if (work->start_only)
		return;
	/* The rows of the one season the page opens, or of those the live page
	 * has opened, and no others. */
	if (!work->lines_only)
		series_open(self, work);
	if (work->shown->len > 0 &&
	    !axis_tv_get_seasons(self, work->series_id, work->shown, &work->episodes, &work->error))
		return;
	if (work->lines_only)
		return;
	if (work->figures.lacked > 0 && !axis_tv_get_lacked(self, work->series_id, &work->lacked, &local)) {
		g_debug("series: the episodes a change of numbering kept could not be read: %s", local->message);
		g_clear_error(&local);
	}
	if (work->series->anime && !axis_tv_get_places(self, work->series_id, &work->places, &local)) {
		g_debug("series: the absolute numbers of its episodes could not be read: %s", local->message);
		g_clear_error(&local);
	}
	if (!axis_tv_list_events(self, work->series_id, 0, AXIS_TV_WEB_EVENTS_SHOWN, &work->events, &work->error))
		return;
	work->poster = axis_meta_artwork_find(self->meta, work->series->provider, work->series->poster_ref,
		AXIS_META_ART_POSTER_SMALL, TRUE);
	{
		g_autoptr(GPtrArray) numbering = axis_tv_numbering_choices(self, work->series);

		if (numbering->len > 1)
			work->numbering_to = g_strdup(g_ptr_array_index(numbering, 1));
		work->not_refreshed = axis_tv_numbering_not_refreshed(self, work->series);
	}
	work->tvdb_key = axis_tv_tvdb_offered(self);
	youtube_read(self, work);
	if (!axis_tv_list_misplaced(self, work->series_id, 0, &work->misplaced, NULL, NULL, &local)) {
		g_debug("series: the files whose names say another episode could not be read: %s", local->message);
		g_clear_error(&local);
	}
	work->choices_read = axis_tv_web_read_choices(self, &work->choices, &local);
	/* What Identify found of it on disk: the files on no episode, the
	 * folders. */
	g_clear_error(&local);
	if (!axis_tv_get_disk_detail(self, work->series->title_id, &work->disk, &local))
		g_debug("series: what is on disk of a series could not be read: %s", local->message);
	/* A deletion of files of a season of it: one statement. */
	g_clear_error(&local);
	if (self->import != NULL &&
	    !axis_import_title_files_job(self->import, AXIS_TV_MODULE_ID, work->series_id, &work->files_job, &local))
		g_debug("series: the deletion of its files could not be read: %s", local->message);
}

static const gchar *
event_label(const gchar *kind)
{
	static const struct
	{
		const gchar *kind;
		const gchar *label;
	} labels[] = {
		{ "added", "Added" }, { "removed", "Removed" }, { "changed", "Changed" }, { "monitored", "Monitoring" },
		{ "episodes", "Episode list updated" }, { "searched", "Searched" }, { "skipped", "Not searched" },
		{ "grabbed", "Grabbed" }, { "not_sent", "Not sent" }, { "failed", "Failed" },
		{ "blocklisted", "Blocklisted" }, { "unblocked", "Off the blocklist" }, { "removal", "Removed at the download client" },
		{ "completed", "Downloaded" }, { "abandoned", "Given up" }, { "imported", "Imported" },
		{ "import_blocked", "Import blocked" }, { "import_waiting", "Import waits" },
		{ "import_action", "Import decision" }, { "upgraded", "Upgraded" }, { "identified", "Found on disk" },
		{ "unidentified", "No longer found on disk" }, { NULL, NULL }
	};
	guint i;

	for (i = 0; kind != NULL && labels[i].kind != NULL; i++) {
		if (strcmp(labels[i].kind, kind) == 0)
			return labels[i].label;
	}
	return kind != NULL ? kind : "";
}

static const AxisWebColumn event_columns[] = {
	{ "When", AXIS_WEB_COL_DATE },
	{ "What", AXIS_WEB_COL_TEXT },
	{ "Details", AXIS_WEB_COL_WIDE },
	{ "By", AXIS_WEB_COL_TEXT },
	{ NULL, 0 }
};

static HtmxNode *
events_card(const GPtrArray *events)
{
	HtmxNode *card = axis_web_storage_card("History");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	if (events == NULL || events->len == 0) {
		ADD(card, axis_web_storage_text("help", "Nothing has happened yet."));
		return card;
	}
	table = axis_web_table_new("series-events", event_columns);
	body = htmx_tbody_new();
	for (i = 0; i < events->len; i++) {
		const AxisTvEvent *e = g_ptr_array_index(events, i);
		HtmxTr *row = htmx_tr_new();

		ADD(row, cell_time(e->created_us));
		ADD(row, cell_text(event_label(e->kind)));
		ADD(row, cell_node(axis_web_breakable(e->text)));
		ADD(row, cell_text(e->by_user != NULL ? e->by_user : "Axis"));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static const AxisWebColumn episode_columns[] = {
	{ "Episode", AXIS_WEB_COL_TEXT },
	{ "Title", AXIS_WEB_COL_NAME },
	{ "Air date", AXIS_WEB_COL_TEXT },
	{ "State", AXIS_WEB_COL_STATE },
	{ "Quality", AXIS_WEB_COL_TEXT },
	{ "", AXIS_WEB_COL_CONTROLS },
	{ NULL, 0 }
};

/* The same for a series marked as anime: with the absolute number TheTVDB
 * gives each episode, empty where it gives none (add-anime-support, A1). */
static const AxisWebColumn episode_columns_anime[] = {
	{ "Episode", AXIS_WEB_COL_TEXT },
	{ "Absolute", AXIS_WEB_COL_TEXT },
	{ "Title", AXIS_WEB_COL_NAME },
	{ "Air date", AXIS_WEB_COL_TEXT },
	{ "State", AXIS_WEB_COL_STATE },
	{ "Quality", AXIS_WEB_COL_TEXT },
	{ "", AXIS_WEB_COL_CONTROLS },
	{ NULL, 0 }
};

/* An empty, hidden place for an act the page does not offer now, so that a
 * live update can put one there later. */
static HtmxNode *
no_act(const gchar *id)
{
	HtmxSpan *act = htmx_span_new();

	htmx_element_set_id(HTMX_ELEMENT(act), id);
	htmx_element_add_class(HTMX_ELEMENT(act), "activity-act");
	htmx_element_set_attribute(HTMX_ELEMENT(act), "hidden", "hidden");
	return HTMX_NODE(act);
}

/* An episode's search button.  One with no air date is never searched for by
 * itself: a person may all the same.  While a search does its work, or just
 * did, the button says so and cannot be pressed; none while it is in
 * flight. */
static HtmxNode *
episode_search_act(
	HtmxRequest         *request,
	const SeriesWork    *work,
	const AxisTvEpisode *e
){
	AxisTvState state = axis_tv_episode_derive(e, work->series, &work->rules, NULL);
	gboolean undated = state == AXIS_TV_NOT_AIRED && e->air_date == NULL;
	g_autofree gchar *episode = axis_tv_episode_label(e->season, e->number);
	g_autofree gchar *search = g_strdup_printf("Search for %s", episode);

	if (axis_tv_episode_in_flight(e)) {
		g_autofree gchar *id = g_strdup_printf("act-episode-%" G_GINT64_FORMAT, e->id);

		return no_act(id);
	}
	return axis_tv_web_search_act(request, e->series_id, AXIS_TV_SCOPE_EPISODE, e->id, e->season, FALSE, work->work,
		undated ? "Search anyway" : e->last_search_us > 0 && state != AXIS_TV_IN_LIBRARY ? "Search again now" :
		search, "button-small", NULL);
}

/* What a season offers: how many of its monitored episodes aired, and how
 * many have no air date (and are not in flight). */
static void
season_counts(
	const SeriesWork *work,
	gint              season,
	guint            *aired,
	guint            *undated
){
	guint i;

	*aired = 0;
	*undated = 0;
	for (i = 0; work->episodes != NULL && i < work->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);

		if (e->season != season || e->gone)
			continue;
		if (e->monitored && axis_tv_episode_aired(e, &work->rules, NULL))
			(*aired)++;
		if (axis_tv_episode_derive(e, work->series, &work->rules, NULL) == AXIS_TV_NOT_AIRED && e->air_date == NULL &&
		    !axis_tv_episode_in_flight(e))
			(*undated)++;
	}
}

/* A season's acts: Search the season (once one has aired), Search all with
 * no air date (two or more), each an empty place otherwise. */
static HtmxNode *
season_search_act(
	HtmxRequest      *request,
	const SeriesWork *work,
	gint              season,
	gboolean          undated_act
){
	guint aired = 0;
	guint undated = 0;
	g_autofree gchar *id = g_strdup_printf(undated_act ? "act-undated-%d" : "act-season-%d", season);
	g_autofree gchar *label = NULL;

	season_counts(work, season, &aired, &undated);
	if (!undated_act)
		return aired > 0 ? axis_tv_web_search_act(request, work->series->id, AXIS_TV_SCOPE_SEASON, season, season,
			FALSE, work->work, "Search for this season", "button-small", NULL) : no_act(id);
	if (undated <= 1)
		return no_act(id);
	label = g_strdup_printf("Search all %u with no air date", undated);
	return axis_tv_web_search_act(request, work->series->id, AXIS_TV_SCOPE_SEASON, season, season, TRUE, work->work,
		label, "button-small", NULL);
}

/* Search all wanted, while anything is wanted; while every wanted episode is
 * in a search, a button that says so. */
static HtmxNode *
series_search_act(
	HtmxRequest      *request,
	const SeriesWork *work
){
	const AxisTvSummary *summary = work->summary;

	if (summary->counts[AXIS_TV_WANTED] + summary->counts[AXIS_TV_ATTENTION] +
	    summary->counts[AXIS_TV_UPGRADE_WANTED] > 0)
		return axis_tv_web_search_act(request, work->series->id, AXIS_TV_SCOPE_SERIES, 0, -1, FALSE, work->work,
			"Search for every wanted episode", "button-primary button-small", NULL);
	if (summary->counts[AXIS_TV_SEARCHING] > 0) {
		g_autofree gchar *label = g_strdup_printf("Searching for %u", summary->counts[AXIS_TV_SEARCHING]);
		HtmxSpan *act = htmx_span_new();

		htmx_element_set_id(HTMX_ELEMENT(act), "act-series");
		htmx_element_add_class(HTMX_ELEMENT(act), "activity-act");
		ADD(act, axis_web_activity_busy_button(label, "Every wanted episode is in a search that is queued or "
			"running: the line at the top says where they stand."));
		return HTMX_NODE(act);
	}
	return no_act("act-series");
}

static HtmxNode *
episode_row(
	HtmxRequest         *request,
	const SeriesWork    *work,
	const AxisTvEpisode *e,
	gboolean             admin
){
	HtmxTr *row = htmx_tr_new();
	HtmxTd *name = htmx_td_new();
	HtmxDiv *controls = htmx_div_new();
	g_autofree gchar *label = axis_tv_episode_label(e->season, e->number);
	g_autofree gchar *reason = NULL;
	g_autofree gchar *releases = g_strdup_printf("/series/%" G_GINT64_FORMAT "/releases?episode=%" G_GINT64_FORMAT,
		e->series_id, e->id);
	g_autofree gchar *anchor = g_strdup_printf("episode-%" G_GINT64_FORMAT, e->id);
	AxisAcquireAttention kind = AXIS_ACQUIRE_ATTENTION_NONE;
	AxisTvState state = axis_tv_episode_derive_attention(e, work->series, &work->rules, &reason, &kind);
	g_autofree gchar *css = g_strdup_printf("episode-%s", axis_tv_state_name(state));

	/* Each row is a place a link can lead to (what needs attention). */
	htmx_element_set_id(HTMX_ELEMENT(row), anchor);
	htmx_element_add_class(HTMX_ELEMENT(row), css);
	ADD(row, cell_text(label));
	if (work->series->anime) {
		/* TheTVDB's own number of it, under the aired order the series
		 * follows; nothing where TheTVDB gives none, or under a numbering
		 * that has none. */
		g_autofree gchar *absolute = e->absolute > 0 ? g_strdup_printf("%d", e->absolute) : g_strdup("");
		HtmxNode *cell = cell_text(absolute);

		htmx_element_add_class(HTMX_ELEMENT(cell), "episode-absolute");
		ADD(row, cell);
	}
	ADD(name, bdi_text(e->title != NULL ? e->title : "Untitled"));
	ADD(name, axis_web_storage_text("episode-reason", reason));
	/* A link a person made: said, with how. */
	if (e->hand_how != NULL && e->n_files > 0)
		ADD(name, axis_web_storage_text("range-detail episode-hand", e->from_youtube ?
			"Its file came from a YouTube video a person picked for it." :
			g_strcmp0(e->hand_how, "forced") == 0 ?
			"Its file came from a release grabbed by force: a person said what it is." :
			g_strcmp0(e->hand_how, "assigned") == 0 ? "Its file was assigned by hand." :
			g_strcmp0(e->hand_how, "brought") == 0 ? "Its file was migrated from Sonarr, on the episode Sonarr had "
			"it on: Axis upgrades it by the series' quality profile, as any file." : "Its file was linked by hand."));
	/* Where what is wrong is put right, next to what it says. */
	if (kind == AXIS_ACQUIRE_ATTENTION_IMPORT && e->import_id > 0) {
		g_autofree gchar *import = g_strdup_printf("/imports/%" G_GINT64_FORMAT, e->import_id);

		ADD(name, axis_web_browser_link(import, "See the import and what resolves it"));
	} else if (kind == AXIS_ACQUIRE_ATTENTION_LEFT_AT_CLIENT) {
		ADD(name, axis_web_browser_link("/downloads", "See the download on the Downloads page"));
	} else if (kind != AXIS_ACQUIRE_ATTENTION_NONE && e->search_id > 0) {
		ADD(name, axis_web_browser_link(releases, "See what was found and what you can do"));
	} else if (kind == AXIS_ACQUIRE_ATTENTION_NO_ROOT || kind == AXIS_ACQUIRE_ATTENTION_ROOT_OFFLINE ||
	           kind == AXIS_ACQUIRE_ATTENTION_PROFILE_UNUSABLE) {
		ADD(name, axis_web_browser_link("#settings", "Settings for this series"));
	}
	/* What is happening to it now, or what its last search found lately. */
	ADD(name, axis_tv_web_episode_line(work->series, e, work->work));
	if (work->notice != NULL)
		axis_web_notice_put(work->notice, HTMX_NODE(name), anchor);
	ADD(row, name);
	ADD(row, cell_text(e->air_date != NULL ? e->air_date : "Not known"));
	ADD(row, cell_node(axis_tv_web_mark(state)));
	{
		g_autofree gchar *quality = quality_text(e);

		ADD(row, cell_text(quality));
	}
	htmx_element_add_class(HTMX_ELEMENT(controls), "film-actions");
	if (e->search_id > 0 || e->grab_id > 0) {
		g_autofree gchar *found = g_strdup_printf("Releases found for %s", label);

		ADD(controls, axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, releases, found));
	}
	if (admin && !e->gone) {
		g_autofree gchar *monitor = g_strdup_printf("/series/%" G_GINT64_FORMAT "/monitor", e->series_id);
		g_autofree gchar *item = axis_tv_int_text(e->id);
		g_autofree gchar *season = axis_tv_int_text(e->season);
		g_autofree gchar *stop = g_strdup_printf("Stop monitoring %s", label);
		g_autofree gchar *start = g_strdup_printf("Monitor %s", label);

		ADD(controls, episode_search_act(request, work, e));
		/* What the indexers have for it, whatever the rules say now. */
		ADD(controls, axis_tv_web_manual_act(request, e->series_id, AXIS_TV_SCOPE_EPISODE, e->id, e->season,
			work->work, "Manual search"));
		/* A YouTube video for it (youtube-episode): while YouTube is switched
		 * on, for an episode with no file and nothing in flight.  Its page
		 * says what holds it back otherwise. */
		if (work->youtube_on && e->n_files == 0 && !axis_tv_episode_in_flight(e)) {
			g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT "/youtube?episode=%" G_GINT64_FORMAT,
				e->series_id, e->id);
			g_autofree gchar *pick = g_strdup_printf("Pick a YouTube video for %s", label);

			ADD(controls, axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, href, pick));
		}
		/* (Its season with it: the page comes back with that season open.) */
		if (e->monitored)
			ADD(controls, button_form(request, monitor, stop, "button-small", "episode", item, "season", season,
				NULL));
		else
			ADD(controls, button_form(request, monitor, start, "button-small", "episode", item, "season", season,
				"monitored", "yes", NULL));
		/* A file a person made the link of, or keeps: kept by hand or let
		 * go, here (add-force-grab-and-assign). */
		if (e->hand_files != NULL && e->n_files > 0) {
			g_autofree gchar *keep = g_strdup_printf("/series/%" G_GINT64_FORMAT "/links/keep", e->series_id);
			gboolean never = work->rules.upgrades_never;
			g_autofree gchar *let_go = g_strdup_printf(never ? "Stop keeping %s by hand" : "Let Axis upgrade %s again",
				label);
			g_autofree gchar *hold = g_strdup_printf("Keep %s by hand", label);
			g_auto(GStrv) files = g_strsplit(e->hand_files, ",", -1);
			guint k;

			/* Each file has a control of its own: the one that is kept is
			 * let go, the one that is not is kept.  One brought over is let
			 * go ("upgrade") only while the profiles decide upgrades; while
			 * Settings say never, it may be kept by hand instead (which also
			 * keeps conversions off it). */
			for (k = 0; files[k] != NULL; k++) {
				gchar *colon = strchr(files[k], ':');
				gboolean kept = colon != NULL && g_strcmp0(colon + 1, "1") == 0 && !(never && e->kept_brought);

				if (colon != NULL)
					*colon = '\0';
				ADD(controls, button_form(request, keep, kept ? let_go : hold, "button-small", "file", files[k],
					"keep", kept ? "no" : "yes", "season", season, NULL));
			}
		}
	}
	ADD(row, cell_node(HTMX_NODE(controls)));
	return HTMX_NODE(row);
}

/* The class of the hidden field each drawn season has, which the page's
 * probe sends with its name, "open" (series_probe()). */
#define SEASON_SHOWN "season-shown"

/*
 * A season's rows and its buttons: the body of its <details>, drawn open on
 * the page, or fetched when a person opens it (GET /series/:id/season/:n,
 * season-on-open).  Of @work->episodes, the season's own.  A hidden field
 * says the page has its rows, so that the live fragment draws its lines.
 */
/* "Delete this season's files", a link to its page (axis-tv-web-files.c). */
static HtmxNode *
season_delete_link(
	gint64 series_id,
	gint   season
){
	g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT "/season/%d/delete", series_id, season);
	HtmxNode *link;

	/* Drawn as what deletes, last in its row, as small as the row's other
	 * buttons. */
	link = axis_web_action_link_new(AXIS_WEB_ACTION_DANGER, href, season == 0 ? "Delete the files of the specials" :
		"Delete this season's files");
	htmx_element_add_class(HTMX_ELEMENT(link), "button-small");
	return link;
}

static HtmxNode *
season_body(
	HtmxRequest      *request,
	const SeriesWork *work,
	gint              season,
	gboolean          admin
){
	HtmxDiv *body = htmx_div_new();
	HtmxDiv *actions = htmx_div_new();
	g_autofree gchar *id = g_strdup_printf("season-%d", season);
	g_autofree gchar *season_text = axis_tv_int_text(season);
	HtmxNode *table = axis_web_table_new("series-episodes", work->series->anime ? episode_columns_anime :
		episode_columns);
	HtmxNode *shown = axis_web_auth_hidden("open", season_text);
	HtmxTbody *rows = htmx_tbody_new();
	gboolean monitored = FALSE;
	gboolean with_files = FALSE;
	guint undated = 0;
	guint i;

	for (i = 0; work->episodes != NULL && i < work->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);

		if (e->season != season || e->gone)
			continue;
		monitored = e->season_monitored;
		with_files = with_files || e->n_files > 0;
		if (axis_tv_episode_derive(e, work->series, &work->rules, NULL) == AXIS_TV_NOT_AIRED && e->air_date == NULL &&
		    !axis_tv_episode_in_flight(e))
			undated++;
		ADD(rows, episode_row(request, work, e, admin));
	}
	htmx_element_add_class(HTMX_ELEMENT(body), "season-body");
	htmx_element_add_class(HTMX_ELEMENT(actions), "film-actions");
	htmx_element_add_class(HTMX_ELEMENT(actions), "season-actions");
	htmx_element_add_class(HTMX_ELEMENT(shown), SEASON_SHOWN);
	ADD(body, shown);
	/* What a person asked for of it, or what was found lately; and what
	 * was just done, here. */
	if (work->notice != NULL)
		axis_web_notice_put(work->notice, HTMX_NODE(body), id);
	ADD(body, axis_tv_web_season_line(work->series, season, work->work));
	if (admin) {
		g_autofree gchar *monitor = g_strdup_printf("/series/%" G_GINT64_FORMAT "/monitor", work->series->id);
		g_autofree gchar *check = g_strdup_printf("season-%d-monitored", season);
		HtmxNode *form = axis_web_auth_post_form(request, monitor);

		htmx_element_add_class(HTMX_ELEMENT(form), "season-monitor");
		ADD(form, axis_web_auth_hidden("season", season_text));
		ADD(form, check_field(check, "Monitored", "monitored", monitored));
		ADD(form, axis_web_auth_button("Save monitoring of this season", "button-small"));
		ADD(actions, form);
		ADD(actions, season_search_act(request, work, season, FALSE));
		ADD(actions, axis_tv_web_manual_act(request, work->series->id, AXIS_TV_SCOPE_SEASON, season, season,
			work->work, "Manual search of the season"));
		ADD(actions, season_search_act(request, work, season, TRUE));
	}
	{
		g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT "/releases?season=%d", work->series->id,
			season);
		g_autofree gchar *found = season == 0 ? g_strdup("Releases found for the specials") :
			g_strdup_printf("Releases found for season %d", season);
		HtmxNode *link = axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, href, found);

		/* As small as the row's other buttons. */
		htmx_element_add_class(HTMX_ELEMENT(link), "button-small");
		ADD(actions, link);
	}
	/* Deleting its files (delete-with-files): a page of its own, which says
	 * what goes and what stays before anything does.  Last, set apart. */
	if (admin && with_files) {
		HtmxNode *link = season_delete_link(work->series->id, season);

		htmx_element_add_class(HTMX_ELEMENT(link), "actions-apart");
		ADD(actions, link);
	}
	ADD(body, actions);
	if (undated > 0) {
		g_autofree gchar *text = undated == 1 ?
			g_strdup_printf("One monitored episode of this season has no air date in the provider's data. Axis searches "
				"for an episode by itself only once its air date has passed, so this one waits until the provider gives "
				"a date, or until %s.", admin ? "you search for it with Search anyway" :
				"an administrator searches for it by hand") :
			g_strdup_printf("%u monitored episodes of this season have no air date in the provider's data. Axis "
				"searches for an episode by itself only once its air date has passed, so these wait until the provider "
				"gives dates, or until %s.", undated, admin ? "you search for them with Search anyway, one at a time "
				"or all at once" : "an administrator searches for them by hand");

		ADD(body, axis_web_storage_text("help season-undated", text));
	}
	ADD(table, rows);
	ADD(body, table);
	return HTMX_NODE(body);
}

/*
 * A season: a <details> whose summary says, from the figures, its name,
 * whether it is monitored and how many of its episodes are in the library
 * and wanted.  Open, with its rows; closed, with none (season-on-open): its
 * rows are fetched once, when a person opens it, into the place of its body,
 * which holds a plain link to the page with it open for a browser without
 * scripts.
 */
static HtmxNode *
season_section(
	HtmxRequest               *request,
	const SeriesWork          *work,
	const AxisTvSeasonFigures *f,
	gboolean                   open,
	gboolean                   admin
){
	HtmxDetails *details = htmx_details_new();
	HtmxSummary *summary = htmx_summary_new();
	g_autofree gchar *id = g_strdup_printf("season-%d", f->season);
	g_autofree gchar *name = f->season == 0 ? g_strdup("Specials") : g_strdup_printf("Season %d", f->season);
	g_autofree gchar *meta = f->wanted > 0 ? g_strdup_printf("%u of %u %s in the library, %u wanted", f->have,
			f->episodes, f->episodes == 1 ? "episode" : "episodes", f->wanted) :
		g_strdup_printf("%u of %u %s in the library", f->have, f->episodes, f->episodes == 1 ? "episode" : "episodes");

	htmx_element_set_id(HTMX_ELEMENT(details), id);
	htmx_element_add_class(HTMX_ELEMENT(details), "season");
	htmx_details_set_open(details, open);
	ADD(summary, axis_web_storage_text("season-name", name));
	ADD(summary, axis_web_storage_text("season-monitored", f->monitored ? "Monitored" : "Not monitored"));
	ADD(summary, axis_web_storage_text("season-meta", meta));
	ADD(details, summary);
	if (open) {
		ADD(details, season_body(request, work, f->season, admin));
	} else {
		g_autofree gchar *rows = g_strdup_printf("/series/%" G_GINT64_FORMAT "/season/%d", work->series->id, f->season);
		g_autofree gchar *page = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d#season-%d", work->series->id,
			f->season, f->season);
		g_autofree gchar *words = f->season == 0 ? g_strdup("Show the specials") :
			g_strdup_printf("Show the episodes of season %d", f->season);
		HtmxDiv *body = htmx_div_new();
		HtmxP *line = htmx_p_new();

		htmx_element_set_attribute(HTMX_ELEMENT(details), "hx-get", rows);
		htmx_element_set_attribute(HTMX_ELEMENT(details), "hx-trigger", "toggle once");
		htmx_element_set_attribute(HTMX_ELEMENT(details), "hx-target", "find .season-body");
		htmx_element_set_attribute(HTMX_ELEMENT(details), "hx-swap", "outerHTML");
		htmx_element_add_class(HTMX_ELEMENT(body), "season-body");
		htmx_element_add_class(HTMX_ELEMENT(line), "help");
		ADD(line, axis_web_browser_link(page, words));
		ADD(body, line);
		/* Reachable without its rows: the figures say whether it has any. */
		if (admin && f->have > 0) {
			HtmxDiv *acts = htmx_div_new();

			htmx_element_add_class(HTMX_ELEMENT(acts), "film-actions");
			htmx_element_add_class(HTMX_ELEMENT(acts), "season-actions");
			ADD(acts, season_delete_link(work->series->id, f->season));
			ADD(body, acts);
		}
		ADD(details, body);
	}
	return HTMX_NODE(details);
}

/* "12 of 13 seasons monitored; the specials are not monitored; new seasons
 * are monitored when they are announced." */
static gchar *
monitoring_words(const AxisTvSeries *s)
{
	GString *words = g_string_new(NULL);

	if (s->n_seasons == 0)
		g_string_append(words, "No season is known yet");
	else
		g_string_append_printf(words, "%u of %u %s monitored", s->n_seasons_monitored, s->n_seasons,
			s->n_seasons == 1 ? "season" : "seasons");
	if (s->has_specials)
		g_string_append(words, s->specials_monitored ? "; the specials are monitored" :
			"; the specials are not monitored");
	g_string_append(words, s->monitor_new ? "; new seasons are monitored when they are announced." :
		"; new seasons are not monitored until you choose them.");
	return g_string_free(words, FALSE);
}

/*
 * The monitoring of the whole series, at the top of its page: how it stands,
 * in words, and for an administrator one form that changes it without
 * opening each season (POST /series/:id/monitor with "whole").  The seasons'
 * own ticks below stay.
 */
static HtmxNode *
monitoring_card(
	HtmxRequest      *request,
	const SeriesWork *work,
	gboolean          admin
){
	static const gchar *const choices[][2] = {
		{ "keep", "Leave the seasons as they are" },
		{ "all", "Monitor every season" },
		{ "latest", "Monitor the latest season only" },
		{ "none", "Stop monitoring every season" }
	};
	const AxisTvSeries *s = work->series;
	HtmxNode *card = axis_web_storage_card("Monitoring");
	g_autofree gchar *words = monitoring_words(s);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "monitoring");
	if (work->notice != NULL)
		axis_web_notice_put(work->notice, card, "monitoring");
	ADD(card, axis_web_storage_text("series-monitoring-now", words));
	if (s->monitor_choice == AXIS_TV_MONITOR_BROUGHT)
		ADD(card, axis_web_storage_text("help series-monitoring-brought", admin ?
			"Monitored as in Sonarr: each season and episode as it was there when the series was migrated. A choice for "
			"the seasons below replaces that." :
			"Monitored as in Sonarr: each season and episode as it was there when the series was migrated."));
	if (admin) {
		g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/monitor", s->id);
		HtmxNode *form = axis_web_auth_post_form(request, action);
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("series-monitoring-seasons");
		HtmxSelect *select = htmx_select_new_with_name("whole");

		htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
		htmx_element_add_class(HTMX_ELEMENT(form), "series-monitoring");
		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Seasons");
		htmx_element_set_id(HTMX_ELEMENT(select), "series-monitoring-seasons");
		for (i = 0; i < G_N_ELEMENTS(choices); i++) {
			HtmxOption *option = htmx_option_new_with_value(choices[i][0], choices[i][1]);

			htmx_option_set_selected(option, i == 0);
			ADD(select, option);
		}
		ADD(field, label);
		ADD(field, select);
		ADD(form, field);
		ADD(form, check_field("series-monitoring-specials", "With every season, monitor the specials too", "specials",
			FALSE));
		ADD(form, check_field("series-monitoring-new", "Monitor new seasons and episodes as they are announced", "new",
			s->monitor_new));
		ADD(form, axis_web_auth_button("Save monitoring of the whole series", "button-small"));
		ADD(card, form);
		ADD(card, axis_web_storage_text("help series-monitoring-help", "With the box ticked, a season the provider "
			"announces later is monitored from the day it is listed, so its episodes are searched for as they air; "
			"without it, a new season waits until you monitor it. A new episode of a season Axis knows is monitored as "
			"its season is, either way. \"Monitor every season\" leaves the specials as they are unless you tick their "
			"box. \"Monitor the latest season only\" stops monitoring every other season and the specials. \"Stop "
			"monitoring every season\" stops the specials too."));
		ADD(card, axis_web_storage_text("help series-monitoring-files", "A change here changes only what Axis searches "
			"for. No file is deleted, moved or unlinked: an episode that has a file keeps it, monitored or not. "
			"Nothing is searched for at once: the next automatic search takes the episodes that are wanted now."));
	}
	return card;
}

static HtmxNode *
facts_card(
	HtmxRequest      *request,
	const SeriesWork *work,
	gboolean          admin
){
	const AxisTvSeries *s = work->series;
	HtmxNode *card = axis_web_storage_card("Settings for this series");
	HtmxDl *list = htmx_dl_new();
	g_autofree gchar *synced = axis_web_format_time(s->synced_us, "not yet");
	g_autofree gchar *destination = s->root_name != NULL ? g_strdup_printf("%s on %s", s->root_name,
		s->volume_name != NULL ? s->volume_name : "a disk") : g_strdup("None: an administrator can choose one");
	gboolean editable = admin && work->choices_read;
	g_autoptr(GPtrArray) claims = axis_tv_claim_texts(s);
	const gchar *pairs[14];
	guint first;
	guint i;

	/* The card a page's "Change the quality profile" leads to, and where its
	 * actions come back to with their notice. */
	htmx_element_set_id(HTMX_ELEMENT(card), "settings");
	if (work->notice != NULL)
		axis_web_notice_put(work->notice, card, "settings");
	/* The quality profile and the destination are said once: as the fields
	 * an administrator changes, else as values. */
	if (editable) {
		g_autofree gchar *edit = g_strdup_printf("/series/%" G_GINT64_FORMAT "/edit", s->id);
		HtmxNode *form = axis_web_auth_post_form(request, edit);
		HtmxDiv *field = htmx_div_new();
		HtmxDiv *root_field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("series-profile");
		HtmxLabel *root_label = htmx_label_new_for("series-root");
		HtmxSelect *profile = htmx_select_new_with_name("profile");
		HtmxSelect *root = htmx_select_new_with_name("root");

		htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
		htmx_element_add_class(HTMX_ELEMENT(form), "series-options");
		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_element_add_class(HTMX_ELEMENT(root_field), "field");
		htmx_element_add_class(HTMX_ELEMENT(root_field), "field-wide");
		htmx_node_set_text_content(HTMX_NODE(label), "Quality profile");
		htmx_node_set_text_content(HTMX_NODE(root_label), "Destination");
		htmx_element_set_id(HTMX_ELEMENT(profile), "series-profile");
		htmx_element_set_id(HTMX_ELEMENT(root), "series-root");
		for (i = 0; i < work->choices.profiles->len; i++) {
			const AxisTvChoice *c = g_ptr_array_index(work->choices.profiles, i);
			g_autofree gchar *value = axis_tv_int_text(c->id);
			HtmxOption *option;

			if (!c->usable && c->id != s->profile_id)
				continue;
			option = htmx_option_new_with_value(value, c->label);
			htmx_option_set_selected(option, c->id == s->profile_id);
			ADD(profile, option);
		}
		for (i = 0; i < work->choices.roots->len; i++) {
			const AxisTvChoice *c = g_ptr_array_index(work->choices.roots, i);
			g_autofree gchar *value = axis_tv_int_text(c->id);
			HtmxOption *option;

			if (!c->usable && c->id != s->root_id)
				continue;
			option = htmx_option_new_with_value(value, c->label);
			htmx_option_set_selected(option, c->id == s->root_id);
			ADD(root, option);
		}
		ADD(field, label);
		ADD(field, profile);
		ADD(root_field, root_label);
		ADD(root_field, root);
		ADD(form, field);
		ADD(form, root_field);
		ADD(form, axis_web_auth_button("Save quality profile and destination", "button-small"));
		ADD(card, form);
		ADD(card, axis_web_storage_text("help", "A new quality profile searches again at once for every wanted "
			"episode, with the new profile's rules. A new destination alone searches for nothing."));
	}
	/* Its kind (add-anime-support, A1): the box of the Add form, as the
	 * series stands.  Only a person ticks or clears it; saving it is one
	 * write and one history line, and moves nothing. */
	if (admin) {
		g_autofree gchar *kind = g_strdup_printf("/series/%" G_GINT64_FORMAT "/kind", s->id);
		HtmxNode *form = axis_web_auth_post_form(request, kind);

		htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
		htmx_element_add_class(HTMX_ELEMENT(form), "series-kind");
		ADD(form, check_field("series-anime", AXIS_TV_WEB_ANIME_LABEL, "anime", s->anime));
		ADD(form, axis_web_auth_button("Save the kind of series", "button-small"));
		ADD(card, form);
		ADD(card, axis_web_storage_text("help series-kind-help", s->anime ?
			"Marked as anime: the card \"Anime numbering\" above says what its absolute numbers are. Clearing the box "
			"changes no file, no link and no numbering." :
			"Ticking the box changes no file, no link and no numbering: the series' page then shows the absolute number "
			"TheTVDB gives each episode. " AXIS_TV_WEB_ANIME_SAYS));
	}
	pairs[0] = "Quality profile";
	pairs[1] = s->profile_name;
	pairs[2] = "Destination";
	pairs[3] = destination;
	pairs[4] = "What to monitor";
	pairs[5] = axis_tv_monitor_label(s->monitor_choice);
	pairs[6] = "New seasons";
	pairs[7] = s->monitor_new ? "Monitored when announced" : "Not monitored until chosen";
	pairs[8] = "Details last updated";
	pairs[9] = synced;
	pairs[10] = "Next episode";
	pairs[11] = work->summary->next_air_date != NULL ? work->summary->next_air_date : "None announced";
	/* Whose seasons and episodes it follows (add-metadata-tvdb). */
	pairs[12] = "Episode numbering";
	pairs[13] = axis_tv_source_label(s->episode_source);
	htmx_element_add_class(HTMX_ELEMENT(list), "facts");
	for (first = editable ? 4 : 0, i = first; i < G_N_ELEMENTS(pairs); i += 2) {
		HtmxDt *term = htmx_dt_new();
		HtmxDd *value = htmx_dd_new();

		htmx_node_set_text_content(HTMX_NODE(term), pairs[i]);
		htmx_node_set_text_content(HTMX_NODE(value), pairs[i + 1] != NULL ? pairs[i + 1] : "");
		ADD(list, term);
		ADD(list, value);
	}
	ADD(card, list);
	if (s->n_mismatched > 0) {
		g_autofree gchar *text = g_strdup_printf("%u %s found by its searches %s numbered for episodes that %s "
			"does not have: release names often follow another numbering. Such a release is "
			"never grabbed or imported for a guessed episode; see the reasons on the releases.", s->n_mismatched,
			s->n_mismatched == 1 ? "release" : "releases", s->n_mismatched == 1 ? "was" : "were",
			axis_tv_source_list_name(s->episode_source));

		ADD(card, axis_web_storage_text("notice notice-warning", text));
	}
	/* Releases ruled out for stating only an absolute number, on a series
	 * that is not marked as anime: the one thing that would change it. */
	if (!s->anime && s->n_absolute_only > 0) {
		g_autofree gchar *text = g_strdup_printf("%u %s found by its searches %s only an absolute episode number, as "
			"anime releases often do, and %s ruled out. If this series is anime, mark it so below.", s->n_absolute_only,
			s->n_absolute_only == 1 ? "release" : "releases", s->n_absolute_only == 1 ? "states" : "state",
			s->n_absolute_only == 1 ? "was" : "were");

		ADD(card, axis_web_storage_text("notice anime-suggest", text));
	}
	if (s->n_by_place > 0) {
		g_autofree gchar *text = g_strdup_printf("TMDb gives no identifier for %u of its episodes: those are "
			"known by their season and number alone, so if it numbers them anew, Axis takes them for other "
			"episodes.", s->n_by_place);

		ADD(card, axis_web_storage_text("help", text));
	}
	if (s->other_live > 0)
		ADD(card, axis_web_storage_text("help", "A download of it that no grab follows (Axis gave up on it, or the series was removed and added again meanwhile) is still at its download client: nothing else is grabbed for it, and it is not searched for, until the download is gone."));
	/* Identifiers two providers disagree about: shown, never settled by a
	 * guess. */
	for (i = 0; i < claims->len; i++)
		ADD(card, axis_web_storage_text("notice notice-warning", g_ptr_array_index(claims, i)));
	/* Its numbering: why it is not refreshed now, and the page that changes
	 * it, which shows what would change before anything does. */
	if (admin && work->not_refreshed != NULL)
		ADD(card, axis_web_storage_text("notice notice-warning", work->not_refreshed));
	if (admin && work->numbering_to != NULL) {
		g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT "/numbering?to=%s", s->id,
			work->numbering_to);
		g_autofree gchar *words = g_strdup_printf("Its episodes can be numbered as %s numbers them instead. The next "
			"page shows how each episode would map, and changes nothing until you confirm. ",
			axis_tv_source_label(work->numbering_to));
		HtmxP *line = htmx_p_new();
		HtmxSpan *text = htmx_span_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "help");
		htmx_node_set_text_content(HTMX_NODE(text), words);
		ADD(line, text);
		ADD(line, axis_web_browser_link(href, "Change the episode numbering"));
		ADD(card, line);
	}
	/* Brought over and held (import-from-arr): the series, or some of its
	 * episodes whose files Axis does not see.  Said where its searches are
	 * started, with the ways on. */
	{
		/* (Of every season: counted by the database.) */
		guint unseen = work->figures.held;

		if (axis_tv_hold_stops(s->search_hold)) {
			/* Said before the press: which buttons start searching for the
			 * whole series, and which are one search and no more. */
			g_autofree gchar *text = g_strdup_printf("%s \"Search for every wanted episode\" below starts searching for "
				"the whole series, as \"Let Axis search for it\" does: Axis then searches for it by itself. A search of "
				"one episode or one season, and a manual search, are that search only: the series stays held.",
				axis_tv_hold_sentence(s->search_hold));

			ADD(card, axis_web_storage_text("help series-held", text));
		}
		if (unseen > 0) {
			g_autofree gchar *text = g_strdup_printf("%u %s held apart: Sonarr has a file for %s that Axis does not see "
				"(not in Axis's index at its path, another size, linked elsewhere, or on an episode Axis numbers "
				"otherwise). Axis does not search for %s, so that no second copy is fetched, until the episode has a file "
				"in Axis (a later migration, Identify, or a link by hand), or you search for that episode "
				"yourself. Starting to search for the series leaves %s held.", unseen,
				unseen == 1 ? "episode is" : "episodes are", unseen == 1 ? "it" : "each", unseen == 1 ? "it" : "them",
				unseen == 1 ? "it" : "them");

			ADD(card, axis_web_storage_text("help series-held-episodes", text));
		}
		if (admin && (unseen > 0 || axis_tv_hold_stops(s->search_hold))) {
			/* A page that asks first, and changes nothing by being opened. */
			g_autofree gchar *start = g_strdup_printf("/series/%" G_GINT64_FORMAT "/start-searching", s->id);
			HtmxP *held = htmx_p_new();

			htmx_element_add_class(HTMX_ELEMENT(held), "help");
			htmx_element_add_class(HTMX_ELEMENT(held), "series-held-start");
			ADD(held, axis_web_browser_link(start, "Let Axis search for it"));
			ADD(card, held);
		}
	}
	if (admin) {
		HtmxDiv *row = htmx_div_new();
		g_autofree gchar *sync = g_strdup_printf("/series/%" G_GINT64_FORMAT "/sync", s->id);
		g_autofree gchar *remove = g_strdup_printf("/series/%" G_GINT64_FORMAT "/remove", s->id);

		/* The card's actions in one row, the one that removes last and set
		 * apart. */
		htmx_element_add_class(HTMX_ELEMENT(row), "film-actions");
		htmx_element_add_class(HTMX_ELEMENT(row), "settings-actions");
		/* While every wanted episode is in a search, the button says so. */
		ADD(row, series_search_act(request, work));
		/* A person's look at what the indexers have for all of it. */
		ADD(row, axis_tv_web_manual_act(request, s->id, AXIS_TV_SCOPE_SERIES, 0, -1, work->work,
			"Manual search of the whole series"));
		ADD(row, button_form(request, sync, "Update details now", "button-small", NULL));
		/* Its own page (axis-tv-web-files.c): the series only, or with its
		 * files, each said in full before anything is done. */
		{
			HtmxNode *link = axis_web_action_link_new(AXIS_WEB_ACTION_DANGER, remove, "Remove this series");

			htmx_element_add_class(HTMX_ELEMENT(link), "actions-apart");
			htmx_element_add_class(HTMX_ELEMENT(link), "series-remove-link");
			ADD(row, link);
		}
		ADD(card, row);
	}
	return card;
}

/*
 * "Anime numbering", for a series marked as anime (add-anime-support, A1):
 * that Axis numbers it by season, the state of the absolute numbers TheTVDB
 * gives its episodes (computed now, stored nowhere), what Axis does not do
 * with them yet, and, where it was migrated from Sonarr, what comparing
 * Sonarr's absolute numbers with TheTVDB's found.  %NULL for any other
 * series.
 */
static HtmxNode *
anime_card(
	const SeriesWork *work,
	gboolean          admin
){
	const AxisTvSeries *s = work->series;
	g_autofree gchar *state = NULL;
	AxisTvAbsolute absolute;
	HtmxNode *card;

	if (!s->anime)
		return NULL;
	card = axis_web_storage_card("Anime numbering");
	htmx_element_set_id(HTMX_ELEMENT(card), "anime-numbering");
	ADD(card, axis_web_storage_text(NULL, "This series is marked as anime. Axis numbers it by season, as media servers "
		"do (S06E12)."));
	axis_tv_absolute_state(s, work->places, &absolute);
	state = axis_tv_absolute_sentence(s, &absolute, work->tvdb_key);
	if (absolute.state == AXIS_TV_ABSOLUTE_NOT_USABLE) {
		ADD(card, axis_web_storage_text("notice notice-warning anime-state", state));
	} else if (absolute.state == AXIS_TV_ABSOLUTE_NO_SOURCE && admin && g_strcmp0(work->numbering_to, "tvdb") == 0) {
		/* With the page that changes its numbering, which shows how each
		 * episode would map and changes nothing until it is confirmed. */
		g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT "/numbering?to=tvdb", s->id);
		g_autofree gchar *words = g_strconcat(state, " ", NULL);
		HtmxP *line = htmx_p_new();
		HtmxSpan *text = htmx_span_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "anime-state");
		htmx_node_set_text_content(HTMX_NODE(text), words);
		ADD(line, text);
		ADD(line, axis_web_browser_link(href, "Change the episode numbering"));
		ADD(card, line);
	} else {
		ADD(card, axis_web_storage_text("anime-state", state));
	}
	/* What is matched (slice A2), and what a search asks for (slice A3). */
	if (absolute.state == AXIS_TV_ABSOLUTE_USABLE) {
		ADD(card, axis_web_storage_text("anime-matched", "A release or a file named by an absolute number (\"Title - "
			"137\") is matched to the one aired episode TheTVDB gives that number: on a manual search, where you can grab "
			"it; when a search of its own returns such a release; when a download is imported; and on \"Place by its "
			"name\". A name that states a season and an episode (\"Title S06E12\") is matched by them, as for any series. "
			"The history says each time a number was used, with both numbers."));
		ADD(card, axis_web_storage_text("help anime-refused", "Not read, each with its reason on the manual search: a "
			"season with a bare number (\"Title S2 - 05\"), an episode its season does not have (\"Title S01E137\"), a "
			"number no aired episode has, and a special named by a word such as OVA. Grab one by force from a manual "
			"search when you know what it holds."));
		ADD(card, axis_web_storage_text("help anime-bare", "A release named with the number right after the title and "
			"nothing that marks it as an episode (\"Title 137\") is listed on a manual search with what it holds, and no "
			"search grabs it: another title's name can look the same (a sequel \"Title 2\", a film \"Title 13\"). Grab "
			"this one, on the manual search, takes it. A number under the name of a season or a sequel (\"Title 2nd "
			"Season - 05\") is not read."));
		ADD(card, axis_web_storage_text("help anime-searched", "Searched for by absolute number too. For an episode that "
			"has one, Axis asks each indexer by season and episode, as for any series, and by the series' title with the "
			"number (\"Title 137\"); and once more with the romanised name, when the series' details give one. Every "
			"request is made in the anime category as well as in TV. A search's record names the requests it made. What "
			"comes back is matched by the rules above: asking in more ways takes nothing that would not be taken "
			"otherwise."));
		ADD(card, axis_web_storage_text("help anime-batches", "A season search also asks by the series' name alone, "
			"which is how a batch is found. A batch (\"Title - 01-12\") is taken as exactly the episodes its numbers map "
			"to, in one season or several, and only when every monitored episode it holds is wanted, none is being "
			"downloaded and none has a file kept by hand. Each of its files is then placed only on one of those "
			"episodes, by the number in the file's own name; a file named any other way is left for you to assign."));
	} else {
		ADD(card, axis_web_storage_text("help anime-searched", "While this series' absolute numbers cannot be used, a "
			"release named \"Title - 137\" is ruled out, and says so on the manual search; a release named \"Title "
			"S06E12\" is matched as for any series. Axis searches for it by season and episode, in the anime category "
			"as well as in TV, and not by absolute number."));
	}
	/* The record of the mixed forms, counted over its kept searches. */
	if (s->n_season_absolute > 0) {
		g_autofree gchar *text = g_strdup_printf("%u %s found by its searches %s a season with a bare number (such as "
			"\"S2 - 05\") and %s not read: a group's season is often not TheTVDB's. Each is listed with its reason on "
			"the search that found it.", s->n_season_absolute, s->n_season_absolute == 1 ? "release" : "releases",
			s->n_season_absolute == 1 ? "states" : "state", s->n_season_absolute == 1 ? "was" : "were");

		ADD(card, axis_web_storage_text("notice anime-mixed", text));
	}
	/* Migrated from Sonarr as anime: Sonarr's own numbers beside TheTVDB's,
	 * as the run found them.  A report: nothing was migrated differently. */
	if (s->brought_absolute != NULL) {
		AxisTvAbsoluteCompare compare;

		if (axis_tv_absolute_compare_parse(s->brought_absolute, &compare)) {
			g_autofree gchar *sentence = axis_tv_absolute_compare_sentence(&compare);
			g_autofree gchar *list = axis_tv_absolute_compare_list(&compare);
			g_autofree gchar *found = g_strdup_printf("When it was migrated from Sonarr: %s", sentence);

			ADD(card, axis_web_storage_text(compare.differ > 0 ? "notice notice-warning anime-compared" :
				"help anime-compared", found));
			if (list != NULL) {
				g_autofree gchar *listed = g_strdup_printf("Where they differ: %s.", list);

				ADD(card, axis_web_storage_text("help anime-differs", listed));
			}
		}
		axis_tv_absolute_compare_clear(&compare);
	}
	return card;
}

static const AxisWebColumn lacked_columns[] = {
	{ "Episode", AXIS_WEB_COL_TEXT },
	{ "Title", AXIS_WEB_COL_NAME },
	{ "File", AXIS_WEB_COL_WIDE },
	{ NULL, 0 }
};

/* The episodes a change of numbering kept without a counterpart, with their
 * files (add-metadata-tvdb): their numbers are the other source's. */
static HtmxNode *
lacked_card(
	const SeriesWork *work,
	gboolean          admin
){
	g_autofree gchar *heading_text = g_strdup_printf("Episodes %s lacks",
		axis_tv_source_label(work->series->episode_source));
	HtmxNode *card = NULL;
	HtmxNode *table = NULL;
	HtmxTbody *body = NULL;
	guint i;

	for (i = 0; work->lacked != NULL && i < work->lacked->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(work->lacked, i);
		g_autofree gchar *label = NULL;
		g_autofree gchar *file = NULL;
		HtmxTr *row;

		if (!e->gone || e->source == NULL || g_strcmp0(e->source, work->series->episode_source) == 0)
			continue;
		if (card == NULL) {
			g_autofree gchar *help = g_strdup_printf("These episodes have no counterpart in %s. Each is kept with its "
				"files and history, numbered as %s numbers it, and never searched for; its files stay on disk where "
				"they are.", axis_tv_source_label(work->series->episode_source), axis_tv_source_label(e->source));

			card = axis_web_storage_card(heading_text);
			htmx_element_set_id(HTMX_ELEMENT(card), "lacked");
			ADD(card, axis_web_storage_text("help", help));
			table = axis_web_table_new("series-lacked", lacked_columns);
			body = htmx_tbody_new();
		}
		label = axis_tv_episode_label(e->season, e->number);
		file = e->n_files == 0 ? g_strdup("No file") : e->n_files == 1 ? g_strdup(e->file_path) :
			g_strdup_printf("%s and %u more", e->file_path, e->n_files - 1);
		row = htmx_tr_new();
		{
			g_autofree gchar *numbered = g_strdup_printf("%s (%s)", label, axis_tv_source_label(e->source));

			ADD(row, cell_text(numbered));
		}
		ADD(row, cell_node(bdi_text(e->title != NULL ? e->title : "Untitled")));
		ADD(row, cell_node(axis_web_breakable(file)));
		ADD(body, row);
	}
	if (card == NULL)
		return NULL;
	ADD(table, body);
	ADD(card, table);
	if (admin) {
		g_autofree gchar *links = g_strdup_printf("/series/%" G_GINT64_FORMAT "/links#linked", work->series->id);

		ADD(card, axis_web_browser_link(links, "Move or unlink these files' links"));
	}
	return card;
}

static const AxisWebColumn misplaced_columns[] = {
	{ "File", AXIS_WEB_COL_WIDE },
	{ "On", AXIS_WEB_COL_TEXT },
	{ "Its name says", AXIS_WEB_COL_TEXT },
	{ "", AXIS_WEB_COL_CONTROLS },
	{ NULL, 0 }
};

/* The files whose names, read under the numbering the series follows, say
 * another episode than the one they are on; an administrator's, with the
 * way to place each by its name (its own confirmation first). */
static HtmxNode *
misplaced_card(
	const SeriesWork *work,
	gboolean          earlier
){
	HtmxNode *card;
	HtmxNode *table;
	HtmxTbody *body;
	guint placeable = 0;
	guint shown = 0;
	guint i;

	if (work->misplaced == NULL)
		return NULL;
	for (i = 0; i < work->misplaced->len; i++)
		shown += ((const AxisTvMisplaced *)g_ptr_array_index(work->misplaced, i))->earlier == earlier;
	if (shown == 0)
		return NULL;
	if (earlier) {
		card = axis_web_storage_card("Named by Axis under the earlier numbering");
		htmx_element_set_id(HTMX_ELEMENT(card), "misplaced-earlier");
		ADD(card, axis_web_storage_text("help", "An import by Axis linked each of these files, or its name was read "
			"under another numbering than the one the series follows. Axis names a file by the number its episode had "
			"then, so the name is probably just the old number and the episode the file is on is right. They are never "
			"placed all at once. Placing one by its name asks you to confirm it first."));
	} else {
		card = axis_web_storage_card("Files whose names say another episode");
		htmx_element_set_id(HTMX_ELEMENT(card), "misplaced");
		ADD(card, axis_web_storage_text("help", "Each of these files was found by identification under the numbering "
			"the series follows, and its name says another episode than the one it is on. Placing one by its name moves "
			"only its link, never the file on disk, and shows what changes before it does."));
	}
	table = axis_web_table_new("series-misplaced", misplaced_columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->misplaced->len; i++) {
		const AxisTvMisplaced *m = g_ptr_array_index(work->misplaced, i);
		g_autofree gchar *on = NULL;
		g_autofree gchar *says = NULL;
		HtmxTr *row;
		HtmxDiv *controls;

		if (m->earlier != earlier)
			continue;
		on = axis_tv_episode_label(m->season, m->number);
		says = axis_tv_episode_label(m->name_season, m->name_number);
		row = htmx_tr_new();
		controls = htmx_div_new();
		ADD(row, cell_node(axis_web_breakable(m->path)));
		ADD(row, cell_text(on));
		ADD(row, cell_text(says));
		htmx_element_add_class(HTMX_ELEMENT(controls), "film-actions");
		/* The row says what placing this one file alone does; what the files
		 * make of each other together is Place all's to say. */
		if (m->all_placed)
			placeable++;
		if (m->refused == NULL) {
			g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT "/place?file=%" G_GINT64_FORMAT,
				work->series->id, m->file_id);

			ADD(controls, axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, href, "Place by its name"));
		} else {
			ADD(controls, axis_web_storage_text("help", m->refused));
		}
		ADD(row, cell_node(HTMX_NODE(controls)));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	if (!earlier && placeable > 1) {
		g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT "/place?file=all", work->series->id);

		ADD(card, axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, href, "Place all by their names"));
	}
	return card;
}

/* The topics a series' page follows: its searches, and its title's
 * downloads. */
static void
series_topics(
	const AxisTvSeries *series,
	gchar             **topics
){
	g_autofree gchar *key = g_strdup_printf(AXIS_TV_SEARCH_KEY_PREFIX "%" G_GINT64_FORMAT ":", series->id);

	topics[0] = axis_web_activity_topic(key);
	topics[1] = axis_web_activity_title_topic(series->title_id);
	topics[2] = NULL;
}

/* The notice of what was just done; a click the work in hand took is said
 * with where that work stands, for the row or card it came back to. */
static gchar *
series_notice(
	const SeriesWork *work,
	HtmxRequest      *request
){
	const gchar *place = axis_web_place_of(request);
	AxisTvScope scope = AXIS_TV_SCOPE_SERIES;
	g_autofree gchar *episode = NULL;
	gint64 item = 0;
	gint season = -1;
	gchar *answer;
	guint i;

	/* What was done at another title's card on this page (More like this) is
	 * said there, by the part that draws the card. */
	if (place != NULL && g_str_has_prefix(place, "title-"))
		return NULL;
	/* (A search of one episode that found it not wanted says nothing of the
	 * episodes held apart: they are not why.) */
	if (g_strcmp0(work->done, "already_searching") != 0 && g_strcmp0(work->done, "searched_recently") != 0)
		return axis_tv_web_done_text_apart(work->done, work->series, g_strcmp0(work->done, "nothing_wanted") == 0 &&
			place != NULL && g_str_has_prefix(place, "episode-") ? 0 : work->figures.held);
	if (place != NULL && g_str_has_prefix(place, "episode-")) {
		g_ascii_string_to_signed(place + strlen("episode-"), 10, 1, G_MAXINT64, &item, NULL);
		/* (Of the season shown: the one that holds it, series_open().) */
		for (i = 0; work->episodes != NULL && i < work->episodes->len; i++) {
			const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);

			if (e->id != item)
				continue;
			scope = AXIS_TV_SCOPE_EPISODE;
			season = e->season;
			episode = axis_tv_episode_label(e->season, e->number);
		}
	} else if (place != NULL && g_str_has_prefix(place, "season-")) {
		gint64 number = 0;

		if (g_ascii_string_to_signed(place + strlen("season-"), 10, 0, 10000, &number, NULL)) {
			scope = AXIS_TV_SCOPE_SEASON;
			item = number;
			season = (gint)number;
		}
	}
	answer = axis_tv_web_answer(work->done, work->series->id, scope, scope == AXIS_TV_SCOPE_SERIES ? 0 : item, season,
		episode, work->episodes, work->work);
	return answer != NULL ? answer : axis_tv_web_done_text_apart(work->done, work->series, work->figures.held);
}

/*
 * The page's probe (axis_web_activity_probe()), which sends the seasons whose
 * rows the page has: each drawn season's body has a hidden field "open" of
 * the class SEASON_SHOWN (season_body()), and the probe includes them all,
 * with an empty one of its own so that its selector always finds one.
 */
static HtmxNode *
series_probe(
	HtmxRequest        *request,
	const SeriesWork   *work,
	const gchar *const *topics
){
	g_autofree gchar *url = g_strdup_printf("/series/%" G_GINT64_FORMAT "/activity", work->series->id);
	g_autofree gchar *trigger = axis_tv_web_trigger(work->work, work->figures.in_flight);
	HtmxNode *probe = axis_web_activity_probe(request, url, topics, trigger);
	HtmxNode *none = axis_web_auth_hidden("open", "");

	htmx_element_set_attribute(HTMX_ELEMENT(probe), "hx-include", "." SEASON_SHOWN);
	htmx_element_add_class(HTMX_ELEMENT(none), SEASON_SHOWN);
	ADD(probe, none);
	return probe;
}

/* The live fragment: every line and search button of the page, out of band,
 * drawn as the page draws them: the series', and those of the seasons whose
 * rows the page has (their episodes alone are read). */
static HtmxResponse *
series_lines_done(
	HtmxRequest *request,
	SeriesWork  *work
){
	gboolean admin = axis_web_request_is_admin(request);
	g_autoptr(HtmxFragment) fragment = htmx_fragment_new();
	g_autoptr(GArray) seasons = g_array_new(FALSE, FALSE, sizeof(gint));
	guint i;
	guint k;

	axis_web_activity_add_oob(HTMX_NODE(fragment), axis_tv_web_series_line(work->series, work->figures.downloading,
		work->work));
	if (admin) {
		axis_web_activity_add_oob(HTMX_NODE(fragment), series_search_act(request, work));
		axis_web_activity_add_oob(HTMX_NODE(fragment), axis_tv_web_manual_act(request, work->series->id,
			AXIS_TV_SCOPE_SERIES, 0, -1, work->work, "Manual search of the whole series"));
	}
	for (i = 0; work->episodes != NULL && i < work->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);
		gboolean known = FALSE;

		if (e->gone)
			continue;
		axis_web_activity_add_oob(HTMX_NODE(fragment), axis_tv_web_episode_line(work->series, e, work->work));
		if (admin) {
			axis_web_activity_add_oob(HTMX_NODE(fragment), episode_search_act(request, work, e));
			axis_web_activity_add_oob(HTMX_NODE(fragment), axis_tv_web_manual_act(request, e->series_id,
				AXIS_TV_SCOPE_EPISODE, e->id, e->season, work->work, "Manual search"));
		}
		for (k = 0; k < seasons->len && !known; k++)
			known = g_array_index(seasons, gint, k) == e->season;
		if (!known)
			g_array_append_val(seasons, e->season);
	}
	for (k = 0; k < seasons->len; k++) {
		gint season = g_array_index(seasons, gint, k);

		axis_web_activity_add_oob(HTMX_NODE(fragment), axis_tv_web_season_line(work->series, season, work->work));
		if (!admin)
			continue;
		axis_web_activity_add_oob(HTMX_NODE(fragment), season_search_act(request, work, season, FALSE));
		axis_web_activity_add_oob(HTMX_NODE(fragment), axis_tv_web_manual_act(request, work->series->id,
			AXIS_TV_SCOPE_SEASON, season, season, work->work, "Manual search of the season"));
		axis_web_activity_add_oob(HTMX_NODE(fragment), season_search_act(request, work, season, TRUE));
	}
	/* The probe again, with when to ask next. */
	axis_web_activity_add_oob(HTMX_NODE(fragment), series_probe(NULL, work, NULL));
	return axis_web_activity_respond(HTMX_NODE(fragment));
}

/*
 * GET /series/:id/start-searching: what "Let Axis search for it" would do,
 * before it does it.  Opening it writes nothing.  The episodes Sonarr has
 * files for that Axis does not see are counted, and stay held unless the box
 * is ticked (it is not ticked for anyone): one press must not send Axis after
 * a second copy of each.
 */
static HtmxResponse *
series_start_done(
	HtmxRequest      *request,
	const SeriesWork *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	const AxisTvSeries *s = work->series;
	g_autofree gchar *label = axis_tv_series_label(s->title, s->year);
	g_autofree gchar *head = g_strdup_printf("Let Axis search for %s", label);
	g_autofree gchar *back = g_strdup_printf("/series/%" G_GINT64_FORMAT, s->id);
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/start-searching", s->id);
	gboolean held = axis_tv_hold_stops(s->search_hold);
	HtmxNode *card = axis_web_storage_card("What this starts");
	HtmxNode *form;
	HtmxP *away = htmx_p_new();
	guint unseen = work->figures.held;

	ADD(content, heading(1, head));
	htmx_element_set_id(HTMX_ELEMENT(card), "start-searching");
	if (!held && unseen == 0) {
		ADD(card, axis_web_storage_text(NULL, "Nothing of this series is held: Axis searches for it by itself already."));
		ADD(away, axis_web_browser_link(back, "Back to the series"));
		ADD(card, away);
		ADD(content, card);
		return axis_web_page_respond(request, head, HTMX_NODE(content));
	}
	ADD(card, axis_web_storage_text(NULL, held ? "This series was migrated from Sonarr and is held: Axis searches "
		"for nothing of it by itself. Confirming ends that. Axis then searches for its wanted episodes at the "
		"scheduler's ordinary pace; nothing is searched for at once." : "Axis searches for this series by itself "
		"already. Only the episodes below are held."));
	if (unseen > 0) {
		g_autofree gchar *text = g_strdup_printf("Sonarr has a file for %u %s that Axis does not see (not in Axis's index "
			"at its path, another size, linked elsewhere, or on an episode Axis numbers otherwise). %s held, so that "
			"no second copy is downloaded, unless you tick the box.", unseen, unseen == 1 ? "episode" : "episodes",
			unseen == 1 ? "It stays" : "They stay");

		ADD(card, axis_web_storage_text("series-start-unseen-count", text));
	} else {
		ADD(card, axis_web_storage_text(NULL, "Sonarr has no file for an episode of it that Axis does not see."));
	}
	ADD(card, axis_web_storage_text("help", "Opening this page changed nothing."));
	form = axis_web_auth_post_form(request, action);
	if (unseen > 0)
		ADD(form, check_field("series-start-unseen", "Search for those too; a second copy may be downloaded", "unseen",
			FALSE));
	ADD(form, axis_web_auth_button("Let Axis search for it", "button-primary"));
	ADD(card, form);
	ADD(away, axis_web_browser_link(back, "Cancel, and go back to the series"));
	ADD(card, away);
	ADD(content, card);
	return axis_web_page_respond(request, head, HTMX_NODE(content));
}

/* Whether the page draws the rows of @season. */
static gboolean
season_shown(
	const SeriesWork *work,
	gint              season
){
	guint i;

	for (i = 0; work->shown != NULL && i < work->shown->len; i++) {
		if (g_array_index(work->shown, gint, i) == season)
			return TRUE;
	}
	return FALSE;
}

/* GET /series/:id/season/:n from htmx: the season's body, which takes the
 * place of the closed season's (season_section()). */
static HtmxResponse *
season_done(
	HtmxRequest *request,
	SeriesWork  *work
){
	g_autoptr(HtmxNode) body = season_body(request, work, work->season_only, axis_web_request_is_admin(request));
	g_autofree gchar *markup = htmx_element_render(HTMX_ELEMENT(body));
	HtmxResponse *response = htmx_response_new();

	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	htmx_response_add_header(response, "Cache-Control", "no-store");
	return response;
}

static HtmxResponse *
series_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	SeriesWork *work = data;
	gboolean admin = axis_web_request_is_admin(request);
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *label = NULL;
	g_autofree gchar *title_href = NULL;
	const GArray *seasons;
	gchar *topics[3];
	AxisWebNotice notice;
	HtmxResponse *response;
	HtmxNode *card;
	HtmxDiv *head;
	HtmxDiv *info;
	AxisMetaTitle title;
	guint gone;
	guint i;
	guint k;

	if (g_error_matches(work->error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", work->season_only >= 0 ? "There is no such season." :
			"There is no such series.");
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->season_only >= 0)
		return season_done(request, work);
	if (work->lines_only)
		return series_lines_done(request, work);
	if (work->start_only)
		return series_start_done(request, work);
	label = axis_tv_series_label(work->series->title, work->series->year);
	title_href = g_strdup_printf("/title/%" G_GINT64_FORMAT, work->series->title_id);
	/* Opened from a list (the search results): back to it, at this series'
	 * card. */
	{
		HtmxNode *back = axis_web_back_line_new(request, work->series->title_id);

		if (back != NULL)
			ADD(content, back);
	}
	/* At the row or card the post came back to; else at the top. */
	axis_web_notice_begin(&notice, request, FALSE, series_notice(work, request), HTMX_NODE(content));
	work->notice = &notice;

	/* The head: poster, name, state and how complete. */
	head = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(head), "series-head");
	memset(&title, 0, sizeof(title));
	title.id = work->series->title_id;
	title.kind = AXIS_META_KIND_SERIES;
	title.title = work->series->title;
	title.year = work->series->year;
	title.provider = work->series->provider;
	title.poster_ref = work->series->poster_ref;
	ADD(head, axis_web_meta_poster_new(&title, work->poster, FALSE, 0));
	info = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(info), "series-info");
	ADD(info, heading(1, label));
	{
		HtmxDiv *line = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "film-state-line");
		ADD(line, axis_tv_web_mark(work->summary->state));
		if (work->summary->attention->len == 0)
			ADD(line, axis_web_storage_text("film-reason", work->summary->reason));
		ADD(info, line);
	}
	/* What Axis is doing for it now. */
	ADD(info, axis_tv_web_series_line(work->series, work->figures.downloading, work->work));
	/* What needs attention, each reason with where it is put right. */
	if (work->summary->attention->len > 0) {
		ADD(info, axis_tv_web_attention(work->summary, admin));
		/* Many of them at once: on Wanted, this series' alone. */
		if (admin) {
			g_autofree gchar *many = g_strdup_printf("/series/wanted?state=attention&series=%" G_GINT64_FORMAT,
				work->series->id);

			ADD(info, axis_web_browser_link(many, "Stop monitoring several of these at once"));
		}
	}
	ADD(info, axis_tv_web_completeness(work->summary));
	{
		HtmxP *line = htmx_p_new();
		HtmxSpan *text = htmx_span_new();
		g_autofree gchar *words = g_strdup_printf("Quality profile: %s. ", work->series->profile_name != NULL ?
			work->series->profile_name : "none");

		/* (The way to its settings is the first button of the row below.) */
		htmx_element_add_class(HTMX_ELEMENT(line), "series-profile-line");
		htmx_node_set_text_content(HTMX_NODE(text), words);
		ADD(line, text);
		ADD(info, line);
	}
	ADD(info, axis_web_browser_link(title_href, "Series overview"));
	/* Its row of actions: what edits it first (the settings card, on this
	 * page), what removes it, with or without its files, last on its own page
	 * that confirms (delete-with-files). */
	{
		g_autoptr(AxisWebActionRow) row = axis_web_action_row_new(request);

		axis_web_action_row_set_small(row);
		/* (Named for the card, to save room: the owner's exception to a label
		 * being a verb.) */
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "#settings", "Series settings");
		if (admin) {
			g_autofree gchar *remove = g_strdup_printf("/series/%" G_GINT64_FORMAT "/remove", work->series->id);

			axis_web_action_row_link(row, AXIS_WEB_ACTION_DANGER, remove, "Remove");
		}
		ADD(info, axis_web_action_row_end(g_steal_pointer(&row)));
	}
	/* The deletion of some of its files, under way or just ended. */
	if (work->files_job != NULL)
		ADD(info, axis_web_title_files_job_notice(work->files_job));
	ADD(head, info);
	ADD(content, head);
	/* What of it is monitored, and the one form for all of it. */
	ADD(content, monitoring_card(request, work, admin));

	/* The seasons, the latest first, the specials last: each counted by
	 * the database, and the rows of the one that is open alone
	 * (season-on-open). */
	seasons = work->figures.seasons;
	card = axis_web_storage_card("Episodes by season");
	/* Whose numbering the seasons are (add-metadata-tvdb), with TheTVDB's
	 * notice beside them when they are its. */
	{
		g_autofree gchar *whose = g_strdup_printf("Numbered as %s numbers them.",
			axis_tv_source_label(work->series->episode_source));
		const AxisMetaProviderInfo *tvdb = axis_tv_source_is_tvdb(work->series->episode_source) ?
			axis_meta_provider_find(self->meta, "tvdb") : NULL;
		HtmxNode *source = axis_web_storage_text("help seasons-source", whose);

		ADD(card, source);
		if (tvdb != NULL)
			ADD(card, axis_web_meta_attribution(tvdb));
		/* (Why it is not refreshed is the administrators' to put right.) */
		if (admin && work->not_refreshed != NULL)
			ADD(card, axis_web_storage_text("notice notice-warning", work->not_refreshed));
		/* Which file is which episode's, by hand (add-force-grab-and-assign). */
		if (admin) {
			g_autofree gchar *links = g_strdup_printf("/series/%" G_GINT64_FORMAT "/links", work->series->id);

			ADD(card, axis_web_browser_link(links, "Files and links"));
		}
	}
	if (seasons->len == 0) {
		g_autofree gchar *text = g_strdup_printf("No episodes are known yet: %s lists none, or its seasons have not "
			"been fetched. \"Update details now\" asks for them.",
			axis_tv_source_is_tvdb(work->series->episode_source) ? "TheTVDB" : "TMDb");

		ADD(card, axis_web_storage_text("help", text));
	}
	for (k = seasons->len; k > 0; k--) {
		const AxisTvSeasonFigures *f = &g_array_index(seasons, AxisTvSeasonFigures, k - 1);

		if (f->season == 0)
			continue;
		ADD(card, season_section(request, work, f, season_shown(work, f->season), admin));
	}
	for (k = 0; k < seasons->len; k++) {
		const AxisTvSeasonFigures *f = &g_array_index(seasons, AxisTvSeasonFigures, k);

		if (f->season == 0)
			ADD(card, season_section(request, work, f, season_shown(work, 0), admin));
	}
	ADD(content, card);
	card = lacked_card(work, admin);
	if (card != NULL)
		ADD(content, card);
	card = admin ? misplaced_card(work, FALSE) : NULL;
	if (card != NULL)
		ADD(content, card);
	card = admin ? misplaced_card(work, TRUE) : NULL;
	if (card != NULL)
		ADD(content, card);
	/* (Those a change of numbering left are in the card above.) */
	gone = work->figures.gone;
	if (gone > 0) {
		g_autofree gchar *text = g_strdup_printf("%u %s no longer in %s: kept with %s files and history, "
			"never searched for.", gone, gone == 1 ? "episode is" : "episodes are",
			axis_tv_source_list_name(work->series->episode_source), gone == 1 ? "its" : "their");

		ADD(content, axis_web_storage_text("help", text));
	}
	card = unplaced_card(work->disk);
	if (card != NULL)
		ADD(content, card);
	card = folders_card(work->disk);
	if (card != NULL)
		ADD(content, card);
	card = anime_card(work, admin);
	if (card != NULL)
		ADD(content, card);
	ADD(content, facts_card(request, work, admin));
	ADD(content, events_card(work->events));
	/* Other series like this one (Discover's card, when it is on), last. */
	card = axis_web_title_more_new(request, AXIS_META_KIND_SERIES, work->series->title_id);
	if (card != NULL)
		ADD(content, card);
	axis_web_notice_end(&notice);
	work->notice = NULL;
	/* Its lines follow what happens, by the hub. */
	series_topics(work->series, topics);
	ADD(content, series_probe(request, work, (const gchar *const *)topics));
	for (i = 0; topics[i] != NULL; i++)
		g_free(topics[i]);
	{
		g_autofree gchar *page_title = g_strdup_printf("%s: episodes and downloads", label);

		response = axis_web_page_respond(request, page_title, HTMX_NODE(content));
	}
	return response;
}

static HtmxResponse *
handle_series(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SeriesWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *season = htmx_request_get_query_param(request, "season");
	const gchar *episode = htmx_request_get_query_param(request, "episode");
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *place = axis_web_place_of(request);
	guint64 value = 0;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	work = series_work_new(id);
	work->season_asked = season != NULL && g_ascii_string_to_unsigned(season, 10, 0, 10000, &value, NULL);
	work->open_season = work->season_asked ? (gint)value : -1;
	/* The season that holds ?episode=ID opens, or the one of the row a post
	 * came back to (when it did not name the season). */
	if (episode != NULL && g_ascii_string_to_unsigned(episode, 10, 1, G_MAXINT64, &value, NULL))
		work->open_episode = (gint64)value;
	else if (place != NULL && g_str_has_prefix(place, "episode-") &&
	         g_ascii_string_to_unsigned(place + strlen("episode-"), 10, 1, G_MAXINT64, &value, NULL))
		work->open_episode = (gint64)value;
	else if (!work->season_asked && place != NULL && g_str_has_prefix(place, "season-") &&
	         g_ascii_string_to_unsigned(place + strlen("season-"), 10, 0, 10000, &value, NULL)) {
		work->season_asked = TRUE;
		work->open_season = (gint)value;
	}
	{
		g_autofree gchar *known = axis_tv_web_done_text(done, NULL, NULL);

		if (known != NULL)
			work->done = g_strdup(done);
	}
	if (axis_web_request_is_admin(request)) {
		AxisWeb *web = axis_web_from_request(request);
		AxisModuleRegistry *registry = web != NULL ? axis_web_get_registry(web) : NULL;

		work->youtube_module = registry != NULL && axis_module_registry_is_enabled(registry, AXIS_YOUTUBE_MODULE_ID);
	}
	return axis_tv_web_dispatch(user_data, request, series_run, series_done, work, series_work_free);
}

/* The most seasons the live fragment draws the lines of. */
#define SEASONS_SHOWN_MAX 1000

/* GET /series/:id/activity: the page's lines and search buttons, out of
 * band (what its probe asks for when the hub says something changed): the
 * series', and those of the seasons whose rows the page has, which it names
 * as ?open=N, once each (series_probe()). */
static HtmxResponse *
handle_series_lines(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SeriesWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *query = htmx_request_get_query(request);
	g_auto(GStrv) pairs = NULL;
	guint i;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	work = series_work_new(id);
	work->lines_only = TRUE;
	/* (A field repeated: read from the query itself.  Anything else in it,
	 * and an empty or a bad number, is passed over.) */
	pairs = query != NULL ? g_strsplit(query, "&", 2 * SEASONS_SHOWN_MAX) : NULL;
	for (i = 0; pairs != NULL && pairs[i] != NULL && work->shown->len < SEASONS_SHOWN_MAX; i++) {
		guint64 value = 0;
		gboolean known = FALSE;
		guint k;

		if (!g_str_has_prefix(pairs[i], "open=") ||
		    !g_ascii_string_to_unsigned(pairs[i] + strlen("open="), 10, 0, 10000, &value, NULL))
			continue;
		for (k = 0; k < work->shown->len && !known; k++)
			known = g_array_index(work->shown, gint, k) == (gint)value;
		if (!known) {
			gint season = (gint)value;

			g_array_append_val(work->shown, season);
		}
	}
	return axis_tv_web_dispatch(user_data, request, series_run, series_done, work, series_work_free);
}

/*
 * GET /series/:id/season/:n: a season's rows and buttons, which htmx puts
 * in the page when a person opens a closed season (season-on-open).  Not
 * from htmx (a browser without scripts, a link): the page with that season
 * open.  404 for a series or a season that is not there.
 */
static HtmxResponse *
handle_series_season(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SeriesWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *number = params != NULL ? g_hash_table_lookup(params, "number") : NULL;
	guint64 value = 0;

	if (id <= 0 || number == NULL || !g_ascii_string_to_unsigned(number, 10, 0, 10000, &value, NULL))
		return axis_web_error_respond(request, 404, "Not found", "There is no such season.");
	if (!htmx_request_is_htmx(request)) {
		g_autofree gchar *page = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d#season-%d", id, (gint)value,
			(gint)value);

		return axis_web_auth_redirect(request, page);
	}
	work = series_work_new(id);
	work->season_only = (gint)value;
	if (axis_web_request_is_admin(request)) {
		AxisWeb *web = axis_web_from_request(request);
		AxisModuleRegistry *registry = web != NULL ? axis_web_get_registry(web) : NULL;

		work->youtube_module = registry != NULL && axis_module_registry_is_enabled(registry, AXIS_YOUTUBE_MODULE_ID);
	}
	return axis_tv_web_dispatch(user_data, request, series_run, series_done, work, series_work_free);
}

/* GET /series/:id/start-searching: the confirmation (series_start_done()). */
static HtmxResponse *
handle_series_start(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SeriesWork *work;
	gint64 id = axis_web_storage_param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	work = series_work_new(id);
	work->start_only = TRUE;
	return axis_tv_web_dispatch(user_data, request, series_run, series_done, work, series_work_free);
}

/* ── What is on disk of a series ────────────────────────────────── */

static const AxisWebColumn unplaced_columns[] = {
	{ "File", AXIS_WEB_COL_NAME },
	{ "Why it is on no episode", AXIS_WEB_COL_WIDE },
	{ "Size", AXIS_WEB_COL_SIZE },
	{ NULL, 0 }
};

static const AxisWebColumn folder_columns[] = {
	{ "Folder", AXIS_WEB_COL_NAME },
	{ "Disk", AXIS_WEB_COL_TEXT },
	{ "Videos", AXIS_WEB_COL_TEXT },
	{ "Recognised", AXIS_WEB_COL_TEXT },
	{ NULL, 0 }
};

static HtmxNode *
size_cell(gint64 size)
{
	g_autofree gchar *text = size >= 0 ? axis_size_format((guint64)size) : g_strdup("");

	return cell_text(text);
}

static HtmxNode *
file_place(const AxisTvDiskFile *f)
{
	HtmxDiv *box = htmx_div_new();
	g_autofree gchar *where = g_strdup_printf("%s: ", f->root_name != NULL ? f->root_name : "a library folder");

	htmx_element_add_class(HTMX_ELEMENT(box), "identify-line");
	ADD(box, axis_web_storage_text("episode-reason", where));
	/* Its name leads to its own page (Delete this file, among others). */
	if (f->file_id > 0) {
		g_autofree gchar *href = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, f->file_id);
		HtmxA *link = htmx_a_new_with_href(href);

		ADD(link, axis_web_browser_name_node(f->rel_path));
		ADD(box, link);
	} else
		ADD(box, axis_web_browser_name_node(f->rel_path));
	if (f->away)
		ADD(box, axis_web_browser_badge("Disk offline", "badge-note"));
	return HTMX_NODE(box);
}

/* The files of a series' folders on disk that are on no episode of its
 * data, each with why; %NULL when there are none. */
static HtmxNode *
unplaced_card(const AxisTvDiskDetail *detail)
{
	HtmxNode *card;
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	if (detail == NULL || detail->unplaced->len == 0)
		return NULL;
	card = axis_web_storage_card("Files on disk on no episode");
	ADD(card, axis_web_storage_text("help", "Identify reads each video in the series' folders for the episodes its "
		"name holds. These hold none of the series' episodes, so they count for none, and nothing is done with them "
		"by itself. Each can be deleted from its own page (open its name, then Delete this file); removing the series "
		"with its files, or deleting the files of a series Axis does not manage, deletes them too."));
	table = axis_web_table_new("series-unplaced", unplaced_columns);
	body = htmx_tbody_new();
	for (i = 0; i < detail->unplaced->len; i++) {
		const AxisTvDiskFile *f = g_ptr_array_index(detail->unplaced, i);
		HtmxTr *row = htmx_tr_new();
		g_autofree gchar *why = f->reason != NULL ? g_strdup_printf("%c%s.", g_ascii_toupper(f->reason[0]),
			f->reason + 1) : g_strdup("");

		ADD(row, cell_node(file_place(f)));
		ADD(row, cell_text(why));
		ADD(row, size_cell(f->size));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static const gchar *
linked_words(const gchar *how)
{
	if (g_strcmp0(how, "auto") == 0)
		return "By Identify, sure";
	if (g_strcmp0(how, "confirmed") == 0)
		return "Confirmed by a person";
	if (g_strcmp0(how, "chosen") == 0)
		return "Chosen by a person";
	if (g_strcmp0(how, "imported") == 0)
		return "Imported by Axis";
	return "";
}

/* The folders identification linked to the series; %NULL for none. */
static HtmxNode *
folders_card(const AxisTvDiskDetail *detail)
{
	HtmxNode *card;
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	if (detail == NULL || detail->folders->len == 0)
		return NULL;
	card = axis_web_storage_card(detail->folders->len == 1 ? "Folder of this series on disk" : "Folders of this series on disk");
	if (detail->folders->len > 1)
		ADD(card, axis_web_storage_text("help", "The series is in more than one folder (on more than one disk, or in "
			"more than one library folder): its episodes are read from all of them, and an episode in two of them has two "
			"copies."));
	table = axis_web_table_new("series-folders", folder_columns);
	body = htmx_tbody_new();
	for (i = 0; i < detail->folders->len; i++) {
		const AxisTvDiskFolder *folder = g_ptr_array_index(detail->folders, i);
		g_autofree gchar *href = g_strdup_printf("/identify/units/%" G_GINT64_FORMAT, folder->identity_id);
		g_autofree gchar *count = g_strdup_printf("%u", folder->n_files);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *name = htmx_td_new();
		HtmxDiv *disk = htmx_div_new();
		HtmxA *link = htmx_a_new_with_href(href);
		g_autofree gchar *where = g_strdup_printf("%s: ", folder->root_name != NULL ? folder->root_name : "a library folder");

		ADD(name, axis_web_storage_text("episode-reason", where));
		ADD(link, axis_web_browser_name_node(folder->rel_path));
		ADD(name, link);
		ADD(row, name);
		ADD(disk, bdi_text(folder->volume_name));
		if (folder->away)
			ADD(disk, axis_web_browser_badge("Disk offline", "badge-note"));
		ADD(row, cell_node(HTMX_NODE(disk)));
		ADD(row, cell_text(count));
		ADD(row, cell_text(linked_words(folder->linked_how)));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

typedef struct
{
	gint64            title_id;
	gchar            *done;
	AxisTvDiskDetail *detail;
	AxisMetaTitle    *title;	/* brief: for the poster and the heading */
	gchar            *poster;
	gint64            managed_id;	/* the series that manages it, when one does */
	AxisTvChoices     choices;
	gboolean          choices_read;
	AxisTvRules       rules;
	GError           *error;
} DiskWork;

static void
disk_work_free(gpointer data)
{
	DiskWork *work = data;

	g_free(work->done);
	axis_tv_disk_detail_free(work->detail);
	axis_meta_title_free(work->title);
	g_free(work->poster);
	axis_tv_choices_clear(&work->choices);
	g_clear_error(&work->error);
	g_free(work);
}

static void
disk_run(
	AxisTv   *self,
	gpointer  data
){
	DiskWork *work = data;
	g_autoptr(AxisDbResult) rows = NULL;
	g_autofree gchar *title = axis_tv_int_text(work->title_id);
	g_autoptr(GError) local = NULL;
	const gchar *params[1];

	axis_tv_get_rules(self, &work->rules);
	params[0] = title;
	if (!axis_db_pool_exec(self->pool, "SELECT t.kind, t.provider, t.provider_id, t.title, t.year, t.poster_ref,"
	        " (SELECT s.id FROM series s WHERE s.title_id = t.id) FROM meta_title t WHERE t.id = $1::bigint", 1, params,
	        &rows, &work->error))
		return;
	if (axis_db_result_get_n_rows(rows) == 0 || g_strcmp0(axis_db_result_get_text(rows, 0, 0), "series") != 0) {
		g_set_error_literal(&work->error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "there is no such series on disk");
		return;
	}
	axis_db_result_get_int64(rows, 0, 6, &work->managed_id);
	if (work->managed_id > 0)
		return;
	work->title = axis_meta_title_new(AXIS_META_KIND_SERIES);
	work->title->id = work->title_id;
	work->title->provider = g_strdup(axis_db_result_get_text(rows, 0, 1));
	work->title->provider_id = g_strdup(axis_db_result_get_text(rows, 0, 2));
	work->title->title = g_strdup(axis_db_result_get_text(rows, 0, 3));
	{
		gint64 year = 0;

		axis_db_result_get_int64(rows, 0, 4, &year);
		work->title->year = (gint)year;
	}
	work->title->poster_ref = g_strdup(axis_db_result_get_text(rows, 0, 5));
	if (!axis_tv_get_disk_detail(self, work->title_id, &work->detail, &work->error))
		return;
	if (work->detail->facts == NULL) {
		g_set_error_literal(&work->error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND, "there is no such series on disk");
		return;
	}
	work->poster = axis_meta_artwork_find(self->meta, work->title->provider, work->title->poster_ref,
		AXIS_META_ART_POSTER_SMALL, TRUE);
	work->choices_read = axis_tv_web_read_choices(self, &work->choices, &local);
}

/* "On disk", "Missing", "Not aired": an episode of a series on disk. */
static HtmxNode *
disk_mark(
	const AxisTvDiskEpisode *e,
	const AxisTvRules       *rules
){
	HtmxSpan *mark;

	if (e->files->len > 0) {
		g_autofree gchar *css = g_strdup_printf("film-mark-%s", axis_tv_state_name(AXIS_TV_IN_LIBRARY));

		mark = htmx_span_new();
		htmx_element_add_class(HTMX_ELEMENT(mark), "film-mark");
		htmx_element_add_class(HTMX_ELEMENT(mark), css);
		htmx_element_set_attribute(HTMX_ELEMENT(mark), "title", "On disk");
		htmx_node_set_text_content(HTMX_NODE(mark), "On disk");
		return HTMX_NODE(mark);
	}
	if (e->air_date == NULL || strcmp(e->air_date, rules->today) > 0)
		return axis_tv_web_mark(AXIS_TV_NOT_AIRED);
	mark = htmx_span_new();
	htmx_element_add_class(HTMX_ELEMENT(mark), "film-mark");
	htmx_element_add_class(HTMX_ELEMENT(mark), "film-mark-unmonitored");
	htmx_element_set_attribute(HTMX_ELEMENT(mark), "title", "Not on disk");
	htmx_node_set_text_content(HTMX_NODE(mark), "Missing");
	return HTMX_NODE(mark);
}

static const AxisWebColumn disk_episode_columns[] = {
	{ "Episode", AXIS_WEB_COL_TEXT },
	{ "Title", AXIS_WEB_COL_NAME },
	{ "Air date", AXIS_WEB_COL_TEXT },
	{ "State", AXIS_WEB_COL_STATE },
	{ "File", AXIS_WEB_COL_WIDE },
	{ "Quality", AXIS_WEB_COL_TEXT },
	{ "Size", AXIS_WEB_COL_SIZE },
	{ NULL, 0 }
};

static HtmxNode *
disk_season(
	const DiskWork *work,
	gint            season,
	gboolean        open
){
	HtmxDetails *details = htmx_details_new();
	HtmxSummary *summary = htmx_summary_new();
	HtmxDiv *body = htmx_div_new();
	HtmxNode *table = axis_web_table_new("series-episodes", disk_episode_columns);
	HtmxTbody *rows = htmx_tbody_new();
	g_autofree gchar *id = g_strdup_printf("season-%d", season);
	g_autofree gchar *name = season == 0 ? g_strdup("Specials") : g_strdup_printf("Season %d", season);
	g_autofree gchar *meta = NULL;
	guint total = 0;
	guint have = 0;
	guint later = 0;
	guint i;
	guint k;

	for (i = 0; i < work->detail->episodes->len; i++) {
		const AxisTvDiskEpisode *e = g_ptr_array_index(work->detail->episodes, i);
		g_autofree gchar *label = NULL;
		HtmxTr *row;
		HtmxTd *files;
		GString *quality;
		gint64 size = 0;

		if (e->season != season)
			continue;
		total++;
		if (e->files->len > 0)
			have++;
		else if (e->air_date == NULL || strcmp(e->air_date, work->rules.today) > 0)
			later++;
		label = axis_tv_episode_label(e->season, e->number);
		row = htmx_tr_new();
		files = htmx_td_new();
		quality = g_string_new(NULL);
		ADD(row, cell_text(label));
		ADD(row, cell_node(bdi_text(e->title != NULL ? e->title : "Untitled")));
		ADD(row, cell_text(e->air_date != NULL ? e->air_date : "Not known"));
		ADD(row, cell_node(disk_mark(e, &work->rules)));
		for (k = 0; k < e->files->len; k++) {
			const AxisTvDiskFile *f = g_ptr_array_index(e->files, k);

			ADD(files, file_place(f));
			g_string_append_printf(quality, "%s%s", k > 0 ? ", " : "", axis_tv_disk_file_quality(f));
			size += f->size;
		}
		if (e->files->len > 1) {
			g_autofree gchar *copies = g_strdup_printf("%u copies", e->files->len);

			ADD(files, axis_web_storage_text("episode-reason", copies));
		}
		ADD(row, HTMX_NODE(files));
		ADD(row, cell_text(quality->str));
		ADD(row, size_cell(e->files->len > 0 ? size : -1));
		g_string_free(quality, TRUE);
		ADD(rows, row);
	}
	meta = later > 0 ? g_strdup_printf("%u of %u %s on disk, %u not aired yet", have, total,
			total == 1 ? "episode" : "episodes", later) :
		g_strdup_printf("%u of %u %s on disk", have, total, total == 1 ? "episode" : "episodes");
	htmx_element_set_id(HTMX_ELEMENT(details), id);
	htmx_element_add_class(HTMX_ELEMENT(details), "season");
	htmx_details_set_open(details, open);
	ADD(summary, axis_web_storage_text("season-name", name));
	ADD(summary, axis_web_storage_text("season-meta", meta));
	ADD(details, summary);
	htmx_element_add_class(HTMX_ELEMENT(body), "season-body");
	ADD(table, rows);
	ADD(body, table);
	ADD(details, body);
	return HTMX_NODE(details);
}

static HtmxResponse *
disk_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	DiskWork *work = data;
	gboolean admin = axis_web_request_is_admin(request);
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(GArray) seasons = g_array_new(FALSE, FALSE, sizeof(gint));
	g_autofree gchar *label = NULL;
	g_autofree gchar *title_href = NULL;
	g_autofree gchar *reason = NULL;
	const AxisTvOnDisk *d;
	HtmxNode *card;
	HtmxDiv *head;
	HtmxDiv *info;
	const gchar *done;
	gint latest = -1;
	guint i;
	guint k;

	if (g_error_matches(work->error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", "There is no such series on disk.");
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	/* Managed: its own page shows its episodes. */
	if (work->managed_id > 0) {
		g_autofree gchar *location = g_strdup_printf("/series/%" G_GINT64_FORMAT, work->managed_id);

		return axis_web_auth_redirect(request, location);
	}
	d = work->detail->facts;
	label = axis_tv_series_label(work->title->title, work->title->year);
	title_href = g_strdup_printf("/title/%" G_GINT64_FORMAT, work->title_id);
	{
		HtmxNode *back = axis_web_back_line_new(request, work->title_id);

		if (back != NULL)
			ADD(content, back);
	}
	done = axis_tv_web_done_message(work->done);
	if (done != NULL)
		ADD(content, axis_web_auth_notice(FALSE, done));

	head = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(head), "series-head");
	ADD(head, axis_web_meta_poster_new(work->title, work->poster, FALSE, 0));
	info = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(info), "series-info");
	ADD(info, heading(1, label));
	reason = axis_tv_web_disk_reason(d);
	{
		HtmxDiv *line = htmx_div_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "film-state-line");
		ADD(line, axis_tv_web_mark(AXIS_TV_IN_LIBRARY));
		ADD(line, axis_web_storage_text("film-reason", reason));
		ADD(info, line);
	}
	ADD(info, axis_tv_web_disk_completeness(d));
	{
		g_autofree gchar *size = axis_size_format((guint64)MAX(d->size, 0));
		g_autoptr(GString) line = g_string_new(NULL);

		g_string_append_printf(line, "%u %s on disk, %s", d->n_files, d->n_files == 1 ? "video" : "videos", size);
		if (d->specials > 0)
			g_string_append_printf(line, "; %u %s on disk", d->specials, d->specials == 1 ? "special" : "specials");
		if (d->copies > 0)
			g_string_append_printf(line, "; %u %s more than one copy", d->copies, d->copies == 1 ? "episode has" :
				"episodes have");
		if (d->unplaced > 0)
			g_string_append_printf(line, "; %u %s on no episode (listed below)", d->unplaced, d->unplaced == 1 ?
				"file is" : "files are");
		g_string_append_c(line, '.');
		ADD(info, axis_web_storage_text("help", line->str));
	}
	ADD(info, axis_web_browser_link(title_href, "Series overview"));
	/* Its files deleted, for an administrator: the confirmation's own page
	 * (axis-tv-web-files.c). */
	if (admin) {
		g_autofree gchar *delete = g_strdup_printf("/series/on-disk/%" G_GINT64_FORMAT "/delete", work->title_id);
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "series-delete-files");
		ADD(line, axis_web_browser_link(delete, "Delete its files"));
		ADD(info, line);
	}
	ADD(head, info);
	ADD(content, head);

	/* Managing it: for an administrator, the form; for anyone else, who
	 * can. */
	if (admin && work->choices_read)
		/* (This page does not read the title's details: the hint beside the
		 * "Anime" box is on the series' overview, which does.) */
		ADD(content, axis_tv_web_manage_form(request, d, &work->choices, FALSE, TRUE));
	else
		ADD(content, axis_web_storage_text("help", admin ? "The quality profiles and library folders could not be read, so it cannot be "
			"managed now." : "Axis does not manage this series. An administrator can have Axis manage it from this "
			"page."));

	/* The seasons, the latest first, the specials last. */
	for (i = 0; i < work->detail->episodes->len; i++) {
		const AxisTvDiskEpisode *e = g_ptr_array_index(work->detail->episodes, i);
		gboolean known = FALSE;

		for (k = 0; k < seasons->len && !known; k++)
			known = g_array_index(seasons, gint, k) == e->season;
		if (!known)
			g_array_append_val(seasons, e->season);
		latest = MAX(latest, e->season);
	}
	card = axis_web_storage_card("Seasons on disk");
	if (work->detail->seasons_unknown->len > 0) {
		g_autoptr(GString) list = g_string_new(NULL);
		g_autofree gchar *text = NULL;

		for (i = 0; i < work->detail->seasons_unknown->len; i++)
			g_string_append_printf(list, "%s%d", i > 0 ? ", " : "", g_array_index(work->detail->seasons_unknown, gint,
				i));
		text = g_strdup_printf("The episodes of %s %s are not known yet: Identify fetches them on its next run, and "
			"their files are placed then.", work->detail->seasons_unknown->len == 1 ? "season" : "seasons", list->str);
		ADD(card, axis_web_storage_text("help", text));
	}
	if (seasons->len == 0)
		ADD(card, axis_web_storage_text("help", "No episodes of the series are known yet."));
	for (k = seasons->len; k > 0; k--) {
		gint season = g_array_index(seasons, gint, k - 1);

		if (season != 0)
			ADD(card, disk_season(work, season, season == latest));
	}
	for (k = 0; k < seasons->len; k++) {
		if (g_array_index(seasons, gint, k) == 0)
			ADD(card, disk_season(work, 0, FALSE));
	}
	ADD(content, card);
	card = unplaced_card(work->detail);
	if (card != NULL)
		ADD(content, card);
	card = folders_card(work->detail);
	if (card != NULL)
		ADD(content, card);
	{
		g_autofree gchar *page_title = g_strdup_printf("%s: episodes on disk", label);

		return axis_web_page_respond(request, page_title, HTMX_NODE(content));
	}
}

static HtmxResponse *
handle_disk(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	DiskWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *done = htmx_request_get_query_param(request, "done");

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series on disk.");
	work = g_new0(DiskWork, 1);
	work->title_id = id;
	if (axis_tv_web_done_message(done) != NULL)
		work->done = g_strdup(done);
	return axis_tv_web_dispatch(user_data, request, disk_run, disk_done, work, disk_work_free);
}

/* ── An episode's or a season's releases ────────────────────────── */

typedef struct
{
	gint64           series_id;
	gint64           episode_id;
	gint             season;
	gboolean         admin;
	gchar           *done;
	AxisTvSeries    *series;
	GPtrArray       *episodes;
	AxisTvReleases  *releases;
	AxisTvRules      rules;
	/* With every release rejected: what each usable profile would make of
	 * those the profile rejected (administrators). */
	AxisTvChoices    choices;
	gboolean         choices_read;
	GPtrArray       *tried;		/* AxisAcquireCandidate, borrowed */
	GArray          *profile_ids;	/* gint64 */
	GPtrArray       *tries;		/* AxisAcquireProfileTry, one per profile id */
	/* OneClick, one per candidate: what a one-click grab of it fills and
	 * keeps (grab-fills-missing-episode, season-pack-fills-holes), as the grab
	 * reads it. */
	GArray          *keeps;
	/* Of the releases a button would grab (accepted, or rejected by the
	 * profile), how many can no longer be had (AxisAcquireCandidate.gone)
	 * and how many still can. */
	guint            n_gone;
	guint            n_live;
	GError          *error;
} ReleasesWork;

/* What a one-click grab (Grab, Grab it anyway) of a release does, as the
 * grab reads it now (hand_preview() in axis-tv-search.c). */
typedef struct
{
	/* The episodes the click fills and those whose files stay. */
	AxisTvKeeps  keeps;
	/* Its search judged it a pack taken to fill a season (its stored
	 * fill_ids): the click keeps every file and fills @keeps.n_holes
	 * episodes, said in @fill_text (nullable: no file left to keep). */
	gboolean     fill;
	gchar       *fill_text;
	/* What it fills now is not what its search found it to fill: the season
	 * changed since the list was made. */
	gboolean     changed;
} OneClick;

static void
one_click_clear(OneClick *one)
{
	axis_tv_keeps_clear(&one->keeps);
	g_clear_pointer(&one->fill_text, g_free);
}

static void
releases_work_free(gpointer data)
{
	ReleasesWork *work = data;

	axis_tv_series_free(work->series);
	g_clear_pointer(&work->episodes, g_ptr_array_unref);
	axis_tv_releases_free(work->releases);
	axis_tv_choices_clear(&work->choices);
	g_clear_pointer(&work->tried, g_ptr_array_unref);
	g_clear_pointer(&work->profile_ids, g_array_unref);
	g_clear_pointer(&work->tries, g_ptr_array_unref);
	g_clear_pointer(&work->keeps, g_array_unref);
	g_free(work->done);
	g_clear_error(&work->error);
	g_free(work);
}

/* It numbers its episodes differently from the series' data: only Grab this
 * one, from a manual search, takes it (with its warning and tick). */
static gboolean
numbered_otherwise(const AxisAcquireCandidate *c)
{
	guint i;

	for (i = 0; c->reasons != NULL && i < c->reasons->len; i++) {
		const AxisAcquireReason *r = g_ptr_array_index(c->reasons, i);

		if (g_strcmp0(r->kind, "wanted") == 0 && g_strcmp0(r->code, "not_in_data") == 0)
			return TRUE;
	}
	return FALSE;
}

/* A release the profile rejected that a person may take with one click: not
 * by a fixed rule, not on the blocklist, not numbered otherwise than the
 * data. */
static gboolean
rejected_by_profile(const AxisAcquireCandidate *c)
{
	return !c->accepted && !c->safety && !c->blocklisted && !numbered_otherwise(c);
}

/* Whether the episode ids @a and @b are the same, in any order. */
static gboolean
same_ids(
	const GArray *a,
	const GArray *b
){
	guint i;
	guint k;

	if (a->len != b->len)
		return FALSE;
	for (i = 0; i < a->len; i++) {
		gboolean found = FALSE;

		for (k = 0; k < b->len && !found; k++)
			found = g_array_index(a, gint64, i) == g_array_index(b, gint64, k);
		if (!found)
			return FALSE;
	}
	return TRUE;
}

/* What a one-click grab of each release fills and keeps: the episodes it
 * holds, as the series has them now (ReleasesWork.keeps), read as the grab
 * reads them (hand_preview() in axis-tv-search.c).  A release its search
 * judged a fill: the episodes a fill fills now (axis_tv_fill_hole()) and
 * those with a file, and whether that is what it was found to fill.  Any
 * other: not an episode held after a migration with no file, whose file the
 * import of a one click leaves in the download. */
static void
releases_keeps(ReleasesWork *work)
{
	g_autoptr(GHashTable) by_id = g_hash_table_new(g_int64_hash, g_int64_equal);
	guint i;
	guint k;

	work->keeps = g_array_new(FALSE, TRUE, sizeof(OneClick));
	g_array_set_clear_func(work->keeps, (GDestroyNotify)one_click_clear);
	for (i = 0; work->episodes != NULL && i < work->episodes->len; i++) {
		AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);

		if (!e->gone)
			g_hash_table_insert(by_id, &e->id, e);
	}
	g_array_set_size(work->keeps, work->releases->candidates->len);
	for (i = 0; i < work->releases->candidates->len; i++) {
		const GArray *ids = work->releases->episode_ids != NULL && i < work->releases->episode_ids->len ?
			g_ptr_array_index(work->releases->episode_ids, i) : NULL;
		const GArray *judged = work->releases->fill_ids != NULL && i < work->releases->fill_ids->len ?
			g_ptr_array_index(work->releases->fill_ids, i) : NULL;
		OneClick *one = &g_array_index(work->keeps, OneClick, i);
		g_autoptr(GPtrArray) held = g_ptr_array_new();
		g_autoptr(GArray) now = g_array_new(FALSE, FALSE, sizeof(gint64));

		for (k = 0; ids != NULL && k < ids->len; k++) {
			const AxisTvEpisode *e = g_hash_table_lookup(by_id, &g_array_index(ids, gint64, k));

			if (e == NULL)
				continue;
			if (judged != NULL) {
				if (axis_tv_fill_hole(e, &work->rules))
					g_array_append_val(now, e->id);
				else if (e->n_files == 0)
					continue;
			} else if (e->n_files == 0 && axis_tv_hold_stops(e->search_hold)) {
				continue;
			}
			g_ptr_array_add(held, (gpointer)e);
		}
		axis_tv_keeps_read(held, work->rules.upgrades_never, &one->keeps);
		if (judged != NULL) {
			one->fill = TRUE;
			/* (Not counted: the page does not read the files themselves.) */
			one->fill_text = axis_tv_fill_text(&one->keeps, 0);
			/* (An empty list: a fill whose episodes were not recorded,
			 * 20261204180945_series_candidate_fill_ids.sql.) */
			one->changed = judged->len > 0 && !same_ids(judged, now);
		}
	}
}

/* The one click of the candidate at @i (ReleasesWork.keeps), or %NULL. */
static const OneClick *
keeps_at(
	const ReleasesWork *work,
	guint               i
){
	return work->keeps != NULL && i < work->keeps->len ? &g_array_index(work->keeps, OneClick, i) : NULL;
}

/* Whether no single click can take @one's release: it holds episodes whose
 * files no release may replace by itself, and none without a file; or, a
 * fill, it fills no episode now (the grab refuses it:
 * axis_acquire_grab_stored()). */
static gboolean
keeps_refused(const OneClick *one)
{
	if (one == NULL)
		return FALSE;
	if (one->fill)
		return one->keeps.n_holes == 0;
	return one->keeps.n_kept > 0 && one->keeps.n_holes == 0;
}

/* Beside the button @button (Grab it anyway, or Grab) of a release that
 * fills an episode without a file and holds episodes whose files stay: what
 * the click does, and, for a fill whose season changed since the list was
 * made, that it did.  %NULL otherwise. */
static gchar *
keeps_sentence(
	const OneClick *one,
	const gchar    *button
){
	g_autofree gchar *text = NULL;

	if (one == NULL)
		return NULL;
	if (one->fill && one->fill_text != NULL)
		/* "it is taken to fill ..." */
		return g_strdup_printf("%sWith %s, %s.", one->changed ? "The season changed since this list was made. " : "",
			button, one->fill_text);
	if (one->fill)
		return NULL;
	text = axis_tv_keeps_text(&one->keeps);
	if (text == NULL)
		return NULL;
	/* "It is taken for ..." */
	return g_strdup_printf("With %s, %c%s", button, g_ascii_tolower(text[0]), text + 1);
}

/* Where a release no single click takes is taken, instead: the manual
 * search of what this page is for. */
static gchar *
manual_href(const ReleasesWork *work)
{
	return axis_web_manual_path("/series", work->series_id, work->episode_id > 0 ? "episode" : "season",
		work->episode_id > 0 ? work->episode_id : work->season);
}

/* Why no single click takes @keeps' release (keeps_refused()), and where to
 * go instead, as a line of words with the link in it: an item of a release's
 * reasons (@item), or a line of help. */
static HtmxNode *
keeps_refusal(
	const ReleasesWork *work,
	const OneClick     *one,
	gboolean            item
){
	const AxisTvKeeps *keeps = &one->keeps;
	g_autofree gchar *href = manual_href(work);
	/* A fill with nothing left to fill: what the grab would say. */
	g_autofree gchar *before = one->fill ? g_strdup("No single click takes it: the season changed since this list "
		"was made, and what it was found to fill has files now, or is not wanted, and it replaces nothing. Search "
		"again, or, to replace a file, use ") : g_strdup_printf("No single click takes it: %s %s that only Grab this "
		"one replaces, and it holds no episode without a file. To replace %s, use ", keeps->kept, keeps->n_kept == 1 ?
		"has a file" : "have files", keeps->n_kept == 1 ? "it" : "one");
	HtmxNode *line = item ? HTMX_NODE(htmx_li_new()) : HTMX_NODE(htmx_p_new());
	HtmxSpan *first = htmx_span_new();
	HtmxSpan *last = htmx_span_new();

	htmx_element_add_class(HTMX_ELEMENT(line), item ? "reason-note" : "help");
	htmx_node_set_text_content(HTMX_NODE(first), before);
	htmx_node_set_text_content(HTMX_NODE(last), ", then Grab this one, which shows what it replaces.");
	ADD(line, first);
	ADD(line, link_text(href, "Manual search"));
	ADD(line, last);
	return line;
}

static void
releases_run(
	AxisTv   *self,
	gpointer  data
){
	ReleasesWork *work = data;
	g_autoptr(GError) local = NULL;
	guint i;

	axis_tv_get_rules(self, &work->rules);
	if (!axis_tv_get(self, work->series_id, &work->series, &work->episodes, &work->error))
		return;
	if (!axis_tv_get_releases(self, work->series_id, work->episode_id, work->season, &work->releases, &work->error))
		return;
	releases_keeps(work);
	/* Which of them can still be grabbed: an indexer gives a release only
	 * for a while after its search, and no button is offered that cannot
	 * work.  Not known: offered, as before (the grab says it). */
	if (axis_acquire_candidates_mark_gone(self->acquire, work->releases->candidates, NULL, &local)) {
		for (i = 0; i < work->releases->candidates->len; i++) {
			const AxisAcquireCandidate *c = g_ptr_array_index(work->releases->candidates, i);

			/* (One a single click cannot take says so instead.) */
			if ((!c->accepted && !rejected_by_profile(c)) || keeps_refused(keeps_at(work, i)))
				continue;
			if (c->gone)
				work->n_gone++;
			else
				work->n_live++;
		}
	} else {
		g_debug("series: whether its releases can still be had could not be read: %s", local->message);
	}
	g_clear_error(&local);
	/* Every release rejected: which profile would take them, by the decision
	 * a search makes. */
	if (!work->admin || work->releases->search == NULL ||
	    g_strcmp0(work->releases->search->outcome, "none_acceptable") != 0)
		return;
	work->choices_read = axis_tv_web_read_choices(self, &work->choices, &local);
	if (!work->choices_read) {
		g_debug("series: the profiles could not be read: %s", local->message);
		return;
	}
	work->tried = g_ptr_array_new();
	for (i = 0; i < work->releases->candidates->len; i++) {
		const AxisAcquireCandidate *c = g_ptr_array_index(work->releases->candidates, i);

		if (rejected_by_profile(c))
			g_ptr_array_add(work->tried, (gpointer)c);
	}
	work->profile_ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	for (i = 0; i < work->choices.profiles->len; i++) {
		const AxisTvChoice *c = g_ptr_array_index(work->choices.profiles, i);

		if (c->usable || c->id == work->series->profile_id)
			g_array_append_val(work->profile_ids, c->id);
	}
	g_clear_error(&local);
	if (work->tried->len > 0 && !axis_tv_try_profiles(self, work->series_id, work->releases->search->id, work->tried,
	        work->profile_ids, &work->tries, &local))
		g_debug("series: the profiles could not be tried: %s", local->message);
}

static const AxisWebColumn release_columns[] = {
	{ "Release", AXIS_WEB_COL_NAME },
	{ "Episodes", AXIS_WEB_COL_TEXT },
	{ "Quality", AXIS_WEB_COL_TEXT },
	{ "Size", AXIS_WEB_COL_SIZE },
	{ "Found at", AXIS_WEB_COL_TEXT },
	{ "Verdict", AXIS_WEB_COL_STATE },
	{ "", AXIS_WEB_COL_ACTIONS },
	{ NULL, 0 }
};

static HtmxNode *
verdict_badge(
	const AxisAcquireCandidate *c,
	gboolean                    mismatched
){
	if (c->note != NULL && strcmp(c->note, "Grabbed.") == 0)
		return axis_web_browser_badge("Grabbed", "badge-running");
	if (c->accepted) {
		g_autofree gchar *text = g_strdup_printf("Accepted, rank %u", c->rank);

		return axis_web_browser_badge(text, "badge-succeeded");
	}
	if (c->blocklisted)
		return axis_web_browser_badge("Blocklisted", "badge-warn");
	if (mismatched)
		return axis_web_browser_badge("Episode not listed", "badge-warn");
	return axis_web_browser_badge(c->safety ? "Ruled out" : "Rejected", NULL);
}

static gint
compare_candidates(
	gconstpointer a,
	gconstpointer b
){
	const AxisAcquireCandidate *x = *(const AxisAcquireCandidate *const *)a;
	const AxisAcquireCandidate *y = *(const AxisAcquireCandidate *const *)b;

	if (x->accepted != y->accepted)
		return x->accepted ? -1 : 1;
	if (x->accepted && x->rank != y->rank)
		return x->rank < y->rank ? -1 : 1;
	return x->position < y->position ? -1 : x->position > y->position;
}

static gchar *
age_text(gint64 us)
{
	gint64 seconds = (g_get_real_time() - us) / G_USEC_PER_SEC;

	if (us <= 0)
		return g_strdup("");
	if (seconds < 3600)
		return g_strdup("less than an hour");
	if (seconds < 48 * 3600)
		return g_strdup_printf("%" G_GINT64_FORMAT " hours", seconds / 3600);
	return g_strdup_printf("%" G_GINT64_FORMAT " days", seconds / 86400);
}

static HtmxNode *
release_row(
	HtmxRequest                *request,
	const ReleasesWork         *work,
	const AxisAcquireCandidate *c,
	const gchar                *holds,
	gboolean                    mismatched,
	const OneClick             *keeps,
	gboolean                    admin,
	AxisWebNotice              *notice
){
	g_autofree gchar *said = NULL;
	gboolean refused = FALSE;
	HtmxTr *row = htmx_tr_new();
	HtmxTd *name = htmx_td_new();
	HtmxBdi *bdi = htmx_bdi_new();
	g_autofree gchar *size = c->size_bytes >= 0 ? axis_quality_format_size(c->size_bytes) : NULL;
	g_autofree gchar *where = NULL;
	g_autofree gchar *age = c->published_us > 0 ? age_text(c->published_us) : NULL;
	g_autofree gchar *row_id = g_strdup_printf("release-%" G_GINT64_FORMAT, (gint64)c->id);
	AxisQuality q;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(row), row_id);
	if (c->accepted)
		htmx_element_add_class(HTMX_ELEMENT(row), "release-accepted");
	{
		HtmxNode *here = axis_web_notice_take(notice, row_id);

		if (here != NULL)
			ADD(name, here);
	}
	ADD(bdi, axis_web_breakable(c->name));
	ADD(name, bdi);
	if (admin && (c->accepted || rejected_by_profile(c)) && keeps_refused(keeps)) {
		refused = TRUE;
	} else if (admin && (c->accepted || rejected_by_profile(c)) && (keeps == NULL || !keeps->fill || !c->accepted ||
	           keeps->changed || c->reasons->len > 0)) {
		/* What the click does, before it is made.  (A season pack its search
		 * took to fill a season, accepted, and the season as it was: its
		 * match, shown below, says what Grab does, which keeps every file and
		 * gives no episode a second one: season-pack-fills-holes.  One the
		 * profile rejected shows its reasons instead, so the fill's words are
		 * said here, as they are when the season changed since.) */
		said = keeps_sentence(keeps, c->accepted ? "Grab" : "Grab it anyway");
	}
	if (c->reasons->len > 0 || c->note != NULL || c->match_text != NULL || said != NULL || refused) {
		HtmxUl *list = htmx_ul_new();

		htmx_element_add_class(HTMX_ELEMENT(list), "release-reasons");
		for (i = 0; i < c->reasons->len; i++) {
			const AxisAcquireReason *r = g_ptr_array_index(c->reasons, i);
			HtmxLi *item = htmx_li_new();
			g_autofree gchar *css = g_strdup_printf("reason-%s", r->kind != NULL ? r->kind : "profile");

			htmx_element_add_class(HTMX_ELEMENT(item), css);
			htmx_node_set_text_content(HTMX_NODE(item), r->text);
			ADD(list, item);
		}
		if (c->reasons->len == 0 && c->match_text != NULL) {
			HtmxLi *item = htmx_li_new();
			g_autofree gchar *text = g_strdup_printf("%c%s.", g_ascii_toupper(c->match_text[0]), c->match_text + 1);

			htmx_element_add_class(HTMX_ELEMENT(item), "reason-match");
			htmx_node_set_text_content(HTMX_NODE(item), text);
			ADD(list, item);
		}
		if (c->note != NULL) {
			HtmxLi *item = htmx_li_new();

			htmx_element_add_class(HTMX_ELEMENT(item), "reason-note");
			htmx_node_set_text_content(HTMX_NODE(item), c->note);
			ADD(list, item);
		}
		if (said != NULL) {
			HtmxLi *item = htmx_li_new();

			htmx_element_add_class(HTMX_ELEMENT(item), "reason-note");
			htmx_node_set_text_content(HTMX_NODE(item), said);
			ADD(list, item);
		}
		if (refused)
			ADD(list, keeps_refusal(work, keeps, TRUE));
		ADD(name, list);
	}
	ADD(row, name);
	ADD(row, cell_text(holds != NULL ? holds : ""));
	ADD(row, cell_text(c->quality != NULL && axis_quality_from_name(c->quality, &q) ? axis_quality_label(q) :
		"Unknown"));
	ADD(row, cell_text(size != NULL ? size : ""));
	if (c->protocol == AXIS_DOWNLOAD_TORRENT && c->seeders >= 0)
		where = g_strdup_printf("Torrent, %d %s", c->seeders, c->seeders == 1 ? "seeder" : "seeders");
	else if (c->protocol == AXIS_DOWNLOAD_TORRENT)
		where = g_strdup("Torrent");
	else
		where = g_strdup_printf("Usenet%s%s", age != NULL && age[0] != '\0' ? ", " : "", age != NULL ? age : "");
	{
		HtmxTd *cell = htmx_td_new();
		HtmxSpan *indexer = htmx_span_new();
		HtmxSpan *detail = htmx_span_new();

		htmx_node_set_text_content(HTMX_NODE(indexer), c->indexer != NULL ? c->indexer : "An indexer");
		htmx_element_add_class(HTMX_ELEMENT(detail), "range-detail");
		htmx_node_set_text_content(HTMX_NODE(detail), where);
		ADD(cell, indexer);
		ADD(cell, detail);
		ADD(row, cell);
	}
	ADD(row, cell_node(verdict_badge(c, mismatched)));
	if (refused) {
		/* No button that cannot work: where it is taken instead. */
		g_autofree gchar *href = manual_href(work);

		ADD(row, cell_node(link_text(href, "Only by a manual search")));
	} else if (admin && (c->accepted || rejected_by_profile(c)) && c->gone) {
		/* Its search has expired: no button that cannot work. */
		ADD(row, cell_text("Search again to grab it"));
	} else if (admin && (c->accepted || rejected_by_profile(c))) {
		g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/grab", work->series_id);
		g_autofree gchar *id = axis_tv_int_text(c->id);
		g_autofree gchar *back = axis_web_back_here(request);

		/* Back at this row, with what was sent. */
		/* Outlined in every row: the card holds one in each, and a card has at
		 * most one main button; the label says whether the profile took it. */
		ADD(row, cell_node(button_form(request, action, c->accepted ? "Grab" : "Grab it anyway", "button-small",
			"candidate", id, "back", back != NULL ? back : "", AXIS_WEB_PLACE_AT, row_id, NULL)));
	} else if (admin && numbered_otherwise(c)) {
		ADD(row, cell_text("Only by a manual search"));
	} else {
		ADD(row, cell_text(""));
	}
	return HTMX_NODE(row);
}

static const AxisWebColumn block_columns[] = {
	{ "Release", AXIS_WEB_COL_NAME },
	{ "How it got here", AXIS_WEB_COL_TEXT },
	{ "Why", AXIS_WEB_COL_WIDE },
	{ "Since", AXIS_WEB_COL_DATE },
	{ "", AXIS_WEB_COL_ACTIONS },
	{ NULL, 0 }
};

/* An entry's origin: a failure's, a person's (add-block-release), or a fake
 * release's. */
static gchar *
block_origin(const AxisAcquireBlock *b)
{
	const gchar *who = b->created_by != NULL ? b->created_by : "an administrator";

	if (g_strcmp0(b->reason, AXIS_ACQUIRE_BLOCK_PERSON) == 0)
		return g_strdup_printf("Blocked by %s", who);
	if (g_strcmp0(b->reason, "given_up") == 0)
		return g_strdup_printf("Download given up on by %s", who);
	/* Its download held a program (block-fake-releases). */
	if (g_strcmp0(b->reason, AXIS_ACQUIRE_BLOCK_FAKE) == 0)
		return g_strdup("Fake release");
	return g_strdup("Failed");
}

static HtmxNode *
blocklist_card(
	HtmxRequest        *request,
	const ReleasesWork *work,
	gboolean            admin,
	AxisWebNotice      *notice
){
	HtmxNode *card = axis_web_storage_card("Blocklist of this series");
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/blocklist/clear", work->series_id);
	g_autofree gchar *back = axis_web_back_here(request);
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "blocklist");
	axis_web_notice_put(notice, card, "blocklist");
	if (work->releases->blocklist == NULL || work->releases->blocklist->len == 0) {
		ADD(card, axis_web_storage_text("help", "Nothing of this series is on its blocklist: a release that fails is "
			"put here and not tried again, and so is a release an administrator blocks, from a manual search or from "
			"a download."));
		return card;
	}
	ADD(card, axis_web_storage_text("help", "No search takes a release that is listed here. A release that failed is "
		"blocked from the indexer it came from, and by its hash when it is a torrent. A release a person blocked is "
		"blocked by its name from every indexer. Unblock takes one release off the list."));
	table = axis_web_table_new("series-blocklist", block_columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->releases->blocklist->len; i++) {
		const AxisAcquireBlock *b = g_ptr_array_index(work->releases->blocklist, i);
		HtmxTr *row = htmx_tr_new();
		g_autofree gchar *id = axis_tv_int_text(b->id);
		g_autofree gchar *origin = block_origin(b);

		ADD(row, cell_node(axis_web_breakable(b->release_name)));
		ADD(row, cell_text(origin));
		ADD(row, cell_text(b->reason_text != NULL ? b->reason_text : b->reason));
		ADD(row, cell_time(b->created_us));
		ADD(row, admin ? cell_node(button_form(request, action, "Unblock", "button-small", "entry", id, "back",
			back != NULL ? back : "", AXIS_WEB_PLACE_AT, "blocklist", NULL)) : cell_text(""));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

/* ── What can be done about what a search found ─────────────────── */

static const AxisTvChoice *
profile_choice(
	const AxisTvChoices *choices,
	gint64               id
){
	guint i;

	for (i = 0; choices->profiles != NULL && i < choices->profiles->len; i++) {
		const AxisTvChoice *c = g_ptr_array_index(choices->profiles, i);

		if (c->id == id)
			return c;
	}
	return NULL;
}

/* When Axis searches by itself next for what the page is for: the
 * episode's, or the earliest of the season's monitored episodes without a
 * file; 0 for not known. */
static gint64
next_search_of(
	const ReleasesWork *work,
	gint                season
){
	gint64 next = 0;
	guint i;

	for (i = 0; i < work->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);

		if (work->episode_id > 0 ? e->id != work->episode_id : e->season != season || !e->monitored || e->n_files > 0)
			continue;
		if (e->next_search_us > 0 && (next == 0 || e->next_search_us < next))
			next = e->next_search_us;
	}
	return next;
}

/* "Use another quality profile for this series": each usable profile, with
 * what it makes of the releases the profile rejected (the decision a search
 * makes), saved through the series' own edit, which searches again. */
static HtmxNode *
profile_form(
	HtmxRequest        *request,
	const ReleasesWork *work,
	gint                season
){
	const AxisTvSeries *s = work->series;
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/edit", s->id);
	g_autofree gchar *root = axis_tv_int_text(s->root_id);
	g_autofree gchar *episode = work->episode_id > 0 ? axis_tv_int_text(work->episode_id) : NULL;
	g_autofree gchar *season_text = axis_tv_int_text(season);
	HtmxNode *form = axis_web_auth_post_form(request, action);
	HtmxNode *back = axis_web_back_field(request);
	HtmxFieldset *set = htmx_fieldset_new();
	guint n = work->tried != NULL ? work->tried->len : 0;
	gint64 chosen = s->profile_id;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(form), "profile-choice");
	ADD(form, axis_web_auth_hidden("root", root));
	if (episode != NULL)
		ADD(form, axis_web_auth_hidden("episode", episode));
	else
		ADD(form, axis_web_auth_hidden("season", season_text));
	if (back != NULL)
		ADD(form, back);
	ADD(form, axis_web_auth_hidden(AXIS_WEB_PLACE_AT, "resolve"));
	/* The first other profile that takes what was found is chosen. */
	for (i = 0; work->tries != NULL && i < work->tries->len && chosen == s->profile_id; i++) {
		const AxisAcquireProfileTry *t = g_ptr_array_index(work->tries, i);

		if (t->n_accepted > 0 && t->profile_id != s->profile_id)
			chosen = t->profile_id;
	}
	htmx_element_add_class(HTMX_ELEMENT(set), "profile-group");
	ADD(set, htmx_legend_new_with_text("Use another quality profile for this series"));
	for (i = 0; work->profile_ids != NULL && i < work->profile_ids->len; i++) {
		gint64 id = g_array_index(work->profile_ids, gint64, i);
		const AxisTvChoice *c = profile_choice(&work->choices, id);
		const AxisAcquireProfileTry *t = work->tries != NULL && i < work->tries->len ?
			g_ptr_array_index(work->tries, i) : NULL;
		g_autofree gchar *value = axis_tv_int_text(id);
		g_autofree gchar *input_id = g_strdup_printf("profile-choice-%" G_GINT64_FORMAT, id);
		g_autofree gchar *note = NULL;
		HtmxDiv *div = htmx_div_new();
		HtmxInput *input = htmx_input_new(HTMX_INPUT_RADIO);
		HtmxLabel *label = htmx_label_new_for(input_id);
		HtmxSpan *name = htmx_span_new();
		HtmxSpan *what = htmx_span_new();

		if (c == NULL)
			continue;
		if (t == NULL || n == 0)
			note = g_strdup("");
		else if (t->n_accepted > 0)
			note = n == 1 ? g_strdup(": accepts this release") : g_strdup_printf(": accepts %u of these %u releases",
				t->n_accepted, n);
		else
			note = g_strdup_printf(": %s%s", n == 1 ? "rejects it" : "rejects them", t->reason != NULL ? ", " : "");
		htmx_element_add_class(HTMX_ELEMENT(div), "field-check");
		htmx_element_add_class(HTMX_ELEMENT(div), t != NULL && t->n_accepted > 0 ? "profile-accepts" :
			"profile-rejects");
		htmx_input_set_name(input, "profile");
		htmx_input_set_value(input, value);
		htmx_element_set_id(HTMX_ELEMENT(input), input_id);
		if (id == chosen)
			htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
		htmx_node_set_text_content(HTMX_NODE(name), c->label);
		ADD(label, name);
		if (id == s->profile_id) {
			HtmxSpan *now = htmx_span_new();

			htmx_node_set_text_content(HTMX_NODE(now), " (the series' profile now)");
			ADD(label, now);
		}
		htmx_element_add_class(HTMX_ELEMENT(what), "profile-verdict");
		htmx_node_set_text_content(HTMX_NODE(what), note);
		ADD(label, what);
		if (t != NULL && n > 0 && t->n_accepted == 0 && t->reason != NULL) {
			HtmxSpan *why = htmx_span_new();

			htmx_element_add_class(HTMX_ELEMENT(why), "profile-verdict");
			htmx_node_set_text_content(HTMX_NODE(why), t->reason);
			ADD(label, why);
		}
		ADD(div, input);
		ADD(div, label);
		ADD(set, div);
	}
	ADD(form, set);
	/* Outlined: a way among others in its box, beside the search again that
	 * is its main button (a card has at most one). */
	ADD(form, axis_web_auth_button("Use this profile and search again", "button-small"));
	return form;
}

/* The search's own place on the page: the releases' search form fields;
 * its notice comes back at @place. */
static HtmxNode *
search_again_at(
	HtmxRequest        *request,
	const ReleasesWork *work,
	gint                season,
	const gchar        *back,
	const gchar        *place
){
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/search", work->series_id);
	g_autofree gchar *item = work->episode_id > 0 ? axis_tv_int_text(work->episode_id) : axis_tv_int_text(season);
	g_autofree gchar *season_text = axis_tv_int_text(season);

	return button_form(request, action, "Search again now", "button-primary button-small", "scope",
		work->episode_id > 0 ? "episode" : "season", "item", item, "season", season_text, "back", back,
		AXIS_WEB_PLACE_AT, place, NULL);
}

static HtmxNode *
search_again(
	HtmxRequest        *request,
	const ReleasesWork *work,
	gint                season,
	const gchar        *back
){
	return search_again_at(request, work, season, back, "resolve");
}

/* Whether the box of what puts the last search right offers an
 * administrator Search again now (resolve_box()). */
static gboolean
resolve_searches(const ReleasesWork *work)
{
	const AxisAcquireSearchInfo *s = work->releases->search;
	AxisAcquireAttention kind;

	if (s == NULL || s->finished_us == 0)
		return FALSE;
	if (g_strcmp0(s->outcome, "nothing_found") == 0)
		return TRUE;
	kind = axis_acquire_attention_of_outcome(s->outcome);
	return kind != AXIS_ACQUIRE_ATTENTION_NONE && kind != AXIS_ACQUIRE_ATTENTION_REJECTED;
}

/*
 * For an administrator, when releases a button would grab can no longer be
 * had (their search has expired): when the search ran, that they cannot be
 * grabbed now, and a search now (unless the box below offers one).  The
 * buttons of those releases are not drawn.
 */
static HtmxNode *
gone_line(
	HtmxRequest        *request,
	const ReleasesWork *work,
	gint                season,
	AxisWebNotice      *notice
){
	const AxisAcquireSearchInfo *s = work->releases->search;
	g_autofree gchar *when = axis_web_format_time(s->finished_us > 0 ? s->finished_us : s->started_us, "");
	g_autofree gchar *back = axis_web_back_here(request);
	g_autofree gchar *count = work->n_live > 0 ? g_strdup_printf("%u of its releases", work->n_gone) :
		g_strdup("its releases");
	g_autofree gchar *text = g_strdup_printf("This search ran at %s, and %s can no longer be grabbed: an indexer "
		"gives a release only for fifteen minutes after its search. Search again to grab one.", when, count);
	HtmxDiv *box = htmx_div_new();

	htmx_element_set_id(HTMX_ELEMENT(box), "expired");
	axis_web_notice_put(notice, HTMX_NODE(box), "expired");
	ADD(box, axis_web_storage_text("help", text));
	if (!resolve_searches(work))
		ADD(box, search_again_at(request, work, season, back != NULL ? back : "", "expired"));
	return HTMX_NODE(box);
}

/* Next to what the last search ended in: what puts it right, by its kind.
 * Administrators get the actions; anyone else the words. %NULL when there
 * is nothing to do. */
static HtmxNode *
resolve_box(
	HtmxRequest        *request,
	const ReleasesWork *work,
	gint                season,
	gboolean            admin,
	AxisWebNotice      *notice
){
	const AxisAcquireSearchInfo *s = work->releases->search;
	const AxisTvSeries *series = work->series;
	g_autofree gchar *back = axis_web_back_here(request);
	g_autofree gchar *settings = g_strdup_printf("/series/%" G_GINT64_FORMAT "#settings", work->series_id);
	AxisAcquireAttention kind;
	HtmxDiv *box;

	if (s == NULL || s->finished_us == 0)
		return NULL;
	if (back == NULL)
		back = g_strdup("");
	kind = axis_acquire_attention_of_outcome(s->outcome);
	if (kind == AXIS_ACQUIRE_ATTENTION_NONE && g_strcmp0(s->outcome, "nothing_found") != 0)
		return NULL;
	box = htmx_div_new();
	htmx_element_set_id(HTMX_ELEMENT(box), "resolve");
	htmx_element_add_class(HTMX_ELEMENT(box), "resolve-box");
	ADD(box, heading(3, "What you can do"));
	axis_web_notice_put(notice, HTMX_NODE(box), "resolve");
	if (g_strcmp0(s->outcome, "nothing_found") == 0) {
		gint64 next = next_search_of(work, season);
		g_autofree gchar *when = next > work->rules.now_us ? axis_web_format_time(next, "") : NULL;
		g_autofree gchar *text = when != NULL ? g_strdup_printf("Axis searches again by itself after %s, with more "
			"time between searches while nothing is found.", when) : g_strdup("Axis searches again by itself on the "
			"scheduler's next run.");

		ADD(box, axis_web_storage_text("help", text));
		if (admin)
			ADD(box, search_again(request, work, season, back));
		return HTMX_NODE(box);
	}
	if (kind == AXIS_ACQUIRE_ATTENTION_REJECTED) {
		guint n = 0;
		guint n_refused = 0;
		guint i;
		const AxisAcquireCandidate *only = NULL;
		const OneClick *only_keeps = NULL;
		const OneClick *refused = NULL;

		/* Those one click takes; not one that fills nothing new and holds an
		 * episode whose file no release may replace by itself (a button
		 * that cannot work is not offered: grab-fills-missing-episode). */
		for (i = 0; i < work->releases->candidates->len; i++) {
			const AxisAcquireCandidate *c = g_ptr_array_index(work->releases->candidates, i);

			if (!rejected_by_profile(c))
				continue;
			if (keeps_refused(keeps_at(work, i))) {
				n_refused++;
				refused = keeps_at(work, i);
				continue;
			}
			/* (One that can no longer be had: the line above the box says
			 * so, with a search now.) */
			if (c->gone)
				continue;
			n++;
			only = c;
			only_keeps = keeps_at(work, i);
		}
		if (!admin) {
			ADD(box, axis_web_storage_text("help", "An administrator can grab a release anyway, or use another quality "
				"profile for this series, which searches again with it."));
			return HTMX_NODE(box);
		}
		/* (a) Grab it anyway, with the guards of a grab by hand. */
		if (n == 1) {
			g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/grab", work->series_id);
			g_autofree gchar *id = axis_tv_int_text(only->id);
			HtmxDiv *line = htmx_div_new();
			g_autofree gchar *said = keeps_sentence(only_keeps, "Grab it anyway");

			htmx_element_add_class(HTMX_ELEMENT(line), "film-actions");
			ADD(line, button_form(request, action, "Grab it anyway", "button-small", "candidate", id, "back", back,
				AXIS_WEB_PLACE_AT, "resolve", NULL));
			ADD(line, axis_web_storage_text("help", "Sends the release the profile rejected, as a grab by hand."));
			ADD(box, line);
			if (said != NULL)
				ADD(box, axis_web_storage_text("help", said));
		} else if (n > 1) {
			ADD(box, axis_web_storage_text("help", "Take one of the releases below with Grab it anyway: it is sent as a "
				"grab by hand, whatever the profile says."));
		} else if (n_refused == 1) {
			ADD(box, keeps_refusal(work, refused, FALSE));
		} else if (n_refused > 1) {
			g_autofree gchar *href = manual_href(work);
			HtmxP *line = htmx_p_new();
			HtmxSpan *first = htmx_span_new();
			HtmxSpan *last = htmx_span_new();

			htmx_element_add_class(HTMX_ELEMENT(line), "help");
			htmx_node_set_text_content(HTMX_NODE(first), "No single click takes the releases the profile rejected: "
				"each holds episodes with files that only Grab this one replaces, and no episode without a file. To "
				"replace one, use ");
			htmx_node_set_text_content(HTMX_NODE(last), ", then Grab this one, which shows what it replaces.");
			ADD(line, first);
			ADD(line, link_text(href, "Manual search"));
			ADD(line, last);
			ADD(box, line);
		}
		/* (b) Another profile, marked by what it makes of them. */
		if (work->choices_read && work->profile_ids != NULL && work->profile_ids->len > 0)
			ADD(box, profile_form(request, work, season));
		/* (c) The profile's own limits. */
		if (series->profile_slug != NULL) {
			HtmxP *line = htmx_p_new();
			g_autofree gchar *href = g_strdup_printf("/quality/%s", series->profile_slug);
			g_autofree gchar *words = g_strdup_printf("Change the limits of %s itself, on its page",
				series->profile_name != NULL ? series->profile_name : "the profile");

			htmx_element_add_class(HTMX_ELEMENT(line), "help");
			ADD(line, axis_web_browser_link(href, words));
			ADD(box, line);
		}
		return HTMX_NODE(box);
	}
	switch (kind) {
	case AXIS_ACQUIRE_ATTENTION_EXHAUSTED:
		ADD(box, axis_web_storage_text("help", "The releases that failed before are on the series' blocklist, below. "
			"Take one off it, or clear the blocklist, and search again; or wait for new releases."));
		if (admin) {
			g_autofree gchar *clear = g_strdup_printf("/series/%" G_GINT64_FORMAT "/blocklist/clear", work->series_id);
			HtmxDiv *line = htmx_div_new();

			HtmxNode *clearing;

			/* Searching again first; clearing, which cannot be undone, last
			 * and apart. */
			htmx_element_add_class(HTMX_ELEMENT(line), "film-actions");
			ADD(line, search_again(request, work, season, back));
			clearing = button_form(request, clear, "Clear the blocklist", "button-small button-danger", "back", back,
				AXIS_WEB_PLACE_AT, "resolve", NULL);
			htmx_element_add_class(HTMX_ELEMENT(clearing), "actions-apart");
			ADD(line, clearing);
			ADD(box, line);
		}
		break;
	case AXIS_ACQUIRE_ATTENTION_NO_INDEXER:
	case AXIS_ACQUIRE_ATTENTION_INDEXER_ERROR:
	case AXIS_ACQUIRE_ATTENTION_NO_CLIENT:
	case AXIS_ACQUIRE_ATTENTION_CLIENT_ERROR: {
		gboolean indexers = kind == AXIS_ACQUIRE_ATTENTION_NO_INDEXER || kind == AXIS_ACQUIRE_ATTENTION_INDEXER_ERROR;

		if (admin) {
			HtmxP *line = htmx_p_new();

			htmx_element_add_class(HTMX_ELEMENT(line), "help");
			ADD(line, axis_web_browser_link(indexers ? "/indexers" : "/downloads/clients", indexers ?
				"Look at the indexers" : "Look at the download clients"));
			ADD(box, line);
			ADD(box, search_again(request, work, season, back));
		} else {
			ADD(box, axis_web_storage_text("help", indexers ? "An administrator can look at the indexers and search "
				"again." : "An administrator can look at the download clients and search again."));
		}
		break;
	}
	case AXIS_ACQUIRE_ATTENTION_ROOT_OFFLINE:
	case AXIS_ACQUIRE_ATTENTION_PROFILE_UNUSABLE: {
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "help");
		ADD(line, axis_web_browser_link(settings, kind == AXIS_ACQUIRE_ATTENTION_ROOT_OFFLINE ?
			"Choose another destination under Settings for this series" :
			"Choose another quality profile under Settings for this series"));
		ADD(box, line);
		if (admin)
			ADD(box, search_again(request, work, season, back));
		break;
	}
	case AXIS_ACQUIRE_ATTENTION_METADATA:
		if (admin) {
			g_autofree gchar *sync = g_strdup_printf("/series/%" G_GINT64_FORMAT "/sync", work->series_id);
			HtmxDiv *line = htmx_div_new();

			htmx_element_add_class(HTMX_ELEMENT(line), "film-actions");
			ADD(line, button_form(request, sync, "Update details now", "button-small", "back", back,
				AXIS_WEB_PLACE_AT, "resolve", NULL));
			ADD(line, search_again(request, work, season, back));
			ADD(box, line);
		} else {
			ADD(box, axis_web_storage_text("help", "An administrator can update the series' details and search "
				"again."));
		}
		break;
	default:
		if (admin)
			ADD(box, search_again(request, work, season, back));
		else
			ADD(box, axis_web_storage_text("help", "An administrator can search again."));
		break;
	}
	return HTMX_NODE(box);
}

static HtmxResponse *
releases_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	ReleasesWork *work = data;
	gboolean admin = axis_web_request_is_admin(request);
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(GPtrArray) order = g_ptr_array_new();
	g_autofree gchar *label = NULL;
	g_autofree gchar *what = NULL;
	g_autofree gchar *back = NULL;
	g_autofree gchar *page_title = NULL;
	const AxisAcquireSearchInfo *s;
	AxisWebNotice notice;
	HtmxNode *card;
	gint season = work->season;
	guint i;

	if (g_error_matches(work->error, AXIS_TV_ERROR, AXIS_TV_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	label = axis_tv_series_label(work->series->title, work->series->year);
	if (work->episode_id > 0) {
		for (i = 0; i < work->episodes->len; i++) {
			const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);
			g_autofree gchar *number = NULL;

			if (e->id != work->episode_id || what != NULL)
				continue;
			season = e->season;
			number = axis_tv_episode_label(e->season, e->number);
			what = e->title != NULL ? g_strdup_printf("%s, %s", number, e->title) : g_strdup(number);
		}
		if (what == NULL)
			return axis_web_error_respond(request, 404, "Not found", "The series has no such episode.");
	} else {
		what = season == 0 ? g_strdup("the specials") : g_strdup_printf("season %d", season);
	}
	back = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d", work->series_id, season);
	if (work->episode_id == 0 && season == 0)
		page_title = g_strdup_printf("Releases found for the specials of %s", work->series->title);
	else
		page_title = g_strdup_printf("Releases found for %s %s", work->series->title, what);
	/* The notice where the form was: the box of what puts it right, a
	 * release's row, the blocklist (add-activity-feedback). */
	/* (A grab refused because its search had expired is not a success.) */
	axis_web_notice_begin(&notice, request, g_strcmp0(work->done, "expired") == 0, axis_tv_web_done_text(work->done,
		work->series, work->episodes), HTMX_NODE(content));
	ADD(content, heading(1, page_title));
	{
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "series-back");
		ADD(line, link_text(back, label));
		ADD(content, line);
	}
	/* A person's own look: everything the indexers have, to choose from. */
	{
		HtmxDiv *actions = htmx_div_new();
		const gchar *level = work->episode_id > 0 ? "episode" : "season";
		gint64 item = work->episode_id > 0 ? work->episode_id : season;
		g_autofree gchar *manual = axis_web_manual_path("/series", work->series_id, level, item);

		htmx_element_add_class(HTMX_ELEMENT(actions), "film-actions");
		if (admin)
			ADD(actions, axis_web_manual_button(request, "/series", work->series_id, level, item, "Manual search"));
		ADD(actions, axis_web_action_link_new(AXIS_WEB_ACTION_PLAIN, manual, "The last manual search"));
		ADD(content, actions);
	}
	card = axis_web_storage_card("Releases found by the last search");
	s = work->releases->search;
	if (s == NULL) {
		ADD(card, axis_web_storage_text("help", "Not searched for yet. What a search finds is listed here, each release "
			"accepted or rejected with every reason and the episodes it holds."));
	} else {
		g_autofree gchar *when = axis_web_format_time(s->finished_us > 0 ? s->finished_us : s->started_us, "");
		g_autofree gchar *found = s->how != NULL ? g_strdup(s->how) : g_strdup_printf("%u found", s->n_found);
		g_autofree gchar *line = g_strdup_printf("Last search %s%s%s. %s; %u accepted.", when,
			s->requested_by != NULL ? " by " : "", s->requested_by != NULL ? s->requested_by : "", found, s->n_accepted);

		ADD(card, axis_web_storage_text("film-search-line", line));
		if (s->outcome_text != NULL)
			ADD(card, axis_web_storage_text("film-outcome", s->outcome_text));
		/* Releases that can no longer be grabbed: said, and a search now. */
		if (admin && work->n_gone > 0 && s->finished_us > 0)
			ADD(card, gone_line(request, work, season, &notice));
		/* Next to what it ended in, what puts it right. */
		{
			HtmxNode *resolve = resolve_box(request, work, season, admin, &notice);

			if (resolve != NULL)
				ADD(card, resolve);
		}
		for (i = 0; i < work->releases->candidates->len; i++)
			g_ptr_array_add(order, g_ptr_array_index(work->releases->candidates, i));
		g_ptr_array_sort(order, compare_candidates);
		if (order->len > 0) {
			HtmxNode *table = axis_web_table_new("series-releases", release_columns);
			HtmxTbody *body = htmx_tbody_new();

			for (i = 0; i < order->len && i < AXIS_TV_WEB_RELEASES_SHOWN; i++) {
				const AxisAcquireCandidate *c = g_ptr_array_index(order, i);
				const OneClick *keeps = NULL;
				const gchar *holds = NULL;
				gboolean mismatched = FALSE;
				guint k;

				for (k = 0; k < work->releases->candidates->len; k++) {
					if (g_ptr_array_index(work->releases->candidates, k) != c)
						continue;
					holds = g_ptr_array_index(work->releases->holds, k);
					mismatched = g_array_index(work->releases->mismatched, gboolean, k);
					keeps = keeps_at(work, k);
				}
				ADD(body, release_row(request, work, c, holds, mismatched, keeps, admin, &notice));
			}
			ADD(table, body);
			ADD(card, table);
			ADD(card, axis_web_storage_text("help", "\"Ruled out\": a fixed rule rejects it (another series, no "
				"episode named, a sample...), and no one can "
				"grab it. \"Episode not listed\": it is numbered for an episode the episode list does not have; "
				"Settings for this series counts these."));
			if (admin && (work->n_gone == 0 || work->n_live > 0))
				ADD(card, axis_web_storage_text("help", "\"Grab it anyway\" sends a release that was rejected (not "
					"wanted, or by the profile), as a grab by hand; the episodes it holds are claimed all the same, and "
					"one in flight stops it. A release numbered differently from TMDb's episode list is taken only by "
					"Grab this one on a manual search, after its warning."));
		}
	}
	ADD(content, card);
	ADD(content, blocklist_card(request, work, admin, &notice));
	axis_web_notice_end(&notice);
	return axis_web_page_respond(request, page_title, HTMX_NODE(content));
}

static HtmxResponse *
handle_releases(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	ReleasesWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *episode = htmx_request_get_query_param(request, "episode");
	const gchar *season = htmx_request_get_query_param(request, "season");
	guint64 value = 0;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such series.");
	work = g_new0(ReleasesWork, 1);
	work->series_id = id;
	work->season = -1;
	work->admin = axis_web_request_is_admin(request);
	{
		const gchar *done = htmx_request_get_query_param(request, "done");
		g_autofree gchar *known = axis_tv_web_done_text(done, NULL, NULL);

		if (known != NULL)
			work->done = g_strdup(done);
	}
	if (episode != NULL && g_ascii_string_to_unsigned(episode, 10, 1, G_MAXINT64, &value, NULL))
		work->episode_id = (gint64)value;
	else if (season != NULL && g_ascii_string_to_unsigned(season, 10, 0, 10000, &value, NULL))
		work->season = (gint)value;
	if (work->episode_id == 0 && work->season < 0) {
		releases_work_free(work);
		return axis_web_error_respond(request, 400, "Not shown", "Say which episode or season.");
	}
	return axis_tv_web_dispatch(user_data, request, releases_run, releases_done, work, releases_work_free);
}

/* ── The calendar ───────────────────────────────────────────────── */

/* The days the calendar shows: a week back, two ahead. */
static void
calendar_days(
	const AxisTvRules *rules,
	gchar              from[11],
	gchar              to[11]
){
	axis_tv_today(rules->now_us - (gint64)7 * 86400 * G_USEC_PER_SEC, from);
	axis_tv_today(rules->now_us + (gint64)14 * 86400 * G_USEC_PER_SEC, to);
}

/* The series (as a list reads them) and the episodes that air in the
 * calendar's three weeks, by the index on the air date: two statements, and
 * no episode of another day is read. */
static void
calendar_run(
	AxisTv   *self,
	gpointer  data
){
	AllWork *work = data;
	g_autofree gchar *days = NULL;
	AxisDbConn *conn;
	gchar from[11];
	gchar to[11];

	axis_tv_get_rules(self, &work->rules);
	calendar_days(&work->rules, from, to);
	days = g_strdup_printf("{%s,%s}", from, to);
	conn = axis_db_pool_acquire(self->pool, &work->error);
	if (conn == NULL)
		return;
	if (axis_tv_store_series(conn, AXIS_TV_SERIES_LIST, NULL, &work->series, &work->error))
		axis_tv_store_episodes_of(conn, AXIS_TV_EPISODES_OF_DAYS, days, FALSE, &work->episodes, &work->error);
	axis_db_pool_release(self->pool, conn);
}

static gint
compare_dates(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

static gchar *
day_heading(
	const gchar *date,
	const gchar *today
){
	gint64 us = axis_tv_date_us(date);
	g_autoptr(GDateTime) when = us > 0 ? g_date_time_new_from_unix_utc(us / G_USEC_PER_SEC) : NULL;
	g_autofree gchar *text = when != NULL ? g_date_time_format(when, "%A %-e %B") : g_strdup(date);

	return g_strdup_printf("%s%s", g_strstrip(text), strcmp(date, today) == 0 ? ", today" : "");
}

static HtmxResponse *
calendar_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	AllWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(GPtrArray) days = g_ptr_array_new_with_free_func(g_free);
	gchar from[11];
	gchar to[11];
	HtmxDiv *calendar;
	guint shown = 0;
	guint i;
	guint k;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	calendar_days(&work->rules, from, to);
	ADD(content, heading(1, "TV calendar"));
	ADD(content, axis_web_storage_text(NULL, "The episodes of the series Axis manages, from a week ago to two weeks "
		"ahead, by the day they air (in UTC), with the state of each. An episode already in the library is not "
		"listed, and neither is anything of a series on disk that Axis does not manage."));
	/* The days with episodes, in order. */
	for (i = 0; i < work->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);
		gboolean known = FALSE;

		if (e->air_date == NULL || strcmp(e->air_date, from) < 0 || strcmp(e->air_date, to) > 0 || e->n_files > 0)
			continue;
		for (k = 0; k < days->len && !known; k++)
			known = strcmp(g_ptr_array_index(days, k), e->air_date) == 0;
		if (!known)
			g_ptr_array_add(days, g_strdup(e->air_date));
	}
	g_ptr_array_sort(days, compare_dates);
	calendar = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(calendar), "series-calendar");
	for (k = 0; k < days->len; k++) {
		const gchar *date = g_ptr_array_index(days, k);
		g_autofree gchar *head = day_heading(date, work->rules.today);
		HtmxElement *section = HTMX_ELEMENT(htmx_section_new());
		HtmxUl *list = htmx_ul_new();

		htmx_element_add_class(section, "calendar-day");
		if (strcmp(date, work->rules.today) == 0)
			htmx_element_add_class(section, "calendar-today");
		ADD(section, heading(2, head));
		htmx_element_add_class(HTMX_ELEMENT(list), "calendar-list");
		for (i = 0; i < work->episodes->len; i++) {
			const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);
			const AxisTvSeries *s;
			g_autofree gchar *label = NULL;
			g_autofree gchar *number = NULL;
			g_autofree gchar *href = NULL;
			HtmxLi *item;

			if (g_strcmp0(e->air_date, date) != 0 || e->n_files > 0 || (s = series_of(work, e->series_id)) == NULL)
				continue;
			label = axis_tv_series_label(s->title, s->year);
			number = axis_tv_episode_label(e->season, e->number);
			href = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d", s->id, e->season);
			item = htmx_li_new();
			htmx_element_add_class(HTMX_ELEMENT(item), "calendar-item");
			ADD(item, axis_tv_web_mark(axis_tv_episode_derive(e, s, &work->rules, NULL)));
			ADD(item, link_text(href, label));
			ADD(item, axis_web_storage_text("calendar-number", number));
			ADD(item, axis_web_storage_text("calendar-title", e->title != NULL ? e->title : ""));
			ADD(list, item);
			shown++;
		}
		ADD(section, list);
		ADD(calendar, section);
	}
	if (shown == 0) {
		/* (The empty calendar is not shown: it goes.) */
		g_object_unref(calendar);
		ADD(content, axis_web_storage_text("no-results", work->series->len == 0 ? "No series is managed yet: add one, "
			"or manage one on disk from its page, and its episodes appear here by the day they air." : "No episode of "
			"your series that is not in the library airs in these three weeks."));
	} else {
		ADD(content, calendar);
	}
	return axis_web_page_respond(request, "TV calendar", HTMX_NODE(content));
}

static HtmxResponse *
handle_calendar(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return axis_tv_web_dispatch(user_data, request, calendar_run, calendar_done, g_new0(AllWork, 1), all_work_free);
}

/* ── Wanted ─────────────────────────────────────────────────────── */

/* The series and the episode share a column: the reason beside them needs
 * the room. */
static const AxisWebColumn wanted_columns[] = {
	{ "Episode", AXIS_WEB_COL_NAME },
	{ "Air date", AXIS_WEB_COL_TEXT },
	{ "State", AXIS_WEB_COL_STATE },
	{ "Why", AXIS_WEB_COL_WIDE },
	{ "Last searched", AXIS_WEB_COL_DATE },
	{ NULL, 0 }
};

/* What the list holds: the episodes missing (wanted, searched for, needing
 * attention); an episode on disk below its profile's cutoff only under its
 * own tab (Upgrades), so that the list never fills with episodes on disk. */
static gboolean
wanted_state(
	AxisTvState state,
	gboolean    upgrades
){
	if (upgrades)
		return state == AXIS_TV_UPGRADE_WANTED;
	return state == AXIS_TV_WANTED || state == AXIS_TV_ATTENTION || state == AXIS_TV_SEARCHING;
}

/* How many episodes a page of Wanted lists. */
#define WANTED_PAGE 100

/* The fewest characters the box Series filters by, and the most it takes. */
#define WANTED_SEARCH_MIN 2
#define WANTED_SEARCH_MAX 100

/*
 * A page of Wanted, in three statements whatever the library's size.  The
 * series and their episodes counted by state (axis_tv_store_overview()): the
 * tabs' numbers, and the place of every episode that is in a state the tab
 * lists (for state=held, of those that need attention because their last
 * search found a release only a person can grab: series_search.n_person_only,
 * the count the page "Needs attention" reads for its line about them).  They
 * are ordered by series, season and number and cut to the page; then the
 * facts of the page's episodes alone are read (the episode facts statement,
 * by their ids), for the words of each row.  No episode that is not on the
 * page is read.
 *
 * With the box Series filled (?q=), one statement first: the series whose
 * name contains it, case ignored, which the counting statements are then
 * given, so that the tabs, the reasons, the pages and the button for every
 * one of a reason hold their episodes alone.
 */
static void
wanted_run(
	AxisTv   *self,
	gpointer  data
){
	AllWork *work = data;
	g_autoptr(GPtrArray) all = NULL;
	g_autoptr(GArray) members = NULL;
	g_autoptr(GArray) kept = g_array_new(FALSE, FALSE, sizeof(AxisTvMember));
	g_autoptr(GString) ids = g_string_new("{");
	gboolean upgrades = work->filtered && work->filter == AXIS_TV_UPGRADE_WANTED;
	gint64 after = cursor_id(work->after);
	gint64 before = after == 0 ? cursor_id(work->before) : 0;
	g_autofree gchar *named = NULL;
	AxisTvTotals totals;
	AxisDbConn *conn;
	guint start = 0;
	guint end;
	guint i;

	axis_tv_get_rules(self, &work->rules);
	conn = axis_db_pool_acquire(self->pool, &work->error);
	if (conn == NULL)
		return;
	/* The series whose name contains what the box holds ("{}": none). */
	if (work->searching) {
		g_autoptr(AxisDbResult) result = NULL;
		const gchar *params[1] = { work->search };

		if (!axis_db_conn_exec(conn, "SELECT coalesce(array_agg(s.id ORDER BY s.id), '{}')::text FROM series s"
		        " JOIN meta_title t ON t.id = s.title_id WHERE strpos(lower(t.title), lower($1::text)) > 0", 1, params,
		        &result, &work->error)) {
			axis_db_pool_release(self->pool, conn);
			return;
		}
		named = g_strdup(axis_db_result_get_n_rows(result) > 0 && axis_db_result_get_text(result, 0, 0) != NULL ?
			axis_db_result_get_text(result, 0, 0) : "{}");
	}
	if (!axis_tv_store_overview(self, conn, named, upgrades ? AXIS_TV_MEMBERS_OF_UPGRADES : AXIS_TV_MEMBERS_OF_WANTED,
	        &all, &totals, &members, &work->error)) {
		axis_db_pool_release(self->pool, conn);
		return;
	}
	memcpy(work->counts, totals.counts, sizeof(work->counts));
	work->total = totals.counts[AXIS_TV_WANTED] + totals.counts[AXIS_TV_ATTENTION] + totals.counts[AXIS_TV_SEARCHING];
	work->series = g_ptr_array_new_with_free_func((GDestroyNotify)axis_tv_series_free);
	for (i = 0; i < all->len; i++) {
		AxisTvSummary *summary = g_ptr_array_index(all, i);

		g_ptr_array_add(work->series, g_steal_pointer(&summary->series));
	}
	/* The tab's episodes, in order (the members are ordered already): of
	 * one series, of one reason, when the address says so. */
	work->all_ids = g_string_new(NULL);
	for (i = 0; i < members->len; i++) {
		const AxisTvMember *member = &g_array_index(members, AxisTvMember, i);

		if (!wanted_state(member->state, upgrades) || (work->filtered && member->state != work->filter) ||
		    (work->held && !member->held))
			continue;
		if (work->series_filter != 0 && member->series_id != work->series_filter)
			continue;
		if (member->state == AXIS_TV_ATTENTION && (guint)member->kind < G_N_ELEMENTS(work->kinds))
			work->kinds[member->kind]++;
		if (work->by_reason && member->kind != work->reason)
			continue;
		g_array_append_val(kept, *member);
		/* What not monitoring it puts right (not what is in flight). */
		if (work->admin && work->filtered && member->state == AXIS_TV_ATTENTION &&
		    axis_acquire_attention_ends_unmonitored(member->kind)) {
			work->n_stoppable++;
			if (work->n_all < AXIS_WEB_UNMONITOR_MAX) {
				g_string_append_printf(work->all_ids, "%s%" G_GINT64_FORMAT, work->all_ids->len > 0 ? "," : "",
					member->id);
				work->n_all++;
			}
		}
	}
	work->matching = kept->len;
	/* The page: after an episode, before one, or the first (an episode no
	 * longer listed: the first). */
	end = MIN(WANTED_PAGE, kept->len);
	if (after == 0 && before == 0 && work->page > 1) {
		start = (guint)MIN((guint64)(work->page - 1) * WANTED_PAGE, kept->len);
		end = MIN(start + WANTED_PAGE, kept->len);
	}
	for (i = 0; i < kept->len; i++) {
		gint64 id = g_array_index(kept, AxisTvMember, i).id;

		if (after != 0 && id == after) {
			start = i + 1;
			end = MIN(start + WANTED_PAGE, kept->len);
		} else if (before != 0 && id == before) {
			end = i;
			start = end > WANTED_PAGE ? end - WANTED_PAGE : 0;
		}
	}
	if (end < kept->len && end > start)
		work->next = g_strdup_printf("%" G_GINT64_FORMAT, g_array_index(kept, AxisTvMember, end - 1).id);
	if (start > 0 && end > start)
		work->previous = g_strdup_printf("%" G_GINT64_FORMAT, g_array_index(kept, AxisTvMember, start).id);
	for (i = start; i < end; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, ids->len > 1 ? "," : "",
			g_array_index(kept, AxisTvMember, i).id);
	g_string_append_c(ids, '}');
	if (end > start)
		axis_tv_store_episodes_of(conn, AXIS_TV_EPISODES_OF_IDS, ids->str, FALSE, &work->episodes, &work->error);
	else
		work->episodes = g_ptr_array_new_with_free_func((GDestroyNotify)axis_tv_episode_free);
	axis_db_pool_release(self->pool, conn);
}

/* The Wanted page's own filters as a query ("reason=rejected&series=12&q=
 * harbour"), or %NULL for none; @reason: with the reason's. */
static gchar *
wanted_more(
	const AllWork *work,
	gboolean       reason
){
	GString *more = g_string_new(NULL);

	if (reason && work->by_reason)
		g_string_append_printf(more, "reason=%s", axis_acquire_attention_name(work->reason));
	if (work->series_filter != 0)
		g_string_append_printf(more, "%sseries=%" G_GINT64_FORMAT, more->len > 0 ? "&" : "", work->series_filter);
	if (work->searching) {
		g_autofree gchar *escaped = g_uri_escape_string(work->search, NULL, FALSE);

		g_string_append_printf(more, "%sq=%s", more->len > 0 ? "&" : "", escaped);
	}
	if (more->len == 0) {
		g_string_free(more, TRUE);
		return NULL;
	}
	return g_string_free(more, FALSE);
}

/* The tab's address, with the filters: "/series/wanted?state=..&..". */
static gchar *
wanted_href(
	const AllWork *work,
	gboolean       reason
){
	g_autofree gchar *more = wanted_more(work, reason);
	gboolean upgrades = work->filtered && work->filter == AXIS_TV_UPGRADE_WANTED;
	const gchar *state = work->held ? "held" : upgrades ? "upgrade_wanted" : work->filtered ? "attention" : NULL;

	return g_strdup_printf("/series/wanted%s%s%s%s%s", state != NULL || more != NULL ? "?" : "",
		state != NULL ? "state=" : "", state != NULL ? state : "", state != NULL && more != NULL ? "&" : "",
		more != NULL ? more : "");
}

/* A reason's name for a person: the kind's phrase with a capital. */
static gchar *
reason_label(AxisAcquireAttention kind)
{
	const gchar *phrase = axis_acquire_attention_phrase(kind);

	return g_strdup_printf("%c%s", g_ascii_toupper(phrase[0]), phrase + 1);
}

/* The reasons the episodes that need attention have (of the series the
 * address names), each a link to its own. */
static HtmxNode *
reason_tabs(const AllWork *work)
{
	HtmxNav *tabs = htmx_nav_new();
	HtmxUl *list = htmx_ul_new();
	AllWork every = *work;
	g_autofree gchar *href = NULL;
	guint total = 0;
	guint i;

	for (i = 0; i < G_N_ELEMENTS(work->kinds); i++)
		total += work->kinds[i];
	htmx_element_add_class(HTMX_ELEMENT(tabs), "kind-tabs");
	htmx_element_set_attribute(HTMX_ELEMENT(tabs), "aria-label", "Why they need attention");
	every.by_reason = FALSE;
	href = wanted_href(&every, FALSE);
	ADD(list, tab_item(href, "Every reason", total, !work->by_reason));
	for (i = AXIS_ACQUIRE_ATTENTION_NONE + 1; i < G_N_ELEMENTS(work->kinds); i++) {
		AllWork one = *work;
		g_autofree gchar *link = NULL;
		g_autofree gchar *label = NULL;
		gboolean current = work->by_reason && work->reason == (AxisAcquireAttention)i;

		if (work->kinds[i] == 0 && !current)
			continue;
		one.by_reason = TRUE;
		one.reason = (AxisAcquireAttention)i;
		link = wanted_href(&one, TRUE);
		label = reason_label((AxisAcquireAttention)i);
		ADD(list, tab_item(link, label, work->kinds[i], current));
	}
	ADD(tabs, list);
	return HTMX_NODE(tabs);
}

/* A tab's address (@base: "/series/wanted?state=attention") with what the
 * box Series holds, so that a tab keeps the search. */
static gchar *
wanted_tab_href(
	const AllWork *work,
	const gchar   *base
){
	g_autofree gchar *escaped = NULL;

	if (!work->searching)
		return g_strdup(base);
	escaped = g_uri_escape_string(work->search, NULL, FALSE);
	return g_strdup_printf("%s%cq=%s", base, strchr(base, '?') != NULL ? '&' : '?', escaped);
}

/* The box Series: a GET form that keeps the tab, the reason and the series
 * the address names, and starts again from the first page; with Clear, the
 * same list without the search.  What is typed is matched against every
 * managed series' name, case ignored, once it is two characters long. */
static HtmxNode *
wanted_search_form(const AllWork *work)
{
	HtmxDiv *bar = htmx_div_new();
	HtmxForm *form = htmx_form_new();
	HtmxLabel *label = htmx_label_new_for("wanted-series");
	HtmxInput *input = htmx_input_new(HTMX_INPUT_TEXT);
	HtmxButton *button = htmx_button_new_submit();
	gboolean upgrades = work->filtered && work->filter == AXIS_TV_UPGRADE_WANTED;
	const gchar *state = work->held ? "held" : upgrades ? "upgrade_wanted" : work->filtered ? "attention" : NULL;
	g_autofree gchar *limit = g_strdup_printf("%d", WANTED_SEARCH_MAX);

	htmx_element_add_class(HTMX_ELEMENT(bar), "list-bar");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "action", "/series/wanted");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "method", "get");
	htmx_element_set_attribute(HTMX_ELEMENT(form), "role", "search");
	htmx_element_add_class(HTMX_ELEMENT(form), "list-filter");
	htmx_node_set_text_content(HTMX_NODE(label), "Series");
	ADD(form, label);
	htmx_element_set_id(HTMX_ELEMENT(input), "wanted-series");
	htmx_input_set_name(input, "q");
	htmx_input_set_placeholder(input, "Part of its name");
	htmx_element_set_attribute(HTMX_ELEMENT(input), "maxlength", limit);
	htmx_element_set_attribute(HTMX_ELEMENT(input), "autocomplete", "off");
	if (work->search != NULL)
		htmx_input_set_value(input, work->search);
	ADD(form, input);
	if (state != NULL)
		ADD(form, axis_web_auth_hidden("state", state));
	if (work->by_reason)
		ADD(form, axis_web_auth_hidden("reason", axis_acquire_attention_name(work->reason)));
	if (work->series_filter != 0) {
		g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->series_filter);

		ADD(form, axis_web_auth_hidden("series", id));
	}
	htmx_element_add_class(HTMX_ELEMENT(button), "button-small");
	htmx_node_set_text_content(HTMX_NODE(button), "Filter");
	ADD(form, button);
	if (work->search != NULL) {
		AllWork every = *work;
		g_autofree gchar *href = NULL;

		every.search = NULL;
		every.searching = FALSE;
		href = wanted_href(&every, TRUE);
		ADD(form, axis_web_browser_link(href, "Clear"));
	}
	ADD(bar, form);
	return HTMX_NODE(bar);
}

/* While one series' episodes are listed (?series=ID, which a series' page
 * links to): which series, and the way back to every series'.  No list of
 * every series is drawn: on a large library it would weigh more than the
 * page's hundred rows. */
static HtmxNode *
series_filter_line(const AllWork *work)
{
	HtmxP *line = htmx_p_new();
	HtmxSpan *before = htmx_span_new();
	HtmxSpan *after = htmx_span_new();
	AllWork every = *work;
	g_autofree gchar *back = NULL;
	g_autofree gchar *page = g_strdup_printf("/series/%" G_GINT64_FORMAT, work->series_filter);
	g_autofree gchar *label = NULL;
	guint i;

	for (i = 0; i < work->series->len && label == NULL; i++) {
		const AxisTvSeries *s = g_ptr_array_index(work->series, i);

		if (s->id == work->series_filter)
			label = axis_tv_series_label(s->title, s->year);
	}
	every.series_filter = 0;
	back = wanted_href(&every, TRUE);
	htmx_element_add_class(HTMX_ELEMENT(line), "help");
	htmx_node_set_text_content(HTMX_NODE(before), "Only the episodes of ");
	ADD(line, before);
	ADD(line, link_text(page, label != NULL ? label : "one series"));
	htmx_node_set_text_content(HTMX_NODE(after), ". ");
	ADD(line, after);
	ADD(line, link_text(back, "Show every series"));
	return HTMX_NODE(line);
}

static HtmxResponse *
wanted_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	AllWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *more = wanted_more(work, TRUE);
	AxisWebNotice placed;
	HtmxNode *card;
	HtmxNav *tabs;
	HtmxUl *list;
	HtmxNode *table;
	HtmxTbody *body;
	HtmxNode *form = NULL;
	guint total = work->total;
	guint rows = 0;
	guint ticks = 0;
	guint held = work->matching;
	guint i;
	AxisWebListAddress address;

	gboolean upgrades = work->filtered && work->filter == AXIS_TV_UPGRADE_WANTED;
	/* Many at once: an administrator's, of what needs attention. */
	gboolean stopping = work->admin && work->filtered && !upgrades;
	/* The button for every one: of one reason (held is one). */
	gboolean every = stopping && (work->by_reason || work->held);
	/* Their ticks: none, unless the address says "picks=all". */
	gboolean ticked = axis_web_picks_ticked(axis_web_picks_read(request), FALSE);

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	memset(&address, 0, sizeof(address));
	address.path = "/series/wanted";
	address.state = work->held ? "held" : upgrades ? "upgrade_wanted" : work->filtered ? "attention" : NULL;
	address.more = more;
	address.after = work->after;
	address.before = work->before;
	if (cursor_id(work->after) == 0 && cursor_id(work->before) == 0) {
		address.page = work->page;
		address.per_page = WANTED_PAGE;
	}
	ADD(content, heading(1, "Wanted episodes"));
	ADD(content, axis_web_storage_text(NULL, "The aired episodes Axis is looking for, and those that need a decision. "
		"Each is searched for automatically, the ones aired in the last week first, with more time between searches "
		"while nothing is found. An episode already on disk is not listed here; one below its quality profile's cutoff is "
		"under Upgrade wanted."));
	axis_web_notice_begin(&placed, request, FALSE, axis_web_unmonitor_notice(request, "episode", "episodes"),
		HTMX_NODE(content));
	{
		g_autofree gchar *title = work->by_reason ? reason_label(work->reason) : NULL;

		card = axis_web_storage_card(upgrades ? "Episodes wanted for an upgrade" : work->held ?
			"Episodes with a release only you can grab" : work->by_reason ? title : work->filtered ?
			"Episodes that need attention" : "All wanted episodes");
	}
	htmx_element_set_id(HTMX_ELEMENT(card), AXIS_WEB_UNMONITOR_PLACE);
	if (stopping) {
		form = axis_web_auth_post_form(request, "/series/wanted/unmonitor");
		ADD(form, axis_web_auth_hidden("state", work->held ? "held" : "attention"));
		if (work->by_reason || work->held)
			ADD(form, axis_web_auth_hidden("reason", axis_acquire_attention_name(work->held ?
				AXIS_ACQUIRE_ATTENTION_REJECTED : work->reason)));
		if (work->series_filter != 0) {
			g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->series_filter);

			ADD(form, axis_web_auth_hidden("series", id));
		}
		/* (The list comes back with the same search.) */
		if (work->searching)
			ADD(form, axis_web_auth_hidden("q", work->search));
	}
	table = axis_web_table_new("series-wanted", wanted_columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->episodes->len; i++) {
		const AxisTvEpisode *e = g_ptr_array_index(work->episodes, i);
		const AxisTvSeries *s = series_of(work, e->series_id);
		g_autofree gchar *reason = NULL;
		g_autofree gchar *label = NULL;
		g_autofree gchar *number = NULL;
		g_autofree gchar *href = NULL;
		AxisAcquireAttention kind = AXIS_ACQUIRE_ATTENTION_NONE;
		AxisTvState state;
		HtmxTr *row;

		if (s == NULL)
			continue;
		state = axis_tv_episode_derive_attention(e, s, &work->rules, &reason, &kind);
		/* The page's episodes were chosen by their state as it was counted
		 * (for state=held: those the page "Needs attention" counts on its
		 * line about the releases that wait for Grab this one, by the same
		 * rule).  One whose state changed between the two statements is left
		 * out: the next view lists it where it is now. */
		if (!wanted_state(state, upgrades) || (work->filtered && state != work->filter) ||
		    (work->held && kind != AXIS_ACQUIRE_ATTENTION_REJECTED) || (work->by_reason && kind != work->reason))
			continue;
		label = axis_tv_series_label(s->title, s->year);
		number = axis_tv_episode_label(e->season, e->number);
		href = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=%d", s->id, e->season);
		row = htmx_tr_new();
		{
			HtmxTd *cell = htmx_td_new();
			HtmxP *line = htmx_p_new();
			g_autofree gchar *text = e->title != NULL ? g_strdup_printf("%s, %s", number, e->title) :
				g_strdup(number);

			htmx_element_add_class(HTMX_ELEMENT(line), "episode-line");
			ADD(line, bdi_text(text));
			if (form != NULL && state == AXIS_TV_ATTENTION && axis_acquire_attention_ends_unmonitored(kind)) {
				g_autofree gchar *named = g_strdup_printf("%s %s", label, number);

				ADD(cell, axis_web_unmonitor_tick(e->id, named, ticked));
				ticks++;
			}
			ADD(cell, link_text(href, label));
			ADD(cell, line);
			ADD(row, cell);
		}
		ADD(row, cell_text(e->air_date));
		ADD(row, cell_node(axis_tv_web_mark(state)));
		if (state == AXIS_TV_ATTENTION) {
			/* What is wrong, a link to where it is put right. */
			AxisTvAttentionItem item;
			g_autofree gchar *where = NULL;

			memset(&item, 0, sizeof(item));
			item.episode_id = e->id;
			item.season = e->season;
			item.number = e->number;
			item.kind = kind;
			item.search_id = e->search_id;
			item.import_id = e->import_id;
			where = axis_tv_web_attention_href(s->id, &item);
			ADD(row, cell_node(link_text(where, reason)));
		} else {
			ADD(row, cell_text(reason));
		}
		ADD(row, cell_time(e->last_search_us));
		ADD(body, row);
		rows++;
	}
	tabs = htmx_nav_new();
	htmx_element_add_class(HTMX_ELEMENT(tabs), "kind-tabs");
	htmx_element_set_attribute(HTMX_ELEMENT(tabs), "aria-label", "Wanted episodes");
	list = htmx_ul_new();
	{
		/* (Each keeps what the box Series holds.) */
		g_autofree gchar *all_tab = wanted_tab_href(work, "/series/wanted");
		g_autofree gchar *attention_tab = wanted_tab_href(work, "/series/wanted?state=attention");
		g_autofree gchar *held_tab = wanted_tab_href(work, "/series/wanted?state=held");
		g_autofree gchar *upgrade_tab = wanted_tab_href(work, "/series/wanted?state=upgrade_wanted");

		ADD(list, tab_item(all_tab, "All", total, !work->filtered));
		ADD(list, tab_item(attention_tab, "Needs attention", work->counts[AXIS_TV_ATTENTION],
			work->filtered && work->filter == AXIS_TV_ATTENTION && !work->held));
		/* A part of "Needs attention", reached from the page of that name: its
		 * tab is there only while it is the one open (its number is not known
		 * to the other tabs, which do not read the searches). */
		if (work->held)
			ADD(list, tab_item(held_tab, "Waiting for Grab this one", held, TRUE));
		if (work->counts[AXIS_TV_UPGRADE_WANTED] > 0 || upgrades)
			ADD(list, tab_item(upgrade_tab, "Upgrade wanted", work->counts[AXIS_TV_UPGRADE_WANTED], upgrades));
	}
	ADD(tabs, list);
	ADD(content, tabs);
	/* Needs attention: by why, and by series. */
	if (work->filtered && !work->held && !upgrades)
		ADD(content, reason_tabs(work));
	ADD(content, wanted_search_form(work));
	if (work->search != NULL && !work->searching)
		ADD(content, axis_web_storage_text("help", "Type at least 2 characters of the name: until then, every series is "
			"listed."));
	if (work->series_filter != 0)
		ADD(content, series_filter_line(work));
	ADD(table, body);
	if (rows > 0)
		axis_web_notice_put(&placed, card, AXIS_WEB_UNMONITOR_PLACE);
	if (rows == 0) {
		/* What is not shown is freed with the page's other pieces. */
		HtmxDiv *unused = htmx_div_new();

		ADD(unused, card);
		ADD(unused, table);
		if (form != NULL)
			ADD(unused, form);
		g_object_unref(unused);
		if (work->searching) {
			g_autofree gchar *none = g_strdup_printf("No episode of a series whose name contains \"%s\" is on this "
				"list. Select Clear to see every series.", work->search);

			ADD(content, axis_web_storage_text("no-results", none));
		} else {
			ADD(content, axis_web_storage_text("no-results", upgrades ? "No episode on disk is wanted for an upgrade." :
				work->held ? "No episode has a release that waits for Grab this one." :
				work->by_reason ? "No episode needs attention for this reason." :
				work->filtered ? "No episode needs attention." : "No episode is wanted."));
		}
	} else if (form != NULL) {
		g_autofree gchar *help = NULL;

		/* Every one of the page ticked or none: the box in the heading, and
		 * the links for a phone and a browser without htmx. */
		if (ticks > 0) {
			g_autofree gchar *href = axis_web_list_href(&address);

			axis_web_picks_add(table, 0, "wanted-picks", "episodes", href, ticked);
			ADD(form, axis_web_picks_links(href, AXIS_WEB_UNMONITOR_PLACE));
		}
		ADD(form, table);
		if (ticks == 0)
			help = g_strdup("None of these can be put right by not monitoring it: what is in flight (a blocked import, "
				"a download left at its client) needs a person whether or not Axis looks for the episode.");
		else if (every && work->n_all < work->n_stoppable)
			help = g_strdup_printf("An episode that is no longer monitored is not searched for by itself, and no "
				"longer needs attention for this. Its series' page can start monitoring it again. The second button "
				"takes the first %u of the %u listed on every page; the rest stay for the next time.", work->n_all,
				work->n_stoppable);
		else if (every)
			help = g_strdup("An episode that is no longer monitored is not searched for by itself, and no longer "
				"needs attention for this. Its series' page can start monitoring it again. The second button takes "
				"every one listed, on every page.");
		else
			help = g_strdup("An episode that is no longer monitored is not searched for by itself, and no longer "
				"needs attention for a reason about finding it. Its series' page can start monitoring it again. To "
				"stop monitoring every episode of one reason, choose the reason above.");
		axis_web_unmonitor_buttons(form, ticks, every ? work->all_ids->str : NULL, every ? work->n_all : 0, help);
		ADD(card, form);
		ADD(content, card);
		ADD(content, axis_web_list_foot_new(&address, work->matching, rows, "episode", "episodes", work->next,
			work->previous));
	} else {
		ADD(card, table);
		ADD(content, card);
		/* How many there are in all and how many of them this page lists,
		 * with the pages before and after it. */
		ADD(content, axis_web_list_foot_new(&address, work->matching, rows, "episode", "episodes", work->next,
			work->previous));
	}
	axis_web_notice_end(&placed);
	return axis_web_page_respond(request, "Wanted episodes", HTMX_NODE(content));
}

static HtmxResponse *
handle_wanted(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AllWork *work = g_new0(AllWork, 1);
	const gchar *state = htmx_request_get_query_param(request, "state");
	const gchar *series = htmx_request_get_query_param(request, "series");
	guint64 value = 0;

	/* "held": the episodes that need attention and wait for Grab this one. */
	work->held = g_strcmp0(state, "held") == 0;
	/* One reason's: of those that need attention (not of held). */
	work->by_reason = !work->held && (state == NULL || g_strcmp0(state, "attention") == 0) &&
		axis_acquire_attention_from_name(htmx_request_get_query_param(request, "reason"), &work->reason);
	work->filtered = work->held || work->by_reason || g_strcmp0(state, "attention") == 0 ||
		g_strcmp0(state, "upgrade_wanted") == 0;
	work->filter = g_strcmp0(state, "upgrade_wanted") == 0 ? AXIS_TV_UPGRADE_WANTED : AXIS_TV_ATTENTION;
	if (series != NULL && g_ascii_string_to_unsigned(series, 10, 1, G_MAXINT64, &value, NULL))
		work->series_filter = (gint64)value;
	work->admin = axis_web_request_is_admin(request);
	work->after = query_value(request, "after", 24);
	work->before = query_value(request, "before", 24);
	work->page = axis_web_list_page_asked(request);
	/* The box Series: at most its length in characters; filtering from two. */
	work->search = query_value(request, "q", WANTED_SEARCH_MAX * 4);
	if (work->search != NULL && g_utf8_strlen(work->search, -1) > WANTED_SEARCH_MAX)
		g_clear_pointer(&work->search, g_free);
	work->searching = work->search != NULL && g_utf8_strlen(work->search, -1) >= WANTED_SEARCH_MIN;
	return axis_tv_web_dispatch(user_data, request, wanted_run, wanted_done, work, all_work_free);
}

/* ── Stop monitoring, many at once ──────────────────────────────── */

typedef struct
{
	GArray               *ids;	/* gint64: what the post names */
	gboolean              all;	/* the button for every one of a reason */
	gboolean              held;	/* posted from the tab held */
	gboolean              by_reason;
	AxisAcquireAttention  reason;
	gint64                series_filter;
	gchar                *search;	/* the box Series, to come back to */
	gchar                *user;
	AxisWebUnmonitored    counts;
	GError               *error;
} UnmonitorWork;

static void
unmonitor_work_free(gpointer data)
{
	UnmonitorWork *work = data;

	g_clear_pointer(&work->ids, g_array_unref);
	g_free(work->search);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

/* Each episode the post names, as it is now: stopped when it still needs
 * attention for a reason that not monitoring it ends (for the button of a
 * reason, that reason), else left and counted by why.  The change is the
 * episode's own (axis_tv_set_episode_monitored(), as its row's tick box on
 * the series' page): the series' history says who.  The episodes and their
 * series are read first, the changes made after, each in its own
 * transaction. */
static void
unmonitor_run(
	AxisTv   *self,
	gpointer  data
){
	UnmonitorWork *work = data;
	g_autoptr(GPtrArray) episodes = NULL;
	g_autoptr(GHashTable) by_id = g_hash_table_new(g_int64_hash, g_int64_equal);
	g_autoptr(GHashTable) series = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL,
		(GDestroyNotify)axis_tv_series_free);
	g_autoptr(GString) ids = g_string_new("{");
	AxisTvRules rules;
	AxisDbConn *conn;
	guint i;

	axis_tv_get_rules(self, &rules);
	for (i = 0; i < work->ids->len; i++)
		g_string_append_printf(ids, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(work->ids, gint64, i));
	g_string_append_c(ids, '}');
	conn = axis_db_pool_acquire(self->pool, &work->error);
	if (conn == NULL)
		return;
	if (!axis_tv_store_episodes_of(conn, AXIS_TV_EPISODES_OF_IDS, ids->str, FALSE, &episodes, &work->error)) {
		axis_db_pool_release(self->pool, conn);
		return;
	}
	for (i = 0; i < episodes->len; i++) {
		AxisTvEpisode *e = g_ptr_array_index(episodes, i);
		AxisTvSeries *s = NULL;

		g_hash_table_insert(by_id, &e->id, e);
		if (g_hash_table_contains(series, &e->series_id))
			continue;
		if (!axis_tv_store_series_one(conn, e->series_id, &s, &work->error)) {
			axis_db_pool_release(self->pool, conn);
			return;
		}
		if (s != NULL)
			g_hash_table_insert(series, &s->id, s);
	}
	axis_db_pool_release(self->pool, conn);
	for (i = 0; i < work->ids->len; i++) {
		gint64 id = g_array_index(work->ids, gint64, i);
		const AxisTvEpisode *e = g_hash_table_lookup(by_id, &id);
		const AxisTvSeries *s = e != NULL ? g_hash_table_lookup(series, &e->series_id) : NULL;
		g_autoptr(GError) local = NULL;
		AxisAcquireAttention kind = AXIS_ACQUIRE_ATTENTION_NONE;
		AxisTvState state;

		if (s == NULL) {
			work->counts.gone++;
			continue;
		}
		state = axis_tv_episode_derive_attention(e, s, &rules, NULL, &kind);
		if (state != AXIS_TV_ATTENTION)
			work->counts.not_needed++;
		else if (!axis_acquire_attention_ends_unmonitored(kind))
			work->counts.in_flight++;
		else if (work->all && kind != work->reason)
			work->counts.other++;
		else if (!axis_tv_set_episode_monitored(self, e->series_id, e->id, FALSE, work->user, &local)) {
			if (local->domain != AXIS_TV_ERROR) {
				g_propagate_error(&work->error, g_steal_pointer(&local));
				return;
			}
			if (local->code == AXIS_TV_ERROR_NOT_FOUND)
				work->counts.gone++;
			else
				work->counts.refused++;
		} else {
			work->counts.stopped++;
		}
	}
}

static HtmxResponse *
unmonitor_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	UnmonitorWork *work = data;
	g_autoptr(GString) location = g_string_new(work->held ? "/series/wanted?state=held" :
		"/series/wanted?state=attention");

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->by_reason && !work->held)
		g_string_append_printf(location, "&reason=%s", axis_acquire_attention_name(work->reason));
	if (work->series_filter != 0)
		g_string_append_printf(location, "&series=%" G_GINT64_FORMAT, work->series_filter);
	if (work->search != NULL) {
		g_autofree gchar *escaped = g_uri_escape_string(work->search, NULL, FALSE);

		g_string_append_printf(location, "&q=%s", escaped);
	}
	axis_web_storage_audit(request, "episodes: monitoring stopped for %u of %u", work->counts.stopped,
		work->ids->len);
	if (work->counts.stopped > 0)
		axis_web_attention_titles_changed(axis_web_from_request(request), AXIS_TV_MODULE_ID);
	axis_web_unmonitor_counts_add(location, &work->counts);
	return axis_web_place_redirect(request, location->str, "unmonitored", AXIS_WEB_UNMONITOR_PLACE);
}

static HtmxResponse *
handle_unmonitor(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	UnmonitorWork *work = g_new0(UnmonitorWork, 1);
	const gchar *series = htmx_request_get_form_value(request, "series");
	const gchar *search = htmx_request_get_form_value(request, "q");
	guint64 value = 0;

	work->ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	work->held = g_strcmp0(htmx_request_get_form_value(request, "state"), "held") == 0;
	work->by_reason = axis_acquire_attention_from_name(htmx_request_get_form_value(request, "reason"),
		&work->reason);
	if (series != NULL && g_ascii_string_to_unsigned(series, 10, 1, G_MAXINT64, &value, NULL))
		work->series_filter = (gint64)value;
	/* The search the list was filtered by, as the list reads it; anything
	 * else is left out of the way back. */
	if (search != NULL && strlen(search) <= WANTED_SEARCH_MAX * 4 && g_utf8_validate(search, -1, NULL)) {
		g_autofree gchar *stripped = g_strstrip(g_strdup(search));
		glong n = g_utf8_strlen(stripped, -1);

		if (n >= WANTED_SEARCH_MIN && n <= WANTED_SEARCH_MAX)
			work->search = g_steal_pointer(&stripped);
	}
	if (!axis_web_unmonitor_posted(request, work->ids, &work->all) || (work->all && !work->by_reason)) {
		gboolean none = work->ids->len == 0 && !work->all;

		unmonitor_work_free(work);
		return axis_web_error_respond(request, 400, "Not changed", none ? "Tick at least one episode." :
			"The form is not one this page offers. Load the page again.");
	}
	work->user = g_strdup(axis_web_request_get_username(request));
	return axis_tv_web_dispatch(user_data, request, unmonitor_run, unmonitor_done, work, unmonitor_work_free);
}

/* ── History ────────────────────────────────────────────────────── */

typedef struct
{
	gint64     before;
	GPtrArray *events;
	GError    *error;
} HistoryWork;

static void
history_work_free(gpointer data)
{
	HistoryWork *work = data;

	g_clear_pointer(&work->events, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
history_run(
	AxisTv   *self,
	gpointer  data
){
	HistoryWork *work = data;

	axis_tv_list_events(self, 0, work->before, AXIS_TV_WEB_HISTORY_PAGE + 1, &work->events, &work->error);
}

static const AxisWebColumn history_columns[] = {
	{ "When", AXIS_WEB_COL_DATE },
	{ "Series", AXIS_WEB_COL_NAME },
	{ "What", AXIS_WEB_COL_TEXT },
	{ "Details", AXIS_WEB_COL_WIDE },
	{ "By", AXIS_WEB_COL_TEXT },
	{ NULL, 0 }
};

static HtmxResponse *
history_done(
	AxisTv      *self,
	HtmxRequest *request,
	gpointer     data
){
	HistoryWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	guint shown;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, heading(1, "TV history"));
	ADD(content, axis_web_storage_text(NULL, "What happened to every series: episodes TMDb added or numbered "
		"anew, searches and what they found, grabs and why each release was chosen, failures, the blocklist, "
		"arrivals, imports, and every administrator's action."));
	shown = MIN(work->events->len, AXIS_TV_WEB_HISTORY_PAGE);
	if (shown == 0) {
		ADD(content, axis_web_storage_text("no-results", work->before > 0 ? "Nothing older." : "No series has a history "
			"yet. Add a series, and its searches, downloads and imports are listed here."));
	} else {
		HtmxNode *card = axis_web_storage_card("Events");
		HtmxNode *table = axis_web_table_new("series-history", history_columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < shown; i++) {
			const AxisTvEvent *e = g_ptr_array_index(work->events, i);
			HtmxTr *row = htmx_tr_new();

			ADD(row, cell_time(e->created_us));
			if (e->series_id > 0) {
				g_autofree gchar *href = g_strdup_printf("/series/%" G_GINT64_FORMAT, e->series_id);

				ADD(row, cell_node(link_text(href, e->title_label)));
			} else {
				ADD(row, cell_node(bdi_text(e->title_label)));
			}
			ADD(row, cell_text(event_label(e->kind)));
			ADD(row, cell_node(axis_web_breakable(e->text)));
			ADD(row, cell_text(e->by_user != NULL ? e->by_user : "Axis"));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
		if (work->events->len > AXIS_TV_WEB_HISTORY_PAGE) {
			const AxisTvEvent *last = g_ptr_array_index(work->events, shown - 1);
			g_autofree gchar *href = g_strdup_printf("/series/history?before=%" G_GINT64_FORMAT, last->id);
			/* The history is paged by a cursor, over more rows than are counted. */
			HtmxNode *pager = axis_web_pager_cursor_new(work->before > 0 ? "/series/history" : NULL, NULL, href);

			ADD(card, pager);
		}
		ADD(content, card);
	}
	return axis_web_page_respond(request, "TV history", HTMX_NODE(content));
}

static HtmxResponse *
handle_history(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	HistoryWork *work = g_new0(HistoryWork, 1);
	const gchar *before = htmx_request_get_query_param(request, "before");
	guint64 value = 0;

	if (before != NULL && g_ascii_string_to_unsigned(before, 10, 1, G_MAXINT64, &value, NULL))
		work->before = (gint64)value;
	return axis_tv_web_dispatch(user_data, request, history_run, history_done, work, history_work_free);
}

void
axis_tv_web_register_pages(
	AxisTv  *self,
	AxisWeb *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, "/series", AXIS_WEB_ROUTE_DEFAULT, handle_grid, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/calendar", AXIS_WEB_ROUTE_DEFAULT, handle_calendar, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/wanted", AXIS_WEB_ROUTE_DEFAULT, handle_wanted, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/series/wanted/unmonitor", AXIS_WEB_ROUTE_ADMIN, handle_unmonitor,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/history", AXIS_WEB_ROUTE_DEFAULT, handle_history, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/on-disk/:id", AXIS_WEB_ROUTE_DEFAULT, handle_disk, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/:id", AXIS_WEB_ROUTE_DEFAULT, handle_series, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/:id/season/:number", AXIS_WEB_ROUTE_DEFAULT,
		handle_series_season, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/:id/activity", AXIS_WEB_ROUTE_DEFAULT, handle_series_lines,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/:id/releases", AXIS_WEB_ROUTE_DEFAULT, handle_releases, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/series/:id/start-searching", AXIS_WEB_ROUTE_ADMIN, handle_series_start,
		self);
}
