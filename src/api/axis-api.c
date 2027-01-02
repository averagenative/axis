/*
 * axis-api.c - the API for agents and scripts, on a listener of its own
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The gate's order is in api/axis-api.h.
 */

#include "api/axis-api.h"

#include <string.h>

#include "api/axis-api-limits.h"
#include "api/axis-api-private.h"
#include "api/axis-api-read.h"
#include "api/axis-api-write.h"
#include "core/axis-proxy.h"
#include "jobs/axis-history.h"
#include "web/axis-login-throttle.h"
#include "web/axis-web-auth-portal.h"
#include "web/axis-web-limits.h"

#define THROTTLE_BASE_US    (G_GINT64_CONSTANT(2) * G_USEC_PER_SEC)
#define THROTTLE_MAX_US     (G_GINT64_CONSTANT(15) * 60 * G_USEC_PER_SEC)
#define THROTTLE_FORGET_US  (G_GINT64_CONSTANT(24) * 3600 * G_USEC_PER_SEC)
#define THROTTLE_MAX_KEYS   10000
#define MINUTE_US           (G_GINT64_CONSTANT(60) * G_USEC_PER_SEC)

struct _AxisApi
{
	AxisApiEngine       engine;
	AxisLoginThrottle  *by_address;	/* wrong tokens, per client address */
	GHashTable         *budget;	/* gint64* token -> gint64* when its budget is whole (main loop) */
	GHashTable         *acts;	/* the same, for its acting calls */
	AxisApiSearches    *searches;	/* title searches of the last minute (main loop) */
	gint                waiting;	/* (atomic) calls that wait for MusicBrainz */
	AxisApiServingFunc  serving;
	gpointer            serving_data;
	gint64              time_offset_us;
	gint64              frozen_us;
	GThreadPool        *threads;
	guint               pending;	/* requests being handled (main loop) */
	gboolean            stopping;
	gint64              noted_us;	/* when a refusal by budget was last written down */
};

struct _AxisApiCall
{
	AxisApi                *api;
	GMainContext           *context;	/* where the answer is given */
	HtmxResponse           *deferred;
	const AxisApiOperation *op;
	AxisApiInput           *input;
	AxisApiTokenInfo        token;
	gchar                  *actor;
	gchar                  *address;
	gchar                  *target;
	gboolean                note_token;
	gint64                  use;	/* its row of api_token_use; 0: a call that reads */
	guint                   titles_added;	/* what the row says when the call ends */
	guint                   searches;
	gint64                  searched_us;	/* when it was counted as a title search; 0: it was not */
	gboolean                asked_provider;
	gboolean                counts_open;	/* what was added is not known: the row keeps what was taken */
	/* The answer. */
	guint                   status;
	JsonNode               *answer;
	gchar                  *document;	/* get_openapi's, unchecked */
	gint64                  wait_s;
};

static gint64
now_monotonic(AxisApi *self)
{
	return self->frozen_us != 0 ? self->frozen_us : g_get_monotonic_time() + self->time_offset_us;
}

static gint64
wait_seconds(gint64 wait_us)
{
	return MAX((wait_us + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC, 1);
}

/* ── Answers ────────────────────────────────────────────────────── */

static void
common_headers(HtmxResponse *response)
{
	htmx_response_add_header(response, "Cache-Control", "no-store");
	htmx_response_add_header(response, "X-Content-Type-Options", "nosniff");
	htmx_response_add_header(response, "Content-Security-Policy", "default-src 'none'; frame-ancestors 'none'");
	htmx_response_add_header(response, "Referrer-Policy", "no-referrer");
}

static HtmxResponse *
json_response(
	guint        status,
	const gchar *body
){
	HtmxResponse *response = htmx_response_new();

	htmx_response_set_status(response, status);
	htmx_response_set_content(response, body);
	htmx_response_set_content_type(response, "application/json; charset=utf-8");
	common_headers(response);
	return response;
}

static JsonNode *
error_node(
	const gchar *word,
	const gchar *message,
	const gchar *field,
	gint64       wait_s,
	gint64       id
){
	g_autoptr(JsonBuilder) builder = json_builder_new();

	json_builder_begin_object(builder);
	json_builder_set_member_name(builder, "error");
	json_builder_add_string_value(builder, word);
	json_builder_set_member_name(builder, "message");
	json_builder_add_string_value(builder, message);
	json_builder_set_member_name(builder, "field");
	if (field != NULL)
		json_builder_add_string_value(builder, field);
	else
		json_builder_add_null_value(builder);
	json_builder_set_member_name(builder, "wait");
	if (wait_s > 0)
		json_builder_add_int_value(builder, wait_s);
	else
		json_builder_add_null_value(builder);
	json_builder_set_member_name(builder, "id");
	if (id > 0)
		json_builder_add_int_value(builder, id);
	else
		json_builder_add_null_value(builder);
	json_builder_end_object(builder);
	return json_builder_get_root(builder);
}

static gchar *
node_text(JsonNode *node)
{
	return json_to_string(node, FALSE);
}

static HtmxResponse *
refusal_full(
	guint        status,
	const gchar *word,
	const gchar *message,
	const gchar *field,
	gint64       wait_s
){
	g_autoptr(JsonNode) node = error_node(word, message, field, wait_s, 0);
	g_autofree gchar *body = node_text(node);
	HtmxResponse *response = json_response(status, body);

	if (wait_s > 0) {
		g_autofree gchar *seconds = g_strdup_printf("%" G_GINT64_FORMAT, wait_s);

		htmx_response_add_header(response, "Retry-After", seconds);
	}
	return response;
}

static HtmxResponse *
refusal(
	guint        status,
	const gchar *word,
	const gchar *message
){
	return refusal_full(status, word, message, NULL, 0);
}

/* Why a token of the scope @token may not call an operation of @needed. */
static const gchar *
scope_message(
	AxisApiScope token,
	AxisApiScope needed
){
	if (needed == AXIS_API_SCOPE_ADD)
		return "This token may not add titles; this operation needs a token with the scope \"Read and add titles\".";
	if (needed == AXIS_API_SCOPE_REPLACE)
		return "This token may not replace originals; this operation needs the scope \"Read, act and replace "
			"originals\".";
	if (token == AXIS_API_SCOPE_ADD)
		return "This token may read and add titles only; this operation needs the scope \"Read and act\".";
	return "This token may read only; this operation acts.";
}

static HtmxResponse *
busy(void)
{
	return refusal_full(503, "busy", "Axis cannot do this now; try again.", NULL, 5);
}

/* ── The budget of a token (main loop) ──────────────────────────── */

/* The generic cell rate algorithm, as the portal API's: 0, or how long
 * until a call may be made (and nothing is taken). */
static gint64
budget_take(
	GHashTable *budget,
	gint        a_minute,
	gint64      key,
	gint64      now
){
	gint64 interval = MINUTE_US / a_minute;
	gint64 tolerance = MINUTE_US - interval;
	gint64 *whole = g_hash_table_lookup(budget, &key);
	gint64 next;

	if (whole == NULL) {
		gint64 *stored;

		if (g_hash_table_size(budget) >= AXIS_API_BUDGET_MAX_KEYS) {
			GHashTableIter iter;
			gpointer value;

			g_hash_table_iter_init(&iter, budget);
			while (g_hash_table_iter_next(&iter, NULL, &value)) {
				if (*(const gint64 *)value <= now)
					g_hash_table_iter_remove(&iter);
			}
		}
		if (g_hash_table_size(budget) >= AXIS_API_BUDGET_MAX_KEYS)
			return interval;
		stored = g_new(gint64, 1);
		*stored = key;
		whole = g_new(gint64, 1);
		*whole = now;
		g_hash_table_insert(budget, stored, whole);
	}
	next = MAX(*whole, now);
	if (next - now > tolerance)
		return next - now - tolerance;
	*whole = next + interval;
	return 0;
}

/* Gives back what budget_take() just took from @key. */
static void
budget_give_back(
	GHashTable *budget,
	gint        a_minute,
	gint64      key
){
	gint64 *whole = g_hash_table_lookup(budget, &key);

	if (whole != NULL)
		*whole -= MINUTE_US / a_minute;
}

/* ── The gate ───────────────────────────────────────────────────── */

static const gchar *
request_header(
	SoupServerMessage *message,
	const gchar       *name
){
	return message != NULL ? soup_message_headers_get_one(soup_server_message_get_request_headers(message), name) :
		NULL;
}

static gboolean
json_content_type(const gchar *type)
{
	g_autofree gchar *lower = NULL;
	GString *out;
	const gchar *p;
	gboolean ok;

	if (type == NULL)
		return FALSE;
	lower = g_ascii_strdown(type, -1);
	out = g_string_new(NULL);
	for (p = lower; *p != '\0'; p++) {
		if (*p != ' ' && *p != '\t')
			g_string_append_c(out, *p);
	}
	ok = strcmp(out->str, "application/json") == 0 || strcmp(out->str, "application/json;charset=utf-8") == 0;
	g_string_free(out, TRUE);
	return ok;
}

/* Where "axisapi_" begins in @text, or NULL. */
static const gchar *
token_in(const gchar *text)
{
	return text != NULL ? strstr(text, AXIS_API_TOKEN_PREFIX) : NULL;
}

/* A text that may be a token: the prefix and what follows it of the
 * token's alphabet. */
static gchar *
token_at(const gchar *at)
{
	gsize n = strlen(AXIS_API_TOKEN_PREFIX);

	while (at[n] != '\0' && (g_ascii_isalnum(at[n]) || at[n] == '-' || at[n] == '_'))
		n++;
	return g_strndup(at, n);
}

static void call_free(AxisApiCall *call);

/* The thread pool takes AxisApiCall*: a call with no operation is the
 * revocation of a token seen in an address. */
static void
revoke_seen_now(
	AxisApi *self,
	gint64   id
){
	AxisApiCall *call = g_new0(AxisApiCall, 1);

	call->api = self;
	call->token.id = id;
	self->pending++;
	g_thread_pool_push(self->threads, call, NULL);
}

static void
api_gate(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	AxisApi *self = user_data;
	HtmxRequest *request = htmx_context_get_request(context);
	SoupServerMessage *message = htmx_request_get_message(request);
	const gchar *path = htmx_request_get_path(request);
	const gchar *peer = message != NULL ? soup_server_message_get_remote_host(message) : NULL;
	const gchar *forwarded = request_header(message, "X-Forwarded-For");
	GUri *uri = message != NULL ? soup_server_message_get_uri(message) : NULL;
	const gchar *raw_query = uri != NULL ? g_uri_get_query(uri) : NULL;
	g_autofree gchar *client = NULL;
	g_autofree gchar *address = NULL;
	g_autofree gchar *decoded_query = NULL;
	const gchar *authorization;
	const gchar *token = NULL;
	AxisApiTokenInfo info;
	AxisApiTokenMatch match;
	gint64 now = now_monotonic(self);
	gint64 wait;
	gboolean https = FALSE;

	/* The client's address: through a trusted proxy only. */
	axis_proxy_resolve(self->engine.auth != NULL ? axis_web_auth_get_trusted(self->engine.auth) : NULL,
		peer != NULL ? peer : "", FALSE, forwarded, NULL, &client, &https);
	address = axis_proxy_address_key(client != NULL ? client : (peer != NULL ? peer : ""));

	/* 1. The portal's addresses, before anything else, nothing counted. */
	if (self->engine.auth != NULL &&
	    axis_web_auth_portal_bars_login(self->engine.auth, peer, client, forwarded, "API request")) {
		htmx_context_set_response(context, refusal(403, "portal-address", "The API takes no request from the request "
			"portal's addresses."));
		return;
	}
	/* 2. This listener answers the API and nothing else. */
	if (path == NULL || !g_str_has_prefix(path, AXIS_API_PREFIX)) {
		htmx_context_set_response(context, refusal(404, "not-found", "There is no such address."));
		return;
	}
	/* 3. Not while the daemon does not serve. */
	if (self->stopping || (self->serving != NULL && !self->serving(self->serving_data))) {
		htmx_context_set_response(context, busy());
		return;
	}
	/* 4. A token in the address: refused, and the token revoked.  The query
	 * is never written anywhere. */
	if (raw_query != NULL)
		decoded_query = g_uri_unescape_string(raw_query, NULL);
	{
		const gchar *at = token_in(path);

		if (at == NULL)
			at = token_in(raw_query);
		if (at == NULL)
			at = token_in(decoded_query);
		if (at != NULL) {
			g_autofree gchar *candidate = token_at(at);
			gint64 id = self->engine.tokens != NULL ? axis_api_tokens_revoke_text(self->engine.tokens, candidate) : 0;

			g_free(candidate);
			candidate = NULL;
			if (id > 0) {
				g_message("API: a request from %s held API token %" G_GINT64_FORMAT " in its address; the token is "
					"revoked (it was seen in an address)", peer != NULL ? peer : "?", id);
				revoke_seen_now(self, id);
			}
			htmx_context_set_response(context, refusal(400, "token-in-address", "An API token goes in the "
				"Authorization header, never in an address. The token in this address is revoked if it was valid."));
			return;
		}
	}
	/* 5. Nothing a browser sends. */
	if (request_header(message, "Cookie") != NULL || request_header(message, "Origin") != NULL ||
	    request_header(message, "Sec-Fetch-Site") != NULL) {
		htmx_context_set_response(context, refusal(403, "browser", "The API takes no request that a browser sends."));
		return;
	}
	/* 6. The token: from the Authorization header alone, as a list, so that
	 * two headers join into no well-formed token. */
	authorization = message != NULL ?
		soup_message_headers_get_list(soup_server_message_get_request_headers(message), "Authorization") : NULL;
	if (authorization != NULL && g_ascii_strncasecmp(authorization, "Bearer ", 7) == 0)
		token = authorization + 7;
	match = token != NULL && self->engine.tokens != NULL ?
		axis_api_tokens_lookup(self->engine.tokens, token, g_get_real_time(), &info) : AXIS_API_TOKEN_NONE;
	if (match == AXIS_API_TOKEN_EXPIRED) {
		HtmxResponse *response = refusal(401, "token-expired", "The token's time is over. Make a new one on API "
			"access.");

		htmx_response_add_header(response, "WWW-Authenticate", "Bearer error=\"invalid_token\"");
		htmx_context_set_response(context, response);
		return;
	}
	if (match != AXIS_API_TOKEN_VALID) {
		HtmxResponse *response;

		wait = axis_login_throttle_check(self->by_address, address, now);
		if (wait > 0) {
			htmx_context_set_response(context, refusal_full(429, "throttled", "Too many wrong tokens from this "
				"address; wait.", NULL, wait_seconds(wait)));
			return;
		}
		if (token != NULL || authorization != NULL) {
			axis_login_throttle_fail(self->by_address, address, now);
			g_message("API: a request from %s carried a token that is not a valid API token",
				peer != NULL ? peer : "?");
		}
		response = refusal(401, "unauthorized", "A valid API token is required, as Authorization: Bearer <token>.");
		htmx_response_add_header(response, "WWW-Authenticate", "Bearer");
		htmx_context_set_response(context, response);
		return;
	}
	/* 7. The token's budget: every call, whatever it asks. */
	wait = budget_take(self->budget, AXIS_API_TOKEN_CALLS_A_MINUTE, info.id, now);
	if (wait > 0) {
		if (self->noted_us == 0 || now - self->noted_us >= MINUTE_US) {
			self->noted_us = now;
			g_message("API: token %s used its budget of %d calls a minute; its requests are refused for now",
				info.name, AXIS_API_TOKEN_CALLS_A_MINUTE);
		}
		axis_api_token_info_clear(&info);
		htmx_context_set_response(context, refusal_full(429, "token-limit", "Too many calls with this token; wait.",
			NULL, wait_seconds(wait)));
		return;
	}
	{
		HtmxMethod method = htmx_request_get_method(request);
		AxisApiMethod api_method = method == HTMX_METHOD_POST ? AXIS_API_POST : AXIS_API_GET;
		g_autoptr(GHashTable) values = NULL;
		gboolean other = FALSE;
		const AxisApiOperation *op;
		g_autoptr(AxisApiInput) input = NULL;
		g_auto(AxisApiReadError) read_error = { 0 };
		GBytes *body;
		const gchar *data = NULL;
		gsize length = 0;
		AxisApiCall *call;

		/* 8. The method, the route, the scope, the body and the input. */
		if (method != HTMX_METHOD_GET && method != HTMX_METHOD_POST) {
			HtmxResponse *response = refusal(405, "method", "The API takes GET and POST only.");

			htmx_response_add_header(response, "Allow", "GET, POST");
			axis_api_token_info_clear(&info);
			htmx_context_set_response(context, response);
			return;
		}
		op = axis_api_operation_match(path, api_method, &values, &other);
		if (op == NULL) {
			axis_api_token_info_clear(&info);
			if (other) {
				HtmxResponse *response = refusal(405, "method", "This path does not take that method.");

				htmx_response_add_header(response, "Allow", api_method == AXIS_API_GET ? "POST" : "GET");
				htmx_context_set_response(context, response);
			} else {
				htmx_context_set_response(context, refusal(404, "not-found", "There is no such operation."));
			}
			return;
		}
		if (!axis_api_scope_allows(info.scope, op->scope)) {
			const gchar *why = scope_message(info.scope, op->scope);

			axis_api_token_info_clear(&info);
			htmx_context_set_response(context, refusal(403, "scope", why));
			return;
		}
		/* An acting call takes from a budget of its own as well. */
		if (op->scope != AXIS_API_SCOPE_READ) {
			wait = budget_take(self->acts, AXIS_API_TOKEN_ACTS_A_MINUTE, info.id, now);
			if (wait > 0) {
				axis_api_token_info_clear(&info);
				htmx_context_set_response(context, refusal_full(429, "act-limit", "Too many acting calls with this "
					"token; wait.", NULL, wait_seconds(wait)));
				return;
			}
		}
		body = htmx_request_get_body_bytes(request);
		if (body != NULL)
			data = g_bytes_get_data(body, &length);
		if (api_method == AXIS_API_POST) {
			if (length > 0 && !json_content_type(htmx_request_get_content_type(request))) {
				axis_api_token_info_clear(&info);
				htmx_context_set_response(context, refusal(415, "content-type", "The API takes application/json "
					"only."));
				return;
			}
			if (length > AXIS_API_MAX_REQUEST_BYTES) {
				axis_api_token_info_clear(&info);
				htmx_context_set_response(context, refusal(413, "too-large", "The body is larger than the API "
					"takes."));
				return;
			}
		}
		input = axis_api_read(op, values, raw_query, data, length, &read_error);
		if (input == NULL) {
			axis_api_token_info_clear(&info);
			htmx_context_set_response(context, refusal_full(400, read_error.error, read_error.message,
				read_error.field, 0));
			return;
		}
		if (self->pending >= AXIS_API_MAX_PENDING || self->engine.pool == NULL) {
			axis_api_token_info_clear(&info);
			htmx_context_set_response(context, busy());
			return;
		}
		/* 9. A title search takes from the searches' budget as well, last, so
		 * that only a call that is made counts; what it refuses costs the
		 * token's calls nothing. */
		if (op->handler == axis_api_op_search_titles) {
			gboolean all = FALSE;

			wait = axis_api_searches_take(self->searches, info.id, now, &all);
			if (wait > 0) {
				budget_give_back(self->budget, AXIS_API_TOKEN_CALLS_A_MINUTE, info.id);
				axis_api_token_info_clear(&info);
				htmx_context_set_response(context, refusal_full(429, "token-limit", all ? "Too many title searches "
					"through the API at the moment; wait." : "Too many title searches with this token; wait.", NULL,
					wait_seconds(wait)));
				return;
			}
		}

		call = g_new0(AxisApiCall, 1);
		call->searched_us = op->handler == axis_api_op_search_titles ? now : 0;
		call->api = self;
		call->op = op;
		call->input = g_steal_pointer(&input);
		call->token = info;
		call->actor = g_strdup_printf("%s via API (%s)", info.maker_name, info.name);
		call->address = g_strdup(client != NULL ? client : (peer != NULL ? peer : ""));
		call->note_token = axis_api_tokens_note_use(self->engine.tokens, info.id, call->address,
			g_get_monotonic_time());
		call->deferred = htmx_response_new_deferred();
		call->context = g_main_context_ref_thread_default();
		htmx_context_set_response(context, g_object_ref(call->deferred));
		self->pending++;
		g_thread_pool_push(self->threads, call, NULL);
		(void)next;
		(void)next_data;
	}
}

/* ── On the API's threads ────────────────────────────────────────── */

static void
call_free(AxisApiCall *call)
{
	g_clear_object(&call->deferred);
	g_clear_pointer(&call->context, g_main_context_unref);
	axis_api_input_free(call->input);
	axis_api_token_info_clear(&call->token);
	g_free(call->actor);
	g_free(call->address);
	g_free(call->target);
	g_clear_pointer(&call->answer, json_node_unref);
	g_free(call->document);
	g_free(call);
}

static gboolean
call_finished(gpointer user_data)
{
	AxisApiCall *call = user_data;
	AxisApi *self = call->api;
	HtmxResponse *response;

	/* A search answered from what Axis holds asked nobody. */
	if (call->searched_us != 0 && !call->asked_provider)
		axis_api_searches_give_back(self->searches, call->token.id, call->searched_us);
	if (call->deferred != NULL) {
		g_autofree gchar *body = call->document != NULL ? g_strdup(call->document) : node_text(call->answer);

		response = json_response(call->status, body);
		if (call->wait_s > 0) {
			g_autofree gchar *seconds = g_strdup_printf("%" G_GINT64_FORMAT, call->wait_s);

			htmx_response_add_header(response, "Retry-After", seconds);
		}
		htmx_response_complete(call->deferred, response);
		g_object_unref(response);
	}
	self->pending--;
	call_free(call);
	return G_SOURCE_REMOVE;
}

/* Whether the maker is still an enabled administrator: the second barrier
 * after the revocation of an account's tokens. */
static gboolean
maker_may_act(
	AxisApiCall  *call,
	GError      **error
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, call->token.maker_id);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { id };
	gboolean may = FALSE;

	if (call->token.maker_id <= 0)
		return FALSE;
	if (!axis_db_pool_exec(call->api->engine.pool, "SELECT role = 'admin' AND NOT disabled FROM app_user WHERE id = "
	        "$1::bigint", 1, params, &result, error))
		return FALSE;
	if (axis_db_result_get_n_rows(result) == 1)
		axis_db_result_get_boolean(result, 0, 0, &may);
	return may;
}

/* The target of an acting call before the handler names it: its path's
 * identifiers ("profile_id 7"). */
static gchar *
default_target(AxisApiCall *call)
{
	GString *out = g_string_new(NULL);
	const AxisApiParam *p;

	for (p = call->op->params; p != NULL && p->name != NULL; p++) {
		gint64 value = 0;

		if (p->place == AXIS_API_IN_PATH && axis_api_input_integer(call->input, p->name, &value))
			g_string_append_printf(out, "%s%s %" G_GINT64_FORMAT, out->len > 0 ? ", " : "", p->name, value);
	}
	return out->len > 0 ? g_string_free(out, FALSE) : (g_string_free(out, TRUE), NULL);
}

G_STATIC_ASSERT(AXIS_API_USE_KEPT_DAYS == AXIS_HISTORY_API_USES_DAYS);

static gint64
use_begin(
	AxisApiCall *call,
	GError     **error
){
	g_autofree gchar *token = g_strdup_printf("%" G_GINT64_FORMAT, call->token.id);
	g_autofree gchar *target = default_target(call);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[4];
	gint64 id = 0;

	params[0] = token;
	params[1] = call->op->id;
	params[2] = target;
	params[3] = call->address != NULL && *call->address != '\0' && strlen(call->address) <= 64 ? call->address : NULL;
	/* The token's rows older than AXIS_API_USE_KEPT_DAYS go with the new
	 * one (by api_token_use_token_started_idx); those of a token that calls
	 * no more, by the clean-up of history (jobs/axis-history.c). */
	if (!axis_db_pool_exec(call->api->engine.pool, "WITH old AS (DELETE FROM api_token_use WHERE token_id = $1::bigint "
	        "AND started_at < now() - interval '" G_STRINGIFY(AXIS_API_USE_KEPT_DAYS) " days') "
	        "INSERT INTO api_token_use (token_id, operation, target, address) "
	        "VALUES ($1::bigint, $2, $3, $4) RETURNING id", 4, params, &result, error))
		return 0;
	axis_db_result_get_int64(result, 0, 0, &id);
	return id;
}

static void
use_end(
	AxisApiCall *call,
	gint64       use,
	const gchar *outcome
){
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, use);
	g_autofree gchar *titles = g_strdup_printf("%u", call->titles_added);
	g_autofree gchar *searches = g_strdup_printf("%u", call->searches);
	g_autoptr(GError) error = NULL;
	const gchar *params[] = { id, outcome, call->target, titles, searches, call->counts_open ? "true" : "false" };

	if (!axis_db_pool_exec(call->api->engine.pool, "UPDATE api_token_use SET ended_at = now(), outcome = $2, "
	        "target = coalesce($3, target), titles_added = CASE WHEN $6::boolean THEN titles_added ELSE $4::integer END, "
	        "searches = CASE WHEN $6::boolean THEN searches ELSE $5::integer END WHERE id = $1::bigint",
	        G_N_ELEMENTS(params), params, NULL, &error))
		g_warning("API: the outcome of %s was not written: %s", call->op->id, error->message);
}

/* The word an answer's outcome is written as. */
static const gchar *
outcome_of(AxisApiCall *call)
{
	if (call->status < 400)
		return "ok";
	if (call->answer != NULL && JSON_NODE_HOLDS_OBJECT(call->answer)) {
		const gchar *word = json_object_get_string_member_with_default(json_node_get_object(call->answer), "error",
			"failed");

		return word;
	}
	return "failed";
}

static void
work_thread(
	gpointer data,
	gpointer user_data
){
	AxisApiCall *call = data;
	AxisApi *self = call->api;
	g_autoptr(GError) error = NULL;
	GSource *source;
	gint64 use = 0;

	(void)user_data;
	if (call->op == NULL) {
		/* A token seen in an address: its revocation written. */
		gboolean changed = FALSE;

		if (!axis_api_tokens_revoke_stored(self->engine.tokens, self->engine.pool, call->token.id, "axis",
		        AXIS_API_REVOKED_SEEN_IN_ADDRESS, &changed, &error))
			g_warning("API: the revocation of token %" G_GINT64_FORMAT " was not written: %s", call->token.id,
				error->message);
		goto done;
	}
	if (call->note_token) {
		g_autoptr(GError) local = NULL;

		if (!axis_api_tokens_write_use(self->engine.pool, call->token.id, call->address, &local))
			g_message("API: the last use of token %s was not written: %s", call->token.name, local->message);
	}
	if (!maker_may_act(call, &error)) {
		if (error != NULL) {
			axis_api_call_busy(call, error);
		} else {
			axis_api_call_error(call, 401, "unauthorized", "The token's maker is no longer an enabled "
				"administrator.", NULL);
		}
		goto checked;
	}
	if (call->op->scope != AXIS_API_SCOPE_READ) {
		use = use_begin(call, &error);
		call->use = use;
		if (use == 0) {
			axis_api_call_busy(call, error);
			goto checked;
		}
		g_message("audit: API %s by %s from %s%s%s", call->op->id, call->actor, call->address,
			call->target != NULL ? " on " : "", call->target != NULL ? call->target : "");
	}
	call->op->handler(call);
	if (call->answer == NULL && call->document == NULL)
		axis_api_call_error(call, 500, "internal", "The request could not be answered.", NULL);

checked:
	/* The answer is exactly its schema, or it is not sent. */
	if (call->document == NULL) {
		g_autofree gchar *problem = NULL;
		const AxisApiSchema *schema = call->status < 400 ? call->op->answer : axis_api_error_schema();

		if (!axis_api_check_answer(schema, call->answer, &problem)) {
			g_warning("API: the answer of %s does not fit its schema (%s); answered 500 instead", call->op->id,
				problem);
			g_clear_pointer(&call->answer, json_node_unref);
			call->status = 500;
			call->answer = error_node("internal", "The request could not be answered.", NULL, 0, 0);
		}
	}
	if (use != 0) {
		use_end(call, use, outcome_of(call));
		/* The target as the handler set it, and the token's number, which
		 * stays when a revoked token's name is given again. */
		g_message("audit: API %s by %s (token %" G_GINT64_FORMAT ")%s%s ended: %s", call->op->id, call->actor,
			call->token.id, call->target != NULL ? " on " : "", call->target != NULL ? call->target : "",
			outcome_of(call));
	}

done:
	/* Answered on the main loop that took the request, never here. */
	source = g_idle_source_new();
	g_source_set_callback(source, call_finished, call, NULL);
	g_source_attach(source, call->context != NULL ? call->context : g_main_context_default());
	g_source_unref(source);
}

/* ── For the handlers ─────────────────────────────────────────────── */

const AxisApiEngine *
axis_api_call_engine(AxisApiCall *call)
{
	return &call->api->engine;
}

const AxisApiTokenInfo *
axis_api_call_token(AxisApiCall *call)
{
	return &call->token;
}

const gchar *
axis_api_call_actor(AxisApiCall *call)
{
	return call->actor;
}

gboolean
axis_api_call_has(
	AxisApiCall *call,
	const gchar *name
){
	return axis_api_input_has(call->input, name);
}

gint64
axis_api_call_integer(
	AxisApiCall *call,
	const gchar *name,
	gint64       fallback
){
	gint64 value = fallback;

	axis_api_input_integer(call->input, name, &value);
	return value;
}

gboolean
axis_api_call_boolean(
	AxisApiCall *call,
	const gchar *name,
	gboolean     fallback
){
	gboolean value = fallback;

	axis_api_input_boolean(call->input, name, &value);
	return value;
}

const gchar *
axis_api_call_string(
	AxisApiCall *call,
	const gchar *name
){
	return axis_api_input_text(call->input, name);
}

GArray *
axis_api_call_ids(
	AxisApiCall *call,
	const gchar *name
){
	return axis_api_input_ids(call->input, name);
}

const gchar *const *
axis_api_call_words(
	AxisApiCall *call,
	const gchar *name
){
	return axis_api_input_words(call->input, name);
}

const gchar *
axis_api_call_document(
	AxisApiCall *call,
	const gchar *name
){
	return axis_api_input_text(call->input, name);
}

void
axis_api_call_set_target(
	AxisApiCall *call,
	const gchar *target
){
	g_free(call->target);
	call->target = target != NULL ? g_utf8_substring(target, 0, MIN(g_utf8_strlen(target, -1), 200)) : NULL;
}

void
axis_api_call_asked_provider(AxisApiCall *call)
{
	call->asked_provider = TRUE;
}

gboolean
axis_api_call_may_wait(AxisApiCall *call)
{
	if (g_atomic_int_add(&call->api->waiting, 1) < AXIS_API_MAX_WAITING)
		return TRUE;
	g_atomic_int_add(&call->api->waiting, -1);
	return FALSE;
}

void
axis_api_call_waited(AxisApiCall *call)
{
	g_atomic_int_add(&call->api->waiting, -1);
}

void
axis_api_call_answer(
	AxisApiCall *call,
	JsonNode    *node
){
	g_clear_pointer(&call->answer, json_node_unref);
	call->status = call->op->status;
	call->answer = node;
}

void
axis_api_call_answer_document(
	AxisApiCall *call,
	gchar       *json
){
	g_free(call->document);
	call->status = 200;
	call->document = json;
}

void
axis_api_call_error(
	AxisApiCall *call,
	guint        status,
	const gchar *error,
	const gchar *message,
	const gchar *field
){
	g_clear_pointer(&call->answer, json_node_unref);
	call->status = status;
	call->answer = error_node(error, message, field, 0, 0);
}

void
axis_api_call_error_wait(
	AxisApiCall *call,
	guint        status,
	const gchar *error,
	const gchar *message,
	gint64       wait_s
){
	g_clear_pointer(&call->answer, json_node_unref);
	call->status = status;
	call->wait_s = wait_s;
	call->answer = error_node(error, message, NULL, wait_s, 0);
}

gboolean
axis_api_call_room(
	AxisApiCall *call,
	guint        titles,
	guint        searches,
	gboolean     take
){
	const AxisApiEngine *engine = &call->api->engine;
	g_autofree gchar *message = NULL;
	g_autoptr(GError) error = NULL;
	AxisApiRoom room;

	g_return_val_if_fail(call->use != 0, FALSE);

	if (!axis_api_limits_take(engine->pool, engine->settings, call->token.id, call->use, titles, searches, take, &room,
	        &error)) {
		axis_api_call_busy(call, error);
		return FALSE;
	}
	if (room.limit == AXIS_API_LIMIT_NONE)
		return TRUE;
	message = axis_api_room_message(&room);
	g_message("API: token %s reached a ceiling for 24 hours (%s); the call is refused", call->token.name,
		room.limit == AXIS_API_LIMIT_ADDS ? AXIS_API_SETTING_ADDS_A_DAY : AXIS_API_SETTING_SEARCHES_A_DAY);
	axis_api_call_error_wait(call, 429, "daily-limit", message, room.wait_s);
	return FALSE;
}

void
axis_api_call_did(
	AxisApiCall *call,
	guint        titles,
	guint        searches
){
	call->titles_added = titles;
	call->searches = searches;
}

void
axis_api_call_did_not_say(AxisApiCall *call)
{
	call->counts_open = TRUE;
}

void
axis_api_call_error_id(
	AxisApiCall *call,
	guint        status,
	const gchar *error,
	const gchar *message,
	gint64       id
){
	g_clear_pointer(&call->answer, json_node_unref);
	call->status = status;
	call->answer = error_node(error, message, NULL, 0, id);
}

void
axis_api_call_busy(
	AxisApiCall  *call,
	const GError *error
){
	g_warning("API: %s could not be answered: %s", call->op != NULL ? call->op->id : "?",
		error != NULL ? error->message : "?");
	axis_api_call_error_wait(call, 503, "busy", "Axis cannot do this now; try again.", 5);
}

JsonNode *
axis_api_time_node(gint64 unix_s)
{
	g_autoptr(GDateTime) time = NULL;
	JsonNode *node;

	if (unix_s <= 0)
		return json_node_new(JSON_NODE_NULL);
	time = g_date_time_new_from_unix_utc(unix_s);
	node = json_node_new(JSON_NODE_VALUE);
	if (time == NULL) {
		json_node_free(node);
		return json_node_new(JSON_NODE_NULL);
	}
	{
		g_autofree gchar *text = g_date_time_format(time, "%Y-%m-%dT%H:%M:%SZ");

		json_node_set_string(node, text);
	}
	return node;
}

/* ── The API object ──────────────────────────────────────────────── */

AxisApi *
axis_api_new(const AxisApiEngine *engine)
{
	AxisApi *self;

	g_return_val_if_fail(engine != NULL, NULL);

	self = g_new0(AxisApi, 1);
	self->engine = *engine;
	self->by_address = axis_login_throttle_new(AXIS_API_TOKEN_FREE_FAILURES, THROTTLE_BASE_US, THROTTLE_MAX_US,
		THROTTLE_FORGET_US, THROTTLE_MAX_KEYS);
	self->budget = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	self->acts = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	self->searches = axis_api_searches_new();
	self->threads = g_thread_pool_new(work_thread, self, AXIS_API_THREADS, FALSE, NULL);
	return self;
}

/* Every route of the table: the gate answers them all; the route only
 * makes the router know the path. */
static HtmxResponse *
handle_route(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	(void)request;
	(void)params;
	(void)user_data;
	return refusal(404, "not-found", "There is no such operation.");
}

void
axis_api_install(
	AxisApi    *self,
	HtmxServer *server,
	guint       max_connections
){
	static const gchar too_large[] = "{\"error\":\"too-large\",\"message\":\"The body is larger than the API takes.\","
		"\"field\":null,\"wait\":null,\"id\":null}";
	AxisWebLimitsOptions options;
	const AxisApiOperation *ops;
	HtmxRouter *router;
	guint n;
	guint i;

	g_return_if_fail(self != NULL && HTMX_IS_SERVER(server));

	memset(&options, 0, sizeof(options));
	options.max_connections = max_connections;
	options.max_body_bytes = AXIS_API_MAX_REQUEST_BYTES;
	options.too_large_json = too_large;
	axis_web_limits_install(server, &options);

	htmx_server_use(server, api_gate, self, NULL);
	/* The router of this listener: the table's operations, and nothing
	 * else.  The gate answers every request itself. */
	router = htmx_server_get_router(server);
	ops = axis_api_operations(&n);
	for (i = 0; i < n; i++) {
		GString *pattern = g_string_new(NULL);
		g_auto(GStrv) parts = g_strsplit(ops[i].path, "/", -1);
		guint j;

		for (j = 0; parts[j] != NULL; j++) {
			gsize len = strlen(parts[j]);

			if (j > 0)
				g_string_append_c(pattern, '/');
			if (len > 2 && parts[j][0] == '{')
				g_string_append_printf(pattern, ":%.*s", (gint)(len - 2), parts[j] + 1);
			else
				g_string_append(pattern, parts[j]);
		}
		htmx_router_add_route(router, ops[i].method == AXIS_API_POST ? HTMX_METHOD_POST : HTMX_METHOD_GET,
			pattern->str, handle_route, self);
		g_string_free(pattern, TRUE);
	}
}

void
axis_api_set_serving(
	AxisApi            *self,
	AxisApiServingFunc  func,
	gpointer            user_data
){
	g_return_if_fail(self != NULL);

	self->serving = func;
	self->serving_data = user_data;
}

void
axis_api_stop(AxisApi *self)
{
	g_return_if_fail(self != NULL);

	self->stopping = TRUE;
	while (self->pending > 0)
		g_main_context_iteration(NULL, TRUE);
}

void
axis_api_free(AxisApi *self)
{
	if (self == NULL)
		return;
	axis_api_stop(self);
	g_thread_pool_free(self->threads, FALSE, TRUE);
	axis_login_throttle_free(self->by_address);
	g_hash_table_unref(self->budget);
	g_hash_table_unref(self->acts);
	axis_api_searches_free(self->searches);
	g_free(self);
}

void
axis_api_set_time_offset(
	AxisApi *self,
	gint64   offset_us
){
	g_return_if_fail(self != NULL);

	self->time_offset_us = offset_us;
}

void
axis_api_freeze_clock(
	AxisApi *self,
	gint64   at_us
){
	g_return_if_fail(self != NULL);

	self->frozen_us = at_us;
}
