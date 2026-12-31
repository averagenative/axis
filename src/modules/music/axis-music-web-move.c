/*
 * axis-music-web-move.c - Album names: the plans of renames
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /music/names             what a plan can cover, and the plans
 *   POST /music/names/plans       make one: scope=album|artist|folder|all, id=
 *   GET  /music/names/plans/:id   every folder and file of it, with its name
 *                                 now and after; from= for the albums further
 *                                 on, page= for the albums that are left
 *
 * (add-music-module, stage 6, task 8.12; design.md section 13, Names and
 * folders.)  An administrator's.  A plan reads folders and renames nothing.  Its
 * page is the question whether to do it; the yes, the runs and their undo are in
 * axis-music-web-move-run.c.
 */

#include "modules/music/axis-music-move.h"

#include <string.h>

#include "library/axis-library-name.h"

#include "web/axis-web-action-row.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"
#include "web/axis-web-table.h"
#include "web/axis-web-text.h"
#include "web/axis-web-titles.h"

#define ADD axis_web_storage_add
#define ID  G_GINT64_FORMAT

#define NAMES_PAGE "/music/names"
#define PLANS      NAMES_PAGE "/plans"

/* Plans, and left albums, on a page. */
#define PLANS_PAGE 50
#define LEFT_PAGE  100

static gint64
int_at(
	AxisDbResult *result,
	guint         row,
	guint         column
){
	gint64 value = 0;

	return axis_db_result_get_int64(result, row, column, &value) ? value : 0;
}

static gint64
number_of(const gchar *text)
{
	guint64 id = 0;

	return text != NULL && strlen(text) <= 18 && g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &id, NULL) ?
		(gint64)id : 0;
}

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxNode *node = HTMX_NODE(level == 1 ? htmx_h1_new() : htmx_h2_new());

	htmx_node_set_text_content(node, text);
	return node;
}

/* A path or a name in the stored form, which breaks where it is long. */
static HtmxNode *
path_node(const gchar *stored)
{
	g_autofree gchar *shown = axis_library_name_display(stored);
	HtmxBdi *node = htmx_bdi_new();

	ADD(node, axis_web_breakable(shown));
	return HTMX_NODE(node);
}

static void
add_page(
	HtmxNode         *content,
	guint             page,
	gint64            total,
	guint             size,
	AxisWebPagerHref  href,
	gpointer          data
){
	HtmxNode *pager = total <= size ? NULL : axis_web_pager_new(page, (guint)MIN((total + size - 1) / size,
		(gint64)AXIS_WEB_LIST_PAGE_MAX), href, data);

	if (pager != NULL)
		ADD(content, pager);
}

/* ── Album names ────────────────────────────────────────────────── */

typedef struct
{
	guint         page;
	AxisDbResult *plans;
	AxisDbResult *total;
	AxisDbResult *folders;
	AxisDbResult *runs;
	GError       *error;
} ListWork;

static void
list_work_free(gpointer data)
{
	ListWork *work = data;

	g_clear_pointer(&work->plans, axis_db_result_free);
	g_clear_pointer(&work->total, axis_db_result_free);
	g_clear_pointer(&work->folders, axis_db_result_free);
	g_clear_pointer(&work->runs, axis_db_result_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
list_run(
	AxisMusic *self,
	gpointer   data
){
	ListWork *work = data;
	g_autofree gchar *offset = g_strdup_printf("%u", (work->page - 1) * PLANS_PAGE);
	const gchar *params[2] = { G_STRINGIFY(PLANS_PAGE), offset };

	if (!axis_db_pool_exec(self->pool, "SELECT p.id, p.scope, p.label, p.made_by, extract(epoch FROM p.made_at)::bigint,"
	        " (p.state = 'ready')::integer, count(a.id), count(a.id) FILTER (WHERE a.state = 'planned')"
	        " FROM (SELECT * FROM music_move_plan ORDER BY id DESC LIMIT $1::bigint OFFSET $2::bigint) p"
	        " LEFT JOIN music_move_album a ON a.plan_id = p.id AND a.undo_of IS NULL"
	        " GROUP BY p.id, p.scope, p.label, p.made_by, p.made_at, p.state ORDER BY p.id DESC", 2, params, &work->plans,
	        &work->error) ||
	    !axis_db_pool_exec(self->pool, "SELECT count(*) FROM music_move_plan", 0, NULL, &work->total, &work->error) ||
	    !axis_db_pool_exec(self->pool, AXIS_MUSIC_WEB_MOVE_RUNS "ORDER BY id DESC LIMIT 20", 0, NULL, &work->runs,
	        &work->error))
		return;
	(void)axis_db_pool_exec(self->pool, "SELECT r.id, r.name FROM library_root r WHERE r.media_type = 'music'"
		" AND EXISTS (SELECT 1 FROM library_file l JOIN music_file f ON f.file_id = l.id WHERE l.root_id = r.id)"
		" ORDER BY r.name, r.id", 0, NULL, &work->folders, &work->error);
}

static gchar *
list_href(
	guint    page,
	gpointer data
){
	(void)data;
	return g_strdup_printf(NAMES_PAGE "?page=%u", page);
}

static HtmxNode *
move_button(
	AxisWebActionRow   *row,
	AxisWebActionKind   kind,
	AxisMusicMoveScope  scope,
	gint64              id,
	const gchar        *label
){
	g_autofree gchar *text = g_strdup_printf("%" ID, id);
	HtmxNode *form = axis_web_action_row_post(row, kind, PLANS, label);

	ADD(form, axis_web_auth_hidden("scope", axis_music_move_scope_name(scope)));
	ADD(form, axis_web_auth_hidden("id", text));
	return form;
}

HtmxNode *
axis_music_web_move_card(
	HtmxRequest        *request,
	AxisMusicMoveScope  scope,
	gint64              id
){
	HtmxNode *card = axis_web_storage_card("Names of files and folders");
	AxisWebActionRow *row = axis_web_action_row_new(request);

	htmx_element_set_id(HTMX_ELEMENT(card), "names");
	ADD(card, axis_web_storage_text(NULL, scope == AXIS_MUSIC_MOVE_SCOPE_ALBUM ? "Axis can show what this album's folder "
		"and files would be called by the naming choice in Music settings. It only reads the folder." : "Axis can show what "
		"the folders and files of these albums would be called by the naming choice in Music settings. It only reads the "
		"folders."));
	move_button(row, AXIS_WEB_ACTION_PLAIN, scope, id, "Show the new names");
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
		{ "Plan", AXIS_WEB_COL_NAME },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Albums to rename", AXIS_WEB_COL_TEXT },
		{ "Asked for by", AXIS_WEB_COL_TEXT },
		{ "Made", AXIS_WEB_COL_DATE },
		{ NULL, 0 }
	};
	ListWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	const AxisMusicNaming naming = axis_music_naming_get(self);
	guint folders;
	HtmxNode *card;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	folders = axis_db_result_get_n_rows(work->folders);
	ADD(content, heading(1, "Album names"));
	ADD(content, axis_web_page_intro("What the files and folders of your albums would be called by the naming choice in "
		"Music settings, and the runs that renamed them. A plan renames nothing until you confirm it. If the "
		"tags are to be fixed too, write them first and then make the plan."));
	card = axis_web_storage_card("Make a plan");
	if (folders == 0) {
		ADD(card, axis_web_storage_text(NULL, "No album in Music has a song in your library, so there is nothing to rename "
			"yet."));
	} else {
		AxisWebActionRow *row = axis_web_action_row_new(request);
		g_autofree gchar *choice = g_strdup_printf("The naming choice is %s, such as:", axis_music_naming_label(naming));

		ADD(card, axis_web_storage_text(NULL, choice));
		ADD(card, path_node(axis_music_naming_example(naming)));
		ADD(card, axis_web_storage_text(NULL, "Axis reads the albums' folders and lists every folder and file with its name now "
			"and its new name. To do this for one album or one artist, open its page and select Show the new names."));
		move_button(row, AXIS_WEB_ACTION_MAIN, AXIS_MUSIC_MOVE_SCOPE_ALL, 0, "Show every album's new names");
		/* (The only folder has every album.) */
		for (i = 0; folders > 1 && i < folders; i++) {
			g_autofree gchar *label = g_strdup_printf("Show the new names in %s", axis_db_result_get_text(work->folders, i, 1));

			move_button(row, AXIS_WEB_ACTION_PLAIN, AXIS_MUSIC_MOVE_SCOPE_FOLDER, int_at(work->folders, i, 0),
				label);
		}
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, "/music/settings", "Open Music settings");
		ADD(card, axis_web_action_row_end(row));
	}
	ADD(content, card);
	card = axis_music_web_move_runs(work->runs);
	if (card != NULL)
		ADD(content, card);
	ADD(content, heading(2, "Plans"));
	if (axis_db_result_get_n_rows(work->plans) == 0) {
		ADD(content, axis_web_storage_text("no-results", "There is no plan here."));
	} else {
		HtmxNode *table = axis_web_table_new("music-name-plans", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < axis_db_result_get_n_rows(work->plans); i++) {
			const gboolean ready = int_at(work->plans, i, 5) != 0;
			g_autofree gchar *href = g_strdup_printf(PLANS "/%s", axis_db_result_get_text(work->plans, i, 0));
			g_autofree gchar *n = axis_web_format_count((guint64)int_at(work->plans, i, 7));
			g_autofree gchar *all = axis_web_format_count((guint64)int_at(work->plans, i, 6));
			g_autofree gchar *far = ready ? g_strdup_printf("%s of %s", n, all) : g_strdup("");
			g_autofree gchar *when = axis_web_format_time(int_at(work->plans, i, 4) * G_USEC_PER_SEC, "");
			HtmxTr *row = htmx_tr_new();
			HtmxTd *cell = htmx_td_new();

			ADD(cell, axis_web_browser_link(href, axis_db_result_get_text(work->plans, i, 2)));
			ADD(row, cell);
			cell = htmx_td_new();
			ADD(cell, axis_web_browser_badge(ready ? "Ready" : "Not ready", ready ? "badge-succeeded" : "badge-running"));
			ADD(row, cell);
			ADD(row, htmx_td_new_with_text(far));
			ADD(row, htmx_td_new_with_text(axis_db_result_get_text(work->plans, i, 3)));
			ADD(row, htmx_td_new_with_text(when));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(content, table);
	}
	add_page(HTMX_NODE(content), work->page, int_at(work->total, 0, 0), PLANS_PAGE, list_href, NULL);
	return axis_web_page_respond(request, "Album names", HTMX_NODE(content));
}

static HtmxResponse *
handle_list(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	ListWork *work = g_new0(ListWork, 1);

	(void)params;
	work->page = axis_web_list_page_asked(request);
	return axis_music_web_dispatch(user_data, request, list_run, list_done, work, list_work_free);
}

/* ── Make a plan ────────────────────────────────────────────────── */

typedef struct
{
	AxisMusicMoveScope  scope;
	gint64              id;
	gchar              *user;
	gint64              plan;
	GError             *error;
} MakeWork;

static void
make_work_free(gpointer data)
{
	MakeWork *work = data;

	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
make_run(
	AxisMusic *self,
	gpointer   data
){
	MakeWork *work = data;

	(void)axis_music_move_plan(self, work->scope, work->id, work->user, &work->plan, &work->error);
}

static HtmxResponse *
make_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	MakeWork *work = data;
	g_autofree gchar *href = g_strdup_printf(PLANS "/%" ID, work->plan);

	(void)self;
	if (g_error_matches(work->error, AXIS_MUSIC_ERROR, AXIS_MUSIC_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	return axis_web_place_redirect(request, href, NULL, NULL);
}

static HtmxResponse *
handle_make(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gchar *user = axis_web_request_get_username(request);
	const gint64 id = number_of(htmx_request_get_form_value(request, "id"));
	AxisMusicMoveScope scope = AXIS_MUSIC_MOVE_SCOPE_ALL;
	MakeWork *work;

	(void)params;
	if (!axis_music_move_scope_from_name(htmx_request_get_form_value(request, "scope"), &scope) ||
	    (id == 0 && scope != AXIS_MUSIC_MOVE_SCOPE_ALL))
		return axis_web_error_respond(request, 400, "No plan was made", "Open Album names, and choose there what the plan "
			"covers.");
	work = g_new0(MakeWork, 1);
	work->scope = scope;
	work->id = id;
	work->user = g_strdup(user != NULL && user[0] != '\0' ? user : "an administrator");
	return axis_music_web_dispatch(user_data, request, make_run, make_done, work, make_work_free);
}

/* ── A plan ─────────────────────────────────────────────────────── */

typedef struct
{
	gint64              id;
	gint                from;
	guint               page;
	AxisDbResult       *plan;	/* no row: there is no such plan */
	AxisDbResult       *follows;	/* the choice that most folders follow now */
	AxisDbResult       *left;
	AxisDbResult       *albums;	/* those of the batch, by place */
	GPtrArray          *things;	/* a GPtrArray for each of them */
	AxisDbResult       *runs;
	AxisMusicMoveBatch  batch;
	GError             *error;
} PlanWork;

/* The columns of PlanWork.plan. */
enum { P_LABEL, P_NAMING, P_READY, P_BY, P_MADE, P_ALL, P_TO_LOOK, P_SAME, P_LEFT, P_PLANNED, P_FOLDERS, P_JOB };

/* And of PlanWork.albums. */
enum { A_ALBUM, A_TITLE, A_ARTIST, A_FROM, A_TO, A_STAYS, A_PLACE };

static void
plan_work_free(gpointer data)
{
	PlanWork *work = data;

	g_clear_pointer(&work->plan, axis_db_result_free);
	g_clear_pointer(&work->follows, axis_db_result_free);
	g_clear_pointer(&work->left, axis_db_result_free);
	g_clear_pointer(&work->albums, axis_db_result_free);
	g_clear_pointer(&work->runs, axis_db_result_free);
	g_clear_pointer(&work->things, g_ptr_array_unref);
	axis_music_move_batch_clear(&work->batch);
	g_clear_error(&work->error);
	g_free(work);
}

#define ARTISTS "(SELECT string_agg(m.name, ', ' ORDER BY c.position) FROM meta_music_credit c JOIN meta_music_artist m" \
	" ON m.id = c.artist_id WHERE c.title_id = t.id)"

/* What the page shows of the batch, by the same rows that its digest is of. */
static gboolean
load_batch(
	AxisDbConn  *conn,
	PlanWork    *work,
	GError     **error
){
	g_autoptr(GString) ids = g_string_new("{");
	const gchar *params[1];
	guint i;

	if (!axis_music_move_batch(conn, work->id, work->from, &work->batch, error))
		return FALSE;
	work->things = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
	for (i = 0; i < work->batch.ids->len; i++) {
		const gint64 id = g_array_index(work->batch.ids, gint64, i);
		GPtrArray *things = axis_music_move_things_load(conn, id, error);

		if (things == NULL)
			return FALSE;
		g_ptr_array_add(work->things, things);
		g_string_append_printf(ids, "%s%" ID, i > 0 ? "," : "", id);
	}
	g_string_append_c(ids, '}');
	params[0] = ids->str;
	return axis_db_conn_exec(conn, "SELECT a.album_id, t.title, " ARTISTS ", a.folder_from, a.folder_to, a.folder_stays,"
		" a.place FROM music_move_album a JOIN music_album b ON b.id = a.album_id JOIN meta_title t ON t.id = b.title_id"
		" WHERE a.id = ANY ($1::bigint[]) ORDER BY a.place", 1, params, &work->albums, error);
}

static void
plan_run(
	AxisMusic *self,
	gpointer   data
){
	PlanWork *work = data;
	g_autofree gchar *id = g_strdup_printf("%" ID, work->id);
	g_autofree gchar *offset = g_strdup_printf("%u", (work->page - 1) * LEFT_PAGE);
	const gchar *params[3] = { id, G_STRINGIFY(LEFT_PAGE), offset };
	AxisDbConn *conn = axis_db_pool_acquire(self->pool, &work->error);
	gboolean ok;

	if (conn == NULL)
		return;
	/* (In one snapshot, so that the page and its digest are of the same.) */
	ok = axis_db_conn_begin(conn, &work->error) &&
		axis_db_conn_exec(conn, "SET TRANSACTION ISOLATION LEVEL REPEATABLE READ, READ ONLY", 0, NULL, NULL, &work->error) &&
		axis_db_conn_exec(conn, "SELECT p.label, p.naming, (p.state = 'ready')::integer, p.made_by,"
			" extract(epoch FROM p.made_at)::bigint, count(a.id), count(*) FILTER (WHERE a.state = 'to_look'),"
			" count(*) FILTER (WHERE a.state = 'same'), count(*) FILTER (WHERE a.state = 'left'),"
			" count(*) FILTER (WHERE a.state = 'planned'), count(*) FILTER (WHERE a.state = 'planned'"
			" AND a.folder_from <> a.folder_to), (EXISTS (SELECT 1 FROM job j WHERE j.kind = '" AXIS_MUSIC_MOVE_PLAN_KIND "'"
			" AND j.state IN ('queued', 'running') AND j.payload->>'plan' = $1))::integer FROM music_move_plan p"
			" LEFT JOIN music_move_album a ON a.plan_id = p.id AND a.undo_of IS NULL WHERE p.id = $1::bigint"
			" GROUP BY p.id", 1, params, &work->plan, &work->error);
	if (ok && axis_db_result_get_n_rows(work->plan) > 0 && int_at(work->plan, 0, P_READY) != 0)
		ok = axis_db_conn_exec(conn, "SELECT a.follows, count(*) FROM music_move_album a JOIN music_move_plan p"
				" ON p.id = a.plan_id WHERE a.plan_id = $1::bigint AND a.undo_of IS NULL AND a.follows IS NOT NULL"
				" AND a.follows <> p.naming GROUP BY a.follows ORDER BY count(*) DESC, a.follows LIMIT 1", 1, params,
				&work->follows, &work->error) &&
			axis_db_conn_exec(conn, "SELECT a.album_id, t.title, " ARTISTS ", a.reason, a.said FROM music_move_album a"
				" JOIN music_album b ON b.id = a.album_id JOIN meta_title t ON t.id = b.title_id"
				" WHERE a.plan_id = $1::bigint AND a.undo_of IS NULL AND a.state = 'left' ORDER BY a.reason, a.place"
				" LIMIT $2::bigint OFFSET $3::bigint", 3, params, &work->left, &work->error) &&
			axis_db_conn_exec(conn, AXIS_MUSIC_WEB_MOVE_RUNS "WHERE plan_id = $1::bigint ORDER BY id DESC LIMIT 20", 1, params,
				&work->runs, &work->error) &&
			load_batch(conn, work, &work->error);
	/* (It wrote nothing.) */
	(void)ok;
	axis_db_conn_rollback(conn, NULL);
	axis_db_pool_release(self->pool, conn);
}

static HtmxNode *
album_title(
	AxisDbResult *albums,
	guint         row
){
	const gchar *artist = axis_db_result_get_text(albums, row, 2);
	g_autofree gchar *href = g_strdup_printf("/music/albums/%s", axis_db_result_get_text(albums, row, 0));
	g_autofree gchar *tail = artist != NULL ? g_strconcat(" by ", artist, NULL) : NULL;
	HtmxSpan *both = htmx_span_new();

	ADD(both, axis_web_browser_link(href, axis_db_result_get_text(albums, row, 1)));
	if (tail != NULL)
		ADD(both, axis_music_web_tags_words(tail));
	return HTMX_NODE(both);
}

static const gchar *
kind_label(const AxisMusicMoveThing *thing)
{
	static const gchar *const labels[AXIS_MUSIC_MOVE_N_KINDS] = { "Artist's folder", "Album's folder", "Disc's folder",
		"Song", "Lyrics", "Other file" };

	return labels[thing->kind];
}

/* The album's folders and files, each with where it is and where it goes. */
static HtmxNode *
things_table(GPtrArray *things)
{
	static const AxisWebColumn columns[] = {
		{ "What", AXIS_WEB_COL_TEXT },
		{ "Name now", AXIS_WEB_COL_NAME },
		{ "New name", AXIS_WEB_COL_NAME },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new("music-names", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < things->len; i++) {
		const AxisMusicMoveThing *thing = g_ptr_array_index(things, i);
		g_autofree gchar *before = axis_music_move_path(things, (gint)i, FALSE);
		g_autofree gchar *after = axis_music_move_path(things, (gint)i, TRUE);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *cell;

		ADD(row, htmx_td_new_with_text(kind_label(thing)));
		if (thing->made) {
			ADD(row, htmx_td_new_with_text("A new folder"));
		} else {
			cell = htmx_td_new();
			ADD(cell, path_node(before));
			ADD(row, cell);
		}
		cell = htmx_td_new();
		if (thing->empties && thing->kind == AXIS_MUSIC_MOVE_ARTIST)
			ADD(cell, axis_music_web_tags_words("Stays, unless nothing is left in it"));
		else if (thing->empties)
			ADD(cell, axis_music_web_tags_words("Goes, once it is empty"));
		else if (!thing->made && strcmp(before, after) == 0)
			ADD(cell, axis_music_web_tags_words("Stays as it is"));
		else
			ADD(cell, path_node(after));
		if (g_strcmp0(thing->note, "names_songs") == 0)
			ADD(cell, axis_web_storage_text("help", "This file names the songs by their old names, and Axis does not change what "
				"is in it."));
		ADD(row, cell);
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

static void
add_left(
	HtmxNode *content,
	PlanWork *work
){
	HtmxNode *card = axis_web_storage_card("Albums that are left as they are");
	HtmxUl *list = htmx_ul_new();
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	htmx_element_set_id(HTMX_ELEMENT(card), "left");
	ADD(card, axis_web_storage_text(NULL, "Axis renames nothing of an album that has one of these reasons, not even a part of "
		"it."));
	for (i = 0; i < axis_db_result_get_n_rows(work->left); i++) {
		const gchar *said = axis_db_result_get_text(work->left, i, 4);
		g_autofree gchar *tail = g_strconcat(": ", axis_music_move_reason_text(axis_db_result_get_text(work->left, i, 3)),
			NULL);
		HtmxLi *item = htmx_li_new();

		ADD(item, album_title(work->left, i));
		ADD(item, axis_music_web_tags_words(tail));
		if (said != NULL) {
			HtmxBdi *what = htmx_bdi_new();

			ADD(item, axis_music_web_tags_words(" "));
			ADD(what, axis_web_breakable(said));
			ADD(item, what);
		}
		ADD(list, item);
	}
	ADD(card, list);
	ADD(content, card);
}

static gchar *
left_href(
	guint    page,
	gpointer data
){
	const PlanWork *work = data;

	return g_strdup_printf(PLANS "/%" ID "?from=%d&page=%u#left", work->id, work->from, page);
}

/* What the whole plan comes to, before its albums. */
static HtmxNode *
summary_card(PlanWork *work)
{
	HtmxNode *card = axis_web_storage_card("The plan");
	const gint64 planned = int_at(work->plan, 0, P_PLANNED);
	const gint64 all = int_at(work->plan, 0, P_ALL);
	g_autofree gchar *albums = axis_music_web_tags_counted(all, "album", "albums");
	g_autofree gchar *many = axis_web_format_count((guint64)planned);
	g_autofree gchar *folders = axis_music_web_tags_counted(int_at(work->plan, 0, P_FOLDERS), "album folder", "album folders");
	g_autofree gchar *same = axis_web_format_count((guint64)int_at(work->plan, 0, P_SAME));
	g_autofree gchar *left = axis_web_format_count((guint64)int_at(work->plan, 0, P_LEFT));
	g_autofree gchar *text = g_strdup_printf("The plan covers %s. To be renamed: %s, for which Axis moves %s. Named so "
		"already: %s. Left as they are: %s.", albums, many, folders, same, left);
	AxisMusicNaming naming = AXIS_MUSIC_NAMING_ALBUM_YEAR;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(card), "tag-run");
	for (i = 0; i < AXIS_MUSIC_N_NAMINGS; i++) {
		if (g_strcmp0(axis_db_result_get_text(work->plan, 0, P_NAMING), axis_music_naming_value((AxisMusicNaming)i)) == 0)
			naming = (AxisMusicNaming)i;
	}
	{
		g_autofree gchar *when = axis_web_format_time(int_at(work->plan, 0, P_MADE) * G_USEC_PER_SEC, "");
		g_autofree gchar *by = g_strdup_printf("%s asked for it at %s, by the naming choice %s.",
			axis_db_result_get_text(work->plan, 0, P_BY), when, axis_music_naming_label(naming));

		ADD(card, axis_web_storage_text(NULL, text));
		ADD(card, axis_web_storage_text("help", by));
	}
	if (axis_db_result_get_n_rows(work->follows) > 0 && int_at(work->follows, 0, 1) * 2 > all) {
		for (i = 0; i < AXIS_MUSIC_N_NAMINGS; i++) {
			if (g_strcmp0(axis_db_result_get_text(work->follows, 0, 0), axis_music_naming_value((AxisMusicNaming)i)) == 0) {
				g_autofree gchar *n = axis_web_format_count((guint64)int_at(work->plan, 0, P_FOLDERS));
				g_autofree gchar *of = axis_web_format_count((guint64)all);
				g_autofree gchar *said = g_strdup_printf("Most of these folders are named like %s, so this plan would rename %s of "
					"%s folders. To keep the names that they have, change the naming choice in Music settings and make a new "
					"plan.", axis_music_naming_label((AxisMusicNaming)i), n, of);

				ADD(card, axis_web_storage_text("notice notice-warning", said));
			}
		}
	}
	return card;
}

static void
add_albums(
	HtmxNode *content,
	PlanWork *work
){
	guint i;

	for (i = 0; i < work->things->len && i < axis_db_result_get_n_rows(work->albums); i++) {
		const gchar *stays = axis_db_result_get_text(work->albums, i, A_STAYS);
		HtmxNode *card = HTMX_NODE(htmx_section_new());
		HtmxNode *title = HTMX_NODE(htmx_h2_new());

		htmx_element_add_class(HTMX_ELEMENT(card), "card");
		ADD(title, album_title(work->albums, i));
		ADD(card, title);
		if (stays != NULL)
			ADD(card, axis_web_storage_text("notice", axis_music_move_reason_text(stays)));
		ADD(card, things_table(g_ptr_array_index(work->things, i)));
		ADD(content, card);
	}
}

static HtmxResponse *
plan_done(
	AxisMusic   *self,
	HtmxRequest *request,
	gpointer     data
){
	PlanWork *work = data;
	g_autoptr(HtmxDiv) content = NULL;
	g_autofree gchar *here = g_strdup_printf(PLANS "/%" ID, work->id);
	g_autofree gchar *title = NULL;
	AxisWebActionRow *row;
	HtmxNode *card;
	guint made = 0;
	guint emptied = 0;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (axis_db_result_get_n_rows(work->plan) == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such plan.");
	content = htmx_div_new();
	title = g_strdup_printf("New names: %s", axis_db_result_get_text(work->plan, 0, P_LABEL));
	ADD(content, heading(1, title));
	ADD(content, axis_web_page_intro("Every folder and file, with its name now and its new name, below the library folder. "
		"Nothing is renamed until you confirm it here."));
	if (axis_music_web_move_notice(request) != NULL)
		ADD(content, axis_music_web_move_notice(request));
	row = axis_web_action_row_new(request);
	if (int_at(work->plan, 0, P_READY) == 0) {
		const gint64 all = int_at(work->plan, 0, P_ALL);
		g_autofree gchar *albums = axis_music_web_tags_counted(all, "album", "albums");
		g_autofree gchar *looked = axis_web_format_count((guint64)(all - int_at(work->plan, 0, P_TO_LOOK)));
		g_autofree gchar *far = g_strdup_printf(int_at(work->plan, 0, P_JOB) != 0 ? "Axis reads the folders in the background: "
			"%s of %s so far. It renames nothing." : "This plan ended before it was ready: %s of %s were read. Nothing was "
			"renamed. Make a new plan.", looked, albums);

		ADD(content, axis_web_storage_text("notice", far));
		if (int_at(work->plan, 0, P_JOB) != 0)
			axis_web_action_row_link(row, AXIS_WEB_ACTION_MAIN, here, "Look again");
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, NAMES_PAGE, "Open Album names");
		ADD(content, axis_web_action_row_end(row));
		return axis_web_page_respond(request, title, HTMX_NODE(content));
	}
	ADD(content, summary_card(work));
	if (axis_db_result_get_n_rows(work->left) > 0)
		add_left(HTMX_NODE(content), work);
	add_page(HTMX_NODE(content), work->page, int_at(work->plan, 0, P_LEFT), LEFT_PAGE, left_href, work);
	card = axis_music_web_move_runs(work->runs);
	if (card != NULL)
		ADD(content, card);
	add_albums(HTMX_NODE(content), work);
	/* (After everything that it is about.) */
	for (i = 0; i < work->things->len; i++) {
		const GPtrArray *things = g_ptr_array_index(work->things, i);
		guint k;

		for (k = 0; k < things->len; k++) {
			const AxisMusicMoveThing *thing = g_ptr_array_index(things, k);

			made += thing->made ? 1 : 0;
			emptied += thing->empties ? 1 : 0;
		}
	}
	card = axis_music_web_move_confirm_card(self, request, work->id, work->from, &work->batch, made, emptied);
	if (card != NULL)
		ADD(content, card);
	if (work->from > 0)
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, here, "Show the first albums");
	if (work->batch.next >= 0) {
		g_autofree gchar *next = g_strdup_printf("%s?from=%d", here, work->batch.next);

		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, next, "Show the next albums");
	}
	axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, NAMES_PAGE, "Open Album names");
	ADD(content, axis_web_action_row_end(row));
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
handle_plan(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	const gint64 id = number_of(params != NULL ? g_hash_table_lookup(params, "id") : NULL);
	const gint64 from = number_of(htmx_request_get_query_param(request, "from"));
	PlanWork *work;

	if (id == 0)
		return axis_web_error_respond(request, 404, "Not found", "There is nothing at this address.");
	work = g_new0(PlanWork, 1);
	work->id = id;
	work->from = (gint)MIN(from, (gint64)G_MAXINT);
	work->page = axis_web_list_page_asked(request);
	return axis_music_web_dispatch(user_data, request, plan_run, plan_done, work, plan_work_free);
}

void
axis_music_web_move_register(
	AxisMusic *self,
	AxisWeb   *web
){
	axis_web_route_full(web, HTMX_METHOD_GET, NAMES_PAGE, AXIS_WEB_ROUTE_ADMIN, handle_list, self);
	axis_web_route_full(web, HTMX_METHOD_POST, PLANS, AXIS_WEB_ROUTE_ADMIN, handle_make, self);
	axis_web_route_full(web, HTMX_METHOD_GET, PLANS "/:id", AXIS_WEB_ROUTE_ADMIN, handle_plan, self);
	axis_music_web_move_run_register(self, web);
}
