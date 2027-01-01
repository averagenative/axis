/*
 * axis-music-web-tags.c - Tag plans: the pages of a comparison of tags
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/tags                      the comparisons, newest first, and
 *                                         the buttons that start one (page=)
 *   GET  /music/tags/compare              the question before a comparison of
 *                                         several albums: of an artist
 *                                         (artist=), a library folder
 *                                         (folder=) or every album
 *   POST /music/tags/compare              starts one: scope=album, artist,
 *                                         folder or all, id=, and confirm=yes
 *                                         for all but an album's
 *   GET  /music/tags/plans/:id            a comparison: how far it is, what it
 *                                         found, and its albums (show=, page=)
 *   GET  /music/tags/plans/:id/status     the part of it that says how far it
 *                                         is, asked for every 3 seconds
 *   GET  /music/tags/plans/:id/found      the part of it that counts what it
 *                                         found, asked for every minute
 *   POST /music/tags/plans/:id/stop       "Stop comparing"
 *   POST /music/tags/plans/:id/go-on      "Go on comparing"
 *
 * (add-music-module, stage 6, task 8.5; design.md section 13.)  Everything
 * here is an administrator's.  Fix tags may be off: a comparison only reads,
 * and nothing on these pages can write, move or rename a file.  How a
 * comparison stands is always what axis_music_fix_plan_look() says, since the
 * plan's own row says "comparing" also of one that was cancelled.  No press
 * starts a comparison beside a running one that has any of its albums, and
 * the pages then offer none.  An album's plan, and the files left as they are,
 * are in axis-music-web-tags-album.c; what a run would write of many albums,
 * with the ticks, in axis-music-web-tags-batch.c; and what a person chooses
 * about an album in axis-music-web-tags-choose.c.
 */

#include "modules/music/axis-music-private.h"

#include <string.h>

#include "web/axis-web-action-row.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT

#define TAGS_PAGE    "/music/tags"
#define COMPARE_PAGE "/music/tags/compare"

/* Comparisons, and albums, on a page. */
#define PLANS_PAGE  25
#define ALBUMS_PAGE 50

/* ── Pieces ─────────────────────────────────────────────────────── */

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxNode *node = level == 1 ? HTMX_NODE(htmx_h1_new()) : HTMX_NODE(htmx_h2_new());

	htmx_node_set_text_content(node, text);
	return node;
}

static gint64
number_of(const gchar *text)
{
	guint64 value = 0;

	if (text == NULL || text[0] == '\0' || strlen(text) > 18 ||
	    !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &value, NULL))
		return 0;
	return (gint64)value;
}

static gint64
param_id(GHashTable *params)
{
	return number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
}

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

HtmxNode *
axis_music_web_tags_words(const gchar *text)
{
	HtmxSpan *span = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(span), text);
	return HTMX_NODE(span);
}

gchar *
axis_music_web_tags_counted(
	gint64       n,
	const gchar *one,
	const gchar *many
){
	g_autofree gchar *count = axis_web_format_count((guint64)MAX(n, 0));

	return g_strdup_printf("%s %s", count, n == 1 ? one : many);
}

void
axis_music_web_tags_scope(
	HtmxNode    *form,
	const gchar *scope,
	gint64       id
){
	g_autofree gchar *text = g_strdup_printf("%" ID, id);

	ADD(form, axis_web_auth_hidden("scope", scope));
	ADD(form, axis_web_auth_hidden("id", text));
}

HtmxNode *
axis_music_web_tags_shows(
	const gchar            *path,
	const gchar            *label,
	const AxisMusicWebShow *shows,
	guint                   n_shows,
	const gchar            *now,
	const gchar            *more
){
	HtmxNav *nav = htmx_nav_new();
	HtmxUl *list = htmx_ul_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(list), "tabs");
	htmx_element_set_attribute(HTMX_ELEMENT(nav), "aria-label", label);
	for (i = 0; i < n_shows; i++) {
		HtmxLi *item = htmx_li_new();

		if (g_strcmp0(now, shows[i].word) == 0) {
			HtmxSpan *here = htmx_span_new();

			htmx_element_set_attribute(HTMX_ELEMENT(here), "aria-current", "page");
			htmx_node_set_text_content(HTMX_NODE(here), shows[i].label);
			ADD(item, here);
		} else {
			g_autofree gchar *href = g_strdup_printf("%s?show=%s%s", path, shows[i].word, more);

			ADD(item, axis_web_browser_link(href, shows[i].label));
		}
		ADD(list, item);
	}
	ADD(nav, list);
	return HTMX_NODE(nav);
}

HtmxNode *
axis_music_web_tags_read_only(void)
{
	HtmxP *line = htmx_p_new();

	htmx_element_add_class(HTMX_ELEMENT(line), "notice");
	ADD(line, axis_music_web_tags_words(AXIS_MUSIC_FIX_READ_ONLY_WORDS " "));
	ADD(line, axis_web_browser_link(AXIS_MUSIC_WEB_READ_ONLY_PLACE, "Open the setting"));
	return HTMX_NODE(line);
}

/* What a comparison covers, by the plan's scope and label.  (The label of one
 * of every album is "Every album".) */
static gchar *
covers(
	const gchar *scope,
	const gchar *label
){
	if (g_strcmp0(scope, "artist") == 0)
		return g_strdup_printf("The albums of %s", label);
	if (g_strcmp0(scope, "folder") == 0)
		return g_strdup_printf("The library folder %s", label);
	return g_strdup(label);
}

gchar *
axis_music_web_tags_running(const AxisMusicFixRunning *running)
{
	g_autofree gchar *what = g_strcmp0(running->scope, "album") == 0 ? g_strdup_printf("The album %s", running->label) :
		covers(running->scope, running->label);
	g_autofree gchar *done = axis_web_format_count((guint64)running->done);
	g_autofree gchar *albums = axis_music_web_tags_counted(running->albums, "album", "albums");

	return g_strdup_printf("%s, %s of %s done", what, done, albums);
}

static HtmxNode *
now_badge(AxisMusicFixPlanNow now)
{
	switch (now) {
	case AXIS_MUSIC_FIX_PLAN_COMPARING:
		return axis_web_browser_badge("Comparing", "badge-running");
	case AXIS_MUSIC_FIX_PLAN_CANCELLED:
		return axis_web_browser_badge("Cancelled", "badge-note");
	case AXIS_MUSIC_FIX_PLAN_STOPPED:
		return axis_web_browser_badge("Stopped", "badge-failed");
	case AXIS_MUSIC_FIX_PLAN_READY:
		return axis_web_browser_badge("Done", "badge-succeeded");
	default:
		return axis_web_browser_badge("Replaced", "badge-note");
	}
}

/* An error of the module as a page: 404 for what is not there. */
static HtmxResponse *
refused(
	HtmxRequest  *request,
	const GError *error
){
	if (error->domain != AXIS_MUSIC_ERROR)
		return axis_web_internal_error(request, error);
	return axis_web_error_respond(request, error->code == AXIS_MUSIC_ERROR_NOT_FOUND ? 404 : 409, "Not compared",
		error->message);
}

/* ── Tag plans ──────────────────────────────────────────────────── */

typedef struct
{
	guint                page;
	AxisDbResult        *plans;
	AxisMusicFixPlanNow  now[PLANS_PAGE];
	gint64               total;
	AxisDbResult        *folders;	/* the Music folders with songs */
	AxisDbResult        *runs;	/* the last ones; on the first page */
	AxisMusicFixKept     kept;	/* the originals without an end; there too */
	gboolean             read_only;
	GError              *error;
} ListWork;

static void
list_work_free(gpointer data)
{
	ListWork *work = data;

	g_clear_pointer(&work->plans, axis_db_result_free);
	g_clear_pointer(&work->folders, axis_db_result_free);
	g_clear_pointer(&work->runs, axis_db_result_free);
	axis_music_fix_kept_clear(&work->kept);
	g_clear_error(&work->error);
	g_free(work);
}

static void
list_run(
	AxisMusic *self,
	gpointer   data
){
	ListWork *work = data;
	g_autoptr(AxisDbResult) total = NULL;
	g_autofree gchar *offset = g_strdup_printf("%u", (work->page - 1) * PLANS_PAGE);
	const gchar *params[2] = { G_STRINGIFY(PLANS_PAGE), offset };
	guint i;

	work->read_only = axis_storage_is_read_only_mode(self->storage);
	/* (One that was replaced whole has no album left, and nothing to show.) */
	if (!axis_db_pool_exec(self->pool, "SELECT p.id, p.scope, p.label, p.made_by, extract(epoch FROM p.made_at)::bigint,"
	        " count(a.id), count(a.id) FILTER (WHERE a.state <> 'to_compare') FROM (SELECT * FROM music_tag_plan"
	        " WHERE state <> 'superseded' ORDER BY id DESC LIMIT $1::bigint OFFSET $2::bigint) p LEFT JOIN music_tag_album a"
	        " ON a.plan_id = p.id GROUP BY p.id, p.scope, p.label, p.made_by, p.made_at ORDER BY p.id DESC", 2, params,
	        &work->plans, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT count(*) FROM music_tag_plan WHERE state <> 'superseded'", 0, NULL, &total,
	        &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT r.id, r.name FROM library_root r WHERE r.media_type = 'music'"
	        " AND EXISTS (SELECT 1 FROM library_file l JOIN music_file f ON f.file_id = l.id WHERE l.root_id = r.id)"
	        " ORDER BY r.name, r.id", 0, NULL, &work->folders, &work->error) ||
	    (work->page <= 1 && (!axis_music_web_runs_load(self, &work->runs, &work->error) ||
	                         !axis_music_fix_kept_load(self, 0, &work->kept, &work->error))))
		return;
	work->total = int_at(total, 0, 0);
	for (i = 0; i < axis_db_result_get_n_rows(work->plans) && i < PLANS_PAGE; i++) {
		g_autofree gchar *why = NULL;

		if (!axis_music_fix_plan_look(self, int_at(work->plans, i, 0), &work->now[i], &why, &work->error))
			return;
	}
}

static gchar *
list_href(
	guint    page,
	gpointer data
){
	(void)data;
	return g_strdup_printf(TAGS_PAGE "?page=%u", page);
}

static HtmxNode *
start_card(
	HtmxRequest *request,
	ListWork    *work
){
	HtmxNode *card = axis_web_storage_card("Compare tags");
	const guint folders = axis_db_result_get_n_rows(work->folders);
	AxisWebActionRow *row;
	guint i;

	if (folders == 0) {
		ADD(card, axis_web_storage_text(NULL, "No album in Music has a song in your library, so there is nothing to "
			"compare yet."));
		return card;
	}
	ADD(card, axis_web_storage_text(NULL, "Axis reads the tags of an album's MP3 and FLAC files and lists what it would "
		"change to match MusicBrainz. To compare one album, open its page and select Compare tags in its Tags card."));
	row = axis_web_action_row_new(request);
	if (work->read_only)
		ADD(card, axis_music_web_tags_read_only());
	axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, COMPARE_PAGE, "Compare every album's tags");
	/* (The only folder has every album.) */
	for (i = 0; folders > 1 && i < folders; i++) {
		g_autofree gchar *href = g_strdup_printf(COMPARE_PAGE "?folder=%s", axis_db_result_get_text(work->folders, i, 0));
		g_autofree gchar *label = g_strdup_printf("Compare the tags in %s", axis_db_result_get_text(work->folders, i, 1));

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, href, label);
	}
	ADD(card, axis_web_action_row_end(row));
	return card;
}

static HtmxResponse *
list_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	static const AxisWebColumn columns[] = {
		{ "Comparison", AXIS_WEB_COL_NAME },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Albums compared", AXIS_WEB_COL_TEXT },
		{ "Asked for by", AXIS_WEB_COL_TEXT },
		{ "Started", AXIS_WEB_COL_DATE },
		{ NULL, 0 }
	};
	ListWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *table;
	HtmxNode *runs;
	HtmxNode *kept;
	HtmxTbody *body;
	guint i;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, heading(1, "Tag plans"));
	ADD(content, axis_web_page_intro("What Axis would change in the tags of the songs in your library, from "
		"comparisons that a person asked for. " AXIS_MUSIC_WEB_READS_ONLY));
	ADD(content, start_card(request, work));
	runs = axis_music_web_runs_card(work->runs);
	if (runs != NULL)
		ADD(content, runs);
	kept = axis_music_web_kept_card(&work->kept);
	if (kept != NULL)
		ADD(content, kept);
	ADD(content, heading(2, "Comparisons"));
	if (axis_db_result_get_n_rows(work->plans) == 0) {
		ADD(content, axis_web_storage_text("no-results", work->total == 0 ? "Nothing was compared yet." :
			"There is nothing on this page of the list."));
	} else {
		table = axis_web_table_new("music-tag-plans", columns);
		body = htmx_tbody_new();
		for (i = 0; i < axis_db_result_get_n_rows(work->plans); i++) {
			g_autofree gchar *href = g_strdup_printf(TAGS_PAGE "/plans/%s", axis_db_result_get_text(work->plans, i, 0));
			g_autofree gchar *label = covers(axis_db_result_get_text(work->plans, i, 1), axis_db_result_get_text(work->plans,
				i, 2));
			g_autofree gchar *all = axis_web_format_count((guint64)int_at(work->plans, i, 5));
			g_autofree gchar *done = axis_web_format_count((guint64)int_at(work->plans, i, 6));
			g_autofree gchar *far = g_strdup_printf("%s of %s", done, all);
			g_autofree gchar *when = axis_web_format_time(int_at(work->plans, i, 4) * G_USEC_PER_SEC, "");
			HtmxTr *row = htmx_tr_new();
			HtmxTd *cell = htmx_td_new();

			ADD(cell, axis_web_browser_link(href, label));
			ADD(row, cell);
			cell = htmx_td_new();
			ADD(cell, now_badge(work->now[i]));
			ADD(row, cell);
			ADD(row, htmx_td_new_with_text(far));
			ADD(row, htmx_td_new_with_text(axis_db_result_get_text(work->plans, i, 3)));
			ADD(row, htmx_td_new_with_text(when));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(content, table);
	}
	if (work->total > PLANS_PAGE) {
		HtmxNode *pager = axis_web_pager_new(work->page, (guint)MIN((work->total + PLANS_PAGE - 1) / PLANS_PAGE,
			(gint64)AXIS_WEB_LIST_PAGE_MAX), list_href, NULL);

		if (pager != NULL)
			ADD(content, pager);
	}
	return axis_web_page_respond(request, "Tag plans", HTMX_NODE(content));
}

static HtmxResponse *
handle_list(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ListWork *work = g_new0(ListWork, 1);

	(void)params;
	work->page = axis_web_list_page_asked(request);
	return axis_music_web_dispatch(user_data, request, list_run, list_done, work, list_work_free);
}

/* ── Starting a comparison ──────────────────────────────────────── */

static const struct
{
	const gchar *name;
	const gchar *query;	/* the question's address, for a scope that has one */
} scopes[] = {
	[AXIS_MUSIC_FIX_SCOPE_ALBUM] = { "album", NULL },
	[AXIS_MUSIC_FIX_SCOPE_ARTIST] = { "artist", COMPARE_PAGE "?artist=" },
	[AXIS_MUSIC_FIX_SCOPE_FOLDER] = { "folder", COMPARE_PAGE "?folder=" },
	[AXIS_MUSIC_FIX_SCOPE_ALL] = { "all", COMPARE_PAGE },
};

typedef struct
{
	AxisMusicFixScope    scope;
	gint64               id;
	gchar               *user;	/* who starts it; %NULL: it is only asked about */
	/* What came of it. */
	gint64               plan;
	AxisMusicFixAsked    asked;
	/* The question. */
	gchar               *label;
	gint64               albums;
	gint64               files;
	gboolean             read_only;
	AxisMusicFixRunning *running;	/* (nullable) a running one that has some of these albums */
	gint64               open;	/* the last plan of the same albums that was not done, with some left, or 0 */
	AxisMusicFixPlanNow  open_now;
	GError              *error;
} StartWork;

static void
start_work_free(gpointer data)
{
	StartWork *work = data;

	g_free(work->user);
	g_free(work->label);
	axis_music_fix_running_free(work->running);
	g_clear_error(&work->error);
	g_free(work);
}

static void
start_run(
	AxisMusic *self,
	gpointer   data
){
	StartWork *work = data;
	g_autoptr(AxisDbResult) row = NULL;
	g_autoptr(AxisDbResult) open = NULL;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	g_autofree gchar *why = NULL;
	const gchar *params[2] = { scopes[work->scope].name, id };

	if (work->user != NULL) {
		(void)axis_music_fix_plan_ask(self, work->scope, work->id, work->user, &work->plan, &work->asked, &work->error);
		return;
	}
	work->read_only = axis_storage_is_read_only_mode(self->storage);
	/* (The albums that axis_music_fix_plan() would list, and their songs.) */
	if (!axis_db_pool_exec(self->pool, "SELECT (SELECT CASE $1 WHEN 'artist' THEN (SELECT name FROM meta_music_artist"
	        " WHERE id = $2::bigint) WHEN 'folder' THEN (SELECT name FROM library_root WHERE id = $2::bigint"
	        " AND media_type = 'music') ELSE 'Every album' END), count(DISTINCT f.album_id), count(f.id) FROM music_file f"
	        " WHERE CASE $1 WHEN 'artist' THEN f.album_id IN (SELECT a.id FROM music_album a JOIN meta_music_credit c"
	        "  ON c.title_id = a.title_id WHERE c.artist_id = $2::bigint)"
	        " WHEN 'folder' THEN f.album_id IN (SELECT g.album_id FROM music_file g JOIN library_file l ON l.id = g.file_id"
	        "  WHERE l.root_id = $2::bigint) ELSE true END", 2, params, &row, &work->error) ||
	    !axis_music_fix_running(self, work->scope, work->id, &work->running, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT id FROM music_tag_plan WHERE state = 'comparing' AND scope = $1"
	        " AND ($1 = 'all' OR coalesce(artist_id, root_id) = $2::bigint) ORDER BY id DESC LIMIT 1", 2, params, &open,
	        &work->error))
		return;
	work->label = g_strdup(axis_db_result_get_text(row, 0, 0));
	work->albums = int_at(row, 0, 1);
	work->files = int_at(row, 0, 2);
	if (axis_db_result_get_n_rows(open) == 0)
		return;
	work->open = int_at(open, 0, 0);
	(void)axis_music_fix_plan_look(self, work->open, &work->open_now, &why, &work->error);
}

/* The question's address. */
static gchar *
question_href(
	AxisMusicFixScope scope,
	gint64            id
){
	return scope == AXIS_MUSIC_FIX_SCOPE_ALL ? g_strdup(scopes[scope].query) :
		g_strdup_printf("%s%" ID, scopes[scope].query, id);
}

static HtmxResponse *
started_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	StartWork *work = data;
	g_autofree gchar *location = NULL;

	(void)self;
	if (work->error != NULL)
		return refused(request, work->error);
	if (work->asked == AXIS_MUSIC_FIX_ASKED_STARTED)
		axis_web_storage_audit(request, "comparison of tags %" ID " started (%s %" ID ")", work->plan,
			scopes[work->scope].name, work->id);
	/* Another comparison has them: the album's plan says so in its card, and
	 * the question in place of its button. */
	if (work->asked == AXIS_MUSIC_FIX_ASKED_HELD && work->scope == AXIS_MUSIC_FIX_SCOPE_ALBUM) {
		location = g_strdup_printf(TAGS_PAGE "/albums/%" ID, work->id);
		return axis_web_place_redirect(request, location, "held", NULL);
	}
	if (work->asked == AXIS_MUSIC_FIX_ASKED_HELD) {
		location = question_href(work->scope, work->id);
		return axis_web_place_redirect(request, location, NULL, NULL);
	}
	location = g_strdup_printf(TAGS_PAGE "/plans/%" ID, work->plan);
	return axis_web_place_redirect(request, location, work->asked == AXIS_MUSIC_FIX_ASKED_STARTED ? "started" : "running",
		NULL);
}

static HtmxResponse *
ask_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	StartWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *question = NULL;
	g_autofree gchar *files = axis_music_web_tags_counted(work->files, "file", "files");
	g_autofree gchar *albums = axis_music_web_tags_counted(work->albums, "album", "albums");
	g_autofree gchar *reads = NULL;
	g_autofree gchar *back = NULL;
	AxisWebActionRow *row;
	HtmxNode *card;
	HtmxNode *form;

	(void)self;
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->label == NULL)
		return axis_web_error_respond(request, 404, "Not found", work->scope == AXIS_MUSIC_FIX_SCOPE_ARTIST ?
			"There is no such artist." : "There is no such library folder.");
	if (work->albums == 0)
		return axis_web_error_respond(request, 409, "Nothing to compare", "No album there has a song on disk, so there "
			"is nothing to compare.");
	back = work->scope == AXIS_MUSIC_FIX_SCOPE_ARTIST ? g_strdup_printf("/music/artists/%" ID, work->id) :
		g_strdup(TAGS_PAGE);
	question = work->scope == AXIS_MUSIC_FIX_SCOPE_ALL ? g_strdup("Compare every album's tags?") :
		work->scope == AXIS_MUSIC_FIX_SCOPE_ARTIST ? g_strdup_printf("Compare the tags of the albums of %s?",
		work->label) : g_strdup_printf("Compare the tags in the library folder %s?", work->label);
	ADD(content, heading(1, question));
	row = axis_web_action_row_new(request);
	if (work->running != NULL) {
		g_autofree gchar *href = g_strdup_printf(TAGS_PAGE "/plans/%" ID, work->running->plan);
		g_autofree gchar *far = axis_music_web_tags_running(work->running);
		g_autofree gchar *said = g_strdup_printf(work->running->same ? "These albums are being compared now: %s. Another "
			"comparison would begin again from the first album." : "A running comparison has at least one of these "
			"albums: %s. To start this one, open that comparison and stop it first, or wait until it ends.", far);

		ADD(content, axis_web_storage_text("notice", said));
		axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, href, "Open the comparison");
		ADD(content, axis_web_action_row_end(row));
		return axis_web_page_respond(request, question, HTMX_NODE(content));
	}
	card = axis_web_storage_card("What happens");
	reads = g_strdup_printf("Axis reads the tags of %s in %s, one album after another, and lists what it would change. "
		"It only reads: no file is written, moved or renamed.", files, albums);
	ADD(card, axis_web_storage_text(NULL, reads));
	ADD(card, axis_web_storage_text(NULL, "It gives way to other work, so a large collection takes hours. It rests after "
		"each file, and before each album it waits, for up to a minute, while an import, a conversion, a scan or the "
		"recognition of music runs."));
	ADD(card, axis_web_storage_text(NULL, "To stop it, open it from Tag plans and select Stop comparing. The albums "
		"compared until then stay compared, and you can go on with the others later."));
	if (work->read_only)
		ADD(card, axis_music_web_tags_read_only());
	ADD(content, card);
	if (work->open > 0) {
		g_autofree gchar *href = g_strdup_printf(TAGS_PAGE "/plans/%" ID, work->open);
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "notice");
		ADD(line, axis_music_web_tags_words(work->open_now == AXIS_MUSIC_FIX_PLAN_COMPARING ? "An earlier comparison of these "
			"albums is being stopped. To go on with what is left of it once it has stopped, " : "An earlier comparison of these "
			"albums ended before it was done. To compare only what is left of it, "));
		ADD(line, axis_web_browser_link(href, "open that comparison"));
		ADD(line, axis_music_web_tags_words(". A new one begins from the first album."));
		ADD(content, line);
	}
	form = axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, COMPARE_PAGE, work->scope == AXIS_MUSIC_FIX_SCOPE_ALL ?
		"Compare every album's tags" : "Compare these albums' tags");
	axis_music_web_tags_scope(form, scopes[work->scope].name, work->id);
	ADD(form, axis_web_auth_hidden("confirm", "yes"));
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, back, "Leave them");
	ADD(content, axis_web_action_row_end(row));
	return axis_web_page_respond(request, question, HTMX_NODE(content));
}

static HtmxResponse *
handle_ask(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *artist = htmx_request_get_query_param(request, "artist");
	const gchar *folder = htmx_request_get_query_param(request, "folder");
	StartWork *work;

	(void)params;
	if ((artist != NULL || folder != NULL) && number_of(artist != NULL ? artist : folder) == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(StartWork, 1);
	work->scope = artist != NULL ? AXIS_MUSIC_FIX_SCOPE_ARTIST : folder != NULL ? AXIS_MUSIC_FIX_SCOPE_FOLDER :
		AXIS_MUSIC_FIX_SCOPE_ALL;
	work->id = number_of(artist != NULL ? artist : folder);
	return axis_music_web_dispatch(user_data, request, start_run, ask_done, work, start_work_free);
}

static HtmxResponse *
handle_start(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *scope = htmx_request_get_form_value(request, "scope");
	const gchar *user = axis_web_request_get_username(request);
	const gint64 id = number_of(htmx_request_get_form_value(request, "id"));
	StartWork *work;
	guint i;

	(void)params;
	for (i = 0; i < G_N_ELEMENTS(scopes) && g_strcmp0(scope, scopes[i].name) != 0; i++)
		;
	if (i == G_N_ELEMENTS(scopes) || (id == 0 && i != AXIS_MUSIC_FIX_SCOPE_ALL))
		return axis_web_error_respond(request, 400, "Not compared", "Open Tag plans, and choose there what to compare.");
	/* Several albums only from the question that says what it means. */
	if (scopes[i].query != NULL && !axis_web_storage_form_yes(request, "confirm")) {
		g_autofree gchar *ask = question_href((AxisMusicFixScope)i, id);

		return axis_web_place_redirect(request, ask, NULL, NULL);
	}
	work = g_new0(StartWork, 1);
	work->scope = (AxisMusicFixScope)i;
	work->id = id;
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	return axis_music_web_dispatch(user_data, request, start_run, started_done, work, start_work_free);
}

/* ── A comparison ───────────────────────────────────────────────── */

static const AxisMusicWebShow shows[] = {
	{ "all", "All" },
	{ "changes", "Would change" },
	{ "same", "Nothing to change" },
	{ "left", "Left out" },
	{ "failed", "Could not be read" },
	{ "waiting", "Not compared yet" }
};

/* The same, of music_tag_album a and its files' counts n. */
static const gchar *const show_sql[] = { "true", "a.state = 'planned' AND NOT m.tags_skipped AND n.changes > 0",
	"a.state = 'planned' AND NOT m.tags_skipped AND n.changes = 0", "(a.state IN ('left', 'skipped') OR (a.state ="
	" 'planned' AND m.tags_skipped))", "a.state = 'failed'", "a.state = 'to_compare'" };

/* What is asked for: the page, or a part of it that a running comparison's
 * page asks for again. */
typedef enum { PART_ALL, PART_STATUS, PART_FOUND } PlanPart;

typedef struct
{
	gint64               id;
	PlanPart             part;
	guint                show;
	guint                page;
	AxisMusicFixPlanNow  now;
	gchar               *why;
	AxisMusicFixRunning *held;	/* (nullable) a running one that has albums that are left here */
	AxisDbResult        *plan;	/* no row: there is no such plan */
	AxisDbResult        *job;	/* the one that runs, or the next */
	AxisDbResult        *files;
	AxisDbResult        *groups;
	AxisDbResult        *left;	/* files by reason */
	AxisDbResult        *out;	/* albums by reason */
	AxisDbResult        *albums;
	AxisMusicWebBatch   *batch;	/* (nullable) what a run would write */
	AxisMusicWebWrite   *write;	/* (nullable) with batch: the plan's last run */
	GError              *error;
} PlanWork;

/* Of PlanWork.files.  (An album that a person skips is in none of the
 * numbers.) */
enum { N_FILES, N_CHANGES, N_MATCHES, N_LEFT, N_ID3V1, N_APEV2, N_APEV2_FIELDS, N_V24 };

/* The columns of PlanWork.plan. */
enum { P_SCOPE, P_LABEL, P_BY, P_MADE, P_COMPARED, P_ALBUM, P_ALL, P_TO_COMPARE, P_PLANNED, P_LEFT, P_FAILED, P_LATER,
	P_UNDOES };

static void
plan_work_free(gpointer data)
{
	PlanWork *work = data;

	g_free(work->why);
	axis_music_fix_running_free(work->held);
	g_clear_pointer(&work->plan, axis_db_result_free);
	g_clear_pointer(&work->job, axis_db_result_free);
	g_clear_pointer(&work->files, axis_db_result_free);
	g_clear_pointer(&work->groups, axis_db_result_free);
	g_clear_pointer(&work->left, axis_db_result_free);
	g_clear_pointer(&work->out, axis_db_result_free);
	g_clear_pointer(&work->albums, axis_db_result_free);
	g_clear_pointer(&work->batch, axis_music_web_batch_free);
	g_clear_pointer(&work->write, axis_music_web_write_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
plan_run(
	AxisMusic *self,
	gpointer   data
){
	PlanWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	g_autofree gchar *offset = g_strdup_printf("%u", (work->page - 1) * ALBUMS_PAGE);
	g_autofree gchar *list = NULL;
	g_autofree gchar *every = axis_music_fix_tags_keep_array(self);
	const gchar *params[4] = { id, every, G_STRINGIFY(ALBUMS_PAGE), offset };

	if (!axis_music_fix_plan_look(self, work->id, &work->now, &work->why, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT p.scope, p.label, p.made_by, extract(epoch FROM p.made_at)::bigint,"
	        " extract(epoch FROM p.compared_at)::bigint, p.album_id, count(a.id), count(*) FILTER (WHERE a.state ="
	        " 'to_compare'), count(*) FILTER (WHERE a.state = 'planned'), count(*) FILTER (WHERE a.state IN ('left',"
	        " 'skipped')), count(*) FILTER (WHERE a.state = 'failed'), count(*) FILTER (WHERE a.state = 'to_compare'"
	        " AND a.tries > 0), p.undoes FROM music_tag_plan p LEFT JOIN music_tag_album a ON a.plan_id = p.id"
	        " WHERE p.id = $1::bigint GROUP BY p.id", 1, params, &work->plan, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT state::text, cancel_requested::integer, progress_message,"
	        " (run_at > now())::integer, extract(epoch FROM run_at)::bigint FROM job"
	        " WHERE kind = '" AXIS_MUSIC_FIX_COMPARE_KIND "' AND state IN ('queued', 'running') AND payload->>'plan' = $1"
	        " ORDER BY state = 'running' DESC, id LIMIT 1", 1, params, &work->job, &work->error))
		return;
	if (work->part == PART_STATUS || axis_db_result_get_n_rows(work->plan) == 0)
		return;
	if ((work->now == AXIS_MUSIC_FIX_PLAN_CANCELLED || work->now == AXIS_MUSIC_FIX_PLAN_STOPPED) &&
	    !axis_music_fix_plan_held(self, work->id, &work->held, &work->error))
		return;
	if (!axis_db_pool_exec(self->pool, "SELECT count(*), count(*) FILTER (WHERE f.verdict = 'changes'),"
	        " count(*) FILTER (WHERE f.verdict = 'matches'), count(*) FILTER (WHERE f.verdict = 'left'),"
	        " count(*) FILTER (WHERE f.id3v1), count(*) FILTER (WHERE f.apev2), count(*) FILTER (WHERE f.apev2_keys <>"
	        " '{}'), count(*) FILTER (WHERE f.id3_version = '2.4')"
	        " FROM music_tag_album a JOIN music_album m ON m.id = a.album_id JOIN music_tag_file f ON f.tag_album_id = a.id"
	        " WHERE a.plan_id = $1::bigint AND NOT m.tags_skipped", 1, params, &work->files, &work->error) ||
	    /* (Each file once for a group and an action: first by file, which the
	     * index of a file's changes gives in order.) */
	    !axis_db_pool_exec(self->pool, "SELECT x.field_group, count(*) FILTER (WHERE x.added), count(*) FILTER (WHERE"
	        " x.changed), count(*) FILTER (WHERE x.style), count(*) FILTER (WHERE x.removed) FROM (SELECT c.tag_file_id,"
	        " c.field_group, bool_or(c.action = 'added') AS added, bool_or(c.action = 'changed') AS changed,"
	        " bool_or(c.action = 'style') AS style, bool_or(c.action = 'removed') AS removed FROM music_tag_album a"
	        " JOIN music_album m ON m.id = a.album_id"
	        " JOIN music_tag_file f ON f.tag_album_id = a.id JOIN music_tag_change c ON c.tag_file_id = f.id"
	        " WHERE a.plan_id = $1::bigint AND NOT m.tags_skipped AND f.verdict = 'changes' AND c.action IN ('added', 'changed', 'style', 'removed')"
	        " GROUP BY c.tag_file_id, c.field_group) x GROUP BY x.field_group", 1, params, &work->groups, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT f.reason, count(*) FROM music_tag_album a JOIN music_album m"
	        " ON m.id = a.album_id JOIN music_tag_file f ON f.tag_album_id = a.id WHERE a.plan_id = $1::bigint"
	        " AND NOT m.tags_skipped AND f.verdict = 'left' GROUP BY f.reason"
	        " ORDER BY count(*) DESC, f.reason", 1, params, &work->left, &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT x.code, count(*) FROM (SELECT CASE"
	        " WHEN a.state IN ('to_compare', 'failed') THEN NULL WHEN m.tags_skipped THEN 'skipped'"
	        " WHEN a.state = 'skipped' THEN 'was_skipped' WHEN a.state = 'left' THEN a.reason"
	        " WHEN NOT " AXIS_MUSIC_WEB_TAGS_CHANGES_SQL " THEN NULL"
	        " WHEN a.state <> 'planned' THEN NULL"
	        " WHEN " AXIS_MUSIC_WEB_TAGS_BEFORE_SQL " THEN 'compared_before'"
	        " WHEN NOT " AXIS_MUSIC_WEB_TAGS_KEEP_SQL("$2") " THEN 'keep_changed'"
	        " WHEN " AXIS_MUSIC_WEB_TAGS_LEFT_SQL " THEN 'file_left'"
	        " WHEN " AXIS_MUSIC_WEB_TAGS_UNSURE_SQL " THEN 'track_not_sure' END AS code FROM music_tag_album a"
	        " JOIN music_album m ON m.id = a.album_id"
	        " WHERE a.plan_id = $1::bigint) x WHERE x.code IS NOT NULL GROUP BY x.code ORDER BY 2 DESC, 1", 2, params,
	        &work->out, &work->error))
		return;
	if (work->part == PART_FOUND)
		return;
	/* (While it is compared, its numbers change; and an album by itself has
	 * its choices on its own plan.) */
	if (work->now != AXIS_MUSIC_FIX_PLAN_COMPARING && int_at(work->plan, 0, P_ALBUM) == 0) {
		if (!axis_music_web_batch_load(self, work->batch, &work->error) ||
		    !axis_music_web_write_load(self, work->id, 0, 0, &work->write, &work->error))
			return;
	} else {
		g_clear_pointer(&work->batch, axis_music_web_batch_free);
	}
	list = g_strdup_printf("SELECT a.album_id, a.state, a.reason, a.error, extract(epoch FROM a.try_at)::bigint, a.tries,"
		" t.title, cr.credit, n.files, n.changes, n.left_alone, (a.certain_by IS NULL)::integer, count(*) OVER (),"
		" m.tags_skipped::integer, (NOT " AXIS_MUSIC_WEB_TAGS_KEEP_SQL("$2") ")::integer"
		" FROM music_tag_album a JOIN music_album m ON m.id = a.album_id JOIN meta_title t ON t.id = m.title_id"
		" LEFT JOIN LATERAL " AXIS_MUSIC_CREDIT_SQL("title_id = t.id") " cr ON true"
		" LEFT JOIN LATERAL (SELECT count(*) AS files, count(*) FILTER (WHERE f.verdict = 'changes') AS changes,"
		" count(*) FILTER (WHERE f.verdict = 'left') AS left_alone FROM music_tag_file f WHERE f.tag_album_id = a.id) n"
		" ON true WHERE a.plan_id = $1::bigint AND %s ORDER BY a.place LIMIT $3::bigint OFFSET $4::bigint",
		show_sql[work->show]);
	(void)axis_db_pool_exec(self->pool, list, 4, params, &work->albums, &work->error);
}

static gboolean
is_stopping(const PlanWork *work)
{
	return work->now == AXIS_MUSIC_FIX_PLAN_COMPARING && axis_db_result_get_n_rows(work->job) > 0 &&
		int_at(work->job, 0, 1) != 0;
}

/* It goes on, and was not told to stop. */
static gboolean
goes_on(const PlanWork *work)
{
	return work->now == AXIS_MUSIC_FIX_PLAN_COMPARING && !is_stopping(work);
}

/* Go on comparing is offered. */
static gboolean
can_go_on(const PlanWork *work)
{
	return (work->now == AXIS_MUSIC_FIX_PLAN_CANCELLED || work->now == AXIS_MUSIC_FIX_PLAN_STOPPED) &&
		work->held == NULL;
}

/* How far it is, and what it does now: asked for again every 3 seconds while
 * it goes on (no script of the page's own). */
static HtmxNode *
status_block(PlanWork *work)
{
	HtmxDiv *block = htmx_div_new();
	HtmxP *line = htmx_p_new();
	const gint64 all = int_at(work->plan, 0, P_ALL);
	const gint64 left = int_at(work->plan, 0, P_TO_COMPARE);
	const gint64 later = int_at(work->plan, 0, P_LATER);
	const gint64 failed = int_at(work->plan, 0, P_FAILED);
	g_autofree gchar *done = axis_web_format_count((guint64)(all - left));
	g_autofree gchar *albums = axis_music_web_tags_counted(all, "album", "albums");
	g_autofree gchar *far = NULL;

	htmx_element_set_id(HTMX_ELEMENT(block), "plan-status");
	htmx_element_add_class(HTMX_ELEMENT(line), "state-line");
	ADD(line, now_badge(work->now));
	if (work->now == AXIS_MUSIC_FIX_PLAN_SUPERSEDED) {
		ADD(block, line);
		ADD(block, axis_web_storage_text(NULL, "Newer comparisons took each of its albums, or they were removed from "
			"Axis. Open an album's page for its last comparison."));
		return HTMX_NODE(block);
	}
	if (work->now == AXIS_MUSIC_FIX_PLAN_READY) {
		g_autofree gchar *when = axis_web_format_time(int_at(work->plan, 0, P_COMPARED) * G_USEC_PER_SEC, "");

		/* (Its albums that were compared again since are not in the number.) */
		far = g_strdup_printf("Ended at %s, with %s.%s", when, albums, int_at(work->plan, 0, P_ALBUM) > 0 ? "" :
			" An album that a newer comparison compared is in that one, and not counted here.");
	} else {
		far = g_strdup_printf("%s of %s done.", done, albums);
	}
	ADD(line, axis_music_web_tags_words(far));
	ADD(block, line);
	if (work->now == AXIS_MUSIC_FIX_PLAN_COMPARING) {
		g_autofree gchar *href = g_strdup_printf(TAGS_PAGE "/plans/%" ID "/status", work->id);
		const gboolean job = axis_db_result_get_n_rows(work->job) > 0;
		const gchar *said = job ? axis_db_result_get_text(work->job, 0, 2) : NULL;

		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", href);
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", "every 3s");
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
		if (is_stopping(work)) {
			ADD(block, axis_web_storage_text(NULL, "It is stopping, after the file in hand. This can take a minute."));
		} else if (job && g_strcmp0(axis_db_result_get_text(work->job, 0, 0), "queued") == 0) {
			if (int_at(work->job, 0, 3) != 0) {
				g_autofree gchar *when = axis_web_format_time(int_at(work->job, 0, 4) * G_USEC_PER_SEC, "");
				g_autofree gchar *text = g_strdup_printf("It goes on at %s.", when);

				ADD(block, axis_web_storage_text(NULL, text));
			} else {
				ADD(block, axis_web_storage_text(NULL, "It waits for its turn: Axis makes one comparison at a time, and "
					"the shorter one first."));
			}
		} else if (said != NULL && said[0] != '\0') {
			ADD(block, axis_web_storage_text("help", said));
		}
	} else if (work->why != NULL) {
		ADD(block, axis_web_storage_text(NULL, work->why));
		ADD(block, axis_web_storage_text(NULL, can_go_on(work) ? "What was compared stays, and nothing goes on by itself. "
			"Go on comparing reads only the albums that are left." : "What was compared stays, and nothing goes on by itself."));
	}
	if (later > 0) {
		g_autofree gchar *some = goes_on(work) ? axis_music_web_tags_counted(later, "album could not be read and is tried "
			"again later.", "albums could not be read and are tried again later.") : axis_music_web_tags_counted(later,
			"album could not be read yet.", "albums could not be read yet.");
		g_autofree gchar *said = g_strconcat(some, !can_go_on(work) ? "" : later == 1 ? " Go on comparing tries it again." :
			" Go on comparing tries them again.", NULL);

		ADD(block, axis_web_storage_text(NULL, said));
	}
	if (failed > 0) {
		g_autofree gchar *some = axis_music_web_tags_counted(failed, "album could not be read after 5 tries.",
			"albums could not be read after 5 tries.");

		ADD(block, axis_web_storage_text("notice notice-warning", some));
	}
	return HTMX_NODE(block);
}

static HtmxNode *
state_card(
	HtmxRequest *request,
	PlanWork    *work
){
	HtmxNode *card = axis_web_storage_card("Progress");
	AxisWebActionRow *row = axis_web_action_row_new(request);
	g_autofree gchar *stop = g_strdup_printf(TAGS_PAGE "/plans/%" ID "/stop", work->id);
	g_autofree gchar *go_on = g_strdup_printf(TAGS_PAGE "/plans/%" ID "/go-on", work->id);
	g_autofree gchar *when = axis_web_format_time(int_at(work->plan, 0, P_MADE) * G_USEC_PER_SEC, "");
	g_autofree gchar *asked = g_strdup_printf("Asked for by %s at %s.", axis_db_result_get_text(work->plan, 0, P_BY), when);

	htmx_element_set_id(HTMX_ELEMENT(card), "progress");
	ADD(card, status_block(work));
	ADD(card, axis_web_storage_text("help", asked));
	if (goes_on(work)) {
		(void)axis_web_action_row_post(row, AXIS_WEB_ACTION_PLAIN, stop, "Stop comparing");
	} else if (can_go_on(work)) {
		(void)axis_web_action_row_post(row, AXIS_WEB_ACTION_MAIN, go_on, "Go on comparing");
	} else if (work->held != NULL) {
		g_autofree gchar *other = g_strdup_printf(TAGS_PAGE "/plans/%" ID, work->held->plan);
		g_autofree gchar *running = axis_music_web_tags_running(work->held);
		g_autofree gchar *said = g_strdup_printf("A running comparison has at least one of the albums that are left "
			"here: %s. To go on with this one, open that comparison and stop it first, or wait until it ends.", running);

		ADD(card, axis_web_storage_text("notice", said));
		axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, other, "Open the comparison");
	} else if (work->now == AXIS_MUSIC_FIX_PLAN_READY && int_at(work->plan, 0, P_ALBUM) > 0 &&
	           int_at(work->plan, 0, P_PLANNED) > 0) {
		g_autofree gchar *album = g_strdup_printf(TAGS_PAGE "/albums/%" ID, int_at(work->plan, 0, P_ALBUM));

		axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, album, "Open the album's plan");
	}
	if (axis_web_action_row_is_empty(row))
		axis_web_action_row_free(row);
	else
		ADD(card, axis_web_action_row_end(row));
	return card;
}

static HtmxNode *
number_cell(gint64 n)
{
	g_autofree gchar *text = axis_web_format_count((guint64)n);

	return HTMX_NODE(htmx_td_new_with_text(text));
}

/* What a write would change, by group of fields. */
static HtmxNode *
changes_card(PlanWork *work)
{
	static const AxisWebColumn columns[] = {
		{ "Field", AXIS_WEB_COL_NAME },
		{ "Added", AXIS_WEB_COL_COUNT },
		{ "Changed", AXIS_WEB_COL_COUNT },
		{ "In style only", AXIS_WEB_COL_COUNT },
		{ "Removed", AXIS_WEB_COL_COUNT },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_storage_card("What Axis would change");
	const gint64 files = int_at(work->files, 0, N_FILES);
	g_autofree gchar *all = axis_music_web_tags_counted(files, "file was compared", "files were compared");
	g_autofree gchar *would = axis_web_format_count((guint64)int_at(work->files, 0, N_CHANGES));
	g_autofree gchar *match = axis_web_format_count((guint64)int_at(work->files, 0, N_MATCHES));
	g_autofree gchar *left = axis_web_format_count((guint64)int_at(work->files, 0, N_LEFT));
	g_autofree gchar *text = g_strdup_printf("%s. Axis would change the tags of %s, %s already %s, and %s would be left as "
		"%s.", all, would, match, int_at(work->files, 0, N_MATCHES) == 1 ? "matches" : "match", left,
		int_at(work->files, 0, N_LEFT) == 1 ? "it is" : "they are");
	HtmxNode *table;
	HtmxTbody *body;
	guint g;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "changes");
	if (files == 0) {
		ADD(card, axis_web_storage_text(NULL, "No file was compared yet."));
		return card;
	}
	ADD(card, axis_web_storage_text(NULL, text));
	axis_music_web_tags_old(card, int_at(work->files, 0, N_ID3V1), int_at(work->files, 0, N_APEV2),
		int_at(work->files, 0, N_APEV2_FIELDS), int_at(work->files, 0, N_V24));
	if (axis_db_result_get_n_rows(work->groups) == 0)
		return card;
	table = axis_web_table_new("music-tag-groups", columns);
	body = htmx_tbody_new();
	for (g = 0; g < AXIS_MUSIC_FIX_N_GROUPS; g++) {
		for (i = 0; i < axis_db_result_get_n_rows(work->groups); i++) {
			HtmxTr *row;
			guint c;

			if (g_strcmp0(axis_db_result_get_text(work->groups, i, 0), axis_music_fix_group_name(g)) != 0)
				continue;
			row = htmx_tr_new();
			ADD(row, htmx_td_new_with_text(axis_music_fix_group_label(g)));
			for (c = 1; c <= 4; c++)
				ADD(row, number_cell(int_at(work->groups, i, c)));
			ADD(body, row);
		}
	}
	ADD(table, body);
	ADD(card, table);
	ADD(card, axis_web_storage_text("help", "Each number counts files. In style only means that the letters are the same "
		"but for capitals, spaces, or the form of an apostrophe or a dash. The release is its MusicBrainz ids, label, "
		"barcode and other facts."));
	return card;
}

/* What is left as it is, and what is left out: each reason with its count. */
static HtmxNode *
left_card(PlanWork *work)
{
	HtmxNode *card = axis_web_storage_card("Left as it is");
	const guint files = axis_db_result_get_n_rows(work->left);
	const guint albums = axis_db_result_get_n_rows(work->out);
	HtmxUl *list;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "left");
	if (files == 0 && albums == 0) {
		ADD(card, axis_web_storage_text(NULL, "Nothing so far."));
		return card;
	}
	if (albums > 0) {
		ADD(card, axis_web_storage_text(NULL, "Albums that a run would not write, and why:"));
		list = htmx_ul_new();
		for (i = 0; i < albums; i++) {
			const gchar *code = axis_db_result_get_text(work->out, i, 0);
			const gchar *words = axis_music_fix_album_reason_words(code);
			g_autofree gchar *count = axis_music_web_tags_counted(int_at(work->out, i, 1), "album", "albums");
			g_autofree gchar *text = g_strdup_printf("%s (%s)", words != NULL ? words : "For another reason.", count);

			ADD(list, htmx_li_new_with_text(text));
		}
		ADD(card, list);
	}
	if (files > 0) {
		ADD(card, axis_web_storage_text(NULL, "Why Axis leaves a file as it is, and how many files. Axis does not touch "
			"such a file, and you need to do nothing about it:"));
		list = htmx_ul_new();
		for (i = 0; i < files; i++) {
			const gchar *code = axis_db_result_get_text(work->left, i, 0);
			const gchar *words = axis_music_fix_file_reason_words(code);
			g_autofree gchar *href = g_strdup_printf(TAGS_PAGE "/plans/%" ID "/left?reason=%s", work->id, code);
			g_autofree gchar *count = axis_music_web_tags_counted(int_at(work->left, i, 1), "file", "files");
			g_autofree gchar *text = g_strdup_printf("%s: ", words != NULL ? words : "For another reason");
			HtmxLi *item = htmx_li_new();

			ADD(item, axis_music_web_tags_words(text));
			ADD(item, axis_web_browser_link(href, count));
			ADD(list, item);
		}
		ADD(card, list);
	}
	return card;
}

/* What the comparison found, in numbers.  To count a whole collection takes
 * many times as long as to say how far it is: a page that is open while
 * it goes on asks for this once a minute, and says when it was counted. */
static HtmxNode *
found_block(PlanWork *work)
{
	HtmxDiv *block = htmx_div_new();

	htmx_element_set_id(HTMX_ELEMENT(block), "plan-found");
	if (work->now == AXIS_MUSIC_FIX_PLAN_COMPARING) {
		g_autofree gchar *href = g_strdup_printf(TAGS_PAGE "/plans/%" ID "/found", work->id);
		g_autofree gchar *when = axis_web_format_time(g_get_real_time(), "");
		g_autofree gchar *said = g_strdup_printf("Counted at %s, and again every minute while the comparison goes on.", when);

		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", href);
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", "every 60s");
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
		ADD(block, axis_web_storage_text("help", said));
	}
	ADD(block, changes_card(work));
	ADD(block, left_card(work));
	return HTMX_NODE(block);
}

/* What came of one album, in words. */
static gchar *
album_found(
	const PlanWork *work,
	AxisDbResult   *albums,
	guint           i
){
	const gchar *state = axis_db_result_get_text(albums, i, 1);
	const gchar *problem = axis_db_result_get_text(albums, i, 3);
	const gint64 files = int_at(albums, i, 8);
	const gint64 changes = int_at(albums, i, 9);
	const gint64 left = int_at(albums, i, 10);

	if (g_strcmp0(state, "to_compare") == 0) {
		g_autofree gchar *when = NULL;

		if (problem == NULL)
			return g_strdup("Not compared yet.");
		if (!goes_on(work))
			return g_strdup_printf("Could not be read: %s Tried %" ID " of 5 times.", problem, int_at(albums, i, 5));
		when = axis_web_format_time(int_at(albums, i, 4) * G_USEC_PER_SEC, "now");
		return g_strdup_printf("Could not be read: %s Tried %" ID " of 5 times; the next try is at %s.", problem,
			int_at(albums, i, 5), when);
	}
	if (g_strcmp0(state, "failed") == 0)
		return g_strdup_printf("Could not be read after 5 tries: %s", problem != NULL ? problem : "Axis does not know why.");
	if (g_strcmp0(state, "skipped") == 0 || int_at(albums, i, 13) != 0)
		return g_strdup_printf("Left out: %s", axis_music_fix_album_reason_words(int_at(albums, i, 13) != 0 ? "skipped" :
			"was_skipped"));
	if (g_strcmp0(state, "left") == 0) {
		const gchar *words = axis_music_fix_album_reason_words(axis_db_result_get_text(albums, i, 2));

		return g_strdup_printf("Left out: %s", words != NULL ? words : "For another reason.");
	}
	{
		GString *out = g_string_new(NULL);
		g_autofree gchar *all = axis_music_web_tags_counted(files, "file", "files");

		if (changes > 0)
			g_string_append_printf(out, "Would change %" ID " of %s.", changes, all);
		else
			g_string_append(out, "Nothing to change.");
		if (left > 0)
			g_string_append_printf(out, " %" ID " left as %s%s.", left, left == 1 ? "it is" : "they are",
				changes > 0 ? ", so a run would not write this album" : "");
		if (changes > 0 && int_at(albums, i, 14) != 0)
			g_string_append(out, " What a person keeps in it changed since it was compared, so a run would not write this "
				"album.");
		if (int_at(albums, i, 11) != 0)
			g_string_append(out, " Axis is not sure which edition it is.");
		return g_string_free(out, FALSE);
	}
}

static gchar *
plan_href(
	guint    page,
	gpointer data
){
	const PlanWork *work = data;
	g_autofree gchar *ticks = axis_music_web_batch_query(work->batch);

	return g_strdup_printf(TAGS_PAGE "/plans/%" ID "?show=%s%s&page=%u", work->id, shows[work->show].word, ticks, page);
}

static void
add_albums(
	HtmxDiv  *content,
	PlanWork *work
){
	static const AxisWebColumn columns[] = {
		{ "Album", AXIS_WEB_COL_NAME },
		{ "What Axis found", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	g_autofree gchar *path = g_strdup_printf(TAGS_PAGE "/plans/%" ID, work->id);
	g_autofree gchar *ticks = axis_music_web_batch_query(work->batch);
	const guint n = axis_db_result_get_n_rows(work->albums);
	const gint64 total = n > 0 ? int_at(work->albums, 0, 12) : 0;
	HtmxNode *title = heading(2, "Albums");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(title), "albums");
	ADD(content, title);
	ADD(content, axis_music_web_tags_shows(path, "Albums by what Axis found", shows, G_N_ELEMENTS(shows),
		shows[work->show].word, ticks));
	if (work->now == AXIS_MUSIC_FIX_PLAN_COMPARING)
		ADD(content, axis_web_storage_text("help", "This list is as it was when you opened the page. Load the page again for "
			"a newer one."));
	if (n == 0) {
		ADD(content, axis_web_storage_text("no-results", "No album here."));
		return;
	}
	table = axis_web_table_new("music-tag-albums", columns);
	body = htmx_tbody_new();
	for (i = 0; i < n; i++) {
		const gchar *id = axis_db_result_get_text(work->albums, i, 0);
		const gchar *state = axis_db_result_get_text(work->albums, i, 1);
		const gboolean compared = g_strcmp0(state, "to_compare") != 0 && g_strcmp0(state, "failed") != 0;
		const gchar *credit = axis_db_result_get_text(work->albums, i, 7);
		g_autofree gchar *href = g_strdup_printf(compared ? TAGS_PAGE "/albums/%s" : "/music/albums/%s#tags", id);
		g_autofree gchar *label = credit != NULL ? g_strdup_printf("%s by %s", axis_db_result_get_text(work->albums, i, 6),
			credit) : g_strdup(axis_db_result_get_text(work->albums, i, 6));
		g_autofree gchar *found = album_found(work, work->albums, i);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *cell = htmx_td_new();

		ADD(cell, axis_web_browser_link(href, label));
		ADD(row, cell);
		ADD(row, htmx_td_new_with_text(found));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(content, table);
	if (total > ALBUMS_PAGE) {
		HtmxNode *pager = axis_web_pager_new(work->page, (guint)MIN((total + ALBUMS_PAGE - 1) / ALBUMS_PAGE,
			(gint64)AXIS_WEB_LIST_PAGE_MAX), plan_href, work);

		if (pager != NULL)
			ADD(content, pager);
	}
}

/* What a press did.  The page is loaded again at the same address when the
 * comparison ends: what is said of a running one is then left out, and
 * what is said of one that does not, when it goes on. */
static HtmxNode *
plan_notice(
	HtmxRequest    *request,
	const PlanWork *work
){
	const gchar *done = htmx_request_get_query_param(request, "done");
	const gchar *text = NULL;

	if (g_strcmp0(done, "nothing-left") == 0)
		text = "Nothing was started: this comparison runs already, or has no album left to compare.";
	else if (goes_on(work) && g_strcmp0(done, "started") == 0)
		text = "Started. You can leave this page: the comparison goes on, and Tag plans lists it.";
	else if (goes_on(work) && g_strcmp0(done, "running") == 0)
		text = "This comparison runs already, so nothing new was started.";
	else if (goes_on(work) && g_strcmp0(done, "going-on") == 0)
		text = "Axis goes on with the albums that are left.";
	else if (!goes_on(work) && g_strcmp0(done, "stopping") == 0)
		text = "Axis was told to stop comparing. What was compared stays.";
	else if (!goes_on(work) && g_strcmp0(done, "nothing-to-stop") == 0)
		text = "There was nothing to stop: this comparison does not run.";
	else if (work->held != NULL && g_strcmp0(done, "held") == 0)
		text = "Nothing was started: another running comparison has at least one of the albums that are left here.";
	return text != NULL ? axis_web_storage_text("notice notice-ok", text) : NULL;
}

static HtmxResponse *
plan_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PlanWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *title = NULL;
	g_autofree gchar *label = NULL;
	HtmxNode *notice;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->part != PART_ALL) {
		const gboolean there = axis_db_result_get_n_rows(work->plan) > 0;
		g_autoptr(HtmxNode) block = !there ? NULL : work->part == PART_STATUS ? status_block(work) : found_block(work);
		g_autofree gchar *markup = there ? htmx_element_render(HTMX_ELEMENT(block)) : g_strdup("");
		HtmxResponse *response = htmx_response_new();

		htmx_response_set_content(response, markup);
		htmx_response_set_content_type(response, "text/html; charset=utf-8");
		htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
		/* It ended, or is gone: the page is drawn again, whole. */
		if (work->part != PART_STATUS)
			return response;
		if (!there || work->now != AXIS_MUSIC_FIX_PLAN_COMPARING)
			htmx_response_add_header(response, "HX-Refresh", "true");
		return response;
	}
	if (axis_db_result_get_n_rows(work->plan) == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such comparison. Its album may have been "
			"removed from Axis.");
	label = covers(axis_db_result_get_text(work->plan, 0, P_SCOPE), axis_db_result_get_text(work->plan, 0, P_LABEL));
	title = g_strdup_printf("Tags compared: %s", label);
	ADD(content, heading(1, title));
	ADD(content, axis_web_page_intro("What Axis would change in the tags of these albums' files. "
		AXIS_MUSIC_WEB_READS_ONLY));
	notice = plan_notice(request, work);
	if (notice == NULL)
		notice = axis_music_web_write_notice(request);
	if (notice != NULL)
		ADD(content, notice);
	if (axis_storage_is_read_only_mode(self->storage))
		ADD(content, axis_music_web_tags_read_only());
	if (axis_db_result_get_text(work->plan, 0, P_UNDOES) != NULL) {
		HtmxNode *card = axis_web_storage_card("An undo by the values");
		g_autofree gchar *run = g_strdup_printf(TAGS_PAGE "/runs/%" ID, int_at(work->plan, 0, P_UNDOES));
		AxisWebActionRow *row = axis_web_action_row_new(request);

		htmx_element_set_id(HTMX_ELEMENT(card), "undo-values");
		ADD(card, axis_web_storage_text(NULL, "This comparison undoes a run of Fix tags. " AXIS_MUSIC_WEB_VALUES_WHAT));
		ADD(card, axis_web_storage_text(NULL, AXIS_MUSIC_WEB_VALUES_DIFFERS));
		ADD(card, axis_web_storage_text(NULL, "Axis keeps a value that changed after the run. To choose its old value, open the "
			"album's plan."));
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, run, "Open the run that it undoes");
		ADD(card, axis_web_action_row_end(row));
		ADD(content, card);
	}
	ADD(content, state_card(request, work));
	if (work->now != AXIS_MUSIC_FIX_PLAN_SUPERSEDED) {
		HtmxNode *run = work->write != NULL ? axis_music_web_write_run_card(request, work->write) : NULL;

		if (run != NULL)
			ADD(content, run);
		ADD(content, found_block(work));
		if (work->batch != NULL)
			ADD(content, axis_music_web_batch_card(work->batch, axis_music_web_write_blocked(work->write)));
		add_albums(content, work);
	}
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
open_plan(
	HtmxRequest *request,
	GHashTable  *params,
	AxisMusic   *self,
	PlanPart     part
){
	const gchar *show = htmx_request_get_query_param(request, "show");
	const gint64 id = param_id(params);
	PlanWork *work;
	guint i;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(PlanWork, 1);
	work->id = id;
	work->part = part;
	work->page = axis_web_list_page_asked(request);
	if (part == PART_ALL)
		work->batch = axis_music_web_batch_new(request, id);
	for (i = 0; i < G_N_ELEMENTS(shows); i++) {
		if (g_strcmp0(show, shows[i].word) == 0)
			work->show = i;
	}
	return axis_music_web_dispatch(self, request, plan_run, plan_done, work, plan_work_free);
}

static HtmxResponse *
handle_plan(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_plan(request, params, user_data, PART_ALL);
}

static HtmxResponse *
handle_status(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_plan(request, params, user_data, PART_STATUS);
}

static HtmxResponse *
handle_found(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return open_plan(request, params, user_data, PART_FOUND);
}

/* ── Stop comparing, and Go on comparing ────────────────────────── */

typedef struct
{
	gint64    id;
	gboolean  stop;
	gboolean  did;
	gboolean  held;
	GError   *error;
} PressWork;

static void
press_work_free(gpointer data)
{
	PressWork *work = data;

	g_clear_error(&work->error);
	g_free(work);
}

static void
press_run(
	AxisMusic *self,
	gpointer   data
){
	PressWork *work = data;

	if (work->stop)
		(void)axis_music_fix_plan_stop(self, work->id, &work->did, &work->error);
	else
		(void)axis_music_fix_plan_go_on(self, work->id, &work->did, &work->held, &work->error);
}

static HtmxResponse *
press_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PressWork *work = data;
	g_autofree gchar *location = g_strdup_printf(TAGS_PAGE "/plans/%" ID, work->id);

	(void)self;
	if (work->error != NULL)
		return refused(request, work->error);
	if (work->did)
		axis_web_storage_audit(request, "comparison of tags %" ID " %s", work->id, work->stop ? "stopped" : "gone on with");
	return axis_web_place_redirect(request, location, work->stop ? (work->did ? "stopping" : "nothing-to-stop") :
		work->did ? "going-on" : work->held ? "held" : "nothing-left", NULL);
}

static HtmxResponse *
press(
	HtmxRequest *request,
	GHashTable  *params,
	AxisMusic   *self,
	gboolean     stop
){
	const gint64 id = param_id(params);
	PressWork *work;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(PressWork, 1);
	work->id = id;
	work->stop = stop;
	return axis_music_web_dispatch(self, request, press_run, press_done, work, press_work_free);
}

static HtmxResponse *
handle_stop(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return press(request, params, user_data, TRUE);
}

static HtmxResponse *
handle_go_on(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return press(request, params, user_data, FALSE);
}

void
axis_music_web_tags_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, TAGS_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_list, self);
	axis_web_route_full(web, HTMX_METHOD_GET, COMPARE_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_ask, self);
	axis_web_route_full(web, HTMX_METHOD_POST, COMPARE_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_start, self);
	axis_web_route_full(web, HTMX_METHOD_GET, TAGS_PAGE "/plans/:id", AXIS_WEB_ROUTE_ADMIN, handle_plan, self);
	axis_web_route_full(web, HTMX_METHOD_GET, TAGS_PAGE "/plans/:id/status", AXIS_WEB_ROUTE_ADMIN, handle_status, self);
	axis_web_route_full(web, HTMX_METHOD_GET, TAGS_PAGE "/plans/:id/found", AXIS_WEB_ROUTE_ADMIN, handle_found, self);
	axis_web_route_full(web, HTMX_METHOD_POST, TAGS_PAGE "/plans/:id/stop", AXIS_WEB_ROUTE_ADMIN, handle_stop, self);
	axis_web_route_full(web, HTMX_METHOD_POST, TAGS_PAGE "/plans/:id/go-on", AXIS_WEB_ROUTE_ADMIN, handle_go_on, self);
}
