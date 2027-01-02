/*
 * axis-api.h - the API for agents and scripts, on a listener of its own
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * (add-automation-api, slice A1, task 1.6; design.md sections 1 to 4.)  The
 * API is answered by a server of its own (axis_api_install()), off unless
 * server.api_listen_port is set, whose routes are the operations of the
 * table (api/axis-api-ops.h) and nothing else.
 *
 * The gate, for every request, in this order (each refusal is JSON, none
 * redirects, none sets a cookie, none carries an Access-Control- header):
 *
 *  1. The portal's addresses (server.portal_peers): the connection's own,
 *     one a trusted proxy forwards for, or one that any sender names in
 *     X-Forwarded-For: 403 "portal-address", before the token is looked at
 *     and with nothing counted.
 *  2. A path outside AXIS_API_PREFIX: 404 "not-found".
 *  3. The daemon serves (it holds its database): else 503 "busy".
 *  4. "axisapi_" anywhere in the address after percent-decoding: 400
 *     "token-in-address"; a valid token found there is revoked.  The query
 *     string is never written to a log.
 *  5. What a browser sends (Cookie, Origin, Sec-Fetch-Site): 403 "browser".
 *  6. The token, from "Authorization: Bearer" only (two headers make none):
 *     an expired one is 401 "token-expired" and not counted; a missing,
 *     unknown, revoked or ill-formed one is 401 "unauthorized", counted
 *     against the client's address, which after
 *     %AXIS_API_TOKEN_FREE_FAILURES waits (429 "throttled").  A valid token
 *     is never held to its address's count.
 *  7. The token's budget, %AXIS_API_TOKEN_CALLS_A_MINUTE calls a minute: 429
 *     "token-limit".
 *  8. The method (GET or POST, else 405 "method"), the route (404
 *     "not-found"), the scope (403 "scope"), for any but a read the
 *     token's acting budget (%AXIS_API_TOKEN_ACTS_A_MINUTE a minute: 429
 *     "act-limit"), a POST's content type (415) and size (413), and the
 *     parameters (400 "invalid" or "unknown-member").
 *  9. For search_titles the budget of title searches, the token's and that
 *     of all tokens together (api/axis-api-limits.h): 429 "token-limit",
 *     and step 7 does not count the call.  One that asked no provider
 *     (axis_api_call_asked_provider()) is given back when it ends.
 *
 * Then, on the API's own threads (%AXIS_API_THREADS, at most
 * %AXIS_API_MAX_PENDING running or waiting: 503 "busy" beyond): the maker
 * is checked again (an enabled administrator, else 401 "unauthorized"),
 * an acting call is written to api_token_use and to the audit log before
 * the engine is called, and the operation's handler runs.  Its answer is
 * checked against the operation's schema (api/axis-api-write.h) before it
 * is sent.
 *
 * Main loop thread, except where said.
 */

#ifndef AXIS_API_H
#define AXIS_API_H

#include <glib.h>
#include <htmx-glib.h>
#include <json-glib/json-glib.h>

#include "api/axis-api-ops.h"
#include "api/axis-api-tokens.h"
#include "db/axis-db-pool.h"
#include "web/axis-web-auth.h"

G_BEGIN_DECLS

#define AXIS_API_THREADS             4
/* Of them, how many may wait at once for MusicBrainz, whose turn can be long
 * in coming: the others answer everything else meanwhile. */
#define AXIS_API_MAX_WAITING         2
#define AXIS_API_MAX_PENDING         32
#define AXIS_API_MAX_REQUEST_BYTES   (16 * 1024)
#define AXIS_API_TOKEN_CALLS_A_MINUTE 300
/* Of those, the acting ones (POST). */
#define AXIS_API_TOKEN_ACTS_A_MINUTE 30
/* An acting call's row in api_token_use is kept this many days. */
#define AXIS_API_USE_KEPT_DAYS       90
#define AXIS_API_BUDGET_MAX_KEYS     64
/* Wrong tokens: an address gets this many before it waits. */
#define AXIS_API_TOKEN_FREE_FAILURES 10

typedef struct _AxisApi AxisApi;

/* What the operations call.  The pointers are borrowed: each must outlive
 * the API.  A member that is NULL makes the operations that need it answer
 * 503 "busy". */
typedef struct
{
	AxisDbPool     *pool;
	AxisApiTokens  *tokens;
	AxisWebAuth    *auth;
	/* For the conversions' operations (add-conversion-api). */
	gpointer        conversions;	/* AxisConversions * */
	gpointer        runs;		/* AxisConversionRuns * */
	gpointer        compat;		/* AxisCompat * */
	gpointer        settings;	/* AxisSettings *: the conversion settings, and the ceilings of titles */
	/* For add_movie and add_series (add-title-api). */
	gpointer        requests;	/* AxisRequests * */
	gpointer        meta;		/* AxisMeta * */
	/* The details provider titles are looked up with by their TMDb number
	 * (NULL: "tmdb"; the tests' own provider in the tests). */
	const gchar    *title_provider;
	/* For an album's place in the library (add-title-search-api); NULL:
	 * every album reads as one Axis does not have. */
	gpointer        music;		/* AxisMusic * */
} AxisApiEngine;

/**
 * axis_api_new:
 * @engine: what the operations call (copied; the pointers are borrowed)
 */
AxisApi *
axis_api_new(const AxisApiEngine *engine);

/**
 * axis_api_install:
 * @server: a server that is the API listener's alone, before it starts
 * @max_connections: the most connections open at once (0: the default)
 *
 * Installs the limits, the gate and the table's routes on @server.  Nothing
 * else must be installed on it.
 */
void
axis_api_install(
	AxisApi    *self,
	HtmxServer *server,
	guint       max_connections
);

/* Whether the daemon serves now; any thread. */
typedef gboolean (*AxisApiServingFunc)(gpointer user_data);

void
axis_api_set_serving(
	AxisApi            *self,
	AxisApiServingFunc  func,
	gpointer            user_data
);

/* Answers what is in flight, and refuses what comes after (503). */
void
axis_api_stop(AxisApi *self);

void
axis_api_free(AxisApi *self);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisApi, axis_api_free)

/* Tests: move or stop the API's monotonic clock. */
void
axis_api_set_time_offset(
	AxisApi *self,
	gint64   offset_us
);

void
axis_api_freeze_clock(
	AxisApi *self,
	gint64   at_us
);

/* ── For the operations' handlers (their own threads) ───────────── */

const AxisApiEngine *
axis_api_call_engine(AxisApiCall *call);

/* The token, as the gate found it. */
const AxisApiTokenInfo *
axis_api_call_token(AxisApiCall *call);

/* What the engine is told acted: "<username> via API (<token name>)". */
const gchar *
axis_api_call_actor(AxisApiCall *call);

/* Whether the parameter was given. */
gboolean
axis_api_call_has(
	AxisApiCall *call,
	const gchar *name
);

/* An INTEGER or ID parameter, or @fallback when it was not given. */
gint64
axis_api_call_integer(
	AxisApiCall *call,
	const gchar *name,
	gint64       fallback
);

gboolean
axis_api_call_boolean(
	AxisApiCall *call,
	const gchar *name,
	gboolean     fallback
);

/* A STRING or WORD parameter, or %NULL. */
const gchar *
axis_api_call_string(
	AxisApiCall *call,
	const gchar *name
);

/* An ARRAY of INTEGER or ID: (element-type gint64), or %NULL. */
GArray *
axis_api_call_ids(
	AxisApiCall *call,
	const gchar *name
);

/* An ARRAY of WORD: a NULL-terminated list, or %NULL. */
const gchar *const *
axis_api_call_words(
	AxisApiCall *call,
	const gchar *name
);

/* A DOCUMENT parameter, as JSON text, or %NULL. */
const gchar *
axis_api_call_document(
	AxisApiCall *call,
	const gchar *name
);

/* Names the object an acting call acts on, for its row in api_token_use
 * and the audit line ("profile 7"); at most 200 characters. */
void
axis_api_call_set_target(
	AxisApiCall *call,
	const gchar *target
);

/* The call asked a details provider for titles, so the title search it was
 * counted as stays counted. */
void
axis_api_call_asked_provider(AxisApiCall *call);

/* Whether the call may keep its thread waiting for MusicBrainz now: at most
 * AXIS_API_MAX_WAITING calls do at once.  With %TRUE, axis_api_call_waited()
 * follows when the wait is over. */
gboolean
axis_api_call_may_wait(AxisApiCall *call);

void
axis_api_call_waited(AxisApiCall *call);

/**
 * axis_api_call_answer:
 * @node: (transfer full): the answer, an object of the operation's schema
 *
 * Answers with the operation's status of success.
 */
void
axis_api_call_answer(
	AxisApiCall *call,
	JsonNode    *node
);

/**
 * axis_api_call_error:
 * @field: (nullable): the parameter or member at fault
 * @message: Axis's own sentence, never quoting input or outside text
 */
void
axis_api_call_error(
	AxisApiCall *call,
	guint        status,
	const gchar *error,
	const gchar *message,
	const gchar *field
);

/* As axis_api_call_error(), naming the object an "exists" or "in-flight"
 * refers to. */
void
axis_api_call_error_id(
	AxisApiCall *call,
	guint        status,
	const gchar *error,
	const gchar *message,
	gint64       id
);

/* As axis_api_call_error(), with the seconds to wait before the call is made
 * again, also sent as Retry-After. */
void
axis_api_call_error_wait(
	AxisApiCall *call,
	guint        status,
	const gchar *error,
	const gchar *message,
	gint64       wait_s
);

/**
 * axis_api_call_room:
 * @titles: how many titles the call would add
 * @searches: how many searches it would start
 * @take: count them for the token now, before the engine is called
 *
 * The ceilings for 24 hours of the call's token (api/axis-api-limits.h), for
 * an acting call.  What was taken stands until the call ends, and is then
 * what axis_api_call_did() said: nothing, when it was not called.
 *
 * Returns: whether there is room; when not, the call is answered (429
 *   "daily-limit", or 503 "busy" when the database could not say)
 */
gboolean
axis_api_call_room(
	AxisApiCall *call,
	guint        titles,
	guint        searches,
	gboolean     take
);

/* What the call added and searched for. */
void
axis_api_call_did(
	AxisApiCall *call,
	guint        titles,
	guint        searches
);

/* The database failed while the engine worked, so what it did is not known:
 * what was taken stays counted. */
void
axis_api_call_did_not_say(AxisApiCall *call);

/* 503 "busy", with @error written to the log (never answered). */
void
axis_api_call_busy(
	AxisApiCall  *call,
	const GError *error
);

/* ── Building answers ─────────────────────────────────────────── */

/* A time as the API writes it: RFC 3339 in UTC with whole seconds; a JSON
 * null for 0. */
JsonNode *
axis_api_time_node(gint64 unix_s);

G_END_DECLS

#endif /* AXIS_API_H */
