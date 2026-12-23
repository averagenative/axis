/*
 * axis-portal-api.c - the portal API: the eleven operations a request portal
 * may ask of the daemon, on a listener of their own
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "api/axis-portal-api.h"

#include <libsoup/soup.h>
#include <string.h>

#include "core/axis-proxy.h"
#include "web/axis-access-log.h"
#include "web/axis-login-throttle.h"
#include "web/axis-password.h"
#include "web/axis-web-auth-portal.h"
#include "web/axis-web-limits.h"

G_STATIC_ASSERT(AXIS_PORTAL_KIND_MOVIE == (gint)AXIS_REQUEST_MOVIE);
G_STATIC_ASSERT(AXIS_PORTAL_KIND_SERIES == (gint)AXIS_REQUEST_SERIES);
G_STATIC_ASSERT(AXIS_PORTAL_KIND_BOOK == (gint)AXIS_REQUEST_BOOK);
G_STATIC_ASSERT(AXIS_PORTAL_N_KINDS == AXIS_REQUEST_N_KINDS);
G_STATIC_ASSERT(AXIS_PORTAL_SEASONS_ALL == (gint)AXIS_REQUEST_SEASONS_ALL);
G_STATIC_ASSERT(AXIS_PORTAL_SEASONS_FIRST == (gint)AXIS_REQUEST_SEASONS_FIRST);
G_STATIC_ASSERT(AXIS_PORTAL_SEASONS_LATEST == (gint)AXIS_REQUEST_SEASONS_LATEST);
G_STATIC_ASSERT(AXIS_PORTAL_SEASONS_PICKED == (gint)AXIS_REQUEST_SEASONS_PICKED);
G_STATIC_ASSERT(AXIS_PORTAL_MAX_SEASONS == AXIS_REQUESTS_MAX_SEASONS);
G_STATIC_ASSERT(AXIS_PORTAL_PROOF_LEN == AXIS_TOKEN_LEN);
G_STATIC_ASSERT(AXIS_PORTAL_REQUEST_ID_LEN == AXIS_PUBLIC_ID_LEN);
G_STATIC_ASSERT(AXIS_PORTAL_ART_MAX_BYTES == AXIS_META_ART_MAX_BYTES);

#define GATE_KEY "axis-portal-gate"

/* Wrong tokens: the delays of the worker API's throttle. */
#define THROTTLE_BASE_US    (G_GINT64_CONSTANT(2) * G_USEC_PER_SEC)
#define THROTTLE_MAX_US     (G_GINT64_CONSTANT(15) * 60 * G_USEC_PER_SEC)
#define THROTTLE_FORGET_US  (G_GINT64_CONSTANT(24) * 3600 * G_USEC_PER_SEC)
#define THROTTLE_MAX_KEYS   10000

#define MINUTE_US           (G_GINT64_CONSTANT(60) * G_USEC_PER_SEC)

static const gchar *const operations[AXIS_PORTAL_N_OPS + 1] = {
	"hello", "login", "logout", "whoami", "search", "browse", "title", "art", "request", "requests", "withdraw", NULL
};

const gchar *const *
axis_portal_api_operations(void)
{
	return operations;
}

/* A search kept in memory: the titles it found, by their ids. */
typedef struct
{
	gint64    expires_us;	/* monotonic */
	GArray   *ids;		/* gint64 */
	gboolean  more;
} Cached;

static void
cached_free(gpointer data)
{
	Cached *cached = data;

	g_array_unref(cached->ids);
	g_free(cached);
}

/*
 * A budget of so many operations a minute for each key (a token's id, a
 * person's), in bounded memory: for each key one time, when its budget would
 * be whole again (the generic cell rate algorithm).  @limit operations may
 * come at once, and then one each minute / @limit.  Main loop.
 */
typedef struct
{
	GHashTable *keys;	/* gint64* key -> gint64* the time its budget is whole */
	guint       limit;
} Budget;

static void
budget_init(
	Budget *budget,
	guint   limit
){
	budget->keys = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
	budget->limit = limit;
}

static void
budget_clear(Budget *budget)
{
	g_clear_pointer(&budget->keys, g_hash_table_unref);
}

/* Takes one operation from @key's budget: 0, or how long until it may
 * (and nothing is taken). */
static gint64
budget_take(
	Budget *budget,
	gint64  key,
	gint64  now
){
	gint64 interval = MINUTE_US / budget->limit;
	gint64 tolerance = MINUTE_US - interval;
	gint64 *whole = g_hash_table_lookup(budget->keys, &key);
	gint64 next;

	if (whole == NULL) {
		gint64 *stored = g_new(gint64, 1);

		/* Room: a key whose budget is whole again says nothing, and goes.
		 * While every key is in use a new one waits: the table never grows
		 * past its bound, and no key loses what it has used. */
		if (g_hash_table_size(budget->keys) >= AXIS_PORTAL_BUDGET_MAX_KEYS) {
			GHashTableIter iter;
			gpointer value;

			g_hash_table_iter_init(&iter, budget->keys);
			while (g_hash_table_iter_next(&iter, NULL, &value)) {
				if (*(const gint64 *)value <= now)
					g_hash_table_iter_remove(&iter);
			}
		}
		if (g_hash_table_size(budget->keys) >= AXIS_PORTAL_BUDGET_MAX_KEYS) {
			g_free(stored);
			return interval;
		}
		*stored = key;
		whole = g_new(gint64, 1);
		*whole = now;
		g_hash_table_insert(budget->keys, stored, whole);
	}
	next = MAX(*whole, now);
	if (next - now > tolerance)
		return next - now - tolerance;
	*whole = next + interval;
	return 0;
}

/* Gives back the one operation that budget_take() took from @key in this
 * same turn of the main loop: @key has then spent nothing on it.  (After the
 * security review, F2: a call that a person's own budget refuses costs the
 * token's budget nothing.) */
static void
budget_give_back(
	Budget *budget,
	gint64  key
){
	gint64 *whole = g_hash_table_lookup(budget->keys, &key);

	if (whole != NULL)
		*whole -= MINUTE_US / budget->limit;
}

static gint64
wait_seconds(gint64 wait_us)
{
	return MAX((wait_us + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC, 1);
}

struct _AxisPortalApi
{
	AxisDbPool               *pool;
	AxisWebAuth              *auth;		/* borrowed */
	AxisPortalTokens         *tokens;	/* borrowed */
	AxisRequests             *requests;
	AxisMeta                 *meta;
	AxisDiscover             *discover;	/* nullable */
	AxisLoginThrottle        *by_address;	/* wrong tokens, per client address */
	AxisPortalApiServingFunc  serving;
	gpointer                  serving_data;
	gint64                    time_offset_us;
	gint64                    frozen_us;	/* tests: the clock stopped there; 0: it runs */
	GThreadPool              *threads;	/* the operations' own */
	guint                     pending;	/* requests being handled */
	gint                      book_waits;	/* (atomic) threads that wait for a book's record now */
	gboolean                  stopping;
	/* Every operation's budgets (main loop). */
	Budget                    by_token;
	Budget                    by_person;
	gint64                    token_noted_us;	/* when a refusal by one was last written down */
	gint64                    person_noted_us;
	gint64                    peer_noted_us;	/* and a refusal of an address that is not the portal's */
	/* The search budget (main loop). */
	GQueue                    searches;	/* gint64*: when each search that asked the provider was */
	GHashTable               *searches_by_person;	/* gint64* account -> GQueue* of gint64* */
	/* The searches kept (any thread). */
	GMutex                    cache_lock;
	GHashTable               *cache;	/* (cache_lock) key -> Cached* */
};

/* What the gate found out about a request, for its operation. */
typedef struct
{
	gint64  token;
	gchar  *address;
} Gate;

static void
gate_free(gpointer data)
{
	Gate *gate = data;

	g_free(gate->address);
	g_free(gate);
}

static gint64
now_monotonic(AxisPortalApi *self)
{
	return self->frozen_us != 0 ? self->frozen_us : g_get_monotonic_time() + self->time_offset_us;
}

/* ── Answers ────────────────────────────────────────────────────── */

/* Every answer of this listener: JSON (or a poster), never kept, never a
 * page. */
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
	htmx_response_set_content_type(response, "application/json");
	common_headers(response);
	return response;
}

static HtmxResponse *
refusal(
	guint        status,
	const gchar *word,
	const gchar *message,
	gint64       wait_s
){
	g_autofree gchar *body = axis_portal_error_wait_to_json(word, message, wait_s);
	HtmxResponse *response = json_response(status, body);

	if (wait_s > 0) {
		g_autofree gchar *seconds = g_strdup_printf("%" G_GINT64_FORMAT, wait_s);

		htmx_response_add_header(response, "Retry-After", seconds);
	}
	return response;
}

static HtmxResponse *
busy(void)
{
	return refusal(503, "busy", "the daemon cannot do this now; try again", 5);
}

/* The one answer of a proof that is missing, malformed, unknown or ended. */
static HtmxResponse *
no_proof(void)
{
	return refusal(401, "proof", "a valid session proof is required", 0);
}

/* ── The gate ───────────────────────────────────────────────────── */

static const gchar *
request_header(
	HtmxRequest *request,
	const gchar *name
){
	SoupServerMessage *message = htmx_request_get_message(request);

	return message != NULL ? soup_message_headers_get_one(soup_server_message_get_request_headers(message), name) :
		NULL;
}

/* Whether the body is declared JSON: "application/json", with nothing but a
 * UTF-8 charset after it. */
static gboolean
json_content_type(const gchar *type)
{
	g_autofree gchar *lower = NULL;
	g_autofree gchar *compact = NULL;
	GString *out;
	const gchar *p;

	if (type == NULL)
		return FALSE;
	lower = g_ascii_strdown(type, -1);
	out = g_string_new(NULL);
	for (p = lower; *p != '\0'; p++) {
		if (*p != ' ' && *p != '\t')
			g_string_append_c(out, *p);
	}
	compact = g_string_free(out, FALSE);
	return strcmp(compact, "application/json") == 0 || strcmp(compact, "application/json;charset=utf-8") == 0;
}

static gboolean
under_prefix(const gchar *path)
{
	return path != NULL && g_str_has_prefix(path, AXIS_PORTAL_API_PREFIX);
}

/* See the order in axis-portal-api.h. */
static void
portal_gate(
	HtmxContext        *context,
	HtmxMiddlewareNext  next,
	gpointer            next_data,
	gpointer            user_data
){
	AxisPortalApi *self = user_data;
	HtmxRequest *request = htmx_context_get_request(context);
	SoupServerMessage *message = htmx_request_get_message(request);
	const gchar *path = htmx_request_get_path(request);
	const gchar *peer = message != NULL ? soup_server_message_get_remote_host(message) : NULL;
	g_autofree gchar *address = axis_proxy_address_key(peer != NULL ? peer : "");
	gint64 now = now_monotonic(self);
	const gchar *authorization;
	const gchar *token = NULL;
	AxisPortalOp op;
	GBytes *body;
	gint64 wait;
	gint64 id = 0;
	Gate *gate;

	/* Before anything else, the token included: this listener answers the
	 * portal's addresses (server.portal_peers) and no other.  The address is
	 * the connection's own; no forwarding header is read here.  While the
	 * list is empty nobody is the portal, and everyone is told the same. */
	if (axis_web_auth_portal_peers_none(self->auth)) {
		htmx_context_set_response(context, refusal(503, "portal-peers", "the portal's addresses are not set on the "
			"daemon (server.portal_peers, AXIS_PORTAL_PEERS); until they are, the portal API answers nobody", 0));
		return;
	}
	if (!axis_web_auth_portal_peer_listed(self->auth, peer)) {
		/* Nothing is counted for it and nothing it sent is read: a right
		 * token and a wrong one are answered alike.  Written down once a
		 * minute at most, with the address, which is what the administrator
		 * of a portal that was just set up must list. */
		if (self->peer_noted_us == 0 || now - self->peer_noted_us >= MINUTE_US) {
			self->peer_noted_us = now;
			g_message("portal API: a connection from %s was refused before its token was looked at: that address is "
				"not one of the portal's (server.portal_peers, AXIS_PORTAL_PEERS). If it is your portal's, add it there "
				"and restart Axis; this is said once a minute at most", peer != NULL ? peer : "an unknown address");
		}
		htmx_context_set_response(context, refusal(403, "not-a-portal", "this address is not one of the portal's", 0));
		return;
	}
	/* This listener answers the portal API and nothing else. */
	if (!under_prefix(path)) {
		htmx_context_set_response(context, refusal(404, "not-found", "there is no such address", 0));
		return;
	}
	/* Not while the daemon does not serve, nor while the Requests module is
	 * switched off: then nothing can be asked for, here as on its pages. */
	if (self->stopping || (self->serving != NULL && !self->serving(self->serving_data)) ||
	    !axis_requests_is_on(self->requests)) {
		htmx_context_set_response(context, busy());
		return;
	}
	/* Nothing is taken from an address: not a token, not anything else. */
	if (message == NULL || soup_server_message_get_uri(message) == NULL ||
	    g_uri_get_query(soup_server_message_get_uri(message)) != NULL) {
		htmx_context_set_response(context, refusal(400, "query", "the portal API takes no query string", 0));
		return;
	}

	/* As a list: two Authorization headers join with a comma, which makes
	 * no well-formed token.  The token is looked up first: a valid one is
	 * never held to its address's count of wrong ones, which anyone who
	 * shares the address (a proxy, a gateway) could fill. */
	authorization = soup_message_headers_get_list(soup_server_message_get_request_headers(message), "Authorization");
	if (authorization != NULL && g_ascii_strncasecmp(authorization, "Bearer ", 7) == 0)
		token = authorization + 7;
	if (token == NULL || !axis_portal_tokens_lookup(self->tokens, token, &id)) {
		HtmxResponse *response;

		wait = axis_login_throttle_check(self->by_address, address, now);
		if (wait > 0) {
			htmx_context_set_response(context, refusal(429, "throttled", "too many wrong tokens from this address; "
				"wait", wait_seconds(wait)));
			return;
		}
		response = refusal(401, "unauthorized", "a portal token is required", 0);
		if (token != NULL) {
			axis_login_throttle_fail(self->by_address, address, now);
			/* The token is never written anywhere; the address is. */
			g_message("portal API: a request from %s carried a token that is not a portal's (or is revoked)",
				peer != NULL ? peer : "?");
		}
		htmx_response_add_header(response, "WWW-Authenticate", "Bearer");
		htmx_context_set_response(context, response);
		return;
	}
	/* The access log names the portal by its token's number, never by the
	 * token. */
	{
		g_autofree gchar *caller = g_strdup_printf("portal:%" G_GINT64_FORMAT, id);

		axis_access_log_note(message, NULL, NULL, caller);
	}

	/* The token's budget: every request that presents it, whatever it asks,
	 * so that a portal in the wrong hands cannot keep the daemon busy; but a
	 * call that the person's own budget then refuses gives its share back
	 * (handle_operation()). */
	wait = budget_take(&self->by_token, id, now);
	if (wait > 0) {
		/* Written down once a minute at most: a flood is not a flood of
		 * lines. */
		if (self->token_noted_us == 0 || now - self->token_noted_us >= MINUTE_US) {
			self->token_noted_us = now;
			g_message("portal API: a portal token used its budget of %d operations a minute; its requests are "
				"refused for now", AXIS_PORTAL_TOKEN_OPS_A_MINUTE);
		}
		htmx_context_set_response(context, refusal(429, "token-limit", "too many requests with this token; wait",
			wait_seconds(wait)));
		return;
	}

	/* A browser can never be made to call this: what it would send is
	 * refused even with a valid token. */
	if (request_header(request, "Origin") != NULL || request_header(request, "Sec-Fetch-Site") != NULL ||
	    request_header(request, "Sec-Fetch-Mode") != NULL || request_header(request, "Cookie") != NULL) {
		htmx_context_set_response(context, refusal(403, "forbidden", "the portal API takes no request a browser sends",
			0));
		return;
	}
	if (htmx_request_get_method(request) != HTMX_METHOD_POST) {
		HtmxResponse *response = refusal(405, "method", "the portal API takes POST only", 0);

		htmx_response_add_header(response, "Allow", "POST");
		htmx_context_set_response(context, response);
		return;
	}
	if (!json_content_type(htmx_request_get_content_type(request))) {
		htmx_context_set_response(context, refusal(415, "content-type", "the portal API takes application/json only",
			0));
		return;
	}
	body = htmx_request_get_body_bytes(request);
	if (body != NULL && g_bytes_get_size(body) > AXIS_PORTAL_MAX_REQUEST_BYTES) {
		htmx_context_set_response(context, refusal(413, "too-large", "the body is larger than the portal API takes",
			0));
		return;
	}
	if (!axis_portal_op_from_name(path + strlen(AXIS_PORTAL_API_PREFIX), &op)) {
		htmx_context_set_response(context, refusal(404, "not-found", "there is no such operation", 0));
		return;
	}

	gate = g_new0(Gate, 1);
	gate->token = id;
	gate->address = g_strdup(peer != NULL ? peer : "");
	g_object_set_data_full(G_OBJECT(request), GATE_KEY, gate, gate_free);

	next(context, next_data);
	if (htmx_context_get_response(context) == NULL)
		htmx_context_set_response(context, refusal(404, "not-found", "there is no such operation", 0));
}

/* ── Work off the main loop ─────────────────────────────────────── */

typedef struct
{
	AxisPortalApi     *api;
	GMainContext      *context;	/* where the answer is given */
	AxisPortalOp       op;
	AxisPortalRequest *req;
	gint64             user_id;
	gchar             *user_name;
	HtmxResponse      *deferred;
	gint64             token;
	gchar             *address;
	gboolean           note_token;
	/* The caller said that it knows books, or named one: only then may the
	 * answer.  (`art` cannot say so: it takes a title's number and nothing
	 * else, and its answer is a picture.) */
	gboolean           books;
	/* search: what the memory already holds, for each kind asked. */
	gboolean           asked[AXIS_PORTAL_N_KINDS];
	GArray            *cached[AXIS_PORTAL_N_KINDS];
	gboolean           cached_more[AXIS_PORTAL_N_KINDS];
	/* search: what search_admit() counted (when, and how many questions to the
	 * providers), how many of them were sent, and whether the share refused
	 * one: the refusal gives back what was not sent (main loop, once the
	 * answer is given). */
	gint64             counted_us;
	guint              counted_asks;
	guint              sent;
	gboolean           share_refused;
	/* The answer. */
	guint              status;
	gchar             *body;
	GBytes            *bytes;
	gchar             *content_type;
	gint64             wait_s;
} Work;

/* The kinds of a search, in the order an answer has them; the same numbers as
 * the API's and the requests layer's. */
static const AxisMetaKind meta_kinds[AXIS_PORTAL_N_KINDS] = {
	AXIS_META_KIND_FILM, AXIS_META_KIND_SERIES, AXIS_META_KIND_BOOK
};

static void
work_free(Work *work)
{
	guint k;

	g_clear_object(&work->deferred);
	g_clear_pointer(&work->context, g_main_context_unref);
	axis_portal_request_free(work->req);
	g_free(work->user_name);
	g_free(work->address);
	for (k = 0; k < AXIS_PORTAL_N_KINDS; k++)
		g_clear_pointer(&work->cached[k], g_array_unref);
	g_free(work->body);
	g_clear_pointer(&work->bytes, g_bytes_unref);
	g_free(work->content_type);
	g_free(work);
}

static void
reply_json(
	Work  *work,
	guint  status,
	gchar *body
){
	g_free(work->body);
	work->status = status;
	work->body = body;
}

static void
reply_error(
	Work        *work,
	guint        status,
	const gchar *word,
	const gchar *message,
	gint64       wait_s
){
	work->wait_s = wait_s;
	reply_json(work, status, axis_portal_error_wait_to_json(word, message, wait_s));
}

/* A failure of the database or of a layer: logged here, never said. */
static void
reply_busy(
	Work         *work,
	const GError *error
){
	g_warning("portal API: %s could not be answered: %s", axis_portal_op_name(work->op),
		error != NULL ? error->message : "?");
	reply_error(work, 503, "busy", "the daemon cannot do this now; try again", 5);
}

static void
reply_not_found(Work *work)
{
	reply_error(work, 404, "not-found", "there is no such thing", 0);
}

/* How long until the calendar day ends, in seconds (at least one). */
static gint64
until_tomorrow(void)
{
	g_autoptr(GTimeZone) zone = g_time_zone_new_local();
	gint64 now = g_get_real_time();
	gint64 start = 0;
	gint64 end = 0;

	axis_request_window_bounds(zone, now, AXIS_REQUEST_WINDOW_DAY, &start, &end);
	return MAX((end - now + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC, 1);
}

/* The answer to a refusal of the requests layer.  Its message is the layer's
 * own words and holds nothing that was posted. */
static void
reply_requests_error(
	Work         *work,
	const GError *error
){
	AxisRequestQuota quota;

	if (error == NULL || error->domain != AXIS_REQUESTS_ERROR) {
		reply_busy(work, error);
		return;
	}
	switch (error->code) {
	case AXIS_REQUESTS_ERROR_NOT_FOUND:
		reply_not_found(work);
		break;
	case AXIS_REQUESTS_ERROR_INVALID:
		reply_error(work, 422, "invalid", error->message, 0);
		break;
	case AXIS_REQUESTS_ERROR_QUOTA:
		/* Until the person's window ends. */
		memset(&quota, 0, sizeof(quota));
		if (!axis_requests_get_quota(work->api->requests, work->user_id, &quota, NULL))
			quota.end_us = 0;
		reply_error(work, 429, "quota", error->message,
			MAX((quota.end_us - g_get_real_time()) / G_USEC_PER_SEC, 1));
		break;
	case AXIS_REQUESTS_ERROR_TOO_MANY:
		reply_error(work, 429, "too-many", error->message, 3600);
		break;
	case AXIS_REQUESTS_ERROR_PORTAL_FULL:
		reply_error(work, 429, "portal-limit", error->message, until_tomorrow());
		break;
	case AXIS_REQUESTS_ERROR_PORTAL_SHARE:
		reply_error(work, 429, "portal-share", error->message, until_tomorrow());
		break;
	case AXIS_REQUESTS_ERROR_KIND_OFF:
		/* A book's number while Books is off is a number never given. */
		if (work->op == AXIS_PORTAL_REQUEST && work->req->kind == AXIS_PORTAL_KIND_BOOK)
			reply_not_found(work);
		else
			reply_error(work, 409, "kind-off", error->message, 0);
		break;
	case AXIS_REQUESTS_ERROR_CLOSED:
		reply_error(work, 409, "closed", error->message, 0);
		break;
	case AXIS_REQUESTS_ERROR_DECIDED:
		reply_error(work, 409, "decided", error->message, 0);
		break;
	default:
		reply_error(work, 409, "refused", "the request cannot be made", 0);
		break;
	}
}

/* ── What an answer says of a title and of a request ────────────── */

/* Of a title that title_shown() lets into an answer: never of another. */
static const gchar *
kind_name(AxisMetaKind kind)
{
	switch (kind) {
	case AXIS_META_KIND_FILM:
		return "movie";
	case AXIS_META_KIND_SERIES:
		return "series";
	case AXIS_META_KIND_BOOK:
		return "book";
	default:
		g_return_val_if_reached("");
	}
}

/* A title's (or a season's) one state, in the API's words. */
static const gchar *
title_state_name(AxisRequestState state)
{
	switch (state) {
	case AXIS_REQUEST_STATE_AVAILABLE:
		return "available";
	case AXIS_REQUEST_STATE_PARTLY:
		return "partly_available";
	case AXIS_REQUEST_STATE_DOWNLOADING:
		return "downloading";
	case AXIS_REQUEST_STATE_APPROVED:
	case AXIS_REQUEST_STATE_FAILED:
		return "approved";
	case AXIS_REQUEST_STATE_REQUESTED:
		return "requested";
	case AXIS_REQUEST_STATE_DECLINED:
		return "declined";
	case AXIS_REQUEST_STATE_CLOSED:
		return "closed";
	default:
		return "open";
	}
}

/* A request's one state, and the cause of a failed one (%NULL: none). */
static const gchar *
request_state_name(
	const AxisRequestInfo  *info,
	const gchar           **cause
){
	*cause = NULL;
	switch (info->state) {
	case AXIS_REQUEST_STATE_REQUESTED:
		return "waiting";
	case AXIS_REQUEST_STATE_APPROVED:
		return "approved";
	case AXIS_REQUEST_STATE_DOWNLOADING:
		return "downloading";
	case AXIS_REQUEST_STATE_PARTLY:
		return "partly_available";
	case AXIS_REQUEST_STATE_AVAILABLE:
		return "available";
	case AXIS_REQUEST_STATE_DECLINED:
		return "declined";
	case AXIS_REQUEST_STATE_FAILED:
		*cause = info->cause == AXIS_REQUEST_CAUSE_DOWNLOAD_FAILED ? "download_failed" :
			info->cause == AXIS_REQUEST_CAUSE_NEEDS_ADMIN ? "needs_admin" : "not_added";
		return "failed";
	case AXIS_REQUEST_STATE_REMOVED:
		/* Its title was added and then removed from Axis: the fourth of the
		 * fixed causes. */
		*cause = "removed";
		return "failed";
	default:
		return "withdrawn";
	}
}

/* (home-release-date.)  A movie or a book not out yet, in the API's words:
 * from which day Axis looks for it, and why that day.  @precision: how much of
 * a book's day its provider gives; a movie's is a day. */
static void
fill_looks(
	AxisRequestOut          out,
	const gchar            *looks_from,
	AxisMetaDatePrecision   precision,
	AxisPortalLooks        *looks
){
	looks->from = NULL;
	looks->by = NULL;
	looks->known = precision == AXIS_META_DATE_YEAR ? strlen("YYYY") : precision == AXIS_META_DATE_MONTH ?
		strlen("YYYY-MM") : 0;
	switch (out) {
	case AXIS_REQUEST_OUT_HOME:
		looks->by = "home";
		break;
	case AXIS_REQUEST_OUT_CINEMA:
		looks->by = "cinema";
		break;
	case AXIS_REQUEST_OUT_RELEASE:
		looks->by = "release";
		break;
	case AXIS_REQUEST_OUT_UNKNOWN:
		looks->by = "none";
		looks->from = "";
		return;
	default:
		return;
	}
	looks->from = looks_from;
}

/* "{1,2,3}" of gint64 values. */
static gchar *
id_array_text(const GArray *ids)
{
	GString *text = g_string_new("{");
	guint i;

	for (i = 0; i < ids->len; i++)
		g_string_append_printf(text, "%s%" G_GINT64_FORMAT, i > 0 ? "," : "", g_array_index(ids, gint64, i));
	g_string_append_c(text, '}');
	return g_string_free(text, FALSE);
}

/* What an answer says of a book beside its stored record: its authors and the
 * first of its series, each as one text. */
typedef struct
{
	GPtrArray *names;	/* utf8: the authors, one more than are named at most */
	gchar     *authors;
	gchar     *series;
} BookTexts;

static void
book_texts_free(gpointer data)
{
	BookTexts *texts = data;

	g_ptr_array_unref(texts->names);
	g_free(texts->authors);
	g_free(texts->series);
	g_free(texts);
}

/* The texts of @ids (books alone; none asks nothing), by title id. */
static gboolean
load_book_texts(
	AxisPortalApi  *self,
	const GArray   *ids,
	GHashTable    **all,
	GError        **error
){
	g_autofree gchar *array = id_array_text(ids);
	g_autoptr(AxisDbResult) authors = NULL;
	g_autoptr(AxisDbResult) series = NULL;
	const gchar *params[] = { array };
	GHashTableIter iter;
	gpointer value;
	guint i;

	*all = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, book_texts_free);
	if (ids->len == 0)
		return TRUE;
	for (i = 0; i < ids->len; i++) {
		gint64 *key = g_new(gint64, 1);
		BookTexts *texts = g_new0(BookTexts, 1);

		*key = g_array_index(ids, gint64, i);
		texts->names = g_ptr_array_new_with_free_func(g_free);
		g_hash_table_replace(*all, key, texts);
	}
	if (!axis_db_pool_exec(self->pool, "SELECT c.title_id, a.name FROM meta_book_credit c JOIN meta_book_author a"
	        " ON a.id = c.author_id WHERE c.title_id = ANY ($1::bigint[]) AND c.role = 'author'"
	        " ORDER BY c.title_id, c.position", 1, params, &authors, error) ||
	    !axis_db_pool_exec(self->pool, "SELECT DISTINCT ON (m.title_id) m.title_id, s.name, m.position"
	        " FROM meta_book_series_member m JOIN meta_book_series s ON s.id = m.series_id"
	        " WHERE m.title_id = ANY ($1::bigint[]) ORDER BY m.title_id, m.main DESC, s.name, s.id", 1, params, &series,
	        error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(authors); i++) {
		BookTexts *texts;
		gint64 id = 0;

		axis_db_result_get_int64(authors, i, 0, &id);
		texts = g_hash_table_lookup(*all, &id);
		if (texts != NULL && texts->names->len <= AXIS_PORTAL_BOOK_MAX_AUTHORS)
			g_ptr_array_add(texts->names, g_strdup(axis_db_result_get_text(authors, i, 1)));
	}
	for (i = 0; i < axis_db_result_get_n_rows(series); i++) {
		const gchar *place = axis_db_result_get_text(series, i, 2);
		BookTexts *texts;
		gint64 id = 0;

		axis_db_result_get_int64(series, i, 0, &id);
		texts = g_hash_table_lookup(*all, &id);
		if (texts == NULL)
			continue;
		/* "Saltmere Cycle, book 3", as Axis's own page of the title says it. */
		texts->series = place != NULL && place[0] != '\0' ? g_strdup_printf("%s, %s %s",
			axis_db_result_get_text(series, i, 1), strchr(place, '-') != NULL ? "books" : "book", place) :
			g_strdup(axis_db_result_get_text(series, i, 1));
	}
	g_hash_table_iter_init(&iter, *all);
	while (g_hash_table_iter_next(&iter, NULL, &value)) {
		BookTexts *texts = value;

		texts->authors = axis_portal_authors_text(texts->names);
	}
	return TRUE;
}

/* @texts: (nullable): of the books among the answer's requests
 * (load_book_texts()). */
static void
fill_view(
	const AxisRequestInfo *info,
	gint64                 viewer,
	GHashTable            *texts,
	AxisPortalRequestView *view
){
	const BookTexts *of_book = texts != NULL ? g_hash_table_lookup(texts, &info->title_id) : NULL;

	memset(view, 0, sizeof(*view));
	view->id = info->public_id;
	view->title = info->title_id;
	view->kind = axis_request_kind_name(info->kind);
	view->name = info->title;
	view->year = info->year;
	view->seasons = info->seasons != NULL ? (const gint *)(gpointer)info->seasons->data : NULL;
	view->n_seasons = info->seasons != NULL ? info->seasons->len : 0;
	view->state = request_state_name(info, &view->cause);
	view->counts = info->kind == AXIS_REQUEST_SERIES;
	view->have = info->have;
	view->of = info->aired;
	/* A decline's reason is the administrator's own words, for the person
	 * who asked and for followers: the lists here hold no other request. */
	if (info->state == AXIS_REQUEST_STATE_DECLINED)
		view->reason = info->decline_reason;
	view->mine = info->requested_by == viewer ? "made" : "followed";
	/* (Not of a book that an administrator stopped: Axis looks for it on no
	 * day.) */
	if (info->kind != AXIS_REQUEST_SERIES && info->state == AXIS_REQUEST_STATE_APPROVED && !info->stopped)
		fill_looks(info->out, info->looks_from, info->looks_precision, &view->looks);
	view->book = info->kind == AXIS_REQUEST_BOOK;
	view->authors = of_book != NULL ? of_book->authors : NULL;
	view->asked_at = info->created_us / G_USEC_PER_SEC;
	view->changed_at = (info->decided_us != 0 ? info->decided_us : info->created_us) / G_USEC_PER_SEC;
	/* A follower is told when they asked (began to follow), and of a change
	 * no time before that: not when the person who made it asked, nor when
	 * it was approved before they followed (after the security review,
	 * F4). */
	if (info->requested_by != viewer && info->followed_us != 0) {
		view->asked_at = info->followed_us / G_USEC_PER_SEC;
		view->changed_at = MAX(view->changed_at, view->asked_at);
	}
}

/* The requests of an answer that are for books, for load_book_texts(). */
static gboolean
load_request_texts(
	AxisPortalApi    *self,
	const GPtrArray  *requests,
	GHashTable      **texts,
	GError          **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	guint i;

	for (i = 0; i < requests->len; i++) {
		const AxisRequestInfo *info = g_ptr_array_index(requests, i);

		if (info->kind == AXIS_REQUEST_BOOK)
			g_array_append_val(ids, info->title_id);
	}
	return load_book_texts(self, ids, texts, error);
}

/* @books: the answer may speak of books. */
static void
write_quota(
	AxisPortalWriter       *w,
	const AxisRequestQuota *quota,
	gboolean                books
){
	AxisPortalAllowance movies;
	AxisPortalAllowance seasons;
	AxisPortalAllowance of_books;

	movies.limit = quota->movies.limit;
	movies.left = quota->movies.left;
	movies.window_ends = quota->end_us / G_USEC_PER_SEC;
	seasons.limit = quota->seasons.limit;
	seasons.left = quota->seasons.left;
	seasons.window_ends = quota->end_us / G_USEC_PER_SEC;
	axis_portal_write_allowance(w, "movies", &movies);
	axis_portal_write_allowance(w, "seasons", &seasons);
	if (books) {
		of_books.limit = quota->books.limit;
		of_books.left = quota->books.left;
		of_books.window_ends = quota->end_us / G_USEC_PER_SEC;
		axis_portal_write_allowance(w, "books", &of_books);
	}
}

/* The ids of @sql's first column, for the one parameter @ids, as a set. */
static gboolean
id_set(
	AxisPortalApi  *self,
	const gchar    *sql,
	const GArray   *ids,
	GHashTable    **set,
	GError        **error
){
	g_autofree gchar *array = id_array_text(ids);
	g_autoptr(AxisDbResult) result = NULL;
	const gchar *params[] = { array };
	guint i;

	*set = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
	if (ids->len == 0)
		return TRUE;
	if (!axis_db_pool_exec(self->pool, sql, 1, params, &result, error))
		return FALSE;
	for (i = 0; i < axis_db_result_get_n_rows(result); i++) {
		gint64 *id = g_new0(gint64, 1);

		axis_db_result_get_int64(result, i, 0, id);
		g_hash_table_add(*set, id);
	}
	return TRUE;
}

/*
 * Which of @ids are titles their provider marks as adult, or whose mark is
 * not known yet (stored before migration 0084, or from no provider's answer):
 * none of them is ever in an answer, however it came to be stored and
 * whatever the search's own setting says.  Read from the record itself, here,
 * for every answer.
 */
static gboolean
adult_titles(
	AxisPortalApi  *self,
	const GArray   *ids,
	GHashTable    **adult,
	GError        **error
){
	return id_set(self, "SELECT id FROM meta_title WHERE id = ANY ($1::bigint[]) AND adult IS NOT FALSE", ids, adult,
		error);
}

/* Whether a stored title may be in @work's answer at all: its mark is known
 * and says not adult, its kind can be asked for now, and a book only for a
 * caller that knows books. */
static gboolean
title_shown(
	Work                *work,
	const AxisMetaTitle *title
){
	AxisRequests *requests = work->api->requests;

	if (title->adult || !title->adult_known)
		return FALSE;
	switch (title->kind) {
	case AXIS_META_KIND_FILM:
		return axis_requests_kind_on(requests, AXIS_REQUEST_MOVIE);
	case AXIS_META_KIND_SERIES:
		return axis_requests_kind_on(requests, AXIS_REQUEST_SERIES);
	case AXIS_META_KIND_BOOK:
		return work->books && axis_requests_kind_on(requests, AXIS_REQUEST_BOOK);
	default:
		return FALSE;
	}
}

/*
 * Whether @provider keeps its pictures behind a redirect to other hosts (Open
 * Library's covers are at the Internet Archive).  What a portal starts follows
 * no redirect (add-books-module, rule P16): such a picture is never fetched
 * for a portal's answer, and is in one once Axis holds it, from its own pages
 * or from a book that was added.
 */
static gboolean
behind_redirect(
	AxisMeta    *meta,
	const gchar *provider
){
	guint i;

	for (i = 0; i < axis_meta_n_providers(meta); i++) {
		const AxisMetaProviderInfo *info = axis_meta_provider_at(meta, i);

		if (g_strcmp0(info->name, provider) == 0)
			return info->image_hosts != NULL && info->image_hosts[0] != NULL;
	}
	return FALSE;
}

/* How long an answer with titles waits for posters being fetched: at most
 * POSTER_WAIT_ROUNDS times POSTER_WAIT_ROUND_US, 1.5 seconds, and no longer
 * than POSTER_WAIT_IDLE_ROUNDS rounds without one more arriving. */
#define POSTER_WAIT_ROUNDS   15
#define POSTER_WAIT_ROUND_US 100000
#define POSTER_WAIT_IDLE_ROUNDS 5

/*
 * Writes @titles (stored records, borrowed) as "titles", or with @single the
 * one title as "title", with its seasons when it is a series.  Titles marked
 * as adult are left out; *@written says how many were written.
 */
static gboolean
write_titles(
	Work              *work,
	AxisPortalWriter  *w,
	GPtrArray         *titles,
	gboolean           single,
	guint             *written,
	GError           **error
){
	AxisPortalApi *self = work->api;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GArray) books = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GHashTable) states = NULL;
	g_autoptr(GHashTable) adult = NULL;
	g_autoptr(GHashTable) requesters = NULL;
	g_autoptr(GHashTable) texts = NULL;
	g_autoptr(GPtrArray) record_seasons = NULL;
	g_autofree const gchar **providers = g_new0(const gchar *, titles->len + 1);
	g_autofree const gchar **refs = g_new0(const gchar *, titles->len + 1);
	g_autofree const gchar **fetched = g_new0(const gchar *, titles->len + 1);	/* those that may be fetched */
	g_autofree gchar **hashes = g_new0(gchar *, titles->len + 1);
	g_autofree AxisPortalTitle *out = g_new0(AxisPortalTitle, titles->len + 1);
	g_autofree AxisPortalSeason *seasons = NULL;
	gboolean show_who = axis_requests_show_who(self->requests);
	gboolean held_only = FALSE;
	guint n = 0;
	guint i;

	*written = 0;
	for (i = 0; i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);

		g_array_append_val(ids, title->id);
		if (title->kind == AXIS_META_KIND_BOOK)
			g_array_append_val(books, title->id);
		/* (A book's cover can be another provider's than its record.) */
		providers[i] = axis_meta_title_poster_provider(title);
		refs[i] = title->poster_ref;
		if (title->kind == AXIS_META_KIND_BOOK && behind_redirect(self->meta, providers[i]))
			held_only = held_only || refs[i] != NULL;
		else
			fetched[i] = refs[i];
	}
	if (!adult_titles(self, ids, &adult, error) || !load_book_texts(self, books, &texts, error) ||
	    !axis_requests_title_states(self->requests, ids, &states, error))
		return FALSE;
	/* Whose names an answer may carry: a requester's only.  The name of an
	 * account that can log in to the engine's interface (an ordinary user's,
	 * an administrator's) is never handed to the portal. */
	if (show_who) {
		g_autoptr(GArray) makers = g_array_new(FALSE, FALSE, sizeof(gint64));
		GHashTableIter iter;
		gpointer value;

		g_hash_table_iter_init(&iter, states);
		while (g_hash_table_iter_next(&iter, NULL, &value)) {
			const AxisRequestTitleState *state = value;

			if (state->asked_by_id != 0)
				g_array_append_val(makers, state->asked_by_id);
		}
		if (!id_set(self, "SELECT id FROM app_user WHERE id = ANY ($1::bigint[]) AND role = 'requester'", makers,
		            &requesters, error))
			return FALSE;
	}
	/* Each title's poster.  One the daemon does not hold is asked for from
	 * the title's provider, in the background, and waited for a short while,
	 * so that a search shows pictures the first time: the reference is the
	 * provider's own, from the record the daemon stored, never a value of
	 * the portal's, so what is fetched is that provider's picture of a title
	 * the search or the list already brought, and nothing else.  A poster
	 * that is stored, or that was refused lately, is not asked for again
	 * (axis_meta_artwork_find_many()); what has not come in time is shown
	 * the next time. */
	if (titles->len > 0) {
		guint round;

		axis_meta_artwork_find_many(self->meta, providers, fetched, titles->len, AXIS_META_ART_POSTER_SMALL, TRUE, hashes);
		guint before = G_MAXUINT;
		guint idle = 0;

		for (round = 0; round < POSTER_WAIT_ROUNDS; round++) {
			guint missing = 0;

			for (i = 0; i < titles->len; i++)
				missing += fetched[i] != NULL && hashes[i] == NULL ? 1 : 0;
			/* None to wait for, or none came for a while (a provider that
			 * has no such picture, or is slow): the answer does not wait. */
			idle = missing < before ? 0 : idle + 1;
			before = missing;
			if (missing == 0 || idle >= POSTER_WAIT_IDLE_ROUNDS)
				break;
			g_usleep(POSTER_WAIT_ROUND_US);
			for (i = 0; i < titles->len; i++)
				g_clear_pointer(&hashes[i], g_free);
			axis_meta_artwork_find_many(self->meta, providers, fetched, titles->len, AXIS_META_ART_POSTER_SMALL, FALSE,
				hashes);
		}
		/* And those that are only ever looked for. */
		if (held_only) {
			for (i = 0; i < titles->len; i++)
				g_clear_pointer(&hashes[i], g_free);
			axis_meta_artwork_find_many(self->meta, providers, refs, titles->len, AXIS_META_ART_POSTER_SMALL, FALSE,
				hashes);
		}
	}

	for (i = 0; i < titles->len; i++) {
		const AxisMetaTitle *title = g_ptr_array_index(titles, i);
		const AxisRequestTitleState *state = g_hash_table_lookup(states, &title->id);
		AxisRequestTitleView view;
		AxisPortalTitle *item;

		/* Marked, not known, or of a kind that cannot be asked for: as if
		 * it did not exist. */
		if (g_hash_table_contains(adult, &title->id) || !title_shown(work, title))
			continue;
		item = &out[n++];
		item->id = title->id;
		item->kind = kind_name(title->kind);
		item->name = title->title;
		item->year = title->year;
		item->overview = title->overview != NULL ? title->overview : "";
		item->has_poster = hashes[i] != NULL;
		item->state = title_state_name(state != NULL ? state->state : AXIS_REQUEST_STATE_CAN);
		/* A name only while the setting shows names to everyone who asks
		 * (with it off, no answer carries one), and only a requester's. */
		if (state != NULL && show_who && requesters != NULL &&
		    g_hash_table_contains(requesters, &state->asked_by_id)) {
			axis_request_title_view(state, work->user_id, FALSE, TRUE, &view);
			item->asked_by = view.asked_by;
		}
		/* Its own page: a movie or a book not out yet says from when Axis
		 * looks for it, before anyone asks. */
		if (single && title->kind != AXIS_META_KIND_SERIES && state != NULL)
			fill_looks(state->out, state->looks_from, state->looks_precision, &item->looks);
		if (title->kind == AXIS_META_KIND_BOOK) {
			const BookTexts *of_book = g_hash_table_lookup(texts, &title->id);

			item->book = TRUE;
			item->subtitle = title->book != NULL ? title->book->subtitle : NULL;
			item->authors = of_book != NULL ? of_book->authors : NULL;
			item->series = of_book != NULL ? of_book->series : NULL;
			item->holds = title->book == NULL ? NULL : title->book->compilation ? "several" : title->book->partial ?
				"part" : NULL;
		}
		if (single && title->kind == AXIS_META_KIND_SERIES) {
			g_autofree gchar *shown = NULL;
			guint k;
			guint j;

			if (!axis_meta_load_source_seasons(self->meta, title->id, NULL, &shown, NULL, NULL, &record_seasons, error))
				goto fail;
			item->with_seasons = TRUE;
			if (state != NULL && state->seasons != NULL) {
				seasons = g_new0(AxisPortalSeason, state->seasons->len + 1);
				for (k = 0; k < state->seasons->len; k++) {
					const AxisRequestSeasonState *s = &g_array_index(state->seasons, AxisRequestSeasonState, k);

					seasons[k].number = s->season;
					seasons[k].aired = (gint)s->aired;
					seasons[k].state = title_state_name(s->state);
					for (j = 0; record_seasons != NULL && j < record_seasons->len; j++) {
						const AxisMetaSeason *record = g_ptr_array_index(record_seasons, j);

						if (record->number == s->season)
							seasons[k].episodes = MAX(record->episode_count, 0);
					}
				}
				item->seasons = seasons;
				item->n_seasons = state->seasons->len;
			}
		}
	}
	if (single) {
		if (n > 0)
			axis_portal_write_title(w, "title", &out[0]);
	} else {
		axis_portal_write_titles(w, "titles", out, n);
	}
	*written = n;
	for (i = 0; i < titles->len; i++)
		g_free(hashes[i]);
	return TRUE;

fail:
	for (i = 0; i < titles->len; i++)
		g_free(hashes[i]);
	return FALSE;
}

/* The stored record of title @id, or %NULL when there is none (*@error set
 * only for a failure). */
static AxisMetaTitle *
load_title(
	AxisPortalApi  *self,
	gint64          id,
	GError        **error
){
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GPtrArray) titles = NULL;
	AxisMetaTitle *title;

	g_array_append_val(ids, id);
	if (!axis_meta_load_titles(self->meta, ids, &titles, error) || titles == NULL || titles->len == 0)
		return NULL;
	title = g_ptr_array_steal_index(titles, 0);
	return title;
}

/* ── The operations (worker threads) ────────────────────────────── */

/* The first provider that serves @kind and is able to answer (has its key),
 * as the engine's own search chooses it. */
static const AxisMetaProviderInfo *
ready_provider(
	AxisMeta     *meta,
	AxisMetaKind  kind
){
	const AxisMetaProviderInfo *found = NULL;
	guint i;

	for (i = 0; found == NULL && i < axis_meta_n_providers(meta); i++) {
		AxisMetaProviderStatus status;

		axis_meta_provider_status(meta, i, &status);
		if ((status.info->kinds & AXIS_META_KIND_BIT(kind)) != 0 && !status.info->secondary &&
		    axis_meta_provider_ready(&status))
			found = status.info;
		axis_meta_provider_status_clear(&status);
	}
	return found;
}

static void
op_hello(Work *work)
{
	AxisPortalApi *self = work->api;
	AxisPortalWriter *w = axis_portal_writer_new();
	const gchar *kinds[AXIS_PORTAL_N_KINDS + 1] = { NULL };
	const gchar *lists[AXIS_META_N_LISTS + 1];
	guint n_kinds = 0;
	guint n_lists = 0;
	guint k;

	memset(lists, 0, sizeof(lists));
	for (k = 0; k < AXIS_PORTAL_N_KINDS; k++) {
		AxisRequestKind kind = (AxisRequestKind)k;
		AxisMetaKind meta_kind = meta_kinds[k];
		const AxisMetaProviderInfo *provider;
		AxisMetaList offered[AXIS_META_N_LISTS];
		guint n;
		guint i;
		guint j;

		if (!axis_requests_kind_on(self->requests, kind) || (kind == AXIS_REQUEST_BOOK && !work->books))
			continue;
		kinds[n_kinds++] = axis_request_kind_name(kind);
		/* (There are no lists of books to browse, whatever is stored.) */
		if (kind == AXIS_REQUEST_BOOK)
			continue;
		provider = self->discover != NULL ? axis_discover_provider(self->discover, meta_kind, NULL) : NULL;
		n = provider != NULL ? axis_discover_lists(provider, meta_kind, offered) : 0;
		for (i = 0; i < n; i++) {
			const gchar *name = axis_meta_list_to_string(offered[i]);
			gboolean known = FALSE;

			/* What is recommended is worked out from what the library
			 * holds: not a list for people who only ask. */
			if (offered[i] == AXIS_META_LIST_RECOMMENDED || name == NULL)
				continue;
			for (j = 0; j < n_lists; j++)
				known = known || strcmp(lists[j], name) == 0;
			if (!known && n_lists < AXIS_META_N_LISTS)
				lists[n_lists++] = name;
		}
	}
	axis_portal_write_int(w, "protocol", AXIS_PORTAL_PROTOCOL);
	axis_portal_write_strings(w, "kinds", kinds);
	axis_portal_write_strings(w, "lists", lists);
	axis_portal_write_boolean(w, "show_names", axis_requests_show_who(self->requests));
	reply_json(work, 200, axis_portal_writer_finish(w));
}

static void
op_whoami(Work *work)
{
	g_autoptr(GError) error = NULL;
	AxisRequestQuota quota;
	AxisPortalWriter *w;

	if (!axis_requests_get_quota(work->api->requests, work->user_id, &quota, &error)) {
		/* The account went between the proof's check and this: no one. */
		if (g_error_matches(error, AXIS_REQUESTS_ERROR, AXIS_REQUESTS_ERROR_NOT_FOUND))
			reply_error(work, 401, "proof", "a valid session proof is required", 0);
		else
			reply_busy(work, error);
		return;
	}
	w = axis_portal_writer_new();
	axis_portal_write_string(w, "name", work->user_name);
	write_quota(w, &quota, work->books && axis_requests_kind_on(work->api->requests, AXIS_REQUEST_BOOK));
	reply_json(work, 200, axis_portal_writer_finish(w));
}

/* The key a search is kept under: its kind, its page and what was typed, as
 * the metadata layer compares searches. */
static gchar *
cache_key(
	guint        kind,
	guint        page,
	const gchar *query
){
	g_autofree gchar *folded = axis_meta_query_key(query);

	return folded != NULL ? g_strdup_printf("%u|%u|%s", kind, page, folded) : NULL;
}

static void
cache_put(
	AxisPortalApi *self,
	gchar         *key,
	GArray        *ids,
	gboolean       more
){
	Cached *cached = g_new0(Cached, 1);
	gint64 now = now_monotonic(self);

	cached->expires_us = now + (gint64)AXIS_PORTAL_SEARCH_CACHE_S * G_USEC_PER_SEC;
	cached->ids = g_array_ref(ids);
	cached->more = more;
	g_mutex_lock(&self->cache_lock);
	/* Bounded: what has ended goes first, then everything. */
	if (g_hash_table_size(self->cache) >= AXIS_PORTAL_SEARCH_CACHE_MAX) {
		GHashTableIter iter;
		gpointer value;

		g_hash_table_iter_init(&iter, self->cache);
		while (g_hash_table_iter_next(&iter, NULL, &value)) {
			if (((const Cached *)value)->expires_us <= now)
				g_hash_table_iter_remove(&iter);
		}
		if (g_hash_table_size(self->cache) >= AXIS_PORTAL_SEARCH_CACHE_MAX)
			g_hash_table_remove_all(self->cache);
	}
	g_hash_table_replace(self->cache, key, cached);
	g_mutex_unlock(&self->cache_lock);
}

/* What the memory holds of a search, or %NULL. */
static GArray *
cache_get(
	AxisPortalApi *self,
	const gchar   *key,
	gboolean      *more
){
	GArray *ids = NULL;
	const Cached *cached;

	g_mutex_lock(&self->cache_lock);
	cached = g_hash_table_lookup(self->cache, key);
	if (cached != NULL && cached->expires_us > now_monotonic(self)) {
		ids = g_array_ref(cached->ids);
		*more = cached->more;
	}
	g_mutex_unlock(&self->cache_lock);
	return ids;
}

/* Asks @provider for the search of @work, in the name of the person who asks:
 * a search of books is held to their share of look-ups, whatever provider
 * would answer.  A provider of books that a person signs in to (Hardcover) and
 * that did not answer gives way to the next one, as in Axis's own search; one
 * that was not asked because the share is used up does not. */
static gboolean
ask_provider(
	Work                        *work,
	const AxisMetaProviderInfo  *provider,
	AxisMetaKind                 kind,
	AxisMetaSearchAnswer        *answer,
	GError                     **error
){
	AxisMeta *meta = work->api->meta;
	const AxisMetaProviderInfo *next;
	AxisMetaSearchAnswer other;

	memset(answer, 0, sizeof(*answer));
	if (!axis_meta_search_page_for(meta, work->user_id, provider->name, kind, work->req->query, 0, work->req->page,
	        AXIS_META_DEFAULT_WAIT_MS, answer, error))
		return FALSE;
	if (kind != AXIS_META_KIND_BOOK || !answer->saved || answer->held || provider->signin == NULL)
		return TRUE;
	next = axis_meta_provider_for_kind(meta, kind, provider);
	memset(&other, 0, sizeof(other));
	if (next != NULL && axis_meta_search_page_for(meta, work->user_id, next->name, kind, work->req->query, 0,
	        work->req->page, AXIS_META_DEFAULT_WAIT_MS, &other, NULL)) {
		axis_meta_search_answer_clear(answer);
		*answer = other;
	}
	return TRUE;
}

static void
op_search(Work *work)
{
	AxisPortalApi *self = work->api;
	g_autoptr(GPtrArray) all = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(GError) error = NULL;
	AxisPortalWriter *w;
	gboolean stale = FALSE;
	gboolean more = FALSE;
	guint written = 0;
	guint k;

	for (k = 0; k < AXIS_PORTAL_N_KINDS; k++) {
		AxisMetaKind kind = meta_kinds[k];
		const AxisMetaProviderInfo *provider;
		AxisMetaSearchAnswer answer;
		g_autoptr(GArray) ids = NULL;
		gboolean another = FALSE;
		guint i;

		if (!work->asked[k])
			continue;
		/* Asked within the last ten minutes, by anyone: from the store. */
		if (work->cached[k] != NULL) {
			g_autoptr(GPtrArray) titles = NULL;

			if (!axis_meta_load_titles(self->meta, work->cached[k], &titles, &error)) {
				reply_busy(work, error);
				return;
			}
			more = more || work->cached_more[k];
			while (titles != NULL && titles->len > 0)
				g_ptr_array_add(all, g_ptr_array_steal_index(titles, 0));
			continue;
		}
		provider = ready_provider(self->meta, kind);
		if (provider == NULL) {
			stale = TRUE;
			continue;
		}
		if (!ask_provider(work, provider, kind, &answer, &error)) {
			if (g_error_matches(error, AXIS_META_ERROR, AXIS_META_ERROR_INVALID)) {
				reply_error(work, 422, "invalid", "there is nothing to look for in the query", 0);
			} else {
				reply_busy(work, error);
			}
			return;
		}
		/* Nothing was sent: the person, or all of them together, have used
		 * their share of look-ups of books.  (What this call counts of the
		 * search budgets is given back when the answer is given.) */
		if (answer.held) {
			axis_meta_search_answer_clear(&answer);
			work->share_refused = TRUE;
			reply_error(work, 429, "books-limit", "too many look-ups of books; wait",
				wait_seconds(axis_meta_share_wait_for_search(self->meta, work->user_id)));
			return;
		}
		work->sent++;
		ids = g_array_new(FALSE, FALSE, sizeof(gint64));
		for (i = 0; answer.titles != NULL && i < answer.titles->len; i++)
			g_array_append_val(ids, ((const AxisMetaTitle *)g_ptr_array_index(answer.titles, i))->id);
		/* Whether there is a second page: a provider of books says so. */
		another = work->req->page == 1 && (kind == AXIS_META_KIND_BOOK ? answer.more :
			ids->len >= AXIS_PORTAL_TITLES_A_PAGE);
		/* The provider did not answer: what was saved before, marked.  (So is
		 * an answer of which no book could be read: it is not "nothing was
		 * found".) */
		if (answer.saved || answer.stale || (kind == AXIS_META_KIND_BOOK && answer.partly && ids->len == 0)) {
			stale = TRUE;
		} else {
			gchar *key = cache_key(k, work->req->page, work->req->query);

			if (key != NULL)
				cache_put(self, key, ids, another);
		}
		more = more || another;
		while (answer.titles != NULL && answer.titles->len > 0)
			g_ptr_array_add(all, g_ptr_array_steal_index(answer.titles, 0));
		axis_meta_search_answer_clear(&answer);
	}

	w = axis_portal_writer_new();
	if (!write_titles(work, w, all, FALSE, &written, &error)) {
		g_free(axis_portal_writer_finish(w));
		reply_busy(work, error);
		return;
	}
	axis_portal_write_int(w, "page", work->req->page);
	axis_portal_write_boolean(w, "more", more);
	axis_portal_write_boolean(w, "stale", stale);
	reply_json(work, 200, axis_portal_writer_finish(w));
}

static void
op_browse(Work *work)
{
	AxisPortalApi *self = work->api;
	AxisMetaKind kind = work->req->kind == AXIS_PORTAL_KIND_SERIES ? AXIS_META_KIND_SERIES : AXIS_META_KIND_FILM;
	g_autoptr(GPtrArray) titles = g_ptr_array_new();
	g_autoptr(GError) error = NULL;
	AxisPortalWriter *w;
	AxisDiscoverQuery query;
	AxisDiscoverPage page;
	AxisMetaList list;
	gboolean more = FALSE;
	gboolean have = FALSE;
	gboolean called = FALSE;
	guint written = 0;
	guint i;

	/* Only the provider's own lists: what is recommended is worked out from
	 * what the library holds. */
	if (!axis_meta_list_from_string(work->req->list, &list) || list == AXIS_META_LIST_RECOMMENDED) {
		reply_error(work, 422, "invalid", "there is no such list", 0);
		return;
	}
	memset(&page, 0, sizeof(page));
	memset(&query, 0, sizeof(query));
	/* The stored snapshot, and nothing else: the provider is never asked. */
	if (self->discover != NULL &&
	    axis_requests_kind_on(self->requests, (AxisRequestKind)work->req->kind)) {
		query.kind = kind;
		query.list = list;
		/* The viewer's languages, when the portal sent them (checked again by the reader). */
		query.languages = (const gchar *const *)work->req->languages;
		query.offset = (work->req->page - 1) * AXIS_PORTAL_TITLES_A_PAGE;
		query.limit = AXIS_PORTAL_TITLES_A_PAGE;
		called = TRUE;
		if (axis_discover_read(self->discover, &query, &page, &error)) {
			have = TRUE;
		} else if (!g_error_matches(error, AXIS_DISCOVER_ERROR, AXIS_DISCOVER_ERROR_INVALID)) {
			reply_busy(work, error);
			axis_discover_page_clear(&page);
			return;
		}
		/* (A list the provider does not offer for the kind holds nothing.) */
		g_clear_error(&error);
	}
	for (i = 0; have && page.items != NULL && i < page.items->len; i++)
		g_ptr_array_add(titles, ((const AxisDiscoverItem *)g_ptr_array_index(page.items, i))->title);
	if (have)
		more = query.offset + titles->len < page.total;

	w = axis_portal_writer_new();
	if (!write_titles(work, w, titles, FALSE, &written, &error)) {
		g_free(axis_portal_writer_finish(w));
		reply_busy(work, error);
	} else {
		axis_portal_write_int(w, "page", work->req->page);
		axis_portal_write_boolean(w, "more", more);
		reply_json(work, 200, axis_portal_writer_finish(w));
	}
	if (called)
		axis_discover_page_clear(&page);
}

static void
op_title(Work *work)
{
	g_autoptr(GPtrArray) titles = g_ptr_array_new_with_free_func((GDestroyNotify)axis_meta_title_free);
	g_autoptr(GError) error = NULL;
	AxisMetaTitle *title = load_title(work->api, work->req->id, &error);
	AxisPortalWriter *w;
	guint written = 0;

	if (title == NULL) {
		if (error != NULL)
			reply_busy(work, error);
		else
			reply_not_found(work);
		return;
	}
	/* What the answer may not name (marked as adult, or its mark not known, a
	 * kind that cannot be asked for, a book for a caller that does not know
	 * books) is answered as a number never given before anything is fetched
	 * or waited for, so that the time does not tell the two apart, as for
	 * art. */
	{
		g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
		g_autoptr(GHashTable) adult = NULL;

		g_array_append_val(ids, work->req->id);
		if (!adult_titles(work->api, ids, &adult, &error)) {
			axis_meta_title_free(title);
			reply_busy(work, error);
			return;
		}
		if (!title_shown(work, title) || g_hash_table_contains(adult, &work->req->id)) {
			axis_meta_title_free(title);
			reply_not_found(work);
			return;
		}
	}
	/* A book's whole record (what it is about, its series, whether it holds
	 * several books), which a search does not bring: asked for on the person's
	 * share, for a book the answer may name and for no other.  Beyond the
	 * share, or without an answer, the page has what the store holds.  At
	 * most AXIS_PORTAL_API_BOOK_WAITS threads wait for it at once: for the
	 * others the question is asked with a wait of 0, queued, and the page has
	 * what the store holds. */
	if (title->kind == AXIS_META_KIND_BOOK) {
		g_autoptr(GError) local = NULL;
		AxisMetaTitleAnswer answer;
		gboolean waits = g_atomic_int_add(&work->api->book_waits, 1) < AXIS_PORTAL_API_BOOK_WAITS;
		gboolean read = axis_meta_get_title_for(work->api->meta, work->user_id, title->id,
			waits ? AXIS_META_DEFAULT_WAIT_MS : 0, &answer, &local);

		/* Given back on every way out of the wait. */
		g_atomic_int_add(&work->api->book_waits, -1);
		if (read)
			axis_meta_title_answer_clear(&answer);
		else
			g_debug("portal API: the record of title %" G_GINT64_FORMAT " was not read", title->id);
		/* By its number again: what was asked for, or nothing. */
		axis_meta_title_free(title);
		title = load_title(work->api, work->req->id, &error);
		if (title == NULL) {
			if (error != NULL)
				reply_busy(work, error);
			else
				reply_not_found(work);
			return;
		}
	}
	g_ptr_array_add(titles, title);
	w = axis_portal_writer_new();
	if (!write_titles(work, w, titles, TRUE, &written, &error)) {
		g_free(axis_portal_writer_finish(w));
		reply_busy(work, error);
		return;
	}
	/* A title the adult filter excludes (marked, or its mark not known), or
	 * of a kind that cannot be asked for, is one that does not exist. */
	if (written == 0) {
		g_free(axis_portal_writer_finish(w));
		reply_not_found(work);
		return;
	}
	reply_json(work, 200, axis_portal_writer_finish(w));
}

static void
op_art(Work *work)
{
	AxisPortalApi *self = work->api;
	g_autoptr(GArray) ids = g_array_new(FALSE, FALSE, sizeof(gint64));
	g_autoptr(GHashTable) adult = NULL;
	g_autoptr(AxisMetaTitle) title = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *hash = NULL;
	g_autofree gchar *type = NULL;
	GBytes *data = NULL;

	title = load_title(self, work->req->id, &error);
	if (title == NULL && error != NULL) {
		reply_busy(work, error);
		return;
	}
	g_array_append_val(ids, work->req->id);
	if (title != NULL && !adult_titles(self, ids, &adult, &error)) {
		reply_busy(work, error);
		return;
	}
	/* Marked, not known, or of a kind that cannot be asked for: as for a
	 * number never given. */
	if (title == NULL || !title_shown(work, title) || g_hash_table_contains(adult, &work->req->id) ||
	    title->poster_ref == NULL) {
		reply_not_found(work);
		return;
	}
	/* From the artwork the daemon holds, by the title: nothing is fetched,
	 * and no address, file name or hash is taken from the caller. */
	hash = axis_meta_artwork_find(self->meta, axis_meta_title_poster_provider(title), title->poster_ref,
		AXIS_META_ART_POSTER_SMALL, FALSE);
	if (hash == NULL || !axis_meta_artwork_read(self->meta, hash, &data, &type, NULL) || data == NULL) {
		reply_not_found(work);
		return;
	}
	if (g_bytes_get_size(data) > AXIS_PORTAL_ART_MAX_BYTES || type == NULL ||
	    (strcmp(type, "image/jpeg") != 0 && strcmp(type, "image/png") != 0 && strcmp(type, "image/webp") != 0)) {
		g_bytes_unref(data);
		reply_not_found(work);
		return;
	}
	work->status = 200;
	work->bytes = data;
	work->content_type = g_steal_pointer(&type);
}

static void
op_request(Work *work)
{
	AxisPortalApi *self = work->api;
	const AxisPortalRequest *req = work->req;
	g_autoptr(AxisRequestInfo) info = NULL;
	g_autoptr(GError) error = NULL;
	AxisPortalRequestView view;
	AxisRequestMade made;
	AxisPortalWriter *w;
	AxisRequestAsk ask;
	const gchar *outcome;

	memset(&ask, 0, sizeof(ask));
	/* Who asks is the proof's person, and the request came through here:
	 * neither is the caller's to say. */
	ask.user_id = work->user_id;
	ask.portal = TRUE;
	ask.title_id = req->id;
	ask.kind = (AxisRequestKind)req->kind;
	if (req->kind == AXIS_PORTAL_KIND_SERIES) {
		ask.seasons = (AxisRequestSeasons)req->seasons;
		ask.picked = req->picked;
		ask.n_picked = req->n_picked;
	}
	if (!axis_requests_ask(self->requests, &ask, &made, &error)) {
		axis_request_made_clear(&made);
		reply_requests_error(work, error);
		return;
	}
	switch (made.outcome) {
	case AXIS_REQUEST_MADE:
		outcome = "made";
		break;
	case AXIS_REQUEST_FOLLOWED:
		outcome = "followed";
		break;
	case AXIS_REQUEST_ALREADY_AVAILABLE:
		outcome = "available";
		break;
	default:
		outcome = "unchanged";
		break;
	}
	w = axis_portal_writer_new();
	axis_portal_write_string(w, "outcome", outcome);
	if (made.public_id != NULL && axis_requests_get(self->requests, made.public_id, work->user_id, FALSE, &info, NULL) &&
	    info != NULL) {
		g_autoptr(GPtrArray) one = g_ptr_array_new();
		g_autoptr(GHashTable) texts = NULL;
		g_autoptr(GError) local = NULL;

		g_ptr_array_add(one, info);
		/* (The request is made: a text that cannot be read is left out.) */
		if (!load_request_texts(self, one, &texts, &local))
			g_debug("portal API: a book's authors could not be read: %s", local->message);
		fill_view(info, work->user_id, texts, &view);
		axis_portal_write_request(w, "request", &view);
	}
	axis_portal_write_left_out(w, "left_out", (const gint *)(gpointer)made.left_available->data,
		made.left_available->len, (const gint *)(gpointer)made.left_requested->data, made.left_requested->len);
	axis_portal_write_int(w, "followed", made.n_followed);
	write_quota(w, &made.quota, work->books);
	g_message("portal API: request by %s for title %" G_GINT64_FORMAT ": %s", work->user_name, req->id, outcome);
	axis_request_made_clear(&made);
	reply_json(work, 200, axis_portal_writer_finish(w));
}

static void
op_requests(Work *work)
{
	AxisPortalApi *self = work->api;
	guint page = work->req->page;
	guint first = (page - 1) * AXIS_PORTAL_REQUESTS_A_PAGE;
	guint limit = MIN(page * AXIS_PORTAL_REQUESTS_A_PAGE + 1, AXIS_REQUESTS_PAGE_MAX);
	g_autoptr(GPtrArray) requests = NULL;
	g_autoptr(GHashTable) texts = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree AxisPortalRequestView *views = NULL;
	AxisPortalWriter *w;
	guint n = 0;
	guint i;

	/* The caller's, made and followed: the layer lists no other, and no
	 * member of the body could name another person.  For a portal that does
	 * not know books, a request for one is left out of the list and of its
	 * pages. */
	if (first >= AXIS_REQUESTS_PAGE_MAX) {
		requests = g_ptr_array_new();
	} else if (!axis_requests_list_portal(self->requests, work->user_id, work->books, limit, &requests, &error)) {
		reply_requests_error(work, error);
		return;
	}
	if (!load_request_texts(self, requests, &texts, &error)) {
		reply_busy(work, error);
		return;
	}
	views = g_new0(AxisPortalRequestView, AXIS_PORTAL_REQUESTS_A_PAGE + 1);
	for (i = first; i < requests->len && n < AXIS_PORTAL_REQUESTS_A_PAGE; i++)
		fill_view(g_ptr_array_index(requests, i), work->user_id, texts, &views[n++]);
	w = axis_portal_writer_new();
	axis_portal_write_requests(w, "requests", views, n);
	axis_portal_write_int(w, "page", page);
	axis_portal_write_boolean(w, "more", requests->len > first + n);
	reply_json(work, 200, axis_portal_writer_finish(w));
}

static void
op_withdraw(Work *work)
{
	g_autoptr(GError) error = NULL;
	gboolean handed = FALSE;

	/* The layer answers a request the person did not make, and one for a book
	 * while Books is off, as one that does not exist: the same answer as for
	 * an identifier never issued. */
	if (!axis_requests_withdraw(work->api->requests, work->req->request, work->user_id, &handed, &error)) {
		reply_requests_error(work, error);
		return;
	}
	g_message("portal API: %s withdrew a request", work->user_name);
	reply_json(work, 200, g_strdup("{}"));
}

/* Writes down that the token was used, and from where (at most once a
 * minute for a token: axis_portal_tokens_note_use()). */
static void
note_token(Work *work)
{
	g_autofree gchar *id = g_strdup_printf("%" G_GINT64_FORMAT, work->token);
	g_autofree gchar *address = g_strndup(work->address != NULL && work->address[0] != '\0' ? work->address : "?", 64);
	g_autoptr(GError) error = NULL;
	const gchar *params[] = { id, address };

	if (!axis_db_pool_exec(work->api->pool, "UPDATE portal_token SET last_used_at = now(), last_address = $2"
	        " WHERE id = $1::bigint", 2, params, NULL, &error))
		g_debug("portal API: a token's use could not be written down: %s", error->message);
}

static gboolean work_finished(gpointer user_data);
static void times_give_back(GQueue *times, guint n, gint64 when);

/* On a thread of the API's own pool. */
static void
work_thread(
	gpointer data,
	gpointer user_data
){
	Work *work = data;
	GSource *source;

	if (work->note_token)
		note_token(work);
	switch (work->op) {
	case AXIS_PORTAL_HELLO:
		op_hello(work);
		break;
	case AXIS_PORTAL_WHOAMI:
		op_whoami(work);
		break;
	case AXIS_PORTAL_SEARCH:
		op_search(work);
		break;
	case AXIS_PORTAL_BROWSE:
		op_browse(work);
		break;
	case AXIS_PORTAL_TITLE:
		op_title(work);
		break;
	case AXIS_PORTAL_ART:
		op_art(work);
		break;
	case AXIS_PORTAL_REQUEST:
		op_request(work);
		break;
	case AXIS_PORTAL_REQUESTS:
		op_requests(work);
		break;
	case AXIS_PORTAL_WITHDRAW:
		op_withdraw(work);
		break;
	default:
		break;
	}
	if (work->body == NULL && work->bytes == NULL)
		reply_error(work, 500, "internal", "the request could not be answered", 0);
	/* The answer is given on the main loop that took the request: never
	 * here, even when that loop is idle (g_main_context_invoke() would run
	 * it on this thread then). */
	source = g_idle_source_new();
	g_source_set_callback(source, work_finished, work, NULL);
	g_source_attach(source, work->context);
	g_source_unref(source);
}

static gboolean
work_finished(gpointer user_data)
{
	Work *work = user_data;
	HtmxResponse *response;

	/* A search that the share of look-ups of books refused gives back what it
	 * counted of the portal's searches: what was not sent to a provider is no
	 * search of the portal's, so that a person's refused searches of books
	 * do not use up the searches of movies of that person or of everybody.
	 * Only what was not sent: a kind that was already asked stays counted.
	 * The person's 240 operations a minute counted it, and still do. */
	if (work->share_refused && work->counted_us != 0) {
		GQueue *mine = g_hash_table_lookup(work->api->searches_by_person, &work->user_id);

		times_give_back(&work->api->searches, work->counted_asks - MIN(work->sent, work->counted_asks),
			work->counted_us);
		if (mine != NULL && work->sent == 0)
			times_give_back(mine, 1, work->counted_us);
	}
	if (work->bytes != NULL) {
		response = htmx_response_new();
		htmx_response_set_status(response, 200);
		htmx_response_set_bytes(response, work->bytes);
		htmx_response_set_content_type(response, work->content_type);
		common_headers(response);
	} else {
		response = json_response(work->status, work->body);
		if (work->wait_s > 0) {
			g_autofree gchar *seconds = g_strdup_printf("%" G_GINT64_FORMAT, work->wait_s);

			htmx_response_add_header(response, "Retry-After", seconds);
		}
	}
	htmx_response_complete(work->deferred, response);
	g_object_unref(response);
	work->api->pending--;
	work_free(work);
	return G_SOURCE_REMOVE;
}

/* ── The search budget (main loop) ──────────────────────────────── */

static void
times_trim(
	GQueue *times,
	gint64  now
){
	gint64 *oldest;

	while ((oldest = g_queue_peek_head(times)) != NULL && now - *oldest >= MINUTE_US)
		g_free(g_queue_pop_head(times));
}

/* How long until @n more fit under @limit a minute; 0: they fit now. */
static gint64
times_wait(
	GQueue *times,
	guint   limit,
	guint   n,
	gint64  now
){
	const gint64 *oldest;

	times_trim(times, now);
	if (g_queue_get_length(times) + n <= limit)
		return 0;
	oldest = g_queue_peek_head(times);
	return oldest != NULL ? MAX(*oldest + MINUTE_US - now, G_USEC_PER_SEC) : MINUTE_US;
}

static void
times_add(
	GQueue *times,
	guint   n,
	gint64  now
){
	guint i;

	for (i = 0; i < n; i++) {
		gint64 *when = g_new(gint64, 1);

		*when = now;
		g_queue_push_tail(times, when);
	}
}

/* Takes back up to @n entries made at @when, newest first. */
static void
times_give_back(
	GQueue *times,
	guint   n,
	gint64  when
){
	GList *link = g_queue_peek_tail_link(times);

	while (link != NULL && n > 0) {
		GList *before = link->prev;

		if (*(gint64 *)link->data == when) {
			g_free(link->data);
			g_queue_delete_link(times, link);
			n--;
		}
		link = before;
	}
}

static void
times_free(gpointer data)
{
	g_queue_free_full(data, g_free);
}

/*
 * A search is about to be made for @work's person: what the memory holds is
 * taken, and the budgets are counted.  Returns: %NULL to go ahead, else the
 * refusal.
 */
static HtmxResponse *
search_admit(
	AxisPortalApi *self,
	Work          *work
){
	gint64 now = now_monotonic(self);
	GQueue *mine = g_hash_table_lookup(self->searches_by_person, &work->user_id);
	guint to_ask = 0;
	gint64 wait;
	guint k;

	if (mine == NULL) {
		gint64 *key = g_new(gint64, 1);

		/* Bounded by the accounts; those with nothing in the last minute
		 * are dropped when the table has grown. */
		if (g_hash_table_size(self->searches_by_person) >= 4096)
			g_hash_table_remove_all(self->searches_by_person);
		*key = work->user_id;
		mine = g_queue_new();
		g_hash_table_insert(self->searches_by_person, key, mine);
	}
	/* Each person's own: every search counts, answered from memory or not. */
	wait = times_wait(mine, AXIS_PORTAL_SEARCHES_A_MINUTE, 1, now);
	if (wait > 0)
		return refusal(429, "search-limit", "too many searches for this person; wait",
			(wait + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC);

	for (k = 0; k < AXIS_PORTAL_N_KINDS; k++) {
		g_autofree gchar *key = NULL;

		if (!work->asked[k])
			continue;
		key = cache_key(k, work->req->page, work->req->query);
		work->cached[k] = key != NULL ? cache_get(self, key, &work->cached_more[k]) : NULL;
		if (work->cached[k] == NULL)
			to_ask++;
	}
	/* In all: what asks the provider. */
	wait = to_ask > 0 ? times_wait(&self->searches, AXIS_PORTAL_SEARCHES_IN_ALL, to_ask, now) : 0;
	if (wait > 0) {
		g_message("portal API: the search budget of %d a minute is used up; a search was refused",
			AXIS_PORTAL_SEARCHES_IN_ALL);
		return refusal(429, "search-limit", "too many searches through the portal; wait",
			(wait + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC);
	}
	times_add(mine, 1, now);
	times_add(&self->searches, to_ask, now);
	work->counted_us = now;
	work->counted_asks = to_ask;
	return NULL;
}

/* ── The login (main loop) ──────────────────────────────────────── */

typedef struct
{
	AxisPortalApi *api;
	HtmxResponse  *deferred;
} LoginContext;

static HtmxResponse *
login_response(const AxisPortalLoginResult *result)
{
	AxisPortalWriter *w;
	g_autofree gchar *body = NULL;

	switch (result->status) {
	case AXIS_PORTAL_LOGIN_OK:
		w = axis_portal_writer_new();
		axis_portal_write_string(w, "proof", result->proof);
		axis_portal_write_string(w, "name", result->name);
		axis_portal_write_int(w, "expires_in", result->expires_in);
		axis_portal_write_string(w, "device", result->device);
		body = axis_portal_writer_finish(w);
		return json_response(200, body);
	case AXIS_PORTAL_LOGIN_THROTTLED:
		return refusal(429, "throttled", "too many failed logins; wait", MAX(result->wait_s, 1));
	case AXIS_PORTAL_LOGIN_BUSY:
		return busy();
	case AXIS_PORTAL_LOGIN_REFUSED:
	default:
		/* One answer, whatever it was that failed. */
		return refusal(401, "login", "the username or password is incorrect", 0);
	}
}

static void
on_login_done(
	const AxisPortalLoginResult *result,
	gpointer                     user_data
){
	LoginContext *context = user_data;
	HtmxResponse *response = login_response(result);

	htmx_response_complete(context->deferred, response);
	g_object_unref(response);
	g_object_unref(context->deferred);
	context->api->pending--;
	g_free(context);
}

static HtmxResponse *
handle_login(
	AxisPortalApi           *self,
	const AxisPortalRequest *req
){
	LoginContext *context = g_new0(LoginContext, 1);
	AxisPortalLoginResult at_once;
	HtmxResponse *returned;

	context->api = self;
	context->deferred = htmx_response_new_deferred();
	returned = g_object_ref(context->deferred);
	self->pending++;
	if (axis_web_auth_portal_login(self->auth, req->username, req->password, req->device, req->client_address,
	                               req->user_agent, &at_once, on_login_done, context))
		return returned;
	/* Answered at once: throttled, or too many wait. */
	self->pending--;
	g_object_unref(returned);
	g_object_unref(context->deferred);
	g_free(context);
	return login_response(&at_once);
}

/* ── Dispatch (main loop) ───────────────────────────────────────── */

static HtmxResponse *
handle_operation(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	AxisPortalApi *self = user_data;
	const Gate *gate = g_object_get_data(G_OBJECT(request), GATE_KEY);
	const gchar *path = htmx_request_get_path(request);
	g_autoptr(AxisPortalRequest) req = NULL;
	g_autofree gchar *name = NULL;
	HtmxResponse *refused;
	AxisPortalOp op;
	GBytes *body;
	const gchar *data = NULL;
	gsize length = 0;
	gint64 user_id = 0;
	Work *work;
	guint k;

	/* Only what the gate let through, as the operation the path names. */
	if (gate == NULL || gate->token == 0)
		return refusal(401, "unauthorized", "a portal token is required", 0);
	if (!under_prefix(path) || !axis_portal_op_from_name(path + strlen(AXIS_PORTAL_API_PREFIX), &op))
		return refusal(404, "not-found", "there is no such operation", 0);
	if (self->stopping || self->pending >= AXIS_PORTAL_API_MAX_PENDING)
		return busy();

	body = htmx_request_get_body_bytes(request);
	if (body != NULL)
		data = g_bytes_get_data(body, &length);
	req = axis_portal_request_parse(op, data, length, NULL);
	if (req == NULL)
		return refusal(422, "malformed", "the body is not one JSON object within the limits", 0);

	/* The person, from the proof and from nothing else, before anything
	 * else of the body is judged; and the person's budget, which every
	 * operation of theirs takes from, whatever it asks.  A call the person's
	 * budget refuses gives back what the gate took from the token's (after
	 * the security review, F2): one person beyond their budget, however
	 * fast, cannot spend the token's for everyone, and the token's then
	 * bounds what the people's budgets let through.  (Both are in memory, on
	 * the main loop, in this one turn: the same as taking the person's
	 * first.) */
	if (axis_portal_op_needs_proof(op)) {
		gint64 now = now_monotonic(self);
		gint64 wait;

		if (!axis_web_auth_portal_person(self->auth, req->proof, &user_id, &name))
			return no_proof();
		axis_access_log_note(htmx_request_get_message(request), name, NULL, NULL);
		wait = budget_take(&self->by_person, user_id, now);
		if (wait > 0) {
			budget_give_back(&self->by_token, gate->token);
			if (self->person_noted_us == 0 || now - self->person_noted_us >= MINUTE_US) {
				self->person_noted_us = now;
				g_message("portal API: %s used the budget of %d operations a minute; their requests are refused "
					"for now", name, AXIS_PORTAL_PERSON_OPS_A_MINUTE);
			}
			return refusal(429, "person-limit", "too many requests for this person; wait", wait_seconds(wait));
		}
	}
	if (!req->valid)
		return refusal(422, "invalid", req->problem != NULL ? req->problem : "the body is not the operation's", 0);

	if (op == AXIS_PORTAL_LOGIN)
		return handle_login(self, req);
	if (op == AXIS_PORTAL_LOGOUT) {
		if (!axis_web_auth_portal_logout(self->auth, req->proof))
			return no_proof();
		return json_response(200, "{}");
	}

	/* Asks nobody, and takes nothing of the search budgets. */
	if (op == AXIS_PORTAL_SEARCH && req->has_kind && req->kind == AXIS_PORTAL_KIND_BOOK &&
	    !axis_requests_kind_on(self->requests, AXIS_REQUEST_BOOK))
		return refusal(409, "kind-off", "books cannot be requested here", 0);

	work = g_new0(Work, 1);
	work->api = self;
	work->op = op;
	work->books = op == AXIS_PORTAL_ART || req->books || (req->has_kind && req->kind == AXIS_PORTAL_KIND_BOOK);
	work->user_id = user_id;
	work->user_name = g_steal_pointer(&name);
	work->token = gate->token;
	work->address = g_strdup(gate->address);
	if (op == AXIS_PORTAL_SEARCH) {
		/* A search that names no kind is for movies and series: books are
		 * asked for by name alone. */
		for (k = 0; k < AXIS_PORTAL_N_KINDS; k++)
			work->asked[k] = (req->has_kind ? (guint)req->kind == k : k != AXIS_PORTAL_KIND_BOOK) &&
				axis_requests_kind_on(self->requests, (AxisRequestKind)k);
		work->req = g_steal_pointer(&req);
		refused = search_admit(self, work);
		if (refused != NULL) {
			work_free(work);
			return refused;
		}
	} else {
		work->req = g_steal_pointer(&req);
	}
	work->note_token = axis_portal_tokens_note_use(self->tokens, gate->token, gate->address, g_get_monotonic_time());
	work->deferred = htmx_response_new_deferred();
	work->context = g_main_context_ref_thread_default();
	refused = g_object_ref(work->deferred);

	/* On the API's own threads: however many arrive, they wait for those,
	 * never for the threads the engine's own pages use. */
	self->pending++;
	g_thread_pool_push(self->threads, work, NULL);
	return refused;
}

/* ── Lifetime ───────────────────────────────────────────────────── */

static void
login_ceiling_reached(gpointer user_data)
{
	AxisPortalApi *self = user_data;

	axis_requests_portal_limit_reached(self->requests, AXIS_REQUESTS_PORTAL_LIMIT_LOGINS, 0);
}

AxisPortalApi *
axis_portal_api_new(
	AxisDbPool       *pool,
	AxisWebAuth      *auth,
	AxisPortalTokens *tokens,
	AxisRequests     *requests,
	AxisMeta         *meta,
	AxisDiscover     *discover
){
	AxisPortalApi *self;

	g_return_val_if_fail(pool != NULL && auth != NULL && tokens != NULL && requests != NULL && meta != NULL, NULL);

	self = g_new0(AxisPortalApi, 1);
	self->pool = pool;
	self->auth = auth;
	self->tokens = tokens;
	self->requests = axis_requests_ref(requests);
	self->meta = axis_meta_ref(meta);
	self->discover = discover != NULL ? axis_discover_ref(discover) : NULL;
	self->by_address = axis_login_throttle_new(AXIS_PORTAL_TOKEN_FREE_FAILURES, THROTTLE_BASE_US, THROTTLE_MAX_US,
		THROTTLE_FORGET_US, THROTTLE_MAX_KEYS);
	g_queue_init(&self->searches);
	self->searches_by_person = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, times_free);
	budget_init(&self->by_token, AXIS_PORTAL_TOKEN_OPS_A_MINUTE);
	budget_init(&self->by_person, AXIS_PORTAL_PERSON_OPS_A_MINUTE);
	g_mutex_init(&self->cache_lock);
	self->cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, cached_free);
	/* Not exclusive: its threads are made when there is work, and never
	 * more than these at once. */
	self->threads = g_thread_pool_new(work_thread, self, AXIS_PORTAL_API_THREADS, FALSE, NULL);
	/* The hour's ceiling of failed logins is the accounts'; that it was
	 * reached is told where the day's ceiling is (the notice, the page). */
	axis_web_auth_portal_set_ceiling_func(auth, login_ceiling_reached, self);
	return self;
}

void
axis_portal_api_install(
	AxisPortalApi *self,
	HtmxServer    *server,
	guint          max_connections
){
	static const gchar too_large[] = "{\"error\":\"too-large\",\"message\":\"the body is larger than the portal API "
		"takes\"}";
	AxisWebLimitsOptions options;
	HtmxRouter *router;
	guint i;

	g_return_if_fail(self != NULL && HTMX_IS_SERVER(server));

	memset(&options, 0, sizeof(options));
	options.max_connections = max_connections;
	options.max_body_bytes = AXIS_PORTAL_MAX_REQUEST_BYTES;
	options.too_large_json = too_large;
	axis_web_limits_install(server, &options);

	htmx_server_use(server, portal_gate, self, NULL);
	/* The router of this listener: the eleven operations, and nothing else. */
	router = htmx_server_get_router(server);
	for (i = 0; operations[i] != NULL; i++) {
		g_autofree gchar *pattern = g_strconcat(AXIS_PORTAL_API_PREFIX, operations[i], NULL);

		htmx_router_add_route(router, HTMX_METHOD_POST, pattern, handle_operation, self);
	}
}

void
axis_portal_api_set_serving(
	AxisPortalApi            *self,
	AxisPortalApiServingFunc  func,
	gpointer                  user_data
){
	g_return_if_fail(self != NULL);

	self->serving = func;
	self->serving_data = user_data;
}

void
axis_portal_api_stop(AxisPortalApi *self)
{
	g_return_if_fail(self != NULL);

	/* The first time, while the accounts are certainly still there. */
	if (!self->stopping)
		axis_web_auth_portal_set_ceiling_func(self->auth, NULL, NULL);
	self->stopping = TRUE;
	while (self->pending > 0)
		g_main_context_iteration(NULL, TRUE);
}

void
axis_portal_api_free(AxisPortalApi *self)
{
	if (self == NULL)
		return;
	axis_portal_api_stop(self);
	/* Nothing is in flight now: the pool's threads have nothing to do. */
	g_thread_pool_free(self->threads, FALSE, TRUE);
	axis_login_throttle_free(self->by_address);
	g_queue_clear_full(&self->searches, g_free);
	g_hash_table_unref(self->searches_by_person);
	budget_clear(&self->by_token);
	budget_clear(&self->by_person);
	g_hash_table_unref(self->cache);
	g_mutex_clear(&self->cache_lock);
	axis_requests_unref(self->requests);
	axis_meta_unref(self->meta);
	g_clear_pointer(&self->discover, axis_discover_unref);
	g_free(self);
}

void
axis_portal_api_set_time_offset(
	AxisPortalApi *self,
	gint64         offset_us
){
	g_return_if_fail(self != NULL);

	self->time_offset_us = offset_us;
}

void
axis_portal_api_freeze_clock(
	AxisPortalApi *self,
	gint64         at_us
){
	g_return_if_fail(self != NULL);

	self->frozen_us = at_us;
}

gint64
axis_portal_api_now(AxisPortalApi *self)
{
	g_return_val_if_fail(self != NULL, 0);

	return now_monotonic(self);
}
