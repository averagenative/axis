/*
 * axis-web-requests.c - the requests' part of the web shell: the Requests
 * page, a person's own requests, Request on a title's card and page, the
 * administrator's decisions, and the notices
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *   GET  /requests                    an administrator: every request, the
 *                                     waiting ones first; anyone else: "My
 *                                     requests" and what is left of their quota
 *   POST /requests                    ask for a title (title=, kind=, seasons=,
 *                                     season-N=yes); any signed-in user
 *   GET  /requests/:id                one request: the person who asked, a
 *                                     follower or an administrator; 404 to
 *                                     anyone else, as for one never issued
 *   POST /requests/:id/withdraw       the person who asked, while it waits
 *   POST /requests/:id/unfollow       a follower
 *   POST /requests/:id/approve        an administrator (root=, profile=)
 *   POST /requests/:id/decline        an administrator (reason=, close=yes)
 *   POST /requests/:id/retry          an administrator: place the title again
 *   POST /requests/titles/:id/close   an administrator: close a title
 *   POST /requests/titles/:id/open    an administrator: open it again
 *   POST /requests/defaults           an administrator: the placement defaults
 *   GET  /requests/people             an administrator: the people's switches
 *   POST /requests/people/:id         and limits
 *
 * A request is named by its public identifier (22 random characters), never
 * by its row.  Every route that changes something is behind the shell's CSRF
 * check; the administrator's are AXIS_WEB_ROUTE_ADMIN besides.  Who asks is
 * the session's account, and nothing posted names a person.  A Request post
 * carries a title, a kind and seasons: any other field refuses it whole, so
 * no post can choose a folder, a profile, what is monitored, an episode or a
 * note.
 *
 * A book (add-books-module, stage 7) is asked for as a movie is.  While the
 * Books module is off, nothing here offers one, and only an administrator
 * sees the requests there are; it is off for the defaults and the people's
 * forms too, which then leave what is set for books as it is.
 *
 * What a person who is not an administrator is sent: titles, seasons, states
 * in fixed words, names of accounts (as requests.show_who_asked allows) and
 * an administrator's reason for a decline.  Never a file, a path, a release,
 * an indexer, a download client, a quality profile or a library folder.
 */

#include "requests/axis-requests-private.h"

#include <string.h>

#include "web/axis-web-attention.h"
#include "web/axis-web-auth-portal.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-back.h"
#include "web/axis-web-notice.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"
#include "web/axis-web-storage-private.h"

#define ADD axis_web_auth_add

/* How many requests a page lists. */
#define PAGE_ROWS 100

/* The field of an approval's form that names the works like the book which the
 * page showed: title ids with commas between them. */
#define SEEN_FIELD "seen"

/* ── Work off the main loop ─────────────────────────────────────── */

typedef void (*WorkFunc)(AxisRequests *self, gpointer data);
typedef HtmxResponse *(*DoneFunc)(AxisRequests *self, HtmxRequest *request, gpointer data);

typedef struct
{
	AxisRequests   *owner;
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
	if (response != NULL)
		g_object_unref(response);
	if (task->free_data != NULL)
		task->free_data(task->data);
	g_clear_object(&task->request);
	g_clear_object(&task->deferred);
	axis_requests_unref(task->owner);
	g_free(task);
}

static HtmxResponse *
dispatch(
	AxisRequests   *self,
	HtmxRequest    *request,
	WorkFunc        work,
	DoneFunc        done,
	gpointer        data,
	GDestroyNotify  free_data
){
	HtmxResponse *returned;
	GTask *gtask;
	Task *task;

	if (self->stopping || self->pending >= AXIS_REQUESTS_MAX_PENDING) {
		if (free_data != NULL)
			free_data(data);
		returned = axis_web_error_respond(request, 503, "Busy", "The server is busy. Try again in a few seconds.");
		htmx_response_add_header(returned, "Retry-After", "5");
		return returned;
	}
	task = g_new0(Task, 1);
	task->owner = axis_requests_ref(self);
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
text(
	const gchar *css,
	const gchar *words
){
	return axis_web_storage_text(css, words);
}

static HtmxNode *
cell(const gchar *words)
{
	return HTMX_NODE(htmx_td_new_with_text(words != NULL ? words : ""));
}

static HtmxResponse *
not_found(HtmxRequest *request)
{
	return axis_web_error_respond(request, 404, "Not found", "There is no such request.");
}

/* The status and the page of a refusal.  The message is the layer's own
 * words: it holds nothing that was posted. */
static HtmxResponse *
refusal(
	HtmxRequest  *request,
	const gchar  *heading,
	const GError *error
){
	g_autofree gchar *message = NULL;
	guint status;

	if (error == NULL || error->domain != AXIS_REQUESTS_ERROR)
		return axis_web_internal_error(request, error);
	switch (error->code) {
	case AXIS_REQUESTS_ERROR_NOT_FOUND:
		return not_found(request);
	case AXIS_REQUESTS_ERROR_INVALID:
	case AXIS_REQUESTS_ERROR_PLACEMENT:
		status = 400;
		break;
	case AXIS_REQUESTS_ERROR_TOO_MANY:
		status = 429;
		break;
	default:
		status = 409;
		break;
	}
	message = g_strdup_printf("%c%s.", g_ascii_toupper(error->message[0]), error->message + 1);
	return axis_web_error_respond(request, status, heading, message);
}

static gchar *
title_label(
	const gchar *title,
	gint         year
){
	return year > 0 ? g_strdup_printf("%s (%d)", title != NULL ? title : "", year) : g_strdup(title != NULL ? title : "");
}

/* A whole number from the form (1 to 18 digits); 0 when missing or not one. */
static gint64
form_id(
	HtmxRequest *request,
	const gchar *name
){
	guint64 value = 0;

	if (!axis_web_storage_form_u64(request, name, &value) || value > (guint64)G_MAXINT64)
		return 0;
	return (gint64)value;
}

static const gchar *
done_message(const gchar *key)
{
	static const struct { const gchar *key; const gchar *message; } messages[] = {
		{ "requested", "Requested. It waits for an administrator." },
		{ "request_approved", "Requested and approved. Axis looks for it as soon as it is out." },
		{ "request_followed", "It was requested already: you now follow that request." },
		{ "request_available", "It is in the library already. Nothing was requested." },
		{ "request_unchanged", "You asked for it already. Nothing changed." },
		{ "withdrawn", "The request was withdrawn." },
		{ "handed_over", "You withdrew. A person who follows the request has taken it over." },
		{ "unfollowed", "You no longer follow the request." },
		{ "approved", "Approved: the title was added and its search started." },
		{ "approved_not_added", "Approved, but the title could not be added. The request says why." },
		{ "approved_book", "Approved: the book was added to Books. Axis searches for it within 15 minutes, or once "
		  "it is out." },
		{ "declined", "Declined." },
		{ "retried", "The title was added and its search started." },
		{ "retry_failed", "The title could still not be added. The request says why." },
		{ "closed", "The title is closed to requests." },
		{ "opened", "The title can be requested again." },
		{ "defaults_saved", "The defaults were saved." },
		{ "new_accounts_saved", "The switches that new accounts start with were saved." },
		{ "person_saved", "The person's switches and limits were saved." }
	};
	guint i;

	for (i = 0; key != NULL && i < G_N_ELEMENTS(messages); i++) {
		if (strcmp(key, messages[i].key) == 0)
			return messages[i].message;
	}
	return NULL;
}

/* ── Request on a title's card and page ─────────────────────────── */

typedef struct
{
	GHashTable *states;	/* title id -> AxisRequestTitleState */
	GHashTable *no_movies;	/* accounts whose limit for movies is 0 */
	GHashTable *no_series;
	GHashTable *no_books;
	gboolean    show_who;
	gboolean    on[AXIS_REQUEST_N_KINDS];
} Figures;

static void
figures_free(gpointer data)
{
	Figures *figures = data;

	if (figures == NULL)
		return;
	g_clear_pointer(&figures->states, g_hash_table_unref);
	g_clear_pointer(&figures->no_movies, g_hash_table_unref);
	g_clear_pointer(&figures->no_series, g_hash_table_unref);
	g_clear_pointer(&figures->no_books, g_hash_table_unref);
	g_free(figures);
}

/* The accounts of @ids, as a set. */
static GHashTable *
accounts_new(const GArray *ids)
{
	GHashTable *set = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	guint i;

	for (i = 0; ids != NULL && i < ids->len; i++) {
		gint64 *key = g_new(gint64, 1);

		*key = g_array_index(ids, gint64, i);
		g_hash_table_add(set, key);
	}
	return set;
}

/* Whether @viewer may ask for nothing of @kind. */
static gboolean
asks_for_none(
	const Figures   *figures,
	AxisRequestKind  kind,
	gint64           viewer
){
	switch (kind) {
	case AXIS_REQUEST_MOVIE:
		return g_hash_table_contains(figures->no_movies, &viewer);
	case AXIS_REQUEST_SERIES:
		return g_hash_table_contains(figures->no_series, &viewer);
	case AXIS_REQUEST_BOOK:
		return g_hash_table_contains(figures->no_books, &viewer);
	}
	g_return_val_if_reached(TRUE);
}

static gpointer
actions_collect(
	const GPtrArray    *titles,
	AxisWebActionPlace  place,
	gpointer            user_data
){
	AxisRequests *self = user_data;
	Figures *figures = g_new0(Figures, 1);
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) no_movies = NULL;
	g_autoptr(GArray) no_series = NULL;
	g_autoptr(GArray) no_books = NULL;
	g_autoptr(GError) error = NULL;
	guint i;
	guint k;

	figures->show_who = axis_requests_show_who(self);
	for (k = 0; k < AXIS_REQUEST_N_KINDS; k++)
		figures->on[k] = axis_requests_kind_on(self, (AxisRequestKind)k);
	/* Only of the kinds that can be asked for. */
	for (i = 0; i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);

		for (k = 0; title->id > 0 && k < AXIS_REQUEST_N_KINDS; k++) {
			if (figures->on[k] && axis_requests_kind_info((AxisRequestKind)k)->meta == title->kind)
				g_array_append_val(ids, title->id);
		}
	}
	if (!axis_requests_title_states(self, ids, &figures->states, &error)) {
		g_message("requests: the titles' states could not be read: %s", error->message);
		figures_free(figures);
		return NULL;
	}
	/* Who is offered no request of a kind: the few whose limit is none.  (On
	 * the page's worker thread, as every part's collecting is.) */
	if (!axis_requests_people_without(self, &no_movies, &no_series, &no_books, &error))
		g_message("requests: the people's limits could not be read: %s", error->message);
	figures->no_movies = accounts_new(no_movies);
	figures->no_series = accounts_new(no_series);
	figures->no_books = accounts_new(no_books);
	return figures;
}

/* The mark of a state: fixed words, and who asked when the viewer is shown. */
static HtmxNode *
state_mark(
	AxisRequestState            state,
	const AxisRequestTitleView *view
){
	HtmxSpan *mark = htmx_span_new();
	g_autofree gchar *css = g_strdup_printf("request-mark-%s", axis_request_state_name(state));
	g_autofree gchar *words = NULL;

	htmx_element_add_class(HTMX_ELEMENT(mark), "request-mark");
	htmx_element_add_class(HTMX_ELEMENT(mark), css);
	if (view != NULL && view->asked_by != NULL && (state == AXIS_REQUEST_STATE_REQUESTED ||
	    state == AXIS_REQUEST_STATE_APPROVED || state == AXIS_REQUEST_STATE_DECLINED))
		words = g_strdup_printf("%s: %s asked for it", axis_request_state_label(state), view->asked_by);
	htmx_node_set_text_content(HTMX_NODE(mark), words != NULL ? words : axis_request_state_label(state));
	return HTMX_NODE(mark);
}

/* Whether anything of the title can still be asked for. */
static gboolean
can_ask(const AxisRequestTitleState *state)
{
	guint i;

	if (state->state == AXIS_REQUEST_STATE_CLOSED)
		return FALSE;
	if (state->kind != AXIS_REQUEST_SERIES)
		return state->state == AXIS_REQUEST_STATE_CAN || state->state == AXIS_REQUEST_STATE_DECLINED;
	for (i = 0; i < state->seasons->len; i++) {
		AxisRequestState season = g_array_index(state->seasons, AxisRequestSeasonState, i).state;

		if (season == AXIS_REQUEST_STATE_CAN || season == AXIS_REQUEST_STATE_DECLINED ||
		    season == AXIS_REQUEST_STATE_PARTLY)
			return TRUE;
	}
	return FALSE;
}

static HtmxNode *
option(
	const gchar *value,
	const gchar *label,
	gboolean     selected
){
	HtmxOption *one = htmx_option_new_with_value(value, label);

	if (selected)
		htmx_option_set_selected(one, TRUE);
	return HTMX_NODE(one);
}

/* The Request form: a title, a kind and seasons, and where to come back to.
 * @name: (nullable): the title, for a reader of a list of such buttons. */
static HtmxNode *
request_form(
	HtmxRequest                 *request,
	const AxisRequestTitleState *state,
	gboolean                     with_picked,
	const gchar                 *name
){
	HtmxNode *form = axis_web_auth_post_form(request, "/requests");
	g_autofree gchar *title = axis_requests_int_text(state->title_id);
	g_autofree gchar *card = axis_web_back_add_place(request, state->title_id);
	HtmxNode *back = axis_web_back_add_field(request, state->title_id);
	HtmxNode *button;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
	htmx_element_add_class(HTMX_ELEMENT(form), "request-form");
	ADD(form, axis_web_auth_hidden("title", title));
	ADD(form, axis_web_auth_hidden("kind", axis_request_kind_name(state->kind)));
	if (back != NULL) {
		ADD(form, back);
		ADD(form, axis_web_auth_hidden(AXIS_WEB_PLACE_AT, with_picked ? "requests" : card));
	}
	if (state->kind == AXIS_REQUEST_SERIES) {
		g_autofree gchar *select_id = g_strdup_printf("request-seasons-%" G_GINT64_FORMAT, state->title_id);
		HtmxLabel *label = htmx_label_new_for(select_id);
		HtmxSelect *select = htmx_select_new_with_name("seasons");

		htmx_element_add_class(HTMX_ELEMENT(label), "visually-hidden");
		htmx_node_set_text_content(HTMX_NODE(label), "Seasons to ask for");
		htmx_element_set_id(HTMX_ELEMENT(select), select_id);
		ADD(select, option("all", "The whole series", TRUE));
		ADD(select, option("first", "The first season", FALSE));
		ADD(select, option("latest", "The latest season", FALSE));
		if (with_picked)
			ADD(select, option("picked", "The seasons ticked below", FALSE));
		ADD(form, label);
		ADD(form, select);
		for (i = 0; with_picked && i < state->seasons->len; i++) {
			const AxisRequestSeasonState *season = &g_array_index(state->seasons, AxisRequestSeasonState, i);
			g_autofree gchar *field = g_strdup_printf("season-%d", season->season);
			g_autofree gchar *box_id = g_strdup_printf("request-%" G_GINT64_FORMAT "-%s", state->title_id, field);
			g_autofree gchar *words = season->season == 0 ? g_strdup("Specials") :
				g_strdup_printf("Season %d", season->season);

			if (season->state != AXIS_REQUEST_STATE_CAN && season->state != AXIS_REQUEST_STATE_DECLINED &&
			    season->state != AXIS_REQUEST_STATE_PARTLY)
				continue;
			ADD(form, axis_web_storage_checkbox(box_id, words, field, FALSE));
		}
	}
	/* Outlined: a list holds one in each row, and a card has at most one main
	 * button (web-shell, "A row of actions has one look and one order"). */
	button = axis_web_auth_button("Request", "button-small");
	if (name != NULL) {
		g_autofree gchar *aria = g_strdup_printf("Request %s", name);

		htmx_element_set_attribute(HTMX_ELEMENT(button), "aria-label", aria);
	}
	ADD(form, button);
	return form;
}

/* What a post that came back to this title says. */
static HtmxNode *
done_line(
	HtmxRequest *request,
	gint64       title_id,
	gboolean     page
){
	const gchar *at = axis_web_place_of(request);
	const gchar *message = done_message(htmx_request_get_query_param(request, AXIS_WEB_PLACE_DONE));
	g_autofree gchar *card = g_strdup_printf("title-%" G_GINT64_FORMAT, title_id);

	if (message == NULL || at == NULL || g_strcmp0(at, page ? "requests" : card) != 0)
		return NULL;
	return axis_web_auth_notice(FALSE, message);
}

static HtmxNode *
actions_render(
	HtmxRequest         *request,
	AxisWebActionPlace   place,
	const AxisMetaTitle *title,
	gpointer             data,
	gpointer             user_data
){
	Figures *figures = data;
	const AxisRequestTitleState *state;
	AxisRequestTitleView view;
	gint64 viewer = axis_web_request_get_user_id(request);
	gboolean admin = axis_web_request_is_admin(request);
	gboolean offered;
	HtmxDiv *piece;
	HtmxNode *done;

	gboolean page = place == AXIS_WEB_ACTION_PAGE || place == AXIS_WEB_ACTION_OWN_PAGE;

	if (figures == NULL || figures->states == NULL || title->id <= 0)
		return NULL;
	if (!page && place != AXIS_WEB_ACTION_CARD && place != AXIS_WEB_ACTION_DISCOVER && place != AXIS_WEB_ACTION_ROW)
		return NULL;
	state = g_hash_table_lookup(figures->states, &title->id);
	if (state == NULL || (guint)state->kind >= AXIS_REQUEST_N_KINDS || !figures->on[state->kind])
		return NULL;
	axis_request_title_view(state, viewer, admin, figures->show_who, &view);
	/* An administrator has Add; a person whose limit for the kind is none is
	 * offered none. */
	offered = !admin && can_ask(state) && !asks_for_none(figures, state->kind, viewer);
	done = done_line(request, title->id, page);
	/* On the module's own page of a title and in its own lists the module says
	 * where the title stands: this part speaks when it has more to say. */
	if ((place == AXIS_WEB_ACTION_OWN_PAGE || place == AXIS_WEB_ACTION_ROW) && done == NULL && !offered && !view.mine &&
	    !view.follows && (state->state == AXIS_REQUEST_STATE_CAN || state->state == AXIS_REQUEST_STATE_AVAILABLE ||
	    state->state == AXIS_REQUEST_STATE_DOWNLOADING))
		return NULL;

	piece = htmx_div_new();
	htmx_element_add_class(HTMX_ELEMENT(piece), "request-piece");
	if (!page) {
		/* (approved-batch 8.)  In the library or being downloaded: the
		 * Movies or TV module's mark on the same card says so already ("In
		 * library", "Downloading"), and a second mark of the same meaning
		 * ("Available") is not added. */
		gboolean said = state->state == AXIS_REQUEST_STATE_AVAILABLE ||
			state->state == AXIS_REQUEST_STATE_DOWNLOADING;

		if (place == AXIS_WEB_ACTION_ROW) {
			g_autofree gchar *id = g_strdup_printf("title-%" G_GINT64_FORMAT, title->id);

			/* Where a post from this row comes back to.  "Can be requested"
			 * is what the button says. */
			htmx_element_set_id(HTMX_ELEMENT(piece), id);
			said = said || (offered && state->state == AXIS_REQUEST_STATE_CAN);
		}
		if (!said)
			ADD(piece, state_mark(state->state, &view));
		if (done != NULL)
			ADD(piece, done);
		if (offered)
			ADD(piece, request_form(request, state, FALSE, place == AXIS_WEB_ACTION_ROW ? title->title : NULL));
		if (said && done == NULL && !offered) {
			g_object_unref(piece);
			return NULL;
		}
		return HTMX_NODE(piece);
	}

	htmx_element_set_id(HTMX_ELEMENT(piece), "requests");
	if (done != NULL)
		ADD(piece, done);
	ADD(piece, state_mark(state->state, &view));
	if (view.mine)
		ADD(piece, text("help", "You asked for it. It is among your requests."));
	else if (view.follows)
		ADD(piece, text("help", "You follow a request for it. It is among your requests."));
	if (view.decline_reason != NULL) {
		g_autofree gchar *reason = g_strdup_printf("Declined: %s", view.decline_reason);

		ADD(piece, text("request-reason", reason));
	}
	if (state->kind == AXIS_REQUEST_SERIES && state->seasons->len > 0) {
		static const AxisWebColumn columns[] = {
			{ "Season", AXIS_WEB_COL_NAME },
			{ "Requests", AXIS_WEB_COL_STATE },
			{ NULL, 0 }
		};
		HtmxNode *table = axis_web_table_new("request-seasons", columns);
		HtmxTbody *body = htmx_tbody_new();
		guint i;

		for (i = 0; i < state->seasons->len; i++) {
			const AxisRequestSeasonState *season = &g_array_index(state->seasons, AxisRequestSeasonState, i);
			g_autofree gchar *name = season->season == 0 ? g_strdup("Specials") :
				g_strdup_printf("Season %d", season->season);
			g_autofree gchar *words = season->state == AXIS_REQUEST_STATE_PARTLY ?
				g_strdup_printf("%s, %u of %u episodes", axis_request_state_label(season->state), season->have,
					season->aired) : g_strdup(axis_request_state_label(season->state));
			HtmxTr *row = htmx_tr_new();

			ADD(row, cell(name));
			ADD(row, cell(words));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(piece, table);
	}
	if (offered)
		ADD(piece, request_form(request, state, TRUE, NULL));
	else if (!admin && state->state == AXIS_REQUEST_STATE_CLOSED)
		ADD(piece, text("help", "An administrator closed this title to requests."));
	return HTMX_NODE(piece);
}

/* ── Asking ─────────────────────────────────────────────────────── */

typedef struct
{
	AxisRequestAsk   ask;
	gint             picked[AXIS_REQUESTS_MAX_SEASONS];
	gchar           *back;
	gchar           *at;
	AxisRequestMade  made;
	gboolean         done;
	GError          *error;
} AskWork;

static void
ask_work_free(gpointer data)
{
	AskWork *work = data;

	g_free(work->back);
	g_free(work->at);
	if (work->done)
		axis_request_made_clear(&work->made);
	g_clear_error(&work->error);
	g_free(work);
}

static void
ask_run(
	AxisRequests *self,
	gpointer      data
){
	AskWork *work = data;

	work->done = TRUE;
	axis_requests_ask(self, &work->ask, &work->made, &work->error);
}

static HtmxResponse *
ask_done(
	AxisRequests *self,
	HtmxRequest  *request,
	gpointer      data
){
	AskWork *work = data;
	const gchar *key;

	if (work->error != NULL)
		return refusal(request, "Not requested", work->error);
	switch (work->made.outcome) {
	case AXIS_REQUEST_MADE:
		axis_web_storage_audit(request, "request %s made for title %" G_GINT64_FORMAT, work->made.public_id,
			work->ask.title_id);
		key = work->made.decision == AXIS_REQUEST_APPROVED ? "request_approved" : "requested";
		break;
	case AXIS_REQUEST_FOLLOWED:
		key = "request_followed";
		break;
	case AXIS_REQUEST_ALREADY_AVAILABLE:
		key = "request_available";
		break;
	default:
		key = "request_unchanged";
		break;
	}
	if (work->back != NULL)
		return axis_web_place_redirect(request, work->back, key, work->at);
	return axis_web_place_redirect(request, "/requests", key, NULL);
}

/* "season-N": the number, or -1. */
static gint
season_field(const gchar *name)
{
	const gchar *digits;
	guint i;

	if (!g_str_has_prefix(name, "season-"))
		return -1;
	digits = name + strlen("season-");
	if (digits[0] == '\0' || strlen(digits) > 5)
		return -1;
	for (i = 0; digits[i] != '\0'; i++) {
		if (!g_ascii_isdigit(digits[i]))
			return -1;
	}
	return (gint)g_ascii_strtoll(digits, NULL, 10);
}

static HtmxResponse *
handle_ask(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisRequests *self = user_data;
	GHashTable *form = htmx_request_get_form_data(request);
	const gchar *at = htmx_request_get_form_value(request, AXIS_WEB_PLACE_AT);
	const gchar *seasons = htmx_request_get_form_value(request, "seasons");
	AskWork *work = g_new0(AskWork, 1);
	GHashTableIter iter;
	gpointer key;
	gpointer value;

	/* A request is a title, a kind and seasons.  Any other field (a folder, a
	 * profile, what to monitor, an episode, a note) refuses it whole. */
	if (form != NULL) {
		g_hash_table_iter_init(&iter, form);
		while (g_hash_table_iter_next(&iter, &key, &value)) {
			const gchar *name = key;
			gint season;

			if (strcmp(name, AXIS_CSRF_FIELD) == 0 || strcmp(name, "title") == 0 || strcmp(name, "kind") == 0 ||
			    strcmp(name, "seasons") == 0 || strcmp(name, AXIS_WEB_BACK_FIELD) == 0 ||
			    strcmp(name, AXIS_WEB_PLACE_AT) == 0)
				continue;
			season = season_field(name);
			if (season < 0 || work->ask.n_picked >= AXIS_REQUESTS_MAX_SEASONS) {
				ask_work_free(work);
				return axis_web_error_respond(request, 400, "Not requested",
					"A request names a title, a kind and seasons, and nothing else.");
			}
			if (g_strcmp0(value, "yes") == 0)
				work->picked[work->ask.n_picked++] = season;
		}
	}
	work->ask.user_id = axis_web_request_get_user_id(request);
	work->ask.title_id = form_id(request, "title");
	work->ask.picked = work->picked;
	if (work->ask.user_id <= 0 || work->ask.title_id <= 0 ||
	    !axis_request_kind_from_name(htmx_request_get_form_value(request, "kind"), &work->ask.kind) ||
	    (work->ask.kind == AXIS_REQUEST_SERIES && !axis_request_seasons_from_name(seasons, &work->ask.seasons)) ||
	    (work->ask.kind != AXIS_REQUEST_SERIES && (seasons != NULL || work->ask.n_picked > 0))) {
		ask_work_free(work);
		return axis_web_error_respond(request, 400, "Not requested", "The form is not complete.");
	}
	/* Seasons ticked count only when the person chose "picked". */
	if (work->ask.kind == AXIS_REQUEST_SERIES && work->ask.seasons != AXIS_REQUEST_SEASONS_PICKED)
		work->ask.n_picked = 0;
	work->back = axis_web_back_posted(request);
	work->at = axis_web_place_id_valid(at) ? g_strdup(at) : NULL;
	return dispatch(self, request, ask_run, ask_done, work, ask_work_free);
}

/* ── Acting on one request ──────────────────────────────────────── */

typedef enum
{
	ACT_WITHDRAW,
	ACT_UNFOLLOW,
	ACT_APPROVE,
	ACT_DECLINE,
	ACT_RETRY,
	ACT_CLOSE,
	ACT_OPEN
} Act;

typedef struct
{
	Act       act;
	gchar    *public_id;
	gchar    *user;
	gint64    user_id;
	gint64    title_id;
	gint64    root_id;
	gint64    profile_id;
	gchar    *reason;
	gboolean  close_title;
	const gchar *numbering;	/* a retry's: "tmdb", or NULL */
	GArray   *seen;		/* an approval's: the works like the book that its page named (gint64) */
	gboolean  flag;		/* handed over; added */
	gboolean  book;		/* an approval's: the title is a book */
	struct _PageWork *page;	/* (nullable) an approval's that is not made yet: the request's page again */
	GError   *error;
} ActWork;

/* (Below, with the pages.) */
static struct _PageWork *
page_again_read(
	AxisRequests *self,
	const gchar  *public_id,
	gint64        viewer,
	gint64        root_id,
	gint64        profile_id
);

static HtmxResponse *
page_again(
	AxisRequests           *self,
	HtmxRequest            *request,
	const struct _PageWork *work
);

static void
page_work_free(gpointer data);

static void
act_work_free(gpointer data)
{
	ActWork *work = data;

	g_free(work->public_id);
	g_free(work->user);
	g_free(work->reason);
	g_clear_pointer(&work->seen, g_array_unref);
	g_clear_pointer(&work->page, page_work_free);
	g_clear_error(&work->error);
	g_free(work);
}

static void
act_run(
	AxisRequests *self,
	gpointer      data
){
	ActWork *work = data;

	switch (work->act) {
	case ACT_WITHDRAW:
		axis_requests_withdraw(self, work->public_id, work->user_id, &work->flag, &work->error);
		break;
	case ACT_UNFOLLOW:
		axis_requests_unfollow(self, work->public_id, work->user_id, &work->error);
		break;
	case ACT_APPROVE:
		if (axis_requests_approve_seen(self, work->public_id, work->user, work->root_id, work->profile_id, work->seen,
		        &work->flag, &work->error)) {
			g_autoptr(AxisRequestInfo) info = NULL;

			work->book = axis_requests_get(self, work->public_id, work->user_id, TRUE, &info, NULL) &&
				info->kind == AXIS_REQUEST_BOOK;
		} else if (g_error_matches(work->error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_SAME_BOOK)) {
			work->page = page_again_read(self, work->public_id, work->user_id, work->root_id, work->profile_id);
		}
		break;
	case ACT_DECLINE:
		axis_requests_decline(self, work->public_id, work->user, work->reason, work->close_title, &work->error);
		break;
	case ACT_RETRY:
		axis_requests_try_again_numbered(self, work->public_id, work->user, work->root_id, work->profile_id,
			work->numbering, &work->flag, &work->error);
		break;
	default:
		axis_requests_set_title_closed(self, work->title_id, work->act == ACT_CLOSE, work->user, &work->error);
		break;
	}
}

static HtmxResponse *
act_done(
	AxisRequests *self,
	HtmxRequest  *request,
	gpointer      data
){
	static const gchar *const headings[] = {
		"Not withdrawn", "Not changed", "Not approved", "Not declined", "Not added", "Not closed", "Not opened"
	};
	ActWork *work = data;
	g_autofree gchar *place = work->public_id != NULL ? g_strdup_printf("request-%s", work->public_id) : NULL;
	const gchar *key;

	if (work->page != NULL)
		return page_again(self, request, work->page);
	if (work->error != NULL)
		return refusal(request, headings[work->act], work->error);
	switch (work->act) {
	case ACT_WITHDRAW:
		key = work->flag ? "handed_over" : "withdrawn";
		break;
	case ACT_UNFOLLOW:
		key = "unfollowed";
		break;
	case ACT_APPROVE:
		axis_web_storage_audit(request, "request %s approved", work->public_id);
		key = work->book ? "approved_book" : work->flag ? "approved" : "approved_not_added";
		break;
	case ACT_DECLINE:
		axis_web_storage_audit(request, "request %s declined%s", work->public_id,
			work->close_title ? ", its title closed to requests" : "");
		key = "declined";
		break;
	case ACT_RETRY:
		axis_web_storage_audit(request, "request %s placed again", work->public_id);
		key = work->flag ? "retried" : "retry_failed";
		break;
	case ACT_CLOSE:
		axis_web_storage_audit(request, "title %" G_GINT64_FORMAT " closed to requests", work->title_id);
		return axis_web_place_redirect(request, "/requests", "closed", "closed");
	default:
		axis_web_storage_audit(request, "title %" G_GINT64_FORMAT " opened to requests", work->title_id);
		return axis_web_place_redirect(request, "/requests", "opened", "closed");
	}
	return axis_web_place_redirect(request, "/requests", key, place);
}

static HtmxResponse *
start_act(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data,
	Act          act
){
	AxisRequests *self = user_data;
	const gchar *id = params != NULL ? g_hash_table_lookup(params, "id") : NULL;
	ActWork *work = g_new0(ActWork, 1);

	work->act = act;
	work->user = g_strdup(axis_web_request_get_username(request));
	work->user_id = axis_web_request_get_user_id(request);
	if (act == ACT_CLOSE || act == ACT_OPEN) {
		work->title_id = axis_web_storage_param_id(params);
		if (work->title_id <= 0) {
			act_work_free(work);
			return axis_web_error_respond(request, 404, "Not found", "There is no such title.");
		}
		return dispatch(self, request, act_run, act_done, work, act_work_free);
	}
	if (id == NULL || strlen(id) != 22) {
		act_work_free(work);
		return not_found(request);
	}
	work->public_id = g_strdup(id);
	work->root_id = form_id(request, "root");
	work->profile_id = form_id(request, "profile");
	work->reason = g_strdup(htmx_request_get_form_value(request, "reason"));
	work->close_title = axis_web_storage_form_yes(request, "close");
	if (act == ACT_APPROVE) {
		const gchar *seen = htmx_request_get_form_value(request, SEEN_FIELD);

		/* (At most five numbers: anything longer names nothing.) */
		work->seen = g_array_new(FALSE, FALSE, sizeof(gint64));
		if (seen != NULL && strlen(seen) <= 100)
			axis_requests_parse_list(seen, TRUE, work->seen);
	}
	/* A retry may name TMDb's numbering (a series that could not follow
	 * TheTVDB's); nothing else. */
	if (act == ACT_RETRY) {
		const gchar *numbering = htmx_request_get_form_value(request, "numbering");

		if (g_strcmp0(numbering, "tmdb") == 0)
			work->numbering = "tmdb";
		else if (numbering != NULL && numbering[0] != '\0') {
			act_work_free(work);
			return axis_web_error_respond(request, 400, "Not added", "The form is not complete.");
		}
	}
	return dispatch(self, request, act_run, act_done, work, act_work_free);
}

static HtmxResponse *
handle_withdraw(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_WITHDRAW);
}

static HtmxResponse *
handle_unfollow(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_UNFOLLOW);
}

static HtmxResponse *
handle_approve(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_APPROVE);
}

static HtmxResponse *
handle_decline(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_DECLINE);
}

static HtmxResponse *
handle_retry(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_RETRY);
}

static HtmxResponse *
handle_close(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_CLOSE);
}

static HtmxResponse *
handle_open(HtmxRequest *request, GHashTable *params, gpointer user_data)
{
	return start_act(request, params, user_data, ACT_OPEN);
}

/* ── The pages ──────────────────────────────────────────────────── */

typedef struct
{
	gint64  id;
	gchar  *label;
} Choice;

static void
choice_free(gpointer data)
{
	Choice *choice = data;

	g_free(choice->label);
	g_free(choice);
}

typedef struct _PageWork
{
	gboolean             admin;
	gint64               viewer;
	gchar               *public_id;		/* one request's page */
	GPtrArray           *requests;
	guint                n_waiting;
	AxisRequestQuota     quota;
	gboolean             quota_read;
	AxisRequestDefaults  defaults;
	GPtrArray           *movie_roots;	/* Choice */
	GPtrArray           *series_roots;
	GPtrArray           *profiles;
	gboolean             books;		/* the Books module is on */
	GPtrArray           *book_roots;
	GPtrArray           *book_profiles;	/* format profiles */
	gboolean             music;		/* the Music module is on (add-title-search-api) */
	GPtrArray           *music_roots;
	GPtrArray           *music_profiles;	/* Music's format profiles */
	GPtrArray           *closed;
	GPtrArray           *people;
	AxisRequestInfo     *one;
	gboolean             again;		/* shown again, after an approval that was not made */
	gint64               movies_limit;
	gboolean             new_movies;
	gboolean             new_series;
	gboolean             new_books;
	gint64               seasons_limit;
	gint64               books_limit;
	AxisRequestWindow    window;
	GError              *error;
} PageWork;

static void
page_work_free(gpointer data)
{
	PageWork *work = data;

	g_free(work->public_id);
	g_clear_pointer(&work->requests, g_ptr_array_unref);
	g_clear_pointer(&work->movie_roots, g_ptr_array_unref);
	g_clear_pointer(&work->series_roots, g_ptr_array_unref);
	g_clear_pointer(&work->profiles, g_ptr_array_unref);
	g_clear_pointer(&work->book_roots, g_ptr_array_unref);
	g_clear_pointer(&work->book_profiles, g_ptr_array_unref);
	g_clear_pointer(&work->music_roots, g_ptr_array_unref);
	g_clear_pointer(&work->music_profiles, g_ptr_array_unref);
	g_clear_pointer(&work->closed, g_ptr_array_unref);
	g_clear_pointer(&work->people, g_ptr_array_unref);
	axis_request_info_free(work->one);
	g_clear_error(&work->error);
	g_free(work);
}

/* The Books folders that a requested book can go to and the format profiles,
 * as the Books module lists them. */
static gboolean
read_book_choices(
	AxisRequests  *self,
	PageWork      *work,
	GError       **error
){
	g_autoptr(GPtrArray) folders = NULL;
	g_autoptr(GPtrArray) profiles = NULL;
	guint i;

	if (!axis_books_folders(self->books, &folders, error) || !axis_books_profiles(self->books, &profiles, error))
		return FALSE;
	for (i = 0; i < folders->len; i++) {
		const AxisBooksFolder *folder = g_ptr_array_index(folders, i);
		Choice *choice = g_new0(Choice, 1);

		choice->id = folder->id;
		choice->label = g_strdup(folder->label);
		g_ptr_array_add(work->book_roots, choice);
	}
	for (i = 0; i < profiles->len; i++) {
		const AxisBookProfile *profile = g_ptr_array_index(profiles, i);
		Choice *choice = g_new0(Choice, 1);

		choice->id = profile->id;
		choice->label = g_strdup(profile->name);
		g_ptr_array_add(work->book_profiles, choice);
	}
	return TRUE;
}

/* Music's own folders and format profiles, for where an album added through
 * the API goes (add-title-search-api): not an import folder, where nothing is
 * kept. */
static gboolean
read_music_choices(
	AxisRequests  *self,
	PageWork      *work,
	GError       **error
){
	g_autoptr(GPtrArray) folders = NULL;
	g_autoptr(GPtrArray) profiles = NULL;
	guint i;

	if (!axis_music_folders(self->music, &folders, error) || !axis_music_profiles(self->music, &profiles, error))
		return FALSE;
	for (i = 0; i < folders->len; i++) {
		const AxisMusicFolder *folder = g_ptr_array_index(folders, i);
		Choice *choice = g_new0(Choice, 1);

		choice->id = folder->id;
		choice->label = g_strdup(folder->label);
		g_ptr_array_add(work->music_roots, choice);
	}
	for (i = 0; i < profiles->len; i++) {
		const AxisMusicProfile *profile = g_ptr_array_index(profiles, i);
		Choice *choice = g_new0(Choice, 1);

		choice->id = profile->id;
		choice->label = g_strdup(profile->name);
		g_ptr_array_add(work->music_profiles, choice);
	}
	return TRUE;
}

/* The folders of each kind and the profiles, for an administrator's forms. */
static gboolean
read_choices(
	AxisRequests  *self,
	PageWork      *work,
	GError       **error
){
	g_autoptr(GPtrArray) roots = NULL;
	g_autoptr(GPtrArray) profiles = NULL;
	guint i;

	work->movie_roots = g_ptr_array_new_with_free_func(choice_free);
	work->series_roots = g_ptr_array_new_with_free_func(choice_free);
	work->profiles = g_ptr_array_new_with_free_func(choice_free);
	work->book_roots = g_ptr_array_new_with_free_func(choice_free);
	work->book_profiles = g_ptr_array_new_with_free_func(choice_free);
	work->music_roots = g_ptr_array_new_with_free_func(choice_free);
	work->music_profiles = g_ptr_array_new_with_free_func(choice_free);
	if (self->storage != NULL) {
		if (!axis_storage_list_roots(self->storage, 0, &roots, error))
			return FALSE;
		for (i = 0; i < roots->len; i++) {
			const AxisRootInfo *root = g_ptr_array_index(roots, i);
			Choice *choice;

			if (root->media_type != AXIS_MEDIA_MOVIES && root->media_type != AXIS_MEDIA_TV)
				continue;
			choice = g_new0(Choice, 1);
			choice->id = root->id;
			choice->label = g_strdup(root->name);
			g_ptr_array_add(root->media_type == AXIS_MEDIA_TV ? work->series_roots : work->movie_roots, choice);
		}
	}
	if (self->quality != NULL) {
		if (!axis_quality_store_list(self->quality, &profiles, error))
			return FALSE;
		for (i = 0; i < profiles->len; i++) {
			const AxisQualityStored *stored = g_ptr_array_index(profiles, i);
			Choice *choice;

			if (!stored->usable)
				continue;
			choice = g_new0(Choice, 1);
			choice->id = stored->id;
			choice->label = g_strdup(stored->name);
			g_ptr_array_add(work->profiles, choice);
		}
	}
	return (!work->books || read_book_choices(self, work, error)) &&
		(!work->music || read_music_choices(self, work, error));
}

static void
page_run(
	AxisRequests *self,
	gpointer      data
){
	PageWork *work = data;

	work->books = axis_requests_kind_on(self, AXIS_REQUEST_BOOK);
	work->music = axis_requests_music_on(self);
	if (work->public_id != NULL) {
		if (!axis_requests_get(self, work->public_id, work->viewer, work->admin, &work->one, &work->error))
			return;
		if (work->admin && axis_requests_get_defaults(self, &work->defaults, &work->error) &&
		    read_choices(self, work, &work->error)) {
			g_autoptr(GPtrArray) one = g_ptr_array_new();

			g_ptr_array_add(one, work->one);
			axis_requests_read_records(self, one);
		}
		return;
	}
	if (!work->admin) {
		g_autoptr(GError) local = NULL;

		if (!axis_requests_list_mine(self, work->viewer, PAGE_ROWS, &work->requests, &work->error))
			return;
		work->quota_read = axis_requests_get_quota(self, work->viewer, &work->quota, &local);
		return;
	}
	if (!axis_requests_list_all(self, PAGE_ROWS, &work->requests, &work->n_waiting, &work->error) ||
	    !axis_requests_get_defaults(self, &work->defaults, &work->error) ||
	    !read_choices(self, work, &work->error))
		return;
	if (axis_requests_list_closed(self, &work->closed, &work->error))
		axis_requests_read_records(self, work->requests);
}

static HtmxNode *
choice_select(
	const gchar     *id,
	const gchar     *name,
	const gchar     *label_text,
	const GPtrArray *choices,
	gint64           chosen,
	const gchar     *none
){
	HtmxDiv *field = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for(id);
	HtmxSelect *select = htmx_select_new_with_name(name);
	gboolean found = FALSE;
	guint i;

	htmx_element_add_class(HTMX_ELEMENT(field), "field");
	htmx_node_set_text_content(HTMX_NODE(label), label_text);
	htmx_element_set_id(HTMX_ELEMENT(select), id);
	for (i = 0; choices != NULL && i < choices->len; i++)
		found = found || ((const Choice *)g_ptr_array_index(choices, i))->id == chosen;
	ADD(select, option("", none, !found));
	for (i = 0; choices != NULL && i < choices->len; i++) {
		const Choice *choice = g_ptr_array_index(choices, i);
		g_autofree gchar *value = axis_requests_int_text(choice->id);

		ADD(select, option(value, choice->label, choice->id == chosen));
	}
	ADD(field, label);
	ADD(field, select);
	return HTMX_NODE(field);
}

/* The folder and the profile of an approval, prefilled with the defaults.  A
 * book that Books manages keeps its own, so they are shown and not asked for;
 * one with no folder gets the one that is chosen. */
static void
add_placement(
	HtmxNode              *form,
	const PageWork        *work,
	const AxisRequestInfo *info
){
	const GPtrArray *roots = info->kind == AXIS_REQUEST_SERIES ? work->series_roots : info->kind == AXIS_REQUEST_BOOK ?
		work->book_roots : work->movie_roots;
	gboolean book = info->kind == AXIS_REQUEST_BOOK;
	gint64 root = 0;
	gint64 profile = 0;
	g_autofree gchar *root_id = g_strdup_printf("root-%s", info->public_id);
	g_autofree gchar *profile_id = g_strdup_printf("profile-%s", info->public_id);

	axis_requests_default_of(&work->defaults, info->kind, &root, &profile);
	if (info->root_id != 0)
		root = info->root_id;
	if (info->profile_id != 0)
		profile = info->profile_id;
	if (info->own_profile != NULL) {
		g_autofree gchar *kept = info->own_folder != NULL ?
			g_strdup_printf("Books has it already. It keeps its library folder, %s, and its format profile, %s.",
				info->own_folder, info->own_profile) :
			g_strdup_printf("Books has it already, with no library folder. It keeps its format profile, %s.",
				info->own_profile);

		ADD(form, text("help", kept));
		if (info->own_folder == NULL)
			ADD(form, choice_select(root_id, "root", "Library folder", roots, root, "Choose a folder"));
		return;
	}
	ADD(form, choice_select(root_id, "root", "Library folder", roots, root, "Choose a folder"));
	ADD(form, choice_select(profile_id, "profile", book ? "Format profile" : "Quality profile", book ?
		work->book_profiles : work->profiles, profile, "Choose a profile"));
}

static const gchar *
wait_words(const AxisRequestInfo *info)
{
	const gchar *reason = info->wait_reason;

	if (g_strcmp0(reason, "no_defaults") == 0)
		return "It would be approved automatically, but no default folder and profile are set.";
	if (g_strcmp0(reason, "defaults_gone") == 0)
		return "It would be approved automatically, but the default folder or profile is missing.";
	if (g_strcmp0(reason, "too_many_seasons") == 0)
		return "It lists more seasons than are approved automatically.";
	/* (The line above says it while the details are missing.) */
	if (g_strcmp0(reason, "no_record") == 0 && !info->no_record)
		return "It would be approved automatically, but Axis could not read its details when it was asked for.";
	/* (A book's: what it is, the lines above it say.) */
	if (reason != NULL)
		return "It would be approved automatically, but a book with a possible issue needs your approval.";
	return NULL;
}

/* What a request is for, beside its title: "Seasons 1 and 2", "Movie",
 * "Book".  Transfer full. */
static gchar *
what_words(const AxisRequestInfo *info)
{
	switch (info->kind) {
	case AXIS_REQUEST_MOVIE:
		return g_strdup("Movie");
	case AXIS_REQUEST_SERIES:
		{
			gchar *seasons = axis_request_seasons_words(info->seasons);

			return seasons != NULL ? seasons : g_strdup("Series");
		}
	case AXIS_REQUEST_BOOK:
		return g_strdup("Book");
	}
	g_return_val_if_reached(g_strdup(""));
}

/* "The Lantern Orchard (2019)", "The Saltmere Ledger (1931) by Ann
 * Example".  Transfer full. */
static gchar *
info_label(const AxisRequestInfo *info)
{
	g_autofree gchar *label = title_label(info->title, info->year);

	return info->kind == AXIS_REQUEST_BOOK && info->authors != NULL ? g_strdup_printf("%s by %s", label, info->authors) :
		g_steal_pointer(&label);
}

static gchar *
book_href(gint64 book_id)
{
	return g_strdup_printf("/books/%" G_GINT64_FORMAT, book_id);
}

static HtmxNode *
title_cell(const AxisRequestInfo *info)
{
	HtmxTd *td = htmx_td_new();
	g_autofree gchar *label = info_label(info);
	/* A book that Books has: its own page there. */
	g_autofree gchar *href = info->book_id != 0 && !info->kind_off ? book_href(info->book_id) :
		g_strdup_printf("/title/%" G_GINT64_FORMAT, info->title_id);
	HtmxA *link = htmx_a_new_with_href(href);

	htmx_node_set_text_content(HTMX_NODE(link), label);
	ADD(td, link);
	return HTMX_NODE(td);
}

/* The controls of a request for an administrator.  Approve (or Try adding
 * it again) is the main button where the request is alone in its card
 * (@main, its own page); in the list, a card of many, it is outlined. */
static HtmxNode *
admin_controls(
	HtmxRequest           *request,
	const PageWork        *work,
	const AxisRequestInfo *info,
	gboolean               main
){
	HtmxDiv *box = htmx_div_new();
	g_autofree gchar *base = g_strdup_printf("/requests/%s", info->public_id);

	htmx_element_add_class(HTMX_ELEMENT(box), "actions");
	if (info->decision == AXIS_REQUEST_WAITING) {
		g_autofree gchar *approve = g_strconcat(base, "/approve", NULL);
		g_autofree gchar *decline = g_strconcat(base, "/decline", NULL);
		g_autofree gchar *reason_id = g_strdup_printf("reason-%s", info->public_id);
		g_autofree gchar *close_id = g_strdup_printf("close-%s", info->public_id);
		HtmxNode *decline_form = axis_web_auth_post_form(request, decline);
		HtmxNode *reason = axis_web_storage_text_field(reason_id, "Reason for declining", "reason", NULL, NULL,
			"Shown to the person who asked. At most 300 characters.");

		/* (A book while Books is off cannot be added: the notes beside it say
		 * so.) */
		if (info->kind != AXIS_REQUEST_BOOK || !info->kind_off) {
			HtmxNode *approve_form = axis_web_auth_post_form(request, approve);

			htmx_element_add_class(HTMX_ELEMENT(approve_form), "form");
			add_placement(approve_form, work, info);
			if (info->alike != NULL) {
				g_autoptr(GString) seen = g_string_new(NULL);
				guint i;

				for (i = 0; i < info->alike->len; i++)
					g_string_append_printf(seen, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "",
						((const AxisBooksAlike *)g_ptr_array_index(info->alike, i))->title_id);
				ADD(approve_form, axis_web_auth_hidden(SEEN_FIELD, seen->str));
			}
			ADD(approve_form, axis_web_auth_button("Approve", main ? "button-primary button-small" : "button-small"));
			ADD(box, approve_form);
		}
		htmx_element_add_class(HTMX_ELEMENT(decline_form), "form");
		ADD(decline_form, reason);
		ADD(decline_form, axis_web_storage_checkbox(close_id, "Do not ask again: close the title to requests", "close",
			FALSE));
		ADD(decline_form, axis_web_auth_button("Decline", "button-small"));
		ADD(box, decline_form);
	} else if (info->decision == AXIS_REQUEST_APPROVED && info->state == AXIS_REQUEST_STATE_FAILED &&
	           info->cause == AXIS_REQUEST_CAUSE_NOT_ADDED) {
		g_autofree gchar *retry = g_strconcat(base, "/retry", NULL);
		HtmxNode *retry_form = axis_web_auth_post_form(request, retry);

		htmx_element_add_class(HTMX_ELEMENT(retry_form), "form");
		add_placement(retry_form, work, info);
		ADD(retry_form, axis_web_auth_button("Try adding it again", main ? "button-primary button-small" :
			"button-small"));
		/* A series that could not follow TheTVDB's aired order: the other way
		 * out the Add form offers too (tvdb-keys-and-default-source), with the
		 * same folder and profile; only this button sends "numbering". */
		if (info->no_tvdb_order) {
			HtmxNode *tmdb = axis_web_auth_button("Add it with TMDb's numbering", "button-small");

			htmx_element_set_attribute(HTMX_ELEMENT(tmdb), "name", "numbering");
			htmx_element_set_attribute(HTMX_ELEMENT(tmdb), "value", "tmdb");
			ADD(retry_form, tmdb);
		}
		ADD(box, retry_form);
	}
	if (info->decision == AXIS_REQUEST_DECLINED || info->decision == AXIS_REQUEST_WAITING) {
		g_autofree gchar *close = g_strdup_printf("/requests/titles/%" G_GINT64_FORMAT "/close", info->title_id);
		HtmxNode *close_form = axis_web_auth_post_form(request, close);

		htmx_element_add_class(HTMX_ELEMENT(close_form), "inline-form");
		ADD(close_form, axis_web_auth_button("Close the title to requests", "button-small"));
		ADD(box, close_form);
	}
	return HTMX_NODE(box);
}

/* What an administrator should know of a book before deciding, added to
 * @td. */
static void
add_book_notes(
	gpointer               td,
	const AxisRequestInfo *info
){
	guint i;

	if (info->kind_off) {
		HtmxA *modules = htmx_a_new_with_href("/admin/modules");

		ADD(td, text("help", "The Books module is switched off, so the request rests until it is on again. You can "
			"decline it now. To approve it, switch Books on."));
		htmx_node_set_text_content(HTMX_NODE(modules), "Open Modules");
		ADD(td, modules);
	}
	if (info->stopped)
		ADD(td, text("help", "Books has it and does not look for it: an administrator stopped it, or it has no library "
			"folder. An approval looks for it again."));
	if (info->compilation)
		ADD(td, text("help", "It holds several books in one."));
	if (info->partial)
		ADD(td, text("help", "It is a part of a book, not a whole one."));
	if (info->no_record && !info->kind_off && info->own_profile == NULL)
		ADD(td, text("help", "Axis could not read its details, so it cannot tell whether Books has it already."));
	if (info->authors == NULL)
		ADD(td, text("help", "Its author is not known, so Axis cannot tell its file from another book's, and compares it "
			"with other books by its title alone."));
	if (info->removed_before)
		ADD(td, text("help", "It was removed from Books before."));
	if (info->language != NULL) {
		g_autofree gchar *words = g_strdup_printf("Its editions are in %s, which the format profile for requested books "
			"does not take. Choose a profile that does, or Axis finds nothing.", info->language);

		ADD(td, text("help", words));
	}
	for (i = 0; info->alike != NULL && i < info->alike->len; i++) {
		const AxisBooksAlike *alike = g_ptr_array_index(info->alike, i);
		HtmxP *line = htmx_p_new();
		HtmxSpan *before = htmx_span_new();
		HtmxSpan *after = htmx_span_new();
		HtmxA *link;
		g_autofree gchar *href = alike->book_id != 0 && !info->kind_off ? book_href(alike->book_id) :
			g_strdup_printf("/title/%" G_GINT64_FORMAT, alike->title_id);
		const gchar *where = alike->book_id != 0 ? ", which is in Books" : alike->removed ?
			", which was removed from Books" : NULL;
		g_autofree gchar *rest = NULL;
		gboolean closed = FALSE;
		guint j;

		for (j = 0; !closed && info->alike_closed != NULL && j < info->alike_closed->len; j++)
			closed = g_array_index(info->alike_closed, gint64, j) == alike->title_id;
		if (closed)
			rest = where != NULL ? g_strdup_printf("%s and was closed to requests.", where) :
				g_strdup(", which was closed to requests.");
		else
			rest = g_strdup_printf("%s.", where != NULL ? where : ", which was asked for or is in the library");
		htmx_element_add_class(HTMX_ELEMENT(line), "help");
		htmx_node_set_text_content(HTMX_NODE(before), "It looks like the same book as ");
		ADD(line, before);
		link = htmx_a_new_with_href(href);
		htmx_node_set_text_content(HTMX_NODE(link), alike->label);
		ADD(line, link);
		htmx_node_set_text_content(HTMX_NODE(after), rest);
		ADD(line, after);
		ADD(td, line);
	}
}

/* What an administrator is told beside a request, added to @td (a table
 * cell on the list, a block on the request's own page). */
static void
add_admin_notes(
	gpointer               td,
	const AxisRequestInfo *info
){
	g_autofree gchar *state = axis_request_info_words(info);

	ADD(td, text(NULL, state));
	if (info->decision == AXIS_REQUEST_WAITING) {
		const gchar *why = wait_words(info);
		g_autofree gchar *look = NULL;

		if (!info->look_known)
			look = g_strdup("An approval looks for the aired episodes of its seasons; how many is not known until "
				"the series' episodes have been read.");
		else if (info->kind == AXIS_REQUEST_MOVIE)
			look = g_strdup(info->would_look_for == 0 ? "An approval looks for nothing: it is in the library." :
				"An approval looks for 1 movie.");
		else if (info->kind == AXIS_REQUEST_BOOK)
			look = g_strdup(info->would_look_for == 0 ? "An approval looks for nothing: it is in the library." :
				"An approval adds the book to Books, and Axis looks for it.");
		else
			look = g_strdup_printf("An approval looks for %u aired %s.", info->would_look_for,
				info->would_look_for == 1 ? "episode" : "episodes");
		if (info->kind != AXIS_REQUEST_BOOK || !info->kind_off)
			ADD(td, text("help", look));
		if (info->kind == AXIS_REQUEST_BOOK)
			add_book_notes(td, info);
		if (why != NULL)
			ADD(td, text("help", why));
	}
	if (info->n_followers > 0) {
		g_autofree gchar *followers = g_strdup_printf("%u more %s for it.", info->n_followers,
			info->n_followers == 1 ? "person asked" : "people asked");

		ADD(td, text("help", followers));
	}
	if (info->declined_before > 0) {
		g_autofree gchar *before = info->declined_before == 1 ? g_strdup("It was declined once before.") :
			g_strdup_printf("It was declined %u times before.", info->declined_before);

		ADD(td, text("help", before));
	}
	if (info->decision == AXIS_REQUEST_DECLINED && info->decline_reason != NULL) {
		g_autofree gchar *reason = g_strdup_printf("Reason: %s", info->decline_reason);

		ADD(td, text("help", reason));
	}
	/* The engine's own reason: an administrator's alone. */
	if (info->decision == AXIS_REQUEST_APPROVED && info->add_error != NULL && info->added_us == 0)
		ADD(td, text("request-add-error", info->add_error));
	else if (info->state == AXIS_REQUEST_STATE_FAILED && info->cause == AXIS_REQUEST_CAUSE_NOT_ADDED)
		ADD(td, text("request-add-error", "It was approved, and Axis stopped before its title was added."));
}

static HtmxNode *
admin_notes(const AxisRequestInfo *info)
{
	HtmxTd *td = htmx_td_new();

	/* Sentences under the state: on a phone the cell takes its own line, so
	 * that the title beside it is not left one letter wide. */
	htmx_element_add_class(HTMX_ELEMENT(td), "state-detail");
	add_admin_notes(td, info);
	return HTMX_NODE(td);
}

static HtmxNode *
admin_table(
	HtmxRequest    *request,
	const PageWork *work,
	gboolean        waiting,
	AxisWebNotice  *notice
){
	static const AxisWebColumn columns[] = {
		{ "Title", AXIS_WEB_COL_NAME },
		{ "Asked by", AXIS_WEB_COL_TEXT },
		{ "What", AXIS_WEB_COL_TEXT },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Decide", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	HtmxNode *table = axis_web_table_new("requests", columns);
	HtmxTbody *body = htmx_tbody_new();
	guint shown = 0;
	guint i;

	for (i = 0; i < work->requests->len; i++) {
		const AxisRequestInfo *info = g_ptr_array_index(work->requests, i);
		g_autofree gchar *row_id = g_strdup_printf("request-%s", info->public_id);
		g_autofree gchar *what = what_words(info);
		g_autofree gchar *when = axis_web_storage_format_time(info->created_us, "");
		g_autofree gchar *who = g_strdup_printf("%s%s, %s", info->requested_name, info->requested_by == 0 ?
			" (account removed)" : "", when);
		HtmxNode *first;
		HtmxTr *row;

		if ((info->decision == AXIS_REQUEST_WAITING) != waiting)
			continue;
		row = htmx_tr_new();
		htmx_element_set_id(HTMX_ELEMENT(row), row_id);
		first = title_cell(info);
		axis_web_notice_put(notice, first, row_id);
		ADD(row, first);
		ADD(row, cell(who));
		ADD(row, cell(what));
		ADD(row, admin_notes(info));
		{
			HtmxTd *controls = htmx_td_new();

			ADD(controls, admin_controls(request, work, info, FALSE));
			ADD(row, controls);
		}
		ADD(body, row);
		shown++;
	}
	if (shown == 0) {
		g_object_unref(body);
		g_object_unref(table);
		return NULL;
	}
	ADD(table, body);
	return table;
}

static HtmxNode *
defaults_card(
	HtmxRequest    *request,
	const PageWork *work
){
	HtmxNode *card = axis_web_storage_card("Defaults");
	HtmxNode *form = axis_web_auth_post_form(request, "/requests/defaults");
	HtmxA *people = htmx_a_new_with_href("/requests/people");

	htmx_element_set_id(HTMX_ELEMENT(card), "defaults");
	ADD(card, text("help", "Where an approved request puts its title. A person who asks never chooses either. With "
		"none set, every approval asks you, and no request is approved automatically."));
	if ((work->defaults.movies_root != 0 || work->defaults.movies_profile != 0) && !work->defaults.movies_ok)
		ADD(card, axis_web_auth_notice(TRUE, "The default folder or profile for movie requests is missing. Choose "
			"them again."));
	if ((work->defaults.series_root != 0 || work->defaults.series_profile != 0) && !work->defaults.series_ok)
		ADD(card, axis_web_auth_notice(TRUE, "The default folder or profile for series requests is missing. Choose "
			"them again."));
	if (work->books && (work->defaults.books_root != 0 || work->defaults.books_profile != 0) && !work->defaults.books_ok)
		ADD(card, axis_web_auth_notice(TRUE, "The default folder or profile for book requests is missing. Choose "
			"them again."));
	if (work->music && (work->defaults.music_root != 0 || work->defaults.music_profile != 0) && !work->defaults.music_ok)
		ADD(card, axis_web_auth_notice(TRUE, "The default Music folder or format profile for albums added through the "
			"API is missing. Choose them again."));
	htmx_element_add_class(HTMX_ELEMENT(form), "form");
	ADD(form, choice_select("default-movies-root", "movies_root", "Library folder for requested movies",
		work->movie_roots, work->defaults.movies_root, "None"));
	ADD(form, choice_select("default-movies-profile", "movies_profile", "Quality profile for requested movies",
		work->profiles, work->defaults.movies_profile, "None"));
	ADD(form, choice_select("default-series-root", "series_root", "Library folder for requested series",
		work->series_roots, work->defaults.series_root, "None"));
	ADD(form, choice_select("default-series-profile", "series_profile", "Quality profile for requested series",
		work->profiles, work->defaults.series_profile, "None"));
	if (work->books) {
		ADD(form, choice_select("default-books-root", "books_root", "Library folder for requested books",
			work->book_roots, work->defaults.books_root, "None"));
		ADD(form, choice_select("default-books-profile", "books_profile", "Format profile for requested books",
			work->book_profiles, work->defaults.books_profile, "None"));
	}
	/* Music has no requests: these two are for an album that a client of the
	 * API adds (add_album), and the portal never asks for one. */
	if (work->music) {
		ADD(form, choice_select("default-music-root", "music_root", "Music folder for albums added through the API",
			work->music_roots, work->defaults.music_root, "None"));
		ADD(form, choice_select("default-music-profile", "music_profile", "Format profile for albums added through "
			"the API", work->music_profiles, work->defaults.music_profile, "None"));
	}
	ADD(form, axis_web_auth_button("Save the defaults", "button-primary"));
	ADD(card, form);
	htmx_node_set_text_content(HTMX_NODE(people), "People: automatic approval and limits");
	ADD(card, people);
	return card;
}

static HtmxNode *
closed_card(
	HtmxRequest    *request,
	const PageWork *work
){
	static const AxisWebColumn columns[] = {
		{ "Title", AXIS_WEB_COL_NAME },
		{ "Closed", AXIS_WEB_COL_TEXT },
		{ "Open", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	HtmxNode *card = axis_web_storage_card("Closed to requests");
	HtmxNode *table;
	HtmxTbody *body;
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(card), "closed");
	if (work->closed == NULL || work->closed->len == 0) {
		ADD(card, text("help", "No title is closed to requests. Close one when you decline a request for it, with "
			"\"Do not ask again\"."));
		return card;
	}
	table = axis_web_table_new("requests-closed", columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->closed->len; i++) {
		const AxisRequestClosed *closed = g_ptr_array_index(work->closed, i);
		g_autofree gchar *label = title_label(closed->title, closed->year);
		g_autofree gchar *when = axis_web_storage_format_time(closed->closed_us, "");
		g_autofree gchar *who = g_strdup_printf("%s%s%s", closed->closed_by != NULL ? closed->closed_by : "", closed->closed_by !=
			NULL ? ", " : "", when);
		g_autofree gchar *action = g_strdup_printf("/requests/titles/%" G_GINT64_FORMAT "/open", closed->title_id);
		HtmxNode *form = axis_web_auth_post_form(request, action);
		HtmxTr *row = htmx_tr_new();
		HtmxTd *controls = htmx_td_new();

		htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
		ADD(form, axis_web_auth_button("Open to requests again", "button-small"));
		ADD(controls, form);
		ADD(row, cell(label));
		ADD(row, cell(who));
		ADD(row, controls);
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	return card;
}

static HtmxResponse *
admin_page(
	HtmxRequest    *request,
	const PageWork *work
){
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(HtmxHeading) heading = htmx_h1_new();
	HtmxNode *waiting = axis_web_storage_card("Waiting for you");
	HtmxNode *decided = axis_web_storage_card("Decided");
	HtmxNode *table;
	AxisWebNotice notice;

	htmx_node_set_text_content(HTMX_NODE(heading), "Requests");
	htmx_node_add_child(HTMX_NODE(content), HTMX_NODE(heading));
	ADD(content, axis_web_page_intro("What people asked for. A request waits here until you approve or decline "
		"it; an approval adds the title with the folder and the profile you choose, and Axis searches for it."));
	axis_web_notice_begin(&notice, request, FALSE,
		g_strdup(done_message(htmx_request_get_query_param(request, AXIS_WEB_PLACE_DONE))), HTMX_NODE(content));
	htmx_element_set_id(HTMX_ELEMENT(waiting), "waiting");
	table = admin_table(request, work, TRUE, &notice);
	if (table != NULL) {
		if (work->n_waiting > PAGE_ROWS) {
			g_autofree gchar *more = g_strdup_printf("%u requests wait; the oldest %u are listed.", work->n_waiting,
				(guint)PAGE_ROWS);

			ADD(waiting, text("help", more));
		}
		ADD(waiting, table);
	} else {
		ADD(waiting, text("help", "No request waits for you."));
	}
	ADD(content, waiting);
	htmx_element_set_id(HTMX_ELEMENT(decided), "decided");
	table = admin_table(request, work, FALSE, &notice);
	if (table != NULL)
		ADD(decided, table);
	else
		ADD(decided, text("help", "Nothing was decided yet."));
	ADD(content, decided);
	{
		HtmxNode *defaults = defaults_card(request, work);
		HtmxNode *closed = closed_card(request, work);

		axis_web_notice_put(&notice, defaults, "defaults");
		axis_web_notice_put(&notice, closed, "closed");
		ADD(content, defaults);
		ADD(content, closed);
	}
	axis_web_notice_end(&notice);
	axis_web_table_apply_roles(HTMX_NODE(content));
	return axis_web_page_respond(request, "Requests", HTMX_NODE(content));
}

/* A request's state for the person who asked or follows: fixed words, and
 * the administrator's reason for a decline. */
static HtmxNode *
own_state_cell(const AxisRequestInfo *info)
{
	HtmxTd *td = htmx_td_new();
	g_autofree gchar *state = axis_request_info_words(info);

	/* A line of its own on a phone, as the administrator's: the sentence of a
	 * title not out yet left the title beside it one letter wide. */
	htmx_element_add_class(HTMX_ELEMENT(td), "state-detail");
	ADD(td, text(NULL, state));
	if ((info->decision == AXIS_REQUEST_DECLINED || info->decision == AXIS_REQUEST_REPLACED) &&
	    info->decline_reason != NULL) {
		g_autofree gchar *reason = g_strdup_printf("Reason: %s", info->decline_reason);

		ADD(td, text("help", reason));
	}
	return HTMX_NODE(td);
}

static HtmxNode *
own_controls(
	HtmxRequest           *request,
	const PageWork        *work,
	const AxisRequestInfo *info
){
	HtmxTd *td = htmx_td_new();
	g_autofree gchar *action = NULL;
	HtmxNode *form;

	if (info->requested_by == work->viewer && info->decision == AXIS_REQUEST_WAITING) {
		action = g_strdup_printf("/requests/%s/withdraw", info->public_id);
		form = axis_web_auth_post_form(request, action);
		htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
		ADD(form, axis_web_auth_button("Withdraw", "button-small"));
		ADD(td, form);
	} else if (info->follows && info->requested_by != work->viewer) {
		action = g_strdup_printf("/requests/%s/unfollow", info->public_id);
		form = axis_web_auth_post_form(request, action);
		htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
		ADD(form, axis_web_auth_button("Stop following", "button-small"));
		ADD(td, form);
	}
	return HTMX_NODE(td);
}

static HtmxResponse *
own_page(
	AxisRequests   *self,
	HtmxRequest    *request,
	const PageWork *work
){
	static const AxisWebColumn columns[] = {
		{ "Title", AXIS_WEB_COL_NAME },
		{ "What", AXIS_WEB_COL_TEXT },
		{ "State", AXIS_WEB_COL_STATE },
		{ "Asked", AXIS_WEB_COL_TEXT },
		{ "Change", AXIS_WEB_COL_CONTROLS },
		{ NULL, 0 }
	};
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(HtmxHeading) heading = htmx_h1_new();
	HtmxNode *card = axis_web_storage_card("What you asked for");
	gboolean show_who = axis_requests_show_who(self);
	AxisWebNotice notice;
	guint i;

	htmx_node_set_text_content(HTMX_NODE(heading), "My requests");
	htmx_node_add_child(HTMX_NODE(content), HTMX_NODE(heading));
	ADD(content, axis_web_page_intro(work->books ? "What you asked for and what became of it. Ask for a movie, a "
		"series or a book from its page or from a search, or for a movie or a series from Discover; an administrator "
		"approves or declines." : "What you asked for and what became of it. Ask for a movie or a series from "
		"its page, from a search or from Discover; an administrator approves or declines."));
	axis_web_notice_begin(&notice, request, FALSE,
		g_strdup(done_message(htmx_request_get_query_param(request, AXIS_WEB_PLACE_DONE))), HTMX_NODE(content));
	if (work->quota_read) {
		HtmxNode *left = axis_web_storage_card("What you can still ask for");
		g_autofree gchar *movies = axis_request_quota_words(&work->quota, AXIS_REQUEST_MOVIE);
		g_autofree gchar *seasons = axis_request_quota_words(&work->quota, AXIS_REQUEST_SERIES);
		g_autofree gchar *movies_line = g_strdup_printf("Movies: %s.", movies);
		g_autofree gchar *seasons_line = g_strdup_printf("Seasons of series: %s.", seasons);

		htmx_element_set_id(HTMX_ELEMENT(left), "quota");
		ADD(left, text(NULL, movies_line));
		ADD(left, text(NULL, seasons_line));
		if (work->books) {
			g_autofree gchar *books = axis_request_quota_words(&work->quota, AXIS_REQUEST_BOOK);
			g_autofree gchar *books_line = g_strdup_printf("Books: %s.", books);

			ADD(left, text(NULL, books_line));
		}
		ADD(left, text("help", "A request you withdraw gives its count back. One that was declined keeps it."));
		if (!work->quota.movies.unlimited) {
			g_autofree gchar *ceiling = g_strdup_printf("Whatever becomes of them, you can make at most %d requests "
				"in 24 hours, the ones you withdraw included.", AXIS_REQUESTS_MAX_A_DAY);

			ADD(left, text("help", ceiling));
		}
		ADD(content, left);
	}
	htmx_element_set_id(HTMX_ELEMENT(card), "mine");
	if (work->requests->len == 0) {
		ADD(card, text("help", "You have not asked for anything yet."));
	} else {
		HtmxNode *table = axis_web_table_new("requests-mine", columns);
		HtmxTbody *body = htmx_tbody_new();

		for (i = 0; i < work->requests->len; i++) {
			const AxisRequestInfo *info = g_ptr_array_index(work->requests, i);
			g_autofree gchar *row_id = g_strdup_printf("request-%s", info->public_id);
			g_autofree gchar *what = what_words(info);
			g_autofree gchar *when = axis_web_storage_format_time(info->created_us, "");
			g_autofree gchar *asked = NULL;
			HtmxTr *row = htmx_tr_new();
			HtmxNode *first = title_cell(info);

			/* Another person's name only as the setting allows. */
			if (info->requested_by == work->viewer)
				asked = g_strdup_printf("You, %s", when);
			else if (show_who)
				asked = g_strdup_printf("%s, %s. You follow it.", info->requested_name, when);
			else
				asked = g_strdup_printf("Someone else, %s. You follow it.", when);
			htmx_element_set_id(HTMX_ELEMENT(row), row_id);
			axis_web_notice_put(&notice, first, row_id);
			ADD(row, first);
			ADD(row, cell(what));
			ADD(row, own_state_cell(info));
			ADD(row, cell(asked));
			ADD(row, own_controls(request, work, info));
			ADD(body, row);
		}
		ADD(table, body);
		ADD(card, table);
	}
	ADD(content, card);
	axis_web_notice_end(&notice);
	axis_web_table_apply_roles(HTMX_NODE(content));
	return axis_web_page_respond(request, "My requests", HTMX_NODE(content));
}

/* One request: to an administrator with its controls, to the person who
 * asked or follows as their list shows it. */
static HtmxResponse *
one_page(
	AxisRequests   *self,
	HtmxRequest    *request,
	const PageWork *work
){
	const AxisRequestInfo *info = work->one;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(HtmxHeading) heading = htmx_h1_new();
	g_autofree gchar *label = info_label(info);
	g_autofree gchar *what = what_words(info);
	g_autofree gchar *state = axis_request_info_words(info);
	g_autofree gchar *when = axis_web_storage_format_time(info->created_us, "");
	g_autofree gchar *asked = NULL;
	HtmxNode *card = axis_web_storage_card(label);
	HtmxA *back = htmx_a_new_with_href("/requests");

	htmx_node_set_text_content(HTMX_NODE(heading), "A request");
	htmx_node_add_child(HTMX_NODE(content), HTMX_NODE(heading));
	htmx_node_set_text_content(HTMX_NODE(back), work->admin ? "All requests" : "My requests");
	ADD(content, back);
	if (work->again)
		ADD(content, axis_web_auth_notice(TRUE, "Not approved yet: it looks like the same book as another, which this page "
			"now names. Approve it again to add it all the same."));
	if (work->admin || info->requested_by == work->viewer || axis_requests_show_who(self))
		asked = g_strdup_printf("Asked by %s, %s.", info->requested_by == work->viewer ? "you" : info->requested_name,
			when);
	else
		asked = g_strdup_printf("Asked %s.", when);
	ADD(card, text(NULL, what));
	ADD(card, text(NULL, asked));
	if (work->admin) {
		HtmxDiv *holder = htmx_div_new();

		add_admin_notes(holder, info);
		ADD(card, holder);
		ADD(card, admin_controls(request, work, info, TRUE));
	} else {
		ADD(card, text(NULL, state));
		if ((info->decision == AXIS_REQUEST_DECLINED || info->decision == AXIS_REQUEST_REPLACED) &&
		    info->decline_reason != NULL) {
			g_autofree gchar *reason = g_strdup_printf("Reason: %s", info->decline_reason);

			ADD(card, text("help", reason));
		}
	}
	ADD(content, card);
	return axis_web_page_respond(request, "A request", HTMX_NODE(content));
}

/* An approval that would add a book like another which its page did not name:
 * the request's page as it is now, with the choices that were made. */
static PageWork *
page_again_read(
	AxisRequests *self,
	const gchar  *public_id,
	gint64        viewer,
	gint64        root_id,
	gint64        profile_id
){
	PageWork *work = g_new0(PageWork, 1);

	work->admin = TRUE;
	work->viewer = viewer;
	work->public_id = g_strdup(public_id);
	work->again = TRUE;
	page_run(self, work);
	/* (Not read, or changed since: the refusal's own words are the answer.) */
	if (work->error != NULL || work->one->decision != AXIS_REQUEST_WAITING || work->one->alike == NULL) {
		page_work_free(work);
		return NULL;
	}
	work->one->root_id = root_id;
	work->one->profile_id = profile_id;
	return work;
}

static HtmxResponse *
page_again(
	AxisRequests   *self,
	HtmxRequest    *request,
	const PageWork *work
){
	HtmxResponse *response = one_page(self, request, work);

	htmx_response_set_status(response, 409);
	return response;
}

static HtmxResponse *
page_done(
	AxisRequests *self,
	HtmxRequest  *request,
	gpointer      data
){
	PageWork *work = data;

	if (work->error != NULL)
		return refusal(request, "Requests", work->error);
	if (work->public_id != NULL)
		return one_page(self, request, work);
	return work->admin ? admin_page(request, work) : own_page(self, request, work);
}

static HtmxResponse *
handle_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisRequests *self = user_data;
	PageWork *work = g_new0(PageWork, 1);

	work->admin = axis_web_request_is_admin(request);
	work->viewer = axis_web_request_get_user_id(request);
	return dispatch(self, request, page_run, page_done, work, page_work_free);
}

static HtmxResponse *
handle_one(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisRequests *self = user_data;
	const gchar *id = params != NULL ? g_hash_table_lookup(params, "id") : NULL;
	PageWork *work;

	if (id == NULL || strlen(id) != 22)
		return not_found(request);
	work = g_new0(PageWork, 1);
	work->admin = axis_web_request_is_admin(request);
	work->viewer = axis_web_request_get_user_id(request);
	work->public_id = g_strdup(id);
	return dispatch(self, request, page_run, page_done, work, page_work_free);
}

/* ── The defaults and the people (administrators) ───────────────── */

typedef struct
{
	AxisRequestDefaults  defaults;
	AxisRequestPerson    person;
	gboolean             is_person;
	gboolean             is_new_accounts;
	gboolean             new_movies;
	gboolean             new_series;
	gboolean             books;		/* the form had the books' fields */
	gboolean             new_books;
	gboolean             music;		/* the form had the albums' fields */
	GError              *error;
} SaveWork;

static void
save_work_free(gpointer data)
{
	SaveWork *work = data;

	g_clear_error(&work->error);
	g_free(work);
}

static void
save_run(
	AxisRequests *self,
	gpointer      data
){
	SaveWork *work = data;

	/* A form drawn while Books was off has nothing of books, and changes
	 * nothing of them. */
	work->person.keep_books = !work->books;
	work->defaults.keep_books = !work->books;
	/* And one drawn while Music was off, nothing of albums. */
	work->defaults.keep_music = !work->music;
	if (work->is_new_accounts)
		(void)(axis_requests_set_new_account_switches(self, work->new_movies, work->new_series, &work->error) &&
			(!work->books || axis_requests_set_new_account_books(self, work->new_books, &work->error)));
	else if (work->is_person)
		axis_requests_set_person(self, &work->person, &work->error);
	else
		axis_requests_set_defaults(self, &work->defaults, &work->error);
}

static HtmxResponse *
save_done(
	AxisRequests *self,
	HtmxRequest  *request,
	gpointer      data
){
	SaveWork *work = data;
	g_autofree gchar *row = NULL;

	if (work->error != NULL)
		return refusal(request, "Not saved", work->error);
	if (work->is_new_accounts) {
		axis_web_storage_audit(request, "the switches that new accounts start with changed");
		return axis_web_place_redirect(request, "/requests/people", "new_accounts_saved", "new-accounts");
	}
	if (!work->is_person) {
		axis_web_storage_audit(request, "the defaults for requests changed");
		return axis_web_place_redirect(request, "/requests", "defaults_saved", "defaults");
	}
	axis_web_storage_audit(request, "the request switches and limits of account %" G_GINT64_FORMAT " changed",
		work->person.id);
	row = g_strdup_printf("person-%" G_GINT64_FORMAT, work->person.id);
	return axis_web_place_redirect(request, "/requests/people", "person_saved", row);
}

/* Says in a form of ticks that the books' were among them: a tick that is off
 * is not posted. */
#define BOOKS_FIELD "with_books"

static HtmxResponse *
handle_new_accounts(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SaveWork *work = g_new0(SaveWork, 1);

	work->is_new_accounts = TRUE;
	work->new_movies = axis_web_storage_form_yes(request, "new_auto_movies");
	work->new_series = axis_web_storage_form_yes(request, "new_auto_series");
	work->books = axis_web_storage_form_yes(request, BOOKS_FIELD);
	work->new_books = axis_web_storage_form_yes(request, "new_auto_books");
	return dispatch(user_data, request, save_run, save_done, work, save_work_free);
}

static HtmxResponse *
handle_defaults(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SaveWork *work = g_new0(SaveWork, 1);

	work->defaults.movies_root = form_id(request, "movies_root");
	work->defaults.movies_profile = form_id(request, "movies_profile");
	work->defaults.series_root = form_id(request, "series_root");
	work->defaults.series_profile = form_id(request, "series_profile");
	work->books = htmx_request_get_form_value(request, "books_root") != NULL &&
		htmx_request_get_form_value(request, "books_profile") != NULL;
	work->defaults.books_root = form_id(request, "books_root");
	work->defaults.books_profile = form_id(request, "books_profile");
	work->music = htmx_request_get_form_value(request, "music_root") != NULL &&
		htmx_request_get_form_value(request, "music_profile") != NULL;
	work->defaults.music_root = form_id(request, "music_root");
	work->defaults.music_profile = form_id(request, "music_profile");
	return dispatch(user_data, request, save_run, save_done, work, save_work_free);
}

/* A limit from the form: empty for the installation's (-1), else 0 to 1000;
 * FALSE for anything else. */
static gboolean
form_limit(
	HtmxRequest *request,
	const gchar *name,
	gint        *limit
){
	const gchar *value = htmx_request_get_form_value(request, name);
	guint64 number = 0;

	*limit = -1;
	if (value == NULL || value[0] == '\0')
		return TRUE;
	if (!axis_web_storage_form_u64(request, name, &number) || number > AXIS_REQUESTS_MAX_LIMIT)
		return FALSE;
	*limit = (gint)number;
	return TRUE;
}

static HtmxResponse *
handle_person(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	SaveWork *work = g_new0(SaveWork, 1);

	work->is_person = TRUE;
	work->person.id = axis_web_storage_param_id(params);
	work->person.auto_movies = axis_web_storage_form_yes(request, "auto_movies");
	work->person.auto_series = axis_web_storage_form_yes(request, "auto_series");
	work->books = axis_web_storage_form_yes(request, BOOKS_FIELD);
	work->person.auto_books = axis_web_storage_form_yes(request, "auto_books");
	if (work->person.id <= 0) {
		save_work_free(work);
		return axis_web_error_respond(request, 404, "Not found", "There is no such account.");
	}
	if (!form_limit(request, "movies_limit", &work->person.movies_limit) ||
	    !form_limit(request, "seasons_limit", &work->person.seasons_limit) ||
	    !form_limit(request, "books_limit", &work->person.books_limit)) {
		save_work_free(work);
		return axis_web_error_respond(request, 400, "Not saved", "A limit is a number from 0 to 1000, or empty for "
			"the installation's.");
	}
	return dispatch(user_data, request, save_run, save_done, work, save_work_free);
}

static gchar *defaults_missing_words(const AxisRequestDefaults *defaults, gboolean with_books);
static void add_auto_missing(HtmxNode *parent, const AxisRequestDefaults *defaults, gboolean movies,
	gboolean series, gboolean books, const gchar *who);

static void
people_run(
	AxisRequests *self,
	gpointer      data
){
	PageWork *work = data;

	work->movies_limit = axis_requests_setting_int(self, AXIS_REQUESTS_SETTING_MOVIES, 5);
	work->seasons_limit = axis_requests_setting_int(self, AXIS_REQUESTS_SETTING_SEASONS, 5);
	work->books_limit = axis_requests_setting_int(self, AXIS_REQUESTS_SETTING_BOOKS, 5);
	work->books = axis_requests_kind_on(self, AXIS_REQUEST_BOOK);
	work->window = axis_requests_window(self);
	work->new_movies = self->settings != NULL &&
		axis_settings_lookup(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_MOVIES, NULL) != NULL &&
		axis_settings_get_boolean(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_MOVIES);
	work->new_series = self->settings != NULL &&
		axis_settings_lookup(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_SERIES, NULL) != NULL &&
		axis_settings_get_boolean(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_SERIES);
	work->new_books = self->settings != NULL &&
		axis_settings_lookup(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_BOOKS, NULL) != NULL &&
		axis_settings_get_boolean(self->settings, AXIS_REQUESTS_SETTING_NEW_AUTO_BOOKS);
	if (!axis_requests_get_defaults(self, &work->defaults, &work->error))
		return;
	axis_requests_list_people(self, &work->people, &work->error);
}

static HtmxNode *
tick(
	const gchar *id,
	const gchar *name,
	const gchar *label_text,
	gboolean     checked
){
	HtmxDiv *field = htmx_div_new();
	HtmxInput *input = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *label = htmx_label_new_for(id);

	htmx_element_add_class(HTMX_ELEMENT(field), "field-check");
	htmx_element_set_id(HTMX_ELEMENT(input), id);
	htmx_input_set_name(input, name);
	htmx_input_set_value(input, "yes");
	if (checked)
		htmx_element_set_attribute(HTMX_ELEMENT(input), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(label), label_text);
	ADD(field, input);
	ADD(field, label);
	return HTMX_NODE(field);
}

/* One kind's cell in a person's row, on one line: how many may be asked for
 * (empty: what everyone may, which the empty box shows), and whether they are
 * approved without waiting.  Both belong to the form in the row's last cell,
 * @form_id. */
static HtmxTd *
person_kind_cell(
	const AxisRequestPerson *person,
	AxisRequestKind          kind,
	const gchar             *form_id,
	const gchar             *window,
	gint64                   usual
){
	/* By kind: what is counted, as the fields and the words name it. */
	static const struct { const gchar *counted; const gchar *heading; const gchar *kinds; const gchar *one; } names[] = {
		{ "movies", "Movies", "movies", "movie" },
		{ "seasons", "Seasons", "series", "series" },
		{ "books", "Books", "books", "book" }
	};
	const gint limits[] = { person->movies_limit, person->seasons_limit, person->books_limit };
	const gboolean autos[] = { person->auto_movies, person->auto_series, person->auto_books };
	gint own = limits[kind];
	g_autofree gchar *limit_id = g_strdup_printf("person-%" G_GINT64_FORMAT "-%s-limit", person->id, names[kind].counted);
	g_autofree gchar *auto_id = g_strdup_printf("person-%" G_GINT64_FORMAT "-auto-%s", person->id, names[kind].kinds);
	g_autofree gchar *limit_words = g_strdup_printf("%s a %s for %s", names[kind].heading, window, person->username);
	g_autofree gchar *auto_words = g_strdup_printf("Approve %s's %s requests automatically", person->username,
		names[kind].one);
	g_autofree gchar *limit_name = g_strdup_printf("%s_limit", names[kind].counted);
	g_autofree gchar *auto_name = g_strdup_printf("auto_%s", names[kind].kinds);
	g_autofree gchar *usual_text = g_strdup_printf("%" G_GINT64_FORMAT, usual);
	g_autofree gchar *own_text = own >= 0 ? g_strdup_printf("%d", own) : NULL;
	HtmxTd *cell = htmx_td_new();
	HtmxDiv *line = htmx_div_new();
	HtmxSpan *together = htmx_span_new();
	HtmxInput *limit = htmx_input_new(HTMX_INPUT_NUMBER);
	HtmxInput *box = htmx_input_new(HTMX_INPUT_CHECKBOX);
	HtmxLabel *label = htmx_label_new_for(auto_id);

	htmx_element_add_class(HTMX_ELEMENT(line), "limit-line");
	htmx_element_set_id(HTMX_ELEMENT(limit), limit_id);
	htmx_input_set_name(limit, limit_name);
	htmx_element_set_attribute(HTMX_ELEMENT(limit), "form", form_id);
	htmx_element_set_attribute(HTMX_ELEMENT(limit), "min", "0");
	htmx_element_set_attribute(HTMX_ELEMENT(limit), "max", "1000");
	htmx_element_set_attribute(HTMX_ELEMENT(limit), "aria-label", limit_words);
	htmx_input_set_placeholder(limit, usual_text);
	if (own_text != NULL)
		htmx_input_set_value(limit, own_text);
	htmx_element_set_id(HTMX_ELEMENT(box), auto_id);
	htmx_input_set_name(box, auto_name);
	htmx_input_set_value(box, "yes");
	htmx_element_set_attribute(HTMX_ELEMENT(box), "form", form_id);
	htmx_element_set_attribute(HTMX_ELEMENT(box), "aria-label", auto_words);
	if (autos[kind])
		htmx_element_set_attribute(HTMX_ELEMENT(box), "checked", "checked");
	htmx_node_set_text_content(HTMX_NODE(label), "Approve automatically");
	ADD(line, limit);
	/* The box and its words wrap as one. */
	htmx_element_add_class(HTMX_ELEMENT(together), "limit-auto");
	ADD(together, box);
	ADD(together, label);
	ADD(line, together);
	ADD(cell, line);
	return cell;
}

static HtmxResponse *
people_done(
	AxisRequests *self,
	HtmxRequest  *request,
	gpointer      data
){
	PageWork *work = data;
	const gchar *window = work->window == AXIS_REQUEST_WINDOW_DAY ? "day" :
		work->window == AXIS_REQUEST_WINDOW_MONTH ? "month" : "week";
	g_autofree gchar *movies_heading = g_strdup_printf("Movies a %s", window);
	g_autofree gchar *seasons_heading = g_strdup_printf("Seasons a %s", window);
	g_autofree gchar *books_heading = g_strdup_printf("Books a %s", window);
	const AxisWebColumn columns[] = {
		{ "Person", AXIS_WEB_COL_NAME },
		{ "Role", AXIS_WEB_COL_TEXT },
		{ movies_heading, AXIS_WEB_COL_WIDE },
		{ seasons_heading, AXIS_WEB_COL_WIDE },
		{ "Actions", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	const AxisWebColumn with_books[] = {
		{ "Person", AXIS_WEB_COL_NAME },
		{ "Role", AXIS_WEB_COL_TEXT },
		{ movies_heading, AXIS_WEB_COL_WIDE },
		{ seasons_heading, AXIS_WEB_COL_WIDE },
		{ books_heading, AXIS_WEB_COL_WIDE },
		{ "Actions", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	g_autoptr(GString) admins = g_string_new(NULL);
	g_autoptr(HtmxDiv) content = NULL;
	g_autoptr(HtmxHeading) heading = NULL;
	g_autofree gchar *usual = NULL;
	g_autofree gchar *usual_books = NULL;
	g_autofree gchar *missing = NULL;
	HtmxNode *card;
	HtmxNode *table;
	HtmxTbody *body;
	HtmxA *back;
	AxisWebNotice notice;
	guint i;

	if (work->error != NULL)
		return refusal(request, "Requests", work->error);
	content = htmx_div_new();
	heading = htmx_h1_new();
	htmx_node_set_text_content(HTMX_NODE(heading), "People who ask");
	htmx_node_add_child(HTMX_NODE(content), HTMX_NODE(heading));
	ADD(content, axis_web_page_intro("For each person: whether their requests are approved without waiting for "
		"you, and how many they may make. The switches are off for a new account, unless you switch them on for new "
		"accounts at the end of this page."));
	back = htmx_a_new_with_href("/requests");
	htmx_node_set_text_content(HTMX_NODE(back), "All requests");
	ADD(content, back);
	axis_web_notice_begin(&notice, request, FALSE,
		g_strdup(done_message(htmx_request_get_query_param(request, AXIS_WEB_PLACE_DONE))), HTMX_NODE(content));
	/* Without the defaults nothing is approved automatically: said here,
	 * where the switches are, with the way to the defaults. */
	missing = defaults_missing_words(&work->defaults, work->books);
	if (missing != NULL) {
		HtmxNode *warning = axis_web_auth_notice(TRUE, missing);
		HtmxA *set = htmx_a_new_with_href("/requests#defaults");

		htmx_node_set_text_content(HTMX_NODE(set), "Set the defaults");
		ADD(content, warning);
		ADD(content, set);
	}
	card = axis_web_storage_card("Automatic approval and limits");
	if (work->books)
		usual_books = g_strdup_printf("%" G_GINT64_FORMAT " movies, %" G_GINT64_FORMAT " seasons and %" G_GINT64_FORMAT
			" books", work->movies_limit, work->seasons_limit, work->books_limit);
	else
		usual_books = g_strdup_printf("%" G_GINT64_FORMAT " movies and %" G_GINT64_FORMAT " seasons", work->movies_limit,
			work->seasons_limit);
	usual = g_strdup_printf("Leave a limit empty for the one that everyone has: %s a %s (Settings, Requests). 0 means the "
		"person cannot ask for that kind. An automatic approval uses the default folder and profile, and never goes past "
		"the person's limit.", usual_books, window);
	ADD(card, text("help", usual));
	if (work->books)
		ADD(card, text("help", "Books with a possible issue always need your approval, for example a duplicate, a box set, "
			"an unknown author, or a book that was removed before. The request tells you why."));
	table = axis_web_table_new("request-people", work->books ? with_books : columns);
	body = htmx_tbody_new();
	for (i = 0; i < work->people->len; i++) {
		const AxisRequestPerson *person = g_ptr_array_index(work->people, i);
		g_autofree gchar *row_id = g_strdup_printf("person-%" G_GINT64_FORMAT, person->id);
		g_autofree gchar *action = g_strdup_printf("/requests/people/%" G_GINT64_FORMAT, person->id);
		g_autofree gchar *form_id = g_strdup_printf("%s-form", row_id);
		HtmxTr *row;
		HtmxTd *first;
		HtmxTd *save;
		HtmxNode *form;

		/* (Nothing to set for them: one sentence says so for all.) */
		if (person->admin) {
			g_string_append_printf(admins, "%s%s", admins->len > 0 ? ", " : "", person->username);
			continue;
		}
		row = htmx_tr_new();
		first = htmx_td_new();
		save = htmx_td_new();
		form = axis_web_auth_post_form(request, action);
		htmx_element_set_id(HTMX_ELEMENT(row), row_id);
		htmx_node_set_text_content(HTMX_NODE(first), person->username);
		axis_web_notice_put(&notice, HTMX_NODE(first), row_id);
		/* Said at the person whose switch is on and cannot work yet. */
		if (!person->disabled)
			add_auto_missing(HTMX_NODE(first), &work->defaults, person->auto_movies, person->auto_series,
				work->books && person->auto_books, "this person");
		ADD(row, first);
		ADD(row, cell(person->requester ? (person->disabled ? "Requester, disabled" : "Requester") :
			person->disabled ? "User, disabled" : "User"));
		ADD(row, person_kind_cell(person, AXIS_REQUEST_MOVIE, form_id, window, work->movies_limit));
		ADD(row, person_kind_cell(person, AXIS_REQUEST_SERIES, form_id, window, work->seasons_limit));
		if (work->books) {
			ADD(row, person_kind_cell(person, AXIS_REQUEST_BOOK, form_id, window, work->books_limit));
			ADD(form, axis_web_auth_hidden(BOOKS_FIELD, "yes"));
		}
		htmx_element_set_id(HTMX_ELEMENT(form), form_id);
		ADD(form, axis_web_auth_button("Save", "button-small"));
		ADD(save, form);
		ADD(row, save);
		ADD(body, row);
	}
	ADD(table, body);
	ADD(card, table);
	if (admins->len > 0) {
		g_autofree gchar *words = g_strdup_printf("Administrators add titles directly and are not limited: %s.", admins->str);

		ADD(card, text("help", words));
	}
	ADD(content, card);
	{
		HtmxNode *newcard = axis_web_storage_card("New accounts");
		HtmxNode *newform = axis_web_auth_post_form(request, "/requests/people/new-accounts");

		htmx_element_set_id(HTMX_ELEMENT(newcard), "new-accounts");
		ADD(newcard, text("help", "A new account starts with these switches as they are when it is made. "
			"Changing them changes nothing for accounts that exist: change those above. Automatic approval still "
			"needs the default library folder and quality profile, and is still bounded by the person's limit and "
			"by \"Most seasons approved automatically in one request\" (Settings, Requests)."));
		add_auto_missing(newcard, &work->defaults, work->new_movies, work->new_series, work->books && work->new_books,
			"new accounts");
		htmx_element_add_class(HTMX_ELEMENT(newform), "tick-line");
		ADD(newform, tick("new-auto-movies", "new_auto_movies",
			"Approve movie requests automatically for new accounts", work->new_movies));
		ADD(newform, tick("new-auto-series", "new_auto_series",
			"Approve series requests automatically for new accounts", work->new_series));
		if (work->books) {
			ADD(newform, tick("new-auto-books", "new_auto_books",
				"Approve book requests automatically for new accounts", work->new_books));
			ADD(newform, axis_web_auth_hidden(BOOKS_FIELD, "yes"));
		}
		ADD(newform, axis_web_auth_button("Save", "button-primary"));
		ADD(newcard, newform);
		ADD(content, newcard);
	}
	axis_web_notice_end(&notice);
	axis_web_table_apply_roles(HTMX_NODE(content));
	return axis_web_page_respond(request, "People who ask", HTMX_NODE(content));
}

static HtmxResponse *
handle_people(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	PageWork *work = g_new0(PageWork, 1);

	work->admin = TRUE;
	return dispatch(user_data, request, people_run, people_done, work, page_work_free);
}

/* ── The notices ────────────────────────────────────────────────── */

/*
 * Requests for books that wait: a notice for each, naming the book and who
 * asked, with a link to that request's own page, where it is approved or
 * declined; more than AXIS_ATTENTION_MAX_OF_A_KIND are one with their number.
 * None while the Books module is off: nothing could be approved then.
 */
static gboolean
books_waiting(
	AxisRequests                *self,
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	GError                     **error
){
	g_autoptr(AxisDbResult) result = NULL;
	AxisAttentionItem *item;
	guint n;
	guint i;

	if (!axis_requests_kind_on(self, AXIS_REQUEST_BOOK))
		return TRUE;
	/* (One more than are named: whether there are more; the rest counted.) */
	if (!axis_db_pool_query_bounded(self->pool, "SELECT r.id, r.public_id, t.title, (SELECT string_agg(a.name, ', '"
	        " ORDER BY c.position) FROM meta_book_credit c JOIN meta_book_author a ON a.id = c.author_id"
	        " WHERE c.title_id = t.id AND c.role = 'author'), r.requested_name, " AXIS_REQUESTS_US("r.created_at") ","
	        " count(*) OVER (), max(r.id) OVER (), " AXIS_REQUESTS_US("min(r.created_at) OVER ()")
	        " FROM request r JOIN meta_title t ON t.id = r.title_id WHERE r.decision = 'waiting' AND r.kind = 'book'"
	        " ORDER BY r.created_at, r.id LIMIT 6", reading->deadline_ms, &result, error))
		return FALSE;
	n = axis_db_result_get_n_rows(result);
	if (n > AXIS_ATTENTION_MAX_OF_A_KIND) {
		g_autofree gchar *since = NULL;
		g_autofree gchar *words = NULL;
		gint64 count = 0;
		gint64 newest = 0;
		gint64 oldest_us = 0;

		axis_db_result_get_int64(result, 0, 6, &count);
		axis_db_result_get_int64(result, 0, 7, &newest);
		axis_db_result_get_int64(result, 0, 8, &oldest_us);
		since = axis_attention_duration(MAX(reading->now_us - oldest_us, 0));
		words = g_strdup_printf("%" G_GINT64_FORMAT " requests for books wait for approval, the oldest for %s.", count,
			since);
		item = axis_attention_item_new("requests.waiting_book", "", AXIS_ATTENTION_WAITING, (guint64)count, newest);
		axis_attention_item_say(item, words, NULL, NULL);
		axis_attention_item_link(item, "/requests", "Open Requests");
		item->since_us = oldest_us;
		g_ptr_array_add(items, item);
		return TRUE;
	}
	for (i = 0; i < n; i++) {
		const gchar *title = axis_db_result_get_text(result, i, 2);
		const gchar *authors = axis_db_result_get_text(result, i, 3);
		g_autofree gchar *name = authors != NULL ? g_strdup_printf("%s by %s", title, authors) : g_strdup(title);
		g_autofree gchar *href = g_strdup_printf("/requests/%s", axis_db_result_get_text(result, i, 1));
		g_autofree gchar *subject = NULL;
		g_autofree gchar *since = NULL;
		g_autofree gchar *tail = NULL;
		gint64 id = 0;
		gint64 asked_us = 0;

		axis_db_result_get_int64(result, i, 0, &id);
		axis_db_result_get_int64(result, i, 5, &asked_us);
		subject = axis_requests_int_text(id);
		since = axis_attention_duration(MAX(reading->now_us - asked_us, 0));
		tail = g_strdup_printf(", asked for by %s, waits for approval, for %s.", axis_db_result_get_text(result, i, 4),
			since);
		item = axis_attention_item_new("requests.waiting_book", subject, AXIS_ATTENTION_WAITING, 1, id);
		axis_attention_item_say(item, "The book ", name, tail);
		axis_attention_item_link(item, href, "Open the request");
		item->since_us = asked_us;
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/*
 * Requests that wait for an administrator: one notice with their number and
 * since when the oldest waits, at once (only a person ends it), gone when
 * none waits.  A request approved automatically never waited, so it was
 * never part of it.  One small statement over the partial index of the
 * waiting ones.  (Books have notices of their own: books_waiting().)
 */
static gboolean
waiting_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisRequests *self = user_data;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *since = NULL;
	g_autofree gchar *words = NULL;
	AxisAttentionItem *item;
	gint64 count = 0;
	gint64 oldest_us = 0;
	gint64 newest = 0;

	if (!axis_db_pool_query_bounded(self->pool, "SELECT count(*), " AXIS_REQUESTS_US("min(created_at)")
	        ", coalesce(max(id), 0) FROM request WHERE decision = 'waiting' AND kind <> 'book'", reading->deadline_ms, &result,
	        error) ||
	    !books_waiting(self, reading, items, error))
		return FALSE;
	axis_db_result_get_int64(result, 0, 0, &count);
	axis_db_result_get_int64(result, 0, 1, &oldest_us);
	axis_db_result_get_int64(result, 0, 2, &newest);
	if (count <= 0)
		return TRUE;
	since = axis_attention_duration(MAX(reading->now_us - oldest_us, 0));
	if (count == 1)
		words = g_strdup_printf("1 request waits for approval, for %s.", since);
	else
		words = g_strdup_printf("%" G_GINT64_FORMAT " requests wait for approval, the oldest for %s.", count, since);
	item = axis_attention_item_new("requests.waiting", "", AXIS_ATTENTION_WAITING, (guint64)count, newest);
	axis_attention_item_say(item, words, NULL, NULL);
	axis_attention_item_link(item, "/requests", "Open Requests");
	item->since_us = oldest_us;
	g_ptr_array_add(items, item);
	return TRUE;
}

/* Approved requests whose title could not be added: an administrator tries
 * again on the Requests page. */
static gboolean
not_added_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisRequests *self = user_data;
	g_autoptr(AxisDbResult) result = NULL;
	g_autofree gchar *words = NULL;
	AxisAttentionItem *item;
	gint64 count = 0;
	gint64 newest = 0;

	/* With the engine's reason, or left unplaced by a daemon that stopped
	 * between the decision and the adding (a placing takes seconds). */
	if (!axis_db_pool_query_bounded(self->pool, "SELECT count(*), coalesce(max(id), 0) FROM request"
	        " WHERE decision = 'approved' AND added_at IS NULL"
	        " AND (add_error IS NOT NULL OR decided_at < now() - interval '2 minutes')", reading->deadline_ms, &result,
	        error))
		return FALSE;
	axis_db_result_get_int64(result, 0, 0, &count);
	axis_db_result_get_int64(result, 0, 1, &newest);
	if (count <= 0)
		return TRUE;
	words = count == 1 ? g_strdup("1 approved request could not be added.") :
		g_strdup_printf("%" G_GINT64_FORMAT " approved requests could not be added.", count);
	item = axis_attention_item_new("requests.not_added", "", AXIS_ATTENTION_WAITING, (guint64)count, newest);
	axis_attention_item_say(item, words, NULL, NULL);
	axis_attention_item_link(item, "/requests", "Open Requests");
	g_ptr_array_add(items, item);
	return TRUE;
}

/* "once", "twice", "5 times".  Transfer full. */
static gchar *
times_text(guint n)
{
	if (n == 1)
		return g_strdup("once");
	if (n == 2)
		return g_strdup("twice");
	return g_strdup_printf("%u times", n);
}

/*
 * (Slice P4.)  The portal API reached one of its ceilings over all people in
 * the last 24 hours: the failed logins of an hour, or what the requests of a
 * day count.  One notice for both, under "Worth a look": nothing is broken
 * and nothing waits, but it is what a stranger who guesses passwords, or a
 * portal in the wrong hands, runs into.  It says which and how often, and
 * names no account: who failed to log in is not known, and who was refused a
 * request is not what the notice is about.  Read from memory
 * (axis_requests_portal_limit_count()), so it is gone 24 hours after the last
 * time, or when the daemon restarts.
 */
static gboolean
portal_limit_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisRequests *self = user_data;
	g_autofree gchar *logins_text = NULL;
	g_autofree gchar *day_text = NULL;
	g_autofree gchar *words = NULL;
	AxisAttentionItem *item;
	gint64 logins_last = 0;
	gint64 day_last = 0;
	guint logins = axis_requests_portal_limit_count(self, AXIS_REQUESTS_PORTAL_LIMIT_LOGINS, &logins_last);
	guint day = axis_requests_portal_limit_count(self, AXIS_REQUESTS_PORTAL_LIMIT_DAY, &day_last);

	if (logins == 0 && day == 0)
		return TRUE;
	logins_text = times_text(logins);
	day_text = times_text(day);
	if (logins > 0 && day > 0)
		words = g_strdup_printf("The request portal reached its limit of failed logins in an hour %s and its limit of "
			"requests in a day %s in the last 24 hours.", logins_text, day_text);
	else if (logins > 0)
		words = g_strdup_printf("The request portal reached its limit of failed logins in an hour %s in the last 24 "
			"hours.", logins_text);
	else
		words = g_strdup_printf("The request portal reached its limit of requests in a day %s in the last 24 hours.",
			day_text);
	item = axis_attention_item_new("requests.portal_limit", "", AXIS_ATTENTION_LOOK, (guint64)logins + day,
		MAX(logins_last, day_last) / G_USEC_PER_SEC);
	axis_attention_item_say(item, words, NULL, NULL);
	axis_attention_item_link(item, "/admin/portal", "Open Request portal");
	item->since_us = MAX(logins_last, day_last);
	g_ptr_array_add(items, item);
	return TRUE;
}

/* "movie", "movie and book", "movie, series and book". */
static gchar *
listed(
	const gchar *const *words,
	guint               n
){
	GString *text = g_string_new(NULL);
	guint i;

	for (i = 0; i < n; i++)
		g_string_append_printf(text, "%s%s", i == 0 ? "" : i < n - 1 ? ", " : n > 2 ? ", and " : " and ", words[i]);
	return g_string_free(text, FALSE);
}

/* What is missing of the defaults for requested titles, in a sentence;
 * %NULL when each kind has its own.  Books count while their module is on
 * (@with_books).  Transfer full. */
static gchar *
defaults_missing_words(
	const AxisRequestDefaults *defaults,
	gboolean                   with_books
){
	const gchar *places[AXIS_REQUEST_N_KINDS];
	const gchar *kinds[AXIS_REQUEST_N_KINDS];
	gboolean books = with_books && !defaults->books_ok;
	g_autofree gchar *where = NULL;
	g_autofree gchar *whose = NULL;
	guint n = 0;

	if (!defaults->movies_ok) {
		places[n] = "for requested movies";
		kinds[n++] = "movie";
	}
	if (!defaults->series_ok) {
		places[n] = "for requested series";
		kinds[n++] = "series";
	}
	if (books) {
		places[n] = "for requested books";
		kinds[n++] = "book";
	}
	if (n == 0)
		return NULL;
	where = listed(places, n);
	/* Every kind there is: "every request". */
	if (n < (with_books ? 3u : 2u)) {
		g_autofree gchar *names = listed(kinds, n);

		whose = g_strdup_printf("%s request", names);
	}
	return g_strdup_printf("The default library folder or %s is missing %s, so every %s waits for you, also from a person "
		"whose requests are approved automatically.", !books ? "quality profile" : n == 1 ? "format profile" : "profile",
		where, whose != NULL ? whose : "request");
}

/*
 * Automatic approval is on for @who (of movie requests when @movies, of
 * series requests when @series, of book requests when @books), and a default
 * that it needs is missing: the warning, naming each one as the Defaults card
 * does; %NULL when nothing it needs is missing.
 */
static gchar *
auto_missing_words(
	const AxisRequestDefaults *defaults,
	gboolean                   movies,
	gboolean                   series,
	gboolean                   books,
	const gchar               *who
){
	const gchar *missing[2 * AXIS_REQUEST_N_KINDS];
	const gchar *kinds[AXIS_REQUEST_N_KINDS];
	g_autofree gchar *list = NULL;
	g_autofree gchar *whose = NULL;
	guint n_kinds = 0;
	guint n = 0;

	if (movies && !defaults->movies_ok) {
		kinds[n_kinds++] = "movie";
		if (!defaults->movies_root_ok)
			missing[n++] = "the library folder for requested movies";
		if (!defaults->movies_profile_ok)
			missing[n++] = "the quality profile for requested movies";
	}
	if (series && !defaults->series_ok) {
		kinds[n_kinds++] = "series";
		if (!defaults->series_root_ok)
			missing[n++] = "the library folder for requested series";
		if (!defaults->series_profile_ok)
			missing[n++] = "the quality profile for requested series";
	}
	if (books && !defaults->books_ok) {
		kinds[n_kinds++] = "book";
		if (!defaults->books_root_ok)
			missing[n++] = "the library folder for requested books";
		if (!defaults->books_profile_ok)
			missing[n++] = "the format profile for requested books";
	}
	if (n == 0)
		return NULL;
	list = listed(missing, n);
	whose = listed(kinds, n_kinds);
	return g_strdup_printf("Automatic approval is on for %s, but %s %s missing, so their %s requests wait for you.", who,
		list, n == 1 ? "is" : "are", whose);
}

/* The warning above under @parent, with the way to the defaults. */
static void
add_auto_missing(
	HtmxNode                  *parent,
	const AxisRequestDefaults *defaults,
	gboolean                   movies,
	gboolean                   series,
	gboolean                   books,
	const gchar               *who
){
	g_autofree gchar *words = auto_missing_words(defaults, movies, series, books, who);
	HtmxA *set;

	if (words == NULL)
		return;
	ADD(parent, axis_web_auth_notice(TRUE, words));
	set = htmx_a_new_with_href("/requests#defaults");
	htmx_node_set_text_content(HTMX_NODE(set), "Set the defaults");
	ADD(parent, set);
}

/*
 * For the Users page (AxisAuthUsersWarningFunc), on a worker: automatic
 * approval is on for someone who can ask (an account that is not an
 * administrator's and not disabled) and a default it needs is missing.
 */
static gboolean
users_warning(
	gchar    **words,
	gchar    **href,
	gchar    **label,
	gpointer   user_data
){
	AxisRequests *self = user_data;
	AxisRequestDefaults defaults = { 0 };
	g_autoptr(AxisDbResult) result = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *who = NULL;
	const gchar *params[3];
	gint64 people = 0;
	gboolean movies = FALSE;
	gboolean series = FALSE;
	gboolean books = FALSE;
	gboolean books_lack;

	if (!axis_requests_get_defaults(self, &defaults, &error)) {
		g_message("requests: the defaults for requested titles could not be read for the Users page: %s",
			error->message);
		return FALSE;
	}
	books_lack = axis_requests_kind_on(self, AXIS_REQUEST_BOOK) && !defaults.books_ok;
	if (defaults.movies_ok && defaults.series_ok && !books_lack)
		return FALSE;
	params[0] = defaults.movies_ok ? "false" : "true";
	params[1] = defaults.series_ok ? "false" : "true";
	params[2] = books_lack ? "true" : "false";
	if (!axis_db_pool_exec(self->pool, "SELECT count(*), coalesce(bool_or(m), false), coalesce(bool_or(s), false),"
	        " coalesce(bool_or(b), false) FROM (SELECT request_auto_movies AND $1::boolean AS m,"
	        " request_auto_series AND $2::boolean AS s, request_auto_books AND $3::boolean AS b FROM app_user"
	        " WHERE role <> 'admin' AND NOT disabled) p WHERE m OR s OR b", 3, params, &result, &error)) {
		g_message("requests: who has automatic approval could not be read for the Users page: %s", error->message);
		return FALSE;
	}
	axis_db_result_get_int64(result, 0, 0, &people);
	axis_db_result_get_boolean(result, 0, 1, &movies);
	axis_db_result_get_boolean(result, 0, 2, &series);
	axis_db_result_get_boolean(result, 0, 3, &books);
	if (people <= 0)
		return FALSE;
	who = people == 1 ? g_strdup("1 person") : g_strdup_printf("%" G_GINT64_FORMAT " people", people);
	*words = auto_missing_words(&defaults, movies, series, books, who);
	if (*words == NULL)
		return FALSE;
	*href = g_strdup("/requests#defaults");
	*label = g_strdup("Set the defaults");
	return TRUE;
}

/*
 * Someone can ask (an account that is not an administrator's and not
 * disabled), and the defaults that place a requested title are missing for a
 * kind: every request of that kind waits, whatever the person's switches
 * say.  Said under "Worth a look" with the link to the defaults, from the
 * moment the first such account is made.
 */
static gboolean
no_defaults_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisRequests *self = user_data;
	g_autoptr(AxisDbResult) result = NULL;
	AxisRequestDefaults defaults = { 0 };
	AxisAttentionItem *item;
	g_autofree gchar *words = NULL;
	gint64 askers = 0;

	if (!axis_db_pool_query_bounded(self->pool, "SELECT count(*) FROM app_user WHERE role <> 'admin' AND NOT disabled",
	        reading->deadline_ms, &result, error))
		return FALSE;
	axis_db_result_get_int64(result, 0, 0, &askers);
	if (askers <= 0)
		return TRUE;
	if (!axis_requests_get_defaults(self, &defaults, error))
		return FALSE;
	words = defaults_missing_words(&defaults, axis_requests_kind_on(self, AXIS_REQUEST_BOOK));
	if (words == NULL)
		return TRUE;
	item = axis_attention_item_new("requests.no_defaults", "", AXIS_ATTENTION_LOOK, 1, 0);
	axis_attention_item_say(item, words, NULL, NULL);
	axis_attention_item_link(item, "/requests#defaults", "Set the defaults");
	g_ptr_array_add(items, item);
	return TRUE;
}

/*
 * (Slice P4, after its review.)  An address is both one of the portal's
 * (server.portal_peers) and a trusted proxy's.  A login to Axis that arrives
 * from such an address is refused, whoever it is forwarded for: an
 * administrator who set both lists to one address has locked the door they
 * use.  Said
 * under "Worth a look" with what to change, for as long as it holds.  Read
 * from memory; a proxy listed by name counts once its name has resolved.
 */
static gboolean
portal_overlap_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	AxisRequests *self = user_data;
	g_autofree gchar *peer = NULL;
	g_autofree gchar *proxy = NULL;
	g_autofree gchar *words = NULL;
	AxisAttentionItem *item;

	if (self->auth == NULL || !axis_web_auth_portal_peers_overlap(self->auth, &peer, &proxy))
		return TRUE;
	words = g_strdup_printf("The request portal and a trusted reverse proxy share an address: %s is among the portal's "
		"addresses (portal_peers) and %s among the trusted proxies. A login to Axis that arrives from an address in "
		"both is refused, whoever it is forwarded for. List only the proxy's own addresses in trusted_proxies and only "
		"the portal's own in portal_peers, and restart Axis.", peer, proxy);
	item = axis_attention_item_new("requests.portal_peers_overlap", "", AXIS_ATTENTION_LOOK, 1, 0);
	axis_attention_item_say(item, words, NULL, NULL);
	axis_attention_item_link(item, "/admin/portal", "Open Request portal");
	g_ptr_array_add(items, item);
	return TRUE;
}

/* ── An account that goes ───────────────────────────────────────── */

static void
account_gone(
	gint64   user_id,
	gpointer user_data
){
	AxisRequests *self = user_data;
	g_autoptr(GError) error = NULL;

	if (!axis_requests_account_gone(self, user_id, &error))
		g_message("requests: the waiting requests of an account that went could not be withdrawn: %s",
			error->message);
}

/* ── The routes ─────────────────────────────────────────────────── */

void
axis_web_requests_register(
	AxisRequests *self,
	AxisWeb      *web
){
	AxisWebAuth *auth = axis_web_get_auth(web);

	/* A kind whose module is switched off cannot be asked for. */
	axis_requests_set_registry(self, axis_web_get_registry(web));
	if (auth != NULL) {
		axis_web_auth_set_account_gone(auth, account_gone, self);
		axis_web_auth_set_users_warning(auth, users_warning, self);
	}
	axis_web_add_title_actions(web, actions_collect, actions_render, figures_free, self);
	axis_web_add_attention_source(web, "the requests", waiting_source, self);
	axis_web_add_attention_source(web, "the approved requests", not_added_source, self);
	axis_web_add_attention_source(web, "the defaults for requested titles", no_defaults_source, self);
	axis_web_add_attention_source(web, "the request portal's limits", portal_limit_source, self);
	axis_web_add_attention_source(web, "the request portal's addresses", portal_overlap_source, self);

	axis_web_route_full(web, HTMX_METHOD_GET, "/requests", AXIS_WEB_ROUTE_DEFAULT, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests", AXIS_WEB_ROUTE_DEFAULT, handle_ask, self);
	/* Before the routes with a request's identifier in that place: the first
	 * route that matches answers. */
	axis_web_route_full(web, HTMX_METHOD_GET, "/requests/people", AXIS_WEB_ROUTE_ADMIN, handle_people, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/people/new-accounts", AXIS_WEB_ROUTE_ADMIN,
		handle_new_accounts, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/people/:id", AXIS_WEB_ROUTE_ADMIN, handle_person, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/defaults", AXIS_WEB_ROUTE_ADMIN, handle_defaults, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/titles/:id/close", AXIS_WEB_ROUTE_ADMIN, handle_close, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/titles/:id/open", AXIS_WEB_ROUTE_ADMIN, handle_open, self);
	axis_web_route_full(web, HTMX_METHOD_GET, "/requests/:id", AXIS_WEB_ROUTE_DEFAULT, handle_one, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/:id/withdraw", AXIS_WEB_ROUTE_DEFAULT, handle_withdraw, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/:id/unfollow", AXIS_WEB_ROUTE_DEFAULT, handle_unfollow, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/:id/approve", AXIS_WEB_ROUTE_ADMIN, handle_approve, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/:id/decline", AXIS_WEB_ROUTE_ADMIN, handle_decline, self);
	axis_web_route_full(web, HTMX_METHOD_POST, "/requests/:id/retry", AXIS_WEB_ROUTE_ADMIN, handle_retry, self);
	/* The request portal's tokens and listener (System). */
	axis_web_portal_register(self, web);
}
