/*
 * axis-web-api-access.c - the page "API access": the API's tokens and its
 * listener
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "web/axis-web-api-access.h"

#include <string.h>

#include "web/axis-password.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-place.h"
#include "web/axis-web-private.h"

#define PAGE_PATH    AXIS_WEB_API_ACCESS_PATH
#define PAGE_TITLE   "API access"
#define MAX_PENDING  8

struct _AxisWebApiAccess
{
	AxisDbPool    *pool;
	AxisApiTokens *tokens;
	gchar         *host;
	guint16        port;
	guint          pending;
	gboolean       stopping;
};

typedef enum
{
	WORK_PAGE,
	WORK_CREATE,
	WORK_REVOKE,
	WORK_REVOKE_MINE
} WorkKind;

typedef struct
{
	AxisWebApiAccess *owner;
	WorkKind          kind;
	HtmxRequest      *request;
	HtmxResponse     *deferred;
	gchar            *by;
	gint64            by_id;
	gint64            id;
	gchar            *name;
	AxisApiScope      scope;
	guint             days;
	gchar            *done;
	/* Out. */
	GPtrArray        *rows;	/* AxisApiTokenRow */
	GHashTable       *uses;	/* gint64* token -> GPtrArray of AxisApiTokenUse */
	gchar            *token;	/* secret: shown once */
	gboolean          changed;
	guint             count;
	GError           *error;
} Work;

static void
work_free(Work *work)
{
	g_object_unref(work->request);
	g_object_unref(work->deferred);
	g_free(work->by);
	g_free(work->name);
	g_free(work->done);
	g_clear_pointer(&work->rows, g_ptr_array_unref);
	g_clear_pointer(&work->uses, g_hash_table_unref);
	axis_secret_free(work->token);
	g_clear_error(&work->error);
	g_free(work);
}

static void
load(Work *work)
{
	guint i;

	work->rows = axis_api_tokens_list(work->owner->pool, &work->error);
	if (work->rows == NULL)
		return;
	work->uses = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
	for (i = 0; i < work->rows->len; i++) {
		const AxisApiTokenRow *row = g_ptr_array_index(work->rows, i);
		GPtrArray *uses;
		gint64 *key;

		if (row->revoked_s != 0)
			continue;
		uses = axis_api_tokens_uses(work->owner->pool, row->id, &work->error);
		if (uses == NULL)
			return;
		key = g_new(gint64, 1);
		*key = row->id;
		g_hash_table_insert(work->uses, key, uses);
	}
}

static void
work_thread(
	GTask        *task,
	gpointer      source,
	gpointer      task_data,
	GCancellable *cancellable
){
	Work *work = task_data;
	AxisWebApiAccess *self = work->owner;

	switch (work->kind) {
	case WORK_CREATE:
		axis_api_tokens_create(self->tokens, self->pool, work->by_id, work->by, work->name, work->scope, work->days,
			&work->token, &work->id, &work->error);
		break;
	case WORK_REVOKE:
		axis_api_tokens_revoke_stored(self->tokens, self->pool, work->id, work->by, AXIS_API_REVOKED_BY_HAND,
			&work->changed, &work->error);
		break;
	case WORK_REVOKE_MINE:
		axis_api_tokens_revoke_all_of(self->tokens, self->pool, work->by_id, work->by, &work->count, &work->error);
		break;
	default:
		load(work);
		break;
	}
	g_task_return_boolean(task, TRUE);
}

/* ── The page ───────────────────────────────────────────────────── */

static HtmxNode *
card(
	const gchar *heading,
	const gchar *id
){
	HtmxSection *section = htmx_section_new();
	HtmxHeading *title = htmx_h2_new();

	htmx_element_add_class(HTMX_ELEMENT(section), "card");
	htmx_element_set_id(HTMX_ELEMENT(section), id);
	htmx_node_set_text_content(HTMX_NODE(title), heading);
	axis_web_auth_add(section, title);
	return HTMX_NODE(section);
}

static HtmxNode *
paragraph(const gchar *text)
{
	HtmxP *p = htmx_p_new();

	htmx_node_set_text_content(HTMX_NODE(p), text);
	return HTMX_NODE(p);
}

static gchar *
time_text(gint64 unix_s)
{
	return unix_s > 0 ? axis_web_format_time(unix_s * G_USEC_PER_SEC, "-") : NULL;
}

static const gchar *
reason_text(const gchar *reason)
{
	if (g_strcmp0(reason, "maker-disabled") == 0)
		return "its maker's account was disabled";
	if (g_strcmp0(reason, "maker-demoted") == 0)
		return "its maker is no longer an administrator";
	if (g_strcmp0(reason, "maker-deleted") == 0)
		return "its maker's account was deleted";
	if (g_strcmp0(reason, "seen-in-address") == 0)
		return "it was seen in a request's address, where anyone who reads a log could have copied it";
	return "by hand";
}

static const gchar *
done_message(
	const gchar *key,
	gboolean    *is_error
){
	*is_error = FALSE;
	if (g_strcmp0(key, "revoked") == 0)
		return "The token has been revoked. A request that presents it is refused from now on.";
	if (g_strcmp0(key, "already-revoked") == 0)
		return "The token was revoked already.";
	if (g_strcmp0(key, "revoked-mine") == 0)
		return "Every token you made has been revoked.";
	*is_error = TRUE;
	if (g_strcmp0(key, "full") == 0)
		return "16 tokens are active already, which is the most there can be. Revoke one first.";
	if (g_strcmp0(key, "name") == 0)
		return "A token's name is 1 to 32 characters of a-z, 0-9 and -, and starts with a letter.";
	if (g_strcmp0(key, "name-taken") == 0)
		return "An active token has that name already. Choose another name.";
	if (g_strcmp0(key, "form") == 0)
		return "The form was not complete. Choose a scope and an expiry.";
	if (g_strcmp0(key, "no-token") == 0)
		return "There is no such token.";
	return NULL;
}

static HtmxNode *
field(
	const gchar *label_text,
	HtmxNode    *control,
	const gchar *id,
	const gchar *help
){
	HtmxDiv *div = htmx_div_new();
	HtmxLabel *label = htmx_label_new_for(id);

	htmx_element_add_class(HTMX_ELEMENT(div), "field");
	htmx_node_set_text_content(HTMX_NODE(label), label_text);
	axis_web_auth_add(div, label);
	axis_web_auth_add(div, control);
	if (help != NULL) {
		HtmxP *p = htmx_p_new();

		htmx_element_add_class(HTMX_ELEMENT(p), "help");
		htmx_node_set_text_content(HTMX_NODE(p), help);
		axis_web_auth_add(div, p);
	}
	return HTMX_NODE(div);
}

static HtmxNode *
select_of(
	const gchar        *name,
	const gchar *const *values,
	const gchar *const *labels,
	const gchar        *chosen
){
	HtmxSelect *select = htmx_select_new_with_name(name);
	guint i;

	htmx_element_set_id(HTMX_ELEMENT(select), name);
	for (i = 0; values[i] != NULL; i++) {
		HtmxOption *option = htmx_option_new_with_value(values[i], labels[i]);

		htmx_option_set_selected(option, g_strcmp0(chosen, values[i]) == 0);
		axis_web_auth_add(select, option);
	}
	return HTMX_NODE(select);
}

/* A scope's words in the list of tokens. */
static const gchar *
scope_label(AxisApiScope scope)
{
	switch (scope) {
	case AXIS_API_SCOPE_ADD:
		return "Read and add titles";
	case AXIS_API_SCOPE_REPLACE:
		return "Read, act and replace originals";
	case AXIS_API_SCOPE_ACT:
		return "Read and act";
	case AXIS_API_SCOPE_READ:
	default:
		return "Read";
	}
}

static HtmxNode *
make_form(HtmxRequest *request)
{
	static const gchar *const scope_values[] = { "read", "add", "act", "replace", NULL };
	static const gchar *const scope_labels[] = { "Read", "Read and add titles", "Read and act",
		"Read, act and replace originals", NULL };
	static const gchar *const days_values[] = { "30", "90", "365", "0", NULL };
	static const gchar *const days_labels[] = { "30 days", "90 days", "One year", "Never", NULL };
	HtmxNode *form = axis_web_auth_post_form(request, PAGE_PATH "/tokens");
	HtmxInput *name = htmx_input_new(HTMX_INPUT_TEXT);

	htmx_element_add_class(HTMX_ELEMENT(form), "form-wide");
	htmx_input_set_name(name, "name");
	htmx_element_set_id(HTMX_ELEMENT(name), "name");
	htmx_element_set_attribute(HTMX_ELEMENT(name), "maxlength", "32");
	htmx_element_set_attribute(HTMX_ELEMENT(name), "autocomplete", "off");
	htmx_element_set_attribute(HTMX_ELEMENT(name), "pattern", "[a-z][a-z0-9-]{0,31}");
	htmx_element_set_attribute(HTMX_ELEMENT(name), "required", "required");
	axis_web_auth_add(form, field("Name", HTMX_NODE(name), "name", "1 to 32 characters of a-z, 0-9 and -, starting "
		"with a letter, such as home-agent. Histories and the log show it."));
	axis_web_auth_add(form, field("Scope", select_of("scope", scope_values, scope_labels, "read"), "scope",
		"Read: the token may look only. Read and add titles: it may also add movies, series, books and albums, which "
		"Axis then searches for and downloads, up to the limits under Settings, API, and it may change nothing else; "
		"choose it for a request service such as Jellyseerr, or an app that asks for titles. Read and act: it may also change things, as you could on the pages "
		"its operations name, but never add titles or replace originals. Read, act and replace originals: it may also prove a "
		"conversion profile, accept a folder's unknown playback verdict and start a conversion run that replaces "
		"originals, which deletes each original once its conversion passes its checks. Choose it only for a "
		"token that must do that."));
	axis_web_auth_add(form, field("Ends after", select_of("days", days_values, days_labels, "90"), "days",
		"A token that ends cannot be forgotten in a script for years."));
	axis_web_auth_add(form, axis_web_auth_button("Make a token", "button-primary"));
	return form;
}

static HtmxResponse *
page_response(Work *work)
{
	AxisWebApiAccess *self = work->owner;
	HtmxRequest *request = work->request;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(HtmxHeading) title = htmx_h1_new();
	static const AxisWebColumn columns[] = {
		{ "Name", AXIS_WEB_COL_TEXT },
		{ "Maker", AXIS_WEB_COL_TEXT },
		{ "Scope", AXIS_WEB_COL_TEXT },
		{ "Made", AXIS_WEB_COL_DATE },
		{ "Ends", AXIS_WEB_COL_DATE },
		{ "Last used", AXIS_WEB_COL_DATE },
		{ "Acting calls, 24 h", AXIS_WEB_COL_TEXT },
		{ "State", AXIS_WEB_COL_STATE },
		{ "", AXIS_WEB_COL_ACTIONS },
		{ NULL, 0 }
	};
	HtmxNode *listener = card("The API's listener", "api-listener");
	HtmxNode *tokens = card("Tokens", "api-tokens");
	HtmxNode *make = card("Make a token", "api-make");
	HtmxNode *table = axis_web_table_new("api-tokens", columns);
	HtmxTbody *body = htmx_tbody_new();
	const gchar *message;
	gboolean is_error = FALSE;
	gboolean mine = FALSE;
	guint active = 0;
	guint i;

	htmx_node_set_text_content(HTMX_NODE(title), PAGE_TITLE);
	htmx_node_add_child(HTMX_NODE(content), HTMX_NODE(title));
	axis_web_auth_add(content, axis_web_page_intro("An agent or a script can drive Axis through its API, with a token "
		"made here. A token acts as the administrator who made it, limited by its scope, and it is shown once. "
		"The operations, their parameters and their answers are in the API reference (docs/api/ in Axis's "
		"source, or GET /api/v1/openapi.json with a token)."));
	message = done_message(work->done, &is_error);
	if (message != NULL)
		axis_web_auth_add(content, axis_web_auth_notice(is_error, message));

	if (self->port != 0) {
		g_autofree gchar *text = g_strdup_printf("On: the API is answered on %s, port %u, and only there. That port "
			"answers nothing else: no page and no login form.", self->host, self->port);

		axis_web_auth_add(listener, paragraph(text));
	} else {
		axis_web_auth_add(listener, paragraph("Off: Axis answers no API. To switch it on, set api_listen_port in the "
			"[server] section of the configuration file, or AXIS_API_LISTEN_PORT in the environment, to a port of its "
			"own, and restart Axis. Tokens can be made while it is off."));
	}
	axis_web_auth_add(listener, paragraph("Reach the API from your home network or through a VPN only. It has not had "
		"the independent security review that would make it fit to be reached from the internet."));
	axis_web_auth_add(content, listener);

	for (i = 0; work->rows != NULL && i < work->rows->len; i++) {
		const AxisApiTokenRow *row = g_ptr_array_index(work->rows, i);
		HtmxTr *tr = htmx_tr_new();
		HtmxTd *action = htmx_td_new();
		g_autofree gchar *made = time_text(row->created_s);
		g_autofree gchar *ends = row->expires_s != 0 ? time_text(row->expires_s) : g_strdup("Never");
		g_autofree gchar *used = row->last_used_s != 0 ? time_text(row->last_used_s) : g_strdup("Never");
		g_autofree gchar *used_from = row->last_used_s != 0 && row->last_address != NULL ?
			g_strdup_printf("%s, from %s", used, row->last_address) : g_strdup(used);
		g_autofree gchar *revoked = row->revoked_s != 0 ? time_text(row->revoked_s) : NULL;
		g_autofree gchar *state = row->revoked_s != 0 ?
			g_strdup_printf("Revoked %s by %s: %s", revoked, row->revoked_by != NULL ? row->revoked_by : "-",
				reason_text(row->revoked_reason)) :
			(row->expires_s != 0 && row->expires_s <= g_get_real_time() / G_USEC_PER_SEC ? g_strdup("Ended") :
				g_strdup("Active"));
		g_autofree gchar *calls = g_strdup_printf("%" G_GINT64_FORMAT, row->calls_today);
		g_autofree gchar *maker = row->maker_id != 0 ? g_strdup(row->maker_name) :
			g_strdup_printf("%s (account deleted)", row->maker_name);

		axis_web_auth_add(tr, htmx_td_new_with_text(row->name));
		axis_web_auth_add(tr, htmx_td_new_with_text(maker));
		axis_web_auth_add(tr, htmx_td_new_with_text(scope_label(row->scope)));
		axis_web_auth_add(tr, htmx_td_new_with_text(made != NULL ? made : "-"));
		axis_web_auth_add(tr, htmx_td_new_with_text(ends != NULL ? ends : "-"));
		axis_web_auth_add(tr, htmx_td_new_with_text(used_from));
		axis_web_auth_add(tr, htmx_td_new_with_text(calls));
		axis_web_auth_add(tr, htmx_td_new_with_text(state));
		if (row->revoked_s == 0) {
			g_autofree gchar *path = g_strdup_printf(PAGE_PATH "/tokens/%" G_GINT64_FORMAT "/revoke", row->id);
			HtmxNode *form = axis_web_auth_post_form(request, path);

			htmx_element_add_class(HTMX_ELEMENT(form), "inline-form");
			axis_web_auth_add(form, axis_web_auth_button("Revoke", "button-danger"));
			axis_web_auth_add(action, form);
			active++;
			mine = mine || row->maker_id == axis_web_request_get_user_id(request);
		}
		axis_web_auth_add(tr, action);
		axis_web_auth_add(body, tr);
	}
	axis_web_auth_add(table, body);
	axis_web_auth_add(tokens, paragraph("A token is shown once, when it is made, and only a hash of it is kept. A "
		"token is revoked by itself when its maker's account is disabled, deleted, or no longer an administrator's, "
		"and when it is seen in a request's address."));
	if (work->rows != NULL && work->rows->len > 0)
		axis_web_auth_add(tokens, table);
	else
		g_object_unref(table);

	/* What each active token did lately. */
	for (i = 0; work->rows != NULL && i < work->rows->len; i++) {
		const AxisApiTokenRow *row = g_ptr_array_index(work->rows, i);
		GPtrArray *uses = work->uses != NULL ? g_hash_table_lookup(work->uses, &row->id) : NULL;
		HtmxDetails *details;
		HtmxSummary *summary;
		HtmxUl *list;
		g_autofree gchar *heading = NULL;
		guint j;

		if (uses == NULL || uses->len == 0)
			continue;
		details = htmx_details_new();
		summary = htmx_summary_new();
		list = htmx_ul_new();
		heading = g_strdup_printf("The last acting calls of %s (%u)", row->name, uses->len);
		htmx_node_set_text_content(HTMX_NODE(summary), heading);
		axis_web_auth_add(details, summary);
		for (j = 0; j < uses->len; j++) {
			const AxisApiTokenUse *use = g_ptr_array_index(uses, j);
			g_autofree gchar *when = time_text(use->started_s);
			g_autofree gchar *line = g_strdup_printf("%s: %s%s%s, %s", when != NULL ? when : "-", use->operation,
				use->target != NULL ? " on " : "", use->target != NULL ? use->target : "",
				use->outcome != NULL ? use->outcome : "running");
			HtmxLi *li = htmx_li_new();

			htmx_node_set_text_content(HTMX_NODE(li), line);
			axis_web_auth_add(list, li);
		}
		axis_web_auth_add(details, list);
		axis_web_auth_add(tokens, details);
	}
	if (mine) {
		HtmxNode *form = axis_web_auth_post_form(request, PAGE_PATH "/tokens/revoke-mine");

		axis_web_auth_add(form, axis_web_auth_button("Revoke all of mine", "button-danger"));
		axis_web_auth_add(tokens, form);
	}
	axis_web_auth_add(content, tokens);

	if (active >= AXIS_API_TOKENS_MAX_ACTIVE)
		axis_web_auth_add(make, paragraph("16 tokens are active, which is the most there can be. Revoke one to make "
			"another."));
	else
		axis_web_auth_add(make, make_form(request));
	axis_web_auth_add(content, make);
	return axis_web_page_respond(request, PAGE_TITLE, HTMX_NODE(content));
}

/* The page that answers the making of a token: the only time it is shown. */
static HtmxResponse *
created_response(Work *work)
{
	AxisWebApiAccess *self = work->owner;
	g_autoptr(HtmxDiv) content = htmx_div_new();
	g_autoptr(HtmxHeading) title = htmx_h1_new();
	HtmxNode *shown = card("The new token", "api-token");
	HtmxPre *pre = htmx_pre_new();
	HtmxCode *code = htmx_code_new_with_text(work->token);
	HtmxPre *curl_pre = htmx_pre_new();
	g_autofree gchar *curl = g_strdup_printf("curl -sS -H \"Authorization: Bearer %s\" http://%s:%u/api/v1/token",
		work->token, self->port != 0 ? self->host : "AXIS-HOST", self->port != 0 ? self->port : 7802);
	HtmxCode *curl_code = htmx_code_new_with_text(curl);
	HtmxA *back = htmx_a_new_with_href(PAGE_PATH);

	htmx_node_set_text_content(HTMX_NODE(title), PAGE_TITLE);
	htmx_node_add_child(HTMX_NODE(content), HTMX_NODE(title));
	axis_web_auth_add(content, axis_web_auth_notice(FALSE, "The token has been made."));
	axis_web_auth_add(shown, paragraph("This is the only time this token is shown. Copy it now: only a hash of it is "
		"kept, so it cannot be shown again. If it is lost, revoke it and make another."));
	htmx_element_add_class(HTMX_ELEMENT(pre), "worker-token");
	axis_web_auth_add(pre, code);
	axis_web_auth_add(shown, pre);
	axis_web_auth_add(shown, paragraph("Check it: this asks the API which token it is, and changes nothing."));
	htmx_element_add_class(HTMX_ELEMENT(curl_pre), "worker-token");
	axis_web_auth_add(curl_pre, curl_code);
	axis_web_auth_add(shown, curl_pre);
	axis_web_auth_add(shown, paragraph("Give the token to the agent or the script as a file only its user can read, or "
		"as a secret. Always send it in the Authorization header: a token seen in an address is revoked."));
	axis_web_auth_add(content, shown);
	htmx_node_set_text_content(HTMX_NODE(back), "Back to API access");
	axis_web_auth_add(content, back);
	return axis_web_page_respond(work->request, PAGE_TITLE, HTMX_NODE(content));
}

static void
work_finished(
	GObject      *source,
	GAsyncResult *result,
	gpointer      user_data
){
	Work *work = user_data;
	HtmxRequest *request = work->request;
	HtmxResponse *response;

	work->owner->pending--;
	if (work->kind == WORK_CREATE && g_error_matches(work->error, AXIS_API_TOKENS_ERROR, AXIS_API_TOKENS_ERROR_FULL)) {
		response = axis_web_place_redirect(request, PAGE_PATH, "full", "api-make");
	} else if (work->kind == WORK_CREATE && g_error_matches(work->error, AXIS_API_TOKENS_ERROR,
	               AXIS_API_TOKENS_ERROR_NAME)) {
		response = axis_web_place_redirect(request, PAGE_PATH, "name", "api-make");
	} else if (work->kind == WORK_CREATE && g_error_matches(work->error, AXIS_API_TOKENS_ERROR,
	               AXIS_API_TOKENS_ERROR_NAME_TAKEN)) {
		response = axis_web_place_redirect(request, PAGE_PATH, "name-taken", "api-make");
	} else if (work->kind == WORK_REVOKE && g_error_matches(work->error, AXIS_API_TOKENS_ERROR,
	               AXIS_API_TOKENS_ERROR_NOT_FOUND)) {
		response = axis_web_place_redirect(request, PAGE_PATH, "no-token", "api-tokens");
	} else if (work->error != NULL) {
		response = axis_web_internal_error(request, work->error);
	} else if (work->kind == WORK_CREATE) {
		/* Never the token: that it was made, its name, scope and maker. */
		axis_web_auth_audit("API token %" G_GINT64_FORMAT " (%s, %s, %s) created by %s", work->id, work->name,
			axis_api_scope_name(work->scope), work->days != 0 ? "ends" : "never ends", work->by);
		response = created_response(work);
	} else if (work->kind == WORK_REVOKE) {
		axis_web_auth_audit("API token %" G_GINT64_FORMAT " revoked by %s: %s", work->id, work->by,
			work->changed ? "yes" : "already");
		response = axis_web_place_redirect(request, PAGE_PATH, work->changed ? "revoked" : "already-revoked",
			"api-tokens");
	} else if (work->kind == WORK_REVOKE_MINE) {
		axis_web_auth_audit("every API token of %s revoked by %s: %u", work->by, work->by, work->count);
		response = axis_web_place_redirect(request, PAGE_PATH, "revoked-mine", "api-tokens");
	} else {
		response = page_response(work);
	}
	htmx_response_complete(work->deferred, response);
	g_object_unref(response);
	work_free(work);
}

static HtmxResponse *
dispatch(
	AxisWebApiAccess *self,
	HtmxRequest      *request,
	Work             *work
){
	HtmxResponse *returned;
	GTask *task;

	if (self->stopping || self->pending >= MAX_PENDING) {
		HtmxResponse *busy = axis_web_error_respond(request, 503, "Busy",
			"The server is busy. Try again in a few seconds.");

		g_free(work->name);
		g_free(work);
		htmx_response_add_header(busy, "Retry-After", "5");
		return busy;
	}
	work->owner = self;
	work->request = g_object_ref(request);
	work->deferred = htmx_response_new_deferred();
	work->by = g_strdup(axis_web_request_get_username(request));
	work->by_id = axis_web_request_get_user_id(request);
	work->done = g_strdup(htmx_request_get_query_param(request, "done"));
	returned = g_object_ref(work->deferred);
	self->pending++;
	task = g_task_new(NULL, NULL, work_finished, work);
	g_task_set_task_data(task, work, NULL);
	g_task_run_in_thread(task, work_thread);
	g_object_unref(task);
	return returned;
}

static HtmxResponse *
handle_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	Work *work = g_new0(Work, 1);

	work->kind = WORK_PAGE;
	return dispatch(user_data, request, work);
}

static HtmxResponse *
handle_create(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	const gchar *name = htmx_request_get_form_value(request, "name");
	const gchar *scope = htmx_request_get_form_value(request, "scope");
	const gchar *days = htmx_request_get_form_value(request, "days");
	Work *work;

	/* The name is judged by the store too; here only what the form sends. */
	if (!axis_api_token_name_valid(name))
		return axis_web_place_redirect(request, PAGE_PATH, "name", "api-make");
	if ((g_strcmp0(scope, "read") != 0 && g_strcmp0(scope, "add") != 0 && g_strcmp0(scope, "act") != 0 && g_strcmp0(scope, "replace") != 0) ||
	    (g_strcmp0(days, "30") != 0 && g_strcmp0(days, "90") != 0 && g_strcmp0(days, "365") != 0 &&
	     g_strcmp0(days, "0") != 0))
		return axis_web_place_redirect(request, PAGE_PATH, "form", "api-make");
	work = g_new0(Work, 1);
	work->kind = WORK_CREATE;
	work->name = g_strdup(name);
	work->scope = strcmp(scope, "replace") == 0 ? AXIS_API_SCOPE_REPLACE : strcmp(scope, "act") == 0 ?
		AXIS_API_SCOPE_ACT : strcmp(scope, "add") == 0 ? AXIS_API_SCOPE_ADD : AXIS_API_SCOPE_READ;
	work->days = (guint)g_ascii_strtoull(days, NULL, 10);
	return dispatch(user_data, request, work);
}

static HtmxResponse *
handle_revoke(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	const gchar *text = params != NULL ? g_hash_table_lookup(params, "id") : NULL;
	guint64 id = 0;
	Work *work;

	if (text == NULL || strlen(text) > 15 || !g_ascii_string_to_unsigned(text, 10, 1, G_MAXINT64, &id, NULL))
		return axis_web_place_redirect(request, PAGE_PATH, "no-token", "api-tokens");
	work = g_new0(Work, 1);
	work->kind = WORK_REVOKE;
	work->id = (gint64)id;
	return dispatch(user_data, request, work);
}

static HtmxResponse *
handle_revoke_mine(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	Work *work = g_new0(Work, 1);

	work->kind = WORK_REVOKE_MINE;
	return dispatch(user_data, request, work);
}

AxisWebApiAccess *
axis_web_api_access_register(
	AxisWeb        *web,
	AxisDbPool     *pool,
	AxisApiTokens  *tokens,
	const gchar    *host,
	guint16         port
){
	AxisWebApiAccess *self;

	g_return_val_if_fail(web != NULL && pool != NULL && tokens != NULL, NULL);

	self = g_new0(AxisWebApiAccess, 1);
	self->pool = pool;
	self->tokens = tokens;
	self->host = g_strdup(host != NULL ? host : "");
	self->port = port;
	axis_web_route_full(web, HTMX_METHOD_GET, PAGE_PATH, AXIS_WEB_ROUTE_ADMIN, handle_page, self);
	axis_web_route_full(web, HTMX_METHOD_POST, PAGE_PATH "/tokens", AXIS_WEB_ROUTE_ADMIN, handle_create, self);
	axis_web_route_full(web, HTMX_METHOD_POST, PAGE_PATH "/tokens/revoke-mine", AXIS_WEB_ROUTE_ADMIN,
		handle_revoke_mine, self);
	axis_web_route_full(web, HTMX_METHOD_POST, PAGE_PATH "/tokens/:id/revoke", AXIS_WEB_ROUTE_ADMIN, handle_revoke,
		self);
	return self;
}

void
axis_web_api_access_stop(AxisWebApiAccess *self)
{
	g_return_if_fail(self != NULL);

	self->stopping = TRUE;
	while (self->pending > 0)
		g_main_context_iteration(NULL, TRUE);
}

void
axis_web_api_access_free(AxisWebApiAccess *self)
{
	if (self == NULL)
		return;
	axis_web_api_access_stop(self);
	g_free(self->host);
	g_free(self);
}
