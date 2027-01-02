/*
 * axis-web-conversion-runs.c - the pages of the conversion runs: the list of
 * runs, planning one, a run's page (its review before it starts, where it is
 * and why while it runs, its list a page at a time, what is not in it), a
 * movie or series of its list, the files left out for a reason, the actions,
 * and the dashboard's card of the runs that are not finished
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every page and form is an administrator's (AXIS_WEB_ROUTE_ADMIN), every
 * POST carries the CSRF token, and what a request does is decided again on
 * the server.  A run asks for each of its files through the single
 * conversion's request and gates; replacing originals needs a person to tick
 * the same sentence a single replacement's confirmation shows.  No page
 * shows a path of the server: names are shown as stored, as text.
 */

#include "web/axis-web-conversion-runs.h"

#include <string.h>

#include "core/axis-size.h"
#include "library/axis-library-name.h"
#include "web/axis-web-action-row.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-browser-private.h"
#include "web/axis-web-conversions.h"
#include "web/axis-web-notice.h"
#include "web/axis-web-place.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_storage_add
#define MAX_PENDING 32
#define RUNS_LIMIT 50
#define RECENT 20
/* The files of a run held for a person shown on its page at most. */
#define HELD_PAGE 500
#define STATUS_POLL "every 15s"
/* The runs on the dashboard at most; more are a link to the list. */
#define DASH_RUNS 3

struct _AxisWebRuns
{
	AxisConversionRuns *runs;
	guint               pending;
	gboolean            stopping;
};

typedef void (*WorkFunc)(AxisWebRuns *self, gpointer data);
typedef HtmxResponse *(*DoneFunc)(AxisWebRuns *self, HtmxRequest *request, gpointer data);

typedef struct
{
	AxisWebRuns    *owner;
	WorkFunc        work;
	DoneFunc        done;
	HtmxRequest    *request;
	HtmxResponse   *deferred;
	gpointer        data;
	GDestroyNotify  free_data;
} Task;

static void
task_thread(
	GTask        *gtask,
	gpointer      source,
	gpointer      task_data,
	GCancellable *cancellable
){
	Task *task = task_data;

	task->work(task->owner, task->data);
	g_task_return_boolean(gtask, TRUE);
}

static void
task_finished(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Task *task = user_data;
	HtmxResponse *response;

	task->owner->pending--;
	response = task->done(task->owner, task->request, task->data);
	htmx_response_complete(task->deferred, response);
	g_object_unref(response);
	if (task->free_data != NULL)
		task->free_data(task->data);
	g_clear_object(&task->request);
	g_clear_object(&task->deferred);
	g_free(task);
}

static HtmxResponse *
dispatch(
	AxisWebRuns    *self,
	HtmxRequest    *request,
	WorkFunc        work,
	DoneFunc        done,
	gpointer        data,
	GDestroyNotify  free_data
){
	HtmxResponse *returned;
	GTask *gtask;
	Task *task;

	if (self->stopping || self->pending >= MAX_PENDING) {
		if (free_data != NULL)
			free_data(data);
		returned = axis_web_error_respond(request, 503, "Busy", "The server is busy. Try again in a few seconds.");
		htmx_response_add_header(returned, "Retry-After", "5");
		return returned;
	}
	task = g_new0(Task, 1);
	task->owner = self;
	task->work = work;
	task->done = done;
	task->data = data;
	task->free_data = free_data;
	task->request = g_object_ref(request);
	task->deferred = htmx_response_new_deferred();
	returned = g_object_ref(task->deferred);
	self->pending++;
	gtask = g_task_new(NULL, NULL, task_finished, task);
	g_task_set_task_data(gtask, task, NULL);
	g_task_run_in_thread(gtask, task_thread);
	g_object_unref(gtask);
	return returned;
}

/* ── Small pieces ───────────────────────────────────────────────── */

static HtmxNode *
heading(
	guint        level,
	const gchar *text
){
	HtmxHeading *h = level == 1 ? htmx_h1_new() : htmx_h2_new();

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
cell_size(gint64 bytes)
{
	g_autofree gchar *text = bytes >= 0 ? axis_size_format((guint64)bytes) : g_strdup("");

	return cell_text(text);
}

static HtmxNode *
cell_count(gint64 n)
{
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT, n);

	return cell_text(text);
}

static gchar *
size_text(gint64 bytes)
{
	return axis_size_format((guint64)MAX(bytes, 0));
}

/* An estimated size with where it came from, small, under it. */
static HtmxNode *
estimate_cell(
	gint64       bytes,
	const gchar *from
){
	g_autofree gchar *size = size_text(bytes);
	HtmxTd *cell = htmx_td_new();
	HtmxSpan *figure = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(figure), size);
	ADD(cell, figure);
	if (from != NULL) {
		g_autofree gchar *text = g_strdup_printf(" (%s)", from);

		ADD(cell, htmx_small_new_with_text(text));
	}
	return HTMX_NODE(cell);
}

static HtmxNode *
link_text(
	const gchar *href,
	const gchar *text
){
	return axis_web_browser_link(href, text);
}

static HtmxNode *
small_post(
	HtmxRequest *request,
	const gchar *action,
	const gchar *label,
	const gchar *css
){
	HtmxNode *form = axis_web_auth_post_form(request, action);
	g_autofree gchar *classes = g_strdup_printf("button-small%s%s", css != NULL ? " " : "", css != NULL ? css : "");

	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	ADD(form, axis_web_auth_button(label, classes));
	return form;
}

static HtmxNode *
state_badge(const gchar *state)
{
	const gchar *css = g_strcmp0(state, "finished") == 0 ? "badge-succeeded" :
		g_strcmp0(state, "failed") == 0 ? "badge-failed" : g_strcmp0(state, "cancelled") == 0 ? "badge-note" :
		g_strcmp0(state, "paused") == 0 || g_strcmp0(state, "ready") == 0 ? "badge-warn" :
		g_strcmp0(state, "idle") == 0 ? "badge-note" : "badge-running";

	return axis_web_browser_badge(axis_conversion_run_state_label(state), css);
}

static const gchar *
entry_state_label(const AxisConversionRunEntry *e)
{
	if (g_strcmp0(e->state, "waiting") == 0)
		return e->trial_id > 0 ? "Waiting (its trial passed)" : "Waiting";
	if (g_strcmp0(e->state, "asked") == 0)
		return axis_conversion_state_label(e->conversion_state);
	if (g_strcmp0(e->state, "done") == 0)
		return g_strcmp0(e->outcome, "trial") == 0 ? "Trial done" : "Replaced";
	if (g_strcmp0(e->state, "skipped") == 0)
		return "Skipped";
	if (g_strcmp0(e->state, "failed") == 0)
		return "Failed";
	return "Taken out";
}

static HtmxNode *
entry_badge(const AxisConversionRunEntry *e)
{
	const gchar *css = g_strcmp0(e->state, "done") == 0 ? "badge-succeeded" : g_strcmp0(e->state, "failed") == 0 ?
		"badge-failed" : g_strcmp0(e->state, "asked") == 0 ? "badge-running" : g_strcmp0(e->state, "waiting") == 0 ?
		"badge-warn" : "badge-note";

	return axis_web_browser_badge(entry_state_label(e), css);
}

static gchar *
run_title(gint64 id)
{
	return g_strdup_printf("Conversion run %" G_GINT64_FORMAT, id);
}

static gchar *
profile_text(const AxisConversionRunInfo *info)
{
	return g_strdup_printf("%s, version %d (%s)", info->profile_name != NULL ? info->profile_name : "?",
		info->revision_number, info->proven ? "proven" : "locked: trials only");
}

/* What a unit is called: its title (and year), else its folder or file. */
static HtmxNode *
unit_name(const AxisConversionRunUnit *u)
{
	if (u->title != NULL) {
		g_autofree gchar *text = u->year > 0 ? g_strdup_printf("%s (%d)", u->title, u->year) : g_strdup(u->title);
		HtmxNode *bdi = HTMX_NODE(htmx_bdi_new());

		ADD(bdi, axis_web_breakable(text));
		return bdi;
	}
	if (g_strcmp0(u->kind, "file") == 0 || g_strcmp0(u->kind, "movie") == 0) {
		const gchar *slash = u->rel_path != NULL ? strrchr(u->rel_path, '/') : NULL;

		return axis_web_browser_name_node(slash != NULL ? slash + 1 : u->rel_path);
	}
	return axis_web_browser_name_node(u->rel_path);
}

static gchar *
unit_kind_text(const AxisConversionRunUnit *u)
{
	if (g_strcmp0(u->kind, "series") == 0)
		return g_strdup("Series");
	if (g_strcmp0(u->kind, "folder") == 0)
		return g_strdup("Folder (taken as one series)");
	if (g_strcmp0(u->kind, "movie") == 0)
		return g_strdup("Movie");
	return g_strdup("File");
}

/* "23 of 62 episodes done" */
static gchar *
unit_progress(const AxisConversionRunUnit *u)
{
	gboolean series = g_strcmp0(u->kind, "series") == 0 || g_strcmp0(u->kind, "folder") == 0;

	if (u->files == 1)
		return g_strdup(u->done > 0 ? "Done" : u->asked > 0 ? "In flight" : u->failed > 0 ? "Failed" :
			u->skipped > 0 ? "Skipped" : u->removed ? "Taken out" : "Waiting");
	return g_strdup_printf("%d of %d %s done%s", u->done, u->files, series ? "episodes" : "files",
		u->asked > 0 ? ", one in flight" : "");
}

/* A file of a unit: its episode, or its name. */
static HtmxNode *
entry_name(
	const AxisConversionRunEntry *e,
	gboolean                      link
){
	const gchar *slash = e->rel_path != NULL ? strrchr(e->rel_path, '/') : NULL;
	HtmxSpan *span = htmx_span_new();

	if (e->season_number >= 0 && e->episode_number >= 0) {
		g_autofree gchar *code = g_strdup_printf("S%02dE%02d ", e->season_number, e->episode_number);

		ADD(span, htmx_strong_new_with_text(code));
	}
	if (link && e->file_id > 0) {
		g_autofree gchar *href = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, e->file_id);
		HtmxA *a = htmx_a_new_with_href(href);

		ADD(a, axis_web_browser_name_node(slash != NULL ? slash + 1 : e->rel_path));
		ADD(span, a);
	} else {
		ADD(span, axis_web_browser_name_node(slash != NULL ? slash + 1 : e->rel_path));
	}
	return HTMX_NODE(span);
}

static const gchar *
done_text(const gchar *key)
{
	if (g_strcmp0(key, "created") == 0)
		return "The run is made: its list is being made now (this page follows it). Nothing is converted until you "
			"start it.";
	if (g_strcmp0(key, "exists") == 0)
		return "Nothing new was made: this run, of the same selection with the same profile version, has not "
			"started yet. Start it, or cancel it before making another.";
	if (g_strcmp0(key, "started") == 0)
		return "The run is started: it asks for its first files within a minute.";
	if (g_strcmp0(key, "paused") == 0)
		return "The run is paused: it asks for nothing more; what is in flight finishes.";
	if (g_strcmp0(key, "resumed") == 0)
		return "The run goes on.";
	if (g_strcmp0(key, "cancelled") == 0)
		return "The run is cancelled: what waited for a worker or was being converted is given back; what was being "
			"checked or put in place finishes.";
	if (g_strcmp0(key, "replacing") == 0)
		return "From now on the run replaces originals, with the same list. The files it converted as trials are "
			"converted again, as replacements.";
	if (g_strcmp0(key, "limits") == 0)
		return "The limits are saved.";
	if (g_strcmp0(key, "removed") == 0)
		return "Taken out of the list.";
	if (g_strcmp0(key, "standing_off") == 0)
		return "Standing is switched off: the run takes no new file from now on. It converts the files that wait in its "
			"list, and ends when its list is done.";
	if (g_strcmp0(key, "confirmed") == 0)
		return "The new files are confirmed: the run converts them in turn, each replacing its original once every check "
			"passes.";
	if (g_strcmp0(key, "kept") == 0)
		return "The files Axis keeps are being added to the list (this page follows it): each is listed, or left out "
			"for another reason of its own. A file that is no longer in the library is not added, so fewer can be "
			"added than the row said. They stay kept. Nothing is converted until the run is started or resumed.";
	return NULL;
}

/* " / " between two links of the crumbs: a span, since a paragraph inside
 * the crumbs' paragraph ends it, and each link then stands on its own line. */
static HtmxNode *
crumb_separator(void)
{
	HtmxSpan *span = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(span), " / ");
	return HTMX_NODE(span);
}

static HtmxNode *
crumbs(gint64 run_id)
{
	HtmxP *p = htmx_p_new();

	ADD(p, axis_web_browser_link("/conversions", "Conversions"));
	ADD(p, crumb_separator());
	ADD(p, axis_web_browser_link("/conversions/runs", "Conversion runs"));
	if (run_id > 0) {
		g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run_id);
		g_autofree gchar *title = run_title(run_id);

		ADD(p, crumb_separator());
		ADD(p, axis_web_browser_link(href, title));
	}
	return HTMX_NODE(p);
}

static HtmxResponse *
error_page(
	HtmxRequest  *request,
	const GError *error
){
	guint status;

	if (error->domain != AXIS_CONVERSION_ERROR)
		return axis_web_internal_error(request, error);
	status = error->code == AXIS_CONVERSION_ERROR_NOT_FOUND ? 404 : error->code == AXIS_CONVERSION_ERROR_BUSY ? 503 :
		409;
	return axis_web_error_respond(request, status, "Not done", error->message);
}

static HtmxResponse *
fragment_response(HtmxNode *node)
{
	HtmxResponse *response = htmx_response_new();
	g_autofree gchar *markup = NULL;

	axis_web_table_apply_roles(node);
	markup = htmx_element_render(HTMX_ELEMENT(node));
	htmx_response_set_content(response, markup);
	htmx_response_set_content_type(response, "text/html; charset=utf-8");
	htmx_response_add_header(response, "Vary", "HX-Request, HX-History-Restore-Request");
	g_object_unref(node);
	return response;
}

static gboolean
query_number(
	HtmxRequest *request,
	const gchar *name,
	gint64      *value
){
	const gchar *text = htmx_request_get_query_param(request, name);
	guint64 n = 0;

	*value = 0;
	if (text == NULL || text[0] == '\0')
		return TRUE;
	if (!g_ascii_string_to_unsigned(text, 10, 0, (guint64)G_MAXINT64, &n, NULL))
		return FALSE;
	*value = (gint64)n;
	return TRUE;
}

/* ── The runs ───────────────────────────────────────────────────── */

typedef struct
{
	GPtrArray *runs;
	GError    *error;
} ListWork;

static void
list_work_free(gpointer data)
{
	ListWork *work = data;

	g_clear_pointer(&work->runs, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
list_run(
	AxisWebRuns *self,
	gpointer     data
){
	ListWork *work = data;

	axis_conversion_runs_list(self->runs, RUNS_LIMIT, &work->runs, &work->error);
}

static HtmxResponse *
list_done(
	AxisWebRuns *self,
	HtmxRequest *request,
	gpointer     data
){
	static const AxisWebColumn columns[] = {
		{ "Run", AXIS_WEB_COL_NAME },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Conversion profile", AXIS_WEB_COL_TEXT },
		{ "Trials or replacements", AXIS_WEB_COL_TEXT },
		{ "Files done", AXIS_WEB_COL_NUMBER },
		{ "Size after (files done)", AXIS_WEB_COL_SIZE },
		{ "Made", AXIS_WEB_COL_DATE },
		{ NULL, 0 }
	};
	ListWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *card;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	ADD(content, crumbs(0));
	ADD(content, heading(1, "Conversion runs"));
	ADD(content, axis_web_page_intro("A conversion run works through a list of a library's files for you: the files "
		"that would save the most come first, and a series is kept together so that it is finished as a whole. It "
		"converts one file at a time, each an ordinary conversion with its ten checks, first as trials and, once you "
		"have proven the profile, replacing originals."));
	{
		HtmxNode *paused = axis_web_conversions_paused_notice(request, axis_conversion_runs_get_conversions(self->runs));

		if (paused != NULL)
			ADD(content, paused);
	}
	{
		HtmxA *a = htmx_a_new_with_href("/conversions/runs/new");

		htmx_element_add_class(HTMX_ELEMENT(a), "button");
		htmx_element_add_class(HTMX_ELEMENT(a), "button-primary");
		htmx_node_set_text_content(HTMX_NODE(a), "Plan a conversion run");
		ADD(content, a);
	}
	card = axis_web_storage_card("Every run");
	if (work->runs->len == 0) {
		ADD(card, axis_web_storage_text("help", "There is no conversion run yet. Plan one with Plan a "
			"conversion run above."));
	} else {
		HtmxNode *table = axis_web_table_new("conversion-runs", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < work->runs->len; i++) {
			const AxisConversionRunInfo *r = g_ptr_array_index(work->runs, i);
			g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, r->id);
			g_autofree gchar *name = g_strdup_printf("Run %" G_GINT64_FORMAT ": %s", r->id, r->scope_text);
			g_autofree gchar *profile = g_strdup_printf("%s, version %d", r->profile_name, r->revision_number);
			g_autofree gchar *done = g_strdup_printf("%" G_GINT64_FORMAT " of %" G_GINT64_FORMAT, r->done,
				r->waiting + r->asked + r->done + r->skipped + r->failed);
			g_autofree gchar *made = axis_web_format_time(r->created_us, "");
			HtmxTr *row = htmx_tr_new();

			ADD(row, cell_node(link_text(href, name)));
			if (r->standing) {
				HtmxSpan *state = htmx_span_new();

				ADD(state, state_badge(r->state));
				ADD(state, htmx_small_new_with_text(" Standing"));
				ADD(row, cell_node(HTMX_NODE(state)));
			} else {
				ADD(row, cell_node(state_badge(r->state)));
			}
			ADD(row, cell_text(profile));
			ADD(row, cell_text(g_strcmp0(r->outcome, "replace") == 0 ? "Replaces originals" : "Trials"));
			ADD(row, cell_text(done));
			ADD(row, cell_size(r->done_after));
			ADD(row, cell_text(made));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	ADD(content, card);
	return axis_web_page_respond(request, "Conversion runs", HTMX_NODE(content));
}

static HtmxResponse *
handle_list(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return dispatch(user_data, request, list_run, list_done, g_new0(ListWork, 1), list_work_free);
}

/* ── Planning a run ─────────────────────────────────────────────── */

typedef struct
{
	GPtrArray *roots;	/* AxisRootInfo */
	GPtrArray *series;	/* AxisConversionRunSeries */
	GPtrArray *revisions;	/* AxisProfileRevision */
	AxisConversionRunKeptCounts kept;
	/* Planned from a disk's page (disk-space-view): the disk whose movie, TV
	 * and other library folders are ticked (0: none), and it as Axis knows
	 * it (NULL when there is no such disk). */
	gint64          volume_id;
	AxisVolumeInfo *volume;
	GError    *error;
} PlanWork;

static void
plan_work_free(gpointer data)
{
	PlanWork *work = data;

	g_clear_pointer(&work->roots, g_ptr_array_unref);
	g_clear_pointer(&work->series, g_ptr_array_unref);
	g_clear_pointer(&work->revisions, g_ptr_array_unref);
	g_clear_pointer(&work->volume, axis_volume_info_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
plan_run(
	AxisWebRuns *self,
	gpointer     data
){
	PlanWork *work = data;
	AxisConversions *conversions = axis_conversion_runs_get_conversions(self->runs);

	if (!axis_storage_list_roots(axis_conversions_get_storage(conversions), 0, &work->roots, &work->error))
		return;
	if (work->volume_id > 0)
		work->volume = axis_storage_get_volume(axis_conversions_get_storage(conversions), work->volume_id);
	if (!axis_conversion_runs_series_on_disk(self->runs, 5000, &work->series, &work->error))
		return;
	if (!axis_conversion_runs_kept_counts(self->runs, &work->kept, &work->error))
		return;
	axis_conversions_offer(conversions, &work->revisions, &work->error);
}

/* A library folder a run can look at: movies, TV or other videos. */
static gboolean
is_video_root(const AxisRootInfo *root)
{
	return root->media_type == AXIS_MEDIA_MOVIES || root->media_type == AXIS_MEDIA_TV ||
		root->media_type == AXIS_MEDIA_OTHER;
}

static HtmxNode *
radio(
	const gchar *name,
	const gchar *value,
	const gchar *text,
	gboolean     checked
){
	HtmxDiv *div = htmx_div_new();
	HtmxInput *input = htmx_input_new(HTMX_INPUT_RADIO);
	g_autofree gchar *id = g_strdup_printf("run-%s-%s", name, value);
	HtmxLabel *label = htmx_label_new_for(id);

	htmx_element_add_class(HTMX_ELEMENT(div), "field-check");
	htmx_input_set_name(input, name);
	htmx_input_set_value(input, value);
	htmx_element_set_id(HTMX_ELEMENT(input), id);
	if (checked)
		htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(label), text);
	ADD(div, input);
	ADD(div, label);
	return HTMX_NODE(div);
}

static HtmxNode *
fieldset(const gchar *legend)
{
	HtmxFieldset *set = htmx_fieldset_new();

	htmx_element_add_class(HTMX_ELEMENT(set), "profile-group");
	ADD(set, htmx_legend_new_with_text(legend));
	return HTMX_NODE(set);
}

/* What an order does, in a sentence for its choice. */
static const gchar *
order_help(AxisConversionRunOrder order)
{
	switch (order) {
	case AXIS_CONVERSION_RUN_FULLEST_VOLUME:
		return "The fullest disk first: the files on the disk with the least free space come first, the largest "
			"estimated saving first on that disk, then the next fullest disk. A series counts as on the disk that holds "
			"most of it. A disk too full to hold one converted file beside its original (less free than the file and "
			"the free-space floor of Settings) cannot be started on: its files wait, the run converts the other disks' "
			"files, and the space table says which disk that is.";
	case AXIS_CONVERSION_RUN_BY_SIZE:
		return "The largest first: the largest movies and series, by their size now, come first.";
	default:
		return "The largest estimated saving first: the movies and series that would save the most space come first.";
	}
}

static HtmxNode *
order_radio(
	AxisConversionRunOrder order,
	gboolean               checked
){
	return radio("order", axis_conversion_run_order_to_string(order), order_help(order), checked);
}

/* How a list is ranked, for the sentence over it. */
static const gchar *
ranked_text(AxisConversionRunOrder order)
{
	switch (order) {
	case AXIS_CONVERSION_RUN_FULLEST_VOLUME:
		return "Ranked by disk, the disk with the least free space when the list was made first, and on each disk by "
			"estimated saving, the largest first";
	case AXIS_CONVERSION_RUN_BY_SIZE:
		return "Ranked by size now, the largest first";
	default:
		return "Ranked by estimated saving, the largest first";
	}
}

/* Where the list's estimates came from, in a sentence. */
static gchar *
corrected_text(const AxisConversionRunInfo *info)
{
	if (info->corrected <= 0)
		return g_strdup_printf("Each estimate is the model's: either this list was made before runs kept the results "
			"of their files, or fewer than %d files of each kind (encoder, codec, picture size and bitrate) had been "
			"converted with this version by a run when it was made, so none could be corrected from results.",
			AXIS_CONVERSION_RUN_CORRECTION_FLOOR);
	return g_strdup_printf("%" G_GINT64_FORMAT " of the %" G_GINT64_FORMAT " estimates are corrected from the results "
		"of files of the same kind (encoder, codec, picture size and bitrate) already converted with this version, where there "
		"were at least %d; the others are the model's. The order follows the corrected figures.", info->corrected,
		info->files, AXIS_CONVERSION_RUN_CORRECTION_FLOOR);
}

#define STANDING_LABEL "Keep this run standing: convert the files that arrive later too"
#define STANDING_HELP "A standing run does not end when its list is done. It waits, and takes each movie or episode " \
	"that arrives later in the library folders it looks at now (not in a folder added later), imported by Axis or " \
	"found by a scan, decided by the same rules as its list: once its import and any step by hand on it are over, no " \
	"file it replaced can still be put back, and it has been in the library for the time Settings give (\"Before a " \
	"standing run takes a new file, wait\", two days by default). When many files arrive at once, it waits for you " \
	"to read them. A standing run needs a proven profile version and replaces originals once you start it. One " \
	"standing run takes the new files of each kind of library folder (movie, TV, other). You can switch standing " \
	"off on the run's page at any time; you cannot switch it on later."

static HtmxResponse *
plan_done(
	AxisWebRuns *self,
	HtmxRequest *request,
	gpointer     data
){
	PlanWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	HtmxNode *card;
	HtmxNode *form;
	HtmxNode *set;
	guint video_roots = 0;
	guint on_disk = 0;
	gboolean too_many = FALSE;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	/* From a disk's page: the disk's movie, TV and other library folders are
	 * ticked, and "The library folders ticked below" is chosen. */
	for (i = 0; work->volume != NULL && work->roots != NULL && i < work->roots->len; i++) {
		const AxisRootInfo *root = g_ptr_array_index(work->roots, i);

		if (root->volume_id == work->volume->id && is_video_root(root))
			on_disk++;
	}
	/* A run takes at most 64 library folders: past that, nothing is ticked,
	 * as a post of them all would be refused. */
	too_many = on_disk > 64;
	ADD(content, crumbs(0));
	ADD(content, heading(1, "Plan a conversion run"));
	ADD(content, axis_web_page_intro("Choose what to look at, the profile to convert with and the order. Axis then "
		"makes the list: every file the profile would convert, in that order, a series kept together, and every file "
		"left out with its reason. Nothing is converted until you have looked at the list and started the run."));
	if (work->volume != NULL) {
		g_autofree gchar *text = too_many ?
			g_strdup_printf("Disk %s has %u movie, TV and other library folders, and a run takes at most 64, so "
				"nothing is ticked. Tick the folders to look at below, or choose every movie or TV library folder.",
				work->volume->name, on_disk) :
			on_disk > 0 ?
			g_strdup_printf("To save space on disk %s, its %s ticked below. Choose the profile and the order, then "
				"select Make the list.", work->volume->name, on_disk == 1 ? "library folder is" :
				"library folders are") :
			g_strdup_printf("Disk %s has no movie, TV or other library folder, so nothing is ticked for it.",
				work->volume->name);

		ADD(content, axis_web_storage_text(on_disk > 0 && !too_many ? "notice notice-ok" : "notice notice-warning", text));
	}
	card = axis_web_storage_card("Files and conversion profile for the run");
	form = axis_web_auth_post_form(request, "/conversions/runs");
	htmx_element_add_class(HTMX_ELEMENT(form), "film-form");

	set = fieldset("Which files");
	ADD(set, radio("scope", "movies", "Every movie library folder", on_disk == 0 || too_many));
	ADD(set, radio("scope", "tv", "Every TV library folder", FALSE));
	ADD(set, radio("scope", "roots", "The library folders ticked below", on_disk > 0 && !too_many));
	for (i = 0; work->roots != NULL && i < work->roots->len; i++) {
		const AxisRootInfo *root = g_ptr_array_index(work->roots, i);
		g_autofree gchar *id = g_strdup_printf("run-root-%" G_GINT64_FORMAT, root->id);
		g_autofree gchar *name = g_strdup_printf("root_%" G_GINT64_FORMAT, root->id);
		g_autofree gchar *text = g_strdup_printf("%s (%s)", root->name, axis_media_type_label(root->media_type));

		if (!is_video_root(root))
			continue;
		video_roots++;
		ADD(set, axis_web_storage_checkbox_full(id, text, name, FALSE, on_disk > 0 && !too_many &&
			root->volume_id == work->volume->id));
	}
	if (video_roots == 0)
		ADD(set, axis_web_storage_text("help", "There is no movie, TV or other video library folder "
			"yet. Add one under Media management, Storage."));
	ADD(set, radio("scope", "series", "One series (choose it below)", FALSE));
	if (work->series != NULL && work->series->len > 0) {
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("run-series");
		HtmxSelect *select = htmx_select_new_with_name("series");

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Series on disk");
		htmx_element_set_id(HTMX_ELEMENT(select), "run-series");
		for (i = 0; i < work->series->len; i++) {
			const AxisConversionRunSeries *s = g_ptr_array_index(work->series, i);
			g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, s->title_id);
			g_autofree gchar *text = s->year > 0 ? g_strdup_printf("%s (%d)", s->title, s->year) : g_strdup(s->title);

			ADD(select, htmx_option_new_with_value(value, text));
		}
		ADD(field, label);
		ADD(field, select);
		ADD(set, field);
	} else {
		ADD(set, axis_web_storage_text("help", "No series on disk is identified yet. Identify your TV "
			"library folder under Media management, Identify."));
	}
	ADD(form, set);

	/* Off unless ticked: the run then lists the files Axis keeps as well.  It
	 * sits beside the choice of files, with what is at stake in numbers. */
	set = fieldset("Files Axis keeps");
	{
		const AxisConversionRunKeptCounts *k = &work->kept;
		gint64 total = k->movies + k->tv;
		gint64 kept = k->movies_kept + k->tv_kept;

		if (k->movies_kept > 0) {
			g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " of your %" G_GINT64_FORMAT " film%s %s kept "
				"by hand. Without this tick the run skips "
				"them.", k->movies_kept, k->movies, k->movies == 1 ? "" : "s", k->movies_kept == 1 ? "is" : "are");

			ADD(set, axis_web_storage_text("help", text));
		}
		if (k->tv_kept > 0) {
			g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " of your %" G_GINT64_FORMAT " TV file%s %s "
				"kept by hand. Without this tick the run skips them.", k->tv_kept, k->tv, k->tv == 1 ? "" : "s",
				k->tv_kept == 1 ? "is" : "are");

			ADD(set, axis_web_storage_text("help", text));
		}
		if (kept == 0)
			ADD(set, axis_web_storage_text("help", "None of your movie or TV files is kept now."));
		if (kept * 2 > total)
			ADD(set, axis_web_storage_text("notice notice-warning", "More than half of your files are kept, so a run "
				"planned without this tick lists little. Tick the box to include them: a kept file is converted in "
				"place and stays kept."));
	}
	ADD(set, axis_web_storage_checkbox("run-convert-kept", AXIS_WEB_CONVERT_KEPT_LABEL, "convert_kept", FALSE));
	ADD(set, axis_web_storage_text("help", AXIS_WEB_CONVERT_KEPT_HELP " Files are kept when you keep them by hand; "
		"files brought over from Radarr or Sonarr are not kept, and a run lists them like any other. Without this, a "
		"run leaves kept files out; you can still add them from the run's page."));
	ADD(form, set);

	set = fieldset("Conversion profile");
	if (work->revisions != NULL && work->revisions->len > 0) {
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("run-revision");
		HtmxSelect *select = htmx_select_new_with_name("revision");

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Convert with");
		htmx_element_set_id(HTMX_ELEMENT(select), "run-revision");
		for (i = 0; i < work->revisions->len; i++) {
			const AxisProfileRevision *r = g_ptr_array_index(work->revisions, i);
			g_autofree gchar *value = g_strdup_printf("%" G_GINT64_FORMAT, r->id);
			g_autofree gchar *text = g_strdup_printf("%s (%s)", r->name, axis_profile_revision_is_unlocked(r) ?
				"proven" : "locked: trials only");

			ADD(select, htmx_option_new_with_value(value, text));
		}
		ADD(field, label);
		ADD(field, select);
		ADD(set, field);
		ADD(set, axis_web_storage_text("help", "With a locked profile the run makes trials until enough have passed to "
			"prove it; then you play them, prove it, and switch the run to replacing originals, with the same list."));
	} else {
		ADD(set, axis_web_storage_text("help", "There is no usable video conversion profile. Copy a "
			"built-in one under Conversion profiles."));
	}
	ADD(form, set);

	set = fieldset("Order of the list");
	ADD(set, order_radio(AXIS_CONVERSION_RUN_BY_SAVING, TRUE));
	ADD(set, order_radio(AXIS_CONVERSION_RUN_FULLEST_VOLUME, FALSE));
	ADD(set, order_radio(AXIS_CONVERSION_RUN_BY_SIZE, FALSE));
	ADD(set, axis_web_storage_text("help", "The order is kept with the run, and does not change once the list is "
		"made: a series is always converted whole, in episode order. To try another order, plan the run again."));
	ADD(form, set);

	/* Off unless ticked: the run ends when its list is done. */
	set = fieldset("Files that arrive later");
	ADD(set, axis_web_storage_checkbox("run-standing", STANDING_LABEL, "standing", FALSE));
	ADD(set, axis_web_storage_text("help", STANDING_HELP));
	ADD(form, set);

	ADD(form, axis_web_auth_button("Make the list", "button-primary"));
	ADD(card, form);
	ADD(content, card);
	return axis_web_page_respond(request, "Plan a conversion run", HTMX_NODE(content));
}

static HtmxResponse *
handle_new(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	PlanWork *work = g_new0(PlanWork, 1);
	const gchar *volume = htmx_request_get_query_param(request, "volume");
	guint64 id = 0;

	/* ?volume=N from a disk's page; anything that is not a number is no
	 * disk. */
	if (volume != NULL && g_ascii_string_to_unsigned(volume, 10, 1, (guint64)G_MAXINT64, &id, NULL))
		work->volume_id = (gint64)id;
	return dispatch(user_data, request, plan_run, plan_done, work, plan_work_free);
}

typedef struct
{
	AxisConversionRunScope  scope;
	GArray                 *roots;
	gint64                  title_id;
	gint64                  revision_id;
	gboolean                convert_kept;	/* the tick "Also convert files Axis keeps" */
	AxisConversionRunOrder  order;
	gboolean                standing;	/* the tick "Keep this run standing" */
	gchar                  *user;
	gint64                  run_id;
	gboolean                created;
	GError                 *error;
} CreateWork;

static void
create_work_free(gpointer data)
{
	CreateWork *work = data;

	if (work->roots != NULL)
		g_array_unref(work->roots);
	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

static void
create_run(
	AxisWebRuns *self,
	gpointer     data
){
	CreateWork *work = data;

	axis_conversion_runs_plan(self->runs, work->scope, (const gint64 *)work->roots->data, work->roots->len,
		work->title_id, work->revision_id, work->convert_kept, work->order, work->standing, work->user, &work->run_id,
		&work->created, &work->error);
}

static HtmxResponse *
create_done(
	AxisWebRuns *self,
	HtmxRequest *request,
	gpointer     data
){
	CreateWork *work = data;
	g_autofree gchar *location = NULL;

	if (work->error != NULL)
		return error_page(request, work->error);
	/* A second click gets the run the first made (add-activity-feedback). */
	if (!work->created) {
		location = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, work->run_id);
		return axis_web_place_redirect(request, location, "exists", "run-controls");
	}
	axis_web_storage_audit(request, "conversion run %" G_GINT64_FORMAT " made, ordered: %s%s%s", work->run_id,
		axis_conversion_run_order_to_string(work->order),
		work->convert_kept ? ", also converting the files Axis keeps" : "", work->standing ? ", standing" : "");
	location = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "?done=created", work->run_id);
	return axis_web_auth_redirect(request, location);
}

static gboolean
form_id(
	HtmxRequest *request,
	const gchar *name,
	gint64      *value
){
	guint64 n = 0;

	*value = 0;
	if (!axis_web_storage_form_u64(request, name, &n) || n == 0 || n > (guint64)G_MAXINT64)
		return FALSE;
	*value = (gint64)n;
	return TRUE;
}

static HtmxResponse *
handle_create(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	CreateWork *work = g_new0(CreateWork, 1);
	GHashTable *form = htmx_request_get_form_data(request);

	work->roots = g_array_new(FALSE, FALSE, sizeof(gint64));
	if (!axis_conversion_run_scope_from_string(htmx_request_get_form_value(request, "scope"), &work->scope) ||
	    !form_id(request, "revision", &work->revision_id)) {
		create_work_free(work);
		return axis_web_error_respond(request, 400, "Not done", "Choose what to look at and a profile.");
	}
	if (work->scope == AXIS_CONVERSION_RUN_ROOTS && form != NULL) {
		GHashTableIter iter;
		gpointer key;
		gpointer value;

		g_hash_table_iter_init(&iter, form);
		while (g_hash_table_iter_next(&iter, &key, &value)) {
			guint64 id = 0;

			if (g_str_has_prefix(key, "root_") && g_strcmp0(value, "yes") == 0 &&
			    g_ascii_string_to_unsigned((const gchar *)key + strlen("root_"), 10, 1, (guint64)G_MAXINT64, &id, NULL)) {
				gint64 root = (gint64)id;

				g_array_append_val(work->roots, root);
			}
		}
		if (work->roots->len == 0) {
			create_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "Tick at least one library folder.");
		}
	}
	if (work->scope == AXIS_CONVERSION_RUN_SERIES && !form_id(request, "series", &work->title_id)) {
		create_work_free(work);
		return axis_web_error_respond(request, 400, "Not done", "Choose a series.");
	}
	/* Only an explicit tick: anything else is no choice. */
	work->convert_kept = axis_web_storage_form_yes(request, "convert_kept");
	work->standing = axis_web_storage_form_yes(request, "standing");
	/* No order is the default; one that is none of the three is refused. */
	{
		const gchar *order = htmx_request_get_form_value(request, "order");

		work->order = AXIS_CONVERSION_RUN_BY_SAVING;
		if (order != NULL && order[0] != '\0' && !axis_conversion_run_order_from_string(order, &work->order)) {
			create_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "Choose one of the orders offered.");
		}
	}
	work->user = g_strdup(axis_web_request_get_username(request));
	return dispatch(user_data, request, create_run, create_done, work, create_work_free);
}

/* ── A run ──────────────────────────────────────────────────────── */

typedef struct
{
	gint64                 id;
	gint                   after;
	gboolean               status_only;
	AxisConversionRunInfo *info;
	GPtrArray             *units;
	gboolean               more;
	GPtrArray             *reasons;
	GPtrArray             *skips;	/* the files skipped as the run went, by reason */
	GPtrArray             *in_flight;
	GPtrArray             *recent;
	GPtrArray             *held;	/* the files a run held for a person waits for */
	gboolean               held_more;
	AxisConversionRunProjection *projection;
	GError                *error;
} RunWork;

static void
run_work_free(gpointer data)
{
	RunWork *work = data;

	axis_conversion_run_info_free(work->info);
	g_clear_pointer(&work->units, g_ptr_array_unref);
	g_clear_pointer(&work->reasons, g_ptr_array_unref);
	g_clear_pointer(&work->skips, g_ptr_array_unref);
	g_clear_pointer(&work->in_flight, g_ptr_array_unref);
	g_clear_pointer(&work->recent, g_ptr_array_unref);
	g_clear_pointer(&work->held, g_ptr_array_unref);
	axis_conversion_run_projection_free(work->projection);
	g_clear_error(&work->error);
	g_free(work);
}

static void
run_read(
	AxisWebRuns *self,
	gpointer     data
){
	RunWork *work = data;

	if (!axis_conversion_runs_get(self->runs, work->id, &work->info, &work->error))
		return;
	if (!axis_conversion_runs_in_flight(self->runs, work->id, &work->in_flight, &work->error))
		return;
	if (work->status_only)
		return;
	if (!axis_conversion_runs_units(self->runs, work->id, work->after, AXIS_CONVERSION_RUN_PAGE, &work->units,
	        &work->more, &work->error))
		return;
	if (!axis_conversion_runs_reasons(self->runs, work->id, &work->reasons, &work->skips, &work->error))
		return;
	if (!axis_conversion_runs_recent(self->runs, work->id, RECENT, &work->recent, &work->error))
		return;
	/* Held for the files one look found at once: they are read here. */
	if (work->info->held_from > 0 && !axis_conversion_runs_held(self->runs, work->id, HELD_PAGE, &work->held,
	        &work->held_more, &work->error))
		return;
	axis_conversion_runs_projection(self->runs, work->id, &work->projection, &work->error);
}

/* "about 1.2 TiB, from 3.4 TiB to 2.2 TiB" */
static gchar *
saving_sentence(
	gint64 before,
	gint64 after
){
	g_autofree gchar *saving = size_text(before - after);
	g_autofree gchar *from = size_text(before);
	g_autofree gchar *to = size_text(after);

	return g_strdup_printf("%s (from %s to %s)", saving, from, to);
}

static gchar *
duration_text(gint64 seconds)
{
	if (seconds % 86400 == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT " day%s", seconds / 86400, seconds == 86400 ? "" : "s");
	if (seconds % 3600 == 0)
		return g_strdup_printf("%" G_GINT64_FORMAT " hour%s", seconds / 3600, seconds == 3600 ? "" : "s");
	return g_strdup_printf("%" G_GINT64_FORMAT " minutes", MAX(seconds / 60, 1));
}

/* The files settled (done, skipped or failed) of the files within the run's
 * caps (of the whole list when it has none), as a bar with its words. */
static HtmxNode *
files_bar(const AxisConversionRunInfo *info)
{
	gint64 listed = info->waiting + info->asked + info->done + info->skipped + info->failed;
	gboolean capped = (info->cap_files > 0 || info->cap_bytes > 0) && info->cap_files_in > 0;
	gint64 of = capped ? MIN(info->cap_files_in, listed) : listed;
	gint64 settled = MIN(info->done + info->skipped + info->failed, of);
	g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " of %" G_GINT64_FORMAT " files %s (%d%%)", settled, of,
		capped ? "within its caps settled" : "settled", of > 0 ? (gint)(settled * 100 / of) : 0);

	return axis_web_conversions_bar((gdouble)settled, (gdouble)of, text);
}

/* The saving estimated for the files within the run's caps (of the whole
 * list when it has none). */
static gint64
run_estimate(
	const AxisConversionRunInfo *info,
	gboolean                    *capped
){
	*capped = info->cap_files > 0 || info->cap_bytes > 0;
	return *capped ? info->cap_bytes_in - info->cap_mid_in : info->bytes - info->mid;
}

/* What the files done saved, from what size to what size. */
static gchar *
saved_text(const AxisConversionRunInfo *info)
{
	g_autofree gchar *real = saving_sentence(info->done_before, info->done_after);

	return g_strdup_printf("%s%s", g_strcmp0(info->outcome, "replace") == 0 || info->done_trials == 0 ? "" :
		"(as trials, nothing replaced) ", real);
}

/* The bytes saved so far against the saving estimated for the files within
 * the caps; NULL while nothing is done or nothing is estimated. */
static HtmxNode *
saved_bar(const AxisConversionRunInfo *info)
{
	gboolean capped;
	gint64 estimate = run_estimate(info, &capped);
	gint64 saved = MAX(info->done_before - info->done_after, 0);
	gint64 part = MIN(saved, estimate);
	g_autofree gchar *saved_text = NULL;
	g_autofree gchar *estimate_text = NULL;
	g_autofree gchar *text = NULL;
	gint percent;

	if (info->done <= 0 || estimate <= 0)
		return NULL;
	/* In whole percents, without a product that a gint64 cannot hold. */
	percent = (gint)(part > G_MAXINT64 / 100 ? part / (estimate / 100) : part * 100 / estimate);
	saved_text = size_text(saved);
	estimate_text = size_text(estimate);
	text = g_strdup_printf("%s saved of about %s estimated%s%s", saved_text, estimate_text,
		capped ? " within its caps" : "", g_strcmp0(info->outcome, "replace") == 0 || info->done_trials == 0 ?
		"" : " (as trials, nothing replaced)");
	/* As a percent: the sizes are too long for a bar's value to carry. */
	return axis_web_conversions_bar((gdouble)percent, 100.0, text);
}

/* What a run is doing, as a badge.  One that is on but asks for nothing now
 * (conversion work is paused, no worker, outside its hours) is waiting, not
 * running: why_text() says for what. */
static HtmxNode *
run_badge(const AxisConversionRunInfo *info)
{
	if ((g_strcmp0(info->state, "running") == 0 && info->wait_text != NULL) ||
	    (g_strcmp0(info->state, "idle") == 0 && info->waiting_in > 0))
		return axis_web_browser_badge("Waiting", "badge-warn");
	return state_badge(info->state);
}

/* Why a run that is paused or waits does, and since when in *@since_us (0:
 * not known); NULL for a run that does neither.  A run whose standing was
 * switched off with files left, idle until it can convert them, says what it
 * waits for too. */
static gchar *
why_text(
	const AxisConversionRunInfo *info,
	gint64                      *since_us
){
	gboolean idle = g_strcmp0(info->state, "idle") == 0;

	*since_us = 0;
	if (g_strcmp0(info->state, "paused") == 0 && info->pause_text != NULL) {
		*since_us = info->paused_us;
		return g_strcmp0(info->pause_code, "person") == 0 || g_strcmp0(info->pause_code, "added") == 0 ?
			g_strdup(info->pause_text) : g_strdup_printf("The run paused itself. %s", info->pause_text);
	}
	if (g_strcmp0(info->state, "running") == 0 && info->wait_text != NULL) {
		*since_us = info->wait_us;
		return g_strdup_printf("Waiting: %s", info->wait_text);
	}
	if (idle && info->waiting_in > 0) {
		g_autofree gchar *files = g_strdup_printf("%" G_GINT64_FORMAT " file%s wait%s to be converted", info->waiting_in,
			info->waiting_in == 1 ? "" : "s", info->waiting_in == 1 ? "s" : "");

		if (info->other_running > 0)
			return g_strdup_printf("%s: conversion run %" G_GINT64_FORMAT " is running, and this one goes on by itself "
				"when that one is done or paused.", files, info->other_running);
		if (info->wait_text == NULL)
			return g_strdup_printf("%s: the run goes on by itself within a minute.", files);
		*since_us = info->wait_us;
		return g_strdup_printf("%s, and the run waits without holding the place of the one run that converts: %s", files,
			info->wait_text);
	}
	if (idle && info->standing)
		return g_strdup("Waiting for new files: every file of its list is done or was skipped. The run takes the files "
			"that arrive in its library folders and converts them in turn; until then it asks a worker for nothing.");
	return NULL;
}

/* A standing run: its last look for new files, what it took since its list
 * was made, and the library folders it does not cover. */
static void
standing_facts(
	HtmxNode                    *facts,
	const AxisConversionRunInfo *info
){
	gboolean live = g_strcmp0(info->state, "idle") == 0 || g_strcmp0(info->state, "running") == 0 || g_strcmp0(info->state, "paused") == 0;

	if (!info->standing || !live)
		return;
	if (info->looked_us <= 0) {
		axis_web_browser_fact(facts, "New files", "Not looked for yet: the run looks every 15 minutes once it is started, "
			"and after each import.");
	} else {
		g_autofree gchar *when = axis_web_format_time(info->looked_us, "");
		g_autofree gchar *until = info->quiet_until_us > 0 ? axis_web_format_time(info->quiet_until_us, "") : NULL;
		g_autofree gchar *quiet = info->looked_quiet > 0 ? g_strdup_printf("; %" G_GINT64_FORMAT " wait%s for the time a "
			"new file is left alone after it arrives%s%s", info->looked_quiet, info->looked_quiet == 1 ? "s" : "",
			until != NULL ? " (the first can be taken from " : "", until != NULL ? until : "") : g_strdup("");
		g_autofree gchar *held = info->looked_held > 0 ? g_strdup_printf("; %" G_GINT64_FORMAT " wait%s for an import or "
			"a step by hand to be over, for a file it replaced to leave the recycle folder, for another conversion of "
			"%s to end, or to be probed or identified", info->looked_held, info->looked_held == 1 ? "s" : "",
			info->looked_held == 1 ? "it" : "them") : g_strdup("");
		g_autofree gchar *text = g_strdup_printf("Last looked %s: %" G_GINT64_FORMAT " added to the list%s%s%s.", when,
			info->looked_added, quiet, until != NULL && info->looked_quiet > 0 ? ")" : "", held);

		axis_web_browser_fact(facts, "New files", text);
	}
	{
		g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " file%s added since its list was made, %"
			G_GINT64_FORMAT " of them converted", info->added, info->added == 1 ? "" : "s", info->added_done);

		axis_web_browser_fact(facts, "Taken in later", text);
	}
	/* A library folder added after the run was planned is not taken whole,
	 * unread. */
	if (info->uncovered != NULL) {
		g_autofree gchar *text = g_strdup_printf("%s: added after this run was planned, so it takes none of their files "
			"(no one has read a list of them). A new run is planned for them: Plan a run, with the library folders "
			"ticked.", info->uncovered);

		axis_web_browser_fact(facts, "Library folders it does not cover", text);
	}
}

static HtmxNode *
entries_table(
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	GPtrArray                   *entries,
	const gchar                 *kind,
	gboolean                     removable,
	AxisWebNotice               *placed
);

/* The files one look found at once, which a run held for a person waits
 * for: listed, each with Take out, and one button that confirms them. */
static HtmxNode *
held_card(
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	GPtrArray                   *held,
	gboolean                     more,
	AxisWebNotice               *placed
){
	HtmxNode *card = axis_web_storage_card("New files to read before they are converted");
	g_autofree gchar *action = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/confirm-added", info->id);
	HtmxNode *form = axis_web_auth_post_form(request, action);
	g_autofree gchar *label = g_strdup_printf("Convert %s, replacing %s", held->len == 1 ? "this file" : "these files",
		held->len == 1 ? "its original" : "their originals");

	htmx_element_set_id(HTMX_ELEMENT(card), "run-held");
	axis_web_notice_put(placed, card, "run-held");
	ADD(card, axis_web_storage_text("help", "One look found these files at once, more than Settings let a standing run "
		"take unread (\"Hold new files for a person when more arrive at once than\"). Nothing of the run is converted "
		"until you confirm them: take out what you do not want converted, then confirm the rest. Each replaces its "
		"original once every check passes."));
	if (more) {
		g_autofree gchar *text = g_strdup_printf("The first %u are shown; the others are in the list below, after every "
			"file there was.", held->len);

		ADD(card, axis_web_storage_text("notice", text));
	}
	ADD(card, entries_table(request, info, held, "conversion-run-held", TRUE, placed));
	ADD(form, axis_web_auth_button(label, "button-danger"));
	ADD(card, form);
	return card;
}

/* How far the list of a run that is being listed is, and its label. */
static gchar *
list_text(const AxisConversionRunInfo *info)
{
	return g_strdup_printf("%s%s%s", g_strcmp0(info->list_job_state, "running") == 0 ? "Being made" :
		"Waiting for its turn", info->list_message != NULL ? ": " : "", info->list_message != NULL ?
		info->list_message : "");
}

#define LIST_LABEL(info) ((info)->relist_state != NULL ? "Adding the files Axis keeps" : "List of files")

/* Where the run is and why: the block the page polls. */
static HtmxNode *
status_block(
	const AxisConversionRunInfo *info,
	GPtrArray                   *in_flight
){
	HtmxDiv *block = htmx_div_new();
	HtmxNode *card = axis_web_storage_card("Progress of this run");
	HtmxNode *facts = axis_web_browser_facts_new();
	gboolean live = g_strcmp0(info->state, "listing") == 0 || g_strcmp0(info->state, "running") == 0 ||
		(g_strcmp0(info->state, "paused") == 0 && info->asked > 0) || info->asked > 0;
	gint64 listed = info->waiting + info->asked + info->done + info->skipped + info->failed;
	gint64 since = 0;
	g_autofree gchar *why = why_text(info, &since);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(block), "run-status");
	if (live) {
		g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/status", info->id);

		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-get", href);
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-trigger", STATUS_POLL);
		htmx_element_set_attribute(HTMX_ELEMENT(block), "hx-swap", "outerHTML");
	}
	axis_web_browser_fact_node(facts, "State", run_badge(info));
	if (g_strcmp0(info->state, "listing") == 0) {
		g_autofree gchar *text = list_text(info);

		axis_web_browser_fact(facts, LIST_LABEL(info), text);
	}
	if (g_strcmp0(info->state, "failed") == 0 && info->list_text != NULL)
		ADD(card, axis_web_storage_text("notice notice-error", info->list_text));
	/* Kept files that could not be added: the run is as it was, and says so. */
	if (g_strcmp0(info->state, "failed") != 0 && g_strcmp0(info->state, "listing") != 0 && info->list_text != NULL)
		ADD(card, axis_web_storage_text("notice notice-error", info->list_text));
	if (why != NULL) {
		gboolean paused = g_strcmp0(info->state, "paused") == 0;

		ADD(card, axis_web_storage_text(paused ? "notice notice-warning" : "notice", why));
		/* Where the verdict, its devices and the acceptance of unknown are. */
		if (paused && g_strcmp0(info->pause_code, "verdict") == 0)
			ADD(card, axis_web_browser_link("/compat/verdicts", "Player compatibility, Playback verdicts"));
	}
	if ((g_strcmp0(info->state, "finished") == 0 || g_strcmp0(info->state, "cancelled") == 0) &&
	    info->finish_text != NULL)
		axis_web_browser_fact(facts, "How it ended", info->finish_text);
	standing_facts(facts, info);
	if (listed > 0 || info->done > 0) {
		g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " of %" G_GINT64_FORMAT " files done; %"
			G_GINT64_FORMAT " skipped, %" G_GINT64_FORMAT " failed, %" G_GINT64_FORMAT " waiting%s", info->done, listed,
			info->skipped, info->failed, info->waiting, info->asked > 0 ? ", the rest in flight" : "");
		g_autofree gchar *units = g_strdup_printf("%" G_GINT64_FORMAT " of %" G_GINT64_FORMAT, info->units_done,
			info->units);

		axis_web_browser_fact(facts, "Files", text);
		axis_web_browser_fact(facts, "Movies and series finished", units);
		if (listed > 0)
			ADD(card, files_bar(info));
	}
	if (info->done > 0) {
		g_autofree gchar *real = saved_text(info);
		g_autofree gchar *estimated = saving_sentence(info->done_before, info->done_estimate);
		g_autofree gchar *text = g_strdup_printf("%s; estimated %s", real, estimated);

		axis_web_browser_fact(facts, "Saved so far", text);
	}
	{
		HtmxNode *saved = saved_bar(info);

		if (saved != NULL)
			ADD(card, saved);
	}
	ADD(card, facts);
	if (in_flight != NULL && in_flight->len > 0) {
		HtmxUl *list = htmx_ul_new();

		ADD(card, heading(2, "Files being converted or checked now"));
		for (i = 0; i < in_flight->len; i++) {
			const AxisConversionRunEntry *e = g_ptr_array_index(in_flight, i);
			HtmxLi *item = htmx_li_new();

			ADD(item, entry_name(e, TRUE));
			if (e->conversion_id > 0) {
				g_autofree gchar *href = g_strdup_printf("/conversions/%" G_GINT64_FORMAT, e->conversion_id);
				g_autofree gchar *text = g_strdup_printf("Conversion %" G_GINT64_FORMAT ": %s",
					e->conversion_id, axis_conversion_state_label(e->conversion_state));

				ADD(item, link_text(href, text));
			}
			/* How far the file in flight is. */
			{
				AxisConversionProgress progress;

				axis_conversion_progress(e->conversion_state, e->outcome, e->job_state, e->job_fraction, e->job_running_s,
					e->verify_state, e->verify_fraction, e->verify_running_s, e->duration_ms, &progress);
				if (progress.stage != NULL)
					ADD(item, axis_web_conversions_progress_node(&progress));
			}
			ADD(list, item);
		}
		ADD(card, list);
	}
	if (info->waits != NULL && info->waits->len > 0) {
		HtmxUl *list = htmx_ul_new();

		ADD(card, heading(2, "Files that wait for their disk"));
		for (i = 0; i < info->waits->len; i++) {
			const AxisConversionRunWait *w = g_ptr_array_index(info->waits, i);
			g_autofree gchar *text = g_strdup_printf("%s: %s", w->volume_name, w->text);
			HtmxLi *item = htmx_li_new();

			htmx_node_set_text_content(HTMX_NODE(item), text);
			ADD(list, item);
		}
		ADD(card, list);
	}
	ADD(block, card);
	return HTMX_NODE(block);
}

/* ── What a run is: the run's page and the dashboard say it with these ─ */

/* Whether it replaces originals or makes trials.  That is chosen when a run
 * is started; until then its stored outcome is only the default. */
static const gchar *
outcome_text(const AxisConversionRunInfo *info)
{
	if (g_strcmp0(info->outcome, "replace") == 0)
		return "Replacements";
	if (info->started_by != NULL)
		return "Trials";
	return info->standing ? "Replacements, once it is started" : "Trials or replacements, chosen when it is started";
}

#define STANDING_TEXT \
	"Standing: it takes the movies and episodes that arrive in its library folders after its list was made"

typedef struct
{
	const gchar *label;
	gchar       *text;
} Limit;

static void
limit_free(Limit *limit)
{
	g_free(limit->text);
	g_free(limit);
}

static void
add_limit(
	GPtrArray   *limits,
	const gchar *label,
	gchar       *text
){
	Limit *limit = g_new0(Limit, 1);

	limit->label = label;
	limit->text = text;
	g_ptr_array_add(limits, limit);
}

/* The limits set on a run (Limit): its caps, its time budget, its hours, and
 * how many files at once when that is more than one, or with @always. */
static GPtrArray *
run_limits(
	const AxisConversionRunInfo *info,
	gboolean                     always
){
	GPtrArray *limits = g_ptr_array_new_with_free_func((GDestroyNotify)limit_free);

	if (always || info->at_once > 1)
		add_limit(limits, "Files at once", g_strdup_printf("%d at a time (never more than the connected workers can "
			"take)", info->at_once));
	if (info->cap_files > 0 || info->cap_bytes > 0) {
		g_autofree gchar *saving = size_text(info->cap_bytes_in - info->cap_mid_in);

		add_limit(limits, "Within the run's caps", g_strdup_printf("The first %" G_GINT64_FORMAT " movies and series (%"
			G_GINT64_FORMAT " files, estimated to save %s): %s%s%s", info->cap_units_in, info->cap_files_in, saving,
			info->cap_files > 0 ? "a cap of files" : "", info->cap_files > 0 && info->cap_bytes > 0 ? " and " : "",
			info->cap_bytes > 0 ? "a cap of saving" : ""));
	}
	if (info->cap_seconds > 0) {
		g_autofree gchar *budget = duration_text(info->cap_seconds);

		add_limit(limits, "Time budget", g_strdup_printf("%s from its start", budget));
	}
	if (info->window_start >= 0) {
		g_autofree gchar *from = axis_conversion_run_clock_text(info->window_start);
		g_autofree gchar *to = axis_conversion_run_clock_text(info->window_end);

		add_limit(limits, "Hours it asks for files", g_strdup_printf("From %s to %s (this server's local time)", from,
			to));
	}
	return limits;
}

/* What the run does and with what. */
static HtmxNode *
what_card(
	AxisWebRuns                 *self,
	const AxisConversionRunInfo *info
){
	HtmxNode *card = axis_web_storage_card("What this run converts, and how");
	HtmxNode *facts = axis_web_browser_facts_new();
	g_autofree gchar *profile = profile_text(info);
	g_autofree gchar *made = axis_web_format_time(info->created_us, "");
	g_autofree gchar *who = g_strdup_printf("%s, %s", info->created_by, made);
	g_autofree gchar *outcome = g_strdup_printf("%s%s", outcome_text(info), g_strcmp0(info->outcome, "replace") == 0 ?
		": each converted file takes its original's place once it has passed every check" : info->started_by != NULL ?
		": each converted file is kept aside to be played; the library is not touched" : "");
	g_autoptr(GPtrArray) limits = run_limits(info, TRUE);
	guint i;

	axis_web_browser_fact(facts, "Files it looks at", info->scope_text);
	axis_web_browser_fact(facts, "Conversion profile", profile);
	axis_web_browser_fact(facts, "Trials or replacements", outcome);
	if (info->confirmed_by != NULL) {
		g_autofree gchar *when = axis_web_format_time(info->confirmed_us, "");
		g_autofree gchar *text = g_strdup_printf("%s, %s", info->confirmed_by, when);

		axis_web_browser_fact(facts, "Replacing confirmed by", text);
	}
	if (info->convert_kept) {
		g_autofree gchar *when = axis_web_format_time(info->convert_kept_us, "");
		g_autofree gchar *text = g_strdup_printf("Included: a file kept by hand is converted in place after every check "
			"passes, and stays kept. Chosen by %s, %s.", info->convert_kept_by != NULL ? info->convert_kept_by : "?", when);

		axis_web_browser_fact(facts, "Files Axis keeps", text);
	} else {
		axis_web_browser_fact(facts, "Files Axis keeps", "Left out: the run converts no file kept by hand. Files brought "
			"over from Radarr or Sonarr are not kept, and are listed like any other.");
	}
	axis_web_browser_fact(facts, "Order of the list", order_help(info->order));
	if (info->standing) {
		g_autofree gchar *wait = info->quiet_s > 0 ? duration_text(info->quiet_s) : NULL;
		g_autofree gchar *text = g_strdup_printf(STANDING_TEXT ", decided by the same rules, once each has settled%s%s%s; and when its list "
			"is done it waits for them rather than finish. New files go after every file there is.",
			wait != NULL ? " and has been in the library for " : "", wait != NULL ? wait : "",
			wait != NULL ? " (Settings, \"Before a standing run takes a new file, wait\")" : "");

		axis_web_browser_fact(facts, "Files that arrive later", text);
	} else if (info->standing_off_by != NULL) {
		g_autofree gchar *when = axis_web_format_time(info->standing_off_us, "");
		g_autofree gchar *text = g_strdup_printf("Not taken: standing was switched off by %s, %s. The run ends when its "
			"list is done.", info->standing_off_by, when);

		axis_web_browser_fact(facts, "Files that arrive later", text);
	}
	axis_web_browser_fact(facts, "Made by", who);
	if (info->started_by != NULL) {
		g_autofree gchar *when = axis_web_format_time(info->started_us, "");
		g_autofree gchar *text = g_strdup_printf("%s, %s", info->started_by, when);

		axis_web_browser_fact(facts, "Started by", text);
	}
	for (i = 0; i < limits->len; i++) {
		const Limit *limit = g_ptr_array_index(limits, i);

		axis_web_browser_fact(facts, limit->label, limit->text);
	}
	if (g_strcmp0(info->outcome, "trial") == 0) {
		g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " of the %" G_GINT64_FORMAT " trials needed to "
			"prove it by hand%s", info->passed_trials, info->needed_trials, info->bad_trials > 0 ?
			"; a trial was rejected by a check of the converted file, so it cannot be proven by hand" : "");

		axis_web_browser_fact(facts, "Passed trials of the version", text);
	}
	ADD(card, facts);
	(void)self;
	return card;
}

static HtmxNode *
number_field(
	const gchar *id,
	const gchar *label,
	const gchar *name,
	gint64       value,
	gboolean     optional,
	const gchar *help
){
	g_autofree gchar *text = value > 0 ? g_strdup_printf("%" G_GINT64_FORMAT, value) : g_strdup("");
	HtmxNode *field = (optional ? axis_web_auth_optional_field : axis_web_auth_field)(id, label, name,
		HTMX_INPUT_NUMBER, "off", text);

	if (help != NULL)
		ADD(field, axis_web_storage_text("help", help));
	return field;
}

#define HOURS_FORM "run-hours-remove"

/* The form of Remove the hours, which its button names by the form's id. */
static HtmxNode *
hours_form(
	HtmxRequest *request,
	gint64       run_id
){
	g_autofree gchar *action = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/hours/remove", run_id);
	HtmxNode *form = axis_web_auth_post_form(request, action);

	htmx_element_set_id(HTMX_ELEMENT(form), HOURS_FORM);
	return form;
}

static HtmxNode *
limits_form(
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info
){
	g_autofree gchar *action = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/limits", info->id);
	g_autofree gchar *from = info->window_start >= 0 ? axis_conversion_run_clock_text(info->window_start) : g_strdup("");
	g_autofree gchar *to = info->window_end >= 0 ? axis_conversion_run_clock_text(info->window_end) : g_strdup("");
	HtmxNode *form = axis_web_auth_post_form(request, action);
	HtmxNode *set = fieldset("Limits");

	htmx_element_add_class(HTMX_ELEMENT(form), "film-form");
	ADD(set, number_field("run-at-once", "Files at once", "at_once", info->at_once, FALSE, "1 to 8. Never more than the "
		"connected workers can take."));
	ADD(set, number_field("run-cap-files", "Stop after this many files", "cap_files", info->cap_files, TRUE,
		"Leave empty for "
		"every file. To convert only the first 100, enter 100 here before you start. A series is kept whole: the list "
		"ends after the series in which the cap is reached."));
	ADD(set, number_field("run-cap-gib", "Only until this many GiB are saved (estimated)", "cap_gib",
		info->cap_bytes > 0 ? (info->cap_bytes + 1073741823) / 1073741824 : 0, TRUE, "Leave empty for no cap."));
	ADD(set, number_field("run-cap-hours", "A time budget, in hours", "cap_hours",
		info->cap_seconds > 0 ? (info->cap_seconds + 3599) / 3600 : 0, TRUE, "From its start: it asks for nothing after "
		"that, and what is in flight finishes. Leave empty for none."));
	ADD(set, axis_web_auth_optional_field("run-window-from", "Only from (HH:MM)", "window_from", HTMX_INPUT_TIME, "off", from));
	ADD(set, axis_web_auth_optional_field("run-window-to", "Until (HH:MM)", "window_to", HTMX_INPUT_TIME, "off", to));
	ADD(set, axis_web_storage_text("help", "Hours in this server's local time, for example 22:00 to 06:00 for the "
		"night. Leave both empty for any time."));
	/* Its form is after this one, so that Enter in a field here still saves
	 * the limits and does not remove the hours. */
	if (info->window_start >= 0) {
		HtmxNode *button = axis_web_auth_button("Remove the hours", "button-small");

		htmx_element_set_attribute(HTMX_ELEMENT(button), "form", HOURS_FORM);
		ADD(set, button);
	}
	ADD(form, set);
	ADD(form, axis_web_auth_button("Save the limits", NULL));
	return form;
}

/* The sentence a single replacement's confirmation shows, said of each
 * file, with its box. */
static void
replace_confirmation(
	HtmxNode        *form,
	AxisConversions *conversions
){
	g_autofree gchar *sentence = axis_web_conversions_keep_sentence(axis_conversions_keep_original(conversions));
	g_autofree gchar *text = g_strdup_printf("For each file: %s", sentence);

	ADD(form, axis_web_storage_text("notice notice-warning", text));
	ADD(form, axis_web_storage_checkbox("run-confirm", "I understand: the originals will be deleted", "confirm", TRUE));
}

static HtmxNode *
controls_card(
	AxisWebRuns                 *self,
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	AxisWebNotice               *placed
){
	HtmxNode *card = axis_web_storage_card("Start, pause, cancel or limit this run");
	AxisConversions *conversions = axis_conversion_runs_get_conversions(self->runs);
	g_autofree gchar *base = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, info->id);
	gboolean ready = g_strcmp0(info->state, "ready") == 0;
	gboolean running = g_strcmp0(info->state, "running") == 0;
	gboolean paused = g_strcmp0(info->state, "paused") == 0;
	gboolean idle = g_strcmp0(info->state, "idle") == 0;
	gboolean may_replace = info->proven && info->current;

	htmx_element_set_id(HTMX_ELEMENT(card), "run-controls");
	axis_web_notice_put(placed, card, "run-controls");
	if (ready) {
		g_autofree gchar *action = g_strdup_printf("%s/start", base);

		ADD(card, axis_web_storage_text("help", "Look at the list below first: take out what you do not want converted, "
			"or cap it. Then start the run."));
		/* A standing run replaces originals, or does not start. */
		if (!info->standing) {
			HtmxNode *form = axis_web_auth_post_form(request, action);

			ADD(form, axis_web_auth_hidden("outcome", "trial"));
			ADD(form, axis_web_storage_text("help", "Trials: each file is converted and checked, and the converted file is "
				"kept aside in its disk's work area to be played. The library is not touched."));
			ADD(form, axis_web_auth_button("Start with trials", "button-primary"));
			ADD(card, form);
		} else {
			ADD(card, axis_web_storage_text("help", "A standing run replaces originals: the files that arrive later are "
				"converted with no one looking at them first. To make trials with this list, switch standing off below."));
		}
		if (may_replace) {
			HtmxNode *replace = axis_web_auth_post_form(request, action);

			ADD(replace, axis_web_auth_hidden("outcome", "replace"));
			ADD(replace, axis_web_storage_text("help", "Replacing originals: each file's conversion takes its "
				"original's place once it has passed every check, while every condition a single replacement needs holds "
				"(a safe playback verdict for its library folder, among them)."));
			replace_confirmation(replace, conversions);
			ADD(replace, axis_web_auth_button("Start replacing originals", "button-danger"));
			ADD(card, replace);
		} else {
			ADD(card, axis_web_storage_text("help", info->proven ? "Replacing originals needs the profile's current "
				"version: this run's is not, so it can only make trials." : "Replacing originals needs the version "
				"proven: a run with a locked version makes trials until enough have passed, then pauses for you to "
				"prove it."));
		}
	}
	if (running || paused || idle) {
		g_autofree gchar *pause = g_strdup_printf("%s/pause", base);
		g_autofree gchar *resume = g_strdup_printf("%s/resume", base);

		if (running || idle) {
			ADD(card, small_post(request, pause, "Pause the run", NULL));
		} else if (g_strcmp0(info->pause_code, "added") == 0) {
			/* Held for files found at once: confirmed above, not resumed. */
			ADD(card, axis_web_storage_text("help", "The run goes on once you confirm the new files above, or take them "
				"all out."));
		} else if (g_strcmp0(info->outcome, "replace") == 0 && info->waiting_in > 0) {
			/* What resuming does to the library, in numbers: the files that
			 * wait within its caps, each replaced once every check passes. */
			g_autofree gchar *label = g_strdup_printf("Resume the run, replacing up to %" G_GINT64_FORMAT " original%s",
				info->waiting_in, info->waiting_in == 1 ? "" : "s");
			g_autofree gchar *text = g_strdup_printf("The run replaces originals: resuming it replaces up to %"
				G_GINT64_FORMAT " original%s, %s of the list that wait%s within its caps, each once every check passes.",
				info->waiting_in, info->waiting_in == 1 ? "" : "s", info->waiting_in == 1 ? "the file" : "the files",
				info->waiting_in == 1 ? "s" : "");

			ADD(card, axis_web_storage_text("help", text));
			ADD(card, small_post(request, resume, label, "button-danger"));
		} else {
			ADD(card, small_post(request, resume, "Resume the run", "button-primary"));
		}
	}
	if ((ready || running || paused) && g_strcmp0(info->outcome, "trial") == 0 && may_replace && !ready) {
		g_autofree gchar *action = g_strdup_printf("%s/replace", base);
		HtmxNode *form = axis_web_auth_post_form(request, action);
		g_autofree gchar *count = g_strdup_printf("This run will replace up to %" G_GINT64_FORMAT " original%s, %"
			G_GINT64_FORMAT " of them %s Axis keeps, each once every check of its converted file passes. A replaced "
			"original cannot be brought back.", info->replace_in, info->replace_in == 1 ? "" : "s",
			info->replace_kept_in, info->replace_kept_in == 1 ? "a file" : "files");
		g_autofree gchar *seen = g_strdup_printf("%" G_GINT64_FORMAT, info->replace_kept_in);

		ADD(form, axis_web_storage_text("help", "The version is proven: the run can replace originals from now on, with "
			"the same list. The files it converted as trials are converted again as replacements."));
		ADD(form, axis_web_storage_text("notice notice-warning", count));
		ADD(form, axis_web_auth_hidden("kept_seen", seen));
		replace_confirmation(form, conversions);
		ADD(form, axis_web_auth_button("Replace originals from now on", "button-danger"));
		ADD(card, form);
	}
	if (info->standing && (ready || running || paused || idle || g_strcmp0(info->state, "listing") == 0)) {
		g_autofree gchar *off = g_strdup_printf("%s/stop-standing", base);

		ADD(card, axis_web_storage_text("help", "Switch standing off: the run takes no new file from now on, and ends when "
			"its list is done, as any run. The files that wait in its list now are still converted first (a run that "
			"waits with files left goes on to convert them, then ends). It cannot be switched on again."));
		/* It cannot be switched on again: drawn as what cannot be undone. */
		ADD(card, small_post(request, off, "Switch standing off", "button-danger"));
	}
	if (ready || running || paused || idle || g_strcmp0(info->state, "listing") == 0) {
		g_autofree gchar *cancel = g_strdup_printf("%s/cancel", base);

		ADD(card, small_post(request, cancel, "Cancel the run", "button-danger"));
	}
	if (ready || running || paused || idle)
		ADD(card, limits_form(request, info));
	if ((ready || running || paused || idle) && info->window_start >= 0)
		ADD(card, hours_form(request, info->id));
	return card;
}

/* Defined with the files Axis keeps, below. */
static HtmxNode *
plan_again_form(
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	gboolean                     convert_kept,
	AxisConversionRunOrder       order,
	gboolean                     reorder
);

static HtmxNode *
units_card(
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	GPtrArray                   *units,
	gboolean                     more,
	gint                         after,
	AxisWebNotice               *placed
){
	static const AxisWebColumn columns[] = {
		{ "Rank", AXIS_WEB_COL_COUNT },
		{ "Movie or series", AXIS_WEB_COL_NAME },
		{ "Files", AXIS_WEB_COL_COUNT },
		{ "Size now", AXIS_WEB_COL_SIZE },
		{ "After (estimated)", AXIS_WEB_COL_RANGE },
		{ "Saving (estimate)", AXIS_WEB_COL_SIZE },
		{ "Progress", AXIS_WEB_COL_TEXT },
		{ "Action", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_storage_card("Movies and series in this run");
	gboolean changeable = g_strcmp0(info->state, "ready") == 0 || g_strcmp0(info->state, "running") == 0 ||
		g_strcmp0(info->state, "paused") == 0 || g_strcmp0(info->state, "idle") == 0;
	guint i;

	if (g_strcmp0(info->state, "listing") == 0) {
		ADD(card, axis_web_storage_text("help", "The list is being made."));
		return card;
	}
	{
		g_autofree gchar *saving = saving_sentence(info->bytes, info->mid);
		g_autofree gchar *text = g_strdup_printf("%" G_GINT64_FORMAT " movies and series, %" G_GINT64_FORMAT " files of "
			"the %" G_GINT64_FORMAT " looked at, estimated to save %s. %s; a series' episodes are converted one after "
			"another, in order, before the next.", info->units, info->files, info->scope_files, saving,
			ranked_text(info->order));

		g_autofree gchar *corrected = corrected_text(info);

		ADD(card, axis_web_storage_text("help", text));
		ADD(card, axis_web_storage_text("help", corrected));
	}
	if (g_strcmp0(info->state, "ready") == 0)
		ADD(card, plan_again_form(request, info, info->convert_kept, info->order, TRUE));
	if (units == NULL || units->len == 0) {
		ADD(card, axis_web_storage_text("help", after > 0 ? "There is nothing after this." :
			"Nothing would be converted: see what is not in the list, below."));
	} else {
		HtmxNode *table = axis_web_table_new("conversion-run-units", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < units->len; i++) {
			const AxisConversionRunUnit *u = g_ptr_array_index(units, i);
			g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/units/%d", info->id,
				u->position);
			g_autofree gchar *progress = unit_progress(u);
			g_autofree gchar *kind = unit_kind_text(u);
			HtmxTr *row = htmx_tr_new();
			HtmxA *a = htmx_a_new_with_href(href);
			HtmxSpan *name = htmx_span_new();
			g_autofree gchar *row_id = g_strdup_printf("run-unit-%d", u->position);
			HtmxNode *here = axis_web_notice_take(placed, row_id);

			htmx_element_set_id(HTMX_ELEMENT(row), row_id);
			if (here != NULL)
				ADD(name, here);
			ADD(a, unit_name(u));
			ADD(name, a);
			{
				g_autofree gchar *what = g_strdup_printf(" %s%s%s", kind, u->removed ? ", taken out" : "",
					u->beyond_cap ? ", beyond the cap" : "");

				ADD(name, htmx_small_new_with_text(what));
			}
			ADD(row, cell_count(u->position));
			ADD(row, cell_node(HTMX_NODE(name)));
			ADD(row, cell_count(u->files));
			ADD(row, cell_size(u->bytes));
			ADD(row, estimate_cell(u->mid, u->corrected >= u->files ? "corrected from results" : u->corrected > 0 ?
				"partly corrected from results" : "from the model"));
			ADD(row, cell_size(u->bytes - u->mid));
			ADD(row, cell_text(progress));
			if (changeable && !u->removed && u->waiting > 0) {
				g_autofree gchar *remove = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/units/%d/remove",
					info->id, u->position);
				HtmxNode *form = small_post(request, remove, "Take out of the run", NULL);
				g_autofree gchar *page = g_strdup_printf("%d", after);

				/* Back to this page of the list. */
				if (after > 0)
					ADD(form, axis_web_auth_hidden("after", page));
				ADD(row, cell_node(form));
			} else {
				ADD(row, cell_text(""));
			}
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	{
		g_autofree gchar *first = after > 0 ? g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, info->id) : NULL;
		g_autofree gchar *next = more && units != NULL && units->len > 0 ? g_strdup_printf("/conversions/runs/%"
			G_GINT64_FORMAT "?after=%d", info->id,
			((const AxisConversionRunUnit *)g_ptr_array_index(units, units->len - 1))->position) : NULL;

		ADD(card, axis_web_browser_pager(first, next));
	}
	return card;
}

/* Whether the files left out as kept can be added to the run now: it does
 * not convert kept files yet, asks for nothing (ready, paused, finished), and
 * has no file in flight.  The server decides it again at the POST. */
static gboolean
may_include_kept(const AxisConversionRunInfo *info)
{
	return !info->convert_kept && info->asked == 0 && (g_strcmp0(info->state, "ready") == 0 ||
		g_strcmp0(info->state, "paused") == 0 || g_strcmp0(info->state, "finished") == 0);
}

/*
 * "Add these N files to the run", with what it means for this run.  A run
 * that replaces originals replaces these too: the form says so, with the
 * sentence and the box of the switch to replacing, and the server refuses it
 * without the tick.  A run of trials adds them as trials; a run that has not
 * started asks how when it is started.  No run starts by itself after it.
 */
static HtmxNode *
include_kept_form(
	AxisWebRuns                 *self,
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	gint64                       files
){
	g_autofree gchar *action = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/include-kept", info->id);
	g_autofree gchar *label = g_strdup_printf("Add these %" G_GINT64_FORMAT " file%s to the run", files,
		files == 1 ? "" : "s");
	HtmxNode *form = axis_web_auth_post_form(request, action);
	HtmxDiv *box = htmx_div_new();

	if (g_strcmp0(info->outcome, "replace") == 0) {
		g_autofree gchar *text = NULL;

		if (files == 1)
			text = g_strdup("This run replaces originals. If you add this file, its original is replaced by its "
				"converted file once every check passes. It stays kept, so Axis still does not replace it with another "
				"release. The run waits, paused, until you resume it.");
		else
			text = g_strdup_printf("This run replaces originals. If you add these %" G_GINT64_FORMAT " files, their %"
				G_GINT64_FORMAT " originals are replaced by their converted files once every check passes. They stay "
				"kept, so Axis still does not replace them with another release. The run waits, paused, until you "
				"resume it.", files, files);

		ADD(form, axis_web_storage_text("notice notice-warning", text));
		replace_confirmation(form, axis_conversion_runs_get_conversions(self->runs));
		ADD(form, axis_web_auth_button(label, "button-small button-danger"));
	} else {
		gboolean for_proof = g_strcmp0(info->state, "paused") == 0 && (g_strcmp0(info->pause_code, "prove") == 0 ||
			g_strcmp0(info->pause_code, "proven") == 0);
		const gchar *help;

		if (g_strcmp0(info->state, "ready") == 0)
			help = "They join the list. Nothing is converted until you start the run: with trials, or replacing "
				"originals once you confirm that for every file of the list. They stay kept.";
		else if (for_proof)
			help = "They are added as trials now: each is converted and checked, and the converted file is kept aside "
				"to be played. The run waits, paused, for its profile to be proven. When you then switch the run to "
				"replacing originals, these files are replaced like the rest, and that form asks again, with the numbers.";
		else
			help = "They are added as trials: each is converted and checked, and the converted file is kept aside to be "
				"played. The library is not touched. The run waits, paused, until you resume it.";
		ADD(form, axis_web_storage_text("help", help));
		ADD(form, axis_web_auth_button(label, "button-small"));
	}
	ADD(box, form);
	return HTMX_NODE(box);
}

/*
 * A form to plan the run again with the same files and profile: including
 * the files Axis keeps, in the run's order (for a run that cannot take them
 * now); or, with @reorder, with its choice about kept files in another
 * order, chosen in the form (for a run that has not started: its order is
 * not changed, another run is made).
 */
static HtmxNode *
plan_again_form(
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	gboolean                     convert_kept,
	AxisConversionRunOrder       order,
	gboolean                     reorder
){
	g_autofree gchar *revision = g_strdup_printf("%" G_GINT64_FORMAT, info->revision_id);
	g_autofree gchar *series = g_strdup_printf("%" G_GINT64_FORMAT, info->title_id);
	HtmxNode *form = axis_web_auth_post_form(request, "/conversions/runs");

	ADD(form, axis_web_auth_hidden("scope", info->scope));
	ADD(form, axis_web_auth_hidden("revision", revision));
	if (g_strcmp0(info->scope, "series") == 0)
		ADD(form, axis_web_auth_hidden("series", series));
	if (g_strcmp0(info->scope, "roots") == 0 && info->root_ids != NULL) {
		gchar **ids = g_strsplit(info->root_ids, ",", -1);
		guint i;

		for (i = 0; ids[i] != NULL; i++) {
			g_autofree gchar *name = g_strdup_printf("root_%s", ids[i]);

			ADD(form, axis_web_auth_hidden(name, "yes"));
		}
		g_strfreev(ids);
	}
	if (convert_kept)
		ADD(form, axis_web_auth_hidden("convert_kept", "yes"));
	if (!reorder) {
		ADD(form, axis_web_auth_hidden("order", axis_conversion_run_order_to_string(order)));
		ADD(form, axis_web_auth_button("Plan a new run with the same files and profile that includes kept files", NULL));
		return form;
	}
	{
		static const AxisConversionRunOrder orders[] = {
			AXIS_CONVERSION_RUN_BY_SAVING, AXIS_CONVERSION_RUN_FULLEST_VOLUME, AXIS_CONVERSION_RUN_BY_SIZE
		};
		HtmxDiv *field = htmx_div_new();
		HtmxLabel *label = htmx_label_new_for("run-other-order");
		HtmxSelect *select = htmx_select_new_with_name("order");
		guint i;

		htmx_element_add_class(HTMX_ELEMENT(field), "field");
		htmx_node_set_text_content(HTMX_NODE(label), "Another order");
		htmx_element_set_id(HTMX_ELEMENT(select), "run-other-order");
		for (i = 0; i < G_N_ELEMENTS(orders); i++) {
			if (orders[i] != order)
				ADD(select, htmx_option_new_with_value(axis_conversion_run_order_to_string(orders[i]),
					axis_conversion_run_order_label(orders[i])));
		}
		ADD(field, label);
		ADD(field, select);
		ADD(form, field);
	}
	ADD(form, axis_web_storage_text("help", "The order of a list is fixed when it is made. This makes another run of "
		"the same files and profile, listed in the order you choose; this one stays as it is until you cancel it."));
	ADD(form, axis_web_auth_button("Plan the run again in this order", NULL));
	return form;
}

/* Near the top of a run: when the files left out as kept outnumber those
 * listed, say so, and offer the way to include them. */
static HtmxNode *
kept_notice(
	AxisWebRuns                 *self,
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	GPtrArray                   *reasons
){
	gint64 kept = 0;
	guint i;
	g_autofree gchar *text = NULL;
	HtmxDiv *box;

	if (info->convert_kept || reasons == NULL)
		return NULL;
	for (i = 0; i < reasons->len; i++) {
		const AxisConversionRunReason *r = g_ptr_array_index(reasons, i);

		if (g_strcmp0(r->reason, "kept") == 0)
			kept = r->files;
	}
	if (kept <= info->files)
		return NULL;
	text = g_strdup_printf("This run leaves out %" G_GINT64_FORMAT " file%s that Axis keeps, and lists %" G_GINT64_FORMAT
		". Axis does not convert a kept file unless you include it.", kept, kept == 1 ? "" : "s", info->files);
	box = htmx_div_new();
	htmx_element_set_id(HTMX_ELEMENT(box), "run-kept-notice");
	ADD(box, axis_web_storage_text("notice notice-warning", text));
	if (may_include_kept(info))
		ADD(box, include_kept_form(self, request, info, kept));
	else if (g_strcmp0(info->state, "cancelled") == 0 || g_strcmp0(info->state, "failed") == 0)
		ADD(box, plan_again_form(request, info, TRUE, info->order, FALSE));
	else
		ADD(box, axis_web_storage_text("help", "You can add them when nothing of the run is in flight: pause the run "
			"first."));
	return HTMX_NODE(box);
}

/* The code of the files a run converted with a copied track that is
 * damaged in the original too: listed with the skips, shown apart. */
static gboolean
damaged_code(const gchar *code)
{
	return g_strcmp0(code, "damaged_in_original") == 0;
}

/* Whether @skips holds anything but those files. */
static gboolean
skips_any(GPtrArray *skips)
{
	guint i;

	for (i = 0; skips != NULL && i < skips->len; i++) {
		if (!damaged_code(((const AxisConversionRunReason *)g_ptr_array_index(skips, i))->reason))
			return TRUE;
	}
	return FALSE;
}

/* The files the run converted with a copied track that is damaged in the
 * original too: how many, and a link to them, so that a person sees which
 * files were accepted so.  NULL when there are none. */
static HtmxNode *
damaged_card(
	const AxisConversionRunInfo *info,
	GPtrArray                   *skips
){
	const AxisConversionRunReason *r = NULL;
	g_autofree gchar *href = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *help = NULL;
	g_autofree gchar *size = NULL;
	HtmxNode *card;
	HtmxP *p;
	guint i;

	for (i = 0; skips != NULL && i < skips->len; i++) {
		if (damaged_code(((const AxisConversionRunReason *)g_ptr_array_index(skips, i))->reason))
			r = g_ptr_array_index(skips, i);
	}
	if (r == NULL)
		return NULL;
	card = axis_web_storage_card("Converted with a track already damaged in the original");
	htmx_element_set_id(HTMX_ELEMENT(card), "run-damaged");
	help = axis_conversion_run_skip_help(r->reason);
	ADD(card, axis_web_storage_text("help", help));
	href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/skipped?reason=%s", info->id, r->reason);
	size = axis_size_format((guint64)MAX(r->bytes, 0));
	text = g_strdup_printf("%" G_GINT64_FORMAT " file%s (%s before) converted with a track already damaged in the "
		"original: which track of each", r->files, r->files == 1 ? "" : "s", size);
	p = htmx_p_new();
	ADD(p, link_text(href, text));
	ADD(card, p);
	return card;
}

/* The files of the list skipped as the run went, by their reason, each
 * reason a link to its files. */
static HtmxNode *
skips_card(
	const AxisConversionRunInfo *info,
	GPtrArray                   *skips
){
	static const AxisWebColumn columns[] = {
		{ "Why it was skipped", AXIS_WEB_COL_NAME },
		{ "Files", AXIS_WEB_COL_COUNT },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "What it means", AXIS_WEB_COL_WIDE },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_storage_card("Files skipped as the run went, and why");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "run-skipped");
	ADD(card, axis_web_storage_text("help", "The files of the list that the run skipped when their turn came, each "
		"with the one reason. A file skipped is as it was. Open a reason to see its files and why each was skipped."));
	table = axis_web_table_new("conversion-run-skipped", columns);
	body = htmx_tbody_new();
	for (i = 0; i < skips->len; i++) {
		const AxisConversionRunReason *r = g_ptr_array_index(skips, i);
		g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/skipped?reason=%s", info->id,
			r->reason);
		g_autofree gchar *label = axis_conversion_run_skip_label(r->reason);
		g_autofree gchar *help = axis_conversion_run_skip_help(r->reason);
		HtmxTr *row = htmx_tr_new();

		/* Converted, not skipped: a card of its own (damaged_card()). */
		if (damaged_code(r->reason))
			continue;
		ADD(row, cell_node(link_text(href, label)));
		ADD(row, cell_count(r->files));
		ADD(row, cell_size(r->bytes));
		ADD(row, cell_text(help));
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxNode *
reasons_card(
	AxisWebRuns                 *self,
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	GPtrArray                   *reasons,
	AxisWebNotice               *placed
){
	static const AxisWebColumn columns[] = {
		{ "Why it is not in the list", AXIS_WEB_COL_NAME },
		{ "Files", AXIS_WEB_COL_COUNT },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "What it means", AXIS_WEB_COL_WIDE },
		{ "Action", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_storage_card("Files left out, and why");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "run-left-out");
	axis_web_notice_put(placed, card, "run-left-out");
	if (reasons == NULL || reasons->len == 0) {
		ADD(card, axis_web_storage_text("help", g_strcmp0(info->state, "listing") == 0 ? "The list is being made." :
			"Every file looked at is in the list."));
		return card;
	}
	ADD(card, axis_web_storage_text("help", "The files looked at that the profile would not convert now, each with the "
		"one reason it is left out. A file on a disk that is offline now, but that would be converted, is in the "
		"list: it waits for its disk."));
	table = axis_web_table_new("conversion-run-reasons", columns);
	body = htmx_tbody_new();
	for (i = 0; i < reasons->len; i++) {
		const AxisConversionRunReason *r = g_ptr_array_index(reasons, i);
		g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/left-out?reason=%s", info->id,
			r->reason);
		HtmxTr *row = htmx_tr_new();

		ADD(row, cell_node(link_text(href, axis_conversion_run_reason_label(r->reason))));
		ADD(row, cell_count(r->files));
		ADD(row, cell_size(r->bytes));
		ADD(row, cell_text(axis_conversion_run_reason_help(r->reason)));
		if (g_strcmp0(r->reason, "kept") == 0 && r->files > 0 && may_include_kept(info)) {
			ADD(row, cell_node(include_kept_form(self, request, info, r->files)));
		} else if (g_strcmp0(r->reason, "kept") == 0 && !info->convert_kept && info->asked > 0) {
			ADD(row, cell_text("You can add these files once nothing of the run is in flight."));
		} else if (g_strcmp0(r->reason, "kept") == 0 && !info->convert_kept &&
		    (g_strcmp0(info->state, "running") == 0 || g_strcmp0(info->state, "idle") == 0)) {
			ADD(row, cell_text("Pause the run to add these files."));
		} else if (g_strcmp0(r->reason, "kept") == 0 && info->convert_kept && info->standing) {
			/* The choice covers the files kept when it was made. */
			ADD(row, cell_text("A standing run leaves out the files kept by hand that arrive after its list was made: "
				"the choice to convert kept files covers those kept when it was made."));
		} else {
			ADD(row, cell_text(""));
		}
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxNode *
entries_table(
	HtmxRequest                 *request,
	const AxisConversionRunInfo *info,
	GPtrArray                   *entries,
	const gchar                 *kind,
	gboolean                     removable,
	AxisWebNotice               *placed
){
	static const AxisWebColumn columns[] = {
		{ "File", AXIS_WEB_COL_NAME },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Size now", AXIS_WEB_COL_SIZE },
		{ "After (estimated)", AXIS_WEB_COL_RANGE },
		{ "After (real)", AXIS_WEB_COL_SIZE },
		{ "Why", AXIS_WEB_COL_WIDE },
		{ "Action", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new(kind, columns);
	HtmxTbody *body = htmx_tbody_new();
	guint i;

	for (i = 0; i < entries->len; i++) {
		const AxisConversionRunEntry *e = g_ptr_array_index(entries, i);
		HtmxTr *row = htmx_tr_new();
		HtmxSpan *state = htmx_span_new();
		g_autofree gchar *row_id = g_strdup_printf("run-entry-%" G_GINT64_FORMAT, e->id);
		HtmxNode *here = placed != NULL ? axis_web_notice_take(placed, row_id) : NULL;

		htmx_element_set_id(HTMX_ELEMENT(row), row_id);
		if (here != NULL) {
			HtmxNode *wrap = HTMX_NODE(htmx_div_new());

			ADD(wrap, here);
			ADD(wrap, entry_name(e, TRUE));
			ADD(row, cell_node(wrap));
		} else {
			ADD(row, cell_node(entry_name(e, TRUE)));
		}
		ADD(state, entry_badge(e));
		if (e->conversion_id > 0 || e->trial_id > 0) {
			gint64 conversion = e->conversion_id > 0 ? e->conversion_id : e->trial_id;
			g_autofree gchar *href = g_strdup_printf("/conversions/%" G_GINT64_FORMAT, conversion);
			g_autofree gchar *text = g_strdup_printf("Conversion %" G_GINT64_FORMAT, conversion);

			ADD(state, htmx_small_new_with_text(" "));
			ADD(state, link_text(href, text));
		}
		/* Taken in by a standing run after its list was made. */
		if (e->added_us > 0) {
			g_autofree gchar *when = axis_web_format_time(e->added_us, "");
			g_autofree gchar *text = g_strdup_printf(" Added %s", when);

			ADD(state, htmx_small_new_with_text(text));
		}
		/* Not settled when its turn came: asked for again from then. */
		if (e->waits_until_us > 0 && g_strcmp0(e->state, "waiting") == 0) {
			g_autofree gchar *when = axis_web_format_time(e->waits_until_us, "");
			g_autofree gchar *text = g_strdup_printf(" Asked for again from %s", when);

			ADD(state, htmx_small_new_with_text(text));
		}
		ADD(row, cell_node(HTMX_NODE(state)));
		ADD(row, cell_size(e->size));
		if (e->corrected_from > 0) {
			g_autofree gchar *model = size_text(e->model_mid);
			g_autofree gchar *from = g_strdup_printf("corrected from %" G_GINT64_FORMAT " result%s (the model said %s)",
				e->corrected_from, e->corrected_from == 1 ? "" : "s", model);

			ADD(row, estimate_cell(e->mid, from));
		} else {
			ADD(row, estimate_cell(e->mid, "from the model"));
		}
		ADD(row, cell_size(e->result_size));
		ADD(row, cell_text(e->reason_text));
		if (removable && g_strcmp0(e->state, "waiting") == 0) {
			g_autofree gchar *remove = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/entries/%" G_GINT64_FORMAT
				"/remove", info->id, e->id);
			g_autofree gchar *unit = g_strdup_printf("%d", e->unit_position);
			HtmxNode *form = small_post(request, remove, "Take out of the run", NULL);

			/* From the run's own page (the files held for a person), back
			 * to it; else to the unit's page. */
			if (g_strcmp0(kind, "conversion-run-held") != 0)
				ADD(form, axis_web_auth_hidden("unit", unit));
			ADD(row, cell_node(form));
		} else {
			ADD(row, cell_text(""));
		}
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

static HtmxNode *
estimates_card(const AxisConversionRunInfo *info)
{
	HtmxNode *card = axis_web_storage_card("Estimates and real sizes");
	HtmxNode *facts = axis_web_browser_facts_new();

	ADD(card, axis_web_storage_text("help", "The size the converted files came to, beside the size estimated for them. "
		"A run's estimates are corrected from these results, kind by kind (encoder, codec, picture size and bitrate), once "
		"enough files of a kind have been converted with this version; the model itself is not changed by them."));
	if (info->done > 0) {
		g_autofree gchar *real = size_text(info->done_after);
		g_autofree gchar *estimated = size_text(info->done_estimate);
		g_autofree gchar *text = info->done_estimate > 0 ? g_strdup_printf("%s, estimated %s (%.2f times the estimate)",
			real, estimated, (gdouble)info->done_after / (gdouble)info->done_estimate) :
			g_strdup_printf("%s", real);

		axis_web_browser_fact(facts, "Size after, of this run's finished files", text);
	} else {
		axis_web_browser_fact(facts, "Size after, of this run's finished files", "None done yet");
	}
	if (info->seen_files > 0) {
		g_autofree gchar *real = size_text(info->seen_actual);
		g_autofree gchar *estimated = size_text(info->seen_estimated);
		g_autofree gchar *count = g_strdup_printf("%" G_GINT64_FORMAT " %s", info->seen_files,
			info->seen_files == 1 ? "file" : "files");
		g_autofree gchar *text = info->seen_estimated > 0 ? g_strdup_printf("%s: %s, estimated %s "
			"(%.2f times the estimate)", count, real, estimated,
			(gdouble)info->seen_actual / (gdouble)info->seen_estimated) : g_strdup_printf("%s: %s", count, real);

		axis_web_browser_fact(facts, "Every finished conversion with this version", text);
	}
	ADD(card, facts);
	return card;
}

/* A volume's state, as a badge. */
static HtmxNode *
volume_badge(const AxisConversionRunVolume *v)
{
	AxisVolumeState state;

	if (v->volume_id <= 0 || v->state == NULL || !axis_volume_state_from_string(v->state, &state))
		return axis_web_browser_badge("Not known", "badge-note");
	return axis_web_browser_badge(axis_volume_state_label(state), v->usable ? "badge-succeeded" : "badge-warn");
}

/* @bytes as a cell, or why it is not known. */
static HtmxNode *
known_size_cell(
	const AxisConversionRunVolume *v,
	gint64                         bytes
){
	if (!v->usable)
		return cell_text(v->volume_id > 0 ? "Not known while it is away" : "Not known");
	if (!v->has_space)
		return cell_text("Not known yet");
	return cell_size(bytes);
}

/*
 * What the run means for the space on each disk: before it starts, what it
 * would free; while it runs, what it freed and what is still to come; with
 * the disk's size, used and free space as its last check found them.  What
 * is an estimate says so, and a disk whose space is not known shows no
 * figure.
 */
static HtmxNode *
space_card(
	const AxisConversionRunInfo       *info,
	const AxisConversionRunProjection *p
){
	AxisWebColumn columns[12];
	HtmxNode *card = axis_web_storage_card("Space on each disk");
	gboolean started = info->started_by != NULL;
	gboolean open = g_strcmp0(info->state, "ready") == 0 || g_strcmp0(info->state, "running") == 0 ||
		g_strcmp0(info->state, "paused") == 0 || g_strcmp0(info->state, "idle") == 0;
	gboolean recycle;
	guint n = 0;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "run-space");
	/* While the list is made (or grows: kept files being added), what is to
	 * come is not known: no figure of the space when it is done. */
	if (g_strcmp0(info->state, "listing") == 0) {
		ADD(card, axis_web_storage_text("help", "The list is being made. The space the run would free on each disk "
			"is shown when it is done."));
		return card;
	}
	if (p == NULL || p->volumes->len == 0) {
		ADD(card, axis_web_storage_text("help", "The list has no file, so the run changes no disk."));
		return card;
	}
	recycle = started && p->held > 0;
	ADD(card, axis_web_storage_text("help", started ? "What the run has freed on each disk so far, and what it is "
		"estimated to free still, beside the space each disk has now." : "What the run would free on each disk if it "
		"replaces the originals of every file within its caps, beside the space each disk has now."));

	columns[n].heading = "Disk";
	columns[n++].role = AXIS_WEB_COL_NAME;
	columns[n].heading = "State";
	columns[n++].role = AXIS_WEB_COL_STATE;
	columns[n].heading = "Size";
	columns[n++].role = AXIS_WEB_COL_SIZE;
	columns[n].heading = "Used";
	columns[n++].role = AXIS_WEB_COL_SIZE;
	columns[n].heading = "Free now";
	columns[n++].role = AXIS_WEB_COL_SIZE;
	if (started) {
		columns[n].heading = "Saved so far";
		columns[n++].role = AXIS_WEB_COL_SIZE;
	}
	if (recycle) {
		columns[n].heading = "Originals in the recycle folder";
		columns[n++].role = AXIS_WEB_COL_RANGE;
	}
	columns[n].heading = "Files to convert";
	columns[n++].role = AXIS_WEB_COL_COUNT;
	columns[n].heading = started ? "Still to come (estimate)" : "Saving (estimate)";
	columns[n++].role = AXIS_WEB_COL_SIZE;
	columns[n].heading = "Free when done (estimate)";
	columns[n++].role = AXIS_WEB_COL_SIZE;
	if (open) {
		columns[n].heading = "Room to convert";
		columns[n++].role = AXIS_WEB_COL_TEXT;
	}
	columns[n].heading = NULL;
	columns[n].role = 0;
	{
		HtmxNode *table = axis_web_table_new("conversion-run-space", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < p->volumes->len; i++) {
			const AxisConversionRunVolume *v = g_ptr_array_index(p->volumes, i);
			HtmxTr *row = htmx_tr_new();

			if (v->name != NULL) {
				HtmxNode *bdi = HTMX_NODE(htmx_bdi_new());

				htmx_node_set_text_content(bdi, v->name);
				ADD(row, cell_node(bdi));
			} else {
				ADD(row, cell_text("A disk Axis no longer has"));
			}
			ADD(row, cell_node(volume_badge(v)));
			ADD(row, known_size_cell(v, v->total_bytes));
			ADD(row, known_size_cell(v, MAX(v->total_bytes - v->free_bytes, 0)));
			ADD(row, known_size_cell(v, v->available_bytes));
			if (started)
				ADD(row, cell_size(v->saved));
			if (recycle) {
				if (v->held > 0) {
					g_autofree gchar *size = size_text(v->held);
					g_autofree gchar *when = axis_web_format_time(v->held_until_us, "");
					g_autofree gchar *text = g_strdup_printf("%s, removed after %s", size, when);

					ADD(row, cell_text(text));
				} else {
					ADD(row, cell_text(""));
				}
			}
			ADD(row, cell_count(v->to_come));
			ADD(row, cell_size(v->expected));
			ADD(row, known_size_cell(v, v->free_after));
			if (open) {
				if (v->blocked) {
					g_autofree gchar *have = size_text(v->available_bytes);
					g_autofree gchar *need = size_text(v->need_next);
					g_autofree gchar *text = g_strdup_printf("Too full to convert on: %s free, the next file needs %s",
						have, need);

					ADD(row, cell_text(text));
				} else {
					ADD(row, cell_text(v->need_next > 0 ? "Enough for the next file" : ""));
				}
			}
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}

	/* What the estimates are made of. */
	if (p->to_come > 0) {
		g_autofree gchar *text = p->corrected > 0 ?
			g_strdup_printf("The estimate of %" G_GINT64_FORMAT " of the %" G_GINT64_FORMAT " files to convert is corrected "
				"from the %" G_GINT64_FORMAT " results there are now of files of the same kind (encoder, codec, picture "
				"size and bitrate) converted with this version, at least %d of each kind; the others are the list's, from the "
				"model.", p->corrected, p->to_come, p->corrected_results, AXIS_CONVERSION_RUN_CORRECTION_FLOOR) :
			g_strdup_printf("Every estimate is the model's: no kind of file in the list has had %d files converted with "
				"this version yet.", AXIS_CONVERSION_RUN_CORRECTION_FLOOR);

		ADD(card, axis_web_storage_text("help", text));
	}
	if (open && p->to_come > 0) {
		g_autofree gchar *text = NULL;

		if (p->share > 0)
			text = g_strdup_printf("Of the %" G_GINT64_FORMAT " files this version has converted in runs, %" G_GINT64_FORMAT
				" saved nothing: a check rejected the converted file, the conversion failed, or the file was not smaller "
				"by the profile's minimum saving. The estimate takes the same share of the rest, %d%%, as saving nothing.",
				p->settled, p->nothing, (gint)(p->share * 100.0 + 0.5));
		else if (p->settled < AXIS_CONVERSION_RUN_CORRECTION_FLOOR)
			text = g_strdup_printf("Fewer than %d files of this version have been converted in runs, so the estimate "
				"takes every file as replaced. Some may save nothing: a file whose converted file is rejected by a check, "
				"or is not smaller by the profile's minimum saving, keeps its original.",
				AXIS_CONVERSION_RUN_CORRECTION_FLOOR);
		else
			text = g_strdup_printf("All %" G_GINT64_FORMAT " files this version has converted in runs saved space, so "
				"the estimate takes every file as replaced.", p->settled);
		ADD(card, axis_web_storage_text("help", text));
	}
	/* When the space comes back. */
	if (p->keep_original_s <= 0) {
		ADD(card, axis_web_storage_text("help", "A replaced original is deleted as soon as its converted file is in "
			"place and checked (Settings, \"Keep replaced originals for\" is 0), so the space comes back as each file is "
			"done."));
	} else {
		g_autofree gchar *keep = duration_text(p->keep_original_s);
		g_autofree gchar *text = g_strdup_printf("A replaced original stays in its disk's recycle folder for %s "
			"(Settings, \"Keep replaced originals for\"), and is removed at the next tidy-up after that, within 15 "
			"minutes, while the disk is online. Until then the disk holds both files: its free space first goes down by "
			"the size of the new file, and the original's space comes back only when the original is removed. Free when "
			"done counts every original as removed.", keep);

		ADD(card, axis_web_storage_text("help", text));
	}
	/* Trials or replacing is chosen at the start. */
	if (started && g_strcmp0(info->outcome, "trial") == 0) {
		g_autofree gchar *keep = duration_text(MAX(p->trial_keep_s, 60));
		g_autofree gchar *text = g_strdup_printf("This run makes trials: it replaces nothing and frees no space until it "
			"is switched to replacing originals, and the figures are what it would free then. Each trial's file takes "
			"space in its disk's work area for %s (Settings, \"Keep trial files for\").", keep);

		ADD(card, axis_web_storage_text("help", text));
	}
	ADD(card, axis_web_storage_text("help", "Size, used and free space are as each disk's last check found them "
		"(Storage). Free now is the space a conversion may use, which is what the free-space check below reads, and "
		"can be less than the space the disk reports as free: a file system keeps some back. A disk that is away or not recognised shows no figure: Axis does not guess it. A file being converted "
		"holds its output in its disk's work area until it is in place, and a conversion that would leave less than the "
		"free-space floor on its disk waits (Settings, \"Free space to keep when converting\"). A disk that has less "
		"free than the next file needs and that floor is too full to convert on, in every order: its files wait, "
		"and the run goes on with the other disks' files."));
	return card;
}

static HtmxResponse *
run_done(
	AxisWebRuns *self,
	HtmxRequest *request,
	gpointer     data
){
	RunWork *work = data;
	const AxisConversionRunInfo *info = work->info;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *title = NULL;
	const gchar *notice = done_text(htmx_request_get_query_param(request, "done"));
	AxisWebNotice placed;

	if (g_error_matches(work->error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", "There is no such conversion run.");
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	if (work->status_only)
		return fragment_response(status_block(info, work->in_flight));
	title = run_title(info->id);
	ADD(content, crumbs(0));
	ADD(content, heading(1, title));
	ADD(content, axis_web_page_intro(g_strcmp0(info->state, "ready") == 0 ? "The list is made: review it, take out "
		"what you do not want, cap it if you like, and start the run. Nothing has been converted yet." :
		"The run asks for one conversion of its list at a time (or as many as you allow), in the order below, through "
		"the same request, conditions and ten checks as a single conversion asked for from a file's page."));
	axis_web_notice_begin(&placed, request, FALSE, g_strdup(notice), HTMX_NODE(content));
	{
		HtmxNode *paused = axis_web_conversions_paused_notice(request, axis_conversion_runs_get_conversions(self->runs));

		if (paused != NULL)
			ADD(content, paused);
	}
	ADD(content, status_block(info, work->in_flight));
	{
		HtmxNode *kept = kept_notice(self, request, info, work->reasons);

		if (kept != NULL)
			ADD(content, kept);
	}
	if (work->held != NULL && work->held->len > 0 && g_strcmp0(info->state, "paused") == 0 &&
	    g_strcmp0(info->pause_code, "added") == 0)
		ADD(content, held_card(request, info, work->held, work->held_more, &placed));
	ADD(content, what_card(self, info));
	ADD(content, space_card(info, work->projection));
	if (g_strcmp0(info->state, "finished") != 0 && g_strcmp0(info->state, "cancelled") != 0 &&
	    g_strcmp0(info->state, "failed") != 0)
		ADD(content, controls_card(self, request, info, &placed));
	ADD(content, units_card(request, info, work->units, work->more, work->after, &placed));
	ADD(content, reasons_card(self, request, info, work->reasons, &placed));
	if (skips_any(work->skips))
		ADD(content, skips_card(info, work->skips));
	{
		HtmxNode *damaged = damaged_card(info, work->skips);

		if (damaged != NULL)
			ADD(content, damaged);
	}
	if (work->recent != NULL && work->recent->len > 0) {
		HtmxNode *card = axis_web_storage_card("Files finished last");

		ADD(card, axis_web_storage_text("help", "The files whose conversion ended last, newest first: done (with a note "
			"when a track it copied is damaged in the original too), skipped (not eligible any more, changed, not worth "
			"it, would not have been smaller) or failed, each with why."));
		ADD(card, entries_table(request, info, work->recent, "conversion-run-entries", FALSE, NULL));
		ADD(content, card);
	}
	ADD(content, estimates_card(info));
	axis_web_notice_end(&placed);
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
run_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	gboolean     status_only
){
	RunWork *work;
	gint64 id = axis_web_storage_param_id(params);
	gint64 after = 0;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such conversion run.");
	if (!query_number(request, "after", &after) || after > G_MAXINT32)
		return axis_web_error_respond(request, 400, "Bad request", "The address is not valid.");
	work = g_new0(RunWork, 1);
	work->id = id;
	work->after = (gint)after;
	work->status_only = status_only;
	return dispatch(user_data, request, run_read, run_done, work, run_work_free);
}

static HtmxResponse *
handle_run(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return run_page(request, params, user_data, FALSE);
}

static HtmxResponse *
handle_status(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	return run_page(request, params, user_data, TRUE);
}

/* ── A unit ─────────────────────────────────────────────────────── */

typedef struct
{
	gint64                 id;
	gint                   position;
	gint                   after;
	AxisConversionRunInfo *info;
	AxisConversionRunUnit *unit;
	GPtrArray             *entries;
	gboolean               more;
	GError                *error;
} UnitWork;

static void
unit_work_free(gpointer data)
{
	UnitWork *work = data;

	axis_conversion_run_info_free(work->info);
	axis_conversion_run_unit_free(work->unit);
	g_clear_pointer(&work->entries, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
unit_read(
	AxisWebRuns *self,
	gpointer     data
){
	UnitWork *work = data;

	if (!axis_conversion_runs_get(self->runs, work->id, &work->info, &work->error))
		return;
	if (!axis_conversion_runs_unit(self->runs, work->id, work->position, &work->unit, &work->error))
		return;
	axis_conversion_runs_entries(self->runs, work->id, work->position, work->after, AXIS_CONVERSION_RUN_ENTRY_PAGE,
		&work->entries, &work->more, &work->error);
}

static HtmxResponse *
unit_done(
	AxisWebRuns *self,
	HtmxRequest *request,
	gpointer     data
){
	UnitWork *work = data;
	const AxisConversionRunUnit *u = work->unit;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *progress = NULL;
	g_autofree gchar *kind = NULL;
	g_autofree gchar *title = NULL;
	gboolean changeable;
	HtmxNode *card;
	HtmxNode *facts;
	const gchar *notice = done_text(htmx_request_get_query_param(request, "done"));
	AxisWebNotice placed;

	if (g_error_matches(work->error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", work->error->message);
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	progress = unit_progress(u);
	kind = unit_kind_text(u);
	title = u->title != NULL ? (u->year > 0 ? g_strdup_printf("%s (%d)", u->title, u->year) : g_strdup(u->title)) :
		axis_library_name_display(u->rel_path);
	changeable = g_strcmp0(work->info->state, "ready") == 0 || g_strcmp0(work->info->state, "running") == 0 ||
		g_strcmp0(work->info->state, "paused") == 0 || g_strcmp0(work->info->state, "idle") == 0;
	ADD(content, crumbs(work->id));
	{
		HtmxNode *h1 = HTMX_NODE(htmx_h1_new());

		ADD(h1, unit_name(u));
		ADD(content, h1);
	}
	ADD(content, axis_web_page_intro(g_strcmp0(u->kind, "series") == 0 || g_strcmp0(u->kind, "folder") == 0 ?
		"A series of the run's list: its episodes are converted one after another, in season and episode order, before "
		"the run goes on to the next, so that the series is finished as a whole." :
		"A movie or file of the run's list."));
	axis_web_notice_begin(&placed, request, FALSE, g_strdup(notice), HTMX_NODE(content));
	card = axis_web_storage_card("Place in the run and progress");
	facts = axis_web_browser_facts_new();
	{
		g_autofree gchar *rank = g_strdup_printf("%d", u->position);
		g_autofree gchar *saving = saving_sentence(u->bytes, u->mid);

		axis_web_browser_fact(facts, "Rank in the list", rank);
		axis_web_browser_fact(facts, "What it is", kind);
		if (u->root_name != NULL)
			axis_web_browser_fact(facts, "Library folder", u->root_name);
		axis_web_browser_fact(facts, "Progress", progress);
		axis_web_browser_fact(facts, "Estimated saving", saving);
		if (u->done > 0) {
			g_autofree gchar *real = saving_sentence(u->done_before, u->done_after);

			axis_web_browser_fact(facts, "Saved so far", real);
		}
		if (u->beyond_cap)
			axis_web_browser_fact(facts, "Within the caps", "No: the run stops before it");
		if (u->removed)
			axis_web_browser_fact(facts, "Taken out", "Yes: what was not asked for yet is not converted");
	}
	ADD(card, facts);
	ADD(content, card);
	card = axis_web_storage_card(g_strcmp0(u->kind, "series") == 0 || g_strcmp0(u->kind, "folder") == 0 ? "Episodes" :
		"Files");
	if (work->entries == NULL || work->entries->len == 0)
		ADD(card, axis_web_storage_text("help", work->after > 0 ? "There is nothing after this." :
			"No file of this movie or series is in the list."));
	else
		ADD(card, entries_table(request, work->info, work->entries, "conversion-run-entries", changeable, &placed));
	{
		g_autofree gchar *base = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/units/%d", work->id, u->position);
		g_autofree gchar *first = work->after > 0 ? g_strdup(base) : NULL;
		g_autofree gchar *next = work->more && work->entries->len > 0 ? g_strdup_printf("%s?after=%d", base,
			((const AxisConversionRunEntry *)g_ptr_array_index(work->entries, work->entries->len - 1))->position) : NULL;

		ADD(card, axis_web_browser_pager(first, next));
	}
	ADD(content, card);
	axis_web_notice_end(&placed);
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static gint64
param_number(
	GHashTable  *params,
	const gchar *name
){
	const gchar *text = params != NULL ? g_hash_table_lookup(params, name) : NULL;
	guint64 n = 0;

	if (text == NULL || !g_ascii_string_to_unsigned(text, 10, 1, (guint64)G_MAXINT32, &n, NULL))
		return 0;
	return (gint64)n;
}

static HtmxResponse *
handle_unit(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	UnitWork *work;
	gint64 id = axis_web_storage_param_id(params);
	gint64 position = param_number(params, "pos");
	gint64 after = 0;

	if (id <= 0 || position <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such movie or series in this run.");
	if (!query_number(request, "after", &after) || after > G_MAXINT32)
		return axis_web_error_respond(request, 400, "Bad request", "The address is not valid.");
	work = g_new0(UnitWork, 1);
	work->id = id;
	work->position = (gint)position;
	work->after = (gint)after;
	return dispatch(user_data, request, unit_read, unit_done, work, unit_work_free);
}

/* ── What is not in the list ────────────────────────────────────── */

typedef struct
{
	gint64     id;
	gchar     *reason;
	gint64     after_size;
	gint64     after_file;
	gint64     files;
	GPtrArray *list;
	gboolean   more;
	GError    *error;
} LeftWork;

static void
left_work_free(gpointer data)
{
	LeftWork *work = data;

	g_free(work->reason);
	g_clear_pointer(&work->list, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
left_read(
	AxisWebRuns *self,
	gpointer     data
){
	LeftWork *work = data;

	axis_conversion_runs_excluded(self->runs, work->id, work->reason, work->after_size, work->after_file,
		AXIS_CONVERSION_RUN_ENTRY_PAGE, &work->list, &work->more, &work->error);
}

static HtmxResponse *
left_done(
	AxisWebRuns *self,
	HtmxRequest *request,
	gpointer     data
){
	static const AxisWebColumn columns[] = {
		{ "File", AXIS_WEB_COL_NAME },
		{ "Library folder", AXIS_WEB_COL_TEXT },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ NULL, 0 }
	};
	static const AxisWebColumn kept_columns[] = {
		{ "File", AXIS_WEB_COL_NAME },
		{ "Why Axis keeps it", AXIS_WEB_COL_TEXT },
		{ "Library folder", AXIS_WEB_COL_TEXT },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ NULL, 0 }
	};
	LeftWork *work = data;
	gboolean kept = g_strcmp0(work->reason, "kept") == 0;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *label = NULL;
	HtmxNode *card;
	guint i;

	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	label = g_strdup_printf("Files left out of conversion run %" G_GINT64_FORMAT ": %s", work->id,
		axis_conversion_run_reason_label(work->reason));
	ADD(content, crumbs(work->id));
	ADD(content, heading(1, label));
	ADD(content, axis_web_page_intro(axis_conversion_run_reason_help(work->reason)));
	card = axis_web_storage_card("Files left out for this reason");
	if (work->list->len == 0) {
		ADD(card, axis_web_storage_text("help", "There is no file left out for this reason."));
	} else {
		HtmxNode *table = axis_web_table_new("conversion-run-left-out", kept ? kept_columns : columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < work->list->len; i++) {
			const AxisConversionRunExcluded *x = g_ptr_array_index(work->list, i);
			HtmxTr *row = htmx_tr_new();

			if (x->rel_path != NULL) {
				g_autofree gchar *href = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, x->file_id);
				HtmxA *a = htmx_a_new_with_href(href);

				ADD(a, axis_web_browser_name_node(x->rel_path));
				ADD(row, cell_node(HTMX_NODE(a)));
			} else {
				ADD(row, cell_text("(no longer in the library)"));
			}
			/* As each file is now (brought-over-not-kept): a run planned
			 * before it left the files brought over out as kept. */
			if (kept)
				ADD(row, cell_text(x->kept ? "You chose \"Keep it by hand\" on its movie or series" :
					g_strcmp0(x->kept_how, "brought") == 0 ? "Brought over: not kept any more, a new run would list it" :
					"Not kept any more: a new run would list it"));
			ADD(row, cell_text(x->root_name));
			ADD(row, cell_size(x->size));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	{
		const AxisConversionRunExcluded *last = work->list->len > 0 ?
			g_ptr_array_index(work->list, work->list->len - 1) : NULL;
		g_autofree gchar *first = work->after_file > 0 ? g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT
			"/left-out?reason=%s", work->id, work->reason) : NULL;
		g_autofree gchar *next = work->more && last != NULL ? g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT
			"/left-out?reason=%s&size=%" G_GINT64_FORMAT "&file=%" G_GINT64_FORMAT, work->id, work->reason, last->size,
			last->file_id) : NULL;

		ADD(card, axis_web_browser_pager(first, next));
	}
	ADD(content, card);
	return axis_web_page_respond(request, label, HTMX_NODE(content));
}

static gboolean
reason_valid(const gchar *reason)
{
	const gchar *p;

	if (reason == NULL || reason[0] == '\0' || strlen(reason) > 32)
		return FALSE;
	for (p = reason; *p != '\0'; p++) {
		if (!g_ascii_islower(*p) && !g_ascii_isdigit(*p) && *p != '_')
			return FALSE;
	}
	return TRUE;
}

static HtmxResponse *
handle_left_out(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	LeftWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *reason = htmx_request_get_query_param(request, "reason");
	gint64 size = 0;
	gint64 file = 0;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such conversion run.");
	if (!reason_valid(reason) || !query_number(request, "size", &size) || !query_number(request, "file", &file))
		return axis_web_error_respond(request, 400, "Bad request", "The address is not valid.");
	work = g_new0(LeftWork, 1);
	work->id = id;
	work->reason = g_strdup(reason);
	work->after_size = size;
	work->after_file = file;
	return dispatch(user_data, request, left_read, left_done, work, left_work_free);
}

/* ── What was skipped ───────────────────────────────────────────── */

typedef struct
{
	gint64                 id;
	gchar                 *reason;
	gint                   after;
	AxisConversionRunInfo *info;
	GPtrArray             *entries;
	gboolean               more;
	GPtrArray             *evidence;
	GError                *error;
} SkippedWork;

static void
skipped_work_free(gpointer data)
{
	SkippedWork *work = data;

	g_free(work->reason);
	axis_conversion_run_info_free(work->info);
	g_clear_pointer(&work->entries, g_ptr_array_unref);
	g_clear_pointer(&work->evidence, g_ptr_array_unref);
	g_clear_error(&work->error);
	g_free(work);
}

static void
skipped_read(
	AxisWebRuns *self,
	gpointer     data
){
	SkippedWork *work = data;

	if (!axis_conversion_runs_get(self->runs, work->id, &work->info, &work->error))
		return;
	axis_conversion_runs_skipped(self->runs, work->id, work->reason, work->after, AXIS_CONVERSION_RUN_ENTRY_PAGE,
		&work->entries, &work->more, &work->evidence, &work->error);
}

/* Whether a file skipped with @code is remembered for the run's version, so
 * that asking for it on its own with that version is refused (gate 13). */
static gboolean
skip_remembered(const gchar *code)
{
	return g_strcmp0(code, "not_smaller") == 0 || g_strcmp0(code, "check_9") == 0;
}

static HtmxNode *
para(const gchar *text)
{
	HtmxP *p = htmx_p_new();

	htmx_node_set_text_content(HTMX_NODE(p), text);
	return HTMX_NODE(p);
}

/* The files of one skip reason: each with its size, what was found (its
 * words, its conversion, or the conversions it was skipped on), and a way
 * to convert it anyway where one can be asked for. */
static HtmxNode *
skipped_table(
	const AxisConversionRunInfo *info,
	GPtrArray                   *entries,
	GPtrArray                   *evidence
){
	static const AxisWebColumn columns[] = {
		{ "File", AXIS_WEB_COL_NAME },
		{ "Size", AXIS_WEB_COL_SIZE },
		{ "What was found", AXIS_WEB_COL_WIDE },
		{ "Action", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new("conversion-run-skipped-files", columns);
	HtmxTbody *body = htmx_tbody_new();
	g_autofree gchar *revision = g_strdup_printf("%" G_GINT64_FORMAT, info->revision_id);
	const gchar *outcome = g_strcmp0(info->outcome, "replace") == 0 ? "replace" : "trial";
	guint k = 0;
	guint i;

	for (i = 0; i < entries->len; i++) {
		const AxisConversionRunEntry *e = g_ptr_array_index(entries, i);
		g_autofree gchar *row_id = g_strdup_printf("run-skipped-%" G_GINT64_FORMAT, e->id);
		HtmxTr *row = htmx_tr_new();
		HtmxDiv *found = htmx_div_new();
		HtmxUl *on = NULL;

		htmx_element_set_id(HTMX_ELEMENT(row), row_id);
		ADD(row, cell_node(entry_name(e, TRUE)));
		ADD(row, cell_size(e->size));
		ADD(found, para(e->reason_text != NULL ? e->reason_text : "No reason was recorded."));
		if (e->conversion_id > 0) {
			g_autofree gchar *href = g_strdup_printf("/conversions/%" G_GINT64_FORMAT, e->conversion_id);
			g_autofree gchar *text = g_strdup_printf("Conversion %" G_GINT64_FORMAT ": its checks and what it found",
				e->conversion_id);
			HtmxP *p = htmx_p_new();

			ADD(p, link_text(href, text));
			ADD(found, p);
		}
		/* The evidence is in entry order, as the entries are. */
		while (evidence != NULL && k < evidence->len &&
		       ((const AxisConversionRunEvidence *)g_ptr_array_index(evidence, k))->entry_id < e->id)
			k++;
		while (evidence != NULL && k < evidence->len &&
		       ((const AxisConversionRunEvidence *)g_ptr_array_index(evidence, k))->entry_id == e->id) {
			const AxisConversionRunEvidence *ev = g_ptr_array_index(evidence, k++);
			const gchar *slash = ev->name != NULL ? strrchr(ev->name, '/') : NULL;
			g_autofree gchar *href = g_strdup_printf("/conversions/%" G_GINT64_FORMAT, ev->conversion_id);
			HtmxLi *li = htmx_li_new();

			if (on == NULL) {
				ADD(found, para("Skipped on the results of these conversions:"));
				on = htmx_ul_new();
			}
			ADD(li, link_text(href, slash != NULL ? slash + 1 : ev->name));
			ADD(on, li);
		}
		if (on != NULL)
			ADD(found, on);
		ADD(row, cell_node(HTMX_NODE(found)));
		if (damaged_code(e->reason_code)) {
			ADD(row, cell_text("Converted: its conversion says what each check found."));
		} else if (e->file_id > 0 && !skip_remembered(e->reason_code)) {
			HtmxForm *form = htmx_form_new();
			g_autofree gchar *file = g_strdup_printf("%" G_GINT64_FORMAT, e->file_id);

			/* The single conversion's own page, which says what happens. */
			htmx_element_set_attribute(HTMX_ELEMENT(form), "action", "/conversions/new");
			htmx_element_set_attribute(HTMX_ELEMENT(form), "method", "get");
			htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
			ADD(form, axis_web_auth_hidden("file", file));
			ADD(form, axis_web_auth_hidden("revision", revision));
			ADD(form, axis_web_auth_hidden("outcome", outcome));
			ADD(form, axis_web_auth_button("Convert it anyway", "button-small"));
			ADD(row, cell_node(HTMX_NODE(form)));
		} else if (skip_remembered(e->reason_code)) {
			ADD(row, cell_text("Remembered for this version: a new version of the profile tries it again."));
		} else {
			ADD(row, cell_text(""));
		}
		ADD(body, row);
	}
	ADD(table, body);
	return table;
}

static HtmxResponse *
skipped_done(
	AxisWebRuns *self,
	HtmxRequest *request,
	gpointer     data
){
	SkippedWork *work = data;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autofree gchar *what = NULL;
	g_autofree gchar *help = NULL;
	g_autofree gchar *title = NULL;
	HtmxNode *card;

	if (g_error_matches(work->error, AXIS_CONVERSION_ERROR, AXIS_CONVERSION_ERROR_NOT_FOUND))
		return axis_web_error_respond(request, 404, "Not found", "There is no such conversion run.");
	if (work->error != NULL)
		return axis_web_internal_error(request, work->error);
	what = axis_conversion_run_skip_label(work->reason);
	help = axis_conversion_run_skip_help(work->reason);
	/* Files converted with a track damaged in the original too are listed
	 * as the skips are, and are not skipped. */
	if (damaged_code(work->reason))
		title = g_strdup_printf("Files converted by conversion run %" G_GINT64_FORMAT " with a track already damaged in "
			"the original", work->id);
	else
		title = g_strdup_printf("Files skipped by conversion run %" G_GINT64_FORMAT ": %s", work->id, what);
	ADD(content, crumbs(work->id));
	ADD(content, heading(1, title));
	ADD(content, axis_web_page_intro(help));
	card = axis_web_storage_card(damaged_code(work->reason) ? "Files converted so" : "Files skipped for this reason");
	if (work->entries->len == 0)
		ADD(card, axis_web_storage_text("help", damaged_code(work->reason) ? "There is no file converted so." :
			"There is no file skipped for this reason."));
	else
		ADD(card, skipped_table(work->info, work->entries, work->evidence));
	{
		const AxisConversionRunEntry *last = work->entries->len > 0 ?
			g_ptr_array_index(work->entries, work->entries->len - 1) : NULL;
		g_autofree gchar *first = work->after > 0 ? g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT
			"/skipped?reason=%s", work->id, work->reason) : NULL;
		g_autofree gchar *next = work->more && last != NULL ? g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT
			"/skipped?reason=%s&after=%d", work->id, work->reason, last->position) : NULL;

		ADD(card, axis_web_browser_pager(first, next));
	}
	ADD(content, card);
	return axis_web_page_respond(request, title, HTMX_NODE(content));
}

static HtmxResponse *
handle_skipped(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SkippedWork *work;
	gint64 id = axis_web_storage_param_id(params);
	const gchar *reason = htmx_request_get_query_param(request, "reason");
	gint64 after = 0;

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such conversion run.");
	if (!reason_valid(reason) || !query_number(request, "after", &after) || after > G_MAXINT32)
		return axis_web_error_respond(request, 400, "Bad request", "The address is not valid.");
	work = g_new0(SkippedWork, 1);
	work->id = id;
	work->reason = g_strdup(reason);
	work->after = (gint)after;
	return dispatch(user_data, request, skipped_read, skipped_done, work, skipped_work_free);
}

/* ── Actions ────────────────────────────────────────────────────── */

typedef enum
{
	ACT_START,
	ACT_PAUSE,
	ACT_RESUME,
	ACT_CANCEL,
	ACT_REPLACE,
	ACT_LIMITS,
	ACT_REMOVE_UNIT,
	ACT_REMOVE_ENTRY,
	ACT_INCLUDE_KEPT,
	ACT_STOP_STANDING,
	ACT_CONFIRM_ADDED,
	ACT_REMOVE_HOURS
} Act;

typedef struct
{
	Act                      act;
	gint64                   id;
	gint64                   target;	/* a unit's position, an entry */
	gint                     unit;	/* the unit's page to go back to */
	gint                     after;	/* the page of the list to go back to */
	AxisConversionOutcome    outcome;
	gboolean                 confirmed;
	gint64                   kept_seen;	/* the files Axis keeps the page showed (a switch to replacing) */
	AxisConversionRunLimits  limits;
	gchar                   *user;
	GError                  *error;
} ActWork;

static void
act_work_free(gpointer data)
{
	ActWork *work = data;

	g_free(work->user);
	g_clear_error(&work->error);
	g_free(work);
}

/* The hours taken off, every other limit as it is stored (the form's figures
 * are rounded up). */
static void
remove_hours(
	AxisWebRuns *self,
	ActWork     *work
){
	g_autoptr(AxisConversionRunInfo) info = NULL;
	AxisConversionRunLimits limits;

	if (!axis_conversion_runs_get(self->runs, work->id, &info, &work->error))
		return;
	limits.at_once = info->at_once;
	limits.cap_files = info->cap_files;
	limits.cap_bytes = info->cap_bytes;
	limits.cap_seconds = info->cap_seconds;
	limits.window_start = limits.window_end = -1;
	axis_conversion_runs_set_limits(self->runs, work->id, &limits, work->user, &work->error);
}

static void
act_run(
	AxisWebRuns *self,
	gpointer     data
){
	ActWork *work = data;

	switch (work->act) {
	case ACT_START:
		axis_conversion_runs_start(self->runs, work->id, work->outcome, work->confirmed, work->user, &work->error);
		break;
	case ACT_PAUSE:
		axis_conversion_runs_pause(self->runs, work->id, work->user, &work->error);
		break;
	case ACT_RESUME:
		axis_conversion_runs_resume(self->runs, work->id, work->user, &work->error);
		break;
	case ACT_CANCEL:
		axis_conversion_runs_cancel(self->runs, work->id, work->user, &work->error);
		break;
	case ACT_REPLACE:
		axis_conversion_runs_replace(self->runs, work->id, work->confirmed, work->kept_seen, work->user, &work->error);
		break;
	case ACT_LIMITS:
		axis_conversion_runs_set_limits(self->runs, work->id, &work->limits, work->user, &work->error);
		break;
	case ACT_REMOVE_HOURS:
		remove_hours(self, work);
		break;
	case ACT_REMOVE_UNIT:
		axis_conversion_runs_remove_unit(self->runs, work->id, (gint)work->target, work->user, &work->error);
		break;
	case ACT_INCLUDE_KEPT:
		axis_conversion_runs_include_kept(self->runs, work->id, work->confirmed, work->user, &work->error);
		break;
	case ACT_STOP_STANDING:
		axis_conversion_runs_stop_standing(self->runs, work->id, work->user, &work->error);
		break;
	case ACT_CONFIRM_ADDED:
		axis_conversion_runs_confirm_added(self->runs, work->id, work->user, &work->error);
		break;
	default:
		axis_conversion_runs_remove_entry(self->runs, work->id, work->target, work->user, &work->error);
		break;
	}
}

static HtmxResponse *
act_done(
	AxisWebRuns *self,
	HtmxRequest *request,
	gpointer     data
){
	static const gchar *const keys[] = {
		"started", "paused", "resumed", "cancelled", "replacing", "limits", "removed", "removed", "kept", "standing_off",
		"confirmed", "limits"
	};
	ActWork *work = data;
	g_autofree gchar *location = NULL;
	g_autofree gchar *place = NULL;

	if (work->error != NULL)
		return error_page(request, work->error);
	axis_web_storage_audit(request, "conversion run %" G_GINT64_FORMAT ": %s", work->id, keys[work->act]);
	if (work->act == ACT_REMOVE_ENTRY && work->unit > 0) {
		/* The row it was taken out of, on the unit's page. */
		location = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/units/%d", work->id, work->unit);
		place = g_strdup_printf("run-entry-%" G_GINT64_FORMAT, work->target);
	} else if (work->act == ACT_REMOVE_ENTRY) {
		/* Taken out of the files held for a person, on the run's page. */
		location = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, work->id);
		place = g_strdup("run-held");
	} else if (work->act == ACT_REMOVE_UNIT) {
		/* The row stays in its page of the list, marked taken out. */
		location = work->after > 0 ? g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "?after=%d", work->id,
			work->after) : g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, work->id);
		place = g_strdup_printf("run-unit-%d", (gint)work->target);
	} else if (work->act == ACT_INCLUDE_KEPT) {
		location = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, work->id);
		place = g_strdup("run-left-out");
	} else {
		location = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, work->id);
		place = g_strdup("run-controls");
	}
	return axis_web_place_redirect(request, location, work->act == ACT_REMOVE_ENTRY ? "removed" : keys[work->act],
		place);
}

/* A form's number (empty: 0); FALSE when it is not one. */
static gboolean
form_number(
	HtmxRequest *request,
	const gchar *name,
	gint64       max,
	gint64      *value
){
	const gchar *text = htmx_request_get_form_value(request, name);
	guint64 n = 0;

	*value = 0;
	if (text == NULL || text[0] == '\0')
		return TRUE;
	if (!g_ascii_string_to_unsigned(text, 10, 0, (guint64)max, &n, NULL))
		return FALSE;
	*value = (gint64)n;
	return TRUE;
}

/* "HH:MM" (empty: -1); FALSE when it is not a time. */
static gboolean
form_clock(
	HtmxRequest *request,
	const gchar *name,
	gint        *minute
){
	const gchar *text = htmx_request_get_form_value(request, name);
	guint64 hours = 0;
	guint64 minutes = 0;
	g_auto(GStrv) parts = NULL;

	*minute = -1;
	if (text == NULL || text[0] == '\0')
		return TRUE;
	parts = g_strsplit(text, ":", 3);
	if (g_strv_length(parts) != 2 || !g_ascii_string_to_unsigned(parts[0], 10, 0, 23, &hours, NULL) ||
	    !g_ascii_string_to_unsigned(parts[1], 10, 0, 59, &minutes, NULL))
		return FALSE;
	*minute = (gint)(hours * 60 + minutes);
	return TRUE;
}

static HtmxResponse *
act(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	Act          what
){
	ActWork *work;
	gint64 id = axis_web_storage_param_id(params);

	if (id <= 0)
		return axis_web_error_respond(request, 404, "Not found", "There is no such conversion run.");
	work = g_new0(ActWork, 1);
	work->act = what;
	work->id = id;
	work->user = g_strdup(axis_web_request_get_username(request));
	work->confirmed = axis_web_storage_form_yes(request, "confirm");
	if (what == ACT_START) {
		if (!axis_conversion_outcome_from_string(htmx_request_get_form_value(request, "outcome"), &work->outcome)) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "Choose trials or replacing originals.");
		}
		if (work->outcome == AXIS_CONVERSION_REPLACE && !work->confirmed) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "Replacing originals deletes them: tick the box to "
				"confirm.");
		}
	}
	if (what == ACT_REPLACE && !work->confirmed) {
		act_work_free(work);
		return axis_web_error_respond(request, 400, "Not done", "Replacing originals deletes them: tick the box to "
			"confirm.");
	}
	if (what == ACT_REPLACE) {
		guint64 seen = 0;

		/* A form without the count covers none of the files Axis keeps. */
		if (axis_web_storage_form_u64(request, "kept_seen", &seen) && seen <= G_MAXINT32)
			work->kept_seen = (gint64)seen;
	}
	if (what == ACT_LIMITS) {
		gint64 at_once = 0;
		gint64 gib = 0;
		gint64 hours = 0;

		if (!form_number(request, "at_once", AXIS_CONVERSION_RUN_MAX_AT_ONCE, &at_once) ||
		    !form_number(request, "cap_files", G_MAXINT32, &work->limits.cap_files) ||
		    !form_number(request, "cap_gib", G_GINT64_CONSTANT(1) << 33, &gib) ||
		    !form_number(request, "cap_hours", 24 * 366, &hours) ||
		    !form_clock(request, "window_from", &work->limits.window_start) ||
		    !form_clock(request, "window_to", &work->limits.window_end)) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "A limit is not a number, or an hour is not HH:MM.");
		}
		work->limits.at_once = (gint)MAX(at_once, 1);
		work->limits.cap_bytes = gib * G_GINT64_CONSTANT(1073741824);
		work->limits.cap_seconds = hours * 3600;
	}
	if (what == ACT_REMOVE_UNIT) {
		gint64 after = 0;

		work->target = param_number(params, "pos");
		if (work->target <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 404, "Not found", "There is no such movie or series in this run.");
		}
		/* The page of the list it was taken out on. */
		if (!form_number(request, "after", G_MAXINT32, &after)) {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not done", "The page of the list is not a number.");
		}
		work->after = (gint)after;
	}
	if (what == ACT_REMOVE_ENTRY) {
		const gchar *text = params != NULL ? g_hash_table_lookup(params, "entry") : NULL;
		guint64 n = 0;
		guint64 unit = 0;

		if (text == NULL || !g_ascii_string_to_unsigned(text, 10, 1, (guint64)G_MAXINT64, &n, NULL)) {
			act_work_free(work);
			return axis_web_error_respond(request, 404, "Not found", "There is no such file in the run.");
		}
		work->target = (gint64)n;
		/* Back to the unit's page it was taken out on. */
		if (axis_web_storage_form_u64(request, "unit", &unit) && unit > 0 && unit <= G_MAXINT32)
			work->unit = (gint)unit;
	}
	return dispatch(user_data, request, act_run, act_done, work, act_work_free);
}

static HtmxResponse *
handle_start(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_START);
}

static HtmxResponse *
handle_pause(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_PAUSE);
}

static HtmxResponse *
handle_resume(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_RESUME);
}

static HtmxResponse *
handle_cancel(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_CANCEL);
}

static HtmxResponse *
handle_replace(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_REPLACE);
}

static HtmxResponse *
handle_limits(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_LIMITS);
}

static HtmxResponse *
handle_remove_hours(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_REMOVE_HOURS);
}

static HtmxResponse *
handle_remove_unit(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_REMOVE_UNIT);
}

static HtmxResponse *
handle_remove_entry(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_REMOVE_ENTRY);
}

static HtmxResponse *
handle_include_kept(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_INCLUDE_KEPT);
}

static HtmxResponse *
handle_stop_standing(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_STOP_STANDING);
}

static HtmxResponse *
handle_confirm_added(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return act(request, params, user_data, ACT_CONFIRM_ADDED);
}

/* ── The dashboard ──────────────────────────────────────────────── */

/* A run on the dashboard: what its page reads for its progress. */
typedef struct
{
	AxisConversionRunInfo *info;
	GPtrArray             *in_flight;	/* read for one file only, else NULL */
} DashRun;

typedef struct
{
	GPtrArray *runs;	/* of DashRun* */
	gint64     others;	/* not finished either, and not shown */
	gint64     taken_us;
} DashFigures;

static void
dash_run_free(DashRun *run)
{
	axis_conversion_run_info_free(run->info);
	g_clear_pointer(&run->in_flight, g_ptr_array_unref);
	g_free(run);
}

static void
dashboard_free(gpointer data)
{
	DashFigures *figures = data;

	g_ptr_array_unref(figures->runs);
	g_free(figures);
}

/*
 * One statement while no run is unfinished.  Else, for each run shown, the
 * five of its page's progress (counts and sums grouped by the database), and
 * one more for a run with one file in flight, which is named: no entry of a
 * list is read beyond that one.
 */
static gpointer
dashboard_collect(gpointer user_data)
{
	AxisWebRuns *self = user_data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) unfinished = NULL;
	DashFigures *figures;
	gint64 total = 0;
	guint i;

	if (!axis_conversion_runs_unfinished(self->runs, DASH_RUNS, &unfinished, &total, &error)) {
		g_debug("dashboard: cannot read the conversion runs: %s", error->message);
		return NULL;
	}
	/* Never NULL for none: a started dashboard keeps what a part last gave
	 * when it gives nothing, and a run that ended would stay on it. */
	figures = g_new0(DashFigures, 1);
	figures->runs = g_ptr_array_new_with_free_func((GDestroyNotify)dash_run_free);
	figures->others = total - unfinished->len;
	figures->taken_us = g_get_real_time();
	for (i = 0; i < unfinished->len; i++) {
		const AxisConversionRunInfo *row = g_ptr_array_index(unfinished, i);
		DashRun *run = g_new0(DashRun, 1);

		g_ptr_array_add(figures->runs, run);
		if (!axis_conversion_runs_get(self->runs, row->id, &run->info, &error) ||
		    (run->info->asked == 1 &&
		     !axis_conversion_runs_in_flight(self->runs, row->id, &run->in_flight, &error))) {
			g_debug("dashboard: cannot read conversion run %" G_GINT64_FORMAT ": %s", row->id, error->message);
			dashboard_free(figures);
			return NULL;
		}
	}
	return figures;
}

static HtmxNode *
dash_span(const gchar *text)
{
	HtmxSpan *span = htmx_span_new();

	htmx_node_set_text_content(HTMX_NODE(span), text);
	return HTMX_NODE(span);
}

/* What is converted or checked now: the file and how far it is, or how many
 * files.  NULL for nothing. */
static HtmxNode *
dash_now(const DashRun *run)
{
	HtmxP *line;

	if (run->info->asked > 1) {
		g_autofree gchar *text = g_strdup_printf("Now: %" G_GINT64_FORMAT " files are being converted or checked.",
			run->info->asked);

		return axis_web_storage_text(NULL, text);
	}
	if (run->in_flight == NULL || run->in_flight->len == 0)
		return NULL;
	line = htmx_p_new();
	{
		const AxisConversionRunEntry *e = g_ptr_array_index(run->in_flight, 0);
		AxisConversionProgress progress;
		g_autofree gchar *how = NULL;
		g_autofree gchar *text = NULL;

		axis_conversion_progress(e->conversion_state, e->outcome, e->job_state, e->job_fraction, e->job_running_s,
			e->verify_state, e->verify_fraction, e->verify_running_s, e->duration_ms, &progress);
		how = progress.stage != NULL ? axis_web_conversions_progress_text(&progress) :
			g_strdup(axis_conversion_state_label(e->conversion_state));
		text = g_strdup_printf(". %s", how);
		ADD(line, dash_span("Now: "));
		ADD(line, entry_name(e, TRUE));
		ADD(line, dash_span(text));
	}
	return HTMX_NODE(line);
}

/* One run: what it is, where it is and why, what it saved, and the way to
 * its page. */
static HtmxNode *
dash_run_new(const DashRun *run)
{
	const AxisConversionRunInfo *info = run->info;
	g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, info->id);
	g_autofree gchar *name = run_title(info->id);
	g_autofree gchar *profile = profile_text(info);
	g_autofree gchar *definition = g_strdup_printf("%s. %s. %s.%s", info->scope_text, profile, outcome_text(info),
		info->standing ? " " STANDING_TEXT "." : "");
	g_autoptr(GPtrArray) limits = run_limits(info, FALSE);
	g_autofree gchar *why = NULL;
	HtmxDiv *piece = htmx_div_new();
	HtmxP *line = htmx_p_new();
	HtmxNode *now;
	gint64 listed = info->waiting + info->asked + info->done + info->skipped + info->failed;
	gint64 estimate;
	gint64 since = 0;
	gboolean capped;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(piece), "dash-piece");
	htmx_element_add_class(HTMX_ELEMENT(piece), "dash-run");
	ADD(line, axis_web_browser_link(href, name));
	ADD(line, dash_span(" "));
	ADD(line, run_badge(info));
	ADD(piece, line);
	ADD(piece, axis_web_storage_text(NULL, definition));
	if (limits->len > 0) {
		g_autoptr(GString) text = g_string_new(NULL);

		for (i = 0; i < limits->len; i++) {
			const Limit *limit = g_ptr_array_index(limits, i);

			g_string_append_printf(text, "%s%s: %s.", i > 0 ? " " : "", limit->label, limit->text);
		}
		ADD(piece, axis_web_storage_text("help", text->str));
	}
	if (g_strcmp0(info->state, "listing") == 0) {
		g_autofree gchar *how = list_text(info);
		g_autofree gchar *text = g_strdup_printf("%s: %s", LIST_LABEL(info), how);

		ADD(piece, axis_web_storage_text(NULL, text));
	}
	why = why_text(info, &since);
	if (why != NULL) {
		g_autofree gchar *when = since > 0 ? axis_web_format_time(since, "") : NULL;
		g_autofree gchar *text = when != NULL ? g_strdup_printf("%s Since %s.", why, when) : g_strdup(why);

		ADD(piece, axis_web_storage_text(g_strcmp0(info->state, "paused") == 0 ? "notice notice-warning" : "notice",
			text));
	}
	if (listed > 0) {
		g_autoptr(GString) counts = g_string_new(NULL);

		g_string_append_printf(counts, "%" G_GINT64_FORMAT " done", info->done);
		if (info->skipped > 0)
			g_string_append_printf(counts, ", %" G_GINT64_FORMAT " skipped", info->skipped);
		if (info->failed > 0)
			g_string_append_printf(counts, ", %" G_GINT64_FORMAT " failed", info->failed);
		if (info->asked > 0)
			g_string_append_printf(counts, ", %" G_GINT64_FORMAT " in flight", info->asked);
		g_string_append_printf(counts, ", %" G_GINT64_FORMAT " waiting", info->waiting);
		ADD(piece, files_bar(info));
		ADD(piece, axis_web_storage_text(NULL, counts->str));
	}
	if (info->done > 0) {
		g_autofree gchar *saved = saved_text(info);
		g_autofree gchar *text = g_strdup_printf("Saved so far: %s.", saved);

		ADD(piece, axis_web_storage_text(NULL, text));
	}
	estimate = run_estimate(info, &capped);
	if (estimate > 0) {
		g_autofree gchar *size = size_text(estimate);
		g_autofree gchar *text = g_strdup_printf("Estimated saving of %s: about %s.", capped ?
			"the files within its caps" : "the whole run", size);

		ADD(piece, axis_web_storage_text(NULL, text));
	}
	now = dash_now(run);
	if (now != NULL)
		ADD(piece, now);
	{
		AxisWebActionRow *row = axis_web_action_row_new(NULL);

		axis_web_action_row_set_small(row);
		axis_web_action_row_link(row, AXIS_WEB_ACTION_PLAIN, href, "Open run");
		ADD(piece, axis_web_action_row_end(row));
	}
	return HTMX_NODE(piece);
}

static void
dashboard_render(
	AxisWebDashboard *board,
	HtmxRequest      *request,
	gpointer          data,
	gpointer          user_data
){
	const DashFigures *figures = data;
	gint position = 0;
	guint i;

	/* The pages of the runs are an administrator's, and so is this. */
	if (figures == NULL || figures->runs->len == 0 || !axis_web_request_is_admin(request))
		return;
	for (i = 0; i < figures->runs->len; i++)
		axis_web_dashboard_add(board, AXIS_WEB_DASHBOARD_RUNS, position++, "/conversions/runs",
			dash_run_new(g_ptr_array_index(figures->runs, i)));
	if (figures->others > 0) {
		g_autofree gchar *text = g_strdup_printf("and %" G_GINT64_FORMAT " more", figures->others);
		HtmxP *line = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(line), "card-foot");
		ADD(line, axis_web_browser_link("/conversions/runs", text));
		axis_web_dashboard_add(board, AXIS_WEB_DASHBOARD_RUNS, position++, NULL, HTMX_NODE(line));
	}
	axis_web_dashboard_add(board, AXIS_WEB_DASHBOARD_RUNS, position, NULL,
		axis_web_dashboard_as_of("As of", figures->taken_us));
	/* A paused run is the attention source's to say too, below. */
	(void)user_data;
}

/* ── What needs attention ───────────────────────────────────────── */

/*
 * The conversion runs that wait for a person (add-attention-notices, slice
 * N2), one item each (the newest five; more are one line), from one
 * statement over the few rows of conversion_run:
 *
 *   paused by itself  failures in a row, refusals, a crash or a bad trial
 *                     stopped it: only a person's Resume ends that, and
 *                     nothing of the run is converted meanwhile: "Waiting for
 *                     you".
 *   paused by a       the person knows: "Worth a look", so that a run paused
 *   person, or ready  for the night, or planned and not started, is not
 *   and not started   forgotten.
 *
 * A paused run has no wait: it does not end by itself.  A run that is ready
 * is a notice AXIS_ATTENTION_READY_WAIT_S after its list was finished: the
 * person who planned it is usually on its page then and starts it or throws
 * it away, and a notice for those minutes would only be noise.  "newest" is
 * the second the run was paused (0 for one that is ready), so a run resumed
 * and paused again is a new occurrence.
 */
static gboolean
attention_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisWebRuns *self = user_data;
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GArray) rows = g_array_new(FALSE, FALSE, sizeof(guint));
	guint n;
	guint k;

	if (!axis_conversion_runs_waiting(self->runs, reading->deadline_ms, &result, error))
		return FALSE;
	/* The rows that are notices now: every paused run, and a ready one whose
	 * list was finished long enough ago. */
	for (k = 0; k < axis_db_result_get_n_rows(result); k++) {
		gint64 listed = 0;

		axis_db_result_get_int64(result, k, 4, &listed);
		if (g_strcmp0(axis_db_result_get_text(result, k, 1), "ready") == 0 &&
		    reading->now_us - listed * G_USEC_PER_SEC < (gint64)AXIS_ATTENTION_READY_WAIT_S * G_USEC_PER_SEC)
			continue;
		g_array_append_val(rows, k);
	}
	n = rows->len;
	if (n > AXIS_ATTENTION_MAX_OF_A_KIND) {
		AxisAttentionItem *item = axis_attention_item_new("conversion.run", "", AXIS_ATTENTION_LOOK, n, 0);
		gint64 newest = 0;

		axis_db_result_get_int64(result, g_array_index(rows, guint, 0), 0, &newest);
		item->newest = newest;
		axis_attention_item_say(item, "More than 5 conversion runs are paused or ready and not started.", NULL, NULL);
		axis_attention_item_link(item, "/conversions/runs", "Open Conversion runs");
		g_ptr_array_add(items, item);
		return TRUE;
	}
	for (k = 0; k < n; k++) {
		guint i = g_array_index(rows, guint, k);
		const gchar *state = axis_db_result_get_text(result, i, 1);
		const gchar *code = axis_db_result_get_text(result, i, 2);
		gboolean paused = g_strcmp0(state, "paused") == 0;
		gboolean by_person = paused && g_strcmp0(code, "person") == 0;
		g_autofree gchar *subject = NULL;
		g_autofree gchar *href = NULL;
		g_autofree gchar *name = NULL;
		AxisAttentionItem *item;
		gint64 id = 0;
		gint64 since = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		axis_db_result_get_int64(result, i, 3, &since);
		subject = g_strdup_printf("%" G_GINT64_FORMAT, id);
		href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, id);
		name = run_title(id);
		/* Held for files found at once: a person has to read them. */
		item = axis_attention_item_new(paused ? "conversion.paused" : "conversion.ready", subject,
			paused && !by_person && g_strcmp0(code, "added") != 0 ? AXIS_ATTENTION_WAITING : AXIS_ATTENTION_LOOK, 1,
			since);
		/* A run whose profile version cannot replace any more (a standing
		 * run's retired) is not resumed: it is planned again. */
		if (paused && g_strcmp0(code, "added") == 0) {
			gint64 held = 0;
			g_autofree gchar *text = NULL;

			axis_db_result_get_int64(result, i, 5, &held);
			text = g_strdup_printf(": %" G_GINT64_FORMAT " new file%s %s found at once; read the list before they are "
				"converted. Open the run to confirm them, or take out the ones not to convert.", held,
				held == 1 ? "" : "s", held == 1 ? "was" : "were");
			axis_attention_item_say(item, "", name, text);
		} else {
			axis_attention_item_say(item, "", name, !paused ? " is ready and was not started." : by_person ?
				" is paused: a person paused it." : g_strcmp0(code, "revision") == 0 ? " paused itself: its profile "
				"version cannot replace files any more. Open it to see why; resuming does not help: make a new run with "
				"the current version." : " paused itself. Open it to see why, then resume it.");
		}
		axis_attention_item_link(item, href, "Open the conversion run");
		item->since_us = since * G_USEC_PER_SEC;
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* ── The module's part ──────────────────────────────────────────── */

HtmxNode *
axis_web_runs_card(GPtrArray *unfinished)
{
	HtmxNode *card = axis_web_storage_card("Conversion runs");
	HtmxP *p = htmx_p_new();
	guint i;

	ADD(card, axis_web_storage_text("help", "To convert a whole library rather than one file: a conversion run lists "
		"what would save the most first, keeps a series together, and works through the list one file at a time."));
	if (unfinished != NULL && unfinished->len > 0) {
		HtmxUl *list = htmx_ul_new();

		ADD(card, axis_web_storage_text(NULL, "Not finished:"));
		for (i = 0; i < unfinished->len; i++) {
			const AxisConversionRunInfo *info = g_ptr_array_index(unfinished, i);
			g_autofree gchar *href = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, info->id);
			g_autofree gchar *name = run_title(info->id);
			g_autofree gchar *text = g_strdup_printf("%s: %s", name, info->scope_text);
			HtmxLi *item = htmx_li_new();

			ADD(item, axis_web_browser_link(href, text));
			ADD(list, item);
		}
		ADD(card, list);
	}
	ADD(p, axis_web_browser_link("/conversions/runs", "Conversion runs"));
	ADD(p, axis_web_storage_text(NULL, " "));
	ADD(p, axis_web_browser_link("/conversions/runs/new", "Plan a conversion run"));
	ADD(card, p);
	return card;
}

void
axis_web_runs_register(
	AxisWebRuns *self,
	AxisWeb     *web
){
	/* No card is named for it: with no run there is no card, so none says
	 * "Counting..." before the first reading. */
	axis_web_add_dashboard_part_for_admins(web, dashboard_collect, dashboard_render, dashboard_free, self);
	axis_web_add_attention_source(web, "the conversion runs", attention_source, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/conversions/runs", AXIS_WEB_ROUTE_ADMIN, handle_list, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs", AXIS_WEB_ROUTE_ADMIN, handle_create, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/conversions/runs/new", AXIS_WEB_ROUTE_ADMIN, handle_new, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/conversions/runs/:id", AXIS_WEB_ROUTE_ADMIN, handle_run, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/conversions/runs/:id/status", AXIS_WEB_ROUTE_ADMIN, handle_status, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/conversions/runs/:id/units/:pos", AXIS_WEB_ROUTE_ADMIN, handle_unit,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/conversions/runs/:id/left-out", AXIS_WEB_ROUTE_ADMIN, handle_left_out,
		self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/conversions/runs/:id/skipped", AXIS_WEB_ROUTE_ADMIN, handle_skipped,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/start", AXIS_WEB_ROUTE_ADMIN, handle_start, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/pause", AXIS_WEB_ROUTE_ADMIN, handle_pause, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/resume", AXIS_WEB_ROUTE_ADMIN, handle_resume, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/cancel", AXIS_WEB_ROUTE_ADMIN, handle_cancel, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/replace", AXIS_WEB_ROUTE_ADMIN, handle_replace,
		self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/limits", AXIS_WEB_ROUTE_ADMIN, handle_limits, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/hours/remove", AXIS_WEB_ROUTE_ADMIN,
		handle_remove_hours, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/units/:pos/remove", AXIS_WEB_ROUTE_ADMIN,
		handle_remove_unit, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/entries/:entry/remove", AXIS_WEB_ROUTE_ADMIN,
		handle_remove_entry, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/include-kept", AXIS_WEB_ROUTE_ADMIN,
		handle_include_kept, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/stop-standing", AXIS_WEB_ROUTE_ADMIN,
		handle_stop_standing, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/conversions/runs/:id/confirm-added", AXIS_WEB_ROUTE_ADMIN,
		handle_confirm_added, self);
}

AxisWebRuns *
axis_web_runs_new(AxisConversionRuns *runs)
{
	AxisWebRuns *self = g_new0(AxisWebRuns, 1);

	self->runs = axis_conversion_runs_ref(runs);
	return self;
}

void
axis_web_runs_stop(AxisWebRuns *self)
{
	if (self == NULL)
		return;
	self->stopping = TRUE;
	while (self->pending > 0)
		g_main_context_iteration(NULL, TRUE);
}

void
axis_web_runs_free(AxisWebRuns *self)
{
	if (self == NULL)
		return;
	axis_web_runs_stop(self);
	axis_conversion_runs_unref(self->runs);
	g_free(self);
}
